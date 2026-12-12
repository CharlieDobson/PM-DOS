/*
 * D32PATH.C - making, removing and renaming directories and files, and
 * changing the current directory (D32PATH.H): one path each, by its
 * long name and then by the classic call.
 */
#include "d32sys.h"
#include "d32path.h"

/* one path in EDX, by its long name and then by the classic call */
static int path_call( const char *path, uint32_t lfn_func, uint32_t func )
{
    REGS regs;

    if ( lfn_ok ) {
        clear( &regs );
        regs.edx = (uint32_t)path;
        call21( &regs, lfn_func );
        if ( !lfn_missing( &regs ) ) {
            return result( &regs );
        }
    }
    clear( &regs );
    regs.edx = (uint32_t)path;
    call21( &regs, func );
    return result( &regs );
}

int sys_mkdir( const char *path )
{
    return path_call( path, 0x7139, 0x3900 );
}

int sys_rmdir( const char *path )
{
    return path_call( path, 0x713A, 0x3A00 );
}

int sys_delete( const char *path )
{
    return path_call( path, 0x7141, 0x4100 );   /* ESI = 0: no wildcards */
}

int sys_rename( const char *from, const char *to )
{
    REGS regs;

    if ( lfn_ok ) {
        clear( &regs );
        regs.edx = (uint32_t)from;
        regs.edi = (uint32_t)to;
        call21( &regs, 0x7156 );
        if ( !lfn_missing( &regs ) ) {
            return result( &regs );
        }
    }
    clear( &regs );
    regs.edx = (uint32_t)from;
    regs.edi = (uint32_t)to;
    call21( &regs, 0x5600 );
    return result( &regs );
}

int sys_chdir( const char *path )
{
    return path_call( path, 0x713B, 0x3B00 );
}

/* F1h AL=19h: a delete UNDELETE does not keep, for a file the program
   made itself and has no use for - an unfinished copy, the old .INI once
   the new one is whole - which PM-DOS would keep (UNDELETE=ON).  A
   kernel that has no such call says "invalid function", and the file
   gets the ordinary delete. */
int sys_delete_nokeep( const char *path )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)path;
    call21( &regs, 0xF119 );
    if ( !CF( regs ) || AX( regs ) != 0x0001 ) {
        return result( &regs );
    }
    return sys_delete( path );
}
