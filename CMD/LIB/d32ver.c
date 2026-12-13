/*
 * D32VER.C - sys_pmneeds (D32VER.H): the PM-DOS a program runs on, asked
 * with 21h/3306h, against the oldest one it needs.
 *
 * 3306h, not 30h: 30h says 6.22 to whatever asks, or what SETVER names,
 * and 3306h says what PM-DOS is - BL the major, BH the minor (DOS\
 * INT21.INC, f33_ver) - with SETVER and COMPAT leaving it alone.  RMDOS
 * answers it the same way under Windows (RMINFO.INC, f33_true), so the
 * same question does for a 16-bit program; a native one never runs
 * there (its stub says "This application requires 32-bit DOS mode.").
 * D32PROG.C's sys_version asks F100h, which is the kernel's alone.
 *
 * An object of its own, so that a program that does not ask links none
 * of it, and no other program changes.
 */
#include "d32sys.h"
#include "d32ver.h"

int sys_pmneeds( uint32_t minimum, const char *name )
{
    static const char tail[] = ": Incorrect PM-DOS version.\r\n";
    REGS regs;
    uint32_t have;

    clear( &regs );
    call21( &regs, 0x3306 );
    have = ( regs.ebx & 0xFF ) * 256u + ( ( regs.ebx >> 8 ) & 0xFF );
    if ( have >= minimum ) {
        return 1;
    }
    sys_put( 2, name, str_len( name ) );
    sys_put( 2, tail, sizeof( tail ) - 1 );
    return 0;
}
