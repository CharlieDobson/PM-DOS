/*
 * BOXTREE.C - the boxes a styled tree makes (BOX.H).
 *
 * One pass over the tree in the order of the page.  What comes out
 * obeys three rules the rest of the layout relies on:
 *
 *   - A BK_BLOCK holds blocks only, or what goes in lines only
 *     (BF_INLINES).  Where a page mixes them, each run of the second
 *     kind gets a block of its own that no element stands behind.
 *   - A table holds captions, row groups and rows; a row group rows; a
 *     row cells.  Whatever else a page puts there is wrapped in what
 *     is missing, and a stray cell or row gets a table round it.
 *   - A BK_INLINE holds nothing that is a block: an element written as
 *     inline with a block inside it is made a block itself.
 *
 * TEXT IS MADE READY HERE: white space folded as the style says, the
 * case changed, tabs laid out.  The lines (INLINE.C) then only measure
 * and break.  Folding runs across elements - "a <b> b</b>" has one
 * space - so the state of it is carried along the page and starts
 * afresh at every block.
 */
#include "layint.h"

/* ELEMENTS INSIDE ONE ANOTHER make boxes inside one another, and every
   later stage goes down the boxes by calling itself: laying out a box
   in a line of text inside a table takes the most, about a kilobyte
   and a half of stack a level.  Past DEPTH_MOST levels an element's
   contents make no boxes, which keeps the deepest page the parser lets
   through well inside the stack (256K, DOSINT.ASM). */
#define DEPTH_MOST      100

typedef struct {
    LAYOUT *lay;
    int     space;      /* the line so far ends in a space that folds, or has not begun */
    int     depth;      /* elements the one being built is inside */
    const NODE  *last_item;     /* the <li> last numbered, and its number: the next is one more */
    unsigned int last_number;
} BUILD;

static void build_node( BUILD *bd, BOX *parent, NODE *node );
static void finish( BUILD *bd, BOX *box );

BOX *box_new( LAYOUT *lay, int kind, int display, NODE *node, const STYLE *style )
{
    BOX *box = (BOX *)arena_alloc( lay->arena, sizeof( BOX ) );

    box->kind = (uint8_t)kind;
    box->display = (uint8_t)display;
    box->node = node;
    box->style = style;
    box->baseline = -1;
    lay->boxes++;
    return box;
}

static void box_append( BOX *parent, BOX *child )
{
    child->parent = parent;
    child->next = NULL;
    if ( parent->last != NULL ) {
        parent->last->next = child;
    } else {
        parent->first = child;
    }
    parent->last = child;
}

int is_table_part( const BOX *box )
{
    switch ( box->display ) {
    case KW_table_row_group: case KW_table_header_group: case KW_table_footer_group:
    case KW_table_row: case KW_table_cell: case KW_table_caption:
    case KW_table_column: case KW_table_column_group:
        return box->kind == BK_BLOCK;
    }
    return 0;
}

int inline_level( const BOX *box )
{
    if ( box->kind == BK_BLOCK || box->kind == BK_REPLACED ) {
        return box->display == KW_inline || box->display == KW_inline_block ||
               box->display == KW_inline_table || box->display == KW_inline_flex;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* text                                                                */
/* ------------------------------------------------------------------ */
static int folds( int white_space )
{
    return white_space == KW_normal || white_space == KW_nowrap || white_space == KW_pre_line;
}

/* a text box for "len" bytes as "style" sets them; none if nothing is
   left of them */
static void text_box( BUILD *bd, BOX *parent, NODE *node, const STYLE *style, const char *src, unsigned int len )
{
    const INHERIT *inh = style->inh;
    int            fold = folds( inh->white_space ), keep_lines = inh->white_space != KW_normal &&
                                                                  inh->white_space != KW_nowrap;
    int            change = inh->text_transform, word_start = 1, column = 0;
    unsigned int   at, used = 0, room = len + 1;
    char          *out;
    BOX           *box;

    if ( len == 0 ) {
        return;
    }
    if ( !fold ) {
        for ( at = 0; at < len; at++ ) {
            if ( src[at] == '\t' ) {
                room += 7;
            }
        }
    }
    out = (char *)arena_alloc( bd->lay->arena, room );
    for ( at = 0; at < len; at++ ) {
        uint8_t ch = (uint8_t)src[at];

        if ( IS_SPACE( ch ) ) {
            word_start = 1;
            if ( ch == '\n' && keep_lines ) {
                if ( fold && used > 0 && out[used - 1] == ' ' ) {
                    used--;     /* the space before a line's end is nothing */
                }
                out[used++] = '\n';
                bd->space = 1;
                column = 0;
            } else if ( fold ) {
                if ( !bd->space ) {
                    out[used++] = ' ';
                    bd->space = 1;
                }
            } else if ( ch == '\t' ) {
                do {
                    out[used++] = ' ';
                    column++;
                } while ( column % 8 != 0 );
            } else if ( ch != '\r' && ch != '\n' ) {
                out[used++] = ' ';
                column++;
            }
            continue;
        }
        if ( ch == 0xC2 && at + 1 < len && (uint8_t)src[at + 1] == 0xAD ) {
            at++;               /* a soft hyphen: words are not split */
            continue;
        }
        if ( change == KW_uppercase || (change == KW_capitalize && word_start) ) {
            ch = (uint8_t)ch_upper( ch );
        } else if ( change == KW_lowercase ) {
            ch = (uint8_t)ch_lower( ch );
        }
        word_start = 0;
        out[used++] = (char)ch;
        bd->space = 0;
        if ( (ch & 0xC0) != 0x80 ) {
            column++;
        }
    }
    if ( used == 0 ) {
        return;
    }
    box = box_new( bd->lay, BK_TEXT, KW_inline, node, style );
    box->u.text.chars = out;
    box->u.text.len = used;
    box_append( parent, box );
}

/* ------------------------------------------------------------------ */
/* a list item's marker                                                */
/* ------------------------------------------------------------------ */
static unsigned int put_number( char *out, unsigned int value )
{
    char         digits[12];
    unsigned int count = 0, used = 0;

    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while ( value != 0 );
    while ( count > 0 ) {
        out[used++] = digits[--count];
    }
    return used;
}

static unsigned int put_letters( char *out, unsigned int value, int first )
{
    char         letters[8];
    unsigned int count = 0, used = 0;

    if ( value == 0 ) {
        return put_number( out, 0 );
    }
    while ( value > 0 && count < 8 ) {
        value--;
        letters[count++] = (char)(first + value % 26);
        value /= 26;
    }
    while ( count > 0 ) {
        out[used++] = letters[--count];
    }
    return used;
}

static unsigned int put_roman( char *out, unsigned int value, int upper )
{
    static const uint16_t    amounts[13] = { 1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1 };
    static const char *const names[13] = { "m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i" };
    unsigned int             used = 0, index;
    const char              *name;

    if ( value == 0 || value > 3999 ) {
        return put_number( out, value );
    }
    for ( index = 0; index < 13; index++ ) {
        while ( value >= amounts[index] ) {
            for ( name = names[index]; *name != 0; name++ ) {
                out[used++] = (char)(upper ? ch_upper( (uint8_t)*name ) : *name);
            }
            value -= amounts[index];
        }
    }
    return used;
}

/* which item of its list an <li> is */
static unsigned int item_count( const NODE *node );

/* The same, remembering the item last asked about: its next neighbor
   is one more (or what it says itself), so that a list of thousands is
   not counted from the top for every item. */
static unsigned int item_number( BUILD *bd, const NODE *node )
{
    const NODE *walk;
    int         set;

    if ( bd->last_item != node ) {
        for ( walk = node->prev; walk != NULL && (walk->type != NODE_ELEMENT || walk->tag != A_li); walk = walk->prev ) {
        }
        set = node_attr_int( node, A_value, -1 );
        bd->last_number = bd->last_item != NULL && walk == bd->last_item && set < 0 ? bd->last_number + 1
                                                                                : item_count( node );
        bd->last_item = node;
    }
    return bd->last_number;
}

static unsigned int item_count( const NODE *node )
{
    const NODE  *before;
    unsigned int number = 1;
    int          set;

    if ( node->parent != NULL && node->parent->type == NODE_ELEMENT && node->parent->tag == A_ol ) {
        number = (unsigned int)node_attr_int( node->parent, A_start, 1 );
    }
    /* back to the nearest item that says its own number, counting */
    for ( before = node; before != NULL; before = before->prev ) {
        if ( before->type != NODE_ELEMENT || before->tag != A_li ) {
            continue;
        }
        set = node_attr_int( before, A_value, -1 );
        if ( set >= 0 ) {
            unsigned int after = 0;
            const NODE  *walk;

            for ( walk = before->next; walk != NULL && walk != node->next; walk = walk->next ) {
                if ( walk->type == NODE_ELEMENT && walk->tag == A_li ) {
                    after++;
                }
            }
            return (unsigned int)set + after;
        }
        if ( before != node ) {
            number++;
        }
    }
    return number;
}

static void marker_box( BUILD *bd, BOX *item, NODE *node )
{
    const INHERIT *inh = item->style->inh;
    char           text[24];
    unsigned int   used = 0;
    BOX           *box;

    if ( inh->list_marker != NULL ) {
        used = str_len( inh->list_marker );
        box = box_new( bd->lay, BK_MARKER, KW_inline, node, item->style );
        box->u.text.chars = inh->list_marker;
        box->u.text.len = used;
    } else {
        switch ( inh->list_style_type ) {
        case KW_none:
            return;
        case KW_decimal:
            used = put_number( text, item_number( bd, node ) );
            break;
        case KW_decimal_leading_zero:
            if ( item_number( bd, node ) < 10 ) {
                text[used++] = '0';
            }
            used += put_number( text + used, item_number( bd, node ) );
            break;
        case KW_lower_alpha: case KW_lower_latin:
            used = put_letters( text, item_number( bd, node ), 'a' );
            break;
        case KW_upper_alpha: case KW_upper_latin:
            used = put_letters( text, item_number( bd, node ), 'A' );
            break;
        case KW_lower_roman:
            used = put_roman( text, item_number( bd, node ), 0 );
            break;
        case KW_upper_roman:
            used = put_roman( text, item_number( bd, node ), 1 );
            break;
        default:
            break;              /* a shape: PAINT.C draws it */
        }
        box = box_new( bd->lay, BK_MARKER, KW_inline, node, item->style );
        if ( used > 0 ) {
            text[used++] = '.';
            box->u.text.chars = arena_str( bd->lay->arena, text, used );
            box->u.text.len = used;
        }
    }
    if ( inh->list_style_position != KW_inside ) {
        box->flags |= BF_OUTSIDE;
    } else {
        bd->space = 1;          /* the marker brings its own gap */
    }
    box_append( item, box );
}

/* ------------------------------------------------------------------ */
/* elements                                                            */
/* ------------------------------------------------------------------ */
static int replaced_tag( ATOM tag )
{
    switch ( tag ) {
    case A_img: case A_input: case A_select: case A_textarea: case A_svg: case A_iframe:
    case A_video: case A_canvas: case A_object: case A_embed:
        return 1;
    }
    return 0;
}

static int block_display( int display )
{
    switch ( display ) {
    case KW_inline: case KW_inline_block: case KW_inline_table: case KW_inline_flex: case KW_inline_grid:
    case KW_contents: case KW_none:
        return 0;
    }
    return 1;
}

/* is there a block in the lines an inline element would make? */
static int block_inside( const NODE *node, int depth )
{
    const NODE  *child;
    const STYLE *style;

    if ( depth > 12 ) {
        return 0;
    }
    for ( child = node->first; child != NULL; child = child->next ) {
        style = child->style;
        if ( child->type != NODE_ELEMENT || style == NULL || style->display == KW_none ||
             style->floats != KW_none || style->position == KW_absolute || style->position == KW_fixed ) {
            continue;
        }
        if ( block_display( style->display ) ) {
            return 1;
        }
        if ( (style->display == KW_inline || style->display == KW_contents) && !replaced_tag( child->tag ) &&
             block_inside( child, depth + 1 ) ) {
            return 1;
        }
    }
    return 0;
}

/* a box for a style: what kind it is, how it is laid out, its flags */
static BOX *styled_box( BUILD *bd, BOX *parent, NODE *node, const STYLE *style, int replaced )
{
    int display = style->display, kind = BK_BLOCK, flags = 0;
    BOX *box;

    switch ( display ) {
    case KW_grid:       display = KW_block; break;              /* a grid is laid out as blocks */
    case KW_inline_grid: display = KW_inline_block; break;
    case KW_flow_root:  display = KW_block; flags |= BF_BFC; break;
    }
    if ( style->position == KW_absolute || style->position == KW_fixed ) {
        flags |= BF_ABS | BF_BFC;
    } else if ( style->floats != KW_none ) {
        flags |= BF_FLOAT | BF_BFC;
    }
    if ( replaced ) {
        kind = BK_REPLACED;
        flags |= BF_BFC;
        if ( display != KW_block && !(flags & (BF_ABS | BF_FLOAT)) ) {
            display = KW_inline_block;
        } else {
            display = KW_block;
        }
    } else if ( display == KW_inline ) {
        if ( node != NULL && block_inside( node, 0 ) ) {
            display = KW_block;
        } else {
            kind = BK_INLINE;
        }
    }
    if ( kind == BK_BLOCK ) {
        if ( style->overflow_x != KW_visible ) {
            flags |= BF_CLIP | BF_BFC;
        }
        if ( display != KW_block && display != KW_list_item ) {
            flags |= BF_BFC;
        }
        if ( display == KW_table_cell || display == KW_table_caption || parent->display == KW_flex ||
             parent->display == KW_inline_flex || parent->parent == NULL ) {
            flags |= BF_BFC;
        }
    }
    box = box_new( bd->lay, kind, display, node, style );
    box->flags = (uint16_t)flags;
    return box;
}

/* what ::before or ::after adds */
static void pseudo_box( BUILD *bd, BOX *parent, NODE *node, const STYLE *style, int after )
{
    BUF     text;
    BOX    *box;
    OOMTRAP trap;
    int     outer_space = bd->space;

    if ( style == NULL || style->display == KW_none ) {
        return;
    }
    box = styled_box( bd, parent, NULL, style, 0 );
    box->node = node;
    box->flags |= (uint16_t)(BF_PSEUDO | (after ? BF_AFTER : 0));
    if ( box->kind == BK_BLOCK ) {
        bd->space = 1;
    }
    box_append( parent, box );
    buf_init( &text );
    style_content_text( node, style, &text );
    if ( text.len > 0 && !text.failed ) {
        /* the words are on the heap while their box is made in the
           arena: memory running out there must not leave them behind */
        if ( oom_enter( &trap ) ) {
            buf_free( &text );
            oom_raise();
        }
        text_box( bd, box, node, style, (const char *)text.data, text.len );
        oom_leave( &trap );
    }
    buf_free( &text );
    if ( text.failed ) {
        oom_raise();
    }
    if ( box->kind == BK_BLOCK ) {
        finish( bd, box );
        /* what is out of the line leaves the line as it was */
        bd->space = !in_flow( box ) ? outer_space : inline_level( box ) ? 0 : 1;
    }
}

static void build_children( BUILD *bd, BOX *box, NODE *node )
{
    NODE *child;

    if ( bd->depth >= DEPTH_MOST ) {
        return;
    }
    bd->depth++;
    pseudo_box( bd, box, node, node->before, 0 );
    for ( child = node->first; child != NULL; child = child->next ) {
        build_node( bd, box, child );
    }
    pseudo_box( bd, box, node, node->after, 1 );
    bd->depth--;
}

static void build_node( BUILD *bd, BOX *parent, NODE *node )
{
    const STYLE *style;
    BOX         *box;
    int          outer_space = bd->space;

    if ( node->type == NODE_TEXT ) {
        /* between the parts of a table, and between the items of a
           flex box, white space is nothing at all */
        if ( (node->flags & NF_BLANK) &&
             (parent->display == KW_table || parent->display == KW_inline_table ||
              parent->display == KW_table_row || parent->display == KW_table_row_group ||
              parent->display == KW_table_header_group || parent->display == KW_table_footer_group ||
              parent->display == KW_flex || parent->display == KW_inline_flex) && parent->kind == BK_BLOCK ) {
            return;
        }
        text_box( bd, parent, node, parent->style, node->text, node->len );
        return;
    }
    style = node->style;
    if ( node->type != NODE_ELEMENT || style == NULL || style->display == KW_none ) {
        return;
    }
    node->box = NULL;
    if ( node->tag == A_br ) {
        box = box_new( bd->lay, BK_BREAK, KW_inline, node, style );
        box_append( parent, box );
        node->box = box;
        bd->space = 1;
        return;
    }
    if ( node->tag == A_wbr ) {
        text_box( bd, parent, node, parent->style, "\xE2\x80\x8B", 3 );
        return;
    }
    if ( style->display == KW_contents && !replaced_tag( node->tag ) ) {
        build_children( bd, parent, node );
        return;
    }
    box = styled_box( bd, parent, node, style, replaced_tag( node->tag ) );
    node->box = box;
    box_append( parent, box );
    if ( box->kind == BK_REPLACED ) {
        if ( node->tag == A_img ) {
            box->u.obj.image = picture_for( bd->lay->owner, node, &box->u.obj.natural_w, &box->u.obj.natural_h );
        }
        bd->space = 0;
        return;
    }
    if ( box->kind == BK_INLINE ) {
        build_children( bd, box, node );
        return;
    }
    bd->space = 1;
    if ( box->display == KW_list_item ) {
        marker_box( bd, box, node );
    }
    build_children( bd, box, node );
    finish( bd, box );
    bd->space = !in_flow( box ) ? outer_space : inline_level( box ) ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* putting a box's children in order                                   */
/* ------------------------------------------------------------------ */
enum { RUN_NO, RUN_YES, RUN_EITHER };

/* every run of children that "loose" says yes to is moved into a box
   made for it; a child it calls "either" stays where it is, in the run
   or out of it.  -> whether any box was made. */
static int wrap_runs( BUILD *bd, BOX *box, int (*loose)( const BOX *child ), int display )
{
    BOX *child = box->first, *next, *wrapper = NULL;
    int  made = 0, answer;

    box->first = box->last = NULL;
    for ( ; child != NULL; child = next ) {
        next = child->next;
        answer = loose( child );
        if ( answer == RUN_YES && wrapper == NULL ) {
            wrapper = box_new( bd->lay, BK_BLOCK, display, NULL,
                               style_anonymous( bd->lay->arena, box->style, display ) );
            wrapper->flags = BF_ANON;
            if ( display == KW_table_cell || display == KW_table || box->display == KW_flex ||
                 box->display == KW_inline_flex ) {
                wrapper->flags |= BF_BFC;
            }
            box_append( box, wrapper );
            made = 1;
        } else if ( answer == RUN_NO ) {
            wrapper = NULL;
        }
        box_append( wrapper != NULL ? wrapper : box, child );
    }
    return made;
}

/* (what is positioned is no part of a table's grid: it stays where it
   is, and TABLE.C hands it on) */
static int loose_in_table( const BOX *child )
{
    if ( child->flags & BF_ABS ) {
        return RUN_EITHER;
    }
    return is_table_part( child ) && child->display != KW_table_cell ? RUN_NO : RUN_YES;
}

static int loose_in_group( const BOX *child )
{
    if ( child->flags & BF_ABS ) {
        return RUN_EITHER;
    }
    return child->kind == BK_BLOCK && child->display == KW_table_row ? RUN_NO : RUN_YES;
}

static int loose_in_row( const BOX *child )
{
    if ( child->flags & BF_ABS ) {
        return RUN_EITHER;
    }
    return child->kind == BK_BLOCK && child->display == KW_table_cell ? RUN_NO : RUN_YES;
}

static int loose_table_part( const BOX *child )
{
    return is_table_part( child ) && in_flow( child ) ? RUN_YES : RUN_NO;
}

static int loose_inline( const BOX *child )
{
    if ( !in_flow( child ) || (child->kind == BK_MARKER && (child->flags & BF_OUTSIDE)) ) {
        return RUN_EITHER;
    }
    return inline_level( child ) ? RUN_YES : RUN_NO;
}

/* the boxes wrap_runs made, each finished in its turn (one that was
   finished before comes to no harm: there is nothing left to do) */
static void finish_made( BUILD *bd, BOX *box )
{
    BOX *child;

    for ( child = box->first; child != NULL; child = child->next ) {
        if ( child->flags & BF_ANON ) {
            finish( bd, child );
        }
    }
}

static void finish( BUILD *bd, BOX *box )
{
    BOX *child;
    int  blocks = 0, inlines = 0;

    switch ( box->display ) {
    case KW_table: case KW_inline_table:
        if ( wrap_runs( bd, box, loose_in_table, KW_table_row ) ) {
            finish_made( bd, box );
        }
        return;
    case KW_table_row_group: case KW_table_header_group: case KW_table_footer_group:
        if ( wrap_runs( bd, box, loose_in_group, KW_table_row ) ) {
            finish_made( bd, box );
        }
        return;
    case KW_table_row:
        if ( wrap_runs( bd, box, loose_in_row, KW_table_cell ) ) {
            finish_made( bd, box );
        }
        return;
    case KW_table_column: case KW_table_column_group:
        return;
    }
    /* a part of a table with no table round it gets one */
    for ( child = box->first; child != NULL; child = child->next ) {
        if ( is_table_part( child ) && in_flow( child ) ) {
            if ( wrap_runs( bd, box, loose_table_part, KW_table ) ) {
                finish_made( bd, box );
            }
            break;
        }
    }
    for ( child = box->first; child != NULL; child = child->next ) {
        if ( loose_inline( child ) == RUN_YES ) {
            inlines++;
        } else if ( loose_inline( child ) == RUN_NO ) {
            blocks++;
        }
    }
    if ( box->display == KW_flex || box->display == KW_inline_flex ) {
        /* every item of a flex box is a block (STYLE.C saw to the
           elements): text between gets one */
        for ( child = box->first; child != NULL; child = child->next ) {
            if ( child->kind == BK_REPLACED && in_flow( child ) ) {
                child->display = KW_block;
            }
        }
        if ( inlines > 0 && wrap_runs( bd, box, loose_inline, KW_block ) ) {
            finish_made( bd, box );
        }
        return;
    }
    if ( inlines > 0 && blocks == 0 ) {
        box->flags |= BF_INLINES;
    } else if ( inlines > 0 ) {
        if ( wrap_runs( bd, box, loose_inline, KW_block ) ) {
            finish_made( bd, box );
        }
    }
}

BOX *boxtree_build( LAYOUT *lay )
{
    BUILD  bd;
    NODE  *html = lay->doc->html;
    BOX   *root, holder;

    if ( html == NULL || html->style == NULL || html->style->display == KW_none ) {
        return NULL;
    }
    mem_set( &bd, 0, sizeof( bd ) );
    bd.lay = lay;
    bd.space = 1;
    mem_set( &holder, 0, sizeof( holder ) );
    holder.kind = BK_BLOCK;
    holder.display = KW_block;
    holder.style = html->style;
    build_node( &bd, &holder, html );
    root = holder.first;
    if ( root != NULL ) {
        root->parent = NULL;
        root->next = NULL;
        root->flags |= BF_BFC;
        root->flags &= (uint16_t)~(BF_FLOAT | BF_ABS);
    }
    return root;
}
