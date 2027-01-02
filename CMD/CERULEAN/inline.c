/*
 * INLINE.C - text, and what sits in it, set in lines (BOX.H).
 *
 * A block whose contents go in lines (BF_INLINES) is walked once, in
 * the order of the page, and each thing met is put after the last on
 * the line being filled - or starts a new line when it will not fit.
 * What can be put is a WORD of a text box (with the spaces after it),
 * a box that sits in the line whole (a picture, an inline-block), or
 * the start or end of an element, which takes room only for its
 * padding and border.
 *
 * A LINE MAY BREAK after a space, after a hyphen inside a word, and
 * beside a box; never inside a word, unless the style says a word too
 * long for any line may be cut.  A word can run on through the end of
 * its element - "un<b>break</b>able" - so before a word that ends its
 * box is placed, what is stuck to it in the boxes after is measured
 * too (peek_width), and the line is broken before all of it or not at
 * all.
 *
 * A line is as tall as the tallest thing on it asks, and never less
 * than the block's own type asks (the "strut"); each thing stands on
 * the baseline unless its style moves it.
 *
 * inline_intrinsic is the same walk without the placing: the widest
 * thing that cannot be broken, and the widest line if none is broken.
 */
#include "layint.h"

#define DEPTH_MAX       24
#define LATER_MAX       8

typedef struct {
    LAYOUT *lay;
    BOX    *block;
    FCTX   *fc;
    int32_t ox, oy;             /* the block's border corner in fc's coordinates */
    int32_t cx, cw;             /* the block's contents: their left in the block, their width */
    int32_t y;                  /* the top of the line being filled, in the block */
    int32_t left, right;        /* what the floats leave of it */
    int32_t x;                  /* where the next thing goes */
    int32_t text_end;           /* where the last text put ended */
    LINE   *line;               /* being filled; NULL between lines */
    LINE  **link;
    FRAG   *last, *last_text;
    int     content;            /* the line has something on it */
    int     glue;               /* no break before what comes next */
    int     first_line;
    int     rise;               /* of what is being placed, above the baseline */
    int     strut_above, strut_below, ascent, descent, size;    /* the block's own type */
    BOX    *open[DEPTH_MAX];    /* the elements the walk is inside */
    FRAG   *open_frag[DEPTH_MAX];
    int     open_rise[DEPTH_MAX];       /* "rise" before each was entered */
    int     depth;
    BOX    *later[LATER_MAX];   /* floats that go under the line being filled */
    int     nlater;
} INL;

static int folds( int white_space )
{
    return white_space == KW_normal || white_space == KW_nowrap || white_space == KW_pre_line;
}

static int wraps( int white_space )
{
    return white_space != KW_nowrap && white_space != KW_pre;
}

static FRAG *frag_add( INL *in, int kind, BOX *box )
{
    FRAG *frag = (FRAG *)arena_alloc( in->lay->arena, sizeof( FRAG ) );

    frag->kind = (uint8_t)kind;
    frag->box = box;
    frag->x = in->x;
    frag->rise = (int16_t)in->rise;
    if ( in->last != NULL ) {
        in->last->next = frag;
    } else {
        in->line->frags = frag;
    }
    in->last = frag;
    return frag;
}

/* what the floats leave of the line at in->y */
static void band( INL *in )
{
    int32_t left = in->ox + in->cx, right = left + in->cw;

    float_band( in->fc, in->oy + in->y, MAX( in->strut_above + in->strut_below, 1 ), &left, &right );
    in->left = left - in->ox;
    in->right = right - in->ox;
}

static void later_place( INL *in )
{
    int index;

    for ( index = 0; index < in->nlater; index++ ) {
        float_place( in->lay, in->fc, in->later[index], in->ox + in->cx, in->ox + in->cx + in->cw,
                     in->oy + in->y, in->ox, in->oy );
        box_nudge( in->later[index], in->cw, -1 );
    }
    in->nlater = 0;
}

/* a line to put things on, if there is none */
static void need_line( INL *in )
{
    int index;

    if ( in->line != NULL ) {
        return;
    }
    later_place( in );
    in->line = (LINE *)arena_alloc( in->lay->arena, sizeof( LINE ) );
    in->lay->lines++;
    in->last = in->last_text = NULL;
    in->content = 0;
    band( in );
    in->x = in->left;
    if ( in->first_line ) {
        in->x += clen_px( &in->block->style->inh->text_indent, in->cw );
        in->first_line = 0;
    }
    /* the elements that are open go on, without their left edges */
    for ( index = 0; index < in->depth; index++ ) {
        in->open_frag[index] = frag_add( in, FR_INLINE, in->open[index] );
        in->open_frag[index]->rise = (int16_t)(index + 1 < in->depth ? in->open_rise[index + 1] : in->rise);
    }
}

/* how far above the baseline a box in the line reaches, and how far
   below; 0 when it hangs from the line's top or stands on its bottom */
static int atom_span( const INL *in, const FRAG *frag, int32_t *up, int32_t *down )
{
    const BOX  *box = frag->box;
    const CLEN *align = &box->style->vertical_align;
    int32_t     height = box->h + margin_h( box ), shift = frag->rise;
    int         how = align->kind == L_KEYWORD ? (int)align->px : KW_baseline;

    if ( box->kind == BK_MARKER ) {
        how = KW_baseline;
    } else if ( align->kind == L_LEN ) {
        shift += clen_px( align, in->strut_above + in->strut_below );
    }
    switch ( how ) {
    case KW_top: case KW_bottom:
        return 0;
    case KW_middle:
        *up = height / 2 + in->size / 4;
        break;
    case KW_text_top:
        *up = in->ascent;
        break;
    case KW_text_bottom:
        *up = height - in->descent;
        break;
    default:
        *up = box->baseline >= 0 && !(box->flags & BF_CLIP) ? box->mar[SIDE_TOP] + box->baseline : height;
        if ( how == KW_sub ) {
            shift -= in->size / 5;
        } else if ( how == KW_super ) {
            shift += in->size / 3;
        }
        break;
    }
    *up += shift;
    *down = height - *up;
    return 1;
}

/* the line being filled is done: its height, where everything on it
   stands, and the pen moved under it.  A line with nothing on it is
   nothing, unless "forced" (a <br>: an empty line is a line). */
static void line_end( INL *in, int forced )
{
    LINE   *line = in->line;
    FRAG   *frag = in->last_text;
    BOX    *box;
    FONT   *font;
    int32_t above = in->strut_above, below = in->strut_below, tall = 0, up, down, used, room, shift = 0;
    int     index, ascent, descent, gap, lead, height;

    if ( line == NULL ) {
        return;
    }
    in->line = NULL;
    if ( !in->content && !forced ) {
        in->lay->lines--;
        return;
    }
    /* a space at the end of a line is not there */
    if ( frag != NULL && frag->len > 0 && frag->box->u.text.chars[frag->start + frag->len - 1] == ' ' &&
         folds( frag->box->style->inh->white_space ) ) {
        const INHERIT *inh = frag->box->style->inh;
        int32_t        space = font_advance( frag->box->font, ' ' ) + inh->letter_spacing + inh->word_spacing;

        frag->len--;
        frag->w -= space;
        if ( in->x == in->text_end ) {
            in->x -= space;
        }
    }
    for ( index = 0; index < in->depth; index++ ) {
        in->open_frag[index]->w = in->x - in->open_frag[index]->x;
    }

    for ( frag = line->frags; frag != NULL; frag = frag->next ) {
        box = frag->box;
        if ( frag->kind == FR_BOX ) {
            if ( !atom_span( in, frag, &up, &down ) ) {
                tall = MAX( tall, box->h + margin_h( box ) );
                continue;
            }
        } else {
            font = box_font( in->lay, box );
            font_metrics( font, &ascent, &descent, &gap );
            height = line_height( box->style, font );
            lead = height - ascent - descent;
            up = ascent + lead / 2 + frag->rise;
            down = height - ascent - lead / 2 - frag->rise;
        }
        above = MAX( above, up );
        below = MAX( below, down );
    }
    line->h = MAX( above + below, tall );
    line->baseline = above;
    line->y = in->y;

    used = in->x - in->left;
    room = in->right - in->left - used;
    if ( room > 0 ) {
        switch ( in->block->style->inh->text_align ) {
        case KW_center:
            shift = room / 2;
            break;
        case KW_right: case KW_end:
            shift = room;
            break;
        }
    }
    for ( frag = line->frags; frag != NULL; frag = frag->next ) {
        frag->x += shift;
        if ( frag->kind != FR_BOX ) {
            continue;
        }
        box = frag->box;
        box->x += shift;
        if ( atom_span( in, frag, &up, &down ) ) {
            box->y = line->y + line->baseline - up + box->mar[SIDE_TOP];
        } else if ( box->style->vertical_align.px == KW_bottom ) {
            box->y = line->y + line->h - box->h - box->mar[SIDE_BOTTOM];
        } else {
            box->y = line->y + box->mar[SIDE_TOP];
        }
        box_nudge( box, in->cw, -1 );
    }
    line->x = in->left + shift;
    line->w = MAX( used, 0 );
    *in->link = line;
    in->link = &line->next;
    in->y += line->h;
}

/* nothing on the line yet and the next thing too wide for what the
   floats leave: down to where there is more room */
static void make_room( INL *in, int32_t width )
{
    int32_t next, moved;
    FRAG   *frag;
    int     tries = 0;

    while ( !in->content && in->x + width > in->right &&
            (in->left > in->cx || in->right < in->cx + in->cw) && tries++ < 100 ) {
        next = float_below( in->fc, in->oy + in->y ) - in->oy;
        if ( next <= in->y ) {
            break;
        }
        in->y = next;
        moved = in->left;
        band( in );
        moved = in->left - moved;
        in->x += moved;
        for ( frag = in->line->frags; frag != NULL; frag = frag->next ) {
            frag->x += moved;
        }
    }
}

static void text_put( INL *in, BOX *box, uint32_t start, uint32_t len, int32_t width )
{
    FRAG *frag = in->last_text;

    if ( frag != NULL && frag == in->last && frag->box == box && frag->start + frag->len == start ) {
        frag->len += len;
        frag->w += width;
    } else {
        frag = frag_add( in, FR_TEXT, box );
        frag->start = start;
        frag->len = len;
        frag->w = width;
        in->last_text = frag;
    }
    in->x += width;
    in->text_end = in->x;
    in->content = 1;
}

/* the box after "box" in the order of the page, not going into it,
   inside "block" */
static BOX *box_after( const BOX *block, BOX *box )
{
    while ( box != NULL && box != block ) {
        if ( box->next != NULL ) {
            return box->next;
        }
        box = box->parent;
    }
    return NULL;
}

/* how wide what is stuck to the end of a text box is: the letters that
   follow it, in the boxes after, up to the first place a line may
   break */
static int32_t peek_width( LAYOUT *lay, const BOX *block, BOX *box )
{
    BOX     *walk = box_after( block, box );
    int32_t  width = 0;
    uint32_t count;
    int      seen = 0;

    while ( walk != NULL && seen++ < 12 ) {
        if ( !in_flow( walk ) ) {
            walk = box_after( block, walk );
        } else if ( walk->kind == BK_INLINE ) {
            walk = walk->first != NULL ? walk->first : box_after( block, walk );
        } else if ( walk->kind == BK_TEXT ) {
            const char *chars = walk->u.text.chars;

            for ( count = 0; count < walk->u.text.len && chars[count] != ' ' && chars[count] != '\n'; count++ ) {
            }
            if ( count > 0 ) {
                width += font_width( box_font( lay, walk ), chars, count, walk->style->inh->letter_spacing );
            }
            if ( count < walk->u.text.len ) {
                break;
            }
            walk = box_after( block, walk );
        } else {
            break;
        }
    }
    return width;
}

/* where the word that starts at "pos" ends: at a space, at the end of
   a line, after a hyphen with a letter on each side, or after a mark
   that says a line may break (U+200B) */
static uint32_t word_end( const char *text, uint32_t pos, uint32_t len )
{
    uint32_t end = pos;

    while ( end < len && text[end] != ' ' && text[end] != '\n' ) {
        uint8_t ch = (uint8_t)text[end++];

        if ( ch == '-' && end < len && end - pos > 1 && IS_ALNUM( (uint8_t)text[end] ) &&
             IS_ALNUM( (uint8_t)text[end - 2] ) ) {
            break;
        }
        if ( ch == 0xE2 && end + 1 < len && (uint8_t)text[end] == 0x80 && (uint8_t)text[end + 1] == 0x8B ) {
            end += 2;
            break;
        }
    }
    return end;
}

/* the bytes of as many whole characters as fit in "room", and how wide
   they are */
static uint32_t fit_chars( FONT *font, const char *text, uint32_t len, int spacing, int32_t room, int32_t *width )
{
    const char *pos = text, *end = text + len, *before;
    int32_t     used = 0, advance;

    while ( pos < end ) {
        before = pos;
        advance = font_advance( font, utf8_next( &pos, end ) ) + spacing;
        if ( used + advance > room ) {
            pos = before;
            break;
        }
        used += advance;
    }
    *width = used;
    return (uint32_t)(pos - text);
}

static void inl_text( INL *in, BOX *box )
{
    const INHERIT *inh = box->style->inh;
    FONT          *font = box_font( in->lay, box );
    const char    *text = box->u.text.chars;
    uint32_t       len = box->u.text.len, pos = 0, end, count;
    int            fold = folds( inh->white_space ), wrap = wraps( inh->white_space );
    int            cut = inh->overflow_wrap != KW_normal || inh->word_break == KW_break_all ||
                         inh->word_break == KW_break_word;
    int            spacing = inh->letter_spacing;
    int32_t        width, more, space;

    while ( pos < len ) {
        if ( text[pos] == '\n' ) {
            need_line( in );
            line_end( in, 1 );
            in->glue = 0;
            pos++;
            continue;
        }
        need_line( in );
        if ( text[pos] == ' ' ) {
            for ( end = pos; end < len && text[end] == ' '; end++ ) {
            }
            if ( !(fold && !in->content) ) {
                space = font_advance( font, ' ' ) + spacing + inh->word_spacing;
                text_put( in, box, pos, end - pos, (int32_t)(end - pos) * space );
            }
            in->glue = 0;
            pos = end;
            continue;
        }
        end = word_end( text, pos, len );
        width = font_width( font, text + pos, end - pos, spacing );
        more = end == len && wrap ? peek_width( in->lay, in->block, box ) : 0;
        if ( wrap && in->content && !in->glue && in->x + width + more > in->right ) {
            line_end( in, 0 );
            need_line( in );
        }
        make_room( in, width + more );
        if ( wrap && cut && in->x + width > in->right ) {
            /* too long for the line and allowed to be cut: as many
               letters on each line as it holds */
            while ( pos < end ) {
                need_line( in );
                count = fit_chars( font, text + pos, end - pos, spacing, in->right - in->x, &width );
                if ( count == 0 ) {
                    if ( in->content ) {
                        line_end( in, 0 );
                        continue;
                    }
                    {
                        /* not even one fits: one goes on all the same */
                        const char *one = text + pos;

                        utf8_next( &one, text + end );
                        count = (uint32_t)(one - (text + pos));
                        width = font_width( font, text + pos, count, spacing );
                    }
                }
                text_put( in, box, pos, count, width );
                pos += count;
                if ( pos < end ) {
                    line_end( in, 0 );
                }
            }
        } else {
            text_put( in, box, pos, end - pos, width );
            pos = end;
        }
        in->glue = pos == len;
    }
}

/* a marker that sits in its item's first line */
static void marker_size( LAYOUT *lay, BOX *box )
{
    FONT *font = box_font( lay, box );
    int   ascent, descent, gap, size = font_size( font );

    font_metrics( font, &ascent, &descent, &gap );
    box->w = (box->u.text.len > 0 ? font_width( font, box->u.text.chars, box->u.text.len, 0 ) : (size + 1) / 2) +
             (size + 2) / 3;
    box->h = ascent + descent;
    box->baseline = ascent;
    box->flags |= BF_LAID;
}

static void inl_atom( INL *in, BOX *box )
{
    FRAG   *frag;
    int32_t width;

    if ( box->kind == BK_MARKER ) {
        marker_size( in->lay, box );
    } else {
        box_layout( in->lay, box, in->cw, -1, -1, -1 );
    }
    width = box->w + margin_w( box );
    need_line( in );
    if ( in->content && in->x + width > in->right && wraps( box->parent->style->inh->white_space ) ) {
        line_end( in, 0 );
        need_line( in );
    }
    make_room( in, width );
    frag = frag_add( in, FR_BOX, box );
    frag->w = width;
    box->x = in->x + box->mar[SIDE_LEFT];
    in->x += width;
    in->content = 1;
    in->glue = 0;
    in->last_text = NULL;
}

static void inl_float( INL *in, BOX *box )
{
    int32_t moved;
    FRAG   *frag;

    box_layout( in->lay, box, in->cw, -1, -1, -1 );
    need_line( in );
    if ( in->content && in->x + box->w + margin_w( box ) > in->right ) {
        if ( in->nlater < LATER_MAX ) {
            in->later[in->nlater++] = box;
            return;
        }
        line_end( in, 0 );
        need_line( in );
    }
    float_place( in->lay, in->fc, box, in->ox + in->cx, in->ox + in->cx + in->cw, in->oy + in->y, in->ox, in->oy );
    box_nudge( box, in->cw, -1 );
    /* the line gives way to it */
    moved = in->left;
    band( in );
    moved = in->left - moved;
    if ( moved != 0 ) {
        in->x += moved;
        in->text_end += moved;
        for ( frag = in->line->frags; frag != NULL; frag = frag->next ) {
            frag->x += moved;
            if ( frag->kind == FR_BOX ) {
                frag->box->x += moved;
            }
        }
    }
}

static void inl_walk( INL *in, BOX *parent )
{
    BOX        *box;
    FRAG       *frag;
    const CLEN *align;
    int32_t     clear_y;
    int         entered;

    for ( box = parent->first; box != NULL; box = box->next ) {
        if ( box->flags & BF_ABS ) {
            need_line( in );
            abs_defer( in->lay, box, in->x, in->y );
            continue;
        }
        if ( box->flags & BF_FLOAT ) {
            inl_float( in, box );
            continue;
        }
        switch ( box->kind ) {
        case BK_TEXT:
            inl_text( in, box );
            break;
        case BK_BREAK:
            need_line( in );
            line_end( in, 1 );
            in->glue = 0;
            clear_y = float_clear( in->fc, box->style->clear );
            if ( clear_y - in->oy > in->y ) {
                later_place( in );
                in->y = clear_y - in->oy;
            }
            break;
        case BK_INLINE:
            box_edges( box, in->cw );
            box_font( in->lay, box );
            need_line( in );
            entered = in->depth < DEPTH_MAX;
            if ( entered ) {
                in->open[in->depth] = box;
                in->open_rise[in->depth] = in->rise;
                align = &box->style->vertical_align;
                if ( align->kind == L_LEN ) {
                    in->rise += (int)clen_px( align, line_height( box->style, box->font ) );
                } else if ( align->px == KW_sub ) {
                    in->rise -= font_size( box->font ) / 5;
                } else if ( align->px == KW_super ) {
                    in->rise += font_size( box->font ) / 3;
                }
                in->x += box->mar[SIDE_LEFT];
                frag = frag_add( in, FR_INLINE, box );
                frag->flags = FF_FIRST;
                in->open_frag[in->depth++] = frag;
                in->x += edge_left( box );
            }
            inl_walk( in, box );
            if ( entered ) {
                need_line( in );
                in->depth--;
                frag = in->open_frag[in->depth];
                in->x += box->pad[SIDE_RIGHT] + box->bor[SIDE_RIGHT];
                frag->w = in->x - frag->x;
                frag->flags |= FF_LAST;
                in->x += box->mar[SIDE_RIGHT];
                in->rise = in->open_rise[in->depth];
                if ( edge_w( box ) > 0 ) {
                    in->content = 1;    /* its edges are something to see */
                }
            }
            break;
        case BK_MARKER:
            if ( box->flags & BF_OUTSIDE ) {
                break;
            }
            /* falls through */
        default:
            inl_atom( in, box );
            break;
        }
    }
}

int32_t inline_layout( LAYOUT *lay, BOX *box, FCTX *fc, int32_t ox, int32_t oy )
{
    INL   in;
    FONT *font = box_font( lay, box );
    int   ascent, descent, gap, height, lead;

    mem_set( &in, 0, sizeof( in ) );
    in.lay = lay;
    in.block = box;
    in.fc = fc;
    in.ox = ox;
    in.oy = oy;
    in.cx = edge_left( box );
    in.cw = MAX( box->w - edge_w( box ), 0 );
    in.y = edge_top( box );
    in.first_line = 1;
    box->lines = NULL;
    in.link = &box->lines;
    font_metrics( font, &ascent, &descent, &gap );
    height = line_height( box->style, font );
    lead = height - ascent - descent;
    in.strut_above = ascent + lead / 2;
    in.strut_below = height - in.strut_above;
    in.ascent = ascent;
    in.descent = descent;
    in.size = font_size( font );

    inl_walk( &in, box );
    line_end( &in, 0 );
    later_place( &in );
    return in.y - edge_top( box );
}

/* ------------------------------------------------------------------ */
/* how wide the lines want to be                                       */
/* ------------------------------------------------------------------ */
typedef struct {
    LAYOUT *lay;
    BOX    *block;
    int32_t min, max;
    int32_t line;       /* the line so far, if it is never broken */
    int32_t word;       /* what cannot be broken, so far */
    int32_t trail;      /* the spaces the line so far ends in */
} MEAS;

static void meas_break( MEAS *ms )
{
    ms->min = MAX( ms->min, ms->word );
    ms->word = 0;
}

static void meas_line( MEAS *ms )
{
    meas_break( ms );
    ms->max = MAX( ms->max, ms->line - ms->trail );
    ms->line = ms->trail = 0;
}

static void meas_walk( MEAS *ms, BOX *parent )
{
    BOX    *box;
    int32_t low, high, width, space;

    for ( box = parent->first; box != NULL; box = box->next ) {
        if ( box->flags & BF_ABS ) {
            continue;
        }
        if ( box->flags & BF_FLOAT ) {
            box_intrinsic( ms->lay, box, &low, &high );
            ms->min = MAX( ms->min, low + margin_w( box ) );
            ms->line += high + margin_w( box );
            ms->trail = 0;
            continue;
        }
        switch ( box->kind ) {
        case BK_TEXT: {
            const INHERIT *inh = box->style->inh;
            FONT          *font = box_font( ms->lay, box );
            const char    *text = box->u.text.chars;
            uint32_t       len = box->u.text.len, pos = 0, end;
            int            wrap = wraps( inh->white_space );

            while ( pos < len ) {
                if ( text[pos] == '\n' ) {
                    meas_line( ms );
                    pos++;
                } else if ( text[pos] == ' ' ) {
                    for ( end = pos; end < len && text[end] == ' '; end++ ) {
                    }
                    space = (int32_t)(end - pos) * (font_advance( font, ' ' ) + inh->letter_spacing +
                                                    inh->word_spacing);
                    ms->line += space;
                    if ( wrap ) {
                        meas_break( ms );
                        ms->trail += space;
                    } else {
                        ms->word += space;
                        ms->trail = folds( inh->white_space ) ? ms->trail + space : 0;
                    }
                    pos = end;
                } else {
                    end = wrap ? word_end( text, pos, len ) : pos;
                    if ( !wrap ) {
                        while ( end < len && text[end] != ' ' && text[end] != '\n' ) {
                            end++;
                        }
                    }
                    width = font_width( font, text + pos, end - pos, inh->letter_spacing );
                    ms->line += width;
                    ms->word += width;
                    ms->trail = 0;
                    if ( wrap && end < len && text[end] != ' ' && text[end] != '\n' ) {
                        meas_break( ms );       /* after a hyphen */
                    }
                    if ( wrap && (inh->word_break == KW_break_all || inh->overflow_wrap == KW_anywhere) ) {
                        ms->word = 0;           /* it may be cut anywhere: no least width to speak of */
                    }
                    pos = end;
                }
            }
            break;
        }
        case BK_BREAK:
            meas_line( ms );
            break;
        case BK_INLINE:
            box_edges( box, -1 );
            width = box->mar[SIDE_LEFT] + edge_left( box );
            ms->line += width;
            ms->word += width;
            meas_walk( ms, box );
            width = box->mar[SIDE_RIGHT] + box->pad[SIDE_RIGHT] + box->bor[SIDE_RIGHT];
            ms->line += width;
            ms->word += width;
            break;
        case BK_MARKER:
            if ( box->flags & BF_OUTSIDE ) {
                break;
            }
            marker_size( ms->lay, box );
            ms->line += box->w;
            ms->word += box->w;
            ms->trail = 0;
            break;
        default:
            box_intrinsic( ms->lay, box, &low, &high );
            if ( wraps( parent->style->inh->white_space ) ) {
                meas_break( ms );
                ms->min = MAX( ms->min, low + margin_w( box ) );
            } else {
                ms->word += high + margin_w( box );
            }
            ms->line += high + margin_w( box );
            ms->trail = 0;
            break;
        }
    }
}

void inline_intrinsic( LAYOUT *lay, BOX *box, int32_t *min, int32_t *max )
{
    MEAS ms;

    mem_set( &ms, 0, sizeof( ms ) );
    ms.lay = lay;
    ms.block = box;
    meas_walk( &ms, box );
    meas_line( &ms );
    *min = ms.min;
    *max = ms.max;
}
