/*
 * D32BRK.C - the ^C handler: 23h set to DOSINT.ASM's break_handler, in a
 * program whose DOSINT.ASM has one (D32BRK.H).
 */
#include "d32sys.h"
#include "d32brk.h"

void __cdecl break_handler( void );

void sys_break_install( void )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)break_handler;
    call21( &regs, 0x2523 );
}
