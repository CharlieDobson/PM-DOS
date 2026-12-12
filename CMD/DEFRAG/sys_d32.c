/*
 * SYS_D32.C - DEFRAG's system calls, PM-DOS native.  SCANDISK's, with
 * what a program that rearranges a drive needs more.
 *
 * The calls the native programs share are CMD\LIB's D32*.C: D32SYS.H
 * says how a native program calls the kernel; the screen, the keyboard
 * and the mouse (EDIT's and PMD's), the graphics screen (DOSSHELL's),
 * another program (4B00h), and the disk tools' calls - the lock, the
 * sectors, the DPB, the country (D32DISK.C) - are there.
 *
 * THE DISK is CHKDSK's half: sectors through 21h/7305h, which goes
 * round the kernel's cache and reports its own errors - no critical
 * error is raised for a sector that will not read.  Before the first
 * sector is written that way the kernel writes out everything it owed
 * the volume and turns the volume's clean-shutdown flag off; after each
 * write it drops what it had cached of the volume.  Two things it does
 * not drop are a drive's current directory, which it knows by cluster,
 * and files that are open - MAIN.C says what is done about those.
 *
 * ScanDisk is run, when a drive has errors, by D32PROG's 4B00h.  THE
 * MACHINE IS RESTARTED, for /B, by 21h/F1h AL=1Bh, which writes every
 * cache first.
 */
#include "d32sys.h"
#include "defrag.h"

void __cdecl crit_handler( void );

extern char break_hit, crit_hit;

static char     tail[300];

void __cdecl dos_entry( void )
{
    defrag_main();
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

/* a handle that is open and is not a device: redirected to a file */
int sys_handle_is_file( int handle )
{
    REGS regs;

    clear( &regs );
    regs.ebx = (uint32_t)handle;
    call21( &regs, 0x4400 );
    return !CF( regs ) && !(regs.edx & 0x80);
}

/* 21h/F1h AL=1Bh: every cache written, and the machine restarted.  It
   comes back only when something would not write. */
void sys_restart( void )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0xF11B );
}

/* ------------------------------------------------------------------ */
/* drives                                                              */
/* ------------------------------------------------------------------ */

/* the volume table's flags (PMDOS.INC, DRVF_*) */
#define DRVF_PRESENT    0x01
#define DRVF_FLOPPY     0x02
#define DRVF_CDROM      0x08
#define DRVF_IMAGE      0x10
#define DRVF_USB        0x80

/* a physical disk's flags (PMDOS.INC, DSKF_*) */
#define DSKF_REMOVABLE  0x02
#define DSKF_SOLID      0x04
#define DSKF_MEMORY     0x10

#define IMG_UNIT_BASE   0xC0            /* a mount's number in the table */
#define IMG_MAX         8               /* mounts there can be */

/* 21h/F1h AL=6: a letter's row of the volume table into rec, 16 bytes;
   -> the row's flags, 0 = no such row */
static int drive_row( int drv, uint8_t *rec )
{
    REGS regs;

    mem_set( rec, 0, 16 );
    clear( &regs );
    regs.edx = (uint32_t)drv;
    regs.edi = (uint32_t)rec;
    call21( &regs, 0xF106 );
    return CF( regs ) ? 0 : rec[2];
}

static int drive_flags( int drv )
{
    uint8_t rec[16];

    return drive_row( drv, rec );
}

/* What a drive is to DEFRAG: nothing it can optimize, a diskette drive,
   or anything else with a FAT volume in it.  PM-DOS reads a CD-ROM
   itself instead of through a redirector, so 4409h calls one local;
   F101h answers 12, 16 or 32 for a FAT volume and 0 for ISO9660 or UDF.
   A diskette drive is one whether or not there is a diskette in it. */
int sys_drive_usable( int drv )
{
    REGS regs;
    char in[4], out[130];
    int flags = drive_flags( drv );

    if ( !(flags & DRVF_PRESENT) || (flags & DRVF_CDROM) ) {
        return DK_NONE;
    }
    clear( &regs );
    regs.ebx = (uint32_t)drv + 1;
    call21( &regs, 0x4409 );
    if ( !CF( regs ) && (regs.edx & 0x9000) ) {
        return DK_NONE;                         /* SUBST, or a network drive */
    }
    in[0] = (char)('A' + drv);
    in[1] = ':';
    in[2] = '\\';
    in[3] = 0;
    out[0] = 0;
    clear( &regs );
    regs.esi = (uint32_t)in;
    regs.edi = (uint32_t)out;
    call21( &regs, 0x6000 );
    if ( !CF( regs ) && out[1] == ':' && ch_upper( out[0] ) != 'A' + drv ) {
        return DK_NONE;                         /* another drive under this letter */
    }
    if ( flags & DRVF_FLOPPY ) {
        return DK_FLOPPY;
    }
    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, 0xF101 );
    /* 0EFh is exFAT, which has no FAT for this program to rearrange */
    return !CF( regs ) && (regs.eax & 0xFF) != 0 && (regs.eax & 0xFF) != 0xEF ?
           DK_FIXED : DK_NONE;
}

/* 1 = the drive is an exFAT volume, which is why DK_NONE */
int sys_drive_exfat( int drv )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, 0xF101 );
    return !CF( regs ) && (regs.eax & 0xFF) == 0xEF;
}

/* 21h/F1h AL=0Ch: a BIOS drive number's DSKF_* flags.  The call fails
   for a RAM disk's unit and still sets DSKF_MEMORY, so the carry is not
   looked at: the record starts out as zeros. */
static int disk_flags( int bios )
{
    REGS regs;
    uint8_t rec[16];

    mem_set( rec, 0, sizeof( rec ) );
    clear( &regs );
    regs.edx = (uint32_t)bios;
    regs.edi = (uint32_t)rec;
    call21( &regs, 0xF10C );
    return rec[1];
}

/* What a drive's sectors are stored on.  A mounted image is a file, so
   the disk that counts is the one under the file, and that volume may
   be a mounted image too.  One mount per step, so the walk ends even if
   the table were to go round in a circle. */
int sys_drive_medium( int drv )
{
    REGS regs;
    uint8_t row[16], mount[100];
    int hops, flags, disk;

    flags = drive_row( drv, row );
    for ( hops = 0; (flags & DRVF_IMAGE) && hops < IMG_MAX; hops++ ) {
        clear( &regs );
        regs.ebx = (uint8_t)(row[0] - IMG_UNIT_BASE);
        regs.edi = (uint32_t)mount;
        call21( &regs, 0xF111 );
        if ( CF( regs ) ) {
            return MED_DISK;
        }
        flags = drive_row( mount[2], row );
    }
    if ( flags & DRVF_IMAGE ) {
        return MED_DISK;
    }
    if ( flags & DRVF_USB ) {
        return MED_USB;
    }
    if ( (flags & (DRVF_FLOPPY | DRVF_CDROM)) || row[0] < 0x80 ) {
        return MED_DISK;
    }
    disk = disk_flags( row[0] );
    if ( disk & DSKF_MEMORY ) {
        return MED_RAM;
    }
    if ( disk & DSKF_SOLID ) {
        return MED_SOLID;
    }
    return (disk & DSKF_REMOVABLE) ? MED_USB : MED_DISK;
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

/* 21h/F1h AL=1Dh, VLF_QUERY: whether the kernel keeps a clean-shutdown
   flag for the volume, and what it says */
int sys_vol_flags( int drv )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, F1( 0x1D, 0 ) );
    return CF( regs ) ? 0 : (int)(regs.eax & 0xFF);
}

/* ------------------------------------------------------------------ */
/* files                                                               */
/* ------------------------------------------------------------------ */

int sys_create( const char *path, uint32_t *handle )
{
    REGS regs;

    crit_hit = 0;
    clear( &regs );
    regs.ecx = 0;
    regs.edx = (uint32_t)path;
    call21( &regs, 0x3C00 );
    *handle = AX( regs );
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

int sys_exists( const char *path )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)path;
    call21( &regs, 0x4300 );
    return !CF( regs );
}
