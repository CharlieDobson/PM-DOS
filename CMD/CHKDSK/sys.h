/*
 * SYS.H - host interface for CHKDSK/32.
 *
 * Every call CHKDSK makes to the operating system goes through the
 * functions below, which SYS_D32.C implements for CHKDSK.EXE.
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

int   sys_init( void );                     /* 0 = ok */
int   sys_read_line( char *buf, int max );  /* echoes; -1 = end of input */

void  sys_mem_info( uint32_t *total, uint32_t *avail );

#endif
