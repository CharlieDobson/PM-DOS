/*
 * D32EXEC.C - another program, in a slot of its own; this one waits
 * (D32EXEC.H).
 */
#include "d32sys.h"
#include "d32exec.h"

/* 4B00h: EDX -> the program, EBX -> two pointers, the environment the
   child is given a copy of and its command tail in DOS's form - a
   length, the text, a carriage return.  4Dh has its exit code. */
int sys_exec( const char *prog, const char *args, int *error )
{
    static uint8_t  tail_buf[132];
    static uint32_t parm[2];
    REGS regs;
    unsigned int len = str_len( args );

    if ( len > 126 ) {
        len = 126;
    }
    tail_buf[0] = (uint8_t)len;
    mem_cpy( tail_buf + 1, args, len );
    tail_buf[1 + len] = 0x0D;
    parm[0] = *(uint32_t *)(psp + 0x2C);
    parm[1] = (uint32_t)tail_buf;
    clear( &regs );
    regs.edx = (uint32_t)prog;
    regs.ebx = (uint32_t)parm;
    call21( &regs, 0x4B00 );
    if ( CF( regs ) ) {
        *error = (int)AX( regs );
        return -1;
    }
    *error = 0;
    clear( &regs );
    call21( &regs, 0x4D00 );
    return (int)(regs.eax & 0xFF);
}
