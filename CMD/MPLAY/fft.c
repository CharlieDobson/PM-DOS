/*
 * FFT.C - the spectrum analyzer: half a second's last 512 samples
 * turned into bars (FFT.H).
 *
 * A 512-POINT FFT TEN TIMES A SECOND IS NOTHING EVEN ON A 386: nine
 * passes of 256 butterflies, four multiplies each, is under ten
 * thousand multiplies a picture.  So this is the plain radix-2 kind,
 * in 32-bit integers with Q30 twiddles made by CORDIC once; the
 * samples are 16 bits and nine passes add at most nine bits, so
 * nothing needs scaling between the passes.
 *
 * A HANN WINDOW FIRST, or the edges of the 512 samples would spread
 * every tone across the whole picture.
 *
 * THE LOUDNESS OF A BIN without a square root: the larger of the two
 * parts plus three eighths of the smaller is within four per cent of
 * the true length, which is far less than a bar's step.  Then decibels
 * by the position of the top bit and a small table for the bits under
 * it, sixty decibels from the top of a 16-bit sample to the bottom of
 * the bar.
 *
 * THE BARS ARE SPACED BY OCTAVES, as an ear hears pitch, so a low bar
 * may cover less than one bin: it then takes the nearest bin's value,
 * which is why the left end of an analyzer always moves in steps.
 * Which bins each bar takes depends only on the rate and the number of
 * bars, so it is worked out when either changes and kept.
 *
 * THE SAMPLES ARE REAL, so the first pass, whose inputs all have no
 * imaginary part, has nothing to multiply.  Nor has the first column
 * of any pass, whose twiddle is 1, or the middle one, whose twiddle is
 * -i: CORDIC makes those 1.000000005 and the like, and taking them as
 * they should be moves a bar, if at all, to the next level of
 * level_of's up or down.
 */
#include "rt.h"
#include "fix.h"
#include "trig.h"
#include "fft.h"

#define FFT_BITS        9

/* the pair i, j of a pass, re[j] and im[j] already turned by the
   twiddle into tr and ti */
#define BUTTERFLY( i, j, tr, ti ) \
    ( re[j] = re[i] - (tr), im[j] = im[i] - (ti), re[i] += (tr), im[i] += (ti) )

static int32_t  *tw_cos, *tw_sin;       /* FFT_SIZE / 2 each, Q30 */
static int16_t  *hann;                  /* FFT_SIZE, Q15 */
static int32_t  *re, *im;
static uint16_t *rev;                   /* bit-reversed indexes */
static int ready;

/* the bins of each bar, for the rate and the count they were made for:
   a bar wider than a bin takes its loudest of lo..hi; a narrower one
   lies between bin lo and lo + 1, "frac" 256ths of the way */
#define EDGE_BARS       64              /* bars kept; more are worked out each time */

typedef struct {
    uint16_t lo, hi;
    uint8_t  wide, frac;
} BAREDGE;

static BAREDGE  edges[EDGE_BARS];
static uint32_t edges_rate;
static int      edges_count;            /* 0: none made */

/* 20 log10( 1 + i / 16 ) in sixteenths of a decibel, for the four bits
   under the top one; made with [Math] in PowerShell */
static const uint8_t db_frac[17] = {
     0,  8, 16, 24, 31, 38, 44, 50, 56, 62, 67, 73, 78, 83, 87, 92, 96
};

/* log2( 1 + i / 32 ) and 2^( i / 16 ), both in Q16 */
static const uint32_t log2_frac[33] = {
         0,  2909,  5732,  8473, 11136, 13727, 16248, 18704,
     21098, 23433, 25711, 27936, 30109, 32234, 34312, 36346,
     38336, 40286, 42196, 44068, 45904, 47705, 49472, 51207,
     52911, 54584, 56229, 57845, 59434, 60997, 62534, 64047,
     65536
};
static const uint32_t exp2_frac[17] = {
     65536,  68438,  71468,  74632,  77936,  81386,  84990,  88752,
     92682,  96785, 101070, 105545, 110218, 115098, 120194, 125515,
    131072
};

/* log2( x ) in Q16, x > 0 */
static uint32_t log2_q16( uint32_t x )
{
    int top = fx_topbit( x );
    uint32_t mant, index, part;

    mant = top < 31 ? x << (31 - top) : x;
    mant <<= 1;
    index = mant >> 27;
    part = (mant >> 11) & 0xFFFF;
    return ((uint32_t)top << 16) + log2_frac[index]
           + (((log2_frac[index + 1] - log2_frac[index]) * part) >> 16);
}

/* 2^( e / 65536 ) in Q16, e below 10 octaves */
static uint32_t exp2_q16( uint32_t e )
{
    uint32_t whole = e >> 16, index = (e >> 12) & 15, part = e & 0xFFF, val;

    val = exp2_frac[index] + (((exp2_frac[index + 1] - exp2_frac[index]) * part) >> 12);
    return whole < 10 ? val << whole : val << 10;
}

/* the edge "n" of "count" bars from 40 Hz to the top, "octaves" (Q16)
   above it: 40 * (top / 40)^(n / count) */
static uint32_t edge_hz( unsigned int n, unsigned int count, uint32_t octaves )
{
    return (40 * exp2_q16( fx_umuldiv( octaves, n, count ) )) >> 16;
}

/* the bins of the bar between two edges */
static void bar_bins( BAREDGE *edge, uint32_t lo_hz, uint32_t hi_hz, uint32_t rate )
{
    unsigned int lo_bin, hi_bin, bin, half = FFT_SIZE / 2;
    uint32_t mid;

    lo_bin = fx_umuldiv( lo_hz, FFT_SIZE, rate );
    hi_bin = fx_umuldiv( hi_hz, FFT_SIZE, rate );
    if ( hi_bin >= half ) {
        hi_bin = half - 1;
    }
    if ( hi_bin > lo_bin && lo_bin >= 1 ) {
        edge->wide = 1;
        edge->lo = (uint16_t)lo_bin;
        edge->hi = (uint16_t)hi_bin;
        edge->frac = 0;
        return;
    }
    /* narrower than a bin, as the low bars are: the length at the
       bar's middle, between the two bins either side of it, so
       neighboring bars rise and fall in a slope and not in a block */
    mid = fx_umuldiv( (lo_hz + hi_hz) / 2, FFT_SIZE * 256UL, rate );
    bin = mid >> 8;
    if ( bin < 1 ) {
        bin = 1;
    }
    if ( bin >= half - 1 ) {
        bin = half - 2;
    }
    edge->wide = 0;
    edge->lo = (uint16_t)bin;
    edge->hi = (uint16_t)bin;
    edge->frac = (uint8_t)(mid & 255);
}

/* the tables given back: at the end, and when not all of them could be
   had (the next picture tries again, from nothing) */
void fft_done( void )
{
    if ( tw_cos != NULL ) xfree( tw_cos );
    if ( tw_sin != NULL ) xfree( tw_sin );
    if ( hann != NULL ) xfree( hann );
    if ( re != NULL ) xfree( re );
    if ( im != NULL ) xfree( im );
    if ( rev != NULL ) xfree( rev );
    tw_cos = tw_sin = re = im = NULL;
    hann = NULL;
    rev = NULL;
    ready = 0;
}

static int make_tables( void )
{
    unsigned int i, j, bits;
    int32_t sinv, cosv, val;

    tw_cos = (int32_t *)try_alloc( FFT_SIZE / 2 * sizeof( int32_t ) );
    tw_sin = (int32_t *)try_alloc( FFT_SIZE / 2 * sizeof( int32_t ) );
    hann = (int16_t *)try_alloc( FFT_SIZE * sizeof( int16_t ) );
    re = (int32_t *)try_alloc( FFT_SIZE * sizeof( int32_t ) );
    im = (int32_t *)try_alloc( FFT_SIZE * sizeof( int32_t ) );
    rev = (uint16_t *)try_alloc( FFT_SIZE * sizeof( uint16_t ) );
    if ( tw_cos == NULL || tw_sin == NULL || hann == NULL || re == NULL || im == NULL || rev == NULL ) {
        fft_done();
        return 0;
    }
    for ( i = 0; i < FFT_SIZE / 2; i++ ) {
        fx_sincos( i << (32 - FFT_BITS), &sinv, &cosv );
        tw_cos[i] = cosv;
        tw_sin[i] = sinv;
    }
    for ( i = 0; i < FFT_SIZE; i++ ) {
        /* 0.5 - 0.5 cos( 2 pi i / N ), from the same twiddles */
        cosv = i < FFT_SIZE / 2 ? tw_cos[i] : -tw_cos[i - FFT_SIZE / 2];
        /* halved first: CORDIC's cos( 0 ) may come out a little over
           1.0, and 1.0 - (-1.0) would not fit; the top is 32767 */
        val = (0x20000000L - (cosv >> 1)) >> 15;
        hann[i] = (int16_t)(val > 32767 ? 32767 : val < 0 ? 0 : val);
        j = 0;
        for ( bits = 0; bits < FFT_BITS; bits++ ) {
            j |= ((i >> bits) & 1) << (FFT_BITS - 1 - bits);
        }
        rev[i] = (uint16_t)j;
    }
    ready = 1;
    return 1;
}

/* the level of a length, 0..255 over sixty decibels below a full-scale
   sine's bin (whose length is about 32767 * N / 4) */
static uint8_t level_of( uint32_t len )
{
    int top, step;
    uint32_t frac;
    int32_t db16;

    if ( len < 2 ) {
        return 0;
    }
    top = fx_topbit( len );
    frac = top >= 4 ? (len >> (top - 4)) & 15 : (len << (4 - top)) & 15;
    /* 20 log10( 2^top ) = 6.02 dB a bit, in sixteenths: 96.3 a bit */
    db16 = (int32_t)top * 963 / 10 + db_frac[frac];
    /* full scale: log2( 32767 * 512 / 4 ) = 22, so 22 bits is the top */
    db16 -= 22 * 963 / 10;
    step = (int)((db16 + 60 * 16) * 255 / (60 * 16));
    return (uint8_t)(step < 0 ? 0 : step > 255 ? 255 : step);
}

int fft_bars( const int16_t *samples, uint32_t rate, uint8_t *bars, int count )
{
    unsigned int i, j, k, half, span, step;
    uint32_t top_hz, octaves;
    unsigned int bin;
    int32_t tr, ti, wr, wi, ar, ai;
    uint32_t mag, best, big, small;
    uint32_t lo_hz, hi_hz;
    int bar;
    BAREDGE more;
    const BAREDGE *edge;

    if ( !ready && !make_tables() ) {
        mem_set( bars, 0, (unsigned int)count );
        return 0;
    }
    for ( i = 0; i < FFT_SIZE; i++ ) {
        re[rev[i]] = ((int32_t)samples[i] * hann[i]) >> 15;
    }
    /* the first pass: every imaginary part going in is 0, and the
       twiddle is 1 */
    for ( i = 0; i < FFT_SIZE; i += 2 ) {
        tr = re[i + 1];
        re[i + 1] = re[i] - tr;
        im[i + 1] = 0;
        re[i] += tr;
        im[i] = 0;
    }
    for ( span = 2; span < FFT_SIZE; span <<= 1 ) {
        step = FFT_SIZE / 2 / span;
        /* the twiddle of the first column is 1, and of the middle one
           -i: no multiplies */
        for ( i = 0; i < FFT_SIZE; i += span * 2 ) {
            j = i + span;
            tr = re[j];
            ti = im[j];
            BUTTERFLY( i, j, tr, ti );
            tr = im[j + span / 2];
            ti = -re[j + span / 2];
            BUTTERFLY( i + span / 2, j + span / 2, tr, ti );
        }
        for ( k = 1; k < span; k++ ) {
            if ( k == span / 2 ) {
                continue;
            }
            wr = tw_cos[k * step];
            wi = -tw_sin[k * step];
            for ( i = k; i < FFT_SIZE; i += span * 2 ) {
                j = i + span;
                ar = re[j];
                ai = im[j];
                tr = fx_mul30( ar, wr ) - fx_mul30( ai, wi );
                ti = fx_mul30( ar, wi ) + fx_mul30( ai, wr );
                BUTTERFLY( i, j, tr, ti );
            }
        }
    }
    /* the bars: 40 Hz to the top, a fixed ratio from each to the next */
    half = FFT_SIZE / 2;
    top_hz = rate / 2 < 16000 ? rate / 2 : 16000;
    if ( top_hz <= 40 || count <= 0 ) {
        mem_set( bars, 0, (unsigned int)(count > 0 ? count : 0) );
        return 1;
    }
    /* the length of every bin, once (re[] takes them: it is not needed
       again) */
    for ( bin = 0; bin < half; bin++ ) {
        big = (uint32_t)(re[bin] < 0 ? -re[bin] : re[bin]);
        small = (uint32_t)(im[bin] < 0 ? -im[bin] : im[bin]);
        if ( small > big ) {
            mag = big;
            big = small;
            small = mag;
        }
        re[bin] = (int32_t)(big + (small >> 2) + (small >> 3));
    }
    /* the bars' bins, a fixed ratio apart: made again only for a new
       rate or count, each bar's upper edge the next one's lower */
    octaves = log2_q16( top_hz ) - log2_q16( 40 );
    if ( rate != edges_rate || count != edges_count ) {
        hi_hz = edge_hz( 0, (unsigned int)count, octaves );
        for ( bar = 0; bar < count && bar < EDGE_BARS; bar++ ) {
            lo_hz = hi_hz;
            hi_hz = edge_hz( (unsigned int)bar + 1, (unsigned int)count, octaves );
            bar_bins( &edges[bar], lo_hz, hi_hz, rate );
        }
        edges_rate = rate;
        edges_count = count;
    }
    for ( bar = 0; bar < count; bar++ ) {
        if ( bar < EDGE_BARS ) {
            edge = &edges[bar];
        } else {
            bar_bins( &more, edge_hz( (unsigned int)bar, (unsigned int)count, octaves ),
                      edge_hz( (unsigned int)bar + 1, (unsigned int)count, octaves ), rate );
            edge = &more;
        }
        if ( edge->wide ) {
            /* a bar wider than a bin: its loudest bin */
            best = 0;
            for ( bin = edge->lo; bin <= edge->hi; bin++ ) {
                if ( (uint32_t)re[bin] > best ) {
                    best = (uint32_t)re[bin];
                }
            }
        } else {
            mag = edge->frac;
            bin = edge->lo;
            best = (uint32_t)(((uint32_t)re[bin] >> 8) * (256 - mag) + ((uint32_t)re[bin + 1] >> 8) * mag);
        }
        bars[bar] = level_of( best );
    }
    return 1;
}
