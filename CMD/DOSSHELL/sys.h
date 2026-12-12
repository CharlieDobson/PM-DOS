/*
 * SYS.H - every call DOSSHELL makes to the operating system.
 *
 * SYS_D32.C is the one implementation: PM-DOS, native, with the calls
 * the native programs share in CMD\LIB (the D32*.H below) - the text
 * screen, the keyboard and files, through 21h/F0h and the long-name
 * calls with the classic ones behind them, and what a shell needs:
 * running a program, the drives there are, and a graphics screen - a
 * mode set by the kernel (21h/F1h AL=1Fh), which hands back a selector
 * for the frame buffer, and the ROM's fonts read out of the first
 * megabyte (21h/F1h AL=20h), because a program at ring 3 has no BIOS to
 * ask.  The mouse is INT 33h.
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

#define PATH_MAX        260

int   sys_init( void );
const char *sys_program_dir( void );        /* where DOSSHELL.EXE is: "C:\DIR\" */
int   sys_crit_seen( void );                /* a critical error was failed since last asked */

/* how the country writes a date and a time (21h/38h) */
typedef struct {
    int  date_order;            /* 0 month-day-year, 1 day-month-year, 2 year-month-day */
    char date_sep, time_sep;
    int  clock24;
} COUNTRY;
extern COUNTRY country;

int   sys_volume_label( int drv, char *label );     /* 12 bytes; "" for none */

/* DOSINT.ASM: bytes to the frame buffer, and a port */
void     __cdecl vid_put( uint32_t selector, uint32_t offset, const void *src, uint32_t len );
void     __cdecl vid_fill( uint32_t selector, uint32_t offset, uint32_t value, uint32_t len );
void     __cdecl port_out( unsigned port, unsigned value );

#endif
