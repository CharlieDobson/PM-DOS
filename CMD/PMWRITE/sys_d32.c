/*
 * SYS_D32.C - PMWRITE's system calls, PM-DOS native: what only PMWRITE
 * has (with MPLAY).  The calls the native programs share are CMD\LIB's
 * D32*.C: D32SYS.H says how a native program calls the kernel; the
 * screen and the keyboard, the mouse, files, another program and a
 * graphics screen are there.  What is here:
 *
 *   38h, 6601h    how the country writes a number, a date and a time,
 *                 and which code page the screen's characters are in
 *   F1h/2Ch       that code page's table: what its 80h-FFh are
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
void pw_main( void );

COUNTRY country = { 0, '-', ':', ',', '.', 0, 437 };

static char     tail[300];

void __cdecl dos_entry( void )
{
    pw_main();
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

int sys_crit_seen( void )
{
    return crit_take();
}

/* where PMWRITE.EXE is - PMWRITE.INI and the saved work are kept beside
   it */
const char *sys_program_dir( void )
{
    return sys_self( "PMWRITE.EXE", 1 );
}
