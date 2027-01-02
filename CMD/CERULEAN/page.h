/*
 * PAGE.H - a page from its address to what is drawn (PAGE.C).
 *
 * A PAGE is everything one address brings: the bytes (FETCH.H), the
 * tree they make, the style sheets the tree names and the ones those
 * name, the styles, the boxes, the fonts the sheets offer and the
 * pictures.  It is made by page_open and moved along by page_poll,
 * which the program calls again and again after fetch_poll; nothing
 * here waits.
 *
 *   PS_LOADING   the page's own bytes are on the way
 *   PS_STYLES    the tree is there; its style sheets are on the way
 *   PS_FONTS     the styles are worked out; its fonts are on the way
 *                (for a few seconds at most - after that the page is
 *                shown, and set again when a font comes)
 *   PS_SHOWN     laid out; pictures may still be arriving
 *   PS_FILE      the bytes are not a page: page->fetch holds them for
 *                whoever wants to save them
 *
 * A page that cannot be had is still a page: one that says what went
 * wrong, with "failed" set.
 *
 * THE WINDOW.  A page is laid out for a window of view_w by view_h
 * pixels; page_resize lays it out again for another.  Where it is
 * scrolled to is kept in the page for its owner's convenience - PAGE.C
 * only reads it to draw.
 *
 * STYLE SHEETS ARE SHARED: every page of a site names the same one, so
 * a sheet is read once and kept while any page uses it, and a little
 * longer.  PICTURES are decoded when they are first drawn, at the size
 * they are drawn at, and their pixels are given up again, the least
 * lately drawn first, when there are too many (IMAGE.H).
 */
#ifndef PAGE_H
#define PAGE_H

#include "box.h"
#include "fetch.h"

enum { PS_LOADING, PS_STYLES, PS_FONTS, PS_SHOWN, PS_FILE };

/* what page_poll says changed */
#define PG_STATE        0x01    /* page->state, or it has stopped being busy */
#define PG_LAYOUT       0x02    /* there is a new layout: every size and place */
#define PG_PAINT        0x04    /* what is drawn */

typedef struct PAGE PAGE;

struct PAGE {
    PAGE        *next;
    char        *url;           /* its address - the one it ended at, once that is known */
    char        *base;          /* what its relative addresses are against */
    int          state;         /* PS_* */
    int          failed;        /* what is shown is Cerulean's account of what went wrong */
    int          view_w, view_h;
    int32_t      scroll_x, scroll_y;
    DOC         *doc;           /* NULL while PS_LOADING, and for PS_FILE */
    LAYOUT       lay;           /* PS_SHOWN: lay.root, lay.doc_w, lay.doc_h */
    FETCH       *fetch;         /* PS_LOADING, PS_FILE */
    NODE        *focus;         /* the field the keys go to, or NULL */
    struct CONTROL *controls;   /* what the user has put in its forms (FORMS.H) */

    /* PAGE.C's own */
    int          flags;         /* FF_RELOAD or FF_HISTORY, as the page was asked for */
    int          stopped;       /* page_stop: nothing more is fetched */
    ARENA       *doc_arena;
    STYLER       styler;
    char        *target;        /* the address's "#part" */
    struct SHEETSLOT *slots;
    struct WEBFONT   *fonts;
    struct PICTURE   *pictures;
    unsigned int npictures;
    unsigned int waiting;       /* pictures on the way */
    int          stale;         /* the layout is not what it would be if made now */
    int          was_busy;
    uint32_t     since;         /* when the fonts were asked for */
    uint32_t     laid_at, laid_took;
    struct {
        const char     *ref;
        struct PICTURE *picture;
    } recent[8];                /* background pictures lately looked up */
};

void  pages_start( void );      /* after fetch_start and font_init */
void  pages_stop( void );       /* every page must be freed first */

/* A page asked for.  "flags" is FF_RELOAD, FF_HISTORY or 0.  NULL when
   there is no memory. */
PAGE *page_open( const char *url, const char *referer, int flags, int view_w, int view_h );
PAGE *page_post( const char *url, const char *referer, const char *type, const uint8_t *body, unsigned int len,
                 int view_w, int view_h );
void  page_free( PAGE *page );  /* NULL is allowed */

int   page_poll( PAGE *page );  /* -> PG_* */
int   page_busy( const PAGE *page );    /* something of it is still on the way */
void  page_stop( PAGE *page );  /* what has not come is given up; a page not yet PS_STYLES stays as it is */

void  page_resize( PAGE *page, int view_w, int view_h );

/* The page's point (scroll_x, scroll_y) drawn at the screen's
   (screen_x, screen_y), inside the rectangle x0, y0 - x1, y1. */
void  page_paint( PAGE *page, int screen_x, int screen_y, int x0, int y0, int x1, int y1 );

/* what it is doing, in words for the status bar; "" when nothing */
void  page_status( const PAGE *page, char *out, unsigned int max );
const char *page_title( const PAGE *page );     /* NULL when it has none */

/* how far down the page the element named is: 0 when there is none */
int   page_anchor( const PAGE *page, const char *name, int32_t *y );
/* the address a click on the box goes to, whole, for the caller to
   xfree; NULL when the box is not in a link */
char *page_link( const PAGE *page, const BOX *box );

/* how much memory pictures' pixels may take, in kilobytes */
void  pages_picture_room( unsigned int kbytes );
/* when memory is short: pixels, files and sheets that can be had again
   are given back.  1 if there were any. */
int   pages_reclaim( void );

#endif
