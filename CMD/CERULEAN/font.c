/*
 * FONT.C - fonts found, measured and drawn (FONT.H).
 *
 * A TRUETYPE FILE is read whole into memory the first time a font of
 * it is wanted, and only these of its tables are used: head, hhea,
 * maxp, loca, glyf, hmtx, cmap, and (to learn its family when it is
 * first found) name and OS/2.  Its instructions are not run: an
 * outline is scaled, and filled with eight scans to the pixel row.
 * A file with CFF outlines (most .OTF) has no glyf table and is not a
 * font here.
 *
 * NOTHING IN A FILE IS BELIEVED.  Every read of its bytes goes through
 * rd16 and rd32, which answer 0 for a place outside the file, and
 * every count taken from it is held to what the arrays here have room
 * for: a damaged font draws wrong or not at all, and does nothing
 * else.
 *
 * SHAPES are kept, one block of coverage a character, for as long as
 * there is memory (font_reclaim).  A shape there is no memory for is
 * not drawn; its width is still right.
 */
#include "font.h"
#include "sys.h"
#include "disp.h"

/* PMWRITE\PDF\SFONT.C, which is compiled into Cerulean as it stands */
extern void (*sfont_sink)( void *ctx, int move, int32_t ux, int32_t uy );
extern void  *sfont_sink_ctx;
int   sfont_outline( uint16_t uni, int flags, int advance, int32_t *pen );
int   sfont_width( uint16_t uni, int flags );

#define FF_FIXED        0x01    /* SFONT.C's flags (PDF\GFX.H) */
#define FF_SERIF        0x02
#define FF_ITALIC       0x08
#define FF_BOLD         0x10
#define FF_MORE         0x40

/* SFONT.C sends a path here when nobody has set its sink; Cerulean
   always sets it */
void gl_move( int32_t ux, int32_t uy )
{
    (void)ux;
    (void)uy;
}

void gl_line( int32_t ux, int32_t uy )
{
    (void)ux;
    (void)uy;
}

#define FAMILY_LEN      48
#define FILE_MOST       (8UL << 20)     /* a font file bigger than this is not read */
#define FILES_MAX       500
#define POINTS_MAX      2000            /* in one simple glyph */
#define CONTOURS_MAX    256
#define EDGES_MAX       6000
#define FONTS_MOST      400             /* FONTs at once: a face at a size and a style */
#define CROSS_MAX       96
#define GLYPH_HASH      128
#define SHAPE_MAX       400             /* pixels a side: bigger type is not kept, or drawn */
#define TYPE_MOST        300

enum { BI_NONE, BI_SERIF, BI_SANS, BI_MONO };

typedef struct FACE {
    struct FACE *next;
    char         family[FAMILY_LEN];    /* lower case */
    uint8_t      bold, italic;          /* what the file is */
    uint8_t      builtin;               /* BI_* */
    uint8_t      broken;                /* a file that turned out not to be a font */
    void        *owner;                 /* font_add's; NULL for the machine's */
    char        *path;                  /* NULL for bytes that were given */
    uint8_t     *data;                  /* NULL until it is wanted */
    uint32_t     len;
    /* where its tables are, once it has been opened */
    uint32_t     glyf, glyf_len, loca, loca_len, hmtx, hmtx_len, cmap, cmap_len;
    uint16_t     units, glyphs, hmetrics, cmap_format;
    uint8_t      long_loca, opened;
    int16_t      ascent, descent, gap;  /* font units */
} FACE;

typedef struct GLYPH {
    struct GLYPH *next;
    uint32_t      code;
    int16_t       advance;
    int16_t       left, top;            /* of the shape, from the pen and the baseline */
    uint16_t      width, height;
    uint8_t       made;                 /* the shape was asked for: "cover" is it, or there is none */
    uint8_t      *cover;
} GLYPH;

struct FONT {
    FONT    *next;
    FACE    *face;
    FACE    *standin;                   /* the built-in face that draws what "face" has not got */
    uint16_t size;
    uint8_t  bold, italic;              /* to be made: the face is not */
    int16_t  ascent, descent, gap;
    int16_t  ascii[128];                /* advances; -1 not asked yet */
    GLYPH   *glyphs[GLYPH_HASH];
};

static FACE *faces;
static FONT *fonts;
static FACE  builtin[3];                /* serif, sans, mono */
static int   scanned;

/* the last few answers of font_get: a page asks for the same handful
   over and over */
#define RECENT_MAX      16
static struct {
    void       *owner;
    const char *families;
    FIX         size;
    int         weight, italic;
    FONT       *font;
} recent[RECENT_MAX];
static unsigned int recent_next;

/* ------------------------------------------------------------------ */
/* reading a file's bytes                                              */
/* ------------------------------------------------------------------ */
static uint32_t rd16( const FACE *face, uint32_t at )
{
    if ( face->len < 2 || at > face->len - 2 ) {
        return 0;
    }
    return ((uint32_t)face->data[at] << 8) | face->data[at + 1];
}

static int32_t rd16s( const FACE *face, uint32_t at )
{
    return (int16_t)rd16( face, at );
}

static uint32_t rd32( const FACE *face, uint32_t at )
{
    if ( face->len < 4 || at > face->len - 4 ) {
        return 0;
    }
    return ((uint32_t)face->data[at] << 24) | ((uint32_t)face->data[at + 1] << 16) |
           ((uint32_t)face->data[at + 2] << 8) | face->data[at + 3];
}

/* a table by its four letters: 1, where it is and how long.  One that
   reaches past the end of the file is not there. */
static int table_find( const FACE *face, const char *tag, uint32_t *at, uint32_t *len )
{
    uint32_t count = rd16( face, 4 ), index, entry;

    for ( index = 0; index < count && index < 200; index++ ) {
        entry = 12 + index * 16;
        if ( entry + 16 > face->len ) {
            break;
        }
        if ( mem_cmp( face->data + entry, tag, 4 ) == 0 ) {
            *at = rd32( face, entry + 8 );
            *len = rd32( face, entry + 12 );
            return *at <= face->len && *len <= face->len - *at;
        }
    }
    return 0;
}

/* the tables a face is drawn from found and checked: 0 for bytes that
   are not a TrueType font with outlines */
static int face_open( FACE *face )
{
    uint32_t head, head_len, hhea, hhea_len, maxp, maxp_len, cmap, cmap_len;
    uint32_t count, index, best = 0, best_rank = 0;

    if ( face->opened ) {
        return !face->broken;
    }
    face->opened = 1;
    face->broken = 1;
    if ( face->len < 12 || (rd32( face, 0 ) != 0x00010000UL && rd32( face, 0 ) != 0x74727565UL) ) {
        return 0;
    }
    if ( !table_find( face, "head", &head, &head_len ) || head_len < 54 ||
         !table_find( face, "hhea", &hhea, &hhea_len ) || hhea_len < 36 ||
         !table_find( face, "maxp", &maxp, &maxp_len ) || maxp_len < 6 ||
         !table_find( face, "loca", &face->loca, &face->loca_len ) ||
         !table_find( face, "glyf", &face->glyf, &face->glyf_len ) ||
         !table_find( face, "hmtx", &face->hmtx, &face->hmtx_len ) ||
         !table_find( face, "cmap", &cmap, &cmap_len ) || cmap_len < 4 ) {
        return 0;
    }
    face->units = (uint16_t)rd16( face, head + 18 );
    face->long_loca = (uint8_t)(rd16( face, head + 50 ) != 0);
    face->ascent = (int16_t)rd16s( face, hhea + 4 );
    face->descent = (int16_t)-rd16s( face, hhea + 6 );
    face->gap = (int16_t)rd16s( face, hhea + 8 );
    face->hmetrics = (uint16_t)rd16( face, hhea + 34 );
    face->glyphs = (uint16_t)rd16( face, maxp + 4 );
    if ( face->units < 16 || face->units > 16384 || face->glyphs == 0 || face->hmetrics == 0 ) {
        return 0;
    }
    if ( face->ascent <= 0 || face->descent < 0 ) {
        face->ascent = (int16_t)(face->units * 4 / 5);
        face->descent = (int16_t)(face->units / 5);
    }
    if ( face->gap < 0 ) {
        face->gap = 0;
    }

    /* the character map: Unicode, the fullest there is */
    count = rd16( face, cmap + 2 );
    for ( index = 0; index < count && index < 64; index++ ) {
        uint32_t entry = cmap + 4 + index * 8;
        uint32_t platform = rd16( face, entry ), encoding = rd16( face, entry + 2 );
        uint32_t offset = rd32( face, entry + 4 ), format, rank = 0;

        if ( entry + 8 > cmap + cmap_len || offset >= cmap_len ) {
            continue;
        }
        format = rd16( face, cmap + offset );
        if ( format == 12 && ((platform == 3 && encoding == 10) || platform == 0) ) {
            rank = 4;
        } else if ( format == 4 && platform == 3 && encoding == 1 ) {
            rank = 3;
        } else if ( format == 4 && platform == 0 ) {
            rank = 2;
        } else if ( format == 4 && platform == 3 && encoding == 0 ) {
            rank = 1;           /* a symbol font: its pictures are at F000h on */
        }
        if ( rank > best_rank ) {
            best_rank = rank;
            best = offset;
            face->cmap_format = (uint16_t)format;
        }
    }
    if ( best_rank == 0 ) {
        return 0;
    }
    face->cmap = cmap + best;
    face->cmap_len = cmap_len - best;
    face->broken = 0;
    return 1;
}

/* a file's bytes in memory: 1 when the face can be drawn from */
static int face_ready( FACE *face )
{
    uint32_t     handle, size;
    unsigned int done;
    uint8_t     *data;

    if ( face->builtin != BI_NONE ) {
        return 1;
    }
    if ( face->broken ) {
        return 0;
    }
    if ( face->data != NULL ) {
        return face_open( face );
    }
    if ( face->path == NULL || sys_open_read( face->path, &handle ) != 0 ) {
        face->broken = 1;
        return 0;
    }
    data = NULL;
    if ( sys_file_size( handle, &size ) == 0 && size >= 12 && size <= FILE_MOST ) {
        data = (uint8_t *)try_alloc( size );
        if ( data != NULL && (sys_read( handle, data, size, &done ) != 0 || done != size) ) {
            xfree( data );
            data = NULL;
        }
    }
    sys_close( handle );
    if ( data == NULL ) {
        return 0;               /* no memory now is not a broken file: it is tried again */
    }
    face->data = data;
    face->len = size;
    return face_open( face );
}

/* the glyph a character is in the file; 0 when it has none */
static uint32_t glyph_index( const FACE *face, uint32_t code )
{
    uint32_t base = face->cmap, low, high, mid;

    if ( face->cmap_format == 12 ) {
        uint32_t groups = rd32( face, base + 12 );

        if ( groups > (face->cmap_len - MIN( face->cmap_len, 16 )) / 12 ) {
            groups = (face->cmap_len - MIN( face->cmap_len, 16 )) / 12;
        }
        low = 0;
        high = groups;
        while ( low < high ) {
            uint32_t entry;

            mid = (low + high) / 2;
            entry = base + 16 + mid * 12;
            if ( code > rd32( face, entry + 4 ) ) {
                low = mid + 1;
            } else if ( code < rd32( face, entry ) ) {
                high = mid;
            } else {
                return rd32( face, entry + 8 ) + (code - rd32( face, entry ));
            }
        }
        return 0;
    }
    if ( code > 0xFFFF ) {
        return 0;
    } else {
        uint32_t seg2 = rd16( face, base + 6 ) & ~1UL, ends = base + 14, starts, deltas, offsets;
        uint32_t start, range, glyph;

        if ( seg2 == 0 || seg2 > face->cmap_len / 4 ) {
            return 0;
        }
        starts = ends + seg2 + 2;
        deltas = starts + seg2;
        offsets = deltas + seg2;
        low = 0;
        high = seg2 / 2;
        while ( low < high ) {          /* the first segment that ends at or after the code */
            mid = (low + high) / 2;
            if ( rd16( face, ends + mid * 2 ) < code ) {
                low = mid + 1;
            } else {
                high = mid;
            }
        }
        if ( low >= seg2 / 2 ) {
            return 0;
        }
        start = rd16( face, starts + low * 2 );
        if ( start > code ) {
            return 0;
        }
        range = rd16( face, offsets + low * 2 );
        if ( range == 0 ) {
            return (code + rd16( face, deltas + low * 2 )) & 0xFFFF;
        }
        glyph = rd16( face, offsets + low * 2 + range + (code - start) * 2 );
        return glyph == 0 ? 0 : (glyph + rd16( face, deltas + low * 2 )) & 0xFFFF;
    }
}

static uint32_t glyph_advance( const FACE *face, uint32_t glyph )
{
    if ( glyph >= face->hmetrics ) {
        glyph = face->hmetrics - 1U;
    }
    return glyph * 4 + 2 <= face->hmtx_len ? rd16( face, face->hmtx + glyph * 4 ) : 0;
}

/* ------------------------------------------------------------------ */
/* filling an outline                                                  */
/*                                                                     */
/* Places are pixels times 256, with y downward and the baseline at 0. */
/* ------------------------------------------------------------------ */
typedef struct {
    int32_t x0, y0, x1, y1;     /* y0 < y1 */
    int8_t  turn;               /* +1 drawn downward, -1 upward */
} EDGE;

static EDGE         edges[EDGES_MAX];
static unsigned int nedges;

static void edge_add( int32_t x0, int32_t y0, int32_t x1, int32_t y1 )
{
    EDGE *edge;

    if ( y0 == y1 || nedges >= EDGES_MAX ) {
        return;
    }
    edge = &edges[nedges++];
    if ( y0 < y1 ) {
        edge->x0 = x0;
        edge->y0 = y0;
        edge->x1 = x1;
        edge->y1 = y1;
        edge->turn = 1;
    } else {
        edge->x0 = x1;
        edge->y0 = y1;
        edge->x1 = x0;
        edge->y1 = y0;
        edge->turn = -1;
    }
}

/* a curve with one control point, as so many lines */
static void curve_add( int32_t x0, int32_t y0, int32_t cx, int32_t cy, int32_t x1, int32_t y1, int steps )
{
    int32_t px = x0, py = y0, nx, ny;
    int     step;

    for ( step = 1; step <= steps; step++ ) {
        /* the three weights add up to 256 exactly, or the curve would
           be pulled toward the corner of the page */
        int32_t along = step * 256 / steps, rest = 256 - along;
        int32_t from = rest * rest / 256, to = along * along / 256, pull = 256 - from - to;

        nx = (from * x0 + pull * cx + to * x1) / 256;
        ny = (from * y0 + pull * cy + to * y1) / 256;
        if ( step == steps ) {
            nx = x1;
            ny = y1;
        }
        edge_add( px, py, nx, ny );
        px = nx;
        py = ny;
    }
}

/* The edges gathered, filled: a block of coverage, one byte a pixel,
   from try_alloc (NULL if there is nothing to fill, it is too big, or
   there is no memory), and where its top left is. */
static uint8_t *edges_fill( int *left, int *top, unsigned int *width, unsigned int *height )
{
    static uint16_t row[SHAPE_MAX + 2];
    static struct {
        int32_t x;
        int8_t  turn;
    } cross[CROSS_MAX];
    int32_t      min_x, max_x, min_y, max_y;
    unsigned int index, wide, high, line, scan, ncross, at;
    uint8_t     *cover;

    if ( nedges == 0 ) {
        return NULL;
    }
    min_x = max_x = edges[0].x0;
    min_y = edges[0].y0;
    max_y = edges[0].y1;
    for ( index = 0; index < nedges; index++ ) {
        min_x = MIN( min_x, MIN( edges[index].x0, edges[index].x1 ) );
        max_x = MAX( max_x, MAX( edges[index].x0, edges[index].x1 ) );
        min_y = MIN( min_y, edges[index].y0 );
        max_y = MAX( max_y, edges[index].y1 );
    }
    min_x >>= 8;
    min_y >>= 8;
    max_x = (max_x + 255) >> 8;
    max_y = (max_y + 255) >> 8;
    if ( max_x - min_x < 1 || max_y - min_y < 1 || max_x - min_x > SHAPE_MAX || max_y - min_y > SHAPE_MAX ) {
        return NULL;
    }
    wide = (unsigned int)(max_x - min_x);
    high = (unsigned int)(max_y - min_y);
    cover = (uint8_t *)try_alloc( wide * high );
    if ( cover == NULL ) {
        return NULL;
    }
    for ( line = 0; line < high; line++ ) {
        mem_set( row, 0, (wide + 1) * sizeof( row[0] ) );
        for ( scan = 0; scan < 8; scan++ ) {
            int32_t ypos = ((min_y + (int32_t)line) << 8) + (int32_t)scan * 32 + 16;
            int     winding = 0;
            int32_t from = 0;

            ncross = 0;
            for ( index = 0; index < nedges && ncross < CROSS_MAX; index++ ) {
                const EDGE *edge = &edges[index];
                int32_t     xpos;

                if ( ypos < edge->y0 || ypos >= edge->y1 ) {
                    continue;
                }
                xpos = edge->x0 + muldiv( edge->x1 - edge->x0, ypos - edge->y0, edge->y1 - edge->y0 ) -
                       (min_x << 8);
                /* kept in order as they are found: there are few */
                for ( at = ncross; at > 0 && cross[at - 1].x > xpos; at-- ) {
                    cross[at] = cross[at - 1];
                }
                cross[at].x = xpos;
                cross[at].turn = edge->turn;
                ncross++;
            }
            for ( index = 0; index < ncross; index++ ) {
                if ( winding != 0 ) {
                    int32_t  to = cross[index].x;
                    uint32_t first, last;

                    from = from < 0 ? 0 : from;
                    to = to > (int32_t)(wide << 8) ? (int32_t)(wide << 8) : to;
                    if ( to > from ) {
                        first = (uint32_t)from >> 8;
                        last = (uint32_t)to >> 8;
                        if ( first == last ) {
                            row[first] = (uint16_t)(row[first] + ((to - from) >> 3));
                        } else {
                            row[first] = (uint16_t)(row[first] + ((256 - (from & 255)) >> 3));
                            for ( at = first + 1; at < last; at++ ) {
                                row[at] = (uint16_t)(row[at] + 32);
                            }
                            row[last] = (uint16_t)(row[last] + ((to & 255) >> 3));
                        }
                    }
                }
                winding += cross[index].turn;
                from = cross[index].x;
            }
        }
        for ( at = 0; at < wide; at++ ) {
            cover[line * wide + at] = (uint8_t)(row[at] > 255 ? 255 : row[at]);
        }
    }
    *left = (int)min_x;
    *top = (int)min_y;
    *width = wide;
    *height = high;
    return cover;
}

/* ------------------------------------------------------------------ */
/* a TrueType outline                                                  */
/* ------------------------------------------------------------------ */
static uint8_t  pt_flag[POINTS_MAX];
static int16_t  pt_x[POINTS_MAX], pt_y[POINTS_MAX];
static uint16_t contour_end[CONTOURS_MAX];

/* how a glyph's own units become places: a component's placing in its
   parent (2.14), then the type size, then the slope of a made italic */
typedef struct {
    int32_t xx, xy, yx, yy;     /* 2.14 */
    int32_t dx, dy;             /* font units */
    int32_t scale;              /* pixels * 256 to the font unit, 16.16 */
    int     slope;              /* a made italic */
    int     steps;              /* lines to a curve */
} PLACING;

static void place( const PLACING *pl, int32_t gx, int32_t gy, int32_t *px, int32_t *py )
{
    int32_t ux = (gx * pl->xx + gy * pl->yx) / 16384 + pl->dx;
    int32_t uy = (gx * pl->xy + gy * pl->yy) / 16384 + pl->dy;

    *py = -fix_mul( uy, pl->scale );
    *px = fix_mul( ux, pl->scale );
    if ( pl->slope ) {
        *px -= *py / 5;
    }
}

/* A GLYPH MADE OF GLYPHS MADE OF GLYPHS is held to PARTS_MOST parts in
   all, however they are nested: the real ones have two or three. */
#define PARTS_MOST      64
static unsigned int parts_left;

static void outline_add( const FACE *face, uint32_t glyph, const PLACING *pl, int depth );

/* the points of one simple glyph, which starts at "at" and may not
   reach "end" */
static void simple_add( const FACE *face, uint32_t at, uint32_t end, int contours, const PLACING *pl )
{
    unsigned int npoints, index, first, last;
    uint32_t     pos;
    int32_t      value;
    int          contour;

    if ( contours > CONTOURS_MAX ) {
        return;
    }
    for ( contour = 0; contour < contours; contour++ ) {
        contour_end[contour] = (uint16_t)rd16( face, at + 10 + contour * 2 );
    }
    npoints = contour_end[contours - 1] + 1U;
    if ( npoints > POINTS_MAX ) {
        return;
    }
    pos = at + 10 + contours * 2;
    pos += 2 + rd16( face, pos );               /* the instructions: not run */

    for ( index = 0; index < npoints && pos < end; ) {
        uint8_t  flag = face->data[pos++];
        unsigned int repeat = (flag & 8) && pos < end ? face->data[pos++] : 0;

        pt_flag[index++] = flag;
        while ( repeat-- > 0 && index < npoints ) {
            pt_flag[index++] = flag;
        }
    }
    if ( index < npoints ) {
        return;
    }
    value = 0;
    for ( index = 0; index < npoints; index++ ) {
        if ( pt_flag[index] & 2 ) {
            if ( pos >= end ) {
                return;
            }
            value += (pt_flag[index] & 16) ? face->data[pos] : -(int32_t)face->data[pos];
            pos++;
        } else if ( !(pt_flag[index] & 16) ) {
            if ( pos + 2 > end ) {
                return;
            }
            value += rd16s( face, pos );
            pos += 2;
        }
        pt_x[index] = (int16_t)value;
    }
    value = 0;
    for ( index = 0; index < npoints; index++ ) {
        if ( pt_flag[index] & 4 ) {
            if ( pos >= end ) {
                return;
            }
            value += (pt_flag[index] & 32) ? face->data[pos] : -(int32_t)face->data[pos];
            pos++;
        } else if ( !(pt_flag[index] & 32) ) {
            if ( pos + 2 > end ) {
                return;
            }
            value += rd16s( face, pos );
            pos += 2;
        }
        pt_y[index] = (int16_t)value;
    }

    /* each contour: points on the curve with lines between, and points
       off it that pull a curve between their neighbors - two of those
       in a row have a point on the curve half way between them */
    first = 0;
    for ( contour = 0; contour < contours; contour++ ) {
        int32_t      start_x, start_y, pen_x, pen_y, ctl_x = 0, ctl_y = 0, here_x, here_y;
        int          have_ctl = 0;
        unsigned int count, step, begin;

        last = contour_end[contour];
        if ( last < first || last >= npoints ) {
            return;
        }
        count = last - first + 1;
        if ( count < 2 ) {
            first = last + 1;
            continue;
        }
        /* start on a point of the curve; make one if there is none */
        begin = first;
        while ( begin <= last && !(pt_flag[begin] & 1) ) {
            begin++;
        }
        if ( begin > last ) {
            int32_t ax, ay, bx, by;

            place( pl, pt_x[first], pt_y[first], &ax, &ay );
            place( pl, pt_x[last], pt_y[last], &bx, &by );
            start_x = (ax + bx) / 2;
            start_y = (ay + by) / 2;
            begin = last;       /* the walk below starts after it: at "first" */
        } else {
            place( pl, pt_x[begin], pt_y[begin], &start_x, &start_y );
        }
        pen_x = start_x;
        pen_y = start_y;
        for ( step = 1; step <= count; step++ ) {
            unsigned int point = first + (begin - first + step) % count;

            if ( step == count && (pt_flag[point] & 1) ) {
                break;          /* back at the start, which was on the curve */
            }
            place( pl, pt_x[point], pt_y[point], &here_x, &here_y );
            if ( pt_flag[point] & 1 ) {
                if ( have_ctl ) {
                    curve_add( pen_x, pen_y, ctl_x, ctl_y, here_x, here_y, pl->steps );
                } else {
                    edge_add( pen_x, pen_y, here_x, here_y );
                }
                pen_x = here_x;
                pen_y = here_y;
                have_ctl = 0;
            } else {
                if ( have_ctl ) {
                    int32_t mid_x = (ctl_x + here_x) / 2, mid_y = (ctl_y + here_y) / 2;

                    curve_add( pen_x, pen_y, ctl_x, ctl_y, mid_x, mid_y, pl->steps );
                    pen_x = mid_x;
                    pen_y = mid_y;
                }
                ctl_x = here_x;
                ctl_y = here_y;
                have_ctl = 1;
            }
        }
        if ( have_ctl ) {
            curve_add( pen_x, pen_y, ctl_x, ctl_y, start_x, start_y, pl->steps );
        } else {
            edge_add( pen_x, pen_y, start_x, start_y );
        }
        first = last + 1;
    }
}

/* a glyph's edges, through "pl"; one made of other glyphs brings
   those in */
static void outline_add( const FACE *face, uint32_t glyph, const PLACING *pl, int depth )
{
    uint32_t at, end, pos;
    int      contours, parts = 0;

    if ( nedges >= EDGES_MAX ) {
        return;                 /* there is no room for what it would add */
    }

    if ( glyph >= face->glyphs || depth > 4 ) {
        return;
    }
    if ( face->long_loca ) {
        if ( glyph * 4 + 8 > face->loca_len ) {
            return;
        }
        at = rd32( face, face->loca + glyph * 4 );
        end = rd32( face, face->loca + glyph * 4 + 4 );
    } else {
        if ( glyph * 2 + 4 > face->loca_len ) {
            return;
        }
        at = rd16( face, face->loca + glyph * 2 ) * 2;
        end = rd16( face, face->loca + glyph * 2 + 2 ) * 2;
    }
    if ( end <= at || end > face->glyf_len || end - at < 10 ) {
        return;                 /* a space, or a file that is wrong */
    }
    at += face->glyf;
    end += face->glyf;
    contours = (int)rd16s( face, at );
    if ( contours > 0 ) {
        simple_add( face, at, end, contours, pl );
        return;
    }
    if ( contours == 0 ) {
        return;
    }
    pos = at + 10;
    for ( ;; ) {
        uint32_t flags, part;
        int32_t  arg1, arg2;
        PLACING  inner = *pl;
        int32_t  xx = 16384, xy = 0, yx = 0, yy = 16384;

        if ( pos + 4 > end || ++parts > 32 || parts_left == 0 ) {
            return;
        }
        parts_left--;
        flags = rd16( face, pos );
        part = rd16( face, pos + 2 );
        pos += 4;
        if ( flags & 1 ) {
            arg1 = rd16s( face, pos );
            arg2 = rd16s( face, pos + 2 );
            pos += 4;
        } else {
            arg1 = (int8_t)face->data[pos < face->len ? pos : 0];
            arg2 = (int8_t)face->data[pos + 1 < face->len ? pos + 1 : 0];
            pos += 2;
        }
        if ( flags & 0x08 ) {
            xx = yy = rd16s( face, pos );
            pos += 2;
        } else if ( flags & 0x40 ) {
            xx = rd16s( face, pos );
            yy = rd16s( face, pos + 2 );
            pos += 4;
        } else if ( flags & 0x80 ) {
            xx = rd16s( face, pos );
            xy = rd16s( face, pos + 2 );
            yx = rd16s( face, pos + 4 );
            yy = rd16s( face, pos + 6 );
            pos += 8;
        }
        if ( pos > end ) {
            return;
        }
        if ( !(flags & 2) ) {
            arg1 = arg2 = 0;    /* placed by matching points: not done, it goes where it is */
        }
        /* the part's placing, then its parent's */
        inner.xx = (xx * pl->xx + xy * pl->yx) / 16384;
        inner.xy = (xx * pl->xy + xy * pl->yy) / 16384;
        inner.yx = (yx * pl->xx + yy * pl->yx) / 16384;
        inner.yy = (yx * pl->xy + yy * pl->yy) / 16384;
        inner.dx = (arg1 * pl->xx + arg2 * pl->yx) / 16384 + pl->dx;
        inner.dy = (arg1 * pl->xy + arg2 * pl->yy) / 16384 + pl->dy;
        outline_add( face, part, &inner, depth + 1 );
        if ( !(flags & 0x20) ) {
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* the built-in face                                                   */
/* ------------------------------------------------------------------ */
typedef struct {
    int32_t size;               /* pixels */
    int32_t radius;             /* half the pen, pixels * 256 */
    int32_t last_x, last_y;
} PEN;

static uint32_t root_of( uint32_t value )
{
    uint32_t root = 0, bit = 1UL << 30;

    while ( bit > value ) {
        bit >>= 2;
    }
    while ( bit != 0 ) {
        if ( value >= root + bit ) {
            value -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return root;
}

/* a blob the width of the pen: what rounds a stroke's ends and its
   corners.  It turns the way pen_line's box turns, or where the two
   lie over each other there would be a hole. */
static void pen_dot( const PEN *pen, int32_t cx, int32_t cy )
{
    int32_t whole = pen->radius, part = pen->radius * 181 / 256;
    int32_t ring_x[8], ring_y[8];
    int     index;

    ring_x[0] = whole;  ring_y[0] = 0;
    ring_x[1] = part;   ring_y[1] = -part;
    ring_x[2] = 0;      ring_y[2] = -whole;
    ring_x[3] = -part;  ring_y[3] = -part;
    ring_x[4] = -whole; ring_y[4] = 0;
    ring_x[5] = -part;  ring_y[5] = part;
    ring_x[6] = 0;      ring_y[6] = whole;
    ring_x[7] = part;   ring_y[7] = part;
    for ( index = 0; index < 8; index++ ) {
        int next = (index + 1) & 7;

        edge_add( cx + ring_x[index], cy + ring_y[index], cx + ring_x[next], cy + ring_y[next] );
    }
}

static void pen_line( const PEN *pen, int32_t x0, int32_t y0, int32_t x1, int32_t y1 )
{
    int32_t  dx = x1 - x0, dy = y1 - y0, nx, ny;
    uint32_t length = root_of( (uint32_t)((dx / 4) * (dx / 4) + (dy / 4) * (dy / 4)) ) * 4;

    if ( length == 0 ) {
        return;
    }
    nx = muldiv( -dy, pen->radius, (int32_t)length );
    ny = muldiv( dx, pen->radius, (int32_t)length );
    edge_add( x0 + nx, y0 + ny, x1 + nx, y1 + ny );
    edge_add( x1 + nx, y1 + ny, x1 - nx, y1 - ny );
    edge_add( x1 - nx, y1 - ny, x0 - nx, y0 - ny );
    edge_add( x0 - nx, y0 - ny, x0 + nx, y0 + ny );
}

/* SFONT.C's pen, a point at a time: thousandths of an em, 16.16 */
static void pen_sink( void *ctx, int move, int32_t ux, int32_t uy )
{
    PEN    *pen = (PEN *)ctx;
    int32_t px = muldiv( ux, pen->size, 256000L ), py = -muldiv( uy, pen->size, 256000L );

    if ( !move ) {
        pen_line( pen, pen->last_x, pen->last_y, px, py );
    }
    pen_dot( pen, px, py );
    pen->last_x = px;
    pen->last_y = py;
}

static int builtin_flags( const FONT *font, const FACE *face )
{
    return FF_MORE | (face->builtin == BI_SERIF ? FF_SERIF : 0) | (face->builtin == BI_MONO ? FF_FIXED : 0) |
           (font->bold ? FF_BOLD : 0) | (font->italic ? FF_ITALIC : 0);
}

/* ------------------------------------------------------------------ */
/* a font's characters                                                 */
/* ------------------------------------------------------------------ */
static int round_div( int32_t value, int32_t by )
{
    return (int)((value + by / 2) / by);
}

/* A measure as the fonts keep it, in sixteen bits: a file may claim a
   character a thousand ems wide, and the claim stops here. */
static int held16( int32_t value )
{
    return value < 0 ? 0 : value > 0x7FFF ? 0x7FFF : (int)value;
}

/* marks for whoever sets the text: they take no room and draw nothing */
static int is_mark( uint32_t code )
{
    return code == 0xAD || (code >= 0x200B && code <= 0x200F) || code == 0x2060 || code == 0xFEFF;
}

/* how wide, and whether "face" itself has the character (0: its
   stand-in measures and draws it) */
static int measure( FONT *font, uint32_t code, int *own )
{
    FACE    *face = font->face;
    uint32_t glyph;
    uint16_t uni;

    *own = 0;
    if ( is_mark( code ) ) {
        return 0;
    }
    if ( face->builtin == BI_NONE && face_ready( face ) ) {
        glyph = glyph_index( face, code );
        if ( glyph == 0 && code >= 0x20 && code < 0x100 && face->cmap_format == 4 ) {
            glyph = glyph_index( face, 0xF000UL + code );       /* a symbol font */
        }
        if ( glyph != 0 || code == 0x20 || code == 0xA0 ) {
            *own = 1;
            return held16( round_div( (int32_t)glyph_advance( face, glyph ) * font->size, face->units ) +
                           (font->bold ? 1 + font->size / 24 : 0) );
        }
    }
    uni = (uint16_t)(code > 0xFFFF ? 0x25A1 : code);
    return held16( round_div( (int32_t)sfont_width( uni, builtin_flags( font, font->standin ) ) * font->size, 1000 ) );
}

static GLYPH *glyph_find( FONT *font, uint32_t code )
{
    GLYPH **head = &font->glyphs[code % GLYPH_HASH], *glyph;
    int     own;

    for ( glyph = *head; glyph != NULL; glyph = glyph->next ) {
        if ( glyph->code == code ) {
            return glyph;
        }
    }
    glyph = (GLYPH *)try_alloc( sizeof( GLYPH ) );
    if ( glyph == NULL ) {
        return NULL;
    }
    mem_set( glyph, 0, sizeof( GLYPH ) );
    glyph->code = code;
    glyph->advance = (int16_t)measure( font, code, &own );
    glyph->next = *head;
    *head = glyph;
    return glyph;
}

/* the character's shape, into its GLYPH */
static int  making;             /* glyph_make is at work */
static void glyph_shape( FONT *font, GLYPH *glyph );

static void glyph_make( FONT *font, GLYPH *glyph )
{
    glyph->made = 1;
    making++;                   /* "glyph" is in hand: font_reclaim leaves the records be */
    glyph_shape( font, glyph );
    making--;
}

static void glyph_shape( FONT *font, GLYPH *glyph )
{
    FACE        *face = font->face;
    int          own, left = 0, top = 0;
    unsigned int wide = 0, high = 0;
    uint8_t     *cover;

    if ( glyph->code <= 0x20 || glyph->code == 0xA0 || font->size > TYPE_MOST || is_mark( glyph->code ) ) {
        return;
    }
    nedges = 0;
    measure( font, glyph->code, &own );
    if ( own ) {
        PLACING  pl;
        uint32_t index = glyph_index( face, glyph->code );

        if ( index == 0 && glyph->code < 0x100 ) {
            index = glyph_index( face, 0xF000UL + glyph->code );
        }
        pl.xx = pl.yy = 16384;
        pl.xy = pl.yx = 0;
        pl.dx = pl.dy = 0;
        pl.scale = muldiv( (int32_t)font->size << 8, FIX_ONE, face->units );
        pl.slope = font->italic;
        pl.steps = font->size < 20 ? 3 : font->size < 60 ? 5 : 8;
        parts_left = PARTS_MOST;
        outline_add( face, index, &pl, 0 );
    } else {
        PEN      pen;
        int32_t  width = 0;
        uint16_t uni = (uint16_t)(glyph->code > 0xFFFF ? 0x25A1 : glyph->code);
        int      flags = builtin_flags( font, font->standin );

        pen.size = font->size;
        pen.radius = 0;
        pen.last_x = pen.last_y = 0;
        sfont_sink = pen_sink;
        sfont_sink_ctx = &pen;
        /* asked twice: the first time only for the width of the pen,
           which the path is then drawn with.  The path is made as wide
           as the character is measured (sfont_width). */
        nedges = EDGES_MAX;
        sfont_outline( uni, flags, sfont_width( uni, flags ), &width );
        nedges = 0;
        pen.radius = muldiv( width, font->size, 512000L );
        if ( pen.radius < 120 ) {
            pen.radius = 120;   /* a stroke is never thinner than a pixel, or it comes and goes */
        }
        sfont_outline( uni, flags, sfont_width( uni, flags ), &width );
        sfont_sink = NULL;
    }
    cover = edges_fill( &left, &top, &wide, &high );
    if ( cover != NULL && own && font->bold ) {
        /* a bold that is made: every row smeared to the right */
        unsigned int smear = 1 + font->size / 24U, line, at, back;
        uint8_t     *wider = (uint8_t *)try_alloc( (wide + smear) * high );

        if ( wider != NULL ) {
            for ( line = 0; line < high; line++ ) {
                for ( at = 0; at < wide + smear; at++ ) {
                    unsigned int most = 0;

                    for ( back = 0; back <= smear && back <= at; back++ ) {
                        if ( at - back < wide && cover[line * wide + at - back] > most ) {
                            most = cover[line * wide + at - back];
                        }
                    }
                    wider[line * (wide + smear) + at] = (uint8_t)most;
                }
            }
            xfree( cover );
            cover = wider;
            wide += smear;
        }
    }
    if ( cover != NULL ) {
        glyph->cover = cover;
        glyph->left = (int16_t)left;
        glyph->top = (int16_t)top;
        glyph->width = (uint16_t)wide;
        glyph->height = (uint16_t)high;
    }
}

/* ------------------------------------------------------------------ */
/* the files the machine has                                           */
/* ------------------------------------------------------------------ */
static FACE *face_new( const char *family, int bold, int italic )
{
    FACE        *face = (FACE *)try_alloc( sizeof( FACE ) );
    unsigned int index;

    if ( face == NULL ) {
        return NULL;
    }
    mem_set( face, 0, sizeof( FACE ) );
    for ( index = 0; index < FAMILY_LEN - 1 && family[index] != 0; index++ ) {
        face->family[index] = (char)ch_lower( (uint8_t)family[index] );
    }
    face->bold = (uint8_t)bold;
    face->italic = (uint8_t)italic;
    face->next = faces;
    faces = face;
    return face;
}

/* a file's family and style out of its name and head tables: 1 and
   "family" (FAMILY_LEN) when it has one */
static int file_family( const FACE *probe, char *family, int *bold, int *italic )
{
    uint32_t name, name_len, head, head_len, count, index, strings, used = 0;
    int      rank = 0;

    if ( !table_find( probe, "name", &name, &name_len ) || !table_find( probe, "head", &head, &head_len ) ||
         name_len < 6 || head_len < 54 ) {
        return 0;
    }
    *bold = (rd16( probe, head + 44 ) & 1) != 0;
    *italic = (rd16( probe, head + 44 ) & 2) != 0;
    count = rd16( probe, name + 2 );
    strings = name + rd16( probe, name + 4 );
    for ( index = 0; index < count && index < 400; index++ ) {
        uint32_t entry = name + 6 + index * 12;
        uint32_t platform = rd16( probe, entry ), which = rd16( probe, entry + 6 );
        uint32_t len = rd16( probe, entry + 8 ), at = strings + rd16( probe, entry + 10 ), pos;
        int      wide = platform == 3 || platform == 0, found;

        if ( entry + 12 > name + name_len || which != 1 || at > probe->len || len > probe->len - at ) {
            continue;
        }
        /* Windows' English name before any other, a Macintosh one last */
        found = platform == 3 && rd16( probe, entry + 4 ) == 0x0409 ? 3 : wide ? 2 : 1;
        if ( found <= rank ) {
            continue;
        }
        used = 0;
        for ( pos = 0; pos < len && used < FAMILY_LEN - 1; pos += wide ? 2 : 1 ) {
            uint32_t ch = wide ? rd16( probe, at + pos ) : probe->data[at + pos];

            if ( ch >= 0x20 && ch < 0x7F ) {
                family[used++] = (char)ch;
            }
        }
        family[used] = 0;
        if ( used > 0 ) {
            rank = found;
        }
    }
    return rank > 0;
}

static void scan_dir( const char *dir, FINDREC *rec, uint8_t *room, unsigned int room_len, unsigned int *found )
{
    char         pattern[PATH_LEN], path[PATH_LEN], family[FAMILY_LEN];
    uint32_t     find, handle, size, count, index, need;
    unsigned int dir_len = str_len( dir ), done;
    FACE         probe, *face;
    int          bold, italic;

    if ( dir_len == 0 || dir_len > PATH_LEN - 20 ) {
        return;
    }
    str_cpy( pattern, dir );
    if ( pattern[dir_len - 1] != '\\' && pattern[dir_len - 1] != '/' ) {
        pattern[dir_len++] = '\\';
        pattern[dir_len] = 0;
    }
    str_cpy( pattern + dir_len, "*.TTF" );
    if ( sys_find_first( pattern, ATTR_READONLY | ATTR_ARCHIVE, rec, &find ) != 0 ) {
        return;
    }
    do {
        if ( dir_len + str_len( rec->name ) >= PATH_LEN ) {
            continue;
        }
        mem_cpy( path, pattern, dir_len );
        str_cpy( path + dir_len, rec->name );
        if ( sys_open_read( path, &handle ) != 0 ) {
            continue;
        }
        /* the list of tables, then the two that say what the file is,
           laid out in "room" as they are in the file */
        mem_set( &probe, 0, sizeof( probe ) );
        probe.data = room;
        if ( sys_file_size( handle, &size ) == 0 && size >= 12 && size <= FILE_MOST &&
             sys_read( handle, room, 12, &done ) == 0 && done == 12 ) {
            probe.len = 12;
            count = rd16( &probe, 4 );
            need = 12 + count * 16;
            if ( count > 0 && need <= room_len / 4 && sys_read( handle, room + 12, need - 12, &done ) == 0 &&
                 done == need - 12 ) {
                uint32_t used = need;

                /* each wanted table read to just after the list, and
                   its entry in the list turned to point there */
                for ( index = 0; index < count; index++ ) {
                    uint8_t *entry = room + 12 + index * 16;
                    uint32_t at, len;

                    probe.len = need;
                    at = rd32( &probe, 12 + index * 16 + 8 );
                    len = rd32( &probe, 12 + index * 16 + 12 );
                    if ( mem_cmp( entry, "name", 4 ) != 0 && mem_cmp( entry, "head", 4 ) != 0 ) {
                        mem_set( entry, 0, 4 );
                        continue;
                    }
                    if ( at > size || len > size - at || len > room_len - used ||
                         sys_seek( handle, at ) != 0 || sys_read( handle, room + used, len, &done ) != 0 ||
                         done != len ) {
                        mem_set( entry, 0, 4 );
                        continue;
                    }
                    entry[8] = (uint8_t)(used >> 24);
                    entry[9] = (uint8_t)(used >> 16);
                    entry[10] = (uint8_t)(used >> 8);
                    entry[11] = (uint8_t)used;
                    used += len;
                }
                probe.len = used;
                if ( file_family( &probe, family, &bold, &italic ) ) {
                    face = face_new( family, bold, italic );
                    if ( face != NULL ) {
                        face->path = str_dup( path );
                        (*found)++;
                    }
                }
            }
        }
        sys_close( handle );
    } while ( *found < FILES_MAX && sys_find_next( find, rec ) == 0 );
    sys_find_close( find );
}

static char *font_dirs_extra;

/* the machine's fonts looked for, once */
static void scan( void )
{
    FINDREC     *rec;
    uint8_t     *room;
    unsigned int found = 0, room_len = 16384;
    char         dir[PATH_LEN];
    const char  *prog = sys_program_dir(), *list;

    if ( scanned ) {
        return;
    }
    scanned = 1;
    rec = (FINDREC *)try_alloc( sizeof( FINDREC ) );
    room = (uint8_t *)try_alloc( room_len );
    if ( rec != NULL && room != NULL ) {
        if ( str_len( prog ) < PATH_LEN - 8 ) {
            str_cpy( dir, prog );
            str_cpy( dir + str_len( dir ), "FONTS" );
            scan_dir( dir, rec, room, room_len, &found );
        }
        for ( list = font_dirs_extra; list != NULL && *list != 0; ) {
            unsigned int len = 0;

            while ( list[len] != 0 && list[len] != ';' ) {
                len++;
            }
            if ( len > 0 && len < PATH_LEN ) {
                mem_cpy( dir, list, len );
                dir[len] = 0;
                scan_dir( dir, rec, room, room_len, &found );
            }
            list += len + (list[len] == ';');
        }
        scan_dir( "C:\\WINDOWS\\SYSTEM", rec, room, room_len, &found );
        scan_dir( "C:\\WINDOWS\\FONTS", rec, room, room_len, &found );
        if ( prog[0] != 0 && prog[1] == ':' && ch_upper( (uint8_t)prog[0] ) != 'C' ) {
            str_cpy( dir, "C:\\WINDOWS\\SYSTEM" );
            dir[0] = prog[0];
            scan_dir( dir, rec, room, room_len, &found );
            str_cpy( dir, "C:\\WINDOWS\\FONTS" );
            dir[0] = prog[0];
            scan_dir( dir, rec, room, room_len, &found );
        }
    }
    xfree( rec );
    xfree( room );
}

/* ------------------------------------------------------------------ */
/* choosing                                                            */
/* ------------------------------------------------------------------ */

/* the face of a family nearest a style; NULL when the family is not
   had.  Only "owner"'s page fonts and the machine's are looked at. */
static FACE *family_find( void *owner, const char *family, int bold, int italic )
{
    FACE *face, *best = NULL;
    int   best_rank = -1, rank;

    for ( face = faces; face != NULL; face = face->next ) {
        if ( face->broken || (face->owner != NULL && face->owner != owner) ||
             str_cmp( face->family, family ) != 0 ) {
            continue;
        }
        /* the very style; else one the style can be made from; else any.
           Each part outweighs all the parts after it, so that no two
           faces of a family tie and the order the files came in never
           chooses: the page's own, nothing to be undone, the slope, the
           weight, plain. */
        rank = (face->owner != NULL) * 16 + (face->italic == italic) * 4 + (face->bold == bold) * 2 +
               (!face->bold && !face->italic);
        if ( (face->bold && !bold) || (face->italic && !italic) ) {
            rank -= 8;
        }
        if ( rank > best_rank ) {
            best_rank = rank;
            best = face;
        }
    }
    return best;
}

/* what a name the machine has no file for is most like */
static int family_kind( const char *family )
{
    static const char *const mono[] = {
        "monospace", "courier", "courier new", "consolas", "lucida console", "monaco", "menlo",
        "andale mono", "dejavu sans mono", "liberation mono", "fixedsys", "terminal", "ui-monospace" };
    static const char *const sans[] = {
        "sans-serif", "arial", "helvetica", "helvetica neue", "verdana", "tahoma", "trebuchet ms",
        "segoe ui", "calibri", "roboto", "open sans", "lucida grande", "lucida sans unicode", "geneva",
        "dejavu sans", "liberation sans", "ms sans serif", "system-ui", "ui-sans-serif", "-apple-system",
        "blinkmacsystemfont", "noto sans", "ubuntu", "cantarell", "fira sans", "inter", "lato",
        "cursive", "fantasy", "comic sans ms", "impact", "arial black", "arial narrow", "ms shell dlg" };
    static const char *const serif[] = {
        "serif", "times", "times new roman", "georgia", "garamond", "palatino", "palatino linotype",
        "book antiqua", "cambria", "dejavu serif", "liberation serif", "ms serif", "ui-serif" };
    unsigned int index;

    for ( index = 0; index < sizeof( mono ) / sizeof( mono[0] ); index++ ) {
        if ( str_cmp( family, mono[index] ) == 0 ) {
            return BI_MONO;
        }
    }
    for ( index = 0; index < sizeof( sans ) / sizeof( sans[0] ); index++ ) {
        if ( str_cmp( family, sans[index] ) == 0 ) {
            return BI_SANS;
        }
    }
    for ( index = 0; index < sizeof( serif ) / sizeof( serif[0] ); index++ ) {
        if ( str_cmp( family, serif[index] ) == 0 ) {
            return BI_SERIF;
        }
    }
    return BI_NONE;
}

/* the files that serve for a kind, best first */
static FACE *kind_find( void *owner, int kind, int bold, int italic )
{
    static const char *const names[3][5] = {
        { "times new roman", "times", "liberation serif", "dejavu serif", "georgia" },
        { "arial", "helvetica", "liberation sans", "dejavu sans", "verdana" },
        { "courier new", "courier", "liberation mono", "dejavu sans mono", "lucida console" } };
    unsigned int index;
    FACE        *face;

    for ( index = 0; index < 5; index++ ) {
        face = family_find( owner, names[kind - 1][index], bold, italic );
        if ( face != NULL && face_ready( face ) ) {
            return face;
        }
    }
    return &builtin[kind - 1];
}

FONT *font_get( void *owner, const char *families, FIX size, int weight, int italic )
{
    const char  *name;
    FACE        *face = NULL;
    FONT        *font;
    int          bold = weight >= 600, kind, first_kind = BI_NONE, pixels;
    unsigned int index;

    italic = italic != 0;
    for ( index = 0; index < RECENT_MAX; index++ ) {
        if ( recent[index].font != NULL && recent[index].families == families && recent[index].size == size &&
             recent[index].weight == weight && recent[index].italic == italic && recent[index].owner == owner ) {
            return recent[index].font;
        }
    }
    scan();
    for ( name = families; name != NULL && *name != 0 && face == NULL; name += str_len( name ) + 1 ) {
        /* the built-in face asked for by name: Cerulean's own windows
           are set in it, whatever files the machine has */
        if ( str_cmp( name, FONT_OWN_SERIF ) == 0 ) {
            face = &builtin[BI_SERIF - 1];
            break;
        }
        if ( str_cmp( name, FONT_OWN_SANS ) == 0 ) {
            face = &builtin[BI_SANS - 1];
            break;
        }
        if ( str_cmp( name, FONT_OWN_MONO ) == 0 ) {
            face = &builtin[BI_MONO - 1];
            break;
        }
        face = family_find( owner, name, bold, italic );
        if ( face != NULL && !face_ready( face ) ) {
            face = NULL;
        }
        if ( face == NULL ) {
            kind = family_kind( name );
            if ( first_kind == BI_NONE ) {
                first_kind = kind;
            }
            /* a name that IS a kind ends the looking; one that is only
               like a kind is remembered, for when nothing is found */
            if ( kind != BI_NONE && (str_cmp( name, "serif" ) == 0 || str_cmp( name, "sans-serif" ) == 0 ||
                                     str_cmp( name, "monospace" ) == 0 || str_cmp( name, "system-ui" ) == 0 ||
                                     str_cmp( name, "cursive" ) == 0 || str_cmp( name, "fantasy" ) == 0) ) {
                face = kind_find( owner, kind, bold, italic );
            }
        }
    }
    if ( face == NULL ) {
        face = kind_find( owner, first_kind != BI_NONE ? first_kind : BI_SERIF, bold, italic );
    }

    pixels = (int)((size + 0x8000L) >> 16);
    pixels = pixels < 1 ? 1 : pixels > 1000 ? 1000 : pixels;
    /* what the face is not, the font makes; the built-in face draws
       its own bold and italic */
    bold = bold && (face->builtin != BI_NONE || !face->bold);
    italic = italic && (face->builtin != BI_NONE || !face->italic);
    for ( font = fonts; font != NULL; font = font->next ) {
        if ( font->face == face && font->size == pixels && font->bold == bold && font->italic == italic ) {
            break;
        }
    }
    if ( font == NULL ) {
        /* A page may ask for a thousand sizes, and a FONT is not given
           back while a style may hold it.  Past FONTS_MOST no more are
           made: the nearest in size there is of the face does, or
           failing that any. */
        FONT        *nearest = NULL;
        unsigned int count = 0;

        for ( font = fonts; font != NULL; font = font->next ) {
            int apart = font->size > pixels ? font->size - pixels : pixels - font->size;
            int best = nearest == NULL ? 0 : nearest->size > pixels ? nearest->size - pixels : pixels - nearest->size;

            count++;
            if ( nearest == NULL || (font->face == face && (nearest->face != face || apart < best)) ) {
                nearest = font;
            }
        }
        font = count >= FONTS_MOST ? nearest : NULL;
    }
    if ( font == NULL ) {
        font = (FONT *)xalloc( sizeof( FONT ) );
        mem_set( font, 0, sizeof( FONT ) );
        font->face = face;
        font->size = (uint16_t)pixels;
        font->bold = (uint8_t)bold;
        font->italic = (uint8_t)italic;
        kind = face->builtin != BI_NONE ? face->builtin : family_kind( face->family );
        font->standin = &builtin[(kind != BI_NONE ? kind : BI_SANS) - 1];
        if ( face->builtin != BI_NONE ) {
            /* the heights of the fonts the built-in face is spaced as */
            static const int16_t heights[3][3] = { { 891, 216, 42 }, { 905, 212, 33 }, { 833, 300, 0 } };

            font->ascent = (int16_t)round_div( (int32_t)heights[face->builtin - 1][0] * pixels, 1000 );
            font->descent = (int16_t)round_div( (int32_t)heights[face->builtin - 1][1] * pixels, 1000 );
            font->gap = (int16_t)round_div( (int32_t)heights[face->builtin - 1][2] * pixels, 1000 );
        } else {
            font->ascent = (int16_t)held16( round_div( (int32_t)face->ascent * pixels, face->units ) );
            font->descent = (int16_t)held16( round_div( (int32_t)face->descent * pixels, face->units ) );
            font->gap = (int16_t)held16( round_div( (int32_t)face->gap * pixels, face->units ) );
        }
        for ( index = 0; index < 128; index++ ) {
            font->ascii[index] = -1;
        }
        font->next = fonts;
        fonts = font;
    }
    recent[recent_next].owner = owner;
    recent[recent_next].families = families;
    recent[recent_next].size = size;
    recent[recent_next].weight = weight;
    recent[recent_next].italic = italic;
    recent[recent_next].font = font;
    recent_next = (recent_next + 1) % RECENT_MAX;
    return font;
}

void font_metrics( const FONT *font, int *ascent, int *descent, int *gap )
{
    *ascent = font->ascent;
    *descent = font->descent;
    *gap = font->gap;
}

int font_size( const FONT *font )
{
    return font->size;
}

int font_advance( FONT *font, uint32_t code )
{
    GLYPH *glyph;
    int    own;

    if ( code < 128 ) {
        if ( font->ascii[code] < 0 ) {
            font->ascii[code] = (int16_t)measure( font, code, &own );
        }
        return font->ascii[code];
    }
    glyph = glyph_find( font, code );
    return glyph != NULL ? glyph->advance : measure( font, code, &own );
}

int font_width( FONT *font, const char *text, unsigned int len, int spacing )
{
    const char *pos = text, *end = text + len;
    int         width = 0;

    while ( pos < end ) {
        if ( (uint8_t)*pos < 128 ) {
            width += font_advance( font, (uint8_t)*pos++ ) + spacing;
        } else {
            width += font_advance( font, utf8_next( &pos, end ) ) + spacing;
        }
    }
    return width;
}

void font_draw( FONT *font, int x, int y, const char *text, unsigned int len, int spacing, int fg, int bg )
{
    const char *pos = text, *end = text + len;

    while ( pos < end ) {
        uint32_t code = (uint8_t)*pos < 128 ? (uint8_t)*pos++ : utf8_next( &pos, end );
        GLYPH   *glyph = glyph_find( font, code );

        if ( glyph == NULL ) {
            x += font_advance( font, code ) + spacing;
            continue;
        }
        if ( !glyph->made ) {
            glyph_make( font, glyph );
        }
        if ( glyph->cover != NULL ) {
            gfx_cover( x + glyph->left, y + glyph->top, glyph->width, glyph->height, glyph->cover, glyph->width,
                       fg, bg );
        }
        x += glyph->advance + spacing;
    }
}

/* ------------------------------------------------------------------ */
/* fonts a page brings, and the end                                    */
/* ------------------------------------------------------------------ */
static void font_free( FONT *font )
{
    unsigned int slot;
    GLYPH       *glyph, *next;

    for ( slot = 0; slot < GLYPH_HASH; slot++ ) {
        for ( glyph = font->glyphs[slot]; glyph != NULL; glyph = next ) {
            next = glyph->next;
            xfree( glyph->cover );
            xfree( glyph );
        }
    }
    xfree( font );
}

int font_add( void *owner, const char *family, int bold, int italic, uint8_t *data, unsigned int len )
{
    FACE *face = face_new( family, bold, italic );

    if ( face == NULL ) {
        xfree( data );
        return 0;
    }
    face->owner = owner;
    face->data = data;
    face->len = len;
    if ( !face_open( face ) ) {
        /* it stays in the list, marked, and goes with its owner */
        xfree( face->data );
        face->data = NULL;
        face->len = 0;
        return 0;
    }
    mem_set( recent, 0, sizeof( recent ) );     /* a name that had no font has one now */
    return 1;
}

void font_forget( void )
{
    mem_set( recent, 0, sizeof( recent ) );
}

void font_drop( void *owner )
{
    FACE **link = &faces, *face;
    FONT **font_link = &fonts, *font;

    if ( owner == NULL ) {
        return;
    }
    mem_set( recent, 0, sizeof( recent ) );
    while ( (font = *font_link) != NULL ) {
        if ( font->face->owner == owner ) {
            *font_link = font->next;
            font_free( font );
        } else {
            font_link = &font->next;
        }
    }
    while ( (face = *link) != NULL ) {
        if ( face->owner == owner ) {
            *link = face->next;
            xfree( face->data );
            xfree( face->path );
            xfree( face );
        } else {
            link = &face->next;
        }
    }
}

int font_reclaim( void )
{
    FONT        *font;
    GLYPH       *glyph;
    unsigned int slot;
    int          any = 0;

    for ( font = fonts; font != NULL; font = font->next ) {
        for ( slot = 0; slot < GLYPH_HASH; slot++ ) {
            for ( glyph = font->glyphs[slot]; glyph != NULL; glyph = glyph->next ) {
                if ( glyph->cover != NULL ) {
                    xfree( glyph->cover );
                    glyph->cover = NULL;
                    any = 1;
                }
                glyph->made = 0;
            }
        }
    }
    if ( !any ) {
        /* nothing kept but the files themselves: those that can be
           read again go, and come back when next drawn from */
        FACE *face;

        for ( face = faces; face != NULL; face = face->next ) {
            if ( face->path != NULL && face->data != NULL ) {
                xfree( face->data );
                face->data = NULL;
                face->opened = 0;       /* the file is looked over again when it is read again */
                any = 1;
            }
        }
    }
    if ( !any && !making ) {
        /* ...and last what is known of each character: its width is
           measured again, and its shape made again, when it is next
           wanted.  Nobody keeps a GLYPH between two calls here. */
        GLYPH *next;

        for ( font = fonts; font != NULL; font = font->next ) {
            for ( slot = 0; slot < GLYPH_HASH; slot++ ) {
                for ( glyph = font->glyphs[slot]; glyph != NULL; glyph = next ) {
                    next = glyph->next;
                    xfree( glyph );
                    any = 1;
                }
                font->glyphs[slot] = NULL;
            }
        }
    }
    return any;
}

void font_dirs( const char *dirs )
{
    xfree( font_dirs_extra );
    font_dirs_extra = dirs != NULL ? str_dup( dirs ) : NULL;
}

void font_init( void )
{
    builtin[0].builtin = BI_SERIF;
    builtin[1].builtin = BI_SANS;
    builtin[2].builtin = BI_MONO;
    str_cpy( builtin[0].family, "serif" );
    str_cpy( builtin[1].family, "sans-serif" );
    str_cpy( builtin[2].family, "monospace" );
}

void font_done( void )
{
    FONT *font, *next_font;
    FACE *face, *next_face;

    for ( font = fonts; font != NULL; font = next_font ) {
        next_font = font->next;
        font_free( font );
    }
    fonts = NULL;
    for ( face = faces; face != NULL; face = next_face ) {
        next_face = face->next;
        xfree( face->data );
        xfree( face->path );
        xfree( face );
    }
    faces = NULL;
    xfree( font_dirs_extra );
    font_dirs_extra = NULL;
    scanned = 0;
    mem_set( recent, 0, sizeof( recent ) );
}
