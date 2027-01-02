/*
 * URL.H - addresses: taking one apart, making a link's whole address
 * from the page's, what the user typed turned into one, and the small
 * encodings that go with them (percent signs, forms, base64).
 *
 * An address Cerulean works with is always WHOLE AND TIDY, which is
 * what url_resolve and url_typed give back: the scheme and the host in
 * lower case, no port when it is the scheme's own, a path that begins
 * with a slash and has no "." or ".." left in it, and nothing in it
 * that cannot go on a request line - a space is %20.  Two tidy
 * addresses of one page are the same bytes, so the cache and the
 * history compare them as strings.
 *
 * Every string handed back is a heap block for the caller to xfree,
 * and NULL when there was no memory.
 */
#ifndef URL_H
#define URL_H

#include "cbase.h"

enum { US_NONE,                 /* no scheme: not a whole address */
       US_HTTP, US_HTTPS, US_FILE,
       US_DATA, US_ABOUT,
       US_OTHER };              /* mailto:, javascript:, ftp: - nothing Cerulean fetches */

int   url_scheme( const char *url );

/* A whole address in its parts, each a place in the string and a
   length.  What an address has not got is NULL and 0. */
typedef struct {
    int          scheme;        /* US_* */
    const char  *host;          /* without a user name and without the port */
    unsigned int host_len;
    unsigned int port;          /* the one written, else the scheme's: 80, 443; 0 for none */
    const char  *path;          /* from the first slash to the '?' or '#' */
    unsigned int path_len;
    const char  *query;         /* after the '?' */
    unsigned int query_len;
    const char  *frag;          /* after the '#' */
    unsigned int frag_len;
    unsigned int request_len;   /* the path and the query as a request names them:
                                   that many bytes from "path" */
} URLPARTS;

/* 1 for http:, https: and file: addresses, whose parts are then in
   "parts"; 0 for anything else */
int   url_split( const char *url, URLPARTS *parts );

/* What a link means on a page: "ref" as the page wrote it (an
   attribute's value, white space round it and all) against the page's
   own address "base", which is tidy.  A "ref" that is whole already is
   only tidied; one of a scheme Cerulean does not fetch (mailto:,
   javascript:, data:) comes back as it is. */
char *url_resolve( const char *base, const char *ref );

/* What was typed into the address bar, or given on the command line:
   "vogons.org" is http://vogons.org/, "C:\DOCS\A.HTM" and "\\A.HTM"
   are file: addresses, a whole address is tidied. */
char *url_typed( const char *text );

/* a file's DOS path ("C:\DOCS\A.HTM", whole) as a file: address, and
   back: 0 when the address is not a file's or the path does not fit */
char *url_from_path( const char *path );
int   url_to_path( const char *url, char *path, unsigned int max );

/* the same page?  the addresses compared without their fragments */
int   url_same_page( const char *lhs, const char *rhs );

/* the fragment ("#top" gives "top", percent signs undone) into "out";
   0 when the address has none */
int   url_fragment( const char *url, char *out, unsigned int max );

/* "len" bytes as a form sends them (a space is '+', anything but
   letters, digits and * - . _ is %XX) added to "out" */
void  url_form_put( BUF *out, const char *text, unsigned int len );

/* %XX undone in place -> the new length (the string is ended there) */
unsigned int url_unescape( char *text );

/* A data: address: its kind ("image/png", in lower case; "text/plain"
   when it names none) into "mime", and its bytes in a heap block for
   the caller to xfree.  0 when it is not one, it is damaged, or there
   is no memory. */
int   url_data( const char *url, char *mime, unsigned int mime_max, uint8_t **bytes, unsigned int *len );

/* base64 (RFC 4648) out of "len" characters into "out", which has room
   for len / 4 * 3 + 3 bytes -> how many it made; white space is passed
   over, anything else that is not base64 ends it */
unsigned int base64_decode( const char *text, unsigned int len, uint8_t *out );

#endif
