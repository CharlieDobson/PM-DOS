/*
 * LAYINT.H - what the files that make a layout share among themselves
 * (BOX.H is what everybody else sees).
 */
#ifndef LAYINT_H
#define LAYINT_H

#include "box.h"

/* a float that has been placed, in the coordinates of the box whose
   floats these are (an FCTX's): its margins' rectangle, x1 and y1 just
   outside it */
typedef struct FLT {
    struct FLT *next;
    int32_t     x0, y0, x1, y1;
    uint8_t     right;
} FLT;

/* A box whose floats stay inside it, while it is being laid out.
   THE FLOATS ARE FILED BY WHERE THEY ARE.  Every line of text asks
   what floats stand beside it, and every float what stands where it
   would go; asked of one list of them all, a page of five thousand
   floated pictures looked at twenty-five million floats to place its
   pictures alone.  The page is cut into bands of FLT_BAND pixels and a
   float is on the list of every band it reaches into, so a question is
   asked of the floats near it.  The last band there may be
   (FLT_BANDS_MOST) holds everything below it as well.  A float that
   reaches through more than FLT_TALL bands is not filed in each of
   them - ten thousand floats four million pixels high would be a
   hundred and sixty million notes - but kept on a list of the tall
   ones, which every question is asked of.  The lowest bottom of each
   side and the top of the newest float are kept as the floats are
   placed, which is all "clear" and the next float ask. */
#define FLT_BAND_SHIFT  8               /* a band is 256 pixels high */
#define FLT_BANDS_MOST  16384           /* 4 million pixels down */
#define FLT_TALL        64              /* bands a float may be filed in (16,384 pixels) */

typedef struct FLTREF {
    struct FLTREF *next;
    const FLT     *flt;
} FLTREF;

typedef struct {
    FLT         *floats;        /* every one, the newest first */
    FLTREF     **bands;         /* those that reach into each band */
    FLTREF      *tall;          /* those too tall to file band by band */
    unsigned int nbands;
    int32_t      top;           /* the top of the newest: none goes above one before it */
    int32_t      bottom[2];     /* the lowest bottom on the left, and on the right */
} FCTX;

/* a positioned box waiting for the box it is placed in to be done */
typedef struct PENDING_ABS {
    struct PENDING_ABS *next;
    BOX                *box;
    BOX                *within;         /* NULL: the page itself */
    int32_t             x, y;           /* where it would have been, in its holder */
} PENDING_ABS;

#define in_flow( box )          (!((box)->flags & (BF_FLOAT | BF_ABS)))
#define edge_w( box )           ((box)->pad[SIDE_LEFT] + (box)->pad[SIDE_RIGHT] + \
                                 (box)->bor[SIDE_LEFT] + (box)->bor[SIDE_RIGHT])
#define edge_h( box )           ((box)->pad[SIDE_TOP] + (box)->pad[SIDE_BOTTOM] + \
                                 (box)->bor[SIDE_TOP] + (box)->bor[SIDE_BOTTOM])
#define edge_left( box )        ((box)->pad[SIDE_LEFT] + (box)->bor[SIDE_LEFT])
#define edge_top( box )         ((box)->pad[SIDE_TOP] + (box)->bor[SIDE_TOP])
#define margin_w( box )         ((box)->mar[SIDE_LEFT] + (box)->mar[SIDE_RIGHT])
#define margin_h( box )         ((box)->mar[SIDE_TOP] + (box)->mar[SIDE_BOTTOM])

/* BOXTREE.C */
BOX  *boxtree_build( LAYOUT *lay );
BOX  *box_new( LAYOUT *lay, int kind, int display, NODE *node, const STYLE *style );

/* LAYOUT.C */
int   inline_level( const BOX *box );   /* it sits in a line of text */
int   is_table_part( const BOX *box );
FONT *box_font( LAYOUT *lay, BOX *box );
int   line_height( const STYLE *style, FONT *font );

/* padding, border and margins for a box whose holder's contents are
   "cb_w" wide; an auto margin is 0 */
void  box_edges( BOX *box, int32_t cb_w );

/* the least and the most a box's border need be wide */
void  box_intrinsic( LAYOUT *lay, BOX *box, int32_t *min, int32_t *max );

/* what "width", "min-width" or the like asks a box's border to be, or
   -1 when it leaves it open ("cb" < 0: a percentage is open too) */
int32_t box_asked( const BOX *box, const CLEN *len, int32_t cb, int across );
int32_t box_clamp_w( const BOX *box, int32_t width, int32_t cb_w );
int32_t box_clamp_h( const BOX *box, int32_t height, int32_t cb_h );

/* A box that is placed as a whole - a float, an inline-block, a cell,
   a flex item, what is positioned - given its size and its insides
   laid out: box->w and box->h.  "force_w" and "force_h" are the border
   sizes it is to have, -1 to work them out (for the width: the style's,
   or as narrow as its contents let it be inside "cb_w"). */
void  box_layout( LAYOUT *lay, BOX *box, int32_t cb_w, int32_t cb_h, int32_t force_w, int32_t force_h );

/* A box laid out a second time, now that the height it is to have is
   known.  Boxes inside one another that each do this double the work
   at every level, so the work is counted: once the page has cost
   AGAIN_TIMES what laying every box out once costs, a box takes the
   height and what is inside it stays as it was first laid out. */
#define AGAIN_TIMES     16
void  box_again( LAYOUT *lay, BOX *box, int32_t cb_w, int32_t cb_h, int32_t force_w, int32_t force_h );

/* The insides of a box whose width and edges are set, and its height.
   "fc" with (ox, oy) - where the box's border corner is in fc's
   coordinates - is the float context it is in; NULL, or a BF_BFC box,
   starts one. */
void  box_inside( LAYOUT *lay, BOX *box, FCTX *fc, int32_t ox, int32_t oy, int32_t cb_h, int32_t force_h );

/* position: relative, applied to a box that has been placed */
void  box_nudge( BOX *box, int32_t cb_w, int32_t cb_h );

void  float_none( FCTX *fc );                           /* a context with no floats in it yet */
int32_t float_lowest( const FCTX *fc, int32_t none );   /* the lowest bottom of them all; "none" for no floats */
void  float_band( const FCTX *fc, int32_t y, int32_t h, int32_t *left, int32_t *right );
int32_t float_below( const FCTX *fc, int32_t y );       /* the next float's bottom under y; y for none */
int32_t float_clear( const FCTX *fc, int clear );       /* the bottom of the floats "clear" names */
/* a float that has its size, put at or below "y" between "left" and
   "right"; its x and y are set as counted from (ox, oy) */
void  float_place( LAYOUT *lay, FCTX *fc, BOX *box, int32_t left, int32_t right, int32_t y,
                   int32_t ox, int32_t oy );

/* a positioned box met where (x, y) of its holder is: it is laid out
   when the box it is placed in has its size */
void  abs_defer( LAYOUT *lay, BOX *box, int32_t x, int32_t y );
/* ...which "within" now has: every box that waited for it is laid out */
void  abs_finish( LAYOUT *lay, BOX *within );

/* INLINE.C: a BF_INLINES box's lines -> the height of its contents */
int32_t inline_layout( LAYOUT *lay, BOX *box, FCTX *fc, int32_t ox, int32_t oy );
void  inline_intrinsic( LAYOUT *lay, BOX *box, int32_t *min, int32_t *max );    /* of the contents */

/* TABLE.C */
void  table_layout( LAYOUT *lay, BOX *box, int32_t cb_w, int32_t cb_h, int32_t force_w );
void  table_intrinsic( LAYOUT *lay, BOX *box, int32_t *min, int32_t *max );

/* FLEX.C: the insides of a flex box whose width is set -> the height
   of its contents.  "inner_h" is the height its contents have to fill,
   -1 when that is up to them. */
int32_t flex_layout( LAYOUT *lay, BOX *box, int32_t inner_h );
void  flex_intrinsic( LAYOUT *lay, BOX *box, int32_t *min, int32_t *max );      /* of the contents */

#endif
