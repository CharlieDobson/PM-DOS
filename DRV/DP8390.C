/*
 * DP8390.C - the National DP8390, shared by NE2000.SYS and WD80X3.SYS
 *
 * See DP8390.H.  Everything here was in both drivers, twice, and the two
 * copies drifted apart: WD80X3's ring overflow went without the chip's
 * stop and restart that NE2000's had (until 2026-12-06), and NE2000's
 * waited for the chip's reset bit where the datasheet says to wait
 * 1.6 ms.  Now there is one of each, in the datasheet's order (National's
 * DP8390D, "Buffer Ring Overflow").
 */
#include "ndrv.h"
#include "nic.h"
#include "dp8390.h"

uint8_t  dp_inb( uint16_t port );
#pragma aux dp_inb = "in al,dx" parm [dx] value [al] modify exact [al];
void     dp_outb( uint16_t port, uint8_t value );
#pragma aux dp_outb = "out dx,al" parm [dx] [al] modify exact [];

uint16_t       dp_base;
unsigned char  dp_word;
uint8_t        dp_tx_page, dp_rx_start, dp_rx_stop;
NIC_STATBLOCK *dp_stats;

/* a frame cannot be loaded while the one before it is being sent, which
   is 1.2 ms at most.  The wait is a count of port reads, each a trip
   across the bus that the bus times (a microsecond on ISA), so it ends:
   a chip that has died takes a send down, not the machine */
#define SPIN_TXP    200000L

uint8_t dp_rd( unsigned int reg )
{
    return dp_inb( (uint16_t)( dp_base + reg ) );
}

void dp_wr( unsigned int reg, uint8_t value )
{
    dp_outb( (uint16_t)( dp_base + reg ), value );
}

/* from a stopped chip to a running one, as the datasheet orders it: the
   registers written in loopback, the station address and every multicast
   address on page 1 (NetBEUI's functional address 03-00-00-00-00-01 is a
   multicast), started with the ring empty, and only then out of loopback
   and the interrupts on.  LOOP keeps it in internal loopback (DCR's LS
   clear and TCR's LB set), where a frame sent never reaches the wire */
void dp_setup( const uint8_t *mac, int loop, uint8_t imr )
{
    int i;

    dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_STP );
    dp_wr( NE_DCR, (uint8_t)( DCR_FT1 | ( loop ? 0 : DCR_LS ) | ( dp_word ? DCR_WTS : 0 ) ) );
    dp_wr( NE_RBCR0, 0 );
    dp_wr( NE_RBCR1, 0 );
    dp_wr( NE_RCR, RCR_MON );
    dp_wr( NE_TCR, TCR_LB );
    dp_wr( NE_TPSR, dp_tx_page );
    dp_wr( NE_PSTART, dp_rx_start );
    dp_wr( NE_BNRY, dp_rx_start );
    dp_wr( NE_PSTOP, dp_rx_stop );
    dp_wr( NE_ISR, 0xFF );
    dp_wr( NE_IMR, 0 );
    dp_wr( NE_CR, CR_PAGE1 | CR_RD2 | CR_STP );
    for ( i = 0; i < 6; i++ ) dp_wr( NE_PAR0 + i, mac[i] );
    for ( i = 0; i < 8; i++ ) dp_wr( NE_MAR0 + i, 0xFF );
    dp_wr( NE_CURR, (uint8_t)( dp_rx_start + 1 ) );    /* BNRY + 1: empty */
    dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_STP );
    dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
    dp_wr( NE_ISR, 0xFF );
    dp_wr( NE_TCR, (uint8_t)( loop ? TCR_LB : 0 ) );
    dp_wr( NE_RCR, (uint8_t)( RCR_AB | RCR_AM ) );
    dp_wr( NE_IMR, imr );
}

void dp_stop( void )
{
    dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_STP );
    dp_wr( NE_IMR, 0 );
    dp_wr( NE_ISR, 0xFF );
}

/* 1 when the last frame has gone and the transmit pages are free; 0 (and
   counted) for a chip that never says so */
int dp_tx_wait( void )
{
    long n;

    for ( n = 0; n < SPIN_TXP; n++ ) {
        if ( !( dp_rd( NE_CR ) & CR_TXP ) ) return 1;
    }
    dp_stats->txerrors++;
    return 0;
}

/* the frame loaded at dp_tx_page, len bytes (60 at least), to the wire */
void dp_tx_go( unsigned int len )
{
    dp_wr( NE_TPSR, dp_tx_page );
    dp_wr( NE_TBCR0, (uint8_t)len );
    dp_wr( NE_TBCR1, (uint8_t)( len >> 8 ) );
    dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_TXP | CR_STA );
}

/* THE RING EMPTIED into the driver's queue.  Each frame begins with the
   chip's 4-byte header - its status, the page after it, its length with
   the header - at BNRY + 1, the page after the last one given back, and
   the ring runs to CURR, where the chip will put the next.  A frame that
   is not whole, of a length no frame has, or whose next page is outside
   the ring, is a ring the chip and the driver no longer agree about: it
   is started again empty.  Bounded by the ring's size in frames, not by
   CURR, which the chip moves while this runs */
void dp_drain( void )
{
    uint8_t  curr, next, page, hdr[4];
    unsigned int count, len, n, addr, first;
    uint8_t *slot;

    for ( n = 0; n < 64; n++ ) {
        dp_wr( NE_CR, CR_PAGE1 | CR_RD2 | CR_STA );
        curr = dp_rd( NE_CURR );
        dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
        page = (uint8_t)( dp_rd( NE_BNRY ) + 1 );
        if ( page >= dp_rx_stop ) page = dp_rx_start;
        if ( page == curr ) break;

        dp_read( (uint16_t)( (unsigned int)page << 8 ), hdr, 4 );
        next = hdr[1];
        count = (unsigned int)hdr[2] | ( (unsigned int)hdr[3] << 8 );
        if ( !( hdr[0] & RSR_PRX ) || count < 4 + NIC_HDRLEN || count > 4 + NIC_MAXFRAME + 4
                || next < dp_rx_start || next >= dp_rx_stop ) {
            dp_stats->rxerrors++;
            dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_STP );
            dp_wr( NE_BNRY, dp_rx_start );
            dp_wr( NE_CR, CR_PAGE1 | CR_RD2 | CR_STP );
            dp_wr( NE_CURR, (uint8_t)( dp_rx_start + 1 ) );
            dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
            break;
        }
        len = count - 4;
        if ( len > NIC_MAXFRAME ) len = NIC_MAXFRAME;   /* the CRC, on a real chip */
        slot = dp_rx_slot();
        /* a frame that runs off the end of the ring goes on at its start:
           read in two pieces, as the chip's DMA may not wrap */
        addr = ( (unsigned int)page << 8 ) + 4;
        first = ( (unsigned int)dp_rx_stop << 8 ) - addr;
        if ( len > first ) {
            dp_read( (uint16_t)addr, slot, first );
            dp_read( (uint16_t)( (unsigned int)dp_rx_start << 8 ), slot + first, len - first );
        } else {
            dp_read( (uint16_t)addr, slot, len );
        }
        dp_rx_done( len );
        /* BNRY trails the next frame's page by one; the page before the
           ring's first is its last */
        dp_wr( NE_BNRY, (uint8_t)( next == dp_rx_start ? dp_rx_stop - 1 : next - 1 ) );
    }
}

/* THE RING RAN OVER: the datasheet's recovery.  Note a transmit in
   flight, stop the chip and give it the 1.6 ms it needs to finish a
   frame on the wire (its reset bit is "not a reliable indicator"), clear
   the remote count, start it in loopback, empty the ring, clear the
   overflow, leave loopback, and send again what the stop cut off */
static void dp_overflow( void )
{
    int resend;

    dp_stats->overflows++;
    resend = ( dp_rd( NE_CR ) & CR_TXP ) != 0;
    dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_STP );
    dp_delay_us( 1600 );
    dp_wr( NE_RBCR0, 0 );
    dp_wr( NE_RBCR1, 0 );
    if ( resend && ( dp_rd( NE_ISR ) & ( ISR_PTX | ISR_TXE ) ) ) resend = 0;
    dp_wr( NE_TCR, TCR_LB );
    dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
    dp_drain();
    dp_wr( NE_ISR, ISR_OVW );
    dp_wr( NE_TCR, 0 );
    if ( resend ) dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_TXP | CR_STA );
}

/* what the chip has to say, and the answer to it.  Interrupts off.  1 if
   any of it was the chip's */
int dp_service( void )
{
    uint8_t  isr;
    unsigned int n;
    int      mine = 0;

    for ( n = 0; n < 8; n++ ) {
        dp_wr( NE_CR, CR_PAGE0 | CR_RD2 | CR_STA );
        isr = dp_rd( NE_ISR );
        if ( !( isr & ISR_ALL ) ) break;
        mine = 1;
        if ( isr & ISR_OVW ) {
            dp_overflow();
        } else if ( isr & ( ISR_PRX | ISR_RXE ) ) {
            dp_wr( NE_ISR, ISR_PRX | ISR_RXE );
            if ( isr & ISR_RXE ) dp_stats->rxerrors++;
            dp_drain();
        }
        if ( isr & ( ISR_PTX | ISR_TXE ) ) {
            dp_wr( NE_ISR, ISR_PTX | ISR_TXE );
            if ( isr & ISR_TXE ) dp_stats->txerrors++;
        }
        if ( isr & ISR_CNT ) {          /* the tallies: reading them clears them */
            dp_rd( NE_CNTR0 );
            dp_rd( NE_CNTR1 );
            dp_rd( NE_CNTR2 );
            dp_wr( NE_ISR, ISR_CNT );
        }
    }
    return mine;
}
