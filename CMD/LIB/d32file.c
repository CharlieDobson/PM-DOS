/*
 * D32FILE.C - files by handle (D32FILE.H).  A name is opened by its long
 * name first (716Ch: the mode in BX, what to do in DX), then by the
 * classic 3Ch or 3Dh.  open_ext and open_classic are D32SYS.H's, for a
 * program's own opens with other modes.
 */
#include "d32sys.h"
#include "d32file.h"

int open_ext( const char *path, uint32_t mode, uint32_t action, uint32_t *handle )
{
    REGS regs;

    clear( &regs );
    regs.ebx = mode;
    regs.ecx = 0;
    regs.edx = action;
    regs.esi = (uint32_t)path;
    call21( &regs, 0x716C );
    if ( lfn_missing( &regs ) ) {
        return -1;
    }
    if ( CF( regs ) ) {
        return result( &regs );
    }
    *handle = AX( regs );
    return 0;
}

int open_classic( const char *path, uint32_t func, uint32_t *handle )
{
    REGS regs;

    clear( &regs );
    regs.ecx = 0;
    regs.edx = (uint32_t)path;
    call21( &regs, func );
    *handle = AX( regs );
    return result( &regs );
}

int sys_open_read( const char *path, uint32_t *handle )
{
    int rc;

    if ( lfn_ok ) {
        rc = open_ext( path, 0x0000, 0x0001, handle );
        if ( rc >= 0 ) {
            return rc;
        }
    }
    return open_classic( path, 0x3D00, handle );
}

int sys_open_write( const char *path, uint32_t *handle )
{
    return open_classic( path, 0x3D01, handle );    /* PRN, LPT1, COM1... */
}

/* made, or emptied; read and write, as 3Ch has always opened it */
int sys_create( const char *path, uint32_t *handle )
{
    int rc;

    if ( lfn_ok ) {
        rc = open_ext( path, 0x0002, 0x0012, handle );
        if ( rc >= 0 ) {
            return rc;
        }
    }
    return open_classic( path, 0x3C00, handle );
}

int sys_read( uint32_t handle, void *buf, unsigned int len, unsigned int *done )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    regs.ecx = len;
    regs.edx = (uint32_t)buf;
    call21( &regs, 0x3F00 );
    *done = CF( regs ) ? 0 : regs.eax;
    return result( &regs );
}

int sys_write( uint32_t handle, const void *buf, unsigned int len, unsigned int *done )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    regs.ecx = len;
    regs.edx = (uint32_t)buf;
    call21( &regs, 0x4000 );
    if ( CF( regs ) ) {
        *done = 0;
        return result( &regs );
    }
    *done = regs.eax;
    return regs.eax < len ? ERR_DISKFULL : 0;   /* the disk is full */
}

int sys_close( uint32_t handle )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    call21( &regs, 0x3E00 );
    return result( &regs );
}

int sys_seek( uint32_t handle, uint32_t pos )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    regs.ecx = pos;
    call21( &regs, 0x4200 );
    return result( &regs );
}

int sys_seek_end( uint32_t handle )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    regs.ecx = 0;
    call21( &regs, 0x4202 );
    return result( &regs );
}

/* 42h, the native form: the offset in ECX and the new position in EAX,
   32 bits each - NOT DOS's CX:DX and DX:AX.  Read as DOS's, every file
   past 64K came back its size modulo 64K, and the loader sized its
   pools by that and made thousands of tiny ones. */
int sys_file_size( uint32_t handle, uint32_t *size )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    regs.ecx = 0;
    call21( &regs, 0x4202 );                /* to the end: the size */
    if ( CF( regs ) ) {
        return result( &regs );
    }
    *size = regs.eax;
    clear( &regs );
    regs.ebx = handle;
    call21( &regs, 0x4200 );                /* and back to the start */
    return result( &regs );
}

int sys_rewind( uint32_t handle )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    call21( &regs, 0x4200 );
    return result( &regs );
}

int sys_get_ftime( uint32_t handle, uint16_t *time, uint16_t *date )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    call21( &regs, 0x5700 );
    *time = (uint16_t)regs.ecx;
    *date = (uint16_t)regs.edx;
    return result( &regs );
}

int sys_set_ftime( uint32_t handle, uint16_t time, uint16_t date )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    regs.ecx = time;
    regs.edx = date;
    call21( &regs, 0x5701 );
    return result( &regs );
}

int sys_is_device( uint32_t handle )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    call21( &regs, 0x4400 );
    return !CF( regs ) && (regs.edx & 0x80) != 0;
}
