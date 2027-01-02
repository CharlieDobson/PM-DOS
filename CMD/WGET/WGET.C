/*
 * WGET.C - WGET.EXE, fetch a URL over HTTP or HTTPS
 *
 *   WGET url [/O:file] [/CA:file] [/K] [/V]
 *     url      http://host[:port]/path  or  https://host[:port]/path
 *     /O:file  write the body to a file; without it the body goes to
 *              the screen (so a page can be read or redirected)
 *     /CA:file use this CA bundle instead of CACERT.BND
 *     /K       connect without checking the server's certificate
 *     /V       say whether the certificate was verified
 *
 * HTTP/1.0 with Connection: close, so the body is everything up to the
 * close - no chunked decoding needed.  HTTPS is the same request and
 * reply carried over TLS (CMD\NET\TLS, the NSTLS port); built in only
 * when WITH_TLS is defined and the TLS library is linked.
 *
 * For HTTPS the server's certificate is checked against a trust bundle
 * of root CAs (concatenated DER) - CACERT.BND, looked up with /CA:,
 * then the CACERT environment variable, then the current directory,
 * then each PATH entry.  The chain, the host name and the dates all
 * have to check out or the fetch stops; /K turns the check off, and
 * with no bundle found it connects but warns the certificate is
 * unchecked.
 *
 * Built over CMD\NET\SOCKLIB.C, behind CMD\NET\NETSTART.ASM.
 */
#include "socklib.h"
#ifdef WITH_TLS
#include "tlsglue.h"
#include <stdlib.h>
#endif

#define RBUF 4096

typedef struct {
    int     handle;             /* the socket */
    int     https;
    void   *tls;                /* the TLS connection, when https */
    uint8_t buf[RBUF];
    int     pos, len;
    int     eof;
} CONN;

#ifdef WITH_TLS
/* the trust bundle read off the disk, and what tls_open is told to do
   with it - set by dos_entry, read inside conn_open.
   THE BUNDLE HAS A BLOCK OF ITS OWN SIZE (2027-01-02).  It was read
   into 40K of the program: CACERT.BND was 27K then and is some 250K
   now, every root trusted for web sites.  The block comes from the
   heap the TLS code uses (PMCLIB), so a fetch over plain http takes no
   memory for it.  CA_ROOM is the most that is used, as TCPIP.SYS's
   CA_MOST; of a bigger file the certificates that fit whole are used,
   and that is said.  With no memory for the block nothing is fetched:
   the server would go unchecked.  The handshake then takes TLS_NEEDS
   of the same heap, what TCPIP.SYS counts a connection as; when that
   is not there WGET says so, where it used to say it could not
   connect. */
#define CA_ROOM   0x80000
#define READ_STEP 0x4000
#define TLS_NEEDS 0x32000
static uint8_t              *ca_bundle  = NULL;
static int                    ca_cut     = 0;      /* the file is bigger than CA_ROOM */
static int                    ca_short   = 0;      /* no memory for the file, or for the handshake */
static const uint8_t        *g_ca       = NULL;
static int                    g_calen    = 0;
static int                    g_insecure = 0;
static int                    g_outcome  = TLSV_UNVERIFIED;

/* Read a trust bundle into ca_bundle, a block of the file's size and of
   CA_ROOM at most; the byte count, or 0 if the file will not open, will
   not read, or has no memory (ca_short).  READ_STEP at a call: the old
   code asked for the whole file at once and took the count from AX, so
   a file past 64K was counted short. */
static int read_bundle( const char *path )
{
    REGS regs;
    int  handle, total = 0, got, want, size;

    sl_memzero( &regs, sizeof( regs ) );
    regs.eax = 0x3D00;                  /* open existing, read only */
    regs.edx = (uint32_t)path;
    int21( &regs );
    if ( CF( regs ) ) return 0;
    handle = (int)( regs.eax & 0xFFFF );

    sl_memzero( &regs, sizeof( regs ) );
    regs.eax = 0x4202;                  /* to the end: the size, in EAX */
    regs.ebx = (uint32_t)handle;
    int21( &regs );
    size = CF( regs ) ? 0 : (int)regs.eax;
    sl_memzero( &regs, sizeof( regs ) );
    regs.eax = 0x4200;                  /* and back to the start */
    regs.ebx = (uint32_t)handle;
    int21( &regs );
    if ( CF( regs ) || size < 0 ) size = 0;

    ca_cut = 0;
    if ( size > CA_ROOM ) {
        size = CA_ROOM;
        ca_cut = 1;
    }
    if ( ca_bundle ) {                  /* an earlier file that would not read */
        free( ca_bundle );
        ca_bundle = NULL;
    }
    if ( size > 0 ) {
        ca_bundle = (uint8_t *)malloc( (size_t)size );
        if ( ca_bundle == NULL ) {
            ca_short = 1;
            size = 0;
        }
    }

    while ( total < size ) {
        want = size - total;
        if ( want > READ_STEP ) want = READ_STEP;
        sl_memzero( &regs, sizeof( regs ) );
        regs.eax = 0x3F00;
        regs.ebx = (uint32_t)handle;
        regs.ecx = (uint32_t)want;
        regs.edx = (uint32_t)( ca_bundle + total );
        int21( &regs );
        if ( CF( regs ) ) break;
        got = (int)( regs.eax & 0xFFFF );
        if ( got <= 0 ) break;
        total += got;
    }

    sl_memzero( &regs, sizeof( regs ) );
    regs.eax = 0x3E00;                  /* close */
    regs.ebx = (uint32_t)handle;
    int21( &regs );

    if ( total != size || total == 0 ) {    /* not the whole of the bundle: none of it */
        if ( ca_bundle ) {
            free( ca_bundle );
            ca_bundle = NULL;
        }
        ca_cut = 0;
        return 0;
    }
    return total;
}

/* find and load the CA bundle: /CA:file, then CACERT, then the current
   directory, then each PATH entry; the byte count, or 0 if none found */
static int load_ca( const char *cafile )
{
    const char  *path;
    char         trial[160];
    int          got;
    unsigned int seg, end;

    if ( cafile && cafile[0] ) return read_bundle( cafile );

    path = sl_getenv( "CACERT" );
    if ( path && path[0] ) {
        got = read_bundle( path );
        if ( got > 0 || ca_short ) return got;
    }

    got = read_bundle( "CACERT.BND" );
    if ( got > 0 || ca_short ) return got;

    path = sl_getenv( "PATH" );
    while ( path && *path ) {
        for ( seg = 0; path[seg] && path[seg] != ';'; seg++ ) {
        }
        if ( seg > 0 && seg < sizeof( trial ) - 12 ) {
            sl_memcpy( trial, path, seg );
            end = seg;
            if ( trial[end - 1] != '\\' && trial[end - 1] != ':' ) trial[end++] = '\\';
            sl_strcpy( trial + end, "CACERT.BND", sizeof( trial ) - end );
            got = read_bundle( trial );
            if ( got > 0 || ca_short ) return got;
        }
        path += seg;
        if ( *path == ';' ) path++;
    }
    return 0;
}

/* the X509_ERR_* a failed certificate check leaves, in words */
static const char *verr_text( int code )
{
    switch ( code ) {
    case -6: return "the name does not match the certificate";              /* HOST    */
    case -5: return "the certificate is expired or not yet valid";          /* EXPIRED */
    case -4: return "the certificate is not trusted (no path to a root in the bundle)"; /* SIG */
    case -3: return "the certificate is too large";                         /* TOOBIG  */
    case -2: return "the certificate uses an unsupported key or signature"; /* NOTRSA  */
    default: return "the certificate could not be parsed";                  /* PARSE   */
    }
}
#endif /* WITH_TLS */

/* ---- the transport: TCP, or TLS over it ---- */

static int conn_raw_recv( CONN *c, void *buf, unsigned int max )
{
#ifdef WITH_TLS
    if ( c->https ) return tls_recv( c->tls, buf, max );
#endif
    return sl_recvwait( c->handle, buf, max, 1500 );
}

static int conn_send( CONN *c, const void *data, unsigned int len )
{
#ifdef WITH_TLS
    if ( c->https ) return tls_send( c->tls, data, len );
#endif
    return sl_send( c->handle, data, len, 1500 );
}

static int conn_open( CONN *c, const char *host, uint32_t ip, uint16_t port, int https )
{
    c->pos = c->len = c->eof = 0;
    c->https = https;
    c->tls = NULL;
    c->handle = sl_open( SOCK_STREAM );
    if ( c->handle == 0 ) return 0;
    if ( !sl_connect( c->handle, ip, port, 1500 ) ) return 0;
#ifdef WITH_TLS
    if ( https ) {
        c->tls = tls_open( c->handle, host, g_ca, g_calen, g_insecure, &g_outcome );
        return c->tls != NULL;
    }
#else
    if ( https ) return 0;
#endif
    (void)host;
    return 1;
}

static void conn_close( CONN *c )
{
#ifdef WITH_TLS
    if ( c->tls ) tls_close( c->tls );
#endif
    if ( c->handle ) sl_sclose( c->handle );
}

static int conn_fill( CONN *c )
{
    if ( c->pos < c->len ) return 1;
    if ( c->eof ) return 0;
    c->len = conn_raw_recv( c, c->buf, RBUF );
    c->pos = 0;
    if ( c->len <= 0 ) { c->eof = 1; c->len = 0; return 0; }
    return 1;
}

static int conn_getc( CONN *c )
{
    if ( !conn_fill( c ) ) return -1;
    return c->buf[c->pos++];
}

/* ---- the URL ---- */

static int parse_url( const char *url, int *https, char *host, unsigned int hostmax, uint16_t *port, char *path, unsigned int pathmax )
{
    const char *p = url;
    unsigned int i;

    *https = 0;
    *port = 80;
    if ( sl_strlen( url ) >= 8 && url[0] == 'h' && url[1] == 't' && url[2] == 't' && url[3] == 'p' ) {
        if ( url[4] == 's' && url[5] == ':' ) { *https = 1; *port = 443; p = url + 8; }
        else if ( url[4] == ':' ) { p = url + 7; }
    }
    /* host */
    i = 0;
    while ( *p && *p != ':' && *p != '/' && i + 1 < hostmax ) host[i++] = *p++;
    host[i] = 0;
    if ( i == 0 ) return 0;
    if ( *p == ':' ) { p++; *port = (uint16_t)sl_atou( p ); while ( *p >= '0' && *p <= '9' ) p++; }
    /* path */
    if ( *p != '/' ) { path[0] = '/'; path[1] = 0; }
    else { for ( i = 0; *p && i + 1 < pathmax; i++ ) path[i] = *p++; path[i] = 0; }
    return 1;
}

/* ---- the fetch ---- */

static uint8_t body[RBUF];
static char    line[1024];
static char    host[256], path[1024], req[1400];

void __cdecl dos_entry( void )
{
    char   **argv;
    int      argc, i, https, status = 0, n;
    const char *url = NULL, *outfile = NULL;
    uint16_t port;
    uint32_t ip, total = 0;
    CONN     conn;
    REGS     regs;
    int      outhandle = 1;     /* stdout by default */
#ifdef WITH_TLS
    int      insecure = 0, verbose = 0;
    const char *cafile = NULL;
#endif

    argc = sl_args( &argv );
    for ( i = 0; i < argc; i++ ) {
        char c0 = argv[i][0], c1 = argv[i][1];
        if ( ( c0 == '/' || c0 == '-' ) && ( c1 == 'O' || c1 == 'o' ) && argv[i][2] == ':' ) {
            outfile = argv[i] + 3;
#ifdef WITH_TLS
        } else if ( ( c0 == '/' || c0 == '-' ) && ( c1 == 'C' || c1 == 'c' ) &&
                    ( argv[i][2] == 'A' || argv[i][2] == 'a' ) && argv[i][3] == ':' ) {
            cafile = argv[i] + 4;
        } else if ( ( c0 == '/' || c0 == '-' ) && ( c1 == 'K' || c1 == 'k' ) && argv[i][2] == 0 ) {
            insecure = 1;
        } else if ( ( c0 == '/' || c0 == '-' ) && ( c1 == 'V' || c1 == 'v' ) && argv[i][2] == 0 ) {
            verbose = 1;
#endif
        } else if ( c0 == '/' && c1 == '?' ) {
            sl_puts( "WGET url [/O:file] [/CA:file] [/K] [/V]\r\n" );
            sl_puts( "  Fetch a URL over HTTP or HTTPS.  Without /O the body goes to the screen.\r\n" );
            sl_puts( "  /CA:file  a CA bundle to trust instead of CACERT.BND\r\n" );
            sl_puts( "  /K        do not check the server's certificate\r\n" );
            sl_puts( "  /V        say whether the certificate was verified\r\n" );
            sl_flush();
            return;
        } else if ( url == NULL ) {
            url = argv[i];
        }
    }
    if ( url == NULL ) { sl_puts( "usage: WGET url [/O:file] [/CA:file] [/K] [/V]\r\n" ); sl_flush(); return; }

    if ( !parse_url( url, &https, host, sizeof( host ), &port, path, sizeof( path ) ) ) {
        sl_puts( "WGET: bad URL\r\n" ); sl_flush(); return;
    }
#ifndef WITH_TLS
    if ( https ) { sl_puts( "WGET: this build has no HTTPS (TLS was not linked).\r\n" ); sl_flush(); return; }
#endif

    if ( !sl_up( 800 ) ) { sl_puts( "WGET: the network is not up.\r\n" ); sl_flush(); return; }
    ip = sl_resolve( host, 600 );
    if ( ip == 0 ) { sl_puts( "WGET: cannot find " ); sl_puts( host ); sl_puts( "\r\n" ); sl_flush(); return; }

#ifdef WITH_TLS
    if ( https ) {
        g_insecure = insecure;
        g_ca = NULL;
        g_calen = 0;
        if ( !insecure ) {
            g_calen = load_ca( cafile );
            if ( g_calen > 0 ) g_ca = ca_bundle;
            if ( ca_cut ) {
                sl_puts( "WGET: the CA bundle is larger than 512K; the certificates past 512K are not used.\r\n" );
                sl_flush();
            }
        }
        if ( !ca_short ) {
            void *probe = malloc( TLS_NEEDS );

            if ( probe == NULL ) ca_short = 1;
            free( probe );
        }
        if ( ca_short ) {
            sl_puts( "WGET: not enough memory for an https:// address.\r\n" );
            sl_flush();
            return;
        }
    }
#endif

    if ( !conn_open( &conn, host, ip, port, https ) ) {
#ifdef WITH_TLS
        if ( https && g_outcome == TLSV_BADCERT ) {
            sl_puts( "WGET: refused " ); sl_puts( host );
            sl_puts( " - " ); sl_puts( verr_text( tls_verify_reason() ) );
            sl_puts( "\r\n       use /K to connect without checking the certificate.\r\n" );
        } else
#endif
        { sl_puts( "WGET: could not connect to " ); sl_puts( host ); sl_puts( "\r\n" ); }
        conn_close( &conn ); sl_flush(); return;
    }

#ifdef WITH_TLS
    if ( https ) {
        if ( g_outcome == TLSV_VERIFIED ) {
            if ( verbose ) { sl_puts( "WGET: certificate verified for " ); sl_puts( host ); sl_puts( "\r\n" ); sl_flush(); }
        } else if ( insecure ) {
            if ( verbose ) { sl_puts( "WGET: certificate not checked (/K)\r\n" ); sl_flush(); }
        } else {
            /* no bundle found: warn on handle 2 so a piped body stays clean */
            static const char warn[] =
                "WGET: no CA bundle (CACERT.BND) found - the certificate was NOT checked.\r\n";
            sl_memzero( &regs, sizeof( regs ) );
            regs.eax = 0x4000;
            regs.ebx = 2;
            regs.ecx = (uint32_t)( sizeof( warn ) - 1 );
            regs.edx = (uint32_t)warn;
            int21( &regs );
        }
    }
#endif

    /* the request */
    {
        char *w = req;
        const char *s;
        for ( s = "GET "; *s; ) *w++ = *s++;
        for ( s = path; *s; ) *w++ = *s++;
        for ( s = " HTTP/1.0\r\nHost: "; *s; ) *w++ = *s++;
        for ( s = host; *s; ) *w++ = *s++;
        for ( s = "\r\nUser-Agent: PM-DOS/WGET\r\nConnection: close\r\n\r\n"; *s; ) *w++ = *s++;
        conn_send( &conn, req, (unsigned int)( w - req ) );
    }

    /* the status line */
    n = 0;
    for ( ;; ) {
        int ch = conn_getc( &conn );
        if ( ch < 0 ) break;
        if ( ch == '\n' ) break;
        if ( ch != '\r' && n < (int)sizeof( line ) - 1 ) line[n++] = (char)ch;
    }
    line[n] = 0;
    /* "HTTP/1.x NNN ..." */
    {
        char *p = line;
        while ( *p && *p != ' ' ) p++;
        while ( *p == ' ' ) p++;
        status = (int)sl_atou( p );
    }

    /* the rest of the headers, to the blank line */
    for ( ;; ) {
        n = 0;
        for ( ;; ) {
            int ch = conn_getc( &conn );
            if ( ch < 0 ) break;
            if ( ch == '\n' ) break;
            if ( ch != '\r' && n < (int)sizeof( line ) - 1 ) line[n++] = (char)ch;
        }
        line[n] = 0;
        if ( n == 0 ) break;            /* the blank line: body follows */
        if ( conn.eof && conn.pos >= conn.len ) break;
    }

    /* open the output file if asked */
    if ( outfile ) {
        sl_memzero( &regs, sizeof( regs ) );
        regs.eax = 0x3C00;
        regs.ecx = 0;
        regs.edx = (uint32_t)outfile;
        int21( &regs );
        if ( CF( regs ) ) { sl_puts( "WGET: cannot create " ); sl_puts( outfile ); sl_puts( "\r\n" ); conn_close( &conn ); sl_flush(); return; }
        outhandle = (int)regs.eax;
    }

    /* the body, streamed to the output */
    for ( ;; ) {
        int got;
        if ( conn.pos < conn.len ) {
            got = conn.len - conn.pos;
            sl_memcpy( body, conn.buf + conn.pos, (unsigned int)got );
            conn.pos = conn.len;
        } else {
            got = conn_raw_recv( &conn, body, RBUF );
            if ( got <= 0 ) break;
        }
        total += got;
        sl_memzero( &regs, sizeof( regs ) );
        regs.eax = 0x4000;
        regs.ebx = outhandle;
        regs.ecx = (uint32_t)got;
        regs.edx = (uint32_t)body;
        int21( &regs );
    }

    conn_close( &conn );

    if ( outhandle != 1 ) {
        sl_memzero( &regs, sizeof( regs ) );
        regs.eax = 0x3E00;
        regs.ebx = outhandle;
        int21( &regs );
        sl_puts( "saved " ); sl_putu( total ); sl_puts( " bytes to " ); sl_puts( outfile );
        sl_puts( " (HTTP " ); sl_putu( (unsigned int)status ); sl_puts( ")\r\n" );
    }
    sl_flush();
}
