/*
 * COOKIE.H - cookies: what a site asks to have sent back with later
 * requests, which is how a forum knows who is logged in.
 *
 * The rules are RFC 6265's, the part every site relies on: a cookie
 * goes back to the host that set it - or, when it names a domain, to
 * that domain's hosts - for addresses under its path, over a secure
 * connection only when it says so, and until it runs out.  A cookie
 * with no date lasts until Cerulean ends; the others are kept in
 * CERULEAN.CKY beside the program between runs.
 *
 * A site cannot set a cookie for a domain it is not in, nor for a
 * domain with no dot in it ("com").
 */
#ifndef COOKIE_H
#define COOKIE_H

#include "cbase.h"

void  cookies_start( void );            /* the kept ones read */
void  cookies_stop( void );             /* ...and written; memory freed */
void  cookies_clear( void );            /* every one forgotten */

/* one Set-Cookie header's value, from the reply to a request for
   "url".  "server_now" is the reply's own date (CACHE.H's seconds), 0
   when it gave none: a cookie's date is measured from it. */
void  cookie_set( const char *url, const char *value, uint32_t server_now );

/* "Cookie: a=1; b=2\r\n" for a request for "url" added to "out";
   nothing when no cookie goes there */
void  cookie_header( const char *url, BUF *out );

#endif
