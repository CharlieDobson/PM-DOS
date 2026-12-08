/* ==========================================================================
 * RNG.C - Entropy gathering + SHA-256 hash-DRBG.  C89.
 * ==========================================================================
 * The DRBG core (rng_seed/rng_stir/rng_bytes) is pure and deterministic and
 * has a KAT (RNGTEST.C).  Only rng_init() touches the OS for its seed.
 * ========================================================================== */
#include "rng.h"
#include "sha.h"
#include <string.h>

/* PM-DOS has no Windows entropy; the CPU time-stamp counter, sampled
   across a little jitter, is the modest seed the header warns about */
static uint32_t rdtsc_lo( void );
#pragma aux rdtsc_lo = 0x0F 0x31 value [eax] modify exact [eax edx];

/* A 386, A 486 AND A 5x86 HAVE NO TIME-STAMP COUNTER: RDTSC came with
   the Pentium, and on the others it is an invalid opcode - the first
   https fetch faulted in WGET, and the first kernel TLS socket in
   TCPIP.SYS (2026-12-06).  So the counter is read only where CPUID is
   there and says so (feature bit 4).  CPUID is there when EFLAGS' ID
   bit (21) can be changed: flag_moves says whether 'bit' can be. */
static uint32_t flag_moves( uint32_t bit );
#pragma aux flag_moves = \
    "pushfd"             \
    "pop eax"            \
    "mov ecx,eax"        \
    "xor eax,ebx"        \
    "push eax"           \
    "popfd"              \
    "pushfd"             \
    "pop eax"            \
    "push ecx"           \
    "popfd"              \
    "xor eax,ecx"        \
    "and eax,ebx"        \
    parm [ebx] value [eax] modify exact [eax ecx];

static uint32_t cpuid_top( void );          /* the highest leaf CPUID has */
#pragma aux cpuid_top = "xor eax,eax" 0x0F 0xA2 value [eax] modify exact [eax ebx ecx edx];
static uint32_t cpuid_features( void );     /* leaf 1's EDX */
#pragma aux cpuid_features = "mov eax,1" 0x0F 0xA2 value [edx] modify exact [eax ebx ecx edx];

#define EFLAGS_ID   0x00200000UL
#define CPUID_TSC   0x00000010UL

static int tsc_present( void )
{
    if ( flag_moves( EFLAGS_ID ) == 0 ) return 0;
    if ( cpuid_top() < 1 ) return 0;
    return ( cpuid_features() & CPUID_TSC ) != 0;
}

/* WHAT THE RUNTIME READS FOR IT - PMCLIB.C's for a program, TLSRT.C's
   for the TCP/IP driver:
     rng_timer   how far the 8254's channel 0 is into its period, in counts
                 of its 1,193,182 Hz input, running up (16 bits): the
                 driver reads the timer itself, a program asks the kernel
                 (21h/F1h AL=2Dh)
     rng_counts  the clock and the interrupt counts the kernel keeps (the
                 network card's, mostly), up to 'max' words into 'out';
                 how many it wrote */
uint32_t rng_timer( void );
int      rng_counts( uint32_t *out, int max );

#define RNG_COUNTS_MAX  64

/* WITHOUT THE COUNTER, THE TIMER.  The 8254 counts 1,193,182 times a
   second off a crystal of its own, and every read of it is a trip
   across the bus at the processor's pace (a program's, a trip through
   the kernel).  A sample is how many reads fit while the timer runs
   NOISE_GAP counts on, and where it stands after the last: the phase of
   the two clocks, the memory refresh and the interrupts that land
   meanwhile move both.  Little of that is in any one sample, so there
   are many: NOISE_SAMPLES of them, 214 us each, about 55 ms in all.
   The time is the timer's, the same on a 386 as on a 486, and the same
   in either of the timer's modes now that rng_timer gives counts of its
   input (the raw count goes down by two in the square-wave mode, and
   the same samples took 110 ms in the other).  NOISE_READS ends a sample
   on a timer that does not move. */
#define NOISE_SAMPLES   256
#define NOISE_GAP       256
#define NOISE_READS     2048

static void timer_noise( SHA256_CTX *ctx )
{
    uint32_t start, now, reads, sample[2];
    int      k;

    for ( k = 0; k < NOISE_SAMPLES; k++ ) {
        start = rng_timer();
        reads = 0;
        do {
            now = rng_timer();
            reads++;
        } while ( ( ( now - start ) & 0xFFFFUL ) < NOISE_GAP && reads < NOISE_READS );
        sample[0] = now;
        sample[1] = reads;
        sha256_update( ctx, sample, sizeof( sample ) );
    }
}

void rng_seed(nst_rng *r, const uint8_t *seed, int len)
{
    sha256(seed, (unsigned int)len, r->key);
    r->counter = 0;
}

void rng_stir(nst_rng *r, const uint8_t *data, int len)
{
    SHA256_CTX c;
    uint8_t out[32];
    sha256_init(&c);
    sha256_update(&c, r->key, 32);
    sha256_update(&c, data, (unsigned int)len);
    sha256_final(&c, out);
    memcpy(r->key, out, 32);
}

void rng_bytes(nst_rng *r, uint8_t *out, int len)
{
    uint8_t in[36], blk[32], kin[33];
    int n;

    while (len > 0) {
        memcpy(in, r->key, 32);
        in[32] = (uint8_t)(r->counter >> 24);
        in[33] = (uint8_t)(r->counter >> 16);
        in[34] = (uint8_t)(r->counter >> 8);
        in[35] = (uint8_t)(r->counter);
        sha256(in, 36, blk);
        r->counter++;

        n = (len < 32) ? len : 32;
        memcpy(out, blk, n);
        out += n;
        len -= n;
    }

    /* Rekey so past output can't be recovered from the current state. */
    memcpy(kin, r->key, 32);
    kin[32] = 0x01;
    sha256(kin, 33, r->key);
}

void rng_init(nst_rng *r)
{
    SHA256_CTX    c;
    uint8_t       junk[32];             /* uninitialised: extra noise */
    void         *self = (void *)&c;
    volatile int  spin;
    uint32_t      t, counts[RNG_COUNTS_MAX];
    int           i, k, have;

    sha256_init(&c);
    sha256_update(&c, &self, sizeof(self));         /* stack address */
    sha256_update(&c, junk, sizeof(junk));          /* uninitialised bytes */

    if ( tsc_present() ) {
        /* sixteen time-stamp samples, each after a data-dependent spin so
           the low bits of the counter differ unpredictably between reads */
        for (k = 0; k < 16; k++) {
            t = rdtsc_lo();
            sha256_update(&c, &t, sizeof(t));
            spin = 0;
            for (i = 0; i < 97 + (int)(t & 63); i++) {
                spin += i * 3;
            }
            sha256_update(&c, (void *)&spin, sizeof(spin));
        }
    } else {
        timer_noise( &c );
    }

    /* and, either way, the clock and the interrupt counts */
    have = rng_counts( counts, RNG_COUNTS_MAX );
    if ( have > 0 ) {
        sha256_update( &c, counts, (unsigned int)have * sizeof( counts[0] ) );
    }

    sha256_final(&c, r->key);
    r->counter = 0;
}
