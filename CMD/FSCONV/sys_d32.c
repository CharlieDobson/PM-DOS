/*
 * SYS_D32.C - PM-DOS host (the production FSCONV.EXE).
 *
 * No DOS extender and no C library: DOSINT.ASM holds the entry point,
 * the INT 21h thunk and the ^C handler; this file and CMD\LIB's D32*.C
 * are every system call FSCONV makes.  D32SYS.H has the native ABI.
 *
 * Functions used here: 0Ah 3B00h 4400h 4406h 713Bh, and PM-DOS's own
 * 21h/F1h AL=01h (the FAT width), 02h (mount the drive again), 06h
 * (the letter's disk and partition), 0Ch (the disk's CHS reach), 0Dh
 * and 0Eh (a sector of the disk itself, for the partition table) and
 * 1Dh (the clean-shutdown flag).  The sectors of the drive go through
 * D32DISK.C (7305h), which goes round the kernel's caches and answers
 * an extended error with no INT 24h; so do the files open on the drive
 * and the images mounted from it (F1h AL=2Eh and 11h).
 */
#include "d32sys.h"
#include "fsconv.h"

extern char break_hit;          /* DOSINT.ASM */
extern char in_prompt;

static char tail[260];

void __cdecl dos_entry( void )
{
    fsconv_main();
}

/* DOSINT.ASM's handler calls this for ^C at the question */
void __cdecl break_exit( void )
{
    in_prompt = 0;
    finish( EX_NOTHING );
}

int sys_init( void )
{
    sys_psp_init( tail, sizeof( tail ) );
    sys_break_install();
    return 0;
}

void sys_prompt( int on )
{
    in_prompt = (char)(on != 0);
}

int sys_break_take( void )
{
    int seen = break_hit != 0;

    break_hit = 0;
    return seen;
}

/* what handle h is, from 4400h: a file, the console, another device */
#define IS_FILE     0
#define IS_CONSOLE  1
#define IS_DEVICE   2

static int handle_kind( uint32_t handle, uint32_t *info )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    call21( &regs, 0x4400 );
    if ( info != NULL ) {
        *info = CF( regs ) ? 0xFFFFFFFFul : regs.edx;
    }
    if ( CF( regs ) || !(regs.edx & 0x80) ) {
        return IS_FILE;
    }
    return (regs.edx & 0x03) ? IS_CONSOLE : IS_DEVICE;
}

/* A file's drive, from 4400h's low six bits (0.73 and later); -1 for a
   device, or a handle that is not open */
int sys_handle_drive( int handle )
{
    uint32_t info;

    if ( handle_kind( (uint32_t)handle, &info ) != IS_FILE || info == 0xFFFFFFFFul ) {
        return -1;
    }
    return (int)(info & 0x3F);
}

/* 4406h: a file read to its end has nothing left for 0Ah */
static int input_at_end( void )
{
    REGS regs;

    clear( &regs );
    regs.ebx = 0;
    call21( &regs, 0x4406 );
    return !CF( regs ) && (regs.eax & 0xFF) == 0;
}

/*
 * A line read by DOS with 0Ah, room characters at most and the CR, into
 * buf (room + 1 bytes); its length.  DOS echoes it.  -1 at the end of a
 * redirected file, and for an empty line from a device that is not the
 * console (NUL gives nothing but those), so that no question is asked
 * for ever.  LABEL's way.
 */
int sys_read_line( char *buf, int room )
{
    REGS regs;
    uint8_t kb[258];
    int len, kind;

    if ( room > 254 ) {
        room = 254;
    }
    kind = handle_kind( 0, NULL );
    if ( kind == IS_FILE && input_at_end() ) {
        buf[0] = 0;
        return -1;
    }
    kb[0] = (uint8_t)(room + 1);
    kb[1] = 0;
    clear( &regs );
    regs.edx = (uint32_t)kb;
    call21( &regs, 0x0A00 );
    len = kb[1];
    if ( len > room ) {
        len = room;
    }
    mem_cpy( buf, kb + 2, (unsigned int)len );
    buf[len] = 0;
    if ( len == 0 && (kind == IS_DEVICE || (kind == IS_FILE && input_at_end())) ) {
        return -1;
    }
    return len;
}

int sys_out_is_device( void )
{
    return handle_kind( 1, NULL ) != IS_FILE;
}

/* ------------------------------------------------------------------ */
/* drives                                                              */
/* ------------------------------------------------------------------ */

int sys_fs_width( int drv )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, F1( 0x01, 0 ) );
    return CF( regs ) ? 0 : (int)(regs.eax & 0xFF);
}

/* 21h/F1h AL=02h: everything the kernel holds of the drive is dropped,
   unwritten, and the boot sector read again.  The drive's current
   directory comes back at the root. */
int sys_remount( int drv )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, F1( 0x02, 0 ) );
    return CF( regs ) ? -1 : 0;
}

int sys_drive_rec( int drv, DRVREC *rec )
{
    REGS regs;
    uint8_t raw[16];

    mem_set( raw, 0, sizeof( raw ) );
    clear( &regs );
    regs.edx = (uint32_t)drv;
    regs.edi = (uint32_t)raw;
    call21( &regs, F1( 0x06, 0 ) );
    if ( CF( regs ) ) {
        return -1;
    }
    rec->bios = raw[0];
    rec->type = raw[1];
    rec->flags = raw[2];
    rec->pidx = raw[3];
    rec->start = RD32( raw + 4 );
    rec->secs = RD32( raw + 8 );
    return 0;
}

int sys_vol_flags( int drv )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, F1( 0x1D, 0 ) );
    return CF( regs ) ? 0 : (int)(regs.eax & 0xFF);
}

/* 3Bh: "dir" is what 47h gave - no drive, no leading backslash - and ""
   is the root */
int sys_chdir( int drv, const char *dir )
{
    REGS regs;
    char path[PATH_MAX + 4];

    sfmt( path, sizeof( path ), "%c:\\%s", 'A' + drv, dir );
    clear( &regs );
    regs.edx = (uint32_t)path;
    regs.flags = 1;
    call21( &regs, 0x713B );                    /* long path (DOS 7) */
    if ( CF( regs ) ) {
        clear( &regs );
        regs.edx = (uint32_t)path;
        call21( &regs, 0x3B00 );
    }
    return result( &regs );
}

/* 21h/F1h AL=0Ch: DSK_CHS, as far as CHS reaches */
uint32_t sys_disk_chs( int bios )
{
    REGS regs;
    uint8_t dsk[16];

    mem_set( dsk, 0, sizeof( dsk ) );
    clear( &regs );
    regs.edx = (uint32_t)bios;
    regs.edi = (uint32_t)dsk;
    call21( &regs, F1( 0x0C, 0 ) );
    return CF( regs ) ? 0 : RD32( dsk + 12 );
}

static int abs_io( int bios, uint32_t lba, void *buf, uint32_t func )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)bios;
    regs.ebx = lba;
    regs.ecx = 1;
    regs.edi = (uint32_t)buf;
    call21( &regs, F1( func, 0 ) );
    return CF( regs ) ? -1 : 0;
}

int sys_abs_read( int bios, uint32_t lba, void *buf )
{
    return abs_io( bios, lba, buf, 0x0D );
}

int sys_abs_write( int bios, uint32_t lba, const void *buf )
{
    return abs_io( bios, lba, (void *)buf, 0x0E );
}
