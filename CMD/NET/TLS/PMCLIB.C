/*
 * PMCLIB.C - the little C library the vendored NSTLS core needs
 *
 * The TLS modules call malloc/free/realloc and the usual mem/str
 * functions.  PM-DOS native programs have no C runtime linked (-zl), so
 * these are supplied here: one big block from DOS (21h/48h, bytes on
 * PM-DOS) carved up first-fit, and the string/memory primitives.  Only
 * the TLS clients link this.
 */
#include "ndrv.h"
#include <stddef.h>

void __cdecl int21( REGS *regs );

/* RNG.C's seed, on a processor with no time-stamp counter (rng_timer)
   and on every one (rng_counts) */
uint32_t rng_timer( void );
int      rng_counts( uint32_t *out, int max );

/* ---- memory and string primitives ---- */

void *memcpy( void *to, const void *from, size_t len )
{
    uint8_t *d = (uint8_t *)to; const uint8_t *s = (const uint8_t *)from;
    while ( len-- ) *d++ = *s++;
    return to;
}

void *memmove( void *to, const void *from, size_t len )
{
    uint8_t *d = (uint8_t *)to; const uint8_t *s = (const uint8_t *)from;
    if ( d < s ) { while ( len-- ) *d++ = *s++; }
    else { d += len; s += len; while ( len-- ) *--d = *--s; }
    return to;
}

void *memset( void *to, int value, size_t len )
{
    uint8_t *d = (uint8_t *)to;
    while ( len-- ) *d++ = (uint8_t)value;
    return to;
}

int memcmp( const void *a, const void *b, size_t len )
{
    const uint8_t *p = (const uint8_t *)a, *q = (const uint8_t *)b;
    while ( len-- ) { if ( *p != *q ) return (int)*p - (int)*q; p++; q++; }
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
    return ( ch == 0 ) ? (char *)s : (void *)0;
}

/* ---- noise for the TLS seed (RNG.C) ---- */

/* THE KERNEL'S FINE CLOCK (21h/F1h AL=2Dh): ECX is how far the timer is
   into its tick, in counts of its 1,193,182 Hz input, read by the kernel
   with interrupts off, so no other program's read of the timer comes
   between its command and its two bytes.  The timer was read here by the
   latch command and two IN instructions, three trips through the kernel
   (a program's IN and OUT fault at IOPL 0 and are done for it,
   RING3.INC); one trip now, and each trip is noise too.  A kernel before
   2026-12-07 answers ERR_FUNC, and the timer is read as it was, its
   count turned to run up */
uint8_t pm_inb( uint16_t port );
#pragma aux pm_inb = "in al,dx" parm [dx] value [al] modify exact [al];
void    pm_outb( uint16_t port, uint8_t value );
#pragma aux pm_outb = "out dx,al" parm [dx] [al] modify exact [];

static int fine_clock = 1;              /* 0 once the kernel has said ERR_FUNC */

/* the fine clock's three words: EAX the tick count, ECX into the tick,
   EDX 40:6C.  0 from a kernel without the call */
static int fine_read( REGS *regs )
{
    if ( !fine_clock ) return 0;
    memset( regs, 0, sizeof( *regs ) );
    regs->eax = 0xF100UL | F1_CLOCK;
    int21( regs );
    if ( CF( *regs ) ) {
        fine_clock = 0;
        return 0;
    }
    return 1;
}

uint32_t rng_timer( void )
{
    REGS     regs;
    uint32_t low, high;

    if ( fine_read( &regs ) ) return regs.ecx & 0xFFFFUL;
    pm_outb( 0x43, 0x00 );              /* latch channel 0 */
    low = pm_inb( 0x40 );
    high = pm_inb( 0x40 );
    return ( 0x10000UL - ( ( high << 8 ) | low ) ) & 0xFFFFUL;
}

/* the fine clock once more (the ticks since the machine started, and
   where the timer stands now), the date and the time (2Ah, 2Ch), and for
   each interrupt line how many it has taken, how many went to a DOS box
   and how many nobody claimed (21h/F1h AL=12h, BUS_IRQSTAT).  The kernel
   counts the lines it does not keep for itself, so this is mostly the
   network card's count of frames since the machine started; the timer,
   keyboard and disk lines say 0 */
int rng_counts( uint32_t *out, int max )
{
    REGS regs;
    int  have = 0, line;

    if ( fine_read( &regs ) && have + 2 <= max ) {
        out[have++] = regs.eax;
        out[have++] = ( regs.ecx << 16 ) ^ regs.edx;
    }
    memset( &regs, 0, sizeof( regs ) );
    regs.eax = 0x2A00;
    int21( &regs );
    if ( have < max ) out[have++] = ( regs.ecx << 16 ) ^ regs.edx;
    memset( &regs, 0, sizeof( regs ) );
    regs.eax = 0x2C00;
    int21( &regs );
    if ( have < max ) out[have++] = ( regs.ecx << 16 ) ^ regs.edx;

    for ( line = 0; line < 16 && have + 3 <= max; line++ ) {
        memset( &regs, 0, sizeof( regs ) );
        regs.eax = ( (uint32_t)BUS_IRQSTAT << 16 ) | 0xF112UL;
        regs.edx = (uint32_t)line;
        int21( &regs );
        if ( CF( regs ) ) break;
        out[have++] = regs.ebx;
        out[have++] = regs.ecx;
        out[have++] = regs.edx;
    }
    return have;
}

/* ---- the heap: one DOS block, first fit ---- */

typedef struct hblk {
    size_t size;                /* payload bytes */
    size_t used;
    struct hblk *next;
} HBLK;

#define HDR ( ( size_t )sizeof( HBLK ) )

static uint8_t *pool;
static HBLK    *head;

static int pool_grab( void )
{
    REGS regs;
    static const unsigned int sizes[] = { 0x180000UL, 0x100000UL, 0x80000UL, 0x40000UL, 0 };
    int i;

    for ( i = 0; sizes[i]; i++ ) {
        memset( &regs, 0, sizeof( regs ) );
        regs.eax = 0x4800;
        regs.ebx = sizes[i];
        int21( &regs );
        if ( !CF( regs ) ) {
            pool = (uint8_t *)regs.eax;
            head = (HBLK *)pool;
            head->size = sizes[i] - HDR;
            head->used = 0;
            head->next = (HBLK *)0;
            return 1;
        }
    }
    return 0;
}

void *malloc( size_t want )
{
    HBLK *b;

    if ( pool == (uint8_t *)0 && !pool_grab() ) return (void *)0;
    want = ( want + 7 ) & ~7U;          /* 8-byte align */

    for ( b = head; b; b = b->next ) {
        if ( b->used || b->size < want ) continue;
        if ( b->size >= want + HDR + 8 ) {     /* split */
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
    if ( old >= want ) return ptr;      /* the block already fits */
    nu = malloc( want );
    if ( nu == (void *)0 ) return (void *)0;
    memcpy( nu, ptr, old );
    free( ptr );
    return nu;
}
