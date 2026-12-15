/* ==========================================================================
 * SMBSRV.C - the SMB1 server protocol core.  See SMBSRV.H.
 * ==========================================================================
 * One client at a time, over the send/recv callbacks, with every file
 * operation through the srv_vfs vtable.  The wire formats here are the
 * ones the PM-DOS SMB1 client (SMB1.C) already round-trips against the
 * independent reference peer, so client and server interoperate.  C89,
 * memcpy / memset only (DRVRT on PM-DOS, the CRT on the host harness).
 *
 * A client that offers no "NT LM 0.12" (Windows for Workgroups 3.11, the
 * LAN Manager 2.x redirectors) gets the newest LAN Manager dialect it
 * offers: the 13-word NEGOTIATE answer, Flags2 0 and the DOS error class
 * and code in place of NT status.  Its directory listings come at info
 * level 1 (8.3 names, DOS dates), cut to its buffer and resumed by key.
 * ========================================================================== */
#include "smbsrv.h"

void *memcpy( void *to, const void *from, unsigned len );
void *memset( void *to, int value, unsigned len );

static void put16( uint8_t *p, unsigned int v ) { p[0] = (uint8_t)v; p[1] = (uint8_t)( v >> 8 ); }
static void put32( uint8_t *p, uint32_t v ) { p[0] = (uint8_t)v; p[1] = (uint8_t)( v >> 8 ); p[2] = (uint8_t)( v >> 16 ); p[3] = (uint8_t)( v >> 24 ); }
static unsigned int  get16( const uint8_t *p ) { return (unsigned int)p[0] | ( (unsigned int)p[1] << 8 ); }
static uint32_t      get32( const uint8_t *p ) { return (uint32_t)p[0] | ( (uint32_t)p[1] << 8 ) | ( (uint32_t)p[2] << 16 ) | ( (uint32_t)p[3] << 24 ); }
static int slen( const char *s ) { int n = 0; while ( s[n] ) n++; return n; }

/* THE SIZES SERVED.  MaxBufferSize is what a request or an answer may
   be, but a client told CAP_LARGE_READX and CAP_LARGE_WRITEX (an NT
   dialect's NEGOTIATE) may read up to 64K-1 bytes a READ_ANDX and write
   as much as one NetBIOS message carries (17 bits of length) a
   WRITE_ANDX.  So the request buffer holds any NetBIOS message, and the
   answer buffer a READ_ANDX of 64K-1 with its header.  SRV_TRANS is the
   most a TRANS2 answer's data may be, which the client's own MaxDataCount
   and MaxBufferSize cut further */
#define SRV_IN     131072
#define SRV_OUT    ( 65536 + 1024 )
#define SRV_TRANS  33280
#define SRV_FIDS   64
#define SEARCH_SLOTS SRV_SEARCHES
#define SEARCH_ENTRY 43            /* key 21, attr 1, time 2, date 2, size 4, name 13 */
#define SEARCH_KEEP  64            /* entries in one SEARCH answer, all kept */
#define SRV_MAXBUF 16644            /* the MaxBufferSize we announce */
#define CAP_LARGE_READX  0x4000UL
#define CAP_LARGE_WRITEX 0x8000UL

/* What every search kept open has, a SEARCH slot and a TRANS2 search
   alike.  srch_stop, srch_pick, srch_number and srch_set serve both
   tables */
typedef struct {
    void          *it;          /* the iterator, while the directory may give more */
    int            at;          /* matches it has given */
    int            live;        /* the client may go on with the search */
    unsigned int   gen;         /* the search's number, 1..65535: a SEARCH
                                   key's bytes 15-16, a TRANS2 search's SID */
    unsigned long  used;        /* when last asked */
    char           dir[300];
    uint8_t        pat[11];     /* FCB form */
    int            all;
    unsigned int   sattr;
} srv_srch;

/* A SEARCH (0x81) slot.  THE SEARCH KEPT OPEN (below) keeps the back
   end's iterator between requests.  A DOS redirector also resumes from
   inside its last answer (WfW's does, coming back from a directory that
   answer named), so the answer is kept too, and a resume inside it sends
   the rest of it again: opening the directory again and stepping over
   the matches given passed names over when some had been deleted in the
   meantime (WfW's DELTREE of a tree left files and directories), as it
   did at the end of an answer before.  A new search takes a free slot,
   else the one asked least recently: DIR /S and DELTREE hold one for each
   level.  Each key carries its search's number, so a key of a search
   whose slot has been taken since gets "no more files", not the names of
   another directory (2026-12-14) */
typedef struct {
    srv_srch       h;
    int            ended;       /* the directory ran out */
    int            base;        /* matches given before last[]'s first */
    int            kept;        /* entries in last[], from the last answer on */
    uint8_t        last[SEARCH_KEEP * SEARCH_ENTRY];
} srv_slot;

/* A TRANS2 search (FIND_FIRST2), found again by its SID.  A client may
   open one inside another that has not ended - a tree walk lists a
   directory an answer named before it asks for the next answer - so
   there is a table of them, as of SEARCH slots.  Until 2026-12-14 there
   was one: FIND_FIRST2 always answered SID 1 and ended the search before
   it, and FIND_NEXT2 went on with whatever search was open, so the outer
   listing went on with the inner directory's names.  A search ends at its
   end, at FIND_CLOSE2, on "close after this request", or when a new one
   needs its place and it is the one asked least recently; a SID that
   names no search any more is answered "invalid handle" */
typedef struct {
    srv_srch       h;
    int            sent;        /* matches the client has been given */
    int            hold;        /* held is an entry read but not yet sent */
    srv_dirent     held;
} srv_find;

typedef struct {
    smb_send_fn    send;
    smb_recv_fn    recv;
    void          *ioctx;
    const srv_vfs *fs;
    void          *fsctx;
    const char    *share;
    struct { int used; int vh; uint32_t pos; } fid[SRV_FIDS];
    int            lm;                  /* a LAN Manager dialect was chosen */
    int            cli_max;             /* the client's MaxBufferSize */
    /* THE SEARCH KEPT OPEN (2026-12-14).  Each continued listing opened
       the directory again and stepped over the matches already given -
       N*N/(2k) entries read for N in pieces of k, and the wrong ones when
       the client had deleted or added names in between (a DOS client
       deleting as it lists skipped some).  Now the back end's iterator
       stays open between requests, with the entry read that did not fit
       the last answer held: in each TRANS2 search (f[], srv_find) and
       each SEARCH slot (q[], srv_slot).  A resume at any other place
       opens and skips as before */
    srv_find       f[SRV_FINDS];
    unsigned int   fgen;                /* the last TRANS2 search's SID */
    srv_slot       q[SEARCH_SLOTS];
    unsigned int   qgen;                /* the last SEARCH's number */
    unsigned long  qclock;              /* TRANS2 and SEARCH requests so far */
    uint8_t        in[SRV_IN];
    uint8_t        out[SRV_OUT];
    int            inlen;
} srv_conn;

/* ---- transport ---- */
static int send_all( srv_conn *c, const uint8_t *buf, int len )
{
    int off = 0, n;
    while ( off < len ) { n = c->send( c->ioctx, buf + off, len - off ); if ( n <= 0 ) return -1; off += n; }
    return 0;
}
static int read_n( srv_conn *c, uint8_t *buf, int n )
{
    int off = 0, got;
    while ( off < n ) { got = c->recv( c->ioctx, buf + off, n - off ); if ( got <= 0 ) return -1; off += got; }
    return 0;
}

/* receive one NBT message into c->in; answer a session request on the spot */
static int recv_msg( srv_conn *c )
{
    uint8_t hdr[4];
    int len;
    for ( ;; ) {
        if ( read_n( c, hdr, 4 ) < 0 ) return -1;
        len = ( ( hdr[1] & 1 ) << 16 ) | ( hdr[2] << 8 ) | hdr[3];
        if ( hdr[0] == 0x81 ) {                         /* SESSION REQUEST */
            if ( len > 0 ) { if ( len > SRV_IN ) return -1; if ( read_n( c, c->in, len ) < 0 ) return -1; }
            { uint8_t ok[4]; ok[0] = 0x82; ok[1] = 0; ok[2] = 0; ok[3] = 0; if ( send_all( c, ok, 4 ) < 0 ) return -1; }
            continue;
        }
        if ( len == 0 ) continue;
        if ( len > SRV_IN ) return -1;
        if ( read_n( c, c->in, len ) < 0 ) return -1;
        return len;
    }
}

/* an NT status as a LAN Manager client reads it: the DOS error class in
   the low byte, the code in the high word */
static uint32_t dos_status( uint32_t nt )
{
    uint32_t cls = 1, code;
    switch ( nt ) {
    case 0:            return 0;
    case 0xC0000034UL: code = 2;   break;      /* file not found */
    case 0xC000003AUL: code = 3;   break;      /* path not found */
    case 0xC0000008UL: code = 6;   break;      /* bad handle */
    case 0xC0000022UL: code = 5;   break;      /* access denied */
    case 0xC0000035UL: code = 80;  break;      /* the file exists */
    case 0xC000011FUL: code = 4;   break;      /* too many open files */
    case 0xC0000033UL: code = 123; break;      /* a bad name */
    case 0x80000006UL: code = 18;  break;      /* no more files */
    case 0xC0000002UL: code = 1;   break;      /* not done here */
    default:           cls = 2; code = 1; break;   /* ERRSRV: an error */
    }
    return cls | ( code << 16 );
}

/* a back end's failure (minus DOS's error code, or -1: SMBSRV.H) as the
   NT status that says it; 'other' when the code is not one of these.
   Until 2026-11-30 every failed open, delete, MD, RD and rename said
   "file not found", so a read-only file opened for writing, a directory
   made twice and a file kept by its attribute all read as missing. */
static uint32_t nt_of( int rc, uint32_t other )
{
    switch ( -rc ) {
    case 2:  return 0xC0000034UL;              /* no such file */
    case 3:  return 0xC000003AUL;              /* no such path */
    case 4:  return 0xC000011FUL;              /* too many open files */
    case 5:  return 0xC0000022UL;              /* refused */
    case 80: return 0xC0000035UL;              /* the file is there */
    default: return other;
    }
}

/* an answer's SMB header at c->out + 4, through its WordCount: echoes
   tid/uid/pid/mid, the status in the dialect's form.  Returns the
   header's start */
static uint8_t *reply_head( srv_conn *c, int cmd, uint32_t status,
                            unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid,
                            int wc )
{
    uint8_t *p = c->out + 4;            /* SMB header start */
    memset( c->out, 0, 37 );
    p[0] = 0xFF; p[1] = 'S'; p[2] = 'M'; p[3] = 'B';
    p[4] = (uint8_t)cmd;
    put32( p + 5, c->lm ? dos_status( status ) : status );
    p[9] = 0x88;                        /* Flags: reply + case-insensitive */
    put16( p + 10, c->lm ? 0 : 0x4001 );   /* Flags2: LONG_NAMES | NT_STATUS */
    put16( p + 24, tid );
    put16( p + 26, pid );
    put16( p + 28, uid );
    put16( p + 30, mid );
    p[32] = (uint8_t)wc;                             /* WordCount */
    return p;
}

/* build and send a reply: echoes tid/uid/pid/mid; words+bytes already laid out */
static int reply( srv_conn *c, int cmd, uint32_t status,
                  unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid,
                  const uint8_t *words, int wlen,
                  const uint8_t *bytes, int blen )
{
    uint8_t *p;
    int n;
    if ( wlen < 0 || blen < 0 || wlen > 510 || blen > 0xFFFF || 4 + 33 + wlen + 2 + blen > SRV_OUT ) return -1;
    p = reply_head( c, cmd, status, tid, uid, pid, mid, wlen / 2 );
    if ( wlen ) memcpy( p + 33, words, (unsigned)wlen );
    put16( p + 33 + wlen, (unsigned int)blen );      /* ByteCount */
    /* a listing is built where its bytes go: no copy onto itself */
    if ( blen && bytes != p + 33 + wlen + 2 ) memcpy( p + 33 + wlen + 2, bytes, (unsigned)blen );
    n = 4 + 32 + 1 + wlen + 2 + blen;
    c->out[0] = 0; c->out[1] = 0;
    put16( c->out + 2, 0 );
    c->out[2] = (uint8_t)( ( n - 4 ) >> 8 );
    c->out[3] = (uint8_t)( n - 4 );
    return send_all( c, c->out, n );
}

/* a reply with no words and no bytes: an error, or a bare "done" */
static void reply0( srv_conn *c, int cmd, uint32_t status,
                    unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    reply( c, cmd, status, tid, uid, pid, mid, (uint8_t *)0, 0, (uint8_t *)0, 0 );
}

/* copy a leading-NUL-free ASCIIZ out of a byte field at 'bf'; -1 if the
   name does not fit 'cap' */
static int getz( const uint8_t *bf, int max, char *dst, int cap )
{
    int i = 0;
    while ( i < max && i + 1 < cap && bf[i] ) { dst[i] = (char)bf[i]; i++; }
    dst[i] = 0;
    if ( i < max && i + 1 >= cap && bf[i] ) return -1;
    return 0;
}

/* a path in the byte field after its 0x04 buffer-format byte */
static int getpath( const uint8_t *bytes, int bc, char *dst, int cap )
{
    if ( bc < 1 ) { dst[0] = 0; return -1; }
    return getz( bytes + 1, bc - 1, dst, cap );
}

/* ---- dates: DOS date/time <-> seconds since 1970 (UTIME) ---- */

static long days_from_civil( int year, int month, int day )
{
    long era; unsigned int yoe, doy, doe;
    year -= ( month <= 2 );
    era = (long)( ( year >= 0 ? year : year - 399 ) / 400 );
    yoe = (unsigned int)( year - era * 400 );
    doy = (unsigned int)( ( 153 * ( month > 2 ? month - 3 : month + 9 ) + 2 ) / 5 + day - 1 );
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}
static uint32_t dos_utime( unsigned int date, unsigned int time )
{
    int month = (int)( ( date >> 5 ) & 0x0F ), day = (int)( date & 0x1F );
    if ( date == 0 ) return 0;
    if ( month < 1 ) month = 1;
    if ( month > 12 ) month = 12;
    if ( day < 1 ) day = 1;
    return (uint32_t)days_from_civil( 1980 + (int)( ( date >> 9 ) & 0x7F ), month, day ) * 86400UL +
           ( ( time >> 11 ) & 0x1F ) * 3600UL + ( ( time >> 5 ) & 0x3F ) * 60UL + ( time & 0x1F ) * 2UL;
}
static void utime_dos( uint32_t t, unsigned int *date, unsigned int *time )
{
    long z = (long)( t / 86400UL ) + 719468L, era, doe, yoe, year, doy, mp, day, month;
    uint32_t sod = t % 86400UL;
    era = z / 146097;                                   /* t >= 0: z > 0 */
    doe = z - era * 146097;
    yoe = ( doe - doe / 1460 + doe / 36524 - doe / 146096 ) / 365;
    year = yoe + era * 400;
    doy = doe - ( 365 * yoe + yoe / 4 - yoe / 100 );
    mp = ( 5 * doy + 2 ) / 153;
    day = doy - ( 153 * mp + 2 ) / 5 + 1;
    month = mp < 10 ? mp + 3 : mp - 9;
    year += ( month <= 2 );
    if ( year < 1980 ) { year = 1980; month = 1; day = 1; sod = 0; }
    if ( year > 2107 ) { year = 2107; month = 12; day = 31; sod = 86399UL; }
    *date = (unsigned int)( ( ( year - 1980 ) << 9 ) | ( month << 5 ) | day );
    *time = (unsigned int)( ( ( sod / 3600 ) << 11 ) | ( ( ( sod % 3600 ) / 60 ) << 5 ) | ( ( sod % 60 ) / 2 ) );
}

/* ---- the DOS wildcard match a DOS redirector expects of the server ---- */

static char supper( char ch ) { return ( ch >= 'a' && ch <= 'z' ) ? (char)( ch - 32 ) : ch; }

/* an 8.3 name -> its 11-byte FCB form ("." and ".." kept as they are) */
static void name_fcb( const char *name, uint8_t *fcb )
{
    int i, pos = 0;
    const char *dot = (const char *)0, *p;
    for ( i = 0; i < 11; i++ ) fcb[i] = ' ';
    if ( name[0] == '.' ) {                             /* "." or ".." */
        for ( i = 0; i < 2 && name[i] == '.'; i++ ) fcb[i] = '.';
        return;
    }
    for ( p = name; *p; p++ ) if ( *p == '.' ) dot = p;
    for ( p = name; *p && p != dot && pos < 8; p++ ) fcb[pos++] = (uint8_t)supper( *p );
    if ( dot ) { pos = 8; for ( p = dot + 1; *p && pos < 11; p++ ) fcb[pos++] = (uint8_t)supper( *p ); }
}

/* a wildcard pattern -> its FCB form ('*' fills with '?'); returns 1 for
   a pattern that matches every name ("*", "*.*", empty) */
static int pat_fcb( const char *pat, uint8_t *fcb )
{
    int i, pos = 0;
    const char *p = pat;
    if ( pat[0] == 0 || ( pat[0] == '*' && pat[1] == 0 ) ) return 1;
    for ( i = 0; i < 11; i++ ) fcb[i] = ' ';
    while ( *p && *p != '.' ) {
        if ( *p == '*' ) { while ( pos < 8 ) fcb[pos++] = '?'; while ( *p && *p != '.' ) p++; break; }
        if ( pos < 8 ) fcb[pos++] = (uint8_t)supper( *p );
        p++;
    }
    if ( *p == '.' ) p++;
    pos = 8;
    while ( *p ) {
        if ( *p == '*' ) { while ( pos < 11 ) fcb[pos++] = '?'; break; }
        if ( pos < 11 ) fcb[pos++] = (uint8_t)supper( *p );
        p++;
    }
    return 0;
}

static int match_entry( const uint8_t *pat, int all, unsigned int sattr, const srv_dirent *de )
{
    uint8_t fcb[11];
    int i;
    if ( de->attr & 0x16UL & ~(uint32_t)sattr ) return 0;           /* H, S, D not asked for */
    if ( all ) return 1;
    name_fcb( de->name, fcb );
    for ( i = 0; i < 11; i++ ) if ( pat[i] != '?' && pat[i] != fcb[i] ) return 0;
    return 1;
}

/* ---- the per-command handlers ---- */

/* the LAN Manager dialects we answer to, oldest first */
static const char *const lm_dialects[] = {
    "LM1.2X002", "DOS LM1.2X002", "DOS LANMAN2.1", "LANMAN2.1", "Windows for Workgroups 3.1a"
};
#define LM_DIALECTS 5

static int streq( const uint8_t *a, int alen, const char *b )
{
    int i;
    for ( i = 0; i < alen && b[i]; i++ ) if ( a[i] != (uint8_t)b[i] ) return 0;
    return i == alen && b[i] == 0;
}

static void do_negotiate( srv_conn *c, const uint8_t *bytes, int bc,
                          unsigned int pid, unsigned int mid )
{
    uint8_t w[34], b[32];
    int nt = -1, lm = -1, o = 0, i = 0, k, bn;
    static const uint8_t chal[8] = { 0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88 };

    /* NT LM 0.12 when offered, else the newest LAN Manager dialect */
    while ( o < bc && bytes[o] == 0x02 ) {
        int z = o + 1;
        while ( z < bc && bytes[z] ) z++;
        if ( streq( bytes + o + 1, z - o - 1, "NT LM 0.12" ) ) nt = i;
        for ( k = 0; k < LM_DIALECTS; k++ ) if ( streq( bytes + o + 1, z - o - 1, lm_dialects[k] ) ) lm = i;
        i++; o = z + 1;
    }
    memcpy( b, chal, 8 );
    bn = 8;
    memset( w, 0, sizeof( w ) );
    if ( nt >= 0 ) {
        { static const char *dom = "WORKGROUP"; int n; for ( n = 0; dom[n]; n++ ) b[bn++] = (uint8_t)dom[n]; b[bn++] = 0; }
        put16( w + 0, (unsigned int)nt );            /* DialectIndex */
        w[2] = 0x03;                                 /* SecurityMode: user + challenge */
        put16( w + 3, 1 );                           /* MaxMpxCount */
        put16( w + 5, 1 );                           /* MaxNumberVcs */
        put32( w + 7, SRV_MAXBUF );                  /* MaxBufferSize */
        put32( w + 11, 65535 );                      /* MaxRawSize */
        put32( w + 15, 0 );                          /* SessionKey */
        put32( w + 19, 0x10UL | 0x40UL | 0x08UL |    /* Caps: NT_SMBS|NT_STATUS|LARGE_FILES */
                       CAP_LARGE_READX | CAP_LARGE_WRITEX );    /* SRV_IN, SRV_OUT */
        put32( w + 23, 0 ); put32( w + 27, 0 );      /* SystemTime (0) */
        put16( w + 31, 0 );                          /* ServerTimeZone */
        w[33] = 8;                                   /* EncryptionKeyLength */
        reply( c, 0x72, 0, 0, 0, pid, mid, w, 34, b, bn );
    } else if ( lm >= 0 ) {
        c->lm = 1;
        put16( w + 0, (unsigned int)lm );            /* DialectIndex */
        put16( w + 2, 0x0003 );                      /* SecurityMode: user + challenge */
        put16( w + 4, SRV_MAXBUF );                  /* MaxBufferSize */
        put16( w + 6, 1 );                           /* MaxMpxCount */
        put16( w + 8, 1 );                           /* MaxNumberVcs */
        put16( w + 10, 0 );                          /* RawMode: none */
        put32( w + 12, 0 );                          /* SessionKey */
        put16( w + 18, 0x0021 );                     /* ServerDate: 1980-01-01; time, zone 0 */
        put16( w + 22, 8 );                          /* EncryptionKeyLength */
        reply( c, 0x72, 0, 0, 0, pid, mid, w, 26, b, bn );   /* the key alone, as WfW's own */
    } else {
        put16( w + 0, 0xFFFF );                      /* none of them */
        reply( c, 0x72, 0, 0, 0, pid, mid, w, 2, (uint8_t *)0, 0 );
    }
}

static int alloc_fid( srv_conn *c, int vh )
{
    int i;
    for ( i = 0; i < SRV_FIDS; i++ ) if ( !c->fid[i].used ) { c->fid[i].used = 1; c->fid[i].vh = vh; c->fid[i].pos = 0; return i + 1; }
    return 0;
}

/* the open file a FID word names, or -1 */
static int fid_index( srv_conn *c, unsigned int fid )
{
    if ( fid < 1 || fid > SRV_FIDS || !c->fid[fid - 1].used ) return -1;
    return (int)fid - 1;
}

/* close a search's iterator; the search may go on (the directory is
   opened again when it does) */
static void srch_stop( srv_conn *c, srv_srch *h )
{
    if ( h->it != (void *)0 ) c->fs->vfindclose( c->fsctx, h->it );
    h->it = (void *)0;
}

/* the search 'i' of a table of 'n' that are 'size' bytes apart, each
   beginning with its srv_srch (srv_slot, srv_find) */
static srv_srch *srch_at( srv_srch *first, int i, unsigned int size )
{
    return (srv_srch *)( (uint8_t *)first + (unsigned int)i * size );
}

/* the place for a new search in such a table: a free one, else the one
   asked least recently */
static int srch_pick( srv_srch *first, int n, unsigned int size )
{
    int i, pick = 0;
    for ( i = 0; i < n; i++ ) {
        if ( !srch_at( first, i, size )->live ) return i;
        if ( srch_at( first, i, size )->used < srch_at( first, pick, size )->used ) pick = i;
    }
    return pick;
}

/* the number for a new search in such a table: the one after '*last',
   1..65535, that no live search of the table has.  The new search's
   place is free already, so at most n - 1 numbers are taken */
static unsigned int srch_number( unsigned int *last, srv_srch *first, int n, unsigned int size )
{
    int i, taken;
    do {
        *last = *last % 0xFFFFu + 1;
        taken = 0;
        for ( i = 0; i < n; i++ ) {
            if ( srch_at( first, i, size )->live && srch_at( first, i, size )->gen == *last ) taken = 1;
        }
    } while ( taken );
    return *last;
}

/* a new search's directory, pattern and attributes from the client's
   "dir\pattern" (299 characters at most: getz's cap) */
static void srch_set( srv_srch *h, const char *spec, unsigned int sattr )
{
    int i, cut = -1;
    for ( i = 0; spec[i]; i++ ) if ( spec[i] == '\\' || spec[i] == '/' ) cut = i;
    if ( cut <= 0 ) { h->dir[0] = '\\'; h->dir[1] = 0; }
    else { for ( i = 0; i < cut; i++ ) h->dir[i] = spec[i]; h->dir[i] = 0; }
    memset( h->pat, '?', sizeof( h->pat ) );     /* what a SEARCH key shows of "*" */
    h->all = pat_fcb( spec + cut + 1, h->pat );
    h->sattr = sattr;
}

/* end a TRANS2 search: its iterator, the entry it held, its SID */
static void find_close( srv_conn *c, srv_find *f )
{
    srch_stop( c, &f->h );
    f->hold = 0;
    f->h.live = 0;
}

/* the TRANS2 search a SID names, or NULL when none does */
static srv_find *find_by_sid( srv_conn *c, unsigned int sid )
{
    int i;
    for ( i = 0; i < SRV_FINDS; i++ ) if ( c->f[i].h.live && c->f[i].h.gen == sid ) return &c->f[i];
    return (srv_find *)0;
}

/* end a SEARCH slot's search: no key of it is taken any more */
static void slot_close( srv_conn *c, int slot )
{
    srch_stop( c, &c->q[slot].h );
    c->q[slot].h.live = 0;
    c->q[slot].kept = 0;
}

/* the kept answer's first 'from' entries dropped: the rest moved down to
   the start of last[] */
static void slot_drop( srv_slot *s, int from )
{
    int i, len = ( s->kept - from ) * SEARCH_ENTRY;
    uint8_t *dst = s->last;
    const uint8_t *src = s->last + from * SEARCH_ENTRY;

    for ( i = 0; i < len; i++ ) dst[i] = src[i];
    s->kept -= from;
    s->base += from;
}

/* close what the client left open */
static void close_all( srv_conn *c )
{
    int i;
    for ( i = 0; i < SRV_FIDS; i++ ) if ( c->fid[i].used ) { c->fs->vclose( c->fsctx, c->fid[i].vh ); c->fid[i].used = 0; }
    for ( i = 0; i < SRV_FINDS; i++ ) find_close( c, &c->f[i] );
    for ( i = 0; i < SEARCH_SLOTS; i++ ) slot_close( c, i );
}

static void do_open( srv_conn *c, const uint8_t *words, const uint8_t *bytes, int bc,
                     unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    unsigned int access = get16( words + 6 );
    unsigned int openfn = get16( words + 16 );
    char path[300];
    uint32_t size = 0;
    int action = 1, dispo, write, vh, fid;
    uint8_t w[30];
    srv_dirent st;

    if ( bc > 1 && bytes[0] == 0 ) { bytes++; bc--; }   /* a pad byte, as SMB1.C sent until the LAN Manager work */
    if ( getz( bytes, bc, path, sizeof( path ) ) < 0 ) {
        reply0( c, 0x2D, 0xC0000033UL, tid, uid, pid, mid );
        return;
    }
    /* OpenFunction: bit 4 makes a file that is not there; bits 0-1 say what
       happens to one that is - 0 the open fails, 1 it is opened, 2 it is
       emptied.  As NT's CreateDisposition (SMBSRV.H); 0 is "fail both
       ways", which asks for nothing.  Until 2026-11-30 "create only" (5Bh,
       716Ch 10h) opened a file that was there, and "empty only" (716Ch 02h)
       neither emptied it nor failed when it was missing. */
    {
        static const int dispo_of[2][4] = { { 0, 1, 4, 0 }, { 2, 3, 5, 0 } };
        dispo = dispo_of[ ( openfn & 0x10 ) ? 1 : 0 ][ openfn & 0x03 ];
    }
    if ( dispo == 0 ) { reply0( c, 0x2D, 0xC0000002UL, tid, uid, pid, mid ); return; }
    write = ( access & 0x7 ) ? 1 : 0;

    vh = c->fs->vopen( c->fsctx, path, write, dispo, &size, &action );
    if ( vh < 0 ) { reply0( c, 0x2D, nt_of( vh, 0xC0000034UL ), tid, uid, pid, mid ); return; }
    fid = alloc_fid( c, vh );
    if ( fid == 0 ) { c->fs->vclose( c->fsctx, vh ); reply0( c, 0x2D, 0xC000011FUL, tid, uid, pid, mid ); return; }

    memset( w, 0, sizeof( w ) );
    w[0] = 0xFF;                                 /* AndXCommand none */
    put16( w + 4, (unsigned int)fid );           /* FID */
    put16( w + 6, 0x20 );                        /* FileAttributes = archive */
    if ( c->fs->vfstat( c->fsctx, vh, &st ) == 0 )
        put32( w + 8, dos_utime( st.dosdate, st.dostime ) );   /* LastWriteTime */
    put32( w + 12, size );                       /* DataSize */
    put16( w + 16, access & 0x7 );               /* GrantedAccess */
    put16( w + 22, (unsigned int)action );       /* Action */
    reply( c, 0x2D, 0, tid, uid, pid, mid, w, 30, (uint8_t *)0, 0 );
}

static void do_read( srv_conn *c, const uint8_t *words,
                     unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    int fx = fid_index( c, get16( words + 4 ) );
    uint32_t off = get32( words + 6 );           /* low 32 (files here fit) */
    int maxc = (int)get16( words + 10 );
    uint8_t *p;
    int n, total;

    if ( fx < 0 ) { reply0( c, 0x2E, 0xC0000008UL, tid, uid, pid, mid ); return; }
    if ( maxc > SRV_OUT - 128 ) maxc = SRV_OUT - 128;  /* 64K-1 fits: CAP_LARGE_READX */

    /* lay out the reply and read straight into the data offset (60), so
       the payload needs no copy: hdr 32 + wc 1 + words 24 + bc 2 + pad 1 */
    p = reply_head( c, 0x2E, 0, tid, uid, pid, mid, 12 );
    memset( p + 33, 0, 27 );                     /* the words, ByteCount and pad */
    p[33] = 0xFF;                                /* AndXCommand none */

    n = c->fs->vread( c->fsctx, c->fid[fx].vh, off, p + 60, maxc );
    if ( n < 0 ) n = 0;
    c->fid[fx].pos = off + (uint32_t)n;

    put16( p + 43, (unsigned int)( n & 0xFFFF ) );         /* DataLength (words+10) */
    put16( p + 45, 60 );                                   /* DataOffset (words+12) */
    if ( !c->lm ) put16( p + 47, (unsigned int)( ( n >> 16 ) & 0xFFFF ) );   /* DataLengthHigh */
    put16( p + 57, (unsigned int)( n + 1 > 0xFFFF ? 0xFFFF : n + 1 ) );   /* ByteCount = pad +
                                                              data (a 64K-1 read's
                                                              does not fit: DataLength
                                                              says it) */

    total = 4 + 60 + n;
    c->out[0] = 0; c->out[1] = (uint8_t)( ( ( total - 4 ) >> 16 ) & 1 );
    c->out[2] = (uint8_t)( ( total - 4 ) >> 8 );
    c->out[3] = (uint8_t)( total - 4 );
    send_all( c, c->out, total );
}

static void do_write( srv_conn *c, const uint8_t *words, int wc, const uint8_t *smb,
                      unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    int fx = fid_index( c, get16( words + 4 ) );
    uint32_t off = get32( words + 6 );
    int dlen = (int)get16( words + 20 ) | ( (int)get16( words + 18 ) << 16 );
    int doff = (int)get16( words + 22 );
    uint8_t w[12];
    int n;

    if ( fx < 0 ) { reply0( c, 0x2F, 0xC0000008UL, tid, uid, pid, mid ); return; }
    if ( wc < 14 ) dlen &= 0xFFFF;               /* LAN Manager: words+18 is reserved */
    if ( doff < 32 || doff > c->inlen ) { doff = c->inlen; dlen = 0; }   /* untrusted offset */
    if ( dlen < 0 ) dlen = 0;
    if ( dlen > c->inlen - doff ) dlen = c->inlen - doff;
    n = c->fs->vwrite( c->fsctx, c->fid[fx].vh, off, smb + doff, dlen );
    if ( n < 0 ) n = 0;
    c->fid[fx].pos = off + (uint32_t)n;

    memset( w, 0, sizeof( w ) );
    w[0] = 0xFF;
    put16( w + 4, (unsigned int)( n & 0xFFFF ) );    /* Count */
    if ( !c->lm ) put16( w + 8, (unsigned int)( ( n >> 16 ) & 0xFFFF ) );   /* CountHigh: a
                                                        write past 64K (CAP_LARGE_WRITEX) */
    reply( c, 0x2F, 0, tid, uid, pid, mid, w, 12, (uint8_t *)0, 0 );
}

/* CLOSE: a LastWriteTime other than 0 and -1 is set on the file first */
static void do_close( srv_conn *c, const uint8_t *words, int wc,
                      unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    int fx = fid_index( c, get16( words ) );
    if ( fx >= 0 ) {
        uint32_t t = ( wc >= 3 ) ? get32( words + 2 ) : 0;
        if ( t != 0 && t != 0xFFFFFFFFUL ) {
            unsigned int date, time;
            utime_dos( t, &date, &time );
            c->fs->vsettime( c->fsctx, c->fid[fx].vh, date, time );
        }
        c->fs->vclose( c->fsctx, c->fid[fx].vh );
        c->fid[fx].used = 0;
    }
    reply0( c, 0x04, 0, tid, uid, pid, mid );
}

/* where send_trans2 puts an answer's data after 'plen' bytes of
   parameters: a listing is built there, so it is not copied */
static uint8_t *trans2_data( srv_conn *c, int plen )
{
    int base = 32 + 1 + 20 + 2, afterp = base + ( ( -base ) & 3 ) + plen;
    return c->out + 4 + afterp + ( ( -afterp ) & 3 );
}

static void send_trans2( srv_conn *c, unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid,
                         const uint8_t *parm, int plen, const uint8_t *data, int dlen )
{
    uint8_t w[20];
    uint8_t *bp;
    int base = 32 + 1 + 20 + 2, ppad, poff, afterp, dpad, doff, blen;

    ppad = ( -base ) & 3; poff = base + ppad;
    afterp = poff + plen;
    dpad = ( -afterp ) & 3; doff = afterp + dpad;

    memset( w, 0, sizeof( w ) );
    put16( w + 0, (unsigned int)plen );          /* TotalParameterCount */
    put16( w + 2, (unsigned int)dlen );          /* TotalDataCount */
    put16( w + 6, (unsigned int)plen );          /* ParameterCount */
    put16( w + 8, (unsigned int)poff );          /* ParameterOffset */
    put16( w + 12, (unsigned int)dlen );         /* DataCount */
    put16( w + 14, (unsigned int)doff );         /* DataOffset */

    blen = ppad + plen + dpad + dlen;
    bp = c->out + 4 + 33 + 20 + 2;               /* where bytes go (after wc+words+bc) */
    memset( bp, 0, ppad );
    memcpy( bp + ppad, parm, (unsigned)plen );
    memset( bp + ppad + plen, 0, dpad );
    if ( data != bp + ppad + plen + dpad ) memcpy( bp + ppad + plen + dpad, data, (unsigned)dlen );
    reply( c, 0x32, 0, tid, uid, pid, mid, w, 20, bp, blen );
}

/* the size of an entry before its name, at the info levels a listing
   answers: 0x101 (DIRECTORY), 0x102 (FULL_DIRECTORY: EaSize at 64) and
   0x104 (BOTH_DIRECTORY: EaSize, then the short name's length at 68 and
   its 24 bytes at 70).  0 for a level not answered.  Level 1 is laid out
   apart.  Every level once got 0x101's layout, so a client that asked
   for 0x104 - SMBFS.SYS does - read the short name 6 bytes into the long
   one and the long name past it */
static int level_fixed( int level )
{
    if ( level == 0x101 ) return 64;
    if ( level == 0x102 ) return 68;
    if ( level == 0x104 ) return 94;
    return 0;
}

/* the search's next entry into *de: the one held back, or the iterator's.
   0 when the directory has run out */
static int next_entry( srv_conn *c, srv_find *f, srv_dirent **de, srv_dirent *buf )
{
    if ( f->hold ) {
        f->hold = 0;
        *de = &f->held;
        return 1;
    }
    *de = buf;
    return c->fs->vfindnext( c->fsctx, f->h.it, buf );
}

/* keep an entry read but not sent for the search's next answer */
static void hold_entry( srv_find *f, const srv_dirent *de )
{
    if ( de != &f->held ) memcpy( &f->held, de, sizeof( f->held ) );
    f->hold = 1;
}

/* list the search's directory into 'data' from its f->sent'th match on:
   at most 'maxcount' entries and 'cap' bytes, at info level 1 (with the
   resume key when 'keys'), 0x101, 0x102 or 0x104.  Returns the byte
   length; *cnt is the count (-1 when the directory is not there), *eos 1
   when the directory ran out, *lastname the last entry's name offset.
   The search's iterator goes on when it stands at f->sent; otherwise the
   directory is opened again and that many matches are stepped over.  The
   caller ends the search at *eos. */
static int build_listing( srv_conn *c, srv_find *f, int level, int keys, uint8_t *data, int cap,
                          int maxcount, int *cnt, int *eos, int *lastname )
{
    int off = 0, count = 0, last = -1, skip = 0, fixed = level_fixed( level );
    srv_dirent buf, *de;

    *eos = 1; *lastname = 0;
    if ( f->h.it == (void *)0 || f->h.at != f->sent ) {
        srch_stop( c, &f->h );
        f->hold = 0;
        f->h.it = c->fs->vfindopen( c->fsctx, f->h.dir );
        if ( f->h.it == (void *)0 ) { *cnt = -1; return 0; }
        skip = f->sent;
    }
    while ( next_entry( c, f, &de, &buf ) ) {
        int namelen, entry, pad = 0, at;
        namelen = slen( de->name );
        if ( !match_entry( f->h.pat, f->h.all, f->h.sattr, de ) ) continue;
        if ( level == 1 && namelen > 255 ) continue;     /* level 1 counts it in a byte;
                                                            before the skip, so a resume
                                                            counts the same entries */
        if ( skip > 0 ) { skip--; continue; }
        if ( count >= maxcount ) { hold_entry( f, de ); *eos = 0; break; }
        if ( level == 1 ) {
            entry = ( keys ? 27 : 23 ) + namelen + 1;
        } else {
            entry = fixed + namelen + 1;
            pad = ( -entry ) & 3;
        }
        if ( off + entry + pad > cap ) { hold_entry( f, de ); *eos = 0; break; }
        at = off;
        if ( level == 1 ) {
            uint8_t *e = data + off;
            if ( keys ) { put32( e, (uint32_t)( f->sent + count + 1 ) ); e += 4; }         /* ResumeKey */
            put16( e + 0, de->dosdate );  put16( e + 2, de->dostime );   /* Creation */
            put16( e + 4, de->dosdate );  put16( e + 6, de->dostime );   /* LastAccess */
            put16( e + 8, de->dosdate );  put16( e + 10, de->dostime );  /* LastWrite */
            put32( e + 12, de->size );                                   /* DataSize */
            put32( e + 16, ( de->size + 511 ) & ~511UL );                /* AllocationSize */
            put16( e + 20, (unsigned int)( de->attr & 0x37 ) );          /* Attributes */
            e[22] = (uint8_t)namelen;                                    /* FileNameLength */
            memcpy( e + 23, de->name, (unsigned)( namelen + 1 ) );       /* the name and its NUL */
            *lastname = (int)( ( e + 23 ) - data );
        } else {
            /* EaSize 0; at 0x104 a short name length of 0 - the back end's
               names are the on-disk ones, which are short already, as NTFS
               leaves it for a name that is 8.3 */
            memset( data + off, 0, (unsigned)fixed );
            put32( data + off + 8,  de->ft_lo ); put32( data + off + 12, de->ft_hi ); /* Creation */
            put32( data + off + 16, de->ft_lo ); put32( data + off + 20, de->ft_hi ); /* Access */
            put32( data + off + 24, de->ft_lo ); put32( data + off + 28, de->ft_hi ); /* Write */
            put32( data + off + 32, de->ft_lo ); put32( data + off + 36, de->ft_hi ); /* Change */
            put32( data + off + 40, de->size ); put32( data + off + 44, 0 );          /* EndOfFile */
            put32( data + off + 48, ( de->size + 511 ) & ~511UL ); put32( data + off + 52, 0 );
            put32( data + off + 56, de->attr );                                       /* ExtFileAttributes */
            put32( data + off + 60, (uint32_t)namelen );                              /* FileNameLength */
            memcpy( data + off + fixed, de->name, (unsigned)( namelen + 1 ) );
            memset( data + off + fixed + namelen + 1, 0, (unsigned)pad );
            put32( data + off, (uint32_t)( entry + pad ) );                           /* NextEntryOffset */
            *lastname = off + fixed;
        }
        last = at;
        off += entry + pad;
        count++;
    }
    if ( level != 1 && last >= 0 ) put32( data + last, 0 );   /* the last entry: NextEntryOffset 0 */
    f->sent += count;
    f->h.at = f->sent;
    *cnt = count;
    return off;
}

static void do_trans2( srv_conn *c, const uint8_t *words, int wc, const uint8_t *smb,
                       unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    int poff, pcnt, setup, maxdata, cap;
    const uint8_t *parm;
    uint8_t *data;

    /* the client's offsets are untrusted: keep the parameter block inside
       the received message */
    if ( wc < 15 ) { reply0( c, 0x32, 0xC0000002UL, tid, uid, pid, mid ); return; }
    poff = (int)get16( words + 20 );
    pcnt = (int)get16( words + 18 );
    setup = (int)get16( words + 28 );
    maxdata = (int)get16( words + 6 );
    parm = smb + poff;
    if ( poff < 32 || pcnt < 0 || poff + pcnt > c->inlen ) {
        reply0( c, 0x32, 0xC0000002UL, tid, uid, pid, mid );
        return;
    }
    /* the reply's data fits what the client takes and what it can hold */
    cap = SRV_TRANS;
    if ( cap > maxdata ) cap = maxdata;
    if ( cap > c->cli_max - 80 ) cap = c->cli_max - 80;
    if ( cap < 0 ) cap = 0;

    if ( setup == 1 && pcnt >= 12 ) {             /* FIND_FIRST2 */
        char spec[300];
        int cnt, eos, lastname, dlen, level = (int)get16( parm + 6 );
        int flags = (int)get16( parm + 4 ), want = (int)get16( parm + 2 );
        uint8_t rparm[10];
        srv_find *f;
        if ( getz( parm + 12, pcnt - 12, spec, sizeof( spec ) ) < 0 ) { reply0( c, 0x32, 0xC0000033UL, tid, uid, pid, mid ); return; }
        if ( level != 1 && level_fixed( level ) == 0 ) {   /* STATUS_INVALID_LEVEL */
            reply0( c, 0x32, 0xC0000148UL, tid, uid, pid, mid );
            return;
        }
        /* a new search, with a SID no live search has: a free place, else
           the one asked least recently, whose search ends */
        f = &c->f[srch_pick( &c->f[0].h, SRV_FINDS, sizeof( srv_find ) )];
        find_close( c, f );
        srch_set( &f->h, spec, get16( parm + 0 ) );
        f->h.gen = srch_number( &c->fgen, &c->f[0].h, SRV_FINDS, sizeof( srv_find ) );
        f->h.live = 1;
        f->h.used = ++c->qclock;
        f->h.at = 0;
        f->sent = 0;
        if ( want <= 0 ) want = 1;
        data = trans2_data( c, 10 );              /* built where the answer carries it */
        dlen = build_listing( c, f, level, flags & 0x04, data, cap, want, &cnt, &eos, &lastname );
        /* it ends at its end, on "close after this request", and when the
           answer gives the client no SID */
        if ( eos || ( flags & 0x01 ) || cnt <= 0 ) find_close( c, f );
        if ( cnt < 0 ) { reply0( c, 0x32, 0xC000003AUL, tid, uid, pid, mid ); return; }
        if ( cnt == 0 && c->lm ) { reply0( c, 0x32, 0x80000006UL, tid, uid, pid, mid ); return; }   /* DOS: no more files */
        /* NOTHING MATCHED, in a directory that is there: STATUS_NO_SUCH_FILE,
           as Windows and Samba answer.  This answered success with no
           entries, so the rig's own server never showed what a client does
           with Windows' answer: the PM-DOS client before 2026-12-06 said
           "path not found" (3) for a missing name on Windows, and now says
           2 on both */
        if ( cnt == 0 ) { reply0( c, 0x32, 0xC000000FUL, tid, uid, pid, mid ); return; }
        put16( rparm + 0, f->h.gen );             /* SID */
        put16( rparm + 2, (unsigned int)cnt );    /* SearchCount */
        put16( rparm + 4, (unsigned int)eos );    /* EndOfSearch */
        put16( rparm + 6, 0 );                    /* EaErrorOffset */
        put16( rparm + 8, (unsigned int)lastname );
        send_trans2( c, tid, uid, pid, mid, rparm, 10, data, dlen );
    } else if ( setup == 2 && pcnt >= 12 ) {      /* FIND_NEXT2 */
        int cnt, eos, lastname, dlen, level = (int)get16( parm + 4 );
        int flags = (int)get16( parm + 10 ), want = (int)get16( parm + 2 );
        uint32_t key = get32( parm + 6 );
        uint8_t rparm[8];
        srv_find *f = find_by_sid( c, get16( parm + 0 ) );
        /* a SID that names no search - it ended, was closed, or its place
           went to a newer one: "invalid handle" (to a LAN Manager client
           ERRDOS/ERRbadfid), as Windows and Samba answer */
        if ( f == (srv_find *)0 ) { reply0( c, 0x32, 0xC0000008UL, tid, uid, pid, mid ); return; }
        if ( level != 1 && level_fixed( level ) == 0 ) {
            reply0( c, 0x32, 0xC0000148UL, tid, uid, pid, mid );
            return;
        }
        if ( !( flags & 0x08 ) && key != 0 && key < 0x8000UL ) f->sent = (int)key;    /* resume after it */
        if ( want <= 0 ) want = 1;
        f->h.used = ++c->qclock;
        data = trans2_data( c, 8 );
        dlen = build_listing( c, f, level, flags & 0x04, data, cap, want, &cnt, &eos, &lastname );
        if ( eos || ( flags & 0x01 ) ) find_close( c, f );
        if ( cnt < 0 ) { reply0( c, 0x32, 0xC000003AUL, tid, uid, pid, mid ); return; }
        put16( rparm + 0, (unsigned int)cnt );    /* SearchCount */
        put16( rparm + 2, (unsigned int)eos );    /* EndOfSearch */
        put16( rparm + 4, 0 );
        put16( rparm + 6, (unsigned int)lastname );
        send_trans2( c, tid, uid, pid, mid, rparm, 8, data, dlen );
    } else {
        reply0( c, 0x32, 0xC0000002UL, tid, uid, pid, mid );
    }
}

static void do_pathop( srv_conn *c, int cmd, const uint8_t *bytes, int bc,
                       unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    char path[300];
    int rc;
    if ( getpath( bytes, bc, path, sizeof( path ) ) < 0 ) {
        reply0( c, cmd, 0xC0000033UL, tid, uid, pid, mid );
        return;
    }
    if      ( cmd == 0x06 ) rc = c->fs->vunlink( c->fsctx, path );
    else if ( cmd == 0x00 ) rc = c->fs->vmkdir( c->fsctx, path );
    else                    rc = c->fs->vrmdir( c->fsctx, path );
    reply0( c, cmd, rc == 0 ? 0 : nt_of( rc, 0xC0000034UL ), tid, uid, pid, mid );
}

/* RENAME (0x07): two 0x04-tagged paths */
static void do_rename( srv_conn *c, const uint8_t *bytes, int bc,
                       unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    char from[300], to[300];
    int n;
    if ( getpath( bytes, bc, from, sizeof( from ) ) < 0 ) { reply0( c, 0x07, 0xC0000033UL, tid, uid, pid, mid ); return; }
    n = 1 + slen( from ) + 1;                         /* past the first path's NUL */
    if ( n >= bc || getpath( bytes + n, bc - n, to, sizeof( to ) ) < 0 ) { reply0( c, 0x07, 0xC0000033UL, tid, uid, pid, mid ); return; }
    n = c->fs->vrename( c->fsctx, from, to );
    reply0( c, 0x07, n == 0 ? 0 : nt_of( n, 0xC0000034UL ), tid, uid, pid, mid );
}

/* QUERY_INFORMATION (0x08) and CHECK_DIRECTORY (0x10), by path */
static void do_qinfo( srv_conn *c, int cmd, const uint8_t *bytes, int bc,
                      unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    char path[300];
    srv_dirent de;
    uint8_t w[20];

    if ( getpath( bytes, bc, path, sizeof( path ) ) < 0 ) { reply0( c, cmd, 0xC0000033UL, tid, uid, pid, mid ); return; }
    if ( c->fs->vstat( c->fsctx, path, &de ) != 0 ) {
        reply0( c, cmd, cmd == 0x10 ? 0xC000003AUL : 0xC0000034UL, tid, uid, pid, mid );
        return;
    }
    if ( cmd == 0x10 ) {
        reply0( c, cmd, ( de.attr & 0x10 ) ? 0 : 0xC000003AUL, tid, uid, pid, mid );
        return;
    }
    memset( w, 0, sizeof( w ) );
    put16( w + 0, (unsigned int)( de.attr & 0x37 ) );           /* FileAttributes */
    put32( w + 2, dos_utime( de.dosdate, de.dostime ) );        /* LastWriteTime */
    put32( w + 6, de.size );                                    /* FileSize */
    reply( c, cmd, 0, tid, uid, pid, mid, w, 20, (uint8_t *)0, 0 );
}

/* SET_INFORMATION (0x09): the attributes (a time is not set by path) */
static void do_setinfo( srv_conn *c, const uint8_t *words, int wc, const uint8_t *bytes, int bc,
                        unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    char path[300];
    if ( wc < 1 || getpath( bytes, bc, path, sizeof( path ) ) < 0 ) { reply0( c, 0x09, 0xC0000033UL, tid, uid, pid, mid ); return; }
    {
        int rc = c->fs->vsetattr( c->fsctx, path, get16( words ) & 0x27 );
        reply0( c, 0x09, rc == 0 ? 0 : nt_of( rc, 0xC0000034UL ), tid, uid, pid, mid );
    }
}

/* QUERY_INFORMATION_DISK (0x80): four 16-bit counts, so a big disk is
   told in bigger units */
static void do_qdisk( srv_conn *c, unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    uint32_t units = 0, avail = 0, unitsize = 512, per = 1;
    uint8_t w[10];

    if ( c->fs->vdisk( c->fsctx, &units, &avail, &unitsize ) != 0 ) { reply0( c, 0x80, 0xC0000001UL, tid, uid, pid, mid ); return; }
    while ( unitsize >= 1024 && ( unitsize & 1 ) == 0 && per < 0x8000UL ) { unitsize >>= 1; per <<= 1; }  /* 512-byte blocks */
    while ( units > 0xFFFFUL && per < 0x8000UL ) { units >>= 1; avail >>= 1; per <<= 1; }
    if ( units > 0xFFFFUL ) units = 0xFFFFUL;
    if ( avail > units ) avail = units;
    memset( w, 0, sizeof( w ) );
    put16( w + 0, (unsigned int)units );         /* TotalUnits */
    put16( w + 2, (unsigned int)per );           /* BlocksPerUnit */
    put16( w + 4, (unsigned int)unitsize );      /* BlockSize */
    put16( w + 6, (unsigned int)avail );         /* FreeUnits */
    reply( c, 0x80, 0, tid, uid, pid, mid, w, 10, (uint8_t *)0, 0 );
}

/* SEEK (0x12): the file position the client keeps on the server */
static void do_seek( srv_conn *c, const uint8_t *words, int wc,
                     unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    int fx = ( wc >= 4 ) ? fid_index( c, get16( words ) ) : -1;
    uint32_t off, base = 0;
    uint8_t w[4];
    srv_dirent st;

    if ( fx < 0 ) { reply0( c, 0x12, 0xC0000008UL, tid, uid, pid, mid ); return; }
    off = get32( words + 4 );
    switch ( get16( words + 2 ) ) {
    case 1:  base = c->fid[fx].pos; break;
    case 2:  if ( c->fs->vfstat( c->fsctx, c->fid[fx].vh, &st ) == 0 ) base = st.size; break;
    default: base = 0; break;
    }
    c->fid[fx].pos = base + off;
    put32( w, c->fid[fx].pos );
    reply( c, 0x12, 0, tid, uid, pid, mid, w, 4, (uint8_t *)0, 0 );
}

/* QUERY_INFORMATION2 (0x23): the dates and size of an open file */
static void do_qinfo2( srv_conn *c, const uint8_t *words, int wc,
                       unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    int fx = ( wc >= 1 ) ? fid_index( c, get16( words ) ) : -1;
    srv_dirent st;
    uint8_t w[22];

    if ( fx < 0 || c->fs->vfstat( c->fsctx, c->fid[fx].vh, &st ) != 0 ) { reply0( c, 0x23, 0xC0000008UL, tid, uid, pid, mid ); return; }
    memset( w, 0, sizeof( w ) );
    put16( w + 0, st.dosdate );  put16( w + 2, st.dostime );     /* Creation */
    put16( w + 4, st.dosdate );  put16( w + 6, st.dostime );     /* LastAccess */
    put16( w + 8, st.dosdate );  put16( w + 10, st.dostime );    /* LastWrite */
    put32( w + 12, st.size );                                    /* FileDataSize */
    put32( w + 16, ( st.size + 511 ) & ~511UL );                 /* FileAllocationSize */
    put16( w + 20, 0x20 );                                       /* FileAttributes */
    reply( c, 0x23, 0, tid, uid, pid, mid, w, 22, (uint8_t *)0, 0 );
}

/* SET_INFORMATION2 (0x22): the last-write date and time of an open file */
static void do_setinfo2( srv_conn *c, const uint8_t *words, int wc,
                         unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    int fx = ( wc >= 7 ) ? fid_index( c, get16( words ) ) : -1;
    if ( fx < 0 ) { reply0( c, 0x22, 0xC0000008UL, tid, uid, pid, mid ); return; }
    if ( get16( words + 10 ) != 0 )
        c->fs->vsettime( c->fsctx, c->fid[fx].vh, get16( words + 10 ), get16( words + 12 ) );
    reply0( c, 0x22, 0, tid, uid, pid, mid );
}

/* ---- the core commands a DOS redirector (WfW 3.11's) sends ---- */

/* open a file for the core OPEN / CREATE / CREATE_NEW; the FID, or 0 with
   *status set */
static int core_open( srv_conn *c, const char *path, int write, int dispo,
                      uint32_t *size, uint32_t *status )
{
    int action = 1, vh, fid;
    vh = c->fs->vopen( c->fsctx, path, write, dispo, size, &action );
    if ( vh < 0 ) { *status = nt_of( vh, 0xC0000034UL ); return 0; }
    fid = alloc_fid( c, vh );
    if ( fid == 0 ) { c->fs->vclose( c->fsctx, vh ); *status = 0xC000011FUL; return 0; }
    *status = 0;
    return fid;
}

/* OPEN (0x02), CREATE (0x03), CREATE_NEW (0x0F) */
static void do_core_open( srv_conn *c, int cmd, const uint8_t *words, int wc,
                          const uint8_t *bytes, int bc,
                          unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    char path[300];
    uint32_t size = 0, status;
    unsigned int access = ( wc >= 1 ) ? get16( words ) : 0;
    int fid;
    srv_dirent st;
    uint8_t w[14];

    if ( getpath( bytes, bc, path, sizeof( path ) ) < 0 ) { reply0( c, cmd, 0xC0000033UL, tid, uid, pid, mid ); return; }
    if ( cmd == 0x02 )      fid = core_open( c, path, ( access & 0x7 ) ? 1 : 0, 1, &size, &status );
    else if ( cmd == 0x0F ) fid = core_open( c, path, 1, 2, &size, &status );   /* only a new one */
    else                    fid = core_open( c, path, 1, 5, &size, &status );
    if ( fid == 0 ) { reply0( c, cmd, status, tid, uid, pid, mid ); return; }

    memset( w, 0, sizeof( w ) );
    put16( w + 0, (unsigned int)fid );                          /* FID */
    if ( cmd != 0x02 ) { reply( c, cmd, 0, tid, uid, pid, mid, w, 2, (uint8_t *)0, 0 ); return; }
    put16( w + 2, 0x20 );                                       /* FileAttributes */
    if ( c->fs->vfstat( c->fsctx, c->fid[fid - 1].vh, &st ) == 0 )
        put32( w + 4, dos_utime( st.dosdate, st.dostime ) );   /* LastWriteTime */
    put32( w + 8, size );                                       /* FileSize */
    put16( w + 12, access & 0x7 );                              /* AccessMode */
    reply( c, cmd, 0, tid, uid, pid, mid, w, 14, (uint8_t *)0, 0 );
}

/* READ (0x0A): read straight into the reply's data, at offset 48 (header
   32, wc 1, five words, bc 2, buffer format 1, length 2) */
static void do_core_read( srv_conn *c, const uint8_t *words, int wc,
                          unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    int fx = ( wc >= 5 ) ? fid_index( c, get16( words ) ) : -1;
    int maxc, n, total;
    uint32_t off;
    uint8_t *p;

    if ( fx < 0 ) { reply0( c, 0x0A, 0xC0000008UL, tid, uid, pid, mid ); return; }
    maxc = (int)get16( words + 2 );
    off = get32( words + 4 );
    if ( maxc > 0xFFFF - 48 ) maxc = 0xFFFF - 48;    /* the answer's lengths are
                                                        words, its own too */

    p = reply_head( c, 0x0A, 0, tid, uid, pid, mid, 5 );
    memset( p + 33, 0, 15 );                     /* the words, ByteCount, format, length */

    n = c->fs->vread( c->fsctx, c->fid[fx].vh, off, p + 48, maxc );
    if ( n < 0 ) n = 0;
    c->fid[fx].pos = off + (uint32_t)n;

    put16( p + 33, (unsigned int)n );            /* Count */
    put16( p + 43, (unsigned int)( n + 3 ) );    /* ByteCount */
    p[45] = 0x01;                                /* buffer format: data block */
    put16( p + 46, (unsigned int)n );

    total = 4 + 48 + n;
    c->out[0] = 0; c->out[1] = 0;
    c->out[2] = (uint8_t)( ( total - 4 ) >> 8 );
    c->out[3] = (uint8_t)( total - 4 );
    send_all( c, c->out, total );
}

/* WRITE (0x0B): a count of 0 cuts (or grows) the file at the offset */
static void do_core_write( srv_conn *c, const uint8_t *words, int wc,
                           const uint8_t *bytes, int bc,
                           unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    int fx = ( wc >= 5 ) ? fid_index( c, get16( words ) ) : -1;
    int count, n;
    uint32_t off;
    uint8_t w[2];

    if ( fx < 0 ) { reply0( c, 0x0B, 0xC0000008UL, tid, uid, pid, mid ); return; }
    count = (int)get16( words + 2 );
    off = get32( words + 4 );
    if ( bc < 3 ) count = 0;
    else {
        if ( count > (int)get16( bytes + 1 ) ) count = (int)get16( bytes + 1 );
        if ( count > bc - 3 ) count = bc - 3;
    }
    n = c->fs->vwrite( c->fsctx, c->fid[fx].vh, off, bytes + 3, count );
    if ( n < 0 ) { reply0( c, 0x0B, 0xC0000022UL, tid, uid, pid, mid ); return; }
    c->fid[fx].pos = off + (uint32_t)n;
    put16( w, (unsigned int)n );
    reply( c, 0x0B, 0, tid, uid, pid, mid, w, 2, (uint8_t *)0, 0 );
}

/* SEARCH (0x81) and FCLOSE (0x84).  A search is resumed by the 21-byte key
   of an entry it gave: byte 1 its slot, 2..12 the pattern, 13..14 the
   matches given up to that entry, 15..16 the search's number, 17..20 the
   client's own state, given back as it came. */
static void do_search( srv_conn *c, int cmd, const uint8_t *words, int wc,
                       const uint8_t *bytes, int bc,
                       unsigned int tid, unsigned int uid, unsigned int pid, unsigned int mid )
{
    char spec[300];
    uint8_t key[21], *out, *e;
    int maxcount, slot, count, n, i, cap, given, keylen = 0;
    unsigned int sattr;
    srv_slot *s;
    srv_dirent de;

    if ( wc < 2 || getpath( bytes, bc, spec, sizeof( spec ) ) < 0 ) { reply0( c, cmd, 0xC0000033UL, tid, uid, pid, mid ); return; }
    maxcount = (int)get16( words );
    sattr = get16( words + 2 );
    n = 1 + slen( spec ) + 1;                        /* past the name's NUL: the key block */
    memset( key, 0, sizeof( key ) );
    if ( n + 3 <= bc && bytes[n] == 0x05 ) {
        keylen = (int)get16( bytes + n + 1 );
        if ( keylen >= 21 && n + 3 + 21 <= bc ) memcpy( key, bytes + n + 3, 21 );
        else keylen = 0;
    }
    if ( cmd == 0x84 ) {                             /* FCLOSE: the key's search ends */
        uint8_t w[2], b[3];
        if ( keylen && key[1] < SEARCH_SLOTS && c->q[key[1]].h.live && get16( key + 15 ) == c->q[key[1]].h.gen ) slot_close( c, key[1] );
        put16( w, 0 ); b[0] = 0x05; b[1] = 0; b[2] = 0;
        reply( c, cmd, 0, tid, uid, pid, mid, w, 2, b, 3 );
        return;
    }
    if ( spec[0] ) {                                 /* a new search */
        if ( ( sattr & 0x08 ) != 0 ) { reply0( c, cmd, 0x80000006UL, tid, uid, pid, mid ); return; }  /* no label */
        slot = srch_pick( &c->q[0].h, SEARCH_SLOTS, sizeof( srv_slot ) );
        slot_close( c, slot );                       /* the slot's old search */
        s = &c->q[slot];
        srch_set( &s->h, spec, sattr );
        s->h.gen = srch_number( &c->qgen, &c->q[0].h, SEARCH_SLOTS, sizeof( srv_slot ) );
        s->h.live = 1;
        s->ended = 0;
        s->h.at = 0;
        s->base = 0;
        given = 0;
    } else if ( keylen ) {                           /* resume from the key */
        slot = key[1];
        if ( slot >= SEARCH_SLOTS || !c->q[slot].h.live || get16( key + 15 ) != c->q[slot].h.gen ) {
            reply0( c, cmd, 0x80000006UL, tid, uid, pid, mid );
            return;
        }
        s = &c->q[slot];
        given = (int)get16( key + 13 );
    } else {
        reply0( c, cmd, 0xC0000033UL, tid, uid, pid, mid );
        return;
    }
    s->h.used = ++c->qclock;

    /* as many as asked, as fit the client's buffer and ours, and as are kept */
    cap = ( c->cli_max - 48 ) / SEARCH_ENTRY;
    if ( cap > ( 0xFFFF - 3 ) / SEARCH_ENTRY ) cap = ( 0xFFFF - 3 ) / SEARCH_ENTRY;
    if ( maxcount > cap ) maxcount = cap;
    if ( maxcount > SEARCH_KEEP ) maxcount = SEARCH_KEEP;
    if ( maxcount < 1 ) { reply0( c, cmd, 0x80000006UL, tid, uid, pid, mid ); return; }

    if ( given >= s->base && given <= s->base + s->kept ) {
        /* inside the last answer, or at its end: what came after the key's
           entry goes first, then the iterator on from where it stands */
        slot_drop( s, given - s->base );
    } else {
        /* a key from further back: open again and step over its matches */
        srch_stop( c, &s->h );
        s->ended = 0;
        s->base = given;
        s->kept = 0;
    }
    if ( s->kept < maxcount && !s->ended && s->h.it == (void *)0 ) {
        s->h.it = c->fs->vfindopen( c->fsctx, s->h.dir );
        s->h.at = 0;
        if ( s->h.it == (void *)0 ) { slot_close( c, slot ); reply0( c, cmd, 0xC000003AUL, tid, uid, pid, mid ); return; }
    }
    while ( s->kept < maxcount && !s->ended ) {
        int len;
        if ( !c->fs->vfindnext( c->fsctx, s->h.it, &de ) ) {
            s->ended = 1;                            /* the directory ran out */
            srch_stop( c, &s->h );
            break;
        }
        len = slen( de.name );
        if ( !match_entry( s->h.pat, s->h.all, s->h.sattr, &de ) || len > 12 ) continue;
        if ( ++s->h.at <= s->base + s->kept ) continue;  /* given before */
        e = s->last + s->kept * SEARCH_ENTRY;
        memset( e, 0, SEARCH_ENTRY );
        e[1] = (uint8_t)slot;
        memcpy( e + 2, s->h.pat, 11 );
        put16( e + 13, (unsigned int)s->h.at );
        put16( e + 15, s->h.gen );
        e[21] = (uint8_t)( de.attr & 0x37 );
        put16( e + 22, de.dostime );
        put16( e + 24, de.dosdate );
        put32( e + 26, de.size );
        memcpy( e + 30, de.name, (unsigned)len );    /* NUL-filled to 13 */
        s->kept++;
    }
    count = ( s->kept < maxcount ) ? s->kept : maxcount;
    if ( count == 0 ) {                              /* no more files: the search ends */
        slot_close( c, slot );
        reply0( c, cmd, 0x80000006UL, tid, uid, pid, mid );
        return;
    }

    /* the entries go where reply() puts the bytes (after wc 1, one word,
       bc), each with this request's ClientState */
    out = c->out + 4 + 33 + 2 + 2;
    for ( i = 0; i < count; i++ ) {
        e = out + 3 + i * SEARCH_ENTRY;
        memcpy( e, s->last + i * SEARCH_ENTRY, SEARCH_ENTRY );
        memcpy( e + 17, key + 17, 4 );
    }
    out[0] = 0x05;                                   /* buffer format: variable block */
    put16( out + 1, (unsigned int)( count * SEARCH_ENTRY ) );
    {
        uint8_t w[2];
        put16( w, (unsigned int)count );
        reply( c, cmd, 0, tid, uid, pid, mid, w, 2, out, 3 + count * SEARCH_ENTRY );
    }
}

char smbsrv_name[16] = "PMDOS";

void smbsrv_serve( smb_send_fn send, smb_recv_fn recv, void *ioctx,
                   const srv_vfs *fs, void *fsctx, const char *sharename )
{
    static srv_conn conn;
    srv_conn *c = &conn;
    memset( c, 0, sizeof( *c ) );
    c->send = send; c->recv = recv; c->ioctx = ioctx; c->fs = fs; c->fsctx = fsctx;
    c->share = sharename;
    c->cli_max = SRV_TRANS + 512;       /* until SESSION_SETUP gives the client's */

    for ( ;; ) {
        const uint8_t *smb, *words, *bytes;
        int wc, bc, cmd;
        unsigned int tid, pid, uid, mid;

        c->inlen = recv_msg( c );
        if ( c->inlen < 33 ) { close_all( c ); return; }
        smb = c->in;
        if ( smb[0] != 0xFF || smb[1] != 'S' || smb[2] != 'M' || smb[3] != 'B' ) { close_all( c ); return; }
        cmd = smb[4];
        tid = get16( smb + 24 ); pid = get16( smb + 26 ); uid = get16( smb + 28 ); mid = get16( smb + 30 );
        wc  = smb[32];
        words = smb + 33;
        bytes = smb + 33 + wc * 2 + 2;

        /* the counts are untrusted: keep the words and the byte field inside
           the message (the words are read past what wc promises only where
           the command checks wc) */
        if ( 33 + wc * 2 + 2 > c->inlen ) {
            reply0( c, cmd, 0xC0000002UL, tid, uid, pid, mid );
            continue;
        }
        bc  = (int)get16( smb + 33 + wc * 2 );
        if ( bc > c->inlen - ( 33 + wc * 2 + 2 ) ) bc = c->inlen - ( 33 + wc * 2 + 2 );

        switch ( cmd ) {
        case 0x72: do_negotiate( c, bytes, bc, pid, mid ); break;
        case 0x73: {   /* SESSION_SETUP_ANDX: accept any */
            uint8_t w[6]; uint8_t b[32]; int bn = 0; const char *s;
            if ( wc >= 3 ) {                     /* MaxBufferSize, in both forms */
                c->cli_max = (int)get16( words + 4 );
                if ( c->cli_max < 1024 ) c->cli_max = 1024;
            }
            memset( w, 0, sizeof( w ) ); w[0] = 0xFF;
            s = "Unix"; { int k; for ( k = 0; s[k]; k++ ) b[bn++] = (uint8_t)s[k]; } b[bn++] = 0;
            s = smbsrv_name; { int k; for ( k = 0; s[k]; k++ ) b[bn++] = (uint8_t)s[k]; } b[bn++] = 0;
            s = "WORKGROUP"; { int k; for ( k = 0; s[k]; k++ ) b[bn++] = (uint8_t)s[k]; } b[bn++] = 0;
            reply( c, 0x73, 0, tid, 100, pid, mid, w, 6, b, bn );
            break; }
        case 0x75: {   /* TREE_CONNECT_ANDX */
            uint8_t w[6]; uint8_t b[16]; int bn = 0;
            memset( w, 0, sizeof( w ) ); w[0] = 0xFF; put16( w + 4, 1 );   /* OptionalSupport */
            b[bn++] = 'A'; b[bn++] = ':'; b[bn++] = 0;
            b[bn++] = 'N'; b[bn++] = 'T'; b[bn++] = 'F'; b[bn++] = 'S'; b[bn++] = 0;
            reply( c, 0x75, 0, 1, uid, pid, mid, w, 6, b, bn );
            break; }
        case 0x71: reply0( c, 0x71, 0, tid, uid, pid, mid ); break;
        case 0x74: { uint8_t w[6]; memset( w, 0, sizeof( w ) ); w[0] = 0xFF; reply( c, 0x74, 0, tid, uid, pid, mid, w, 6, (uint8_t *)0, 0 ); break; }
        case 0x2B:     /* ECHO: the reply is longer than the request */
            if ( bc > SRV_OUT - 41 ) bc = SRV_OUT - 41;
            reply( c, 0x2B, 0, tid, uid, pid, mid, (uint8_t *)words, 2, (uint8_t *)bytes, bc );
            break;
        case 0x2D: if ( wc >= 15 ) do_open( c, words, bytes, bc, tid, uid, pid, mid ); else reply0( c, cmd, 0xC0000002UL, tid, uid, pid, mid ); break;
        case 0x2E: if ( wc >= 10 ) do_read( c, words, tid, uid, pid, mid ); else reply0( c, cmd, 0xC0000002UL, tid, uid, pid, mid ); break;
        case 0x2F: if ( wc >= 12 ) do_write( c, words, wc, smb, tid, uid, pid, mid ); else reply0( c, cmd, 0xC0000002UL, tid, uid, pid, mid ); break;
        case 0x04: if ( wc >= 1 ) do_close( c, words, wc, tid, uid, pid, mid ); else reply0( c, cmd, 0xC0000002UL, tid, uid, pid, mid ); break;
        case 0x06: case 0x00: case 0x01: do_pathop( c, cmd, bytes, bc, tid, uid, pid, mid ); break;
        case 0x07: do_rename( c, bytes, bc, tid, uid, pid, mid ); break;
        case 0x08: case 0x10: do_qinfo( c, cmd, bytes, bc, tid, uid, pid, mid ); break;
        case 0x09: do_setinfo( c, words, wc, bytes, bc, tid, uid, pid, mid ); break;
        case 0x80: do_qdisk( c, tid, uid, pid, mid ); break;
        case 0x12: do_seek( c, words, wc, tid, uid, pid, mid ); break;
        case 0x22: do_setinfo2( c, words, wc, tid, uid, pid, mid ); break;
        case 0x23: do_qinfo2( c, words, wc, tid, uid, pid, mid ); break;
        case 0x05:     /* FLUSH: the back end writes through */
            reply0( c, cmd, 0, tid, uid, pid, mid );
            break;
        case 0x34: {   /* FIND_CLOSE2: the search its SID names ends.  A SID
                          that names none is answered "done" too, as
                          before: a client that asked for the close at the
                          end may close it again */
            srv_find *f = ( wc >= 1 ) ? find_by_sid( c, get16( words ) ) : (srv_find *)0;
            if ( f != (srv_find *)0 ) find_close( c, f );
            reply0( c, cmd, 0, tid, uid, pid, mid );
            break; }
        case 0x02: case 0x03: case 0x0F: do_core_open( c, cmd, words, wc, bytes, bc, tid, uid, pid, mid ); break;
        case 0x0A: do_core_read( c, words, wc, tid, uid, pid, mid ); break;
        case 0x0B: do_core_write( c, words, wc, bytes, bc, tid, uid, pid, mid ); break;
        case 0x81: case 0x84: do_search( c, cmd, words, wc, bytes, bc, tid, uid, pid, mid ); break;
        case 0x0C:     /* LOCK_BYTE_RANGE, UNLOCK_BYTE_RANGE: as LOCKING_ANDX */
        case 0x0D:
        case 0x11:     /* PROCESS_EXIT */
            reply0( c, cmd, 0, tid, uid, pid, mid );
            break;
        case 0x24: {   /* LOCKING_ANDX: one client, so no lock can conflict */
            uint8_t w[4]; memset( w, 0, sizeof( w ) ); w[0] = 0xFF;
            reply( c, 0x24, 0, tid, uid, pid, mid, w, 4, (uint8_t *)0, 0 );
            break; }
        case 0x32: do_trans2( c, words, wc, smb, tid, uid, pid, mid ); break;
        default:   reply0( c, cmd, 0xC0000002UL, tid, uid, pid, mid ); break;
        }
    }
}
