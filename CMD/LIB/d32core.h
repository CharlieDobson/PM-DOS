/*
 * D32CORE.H - the system calls every native C program makes, and the
 * DOS numbers the others use (CMD\LIB\D32CORE.C).
 *
 * The system-call layer the programs share is split by who calls what,
 * and each piece has a header of the same name; a program's SYS.H
 * includes the ones for the objects its link line names:
 *
 *   d32core.obj   the PSP and the command line, the environment, the
 *                 end, memory, a write to a handle, the current drive,
 *                 whether standard input is the keyboard
 *   d32brk.obj    the ^C handler (DOSINT.ASM's break_handler)
 *   d32dir.obj    drives, the current directory, attributes, names
 *   d32path.obj   making, removing and renaming directories and files
 *   d32file.obj   files by handle
 *   d32find.obj   searching a directory
 *   d32con.obj    the text screen, the keyboard, standard input and
 *                 output (21h/F0h)
 *   d32mouse.obj  the mouse (INT 33h, DOSINT.ASM's int33)
 *   d32vid.obj    a graphics screen, the first megabyte, the BIOS
 *   d32prog.obj   the command interpreter, the version, the time, the
 *                 drives as a shell sees them, how full a disk is
 *   d32exec.obj   another program
 *   d32self.obj   where the program itself is
 *   d32disk.obj   the disk tools': the drive's kind, its DPB, the lock,
 *                 sectors, the date for a directory entry, the country
 *   d32boot.obj   the drive the system started from
 *   d32ver.obj    the PM-DOS a program needs (D32VER.H, sys_pmneeds)
 *
 * Inside the layer, D32SYS.H: the register block and the helpers every
 * call is made with, for these objects and each program's SYS_D32.C.
 *
 * Errors are DOS error codes (2 = file not found, 3 = path not found,
 * 5 = access denied ...); 0 is success.  Drives are 0-based (0 = A:).
 */
#ifndef D32CORE_H
#define D32CORE_H

#include "types.h"

#define ATTR_READONLY   0x01
#define ATTR_HIDDEN     0x02
#define ATTR_SYSTEM     0x04
#define ATTR_VOLUME     0x08
#define ATTR_DIR        0x10
#define ATTR_ARCHIVE    0x20

#define ERR_NOFILE      2
#define ERR_NOPATH      3
#define ERR_NOHANDLES   4
#define ERR_ACCESS      5
#define ERR_NOMEM       8
#define ERR_BADDRIVE    15
#define ERR_NOMORE      18
#define ERR_DISKFULL    112

/* the PSP, and the command tail into "buf" ("max" bytes with the NUL),
   from CMDLINE when it is longer than the PSP holds: sys_init's first
   call; sys_cmdline answers "buf" from then on */
void  sys_psp_init( char *buf, unsigned int max );
const char *sys_cmdline( void );
const char *sys_getenv( const char *name );     /* NULL when it is not set */
void  sys_exit( int code );
int   sys_get_drive( void );                    /* the current drive */
void *sys_mem_alloc( unsigned int size );       /* NULL when there is no room */
void  sys_put( int handle, const char *buf, unsigned int len );    /* 40h, nothing asked back */
int   sys_stdin_is_console( void );             /* standard input is the keyboard */

#endif
