/*
 * SYS.H - host interface for LABEL/32.
 *
 * Every call LABEL makes to the operating system goes through the
 * functions below.  Three implementations exist:
 *
 *   SYS_D32.C   PM-DOS, native (the production build, LABEL.EXE)
 *   SYS_DPMI.C  DOS/32A extender on real-mode DOS (test build, LABEL32A.EXE)
 *   SYS_NT.C    Win32 console, operating on a disk image (host test build)
 *
 * SYS_D32.C has the calls the native programs share in CMD\LIB
 * (D32CORE.H, D32DISK.H): the command line, the end, memory, a write to
 * a handle, the current drive, and the disk tools' calls - the drive's
 * kind (DRV_EXFAT is a local drive to LABEL, which labels exFAT too),
 * the DPB, the lock, the sectors, the clock.
 *
 * Drive numbers are 0-based (0 = A:) throughout.
 */
#ifndef SYS_H
#define SYS_H

#include "d32core.h"
#include "d32disk.h"

#define H_OUT   1               /* standard output */
#define H_ERR   2               /* standard error  */

/* sys_write_sec() kinds (INT 21h/7305h write flags) */
#define WR_UNKNOWN   0
#define WR_FAT       1
#define WR_DIR       2

/*
 * Disk errors.  sys_read_sec() and sys_write_sec() return 0 or a DOS
 * error code; on PM-DOS that is one of these extended error codes, the
 * INT 24h critical error codes plus 19.  MSG.C holds their text, and
 * any other code is told as a general failure.
 */
#define DE_FIRST    19
#define DE_WRPROT   19          /* Write protect error */
#define DE_NOTREADY 21          /* Not ready           */
#define DE_DATA     23          /* Data error          */
#define DE_MEDIA    26          /* Invalid media type  */
#define DE_WRFAULT  29          /* Write fault error   */
#define DE_GENERAL  31          /* General failure     */
#define DE_LAST     31

/* largest single sector transfer LABEL ever requests */
#define SYS_MAX_XFER 32768u

int   sys_init( void );                     /* 0 = ok */
int   sys_read_line( char *buf, int max );  /* echoes; -1 = end of input */
int   sys_read_key( void );                 /* one key, echoed; -1 = end */
int   sys_upcase( int ch );                 /* country upper case, ch >= 80h */

#endif
