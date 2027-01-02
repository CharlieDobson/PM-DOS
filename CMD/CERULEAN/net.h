/*
 * NET.H - connections to other computers, as Cerulean's fetching code
 * (FETCH.C) sees them.
 *
 * NET_D32.C is the one that ships: PM-DOS's TCP/IP stack, TCPIP.SYS,
 * through 21h/F1h AL=26h (INC\SOCKET.H).  A secure connection is the
 * stack's own - it does the TLS 1.3 or 1.2 handshake and checks the
 * server's certificate against the trust bundle it loaded - so what
 * passes here is always the page's own bytes.  NET_NT.C is the same
 * calls over Winsock for CERHOST.EXE, which has no secure connections.
 *
 * NOTHING HERE WAITS.  Every call does what can be done at once and
 * returns; the caller comes back later.  That is how the stack works,
 * and it is what lets the screen stay alive while pages arrive.
 */
#ifndef NET_H
#define NET_H

#include "cbase.h"

/* the most connections there can be at once: the stack has eight
   sockets for the whole machine, and other programs want some */
#define NET_CONNS       6

/* why a connection failed */
enum { NE_NONE,
       NE_NONET,                /* no network: TCPIP.SYS is not loaded, or has no address */
       NE_NAME,                 /* the name could not be found */
       NE_REFUSED,              /* the computer is there and said no */
       NE_TIMEOUT,              /* it did not answer */
       NE_NOROUTE,              /* nothing at that address */
       NE_RESET,                /* the connection was broken off */
       NE_CERT_UNTRUSTED,       /* secure: nobody trusted vouches for the site */
       NE_CERT_HOST,            /* ...its certificate is some other site's */
       NE_CERT_DATES,           /* ...its certificate has run out, or is not valid yet */
       NE_CERT_BAD,             /* ...its certificate cannot be read */
       NE_SECURE,               /* ...no secure connection could be agreed */
       NE_SOCKETS,              /* no connection is free */
       NE_FAILED };             /* anything else */

int   net_start( void );        /* 1 when there is a network to use */
void  net_stop( void );

/* 1 when a secure connection checks the site's certificate: the stack
   has a list of whom to trust.  With none, a secure connection is only
   a private one, to whoever answered. */
int   net_checks( void );

/* the time, in hundredths of a second, for measuring how long
   something took: net_since is right across midnight */
uint32_t net_clock( void );
uint32_t net_since( uint32_t start );

/* A name to an address.  Call it again and again with the same name
   until it is not NL_PENDING; one name at a time. */
enum { NL_PENDING, NL_FOUND, NL_FAILED };
int   net_lookup( const char *host, uint32_t *ip );

/* A connection begun: "secure" for https, and then "host" is the name
   the certificate must be for.  -> its handle, or 0 with *reason. */
int   net_open( int secure, const char *host, uint32_t ip, unsigned int port, int *reason );

enum { NS_CONNECTING,           /* not ready yet */
       NS_READY,                /* bytes may pass */
       NS_ENDING,               /* the other side has finished sending; what it sent can still be read */
       NS_FAILED };             /* *reason says why */
int   net_state( int handle, int *reason );

/* bytes out: how many were taken (0 when none can be just now), or -1
   when the connection has failed */
int   net_send( int handle, const void *data, unsigned int len );

/* bytes in: how many came (0 when none are waiting), or -1 when there
   will never be more - the other side finished, or the connection
   failed */
int   net_recv( int handle, void *buf, unsigned int max );

void  net_close( int handle );

#endif
