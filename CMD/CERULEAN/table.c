/*
 * TABLE.C - tables (BOX.H).
 *
 * BOXTREE.C has seen to it that a table holds captions, row groups
 * and rows, and a row cells.  Here:
 *
 *   1. THE GRID.  The rows in the order they show (head groups, then
 *      the rest, then foot groups), and for each cell its column, with
 *      cells that span rows keeping later cells out of their columns.
 *   2. THE COLUMNS.  Each cell says the least and the most it wants to
 *      be wide (box_intrinsic); a column is as its widest cell.  A
 *      cell across several columns widens them if together they are
 *      too narrow for it.
 *   3. THE WIDTHS.  The table is the width it is told, or as wide as
 *      its columns like but no wider than where it stands; the columns
 *      share that out - each at least its least, the room beyond that
 *      by how much more each could use.
 *   4. THE ROWS.  Every cell is laid out at its columns' width; a row
 *      is as tall as its tallest cell, and each cell is then made that
 *      tall and its contents moved down inside it as its
 *      vertical-align says.
 *
 * "border-collapse: collapse" is drawn as no gaps between cells, and
 * of two borders that would lie side by side only one is kept.
 */
#include "layint.h"

#define COLS_FIRST      64              /* columns there is room for at first: more is made as they come */
#define COLS_MOST       10000           /* ...up to this many: more is a page gone wrong */
#define COLSPAN_MOST    1000            /* columns one cell reaches across, as HTML holds a colspan */
#define ROWSPAN_MOST    1024            /* rows one cell reaches down: more is a page gone wrong */
#define ROWS_MAX        20000

typedef struct {
    int32_t min, max;           /* what its cells want */
    int32_t width;              /* what it got */
    int32_t pct;                /* the share of the table a cell asked for it, 1/32 %; 0 for none */
    uint8_t fixed;              /* a cell gave it a width in pixels */
} COL;

struct TABLEINFO {
    unsigned int ncols, nrows;
    BOX        **rows;
    COL         *cols;
    int          measured;
    int          fixed;         /* table-layout: fixed - the first row's widths are the columns' */
};

static int is_row( const BOX *box )
{
    return box->kind == BK_BLOCK && box->display == KW_table_row;
}

static int is_group( const BOX *box )
{
    return box->kind == BK_BLOCK && (box->display == KW_table_row_group ||
                                     box->display == KW_table_header_group ||
                                     box->display == KW_table_footer_group);
}

/* the rows of a table, in the order they show: which pass a child of
   the table belongs to */
static int pass_of( const BOX *child )
{
    return child->display == KW_table_header_group ? 0 : child->display == KW_table_footer_group ? 2 : 1;
}

static unsigned int rows_walk( const BOX *table, BOX **rows, unsigned int room )
{
    const BOX   *child;
    BOX         *row;
    unsigned int count = 0;
    int          pass;

    for ( pass = 0; pass < 3; pass++ ) {
        for ( child = table->first; child != NULL; child = child->next ) {
            if ( pass_of( child ) != pass ) {
                continue;
            }
            if ( is_row( child ) ) {
                if ( rows != NULL && count < room ) {
                    rows[count] = (BOX *)child;
                }
                count++;
            } else if ( is_group( child ) ) {
                for ( row = child->first; row != NULL; row = row->next ) {
                    if ( is_row( row ) ) {
                        if ( rows != NULL && count < room ) {
                            rows[count] = row;
                        }
                        count++;
                    }
                }
            }
        }
    }
    return count;
}

/* what the grid is told of each column while the cells are placed.
   The lists are as long as the widest row so far needs: a table of 200
   columns used to pile the last 136 into the 64th. */
typedef struct {
    uint16_t    *busy;          /* rows a cell from above still takes of each column */
    BOX        **above;         /* the cell last put in each column */
    unsigned int room;          /* columns the two lists hold */
} COLTRACK;

/* room for "want" columns, COLS_MOST at most: the lists are made again
   twice as long and what they held is kept */
static void track_room( LAYOUT *lay, COLTRACK *track, unsigned int want )
{
    unsigned int room = track->room > 0 ? track->room : COLS_FIRST;
    uint16_t    *busy;
    BOX        **above;

    if ( want <= track->room ) {
        return;
    }
    while ( room < want ) {
        room *= 2;
    }
    room = MIN( room, COLS_MOST );
    busy = (uint16_t *)arena_alloc( lay->arena, room * sizeof( uint16_t ) );
    above = (BOX **)arena_alloc( lay->arena, room * sizeof( BOX * ) );
    if ( track->room > 0 ) {
        mem_cpy( busy, track->busy, track->room * sizeof( uint16_t ) );
        mem_cpy( above, track->above, track->room * sizeof( BOX * ) );
    }
    track->busy = busy;
    track->above = above;
    track->room = room;
}

static struct TABLEINFO *table_info( LAYOUT *lay, BOX *table )
{
    struct TABLEINFO *info = table->u.grid;
    COLTRACK          track;
    BOX              *cell, *before;
    unsigned int      row, col, span, down, index, ncols = 0;
    int               collapse = table->style->inh->border_collapse == KW_collapse;

    if ( info != NULL ) {
        return info;
    }
    info = (struct TABLEINFO *)arena_alloc( lay->arena, sizeof( struct TABLEINFO ) );
    table->u.grid = info;
    info->nrows = rows_walk( table, NULL, 0 );
    if ( info->nrows > ROWS_MAX ) {
        info->nrows = ROWS_MAX;
    }
    info->rows = (BOX **)arena_alloc( lay->arena, (info->nrows + 1) * sizeof( BOX * ) );
    rows_walk( table, info->rows, info->nrows );

    mem_set( &track, 0, sizeof( track ) );
    track_room( lay, &track, 1 );
    for ( row = 0; row < info->nrows; row++ ) {
        col = 0;
        before = NULL;
        for ( cell = info->rows[row]->first; cell != NULL; cell = cell->next ) {
            if ( cell->kind != BK_BLOCK || cell->display != KW_table_cell ) {
                continue;
            }
            while ( col < COLS_MOST - 1 && col < track.room && track.busy[col] > 0 ) {
                col++;
            }
            span = cell->node != NULL ? (unsigned int)node_attr_int( cell->node, A_colspan, 1 ) : 1;
            down = cell->node != NULL ? (unsigned int)node_attr_int( cell->node, A_rowspan, 1 ) : 1;
            span = span < 1 ? 1 : MIN( span, COLSPAN_MOST );
            span = MIN( span, COLS_MOST - col );
            down = down < 1 ? 1 : down > info->nrows - row ? info->nrows - row : down;
            down = MIN( down, ROWSPAN_MOST );
            track_room( lay, &track, col + span );
            cell->u.cell.col = (uint16_t)col;
            cell->u.cell.row = (uint16_t)row;
            cell->u.cell.colspan = (uint16_t)span;
            cell->u.cell.rowspan = (uint16_t)down;
            if ( collapse ) {
                /* of two borders side by side, the one that came first stays */
                const STYLE *style = cell->style;

                if ( style->border_width[SIDE_LEFT] > 0 &&
                     ((before != NULL && before->style->border_width[SIDE_RIGHT] > 0) ||
                      (col == 0 && table->style->border_width[SIDE_LEFT] > 0)) ) {
                    cell->flags |= BF_NOLEFT;
                }
                if ( style->border_width[SIDE_TOP] > 0 &&
                     ((track.above[col] != NULL && track.above[col]->style->border_width[SIDE_BOTTOM] > 0) ||
                      (row == 0 && table->style->border_width[SIDE_TOP] > 0)) ) {
                    cell->flags |= BF_NOTOP;
                }
                if ( row + down >= info->nrows && style->border_width[SIDE_BOTTOM] > 0 &&
                     table->style->border_width[SIDE_BOTTOM] > 0 ) {
                    cell->flags |= BF_NOBOTTOM;
                }
            }
            for ( index = col; index < col + span; index++ ) {
                track.busy[index] = (uint16_t)down;
                track.above[index] = cell;
            }
            before = cell;
            col += span;
            ncols = MAX( ncols, col );
            if ( col > COLS_MOST - 1 ) {
                col = COLS_MOST - 1;
            }
        }
        if ( collapse && before != NULL && before->style->border_width[SIDE_RIGHT] > 0 &&
             table->style->border_width[SIDE_RIGHT] > 0 &&
             before->u.cell.col + before->u.cell.colspan >= ncols ) {
            before->flags |= BF_NORIGHT;
        }
        for ( index = 0; index < ncols; index++ ) {
            if ( track.busy[index] > 0 ) {
                track.busy[index]--;
            }
        }
    }
    info->ncols = ncols;
    info->cols = (COL *)arena_alloc( lay->arena, (ncols + 1) * sizeof( COL ) );
    return info;
}

/* what every column wants, from its cells */
static void table_measure( LAYOUT *lay, BOX *table, struct TABLEINFO *info, int32_t spacing )
{
    unsigned int row, index, first, span;
    int32_t      low, high, have_min, have_max, more, share, weight;
    BOX         *cell;
    COL         *col;
    int          pass;

    if ( info->measured ) {
        return;
    }
    info->measured = 1;
    info->fixed = table->style->table_layout == KW_fixed && table->style->width.kind == L_LEN;
    if ( info->fixed ) {
        /* the widths the first row gives, and nothing asked of the
           contents: a column with no width takes a share of the rest */
        for ( cell = info->nrows > 0 ? info->rows[0]->first : NULL; cell != NULL; cell = cell->next ) {
            if ( cell->kind != BK_BLOCK || cell->display != KW_table_cell ) {
                continue;
            }
            box_edges( cell, -1 );
            first = cell->u.cell.col;
            span = cell->u.cell.colspan;
            low = box_asked( cell, &cell->style->width, -1, 1 );
            for ( index = first; index < first + span; index++ ) {
                col = &info->cols[index];
                if ( low >= 0 ) {
                    col->min = col->max = low / (int32_t)span;
                    col->fixed = 1;
                } else if ( clen_has_pct( &cell->style->width ) ) {
                    col->pct = cell->style->width.pct / (int32_t)span;
                }
            }
        }
        return;
    }
    /* cells of one column first, then those across several */
    for ( pass = 0; pass < 2; pass++ ) {
        for ( row = 0; row < info->nrows; row++ ) {
            for ( cell = info->rows[row]->first; cell != NULL; cell = cell->next ) {
                if ( cell->kind != BK_BLOCK || cell->display != KW_table_cell ||
                     (cell->u.cell.colspan > 1) != pass ) {
                    continue;
                }
                box_intrinsic( lay, cell, &low, &high );
                first = cell->u.cell.col;
                span = cell->u.cell.colspan;
                col = &info->cols[first];
                if ( pass == 0 ) {
                    col->min = MAX( col->min, low );
                    col->max = MAX( col->max, high );
                    if ( clen_has_pct( &cell->style->width ) ) {
                        col->pct = MAX( col->pct, (int32_t)cell->style->width.pct );
                    } else if ( cell->style->width.kind == L_LEN ) {
                        col->fixed = 1;
                    }
                    continue;
                }
                have_min = have_max = spacing * (int32_t)(span - 1);
                weight = 0;
                for ( index = first; index < first + span; index++ ) {
                    have_min += info->cols[index].min;
                    have_max += info->cols[index].max;
                    weight += info->cols[index].max;
                }
                /* what it lacks, shared by how much each column wants
                   already - equally if none wants anything */
                more = low - have_min;
                for ( index = first; more > 0 && index < first + span; index++ ) {
                    share = index == first + span - 1 ? more
                            : weight > 0 ? muldiv( low - have_min, info->cols[index].max, weight )
                            : (low - have_min) / (int32_t)span;
                    share = MIN( share, more );
                    info->cols[index].min += share;
                    more -= share;
                }
                more = high - have_max;
                for ( index = first; more > 0 && index < first + span; index++ ) {
                    share = index == first + span - 1 ? more
                            : weight > 0 ? muldiv( high - have_max, info->cols[index].max, weight )
                            : (high - have_max) / (int32_t)span;
                    share = MIN( share, more );
                    info->cols[index].max += share;
                    more -= share;
                }
            }
        }
    }
    for ( index = 0; index < info->ncols; index++ ) {
        if ( info->cols[index].max < info->cols[index].min ) {
            info->cols[index].max = info->cols[index].min;
        }
    }
}

static void spacing_of( const BOX *table, int32_t *across, int32_t *down )
{
    const INHERIT *inh = table->style->inh;

    if ( inh->border_collapse == KW_collapse ) {
        *across = *down = 0;
    } else {
        *across = MAX( inh->border_spacing_h, 0 );
        *down = MAX( inh->border_spacing_v, 0 );
    }
}

void table_intrinsic( LAYOUT *lay, BOX *box, int32_t *min, int32_t *max )
{
    struct TABLEINFO *info = table_info( lay, box );
    int32_t           across, down, low, high;
    unsigned int      index;

    spacing_of( box, &across, &down );
    table_measure( lay, box, info, across );
    low = high = edge_w( box ) + (info->ncols > 0 ? across * (int32_t)(info->ncols + 1) : 0);
    for ( index = 0; index < info->ncols; index++ ) {
        low += info->cols[index].min;
        high += info->cols[index].max;
    }
    *min = low;
    *max = high;
}

/* "room" pixels shared among the columns */
static void share_out( struct TABLEINFO *info, int32_t room )
{
    COL         *cols = info->cols, *col;
    unsigned int index, count = info->ncols, last_open = count, grows = 0;
    int32_t      total_pct = 0, left = room, sum_min = 0, sum_max = 0, grow_max = 0, given = 0, over;

    if ( count == 0 ) {
        return;
    }
    for ( index = 0; index < count; index++ ) {
        total_pct += cols[index].pct;
    }
    for ( index = 0; index < count; index++ ) {
        col = &cols[index];
        if ( col->pct > 0 ) {
            /* more than the whole table asked for: each a share of it */
            col->width = muldiv( room, total_pct > 100 * PCT_ONE ? muldiv( col->pct, 100 * PCT_ONE, total_pct )
                                                                 : col->pct, 100 * PCT_ONE );
            col->width = MAX( col->width, col->min );
            left -= col->width;
        } else {
            sum_min += col->min;
            sum_max += col->max;
            last_open = index;
            if ( !col->fixed ) {
                grows++;
                grow_max += col->max;
            }
        }
    }
    if ( last_open == count ) {
        /* every column asked for a share: what is over goes to them
           as they asked */
        over = left;
        for ( index = 0; over > 0 && total_pct > 0 && index < count; index++ ) {
            cols[index].width += index == count - 1 ? left : muldiv( over, cols[index].pct, total_pct );
            left -= index == count - 1 ? left : muldiv( over, cols[index].pct, total_pct );
        }
        return;
    }
    for ( index = 0; index < count; index++ ) {
        col = &cols[index];
        if ( col->pct > 0 ) {
            continue;
        }
        if ( left >= sum_max ) {
            /* room to spare: to the columns no cell gave a width, by
               what each wants; to all of them if every one was given */
            over = left - sum_max;
            if ( grows > 0 ) {
                col->width = col->max + (col->fixed ? 0 : grow_max > 0 ? muldiv( over, col->max, grow_max )
                                                                      : over / (int32_t)grows);
            } else {
                col->width = col->max + (sum_max > 0 ? muldiv( over, col->max, sum_max )
                                                     : over / (int32_t)count);
            }
        } else if ( left > sum_min ) {
            col->width = col->min + muldiv( col->max - col->min, left - sum_min, sum_max - sum_min );
        } else {
            col->width = col->min;
        }
        given += col->width;
    }
    /* the pixels the divisions dropped */
    if ( left > given && left >= sum_min ) {
        cols[last_open].width += left - given;
    }
}

/* what is positioned among a table's parts waits like any other */
static void defer_loose( LAYOUT *lay, BOX *parent, int32_t x, int32_t y )
{
    BOX *child;

    for ( child = parent->first; child != NULL; child = child->next ) {
        if ( child->flags & BF_ABS ) {
            abs_defer( lay, child, x, y );
        }
    }
}

/* everything in a box moved down */
static void shift_in( BOX *parent, int32_t down )
{
    BOX *child;

    for ( child = parent->first; child != NULL; child = child->next ) {
        if ( child->kind == BK_INLINE ) {
            shift_in( child, down );
        } else if ( child->kind != BK_TEXT && child->kind != BK_BREAK ) {
            child->y += down;
        }
    }
}

static void shift_contents( BOX *box, int32_t down )
{
    LINE *line;

    if ( down == 0 ) {
        return;
    }
    for ( line = box->lines; line != NULL; line = line->next ) {
        line->y += down;
    }
    shift_in( box, down );
    if ( box->baseline >= 0 ) {
        box->baseline += down;
    }
}

void table_layout( LAYOUT *lay, BOX *box, int32_t cb_w, int32_t cb_h, int32_t force_w )
{
    struct TABLEINFO *info = table_info( lay, box );
    const STYLE      *style = box->style;
    int32_t           across, down, low, high, asked, width, room, ypos, xpos, cell_w, have, need, tall, extra;
    int32_t          *row_h, *row_y, *col_x, natural, top;
    unsigned int      row, index, last;
    BOX              *cell, *child, *group, *outer = lay->positioned;
    int               pass, holds = style->position != KW_static;

    spacing_of( box, &across, &down );
    table_measure( lay, box, info, across );
    table_intrinsic( lay, box, &low, &high );   /* with the edges as box_intrinsic left them */
    box_edges( box, cb_w );
    asked = force_w >= 0 ? force_w : box_asked( box, &style->width, cb_w, 1 );
    if ( asked >= 0 ) {
        width = MAX( asked, low );
    } else {
        width = MIN( MAX( low, cb_w - margin_w( box ) ), high );
        width = MAX( box_clamp_w( box, width, cb_w ), low );
    }
    room = width - edge_w( box ) - (info->ncols > 0 ? across * (int32_t)(info->ncols + 1) : 0);
    share_out( info, MAX( room, 0 ) );
    if ( holds ) {
        lay->positioned = box;
    }

    col_x = (int32_t *)arena_alloc( lay->arena, (info->ncols + 1) * sizeof( int32_t ) );
    row_h = (int32_t *)arena_alloc( lay->arena, (info->nrows + 1) * sizeof( int32_t ) );
    row_y = (int32_t *)arena_alloc( lay->arena, (info->nrows + 1) * sizeof( int32_t ) );
    xpos = edge_left( box ) + across;
    for ( index = 0; index < info->ncols; index++ ) {
        col_x[index] = xpos;
        xpos += info->cols[index].width + across;
    }
    col_x[info->ncols] = xpos;
    width = MAX( width, xpos + box->pad[SIDE_RIGHT] + box->bor[SIDE_RIGHT] );
    box->w = width;

    defer_loose( lay, box, edge_left( box ), edge_top( box ) );
    for ( child = box->first; child != NULL; child = child->next ) {
        if ( is_group( child ) ) {
            defer_loose( lay, child, 0, 0 );
        }
    }
    for ( row = 0; row < info->nrows; row++ ) {
        defer_loose( lay, info->rows[row], 0, 0 );
    }

    /* captions above the rows */
    ypos = edge_top( box );
    for ( child = box->first; child != NULL; child = child->next ) {
        if ( child->kind == BK_BLOCK && child->display == KW_table_caption && in_flow( child ) &&
             child->style->inh->caption_side != KW_bottom ) {
            box_edges( child, width );
            box_layout( lay, child, width - edge_w( box ), -1, width - edge_w( box ) - margin_w( child ), -1 );
            child->x = edge_left( box ) + child->mar[SIDE_LEFT];
            child->y = ypos + child->mar[SIDE_TOP];
            ypos = child->y + child->h + child->mar[SIDE_BOTTOM];
        }
    }

    /* the cells at their widths; a row as tall as its tallest */
    for ( row = 0; row < info->nrows; row++ ) {
        box_edges( info->rows[row], -1 );
        tall = box_asked( info->rows[row], &info->rows[row]->style->height, -1, 0 );
        row_h[row] = MAX( tall, 0 );
        for ( cell = info->rows[row]->first; cell != NULL; cell = cell->next ) {
            if ( cell->kind != BK_BLOCK || cell->display != KW_table_cell ) {
                continue;
            }
            last = cell->u.cell.col + cell->u.cell.colspan - 1;
            cell_w = col_x[last] + info->cols[last].width - col_x[cell->u.cell.col];
            box_layout( lay, cell, cell_w, -1, cell_w, -1 );
            if ( cell->u.cell.rowspan == 1 ) {
                row_h[row] = MAX( row_h[row], cell->h );
            }
        }
    }
    /* a cell down several rows makes the last of them taller if they
       are not tall enough together */
    for ( row = 0; row < info->nrows; row++ ) {
        for ( cell = info->rows[row]->first; cell != NULL; cell = cell->next ) {
            if ( cell->kind != BK_BLOCK || cell->display != KW_table_cell || cell->u.cell.rowspan < 2 ) {
                continue;
            }
            last = row + cell->u.cell.rowspan - 1;
            have = down * (int32_t)(cell->u.cell.rowspan - 1);
            for ( index = row; index <= last; index++ ) {
                have += row_h[index];
            }
            if ( cell->h > have ) {
                row_h[last] += cell->h - have;
            }
        }
    }
    /* a table told to be taller than its rows: they share the rest */
    need = box_asked( box, &style->height, cb_h, 0 );
    have = ypos - edge_top( box ) + edge_h( box ) + down;
    for ( row = 0; row < info->nrows; row++ ) {
        have += row_h[row] + down;
    }
    if ( need > have && info->nrows > 0 ) {
        extra = (need - have) / (int32_t)info->nrows;
        for ( row = 0; row < info->nrows; row++ ) {
            row_h[row] += row == info->nrows - 1 ? need - have - extra * (int32_t)(info->nrows - 1) : extra;
        }
    }

    ypos += info->nrows > 0 ? down : 0;
    for ( row = 0; row < info->nrows; row++ ) {
        row_y[row] = ypos;
        ypos += row_h[row] + down;
    }
    row_y[info->nrows] = ypos;

    /* groups round their rows, rows, and the cells in them */
    for ( child = box->first; child != NULL; child = child->next ) {
        if ( is_group( child ) ) {
            child->flags &= (uint16_t)~BF_LAID;
        }
    }
    for ( pass = 0; pass < 2; pass++ ) {
        for ( row = 0; row < info->nrows; row++ ) {
            BOX *line = info->rows[row];

            group = line->parent != box ? line->parent : NULL;
            if ( pass == 0 ) {
                if ( group != NULL && !(group->flags & BF_LAID) ) {
                    group->flags |= BF_LAID;
                    group->x = edge_left( box );
                    group->y = row_y[row];
                    group->w = width - edge_w( box );
                    group->h = 0;
                }
                if ( group != NULL ) {
                    group->h = row_y[row] + row_h[row] - group->y;
                }
                continue;
            }
            line->flags |= BF_LAID;
            line->x = group != NULL ? 0 : edge_left( box );
            line->y = row_y[row] - (group != NULL ? group->y : 0);
            line->w = width - edge_w( box );
            line->h = row_h[row];
            for ( cell = line->first; cell != NULL; cell = cell->next ) {
                if ( cell->kind != BK_BLOCK || cell->display != KW_table_cell ) {
                    continue;
                }
                last = row + cell->u.cell.rowspan - 1;
                natural = cell->h;
                cell->x = col_x[cell->u.cell.col] - edge_left( box );
                cell->y = 0;
                cell->h = row_y[last] + row_h[last] - row_y[row];
                top = 0;
                if ( cell->style->vertical_align.kind == L_KEYWORD ) {
                    if ( cell->style->vertical_align.px == KW_middle ) {
                        top = (cell->h - natural) / 2;
                    } else if ( cell->style->vertical_align.px == KW_bottom ) {
                        top = cell->h - natural;
                    }
                }
                shift_contents( cell, MAX( top, 0 ) );
            }
        }
    }

    /* captions below */
    for ( child = box->first; child != NULL; child = child->next ) {
        if ( child->kind == BK_BLOCK && child->display == KW_table_caption && in_flow( child ) &&
             child->style->inh->caption_side == KW_bottom ) {
            box_edges( child, width );
            box_layout( lay, child, width - edge_w( box ), -1, width - edge_w( box ) - margin_w( child ), -1 );
            child->x = edge_left( box ) + child->mar[SIDE_LEFT];
            child->y = ypos + child->mar[SIDE_TOP];
            ypos = child->y + child->h + child->mar[SIDE_BOTTOM];
        }
    }
    box->h = ypos + box->pad[SIDE_BOTTOM] + box->bor[SIDE_BOTTOM];
    if ( need > box->h ) {
        box->h = need;
    }
    box->baseline = -1;
    box->flags |= BF_LAID;
    lay->positioned = outer;
    if ( holds ) {
        abs_finish( lay, box );
    }
}
