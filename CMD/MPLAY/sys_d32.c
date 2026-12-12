/*
 * SYS_D32.C - MPLAY's system calls, PM-DOS native: what only MPLAY has
 * (with PMWRITE).  The calls the native programs share are CMD\LIB's
 * D32*.C: D32SYS.H says how a native program calls the kernel; the
 * screen and the keyboard, the mouse, files, another program and a
 * graphics screen are there.  What is here:
 *
 *   38h, 6601h    how the country writes a number, a date and a time,
 *                 and which code page the screen's characters are in
 *   F1h/2Ch       that code page's table: what its 80h-FFh are
 *   the timer     a clock finer than 2Ch's
 *   F1h/25h, 12h  the 32-bit drivers, and the PCI bus
 *
 * The ROM's font is read out of the first megabyte with 21h/F1h AL=20h -
 * see CMD\LIB\DGFX.C for where it is found.
 *
 * A DRIVE THAT WILL NOT ANSWER IS FAILED, from the first call on: the
 * INT 24h handler in DOSINT.ASM is installed by sys_init, so that a
 * diskette drive with no diskette in the drive is an error code and
 * never the kernel's own question over a full-screen program.
 * sys_crit_seen says that it happened.
 */
#include "d32sys.h"
#include "sys.h"

void __cdecl break_handler( void );
void __cdecl crit_handler( void );
int  __cdecl crit_take( void );
void mp_main( void );

COUNTRY country = { 0, '-', ':', ',', '.', 0, 437 };

static char     tail[300];

void __cdecl dos_entry( void )
{
    mp_main();
}

/* ------------------------------------------------------------------ */
/* the program                                                         */
/* ------------------------------------------------------------------ */

int sys_init( void )
{
    REGS regs;
    char probe[PATH_LEN];

    sys_psp_init( tail, sizeof( tail ) );
    /* a drive that will not answer is failed, and whoever asked says so */
    clear( &regs );
    regs.edx = (uint32_t)crit_handler;
    call21( &regs, 0x2524 );

    sys_get_cwd( sys_get_drive(), probe, sizeof( probe ) );    /* are there long names? */

    /* 38h: how this country writes a number, a date and a time */
    mem_set( probe, 0, 40 );
    clear( &regs );
    regs.edx = (uint32_t)probe;
    call21( &regs, 0x3800 );
    if ( !CF( regs ) ) {
        country.date_order = probe[0] <= 2 ? probe[0] : 0;
        if ( probe[7] ) {
            country.thousands = probe[7];
            fmt_group_set( probe[7] );
        }
        if ( probe[9] ) {
            country.decimal = probe[9];
        }
        if ( probe[0x0B] ) {
            country.date_sep = probe[0x0B];
        }
        if ( probe[0x0D] ) {
            country.time_sep = probe[0x0D];
        }
        country.clock24 = probe[0x11] & 1;
    }
    /* 6601h: the code page the screen's characters are in */
    clear( &regs );
    call21( &regs, 0x6601 );
    if ( !CF( regs ) && (regs.ebx & 0xFFFF) != 0 ) {
        country.codepage = (int)(regs.ebx & 0xFFFF);
    }
    return 0;
}

/* 21h/F1h AL=2Ch: what 80h-FFh of the code page in use are, the table
   the kernel turns long names with.  A kernel before the call answers
   CF and 1, and "high" is left alone. */
int sys_cp_table( uint16_t *high )
{
    REGS regs;

    clear( &regs );
    regs.edi = (uint32_t)high;
    call21( &regs, F1( 0x2C, 0 ) );
    return CF( regs ) ? 0 : (int)(regs.eax & 0xFFFF);
}

/* ^C is not a way out of a program that has changed the screen mode
   and holds a document nobody has saved */
void sys_break_install( void )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)break_handler;
    call21( &regs, 0x2523 );
    clear( &regs );
    regs.edx = (uint32_t)crit_handler;
    call21( &regs, 0x2524 );
}

/* 4400h: a device, and the console's input or output */
static int is_console( uint32_t handle )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    call21( &regs, 0x4400 );
    return !CF( regs ) && (regs.edx & 0x80) && (regs.edx & 0x03);
}

int sys_stdout_is_console( void )
{
    return is_console( 1 );
}

int sys_crit_seen( void )
{
    return crit_take();
}

/* where MPLAY.EXE is - MPLAY.INI is kept beside it */
const char *sys_program_dir( void )
{
    return sys_self( "MPLAY.EXE", 1 );
}

/* ------------------------------------------------------------------ */
/* the clock                                                           */
/* ------------------------------------------------------------------ */

/*
 * A CLOCK FINER THAN 2Ch's, which is good to a tick - 55 milliseconds.
 * ACROREAD's (ACROREAD\SYS_D32.C says how it came about).
 *
 * The timer chip's counter 0 can be read from here, a port at a time,
 * with no BIOS in it.  The counter runs from 65536 down to nothing 18.2
 * times a second - or twice that often, counting by twos, in mode 3,
 * which is how most BIOSes leave it; the chip says which.  This adds up
 * how far the counter ran since the last asking, so it keeps time for
 * as long as it is asked more often than the counter goes round, and
 * runs slow - never fast - when it is not.
 */
uint32_t sys_clock_ms( void )
{
    static int started, by_twos;
    static uint32_t last, halves, millis;
    uint32_t now;

    if ( !started ) {
        port_out( 0x43, 0xE2 );             /* read back counter 0's status: */
        by_twos = ((port_in( 0x40 ) >> 1) & 3) == 3;        /* bits 3-1, its mode */
    }
    port_out( 0x43, 0x00 );                 /* hold counter 0 still to be read */
    now = port_in( 0x40 ) & 0xFF;
    now |= (port_in( 0x40 ) & 0xFF) << 8;
    if ( started ) {
        /* in half ticks of the chip's 1,193,182 a second */
        halves += by_twos ? ((last - now) & 0xFFFF) : ((last - now) & 0xFFFF) * 2;
        millis += halves / 2386;
        halves %= 2386;
    }
    started = 1;
    last = now;
    return millis;
}

/* ------------------------------------------------------------------ */
/* the drivers and the bus                                             */
/* ------------------------------------------------------------------ */

/* F1h/25h: the 32-bit drivers.  NDF_COUNT (0) says how many rows there
   are, NDF_INFO (1) copies a row - 8 bytes of name and six dwords, the
   fifth of which (offset 20) is the driver table's flags - and
   NDF_CALL (2) is the driver's own CALL entry */
int sys_driver_find( uint32_t flag )
{
    REGS regs;
    uint8_t row[32];
    unsigned int count, index;

    clear( &regs );
    call21( &regs, F1( 0x25, 0 ) );
    if ( CF( regs ) ) {
        return -1;
    }
    count = regs.ecx;
    for ( index = 0; index < count && index < 8; index++ ) {
        clear( &regs );
        regs.edx = index;
        regs.edi = (uint32_t)row;
        call21( &regs, F1( 0x25, 1 ) );
        if ( !CF( regs ) && (*(uint32_t *)(row + 20) & flag) ) {
            return (int)index;
        }
    }
    return -1;
}

int sys_bus( uint32_t fn, uint32_t *regs6 )
{
    REGS regs;

    clear( &regs );
    regs.ebx = regs6[1];
    regs.ecx = regs6[2];
    regs.edx = regs6[3];
    regs.esi = regs6[4];
    regs.edi = regs6[5];
    call21( &regs, F1( 0x12, fn ) );
    regs6[0] = regs.eax;
    regs6[1] = regs.ebx;
    regs6[2] = regs.ecx;
    regs6[3] = regs.edx;
    regs6[4] = regs.esi;
    regs6[5] = regs.edi;
    return !CF( regs );
}

int sys_driver_call( int row, uint32_t fn, void *buf, uint32_t len, uint32_t *answer )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)row;
    regs.ebx = fn;
    regs.ecx = buf != NULL ? len : 0;
    regs.edi = (uint32_t)buf;
    call21( &regs, F1( 0x25, 2 ) );
    if ( answer != NULL ) {
        *answer = regs.eax;
    }
    return result( &regs );
}
