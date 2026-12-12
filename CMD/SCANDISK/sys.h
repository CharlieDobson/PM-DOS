/*
 * SYS.H - every call SCANDISK makes to the operating system.
 *
 *   SYS_D32.C   PM-DOS, native (the production build, SCANDISK.EXE)
 *   SYS_NT.C    Win32 console, working on a disk image (the host test
 *               build, SCANDKNT.EXE - MKHOST.CMD makes it)
 *
 * The disk half is CHKDSK's, the screen half is EDIT's, PMD's and, for
 * the graphics screen, DOSSHELL's.  The host build has no screen: it
 * is the checks, the repairs, the Undo file and the log, driven line by
 * line (HOSTFE.C).
 *
 * The calls the native programs share are CMD\LIB's, declared in the
 * D32*.H below: the screen, the keyboard, the mouse and a graphics
 * screen are SYS_D32.C's only.  The files are SCANDISK's own, which
 * watch for a critical error on the way.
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
#include "d32disk.h"
#include "d32boot.h"

#define PATH_MAX        260

/* sys_write_sec() kinds (INT 21h/7305h write flags) */
#define WR_UNKNOWN      0
#define WR_FAT          1
#define WR_DIR          2
#define WR_DATA         3

/* the largest single sector transfer SCANDISK asks for */
#define SYS_MAX_XFER    32768u

/* the program (^C raises a flag that sys_break_take reads and lowers) */
int   sys_init( void );                     /* 0 = ok */
int   sys_break_take( void );
#ifdef HOSTBUILD
int   sys_read_line( char *buf, int max );  /* echoes; -1 = end of input */
#endif

/* drives (the boot drive is D32BOOT.H's, the kind of drive, the DPB,
   the lock and the sectors D32DISK.H's) */
int   sys_drive_fixed( int drv );               /* 1 = a FAT volume that is not a
                                                   diskette: what /ALL checks */
int   sys_drive_floppy( int drv );              /* 1 = there is such a diskette drive */

/* files: SCANDISK.INI, the log, the Undo file */
int   sys_open_read( const char *path, uint32_t *handle );
int   sys_open_rw( const char *path, uint32_t *handle );
int   sys_create( const char *path, uint32_t *handle );
int   sys_read( uint32_t handle, void *buf, unsigned int len, unsigned int *done );
int   sys_write( uint32_t handle, const void *buf, unsigned int len, unsigned int *done );
int   sys_close( uint32_t handle );
int   sys_file_size( uint32_t handle, uint32_t *size ); /* and back to the start */
int   sys_seek( uint32_t handle, uint32_t pos );
int   sys_seek_end( uint32_t handle );
int   sys_commit( uint32_t handle );        /* what was written is on the disk */
int   sys_exists( const char *path );

/* DOSINT.ASM: bytes to the video memory, and a port */
void     __cdecl vid_put( uint32_t selector, uint32_t offset, const void *src, uint32_t len );
void     __cdecl port_out( unsigned port, unsigned value );
unsigned __cdecl port_in( unsigned port );

#endif
