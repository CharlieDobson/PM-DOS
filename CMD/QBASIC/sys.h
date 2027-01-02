/*
 * SYS.H - every call QBASIC makes to the operating system.
 *
 * SYS_D32.C is the implementation that ships: PM-DOS, native, with the
 * calls the native programs share in CMD\LIB (the D32*.H below).  Files
 * go by their long names when the kernel has the long-name calls
 * (71xxh) and by the classic ones when it says 7100h (LFN=OFF).  The
 * screen, the cursor and the keyboard go through 21h/F0h, because a
 * program at ring 3 has no video memory, no BIOS data area and no BIOS
 * of its own; a graphics mode and its frame buffer through 21h/F1h
 * AL=1Fh; the first megabyte is read through AL=20h.
 *
 * SYS_NT.C is the same calls on Windows, for QBHOST.EXE (MKHOST.CMD):
 * the interpreter run from a console with the screen kept in memory.
 *
 * Errors are DOS error codes (D32CORE.H has the common ones); 0 is
 * success.  Drives are 0-based.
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
#include "d32vid.h"

#define ERR_FUNC        1
#define ERR_BADHANDLE   6
#define ERR_CURDIR      16
#define ERR_NOTSAME     17
#define ERR_WRPROT      19
#define ERR_NOTREADY    21
#define ERR_SHARE       32
#define ERR_EXISTS      80
#define ERR_FAIL24      83      /* 59h: the call was failed in INT 24h */
#define ERR_TOOLONG     206     /* a name or path longer than the room for it */

#ifdef PATH_MAX
#undef PATH_MAX                 /* the host build's C library has its own */
#endif
#define PATH_MAX        260

int          sys_init( void );
int          sys_crit_error( void );        /* after a failed call: 19 + INT 24h's code, or 0 */
int          sys_crit_since( void );        /* any since the last told: 19 + the code, or 0 */
const char  *sys_environment( void );       /* the block itself */
int          sys_fpu_present( void );
int          sys_exec( const char *program, const char *tail, const char *env ); /* DOS error; env NULL: QBasic's own */
const char  *sys_shell( void );             /* the command interpreter, for SHELL */

/* the screen: QBasic's cursor, in CGA's lines (on PM-DOS
   sys_cursor_lines is CMD\LIB\D32CON.C's, shared) */
void  sys_cursor_qb( int kind );            /* CUR_*: the editor's */
void  sys_cursor_lines( int first, int last );  /* CGA lines 0-7, scaled as a VGA does */
int   sys_text_mode( int mode, int lines );     /* 21h/F0h AL=0Ch: 0-3, 7 */

/* graphics: 21h/F1h AL=1Fh (D32VID.H), and the DAC read back */
int   sys_video_palette_get( int first, int count, uint8_t *entries );
void  __cdecl vid_put( uint32_t selector, uint32_t offset, const void *src, unsigned int len );
void  __cdecl vid_fill( uint32_t selector, uint32_t offset, uint32_t value, unsigned int len );
void  __cdecl port_out( uint32_t port, uint32_t value );
uint32_t   __cdecl port_in( uint32_t port );

/* INT 33h for a BASIC program's machine code (MOUSE.C): the registers
   as the 16-bit driver takes them, and the block ES:DX points at for the
   calls that have one (NULL: DX is a number, and comes back as one) */
typedef struct {
    uint16_t ax, bx, cx, dx, si, di;
} MREGS;
void  sys_mouse_call( MREGS *regs, void *block );

/* the time */
void     sys_date( int *year, int *month, int *day );
void     sys_time( int *hour, int *minute, int *second, int *hundredth );
int      sys_set_date( int year, int month, int day );
int      sys_set_time( int hour, int minute, int second );

/* files and directories */
#define OPEN_READ       0
#define OPEN_WRITE      1
#define OPEN_RW         2
int   sys_open( const char *path, int mode, uint32_t *handle );
int   sys_tell( uint32_t handle, uint32_t *pos );
int   sys_size_keep( uint32_t handle, uint32_t *size );  /* the position kept */
int   sys_input_ready( uint32_t handle );                /* 1: a byte is waiting */
#define TN_SAME     1           /* sys_truename's form for "is it the same file?": 7160h
                                   CL=1, the short path, one for every spelling of a
                                   file (CL=0 need not walk the path: Windows 98's
                                   does not), or 60h where 7160h is not there */
int   sys_disk_free( int drv, uint32_t *bytes );

#endif
