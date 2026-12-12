/*
 * D32BRK.H - the ^C handler (CMD\LIB\D32BRK.C), for a program whose
 * DOSINT.ASM has a break_handler: 23h is set to it, so that ^C does
 * what that handler says instead of ending the program.
 */
#ifndef D32BRK_H
#define D32BRK_H

#include "d32core.h"

void  sys_break_install( void );

#endif
