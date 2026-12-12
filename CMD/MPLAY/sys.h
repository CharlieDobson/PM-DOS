/*
 * SYS.H - every call MPLAY makes to the operating system.
 *
 * SYS_D32.C is the implementation that ships: PM-DOS, native.  The text
 * screen and the keyboard are 21h/F0h, the mouse is INT 33h, files are
 * the long-name calls with the classic ones behind them, and a graphics
 * screen is a mode set by the kernel (21h/F1h AL=1Fh), which hands back
 * a selector for the frame buffer.  The ROM's font is read out of the
 * first megabyte (21h/F1h AL=20h), because a program at ring 3 has no
 * BIOS to ask.
 *
 * SYS_NT.C is the same calls for MPHOST.EXE, the test program built on
 * Windows: files and memory are real there, and the screen, keyboard
 * and mouse do nothing.
 *
 * The calls the native programs share are CMD\LIB's, declared in the
 * D32*.H below; SYS_NT.C answers them too.
 *
 * Errors are DOS error codes (D32CORE.H); 0 is success.  Drives are
 * 0-based.
 */
#ifndef SYS_H
#define SYS_H

#include "d32core.h"
#include "d32dir.h"
#include "d32path.h"
#include "d32file.h"
#include "d32find.h"
#include "d32con.h"
#include "d32mouse.h"
#include "d32vid.h"
#include "d32prog.h"
#include "d32self.h"

#define ERR_WRPROTECT   19
#define ERR_NOTREADY    21
#define ERR_EXISTS      80

/* a path's room.  A fixed number on purpose: a structure that holds a
   path must be the same size in every file that sees it.  (Not called
   PATH_MAX: the C library PWHOST is built with has one of its own.) */
#define PATH_LEN        260

int          sys_init( void );
const char  *sys_program_dir( void );       /* where MPLAY.EXE is: "C:\DIR\" */
void         sys_break_install( void );     /* Ctrl+C is a key, not an end */
int          sys_stdout_is_console( void );
int          sys_crit_seen( void );         /* a critical error was failed since last asked */
uint32_t     sys_clock_ms( void );          /* milliseconds, counted while it is asked often */

/* how the country writes a date, a time and a number (21h/38h) */
typedef struct {
    int  date_order;            /* 0 month-day-year, 1 day-month-year, 2 year-month-day */
    char date_sep, time_sep;
    char thousands, decimal;
    int  clock24;
    int  codepage;              /* the screen's: 437, 850 ... (21h/6601h) */
} COUNTRY;
extern COUNTRY country;

/* the code page in use as the kernel turns long names with it (21h/F1h
   AL=2Ch): what 80h-FFh are, 128 UCS-2 words into "high".  -> the page,
   437, 850 ...; 0 when there is no such call (a kernel before it, or
   Windows), and then "high" is left alone */
int   sys_cp_table( uint16_t *high );

/* the 32-bit drivers DEVICE= loaded (21h/F1h AL=25h): the first whose
   table carries "flag" (NDRV.H's NDTF_*) -> its row, or -1; and a call
   to one -> 0, or the driver's error */
int   sys_driver_find( uint32_t flag );
int   sys_driver_call( int row, uint32_t fn, void *buf, uint32_t len, uint32_t *answer );

/* the PCI bus and the interrupt lines (21h/F1h AL=12h): "fn" is a BUS_*
   function; regs[0..5] are EAX, EBX, ECX, EDX, ESI, EDI going in and
   coming out.  -> 1 if the carry came back clear */
int   sys_bus( uint32_t fn, uint32_t *regs );

/* DOSINT.ASM: bytes to the frame buffer, and a port */
void     __cdecl vid_put( uint32_t selector, uint32_t offset, const void *src, uint32_t len );
void     __cdecl vid_fill( uint32_t selector, uint32_t offset, uint32_t value, uint32_t len );
void     __cdecl port_out( unsigned port, unsigned value );
unsigned __cdecl port_in( unsigned port );

#endif
