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

/* RNG.C's seed, on a processor with no time-stamp counter (rng_timer)
   and on every one (rng_counts) */
uint32_t rng_timer( void );
int      rng_counts( uint32_t *out, int max );

/* ---- memory and string primitives (as PMCLIB, for the TLS core) ---- */

void *memcpy( void *to, const void *from, size_t len )
{
    uint8_t *dst = (uint8_t *)to;
    const uint8_t *src = (const uint8_t *)from;
    while ( len-- ) *dst++ = *src++;
    return to;
}

void *memmove( void *to, const void *from, size_t len )
{
    uint8_t *dst = (uint8_t *)to;
    const uint8_t *src = (const uint8_t *)from;
    if ( dst < src ) {
        while ( len-- ) *dst++ = *src++;
    } else {
        dst += len; src += len;
        while ( len-- ) *--dst = *--src;
    }
    return to;
}

void *memset( void *to, int value, size_t len )
{
    uint8_t *dst = (uint8_t *)to;
    while ( len-- ) *dst++ = (uint8_t)value;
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

/* the timer's ports, read the way NETCORE.C's pit_count reads them: the
   latch command and the two bytes with interrupts off, so that nothing
   else reading the timer comes between them */
uint8_t  rt_inb( uint16_t port );
#pragma aux rt_inb = "in al,dx" parm [dx] value [al] modify exact [al];
void     rt_outb( uint16_t port, uint8_t value );
#pragma aux rt_outb = "out dx,al" parm [dx] [al] modify exact [];
uint32_t rt_intoff( void );
#pragma aux rt_intoff = "pushfd" "pop eax" "cli" value [eax] modify exact [eax];
void     rt_intback( uint32_t flags );
#pragma aux rt_intback = "push eax" "popfd" parm [eax] modify exact [];

uint32_t rng_timer( void )
{
    uint32_t flags = rt_intoff();
    uint32_t low, high;

    rt_outb( 0x43, 0x00 );              /* latch channel 0 */
    low = rt_inb( 0x40 );
    high = rt_inb( 0x40 );
    rt_intback( flags );
    return ( high << 8 ) | low;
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
   the bytes grabbed, or 0 if even the smallest would not fit. */
unsigned int tlsrt_init( unsigned int want )
{
    static const unsigned int fallbacks[] = { 0x40000UL, 0x30000UL, 0x20000UL, 0 };
    unsigned int bytes = want;
    int i = 0;

    if ( pool ) return (unsigned int)( head->size + HDR );
    for ( ;; ) {
        pool = (uint8_t *)nds_alloc( bytes );
        if ( pool ) break;
        bytes = fallbacks[i++];
        if ( bytes == 0 ) return 0;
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
