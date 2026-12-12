/*
 * D32PROG.H - the command interpreter, PM-DOS's version, the time, and
 * the drives as a shell sees them (CMD\LIB\D32PROG.C).  Another program
 * is D32EXEC.H's.
 */
#ifndef D32PROG_H
#define D32PROG_H

#include "d32core.h"
#include "d32exec.h"

void  sys_shell_path( char *buf, unsigned int max ); /* the command interpreter */
void  sys_version( int *major, int *minor );        /* PM-DOS's own */

typedef struct {
    int year, month, day, hour, minute, second;
} DATETIME;
void  sys_now( DATETIME *now );

/* the drives */
#define DK_NONE         0
#define DK_FLOPPY       1
#define DK_FIXED        2
#define DK_CDROM        3
#define DK_OTHER        4       /* a block driver's, an image file's, a network one */
int   sys_drive_kind( int drv );
int   sys_disk_space( int drv, uint32_t *free_kb, uint32_t *total_kb );

#endif
