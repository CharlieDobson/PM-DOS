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
