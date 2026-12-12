/*
 * D32DIR.H - drives, the current directory, attributes and names: the
 * calls that take a drive or a path and open nothing (CMD\LIB\D32DIR.C).
 * The current drive is D32CORE's (sys_get_drive): nearly every program
 * asks for it.
 */
#ifndef D32DIR_H
#define D32DIR_H

#include "d32core.h"

void  sys_set_drive( int drv );
int   sys_drive_valid( int drv );
/* "DIR\SUB", no drive, no lead '\'; ERR_NOPATH, and "", when it does
   not fit in "max" */
int   sys_get_cwd( int drv, char *buf, unsigned int max );
int   sys_truename( const char *path, char *out, int form );   /* 7160h CL */
int   sys_lfn( void );          /* 1 while the long-name calls answer */
int   sys_get_attr( const char *path, uint16_t *attr );
int   sys_set_attr( const char *path, uint16_t attr );

#endif
