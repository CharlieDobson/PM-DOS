/*
 * SYS.H - every call EDIT makes to the operating system.
 *
 * SYS_D32.C is the one implementation: PM-DOS, native, with the calls
 * the native programs share in CMD\LIB (the D32*.H below).  Files go by
 * their long names when the kernel has the long-name calls (71xxh) and
 * by the classic ones when it says 7100h (LFN=OFF).  The screen, the
 * cursor and the keyboard go through 21h/F0h, because a program at
 * ring 3 has no video memory, no BIOS data area and no BIOS of its own.
 *
 * Errors are DOS error codes (D32CORE.H); 0 is success.  Drives are
 * 0-based.
 */
#ifndef SYS_H
#define SYS_H

#include "d32core.h"
#include "d32brk.h"
#include "d32dir.h"
#include "d32path.h"
#include "d32file.h"
#include "d32find.h"
#include "d32con.h"
#include "d32mouse.h"

#define ERR_TOOLONG     206     /* a name or path longer than the room for it */

#define PATH_MAX        260

int          sys_init( void );
void         sys_upper_table( uint8_t *table );    /* 256 bytes: the capitals */

#endif
