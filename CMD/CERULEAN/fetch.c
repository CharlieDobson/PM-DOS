/*
 * FETCH.C - the bytes behind an address (FETCH.H).
 *
 * A CONNECTION is a slot in "conns": free, or working for one fetch
 * (looking its site up, connecting, sending, reading the answer's
 * head, reading its body), or kept - open to a site with nothing to
 * do, for the next request to that site.  A fetch that is waiting is
 * given a kept connection to its site when there is one, else a free
 * slot, else the slot kept longest for some other site.
 *
 * WHAT A SERVER SENDS IS NOT TRUSTED.  The head of an answer may be
 * HEAD_MOST bytes and no more, a body BODY_MOST; every length a server
 * gives is only ever a count of bytes still wanted, never a size that
 * is allocated; a chunk's size line is sixty-three characters.
 *
 * One name is looked up at a time, because that is how the stack
 * works (NET.H); the addresses found are remembered for ten minutes.
 */
#include "fetch.h"
#include "net.h"
#include "url.h"
#include "cache.h"
#include "cookie.h"
#include "sys.h"
#include "flate.h"

#define AGENT           "Mozilla/5.0 (compatible; Cerulean/1.0; PM-DOS)"

#define BODY_MOST       0x2000000UL
#define HEAD_MOST       0x10000UL
#define INTERIM_MOST    8               /* "go on" heads in front of one answer */
#define PER_SITE        4
#define HOPS_MOST       10
#define T_LOOKUP        2000            /* hundredths of a second: a name */
#define T_CONNECT       9000            /* a connection - a secure one on a slow machine takes long */
#define T_QUIET         6000            /* nothing arriving */
#define T_KEPT          1500            /* a connection with nothing to do */
#define T_NAME          60000UL         /* an address found is believed this long */
#define NAMES           8

enum { CS_FREE, CS_LOOKUP, CS_CONNECT, CS_SEND, CS_HEAD, CS_BODY, CS_KEPT };
enum { FR_NONE, FR_LENGTH, FR_CHUNKED, FR_CLOSE };
enum { CH_SIZE, CH_DATA, CH_DATA_END, CH_TRAILER };

typedef struct {
    int          state;         /* CS_* */
    int          handle;        /* NET.H's, 0 when there is none */
    char         host[128];
    unsigned int port;
    int          secure;
    uint32_t     ip;
    FETCH       *fetch;
    uint32_t     since;         /* when something last happened */
    uint32_t     began;         /* when the connection was asked for */
    uint32_t     asked;         /* when the request began to go out */
    BUF          out;           /* the request */
    unsigned int sent;
    BUF          head;          /* the answer's head as it gathers */
    int          framing;       /* FR_*: how the body's end is known */
    unsigned int left;          /* bytes of the body, or of the chunk, still to come */
    int          chunk;         /* CH_* */
    char         line[64];      /* a chunk's size line */
    unsigned int line_len;
    int          keep;          /* the connection can be used again after this answer */
    int          reused;        /* it was used before: a failure before any answer is tried afresh */
    int          got_any;
    unsigned int extras;        /* "go on" heads before this answer, then bytes after its last chunk */
} CONN;

static CONN   conns[NET_CONNS];
/* HOW MANY SECURE CONNECTIONS THE NETWORK HOLDS AT ONCE is not known
   until one too many is asked for (PM-DOS's TCPIP.SYS keeps the memory
   for a fixed number, which may be one).  A secure connection that
   cannot be agreed while others are up is taken to be that one too
   many: the number is learned, and from then on fetches take turns. */
static int    secure_most = NET_CONNS;
/* ONE MORE SECURE CONNECTION IS OPENED ONLY WHEN IT IS LIKELY TO PAY.
   Agreeing a secure connection is arithmetic - a tenth of a second on
   a fast machine, seconds and more on a 486 - and what it buys is less
   time spent waiting for the network; the time the machine is at work
   deciphering, unpacking and laying the page out stays what it was.
   (At about a 486's pace, in QEMU, a page of ten parts took 20.7 s on
   one connection and 22.6 s on three: the parts were coming faster
   than the machine used them, and two connections more only added
   their arithmetic.  At full speed a page of twelve parts, each a
   second in coming, took 13.1 s on one connection and 5.4 s on four.)

   So three things are timed: how long the last secure connection took
   to be ready (secure_cost), how long an answer on one takes
   (secure_answer, an average that leans to the latest), and how long
   the program has had nothing to do but wait while a secure fetch
   stood in the line (secure_idle).  A fetch that waits for a site with
   connections at work gets another when
     - the wait with nothing to do has been as long as agreeing one
       takes: a busy machine never gets there, and an idle one loses at
       most that long; and
     - the line is long enough to be worth it: the connections at work
       would need more than twice that long for the fetches waiting.
   Nothing to do but wait is a pass of fetch_poll in which nothing
   came, went or ended, followed by the next pass within WAIT_STEP; a
   longer gap was the program at work elsewhere and counts for nothing.
   A site's first connection is always opened at once. */
#define WAIT_STEP       12      /* hundredths: two ticks of the clock */
static uint32_t secure_cost;    /* hundredths the last one took to be ready; 0 not known */
static uint32_t secure_answer;  /* hundredths an answer on one takes; 0 not known */
static uint32_t secure_idle;    /* hundredths waited, with a secure fetch in the line, since one was last opened */
static uint32_t poll_last;      /* when fetch_poll last ran */
static int      poll_moved;     /* something came, went or ended in this pass */
static CONN  *looking;          /* the connection whose name is being looked up */
static FETCH *fetches;
static int    net_ok;

static struct {
    char     host[128];
    uint32_t ip, when;
} names[NAMES];
static int names_next;

/* ------------------------------------------------------------------ */
/* small things                                                        */
/* ------------------------------------------------------------------ */
void (*fetch_seen)( const FETCH *fetch );

static void fetch_fail( FETCH *fetch, int error, int reason )
{
    buf_free( &fetch->raw );
    fetch->state = FS_FAILED;
    fetch->error = error;
    fetch->reason = reason;
    if ( fetch_seen != NULL ) {
        fetch_seen( fetch );
    }
}

/* the body as the caller gets it: a NUL after the bytes */
static void fetch_done( FETCH *fetch )
{
    if ( !buf_room( &fetch->body, 1 ) ) {
        fetch_fail( fetch, FE_MEMORY, 0 );
        return;
    }
    fetch->body.data[fetch->body.len] = 0;
    fetch->arrived = fetch->body.len;
    fetch->state = FS_DONE;
    if ( fetch_seen != NULL ) {
        fetch_seen( fetch );
    }
}

/* a connection with no fetch any more: kept open for the next one, or
   closed */
static void conn_release( CONN *conn, int keep )
{
    buf_free( &conn->out );
    buf_free( &conn->head );
    conn->fetch = NULL;
    conn->sent = 0;
    if ( looking == conn ) looking = NULL;
    if ( keep && conn->handle ) {
        conn->state = CS_KEPT;
        conn->since = net_clock();
        return;
    }
    if ( conn->handle ) net_close( conn->handle );
    conn->handle = 0;
    conn->state = CS_FREE;
}

/* a connection gone wrong.  The fetch fails with it - unless the
   connection was an old one that broke before a byte of the answer
   came, which only means the server had closed it: then the fetch
   goes back in the line, once. */
static void conn_fail( CONN *conn, int error, int reason )
{
    FETCH *fetch = conn->fetch;
    int    again = conn->reused && !conn->got_any;

    conn_release( conn, 0 );
    if ( fetch == NULL ) return;
    fetch->conn = NULL;
    if ( again && !fetch->retried && error == FE_NET ) {
        fetch->retried = 1;
        buf_free( &fetch->raw );
        fetch->state = FS_WAITING;
    } else {
        fetch_fail( fetch, error, reason );
    }
}

/* A secure connection could not be agreed.  1 when that was for want
   of room (others are up): the fetch is back in the line and waits
   its turn.  0: the failure is the fetch's. */
static int secure_wait( CONN *conn, int reason )
{
    FETCH *fetch = conn->fetch;
    int    i, others = 0;

    if ( !conn->secure || reason != NE_SECURE || fetch == NULL ) return 0;
    for ( i = 0; i < NET_CONNS; i++ ) {
        if ( &conns[i] != conn && conns[i].state != CS_FREE && conns[i].secure ) others++;
    }
    if ( others == 0 || others >= secure_most ) return 0;
    secure_most = others;
    conn_release( conn, 0 );
    fetch->conn = NULL;
    buf_free( &fetch->raw );
    fetch->state = FS_WAITING;
    return 1;
}

/* how many fetches that have not begun are for a site: "host_len"
   bytes of "host", the port, secure or not */
static unsigned int site_waiting( const char *host, unsigned int host_len, unsigned int port, int secure )
{
    const FETCH *fetch;
    URLPARTS     parts;
    unsigned int count = 0;

    for ( fetch = fetches; fetch != NULL; fetch = fetch->next ) {
        if ( fetch->state == FS_WAITING && ( url_scheme( fetch->url ) == US_HTTPS ) == ( secure != 0 ) &&
             url_split( fetch->url, &parts ) && parts.port == port && host_len == parts.host_len &&
             mem_cmp( host, parts.host, host_len ) == 0 ) {
            count++;
        }
    }
    return count;
}

/* 1 when a fetch that has not begun is for the site this connection
   is open to */
static int conn_wanted( const CONN *conn )
{
    return site_waiting( conn->host, str_len( conn->host ), conn->port, conn->secure ) > 0;
}

static int header_is( const char *name, unsigned int len, const char *word )
{
    return strn_ieq( name, len, word );
}

/* does a header's value have this word in its list ("gzip, chunked")? */
static int value_has( const char *value, const char *word )
{
    unsigned int len = str_len( word );

    while ( *value ) {
        const char *start;

        while ( *value == ' ' || *value == ',' || *value == '\t' ) value++;
        start = value;
        while ( *value && *value != ',' && *value != ' ' && *value != ';' && *value != '=' ) value++;
        if ( (unsigned int)( value - start ) == len && str_nicmp( start, word, len ) == 0 ) return 1;
        while ( *value && *value != ',' ) value++;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* the request                                                         */
/* ------------------------------------------------------------------ */
static void put_number( BUF *out, unsigned int value )
{
    char digits[12];

    buf_puts( out, fmt_dec( value, 0, digits ) );
}

/* Where the request comes from, as much as the site it goes to should
   learn: nothing when a secure page asks a plain site, only the site's
   name when the request goes to another site, and never the part of
   the address after a '#'. */
static void put_referer( BUF *out, const FETCH *fetch, const URLPARTS *to )
{
    URLPARTS from;

    if ( fetch->referer == NULL || !url_split( fetch->referer, &from ) ) return;
    if ( from.scheme == US_FILE || ( from.scheme == US_HTTPS && to->scheme != US_HTTPS ) ) return;
    buf_puts( out, "Referer: " );
    if ( from.host_len == to->host_len && str_nicmp( from.host, to->host, to->host_len ) == 0 ) {
        buf_put( out, fetch->referer, (unsigned int)( from.path - fetch->referer ) + from.request_len );
    } else {
        buf_put( out, fetch->referer, (unsigned int)( from.path - fetch->referer ) );
        buf_putc( out, '/' );
    }
    buf_puts( out, "\r\n" );
}

static void request_build( CONN *conn, FETCH *fetch, const URLPARTS *parts )
{
    BUF    *out = &conn->out;
    CENTRY *held = fetch->revalidate ? cache_find( fetch->url ) : NULL;

    buf_free( out );
    conn->sent = 0;
    buf_puts( out, fetch->post ? "POST " : "GET " );
    if ( parts->request_len ) buf_put( out, parts->path, parts->request_len );
    else buf_putc( out, '/' );
    buf_puts( out, " HTTP/1.1\r\nHost: " );
    buf_put( out, parts->host, parts->host_len );
    if ( parts->port != ( parts->scheme == US_HTTPS ? 443u : 80u ) ) {
        buf_putc( out, ':' );
        put_number( out, parts->port );
    }
    buf_puts( out, "\r\nUser-Agent: " AGENT "\r\nAccept: " );
    buf_puts( out, ( fetch->flags & FF_PAGE ) ? "text/html,application/xhtml+xml,*/*;q=0.8"
                   : ( fetch->flags & FF_STYLE ) ? "text/css,*/*;q=0.1"
                   : ( fetch->flags & FF_IMAGE ) ? "image/png,image/gif,image/jpeg,image/bmp,*/*;q=0.5" : "*/*" );
    buf_puts( out, "\r\nAccept-Encoding: gzip, deflate\r\nAccept-Language: en-US,en;q=0.8\r\n" );
    put_referer( out, fetch, parts );
    cookie_header( fetch->url, out );
    if ( held && held->etag ) {
        buf_puts( out, "If-None-Match: " );
        buf_puts( out, held->etag );
        buf_puts( out, "\r\n" );
    }
    if ( held && held->modified ) {
        buf_puts( out, "If-Modified-Since: " );
        buf_puts( out, held->modified );
        buf_puts( out, "\r\n" );
    }
    if ( fetch->flags & FF_RELOAD ) buf_puts( out, "Cache-Control: no-cache\r\nPragma: no-cache\r\n" );
    if ( fetch->post ) {
        buf_puts( out, "Content-Type: " );
        buf_puts( out, fetch->post_type );
        buf_puts( out, "\r\nContent-Length: " );
        put_number( out, fetch->post_len );
        buf_puts( out, "\r\n" );
    }
    buf_puts( out, "Connection: keep-alive\r\n\r\n" );
    if ( fetch->post ) buf_put( out, fetch->post, fetch->post_len );
}

/* ------------------------------------------------------------------ */
/* the answer finished                                                 */
/* ------------------------------------------------------------------ */

/* the body unpacked, in place of what came.  0 when it cannot be. */
static int unpack( FETCH *fetch )
{
    const uint8_t *data = fetch->raw.data;
    uint32_t       len = fetch->raw.len, made = 0;
    uint8_t       *plain = NULL;

    if ( fetch->packing == 0 || len == 0 ) return 1;
    if ( fetch->packing == 1 ) {
        /* gzip (RFC 1952): a head of ten bytes and what its flags add */
        uint32_t pos = 10;
        int      flags;

        if ( len < 18 || data[0] != 0x1F || data[1] != 0x8B || data[2] != 8 ) return 0;
        flags = data[3];
        if ( flags & 4 ) {
            if ( len - pos < 2 ) return 0;
            pos += 2 + ( data[pos] | ( (uint32_t)data[pos + 1] << 8 ) );
            if ( pos > len ) return 0;
        }
        if ( flags & 8 ) {
            while ( pos < len && data[pos] ) pos++;
            pos++;
        }
        if ( flags & 16 ) {
            while ( pos < len && data[pos] ) pos++;
            pos++;
        }
        if ( flags & 2 ) pos += 2;
        if ( pos >= len ) return 0;
        plain = inflate_alloc( data + pos, len - pos, &made, BODY_MOST );
    } else {
        /* "deflate" is a zlib stream by the book and a bare one from
           some servers */
        plain = zlib_inflate_alloc( data, len, &made, BODY_MOST );
        if ( plain == NULL ) plain = inflate_alloc( data, len, &made, BODY_MOST );
    }
    if ( plain == NULL ) return 0;
    buf_free( &fetch->raw );
    fetch->raw.data = plain;
    fetch->raw.len = made;
    fetch->raw.cap = made;
    return 1;
}

/* until when the cache may hand the answer out without asking */
static uint32_t fresh_until( const FETCH *fetch )
{
    uint32_t now = stamp_now();

    if ( fetch->no_cache ) return 0;
    if ( fetch->max_age >= 0 ) return fetch->max_age ? now + (uint32_t)MIN( fetch->max_age, 31536000L ) : 0;
    if ( fetch->expires && fetch->date ) {
        return fetch->expires > fetch->date ? now + MIN( fetch->expires - fetch->date, 31536000UL ) : 0;
    }
    if ( fetch->modified && fetch->date ) {
        /* nothing said: a tenth of its age, a day at the most */
        uint32_t changed = stamp_parse( fetch->modified );

        if ( changed && changed < fetch->date ) return now + MIN( ( fetch->date - changed ) / 10, 86400UL );
    }
    if ( str_ncmp( fetch->mime, "image/", 6 ) == 0 || str_ncmp( fetch->mime, "font/", 5 ) == 0 ||
         str_cmp( fetch->mime, "text/css" ) == 0 ) {
        return now + 3600;
    }
    return 0;
}

/* the answer's head forgotten, for a request that is made again */
static void answer_reset( FETCH *fetch )
{
    buf_free( &fetch->raw );
    xfree( fetch->etag );
    xfree( fetch->modified );
    xfree( fetch->location );
    fetch->etag = fetch->modified = fetch->location = NULL;
    fetch->packing = fetch->no_store = fetch->no_cache = 0;
    fetch->max_age = -1;
    fetch->date = fetch->expires = 0;
    fetch->expect = fetch->arrived = 0;
    fetch->mime[0] = fetch->charset[0] = 0;
}

/* the whole answer is here */
static void complete( FETCH *fetch )
{
    int status = fetch->status;

    if ( !unpack( fetch ) ) {
        fetch_fail( fetch, FE_PACKED, 0 );
        return;
    }

    /* "not changed": the cache's copy is the answer */
    if ( status == 304 && fetch->revalidate ) {
        CENTRY      *held = cache_find( fetch->url );
        unsigned int len = 0;
        uint8_t     *data = held ? cache_read( held, &len ) : NULL;

        if ( data == NULL ) {
            /* it has gone meanwhile: ask for the whole thing */
            answer_reset( fetch );
            fetch->revalidate = 0;
            fetch->flags |= FF_RELOAD;
            fetch->state = FS_WAITING;
            return;
        }
        held = cache_find( fetch->url );
        if ( held ) {
            held->fresh_until = fresh_until( fetch );
            str_cpyn( fetch->mime, held->mime, sizeof( fetch->mime ) );
            str_cpyn( fetch->charset, held->charset, sizeof( fetch->charset ) );
        }
        buf_free( &fetch->raw );
        buf_free( &fetch->body );
        fetch->body.data = data;
        fetch->body.len = len;
        fetch->body.cap = len + 1;
        fetch->status = 200;
        fetch->from_cache = 1;
        fetch_done( fetch );
        return;
    }

    /* sent on to another address */
    if ( ( status == 301 || status == 302 || status == 303 || status == 307 || status == 308 ) && fetch->location ) {
        char *next;

        if ( ++fetch->hops > HOPS_MOST ) {
            fetch_fail( fetch, FE_AROUND, 0 );
            return;
        }
        next = url_resolve( fetch->url, fetch->location );
        if ( next == NULL ) {
            fetch_fail( fetch, FE_MEMORY, 0 );
            return;
        }
        /* a site sends on to a site: never to a file of this computer */
        if ( url_scheme( next ) != US_HTTP && url_scheme( next ) != US_HTTPS ) {
            xfree( next );
            fetch_fail( fetch, FE_KIND, 0 );
            return;
        }
        /* a form's answer is fetched plainly, as every browser does it;
           307 and 308 say to send the form again */
        if ( fetch->post && status != 307 && status != 308 ) {
            xfree( fetch->post );
            fetch->post = NULL;
            fetch->post_len = 0;
        }
        xfree( fetch->url );
        fetch->url = next;
        answer_reset( fetch );
        fetch->revalidate = 0;
        fetch->retried = 0;
        fetch->state = FS_WAITING;
        return;
    }

    if ( status == 200 && fetch->post == NULL && !fetch->no_store ) {
        cache_store( fetch->url, fetch->raw.data, fetch->raw.len, fetch->mime, fetch->charset, fetch->etag,
                     fetch->modified, fresh_until( fetch ) );
    }
    buf_free( &fetch->body );
    fetch->body = fetch->raw;
    buf_init( &fetch->raw );
    fetch_done( fetch );
}

static void finish( CONN *conn )
{
    FETCH *fetch = conn->fetch;
    int    keep = conn->keep && conn->framing != FR_CLOSE;

    poll_moved = 1;
    if ( conn->secure ) {
        uint32_t took = net_since( conn->asked );

        if ( took == 0 ) took = 1;      /* known, and next to nothing */
        secure_answer = secure_answer ? ( secure_answer * 3 + took + 3 ) / 4 : took;
    }
    conn_release( conn, keep );
    fetch->conn = NULL;
    complete( fetch );
}

/* ------------------------------------------------------------------ */
/* the answer's head                                                   */
/* ------------------------------------------------------------------ */

/* The head, "len" bytes of conn->head, taken in.  -> 0: the connection
   failed and is gone; 1: a body follows (or the answer is finished and
   the connection released); 2: it was only "go on", another head
   comes. */
static int head_parse( CONN *conn, unsigned int len )
{
    FETCH       *fetch = conn->fetch;
    char        *text = (char *)conn->head.data, *line, *end;
    const char  *cookies[32];
    int          ncookies = 0, status = 0, chunked = 0, has_length = 0, i;
    unsigned int length = 0;

    text[len] = 0;
    if ( len < 12 || mem_cmp( text, "HTTP/", 5 ) != 0 ) {
        conn_fail( conn, FE_REPLY, 0 );
        return 0;
    }
    /* "HTTP/1.1 200 OK" */
    conn->keep = !( text[5] == '1' && text[6] == '.' && text[7] == '0' );
    for ( line = text; *line && *line != ' ' && *line != '\n'; line++ ) {
    }
    while ( *line == ' ' ) line++;
    for ( i = 0; i < 3 && IS_DIGIT( line[i] ); i++ ) status = status * 10 + ( line[i] - '0' );
    if ( i != 3 || status < 100 ) {
        conn_fail( conn, FE_REPLY, 0 );
        return 0;
    }
    answer_reset( fetch );

    for ( line = text; *line; line = end ) {
        char        *name = line, *value;
        unsigned int name_len;

        for ( end = line; *end && *end != '\n'; end++ ) {
        }
        if ( *end ) *end++ = 0;
        if ( line == text ) continue;           /* the status line */
        for ( value = name; *value && *value != ':'; value++ ) {
        }
        if ( *value != ':' ) continue;
        name_len = (unsigned int)( value - name );
        value++;
        while ( *value == ' ' || *value == '\t' ) value++;
        for ( i = (int)str_len( value ); i > 0 && ( value[i - 1] == '\r' || value[i - 1] == ' ' || value[i - 1] == '\t' ); i-- ) {
            value[i - 1] = 0;
        }

        if ( header_is( name, name_len, "content-length" ) ) {
            unsigned int digits = 0;

            for ( length = 0; IS_DIGIT( value[digits] ); digits++ ) {
                if ( length > BODY_MOST ) break;
                length = length * 10 + (unsigned int)( value[digits] - '0' );
            }
            has_length = digits > 0;
        } else if ( header_is( name, name_len, "transfer-encoding" ) ) {
            if ( value_has( value, "chunked" ) ) chunked = 1;
        } else if ( header_is( name, name_len, "connection" ) ) {
            if ( value_has( value, "close" ) ) conn->keep = 0;
            else if ( value_has( value, "keep-alive" ) ) conn->keep = 1;
        } else if ( header_is( name, name_len, "content-type" ) ) {
            const char  *param;
            unsigned int at;

            for ( at = 0; value[at] && value[at] != ';' && value[at] != ' ' && at + 1 < sizeof( fetch->mime ); at++ ) {
                fetch->mime[at] = (char)ch_lower( value[at] );
            }
            fetch->mime[at] = 0;
            param = value;
            while ( ( param = str_chr( param, ';' ) ) != NULL ) {
                param++;
                while ( *param == ' ' ) param++;
                if ( str_nicmp( param, "charset=", 8 ) == 0 ) {
                    param += 8;
                    if ( *param == '"' ) param++;
                    for ( at = 0; param[at] && param[at] != '"' && param[at] != ';' && param[at] != ' ' &&
                                  at + 1 < sizeof( fetch->charset ); at++ ) {
                        fetch->charset[at] = param[at];
                    }
                    fetch->charset[at] = 0;
                    break;
                }
            }
        } else if ( header_is( name, name_len, "content-encoding" ) ) {
            if ( value_has( value, "gzip" ) || value_has( value, "x-gzip" ) ) fetch->packing = 1;
            else if ( value_has( value, "deflate" ) ) fetch->packing = 2;
            else if ( value[0] && !value_has( value, "identity" ) ) {
                conn_fail( conn, FE_PACKED, 0 );
                return 0;
            }
        } else if ( header_is( name, name_len, "location" ) ) {
            if ( fetch->location == NULL ) fetch->location = try_dup( value );
        } else if ( header_is( name, name_len, "set-cookie" ) ) {
            if ( ncookies < 32 ) cookies[ncookies++] = value;
        } else if ( header_is( name, name_len, "date" ) ) {
            fetch->date = stamp_parse( value );
        } else if ( header_is( name, name_len, "expires" ) ) {
            fetch->expires = stamp_parse( value );
            if ( fetch->expires == 0 ) fetch->expires = 1;      /* "0", "-1": in the past */
        } else if ( header_is( name, name_len, "etag" ) ) {
            if ( fetch->etag == NULL && str_len( value ) < 200 ) fetch->etag = try_dup( value );
        } else if ( header_is( name, name_len, "last-modified" ) ) {
            if ( fetch->modified == NULL && str_len( value ) < 64 ) fetch->modified = try_dup( value );
        } else if ( header_is( name, name_len, "cache-control" ) ) {
            const char *age = value;

            if ( value_has( value, "no-store" ) ) fetch->no_store = 1;
            if ( value_has( value, "no-cache" ) || value_has( value, "must-revalidate" ) ) fetch->no_cache = 1;
            while ( *age ) {
                if ( str_nicmp( age, "max-age=", 8 ) == 0 ) {
                    int32_t seconds = 0;

                    for ( age += 8; IS_DIGIT( *age ); age++ ) {
                        if ( seconds < 100000000L ) seconds = seconds * 10 + ( *age - '0' );
                    }
                    fetch->max_age = seconds;
                    break;
                }
                age++;
            }
        }
    }
    for ( i = 0; i < ncookies; i++ ) cookie_set( fetch->url, cookies[i], fetch->date );

    if ( status < 200 && status != 101 ) return 2;      /* "go on": the real answer follows */
    fetch->status = status;
    fetch->state = FS_RECEIVING;
    conn->state = CS_BODY;
    conn->chunk = CH_SIZE;
    conn->line_len = 0;
    if ( status == 204 || status == 304 ) {
        conn->framing = FR_NONE;
    } else if ( chunked ) {
        conn->framing = FR_CHUNKED;
    } else if ( has_length ) {
        if ( length > BODY_MOST ) {
            conn_fail( conn, FE_BIG, 0 );
            return 0;
        }
        conn->framing = length ? FR_LENGTH : FR_NONE;
        conn->left = length;
        fetch->expect = length;
    } else {
        conn->framing = FR_CLOSE;       /* the body is everything until the connection ends */
        conn->keep = 0;
    }
    if ( conn->framing == FR_NONE ) finish( conn );
    return 1;
}

/* ------------------------------------------------------------------ */
/* the answer's body                                                   */
/* ------------------------------------------------------------------ */
static int body_add( CONN *conn, const uint8_t *data, unsigned int len )
{
    FETCH *fetch = conn->fetch;

    if ( len > BODY_MOST - fetch->raw.len ) {
        conn_fail( conn, FE_BIG, 0 );
        return 0;
    }
    if ( !buf_put( &fetch->raw, data, len ) ) {
        conn_fail( conn, FE_MEMORY, 0 );
        return 0;
    }
    fetch->arrived = fetch->raw.len;
    return 1;
}

static void body_input( CONN *conn, const uint8_t *data, unsigned int len )
{
    while ( len > 0 ) {
        unsigned int take;

        if ( conn->framing == FR_CLOSE ) {
            body_add( conn, data, len );
            return;
        }
        if ( conn->framing == FR_LENGTH || ( conn->framing == FR_CHUNKED && conn->chunk == CH_DATA ) ) {
            take = MIN( len, conn->left );
            if ( !body_add( conn, data, take ) ) return;
            data += take;
            len -= take;
            conn->left -= take;
            if ( conn->left > 0 ) return;
            if ( conn->framing == FR_LENGTH ) {
                if ( len ) conn->keep = 0;      /* more than it said: not to be used again */
                finish( conn );
                return;
            }
            conn->chunk = CH_DATA_END;
            continue;
        }
        /* between chunks: lines */
        {
            int ch = *data++;

            len--;
            if ( conn->chunk == CH_TRAILER && ++conn->extras > HEAD_MOST ) {
                conn_fail( conn, FE_REPLY, 0 );         /* lines after the last chunk without end */
                return;
            }
            if ( ch == '\r' ) continue;
            if ( ch != '\n' ) {
                if ( conn->line_len < sizeof( conn->line ) - 1 ) {
                    conn->line[conn->line_len++] = (char)ch;
                } else if ( conn->chunk == CH_SIZE ) {
                    conn_fail( conn, FE_REPLY, 0 );
                    return;
                }
                continue;
            }
            if ( conn->chunk == CH_SIZE ) {
                unsigned int size = 0, digits = 0;

                while ( digits < conn->line_len && hex_val( conn->line[digits] ) >= 0 ) {
                    if ( size > BODY_MOST ) break;
                    size = size * 16 + (unsigned int)hex_val( conn->line[digits] );
                    digits++;
                }
                if ( digits == 0 || size > BODY_MOST ) {
                    conn_fail( conn, digits ? FE_BIG : FE_REPLY, 0 );
                    return;
                }
                conn->left = size;
                conn->chunk = size ? CH_DATA : CH_TRAILER;
                conn->extras = 0;
            } else if ( conn->chunk == CH_DATA_END ) {
                conn->chunk = CH_SIZE;
            } else if ( conn->line_len == 0 ) {
                /* the empty line after the last chunk */
                if ( len ) conn->keep = 0;
                finish( conn );
                return;
            }
            conn->line_len = 0;
        }
    }
}

/* bytes from the connection while its answer's head is coming */
static void head_input( CONN *conn, const uint8_t *data, unsigned int len )
{
    /* the end of the head is looked for from a little before the new
       bytes: it may lie across the join */
    unsigned int from = conn->head.len > 3 ? conn->head.len - 3 : 0;

    if ( len > HEAD_MOST - conn->head.len ) {
        conn_fail( conn, FE_REPLY, 0 );
        return;
    }
    if ( !buf_put( &conn->head, data, len ) ) {
        conn_fail( conn, FE_MEMORY, 0 );
        return;
    }
    for ( ;; ) {
        unsigned int at, cut = 0, end = 0, rest;
        uint8_t     *block;
        int          what;

        /* the empty line that ends the head */
        for ( at = from; at + 1 < conn->head.len; at++ ) {
            const uint8_t *here = conn->head.data + at;

            if ( here[0] != '\n' ) continue;
            if ( here[1] == '\n' ) {
                cut = at;
                end = at + 2;
                break;
            }
            if ( here[1] == '\r' && at + 2 < conn->head.len && here[2] == '\n' ) {
                cut = at;
                end = at + 3;
                break;
            }
        }
        if ( end == 0 ) return;                 /* not all here yet */

        /* the head is taken out of the connection before anything is
           done with it: what follows may end the answer and hand the
           connection to somebody else */
        rest = conn->head.len - end;
        what = head_parse( conn, cut );
        if ( what == 0 ) return;
        if ( what == 2 ) {
            if ( ++conn->extras > INTERIM_MOST ) {
                conn_fail( conn, FE_REPLY, 0 );
                return;
            }
            mem_cpy( conn->head.data, conn->head.data + end, rest );
            conn->head.len = rest;
            from = 0;
            continue;                           /* another head, perhaps here already */
        }
        if ( rest == 0 || conn->fetch == NULL || conn->state != CS_BODY ) return;
        block = buf_take( &conn->head, NULL );
        body_input( conn, block + end, rest );
        xfree( block );
        return;
    }
}

/* ------------------------------------------------------------------ */
/* a connection moved on                                               */
/* ------------------------------------------------------------------ */
static int name_known( const char *host, uint32_t *ip )
{
    int i;

    for ( i = 0; i < NAMES; i++ ) {
        if ( names[i].host[0] && str_cmp( names[i].host, host ) == 0 && net_since( names[i].when ) < T_NAME ) {
            *ip = names[i].ip;
            return 1;
        }
    }
    return 0;
}

static void conn_step( CONN *conn )
{
    FETCH  *fetch = conn->fetch;
    uint8_t block[2048];
    int     reason = 0, state, count, turn;

    switch ( conn->state ) {
    case CS_KEPT:
        /* closed when nobody has wanted it for a while, or the server
           has closed its end */
        if ( net_since( conn->since ) > T_KEPT || net_state( conn->handle, &reason ) != NS_READY ) conn_release( conn, 0 );
        break;

    case CS_LOOKUP:
        if ( !name_known( conn->host, &conn->ip ) ) {
            if ( looking && looking != conn ) break;    /* another name first */
            if ( looking != conn ) {
                looking = conn;
                conn->since = net_clock();              /* its turn has come: the wait is counted from now */
            }
            state = net_lookup( conn->host, &conn->ip );
            if ( state == NL_PENDING ) {
                if ( net_since( conn->since ) > T_LOOKUP ) conn_fail( conn, FE_NET, NE_NAME );
                break;
            }
            looking = NULL;
            if ( state == NL_FAILED ) {
                conn_fail( conn, FE_NET, NE_NAME );
                break;
            }
            str_cpyn( names[names_next].host, conn->host, sizeof( names[0].host ) );
            names[names_next].ip = conn->ip;
            names[names_next].when = net_clock();
            names_next = ( names_next + 1 ) % NAMES;
        }
        conn->handle = net_open( conn->secure, conn->host, conn->ip, conn->port, &reason );
        if ( conn->handle == 0 ) {
            if ( !secure_wait( conn, reason ) ) conn_fail( conn, FE_NET, reason );
            break;
        }
        conn->state = CS_CONNECT;
        conn->since = net_clock();
        fetch->state = FS_CONNECT;
        break;

    case CS_CONNECT:
        state = net_state( conn->handle, &reason );
        if ( state == NS_FAILED ) {
            if ( !secure_wait( conn, reason ) ) conn_fail( conn, FE_NET, reason );
        } else if ( state == NS_CONNECTING ) {
            if ( net_since( conn->since ) > T_CONNECT ) conn_fail( conn, FE_NET, NE_TIMEOUT );
        } else {
            if ( conn->secure ) {
                secure_cost = net_since( conn->began );
                if ( secure_cost == 0 ) secure_cost = 1;        /* known, and next to nothing */
            }
            conn->state = CS_SEND;
            conn->since = conn->asked = net_clock();
            fetch->state = FS_SENDING;
        }
        break;

    case CS_SEND:
        count = net_send( conn->handle, conn->out.data + conn->sent, conn->out.len - conn->sent );
        if ( count < 0 ) {
            conn_fail( conn, FE_NET, NE_RESET );
            break;
        }
        if ( count > 0 ) {
            poll_moved = 1;
            conn->sent += (unsigned int)count;
            conn->since = net_clock();
        } else if ( net_since( conn->since ) > T_QUIET ) {
            conn_fail( conn, FE_NET, NE_TIMEOUT );
            break;
        }
        if ( conn->sent >= conn->out.len ) {
            buf_free( &conn->out );
            conn->state = CS_HEAD;
            fetch->state = FS_REPLY;
        }
        break;

    case CS_HEAD:
    case CS_BODY:
        /* a few blocks a turn, so that one fast connection does not
           starve the screen */
        for ( turn = 0; turn < 8 && conn->fetch == fetch && ( conn->state == CS_HEAD || conn->state == CS_BODY ); turn++ ) {
            count = net_recv( conn->handle, block, sizeof( block ) );
            if ( count > 0 ) {
                poll_moved = 1;
                conn->got_any = 1;
                conn->since = net_clock();
                if ( conn->state == CS_HEAD ) head_input( conn, block, (unsigned int)count );
                else body_input( conn, block, (unsigned int)count );
                continue;
            }
            if ( count == 0 ) {
                if ( net_since( conn->since ) > T_QUIET ) conn_fail( conn, FE_NET, NE_TIMEOUT );
                break;
            }
            /* the end of the connection: the end of the body when that
               is how the body ends, else a loss */
            if ( conn->state == CS_BODY && conn->framing == FR_CLOSE ) finish( conn );
            else conn_fail( conn, FE_NET, NE_RESET );
            break;
        }
        break;

    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* a fetch begun                                                       */
/* ------------------------------------------------------------------ */
static const struct {
    const char *ext, *mime;
} file_kinds[] = {
    { "htm", "text/html" }, { "html", "text/html" }, { "txt", "text/plain" }, { "css", "text/css" },
    { "png", "image/png" }, { "gif", "image/gif" }, { "jpg", "image/jpeg" }, { "jpeg", "image/jpeg" },
    { "bmp", "image/bmp" }, { "ttf", "font/ttf" }, { "woff", "font/woff" }
};

static void begin_file( FETCH *fetch )
{
    char         path[PATH_LEN];
    const char  *dot;
    uint32_t     handle, size = 0;
    unsigned int done = 0, i;

    if ( !url_to_path( fetch->url, path, sizeof( path ) ) || sys_open_read( path, &handle ) != 0 ) {
        fetch_fail( fetch, FE_FILE, 0 );
        return;
    }
    if ( sys_file_size( handle, &size ) != 0 || size > BODY_MOST ) {
        sys_close( handle );
        fetch_fail( fetch, size > BODY_MOST ? FE_BIG : FE_FILE, 0 );
        return;
    }
    if ( !buf_room( &fetch->body, size ) ) {
        sys_close( handle );
        fetch_fail( fetch, FE_MEMORY, 0 );
        return;
    }
    if ( size && ( sys_read( handle, fetch->body.data, size, &done ) != 0 || done != size ) ) {
        sys_close( handle );
        fetch_fail( fetch, FE_FILE, 0 );
        return;
    }
    sys_close( handle );
    fetch->body.len = size;
    dot = str_rchr( path, '.' );
    for ( i = 0; dot && i < sizeof( file_kinds ) / sizeof( file_kinds[0] ); i++ ) {
        if ( str_icmp( dot + 1, file_kinds[i].ext ) == 0 ) str_cpy( fetch->mime, file_kinds[i].mime );
    }
    fetch->status = 200;
    fetch_done( fetch );
}

const char *(*fetch_about)( const char *url );

/* 1 when the fetch was dealt with - done, failed or under way; 0 when
   it has to wait for a connection */
static int begin( FETCH *fetch )
{
    URLPARTS     parts;
    CONN        *conn = NULL, *oldest = NULL, *idle_secure = NULL;
    int          i, busy = 0, secure_up = 0, another = 0, scheme = url_scheme( fetch->url ), reason;
    unsigned int len = 0;
    uint8_t     *data;

    switch ( scheme ) {
    case US_FILE:
        begin_file( fetch );
        return 1;
    case US_DATA:
        if ( !url_data( fetch->url, fetch->mime, sizeof( fetch->mime ), &data, &len ) ) {
            fetch_fail( fetch, FE_ADDRESS, 0 );
            return 1;
        }
        if ( !buf_put( &fetch->body, data, len ) ) fetch_fail( fetch, FE_MEMORY, 0 );
        else {
            fetch->status = 200;
            fetch_done( fetch );
        }
        xfree( data );
        return 1;
    case US_ABOUT:
        /* the program's own pages; an address it has none for is an empty one */
        str_cpy( fetch->mime, "text/html" );
        str_cpy( fetch->charset, "utf-8" );
        fetch->status = 200;
        if ( fetch_about != NULL ) {
            const char *page = fetch_about( fetch->url );

            if ( page != NULL && !buf_puts( &fetch->body, page ) ) {
                fetch_fail( fetch, FE_MEMORY, 0 );
                return 1;
            }
        }
        fetch_done( fetch );
        return 1;
    case US_HTTP:
    case US_HTTPS:
        break;
    default:
        fetch_fail( fetch, scheme == US_NONE ? FE_ADDRESS : FE_KIND, 0 );
        return 1;
    }
    if ( !url_split( fetch->url, &parts ) || parts.host_len == 0 || parts.host_len >= sizeof( conns[0].host ) ) {
        fetch_fail( fetch, FE_ADDRESS, 0 );
        return 1;
    }

    /* the cache first */
    fetch->revalidate = 0;
    if ( fetch->post == NULL && !( fetch->flags & FF_RELOAD ) ) {
        CENTRY *held = cache_find( fetch->url );

        if ( held && ( ( fetch->flags & FF_HISTORY ) || held->fresh_until > stamp_now() ) ) {
            data = cache_read( held, &len );
            if ( data ) {
                held = cache_find( fetch->url );
                if ( held ) {
                    str_cpyn( fetch->mime, held->mime, sizeof( fetch->mime ) );
                    str_cpyn( fetch->charset, held->charset, sizeof( fetch->charset ) );
                }
                buf_free( &fetch->body );
                fetch->body.data = data;
                fetch->body.len = len;
                fetch->body.cap = len + 1;
                fetch->status = 200;
                fetch->from_cache = 1;
                fetch_done( fetch );
                return 1;
            }
        } else if ( held && ( held->etag || held->modified ) ) {
            fetch->revalidate = 1;
        }
    }
    if ( !net_ok ) {
        fetch_fail( fetch, FE_NET, NE_NONET );
        return 1;
    }

    /* a connection: one kept open to this site, else a free one, else
       the one kept longest for another site */
    for ( i = 0; i < NET_CONNS; i++ ) {
        CONN *here = &conns[i];
        int   same = here->state != CS_FREE && here->port == parts.port && here->secure == ( scheme == US_HTTPS ) &&
                     str_len( here->host ) == parts.host_len && mem_cmp( here->host, parts.host, parts.host_len ) == 0;

        if ( here->state == CS_KEPT && same ) {
            if ( net_state( here->handle, &reason ) == NS_READY ) {
                conn = here;
                break;
            }
            conn_release( here, 0 );            /* the server has closed it */
        }
        if ( here->state != CS_FREE && here->secure ) secure_up++;
        if ( here->state == CS_FREE ) {
            if ( conn == NULL ) conn = here;
        } else if ( here->state == CS_KEPT ) {
            if ( oldest == NULL || net_since( here->since ) > net_since( oldest->since ) ) oldest = here;
            if ( here->secure && ( idle_secure == NULL || net_since( here->since ) > net_since( idle_secure->since ) ) ) {
                idle_secure = here;
            }
        } else if ( same ) {
            busy++;
        }
    }
    if ( conn == NULL || conn->state != CS_KEPT ) {
        if ( busy >= PER_SITE ) return 0;
        if ( scheme == US_HTTPS && busy > 0 ) {
            /* the site has connections at work: another when it is
               likely to pay (secure_cost) */
            if ( secure_cost == 0 || secure_answer == 0 || secure_idle < secure_cost ) return 0;
            if ( site_waiting( parts.host, parts.host_len, parts.port, 1 ) * secure_answer / (uint32_t)busy <=
                 2 * secure_cost ) {
                return 0;
            }
            another = 1;
        }
        if ( scheme == US_HTTPS && secure_up >= secure_most ) {
            /* the network holds no more secure connections: one with
               nothing to do, and nothing waiting for its site, makes
               room; else this fetch waits its turn */
            if ( idle_secure == NULL || conn_wanted( idle_secure ) ) return 0;
            conn_release( idle_secure, 0 );
            conn = idle_secure;
        }
        if ( conn == NULL && oldest ) {
            conn_release( oldest, 0 );
            conn = oldest;
        }
        if ( conn == NULL ) return 0;
    }

    if ( another ) secure_idle = 0;     /* the next one has its own wait */
    conn->reused = conn->state == CS_KEPT;
    if ( !conn->reused ) {
        mem_cpy( conn->host, parts.host, parts.host_len );
        conn->host[parts.host_len] = 0;
        conn->port = parts.port;
        conn->secure = scheme == US_HTTPS;
    }
    conn->fetch = fetch;
    conn->got_any = 0;
    conn->extras = 0;
    conn->since = conn->began = conn->asked = net_clock();
    fetch->conn = conn;
    request_build( conn, fetch, &parts );
    if ( conn->out.failed ) {
        conn_release( conn, conn->reused );
        fetch->conn = NULL;
        fetch_fail( fetch, FE_MEMORY, 0 );
        return 1;
    }
    conn->state = conn->reused ? CS_SEND : CS_LOOKUP;
    fetch->state = conn->reused ? FS_SENDING : FS_LOOKUP;
    return 1;
}

/* ------------------------------------------------------------------ */
/* the caller's side                                                   */
/* ------------------------------------------------------------------ */
void fetch_start( void )
{
    mem_set( conns, 0, sizeof( conns ) );
    mem_set( names, 0, sizeof( names ) );
    looking = NULL;
    net_ok = net_start();
    cache_start();
    cookies_start();
}

void fetch_stop( void )
{
    int i;

    while ( fetches ) fetch_free( fetches );
    for ( i = 0; i < NET_CONNS; i++ ) conn_release( &conns[i], 0 );
    cookies_stop();
    cache_stop();
    net_stop();
    net_ok = 0;
}

static FETCH *fetch_new( const char *url, const char *referer, int flags, void *owner )
{
    FETCH *fetch = (FETCH *)try_alloc( sizeof( *fetch ) ), **link;

    if ( fetch == NULL ) return NULL;
    mem_set( fetch, 0, sizeof( *fetch ) );
    buf_init( &fetch->body );
    buf_init( &fetch->raw );
    fetch->url = try_dup( url );
    fetch->referer = referer ? try_dup( referer ) : NULL;
    if ( fetch->url == NULL || ( referer && fetch->referer == NULL ) ) {
        xfree( fetch->url );
        xfree( fetch->referer );
        xfree( fetch );
        return NULL;
    }
    fetch->flags = flags;
    fetch->owner = owner;
    fetch->max_age = -1;
    fetch->state = FS_WAITING;
    for ( link = &fetches; *link; link = &( *link )->next ) {
    }
    *link = fetch;
    return fetch;
}

FETCH *fetch_get( const char *url, const char *referer, int flags, void *owner )
{
    return fetch_new( url, referer, flags, owner );
}

FETCH *fetch_post( const char *url, const char *referer, const char *type, const uint8_t *body, unsigned int len,
                   void *owner )
{
    FETCH *fetch = fetch_new( url, referer, FF_PAGE, owner );

    if ( fetch == NULL ) return NULL;
    fetch->post = (uint8_t *)try_alloc( len + 1 );
    if ( fetch->post == NULL || !str_cpyn( fetch->post_type, type, sizeof( fetch->post_type ) ) ) {
        fetch_free( fetch );
        return NULL;
    }
    mem_cpy( fetch->post, body, len );
    fetch->post_len = len;
    return fetch;
}

void fetch_free( FETCH *fetch )
{
    FETCH **link;

    if ( fetch == NULL ) return;
    if ( fetch->conn ) conn_release( (CONN *)fetch->conn, 0 );
    for ( link = &fetches; *link; link = &( *link )->next ) {
        if ( *link == fetch ) {
            *link = fetch->next;
            break;
        }
    }
    buf_free( &fetch->body );
    buf_free( &fetch->raw );
    xfree( fetch->url );
    xfree( fetch->referer );
    xfree( fetch->post );
    xfree( fetch->etag );
    xfree( fetch->modified );
    xfree( fetch->location );
    xfree( fetch );
}

void fetch_poll( void )
{
    FETCH   *fetch;
    int      i, kind, secure_waits = 0;
    uint32_t now = net_clock(), step = now >= poll_last ? now - poll_last : 0;
    int      idle = !poll_moved && step <= WAIT_STEP;   /* nothing to do but wait since the last pass */

    poll_last = now;
    poll_moved = 0;
    for ( i = 0; i < NET_CONNS; i++ ) {
        /* a connection being made is the machine at work, or soon will be */
        if ( conns[i].state == CS_LOOKUP || conns[i].state == CS_CONNECT ) poll_moved = 1;
        if ( conns[i].state != CS_FREE ) conn_step( &conns[i] );
    }
    for ( fetch = fetches; fetch; fetch = fetch->next ) {
        if ( fetch->state == FS_WAITING && url_scheme( fetch->url ) == US_HTTPS ) secure_waits = 1;
    }
    if ( !secure_waits ) secure_idle = 0;
    else if ( idle ) secure_idle += step;
    /* those that wait: pages before style sheets before the rest */
    for ( kind = 0; kind < 3; kind++ ) {
        for ( fetch = fetches; fetch; fetch = fetch->next ) {
            int wanted = kind == 0 ? ( fetch->flags & FF_PAGE ) != 0
                         : kind == 1 ? ( fetch->flags & ( FF_PAGE | FF_STYLE ) ) == FF_STYLE
                         : ( fetch->flags & ( FF_PAGE | FF_STYLE ) ) == 0;

            if ( fetch->state == FS_WAITING && wanted ) begin( fetch );
        }
    }
}

int fetch_active( void )
{
    FETCH *fetch;
    int    count = 0;

    for ( fetch = fetches; fetch; fetch = fetch->next ) {
        if ( fetch->state != FS_DONE && fetch->state != FS_FAILED ) count++;
    }
    return count;
}

void fetch_host( const FETCH *fetch, char *out, unsigned int max )
{
    URLPARTS     parts;
    unsigned int len;

    out[0] = 0;
    if ( max == 0 || !url_split( fetch->url, &parts ) ) return;
    len = MIN( parts.host_len, max - 1 );
    mem_cpy( out, parts.host, len );
    out[len] = 0;
}

void fetch_error_text( const FETCH *fetch, char *out, unsigned int max )
{
    char        host[128];
    const char *form = "The page cannot be opened.";

    fetch_host( fetch, host, sizeof( host ) );
    switch ( fetch->error ) {
    case FE_NET:
        switch ( fetch->reason ) {
        case NE_NONET:          form = "There is no network. Load TCPIP.SYS and check its address with IPCONFIG."; break;
        case NE_NAME:           form = "The site %s could not be found."; break;
        case NE_REFUSED:        form = "%s refused the connection."; break;
        case NE_TIMEOUT:        form = "%s did not answer."; break;
        case NE_NOROUTE:        form = "%s cannot be reached."; break;
        case NE_RESET:          form = "The connection to %s was lost."; break;
        case NE_CERT_UNTRUSTED: form = "The certificate of %s is not from an issuer this computer trusts."; break;
        case NE_CERT_HOST:      form = "The certificate %s sent belongs to a different site."; break;
        case NE_CERT_DATES:     form = "The certificate of %s is out of date. Check this computer's date as well."; break;
        case NE_CERT_BAD:       form = "The certificate of %s cannot be read."; break;
        case NE_SECURE:         form = "A secure connection to %s could not be made."; break;
        case NE_SOCKETS:        form = "No connection is free. Close other network programs and try again."; break;
        default:                form = "The connection to %s failed."; break;
        }
        break;
    case FE_ADDRESS: form = "The address is not valid."; break;
    case FE_KIND:    form = "Cerulean cannot open this kind of address."; break;
    case FE_FILE:    form = "The file cannot be opened."; break;
    case FE_BIG:     form = "The file is too big."; break;
    case FE_REPLY:   form = "The reply from %s was not understood."; break;
    case FE_PACKED:  form = "The reply from %s is compressed in a way Cerulean cannot read."; break;
    case FE_AROUND:  form = "%s sent the request on to other addresses too many times."; break;
    case FE_MEMORY:  form = "There is not enough memory."; break;
    default:         break;
    }
    sfmt( out, max, form, host );
}
