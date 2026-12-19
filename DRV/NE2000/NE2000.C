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
 * interrupt handler does, into the queue NIC_RECV reads from.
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
 * whose reset is acknowledged and whose address PROM reads back as
 * an 8390's: the station address doubled, byte by byte, as the
 * 16-bit cards present it, or single as an NE1000 does, with the 'W'
 * or 'B' pair the makers put after it.  Which of the two the PROM is
 * also says whether the card takes words or bytes.  Without /I: (or
 * /POLL) the line is found by making the card interrupt - a remote
 * DMA of nothing - with a handler on every line a card could be
 * jumpered to, and keeping the one that was called; a card whose
 * line is found by nobody is served from the clock instead, eighteen
 * times a second, which is slow and works.
 *
 * WHAT IS NOT HERE: the card's multicast filter (the stack has no
 * use for it until it speaks IPv6 or mDNS), a second transmit buffer
 * (a frame is loaded only when the last is away), and the shared-
 * memory cousins of the 8390 - the WD8003, the 3C503 - which reach
 * the same chip through a window of memory rather than a port and
 * are a driver of their own.
 *
 * On the shared base (DRV\NETDRV.H, NETCORE.C: the queue, the counts,
 * the DEVICE= line, the NIC_ functions, the line probe), like every
 * card after it; the chip's half - starting it, the ring, the
 * overflow, a frame sent - is DRV\DP8390.C, which WD80X3.SYS shares.
 * This file is the board and the remote DMA.  NE2000.SYS was first
 * written whole, by hand, before the base existed; it was put on the
 * base in the C review (R2NET, 2026-12-18), which brought it the
 * NIC_SERVICE and NIC_WAKE functions the WfW bridge uses, and /POLL.
 */
#include "netdrv.h"
#include "dp8390.h"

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

#define PROBE_WAIT  4                   /* ticks a line may take */

static unsigned char found;             /* a card was found: a park's
                                           return finds it where it was */
static uint8_t  txbuf[1536];            /* a frame padded, on its way
                                           to the card */

/* the PCI cards that are an NE2000 behind their first base register */
static const PCI_ID pci_ids[] = {
    { 0x10EC, 0x8029 },
    { 0x1050, 0x0940 },
    { 0x11F6, 0x1401 },
    { 0x8E2E, 0x3000 },
    { 0x4A14, 0x5000 },
    { 0x1106, 0x0926 },
    { 0x10BD, 0x0E34 },
    { 0x12C3, 0x0058 },
    { 0x12C3, 0x5598 },
    { 0,      0      }
};
static const char *const pci_names[] = {
    "RTL8029AS", "Winbond W89C940", "Compex RL2000", "KTI ET32P2",
    "NetVin NV5000", "VIA VT86C926", "SureCom NE34", "Holtek HT80232",
    "Holtek HT80229"
};

static const uint16_t isa_ports[] = { 0x300, 0x280, 0x320, 0x340, 0x360, 0 };

/* ---------------------------------------------------------------- */
/* the card's memory, through the remote DMA port                    */
/* ---------------------------------------------------------------- */

/* the card is running or in loopback: the chip must be started for
   its DMA to move, which is why set-up puts it in loopback first */
static void remote_read( uint16_t addr, void *buf, unsigned int len )
{
    outb( net_port + NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
    outb( net_port + NE_RBCR0, (uint8_t)len );
    outb( net_port + NE_RBCR1, (uint8_t)( len >> 8 ) );
    outb( net_port + NE_RSAR0, (uint8_t)addr );
    outb( net_port + NE_RSAR1, (uint8_t)( addr >> 8 ) );
    outb( net_port + NE_CR, CR_PAGE0 | CR_RD0 | CR_STA );
    if ( dp_word ) {
        insw( net_port + NE_DATA, buf, ( len + 1 ) / 2 );
    } else {
        insb( net_port + NE_DATA, buf, len );
    }
    outb( net_port + NE_ISR, ISR_RDC );
}

/* a write, and the wait for the chip to say it has it all: on a card
   that never says so the frame may still go, so the wait is counted
   and not believed */
static int remote_write( uint16_t addr, const void *buf, unsigned int len )
{
    unsigned int n;

    outb( net_port + NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
    outb( net_port + NE_ISR, ISR_RDC );
    outb( net_port + NE_RBCR0, (uint8_t)len );
    outb( net_port + NE_RBCR1, (uint8_t)( len >> 8 ) );
    outb( net_port + NE_RSAR0, (uint8_t)addr );
    outb( net_port + NE_RSAR1, (uint8_t)( addr >> 8 ) );
    outb( net_port + NE_CR, CR_PAGE0 | CR_RD1 | CR_STA );
    if ( dp_word ) {
        outsw( net_port + NE_DATA, buf, len / 2 );
    } else {
        outsb( net_port + NE_DATA, buf, len );
    }
    for ( n = 0; n < SPIN_RDC; n++ ) {
        if ( inb( net_port + NE_ISR ) & ISR_RDC ) break;
    }
    outb( net_port + NE_ISR, ISR_RDC );
    return n < SPIN_RDC;
}

/* ---------------------------------------------------------------- */
/* what the chip's half (DP8390.C) asks of the board                 */
/* ---------------------------------------------------------------- */

/* the chip's memory, through the remote DMA */
void dp_read( uint16_t addr, void *buf, unsigned int len )
{
    remote_read( addr, buf, len );
}

/* a frame from the ring goes into NETCORE's queue; a slot has room
   for more than the longest frame, which a word read of an odd length
   may write one byte past */
uint8_t *dp_rx_slot( void )
{
    return net_rx_begin();
}

void dp_rx_done( unsigned int len )
{
    net_rx_commit( len );
}

/* the overflow's wait: NETCORE's, by the timer */
void dp_delay_us( unsigned int usec )
{
    net_delay_us( usec );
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

    outb( net_port + NE_RESET, inb( net_port + NE_RESET ) );
    for ( n = 0; n < SPIN_RESET; n++ ) {
        if ( inb( net_port + NE_ISR ) & ISR_RST ) break;
    }
    outb( net_port + NE_ISR, 0xFF );
    return n < SPIN_RESET;
}

/* the address PROM, 32 bytes at the start of the card's memory, read
   with the chip stopped and in loopback.  1 if it is an 8390's and
   the station address is a usable one; net_mac and dp_word are set */
static int card_prom( int try_word )
{
    uint8_t prom[32];
    int i, doubled, pair;

    dp_word = (unsigned char)try_word;
    outb( net_port + NE_CR, CR_PAGE0 | CR_RD2 | CR_STP );
    outb( net_port + NE_DCR, (uint8_t)( DCR_FT1 | DCR_LS | ( dp_word ? DCR_WTS : 0 ) ) );
    outb( net_port + NE_RBCR0, 0 );
    outb( net_port + NE_RBCR1, 0 );
    outb( net_port + NE_IMR, 0 );
    outb( net_port + NE_ISR, 0xFF );
    outb( net_port + NE_RCR, RCR_MON );
    outb( net_port + NE_TCR, TCR_LB );
    remote_read( 0, prom, 32 );

    doubled = 1;
    for ( i = 0; i < 32; i += 2 ) {
        if ( prom[i] != prom[i + 1] ) doubled = 0;
    }
    if ( doubled ) {
        pair = prom[28] == prom[30] && ( prom[28] == 'W' || prom[28] == 'B' );
        if ( !pair ) return 0;
        for ( i = 0; i < 6; i++ ) net_mac[i] = prom[i * 2];
    } else {
        pair = prom[14] == prom[15] && ( prom[14] == 'W' || prom[14] == 'B' );
        if ( !pair ) return 0;
        for ( i = 0; i < 6; i++ ) net_mac[i] = prom[i];
    }
    return net_mac_ok( net_mac );
}

/* is there an 8390 at net_port?  A reset it acknowledges and a PROM
   that reads as one, in words first and then in bytes */
static int card_probe( void )
{
    if ( inb( net_port + NE_CR ) == 0xFF ) return 0;
    if ( !card_reset() ) return 0;
    if ( card_prom( 1 ) ) return 1;
    if ( !card_reset() ) return 0;
    return card_prom( 0 );
}

/* ---------------------------------------------------------------- */
/* finding the card                                                  */
/* ---------------------------------------------------------------- */

/* the PCI bus: the first function that is one of the cards above, with
   its first base register in I/O space.  1 with net_port, net_pciaddr,
   net_irq and net_name set */
static int find_pci( void )
{
    uint32_t addr, base, cmd;
    int      i, is_io, line;

    for ( i = 0; pci_ids[i].vendor; i++ ) {
        addr = net_pci_find_one( pci_ids[i].vendor, pci_ids[i].device );
        if ( addr == 0 ) continue;
        base = net_pci_bar( addr, 0, &is_io );
        if ( !is_io || base == 0 ) continue;
        net_port = (uint16_t)( base & ~3L );

        /* the function's I/O decoding, switched on if the BIOS left
           it off: bit 0 of the command register */
        cmd = net_pci_cfg_read( addr, 0x04, 2 );
        if ( !( cmd & 1 ) ) net_pci_cfg_write( addr, 0x04, 2, cmd | 1 );

        /* line 0 is no line on a PCI card */
        line = net_pci_irqline( addr );
        net_irq = (uint8_t)( line == 0 ? NIC_NOIRQ : line );
        net_bus = NICB_PCI;
        net_strcpy( net_name, pci_names[i] );
        net_name_add( " (PCI)" );
        return 1;
    }
    net_pciaddr = 0;
    return 0;
}

/* ISA Plug and Play: an RTL8019AS, or any card whose logical device
   says it is an NE2000, switched on at a port and a line of this
   driver's choosing through the kernel's services - a Plug and Play
   card answers at no port at all until something does.  A device a
   Plug and Play BIOS has switched on already is taken where it is.
   1 with net_port, net_irq (or NIC_NOIRQ, to be found) and net_name
   set, and the card probed */
static const uint8_t pnp_rtl8019[4] = { 0x4A, 0x8C, 0x80, 0x19 };  /* RTL8019 */
static const uint8_t pnp_ne2000[4]  = { 0x41, 0xD0, 0x80, 0xD6 };  /* PNP80D6 */

static int id_is( const uint8_t *id, const uint8_t *want )
{
    return id[0] == want[0] && id[1] == want[1] && id[2] == want[2] && id[3] == want[3];
}

static int pnp_id_ours( const uint8_t *id )
{
    return id_is( id, pnp_rtl8019 ) || id_is( id, pnp_ne2000 );
}

static int find_pnp( void )
{
    REGS     r;
    uint8_t *res, *regs, tag;
    unsigned int cards, csn, len, pos, size, kind;
    uint32_t io_min, io_max, io_align, irq_mask;
    int      ours, is_rtl, devices, line;
    uint16_t choice;

    net_memzero( &r, sizeof( r ) );
    r.eax = (uint32_t)BUS_PNPHERE << 8;
    if ( !nds_bus( &r ) || r.eax == 0 ) return 0;
    cards = r.eax;
    /* the kernel's own allocator, not net_alloc: given back below, it
       must not be on the list a failed load gives back again */
    res = nds_alloc( 2048 + 256 );
    if ( res == 0 ) return 0;
    regs = res + 2048;

    for ( csn = 1; csn <= cards; csn++ ) {
        net_memzero( &r, sizeof( r ) );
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
        is_rtl = id_is( res, pnp_rtl8019 );
        ours = is_rtl || id_is( res, pnp_ne2000 );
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
        net_memzero( &r, sizeof( r ) );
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
            line = net_pnp_free_line( irq_mask );
            if ( !net_pnp_activate( csn, choice, (uint8_t)line ) ) continue;
        }
        net_port = choice;
        if ( !card_probe() ) continue;
        net_irq = line ? (uint8_t)line : NIC_NOIRQ;
        net_bus = NICB_ISA;
        net_strcpy( net_name, is_rtl ? "RTL8019AS (ISA PnP)" : "NE2000 (ISA PnP)" );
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

    if ( net_opt_port ) {
        net_port = (uint16_t)net_opt_port;
        if ( !card_probe() ) return 0;
    } else {
        for ( i = 0; isa_ports[i]; i++ ) {
            net_port = isa_ports[i];
            if ( card_probe() ) break;
        }
        if ( !isa_ports[i] ) return 0;
    }
    net_bus = NICB_ISA;
    net_strcpy( net_name, dp_word ? "NE2000 (ISA)" : "NE1000 (ISA)" );
    return 1;
}

/* the line probe's answer (NETCORE's nd_irq asks it): the card is
   interrupting with a remote DMA's end, and is quieted */
static int probe_isr( void )
{
    outb( net_port + NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
    if ( !( inb( net_port + NE_ISR ) & ISR_RDC ) ) return 0;
    outb( net_port + NE_IMR, 0 );
    outb( net_port + NE_ISR, 0xFF );
    return 1;
}

/* the line, by making the card interrupt with a handler on every line
   it could be on (NETCORE's probe): the handler that is called knows
   which.  At the load only, where interrupts are on */
static void find_line( void )
{
    uint8_t  dummy[2];
    uint32_t start;

    net_probe_isr = probe_isr;
    net_irq_probe_begin();
    outb( net_port + NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
    outb( net_port + NE_ISR, 0xFF );
    outb( net_port + NE_IMR, ISR_RDC );
    /* a remote read of two bytes, whose end is the interrupt: not
       remote_read, which would clear the bit the handler looks for */
    outb( net_port + NE_RBCR0, 2 );
    outb( net_port + NE_RBCR1, 0 );
    outb( net_port + NE_RSAR0, 0 );
    outb( net_port + NE_RSAR1, 0 );
    outb( net_port + NE_CR, CR_PAGE0 | CR_RD0 | CR_STA );
    if ( dp_word ) {
        insw( net_port + NE_DATA, dummy, 1 );
    } else {
        insb( net_port + NE_DATA, dummy, 2 );
    }
    start = net_ticks();
    while ( net_probe_hit == NIC_NOIRQ && net_ticks() - start < PROBE_WAIT ) ;
    outb( net_port + NE_IMR, 0 );
    outb( net_port + NE_ISR, 0xFF );
    net_irq_probe_end();
    net_probe_isr = 0;
}

/* ---------------------------------------------------------------- */
/* what NETCORE.C asks of the card                                   */
/* ---------------------------------------------------------------- */

int card_find( void )
{
    /* back from a park: the card where it was, reset and its PROM read
       again (which also sets dp_word as before) */
    if ( found ) return !( card_reset() && card_prom( dp_word ) );

    net_strcpy( net_name, "NE2000" );
    if ( net_opt_port ) {
        if ( !find_isa() ) return 1;
    } else if ( find_pci() ) {
        /* the PROM, for the address and for the chip being there */
        if ( !card_reset() || !card_prom( 1 ) ) {
            net_print( "the PCI card did not answer as an NE2000\r\n" );
            return 1;
        }
    } else if ( !find_pnp() && !find_isa() ) {
        return 1;
    }
    dp_base = net_port;
    dp_stats = &net_stats;
    if ( dp_word ) {
        dp_tx_page = 0x40;
        dp_rx_start = 0x40 + TX_PAGES;
        dp_rx_stop = 0x80;
    } else {
        dp_tx_page = 0x20;
        dp_rx_start = 0x20 + TX_PAGES;
        dp_rx_stop = 0x40;
    }
    net_flags = (uint8_t)( dp_word ? NICF_WORD : 0 );

    /* the line: /I:, the card's own (PCI, Plug and Play), or found on
       an ISA card by making it interrupt - not with /POLL */
    if ( net_bus == NICB_ISA && net_irq == NIC_NOIRQ && net_line
         && net_opt_irq == NIC_NOIRQ && !net_opt_poll ) {
        find_line();
    }
    found = 1;
    return 0;
}

/* from a stopped chip to a running one (DP8390.C) */
int card_setup( void )
{
    dp_setup( net_mac, 0, (uint8_t)( net_flags & NICF_POLLED ? 0 : IMR_WANTED ) );
    return 0;
}

void card_stop( void )
{
    dp_stop();
}

/* a frame to the wire, padded and of an even length in txbuf (NETCORE
   calls this with interrupts off, so the clock's sends and a program's
   never share txbuf).  1 if the card took it */
int card_send( const uint8_t *frame, unsigned int len )
{
    unsigned int loaded;

    if ( !dp_tx_wait() ) return 0;
    len = net_tx_fill( txbuf, frame, len );
    loaded = ( len + 1 ) & ~1U;
    if ( !remote_write( (uint16_t)( (unsigned int)dp_tx_page << 8 ), txbuf, loaded ) ) net_stats.txerrors++;
    dp_tx_go( len );
    return 1;
}

/* the ring (DP8390.C emptying it into NETCORE's queue) and the ring
   overflow's recovery */
int card_service( void )
{
    return dp_service();
}

const ND_TABLE nd_table = {
    NDT_SIGVAL, NDT_VERSION, NDTF_NIC,
    { 'N', 'E', '2', '0', '0', '0', ' ', ' ' },
    ndv_init, ndv_park, ndv_halt, ndv_call
};
