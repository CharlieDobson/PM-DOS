/*
 * EEPRO100.C - EEPRO100.SYS, a driver for the Intel 8255x (i82557/8/9)
 *
 * Intel's 10/100 "EtherExpress PRO/100" chips, the i82557 and its
 * children - QEMU offers the family as i82557b and the rest.  Unlike
 * every card above, it is not driven by poking a few registers: the
 * driver builds COMMAND BLOCKS in memory and hands the chip a pointer
 * to a list of them, and receiving is a list of frame descriptors the
 * chip fills.  There is one small control register, the SCB, through
 * which the lists are started and the chip's state is read.
 *
 * A receive descriptor is followed by the frame it caught ("simplified"
 * receive).  A transmit command block points at a one-entry buffer
 * list ("flexible" transmit), as Linux's e100 does: QEMU's 82557 sends
 * an EMPTY frame for a block that carries its frame inline, and every
 * chip of the family takes the flexible form.  The chip is told at the
 * start who it is (an individual-address command) and how to behave (a
 * configure command, whose 22 bytes are the family's long-standing
 * defaults).
 *
 * THE RECEIVE RING ENDS AT AN "EL" DESCRIPTOR, the one before the next
 * to be read, and the mark moves on as each one is given back.  The
 * chip does not look at a descriptor's done bit before it writes into
 * it: without an end it would run round the ring over frames not yet
 * read.  When it reaches the end it stops (no resources) and is started
 * again at the first free descriptor once the ring is drained.
 *
 * Covers the PCI cards (82557/8/9, 82550/1) and the PRO/100 VE/VM
 * networks built into Intel's ICH2 to ICH7 chipsets.  On the shared base
 * (DRV\NETDRV.H, NETCORE.C).  86Box has no card of this family; this is
 * proved on QEMU's i82557b, i82559er and i82801.
 */
#include "netdrv.h"

/* the SCB, at the first I/O port */
#define SCB_STATUS  0x00        /* word: status and the ack bits */
#define SCB_CMD     0x02        /* word: low = a CU/RU command, high = int mask */
#define SCB_PTR     0x04        /* dword: the block a command acts on */
#define SCB_PORT    0x08        /* dword: reset and the like */
#define SCB_EEPROM  0x0E        /* word: the serial EEPROM */
#define SCB_MASK    0x0100      /* SCB_CMD: M, every interrupt masked */

/* SCB command-byte values */
#define RUC_START   0x01
#define RUC_RESUME  0x02
#define RUC_LOADBASE 0x06
#define CUC_START   0x10
#define CUC_RESUME  0x20
#define CUC_LOADBASE 0x60

/* SCB status ack bits (high byte of the status word) */
#define ACK_CX      0x8000      /* a command finished */
#define ACK_FR      0x4000      /* a frame was received */
#define ACK_CNA     0x2000      /* the CU is idle */
#define ACK_RNR     0x1000      /* the RU is out of resources */
#define ACK_ALL     0xFF00

/* a command block's command word */
#define CB_NOP      0
#define CB_IASETUP  1
#define CB_CONFIG   2
#define CB_TX       4
#define CB_SF       0x0008      /* transmit: flexible (a buffer list) */
#define CB_EL       0x8000      /* end of list */
#define CB_S        0x4000      /* suspend after this one */
#define CB_I        0x2000      /* interrupt after this one */
#define CB_C        0x8000      /* status: this one completed */
#define CB_OK       0x2000      /* status: ...and without an error */

/* the SCB status word's unit states */
#define CUS_MASK    0x00C0      /* command unit: 0 = idle */
#define RUS_MASK    0x003C      /* receive unit... */
#define RUS_READY   0x0010      /* ...4 = ready */

/* EEPROM (93C46) bits in SCB_EEPROM */
#define EE_SK       0x01
#define EE_CS       0x02
#define EE_DI       0x04
#define EE_DO       0x08

#define RFDN        16
#define TXN         4
#define RFDSZ       ( 16 + 1536 )       /* the header and a frame */
#define TXCBSZ      ( 16 + 8 + 1536 )   /* the block, its one buffer entry, the frame */
#define RFD_SIZE    1520                /* what a descriptor may be given */

#define SPIN        400000L             /* port reads: the bus times these */
#define CB_WAIT_US  100000              /* a command block, in microseconds */

static uint8_t *rfd[RFDN];              /* receive frame descriptors */
static uint8_t *txcb[TXN];              /* transmit command blocks */
static uint8_t *cmdcb;                  /* for IA setup and configure */
static uint8_t *tx_last;                /* the block sent last, or 0 */
static int      rx_cur, tx_cur;

/* the PCI cards, then the networks inside Intel's ICH2..ICH7 */
static const PCI_ID eepro_ids[] = {
    { 0x8086, 0x1229 },         /* 82557/8/9 - QEMU's i8255x */
    { 0x8086, 0x1209 },         /* 82559ER, 82551IT */
    { 0x8086, 0x1029 },         /* 82559 */
    { 0x8086, 0x1030 },         /* 82559 InBusiness */
    { 0x8086, 0x1059 },         /* 82551QM */
    { 0x8086, 0x2449 },         /* ICH2 - QEMU's i82801 */
    { 0x8086, 0x2459 }, { 0x8086, 0x245D },
    { 0x8086, 0x1031 }, { 0x8086, 0x1032 }, { 0x8086, 0x1033 },
    { 0x8086, 0x1034 }, { 0x8086, 0x1038 },                     /* ICH3 */
    { 0x8086, 0x1039 }, { 0x8086, 0x103A }, { 0x8086, 0x103B },
    { 0x8086, 0x103C }, { 0x8086, 0x103D }, { 0x8086, 0x103E }, /* ICH4 */
    { 0x8086, 0x1050 }, { 0x8086, 0x1051 }, { 0x8086, 0x1052 },
    { 0x8086, 0x1053 }, { 0x8086, 0x1054 }, { 0x8086, 0x1055 },
    { 0x8086, 0x1056 }, { 0x8086, 0x1057 },                     /* ICH5 */
    { 0x8086, 0x1064 }, { 0x8086, 0x1065 }, { 0x8086, 0x1066 },
    { 0x8086, 0x1067 }, { 0x8086, 0x1068 }, { 0x8086, 0x1069 },
    { 0x8086, 0x106A }, { 0x8086, 0x106B },                     /* ICH6 */
    { 0x8086, 0x1091 }, { 0x8086, 0x1092 }, { 0x8086, 0x1093 },
    { 0x8086, 0x1094 }, { 0x8086, 0x1095 }, { 0x8086, 0x10FE },
    { 0x8086, 0x27DC },                                         /* ICH7 */
    { 0, 0 }
};

/* Intel's long-standing default configure block, 22 bytes, but for two:
   byte 7 is 02h, not 03h - short frames are kept, not dropped, since
   QEMU counts a 60-byte frame with no CRC as short and threw away every
   ARP reply (on a real chip a runt also fails its CRC, and bad frames
   are not saved: byte 6 bit 7 is clear).  Byte 21 has the Multicast-All
   bit (08h): NetBEUI's functional address 03-00-00-00-00-01 is a
   multicast, so a card that is to carry NetBEUI must take them.  Byte
   18 bit 2 is clear: the CRC is not stored behind a frame. */
static const uint8_t config_default[22] = {
    22, 0x08, 0, 0, 0, 0, 0x32, 0x02, 1, 0,
    0x2E, 0, 0x60, 0, 0xF2, 0x48, 0, 0x40, 0xF2, 0x80, 0x3F, 0x0D
};

static uint32_t align16( uint32_t p ) { return ( p + 15 ) & ~15L; }
static void eedelay( void ) { inw( net_port + SCB_EEPROM ); }

static uint16_t scb_status( void ) { return inw( net_port + SCB_STATUS ); }

/* wait for the SCB command byte to clear (the last command taken) */
static int scb_wait( void )
{
    unsigned int n;
    for ( n = 0; n < SPIN; n++ ) {
        if ( inb( net_port + SCB_CMD ) == 0 ) return 1;
    }
    return 0;
}

static int scb_cmd( uint8_t cmd, uint32_t ptr )
{
    if ( !scb_wait() ) return 0;
    outl( net_port + SCB_PTR, ptr );
    outb( net_port + SCB_CMD, cmd );
    return 1;
}

/* a word of the 93C46.  The EEPROM address is 6 or 8 bits wide; the
   width is found by clocking address bits until the chip's dummy zero
   comes back */
static uint16_t ee_word( int addr, int abits )
{
    unsigned int n;
    uint16_t val = 0;
    int i;

    outw( net_port + SCB_EEPROM, EE_CS );
    /* command: read is 110, then the address bits, most significant first */
    for ( i = 2; i >= 0; i-- ) {
        uint16_t d = (uint16_t)( EE_CS | ( ( 6 >> i ) & 1 ? EE_DI : 0 ) );
        outw( net_port + SCB_EEPROM, d ); eedelay();
        outw( net_port + SCB_EEPROM, d | EE_SK ); eedelay();
        outw( net_port + SCB_EEPROM, d ); eedelay();
    }
    for ( i = abits - 1; i >= 0; i-- ) {
        uint16_t d = (uint16_t)( EE_CS | ( ( addr >> i ) & 1 ? EE_DI : 0 ) );
        outw( net_port + SCB_EEPROM, d ); eedelay();
        outw( net_port + SCB_EEPROM, d | EE_SK ); eedelay();
        outw( net_port + SCB_EEPROM, d ); eedelay();
    }
    for ( i = 0; i < 16; i++ ) {
        outw( net_port + SCB_EEPROM, EE_CS | EE_SK ); eedelay();
        val = (uint16_t)( ( val << 1 ) | ( ( inw( net_port + SCB_EEPROM ) & EE_DO ) ? 1 : 0 ) );
        outw( net_port + SCB_EEPROM, EE_CS ); eedelay();
    }
    outw( net_port + SCB_EEPROM, 0 );
    n = 0; (void)n;
    return val;
}

/* the EEPROM address width: clock a read of address 0 and count the
   leading bits until the chip pulls its data line low (the dummy 0) */
static int ee_abits( void )
{
    int bits = 0;
    int i;

    outw( net_port + SCB_EEPROM, EE_CS );
    for ( i = 2; i >= 0; i-- ) {
        uint16_t d = (uint16_t)( EE_CS | ( ( 6 >> i ) & 1 ? EE_DI : 0 ) );
        outw( net_port + SCB_EEPROM, d ); eedelay();
        outw( net_port + SCB_EEPROM, d | EE_SK ); eedelay();
        outw( net_port + SCB_EEPROM, d ); eedelay();
    }
    for ( bits = 1; bits <= 8; bits++ ) {
        outw( net_port + SCB_EEPROM, EE_CS | EE_DI ); eedelay();
        outw( net_port + SCB_EEPROM, EE_CS | EE_DI | EE_SK ); eedelay();
        if ( !( inw( net_port + SCB_EEPROM ) & EE_DO ) ) break;   /* the dummy zero */
        outw( net_port + SCB_EEPROM, EE_CS | EE_DI ); eedelay();
    }
    /* finish the word out */
    for ( i = 0; i < 16; i++ ) { outw( net_port + SCB_EEPROM, EE_CS | EE_SK ); eedelay(); outw( net_port + SCB_EEPROM, EE_CS ); eedelay(); }
    outw( net_port + SCB_EEPROM, 0 );
    return ( bits >= 1 && bits <= 8 ) ? bits : 6;
}

int card_find( void )
{
    const PCI_ID *which;
    int isio, i, abits;
    uint32_t at;
    unsigned int need;
    uint8_t *pool;

    if ( !net_pci_find( eepro_ids, &which ) ) return 1;
    net_pci_enable( net_pciaddr );
    /* the family has a memory BAR (0) and an I/O BAR (1); the SCB is
       reachable through either, and the port is simplest */
    net_port = (uint16_t)net_pci_bar( net_pciaddr, 1, &isio );
    if ( net_port == 0 || !isio ) {
        net_port = (uint16_t)net_pci_bar( net_pciaddr, 0, &isio );
        if ( net_port == 0 || !isio ) return 1;
    }
    net_irq = (uint8_t)net_pci_irqline( net_pciaddr );
    net_bus = NICB_PCI;
    net_flags = NICF_WORD;

    outl( net_port + SCB_PORT, 0 );             /* software reset */
    for ( i = 0; i < 10000; i++ ) eedelay();
    outw( net_port + SCB_CMD, SCB_MASK );       /* interrupts masked (M, bit 8) */

    abits = ee_abits();
    for ( i = 0; i < 3; i++ ) {
        uint16_t w = ee_word( i, abits );
        net_mac[i * 2] = (uint8_t)w;
        net_mac[i * 2 + 1] = (uint8_t)( w >> 8 );
    }
    if ( !net_mac_ok( net_mac ) ) return 1;

    if ( cmdcb == 0 ) {
        need = RFDN * RFDSZ + TXN * TXCBSZ + 128 + 16;
        pool = net_alloc( need );
        if ( pool == 0 ) return 1;
        at = align16( (uint32_t)pool );
        cmdcb = (uint8_t *)at;                   at += 128;
        for ( i = 0; i < RFDN; i++ ) { rfd[i] = (uint8_t *)at; at += RFDSZ; }
        for ( i = 0; i < TXN; i++ ) { txcb[i] = (uint8_t *)at; at += TXCBSZ; }
    }
    net_strcpy( net_name, "Intel 8255x (PRO/100)" );
    return 0;
}

/* run one command block through the CU and wait for it to complete:
   an address setup or a configure takes microseconds */
static int run_cb( uint8_t *cb )
{
    NET_WAIT wait;

    if ( !scb_cmd( CUC_START, (uint32_t)cb ) ) return 0;
    net_wait_begin( &wait, CB_WAIT_US );
    while ( !( *(volatile uint16_t *)cb & CB_C ) && !net_wait_over( &wait ) ) ;
    return ( *(volatile uint16_t *)cb & CB_C ) != 0;
}

int card_setup( void )
{
    int i;
    uint8_t *cb = cmdcb;

    outl( net_port + SCB_PORT, 0 );             /* reset */
    for ( i = 0; i < 10000; i++ ) eedelay();
    outw( net_port + SCB_CMD, SCB_MASK );       /* masked while it is set up */

    /* both unit bases absolute (zero) so the links below are addresses */
    scb_cmd( RUC_LOADBASE, 0 );
    scb_cmd( CUC_LOADBASE, 0 );

    /* who we are */
    net_memzero( cb, 32 );
    *(uint16_t *)( cb + 2 ) = CB_IASETUP | CB_EL;
    net_memcpy( cb + 8, net_mac, 6 );
    if ( !run_cb( cb ) ) return 1;

    /* how to behave */
    net_memzero( cb, 32 );
    *(uint16_t *)( cb + 2 ) = CB_CONFIG | CB_EL;
    net_memcpy( cb + 8, config_default, 22 );
    if ( !run_cb( cb ) ) return 1;

    /* the receive descriptors, linked in a ring, each able to hold a
       whole frame right behind its 16-byte header (simplified), the
       last one the end of the ring (EL) */
    for ( i = 0; i < RFDN; i++ ) {
        uint8_t *r = rfd[i];
        net_memzero( r, 16 );
        *(uint16_t *)( r + 2 ) = (uint16_t)( i == RFDN - 1 ? CB_EL : 0 );
        *(uint32_t *)( r + 4 ) = (uint32_t)rfd[( i + 1 ) % RFDN];  /* link */
        *(uint32_t *)( r + 8 ) = 0xFFFFFFFFL;                      /* no buffer descriptor */
        *(uint16_t *)( r + 14 ) = RFD_SIZE;
    }
    for ( i = 0; i < TXN; i++ ) {
        uint8_t *t = txcb[i];
        net_memzero( t, 24 );
        *(uint16_t *)( t + 0 ) = CB_C;                             /* free */
    }
    rx_cur = tx_cur = 0;
    tx_last = 0;

    if ( !scb_cmd( RUC_START, (uint32_t)rfd[0] ) ) return 1;

    /* what setting up raised (the CU going idle) is cleared before the
       mask comes off: a level line asserted with nobody to answer it
       is shut by the kernel after 256 in a second */
    outw( net_port + SCB_STATUS, ACK_ALL );
    outw( net_port + SCB_CMD, (uint16_t)( net_flags & NICF_POLLED ? SCB_MASK : 0 ) ); /* masked, or let it interrupt */
    return 0;
}

void card_stop( void )
{
    outl( net_port + SCB_PORT, 0 );             /* reset: CU and RU idle */
    outw( net_port + SCB_CMD, SCB_MASK );       /* interrupts masked */
}

int card_send( const uint8_t *frame, unsigned int len )
{
    int entry = tx_cur;
    uint8_t *t = txcb[entry];
    unsigned int n;

    /* one block at a time: the one before it done and the command unit
       idle, since a start while the unit is still active is not taken */
    if ( tx_last ) {
        for ( n = 0; n < SPIN; n++ ) {
            if ( ( *(volatile uint16_t *)tx_last & CB_C ) && !( scb_status() & CUS_MASK ) ) break;
        }
        if ( n == SPIN ) { net_stats.txerrors++; return 0; }
    }
    *(uint16_t *)( t + 0 ) = 0;                      /* status */
    *(uint16_t *)( t + 2 ) = CB_TX | CB_SF | CB_EL;
    *(uint32_t *)( t + 4 ) = 0;                      /* link (end of list) */
    *(uint32_t *)( t + 8 ) = (uint32_t)( t + 16 );   /* the buffer list */
    *(uint16_t *)( t + 12 ) = 0;                     /* no bytes in the block itself */
    t[14] = 0xE0;                                    /* transmit threshold */
    t[15] = 1;                                       /* one buffer */
    *(uint32_t *)( t + 16 ) = (uint32_t)( t + 24 );  /* the buffer: address, */
    *(uint16_t *)( t + 20 ) = (uint16_t)len;         /* ...length, */
    *(uint16_t *)( t + 22 ) = 1;                     /* ...and the last one */
    net_memcpy( t + 24, frame, len );
    if ( !scb_cmd( CUC_START, (uint32_t)t ) ) { net_stats.txerrors++; return 0; }
    tx_last = t;
    tx_cur = ( entry + 1 ) % TXN;
    return 1;
}

static void rx_drain( void )
{
    unsigned int len, n;
    uint16_t st;
    uint8_t *r, *slot;

    for ( n = 0; n < RFDN; n++ ) {
        r = rfd[rx_cur];
        st = *(volatile uint16_t *)r;
        if ( !( st & CB_C ) ) break;                     /* not filled yet */
        /* the count's top bits are EOF and F, which QEMU does not set;
           there is no CRC behind the frame (configure byte 18) */
        len = *(volatile uint16_t *)( r + 12 ) & 0x3FFF;
        if ( ( st & CB_OK ) && len >= NIC_HDRLEN && len <= NIC_MAXFRAME ) {
            slot = net_rx_begin();
            net_memcpy( slot, r + 16, len );
            net_rx_commit( len );
        } else {
            net_stats.rxerrors++;
        }
        /* give it back as the new end of the ring, then take the end
           off the one before it */
        *(volatile uint16_t *)( r + 0 ) = 0;
        *(volatile uint16_t *)( r + 12 ) = 0;
        *(volatile uint16_t *)( r + 2 ) = CB_EL;
        *(volatile uint16_t *)( rfd[( rx_cur + RFDN - 1 ) % RFDN] + 2 ) = 0;
        rx_cur = ( rx_cur + 1 ) % RFDN;
    }
}

int card_service( void )
{
    uint16_t st;
    unsigned int n;
    int mine = 0;

    for ( n = 0; n < 8; n++ ) {
        st = scb_status();
        if ( !( st & ACK_ALL ) ) break;
        mine = 1;
        outw( net_port + SCB_STATUS, (uint16_t)( st & ACK_ALL ) ); /* ack */
        if ( st & ( ACK_FR | ACK_RNR ) ) rx_drain();
    }
    /* the receive unit stopped at the end of the ring: drained, it is
       started again at the first free descriptor */
    if ( ( scb_status() & RUS_MASK ) != RUS_READY ) {
        rx_drain();
        scb_cmd( RUC_START, (uint32_t)rfd[rx_cur] );
    }
    return mine;
}

const ND_TABLE nd_table = {
    NDT_SIGVAL, NDT_VERSION, NDTF_NIC,
    { 'E', 'E', 'P', 'R', 'O', '1', '0', '0' },
    ndv_init, ndv_park, ndv_halt, ndv_call
};
