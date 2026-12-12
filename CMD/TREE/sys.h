/*
 * SYS.H - every call TREE makes to the operating system.
 *
 * SYS_D32.C is the one implementation: PM-DOS, native, with the calls
 * the native programs share in CMD\LIB (the D32*.H below).  The
 * long-name calls (71xxh) are used when the kernel has them and the
 * classic ones when it answers 7100h - LFN=OFF in CONFIG.SYS - so the
 * tree is still drawn, in 8.3 names, on a system without long names.
 *
 * Errors are DOS error codes (D32CORE.H); 0 is success.  Drives are
 * 0-based (0 = A:).
 */
#ifndef SYS_H
#define SYS_H

#include "d32core.h"
#include "d32brk.h"
#include "d32dir.h"
#include "d32find.h"

#define H_OUT   1
#ifdef ERR_TO_OUT               /* a test build, for a shell with no 2> */
#define H_ERR   1
#else
#define H_ERR   2
#endif

#define PATH_MAX        260     /* the long-name API's own limit, NUL included */
#define LABEL_LEN       11      /* a volume label, as the directory holds it */

int   sys_init( void );
int   sys_break_hit( void );

int   sys_volume_label( int drv, char *label );     /* LABEL_LEN + 1 bytes */
int   sys_volume_serial( int drv, uint32_t *serial );
void  sys_upper( char *str, unsigned int len );  /* the country's capitals */

#endif
