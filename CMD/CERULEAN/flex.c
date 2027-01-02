/*
 * FLEX.C - flex boxes (BOX.H).
 *
 * The items of a flex box stand in a row (or a column).  Each starts
 * from the size it would like - its flex-basis, its width, or what its
 * contents come to - and then the room left over is shared among the
 * items that grow, or what is lacking is taken from those that shrink,
 * none going under its least size or over its most.  A row that may
 * wrap is broken into several when the items do not fit.
 *
 * Across the row an item is as tall as the row ("stretch") unless it
 * has a height of its own or is told to keep to the top, the middle or
 * the bottom.
 *
 * Not done: align-content (rows of a wrapped box keep to the top) and
 * baseline alignment (taken as the top).
 */
#include "layint.h"

#define HUGE_SIZE       0x3FFFFFFFL

typedef struct {
    BOX    *box;
    int32_t base;               /* the size it starts from, along the row: its border */
    int32_t least, most;
    int32_t size;               /* what it got */
    int32_t margins;            /* along the row: both together */
    FIX     grow, shrink;
    uint8_t frozen;
} ITEM;

static int is_row( const STYLE *style )
{
    return style->flex_direction != KW_column && style->flex_direction != KW_column_reverse;
}

/* the items in the order they are set: "order", then the page's */
static unsigned int gather( LAYOUT *lay, BOX *box, ITEM **out, int32_t spot_x, int32_t spot_y, int defer )
{
    BOX         *child;
    ITEM        *items;
    unsigned int count = 0, at;

    for ( child = box->first; child != NULL; child = child->next ) {
        count++;
    }
    items = (ITEM *)arena_alloc( lay->arena, (count + 1) * sizeof( ITEM ) );
    count = 0;
    for ( child = box->first; child != NULL; child = child->next ) {
        if ( child->flags & BF_ABS ) {
            if ( defer ) {
                abs_defer( lay, child, spot_x, spot_y );
            }
            continue;
        }
        if ( child->kind != BK_BLOCK && child->kind != BK_REPLACED ) {
            continue;
        }
        for ( at = count; at > 0 && items[at - 1].box->style->order > child->style->order; at-- ) {
            items[at] = items[at - 1];
        }
        mem_set( &items[at], 0, sizeof( ITEM ) );
        items[at].box = child;
        count++;
    }
    *out = items;
    return count;
}

/* The items of one row given their sizes: each item's base, least and
   most are set, and "room" is what the row has for them, margins and
   gaps taken off already. */
static void resolve( ITEM *items, unsigned int count, int32_t room )
{
    unsigned int index, rounds;
    int32_t      used = 0, left, size;
    int          growing, changed;

    for ( index = 0; index < count; index++ ) {
        items[index].size = MIN( MAX( items[index].base, items[index].least ), items[index].most );
        items[index].frozen = 0;
        used += items[index].size;
    }
    growing = used < room;
    for ( index = 0; index < count; index++ ) {
        /* what cannot give in the direction needed stays as it is */
        if ( (growing ? items[index].grow : items[index].shrink) == 0 ||
             (growing ? items[index].base > items[index].size : items[index].base < items[index].size) ) {
            items[index].frozen = 1;
        }
    }
    for ( rounds = 0; rounds <= count; rounds++ ) {
        int32_t weight = 0;

        left = room;
        for ( index = 0; index < count; index++ ) {
            if ( items[index].frozen ) {
                left -= items[index].size;
            } else {
                left -= items[index].base;
                /* shrinking is by size as well as by factor; the sum
                   is kept small enough to multiply */
                weight += growing ? items[index].grow >> 4
                                  : muldiv( items[index].shrink >> 4, MIN( items[index].base, 30000 ), 64 );
            }
        }
        if ( weight <= 0 || (growing ? left <= 0 : left >= 0) ) {
            for ( index = 0; index < count; index++ ) {
                if ( !items[index].frozen ) {
                    items[index].size = MIN( MAX( items[index].base, items[index].least ), items[index].most );
                }
            }
            return;
        }
        changed = 0;
        for ( index = 0; index < count; index++ ) {
            if ( items[index].frozen ) {
                continue;
            }
            size = items[index].base +
                   muldiv( left, growing ? items[index].grow >> 4
                                         : muldiv( items[index].shrink >> 4, MIN( items[index].base, 30000 ), 64 ),
                           weight );
            if ( size < items[index].least ) {
                items[index].size = items[index].least;
                items[index].frozen = 1;
                changed = 1;
            } else if ( size > items[index].most ) {
                items[index].size = items[index].most;
                items[index].frozen = 1;
                changed = 1;
            } else {
                items[index].size = size;
            }
        }
        if ( !changed ) {
            return;
        }
    }
}

/* where the first item of a row starts and how far apart the items
   stand, from what is left over ("spare") */
static void spread( int justify, int32_t spare, unsigned int count, int32_t *start, int32_t *between )
{
    *start = *between = 0;
    if ( spare <= 0 || count == 0 ) {
        if ( spare < 0 && justify == KW_center ) {
            *start = spare / 2;
        } else if ( spare < 0 && (justify == KW_flex_end || justify == KW_end || justify == KW_right) ) {
            *start = spare;
        }
        return;
    }
    switch ( justify ) {
    case KW_center:
        *start = spare / 2;
        break;
    case KW_flex_end: case KW_end: case KW_right:
        *start = spare;
        break;
    case KW_space_between:
        *between = count > 1 ? spare / (int32_t)(count - 1) : 0;
        break;
    case KW_space_around:
        *between = spare / (int32_t)count;
        *start = *between / 2;
        break;
    case KW_space_evenly:
        *between = spare / (int32_t)(count + 1);
        *start = *between;
        break;
    }
}

static int align_of( const BOX *box, const BOX *item )
{
    int align = item->style->align_self;

    if ( align == KW_auto || align == 0 ) {
        align = box->style->align_items;
    }
    return align == KW_normal || align == 0 ? KW_stretch : align;
}

static int open_margin( const BOX *item, int side )
{
    return item->style->margin[side].kind == L_AUTO;
}

/* ------------------------------------------------------------------ */
/* a row                                                               */
/* ------------------------------------------------------------------ */
static int32_t row_layout( LAYOUT *lay, BOX *box, int32_t inner_h )
{
    const STYLE *style = box->style;
    ITEM        *items, *item;
    unsigned int count, first, last, index, opens;
    int32_t      inner_w = MAX( box->w - edge_w( box ), 0 ), cx = edge_left( box ), cy = edge_top( box );
    int32_t      gap, row_gap, low, high, asked, used, spare, start, between, xpos, ypos = 0, cross, outer, top;
    int          wrap = style->flex_wrap == KW_wrap || style->flex_wrap == KW_wrap_reverse;
    int          reverse = style->flex_direction == KW_row_reverse, align;
    BOX         *child;

    count = gather( lay, box, &items, cx, cy, 1 );
    gap = MAX( clen_px( &style->column_gap, inner_w ), 0 );
    row_gap = MAX( clen_px( &style->row_gap, inner_h < 0 ? 0 : inner_h ), 0 );
    for ( index = 0; index < count; index++ ) {
        item = &items[index];
        child = item->box;
        box_intrinsic( lay, child, &low, &high );
        box_edges( child, inner_w );
        asked = box_asked( child, &child->style->width, inner_w, 1 );
        if ( child->style->flex_basis.kind == L_LEN ) {
            item->base = box_asked( child, &child->style->flex_basis, inner_w, 1 );
        } else {
            item->base = asked >= 0 ? asked : high;
        }
        item->least = box_asked( child, &child->style->min_width, inner_w, 1 );
        if ( item->least < 0 ) {
            /* no less than its contents need, unless they may be cut off */
            item->least = (child->flags & BF_CLIP) ? edge_w( child ) : asked >= 0 ? MIN( asked, low ) : low;
        }
        item->most = box_asked( child, &child->style->max_width, inner_w, 1 );
        if ( item->most < 0 ) {
            item->most = HUGE_SIZE;
        }
        item->most = MAX( item->most, item->least );
        item->grow = child->style->flex_grow;
        item->shrink = child->style->flex_shrink;
        item->margins = margin_w( child );
    }

    for ( first = 0; first < count; first = last ) {
        /* the items of this row */
        used = 0;
        for ( last = first; last < count; last++ ) {
            outer = MIN( MAX( items[last].base, items[last].least ), items[last].most ) + items[last].margins;
            if ( wrap && last > first && used + gap + outer > inner_w ) {
                break;
            }
            used += outer + (last > first ? gap : 0);
        }
        used = 0;
        for ( index = first; index < last; index++ ) {
            used += items[index].margins + (index > first ? gap : 0);
        }
        resolve( items + first, last - first, inner_w - used );

        cross = 0;
        opens = 0;
        for ( index = first; index < last; index++ ) {
            child = items[index].box;
            box_layout( lay, child, inner_w, inner_h, items[index].size, -1 );
            cross = MAX( cross, child->h + margin_h( child ) );
            used += items[index].size;
            opens += open_margin( child, SIDE_LEFT ) + open_margin( child, SIDE_RIGHT );
        }
        if ( !wrap && inner_h >= 0 ) {
            cross = inner_h;
        }
        spare = inner_w - used;
        spread( opens > 0 ? KW_flex_start : style->justify_content, spare, last - first, &start, &between );
        xpos = start;
        for ( index = first; index < last; index++ ) {
            child = items[index].box;
            if ( opens > 0 && spare > 0 ) {
                /* margins left open take what is over */
                if ( open_margin( child, SIDE_LEFT ) ) {
                    child->mar[SIDE_LEFT] += spare / (int32_t)opens;
                }
                if ( open_margin( child, SIDE_RIGHT ) ) {
                    child->mar[SIDE_RIGHT] += spare / (int32_t)opens;
                }
            }
            align = align_of( box, child );
            outer = child->h + margin_h( child );
            top = 0;
            if ( open_margin( child, SIDE_TOP ) && cross > outer ) {
                top = open_margin( child, SIDE_BOTTOM ) ? (cross - outer) / 2 : cross - outer;
            } else if ( align == KW_stretch && outer < cross && child->kind == BK_BLOCK &&
                        box_asked( child, &child->style->height, inner_h, 0 ) < 0 ) {
                /* as tall as the row: laid out again only if what is
                   inside it goes by its height */
                asked = box_clamp_h( child, cross - margin_h( child ), inner_h );
                if ( child->display == KW_flex ) {
                    box_again( lay, child, inner_w, inner_h, items[index].size, asked );
                } else {
                    child->h = asked;
                }
            } else if ( align == KW_center ) {
                top = (cross - outer) / 2;
            } else if ( align == KW_flex_end || align == KW_end ) {
                top = cross - outer;
            }
            child->x = cx + xpos + child->mar[SIDE_LEFT];
            if ( reverse ) {
                child->x = cx + inner_w - xpos - child->mar[SIDE_LEFT] - child->w;
            }
            child->y = cy + ypos + top + child->mar[SIDE_TOP];
            xpos += child->w + margin_w( child ) + gap + between;
            box_nudge( child, inner_w, inner_h );
        }
        ypos += cross + row_gap;
    }
    return count > 0 ? ypos - row_gap : 0;
}

/* ------------------------------------------------------------------ */
/* a column                                                            */
/* ------------------------------------------------------------------ */
static int32_t column_layout( LAYOUT *lay, BOX *box, int32_t inner_h )
{
    const STYLE *style = box->style;
    ITEM        *items, *item;
    unsigned int count, index, opens = 0;
    int32_t      inner_w = MAX( box->w - edge_w( box ), 0 ), cx = edge_left( box ), cy = edge_top( box );
    int32_t      gap, asked, width, used = 0, spare = 0, start = 0, between = 0, ypos, left, side;
    int          align;
    BOX         *child;

    count = gather( lay, box, &items, cx, cy, 1 );
    gap = MAX( clen_px( &style->row_gap, inner_h < 0 ? 0 : inner_h ), 0 );
    if ( style->flex_direction == KW_column_reverse ) {
        /* the same boxes, bottom first */
        for ( index = 0; index < count / 2; index++ ) {
            child = items[index].box;
            items[index].box = items[count - 1 - index].box;
            items[count - 1 - index].box = child;
        }
    }
    for ( index = 0; index < count; index++ ) {
        item = &items[index];
        child = item->box;
        align = align_of( box, child );
        box_edges( child, inner_w );
        width = -1;
        if ( align == KW_stretch && child->kind == BK_BLOCK && child->display != KW_table &&
             box_asked( child, &child->style->width, inner_w, 1 ) < 0 &&
             !open_margin( child, SIDE_LEFT ) && !open_margin( child, SIDE_RIGHT ) ) {
            width = box_clamp_w( child, MAX( inner_w - margin_w( child ), 0 ), inner_w );
        }
        box_layout( lay, child, inner_w, inner_h, width, -1 );
        asked = box_asked( child, &child->style->height, inner_h, 0 );
        if ( child->style->flex_basis.kind == L_LEN &&
             (child->style->flex_basis.pct == 0 || inner_h >= 0) ) {
            item->base = box_asked( child, &child->style->flex_basis, inner_h, 0 );
        } else {
            item->base = child->h;
        }
        item->least = box_asked( child, &child->style->min_height, inner_h, 0 );
        if ( item->least < 0 ) {
            item->least = (child->flags & BF_CLIP) ? edge_h( child ) : asked >= 0 ? MIN( asked, child->h ) : child->h;
        }
        item->most = box_asked( child, &child->style->max_height, inner_h, 0 );
        if ( item->most < 0 ) {
            item->most = HUGE_SIZE;
        }
        item->most = MAX( item->most, item->least );
        item->grow = child->style->flex_grow;
        item->shrink = child->style->flex_shrink;
        item->margins = margin_h( child );
        item->size = child->h;
        used += item->margins + (index > 0 ? gap : 0);
        opens += open_margin( child, SIDE_TOP ) + open_margin( child, SIDE_BOTTOM );
    }
    if ( inner_h >= 0 ) {
        /* a height to fill: the items share it */
        resolve( items, count, inner_h - used );
        for ( index = 0; index < count; index++ ) {
            child = items[index].box;
            if ( items[index].size != child->h ) {
                if ( child->kind == BK_BLOCK ) {
                    box_again( lay, child, inner_w, inner_h, child->w, items[index].size );
                } else {
                    child->h = items[index].size;
                }
            }
            used += child->h;
        }
        spare = inner_h - used;
        spread( opens > 0 ? KW_flex_start : style->justify_content, spare, count, &start, &between );
    }

    ypos = start;
    for ( index = 0; index < count; index++ ) {
        child = items[index].box;
        if ( opens > 0 && spare > 0 ) {
            if ( open_margin( child, SIDE_TOP ) ) {
                child->mar[SIDE_TOP] += spare / (int32_t)opens;
            }
            if ( open_margin( child, SIDE_BOTTOM ) ) {
                child->mar[SIDE_BOTTOM] += spare / (int32_t)opens;
            }
        }
        /* across the column: where the room at its sides goes */
        align = align_of( box, child );
        left = 0;
        side = inner_w - child->w - margin_w( child );
        if ( open_margin( child, SIDE_LEFT ) ) {
            left = open_margin( child, SIDE_RIGHT ) ? side / 2 : side;
        } else if ( !open_margin( child, SIDE_RIGHT ) ) {
            if ( align == KW_center ) {
                left = side / 2;
            } else if ( align == KW_flex_end || align == KW_end ) {
                left = side;
            }
        }
        child->x = cx + child->mar[SIDE_LEFT] + (side > 0 || align == KW_center ? left : 0);
        child->y = cy + ypos + child->mar[SIDE_TOP];
        ypos += child->h + margin_h( child ) + gap + between;
        box_nudge( child, inner_w, inner_h );
    }
    return count > 0 ? ypos - gap - between : 0;
}

int32_t flex_layout( LAYOUT *lay, BOX *box, int32_t inner_h )
{
    return is_row( box->style ) ? row_layout( lay, box, inner_h ) : column_layout( lay, box, inner_h );
}

void flex_intrinsic( LAYOUT *lay, BOX *box, int32_t *min, int32_t *max )
{
    const STYLE *style = box->style;
    ITEM        *items;
    unsigned int count = gather( lay, box, &items, 0, 0, 0 ), index;
    int32_t      low, high, gap = MAX( clen_px( &style->column_gap, 0 ), 0 );
    int          row = is_row( style ), wrap = style->flex_wrap == KW_wrap || style->flex_wrap == KW_wrap_reverse;

    *min = *max = 0;
    for ( index = 0; index < count; index++ ) {
        box_intrinsic( lay, items[index].box, &low, &high );
        if ( items[index].box->flags & BF_CLIP ) {
            low = edge_w( items[index].box );
        }
        low += margin_w( items[index].box );
        high += margin_w( items[index].box );
        if ( row ) {
            *max += high + (index > 0 ? gap : 0);
            if ( wrap ) {
                *min = MAX( *min, low );
            } else {
                *min += low + (index > 0 ? gap : 0);
            }
        } else {
            *min = MAX( *min, low );
            *max = MAX( *max, high );
        }
    }
}
