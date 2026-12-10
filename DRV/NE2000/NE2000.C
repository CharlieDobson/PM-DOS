/*
 * NE2000.C - NE2000.SYS, a 32-bit driver for the DP8390 family
 *
 * The first card driver of the network stack (INC\NIC.INC), for the
 * card everybody cloned: the National DP8390 behind an NE2000's ports,
 * which is the NE1000 and NE2000 themselves, the Realtek RTL8019AS on
 * ISA and the RTL8029AS on PCI, and the clones of those.  It is the
 * card every emulator has - QEMU's ne2k_isa and ne2k_pci, 86Box's
 * NE1000, NE2000, RTL8019AS and RTL8029AS, DOSBox-X's NE2000 - and
 * the card the first version of everything above it is proved on.
 *
 * HOW THE CARD WORKS.  The 8390 owns 8K (NE1000) or 16K (NE2000) of
 * memory on the card, in 256-byte pages, that the processor reaches
 * only through the chip's "remote DMA": an address and a count are
 * written to its registers and the bytes go through one data port,
 * a byte or a word at a time.  A frame to send is written into the
 * transmit pages and the chip is told to send them.  Frames that
 * arrive go into a ring of the remaining pages, each with a 4-byte
 * header the chip writes - its status, the page after it, its length
 * - and two registers mark the ring: CURR, where the chip will put
 * the next frame, and BNRY, the last page the driver has emptied,
 * which the chip will not write past.  Draining the ring is reading
 * from BNRY+1 up to CURR and moving BNRY along, and that is what the
 * interrupt handler does, into a queue of this driver's own, because
 * the ring is sixty pages and the queue is where NIC_RECV reads from.
 *
 * ONE PORT FOR DATA AND NO BUS MASTERING is why the card is simple
 * and slow: every byte crosses the ISA bus twice, once into the card
 * and once out.  Nothing here waits for the wire except where it
 * must - a frame cannot be loaded while the one before it is being
 * sent, which is 1.2 ms at most - and every wait is bounded by a
 * count, so a card that has died takes a call down, not the machine.
 *
 * FINDING THE CARD.  /P:port names its first port and /I:line its
 * interrupt; without /P: the PCI bus is asked for the 8029 and its
 * clones first, then ISA Plug and Play for an RTL8019AS or anything
 * that calls itself an NE2000 (PNP80D6) - such a card answers at no
 * port until it is given one, and the kernel's Plug and Play
 * services give it 300h, or the first port of its range, and a line
 * it allows that nothing else here has - and then the usual ISA
 * ports are tried: 300h, 280h, 320h, 340h, 360h.  A card is one
 * whose reset is acknowledged and
 * whose address PROM reads back as an 8390's: the station address
 * doubled, byte by byte, as the 16-bit cards present it, or single
 * as an NE1000 does, with the 'W' or 'B' pair the makers put after
 * it.  Which of the two the PROM is also says whether the card takes
 * words or bytes.  Without /I: the line is found by making the card
 * interrupt - a remote DMA of nothing - with a handler on every line
 * a card could be jumpered to, and keeping the one that was called;
 * a card whose line is found by nobody is served from the clock
 * instead, eighteen times a second, which is slow and works.
 *
 * WHAT IS NOT HERE: the card's multicast filter (the stack has no
 * use for it until it speaks IPv6 or mDNS), a second transmit buffer
 * (a frame is loaded only when the last is away), and the shared-
 * memory cousins of the 8390 - the WD8003, the 3C503 - which reach
 * the same chip through a window of memory rather than a port and
 * are a driver of their own.  The chip's half of this driver -
 * starting it, the ring, the overflow, a frame sent - is DRV\DP8390.C,
 * which WD80X3.SYS shares; this file is the board, the remote DMA and
 * the queue.
 *
 * Built by BUILD.CMD: wcc386 -3r -s -zl, behind DRV\NDSTART.ASM, with
 * DRV\DP8390.C, linked twice and put together by D32DRV.  No C
 * library: the few routines one would supply are at the bottom.
 */
#define ND_DRIVER
#include "ndrv.h"
#include "nic.h"
#include "dp8390.h"

/* ---------------------------------------------------------------- */
/* the processor: ports and the interrupt flag, in ring 0           */
/* ---------------------------------------------------------------- */

uint8_t  inb( uint16_t port );
#pragma aux inb = "in al,dx" parm [dx] value [al] modify exact [al];
uint16_t inw( uint16_t port );
#pragma aux inw = "in ax,dx" parm [dx] value [ax] modify exact [ax];
void     outb( uint16_t port, uint8_t value );
#pragma aux outb = "out dx,al" parm [dx] [al] modify exact [];
void     outw( uint16_t port, uint16_t value );
#pragma aux outw = "out dx,ax" parm [dx] [ax] modify exact [];
void     insb( uint16_t port, void *buf, unsigned int bytes );
#pragma aux insb = "rep insb" parm [dx] [edi] [ecx] modify exact [edi ecx];
void     insw( uint16_t port, void *buf, unsigned int words );
#pragma aux insw = "rep insw" parm [dx] [edi] [ecx] modify exact [edi ecx];
void     outsb( uint16_t port, const void *buf, unsigned int bytes );
#pragma aux outsb = "rep outsb" parm [dx] [esi] [ecx] modify exact [esi ecx];
void     outsw( uint16_t port, const void *buf, unsigned int words );
#pragma aux outsw = "rep outsw" parm [dx] [esi] [ecx] modify exact [esi ecx];
uint32_t int_off( void );
#pragma aux int_off = "pushfd" "pop eax" "cli" value [eax] modify exact [eax];
void     int_back( uint32_t flags );
#pragma aux int_back = "push eax" "popfd" parm [eax] modify exact [];

/* ---------------------------------------------------------------- */
/* the board around the DP8390 (the chip's registers: DP8390.H)      */
/* ---------------------------------------------------------------- */

#define NE_DATA     0x10    /* the remote DMA port */
#define NE_RESET    0x1F

/* where the chip's memory is, in pages: 8K from 20h on an NE1000, 16K
   from 40h on an NE2000; TX_PAGES of it hold the longest frame to send
   and the rest is the receive ring */

/* how long a bounded wait is - port reads, a microsecond each on real
   hardware and nothing on an emulator */
#define SPIN_RESET  100000L
#define SPIN_RDC    200000L

/* ---------------------------------------------------------------- */
/* the driver's state                                                */
/* ---------------------------------------------------------------- */

#define QN          16                  /* frames the queue holds */
#define QSLOT       1536                /* a slot: a length word and
                                           the longest frame, rounded */
#define PROBE_WAIT  4                   /* ticks a line may take */

static uint16_t port;                   /* the card's first port */
static uint8_t  irq = NIC_NOIRQ;        /* its line, or polled */
static uint8_t  bus;                    /* NICB_* */
static uint32_t pciaddr;
static uint8_t  mac[6];
static unsigned char running;           /* set up and started */
static unsigned char parked;            /* Windows has the machine */
static unsigned char probing;           /* the line is being looked for */
static volatile uint8_t probe_line = NIC_NOIRQ; /* ...and this one answered,
                                                written by the handler */
static unsigned char polled;            /* the clock reads the card */
static unsigned char tick_seen;         /* the clock saw the card asking
                                           last tick too */
static char     card_name[32];

static uint8_t *queue;                  /* QN + 1 slots: the last is
                                           where a frame goes when the
                                           queue is full */
static unsigned int q_head, q_tail;
static volatile unsigned int q_count;   /* the handler raises it */
static uint8_t  txbuf[1536];            /* a frame padded, on its way
                                           to the card */

static NIC_STATBLOCK stats;

/* the options on the DEVICE= line */
static uint32_t opt_port;               /* /P:, 0 for none */
static uint32_t opt_irq = NIC_NOIRQ;    /* /I: */

/* the PCI cards that are an NE2000 behind their first base register */
static const struct { uint16_t vendor, device; const char *name; } pci_cards[] = {
    { 0x10EC, 0x8029, "RTL8029AS" },
    { 0x1050, 0x0940, "Winbond W89C940" },
    { 0x11F6, 0x1401, "Compex RL2000" },
    { 0x8E2E, 0x3000, "KTI ET32P2" },
    { 0x4A14, 0x5000, "NetVin NV5000" },
    { 0x1106, 0x0926, "VIA VT86C926" },
    { 0x10BD, 0x0E34, "SureCom NE34" },
    { 0x12C3, 0x0058, "Holtek HT80232" },
    { 0x12C3, 0x5598, "Holtek HT80229" },
    { 0,      0,      0 }
};

static const uint16_t isa_ports[] = { 0x300, 0x280, 0x320, 0x340, 0x360, 0 };

/* the lines an NE2000 can be jumpered to, tried in this order */
static const uint8_t probe_lines[] = { 3, 4, 5, 9, 10, 11, 12, 15, 0 };

static void str_cpy( char *to, const char *from );
static void str_cat( char *to, const char *from );
static void str_hex( char *to, uint32_t value, int digits );
static void str_dec( char *to, unsigned int value );
static void mem_copy( void *to, const void *from, unsigned int len );
static void mem_zero( void *to, unsigned int len );

/* ---------------------------------------------------------------- */
/* the card's memory, through the remote DMA port                    */
/* ---------------------------------------------------------------- */

/* the card is running or in loopback: the chip must be started for
   its DMA to move, which is why set-up puts it in loopback first */
static void remote_read( uint16_t addr, void *buf, unsigned int len )
{
    outb( port + NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
    outb( port + NE_RBCR0, (uint8_t)len );
    outb( port + NE_RBCR1, (uint8_t)( len >> 8 ) );
    outb( port + NE_RSAR0, (uint8_t)addr );
    outb( port + NE_RSAR1, (uint8_t)( addr >> 8 ) );
    outb( port + NE_CR, CR_PAGE0 | CR_RD0 | CR_STA );
    if ( dp_word ) {
        insw( port + NE_DATA, buf, ( len + 1 ) / 2 );
    } else {
        insb( port + NE_DATA, buf, len );
    }
    outb( port + NE_ISR, ISR_RDC );
}

/* a write, and the wait for the chip to say it has it all: on a card
   that never says so the frame may still go, so the wait is counted
   and not believed */
static int remote_write( uint16_t addr, const void *buf, unsigned int len )
{
    unsigned int n;

    outb( port + NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
    outb( port + NE_ISR, ISR_RDC );
    outb( port + NE_RBCR0, (uint8_t)len );
    outb( port + NE_RBCR1, (uint8_t)( len >> 8 ) );
    outb( port + NE_RSAR0, (uint8_t)addr );
    outb( port + NE_RSAR1, (uint8_t)( addr >> 8 ) );
    outb( port + NE_CR, CR_PAGE0 | CR_RD1 | CR_STA );
    if ( dp_word ) {
        outsw( port + NE_DATA, buf, len / 2 );
    } else {
        outsb( port + NE_DATA, buf, len );
    }
    for ( n = 0; n < SPIN_RDC; n++ ) {
        if ( inb( port + NE_ISR ) & ISR_RDC ) break;
    }
    outb( port + NE_ISR, ISR_RDC );
    return n < SPIN_RDC;
}

/* ---------------------------------------------------------------- */
/* the receive queue                                                 */
/* ---------------------------------------------------------------- */

static uint8_t *q_slot( unsigned int index )
{
    return queue + index * QSLOT;
}

/* the slot the next frame is read into: the tail, or the spare when
   the queue is full (the frame is then dropped, and counted) */
static uint8_t *q_fill_slot( void )
{
    return q_slot( q_count == QN ? QN : q_tail );
}

/* the bindings (NIC_BIND): a protocol driver other than the default
   reader - NETBEUI.SYS beside TCPIP.SYS - claims an Ethernet type or an
   802.2 DSAP, and the frames that match are queued for it apart from
   NIC_RECV's.  Filled by the handler, emptied by NIC_RECVB */
#define BQN         8                   /* frames a binding's queue holds */

static struct {
    unsigned char used;
    uint8_t  dsap;                      /* with type 0: an 802.3 frame's DSAP */
    uint16_t type;                      /* an Ethernet type, or 0 */
    uint8_t *q;                         /* BQN slots of QSLOT */
    unsigned int head, tail;
    volatile unsigned int count;
} binds[NIC_BINDS];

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

static void bind_put( int b, const uint8_t *frame, unsigned int len )
{
    uint8_t *slot;

    if ( binds[b].count == BQN ) {
        stats.rxdropped++;
        return;
    }
    slot = binds[b].q + binds[b].tail * QSLOT;
    *(uint16_t *)slot = (uint16_t)len;
    mem_copy( slot + 2, frame, len );
    binds[b].tail = ( binds[b].tail + 1 ) % BQN;
    binds[b].count++;
    stats.rxframes++;
    stats.rxbytes += len;
}

static void q_filled( unsigned int len )
{
    int b = bind_match( q_fill_slot() + 2, len );

    if ( b >= 0 ) {                     /* another protocol's: its own queue */
        bind_put( b, q_fill_slot() + 2, len );
        return;
    }
    if ( q_count == QN ) {
        stats.rxdropped++;
        return;
    }
    *(uint16_t *)q_slot( q_tail ) = (uint16_t)len;
    q_tail = ( q_tail + 1 ) % QN;
    q_count++;
    stats.rxframes++;
    stats.rxbytes += len;
}

/* ---------------------------------------------------------------- */
/* what the chip's half (DP8390.C) asks of the board                 */
/* ---------------------------------------------------------------- */

/* the chip's memory, through the remote DMA */
void dp_read( uint16_t addr, void *buf, unsigned int len )
{
    remote_read( addr, buf, len );
}

/* a frame from the ring goes into the queue's next slot, after its
   length word; there is room for one byte more than the longest frame,
   which a word read of an odd length writes */
uint8_t *dp_rx_slot( void )
{
    return q_fill_slot() + 2;
}

void dp_rx_done( unsigned int len )
{
    q_filled( len );
}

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

/* AT LEAST USEC MICROSECONDS, by the timer (the overflow's 1.6 ms):
   NETCORE.C's wait, which this driver does not link.  In the square-wave
   mode the BIOS leaves channel 0 in, the count goes down by two a step,
   so five counts in two are taken as a microsecond - longer than that in
   the other mode, never shorter.  A count that goes up has been reloaded,
   and only what was left before the reload is counted.  The guard ends
   the wait on a timer that does not move; a look is four trips across
   the bus, so it is never what ends the wait on one that does */
void dp_delay_us( unsigned int usec )
{
    uint32_t want = (uint32_t)usec * 5 / 2, got = 0, guard = (uint32_t)usec * 8 + 64;
    uint16_t last = pit_count(), now;

    while ( got < want && guard-- > 0 ) {
        now = pit_count();
        got += ( now <= last ) ? (uint32_t)( last - now ) : (uint32_t)last;
        last = now;
    }
}

/* ---------------------------------------------------------------- */
/* the card                                                          */
/* ---------------------------------------------------------------- */

/* the reset port: reading it resets the chip, writing it back is
   what the NE2000's own driver did, and the stopped chip says so in
   the status register.  1 if it did */
static int card_reset( void )
{
    unsigned int n;

    outb( port + NE_RESET, inb( port + NE_RESET ) );
    for ( n = 0; n < SPIN_RESET; n++ ) {
        if ( inb( port + NE_ISR ) & ISR_RST ) break;
    }
    outb( port + NE_ISR, 0xFF );
    return n < SPIN_RESET;
}

/* the address PROM, 32 bytes at the start of the card's memory, read
   with the chip stopped and in loopback.  1 if it is an 8390's and
   the station address is a usable one; mac[] and dp_word are set */
static int card_prom( int try_word )
{
    uint8_t prom[32];
    int i, doubled, pair;

    dp_word = (unsigned char)try_word;
    outb( port + NE_CR, CR_PAGE0 | CR_RD2 | CR_STP );
    outb( port + NE_DCR, (uint8_t)( DCR_FT1 | DCR_LS | ( dp_word ? DCR_WTS : 0 ) ) );
    outb( port + NE_RBCR0, 0 );
    outb( port + NE_RBCR1, 0 );
    outb( port + NE_IMR, 0 );
    outb( port + NE_ISR, 0xFF );
    outb( port + NE_RCR, RCR_MON );
    outb( port + NE_TCR, TCR_LB );
    remote_read( 0, prom, 32 );

    doubled = 1;
    for ( i = 0; i < 32; i += 2 ) {
        if ( prom[i] != prom[i + 1] ) doubled = 0;
    }
    if ( doubled ) {
        pair = prom[28] == prom[30] && ( prom[28] == 'W' || prom[28] == 'B' );
        if ( !pair ) return 0;
        for ( i = 0; i < 6; i++ ) mac[i] = prom[i * 2];
    } else {
        pair = prom[14] == prom[15] && ( prom[14] == 'W' || prom[14] == 'B' );
        if ( !pair ) return 0;
        for ( i = 0; i < 6; i++ ) mac[i] = prom[i];
    }
    /* a station address: not nobody's, not everybody's, not a group's */
    for ( i = 0; i < 6 && mac[i] == 0; i++ ) ;
    if ( i == 6 ) return 0;
    for ( i = 0; i < 6 && mac[i] == 0xFF; i++ ) ;
    if ( i == 6 ) return 0;
    if ( mac[0] & 1 ) return 0;
    return 1;
}

/* is there an 8390 at port?  A reset it acknowledges and a PROM that
   reads as one, in words first and then in bytes */
static int card_probe( void )
{
    if ( inb( port + NE_CR ) == 0xFF ) return 0;
    if ( !card_reset() ) return 0;
    if ( card_prom( 1 ) ) return 1;
    if ( !card_reset() ) return 0;
    return card_prom( 0 );
}

/* from a stopped chip to a running one (DP8390.C) */
static void card_setup( void )
{
    dp_base = port;
    dp_stats = &stats;
    dp_setup( mac, 0, (uint8_t)( polled ? 0 : IMR_WANTED ) );
    running = 1;
}

/* a frame to the wire.  Interrupts off, so that the handler's reads
   of the ring do not land in the middle of this write - and from the
   first line, because txbuf is the one buffer every send is made up
   in: a send from the clock's tick (TCPIP's, NETBEUI's) that came in
   while a program's send was still copying wrote its own frame there,
   and the program's frame then went out with the tick's first bytes
   (found reading, 2026-12-08).  1 if the card took it */
static int card_send( const uint8_t *frame, unsigned int len )
{
    unsigned int loaded;
    uint32_t flags;
    int ok;

    flags = int_off();
    mem_copy( txbuf, frame, len );
    if ( len < 60 ) {
        mem_zero( txbuf + len, 60 - len );
        len = 60;
    }
    loaded = ( len + 1 ) & ~1L;
    if ( !dp_tx_wait() ) {
        int_back( flags );
        return 0;
    }
    ok = remote_write( (uint16_t)( (unsigned int)dp_tx_page << 8 ), txbuf, loaded );
    dp_tx_go( len );
    stats.txframes++;
    stats.txbytes += len;
    if ( !ok ) stats.txerrors++;
    int_back( flags );
    return 1;
}

/* ---------------------------------------------------------------- */
/* finding the card                                                  */
/* ---------------------------------------------------------------- */

/* the PCI bus: the first function that is one of the cards above.
   1 with port, pciaddr, irq and card_name set */
static int find_pci( void )
{
    REGS     r;
    int      i;
    uint32_t addr;

    for ( i = 0; pci_cards[i].vendor; i++ ) {
        mem_zero( &r, sizeof( r ) );
        r.eax = (uint32_t)BUS_PCIID << 8;
        r.ecx = pci_cards[i].vendor;
        r.edx = pci_cards[i].device;
        r.esi = 0;
        if ( !nds_bus( &r ) ) continue;
        addr = r.ebx;

        mem_zero( &r, sizeof( r ) );
        r.eax = (uint32_t)BUS_PCIBAR << 8;
        r.ebx = addr;
        r.edx = 0;
        if ( !nds_bus( &r ) || !( r.edx & BARF_IO ) || r.eax == 0 ) continue;
        port = (uint16_t)( r.eax & ~3L );

        /* the function's I/O decoding, switched on if the BIOS left
           it off: bit 0 of the command register */
        mem_zero( &r, sizeof( r ) );
        r.eax = (uint32_t)BUS_PCIREAD << 8;
        r.ebx = addr;
        r.edx = 0x0204;
        if ( nds_bus( &r ) && !( r.eax & 1 ) ) {
            r.ecx = r.eax | 1;
            r.eax = (uint32_t)BUS_PCIWRITE << 8;
            r.ebx = addr;
            r.edx = 0x0204;
            nds_bus( &r );
        }

        mem_zero( &r, sizeof( r ) );
        r.eax = (uint32_t)BUS_PCIIRQ << 8;
        r.ebx = addr;
        irq = NIC_NOIRQ;
        if ( nds_bus( &r ) && ( r.eax & 0xFF ) != 0 && ( r.eax & 0xFF ) < 16 ) irq = (uint8_t)r.eax;

        pciaddr = addr;
        bus = NICB_PCI;
        str_cpy( card_name, pci_cards[i].name );
        str_cat( card_name, " (PCI)" );
        return 1;
    }
    return 0;
}

/* ISA Plug and Play: an RTL8019AS, or any card whose logical device
   says it is an NE2000, switched on at a port and a line of this
   driver's choosing through the kernel's services - a Plug and Play
   card answers at no port at all until something does.  A device a
   Plug and Play BIOS has switched on already is taken where it is.
   1 with port, irq (or NIC_NOIRQ, to be found) and card_name set,
   and the card probed */
static const uint8_t pnp_rtl8019[4] = { 0x4A, 0x8C, 0x80, 0x19 };  /* RTL8019 */
static const uint8_t pnp_ne2000[4]  = { 0x41, 0xD0, 0x80, 0xD6 };  /* PNP80D6 */
static const uint8_t pnp_irq_pref[] = { 10, 11, 5, 9, 3, 15, 12, 4, 0 };

static int mem_same( const void *a, const void *b, unsigned int len );

static int pnp_id_ours( const uint8_t *id )
{
    return mem_same( id, pnp_rtl8019, 4 ) || mem_same( id, pnp_ne2000, 4 );
}

static int find_pnp( void )
{
    REGS     r;
    uint8_t *res, *regs, pairs[12], tag;
    unsigned int cards, csn, len, pos, size, kind;
    uint32_t io_min, io_max, io_align, irq_mask;
    int      ours, is_rtl, devices, i, line;
    uint16_t choice;

    mem_zero( &r, sizeof( r ) );
    r.eax = (uint32_t)BUS_PNPHERE << 8;
    if ( !nds_bus( &r ) || r.eax == 0 ) return 0;
    cards = r.eax;
    res = nds_alloc( 2048 + 256 );
    if ( res == 0 ) return 0;
    regs = res + 2048;

    for ( csn = 1; csn <= cards; csn++ ) {
        mem_zero( &r, sizeof( r ) );
        r.eax = (uint32_t)BUS_PNPRES << 8;
        r.edx = csn;
        r.edi = (uint32_t)res;
        r.ecx = 2048;
        if ( !nds_bus( &r ) || r.ecx < 9 ) continue;
        len = r.ecx;

        /* the card's own ID, then its first logical device's and what
           that is compatible with; the device's first port range and
           first line mask, which are the first set of choices when it
           has sets */
        is_rtl = mem_same( res, pnp_rtl8019, 4 );
        ours = is_rtl || mem_same( res, pnp_ne2000, 4 );
        devices = 0;
        io_min = io_max = io_align = irq_mask = 0;
        pos = 9;
        while ( pos < len ) {
            tag = res[pos++];
            if ( tag & 0x80 ) {                 /* a large item: skipped */
                if ( pos + 2 > len ) break;
                size = res[pos] | ( (uint32_t)res[pos + 1] << 8 );
                pos += 2 + size;
                continue;
            }
            kind = ( tag >> 3 ) & 15;
            size = tag & 7;
            if ( pos + size > len || kind == 15 ) break;
            switch ( kind ) {
            case 2:                             /* a logical device */
                if ( devices++ ) break;
                if ( size >= 4 && pnp_id_ours( res + pos ) ) ours = 1;
                break;
            case 3:                             /* ...compatible with */
                if ( devices == 1 && size >= 4 && pnp_id_ours( res + pos ) ) ours = 1;
                break;
            case 4:                             /* a line */
                if ( devices == 1 && size >= 2 && irq_mask == 0 ) irq_mask = res[pos] | ( (uint32_t)res[pos + 1] << 8 );
                break;
            case 8:                             /* a port range */
                if ( devices == 1 && size >= 7 && io_align == 0 ) {
                    io_min = res[pos + 1] | ( (uint32_t)res[pos + 2] << 8 );
                    io_max = res[pos + 3] | ( (uint32_t)res[pos + 4] << 8 );
                    io_align = res[pos + 5] ? res[pos + 5] : 1;
                }
                break;
            case 9:                             /* a port range of one */
                if ( devices == 1 && size >= 3 && io_align == 0 ) {
                    io_min = io_max = res[pos] | ( (uint32_t)res[pos + 1] << 8 );
                    io_align = 1;
                }
                break;
            }
            if ( devices > 1 ) break;
            pos += size;
        }
        if ( !ours ) continue;

        /* on already, where a BIOS put it? */
        mem_zero( &r, sizeof( r ) );
        r.eax = (uint32_t)BUS_PNPREGS << 8;
        r.edx = csn;                            /* DH = device 0 */
        r.edi = (uint32_t)regs;
        if ( nds_bus( &r ) && ( regs[0x30] & 1 ) && ( regs[0x60] | regs[0x61] ) ) {
            choice = (uint16_t)( ( (uint16_t)regs[0x60] << 8 ) | regs[0x61] );
            line = regs[0x70] & 15;
        } else {
            if ( io_align == 0 ) continue;
            /* 300h when the range allows it, else the range's first;
               the first line the card allows that nothing here has */
            choice = (uint16_t)io_min;
            if ( io_min <= 0x300 && 0x300 <= io_max && ( ( 0x300 - io_min ) % io_align ) == 0 ) choice = 0x300;
            line = 0;
            for ( i = 0; pnp_irq_pref[i]; i++ ) {
                if ( !( irq_mask & ( 1L << pnp_irq_pref[i] ) ) ) continue;
                mem_zero( &r, sizeof( r ) );
                r.eax = (uint32_t)BUS_IRQSTAT << 8;
                r.edx = pnp_irq_pref[i];
                if ( nds_bus( &r ) && ( r.eax & ( IRQF_KERNEL | IRQF_HOOKED | IRQF_OPEN | IRQF_DEAD ) ) ) continue;
                line = pnp_irq_pref[i];
                break;
            }
            /* off, the port and the line, on: a device is moved with
               its decoding off, as the specification says */
            pairs[0] = 0x30;  pairs[1] = 0;
            pairs[2] = 0x60;  pairs[3] = (uint8_t)( choice >> 8 );
            pairs[4] = 0x61;  pairs[5] = (uint8_t)choice;
            pairs[6] = 0x70;  pairs[7] = (uint8_t)line;
            pairs[8] = 0x71;  pairs[9] = 2;
            pairs[10] = 0x30; pairs[11] = 1;
            mem_zero( &r, sizeof( r ) );
            r.eax = (uint32_t)BUS_PNPSET << 8;
            r.edx = csn;
            r.esi = (uint32_t)pairs;
            r.ecx = 6;
            if ( !nds_bus( &r ) ) continue;
        }
        port = choice;
        if ( !card_probe() ) continue;
        irq = line ? (uint8_t)line : NIC_NOIRQ;
        bus = NICB_ISA;
        str_cpy( card_name, is_rtl ? "RTL8019AS (ISA PnP)" : "NE2000 (ISA PnP)" );
        nds_free( res );
        return 1;
    }
    nds_free( res );
    return 0;
}

/* the ISA ports: /P:'s, or the usual ones in turn */
static int find_isa( void )
{
    int i;

    if ( opt_port ) {
        port = (uint16_t)opt_port;
        if ( !card_probe() ) return 0;
    } else {
        for ( i = 0; isa_ports[i]; i++ ) {
            port = isa_ports[i];
            if ( card_probe() ) break;
        }
        if ( !isa_ports[i] ) return 0;
    }
    bus = NICB_ISA;
    str_cpy( card_name, dp_word ? "NE2000 (ISA)" : "NE1000 (ISA)" );
    return 1;
}

/* the line, by making the card interrupt with a handler on every
   line it could be on: the handler that is called knows which.
   Interrupts on; INIT is the one entry that may wait */
static void find_irq( void )
{
    unsigned char hooked[16];
    uint8_t  dummy[2];
    uint32_t t0;
    int      i;

    mem_zero( hooked, sizeof( hooked ) );
    probing = 1;
    probe_line = NIC_NOIRQ;
    for ( i = 0; probe_lines[i]; i++ ) {
        if ( nds_irqhook( probe_lines[i] ) ) hooked[probe_lines[i]] = 1;
    }
    outb( port + NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
    outb( port + NE_ISR, 0xFF );
    outb( port + NE_IMR, ISR_RDC );
    /* a remote read of two bytes, whose end is the interrupt: not
       remote_read, which would clear the bit the handler looks for */
    outb( port + NE_RBCR0, 2 );
    outb( port + NE_RBCR1, 0 );
    outb( port + NE_RSAR0, 0 );
    outb( port + NE_RSAR1, 0 );
    outb( port + NE_CR, CR_PAGE0 | CR_RD0 | CR_STA );
    if ( dp_word ) {
        insw( port + NE_DATA, dummy, 1 );
    } else {
        insb( port + NE_DATA, dummy, 2 );
    }
    t0 = nds_ticks();
    while ( probe_line == NIC_NOIRQ && nds_ticks() - t0 < PROBE_WAIT ) ;
    outb( port + NE_IMR, 0 );
    outb( port + NE_ISR, 0xFF );
    probing = 0;
    for ( i = 0; probe_lines[i]; i++ ) {
        if ( hooked[probe_lines[i]] && probe_lines[i] != probe_line ) nds_irqunhook( probe_lines[i] );
    }
    irq = probe_line;
}

/* ---------------------------------------------------------------- */
/* the DEVICE= line: /P:port (hex) and /I:line                       */
/* ---------------------------------------------------------------- */

static uint32_t num_after( const char *text, int hex, uint32_t none )
{
    uint32_t value = 0;
    int digits = 0, digit;
    char ch;

    for ( ;; text++ ) {
        ch = *text;
        if ( ch >= '0' && ch <= '9' ) {
            digit = ch - '0';
        } else if ( hex && ( ch | 0x20 ) >= 'a' && ( ch | 0x20 ) <= 'f' ) {
            digit = ( ch | 0x20 ) - 'a' + 10;
        } else {
            break;
        }
        if ( value > 0x0FFFFFFFUL ) {
            value = 0xFFFFFFFFUL;               /* too long: stays too big */
        } else {
            value = value * ( hex ? 16 : 10 ) + digit;
        }
        digits++;
    }
    /* 300h and 0x300 are both 300h */
    return digits ? value : none;
}

/* a /P: port no card can have: 00-FFh are the motherboard's, and a
   port number has 16 bits.  0 is no /P: at all. */
static int port_bad( uint32_t port )
{
    return port != 0 && ( port < 0x100 || port > 0xFFFF );
}

static void parse_line( const char *line )
{
    const char *p = line;

    /* past the path */
    while ( *p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' ) p++;
    for ( ; *p && *p != '\r' && *p != '\n'; p++ ) {
        if ( *p != '/' ) continue;
        if ( ( p[1] | 0x20 ) == 'p' && p[2] == ':' ) {
            if ( p[3] == '0' && ( p[4] | 0x20 ) == 'x' ) p += 2;
            opt_port = num_after( p + 3, 1, 0 );
        } else if ( ( p[1] | 0x20 ) == 'i' && p[2] == ':' ) {
            opt_irq = num_after( p + 3, 0, NIC_NOIRQ );
            if ( opt_irq > 15 ) opt_irq = NIC_NOIRQ;
        }
    }
}

/* ---------------------------------------------------------------- */
/* the entries                                                       */
/* ---------------------------------------------------------------- */

const ND_TABLE nd_table = {
    NDT_SIGVAL, NDT_VERSION, NDTF_NIC,
    { 'N', 'E', '2', '0', '0', '0', ' ', ' ' },
    ndv_init, ndv_park, ndv_halt, ndv_call
};

static void say_card( const char *lead )
{
    char text[128];
    int  i;

    str_cpy( text, lead );
    str_cat( text, card_name );
    str_cat( text, " at " );
    str_hex( text, port, 3 );
    str_cat( text, "h, " );
    if ( irq == NIC_NOIRQ ) {
        str_cat( text, "no interrupt line, polled" );
    } else {
        str_cat( text, "IRQ " );
        str_dec( text, irq );
    }
    str_cat( text, ", address " );
    for ( i = 0; i < 6; i++ ) {
        if ( i ) str_cat( text, "-" );
        str_hex( text, mac[i], 2 );
    }
    str_cat( text, "\r\n" );
    nds_print( text );
}

int __cdecl nd_init( const char *line )
{
    parse_line( line );
    if ( port_bad( opt_port ) ) {
        nds_print( "NE2000.SYS: the /P: port must be from 100 to FFFF\r\n" );
        return 1;
    }

    /* the card */
    if ( opt_port ) {
        if ( !find_isa() ) {
            nds_print( "NE2000.SYS: no NE2000 at the port given\r\n" );
            return 1;
        }
    } else if ( find_pci() ) {
        /* the PROM, for the address and for the chip being there */
        if ( !card_reset() || !card_prom( 1 ) ) {
            nds_print( "NE2000.SYS: the PCI card did not answer as an NE2000\r\n" );
            return 1;
        }
    } else if ( find_pnp() ) {
        /* probed and named on the way */
    } else if ( !find_isa() ) {
        nds_print( "NE2000.SYS: no NE2000 found\r\n" );
        return 1;
    }
    if ( dp_word ) {
        dp_tx_page = 0x40;
        dp_rx_start = 0x40 + TX_PAGES;
        dp_rx_stop = 0x80;
    } else {
        dp_tx_page = 0x20;
        dp_rx_start = 0x20 + TX_PAGES;
        dp_rx_stop = 0x40;
    }

    /* the queue */
    queue = nds_alloc( ( QN + 1 ) * QSLOT );
    if ( queue == 0 ) {
        nds_print( "NE2000.SYS: no memory for the receive queue\r\n" );
        return 1;
    }

    /* the line: /I:, the PCI function's own, or found */
    if ( opt_irq != NIC_NOIRQ ) irq = (uint8_t)opt_irq;
    if ( irq != NIC_NOIRQ ) {
        if ( !nds_irqhook( irq ) ) irq = NIC_NOIRQ;
    } else if ( bus == NICB_ISA ) {
        find_irq();
    }
    polled = (unsigned char)( irq == NIC_NOIRQ );
    /* the clock: the whole service when polled, a look at the card
       otherwise, for an interrupt that was lost */
    nds_tickhook();

    card_setup();
    say_card( "NE2000.SYS: " );
    return 0;
}

void __cdecl nd_park( int back )
{
    uint32_t flags;

    flags = int_off();
    if ( !back ) {
        parked = 1;
        if ( running ) dp_stop();
        running = 0;
    } else {
        parked = 0;
        card_reset();
        card_prom( dp_word );
        card_setup();
    }
    int_back( flags );
}

void __cdecl nd_halt( void )
{
    if ( running ) dp_stop();
    running = 0;
}

int __cdecl nd_irq( uint32_t line )
{
    uint8_t isr;

    if ( probing ) {
        outb( port + NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
        isr = inb( port + NE_ISR );
        if ( !( isr & ISR_RDC ) ) return 0;
        outb( port + NE_IMR, 0 );
        outb( port + NE_ISR, 0xFF );
        probe_line = (uint8_t)line;
        return 1;
    }
    if ( !running ) return 0;
    if ( dp_service() ) {
        stats.irqs++;
        return 1;
    }
    return 0;
}

/* the clock: the whole service when polled.  With a line, only a
   card that has been asking since the last tick as well is served
   here - an interrupt that was lost, not one that is on its way,
   which a service from here would turn into a stray at the handler */
void __cdecl nd_tick( void )
{
    uint8_t isr;

    if ( !running || probing ) return;
    if ( polled ) {
        dp_service();
        return;
    }
    outb( port + NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
    isr = inb( port + NE_ISR );
    if ( !( isr & ISR_ALL ) ) {
        tick_seen = 0;
        return;
    }
    if ( tick_seen ) {
        dp_service();
        tick_seen = 0;
    } else {
        tick_seen = 1;
    }
}

int __cdecl nd_call( uint32_t fn, void *buf, uint32_t len, uint32_t *answer )
{
    NIC_INFOBLOCK *info;
    NIC_STATBLOCK *st;
    uint32_t flags;
    unsigned int got;
    uint8_t *slot;

    switch ( fn ) {
    case NIC_INFO:
        if ( len < NICI_LEN ) return ERR_BADLEN;
        info = (NIC_INFOBLOCK *)buf;
        mem_zero( info, NICI_LEN );
        mem_copy( info->mac, mac, 6 );
        info->kind = NICK_ETHERNET;
        info->bus = bus;
        info->mtu = 1500;
        info->port = port;
        info->irq = irq;
        info->flags = (uint8_t)( ( polled ? NICF_POLLED : 0 ) | ( dp_word ? NICF_WORD : 0 ) );
        info->pciaddr = pciaddr;
        str_cpy( info->name, card_name );
        *answer = NICI_LEN;
        return 0;

    case NIC_SEND:
        if ( len < NIC_MINFRAME || len > NIC_MAXFRAME ) return ERR_BADLEN;
        if ( !running ) return ERR_GENERAL;
        if ( !card_send( (const uint8_t *)buf, len ) ) return ERR_GENERAL;
        *answer = len;
        return 0;

    case NIC_RECV:
        /* THE WHOLE TAKING WITH INTERRUPTS OFF.  The handler writes the
           tail or the spare and never the head, but a second reader does
           read the head: a CALL runs with interrupts on, and TCPIP's
           tick asks for a frame through NDS_NICCALL.  Its NIC_RECV could
           come in on top of a program's that was still copying and take
           the same frame, and both then moved the head on: one frame
           handed out twice, the next skipped - and with one frame
           queued, a count below zero (found reading for NICTEST's lost
           replies, 2026-12-08) */
        flags = int_off();
        got = 0;
        if ( q_count != 0 ) {
            slot = q_slot( q_head );
            got = *(uint16_t *)slot;
            mem_copy( buf, slot + 2, got < len ? got : len );
            q_head = ( q_head + 1 ) % QN;
            q_count--;
        }
        int_back( flags );
        *answer = got;
        return 0;

    case NIC_BIND: {
        uint8_t *req = (uint8_t *)buf;
        uint16_t type;
        int i;

        if ( len < NICB_LEN ) return ERR_BADLEN;
        type = *(uint16_t *)req;
        for ( i = 0; i < NIC_BINDS && binds[i].used; i++ ) ;
        if ( i == NIC_BINDS ) return ERR_GENERAL;
        binds[i].q = nds_alloc( BQN * QSLOT );
        if ( binds[i].q == 0 ) return ERR_GENERAL;
        binds[i].type = type;
        binds[i].dsap = type ? 0 : req[2];
        binds[i].head = binds[i].tail = 0;
        binds[i].count = 0;
        flags = int_off();
        binds[i].used = 1;              /* the handler may use it from now */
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
        flags = int_off();              /* whole, as NIC_RECV is */
        got = 0;
        if ( binds[b].count != 0 ) {
            slot = binds[b].q + binds[b].head * QSLOT;
            got = *(uint16_t *)slot;
            mem_copy( (uint8_t *)buf + 4, slot + 2, got < len - 4 ? got : len - 4 );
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
        mem_copy( st, &stats, NICS_LEN );
        st->queued = q_count;
        int_back( flags );
        *answer = NICS_LEN;
        return 0;
    }
    return ERR_FUNC;
}

/* ---------------------------------------------------------------- */
/* what a library would have supplied                                */
/* ---------------------------------------------------------------- */

static void str_cpy( char *to, const char *from )
{
    while ( ( *to++ = *from++ ) != 0 ) ;
}

static void str_cat( char *to, const char *from )
{
    while ( *to ) to++;
    str_cpy( to, from );
}

static void str_hex( char *to, uint32_t value, int digits )
{
    int shift;

    while ( *to ) to++;
    for ( shift = ( digits - 1 ) * 4; shift >= 0; shift -= 4 ) {
        *to++ = "0123456789ABCDEF"[( value >> shift ) & 15];
    }
    *to = 0;
}

static void str_dec( char *to, unsigned int value )
{
    char digits[12];
    int  n = 0;

    while ( *to ) to++;
    do {
        digits[n++] = (char)( '0' + value % 10 );
        value /= 10;
    } while ( value );
    while ( n ) *to++ = digits[--n];
    *to = 0;
}

static void mem_copy( void *to, const void *from, unsigned int len )
{
    uint8_t *t = (uint8_t *)to;
    const uint8_t *f = (const uint8_t *)from;

    while ( len-- ) *t++ = *f++;
}

static void mem_zero( void *to, unsigned int len )
{
    uint8_t *t = (uint8_t *)to;

    while ( len-- ) *t++ = 0;
}

static int mem_same( const void *a, const void *b, unsigned int len )
{
    const uint8_t *p = (const uint8_t *)a;
    const uint8_t *q = (const uint8_t *)b;

    while ( len-- ) {
        if ( *p++ != *q++ ) return 0;
    }
    return 1;
}
