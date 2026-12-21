/*
 * DISK.C - the hard disk: what is on it, a partition for PM-DOS, the
 * format, and the boot code.
 *
 * WHICH DISK.  PM-DOS goes on the first hard disk, as MS-DOS did - but
 * a machine started from a USB stick has the stick as its first BIOS
 * disk, so when Setup itself came from BIOS disk 80h the target is 81h.
 * Its letter is whatever PM-DOS gave it now (D: in that case), and C:
 * once the stick is gone; tgt.drive and tgt.final keep the two apart.
 *
 * THE PARTITION is the one 6.22 Setup would make: from the first track
 * boundary of the largest free area to the last whole cylinder the BIOS
 * reports (part_limit, FDISK's rule), written inactive and made active
 * only when everything is installed,
 * so a machine stopped half way does not start from a half-made drive.
 * Its second sector gets a signed record, which is how Setup, started
 * again after the restart, knows the unformatted drive is its own and
 * formats it without asking.  (6.22 did exactly that.)
 *
 * THE FORMAT is Setup's own, not FORMAT.COM's: FORMAT asks its
 * questions on the console, and gives a new FAT12 or FAT16 drive one
 * reserved sector where the PM-DOS boot needs nine.  FAT12 with 4K
 * clusters up to 32,680 sectors, as MS-DOS 6.22's FORMAT makes it;
 * FAT16 up to the 2GB FAT16 can hold, so that every DOS can read the
 * drive; FAT32 past that, or when the partition's type byte (0Bh, 0Ch)
 * asks for it.  The cluster sizes are Microsoft's, the ones FORMAT and
 * FDISK's Format use (spc_tab16 and spc_tab32).
 *
 * THE BOOT CODE.  The volume boot record is stage 1 (BOOT\BOOTHD.ASM);
 * all it does is read the 8 sectors of stage 2, which walks the FAT to
 * PMIO.SYS.  Stage 2 lives in reserved sectors 1-8 (9-16 on FAT32) of a
 * drive PM-DOS formatted.  A drive MS-DOS formatted has one reserved
 * sector, so there stage 2 goes into a file instead, PMBOOT.SYS -
 * read-only, hidden and system, which DEFRAG never moves - laid out in
 * one piece, and the VBR is told where: the dword at 1F8h is the first
 * sector of stage 2, counted from the start of the volume.  The old
 * BPB, and the old OEM name with it, stay as they were.
 */
#include "setup.h"
#include "text.h"
#if HALF32
#include "..\..\INC\FATFIT.H"        /* the half that formats drives */
#endif

TARGET tgt;

#define SECSIZE         512
#define S2_SECTORS      8
#define S2_START16      1
#define S2_START32      9
#define VBR_S2          0x1F8           /* BOOTHD.ASM's s2_where         */
#define MARK            "PM-DOS Setup 1"
#define FAT12_MAX       32680ul         /* FAT12 at and below this, as     */
                                        /* MS-DOS 6.22's FORMAT makes it   */
#define FAT16_MAX       4193536ul       /* 65524 clusters of 32K: FAT16's  */
                                        /* largest volume                  */
#define FAT32_MIN       1048576ul       /* FAT32 is not made below 512MB   */
                                        /* (FAT32_MINSECS in PMDOS.INC)    */

/* the boot code, read from the Setup disk when Setup starts */
static uint8_t *code_mbr, *code_fat16, *code_fat32, *code_s2;
uint8_t *code_floppy;
static uint16_t len_s2;

static uint8_t sec[SECSIZE];

/* The partition table, the partitioning and the format are the 32-bit
   half's alone (HALF32, PLAT.H): the 16-bit half meets drive C: as the
   running DOS has it, and never writes a table or a new file system. */
#if HALF32
static int is_fat( uint8_t type )
{
    return type == 0x01 || type == 0x04 || type == 0x06 || type == 0x0B ||
           type == 0x0C || type == 0x0E;
}
#endif

/* ------------------------------------------------------------------ */
/* the boot code from the Setup disk                                   */
/* ------------------------------------------------------------------ */

static uint8_t *load_code( const char *name, uint16_t want, uint16_t *got )
{
    INFFILE *file = inf_file( name );
    char path[PATHLEN];
    uint16_t handle, done;
    uint8_t *data;

    if ( file == NULL ) {
        return NULL;
    }
    path_join( path, srcdir, file->src, sizeof( path ) );
    if ( plat_open( path, 0, &handle ) ) {
        return NULL;
    }
    data = (uint8_t *)xalloc( want );
    mem_set( data, 0, want );
    if ( plat_read( handle, data, want, &done ) || done == 0 ) {
        plat_close( handle );
        xfree( data );
        return NULL;
    }
    plat_close( handle );
    if ( got ) {
        *got = done;
    }
    return data;
}

/* 0 = all of it was found */
int disk_load_code( void )
{
    code_mbr = load_code( "MBRBOOT.BIN", SECSIZE, NULL );
    code_fat16 = load_code( "BOOT16.BIN", SECSIZE, NULL );
    code_fat32 = load_code( "BOOT32.BIN", SECSIZE, NULL );
    code_floppy = load_code( "BOOT.BIN", SECSIZE, NULL );
    code_s2 = load_code( "BOOT2.BIN", S2_SECTORS * SECSIZE, &len_s2 );
    return !(code_mbr && code_fat16 && code_fat32 && code_floppy && code_s2);
}

/* ------------------------------------------------------------------ */
/* the BPB                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    uint16_t bps, rsvd, rootents, spt, heads;
    uint8_t  spc, nfats, media;
    uint32_t total, spf, hidden, rootclus;
    uint32_t fatlba, rootlba, datalba, clusters;
    int      fat;
} BPB;

/* 0 = a FAT boot sector this code can use */
static int bpb_read( const uint8_t *boot, BPB *bpb )
{
    uint32_t rootsecs;

    if ( RD16( boot + 510 ) != 0xAA55 ) {
        return 1;
    }
    bpb->bps = RD16( boot + 0x0B );
    bpb->spc = boot[0x0D];
    bpb->rsvd = RD16( boot + 0x0E );
    bpb->nfats = boot[0x10];
    bpb->rootents = RD16( boot + 0x11 );
    bpb->total = RD16( boot + 0x13 );
    if ( bpb->total == 0 ) {
        bpb->total = RD32( boot + 0x20 );
    }
    bpb->media = boot[0x15];
    bpb->spf = RD16( boot + 0x16 );
    bpb->spt = RD16( boot + 0x18 );
    bpb->heads = RD16( boot + 0x1A );
    bpb->hidden = RD32( boot + 0x1C );
    bpb->rootclus = 0;
    if ( bpb->spf == 0 ) {
        bpb->spf = RD32( boot + 0x24 );
        bpb->rootclus = RD32( boot + 0x2C );
    }
    if ( bpb->bps != SECSIZE || bpb->spc == 0 || (bpb->spc & (bpb->spc - 1)) ||
         bpb->rsvd == 0 || bpb->nfats == 0 || bpb->nfats > 2 ||
         bpb->media < 0xF0 || bpb->spf == 0 || bpb->total == 0 ) {
        return 1;
    }
    rootsecs = ((uint32_t)bpb->rootents * 32 + SECSIZE - 1) / SECSIZE;
    if ( bpb->rsvd >= bpb->total || bpb->spf > (bpb->total - bpb->rsvd) / bpb->nfats ) {
        return 1;
    }
    bpb->fatlba = bpb->rsvd;
    bpb->rootlba = bpb->rsvd + (uint32_t)bpb->nfats * bpb->spf;
    if ( rootsecs >= bpb->total - bpb->rootlba ) {
        return 1;
    }
    bpb->datalba = bpb->rootlba + rootsecs;
    bpb->clusters = (bpb->total - bpb->datalba) / bpb->spc;
    bpb->fat = bpb->clusters < 4085 ? 12 : bpb->clusters < 65525 ? 16 : 32;
    if ( bpb->fat == 32 && bpb->rootents ) {
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* what is on the disk                                                 */
/* ------------------------------------------------------------------ */

static int root_has( const char *name )
{
    char path[PATHLEN];
    uint16_t attr;

    path[0] = (char)('A' + tgt.drive);
    path[1] = ':';
    path[2] = '\\';
    str_cpyn( path + 3, name, sizeof( path ) - 3 );
    return plat_get_attr( path, &attr ) == 0;
}

/* MSDOS.SYS of Windows 95 and 98 is a page of settings, not a program */
static int msdos_sys_is_text( void )
{
    char path[16];
    uint8_t head[16];
    uint16_t handle, done;
    int i, text = 1;

    sfmt( path, sizeof( path ), "%c:\\MSDOS.SYS", 'A' + tgt.drive );
    if ( plat_open( path, 0, &handle ) ) {
        return 0;
    }
    if ( plat_read( handle, head, sizeof( head ), &done ) || done == 0 ) {
        text = 0;
    }
    plat_close( handle );
    for ( i = 0; i < (int)done; i++ ) {
        if ( head[i] < 9 || head[i] > 0x7E ) {
            text = 0;
        }
    }
    return text;
}

/* The release of the PM-DOS on the volume, major*256+minor: PMDOS.SYS
   carries "PMDOSVER" and the two numbers (DOS\DOSMAIN.ASM ver_tag) from
   0.70 on.  0 = no tag, a release before that. */
static uint16_t installed_version( void )
{
    static const char tag[] = "PMDOSVER";
    char path[16];
    uint8_t *buf = (uint8_t *)xalloc( 2048 + 16 );
    uint16_t handle, done, have, keep = 0, ver = 0;
    unsigned int i;

    sfmt( path, sizeof( path ), "%c:\\PMDOS.SYS", 'A' + tgt.drive );
    if ( plat_open( path, 0, &handle ) == 0 ) {
        while ( ver == 0 && plat_read( handle, buf + keep, 2048, &done ) == 0 && done ) {
            have = (uint16_t)(keep + done);
            for ( i = 0; i + 10 <= have; i++ ) {
                if ( buf[i] == 'P' && mem_cmp( buf + i, tag, 8 ) == 0 ) {
                    ver = (uint16_t)((buf[i + 8] << 8) | buf[i + 9]);
                    break;
                }
            }
            /* the last nine bytes go round again: a tag across two reads */
            keep = have < 9 ? have : 9;
            mem_cpy( buf, buf + have - keep, keep );
        }
        plat_close( handle );
    }
    xfree( buf );
    return ver;
}

static void packed_examine( void );

/* What is installed on the volume, now that it has a letter and a file
   system, and whether it or another drive is compressed */
static void examine_volume( void )
{
    int major, minor;
    uint32_t cluster;

    if ( plat_disk_free( tgt.drive, &tgt.free_kb, &cluster ) ) {
        tgt.state = TG_RAW;
        return;
    }
    tgt.state = TG_BLANK;
    if ( root_has( "PMIO.SYS" ) && root_has( "PMDOS.SYS" ) ) {
        tgt.state = TG_PMDOS;
        str_cpyn( tgt.sysname, "PM-DOS", sizeof( tgt.sysname ) );
        tgt.pmver = installed_version();
    } else if ( root_has( "IO.SYS" ) && root_has( "MSDOS.SYS" ) ) {
        if ( msdos_sys_is_text() ) {
            tgt.state = TG_WIN9X;
        } else {
            tgt.state = TG_MSDOS;
            str_cpyn( tgt.sysfile[0], "IO.SYS", 13 );
            str_cpyn( tgt.sysfile[1], "MSDOS.SYS", 13 );
            str_cpyn( tgt.sysname, "MS-DOS", sizeof( tgt.sysname ) );
            /* the 16-bit half was started by that DOS: it knows which */
            if ( !(plat_caps & PC_32BIT) && plat_boot_drive() == tgt.drive ) {
                plat_dosver( &major, &minor );
                sfmt( tgt.sysname, sizeof( tgt.sysname ), "MS-DOS %d.%d",
                      major, minor );
                if ( minor % 10 == 0 && minor ) {
                    sfmt( tgt.sysname, sizeof( tgt.sysname ), "MS-DOS %d.%d",
                          major, minor / 10 );
                }
            }
        }
    } else if ( root_has( "IBMBIO.COM" ) && root_has( "IBMDOS.COM" ) ) {
        tgt.state = TG_MSDOS;
        str_cpyn( tgt.sysfile[0], "IBMBIO.COM", 13 );
        str_cpyn( tgt.sysfile[1], "IBMDOS.COM", 13 );
        str_cpyn( tgt.sysname, "PC DOS", sizeof( tgt.sysname ) );
    }
    packed_examine();
}

/* ------------------------------------------------------------------ */
/* disk compression                                                    */
/* ------------------------------------------------------------------ */

/* "DBLSPACE.000": the name, a dot and three digits */
static int numbered( const char *name, const char *base )
{
    int len = str_len( base ), i;

    if ( str_nicmp( name, base, len ) || name[len] != '.' ) {
        return 0;
    }
    for ( i = len + 1; name[i]; i++ ) {
        if ( name[i] < '0' || name[i] > '9' ) {
            return 0;
        }
    }
    return i == len + 4;
}

/* a volume's size in KB, from its boot sector; 0 = unknown */
static uint32_t volume_kb( int drive )
{
    BPB bpb;

    if ( plat_vol_read( drive, 0, 1, sec ) || bpb_read( sec, &bpb ) ) {
        return 0;
    }
    return bpb.total / 2;
}

/* The volume file a compression program keeps a compressed drive in, in
   the root of the drive that holds it: DoubleSpace's DBLSPACE.nnn,
   DriveSpace's DRVSPACE.nnn, Stacker's STACVOL.*, and for a program
   Setup does not know by name, a hidden or system file that takes more
   than a quarter of the drive.  Windows' permanent swap file,
   386SPART.PAR, is the one such file that is not a compressed drive. */
static int packed_root( int drive )
{
    char spec[8];
    FINDDATA fd;
    uint32_t kb = 0;
    int kind = PK_NONE;

    sfmt( spec, sizeof( spec ), "%c:\\*.*", 'A' + drive );
    if ( plat_find_first( spec, FA_RDONLY | FA_HIDDEN | FA_SYSTEM | FA_ARCH, &fd ) ) {
        return PK_NONE;
    }
    do {
        if ( fd.attr & (FA_DIR | FA_LABEL) ) {
            continue;
        }
        if ( numbered( fd.name, "DBLSPACE" ) ) {
            kind = PK_DBLSPACE;
        } else if ( numbered( fd.name, "DRVSPACE" ) ) {
            kind = PK_DRVSPACE;
        } else if ( !str_nicmp( fd.name, "STACVOL.", 8 ) ) {
            kind = PK_STACKER;
        } else if ( (fd.attr & (FA_HIDDEN | FA_SYSTEM)) && str_icmp( fd.name, "386SPART.PAR" ) ) {
            if ( kb == 0 ) {
                kb = volume_kb( drive );
            }
            if ( kb && fd.size / 1024 > kb / 4 ) {
                kind = PK_OTHER;
            }
        }
    } while ( kind == PK_NONE && plat_find_next( &fd ) == 0 );
    return kind;
}

/* The drivers that make compressed drives, as drive C:'s CONFIG.SYS
   loads them.  DoubleSpace and DriveSpace need no line (DBLSPACE.BIN
   loads by itself), and their volume files are known by name. */
static int packed_config( void )
{
    static const char *const names[] = {
        "STACKER.COM", "SSWAP.COM", "SSTORDRV.SYS", "DEVSWAP.COM", "XTRADRV.SYS"
    };
    static const int kinds[] = {
        PK_STACKER, PK_STACKER, PK_SUPERSTOR, PK_SUPERSTOR, PK_OTHER
    };
    int which = cfg_loads( names, 5 );

    return which < 0 ? PK_NONE : kinds[which];
}

/* Compression on drive C:, or on any other hard disk drive: Setup will
   not upgrade a system whose files PM-DOS could not then read.  Drive
   C: itself is also asked of the running DOS (plat_packed), which in the
   16-bit half knows DoubleSpace's own answer and which drives a driver
   makes. */
static void packed_examine( void )
{
    DRIVEINFO di;
    int drive, kind, found, at = tgt.drive;

    kind = plat_packed( tgt.drive );
    if ( kind == PK_NONE ) {
        kind = packed_config();
    }
    for ( drive = 2; drive < 26; drive++ ) {
        if ( drive != tgt.drive &&
             (plat_drive( drive, &di ) || !(di.flags & DI_PRESENT) || !(di.flags & DI_FIXED)) ) {
            continue;
        }
        found = packed_root( drive );
        if ( found == PK_NONE ) {
            continue;
        }
        if ( kind == PK_NONE ) {
            kind = found;
            at = drive;
        } else if ( kind == PK_DBLSPACE && found == PK_DRVSPACE ) {
            kind = found;               /* DOS answers the same for both */
        }
        break;
    }
    tgt.packed = kind;
    tgt.packed_drive = at;
}

#if HALF32
/* Where partitions may end, as FDISK has it (fd_dskend).  A disk the
   BIOS describes whole - one under 1024 cylinders of the BIOS's
   geometry - ends at the BIOS's last cylinder, which is usually one
   short of IDENTIFY's count: the BIOS keeps the old diagnostic cylinder
   back, and a partition running into it ends on a cylinder the BIOS
   says is not there, which PC DOS 7's FDISK calls Non-DOS.  A disk
   bigger than CHS reaches is used to its end. */
static uint32_t part_limit( void )
{
    uint32_t cyl = (uint32_t)tgt.spt * tgt.heads;

    if ( tgt.disk_secs <= 1024ul * cyl && tgt.chs_secs &&
         tgt.chs_secs < tgt.disk_secs ) {
        return tgt.chs_secs;
    }
    return tgt.disk_secs;
}

/* The largest free area of the disk outside every primary entry (an
   extended partition counts as used).  The first area starts on track
   1, as the MBR has track 0; the others on a cylinder.  Every area
   ends on a cylinder, and none past part_limit. */
static void find_gap( const uint8_t *mbr, int table )
{
    uint32_t start[5], end[5], lo, hi, best = 0, best_lba = 0, cyl, disk_end, tmp, size;
    int n = 0, i, j, slot = -1;

    for ( i = 0; i < 4; i++ ) {
        const uint8_t *ent = mbr + 0x1BE + i * 16;
        if ( !table || ent[4] == 0 ) {
            if ( slot < 0 ) {
                slot = i;
            }
            continue;
        }
        start[n] = RD32( ent + 8 );
        size = RD32( ent + 12 );
        /* an entry that runs off the disk ends with it */
        end[n] = start[n] < tgt.disk_secs && size <= tgt.disk_secs - start[n] ?
                 start[n] + size : tgt.disk_secs;
        n++;
    }
    /* in order of where they start */
    for ( i = 0; i < n; i++ ) {
        for ( j = i + 1; j < n; j++ ) {
            if ( start[j] < start[i] ) {
                tmp = start[i]; start[i] = start[j]; start[j] = tmp;
                tmp = end[i]; end[i] = end[j]; end[j] = tmp;
            }
        }
    }
    cyl = (uint32_t)tgt.spt * tgt.heads;
    disk_end = tgt.part_end - tgt.part_end % cyl;
    start[n] = disk_end;                /* the end of the disk closes the */
    end[n] = disk_end;                  /* last area                      */
    lo = 0;
    for ( i = 0; i <= n; i++ ) {
        hi = start[i] < disk_end ? start[i] : disk_end;
        if ( lo == 0 ) {
            lo = tgt.spt;
        } else if ( lo % cyl ) {
            lo += cyl - lo % cyl;
        }
        hi -= hi % cyl;
        if ( hi > lo && hi - lo > best ) {
            best = hi - lo;
            best_lba = lo;
        }
        if ( end[i] > lo ) {
            lo = end[i] < disk_end ? end[i] : disk_end;
        }
    }
    tgt.gap_lba = best_lba;
    tgt.gap_secs = best;
    tgt.slot = slot;
}

/* the drive letter PM-DOS gave the partition starting at that sector */
static int letter_of( int bios, uint32_t start )
{
    DRIVEINFO di;
    int drive;

    for ( drive = 2; drive < 26; drive++ ) {
        if ( plat_drive( drive, &di ) == 0 && (di.flags & DI_PRESENT) &&
             di.bios == bios && di.start == start ) {
            return drive;
        }
    }
    return -1;
}
#endif

void disk_examine( void )
{
    DRIVEINFO di;
    BPB bpb;
#if HALF32
    DISKINFO dk;
    int i, j, table;
    const uint8_t *ent;
    uint32_t lba, size;
#endif

    mem_set( &tgt, 0, sizeof( tgt ) );
    tgt.final = 'C';
    tgt.drive = 2;
    tgt.slot = -1;

#if !HALF32
    /* the 16-bit half: drive C:, as DOS sees it */
    if ( plat_drive( 2, &di ) || !(di.flags & DI_PRESENT) ) {
        tgt.state = TG_NODISK;
        return;
    }
    if ( !(di.flags & DI_FIXED) ) {
        tgt.state = TG_FOREIGN;
        return;
    }
    if ( plat_vol_read( 2, 0, 1, sec ) || bpb_read( sec, &bpb ) ) {
        tgt.state = TG_RAW;
        return;
    }
    tgt.reserved = bpb.rsvd;
    tgt.fat = bpb.fat;
    tgt.part_lba = bpb.hidden;
    tgt.part_secs = bpb.total;
    examine_volume();
#else
    /* the 32-bit half: the disk, its table, then the volume */
    /* The Setup files in the root of BIOS disk 80h are a USB stick or a
       Zip disk the machine started from: the hard disk is the next one */
    tgt.bios = 0x80;
    if ( plat_drive( src_drive, &di ) == 0 && di.bios == 0x80 &&
         str_len( srcdir ) == 3 ) {
        tgt.bios = 0x81;
    }
    if ( plat_disk( tgt.bios, &dk ) || !dk.present || dk.total == 0 ) {
        tgt.state = TG_NODISK;
        return;
    }
    tgt.disk_secs = dk.total;
    tgt.chs_secs = dk.chs;
    tgt.spt = dk.spt ? dk.spt : 63;
    tgt.heads = dk.heads ? dk.heads : 16;
    tgt.part_end = part_limit();
    if ( plat_disk_read( tgt.bios, 0, 1, sec ) ) {
        tgt.state = TG_NODISK;
        return;
    }
    table = RD16( sec + 510 ) == 0xAA55;
    for ( i = 0; i < 4 && table; i++ ) {
        ent = sec + 0x1BE + i * 16;
        if ( is_fat( ent[4] ) ) {
            tgt.part_lba = RD32( ent + 8 );
            tgt.part_secs = RD32( ent + 12 );
            tgt.part_type = ent[4];
            tgt.slot = i;
            break;
        }
    }
    if ( i == 4 || !table ) {
        /* no DOS partition: is there room for one? */
        int used = 0;
        for ( i = 0; i < 4 && table; i++ ) {
            if ( sec[0x1BE + i * 16 + 4] ) {
                used++;
            }
        }
        find_gap( sec, table && used );
        tgt.drive = -1;
        if ( !table || used == 0 ) {
            tgt.state = TG_EMPTY;
        } else if ( tgt.slot >= 0 && tgt.gap_secs >= 16384ul ) {
            tgt.state = TG_FREE;
        } else {
            tgt.state = TG_FULL;
        }
        if ( tgt.state != TG_FULL && tgt.gap_secs < 16384ul ) {
            tgt.state = TG_FULL;        /* not even 8MB */
        }
        return;
    }
    /* a partition that runs off the disk or over another is left alone */
    if ( tgt.part_lba == 0 || tgt.part_lba >= tgt.disk_secs || tgt.part_secs == 0 ||
         tgt.part_secs > tgt.disk_secs - tgt.part_lba ) {
        tgt.state = TG_FOREIGN;
        tgt.drive = 2;
        return;
    }
    for ( j = 0; j < 4; j++ ) {
        ent = sec + 0x1BE + j * 16;
        if ( j == tgt.slot || ent[4] == 0 ) {
            continue;
        }
        lba = RD32( ent + 8 );
        size = RD32( ent + 12 );
        if ( size && lba < tgt.part_lba + tgt.part_secs &&
             (lba >= tgt.part_lba || tgt.part_lba - lba < size) ) {
            tgt.state = TG_FOREIGN;
            tgt.drive = 2;
            return;
        }
    }
    tgt.drive = letter_of( tgt.bios, tgt.part_lba );
    tgt.final = 'C';
    if ( tgt.drive < 0 ) {
        tgt.state = TG_FOREIGN;
        tgt.drive = 2;
        return;
    }
    if ( plat_disk_read( tgt.bios, tgt.part_lba, 1, sec ) || bpb_read( sec, &bpb ) ) {
        tgt.state = TG_RAW;
        return;
    }
    tgt.reserved = bpb.rsvd;
    tgt.fat = bpb.fat;
    examine_volume();
#endif
}

/* The OEM name a boot sector gets: FORMAT's.  MS-DOS does not trust the
   BPB under a name it does not know, and PM-DOS once wrote two of them:
   'PM-DOS  ' in its boot sectors (BOOT\BOOTHD.ASM) and PMDOS0.6 in
   FORMAT 0.61. */
static const char oem_ms[] = "MSDOS5.0";
static const char *const oem_old[] = { "PM-DOS  ", "PMDOS0.6" };

/* Put MSDOS5.0 over an OEM name PM-DOS once wrote; any other stays. */
static void oem_update( uint8_t *boot )
{
    unsigned i;

    for ( i = 0; i < sizeof( oem_old ) / sizeof( oem_old[0] ); i++ ) {
        if ( mem_cmp( boot + 3, oem_old[i], 8 ) == 0 ) {
            mem_cpy( boot + 3, oem_ms, 8 );
            return;
        }
    }
}

#if HALF32
/* nonzero when the unformatted partition is the one Setup made */
int disk_marked( void )
{
    if ( !(plat_caps & PC_PARTITION) || tgt.part_secs < 2 ||
         plat_disk_read( tgt.bios, tgt.part_lba + 1, 1, sec ) ) {
        return 0;
    }
    return mem_cmp( sec, MARK, sizeof( MARK ) ) == 0;
}

/* ------------------------------------------------------------------ */
/* the partition                                                       */
/* ------------------------------------------------------------------ */

static void put_chs( uint8_t *at, uint32_t lba )
{
    uint32_t cyl = lba / ((uint32_t)tgt.spt * tgt.heads);
    uint32_t rest = lba % ((uint32_t)tgt.spt * tgt.heads);
    uint32_t head = rest / tgt.spt, secno = rest % tgt.spt + 1;

    if ( cyl > 1023 ) {                 /* past what CHS can say */
        cyl = 1023;
        head = tgt.heads - 1;
        secno = tgt.spt;
    }
    at[0] = (uint8_t)head;
    at[1] = (uint8_t)(secno | ((cyl >> 2) & 0xC0));
    at[2] = (uint8_t)cyl;
}

/* The type byte, as FDISK gives it (fd_typefor): FAT32 only past the
   2GB FAT16 holds; 0Ch or 0Eh only for a partition that ends past the
   BIOS's CHS reach; and inside it 0Bh, or DOS's own rule - 01h up to
   32,680 sectors, which Setup formats FAT12, and for FAT16 06h when the
   partition ends past sector 65535, 04h below that. */
static uint8_t part_type( uint32_t lba, uint32_t secs )
{
    uint32_t chs_end = tgt.chs_secs ? tgt.chs_secs : 1024ul * tgt.heads * tgt.spt;
    int beyond = lba + secs > chs_end;

    if ( secs > FAT16_MAX ) {
        return (uint8_t)(beyond ? 0x0C : 0x0B);
    }
    if ( beyond ) {
        return 0x0E;
    }
    if ( secs <= FAT12_MAX ) {
        return 0x01;
    }
    return (uint8_t)(lba + secs < 65536ul ? 0x04 : 0x06);
}

/* The target's entry in the partition table is given "type".  0 = done */
static int type_put( uint8_t type )
{
    if ( tgt.slot < 0 || tgt.slot > 3 || plat_disk_read( tgt.bios, 0, 1, sec ) ) {
        return 1;
    }
    sec[0x1BE + tgt.slot * 16 + 4] = type;
    if ( plat_disk_write( tgt.bios, 0, 1, sec ) ) {
        return 1;
    }
    tgt.part_type = type;
    return 0;
}

/* Write the partition into the gap disk_examine found.  0 = done */
int disk_partition( void )
{
    uint8_t *ent;
    uint32_t lba = tgt.gap_lba, secs = tgt.gap_secs;

    if ( tgt.slot < 0 || secs == 0 ) {
        return 1;
    }
    if ( plat_disk_read( tgt.bios, 0, 1, sec ) ) {
        return 1;
    }
    if ( RD16( sec + 510 ) != 0xAA55 ) {
        /* no table at all: PM-DOS's boot code and an empty one */
        mem_set( sec, 0, SECSIZE );
        mem_cpy( sec, code_mbr, 0x1B8 );
        WR16( sec + 510, 0xAA55 );
    }
    ent = sec + 0x1BE + tgt.slot * 16;
    mem_set( ent, 0, 16 );
    ent[0] = 0;                         /* active at the very end */
    put_chs( ent + 1, lba );
    ent[4] = part_type( lba, secs );
    put_chs( ent + 5, lba + secs - 1 );
    WR32( ent + 8, lba );
    WR32( ent + 12, secs );
    if ( plat_disk_write( tgt.bios, 0, 1, sec ) ) {
        return 1;
    }
    tgt.part_type = ent[4];
    /* no old boot sector to be mistaken for a format, and Setup's mark */
    mem_set( sec, 0, SECSIZE );
    if ( plat_disk_write( tgt.bios, lba, 1, sec ) ) {
        return 1;
    }
    mem_cpy( sec, MARK, sizeof( MARK ) );
    if ( plat_disk_write( tgt.bios, lba + 1, 1, sec ) ) {
        return 1;
    }
    tgt.part_lba = lba;
    tgt.part_secs = secs;
    return 0;
}

/* The partition becomes the one the machine starts from, if Setup made
   it or none is marked.  0 = done or nothing to do */
int disk_activate( int made )
{
    int i, active = -1, ours = -1;
    uint8_t *ent;

    if ( !(plat_caps & PC_PARTITION) ) {
        return 0;
    }
    if ( plat_disk_read( tgt.bios, 0, 1, sec ) || RD16( sec + 510 ) != 0xAA55 ) {
        return 1;
    }
    for ( i = 0; i < 4; i++ ) {
        ent = sec + 0x1BE + i * 16;
        if ( ent[0] & 0x80 ) {
            active = i;
        }
        if ( RD32( ent + 8 ) == tgt.part_lba && ent[4] ) {
            ours = i;
        }
    }
    if ( ours < 0 || active == ours || (active >= 0 && !made) ) {
        return 0;
    }
    for ( i = 0; i < 4; i++ ) {
        sec[0x1BE + i * 16] = (uint8_t)(i == ours ? 0x80 : 0);
    }
    return plat_disk_write( tgt.bios, 0, 1, sec );
}

/* ------------------------------------------------------------------ */
/* the format                                                          */
/* ------------------------------------------------------------------ */

static void bpb_write( uint8_t *boot, const BPB *bpb, int fat32, uint32_t serial )
{
    char label[12];
    int i, at = fat32 ? 0x40 : 0x24;

    mem_cpy( boot + 3, oem_ms, 8 );
    WR16( boot + 0x0B, SECSIZE );
    boot[0x0D] = bpb->spc;
    WR16( boot + 0x0E, bpb->rsvd );
    boot[0x10] = 2;
    WR16( boot + 0x11, bpb->rootents );
    WR16( boot + 0x13, bpb->total < 65536ul ? (uint16_t)bpb->total : 0 );
    boot[0x15] = 0xF8;
    WR16( boot + 0x16, fat32 ? 0 : (uint16_t)bpb->spf );
    WR16( boot + 0x18, bpb->spt );
    WR16( boot + 0x1A, bpb->heads );
    WR32( boot + 0x1C, bpb->hidden );
    WR32( boot + 0x20, bpb->total < 65536ul ? 0 : bpb->total );
    if ( fat32 ) {
        WR32( boot + 0x24, bpb->spf );
        WR16( boot + 0x28, 0 );
        WR16( boot + 0x2A, 0 );
        WR32( boot + 0x2C, 2 );         /* the root starts at cluster 2 */
        WR16( boot + 0x30, 1 );         /* FSInfo */
        WR16( boot + 0x32, 6 );         /* the backup boot sector */
        mem_set( boot + 0x34, 0, 12 );
    }
    boot[at] = 0x80;
    boot[at + 1] = 0;
    boot[at + 2] = 0x29;
    WR32( boot + at + 3, serial );
    mem_set( label, ' ', 11 );
    for ( i = 0; i < 11 && inf.label[i]; i++ ) {
        label[i] = (char)ch_upper( (uint8_t)inf.label[i] );
    }
    mem_cpy( boot + at + 7, label, 11 );
    mem_cpy( boot + at + 18, fat32 ? "FAT32   " : bpb->fat == 12 ? "FAT12   " : "FAT16   ", 8 );
}

static uint32_t serial_now( void )
{
    int y, m, d, h, mi;

    plat_get_date( &y, &m, &d );
    plat_get_time( &h, &mi );
    return ((uint32_t)(m * 256 + d) << 16) + (uint32_t)y + (uint32_t)(h * 256 + mi) * 31ul;
}

/* Microsoft's cluster sizes, a row for the volumes up to "secs" sectors.
   FORMAT and FDISK have the same rows in INC\FATNEW.INC (fnw_tab16 and
   fnw_tab32): change both files together.  The first row's 4K clusters
   leave fewer clusters than FAT16 can have: those volumes are FAT12. */
typedef struct {
    uint32_t secs;
    uint8_t  spc;
} SPCROW;

static const SPCROW spc_tab16[] = {
    { FAT12_MAX, 8 }, { 262144ul, 4 }, { 524288ul, 8 }, { 1048576ul, 16 },
    { 2097152ul, 32 }, { 0xFFFFFFFFul, 64 }
};
static const SPCROW spc_tab32[] = {
    { 16777216ul, 8 }, { 33554432ul, 16 }, { 67108864ul, 32 },
    { 0xFFFFFFFFul, 64 }
};

static uint8_t spc_for( const SPCROW *row, uint32_t total )
{
    while ( total > row->secs ) {       /* the last row takes every size */
        row++;
    }
    return row->spc;
}

/* The sectors of a FAT12 FAT as MS-DOS 6.22's FORMAT sizes a hard
   disk's, measured: the whole volume counted as clusters, three bytes
   to each pair, rounded up.  FORMAT and FDISK's Format do the same sum
   (fnw_spf12, INC\FATNEW.INC).  With Setup's 4K clusters the FAT is
   never shorter than its clusters need. */
static uint32_t fat12_dos( uint32_t total, uint32_t spc )
{
    uint32_t pairs = (total + 2 * spc - 1) / (2 * spc);

    return (pairs * 3 + SECSIZE - 1) / SECSIZE;
}

/* The layout of a new volume of "total" sectors: FAT12 up to FAT12_MAX
   sectors, FAT16 where FAT16 can be, FAT32 past that or when the type
   byte says FAT32 - unless the partition is under 512MB (FAT32_MIN, as
   FDISK and FORMAT have it), which then gets FAT16. */
static int layout( BPB *bpb, uint32_t total )
{
    uint32_t nclus, over;
    int fat32 = total > FAT16_MAX || (total >= FAT32_MIN &&
                (tgt.part_type == 0x0B || tgt.part_type == 0x0C));

    mem_set( bpb, 0, sizeof( *bpb ) );
    bpb->total = total;
    bpb->spt = tgt.spt;
    bpb->heads = tgt.heads;
    bpb->hidden = tgt.part_lba;
    bpb->nfats = 2;
    if ( fat32 ) {
        bpb->rsvd = 32;
        bpb->rootents = 0;
        bpb->spc = spc_for( spc_tab32, total );
        nclus = fat_fit( total - bpb->rsvd, bpb->spc, FF_FAT32, &bpb->spf );
        if ( nclus >= 65525ul ) {
            bpb->fat = 32;
        } else if ( total > FAT16_MAX ) {
            return 1;
        } else {
            fat32 = 0;                  /* too small for FAT32 */
        }
    }
    if ( !fat32 ) {
        bpb->rsvd = 1 + S2_SECTORS;
        bpb->rootents = 512;
        bpb->spc = spc_for( spc_tab16, total );
        if ( total <= FAT12_MAX ) {
            bpb->spf = fat12_dos( total, bpb->spc );
            over = bpb->rsvd + 2 * bpb->spf + bpb->rootents / 16;
            if ( total <= over ) {
                return 1;
            }
            nclus = (total - over) / bpb->spc;
            if ( nclus == 0 || nclus > 4084 || (nclus + 2) * 3 > bpb->spf * 1024ul ) {
                return 1;
            }
            bpb->fat = 12;
        } else {
            nclus = fat_fit( total - bpb->rsvd - bpb->rootents / 16, bpb->spc, FF_FAT16, &bpb->spf );
            if ( nclus < 4085 || nclus > 65524ul ) {
                return 1;
            }
            bpb->fat = 16;
        }
    }
    bpb->fatlba = bpb->rsvd;
    bpb->rootlba = bpb->rsvd + 2 * bpb->spf;
    bpb->datalba = bpb->rootlba + bpb->rootents / 16;
    bpb->clusters = nclus;
    return 0;
}

static int write_secs( uint32_t lba, uint32_t count, const uint8_t *data, uint8_t *zeros,
                       void (*progress)( uint32_t, uint32_t ), uint32_t *done, uint32_t total )
{
    uint16_t step;

    while ( count ) {
        step = count > 32 ? 32 : (uint16_t)count;
        if ( plat_disk_write( tgt.bios, tgt.part_lba + lba, step,
                              data ? data : zeros ) ) {
            return 1;
        }
        lba += step;
        count -= step;
        if ( data ) {
            data += (uint32_t)step * SECSIZE;
        }
        *done += step;
        if ( progress ) {
            progress( *done, total );
        }
    }
    return 0;
}

/* Lay a new FAT file system over the partition, the boot code with it.
   0 = done */
int disk_format( void (*progress)( uint32_t done, uint32_t total ) )
{
    BPB bpb;
    uint8_t *zeros, *boot;
    uint32_t total, done = 0, serial = serial_now();
    int fat32, f;
    uint16_t date, time;
    uint8_t want;
    int y, m, d, h, mi;

    if ( layout( &bpb, tgt.part_secs ) ) {
        return 1;
    }
    /* a partition typed for another width than it gets - FAT32 that gets
       FAT16, FAT12 that gets FAT16, or the other way - is made to say
       the width it has, as FORMAT makes it (fm_fattype) */
    want = part_type( tgt.part_lba, tgt.part_secs );
    if ( bpb.fat != 32 && want != tgt.part_type &&
         (tgt.part_type == 0x0B || tgt.part_type == 0x0C || tgt.part_type == 0x01 ||
          want == 0x01) &&
         type_put( want ) ) {
        return 1;
    }
    fat32 = bpb.fat == 32;
    zeros = (uint8_t *)xalloc( 32ul * SECSIZE );
    mem_set( zeros, 0, (uint16_t)(32 * SECSIZE) );
    boot = (uint8_t *)xalloc( SECSIZE );
    total = 2 * bpb.spf + (fat32 ? bpb.spc : 32) + bpb.rsvd;

    /* the reserved area first: zeros, then what belongs there */
    if ( write_secs( 0, bpb.rsvd, NULL, zeros, progress, &done, total ) ) {
        return 1;
    }
    mem_cpy( boot, fat32 ? code_fat32 : code_fat16, SECSIZE );
    bpb_write( boot, &bpb, fat32, serial );
    WR32( boot + VBR_S2, fat32 ? S2_START32 : S2_START16 );
    if ( plat_disk_write( tgt.bios, tgt.part_lba, 1, boot ) ) {
        return 1;
    }
    if ( fat32 ) {
        if ( plat_disk_write( tgt.bios, tgt.part_lba + 6, 1, boot ) ) {
            return 1;
        }
        mem_set( sec, 0, SECSIZE );
        WR32( sec, 0x41615252ul );
        WR32( sec + 484, 0x61417272ul );
        WR32( sec + 488, bpb.clusters - 1 );    /* the root has one */
        WR32( sec + 492, 3 );
        WR16( sec + 510, 0xAA55 );
        if ( plat_disk_write( tgt.bios, tgt.part_lba + 1, 1, sec ) ||
             plat_disk_write( tgt.bios, tgt.part_lba + 7, 1, sec ) ) {
            return 1;
        }
    }
    if ( plat_disk_write( tgt.bios, tgt.part_lba + (fat32 ? S2_START32 : S2_START16),
                          S2_SECTORS, code_s2 ) ) {
        return 1;
    }

    /* the FATs: the media byte and the end marks, then zeros */
    for ( f = 0; f < 2; f++ ) {
        mem_set( sec, 0, SECSIZE );
        if ( fat32 ) {
            WR32( sec, 0x0FFFFFF8ul );
            WR32( sec + 4, 0x0FFFFFFFul );
            WR32( sec + 8, 0x0FFFFFFFul );      /* cluster 2, the root */
        } else if ( bpb.fat == 12 ) {
            sec[0] = 0xF8;
            sec[1] = 0xFF;
            sec[2] = 0xFF;
        } else {
            WR16( sec, 0xFFF8 );
            WR16( sec + 2, 0xFFFF );
        }
        if ( plat_disk_write( tgt.bios, tgt.part_lba + bpb.fatlba + f * bpb.spf, 1, sec ) ) {
            return 1;
        }
        done++;
        if ( write_secs( bpb.fatlba + f * bpb.spf + 1, bpb.spf - 1, NULL, zeros,
                         progress, &done, total ) ) {
            return 1;
        }
    }

    /* the root: empty but for the volume label */
    if ( write_secs( bpb.rootlba, fat32 ? bpb.spc : 32, NULL, zeros,
                     progress, &done, total ) ) {
        return 1;
    }
    mem_set( sec, 0, SECSIZE );
    mem_set( sec, ' ', 11 );
    for ( f = 0; f < 11 && inf.label[f]; f++ ) {
        sec[f] = (uint8_t)ch_upper( (uint8_t)inf.label[f] );
    }
    sec[11] = FA_LABEL;
    plat_get_date( &y, &m, &d );
    plat_get_time( &h, &mi );
    date = (uint16_t)(((y - 1980) << 9) | (m << 5) | d);
    time = (uint16_t)((h << 11) | (mi << 5));
    WR16( sec + 22, time );
    WR16( sec + 24, date );
    if ( plat_disk_write( tgt.bios, tgt.part_lba + bpb.rootlba, 1, sec ) ) {
        return 1;
    }
    xfree( zeros );
    xfree( boot );
    if ( progress ) {
        progress( total, total );
    }
    plat_vol_remount( tgt.drive );
    tgt.reserved = bpb.rsvd;
    tgt.fat = bpb.fat;
    tgt.state = TG_BLANK;
    plat_disk_free( tgt.drive, &tgt.free_kb, &done );
    return 0;
}
#endif                                  /* HALF32: the partition, the format */

/* ------------------------------------------------------------------ */
/* the boot code on an existing volume                                 */
/* ------------------------------------------------------------------ */

/* the FAT entry of a cluster, read through the volume */
static uint32_t fat_entry( const BPB *bpb, uint32_t clus, uint8_t *buf )
{
    uint32_t off, lba;

    off = bpb->fat == 12 ? clus + clus / 2 : clus * (bpb->fat == 16 ? 2 : 4);
    lba = bpb->fatlba + off / SECSIZE;
    off %= SECSIZE;
    /* two sectors: a FAT12 entry can straddle them */
    if ( plat_vol_read( tgt.drive, lba, 2, buf ) ) {
        return 0;
    }
    if ( bpb->fat == 12 ) {
        uint16_t val = RD16( buf + off );
        return (clus & 1) ? val >> 4 : val & 0xFFF;
    }
    if ( bpb->fat == 16 ) {
        return RD16( buf + off );
    }
    return RD32( buf + off ) & 0x0FFFFFFFul;
}

/* the first cluster of a root entry, found by reading the root */
static uint32_t root_cluster( const BPB *bpb, const char *name83, uint8_t *buf )
{
    uint32_t lba, last = bpb->datalba;
    int i;

    for ( lba = bpb->rootlba; lba < last; lba++ ) {
        if ( plat_vol_read( tgt.drive, lba, 1, buf ) ) {
            return 0;
        }
        for ( i = 0; i < SECSIZE; i += 32 ) {
            if ( buf[i] == 0 ) {
                return 0;
            }
            if ( mem_cmp( buf + i, name83, 11 ) == 0 && !(buf[i + 11] & FA_LABEL) ) {
                return RD16( buf + i + 26 ) |
                       (bpb->fat == 32 ? (uint32_t)RD16( buf + i + 20 ) << 16 : 0);
            }
        }
    }
    return 0;
}

/* Stage 2 as the file PMBOOT.SYS, all in one piece.  -> the sector it
   starts at, counted from the volume's start, or 0 */
static uint32_t stage2_file( const BPB *bpb )
{
    char path[16], temp[16];
    uint8_t *buf = (uint8_t *)xalloc( 2 * SECSIZE );
    uint16_t handle, done;
    uint32_t first, clus, next, need, lba = 0;
    int tries, n, temps = 0;

    sfmt( path, sizeof( path ), "%c:\\PMBOOT.SYS", 'A' + tgt.drive );
    need = (S2_SECTORS + bpb->spc - 1) / bpb->spc;          /* clusters */
    for ( tries = 0; tries < 8 && lba == 0; tries++ ) {
        plat_set_attr( path, 0 );
        plat_delete( path );
        if ( plat_create( path, &handle ) ) {
            break;
        }
        if ( plat_write( handle, code_s2, S2_SECTORS * SECSIZE, &done ) ||
             done != S2_SECTORS * SECSIZE ) {
            plat_close( handle );
            break;
        }
        plat_close( handle );
        plat_flush();
        plat_vol_remount( tgt.drive );
        first = root_cluster( bpb, "PMBOOT  SYS", buf );
        if ( first < 2 || first - 2 >= bpb->clusters || need > bpb->clusters - (first - 2) ) {
            break;
        }
        /* in one piece? */
        clus = first;
        for ( n = 1; n < (int)need; n++ ) {
            next = fat_entry( bpb, clus, buf );
            if ( next != clus + 1 ) {
                break;
            }
            clus = next;
        }
        if ( n == (int)need ) {
            lba = bpb->datalba + (first - 2) * bpb->spc;
            break;
        }
        /* not: keep those clusters taken and try again further on */
        sfmt( temp, sizeof( temp ), "%c:\\PMBOOT.%03d", 'A' + tgt.drive, temps++ );
        plat_rename( path, temp );
    }
    while ( temps > 0 ) {
        sfmt( temp, sizeof( temp ), "%c:\\PMBOOT.%03d", 'A' + tgt.drive, --temps );
        plat_delete( temp );
    }
    if ( lba ) {
        plat_set_attr( path, FA_RDONLY | FA_HIDDEN | FA_SYSTEM );
    } else {
        plat_delete( path );
    }
    xfree( buf );
    return lba;
}

static int all_zero( const uint8_t *data, uint16_t len )
{
    while ( len-- ) {
        if ( *data++ ) {
            return 0;
        }
    }
    return 1;
}

/* Make the volume start PM-DOS: stage 2 where there is room for it,
   then stage 1 with the volume's own BPB.  0 = done */
int disk_bootable( void )
{
    BPB bpb;
    uint8_t *old = (uint8_t *)xalloc( SECSIZE ), *s2 = (uint8_t *)xalloc( S2_SECTORS * SECSIZE );
    uint32_t where = 0;
    int fat32, rc = 1, span;

    plat_flush();
    if ( plat_vol_read( tgt.drive, 0, 1, old ) || bpb_read( old, &bpb ) ) {
        goto out;
    }
    fat32 = bpb.fat == 32;
    span = fat32 ? 0x5A : 0x3E;
    /* the reserved sectors stage 2 would use, if they are there and free
       (or hold stage 2 already) */
    if ( bpb.rsvd >= (fat32 ? S2_START32 : S2_START16) + S2_SECTORS ) {
        where = fat32 ? S2_START32 : S2_START16;
        if ( plat_vol_read( tgt.drive, where, S2_SECTORS, s2 ) ) {
            goto out;
        }
        if ( !all_zero( s2, S2_SECTORS * SECSIZE ) &&
             mem_cmp( s2, code_s2, len_s2 ) ) {
            where = 0;                  /* somebody else's: leave them */
        }
        if ( where && plat_vol_write( tgt.drive, where, S2_SECTORS, code_s2 ) ) {
            goto out;
        }
    }
    if ( where == 0 ) {
        if ( fat32 ) {
            goto out;                   /* no FAT32 without the room */
        }
        where = stage2_file( &bpb );
        if ( where == 0 ) {
            goto out;
        }
    }
    /* stage 1: our code round the volume's BPB and OEM name, unless the
       name is one PM-DOS used to write */
    mem_cpy( sec, fat32 ? code_fat32 : code_fat16, SECSIZE );
    mem_cpy( sec + 3, old + 3, (uint16_t)(span - 3) );
    oem_update( sec );
    sec[fat32 ? 0x40 : 0x24] = 0x80;
    WR32( sec + VBR_S2, where );
    if ( plat_vol_write( tgt.drive, 0, 1, sec ) ) {
        goto out;
    }
    if ( fat32 && RD16( old + 0x32 ) && RD16( old + 0x32 ) < bpb.rsvd ) {
        plat_vol_write( tgt.drive, RD16( old + 0x32 ), 1, sec );
    }
    plat_flush();
    rc = 0;
out:
    xfree( old );
    xfree( s2 );
    return rc;
}

/* room for "need" bytes on the target, counted in its clusters */
int disk_space_ok( uint32_t need )
{
    uint32_t cluster, free_kb;

    if ( plat_disk_free( tgt.drive, &free_kb, &cluster ) ) {
        return 0;
    }
    tgt.free_kb = free_kb;
    return free_kb >= need / 1024 + 1;
}
