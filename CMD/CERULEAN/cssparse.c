/*
 * CSSPARSE.C - a style sheet's text into a SHEET (CSS.H): the rules,
 * their selectors, and the conditions they stand under.  What a
 * declaration's value means is CSSPROP.C's.
 *
 * WHAT IS NOT UNDERSTOOD IS LEFT OUT, and by the book's rules, because
 * sheets lean on those:
 *
 *   - a selector list with ONE selector in it that is not understood
 *     makes no rule at all.  "_:-ms-fullscreen, :root .menu { ... }" is
 *     how a sheet speaks to one old browser only, and it must not be
 *     heard here;
 *   - an at-rule that is not known is stepped over, block and all;
 *   - "@supports" is answered by trying the declaration on CSSPROP.C.
 *
 * NOTHING HERE KEEPS A POINTER INTO THE TEXT: the sheet outlives it.
 */
#include "css.h"
#include "cssint.h"

#define DEPTH_MAX       16      /* @media in @media, :not() in :is() */
#define COMPOUND_MAX    24      /* "a b c d ..." */
#define IDENT_MAX       256
#define DECL_ROOM       24      /* what one declaration can come to: "border" is twelve */
#define INLINE_MAX      96      /* declarations in one style="" */
#define MEMO_MAX        64

/* ------------------------------------------------------------------ */
/* names                                                               */
/* ------------------------------------------------------------------ */
static int ident_start( const char *pos, const char *end )
{
    if ( pos >= end ) {
        return 0;
    }
    if ( *pos == '-' ) {
        pos++;
        if ( pos >= end ) {
            return 0;
        }
        if ( *pos == '-' ) {
            return 1;
        }
    }
    return IS_ALPHA( *pos ) || *pos == '_' || (*pos & 0x80) || *pos == '\\';
}

/* A name at *at with its escapes done, into "out" (IDENT_MAX bytes):
   its length, and *at past it.  -1 when there is no name there or it is
   too long. */
static int read_ident( const char **at, const char *end, char *out )
{
    const char *pos = *at;
    int         len = 0;

    if ( !ident_start( pos, end ) ) {
        return -1;
    }
    while ( pos < end && css_name_char( *pos ) ) {
        if ( len > IDENT_MAX - 6 ) {
            return -1;
        }
        if ( *pos != '\\' ) {
            out[len++] = *pos++;
            continue;
        }
        pos++;
        if ( pos >= end || *pos == '\n' ) {
            return -1;
        }
        if ( hex_val( *pos ) >= 0 ) {
            uint32_t code = 0;
            int      digits = 0;

            while ( pos < end && digits < 6 && hex_val( *pos ) >= 0 ) {
                code = code * 16 + (uint32_t)hex_val( *pos );
                pos++;
                digits++;
            }
            if ( pos < end && IS_SPACE( *pos ) ) {
                pos++;
            }
            if ( code == 0 || code > 0x10FFFFUL ) {
                code = 0xFFFD;
            }
            len += utf8_put( out + len, code );
        } else {
            out[len++] = *pos++;
        }
    }
    out[len] = 0;
    *at = pos;
    return len;
}

static void lower_ascii( char *text )
{
    for ( ; *text != 0; text++ ) {
        *text = (char)ch_lower( (uint8_t)*text );
    }
}

/* ------------------------------------------------------------------ */
/* selectors                                                           */
/* ------------------------------------------------------------------ */
typedef struct {
    ARENA *arena;
    int    depth;
} SELP;

/* one compound as it is put together, and the weight of the whole
   selector so far */
typedef struct {
    SIMPLE      *first, **link;
    unsigned int ids, classes, tags;
    int          pseudo;
} CBUILD;

#ifdef CER_HOST
void (*css_dropped)( const char *text, unsigned int len );     /* the host's look at what was refused */
#endif

static int saw_hover;           /* a selector read since sheet_parse began waits for :hover */

static SELECTOR *parse_list( SELP *sp, const char *pos, const char *end, int forgiving );

static SIMPLE *add_test( SELP *sp, CBUILD *cb, int kind, int op, ATOM name )
{
    SIMPLE *test = (SIMPLE *)arena_alloc( sp->arena, sizeof( SIMPLE ) );

    test->kind = (uint8_t)kind;
    test->op = (uint8_t)op;
    test->name = name;
    *cb->link = test;
    cb->link = &test->next;
    return test;
}

/* the heaviest selector of a list weighs for the list */
static void add_weight( CBUILD *cb, const SELECTOR *list )
{
    uint32_t most = 0;

    for ( ; list != NULL; list = list->next ) {
        if ( list->specificity > most ) {
            most = list->specificity;
        }
    }
    cb->ids += most >> 16;
    cb->classes += (most >> 8) & 0xFF;
    cb->tags += most & 0xFF;
}

/* "2n+1", "odd", "-n + 3", "4" -> 1, a and b, and *rest past it */
static int parse_nth( const char *pos, const char *end, int *nth_a, int *nth_b, const char **rest )
{
    int sign = 1, number = 0, digits = 0;

    pos = css_skip( pos, end );
    if ( end - pos >= 3 && str_nicmp( pos, "odd", 3 ) == 0 && (pos + 3 == end || !css_name_char( pos[3] )) ) {
        *nth_a = 2;
        *nth_b = 1;
        *rest = pos + 3;
        return 1;
    }
    if ( end - pos >= 4 && str_nicmp( pos, "even", 4 ) == 0 && (pos + 4 == end || !css_name_char( pos[4] )) ) {
        *nth_a = 2;
        *nth_b = 0;
        *rest = pos + 4;
        return 1;
    }
    if ( pos < end && (*pos == '+' || *pos == '-') ) {
        sign = *pos == '-' ? -1 : 1;
        pos++;
    }
    while ( pos < end && IS_DIGIT( *pos ) ) {
        if ( number < 3000 ) {
            number = number * 10 + (*pos - '0');
        }
        pos++;
        digits++;
    }
    if ( pos < end && (*pos == 'n' || *pos == 'N') ) {
        *nth_a = sign * (digits > 0 ? number : 1);
        *nth_b = 0;
        pos++;
        *rest = pos;
        pos = css_skip( pos, end );
        if ( pos < end && (*pos == '+' || *pos == '-') ) {
            sign = *pos == '-' ? -1 : 1;
            pos = css_skip( pos + 1, end );
            number = 0;
            digits = 0;
            while ( pos < end && IS_DIGIT( *pos ) ) {
                if ( number < 3000 ) {
                    number = number * 10 + (*pos - '0');
                }
                pos++;
                digits++;
            }
            if ( digits == 0 ) {
                return 0;
            }
            *nth_b = sign * number;
            *rest = pos;
        }
        return 1;
    }
    if ( digits == 0 ) {
        return 0;
    }
    *nth_a = 0;
    *nth_b = sign * number;
    *rest = pos;
    return 1;
}

typedef struct {
    const char *name;
    uint8_t     op;
} PSEUDO;

static const PSEUDO pseudo_classes[] = {
    { "root", PC_ROOT }, { "scope", PC_ROOT }, { "empty", PC_EMPTY },
    { "first-child", PC_FIRST_CHILD }, { "last-child", PC_LAST_CHILD }, { "only-child", PC_ONLY_CHILD },
    { "first-of-type", PC_FIRST_OF_TYPE }, { "last-of-type", PC_LAST_OF_TYPE },
    { "only-of-type", PC_ONLY_OF_TYPE },
    { "link", PC_LINK }, { "visited", PC_VISITED }, { "any-link", PC_ANY_LINK },
    { "-webkit-any-link", PC_ANY_LINK },
    { "hover", PC_HOVER }, { "active", PC_ACTIVE }, { "focus", PC_FOCUS }, { "focus-visible", PC_FOCUS },
    { "focus-within", PC_FOCUS_WITHIN }, { "target", PC_TARGET }, { "checked", PC_CHECKED },
    { "disabled", PC_DISABLED }, { "enabled", PC_ENABLED }, { "placeholder-shown", PC_PLACEHOLDER_SHOWN },
    /* known, and never so here */
    { "invalid", PC_NEVER }, { "user-invalid", PC_NEVER }, { "user-valid", PC_NEVER },
    { "indeterminate", PC_NEVER }, { "fullscreen", PC_NEVER }, { "out-of-range", PC_NEVER },
    { "default", PC_NEVER }, { "modal", PC_NEVER }, { "popover-open", PC_NEVER },
    { "autofill", PC_NEVER }, { "-webkit-autofill", PC_NEVER }, { "read-write", PC_NEVER },
    { "target-within", PC_NEVER }, { "playing", PC_NEVER }, { "paused", PC_NEVER },
    { "picture-in-picture", PC_NEVER }, { "host", PC_NEVER }, { "blank", PC_NEVER },
    { "current", PC_NEVER }, { "past", PC_NEVER }, { "future", PC_NEVER },
    /* known, and always so */
    { "valid", PC_ALWAYS }, { "in-range", PC_ALWAYS }, { "defined", PC_ALWAYS },
    { "optional", PC_ALWAYS }, { "read-only", PC_ALWAYS }
};

/* the pseudo-elements that are known and not drawn */
static const char *const pseudo_elements[] = {
    "first-line", "first-letter", "selection", "placeholder", "marker", "backdrop",
    "file-selector-button", "cue", "target-text", "spelling-error", "grammar-error",
    "part", "slotted", "highlight", "view-transition", "details-content"
};

/* ":hover", "::before", ":not( x )" at *at -> 1, and *at past it */
static int parse_pseudo( SELP *sp, const char **at, const char *end, CBUILD *cb )
{
    const char  *pos = *at + 1, *args = NULL, *args_end = NULL;
    char         name[IDENT_MAX];
    int          element = 0, len;
    unsigned int index;
    SIMPLE      *test;
    SELECTOR    *sub;

    if ( pos < end && *pos == ':' ) {
        element = 1;
        pos++;
    }
    len = read_ident( &pos, end, name );
    if ( len < 0 ) {
        return 0;
    }
    lower_ascii( name );
    if ( pos < end && *pos == '(' ) {
        args = pos + 1;
        args_end = css_find( args, end, ")" );
        if ( args_end >= end ) {
            return 0;
        }
        pos = args_end + 1;
    }
    *at = pos;

    /* the four that were written with one colon before there were two */
    if ( !element && args == NULL &&
         (str_cmp( name, "before" ) == 0 || str_cmp( name, "after" ) == 0 ||
          str_cmp( name, "first-line" ) == 0 || str_cmp( name, "first-letter" ) == 0) ) {
        element = 1;
    }
    if ( element ) {
        if ( cb->pseudo != PE_NONE ) {
            return 0;
        }
        cb->tags++;
        if ( str_cmp( name, "before" ) == 0 && args == NULL ) {
            cb->pseudo = PE_BEFORE;
            return 1;
        }
        if ( str_cmp( name, "after" ) == 0 && args == NULL ) {
            cb->pseudo = PE_AFTER;
            return 1;
        }
        cb->pseudo = PE_NEVER;
        if ( str_nicmp( name, "-webkit-", 8 ) == 0 ) {
            return 1;           /* every browser takes any of these without complaint */
        }
        for ( index = 0; index < sizeof( pseudo_elements ) / sizeof( pseudo_elements[0] ); index++ ) {
            if ( str_cmp( name, pseudo_elements[index] ) == 0 ) {
                return 1;
            }
        }
        return 0;
    }
    if ( cb->pseudo != PE_NONE ) {
        cb->pseudo = PE_NEVER;  /* "::before:hover": nothing hovers over what is not in the tree */
    }
    cb->classes++;

    if ( args == NULL ) {
        /* two that are attributes by another name */
        if ( str_cmp( name, "required" ) == 0 ) {
            add_test( sp, cb, ST_ATTR, AO_HAS, A_required );
            return 1;
        }
        if ( str_cmp( name, "open" ) == 0 ) {
            add_test( sp, cb, ST_ATTR, AO_HAS, A_open );
            return 1;
        }
        for ( index = 0; index < sizeof( pseudo_classes ) / sizeof( pseudo_classes[0] ); index++ ) {
            if ( str_cmp( name, pseudo_classes[index].name ) == 0 ) {
                add_test( sp, cb, ST_PSEUDO, pseudo_classes[index].op, 0 );
                if ( pseudo_classes[index].op == PC_HOVER ) {
                    saw_hover = 1;
                }
                return 1;
            }
        }
        return 0;
    }

    if ( sp->depth >= DEPTH_MAX ) {
        return 0;
    }
    if ( str_cmp( name, "not" ) == 0 ) {
        sp->depth++;
        sub = parse_list( sp, args, args_end, 0 );
        sp->depth--;
        if ( sub == NULL ) {
            return 0;
        }
        add_test( sp, cb, ST_NOT, 0, 0 )->arg.sub = sub;
        cb->classes--;
        add_weight( cb, sub );
        return 1;
    }
    if ( str_cmp( name, "is" ) == 0 || str_cmp( name, "where" ) == 0 || str_cmp( name, "matches" ) == 0 ||
         str_cmp( name, "-webkit-any" ) == 0 ) {
        /* one that is not understood is left out of these, and the
           others stand */
        sp->depth++;
        sub = parse_list( sp, args, args_end, 1 );
        sp->depth--;
        add_test( sp, cb, ST_IS, 0, 0 )->arg.sub = sub;
        cb->classes--;
        if ( name[0] != 'w' ) {
            add_weight( cb, sub );
        }
        return 1;
    }
    if ( str_nicmp( name, "nth-", 4 ) == 0 ) {
        int         kind, nth_a, nth_b;
        const char *rest;

        if ( str_cmp( name, "nth-child" ) == 0 ) {
            kind = NK_CHILD;
        } else if ( str_cmp( name, "nth-last-child" ) == 0 ) {
            kind = NK_LAST_CHILD;
        } else if ( str_cmp( name, "nth-of-type" ) == 0 ) {
            kind = NK_OF_TYPE;
        } else if ( str_cmp( name, "nth-last-of-type" ) == 0 ) {
            kind = NK_LAST_OF_TYPE;
        } else {
            return 0;
        }
        if ( !parse_nth( args, args_end, &nth_a, &nth_b, &rest ) ) {
            return 0;
        }
        test = add_test( sp, cb, ST_NTH, kind, 0 );
        test->nth_a = (int16_t)nth_a;
        test->nth_b = (int16_t)nth_b;
        rest = css_skip( rest, args_end );
        if ( rest < args_end ) {
            /* "of" and the selectors that are counted */
            if ( (kind != NK_CHILD && kind != NK_LAST_CHILD) || args_end - rest < 3 ||
                 str_nicmp( rest, "of", 2 ) != 0 || css_name_char( rest[2] ) ) {
                return 0;
            }
            sp->depth++;
            sub = parse_list( sp, rest + 2, args_end, 0 );
            sp->depth--;
            if ( sub == NULL ) {
                return 0;
            }
            test->arg.sub = sub;
            add_weight( cb, sub );
        }
        return 1;
    }
    if ( str_cmp( name, "dir" ) == 0 ) {
        args = css_skip( args, args_end );
        add_test( sp, cb, ST_PSEUDO,
                  args_end - args >= 3 && str_nicmp( args, "ltr", 3 ) == 0 ? PC_ALWAYS : PC_NEVER, 0 );
        return 1;
    }
    if ( str_cmp( name, "lang" ) == 0 || str_cmp( name, "has" ) == 0 || str_cmp( name, "host" ) == 0 ||
         str_cmp( name, "host-context" ) == 0 || str_cmp( name, "state" ) == 0 ) {
        add_test( sp, cb, ST_PSEUDO, PC_NEVER, 0 );
        return 1;
    }
    return 0;
}

/* "[name]", "[name^=value i]" at *at -> 1, and *at past it */
static int parse_attr( SELP *sp, const char **at, const char *end, CBUILD *cb )
{
    const char *pos = *at + 1, *close = css_find( pos, end, "]" );
    char        name[IDENT_MAX];
    int         len, op;
    ATOM        atom;
    SIMPLE     *test;

    if ( close >= end ) {
        return 0;
    }
    *at = close + 1;
    pos = css_skip( pos, close );
    len = read_ident( &pos, close, name );
    if ( len < 0 ) {
        return 0;
    }
    atom = atom_lower( name, (unsigned int)len );
    if ( atom == 0 ) {
        return 0;
    }
    test = add_test( sp, cb, ST_ATTR, AO_HAS, atom );
    cb->classes++;
    pos = css_skip( pos, close );
    if ( pos >= close ) {
        return 1;
    }
    switch ( *pos ) {
    case '=': op = AO_EQ; break;
    case '~': op = AO_WORD; pos++; break;
    case '|': op = AO_DASH; pos++; break;
    case '^': op = AO_BEGINS; pos++; break;
    case '$': op = AO_ENDS; pos++; break;
    case '*': op = AO_CONTAINS; pos++; break;
    default:  return 0;
    }
    if ( pos >= close || *pos != '=' ) {
        return 0;
    }
    pos = css_skip( pos + 1, close );
    if ( pos < close && (*pos == '"' || *pos == '\'') ) {
        const char *start = pos + 1, *stop = start;

        while ( stop < close && *stop != *pos ) {
            if ( *stop == '\\' && stop + 1 < close ) {
                stop++;
            }
            stop++;
        }
        if ( stop >= close ) {
            return 0;
        }
        test->arg.value = css_string( sp->arena, start, (unsigned int)(stop - start) );
        pos = stop + 1;
    } else {
        len = read_ident( &pos, close, name );
        if ( len < 0 ) {
            return 0;
        }
        test->arg.value = arena_str( sp->arena, name, (unsigned int)len );
    }
    /* HTML's own words are the same in any case */
    if ( atom == A_type || atom == A_method || atom == A_align || atom == A_valign || atom == A_dir ||
         atom == A_rel || atom == A_media || atom == A_shape ) {
        op |= AO_NOCASE;
    }
    pos = css_skip( pos, close );
    if ( pos < close ) {
        if ( (*pos == 'i' || *pos == 'I') && css_skip( pos + 1, close ) >= close ) {
            op |= AO_NOCASE;
        } else if ( (*pos == 's' || *pos == 'S') && css_skip( pos + 1, close ) >= close ) {
            op &= ~AO_NOCASE;
        } else {
            return 0;
        }
    }
    test->op = (uint8_t)op;
    return 1;
}

/* one selector - "ul > li.on a:hover" - from "pos" to "end", or NULL */
static SELECTOR *parse_complex( SELP *sp, const char *pos, const char *end )
{
    COMPOUND   *current = NULL, *compound;
    SELECTOR   *selector;
    CBUILD      cb;
    char        name[IDENT_MAX];
    int         combinator = CB_NONE, count = 0, len;
    ATOM        atom;
    const char *next;

    cb.ids = cb.classes = cb.tags = 0;
    cb.pseudo = PE_NONE;
    pos = css_skip( pos, end );
    if ( pos >= end ) {
        return NULL;
    }
    for ( ;; ) {
        int any = 0;

        if ( cb.pseudo != PE_NONE || ++count > COMPOUND_MAX ) {
            return NULL;        /* nothing comes after "::before" */
        }
        cb.first = NULL;
        cb.link = &cb.first;
        if ( *pos == '*' ) {
            pos++;
            any = 1;
        } else if ( ident_start( pos, end ) ) {
            len = read_ident( &pos, end, name );
            if ( len < 0 ) {
                return NULL;
            }
            atom = atom_lower( name, (unsigned int)len );
            if ( atom == 0 ) {
                return NULL;
            }
            add_test( sp, &cb, ST_TAG, 0, atom );
            cb.tags++;
            any = 1;
        }
        for ( ;; ) {
            if ( pos >= end ) {
                break;
            }
            if ( *pos == '#' || *pos == '.' ) {
                int kind = *pos == '#' ? ST_ID : ST_CLASS;

                pos++;
                len = read_ident( &pos, end, name );
                if ( len < 0 ) {
                    return NULL;
                }
                atom = atom_get( name, (unsigned int)len );
                if ( atom == 0 ) {
                    return NULL;
                }
                add_test( sp, &cb, kind, 0, atom );
                if ( kind == ST_ID ) {
                    cb.ids++;
                } else {
                    cb.classes++;
                }
            } else if ( *pos == '[' ) {
                if ( !parse_attr( sp, &pos, end, &cb ) ) {
                    return NULL;
                }
            } else if ( *pos == ':' ) {
                if ( !parse_pseudo( sp, &pos, end, &cb ) ) {
                    return NULL;
                }
            } else {
                break;
            }
            any = 1;
        }
        if ( !any ) {
            return NULL;
        }
        compound = (COMPOUND *)arena_alloc( sp->arena, sizeof( COMPOUND ) );
        compound->tests = cb.first;
        compound->left = current;
        compound->combinator = (uint8_t)(current != NULL ? combinator : CB_NONE);
        current = compound;

        next = css_skip( pos, end );
        if ( next >= end ) {
            break;
        }
        if ( *next == '>' ) {
            combinator = CB_CHILD;
            next++;
        } else if ( *next == '+' ) {
            combinator = CB_ADJACENT;
            next++;
        } else if ( *next == '~' ) {
            combinator = CB_SIBLING;
            next++;
        } else if ( next != pos ) {
            combinator = CB_DESCENDANT;
        } else {
            return NULL;
        }
        pos = css_skip( next, end );
        if ( pos >= end ) {
            return NULL;        /* "a >" */
        }
    }
    selector = (SELECTOR *)arena_alloc( sp->arena, sizeof( SELECTOR ) );
    selector->subject = current;
    selector->pseudo = (uint8_t)cb.pseudo;
    selector->specificity = ((uint32_t)MIN( cb.ids, 255 ) << 16) | ((uint32_t)MIN( cb.classes, 255 ) << 8) |
                            (uint32_t)MIN( cb.tags, 255 );
    return selector;
}

static SELECTOR *parse_list( SELP *sp, const char *pos, const char *end, int forgiving )
{
    SELECTOR *first = NULL, **link = &first, *one;

    for ( ;; ) {
        const char *comma = css_find( pos, end, "," );

        one = parse_complex( sp, pos, comma );
        if ( one != NULL ) {
            *link = one;
            link = &one->next;
        } else if ( !forgiving ) {
            return NULL;
        }
        if ( comma >= end ) {
            break;
        }
        pos = comma + 1;
    }
    return first;
}

SELECTOR *css_parse_selectors( ARENA *arena, const char *text, unsigned int len )
{
    SELP sp;

    sp.arena = arena;
    sp.depth = 0;
    return parse_list( &sp, text, text + len, 0 );
}

/* ------------------------------------------------------------------ */
/* media queries                                                       */
/* ------------------------------------------------------------------ */

/* "40rem", "600px", "0" -> 1 and pixels.  An em is 16: a query is
   about the screen, not about the page. */
static int media_length( const char *pos, const char *end, FIX *pixels )
{
    static const struct {
        const char *unit;
        int16_t     mul, div;
    } units[] = {
        { "px", 1, 1 }, { "em", 16, 1 }, { "rem", 16, 1 }, { "pt", 4, 3 }, { "pc", 16, 1 },
        { "in", 96, 1 }, { "cm", 9600, 254 }, { "mm", 960, 254 }, { "ch", 8, 1 }, { "ex", 8, 1 }
    };
    const char  *mark;
    unsigned int index, len;
    FIX          value;

    pos = css_skip( pos, end );
    mark = pos;
    value = fix_parse( &pos, end );
    if ( pos == mark ) {
        return 0;
    }
    mark = pos;
    while ( pos < end && IS_ALPHA( *pos ) ) {
        pos++;
    }
    len = (unsigned int)(pos - mark);
    if ( css_skip( pos, end ) < end ) {
        return 0;
    }
    if ( len == 0 ) {
        *pixels = value;
        return value == 0;
    }
    for ( index = 0; index < sizeof( units ) / sizeof( units[0] ); index++ ) {
        if ( strn_ieq( mark, len, units[index].unit ) ) {
            *pixels = muldiv( value, units[index].mul, units[index].div );
            return 1;
        }
    }
    return 0;
}

/* "16/9", "1.5" -> 1 and the ratio */
static int media_ratio( const char *pos, const char *end, FIX *ratio )
{
    const char *mark;
    FIX         over, under = FIX_ONE;

    pos = css_skip( pos, end );
    mark = pos;
    over = fix_parse( &pos, end );
    if ( pos == mark ) {
        return 0;
    }
    pos = css_skip( pos, end );
    if ( pos < end && *pos == '/' ) {
        pos = css_skip( pos + 1, end );
        mark = pos;
        under = fix_parse( &pos, end );
        if ( pos == mark || under <= 0 ) {
            return 0;
        }
    }
    if ( css_skip( pos, end ) < end || over < 0 ) {
        return 0;
    }
    *ratio = fix_div( over, under );
    return 1;
}

/* What the screen is, for the features that do not depend on its size:
   one with a mouse, at one device pixel to the CSS pixel, light, in
   color, showing nothing that moves, running no scripts.  "value" is
   NULL for "(hover)". */
static int feature_fixed( const char *name, const char *value, const char *value_end )
{
    static const struct {
        const char *name, *value;       /* the value that holds; NULL: holds when written alone */
    } facts[] = {
        { "hover", NULL }, { "hover", "hover" }, { "any-hover", NULL }, { "any-hover", "hover" },
        { "pointer", NULL }, { "pointer", "fine" }, { "any-pointer", NULL }, { "any-pointer", "fine" },
        { "color", NULL }, { "prefers-reduced-motion", NULL }, { "prefers-reduced-motion", "reduce" },
        { "prefers-color-scheme", "light" }, { "orientation", "landscape" }, { "scripting", "none" },
        { "forced-colors", "none" }, { "prefers-contrast", "no-preference" },
        { "inverted-colors", "none" }, { "display-mode", "browser" }, { "color-gamut", "srgb" },
        { "update", "fast" }, { "overflow-block", "scroll" }, { "overflow-inline", "scroll" },
        { "prefers-reduced-transparency", "no-preference" }, { "prefers-reduced-data", "no-preference" },
        { "dynamic-range", "standard" }, { "grid", "0" }, { "monochrome", "0" },
        { "width", NULL }, { "height", NULL }, { "device-width", NULL }, { "device-height", NULL },
        { "aspect-ratio", NULL }, { "resolution", NULL }
    };
    unsigned int index, len = 0;
    const char  *mark;
    FIX          number;

    if ( value != NULL ) {
        value = css_skip( value, value_end );
        while ( value_end > value && IS_SPACE( value_end[-1] ) ) {
            value_end--;
        }
        len = (unsigned int)(value_end - value);
    }
    for ( index = 0; index < sizeof( facts ) / sizeof( facts[0] ); index++ ) {
        if ( str_cmp( name, facts[index].name ) != 0 ) {
            continue;
        }
        if ( value == NULL ? facts[index].value == NULL
                           : facts[index].value != NULL && strn_ieq( value, len, facts[index].value ) ) {
            return 1;
        }
    }
    if ( value == NULL ) {
        return 0;
    }

    /* the ones with a number: dots per pixel, and bits per color */
    mark = value;
    number = fix_parse( &mark, value_end );
    if ( mark == value ) {
        return 0;
    }
    if ( str_cmp( name, "min-color" ) == 0 ) {
        return number <= FIX_INT( 8 );
    }
    if ( str_cmp( name, "max-color" ) == 0 ) {
        return number >= FIX_INT( 8 );
    }
    if ( str_cmp( name, "color" ) == 0 ) {
        return number == FIX_INT( 8 );
    }
    len = (unsigned int)(value_end - mark);
    if ( strn_ieq( mark, len, "dpi" ) ) {
        number /= 96;
    } else if ( strn_ieq( mark, len, "dpcm" ) ) {
        number = muldiv( number, 254, 9600 );
    }
    if ( str_cmp( name, "min-resolution" ) == 0 || str_cmp( name, "-webkit-min-device-pixel-ratio" ) == 0 ||
         str_cmp( name, "min--moz-device-pixel-ratio" ) == 0 || str_cmp( name, "-o-min-device-pixel-ratio" ) == 0 ||
         str_cmp( name, "min-device-pixel-ratio" ) == 0 ) {
        return number <= FIX_ONE;
    }
    if ( str_cmp( name, "max-resolution" ) == 0 || str_cmp( name, "-webkit-max-device-pixel-ratio" ) == 0 ||
         str_cmp( name, "max--moz-device-pixel-ratio" ) == 0 || str_cmp( name, "-o-max-device-pixel-ratio" ) == 0 ||
         str_cmp( name, "max-device-pixel-ratio" ) == 0 ) {
        return number >= FIX_ONE;
    }
    if ( str_cmp( name, "resolution" ) == 0 || str_cmp( name, "-webkit-device-pixel-ratio" ) == 0 ) {
        return number == FIX_ONE;
    }
    return 0;
}

static MFEATURE *new_feature( ARENA *arena, int kind, FIX value )
{
    MFEATURE *feature = (MFEATURE *)arena_alloc( arena, sizeof( MFEATURE ) );

    feature->kind = (uint8_t)kind;
    feature->value = value;
    return feature;
}

/* width, height or aspect-ratio with its "min-", "max-" and "device-":
   the MF_* of the plain one and which of the three ("how": 0 at least,
   1 at most, 2 exactly); -1 for any other name */
static int sized_feature( const char *name, int *how )
{
    *how = 2;
    if ( str_nicmp( name, "min-", 4 ) == 0 ) {
        *how = 0;
        name += 4;
    } else if ( str_nicmp( name, "max-", 4 ) == 0 ) {
        *how = 1;
        name += 4;
    }
    if ( str_nicmp( name, "device-", 7 ) == 0 ) {
        name += 7;
    }
    if ( str_cmp( name, "width" ) == 0 ) {
        return MF_WIDTH;
    }
    if ( str_cmp( name, "height" ) == 0 ) {
        return MF_HEIGHT;
    }
    if ( str_cmp( name, "aspect-ratio" ) == 0 ) {
        return MF_ASPECT;
    }
    return -1;
}

/* the MF_* for "at least", "at most" or "exactly" of a plain one */
static int sized_kind( int plain, int how )
{
    static const uint8_t kinds[3][3] = {
        { MF_MIN_WIDTH, MF_MAX_WIDTH, MF_WIDTH },
        { MF_MIN_HEIGHT, MF_MAX_HEIGHT, MF_HEIGHT },
        { MF_MIN_ASPECT, MF_MAX_ASPECT, MF_ASPECT }
    };

    return kinds[plain == MF_WIDTH ? 0 : plain == MF_HEIGHT ? 1 : 2][how];
}

/* "<", "<=", ">", ">=", "=" at *at: 1 to 5 and *at past it, 0 for none */
static int read_compare( const char **at, const char *end )
{
    const char *pos = css_skip( *at, end );
    int         found = 0;

    if ( pos < end && (*pos == '<' || *pos == '>') ) {
        found = *pos == '<' ? 1 : 3;
        pos++;
        if ( pos < end && *pos == '=' ) {
            found++;
            pos++;
        }
    } else if ( pos < end && *pos == '=' ) {
        found = 5;
        pos++;
    }
    if ( found ) {
        *at = pos;
    }
    return found;
}

/* "name compare value" as a feature; NULL when the value is none */
static MFEATURE *range_feature( ARENA *arena, int plain, int compare, const char *value, const char *value_end )
{
    FIX number;
    int how;

    if ( plain == MF_ASPECT ? !media_ratio( value, value_end, &number )
                            : !media_length( value, value_end, &number ) ) {
        return NULL;
    }
    switch ( compare ) {
    case 1:  how = 1; number = fix_add( number, -1 ); break;    /* below: at most a hair less */
    case 2:  how = 1; break;
    case 3:  how = 0; number = fix_add( number, 1 ); break;
    case 4:  how = 0; break;
    default: how = 2; break;
    }
    return new_feature( arena, sized_kind( plain, how ), number );
}

/* what stands between a query's brackets -> the feature, or two of
   them for "400px <= width <= 700px"; NULL when it is not understood */
static MFEATURE *parse_feature( ARENA *arena, const char *pos, const char *end )
{
    static const uint8_t turned[6] = { 0, 3, 4, 1, 2, 5 };
    char        name[IDENT_MAX];
    const char *value, *stop;
    int         len, plain, how, compare;
    FIX         number;
    MFEATURE   *feature, *second;

    pos = css_skip( pos, end );
    while ( end > pos && IS_SPACE( end[-1] ) ) {
        end--;
    }
    if ( pos >= end ) {
        return NULL;
    }
    if ( !ident_start( pos, end ) ) {
        /* value compare name [compare value] */
        value = pos;
        stop = pos;
        while ( stop < end && *stop != '<' && *stop != '>' && *stop != '=' ) {
            stop++;
        }
        pos = stop;
        compare = read_compare( &pos, end );
        pos = css_skip( pos, end );
        len = compare ? read_ident( &pos, end, name ) : -1;
        if ( len < 0 ) {
            return NULL;
        }
        lower_ascii( name );
        plain = sized_feature( name, &how );
        if ( plain < 0 || how != 2 ) {
            return NULL;
        }
        feature = range_feature( arena, plain, turned[compare], value, stop );
        if ( feature == NULL ) {
            return NULL;
        }
        compare = read_compare( &pos, end );
        if ( compare ) {
            second = range_feature( arena, plain, compare, pos, end );
            if ( second == NULL ) {
                return NULL;
            }
            feature->next = second;
        } else if ( css_skip( pos, end ) < end ) {
            return NULL;
        }
        return feature;
    }
    len = read_ident( &pos, end, name );
    if ( len < 0 ) {
        return NULL;
    }
    lower_ascii( name );
    plain = sized_feature( name, &how );
    compare = read_compare( &pos, end );
    if ( compare ) {
        if ( plain < 0 || how != 2 ) {
            return NULL;
        }
        return range_feature( arena, plain, compare, pos, end );
    }
    pos = css_skip( pos, end );
    if ( pos >= end ) {
        return new_feature( arena, feature_fixed( name, NULL, NULL ) ? MF_TRUE : MF_FALSE, 0 );
    }
    if ( *pos != ':' ) {
        return NULL;
    }
    pos++;
    if ( plain >= 0 ) {
        if ( plain == MF_ASPECT ? !media_ratio( pos, end, &number ) : !media_length( pos, end, &number ) ) {
            return NULL;
        }
        return new_feature( arena, sized_kind( plain, how ), number );
    }
    return new_feature( arena, feature_fixed( name, pos, end ) ? MF_TRUE : MF_FALSE, 0 );
}

/* one query of the list: "screen and (min-width: 40rem)" */
static MQUERY *parse_query( ARENA *arena, const char *pos, const char *end )
{
    MQUERY     *query = (MQUERY *)arena_alloc( arena, sizeof( MQUERY ) );
    MFEATURE  **link = &query->features, *feature;
    char        word[IDENT_MAX];
    const char *mark, *close;
    int         len, want_and = 0, parts = 0;

    pos = css_skip( pos, end );
    mark = pos;
    len = read_ident( &pos, end, word );
    if ( len >= 0 && (str_icmp( word, "not" ) == 0 || str_icmp( word, "only" ) == 0) ) {
        query->negate = (uint8_t)(str_icmp( word, "not" ) == 0);
        pos = css_skip( pos, end );
        mark = pos;
        len = read_ident( &pos, end, word );
    }
    if ( len >= 0 ) {
        /* the medium: a screen is what this is */
        if ( str_icmp( word, "all" ) != 0 && str_icmp( word, "screen" ) != 0 ) {
            *link = new_feature( arena, MF_FALSE, 0 );
            link = &(*link)->next;
        }
        want_and = 1;
        parts++;
    } else {
        pos = mark;
    }
    for ( ;; ) {
        pos = css_skip( pos, end );
        if ( pos >= end ) {
            break;
        }
        if ( want_and ) {
            len = read_ident( &pos, end, word );
            if ( len < 0 || str_icmp( word, "and" ) != 0 ) {
                query->never = 1;       /* "or", and anything else */
                return query;
            }
            pos = css_skip( pos, end );
        }
        if ( pos >= end || *pos != '(' ) {
            query->never = 1;
            return query;
        }
        close = css_find( pos + 1, end, ")" );
        feature = close < end ? parse_feature( arena, pos + 1, close ) : NULL;
        if ( feature == NULL ) {
            query->never = 1;
            return query;
        }
        *link = feature;
        while ( *link != NULL ) {
            link = &(*link)->next;
        }
        pos = close + 1;
        want_and = 1;
        parts++;
    }
    if ( parts == 0 ) {
        query->never = 1;
    }
    return query;
}

MEDIA *css_parse_media( ARENA *arena, const char *text, unsigned int len, MEDIA *outer )
{
    MEDIA      *media = (MEDIA *)arena_alloc( arena, sizeof( MEDIA ) );
    MQUERY    **link = &media->queries;
    const char *pos = text, *end = text + len;

    media->outer = outer;
    media->width_seen = -1;
    media->height_seen = -1;
    if ( css_skip( pos, end ) >= end ) {
        return media;           /* no condition: always */
    }
    for ( ;; ) {
        const char *comma = css_find( pos, end, "," );

        *link = parse_query( arena, pos, comma );
        link = &(*link)->next;
        if ( comma >= end ) {
            break;
        }
        pos = comma + 1;
    }
    return media;
}

/* ------------------------------------------------------------------ */
/* declarations                                                        */
/* ------------------------------------------------------------------ */
typedef struct {
    ARENA       *arena;
    DECL        *items;
    unsigned int count, cap;
    int          fixed;         /* "items" is the caller's and cannot grow */
} DECLBUF;

/* room for one more declaration's worth: 0 when there is none */
static int decl_room( DECLBUF *buf )
{
    DECL *bigger;

    if ( buf->cap - buf->count >= DECL_ROOM ) {
        return 1;
    }
    if ( buf->fixed || buf->cap > 0x8000U ) {
        return 0;
    }
    bigger = (DECL *)arena_alloc( buf->arena, buf->cap * 2 * sizeof( DECL ) );
    mem_cpy( bigger, buf->items, buf->count * sizeof( DECL ) );
    buf->items = bigger;
    buf->cap *= 2;
    return 1;
}

/* "!important" at the end of a value: 1, and *end before it */
static int strip_important( const char *value, const char **end )
{
    const char *stop = *end;

    while ( stop > value && IS_SPACE( stop[-1] ) ) {
        stop--;
    }
    if ( stop - value < 10 || str_nicmp( stop - 9, "important", 9 ) != 0 ) {
        return 0;
    }
    stop -= 9;
    while ( stop > value && IS_SPACE( stop[-1] ) ) {
        stop--;
    }
    if ( stop == value || stop[-1] != '!' ) {
        return 0;
    }
    *end = stop - 1;
    return 1;
}

/* what stands between a rule's braces, or in a style="" */
static void parse_block( DECLBUF *buf, const char *pos, const char *end )
{
    const char *name, *name_end, *stop;

    for ( ;; ) {
        pos = css_skip( pos, end );
        if ( pos >= end ) {
            return;
        }
        if ( *pos == ';' ) {
            pos++;
            continue;
        }
        name = pos;
        while ( pos < end && css_name_char( *pos ) ) {
            pos++;
        }
        name_end = pos;
        pos = css_skip( pos, end );
        stop = css_find( pos, end, ";{" );
        if ( stop < end && *stop == '{' ) {
            /* a rule inside the rule: not read */
            stop = css_find( stop + 1, end, "}" );
            pos = stop < end ? stop + 1 : end;
            continue;
        }
        if ( name_end > name && pos < stop && *pos == ':' ) {
            const char *value = pos + 1, *value_end = stop;
            int         important = strip_important( value, &value_end );

            if ( !decl_room( buf ) ) {
                return;
            }
            buf->count += css_parse_decl( buf->arena, name, (unsigned int)(name_end - name), value,
                                          (unsigned int)(value_end - value), important,
                                          buf->items + buf->count, buf->cap - buf->count );
        }
        pos = stop < end ? stop + 1 : end;
    }
}

unsigned int css_parse_inline( ARENA *arena, const char *text, unsigned int len, const DECL **decls )
{
    DECL    local[INLINE_MAX];
    DECLBUF buf;

    buf.arena = arena;
    buf.items = local;
    buf.count = 0;
    buf.cap = INLINE_MAX;
    buf.fixed = 1;
    parse_block( &buf, text, text + len );
    *decls = buf.count > 0 ? (const DECL *)arena_copy( arena, local, buf.count * sizeof( DECL ) ) : NULL;
    return buf.count;
}

/* ------------------------------------------------------------------ */
/* the sheet                                                           */
/* ------------------------------------------------------------------ */
typedef struct {
    SHEET       *sheet;
    ARENA       *arena;
    const char  *pos, *end;
    DECLBUF      decls;         /* the rule being read: copied out when it is whole */
    uint32_t     order;
    int          depth;
    IMPORT     **import_link;
    /* the conditions met so far: a sheet says the same one hundreds of
       times, and one MEDIA answers for all */
    struct {
        const char  *text;
        unsigned int len;
        MEDIA       *outer, *media;
    } memo[MEMO_MAX];
} PARSER;

static MEDIA *media_for( PARSER *ps, const char *text, unsigned int len, MEDIA *outer )
{
    const char  *end = text + len;
    unsigned int slot;

    text = css_skip( text, end );
    while ( end > text && IS_SPACE( end[-1] ) ) {
        end--;
    }
    len = (unsigned int)(end - text);
    slot = (hash_bytes( text, len ) ^ ((uint32_t)outer >> 3)) % MEMO_MAX;
    if ( ps->memo[slot].media != NULL && ps->memo[slot].len == len && ps->memo[slot].outer == outer &&
         mem_cmp( ps->memo[slot].text, text, len ) == 0 ) {
        return ps->memo[slot].media;
    }
    ps->memo[slot].text = text;
    ps->memo[slot].len = len;
    ps->memo[slot].outer = outer;
    ps->memo[slot].media = css_parse_media( ps->arena, text, len, outer );
    return ps->memo[slot].media;
}

/* file a rule under the most telling thing its subject must have */
static void add_rule( PARSER *ps, SELECTOR *selector, const DECL *decls, unsigned int ndecls, MEDIA *media )
{
    SHEET        *sheet = ps->sheet;
    RULE         *rule = (RULE *)arena_alloc( ps->arena, sizeof( RULE ) ), **bucket = &sheet->any;
    const SIMPLE *test;
    int           rank = 0, links = 0, root = 0;

    rule->selector = selector;
    rule->decls = decls;
    rule->ndecls = (uint16_t)ndecls;
    rule->order = ps->order;
    rule->media = media;
    for ( test = selector->subject->tests; test != NULL; test = test->next ) {
        int          found = test->kind == ST_ID ? 4 : test->kind == ST_CLASS ? 3 :
                             test->kind == ST_ATTR ? 2 : test->kind == ST_TAG ? 1 : 0;
        unsigned int slot = test->name & (SHEET_HASH - 1);

        if ( test->kind == ST_PSEUDO ) {
            links |= test->op == PC_LINK || test->op == PC_VISITED || test->op == PC_ANY_LINK;
            root |= test->op == PC_ROOT;
        }
        if ( found <= rank ) {
            continue;
        }
        rank = found;
        rule->key = test->name;
        bucket = found == 4 ? &sheet->by_id[slot] : found == 3 ? &sheet->by_class[slot] :
                 found == 2 ? &sheet->by_attr[slot] : &sheet->by_tag[slot];
    }
    if ( rank == 0 && (links || root) ) {
        /* ":link" with no name to it is still only ever an <a> (or an
           <area>, which gets a rule of its own), and ":root" is the
           <html>: they need not be tried on every element there is */
        rule->key = root ? A_html : A_a;
        bucket = &sheet->by_tag[rule->key & (SHEET_HASH - 1)];
        if ( !root ) {
            RULE *second = (RULE *)arena_copy( ps->arena, rule, sizeof( RULE ) );

            second->key = A_area;
            second->next = sheet->by_tag[A_area & (SHEET_HASH - 1)];
            sheet->by_tag[A_area & (SHEET_HASH - 1)] = second;
        }
    }
    rule->next = *bucket;
    *bucket = rule;
    sheet->nrules++;
}

static void parse_rules( PARSER *ps, MEDIA *media, int nested );

/* "selectors { declarations }" at ps->pos */
static void style_rule( PARSER *ps, MEDIA *media )
{
    const char  *open = css_find( ps->pos, ps->end, "{}" ), *close, *start = ps->pos;
    SELECTOR    *selector;
    const DECL  *decls;

    if ( open >= ps->end || *open == '}' ) {
        /* no block: what was there was not a rule, and the brace is
           the end of whatever this stands in */
        ps->pos = open;
        return;
    }
    close = css_find( open + 1, ps->end, "}" );
    ps->pos = close < ps->end ? close + 1 : ps->end;

    ps->decls.count = 0;
    parse_block( &ps->decls, open + 1, close );
    if ( ps->decls.count == 0 ) {
        return;                 /* nothing in it that is understood: nothing to match */
    }
    selector = css_parse_selectors( ps->arena, start, (unsigned int)(open - start) );
    if ( selector == NULL ) {
#ifdef CER_HOST
        if ( css_dropped != NULL ) {
            css_dropped( start, (unsigned int)(open - start) );
        }
#endif
        ps->sheet->dropped++;
        return;
    }
    decls = (const DECL *)arena_copy( ps->arena, ps->decls.items, ps->decls.count * sizeof( DECL ) );
    ps->order++;
    for ( ; selector != NULL; selector = selector->next ) {
        if ( selector->pseudo != PE_NEVER ) {
            add_rule( ps, selector, decls, ps->decls.count, media );
        }
    }
}

/* "@supports"'s question: "(display: flex) and (not (gap: 1px))" */
static int supports_holds( PARSER *ps, const char **at, const char *end, int depth );

static int supports_one( PARSER *ps, const char **at, const char *end, int depth )
{
    const char *pos = css_skip( *at, end ), *close, *inner, *colon;
    char        word[IDENT_MAX];
    DECL        tried[DECL_ROOM];
    int         answer = 0;

    if ( pos >= end || depth > DEPTH_MAX ) {
        *at = end;
        return 0;
    }
    if ( *pos == '(' ) {
        close = css_find( pos + 1, end, ")" );
        inner = css_skip( pos + 1, close );
        *at = close < end ? close + 1 : end;
        if ( inner < close && *inner == '(' ) {
            return supports_holds( ps, &inner, close, depth + 1 );
        }
        colon = inner;
        while ( colon < close && css_name_char( *colon ) ) {
            colon++;
        }
        if ( colon - inner == 3 && str_nicmp( inner, "not", 3 ) == 0 ) {
            return supports_holds( ps, &inner, close, depth + 1 );
        }
        if ( colon == inner || css_skip( colon, close ) >= close || *css_skip( colon, close ) != ':' ) {
            return 0;
        }
        pos = css_skip( colon, close ) + 1;
        strip_important( pos, &close );
        return css_parse_decl( ps->arena, inner, (unsigned int)(colon - inner), pos, (unsigned int)(close - pos),
                               0, tried, DECL_ROOM ) > 0;
    }
    /* selector( a > b ), and the functions that ask about fonts */
    if ( read_ident( &pos, end, word ) < 0 || pos >= end || *pos != '(' ) {
        *at = end;
        return 0;
    }
    close = css_find( pos + 1, end, ")" );
    if ( str_icmp( word, "selector" ) == 0 ) {
        answer = css_parse_selectors( ps->arena, pos + 1, (unsigned int)(close - pos - 1) ) != NULL;
    }
    *at = close < end ? close + 1 : end;
    return answer;
}

static int supports_holds( PARSER *ps, const char **at, const char *end, int depth )
{
    const char *pos = css_skip( *at, end ), *mark;
    char        word[IDENT_MAX];
    int         answer, right;

    mark = pos;
    if ( read_ident( &pos, end, word ) >= 0 && str_icmp( word, "not" ) == 0 && (pos >= end || *pos != '(') ) {
        answer = !supports_one( ps, &pos, end, depth );
        *at = pos;
        return answer;
    }
    pos = mark;
    answer = supports_one( ps, &pos, end, depth );
    for ( ;; ) {
        pos = css_skip( pos, end );
        mark = pos;
        if ( read_ident( &pos, end, word ) < 0 ) {
            break;
        }
        if ( str_icmp( word, "and" ) == 0 ) {
            right = supports_one( ps, &pos, end, depth );
            answer = answer && right;
        } else if ( str_icmp( word, "or" ) == 0 ) {
            right = supports_one( ps, &pos, end, depth );
            answer = answer || right;
        } else {
            pos = mark;
            break;
        }
    }
    *at = pos;
    return answer;
}

/* @import "x.css" screen;  @import url( x.css ); */
static void import_rule( PARSER *ps, const char *pos, const char *end, MEDIA *media )
{
    const char *start, *stop;
    IMPORT     *import;

    pos = css_skip( pos, end );
    if ( end - pos > 4 && str_nicmp( pos, "url(", 4 ) == 0 ) {
        start = pos + 4;
        stop = css_find( start, end, ")" );
        pos = stop < end ? stop + 1 : end;
        start = css_skip( start, stop );
        while ( stop > start && IS_SPACE( stop[-1] ) ) {
            stop--;
        }
        if ( stop - start >= 2 && (*start == '"' || *start == '\'') && stop[-1] == *start ) {
            start++;
            stop--;
        }
    } else if ( pos < end && (*pos == '"' || *pos == '\'') ) {
        start = pos + 1;
        stop = start;
        while ( stop < end && *stop != *pos ) {
            if ( *stop == '\\' && stop + 1 < end ) {
                stop++;
            }
            stop++;
        }
        pos = stop < end ? stop + 1 : end;
    } else {
        return;
    }
    if ( stop <= start ) {
        return;
    }
    import = (IMPORT *)arena_alloc( ps->arena, sizeof( IMPORT ) );
    import->url = css_string( ps->arena, start, (unsigned int)(stop - start) );
    pos = css_skip( pos, end );
    if ( end - pos >= 5 && str_nicmp( pos, "layer", 5 ) == 0 && (pos + 5 == end || !css_name_char( pos[5] )) ) {
        /* which layer the sheet goes to: layers are not kept apart */
        pos += 5;
        if ( pos < end && *pos == '(' ) {
            pos = css_find( pos + 1, end, ")" );
            pos = pos < end ? pos + 1 : end;
        }
        pos = css_skip( pos, end );
    }
    import->media = pos < end ? media_for( ps, pos, (unsigned int)(end - pos), media ) : media;
    *ps->import_link = import;
    ps->import_link = &import->next;
}

/* "@font-face { ... }": what is between the braces.  Only what FONT.C
   can tell apart is kept: the family, bold or not, sloped or not, and
   where the file is. */
static void face_rule( PARSER *ps, const char *pos, const char *end )
{
    FONTFACE  *face = (FONTFACE *)arena_alloc( ps->arena, sizeof( FONTFACE ) );
    FONTFACE **link;

    while ( pos < end ) {
        const char  *name = css_skip( pos, end ), *stop = css_find( name, end, ";" );
        const char  *name_end = name, *value, *value_end = stop;
        unsigned int name_len, len;

        pos = stop < end ? stop + 1 : end;
        while ( name_end < stop && css_name_char( *name_end ) ) {
            name_end++;
        }
        value = css_skip( name_end, stop );
        if ( value >= stop || *value != ':' ) {
            continue;
        }
        value = css_skip( value + 1, stop );
        while ( value_end > value && IS_SPACE( value_end[-1] ) ) {
            value_end--;
        }
        name_len = (unsigned int)(name_end - name);
        len = (unsigned int)(value_end - value);
        if ( len == 0 ) {
            continue;
        }
        if ( strn_ieq( name, name_len, "font-family" ) ) {
            char *family, *ch;

            if ( len >= 2 && (*value == '"' || *value == '\'') && value_end[-1] == *value ) {
                value++;
                len -= 2;
            }
            family = css_string( ps->arena, value, len );
            for ( ch = family; *ch != 0; ch++ ) {
                *ch = (char)ch_lower( (uint8_t)*ch );
            }
            face->family = family;
        } else if ( strn_ieq( name, name_len, "src" ) ) {
            face->src = arena_str( ps->arena, value, len );
        } else if ( strn_ieq( name, name_len, "font-weight" ) ) {
            const char *num = value;

            face->bold = (uint8_t)(strn_ieq( value, len, "bold" ) || FIX_ROUND( fix_parse( &num, value_end ) ) >= 600);
        } else if ( strn_ieq( name, name_len, "font-style" ) ) {
            face->italic = (uint8_t)(len >= 6 && (str_nicmp( value, "italic", 6 ) == 0 ||
                                                  str_nicmp( value, "obliqu", 6 ) == 0));
        }
    }
    if ( face->family == NULL || face->family[0] == 0 || face->src == NULL ) {
        return;
    }
    for ( link = &ps->sheet->faces; *link != NULL; link = &(*link)->next ) {
    }
    *link = face;
}

/* "@name ... ;" or "@name ... { ... }" at ps->pos */
static void at_rule( PARSER *ps, MEDIA *media )
{
    const char *name = ps->pos + 1, *name_end = name, *stop, *after, *cond;
    int         block, inside = 0;

    while ( name_end < ps->end && css_name_char( *name_end ) ) {
        name_end++;
    }
    stop = css_find( name_end, ps->end, "{;" );
    block = stop < ps->end && *stop == '{';
    if ( block ) {
        after = css_find( stop + 1, ps->end, "}" );
        after = after < ps->end ? after + 1 : ps->end;
    } else {
        after = stop < ps->end ? stop + 1 : ps->end;
    }

#define AT_IS( word )   strn_ieq( name, (unsigned int)(name_end - name), word )
    if ( block && ps->depth < DEPTH_MAX ) {
        if ( AT_IS( "media" ) ) {
            media = media_for( ps, name_end, (unsigned int)(stop - name_end), media );
            inside = 1;
        } else if ( AT_IS( "supports" ) ) {
            cond = name_end;
            inside = supports_holds( ps, &cond, stop, 0 ) && css_skip( cond, stop ) >= stop;
        } else if ( AT_IS( "layer" ) ) {
            /* "@layer x { }" holds rules like any others; their order
               among the layers is not kept */
            inside = 1;
        } else if ( AT_IS( "font-face" ) ) {
            face_rule( ps, stop + 1, after > stop + 1 && after[-1] == '}' ? after - 1 : after );
        }
    } else if ( !block && AT_IS( "import" ) ) {
        import_rule( ps, name_end, stop, media );
    }
#undef AT_IS
    if ( !inside ) {
        ps->pos = after;        /* @keyframes, @page, and whatever comes next year */
        return;
    }
    ps->pos = stop + 1;
    ps->depth++;
    parse_rules( ps, media, 1 );
    ps->depth--;
}

/* rules until the text ends or, "nested", until the brace that closes
   the block they are in */
static void parse_rules( PARSER *ps, MEDIA *media, int nested )
{
    for ( ;; ) {
        ps->pos = css_skip( ps->pos, ps->end );
        if ( ps->pos >= ps->end ) {
            return;
        }
        if ( *ps->pos == '}' ) {
            ps->pos++;
            if ( nested ) {
                return;
            }
        } else if ( *ps->pos == ';' ) {
            ps->pos++;
        } else if ( ps->end - ps->pos >= 4 && mem_cmp( ps->pos, "<!--", 4 ) == 0 ) {
            ps->pos += 4;       /* what a <style> was wrapped in for browsers that knew none */
        } else if ( ps->end - ps->pos >= 3 && mem_cmp( ps->pos, "-->", 3 ) == 0 ) {
            ps->pos += 3;
        } else if ( *ps->pos == '@' ) {
            at_rule( ps, media );
        } else {
            style_rule( ps, media );
        }
    }
}

SHEET *sheet_parse( const char *text, unsigned int len, ARENA **arena_out )
{
    ARENA  *arena = arena_new( 32768 );
    PARSER  parser, *ps = &parser;
    SHEET  *sheet;

    *arena_out = arena;
    sheet = (SHEET *)arena_alloc( arena, sizeof( SHEET ) );
    sheet->arena = arena;
    mem_set( ps, 0, sizeof( PARSER ) );
    ps->sheet = sheet;
    ps->arena = arena;
    ps->pos = text;
    ps->end = text + len;
    if ( len >= 3 && (uint8_t)text[0] == 0xEF && (uint8_t)text[1] == 0xBB && (uint8_t)text[2] == 0xBF ) {
        ps->pos += 3;
    }
    ps->decls.arena = arena;
    ps->decls.cap = 128;
    ps->decls.items = (DECL *)arena_alloc( arena, ps->decls.cap * sizeof( DECL ) );
    ps->import_link = &sheet->imports;
    saw_hover = 0;
    parse_rules( ps, NULL, 0 );
    sheet->has_hover = saw_hover;
    return sheet;
}

void sheet_free( SHEET *sheet )
{
    if ( sheet != NULL ) {
        arena_free( sheet->arena );
    }
}
