/*
 * RTSTR.C - the string calls the bigger programs add to RTMEM.C's
 * (RT.H): lower case, a compare with a length, a path cut to its end,
 * digits read, a word looked for in a block of memory, and the
 * directories of PATH one by one.
 */
#include "rt.h"

int ch_lower( int ch )
{
    ch &= 0xFF;
    if ( ch >= 'A' && ch <= 'Z' ) {
        ch += 'a' - 'A';
    }
    return ch;
}

int str_ncmp( const char *lhs, const char *rhs, unsigned int len )
{
    for ( ; len; len--, lhs++, rhs++ ) {
        if ( *lhs != *rhs ) {
            return (int)(uint8_t)*lhs - (int)(uint8_t)*rhs;
        }
        if ( *lhs == 0 ) {
            return 0;
        }
    }
    return 0;
}

/* a path copied into "max" bytes, the NUL included.  One too long for
   them keeps its end - the file's name and the directories nearest it -
   after "..." where it was cut, from a backslash when the part kept has
   one: "...\DIR\FILE.TXT".  0 says it was cut. */
int str_cpy_tail( char *dst, const char *src, unsigned int max )
{
    unsigned int len = str_len( src ), from, at;

    if ( max == 0 ) {
        return 0;
    }
    if ( len + 1 <= max ) {
        mem_cpy( dst, src, len + 1 );
        return 1;
    }
    if ( max < 5 ) {                        /* no room for "..." and a character */
        mem_cpy( dst, src + len - (max - 1), max - 1 );
        dst[max - 1] = 0;
        return 0;
    }
    from = len - (max - 4);                 /* the most that fits after "..." */
    for ( at = from; at + 1 < len; at++ ) {
        if ( src[at] == '\\' || src[at] == '/' ) {
            from = at;
            break;
        }
    }
    mem_cpy( dst + 3, src + from, len - from + 1 );     /* first: dst may be src */
    mem_cpy( dst, "...", 3 );
    return 0;
}

unsigned int dec_parse( const char *str, int *ok )
{
    unsigned int val = 0;

    *ok = 0;
    while ( *str >= '0' && *str <= '9' ) {
        val = val * 10 + (unsigned int)(*str - '0');
        *ok = 1;
        str++;
    }
    if ( *str ) {
        *ok = 0;
    }
    return val;
}

int mem_ifind( const uint8_t *hay, unsigned int len, const char *needle )
{
    unsigned int nlen = str_len( needle ), pos, at;
    int one, two;

    if ( nlen == 0 || nlen > len ) {
        return -1;
    }
    /* the first letter in both cases, so most bytes are passed over
       with two compares and no call */
    one = ch_upper( needle[0] );
    two = ch_lower( one );
    for ( pos = 0; pos + nlen <= len; pos++ ) {
        if ( hay[pos] != one && hay[pos] != two ) {
            continue;
        }
        for ( at = 1; at < nlen && ch_upper( hay[pos + at] ) == ch_upper( needle[at] ); at++ ) {
        }
        if ( at == nlen ) {
            return (int)pos;
        }
    }
    return -1;
}

int mem_find( const uint8_t *hay, unsigned int len, const char *needle )
{
    unsigned int nlen = str_len( needle ), pos;

    if ( nlen == 0 || nlen > len ) {
        return -1;
    }
    for ( pos = 0; pos + nlen <= len; pos++ ) {
        if ( hay[pos] == (uint8_t)needle[0] && mem_cmp( hay + pos, needle, nlen ) == 0 ) {
            return (int)pos;
        }
    }
    return -1;
}

int path_next( const char **list, const char *name, char *out, unsigned int max )
{
    const char *dir = *list;
    unsigned int len, end;

    while ( dir && *dir ) {
        for ( len = 0; dir[len] && dir[len] != ';'; len++ ) {
        }
        *list = dir[len] ? dir + len + 1 : dir + len;
        if ( len && len + str_len( name ) + 2 <= max ) {   /* a "\", the name, the NUL */
            mem_cpy( out, dir, len );
            end = len;
            if ( out[end - 1] != '\\' && out[end - 1] != ':' ) {
                out[end++] = '\\';
            }
            str_cpy( out + end, name );
            return 1;
        }
        dir = *list;
    }
    return 0;
}
