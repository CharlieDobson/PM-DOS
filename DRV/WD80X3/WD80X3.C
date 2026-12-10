/*
 * WD80X3.C - WD80X3.SYS, a driver for the shared-memory 8390 boards
 *             (Western Digital / SMC WD8003 and WD8013)
 *
 * The same National DP8390 the NE2000 is built on, but reached a
 * different way: instead of clocking packet memory through a data port,
 * these boards map the chip's RAM into a window of the machine's memory
 * and the driver reads and writes it directly.  That makes the chip
 * programming the NE2000's and the packet moves plain memory copies.
 * 86Box offers the WD8003E, WD8003EB and WD8013EBT.  What is known
 * (2026-12-08): on 86Box's WD8013EBT and WD8003E it loads, finds the
 * board and sends, and receives nothing - every frame that comes in
 * counts as a receive error, the same with the driver before DP8390.C;
 * it has never been run on a real board.
 *
 * FINDING IT.  The board's control registers are at an ISA port (0x280,
 * 0x300, 0x240, 0x340...) and bytes 8-15 there carry the station address,
 * a board ID and a checksum: the eight bytes sum to 0xFF.  /P:port
 * names the port.
 *
 * WHICH BOARD, as Linux's wd.c tells them apart.  On the oldest WD8003s
 * registers 0-5 are the address bytes again (8-13): an 8-bit board.
 * Otherwise bit 0 of register 1 is the 16-bit slot bit, read-only on a
 * WD8013 in a 16-bit slot: one that stays set when written clear is a
 * 16-bit board with 16K of RAM, anything else an 8-bit one with 8K.
 * (Bit 0 of the board ID is "Ethernet" and is set on every board; it
 * once made every WD8003 a 16-bit board here, with a ring twice the size
 * of its RAM.)
 *
 * THE WINDOW.  /M:segment, or where the board was set to decode: bits
 * 0-5 of register 0 are address bits 13-18, and on a 16-bit board bits
 * 0-4 of register 5 are 19-23 (bit 19 is 1 on an 8-bit board).  A board
 * that reads 0 or FFh there gets D000, Linux's choice.  The kernel
 * maps it: if a UMB or the EMS frame has been put over that address,
 * BUS_MAPPHYS hands back a second address that reaches the card.
 *
 * THE LINE.  /I:, or found by making the card interrupt: a remote DMA
 * read of no bytes ends at once and raises the remote-DMA-complete
 * interrupt (Linux's autoirq for these boards), and if no line answers
 * that, a frame sent to itself in internal loopback (see find_line).
 * A board that does not interrupt is run polled.
 *
 * THE RING.  The chip's RAM: six pages to transmit from, the rest
 * receive.  The next frame is at BNRY+1, the page after the last one
 * given back - the chip's own pointer, as NE2000.SYS reads it.  (A copy
 * of it kept here once started one page behind CURR, so every header
 * read was the wrong page and the ring was reset for every frame.)
 *
 * On the shared base (DRV\NETDRV.H, NETCORE.C), and the chip's half -
 * starting it, the ring, the overflow, a frame sent - is DRV\DP8390.C,
 * which NE2000.SYS shares.
 */
#include "netdrv.h"
#include "dp8390.h"

/* the board's control registers, from the I/O base */
#define WD_MSR      0x00        /* memory select: reset, enable, window A13-A18 */
#define WD_ICR      0x01        /* interface configuration (16-bit on 8013) */
#define WD_IRR      0x04        /* interrupt request (soft-configured boards) */
#define WD_LAAR     0x05        /* for 16-bit boards: 16-bit enable, window A19-A23 */
#define WD_PROM     0x08        /* 8 bytes: the station address, ID, checksum */
#define WD_ID       0x0E        /* the board ID byte */
#define WD_8390     0x10        /* the DP8390's registers start here */

#define MSR_RESET   0x80
#define MSR_MENB    0x40        /* the memory window is enabled */
#define ICR_16BIT   0x01        /* the board is in a 16-bit slot */
#define IRR_IEN     0x80        /* the board's interrupt output on */
#define LAAR_L16EN  0x40        /* let the chip do 16-bit transfers */
#define LAAR_M16EN  0x80        /* ...and the memory window be 16-bit */
#define ID_SOFTCFG  0x20        /* the board is configured by software */

/* the DP8390's registers (DP8390.H) start at WD_8390; the RAM is in the
   window, so every command but the line probe's says CR_RD2 */
#define PROBE_TICKS 4           /* the line probe's wait, in ticks */

static uint32_t win;                    /* the mapped memory window */
static uint32_t membase;                /* its physical address */
static unsigned int ramsize;            /* 8K or 16K */

static const uint16_t wd_ports[] = { 0x280, 0x300, 0x240, 0x340, 0x2A0, 0x380, 0 };

static uint8_t reg( int off ) { return inb( net_port + off ); }
static void setreg( int off, uint8_t v ) { outb( net_port + off, v ); }

/* a page of the card's RAM, in the window */
static uint8_t *page_at( unsigned int page )
{
    return (uint8_t *)( win + ( page << 8 ) );
}

/* WHAT THE CHIP'S HALF (DP8390.C) ASKS OF THE BOARD: the chip's memory
   is the window; a frame goes to NETCORE's queue; the timer's wait is
   NETCORE's */
void dp_read( uint16_t addr, void *buf, unsigned int len )
{
    net_memcpy( buf, (uint8_t *)( win + addr ), len );
}

uint8_t *dp_rx_slot( void )
{
    return net_rx_begin();
}

void dp_rx_done( unsigned int len )
{
    net_rx_commit( len );
}

void dp_delay_us( unsigned int usec )
{
    net_delay_us( usec );
}

/* is there an SMC board at net_port?  The checksum of the eight PROM
   bytes is the mark */
static int wd_probe( void )
{
    uint8_t sum = 0;
    int i;

    for ( i = 0; i < 8; i++ ) sum = (uint8_t)( sum + reg( WD_PROM + i ) );
    if ( sum != 0xFF ) return 0;
    for ( i = 0; i < 6; i++ ) net_mac[i] = reg( WD_PROM + i );
    return net_mac_ok( net_mac );
}

/* a 16-bit board, by Linux's test: not an old board whose registers
   0-5 repeat the address, and the slot bit stays set when cleared */
static int wd_is16( void )
{
    uint8_t was;
    int i, sixteen;

    for ( i = 0; i < 6 && reg( i ) == reg( WD_PROM + i ); i++ ) ;
    if ( i == 6 ) return 0;
    was = reg( WD_ICR );
    setreg( WD_ICR, (uint8_t)( was ^ ICR_16BIT ) );
    sixteen = ( reg( WD_ICR ) & ICR_16BIT ) && ( was & ICR_16BIT );
    setreg( WD_ICR, was );
    return sixteen;
}

/* the board reset, its window placed at membase and enabled, and the
   8390 set up and started with the ring empty (DP8390.C: the station
   address, every multicast address, IMR as given; LOOP keeps it in
   internal loopback, where a frame sent never reaches the wire).  The
   window's address is split: MSR carries bits A13-A18, and on a 16-bit
   board LAAR carries A19-A23 */
static void chip_init( int loop, uint8_t imr )
{
    setreg( WD_MSR, MSR_RESET );
    net_delay_us( 2000 );
    setreg( WD_MSR, 0 );
    if ( dp_word ) setreg( WD_LAAR, (uint8_t)( LAAR_L16EN | LAAR_M16EN | ( ( membase >> 19 ) & 0x1F ) ) );
    setreg( WD_MSR, (uint8_t)( MSR_MENB | ( ( membase >> 13 ) & 0x3F ) ) );

    dp_tx_page = 0;
    dp_rx_start = TX_PAGES;
    dp_rx_stop = (uint8_t)( ramsize >> 8 );     /* last page + 1 */
    dp_setup( net_mac, loop, imr );
}

/* the line probe's answer: the board is interrupting, and is quieted */
static int probe_isr( void )
{
    if ( !( dp_rd( NE_ISR ) & ( ISR_RDC | ISR_PTX | ISR_PRX ) ) ) return 0;
    dp_wr( NE_IMR, 0 );
    dp_wr( NE_ISR, 0xFF );
    return 1;
}

static void probe_wait( void )
{
    uint32_t start = net_ticks();

    while ( net_probe_hit == NIC_NOIRQ && net_ticks() - start < PROBE_TICKS ) ;
}

/* the line, found by making the board interrupt: at the load only.
   First Linux's way, a remote read of no bytes, which a real 8390 ends
   at once with its INT pin held until the end is acknowledged.  86Box
   raises and drops the line in the same instant, which an 8259 does
   not take, so if no line answered, a frame is sent to the board itself
   in internal loopback: its end is held as an interrupt like any other */
static void find_line( void )
{
    uint8_t *frame;

    net_probe_isr = probe_isr;
    net_irq_probe_begin();
    chip_init( 1, 0 );
    dp_wr( NE_IMR, ISR_RDC );
    dp_wr( NE_CR, CR_PAGE0 | CR_RD0 | CR_STA );     /* a read of nothing */
    probe_wait();
    if ( net_probe_hit == NIC_NOIRQ ) {
        dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
        dp_wr( NE_ISR, 0xFF );
        frame = page_at( dp_tx_page );
        net_memzero( frame, 60 );
        net_memcpy( frame, net_mac, 6 );            /* to itself, from itself */
        net_memcpy( frame + 6, net_mac, 6 );
        dp_wr( NE_IMR, ISR_PTX | ISR_PRX );
        dp_tx_go( 60 );
        probe_wait();
    }
    dp_wr( NE_IMR, 0 );
    dp_wr( NE_ISR, 0xFF );
    dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_STP );
    net_irq_probe_end();
    net_probe_isr = 0;
}

int card_find( void )
{
    int i;
    uint8_t msr, high;

    net_strcpy( net_name, "WD8003/WD8013" );
    if ( net_opt_port ) {
        net_port = (uint16_t)net_opt_port;
        if ( !wd_probe() ) return 1;
    } else {
        for ( i = 0; wd_ports[i]; i++ ) {
            net_port = wd_ports[i];
            if ( wd_probe() ) break;
        }
        if ( !wd_ports[i] ) return 1;
    }
    dp_base = (uint16_t)( net_port + WD_8390 );
    dp_stats = &net_stats;

    dp_word = (unsigned char)wd_is16();
    ramsize = dp_word ? 0x4000 : 0x2000;
    net_bus = NICB_ISA;
    net_flags = (uint8_t)( dp_word ? NICF_WORD : 0 );

    /* the window: /M:, or where the board decodes */
    if ( net_opt_mem ) {
        membase = net_opt_mem << 4;
    } else {
        msr = reg( WD_MSR );
        if ( msr == 0 || msr == 0xFF ) {
            membase = 0xD0000L;
        } else {
            high = (uint8_t)( dp_word ? reg( WD_LAAR ) & 0x1F : 0x01 );
            if ( high == 0x1F ) high = 0x01;            /* no register 5 */
            membase = ( (uint32_t)( msr & 0x3F ) << 13 ) | ( (uint32_t)high << 19 );
        }
    }
    /* a window the board can decode: in upper memory, on a boundary of
       its RAM size */
    if ( net_opt_mem > 0xFFFFL || membase < 0xA0000L || ( membase & ( ramsize - 1 ) ) != 0
         || membase + ramsize > 0x100000L ) {
        net_print( "/M: is not a window this board can use\r\n" );
        return 1;
    }
    net_mem = membase;
    win = net_pci_map( membase, ramsize );
    if ( win == 0 ) {
        net_print( "WD80X3: the card's memory window cannot be reached\r\n" );
        return 1;
    }
    net_strcpy( net_name, dp_word ? "WD8013 (shared memory)" : "WD8003 (shared memory)" );

    /* the line: /I: (2 is 9 on an AT), or found at the load */
    if ( net_opt_irq == 2 ) net_opt_irq = 9;
    if ( reg( WD_ID ) & ID_SOFTCFG ) setreg( WD_IRR, (uint8_t)( reg( WD_IRR ) | IRR_IEN ) );
    if ( net_line && net_opt_irq == NIC_NOIRQ && !net_opt_poll ) find_line();
    return 0;
}

int card_setup( void )
{
    chip_init( 0, (uint8_t)( net_flags & NICF_POLLED ? 0 : IMR_WANTED ) );
    return 0;
}

void card_stop( void )
{
    dp_stop();
    setreg( WD_MSR, (uint8_t)( ( membase >> 13 ) & 0x3F ) ); /* window off */
}

int card_send( const uint8_t *frame, unsigned int len )
{
    uint8_t *dst = page_at( dp_tx_page );

    if ( !dp_tx_wait() ) return 0;
    net_memcpy( dst, frame, len );
    if ( len < 60 ) { net_memzero( dst + len, 60 - len ); len = 60; }
    dp_tx_go( len );
    return 1;
}

/* the ring (DP8390.C emptying it into NETCORE's queue) and the ring
   overflow's recovery, in the datasheet's order: the 8-bit board's ring
   is only four frames long, so a burst while interrupts are held off
   runs it over */
int card_service( void )
{
    return dp_service();
}

const ND_TABLE nd_table = {
    NDT_SIGVAL, NDT_VERSION, NDTF_NIC,
    { 'W', 'D', '8', '0', 'x', '3', ' ', ' ' },
    ndv_init, ndv_park, ndv_halt, ndv_call
};
