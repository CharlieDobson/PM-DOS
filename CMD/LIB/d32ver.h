/*
 * D32VER.H - a native program's refusal of a PM-DOS older than it needs
 * (CMD\LIB\D32VER.C), one line in the program:
 *
 *     #define MOUNT_NEEDS_PMDOS PM_VERSION( 0, 73 )
 *     ...
 *     if ( !sys_pmneeds( MOUNT_NEEDS_PMDOS, "MOUNT" ) ) sys_exit( 1 );
 *
 * The constant is the oldest release the program runs on, kept in its
 * own source and raised when a revision of the program comes to need
 * what a later release brought.  On an older PM-DOS the program says
 * "MOUNT: Incorrect PM-DOS version." and ends.  A driver has the same
 * check as nds_pmneeds (INC\NDRV.H, DRV\NDPMVER.ASM).
 */
#ifndef D32VER_H
#define D32VER_H

#include "d32core.h"

/* a PM-DOS version as a number: the major times 256 plus the minor, as
   INC\NDRV.H's PM_VERSION makes it for a driver, so that a later release
   is a larger number.  PM_VERSION( 0, 73 ) is 0x0049. */
#define PM_VERSION( major, minor ) \
        ( (uint32_t)(major) * 256u + (uint32_t)(minor) )

/* 1 if this PM-DOS is at least "minimum"; if not, 0 after "<name>:
   Incorrect PM-DOS version." on standard error */
int   sys_pmneeds( uint32_t minimum, const char *name );

#endif
