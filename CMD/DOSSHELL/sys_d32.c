/*
 * SYS_D32.C - DOSSHELL's system calls, PM-DOS native: what only DOSSHELL
 * has.  The calls the native programs share are CMD\LIB's D32*.C:
 * D32SYS.H says how a native program calls the kernel, D32CON.C has the
 * screen and the keyboard, D32MOUSE.C the mouse, D32PROG.C what a shell
 * adds (another program, the command interpreter, the drives, how full
 * a disk is), D32VID.C a graphics screen.  The ROM's fonts are read out
 * of the first megabyte with 21h/F1h AL=20h - see GFX.C for where they
 * are found.
 */
#include "d32sys.h"
#include "sys.h"
#include "shell.h"

void __cdecl break_handler( void );
void __cdecl crit_handler( void );
int  __cdecl crit_take( void );

COUNTRY country = { 0, '-', ':', 0 };

static char     tail[300];

void __cdecl dos_entry( void )
{
    shell_main();
}

/* ------------------------------------------------------------------ */
/* the program                                                         */
/* ------------------------------------------------------------------ */

int sys_init( void )
{
    REGS regs;
    char probe[PATH_MAX];

    sys_psp_init( tail, sizeof( tail ) );
    sys_get_cwd( sys_get_drive(), probe, sizeof( probe ) );    /* are there long names? */

    /* ^C is a key, and a drive that will not answer is failed and the
       shell says so itself */
    clear( &regs );
    regs.edx = (uint32_t)break_handler;
    call21( &regs, 0x2523 );
    clear( &regs );
    regs.edx = (uint32_t)crit_handler;
    call21( &regs, 0x2524 );

    /* 38h: how this country writes a number, a date and a time */
    mem_set( probe, 0, 40 );
    clear( &regs );
    regs.edx = (uint32_t)probe;
    call21( &regs, 0x3800 );
    if ( !CF( regs ) ) {
        country.date_order = probe[0] <= 2 ? probe[0] : 0;
        if ( probe[7] ) {
            fmt_group_set( probe[7] );
        }
        if ( probe[0x0B] ) {
            country.date_sep = probe[0x0B];
        }
        if ( probe[0x0D] ) {
            country.time_sep = probe[0x0D];
        }
        country.clock24 = probe[0x11] & 1;
    }
    return 0;
}

int sys_crit_seen( void )
{
    return crit_take();
}

/* where DOSSHELL.EXE is - DOSSHELL.INI is kept beside it */
const char *sys_program_dir( void )
{
    return sys_self( "DOSSHELL.EXE", 1 );
}

/* ------------------------------------------------------------------ */
/* drives and directories                                              */
/* ------------------------------------------------------------------ */

/* the volume's label: the one root entry with the label attribute,
   which the classic search hands over when asked for that alone */
int sys_volume_label( int drv, char *label )
{
    static uint8_t dta[64];
    static char pattern[8] = "A:\\*.*";
    REGS regs;
    const char *name;
    int pos = 0;

    label[0] = 0;
    pattern[0] = (char)('A' + drv);
    clear( &regs );
    regs.edx = (uint32_t)dta;
    call21( &regs, 0x1A00 );
    clear( &regs );
    regs.ecx = ATTR_VOLUME;
    regs.edx = (uint32_t)pattern;
    call21( &regs, 0x4E00 );
    if ( CF( regs ) || !(dta[0x15] & ATTR_VOLUME) ) {
        return 0;
    }
    for ( name = (const char *)dta + 0x1E; *name && pos < 11; name++ ) {
        if ( *name != '.' ) {                   /* eleven characters, kept as 8.3 */
            label[pos++] = *name;
        }
    }
    label[pos] = 0;
    return 1;
}
