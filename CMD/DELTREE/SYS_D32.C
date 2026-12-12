/*
 * SYS_D32.C - DELTREE's system calls, PM-DOS native: what only DELTREE
 * has.  The calls the native programs share are CMD\LIB's D32*.C;
 * D32SYS.H says how a native program calls the kernel, and how the
 * long-name calls go first and the classic ones take over after a
 * 7100h.
 *
 * THE DELETE IS THE ORDINARY ONE.  XCOPY and MOVE delete through F1h
 * AL=19h, which keeps nothing, because what they delete has just been
 * copied somewhere else.  What DELTREE deletes has not, so it goes the
 * way DEL's does: with UNDELETE=ON the kernel keeps it, and UNDELETE /S
 * brings a whole tree back, directories and all.
 */
#include "d32sys.h"
#include "sys.h"

void deltree_main( void );

#define TAIL_LEN    300

void __cdecl dos_entry( void )
{
    deltree_main();
}

/* ------------------------------------------------------------------ */
/* the program, its command line and its environment                   */
/* ------------------------------------------------------------------ */

int sys_init( void )
{
    REGS regs;
    char *tail = (char *)sys_mem_alloc( TAIL_LEN );     /* from 48h, as MAIN.C's buffers */

    if ( tail == NULL ) {
        return 1;
    }
    sys_psp_init( tail, TAIL_LEN );

    /* does this DOS have the long-name calls?  Ask for the current
       directory the long way and see. */
    {
        char probe[PATH_MAX];

        clear( &regs );
        regs.esi = (uint32_t)probe;
        call21( &regs, 0x7147 );
        lfn_missing( &regs );
    }
    return 0;
}

/* Keys typed before the question was on the screen are not answers to
   it.  Only the keyboard is emptied: a file of answers is read as it
   stands, one answer after another. */
void sys_key_flush( void )
{
    REGS regs;

    if ( !sys_stdin_is_console() ) {
        return;
    }
    for ( ;; ) {
        clear( &regs );
        call21( &regs, 0x0B00 );
        if ( (regs.eax & 0xFF) == 0 ) {
            break;
        }
        clear( &regs );
        call21( &regs, 0x0700 );
    }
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
   and ^C ends the program through the kernel's INT 23h - with an
   extended key read whole and answered as 0.  From a file it is the
   next byte, Enter included. */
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
