/*
 * NETCORE.C - the shared body of a PM-DOS network card driver
 *
 * The four entries the kernel calls (nd_init, nd_park, nd_halt,
 * nd_call, through NDSTART.ASM's ndv_ veneers), the receive queue the
 * NIC_RECV function reads and a card's interrupt handler fills, the
 * bindings (NIC_BIND, NIC_RECVB) that give NETBEUI.SYS its own queue,
 * the counts, the DEVICE= line, and the PCI bus - everything a card driver
 * shares.  A card's own source provides card_find, card_setup,
 * card_stop, card_send and card_service, and its own ND_TABLE.
 *
 * See DRV\NETDRV.H for the whole interface.
 */
#include "netdrv.h"
#include "blkmove.h"

/* the globals a card fills */
uint16_t net_port;
uint32_t net_mem;
uint8_t  net_irq = NIC_NOIRQ;
uint8_t  net_bus;
uint8_t  net_flags;
uint32_t net_pciaddr;
uint8_t  net_mac[6];
char     net_name[32];

uint32_t net_opt_port;
uint32_t net_opt_mem;
uint8_t  net_opt_irq = NIC_NOIRQ;
unsigned char net_opt_poll;     /* /POLL: run the card on the clock, no IRQ */
const char *net_line;           /* the DEVICE= line, while nd_init runs */

NIC_STATBLOCK net_stats;

volatile unsigned char net_probing;
volatile uint8_t net_probe_hit = NIC_NOIRQ;
int ( *net_probe_isr )( void );         /* the card's: was that its interrupt? */
static uint8_t probe_kept = NIC_NOIRQ;  /* the line the probe left hooked */

/* the receive queue: QN frames and a spare the newest goes in when the
   queue is full, so that a card's ISR always has somewhere to write */
#define QN      16
#define QSLOT   1536            /* a length word and the longest frame */

static uint8_t *queue;
static unsigned int q_head, q_tail;
static volatile unsigned int q_count;

/* the bindings (NIC_BIND), as NE2000.SYS first had them: a protocol driver
   beside the default reader - NETBEUI.SYS beside TCPIP.SYS - claims an
   Ethernet type or an 802.2 DSAP, and the frames that match go to a
   queue of their own, read by NIC_RECVB, not to NIC_RECV's */
#define BQN     8               /* frames a binding's queue holds */

static struct {
    unsigned char used;
    uint8_t  dsap;              /* with type 0: an 802.3 frame's DSAP */
    uint16_t type;              /* an Ethernet type, or 0 */
    uint8_t *q;                 /* BQN slots of QSLOT */
    unsigned int head, tail;
    volatile unsigned int count;
} binds[NIC_BINDS];

static unsigned char running;
static unsigned char polled;
static unsigned char bridge_woke; /* the WfW bridge woke the card (polled) */
static uint8_t nat_irq;           /* the native line, kept across a bridge wake */
static uint8_t nat_flags;         /* the native NICF_*, the same */
static unsigned char probe_hooked[16];

/* THE BLOCKS A LOAD TAKES.  A card's rings and buffers are net_alloc'd
   in card_find, and when the load then fails - a card that would not
   start, no memory for the queue - the kernel frees the driver's image
   and nothing else: 16K to 99K of the arena stayed gone until the next
   boot.  So what net_alloc hands out while nd_init runs is noted here,
   and a load that fails gives it all back.  Eight is more than any card
   takes (VIRTIO two, and the queue) */
#define INIT_BLOCKS 8
static void *init_block[INIT_BLOCKS];
static unsigned int init_blocks;
static unsigned char in_init;

/* ---------------------------------------------------------------- */
/* the services, wrapped                                             */
/* ---------------------------------------------------------------- */

void *net_alloc( unsigned int bytes )
{
    void *block = nds_alloc( bytes );

    if ( block != 0 && in_init && init_blocks < INIT_BLOCKS ) init_block[init_blocks++] = block;
    return block;
}

void     net_print( const char *text ) { nds_print( text ); }
uint32_t net_ticks( void )       { return nds_ticks(); }

/* ---------------------------------------------------------------- */
/* time shorter than a tick                                          */
/* ---------------------------------------------------------------- */

/* the timer's channel 0, latched: it counts down at 1,193,182 a second
   whatever the processor and the bus are */
static uint16_t pit_count( void )
{
    uint32_t flags = int_off();
    uint16_t low, high;

    outb( 0x43, 0x00 );                 /* latch channel 0 */
    low = inb( 0x40 );
    high = inb( 0x40 );
    int_back( flags );
    return (uint16_t)( ( high << 8 ) | low );
}

/* the counts gone by since LAST, LAST moved on to now (see below) */
static unsigned int pit_since( uint16_t *last )
{
    uint16_t now = pit_count();
    unsigned int got = ( now <= *last ) ? (unsigned int)( *last - now ) : (unsigned int)*last;

    *last = now;
    return got;
}

/* A WAIT MEASURED BY THE TIMER (EL3C509.SYS's wait, shared).  In the
   square-wave mode the BIOS leaves channel 0 in, the count goes down by
   two a step, so five counts in two are taken as a microsecond - longer
   than that in the other mode, never shorter.  A count that goes up has
   been reloaded, and only what was left before the reload is counted.
   The guard is for a timer that does not move: reading it is four bus
   cycles, so the guard is never what ends the wait on a machine whose
   timer runs.  An empty loop is no measure of time: on a Pentium 4 a
   5,000-pass loop is gone in a couple of microseconds, and 400,000 looks
   at a descriptor in memory are over in a few hundred - less than one
   full frame takes at 10 Mbit.  So a loop that watches the card's
   memory asks net_wait_over between its looks. */
void net_wait_begin( NET_WAIT *wait, unsigned int usec )
{
    wait->want = usec * 5 / 2;
    wait->got = 0;
    wait->guard = usec * 8 + 64;
    wait->last = pit_count();
}

int net_wait_over( NET_WAIT *wait )
{
    if ( wait->got >= wait->want || wait->guard == 0 ) return 1;
    wait->got += pit_since( &wait->last );
    wait->guard--;
    return wait->got >= wait->want || wait->guard == 0;
}

/* at least USEC microseconds: the same wait, in a loop of its own (most
   drivers ask only for this, and the loop is smaller than NET_WAIT's) */
void net_delay_us( unsigned int usec )
{
    unsigned int want = usec * 5 / 2, got = 0, guard = usec * 8 + 64;
    uint16_t last = pit_count();

    while ( got < want && guard ) {
        got += pit_since( &last );
        guard--;
    }
}

/* ---------------------------------------------------------------- */
/* what a library would have supplied                                */
/* ---------------------------------------------------------------- */

/* a doubleword at a time (INC\BLKMOVE.H): every frame the cards take in
   or send passes through here once or twice */
void net_memcpy( void *to, const void *from, unsigned int len )
{
    blk_copy( to, from, len );
}

void net_memzero( void *to, unsigned int len )
{
    blk_zero( to, len );
}

void net_strcpy( char *to, const char *from )
{
    while ( ( *to++ = *from++ ) != 0 ) ;
}

int net_mac_ok( const uint8_t *mac )
{
    int i;
    for ( i = 0; i < 6 && mac[i] == 0; i++ ) ;
    if ( i == 6 ) return 0;                     /* nobody's */
    for ( i = 0; i < 6 && mac[i] == 0xFF; i++ ) ;
    if ( i == 6 ) return 0;                     /* everybody's */
    return !( mac[0] & 1 );                     /* not a group address */
}

/* the station address as the Intel chips hold it: RAL's four bytes,
   then RAH's low two, lowest first */
void net_mac_le( uint32_t low, uint32_t high )
{
    net_mac[0] = (uint8_t)low;          net_mac[1] = (uint8_t)( low >> 8 );
    net_mac[2] = (uint8_t)( low >> 16 ); net_mac[3] = (uint8_t)( low >> 24 );
    net_mac[4] = (uint8_t)high;         net_mac[5] = (uint8_t)( high >> 8 );
}

/* a frame into a transmit buffer, a short one ended with zeros to the
   60 bytes Ethernet asks at the least (the card adds the CRC): the
   length to send */
unsigned int net_tx_fill( uint8_t *to, const uint8_t *frame, unsigned int len )
{
    net_memcpy( to, frame, len );
    if ( len >= 60 ) return len;
    net_memzero( to + len, 60 - len );
    return 60;
}

/* ---------------------------------------------------------------- */
/* the receive queue                                                 */
/* ---------------------------------------------------------------- */

uint8_t *net_rx_begin( void )
{
    return queue + ( q_count == QN ? QN : q_tail ) * QSLOT + 2;
}

/* which binding wants this frame, or -1 */
static int bind_match( const uint8_t *frame, unsigned int len )
{
    uint16_t type;
    int i;

    if ( len < NIC_HDRLEN + 1 ) return -1;
    type = (uint16_t)( ( (uint16_t)frame[12] << 8 ) | frame[13] );
    for ( i = 0; i < NIC_BINDS; i++ ) {
        if ( !binds[i].used ) continue;
        if ( binds[i].type ? type == binds[i].type
                           : ( type <= 1500 && frame[14] == binds[i].dsap ) ) return i;
    }
    return -1;
}

/* a frame copied into a binding's queue.  The card wrote it into a slot
   of QSLOT, so it is never longer than a binding's slot holds */
static void bind_put( int b, const uint8_t *frame, unsigned int len )
{
    uint8_t *slot;

    if ( binds[b].count == BQN ) {
        net_stats.rxdropped++;
        return;
    }
    if ( len > QSLOT - 2 ) len = QSLOT - 2;
    slot = binds[b].q + binds[b].tail * QSLOT;
    *(uint16_t *)slot = (uint16_t)len;
    net_memcpy( slot + 2, frame, len );
    binds[b].tail = ( binds[b].tail + 1 ) % BQN;
    binds[b].count++;
    net_stats.rxframes++;
    net_stats.rxbytes += len;
}

void net_rx_commit( unsigned int len )
{
    uint8_t *slot;
    int b;

    /* the frame is where net_rx_begin said: the tail, or the spare.  A
       frame for a binding goes to the binding's queue, even when the
       default queue is full */
    slot = queue + ( q_count == QN ? QN : q_tail ) * QSLOT;
    b = bind_match( slot + 2, len );
    if ( b >= 0 ) {
        bind_put( b, slot + 2, len );
        return;
    }
    if ( q_count == QN ) {
        net_stats.rxdropped++;
        return;
    }
    slot = queue + q_tail * QSLOT;
    *(uint16_t *)slot = (uint16_t)len;
    q_tail = ( q_tail + 1 ) % QN;
    q_count++;
    net_stats.rxframes++;
    net_stats.rxbytes += len;
}

/* ---------------------------------------------------------------- */
/* the PCI bus                                                       */
/* ---------------------------------------------------------------- */

static int bus_call( unsigned int func, REGS *r )
{
    r->eax = ( r->eax & 0xFFFF ) | ( func << 8 );
    return nds_bus( r );
}

uint32_t net_pci_cfg_read( uint32_t addr, int reg, int bytes )
{
    REGS r;

    net_memzero( &r, sizeof( r ) );
    r.ebx = addr;
    r.edx = (uint32_t)reg | ( (uint32_t)bytes << 8 );
    if ( !bus_call( BUS_PCIREAD, &r ) ) return 0xFFFFFFFFL;
    return r.eax;
}

void net_pci_cfg_write( uint32_t addr, int reg, int bytes, uint32_t value )
{
    REGS r;

    net_memzero( &r, sizeof( r ) );
    r.ebx = addr;
    r.edx = (uint32_t)reg | ( (uint32_t)bytes << 8 );
    r.ecx = value;
    bus_call( BUS_PCIWRITE, &r );
}

uint32_t net_pci_find( const PCI_ID *ids, const PCI_ID **which )
{
    REGS r;
    int  i;

    for ( i = 0; ids[i].vendor; i++ ) {
        net_memzero( &r, sizeof( r ) );
        r.ecx = ids[i].vendor;
        r.edx = ids[i].device;
        r.esi = 0;
        if ( !bus_call( BUS_PCIID, &r ) ) continue;
        net_pciaddr = r.ebx;
        if ( which ) *which = &ids[i];
        return r.ebx;
    }
    return 0;
}

uint32_t net_pci_find_one( uint16_t vendor, uint16_t device )
{
    PCI_ID one[2];

    one[0].vendor = vendor;
    one[0].device = device;
    one[1].vendor = 0;
    one[1].device = 0;
    return net_pci_find( one, 0 );
}

/* (a function at address 0 is the host bridge, never a card) */
uint32_t net_pci_find_list( uint16_t vendor, const uint16_t *devices, uint16_t *which )
{
    uint32_t addr;
    int i;

    for ( i = 0; devices[i]; i++ ) {
        addr = net_pci_find_one( vendor, devices[i] );
        if ( addr == 0 ) continue;
        if ( which ) *which = devices[i];
        return addr;
    }
    return 0;
}

/* a base address register: its base, and whether it is in I/O space.
   A 64-bit memory BAR the BIOS put above 4GB is out of reach - the
   kernel's map is 32-bit - and is refused, with the setting to change */
uint32_t net_pci_bar( uint32_t addr, int bar, int *is_io )
{
    REGS r;

    net_memzero( &r, sizeof( r ) );
    r.ebx = addr;
    r.edx = bar;
    if ( !bus_call( BUS_PCIBAR, &r ) ) { if ( is_io ) *is_io = 0; return 0; }
    if ( is_io ) *is_io = ( r.edx & BARF_IO ) ? 1 : 0;
    if ( !( r.edx & BARF_IO ) && r.edi != 0 ) {
        net_print( "The card's registers are above 4GB, where PM-DOS cannot reach them.\r\n"
                   "Turn off \"Above 4G Decoding\" in the BIOS setup.\r\n" );
        return 0;
    }
    return r.eax;
}

/* device memory made reachable: the identity map means the linear
   address is the physical one, but BUS_MAPPHYS is asked anyway so a
   region above what the boot-time map covers is mapped in */
uint32_t net_pci_map( uint32_t phys, unsigned int bytes )
{
    REGS r;

    net_memzero( &r, sizeof( r ) );
    r.ebx = phys;
    r.ecx = bytes;
    if ( !bus_call( 0x10, &r ) ) return 0;      /* BUS_MAPPHYS */
    return r.eax;
}

int net_pci_irqline( uint32_t addr )
{
    REGS r;

    net_memzero( &r, sizeof( r ) );
    r.ebx = addr;
    if ( !bus_call( BUS_PCIIRQ, &r ) ) return NIC_NOIRQ;
    if ( ( r.eax & 0xFF ) == 0xFF || ( r.eax & 0xFF ) >= 16 ) return NIC_NOIRQ;
    return (int)( r.eax & 0xFF );
}

/* the command register's I/O, memory and bus-master bits, switched on
   if the BIOS left any off */
void net_pci_enable( uint32_t addr )
{
    uint32_t cmd = net_pci_cfg_read( addr, 0x04, 2 );

    if ( ( cmd & 7 ) != 7 ) net_pci_cfg_write( addr, 0x04, 2, cmd | 7 );
}

/* ---------------------------------------------------------------- */
/* ISA Plug and Play (the kernel numbered the cards at boot)         */
/* ---------------------------------------------------------------- */

/* Decoding off, set the port and the line, decoding on - a device is
   moved with its decoding off, as the specification says.  THIS IS DONE
   EVEN FOR A CARD WHOSE REGISTERS ALREADY READ ON: the kernel re-isolates
   the Plug and Play cards at boot, after which a 3C509B reads its old
   base back but does not decode it again until its activate register is
   written (Charlie's 486, 2026-10-22: FF-FF-FF-FF-FF-FF at 300h before,
   the card's address after).  Writing it is what ISAPNP's /A does. */
int net_pnp_activate( unsigned int csn, uint16_t base, uint8_t line )
{
    REGS    r;
    uint8_t pairs[12];

    pairs[0] = 0x30;  pairs[1] = 0;
    pairs[2] = 0x60;  pairs[3] = (uint8_t)( base >> 8 );
    pairs[4] = 0x61;  pairs[5] = (uint8_t)base;
    pairs[6] = 0x70;  pairs[7] = line;
    pairs[8] = 0x71;  pairs[9] = 2;             /* edge, high */
    pairs[10] = 0x30; pairs[11] = 1;
    net_memzero( &r, sizeof( r ) );
    r.eax = (uint32_t)BUS_PNPSET << 8;
    r.edx = csn;                                /* DH = device 0 */
    r.esi = (uint32_t)pairs;
    r.ecx = 6;
    return nds_bus( &r );
}

/* the first line of MASK (bit N = IRQ N) that nobody holds, in the
   order a card is best given one - 10, 11, 5, 9, 3, 15, 12, 4, a nibble
   each from the low end of PNP_PREF (a constant: NETCORE's data is in
   every driver, its unused functions are not); 0 if none */
#define PNP_PREF    0x4CF395BAUL

uint8_t net_pnp_free_line( uint32_t mask )
{
    uint32_t pref;
    uint8_t  line;
    REGS r;

    for ( pref = PNP_PREF; pref; pref >>= 4 ) {
        line = (uint8_t)( pref & 15 );
        if ( !( mask & ( 1L << line ) ) ) continue;
        net_memzero( &r, sizeof( r ) );
        r.eax = (uint32_t)BUS_IRQSTAT << 8;
        r.edx = line;
        if ( nds_bus( &r ) && ( r.eax & ( IRQF_KERNEL | IRQF_HOOKED | IRQF_OPEN | IRQF_DEAD ) ) ) continue;
        return line;
    }
    return 0;
}

/* ---------------------------------------------------------------- */
/* the interrupt line, found by making an ISA card interrupt          */
/* ---------------------------------------------------------------- */

static const uint8_t probe_lines[] = { 3, 4, 5, 9, 10, 11, 12, 15, 0 };

void net_irq_probe_begin( void )
{
    int i;

    net_memzero( probe_hooked, sizeof( probe_hooked ) );
    net_probe_hit = NIC_NOIRQ;
    net_probing = 1;
    for ( i = 0; probe_lines[i]; i++ ) {
        if ( nds_irqhook( probe_lines[i] ) ) probe_hooked[probe_lines[i]] = 1;
    }
}

void net_irq_probe_end( void )
{
    int i;

    net_probing = 0;
    for ( i = 0; probe_lines[i]; i++ ) {
        if ( probe_hooked[probe_lines[i]] && probe_lines[i] != net_probe_hit ) {
            nds_irqunhook( probe_lines[i] );
        }
    }
    net_irq = net_probe_hit;
    probe_kept = net_probe_hit;
}

/* a line the probe left hooked, let go: the card was not found after
   all, or /I: or /POLL said otherwise */
static void probe_drop( void )
{
    if ( probe_kept != NIC_NOIRQ ) nds_irqunhook( probe_kept );
    probe_kept = NIC_NOIRQ;
}

/* ---------------------------------------------------------------- */
/* the DEVICE= line: /P:port (hex), /M:mem (hex), /I:line (decimal)   */
/* ---------------------------------------------------------------- */

static uint32_t num_after( const char *text, int hex, uint32_t none )
{
    uint32_t value = 0;
    int digits = 0, digit;
    char ch;

    for ( ;; text++ ) {
        ch = *text;
        if ( ch >= '0' && ch <= '9' ) digit = ch - '0';
        else if ( hex && ( ch | 0x20 ) >= 'a' && ( ch | 0x20 ) <= 'f' ) digit = ( ch | 0x20 ) - 'a' + 10;
        else break;
        if ( value > 0x0FFFFFFFL ) value = 0xFFFFFFFFL;     /* too long: stays too big */
        else value = value * ( hex ? 16 : 10 ) + digit;
        digits++;
    }
    return digits ? value : none;
}

/* the DEVICE= line past the driver's own path */
static const char *line_args( const char *line )
{
    while ( *line && *line != ' ' && *line != '\t' && *line != '\r' && *line != '\n' ) line++;
    return line;
}

/* /NAME on the line, in any case, and not the start of a longer word
   (/10 is not found in /100).  Only while net_line is set: the load */
int net_switch( const char *name )
{
    const char *at;
    char ch;
    int  i;

    if ( net_line == 0 ) return 0;
    for ( at = line_args( net_line ); *at && *at != '\r' && *at != '\n'; at++ ) {
        if ( *at != '/' ) continue;
        for ( i = 0; name[i] && ( at[1 + i] | 0x20 ) == ( name[i] | 0x20 ); i++ ) ;
        if ( name[i] ) continue;
        ch = (char)( at[1 + i] | 0x20 );
        if ( ( ch >= 'a' && ch <= 'z' ) || ( ch >= '0' && ch <= '9' ) ) continue;
        return 1;
    }
    return 0;
}

static void parse_line( const char *line )
{
    const char *p;

    for ( p = line_args( line ); *p && *p != '\r' && *p != '\n'; p++ ) {
        if ( *p != '/' ) continue;
        if ( ( p[1] | 0x20 ) == 'p' && p[2] == ':' ) {
            if ( p[3] == '0' && ( p[4] | 0x20 ) == 'x' ) p += 2;
            net_opt_port = num_after( p + 3, 1, 0 );
        } else if ( ( p[1] | 0x20 ) == 'm' && p[2] == ':' ) {
            if ( p[3] == '0' && ( p[4] | 0x20 ) == 'x' ) p += 2;
            net_opt_mem = num_after( p + 3, 1, 0 );
        } else if ( ( p[1] | 0x20 ) == 'i' && p[2] == ':' ) {
            uint32_t value = num_after( p + 3, 0, NIC_NOIRQ );
            net_opt_irq = (uint8_t)( value > 15 ? NIC_NOIRQ : value );
        } else if ( ( p[1] | 0x20 ) == 'p' && ( p[2] | 0x20 ) == 'o' ) {
            net_opt_poll = 1;           /* /POLL - no interrupt, clock only */
        }
    }
}

/* a /P: port no card can have: 00-FFh are the motherboard's (DMA, the
   interrupt controllers, the timer, the keyboard), and a port number
   has 16 bits.  num_after leaves a number too long to read at
   FFFFFFFFh, so that is refused too.  0 is no /P: at all. */
static int port_bad( uint32_t port )
{
    return port != 0 && ( port < 0x100 || port > 0xFFFF );
}

/* ---------------------------------------------------------------- */
/* saying what was found                                             */
/* ---------------------------------------------------------------- */

static void add_str( char *to, const char *from )
{
    while ( *to ) to++;
    net_strcpy( to, from );
}

static void add_hex( char *to, uint32_t value, int digits )
{
    int shift;
    while ( *to ) to++;
    for ( shift = ( digits - 1 ) * 4; shift >= 0; shift -= 4 ) *to++ = "0123456789ABCDEF"[( value >> shift ) & 15];
    *to = 0;
}

static void add_dec( char *to, unsigned int value )
{
    char d[12];
    int  n = 0;
    while ( *to ) to++;
    do { d[n++] = (char)( '0' + value % 10 ); value /= 10; } while ( value );
    while ( n ) *to++ = d[--n];
    *to = 0;
}

/* TEXT on the end of net_name, as much as fits */
void net_name_add( const char *text )
{
    char *to = net_name;
    int  left = (int)sizeof( net_name ) - 1;

    while ( *to && left ) { to++; left--; }
    while ( *text && left ) { *to++ = *text++; left--; }
    *to = 0;
}

/* a load that failed: the blocks it took, given back */
static void init_undo( void )
{
    while ( init_blocks ) nds_free( init_block[--init_blocks] );
    in_init = 0;
    queue = 0;
}

static void say_found( void )
{
    char text[128];
    int  i;

    text[0] = 0;
    add_str( text, net_name );
    add_str( text, " at " );
    if ( net_port ) { add_hex( text, net_port, net_port > 0xFFF ? 4 : 3 ); add_str( text, "h" ); }
    else { add_str( text, "mem " ); add_hex( text, net_mem, 8 ); add_str( text, "h" ); }
    if ( net_irq == NIC_NOIRQ ) add_str( text, ", polled" );
    else { add_str( text, ", IRQ " ); add_dec( text, net_irq ); }
    add_str( text, ", " );
    for ( i = 0; i < 6; i++ ) { if ( i ) add_str( text, "-" ); add_hex( text, net_mac[i], 2 ); }
    add_str( text, "\r\n" );
    net_print( text );
}

/* ---------------------------------------------------------------- */
/* the entries NDSTART.ASM calls                                     */
/* ---------------------------------------------------------------- */

int __cdecl nd_init( const char *line )
{
    char msg[64];
    int  failed;

    parse_line( line );
    if ( port_bad( net_opt_port ) ) {
        net_print( "the /P: port must be from 100 to FFFF\r\n" );
        return 1;
    }
    net_line = line;
    in_init = 1;
    if ( card_find() ) {
        net_line = 0;
        probe_drop();
        init_undo();
        msg[0] = 0;
        add_str( msg, net_name[0] ? net_name : "This card" );
        add_str( msg, ": not found\r\n" );
        net_print( msg );
        return 1;
    }
    queue = net_alloc( ( QN + 1 ) * QSLOT );
    if ( queue == 0 ) {
        net_line = 0;
        probe_drop();
        init_undo();
        net_print( "no memory for the receive queue\r\n" );
        return 1;
    }
    /* the line a card already knows (PCI, or an ISA card that read it
       off the card) is hooked here.  One that an ISA card found in
       card_find by making itself interrupt (net_irq_probe_begin/end,
       with net_probe_isr) is hooked already, and kept; a card that
       found none is left polled */
    if ( net_opt_irq != NIC_NOIRQ ) net_irq = net_opt_irq;
    if ( net_opt_poll ) net_irq = NIC_NOIRQ;    /* /POLL: force the clock path */
    if ( probe_kept != net_irq ) probe_drop();
    if ( net_irq != NIC_NOIRQ && net_irq != probe_kept ) {
        if ( !nds_irqhook( net_irq ) ) net_irq = NIC_NOIRQ;
    }
    probe_kept = NIC_NOIRQ;                     /* net_irq's now, unhooked as it is */
    polled = (unsigned char)( net_irq == NIC_NOIRQ );
    if ( polled ) net_flags |= NICF_POLLED;
    nds_tickhook();
    failed = card_setup();
    net_line = 0;
    if ( failed ) {
        net_print( "the card would not start\r\n" );
        /* the kernel frees this driver: the card quieted first, so that
           it neither interrupts nor writes into the rings given back
           below, then the line, the clock, the queue and the rings let
           go of */
        card_stop();
        nds_tickunhook();
        if ( net_irq != NIC_NOIRQ ) nds_irqunhook( net_irq );
        init_undo();
        return 1;
    }
    in_init = 0;
    init_blocks = 0;                            /* the driver's for good */
    running = 1;
    say_found();
    return 0;
}

void __cdecl nd_park( int back )
{
    uint32_t flags = int_off();
    uint8_t  keep_irq, keep_flags;

    if ( !back ) {
        if ( running ) card_stop();
        running = 0;
    } else {
        if ( bridge_woke ) {
            /* undo a bridge wake: the native line and flags come back, so
               the kernel runs the card on its interrupt again, not polled */
            net_irq = nat_irq;
            net_flags = nat_flags;
            polled = (unsigned char)( net_irq == NIC_NOIRQ );
            bridge_woke = 0;
        }
        /* card_find sets the line and the flags afresh, as at the load;
           what nd_init settled on - /I:, /POLL, NICF_POLLED - is kept.
           Without this a card loaded with /POLL came back from a park
           with its interrupt on, on a line nobody had hooked (found
           writing IXGBE.SYS, 2026-11-14) */
        keep_irq = net_irq;
        keep_flags = net_flags;
        if ( !card_find() ) {
            net_irq = keep_irq;
            net_flags = keep_flags;
            if ( !card_setup() ) running = 1;
        }
    }
    int_back( flags );
}

void __cdecl nd_halt( void )
{
    if ( running ) card_stop();
    running = 0;
}

int __cdecl nd_irq( uint32_t line )
{
    if ( net_probing ) {                        /* the card making itself
                                                   interrupt: which line? */
        if ( net_probe_isr != 0 && net_probe_isr() ) {
            net_probe_hit = (uint8_t)line;
            return 1;
        }
        return 0;
    }
    if ( !running ) return 0;
    if ( card_service() ) { net_stats.irqs++; return 1; }
    return 0;
}

/* the clock drains the card as a backstop to its interrupt line, every
   tick, whether the card is polled or its line simply did not deliver
   this one.  card_service is safe to call when nothing is pending (it
   returns at once) and the clock is a kernel interrupt like the card's,
   so the two never run at once.  This keeps receive latency to a tick
   even on an emulated card whose interrupt is unreliable */
void __cdecl nd_tick( void )
{
    if ( !running || net_probing ) return;
    card_service();
}

/* ONE SEND AND ONE TAKING OF A FRAME AT A TIME.  A CALL runs with
   interrupts on - the redirector's always, a program's since 2026-12-07 -
   and the clock's tick is where the protocol drivers make theirs
   (TCPIP's and NETBEUI's ticks send, and ask for frames, through
   NDS_NICCALL).  So NIC_SEND, NIC_RECV and NIC_RECVB each run whole with
   interrupts off, as they always did when the caller was a tick.  Before,
   a tick's send could come into the middle of a program's card_send and
   take the same transmit slot; and a tick's NIC_RECV could take the frame
   a program's NIC_RECV was still copying, after which both moved the
   head on: one frame handed out twice and the next one skipped - and
   when that frame was the only one queued, the count went below zero and
   old slots were handed out as new frames from then on (found reading
   for NICTEST's lost replies, 2026-12-08).  The longest wait inside is a
   card's for a free transmit slot, which a tick's send already made with
   interrupts off.
   PMDOS.386 calls the card through here too, by the bridge (its NDIS
   face's raw frames): a change to the NIC_* functions or their blocks
   means updating CMD\PMDOS386\pmdos386.asm too (the note above BRG_SIGVAL
   in INC\PMDOS.INC says what an older PMDOS.386 does then). */
int __cdecl nd_call( uint32_t fn, void *buf, uint32_t len, uint32_t *answer )
{
    NIC_INFOBLOCK *info;
    NIC_STATBLOCK *st;
    uint32_t flags;
    unsigned int got;
    uint8_t *slot;
    int sent;

    switch ( fn ) {
    case NIC_INFO:
        if ( len < NICI_LEN ) return ERR_BADLEN;
        info = (NIC_INFOBLOCK *)buf;
        net_memzero( info, NICI_LEN );
        net_memcpy( info->mac, net_mac, 6 );
        info->kind = NICK_ETHERNET;
        info->bus = net_bus;
        info->mtu = 1500;
        info->port = net_port;
        info->irq = net_irq;
        info->flags = net_flags;
        info->pciaddr = net_pciaddr;
        net_strcpy( info->name, net_name );
        *answer = NICI_LEN;
        return 0;

    case NIC_SEND:
        if ( len < NIC_MINFRAME || len > NIC_MAXFRAME ) return ERR_BADLEN;
        flags = int_off();
        sent = running && card_send( (const uint8_t *)buf, len );
        if ( sent ) {
            net_stats.txframes++;
            net_stats.txbytes += len;
        }
        int_back( flags );
        if ( !sent ) return ERR_GENERAL;
        *answer = len;
        return 0;

    case NIC_RECV:
        flags = int_off();
        got = 0;
        if ( q_count != 0 ) {
            slot = queue + q_head * QSLOT;
            got = *(uint16_t *)slot;
            net_memcpy( buf, slot + 2, got < len ? got : len );
            q_head = ( q_head + 1 ) % QN;
            q_count--;
        }
        int_back( flags );
        *answer = got;
        return 0;

    case NIC_BIND: {
        const uint8_t *req = (const uint8_t *)buf;
        uint16_t type;
        int i;

        if ( len < NICB_LEN ) return ERR_BADLEN;
        type = *(const uint16_t *)req;
        for ( i = 0; i < NIC_BINDS && binds[i].used; i++ ) ;
        if ( i == NIC_BINDS ) return ERR_GENERAL;
        if ( binds[i].q == 0 ) binds[i].q = net_alloc( BQN * QSLOT );
        if ( binds[i].q == 0 ) return ERR_GENERAL;
        binds[i].type = type;
        binds[i].dsap = (uint8_t)( type ? 0 : req[2] );
        binds[i].head = binds[i].tail = 0;
        binds[i].count = 0;
        flags = int_off();
        binds[i].used = 1;              /* the card's handler may use it from now */
        int_back( flags );
        *answer = (uint32_t)( i + 1 );
        return 0;
    }

    case NIC_RECVB: {
        uint32_t b;

        if ( len < 4 ) return ERR_BADLEN;
        b = *(uint32_t *)buf;
        if ( b < 1 || b > NIC_BINDS || !binds[b - 1].used ) return ERR_BADDATA;
        b--;
        flags = int_off();
        got = 0;
        if ( binds[b].count != 0 ) {
            slot = binds[b].q + binds[b].head * QSLOT;
            got = *(uint16_t *)slot;
            net_memcpy( (uint8_t *)buf + 4, slot + 2, got < len - 4 ? got : len - 4 );
            binds[b].head = ( binds[b].head + 1 ) % BQN;
            binds[b].count--;
        }
        int_back( flags );
        *answer = got;
        return 0;
    }

    case NIC_STATS:
        if ( len < NICS_LEN ) return ERR_BADLEN;
        st = (NIC_STATBLOCK *)buf;
        flags = int_off();
        net_memcpy( st, &net_stats, NICS_LEN );
        st->queued = q_count;
        int_back( flags );
        *answer = NICS_LEN;
        return 0;

    case NIC_SERVICE:
        /* take whatever has arrived off the card's ring into the queue,
           as nd_irq/nd_tick do - the WfW bridge drives this with
           interrupts off, so NIC_RECV then finds the frames */
        *answer = running ? (uint32_t)card_service() : 0;
        return 0;

    case NIC_WAKE:
        /* the WfW bridge brings the parked card back up to receive while
           Windows owns the machine.  It comes up polled - its own
           interrupt line masked (card_setup reads NICF_POLLED) - so no
           interrupt is left unserviced under Windows; the bridge's tick
           drains the ring.  The native line is kept for the un-park. */
        flags = int_off();
        if ( !bridge_woke ) {
            nat_irq = net_irq;
            nat_flags = net_flags;
            bridge_woke = 1;
        }
        net_flags |= NICF_POLLED;
        net_irq = NIC_NOIRQ;
        polled = 1;
        if ( !card_setup() ) running = 1;
        int_back( flags );
        *answer = running;
        return 0;

    case NIC_WAKE_IRQ:
        /* the WfW bridge brings the parked card back up with its interrupt
           line LIVE, for the bridge's VPICD handler to field: the card
           comes up exactly as the native kernel runs it (IMR enabled,
           card_setup reads NICF_POLLED), so it asserts its line on
           receive.  The native line and flags are kept for the un-park;
           if a polled wake ran first, it is undone here. */
        flags = int_off();
        if ( !bridge_woke ) {
            nat_irq = net_irq;
            nat_flags = net_flags;
            bridge_woke = 1;
        } else {
            net_irq = nat_irq;
            net_flags = nat_flags;
        }
        net_flags = (uint8_t)( net_flags & ~NICF_POLLED );
        polled = 0;
        if ( !card_setup() ) running = 1;
        int_back( flags );
        *answer = running;
        return 0;
    }
    return ERR_FUNC;
}
