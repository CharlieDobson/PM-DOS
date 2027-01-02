/*
 * FORMS.H - what the user has put in a page's forms, and a form sent.
 *
 * A CONTROL IS THE PAGE'S UNTIL THE USER TOUCHES IT.  A field shows its
 * "value" attribute, a box its "checked", a list its "selected" entry.
 * The first key typed into a field, or the first entry chosen from a
 * list, makes a CONTROL for it, which holds what it says from then on;
 * a box or an option button keeps its state in its node's flags
 * (NF_CHECKED, NF_CHECK_SET).  The page keeps the list of its CONTROLs
 * and frees them with itself.
 *
 * TEXT IS UTF-8 HERE as everywhere, and a form is sent as UTF-8.
 */
#ifndef FORMS_H
#define FORMS_H

#include "cbase.h"
#include "dom.h"

enum { FK_NONE,                 /* not a control */
       FK_FIELD,                /* a line of text: text, password, search, and kinds not known */
       FK_AREA,                 /* <textarea> */
       FK_CHECK, FK_RADIO,
       FK_SELECT,
       FK_SUBMIT,               /* <input type=submit>, <button> */
       FK_IMAGE,                /* <input type=image> */
       FK_RESET,
       FK_PLAIN,                /* a button that only a script gives a meaning */
       FK_HIDDEN,
       FK_FILE };               /* a file to send, which Cerulean does not */

#define FIELD_MOST      65536U  /* the most bytes a field or a text area holds */

typedef struct CONTROL {
    struct CONTROL *next;
    NODE        *node;
    BUF          text;          /* FK_FIELD, FK_AREA: the text now, a NUL after it */
    unsigned int caret;         /* bytes of it before the caret */
    int32_t      scroll_x, scroll_y;    /* how far the text is moved in its box, in pixels (PAINT.C) */
    NODE        *chosen;        /* FK_SELECT: the entry */
} CONTROL;

int   form_kind( const NODE *node );
int   form_disabled( const NODE *node );
int   form_secret( const NODE *node );          /* a field whose text is shown as stars */

/* the control an element is, or is part of (a <button>'s words), or
   names (a <label>): NULL for none */
NODE *form_control_of( NODE *node, NODE *root );

/* A control's CONTROL, made when there is none: "list" is the page's.
   NULL when there is no memory. */
CONTROL *form_control( CONTROL **list, NODE *node );
void  forms_free( CONTROL **list );

/* what a field holds now; for a text area with no CONTROL yet, NULL
   (its text is the node's own: node_text) */
const char *form_text( const NODE *node, unsigned int *len );
int   form_checked( const NODE *node );
const NODE *form_chosen( const NODE *select );
/* a list entry's words, and what it sends */
void  form_option_label( const NODE *option, BUF *out );

/* the user's doings.  Each answers 1 when what shows has changed. */
int   form_insert( CONTROL *ctl, const char *utf8, unsigned int len );  /* at the caret */
enum { FM_LEFT, FM_RIGHT, FM_HOME, FM_END, FM_BACK, FM_DELETE };
int   form_move( CONTROL *ctl, int how );
int   form_click( NODE *node, NODE *root );             /* a box or an option button pressed */
int   form_choose( CONTROL **list, NODE *select, NODE *option );
void  form_reset( CONTROL **list, NODE *form, NODE *root );

/* the next field or text area after "from" (before it, when "back") that
   the keys can go to; NULL for none */
NODE *form_next_field( NODE *root, NODE *from, int back );

/* A form sent by "button" (NULL: by Enter in a field), pressed at x, y
   of itself when it is a picture.  "base" is what the page's relative
   addresses are against.  1: *url is where to go (the caller's to
   xfree).  2: the same, and "body" is to be posted there as "type".  0:
   nothing to send, or no memory. */
int   form_submit( NODE *form, NODE *button, NODE *root, const char *base, int x, int y,
                   char **url, BUF *body, char *type, unsigned int type_max );

#endif
