/*
 * JPEG.C - JPEG pictures decoded (IMGINT.H): baseline, extended and
 * progressive, Huffman coded, eight bits a sample; grey, color (YCbCr
 * or RGB) and the four-ink kinds Adobe's programs write.  Written from
 * the standard (ITU T.81) and the JFIF and Adobe notes.
 *
 * TWO WAYS THROUGH A FILE.  A baseline file with all its components in
 * one scan - nearly every photograph - is decoded a band of blocks at
 * a time: the band's numbers are read, turned into samples, made RGB
 * and handed on, and only one band is ever in memory.  Anything else
 * (progressive files, files with a scan for each component) has all
 * its numbers read into memory first, scan after scan, and is turned
 * into samples at the end; a file of that kind that is cut off shows
 * as much detail as had arrived.
 *
 * EVERY NUMBER FROM THE FILE IS CHECKED before it is used as a size,
 * a count or a place.  Where the packed data is wrong the decoder does
 * not know it at once - it reads nonsense for a while - but nothing it
 * reads can put a number outside its block: see the checks at each
 * place a coefficient is stored.
 */
#include "imgint.h"

/* the order the numbers of a block come in, as places in the block */
static const uint8_t zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

typedef struct {
    uint8_t  quick_len[512];    /* for the next nine bits: the code's length, 0 when it is longer */
    uint8_t  quick_sym[512];    /* ...and what it stands for */
    int32_t  last[18];          /* the last code of each length, -1 when there is none */
    int32_t  offset[18];        /* what to add to a code of that length to find its value */
    uint8_t  values[256];
    int      set;
} JHUFF;

typedef struct {
    int       id;
    int       across, down;     /* its sampling: blocks in a unit */
    int       quant;            /* which table of divisors */
    int       dc_table, ac_table;
    int       blocks_w, blocks_h;   /* blocks, in whole units */
    int       scan_w, scan_h;   /* blocks when it has a scan to itself */
    int       rows_held;        /* rows of blocks "coef" holds */
    int16_t  *coef;
    int32_t   pred;             /* the last DC value */
    uint8_t  *plane;            /* a band of its samples: blocks_w * 8 by down * 8 */
    uint16_t *xmap;             /* for a pixel across the picture, the sample across the plane */
} JCOMP;

typedef struct {
    SINK          *sink;
    const uint8_t *data;
    unsigned int   len, pos;
    uint32_t       bits;        /* the bits not used yet, from the top */
    int            nbits;
    int            marker;      /* the marker that ended the packed data, 0 while there is more */
    int            past;        /* bytes of nothing read after the data ran out */
    int            failed;

    int            width, height, ncomp;
    int            progressive;
    int            whole;       /* all the coefficients are kept, not a band */
    int            max_across, max_down;
    int            units_x, units_y;
    int            restart;     /* units between restart markers, 0 for none */
    int            adobe, transform;
    uint16_t       quant[4][64];
    JHUFF         *dc, *ac;     /* four of each */
    JCOMP          comp[4];

    /* the scan being read */
    int            scan_count, scan_comp[4];
    int            first, last_k, high, low;
    int            run;         /* blocks still to pass that are at their end */
    int            band_base;   /* the row of units a band's coefficients are */
    int            rows_out;    /* bands handed on */
    uint8_t       *line;
} JPEG;

/* ------------------------------------------------------------------ */
/* bits                                                                */
/* ------------------------------------------------------------------ */
static void bits_fill( JPEG *jp )
{
    while ( jp->nbits <= 24 ) {
        uint32_t byte = 0;

        if ( !jp->marker && jp->pos < jp->len ) {
            byte = jp->data[jp->pos];
            if ( byte != 0xFF ) {
                jp->pos++;
            } else if ( jp->pos + 1 < jp->len && jp->data[jp->pos + 1] == 0 ) {
                jp->pos += 2;                   /* FF 00 is a byte of FF */
            } else if ( jp->pos + 1 < jp->len && jp->data[jp->pos + 1] == 0xFF ) {
                jp->pos++;                      /* padding before a marker */
                continue;
            } else {
                jp->marker = jp->pos + 1 < jp->len ? jp->data[jp->pos + 1] : 0xD9;
                byte = 0;
            }
        } else {
            if ( !jp->marker ) jp->marker = 0xD9;       /* the file ended */
            if ( ++jp->past > 16 ) jp->failed = 1;      /* reading nothing: give the scan up */
        }
        jp->bits |= byte << ( 24 - jp->nbits );
        jp->nbits += 8;
    }
}

static int bits_get( JPEG *jp, int count )
{
    int value;

    if ( count == 0 ) return 0;
    if ( jp->nbits < count ) bits_fill( jp );
    value = (int)( jp->bits >> ( 32 - count ) );
    jp->bits <<= count;
    jp->nbits -= count;
    return value;
}

/* "count" bits as the number they stand for: the top bit clear means
   a number below zero */
static int bits_number( JPEG *jp, int count )
{
    int value;

    if ( count == 0 ) return 0;
    value = bits_get( jp, count );
    if ( value < ( 1 << ( count - 1 ) ) ) value -= ( 1 << count ) - 1;
    return value;
}

/* a table of codes from a DHT segment: how many codes of each length
   1 to 16, then what they stand for.  0 when the counts make no code. */
static int huff_build( JHUFF *huff, const uint8_t *counts, const uint8_t *values, int total )
{
    int length, i, code = 0, at = 0;

    mem_set( huff, 0, sizeof( *huff ) );
    mem_cpy( huff->values, values, (unsigned int)total );
    for ( length = 1; length <= 16; length++ ) {
        huff->offset[length] = at - code;
        for ( i = 0; i < counts[length - 1]; i++, at++, code++ ) {
            if ( code >= ( 1 << length ) ) return 0;
            if ( length <= 9 ) {
                int from = code << ( 9 - length ), span = 1 << ( 9 - length ), fill;

                for ( fill = 0; fill < span; fill++ ) {
                    huff->quick_len[from + fill] = (uint8_t)length;
                    huff->quick_sym[from + fill] = values[at];
                }
            }
        }
        huff->last[length] = counts[length - 1] ? code - 1 : -1;
        code <<= 1;
    }
    huff->set = 1;
    return 1;
}

static int huff_get( JPEG *jp, const JHUFF *huff )
{
    int look, length;

    if ( jp->nbits < 16 ) bits_fill( jp );
    look = (int)( jp->bits >> 23 );
    length = huff->quick_len[look];
    if ( length ) {
        jp->bits <<= length;
        jp->nbits -= length;
        return huff->quick_sym[look];
    }
    for ( length = 10; length <= 16; length++ ) {
        int32_t code = (int32_t)( jp->bits >> ( 32 - length ) );

        if ( code <= huff->last[length] ) {
            jp->bits <<= length;
            jp->nbits -= length;
            return huff->values[( code + huff->offset[length] ) & 255];
        }
    }
    jp->failed = 1;                     /* no code begins like that */
    return 0;
}

/* ------------------------------------------------------------------ */
/* the blocks of a scan                                                */
/* ------------------------------------------------------------------ */

/* a whole block, as a baseline file has them */
static void block_whole( JPEG *jp, JCOMP *comp, int16_t *block )
{
    const JHUFF *ac = &jp->ac[comp->ac_table];
    int          size = huff_get( jp, &jp->dc[comp->dc_table] ), at;

    if ( size > 15 ) {
        jp->failed = 1;
        return;
    }
    comp->pred += bits_number( jp, size );
    block[0] = (int16_t)comp->pred;
    for ( at = 1; at < 64; ) {
        int both = huff_get( jp, ac ), zeros = both >> 4;

        size = both & 15;
        if ( size == 0 ) {
            if ( zeros != 15 ) break;           /* the rest of the block is nothing */
            at += 16;
            continue;
        }
        at += zeros;
        if ( at > 63 ) {
            jp->failed = 1;
            return;
        }
        block[zigzag[at++]] = (int16_t)bits_number( jp, size );
    }
}

/* progressive: the DC value, coarse first and then a bit at a time */
static void block_dc( JPEG *jp, JCOMP *comp, int16_t *block )
{
    if ( jp->high == 0 ) {
        int size = huff_get( jp, &jp->dc[comp->dc_table] );

        if ( size > 15 ) {
            jp->failed = 1;
            return;
        }
        comp->pred += bits_number( jp, size );
        block[0] = (int16_t)( comp->pred * ( 1 << jp->low ) );
    } else if ( bits_get( jp, 1 ) ) {
        block[0] = (int16_t)( block[0] | ( 1 << jp->low ) );
    }
}

/* progressive: some of the AC values, coarse */
static void block_ac_first( JPEG *jp, JCOMP *comp, int16_t *block )
{
    const JHUFF *ac = &jp->ac[comp->ac_table];
    int          at;

    if ( jp->run > 0 ) {
        jp->run--;
        return;
    }
    for ( at = jp->first; at <= jp->last_k; ) {
        int both = huff_get( jp, ac ), zeros = both >> 4, size = both & 15;

        if ( size == 0 ) {
            if ( zeros < 15 ) {
                /* this block and so many after it have nothing more */
                jp->run = ( 1 << zeros ) - 1;
                if ( zeros ) jp->run += bits_get( jp, zeros );
                break;
            }
            at += 16;
            continue;
        }
        at += zeros;
        if ( at > jp->last_k ) {
            jp->failed = 1;
            return;
        }
        block[zigzag[at++]] = (int16_t)( bits_number( jp, size ) * ( 1 << jp->low ) );
    }
}

/* one more bit for a value that is not 0 yet */
static void refine( JPEG *jp, int16_t *value )
{
    int bit = 1 << jp->low;

    if ( bits_get( jp, 1 ) && ( *value & bit ) == 0 ) {
        *value = (int16_t)( *value >= 0 ? *value + bit : *value - bit );
    }
}

/* progressive: the AC values a bit finer - those that are something
   get their next bit, and some that were nothing become +1 or -1 (at
   this bit) */
static void block_ac_refine( JPEG *jp, JCOMP *comp, int16_t *block )
{
    const JHUFF *ac = &jp->ac[comp->ac_table];
    int          at = jp->first, bit = 1 << jp->low;

    if ( jp->run == 0 ) {
        for ( ; at <= jp->last_k; at++ ) {
            int both = huff_get( jp, ac ), zeros = both >> 4, size = both & 15, fresh = 0;

            if ( size == 0 ) {
                if ( zeros < 15 ) {
                    jp->run = 1 << zeros;
                    if ( zeros ) jp->run += bits_get( jp, zeros );
                    break;
                }
            } else {
                fresh = bits_get( jp, 1 ) ? bit : -bit;
            }
            /* pass "zeros" values that are nothing, giving those on
               the way that are something their bit */
            for ( ; at <= jp->last_k; at++ ) {
                int16_t *value = &block[zigzag[at]];

                if ( *value != 0 ) refine( jp, value );
                else if ( --zeros < 0 ) break;
            }
            if ( fresh && at <= jp->last_k ) block[zigzag[at]] = (int16_t)fresh;
            if ( jp->failed ) return;
        }
    }
    if ( jp->run > 0 ) {
        for ( ; at <= jp->last_k; at++ ) {
            int16_t *value = &block[zigzag[at]];

            if ( *value != 0 ) refine( jp, value );
        }
        jp->run--;
    }
}

/* ------------------------------------------------------------------ */
/* numbers into samples                                                */
/*                                                                     */
/* The inverse cosine transform, eight values at a time: the sum for   */
/* each output written out from the transform's definition, its even   */
/* and odd terms shared between the two outputs that mirror each       */
/* other.  The cosines are times 4096.                                 */
/* ------------------------------------------------------------------ */
#define COS1    4017
#define COS2    3784
#define COS3    3406
#define COS4    2896
#define COS5    2276
#define COS6    1567
#define COS7    799

static void inverse8( const int32_t *in, int32_t *out )
{
    int32_t even0 = ( in[0] + in[4] ) * COS4, even1 = ( in[0] - in[4] ) * COS4;
    int32_t even2 = in[2] * COS6 - in[6] * COS2, even3 = in[2] * COS2 + in[6] * COS6;
    int32_t sum0 = even0 + even3, sum1 = even1 + even2, sum2 = even1 - even2, sum3 = even0 - even3;
    int32_t odd0 = in[1] * COS1 + in[3] * COS3 + in[5] * COS5 + in[7] * COS7;
    int32_t odd1 = in[1] * COS3 - in[3] * COS7 - in[5] * COS1 - in[7] * COS5;
    int32_t odd2 = in[1] * COS5 - in[3] * COS1 + in[5] * COS7 + in[7] * COS3;
    int32_t odd3 = in[1] * COS7 - in[3] * COS5 + in[5] * COS3 - in[7] * COS1;

    out[0] = sum0 + odd0;
    out[7] = sum0 - odd0;
    out[1] = sum1 + odd1;
    out[6] = sum1 - odd1;
    out[2] = sum2 + odd2;
    out[5] = sum2 - odd2;
    out[3] = sum3 + odd3;
    out[4] = sum3 - odd3;
}

/* a block of coefficients into eight rows of samples.  A coefficient
   times its divisor is held to 12 bits and a sign - three times what
   a picture can make - so that no sum below can pass 31 bits. */
static void block_samples( const int16_t *coef, const uint16_t *quant, uint8_t *out, int stride )
{
    int32_t work[64], in[8], made[8];
    int     row, col, i;

    for ( row = 0; row < 8; row++ ) {
        int plain = 1;

        for ( i = 0; i < 8; i++ ) {
            int32_t value = (int32_t)coef[row * 8 + i] * (int32_t)quant[row * 8 + i];

            in[i] = value > 4095 ? 4095 : value < -4095 ? -4095 : value;
            if ( i && in[i] ) plain = 0;
        }
        if ( plain ) {
            int32_t value = ( in[0] * COS4 + 1024 ) >> 11;

            for ( i = 0; i < 8; i++ ) work[row * 8 + i] = value;
        } else {
            inverse8( in, made );
            for ( i = 0; i < 8; i++ ) work[row * 8 + i] = ( made[i] + 1024 ) >> 11;
        }
    }
    for ( col = 0; col < 8; col++ ) {
        int plain = 1;

        for ( i = 0; i < 8; i++ ) {
            in[i] = work[i * 8 + col];
            if ( i && in[i] ) plain = 0;
        }
        if ( plain ) {
            int32_t value = ( ( in[0] * COS4 + 16384 ) >> 15 ) + 128;
            uint8_t sample = (uint8_t)( value < 0 ? 0 : value > 255 ? 255 : value );

            for ( i = 0; i < 8; i++ ) out[i * stride + col] = sample;
        } else {
            inverse8( in, made );
            for ( i = 0; i < 8; i++ ) {
                int32_t value = ( ( made[i] + 16384 ) >> 15 ) + 128;

                out[i * stride + col] = (uint8_t)( value < 0 ? 0 : value > 255 ? 255 : value );
            }
        }
    }
}

/* color: the tables for YCbCr to RGB, made once */
static int32_t red_of_cr[256], blue_of_cb[256], green_of_cr[256], green_of_cb[256];
static int     color_made;

static void color_tables( void )
{
    int i;

    for ( i = 0; i < 256; i++ ) {
        int32_t off = i - 128;

        red_of_cr[i] = ( 91881L * off + ( off < 0 ? -32768L : 32768L ) ) / 65536L;
        blue_of_cb[i] = ( 116130L * off + ( off < 0 ? -32768L : 32768L ) ) / 65536L;
        green_of_cr[i] = -46802L * off;
        green_of_cb[i] = -22554L * off + 32768L;
    }
    color_made = 1;
}

static uint8_t hold8( int32_t value )
{
    return (uint8_t)( value < 0 ? 0 : value > 255 ? 255 : value );
}

/* A band - one row of units - turned from coefficients into rows of
   the picture and handed on.  "band" is which; its coefficients are
   "from" rows of blocks into each component's store. */
static void band_out( JPEG *jp, int band )
{
    int ci, row, x, rows = jp->max_down * 8;

    for ( ci = 0; ci < jp->ncomp; ci++ ) {
        JCOMP *comp = &jp->comp[ci];
        int    from = jp->whole ? band * comp->down : 0, stride = comp->blocks_w * 8, by, bx;

        for ( by = 0; by < comp->down; by++ ) {
            const int16_t *coef = comp->coef + (unsigned int)( from + by ) * (unsigned int)comp->blocks_w * 64;

            for ( bx = 0; bx < comp->blocks_w; bx++ ) {
                block_samples( coef + bx * 64, jp->quant[comp->quant], comp->plane + by * 8 * stride + bx * 8, stride );
            }
        }
    }
    for ( row = 0; row < rows; row++ ) {
        const uint8_t *from[4];
        uint8_t       *out = jp->line;

        if ( band * rows + row >= jp->height ) break;
        for ( ci = 0; ci < jp->ncomp; ci++ ) {
            JCOMP *comp = &jp->comp[ci];

            from[ci] = comp->plane + ( row * comp->down / jp->max_down ) * comp->blocks_w * 8;
        }
        if ( jp->ncomp == 1 ) {
            for ( x = 0; x < jp->width; x++, out += 4 ) {
                out[0] = out[1] = out[2] = from[0][x];
                out[3] = 255;
            }
        } else {
            const uint16_t *map0 = jp->comp[0].xmap, *map1 = jp->comp[1].xmap, *map2 = jp->comp[2].xmap;
            int             plain_rgb = jp->ncomp == 3 && jp->adobe && jp->transform == 0;
            int             direct = jp->ncomp == 4 && !( jp->adobe && jp->transform == 2 );

            if ( jp->ncomp == 3 && jp->comp[0].id == 'R' && jp->comp[1].id == 'G' && jp->comp[2].id == 'B' ) plain_rgb = 1;
            for ( x = 0; x < jp->width; x++, out += 4 ) {
                int first = from[0][map0[x]], second = from[1][map1[x]], third = from[2][map2[x]];
                int red, green, blue;

                if ( plain_rgb || direct ) {
                    red = first;
                    green = second;
                    blue = third;
                } else {
                    red = hold8( first + red_of_cr[third] );
                    green = hold8( first + ( ( green_of_cb[second] + green_of_cr[third] ) >> 16 ) );
                    blue = hold8( first + blue_of_cb[second] );
                }
                if ( jp->ncomp == 4 ) {
                    /* four inks.  Adobe's files hold them upside down
                       (255 is no ink); theirs made from YCbCr hold the
                       three colors the right way up after the change */
                    int black = from[3][jp->comp[3].xmap[x]];

                    if ( !jp->adobe ) {
                        red = 255 - red;
                        green = 255 - green;
                        blue = 255 - blue;
                        black = 255 - black;
                    } else if ( jp->transform == 2 ) {
                        red = 255 - red;
                        green = 255 - green;
                        blue = 255 - blue;
                    }
                    red = red * black / 255;
                    green = green * black / 255;
                    blue = blue * black / 255;
                }
                out[0] = (uint8_t)red;
                out[1] = (uint8_t)green;
                out[2] = (uint8_t)blue;
                out[3] = 255;
            }
        }
        sink_row( jp->sink, jp->line );
    }
    jp->rows_out = band + 1;
}

/* ------------------------------------------------------------------ */
/* a scan                                                              */
/* ------------------------------------------------------------------ */

/* at a restart point: the marker passed, and everything that runs from
   block to block begun again.  0 when the data has no more. */
static int scan_restart( JPEG *jp )
{
    int ci;

    jp->bits = 0;
    jp->nbits = 0;
    if ( !jp->marker ) {
        /* the marker was not met while reading: look for it */
        while ( jp->pos + 1 < jp->len && !( jp->data[jp->pos] == 0xFF && jp->data[jp->pos + 1] != 0 &&
                                            jp->data[jp->pos + 1] != 0xFF ) ) jp->pos++;
        if ( jp->pos + 1 >= jp->len ) return 0;
        jp->marker = jp->data[jp->pos + 1];
    }
    if ( jp->marker < 0xD0 || jp->marker > 0xD7 ) return 0;
    jp->pos += 2;
    jp->marker = 0;
    jp->past = 0;
    jp->run = 0;
    for ( ci = 0; ci < jp->ncomp; ci++ ) jp->comp[ci].pred = 0;
    return 1;
}

static void scan_block( JPEG *jp, JCOMP *comp, int bx, int by )
{
    int16_t *block;

    /* the place is the scan's own counting, inside what was allocated:
       by below rows_held and bx below blocks_w */
    if ( by < 0 || by >= comp->rows_held || bx < 0 || bx >= comp->blocks_w ) {
        jp->failed = 1;
        return;
    }
    block = comp->coef + ( (unsigned int)by * (unsigned int)comp->blocks_w + (unsigned int)bx ) * 64;
    if ( !jp->progressive ) block_whole( jp, comp, block );
    else if ( jp->first == 0 ) block_dc( jp, comp, block );
    else if ( jp->high == 0 ) block_ac_first( jp, comp, block );
    else block_ac_refine( jp, comp, block );
}

static void scan_read( JPEG *jp )
{
    int across, down, ux, uy, since = 0, ci, si;

    jp->bits = 0;
    jp->nbits = 0;
    jp->marker = 0;
    jp->past = 0;
    jp->run = 0;
    for ( ci = 0; ci < jp->ncomp; ci++ ) jp->comp[ci].pred = 0;

    if ( jp->scan_count == 1 ) {
        across = jp->comp[jp->scan_comp[0]].scan_w;
        down = jp->comp[jp->scan_comp[0]].scan_h;
    } else {
        across = jp->units_x;
        down = jp->units_y;
    }
    for ( uy = 0; uy < down && !jp->failed; uy++ ) {
        for ( ux = 0; ux < across && !jp->failed; ux++ ) {
            if ( jp->restart && since == jp->restart ) {
                if ( !scan_restart( jp ) ) {
                    jp->failed = 1;
                    break;
                }
                since = 0;
            }
            since++;
            if ( jp->scan_count == 1 ) {
                scan_block( jp, &jp->comp[jp->scan_comp[0]], ux, jp->whole ? uy : 0 );
            } else {
                for ( si = 0; si < jp->scan_count; si++ ) {
                    JCOMP *comp = &jp->comp[jp->scan_comp[si]];
                    int    bx, by, base = jp->whole ? uy * comp->down : 0;

                    for ( by = 0; by < comp->down; by++ ) {
                        for ( bx = 0; bx < comp->across; bx++ ) {
                            scan_block( jp, comp, ux * comp->across + bx, base + by );
                        }
                    }
                }
            }
        }
        if ( !jp->whole ) {
            /* a band is complete (or as complete as it will be) */
            if ( ux > 0 ) band_out( jp, uy );
            for ( ci = 0; ci < jp->ncomp; ci++ ) {
                JCOMP *comp = &jp->comp[ci];

                mem_set( comp->coef, 0, (unsigned int)comp->rows_held * (unsigned int)comp->blocks_w * 128 );
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* the file                                                            */
/* ------------------------------------------------------------------ */
static unsigned int be16( const uint8_t *at )
{
    return ( (unsigned int)at[0] << 8 ) | at[1];
}

/* The next segment from "*pos": its marker, and its contents (*body,
   *size) when it has any.  0 at the end of the file.  Restart markers
   and stray bytes are passed over. */
static int next_segment( const uint8_t *data, unsigned int len, unsigned int *pos, const uint8_t **body,
                         unsigned int *size )
{
    unsigned int at = *pos;

    for ( ;; ) {
        int marker;

        while ( at < len && data[at] != 0xFF ) at++;
        while ( at < len && data[at] == 0xFF ) at++;
        if ( at >= len ) return 0;
        marker = data[at++];
        if ( marker == 0 || ( marker >= 0xD0 && marker <= 0xD7 ) || marker == 0x01 ) continue;
        *body = data + at;
        *size = 0;
        if ( marker != 0xD8 && marker != 0xD9 ) {
            unsigned int length;

            if ( len - at < 2 ) return 0;
            length = be16( data + at );
            if ( length < 2 || length > len - at ) return 0;
            *body = data + at + 2;
            *size = length - 2;
            at += length;
        }
        *pos = at;
        return marker;
    }
}

static int is_frame( int marker )
{
    return marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC;
}

int jpeg_size( const uint8_t *data, unsigned int len, int *width, int *height )
{
    unsigned int   pos = 2, size;
    const uint8_t *body;
    int            marker;

    while ( ( marker = next_segment( data, len, &pos, &body, &size ) ) != 0 ) {
        if ( is_frame( marker ) ) {
            if ( size < 6 ) return 0;
            *height = (int)be16( body + 1 );
            *width = (int)be16( body + 3 );
            return *width >= 1 && *height >= 1 && *width <= IMAGE_MAX_SIDE && *height <= IMAGE_MAX_SIDE;
        }
        if ( marker == 0xDA || marker == 0xD9 ) return 0;
    }
    return 0;
}

/* the frame header: sizes, components, and the memory that does not
   depend on how the scans come */
static int frame_start( JPEG *jp, const uint8_t *body, unsigned int size )
{
    int ci;

    if ( jp->ncomp || size < 6 || body[0] != 8 ) return 0;
    jp->height = (int)be16( body + 1 );
    jp->width = (int)be16( body + 3 );
    jp->ncomp = body[5];
    if ( jp->width < 1 || jp->height < 1 || jp->width > IMAGE_MAX_SIDE || jp->height > IMAGE_MAX_SIDE ) return 0;
    if ( ( jp->ncomp != 1 && jp->ncomp != 3 && jp->ncomp != 4 ) || size < 6 + (unsigned int)jp->ncomp * 3 ) return 0;
    for ( ci = 0; ci < jp->ncomp; ci++ ) {
        JCOMP *comp = &jp->comp[ci];

        comp->id = body[6 + ci * 3];
        comp->across = body[7 + ci * 3] >> 4;
        comp->down = body[7 + ci * 3] & 15;
        comp->quant = body[8 + ci * 3];
        if ( comp->across < 1 || comp->across > 4 || comp->down < 1 || comp->down > 4 || comp->quant > 3 ) return 0;
        if ( jp->ncomp == 1 ) comp->across = comp->down = 1;    /* one component: its blocks are the units */
        jp->max_across = MAX( jp->max_across, comp->across );
        jp->max_down = MAX( jp->max_down, comp->down );
    }
    jp->units_x = ( jp->width + jp->max_across * 8 - 1 ) / ( jp->max_across * 8 );
    jp->units_y = ( jp->height + jp->max_down * 8 - 1 ) / ( jp->max_down * 8 );
    for ( ci = 0; ci < jp->ncomp; ci++ ) {
        JCOMP *comp = &jp->comp[ci];
        int    x;

        comp->blocks_w = jp->units_x * comp->across;
        comp->blocks_h = jp->units_y * comp->down;
        comp->scan_w = ( ( jp->width * comp->across + jp->max_across - 1 ) / jp->max_across + 7 ) / 8;
        comp->scan_h = ( ( jp->height * comp->down + jp->max_down - 1 ) / jp->max_down + 7 ) / 8;
        comp->plane = (uint8_t *)try_alloc( (unsigned int)comp->blocks_w * 8 * (unsigned int)comp->down * 8 );
        comp->xmap = (uint16_t *)try_alloc( (unsigned int)jp->width * sizeof( uint16_t ) );
        if ( comp->plane == NULL || comp->xmap == NULL ) {
            jp->sink->no_memory = 1;
            return 0;
        }
        for ( x = 0; x < jp->width; x++ ) comp->xmap[x] = (uint16_t)( x * comp->across / jp->max_across );
    }
    jp->line = (uint8_t *)try_alloc( (unsigned int)jp->width * 4 );
    if ( jp->line == NULL ) {
        jp->sink->no_memory = 1;
        return 0;
    }
    return 1;
}

/* the store for the coefficients, once the first scan shows which way
   the file goes */
static int coef_start( JPEG *jp )
{
    unsigned int total = 0;
    int          ci;

    for ( ci = 0; ci < jp->ncomp; ci++ ) {
        JCOMP       *comp = &jp->comp[ci];
        unsigned int bytes;

        comp->rows_held = jp->whole ? comp->blocks_h : comp->down;
        bytes = (unsigned int)comp->rows_held * (unsigned int)comp->blocks_w * 128;
        if ( bytes > IMG_WORK_MOST - total ) return 0;
        total += bytes;
    }
    for ( ci = 0; ci < jp->ncomp; ci++ ) {
        JCOMP       *comp = &jp->comp[ci];
        unsigned int bytes = (unsigned int)comp->rows_held * (unsigned int)comp->blocks_w * 128;

        comp->coef = (int16_t *)try_alloc( bytes );
        if ( comp->coef == NULL ) {
            jp->sink->no_memory = 1;
            return 0;
        }
        mem_set( comp->coef, 0, bytes );
    }
    return 1;
}

/* a scan's header: which components, which tables, which part of the
   blocks.  0 when it asks for what the file has not set up. */
static int scan_start( JPEG *jp, const uint8_t *body, unsigned int size )
{
    int si, ci;

    if ( jp->ncomp == 0 || size < 1 ) return 0;
    jp->scan_count = body[0];
    if ( jp->scan_count < 1 || jp->scan_count > jp->ncomp || size < 4 + (unsigned int)jp->scan_count * 2 ) return 0;
    for ( si = 0; si < jp->scan_count; si++ ) {
        int id = body[1 + si * 2], tables = body[2 + si * 2];

        for ( ci = 0; ci < jp->ncomp && jp->comp[ci].id != id; ci++ ) {
        }
        if ( ci == jp->ncomp || ( tables >> 4 ) > 3 || ( tables & 15 ) > 3 ) return 0;
        jp->scan_comp[si] = ci;
        jp->comp[ci].dc_table = tables >> 4;
        jp->comp[ci].ac_table = tables & 15;
    }
    body += 1 + jp->scan_count * 2;
    if ( jp->progressive ) {
        jp->first = body[0];
        jp->last_k = body[1];
        jp->high = body[2] >> 4;
        jp->low = body[2] & 15;
        if ( jp->first > jp->last_k || jp->last_k > 63 || jp->low > 13 || jp->high > 13 ) return 0;
        if ( jp->first == 0 && jp->last_k != 0 ) return 0;
        if ( jp->first > 0 && jp->scan_count != 1 ) return 0;
    } else {
        jp->first = 0;
        jp->last_k = 63;
        jp->high = jp->low = 0;
    }
    /* the tables the scan decodes with must have been given */
    for ( si = 0; si < jp->scan_count; si++ ) {
        JCOMP *comp = &jp->comp[jp->scan_comp[si]];

        if ( jp->first == 0 && jp->high == 0 && !jp->dc[comp->dc_table].set ) return 0;
        if ( jp->last_k > 0 && !jp->ac[comp->ac_table].set ) return 0;
    }
    return 1;
}

#define SCANS_MOST      100             /* passes over one picture */

int jpeg_decode( const uint8_t *data, unsigned int len, SINK *sink )
{
    JPEG          *jp;
    unsigned int   pos = 2, size;
    const uint8_t *body;
    int            marker, ci, started = 0, stop = 0, scans = 0;

    if ( !color_made ) color_tables();
    jp = (JPEG *)try_alloc( sizeof( *jp ) );
    if ( jp == NULL ) {
        sink->no_memory = 1;
        return 0;
    }
    mem_set( jp, 0, sizeof( *jp ) );
    jp->sink = sink;
    jp->data = data;
    jp->len = len;
    jp->dc = (JHUFF *)try_alloc( sizeof( JHUFF ) * 8 );
    if ( jp->dc == NULL ) {
        sink->no_memory = 1;
        xfree( jp );
        return 0;
    }
    mem_set( jp->dc, 0, sizeof( JHUFF ) * 8 );
    jp->ac = jp->dc + 4;

    while ( !stop && ( marker = next_segment( data, len, &pos, &body, &size ) ) != 0 ) {
        switch ( marker ) {
        case 0xDB:                      /* divisors */
            while ( size >= 65 ) {
                int wide = body[0] >> 4, which = body[0] & 15, i;

                if ( which > 3 || wide > 1 || ( wide && size < 129 ) ) {
                    stop = 1;
                    break;
                }
                for ( i = 0; i < 64; i++ ) {
                    jp->quant[which][zigzag[i]] = (uint16_t)( wide ? be16( body + 1 + i * 2 ) : body[1 + i] );
                }
                body += wide ? 129 : 65;
                size -= wide ? 129 : 65;
            }
            break;
        case 0xC4:                      /* code tables */
            while ( size >= 17 ) {
                int kind = body[0] >> 4, which = body[0] & 15, total = 0, i;

                for ( i = 0; i < 16; i++ ) total += body[1 + i];
                if ( kind > 1 || which > 3 || total > 256 || size < 17 + (unsigned int)total ||
                     !huff_build( kind ? &jp->ac[which] : &jp->dc[which], body + 1, body + 17, total ) ) {
                    stop = 1;
                    break;
                }
                body += 17 + total;
                size -= 17 + (unsigned int)total;
            }
            break;
        case 0xC0: case 0xC1: case 0xC2:
            jp->progressive = marker == 0xC2;
            if ( !frame_start( jp, body, size ) ) stop = 1;
            break;
        case 0xDD:
            if ( size >= 2 ) jp->restart = (int)be16( body );
            break;
        case 0xEE:                      /* Adobe's note on how the colors are held */
            if ( size >= 12 && mem_cmp( body, "Adobe", 5 ) == 0 ) {
                jp->adobe = 1;
                jp->transform = body[11];
            }
            break;
        case 0xDA:
            /* a picture built up in passes has about ten of them: a file
               that goes on and on is not followed, since every pass
               visits every block */
            if ( ++scans > SCANS_MOST || !scan_start( jp, body, size ) ) {
                stop = 1;
                break;
            }
            if ( !started ) {
                jp->whole = jp->progressive || jp->scan_count != jp->ncomp;
                if ( !coef_start( jp ) || !sink_start( sink, jp->width, jp->height, 0 ) ) {
                    stop = 1;
                    break;
                }
                started = 1;
            }
            jp->pos = pos;
            jp->failed = 0;
            scan_read( jp );
            pos = jp->pos;
            if ( !jp->whole ) stop = 1;         /* its one scan is all there is */
            break;
        case 0xD9:
            stop = 1;
            break;
        default:
            if ( is_frame( marker ) ) stop = 1; /* a kind of JPEG this does not decode */
            break;
        }
    }

    /* the kinds read whole are turned into rows now, with whatever
       their scans brought */
    if ( started && jp->whole ) {
        int band;

        for ( band = 0; band < jp->units_y; band++ ) band_out( jp, band );
    }
    for ( ci = 0; ci < 4; ci++ ) {
        xfree( jp->comp[ci].coef );
        xfree( jp->comp[ci].plane );
        xfree( jp->comp[ci].xmap );
    }
    xfree( jp->line );
    xfree( jp->dc );
    xfree( jp );
    return started;
}
