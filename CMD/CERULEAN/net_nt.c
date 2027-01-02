/*
 * NET_NT.C - NET.H over Winsock, for CERHOST.EXE.  Not shipped.
 *
 * Plain connections only: a secure one fails with NE_SECURE.  Names
 * are looked up by the system while the caller waits, which a test
 * program can afford.
 */
#include <winsock2.h>
#include <windows.h>
#include "net.h"

static SOCKET socks[NET_CONNS + 1];
static int    used[NET_CONNS + 1];
static int    started;

int net_start( void )
{
    WSADATA data;

    if ( !started && WSAStartup( MAKEWORD( 2, 2 ), &data ) == 0 ) started = 1;
    return started;
}

void net_stop( void )
{
    int handle;

    for ( handle = 1; handle <= NET_CONNS; handle++ ) {
        if ( used[handle] ) net_close( handle );
    }
    if ( started ) WSACleanup();
    started = 0;
}

int net_checks( void )
{
    return 0;
}

uint32_t net_clock( void )
{
    return (uint32_t)( GetTickCount() / 10 );
}

uint32_t net_since( uint32_t start )
{
    return net_clock() - start;
}

int net_lookup( const char *host, uint32_t *ip )
{
    struct hostent *found;
    unsigned long   direct = inet_addr( host );

    if ( direct != INADDR_NONE ) {
        *ip = ntohl( direct );
        return NL_FOUND;
    }
    found = gethostbyname( host );
    if ( found == NULL || found->h_addrtype != AF_INET ) return NL_FAILED;
    *ip = ntohl( *(unsigned long *)found->h_addr_list[0] );
    return NL_FOUND;
}

int net_open( int secure, const char *host, uint32_t ip, unsigned int port, int *reason )
{
    struct sockaddr_in to;
    unsigned long      on = 1;
    int                handle;

    (void)host;
    *reason = NE_SOCKETS;
    if ( secure ) {
        *reason = NE_SECURE;
        return 0;
    }
    for ( handle = 1; handle <= NET_CONNS && used[handle]; handle++ ) {
    }
    if ( handle > NET_CONNS ) return 0;
    socks[handle] = socket( AF_INET, SOCK_STREAM, IPPROTO_TCP );
    if ( socks[handle] == INVALID_SOCKET ) return 0;
    ioctlsocket( socks[handle], FIONBIO, &on );
    memset( &to, 0, sizeof( to ) );
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl( ip );
    to.sin_port = htons( (unsigned short)port );
    if ( connect( socks[handle], (struct sockaddr *)&to, sizeof( to ) ) != 0 && WSAGetLastError() != WSAEWOULDBLOCK ) {
        closesocket( socks[handle] );
        *reason = NE_FAILED;
        return 0;
    }
    used[handle] = 1;
    *reason = NE_NONE;
    return handle;
}

int net_state( int handle, int *reason )
{
    fd_set         writable, failed;
    struct timeval none = { 0, 0 };

    *reason = NE_NONE;
    if ( handle < 1 || handle > NET_CONNS || !used[handle] ) {
        *reason = NE_FAILED;
        return NS_FAILED;
    }
    FD_ZERO( &writable );
    FD_ZERO( &failed );
    FD_SET( socks[handle], &writable );
    FD_SET( socks[handle], &failed );
    select( 0, NULL, &writable, &failed, &none );
    if ( FD_ISSET( socks[handle], &failed ) ) {
        int why = 0, size = sizeof( why );

        getsockopt( socks[handle], SOL_SOCKET, SO_ERROR, (char *)&why, &size );
        *reason = why == WSAECONNREFUSED ? NE_REFUSED : why == WSAETIMEDOUT ? NE_TIMEOUT : NE_NOROUTE;
        return NS_FAILED;
    }
    return FD_ISSET( socks[handle], &writable ) ? NS_READY : NS_CONNECTING;
}

int net_send( int handle, const void *data, unsigned int len )
{
    int sent;

    if ( handle < 1 || handle > NET_CONNS || !used[handle] ) return -1;
    sent = send( socks[handle], (const char *)data, (int)len, 0 );
    if ( sent >= 0 ) return sent;
    return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : -1;
}

int net_recv( int handle, void *buf, unsigned int max )
{
    int got;

    if ( handle < 1 || handle > NET_CONNS || !used[handle] ) return -1;
    got = recv( socks[handle], (char *)buf, (int)max, 0 );
    if ( got > 0 ) return got;
    if ( got == 0 ) return -1;
    return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : -1;
}

void net_close( int handle )
{
    if ( handle < 1 || handle > NET_CONNS || !used[handle] ) return;
    closesocket( socks[handle] );
    used[handle] = 0;
}
