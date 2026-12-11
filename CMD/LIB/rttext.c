/*
 * RTTEXT.C - lines of text, and a 64-bit count in grouped digits
 * (RTTEXT.H).
 */
#include "rttext.h"

void tx_init( TEXT *text )
{
    text->line = NULL;
    text->count = text->cap = 0;
}

void tx_free( TEXT *text )
{
    int index;

    for ( index = 0; index < text->count; index++ ) {
        xfree( text->line[index] );
    }
    xfree( text->line );
    tx_init( text );
}

void tx_add( TEXT *text, const char *line )
{
    char **grown;

    if ( text->count == text->cap ) {
        text->cap = text->cap ? text->cap * 2 : 32;
        grown = (char **)xalloc( (unsigned int)text->cap * sizeof( char * ) );
        if ( text->count ) {
            mem_cpy( grown, text->line, (unsigned int)text->count * sizeof( char * ) );
        }
        xfree( text->line );
        text->line = grown;
    }
    text->line[text->count++] = str_dup( line );
}

void __cdecl tx_addf( TEXT *text, const char *fmt, ... )
{
    char line[400];

    vfmt( line, sizeof( line ), fmt, VA_START( fmt ) );
    tx_add( text, line );
}

void tx_wrap( TEXT *text, const char *para, int width )
{
    char line[200];
    int len, cut;

    if ( width > (int)sizeof( line ) - 1 ) {
        width = sizeof( line ) - 1;
    }
    if ( width < 1 ) {
        width = 1;          /* a width of 0 or less never moved on: one
                               byte a line is the narrowest that ends */
    }
    for ( ;; ) {
        for ( len = 0; para[len] && para[len] != '\n'; len++ ) {
        }
        if ( len > width ) {
            for ( cut = width; cut > 0 && para[cut] != ' '; cut-- ) {
            }
            if ( cut == 0 ) {
                cut = width;                /* one word wider than the line */
            }
            mem_cpy( line, para, (unsigned int)cut );
            line[cut] = 0;
            tx_add( text, line );
            para += cut;
            while ( *para == ' ' ) {
                para++;
            }
            continue;
        }
        mem_cpy( line, para, (unsigned int)len );
        line[len] = 0;
        tx_add( text, line );
        para += len;
        if ( *para == 0 ) {
            break;
        }
        para++;
    }
}

char *fmt_bytes( uint64_t val, char *buf )
{
    char tmp[40];
    int len = 0, digits = 0;
    int group = fmt_group_get();
    char *cur = buf;

    do {
        if ( digits && digits % 3 == 0 && group ) {
            tmp[len++] = (char)group;
        }
        tmp[len++] = (char)('0' + div64( &val, 10 ));
        digits++;
    } while ( val != 0 );
    while ( len ) {
        *cur++ = tmp[--len];
    }
    *cur = 0;
    return buf;
}
