/*
 * HTML.C - a page's text made into its tree (DOM.H).
 *
 * THE WEB'S HTML IS NOT WELL FORMED, and a browser is judged by what
 * it makes of the pages that are not.  So this follows what browsers
 * agreed on, in the cases that turn up:
 *
 *   - <html>, <head> and <body> are there whether the page wrote them
 *     or not, and what belongs in the head goes there until something
 *     else starts the body.
 *   - A tag that cannot be inside what is open closes it: a <p> ends
 *     at the next block, an <li> at the next <li>, a cell at the next
 *     cell or row.
 *   - An end tag with nothing to end is passed over; one that ends
 *     something further out closes what is between, unless a block
 *     stands in the way of closing a <span> or the like.
 *   - <b>, <i>, <a> and their kind that were still open when a block
 *     closed them are opened again in what follows, which is how
 *     "<b><p>one<p>two</b>" comes out bold twice.
 *   - Inside a table, what is not a row or a cell is put in front of
 *     the table.
 *   - <script> and <style> are text to their own end tag, whatever is
 *     in them.  There is no script here, so <noscript> is read as the
 *     page it holds.
 *
 * Nothing recurses: the open elements are a stack in the parser, and a
 * page nested deeper than STACK_MAX has the rest put in at that depth.
 */
#include "dom.h"

#define STACK_MAX       400
#define ACTIVE_MAX      24
#define ATTR_MAX        64

#define TF_VOID         0x0001  /* never has contents */
#define TF_SPECIAL      0x0002  /* a block, or part of the page's structure */
#define TF_FORMAT       0x0004  /* <b> and its kind: opened again after a block */
#define TF_CLOSE_P      0x0008  /* its start ends an open <p> */
#define TF_HEAD         0x0010  /* goes in the head while there is no body */
#define TF_RAW          0x0020  /* its contents are text as written */
#define TF_RCDATA       0x0040  /* ...text with character references */
#define TF_SCOPE        0x0080  /* an end tag does not look past it */
#define TF_TSCOPE       0x0100  /* ...nor a table's own end tags past this */
#define TF_TPART        0x0200  /* a row, a cell, a section: what a table holds */
#define TF_TCONTEXT     0x0400  /* table, tbody, thead, tfoot, tr: where only TF_TPART goes */

static uint16_t tag_flags[A_LAST_TAG];
static int      tag_flags_set;

static const ATOM void_tags[] = {
    A_area, A_base, A_br, A_col, A_embed, A_hr, A_img, A_input, A_link, A_meta, A_param,
    A_source, A_track, A_wbr, A_frame, 0 };
static const ATOM special_tags[] = {
    A_address, A_area, A_article, A_aside, A_base, A_blockquote, A_body, A_br, A_button,
    A_caption, A_center, A_col, A_colgroup, A_dd, A_details, A_dir, A_div, A_dl, A_dt,
    A_embed, A_fieldset, A_figcaption, A_figure, A_footer, A_form, A_frame, A_frameset,
    A_h1, A_h2, A_h3, A_h4, A_h5, A_h6, A_head, A_header, A_hgroup, A_hr, A_html, A_iframe,
    A_img, A_input, A_li, A_link, A_listing, A_main, A_marquee, A_menu, A_meta, A_nav,
    A_noframes, A_noscript, A_object, A_ol, A_p, A_param, A_plaintext, A_pre, A_script,
    A_section, A_select, A_source, A_style, A_summary, A_table, A_tbody, A_td, A_template,
    A_textarea, A_tfoot, A_th, A_thead, A_title, A_tr, A_track, A_ul, A_wbr, A_xmp, 0 };
static const ATOM format_tags[] = {
    A_a, A_b, A_big, A_code, A_em, A_font, A_i, A_nobr, A_s, A_small, A_strike, A_strong,
    A_tt, A_u, 0 };
static const ATOM close_p_tags[] = {
    A_address, A_article, A_aside, A_blockquote, A_center, A_details, A_dialog, A_dir, A_div,
    A_dl, A_fieldset, A_figcaption, A_figure, A_footer, A_header, A_hgroup, A_main, A_menu,
    A_nav, A_ol, A_p, A_section, A_summary, A_ul, A_h1, A_h2, A_h3, A_h4, A_h5, A_h6, A_pre,
    A_listing, A_form, A_table, A_hr, A_xmp, A_plaintext, A_li, A_dd, A_dt, 0 };
static const ATOM head_tags[] = {
    A_title, A_meta, A_link, A_style, A_script, A_base, A_noscript, A_template, 0 };
static const ATOM raw_tags[] = { A_script, A_style, A_xmp, A_iframe, A_noframes, 0 };
static const ATOM rcdata_tags[] = { A_title, A_textarea, 0 };
static const ATOM scope_tags[] = {
    A_html, A_table, A_template, A_td, A_th, A_caption, A_marquee, A_object, 0 };
static const ATOM tscope_tags[] = { A_html, A_table, A_template, 0 };
static const ATOM tpart_tags[] = {
    A_caption, A_colgroup, A_col, A_tbody, A_thead, A_tfoot, A_tr, A_td, A_th, 0 };
static const ATOM tcontext_tags[] = { A_table, A_tbody, A_thead, A_tfoot, A_tr, 0 };

static void flag_tags( const ATOM *tags, unsigned int flag )
{
    while ( *tags != 0 ) {
        tag_flags[*tags++] |= (uint16_t)flag;
    }
}

static void flags_init( void )
{
    if ( tag_flags_set ) {
        return;
    }
    tag_flags_set = 1;
    flag_tags( void_tags, TF_VOID );
    flag_tags( special_tags, TF_SPECIAL );
    flag_tags( format_tags, TF_FORMAT );
    flag_tags( close_p_tags, TF_CLOSE_P );
    flag_tags( head_tags, TF_HEAD );
    flag_tags( raw_tags, TF_RAW );
    flag_tags( rcdata_tags, TF_RCDATA );
    flag_tags( scope_tags, TF_SCOPE );
    flag_tags( tscope_tags, TF_TSCOPE );
    flag_tags( tpart_tags, TF_TPART );
    flag_tags( tcontext_tags, TF_TCONTEXT );
}

#define FLAGS( tag )    ((tag) < A_LAST_TAG ? tag_flags[tag] : 0)

int tag_is_void( ATOM tag )
{
    flags_init();
    return (FLAGS( tag ) & TF_VOID) != 0;
}

/* ------------------------------------------------------------------ */
/* character references                                                */
/* ------------------------------------------------------------------ */

/* HTML 4's names.  The first run is Latin-1 in its own order, A0h to
   FFh, and those (with amp, lt, gt and quot) are also taken without
   their semicolon, as old pages wrote them. */
static const char latin1_names[] =
    "nbsp\0iexcl\0cent\0pound\0curren\0yen\0brvbar\0sect\0uml\0copy\0ordf\0laquo\0not\0shy\0reg\0macr\0"
    "deg\0plusmn\0sup2\0sup3\0acute\0micro\0para\0middot\0cedil\0sup1\0ordm\0raquo\0frac14\0frac12\0frac34\0iquest\0"
    "Agrave\0Aacute\0Acirc\0Atilde\0Auml\0Aring\0AElig\0Ccedil\0Egrave\0Eacute\0Ecirc\0Euml\0Igrave\0Iacute\0Icirc\0Iuml\0"
    "ETH\0Ntilde\0Ograve\0Oacute\0Ocirc\0Otilde\0Ouml\0times\0Oslash\0Ugrave\0Uacute\0Ucirc\0Uuml\0Yacute\0THORN\0szlig\0"
    "agrave\0aacute\0acirc\0atilde\0auml\0aring\0aelig\0ccedil\0egrave\0eacute\0ecirc\0euml\0igrave\0iacute\0icirc\0iuml\0"
    "eth\0ntilde\0ograve\0oacute\0ocirc\0otilde\0ouml\0divide\0oslash\0ugrave\0uacute\0ucirc\0uuml\0yacute\0thorn\0yuml\0";

typedef struct {
    const char *name;
    uint16_t    code;
} ENTITY;

static const ENTITY entities[] = {
    { "quot", 34 }, { "amp", 38 }, { "lt", 60 }, { "gt", 62 }, { "apos", 39 },
    { "OElig", 338 }, { "oelig", 339 }, { "Scaron", 352 }, { "scaron", 353 }, { "Yuml", 376 },
    { "fnof", 402 }, { "circ", 710 }, { "tilde", 732 },
    { "Alpha", 913 }, { "Beta", 914 }, { "Gamma", 915 }, { "Delta", 916 }, { "Epsilon", 917 },
    { "Zeta", 918 }, { "Eta", 919 }, { "Theta", 920 }, { "Iota", 921 }, { "Kappa", 922 },
    { "Lambda", 923 }, { "Mu", 924 }, { "Nu", 925 }, { "Xi", 926 }, { "Omicron", 927 },
    { "Pi", 928 }, { "Rho", 929 }, { "Sigma", 931 }, { "Tau", 932 }, { "Upsilon", 933 },
    { "Phi", 934 }, { "Chi", 935 }, { "Psi", 936 }, { "Omega", 937 },
    { "alpha", 945 }, { "beta", 946 }, { "gamma", 947 }, { "delta", 948 }, { "epsilon", 949 },
    { "zeta", 950 }, { "eta", 951 }, { "theta", 952 }, { "iota", 953 }, { "kappa", 954 },
    { "lambda", 955 }, { "mu", 956 }, { "nu", 957 }, { "xi", 958 }, { "omicron", 959 },
    { "pi", 960 }, { "rho", 961 }, { "sigmaf", 962 }, { "sigma", 963 }, { "tau", 964 },
    { "upsilon", 965 }, { "phi", 966 }, { "chi", 967 }, { "psi", 968 }, { "omega", 969 },
    { "thetasym", 977 }, { "upsih", 978 }, { "piv", 982 },
    { "ensp", 8194 }, { "emsp", 8195 }, { "thinsp", 8201 }, { "zwnj", 8204 }, { "zwj", 8205 },
    { "lrm", 8206 }, { "rlm", 8207 }, { "ndash", 8211 }, { "mdash", 8212 }, { "lsquo", 8216 },
    { "rsquo", 8217 }, { "sbquo", 8218 }, { "ldquo", 8220 }, { "rdquo", 8221 }, { "bdquo", 8222 },
    { "dagger", 8224 }, { "Dagger", 8225 }, { "bull", 8226 }, { "hellip", 8230 },
    { "permil", 8240 }, { "prime", 8242 }, { "Prime", 8243 }, { "lsaquo", 8249 },
    { "rsaquo", 8250 }, { "oline", 8254 }, { "frasl", 8260 }, { "euro", 8364 },
    { "image", 8465 }, { "weierp", 8472 }, { "real", 8476 }, { "trade", 8482 },
    { "alefsym", 8501 }, { "larr", 8592 }, { "uarr", 8593 }, { "rarr", 8594 }, { "darr", 8595 },
    { "harr", 8596 }, { "crarr", 8629 }, { "lArr", 8656 }, { "uArr", 8657 }, { "rArr", 8658 },
    { "dArr", 8659 }, { "hArr", 8660 }, { "forall", 8704 }, { "part", 8706 }, { "exist", 8707 },
    { "empty", 8709 }, { "nabla", 8711 }, { "isin", 8712 }, { "notin", 8713 }, { "ni", 8715 },
    { "prod", 8719 }, { "sum", 8721 }, { "minus", 8722 }, { "lowast", 8727 }, { "radic", 8730 },
    { "prop", 8733 }, { "infin", 8734 }, { "ang", 8736 }, { "and", 8743 }, { "or", 8744 },
    { "cap", 8745 }, { "cup", 8746 }, { "int", 8747 }, { "there4", 8756 }, { "sim", 8764 },
    { "cong", 8773 }, { "asymp", 8776 }, { "ne", 8800 }, { "equiv", 8801 }, { "le", 8804 },
    { "ge", 8805 }, { "sub", 8834 }, { "sup", 8835 }, { "nsub", 8836 }, { "sube", 8838 },
    { "supe", 8839 }, { "oplus", 8853 }, { "otimes", 8855 }, { "perp", 8869 }, { "sdot", 8901 },
    { "lceil", 8968 }, { "rceil", 8969 }, { "lfloor", 8970 }, { "rfloor", 8971 },
    { "lang", 9001 }, { "rang", 9002 }, { "loz", 9674 }, { "spades", 9824 }, { "clubs", 9827 },
    { "hearts", 9829 }, { "diams", 9830 }, { "check", 10003 }, { "starf", 9733 }, { "star", 9734 },
    { "nbsp", 160 }
};

#define NENTITIES       (sizeof( entities ) / sizeof( entities[0] ))

/* the name at "text" ("len" letters and digits) -> its character, or 0;
   *legacy is 1 for a name that counts without a semicolon */
static uint32_t entity_find( const char *text, unsigned int len, int *legacy )
{
    const char  *name = latin1_names;
    unsigned int index;

    *legacy = 0;
    for ( index = 0; index < 96; index++ ) {
        unsigned int name_len = str_len( name );

        if ( name_len == len && mem_cmp( name, text, len ) == 0 ) {
            *legacy = 1;
            return 160 + index;
        }
        name += name_len + 1;
    }
    for ( index = 0; index < NENTITIES; index++ ) {
        if ( strn_eq( text, len, entities[index].name ) ) {
            *legacy = index < 4;
            return entities[index].code;
        }
    }
    return 0;
}

unsigned int html_decode( const char *text, unsigned int len, char *out, int attr )
{
    const char *pos = text, *end = text + len;
    char       *dst = out;

    while ( pos < end ) {
        const char *mark;
        uint32_t    code = 0;
        int         legacy = 0;

        if ( *pos != '&' ) {
            if ( *pos != 0 ) {
                *dst++ = *pos;
            }
            pos++;
            continue;
        }
        mark = pos + 1;
        if ( mark < end && *mark == '#' ) {
            int digits = 0;

            mark++;
            if ( mark < end && (*mark == 'x' || *mark == 'X') ) {
                mark++;
                while ( mark < end && hex_val( *mark ) >= 0 ) {
                    if ( code < 0x1000000UL ) {
                        code = code * 16 + (uint32_t)hex_val( *mark );
                    }
                    mark++;
                    digits++;
                }
            } else {
                while ( mark < end && IS_DIGIT( *mark ) ) {
                    if ( code < 0x1000000UL ) {
                        code = code * 10 + (uint32_t)(*mark - '0');
                    }
                    mark++;
                    digits++;
                }
            }
            if ( digits == 0 ) {
                *dst++ = *pos++;
                continue;
            }
            if ( mark < end && *mark == ';' ) {
                mark++;
            }
            if ( code >= 0x80 && code <= 0x9F ) {
                code = cp1252_to_unicode( (int)code );
            } else if ( code == 0 || code > 0x10FFFFUL || (code >= 0xD800 && code <= 0xDFFF) ) {
                code = 0xFFFD;
            }
            /* "&#9;" is the shortest there is, and no character is
               more than four bytes: the result still fits */
            dst += utf8_put( dst, code );
            pos = mark;
            continue;
        }
        while ( mark < end && IS_ALNUM( *mark ) && mark - pos <= 10 ) {
            mark++;
        }
        if ( mark - pos > 1 ) {
            unsigned int name_len = (unsigned int)(mark - pos - 1);

            code = entity_find( pos + 1, name_len, &legacy );
            if ( code == 0 ) {
                /* "&copyright" is "&copy" and "right": the longest
                   name that is one of the old ones */
                while ( name_len > 2 && code == 0 ) {
                    name_len--;
                    code = entity_find( pos + 1, name_len, &legacy );
                    if ( !legacy ) {
                        code = 0;
                    }
                }
                mark = pos + 1 + name_len;
            }
        }
        if ( code != 0 ) {
            if ( mark < end && *mark == ';' ) {
                mark++;
            } else if ( !legacy || (attr && mark < end && (*mark == '=' || IS_ALNUM( *mark ))) ) {
                code = 0;
            }
        }
        if ( code == 0 ) {
            *dst++ = *pos++;
            continue;
        }
        dst += utf8_put( dst, code );
        pos = mark;
    }
    return (unsigned int)(dst - out);
}

/* ------------------------------------------------------------------ */
/* the parser                                                          */
/* ------------------------------------------------------------------ */
typedef struct {
    DOC        *doc;
    ARENA      *arena;
    const char *pos, *end;
    NODE       *stack[STACK_MAX];
    int         depth;
    NODE       *active[ACTIVE_MAX];     /* formatting elements the page has open; NULL is a cell's edge */
    int         nactive;
    NODE       *form;                   /* the form being read */
    int         body_started;
    int         svg_depth;              /* inside <svg>: the stack depth it was opened at, + 1 */
    int         skip_newline;           /* the newline straight after <pre> is not text */
} PARSER;

static NODE *node_new( PARSER *ps, int type )
{
    NODE *node = (NODE *)arena_alloc( ps->arena, sizeof( NODE ) );

    node->type = (uint8_t)type;
    ps->doc->nodes++;
    return node;
}

static void node_insert( NODE *parent, NODE *child, NODE *before )
{
    child->parent = parent;
    child->next = before;
    child->prev = before != NULL ? before->prev : parent->last;
    if ( child->prev != NULL ) {
        child->prev->next = child;
    } else {
        parent->first = child;
    }
    if ( before != NULL ) {
        before->prev = child;
    } else {
        parent->last = child;
    }
}

#define TOP( ps )       ((ps)->stack[(ps)->depth - 1])

static void active_clear_to_marker( PARSER *ps )
{
    while ( ps->nactive > 0 ) {
        ps->nactive--;
        if ( ps->active[ps->nactive] == NULL ) {
            break;
        }
    }
}

static void active_add( PARSER *ps, NODE *node )
{
    if ( ps->nactive == ACTIVE_MAX ) {
        mem_cpy( &ps->active[0], &ps->active[1], (ACTIVE_MAX - 1) * sizeof( NODE * ) );
        ps->nactive--;
    }
    ps->active[ps->nactive++] = node;
}

static void pop( PARSER *ps )
{
    NODE *node;

    if ( ps->depth <= 1 ) {
        return;                 /* <html> stays */
    }
    node = TOP( ps );
    ps->depth--;
    if ( node->tag == A_td || node->tag == A_th || node->tag == A_caption ) {
        active_clear_to_marker( ps );
    }
    if ( ps->svg_depth > ps->depth ) {
        ps->svg_depth = 0;
    }
}

static void pop_to( PARSER *ps, int depth )     /* until "depth" elements are open */
{
    while ( ps->depth > depth && ps->depth > 1 ) {
        pop( ps );
    }
}

/* where the open element of that name is in the stack, from 1; 0 when
   none is open this side of an element with one of "barrier"'s flags */
static int find_open( PARSER *ps, ATOM tag, unsigned int barrier )
{
    int index;

    for ( index = ps->depth - 1; index >= 0; index-- ) {
        if ( ps->stack[index]->tag == tag ) {
            return index + 1;
        }
        if ( FLAGS( ps->stack[index]->tag ) & barrier ) {
            return 0;
        }
    }
    return 0;
}

static int close_open( PARSER *ps, ATOM tag, unsigned int barrier )
{
    int where = find_open( ps, tag, barrier );

    if ( where == 0 ) {
        return 0;
    }
    pop_to( ps, where - 1 );
    return 1;
}

static void close_p( PARSER *ps )
{
    int index;

    /* a <button> stops the search as a cell does */
    for ( index = ps->depth - 1; index >= 0; index-- ) {
        ATOM tag = ps->stack[index]->tag;

        if ( tag == A_p ) {
            pop_to( ps, index );
            return;
        }
        if ( tag == A_button || (FLAGS( tag ) & TF_SCOPE) ) {
            return;
        }
    }
}

static NODE *element_new( PARSER *ps, ATOM tag, const ATTR *attrs, int nattrs )
{
    NODE *node = node_new( ps, NODE_ELEMENT );
    int   index;

    node->tag = tag;
    if ( nattrs > 0 ) {
        node->attrs = (ATTR *)arena_copy( ps->arena, attrs, (unsigned int)nattrs * sizeof( ATTR ) );
        node->nattrs = (uint16_t)nattrs;
    }
    for ( index = 0; index < nattrs; index++ ) {
        const char *value = attrs[index].value;

        if ( attrs[index].name == A_id && value[0] != 0 ) {
            node->id = atom_get( value, str_len( value ) );
        } else if ( attrs[index].name == A_class ) {
            ATOM         found[64];
            unsigned int count = 0;

            while ( *value != 0 ) {
                const char *start;

                while ( IS_SPACE( *value ) ) {
                    value++;
                }
                start = value;
                while ( *value != 0 && !IS_SPACE( *value ) ) {
                    value++;
                }
                if ( value > start && count < 64 ) {
                    ATOM atom = atom_get( start, (unsigned int)(value - start) );

                    if ( atom != 0 ) {
                        found[count++] = atom;
                    }
                }
            }
            if ( count > 0 ) {
                node->classes = (ATOM *)arena_copy( ps->arena, found, count * sizeof( ATOM ) );
                node->nclasses = (uint16_t)count;
            }
        }
    }
    return node;
}

/* A node put where the parser is: in the element on top of the stack,
   or - when that is a table, a section or a row, and the node is none
   of theirs - in front of the table. */
static void place( PARSER *ps, NODE *node )
{
    NODE *top = TOP( ps );

    if ( (FLAGS( top->tag ) & TF_TCONTEXT) &&
         !(node->type == NODE_ELEMENT &&
           ((FLAGS( node->tag ) & TF_TPART) || node->tag == A_script || node->tag == A_style ||
            node->tag == A_template || node->tag == A_form)) ) {
        int index;

        for ( index = ps->depth - 1; index > 0; index-- ) {
            if ( ps->stack[index]->tag == A_table ) {
                NODE *table = ps->stack[index];

                if ( table->parent != NULL ) {
                    node_insert( table->parent, node, table );
                    return;
                }
                break;
            }
        }
    }
    node_insert( top, node, NULL );
}

static void push( PARSER *ps, NODE *node )
{
    if ( ps->depth < STACK_MAX ) {
        ps->stack[ps->depth++] = node;
        if ( node->tag == A_td || node->tag == A_th || node->tag == A_caption ) {
            active_add( ps, NULL );
        }
    }
}

static void ensure_html( PARSER *ps )
{
    if ( ps->depth == 0 ) {
        NODE *html = element_new( ps, A_html, NULL, 0 );

        node_insert( ps->doc->root, html, NULL );
        ps->doc->html = html;
        ps->stack[ps->depth++] = html;
    }
}

static void ensure_head( PARSER *ps )
{
    ensure_html( ps );
    if ( ps->doc->head == NULL ) {
        NODE *head = element_new( ps, A_head, NULL, 0 );

        node_insert( ps->doc->html, head, NULL );
        ps->doc->head = head;
    }
}

static void ensure_body( PARSER *ps, const ATTR *attrs, int nattrs )
{
    NODE *body;

    if ( ps->body_started ) {
        return;
    }
    ensure_head( ps );
    pop_to( ps, 1 );
    body = element_new( ps, A_body, attrs, nattrs );
    node_insert( ps->doc->html, body, NULL );
    ps->doc->body = body;
    ps->stack[ps->depth++] = body;
    ps->body_started = 1;
}

/* the formatting elements the page has open that a closing block took
   off the stack, opened again here */
static void reconstruct( PARSER *ps )
{
    int first = ps->nactive, index, slot;

    while ( first > 0 && ps->active[first - 1] != NULL ) {
        first--;
    }
    for ( index = first; index < ps->nactive; index++ ) {
        NODE *old = ps->active[index], *copy;

        for ( slot = ps->depth - 1; slot >= 0; slot-- ) {
            if ( ps->stack[slot] == old ) {
                break;
            }
        }
        if ( slot >= 0 || ps->depth >= STACK_MAX ) {
            continue;
        }
        copy = node_new( ps, NODE_ELEMENT );
        copy->tag = old->tag;
        copy->attrs = old->attrs;
        copy->nattrs = old->nattrs;
        copy->classes = old->classes;
        copy->nclasses = old->nclasses;
        copy->id = old->id;
        place( ps, copy );
        ps->stack[ps->depth++] = copy;
        ps->active[index] = copy;
    }
}

static void merge_attrs( PARSER *ps, NODE *node, const ATTR *attrs, int nattrs )
{
    ATTR all[ATTR_MAX];
    int  count = node->nattrs, index, have;

    if ( count > ATTR_MAX ) {
        count = ATTR_MAX;
    }
    mem_cpy( all, node->attrs, (unsigned int)count * sizeof( ATTR ) );
    for ( index = 0; index < nattrs && count < ATTR_MAX; index++ ) {
        for ( have = 0; have < count; have++ ) {
            if ( all[have].name == attrs[index].name ) {
                break;
            }
        }
        if ( have == count ) {
            all[count++] = attrs[index];
        }
    }
    if ( count > node->nattrs ) {
        node->attrs = (ATTR *)arena_copy( ps->arena, all, (unsigned int)count * sizeof( ATTR ) );
        node->nattrs = (uint16_t)count;
    }
}

/* "len" bytes of text where the parser is.  "decode": with character
   references.  Line ends become '\n'. */
static void add_text( PARSER *ps, const char *text, unsigned int len, int decode )
{
    NODE        *node;
    char        *copy, *src, *dst, *stop;
    unsigned int index;
    int          blank = 1;

    if ( len == 0 ) {
        return;
    }
    for ( index = 0; index < len; index++ ) {
        if ( !IS_SPACE( text[index] ) ) {
            blank = 0;
            break;
        }
    }
    if ( !ps->body_started ) {
        /* white space between the head's tags is nothing; anything
           else starts the body */
        if ( blank ) {
            return;
        }
        ensure_body( ps, NULL, 0 );
    }
    if ( blank && (FLAGS( TOP( ps )->tag ) & TF_TCONTEXT) ) {
        return;
    }
    if ( !blank && ps->svg_depth == 0 && !(FLAGS( TOP( ps )->tag ) & (TF_RAW | TF_RCDATA)) ) {
        reconstruct( ps );
    }
    copy = (char *)arena_alloc( ps->arena, len + 1 );
    if ( decode ) {
        len = html_decode( text, len, copy, 0 );
    } else {
        mem_cpy( copy, text, len );
    }
    /* "\r\n" and a lone '\r' are '\n' */
    src = dst = copy;
    stop = copy + len;
    if ( ps->skip_newline && src < stop && (*src == '\n' || *src == '\r') ) {
        if ( *src == '\r' && src + 1 < stop && src[1] == '\n' ) {
            src++;
        }
        src++;
    }
    ps->skip_newline = 0;
    while ( src < stop ) {
        if ( *src == '\r' ) {
            *dst++ = '\n';
            src++;
            if ( src < stop && *src == '\n' ) {
                src++;
            }
        } else {
            *dst++ = *src++;
        }
    }
    *dst = 0;
    len = (unsigned int)(dst - copy);
    if ( len == 0 ) {
        return;
    }
    node = node_new( ps, NODE_TEXT );
    node->text = copy;
    node->len = len;
    if ( blank ) {
        node->flags |= NF_BLANK;
    }
    place( ps, node );
}

/* where "</name" next stands as an end tag, or "end" */
static const char *find_end_tag( const char *pos, const char *end, const char *name )
{
    unsigned int len = str_len( name );

    while ( pos + 2 + len <= end ) {
        if ( pos[0] == '<' && pos[1] == '/' && str_nicmp( pos + 2, name, len ) == 0 ) {
            const char *after = pos + 2 + len;

            if ( after == end || IS_SPACE( *after ) || *after == '>' || *after == '/' ) {
                return pos;
            }
        }
        pos++;
    }
    return end;
}

static void start_tag( PARSER *ps, ATOM tag, ATTR *attrs, int nattrs, int self_closing )
{
    unsigned int flags = FLAGS( tag );
    NODE        *node, *top;
    int          where;

    if ( tag == A_html ) {
        ensure_html( ps );
        merge_attrs( ps, ps->doc->html, attrs, nattrs );
        return;
    }
    if ( tag == A_head ) {
        if ( !ps->body_started ) {
            ensure_head( ps );
            merge_attrs( ps, ps->doc->head, attrs, nattrs );
            if ( ps->depth == 1 ) {
                ps->stack[ps->depth++] = ps->doc->head;
            }
        }
        return;
    }
    if ( tag == A_body ) {
        if ( ps->body_started ) {
            merge_attrs( ps, ps->doc->body, attrs, nattrs );
        } else {
            ensure_body( ps, attrs, nattrs );
        }
        return;
    }

    /* inside <svg> everything is the drawing's: kept as it is nested */
    if ( ps->svg_depth != 0 ) {
        node = element_new( ps, tag, attrs, nattrs );
        node_insert( TOP( ps ), node, NULL );
        if ( !self_closing ) {
            push( ps, node );
        }
        return;
    }

    if ( !ps->body_started ) {
        if ( flags & TF_HEAD ) {
            ensure_head( ps );
            if ( ps->depth == 1 ) {
                ps->stack[ps->depth++] = ps->doc->head;
            }
        } else {
            ensure_body( ps, NULL, 0 );
        }
    }

    /* what this tag closes */
    if ( flags & TF_CLOSE_P ) {
        close_p( ps );
    }
    top = TOP( ps );
    switch ( tag ) {
    case A_h1: case A_h2: case A_h3: case A_h4: case A_h5: case A_h6:
        if ( top->tag >= A_h1 && top->tag <= A_h6 ) {
            pop( ps );
        }
        break;
    case A_li:
        for ( where = ps->depth - 1; where > 0; where-- ) {
            ATOM open = ps->stack[where]->tag;

            if ( open == A_li ) {
                pop_to( ps, where );
                break;
            }
            if ( (FLAGS( open ) & TF_SPECIAL) && open != A_address && open != A_div && open != A_p ) {
                break;
            }
        }
        break;
    case A_dd: case A_dt:
        for ( where = ps->depth - 1; where > 0; where-- ) {
            ATOM open = ps->stack[where]->tag;

            if ( open == A_dd || open == A_dt ) {
                pop_to( ps, where );
                break;
            }
            if ( (FLAGS( open ) & TF_SPECIAL) && open != A_address && open != A_div && open != A_p ) {
                break;
            }
        }
        break;
    case A_option:
        if ( top->tag == A_option ) {
            pop( ps );
        }
        break;
    case A_optgroup:
        if ( top->tag == A_option ) {
            pop( ps );
        }
        if ( TOP( ps )->tag == A_optgroup ) {
            pop( ps );
        }
        break;
    case A_a:
        where = find_open( ps, A_a, TF_SCOPE );
        if ( where != 0 ) {
            int index;

            for ( index = 0; index < ps->nactive; index++ ) {
                if ( ps->active[index] == ps->stack[where - 1] ) {
                    mem_cpy( &ps->active[index], &ps->active[index + 1],
                             (unsigned int)(ps->nactive - index - 1) * sizeof( NODE * ) );
                    ps->nactive--;
                    break;
                }
            }
            pop_to( ps, where - 1 );
        }
        break;
    case A_button:
        close_open( ps, A_button, TF_SCOPE );
        break;
    case A_select:
        close_open( ps, A_select, TF_SCOPE );
        break;
    case A_input: case A_textarea:
        if ( find_open( ps, A_select, TF_SCOPE ) ) {
            close_open( ps, A_select, TF_SCOPE );
        }
        break;
    case A_form:
        if ( ps->form != NULL ) {
            return;             /* a form in a form is not one */
        }
        break;
    case A_caption: case A_colgroup: case A_tbody: case A_thead: case A_tfoot:
        if ( find_open( ps, A_table, 0 ) == 0 ) {
            return;             /* no table: the tag means nothing */
        }
        while ( ps->depth > 1 && TOP( ps )->tag != A_table ) {
            pop( ps );
        }
        break;
    case A_col:
        if ( find_open( ps, A_table, 0 ) == 0 ) {
            return;
        }
        while ( ps->depth > 1 && TOP( ps )->tag != A_table && TOP( ps )->tag != A_colgroup ) {
            pop( ps );
        }
        break;
    case A_tr:
        if ( find_open( ps, A_table, 0 ) == 0 ) {
            return;
        }
        while ( ps->depth > 1 && TOP( ps )->tag != A_table && TOP( ps )->tag != A_tbody &&
                TOP( ps )->tag != A_thead && TOP( ps )->tag != A_tfoot ) {
            pop( ps );
        }
        if ( TOP( ps )->tag == A_table ) {
            node = element_new( ps, A_tbody, NULL, 0 );
            node_insert( TOP( ps ), node, NULL );
            push( ps, node );
        }
        break;
    case A_td: case A_th:
        if ( find_open( ps, A_table, 0 ) == 0 ) {
            return;
        }
        while ( ps->depth > 1 && !(FLAGS( TOP( ps )->tag ) & TF_TCONTEXT) ) {
            pop( ps );
        }
        if ( TOP( ps )->tag == A_table ) {
            node = element_new( ps, A_tbody, NULL, 0 );
            node_insert( TOP( ps ), node, NULL );
            push( ps, node );
        }
        if ( TOP( ps )->tag != A_tr ) {
            node = element_new( ps, A_tr, NULL, 0 );
            node_insert( TOP( ps ), node, NULL );
            push( ps, node );
        }
        break;
    default:
        break;
    }

    if ( tag == A_img || tag == A_br || tag == A_input || tag == A_span || tag == A_select ||
         tag == A_button || tag == A_label || (flags & TF_FORMAT) ||
         !(flags & (TF_SPECIAL | TF_TPART)) ) {
        if ( ps->body_started && !(FLAGS( TOP( ps )->tag ) & TF_TCONTEXT) ) {
            reconstruct( ps );
        }
    }

    node = element_new( ps, tag, attrs, nattrs );
    if ( tag == A_form ) {
        ps->form = node;
    }
    if ( tag == A_form && (FLAGS( TOP( ps )->tag ) & TF_TCONTEXT) ) {
        /* a form between a table's rows holds nothing; its controls
           are found by what the parser remembers */
        node_insert( TOP( ps ), node, NULL );
        return;
    }
    place( ps, node );
    if ( tag == A_input || tag == A_button || tag == A_select || tag == A_textarea ) {
        node->form = ps->form;
    }

    if ( tag == A_svg || tag == A_math ) {
        if ( !self_closing ) {
            push( ps, node );
            ps->svg_depth = ps->depth;
        }
        return;
    }
    if ( flags & TF_VOID ) {
        return;
    }
    if ( flags & (TF_RAW | TF_RCDATA) ) {
        const char *stop = find_end_tag( ps->pos, ps->end, atom_text( tag ) );
        NODE       *text;
        unsigned int len;

        if ( tag == A_textarea && ps->pos < stop && (*ps->pos == '\n' || *ps->pos == '\r') ) {
            ps->pos += (*ps->pos == '\r' && ps->pos + 1 < stop && ps->pos[1] == '\n') ? 2 : 1;
        }
        len = (unsigned int)(stop - ps->pos);
        if ( len > 0 ) {
            char *copy = (char *)arena_alloc( ps->arena, len + 1 );

            if ( flags & TF_RCDATA ) {
                len = html_decode( ps->pos, len, copy, 0 );
            } else {
                mem_cpy( copy, ps->pos, len );
            }
            copy[len] = 0;
            text = node_new( ps, NODE_TEXT );
            text->text = copy;
            text->len = len;
            node_insert( node, text, NULL );
        }
        ps->pos = stop;
        while ( ps->pos < ps->end && *ps->pos != '>' ) {
            ps->pos++;
        }
        if ( ps->pos < ps->end ) {
            ps->pos++;
        }
        return;
    }
    if ( tag == A_plaintext ) {
        push( ps, node );
        add_text( ps, ps->pos, (unsigned int)(ps->end - ps->pos), 0 );
        ps->pos = ps->end;
        return;
    }
    push( ps, node );
    if ( flags & TF_FORMAT ) {
        active_add( ps, node );
    }
    if ( tag == A_pre || tag == A_listing ) {
        ps->skip_newline = 1;
    }
}

static void end_tag( PARSER *ps, ATOM tag )
{
    unsigned int flags = FLAGS( tag );
    int          where, index;

    if ( ps->depth == 0 ) {
        return;
    }
    if ( ps->svg_depth != 0 ) {
        /* the drawing's own tags close by name; </svg> ends it */
        for ( where = ps->depth; where >= ps->svg_depth; where-- ) {
            if ( ps->stack[where - 1]->tag == tag ) {
                pop_to( ps, where - 1 );
                return;
            }
        }
        return;
    }
    switch ( tag ) {
    case A_html: case A_body:
        return;                 /* what follows still belongs to the page */
    case A_head:
        if ( !ps->body_started && ps->depth > 1 ) {
            pop_to( ps, 1 );
        }
        return;
    case A_br:
        start_tag( ps, A_br, NULL, 0, 0 );
        return;
    case A_p:
        if ( !ps->body_started ) {
            ensure_body( ps, NULL, 0 );
        }
        for ( where = ps->depth - 1; where >= 0; where-- ) {
            ATOM open = ps->stack[where]->tag;

            if ( open == A_p ) {
                pop_to( ps, where );
                return;
            }
            if ( open == A_button || (FLAGS( open ) & TF_SCOPE) ) {
                break;
            }
        }
        start_tag( ps, A_p, NULL, 0, 0 );       /* "</p>" alone is an empty paragraph */
        close_p( ps );
        return;
    case A_h1: case A_h2: case A_h3: case A_h4: case A_h5: case A_h6:
        for ( where = ps->depth - 1; where >= 0; where-- ) {
            ATOM open = ps->stack[where]->tag;

            if ( open >= A_h1 && open <= A_h6 ) {
                pop_to( ps, where );
                return;
            }
            if ( FLAGS( open ) & TF_SCOPE ) {
                return;
            }
        }
        return;
    case A_form:
        ps->form = NULL;
        close_open( ps, A_form, TF_SCOPE );
        return;
    case A_table: case A_tbody: case A_thead: case A_tfoot: case A_tr: case A_td: case A_th:
    case A_caption: case A_colgroup:
        if ( tag == A_table ) {
            close_open( ps, A_table, 0 );
        } else {
            /* this side of the nearest table */
            for ( where = ps->depth - 1; where >= 0; where-- ) {
                if ( ps->stack[where]->tag == tag ) {
                    pop_to( ps, where );
                    return;
                }
                if ( ps->stack[where]->tag == A_table ) {
                    return;
                }
            }
        }
        return;
    default:
        break;
    }
    if ( flags & TF_FORMAT ) {
        /* the one the page opened last: off the list, and closed if
           it is still open */
        for ( index = ps->nactive - 1; index >= 0; index-- ) {
            if ( ps->active[index] == NULL ) {
                break;
            }
            if ( ps->active[index]->tag == tag ) {
                NODE *node = ps->active[index];

                mem_cpy( &ps->active[index], &ps->active[index + 1],
                         (unsigned int)(ps->nactive - index - 1) * sizeof( NODE * ) );
                ps->nactive--;
                for ( where = ps->depth - 1; where > 0; where-- ) {
                    if ( ps->stack[where] == node ) {
                        pop_to( ps, where );
                        break;
                    }
                    if ( FLAGS( ps->stack[where]->tag ) & TF_SCOPE ) {
                        break;
                    }
                }
                return;
            }
        }
        close_open( ps, tag, TF_SCOPE );
        return;
    }
    close_open( ps, tag, (flags & TF_SPECIAL) ? TF_SCOPE : TF_SPECIAL );
}

/* a tag at ps->pos, which is the '<'.  0 when it is not one after all
   and the '<' is text. */
static int read_tag( PARSER *ps )
{
    const char *pos = ps->pos + 1, *end = ps->end, *name;
    ATTR        attrs[ATTR_MAX];
    int         nattrs = 0, closing = 0, self_closing = 0;
    ATOM        tag;

    ps->skip_newline = 0;
    if ( pos < end && *pos == '/' ) {
        closing = 1;
        pos++;
    }
    if ( pos >= end || !IS_ALPHA( *pos ) ) {
        if ( closing ) {
            /* "</>" and "</ 3>" are comments of a kind */
            while ( pos < end && *pos != '>' ) {
                pos++;
            }
            ps->pos = pos < end ? pos + 1 : end;
            return 1;
        }
        return 0;
    }
    name = pos;
    while ( pos < end && !IS_SPACE( *pos ) && *pos != '>' && *pos != '/' ) {
        pos++;
    }
    tag = atom_lower( name, (unsigned int)(pos - name) );
    if ( tag == 0 ) {
        tag = A_span;           /* the table of names is full: something harmless */
    }
    if ( pos - name == 5 && str_nicmp( name, "image", 5 ) == 0 ) {
        tag = A_img;
    }

    for ( ;; ) {
        const char *attr_name, *value = "";
        unsigned int name_len, value_len = 0;
        ATOM         attr_atom;
        int          have;

        while ( pos < end && (IS_SPACE( *pos ) || *pos == '/') ) {
            if ( *pos == '/' && pos + 1 < end && pos[1] == '>' ) {
                self_closing = 1;
            }
            pos++;
        }
        if ( pos >= end || *pos == '>' ) {
            break;
        }
        attr_name = pos;
        if ( *pos == '=' ) {
            pos++;              /* a name may begin with one */
        }
        while ( pos < end && !IS_SPACE( *pos ) && *pos != '=' && *pos != '>' && *pos != '/' ) {
            pos++;
        }
        name_len = (unsigned int)(pos - attr_name);
        while ( pos < end && IS_SPACE( *pos ) ) {
            pos++;
        }
        if ( pos < end && *pos == '=' ) {
            pos++;
            while ( pos < end && IS_SPACE( *pos ) ) {
                pos++;
            }
            if ( pos < end && (*pos == '"' || *pos == '\'') ) {
                char quote = *pos++;

                value = pos;
                while ( pos < end && *pos != quote ) {
                    pos++;
                }
                value_len = (unsigned int)(pos - value);
                if ( pos < end ) {
                    pos++;
                }
            } else {
                value = pos;
                while ( pos < end && !IS_SPACE( *pos ) && *pos != '>' ) {
                    pos++;
                }
                value_len = (unsigned int)(pos - value);
            }
        }
        if ( closing || name_len == 0 ) {
            continue;
        }
        attr_atom = atom_lower( attr_name, name_len );
        for ( have = 0; have < nattrs; have++ ) {
            if ( attrs[have].name == attr_atom ) {
                break;
            }
        }
        if ( attr_atom != 0 && have == nattrs && nattrs < ATTR_MAX ) {
            char *copy = (char *)arena_alloc( ps->arena, value_len + 1 );

            copy[html_decode( value, value_len, copy, 1 )] = 0;
            attrs[nattrs].name = attr_atom;
            attrs[nattrs].value = copy;
            nattrs++;
        }
    }
    ps->pos = pos < end ? pos + 1 : end;
    if ( closing ) {
        end_tag( ps, tag );
    } else {
        start_tag( ps, tag, attrs, nattrs, self_closing );
    }
    return 1;
}

/* a title as one line: the blanks at its ends gone, and each run of
   blanks inside it one space */
static const char *title_of( ARENA *arena, const char *text )
{
    char        *copy = (char *)arena_alloc( arena, str_len( text ) + 1 );
    unsigned int used = 0;

    for ( ; *text != 0; text++ ) {
        if ( !IS_SPACE( *text ) ) {
            copy[used++] = *text;
        } else if ( used > 0 && copy[used - 1] != ' ' ) {
            copy[used++] = ' ';
        }
    }
    if ( used > 0 && copy[used - 1] == ' ' ) {
        used--;
    }
    copy[used] = 0;
    return copy;
}

DOC *html_parse( const char *text, unsigned int len, ARENA **arena_out )
{
    ARENA  *arena = arena_new( 32768 );
    PARSER *ps;
    DOC    *doc;
    NODE   *node;

    *arena_out = arena;
    flags_init();
    doc = (DOC *)arena_alloc( arena, sizeof( DOC ) );
    doc->arena = arena;
    ps = (PARSER *)arena_alloc( arena, sizeof( PARSER ) );
    ps->doc = doc;
    ps->arena = arena;
    ps->pos = text;
    ps->end = text + len;
    doc->root = node_new( ps, NODE_DOCUMENT );

    /* a byte order mark is not text */
    if ( len >= 3 && (uint8_t)text[0] == 0xEF && (uint8_t)text[1] == 0xBB && (uint8_t)text[2] == 0xBF ) {
        ps->pos += 3;
    }

    while ( ps->pos < ps->end ) {
        const char *pos = ps->pos, *end = ps->end, *mark;

        if ( *pos != '<' ) {
            mark = pos;
            while ( mark < end && *mark != '<' ) {
                mark++;
            }
            ps->pos = mark;
            add_text( ps, pos, (unsigned int)(mark - pos), 1 );
            continue;
        }
        if ( end - pos >= 4 && pos[1] == '!' && pos[2] == '-' && pos[3] == '-' ) {
            /* a comment: to "-->", and "<!-->" is one whole */
            mark = pos + 4;
            if ( mark < end && *mark == '>' ) {
                ps->pos = mark + 1;
                continue;
            }
            while ( mark + 2 < end && !(mark[0] == '-' && mark[1] == '-' && mark[2] == '>') ) {
                mark++;
            }
            ps->pos = mark + 2 < end ? mark + 3 : end;
            continue;
        }
        if ( end - pos >= 2 && (pos[1] == '!' || pos[1] == '?') ) {
            if ( end - pos >= 9 && str_nicmp( pos + 2, "doctype", 7 ) == 0 ) {
                doc->has_doctype = 1;
            }
            mark = pos + 2;
            while ( mark < end && *mark != '>' ) {
                mark++;
            }
            ps->pos = mark < end ? mark + 1 : end;
            continue;
        }
        if ( !read_tag( ps ) ) {
            /* a '<' that begins no tag is a character */
            mark = pos + 1;
            while ( mark < end && *mark != '<' ) {
                mark++;
            }
            ps->pos = mark;
            add_text( ps, pos, (unsigned int)(mark - pos), 1 );
        }
    }
    ensure_body( ps, NULL, 0 );

    /* the title, the base, and each element's place among its parent's */
    for ( node = doc->root; node != NULL; node = node_after( node, doc->root ) ) {
        if ( node->type != NODE_ELEMENT ) {
            continue;
        }
        if ( node->parent != NULL ) {
            NODE *before = node->prev;

            while ( before != NULL && before->type != NODE_ELEMENT ) {
                before = before->prev;
            }
            node->index = (uint16_t)(before != NULL ? (before->index < 0xFFFF ? before->index + 1 : 0xFFFF) : 1);
        }
        if ( node->tag == A_title && doc->title == NULL && node->first != NULL && node->first->type == NODE_TEXT &&
             node_ancestor( node, A_svg ) == NULL ) {
            doc->title = title_of( arena, node->first->text );
        } else if ( node->tag == A_base && doc->base == NULL ) {
            doc->base = node_attr( node, A_href );
        }
    }
    return doc;
}

/* ------------------------------------------------------------------ */
/* reading the tree                                                    */
/* ------------------------------------------------------------------ */
const char *node_attr( const NODE *node, ATOM name )
{
    unsigned int index;

    for ( index = 0; index < node->nattrs; index++ ) {
        if ( node->attrs[index].name == name ) {
            return node->attrs[index].value;
        }
    }
    return NULL;
}

int node_has_attr( const NODE *node, ATOM name )
{
    return node_attr( node, name ) != NULL;
}

int node_has_class( const NODE *node, ATOM name )
{
    unsigned int index;

    for ( index = 0; index < node->nclasses; index++ ) {
        if ( node->classes[index] == name ) {
            return 1;
        }
    }
    return 0;
}

int node_attr_int( const NODE *node, ATOM name, int fallback )
{
    const char *value = node_attr( node, name );
    int         number = 0, digits = 0, negative = 0;

    if ( value == NULL ) {
        return fallback;
    }
    while ( IS_SPACE( *value ) ) {
        value++;
    }
    if ( *value == '-' || *value == '+' ) {
        negative = *value == '-';
        value++;
    }
    while ( IS_DIGIT( *value ) ) {
        if ( number < 10000000L ) {
            number = number * 10 + (*value - '0');
        }
        value++;
        digits++;
    }
    if ( digits == 0 ) {
        return fallback;
    }
    return negative ? -number : number;
}

NODE *node_skip( NODE *node, const NODE *top )
{
    while ( node != NULL && node != top ) {
        if ( node->next != NULL ) {
            return node->next;
        }
        node = node->parent;
    }
    return NULL;
}

NODE *node_after( NODE *node, const NODE *top )
{
    if ( node->first != NULL ) {
        return node->first;
    }
    return node_skip( node, top );
}

NODE *node_ancestor( NODE *node, ATOM tag )
{
    while ( node != NULL ) {
        if ( node->type == NODE_ELEMENT && node->tag == tag ) {
            return node;
        }
        node = node->parent;
    }
    return NULL;
}

NODE *node_child( NODE *node, ATOM tag )
{
    NODE *child;

    for ( child = node->first; child != NULL; child = child->next ) {
        if ( child->type == NODE_ELEMENT && child->tag == tag ) {
            return child;
        }
    }
    return NULL;
}

void node_text( const NODE *node, BUF *out )
{
    NODE *walk = (NODE *)node;

    while ( walk != NULL ) {
        if ( walk->type == NODE_TEXT ) {
            buf_put( out, walk->text, walk->len );
        }
        walk = node_after( walk, node );
    }
}
