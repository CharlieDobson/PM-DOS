/*
 * SYS.H - host interface for CHKDSK/32.
 *
 * Every call CHKDSK makes to the operating system goes through the
 * functions below.  Three implementations exist:
 *
 *   SYS_D32.C   PM-DOS, native (the production build, CHKDSK.EXE)
 *   SYS_DPMI.C  DOS/32A extender on real-mode DOS (test build, CHKD32A.EXE)
 *   SYS_NT.C    Win32 console, operating on a disk image (host test build)
 *
 * SYS_D32.C has the calls the native programs share in CMD\LIB
 * (D32CORE.H, D32DIR.H, D32DISK.H): the command line, the end, memory,
 * a write to a handle, the current drive and directory, and the disk
 * tools' calls - the drive's kind, the DPB, the lock, the sectors, the
 * clean-shutdown bit, the clock, the country.
 *
 * Drive numbers are 0-based (0 = A:) throughout.
 */
#ifndef SYS_H
#define SYS_H

#include "d32core.h"
#include "d32dir.h"
#include "d32disk.h"

#define H_OUT   1               /* standard output */
#define H_ERR   2               /* standard error  */

/* sys_write_sec() kinds (INT 21h/7305h write flags) */
#define WR_UNKNOWN   0
#define WR_FAT       1
#define WR_DIR       2
#define WR_DATA      3

/* largest single sector transfer CHKDSK ever requests */
#define SYS_MAX_XFER 32768u

int   sys_init( void );                     /* 0 = ok */
int   sys_read_line( char *buf, int max );  /* echoes; -1 = end of input */

void  sys_mem_info( uint32_t *total, uint32_t *avail );

#endif
