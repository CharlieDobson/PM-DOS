/*
 * RTDEC.C - fmt_dec (RT.H): a number in decimal for the programs that
 * have no sfmt.  "buf" takes ten digits and the NUL, or "width" and the
 * NUL when that is more.
 */
#include "rt.h"

char *fmt_dec( unsigned int val, int width, char *buf )
{
    char digits[12];
    int count = 0, pos = 0;

    do {
        digits[count++] = (char)('0' + val % 10);
        val /= 10;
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
