/*
 * DECTAB.C - every codec MPLAY has, the choice of one for a file, and
 * the steps the simple codecs share: the mix of more than two channels
 * to two (wave and FLAC) and half and quarter rate (those two and VOC)
 * (DEC.H).
 *
 * A CODEC IS IN THE TABLE WHEN ITS HAVE_ IS DEFINED, so a test program
 * built for one format (MKHOST.CMD with MPHAVE set) needs only that
 * format's sources.  The shipped program defines all of them but
 * HAVE_WMA.
 *
 * THE FILE'S BYTES DECIDE, NOT ITS NAME.  Every codec is asked how
 * sure it is; the surest is opened first, and if it turns the file
 * down after all the next surest is tried, unless the refusal is final
 * (DIF_FINAL).  The extension is only a tie-breaker each codec may
 * use: an MP3 renamed .WAV still plays.
 *
 * WITHOUT HAVE_WMA a Windows Media file is still known, by the GUID its
 * header object starts with, and is turned down by name ("Windows
 * Media Audio is not supported") rather than as an unknown or damaged
 * file.  The WMA decoder needs WMATAB.C, which is not shipped (NOTES.TXT
 * says why).
 */
#include "rt.h"
#include "sys.h"
#include "fix.h"
#include "dec.h"

extern const CODEC codec_wav;
#ifdef HAVE_VOC
extern const CODEC codec_voc;
#endif
#ifdef HAVE_MP3
extern const CODEC codec_mp3;
#endif
#ifdef HAVE_OGG
extern const CODEC codec_ogg;
#endif
#ifdef HAVE_FLAC
extern const CODEC codec_flac;
#endif
#ifdef HAVE_WMA
extern const CODEC codec_wma;
#else
static const uint8_t asf_guid[16] = {
    0x30, 0x26, 0xB2, 0x75, 0x8E, 0x66, 0xCF, 0x11, 0xA6, 0xD9, 0x00, 0xAA, 0x00, 0x62, 0xCE, 0x6C
};

static int nowma_detect( SRC *src, const uint8_t *head, unsigned int len, const char *ext )
{
    (void)src;
    (void)ext;
    if ( len >= 16 && mem_cmp( head, asf_guid, 16 ) == 0 ) {
        return 100;
    }
    return 0;
}

static int nowma_open( SRC *src, const DECOPT *opt, DECINFO *info, void **state )
{
    (void)src;
    (void)opt;
    *state = NULL;
    str_cpyn( info->format, "Windows Media Audio is not supported", sizeof( info->format ) );
    return DE_UNSUPPORTED;
}

/* never reached: open never succeeds */
static int nowma_decode( void *state, DECBUF *buf )
{
    (void)state;
    buf->frames = 0;
    buf->ev_count = 0;
    return DE_FORMAT;
}

static int nowma_seek( void *state, uint32_t ms, uint32_t *at_ms )
{
    (void)state;
    (void)ms;
    *at_ms = 0;
    return DE_FORMAT;
}

static void nowma_close( void *state )
{
    (void)state;
}

static const CODEC codec_nowma = {
    "Windows Media Audio",
    "",
    nowma_detect,
    nowma_open,
    nowma_decode,
    nowma_seek,
    nowma_close
};
#endif
#ifdef HAVE_MIDI
extern const CODEC codec_midi;
#endif

const CODEC *const codecs[] = {
    &codec_wav,
#ifdef HAVE_VOC
    &codec_voc,
#endif
#ifdef HAVE_MP3
    &codec_mp3,
#endif
#ifdef HAVE_OGG
    &codec_ogg,
#endif
#ifdef HAVE_FLAC
    &codec_flac,
#endif
#ifdef HAVE_WMA
    &codec_wma,
#else
    &codec_nowma,
#endif
#ifdef HAVE_MIDI
    &codec_midi,
#endif
    NULL
};

const int codec_count = sizeof( codecs ) / sizeof( codecs[0] ) - 1;

/* The weights for mixing three to eight channels to two, in halves.
   The channels come in the order of the speaker bits of a wave file's
   WAVE_FORMAT_EXTENSIBLE, which FLAC's order copies: left, right,
   center, bass, then the surrounds; the seven-channel layout has one
   rear channel, at index 4.  Each row adds up to the number of
   channels, which is the divisor, and each channel's left and right
   weights add up to 2, so the average of the two sides is the average
   of every channel. */
static const uint8_t mix_left[MIX_MAX_CH - 2][MIX_MAX_CH] = {
    { 2, 0, 1 },
    { 2, 0, 2, 0 },
    { 2, 0, 1, 2, 0 },
    { 2, 0, 1, 1, 2, 0 },
    { 2, 0, 1, 1, 1, 2, 0 },
    { 2, 0, 1, 1, 2, 0, 2, 0 }
};
static const uint8_t mix_right[MIX_MAX_CH - 2][MIX_MAX_CH] = {
    { 0, 2, 1 },
    { 0, 2, 0, 2 },
    { 0, 2, 1, 0, 2 },
    { 0, 2, 1, 1, 0, 2 },
    { 0, 2, 1, 1, 1, 0, 2 },
    { 0, 2, 1, 1, 0, 2, 0, 2 }
};

void dec_mix( const int32_t *val, unsigned int nch, int32_t *left, int32_t *right )
{
    const uint8_t *wl = mix_left[nch - 3], *wr = mix_right[nch - 3];
    int32_t sum_l = 0, sum_r = 0;
    unsigned int ch;

    for ( ch = 0; ch < nch; ch++ ) {
        sum_l += val[ch] * wl[ch];
        sum_r += val[ch] * wr[ch];
    }
    *left = sum_l / (int32_t)nch;
    *right = sum_r / (int32_t)nch;
}

/* the file frames that fill the rest of buf (DEC.H) */
unsigned int dec_avg_want( const DECAVG *avg, const DECBUF *buf, unsigned int down )
{
    uint32_t want = ((uint32_t)(buf->max - buf->frames) << down) - avg->count;

    return want < DEC_RUN ? (unsigned int)want : DEC_RUN;
}

/* a run of frames into the averages (DEC.H) */
void dec_average( DECAVG *avg, const int32_t *in, unsigned int frames, unsigned int ch,
                  unsigned int down, DECBUF *buf )
{
    int16_t *pcm = buf->pcm + buf->frames * ch;
    int32_t left = avg->acc[0], right = avg->acc[1];
    uint32_t per = 1UL << down, count = avg->count;
    unsigned int i, made = 0;

    if ( ch == 1 ) {
        for ( i = 0; i < frames; i++ ) {
            left += in[i];
            if ( ++count >= per ) {
                left >>= down;
                pcm[made++] = (int16_t)FX_SAT16( left );
                left = 0;
                count = 0;
            }
        }
    } else {
        for ( i = 0; i < frames; i++, in += 2 ) {
            left += in[0];
            right += in[1];
            if ( ++count >= per ) {
                left >>= down;
                right >>= down;
                pcm[made * 2] = (int16_t)FX_SAT16( left );
                pcm[made * 2 + 1] = (int16_t)FX_SAT16( right );
                made++;
                left = right = 0;
                count = 0;
            }
        }
    }
    avg->acc[0] = left;
    avg->acc[1] = right;
    avg->count = count;
    buf->frames += made;
}

/* the extension of a path, in capitals, without the dot (DEC.H) */
/* the halvings of the rate a codec gives: as many as were asked, two
   at the most, and none that takes the rate below 8 kHz */
int dec_down( unsigned int asked, uint32_t rate )
{
    int down = asked > 2 ? 2 : (int)asked;

    while ( down > 0 && (rate >> down) < 8000 ) {
        down--;
    }
    return down;
}

/* kilobits a second (bits a millisecond) of BYTES over MS; a large file
   divided first, so the quotient fits 32 bits whatever the length */
uint32_t dec_kbps( uint32_t bytes, uint32_t ms )
{
    if ( ms == 0 ) {
        return 0;
    }
    if ( bytes < 0x20000000UL ) {
        return fx_umuldiv( bytes, 8, ms );
    }
    return bytes / ms * 8;
}

/* the frame at MS milliseconds; a time past what 32 bits of frames can
   say is the end anyway */
uint32_t dec_ms_frames( uint32_t ms, uint32_t rate )
{
    if ( ms > 0xFFFFFFFFUL / rate * 1000UL ) {
        ms = 0xFFFFFFFFUL / rate * 1000UL;
    }
    return fx_umuldiv( ms, rate, 1000 );
}

/* The quotient fits in 32 bits exactly when the high half of a * b is
   below c (the divide faults otherwise) */
uint32_t dec_muldiv_sat( uint32_t a, uint32_t b, uint32_t c )
{
    if ( c == 0 || fx_umulhi( a, b ) >= c ) {
        return 0xFFFFFFFFUL;
    }
    return fx_umuldiv( a, b, c );
}

void dec_path_ext( const char *path, char *ext )
{
    const char *dot = NULL, *at;
    int len = 0;

    for ( at = path; *at; at++ ) {
        if ( *at == '.' ) {
            dot = at;
        } else if ( *at == '\\' || *at == '/' || *at == ':' ) {
            dot = NULL;
        }
    }
    if ( dot != NULL ) {
        for ( at = dot + 1; *at && len < DEC_EXT_LEN - 1; at++ ) {
            ext[len++] = (char)ch_upper( *at );
        }
    }
    ext[len] = 0;
}

int dec_open( SRC *src, const char *path, const DECOPT *opt,
              const CODEC **codec, void **state, DECINFO *info )
{
    int score[16], tried[16];
    char ext[DEC_EXT_LEN], unsup[sizeof( info->format )];
    uint8_t *head;
    const uint8_t *peek;
    unsigned int len;
    int i, best, rc, result = DE_FORMAT, count = codec_count;

    *codec = NULL;
    *state = NULL;
    if ( count > 16 ) {
        count = 16;
    }
    rc = src_open( src, path );
    if ( rc != 0 ) {
        return rc == ERR_NOMEM ? DE_NOMEM : DE_READ;
    }
    head = (uint8_t *)try_alloc( SRC_PEEK );
    if ( head == NULL ) {
        src_close( src );
        return DE_NOMEM;
    }
    len = src->size < SRC_PEEK ? src->size : SRC_PEEK;
    peek = src_peek( src, len );
    if ( peek == NULL ) {
        xfree( head );
        src_close( src );
        return src->error ? DE_READ : DE_FORMAT;
    }
    mem_cpy( head, peek, len );
    dec_path_ext( path, ext );
    for ( i = 0; i < count; i++ ) {
        score[i] = codecs[i]->detect( src, head, len, ext );
        tried[i] = 0;
        src_seek( src, 0 );
    }
    xfree( head );
    for ( ;; ) {
        best = -1;
        for ( i = 0; i < count; i++ ) {
            if ( !tried[i] && score[i] > 0 && (best < 0 || score[i] > score[best]) ) {
                best = i;
            }
        }
        if ( best < 0 ) {
            break;
        }
        tried[best] = 1;
        mem_set( info, 0, sizeof( DECINFO ) );
        src_seek( src, 0 );
        rc = codecs[best]->open( src, opt, info, state );
        if ( rc == DE_OK ) {
            *codec = codecs[best];
            return DE_OK;
        }
        *state = NULL;
        /* a file the codec knows but cannot play says so; keep that
           answer over a later "not mine" */
        if ( rc != DE_FORMAT || result == DE_FORMAT ) {
            result = rc;
        }
        if ( rc == DE_UNSUPPORTED ) {
            str_cpyn( unsup, info->format, sizeof( unsup ) );
        }
        /* a final refusal stands: a codec that found a stray MP3 sync
           in the sound would play noise */
        if ( rc == DE_NOMEM || rc == DE_READ
             || (rc == DE_UNSUPPORTED && (info->flags & DIF_FINAL)) ) {
            break;
        }
    }
    src_close( src );
    if ( result == DE_UNSUPPORTED ) {
        mem_set( info, 0, sizeof( DECINFO ) );
        str_cpyn( info->format, unsup, sizeof( info->format ) );
    }
    return result;
}
