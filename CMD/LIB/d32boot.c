/*
 * D32BOOT.C - the drive the system started from (D32BOOT.H): an object
 * of its own, so that only the programs that ask - PMD, DEFRAG,
 * SCANDISK - carry it.
 */
#include "d32sys.h"
#include "d32boot.h"

/* 3305h; C: when the answer is no letter at all, so that a path built
   on it names a drive */
int sys_boot_drive( void )
{
    REGS regs;
    int drive;

    clear( &regs );
    call21( &regs, 0x3305 );
    drive = (int)(regs.edx & 0xFF) - 1;
    return drive >= 0 && drive < 26 ? drive : 2;
}
