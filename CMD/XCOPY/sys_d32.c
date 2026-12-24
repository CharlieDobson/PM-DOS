/*
 * SYS_D32.C - XCOPY's system calls, PM-DOS native: what only XCOPY has.
 * The calls the native programs share are CMD\LIB's D32*.C; D32SYS.H
 * says how a native program calls the kernel, and how the long-name
 * calls go first and the classic ones take over after a 7100h.
 */
#include "d32sys.h"
#include "sys.h"
#include "xcopy.h"

extern uint8_t break_hit;

static char     tail[300];

void __cdecl dos_entry( void )
{
    xcopy_main();
}

/* ------------------------------------------------------------------ */
/* the program, its command line and its environment                   */
/* ------------------------------------------------------------------ */

int sys_init( void )
{
    sys_psp_init( tail, sizeof( tail ) );

    /* does this DOS have the long-name calls?  Ask for the current
       directory the long way and see. */
    {
        char probe[PATH_MAX];
        sys_get_cwd( sys_get_drive(), probe, sizeof( probe ) );
    }
    return 0;
}

/* one byte of redirected input; -1 at the end */
static int read_byte( void )
{
    REGS regs;
    uint8_t ch;

    clear( &regs );
    regs.ebx = H_IN;
    regs.ecx = 1;
    regs.edx = (uint32_t)&ch;
    call21( &regs, 0x3F00 );
    if ( CF( regs ) || regs.eax == 0 ) {
        return -1;
    }
    return ch;
}

/* A keystroke for a question.  From the keyboard it is 08h - no echo,
   and ^C is noticed - with an extended key read whole and answered as
   0.  From a file (a batch file's "< ANSWERS") each byte is a key, the
   CR and the LF that end a line included, as MS-DOS 6.22's XCOPY reads
   a file: an answer on a line of its own leaves two keys that answer
   nothing, and the next question is asked again for each of the two
   (measured 2026-12-24, SH61 m622X6 Y1-Y6; AFTER-REVIEW item 61 SD36).
   Line ends were skipped until then. */
int sys_read_key( void )
{
    REGS regs;
    int key;

    if ( sys_stdin_is_console() ) {
        clear( &regs );
        call21( &regs, 0x0800 );
        key = (int)(regs.eax & 0xFF);
        if ( key == 0 ) {
            clear( &regs );
            call21( &regs, 0x0800 );
        }
        return key;
    }
    return read_byte();
}

int sys_break_hit( void )
{
    return break_hit != 0;
}

/* The ^C handler is not going back to the DOS call it interrupted.
   21h/F105h tells the kernel so - it has that call and the handler
   both marked as still running, and until they are let go the next
   DOS call (the 4Ch included) waits for them for ever.  CMD.EXE says
   the same thing on its way back to the prompt. */
void sys_break_abandon( void )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0xF105 );
}

/* ------------------------------------------------------------------ */
/* drives, directories and names                                       */
/* ------------------------------------------------------------------ */

/* CON, NUL, PRN...: a name that opens as a character device */
int sys_name_is_device( const char *path )
{
    uint32_t handle;
    int device;

    if ( sys_open_read( path, &handle ) != 0 ) {
        return 0;
    }
    device = sys_is_device( handle );
    sys_close( handle );
    return device;
}

/* Run from a batch file or a /C command, as MS-DOS 6.22's XCOPY sees
   it: the shell that ran it says so in its environment (CMD.EXE's
   bm_on, COMMAND.COM's in_batchvar).  6.22's XCOPY reads that shell's
   memory for it, which a native program cannot (measured 2026-12-24,
   SH61 m622TR1, m622TRK, m622OWKc; AFTER-REVIEW item 61 SQ26). */
int sys_in_batch( void )
{
    return sys_getenv( "PMDOS_BATCH" ) != NULL;
}

/* ------------------------------------------------------------------ */
/* the rest                                                            */
/* ------------------------------------------------------------------ */

int sys_get_verify( void )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0x5400 );
    return (int)(regs.eax & 0xFF);
}

void sys_set_verify( int on )
{
    REGS regs;

    clear( &regs );
    call21( &regs, on ? 0x2E01 : 0x2E00 );
}

void sys_date_format( int *order, char *sep )
{
    REGS regs;
    uint8_t info[64];

    mem_set( info, 0, sizeof( info ) );
    clear( &regs );
    regs.edx = (uint32_t)info;
    call21( &regs, 0x3800 );
    if ( CF( regs ) ) {
        *order = 0;
        *sep = '-';
        return;
    }
    *order = info[0] <= 2 ? info[0] : 0;
    *sep = info[0x0B] ? (char)info[0x0B] : '-';
}
