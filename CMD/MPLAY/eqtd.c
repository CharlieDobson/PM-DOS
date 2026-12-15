/*
 * EQTD.C - the equalizer on samples: a peaking filter for each band
 * that is off zero (EQTD.H).
 *
 * THIS IS THE EXPENSIVE WAY, for the codecs with no spectrum in hand:
 * wave files, VOC and MIDI's synthesizer.  MP3, Vorbis and WMA apply
 * the curve to their spectral lines (MPEG layers 1 and 2 to their
 * subbands) for one multiply a line, and never come here.
 *
 * ONE BIQUAD A BAND, the "peaking" kind every studio equalizer is made
 * of: a bell an octave wide at the band's center, raised or lowered by
 * the slider, flat elsewhere.  Bands at 0 dB are left out altogether,
 * so a curve with three sliders moved costs three filters, and a flat
 * one costs nothing.  The preamp is one multiply at the end.
 *
 * THE COEFFICIENTS ARE Q28 and the samples carry eight bits below the
 * 16-bit ones through the filters.  A 31 Hz filter at 44.1 kHz has its
 * poles a whisker inside the unit circle - 1 - 0.0016 - and with fewer
 * bits than that it hums or drifts; with these it does neither.  Each
 * multiply is an IMUL and a SHRD, rounded to the nearest (fx_mul28r):
 * near 0 Hz a low band's poles add up every sample's error - fifty
 * thousand times over for the 31 Hz band at 44.1 kHz - so a product cut
 * down every time would leave the output hundreds of steps off zero.
 * Rounded, the errors cancel.
 *
 * THREE MULTIPLIES A BAND A SAMPLE, not the textbook's five: for this
 * kind of filter b1 = a1 and b2 - a2 = 1 - b0, so y = x + w with
 * w = c (x - x2) - a1 w1 - a2 w2 and c = b0 - 1 is the same filter, with
 * the same poles and the same four values kept from sample to sample.
 *
 * The formulas are the familiar ones from Robert Bristow-Johnson's
 * audio-EQ notes: A = 10^(dB/40), alpha = sin(w0) / 2Q with Q = 1.414
 * for an octave, b = 1 + alpha A, -2 cos w0, 1 - alpha A over a = 1 +
 * alpha / A, -2 cos w0, 1 - alpha / A.
 */
#include "rt.h"
#include "fix.h"
#include "trig.h"
#include "eqtd.h"

#define MAX_FRAMES      4608            /* the most frames eqtd_apply takes at once */
#define INV_2Q_Q30      379625062L      /* 1 / (2 * 1.41421) in Q30 */

typedef struct {
    int32_t c, a1, a2;                  /* Q28, divided by a0; c is b0 - 1 */
} BIQUAD;

static BIQUAD filt[EQ_BANDS];
static int active[EQ_BANDS];
static int nactive;
static int32_t hist_x1[EQ_BANDS][2], hist_x2[EQ_BANDS][2];
static int32_t hist_w1[EQ_BANDS][2], hist_w2[EQ_BANDS][2];   /* w = y - x */
static uint32_t pre_gain = 65536UL;     /* Q16 */
static int nch = 2;
static uint32_t rate_now;
static int32_t *work;

void eqtd_init( void )
{
    if ( work == NULL ) {
        work = (int32_t *)try_alloc( MAX_FRAMES * 2 * sizeof( int32_t ) );
    }
}

void eqtd_done( void )
{
    if ( work != NULL ) {
        xfree( work );
        work = NULL;
    }
}

void eqtd_set( const EQSET *eq, uint32_t rate, int channels )
{
    int32_t sinv, cosv, alpha, alpha_a, alpha_div, a0, a2;
    uint32_t turn, gain;
    int band;

    if ( rate != rate_now || channels != nch ) {
        mem_set( hist_x1, 0, sizeof( hist_x1 ) );
        mem_set( hist_x2, 0, sizeof( hist_x2 ) );
        mem_set( hist_w1, 0, sizeof( hist_w1 ) );
        mem_set( hist_w2, 0, sizeof( hist_w2 ) );
    }
    rate_now = rate;
    nch = channels == 1 ? 1 : 2;
    nactive = 0;
    pre_gain = 65536UL;
    if ( eq == NULL || !eq->on || rate < 8000 ) {
        return;
    }
    pre_gain = eq_db_gain( (int32_t)eq->preamp * 128 );
    for ( band = 0; band < EQ_BANDS; band++ ) {
        if ( eq->band[band] == 0 ) {
            continue;
        }
        /* the center, 31.25 Hz times 2^band, as a fraction of a turn at
           this rate: (125 << band) / 4 Hz * 2^32 / rate */
        if ( (125UL << band) / 4 >= rate * 45 / 100 ) {
            continue;                   /* too near half the rate to be a bell */
        }
        turn = fx_umuldiv( 125UL << band, 1UL << 30, rate );
        fx_sincos( turn, &sinv, &cosv );
        gain = eq_db_gain( (int32_t)eq->band[band] * 64 );      /* A: half the decibels */
        alpha = fx_mul30( sinv, INV_2Q_Q30 );
        alpha_a = fx_mul16( alpha, (int32_t)gain );
        alpha_div = fx_muldiv( alpha, 65536L, (int32_t)gain );
        a0 = 0x40000000L + alpha_div;
        a2 = 0x40000000L - alpha_div;
        /* b0 - 1 = (alpha A - alpha / A) / a0 */
        filt[nactive].c = fx_muldiv( alpha_a - alpha_div, 1L << 28, a0 );
        filt[nactive].a1 = fx_muldiv( -cosv, 1L << 29, a0 );    /* -2 cos / a0, b1 too */
        filt[nactive].a2 = fx_muldiv( a2, 1L << 28, a0 );
        active[nactive] = band;
        nactive++;
    }
}

void eqtd_apply( int16_t *pcm, unsigned int frames )
{
    unsigned int i, total, ch;
    int k, band;
    const BIQUAD *bq;
    int32_t x, w, x1, x2, w1, w2, val;

    if ( work == NULL || (nactive == 0 && pre_gain == 65536UL) ) {
        return;
    }
    while ( frames > 0 ) {
        unsigned int now = frames < MAX_FRAMES ? frames : MAX_FRAMES;

        total = now * (unsigned int)nch;
        for ( i = 0; i < total; i++ ) {
            work[i] = (int32_t)pcm[i] << 8;
        }
        for ( k = 0; k < nactive; k++ ) {
            bq = &filt[k];
            band = active[k];
            for ( ch = 0; ch < (unsigned int)nch; ch++ ) {
                x1 = hist_x1[band][ch];
                x2 = hist_x2[band][ch];
                w1 = hist_w1[band][ch];
                w2 = hist_w2[band][ch];
                for ( i = ch; i < total; i += (unsigned int)nch ) {
                    x = work[i];
                    w = fx_mul28r( bq->c, x - x2 ) - fx_mul28r( bq->a1, w1 ) - fx_mul28r( bq->a2, w2 );
                    x2 = x1;
                    x1 = x;
                    w2 = w1;
                    w1 = w;
                    work[i] = x + w;
                }
                hist_x1[band][ch] = x1;
                hist_x2[band][ch] = x2;
                hist_w1[band][ch] = w1;
                hist_w2[band][ch] = w2;
            }
        }
        if ( pre_gain == 65536UL ) {
            for ( i = 0; i < total; i++ ) {
                val = work[i] >> 8;
                pcm[i] = (int16_t)FX_SAT16( val );
            }
        } else {
            for ( i = 0; i < total; i++ ) {
                val = fx_mulsh( work[i], (int32_t)pre_gain, 24 );
                pcm[i] = (int16_t)FX_SAT16( val );
            }
        }
        pcm += total;
        frames -= now;
    }
}
