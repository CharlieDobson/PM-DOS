/*
 * DP8390.H - the National DP8390, the chip NE2000.SYS and WD80X3.SYS drive
 *
 * The NE2000 and its clones reach the 8390's memory through a data port
 * (the chip's remote DMA); the WD8003 and WD8013 map it into a window of
 * the machine's memory.  The chip itself is the same, and DP8390.C is
 * what the two drivers share of it: the registers, starting and stopping
 * it, the receive ring emptied, the ring overflow's recovery, a frame
 * sent, and the answer to its interrupt.  The board's own source finds
 * the board, moves the bytes and keeps the queue.
 *
 * THE BOARD'S DRIVER sets dp_base, dp_word, dp_tx_page, dp_rx_start,
 * dp_rx_stop and dp_stats before it calls dp_setup, and provides the four
 * functions below, which the core calls.  Interrupts are the caller's
 * business, as they were in each driver: off while the ring is emptied.
 *
 * Built once for each driver (BUILD.CMD): wcc386 -mf -3r -s -zl.
 */
#ifndef DP8390_H
#define DP8390_H

/* the registers, as offsets from the chip's first port */
#define NE_CR       0x00    /* command, every page */
#define NE_PSTART   0x01    /* page 0, written */
#define NE_PSTOP    0x02
#define NE_BNRY     0x03
#define NE_TPSR     0x04
#define NE_TBCR0    0x05
#define NE_TBCR1    0x06
#define NE_ISR      0x07
#define NE_RSAR0    0x08
#define NE_RSAR1    0x09
#define NE_RBCR0    0x0A
#define NE_RBCR1    0x0B
#define NE_RCR      0x0C
#define NE_TCR      0x0D
#define NE_DCR      0x0E
#define NE_IMR      0x0F
#define NE_RSR      0x0C    /* page 0, read */
#define NE_CNTR0    0x0D
#define NE_CNTR1    0x0E
#define NE_CNTR2    0x0F
#define NE_PAR0     0x01    /* page 1 */
#define NE_CURR     0x07
#define NE_MAR0     0x08    /* the multicast hash, eight bytes */

#define CR_STP      0x01
#define CR_STA      0x02
#define CR_TXP      0x04
#define CR_RD0      0x08    /* remote read */
#define CR_RD1      0x10    /* remote write */
#define CR_RD2      0x20    /* no remote DMA */
#define CR_PAGE0    0x00
#define CR_PAGE1    0x40

#define ISR_PRX     0x01    /* a frame arrived */
#define ISR_PTX     0x02    /* a frame went */
#define ISR_RXE     0x04    /* ...with an error */
#define ISR_TXE     0x08
#define ISR_OVW     0x10    /* the ring ran over */
#define ISR_CNT     0x20    /* a tally counter is half full */
#define ISR_RDC     0x40    /* a remote DMA finished */
#define ISR_RST     0x80    /* the chip is stopped */
#define ISR_ALL     ( ISR_PRX | ISR_PTX | ISR_RXE | ISR_TXE | ISR_OVW | ISR_CNT )

#define DCR_WTS     0x01    /* word transfers */
#define DCR_LS      0x08    /* not loopback (the DMA's own) */
#define DCR_FT1     0x40    /* FIFO threshold 8 words */

#define RCR_AB      0x04    /* take broadcasts */
#define RCR_AM      0x08    /* take multicast (filtered by the MAR hash) */
#define RCR_MON     0x20    /* take nothing */

#define TCR_LB      0x02    /* internal loopback */

#define RSR_PRX     0x01    /* the frame in the ring is whole */

#define IMR_WANTED  ( ISR_PRX | ISR_PTX | ISR_RXE | ISR_TXE | ISR_OVW )

/* six pages hold the longest frame to send; the rest is the ring */
#define TX_PAGES    6

/* THE CHIP AS THE BOARD'S DRIVER SETS IT UP */
extern uint16_t       dp_base;          /* the chip's first register port */
extern unsigned char  dp_word;          /* 16-bit transfers (DCR's WTS) */
extern uint8_t        dp_tx_page;       /* the first page sent from */
extern uint8_t        dp_rx_start;      /* the ring: its first page */
extern uint8_t        dp_rx_stop;       /* ...and the page past its last */
extern NIC_STATBLOCK *dp_stats;         /* the counts the core adds to */

/* WHAT THE BOARD'S DRIVER GIVES THE CORE */
void     dp_read( uint16_t addr, void *buf, unsigned int len );
                                        /* bytes of the chip's memory */
uint8_t *dp_rx_slot( void );            /* where the next frame goes */
void     dp_rx_done( unsigned int len );    /* ...and it is there */
void     dp_delay_us( unsigned int usec );  /* at least that long */

/* THE CORE (DP8390.C) */
uint8_t  dp_rd( unsigned int reg );
void     dp_wr( unsigned int reg, uint8_t value );
void     dp_setup( const uint8_t *mac, int loop, uint8_t imr );
void     dp_stop( void );
int      dp_tx_wait( void );            /* 1 once a frame may be loaded */
void     dp_tx_go( unsigned int len );  /* send what is at dp_tx_page */
void     dp_drain( void );
int      dp_service( void );            /* 1 if the chip was asking */

#endif /* DP8390_H */
