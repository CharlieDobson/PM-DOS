/*
 * URL.C - addresses (URL.H).
 *
 * The rules are RFC 3986's for putting a reference against a base,
 * with the leniency every browser has and pages count on: white space
 * round an address is dropped, tabs and line ends inside it vanish, a
 * backslash in a web address is a slash, and "http:/host" with one
 * slash or three is still that host.
 */
#include "url.h"

static const char hex_digits[] = "0123456789ABCDEF";

/* ------------------------------------------------------------------ */
/* schemes                                                             */
/* ------------------------------------------------------------------ */

/* the length of the scheme's name when "text" begins with one and its
   colon, else 0.  One letter and a colon is a drive, not a scheme. */
static unsigned int scheme_span( const char *text, unsigned int len )
{
    unsigned int pos;

    if ( len < 3 || !IS_ALPHA( text[0] ) ) return 0;
    for ( pos = 1; pos < len; pos++ ) {
        if ( text[pos] == ':' ) return pos >= 2 ? pos : 0;
        if ( !IS_ALNUM( text[pos] ) && text[pos] != '+' && text[pos] != '-' && text[pos] != '.' ) return 0;
    }
    return 0;
}

static int scheme_of( const char *text, unsigned int span )
{
    if ( span == 0 ) return US_NONE;
    if ( strn_ieq( text, span, "http" ) ) return US_HTTP;
    if ( strn_ieq( text, span, "https" ) ) return US_HTTPS;
    if ( strn_ieq( text, span, "file" ) ) return US_FILE;
    if ( strn_ieq( text, span, "data" ) ) return US_DATA;
    if ( strn_ieq( text, span, "about" ) ) return US_ABOUT;
    return US_OTHER;
}

int url_scheme( const char *url )
{
    unsigned int len = str_len( url );

    return scheme_of( url, scheme_span( url, len ) );
}

static const char *scheme_name( int scheme )
{
    switch ( scheme ) {
    case US_HTTPS: return "https";
    case US_FILE:  return "file";
    default:       return "http";
    }
}

static unsigned int scheme_port( int scheme )
{
    switch ( scheme ) {
    case US_HTTP:  return 80;
    case US_HTTPS: return 443;
    default:       return 0;
    }
}

/* ------------------------------------------------------------------ */
/* a whole address in its parts                                        */
/* ------------------------------------------------------------------ */
int url_split( const char *url, URLPARTS *parts )
{
    unsigned int len = str_len( url ), span = scheme_span( url, len );
    const char  *pos, *end = url + len, *mark, *host_end;

    mem_set( parts, 0, sizeof( *parts ) );
    parts->scheme = scheme_of( url, span );
    if ( parts->scheme != US_HTTP && parts->scheme != US_HTTPS && parts->scheme != US_FILE ) return 0;
    pos = url + span + 1;
    if ( end - pos >= 2 && pos[0] == '/' && pos[1] == '/' ) pos += 2;

    /* the authority: [user@]host[:port] */
    mark = pos;
    while ( pos < end && *pos != '/' && *pos != '?' && *pos != '#' ) pos++;
    host_end = pos;
    {
        const char *scan;

        for ( scan = mark; scan < host_end; scan++ ) {
            if ( *scan == '@' ) mark = scan + 1;
        }
        parts->host = mark;
        scan = mark;
        if ( scan < host_end && *scan == '[' ) {
            while ( scan < host_end && *scan != ']' ) scan++;
        }
        while ( scan < host_end && *scan != ':' ) scan++;
        parts->host_len = (unsigned int)( scan - mark );
        parts->port = scheme_port( parts->scheme );
        if ( scan < host_end ) {
            unsigned int port = 0;
            int          digits = 0;

            for ( scan++; scan < host_end && IS_DIGIT( *scan ); scan++ ) {
                if ( port < 100000 ) port = port * 10 + (unsigned int)( *scan - '0' );
                digits = 1;
            }
            if ( digits && port <= 65535 ) parts->port = port;
        }
    }

    parts->path = pos;
    while ( pos < end && *pos != '?' && *pos != '#' ) pos++;
    parts->path_len = (unsigned int)( pos - parts->path );
    parts->request_len = parts->path_len;
    if ( pos < end && *pos == '?' ) {
        parts->query = ++pos;
        while ( pos < end && *pos != '#' ) pos++;
        parts->query_len = (unsigned int)( pos - parts->query );
        parts->request_len += 1 + parts->query_len;
    }
    if ( pos < end && *pos == '#' ) {
        parts->frag = pos + 1;
        parts->frag_len = (unsigned int)( end - pos - 1 );
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* tidying                                                             */
/* ------------------------------------------------------------------ */

/* "len" bytes added with what cannot stand in an address written as
   %XX.  A '%' is left: what is there is taken to be escaped already. */
static void put_escaped( BUF *out, const char *text, unsigned int len, int is_path )
{
    unsigned int i;

    for ( i = 0; i < len; i++ ) {
        unsigned int byte = (uint8_t)text[i];
        int          bad = byte <= 0x20 || byte >= 0x7F || byte == '"' || byte == '<' || byte == '>';

        if ( is_path && ( byte == '`' || byte == '{' || byte == '}' ) ) bad = 1;
        if ( bad ) {
            buf_putc( out, '%' );
            buf_putc( out, hex_digits[byte >> 4] );
            buf_putc( out, hex_digits[byte & 15] );
        } else {
            buf_putc( out, (int)byte );
        }
    }
}

/* "." and ".." taken out of a path that begins with a slash, in place
   -> its new length (RFC 3986, 5.2.4) */
static unsigned int remove_dots( char *path, unsigned int len )
{
    unsigned int in = 0, out = 0;

    while ( in < len ) {
        unsigned int slash = in, seg, seg_len;

        in++;                                   /* the slash */
        seg = in;
        while ( in < len && path[in] != '/' ) in++;
        seg_len = in - seg;
        if ( seg_len == 1 && path[seg] == '.' ) {
            if ( in >= len ) path[out++] = '/';
            continue;
        }
        if ( seg_len == 2 && path[seg] == '.' && path[seg + 1] == '.' ) {
            while ( out > 0 ) {
                out--;
                if ( path[out] == '/' ) break;
            }
            if ( in >= len ) path[out++] = '/';
            continue;
        }
        mem_cpy( path + out, path + slash, in - slash );
        out += in - slash;
    }
    if ( out == 0 ) path[out++] = '/';
    return out;
}

/* The tidy form of a web or file address added to "out": "rest" is
   what follows the scheme's colon, as it came. */
static void tidy( BUF *out, int scheme, const char *rest, unsigned int len )
{
    const char *pos = rest, *end = rest + len, *mark;
    int         web = scheme != US_FILE;
    BUF         path;

    buf_puts( out, scheme_name( scheme ) );
    buf_puts( out, "://" );
    while ( pos < end && ( *pos == '/' || *pos == '\\' ) ) pos++;

    if ( web ) {
        const char  *host_end, *scan;
        unsigned int port = 0;
        int          digits = 0;

        mark = pos;
        while ( pos < end && *pos != '/' && *pos != '\\' && *pos != '?' && *pos != '#' ) pos++;
        host_end = pos;
        for ( scan = mark; scan < host_end; scan++ ) {
            if ( *scan == '@' ) mark = scan + 1;        /* a user name is not kept */
        }
        scan = mark;
        if ( scan < host_end && *scan == '[' ) {
            while ( scan < host_end && *scan != ']' ) scan++;
        }
        while ( scan < host_end && *scan != ':' ) scan++;
        for ( ; mark < scan; mark++ ) {
            unsigned int byte = (uint8_t)*mark;

            /* a name with a letter outside ASCII keeps it, escaped: the
               lookup then fails, which is better than leaving the
               letter out and asking for some other name */
            if ( byte > 0x20 && byte < 0x7F && byte != '%' && byte != '"' && byte != '<' && byte != '>' ) {
                buf_putc( out, ch_lower( (int)byte ) );
            } else {
                buf_putc( out, '%' );
                buf_putc( out, hex_digits[byte >> 4] );
                buf_putc( out, hex_digits[byte & 15] );
            }
        }
        if ( scan < host_end ) {
            for ( scan++; scan < host_end && IS_DIGIT( *scan ); scan++ ) {
                if ( port < 100000 ) port = port * 10 + (unsigned int)( *scan - '0' );
                digits = 1;
            }
            if ( digits && port != scheme_port( scheme ) && port <= 65535 ) {
                char number[12];

                buf_putc( out, ':' );
                buf_puts( out, fmt_dec( port, 0, number ) );
            }
        }
    }

    /* the path: a slash in front, backslashes turned, dots removed */
    mark = pos;
    while ( pos < end && *pos != '?' && *pos != '#' ) pos++;
    buf_init( &path );
    buf_putc( &path, '/' );
    if ( mark < pos && ( *mark == '/' || *mark == '\\' ) ) mark++;
    buf_put( &path, mark, (unsigned int)( pos - mark ) );
    if ( path.failed ) {
        out->failed = 1;
    } else {
        unsigned int i;

        for ( i = 0; i < path.len; i++ ) {
            if ( path.data[i] == '\\' ) path.data[i] = '/';
            if ( !web && path.data[i] == '|' && i == 2 ) path.data[i] = ':';   /* file:///C|/ */
        }
        if ( !web && path.len > 3 && IS_ALPHA( path.data[1] ) && path.data[2] == ':' && path.data[3] == '/' ) {
            /* on a disk ".." stops at the root of the drive */
            path.len = 3 + remove_dots( (char *)path.data + 3, path.len - 3 );
        } else {
            path.len = remove_dots( (char *)path.data, path.len );
        }
        put_escaped( out, (const char *)path.data, path.len, 1 );
    }
    buf_free( &path );

    if ( pos < end && *pos == '?' ) {
        mark = pos;
        while ( pos < end && *pos != '#' ) pos++;
        put_escaped( out, mark, (unsigned int)( pos - mark ), 0 );
    }
    if ( pos < end ) put_escaped( out, pos, (unsigned int)( end - pos ), 0 );
}

/* what a finished buffer hands back: its block, or NULL when memory
   ran out on the way */
static char *finish( BUF *out )
{
    if ( out->failed || !buf_room( out, 1 ) ) {
        buf_free( out );
        return NULL;
    }
    return (char *)buf_take( out, NULL );
}

/* ------------------------------------------------------------------ */
/* a reference against a base                                          */
/* ------------------------------------------------------------------ */
char *url_resolve( const char *base, const char *ref )
{
    BUF          clean, out;
    unsigned int span, i, len = str_len( ref );
    int          scheme;
    URLPARTS     from;

    /* the reference without the white space round it and the tabs and
       line ends in it */
    buf_init( &clean );
    buf_init( &out );
    while ( len > 0 && (uint8_t)ref[len - 1] <= 0x20 ) len--;
    for ( i = 0; i < len && (uint8_t)ref[i] <= 0x20; i++ ) {
    }
    for ( ; i < len; i++ ) {
        if ( ref[i] != '\t' && ref[i] != '\n' && ref[i] != '\r' ) buf_putc( &clean, ref[i] );
    }
    if ( !buf_room( &clean, 1 ) ) {
        buf_free( &clean );
        return NULL;
    }
    clean.data[clean.len] = 0;

    span = scheme_span( (const char *)clean.data, clean.len );
    scheme = scheme_of( (const char *)clean.data, span );
    if ( scheme == US_HTTP || scheme == US_HTTPS || scheme == US_FILE ) {
        tidy( &out, scheme, (const char *)clean.data + span + 1, clean.len - span - 1 );
        buf_free( &clean );
        return finish( &out );
    }
    if ( scheme != US_NONE || !url_split( base, &from ) ) {
        return finish( &clean );                /* as it is: nothing here fetches it */
    }

    if ( clean.len >= 2 && clean.data[0] == '/' && clean.data[1] == '/' ) {
        tidy( &out, from.scheme, (const char *)clean.data, clean.len );
    } else if ( from.scheme == US_FILE && clean.len >= 2 && IS_ALPHA( clean.data[0] ) && clean.data[1] == ':' ) {
        /* a page on a disk names a file by its drive */
        BUF raw;

        buf_init( &raw );
        buf_puts( &raw, "///" );
        buf_put( &raw, clean.data, clean.len );
        if ( raw.failed ) out.failed = 1;
        else tidy( &out, US_FILE, (const char *)raw.data, raw.len );
        buf_free( &raw );
    } else {
        BUF         raw;
        const char *text = (const char *)clean.data;
        int         first = clean.len ? text[0] : 0;

        buf_init( &raw );
        buf_puts( &raw, "//" );
        buf_put( &raw, from.host, (unsigned int)( from.path - from.host ) );
        if ( first == '/' || ( first == '\\' && from.scheme != US_FILE ) ) {
            /* the reference's own path: on a disk, from the root of
               the drive the page is on */
            if ( from.scheme == US_FILE && from.path_len >= 3 && from.path[0] == '/' && IS_ALPHA( from.path[1] ) &&
                 from.path[2] == ':' ) {
                buf_put( &raw, from.path, 3 );
            }
        } else if ( first == '?' || first == '#' || first == 0 ) {
            buf_put( &raw, from.path, from.path_len );
            if ( first != '?' && from.query ) {
                buf_putc( &raw, '?' );
                buf_put( &raw, from.query, from.query_len );
            }
        } else {
            unsigned int dir = from.path_len;

            while ( dir > 0 && from.path[dir - 1] != '/' ) dir--;
            buf_put( &raw, from.path, dir );
            if ( dir == 0 ) buf_putc( &raw, '/' );
        }
        buf_put( &raw, text, clean.len );
        if ( raw.failed ) out.failed = 1;
        else tidy( &out, from.scheme, (const char *)raw.data, raw.len );
        buf_free( &raw );
    }
    buf_free( &clean );
    return finish( &out );
}

/* ------------------------------------------------------------------ */
/* files                                                               */
/* ------------------------------------------------------------------ */
char *url_from_path( const char *path )
{
    BUF          out;
    unsigned int i;

    buf_init( &out );
    buf_puts( &out, "file:///" );
    for ( i = 0; path[i]; i++ ) {
        unsigned int byte = (uint8_t)path[i];

        if ( byte == '\\' ) {
            buf_putc( &out, '/' );
        } else if ( byte <= 0x20 || byte >= 0x7F || byte == '%' || byte == '#' || byte == '?' || byte == '"' ||
                    byte == '<' || byte == '>' ) {
            buf_putc( &out, '%' );
            buf_putc( &out, hex_digits[byte >> 4] );
            buf_putc( &out, hex_digits[byte & 15] );
        } else {
            buf_putc( &out, (int)byte );
        }
    }
    return finish( &out );
}

unsigned int url_unescape( char *text )
{
    unsigned int in = 0, out = 0;

    while ( text[in] ) {
        if ( text[in] == '%' && hex_val( text[in + 1] ) >= 0 && hex_val( text[in + 2] ) >= 0 ) {
            int byte = hex_val( text[in + 1] ) * 16 + hex_val( text[in + 2] );

            /* a NUL would end the string early: the three characters stay */
            if ( byte != 0 ) {
                text[out++] = (char)byte;
                in += 3;
                continue;
            }
        }
        text[out++] = text[in++];
    }
    text[out] = 0;
    return out;
}

int url_to_path( const char *url, char *path, unsigned int max )
{
    URLPARTS     parts;
    unsigned int i, len;
    const char  *from;

    if ( !url_split( url, &parts ) || parts.scheme != US_FILE ) return 0;
    from = parts.path;
    len = parts.path_len;
    if ( len > 0 && from[0] == '/' ) {
        from++;
        len--;
    }
    if ( len == 0 || len + 1 > max ) return 0;
    mem_cpy( path, from, len );
    path[len] = 0;
    len = url_unescape( path );
    for ( i = 0; i < len; i++ ) {
        if ( path[i] == '/' ) path[i] = '\\';
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* what the user typed                                                 */
/* ------------------------------------------------------------------ */
char *url_typed( const char *text )
{
    unsigned int len = str_len( text ), span, i;
    char        *whole, *result;

    while ( len > 0 && (uint8_t)text[len - 1] <= 0x20 ) len--;
    while ( len > 0 && (uint8_t)text[0] <= 0x20 ) {
        text++;
        len--;
    }
    if ( len == 0 ) return try_dup( "about:blank" );
    whole = (char *)try_alloc( len + 8 );
    if ( whole == NULL ) return NULL;

    /* a DOS path: a drive, or a backslash in front */
    if ( text[0] == '\\' || ( len >= 2 && IS_ALPHA( text[0] ) && text[1] == ':' &&
                              ( len == 2 || text[2] == '\\' || text[2] == '/' ) ) ) {
        mem_cpy( whole, text, len );
        whole[len] = 0;
        result = url_from_path( whole );
        xfree( whole );
        return result;
    }

    /* a scheme - unless what follows the colon is a port's digits, as
       in "server:8080/page" */
    span = scheme_span( text, len );
    if ( span ) {
        for ( i = span + 1; i < len && IS_DIGIT( text[i] ); i++ ) {
        }
        if ( i > span + 1 && ( i == len || text[i] == '/' ) ) span = 0;
    }
    if ( span ) {
        mem_cpy( whole, text, len );
        whole[len] = 0;
    } else {
        str_cpy( whole, "http://" );
        mem_cpy( whole + 7, text, len );
        whole[len + 7] = 0;
    }
    result = url_resolve( "about:blank", whole );
    xfree( whole );
    return result;
}

/* ------------------------------------------------------------------ */
/* fragments                                                           */
/* ------------------------------------------------------------------ */
int url_same_page( const char *lhs, const char *rhs )
{
    for ( ;; ) {
        int left = ( *lhs == '#' ) ? 0 : *lhs, right = ( *rhs == '#' ) ? 0 : *rhs;

        if ( left != right ) return 0;
        if ( left == 0 ) return 1;
        lhs++;
        rhs++;
    }
}

int url_fragment( const char *url, char *out, unsigned int max )
{
    const char  *mark = str_chr( url, '#' );
    unsigned int len;

    if ( mark == NULL || max == 0 ) return 0;
    mark++;
    len = str_len( mark );
    if ( len + 1 > max ) len = max - 1;
    mem_cpy( out, mark, len );
    out[len] = 0;
    url_unescape( out );
    return 1;
}

/* ------------------------------------------------------------------ */
/* forms, base64, data:                                                */
/* ------------------------------------------------------------------ */
void url_form_put( BUF *out, const char *text, unsigned int len )
{
    unsigned int i;

    for ( i = 0; i < len; i++ ) {
        unsigned int byte = (uint8_t)text[i];

        if ( IS_ALNUM( byte ) || byte == '*' || byte == '-' || byte == '.' || byte == '_' ) {
            buf_putc( out, (int)byte );
        } else if ( byte == ' ' ) {
            buf_putc( out, '+' );
        } else {
            buf_putc( out, '%' );
            buf_putc( out, hex_digits[byte >> 4] );
            buf_putc( out, hex_digits[byte & 15] );
        }
    }
}

static int base64_val( int ch )
{
    if ( ch >= 'A' && ch <= 'Z' ) return ch - 'A';
    if ( ch >= 'a' && ch <= 'z' ) return ch - 'a' + 26;
    if ( ch >= '0' && ch <= '9' ) return ch - '0' + 52;
    if ( ch == '+' || ch == '-' ) return 62;
    if ( ch == '/' || ch == '_' ) return 63;
    return -1;
}

unsigned int base64_decode( const char *text, unsigned int len, uint8_t *out )
{
    unsigned int i, made = 0, bits = 0, held = 0;

    for ( i = 0; i < len; i++ ) {
        int val = base64_val( text[i] );

        if ( val < 0 ) {
            if ( IS_SPACE( text[i] ) ) continue;
            break;                              /* '=' or something that is not base64 */
        }
        held = ( held << 6 ) | (unsigned int)val;
        bits += 6;
        if ( bits >= 8 ) {
            bits -= 8;
            out[made++] = (uint8_t)( held >> bits );
        }
    }
    return made;
}

int url_data( const char *url, char *mime, unsigned int mime_max, uint8_t **bytes, unsigned int *len )
{
    const char  *head, *comma, *scan;
    unsigned int body_len, i;
    int          base64 = 0;
    char        *body;
    uint8_t     *made;

    *bytes = NULL;
    *len = 0;
    if ( url_scheme( url ) != US_DATA || mime_max < 12 ) return 0;
    head = url + 5;
    comma = str_chr( head, ',' );
    if ( comma == NULL ) return 0;

    /* the kind, then ;parameters: only ";base64" matters */
    for ( i = 0, scan = head; scan < comma && *scan != ';'; scan++ ) {
        if ( i + 1 < mime_max && (uint8_t)*scan > 0x20 ) mime[i++] = (char)ch_lower( *scan );
    }
    mime[i] = 0;
    if ( i == 0 ) str_cpy( mime, "text/plain" );
    while ( scan < comma ) {
        const char *word = ++scan;

        while ( scan < comma && *scan != ';' ) scan++;
        if ( strn_ieq( word, (unsigned int)( scan - word ), "base64" ) ) base64 = 1;
    }

    body_len = str_len( comma + 1 );
    body = (char *)try_alloc( body_len + 1 );
    if ( body == NULL ) return 0;
    mem_cpy( body, comma + 1, body_len + 1 );
    body_len = url_unescape( body );
    if ( !base64 ) {
        *bytes = (uint8_t *)body;
        *len = body_len;
        return 1;
    }
    made = (uint8_t *)try_alloc( body_len / 4 * 3 + 4 );
    if ( made == NULL ) {
        xfree( body );
        return 0;
    }
    *len = base64_decode( body, body_len, made );
    *bytes = made;
    xfree( body );
    return 1;
}
