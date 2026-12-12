/*
 * SYS_D32.C - HELP's system calls, PM-DOS native: what only HELP has.
 * The calls the native programs share are CMD\LIB's D32*.C: D32SYS.H
 * says how a native program calls the kernel, D32CON.C has the screen
 * and the keyboard, D32MOUSE.C the mouse, D32SELF.C where HELP.EXE is.
 */
#include "d32sys.h"
#include "sys.h"
#include "help.h"

static char     tail[300];

void __cdecl dos_entry( void )
{
    help_main();
}

int sys_init( void )
{
    char probe[PATH_MAX];

    sys_psp_init( tail, sizeof( tail ) );
    sys_get_cwd( sys_get_drive(), probe, sizeof( probe ) );    /* are there long names? */
    return 0;
}

/* where HELP.EXE itself is */
const char *sys_program_path( void )
{
    return sys_self( "HELP.EXE", 0 );
}
