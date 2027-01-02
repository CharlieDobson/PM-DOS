/*
 * DOM.H - a page as a tree: HTML.C makes it from the page's text, and
 * everything after that (STYLE.C, the boxes, the links under the
 * mouse) reads it.
 *
 * The tree and all its text live in the document's arena and go with
 * it.  Text is UTF-8 with the character references already turned into
 * characters; element and attribute names are atoms, in lower case;
 * ids and classes are atoms as the page wrote them.
 */
#ifndef DOM_H
#define DOM_H

#include "cbase.h"
#include "atoms.h"

enum { NODE_DOCUMENT, NODE_ELEMENT, NODE_TEXT };

typedef struct {
    ATOM        name;
    const char *value;          /* never NULL: "" for an attribute with none */
} ATTR;

#define NF_BLANK        0x01    /* text: nothing but white space */
#define NF_HOVER        0x02    /* element: the pointer is over it (STYLE.C's :hover) */
#define NF_FOCUS        0x04    /* element: the keys go to it */
#define NF_OPEN         0x08    /* <details> the user opened or closed: NF_OPENED says which */
#define NF_OPENED       0x10
#define NF_CHECKED      0x20    /* a box or button the user set: NF_CHECK_SET says it was touched */
#define NF_CHECK_SET    0x40
#define NF_VISITED      0x80    /* a link whose page is in the history */

typedef struct NODE NODE;
struct NODE {
    uint8_t     type;           /* NODE_* */
    uint8_t     flags;          /* NF_* */
    ATOM        tag;            /* an element's name */
    NODE       *parent;
    NODE       *first, *last;   /* its children */
    NODE       *next, *prev;    /* its neighbors */

    /* an element */
    ATTR       *attrs;
    uint16_t    nattrs;
    uint16_t    nclasses;
    ATOM       *classes;
    ATOM        id;
    uint16_t    index;          /* which child element of its parent it is, from 1 */
    NODE       *form;           /* a form control's form, or NULL */

    /* text */
    const char *text;
    uint32_t    len;

    /* what the later stages hang on it */
    struct STYLE *style;        /* an element's computed style */
    struct STYLE *before;       /* ...and that of what ::before and ::after add, or NULL */
    struct STYLE *after;
    struct BOX   *box;          /* the first box it made */
    void         *control;      /* a form control's state (FORMS.C) */
};

typedef struct DOC {
    ARENA      *arena;
    NODE       *root;           /* the NODE_DOCUMENT */
    NODE       *html, *head, *body;
    const char *title;          /* NULL when the page has none */
    const char *base;           /* <base href>, or NULL */
    int         has_doctype;
    unsigned int nodes;         /* how many, for the curious */
} DOC;

/* The tree of "len" bytes of HTML, which are UTF-8 (CHARSET.C makes
   them so).  Never NULL: memory running out leaves through the trap
   (CBASE.H), and whoever set it frees what was started - the arena is
   handed over in *arena_out before anything else is done. */
DOC  *html_parse( const char *text, unsigned int len, ARENA **arena_out );

/* The character references in "len" bytes turned into characters, into
   "out" (which is at least len + 1 bytes: a reference is never shorter
   than what it stands for) -> the length.  "attr" is 1 inside an
   attribute's value, where "&copy=" is left alone. */
unsigned int html_decode( const char *text, unsigned int len, char *out, int attr );

const char *node_attr( const NODE *node, ATOM name );   /* NULL when it has none */
int   node_has_attr( const NODE *node, ATOM name );
int   node_has_class( const NODE *node, ATOM name );
int   node_attr_int( const NODE *node, ATOM name, int fallback );  /* leading digits; fallback when none */

/* the tree in document order: the node after "node" inside "top", or
   NULL.  node_skip is the same without going into "node". */
NODE *node_after( NODE *node, const NODE *top );
NODE *node_skip( NODE *node, const NODE *top );

NODE *node_ancestor( NODE *node, ATOM tag );    /* the nearest, the node itself counted; NULL */
NODE *node_child( NODE *node, ATOM tag );       /* the first child element of that name */

/* all the text under a node, its white space as written */
void  node_text( const NODE *node, BUF *out );

/* 1 for an element that never has contents: <br>, <img>... */
int   tag_is_void( ATOM tag );

#endif
