/*
 * D32PATH.H - making, removing and renaming directories and files, and
 * changing the current directory: one path (or two) each, by its long
 * name first (CMD\LIB\D32PATH.C).
 */
#ifndef D32PATH_H
#define D32PATH_H

#include "d32core.h"

int   sys_mkdir( const char *path );
int   sys_rmdir( const char *path );
int   sys_delete( const char *path );
int   sys_delete_nokeep( const char *path );    /* and not kept for UNDELETE */
int   sys_rename( const char *from, const char *to );
int   sys_chdir( const char *path );

#endif
