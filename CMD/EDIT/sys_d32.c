/*
 * SYS_D32.C - EDIT's system calls, PM-DOS native: what only EDIT has.
 * The calls the native programs share are CMD\LIB's D32*.C: D32SYS.H
 * says how a native program calls the kernel, D32CON.C has the screen
 * and the keyboard, D32MOUSE.C the mouse.
 */
#include "d32sys.h"
#include "sys.h"
#include "edit.h"

static char     tail[300];

void __cdecl dos_entry( void )
{
    edit_main();
}

int sys_init( void )
{
    char probe[PATH_MAX];

    sys_psp_init( tail, sizeof( tail ) );
    sys_get_cwd( sys_get_drive(), probe, sizeof( probe ) );    /* are there long names? */
    return 0;
}

/* The capital of every byte, as DOS 7's EDIT compares with Match Case
   off: A-Z for a-z, and for 80h-FFh what the system's country says
   (6521h over the 128 bytes) - with no COUNTRY= line that is PM-DOS's
   own code page 437 table.  If the call is refused they stay as they
   are. */
void sys_upper_table( uint8_t *table )
{
    REGS regs;
    int ch;

    for ( ch = 0; ch < 256; ch++ ) {
        table[ch] = (uint8_t)(ch >= 'a' && ch <= 'z' ? ch - 'a' + 'A' : ch);
    }
    clear( &regs );
    regs.ecx = 128;
    regs.edx = (uint32_t)(table + 128);
    call21( &regs, 0x6521 );
}
