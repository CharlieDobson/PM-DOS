/*
 * TLSRT.C - the small C runtime the vendored NSTLS core (CMD\NET\TLS)
 * needs when it is linked into the TCP/IP driver for kernel-side TLS
 * sockets (SOCK_OPEN's SOCK_TLS flag).
 *
 * A 32-bit DEVICE= driver has no C runtime linked (-zl), and - unlike a
 * program - it must not call DOS, so PMCLIB's INT 21h heap is no use in
 * a driver.  These are the same functions PMCLIB gives a TLS program,
 * but the heap is one arena block grabbed ONCE, at driver load, through
 * tlsrt_init (NDS_ALLOC).  That matters: a TLS connection wants ~200K,
 * and by the time the WfW bridge drives the parked stack, WfW has taken
 * most of the arena - so the memory is reserved while it is still
 * plentiful, before WfW parks the kernel, and sub-allocated first fit.
 */
#define ND_DRIVER
#include "ndrv.h"
#include <stddef.h>
#include "blkmove.h"

/* RNG.C's seed, on a processor with no time-stamp counter (rng_timer)
   and on every one (rng_counts) */
uint32_t rng_timer( void );
int      rng_counts( uint32_t *out, int max );

/* ---- memory and string primitives (as PMCLIB, for the TLS core) ---- */

/* a doubleword at a time (INC\BLKMOVE.H) */
void *memcpy( void *to, const void *from, size_t len )
{
    blk_copy( to, from, len );
    return to;
}

void *memmove( void *to, const void *from, size_t len )
{
    uint8_t *dst = (uint8_t *)to;
    const uint8_t *src = (const uint8_t *)from;
    if ( dst < src ) {
        blk_copy( dst, src, len );      /* forward, as blk_copy goes */
    } else {
        dst += len; src += len;
        while ( len-- ) *--dst = *--src;
    }
    return to;
}

void *memset( void *to, int value, size_t len )
{
    blk_fill( to, (unsigned int)value, len );
    return to;
}

int memcmp( const void *aptr, const void *bptr, size_t len )
{
    const uint8_t *aa = (const uint8_t *)aptr, *bb = (const uint8_t *)bptr;
    while ( len-- ) {
        if ( *aa != *bb ) return (int)*aa - (int)*bb;
        aa++; bb++;
    }
    return 0;
}

size_t strlen( const char *s )
{
    size_t n = 0;
    while ( s[n] ) n++;
    return n;
}

int strcmp( const char *a, const char *b )
{
    while ( *a && *a == *b ) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

char *strncpy( char *to, const char *from, size_t max )
{
    size_t i = 0;
    while ( i < max && from[i] ) { to[i] = from[i]; i++; }
    while ( i < max ) to[i++] = 0;
    return to;
}

char *strchr( const char *s, int ch )
{
    for ( ; *s; s++ ) if ( *s == (char)ch ) return (char *)s;
    return ( ch == 0 ) ? (char *)s : (char *)0;
}

/* ---- noise for the TLS seed (RNG.C) ---- */

/* the timer's ports, read with interrupts off so that nothing else
   reading the timer comes between the command and the bytes.  The
   driver reads the timer itself rather than asking NDS_CLOCK: the seed
   may be made from the tick, with interrupts off for all 55 ms of it,
   and the kernel's clock then holds still in the square-wave mode's
   second half until a tick is counted, where the timer itself runs on */
uint8_t  rt_inb( uint16_t port );
#pragma aux rt_inb = "in al,dx" parm [dx] value [al] modify exact [al];
void     rt_outb( uint16_t port, uint8_t value );
#pragma aux rt_outb = "out dx,al" parm [dx] [al] modify exact [];
uint32_t rt_intoff( void );
#pragma aux rt_intoff = "pushfd" "pop eax" "cli" value [eax] modify exact [eax];
void     rt_intback( uint32_t flags );
#pragma aux rt_intback = "push eax" "popfd" parm [eax] modify exact [];

/* how far channel 0 is into its period, in counts of its input: the
   read-back command latches the status with the count, and in the
   square-wave mode the BIOS sets the count runs down by two twice a
   period, the output high for the first half (as TCPIP.C's ping clock
   read it before the kernel had NDS_CLOCK) */
uint32_t rng_timer( void )
{
    uint32_t flags = rt_intoff();
    uint32_t status, low, high, count, into;

    rt_outb( 0x43, 0xC2 );              /* read-back: status and count, channel 0 */
    status = rt_inb( 0x40 );
    low = rt_inb( 0x40 );
    high = rt_inb( 0x40 );
    rt_intback( flags );
    count = ( high << 8 ) | low;
    if ( count == 0 ) count = 0x10000UL;
    if ( ( status & 0x06 ) == 0x06 ) {
        into = ( 0x10000UL - count ) / 2;
        if ( !( status & 0x80 ) ) into += 0x8000UL;
    } else {
        into = 0x10000UL - count;
    }
    return into & 0xFFFFUL;
}

/* the BIOS's tick count, and for each interrupt line how many it has
   taken, how many went to a DOS box and how many nobody claimed
   (BUS_IRQSTAT).  The kernel counts the lines it does not keep for
   itself, so this is mostly the network card's count of frames since the
   machine started.  Both may be asked from a tick. */
int rng_counts( uint32_t *out, int max )
{
    REGS regs;
    int  have = 0, line;

    if ( have < max ) out[have++] = nds_ticks();
    for ( line = 0; line < 16 && have + 3 <= max; line++ ) {
        memset( &regs, 0, sizeof( regs ) );
        regs.eax = (uint32_t)BUS_IRQSTAT << 8;
        regs.edx = (uint32_t)line;
        if ( !nds_bus( &regs ) ) break;
        out[have++] = regs.ebx;
        out[have++] = regs.ecx;
        out[have++] = regs.edx;
    }
    return have;
}

/* ---- the heap: one arena block, grabbed once, carved first fit ---- */

typedef struct hblk {
    size_t size;                /* payload bytes */
    size_t used;
    struct hblk *next;
} HBLK;

#define HDR ( ( size_t )sizeof( HBLK ) )

static uint8_t *pool;
static HBLK    *head;

/* Grab the pool from the kernel arena.  Called at nd_init, before WfW
   loads, so the (large) block is there; tries a few sizes down.  Returns
   the bytes grabbed, or 0 if even the smallest would not fit.
   The sizes under "want" are TCPIP.C's: 320K holds one connection and
   each 200K more another (TLS_FIRST, TLS_EACH), so a machine short of
   memory gives up one connection at a time; under 320K are the sizes
   this always tried.
   A SIZE FITS ONLY IF "spare" BYTES ARE FREE AFTER IT (2027-01-02).
   The arena is the memory programs run in, and the disk cache and the
   command interpreter take theirs from it after the drivers load.  The
   pool used to take the biggest size the arena could give, so on a
   machine with little memory the pool took the last of it: with 5 MB
   some 200K was left, with 4 MB not enough to start the command
   interpreter.  The spare is taken and given straight back, to see
   that it is there. */
unsigned int tlsrt_init( unsigned int want, unsigned int spare )
{
    static const unsigned int fallbacks[] = { 0x40000UL, 0x30000UL, 0x20000UL, 0 };
    unsigned int bytes = want;
    void *rest;
    int i = 0;

    if ( pool ) return (unsigned int)( head->size + HDR );
    for ( ;; ) {
        pool = (uint8_t *)nds_alloc( bytes );
        if ( pool ) {
            rest = nds_alloc( spare );
            if ( rest ) {
                nds_free( rest );
                break;
            }
            nds_free( pool );               /* fits, and leaves programs too little */
            pool = (uint8_t *)0;
        }
        if ( bytes >= 0x50000UL + 0x32000UL ) {
            bytes -= 0x32000UL;             /* a connection less */
        } else {
            bytes = fallbacks[i++];
            if ( bytes == 0 ) return 0;
        }
    }
    head = (HBLK *)pool;
    head->size = bytes - HDR;
    head->used = 0;
    head->next = (HBLK *)0;
    return bytes;
}

void *malloc( size_t want )
{
    HBLK *b;

    if ( head == (HBLK *)0 ) return (void *)0;      /* tlsrt_init never ran */
    want = ( want + 7 ) & ~7U;                      /* 8-byte align */

    for ( b = head; b; b = b->next ) {
        if ( b->used || b->size < want ) continue;
        if ( b->size >= want + HDR + 8 ) {          /* split the tail off */
            HBLK *rest = (HBLK *)( (uint8_t *)b + HDR + want );
            rest->size = b->size - want - HDR;
            rest->used = 0;
            rest->next = b->next;
            b->size = want;
            b->next = rest;
        }
        b->used = 1;
        return (uint8_t *)b + HDR;
    }
    return (void *)0;
}

static void coalesce( void )
{
    HBLK *b;
    for ( b = head; b && b->next; ) {
        if ( !b->used && !b->next->used ) {
            b->size += HDR + b->next->size;
            b->next = b->next->next;
        } else {
            b = b->next;
        }
    }
}

void free( void *ptr )
{
    HBLK *b;
    if ( ptr == (void *)0 ) return;
    b = (HBLK *)( (uint8_t *)ptr - HDR );
    b->used = 0;
    coalesce();
}

void *realloc( void *ptr, size_t want )
{
    HBLK *b;
    void *nu;
    size_t old;

    if ( ptr == (void *)0 ) return malloc( want );
    b = (HBLK *)( (uint8_t *)ptr - HDR );
    old = b->size;
    if ( old >= want ) return ptr;      /* the block already holds enough */
    nu = malloc( want );
    if ( nu == (void *)0 ) return (void *)0;
    memcpy( nu, ptr, old );
    free( ptr );
    return nu;
}
