/*
 * SYS.H - every call XCOPY makes to the operating system.
 *
 * SYS_D32.C is the one implementation: PM-DOS, native, with the calls
 * the native programs share in CMD\LIB (the D32*.H below).  The
 * long-name calls (71xxh) are used when the kernel has them and the
 * classic ones when it answers 7100h - LFN=OFF in CONFIG.SYS - so the
 * program still copies, in 8.3 names, on a system without long names.
 *
 * Errors are DOS error codes (D32CORE.H; ERR_DISKFULL is a short write:
 * "Insufficient disk space"); 0 is success.  Drives are 0-based (0 = A:).
 */
#ifndef SYS_H
#define SYS_H

#include "d32core.h"
#include "d32brk.h"
#include "d32dir.h"
#include "d32path.h"
#include "d32file.h"
#include "d32find.h"

#define H_IN    0
#define H_OUT   1
#define H_ERR   2

#define ERR_SHARE       32
#define ERR_LOCK        33
#define ERR_EXISTS      80

#define PATH_MAX        260     /* the long-name API's own limit, NUL included */

int   sys_init( void );
int   sys_read_key( void );                 /* no echo; -1 at end of a file */
int   sys_break_hit( void );
void  sys_break_abandon( void );            /* from inside the handler */
int   sys_name_is_device( const char *path );   /* a character device by name */
int   sys_in_batch( void );                 /* run from a batch file or a /C command */

int   sys_get_verify( void );
void  sys_set_verify( int on );
void  sys_date_format( int *order, char *sep );     /* 0 MDY, 1 DMY, 2 YMD */

#endif
