/*
 * NETSAY.C - a line for a card driver to say, built a piece at a time
 *
 * The drivers with lines of their own to say at the load (EL3C509,
 * EL3C515, EXP16, RTL8169, IXGBE) each kept a copy of this; now they
 * link this file behind NETCORE.C.  The drivers that say only NETCORE's
 * "found" line do not link it, so its buffer is not in them.
 *
 * net_say_begin takes the size of the line the driver had: what does
 * not fit in SIZE - 3 characters is left off, so the CR LF and the end
 * always have room.  See NETDRV.H.
 */
#include "netdrv.h"

#define SAY_MOST    112                 /* the largest SIZE a driver asks */

static char say_buf[SAY_MOST];
static int  say_len, say_room;

void net_say_begin( unsigned int size, const char *lead )
{
    say_len = 0;
    say_room = (int)( size <= SAY_MOST ? size : SAY_MOST ) - 3;
    net_say_text( lead );
}

void net_say_text( const char *text )
{
    while ( *text && say_len < say_room ) say_buf[say_len++] = *text++;
}

void net_say_hex( uint32_t value, int digits )
{
    static const char hexdig[] = "0123456789ABCDEF";
    int shift;

    for ( shift = ( digits - 1 ) * 4; shift >= 0; shift -= 4 ) {
        if ( say_len < say_room ) say_buf[say_len++] = hexdig[( value >> shift ) & 15];
    }
}

void net_say_dec( unsigned int value )
{
    char digits[12];
    int  n = 0;

    do { digits[n++] = (char)( '0' + value % 10 ); value /= 10; } while ( value && n < 11 );
    while ( n && say_len < say_room ) say_buf[say_len++] = digits[--n];
}

void net_say_end( void )
{
    say_buf[say_len++] = '\r';
    say_buf[say_len++] = '\n';
    say_buf[say_len] = 0;
    net_print( say_buf );
}
