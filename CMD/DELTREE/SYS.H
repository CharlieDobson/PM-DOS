/*
 * SYS.H - every call DELTREE makes to the operating system.
 *
 * SYS_D32.C is the one implementation: PM-DOS, native, with the calls
 * the native programs share in CMD\LIB (the D32*.H below).  The
 * long-name calls (71xxh) are used when the kernel has them and the
 * classic ones when it answers 7100h - LFN=OFF in CONFIG.SYS - so the
 * program still works, in 8.3 names, on a system without long names.
 *
 * Errors are DOS error codes (D32CORE.H); 0 is success.
 */
#ifndef SYS_H
#define SYS_H

#include "d32core.h"
#include "d32dir.h"
#include "d32path.h"
#include "d32find.h"

#define H_IN    0
#define H_OUT   1

#define ERR_CURDIR      16
#define ERR_SHARE       32
#define ERR_LOCK        33
#define ERR_FAIL        83      /* "Fail" was the answer to a disk error */

#define PATH_MAX        260     /* the long-name API's own limit, NUL included */

int   sys_init( void );
void  sys_key_flush( void );                /* drop what was typed ahead */
int   sys_read_key( void );                 /* no echo; -1 at end of input */

#endif
