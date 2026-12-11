/*
 * RT.C - what MODE has of its own beside the runtime it links from
 * CMD\LIB (RT.H): a number in decimal with its length.
 */
#include "mode.h"

unsigned int num_str( char *buf, unsigned int val )
{
    char rev[10];
    unsigned int len = 0, pos = 0;

    do {
        rev[len++] = (char)('0' + val % 10);
        val /= 10;
    } while ( val );
    while ( len ) {
        buf[pos++] = rev[--len];
    }
    buf[pos] = 0;
    return pos;
}
