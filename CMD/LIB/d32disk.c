/*
 * D32DISK.C - what the disk tools ask of the kernel (D32DISK.H):
 *
 *   4409h, F101h   what kind of drive a letter is
 *   60h            the drive under a letter (SUBST)
 *   7302h          the DPB, DOS 7.1's extended one
 *   440Dh 4Ah/6Ah  lock and unlock (48h for FAT32)
 *   F1h/2Eh        the files open on a drive
 *   F1h/11h        the mounts, for an image file on a drive
 *   7305h          sectors read and written
 *   710Dh, 0Dh     buffers flushed and forgotten
 *   F1h/1Dh        the clean-shutdown bit
 *   2Ah, 2Ch       the date and time, in a directory entry's form
 *   38h            the country's date order and separators
 */
#include "d32sys.h"
#include "d32disk.h"

int sys_drive_type( int drv )
{
    REGS regs;

    clear( &regs );
    regs.ebx = (uint32_t)drv + 1;
    call21( &regs, 0x4409 );
    if ( CF( regs ) ) {
        return AX( regs ) == 1 ? DRV_LOCAL : DRV_INVALID;
    }
    if ( regs.edx & 0x8000 ) {
        return DRV_SUBST;
    }
    if ( regs.edx & 0x1000 ) {
        return DRV_REMOTE;
    }
    /* PM-DOS reads a CD-ROM itself instead of through a redirector, so
       4409h calls it local.  F101h answers 12, 16 or 32 for a FAT volume
       and 0 for ISO9660 or UDF - a CD-ROM, or an .ISO given a letter by
       MOUNT - and that gets DOS's answer for a CD-ROM.  A drive F101h
       cannot mount at all is left for the boot sector read to refuse. */
    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, 0xF101 );
    if ( !CF( regs ) && (regs.eax & 0xFF) == 0 ) {
        return DRV_REMOTE;
    }
    if ( !CF( regs ) && (regs.eax & 0xFF) == 0xEF ) {
        return DRV_EXFAT;                       /* F1T_EXFAT: no FAT to check */
    }
    return DRV_LOCAL;
}

int sys_truename_drive( int drv )
{
    REGS regs;
    char in[4], out[130];

    in[0] = (char)('A' + drv);
    in[1] = ':';
    in[2] = '\\';
    in[3] = 0;
    out[0] = 0;
    clear( &regs );
    regs.esi = (uint32_t)in;
    regs.edi = (uint32_t)out;
    call21( &regs, 0x6000 );
    if ( CF( regs ) || out[1] != ':' ) {
        return -1;
    }
    return ch_upper( out[0] ) - 'A';
}

/* A boot sector's BPB from DOS 7.1's extended DPB (the DPB proper, past
   the buffer's length word): what the disk tools use when the boot
   sector itself carries no usable BPB. */
static void bpb_from_dpb( const uint8_t *dpb, uint8_t *sector )
{
    uint32_t spc = (uint32_t)dpb[0x04] + 1, fat16 = RD16( dpb + 0x0F );
    uint32_t first_data, maxclus, tot;

    mem_set( sector, 0, 512 );
    if ( fat16 ) {
        first_data = RD16( dpb + 0x0B );
        maxclus = RD16( dpb + 0x0D );
    } else {
        first_data = RD32( dpb + 0x29 );
        maxclus = RD32( dpb + 0x2D );
    }
    tot = first_data + (maxclus - 1) * spc;
    WR16( sector + 11, RD16( dpb + 0x02 ) );
    sector[13] = (uint8_t)spc;
    WR16( sector + 14, RD16( dpb + 0x06 ) );
    sector[16] = dpb[0x08];
    WR16( sector + 17, RD16( dpb + 0x09 ) );
    if ( fat16 && tot < 0x10000ul ) {
        WR16( sector + 19, tot );
    } else {
        WR32( sector + 32, tot );
    }
    sector[21] = dpb[0x17];
    if ( fat16 ) {
        WR16( sector + 22, fat16 );
    } else {
        WR32( sector + 36, RD32( dpb + 0x31 ) );
        WR16( sector + 40, RD16( dpb + 0x23 ) );
        WR32( sector + 44, RD32( dpb + 0x35 ) );
        WR16( sector + 48, RD16( dpb + 0x25 ) );
    }
}

/*
 * 21h/7302h, as DOS 7.1 has it: the drive in DL (1 = A:), the buffer at
 * EDI and its size in ECX, and back comes DOS 7.1's extended DPB behind
 * a length word, which bpb_from_dpb() above turns into a boot sector's
 * BPB.  Until PM-DOS v0.60 this call took a path and returned a layout
 * of PM-DOS's own.
 */
int sys_get_bpb( int drv, uint8_t *sector )
{
    REGS regs;
    uint8_t buf[0x40];

    mem_set( buf, 0, sizeof( buf ) );
    WR16( buf, 0x3F );
    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    regs.ecx = 0x3F;
    regs.edi = (uint32_t)buf;
    call21( &regs, 0x7302 );
    if ( CF( regs ) ) {
        return -1;
    }
    bpb_from_dpb( buf + 2, sector );
    return 0;
}

/* 440Dh, lock (4Ah) and unlock (6Ah); DOS 7 takes permissions in DX,
   which a level 0 lock leaves 0 (the kernel reads EDX as a pointer for
   no other 440Dh call: DOS\RING3.INC, rpf_genblk).  0 = done, 1 = there
   is no such call, -1 = refused - and an answer this does not know is
   a refusal: a program about to write a disk stops on it. */
static int lock_call( int drv, uint32_t cx )
{
    REGS regs;

    clear( &regs );
    regs.ebx = (uint32_t)drv + 1;               /* BH = lock level 0 */
    regs.ecx = cx;
    regs.edx = 0;
    call21( &regs, 0x440D );
    if ( !CF( regs ) ) {
        return 0;
    }
    return AX( regs ) == 1 ? 1 : -1;
}

/* PM-DOS answers a lock with "invalid function", which is taken as "no
   lock needed": the kernel serves one program at a time.  The old lock
   is tried only when there is no FAT32 one; a lock that exists and is
   refused stops the tool. */
int sys_lock( int drv, int fat32 )
{
    int rc = 1;

    if ( fat32 ) {
        rc = lock_call( drv, 0x484A );
    }
    if ( rc > 0 ) {
        rc = lock_call( drv, 0x084A );
    }
    return rc < 0 ? -1 : 0;
}

void sys_unlock( int drv, int fat32 )
{
    if ( !fat32 || lock_call( drv, 0x486A ) != 0 ) {
        lock_call( drv, 0x086A );
    }
}

/* 21h/F1h AL=2Eh: the files open on drv, any program's.  -1 when the
   kernel cannot say: one older than the call, or another DOS. */
int sys_open_files( int drv )
{
    REGS regs;

    if ( drv < 0 ) {
        return -1;
    }
    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, F1( 0x2E, 0 ) );
    return CF( regs ) ? -1 : (int)regs.eax;
}

/* 21h/F1h AL=11h, each mount in turn: the first drive mounted from an
   image file on drv, or -1.  A copy held in memory and a file on a
   share have no cluster on drv (IMF_* in PMDOS.INC). */
#define IMG_MAX     8
#define IMF_MEM     0x08
#define IMF_NET     0x20

int sys_image_on( int drv )
{
    REGS regs;
    uint8_t mount[100];
    int slot;

    if ( drv < 0 ) {
        return -1;                      /* FFh is "no host known" */
    }
    for ( slot = 0; slot < IMG_MAX; slot++ ) {
        clear( &regs );
        regs.ebx = (uint32_t)slot;
        regs.edi = (uint32_t)mount;
        call21( &regs, F1( 0x11, 0 ) );
        if ( !CF( regs ) && mount[2] == (uint8_t)drv && !(mount[1] & (IMF_MEM | IMF_NET)) ) {
            return mount[0];
        }
    }
    return -1;
}

/* 7305h with the carry set going in: a DOS without the call leaves it */
static int disk_io( int drv, uint32_t lba, uint32_t count, void *buf, uint32_t mode )
{
    REGS regs;
    uint8_t pkt[10];

    WR32( pkt, lba );
    WR16( pkt + 4, count );
    WR32( pkt + 6, (uint32_t)buf );
    clear( &regs );
    regs.ebx = (uint32_t)pkt;
    regs.ecx = 0xFFFFFFFFul;
    regs.edx = (uint32_t)drv + 1;
    regs.esi = mode;
    regs.flags = 1;
    call21( &regs, 0x7305 );
    return result( &regs );
}

int sys_read_sec( int drv, uint32_t lba, uint32_t count, uint32_t bps, void *buf )
{
    (void)bps;
    return disk_io( drv, lba, count, buf, 0 );
}

/* "kind" is 7305h's write flags: what the sectors hold */
int sys_write_sec( int drv, uint32_t lba, uint32_t count, uint32_t bps, const void *buf,
                   int kind )
{
    (void)bps;
    return disk_io( drv, lba, count, (void *)buf, 1u | ((uint32_t)kind << 13) );
}

void sys_reset_drive( int drv )
{
    REGS regs;

    clear( &regs );
    regs.ecx = 1;                               /* flush and invalidate */
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, 0x710D );
    clear( &regs );
    call21( &regs, 0x0D00 );
}

/* 21h/F1h AL=1Dh, VLF_CHECKED in bits 16-23: the volume may have its
   clean-shutdown bit back.  A drive without the bit ignores it. */
void sys_mark_checked( int drv )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, F1( 0x1D, 1 ) );
}

void sys_get_datetime( uint16_t *dos_date, uint16_t *dos_time )
{
    REGS regs;
    uint32_t year, mon, day;

    clear( &regs );
    call21( &regs, 0x2A00 );
    year = regs.ecx & 0xFFFF;
    mon = (regs.edx >> 8) & 0xFF;
    day = regs.edx & 0xFF;
    *dos_date = (uint16_t)(((year - 1980) << 9) | (mon << 5) | day);
    clear( &regs );
    call21( &regs, 0x2C00 );
    *dos_time = (uint16_t)((((regs.ecx >> 8) & 0xFF) << 11) |
                           ((regs.ecx & 0xFF) << 5) |
                           (((regs.edx >> 8) & 0xFF) >> 1));
}

/* 38h: the date order and the separators; what 38h does not say is
   left as the caller set it */
void sys_get_country( COUNTRY *ctry )
{
    REGS regs;
    uint8_t buf[48];

    mem_set( buf, 0, sizeof( buf ) );
    clear( &regs );
    regs.edx = (uint32_t)buf;
    call21( &regs, 0x3800 );
    if ( CF( regs ) ) {
        return;
    }
    ctry->date_fmt = RD16( buf ) <= 2 ? RD16( buf ) : 0;
    if ( buf[7] ) {
        ctry->thou_sep = (char)buf[7];
    }
    if ( buf[11] ) {
        ctry->date_sep = (char)buf[11];
    }
    if ( buf[13] ) {
        ctry->time_sep = (char)buf[13];
    }
    ctry->time_24 = buf[17] & 1;
}
