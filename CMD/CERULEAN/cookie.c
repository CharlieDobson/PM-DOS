/*
 * COOKIE.C - cookies (COOKIE.H).
 */
#include "cookie.h"
#include "cache.h"      /* stamp_now, stamp_parse */
#include "url.h"
#include "sys.h"
#include "fileput.h"

#define COOKIES_MOST    300
#define DOMAIN_MOST     50              /* ...of which one domain's */
#define PATH_MOST       1024            /* a cookie's path */
#define COOKIE_BYTES    4096            /* a name and its value together */

#define CF_SECURE       1               /* only over a secure connection */
#define CF_HOST_ONLY    2               /* only to the very host that set it */

typedef struct COOKIE {
    struct COOKIE *next;
    char    *name, *value;
    char    *domain;                    /* lower case, no dot in front */
    char    *path;
    uint32_t expires;                   /* 0: until Cerulean ends */
    int      flags;
} COOKIE;

static COOKIE *cookies;
static int     ncookies, changed;

static void cookie_free( COOKIE *cookie )
{
    xfree( cookie->name );
    xfree( cookie->value );
    xfree( cookie->domain );
    xfree( cookie->path );
    xfree( cookie );
}

static void remove_at( COOKIE **link )
{
    COOKIE *cookie = *link;

    *link = cookie->next;
    cookie_free( cookie );
    ncookies--;
}

void cookies_clear( void )
{
    while ( cookies ) remove_at( &cookies );
    changed = 1;
}

/* is "host" the domain, or a host in it? */
static int in_domain( const char *host, unsigned int host_len, const char *domain )
{
    unsigned int len = str_len( domain );

    if ( host_len == len ) return str_nicmp( host, domain, len ) == 0;
    return host_len > len && host[host_len - len - 1] == '.' && str_nicmp( host + host_len - len, domain, len ) == 0;
}

/* is the request's path the cookie's, or under it? */
static int under_path( const char *path, unsigned int path_len, const char *cookie_path )
{
    unsigned int len = str_len( cookie_path );

    if ( path_len < len || mem_cmp( path, cookie_path, len ) != 0 ) return 0;
    return path_len == len || cookie_path[len - 1] == '/' || path[len] == '/';
}

/* the oldest cookie - the list's last - of one domain, or of any when
   "domain" is NULL: removed */
static void drop_oldest( const char *domain )
{
    COOKIE **link, **last = NULL;

    for ( link = &cookies; *link; link = &( *link )->next ) {
        if ( domain == NULL || str_cmp( ( *link )->domain, domain ) == 0 ) last = link;
    }
    if ( last ) remove_at( last );
}

/* a time "ahead" seconds from now, which stops at the last there is */
static uint32_t stamp_ahead( uint32_t ahead )
{
    uint32_t now = stamp_now(), room = 0xFFFFFFFFUL - now;

    return now + MIN( ahead, room );
}

/* Is the host an address in numbers ("10.0.2.2", "[::1]")?  There are
   no domains among those. */
static int host_numbered( const char *host, unsigned int len )
{
    unsigned int i;

    if ( len > 0 && host[0] == '[' ) return 1;
    for ( i = 0; i < len; i++ ) {
        if ( !IS_DIGIT( host[i] ) && host[i] != '.' ) return 0;
    }
    return len > 0;
}

/* Does the domain look like one that many owners share - "co.uk",
   "com.au": two parts, the last a country's two letters, the first
   three letters or fewer?  There is no list of those here; this is
   the common shape of them. */
static int domain_shared( const char *domain )
{
    const char  *dot = str_chr( domain, '.' );
    unsigned int first;

    if ( dot == NULL || str_chr( dot + 1, '.' ) != NULL ) return 0;
    first = (unsigned int)( dot - domain );
    return first <= 3 && str_len( dot + 1 ) == 2;
}

/* no byte in it that a header line or the cookie file cannot carry */
static int text_plain( const char *text )
{
    for ( ; *text; text++ ) {
        if ( (uint8_t)*text < 0x20 || *text == 0x7F ) return 0;
    }
    return 1;
}

/* a cookie added, in place of one of the same name, domain and path;
   one whose time is already past only removes that one.  The strings
   are the list's from here on. */
static void store( COOKIE *fresh )
{
    COOKIE     **link;
    unsigned int same = 0;

    for ( link = &cookies; *link; link = &( *link )->next ) {
        COOKIE *old = *link;

        if ( str_cmp( old->name, fresh->name ) == 0 && str_cmp( old->domain, fresh->domain ) == 0 &&
             str_cmp( old->path, fresh->path ) == 0 ) {
            remove_at( link );
            break;
        }
    }
    changed = 1;
    if ( fresh->expires && fresh->expires <= stamp_now() ) {
        cookie_free( fresh );
        return;
    }
    /* no room: the oldest goes, of this domain's when it has its share
       (one site's cookies never crowd out every other site's) */
    for ( link = &cookies; *link; link = &( *link )->next ) {
        if ( str_cmp( ( *link )->domain, fresh->domain ) == 0 ) same++;
    }
    if ( same >= DOMAIN_MOST ) drop_oldest( fresh->domain );
    if ( ncookies >= COOKIES_MOST ) drop_oldest( NULL );
    fresh->next = cookies;
    cookies = fresh;
    ncookies++;
}

void cookie_set( const char *url, const char *value, uint32_t server_now )
{
    URLPARTS     parts;
    const char  *pos = value, *mark, *equals;
    COOKIE      *cookie;
    unsigned int len;
    int          has_domain = 0, has_age = 0;

    if ( !url_split( url, &parts ) || parts.host_len == 0 ) return;

    /* name=value, to the first ';' */
    while ( *pos == ' ' || *pos == '\t' ) pos++;
    mark = pos;
    equals = NULL;
    while ( *pos && *pos != ';' ) {
        if ( *pos == '=' && equals == NULL ) equals = pos;
        pos++;
    }
    if ( equals == NULL || equals == mark || (unsigned int)( pos - mark ) > COOKIE_BYTES ) return;
    cookie = (COOKIE *)try_alloc( sizeof( *cookie ) );
    if ( cookie == NULL ) return;
    mem_set( cookie, 0, sizeof( *cookie ) );
    len = (unsigned int)( equals - mark );
    while ( len > 0 && ( mark[len - 1] == ' ' || mark[len - 1] == '\t' ) ) len--;
    cookie->name = try_dupn( mark, len );
    mark = equals + 1;
    while ( mark < pos && ( *mark == ' ' || *mark == '\t' ) ) mark++;
    len = (unsigned int)( pos - mark );
    while ( len > 0 && ( mark[len - 1] == ' ' || mark[len - 1] == '\t' ) ) len--;
    cookie->value = try_dupn( mark, len );
    cookie->flags = CF_HOST_ONLY;

    /* ;attribute=value ... */
    while ( *pos == ';' ) {
        const char  *word, *arg = NULL;
        unsigned int word_len, arg_len = 0;

        pos++;
        while ( *pos == ' ' || *pos == '\t' ) pos++;
        word = pos;
        while ( *pos && *pos != ';' && *pos != '=' ) pos++;
        word_len = (unsigned int)( pos - word );
        while ( word_len > 0 && ( word[word_len - 1] == ' ' || word[word_len - 1] == '\t' ) ) word_len--;
        if ( *pos == '=' ) {
            arg = ++pos;
            while ( *pos && *pos != ';' ) pos++;
            while ( arg < pos && ( *arg == ' ' || *arg == '\t' ) ) arg++;
            arg_len = (unsigned int)( pos - arg );
            while ( arg_len > 0 && ( arg[arg_len - 1] == ' ' || arg[arg_len - 1] == '\t' ) ) arg_len--;
        }
        if ( strn_ieq( word, word_len, "secure" ) ) {
            cookie->flags |= CF_SECURE;
        } else if ( arg == NULL ) {
            continue;
        } else if ( strn_ieq( word, word_len, "domain" ) && arg_len > 0 && !has_domain ) {
            unsigned int i;

            if ( arg[0] == '.' ) {
                arg++;
                arg_len--;
            }
            xfree( cookie->domain );
            cookie->domain = try_dupn( arg, arg_len );
            if ( cookie->domain ) {
                for ( i = 0; i < arg_len; i++ ) cookie->domain[i] = (char)ch_lower( cookie->domain[i] );
            }
            cookie->flags &= ~CF_HOST_ONLY;
            has_domain = 1;
        } else if ( strn_ieq( word, word_len, "path" ) && arg_len > 0 && arg[0] == '/' ) {
            xfree( cookie->path );
            cookie->path = try_dupn( arg, arg_len );
        } else if ( strn_ieq( word, word_len, "max-age" ) ) {
            /* seconds from now; none or fewer means gone at once */
            const char *digits = arg;
            uint32_t    seconds = 0;
            int         minus = 0;

            if ( *digits == '-' ) {
                minus = 1;
                digits++;
            }
            while ( IS_DIGIT( *digits ) ) {
                if ( seconds < 400000000UL ) seconds = seconds * 10 + (uint32_t)( *digits - '0' );
                digits++;
            }
            cookie->expires = ( minus || seconds == 0 ) ? 1 : stamp_ahead( seconds );
            has_age = 1;
        } else if ( strn_ieq( word, word_len, "expires" ) && !has_age ) {
            char     date[64];
            uint32_t when;

            if ( arg_len >= sizeof( date ) ) arg_len = sizeof( date ) - 1;
            mem_cpy( date, arg, arg_len );
            date[arg_len] = 0;
            when = stamp_parse( date );
            if ( when ) {
                /* as far ahead of this computer's clock as the date is
                   ahead of the server's */
                uint32_t base = server_now ? server_now : stamp_now();

                cookie->expires = when > base ? stamp_ahead( when - base ) : 1;
            }
        }
    }

    /* what it did not say is the request's own */
    if ( cookie->domain == NULL ) cookie->domain = try_dupn( parts.host, parts.host_len );
    if ( cookie->path == NULL ) {
        unsigned int dir = parts.path_len;

        while ( dir > 1 && parts.path[dir - 1] != '/' ) dir--;
        if ( dir > 1 ) dir--;                   /* "/a/b/c" gives "/a/b" */
        cookie->path = dir ? try_dupn( parts.path, dir ) : try_dup( "/" );
    }
    if ( cookie->name == NULL || cookie->value == NULL || cookie->domain == NULL || cookie->path == NULL ) {
        cookie_free( cookie );
        return;
    }
    /* nothing in it that would break the line it is sent in or the file
       it is kept in, and no path longer than an address */
    if ( !text_plain( cookie->name ) || !text_plain( cookie->value ) || !text_plain( cookie->domain ) ||
         !text_plain( cookie->path ) || str_len( cookie->path ) > PATH_MOST ) {
        cookie_free( cookie );
        return;
    }
    if ( has_domain && ( host_numbered( parts.host, parts.host_len ) ||
                         ( domain_shared( cookie->domain ) && str_len( cookie->domain ) != parts.host_len ) ) ) {
        /* a domain named where there is none to name, or one that is
           not the site's alone: the cookie is the host's only */
        xfree( cookie->domain );
        cookie->domain = try_dupn( parts.host, parts.host_len );
        if ( cookie->domain == NULL ) {
            cookie_free( cookie );
            return;
        }
        cookie->flags |= CF_HOST_ONLY;
    } else if ( has_domain && ( !in_domain( parts.host, parts.host_len, cookie->domain ) ||
                                str_chr( cookie->domain, '.' ) == NULL ) ) {
        /* a domain named must be the host's own, and more than a last part */
        cookie_free( cookie );
        return;
    }
    store( cookie );
}

void cookie_header( const char *url, BUF *out )
{
    URLPARTS parts;
    COOKIE **link;
    uint32_t now = stamp_now();
    int      count = 0;

    if ( !url_split( url, &parts ) || parts.host_len == 0 ) return;
    for ( link = &cookies; *link; ) {
        COOKIE *cookie = *link;

        if ( cookie->expires && cookie->expires <= now ) {
            remove_at( link );          /* run out */
            changed = 1;
            continue;
        }
        link = &cookie->next;
        if ( ( cookie->flags & CF_SECURE ) && parts.scheme != US_HTTPS ) continue;
        if ( cookie->flags & CF_HOST_ONLY ) {
            if ( str_len( cookie->domain ) != parts.host_len || str_nicmp( cookie->domain, parts.host, parts.host_len ) != 0 ) {
                continue;
            }
        } else if ( !in_domain( parts.host, parts.host_len, cookie->domain ) ) {
            continue;
        }
        if ( !under_path( parts.path, parts.path_len, cookie->path ) ) continue;
        buf_puts( out, count++ ? "; " : "Cookie: " );
        buf_puts( out, cookie->name );
        buf_putc( out, '=' );
        buf_puts( out, cookie->value );
    }
    if ( count ) buf_puts( out, "\r\n" );
}

/* ------------------------------------------------------------------ */
/* between runs: a line a cookie, its parts with tabs between          */
/*   domain  flags  path  expires  name  value                         */
/* ------------------------------------------------------------------ */
static int file_path( char *path )
{
    return sfmt( path, PATH_LEN, "%sCERULEAN.CKY", sys_program_dir() ) > 0;
}

void cookies_start( void )
{
    char         path[PATH_LEN];
    uint32_t     handle, size = 0, now = stamp_now();
    unsigned int done = 0, pos = 0;
    char        *text;

    if ( !file_path( path ) || sys_open_read( path, &handle ) != 0 ) return;
    if ( sys_file_size( handle, &size ) != 0 || size > 0x200000UL || ( text = (char *)try_alloc( size + 1 ) ) == NULL ) {
        sys_close( handle );
        return;
    }
    if ( sys_read( handle, text, size, &done ) != 0 ) done = 0;
    sys_close( handle );
    text[done] = 0;
    while ( pos < done ) {
        char   *field[6];
        int     count = 0, digits;
        COOKIE *cookie;

        field[count++] = text + pos;
        while ( pos < done && text[pos] != '\n' ) {
            if ( text[pos] == '\t' && count < 6 ) {
                text[pos] = 0;
                field[count++] = text + pos + 1;
            }
            pos++;
        }
        if ( pos > 0 && text[pos - 1] == '\r' ) text[pos - 1] = 0;
        text[pos++] = 0;
        if ( count < 6 || field[0][0] == 0 || field[2][0] != '/' || field[4][0] == 0 ) continue;
        cookie = (COOKIE *)try_alloc( sizeof( *cookie ) );
        if ( cookie == NULL ) break;
        mem_set( cookie, 0, sizeof( *cookie ) );
        cookie->domain = try_dup( field[0] );
        cookie->flags = (int)dec_parse( field[1], &digits ) & ( CF_SECURE | CF_HOST_ONLY );
        cookie->path = try_dup( field[2] );
        cookie->expires = dec_parse( field[3], &digits );
        cookie->name = try_dup( field[4] );
        cookie->value = try_dup( field[5] );
        if ( cookie->domain == NULL || cookie->path == NULL || cookie->name == NULL || cookie->value == NULL ||
             cookie->expires <= now || ncookies >= COOKIES_MOST ) {
            cookie_free( cookie );
            continue;
        }
        cookie->next = cookies;
        cookies = cookie;
        ncookies++;
    }
    xfree( text );
    changed = 0;
}

void cookies_stop( void )
{
    char         path[PATH_LEN], number[16];
    uint32_t     now = stamp_now();
    COOKIE      *cookie;
    BUF          out;

    if ( changed && file_path( path ) ) {
        buf_init( &out );
        for ( cookie = cookies; cookie; cookie = cookie->next ) {
            /* the ones with a date, and nothing a line could not hold */
            if ( cookie->expires <= now || str_chr( cookie->value, '\t' ) || str_chr( cookie->value, '\n' ) ||
                 str_chr( cookie->name, '\t' ) || str_chr( cookie->name, '\n' ) || str_chr( cookie->path, '\t' ) ||
                 str_chr( cookie->path, '\n' ) || str_chr( cookie->domain, '\t' ) || str_chr( cookie->domain, '\n' ) ) {
                continue;
            }
            buf_puts( &out, cookie->domain );
            buf_putc( &out, '\t' );
            buf_puts( &out, fmt_dec( (unsigned int)cookie->flags, 0, number ) );
            buf_putc( &out, '\t' );
            buf_puts( &out, cookie->path );
            buf_putc( &out, '\t' );
            buf_puts( &out, fmt_dec( (unsigned int)cookie->expires, 0, number ) );
            buf_putc( &out, '\t' );
            buf_puts( &out, cookie->name );
            buf_putc( &out, '\t' );
            buf_puts( &out, cookie->value );
            buf_puts( &out, "\r\n" );
        }
        if ( !out.failed ) file_replace( path, out.data, out.len );
        buf_free( &out );
    }
    while ( cookies ) remove_at( &cookies );
    changed = 0;
}
