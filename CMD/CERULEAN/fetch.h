/*
 * FETCH.H - the bytes behind an address, wherever they are: on a web
 * server (http:, https:), in a file (file:), in the address itself
 * (data:), or in the disk cache from last time.
 *
 * ASKING IS NOT WAITING.  fetch_get hands back a FETCH at once and the
 * answer arrives into it while the program goes on: fetch_poll, called
 * on every turn of the program's loop, moves every fetch a step - a
 * name looked up, a connection made, some bytes read.  The caller
 * looks at "state": FS_DONE and the bytes are in "body", FS_FAILED and
 * "error" says why.  fetch_free stops one and forgets it, at any time.
 *
 * OVER THE NETWORK it is HTTP/1.1: connections kept open and used
 * again, up to NET_CONNS at once and four to one site; bodies in
 * chunks, packed with gzip or deflate; replies that send the request
 * on to another address followed, ten at the most; cookies (COOKIE.H);
 * and the cache (CACHE.H) asked first, with the server asked only
 * whether its copy has changed when the cache's copy may be out of
 * date.
 */
#ifndef FETCH_H
#define FETCH_H

#include "cbase.h"

enum { FS_WAITING,              /* not begun: no connection is free, or its turn has not come */
       FS_LOOKUP,               /* the site's name is being looked up */
       FS_CONNECT,              /* a connection is being made */
       FS_SENDING,              /* the request is going out */
       FS_REPLY,                /* waiting for the site's answer */
       FS_RECEIVING,            /* the answer is arriving: "arrived" of "expect" bytes */
       FS_DONE,
       FS_FAILED };

enum { FE_NONE,
       FE_NET,                  /* the connection: "reason" is one of NET.H's NE_* */
       FE_ADDRESS,              /* the address makes no sense */
       FE_KIND,                 /* an address of a kind Cerulean does not open (mailto:, ftp:) */
       FE_FILE,                 /* the file cannot be opened or read */
       FE_BIG,                  /* more bytes than Cerulean takes */
       FE_REPLY,                /* the site answered something that is not HTTP */
       FE_PACKED,               /* the answer was packed in a way that cannot be undone */
       FE_AROUND,               /* sent on from address to address too many times */
       FE_MEMORY };

#define FF_RELOAD       0x01    /* from the site, not the cache, whose copy is replaced */
#define FF_HISTORY      0x02    /* the cache's copy will do, however old: Back and Forward */
#define FF_PAGE         0x04    /* what is being asked for: a page... */
#define FF_STYLE        0x08    /* ...a style sheet... */
#define FF_IMAGE        0x10    /* ...a picture */

typedef struct FETCH {
    struct FETCH *next;
    char        *url;           /* the address - the one it ended at, when it was sent on */
    int          state;         /* FS_* */
    int          error;         /* FE_*, when FS_FAILED */
    int          reason;        /* NE_*, with FE_NET */
    int          status;        /* the site's answer: 200, 404 ...; 200 for a file */
    char         mime[48];      /* what the bytes are, in lower case: "text/html"; "" when nobody said */
    char         charset[24];   /* ...and how text is encoded, when the site said */
    BUF          body;          /* the bytes, a NUL after them */
    unsigned int expect;        /* how many the site said are coming; 0 when it did not say */
    unsigned int arrived;       /* how many have come */
    int          from_cache;
    int          flags;         /* FF_* */
    void        *owner;         /* the caller's own */

    /* FETCH.C's own */
    char        *referer;
    uint8_t     *post;          /* what a form sends, or NULL */
    unsigned int post_len;
    char         post_type[64];
    void        *conn;
    BUF          raw;           /* the answer's body as it came */
    int          hops;          /* times sent on */
    int          retried;
    int          packing;       /* 0 none, 1 gzip, 2 deflate */
    int          revalidate;    /* the cache has a copy: the site is asked whether it changed */
    int          no_store, no_cache;
    int32_t      max_age;       /* -1: none given */
    uint32_t     date, expires;
    char        *etag, *modified, *location;
} FETCH;

/* The program's own pages: asked for the text (HTML, UTF-8) of an
   "about:" address, it answers NULL for one it has no page for, which
   is then an empty page.  NULL: every one is empty. */
extern const char *(*fetch_about)( const char *url );

/* For testing: told of every fetch as it ends, done or failed.  NULL:
   nobody is. */
extern void (*fetch_seen)( const FETCH *fetch );

void   fetch_start( void );     /* the network, the cache, the cookies */
void   fetch_stop( void );

/* "referer" is the page the request comes from, or NULL.  NULL when
   there is no memory. */
FETCH *fetch_get( const char *url, const char *referer, int flags, void *owner );
FETCH *fetch_post( const char *url, const char *referer, const char *type, const uint8_t *body, unsigned int len,
                   void *owner );
void   fetch_free( FETCH *fetch );      /* NULL is allowed */

void   fetch_poll( void );
int    fetch_active( void );            /* how many are neither done nor failed */

/* the site a fetch is talking to, for the status bar: "" for a file */
void   fetch_host( const FETCH *fetch, char *out, unsigned int max );

/* why a fetch failed, as a sentence for the user */
void   fetch_error_text( const FETCH *fetch, char *out, unsigned int max );

#endif
