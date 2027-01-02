/*
 * LAYOUT.C - where the boxes go: sizes, blocks one under another,
 * floats, and what is positioned (BOX.H).
 *
 * THE ORDER OF THINGS.  A box's width comes from outside it - its
 * holder's width, or for a float, a cell or the like the narrowest its
 * contents allow (box_intrinsic) - then its contents are laid out at
 * that width, and that gives its height.  So the work is one walk down
 * the boxes, with a second, cheaper walk (the "intrinsic" one, kept in
 * each box once made) wherever a width depends on contents.
 *
 * MARGINS BETWEEN BLOCKS FOLD: the gap between two is the larger of
 * their margins, and a block's first child's top margin is the
 * block's own when nothing (a border, padding) is between them.  A
 * box's mar[] holds what is left to it after folding.
 *
 * FLOATS are kept, as rectangles, by the nearest box above that keeps
 * its floats inside it (BF_BFC); lines and such boxes go round them.
 *
 * WHAT IS POSITIONED (absolute, fixed) waits until the box it is
 * placed in has its size, and is laid out then.  "fixed" is placed on
 * the page like "absolute": it does not stay put when the page moves.
 */
#include "layint.h"

#define NOWHERE         (-0x40000000L)

BOX *box_holder( const BOX *box )
{
    BOX *up = box->parent;

    while ( up != NULL && up->kind != BK_BLOCK ) {
        up = up->parent;
    }
    return up;
}

void box_place( const BOX *box, int32_t *x, int32_t *y )
{
    *x = *y = 0;
    for ( ; box != NULL; box = box_holder( box ) ) {
        *x += box->x;
        *y += box->y;
    }
}

FONT *box_font( LAYOUT *lay, BOX *box )
{
    if ( box->font == NULL ) {
        const INHERIT *inh = box->style->inh;

        box->font = font_get( lay->owner, inh->fonts, inh->font_size, inh->font_weight, inh->font_italic );
    }
    return box->font;
}

int line_height( const STYLE *style, FONT *font )
{
    const CLEN *asked = &style->inh->line_height;
    int         ascent, descent, gap, height;

    if ( asked->kind == L_NUMBER ) {
        height = (int)FIX_ROUND( fix_mul( asked->px, style->inh->font_size ) );
    } else if ( asked->kind == L_LEN ) {
        height = (int)clen_px( asked, FIX_ROUND( style->inh->font_size ) );
    } else {
        font_metrics( font, &ascent, &descent, &gap );
        height = ascent + descent + gap;
    }
    return height < 0 ? 0 : height > 4000 ? 4000 : height;
}

static int32_t held( int32_t value, int32_t low, int32_t high )
{
    return value < low ? low : value > high ? high : value;
}

void box_edges( BOX *box, int32_t cb_w )
{
    const STYLE *style = box->style;
    int          side, bare;

    /* a row and a row group are only where their cells are */
    bare = (box->flags & BF_ANON) || (box->kind == BK_BLOCK && is_table_part( box ) &&
                                      box->display != KW_table_cell && box->display != KW_table_caption);
    for ( side = 0; side < 4; side++ ) {
        if ( bare || box->kind == BK_TEXT || box->kind == BK_BREAK || box->kind == BK_MARKER ) {
            box->pad[side] = box->bor[side] = 0;
            box->mar[side] = 0;
            continue;
        }
        box->pad[side] = (int16_t)held( clen_px( &style->padding[side], cb_w < 0 ? 0 : cb_w ), 0, 16000 );
        box->bor[side] = (int16_t)held( style->border_width[side], 0, 4000 );
        box->mar[side] = style->margin[side].kind == L_LEN && box->display != KW_table_cell
                         ? held( clen_px( &style->margin[side], cb_w < 0 ? 0 : cb_w ), -100000L, 100000L ) : 0;
    }
    if ( box->flags & (BF_NOLEFT | BF_NOTOP | BF_NORIGHT | BF_NOBOTTOM) ) {
        if ( box->flags & BF_NOLEFT ) {
            box->bor[SIDE_LEFT] = 0;
        }
        if ( box->flags & BF_NOTOP ) {
            box->bor[SIDE_TOP] = 0;
        }
        if ( box->flags & BF_NORIGHT ) {
            box->bor[SIDE_RIGHT] = 0;
        }
        if ( box->flags & BF_NOBOTTOM ) {
            box->bor[SIDE_BOTTOM] = 0;
        }
    }
}

int32_t box_asked( const BOX *box, const CLEN *len, int32_t cb, int across )
{
    int32_t value, edges = across ? edge_w( box ) : edge_h( box );

    if ( len->kind != L_LEN || (len->pct != 0 && cb < 0) ) {
        return -1;
    }
    value = held( clen_px( len, cb ), 0, 4000000L );
    if ( box->style->box_sizing != KW_border_box ) {
        value += edges;
    }
    return MAX( value, edges );
}

int32_t box_clamp_w( const BOX *box, int32_t width, int32_t cb_w )
{
    int32_t most = box_asked( box, &box->style->max_width, cb_w, 1 );
    int32_t least = box_asked( box, &box->style->min_width, cb_w, 1 );

    if ( most >= 0 && width > most ) {
        width = most;
    }
    if ( least >= 0 && width < least ) {
        width = least;
    }
    return width;
}

int32_t box_clamp_h( const BOX *box, int32_t height, int32_t cb_h )
{
    int32_t most = box_asked( box, &box->style->max_height, cb_h, 0 );
    int32_t least = box_asked( box, &box->style->min_height, cb_h, 0 );

    if ( most >= 0 && height > most ) {
        height = most;
    }
    if ( least >= 0 && height < least ) {
        height = least;
    }
    return height;
}

void box_nudge( BOX *box, int32_t cb_w, int32_t cb_h )
{
    const STYLE *style = box->style;

    if ( style->position != KW_relative ) {
        return;
    }
    if ( style->inset[SIDE_LEFT].kind == L_LEN ) {
        box->x += clen_px( &style->inset[SIDE_LEFT], cb_w );
    } else if ( style->inset[SIDE_RIGHT].kind == L_LEN ) {
        box->x -= clen_px( &style->inset[SIDE_RIGHT], cb_w );
    }
    if ( style->inset[SIDE_TOP].kind == L_LEN && (style->inset[SIDE_TOP].pct == 0 || cb_h >= 0) ) {
        box->y += clen_px( &style->inset[SIDE_TOP], cb_h );
    } else if ( style->inset[SIDE_BOTTOM].kind == L_LEN && (style->inset[SIDE_BOTTOM].pct == 0 || cb_h >= 0) ) {
        box->y -= clen_px( &style->inset[SIDE_BOTTOM], cb_h );
    }
}

/* ------------------------------------------------------------------ */
/* things with a size of their own                                     */
/* ------------------------------------------------------------------ */
static const char *input_label( const NODE *node )
{
    const char *type = node_attr( node, A_type ), *value = node_attr( node, A_value );

    if ( value != NULL ) {
        return value;
    }
    if ( type != NULL && str_ieq( type, "submit" ) ) {
        return "Submit";
    }
    if ( type != NULL && str_ieq( type, "reset" ) ) {
        return "Reset";
    }
    return "";
}

/* 1: the input is a button; 2: a check box or radio button; 3: a
   picture; 0: a field */
int input_kind( const NODE *node )
{
    const char *type = node_attr( node, A_type );

    if ( type == NULL ) {
        return 0;
    }
    if ( str_ieq( type, "submit" ) || str_ieq( type, "reset" ) || str_ieq( type, "button" ) ) {
        return 1;
    }
    if ( str_ieq( type, "checkbox" ) || str_ieq( type, "radio" ) ) {
        return 2;
    }
    return str_ieq( type, "image" ) ? 3 : 0;
}

/* the size a picture or a control has when the page gives none */
static void natural_size( LAYOUT *lay, BOX *box, int32_t *width, int32_t *height )
{
    NODE       *node = box->node, *option;
    FONT       *font = box_font( lay, box );
    const char *text;
    int         ascent, descent, gap, line, rows, widest;
    BUF         label;

    font_metrics( font, &ascent, &descent, &gap );
    line = ascent + descent;
    *width = *height = 0;
    switch ( node->tag ) {
    case A_input:
        switch ( input_kind( node ) ) {
        case 1:
            text = input_label( node );
            *width = font_width( font, text, str_len( text ), 0 );
            *height = line;
            return;
        case 2:
            *width = *height = 13;
            return;
        case 3:
            break;
        default:
            *width = held( node_attr_int( node, A_size, 20 ), 1, 200 ) * font_advance( font, '0' );
            *height = line;
            return;
        }
        break;
    case A_select:
        widest = 0;
        for ( option = node_after( node, node ); option != NULL; option = node_after( option, node ) ) {
            if ( option->type == NODE_ELEMENT && option->tag == A_option ) {
                buf_init( &label );
                node_text( option, &label );
                if ( label.len > 0 ) {
                    widest = MAX( widest, font_width( font, (const char *)label.data, label.len, 0 ) );
                }
                buf_free( &label );
            }
        }
        rows = node_attr_int( node, A_size, node_has_attr( node, A_multiple ) ? 4 : 1 );
        *width = widest + 18;
        *height = line * (int32_t)held( rows, 1, 40 );
        return;
    case A_textarea:
        *width = held( node_attr_int( node, A_cols, 20 ), 1, 400 ) * font_advance( font, '0' );
        *height = held( node_attr_int( node, A_rows, 2 ), 1, 200 ) * line_height( box->style, font );
        return;
    case A_img:
        break;
    case A_svg:
        text = node_attr( node, A_viewbox );
        if ( text != NULL ) {
            /* "min-x min-y width height" */
            const char *pos = text, *end = text + str_len( text );
            FIX         parts[4];
            int         count = 0;

            while ( count < 4 && pos < end ) {
                const char *before = pos;

                parts[count] = fix_parse( &pos, end );
                if ( pos == before ) {
                    pos++;
                } else {
                    count++;
                }
            }
            if ( count == 4 && parts[2] > 0 && parts[3] > 0 ) {
                *width = held( FIX_ROUND( parts[2] ), 1, 4000 );
                *height = held( FIX_ROUND( parts[3] ), 1, 4000 );
                return;
            }
        }
        *width = 300;
        *height = 150;
        return;
    default:
        *width = 300;
        *height = 150;
        return;
    }
    /* a picture: its own size once it has come (IMAGE.C); until then,
       room for the words that stand for it */
    if ( box->u.obj.natural_w > 0 && box->u.obj.natural_h > 0 ) {
        *width = box->u.obj.natural_w;
        *height = box->u.obj.natural_h;
        return;
    }
    text = node_attr( node, A_alt );
    if ( text != NULL && text[0] != 0 ) {
        *width = font_width( font, text, str_len( text ), 0 );
        *height = line;
    }
}

static void replaced_size( LAYOUT *lay, BOX *box, int32_t cb_w, int32_t cb_h, int32_t force_w, int32_t force_h )
{
    const STYLE *style = box->style;
    int32_t      natural_w, natural_h, width, height, fitted;

    natural_size( lay, box, &natural_w, &natural_h );
    width = force_w >= 0 ? force_w : box_asked( box, &style->width, cb_w, 1 );
    height = force_h >= 0 ? force_h : box_asked( box, &style->height, cb_h, 0 );
    if ( width < 0 && height < 0 ) {
        width = natural_w + edge_w( box );
        height = natural_h + edge_h( box );
        fitted = box_clamp_w( box, width, cb_w );
        if ( fitted != width && natural_w > 0 ) {
            height = muldiv( fitted - edge_w( box ), natural_h, natural_w ) + edge_h( box );
        }
        width = fitted;
    } else if ( width < 0 ) {
        width = (natural_h > 0 ? muldiv( height - edge_h( box ), natural_w, natural_h ) : natural_w) + edge_w( box );
        width = box_clamp_w( box, width, cb_w );
    } else if ( height < 0 ) {
        if ( force_w < 0 ) {
            width = box_clamp_w( box, width, cb_w );
        }
        height = (natural_w > 0 ? muldiv( width - edge_w( box ), natural_h, natural_w ) : natural_h) + edge_h( box );
    } else if ( force_w < 0 ) {
        width = box_clamp_w( box, width, cb_w );
    }
    if ( force_h < 0 ) {
        height = box_clamp_h( box, height, cb_h );
    }
    box->w = held( width, 0, 100000L );
    box->h = held( height, 0, 100000L );
    box->flags |= BF_LAID;
    /* a control stands on the line by its words, a picture by its foot */
    box->baseline = -1;
    if ( box->node->tag == A_select || box->node->tag == A_textarea ||
         (box->node->tag == A_input && input_kind( box->node ) < 2) ) {
        int ascent, descent, gap;

        font_metrics( box_font( lay, box ), &ascent, &descent, &gap );
        box->baseline = box->node->tag == A_textarea
                        ? edge_top( box ) + ascent
                        : edge_top( box ) + (box->h - edge_h( box ) - ascent - descent) / 2 + ascent;
    }
}

/* ------------------------------------------------------------------ */
/* how wide contents need a box to be                                  */
/* ------------------------------------------------------------------ */
void box_intrinsic( LAYOUT *lay, BOX *box, int32_t *min, int32_t *max )
{
    const STYLE *style = box->style;
    int32_t      low = 0, high = 0, child_low, child_high, asked;
    BOX         *child;

    if ( box->flags & BF_INTRINSIC ) {
        *min = box->min_w;
        *max = box->max_w;
        return;
    }
    box_edges( box, -1 );
    asked = box_asked( box, &style->width, -1, 1 );
    if ( box->kind == BK_REPLACED ) {
        replaced_size( lay, box, -1, -1, -1, -1 );
        box->flags &= (uint16_t)~BF_LAID;
        low = high = box->w;
        if ( clen_has_pct( &style->width ) || clen_has_pct( &style->max_width ) ) {
            low = edge_w( box );        /* it shrinks with what it is in */
        }
    } else if ( box->kind == BK_MARKER ) {
        low = high = 0;
    } else if ( box->display == KW_table || box->display == KW_inline_table ) {
        table_intrinsic( lay, box, &low, &high );
        if ( asked >= 0 ) {
            low = MAX( low, asked );
            high = MAX( high, asked );
        }
    } else if ( asked >= 0 && box->display != KW_table_cell ) {
        low = high = asked;
    } else {
        if ( box->display == KW_flex || box->display == KW_inline_flex ) {
            flex_intrinsic( lay, box, &low, &high );
        } else if ( box->flags & BF_INLINES ) {
            inline_intrinsic( lay, box, &low, &high );
        } else {
            int32_t beside = 0;         /* floats stand side by side */

            for ( child = box->first; child != NULL; child = child->next ) {
                if ( (child->flags & BF_ABS) || child->kind == BK_MARKER ) {
                    continue;
                }
                box_intrinsic( lay, child, &child_low, &child_high );
                child_low += margin_w( child );
                child_high += margin_w( child );
                low = MAX( low, child_low );
                if ( child->flags & BF_FLOAT ) {
                    beside += child_high;
                    high = MAX( high, beside );
                } else {
                    beside = 0;
                    high = MAX( high, child_high );
                }
            }
        }
        low += edge_w( box );
        high += edge_w( box );
        if ( (box->flags & BF_CLIP) && style->overflow_x != KW_hidden ) {
            low = edge_w( box );        /* what scrolls can be any width */
        }
        if ( asked >= 0 ) {
            /* a cell told its width: that, unless its contents need more */
            low = high = MAX( low, asked );
        }
    }
    low = box_clamp_w( box, low, -1 );
    high = box_clamp_w( box, high, -1 );
    if ( high < low ) {
        high = low;
    }
    box->min_w = *min = low;
    box->max_w = *max = high;
    box->flags |= BF_INTRINSIC;
}

/* ------------------------------------------------------------------ */
/* floats                                                              */
/* ------------------------------------------------------------------ */
void float_none( FCTX *fc )
{
    mem_set( fc, 0, sizeof( FCTX ) );
    fc->top = fc->bottom[0] = fc->bottom[1] = NOWHERE;
}

int32_t float_lowest( const FCTX *fc, int32_t none )
{
    return fc->floats == NULL ? none : MAX( fc->bottom[0], fc->bottom[1] );
}

/* the band a height down the page is in */
static unsigned int band_of( int32_t y )
{
    return y <= 0 ? 0 : MIN( (unsigned int)y >> FLT_BAND_SHIFT, FLT_BANDS_MOST - 1 );
}

/* a float that has been placed goes on the list of every band it
   reaches into */
static void band_file( LAYOUT *lay, FCTX *fc, const FLT *flt )
{
    unsigned int first = band_of( flt->y0 ), last = band_of( flt->y1 - 1 ), band;

    if ( last - first >= FLT_TALL ) {
        FLTREF *ref = (FLTREF *)arena_alloc( lay->arena, sizeof( FLTREF ) );

        ref->flt = flt;
        ref->next = fc->tall;
        fc->tall = ref;
        return;
    }
    if ( last >= fc->nbands ) {
        unsigned int room = fc->nbands > 0 ? fc->nbands : 16;
        FLTREF     **bands;

        while ( room <= last ) {
            room *= 2;
        }
        bands = (FLTREF **)arena_alloc( lay->arena, room * sizeof( FLTREF * ) );
        if ( fc->nbands > 0 ) {
            mem_cpy( bands, fc->bands, fc->nbands * sizeof( FLTREF * ) );
        }
        fc->bands = bands;
        fc->nbands = room;
    }
    for ( band = first; band <= last; band++ ) {
        FLTREF *ref = (FLTREF *)arena_alloc( lay->arena, sizeof( FLTREF ) );

        ref->flt = flt;
        ref->next = fc->bands[band];
        fc->bands[band] = ref;
    }
}

/* the floats of one list that stand beside a strip "h" high at "y"
   take their room from its two ends */
static void band_narrow( const FLTREF *ref, int32_t y, int32_t h, int32_t *left, int32_t *right )
{
    for ( ; ref != NULL; ref = ref->next ) {
        const FLT *flt = ref->flt;

        if ( flt->y0 < y + h && flt->y1 > y ) {
            if ( flt->right ) {
                *right = MIN( *right, flt->x0 );
            } else {
                *left = MAX( *left, flt->x1 );
            }
        }
    }
}

void float_band( const FCTX *fc, int32_t y, int32_t h, int32_t *left, int32_t *right )
{
    unsigned int band, last = band_of( y + MAX( h, 1 ) - 1 );

    band_narrow( fc->tall, y, h, left, right );
    for ( band = band_of( y ); band <= last && band < fc->nbands; band++ ) {
        band_narrow( fc->bands[band], y, h, left, right );
    }
}

int32_t float_below( const FCTX *fc, int32_t y )
{
    unsigned int  band, first = band_of( y );
    const FLTREF *ref;
    int32_t       next = y;

    for ( ref = fc->tall; ref != NULL; ref = ref->next ) {
        if ( ref->flt->y1 > y && (next == y || ref->flt->y1 < next) ) {
            next = ref->flt->y1;
        }
    }
    for ( band = first; band < fc->nbands; band++ ) {
        /* a float that begins in this band or under it ends under
           where the band begins: no sooner than the one found */
        if ( next != y && band > first && (int32_t)( band << FLT_BAND_SHIFT ) >= next ) {
            break;
        }
        for ( ref = fc->bands[band]; ref != NULL; ref = ref->next ) {
            if ( ref->flt->y1 > y && (next == y || ref->flt->y1 < next) ) {
                next = ref->flt->y1;
            }
        }
    }
    return next;
}

int32_t float_clear( const FCTX *fc, int clear )
{
    if ( clear == KW_none ) {
        return NOWHERE;
    }
    return clear == KW_both ? MAX( fc->bottom[0], fc->bottom[1] ) : fc->bottom[clear == KW_right];
}

void float_place( LAYOUT *lay, FCTX *fc, BOX *box, int32_t left, int32_t right, int32_t y,
                  int32_t ox, int32_t oy )
{
    int32_t width = box->w + margin_w( box ), height = box->h + margin_h( box );
    int32_t band_left = left, band_right = right, next, x;
    int     is_right = box->style->floats == KW_right, tries = 0;
    FLT    *flt;

    /* not above one that came before it, and under what it clears */
    y = MAX( y, fc->top );
    y = MAX( y, float_clear( fc, box->style->clear ) );
    for ( ;; ) {
        band_left = left;
        band_right = right;
        float_band( fc, y, MAX( height, 1 ), &band_left, &band_right );
        if ( band_right - band_left >= width || (band_left <= left && band_right >= right) || ++tries > 200 ) {
            break;
        }
        next = float_below( fc, y );
        if ( next <= y ) {
            break;
        }
        y = next;
    }
    x = is_right ? MAX( band_left, band_right - width ) : band_left;
    box->x = x + box->mar[SIDE_LEFT] - ox;
    box->y = y + box->mar[SIDE_TOP] - oy;
    if ( width > 0 && height > 0 ) {
        flt = (FLT *)arena_alloc( lay->arena, sizeof( FLT ) );
        flt->x0 = x;
        flt->y0 = y;
        flt->x1 = x + width;
        flt->y1 = y + height;
        flt->right = (uint8_t)is_right;
        flt->next = fc->floats;
        fc->floats = flt;
        fc->top = MAX( fc->top, y );
        fc->bottom[is_right] = MAX( fc->bottom[is_right], flt->y1 );
        band_file( lay, fc, flt );
    }
}

/* ------------------------------------------------------------------ */
/* what is positioned                                                  */
/* ------------------------------------------------------------------ */
void abs_defer( LAYOUT *lay, BOX *box, int32_t x, int32_t y )
{
    PENDING_ABS *wait = (PENDING_ABS *)arena_alloc( lay->arena, sizeof( PENDING_ABS ) );

    wait->box = box;
    wait->within = box->style->position == KW_fixed ? NULL : lay->positioned;
    wait->x = x;
    wait->y = y;
    wait->next = lay->pending;
    lay->pending = wait;
}

#define UNSET           NOWHERE

static int32_t inset_of( const STYLE *style, int side, int32_t cb )
{
    return style->inset[side].kind == L_LEN ? clen_px( &style->inset[side], cb ) : UNSET;
}

static void abs_one( LAYOUT *lay, const PENDING_ABS *wait )
{
    BOX         *box = wait->box, *within = wait->within, *walk;
    const STYLE *style = box->style;
    int32_t      cx = 0, cy = 0, cw = lay->view_w, ch = lay->view_h, left, right, top, bottom;
    int32_t      width, force_h = -1, low, high, room, off_x = 0, off_y = 0, x, y;

    if ( within != NULL ) {
        cx = within->bor[SIDE_LEFT];
        cy = within->bor[SIDE_TOP];
        cw = within->w - within->bor[SIDE_LEFT] - within->bor[SIDE_RIGHT];
        ch = within->h - within->bor[SIDE_TOP] - within->bor[SIDE_BOTTOM];
    } else if ( lay->root != NULL ) {
        ch = MAX( ch, lay->root->y + lay->root->h );
    }
    left = inset_of( style, SIDE_LEFT, cw );
    right = inset_of( style, SIDE_RIGHT, cw );
    top = inset_of( style, SIDE_TOP, ch );
    bottom = inset_of( style, SIDE_BOTTOM, ch );

    if ( box->kind == BK_REPLACED || box->display == KW_table ) {
        box_layout( lay, box, cw, ch, -1, -1 );
    } else {
        box_intrinsic( lay, box, &low, &high );
        box_edges( box, cw );
        width = box_asked( box, &style->width, cw, 1 );
        if ( width < 0 ) {
            room = cw - (left != UNSET ? left : 0) - (right != UNSET ? right : 0) - margin_w( box );
            width = left != UNSET && right != UNSET ? room : MIN( MAX( low, room ), high );
        }
        width = box_clamp_w( box, MAX( width, 0 ), cw );
        if ( box_asked( box, &style->height, ch, 0 ) < 0 && top != UNSET && bottom != UNSET ) {
            force_h = MAX( ch - top - bottom - margin_h( box ), 0 );
        }
        box_layout( lay, box, cw, ch, width, force_h );
    }

    /* where the holder is in the box it is placed in */
    for ( walk = box_holder( box ); walk != NULL && walk != within; walk = box_holder( walk ) ) {
        off_x += walk->x;
        off_y += walk->y;
    }
    if ( left != UNSET ) {
        x = cx + left + box->mar[SIDE_LEFT];
        if ( right != UNSET && style->margin[SIDE_LEFT].kind == L_AUTO &&
             style->margin[SIDE_RIGHT].kind == L_AUTO ) {
            x += MAX( cw - left - right - box->w, 0 ) / 2;      /* held between the two: centered */
        }
        box->x = x - off_x;
    } else if ( right != UNSET ) {
        box->x = cx + cw - right - box->mar[SIDE_RIGHT] - box->w - off_x;
    } else {
        box->x = wait->x + box->mar[SIDE_LEFT];
    }
    if ( top != UNSET ) {
        y = cy + top + box->mar[SIDE_TOP];
        if ( bottom != UNSET && style->margin[SIDE_TOP].kind == L_AUTO &&
             style->margin[SIDE_BOTTOM].kind == L_AUTO ) {
            y += MAX( ch - top - bottom - box->h, 0 ) / 2;
        }
        box->y = y - off_y;
    } else if ( bottom != UNSET ) {
        box->y = cy + ch - bottom - box->mar[SIDE_BOTTOM] - box->h - off_y;
    } else {
        box->y = wait->y + box->mar[SIDE_TOP];
    }
}

void abs_finish( LAYOUT *lay, BOX *within )
{
    PENDING_ABS **link, *wait, *mine, *next;

    /* again until there are none: laying one out may leave more for the
       same box (a fixed box inside a fixed box waits for the page too) */
    for ( ;; ) {
        mine = NULL;
        link = &lay->pending;
        while ( (wait = *link) != NULL ) {
            if ( wait->within == within ) {
                *link = wait->next;
                wait->next = mine;
                mine = wait;
            } else {
                link = &wait->next;
            }
        }
        if ( mine == NULL ) {
            return;
        }
        /* "mine" is in the order they were met again: the list was last first */
        for ( wait = mine; wait != NULL; wait = next ) {
            next = wait->next;
            abs_one( lay, wait );
        }
    }
}

/* ------------------------------------------------------------------ */
/* blocks one under another                                            */
/* ------------------------------------------------------------------ */
static int32_t fold( int32_t one, int32_t other )
{
    if ( one >= 0 && other >= 0 ) {
        return MAX( one, other );
    }
    if ( one < 0 && other < 0 ) {
        return MIN( one, other );
    }
    return one + other;
}

/* nothing stands between a block's top and its first child's */
static int open_top( const BOX *box )
{
    return box->kind == BK_BLOCK && !(box->flags & (BF_BFC | BF_INLINES)) && box->bor[SIDE_TOP] == 0 &&
           box->pad[SIDE_TOP] == 0;
}

static BOX *first_flowing( const BOX *box )
{
    BOX *child;

    for ( child = box->first; child != NULL; child = child->next ) {
        if ( in_flow( child ) && child->kind != BK_MARKER ) {
            return child;
        }
    }
    return NULL;
}

/* A block's margin above it with those of what it starts with folded
   in.  Sets the block's edges. */
static int32_t top_margin( BOX *box, int32_t cb_w, int depth )
{
    int32_t margin;
    BOX    *child;

    box_edges( box, cb_w );
    margin = box->mar[SIDE_TOP];
    if ( depth < 40 && open_top( box ) ) {
        child = first_flowing( box );
        if ( child != NULL && (child->kind == BK_BLOCK || child->kind == BK_REPLACED) &&
             child->style->clear == KW_none ) {
            margin = fold( margin, top_margin( child, cb_w, depth + 1 ) );
        }
    }
    return margin;
}

/* the margins at its sides that a block leaves open take up the room
   it does not fill; <center> and align= move one that has none */
static void side_margins( const BOX *parent, BOX *child, int32_t avail )
{
    const STYLE *style = child->style;
    int32_t      room = avail - child->w - margin_w( child );
    int          open_left = style->margin[SIDE_LEFT].kind == L_AUTO;
    int          open_right = style->margin[SIDE_RIGHT].kind == L_AUTO;

    if ( room <= 0 ) {
        return;
    }
    if ( open_left && open_right ) {
        child->mar[SIDE_LEFT] += room / 2;
    } else if ( open_left ) {
        child->mar[SIDE_LEFT] += room;
    } else if ( !open_right && parent->style->inh->align_blocks ) {
        if ( parent->style->inh->text_align == KW_center ) {
            child->mar[SIDE_LEFT] += room / 2;
        } else if ( parent->style->inh->text_align == KW_right ) {
            child->mar[SIDE_LEFT] += room;
        }
    }
}

/* a block's children that are blocks -> the height they take; *trail
   is the margin under the last, which is not in that height */
static int32_t block_children( LAYOUT *lay, BOX *box, FCTX *fc, int32_t ox, int32_t oy, int32_t inner_h,
                               int32_t *trail )
{
    int32_t cx = edge_left( box ), cy = edge_top( box ), inner_w = MAX( box->w - edge_w( box ), 0 );
    int32_t pending = 0, margin, gap, avail, shift, clear_y, low, high, need, left, right, width;
    int     first = 1, absorbed = open_top( box ), tries, cleared;
    BOX    *child;

    for ( child = box->first; child != NULL; child = child->next ) {
        if ( child->kind == BK_MARKER ) {
            continue;
        }
        if ( child->flags & BF_ABS ) {
            abs_defer( lay, child, cx, cy + MAX( pending, 0 ) );
            continue;
        }
        if ( child->flags & BF_FLOAT ) {
            box_layout( lay, child, inner_w, inner_h, -1, -1 );
            float_place( lay, fc, child, ox + cx, ox + cx + inner_w, oy + cy + MAX( pending, 0 ), ox, oy );
            box_nudge( child, inner_w, inner_h );
            continue;
        }
        margin = top_margin( child, inner_w, 0 );
        gap = first && absorbed ? 0 : fold( pending, margin );
        first = 0;
        child->y = cy + gap;
        clear_y = float_clear( fc, child->style->clear );
        cleared = clear_y != NOWHERE && clear_y - oy > child->y;
        if ( cleared ) {
            child->y = clear_y - oy;
        }
        avail = inner_w;
        shift = 0;
        if ( child->kind == BK_REPLACED ) {
            box_layout( lay, child, inner_w, inner_h, -1, -1 );
            side_margins( box, child, inner_w );
            child->x = cx + child->mar[SIDE_LEFT];
        } else {
            if ( (child->flags & BF_BFC) && fc->floats != NULL ) {
                /* a box that keeps its own floats goes beside those
                   here, or under them when there is no room */
                box_intrinsic( lay, child, &low, &high );
                box_edges( child, inner_w );
                need = box_asked( child, &child->style->width, inner_w, 1 );
                need = (need >= 0 ? need : low) + margin_w( child );
                for ( tries = 0; tries < 200; tries++ ) {
                    left = ox + cx;
                    right = left + inner_w;
                    float_band( fc, oy + child->y, 1, &left, &right );
                    if ( right - left >= need || right - left >= inner_w ||
                         float_below( fc, oy + child->y ) <= oy + child->y ) {
                        break;
                    }
                    child->y = float_below( fc, oy + child->y ) - oy;
                }
                avail = MAX( right - left, 0 );
                shift = left - (ox + cx);
            }
            if ( child->display == KW_table ) {
                table_layout( lay, child, avail, inner_h, -1 );
                side_margins( box, child, avail );
                child->x = cx + shift + child->mar[SIDE_LEFT];
            } else {
                width = box_asked( child, &child->style->width, inner_w, 1 );
                if ( width < 0 ) {
                    switch ( child->style->width.kind ) {
                    case L_MIN_CONTENT: case L_MAX_CONTENT: case L_FIT_CONTENT:
                        box_intrinsic( lay, child, &low, &high );
                        box_edges( child, inner_w );
                        width = child->style->width.kind == L_MIN_CONTENT ? low
                                : child->style->width.kind == L_MAX_CONTENT ? high
                                : MIN( MAX( low, avail - margin_w( child ) ), high );
                        break;
                    default:
                        width = avail - margin_w( child );
                        break;
                    }
                }
                child->w = box_clamp_w( child, MAX( width, 0 ), inner_w );
                side_margins( box, child, avail );
                child->x = cx + shift + child->mar[SIDE_LEFT];
                box_inside( lay, child, fc, ox + child->x, oy + child->y, inner_h, -1 );
            }
        }
        if ( child->h == 0 && child->kind == BK_BLOCK && !(child->flags & BF_BFC) &&
             child->first == NULL && !cleared ) {
            /* nothing there: its margins are one gap */
            pending = fold( gap, child->mar[SIDE_BOTTOM] );
        } else {
            cy = child->y + child->h;
            pending = child->mar[SIDE_BOTTOM];
        }
        box_nudge( child, inner_w, inner_h );
    }
    *trail = pending;
    return cy - edge_top( box );
}

/* a list item's marker that hangs outside it */
static void marker_place( LAYOUT *lay, BOX *item )
{
    BOX    *marker = item->first;
    FONT   *font;
    int     ascent, descent, gap, size;

    if ( marker == NULL || marker->kind != BK_MARKER || !(marker->flags & BF_OUTSIDE) ) {
        return;
    }
    font = box_font( lay, marker );
    font_metrics( font, &ascent, &descent, &gap );
    size = font_size( font );
    marker->w = marker->u.text.len > 0
                ? font_width( font, marker->u.text.chars, marker->u.text.len, 0 ) : (size + 1) / 2;
    marker->h = ascent + descent;
    marker->baseline = ascent;
    marker->x = edge_left( item ) - marker->w - (size + 2) / 3;
    marker->y = item->baseline >= 0 ? item->baseline - ascent
                : edge_top( item ) + (line_height( item->style, font ) - ascent - descent) / 2;
    marker->flags |= BF_LAID;
}

void box_inside( LAYOUT *lay, BOX *box, FCTX *fc, int32_t ox, int32_t oy, int32_t cb_h, int32_t force_h )
{
    const STYLE *style = box->style;
    FCTX         own;
    BOX         *outer = lay->positioned, *child;
    int32_t      asked, inner_h, content, trail = 0, least;
    int          holds = style->position != KW_static || box->parent == NULL;

    if ( fc == NULL || (box->flags & BF_BFC) ) {
        float_none( &own );
        fc = &own;
        ox = oy = 0;
    }
    asked = force_h >= 0 ? force_h : box_asked( box, &style->height, cb_h, 0 );
    inner_h = asked >= 0 ? MAX( asked - edge_h( box ), 0 ) : -1;
    if ( holds ) {
        lay->positioned = box;
    }
    if ( box->display == KW_flex || box->display == KW_inline_flex ) {
        /* a least height is a height to fill, for a flex box */
        least = box_asked( box, &style->min_height, cb_h, 0 );
        content = flex_layout( lay, box, inner_h >= 0 ? inner_h : least >= 0 ? MAX( least - edge_h( box ), 0 ) : -1 );
        if ( inner_h < 0 && least >= 0 ) {
            content = MAX( content, least - edge_h( box ) );
        }
    } else if ( box->flags & BF_INLINES ) {
        content = inline_layout( lay, box, fc, ox, oy );
    } else {
        content = block_children( lay, box, fc, ox, oy, inner_h, &trail );
        if ( (box->flags & BF_BFC) || box->bor[SIDE_BOTTOM] != 0 || box->pad[SIDE_BOTTOM] != 0 || asked >= 0 ) {
            content += MAX( trail, 0 );
        } else {
            box->mar[SIDE_BOTTOM] = fold( box->mar[SIDE_BOTTOM], trail );
        }
    }
    if ( fc == &own ) {
        content = MAX( content, float_lowest( &own, NOWHERE ) - edge_top( box ) );
    }
    box->h = asked >= 0 ? asked : content + edge_h( box );
    if ( force_h < 0 ) {
        box->h = box_clamp_h( box, box->h, cb_h );
    }
    lay->positioned = outer;

    /* where its first line of text stands */
    box->baseline = -1;
    if ( box->lines != NULL ) {
        box->baseline = box->lines->y + box->lines->baseline;
    } else if ( !(box->flags & BF_INLINES) ) {
        for ( child = box->first; child != NULL; child = child->next ) {
            if ( in_flow( child ) && child->kind == BK_BLOCK && child->baseline >= 0 ) {
                box->baseline = child->y + child->baseline;
                break;
            }
        }
    }
    if ( box->display == KW_list_item ) {
        marker_place( lay, box );
    }
    box->flags |= BF_LAID;
    if ( holds ) {
        abs_finish( lay, box );
    }
}

void box_again( LAYOUT *lay, BOX *box, int32_t cb_w, int32_t cb_h, int32_t force_w, int32_t force_h )
{
    if ( lay->laid / AGAIN_TIMES > lay->boxes + 64 ) {
        box->h = force_h;
        return;
    }
    box_layout( lay, box, cb_w, cb_h, force_w, force_h );
}

void box_layout( LAYOUT *lay, BOX *box, int32_t cb_w, int32_t cb_h, int32_t force_w, int32_t force_h )
{
    int32_t width, low, high;

    lay->laid++;
    if ( box->kind == BK_REPLACED ) {
        box_edges( box, cb_w );
        replaced_size( lay, box, cb_w, cb_h, force_w, force_h );
        return;
    }
    if ( box->display == KW_table || box->display == KW_inline_table ) {
        box_edges( box, cb_w );
        table_layout( lay, box, cb_w, cb_h, force_w );
        return;
    }
    if ( force_w >= 0 ) {
        box_edges( box, cb_w );
        width = force_w;
    } else {
        box_intrinsic( lay, box, &low, &high );
        box_edges( box, cb_w );
        width = box_asked( box, &box->style->width, cb_w, 1 );
        if ( width < 0 ) {
            width = box->style->width.kind == L_MIN_CONTENT ? low
                    : box->style->width.kind == L_MAX_CONTENT ? high
                    : MIN( MAX( low, cb_w - margin_w( box ) ), high );
        }
        width = box_clamp_w( box, MAX( width, 0 ), cb_w );
    }
    box->w = width;
    box_inside( lay, box, NULL, 0, 0, cb_h, force_h );
}

/* ------------------------------------------------------------------ */
/* the whole page                                                      */
/* ------------------------------------------------------------------ */

/* what is drawn in or under a box reaches from box->top to
   box->bottom; and how far right the page goes */
static void reach( LAYOUT *lay, BOX *box, int32_t page_x, int cut );

static void reach_in( LAYOUT *lay, BOX *box, BOX *parent, int32_t page_x, int cut )
{
    BOX *child;

    for ( child = parent->first; child != NULL; child = child->next ) {
        if ( child->kind == BK_INLINE ) {
            reach_in( lay, box, child, page_x, cut );
        } else if ( child->kind == BK_BLOCK || child->kind == BK_REPLACED || child->kind == BK_MARKER ) {
            reach( lay, child, page_x + child->x, cut );
            if ( !(box->flags & BF_CLIP) ) {
                box->top = MIN( box->top, child->y + child->top );
                box->bottom = MAX( box->bottom, child->y + child->bottom );
            }
        }
    }
}

static void reach( LAYOUT *lay, BOX *box, int32_t page_x, int cut )
{
    LINE *line;

    box->top = 0;
    box->bottom = box->h;
    if ( !cut ) {
        lay->doc_w = MAX( lay->doc_w, page_x + box->w );
    }
    cut = cut || (box->flags & BF_CLIP);
    if ( box->kind != BK_BLOCK ) {
        return;
    }
    for ( line = box->lines; line != NULL; line = line->next ) {
        if ( !(box->flags & BF_CLIP) ) {
            box->top = MIN( box->top, line->y );
            box->bottom = MAX( box->bottom, line->y + line->h );
            if ( !cut ) {
                lay->doc_w = MAX( lay->doc_w, page_x + line->x + line->w );
            }
        }
    }
    reach_in( lay, box, box, page_x, cut );
}

void layout_document( LAYOUT *lay )
{
    BOX  *root;
    NODE *body;

    lay->arena = arena_new( 65536 );
    lay->boxes = lay->lines = 0;
    lay->pending = NULL;
    lay->positioned = NULL;
    lay->laid = 0;
    lay->doc_w = lay->view_w;
    lay->doc_h = 0;
    lay->canvas = 0xFFFFFF;
    lay->canvas_back = NULL;
    lay->root = root = boxtree_build( lay );
    if ( root == NULL ) {
        return;
    }
    /* what is behind everything is the root's background, or - when
       the root has none at all - the body's: color and picture go
       together, and the box they were taken from paints neither */
    body = lay->doc->body;
    if ( (root->style->background_color >> 24) != 0 || (root->style->background_gradient >> 24) != 0 ||
         root->style->background_image != NULL ) {
        lay->canvas_back = root->style;
    } else if ( body != NULL && body->style != NULL ) {
        lay->canvas_back = body->style;
    }
    if ( lay->canvas_back != NULL ) {
        if ( (lay->canvas_back->background_color >> 24) != 0 ) {
            lay->canvas = lay->canvas_back->background_color & 0xFFFFFF;
        } else if ( (lay->canvas_back->background_gradient >> 24) != 0 ) {
            lay->canvas = lay->canvas_back->background_gradient & 0xFFFFFF;
        }
    }

    box_edges( root, lay->view_w );
    root->w = box_asked( root, &root->style->width, lay->view_w, 1 );
    if ( root->w < 0 ) {
        root->w = lay->view_w - margin_w( root );
    }
    root->w = box_clamp_w( root, MAX( root->w, 0 ), lay->view_w );
    root->x = root->mar[SIDE_LEFT];
    root->y = root->mar[SIDE_TOP];
    box_inside( lay, root, NULL, 0, 0, lay->view_h, -1 );
    abs_finish( lay, NULL );
    reach( lay, root, root->x, 0 );
    lay->doc_h = MAX( root->y + root->bottom + MAX( root->mar[SIDE_BOTTOM], 0 ), 0 );
}
