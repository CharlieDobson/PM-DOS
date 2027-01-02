/*
 * NET_D32.C - NET.H on PM-DOS: the TCP/IP stack, TCPIP.SYS, through
 * 21h/F1h AL=26h (INC\SOCKET.H).
 *
 * A socket call that fails sets the carry; every one here is checked.
 * Bytes go to and from the stack in a block of this file's own with
 * the stack's header in front, a piece at a time.
 */
#include "net.h"
#include "d32sys.h"
#include "socket.h"

#define PIECE   2048            /* the most bytes passed in one call */

static uint8_t block[SOCK_IO_HDR + PIECE];

/* the call: what it answers, and *failed when the carry came back */
static uint32_t stack_call( uint32_t function, void *buf, uint32_t len, int *failed )
{
    REGS regs;

    clear( &regs );
    regs.ecx = len;
    regs.edi = (uint32_t)buf;
    call21( &regs, F1( 0x26, function ) );
    *failed = CF( regs ) != 0;
    return *failed ? 0 : regs.eax;
}

int net_start( void )
{
    SOCK_IF info;
    int     failed;

    mem_set( &info, 0, sizeof( info ) );
    stack_call( SOCK_IFSTAT, &info, SOCKIF_LEN, &failed );
    return !failed && info.up;
}

void net_stop( void )
{
}

int net_checks( void )
{
    SOCK_IF info;
    int     failed;

    mem_set( &info, 0, sizeof( info ) );
    stack_call( SOCK_IFSTAT, &info, SOCKIF_LEN3, &failed );
    return !failed && info.cabytes != 0;
}

uint32_t net_clock( void )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0x2C00 );
    return ( ( ( ( regs.ecx >> 8 ) & 0xFF ) * 60 + ( regs.ecx & 0xFF ) ) * 60 + ( ( regs.edx >> 8 ) & 0xFF ) ) * 100 +
           ( regs.edx & 0xFF );
}

uint32_t net_since( uint32_t start )
{
    uint32_t now = net_clock();

    if ( now < start ) now += 24UL * 60 * 60 * 100;     /* past midnight */
    return now - start;
}

/* "10.0.2.2" is its own address */
static int dotted( const char *host, uint32_t *ip )
{
    unsigned int part = 0, parts = 0, digits = 0;
    uint32_t     made = 0;

    for ( ;; host++ ) {
        if ( IS_DIGIT( *host ) ) {
            part = part * 10 + (unsigned int)( *host - '0' );
            if ( ++digits > 3 || part > 255 ) return 0;
        } else if ( *host == '.' || *host == 0 ) {
            if ( digits == 0 || parts > 3 ) return 0;
            made = ( made << 8 ) | part;
            parts++;
            part = 0;
            digits = 0;
            if ( *host == 0 ) break;
        } else {
            return 0;
        }
    }
    if ( parts != 4 ) return 0;
    *ip = made;
    return 1;
}

int net_lookup( const char *host, uint32_t *ip )
{
    SOCK_RES request;
    uint32_t state;
    int      failed;

    if ( dotted( host, ip ) ) return NL_FOUND;
    mem_set( &request, 0, sizeof( request ) );
    if ( !str_cpyn( request.name, host, sizeof( request.name ) ) ) return NL_FAILED;
    state = stack_call( SOCK_RESOLVE, &request, SOCKRES_LEN, &failed );
    if ( failed || state == NET_FAIL ) return NL_FAILED;
    if ( state != NET_DONE ) return NL_PENDING;
    *ip = request.ip;
    return NL_FOUND;
}

int net_open( int secure, const char *host, uint32_t ip, unsigned int port, int *reason )
{
    SOCK_OPENREQ    open;
    SOCK_CONNREQ    connect;
    SOCK_HANDLE     close;
    SOCK_TLSHOSTREQ named;
    uint32_t        handle;
    int             failed;

    *reason = NE_SOCKETS;
    open.type = secure ? ( SOCK_STREAM | SOCK_TLS ) : SOCK_STREAM;
    handle = stack_call( SOCK_OPEN, &open, sizeof( open ), &failed );
    if ( failed || handle == 0 ) return 0;
    close.handle = handle;
    if ( secure ) {
        /* the name the certificate must be for, and that the server is
           told is wanted */
        mem_set( &named, 0, sizeof( named ) );
        named.handle = handle;
        if ( !str_cpyn( named.name, host, sizeof( named.name ) ) ) failed = 1;
        else stack_call( SOCK_TLSHOST, &named, SOCKTLSHOST_LEN, &failed );
        if ( failed ) {
            stack_call( SOCK_CLOSE, &close, sizeof( close ), &failed );
            *reason = NE_SECURE;
            return 0;
        }
    }
    mem_set( &connect, 0, sizeof( connect ) );
    connect.handle = handle;
    connect.ip = ip;
    connect.port = (uint16_t)port;
    stack_call( SOCK_CONNECT, &connect, sizeof( connect ), &failed );
    if ( failed ) {
        stack_call( SOCK_CLOSE, &close, sizeof( close ), &failed );
        *reason = NE_FAILED;
        return 0;
    }
    *reason = NE_NONE;
    return (int)handle;
}

/* the stack's word for why, as NET.H's */
static int reason_of( const SOCK_STAT *stat )
{
    switch ( stat->err ) {
    case NET_REFUSED: return NE_REFUSED;
    case NET_TIMEOUT: return NE_TIMEOUT;
    case NET_NOROUTE: return NE_NOROUTE;
    case NET_RESET:   return NE_RESET;
    case NET_TLSFAIL: return NE_SECURE;
    case NET_TLSCERT:
        switch ( stat->why ) {
        case CERT_UNTRUSTED: return NE_CERT_UNTRUSTED;
        case CERT_HOST:      return NE_CERT_HOST;
        case CERT_DATES:     return NE_CERT_DATES;
        default:             return NE_CERT_BAD;
        }
    default: return NE_FAILED;
    }
}

static uint32_t stack_state( int handle, SOCK_STAT *stat )
{
    uint32_t state;
    int      failed;

    mem_set( stat, 0, sizeof( *stat ) );
    stat->handle = (uint32_t)handle;
    state = stack_call( SOCK_STATE, stat, SOCKSTAT_LEN2, &failed );
    return failed ? SS_ERROR : state;
}

int net_state( int handle, int *reason )
{
    SOCK_STAT stat;

    *reason = NE_NONE;
    switch ( stack_state( handle, &stat ) ) {
    case SS_CONNECTING:  return NS_CONNECTING;
    case SS_ESTABLISHED: return NS_READY;
    case SS_CLOSING:     return NS_ENDING;
    default:
        *reason = reason_of( &stat );
        return NS_FAILED;
    }
}

int net_send( int handle, const void *data, unsigned int len )
{
    SOCK_IO *head = (SOCK_IO *)block;
    uint32_t taken;
    int      failed;

    if ( len > PIECE ) len = PIECE;
    mem_set( head, 0, SOCK_IO_HDR );
    head->handle = (uint32_t)handle;
    head->len = len;
    mem_cpy( block + SOCK_IO_HDR, data, len );
    taken = stack_call( SOCK_SEND, block, SOCK_IO_HDR + len, &failed );
    if ( failed ) return -1;
    return (int)MIN( taken, len );
}

int net_recv( int handle, void *buf, unsigned int max )
{
    SOCK_IO  *head = (SOCK_IO *)block;
    SOCK_STAT stat;
    uint32_t  got, state;
    int       failed;

    if ( max > PIECE ) max = PIECE;
    mem_set( head, 0, SOCK_IO_HDR );
    head->handle = (uint32_t)handle;
    head->len = max;
    got = stack_call( SOCK_RECV, block, SOCK_IO_HDR + max, &failed );
    if ( !failed && got > 0 ) {
        if ( got > max ) got = max;
        mem_cpy( buf, block + SOCK_IO_HDR, got );
        return (int)got;
    }
    /* nothing: is that for now, or for good? */
    state = stack_state( handle, &stat );
    if ( stat.rxready ) return 0;
    return ( state == SS_ESTABLISHED || state == SS_CONNECTING ) ? 0 : -1;
}

void net_close( int handle )
{
    SOCK_HANDLE close;
    int         failed;

    close.handle = (uint32_t)handle;
    stack_call( SOCK_CLOSE, &close, sizeof( close ), &failed );
}
