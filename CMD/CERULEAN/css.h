/*
 * CSS.H - style sheets: what a sheet is once it has been read
 * (CSSPARSE.C, CSSPROP.C), how a rule is matched to an element
 * (CSSSEL.C), and what an element's style comes to when every sheet
 * has had its say (STYLE.C).
 *
 * A SHEET IS READ ONCE and kept in an arena of its own, because every
 * page of a site names the same one: SHEET.  Nothing in it depends on
 * the page or the screen - lengths are still "2.5rem", and a rule
 * under "@media (max-width: 600px)" is there with its condition - so
 * the same SHEET serves every page, at any width.
 *
 * AN ELEMENT'S STYLE is worked out from the sheets for one page at one
 * width: STYLE, every property a number or a pointer, lengths in
 * pixels.  That is what the layout reads.
 *
 * Numbers with fractions are 16.16 (FIX) and there is no floating
 * point.
 */
#ifndef CSS_H
#define CSS_H

#include "dom.h"

/* ------------------------------------------------------------------ */
/* properties                                                          */
/* ------------------------------------------------------------------ */
enum {
    P_NONE,
    P_DISPLAY, P_POSITION, P_FLOAT, P_CLEAR, P_VISIBILITY, P_BOX_SIZING,
    P_TOP, P_RIGHT, P_BOTTOM, P_LEFT,
    P_WIDTH, P_HEIGHT, P_MIN_WIDTH, P_MIN_HEIGHT, P_MAX_WIDTH, P_MAX_HEIGHT,
    P_MARGIN_TOP, P_MARGIN_RIGHT, P_MARGIN_BOTTOM, P_MARGIN_LEFT,
    P_PADDING_TOP, P_PADDING_RIGHT, P_PADDING_BOTTOM, P_PADDING_LEFT,
    P_BORDER_TOP_WIDTH, P_BORDER_RIGHT_WIDTH, P_BORDER_BOTTOM_WIDTH, P_BORDER_LEFT_WIDTH,
    P_BORDER_TOP_STYLE, P_BORDER_RIGHT_STYLE, P_BORDER_BOTTOM_STYLE, P_BORDER_LEFT_STYLE,
    P_BORDER_TOP_COLOR, P_BORDER_RIGHT_COLOR, P_BORDER_BOTTOM_COLOR, P_BORDER_LEFT_COLOR,
    P_COLOR, P_BACKGROUND_COLOR, P_BACKGROUND_IMAGE, P_BACKGROUND_REPEAT,
    P_BACKGROUND_POSITION_X, P_BACKGROUND_POSITION_Y, P_BACKGROUND_GRADIENT,
    P_FONT_FAMILY, P_FONT_SIZE, P_FONT_WEIGHT, P_FONT_STYLE, P_LINE_HEIGHT,
    P_TEXT_ALIGN, P_TEXT_DECORATION_LINE, P_TEXT_DECORATION_COLOR, P_TEXT_TRANSFORM,
    P_TEXT_INDENT, P_WHITE_SPACE, P_VERTICAL_ALIGN, P_LETTER_SPACING, P_WORD_SPACING,
    P_WORD_BREAK, P_OVERFLOW_WRAP, P_TEXT_OVERFLOW,
    P_OVERFLOW_X, P_OVERFLOW_Y, P_OPACITY, P_Z_INDEX,
    P_LIST_STYLE_TYPE, P_LIST_STYLE_POSITION,
    P_CONTENT,
    P_BORDER_COLLAPSE, P_BORDER_SPACING_H, P_BORDER_SPACING_V, P_TABLE_LAYOUT, P_CAPTION_SIDE,
    P_FLEX_DIRECTION, P_FLEX_WRAP, P_JUSTIFY_CONTENT, P_ALIGN_ITEMS, P_ALIGN_SELF,
    P_ALIGN_CONTENT, P_FLEX_GROW, P_FLEX_SHRINK, P_FLEX_BASIS, P_ORDER, P_ROW_GAP, P_COLUMN_GAP,
    P_CURSOR, P_FILL, P_STROKE, P_STROKE_WIDTH,
    P_CUSTOM,                   /* "--name: anything": the value is a CUSTOM */
    P_PENDING,                  /* a value with var() in it: a PENDING, read again when the variables are known */
    P_COUNT
};

/* ------------------------------------------------------------------ */
/* keywords                                                            */
/* ------------------------------------------------------------------ */
#define KEYWORD_LIST( K, K2 ) \
    K( none ) K( auto ) K( normal ) K( inherit ) K( initial ) K( unset ) K( revert ) \
    K( block ) K( inline ) K2( inline_block, "inline-block" ) K2( list_item, "list-item" ) \
    K( table ) K2( inline_table, "inline-table" ) K2( table_row_group, "table-row-group" ) \
    K2( table_header_group, "table-header-group" ) K2( table_footer_group, "table-footer-group" ) \
    K2( table_row, "table-row" ) K2( table_cell, "table-cell" ) K2( table_column, "table-column" ) \
    K2( table_column_group, "table-column-group" ) K2( table_caption, "table-caption" ) \
    K( flex ) K2( inline_flex, "inline-flex" ) K( grid ) K2( inline_grid, "inline-grid" ) \
    K( contents ) K2( flow_root, "flow-root" ) \
    K( static ) K( relative ) K( absolute ) K( fixed ) K( sticky ) \
    K( left ) K( right ) K( both ) K( center ) K( justify ) K( start ) K( end ) \
    K( top ) K( bottom ) K( middle ) K( baseline ) K( sub ) K( super ) \
    K2( text_top, "text-top" ) K2( text_bottom, "text-bottom" ) \
    K( visible ) K( hidden ) K( scroll ) K( clip ) K( collapse ) K( separate ) \
    K( solid ) K( dashed ) K( dotted ) K( double ) K( groove ) K( ridge ) K( inset ) K( outset ) \
    K( thin ) K( medium ) K( thick ) \
    K( bold ) K( bolder ) K( lighter ) K( italic ) K( oblique ) \
    K( underline ) K( overline ) K2( line_through, "line-through" ) K( blink ) \
    K( uppercase ) K( lowercase ) K( capitalize ) \
    K( nowrap ) K( pre ) K2( pre_wrap, "pre-wrap" ) K2( pre_line, "pre-line" ) \
    K2( break_spaces, "break-spaces" ) K2( break_word, "break-word" ) K2( break_all, "break-all" ) \
    K( anywhere ) K2( keep_all, "keep-all" ) K( ellipsis ) \
    K( disc ) K( circle ) K( square ) K( decimal ) K2( decimal_leading_zero, "decimal-leading-zero" ) \
    K2( lower_alpha, "lower-alpha" ) K2( upper_alpha, "upper-alpha" ) \
    K2( lower_latin, "lower-latin" ) K2( upper_latin, "upper-latin" ) \
    K2( lower_roman, "lower-roman" ) K2( upper_roman, "upper-roman" ) \
    K2( disclosure_open, "disclosure-open" ) K2( disclosure_closed, "disclosure-closed" ) \
    K( inside ) K( outside ) \
    K( row ) K2( row_reverse, "row-reverse" ) K( column ) K2( column_reverse, "column-reverse" ) \
    K( wrap ) K2( wrap_reverse, "wrap-reverse" ) \
    K2( flex_start, "flex-start" ) K2( flex_end, "flex-end" ) \
    K2( space_between, "space-between" ) K2( space_around, "space-around" ) \
    K2( space_evenly, "space-evenly" ) K( stretch ) \
    K2( border_box, "border-box" ) K2( content_box, "content-box" ) K2( padding_box, "padding-box" ) \
    K( repeat ) K2( repeat_x, "repeat-x" ) K2( repeat_y, "repeat-y" ) K2( no_repeat, "no-repeat" ) \
    K( pointer ) K( default ) K( text ) \
    K2( xx_small, "xx-small" ) K2( x_small, "x-small" ) K( small ) K( large ) \
    K2( x_large, "x-large" ) K2( xx_large, "xx-large" ) K2( xxx_large, "xxx-large" ) \
    K( smaller ) K( larger ) \
    K( content ) K2( min_content, "min-content" ) K2( max_content, "max-content" ) \
    K2( fit_content, "fit-content" ) \
    K( transparent ) K( currentcolor ) \
    K( serif ) K2( sans_serif, "sans-serif" ) K( monospace ) K( cursive ) K( fantasy ) \
    K2( system_ui, "system-ui" ) \
    K2( open_quote, "open-quote" ) K2( close_quote, "close-quote" ) \
    K2( no_open_quote, "no-open-quote" ) K2( no_close_quote, "no-close-quote" ) \
    K2( match_parent, "match-parent" ) K( cover ) K( contain ) \
    K2( self_start, "self-start" ) K2( self_end, "self-end" ) \
    K( caption ) K( icon ) K( menu ) K2( message_box, "message-box" ) \
    K2( small_caption, "small-caption" ) K2( status_bar, "status-bar" ) \
    K2( small_caps, "small-caps" ) K( wavy ) K( all ) K( screen ) K( print ) K( not ) K( only ) \
    K( and ) K( or )

enum {
#define KW_K( name )            KW_##name,
#define KW_K2( name, text )     KW_##name,
    KEYWORD_LIST( KW_K, KW_K2 )
#undef KW_K
#undef KW_K2
    KW_COUNT
};

int   keyword_find( const char *text, unsigned int len );      /* KW_*, or -1 */
const char *keyword_text( int keyword );

/* ------------------------------------------------------------------ */
/* a declaration: one property and its value, as the sheet wrote it    */
/* ------------------------------------------------------------------ */
enum {
    VT_KEYWORD,                 /* value: KW_* */
    VT_LENGTH,                  /* value: FIX, in "unit" */
    VT_NUMBER,                  /* value: FIX */
    VT_INTEGER,                 /* value: as it is */
    VT_COLOR,                   /* value: 0xAARRGGBB, AA 255 for solid */
    VT_STRING,                  /* ptr: the characters */
    VT_URL,                     /* ptr: as written, not yet made whole */
    VT_CALC,                    /* ptr: a CALC */
    VT_FONTS,                   /* ptr: names, each ended by a NUL, the list by another */
    VT_CONTENT,                 /* ptr: a CONTENT chain */
    VT_CUSTOM,                  /* ptr: a CUSTOM */
    VT_PENDING                  /* ptr: a PENDING */
};

enum { U_PX, U_EM, U_REM, U_PCT, U_VW, U_VH, U_VMIN, U_VMAX, U_EX, U_CH };

typedef struct {
    uint8_t  prop;              /* P_* */
    uint8_t  important;
    uint8_t  type;              /* VT_* */
    uint8_t  unit;              /* U_* for VT_LENGTH */
    union {
        int32_t     num;
        uint32_t    color;
        const void *ptr;
    } value;
} DECL;

/* calc() with nothing but lengths and percentages in it comes to so
   many of each unit */
typedef struct {
    FIX px, pct, em, rem, vw, vh;
} CALC;

enum { CI_STRING, CI_ATTR, CI_OPEN_QUOTE, CI_CLOSE_QUOTE };
typedef struct CONTENT {
    uint8_t         kind;       /* CI_* */
    ATOM            attr;       /* CI_ATTR */
    const char     *text;       /* CI_STRING */
    struct CONTENT *next;
} CONTENT;

typedef struct {
    ATOM        name;           /* "--name" */
    const char *text;           /* its value, trimmed */
} CUSTOM;

typedef struct {
    uint16_t    def;            /* which entry of the property table the name was */
    const char *text;           /* the value as written, var() and all */
} PENDING;

/* ------------------------------------------------------------------ */
/* selectors                                                           */
/* ------------------------------------------------------------------ */
enum {
    ST_TAG, ST_ID, ST_CLASS,
    ST_ATTR,                    /* [name]: "op" is AO_* */
    ST_NOT, ST_IS,              /* :not( list ), :is( list ): "sub" */
    ST_NTH,                     /* :nth-child and its kin: "op" is NK_*, "nth_a" n + "nth_b" */
    ST_PSEUDO                   /* a plain pseudo-class: "op" is PC_* */
};

enum { AO_HAS, AO_EQ, AO_WORD, AO_DASH, AO_BEGINS, AO_ENDS, AO_CONTAINS };
#define AO_NOCASE       0x80    /* [name=value i]: added to the AO_* */
enum { NK_CHILD, NK_LAST_CHILD, NK_OF_TYPE, NK_LAST_OF_TYPE };
enum {
    PC_ROOT, PC_EMPTY, PC_FIRST_CHILD, PC_LAST_CHILD, PC_ONLY_CHILD,
    PC_FIRST_OF_TYPE, PC_LAST_OF_TYPE, PC_ONLY_OF_TYPE,
    PC_LINK, PC_VISITED, PC_ANY_LINK, PC_HOVER, PC_ACTIVE, PC_FOCUS, PC_FOCUS_WITHIN,
    PC_TARGET, PC_CHECKED, PC_DISABLED, PC_ENABLED, PC_PLACEHOLDER_SHOWN,
    PC_NEVER,                   /* known, and not so here: :invalid, :fullscreen... */
    PC_ALWAYS                   /* :defined, :valid... */
};

enum { CB_NONE, CB_DESCENDANT, CB_CHILD, CB_ADJACENT, CB_SIBLING };
enum { PE_NONE, PE_BEFORE, PE_AFTER, PE_NEVER };
#define PE_ANY          0xFF    /* to sheet_match: the element's rules and its pseudo-elements' alike */

struct SELECTOR;

/* sixteen bytes, because a big sheet has tens of thousands */
typedef struct SIMPLE {
    uint8_t         kind;       /* ST_* */
    uint8_t         op;
    ATOM            name;       /* the tag, id, class or attribute */
    int16_t         nth_a, nth_b;
    union {
        const char      *value; /* ST_ATTR: what it is compared with, or NULL */
        struct SELECTOR *sub;   /* ST_NOT, ST_IS; ST_NTH's "of", or NULL */
    } arg;
    struct SIMPLE  *next;       /* the next test of the same element */
} SIMPLE;

typedef struct COMPOUND {
    SIMPLE          *tests;     /* NULL: anything ("*") */
    uint8_t          combinator;        /* CB_*: what the compound to the LEFT is to this one */
    struct COMPOUND *left;
} COMPOUND;

typedef struct SELECTOR {
    COMPOUND        *subject;   /* the rightmost compound: the element the rule styles */
    uint32_t         specificity;       /* ids << 16 | classes << 8 | tags */
    uint8_t          pseudo;    /* PE_* */
    struct SELECTOR *next;      /* inside :not() and :is(): the next of the list */
} SELECTOR;

/* ------------------------------------------------------------------ */
/* media queries                                                       */
/* ------------------------------------------------------------------ */
enum { MF_MIN_WIDTH, MF_MAX_WIDTH, MF_WIDTH, MF_MIN_HEIGHT, MF_MAX_HEIGHT, MF_HEIGHT,
       MF_MIN_ASPECT, MF_MAX_ASPECT, MF_ASPECT,         /* the value is width / height */
       MF_TRUE, MF_FALSE };

typedef struct MFEATURE {
    uint8_t          kind;      /* MF_* */
    FIX              value;     /* pixels: an em is 16 in a query, whatever the page says */
    struct MFEATURE *next;      /* and this */
} MFEATURE;

typedef struct MQUERY {
    uint8_t        negate;      /* "not" */
    uint8_t        never;       /* a query not understood: it does not hold, "not" or no */
    MFEATURE      *features;
    struct MQUERY *next;        /* or this */
} MQUERY;

typedef struct MEDIA {
    MQUERY       *queries;      /* NULL: always */
    struct MEDIA *outer;        /* the @media this one is inside, which must hold too */
    int16_t       width_seen;   /* the answer for a width, remembered */
    int16_t       height_seen;
    int8_t        answer;
} MEDIA;

/* ------------------------------------------------------------------ */
/* a sheet                                                             */
/* ------------------------------------------------------------------ */
typedef struct RULE {
    SELECTOR    *selector;
    const DECL  *decls;         /* shared by every selector of the rule's list */
    uint16_t     ndecls;
    ATOM         key;           /* the id, class, attribute or tag it is filed under */
    uint32_t     order;         /* where it stood in the sheet */
    MEDIA       *media;         /* NULL: always */
    struct RULE *next;          /* the next with the same key */
} RULE;

#define SHEET_HASH      256

typedef struct IMPORT {
    const char    *url;
    MEDIA         *media;
    struct IMPORT *next;
} IMPORT;

/* "@font-face": a font the sheet offers */
typedef struct FONTFACE {
    const char      *family;    /* in lower case */
    const char      *src;       /* its "src", as written */
    uint8_t          bold, italic;
    struct FONTFACE *next;
} FONTFACE;

typedef struct SHEET {
    ARENA   *arena;
    RULE    *by_id[SHEET_HASH];         /* rules whose subject names an id... */
    RULE    *by_class[SHEET_HASH];      /* ...no id but a class... */
    RULE    *by_attr[SHEET_HASH];       /* ...neither but an attribute... */
    RULE    *by_tag[SHEET_HASH];        /* ...none of those but a tag... */
    RULE    *any;                       /* ...and the rest */
    IMPORT  *imports;
    FONTFACE *faces;
    unsigned int nrules;
    unsigned int dropped;               /* rules with a selector or values not understood */
    int      has_hover;                 /* some rule waits for :hover */
} SHEET;

/* A sheet from "len" bytes of CSS (UTF-8).  Never NULL; memory running
   out leaves through the trap with the arena in *arena_out, as
   html_parse does. */
SHEET *sheet_parse( const char *text, unsigned int len, ARENA **arena_out );
void   sheet_free( SHEET *sheet );

/* The declarations of a style="" attribute, into "arena": how many,
   and *decls. */
unsigned int css_parse_inline( ARENA *arena, const char *text, unsigned int len, const DECL **decls );

/* One declaration - "name: value" already split - into "out" (room for
   "max"): how many it made (a shorthand makes several), 0 for a
   property or a value that is not understood. */
unsigned int css_parse_decl( ARENA *arena, const char *name, unsigned int name_len,
                             const char *value, unsigned int value_len, int important,
                             DECL *out, unsigned int max );

/* the same for a PENDING whose var()s have been filled in */
unsigned int css_parse_pending( ARENA *arena, unsigned int def, const char *value, unsigned int value_len,
                                int important, DECL *out, unsigned int max );

/* a color as an attribute writes it - "#369", "red", and the old
   "FF8800" with nothing in front: 1 and *color (0xFFRRGGBB) if it is one */
int   css_parse_color( const char *text, unsigned int len, uint32_t *color );

/* does the condition hold for a screen of this many pixels? */
int   media_holds( MEDIA *media, int width, int height );

/* a selector list ("a, b > c") into the arena: the first of a chain
   through "next", or NULL when any of the list is not understood */
SELECTOR *css_parse_selectors( ARENA *arena, const char *text, unsigned int len );

/* the text between "@media" and the brace into a MEDIA inside "outer" */
MEDIA *css_parse_media( ARENA *arena, const char *text, unsigned int len, MEDIA *outer );

/* ------------------------------------------------------------------ */
/* matching                                                            */
/* ------------------------------------------------------------------ */

/* what a pseudo-class needs to know that the tree does not say */
typedef struct {
    const char *target;         /* the page address's "#part", without the '#'; NULL */
    NODE       *focus;
} MATCHCTX;

int   selector_matches( const SELECTOR *selector, const NODE *node, const MATCHCTX *ctx );
/* before a pass over a page with sheet_match: what the pass before
   found out about siblings is of another tree */
void  selector_forget( void );

/* Every rule of the sheet whose selector fits the element, with the
   pseudo-element asked for (PE_NONE for the element itself, PE_ANY for
   the element's and its pseudo-elements' together), into
   "found" (room for "max"): how many.  Rules under an @media that does
   not hold are left out. */
unsigned int sheet_match( SHEET *sheet, const NODE *node, int pseudo, const MATCHCTX *ctx,
                          int width, int height, const RULE **found, unsigned int max );

#endif
