/*
 * SYS.H - every call DEFRAG makes to the operating system.
 *
 *   SYS_D32.C   PM-DOS, native (the production build, DEFRAG.EXE)
 *   SYS_NT.C    Win32 console, working on a disk image (the host test
 *               build, DEFRAGNT.EXE - MKHOST.CMD makes it)
 *
 * SCANDISK's, with what a program that rearranges a drive needs more:
 * the current directory moved out of the way, another program run, the
 * machine restarted.  The host build has no screen: it is the reading
 * of a drive and the moving of its clusters, said in lines (HOSTFE.C).
 *
 * The calls the native programs share are CMD\LIB's, declared in the
 * D32*.H below: the screen, the keyboard, the mouse and a graphics
 * screen are SYS_D32.C's only.
 *
 * Errors are DOS error codes (D32CORE.H); 0 is success.  Drives are
 * 0-based.
 */
#ifndef SYS_H
#define SYS_H

#include "d32core.h"
#include "d32brk.h"
#include "d32dir.h"
#include "d32con.h"
#include "d32mouse.h"
#include "d32vid.h"
#include "d32exec.h"
#include "d32disk.h"
#include "d32boot.h"

#define PATH_MAX        260

/* sys_drive_usable() results */
#define DK_NONE         0       /* no such drive, or not one to optimize:
                                   a CD-ROM, a network drive, SUBST */
#define DK_FLOPPY       1
#define DK_FIXED        2       /* a hard disk, or a file mounted as one */

/* sys_drive_medium() results */
#define MED_DISK        0       /* a diskette, or a hard disk not known to be
                                   anything but one that spins */
#define MED_SOLID       1       /* a solid-state disk */
#define MED_USB         2       /* a USB disk, nearly always flash */
#define MED_RAM         3       /* a RAM disk */

/* sys_write_sec() kinds (INT 21h/7305h write flags) */
#define WR_UNKNOWN      0
#define WR_FAT          1
#define WR_DIR          2
#define WR_DATA         3

/* the largest single sector transfer DEFRAG asks for */
#define SYS_MAX_XFER    32768u

/* sys_vol_flags(): 21h/F1h AL=1Dh's bits */
#define VLS_KEPT        0x01    /* the volume has a clean-shutdown flag */
#define VLS_DIRTY       0x02    /* ...and it is off */

/* the program (^C raises a flag that sys_break_take reads and lowers) */
int   sys_init( void );                     /* 0 = ok */
int   sys_break_take( void );
int   sys_handle_is_file( int handle );     /* 1 = open, and not a device */
void  sys_restart( void );                  /* comes back only if it could not */

/* drives (the boot drive is D32BOOT.H's, the DPB, the lock and the
   sectors D32DISK.H's) */
int   sys_drive_usable( int drv );              /* DK_NONE, DK_FLOPPY or DK_FIXED */
int   sys_drive_exfat( int drv );               /* 1 = exFAT, so DK_NONE */
int   sys_drive_medium( int drv );              /* MED_* */
int   sys_chdir( int drv, const char *dir );        /* "" = the root */
int   sys_vol_flags( int drv );                 /* VLS_* */

/* files: the test log, a picture of the screen */
int   sys_create( const char *path, uint32_t *handle );
int   sys_write( uint32_t handle, const void *buf, unsigned int len, unsigned int *done );
int   sys_close( uint32_t handle );
int   sys_exists( const char *path );

/* DOSINT.ASM: bytes to the video memory, and a port */
void     __cdecl vid_put( uint32_t selector, uint32_t offset, const void *src, uint32_t len );
void     __cdecl port_out( unsigned port, unsigned value );
unsigned __cdecl port_in( unsigned port );

#endif
