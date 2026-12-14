/*
 * RASTER.C - shapes into pixels.
 *
 * A shape arrives as straight edges (curves are already flattened, in
 * PATH.C) and is scanned from the top.  Each pixel row is sampled at
 * four heights, and along each sample the shape's extent is taken
 * exactly, to a 64th of a pixel - so a pixel's coverage is one of 256
 * levels, a vertical stem's edge is as good as it can be, and a
 * horizontal one has four steps to fade through.  That is what makes
 * ten-point text readable on a 640-pixel screen.
 *
 * The coverage of a row is kept as differences: a span adds at its
 * start and takes away at its end, and one pass along the row sums
 * them.  A span therefore costs the same however long it is.
 *
 * What is done with the coverage is the caller's: ras_fill paints it
 * into a canvas through a PAINT and a CLIP; a glyph keeps it as a
 * bitmap (GLYPH.C); a clipping path keeps it as a MASK, run-length
 * coded, which later shapes are multiplied by.
 */
#include "gfx.h"

#define SUB_ROWS    4               /* samples down one pixel */
#define SUB_FULL    64              /* a sample of a whole pixel */
#define DEV_LIMIT   0x3E800000L     /* 16000 pixels: nothing is drawn beyond */

typedef struct {
    int     top, bot;               /* sample rows: the first, and one past the last */
    fx      xpos;                   /* where it crosses the current sample row */
    fx      step;                   /* ...and how far that moves a row down */
    int     dir;                    /* +1 going down, -1 going up */
} EDGE;

static EDGE        *edges;
static unsigned int edge_count, edge_cap;
static int          box_top, box_bot;   /* sample rows */
static fx           box_left, box_right;

static unsigned int *active;
static unsigned int  active_cap;
static int          *diffs;             /* a row's coverage, as differences */
static uint8_t      *cover;             /* ...and summed */
static unsigned int  row_cap;
static uint8_t      *work_cov;          /* paint_row's own copies */
static uint8_t      *work_bgr;
static unsigned int  work_cap;

static void *grow( void *old, unsigned int old_bytes, unsigned int new_bytes )
{
    void *mem = xalloc( new_bytes );

    if ( old ) {
        mem_cpy( mem, old, old_bytes );
        xfree( old );
    }
    return mem;
}

/* the caches RASTER.C keeps are scratch: all of it can go */
int raster_reclaim( void )
{
    int freed = 0;

    if ( edge_count == 0 && edge_cap > 4096 ) {
        xfree( edges );
        edges = NULL;
        edge_cap = 0;
        freed = 1;
    }
    return freed;
}

/* every block of it, given back (pdf_done) */
void raster_done( void )
{
    xfree( edges );
    xfree( active );
    xfree( diffs );
    xfree( cover );
    xfree( work_cov );
    xfree( work_bgr );
    edges = NULL;
    active = NULL;
    diffs = NULL;
    cover = NULL;
    work_cov = work_bgr = NULL;
    edge_count = edge_cap = 0;
    active_cap = row_cap = work_cap = 0;
}

/* ------------------------------------------------------------------ */
/* edges                                                               */
/* ------------------------------------------------------------------ */

void ras_begin( void )
{
    edge_count = 0;
    box_top = 0x7FFFFFFFL;
    box_bot = -0x7FFFFFFFL;
    box_left = FX_MAX;
    box_right = -FX_MAX;
}

int ras_empty( void )
{
    return edge_count == 0;
}

#define LIMIT( val )    ((val) > DEV_LIMIT ? DEV_LIMIT : ((val) < -DEV_LIMIT ? -DEV_LIMIT : (val)))

void ras_line( fx x0, fx y0, fx x1, fx y1 )
{
    EDGE *edge;
    fx swap;
    int top, bot, dir = 1;

    x0 = LIMIT( x0 );
    y0 = LIMIT( y0 );
    x1 = LIMIT( x1 );
    y1 = LIMIT( y1 );
    if ( y0 > y1 ) {
        swap = y0;
        y0 = y1;
        y1 = swap;
        swap = x0;
        x0 = x1;
        x1 = swap;
        dir = -1;
    }
    /* sample row k is at height (k + 1/2) / 4: the rows this edge crosses */
    top = (y0 + 8191) >> 14;
    bot = (y1 + 8191) >> 14;
    if ( top >= bot ) {
        return;
    }
    if ( edge_count == edge_cap ) {
        edges = (EDGE *)grow( edges, edge_count * sizeof( EDGE ),
                              (edge_cap ? edge_cap * 2 : 1024) * sizeof( EDGE ) );
        edge_cap = edge_cap ? edge_cap * 2 : 1024;
    }
    edge = &edges[edge_count++];
    edge->top = top;
    edge->bot = bot;
    edge->dir = dir;
    edge->step = mul_div( x1 - x0, 16384, y1 - y0 );
    edge->xpos = x0 + mul_div( (top << 14) + 8192 - y0, x1 - x0, y1 - y0 );
    if ( top < box_top ) {
        box_top = top;
    }
    if ( bot > box_bot ) {
        box_bot = bot;
    }
    if ( x0 < box_left ) {
        box_left = x0;
    }
    if ( x1 < box_left ) {
        box_left = x1;
    }
    if ( x0 > box_right ) {
        box_right = x0;
    }
    if ( x1 > box_right ) {
        box_right = x1;
    }
}

static void sort_edges( void )
{
    EDGE hold;
    unsigned int gap, at, back;

    for ( gap = 1; gap < edge_count / 3; gap = gap * 3 + 1 ) {
    }
    for ( ; gap; gap /= 3 ) {
        for ( at = gap; at < edge_count; at++ ) {
            if ( edges[at].top >= edges[at - gap].top ) {
                continue;
            }
            hold = edges[at];
            for ( back = at; back >= gap && edges[back - gap].top > hold.top; back -= gap ) {
                edges[back] = edges[back - gap];
            }
            edges[back] = hold;
        }
    }
}

/* ------------------------------------------------------------------ */
/* scanning                                                            */
/* ------------------------------------------------------------------ */

void ras_scan( int cx0, int cy0, int cx1, int cy1, int evenodd, ROWFN fn, void *ctx )
{
    EDGE *edge;
    unsigned int next = 0, live = 0, at, keep, width, hold;
    int row, sample, wind, run;
    fx left, right, from = 0, to, base, limit;
    int ypos, lo, hi, index, cell;

    if ( edge_count == 0 ) {
        return;
    }
    if ( cy0 < (box_top >> 2) ) {
        cy0 = (int)(box_top >> 2);
    }
    if ( cy1 > ((box_bot + 3) >> 2) ) {
        cy1 = (int)((box_bot + 3) >> 2);
    }
    if ( cx0 < FX_FLOOR( box_left ) ) {
        cx0 = (int)FX_FLOOR( box_left );
    }
    if ( cx1 > FX_FLOOR( box_right ) + 1 ) {
        cx1 = (int)FX_FLOOR( box_right ) + 1;
    }
    if ( cx0 >= cx1 || cy0 >= cy1 ) {
        return;
    }
    width = (unsigned int)(cx1 - cx0);
    /* xalloc may leave by pdf_fail: what has been freed is forgotten
       before more is asked for, so that the next page finds nothing
       rather than a block that is no longer its own */
    if ( width + 2 > row_cap ) {
        xfree( diffs );
        xfree( cover );
        diffs = NULL;
        cover = NULL;
        row_cap = 0;
        diffs = (int *)xalloc( (width + 2 + 256) * sizeof( int ) );
        cover = (uint8_t *)xalloc( width + 2 + 256 );
        row_cap = width + 2 + 256;
    }
    if ( edge_count > active_cap ) {
        xfree( active );
        active = NULL;
        active_cap = 0;
        active = (unsigned int *)xalloc( edge_cap * sizeof( unsigned int ) );
        active_cap = edge_cap;
    }
    sort_edges();
    base = I2FX( cx0 );
    limit = I2FX( cx1 ) - base;

    for ( ypos = cy0; ypos < cy1; ypos++ ) {
        lo = (int)width;
        hi = -1;
        for ( sample = 0; sample < SUB_ROWS; sample++ ) {
            row = (int)ypos * SUB_ROWS + sample;
            /* the edges that start here, or started above the clip */
            while ( next < edge_count && edges[next].top <= row ) {
                edge = &edges[next];
                if ( edge->bot > row ) {
                    edge->xpos += edge->step * (row - edge->top);
                    active[live++] = next;
                }
                next++;
            }
            /* the ones that have ended go; the rest are put in order */
            keep = 0;
            for ( at = 0; at < live; at++ ) {
                if ( edges[active[at]].bot > row ) {
                    hold = active[at];
                    for ( index = (int)keep; index > 0 &&
                          edges[active[index - 1]].xpos > edges[hold].xpos; index-- ) {
                        active[index] = active[index - 1];
                    }
                    active[index] = hold;
                    keep++;
                }
            }
            live = keep;
            if ( live == 0 ) {
                if ( next >= edge_count ) {
                    break;
                }
                continue;
            }
            if ( hi < 0 ) {
                mem_set( diffs, 0, (width + 2) * sizeof( int ) );
            }
            wind = 0;
            for ( at = 0; at < live; at++ ) {
                edge = &edges[active[at]];
                if ( evenodd ) {
                    wind ^= 1;
                    if ( wind ) {
                        from = edge->xpos;
                        edge->xpos += edge->step;
                        continue;
                    }
                } else {
                    if ( wind == 0 ) {
                        from = edge->xpos;
                    }
                    wind += edge->dir;
                    if ( wind != 0 ) {
                        edge->xpos += edge->step;
                        continue;
                    }
                }
                to = edge->xpos;
                edge->xpos += edge->step;
                /* a span, from "from" to "to": into the differences */
                left = from - base;
                right = to - base;
                if ( left < 0 ) {
                    left = 0;
                }
                if ( right > limit ) {
                    right = limit;
                }
                if ( left >= right ) {
                    continue;
                }
                cell = (int)(left >> 16);
                run = (left & 0xFFFF) >> 10;
                diffs[cell] += SUB_FULL - run;
                diffs[cell + 1] += run;
                if ( cell < lo ) {
                    lo = cell;
                }
                cell = (int)(right >> 16);
                run = (right & 0xFFFF) >> 10;
                diffs[cell] -= SUB_FULL - run;
                diffs[cell + 1] -= run;
                if ( cell > hi ) {
                    hi = cell;
                }
            }
            if ( evenodd && (wind & 1) ) {
                /* an edge with no partner: nothing to do but end the row */
                continue;
            }
        }
        if ( hi < 0 ) {
            if ( live == 0 && next >= edge_count ) {
                break;
            }
            continue;
        }
        if ( hi >= (int)width ) {
            hi = (int)width - 1;
        }
        run = 0;
        for ( index = lo; index <= hi; index++ ) {
            run += diffs[index];
            cover[index] = (uint8_t)(run > 255 ? 255 : (run < 0 ? 0 : run));
        }
        fn( ctx, ypos, cx0 + lo, cx0 + hi + 1, cover + lo );
    }
}

/* ------------------------------------------------------------------ */
/* painting                                                            */
/* ------------------------------------------------------------------ */

uint32_t rgb_grey( uint32_t rgb )
{
    return (((rgb >> 16) & 0xFF) * 77 + ((rgb >> 8) & 0xFF) * 150 + (rgb & 0xFF) * 29) >> 8;
}

void canvas_clear( CANVAS *cv, uint32_t rgb )
{
    uint8_t *row = cv->pix;
    unsigned int count = (unsigned int)cv->width * (unsigned int)cv->height;

    if ( cv->bpp == 1 ) {
        mem_set( row, (int)rgb_grey( rgb ), count );
    } else if ( ((rgb >> 16) & 0xFF) == (rgb & 0xFF) && ((rgb >> 8) & 0xFF) == (rgb & 0xFF) ) {
        mem_set( row, (int)(rgb & 0xFF), count * 3 );
    } else {
        while ( count-- ) {
            row[0] = (uint8_t)rgb;
            row[1] = (uint8_t)(rgb >> 8);
            row[2] = (uint8_t)(rgb >> 16);
            row += 3;
        }
    }
}

static void work_need( unsigned int count )
{
    if ( count > work_cap ) {
        xfree( work_cov );
        xfree( work_bgr );
        work_cov = work_bgr = NULL;     /* as in ras_scan: xalloc may not come back */
        work_cap = 0;
        work_cov = (uint8_t *)xalloc( count + 256 );
        work_bgr = (uint8_t *)xalloc( (count + 256) * 3 );
        work_cap = count + 256;
    }
}

static int blend_chan( int mode, int dst, int src )
{
    switch ( mode ) {
    case BM_MULTIPLY:
        return DIV255R( dst * src );
    case BM_DARKEN:
        return dst < src ? dst : src;
    case BM_SCREEN:
        return dst + src - DIV255R( dst * src );
    case BM_LIGHTEN:
        return dst > src ? dst : src;
    }
    return src;
}

/* The pixels of paint_pixels and paint_column, clipped already: "count"
   of them from dst, "step" bytes apart (along a row or down a column). */
static void put_pixels( const CANVAS *cv, uint8_t *dst, unsigned int step, int count, const uint8_t *bgr,
                        const uint8_t *alpha, int blend )
{
    int index, level, red, green, blue, grey;

    for ( index = 0; index < count; index++, bgr += 3, dst += step ) {
        level = alpha ? alpha[index] : 255;
        if ( level == 0 ) {
            continue;
        }
        blue = bgr[0];
        green = bgr[1];
        red = bgr[2];
        if ( cv->bpp == 1 ) {
            grey = (red * 77 + green * 150 + blue * 29) >> 8;
            if ( blend ) {
                grey = blend_chan( blend, dst[0], grey );
            }
            dst[0] = (uint8_t)(level == 255 ? grey : dst[0] + (((grey - dst[0]) * level + 128) >> 8));
        } else {
            if ( blend ) {
                blue = blend_chan( blend, dst[0], blue );
                green = blend_chan( blend, dst[1], green );
                red = blend_chan( blend, dst[2], red );
            }
            if ( level == 255 ) {
                dst[0] = (uint8_t)blue;
                dst[1] = (uint8_t)green;
                dst[2] = (uint8_t)red;
            } else {
                dst[0] = (uint8_t)(dst[0] + (((blue - dst[0]) * level + 128) >> 8));
                dst[1] = (uint8_t)(dst[1] + (((green - dst[1]) * level + 128) >> 8));
                dst[2] = (uint8_t)(dst[2] + (((red - dst[2]) * level + 128) >> 8));
            }
        }
    }
}

/* "count" pixels of color at (x0, ypos): bgr is 3 bytes each; alpha a
   byte each, or NULL for all opaque.  For images and shadings. */
void paint_pixels( CANVAS *cv, const CLIP *clip, int ypos, int x0, int count, const uint8_t *bgr,
                   const uint8_t *alpha, int blend )
{
    int skip;

    if ( ypos < clip->y0 || ypos >= clip->y1 ) {
        return;
    }
    if ( x0 < clip->x0 ) {
        skip = clip->x0 - x0;
        bgr += skip * 3;
        if ( alpha ) {
            alpha += skip;
        }
        count -= skip;
        x0 = clip->x0;
    }
    if ( x0 + count > clip->x1 ) {
        count = clip->x1 - x0;
    }
    if ( count <= 0 ) {
        return;
    }
    if ( clip->mask ) {
        work_need( (unsigned int)count );
        if ( alpha ) {
            mem_cpy( work_cov, alpha, (uint32_t)count );
        } else {
            mem_set( work_cov, 255, (uint32_t)count );
        }
        mask_row( clip->mask, ypos, x0, x0 + count, work_cov );
        alpha = work_cov;
    }
    put_pixels( cv, cv->pix + (uint32_t)ypos * cv->stride + (uint32_t)x0 * (uint32_t)cv->bpp, (unsigned int)cv->bpp,
                count, bgr, alpha, blend );
}

/* "count" pixels of color down from (xpos, ypos): an image on its side.
   The pixels are the ones paint_pixels would paint given them one at a
   time, without a call, the clip tests and an address for each. */
void paint_column( CANVAS *cv, const CLIP *clip, int xpos, int ypos, int count, const uint8_t *bgr,
                   const uint8_t *alpha, int blend )
{
    int skip, index;

    if ( xpos < clip->x0 || xpos >= clip->x1 ) {
        return;
    }
    if ( ypos < clip->y0 ) {
        skip = clip->y0 - ypos;
        bgr += skip * 3;
        if ( alpha ) {
            alpha += skip;
        }
        count -= skip;
        ypos = clip->y0;
    }
    if ( ypos + count > clip->y1 ) {
        count = clip->y1 - ypos;
    }
    if ( count <= 0 ) {
        return;
    }
    if ( clip->mask ) {
        work_need( (unsigned int)count );
        if ( alpha ) {
            mem_cpy( work_cov, alpha, (uint32_t)count );
        } else {
            mem_set( work_cov, 255, (uint32_t)count );
        }
        for ( index = 0; index < count; index++ ) {
            mask_row( clip->mask, ypos + index, xpos, xpos + 1, work_cov + index );
        }
        alpha = work_cov;
    }
    put_pixels( cv, cv->pix + (uint32_t)ypos * cv->stride + (uint32_t)xpos * (uint32_t)cv->bpp, cv->stride,
                count, bgr, alpha, blend );
}

/* A row of a shape: "cov" is its coverage from x0 to x1, or NULL for
   all of it.  Clipped here, to the rectangle and to the mask. */
void paint_row( CANVAS *cv, const CLIP *clip, const PAINT *paint, int ypos, int x0, int x1,
                const uint8_t *cov )
{
    CLIP bare;
    uint8_t *dst;
    int count, index, level, alpha = paint->alpha, red, green, blue, grey;

    if ( paint->none || alpha == 0 || ypos < clip->y0 || ypos >= clip->y1 ) {
        return;
    }
    if ( x0 < clip->x0 ) {
        if ( cov ) {
            cov += clip->x0 - x0;
        }
        x0 = clip->x0;
    }
    if ( x1 > clip->x1 ) {
        x1 = clip->x1;
    }
    count = x1 - x0;
    if ( count <= 0 ) {
        return;
    }
    if ( clip->mask || paint->row ) {
        work_need( (unsigned int)count );
    }
    if ( clip->mask ) {
        if ( cov ) {
            mem_cpy( work_cov, cov, (uint32_t)count );
        } else {
            mem_set( work_cov, 255, (uint32_t)count );
        }
        mask_row( clip->mask, ypos, x0, x1, work_cov );
        cov = work_cov;
    }
    if ( paint->row ) {
        /* a color for each pixel */
        paint->row( paint, ypos, x0, count, work_bgr );
        if ( alpha != 255 ) {
            if ( cov != work_cov ) {
                if ( cov ) {
                    mem_cpy( work_cov, cov, (uint32_t)count );
                } else {
                    mem_set( work_cov, 255, (uint32_t)count );
                }
                cov = work_cov;
            }
            for ( index = 0; index < count; index++ ) {
                work_cov[index] = (uint8_t)DIV255R( work_cov[index] * alpha );
            }
        }
        /* the mask has been applied: paint_pixels gets a clip without one */
        bare = *clip;
        bare.mask = NULL;
        paint_pixels( cv, &bare, ypos, x0, count, work_bgr, cov, paint->blend );
        return;
    }

    red = (int)((paint->rgb >> 16) & 0xFF);
    green = (int)((paint->rgb >> 8) & 0xFF);
    blue = (int)(paint->rgb & 0xFF);
    dst = cv->pix + (uint32_t)ypos * cv->stride + (uint32_t)x0 * (uint32_t)cv->bpp;
    if ( cv->bpp == 1 ) {
        grey = (red * 77 + green * 150 + blue * 29) >> 8;
        if ( cov == NULL && alpha == 255 && paint->blend == BM_NORMAL ) {
            mem_set( dst, grey, (uint32_t)count );
            return;
        }
        for ( index = 0; index < count; index++, dst++ ) {
            level = cov ? cov[index] : 255;
            if ( level == 0 ) {
                continue;
            }
            if ( alpha != 255 ) {
                level = DIV255R( level * alpha );
            }
            if ( paint->blend ) {
                red = blend_chan( paint->blend, dst[0], grey );
                dst[0] = (uint8_t)(dst[0] + (((red - dst[0]) * level + 128) >> 8));
            } else if ( level == 255 ) {
                dst[0] = (uint8_t)grey;
            } else {
                dst[0] = (uint8_t)(dst[0] + (((grey - dst[0]) * level + 128) >> 8));
            }
        }
        return;
    }
    if ( alpha == 255 && paint->blend == BM_NORMAL ) {
        /* opaque and normal, as nearly every fill and stroke is: the loop
           below without the tests that cannot change along the row */
        if ( cov == NULL ) {
            for ( index = 0; index < count; index++, dst += 3 ) {
                dst[0] = (uint8_t)blue;
                dst[1] = (uint8_t)green;
                dst[2] = (uint8_t)red;
            }
            return;
        }
        for ( index = 0; index < count; index++, dst += 3 ) {
            level = cov[index];
            if ( level == 255 ) {
                dst[0] = (uint8_t)blue;
                dst[1] = (uint8_t)green;
                dst[2] = (uint8_t)red;
            } else if ( level != 0 ) {
                dst[0] = (uint8_t)(dst[0] + (((blue - dst[0]) * level + 128) >> 8));
                dst[1] = (uint8_t)(dst[1] + (((green - dst[1]) * level + 128) >> 8));
                dst[2] = (uint8_t)(dst[2] + (((red - dst[2]) * level + 128) >> 8));
            }
        }
        return;
    }
    for ( index = 0; index < count; index++, dst += 3 ) {
        level = cov ? cov[index] : 255;
        if ( level == 0 ) {
            continue;
        }
        if ( alpha != 255 ) {
            level = DIV255R( level * alpha );
        }
        if ( paint->blend ) {
            dst[0] = (uint8_t)(dst[0] + (((blend_chan( paint->blend, dst[0], blue ) - dst[0]) * level + 128) >> 8));
            dst[1] = (uint8_t)(dst[1] + (((blend_chan( paint->blend, dst[1], green ) - dst[1]) * level + 128) >> 8));
            dst[2] = (uint8_t)(dst[2] + (((blend_chan( paint->blend, dst[2], red ) - dst[2]) * level + 128) >> 8));
        } else if ( level == 255 ) {
            dst[0] = (uint8_t)blue;
            dst[1] = (uint8_t)green;
            dst[2] = (uint8_t)red;
        } else {
            dst[0] = (uint8_t)(dst[0] + (((blue - dst[0]) * level + 128) >> 8));
            dst[1] = (uint8_t)(dst[1] + (((green - dst[1]) * level + 128) >> 8));
            dst[2] = (uint8_t)(dst[2] + (((red - dst[2]) * level + 128) >> 8));
        }
    }
}

void paint_rect( CANVAS *cv, const CLIP *clip, const PAINT *paint, int x0, int y0, int x1, int y1 )
{
    int ypos;

    if ( y0 < clip->y0 ) {
        y0 = clip->y0;
    }
    if ( y1 > clip->y1 ) {
        y1 = clip->y1;
    }
    for ( ypos = y0; ypos < y1; ypos++ ) {
        paint_row( cv, clip, paint, ypos, x0, x1, NULL );
    }
}

typedef struct {
    CANVAS      *cv;
    const CLIP  *clip;
    const PAINT *paint;
} FILLCTX;

static void fill_row( void *ctx, int ypos, int x0, int x1, const uint8_t *cov )
{
    FILLCTX *fill = (FILLCTX *)ctx;

    paint_row( fill->cv, fill->clip, fill->paint, ypos, x0, x1, cov );
}

void ras_fill( CANVAS *cv, const CLIP *clip, int evenodd, const PAINT *paint )
{
    FILLCTX fill;

    fill.cv = cv;
    fill.clip = clip;
    fill.paint = paint;
    if ( !paint->none && paint->alpha ) {
        ras_scan( clip->x0, clip->y0, clip->x1, clip->y1, evenodd, fill_row, &fill );
    }
}

/* ------------------------------------------------------------------ */
/* masks                                                               */
/* ------------------------------------------------------------------ */

/*
 * A MASK is the coverage of a clipping path over its bounding box, a
 * row at a time, as runs: a count (1 to 255) and a level.  A row's
 * runs stop where the rest is zero.  A rectangle is three runs a row;
 * a circle a dozen.
 */
struct MASK {
    int           x0, y0, x1, y1;
    unsigned int *rows;             /* where each row's runs start; one extra */
    uint8_t      *runs;
    unsigned int  used, cap;
    int           next_row;         /* the row to be written next */
    int           refs;
    const CLIP   *under;            /* while it is being made */
};

static void mask_put( MASK *mask, int count, int level )
{
    uint8_t *grown;

    while ( count > 0 ) {
        if ( mask->used + 2 > mask->cap ) {
            grown = (uint8_t *)pool_big( doc.page_pool, mask->cap * 2 );
            mem_cpy( grown, mask->runs, mask->used );
            pool_unbig( mask->runs );
            mask->runs = grown;
            mask->cap *= 2;
        }
        mask->runs[mask->used++] = (uint8_t)(count > 255 ? 255 : count);
        mask->runs[mask->used++] = (uint8_t)level;
        count -= 255;
    }
}

static void mask_build_row( void *ctx, int ypos, int x0, int x1, const uint8_t *cov )
{
    MASK *mask = (MASK *)ctx;
    int index, start, count = x1 - x0;

    while ( mask->next_row <= ypos ) {
        mask->rows[mask->next_row++ - mask->y0] = mask->used;
    }
    if ( mask->under->mask ) {
        work_need( (unsigned int)count );
        mem_cpy( work_cov, cov, (uint32_t)count );
        mask_row( mask->under->mask, ypos, x0, x1, work_cov );
        cov = work_cov;
    }
    mask_put( mask, x0 - mask->x0, 0 );
    for ( start = 0; start < count; start = index ) {
        for ( index = start + 1; index < count && cov[index] == cov[start]; index++ ) {
        }
        if ( index == count && cov[start] == 0 ) {
            break;
        }
        mask_put( mask, index - start, cov[start] );
    }
}

MASK *mask_make( const CLIP *clip, int evenodd )
{
    MASK *mask;
    int x0 = clip->x0, y0 = clip->y0, x1 = clip->x1, y1 = clip->y1, height;

    if ( edge_count ) {
        if ( y0 < (box_top >> 2) ) {
            y0 = (int)(box_top >> 2);
        }
        if ( y1 > ((box_bot + 3) >> 2) ) {
            y1 = (int)((box_bot + 3) >> 2);
        }
        if ( x0 < FX_FLOOR( box_left ) ) {
            x0 = (int)FX_FLOOR( box_left );
        }
        if ( x1 > FX_FLOOR( box_right ) + 1 ) {
            x1 = (int)FX_FLOOR( box_right ) + 1;
        }
    }
    if ( edge_count == 0 || x0 >= x1 || y0 >= y1 ) {
        x1 = x0;                    /* nothing is inside it */
        y1 = y0;
    }
    height = y1 - y0;
    mask = (MASK *)pool_big( doc.page_pool, sizeof( MASK ) + ((unsigned int)height + 2) * sizeof( unsigned int ) );
    mask->x0 = x0;
    mask->y0 = y0;
    mask->x1 = x1;
    mask->y1 = y1;
    mask->rows = (unsigned int *)(mask + 1);
    mask->cap = 1024;
    mask->runs = (uint8_t *)pool_big( doc.page_pool, mask->cap );
    mask->next_row = y0;
    mask->under = clip;
    if ( height > 0 ) {
        ras_scan( x0, y0, x1, y1, evenodd, mask_build_row, mask );
    }
    while ( mask->next_row <= y1 ) {
        mask->rows[mask->next_row++ - y0] = mask->used;
    }
    mask->under = NULL;
    mask->refs = 1;
    return mask;
}

MASK *mask_keep( MASK *mask )
{
    if ( mask ) {
        mask->refs++;
    }
    return mask;
}

void mask_drop( MASK *mask )
{
    if ( mask && --mask->refs == 0 ) {
        pool_unbig( mask->runs );
        pool_unbig( mask );
    }
}

void mask_box( const MASK *mask, int *x0, int *y0, int *x1, int *y1 )
{
    *x0 = mask->x0;
    *y0 = mask->y0;
    *x1 = mask->x1;
    *y1 = mask->y1;
}

void mask_row( const MASK *mask, int ypos, int x0, int x1, uint8_t *cov )
{
    const uint8_t *run, *end;
    int at, stop, from, upto, level;

    if ( ypos < mask->y0 || ypos >= mask->y1 || x1 <= mask->x0 || x0 >= mask->x1 ) {
        mem_set( cov, 0, (uint32_t)(x1 - x0) );
        return;
    }
    run = mask->runs + mask->rows[ypos - mask->y0];
    end = mask->runs + mask->rows[ypos - mask->y0 + 1];
    at = mask->x0;
    if ( x0 < at ) {
        mem_set( cov, 0, (uint32_t)(at - x0) );
    }
    for ( ; run < end && at < x1; run += 2 ) {
        level = run[1];
        stop = at + run[0];
        from = at < x0 ? x0 : at;
        upto = stop > x1 ? x1 : stop;
        if ( from < upto && level != 255 ) {
            if ( level == 0 ) {
                mem_set( cov + (from - x0), 0, (uint32_t)(upto - from) );
            } else {
                for ( ; from < upto; from++ ) {
                    cov[from - x0] = (uint8_t)DIV255R( cov[from - x0] * level );
                }
            }
        }
        at = stop;
    }
    if ( at < x1 ) {
        from = at < x0 ? x0 : at;
        mem_set( cov + (from - x0), 0, (uint32_t)(x1 - from) );
    }
}
