/*
 * RT.C - what DOSSHELL has of its own beside the runtime it links from
 * CMD\LIB (RT.H): upper case in place, numbers with the country's
 * thousands separator, and the parts of a file name.
 */
#include "shell.h"

/* ------------------------------------------------------------------ */
/* strings                                                             */
/* ------------------------------------------------------------------ */

void str_upper( char *str )
{
    for ( ; *str; str++ ) {
        *str = (char)ch_upper( *str );
    }
}

/* ------------------------------------------------------------------ */
/* numbers                                                             */
/* ------------------------------------------------------------------ */

static char group_sep = ',';

void fmt_group_set( int sep )
{
    group_sep = (char)sep;
}

static char *fmt_any( unsigned int val, int width, char *buf, int grouped )
{
    char digits[16];
    int count = 0, pos = 0, done = 0;

    do {
        if ( grouped && done && done % 3 == 0 ) {
            digits[count++] = group_sep;
        }
        digits[count++] = (char)('0' + val % 10);
        val /= 10;
        done++;
    } while ( val );
    while ( width-- > count ) {
        buf[pos++] = ' ';
    }
    while ( count ) {
        buf[pos++] = digits[--count];
    }
    buf[pos] = 0;
    return buf;
}

char *fmt_dec( unsigned int val, int width, char *buf )
{
    return fmt_any( val, width, buf, 0 );
}

char *fmt_num( unsigned int val, int width, char *buf )
{
    return fmt_any( val, width, buf, 1 );
}

char *fmt_dec2( unsigned int val, char *buf )
{
    buf[0] = (char)('0' + (val / 10) % 10);
    buf[1] = (char)('0' + val % 10);
    buf[2] = 0;
    return buf;
}

/* ------------------------------------------------------------------ */
/* file names                                                          */
/* ------------------------------------------------------------------ */

const char *path_name( const char *path )
{
    const char *name = path;

    for ( ; *path; path++ ) {
        if ( *path == '\\' || *path == '/' || *path == ':' ) {
            name = path + 1;
        }
    }
    return name;
}

const char *path_ext( const char *path )
{
    const char *name = path_name( path );
    const char *dot = str_rchr( name, '.' );

    return dot ? dot + 1 : name + str_len( name );
}

/* "dir" and "name" with one backslash between them: 0 if too long */
int path_join( char *dst, const char *dir, const char *name, unsigned int max )
{
    unsigned int len;

    if ( !str_cpyn( dst, dir, max ) ) {
        return 0;
    }
    len = str_len( dst );
    if ( len && dst[len - 1] != '\\' && dst[len - 1] != ':' ) {
        if ( !str_catn( dst, "\\", max ) ) {
            return 0;
        }
    }
    return str_catn( dst, name, max );
}

/* DOS's wildcards, on the name as it is spelled: '?' is any one
   character, '*' any run of them, and "*.*" matches a name with no
   dot in it too, as it does for DIR */
static int wild_part( const char *pattern, const char *name )
{
    for ( ;; ) {
        if ( *pattern == '*' ) {
            pattern++;
            if ( *pattern == 0 ) {
                return 1;
            }
            for ( ; *name; name++ ) {
                if ( wild_part( pattern, name ) ) {
                    return 1;
                }
            }
            return wild_part( pattern, name );
        }
        if ( *pattern == 0 ) {
            return *name == 0;
        }
        if ( *name == 0 ) {
            return 0;
        }
        if ( *pattern != '?' && ch_upper( *pattern ) != ch_upper( *name ) ) {
            return 0;
        }
        pattern++;
        name++;
    }
}

int wild_match( const char *pattern, const char *name )
{
    unsigned int len = str_len( pattern );
    char base[80];

    if ( wild_part( pattern, name ) ) {
        return 1;
    }
    /* "X.*" and "*.*" take a name with no extension */
    if ( len >= 2 && len < sizeof( base ) && pattern[len - 2] == '.' && pattern[len - 1] == '*'
         && str_chr( name, '.' ) == NULL ) {
        mem_cpy( base, pattern, len - 2 );
        base[len - 2] = 0;
        return wild_part( base, name );
    }
    return 0;
}
