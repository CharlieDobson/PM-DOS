/*
 * BOX.H - a page as rectangles: the boxes the styled tree makes, where
 * each one goes, and the drawing of them.
 *
 *   BOXTREE.C   the boxes, from the tree and its styles
 *   LAYOUT.C    blocks, floats, what is positioned, sizes
 *   INLINE.C    text and what sits in it, broken into lines
 *   TABLE.C     tables
 *   FLEX.C      flex boxes
 *   PAINT.C     the drawing, and what is under a point
 *
 * Everything is whole pixels.  Boxes, lines and the text they draw
 * live in the layout's arena and go with it: when the window changes
 * size, or the styles are worked out again, the layout is thrown away
 * and made from nothing.
 *
 * WHERE A BOX IS.  x and y are the corner of the box's border, counted
 * from the corner of the border of its HOLDER: the nearest box above
 * it that is not a piece of a line of text (box_holder).  For a block
 * inside a block that is simply its parent.
 */
#ifndef BOX_H
#define BOX_H

#include "dom.h"
#include "style.h"
#include "font.h"

enum {
    BK_BLOCK,           /* holds blocks, or lines (BF_INLINES): a block, a table and its parts,
                           a flex box, an inline-block */
    BK_INLINE,          /* an element in a line: <b>, <a>, <span> */
    BK_TEXT,
    BK_BREAK,           /* <br> */
    BK_REPLACED,        /* a thing with a size of its own: a picture, a form control */
    BK_MARKER           /* a list item's bullet or number */
};

#define BF_INLINES      0x0001  /* a BK_BLOCK whose contents are set in lines */
#define BF_ANON         0x0002  /* made by the layout: no element of its own */
#define BF_PSEUDO       0x0004  /* what ::before or ::after added */
#define BF_FLOAT        0x0008
#define BF_ABS          0x0010  /* position: absolute or fixed */
#define BF_BFC          0x0020  /* floats inside it stay inside it */
#define BF_INTRINSIC    0x0040  /* min_w and max_w are known */
#define BF_OUTSIDE      0x0080  /* a marker that hangs to the left of its item */
#define BF_CLIP         0x0100  /* what sticks out of it is not drawn */
#define BF_AFTER        0x0200  /* a BF_PSEUDO that is the ::after */
#define BF_LAID         0x0400  /* it has been given a size */
#define BF_NOLEFT       0x0800  /* a cell of a table with collapsed borders: the border on */
#define BF_NOTOP        0x1000  /* this side is its neighbor's to draw */
#define BF_NORIGHT      0x2000
#define BF_NOBOTTOM     0x4000

typedef struct BOX BOX;
typedef struct LINE LINE;
typedef struct FRAG FRAG;

struct BOX {
    uint8_t      kind;          /* BK_* */
    uint8_t      display;       /* KW_block, KW_inline_block, KW_table_cell... as it is laid out */
    uint16_t     flags;         /* BF_* */
    NODE        *node;          /* the element or text it is for; NULL for BF_ANON */
    const STYLE *style;         /* never NULL: a text's is its element's */
    BOX         *parent, *first, *last, *next;

    int32_t      x, y, w, h;    /* the border's rectangle */
    int32_t      mar[4];        /* SIDE_*: as used - top and bottom are what is left after collapsing */
    int16_t      pad[4], bor[4];
    int32_t      top, bottom;   /* everything drawn in it or under it is between these, from its y */

    FONT        *font;          /* its text's, or a block's own (the least a line is) */
    LINE        *lines;         /* BF_INLINES */
    int32_t      min_w, max_w;  /* BF_INTRINSIC: the least and the most its border need be wide */
    int32_t      baseline;      /* of its first line, from its top; -1 for none */

    union {
        struct {                /* BK_TEXT, BK_MARKER: what is drawn */
            const char *chars;
            uint32_t    len;
        } text;
        struct {                /* BK_REPLACED */
            void    *image;     /* the picture, when there is one (IMAGE.C) */
            int32_t  natural_w, natural_h;      /* 0 when it has none */
        } obj;
        struct {                /* a table's cell */
            uint16_t col, row, colspan, rowspan;
        } cell;
        struct TABLEINFO *grid; /* a table: its rows and columns (TABLE.C) */
    } u;
};

/* a line of text in a block.  x, y: from the block's border corner. */
struct LINE {
    LINE    *next;
    FRAG    *frags;
    int32_t  x, y, w, h;
    int32_t  baseline;          /* from y */
};

enum {
    FR_TEXT,            /* "len" bytes of box->u.text.chars from "start" */
    FR_INLINE,          /* the piece of a BK_INLINE that is on this line: its background and border */
    FR_BOX              /* a box that sits in the line whole: it has its own x and y */
};

#define FF_FIRST        0x01    /* FR_INLINE: the element starts on this line */
#define FF_LAST         0x02    /* ...and ends on it */

struct FRAG {
    FRAG    *next;
    BOX     *box;
    uint8_t  kind;              /* FR_* */
    uint8_t  flags;             /* FF_* */
    int16_t  rise;              /* how far above the line's baseline its own is */
    int32_t  x, w;              /* from the block's border corner */
    uint32_t start, len;        /* FR_TEXT */
};

typedef struct LAYOUT {
    /* what the caller gives */
    DOC         *doc;
    void        *owner;         /* whose page fonts these are (FONT.H) */
    int          view_w, view_h;        /* the window the page is shown in */

    /* what layout_document makes */
    ARENA       *arena;         /* set before anything else is done; the caller's to free */
    BOX         *root;          /* NULL for a page with nothing to show */
    int32_t      doc_w, doc_h;  /* how far the page reaches */
    uint32_t     canvas;        /* the color behind everything, 0x00RRGGBB */
    const STYLE *canvas_back;   /* whose background is behind everything: its own box
                                   paints neither the color nor the picture.  NULL: none */
    unsigned int boxes, lines;  /* how many, for the curious */

    /* LAYOUT.C's own */
    struct PENDING_ABS *pending;
    BOX         *positioned;    /* the box that holds what is positioned now */
    unsigned int laid;          /* boxes laid out so far, those laid out again counted again */
} LAYOUT;

/* The boxes of lay->doc, whose styles are worked out already, placed
   for a window lay->view_w wide.  Memory running out leaves through
   the trap (CBASE.H); lay->arena is what to free. */
void  layout_document( LAYOUT *lay );

/* The part of the page that shows through a window: the page's point
   (scroll_x, scroll_y) is drawn at the screen's (screen_x, screen_y),
   and only what is inside the clip rectangle as it is set now (DISP.H)
   is drawn - the caller sets it to the window, or to the part of it
   that needs drawing, and sets it back afterwards. */
void  paint_document( const LAYOUT *lay, int screen_x, int screen_y, int32_t scroll_x, int32_t scroll_y,
                      int clip_x0, int clip_y0, int clip_x1, int clip_y1 );

/*
 * PICTURES ARE THE PAGE'S (PAGE.C), and the page is the layout's
 * "owner"; with no owner there are none.
 *
 * picture_for: the picture an <img> shows, or NULL, and its own size
 * when that is known (else 0 and 0).
 * picture_draw: it drawn to fill the rectangle x, y, w, h of the
 * screen, cut to x0, y0 - x1, y1.  0 when its pixels are not there to
 * draw: the caller draws the words that stand for it.
 * backdrop_draw: a style's background picture over the rectangle,
 * which is the box's padding and contents, cut likewise.
 */
void *picture_for( void *owner, NODE *node, int32_t *width, int32_t *height );
int   picture_draw( void *owner, void *image, int x, int y, int w, int h, int x0, int y0, int x1, int y1 );
void  backdrop_draw( void *owner, const STYLE *style, int x, int y, int w, int h, int x0, int y0, int x1, int y1 );

/* the box drawn on top at a point of the page; NULL for none */
BOX  *layout_hit( const LAYOUT *lay, int32_t x, int32_t y );

/* FORMS: where the caret of a field or a text area is on the page and
   how high, once its text has been moved in its box so that the caret
   shows; 0 when the control has no box, or nothing has been done to it
   yet.  control_point: the bytes of its text before the place nearest
   a point of the page. */
int   control_caret( LAYOUT *lay, NODE *node, int32_t *x, int32_t *y, int32_t *h );
unsigned int control_point( LAYOUT *lay, NODE *node, int32_t x, int32_t y );

/* where a box is on the page */
void  box_place( const BOX *box, int32_t *x, int32_t *y );
BOX  *box_holder( const BOX *box );

#endif
