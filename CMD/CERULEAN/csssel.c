/*
 * CSSSEL.C - which rules of a sheet are an element's: selectors tried
 * against the tree, and the conditions of "@media" against the screen
 * (CSS.H).
 *
 * A SELECTOR IS TRIED FROM ITS RIGHT END, the element it styles, and
 * leftward up the tree: most rules are refused at once, by the subject
 * itself.
 *
 * NO PAGE CAN MAKE THIS RUN AWAY.  "a b c d e" against a deep tree has
 * more ways to be tried than there is time for, so a try is given so
 * many steps and then it is a miss (STEPS_MAX), and a run of plain
 * descendants is not tried twice over: if the nearest ancestor that
 * fits leaves the rest unmet, no farther one does better.
 *
 * A LONG RUN OF SIBLINGS IS WALKED ONCE, NOT ONCE FOR EACH OF THEM.
 * ":nth-of-type", ":nth-last-child", ":nth-child( n of s )" and "a ~ b"
 * ask of an element what stands before it, or after; answered alone
 * that is a walk along its siblings for each of them, and a list of
 * ten thousand items took a hundred million steps a rule.  The styles
 * are worked out in the order of the page, so the element asked about
 * is nearly always the next of its kind after the one asked about
 * last: what was found for that one is kept (SEEN), and the walk back
 * from the new one stops when it meets it.  What is kept is only a
 * short cut - lost, the whole walk is made as before - and it is
 * forgotten before every pass over a page (selector_forget), since the
 * page before may have had other elements at the same addresses.
 */
#include "css.h"

#define STEPS_MAX       20000
#define COUNT_MAX       2000000UL       /* siblings walked for one count: the walk is made once a run */
#define SEEN_MAX        64

/* what was found for an element, for the next of its siblings to go on
   from */
typedef struct {
    const void *key;            /* the test or the compound that asked */
    const NODE *node;           /* the element it asked about */
    ATOM        tag;            /* ...whose name it was, when the count is of a name */
    int         value;          /* the count, or whether a sibling before it fits */
} SEEN;

static unsigned int steps_left;
static SEEN         seen[SEEN_MAX];

static SEEN *seen_slot( const void *key, ATOM tag )
{
    unsigned long mix = (unsigned long)key;

    return &seen[( ( mix >> 2 ) ^ ( mix >> 9 ) ^ ( (unsigned long)tag * 31 ) ) % SEEN_MAX];
}

void selector_forget( void )
{
    mem_set( seen, 0, sizeof( seen ) );
}

static int matches( const SELECTOR *selector, const NODE *node, const MATCHCTX *ctx );

static const NODE *parent_element( const NODE *node )
{
    const NODE *parent = node->parent;

    return parent != NULL && parent->type == NODE_ELEMENT ? parent : NULL;
}

static const NODE *prev_element( const NODE *node )
{
    for ( node = node->prev; node != NULL && node->type != NODE_ELEMENT; node = node->prev ) {
    }
    return node;
}

static const NODE *next_element( const NODE *node )
{
    for ( node = node->next; node != NULL && node->type != NODE_ELEMENT; node = node->next ) {
    }
    return node;
}

static int any_matches( const SELECTOR *list, const NODE *node, const MATCHCTX *ctx )
{
    for ( ; list != NULL; list = list->next ) {
        if ( list->pseudo == PE_NONE && matches( list, node, ctx ) ) {
            return 1;
        }
    }
    return 0;
}

/* is the <details> open, as the page wrote it or as the user left it? */
static int is_open( const NODE *node )
{
    if ( node->flags & NF_OPEN ) {
        return (node->flags & NF_OPENED) != 0;
    }
    return node_has_attr( node, A_open );
}

static int same_text( const char *lhs, const char *rhs, unsigned int len, int nocase )
{
    return nocase ? str_nicmp( lhs, rhs, len ) == 0 : mem_cmp( lhs, rhs, len ) == 0;
}

static int attr_matches( const SIMPLE *test, const NODE *node )
{
    const char  *have, *want = test->arg.value;
    unsigned int have_len, want_len, at;
    int          nocase = (test->op & AO_NOCASE) != 0;

    if ( test->name == A_open && (node->flags & NF_OPEN) ) {
        return (test->op & ~AO_NOCASE) == AO_HAS && is_open( node );
    }
    have = node_attr( node, test->name );
    if ( have == NULL ) {
        return 0;
    }
    if ( want == NULL ) {
        return 1;
    }
    have_len = str_len( have );
    want_len = str_len( want );
    switch ( test->op & ~AO_NOCASE ) {
    case AO_HAS:
        return 1;
    case AO_EQ:
        return have_len == want_len && same_text( have, want, want_len, nocase );
    case AO_DASH:
        return have_len >= want_len && same_text( have, want, want_len, nocase ) &&
               (have_len == want_len || have[want_len] == '-');
    case AO_BEGINS:
        return want_len > 0 && have_len >= want_len && same_text( have, want, want_len, nocase );
    case AO_ENDS:
        return want_len > 0 && have_len >= want_len &&
               same_text( have + have_len - want_len, want, want_len, nocase );
    case AO_CONTAINS:
        if ( want_len == 0 ) {
            return 0;
        }
        for ( at = 0; at + want_len <= have_len; at++ ) {
            if ( same_text( have + at, want, want_len, nocase ) ) {
                return 1;
            }
        }
        return 0;
    case AO_WORD:
        if ( want_len == 0 ) {
            return 0;
        }
        for ( at = 0; at < have_len; ) {
            unsigned int start;

            while ( at < have_len && IS_SPACE( have[at] ) ) {
                at++;
            }
            start = at;
            while ( at < have_len && !IS_SPACE( have[at] ) ) {
                at++;
            }
            if ( at - start == want_len && same_text( have + start, want, want_len, nocase ) ) {
                return 1;
            }
        }
        return 0;
    default:
        return 0;
    }
}

/* which of its kind the element is, counted from the front or the
   back: among all its parent's children, those of its own name, or
   those the list fits */
static int nth_counts( const SIMPLE *test, const NODE *node, const NODE *other, int of_type, const MATCHCTX *ctx )
{
    return of_type ? other->tag == node->tag : test->arg.sub == NULL || any_matches( test->arg.sub, other, ctx );
}

/* 0 when the run of siblings is longer than anything is counted in */
static int nth_index( const SIMPLE *test, const NODE *node, const MATCHCTX *ctx )
{
    int           from_end = test->op == NK_LAST_CHILD || test->op == NK_LAST_OF_TYPE;
    int           of_type = test->op == NK_OF_TYPE || test->op == NK_LAST_OF_TYPE;
    int           index = 1;
    unsigned long walked = 0;
    const NODE   *other;
    SEEN         *slot;

    if ( test->op == NK_CHILD && test->arg.sub == NULL ) {
        return node->index;
    }
    slot = seen_slot( test, of_type ? node->tag : 0 );
    /* back to the sibling counted last, if there is one: it counts
       itself and all before it (or, from the end, itself and all after
       it), so only those between are looked at */
    for ( other = prev_element( node ); other != NULL; other = prev_element( other ) ) {
        if ( slot->key == test && slot->node == other && slot->tag == ( of_type ? node->tag : 0 ) ) {
            index = from_end ? slot->value - index : slot->value + index;
            break;
        }
        if ( ++walked > COUNT_MAX ) {
            return 0;
        }
        if ( nth_counts( test, node, other, of_type, ctx ) ) {
            index++;
        }
    }
    if ( other == NULL && from_end ) {
        /* nothing to go on from: the whole count, forward */
        index = 1;
        for ( other = next_element( node ); other != NULL; other = next_element( other ) ) {
            if ( ++walked > COUNT_MAX ) {
                return 0;
            }
            if ( nth_counts( test, node, other, of_type, ctx ) ) {
                index++;
            }
        }
    }
    if ( index < 1 ) {
        return 0;               /* what was kept was not of this run after all */
    }
    slot->key = test;
    slot->node = node;
    slot->tag = of_type ? node->tag : 0;
    slot->value = index;
    return index;
}

static int is_form_control( const NODE *node )
{
    return node->tag == A_input || node->tag == A_button || node->tag == A_select ||
           node->tag == A_textarea || node->tag == A_option || node->tag == A_optgroup ||
           node->tag == A_fieldset;
}

static int is_disabled( const NODE *node )
{
    const NODE *up;

    if ( !is_form_control( node ) ) {
        return 0;
    }
    if ( node_has_attr( node, A_disabled ) ) {
        return 1;
    }
    for ( up = parent_element( node ); up != NULL; up = parent_element( up ) ) {
        if ( (up->tag == A_fieldset || up->tag == A_optgroup) && node_has_attr( up, A_disabled ) ) {
            return 1;
        }
    }
    return 0;
}

static int is_link( const NODE *node )
{
    return (node->tag == A_a || node->tag == A_area) && node_has_attr( node, A_href );
}

static int pseudo_matches( int which, const NODE *node, const MATCHCTX *ctx )
{
    const NODE *other;
    const char *type;

    switch ( which ) {
    case PC_ROOT:
        return node->parent != NULL && node->parent->type == NODE_DOCUMENT;
    case PC_EMPTY:
        for ( other = node->first; other != NULL; other = other->next ) {
            if ( other->type == NODE_ELEMENT || (other->type == NODE_TEXT && other->len > 0) ) {
                return 0;
            }
        }
        return 1;
    case PC_FIRST_CHILD:
        return node->index == 1;
    case PC_LAST_CHILD:
        return next_element( node ) == NULL;
    case PC_ONLY_CHILD:
        return node->index == 1 && next_element( node ) == NULL;
    case PC_FIRST_OF_TYPE:
    case PC_LAST_OF_TYPE:
    case PC_ONLY_OF_TYPE:
        if ( which != PC_LAST_OF_TYPE ) {
            for ( other = prev_element( node ); other != NULL; other = prev_element( other ) ) {
                if ( other->tag == node->tag ) {
                    return 0;
                }
            }
        }
        if ( which != PC_FIRST_OF_TYPE ) {
            for ( other = next_element( node ); other != NULL; other = next_element( other ) ) {
                if ( other->tag == node->tag ) {
                    return 0;
                }
            }
        }
        return 1;
    case PC_LINK:
        return is_link( node ) && !(node->flags & NF_VISITED);
    case PC_VISITED:
        return is_link( node ) && (node->flags & NF_VISITED);
    case PC_ANY_LINK:
        return is_link( node );
    case PC_HOVER:
        return (node->flags & NF_HOVER) != 0;
    case PC_FOCUS:
        return (node->flags & NF_FOCUS) != 0 || (ctx != NULL && ctx->focus == node);
    case PC_FOCUS_WITHIN:
        for ( other = ctx != NULL ? ctx->focus : NULL; other != NULL; other = other->parent ) {
            if ( other == node ) {
                return 1;
            }
        }
        return 0;
    case PC_TARGET:
        return ctx != NULL && ctx->target != NULL && node->id != 0 &&
               str_cmp( atom_text( node->id ), ctx->target ) == 0;
    case PC_CHECKED:
        if ( node->tag == A_option ) {
            return node_has_attr( node, A_selected );
        }
        if ( node->tag != A_input ) {
            return 0;
        }
        type = node_attr( node, A_type );
        if ( type == NULL || (!str_ieq( type, "checkbox" ) && !str_ieq( type, "radio" )) ) {
            return 0;
        }
        return (node->flags & NF_CHECK_SET) ? (node->flags & NF_CHECKED) != 0
                                            : node_has_attr( node, A_checked );
    case PC_DISABLED:
        return is_disabled( node );
    case PC_ENABLED:
        return is_form_control( node ) && !is_disabled( node );
    case PC_PLACEHOLDER_SHOWN:
        if ( (node->tag != A_input && node->tag != A_textarea) || !node_has_attr( node, A_placeholder ) ) {
            return 0;
        }
        type = node_attr( node, A_value );
        return node->control == NULL && (type == NULL || type[0] == 0);
    case PC_ALWAYS:
        return 1;
    default:                    /* PC_ACTIVE: no button is held down over a page that is being styled */
        return 0;
    }
}

/* does the element pass every test of the compound? */
static int compound_matches( const COMPOUND *compound, const NODE *node, const MATCHCTX *ctx )
{
    const SIMPLE *test;

    if ( steps_left == 0 ) {
        return 0;
    }
    steps_left--;
    for ( test = compound->tests; test != NULL; test = test->next ) {
        switch ( test->kind ) {
        case ST_TAG:
            if ( node->tag != test->name ) {
                return 0;
            }
            break;
        case ST_ID:
            if ( node->id != test->name ) {
                return 0;
            }
            break;
        case ST_CLASS:
            if ( !node_has_class( node, test->name ) ) {
                return 0;
            }
            break;
        case ST_ATTR:
            if ( !attr_matches( test, node ) ) {
                return 0;
            }
            break;
        case ST_NOT:
            if ( any_matches( test->arg.sub, node, ctx ) ) {
                return 0;
            }
            break;
        case ST_IS:
            if ( !any_matches( test->arg.sub, node, ctx ) ) {
                return 0;
            }
            break;
        case ST_NTH: {
            int index, rest;

            if ( test->arg.sub != NULL && !any_matches( test->arg.sub, node, ctx ) ) {
                return 0;
            }
            index = nth_index( test, node, ctx );
            rest = index - test->nth_b;
            if ( index == 0 ) {
                return 0;
            }
            if ( test->nth_a == 0 ? rest != 0 : (rest % test->nth_a != 0 || rest / test->nth_a < 0) ) {
                return 0;
            }
            break;
        }
        default:
            if ( !pseudo_matches( test->op, node, ctx ) ) {
                return 0;
            }
            break;
        }
    }
    return 1;
}

/* "compound" fits "node": does what stands to its left fit what is
   around the node? */
static int left_matches( const COMPOUND *compound, const NODE *node, const MATCHCTX *ctx )
{
    const COMPOUND *left = compound->left;
    const NODE     *other;

    if ( left == NULL ) {
        return 1;
    }
    switch ( compound->combinator ) {
    case CB_CHILD:
        other = parent_element( node );
        return other != NULL && compound_matches( left, other, ctx ) && left_matches( left, other, ctx );
    case CB_ADJACENT:
        other = prev_element( node );
        return other != NULL && compound_matches( left, other, ctx ) && left_matches( left, other, ctx );
    case CB_DESCENDANT:
        for ( other = parent_element( node ); other != NULL; other = parent_element( other ) ) {
            if ( !compound_matches( left, other, ctx ) ) {
                continue;
            }
            if ( left_matches( left, other, ctx ) ) {
                return 1;
            }
            /* what is left of here asks only for ancestors, and a
               farther one has fewer of those, not more */
            if ( left->left == NULL || left->combinator == CB_DESCENDANT ) {
                return 0;
            }
        }
        return 0;
    case CB_SIBLING: {
        /* whether a sibling in front fits is asked of each sibling in
           turn: what the one asked last was told holds for all before
           it, and only those from it to here are tried */
        SEEN *slot = seen_slot( compound, 0 );
        int   found = 0;

        for ( other = prev_element( node ); other != NULL && !found; other = prev_element( other ) ) {
            if ( compound_matches( left, other, ctx ) && left_matches( left, other, ctx ) ) {
                found = 1;
            } else if ( slot->key == compound && slot->node == other ) {
                found = slot->value;
                break;
            }
        }
        if ( steps_left > 0 ) {
            /* a try that ran out of steps has found nothing out */
            slot->key = compound;
            slot->node = node;
            slot->tag = 0;
            slot->value = found;
        }
        return found;
    }
    default:
        return 0;
    }
}

static int matches( const SELECTOR *selector, const NODE *node, const MATCHCTX *ctx )
{
    return compound_matches( selector->subject, node, ctx ) && left_matches( selector->subject, node, ctx );
}

int selector_matches( const SELECTOR *selector, const NODE *node, const MATCHCTX *ctx )
{
    if ( node->type != NODE_ELEMENT ) {
        return 0;
    }
    selector_forget();          /* asked of any tree at any time */
    steps_left = STEPS_MAX;
    return matches( selector, node, ctx );
}

/* ------------------------------------------------------------------ */
/* media                                                               */
/* ------------------------------------------------------------------ */
static int feature_holds( const MFEATURE *feature, int width, int height )
{
    FIX wide = FIX_INT( MIN( width, 32767 ) ), high = FIX_INT( MIN( height, 32767 ) );
    FIX shape = height > 0 ? muldiv( width, FIX_ONE, height ) : 0;

    switch ( feature->kind ) {
    case MF_MIN_WIDTH:  return wide >= feature->value;
    case MF_MAX_WIDTH:  return wide <= feature->value;
    case MF_WIDTH:      return wide == feature->value;
    case MF_MIN_HEIGHT: return high >= feature->value;
    case MF_MAX_HEIGHT: return high <= feature->value;
    case MF_HEIGHT:     return high == feature->value;
    case MF_MIN_ASPECT: return shape >= feature->value;
    case MF_MAX_ASPECT: return shape <= feature->value;
    case MF_ASPECT:     return shape == feature->value;
    case MF_TRUE:       return 1;
    default:            return 0;
    }
}

static int queries_hold( const MEDIA *media, int width, int height )
{
    const MQUERY   *query;
    const MFEATURE *feature;

    if ( media->queries == NULL ) {
        return 1;
    }
    for ( query = media->queries; query != NULL; query = query->next ) {
        int holds = 1;

        if ( query->never ) {
            continue;
        }
        for ( feature = query->features; feature != NULL && holds; feature = feature->next ) {
            holds = feature_holds( feature, width, height );
        }
        if ( query->negate ? !holds : holds ) {
            return 1;
        }
    }
    return 0;
}

int media_holds( MEDIA *media, int width, int height )
{
    for ( ; media != NULL; media = media->outer ) {
        if ( media->width_seen != width || media->height_seen != height ) {
            media->answer = (int8_t)queries_hold( media, width, height );
            media->width_seen = (int16_t)width;
            media->height_seen = (int16_t)height;
        }
        if ( !media->answer ) {
            return 0;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* a sheet's rules for an element                                      */
/* ------------------------------------------------------------------ */
typedef struct {
    const NODE     *node;
    const MATCHCTX *ctx;
    int             pseudo, width, height;
    const RULE    **found;
    unsigned int    max, count;
} SCAN;

/* the rules of one chain that are filed under "key" */
static void scan_chain( SCAN *scan, RULE *rule, ATOM key )
{
    for ( ; rule != NULL; rule = rule->next ) {
        if ( rule->key != key ) {
            continue;
        }
        if ( scan->pseudo != PE_ANY && rule->selector->pseudo != scan->pseudo ) {
            continue;
        }
        if ( rule->media != NULL && !media_holds( rule->media, scan->width, scan->height ) ) {
            continue;
        }
        steps_left = STEPS_MAX;
        if ( !matches( rule->selector, scan->node, scan->ctx ) ) {
            continue;
        }
        if ( scan->count < scan->max ) {
            scan->found[scan->count++] = rule;
        }
    }
}

unsigned int sheet_match( SHEET *sheet, const NODE *node, int pseudo, const MATCHCTX *ctx,
                          int width, int height, const RULE **found, unsigned int max )
{
    SCAN         scan;
    unsigned int index, earlier;

    if ( node->type != NODE_ELEMENT ) {
        return 0;
    }
    scan.node = node;
    scan.ctx = ctx;
    scan.pseudo = pseudo;
    scan.width = width;
    scan.height = height;
    scan.found = found;
    scan.max = max;
    scan.count = 0;

    if ( node->id != 0 ) {
        scan_chain( &scan, sheet->by_id[node->id & (SHEET_HASH - 1)], node->id );
    }
    for ( index = 0; index < node->nclasses; index++ ) {
        ATOM name = node->classes[index];

        /* class="a b a": a rule is found once */
        for ( earlier = 0; earlier < index && node->classes[earlier] != name; earlier++ ) {
        }
        if ( earlier == index ) {
            scan_chain( &scan, sheet->by_class[name & (SHEET_HASH - 1)], name );
        }
    }
    for ( index = 0; index < node->nattrs; index++ ) {
        ATOM name = node->attrs[index].name;

        for ( earlier = 0; earlier < index && node->attrs[earlier].name != name; earlier++ ) {
        }
        if ( earlier == index ) {
            scan_chain( &scan, sheet->by_attr[name & (SHEET_HASH - 1)], name );
        }
    }
    if ( (node->flags & NF_OPEN) && !node_has_attr( node, A_open ) ) {
        /* opened by the user: "[open]" rules are its own now */
        scan_chain( &scan, sheet->by_attr[A_open & (SHEET_HASH - 1)], A_open );
    }
    scan_chain( &scan, sheet->by_tag[node->tag & (SHEET_HASH - 1)], node->tag );
    scan_chain( &scan, sheet->any, 0 );
    return scan.count;
}
