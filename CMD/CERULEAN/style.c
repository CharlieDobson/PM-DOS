/*
 * STYLE.C - every element's style worked out: which declarations reach
 * it (the cascade), what it takes from its parent, and each value made
 * into something the layout can use (STYLE.H).
 *
 * THE ORDER OF THE CASCADE, weakest first:
 *
 *      Cerulean's own sheet (ua_css below)
 *      what HTML's attributes say (bgcolor, width, align...)
 *      the page's sheets, by weight of selector, then by place
 *      the element's style=""
 *      the page's "!important"s, then style=""'s
 *      Cerulean's own "!important"s
 *
 * and a declaration that says "revert" gives the property back to the
 * first two.
 *
 * ONE ELEMENT AT A TIME, parent before child; nothing is kept between
 * elements but the styles themselves, so the working arrays here are
 * static and the stack stays shallow however deep the page is.
 */
#include "style.h"
#include "cssint.h"

/* ------------------------------------------------------------------ */
/* Cerulean's own sheet                                                */
/* ------------------------------------------------------------------ */
static const char ua_css[] =
    "html,body,address,article,aside,blockquote,center,dd,details,dialog,dir,div,dl,dt,fieldset,"
    "figcaption,figure,footer,form,h1,h2,h3,h4,h5,h6,header,hgroup,hr,legend,listing,main,menu,nav,"
    "ol,p,plaintext,pre,search,section,summary,ul,xmp,optgroup,option,frameset,frame{display:block}"
    "head,link,meta,script,style,title,base,template,area,param,datalist,source,track,rp,noembed,"
    "noframes,[hidden],dialog:not([open]),input[type=hidden]{display:none}"
    "details:not([open])>:not(summary){display:none}"
    "body{margin:8px}"
    "p,dl,blockquote,figure,listing,plaintext,pre,xmp,ul,ol,dir,menu{margin-top:1em;margin-bottom:1em}"
    "blockquote,figure{margin-left:40px;margin-right:40px}"
    "dd{margin-left:40px}"
    "ul,ol,dir,menu{padding-left:40px}"
    "ul,dir,menu{list-style-type:disc}"
    "ol{list-style-type:decimal}"
    "ul ul,ol ul,ul dir,ul menu{list-style-type:circle}"
    "ul ul ul,ul ol ul,ol ul ul,ol ol ul{list-style-type:square}"
    "ul ul,ul ol,ol ul,ol ol,dl dl,ul dl,ol dl,dl ul,dl ol{margin-top:0;margin-bottom:0}"
    "li{display:list-item}"
    "summary{cursor:pointer}"
    "h1{font-size:2em;margin:.67em 0;font-weight:bold}"
    "h2{font-size:1.5em;margin:.83em 0;font-weight:bold}"
    "h3{font-size:1.17em;margin:1em 0;font-weight:bold}"
    "h4{margin:1.33em 0;font-weight:bold}"
    "h5{font-size:.83em;margin:1.67em 0;font-weight:bold}"
    "h6{font-size:.67em;margin:2.33em 0;font-weight:bold}"
    "b,strong,th,dt{font-weight:bold}"
    "i,em,cite,var,dfn,address{font-style:italic}"
    "u,ins{text-decoration:underline}"
    "s,strike,del{text-decoration:line-through}"
    "code,kbd,samp,tt,pre,listing,plaintext,xmp{font-family:monospace;font-size:13px}"
    "pre,listing,plaintext,xmp{white-space:pre}"
    "nobr{white-space:nowrap}"
    "big{font-size:larger}"
    "small{font-size:smaller}"
    "sub{vertical-align:sub;font-size:smaller}"
    "sup{vertical-align:super;font-size:smaller}"
    "center{text-align:center}"
    "mark{background-color:#ff0;color:#000}"
    "abbr[title]{text-decoration:underline}"
    "hr{border:1px inset #808080;margin:.5em auto;color:#808080}"
    ":link{color:#0000ee;text-decoration:underline;cursor:pointer}"
    ":visited{color:#551a8b;text-decoration:underline;cursor:pointer}"
    "img,svg,canvas,video,object,embed,iframe,marquee{display:inline-block}"
    "iframe{border:2px inset #808080}"
    "table{display:table;border-spacing:2px;border-collapse:separate;box-sizing:border-box;"
    "text-indent:0;border-color:#808080}"
    "caption{display:table-caption;text-align:center}"
    "thead{display:table-header-group;vertical-align:middle;border-color:inherit}"
    "tbody{display:table-row-group;vertical-align:middle;border-color:inherit}"
    "tfoot{display:table-footer-group;vertical-align:middle;border-color:inherit}"
    "tr{display:table-row;vertical-align:inherit;border-color:inherit}"
    "td,th{display:table-cell;vertical-align:inherit;padding:1px}"
    "th{text-align:center}"
    "col{display:table-column}"
    "colgroup{display:table-column-group}"
    "fieldset{border:2px groove #c0c0c0;padding:.35em .75em .625em;margin:0 2px}"
    "legend{padding:0 2px}"
    "input,select,textarea,button{display:inline-block;font:13px sans-serif;color:#000;"
    "text-align:left;text-indent:0;text-transform:none;letter-spacing:normal;word-spacing:normal;"
    "cursor:default}"
    "input,select,textarea{border:2px inset #c0c0c0;padding:1px 2px;background-color:#fff}"
    "button,input[type=submit],input[type=button],input[type=reset],input[type=file]{"
    "border:2px outset #c0c0c0;padding:1px 6px;background-color:#c0c0c0}"
    "input[type=checkbox],input[type=radio]{border:0;padding:0;background-color:transparent;"
    "margin:3px 3px 3px 4px}"
    "input[type=image]{border:0;padding:0;background-color:transparent}"
    "textarea{font-family:monospace;white-space:pre-wrap;overflow-wrap:break-word;cursor:text}"
    "input{white-space:pre;cursor:text}"
    "button,input[type=submit],input[type=button],input[type=reset],input[type=checkbox],"
    "input[type=radio],input[type=image],input[type=file]{text-align:center;cursor:default}"
    "q::before{content:open-quote}"
    "q::after{content:close-quote}"
    "rt{font-size:50%}";

static SHEET *ua_sheet;
static ARENA *ua_arena;

SHEET *style_ua_sheet( void )
{
    if ( ua_sheet == NULL ) {
        arena_free( ua_arena );         /* what an earlier try ran out of memory in */
        ua_arena = NULL;
        ua_sheet = sheet_parse( ua_css, sizeof( ua_css ) - 1, &ua_arena );
    }
    return ua_sheet;
}

void style_done( void )
{
    arena_free( ua_arena );
    ua_arena = NULL;
    ua_sheet = NULL;
}

/* ------------------------------------------------------------------ */
/* lengths                                                             */
/* ------------------------------------------------------------------ */
int32_t clen_px( const CLEN *len, int32_t base )
{
    if ( len->kind != L_LEN ) {
        return 0;
    }
    return len->pct == 0 ? len->px : len->px + muldiv( base, len->pct, 100 * PCT_ONE );
}

/* ------------------------------------------------------------------ */
/* where each property is kept, and how its value is made              */
/* ------------------------------------------------------------------ */
enum {
    C_NONE,             /* not a field: P_CUSTOM, P_PENDING */
    C_KEYWORD,          /* a KW_* in a byte */
    C_LENGTH,           /* a CLEN */
    C_COLOR,            /* 0xAARRGGBB; "currentcolor" is the element's color */
    C_PIXELS,           /* a length in an int16_t */
    C_NUMBER,           /* a FIX */
    C_SPECIAL           /* its own few lines in apply_decl */
};

typedef struct {
    uint8_t  prop;      /* P_*: the row's own number, which the host checks */
    uint8_t  conv;      /* C_* */
    uint8_t  inherited;
    uint8_t  size;
    uint16_t offset;    /* in the INHERIT for an inherited one, else in the STYLE */
} FIELD;

#define OWN( prop, conv, field ) \
    { prop, conv, 0, sizeof( ((STYLE *)0)->field ), (uint16_t)(unsigned int)&((STYLE *)0)->field }
#define INH( prop, conv, field ) \
    { prop, conv, 1, sizeof( ((INHERIT *)0)->field ), (uint16_t)(unsigned int)&((INHERIT *)0)->field }

/* in the order of CSS.H's P_* */
static const FIELD fields[P_COUNT] = {
    { P_NONE, C_NONE, 0, 0, 0 },
    OWN( P_DISPLAY, C_SPECIAL, display ),
    OWN( P_POSITION, C_KEYWORD, position ),
    OWN( P_FLOAT, C_KEYWORD, floats ),
    OWN( P_CLEAR, C_KEYWORD, clear ),
    INH( P_VISIBILITY, C_KEYWORD, visibility ),
    OWN( P_BOX_SIZING, C_KEYWORD, box_sizing ),
    OWN( P_TOP, C_LENGTH, inset[SIDE_TOP] ),
    OWN( P_RIGHT, C_LENGTH, inset[SIDE_RIGHT] ),
    OWN( P_BOTTOM, C_LENGTH, inset[SIDE_BOTTOM] ),
    OWN( P_LEFT, C_LENGTH, inset[SIDE_LEFT] ),
    OWN( P_WIDTH, C_LENGTH, width ),
    OWN( P_HEIGHT, C_LENGTH, height ),
    OWN( P_MIN_WIDTH, C_LENGTH, min_width ),
    OWN( P_MIN_HEIGHT, C_LENGTH, min_height ),
    OWN( P_MAX_WIDTH, C_LENGTH, max_width ),
    OWN( P_MAX_HEIGHT, C_LENGTH, max_height ),
    OWN( P_MARGIN_TOP, C_LENGTH, margin[SIDE_TOP] ),
    OWN( P_MARGIN_RIGHT, C_LENGTH, margin[SIDE_RIGHT] ),
    OWN( P_MARGIN_BOTTOM, C_LENGTH, margin[SIDE_BOTTOM] ),
    OWN( P_MARGIN_LEFT, C_LENGTH, margin[SIDE_LEFT] ),
    OWN( P_PADDING_TOP, C_LENGTH, padding[SIDE_TOP] ),
    OWN( P_PADDING_RIGHT, C_LENGTH, padding[SIDE_RIGHT] ),
    OWN( P_PADDING_BOTTOM, C_LENGTH, padding[SIDE_BOTTOM] ),
    OWN( P_PADDING_LEFT, C_LENGTH, padding[SIDE_LEFT] ),
    OWN( P_BORDER_TOP_WIDTH, C_SPECIAL, border_width[SIDE_TOP] ),
    OWN( P_BORDER_RIGHT_WIDTH, C_SPECIAL, border_width[SIDE_RIGHT] ),
    OWN( P_BORDER_BOTTOM_WIDTH, C_SPECIAL, border_width[SIDE_BOTTOM] ),
    OWN( P_BORDER_LEFT_WIDTH, C_SPECIAL, border_width[SIDE_LEFT] ),
    OWN( P_BORDER_TOP_STYLE, C_KEYWORD, border_style[SIDE_TOP] ),
    OWN( P_BORDER_RIGHT_STYLE, C_KEYWORD, border_style[SIDE_RIGHT] ),
    OWN( P_BORDER_BOTTOM_STYLE, C_KEYWORD, border_style[SIDE_BOTTOM] ),
    OWN( P_BORDER_LEFT_STYLE, C_KEYWORD, border_style[SIDE_LEFT] ),
    OWN( P_BORDER_TOP_COLOR, C_COLOR, border_color[SIDE_TOP] ),
    OWN( P_BORDER_RIGHT_COLOR, C_COLOR, border_color[SIDE_RIGHT] ),
    OWN( P_BORDER_BOTTOM_COLOR, C_COLOR, border_color[SIDE_BOTTOM] ),
    OWN( P_BORDER_LEFT_COLOR, C_COLOR, border_color[SIDE_LEFT] ),
    INH( P_COLOR, C_COLOR, color ),
    OWN( P_BACKGROUND_COLOR, C_COLOR, background_color ),
    OWN( P_BACKGROUND_IMAGE, C_SPECIAL, background_image ),
    OWN( P_BACKGROUND_REPEAT, C_KEYWORD, background_repeat ),
    OWN( P_BACKGROUND_POSITION_X, C_LENGTH, background_x ),
    OWN( P_BACKGROUND_POSITION_Y, C_LENGTH, background_y ),
    OWN( P_BACKGROUND_GRADIENT, C_COLOR, background_gradient ),
    INH( P_FONT_FAMILY, C_SPECIAL, fonts ),
    INH( P_FONT_SIZE, C_SPECIAL, font_size ),
    INH( P_FONT_WEIGHT, C_SPECIAL, font_weight ),
    INH( P_FONT_STYLE, C_SPECIAL, font_italic ),
    INH( P_LINE_HEIGHT, C_SPECIAL, line_height ),
    INH( P_TEXT_ALIGN, C_SPECIAL, text_align ),
    OWN( P_TEXT_DECORATION_LINE, C_SPECIAL, text_decoration ),
    OWN( P_TEXT_DECORATION_COLOR, C_COLOR, text_decoration_color ),
    INH( P_TEXT_TRANSFORM, C_KEYWORD, text_transform ),
    INH( P_TEXT_INDENT, C_LENGTH, text_indent ),
    INH( P_WHITE_SPACE, C_KEYWORD, white_space ),
    OWN( P_VERTICAL_ALIGN, C_LENGTH, vertical_align ),
    INH( P_LETTER_SPACING, C_PIXELS, letter_spacing ),
    INH( P_WORD_SPACING, C_PIXELS, word_spacing ),
    INH( P_WORD_BREAK, C_KEYWORD, word_break ),
    INH( P_OVERFLOW_WRAP, C_KEYWORD, overflow_wrap ),
    OWN( P_TEXT_OVERFLOW, C_KEYWORD, text_overflow ),
    OWN( P_OVERFLOW_X, C_KEYWORD, overflow_x ),
    OWN( P_OVERFLOW_Y, C_KEYWORD, overflow_y ),
    OWN( P_OPACITY, C_SPECIAL, opacity ),
    OWN( P_Z_INDEX, C_SPECIAL, z_index ),
    INH( P_LIST_STYLE_TYPE, C_SPECIAL, list_style_type ),
    INH( P_LIST_STYLE_POSITION, C_KEYWORD, list_style_position ),
    OWN( P_CONTENT, C_SPECIAL, content ),
    INH( P_BORDER_COLLAPSE, C_KEYWORD, border_collapse ),
    INH( P_BORDER_SPACING_H, C_PIXELS, border_spacing_h ),
    INH( P_BORDER_SPACING_V, C_PIXELS, border_spacing_v ),
    OWN( P_TABLE_LAYOUT, C_KEYWORD, table_layout ),
    INH( P_CAPTION_SIDE, C_KEYWORD, caption_side ),
    OWN( P_FLEX_DIRECTION, C_KEYWORD, flex_direction ),
    OWN( P_FLEX_WRAP, C_KEYWORD, flex_wrap ),
    OWN( P_JUSTIFY_CONTENT, C_KEYWORD, justify_content ),
    OWN( P_ALIGN_ITEMS, C_KEYWORD, align_items ),
    OWN( P_ALIGN_SELF, C_KEYWORD, align_self ),
    OWN( P_ALIGN_CONTENT, C_KEYWORD, align_content ),
    OWN( P_FLEX_GROW, C_NUMBER, flex_grow ),
    OWN( P_FLEX_SHRINK, C_NUMBER, flex_shrink ),
    OWN( P_FLEX_BASIS, C_LENGTH, flex_basis ),
    OWN( P_ORDER, C_SPECIAL, order ),
    OWN( P_ROW_GAP, C_LENGTH, row_gap ),
    OWN( P_COLUMN_GAP, C_LENGTH, column_gap ),
    INH( P_CURSOR, C_KEYWORD, cursor ),
    INH( P_FILL, C_SPECIAL, fill ),
    INH( P_STROKE, C_SPECIAL, stroke ),
    INH( P_STROKE_WIDTH, C_PIXELS, stroke_width ),
    { P_CUSTOM, C_NONE, 0, 0, 0 },
    { P_PENDING, C_NONE, 0, 0, 0 }
};

/* what a property is when nothing has been said about it */
static STYLE   initial_style;
static INHERIT initial_inherit;
static int     initial_ready;

static const char default_fonts[] = "serif\0";

static void initial_init( void )
{
    STYLE   *style = &initial_style;
    INHERIT *inh = &initial_inherit;
    int      side;

    if ( initial_ready ) {
        return;
    }
    initial_ready = 1;
    style->inh = inh;
    style->display = KW_inline;
    style->position = KW_static;
    style->floats = KW_none;
    style->clear = KW_none;
    style->box_sizing = KW_content_box;
    style->overflow_x = style->overflow_y = KW_visible;
    style->opacity = 255;
    for ( side = 0; side < 4; side++ ) {
        style->inset[side].kind = L_AUTO;
        style->border_width[side] = 3;
        style->border_style[side] = KW_none;
    }
    style->width.kind = style->height.kind = L_AUTO;
    style->min_width.kind = style->min_height.kind = L_AUTO;
    style->max_width.kind = style->max_height.kind = L_NONE;
    style->z_index = Z_AUTO;
    style->background_repeat = KW_repeat;
    style->text_overflow = KW_clip;
    style->table_layout = KW_auto;
    style->vertical_align.kind = L_KEYWORD;
    style->vertical_align.px = KW_baseline;
    style->flex_direction = KW_row;
    style->flex_wrap = KW_nowrap;
    style->justify_content = KW_normal;
    style->align_items = KW_normal;
    style->align_self = KW_auto;
    style->align_content = KW_normal;
    style->flex_shrink = FIX_ONE;
    style->flex_basis.kind = L_AUTO;
    style->row_gap.kind = style->column_gap.kind = L_NORMAL;

    inh->color = 0xFF000000UL;
    inh->fonts = default_fonts;
    inh->font_size = FIX_INT( 16 );
    inh->font_weight = 400;
    inh->visibility = KW_visible;
    inh->line_height.kind = L_NORMAL;
    inh->text_align = KW_left;
    inh->text_transform = KW_none;
    inh->white_space = KW_normal;
    inh->word_break = KW_normal;
    inh->overflow_wrap = KW_normal;
    inh->list_style_type = KW_disc;
    inh->list_style_position = KW_outside;
    inh->cursor = KW_auto;
    inh->border_collapse = KW_separate;
    inh->caption_side = KW_top;
    inh->fill = 0xFF000000UL;
    inh->stroke_width = 1;
}

/* ------------------------------------------------------------------ */
/* the state while one element is worked out                           */
/* ------------------------------------------------------------------ */
enum { ORIGIN_UA, ORIGIN_HINT, ORIGIN_AUTHOR, ORIGIN_INLINE };

typedef struct {
    const DECL *decls;
    uint16_t    ndecls;
    uint8_t     pseudo;         /* PE_* */
    uint8_t     origin;         /* ORIGIN_* */
    uint32_t    weight;         /* the selector's */
    uint32_t    order;
} MATCH;

#define MATCH_MAX       640
#define FOUND_MAX       512
#define HINT_MAX        32
#define OWN_VARS_MAX    1024            /* custom properties one element sets itself */
#define VAR_TEXT_MAX    2048
#define PENDING_SLOTS   128

typedef struct {
    STYLER      *st;
    ARENA       *arena;
    FIX          root_size;     /* the <html>'s type size: what a rem is */

    /* the element */
    NODE        *node;
    const STYLE *parent;        /* its parent's style; NULL for the root */
    STYLE       *style;         /* the one being made */
    INHERIT     *mine;          /* its inherited part once that differs from the parent's; NULL */
    const VARS  *vars;
    unsigned int color_set;     /* bit per border side, bit 4 for the decoration's: a color was given */

    const DECL  *slot[P_COUNT];         /* the declaration that won each property */
    const DECL  *base_slot[P_COUNT];    /* ...among Cerulean's own and the attributes': "revert" */
} CTX;

static MATCH       matches[MATCH_MAX];
static unsigned int nmatches;
static const RULE *found[FOUND_MAX];
static DECL        hints[HINT_MAX];
static unsigned int nhints;

/* a value with var() in it, read again for an element's variables: the
   same value with the same variables is the same declarations, and
   most of a page's elements share one set of variables */
static struct {
    const PENDING *pending;
    const VARS    *vars;
    const DECL    *decls;
    unsigned int   count;
} pending_cache[PENDING_SLOTS];

/* ------------------------------------------------------------------ */
/* what HTML's attributes say                                          */
/* ------------------------------------------------------------------ */
static DECL *hint_new( int prop, int type )
{
    static DECL spill;
    DECL       *decl;

    if ( nhints >= HINT_MAX ) {
        return &spill;
    }
    decl = &hints[nhints++];
    decl->prop = (uint8_t)prop;
    decl->important = 0;
    decl->type = (uint8_t)type;
    decl->unit = U_PX;
    decl->value.ptr = NULL;
    return decl;
}

static void hint_keyword( int prop, int keyword )
{
    hint_new( prop, VT_KEYWORD )->value.num = keyword;
}

static void hint_pixels( int prop, int32_t pixels )
{
    hint_new( prop, VT_LENGTH )->value.num = FIX_INT( MIN( pixels, 32767 ) );
}

/* "100", "100px", "50%": 1 and a declaration.  "nonzero" refuses 0,
   which for a width means "none given". */
static int hint_length( int prop, const char *text, int nonzero )
{
    const char *pos, *end;
    FIX         value;
    DECL       *decl;

    if ( text == NULL ) {
        return 0;
    }
    while ( IS_SPACE( *text ) ) {
        text++;
    }
    pos = text;
    end = text + str_len( text );
    value = fix_parse( &pos, end );
    if ( pos == text || value < 0 || (nonzero && value == 0) ) {
        return 0;
    }
    while ( IS_SPACE( *pos ) ) {
        pos++;
    }
    decl = hint_new( prop, VT_LENGTH );
    decl->value.num = value;
    if ( *pos == '%' ) {
        decl->unit = U_PCT;
    }
    return 1;
}

static int hint_color( int prop, const char *text )
{
    uint32_t color;

    if ( text == NULL || !css_parse_color( text, str_len( text ), &color ) ) {
        return 0;
    }
    hint_new( prop, VT_COLOR )->value.color = color;
    return 1;
}

static void hint_sides( int top_prop, const char *text )
{
    int side;

    for ( side = 0; side < 4; side++ ) {
        hint_length( top_prop + side, text, 0 );
    }
}

/* align= on a block: where its text goes */
static void hint_text_align( const char *align )
{
    if ( align == NULL ) {
        return;
    }
    if ( str_ieq( align, "center" ) || str_ieq( align, "middle" ) ) {
        hint_keyword( P_TEXT_ALIGN, KW_center );
    } else if ( str_ieq( align, "right" ) ) {
        hint_keyword( P_TEXT_ALIGN, KW_right );
    } else if ( str_ieq( align, "left" ) ) {
        hint_keyword( P_TEXT_ALIGN, KW_left );
    } else if ( str_ieq( align, "justify" ) ) {
        hint_keyword( P_TEXT_ALIGN, KW_justify );
    }
}

static void hint_valign( const char *valign )
{
    if ( valign == NULL ) {
        return;
    }
    if ( str_ieq( valign, "top" ) ) {
        hint_keyword( P_VERTICAL_ALIGN, KW_top );
    } else if ( str_ieq( valign, "middle" ) || str_ieq( valign, "center" ) ) {
        hint_keyword( P_VERTICAL_ALIGN, KW_middle );
    } else if ( str_ieq( valign, "bottom" ) ) {
        hint_keyword( P_VERTICAL_ALIGN, KW_bottom );
    } else if ( str_ieq( valign, "baseline" ) ) {
        hint_keyword( P_VERTICAL_ALIGN, KW_baseline );
    }
}

/* align= on something that stands in a line or beside it: a picture, a
   table */
static void hint_float_align( const char *align, int table )
{
    if ( align == NULL ) {
        return;
    }
    if ( str_ieq( align, "left" ) ) {
        hint_keyword( P_FLOAT, KW_left );
    } else if ( str_ieq( align, "right" ) ) {
        hint_keyword( P_FLOAT, KW_right );
    } else if ( table ) {
        if ( str_ieq( align, "center" ) ) {
            hint_keyword( P_MARGIN_LEFT, KW_auto );
            hint_keyword( P_MARGIN_RIGHT, KW_auto );
        }
    } else if ( str_ieq( align, "top" ) ) {
        hint_keyword( P_VERTICAL_ALIGN, KW_top );
    } else if ( str_ieq( align, "texttop" ) ) {
        hint_keyword( P_VERTICAL_ALIGN, KW_text_top );
    } else if ( str_ieq( align, "middle" ) || str_ieq( align, "absmiddle" ) || str_ieq( align, "center" ) ) {
        hint_keyword( P_VERTICAL_ALIGN, KW_middle );
    }
}

static void hint_background( CTX *cx, const NODE *node )
{
    const char *image = node_attr( node, A_background );

    hint_color( P_BACKGROUND_COLOR, node_attr( node, A_bgcolor ) );
    if ( image != NULL && image[0] != 0 ) {
        hint_new( P_BACKGROUND_IMAGE, VT_URL )->value.ptr = arena_str( cx->arena, image, str_len( image ) );
    }
}

static void hint_border( int pixels, int style, uint32_t color )
{
    int side;

    for ( side = 0; side < 4; side++ ) {
        hint_pixels( P_BORDER_TOP_WIDTH + side, pixels );
        hint_keyword( P_BORDER_TOP_STYLE + side, style );
        if ( color != 0 ) {
            hint_new( P_BORDER_TOP_COLOR + side, VT_COLOR )->value.color = color;
        }
    }
}

/* <font face="Arial, Helvetica">: the names as a font-family has them */
static void hint_fonts( CTX *cx, const char *face )
{
    unsigned int len = str_len( face ), at = 0, out = 0, names = 0;
    char        *list = (char *)arena_alloc( cx->arena, len + 2 );

    while ( at < len ) {
        unsigned int start, stop;

        while ( at < len && (IS_SPACE( face[at] ) || face[at] == ',' || face[at] == '"' || face[at] == '\'') ) {
            at++;
        }
        start = at;
        while ( at < len && face[at] != ',' ) {
            at++;
        }
        stop = at;
        while ( stop > start && (IS_SPACE( face[stop - 1] ) || face[stop - 1] == '"' || face[stop - 1] == '\'') ) {
            stop--;
        }
        if ( stop > start ) {
            while ( start < stop ) {
                list[out++] = (char)ch_lower( (uint8_t)face[start++] );
            }
            list[out++] = 0;
            names++;
        }
    }
    if ( names > 0 ) {
        hint_new( P_FONT_FAMILY, VT_FONTS )->value.ptr = list;
    }
}

/* <font size="4">, <font size="+1"> */
static void hint_font_size( const char *size )
{
    static const uint8_t sizes[8] = { 0, 10, 13, 16, 18, 24, 32, 48 };
    int step = 3, relative = 0, number = 0;

    while ( IS_SPACE( *size ) ) {
        size++;
    }
    if ( *size == '+' || *size == '-' ) {
        relative = *size == '-' ? -1 : 1;
        size++;
    }
    if ( !IS_DIGIT( *size ) ) {
        return;
    }
    while ( IS_DIGIT( *size ) && number < 100 ) {
        number = number * 10 + (*size++ - '0');
    }
    step = relative ? 3 + relative * number : number;
    step = step < 1 ? 1 : step > 7 ? 7 : step;
    hint_pixels( P_FONT_SIZE, sizes[step] );
}

static void hint_list_type( const char *type )
{
    int keyword;

    if ( type == NULL || type[0] == 0 ) {
        return;
    }
    if ( type[1] == 0 ) {
        switch ( type[0] ) {
        case '1': keyword = KW_decimal; break;
        case 'a': keyword = KW_lower_alpha; break;
        case 'A': keyword = KW_upper_alpha; break;
        case 'i': keyword = KW_lower_roman; break;
        case 'I': keyword = KW_upper_roman; break;
        default:  return;
        }
    } else if ( str_ieq( type, "disc" ) ) {
        keyword = KW_disc;
    } else if ( str_ieq( type, "circle" ) ) {
        keyword = KW_circle;
    } else if ( str_ieq( type, "square" ) ) {
        keyword = KW_square;
    } else if ( str_ieq( type, "none" ) ) {
        keyword = KW_none;
    } else {
        return;
    }
    hint_keyword( P_LIST_STYLE_TYPE, keyword );
}

/* the declarations an element's attributes come to, into "hints" */
static void gather_hints( CTX *cx, const NODE *node )
{
    const char *value;
    const NODE *table, *body;
    uint32_t    color;

    nhints = 0;
    if ( node->nattrs == 0 && node->tag != A_td && node->tag != A_th && node->tag != A_a ) {
        return;
    }
    switch ( node->tag ) {
    case A_body:
        hint_background( cx, node );
        hint_color( P_COLOR, node_attr( node, A_text ) );
        value = node_attr( node, A_marginwidth );
        if ( value == NULL ) {
            value = node_attr( node, A_leftmargin );
        }
        if ( hint_length( P_MARGIN_LEFT, value, 0 ) ) {
            hint_length( P_MARGIN_RIGHT, value, 0 );
        }
        value = node_attr( node, A_marginheight );
        if ( value == NULL ) {
            value = node_attr( node, A_topmargin );
        }
        if ( hint_length( P_MARGIN_TOP, value, 0 ) ) {
            hint_length( P_MARGIN_BOTTOM, value, 0 );
        }
        break;
    case A_a:
        /* <body link= vlink=> */
        body = cx->st->doc->body;
        if ( body != NULL && node_has_attr( node, A_href ) ) {
            hint_color( P_COLOR, node_attr( body, (node->flags & NF_VISITED) ? A_vlink : A_link ) );
        }
        break;
    case A_table:
        hint_length( P_WIDTH, node_attr( node, A_width ), 1 );
        hint_length( P_HEIGHT, node_attr( node, A_height ), 1 );
        hint_background( cx, node );
        hint_float_align( node_attr( node, A_align ), 1 );
        value = node_attr( node, A_cellspacing );
        if ( hint_length( P_BORDER_SPACING_H, value, 0 ) ) {
            hint_length( P_BORDER_SPACING_V, value, 0 );
        }
        value = node_attr( node, A_border );
        if ( value != NULL ) {
            int pixels = value[0] == 0 ? 1 : node_attr_int( node, A_border, 1 );

            color = 0;
            if ( node_has_attr( node, A_bordercolor ) ) {
                css_parse_color( node_attr( node, A_bordercolor ), str_len( node_attr( node, A_bordercolor ) ), &color );
            }
            hint_border( pixels, pixels > 0 ? KW_outset : KW_none, color );
        }
        break;
    case A_td:
    case A_th:
        table = node_ancestor( node->parent, A_table );
        if ( table != NULL ) {
            value = node_attr( table, A_cellpadding );
            if ( value != NULL ) {
                hint_sides( P_PADDING_TOP, value );
            }
            value = node_attr( table, A_border );
            if ( value != NULL && (value[0] == 0 || node_attr_int( table, A_border, 1 ) > 0) ) {
                color = 0;
                if ( node_has_attr( table, A_bordercolor ) ) {
                    css_parse_color( node_attr( table, A_bordercolor ), str_len( node_attr( table, A_bordercolor ) ),
                                     &color );
                }
                hint_border( 1, KW_inset, color );
            }
        }
        if ( node->nattrs == 0 ) {
            break;
        }
        hint_length( P_WIDTH, node_attr( node, A_width ), 1 );
        hint_length( P_HEIGHT, node_attr( node, A_height ), 1 );
        hint_background( cx, node );
        hint_text_align( node_attr( node, A_align ) );
        hint_valign( node_attr( node, A_valign ) );
        if ( node_has_attr( node, A_nowrap ) ) {
            hint_keyword( P_WHITE_SPACE, KW_nowrap );
        }
        break;
    case A_tr:
    case A_thead:
    case A_tbody:
    case A_tfoot:
        hint_background( cx, node );
        hint_text_align( node_attr( node, A_align ) );
        hint_valign( node_attr( node, A_valign ) );
        hint_length( P_HEIGHT, node_attr( node, A_height ), 1 );
        break;
    case A_col:
    case A_colgroup:
        hint_length( P_WIDTH, node_attr( node, A_width ), 1 );
        break;
    case A_caption:
        value = node_attr( node, A_align );
        if ( value != NULL && str_ieq( value, "bottom" ) ) {
            hint_keyword( P_CAPTION_SIDE, KW_bottom );
        }
        break;
    case A_img:
    case A_input:
    case A_object:
    case A_embed:
    case A_iframe:
    case A_video:
    case A_canvas:
    case A_svg:
    case A_marquee:
        if ( node->tag == A_input ) {
            value = node_attr( node, A_type );
            if ( value == NULL || !str_ieq( value, "image" ) ) {
                break;
            }
        }
        hint_length( P_WIDTH, node_attr( node, A_width ), 0 );
        hint_length( P_HEIGHT, node_attr( node, A_height ), 0 );
        hint_float_align( node_attr( node, A_align ), 0 );
        value = node_attr( node, A_hspace );
        if ( hint_length( P_MARGIN_LEFT, value, 0 ) ) {
            hint_length( P_MARGIN_RIGHT, value, 0 );
        }
        value = node_attr( node, A_vspace );
        if ( hint_length( P_MARGIN_TOP, value, 0 ) ) {
            hint_length( P_MARGIN_BOTTOM, value, 0 );
        }
        if ( node->tag == A_img && node_has_attr( node, A_border ) ) {
            hint_border( node_attr_int( node, A_border, 0 ), KW_solid, 0 );
        }
        if ( node->tag == A_iframe && node_attr_int( node, A_frameborder, 1 ) == 0 ) {
            hint_border( 0, KW_none, 0 );
        }
        break;
    case A_font:
        hint_color( P_COLOR, node_attr( node, A_color ) );
        value = node_attr( node, A_face );
        if ( value != NULL ) {
            hint_fonts( cx, value );
        }
        value = node_attr( node, A_size );
        if ( value != NULL ) {
            hint_font_size( value );
        }
        break;
    case A_p:
    case A_div:
    case A_h1:
    case A_h2:
    case A_h3:
    case A_h4:
    case A_h5:
    case A_h6:
        hint_text_align( node_attr( node, A_align ) );
        break;
    case A_hr:
        value = node_attr( node, A_align );
        if ( value != NULL && str_ieq( value, "left" ) ) {
            hint_pixels( P_MARGIN_LEFT, 0 );
        } else if ( value != NULL && str_ieq( value, "right" ) ) {
            hint_pixels( P_MARGIN_RIGHT, 0 );
        }
        hint_length( P_WIDTH, node_attr( node, A_width ), 0 );
        value = node_attr( node, A_size );
        if ( value != NULL && node_attr_int( node, A_size, 0 ) > 2 ) {
            hint_pixels( P_HEIGHT, node_attr_int( node, A_size, 0 ) - 2 );
        }
        if ( hint_color( P_BACKGROUND_COLOR, node_attr( node, A_color ) ) ) {
            css_parse_color( node_attr( node, A_color ), str_len( node_attr( node, A_color ) ), &color );
            hint_border( 1, KW_solid, color );
        } else if ( node_has_attr( node, A_noshade ) ) {
            hint_border( 1, KW_solid, 0xFF808080UL );
            hint_new( P_BACKGROUND_COLOR, VT_COLOR )->value.color = 0xFF808080UL;
        }
        break;
    case A_ul:
    case A_ol:
    case A_li:
        hint_list_type( node_attr( node, A_type ) );
        break;
    case A_br:
        value = node_attr( node, A_clear );
        if ( value != NULL ) {
            if ( str_ieq( value, "left" ) ) {
                hint_keyword( P_CLEAR, KW_left );
            } else if ( str_ieq( value, "right" ) ) {
                hint_keyword( P_CLEAR, KW_right );
            } else if ( str_ieq( value, "all" ) || str_ieq( value, "both" ) ) {
                hint_keyword( P_CLEAR, KW_both );
            }
        }
        break;
    case A_pre:
        if ( node_has_attr( node, A_wrap ) ) {
            hint_keyword( P_WHITE_SPACE, KW_pre_wrap );
        }
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* the cascade                                                         */
/* ------------------------------------------------------------------ */
static void add_match( const DECL *decls, unsigned int ndecls, int pseudo, int origin, uint32_t weight,
                       uint32_t order )
{
    MATCH *match;

    if ( ndecls == 0 || nmatches >= MATCH_MAX ) {
        return;
    }
    match = &matches[nmatches++];
    match->decls = decls;
    match->ndecls = (uint16_t)ndecls;
    match->pseudo = (uint8_t)pseudo;
    match->origin = (uint8_t)origin;
    match->weight = weight;
    match->order = order;
}

static void add_sheet( CTX *cx, SHEET *sheet, int origin, unsigned int index )
{
    unsigned int count, at;

    count = sheet_match( sheet, cx->node, PE_ANY, &cx->st->match, cx->st->width, cx->st->height, found,
                         FOUND_MAX );
    for ( at = 0; at < count; at++ ) {
        add_match( found[at]->decls, found[at]->ndecls, found[at]->selector->pseudo, origin,
                   found[at]->selector->specificity,
                   ((uint32_t)index << 20) | MIN( found[at]->order, 0xFFFFFUL ) );
    }
}

static int match_before( const MATCH *lhs, const MATCH *rhs )
{
    if ( lhs->origin != rhs->origin ) {
        return lhs->origin < rhs->origin;
    }
    if ( lhs->weight != rhs->weight ) {
        return lhs->weight < rhs->weight;
    }
    return lhs->order < rhs->order;
}

/* everything that has a say about the element, weakest first */
static void gather( CTX *cx )
{
    const char  *inline_css;
    const DECL  *decls;
    unsigned int index, count;

    nmatches = 0;
    add_sheet( cx, style_ua_sheet(), ORIGIN_UA, 0 );
    gather_hints( cx, cx->node );
    add_match( hints, nhints, PE_NONE, ORIGIN_HINT, 0, 0 );
    for ( index = 0; index < cx->st->nsheets; index++ ) {
        add_sheet( cx, cx->st->sheets[index], ORIGIN_AUTHOR, index );
    }
    inline_css = node_attr( cx->node, A_style );
    if ( inline_css != NULL && inline_css[0] != 0 ) {
        count = css_parse_inline( cx->arena, inline_css, str_len( inline_css ), &decls );
        add_match( decls, count, PE_NONE, ORIGIN_INLINE, 0, 0 );
    }
    /* a handful, and nearly in order already */
    for ( index = 1; index < nmatches; index++ ) {
        MATCH        moved = matches[index];
        unsigned int at = index;

        while ( at > 0 && match_before( &moved, &matches[at - 1] ) ) {
            matches[at] = matches[at - 1];
            at--;
        }
        matches[at] = moved;
    }
}

/* ------------------------------------------------------------------ */
/* custom properties                                                   */
/* ------------------------------------------------------------------ */
static const char *var_find( const VARS *vars, ATOM name )
{
    unsigned int index;

    for ( ; vars != NULL; vars = vars->up ) {
        for ( index = 0; index < vars->count; index++ ) {
            if ( vars->items[index]->name == name ) {
                return vars->items[index]->text;
            }
        }
    }
    return NULL;
}

/* One round of putting values where "var( --name, fallback )" stands:
   "text" into "out" (VAR_TEXT_MAX) -> its length, -1 when a variable
   has no value and no fallback or the result is too long.  *more is
   set when what was put in has var() in it again. */
static int var_round( const VARS *vars, const char *text, unsigned int len, char *out, int *more )
{
    const char  *pos = text, *end = text + len, *close, *comma, *name, *name_end, *value;
    unsigned int used = 0, value_len;

    *more = 0;
    while ( pos < end ) {
        if ( !((*pos == 'v' || *pos == 'V') && end - pos > 4 && str_nicmp( pos, "var(", 4 ) == 0 &&
               (pos == text || !css_name_char( pos[-1] ))) ) {
            if ( used >= VAR_TEXT_MAX - 1 ) {
                return -1;
            }
            out[used++] = *pos++;
            continue;
        }
        close = css_find( pos + 4, end, ")" );
        comma = css_find( pos + 4, close, "," );
        name = css_skip( pos + 4, comma );
        name_end = comma;
        while ( name_end > name && IS_SPACE( name_end[-1] ) ) {
            name_end--;
        }
        value = name_end - name > 2 && name[0] == '-' && name[1] == '-'
                ? var_find( vars, atom_find( name, (unsigned int)(name_end - name) ) ) : NULL;
        if ( value != NULL ) {
            value_len = str_len( value );
        } else if ( comma < close ) {
            value = comma + 1;
            value_len = (unsigned int)(close - value);
        } else {
            return -1;
        }
        if ( value_len >= VAR_TEXT_MAX - used ) {
            return -1;
        }
        mem_cpy( out + used, value, value_len );
        used += value_len;
        *more = 1;              /* looked at again: cheaper than looking for "var(" here */
        pos = close < end ? close + 1 : end;
    }
    out[used] = 0;
    return (int)used;
}

/* a PENDING's declarations for the element's variables: how many, and
   *decls; 0 when a variable it names has no value */
static unsigned int expand_pending( CTX *cx, const DECL *decl, const DECL **decls )
{
    static char    text_a[VAR_TEXT_MAX], text_b[VAR_TEXT_MAX];
    const PENDING *pending = (const PENDING *)decl->value.ptr;
    unsigned int   slot = (((uint32_t)pending >> 2) ^ ((uint32_t)cx->vars >> 4)) % PENDING_SLOTS;
    DECL           made[24];
    char          *from = text_a, *into = text_b, *swap;
    const char    *text = pending->text;
    int            len = (int)str_len( text ), more = 1, rounds = 0;
    unsigned int   count;

    if ( pending_cache[slot].pending == pending && pending_cache[slot].vars == cx->vars ) {
        *decls = pending_cache[slot].decls;
        return pending_cache[slot].count;
    }
    while ( more && len >= 0 ) {
        if ( ++rounds > 8 ) {
            len = -1;           /* a variable that is itself */
            break;
        }
        len = var_round( cx->vars, text, (unsigned int)len, into, &more );
        text = into;
        swap = from;
        from = into;
        into = swap;
    }
    count = len > 0 ? css_parse_pending( cx->arena, pending->def, text, (unsigned int)len, decl->important, made, 24 )
                    : 0;
    *decls = count > 0 ? (const DECL *)arena_copy( cx->arena, made, count * sizeof( DECL ) ) : NULL;
    pending_cache[slot].pending = pending;
    pending_cache[slot].vars = cx->vars;
    pending_cache[slot].decls = *decls;
    pending_cache[slot].count = count;
    return count;
}

/* the element's variables: its parent's, and those the rules for
   "pseudo" give it */
static const VARS *gather_vars( CTX *cx, int pseudo, const VARS *up )
{
    const CUSTOM *own[OWN_VARS_MAX];
    unsigned int  count = 0, index, at, slot;
    int           pass;
    VARS         *vars;

    for ( pass = 0; pass < 2; pass++ ) {
        for ( index = 0; index < nmatches; index++ ) {
            const MATCH *match = &matches[index];

            if ( match->pseudo != pseudo ) {
                continue;
            }
            for ( at = 0; at < match->ndecls; at++ ) {
                const DECL   *decl = &match->decls[at];
                const CUSTOM *custom;

                if ( decl->prop != P_CUSTOM || decl->important != pass ) {
                    continue;
                }
                custom = (const CUSTOM *)decl->value.ptr;
                for ( slot = 0; slot < count && own[slot]->name != custom->name; slot++ ) {
                }
                if ( slot < OWN_VARS_MAX ) {
                    own[slot] = custom;
                    if ( slot == count ) {
                        count++;
                    }
                }
            }
        }
    }
    if ( count == 0 ) {
        return up;
    }
    vars = (VARS *)arena_alloc( cx->arena, sizeof( VARS ) );
    vars->up = up;
    vars->count = count;
    vars->items = (const CUSTOM **)arena_copy( cx->arena, own, count * sizeof( own[0] ) );
    return vars;
}

/* one declaration takes its property's place */
static void win( CTX *cx, const DECL *decl, int origin )
{
    if ( decl->prop == P_NONE || decl->prop >= P_CUSTOM ) {
        return;
    }
    if ( decl->type == VT_KEYWORD && decl->value.num == KW_revert && origin > ORIGIN_HINT ) {
        cx->slot[decl->prop] = cx->base_slot[decl->prop];
        return;
    }
    cx->slot[decl->prop] = decl;
    if ( origin <= ORIGIN_HINT && !decl->important ) {
        cx->base_slot[decl->prop] = decl;
    }
}

static void win_all( CTX *cx, const MATCH *match, int important )
{
    const DECL  *made;
    unsigned int at, count, index;

    for ( at = 0; at < match->ndecls; at++ ) {
        const DECL *decl = &match->decls[at];

        if ( decl->important != important ) {
            continue;
        }
        if ( decl->prop == P_PENDING ) {
            count = expand_pending( cx, decl, &made );
            for ( index = 0; index < count; index++ ) {
                win( cx, &made[index], match->origin );
            }
        } else {
            win( cx, decl, match->origin );
        }
    }
}

/* the winners for the element itself or one of its pseudo-elements:
   0 when no rule spoke of "pseudo" at all */
static int cascade( CTX *cx, int pseudo )
{
    unsigned int index;
    int          any = 0;

    mem_set( cx->slot, 0, sizeof( cx->slot ) );
    mem_set( cx->base_slot, 0, sizeof( cx->base_slot ) );
    for ( index = 0; index < nmatches; index++ ) {
        if ( matches[index].pseudo == pseudo ) {
            win_all( cx, &matches[index], 0 );
            any = 1;
        }
    }
    if ( !any ) {
        return 0;
    }
    for ( index = 0; index < nmatches; index++ ) {
        if ( matches[index].pseudo == pseudo && matches[index].origin != ORIGIN_UA ) {
            win_all( cx, &matches[index], 1 );
        }
    }
    for ( index = 0; index < nmatches; index++ ) {
        if ( matches[index].pseudo == pseudo && matches[index].origin == ORIGIN_UA ) {
            win_all( cx, &matches[index], 1 );
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* values                                                              */
/* ------------------------------------------------------------------ */

/* a length that is not a percentage, in pixels (16.16).  "em" is the
   type size an em is of. */
static FIX length_fix( const CTX *cx, FIX value, int unit, FIX em )
{
    int wide = cx->st->width, high = cx->st->height;

    switch ( unit ) {
    case U_PX:   return value;
    case U_EM:   return fix_mul( value, em );
    case U_REM:  return fix_mul( value, cx->root_size );
    case U_VW:   return muldiv( value, wide, 100 );
    case U_VH:   return muldiv( value, high, 100 );
    case U_VMIN: return muldiv( value, MIN( wide, high ), 100 );
    case U_VMAX: return muldiv( value, MAX( wide, high ), 100 );
    case U_EX:
    case U_CH:   return fix_mul( value, em ) / 2;
    default:     return 0;
    }
}

/* a calc()'s lengths as one, in pixels: everything but its percentage */
static FIX calc_length( const CTX *cx, const CALC *calc, FIX em )
{
    FIX sum = fix_add( calc->px, length_fix( cx, calc->em, U_EM, em ) );

    sum = fix_add( sum, length_fix( cx, calc->rem, U_REM, em ) );
    sum = fix_add( sum, length_fix( cx, calc->vw, U_VW, em ) );
    return fix_add( sum, length_fix( cx, calc->vh, U_VH, em ) );
}

static int32_t whole_pixels( FIX value )
{
    return fix_round( value );
}

static int16_t percent_units( FIX percent )
{
    int32_t units = muldiv( percent, PCT_ONE, FIX_ONE );

    return (int16_t)(units > 32000 ? 32000 : units < -32000 ? -32000 : units);
}

/* any value a length property can have, as a CLEN */
static void to_clen( const CTX *cx, const DECL *decl, FIX em, CLEN *out )
{
    const CALC *calc;

    out->px = 0;
    out->pct = 0;
    out->kind = L_LEN;
    switch ( decl->type ) {
    case VT_LENGTH:
        if ( decl->unit == U_PCT ) {
            out->pct = percent_units( decl->value.num );
        } else {
            out->px = whole_pixels( length_fix( cx, decl->value.num, decl->unit, em ) );
        }
        break;
    case VT_CALC:
        calc = (const CALC *)decl->value.ptr;
        out->px = whole_pixels( calc_length( cx, calc, em ) );
        out->pct = percent_units( calc->pct );
        break;
    case VT_NUMBER:
        out->kind = L_NUMBER;
        out->px = decl->value.num;
        break;
    case VT_KEYWORD:
        switch ( decl->value.num ) {
        case KW_auto:        out->kind = L_AUTO; break;
        case KW_none:        out->kind = L_NONE; break;
        case KW_normal:      out->kind = L_NORMAL; break;
        case KW_content:     out->kind = L_CONTENT; break;
        case KW_min_content: out->kind = L_MIN_CONTENT; break;
        case KW_max_content: out->kind = L_MAX_CONTENT; break;
        case KW_fit_content: out->kind = L_FIT_CONTENT; break;
        default:
            out->kind = L_KEYWORD;
            out->px = decl->value.num;
            break;
        }
        break;
    default:
        out->kind = L_AUTO;
        break;
    }
}

/* the element's INHERIT made its own, to be written in */
static INHERIT *own_inherit( CTX *cx )
{
    if ( cx->mine == NULL ) {
        cx->mine = (INHERIT *)arena_copy( cx->arena, cx->style->inh, sizeof( INHERIT ) );
        cx->style->inh = cx->mine;
    }
    return cx->mine;
}

/* a field given its value: an inherited one only if that changes it,
   so that saying what the parent said already costs nothing */
static void put( CTX *cx, const FIELD *field, const void *value )
{
    if ( !field->inherited ) {
        mem_cpy( (uint8_t *)cx->style + field->offset, value, field->size );
    } else if ( mem_cmp( (const uint8_t *)cx->style->inh + field->offset, value, field->size ) != 0 ) {
        mem_cpy( (uint8_t *)own_inherit( cx ) + field->offset, value, field->size );
    }
}

/* the type size, which the ems of everything else are counted in */
static void apply_font_size( CTX *cx, const DECL *decl )
{
    static const uint8_t named[] = { 9, 10, 13, 16, 18, 24, 32, 48 };
    FIX parent = cx->style->inh->font_size, size = parent;

    switch ( decl->type ) {
    case VT_KEYWORD:
        switch ( decl->value.num ) {
        case KW_xx_small:  size = FIX_INT( named[0] ); break;
        case KW_x_small:   size = FIX_INT( named[1] ); break;
        case KW_small:     size = FIX_INT( named[2] ); break;
        case KW_medium:
        case KW_initial:   size = FIX_INT( named[3] ); break;
        case KW_large:     size = FIX_INT( named[4] ); break;
        case KW_x_large:   size = FIX_INT( named[5] ); break;
        case KW_xx_large:  size = FIX_INT( named[6] ); break;
        case KW_xxx_large: size = FIX_INT( named[7] ); break;
        case KW_smaller:   size = muldiv( parent, 5, 6 ); break;
        case KW_larger:    size = muldiv( parent, 6, 5 ); break;
        default:           break;       /* inherit, unset */
        }
        break;
    case VT_LENGTH:
        size = decl->unit == U_PCT ? muldiv( parent, decl->value.num, FIX_INT( 100 ) )
                                   : length_fix( cx, decl->value.num, decl->unit, parent );
        break;
    case VT_CALC: {
        const CALC *calc = (const CALC *)decl->value.ptr;

        size = fix_add( calc_length( cx, calc, parent ), muldiv( parent, calc->pct, FIX_INT( 100 ) ) );
        break;
    }
    default:
        break;
    }
    size = size < 0 ? 0 : size > FIX_INT( 1000 ) ? FIX_INT( 1000 ) : size;
    put( cx, &fields[P_FONT_SIZE], &size );
}

/* one property from the declaration that won it */
static void apply_decl( CTX *cx, int prop, const DECL *decl )
{
    const FIELD *field = &fields[prop];
    const INHERIT *inh = cx->style->inh;
    FIX          em = inh->font_size;
    int          keyword = decl->type == VT_KEYWORD ? (int)decl->value.num : -1;
    CLEN         len;
    uint32_t     color;
    uint8_t      byte;
    int16_t      pixels;
    uint16_t     weight;
    int32_t      whole;
    FIX          number;
    const void  *pointer;

    if ( field->conv == C_NONE ) {
        return;
    }
    if ( prop >= P_BORDER_TOP_COLOR && prop <= P_BORDER_LEFT_COLOR ) {
        cx->color_set |= 1U << (prop - P_BORDER_TOP_COLOR);
    } else if ( prop == P_TEXT_DECORATION_COLOR ) {
        cx->color_set |= 0x10;
    }
    if ( keyword == KW_inherit || keyword == KW_initial || keyword == KW_unset || keyword == KW_revert ) {
        if ( field->inherited ) {
            if ( keyword == KW_initial ) {
                put( cx, field, (const uint8_t *)&initial_inherit + field->offset );
            }
        } else if ( keyword == KW_inherit && cx->parent != NULL ) {
            put( cx, field, (const uint8_t *)cx->parent + field->offset );
        }
        return;
    }

    switch ( field->conv ) {
    case C_KEYWORD:
        if ( keyword < 0 ) {
            return;
        }
        byte = (uint8_t)keyword;
        put( cx, field, &byte );
        return;
    case C_LENGTH:
        mem_set( &len, 0, sizeof( len ) );
        to_clen( cx, decl, em, &len );
        put( cx, field, &len );
        return;
    case C_COLOR:
        color = keyword == KW_currentcolor ? inh->color : decl->type == VT_COLOR ? decl->value.color : 0;
        put( cx, field, &color );
        return;
    case C_PIXELS:
        mem_set( &len, 0, sizeof( len ) );
        to_clen( cx, decl, em, &len );
        whole = len.kind == L_LEN ? len.px : 0;
        pixels = (int16_t)(whole > 32000 ? 32000 : whole < -32000 ? -32000 : whole);
        put( cx, field, &pixels );
        return;
    case C_NUMBER:
        number = decl->type == VT_NUMBER ? decl->value.num : 0;
        put( cx, field, &number );
        return;
    default:
        break;
    }

    switch ( prop ) {
    case P_DISPLAY:
        /* a grid is laid out as the blocks it is made of */
        byte = (uint8_t)(keyword == KW_grid ? KW_block : keyword == KW_inline_grid ? KW_inline_block : keyword);
        put( cx, field, &byte );
        break;
    case P_BORDER_TOP_WIDTH:
    case P_BORDER_RIGHT_WIDTH:
    case P_BORDER_BOTTOM_WIDTH:
    case P_BORDER_LEFT_WIDTH:
        if ( keyword >= 0 ) {
            pixels = (int16_t)(keyword == KW_thin ? 1 : keyword == KW_thick ? 5 : 3);
        } else {
            FIX wide = 0;

            if ( decl->type == VT_LENGTH ) {
                wide = length_fix( cx, decl->value.num, decl->unit, em );
            } else if ( decl->type == VT_CALC ) {
                mem_set( &len, 0, sizeof( len ) );
                to_clen( cx, decl, em, &len );
                wide = FIX_INT( len.px < 0 ? 0 : len.px > 1000 ? 1000 : len.px );
            }
            /* a line thinner than a pixel is still a line */
            pixels = (int16_t)(wide <= 0 ? 0 : wide < FIX_ONE ? 1 : MIN( whole_pixels( wide ), 1000 ));
        }
        put( cx, field, &pixels );
        break;
    case P_BACKGROUND_IMAGE:
        pointer = decl->type == VT_URL ? decl->value.ptr : NULL;
        put( cx, field, &pointer );
        break;
    case P_FONT_FAMILY:
        if ( decl->type == VT_FONTS ) {
            pointer = decl->value.ptr;
            put( cx, field, &pointer );
        }
        break;
    case P_FONT_WEIGHT:
        if ( keyword == KW_bold ) {
            weight = 700;
        } else if ( keyword == KW_bolder ) {
            weight = (uint16_t)(inh->font_weight < 400 ? 400 : inh->font_weight < 600 ? 700 : 900);
        } else if ( keyword == KW_lighter ) {
            weight = (uint16_t)(inh->font_weight < 600 ? 100 : inh->font_weight < 800 ? 400 : 700);
        } else if ( decl->type == VT_INTEGER ) {
            weight = (uint16_t)decl->value.num;
        } else {
            weight = 400;
        }
        put( cx, field, &weight );
        break;
    case P_FONT_STYLE:
        byte = (uint8_t)(keyword == KW_italic || keyword == KW_oblique);
        put( cx, field, &byte );
        break;
    case P_LINE_HEIGHT:
        mem_set( &len, 0, sizeof( len ) );
        to_clen( cx, decl, em, &len );
        if ( len.kind == L_LEN && len.pct != 0 ) {
            /* a percentage is of the type size, here and now */
            len.px += whole_pixels( muldiv( em, len.pct, 100 * PCT_ONE ) );
            len.pct = 0;
        }
        if ( len.kind != L_LEN && len.kind != L_NUMBER ) {
            len.kind = L_NORMAL;
            len.px = 0;
        }
        put( cx, field, &len );
        break;
    case P_TEXT_ALIGN:
        if ( keyword == KW_match_parent ) {
            break;
        }
        byte = (uint8_t)(keyword == KW_start ? KW_left : keyword == KW_end ? KW_right : keyword);
        put( cx, field, &byte );
        break;
    case P_TEXT_DECORATION_LINE:
        byte = (uint8_t)(decl->type == VT_INTEGER ? decl->value.num : 0);
        put( cx, field, &byte );
        break;
    case P_OPACITY:
        number = decl->type == VT_NUMBER ? decl->value.num : FIX_ONE;
        byte = (uint8_t)(number <= 0 ? 0 : number >= FIX_ONE ? 255 : (number * 255) >> 16);
        put( cx, field, &byte );
        break;
    case P_Z_INDEX:
        whole = decl->type == VT_INTEGER ? decl->value.num : Z_AUTO;
        put( cx, field, &whole );
        break;
    case P_ORDER:
        whole = decl->type == VT_INTEGER ? decl->value.num : 0;
        pixels = (int16_t)(whole > 32000 ? 32000 : whole < -32000 ? -32000 : whole);
        put( cx, field, &pixels );
        break;
    case P_LIST_STYLE_TYPE:
        if ( decl->type == VT_STRING ) {
            if ( inh->list_marker != decl->value.ptr ) {
                own_inherit( cx )->list_marker = (const char *)decl->value.ptr;
            }
        } else if ( keyword >= 0 ) {
            if ( inh->list_marker != NULL ) {
                own_inherit( cx )->list_marker = NULL;
            }
            byte = (uint8_t)keyword;
            put( cx, field, &byte );
        }
        break;
    case P_CONTENT:
        pointer = decl->type == VT_CONTENT ? decl->value.ptr : NULL;
        put( cx, field, &pointer );
        break;
    case P_FILL:
    case P_STROKE:
        color = keyword == KW_currentcolor ? inh->color : decl->type == VT_COLOR ? decl->value.color : 0;
        put( cx, field, &color );
        break;
    default:
        break;
    }
}

static int blockified( int display )
{
    switch ( display ) {
    case KW_inline:
    case KW_inline_block:
    case KW_table_row_group:
    case KW_table_header_group:
    case KW_table_footer_group:
    case KW_table_row:
    case KW_table_cell:
    case KW_table_column:
    case KW_table_column_group:
    case KW_table_caption:
        return KW_block;
    case KW_inline_table:
        return KW_table;
    case KW_inline_flex:
        return KW_flex;
    default:
        return display;
    }
}

/* what one property's value makes of another's */
static void settle( CTX *cx )
{
    STYLE         *style = cx->style;
    const INHERIT *inh;
    int            side, atomic, passes = 0;
    uint8_t        decorations;
    uint32_t       deco_color;

    if ( style->display == KW_none ) {
        return;
    }
    if ( style->position == KW_sticky ) {
        style->position = KW_relative;
    }
    if ( style->position == KW_absolute || style->position == KW_fixed ) {
        style->floats = KW_none;
        style->display = (uint8_t)blockified( style->display );
    } else if ( style->floats != KW_none || cx->parent == NULL ||
                cx->parent->display == KW_flex || cx->parent->display == KW_inline_flex ) {
        /* what floats, the root, and what a flex box holds are blocks
           whatever they were called */
        style->display = (uint8_t)blockified( style->display );
    }
    if ( style->overflow_x == KW_clip ) {
        style->overflow_x = KW_hidden;
    }
    if ( style->overflow_y == KW_clip ) {
        style->overflow_y = KW_hidden;
    }
    if ( style->overflow_x != style->overflow_y ) {
        /* one way cut and the other not is not a thing: the other scrolls */
        if ( style->overflow_x == KW_visible ) {
            style->overflow_x = KW_auto;
        }
        if ( style->overflow_y == KW_visible ) {
            style->overflow_y = KW_auto;
        }
    }
    inh = style->inh;
    for ( side = 0; side < 4; side++ ) {
        if ( style->border_style[side] == KW_none || style->border_style[side] == KW_hidden ) {
            style->border_width[side] = 0;
        }
        if ( !(cx->color_set & (1U << side)) ) {
            style->border_color[side] = inh->color;
        }
    }
    if ( !(cx->color_set & 0x10) ) {
        style->text_decoration_color = inh->color;
    }

    /* lines under text: the element's own, and those of what it stands
       in unless it is a thing apart there */
    atomic = style->floats != KW_none || style->position == KW_absolute || style->position == KW_fixed ||
             style->display == KW_inline_block || style->display == KW_inline_table ||
             style->display == KW_inline_flex;
    passes = atomic || cx->parent == NULL ? 0 : cx->parent->inh->decorations;
    decorations = (uint8_t)(passes | style->text_decoration);
    deco_color = style->text_decoration != 0 ? style->text_decoration_color : inh->deco_color;
    if ( decorations != inh->decorations || (decorations != 0 && deco_color != inh->deco_color) ) {
        INHERIT *mine = own_inherit( cx );

        mine->decorations = decorations;
        mine->deco_color = deco_color;
    }
}

/* The style of the element (PE_NONE) or of one of its pseudo-elements,
   from the matches gathered; "parent" is the style it inherits from.
   NULL for a pseudo-element no rule makes. */
static STYLE *compute( CTX *cx, int pseudo, const STYLE *parent )
{
    const INHERIT *from = parent != NULL ? parent->inh : &initial_inherit;
    STYLE         *style;
    int            prop, centers;

    cx->parent = parent;
    cx->vars = gather_vars( cx, pseudo, from->vars );
    if ( !cascade( cx, pseudo ) && pseudo != PE_NONE ) {
        return NULL;
    }
    if ( pseudo != PE_NONE && cx->slot[P_CONTENT] == NULL ) {
        return NULL;            /* ::before with nothing to say is not there */
    }
    style = (STYLE *)arena_copy( cx->arena, &initial_style, sizeof( STYLE ) );
    style->inh = from;
    cx->style = style;
    cx->mine = NULL;
    cx->color_set = 0;
    if ( cx->vars != from->vars ) {
        own_inherit( cx )->vars = cx->vars;
    }

    if ( cx->slot[P_FONT_SIZE] != NULL ) {
        apply_font_size( cx, cx->slot[P_FONT_SIZE] );
    }
    if ( cx->slot[P_COLOR] != NULL ) {
        apply_decl( cx, P_COLOR, cx->slot[P_COLOR] );
    }
    for ( prop = P_NONE + 1; prop < P_CUSTOM; prop++ ) {
        if ( cx->slot[prop] != NULL && prop != P_FONT_SIZE && prop != P_COLOR ) {
            apply_decl( cx, prop, cx->slot[prop] );
        }
    }

    /* <center>, and align= on a block: the blocks inside go where the
       text goes - until a sheet says where the text goes */
    centers = 0;
    if ( pseudo == PE_NONE && cx->slot[P_TEXT_ALIGN] != NULL &&
         cx->slot[P_TEXT_ALIGN] == cx->base_slot[P_TEXT_ALIGN] ) {
        centers = cx->node->tag == A_center || node_has_attr( cx->node, A_align );
    } else if ( cx->slot[P_TEXT_ALIGN] == NULL ) {
        centers = style->inh->align_blocks;
    }
    if ( centers != style->inh->align_blocks ) {
        own_inherit( cx )->align_blocks = (uint8_t)centers;
    }

    settle( cx );
    if ( pseudo != PE_NONE && (style->display == KW_none || style->content == NULL) ) {
        return NULL;
    }
    return style;
}

/* ------------------------------------------------------------------ */
/* the whole page                                                      */
/* ------------------------------------------------------------------ */
void style_document( STYLER *styler )
{
    static CTX ctx;             /* big, and there is only ever one */
    CTX       *cx = &ctx;
    NODE      *root = styler->doc->root, *node;

    initial_init();
    selector_forget();          /* what was found out about siblings was of the tree before */
    styler->arena = arena_new( 32768 );
    styler->elements = 0;
    styler->shared = 0;
    mem_set( cx, 0, sizeof( CTX ) );
    mem_set( pending_cache, 0, sizeof( pending_cache ) );
    cx->st = styler;
    cx->arena = styler->arena;
    cx->root_size = FIX_INT( 16 );

    for ( node = root; node != NULL; node = node_after( node, root ) ) {
        node->style = NULL;
        node->before = NULL;
        node->after = NULL;
    }
    node = root->first;
    while ( node != NULL ) {
        const STYLE *parent;
        STYLE       *style;

        if ( node->type != NODE_ELEMENT ) {
            node = node_after( node, root );
            continue;
        }
        parent = node->parent->type == NODE_ELEMENT ? node->parent->style : NULL;
        cx->node = node;
        gather( cx );
        style = compute( cx, PE_NONE, parent );
        node->style = style;
        styler->elements++;
        styler->shared += cx->mine == NULL;
        if ( parent == NULL ) {
            cx->root_size = style->inh->font_size;
        }
        if ( style->display == KW_none ) {
            node = node_skip( node, root );     /* nothing under it is ever looked at */
            continue;
        }
        if ( !tag_is_void( node->tag ) ) {
            node->before = compute( cx, PE_BEFORE, style );
            node->after = compute( cx, PE_AFTER, style );
        }
        node = node_after( node, root );
    }
    /* the cache points into an arena the caller may free next */
    mem_set( pending_cache, 0, sizeof( pending_cache ) );
}

STYLE *style_anonymous( ARENA *arena, const STYLE *like, int display )
{
    STYLE *style;

    initial_init();
    style = (STYLE *)arena_copy( arena, &initial_style, sizeof( STYLE ) );
    style->inh = like->inh;
    style->display = (uint8_t)display;
    return style;
}

void style_content_text( const NODE *node, const STYLE *style, BUF *out )
{
    const CONTENT *item;
    const char    *text;

    for ( item = style->content; item != NULL; item = item->next ) {
        switch ( item->kind ) {
        case CI_STRING:
            buf_puts( out, item->text );
            break;
        case CI_ATTR:
            text = node_attr( node, item->attr );
            if ( text != NULL ) {
                buf_puts( out, text );
            }
            break;
        case CI_OPEN_QUOTE:
            buf_puts( out, "\xE2\x80\x9C" );
            break;
        default:
            buf_puts( out, "\xE2\x80\x9D" );
            break;
        }
    }
}

#ifdef CER_HOST
/* the host's check that "fields" stands in the order of the P_*s */
int style_tables_ok( void )
{
    int prop;

    for ( prop = 0; prop < P_COUNT; prop++ ) {
        if ( fields[prop].prop != prop ) {
            return 0;
        }
    }
    return 1;
}
#endif
