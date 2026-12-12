/*
 * D32EXEC.H - another program (CMD\LIB\D32EXEC.C).
 */
#ifndef D32EXEC_H
#define D32EXEC_H

#include "d32core.h"

/* "prog" loaded and run with "tail" as its command tail -> its exit
   code, or -1 and *error = why it could not be run */
int   sys_exec( const char *prog, const char *tail, int *error );

#endif
