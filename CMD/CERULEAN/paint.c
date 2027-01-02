/*
 * PAINT.C - the boxes drawn, and what is under a point (BOX.H).
 *
 * THE ORDER.  For each box: its background and border; then, of what
 * it holds, what is positioned behind (a z-index below 0), the blocks
 * in the order of the page, the floats, the lines of text, and last
 * what is positioned, those with a z-index above 0 after the rest.
 * That is the order CSS asks for, done a box at a time and not a layer
 * at a time: right for pages as they are usually made.
 *
 * layout_hit walks the same way and keeps the last thing it meets at
 * the point, which is the one drawn on top.
 *
 * COLORS.  A color with some of what is under it showing through is
 * mixed with the color known to be under it - the nearest background
 * above - and drawn solid.  Text is drawn through gfx_cover over
 * whatever the picture holds.
 *
 * Only what lies between the top and the bottom of the clip rectangle
 * is visited at all: every box knows how far what is in it reaches
 * (box->top, box->bottom).
 */
#include "layint.h"
#include "forms.h"
#include "disp.h"

int input_kind( const NODE *node );     /* LAYOUT.C */

enum { PH_NONE, PH_BELOW, PH_FLOW, PH_FLOAT, PH_ABOVE, PH_TOP };

typedef struct {
    const LAYOUT *lay;
    int32_t  dx, dy;            /* a point of the page is this far from its place on the screen */
    int      x0, y0, x1, y1;    /* the clip rectangle, on the screen */
    uint32_t last_rgb;          /* the color last turned into a pixel number... */
    int      last_pixel;        /* ...and the number; -1 for none yet */
} PAINT;

static void paint_box( PAINT *pt, BOX *box, int32_t ox, int32_t oy, uint32_t under );

/* when a child of a box is drawn */
static int phase_of( const BOX *box, int in_lines )
{
    int32_t layer = box->style->z_index;

    if ( box->kind == BK_MARKER ) {
        return (box->flags & BF_OUTSIDE) ? PH_FLOW : PH_NONE;
    }
    if ( box->kind != BK_BLOCK && box->kind != BK_REPLACED ) {
        return PH_NONE;
    }
    if ( (box->flags & BF_ABS) || (box->style->position != KW_static && !in_lines && !(box->flags & BF_FLOAT)) ) {
        return layer == Z_AUTO || layer == 0 ? PH_ABOVE : layer < 0 ? PH_BELOW : PH_TOP;
    }
    if ( box->flags & BF_FLOAT ) {
        return PH_FLOAT;
    }
    return in_lines ? PH_NONE : PH_FLOW;
}

static int pixel_of( PAINT *pt, uint32_t rgb )
{
    rgb &= 0xFFFFFF;
    if ( pt->last_pixel < 0 || rgb != pt->last_rgb ) {
        pt->last_rgb = rgb;
        pt->last_pixel = gfx_rgb( rgb );
    }
    return pt->last_pixel;
}

/* "color" (0xAARRGGBB) over "under" */
static uint32_t over( uint32_t under, uint32_t color )
{
    uint32_t alpha = color >> 24, red, green, blue;

    if ( alpha >= 255 ) {
        return color & 0xFFFFFF;
    }
    red = (((color >> 16) & 0xFF) * alpha + ((under >> 16) & 0xFF) * (255 - alpha) + 127) / 255;
    green = (((color >> 8) & 0xFF) * alpha + ((under >> 8) & 0xFF) * (255 - alpha) + 127) / 255;
    blue = ((color & 0xFF) * alpha + (under & 0xFF) * (255 - alpha) + 127) / 255;
    return (red << 16) | (green << 8) | blue;
}

static void fill( PAINT *pt, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb )
{
    if ( w > 0 && h > 0 ) {
        gfx_rect( (int)(x + pt->dx), (int)(y + pt->dy), (int)w, (int)h, pixel_of( pt, rgb ) );
    }
}

/* the clip rectangle made smaller: 0 if nothing is left of it.  "keep"
   is what to give clip_back afterwards, either way. */
static int clip_in( PAINT *pt, int32_t x, int32_t y, int32_t w, int32_t h, PAINT *keep )
{
    int32_t left = x + pt->dx, top = y + pt->dy;

    *keep = *pt;
    pt->x0 = (int)MAX( (int32_t)pt->x0, left );
    pt->y0 = (int)MAX( (int32_t)pt->y0, top );
    pt->x1 = (int)MIN( (int32_t)pt->x1, left + w - 1 );
    pt->y1 = (int)MIN( (int32_t)pt->y1, top + h - 1 );
    if ( pt->x0 > pt->x1 || pt->y0 > pt->y1 ) {
        return 0;
    }
    gfx_clip( pt->x0, pt->y0, pt->x1, pt->y1 );
    return 1;
}

static void clip_back( PAINT *pt, const PAINT *keep )
{
    pt->x0 = keep->x0;
    pt->y0 = keep->y0;
    pt->x1 = keep->x1;
    pt->y1 = keep->y1;
    gfx_clip( pt->x0, pt->y0, pt->x1, pt->y1 );
}

/* ------------------------------------------------------------------ */
/* backgrounds and borders                                             */
/* ------------------------------------------------------------------ */
static uint32_t shade( uint32_t rgb, int lighter )
{
    uint32_t red = (rgb >> 16) & 0xFF, green = (rgb >> 8) & 0xFF, blue = rgb & 0xFF;

    if ( lighter ) {
        red += (255 - red) * 2 / 3;
        green += (255 - green) * 2 / 3;
        blue += (255 - blue) * 2 / 3;
    } else {
        red /= 2;
        green /= 2;
        blue /= 2;
    }
    return (red << 16) | (green << 8) | blue;
}

/* one side of a border: the rectangle it fills, drawn as its style says */
static void border_side( PAINT *pt, int side, int style, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb )
{
    int     flat = side == SIDE_TOP || side == SIDE_BOTTOM, near_side = side == SIDE_TOP || side == SIDE_LEFT;
    int32_t thick = flat ? h : w, length = flat ? w : h, step, at, third, shown;

    switch ( style ) {
    case KW_dotted: case KW_dashed:
        step = style == KW_dotted ? thick : thick * 3;
        if ( step < 1 ) {
            return;
        }
        /* from the last mark before the part that shows to the end of
           that part: a side may be far longer than the screen */
        at = (flat ? (int32_t)pt->x0 - pt->dx - x : (int32_t)pt->y0 - pt->dy - y) / (step * 2) * (step * 2);
        shown = (flat ? (int32_t)pt->x1 - pt->dx - x : (int32_t)pt->y1 - pt->dy - y) + 1;
        length = MIN( length, shown );
        for ( at = MAX( at, 0 ); at < length; at += step * 2 ) {
            if ( flat ) {
                fill( pt, x + at, y, MIN( step, length - at ), h, rgb );
            } else {
                fill( pt, x, y + at, w, MIN( step, length - at ), rgb );
            }
        }
        return;
    case KW_double:
        if ( thick >= 3 ) {
            third = (thick + 1) / 3;
            if ( flat ) {
                fill( pt, x, y, w, third, rgb );
                fill( pt, x, y + h - third, w, third, rgb );
            } else {
                fill( pt, x, y, third, h, rgb );
                fill( pt, x + w - third, y, third, h, rgb );
            }
            return;
        }
        break;
    case KW_inset:
        rgb = shade( rgb, !near_side );
        break;
    case KW_outset:
        rgb = shade( rgb, near_side );
        break;
    case KW_groove: case KW_ridge:
        if ( thick >= 2 ) {
            uint32_t outer = shade( rgb, (style == KW_ridge) == near_side );
            uint32_t inner = shade( rgb, (style == KW_ridge) != near_side );

            if ( flat ) {
                fill( pt, x, side == SIDE_TOP ? y : y + h / 2, w, h / 2, side == SIDE_TOP ? outer : inner );
                fill( pt, x, side == SIDE_TOP ? y + h / 2 : y, w, h - h / 2, side == SIDE_TOP ? inner : outer );
            } else {
                fill( pt, side == SIDE_LEFT ? x : x + w / 2, y, w / 2, h, side == SIDE_LEFT ? outer : inner );
                fill( pt, side == SIDE_LEFT ? x + w / 2 : x, y, w - w / 2, h, side == SIDE_LEFT ? inner : outer );
            }
            return;
        }
        break;
    }
    fill( pt, x, y, w, h, rgb );
}

/* A box's background and border in the rectangle x, y, w, h of the
   page; "sides" is which borders to draw (1 << SIDE_*).  -> the color
   that is under what is drawn next. */
static uint32_t paint_back( PAINT *pt, const BOX *box, int32_t x, int32_t y, int32_t w, int32_t h,
                            unsigned int sides, uint32_t under )
{
    const STYLE *style = box->style;
    uint32_t     back = style->background_color;
    int32_t      top = (sides & (1U << SIDE_TOP)) ? box->bor[SIDE_TOP] : 0;
    int32_t      bottom = (sides & (1U << SIDE_BOTTOM)) ? box->bor[SIDE_BOTTOM] : 0;
    int32_t      left = (sides & (1U << SIDE_LEFT)) ? box->bor[SIDE_LEFT] : 0;
    int32_t      right = (sides & (1U << SIDE_RIGHT)) ? box->bor[SIDE_RIGHT] : 0;

    if ( (back >> 24) == 0 ) {
        back = style->background_gradient;
    }
    if ( (back >> 24) != 0 ) {
        under = over( under, back );
        if ( style != pt->lay->canvas_back ) {  /* the page's own is there already */
            fill( pt, x, y, w, h, under );
        }
    }
    if ( style->background_image != NULL && pt->lay->owner != NULL && style != pt->lay->canvas_back ) {
        /* cut to the box, and set out from the corner of its padding */
        int32_t left_edge = MAX( (int32_t)pt->x0, x + pt->dx ), top_edge = MAX( (int32_t)pt->y0, y + pt->dy );
        int32_t right_edge = MIN( (int32_t)pt->x1, x + pt->dx + w - 1 );
        int32_t bottom_edge = MIN( (int32_t)pt->y1, y + pt->dy + h - 1 );

        if ( left_edge <= right_edge && top_edge <= bottom_edge ) {
            backdrop_draw( pt->lay->owner, style, (int)(x + left + pt->dx), (int)(y + top + pt->dy),
                           (int)(w - left - right), (int)(h - top - bottom),
                           (int)left_edge, (int)top_edge, (int)right_edge, (int)bottom_edge );
        }
    }
    if ( top > 0 && (style->border_color[SIDE_TOP] >> 24) != 0 ) {
        border_side( pt, SIDE_TOP, style->border_style[SIDE_TOP], x, y, w, top,
                     over( under, style->border_color[SIDE_TOP] ) );
    }
    if ( bottom > 0 && (style->border_color[SIDE_BOTTOM] >> 24) != 0 ) {
        border_side( pt, SIDE_BOTTOM, style->border_style[SIDE_BOTTOM], x, y + h - bottom, w, bottom,
                     over( under, style->border_color[SIDE_BOTTOM] ) );
    }
    if ( left > 0 && (style->border_color[SIDE_LEFT] >> 24) != 0 ) {
        border_side( pt, SIDE_LEFT, style->border_style[SIDE_LEFT], x, y + top, left, h - top - bottom,
                     over( under, style->border_color[SIDE_LEFT] ) );
    }
    if ( right > 0 && (style->border_color[SIDE_RIGHT] >> 24) != 0 ) {
        border_side( pt, SIDE_RIGHT, style->border_style[SIDE_RIGHT], x + w - right, y + top, right,
                     h - top - bottom, over( under, style->border_color[SIDE_RIGHT] ) );
    }
    return under;
}

/* ------------------------------------------------------------------ */
/* small shapes                                                        */
/* ------------------------------------------------------------------ */

#define DISC_MOST       2048

/* a disc "size" pixels across with its top left at x, y: row by row,
   each as wide as a circle is there */
static void disc( PAINT *pt, int32_t x, int32_t y, int32_t size, uint32_t rgb )
{
    int32_t row, across, inset, first, last;

    /* only the rows that show, of a disc no bigger than a screen */
    size = MIN( size, DISC_MOST );
    first = MAX( (int32_t)pt->y0 - pt->dy - y, 0 );
    last = MIN( (int32_t)pt->y1 - pt->dy - y, size - 1 );
    for ( row = first; row <= last; row++ ) {
        /* (2 row + 1 - size)^2 + across^2 <= size^2, in half pixels */
        int32_t from_mid = 2 * row + 1 - size, limit = size * size - from_mid * from_mid;

        for ( across = size; across > 0 && across * across > limit; across-- ) {
        }
        inset = (size - across) / 2;
        fill( pt, x + inset, y + row, size - 2 * inset, 1, rgb );
    }
}

/* a triangle pointing down (or right), "size" wide */
static void triangle( PAINT *pt, int32_t x, int32_t y, int32_t size, int right, uint32_t rgb )
{
    int32_t row, half = (size + 1) / 2;

    for ( row = 0; row < half; row++ ) {
        if ( right ) {
            fill( pt, x + row, y + row, 1, size - 2 * row, rgb );
        } else {
            fill( pt, x + row, y + row, size - 2 * row, 1, rgb );
        }
    }
}

/* ------------------------------------------------------------------ */
/* text                                                                */
/* ------------------------------------------------------------------ */
static void text_out( PAINT *pt, FONT *font, int32_t x, int32_t baseline, const char *text, unsigned int len,
                      const INHERIT *inh, uint32_t rgb )
{
    int          pixel = pixel_of( pt, rgb ), space;
    unsigned int from = 0, at;

    if ( inh == NULL || inh->word_spacing == 0 ) {
        font_draw( font, (int)(x + pt->dx), (int)(baseline + pt->dy), text, len, inh != NULL ? inh->letter_spacing : 0,
                   pixel, -1 );
        return;
    }
    /* spaces are wider than the font makes them: a word at a time */
    space = font_advance( font, ' ' ) + inh->letter_spacing + inh->word_spacing;
    for ( at = 0; at <= len; at++ ) {
        if ( at == len || text[at] == ' ' ) {
            if ( at > from ) {
                font_draw( font, (int)(x + pt->dx), (int)(baseline + pt->dy), text + from, at - from,
                           inh->letter_spacing, pixel, -1 );
                x += font_width( font, text + from, at - from, inh->letter_spacing );
            }
            x += at < len ? space : 0;
            from = at + 1;
        }
    }
}

/* text kept inside a rectangle */
static void text_in( PAINT *pt, FONT *font, int32_t x, int32_t y, int32_t w, int32_t h, int32_t baseline,
                     const char *text, unsigned int len, uint32_t rgb, int centered )
{
    PAINT   keep;
    int32_t left = x;

    if ( len == 0 ) {
        return;
    }
    if ( centered ) {
        left += MAX( (w - font_width( font, text, len, 0 )) / 2, 0 );
    }
    if ( clip_in( pt, x, y, w, h, &keep ) ) {
        text_out( pt, font, left, baseline, text, len, NULL, rgb );
    }
    clip_back( pt, &keep );
}

static void decorate( PAINT *pt, const FRAG *frag, FONT *font, int32_t x, int32_t baseline )
{
    const INHERIT *inh = frag->box->style->inh;
    int            ascent, descent, gap, thick;
    uint32_t       rgb = inh->deco_color & 0xFFFFFF;

    if ( inh->decorations == 0 || frag->w <= 0 ) {
        return;
    }
    font_metrics( font, &ascent, &descent, &gap );
    thick = MAX( font_size( font ) / 14, 1 );
    if ( inh->decorations & DECO_UNDERLINE ) {
        fill( pt, x, baseline + MAX( descent / 4, 1 ), frag->w, thick, rgb );
    }
    if ( inh->decorations & DECO_OVERLINE ) {
        fill( pt, x, baseline - ascent, frag->w, thick, rgb );
    }
    if ( inh->decorations & DECO_THROUGH ) {
        fill( pt, x, baseline - ascent * 3 / 10, frag->w, thick, rgb );
    }
}

/* ------------------------------------------------------------------ */
/* the text in fields and text areas                                   */
/* ------------------------------------------------------------------ */

/* how wide "len" bytes of a field's text are as they are shown: a
   secret field shows a star for each character */
static int32_t field_width( FONT *font, int secret, const char *text, unsigned int len )
{
    if ( secret ) {
        return (int32_t)utf8_count( text, len ) * font_advance( font, '*' );
    }
    return font_width( font, text, len, 0 );
}

/* the bytes of a line of text before the point "along" pixels into it,
   to the nearest character's edge */
static unsigned int line_point( FONT *font, int secret, const char *text, unsigned int len, int32_t along )
{
    const char *pos = text, *end = text + len, *before;
    int32_t     used = 0, wide;
    uint32_t    code;

    while ( pos < end ) {
        before = pos;
        code = utf8_next( &pos, end );
        wide = font_advance( font, secret ? '*' : code );
        if ( along < used + (wide + 1) / 2 ) {
            return (unsigned int)(before - text);
        }
        used += wide;
    }
    return len;
}

/* A text area's line that starts at byte "from" (which is below "len")
   in a box "width" wide -> where the next line starts, and *shown the
   bytes of this one that are drawn.  A word is kept whole where a line
   can hold one; a line end in the text ends the line and is not drawn. */
static unsigned int area_line( FONT *font, const char *text, unsigned int len, unsigned int from, int32_t width,
                               unsigned int *shown )
{
    const char  *pos = text + from, *end = text + len, *before;
    unsigned int space = 0;             /* the byte after the line's last space; 0 for none */
    int32_t      used = 0;
    uint32_t     code;

    while ( pos < end ) {
        before = pos;
        code = utf8_next( &pos, end );
        if ( code == '\n' ) {
            *shown = (unsigned int)(before - text) - from;
            return (unsigned int)(pos - text);
        }
        used += font_advance( font, code );
        if ( used > width && (unsigned int)(before - text) > from ) {
            unsigned int stop = space != 0 ? space : (unsigned int)(before - text);

            *shown = stop - from;
            return stop;
        }
        if ( code == ' ' ) {
            space = (unsigned int)(pos - text);
        }
    }
    *shown = len - from;
    return len;
}

/* Where byte "caret" of a text area's text is: *line, from 0, and
   *along it in pixels.  -> how many lines the text makes (one at
   least: after a line end at the very end, and in no text at all, is
   a line with nothing on it). */
static int area_find( FONT *font, const char *text, unsigned int len, int32_t width, unsigned int caret,
                      int *line, int32_t *along )
{
    unsigned int from = 0, next, shown;
    int          count = 0, found = 0;

    *line = 0;
    *along = 0;
    while ( from < len ) {
        next = area_line( font, text, len, from, width, &shown );
        /* a caret at the place a line was folded is at the start of
           the next one; at the end of the text it is on the last line */
        if ( !found && caret >= from && (caret < next || (next >= len && text[len - 1] != '\n')) ) {
            found = 1;
            *line = count;
            *along = font_width( font, text + from, MIN( caret - from, shown ), 0 );
        }
        count++;
        from = next;
    }
    if ( len == 0 || text[len - 1] == '\n' ) {
        if ( !found ) {
            *line = count;
        }
        count++;
    }
    return count;
}

/* the byte of a text area's text nearest the point "along" pixels from
   the text's left and "down" from its top; lines are "step" apart */
static unsigned int area_point( FONT *font, const char *text, unsigned int len, int32_t width, int32_t step,
                                int32_t along, int32_t down )
{
    unsigned int from = 0, next, shown;
    int32_t      top = 0;

    while ( from < len ) {
        next = area_line( font, text, len, from, width, &shown );
        if ( down < top + step || (next >= len && text[len - 1] != '\n') ) {
            return from + line_point( font, 0, text + from, shown, along );
        }
        top += step;
        from = next;
    }
    return len;
}

/* a field's or a text area's box: where its contents are on the page */
static BOX *control_box( LAYOUT *lay, const NODE *node, FONT **font, int32_t *cx, int32_t *cy, int32_t *cw, int32_t *ch )
{
    BOX    *box = node->box;
    int32_t x, y;

    if ( box == NULL || node->control == NULL ) {
        return NULL;
    }
    box_place( box, &x, &y );
    *cx = x + edge_left( box );
    *cy = y + edge_top( box );
    *cw = box->w - edge_w( box );
    *ch = box->h - edge_h( box );
    *font = box_font( lay, box );
    return *cw > 0 && *ch > 0 ? box : NULL;
}

int control_caret( LAYOUT *lay, NODE *node, int32_t *x, int32_t *y, int32_t *h )
{
    CONTROL    *ctl = (CONTROL *)node->control;
    FONT       *font;
    int32_t     cx, cy, cw, ch, along, whole, top, most, step;
    BOX        *box = control_box( lay, node, &font, &cx, &cy, &cw, &ch );
    int         ascent, descent, gap, line, lines;
    const char *text;
    unsigned int caret;

    if ( box == NULL ) {
        return 0;
    }
    font_metrics( font, &ascent, &descent, &gap );
    text = (const char *)ctl->text.data;
    caret = MIN( ctl->caret, ctl->text.len );
    if ( node->tag == A_textarea ) {
        step = MAX( line_height( box->style, font ), 1 );
        lines = area_find( font, text, ctl->text.len, cw, caret, &line, &along );
        top = (int32_t)line * step;
        most = MAX( (int32_t)lines * step - ch, 0 );
        if ( top < ctl->scroll_y ) {
            ctl->scroll_y = top;
        }
        if ( top + step > ctl->scroll_y + ch ) {
            ctl->scroll_y = top + step - ch;
        }
        ctl->scroll_y = MAX( MIN( ctl->scroll_y, most ), 0 );
        *x = cx + along;
        *y = cy + top - ctl->scroll_y;
        *h = MIN( (int32_t)(ascent + descent), step );
    } else {
        along = field_width( font, form_secret( node ), text, caret );
        whole = field_width( font, form_secret( node ), text, ctl->text.len );
        if ( along - ctl->scroll_x > cw - 1 ) {
            ctl->scroll_x = along - cw + 1;
        }
        if ( along < ctl->scroll_x ) {
            ctl->scroll_x = along;
        }
        if ( whole < cw ) {
            ctl->scroll_x = 0;
        }
        *x = cx + along - ctl->scroll_x;
        *y = cy + (ch - ascent - descent) / 2;
        *h = ascent + descent;
    }
    return 1;
}

unsigned int control_point( LAYOUT *lay, NODE *node, int32_t x, int32_t y )
{
    CONTROL *ctl = (CONTROL *)node->control;
    FONT    *font;
    int32_t  cx, cy, cw, ch;
    BOX     *box = control_box( lay, node, &font, &cx, &cy, &cw, &ch );

    if ( box == NULL ) {
        return ctl != NULL ? ctl->caret : 0;
    }
    if ( node->tag == A_textarea ) {
        return area_point( font, (const char *)ctl->text.data, ctl->text.len, cw,
                           MAX( line_height( box->style, font ), 1 ), x - cx, MAX( y - cy + ctl->scroll_y, 0 ) );
    }
    return line_point( font, form_secret( node ), (const char *)ctl->text.data, ctl->text.len, x - cx + ctl->scroll_x );
}

/* ------------------------------------------------------------------ */
/* pictures and controls                                               */
/* ------------------------------------------------------------------ */
static void paint_object( PAINT *pt, BOX *box, int32_t x, int32_t y, uint32_t under )
{
    const NODE  *node = box->node, *option;
    const STYLE *style = box->style;
    FONT        *font = box_font( (LAYOUT *)pt->lay, box );
    uint32_t     ink = over( under, style->inh->color );
    int32_t      cx = x + edge_left( box ), cy = y + edge_top( box );
    int32_t      cw = box->w - edge_w( box ), ch = box->h - edge_h( box ), baseline;
    const CONTROL *ctl = node->tag == A_img ? NULL : (const CONTROL *)node->control;
    int          ascent, descent, gap, checked;
    unsigned int count;
    const char  *text;
    BUF          label;
    PAINT        keep;

    if ( cw <= 0 || ch <= 0 ) {
        return;
    }
    font_metrics( font, &ascent, &descent, &gap );
    baseline = cy + (ch - ascent - descent) / 2 + ascent;
    switch ( node->tag ) {
    case A_img:
        if ( box->u.obj.image != NULL &&
             picture_draw( pt->lay->owner, box->u.obj.image, (int)(cx + pt->dx), (int)(cy + pt->dy), (int)cw, (int)ch,
                           pt->x0, pt->y0, pt->x1, pt->y1 ) ) {
            break;
        }
        text = node_attr( node, A_alt );
        if ( text != NULL ) {
            text_in( pt, font, cx, cy, cw, ch, cy + ascent, text, str_len( text ), ink, 0 );
        }
        break;
    case A_input:
        checked = form_checked( node );
        switch ( input_kind( node ) ) {
        case 1:
            text = node_attr( node, A_value );
            if ( text == NULL ) {
                text = node_attr( node, A_type ) != NULL && str_ieq( node_attr( node, A_type ), "reset" )
                       ? "Reset" : node_attr( node, A_type ) != NULL &&
                                   str_ieq( node_attr( node, A_type ), "submit" ) ? "Submit" : "";
            }
            text_in( pt, font, cx, cy, cw, ch, baseline, text, str_len( text ), ink, 1 );
            break;
        case 2:
            text = node_attr( node, A_type );
            if ( text != NULL && str_ieq( text, "radio" ) ) {
                disc( pt, cx, cy, MIN( cw, ch ), 0x808080 );
                disc( pt, cx + 1, cy + 1, MIN( cw, ch ) - 2, 0xFFFFFF );
                if ( checked ) {
                    disc( pt, cx + 4, cy + 4, MIN( cw, ch ) - 8, 0x000000 );
                }
            } else {
                fill( pt, cx, cy, cw, ch, 0x808080 );
                fill( pt, cx + 1, cy + 1, cw - 2, ch - 2, 0xFFFFFF );
                if ( checked ) {
                    fill( pt, cx + 3, cy + 3, cw - 6, ch - 6, 0x000000 );
                }
            }
            break;
        case 3:
            text = node_attr( node, A_alt );
            if ( text != NULL ) {
                text_in( pt, font, cx, cy, cw, ch, baseline, text, str_len( text ), ink, 0 );
            }
            break;
        default:
            text = form_text( node, &count );
            if ( text != NULL && count > 0 ) {
                /* moved left by as much as keeps the caret in the box */
                int32_t left = cx - (ctl != NULL ? ctl->scroll_x : 0);

                if ( clip_in( pt, cx, cy, cw, ch, &keep ) ) {
                    if ( form_secret( node ) ) {
                        unsigned int stars = utf8_count( text, count );

                        for ( ; stars > 0; stars-- ) {
                            text_out( pt, font, left, baseline, "*", 1, NULL, ink );
                            left += font_advance( font, '*' );
                        }
                    } else {
                        text_out( pt, font, left, baseline, text, count, NULL, ink );
                    }
                }
                clip_back( pt, &keep );
            } else {
                text = node_attr( node, A_placeholder );
                if ( text != NULL ) {
                    text_in( pt, font, cx, cy, cw, ch, baseline, text, str_len( text ), over( under, 0x80808080UL ), 0 );
                }
            }
            break;
        }
        break;
    case A_select:
        option = form_chosen( node );
        if ( option != NULL ) {
            buf_init( &label );
            form_option_label( option, &label );
            if ( label.len > 0 ) {
                text_in( pt, font, cx, cy, cw - 16, ch, baseline, (const char *)label.data, label.len, ink, 0 );
            }
            buf_free( &label );
        }
        fill( pt, cx + cw - 16, cy, 16, ch, 0xC0C0C0 );
        fill( pt, cx + cw - 16, cy, 1, ch, 0xFFFFFF );
        triangle( pt, cx + cw - 12, cy + ch / 2 - 2, 7, 0, 0x000000 );
        break;
    case A_textarea:
        buf_init( &label );
        text = form_text( node, &count );
        if ( text == NULL ) {
            node_text( node, &label );  /* nothing typed yet: the page's own words */
            text = (const char *)label.data;
            count = label.len;
        }
        if ( count > 0 && !label.failed && clip_in( pt, cx, cy, cw, ch, &keep ) ) {
            unsigned int from = 0, next, shown;
            int32_t      step = MAX( line_height( style, font ), 1 );
            int32_t      line = cy + ascent - (ctl != NULL ? ctl->scroll_y : 0);

            while ( from < count && line - ascent < cy + ch ) {
                next = area_line( font, text, count, from, cw, &shown );
                if ( shown > 0 && line + descent >= cy ) {
                    text_out( pt, font, cx, line, text + from, shown, NULL, ink );
                }
                from = next;
                line += step;
            }
        }
        if ( count > 0 && !label.failed ) {
            clip_back( pt, &keep );
        }
        buf_free( &label );
        break;
    default:
        break;
    }
}

static void paint_marker( PAINT *pt, BOX *box, int32_t x, int32_t y, uint32_t under )
{
    const INHERIT *inh = box->style->inh;
    FONT          *font = box_font( (LAYOUT *)pt->lay, box );
    uint32_t       ink = over( under, inh->color );
    int32_t        size = font_size( font ), dot = MAX( (size + 2) / 3, 3 ), top;

    if ( box->u.text.len > 0 ) {
        text_out( pt, font, x, y + box->baseline, box->u.text.chars, box->u.text.len, NULL, ink );
        return;
    }
    top = y + box->baseline - size / 3 - dot / 2;
    switch ( inh->list_style_type ) {
    case KW_circle:
        disc( pt, x, top, dot, ink );
        disc( pt, x + 1, top + 1, dot - 2, under );
        break;
    case KW_square:
        fill( pt, x, top, dot, dot, ink );
        break;
    case KW_disclosure_open:
        triangle( pt, x, top + 1, dot + 2, 0, ink );
        break;
    case KW_disclosure_closed:
        triangle( pt, x + 1, top - 1, dot + 2, 1, ink );
        break;
    default:
        disc( pt, x, top, dot, ink );
        break;
    }
}

/* ------------------------------------------------------------------ */
/* the walk                                                            */
/* ------------------------------------------------------------------ */

/* the children of a box that are drawn in "phase", those under its
   elements in lines among them */
static void paint_kids( PAINT *pt, BOX *parent, int32_t x, int32_t y, uint32_t under, int phase, int in_lines )
{
    BOX *child;

    for ( child = parent->first; child != NULL; child = child->next ) {
        if ( child->kind == BK_INLINE ) {
            paint_kids( pt, child, x, y, under, phase, in_lines );
        } else if ( phase_of( child, in_lines ) == phase ) {
            paint_box( pt, child, x, y, under );
        }
    }
}

static void paint_lines( PAINT *pt, BOX *box, int32_t x, int32_t y, uint32_t under )
{
    LINE    *line;
    FRAG    *frag;
    BOX     *piece;
    FONT    *font;
    int32_t  baseline, top;
    int      ascent, descent, gap;
    unsigned int sides;

    for ( line = box->lines; line != NULL; line = line->next ) {
        /* tall letters and what is raised can reach out of a line: a
           line's own height is left as slack either way */
        if ( y + line->y + 2 * line->h + pt->dy < pt->y0 || y + line->y - line->h + pt->dy > pt->y1 ) {
            continue;
        }
        baseline = y + line->y + line->baseline;
        for ( frag = line->frags; frag != NULL; frag = frag->next ) {
            piece = frag->box;
            switch ( frag->kind ) {
            case FR_BOX:
                paint_box( pt, piece, x, y, under );
                break;
            case FR_INLINE:
                if ( piece->style->inh->visibility != KW_visible ||
                     ((piece->style->background_color >> 24) == 0 &&
                      (piece->style->background_gradient >> 24) == 0 && edge_w( piece ) + edge_h( piece ) == 0) ) {
                    break;
                }
                font = box_font( (LAYOUT *)pt->lay, piece );
                font_metrics( font, &ascent, &descent, &gap );
                top = baseline - frag->rise - ascent - edge_top( piece );
                sides = (1U << SIDE_TOP) | (1U << SIDE_BOTTOM) |
                        ((frag->flags & FF_FIRST) ? 1U << SIDE_LEFT : 0) |
                        ((frag->flags & FF_LAST) ? 1U << SIDE_RIGHT : 0);
                paint_back( pt, piece, x + frag->x, top, frag->w, ascent + descent + edge_h( piece ), sides, under );
                break;
            default:
                if ( piece->style->inh->visibility != KW_visible || frag->len == 0 ) {
                    break;
                }
                font = box_font( (LAYOUT *)pt->lay, piece );
                text_out( pt, font, x + frag->x, baseline - frag->rise, piece->u.text.chars + frag->start,
                          frag->len, piece->style->inh, over( under, piece->style->inh->color ) );
                decorate( pt, frag, font, x + frag->x, baseline - frag->rise );
                break;
            }
        }
    }
}

static void paint_box( PAINT *pt, BOX *box, int32_t ox, int32_t oy, uint32_t under )
{
    int32_t x = ox + box->x, y = oy + box->y;
    int     shown = box->style->inh->visibility == KW_visible, in_lines;
    PAINT   keep;

    if ( y + box->bottom + pt->dy < pt->y0 || y + box->top + pt->dy > pt->y1 || box->style->opacity == 0 ) {
        return;
    }
    if ( box->kind == BK_MARKER ) {
        if ( shown ) {
            paint_marker( pt, box, x, y, under );
        }
        return;
    }
    if ( shown ) {
        under = paint_back( pt, box, x, y, box->w, box->h, 15, under );
    }
    if ( box->kind == BK_REPLACED ) {
        if ( shown ) {
            paint_object( pt, box, x, y, under );
        }
        return;
    }
    if ( (box->flags & BF_CLIP) &&
         !clip_in( pt, x + box->bor[SIDE_LEFT], y + box->bor[SIDE_TOP],
                   box->w - box->bor[SIDE_LEFT] - box->bor[SIDE_RIGHT],
                   box->h - box->bor[SIDE_TOP] - box->bor[SIDE_BOTTOM], &keep ) ) {
        clip_back( pt, &keep );
        return;
    }
    in_lines = (box->flags & BF_INLINES) != 0;
    paint_kids( pt, box, x, y, under, PH_BELOW, in_lines );
    paint_kids( pt, box, x, y, under, PH_FLOW, in_lines );
    paint_kids( pt, box, x, y, under, PH_FLOAT, in_lines );
    if ( in_lines ) {
        paint_lines( pt, box, x, y, under );
    }
    paint_kids( pt, box, x, y, under, PH_ABOVE, in_lines );
    paint_kids( pt, box, x, y, under, PH_TOP, in_lines );
    if ( box->flags & BF_CLIP ) {
        clip_back( pt, &keep );
    }
}

void paint_document( const LAYOUT *lay, int screen_x, int screen_y, int32_t scroll_x, int32_t scroll_y,
                     int clip_x0, int clip_y0, int clip_x1, int clip_y1 )
{
    PAINT pt;

    if ( clip_x0 > clip_x1 || clip_y0 > clip_y1 ) {
        return;
    }
    pt.lay = lay;
    pt.dx = screen_x - scroll_x;
    pt.dy = screen_y - scroll_y;
    pt.x0 = clip_x0;
    pt.y0 = clip_y0;
    pt.x1 = clip_x1;
    pt.y1 = clip_y1;
    pt.last_rgb = 0;
    pt.last_pixel = -1;
    gfx_clip( clip_x0, clip_y0, clip_x1, clip_y1 );
    gfx_rect( clip_x0, clip_y0, clip_x1 - clip_x0 + 1, clip_y1 - clip_y0 + 1, pixel_of( &pt, lay->canvas ) );
    if ( lay->canvas_back != NULL && lay->canvas_back->background_image != NULL && lay->owner != NULL ) {
        /* the page's picture, set out from the page's corner and as far
           as the page or the window reaches */
        backdrop_draw( lay->owner, lay->canvas_back, (int)pt.dx, (int)pt.dy,
                       (int)MAX( lay->doc_w, (int32_t)lay->view_w ), (int)MAX( lay->doc_h, (int32_t)lay->view_h ),
                       clip_x0, clip_y0, clip_x1, clip_y1 );
    }
    if ( lay->root != NULL ) {
        paint_box( &pt, lay->root, 0, 0, lay->canvas );
    }
    gfx_clip( clip_x0, clip_y0, clip_x1, clip_y1 );
}

/* ------------------------------------------------------------------ */
/* what is at a point                                                  */
/* ------------------------------------------------------------------ */
typedef struct {
    int32_t x, y;
    BOX    *found;
} HIT;

static void hit_box( HIT *ht, BOX *box, int32_t ox, int32_t oy );

static void hit_kids( HIT *ht, BOX *parent, int32_t x, int32_t y, int phase, int in_lines )
{
    BOX *child;

    for ( child = parent->first; child != NULL; child = child->next ) {
        if ( child->kind == BK_INLINE ) {
            hit_kids( ht, child, x, y, phase, in_lines );
        } else if ( phase_of( child, in_lines ) == phase ) {
            hit_box( ht, child, x, y );
        }
    }
}

static void hit_box( HIT *ht, BOX *box, int32_t ox, int32_t oy )
{
    int32_t x = ox + box->x, y = oy + box->y;
    int     inside, in_lines;
    LINE   *line;
    FRAG   *frag;

    if ( ht->y < y + box->top || ht->y >= y + box->bottom || box->style->opacity == 0 ) {
        return;
    }
    inside = ht->x >= x && ht->x < x + box->w && ht->y >= y && ht->y < y + box->h;
    if ( inside && box->style->inh->visibility == KW_visible ) {
        ht->found = box;
    }
    if ( box->kind != BK_BLOCK || ((box->flags & BF_CLIP) && !inside) ) {
        return;
    }
    in_lines = (box->flags & BF_INLINES) != 0;
    hit_kids( ht, box, x, y, PH_BELOW, in_lines );
    hit_kids( ht, box, x, y, PH_FLOW, in_lines );
    hit_kids( ht, box, x, y, PH_FLOAT, in_lines );
    for ( line = box->lines; line != NULL; line = line->next ) {
        if ( ht->y < y + line->y || ht->y >= y + line->y + line->h ) {
            continue;
        }
        for ( frag = line->frags; frag != NULL; frag = frag->next ) {
            if ( frag->kind == FR_BOX ) {
                hit_box( ht, frag->box, x, y );
            } else if ( ht->x >= x + frag->x && ht->x < x + frag->x + frag->w &&
                        frag->box->style->inh->visibility == KW_visible ) {
                ht->found = frag->box;
            }
        }
    }
    hit_kids( ht, box, x, y, PH_ABOVE, in_lines );
    hit_kids( ht, box, x, y, PH_TOP, in_lines );
}

BOX *layout_hit( const LAYOUT *lay, int32_t x, int32_t y )
{
    HIT ht;

    ht.x = x;
    ht.y = y;
    ht.found = NULL;
    if ( lay->root != NULL ) {
        hit_box( &ht, lay->root, 0, 0 );
    }
    return ht.found;
}
