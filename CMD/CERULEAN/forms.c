/*
 * FORMS.C - what the user has put in a page's forms, and a form sent
 * (FORMS.H).
 *
 * WHAT A FORM SENDS is its controls' names and values in the order the
 * page has them: every field, the boxes and option buttons that are
 * set, each list's entry, and the button that was pressed - nothing
 * that is disabled or has no name.  They go in the address after a
 * "?" (method GET), or in the request's body (POST), packed the way
 * the form's "enctype" asks: name=value&name=value with %XX for what
 * is not a letter or a digit, or "multipart/form-data", each value a
 * part between lines that occur nowhere in the values.
 */
#include "forms.h"
#include "url.h"

#define BOUNDARY_TRIES  8

/* ------------------------------------------------------------------ */
/* what a control is                                                   */
/* ------------------------------------------------------------------ */
int form_kind( const NODE *node )
{
    static const struct {
        const char *type;
        int         kind;
    } kinds[] = {
        { "hidden", FK_HIDDEN }, { "checkbox", FK_CHECK }, { "radio", FK_RADIO }, { "submit", FK_SUBMIT },
        { "image", FK_IMAGE }, { "reset", FK_RESET }, { "button", FK_PLAIN }, { "file", FK_FILE }
    };
    const char  *type;
    unsigned int index;

    if ( node == NULL || node->type != NODE_ELEMENT ) {
        return FK_NONE;
    }
    type = node_attr( node, A_type );
    switch ( node->tag ) {
    case A_textarea:
        return FK_AREA;
    case A_select:
        return FK_SELECT;
    case A_button:
        if ( type != NULL && str_ieq( type, "reset" ) ) {
            return FK_RESET;
        }
        return type != NULL && str_ieq( type, "button" ) ? FK_PLAIN : FK_SUBMIT;
    case A_input:
        for ( index = 0; type != NULL && index < sizeof( kinds ) / sizeof( kinds[0] ); index++ ) {
            if ( str_ieq( type, kinds[index].type ) ) {
                return kinds[index].kind;
            }
        }
        return FK_FIELD;
    }
    return FK_NONE;
}

int form_disabled( const NODE *node )
{
    return node_has_attr( node, A_disabled );
}

int form_secret( const NODE *node )
{
    const char *type = node->tag == A_input ? node_attr( node, A_type ) : NULL;

    return type != NULL && str_ieq( type, "password" );
}

/* a kind the user can do something to */
static int usable( const NODE *node )
{
    int kind = form_kind( node );

    return kind != FK_NONE && kind != FK_HIDDEN && !form_disabled( node );
}

NODE *form_control_of( NODE *node, NODE *root )
{
    NODE       *walk, *inner;
    const char *wanted;

    for ( walk = node; walk != NULL; walk = walk->parent ) {
        if ( walk->type != NODE_ELEMENT ) {
            continue;
        }
        if ( form_kind( walk ) != FK_NONE ) {
            return usable( walk ) ? walk : NULL;
        }
        if ( walk->tag != A_label ) {
            continue;
        }
        /* a label: the control its "for" names, or the first one inside it */
        wanted = node_attr( walk, A_for_attr );
        if ( wanted != NULL && wanted[0] != 0 ) {
            ATOM id = atom_find( wanted, str_len( wanted ) );

            for ( inner = root; id != 0 && inner != NULL; inner = node_after( inner, root ) ) {
                if ( inner->type == NODE_ELEMENT && inner->id == id ) {
                    return usable( inner ) ? inner : NULL;
                }
            }
            return NULL;
        }
        for ( inner = node_after( walk, walk ); inner != NULL; inner = node_after( inner, walk ) ) {
            if ( usable( inner ) ) {
                return inner;
            }
        }
        return NULL;
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* a control's own record                                              */
/* ------------------------------------------------------------------ */

/* the buffer ends in a NUL that is not counted: 0 when there is no memory */
static int text_end( BUF *text )
{
    if ( !buf_room( text, 1 ) ) {
        return 0;
    }
    text->data[text->len] = 0;
    return 1;
}

CONTROL *form_control( CONTROL **list, NODE *node )
{
    CONTROL     *ctl = (CONTROL *)node->control;
    const char  *start;
    unsigned int from, to;
    int          kind = form_kind( node );

    if ( ctl != NULL ) {
        return ctl;
    }
    if ( kind != FK_FIELD && kind != FK_AREA && kind != FK_SELECT ) {
        return NULL;
    }
    ctl = (CONTROL *)try_alloc( sizeof( CONTROL ) );
    if ( ctl == NULL ) {
        return NULL;
    }
    mem_set( ctl, 0, sizeof( CONTROL ) );
    buf_init( &ctl->text );
    ctl->node = node;
    if ( kind == FK_FIELD ) {
        start = node_attr( node, A_value );
        if ( start != NULL ) {
            buf_put( &ctl->text, start, utf8_fit( start, str_len( start ), FIELD_MOST ) );
        }
    } else if ( kind == FK_AREA ) {
        node_text( node, &ctl->text );
        /* a line is ended by one character here (the line end right
           after the tag is gone already: HTML.C) */
        for ( from = to = 0; from < ctl->text.len; from++ ) {
            if ( ctl->text.data[from] != '\r' ) {
                ctl->text.data[to++] = ctl->text.data[from];
            }
        }
        ctl->text.len = utf8_fit( (const char *)ctl->text.data, to, FIELD_MOST );
    }
    if ( ctl->text.failed || !text_end( &ctl->text ) ) {
        buf_free( &ctl->text );
        xfree( ctl );
        return NULL;
    }
    ctl->caret = ctl->text.len;
    ctl->next = *list;
    *list = ctl;
    node->control = ctl;
    return ctl;
}

static void control_free( CONTROL **list, CONTROL *ctl )
{
    CONTROL **link;

    for ( link = list; *link != NULL; link = &(*link)->next ) {
        if ( *link == ctl ) {
            *link = ctl->next;
            break;
        }
    }
    ctl->node->control = NULL;
    buf_free( &ctl->text );
    xfree( ctl );
}

void forms_free( CONTROL **list )
{
    while ( *list != NULL ) {
        control_free( list, *list );
    }
}

/* ------------------------------------------------------------------ */
/* what a control says now                                             */
/* ------------------------------------------------------------------ */
const char *form_text( const NODE *node, unsigned int *len )
{
    const CONTROL *ctl = (const CONTROL *)node->control;
    const char    *text;
    int            kind = form_kind( node );

    *len = 0;
    if ( kind != FK_FIELD && kind != FK_AREA ) {
        return NULL;
    }
    if ( ctl != NULL ) {
        *len = ctl->text.len;
        return (const char *)ctl->text.data;
    }
    if ( kind == FK_AREA ) {
        return NULL;
    }
    text = node_attr( node, A_value );
    if ( text == NULL ) {
        return "";
    }
    *len = utf8_fit( text, str_len( text ), FIELD_MOST );
    return text;
}

int form_checked( const NODE *node )
{
    return (node->flags & NF_CHECK_SET) ? (node->flags & NF_CHECKED) != 0 : node_has_attr( node, A_checked );
}

const NODE *form_chosen( const NODE *select )
{
    const CONTROL *ctl = (const CONTROL *)select->control;
    NODE          *walk, *first = NULL;

    if ( ctl != NULL && ctl->chosen != NULL ) {
        return ctl->chosen;
    }
    for ( walk = node_after( (NODE *)select, select ); walk != NULL; walk = node_after( walk, select ) ) {
        if ( walk->type == NODE_ELEMENT && walk->tag == A_option ) {
            if ( node_has_attr( walk, A_selected ) ) {
                return walk;
            }
            if ( first == NULL ) {
                first = walk;
            }
        }
    }
    return first;
}

/* text as one line: no blanks at its ends, one space for each run inside */
static void one_line( BUF *text, unsigned int from )
{
    unsigned int at, to = from;

    for ( at = from; at < text->len; at++ ) {
        if ( !IS_SPACE( text->data[at] ) ) {
            text->data[to++] = text->data[at];
        } else if ( to > from && text->data[to - 1] != ' ' ) {
            text->data[to++] = ' ';
        }
    }
    if ( to > from && text->data[to - 1] == ' ' ) {
        to--;
    }
    text->len = to;
}

void form_option_label( const NODE *option, BUF *out )
{
    const char  *label = node_attr( option, A_label );
    unsigned int from = out->len;

    if ( label != NULL && label[0] != 0 ) {
        buf_puts( out, label );
    } else {
        node_text( option, out );
    }
    one_line( out, from );
}

/* ------------------------------------------------------------------ */
/* the user's doings                                                   */
/* ------------------------------------------------------------------ */
int form_insert( CONTROL *ctl, const char *utf8, unsigned int len )
{
    BUF         *text = &ctl->text;
    int          most = node_attr_int( ctl->node, A_maxlength, -1 );
    unsigned int at;

    if ( len == 0 || len > FIELD_MOST || text->len > FIELD_MOST - len || node_has_attr( ctl->node, A_readonly ) ) {
        return 0;
    }
    if ( most >= 0 && utf8_count( (const char *)text->data, text->len ) + utf8_count( utf8, len ) > (unsigned int)most ) {
        return 0;
    }
    if ( !buf_room( text, len + 1 ) ) {
        text->failed = 0;               /* what is there stays as it was */
        return 0;
    }
    for ( at = text->len; at > ctl->caret; at-- ) {
        text->data[at + len - 1] = text->data[at - 1];
    }
    mem_cpy( text->data + ctl->caret, utf8, len );
    text->len += len;
    text->data[text->len] = 0;
    ctl->caret += len;
    return 1;
}

/* the start of the character before "at", and of the one after */
static unsigned int char_before( const BUF *text, unsigned int at )
{
    if ( at > 0 ) {
        at--;
        while ( at > 0 && (text->data[at] & 0xC0) == 0x80 ) {
            at--;
        }
    }
    return at;
}

static unsigned int char_after( const BUF *text, unsigned int at )
{
    if ( at < text->len ) {
        at++;
        while ( at < text->len && (text->data[at] & 0xC0) == 0x80 ) {
            at++;
        }
    }
    return at;
}

static void cut( CONTROL *ctl, unsigned int from, unsigned int to )
{
    BUF         *text = &ctl->text;
    unsigned int at;

    for ( at = to; at <= text->len; at++ ) {    /* the NUL goes along */
        text->data[from + (at - to)] = text->data[at];
    }
    text->len -= to - from;
    ctl->caret = from;
}

int form_move( CONTROL *ctl, int how )
{
    const BUF   *text = &ctl->text;
    unsigned int was = ctl->caret, at = was;

    if ( (how == FM_BACK || how == FM_DELETE) && node_has_attr( ctl->node, A_readonly ) ) {
        return 0;
    }
    switch ( how ) {
    case FM_LEFT:
        ctl->caret = char_before( text, at );
        break;
    case FM_RIGHT:
        ctl->caret = char_after( text, at );
        break;
    case FM_HOME:
        while ( at > 0 && text->data[at - 1] != '\n' ) {
            at--;
        }
        ctl->caret = at;
        break;
    case FM_END:
        while ( at < text->len && text->data[at] != '\n' ) {
            at++;
        }
        ctl->caret = at;
        break;
    case FM_BACK:
        if ( at == 0 ) {
            return 0;
        }
        cut( ctl, char_before( text, at ), at );
        return 1;
    case FM_DELETE:
        if ( at >= text->len ) {
            return 0;
        }
        cut( ctl, at, char_after( text, at ) );
        return 1;
    }
    return ctl->caret != was;
}

int form_click( NODE *node, NODE *root )
{
    const char *name, *other;
    NODE       *walk;

    switch ( form_kind( node ) ) {
    case FK_CHECK:
        node->flags = (uint8_t)(form_checked( node ) ? (node->flags | NF_CHECK_SET) & ~NF_CHECKED
                                                     : node->flags | NF_CHECK_SET | NF_CHECKED);
        return 1;
    case FK_RADIO:
        if ( form_checked( node ) ) {
            return 0;
        }
        /* the others of its name in its form go out */
        name = node_attr( node, A_name );
        for ( walk = root; name != NULL && walk != NULL; walk = node_after( walk, root ) ) {
            if ( walk != node && form_kind( walk ) == FK_RADIO && walk->form == node->form ) {
                other = node_attr( walk, A_name );
                if ( other != NULL && str_cmp( other, name ) == 0 ) {
                    walk->flags = (uint8_t)((walk->flags | NF_CHECK_SET) & ~NF_CHECKED);
                }
            }
        }
        node->flags |= NF_CHECK_SET | NF_CHECKED;
        return 1;
    }
    return 0;
}

int form_choose( CONTROL **list, NODE *select, NODE *option )
{
    CONTROL *ctl = form_control( list, select );

    if ( ctl == NULL || form_chosen( select ) == option ) {
        return 0;
    }
    ctl->chosen = option;
    return 1;
}

void form_reset( CONTROL **list, NODE *form, NODE *root )
{
    NODE *walk;

    for ( walk = root; walk != NULL; walk = node_after( walk, root ) ) {
        if ( walk->type == NODE_ELEMENT && walk->form == form && form_kind( walk ) != FK_NONE ) {
            walk->flags &= (uint8_t)~(NF_CHECK_SET | NF_CHECKED);
            if ( walk->control != NULL ) {
                control_free( list, (CONTROL *)walk->control );
            }
        }
    }
}

NODE *form_next_field( NODE *root, NODE *from, int back )
{
    NODE *walk, *first = NULL, *last = NULL, *before = NULL, *after = NULL;
    int   passed = 0;

    for ( walk = root; walk != NULL; walk = node_after( walk, root ) ) {
        int kind = form_kind( walk );

        if ( walk == from ) {
            passed = 1;
            continue;
        }
        if ( (kind != FK_FIELD && kind != FK_AREA) || form_disabled( walk ) || walk->box == NULL ) {
            continue;
        }
        if ( first == NULL ) {
            first = walk;
        }
        last = walk;
        if ( !passed ) {
            before = walk;
        } else if ( after == NULL ) {
            after = walk;
        }
    }
    if ( back ) {
        return before != NULL ? before : last;
    }
    return after != NULL ? after : first;
}

/* ------------------------------------------------------------------ */
/* a form sent                                                         */
/* ------------------------------------------------------------------ */
typedef struct {
    BUF         data;
    int         parts;          /* multipart/form-data */
    char        boundary[40];
    int         clash;          /* a value has the boundary in it */
} SENDING;

/* a name between quotes, as a part's heading has it */
static void part_name( BUF *out, const char *name )
{
    for ( ; *name != 0; name++ ) {
        if ( *name == '"' ) {
            buf_puts( out, "%22" );
        } else if ( *name == '\r' ) {
            buf_puts( out, "%0D" );
        } else if ( *name == '\n' ) {
            buf_puts( out, "%0A" );
        } else {
            buf_putc( out, *name );
        }
    }
}

/* one name and its value; line ends in the value go out as CR LF */
static void pair_put( SENDING *send, const char *name, const char *value, unsigned int len )
{
    BUF          lines;
    unsigned int at;

    buf_init( &lines );
    for ( at = 0; at < len; at++ ) {
        if ( value[at] == '\n' ) {
            buf_putc( &lines, '\r' );
        }
        if ( value[at] != '\r' ) {
            buf_putc( &lines, value[at] );
        }
    }
    if ( lines.failed ) {
        send->data.failed = 1;
    } else if ( send->parts ) {
        if ( lines.len > 0 && mem_find( lines.data, lines.len, send->boundary ) >= 0 ) {
            send->clash = 1;
        }
        buf_puts( &send->data, "--" );
        buf_puts( &send->data, send->boundary );
        buf_puts( &send->data, "\r\nContent-Disposition: form-data; name=\"" );
        part_name( &send->data, name );
        buf_puts( &send->data, "\"\r\n\r\n" );
        buf_put( &send->data, lines.data, lines.len );
        buf_puts( &send->data, "\r\n" );
    } else {
        if ( send->data.len > 0 ) {
            buf_putc( &send->data, '&' );
        }
        url_form_put( &send->data, name, str_len( name ) );
        buf_putc( &send->data, '=' );
        url_form_put( &send->data, (const char *)lines.data, lines.len );
    }
    buf_free( &lines );
}

/* every control of the form that has something to say */
static void gather( SENDING *send, NODE *form, NODE *button, NODE *root, int x, int y )
{
    NODE        *walk;
    const NODE  *option;
    const char  *name, *value;
    unsigned int len;
    char         point[16], axis[264];
    BUF          text;

    for ( walk = root; walk != NULL; walk = node_after( walk, root ) ) {
        int kind = form_kind( walk );

        if ( kind == FK_NONE || walk->form != form || form_disabled( walk ) ) {
            continue;
        }
        name = node_attr( walk, A_name );
        if ( kind == FK_IMAGE && walk == button ) {
            /* where the picture was pressed, under its name if it has one */
            sfmt( axis, sizeof( axis ), "%s%sx", name != NULL && str_len( name ) < 256 ? name : "",
                  name != NULL && name[0] != 0 && str_len( name ) < 256 ? "." : "" );
            sfmt( point, sizeof( point ), "%d", x );
            pair_put( send, axis, point, str_len( point ) );
            axis[str_len( axis ) - 1] = 'y';
            sfmt( point, sizeof( point ), "%d", y );
            pair_put( send, axis, point, str_len( point ) );
            continue;
        }
        if ( name == NULL || name[0] == 0 ) {
            continue;
        }
        value = node_attr( walk, A_value );
        switch ( kind ) {
        case FK_FIELD:
            value = form_text( walk, &len );
            pair_put( send, name, value, len );
            break;
        case FK_HIDDEN:
            pair_put( send, name, value != NULL ? value : "", value != NULL ? str_len( value ) : 0 );
            break;
        case FK_AREA:
            value = form_text( walk, &len );
            if ( value != NULL ) {
                pair_put( send, name, value, len );
            } else {
                buf_init( &text );
                node_text( walk, &text );
                if ( text.failed ) {
                    send->data.failed = 1;
                } else {
                    pair_put( send, name, (const char *)text.data, text.len );
                }
                buf_free( &text );
            }
            break;
        case FK_CHECK:
        case FK_RADIO:
            if ( form_checked( walk ) ) {
                pair_put( send, name, value != NULL ? value : "on", value != NULL ? str_len( value ) : 2 );
            }
            break;
        case FK_SELECT:
            option = form_chosen( walk );
            if ( option != NULL && !form_disabled( option ) ) {
                value = node_attr( option, A_value );
                if ( value != NULL ) {
                    pair_put( send, name, value, str_len( value ) );
                } else {
                    buf_init( &text );
                    form_option_label( option, &text );
                    if ( text.failed ) {
                        send->data.failed = 1;
                    } else {
                        pair_put( send, name, (const char *)text.data, text.len );
                    }
                    buf_free( &text );
                }
            }
            break;
        case FK_SUBMIT:
            if ( walk == button ) {
                pair_put( send, name, value != NULL ? value : "", value != NULL ? str_len( value ) : 0 );
            }
            break;
        }
    }
}

int form_submit( NODE *form, NODE *button, NODE *root, const char *base, int x, int y,
                 char **url, BUF *body, char *type, unsigned int type_max )
{
    static unsigned int serial;
    SENDING      send;
    const char  *action, *method, *packing;
    char        *target, *whole;
    unsigned int len, try_count;
    int          post;
    NODE        *walk;

    *url = NULL;
    if ( form == NULL || base == NULL ) {
        return 0;
    }
    if ( button == NULL ) {
        /* Enter in a field is a press of the form's first button, if it has one */
        for ( walk = root; walk != NULL && button == NULL; walk = node_after( walk, root ) ) {
            if ( walk->form == form && form_kind( walk ) == FK_SUBMIT && !form_disabled( walk ) ) {
                button = walk;
            }
        }
    }
    action = button != NULL ? node_attr( button, A_formaction ) : NULL;
    if ( action == NULL ) {
        action = node_attr( form, A_action );
    }
    method = button != NULL ? node_attr( button, A_formmethod ) : NULL;
    if ( method == NULL ) {
        method = node_attr( form, A_method );
    }
    packing = node_attr( form, A_enctype );
    post = method != NULL && str_ieq( method, "post" );
    target = url_resolve( base, action != NULL ? action : "" );
    if ( target == NULL ) {
        return 0;
    }

    mem_set( &send, 0, sizeof( send ) );
    send.parts = post && packing != NULL && str_ieq( packing, "multipart/form-data" );
    for ( try_count = 0; ; try_count++ ) {
        buf_init( &send.data );
        send.clash = 0;
        sfmt( send.boundary, sizeof( send.boundary ), "----CeruleanForm%X",
              (unsigned int)hash_bytes( target, str_len( target ) ) + 0x9E3779B9U * ++serial );
        gather( &send, form, button, root, x, y );
        if ( !send.clash || try_count + 1 >= BOUNDARY_TRIES ) {
            break;
        }
        buf_free( &send.data );             /* with other lines between the parts, then */
    }
    if ( send.parts ) {
        buf_puts( &send.data, "--" );
        buf_puts( &send.data, send.boundary );
        buf_puts( &send.data, "--\r\n" );
    }
    if ( send.data.failed || send.clash ) {
        buf_free( &send.data );
        xfree( target );
        return 0;
    }

    if ( post ) {
        if ( send.parts ) {
            sfmt( type, type_max, "multipart/form-data; boundary=%s", send.boundary );
        } else {
            str_cpyn( type, "application/x-www-form-urlencoded", type_max );
        }
        buf_free( body );
        *body = send.data;
        *url = target;
        return 2;
    }
    /* in the address, in place of what it had after a "?" */
    for ( len = 0; target[len] != 0 && target[len] != '?' && target[len] != '#'; len++ ) {
    }
    whole = (char *)try_alloc( len + 1 + send.data.len + 1 );
    if ( whole != NULL ) {
        mem_cpy( whole, target, len );
        whole[len] = '?';
        if ( send.data.len > 0 ) {
            mem_cpy( whole + len + 1, send.data.data, send.data.len );
        }
        whole[len + 1 + send.data.len] = 0;
    }
    buf_free( &send.data );
    xfree( target );
    *url = whole;
    return whole != NULL ? 1 : 0;
}
