/* ==========================================================================
 * SMBSRVDOS.C - SMBSRV.EXE: the native PM-DOS front end of the SMB1 file
 * server, so PM-DOS can SHARE its own files over the network.
 * ==========================================================================
 * A native command over the shared net runtime (CMD\NET\SOCKLIB behind
 * NETSTART).  It listens on NetBIOS-over-TCP port 139, and for each client
 * drives the protocol core (SMBSRV.C) with an INT 21h filesystem back end:
 * the served tree is an ordinary PM-DOS directory reached through 3Dh /
 * 3Fh / 40h / 4Eh and the rest.
 *
 *   SMBSRV [path]        (shares 'path', or C:\ by default)
 * ========================================================================== */
#include "socklib.h"
#include "smbsrv.h"
#include "netbios.h"
#include "blkmove.h"

/* the little C runtime SMBSRV.C needs (like the driver's DRVRT), a
   doubleword at a time (INC\BLKMOVE.H) */
void *memcpy( void *to, const void *from, unsigned len )
{ blk_copy( to, from, len ); return to; }
void *memset( void *to, int v, unsigned len )
{ blk_fill( to, (unsigned int)v, len ); return to; }

static unsigned int  get16( const uint8_t *p ) { return (unsigned int)p[0] | ( (unsigned int)p[1] << 8 ); }
static uint32_t      get32( const uint8_t *p ) { return (uint32_t)p[0] | ( (uint32_t)p[1] << 8 ) | ( (uint32_t)p[2] << 16 ) | ( (uint32_t)p[3] << 24 ); }

/* ====================================================================== */
/* the INT 21h filesystem back end                                        */
/* ====================================================================== */

typedef struct { char root[80]; } dosfs;

/* root + share-relative "\a\b" -> an absolute DOS path; 0 if it escapes or
   will not fit 'cap' (the client's path is untrusted, so every write to
   'out' is bounded). */
#define DPATH_MAX  400
static int dpath( dosfs *fs, const char *rel, char *out, int cap )
{
    int n = 0, i;
    const char *p = rel;
    for ( i = 0; fs->root[i]; i++ ) { if ( n >= cap - 1 ) return 0; out[n++] = fs->root[i]; }
    if ( n > 0 && out[n - 1] != '\\' ) { if ( n >= cap - 1 ) return 0; out[n++] = '\\'; }
    while ( *p == '\\' || *p == '/' ) p++;
    while ( *p ) {
        char comp[80]; int cl = 0;
        while ( *p && *p != '\\' && *p != '/' ) { if ( cl >= 79 ) return 0; comp[cl++] = *p; p++; }
        comp[cl] = 0;
        while ( *p == '\\' || *p == '/' ) p++;
        if ( cl == 0 ) continue;
        if ( comp[0] == '.' && comp[1] == 0 ) continue;
        if ( comp[0] == '.' && comp[1] == '.' && comp[2] == 0 ) return 0;   /* escape */
        if ( n > 0 && out[n - 1] != '\\' ) { if ( n >= cap - 1 ) return 0; out[n++] = '\\'; }
        for ( i = 0; i < cl; i++ ) { if ( n >= cap - 1 ) return 0; out[n++] = comp[i]; }
    }
    out[n] = 0;
    return 1;
}

/* a failed INT 21h call's answer as SMBSRV.H wants it: minus DOS's code */
static int d_err( const REGS *r )
{
    int code = (int)( r->eax & 0xFFFF );
    return ( code > 0 ) ? -code : -1;
}

/* dispo is NT's CreateDisposition (SMBSRV.H).  Whether the name is there
   is asked first (4300h, a file or a directory), because that decides
   between 3Dh and 3Ch and is what "only a new one" and "only one that is
   there" turn on; 3Dh and 3Ch then give DOS's own refusals - a read-only
   file opened for writing or emptied is 5 */
static int d_open( void *ctx, const char *path, int write, int dispo, uint32_t *size, int *action )
{
    dosfs *fs = (dosfs *)ctx;
    char full[DPATH_MAX];
    REGS r;
    int h, there;

    if ( !dpath( fs, path, full, DPATH_MAX ) ) return -3;   /* outside the share, or too long */

    sl_memzero( &r, sizeof( r ) ); r.eax = 0x4300; r.edx = (uint32_t)full; int21( &r );
    there = !CF( r );
    if ( !there && ( r.eax & 0xFFFF ) == 3 ) return -3;     /* the directory is not there */
    if ( there && dispo == 2 ) return -80;                  /* only a new one */
    if ( !there && ( dispo == 1 || dispo == 4 ) ) return -2;  /* only one that is there */

    if ( there && ( dispo == 1 || dispo == 3 ) ) {          /* open it */
        sl_memzero( &r, sizeof( r ) ); r.eax = (uint32_t)( 0x3D00 | ( write ? 2 : 0 ) ); r.edx = (uint32_t)full; int21( &r );
        if ( CF( r ) ) return d_err( &r );
        *action = 1;
    } else {                                                /* make it, or empty it */
        sl_memzero( &r, sizeof( r ) ); r.eax = 0x3C00; r.ecx = 0; r.edx = (uint32_t)full; int21( &r );
        if ( CF( r ) ) return d_err( &r );
        *action = there ? 3 : 2;
    }
    h = (int)( r.eax & 0xFFFF );

    /* a device name (CON, PRN, ...) opens the device: serve files only */
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x4400; r.ebx = (uint32_t)h; int21( &r );
    if ( CF( r ) || ( r.edx & 0x80 ) ) {
        sl_memzero( &r, sizeof( r ) ); r.eax = 0x3E00; r.ebx = (uint32_t)h; int21( &r );
        return -1;
    }

    sl_memzero( &r, sizeof( r ) ); r.eax = 0x4202; r.ebx = (uint32_t)h; r.ecx = 0; int21( &r );
    *size = CF( r ) ? 0 : r.eax;
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x4200; r.ebx = (uint32_t)h; r.ecx = 0; int21( &r );
    return h;
}

static int d_read( void *ctx, int h, uint32_t off, void *buf, int len )
{
    REGS r; (void)ctx;
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x4200; r.ebx = (uint32_t)h; r.ecx = off; int21( &r );
    if ( CF( r ) ) return -1;
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x3F00; r.ebx = (uint32_t)h; r.ecx = (uint32_t)len; r.edx = (uint32_t)buf; int21( &r );
    if ( CF( r ) ) return -1;
    return (int)r.eax;
}

static int d_write( void *ctx, int h, uint32_t off, const void *buf, int len )
{
    REGS r; (void)ctx;
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x4200; r.ebx = (uint32_t)h; r.ecx = off; int21( &r );
    if ( CF( r ) ) return -1;
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x4000; r.ebx = (uint32_t)h; r.ecx = (uint32_t)len; r.edx = (uint32_t)buf; int21( &r );
    if ( CF( r ) ) return -1;
    return (int)r.eax;
}

static void d_close( void *ctx, int h )
{
    REGS r; (void)ctx;
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x3E00; r.ebx = (uint32_t)h; int21( &r );
}

/* ---- directory enumeration via the DTA find ----
   SEVERAL AT ONCE (2026-12-14): the server keeps a listing open between
   a client's requests, up to SRV_ITERS of them, so each has a DTA of its
   own - 4Fh takes its place from the DTA - set before each call */
typedef struct {
    int     used;
    int     pending;                /* the DTA holds an entry not yet handed out */
    uint8_t dta[64];
} d_iter;
static d_iter g_iters[SRV_ITERS];

/* DOS date/time -> a Windows FILETIME (lo/hi), via a 32x32->64 multiply */
static void umul32( uint32_t a, uint32_t b, uint32_t *hi, uint32_t *lo )
{
    uint32_t a0 = a & 0xFFFF, a1 = a >> 16, b0 = b & 0xFFFF, b1 = b >> 16;
    uint32_t p0 = a0 * b0, p1 = a0 * b1, p2 = a1 * b0, p3 = a1 * b1;
    uint32_t mid = ( p0 >> 16 ) + ( p1 & 0xFFFF ) + ( p2 & 0xFFFF );
    *lo = ( p0 & 0xFFFF ) | ( mid << 16 );
    *hi = p3 + ( p1 >> 16 ) + ( p2 >> 16 ) + ( mid >> 16 );
}
static long days_from_civil( int y, int m, int d )
{
    long era; unsigned yoe, doy, doe;
    y -= ( m <= 2 );
    era = (long)( ( y >= 0 ? y : y - 399 ) / 400 );
    yoe = (unsigned)( y - era * 400 );
    doy = (unsigned)( ( 153 * ( m > 2 ? m - 3 : m + 9 ) + 2 ) / 5 + d - 1 );
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}
static void dos_filetime( unsigned date, unsigned time, uint32_t *lo, uint32_t *hi )
{
    int year  = 1980 + ( ( date >> 9 ) & 0x7F );
    int month = ( date >> 5 ) & 0x0F;
    int day   = date & 0x1F;
    int hour  = ( time >> 11 ) & 0x1F, min = ( time >> 5 ) & 0x3F, sec = ( time & 0x1F ) * 2;
    long days;
    uint32_t shi, slo, phi, plo, add;

    if ( month < 1 ) month = 1;
    if ( day < 1 ) day = 1;
    days = days_from_civil( year, month, day ) + 134774L;       /* days since 1601 */
    umul32( (uint32_t)days, 86400UL, &shi, &slo );
    add = (uint32_t)( hour * 3600 + min * 60 + sec );
    { uint32_t n = slo + add; if ( n < slo ) shi++; slo = n; }
    umul32( slo, 10000000UL, &phi, &plo );
    *lo = plo;
    *hi = phi + shi * 10000000UL;
}

static void *d_findopen( void *ctx, const char *dir )
{
    dosfs *fs = (dosfs *)ctx;
    char full[DPATH_MAX];
    REGS r;
    d_iter *it = (d_iter *)0;
    int n, i;

    for ( i = 0; i < SRV_ITERS; i++ ) if ( !g_iters[i].used ) { it = &g_iters[i]; break; }
    if ( it == (d_iter *)0 ) return (void *)0;      /* SMBSRV.C keeps to SRV_ITERS */
    if ( !dpath( fs, dir, full, DPATH_MAX - 5 ) ) return (void *)0;   /* room for \*.* */
    n = (int)sl_strlen( full );
    if ( n == 0 || full[n - 1] != '\\' ) full[n++] = '\\';
    full[n++] = '*'; full[n++] = '.'; full[n++] = '*'; full[n] = 0;

    sl_memzero( &r, sizeof( r ) ); r.eax = 0x1A00; r.edx = (uint32_t)it->dta; int21( &r ); /* set DTA */
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x4E00; r.ecx = 0x16; r.edx = (uint32_t)full; int21( &r );
    if ( CF( r ) ) return (void *)0;
    it->used = 1;
    it->pending = 1;
    return (void *)it;
}

static int d_findnext( void *ctx, void *handle, srv_dirent *de )
{
    d_iter *it = (d_iter *)handle;
    REGS r; int i; unsigned date, time;
    (void)ctx;
    if ( !it->pending ) return 0;

    de->attr = it->dta[0x15];
    time = get16( it->dta + 0x16 );
    date = get16( it->dta + 0x18 );
    de->size = get32( it->dta + 0x1A );
    for ( i = 0; i < 13 && it->dta[0x1E + i]; i++ ) de->name[i] = (char)it->dta[0x1E + i];
    de->name[i] = 0;
    dos_filetime( date, time, &de->ft_lo, &de->ft_hi );
    de->dosdate = date;
    de->dostime = time;

    sl_memzero( &r, sizeof( r ) ); r.eax = 0x1A00; r.edx = (uint32_t)it->dta; int21( &r );
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x4F00; int21( &r );
    if ( CF( r ) ) it->pending = 0;
    return 1;
}

static void d_findclose( void *ctx, void *handle )
{
    d_iter *it = (d_iter *)handle;
    (void)ctx;
    it->used = 0;
    it->pending = 0;
}

/* MD, RD and DEL by path: 0, or minus DOS's code */
static int d_pathcall( void *ctx, const char *path, uint32_t fn )
{
    char f[DPATH_MAX];
    REGS r;
    if ( !dpath( (dosfs *)ctx, path, f, DPATH_MAX ) ) return -3;
    sl_memzero( &r, sizeof( r ) ); r.eax = fn; r.edx = (uint32_t)f; int21( &r );
    return CF( r ) ? d_err( &r ) : 0;
}
static int d_mkdir( void *ctx, const char *path )  { return d_pathcall( ctx, path, 0x3900 ); }
static int d_rmdir( void *ctx, const char *path )  { return d_pathcall( ctx, path, 0x3A00 ); }
static int d_unlink( void *ctx, const char *path ) { return d_pathcall( ctx, path, 0x4100 ); }

/* a file or directory's entry, by a 4Eh search for its own name (the
   share root has none: it is a directory with no date) */
static uint8_t g_sdta[64];
static int d_stat( void *ctx, const char *path, srv_dirent *de )
{
    char f[DPATH_MAX];
    REGS r;
    const char *p;

    sl_memzero( de, sizeof( *de ) );
    p = path;
    while ( *p == '\\' || *p == '/' ) p++;
    if ( *p == 0 ) { de->attr = 0x10; return 0; }
    for ( p = path; *p; p++ ) if ( *p == '*' || *p == '?' ) return -1;
    if ( !dpath( (dosfs *)ctx, path, f, DPATH_MAX ) ) return -1;
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x1A00; r.edx = (uint32_t)g_sdta; int21( &r );
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x4E00; r.ecx = 0x16; r.edx = (uint32_t)f; int21( &r );
    if ( CF( r ) ) return -1;
    de->attr = g_sdta[0x15];
    de->dostime = get16( g_sdta + 0x16 );
    de->dosdate = get16( g_sdta + 0x18 );
    de->size = get32( g_sdta + 0x1A );
    dos_filetime( de->dosdate, de->dostime, &de->ft_lo, &de->ft_hi );
    return 0;
}

/* DOS answers 5 both for a new name that is taken and for a rename it
   will not do; a client is told which (80 = the name is taken, which
   SMBSRV sends as a name collision) */
static int d_rename( void *ctx, const char *from, const char *to )
{
    char f[DPATH_MAX], t[DPATH_MAX];
    REGS r;
    int rc;
    if ( !dpath( (dosfs *)ctx, from, f, DPATH_MAX ) || !dpath( (dosfs *)ctx, to, t, DPATH_MAX ) ) return -3;
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x5600; r.edx = (uint32_t)f; r.edi = (uint32_t)t; int21( &r );
    if ( !CF( r ) ) return 0;
    rc = d_err( &r );
    if ( rc == -5 ) {
        sl_memzero( &r, sizeof( r ) ); r.eax = 0x4300; r.edx = (uint32_t)t; int21( &r );
        if ( !CF( r ) ) rc = -80;
    }
    return rc;
}

static int d_setattr( void *ctx, const char *path, unsigned int attr )
{
    char f[DPATH_MAX];
    REGS r;
    if ( !dpath( (dosfs *)ctx, path, f, DPATH_MAX ) ) return -3;
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x4301; r.ecx = attr; r.edx = (uint32_t)f; int21( &r );
    return CF( r ) ? d_err( &r ) : 0;
}

/* an open file's size and date (the reads and writes seek for themselves,
   so the file pointer is free to move) */
static int d_fstat( void *ctx, int h, srv_dirent *de )
{
    REGS r; (void)ctx;
    sl_memzero( de, sizeof( *de ) );
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x5700; r.ebx = (uint32_t)h; int21( &r );
    if ( CF( r ) ) return -1;
    de->dostime = (unsigned int)( r.ecx & 0xFFFF );
    de->dosdate = (unsigned int)( r.edx & 0xFFFF );
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x4202; r.ebx = (uint32_t)h; int21( &r );
    if ( CF( r ) ) return -1;
    de->size = r.eax;
    de->attr = 0x20;
    dos_filetime( de->dosdate, de->dostime, &de->ft_lo, &de->ft_hi );
    return 0;
}

static int d_settime( void *ctx, int h, unsigned int date, unsigned int time )
{
    REGS r; (void)ctx;
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x5701; r.ebx = (uint32_t)h; r.ecx = time; r.edx = date; int21( &r );
    return CF( r ) ? -1 : 0;
}

/* the served drive's size and free space, in clusters (36h) */
static int d_disk( void *ctx, uint32_t *units, uint32_t *avail, uint32_t *unitsize )
{
    dosfs *fs = (dosfs *)ctx;
    REGS r;
    char drv = fs->root[0];
    if ( drv >= 'a' && drv <= 'z' ) drv = (char)( drv - 32 );
    if ( drv < 'A' || drv > 'Z' || fs->root[1] != ':' ) return -1;
    sl_memzero( &r, sizeof( r ) ); r.eax = 0x3600; r.edx = (uint32_t)( drv - 'A' + 1 ); int21( &r );
    if ( ( r.eax & 0xFFFF ) == 0xFFFF ) return -1;
    *units = r.edx & 0xFFFF;
    *avail = r.ebx & 0xFFFF;
    *unitsize = ( r.eax & 0xFFFF ) * ( r.ecx & 0xFFFF );
    return 0;
}

static const srv_vfs DOSVFS = {
    d_open, d_read, d_write, d_close, d_findopen, d_findnext, d_findclose, d_mkdir, d_rmdir, d_unlink,
    d_stat, d_rename, d_setattr, d_fstat, d_settime, d_disk
};

/* ====================================================================== */
/* the transport, over the accepted socket                               */
/* ====================================================================== */

/* ====================================================================== */
/* stopping: Ctrl+Break only                                              */
/* ====================================================================== */

/* SRVBRK.ASM: the INT 23h handler counts into srv_breaks */
extern void __cdecl srv_brkstub( void );
extern volatile uint32_t __cdecl srv_breaks;

static void brk_install( void )
{
    REGS regs;

    sl_memzero( &regs, sizeof( regs ) );
    regs.eax = 0x2523;
    regs.edx = (uint32_t)srv_brkstub;
    int21( &regs );
}

/* 0Bh looks for a ^C itself, and a Ctrl+Break waiting runs srv_brkstub.
   Any other key is read and dropped (07h: no echo, no ^C check), so a
   key pressed by mistake neither stops SMBSRV nor sits in front of the
   break where 0Bh would not see it.  At most 32 a call: standard input
   redirected from a device that is always ready would never run dry. */
static int stop_asked( void )
{
    REGS regs;
    int  n;

    for ( n = 0; n < 32 && srv_breaks == 0 && sl_kbhit(); n++ ) {
        sl_memzero( &regs, sizeof( regs ) );
        regs.eax = 0x0700;
        int21( &regs );
    }
    return srv_breaks != 0;
}

static int srv_send( void *ctx, const uint8_t *buf, int len ) { return sl_send( (int)ctx, buf, (uint32_t)len, 15000 ); }

/* sl_recvwait's loop, with a look for Ctrl+Break: a client that is
   connected and idle is dropped at once rather than after 300 seconds */
static int srv_recv( void *ctx, uint8_t *buf, int len )
{
    uint32_t start = sl_now();
    int got;

    for ( ;; ) {
        if ( stop_asked() ) return 0;
        got = sl_recv( (int)ctx, buf, (uint32_t)len );
        if ( got ) return got;
        if ( sl_closed( (int)ctx ) ) return 0;
        if ( sl_since( start ) > 30000 ) return 0;
    }
}

/* ====================================================================== */
/* the transport over NetBEUI (NETBEUI.SYS, on its row: 21h/F1h AL=25h)  */
/* ====================================================================== */

/* SMBSRV.C speaks NetBIOS over TCP: a 4-byte header on every message.
   A NetBEUI session keeps the messages whole, so the header is taken off
   what goes and made from the length of what comes */

#define NB_PIECE 1024

static int nb_row = -1;                 /* NETBEUI.SYS's row, or -1 */

static uint32_t nbc( uint32_t fn, void *buf, uint32_t len, int *err )
{
    REGS regs;

    sl_memzero( &regs, sizeof( regs ) );
    regs.eax = ( (uint32_t)NDF_CALL << 16 ) | 0xF125;
    regs.edx = (uint32_t)nb_row;
    regs.ebx = fn;
    regs.ecx = len;
    regs.edi = (uint32_t)buf;
    int21( &regs );
    *err = CF( regs ) ? (int)( regs.eax & 0xFFFF ) : 0;
    return *err ? 0 : regs.eax;
}

/* the row of a loaded NETBEUI.SYS, or -1 */
static int nb_find_row( void )
{
    REGS regs;
    ND_ROW row;
    unsigned int count, i;

    sl_memzero( &regs, sizeof( regs ) );
    regs.eax = ( (uint32_t)NDF_COUNT << 16 ) | 0xF125;
    int21( &regs );
    if ( CF( regs ) ) return -1;
    count = regs.ecx;
    for ( i = 0; i < count; i++ ) {
        sl_memzero( &regs, sizeof( regs ) );
        regs.eax = ( (uint32_t)NDF_INFO << 16 ) | 0xF125;
        regs.edx = i;
        regs.edi = (uint32_t)&row;
        regs.ecx = sizeof( row );
        int21( &regs );
        if ( !CF( regs ) && ( row.flags & NDTF_NETBIOS ) ) return (int)i;
    }
    return -1;
}

static unsigned int nb_state( uint32_t h, NB_STAT *st )
{
    int err;
    sl_memzero( st, NBSTAT_LEN );
    st->handle = h;
    nbc( NB_STATE, st, NBSTAT_LEN, &err );
    return err ? NBX_FAIL : st->state;
}

typedef struct {
    uint32_t      h;
    uint8_t       pend[4];
    int           pendn, pendoff;
    unsigned int  left;
} nbconn;

static int nb_send( void *ctx, const uint8_t *buf, int len )
{
    nbconn *c = (nbconn *)ctx;
    uint8_t out[NBIO_HDR + NB_PIECE];
    NB_IO *io = (NB_IO *)out;
    NB_STAT st;
    unsigned int plen, n, got;
    uint32_t start = sl_now();
    const uint8_t *p;
    int err;

    if ( len < 4 ) return -1;
    if ( buf[0] != 0x00 ) return len;   /* 0x82 and keepalives: not on NetBEUI */
    plen = ( (unsigned int)( buf[1] & 1 ) << 16 ) | ( (unsigned int)buf[2] << 8 ) | buf[3];
    if ( (unsigned int)len != 4 + plen ) return -1;
    p = buf + 4;
    do {
        n = plen > NB_PIECE ? NB_PIECE : plen;
        io->handle = c->h;
        io->len = n;
        sl_memcpy( out + NBIO_HDR, p, n );
        for ( ;; ) {
            got = nbc( n == plen ? NB_SEND : NB_SENDP, out, NBIO_HDR + n, &err );
            if ( err ) return -1;
            if ( got ) break;
            if ( nb_state( c->h, &st ) != NBX_UP || sl_since( start ) > 1500 ) return -1;
        }
        p += n;
        plen -= n;
    } while ( plen );
    return len;
}

static int nb_recv( void *ctx, uint8_t *buf, int len )
{
    nbconn *c = (nbconn *)ctx;
    uint8_t in[NBIO_HDR + NB_PIECE];
    NB_IO *io = (NB_IO *)in;
    NB_STAT st;
    unsigned int n;
    uint32_t start = sl_now();
    int err;

    if ( len <= 0 ) return 0;
    if ( c->pendoff == c->pendn && c->left == 0 ) {
        for ( ;; ) {                    /* the next message */
            if ( stop_asked() ) return 0;
            if ( nb_state( c->h, &st ) != NBX_UP && st.rxready == 0 ) return 0;
            if ( st.rxready ) break;
            if ( sl_since( start ) > 30000 ) return 0;
        }
        n = st.rxready;
        c->pend[0] = 0x00;
        c->pend[1] = (uint8_t)( ( n >> 16 ) & 1 );
        c->pend[2] = (uint8_t)( n >> 8 );
        c->pend[3] = (uint8_t)n;
        c->pendn = 4;
        c->pendoff = 0;
        c->left = n;
    }
    if ( c->pendoff < c->pendn ) {
        n = (unsigned int)( c->pendn - c->pendoff );
        if ( n > (unsigned int)len ) n = (unsigned int)len;
        sl_memcpy( buf, c->pend + c->pendoff, n );
        c->pendoff += (int)n;
        return (int)n;
    }
    n = c->left < (unsigned int)len ? c->left : (unsigned int)len;
    if ( n > NB_PIECE ) n = NB_PIECE;
    io->handle = c->h;
    io->len = 0;
    n = nbc( NB_RECV, in, NBIO_HDR + n, &err );
    if ( err ) return -1;
    sl_memcpy( buf, in + NBIO_HDR, n );
    c->left -= n;
    return (int)n;
}

/* a listen on our server name, <20> */
static uint32_t nb_listen( void )
{
    NB_NAMEREQ req;
    int err;
    uint32_t h;

    sl_memzero( &req, NBNAME_LEN );
    req.suffix = 0x20;
    h = nbc( NB_LISTEN, &req, NBNAME_LEN, &err );
    return err ? 0 : h;
}

/* TWO LISTENS, SO A CLIENT THAT CALLS AGAIN IS TAKEN.  One client is
   served at a time, and while it was there was no listen at all: a
   client that gave up its session and called again before its hangup
   reached here was told "nobody listening", and every command on its
   drive failed until this side's wait ran out (2026-12-06).  The second
   listen takes that call; the session waits, as a TCP/IP connection
   waits to be accepted, until the one being served is over.  NB_LISTENS
   handles, 0 for one that could not be had (NETBEUI.SYS has four
   sessions) */
#define NB_LISTENS 2

/* the listen in slot k answered, served or not: hang it up and listen
   again in its place */
static void nb_relisten( uint32_t *nbh, int k )
{
    int err;

    if ( nbh[k] ) nbc( NB_HANGUP, &nbh[k], sizeof( nbh[k] ), &err );
    nbh[k] = nb_listen();
}

void __cdecl dos_entry( void )
{
    char   **argv;
    int      argc, lh = 0, nh, tcp, err, k;
    dosfs    fs;
    uint32_t peer_ip, nbh[NB_LISTENS];
    uint16_t peer_port;
    NB_STAT  st;
    NB_IF nbif;

    sl_memzero( nbh, sizeof( nbh ) );

    argc = sl_args( &argv );
    sl_strcpy( fs.root, ( argc >= 1 && argv[0][0] ) ? argv[0] : "C:\\", sizeof( fs.root ) );

    nb_row = nb_find_row();
    tcp = sl_up( nb_row >= 0 ? 300 : 8000 );    /* no TCP/IP loaded: at once */
    if ( !tcp && nb_row < 0 ) { sl_puts( "SMBSRV: the network is not up.\r\n" ); sl_flush(); return; }

    /* the computer's NetBIOS name (TCPIP.SYS /NAME=, else NETBEUI.SYS's),
       for SESSION_SETUP */
    if ( tcp ) {
        SOCK_IF info;
        REGS regs;
        sl_memzero( &info, SOCKIF_LEN2 );
        sl_memzero( &regs, sizeof( regs ) );
        regs.eax = ( (uint32_t)SOCK_IFSTAT << 16 ) | 0xF126;
        regs.ecx = SOCKIF_LEN2;
        regs.edi = (uint32_t)&info;
        int21( &regs );
        if ( !CF( regs ) && info.nbname[0] ) sl_strcpy( smbsrv_name, info.nbname, sizeof( smbsrv_name ) );
    }
    if ( nb_row >= 0 ) {
        sl_memzero( &nbif, NBIF_LEN );
        nbc( NB_IFSTAT, &nbif, NBIF_LEN, &err );
        if ( err || !nbif.up ) nb_row = -1;
        else if ( !tcp || sl_strcmp( smbsrv_name, "PMDOS" ) == 0 ) sl_strcpy( smbsrv_name, nbif.name, sizeof( smbsrv_name ) );
    }

    /* from here on there is something to close before ending */
    brk_install();

    if ( tcp ) {
        lh = sl_open( SOCK_STREAM );
        if ( lh == 0 || !sl_listen( lh, 139 ) ) { sl_puts( "SMBSRV: cannot listen on port 139.\r\n" ); tcp = 0; }
    }
    if ( nb_row >= 0 ) {
        for ( k = 0; k < NB_LISTENS; k++ ) nbh[k] = nb_listen();
        if ( nbh[0] == 0 ) { sl_puts( "SMBSRV: cannot listen on NetBEUI.\r\n" ); nb_row = -1; }
    }
    if ( !tcp && nb_row < 0 ) { sl_flush(); return; }

    sl_puts( "SMBSRV: sharing " ); sl_puts( fs.root );
    sl_puts( " as \\\\" ); sl_puts( smbsrv_name );
    sl_puts( tcp && nb_row >= 0 ? " on TCP/IP and NetBEUI" : tcp ? " on TCP/IP" : " on NetBEUI" );
    sl_puts( ".  Press Ctrl+Break to stop.\r\n" );
    sl_flush();

    for ( ;; ) {
        if ( tcp ) {
            /* a fifth of a second, so a Ctrl+Break is seen promptly */
            nh = sl_accept( lh, &peer_ip, &peer_port, 20 );
            if ( nh ) {
                sl_puts( "SMBSRV: client " ); sl_putip( peer_ip ); sl_puts( " connected.\r\n" ); sl_flush();
                smbsrv_serve( srv_send, srv_recv, (void *)nh, &DOSVFS, &fs, "PMSHARE" );
                sl_sclose( nh );
                sl_puts( "SMBSRV: client done.\r\n" ); sl_flush();
            }
        }
        for ( k = 0; nb_row >= 0 && k < NB_LISTENS; k++ ) {
            if ( nbh[k] == 0 ) {                /* one that could not be had: again */
                nbh[k] = nb_listen();
                continue;
            }
            if ( nb_state( nbh[k], &st ) == NBX_LISTEN ) continue;
            if ( st.state == NBX_UP ) {
                nbconn c;
                sl_memzero( &c, sizeof( c ) );
                c.h = nbh[k];
                sl_puts( "SMBSRV: NetBEUI client connected.\r\n" ); sl_flush();
                smbsrv_serve( nb_send, nb_recv, (void *)&c, &DOSVFS, &fs, "PMSHARE" );
                sl_puts( "SMBSRV: client done.\r\n" ); sl_flush();
            }
            nb_relisten( nbh, k );
            if ( nbh[0] == 0 && nbh[1] == 0 ) { sl_puts( "SMBSRV: cannot listen on NetBEUI.\r\n" ); nb_row = -1; }
        }
        if ( stop_asked() ) break;
        if ( !tcp && nb_row < 0 ) break;
    }
    if ( tcp ) sl_sclose( lh );
    for ( k = 0; nb_row >= 0 && k < NB_LISTENS; k++ ) {
        if ( nbh[k] ) nbc( NB_HANGUP, &nbh[k], sizeof( nbh[k] ), &err );
    }
    if ( srv_breaks ) sl_puts( "SMBSRV: stopped.\r\n" );
    sl_flush();
}
