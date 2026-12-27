/*
 * SMBFS.C - the SMB2/3 network redirector, a 32-bit DEVICE= driver
 *
 * It carries the NDTF_REDIR flag, so the kernel's net-drive file
 * branches (DOS\NETFS.INC) reach it through nd_find_flag + nd_call_row,
 * exactly as a program reaches a driver on 21h/F1h AL=25h.  The kernel
 * marks a drive letter net on NET USE and then routes that letter's
 * opens, reads, writes, closes and finds here as REDIR_* requests
 * (INC\REDIR.H).  This driver turns each into the SMB2/3 conversation
 * (CMD\NET\SMB) over the TCP/IP stack it reaches through NDS_SOCKCALL.
 *
 * The path work is here, in C, rather than in the kernel: folding "."
 * and "..", splitting a find's directory from its wildcard, matching
 * DOS 8.3 wildcards and turning a Windows FILETIME into a DOS stamp.
 *
 * Linked behind DRV\NDSTART.ASM with the SMB2 engine, the crypto, the
 * TLS SHA/SHA512/AES primitives, the socket shim (DRVSOCK) and the
 * little C runtime (DRVRT) - see BUILD.CMD.
 *
 *   DEVICE=SMBFS.SYS [/NOOPLOCK]
 *     /NOOPLOCK  no open asks the server for an oplock (OPLOCKS, below)
 */
#define ND_DRIVER
#include "ndrv.h"
#include "redir.h"
#include "socket.h"
#include "smb2.h"
#include "smb1.h"
#include "drvsock.h"
#include "pwl.h"

void *memcpy( void *to, const void *from, unsigned len );
void *memset( void *to, int value, unsigned len );

/* the worker fibre (DRV\SMBFS\DRVFIB.ASM) - how a resumable op gives the
   slice back to the bridge's poll and resumes when called again */
void __cdecl fib_init( uint32_t stacktop, void ( *entry )( void ) );
void __cdecl fib_enter( void );
void __cdecl fib_yield( void );

/* THE OLDEST PM-DOS THIS DRIVER RUNS ON, raised when a revision of it
   comes to need what a later release brought.  0.73: the kernel and
   RMDOS send an open's sharing with its access (REDIR.H), and answer a
   sharing refusal - the server's and clash_here's - as MS-DOS does
   (SHR.TXT).  On an older one SMBFS.SYS says "SMBFS: Incorrect PM-DOS
   version." and does not load (nds_pmneeds, DRV\NDPMVER.ASM).  0.73
   has NDS_VERSION 8's count, which DRVSOCK.C times every wait by. */
#define SMBFS_NEEDS_PMDOS PM_VERSION( 0, 73 )
int __cdecl nds_pmneeds( uint32_t minimum, const char *name );     /* NDRV.H */

/* ---- limits ---- */
#define NET_DRIVES     26          /* = LASTDRIVE, A: to Z: */
#define NET_OPEN_MAX   16          /* open files per mounted share */
/* A find keeps the entries that match it, in a table and a pool of long
   names that start at these sizes and double as a directory needs them,
   up to the most: 65,535 entries, because 4Fh's DTA keeps the next index
   in a word.  Back to the start sizes when a listing ends or the next
   one begins, so a big directory's memory is held only while it is
   listed. */
#define NET_FIND_START 256         /* entries */
#define NET_FIND_MAX   65535
#define NET_POOL_START 8192UL      /* bytes of long names, NUL-terminated */
#define NET_POOL_MAX   4194304UL
/* SEARCHES OPEN AT ONCE ON ONE DRIVE (2026-12-12).  A find lives in the
   caller's DTA - its listing id and next index - and the kernel's own FAT
   find keeps nothing between calls, so a program may hold any number:
   DIR /S, XCOPY /S, TREE, DELTREE and ATTRIB /S hold one for each
   directory they are inside of.  This driver held one listing per drive,
   and a find inside a directory being walked threw out the walk's: DIR
   /S stopped after the first subdirectory.  Now a drive keeps up to 32:
   as many as the kernel's 714Eh finds (FIND_MAX), and about as deep as a
   walk of 8.3 names can go in DOS's 64-character path.  The first one is
   made at the mount at the start sizes above; the others are made when a
   find needs one, start small, and go back to the driver's memory when
   their last entry has been handed out.  A listing a program walked away
   from is taken back when all 32 are in use: the one used longest ago
   goes, and its next 4Fh says "no more files". */
#define NET_FIND_LISTS 32
#define NET_FIND_SMALL 32          /* entries, a listing made on demand */
#define NET_POOL_SMALL 1024UL      /* ...and bytes of its long names */
#define NET_CWD_MAX    256         /* a current directory, with its NUL */

/* the DOS attribute bits (PMDOS.INC's ATTR_*) */
#define ATTR_READONLY 0x01
#define ATTR_HIDDEN   0x02
#define ATTR_SYSTEM   0x04
#define ATTR_VOLUME   0x08
#define ATTR_DIR      0x10
#define ATTR_ARCHIVE  0x20

/* the DOS error codes a redirector returns (PMDOS.INC's ERR_*) */
#define E_NOFILE   2
#define E_NOPATH   3
#define E_TOOMANY  4               /* no room for one more open file */
#define E_ACCESS   5
#define E_NOHANDLE 6               /* a handle that is not open */
#define E_EXISTS   80
#define E_NOMEM    8
#define E_BADACCESS 12             /* an open mode DOS has no meaning for */
#define E_BADDRIVE 15
#define E_CURDIR   16              /* a drive's current directory */
#define E_NOTREADY 21              /* a listing that broke off part way */
#define E_GENERAL  0x1F
#define E_NETBUSY  54              /* the server is gone and cannot be reached */
#define E_SHARING  32              /* the file is open elsewhere in a way the
                                      open's sharing will not have, or that
                                      will not have it (the kernel and RMDOS
                                      ask INT 24h for a compatibility one) */
#define E_LOCKVIOL 33              /* a lock is in the way (LCK) */
#define E_SHAREBUF 36              /* no room for one more lock (LCK) */
#define E_NETERR   59              /* "unexpected network error": what was kept
                                      here for a file may not have reached the
                                      server (OPLOCKS, opl_lose) */

/* how long an answer is waited for, while the connection is up: most
   requests, then the connection is counted lost and made again (rerun);
   and the requests a server may hold until another client has answered
   its oplock break - Windows Server 2003 waits 39 to 45 s, and once more
   than 45 s, for that client before it answers (OP56).  See sess_long.
   RMDOS's limit for one call through the bridge (N2_WAITMAX, RMNET2.INC)
   is sized from these. */
#define NET_WAIT_MS        6000UL
#define NET_BREAK_WAIT_MS 60000UL

/* E_NOTREADY and E_NETBUSY are what Microsoft's redirector answers a DOS
   program in those two cases, measured 2026-12-08 (MS-DOS 6.22, Windows
   for Workgroups 3.11's VREDIR, a DOS box): a find-next whose listing
   broke off raised a critical error, INT 24h code 2, "not ready" (21 in
   59h's numbering); an open, 4300h or find-first on a drive whose server
   had gone answered 59h's 54, "network busy" (MS-DOS then narrows AX to
   the call's own codes, 5 or 18; this kernel passes the 54 on).  This
   redirector has no way to raise INT 24h, so the 21 comes back as the
   call's error */

/* a cached directory entry, ready for the DTA */
typedef struct {
    char          disp[13];        /* 8.3 ASCIIZ */
    uint8_t       fcb[11];         /* FCB form, for the wildcard match */
    uint8_t       attr;            /* DOS attribute byte */
    uint32_t      size;            /* as DOS sees it (dos_size) */
    uint32_t      td;              /* (date << 16) | time, DOS format */
    unsigned int  lname;           /* the long name's offset in lpool, or
                                      NO_LNAME when the pool was full */
} ncent;
#define NO_LNAME 0xFFFFFFFFUL

/* a directory listing for a find: the entries that match its pattern and
   attributes, in the order they came */
typedef struct {
    unsigned int  gen;             /* the listing id 4Fh brings back; 0 =
                                      this one is free */
    unsigned int  used;            /* the drive's luse when last used */
    int           count;
    int           fshort;          /* the listing did not all fit: no more
                                      memory, or NET_FIND_MAX matches */
    int           fseen;           /* entries the server sent, kept or not */
    uint8_t       fpat[11];        /* the find pattern, FCB form */
    uint8_t       fsrch;           /* the search attributes */
    int           flong;           /* a long-name (714Eh) find: lpat too */
    long          fbias;           /* the times' move, conn_bias */
    char          lpat[260];       /* the find pattern as typed */
    ncent        *ent;             /* entmax entries (nds_alloc) */
    int           entmax;
    char         *lpool;           /* poolmax bytes (nds_alloc) */
    unsigned int  lpool_used, poolmax;
} nlist;

/* a connection and logon to a server: shared by every drive mapped to it
   with the same credentials (see "connections" below) */
typedef struct {
    int           refs;            /* the drives on it */
    unsigned int  gen;             /* made again this many times, plus one */
    uint32_t      ip;              /* the server's address; 0 = NetBEUI */
    int           want;            /* 1 SMB1 (NET USE /SMB1), 2 SMB2 first */
    unsigned int  vc;              /* the logon's VcNumber (SMB1) */
    int           sock;            /* the TCP socket */
    uint32_t      wait_ms;         /* an answer's wait: NET_WAIT_MS, or
                                      NET_BREAK_WAIT_MS in sess_long */
    int           outwaited;       /* a long wait ran out with the
                                      connection still up (sess_long) */
    int           proto;           /* 1 = SMB1 (NBT/139), 2 = SMB2/3 (445) */
    uint32_t      nbh;             /* or a NetBEUI session (SMB1 then) */
    uint8_t       nb_pend[4];      /* NetBIOS-over-TCP header bytes still to give */
    int           nb_pendn, nb_pendoff;
    unsigned int  nb_msgleft;      /* bytes of the message under it still to give */
    char          server[64];      /* kept to make it again: the server drops */
    char          user[64];        /* an idle connection, and restarts */
    char          pass[64];
    char          domain[64];
    long          bias;            /* minutes from an SMB2 server's UTC to the
                                      time this machine keeps (zone_bias) */
    int           oplocks;         /* SMB1 over TCP in the NT dialect: an open
                                      may ask for an oplock (OPLOCKS, below) */
    unsigned int  pid0;            /* the engine's own PID, as the logon made
                                      it (sess_as changes it for a while) */
    uint32_t      polled;          /* nds_ticks() when its breaks were last
                                      looked for (opl_poll) */
    union {                        /* one protocol engine, per the logon */
        smb2_client c2;
        smb1_client c1;
    } u;
} netconn;

typedef struct {
    netconn      *nc;              /* the drive's connection */
    uint32_t      tid;             /* its tree on it */
    unsigned int  tgen;            /* ...connected when nc->gen was this */
    char          share[80];
    struct {
        int       used;
        int       bridged;         /* opened through the bridge, while parked */
        uint32_t  machine;         /* the Windows box that opened it: its
                                      owner's high word (REDIR.H), 0 if
                                      none (REDIR_VMEND) */
        unsigned  mode;            /* DOS's open mode: access and sharing */
        unsigned  attr;            /* the file's attributes (clash_here) */
        unsigned  gen;             /* fh is from when nc->gen was this */
        smb2_fh   fh;
        char      path[260];       /* to open it again after a reconnect */
        int       opl;             /* the oplock it holds, OPL_* (OPLOCKS) */
        int       held;            /* its program has closed it: kept open a
                                      while for the next open (opl_hold) */
        int       lost;            /* what was kept here for it may not have
                                      reached the server: its next call
                                      fails 59 (opl_lose) */
        uint32_t  fsize;           /* the file's size, while OPL_HOME */
        uint32_t  heldat;          /* nds_ticks() at the held close */
        int       did;             /* OPL_DID*: what this open has done */
    } open[NET_OPEN_MAX];
    /* the listings of the finds open on the drive (NET_FIND_LISTS): the
       first made at the mount, the others when a find needs one */
    nlist        *list[NET_FIND_LISTS];
    unsigned int  luse;            /* uses of them so far, for nlist.used */
    /* the drive's current directory, share-relative with no leading
       backslash ("" = the root): the server's own spelling, and the
       same path in 8.3 names, as 47h gives it */
    char          cwd[NET_CWD_MAX];
    char          cwd83[NET_CWD_MAX];
    /* walk()'s scratch, here and not on the stack: the kernel's ring-0
       stack is 14K and nested EXECs share it.  One op runs at a time. */
    char          wdir[260], wcomp[260];
    char          wlong[NET_CWD_MAX], wshort[NET_CWD_MAX];
    const char   *fwant;               /* name_emit: the name looked for */
    int           ffound;
    smb2_dirent   fent;                /* ...and what matched it */
} session;

static session *g_sess[NET_DRIVES];
static netconn *g_conn[NET_DRIVES];        /* at most one per drive */
static unsigned g_gen = 1;
static int      g_on_fiber;                /* an op the bridge runs is on the worker
                                              fibre: dsock_idle() yields, and a file
                                              it opens is the bridge's (nd_park) */
static int      g_busy;                    /* redir_dispatch is running (ND_POLL) */
static int      g_parked;                  /* nd_park(0) has come, and neither the
                                              way back nor a call of the bridge's:
                                              the network may not be moving, and no
                                              break is looked for (OPLOCKS) */

/* ---- oplocks (OPLOCKS, below) ---- */
#define OPL_NONE  0                /* none, or the server has taken it back */
#define OPL_HOME  1                /* held: reads, writes and locks may be
                                      kept here */
#define OPL_IDLE  2                /* held at the server, nothing kept here:
                                      a file of 4GB or more, a file open
                                      here twice, or after a park */
#define OPL_PAGES 8                /* the read pages, all files */
#define OPL_PAGE  4096U            /* ...of this many bytes; and the most one
                                      gathered write holds */
#define OPL_LATE    546UL          /* ticks (30 s): a poll later than this may
                                      have let the server give up on us */
#define OPL_RUNAGE   36UL          /* ticks (2 s): a gathered write goes out */
#define OPL_HELDAGE  91UL          /* ticks (5 s): a held close goes out */
#define OPL_DIDREAD   1            /* open[].did: it has read... */
#define OPL_DIDWRITE  2            /* ...it has written */

static int      g_polls;                   /* ND_POLL has come: the kernel tells
                                              this driver of its idle moments */
static int      g_opl;                     /* slots with an oplock, all drives */
static int      g_askopl;                  /* the open now going asks for one */
static int      g_nooplock;                /* /NOOPLOCK: no open asks for one */

/* =================================================================== */
/* small helpers                                                       */
/* =================================================================== */

static char upper( char ch )
{
    return ( ch >= 'a' && ch <= 'z' ) ? (char)( ch - 32 ) : ch;
}

static int slen( const char *s )
{
    int n = 0;
    while ( s[n] ) n++;
    return n;
}

static void scopy( char *to, const char *from, int max )
{
    int i;
    for ( i = 0; i + 1 < max && from[i]; i++ ) to[i] = from[i];
    to[i] = 0;
}

/* =================================================================== */
/* a Windows FILETIME (100ns since 1601) -> a DOS (date<<16)|time       */
/* =================================================================== */

/* (hi:lo) / d -> (qhi:qlo), remainder in *rem.  Restoring division, so
   no 64-bit type is needed (the codebase is deliberately __int64-free). */
static void div64( uint32_t hi, uint32_t lo, uint32_t d, uint32_t *qhi, uint32_t *qlo, uint32_t *rem )
{
    uint32_t remder = 0, qh = 0, ql = 0;
    int i;
    for ( i = 0; i < 64; i++ ) {
        uint32_t bit = ( hi >> 31 ) & 1;
        remder = ( remder << 1 ) | bit;
        hi = ( hi << 1 ) | ( lo >> 31 );
        lo <<= 1;
        qh = ( qh << 1 ) | ( ql >> 31 );
        ql <<= 1;
        if ( remder >= d ) { remder -= d; ql |= 1; }
    }
    *qhi = qh; *qlo = ql; *rem = remder;
}

/* days since 1970-01-01 (may be negative) -> civil year/month/day
   (Howard Hinnant's algorithm) */
static void civil( long z, int *yy, int *mm, int *dd )
{
    long era, doe, yoe, y, doy, mp, d, m;
    z += 719468;
    era = ( z >= 0 ? z : z - 146096 ) / 146097;
    doe = z - era * 146097;
    yoe = ( doe - doe / 1460 + doe / 36524 - doe / 146096 ) / 365;
    y   = yoe + era * 400;
    doy = doe - ( 365 * yoe + yoe / 4 - yoe / 100 );
    mp  = ( 5 * doy + 2 ) / 153;
    d   = doy - ( 153 * mp + 2 ) / 5 + 1;
    m   = mp < 10 ? mp + 3 : mp - 9;
    *yy = (int)( y + ( m <= 2 ) );
    *mm = (int)m;
    *dd = (int)d;
}

static uint32_t filetime_to_dos( uint32_t lo, uint32_t hi )
{
    uint32_t shi, slo, rem, dhi, dlo, sod;
    long days;
    int year, month, day, hour, minute, second;
    uint32_t dosdate, dostime;

    if ( lo == 0 && hi == 0 ) return ( 0x0021UL << 16 );   /* 1980-01-01 */

    div64( hi, lo, 10000000UL, &shi, &slo, &rem );         /* seconds since 1601 */
    div64( shi, slo, 86400UL, &dhi, &dlo, &sod );          /* days + sec-of-day */
    days = (long)dlo - 134774L;                            /* -> days since 1970 */

    civil( days, &year, &month, &day );
    if ( year < 1980 ) { year = 1980; month = 1; day = 1; sod = 0; }
    if ( year > 2107 ) { year = 2107; month = 12; day = 31; sod = 86399; }

    hour   = (int)( sod / 3600 );
    minute = (int)( ( sod % 3600 ) / 60 );
    second = (int)( sod % 60 );

    dosdate = ( (uint32_t)( year - 1980 ) << 9 ) | ( (uint32_t)month << 5 ) | (uint32_t)day;
    dostime = ( (uint32_t)hour << 11 ) | ( (uint32_t)minute << 5 ) | ( (uint32_t)( second / 2 ) );
    return ( dosdate << 16 ) | dostime;
}

/* =================================================================== */
/* the zone a share's times are shown in                                */
/* =================================================================== */

/* AN SMB2 SERVER GIVES EVERY TIME IN UTC, and until 2026-12-13 they were
   shown as they came: a file saved at noon in Chicago was listed at 6
   in the evening, and a date 5701h set came back moved.  The machine's
   clock is its local time and DOS keeps no zone, so the zone is worked
   out once, at the mount: the DOS clock the kernel sends with
   REDIR_MOUNT less the server's clock in its NEGOTIATE answer, to the
   nearest offset a zone has.  Every time is then shown moved by it and
   every time given back moved by it again, so the two agree.  As
   Windows's FileTimeToLocalFileTime moves one: by this machine's offset
   of now - a summer file seen in winter is an hour off, as there.  The
   offset stays the mount's until the next NET USE, across a change of
   daylight saving time.  A clock wrong by more than half the way to the
   next zone's offset (half an hour in most places) takes that zone; one
   past -12:30 or +14:30 from the server's, or a server that gives no
   clock, gives no move.  SMB1 is left as Microsoft's DOS redirector
   shows it: in the server's own local time, which is what that protocol
   carries (SMB1.C, find_walk; Windows for Workgroups 3.11 on MS-DOS
   6.22, measured). */
static const int16_t g_zones[] = {
    -720, -660, -600, -570, -540, -480, -420, -360, -300, -240, -210, -180, -120,
    -60, 0, 60, 120, 180, 210, 240, 270, 300, 330, 345, 360, 390, 420, 480,
    525, 540, 570, 600, 630, 660, 720, 765, 780, 825, 840
};

static long dist( long a, long b )
{
    return ( a > b ) ? a - b : b - a;
}

/* the move from the server's clock (sys_lo:sys_hi, a UTC FILETIME) to
   this machine's ('stamp', DOS-packed: date << 16 | time), in minutes */
static long zone_bias( uint32_t stamp, uint32_t sys_lo, uint32_t sys_hi )
{
    uint32_t lo, hi, qhi, rem, here, there;
    long diff, best;
    int i;

    if ( stamp == 0 || ( sys_lo == 0 && sys_hi == 0 ) ) return 0;
    smb1_dos_filetime( (unsigned int)( stamp >> 16 ), (unsigned int)( stamp & 0xFFFFUL ), &lo, &hi );
    div64( hi, lo, 600000000UL, &qhi, &here, &rem );        /* minutes since 1601 */
    div64( sys_hi, sys_lo, 600000000UL, &qhi, &there, &rem );
    diff = ( here >= there ) ? (long)( here - there ) : -(long)( there - here );
    if ( diff < -750L || diff > 870L ) return 0;           /* past -12:30 or +14:30 */
    best = g_zones[0];
    for ( i = 1; i < (int)( sizeof( g_zones ) / sizeof( g_zones[0] ) ); i++ ) {
        if ( dist( diff, g_zones[i] ) < dist( diff, best ) ) best = g_zones[i];
    }
    return best;
}

/* the move for c's times: an SMB2 connection's; the SMB1 engine gives the
   server's local times already */
static long conn_bias( const netconn *c )
{
    return ( c->proto == 2 ) ? c->bias : 0;
}

/* a server's FILETIME as the DOS stamp shown, moved by 'bias' */
static uint32_t shown_time( long bias, uint32_t lo, uint32_t hi )
{
    smb1_ft_shift( &lo, &hi, bias );
    return filetime_to_dos( lo, hi );
}

/* =================================================================== */
/* path canonicalisation and the DOS 8.3 wildcard match                 */
/* =================================================================== */

/* fold "." and "..", turn '/' into '\', drop a leading slash: a
   share-relative path with no leading backslash.  'dst' holds 'dmax'
   bytes; -1 (and an empty 'dst') when the path does not fit, or when a
   ".." would climb above the share's root - MS-DOS 6.22's answer to that
   is "path not found" in every call, its TransPath refusing the name
   before any redirector sees it (DOS4SRC dos\macro2.asm, SkipBack).
   Until 2026-12-01 the root's parent here was the root, so a create of
   "K:\..\X.DAT" made K:\X.DAT. */
static int canon( const char *src, char *dst, int dmax )
{
    const char *p = src;
    int out = 0;

    while ( *p == '\\' || *p == '/' ) p++;
    while ( *p ) {
        char comp[260];
        int clen = 0;
        while ( *p && *p != '\\' && *p != '/' ) {
            if ( clen < 259 ) comp[clen++] = *p;
            p++;
        }
        comp[clen] = 0;
        while ( *p == '\\' || *p == '/' ) p++;
        if ( clen == 0 ) continue;
        if ( comp[0] == '.' && comp[1] == 0 ) continue;
        if ( comp[0] == '.' && comp[1] == '.' && comp[2] == 0 ) {
            int i = out;
            if ( i == 0 ) { dst[0] = 0; return -1; }      /* above the root */
            while ( i > 0 && dst[i - 1] != '\\' ) i--;
            if ( i > 0 ) i--;
            out = i;
            continue;
        }
        if ( out + ( out > 0 ? 1 : 0 ) + clen >= dmax ) { dst[0] = 0; return -1; }
        if ( out > 0 ) dst[out++] = '\\';
        { int i; for ( i = 0; i < clen; i++ ) dst[out++] = comp[i]; }
    }
    dst[out] = 0;
    return 0;
}

/* split a find path (canonical, share-relative) into its directory and
   its last component (the wildcard).  'dir' and 'pat' hold 260 bytes
   each; 'pat' is the last component as typed. */
static void split_find( const char *path, char *dir, char *pat )
{
    int len = slen( path ), cut = -1, i;
    for ( i = 0; i < len; i++ )
        if ( path[i] == '\\' || path[i] == '/' ) cut = i;
    if ( cut < 0 ) {
        dir[0] = 0;
        scopy( pat, path, 260 );
    } else {
        for ( i = 0; i < cut && i < 259; i++ ) dir[i] = path[i];
        dir[i] = 0;
        scopy( pat, path + cut + 1, 260 );
    }
    if ( pat[0] == 0 ) { pat[0] = '*'; pat[1] = 0; }       /* "DIR\" -> "*" */
}

/* 'raw' (the drive already stripped) as a canonical path from the share's
   root: a relative path is taken from the drive's current directory.
   -1 when it does not fit 'dmax', or climbs above the root.  *trail is
   set when the text ends in a separator after a name - "K:\DOS\", which
   to MS-DOS is no name at all in K:\DOS (3 in every call but 60h, which
   spells it with the "\"); "K:\" and "\" are the root, and not that.
   RMDOS has taken the "\" off before a name gets here and asks about it
   itself (rn_trail). */
static int fullpath( const session *s, const char *raw, char *dst, int dmax, int *trail )
{
    char tmp[NET_CWD_MAX + 262];
    int n = 0, i, rc;

    *trail = 0;
    if ( raw[0] == '\\' || raw[0] == '/' || s->cwd[0] == 0 ) {
        rc = canon( raw, dst, dmax );
    } else {
        for ( i = 0; s->cwd[i] && n < NET_CWD_MAX - 1; i++ ) tmp[n++] = s->cwd[i];
        tmp[n++] = '\\';
        for ( i = 0; raw[i] && n < (int)sizeof( tmp ) - 1; i++ ) tmp[n++] = raw[i];
        if ( raw[i] ) { dst[0] = 0; return -1; }
        tmp[n] = 0;
        rc = canon( tmp, dst, dmax );
    }
    if ( rc == 0 && dst[0] != 0 ) {
        n = slen( raw );
        if ( n > 0 && ( raw[n - 1] == '\\' || raw[n - 1] == '/' ) ) *trail = 1;
    }
    return rc;
}

/* a wildcard in any component of 'path' but its last: MS-DOS refuses the
   name whole, 3 in every call (CopyComponent's cMeta count) */
static int wild_inside( const char *path )
{
    int i, cut = -1;
    for ( i = 0; path[i]; i++ ) if ( path[i] == '\\' ) cut = i;
    for ( i = 0; i < cut; i++ ) if ( path[i] == '*' || path[i] == '?' ) return 1;
    return 0;
}

/* a long name against a wildcard pattern, as Windows matches one: case
   does not matter, '*' is any run of characters and '?' any one, and
   "*.*" is everything (a name need not have a dot) */
static int wild_match( const char *pat, const char *name )
{
    const char *star = (const char *)0, *back = (const char *)0;

    if ( pat[0] == '*' && pat[1] == '.' && pat[2] == '*' && pat[3] == 0 ) return 1;
    while ( *name ) {
        if ( *pat == '*' ) { star = ++pat; back = name; continue; }
        if ( *pat && ( *pat == '?' || upper( *pat ) == upper( *name ) ) ) { pat++; name++; continue; }
        if ( star ) { pat = star; name = ++back; continue; }
        return 0;
    }
    while ( *pat == '*' ) pat++;
    if ( pat[0] == '.' && pat[1] == '*' && pat[2] == 0 ) return 1;   /* "NAME.*" takes "NAME" */
    return *pat == 0;
}

/* is 'name' already an 8.3 name, in either case?  (then it is its own
   short name, upper-cased - the server does not mind which) */
static int is83( const char *name )
{
    int i, base = 0, ext = -1;
    if ( name[0] == '.' ) return name[1] == 0 || ( name[1] == '.' && name[2] == 0 );
    for ( i = 0; name[i]; i++ ) {
        char ch = name[i];
        if ( ch == '.' ) { if ( ext >= 0 ) return 0; ext = 0; continue; }
        if ( ch == ' ' || ch == '+' || ch == ',' || ch == ';' || ch == '=' ||
             ch == '[' || ch == ']' ) return 0;
        if ( ext >= 0 ) { if ( ++ext > 3 ) return 0; }
        else if ( ++base > 8 ) return 0;
    }
    return base > 0 && ext != 0;
}

/* an ASCIIZ name -> its 8.3 display form and its 11-byte FCB form */
static void to83( const char *name, char *disp, uint8_t *fcb )
{
    int i, pos, dp = 0;
    const char *dot, *p;

    for ( i = 0; i < 11; i++ ) fcb[i] = ' ';

    if ( name[0] == '.' && name[1] == 0 ) {
        fcb[0] = '.';
        disp[0] = '.'; disp[1] = 0;
        return;
    }
    if ( name[0] == '.' && name[1] == '.' && name[2] == 0 ) {
        fcb[0] = '.'; fcb[1] = '.';
        disp[0] = '.'; disp[1] = '.'; disp[2] = 0;
        return;
    }

    /* the last '.' splits name from extension */
    dot = (const char *)0;
    for ( p = name; *p; p++ ) if ( *p == '.' ) dot = p;

    pos = 0;
    for ( p = name; *p && pos < 8; p++ ) {
        if ( dot && p == dot ) break;
        fcb[pos] = (uint8_t)upper( *p );
        disp[dp++] = upper( *p );
        pos++;
    }
    if ( dot ) {
        disp[dp++] = '.';
        pos = 8;
        for ( p = dot + 1; *p && pos < 11; p++ ) {
            fcb[pos] = (uint8_t)upper( *p );
            disp[dp++] = upper( *p );
            pos++;
        }
        if ( disp[dp - 1] == '.' ) dp--;                   /* a trailing dot */
    }
    disp[dp] = 0;
}

/* a DOS wildcard pattern -> its 11-byte FCB form ('*' fills with '?') */
static void pat83( const char *pat, uint8_t *fcb )
{
    int i, pos;
    const char *p = pat;

    for ( i = 0; i < 11; i++ ) fcb[i] = ' ';
    pos = 0;
    while ( *p && *p != '.' ) {
        if ( *p == '*' ) { while ( pos < 8 ) fcb[pos++] = '?'; while ( *p && *p != '.' ) p++; break; }
        if ( pos < 8 ) fcb[pos++] = ( *p == '?' ) ? '?' : (uint8_t)upper( *p );
        p++;
    }
    if ( *p == '.' ) p++;
    pos = 8;
    while ( *p ) {
        if ( *p == '*' ) { while ( pos < 11 ) fcb[pos++] = '?'; break; }
        if ( pos < 11 ) fcb[pos++] = ( *p == '?' ) ? '?' : (uint8_t)upper( *p );
        p++;
    }
}

static int fcb_match( const uint8_t *pat, const uint8_t *name )
{
    int i;
    for ( i = 0; i < 11; i++ )
        if ( pat[i] != '?' && pat[i] != name[i] ) return 0;
    return 1;
}

/* the DOS directory-search attribute rule (FAT.INC fat_search's): 08h
   alone, the read-only and archive bits not counted, asks for the volume
   label and nothing else; a label is found by any search with 08h in it;
   hidden and system entries only when asked for (SRCH_FILTER), and
   directories only with 10h.  Any 08h made a label search until
   2026-12-20, and 4Eh or 11h with 0Ah, 18h or 3Fh found no file on a
   share (FCB2.TXT). */
static int attr_match( uint8_t ent, uint8_t srch )
{
    uint8_t asked = (uint8_t)( srch & ~( ATTR_READONLY | ATTR_ARCHIVE | 0x80 ) );

    if ( ( ent & ( ATTR_VOLUME | ATTR_DIR ) ) == ATTR_VOLUME ) return ( srch & ATTR_VOLUME ) != 0;
    if ( ent & ATTR_VOLUME ) return 0;                     /* 08h with 10h: no kind */
    if ( asked == ATTR_VOLUME ) return 0;                  /* the label alone */
    if ( srch & 0x80 ) {                                   /* SRCH_FILTER */
        uint8_t hs = ent & ( ATTR_HIDDEN | ATTR_SYSTEM );
        if ( hs & ~srch ) return 0;
    }
    if ( ent & ATTR_DIR ) {
        if ( !( srch & ATTR_DIR ) ) return 0;
    }
    return 1;
}

/* =================================================================== */
/* the SMB2 transport callbacks                                         */
/* =================================================================== */

/* (after a long wait that ran out with the connection up - outwaited,
   sess_long - nothing more is sent on it in this call: each request
   would wait again for a server that has not answered in 60 s.  The
   next call makes the connection again.) */
static int drv_smb_send( void *ctx, const uint8_t *buf, int len )
{
    const netconn *c = (const netconn *)ctx;
    if ( c->outwaited ) return -1;
    return dsock_send( c->sock, buf, (unsigned int)len, 5000 );
}
static int drv_smb_recv( void *ctx, uint8_t *buf, int len )
{
    netconn *c = (netconn *)ctx;
    int got = dsock_recvwait( c->sock, buf, (unsigned int)len, c->wait_ms );
    if ( got == 0 && c->wait_ms == NET_BREAK_WAIT_MS && !dsock_closed( c->sock ) ) c->outwaited = 1;
    return got;
}

/* The same callbacks over NetBEUI.  The SMB1 engine speaks NetBIOS over
   TCP: a 4-byte header (type, length) on every message, and a SESSION
   REQUEST first.  Over NetBEUI the session is NetBIOS's own and messages
   keep their bounds, so the header is taken off on the way out and made
   from the message's length on the way in, and the SESSION REQUEST is
   answered here with the positive response it would have had. */
static int nb_smb_send( void *ctx, const uint8_t *buf, int len )
{
    netconn *s = (netconn *)ctx;
    unsigned int plen;

    if ( len < 4 || s->outwaited ) return -1;      /* (outwaited: drv_smb_send) */
    if ( buf[0] == 0x81 ) {             /* SESSION REQUEST: already in session */
        s->nb_pend[0] = 0x82;
        s->nb_pend[1] = s->nb_pend[2] = s->nb_pend[3] = 0;
        s->nb_pendn = 4;
        s->nb_pendoff = 0;
        return len;
    }
    if ( buf[0] != 0x00 ) return len;   /* a keepalive: NetBEUI has its own */
    plen = ( (unsigned int)( buf[1] & 1 ) << 16 ) | ( (unsigned int)buf[2] << 8 ) | buf[3];
    if ( (unsigned int)len != 4 + plen ) return -1; /* the engine sends whole messages */
    return dnb_send( s->nbh, buf + 4, plen, 15000 ) ? len : -1;
}
static int nb_smb_recv( void *ctx, uint8_t *buf, int len )
{
    netconn *s = (netconn *)ctx;
    unsigned int n;

    if ( len <= 0 ) return 0;
    if ( s->nb_pendoff == s->nb_pendn && s->nb_msgleft == 0 ) {
        n = dnb_wait( s->nbh, s->wait_ms );     /* the next message: make its header */
        if ( n == 0 ) {
            if ( s->wait_ms == NET_BREAK_WAIT_MS && !dnb_ended( s->nbh ) ) s->outwaited = 1;
            return 0;
        }
        s->nb_pend[0] = 0x00;
        s->nb_pend[1] = (uint8_t)( ( n >> 16 ) & 1 );
        s->nb_pend[2] = (uint8_t)( n >> 8 );
        s->nb_pend[3] = (uint8_t)n;
        s->nb_pendn = 4;
        s->nb_pendoff = 0;
        s->nb_msgleft = n;
    }
    if ( s->nb_pendoff < s->nb_pendn ) {
        n = (unsigned int)( s->nb_pendn - s->nb_pendoff );
        if ( n > (unsigned int)len ) n = (unsigned int)len;
        memcpy( buf, s->nb_pend + s->nb_pendoff, n );
        s->nb_pendoff += (int)n;
        return (int)n;
    }
    n = s->nb_msgleft < (unsigned int)len ? s->nb_msgleft : (unsigned int)len;
    n = dnb_recv( s->nbh, buf, n );
    s->nb_msgleft -= n;
    return (int)n;
}

/* =================================================================== */
/* connections - ONE PER SERVER LOGON, shared by every drive on it      */
/*                                                                      */
/* Each drive used to make its own TCP connection and its own logon.   */
/* A logon says VcNumber 0, which Windows Server 2003 takes to mean the */
/* client has restarted, and it ends the client's other connections:   */
/* the third drive mapped to a server took the first one with it.  So   */
/* drives on one server with the same credentials share a connection,  */
/* each with a tree of its own, as a DOS or Windows client does; a      */
/* second logon (other credentials) says VcNumber 1.  And a connection  */
/* the server has dropped - its idle disconnect, a restart - is made    */
/* again with the credentials kept here, and the request run again      */
/* (conn_revive, redir_dispatch).                                       */
/* =================================================================== */

static int same_text( const char *a, const char *b )
{
    while ( *a && upper( *a ) == upper( *b ) ) { a++; b++; }
    return *a == 0 && *b == 0;
}

static int conn_broken( const netconn *c )
{
    return ( c->proto == 1 ) ? c->u.c1.broken : c->u.c2.broken;
}

static uint32_t conn_status( const netconn *c )
{
    return ( c->proto == 1 ) ? c->u.c1.last_status : smb2_status( &c->u.c2 );
}

/* the connection, or its logon or tree, is gone: the server ended it, or
   said so in the last answer */
static int conn_lost( const netconn *c )
{
    uint32_t st;
    if ( conn_broken( c ) ) return 1;
    st = conn_status( c );
    return st == 0xC000035CUL ||        /* STATUS_NETWORK_SESSION_EXPIRED */
           st == 0xC0000203UL ||        /* STATUS_USER_SESSION_DELETED */
           st == 0xC00000C9UL ||        /* STATUS_NETWORK_NAME_DELETED */
           st == 0x005B0002UL ||        /* SMB1 ERRSRV/ERRbaduid */
           st == 0x00050002UL;          /* SMB1 ERRSRV/ERRinvnid */
}

/* requests put to a server in the op redir_dispatch is running (net_gone) */
static unsigned int g_asked;

static int run_flush( void );
static void opl_conn( netconn *c );
static void opl_conn_gone( netconn *c );

/* the drive's tree, for the engine's next request */
static void tree_set( session *s )
{
    if ( s->nc->proto == 1 ) s->nc->u.c1.tree_id = s->tid;
    else                     s->nc->u.c2.tree_id = s->tid;
}

/* every request this drive makes is on its own tree; and NOTHING KEPT
   HERE GOES UNSENT PAST IT (OPLOCKS): a gathered write goes out first,
   so that a break found while the request's answer is awaited never
   needs a write in its answer.  Only before a request: sess_ready, at
   the start of every call, sets the tree alone. */
static void sess_tree( session *s )
{
    g_asked++;
    (void)run_flush();
    tree_set( s );
}

static void conn_hangup( netconn *c )
{
    if ( c->sock ) dsock_close( c->sock );
    if ( c->nbh ) dnb_hangup( c->nbh );
    c->sock = 0;
    c->nbh = 0;
}

static int starts( const char *text, const char *head )
{
    while ( *head ) if ( *text++ != *head++ ) return 0;
    return 1;
}

/* the engine's stage when it gave up -> MNT_*.  SMB2 says "negotiate",
   "session-setup(n)", "tree-connect"; SMB1 "negotiate", "session
   request", "session setup", "tree connect". */
static unsigned int mount_step( const char *stage )
{
    if ( starts( stage, "session r" ) ) return MNT_NETBIOS;
    if ( starts( stage, "session" ) )   return MNT_LOGON;
    if ( starts( stage, "tree" ) )      return MNT_SHARE;
    return MNT_DIALECT;
}

/* make c's connection and logon, and connect 'share' on it: TCP to c->ip
   (445 with SMB2 when c->want is 2, else 139), or NetBEUI when c->ip is 0.
   c->proto says which engine answered.  0, or a MNT_* step with *srvstatus
   the server's answer at it. */
static unsigned int conn_open( netconn *c, const char *share, uint32_t *srvstatus )
{
    uint32_t seed;
    int rc = -1, i;

    /* VcNumber 1 while another logon to this server is up, at a reconnect
       as at a mount: 0 would end that one (Windows Server 2003) */
    c->vc = 0;
    for ( i = 0; i < NET_DRIVES; i++ ) {
        netconn *k = g_conn[i];
        if ( k == (netconn *)0 || k == c || k->ip != c->ip ) continue;
        if ( c->ip == 0 && !same_text( k->server, c->server ) ) continue;
        if ( !conn_broken( k ) ) c->vc = 1;
    }
    seed = nds_ticks() * 2654435761UL + (uint32_t)c->vc;
    *srvstatus = 0;
    c->nb_pendn = c->nb_pendoff = 0;
    c->nb_msgleft = 0;
    c->wait_ms = NET_WAIT_MS;
    c->outwaited = 0;
    if ( c->ip == 0 ) {
        /* NetBEUI, with SMB1 - the only SMB that runs over it */
        c->proto = 1;
        c->nbh = dnb_call( c->server, 0x20, 8000 );     /* the server service */
        if ( c->nbh == 0 ) return MNT_NONAME;
        smb1_vc_number = c->vc;
        smb1_mpx_count = 1;                     /* no oplocks over NetBEUI */
        rc = smb1_connect( &c->u.c1, nb_smb_send, nb_smb_recv, (void *)c, seed,
                           c->server, share, c->user, c->pass, c->domain );
    } else {
        c->proto = c->want;
        c->sock = dsock_open( SOCK_STREAM );
        if ( c->sock == 0 ) return MNT_MEMORY;
        if ( !dsock_connect( c->sock, c->ip, (uint16_t)( ( c->proto == 1 ) ? 139 : 445 ), 5000 ) ) {
            /* nothing on 445: a server that speaks only SMB1 (Windows for
               Workgroups, NT 3.x, SMBSRV) is tried on 139, as with /SMB1 */
            conn_hangup( c );
            if ( c->proto == 2 ) {
                c->proto = 1;
                c->sock = dsock_open( SOCK_STREAM );
                if ( c->sock && !dsock_connect( c->sock, c->ip, 139, 5000 ) ) conn_hangup( c );
            }
            if ( c->sock == 0 ) return MNT_CONNECT;
        }
        if ( c->proto == 2 ) {
            rc = smb2_connect( &c->u.c2, drv_smb_send, drv_smb_recv, (void *)c, seed,
                               c->server, share, c->user, c->pass, c->domain );
            if ( rc != 0 && smb2_smb1_only( &c->u.c2 ) ) {
                /* the server answered in SMB1 (Windows Server 2003, an
                   older NAS): SMB1 on 139, as with /SMB1 */
                conn_hangup( c );
                c->proto = 1;
                c->sock = dsock_open( SOCK_STREAM );
                if ( c->sock && !dsock_connect( c->sock, c->ip, 139, 5000 ) ) conn_hangup( c );
                if ( c->sock == 0 ) return MNT_CONNECT;
            }
        }
        if ( c->proto == 1 ) {
            dsock_nbname( smb1_calling );       /* introduce ourselves by /NAME= */
            smb1_vc_number = c->vc;
            /* 2: a break's answer beside a request (OPLOCKS); 1 with
               /NOOPLOCK, as before oplocks */
            smb1_mpx_count = g_nooplock ? 1 : 2;
            rc = smb1_connect( &c->u.c1, drv_smb_send, drv_smb_recv, (void *)c, seed,
                               c->server, share, c->user, c->pass, c->domain );
        }
    }
    if ( rc == 0 && c->proto == 1 ) opl_conn( c );
    if ( rc != 0 ) {
        unsigned int step;
        if ( c->proto == 1 ) {
            step = mount_step( smb1_stage( &c->u.c1 ) );
            *srvstatus = c->u.c1.last_status;
        } else {
            step = mount_step( smb2_stage( &c->u.c2 ) );
            *srvstatus = smb2_status( &c->u.c2 );
        }
        conn_hangup( c );
        return step;
    }
    return 0;
}

/* the drive's tree on its connection: connect the share again when the
   connection was made afresh since (another drive revived it).  0, or -1. */
static int tree_again( session *s )
{
    netconn *c = s->nc;
    int rc;

    (void)run_flush();                      /* a request: as sess_tree (OPLOCKS) */
    if ( c->proto == 1 ) {
        rc = smb1_tree_connect( &c->u.c1, c->server, s->share, c->pass );
        s->tid = c->u.c1.tree_id;
    } else {
        rc = smb2_tree_connect( &c->u.c2, c->server, s->share );
        s->tid = c->u.c2.tree_id;
    }
    if ( rc != 0 ) return -1;
    s->tgen = c->gen;
    return 0;
}

/* make the drive's connection again: the server ended it.  Every drive on
   it reconnects its tree when it is next used (tgen); open files are
   opened again by name (file_ready).  0, or -1 when the server is still
   not there or will not have us. */
static int conn_revive( session *s )
{
    netconn *c = s->nc;
    uint32_t srvstatus;

    opl_conn_gone( c );                     /* its oplocks went with it */
    conn_hangup( c );
    if ( conn_open( c, s->share, &srvstatus ) != 0 ) return -1;
    c->gen++;
    s->tid = ( c->proto == 1 ) ? c->u.c1.tree_id : c->u.c2.tree_id;
    s->tgen = c->gen;
    return 0;
}

/* before a request: the connection there, the drive's tree on it, and the
   engine pointed at that tree.  0, or -1 (the request then fails as the
   server's answer says) */
static int sess_ready( session *s )
{
    netconn *c = s->nc;
    if ( conn_broken( c ) && conn_revive( s ) != 0 ) return -1;
    if ( s->tgen != c->gen && tree_again( s ) != 0 ) {
        if ( !conn_lost( c ) || conn_revive( s ) != 0 ) return -1;
    }
    tree_set( s );                          /* (no request: OPLOCKS, sess_tree) */
    return 0;
}

/* =================================================================== */
/* sessions - one code path over the two engines, chosen by the conn    */
/* =================================================================== */

static int sess_list_dir( session *s, const char *dir, const char *pat,
                          void ( *emit )( void *, const smb2_dirent * ), void *user )
{
    sess_tree( s );
    if ( s->nc->proto == 1 ) return smb1_list_dir( &s->nc->u.c1, dir, pat, emit, user );
    return smb2_list_dir( &s->nc->u.c2, dir, pat, emit, user );
}
/* REQUESTS THE SERVER MAY HOLD FOR ANOTHER CLIENT wait longer.  A server
   that has given another client an oplock on a file breaks that oplock
   before it answers a request that conflicts with it - an open, a delete,
   a rename, a change of attributes - and answers once that client has
   written back what it kept and let go, or, when that client says
   nothing, after 39 to 45 s (Windows Server 2003, OP56).  Such a request
   waited 6 s, was counted a lost connection, ran again on a new one, and
   failed 54 after about 12 s, while the server was still working on it.
   These requests now wait up to NET_BREAK_WAIT_MS while the connection is
   up.  A long wait that runs out with the connection up (outwaited) fails
   the request and is not run again: the connection is counted lost, and
   the next request makes it again.  A connection that ends during the wait
   is made again and the request run once more, as before.  Every other
   request keeps NET_WAIT_MS, and so does one that follows a request of
   the same call that went unanswered (the connection broken): that
   server did not answer in 6 s. */
static void sess_long( session *s, int on )
{
    s->nc->wait_ms = ( on && !conn_broken( s->nc ) ) ? NET_BREAK_WAIT_MS : NET_WAIT_MS;
}

/* open as DOS asks: 'mode' DOS's open mode (access and sharing), 'attrs'
   the attributes a file the open makes is given */
static int sess_open( session *s, const char *path, unsigned int mode, unsigned int attrs,
                      uint32_t disp, smb2_fh *fh )
{
    int rc;

    sess_tree( s );
    sess_long( s, 1 );
    if ( s->nc->proto == 1 ) {
        smb1_client *cl = &s->nc->u.c1;
        cl->oplocks = g_askopl && s->nc->oplocks;  /* do_open's (OPLOCKS) */
        rc = smb1_open_dos( cl, path, mode, attrs, disp, fh );
        cl->oplocks = 0;
    } else {
        rc = smb2_open_dos( &s->nc->u.c2, path, mode, attrs, disp, fh );
    }
    sess_long( s, 0 );
    return rc;
}
static int sess_read( session *s, const smb2_fh *fh, uint32_t lo, uint32_t hi, uint8_t *buf, int len )
{
    sess_tree( s );
    if ( s->nc->proto == 1 ) return smb1_read( &s->nc->u.c1, fh, lo, hi, buf, len );
    return smb2_read( &s->nc->u.c2, fh, lo, hi, buf, len );
}
static int sess_write( session *s, const smb2_fh *fh, uint32_t lo, uint32_t hi, const uint8_t *buf, int len )
{
    sess_tree( s );
    if ( s->nc->proto == 1 ) return smb1_write( &s->nc->u.c1, fh, lo, hi, buf, len );
    return smb2_write( &s->nc->u.c2, fh, lo, hi, buf, len );
}
/* close; td = (date << 16) | time, the last write time 5701h gave the file,
   goes with it (0: none) - SMB1's CLOSE has a field for it, SMB2 takes a
   SET_INFO on the handle first */
static void sess_close( session *s, const smb2_fh *fh, uint32_t td )
{
    unsigned int date = (unsigned int)( td >> 16 );
    unsigned int dostime = (unsigned int)( td & 0xFFFFUL );
    uint32_t lo = 0, hi = 0;

    sess_tree( s );
    if ( s->nc->proto == 1 ) {
        smb1_close_dated( &s->nc->u.c1, fh, date, dostime );
        return;
    }
    if ( date != 0 ) {
        smb1_dos_filetime( date, dostime, &lo, &hi );
        smb1_ft_shift( &lo, &hi, -conn_bias( s->nc ) );    /* to the server's UTC */
    }
    smb2_close_dated( &s->nc->u.c2, fh, lo, hi );
}
/* close 'old' and open 'path' again with 'disp', 'mode' and 'attrs' as
   sess_open: SMB2 in one compound request, SMB1 (whose CLOSE cannot be
   chained) as the two */
static int sess_reopen( session *s, const smb2_fh *old, const char *path, unsigned int mode,
                        unsigned int attrs, uint32_t disp, smb2_fh *fh )
{
    int rc;

    sess_tree( s );
    if ( s->nc->proto == 1 ) smb1_close_dated( &s->nc->u.c1, old, 0, 0 );
    sess_long( s, 1 );
    if ( s->nc->proto == 1 ) {
        smb1_client *cl = &s->nc->u.c1;
        cl->oplocks = g_askopl && s->nc->oplocks;  /* as sess_open */
        rc = smb1_open_dos( cl, path, mode, attrs, disp, fh );
        cl->oplocks = 0;
    } else {
        rc = smb2_reopen_dos( &s->nc->u.c2, old, path, mode, attrs, disp, fh );
    }
    sess_long( s, 0 );
    return rc;
}
static int sess_delete( session *s, const char *path )
{
    int rc;

    sess_tree( s );
    sess_long( s, 1 );
    rc = ( s->nc->proto == 1 ) ? smb1_delete( &s->nc->u.c1, path ) : smb2_delete( &s->nc->u.c2, path );
    sess_long( s, 0 );
    return rc;
}
static int sess_mkdir( session *s, const char *path )
{
    sess_tree( s );
    return ( s->nc->proto == 1 ) ? smb1_mkdir( &s->nc->u.c1, path ) : smb2_mkdir( &s->nc->u.c2, path );
}
static int sess_rmdir( session *s, const char *path )
{
    sess_tree( s );
    return ( s->nc->proto == 1 ) ? smb1_rmdir( &s->nc->u.c1, path ) : smb2_rmdir( &s->nc->u.c2, path );
}
static int sess_rename( session *s, const char *oldp, const char *newp )
{
    int rc;

    sess_tree( s );
    sess_long( s, 1 );
    rc = ( s->nc->proto == 1 ) ? smb1_rename( &s->nc->u.c1, oldp, newp ) : smb2_rename( &s->nc->u.c2, oldp, newp );
    sess_long( s, 0 );
    return rc;
}
/* did the last request fail because the name is taken?  NT's
   STATUS_OBJECT_NAME_COLLISION, or LAN Manager's ERRDOS 80, which the
   SMB1 engine keeps as (code << 16) | class */
static int sess_taken( session *s )
{
    uint32_t st = conn_status( s->nc );
    return st == 0xC0000035UL || st == ( ( 80UL << 16 ) | 1UL );
}
/* ...or because the file is open elsewhere in a way this open's sharing
   will not have, or that will not have this one: NT's
   STATUS_SHARING_VIOLATION, or LAN Manager's ERRDOS 32 */
static int sess_sharing( session *s )
{
    uint32_t st = conn_status( s->nc );
    return st == 0xC0000043UL || st == ( ( 32UL << 16 ) | 1UL );
}
/* (A file there that may not be had - somebody else has it open in a way
   that excludes this, or this user may not - is "access denied" to DOS,
   and was "not found" until 2026-11-26.  The status that said so,
   sess_refused, went on 2026-12-01: an open that fails is looked at
   instead (name_why), which tells that from a directory, or a file in a
   directory that is not there.)
   ...or because the name is not there: STATUS_OBJECT_NAME_NOT_FOUND,
   STATUS_NO_SUCH_FILE, or ERRDOS 2 */
static int sess_nofile( session *s )
{
    uint32_t st = conn_status( s->nc );
    return st == 0xC0000034UL || st == 0xC000000FUL || st == ( ( 2UL << 16 ) | 1UL );
}
/* ...or because a directory on the way to it is not:
   STATUS_OBJECT_PATH_NOT_FOUND, or ERRDOS 3 */
static int sess_nopath( session *s )
{
    uint32_t st = conn_status( s->nc );
    return st == 0xC000003AUL || st == ( ( 3UL << 16 ) | 1UL );
}
/* a failed call by name, as DOS answers it: no path 3, no file 2, and
   'other' for the rest.  Until 2026-11-30 a delete of a file that was not
   there said 5, and an open in a directory that was not there said 2. */
static uint32_t sess_missing( session *s, uint32_t other )
{
    if ( sess_nopath( s ) ) return E_NOPATH;
    if ( sess_nofile( s ) ) return E_NOFILE;
    return other;
}
/* the open file ends at lo:hi, cut or stretched: DOS's write of nothing
   (SMB1: a core WRITE of 0 bytes there; SMB2: SET_INFO, end of file) */
static int sess_set_eof( session *s, const smb2_fh *fh, uint32_t lo, uint32_t hi )
{
    sess_tree( s );
    if ( s->nc->proto == 1 ) return smb1_set_eof( &s->nc->u.c1, fh, lo, hi );
    return smb2_set_eof( &s->nc->u.c2, fh, lo, hi );
}
static int sess_setattr( session *s, const char *path, unsigned int attr )
{
    int rc;

    sess_tree( s );
    sess_long( s, 1 );
    rc = ( s->nc->proto == 1 ) ? smb1_setattr( &s->nc->u.c1, path, attr ) : smb2_setattr( &s->nc->u.c2, path, attr );
    sess_long( s, 0 );
    return rc;
}
static int sess_isdir( session *s, const char *path )
{
    sess_tree( s );
    return ( s->nc->proto == 1 ) ? smb1_isdir( &s->nc->u.c1, path ) : smb2_isdir( &s->nc->u.c2, path );
}
static int sess_fs_size( session *s, smb_fs_size *fs )
{
    sess_tree( s );
    return ( s->nc->proto == 1 ) ? smb1_fs_size( &s->nc->u.c1, fs ) : smb2_fs_size( &s->nc->u.c2, fs );
}
/* 68h: the server puts what the open file was given on its disk (FLUSH,
   as Microsoft's redirector sends one, OP56 M1.11; SMB2's, OPF56) */
static int sess_flush( session *s, const smb2_fh *fh )
{
    sess_tree( s );
    return ( s->nc->proto == 1 ) ? smb1_flush( &s->nc->u.c1, fh ) : smb2_flush( &s->nc->u.c2, fh );
}

/* the connection's slot in g_conn, or -1 */
static int conn_slot( const netconn *c )
{
    int i;
    for ( i = 0; i < NET_DRIVES; i++ ) if ( g_conn[i] == c ) return i;
    return -1;
}

/* =================================================================== */
/* a listing's table and long-name pool                                 */
/* =================================================================== */

/* a listing's table and pool given back, the listing emptied */
static void list_free( nlist *l )
{
    if ( l->ent ) nds_free( l->ent );
    if ( l->lpool ) nds_free( l->lpool );
    l->ent = (ncent *)0;
    l->lpool = (char *)0;
    l->entmax = 0;
    l->poolmax = 0;
    l->count = 0;
    l->lpool_used = 0;
}

/* the drive's first listing, with its table and pool at their start
   sizes, made at the mount: a find in a directory they hold asks for no
   memory.  0 when there is none to be had. */
static int list_alloc( session *s )
{
    nlist *l = (nlist *)nds_alloc( sizeof( nlist ) );

    if ( l == (nlist *)0 ) return 0;
    memset( l, 0, sizeof( *l ) );
    l->ent = (ncent *)nds_alloc( (uint32_t)NET_FIND_START * sizeof( ncent ) );
    l->lpool = (char *)nds_alloc( NET_POOL_START );
    if ( l->ent == (ncent *)0 || l->lpool == (char *)0 ) {
        list_free( l );
        nds_free( l );
        return 0;
    }
    l->entmax = NET_FIND_START;
    l->poolmax = NET_POOL_START;
    s->list[0] = l;
    return 1;
}

/* a session's memory, its listings' with it */
static void sess_free( session *s )
{
    int i;

    for ( i = 0; i < NET_FIND_LISTS; i++ ) {
        if ( s->list[i] == (nlist *)0 ) continue;
        list_free( s->list[i] );
        nds_free( s->list[i] );
        s->list[i] = (nlist *)0;
    }
    nds_free( s );
}

/* the listing emptied, and a table or pool that grew back at its start
   size.  The big block goes first, so the small one has its room; if
   even that is not had, there is none until a find needs one. */
static void list_reset( nlist *l )
{
    l->count = 0;
    l->lpool_used = 0;
    l->fshort = 0;
    l->fseen = 0;
    if ( l->entmax > NET_FIND_START ) {
        nds_free( l->ent );
        l->ent = (ncent *)nds_alloc( (uint32_t)NET_FIND_START * sizeof( ncent ) );
        l->entmax = l->ent ? NET_FIND_START : 0;
    }
    if ( l->poolmax > NET_POOL_START ) {
        nds_free( l->lpool );
        l->lpool = (char *)nds_alloc( NET_POOL_START );
        l->poolmax = l->lpool ? NET_POOL_START : 0;
    }
}

/* the find of listing i is over - its last entry handed out, or nothing
   to hand out, or taken back for a new find: the drive's first listing
   is emptied and kept at its start sizes, any other goes back to the
   driver's memory */
static void list_end( session *s, int i )
{
    nlist *l = s->list[i];

    if ( l == (nlist *)0 ) return;
    l->gen = 0;
    if ( i == 0 ) {
        list_reset( l );
        return;
    }
    list_free( l );
    nds_free( l );
    s->list[i] = (nlist *)0;
}

/* a listing for a new find: a free one (the first, made at the mount,
   when it is free), else one made now; with all NET_FIND_LISTS in use,
   the one used longest ago is taken back.  Its index in *at, emptied;
   0 when no memory is to be had. */
static nlist *list_new( session *s, int *at )
{
    int i, pick = -1;
    nlist *l;

    for ( i = 0; i < NET_FIND_LISTS; i++ ) {
        if ( s->list[i] == (nlist *)0 || s->list[i]->gen == 0 ) { pick = i; break; }
    }
    if ( pick < 0 ) {                          /* all in use: the oldest */
        pick = 0;
        for ( i = 1; i < NET_FIND_LISTS; i++ ) {
            if ( s->list[i]->used - s->list[pick]->used > 0x80000000UL ) pick = i;
        }
        list_end( s, pick );
    }
    l = s->list[pick];
    if ( l == (nlist *)0 ) {
        l = (nlist *)nds_alloc( sizeof( nlist ) );
        if ( l == (nlist *)0 ) return (nlist *)0;
        memset( l, 0, sizeof( *l ) );
        s->list[pick] = l;
    }
    list_reset( l );
    *at = pick;
    return l;
}

/* the listing a 4Fh's id names, and its index in *at; 0 when none has
   it (its find is over, or was taken back, or never was) */
static nlist *list_find( session *s, unsigned int gen, int *at )
{
    int i;

    if ( gen == 0 ) return (nlist *)0;
    for ( i = 0; i < NET_FIND_LISTS; i++ ) {
        if ( s->list[i] != (nlist *)0 && s->list[i]->gen == gen ) { *at = i; return s->list[i]; }
    }
    return (nlist *)0;
}

/* room for one more entry: the table twice as long, the entries copied
   over, up to NET_FIND_MAX.  0 when it is that long already or the
   memory is not there. */
static int ent_grow( nlist *l )
{
    int want;
    ncent *n;

    if ( l->entmax >= NET_FIND_MAX ) return 0;
    want = ( l->entmax > 0 ) ? l->entmax * 2 : NET_FIND_SMALL;
    if ( want > NET_FIND_MAX ) want = NET_FIND_MAX;
    n = (ncent *)nds_alloc( (uint32_t)want * sizeof( ncent ) );
    if ( n == (ncent *)0 ) return 0;
    if ( l->count > 0 ) memcpy( n, l->ent, (unsigned)l->count * sizeof( ncent ) );
    if ( l->ent ) nds_free( l->ent );
    l->ent = n;
    l->entmax = want;
    return 1;
}

/* room for 'need' more bytes of long names: the pool doubled until they
   fit, what it holds copied over, up to NET_POOL_MAX.  0 when they
   cannot fit. */
static int pool_grow( nlist *l, unsigned int need )
{
    unsigned int want = ( l->poolmax > 0 ) ? l->poolmax : NET_POOL_SMALL;
    char *n;

    while ( want < l->lpool_used + need && want < NET_POOL_MAX ) want *= 2;
    if ( want > NET_POOL_MAX ) want = NET_POOL_MAX;
    if ( want < l->lpool_used + need || want <= l->poolmax ) return 0;
    n = (char *)nds_alloc( want );
    if ( n == (char *)0 ) return 0;
    if ( l->lpool_used > 0 ) memcpy( n, l->lpool, (unsigned)l->lpool_used );
    if ( l->lpool ) nds_free( l->lpool );
    l->lpool = n;
    l->poolmax = want;
    return 1;
}

static void lk_drop_drive( int drive );
static void opl_sess_gone( session *s );

/* the drive goes: its tree is disconnected, and its connection with it
   when it was the last drive on it; the locks on it go with the tree, and
   what is kept here for its files (OPLOCKS) - a gathered write sent first */
static void drop_session( int drive )
{
    session *s = g_sess[drive];
    netconn *c;
    int i;

    if ( s == (session *)0 ) return;
    opl_sess_gone( s );
    lk_drop_drive( drive );                 /* LCK */
    c = s->nc;
    if ( !conn_broken( c ) && s->tgen == c->gen ) {
        sess_tree( s );
        if ( c->proto == 1 ) smb1_disconnect( &c->u.c1 );    /* the tree alone */
        else                 smb2_tree_disconnect( &c->u.c2 );
    }
    if ( --c->refs == 0 ) {
        if ( c->proto == 2 && !conn_broken( c ) ) smb2_disconnect( &c->u.c2 );   /* the logoff */
        conn_hangup( c );
        i = conn_slot( c );
        if ( i >= 0 ) g_conn[i] = (netconn *)0;
        nds_free( c );
    }
    sess_free( s );
    g_sess[drive] = (session *)0;
}

/* a failed mount: the DOS error, and for NET USE the step (MNT_*) and
   the server's status at it */
static int mount_fail( redir_req *r, unsigned int err, unsigned int step, uint32_t srvstatus )
{
    r->status = err;
    r->count = step;
    r->result = srvstatus;
    return 0;
}

static int same_bytes( const char *a, const char *b )
{
    while ( *a && *a == *b ) { a++; b++; }
    return *a == 0 && *b == 0;
}

static int do_mount_as( redir_req *r );

/* A mount from the password list leaves no copy of the password in the
   kernel's request block, which nobody would clear before the next call:
   the connection keeps the one it needs to reconnect. */
static int do_mount( redir_req *r )
{
    int rc = do_mount_as( r );
    if ( r->spare & 2 ) memset( r->pass, 0, sizeof( r->pass ) );
    return rc;
}

static int do_mount_as( redir_req *r )
{
    int drive = (int)r->drive, i, want;
    session *s;
    netconn *c = (netconn *)0;
    uint32_t ip, srvstatus;
    unsigned int step;

    if ( drive < 0 || drive >= NET_DRIVES ) return mount_fail( r, E_BADDRIVE, 0, 0 );
    if ( g_sess[drive] ) drop_session( drive );

    /* TCP/IP first, when it is loaded and has an address: the name by
       NetBIOS (WINS, broadcast), then DNS.  None: NetBEUI, whose names are
       up to 15 letters with no dot, called by our own NetBEUI name. */
    ip = 0;
    if ( dsock_up( 3000 ) ) ip = dsock_resolve( r->server, 8000 );
    if ( ip == 0 ) {
        for ( i = 0; r->server[i]; i++ ) if ( r->server[i] == '.' || i >= 15 ) break;
        if ( r->server[i] || i == 0 || !dnb_here( smb1_calling ) )
            return mount_fail( r, E_NOFILE, MNT_NONAME, 0 );
    }
    want = ( r->spare & 1 ) ? 1 : 2;            /* NR_SPARE bit 0: NET USE /SMB1 */

    /* NR_SPARE bit 1: the password from the unlocked password list (PWL.C),
       and the user name too when the command gave none */
    if ( ( r->spare & 2 ) && !pwl_fill( r->server, r->domain, r->user, (int)sizeof( r->user ),
                                        r->pass, (int)sizeof( r->pass ) ) )
        return mount_fail( r, E_ACCESS, MNT_NOSAVED, 0 );

    s = (session *)nds_alloc( sizeof( session ) );
    if ( s == (session *)0 ) return mount_fail( r, E_GENERAL, MNT_MEMORY, 0 );
    memset( s, 0, sizeof( *s ) );
    if ( !list_alloc( s ) ) { nds_free( s ); return mount_fail( r, E_GENERAL, MNT_MEMORY, 0 ); }
    scopy( s->share, r->share, (int)sizeof( s->share ) );

    /* a connection to this server with these credentials already: the
       share is one more tree on it */
    for ( i = 0; i < NET_DRIVES; i++ ) {
        netconn *k = g_conn[i];
        if ( k == (netconn *)0 || k->ip != ip || k->want != want ) continue;
        if ( ip == 0 && !same_text( k->server, r->server ) ) continue;
        if ( !same_text( k->user, r->user ) || !same_text( k->domain, r->domain ) ||
             !same_bytes( k->pass, r->pass ) ) continue;
        s->nc = k;
        if ( conn_broken( k ) ) {               /* made again, with this share */
            if ( conn_revive( s ) == 0 ) { c = k; break; }
            s->nc = (netconn *)0;
            continue;
        }
        if ( tree_again( s ) == 0 ) { c = k; break; }
        if ( !conn_lost( k ) ) {                 /* the server refused the share */
            srvstatus = conn_status( k );
            sess_free( s );
            return mount_fail( r, E_ACCESS, MNT_SHARE, srvstatus );
        }
        if ( conn_revive( s ) == 0 ) { c = k; break; }
        s->nc = (netconn *)0;
    }

    if ( c == (netconn *)0 ) {
        c = (netconn *)nds_alloc( sizeof( netconn ) );
        if ( c == (netconn *)0 ) { sess_free( s ); return mount_fail( r, E_GENERAL, MNT_MEMORY, 0 ); }
        memset( c, 0, sizeof( *c ) );
        c->ip = ip;
        c->want = want;
        scopy( c->server, r->server, (int)sizeof( c->server ) );
        scopy( c->user, r->user, (int)sizeof( c->user ) );
        scopy( c->pass, r->pass, (int)sizeof( c->pass ) );
        scopy( c->domain, r->domain, (int)sizeof( c->domain ) );
        step = conn_open( c, r->share, &srvstatus );
        if ( step != 0 ) {
            nds_free( c );
            sess_free( s );
            return mount_fail( r, ( step == MNT_MEMORY || step == MNT_CONNECT ) ? E_GENERAL :
                                  ( step == MNT_NONAME ) ? E_NOFILE : E_ACCESS,   /* auth or share refused */
                               step, srvstatus );
        }
        c->gen = 1;
        /* the zone, from the DOS clock the kernel sent (r->time_date) and
           the server's; once, here, and not at a reconnect, which can
           come under Windows, where the BIOS clock is not the kernel's */
        if ( c->proto == 2 ) c->bias = zone_bias( r->time_date, c->u.c2.systime_lo, c->u.c2.systime_hi );
        for ( i = 0; i < NET_DRIVES; i++ ) if ( g_conn[i] == (netconn *)0 ) { g_conn[i] = c; break; }
        s->nc = c;
        s->tid = ( c->proto == 1 ) ? c->u.c1.tree_id : c->u.c2.tree_id;
        s->tgen = c->gen;
    }
    c->refs++;
    g_sess[drive] = s;
    r->status = 0;
    return 0;
}

static int do_umount( redir_req *r )
{
    int drive = (int)r->drive;
    if ( drive >= 0 && drive < NET_DRIVES ) drop_session( drive );
    r->status = 0;
    return 0;
}

/* =================================================================== */
/* a file of 4GB or more                                                */
/* =================================================================== */

/* A FILE OF 4GB OR MORE IS LISTED AS THE KERNEL LISTS ONE ON exFAT, UDF
   and ISO 9660: FFFFFFFFh bytes, the most a DOS size holds, and not its
   size less 4GB, which is how a find showed one until 2026-12-12 (a 4GB
   file as empty, a 5GB one as 1GB).  AND READ-ONLY, AS exFAT SHOWS ONE,
   for exFAT's reason: a DOS handle keeps the size and the position in 32
   bits, which cannot describe such a file back - a program that saves in
   place (reads it all, writes it from the start, and cuts it with a
   write of nothing) would cut it to 4GB less a byte.  4301h keeps the
   server's own read-only bit (do_setattr), as exFAT keeps the entry's.
   Only finds and 4300h are given these: an open is given the whole size
   (do_open says why). */
#define DOS_SIZE_MAX 0xFFFFFFFFUL

/* a size from the server, as a DOS listing gives it */
static uint32_t dos_size( uint32_t size_lo, uint32_t size_hi )
{
    return ( size_hi != 0 ) ? DOS_SIZE_MAX : size_lo;
}

/* the DOS attribute byte of an entry the server gave as 'attr' (its
   FILE_ATTRIBUTE_* word) with a size whose high half is 'size_hi' */
static uint8_t dos_attr( uint32_t attr, uint32_t size_hi )
{
    uint8_t bits = (uint8_t)( attr & 0x37 );               /* RO|HID|SYS|DIR|ARC */
    if ( bits == 0 ) bits = ATTR_ARCHIVE;                  /* a plain file */
    if ( size_hi != 0 && !( bits & ATTR_DIR ) ) bits |= ATTR_READONLY;
    return bits;
}

/* =================================================================== */
/* find                                                                 */
/* =================================================================== */

/* one entry of the server's listing: kept when the find can give it back
   - its pattern and attributes are set before the listing starts - so a
   pattern that matches a few names in a big directory keeps a few */
static void collect( void *user, const smb2_dirent *e )
{
    nlist *l = (nlist *)user;
    ncent ne;
    unsigned int len;

    l->fseen++;
    if ( l->fshort ) return;                   /* full: the find fails */
    /* DOS sees the server's own 8.3 name for a long one: that name is
       a path the server knows, which a cut-down long name is not */
    to83( e->short_name[0] ? e->short_name : e->name, ne.disp, ne.fcb );
    ne.attr = dos_attr( e->attr, e->size_hi );
    if ( l->flong ) {
        /* a long-name find matches either name, as Windows does */
        if ( !wild_match( l->lpat, e->name ) && !fcb_match( l->fpat, ne.fcb ) ) return;
    } else if ( !fcb_match( l->fpat, ne.fcb ) ) return;
    if ( !attr_match( ne.attr, l->fsrch ) ) return;
    if ( l->count >= l->entmax && !ent_grow( l ) ) { l->fshort = 1; return; }

    ne.size = dos_size( e->size_lo, e->size_hi );
    ne.td = shown_time( l->fbias, e->wtime_lo, e->wtime_hi );
    /* and the long name, for a 714Eh find; a pool that cannot grow
       leaves the entry its 8.3 name */
    ne.lname = NO_LNAME;
    len = (unsigned int)slen( e->name ) + 1;
    if ( len <= l->poolmax - l->lpool_used || pool_grow( l, len ) ) {
        memcpy( l->lpool + l->lpool_used, e->name, len );
        ne.lname = l->lpool_used;
        l->lpool_used += len;
    }
    l->ent[l->count++] = ne;
}

/* an entry's long name: its own, or its 8.3 one when the pool was full */
static const char *ent_long( const nlist *l, const ncent *c )
{
    return ( c->lname == NO_LNAME ) ? c->disp : l->lpool + c->lname;
}

/* the entry at 'start' of listing i (every one kept matches the find).
   The listing ends (list_end) once its last entry has been handed out,
   or when it has none: the 4Fh after that finds no listing with its id
   and says "no more files", which is what the listing would have said. */
static int find_from( redir_req *r, session *s, int i, int start )
{
    nlist *l = s->list[i];
    const ncent *c;

    if ( start < 0 || start >= l->count ) {
        r->status = E_NOFILE;
        list_end( s, i );
        return 0;
    }
    c = &l->ent[start];
    scopy( r->name, c->disp, 16 );
    if ( l->flong ) scopy( r->path, ent_long( l, c ), (int)sizeof( r->path ) );
    r->attr = c->attr;
    r->size_lo = c->size;
    r->size_hi = 0;
    r->time_date = c->td;
    r->gen = l->gen;
    r->count = (uint32_t)( start + 1 );        /* where FINDNEXT resumes */
    r->status = 0;
    l->used = ++s->luse;
    if ( start + 1 >= l->count ) list_end( s, i );
    return 0;
}

static int do_findfirst( redir_req *r )
{
    int drive = (int)r->drive;
    session *s;
    nlist *l;
    char full[260], dir[260], pat[260];
    int trail, i;

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) {
        r->status = E_BADDRIVE; return 0;
    }
    s = g_sess[drive];
    if ( fullpath( s, r->path, full, (int)sizeof( full ), &trail ) != 0 || wild_inside( full ) ) {
        r->status = E_NOPATH; return 0;
    }
    /* 4Eh AS MS-DOS 6.22 ANSWERS IT (OPENCR2, 2026-12-01): a path with no
       name at its end is not "everything in it" - "K:\DOS\" is no path
       (3) and the root finds nothing (the kernel's and RMNET2's 18).
       Until then both listed the directory.  714Eh's find (NR_SPARE 1)
       lists it still, as the kernel's own 714Eh does. */
    if ( r->spare != 1 ) {
        if ( trail ) { r->status = E_NOPATH; return 0; }
        if ( full[0] == 0 ) { r->status = E_NOFILE; return 0; }
    }
    split_find( full, dir, pat );

    /* a listing of its own, beside those of the finds still open
       (NET_FIND_LISTS); until 2026-12-12 the drive's one listing went */
    l = list_new( s, &i );
    if ( l == (nlist *)0 ) { r->status = E_NOMEM; return 0; }
    pat83( pat, l->fpat );
    scopy( l->lpat, pat, (int)sizeof( l->lpat ) );
    l->flong = ( r->spare == 1 );              /* NR_SPARE 1: 714Eh's find */
    l->fsrch = (uint8_t)r->attr;
    l->fbias = conn_bias( s->nc );
    if ( sess_list_dir( s, dir, "*", collect, l ) != 0 ) {
        /* A LISTING THAT BROKE OFF IS NO LISTING.  The directory is read
           whole here, and when that stopped part way - the connection lost
           between two pieces, a server's error in the middle of a big
           directory - the entries that had come were handed out as the
           whole of it: a program saw a smaller directory and no error.
           It fails "not ready", E_NOTREADY (it was "general failure", 31,
           from 2026-12-07 to 2026-12-08); and redir_dispatch runs it
           again on a new connection when the old one was lost.  With no
           entry come and the connection down, the server is gone:
           E_NETBUSY, as any request then.  A server that refuses the
           directory outright, on a connection still up, says it is not
           there */
        if ( l->fseen != 0 )             r->status = E_NOTREADY;
        else if ( conn_broken( s->nc ) ) r->status = E_NETBUSY;
        else                             r->status = E_NOPATH;
        list_end( s, i );
        return 0;
    }
    /* what matched did not all fit: no listing, rather than part of one
       that reads as the whole directory */
    if ( l->fshort ) {
        list_end( s, i );
        r->status = E_NOMEM;
        return 0;
    }
    l->gen = ++g_gen;
    if ( l->gen == 0 ) l->gen = ++g_gen;      /* 0 is "free" */
    return find_from( r, s, i, 0 );
}

static int do_findnext( redir_req *r )
{
    int drive = (int)r->drive;
    session *s;
    nlist *l;
    int i;

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) {
        r->status = E_NOFILE; return 0;
    }
    s = g_sess[drive];
    l = list_find( s, (unsigned int)r->gen, &i );
    if ( l == (nlist *)0 ) { r->status = E_NOFILE; return 0; }       /* over, or taken back */
    if ( r->count > (uint32_t)l->count ) { r->status = E_NOFILE; return 0; } /* past the end */
    return find_from( r, s, i, (int)r->count );
}

/* =================================================================== */
/* why a name could not be had, in DOS's terms                          */
/* =================================================================== */

static int lookup( session *s, const char *dir, const char *name );
static int walk( session *s, const char *path, int dirs );
static int has_wild( const char *name );

/* the server refused 'path' (canonical, not the root): say why as MS-DOS
   does, by looking - a server's own status says it only sometimes (the
   SMB1 peers say "no access" for a file in a directory that is not
   there, or for a directory opened as a file).  The directory it is in is
   not there, or is a file: E_NOPATH.  Otherwise 'none' when the name is
   not there, 'dir' when it is a directory, 'file' when it is a file. */
static uint32_t name_why( session *s, const char *path, uint32_t none, uint32_t dir, uint32_t file )
{
    int i, cut = -1, rc;

    /* the directory into s->wdir and the name into s->wcomp, walk()'s
       scratch (lookup uses neither): the ring-0 stack is small */
    for ( i = 0; path[i]; i++ ) if ( path[i] == '\\' ) cut = i;
    scopy( s->wdir, path, (int)sizeof( s->wdir ) );
    if ( cut >= 0 ) s->wdir[cut] = 0;
    else            s->wdir[0] = 0;
    scopy( s->wcomp, path + cut + 1, (int)sizeof( s->wcomp ) );
    rc = lookup( s, s->wdir, s->wcomp );
    if ( rc < 0 ) return E_NOPATH;
    if ( rc == 0 ) return none;
    return ( s->fent.attr & ATTR_DIR ) ? dir : file;
}

/* is 'path' (canonical) the current directory of a drive on this share -
   this one or another letter given the same share?  MS-DOS refuses to
   remove or rename a directory some drive stands in, 16, comparing the
   name with every drive's (DOS4SRC dos\path.asm $RMDIR, dos\file.asm
   $RENAME), before any redirector is asked.  The name is walked to the
   server's own spelling first, which is how the current directories are
   kept.  1 if it is one. */
/* the components of a share-relative path, counted as walk() takes them */
static int path_depth( const char *path )
{
    int depth = 0, in = 0;
    for ( ; *path; path++ ) {
        if ( *path == '\\' ) {
            in = 0;
        } else if ( !in ) {
            in = 1;
            depth++;
        }
    }
    return depth;
}

/* A DRIVE CAN STAND ONLY IN A DIRECTORY OF AS MANY COMPONENTS.  When no
   drive on this share has a current directory that deep, the answer is
   no without the walk, which costs a lookup a component: four round
   trips each on SMB2, a whole directory listing each on a LAN Manager
   server.  Every RD and every REN paid that until 2026-12-14. */
static int is_a_cwd( session *s, const char *path )
{
    int d, depth = path_depth( path ), may = 0;

    for ( d = 0; d < NET_DRIVES; d++ ) {
        session *o = g_sess[d];
        if ( o == (session *)0 || o->nc != s->nc || !same_text( o->share, s->share ) ) continue;
        if ( path_depth( o->cwd ) == depth ) may = 1;
    }
    if ( !may || path[0] == 0 || walk( s, path, 1 ) != 0 ) return 0;
    for ( d = 0; d < NET_DRIVES; d++ ) {
        session *o = g_sess[d];
        if ( o == (session *)0 || o->nc != s->nc || !same_text( o->share, s->share ) ) continue;
        if ( same_text( o->cwd, s->wlong ) ) return 1;
    }
    return 0;
}

/* =================================================================== */
/* open / read / write / close                                          */
/* =================================================================== */

/* an open that failed, in DOS's terms: the server's word when it is DOS's
   own; otherwise looked at: a directory opened as a file is 5 as on a
   disk, and a file in a directory that is not there 3 (an SMB1 server may
   say "no access" for both).  'creates': the open could have made the
   file. */
static uint32_t open_why( session *s, const char *path, int creates )
{
    if ( sess_sharing( s ) )                 return E_SHARING;
    if ( sess_taken( s ) )                   return E_EXISTS;
    if ( sess_nopath( s ) )                  return E_NOPATH;
    if ( sess_nofile( s ) && !creates )      return E_NOFILE;
    return name_why( s, path, creates ? E_ACCESS : E_NOFILE, E_ACCESS, E_ACCESS );
}

/* -------------------------------------------------------------------
   SHARING AMONG THIS MACHINE'S OWN OPENS, ON SMB2 (2026-12-13).  SMB2
   has no compatibility mode, and SMB2.C sends one as deny none
   (dos_share), so the server let this machine's programs have a file in
   compatibility mode beside a deny mode, both ways - which MS-DOS 6.22
   refuses on a disk and Windows for Workgroups on a share (KDT.TXT Q1).
   So an open on SMB2 is first judged here against this machine's other
   opens of the same file - by any drive letter given the same share - by
   SHARE's rules (DOS4SRC cmd\share; the kernel's share_check, SHARE.INC):
   two in compatibility mode never clash on one machine, one in
   compatibility mode and one in a deny mode always do, two in deny modes
   do when one denies what the other does, and an FCB's open and a
   compatibility open of a read-only file are judged as the kernel judges
   them (share_gom).  A clash is 32, as the server says one, and the
   kernel and RMDOS answer it as for the server's (INT 24h for an open in
   compatibility mode).  The server still judges every open as it did,
   and other machines' opens are the server's alone.  SMB1 sends
   compatibility mode as it is, and the server judges it as Microsoft's
   redirector has it judged, so SMB1 is left as it is.  A file named once
   by its long name and once by its 8.3 alias is two names here: those
   two opens are the server's to judge.
   ------------------------------------------------------------------- */

/* the sharing (bits 4-6) of an open mode */
#define OM_SHARE(m)  ( ( (m) >> 4 ) & 7U )

/* an open mode as SHARE judges it (share_gom): an FCB's (7) is
   compatibility mode, and a compatibility open of a read-only file is
   deny write, reading */
static unsigned int judged( unsigned int mode, unsigned int attr )
{
    unsigned int sharing = OM_SHARE( mode );

    if ( sharing == 7 ) sharing = 0;
    if ( sharing == 0 && ( attr & ATTR_READONLY ) != 0 ) return 0x20U;
    return ( sharing << 4 ) | ( mode & 3U );
}

/* what an open does (its access), and what it keeps others from doing
   (deny all and deny read keep readers out, deny all and deny write
   keep writers out) */
static int om_reads( unsigned int mode )  { return ( mode & 3U ) != 1; }
static int om_writes( unsigned int mode ) { return ( mode & 3U ) != 0; }
static int om_nreaders( unsigned int mode )
{
    return OM_SHARE( mode ) == 1 || OM_SHARE( mode ) == 3;
}
static int om_nwriters( unsigned int mode )
{
    return OM_SHARE( mode ) == 1 || OM_SHARE( mode ) == 2;
}

/* 1 if two judged modes may not both have the file: SHARE's table
   (share_cuca) as a rule, the same answer in all 225 cells */
static int modes_clash( unsigned int one, unsigned int other )
{
    unsigned int share_one = OM_SHARE( one ), share_other = OM_SHARE( other );

    if ( share_one == 0 || share_other == 0 ) return share_one != share_other;
    if ( om_nreaders( one ) && om_reads( other ) )  return 1;
    if ( om_nwriters( one ) && om_writes( other ) ) return 1;
    if ( om_nreaders( other ) && om_reads( one ) )  return 1;
    return om_nwriters( other ) && om_writes( one );
}

/* do two drives name the same share of the same server?  As do_mount_as
   matches a server: by its address, or by its name for NetBEUI */
static int same_place( const session *one, const session *other )
{
    if ( !same_text( one->share, other->share ) ) return 0;
    if ( one->nc == other->nc ) return 1;
    if ( one->nc->ip != other->nc->ip ) return 0;
    return one->nc->ip != 0 || same_text( one->nc->server, other->nc->server );
}

/* 1 if an open of 'path' on asking's share in 'mode' clashes with one of
   this machine's own opens of it */
static int clash_here( const session *asking, const char *path, unsigned int mode )
{
    int d, k;

    for ( d = 0; d < NET_DRIVES; d++ ) {
        const session *held = g_sess[d];
        if ( held == (session *)0 || !same_place( held, asking ) ) continue;
        for ( k = 0; k < NET_OPEN_MAX; k++ ) {
            unsigned int attr = held->open[k].attr;  /* the file's, as that
                                                        open found it */
            if ( !held->open[k].used || held->open[k].held ||        /* (OPLOCKS) */
                 !same_text( held->open[k].path, path ) ) continue;
            if ( modes_clash( judged( mode, attr ), judged( held->open[k].mode, attr ) ) ) return 1;
        }
    }
    return 0;
}

/* the Windows box an owner is in (REDIR.H): the owner's high word, its
   machine's User_ID under bit 31; 0 for the kernel's own */
static uint32_t owner_machine( uint32_t owner )
{
    return ( owner & 0x80000000UL ) ? ( owner & 0xFFFF0000UL ) : 0;
}

/* (OPLOCKS, below) */
static int  slot_ok( const session *s, int slot );
static int  opl_lostcall( session *s, int slot, redir_req *r );
static void opl_idle( session *s, int slot );
static int  opl_wanted( const session *s );
static void opl_granted( session *s, int slot );
static void opl_alone( session *s, int slot );
static int  opl_take( session *s, const char *path, unsigned int mode, redir_req *r );
static void opl_unhold( const session *asking, const char *path );
static int  opl_unhold_oldest( session *s );

/* REDIR_OPEN's count with REDIR_NOOPLOCK (REDIR.H): an open that asks for
   no oplock.  The kernel sets the bit for a MOUNT image on a share
   (IMAGE.INC, img_netopen), which stays open as long as the letter is
   mounted.  With an oplock on the image, another machine's open of the
   file waited for the break, and no break is answered while Windows runs
   (33 s, CF56). */
static int do_open( redir_req *r )
{
    int drive = (int)r->drive;
    session *s;
    char path[260];
    smb2_fh fh;
    unsigned int mode, attrs;
    int slot, trail;
    int image = ( r->count & REDIR_NOOPLOCK ) != 0;

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) {
        r->status = E_GENERAL; return 0;
    }
    s = g_sess[drive];
    /* A PATH THAT IS NOT ONE NAME IN A DIRECTORY is answered as MS-DOS
       6.22 answers an open or a create of it (OPENCR, OPENCR2), before the
       server is asked: the root 5, a name that ends in "\" 3, a wildcard 2
       (the kernel's oc_notplain).  Until 2026-12-01 the server was asked
       about "" for the root, "DOS" for "DOS\", and the wildcard itself. */
    if ( fullpath( s, r->path, path, (int)sizeof( path ), &trail ) != 0 || wild_inside( path ) ) {
        r->status = E_NOPATH; return 0;
    }
    if ( path[0] == 0 ) { r->status = E_ACCESS; return 0; }
    if ( trail )        { r->status = E_NOPATH; return 0; }
    if ( has_wild( path ) ) { r->status = E_NOFILE; return 0; }
    /* THE OPEN MODE, ACCESS AND SHARING (REDIR.H), goes to the server:
       until 2026-12-13 only reading or writing did, every file was shared
       with everybody, and a deny mode stopped nobody.  A sharing of 5 or
       6 means nothing to DOS: 12, as DOS4SRC's dos\open.asm
       (Check_Access_AX) answers it.  So does an access of 4 to 7, as the
       server answers it to Windows for Workgroups' redirector, which sends
       the mode as it is (BL6C, measured 2026-12-24); until then the kernel
       and RMDOS sent only access bits 0 and 1, and 6Ch with BL = 04h made
       a file for reading.  Access bit 3 is 12 the same way: RMDOS sends
       BL's bits 0-6 as they are, and 6Ch with BL = 08h made a file for
       reading until 2026-12-24.  An access of 3 goes as it is, as that
       redirector sends it: the server opens or makes the file, and the
       handle reads but does not write (do_write).  Until 2026-12-24 an
       access of 3 got 12 here.  An FCB's sharing (7) goes as
       compatibility mode (SMB1.C, smb1_open_dos); the kernel refuses a
       program's 7 with 12 before it comes here, and RMDOS refuses one on
       an open, but a box's 6Ch create or replace with a sharing of 7
       still comes here and goes as compatibility (Windows for
       Workgroups' redirector says 12; RM66.TXT R6).  'attrs' (a
       create's) go too: until 2026-12-13 a file 3Ch made read-only on a
       share was a plain one. */
    mode = (unsigned int)( r->count & 0x7F );
    if ( ( mode & 0x0C ) != 0 || ( mode & 0x70 ) == 0x50 || ( mode & 0x70 ) == 0x60 ) {
        r->status = E_BADACCESS; return 0;
    }
    attrs = (unsigned int)( r->attr & 0x27 );

    /* A CLOSE HELD FOR THE FILE IN THIS MODE IS TAKEN OVER, and nothing
       is sent; any other close held for the file is sent first (OPLOCKS,
       opl_take).  An image's open takes over nothing, as the held handle
       has an oplock: the held close is sent, and the image is opened
       without one. */
    if ( !image && opl_take( s, path, mode, r ) ) return 0;
    opl_unhold( s, path );

    /* all sixteen in use: "too many open files", as DOS says it of its
       own table (until 2026-11-30 this said 6, "invalid handle") - but
       for a held close, which goes to make room (OPLOCKS) */
    for ( slot = 0; slot < NET_OPEN_MAX; slot++ )
        if ( !s->open[slot].used ) break;
    if ( slot == NET_OPEN_MAX ) slot = opl_unhold_oldest( s );
    if ( slot < 0 ) { r->status = E_TOOMANY; return 0; }

    /* this machine's own opens first, on SMB2 (clash_here): before the
       server is asked, so a create that clashes empties nothing */
    if ( s->nc->proto == 2 && clash_here( s, path, mode ) ) {
        r->status = E_SHARING; return 0;
    }

    /* r->spare picks the disposition (REDIR.H): 0 open an existing file
       (3Dh), 1 create or truncate (3Ch), 2 open or create, 3 create only
       if it is not there (5Bh), 4 truncate only if it is.  Until
       2026-11-26 there was no 3, and 5Bh on a share emptied the file it
       should have left alone.

       A CREATE DOES NOT EMPTY A FILE OF 4GB OR MORE: 5, as the kernel's
       3Ch refuses to empty a read-only file (INT21.INC, f3C_file), and
       such a file is listed read-only (dos_attr), as exFAT lists one.  The
       kernel and RMDOS open one for reading only (NETFS.INC net_newsft,
       RMNET3.INC n2o_big), and a program - CMD.EXE's and COMMAND.COM's
       ">>" among them - that creates the file when the open for writing
       fails would otherwise have emptied it (2026-12-12).  So the two
       dispositions that empty a file, 1 (3Ch) and 4 (6Ch's "empty it if
       there"), first open it without emptying it - 1 as "open or create"
       - and look at its size.  A file that was not there is made by that
       open, and that is the create: what it costs a new file is nothing
       (the first guard, an open and a close before every such create, cost
       a new file one turn of the wire and an old one two).  A file that
       was there and is under 4GB is closed and opened with the emptying
       disposition after all, in one compound request on SMB2, so the
       server empties it exactly as before - attributes, dates, the
       answer, a read-only or hidden file refused by the server's own
       rule.  The open that looks has the same access and sharing, so it
       is refused where that one would be, and said the same way.  Only an
       open that can make the file is given the create's attributes: the
       one that empties a file that was there leaves its attributes to the
       server, as before. */
    {
        static const uint32_t disp_of[5] = { 0x1UL, 0x5UL, 0x3UL, 0x2UL, 0x4UL };
        uint32_t disp = ( r->spare < 5 ) ? disp_of[r->spare] : 0x1UL;
        int creates = ( r->spare >= 1 && r->spare <= 3 );
        int empties = ( r->spare == 1 || r->spare == 4 );
        uint32_t first = disp;
        int rc;

        if ( empties ) first = ( r->spare == 1 ) ? 0x3UL /* FILE_OPEN_IF */ : 0x1UL /* FILE_OPEN */;
        g_askopl = !image && opl_wanted( s );      /* OPLOCKS: this open only */
        rc = sess_open( s, path, mode, creates ? attrs : 0U, first, &fh );
        g_askopl = 0;
        if ( rc != 0 ) {
            r->status = open_why( s, path, creates );
            return 0;
        }
        if ( empties && fh.action != 2 ) {         /* there already */
            smb2_fh had = fh;
            if ( had.size_hi != 0 ) {
                sess_close( s, &had, 0 );
                r->status = E_ACCESS;
                return 0;
            }
            g_askopl = !image && opl_wanted( s );
            rc = sess_reopen( s, &had, path, mode, 0U, disp, &fh );
            g_askopl = 0;
            if ( rc != 0 ) {
                r->status = open_why( s, path, creates );
                return 0;
            }
        }
    }
    s->open[slot].used = 1;
    s->open[slot].bridged = g_on_fiber;
    s->open[slot].machine = owner_machine( r->owner );
    s->open[slot].fh = fh;
    s->open[slot].mode = mode;
    s->open[slot].attr = (unsigned)( fh.attr & 0xFFUL );
    s->open[slot].gen = s->nc->gen;
    scopy( s->open[slot].path, path, (int)sizeof( s->open[slot].path ) );
    opl_granted( s, slot );                        /* OPLOCKS */
    opl_alone( s, slot );
    r->handle = (uint32_t)( slot + 1 );
    /* THE WHOLE SIZE, and the server's own attributes, not dos_size's and
       dos_attr's: MOUNT serves a disk image on a share through this open
       and its reads and writes, at 64-bit offsets (IMAGE.INC), and an
       image of 4GB or more is one it can use.  What a DOS handle holds of
       such a file is the kernel's to work out (NETFS.INC, net_newsft). */
    r->size_lo = fh.size_lo;
    r->size_hi = fh.size_hi;
    r->attr = (uint8_t)( fh.attr & 0x37 );
    /* the date 5700h answers.  It was left 0 until 2026-11-26, so a copy
       made from a net drive (COPY, File Manager) was dated 00-00-80; and
       it was the server's UTC until 2026-12-13 (zone_bias). */
    r->time_date = shown_time( conn_bias( s->nc ), fh.wtime_lo, fh.wtime_hi );
    r->result = fh.action;                                 /* 6Ch's CX */
    r->status = 0;
    return 0;
}

static void lk_drop_slot( session *s, int slot, int tell );

/* an open file's handle on the connection as it is now: one from before
   a reconnect is opened again by its name, in the mode it was (access
   and sharing).  0, or -1.  The locks taken through the old handle went
   with it at the server, and go here too (LCK). */
static int file_ready( session *s, int slot )
{
    smb2_fh fh;
    if ( s->open[slot].gen == s->nc->gen ) return 0;
    lk_drop_slot( s, slot, 0 );
    if ( sess_open( s, s->open[slot].path, s->open[slot].mode, 0U, 0x1UL, &fh ) != 0 ) return -1;
    s->open[slot].fh = fh;
    s->open[slot].gen = s->nc->gen;
    return 0;
}

/* -------------------------------------------------------------------
   A SHARE'S LOCKS ARE THE SERVER'S (LCK, 2026-12-21; AFTER-REVIEW 9 R13
   and 17 B4).  5Ch on a share was kept in the kernel's own table, where
   every file of a share looked like one file (a lock on one file
   refused a lock on another), and in a Windows box it locked nothing at
   all.  Windows for Workgroups' redirector under MS-DOS 6.22 locks a
   range for the program, through the handle (measured, LCK.TXT): another
   handle, the same program's too, or another program - a child through
   a handle it inherited, or a program in another box - that reads,
   writes or locks over it is refused; an unlock names a lock the
   program took through that handle, exactly; a close lets the handle's
   locks go, and a program's end the ones it took through handles that
   stay open (its parent's).  So:
     - a lock goes to the server: SMB1's LOCKING_ANDX with a PID of the
       owner's own, which its reads and writes carry too (sess_as), so
       that the server tells programs apart as Microsoft's redirector
       has it tell them (the program's PSP there); SMB2's LOCK, which
       knows only the handle;
     - this driver keeps each lock it was given (g_lock): to unlock what
       a program leaves locked at its end (REDIR_ENDED, ND_ENDED), and to
       refuse at once what the server cannot tell apart on SMB2 - two
       owners through one handle - and does on SMB1 (lk_inway);
     - the owner is the request's (REDIR.H): the kernel's cur_own, or
       RMDOS's machine and PSP for a program in a Windows box.
   Opens, deletes and the rest keep the connection's own PID, so that
   the server judges them as it did.
   ------------------------------------------------------------------- */
#define NET_LOCKS 64               /* locks held at once, all drives */

/* a break's release carries every home lock of the open (opl_onbreak) */
typedef char net_locks_fit[( NET_LOCKS <= SMB1_BRKLOCKS ) ? 1 : -1];

typedef struct {
    uint8_t   used;
    uint8_t   drive;               /* the session's drive, 0 = A */
    uint8_t   slot;                /* the open file it is on (open[]) */
    uint8_t   pidx;                /* SMB1: the PID is the connection's
                                      plus this, the owner's (lk_pidx) */
    uint8_t   home;                /* granted here, under an oplock: the
                                      server has not been told (OPLOCKS) */
    uint32_t  owner;               /* who took it (REDIR.H) */
    uint32_t  start, len;          /* the range, as the program gave it */
} nlock;

static nlock g_lock[NET_LOCKS];
static int   g_nlock;              /* how many are in use */

/* one past a range's last byte, FFFFFFFFh for one that runs past 4GB, as
   the kernel's share_lock ends a lock */
static uint32_t lk_end( uint32_t start, uint32_t len )
{
    uint32_t end = start + len;
    return ( end < start ) ? 0xFFFFFFFFUL : end;
}

/* does the range meet the lock? */
static int lk_meets( const nlock *lock, uint32_t start, uint32_t len )
{
    return start < lk_end( lock->start, lock->len ) && lock->start < lk_end( start, len );
}

static void lk_free( nlock *lock )
{
    lock->used = 0;
    g_nlock--;
}

/* the PID index of the owner's locks: the one its locks carry, or with
   'take' the lowest no lock carries.  0 - the connection's own PID - for
   nobody's, and for an owner with no lock and no 'take'.  NET_LOCKS
   locks never carry more than NET_LOCKS indexes, so a free one is found
   whenever a free lock is. */
static unsigned int lk_pidx( uint32_t owner, int take )
{
    unsigned int want;
    int i;

    if ( owner == 0 || ( g_nlock == 0 && !take ) ) return 0;
    for ( i = 0; i < NET_LOCKS; i++ ) {
        if ( g_lock[i].used && g_lock[i].owner == owner ) return g_lock[i].pidx;
    }
    if ( !take ) return 0;
    for ( want = 1; want <= NET_LOCKS; want++ ) {
        for ( i = 0; i < NET_LOCKS; i++ ) {
            if ( g_lock[i].used && g_lock[i].pidx == want ) break;
        }
        if ( i == NET_LOCKS ) return want;
    }
    return 0;
}

/* 1 if a lock another owner took through this same handle is in the way
   of the range: the one case an SMB2 server cannot see (it keeps locks
   by handle), answered here on SMB1 too, as its server would.  Locks
   through other handles, and other machines', are the server's to
   judge. */
static int lk_inway( int drive, int slot, uint32_t owner, uint32_t start, uint32_t len )
{
    int i;

    if ( g_nlock == 0 || len == 0 ) return 0;
    for ( i = 0; i < NET_LOCKS; i++ ) {
        const nlock *lock = &g_lock[i];
        if ( lock->used && lock->drive == (uint8_t)drive && lock->slot == (uint8_t)slot &&
             lock->owner != owner && lk_meets( lock, start, len ) ) return 1;
    }
    return 0;
}

/* the drive's number, 0 = A, of a session */
static int sess_drive( const session *s )
{
    int d;
    for ( d = 0; d < NET_DRIVES; d++ ) {
        if ( g_sess[d] == s ) return d;
    }
    return -1;
}

/* lock (unlock 0) or unlock (1) a range of an open file at the server,
   with the PID index 'pidx' on SMB1 */
static int sess_lock( session *s, int slot, unsigned int pidx, uint32_t start, uint32_t len, int unlock )
{
    sess_tree( s );
    if ( s->nc->proto == 1 ) {
        smb1_client *cl = &s->nc->u.c1;
        return smb1_lock( cl, &s->open[slot].fh, ( cl->pid + pidx ) & 0xFFFFU, start, len, unlock );
    }
    return smb2_lock( &s->nc->u.c2, &s->open[slot].fh, start, len, unlock );
}

/* did the last request fail because of a lock?  STATUS_FILE_LOCK_CONFLICT
   (a read or a write), STATUS_LOCK_NOT_GRANTED (a lock),
   STATUS_RANGE_NOT_LOCKED (an unlock), or LAN Manager's ERRDOS 33 and 158 */
static int sess_lockvio( session *s )
{
    uint32_t st = conn_status( s->nc );
    return st == 0xC0000054UL || st == 0xC0000055UL || st == 0xC000007EUL ||
           st == ( ( 33UL << 16 ) | 1UL ) || st == ( ( 158UL << 16 ) | 1UL );
}

/* SMB1: a read or a write carries the PID of the owner's locks, so that
   the server lets it through them and no other.  -> the connection's own
   PID, for sess_as_end */
static unsigned int sess_as( session *s, uint32_t owner )
{
    unsigned int base;

    if ( s->nc->proto != 1 ) return 0;
    base = s->nc->u.c1.pid;
    s->nc->u.c1.pid = ( base + lk_pidx( owner, 0 ) ) & 0xFFFFU;
    return base;
}
static void sess_as_end( session *s, unsigned int base )
{
    if ( s->nc->proto == 1 ) s->nc->u.c1.pid = base;
}

/* a lock let go: at the server, where its handle is still there and the
   server was told of it (not a home lock), and here */
static void lk_let_go( nlock *lock )
{
    session *s = g_sess[lock->drive];

    if ( !lock->home && s != (session *)0 && s->open[lock->slot].used &&
         s->open[lock->slot].gen == s->nc->gen && !conn_broken( s->nc ) ) {
        (void)sess_lock( s, lock->slot, lock->pidx, lock->start, lock->len, 1 );
    }
    lk_free( lock );
}

/* the locks through an open file.  'tell': the file is about to be closed,
   and each lock is let go at the server first - a server can keep the
   lock of a compatibility-mode handle past the handle's close (measured,
   LCK.TXT, n12 b).  Not 'tell': the handle at the server is gone already
   (a reconnect, a park), and the locks with it. */
static void lk_drop_slot( session *s, int slot, int tell )
{
    int i, drive;

    if ( g_nlock == 0 ) return;
    drive = sess_drive( s );
    for ( i = 0; i < NET_LOCKS; i++ ) {
        nlock *lock = &g_lock[i];
        if ( !lock->used || lock->drive != (uint8_t)drive || lock->slot != (uint8_t)slot ) continue;
        if ( tell ) {
            lk_let_go( lock );
        } else {
            lk_free( lock );
        }
    }
}

/* every lock on a drive whose session is going (drop_session): the
   tree's disconnect lets them go at the server.  Left in the table, one
   would stand in the way of whatever a later NET USE of the letter
   opened in its slot (lk_inway). */
static void lk_drop_drive( int drive )
{
    int i;

    if ( g_nlock == 0 ) return;
    for ( i = 0; i < NET_LOCKS; i++ ) {
        if ( g_lock[i].used && g_lock[i].drive == (uint8_t)drive ) lk_free( &g_lock[i] );
    }
}

/* every lock the owner holds, let go: the owner has ended (REDIR_ENDED,
   ND_ENDED) */
static void lk_drop_owner( uint32_t owner )
{
    int i;

    if ( g_nlock == 0 || owner == 0 ) return;
    for ( i = 0; i < NET_LOCKS; i++ ) {
        if ( g_lock[i].used && g_lock[i].owner == owner ) lk_let_go( &g_lock[i] );
    }
}

/* LOCK (REDIR.H): 5Ch's lock or unlock, for r->owner */
static int do_lock( redir_req *r )
{
    int drive = (int)r->drive, slot = (int)r->handle - 1, i, rc;
    session *s;
    nlock *lock = (nlock *)0;
    uint32_t start = r->pos_lo, len = r->count;

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) { r->status = E_ACCESS; return 0; }
    s = g_sess[drive];
    if ( slot < 0 || slot >= NET_OPEN_MAX || !slot_ok( s, slot ) ) { r->status = E_NOHANDLE; return 0; }
    if ( opl_lostcall( s, slot, r ) ) return 0;
    /* A LOCK OR AN UNLOCK OF NOTHING IS REFUSED, and no server is asked:
       Windows for Workgroups' VREDIR answers every 0-byte 5Ch 33 (21h)
       itself, whatever is locked, its oplock on the file held or not
       (measured, LK53.TXT; AFTER-REVIEW 53 Q2).  The kernel and RMDOS
       hand them over from 2026-12-21 (LK53), as DOS does. */
    if ( len == 0 ) { r->status = E_LOCKVIOL; return 0; }
    if ( file_ready( s, slot ) != 0 ) { r->status = E_ACCESS; return 0; }
    /* A RANGE THAT RUNS PAST 4GB is the server's to judge (its limits, not
       a lock's rules): the file's oplock is no longer used here first, and
       its home locks go to the server (OPLOCKS, opl_idle) */
    if ( start + len < start ) opl_idle( s, slot );

    if ( r->spare != 0 ) {
        /* AN UNLOCK NAMES A LOCK THE OWNER TOOK THROUGH THIS HANDLE: its
           first byte and its end.  Gone here whatever the server says -
           it has no such lock either way.  A home lock goes with nothing
           sent: the server never had it (OPLOCKS). */
        for ( i = 0; i < NET_LOCKS; i++ ) {
            nlock *k = &g_lock[i];
            if ( k->used && k->drive == (uint8_t)drive && k->slot == (uint8_t)slot && k->owner == r->owner &&
                 k->start == start && lk_end( k->start, k->len ) == lk_end( start, len ) ) break;
        }
        if ( i == NET_LOCKS ) { r->status = E_LOCKVIOL; return 0; }
        lock = &g_lock[i];
        if ( lock->home ) {
            lk_free( lock );
            r->status = 0;
            return 0;
        }
        rc = sess_lock( s, slot, lock->pidx, lock->start, lock->len, 1 );
        lk_free( lock );
        r->status = ( rc == 0 ) ? 0 : ( sess_lockvio( s ) ? E_LOCKVIOL : E_ACCESS );
        return 0;
    }

    /* A LOCK OVER ANY LOCK THROUGH THIS HANDLE IS REFUSED, the owner's own
       too, as the server refuses one (LCK.TXT: "1st locks 5-14 (own)") */
    for ( i = 0; i < NET_LOCKS; i++ ) {
        nlock *k = &g_lock[i];
        if ( !k->used ) {
            if ( lock == (nlock *)0 ) lock = k;
            continue;
        }
        if ( k->drive == (uint8_t)drive && k->slot == (uint8_t)slot && lk_meets( k, start, len ) ) {
            r->status = E_LOCKVIOL; return 0;
        }
    }
    if ( lock == (nlock *)0 ) { r->status = E_SHAREBUF; return 0; }
    {
        /* UNDER AN OPLOCK THE LOCK IS GRANTED HERE, with nothing sent: no
           other handle has the file open, so the rules above are all the
           server's too; a break's answer takes it to the server (OPLOCKS).
           As Microsoft's redirector does (OP56 M1.11, M1.15). */
        unsigned int pidx = lk_pidx( r->owner, 1 );
        int home = ( s->open[slot].opl == OPL_HOME );
        if ( !home && sess_lock( s, slot, pidx, start, len, 0 ) != 0 ) {
            r->status = sess_lockvio( s ) ? E_LOCKVIOL : E_ACCESS;
            return 0;
        }
        lock->used  = 1;
        lock->home  = (uint8_t)home;
        lock->drive = (uint8_t)drive;
        lock->slot  = (uint8_t)slot;
        lock->pidx  = (uint8_t)pidx;
        lock->owner = r->owner;
        lock->start = start;
        lock->len   = len;
        g_nlock++;
    }
    r->status = 0;
    return 0;
}

/* ===================================================================
   OPLOCKS (OP56, 2026-12-22).  An open on a share asks the server for a
   batch oplock, as Microsoft's DOS redirector asks one (Windows for
   Workgroups 3.11 on MS-DOS 6.22, measured: OP56.TXT PART 1).  While an
   open holds one, nobody else has the file open, and this driver keeps
   at home what that redirector keeps:
     - LOCKS: 5Ch is judged by do_lock's own rules, and granted or
       refused with nothing sent (OP56 M1.11);
     - READS of less than 4 KB come from pages of 4 KB, eight in all,
       each fetched once, whole (M1.13);
     - WRITES of up to 4 KB in a row from one program gather into one
       run of up to 4 KB, which goes out before any other request, at
       the close, at 68h (with a FLUSH, M1.11), at 0Dh, and once it is
       2 s old.  Never past the next request (sess_tree): a break found
       while a request's answer is awaited never needs a write;
     - CLOSES of an open that read and did not write are held up to 5 s,
       and an open of the file in the same mode takes the handle over
       with nothing sent (M1.12).
   Another open of the file from this machine ends all that, whether the
   server broke the oplock for it or not (opl_alone).
   When another machine opens the file the server breaks the oplock
   (SMB1.C): the answer is a release that carries the home locks to the
   server (M1.15), or the CLOSE of a held close; the pages go.  From then
   on the open's calls go to the server, as before.  Breaks are read at
   every call of this driver and at the kernel's idle moments (ND_POLL:
   a wait for a key, the end of a DOS call, a box's 1680h).  The server
   waits 39 to 45 s for the answer (M1.23), then lets the other machine
   in without a word: so a poll more than 30 s after the one before may
   come too late, and an open that kept locks or a write here then fails
   its next call with 59 - its program is told (Charlie's choice, OP56
   Q6).  So does one whose gathered write or home locks the server
   refused, or whose connection went down with them.
   Only SMB1 over TCP in the NT dialect asks; only a native program's
   open (no poll reaches this driver while Windows runs); and only once
   ND_POLL has come (a kernel that has it).  Before the kernel parks
   (REDIR_COMMIT, NR_SPARE 1) the held closes go out and what is kept
   at home goes to the server, and the oplocks stay with nothing kept
   (OPL_IDLE).  SMB2 asks for none (OP56 S2.1); with /NOOPLOCK nothing
   asks (g_nooplock).  A MOUNT image's open asks for none either
   (REDIR_NOOPLOCK, do_open): the image stays open while Windows runs, and
   another machine's open of the file then waited 33 s for the break.
   =================================================================== */
typedef struct {
    session      *sess;            /* the page's file: sess->open[slot]; 0 free */
    int           slot;
    uint32_t      page;            /* its number in the file: offset / OPL_PAGE */
    unsigned int  len;             /* bytes of the file in it: OPL_PAGE, less
                                      at the file's end */
    unsigned int  used;            /* g_pageuse when last used */
    uint8_t       data[OPL_PAGE];
} oplpage;

static oplpage      g_page[OPL_PAGES];
static unsigned int g_pageuse;

/* the gathered write: one, of one open, for one owner (its locks' PID) */
static struct {
    session      *sess;            /* 0: none */
    int           slot;
    uint32_t      owner;
    uint32_t      start;
    unsigned int  len;
    uint32_t      at;              /* nds_ticks() at its first byte */
    uint8_t       data[OPL_PAGE];
} g_run;

static void slot_free( session *sess, int slot );
static int  slot_close( session *sess, int slot, uint32_t time_date );

/* the SMB1 FID of an open file (SMB1.C keeps it in file_id[0..1]) */
static unsigned int fh_fid( const smb2_fh *fh )
{
    return (unsigned int)fh->file_id[0] | ( (unsigned int)fh->file_id[1] << 8 );
}

/* the slot is a program's: open, and not a held close */
static int slot_ok( const session *sess, int slot )
{
    return sess->open[slot].used && !sess->open[slot].held;
}

/* the oplock a slot holds, and the count of slots with one */
static void opl_set( session *sess, int slot, int level )
{
    int had = ( sess->open[slot].opl != OPL_NONE );

    if ( had && level == OPL_NONE ) g_opl--;
    if ( !had && level != OPL_NONE ) g_opl++;
    sess->open[slot].opl = level;
}

/* the slot's pages go */
static void pg_drop( const session *sess, int slot )
{
    int i;

    for ( i = 0; i < OPL_PAGES; i++ ) {
        if ( g_page[i].sess == sess && g_page[i].slot == slot ) g_page[i].sess = (session *)0;
    }
}

/* page 'page' of the slot's file: kept, or fetched whole (4 KB, or to the
   end of the file) into the page used longest ago and kept while the
   oplock is still held when it has come.  -> the page, or 0 with *status
   the read's error.  A page fetched for an open whose oplock went while
   it came is not kept, and serves this one read. */
static oplpage *pg_get( session *sess, int slot, uint32_t owner, uint32_t page, uint32_t *status )
{
    oplpage *pg = (oplpage *)0;
    unsigned int len = 0, most = OPL_PAGE, base;
    uint32_t first = page * OPL_PAGE;
    int i;

    for ( i = 0; i < OPL_PAGES; i++ ) {
        if ( g_page[i].sess == sess && g_page[i].slot == slot && g_page[i].page == page ) {
            g_page[i].used = ++g_pageuse;
            return &g_page[i];
        }
    }
    /* no further than the file's size, which is known while the oplock is
       held: a last page is one read, not that read and one that finds the
       end */
    if ( sess->open[slot].fsize > first && sess->open[slot].fsize - first < OPL_PAGE ) {
        most = (unsigned int)( sess->open[slot].fsize - first );
    }
    for ( i = 0; i < OPL_PAGES; i++ ) {
        if ( g_page[i].sess == (session *)0 ) { pg = &g_page[i]; break; }
        if ( pg == (oplpage *)0 || g_pageuse - g_page[i].used > g_pageuse - pg->used ) pg = &g_page[i];
    }
    pg->sess = (session *)0;                   /* nobody's while it comes */
    base = sess_as( sess, owner );
    while ( len < most ) {
        int got = sess_read( sess, &sess->open[slot].fh, first + len, 0,
                             pg->data + len, (int)( most - len ) );
        if ( got < 0 ) {
            sess_as_end( sess, base );
            *status = sess_lockvio( sess ) ? E_LOCKVIOL : E_ACCESS;
            return (oplpage *)0;
        }
        if ( got == 0 ) break;                 /* the end of the file */
        len += (unsigned int)got;
    }
    sess_as_end( sess, base );
    pg->len = len;
    if ( sess->open[slot].opl == OPL_HOME ) {
        pg->sess = sess;
        pg->slot = slot;
        pg->page = page;
        pg->used = ++g_pageuse;
    }
    return pg;
}

/* the file has grown to 'size': the part of a kept page past the old end
   is the file's now, zeros */
static void pg_grow( const session *sess, int slot, uint32_t size )
{
    int i;

    for ( i = 0; i < OPL_PAGES; i++ ) {
        oplpage *pg = &g_page[i];
        uint32_t first = pg->page * OPL_PAGE, now;
        if ( pg->sess != sess || pg->slot != slot || pg->len >= OPL_PAGE || size <= first + pg->len ) continue;
        now = ( size - first < OPL_PAGE ) ? size - first : OPL_PAGE;
        memset( pg->data + pg->len, 0, now - pg->len );
        pg->len = (unsigned int)now;
    }
}

/* 'len' bytes written at 'off' (below 4GB, not past it): into the kept
   pages they land in, and the file's size, while the oplock is held */
static void opl_wrote( session *sess, int slot, uint32_t off, const uint8_t *src, unsigned int len )
{
    uint32_t end = off + len;
    int i;

    if ( sess->open[slot].opl != OPL_HOME || len == 0 ) return;
    if ( end > sess->open[slot].fsize ) {
        pg_grow( sess, slot, end );
        sess->open[slot].fsize = end;
    }
    for ( i = 0; i < OPL_PAGES; i++ ) {
        oplpage *pg = &g_page[i];
        uint32_t first, from, upto;
        if ( pg->sess != sess || pg->slot != slot ) continue;
        if ( off / OPL_PAGE > pg->page || ( end - 1 ) / OPL_PAGE < pg->page ) continue;
        first = pg->page * OPL_PAGE;           /* (end > first: the test above) */
        from = ( off > first ) ? off - first : 0;
        upto = ( end - first < OPL_PAGE ) ? end - first : OPL_PAGE;
        if ( from > pg->len ) memset( pg->data + pg->len, 0, from - pg->len );
        memcpy( pg->data + from, src + ( first + from - off ), upto - from );
        if ( upto > pg->len ) pg->len = (unsigned int)upto;
    }
}

/* has the slot anything here the server has not been told of: home
   locks, or the gathered write? */
static int opl_kept( const session *sess, int slot )
{
    int i, drive;

    if ( g_run.sess == sess && g_run.slot == slot ) return 1;
    if ( g_nlock == 0 ) return 0;
    drive = sess_drive( sess );
    for ( i = 0; i < NET_LOCKS; i++ ) {
        if ( g_lock[i].used && g_lock[i].home && g_lock[i].drive == (uint8_t)drive &&
             g_lock[i].slot == (uint8_t)slot ) return 1;
    }
    return 0;
}

/* WHAT WAS KEPT HERE FOR THE SLOT MAY NOT HAVE REACHED THE SERVER: its
   home locks and gathered write go, unsent, its pages too, and its next
   call fails 59 (opl_lostcall).  The server may still hold the oplock
   for the handle, and break it later: OPL_IDLE, so that breaks are
   still looked for (g_opl), while the handle is the server's. */
static void opl_lose( session *sess, int slot )
{
    int i, drive = sess_drive( sess );
    int theirs = ( sess->open[slot].opl != OPL_NONE && sess->open[slot].gen == sess->nc->gen &&
                   !conn_broken( sess->nc ) );

    sess->open[slot].lost = 1;
    if ( g_run.sess == sess && g_run.slot == slot ) g_run.sess = (session *)0;
    for ( i = 0; i < NET_LOCKS && g_nlock != 0; i++ ) {
        if ( g_lock[i].used && g_lock[i].home && g_lock[i].drive == (uint8_t)drive &&
             g_lock[i].slot == (uint8_t)slot ) lk_free( &g_lock[i] );
    }
    pg_drop( sess, slot );
    opl_set( sess, slot, theirs ? OPL_IDLE : OPL_NONE );
}

/* a lost slot's call: 59, once */
static int opl_lostcall( session *sess, int slot, redir_req *req )
{
    if ( !sess->open[slot].lost ) return 0;
    sess->open[slot].lost = 0;
    req->status = E_NETERR;
    return 1;
}

/* the gathered write goes to the server, for its owner's PID.  0, or -1
   when it did not get there all (its slot is then lost). */
static int run_flush( void )
{
    session *sess = g_run.sess;
    int slot = g_run.slot;
    unsigned int done = 0, keep = 0;
    smb1_client *cl;

    if ( sess == (session *)0 ) return 0;
    g_run.sess = (session *)0;                 /* first: the write's own sess_tree */
    if ( !sess->open[slot].used || sess->open[slot].gen != sess->nc->gen || conn_broken( sess->nc ) ) {
        g_run.sess = sess;                     /* (so that opl_lose drops it) */
        opl_lose( sess, slot );
        return -1;
    }
    cl = &sess->nc->u.c1;                      /* SMB1: oplocks are only there */
    keep = cl->pid;                            /* (sess_as may have it: put back) */
    cl->pid = ( sess->nc->pid0 + lk_pidx( g_run.owner, 0 ) ) & 0xFFFFU;
    while ( done < g_run.len ) {
        int put = sess_write( sess, &sess->open[slot].fh, g_run.start + done, 0,
                              g_run.data + done, (int)( g_run.len - done ) );
        if ( put <= 0 ) break;
        done += ( (unsigned int)put > g_run.len - done ) ? g_run.len - done : (unsigned int)put;
    }
    cl->pid = keep;
    if ( done < g_run.len ) {
        opl_lose( sess, slot );
        return -1;
    }
    return 0;
}

/* A WRITE UNDER THE OPLOCK, of up to OPL_PAGE bytes below 4GB: onto the
   gathered write when it follows it (the same open and owner, and room),
   or as a new one after that one has gone.  1 if it was kept; 0 if it
   must go to the server after all (the oplock went meanwhile). */
static int run_add( session *sess, int slot, uint32_t owner, uint32_t off, const uint8_t *src, unsigned int len )
{
    if ( !( g_run.sess == sess && g_run.slot == slot && g_run.owner == owner &&
            g_run.start + g_run.len == off && g_run.len + len <= OPL_PAGE ) ) {
        (void)run_flush();
        if ( sess->open[slot].opl != OPL_HOME || sess->open[slot].lost ) return 0;
        g_run.sess = sess;
        g_run.slot = slot;
        g_run.owner = owner;
        g_run.start = off;
        g_run.len = 0;
        g_run.at = nds_ticks();
    }
    memcpy( g_run.data + g_run.len, src, len );
    g_run.len += len;
    opl_wrote( sess, slot, off, src, len );
    return 1;
}

/* a read of fewer than OPL_PAGE bytes at 'off' under the oplock, from the
   pages, which end at the file's size.  -> status; *got = bytes read. */
static uint32_t opl_read( session *sess, int slot, uint32_t owner, uint32_t off, uint8_t *dst,
                          unsigned int want, unsigned int *got )
{
    uint32_t size = sess->open[slot].fsize, status = 0;

    *got = 0;
    if ( off >= size ) return 0;
    if ( want > size - off ) want = (unsigned int)( size - off );
    while ( *got < want ) {
        uint32_t at = off + *got;
        unsigned int in = (unsigned int)( at % OPL_PAGE ), part;
        oplpage *pg = pg_get( sess, slot, owner, at / OPL_PAGE, &status );
        if ( pg == (oplpage *)0 ) return ( *got != 0 ) ? 0 : status;
        if ( pg->len <= in ) break;            /* the server's file is shorter */
        part = pg->len - in;
        if ( part > want - *got ) part = want - *got;
        memcpy( dst + *got, pg->data + in, part );
        *got += part;
    }
    return 0;
}

/* the slot's home locks go to the server, which holds them from now on.
   A refusal makes the slot lost. */
static void lk_home_out( session *sess, int slot )
{
    int i, drive = sess_drive( sess );

    for ( i = 0; i < NET_LOCKS && g_nlock != 0; i++ ) {
        nlock *lock = &g_lock[i];
        if ( !lock->used || !lock->home || lock->drive != (uint8_t)drive || lock->slot != (uint8_t)slot ) continue;
        lock->home = 0;                        /* first: a break read while it
                                                  goes must not carry it too */
        if ( sess_lock( sess, slot, lock->pidx, lock->start, lock->len, 0 ) != 0 ) {
            lock->home = 1;                    /* not the server's: */
            opl_lose( sess, slot );            /* it and the rest go unsent */
            return;
        }
    }
}

/* THE OPLOCK IS NO LONGER USED HERE, though the server still holds it for
   the open: what is kept goes to the server, the pages go (a range past
   4GB; another open of the file here, opl_alone; the park) */
static void opl_idle( session *sess, int slot )
{
    if ( sess->open[slot].opl != OPL_HOME ) return;
    if ( g_run.sess == sess && g_run.slot == slot ) (void)run_flush();
    if ( sess->open[slot].opl == OPL_HOME ) lk_home_out( sess, slot );
    pg_drop( sess, slot );
    if ( sess->open[slot].opl == OPL_HOME ) opl_set( sess, slot, OPL_IDLE );
}

/* should the open going on now ask for an oplock?  (above) */
static int opl_wanted( const session *sess )
{
    return g_polls && !g_on_fiber && sess->nc->proto == 1 && sess->nc->oplocks && !conn_broken( sess->nc );
}

/* a new open in the slot: what the server gave it.  A file of 4GB or more
   keeps nothing here (OPL_IDLE): its size and offsets are past what the
   pages count in. */
static void opl_granted( session *sess, int slot )
{
    int level = OPL_NONE;

    sess->open[slot].held = 0;
    sess->open[slot].lost = 0;
    sess->open[slot].did = 0;
    sess->open[slot].fsize = sess->open[slot].fh.size_lo;
    if ( sess->nc->proto == 1 && sess->nc->u.c1.granted ) {
        level = ( sess->open[slot].fh.size_hi != 0 ) ? OPL_IDLE : OPL_HOME;
        sess->nc->u.c1.granted = 0;
        sess->nc->polled = nds_ticks();        /* breaks are looked for from now */
    }
    opl_set( sess, slot, level );
}

/* THE FILE IS OPEN HERE TWICE NOW, and the server need not have broken
   anything for it: Windows Server 2003 gave the program's second
   compatibility-mode open of a file (LCK's 3D02 twice) a FID of its own
   and no oplock, and left the first one's oplock alone (OP56 PART 8).
   The first's home locks would then stand in the way of nobody, and its
   pages would miss the second's writes.  So every other open of the file
   on the share from this machine keeps nothing here from now on
   (opl_idle: what it kept goes to the server, before the new handle's
   first call), and the new one keeps nothing either. */
static void opl_alone( session *sess, int slot )
{
    int d, k, others = 0;

    for ( d = 0; d < NET_DRIVES; d++ ) {
        session *other = g_sess[d];
        if ( other == (session *)0 || !same_place( other, sess ) ) continue;
        for ( k = 0; k < NET_OPEN_MAX; k++ ) {
            if ( ( other == sess && k == slot ) || !slot_ok( other, k ) ||
                 !same_text( other->open[k].path, sess->open[slot].path ) ) continue;
            others = 1;
            opl_idle( other, k );
        }
    }
    if ( others && sess->open[slot].opl == OPL_HOME ) opl_set( sess, slot, OPL_IDLE );
}

/* A CLOSE IS HELD for an open under the oplock that read and wrote
   nothing, as Microsoft's redirector holds one (M1.12): the handle stays
   open at the server up to OPL_HELDAGE, with its pages, for the next
   open of the file in the same mode (opl_take).  Its locks go now, as at
   a close; a date from 5701h goes with a close that is sent.  1 if
   held. */
static int opl_hold( session *sess, int slot, uint32_t time_date )
{
    if ( sess->open[slot].opl != OPL_HOME || sess->open[slot].lost || sess->open[slot].bridged ||
         time_date != 0 || sess->open[slot].did != OPL_DIDREAD ) return 0;
    lk_drop_slot( sess, slot, 1 );
    sess->open[slot].held = 1;
    sess->open[slot].heldat = nds_ticks();
    return 1;
}

/* an open (3Dh, 716Ch: open, never make or empty) of 'path' in 'mode' that
   a held close of the file on this drive answers: it is the program's
   again, and nothing is sent.  1 if so, with req filled as do_open fills
   it. */
static int opl_take( session *sess, const char *path, unsigned int mode, redir_req *req )
{
    int k;

    if ( req->spare != 0 || g_on_fiber ) return 0;
    for ( k = 0; k < NET_OPEN_MAX; k++ ) {
        if ( !sess->open[k].used || !sess->open[k].held || sess->open[k].mode != mode ||
             !same_text( sess->open[k].path, path ) ) continue;
        sess->open[k].held = 0;
        sess->open[k].did = 0;
        sess->open[k].machine = owner_machine( req->owner );
        req->handle = (uint32_t)( k + 1 );
        req->size_lo = sess->open[k].fsize;
        req->size_hi = 0;
        req->attr = (uint8_t)( sess->open[k].fh.attr & 0x37 );
        req->time_date = shown_time( conn_bias( sess->nc ), sess->open[k].fh.wtime_lo, sess->open[k].fh.wtime_hi );
        req->result = 1;                       /* opened */
        req->status = 0;
        return 1;
    }
    return 0;
}

/* is 'path' the held one, or inside it (a directory)?  0 = every one */
static int held_under( const char *held, const char *path )
{
    int n;

    if ( path == (const char *)0 ) return 1;
    for ( n = 0; path[n] && held[n] && upper( path[n] ) == upper( held[n] ); n++ ) {
    }
    return path[n] == 0 && ( held[n] == 0 || held[n] == '\\' );
}

/* the held closes of 'path', or of what is inside it, on the share
   asking names (any drive of this machine on it) are sent: before an
   open in another mode, a create, a delete, a rename, an RD or a 4301h
   of it.  The server would break the oplock for them, and wait for the
   CLOSE (M1.10); this sends it first. */
static void opl_unhold( const session *asking, const char *path )
{
    int d, k;

    for ( d = 0; d < NET_DRIVES; d++ ) {
        session *held = g_sess[d];
        if ( held == (session *)0 || !same_place( held, asking ) ) continue;
        for ( k = 0; k < NET_OPEN_MAX; k++ ) {
            if ( held->open[k].used && held->open[k].held && held_under( held->open[k].path, path ) ) {
                (void)slot_close( held, k, 0 );
            }
        }
    }
}

/* every slot of the drive in use: the oldest held close goes to make
   room.  -> its slot, or -1 */
static int opl_unhold_oldest( session *sess )
{
    int k, oldest = -1;
    uint32_t now = nds_ticks();

    for ( k = 0; k < NET_OPEN_MAX; k++ ) {
        if ( !sess->open[k].used || !sess->open[k].held ) continue;
        if ( oldest < 0 || now - sess->open[k].heldat > now - sess->open[oldest].heldat ) oldest = k;
    }
    if ( oldest >= 0 ) (void)slot_close( sess, oldest, 0 );
    return oldest;
}

/* the slot on conn whose FID and tree the server names, with an oplock
   (a held close has one).  1 if there is one. */
static int opl_find( const netconn *conn, unsigned int fid, unsigned int tid, session **found, int *slot )
{
    int d, k;

    for ( d = 0; d < NET_DRIVES; d++ ) {
        session *sess = g_sess[d];
        if ( sess == (session *)0 || sess->nc != conn || ( tid != 0x10000U && sess->tid != tid ) ) continue;
        for ( k = 0; k < NET_OPEN_MAX; k++ ) {
            if ( sess->open[k].used && sess->open[k].gen == conn->gen &&
                 ( tid == 0x10000U || sess->open[k].opl != OPL_NONE ) && fh_fid( &sess->open[k].fh ) == fid ) {
                *found = sess;
                *slot = k;
                return 1;
            }
        }
    }
    return 0;
}

/* THE SERVER TAKES AN OPLOCK BACK (SMB1.C on_break): how the engine is to
   answer.  A held close: a CLOSE, and the slot is free.  Any other: a
   release that carries the open's home locks, which the server holds
   from then on; its pages go.  Nothing is sent from here - the engine
   sends - and a gathered write is never kept when a break can be read
   (sess_tree; opl_poll sends it first). */
static void opl_onbreak( void *ioctx, smb1_break *brk )
{
    netconn *conn = (netconn *)ioctx;
    session *sess;
    int slot, i, drive;

    if ( !opl_find( conn, brk->fid, brk->tid, &sess, &slot ) ) return;     /* a bare release */
    if ( sess->open[slot].held ) {
        brk->close = 1;
        slot_free( sess, slot );
        return;
    }
    pg_drop( sess, slot );
    if ( g_run.sess == sess && g_run.slot == slot ) {
        opl_lose( sess, slot );                /* (cannot be: above) - and */
    }                                          /* its home locks went with it */
    drive = sess_drive( sess );
    for ( i = 0; i < NET_LOCKS && g_nlock != 0 && brk->nlocks < SMB1_BRKLOCKS; i++ ) {
        nlock *lock = &g_lock[i];
        if ( !lock->used || !lock->home || lock->drive != (uint8_t)drive || lock->slot != (uint8_t)slot ) continue;
        brk->lock[brk->nlocks].pid = ( conn->pid0 + lock->pidx ) & 0xFFFFU;
        brk->lock[brk->nlocks].start = lock->start;
        brk->lock[brk->nlocks].len = lock->len;
        brk->nlocks++;
        lock->home = 0;
    }
    opl_set( sess, slot, OPL_NONE );
}

/* the server's answer to a release that carried locks: refused, the
   locks are not the server's and the open is lost */
static void opl_onside( void *ioctx, unsigned int fid, int failed )
{
    session *sess;
    int slot;

    if ( !failed || !opl_find( (const netconn *)ioctx, fid, 0x10000U, &sess, &slot ) ) return;
    lk_drop_slot( sess, slot, 0 );
    sess->open[slot].lost = 1;
}

/* the engine's "bytes waiting?" (smb1_poll): no wait */
static int opl_ready( void *ioctx )
{
    const netconn *conn = (const netconn *)ioctx;
    return conn->sock != 0 && dsock_pending( conn->sock );
}

/* a connection just made (conn_open): the engine's oplock calls, and
   whether its opens may ask for one - over TCP, in the NT dialect, and
   not with /NOOPLOCK */
static void opl_conn( netconn *conn )
{
    smb1_client *cl = &conn->u.c1;

    cl->ready = opl_ready;
    cl->on_break = opl_onbreak;
    cl->on_side = opl_onside;
    conn->oplocks = ( conn->ip != 0 && !cl->lm && !g_nooplock );
    conn->pid0 = cl->pid;
    conn->polled = nds_ticks();
}

/* the connection has gone (conn_revive), and the oplocks with it: an open
   that kept something here is lost, a held close is free (the server
   closed it), and every page of its files goes */
static void opl_conn_gone( netconn *conn )
{
    int d, k;

    for ( d = 0; d < NET_DRIVES; d++ ) {
        session *sess = g_sess[d];
        if ( sess == (session *)0 || sess->nc != conn ) continue;
        for ( k = 0; k < NET_OPEN_MAX; k++ ) {
            if ( !sess->open[k].used || sess->open[k].opl == OPL_NONE ) continue;
            if ( sess->open[k].held ) {
                slot_free( sess, k );
            } else {
                if ( opl_kept( sess, k ) ) opl_lose( sess, k );
                pg_drop( sess, k );
                opl_set( sess, k, OPL_NONE );
            }
        }
    }
}

/* the drive goes (drop_session): its gathered write first, then what is
   kept for its files, which the tree's disconnect closes at the server */
static void opl_sess_gone( session *sess )
{
    int k;

    if ( g_run.sess == sess ) (void)run_flush();
    for ( k = 0; k < NET_OPEN_MAX; k++ ) {
        if ( sess->open[k].used && sess->open[k].held ) {
            slot_free( sess, k );
        } else {
            pg_drop( sess, k );
            opl_set( sess, k, OPL_NONE );
        }
    }
}

/* BREAKS ARE LOOKED FOR on one connection: the ones read are answered
   once the gathered write has gone, and after a poll later than OPL_LATE
   an open that kept something here is told it may have lost it (above);
   its home locks still go in the release */
static void opl_poll( netconn *conn )
{
    smb1_client *cl = &conn->u.c1;
    int i;

    if ( conn->proto != 1 || !conn->oplocks || conn_broken( conn ) ) return;
    smb1_poll( cl );
    if ( cl->brkn > 0 ) {
        if ( nds_ticks() - conn->polled > OPL_LATE ) {
            for ( i = 0; i < cl->brkn; i++ ) {
                session *sess;
                int slot;
                if ( opl_find( conn, cl->brkq_fid[i], cl->brkq_tid[i], &sess, &slot ) &&
                     opl_kept( sess, slot ) ) sess->open[slot].lost = 1;
            }
        }
        if ( g_run.sess != (session *)0 && g_run.sess->nc == conn ) (void)run_flush();
        smb1_answer( cl );
    }
    conn->polled = nds_ticks();
}

/* the work of an idle moment (ND_POLL) and of the start of every call:
   every connection's breaks, a gathered write 2 s old, held closes 5 s
   old */
static void opl_work( void )
{
    uint32_t now;
    int d, k;

    for ( d = 0; d < NET_DRIVES; d++ ) {
        if ( g_conn[d] != (netconn *)0 ) opl_poll( g_conn[d] );
    }
    now = nds_ticks();
    if ( g_run.sess != (session *)0 && now - g_run.at > OPL_RUNAGE ) (void)run_flush();
    for ( d = 0; d < NET_DRIVES; d++ ) {
        session *sess = g_sess[d];
        if ( sess == (session *)0 ) continue;
        for ( k = 0; k < NET_OPEN_MAX; k++ ) {
            if ( sess->open[k].used && sess->open[k].held && now - sess->open[k].heldat > OPL_HELDAGE ) {
                (void)slot_close( sess, k, 0 );
            }
        }
    }
}

/* is there work for opl_work?  A slot with an oplock (g_opl), or an
   engine with a break waiting for its answer, or an answer to one of
   ours still to come - an oplock this driver no longer counts may be
   broken all the same */
static int opl_due( void )
{
    int d;

    if ( g_opl > 0 ) return 1;
    for ( d = 0; d < NET_DRIVES; d++ ) {
        const netconn *conn = g_conn[d];
        if ( conn != (netconn *)0 && conn->proto == 1 &&
             ( conn->u.c1.brkn > 0 || conn->u.c1.side_mid != 0 ) ) return 1;
    }
    return 0;
}

/* THE KERNEL PARKS (Windows starts).  With 'send' (REDIR_COMMIT, NR_SPARE
   1, while the network still works): the gathered write and every home
   lock go to the server, every held close is sent, and the oplocks stay
   with nothing kept here (OPL_IDLE) - no poll reaches this driver while
   Windows runs, only a box's calls.  Without (nd_park, where nothing may
   be sent): whatever is left kept is lost. */
static void opl_park( int send )
{
    int d, k;

    if ( send ) (void)run_flush();
    else if ( g_run.sess != (session *)0 ) opl_lose( g_run.sess, g_run.slot );
    for ( d = 0; d < NET_DRIVES; d++ ) {
        session *sess = g_sess[d];
        if ( sess == (session *)0 ) continue;
        for ( k = 0; k < NET_OPEN_MAX; k++ ) {
            if ( !sess->open[k].used || sess->open[k].opl != OPL_HOME ) continue;
            if ( send && sess->open[k].held ) {
                (void)slot_close( sess, k, 0 );
            } else if ( send ) {
                opl_idle( sess, k );
            } else if ( !sess->open[k].held ) {
                if ( opl_kept( sess, k ) ) opl_lose( sess, k );
                pg_drop( sess, k );
                if ( sess->open[k].opl == OPL_HOME ) opl_set( sess, k, OPL_IDLE );
            }
        }
    }
}

/* REDIR_COMMIT (68h, 0Dh, the park): above */
static int do_commit( redir_req *r )
{
    int drive = (int)r->drive, slot = (int)r->handle - 1;
    session *sess;

    r->status = 0;
    if ( r->handle == 0 ) {
        if ( r->spare == 1 ) opl_park( 1 );
        else                 (void)run_flush();
        return 0;
    }
    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) return 0;
    sess = g_sess[drive];
    if ( slot < 0 || slot >= NET_OPEN_MAX || !slot_ok( sess, slot ) ) return 0;
    if ( g_run.sess == sess && g_run.slot == slot ) (void)run_flush();
    if ( opl_lostcall( sess, slot, r ) ) return 0;
    /* the FLUSH's own answer is not looked at: a server that cannot is
       one whose disk has the file already */
    if ( om_writes( sess->open[slot].mode ) && sess->open[slot].gen == sess->nc->gen &&
         !conn_broken( sess->nc ) ) (void)sess_flush( sess, &sess->open[slot].fh );
    return 0;
}

/* -------------------------------------------------------------------
   A DELETE OR A RENAME OF A FILE THIS MACHINE HAS OPEN ONLY BY FCBs
   (LCK, 2026-12-21; AFTER-REVIEW 17 B5).  An FCB's open is
   compatibility mode at the server (smb1_open_dos), and the server
   refused a rename of the file while the program that had it open by
   an FCB asked: 5.  Windows for Workgroups' redirector under MS-DOS 6.22
   closes its FCB opens of the file at the server first, and the delete
   or rename goes through (measured, LCK.TXT, part e, and its packets).
   So does this driver: when every open of the name on this machine is
   an FCB's, each one's handle at the server is closed, and the slot
   stays, to open the file again by its name at its next use
   (file_ready) - the FCB's file, which the program still has.  A name
   open here through a handle as well is the server's to judge, as
   before.
   ------------------------------------------------------------------- */
static void fcb_let_go( const session *asking, const char *path )
{
    int d, k, fcbs = 0;

    for ( d = 0; d < NET_DRIVES; d++ ) {
        const session *held = g_sess[d];
        if ( held == (session *)0 || !same_place( held, asking ) ) continue;
        for ( k = 0; k < NET_OPEN_MAX; k++ ) {
            if ( !held->open[k].used || !same_text( held->open[k].path, path ) ) continue;
            if ( OM_SHARE( held->open[k].mode ) != 7 ) return;     /* a handle's */
            fcbs++;
        }
    }
    if ( fcbs == 0 ) return;
    for ( d = 0; d < NET_DRIVES; d++ ) {
        session *held = g_sess[d];
        if ( held == (session *)0 || !same_place( held, asking ) ) continue;
        for ( k = 0; k < NET_OPEN_MAX; k++ ) {
            if ( !held->open[k].used || !same_text( held->open[k].path, path ) ) continue;
            lk_drop_slot( held, k, 1 );
            if ( g_run.sess == held && g_run.slot == k ) (void)run_flush();   /* OPLOCKS: */
            pg_drop( held, k );                /* the oplock goes with the handle */
            opl_set( held, k, OPL_NONE );
            if ( held->open[k].gen == held->nc->gen && !conn_broken( held->nc ) ) {
                sess_close( held, &held->open[k].fh, 0 );
            }
            held->open[k].gen = 0;             /* no connection's: opened again */
        }
    }
}

static int do_read( redir_req *r )
{
    int drive = (int)r->drive, slot = (int)r->handle - 1;
    session *s;
    smb2_fh *fh;
    uint8_t *dst = (uint8_t *)r->bufptr;
    uint32_t off_lo = r->pos_lo, off_hi = r->pos_hi;
    unsigned int want = r->count, done = 0, base;

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) { r->status = E_ACCESS; return 0; }
    s = g_sess[drive];
    if ( slot < 0 || slot >= NET_OPEN_MAX || !slot_ok( s, slot ) ) { r->status = E_NOHANDLE; return 0; }
    if ( opl_lostcall( s, slot, r ) ) return 0;
    if ( file_ready( s, slot ) != 0 ) { r->status = E_ACCESS; return 0; }
    fh = &s->open[slot].fh;

    /* A LOCK IN THE WAY IS 33 (LCK): one another owner took through this
       handle, here; the rest the server says, to the PID of the owner's
       own locks (sess_as).  It was 5, and nothing locked anything. */
    if ( off_hi == 0 && lk_inway( drive, slot, r->owner, off_lo, want ) ) {
        r->status = E_LOCKVIOL; return 0;
    }
    s->open[slot].did |= OPL_DIDREAD;
    /* UNDER THE OPLOCK a read of less than a page comes from the pages
       (OPLOCKS); a bigger one goes to the server, as before */
    if ( s->open[slot].opl == OPL_HOME && off_hi == 0 && want < OPL_PAGE ) {
        r->status = opl_read( s, slot, r->owner, off_lo, dst, want, &done );
        if ( r->status == 0 ) r->result = done;
        return 0;
    }
    base = sess_as( s, r->owner );
    r->status = 0;
    while ( done < want ) {
        unsigned int chunk = want - done;
        int n;
        uint32_t nlo;
        if ( chunk > 0x10000UL ) chunk = 0x10000UL;          /* both engines take less */
        n = sess_read( s, fh, off_lo, off_hi, dst + done, (int)chunk );
        if ( n < 0 ) { r->status = sess_lockvio( s ) ? E_LOCKVIOL : E_ACCESS; break; }
        if ( n == 0 ) break;                               /* end of file */
        done += (unsigned int)n;
        nlo = off_lo + (uint32_t)n;
        if ( nlo < off_lo ) off_hi++;
        off_lo = nlo;
    }
    sess_as_end( s, base );
    if ( r->status == 0 ) r->result = done;
    return 0;
}

/* -------------------------------------------------------------------
   A WRITE THAT GOES OUT IN PIECES IS ASKED ABOUT WHOLE FIRST (FS63,
   2026-12-23; AFTER-REVIEW 63 Q-B).  The server takes a write in pieces
   of what one request carries (wr_piece), and another program's lock
   part way along refused the piece that met it, after the pieces in
   front of it had gone in: the call failed, and the file had changed.
   Windows for Workgroups' redirector under MS-DOS 6.22 sends such a
   write as one request, which the server refuses whole: nothing is
   written (measured, FS63.TXT 5.2).  So before a write of more than one
   piece the server is asked for a lock of the range, with no wait,
   under the PID the write carries (sess_as), and the lock is let go at
   once; a refusal fails the write as the piece's refusal did, with
   nothing written.  The owner's own locks through this handle are left
   out of what is asked: the server lets the owner's write through them,
   but refuses a lock over them.  Any other answer lets the write go on,
   piece by piece, as before.  Under the oplock nobody else has the file
   open, and nothing is asked.  A lock taken between the question and
   the write still meets a piece; WfW's one request leaves no such gap.
   ------------------------------------------------------------------- */
#define WR_LARGE_WRITEX 0x00008000UL   /* SMB1.C's CAP_LARGE_WRITEX */

/* the most one write request carries: the bounds smb1_write and
   smb2_write put on a piece, which this follows */
static unsigned int wr_piece( const session *s )
{
    long most;

    if ( s->nc->proto == 1 ) {
        const smb1_client *cl = &s->nc->u.c1;
        most = (long)SMB1_SENDBUF - 128;
        if ( ( cl->lm || !( cl->capabilities & WR_LARGE_WRITEX ) ) &&
             most > (long)cl->max_buffer - 64 ) {
            most = (long)cl->max_buffer - 64;
        }
    } else {
        most = (long)SMB2_SENDBUF - 128;
        if ( (uint32_t)most > s->nc->u.c2.max_write ) most = (long)s->nc->u.c2.max_write;
    }
    return ( most > 0 ) ? (unsigned int)most : 1U;
}

/* is a lock in the way of a write of 'len' bytes from 'start' (which
   does not run past 4GB) through the open file 'slot'?  E_LOCKVIOL when
   the server refuses a lock of what the owner does not hold itself, 0
   when it grants one (let go at once) or answers anything else */
static int wr_ask( session *s, int drive, int slot, uint32_t owner, uint32_t start, uint32_t len )
{
    unsigned int pidx = lk_pidx( owner, 0 );
    uint32_t at = start, end = start + len;
    int i;

    while ( at < end ) {
        uint32_t upto = end;
        for ( i = 0; i < NET_LOCKS; i++ ) {
            const nlock *lock = &g_lock[i];
            if ( !lock->used || lock->drive != (uint8_t)drive || lock->slot != (uint8_t)slot ||
                 lock->owner != owner ) continue;
            if ( lock->start <= at && at < lk_end( lock->start, lock->len ) ) break;
            if ( lock->start > at && lock->start < upto ) upto = lock->start;
        }
        if ( i < NET_LOCKS ) {                     /* at is in the owner's own */
            at = lk_end( g_lock[i].start, g_lock[i].len );
            continue;
        }
        if ( sess_lock( s, slot, pidx, at, upto - at, 0 ) != 0 ) {
            return sess_lockvio( s ) ? E_LOCKVIOL : 0;
        }
        (void)sess_lock( s, slot, pidx, at, upto - at, 1 );
        at = upto;
    }
    return 0;
}

static int do_write( redir_req *r )
{
    int drive = (int)r->drive, slot = (int)r->handle - 1;
    session *s;
    smb2_fh *fh;
    const uint8_t *src = (const uint8_t *)r->bufptr;
    uint32_t off_lo = r->pos_lo, off_hi = r->pos_hi;
    unsigned int want = r->count, done = 0, base;
    uint32_t ask;

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) { r->status = E_ACCESS; return 0; }
    s = g_sess[drive];
    if ( slot < 0 || slot >= NET_OPEN_MAX || !slot_ok( s, slot ) ) { r->status = E_NOHANDLE; return 0; }
    /* A HANDLE OPENED FOR READING (ACCESS 0) OR WITH AN ACCESS OF 3 DOES
       NOT WRITE: 5, and nothing is sent, as DOS4SRC's dos\disk.asm
       (DOS_Write) refuses a handle open for reading before the redirector
       is called, and as Windows for Workgroups' redirector refuses both
       (BL6C, measured 2026-12-24).  Until then the server was left to
       refuse such a write, and under the oplock a write of up to a page
       was gathered and said to be done: the server refused the run later,
       and the bytes were lost with no error (6Ch with BL = 00h, or 3Dh
       with AL = 00h, then 40h, on a share at the prompt). */
    if ( ( s->open[slot].mode & 3U ) == 0 || ( s->open[slot].mode & 3U ) == 3 ) {
        r->status = E_ACCESS; return 0;
    }
    if ( opl_lostcall( s, slot, r ) ) return 0;
    if ( file_ready( s, slot ) != 0 ) { r->status = E_ACCESS; return 0; }
    /* THE CALL'S WHOLE RANGE IS WHAT THE LOCK QUESTIONS BELOW ARE ABOUT
       (RM66, 2026-12-23; FS63.TXT D9).  RMDOS sends a DOS box's write in
       trips of PMDOS.386's transfer buffer, each a request of its own,
       and size_lo says what is left of the call from this trip on
       (RMNET2.INC, n2_rwtrip): another program's lock past the first
       trip refuses the call before a byte of it is written, as Windows
       for Workgroups' one request is refused.  A caller that sends the
       call whole leaves size_lo 0, and the request is the call. */
    ask = ( r->size_lo > want ) ? r->size_lo : want;
    fh = &s->open[slot].fh;
    s->open[slot].did |= OPL_DIDWRITE;
    /* a file growing to 4GB or past it keeps nothing here (OPLOCKS) */
    if ( off_hi != 0 || off_lo + want < off_lo ) opl_idle( s, slot );

    /* A WRITE OF NOTHING CUTS THE FILE AT THE POSITION, or stretches it to
       there, as on a disk; until 2026-11-30 it did nothing here.  Under
       the oplock the file's pages go, and its size is the position. */
    if ( want == 0 ) {
        r->result = 0;
        r->status = ( sess_set_eof( s, fh, off_lo, off_hi ) == 0 ) ? 0 : E_ACCESS;
        pg_drop( s, slot );
        if ( r->status == 0 ) s->open[slot].fsize = off_lo;
        return 0;
    }

    /* a lock in the way, as for a read (do_read): of the call (ask) */
    if ( off_hi == 0 && lk_inway( drive, slot, r->owner, off_lo, ask ) ) {
        r->status = E_LOCKVIOL; return 0;
    }
    /* UNDER THE OPLOCK a write of up to a page is gathered (OPLOCKS); a
       bigger one goes to the server, and into the pages it lands in */
    if ( s->open[slot].opl == OPL_HOME && want <= OPL_PAGE &&
         run_add( s, slot, r->owner, off_lo, src, want ) ) {
        r->result = want;
        r->status = 0;
        return 0;
    }
    if ( opl_lostcall( s, slot, r ) ) return 0;     /* the run before it was lost */
    /* MORE THAN ONE PIECE: the range asked about whole first (wr_ask), the
       call's (ask) */
    if ( s->open[slot].opl != OPL_HOME && off_hi == 0 && off_lo + ask > off_lo &&
         ask > wr_piece( s ) ) {
        r->status = wr_ask( s, drive, slot, r->owner, off_lo, ask );
        if ( r->status != 0 ) return 0;
    }
    base = sess_as( s, r->owner );
    r->status = 0;
    while ( done < want ) {
        unsigned int chunk = want - done;
        int n;
        uint32_t nlo;
        if ( chunk > 0x10000UL ) chunk = 0x10000UL;          /* both engines take less */
        n = sess_write( s, fh, off_lo, off_hi, src + done, (int)chunk );
        if ( n <= 0 ) { r->status = ( n < 0 && sess_lockvio( s ) ) ? E_LOCKVIOL : E_ACCESS; break; }
        if ( (unsigned int)n > chunk ) n = (int)chunk;
        done += (unsigned int)n;
        nlo = off_lo + (uint32_t)n;
        if ( nlo < off_lo ) off_hi++;
        off_lo = nlo;
    }
    sess_as_end( s, base );
    opl_wrote( s, slot, r->pos_lo, src, done );   /* OPLOCKS: the pages */
    if ( r->status == 0 ) r->result = done;
    return 0;
}

static int do_pathop( redir_req *r, int op )
{
    int drive = (int)r->drive;
    session *s;
    char path[260];
    int rc, trail;

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) {
        r->status = E_GENERAL; return 0;
    }
    s = g_sess[drive];
    if ( fullpath( s, r->path, path, (int)sizeof( path ), &trail ) != 0 || wild_inside( path ) ) {
        r->status = E_NOPATH; return 0;
    }
    /* A PATH THAT IS NOT ONE NAME IN A DIRECTORY, as MS-DOS 6.22 answers
       each (OPENCR2, RENDEL; the kernel's f41_notplain, f39_notplain,
       f3A_notplain), before the server is asked: a name that ends in "\"
       3 for all three; the root 5 for DEL and MD and 16 for RD; a wildcard
       3 for MD and 16 for RD - $RMDIR's own refusal of a name that is any
       drive's current directory, which is also what it says of those.  RD
       of a directory a drive stands in is 16 as well.  A DELETE WITH A
       WILDCARD GOES ON TO THE SERVER: it is an FCB delete (13h), which
       sends the name with its question marks to the redirector as DOS
       does (RMDOS's 1113h); 41h refuses one itself first, as $UNLINK does.
       Until 2026-12-01 "MD K:\NEW\" made K:\NEW and "RD K:\DOS\SUB\" took
       SUB. */
    if ( trail ) { r->status = E_NOPATH; return 0; }
    if ( path[0] == 0 ) { r->status = ( op == REDIR_RMDIR ) ? E_CURDIR : E_ACCESS; return 0; }
    if ( op != REDIR_DELETE && has_wild( path ) ) {
        r->status = ( op == REDIR_RMDIR ) ? E_CURDIR : E_NOPATH;
        return 0;
    }
    if ( op == REDIR_RMDIR && is_a_cwd( s, path ) ) { r->status = E_CURDIR; return 0; }
    opl_unhold( s, has_wild( path ) ? (const char *)0 : path );            /* OPLOCKS */
    if ( op == REDIR_DELETE && !has_wild( path ) ) fcb_let_go( s, path );    /* LCK, B5 */
    switch ( op ) {
    case REDIR_DELETE: rc = sess_delete( s, path ); break;
    case REDIR_MKDIR:  rc = sess_mkdir( s, path );  break;
    case REDIR_RMDIR:  rc = sess_rmdir( s, path );  break;
    default:           rc = -1; break;
    }
    /* as MS-DOS answers, and looked at rather than taken from the server,
       whose status says it only sometimes: a directory on the way that is
       not there, or is a file, 3 for all three; DEL of a file that is not
       there, or of a directory (DEL looks for files only), 2, of one it
       may not 5; MD of a name that is there 5; RD of a name that is not
       there 3, of a file 5, of a directory with something in it 5.
       DEL OF A FILE OPEN ELSEWHERE IS 32, the server's own word for it,
       taken before anything else is asked: the kernel and RMDOS ask
       INT 24h about it, as Microsoft's redirector does under MS-DOS 6.22
       (measured, FCB2.TXT, Q3).  It was 5, from name_why. */
    if ( rc == 0 )                r->status = 0;
    else if ( op == REDIR_DELETE && sess_sharing( s ) ) r->status = E_SHARING;
    else if ( op == REDIR_RMDIR ) r->status = name_why( s, path, E_NOPATH, E_ACCESS, E_ACCESS );
    else if ( op == REDIR_MKDIR ) r->status = name_why( s, path, E_ACCESS, E_ACCESS, E_ACCESS );
    else if ( has_wild( path ) )  r->status = sess_missing( s, E_ACCESS );    /* 13h's */
    else                          r->status = name_why( s, path, E_NOFILE, E_NOFILE, E_ACCESS );
    return 0;
}

/* RENAME: the old name is in path, the new name in share (REDIR.H says so
   - both are DOS paths and a rename never needs the MOUNT credentials). */
static int do_rename( redir_req *r )
{
    int drive = (int)r->drive;
    session *s;
    char oldp[260], newp[260];
    int rc, trail1, trail2;

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) {
        r->status = E_GENERAL; return 0;
    }
    s = g_sess[drive];
    /* AS MS-DOS 6.22 ANSWERS 56h (RENDEL; the kernel's fn56): a name that
       ends in "\" at either end, or the root, 3; the old name a directory
       a drive stands in 16.  Wildcards come only from an FCB rename, which
       a server may take, so they go on (56h refuses them first).  Until
       2026-12-01 the server was asked about all of these. */
    if ( fullpath( s, r->path, oldp, (int)sizeof( oldp ), &trail1 ) != 0 ||
         fullpath( s, r->share, newp, (int)sizeof( newp ), &trail2 ) != 0 ||
         trail1 || trail2 || oldp[0] == 0 || newp[0] == 0 ||
         wild_inside( oldp ) || wild_inside( newp ) ) { r->status = E_NOPATH; return 0; }
    if ( !has_wild( oldp ) && is_a_cwd( s, oldp ) ) { r->status = E_CURDIR; return 0; }
    opl_unhold( s, has_wild( oldp ) ? (const char *)0 : oldp );             /* OPLOCKS */
    if ( !has_wild( oldp ) ) fcb_let_go( s, oldp );                         /* LCK, B5 */
    rc = sess_rename( s, oldp, newp );
    if ( rc == 0 ) { r->status = 0; return 0; }
    /* the old name open elsewhere 32, as do_pathop's DEL; the old name
       not there 2, a directory on the way to either name not there 3,
       and otherwise - the new name taken - 5, looked at rather than
       taken from the server, whose status says it only sometimes */
    if ( sess_sharing( s ) ) { r->status = E_SHARING; return 0; }
    if ( has_wild( oldp ) || has_wild( newp ) ) { r->status = sess_missing( s, E_ACCESS ); return 0; }
    r->status = name_why( s, oldp, E_NOFILE, 0, 0 );
    if ( r->status == 0 ) r->status = name_why( s, newp, E_ACCESS, E_ACCESS, E_ACCESS );
    return 0;
}

/* ISDIR: is the path a directory?  CD asks before the kernel makes it the
   drive's current directory.  The share root always is. */
static int do_isdir( redir_req *r )
{
    int drive = (int)r->drive, i, trail;
    session *s;
    char path[260];

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) {
        r->status = E_GENERAL; return 0;
    }
    s = g_sess[drive];
    if ( fullpath( s, r->path, path, (int)sizeof( path ), &trail ) != 0 || trail ) {
        r->status = E_NOPATH; return 0;
    }
    for ( i = 0; path[i]; i++ )
        if ( path[i] == '*' || path[i] == '?' ) { r->status = E_NOPATH; return 0; }
    if ( path[0] == 0 ) { r->status = 0; return 0; }
    r->status = ( sess_isdir( s, path ) == 0 ) ? 0 : E_NOPATH;
    return 0;
}

/* =================================================================== */
/* names on the server: one entry by name, and a path walked by them   */
/* =================================================================== */

static int same_name( const char *a, const char *b )
{
    while ( *a && upper( *a ) == upper( *b ) ) { a++; b++; }
    return *a == 0 && *b == 0;
}

static int has_wild( const char *name )
{
    for ( ; *name; name++ ) if ( *name == '*' || *name == '?' ) return 1;
    return 0;
}

static void name_emit( void *user, const smb2_dirent *e )
{
    session *s = (session *)user;
    if ( s->ffound ) return;
    if ( !same_name( s->fwant, e->name ) &&
         !( e->short_name[0] && same_name( s->fwant, e->short_name ) ) ) return;
    memcpy( &s->fent, e, sizeof( s->fent ) );
    s->ffound = 1;
}

/* the entry called 'name' (its long or its short name) in 'dir', into
   s->fent.  The directory is listed with the name as the server's
   pattern; the match is made here as well, because a LAN Manager server
   is asked for the name only when it is a plain 8.3 one, and for the
   whole directory otherwise.  1 found, 0 not, -1 no such dir. */
static int lookup( session *s, const char *dir, const char *name )
{
    int rc;
    s->fwant = name;
    s->ffound = 0;
    rc = sess_list_dir( s, dir, name, name_emit, s );
    if ( s->ffound ) return 1;
    return ( rc != 0 ) ? -1 : 0;
}

/* add a component to a path being built: a backslash between, and the
   whole of it or nothing.  'up' upper-cases it.  0, or -1 if no room. */
static int path_add( char *buf, int *len, const char *comp, int max, int up )
{
    int n = *len, i;
    if ( n > 0 ) { if ( n + 1 >= max ) return -1; buf[n++] = '\\'; }
    for ( i = 0; comp[i]; i++ ) {
        if ( n + 1 >= max ) return -1;
        buf[n++] = up ? upper( comp[i] ) : comp[i];
    }
    buf[n] = 0;
    *len = n;
    return 0;
}

/* walk a canonical path from the share's root, a component at a time,
   into s->wlong (the server's own spelling) and s->wshort (each
   component's 8.3 name: the server's short one, an 8.3 name upper-
   cased, or a long name the server keeps no short name for, as it is).
   'dirs': every component must be a directory that is there (CD).
   Otherwise a component that is not there, or holds wildcards, and all
   after it go as typed (truename).  0, or E_NOPATH. */
static int walk( session *s, const char *path, int dirs )
{
    const char *p = path;
    int ln = 0, sn = 0, dn = 0, gone = 0;
    char wpat[13];                                  /* "NAME????.EXT" */

    s->wlong[0] = s->wshort[0] = s->wdir[0] = 0;
    while ( *p ) {
        int cn = 0;
        const char *lname, *sname;
        int up;

        while ( *p && *p != '\\' ) {
            if ( cn >= (int)sizeof( s->wcomp ) - 1 ) return E_NOPATH;
            s->wcomp[cn++] = *p++;
        }
        s->wcomp[cn] = 0;
        if ( *p == '\\' ) p++;
        if ( cn == 0 ) continue;

        if ( !gone && !has_wild( s->wcomp ) && lookup( s, s->wdir, s->wcomp ) == 1 ) {
            if ( dirs && !( s->fent.attr & ATTR_DIR ) ) return E_NOPATH;
            lname = s->fent.name;
            if ( s->fent.short_name[0] ) { sname = s->fent.short_name; up = 0; }
            else { sname = s->fent.name; up = is83( s->fent.name ); }
        } else {
            if ( dirs ) return E_NOPATH;
            gone = 1;                                       /* the rest as typed */
            lname = s->wcomp;
            sname = s->wcomp;
            up = is83( s->wcomp );
            if ( has_wild( s->wcomp ) ) {                   /* its 8.3 pattern, as */
                uint8_t fcb[11];                            /* MS-DOS spells it */
                int k, e = 8;
                pat83( s->wcomp, fcb );
                for ( k = 0; k < 8 && fcb[k] != ' '; k++ ) wpat[k] = (char)fcb[k];
                while ( e < 11 && fcb[e] != ' ' ) e++;
                if ( e > 8 ) {
                    int x;
                    wpat[k++] = '.';
                    for ( x = 8; x < e; x++ ) wpat[k++] = (char)fcb[x];
                }
                wpat[k] = 0;
                sname = wpat;
                up = 0;
            }
        }
        if ( path_add( s->wlong, &ln, lname, (int)sizeof( s->wlong ), 0 ) != 0 ||
             path_add( s->wshort, &sn, sname, (int)sizeof( s->wshort ), up ) != 0 )
            return E_NOPATH;
        /* the next listing is of this directory, by its own name */
        if ( !gone && path_add( s->wdir, &dn, lname, (int)sizeof( s->wdir ), 0 ) != 0 )
            gone = 1;
    }
    return 0;
}

/* GETATTR: one entry's attribute byte, by its name (long or short).  As
   MS-DOS 6.22 answers 4300h (OPENCR2): a wildcard and a name that ends in
   "\" 3, and the root a directory, 10h - which until 2026-12-01 were 2,
   10h and 2. */
static int do_getattr( redir_req *r )
{
    int drive = (int)r->drive, i, cut = -1, rc, trail;
    session *s;
    char path[260];

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) {
        r->status = E_GENERAL; return 0;
    }
    s = g_sess[drive];
    if ( fullpath( s, r->path, path, (int)sizeof( path ), &trail ) != 0 || trail || has_wild( path ) ) {
        r->status = E_NOPATH; return 0;
    }
    if ( path[0] == 0 ) { r->attr = ATTR_DIR; r->status = 0; return 0; }    /* the root */
    for ( i = 0; path[i]; i++ ) if ( path[i] == '\\' ) cut = i;
    scopy( s->wcomp, path + cut + 1, (int)sizeof( s->wcomp ) );
    if ( cut >= 0 ) path[cut] = 0;                             /* path: the directory */
    else            path[0] = 0;
    rc = lookup( s, path, s->wcomp );
    if ( rc < 0 ) { r->status = E_NOPATH; return 0; }
    if ( rc == 0 ) { r->status = E_NOFILE; return 0; }
    r->attr = dos_attr( s->fent.attr, s->fent.size_hi );
    r->status = 0;
    return 0;
}

/* SETATTR: 4301h.  Looked up first, as GETATTR is, so a name that is not
   there is "file not found" and not the server's refusal; the bits DOS
   lets a program set (read-only, hidden, system, archive) go to the
   server with the directory bit the entry has. */
/* REDIR_UNC: the drive's "\\server\share" -> path, for PMNET.DRV, which
   is how Windows shows the letter as a network connection.  At most
   2 + 63 + 1 + 79 characters: the fields keep their own ends.  The same
   two names go in server and share, and result is 1 when the connection,
   or its logon or tree, is gone (conn_lost) and the next request makes
   it again, 0 otherwise: what NET USE lists (NETUSE_QUERY, 2026-12-27).
   Nothing is sent: the session is read as it stands. */
static int do_unc( redir_req *r )
{
    int drive = (int)r->drive;
    session *s;
    char *to = r->path;
    const char *from;
    int left;

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) { r->status = E_BADDRIVE; return 0; }
    s = g_sess[drive];
    *to++ = '\\';
    *to++ = '\\';
    for ( from = s->nc->server, left = (int)sizeof( s->nc->server ) - 1; *from && left > 0; left-- ) *to++ = *from++;
    *to++ = '\\';
    for ( from = s->share, left = (int)sizeof( s->share ) - 1; *from && left > 0; left-- ) *to++ = *from++;
    *to = 0;
    scopy( r->server, s->nc->server, (int)sizeof( r->server ) );
    scopy( r->share, s->share, (int)sizeof( r->share ) );
    r->result = conn_lost( s->nc ) ? 1 : 0;
    r->status = 0;
    return 0;
}

static int do_setattr( redir_req *r )
{
    int drive = (int)r->drive, i, cut = -1, rc, trail;
    unsigned int attr;
    session *s;
    char path[260];
    char dir[260];

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) {
        r->status = E_GENERAL; return 0;
    }
    s = g_sess[drive];
    /* a wildcard and a name that ends in "\" 3, the root 5 (F24B) */
    if ( fullpath( s, r->path, path, (int)sizeof( path ), &trail ) != 0 || trail || has_wild( path ) ) {
        r->status = E_NOPATH; return 0;
    }
    if ( path[0] == 0 ) { r->status = E_ACCESS; return 0; }      /* the root */
    for ( i = 0; path[i]; i++ ) if ( path[i] == '\\' ) cut = i;
    scopy( dir, path, (int)sizeof( dir ) );
    scopy( s->wcomp, path + cut + 1, (int)sizeof( s->wcomp ) );
    if ( cut >= 0 ) dir[cut] = 0;                              /* dir: the directory */
    else            dir[0] = 0;
    rc = lookup( s, dir, s->wcomp );
    if ( rc < 0 ) { r->status = E_NOPATH; return 0; }
    if ( rc == 0 ) { r->status = E_NOFILE; return 0; }
    attr = r->attr & 0x27;
    /* the read-only a file of 4GB or more is shown with is not its own
       (dos_attr): the server keeps its own bit, or "ATTRIB +A" on one
       would make it read-only there */
    if ( s->fent.size_hi != 0 && !( s->fent.attr & ATTR_DIR ) ) {
        attr = ( attr & ~(unsigned int)ATTR_READONLY ) | ( s->fent.attr & ATTR_READONLY );
    }
    opl_unhold( s, path );                                         /* OPLOCKS */
    rc = sess_setattr( s, path, attr | ( s->fent.attr & ATTR_DIR ) );
    r->status = ( rc == 0 ) ? 0 : E_ACCESS;
    return 0;
}

/* CHDIR: the drive's new current directory, every component of it a
   directory on the server.  NR_SPARE 1 (LFN=OFF): its 8.3 form must fit
   47h's 64 bytes, as on any DOS drive. */
static int do_chdir( redir_req *r )
{
    int drive = (int)r->drive, rc, trail;
    session *s;
    char path[260];

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) {
        r->status = E_GENERAL; return 0;
    }
    s = g_sess[drive];
    /* "K:\DOS\" is 3, as MS-DOS 6.22 answers it (OPENCR2): it went there */
    if ( fullpath( s, r->path, path, (int)sizeof( path ), &trail ) != 0 || trail || has_wild( path ) ) {
        r->status = E_NOPATH; return 0;
    }
    rc = walk( s, path, 1 );
    if ( rc != 0 ) { r->status = (uint32_t)rc; return 0; }
    if ( r->spare == 1 && slen( s->wshort ) > 63 ) { r->status = E_NOPATH; return 0; }
    scopy( s->cwd, s->wlong, (int)sizeof( s->cwd ) );
    scopy( s->cwd83, s->wshort, (int)sizeof( s->cwd83 ) );
    r->status = 0;
    return 0;
}

/* GETCWD: the current directory into path - the long form, or with
   NR_SPARE 1 the 8.3 one.  No server traffic: CD worked both out. */
static int do_getcwd( redir_req *r )
{
    int drive = (int)r->drive;
    session *s;

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) {
        r->status = E_GENERAL; return 0;
    }
    s = g_sess[drive];
    scopy( r->path, ( r->spare == 1 ) ? s->cwd83 : s->cwd, (int)sizeof( r->path ) );
    r->status = 0;
    return 0;
}

/* CANON: a path as truename gives it, from the share's root and with no
   leading backslash: NR_SPARE 1 the long form, 0 the 8.3 one.  As MS-DOS
   6.22 spells it (OPENCR2): a name that ends in "\" keeps it - "K:\DOS\"
   - and a wildcard is its 8.3 pattern, "????????.DAT" for "*.DAT" (walk);
   a ".." above the root, or a wildcard before the last name, is 3.  Until
   2026-12-01 the "\" went, the "*" stayed, and ".." stopped at the root. */
static int do_canon( redir_req *r )
{
    int drive = (int)r->drive, rc, trail, n;
    session *s;
    char path[260];

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) {
        r->status = E_GENERAL; return 0;
    }
    s = g_sess[drive];
    if ( fullpath( s, r->path, path, (int)sizeof( path ), &trail ) != 0 || wild_inside( path ) ) {
        r->status = E_NOPATH; return 0;
    }
    rc = walk( s, path, 0 );
    if ( rc != 0 ) { r->status = (uint32_t)rc; return 0; }
    scopy( r->path, ( r->spare == 1 ) ? s->wlong : s->wshort, (int)sizeof( r->path ) );
    n = slen( r->path );
    if ( trail && n > 0 && n + 1 < (int)sizeof( r->path ) ) {
        r->path[n] = '\\';
        r->path[n + 1] = 0;
    }
    r->status = 0;
    return 0;
}

/* INFO: the share's size, in the server's own units (REDIR.H) */
static int do_info( redir_req *r )
{
    int drive = (int)r->drive;
    session *s;
    smb_fs_size fs;

    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) {
        r->status = E_GENERAL; return 0;
    }
    s = g_sess[drive];
    if ( sess_fs_size( s, &fs ) != 0 || fs.sec_per_unit == 0 || fs.bytes_per_sec == 0 ) {
        r->status = E_GENERAL; return 0;
    }
    r->size_lo = fs.total_lo;
    r->size_hi = fs.total_hi;
    r->pos_lo  = fs.free_lo;
    r->pos_hi  = fs.free_hi;
    r->count   = fs.sec_per_unit;
    r->result  = fs.bytes_per_sec;
    r->status  = 0;
    return 0;
}

/* the slot is free, with nothing sent: what was kept for it goes */
static void slot_free( session *sess, int slot )
{
    lk_drop_slot( sess, slot, 0 );
    if ( g_run.sess == sess && g_run.slot == slot ) g_run.sess = (session *)0;
    pg_drop( sess, slot );
    opl_set( sess, slot, OPL_NONE );
    sess->open[slot].held = 0;
    sess->open[slot].lost = 0;
    sess->open[slot].did = 0;
    sess->open[slot].used = 0;
}

/* an open file closed: its locks go first (LCK), and its gathered write
   (OPLOCKS), then its handle at the server - one from before a reconnect
   went with the old connection - and the slot is free.  1 if what was
   kept for it was lost (opl_lose), before or now. */
static int slot_close( session *s, int slot, uint32_t time_date )
{
    int lost;

    lk_drop_slot( s, slot, 1 );
    if ( g_run.sess == s && g_run.slot == slot ) (void)run_flush();
    lost = s->open[slot].lost;
    pg_drop( s, slot );                     /* (a break while the CLOSE goes */
    opl_set( s, slot, OPL_NONE );           /* finds no oplock here) */
    if ( s->open[slot].gen == s->nc->gen && !conn_broken( s->nc ) ) {
        sess_close( s, &s->open[slot].fh, time_date );
    }
    slot_free( s, slot );
    return lost;
}

/* CLOSE: a close is held for the next open of the file (OPLOCKS,
   opl_hold), or sent.  59 for an open whose kept writes or locks were
   lost; the handle is closed all the same. */
static int do_close( redir_req *r )
{
    int drive = (int)r->drive, slot = (int)r->handle - 1;
    session *s;

    r->status = 0;
    if ( drive < 0 || drive >= NET_DRIVES || g_sess[drive] == (session *)0 ) return 0;
    s = g_sess[drive];
    if ( slot < 0 || slot >= NET_OPEN_MAX || !slot_ok( s, slot ) ) return 0;
    if ( opl_hold( s, slot, r->time_date ) ) return 0;
    if ( slot_close( s, slot, r->time_date ) ) r->status = E_NETERR;
    return 0;
}

/* -------------------------------------------------------------------
   A WINDOWS BOX THAT HAS ENDED LEAVES NOTHING AT THE SERVER (LK53,
   2026-12-21; AFTER-REVIEW 53 Q8).  A box ended by its Settings'
   Terminate, or one that crashed, runs no 4Ch, so neither its closes
   nor 111Dh came here: its files stayed open at the server and their
   locks held, against every other program and machine, until Windows
   ended (nd_park).  (Ctrl+Alt+Del's "close this application" ends the
   box through DOS, which closes them.)  WfW's VREDIR closes them at
   once (measured, LK53.TXT).  PMDOS.386 now says when a box
   has ended (REDIR_VMEND, the owner's high word naming it, as RMDOS's
   n2_owner fills it in), and what it left goes as a program's end and
   its closes let it go: every lock its programs hold, at the server,
   then every file it opened, closed there.  Nothing of another box, or
   of the kernel's own, is touched.  RMDOS's file table keeps the box's
   entries until Windows ends, and no program reaches them, so the slots
   freed here are never named again.
   ------------------------------------------------------------------- */
static void vm_ended( uint32_t owner )
{
    uint32_t machine = owner_machine( owner );
    int i, drive, slot;

    if ( ( machine & 0x7FFF0000UL ) == 0 ) return;         /* names no box */
    for ( i = 0; i < NET_LOCKS && g_nlock != 0; i++ ) {
        if ( g_lock[i].used && owner_machine( g_lock[i].owner ) == machine ) lk_let_go( &g_lock[i] );
    }
    for ( drive = 0; drive < NET_DRIVES; drive++ ) {
        session *s = g_sess[drive];
        if ( s == (session *)0 ) continue;
        for ( slot = 0; slot < NET_OPEN_MAX; slot++ ) {
            if ( s->open[slot].used && s->open[slot].machine == machine ) (void)slot_close( s, slot, 0 );
        }
    }
}

/* =================================================================== */
/* the driver entries                                                   */
/* =================================================================== */

/* does a switch's name end here? */
static int sw_end( char ch )
{
    return ch == 0 || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '/';
}

/* "SMBFS: /X is not an SMBFS.SYS switch", as TCPIP.SYS names one */
static void say_switch( const char *p )
{
    char text[80];
    int i;

    scopy( text, "SMBFS: ", (int)sizeof( text ) );
    i = slen( text );
    do {
        text[i++] = *p++;
    } while ( !sw_end( *p ) && i < 40 );
    text[i] = 0;
    scopy( text + i, " is not an SMBFS.SYS switch\r\n", (int)sizeof( text ) - i );
    nds_print( text );
}

/* the DEVICE= line's switches, after the driver's own name: /NOOPLOCK.
   Any other is named, as TCPIP.SYS names one it does not know, and the
   driver loads all the same. */
static void parse_line( const char *line )
{
    static const char nooplock[] = "NOOPLOCK";
    const char *p = line;

    if ( p == (const char *)0 ) return;
    while ( *p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' ) p++;
    for ( ; *p && *p != '\r' && *p != '\n'; p++ ) {
        int n = 0;
        if ( *p != '/' ) continue;
        while ( nooplock[n] && upper( p[1 + n] ) == nooplock[n] ) n++;
        if ( nooplock[n] == 0 && sw_end( p[1 + n] ) ) {
            g_nooplock = 1;
            p += n;
            continue;
        }
        say_switch( p );
    }
}

int __cdecl nd_init( const char *line )
{
    int i;
    if ( !nds_pmneeds( SMBFS_NEEDS_PMDOS, "SMBFS" ) ) return (int)NDI_QUIET;
    parse_line( line );
    for ( i = 0; i < NET_DRIVES; i++ ) g_sess[i] = (session *)0;
    nds_print( "SMBFS: SMB2/3 + SMB1 network redirector ready.\r\n" );
    return 0;
}

void __cdecl nd_halt( void )
{
}

int __cdecl nd_irq( uint32_t line )
{
    (void)line;
    return 0;
}

void __cdecl nd_tick( void )
{
}

static int redir_run( unsigned int op, redir_req *r );

/* A REQUEST ON A DRIVE WHOSE CONNECTION HAS GONE is run on a new one.
   sess_ready makes it again before the request when an earlier one found
   it broken; when it breaks under this request - the server ended it
   while the drive sat idle, which Windows does after 15 minutes - it is
   made again and the request run once more from a copy of how it came. */
static redir_req g_rreq;                   /* the request as it came, for the rerun */

/* A REQUEST THAT FAILED BECAUSE THE SERVER IS GONE SAYS SO.  It was
   answered as the name's fault: on a connection that was down and could
   not be made again, an open or 4300h looked for the name (lookup), found
   no listing, and said "path not found" (3) - a program was told the file
   was not there when no server had been asked.  A request that went to
   the server and failed while the connection is down is answered
   E_NETBUSY, as Microsoft's redirector answers it.  What failed before
   the server was asked (a bad name, no free handle) keeps its answer, and
   so does a listing that broke off part way (E_NOTREADY, do_findfirst) */
static void net_gone( session *s, redir_req *r )
{
    if ( r->status != 0 && r->status != E_NOTREADY && g_asked != 0 && conn_broken( s->nc ) )
        r->status = E_NETBUSY;
}

static int redir_go( unsigned int op, redir_req *r );

/* every call: the servers' breaks first, while oplocks are held (OPLOCKS:
   opl_work) and the drivers are not parked (g_parked), and no ND_POLL
   while it runs */
static int redir_dispatch( unsigned int op, redir_req *r )
{
    int rc;

    g_busy++;
    if ( !g_parked && opl_due() ) opl_work();
    rc = redir_go( op, r );
    g_busy--;
    return rc;
}

static int redir_go( unsigned int op, redir_req *r )
{
    session *s = (session *)0;
    int rc;

    /* REDIR_UNC only reads what the session keeps: no server is asked;
       REDIR_ENDED and REDIR_VMEND name no drive, and each lock or file they
       let go is on its own */
    if ( op != REDIR_MOUNT && op != REDIR_UMOUNT && op != REDIR_PWL && op != REDIR_UNC &&
         op != REDIR_ENDED && op != REDIR_VMEND && r->drive < NET_DRIVES )
        s = g_sess[r->drive];
    if ( s == (session *)0 ) return redir_run( op, r );
    if ( sess_ready( s ) != 0 ) {               /* the server is not there: the
                                                   answer says so, once */
        g_asked = 0;
        rc = redir_run( op, r );
        if ( g_sess[r->drive] == s ) net_gone( s, r );
        return rc;
    }
    memcpy( &g_rreq, r, sizeof( g_rreq ) );
    g_asked = 0;
    s->nc->outwaited = 0;
    rc = redir_run( op, r );
    /* (not a request that outwaited a held answer: the server, still
       there, has it in hand - sess_long) */
    if ( g_sess[r->drive] == s && conn_lost( s->nc ) && !s->nc->outwaited && conn_revive( s ) == 0 ) {
        memcpy( r, &g_rreq, sizeof( *r ) );
        g_asked = 0;
        rc = redir_run( op, r );
    }
    if ( g_sess[r->drive] == s ) net_gone( s, r );
    return rc;
}

static int redir_run( unsigned int op, redir_req *r )
{
    /* every string the caller filled ends inside its field */
    r->path[sizeof( r->path ) - 1] = 0;
    r->pattern[sizeof( r->pattern ) - 1] = 0;
    r->server[sizeof( r->server ) - 1] = 0;
    r->share[sizeof( r->share ) - 1] = 0;
    r->user[sizeof( r->user ) - 1] = 0;
    r->pass[sizeof( r->pass ) - 1] = 0;
    r->domain[sizeof( r->domain ) - 1] = 0;

    switch ( op ) {
    case REDIR_MOUNT:     return do_mount( r );
    case REDIR_UMOUNT:    return do_umount( r );
    case REDIR_FINDFIRST: return do_findfirst( r );
    case REDIR_FINDNEXT:  return do_findnext( r );
    case REDIR_OPEN:      return do_open( r );
    case REDIR_READ:      return do_read( r );
    case REDIR_WRITE:     return do_write( r );
    case REDIR_CLOSE:     return do_close( r );
    case REDIR_DELETE:
    case REDIR_MKDIR:
    case REDIR_RMDIR:     return do_pathop( r, (int)op );
    case REDIR_RENAME:    return do_rename( r );
    case REDIR_INFO:      return do_info( r );
    case REDIR_ISDIR:     return do_isdir( r );
    case REDIR_GETATTR:   return do_getattr( r );
    case REDIR_SETATTR:   return do_setattr( r );
    case REDIR_UNC:       return do_unc( r );
    case REDIR_CHDIR:     return do_chdir( r );
    case REDIR_GETCWD:    return do_getcwd( r );
    case REDIR_CANON:     return do_canon( r );
    case REDIR_LOCK:      return do_lock( r );
    case REDIR_ENDED:                           /* a box's program (RMDOS) */
        lk_drop_owner( r->owner );
        r->status = 0;
        return 0;
    case REDIR_VMEND:                           /* a box (PMDOS.386) */
        vm_ended( r->owner );
        r->status = 0;
        return 0;
    case REDIR_COMMIT:    return do_commit( r );    /* OPLOCKS */
    case REDIR_PWL:
        /* the block is the program's, checked by the kernel to be its own
           and this long; the answer goes in it */
        if ( r->count < sizeof( pwl_req ) || r->bufptr == 0 ) return ERR_BADLEN;
        pwl_call( (pwl_req *)r->bufptr );
        r->status = 0;
        return 0;
    default:              return ERR_FUNC;
    }
}

/* =================================================================== */
/* the resumable path - one op at a time on the worker fibre            */
/*                                                                      */
/* The native kernel calls nd_call with a plain op and it runs to the   */
/* end here, as it always has.  The WfW bridge cannot wait in a window, */
/* so it ORs REDIR_RESUME into the op and polls: the first call copies   */
/* the request aside and starts the op on the worker fibre; the fibre    */
/* runs until a socket wait has no data, where dsock_idle() yields it;   */
/* nd_call answers REDIR_PENDING, the bridge lets Windows run (the tick  */
/* and the card interrupt advance the parked stack), and the next call   */
/* resumes the fibre.  When the op finishes, its result is copied back.  */
/* =================================================================== */
#define WS_IDLE 0
#define WS_RUN  1

static int      g_wstate = WS_IDLE;
static int      g_wdone;                   /* the op finished this slice */
static int      g_wlive;                   /* the fibre has been bootstrapped */
static int      g_wrc;                      /* redir_dispatch's return, for nd_call */
static redir_req g_wreq;                   /* the op's own copy, stable across slices */
static uint32_t g_wstack[4096];            /* 16 KB worker stack (image carries it) */

void dsock_idle( void )
{
    if ( g_on_fiber ) fib_yield();
}

static void worker_main( void )
{
    for ( ;; ) {
        g_wrc = redir_dispatch( g_wreq.op, &g_wreq );
        g_wdone = 1;
        fib_yield();                       /* back to nd_call; it resets for the next op */
    }
}

int __cdecl nd_call( uint32_t fn, void *buf, uint32_t len, uint32_t *answer )
{
    redir_req *r = (redir_req *)buf;
    *answer = 0;
    /* A PROGRAM HAS ENDED (the kernel's ND_ENDED, NDTF_ENDS): what it left
       locked on a handle that stays open - its parent's - goes (LCK) */
    if ( fn == ND_ENDED ) {
        if ( len >= 4 ) lk_drop_owner( *(const uint32_t *)buf );
        return 0;
    }
    /* AN IDLE MOMENT (the kernel's ND_POLL, NDTF_POLL): the servers'
       breaks, an old gathered write, old held closes (OPLOCKS).  Not
       while a call of this driver runs, or an op of the bridge's waits on
       the fibre, nor while parked.  Its first coming says the kernel gives
       it: only then do opens ask for oplocks. */
    if ( fn == ND_POLL ) {
        g_polls = 1;
        if ( g_busy == 0 && !g_parked && g_wstate == WS_IDLE && opl_due() ) {
            g_busy++;
            opl_work();
            g_busy--;
        }
        return 0;
    }
    if ( len < sizeof( redir_req ) ) return ERR_BADLEN;

    if ( !( fn & REDIR_RESUME ) )
        return redir_dispatch( fn, r );     /* native: run to completion */

    g_parked = 0;                           /* the bridge's: it moves the network */

    if ( g_wstate == WS_IDLE ) {            /* the first slice of a new op */
        memcpy( &g_wreq, r, sizeof( g_wreq ) );
        g_wreq.op = fn & ~(uint32_t)REDIR_RESUME;
        g_wstate  = WS_RUN;
        g_wdone   = 0;
        g_on_fiber = 1;
        if ( !g_wlive ) {
            fib_init( (uint32_t)( g_wstack + sizeof( g_wstack ) / sizeof( g_wstack[0] ) ),
                      worker_main );
            g_wlive = 1;
        }
    }
    fib_enter();                            /* run until the worker yields */
    if ( g_wdone ) {
        memcpy( r, &g_wreq, sizeof( g_wreq ) );   /* bring the answer back */
        g_wstate = WS_IDLE;
        g_on_fiber = 0;
        return g_wrc;
    }
    r->status = REDIR_PENDING;              /* not finished; the bridge polls again */
    return 0;
}

/* =================================================================== */
/* the park                                                             */
/*                                                                      */
/* A MAPPED DRIVE OUTLIVES WINDOWS.  TCPIP.SYS keeps its sockets while  */
/* the kernel is parked, and the bridge (PMDOS.386, or RMDOS in         */
/* standard mode) uses these sessions meanwhile, so they are kept.      */
/* They were freed here until 2026-11-26, and every NET USE letter came */
/* back from Windows with no session behind it: "Invalid drive          */
/* specification" or "No files found" until NET USE was typed again.    */
/*                                                                      */
/* What a park can leave behind is put right on the way back:           */
/*   - an op the bridge started and Windows did not let finish.  Its    */
/*     fibre is dropped, and every connection is made again at its next */
/*     use, because the op may have left half a message in the stream; */
/*   - a file opened through the bridge and never closed: Windows ended */
/*     with it open.  Its slot is freed, and its connection made again, */
/*     which closes it at the server.  A file the kernel opened before  */
/*     the park (a batch file a shell is reading) is left alone.        */
/* A connection the server ended while Windows ran is found and made    */
/* again by the first request (redir_dispatch).                         */
/* =================================================================== */

static void conn_mark_broken( netconn *c )
{
    if ( c->proto == 1 ) c->u.c1.broken = 1;
    else                 c->u.c2.broken = 1;
}

void __cdecl nd_park( int back )
{
    int i, slot, abandoned;
    session *s;

    /* on the way down nothing may be sent: what is kept here went to the
       servers before (REDIR_COMMIT, NR_SPARE 1, the kernel's park_run);
       whatever is left is lost (OPLOCKS), and no break is looked for
       until the bridge calls or the kernel is back (g_parked) */
    if ( !back ) { opl_park( 0 ); g_parked = 1; return; }
    g_parked = 0;
    abandoned = ( g_wstate != WS_IDLE );
    g_wstate = WS_IDLE;
    g_on_fiber = 0;                         /* a native call must not yield */
    g_wlive = 0;                            /* the next resumable op starts a new fibre */
    g_busy = 0;                             /* (an abandoned op's) */
    for ( i = 0; i < NET_DRIVES; i++ ) {
        s = g_sess[i];
        if ( s == (session *)0 ) continue;
        if ( abandoned ) conn_mark_broken( s->nc );
        for ( slot = 0; slot < NET_OPEN_MAX; slot++ ) {
            if ( s->open[slot].used && s->open[slot].bridged ) {
                slot_free( s, slot );           /* and its locks (LCK) */
                conn_mark_broken( s->nc );
            }
        }
    }
}

/* =================================================================== */
/* the driver table - NDSTART.ASM names it                              */
/* =================================================================== */

const ND_TABLE nd_table = {
    NDT_SIGVAL, NDT_VERSION, NDTF_REDIR | NDTF_ENDS | NDTF_POLL,   /* ND_ENDED: LCK;
                                                                      ND_POLL: OPLOCKS */
    { 'S', 'M', 'B', 'F', 'S', ' ', ' ', ' ' },
    ndv_init, ndv_park, ndv_halt, ndv_call
};
