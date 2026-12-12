/*
 * D32PROG.C - what a shell asks (D32PROG.H); another program is
 * D32EXEC.C's:
 *
 *   F1h/03h       where the command interpreter is, to hand a line to
 *   F1h/00h       PM-DOS's own version
 *   2Ah, 2Ch      the date and the time
 *   F1h/06h       the volume table: which letters there are, and what
 *                 kind of drive each one is
 *   7303h, 36h    how full a disk is
 */
#include "d32sys.h"
#include "d32prog.h"

/* F1h/03h: the interpreter the kernel started, which is the one that
   reads PATH and runs batch files */
void sys_shell_path( char *buf, unsigned int max )
{
    static char name[96];
    REGS regs;

    name[0] = 0;
    clear( &regs );
    regs.edx = (uint32_t)name;
    call21( &regs, 0xF103 );
    if ( CF( regs ) || name[0] == 0 ) {
        str_cpy( name, "CMD.EXE" );
    }
    str_cpyn( buf, name, max );
}

/* F1h/00h: the kernel's version, which 30h cannot say - it answers as
   DOS 5 does, for the programs that ask */
void sys_version( int *major, int *minor )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0xF100 );
    *major = (int)((regs.ebx >> 8) & 0xFF);
    *minor = (int)(regs.ebx & 0xFF);
}

/* 2Ah and 2Ch */
void sys_now( DATETIME *now )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0x2A00 );
    now->year = (int)(regs.ecx & 0xFFFF);
    now->month = (int)((regs.edx >> 8) & 0xFF);
    now->day = (int)(regs.edx & 0xFF);
    clear( &regs );
    call21( &regs, 0x2C00 );
    now->hour = (int)((regs.ecx >> 8) & 0xFF);
    now->minute = (int)(regs.ecx & 0xFF);
    now->second = (int)((regs.edx >> 8) & 0xFF);
}

static void to_kb( uint32_t cluster_bytes, uint32_t free_clusters, uint32_t total_clusters,
                   uint32_t *free_kb, uint32_t *total_kb )
{
    if ( cluster_bytes >= 1024 ) {
        *free_kb = free_clusters * (cluster_bytes / 1024);
        *total_kb = total_clusters * (cluster_bytes / 1024);
    } else {
        *free_kb = free_clusters / (1024 / cluster_bytes);
        *total_kb = total_clusters / (1024 / cluster_bytes);
    }
}

/* 7303h, which counts in 32 bits, and 36h where the kernel has not got
   it - whose 16 bits are full at 65,535 clusters.  Both answers are 0
   when neither call says.  The record (F73_* in PMDOS.INC) is DOS
   7.1's: its size, its version, then sectors a cluster, bytes a sector,
   clusters free and clusters in all, a dword each.  Up to v0.69 the
   size word was missing and everything sat two bytes early; a first
   word of 0 says which (SETUP's way). */
int sys_disk_space( int drv, uint32_t *free_kb, uint32_t *total_kb )
{
    static uint8_t ext[48];
    static char root[4] = "A:\\";
    REGS regs;
    uint32_t spc, bps, cluster;
    const uint8_t *at;

    *free_kb = *total_kb = 0;
    root[0] = (char)('A' + drv);
    mem_set( ext, 0, sizeof( ext ) );
    clear( &regs );
    regs.edx = (uint32_t)root;
    regs.edi = (uint32_t)ext;
    regs.ecx = sizeof( ext );
    call21( &regs, 0x7303 );
    at = *(uint16_t *)ext == 0 ? ext + 2 : ext + 4;
    spc = *(uint32_t *)at;
    bps = *(uint32_t *)(at + 4);
    if ( !CF( regs ) && spc && spc <= 0x100 && bps >= 128 && bps <= 0x1000 ) {
        to_kb( spc * bps, *(uint32_t *)(at + 8), *(uint32_t *)(at + 12), free_kb, total_kb );
        return 1;
    }
    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, 0x3600 );
    if ( (regs.eax & 0xFFFF) == 0xFFFF ) {
        return 0;
    }
    cluster = (regs.eax & 0xFFFF) * (regs.ecx & 0xFFFF);
    if ( cluster == 0 ) {
        return 0;
    }
    to_kb( cluster, regs.ebx & 0xFFFF, regs.edx & 0xFFFF, free_kb, total_kb );
    return 1;
}

/* F1h/06h: the volume table's entry for a letter - the BIOS drive, the
   partition type, DRVF_* flags and where the volume is, twelve bytes.
   Nothing is mounted to answer, so a diskette drive with no diskette
   in the drive is still a diskette drive. */
int sys_drive_kind( int drv )
{
    REGS regs;
    uint8_t rec[12];

    mem_set( rec, 0, sizeof( rec ) );
    clear( &regs );
    regs.edx = (uint32_t)drv;
    regs.edi = (uint32_t)rec;
    call21( &regs, 0xF106 );
    if ( CF( regs ) || !(rec[2] & 0x01) ) {
        return DK_NONE;
    }
    if ( rec[2] & 0x08 ) {
        return DK_CDROM;
    }
    if ( rec[2] & 0x02 ) {
        return DK_FLOPPY;
    }
    if ( rec[2] & 0x14 ) {
        return DK_OTHER;
    }
    return DK_FIXED;
}
