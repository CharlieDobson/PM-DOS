/*
 * SYS_D32.C - SCANDISK's system calls, PM-DOS native.
 *
 * The calls the native programs share are CMD\LIB's D32*.C: D32SYS.H
 * says how a native program calls the kernel; the screen, the keyboard
 * and the mouse (EDIT's and PMD's), the graphics screen (DOSSHELL's),
 * and the disk tools' calls - the drive's kind, the lock, the sectors,
 * the DPB, the clean-shutdown bit, the clock and the country
 * (D32DISK.C) - are there.
 *
 * THE DISK is CHKDSK's half: sectors through 21h/7305h, which goes
 * round the kernel's cache and reports its own errors - no critical
 * error is raised for a sector that will not read, which is what lets
 * a surface scan meet one and carry on.  The kernel drops what it had
 * cached of a volume when sectors are written this way, and turns the
 * volume's clean-shutdown flag off; 21h/F1h AL=1Dh says when the check
 * has found the volume sound again.
 *
 * FILES are SCANDISK.INI, the log and the Undo file, by their short
 * names.  A commit is 68h and then 0Dh: the Undo file's record has to
 * be on its diskette, not in the cache, before the sector it describes
 * is written.
 */
#include "d32sys.h"
#include "scandisk.h"

void __cdecl crit_handler( void );

extern char break_hit, crit_hit;

static char     tail[300];

void __cdecl dos_entry( void )
{
    scandisk_main();
}

/* ------------------------------------------------------------------ */
/* the program                                                         */
/* ------------------------------------------------------------------ */

int sys_init( void )
{
    REGS regs;

    sys_psp_init( tail, sizeof( tail ) );

    /* a drive that will not answer is failed, not asked about */
    clear( &regs );
    regs.edx = (uint32_t)crit_handler;
    call21( &regs, 0x2524 );
    return 0;
}

int sys_break_take( void )
{
    int hit = break_hit;

    break_hit = 0;
    return hit;
}

/* ------------------------------------------------------------------ */
/* drives                                                              */
/* ------------------------------------------------------------------ */

/* the volume table's flags (PMDOS.INC, DRVF_*) */
#define DRVF_PRESENT    0x01
#define DRVF_FLOPPY     0x02
#define DRVF_CDROM      0x08
#define DRVF_IMAGE      0x10

/* 21h/F1h AL=6: a letter's row of the volume table; 0 = no such row */
static int drive_flags( int drv )
{
    REGS regs;
    uint8_t rec[16];

    mem_set( rec, 0, sizeof( rec ) );
    clear( &regs );
    regs.edx = (uint32_t)drv;
    regs.edi = (uint32_t)rec;
    call21( &regs, 0xF106 );
    return CF( regs ) ? 0 : rec[2];
}

/* what /ALL checks: a FAT volume on a hard disk - not a diskette, a
   CD-ROM or a file mounted as a drive */
int sys_drive_fixed( int drv )
{
    REGS regs;
    int flags = drive_flags( drv );

    if ( !(flags & DRVF_PRESENT) || (flags & (DRVF_FLOPPY | DRVF_CDROM | DRVF_IMAGE)) ) {
        return 0;
    }
    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, 0xF101 );
    return !CF( regs ) && (regs.eax & 0xFF) != 0 && (regs.eax & 0xFF) != 0xEF;
}

int sys_drive_floppy( int drv )
{
    int flags = drive_flags( drv );

    return (flags & DRVF_PRESENT) && (flags & DRVF_FLOPPY);
}

/* ------------------------------------------------------------------ */
/* files                                                               */
/* ------------------------------------------------------------------ */

static int open_as( const char *path, uint32_t func, uint32_t *handle )
{
    REGS regs;

    crit_hit = 0;
    clear( &regs );
    regs.ecx = 0;
    regs.edx = (uint32_t)path;
    call21( &regs, func );
    *handle = AX( regs );
    return result( &regs );
}

int sys_open_read( const char *path, uint32_t *handle )
{
    return open_as( path, 0x3D00, handle );
}

int sys_open_rw( const char *path, uint32_t *handle )
{
    return open_as( path, 0x3D02, handle );
}

int sys_create( const char *path, uint32_t *handle )
{
    return open_as( path, 0x3C00, handle );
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
    return regs.eax < len ? 112 : 0;            /* the disk is full */
}

int sys_close( uint32_t handle )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    call21( &regs, 0x3E00 );
    return result( &regs );
}

/* 42h, the native form: the offset in ECX and the new position in EAX,
   32 bits each - not DOS's CX:DX and DX:AX */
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

/* the file's own buffers and entry, then everything the cache holds */
int sys_commit( uint32_t handle )
{
    REGS regs;
    int rc;

    crit_hit = 0;
    clear( &regs );
    regs.ebx = handle;
    call21( &regs, 0x6800 );
    rc = result( &regs );
    clear( &regs );
    call21( &regs, 0x0D00 );
    return rc ? rc : crit_hit ? 29 : 0;
}

int sys_exists( const char *path )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)path;
    call21( &regs, 0x4300 );
    return !CF( regs );
}
