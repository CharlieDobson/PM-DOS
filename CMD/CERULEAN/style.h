/*
 * STYLE.H - what an element looks like once every sheet has had its
 * say: the cascade, inheritance, and lengths turned into pixels
 * (STYLE.C).  The boxes are made from this and nothing else.
 *
 * A STYLE IS IN TWO PARTS.  What a child takes from its parent when it
 * says nothing - color, the font, how text is set - is an INHERIT, and
 * a child that changes none of it POINTS AT ITS PARENT'S: most elements
 * do, and so most of a page's text shares a handful of them.  What is
 * the element's own - its box - is the STYLE itself.
 *
 * Styles live in an arena of their own, apart from the tree's: when
 * the screen changes size, or the pointer moves onto something a rule
 * waits for, the styles go and are worked out again, and the tree
 * stays.
 *
 * KEYWORDS ARE KEPT AS CSS.H's KW_* numbers: display is KW_block,
 * KW_flex...; there is no second set of names to keep in step.
 */
#ifndef STYLE_H
#define STYLE_H

#include "css.h"

/* ------------------------------------------------------------------ */
/* a length the layout can use                                         */
/* ------------------------------------------------------------------ */
enum {
    L_LEN,              /* px, plus pct of whatever the property is a percentage of */
    L_AUTO, L_NONE, L_NORMAL, L_CONTENT,
    L_MIN_CONTENT, L_MAX_CONTENT, L_FIT_CONTENT,
    L_NUMBER,           /* line-height: px is a 16.16 multiple of the type size */
    L_KEYWORD           /* vertical-align: px is a KW_* */
};

#define PCT_ONE         32      /* CLEN.pct counts 1/32 of a percent */

typedef struct {
    int32_t px;         /* whole pixels */
    int16_t pct;
    uint8_t kind;       /* L_* */
} CLEN;

/* a length against what its percentage is of: pixels.  Only L_LEN has
   an answer; the others give 0. */
int32_t clen_px( const CLEN *len, int32_t base );
#define clen_is_len( len )      ((len)->kind == L_LEN)
#define clen_has_pct( len )     ((len)->kind == L_LEN && (len)->pct != 0)

/* ------------------------------------------------------------------ */
/* custom properties                                                   */
/* ------------------------------------------------------------------ */
typedef struct VARS {
    const struct VARS *up;      /* what the parent had */
    unsigned int       count;
    const CUSTOM     **items;   /* the element's own */
} VARS;

/* ------------------------------------------------------------------ */
/* the inherited part                                                  */
/* ------------------------------------------------------------------ */
#define DECO_UNDERLINE  0x01
#define DECO_OVERLINE   0x02
#define DECO_THROUGH    0x04

typedef struct INHERIT {
    uint32_t    color;          /* 0xAARRGGBB */
    const char *fonts;          /* families in order, each ended by a NUL, the list by another */
    FIX         font_size;      /* pixels */
    uint16_t    font_weight;    /* 100 to 900 */
    uint8_t     font_italic;
    uint8_t     visibility;     /* KW_visible, KW_hidden, KW_collapse */
    CLEN        line_height;    /* L_NORMAL, L_NUMBER or L_LEN */
    CLEN        text_indent;
    uint8_t     text_align;     /* KW_left, KW_right, KW_center, KW_justify, KW_start */
    uint8_t     align_blocks;   /* <center>, align=: blocks inside are set like the text */
    uint8_t     text_transform, white_space, word_break, overflow_wrap;
    uint8_t     list_style_type, list_style_position;
    uint8_t     cursor, border_collapse, caption_side;
    uint8_t     decorations;    /* DECO_*: the element's and what those around it pass down */
    uint32_t    deco_color;
    const char *list_marker;    /* list-style-type: "x", or NULL */
    int16_t     letter_spacing, word_spacing;
    int16_t     border_spacing_h, border_spacing_v;
    uint32_t    fill, stroke;   /* an SVG's; alpha 0 is none */
    int16_t     stroke_width;
    const VARS *vars;
} INHERIT;

/* ------------------------------------------------------------------ */
/* the element's own                                                   */
/* ------------------------------------------------------------------ */
#define Z_AUTO          0x7FFFFFFFL

enum { SIDE_TOP, SIDE_RIGHT, SIDE_BOTTOM, SIDE_LEFT };

typedef struct STYLE {
    const INHERIT *inh;
    uint8_t     display;        /* KW_none, KW_block, KW_inline, KW_flex, KW_table_cell... */
    uint8_t     position;       /* KW_static, KW_relative, KW_absolute, KW_fixed, KW_sticky */
    uint8_t     floats;         /* KW_none, KW_left, KW_right */
    uint8_t     clear;          /* KW_none, KW_left, KW_right, KW_both */
    uint8_t     box_sizing;     /* KW_content_box, KW_border_box */
    uint8_t     overflow_x, overflow_y;
    uint8_t     opacity;        /* 0 to 255 */
    CLEN        inset[4];       /* top, right, bottom, left */
    CLEN        width, height, min_width, min_height, max_width, max_height;
    CLEN        margin[4], padding[4];
    int16_t     border_width[4];
    uint8_t     border_style[4];
    uint32_t    border_color[4];
    int32_t     z_index;        /* or Z_AUTO */

    uint32_t    background_color;
    uint32_t    background_gradient;    /* the one color a gradient is drawn as; alpha 0 for none */
    const char *background_image;       /* as the sheet wrote it, or NULL */
    uint8_t     background_repeat;
    CLEN        background_x, background_y;

    uint8_t     text_decoration;        /* DECO_*: what this element asks for */
    uint8_t     text_overflow;
    uint8_t     table_layout;
    uint32_t    text_decoration_color;
    CLEN        vertical_align;         /* L_KEYWORD, or L_LEN: raised by so much */
    const CONTENT *content;             /* what ::before or ::after says; NULL */

    uint8_t     flex_direction, flex_wrap, justify_content;
    uint8_t     align_items, align_self, align_content;
    int16_t     order;
    FIX         flex_grow, flex_shrink;
    CLEN        flex_basis, row_gap, column_gap;
} STYLE;

/* ------------------------------------------------------------------ */
/* working the styles out                                              */
/* ------------------------------------------------------------------ */
#define SHEETS_MAX      32

typedef struct STYLER {
    DOC         *doc;
    SHEET       *sheets[SHEETS_MAX];    /* the page's, in the order it names them */
    unsigned int nsheets;
    int          width, height;         /* of the window the page is shown in */
    MATCHCTX     match;
    ARENA       *arena;                 /* where the styles go: style_document makes it */
    /* what style_document reports */
    unsigned int elements;              /* that got a style */
    unsigned int shared;                /* ...whose inherited part is their parent's */
} STYLER;

/* the sheet every page starts from: made on first use, kept */
SHEET *style_ua_sheet( void );
void   style_done( void );              /* that sheet given back, at the program's end */

/* Every element's style, from nothing: node->style, ->before and
   ->after are set for the whole tree (NULL under a "display: none").
   The arena the styles are in is styler->arena - set before anything
   else is done, so that whoever catches memory running out can free
   it - and the caller's to free (after which no node->style may be
   used). */
void   style_document( STYLER *styler );

/* a style for a box the layout makes up: nothing of its own but
   "display", and its text set as "like"'s is */
STYLE *style_anonymous( ARENA *arena, const STYLE *like, int display );

/* the text of a ::before or ::after, into "out": its content's strings
   and attributes joined */
void   style_content_text( const NODE *node, const STYLE *style, BUF *out );

#endif
