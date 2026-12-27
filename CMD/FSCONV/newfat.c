/*
 * NEWFAT.C - the FAT32 drive written beside the FAT16 one, then made
 * the drive.
 *
 * fat32_make writes everything FAT32 needs where FAT16 has nothing:
 * stage 2 and an FSInfo sector just past the old root directory, each
 * directory again as a FAT32 directory into clusters FAT16 has free
 * (the hosts), and both FATs where the zone was.  Each write is read
 * back.  Until the boot sector is written the drive is FAT16, sound,
 * and FAT32 nowhere.
 *
 * fat32_commit writes the one sector that makes the drive FAT32, and
 * has the kernel mount it at once: the kernel must not write anything
 * of the FAT16 layout after that (its clean-shutdown flag, for one).
 * If the kernel will not mount the FAT32 drive, the FAT16 boot sector
 * goes back.
 *
 * fat32_finish moves FSInfo and stage 2 to the sectors FAT32 drives
 * have them in (1 and 9), adds the backup boot sector (6) and FSInfo
 * (7), clears the rest of the reserved area - the old FATs and root
 * directory - and gives the partition a FAT32 type.  A power cut in
 * here leaves a FAT32 drive that works: the boot sector names one
 * set of reserved sectors or the other, and both are whole.
 */
#include "fsconv.h"

#define CHUNK_SECS  32u                 /* FAT sectors made at a time */
#define FSI_LEAD    0x41615252ul
#define FSI_STRUC   0x61417272ul
#define FSI_TRAIL   0xAA550000ul
#define EOC32       0x0FFFFFFFul
#define BAD32       0x0FFFFFF7ul

#define PT_FAT16S   0x04
#define PT_FAT16B   0x06
#define PT_FAT16L   0x0E
#define PT_FAT32    0x0B
#define PT_FAT32L   0x0C
#define PT_EXTENDED 0x05
#define PT_EXTENDL  0x0F
#define PT_GPT      0xEE
#define PART_OFF    0x1BE
#define PE_TYPE     4
#define PE_START    8
#define PE_LEN      16
#define PART_MAX    4

static uint32_t *hosts;                 /* old clusters holding new ones */
static uint32_t  nhosts;
static uint8_t  *pos_last;              /* a place is its directory's last */
static uint8_t  *vbuf;                  /* what was written, read back */
static uint8_t   boot_old[512];
static uint8_t   boot_new[512];
static uint8_t   fsinfo[512];
static uint8_t  *stage2;                /* STAGE2_SECS sectors */
static uint32_t  serial;                /* the new boot sector's serial */
static uint32_t  hidden;                /* ...and hidden sectors */
static int       fields_made;           /* the two worked out, once */

uint32_t hosts_needed( void )
{
    return (positions + nv.ratio - 1) / nv.ratio;
}

/* the new cluster at place "pos" in the run of directory clusters */
static uint32_t pos_clus( uint32_t pos )
{
    return new_clus( hosts[pos / nv.ratio], pos % nv.ratio );
}

static uint32_t clus32_lba( uint32_t clus )
{
    return nv.data + (clus - 2) * nv.spc;
}

/* "count" sectors written at "lba" and read back */
static void put_checked( uint32_t lba, uint32_t count, const uint8_t *buf, int kind )
{
    uint32_t done, nsec, per = SYS_MAX_XFER / vol.bps;
    int rc = write_secs( lba, count, buf, kind );

    if ( rc != 0 ) {
        disk_fail( rc, 1 );
    }
    for ( done = 0; done < count; done += nsec ) {
        nsec = count - done < per ? count - done : per;
        rc = read_secs( lba + done, nsec, vbuf );
        if ( rc != 0 ) {
            disk_fail( rc, 0 );
        }
        if ( mem_cmp( vbuf, buf + done * vol.bps, nsec * vol.bps ) != 0 ) {
            verify_fail();
        }
    }
}

/* ------------------------------------------------------------------ */
/* the directories                                                     */
/* ------------------------------------------------------------------ */

/* the free clusters past the zone that take the new directories */
static void hosts_pick( void )
{
    uint32_t clus, dir;

    nhosts = hosts_needed();
    hosts = (uint32_t *)xalloc( nhosts * sizeof( uint32_t ) );
    for ( clus = nv.zone + 1, dir = 0; clus <= vol.maxclus && dir < nhosts; clus++ ) {
        if ( cmap[clus] == 0 && fat_get( clus ) == 0 ) {
            hosts[dir++] = clus;
            cmap[clus] = CK_HOST;
        }
    }
    if ( dir < nhosts ) {
        changed_fail();
    }
    pos_last = (uint8_t *)xzalloc( positions );
    for ( dir = 0; dir < ndirs; dir++ ) {
        pos_last[dirs[dir].pos + dirs[dir].count - 1] = 1;
    }
}

static void first_set( uint8_t *ent, uint32_t clus )
{
    WR16( ent + DE_CLUSHI, clus >> 16 );
    WR16( ent + DE_CLUSLO, clus );
}

/*
 * Directory "dir", read as it lies now, and each entry made a FAT32
 * entry: "." and ".." and every subdirectory to the new places of the
 * directories they name, every file to the new cluster its data is in.
 * A deleted entry keeps the place its data was in, where that is still
 * there.  Everything is checked against what WALK.C found: a difference
 * is a drive that changed under FSCONV.
 */
static void dir_translate( uint32_t dir, uint8_t *buf )
{
    DIRINFO *info = &dirs[dir];
    uint32_t index, start, kid = 0, target;
    uint8_t *ent;

    for ( index = 0; index < info->used; index++ ) {
        ent = buf + index * DE_LEN;
        start = RD16( ent + DE_CLUSLO );
        switch ( entry_kind( ent ) ) {
        case EK_END:
            changed_fail();
            break;
        case EK_DELETED:
            target = 0;
            if ( CLUS_OK( start ) && start > nv.zone &&
                 CK_KIND( start ) != CK_BAD && CK_KIND( start ) != CK_HOST ) {
                target = new_clus( start, 0 );
            }
            first_set( ent, target );
            break;
        case EK_DOT:
            first_set( ent, pos_clus( info->pos ) );
            break;
        case EK_DOTDOT:
            first_set( ent, info->parent == 0 ? 0 : pos_clus( dirs[info->parent].pos ) );
            break;
        case EK_DIR:
            if ( kid >= info->nchild || dirs[info->child + kid].first != start ) {
                changed_fail();
            }
            first_set( ent, pos_clus( dirs[info->child + kid].pos ) );
            kid++;
            break;
        case EK_FILE:
            if ( RD32( ent + DE_SIZE ) == 0 ) {
                first_set( ent, 0 );
            } else {
                if ( !CLUS_OK( start ) || start <= nv.zone || CK_KIND( start ) != CK_FILE ) {
                    changed_fail();
                }
                first_set( ent, new_clus( start, 0 ) );
            }
            break;
        }
    }
    if ( kid != info->nchild ) {
        changed_fail();
    }
}

/* directory "dir": read, made FAT32, written to its places and read back */
static void dir_copy( uint32_t dir )
{
    DIRINFO *info = &dirs[dir];
    uint32_t bytes = info->used * DE_LEN, out = info->count * nv.bpc;
    uint32_t room, done, clus, pos, run;
    uint8_t *buf;
    int rc;

    room = (bytes + vol.bpc - 1) / vol.bpc * vol.bpc;
    if ( room < out ) {
        room = out;
    }
    buf = (uint8_t *)xalloc( room );
    if ( dir == 0 ) {
        rc = bytes ? read_secs( vol.root_sec, (bytes + vol.bps - 1) / vol.bps, buf ) : 0;
        if ( rc != 0 ) {
            disk_fail( rc, 0 );
        }
    } else {
        clus = info->first;
        for ( done = 0; done < bytes; done += vol.bpc ) {
            if ( !CLUS_OK( clus ) ) {
                changed_fail();
            }
            rc = read_secs( clus_lba( clus ), vol.spc, buf + done );
            if ( rc != 0 ) {
                disk_fail( rc, 0 );
            }
            clus = fat_get( clus );
        }
    }
    mem_set( buf + bytes, 0, room - bytes );
    dir_translate( dir, buf );

    /* the places in runs of clusters that follow each other */
    for ( pos = 0; pos < info->count; pos += run ) {
        clus = pos_clus( info->pos + pos );
        for ( run = 1; pos + run < info->count &&
                       pos_clus( info->pos + pos + run ) == clus + run; run++ ) {
        }
        put_checked( clus32_lba( clus ), run * nv.spc, buf + pos * nv.bpc, WR_DIR );
    }
    xfree( buf );
    work_add( info->count );
}

/* ------------------------------------------------------------------ */
/* the FATs                                                            */
/* ------------------------------------------------------------------ */

/*
 * FAT32 entry "clus", from the FAT16 FAT and the map.  Part j of an old
 * cluster c is the new cluster new_clus( c, j ).  A file's part runs to
 * the next part while the file has data there, its last part to where
 * the old chain went on; the parts past its end are free.  A bad
 * cluster is bad in every part.  A host's parts run through the places
 * of the directories written there.  Everything else is free: old
 * directories, the zone, clusters FAT16 had free, and the clusters
 * past the end of the FAT16 drive's last cluster.  "*hidx" follows the
 * hosts as clus goes up.
 */
static uint32_t fat32_entry( uint32_t clus, uint32_t *hidx )
{
    uint32_t off, old, part, used, next, pos;

    if ( clus == 0 ) {
        return 0x0FFFFF00ul | vol.media;
    }
    if ( clus == 1 ) {
        /* clean, and "no disk errors" as FAT16 said it */
        return (RD16( vol.fat + 2 ) & 0x4000) ? EOC32 : (EOC32 & ~0x04000000ul);
    }
    if ( clus > nv.nclus + 1 ) {
        return 0;
    }
    off = clus - 2 + nv.base;
    old = 2 + off / nv.ratio;
    part = off % nv.ratio;
    if ( old > vol.maxclus ) {
        return 0;
    }
    switch ( CK_KIND( old ) ) {
    case CK_FILE:
        used = CK_USED( old );
        if ( part + 1 < used ) {
            return clus + 1;
        }
        if ( part + 1 > used ) {
            return 0;
        }
        next = fat_get( old );
        if ( IS_EOC( next ) ) {
            return EOC32;
        }
        if ( !CLUS_OK( next ) || next <= nv.zone || CK_KIND( next ) != CK_FILE ) {
            changed_fail();
        }
        return new_clus( next, 0 );
    case CK_BAD:
        return BAD32;
    case CK_HOST:
        while ( *hidx < nhosts && hosts[*hidx] < old ) {
            (*hidx)++;
        }
        if ( *hidx < nhosts && hosts[*hidx] == old ) {
            pos = *hidx * nv.ratio + part;
            if ( pos < positions ) {
                return pos_last[pos] ? EOC32 : pos_clus( pos + 1 );
            }
        }
        return 0;
    }
    return 0;
}

static void fats_write( void )
{
    uint32_t sec, nsec, index, clus, val, hidx = 0, per = vol.bps / 4;
    uint8_t *buf = (uint8_t *)xalloc( CHUNK_SECS * vol.bps );

    nv.nfree = 0;
    nv.next_free = 0xFFFFFFFFul;
    for ( sec = 0; sec < nv.spf; sec += nsec ) {
        nsec = nv.spf - sec < CHUNK_SECS ? nv.spf - sec : CHUNK_SECS;
        for ( index = 0; index < nsec * per; index++ ) {
            clus = sec * per + index;
            val = fat32_entry( clus, &hidx );
            if ( clus >= 2 && clus <= nv.nclus + 1 && val == 0 ) {
                nv.nfree++;
                if ( nv.next_free == 0xFFFFFFFFul ) {
                    nv.next_free = clus;
                }
            }
            WR32( buf + index * 4, val );
        }
        put_checked( nv.rsvd + sec, nsec, buf, WR_FAT );
        put_checked( nv.rsvd + nv.spf + sec, nsec, buf, WR_FAT );
        work_add( nsec );
    }
    xfree( buf );
}

/* ------------------------------------------------------------------ */
/* FSInfo, stage 2, the boot sector                                    */
/* ------------------------------------------------------------------ */

static void fsinfo_make( void )
{
    mem_set( fsinfo, 0, sizeof( fsinfo ) );
    WR32( fsinfo, FSI_LEAD );
    WR32( fsinfo + 484, FSI_STRUC );
    WR32( fsinfo + 488, nv.nfree );
    WR32( fsinfo + 492, nv.next_free );
    WR32( fsinfo + 508, FSI_TRAIL );
}

static void stage2_make( void )
{
    stage2 = (uint8_t *)xzalloc( STAGE2_SECS * vol.bps );
    mem_cpy( stage2, boot_images.stage2, boot_images.stage2_len );
}

/* MAIN.C keeps the FAT16 boot sector before anything is written; the
   commit puts it back if the FAT32 one is refused */
int boot_keep( void )
{
    return read_secs( 0, 1, boot_old );
}

/*
 * The FAT32 boot sector: PM-DOS's boot code (BOOTHD.ASM built with
 * FAT32BOOT, as SYS writes it) with a BPB for the new drive, the old
 * drive's geometry, drive number, serial number and label, and where
 * FSInfo, the backup boot sector and stage 2 are.
 */
static void boot_make( uint32_t fsi, uint32_t bkboot, uint32_t s2 )
{
    uint8_t *boot = boot_new;
    const uint8_t *old = boot_old;
    uint16_t date, time;
    DRVREC rec;

    if ( !fields_made ) {
        hidden = RD32( old + 28 );
        if ( sys_drive_rec( drive, &rec ) == 0 && rec.start != 0 &&
             !(rec.flags & (DRVF_DRIVER | DRVF_IMAGE | DRVF_CDROM)) ) {
            hidden = rec.start;         /* where stage 1 finds stage 2 from */
        }
        serial = vol.serial;
        if ( !vol.has_serial ) {
            sys_get_datetime( &date, &time );   /* a drive that had none */
            serial = ((uint32_t)date << 16) | time;
        }
        fields_made = 1;
    }
    mem_cpy( boot, boot_images.fat32, 512 );
    WR16( boot + 11, vol.bps );
    boot[13] = (uint8_t)nv.spc;
    WR16( boot + 14, nv.rsvd );
    boot[16] = 2;
    WR16( boot + 17, 0 );
    WR16( boot + 19, 0 );
    boot[21] = vol.media;
    WR16( boot + 22, 0 );
    WR16( boot + 24, RD16( old + 24 ) );
    WR16( boot + 26, RD16( old + 26 ) );
    WR32( boot + 28, hidden );
    WR32( boot + 32, vol.tot_sec );
    WR32( boot + 36, nv.spf );
    WR16( boot + 40, 0 );
    WR16( boot + 42, 0 );
    WR32( boot + 44, nv.root );
    WR16( boot + 48, fsi );
    WR16( boot + 50, bkboot );
    mem_set( boot + 52, 0, 12 );
    boot[64] = old[36];
    boot[65] = 0;
    boot[66] = 0x29;
    WR32( boot + 67, serial );
    if ( old[38] == 0x29 ) {
        mem_cpy( boot + 71, old + 43, 11 );
    } else {
        mem_cpy( boot + 71, "NO NAME    ", 11 );
    }
    mem_cpy( boot + 82, "FAT32   ", 8 );
    WR32( boot + S2_FIELD, s2 );
}

/* the new boot sector read as WALK.C and the kernel read one */
static int boot_sound( void )
{
    VOLUME kept = vol;
    int ok = bpb_parse( boot_new ) == 0 && vol.fattype == 32 && vol.nclus == nv.nclus &&
             vol.data_sec == nv.data && vol.root_clus == nv.root && vol.fsinfo_sec != 0;

    vol = kept;
    return ok;
}

void fat32_make( void )
{
    uint32_t dir;

    vbuf = (uint8_t *)xalloc( SYS_MAX_XFER );
    hosts_pick();
    nv.root = pos_clus( dirs[0].pos );
    stage2_make();
    put_checked( nv.stage2, STAGE2_SECS, stage2, WR_UNKNOWN );
    for ( dir = 0; dir < ndirs; dir++ ) {
        dir_copy( dir );
    }
    fats_write();
    fsinfo_make();
    put_checked( nv.fsinfo, 1, fsinfo, WR_UNKNOWN );
}

/*
 * The boot sector that makes the drive FAT32, with FSInfo and stage 2
 * where fat32_make put them, and the drive mounted again at once.  The
 * kernel's answer is checked: anything but FAT32 and the FAT16 boot
 * sector goes back.
 */
void fat32_commit( void )
{
    uint8_t now[512];
    int rc;

    rc = read_secs( 0, 1, now );
    if ( rc != 0 ) {
        disk_fail( rc, 0 );
    }
    if ( mem_cmp( now, boot_old, 512 ) != 0 ) {
        changed_fail();
    }
    boot_make( nv.fsinfo, 0, nv.stage2 );
    if ( !boot_sound() ) {
        commit_refused();
    }
    sys_reset_drive( drive );
    rc = write_secs( 0, 1, boot_new, WR_UNKNOWN );
    if ( rc != 0 ) {
        write_secs( 0, 1, boot_old, WR_UNKNOWN );
        sys_remount( drive );
        disk_fail( rc, 1 );
    }
    sys_remount( drive );
    if ( sys_fs_width( drive ) != 32 ) {
        rc = write_secs( 0, 1, boot_old, WR_UNKNOWN );
        if ( rc != 0 ) {
            committed();                /* the FAT32 boot sector stays */
            disk_fail( rc, 1 );
        }
        sys_remount( drive );
        commit_refused();
    }
    committed();
}

/* ------------------------------------------------------------------ */
/* after the commit                                                    */
/* ------------------------------------------------------------------ */

/* "count" sectors from "lba" written with zeros */
static int zero_secs( uint32_t lba, uint32_t count )
{
    uint32_t nsec;
    int rc;

    mem_set( vbuf, 0, SYS_MAX_XFER );
    for ( ; count > 0; count -= nsec, lba += nsec ) {
        nsec = count < SYS_MAX_XFER / vol.bps ? count : SYS_MAX_XFER / vol.bps;
        rc = write_secs( lba, nsec, vbuf, WR_UNKNOWN );
        if ( rc != 0 ) {
            return rc;
        }
    }
    return 0;
}

/* a FAT16 type made a FAT32 one, as FORMAT spells it (its fm_fattype):
   0Ch past the disk's CHS reach, 0Bh inside it */
static void type_set( uint8_t *ent, const DRVREC *rec, uint32_t secs )
{
    uint32_t end = rec->start + secs, chs = sys_disk_chs( rec->bios );

    if ( ent[PE_TYPE] != PT_FAT16S && ent[PE_TYPE] != PT_FAT16B && ent[PE_TYPE] != PT_FAT16L ) {
        return;
    }
    ent[PE_TYPE] = (uint8_t)((end < rec->start || chs == 0 || end > chs) ? PT_FAT32L : PT_FAT32);
}

/*
 * The partition table entry of the drive, made a FAT32 type.  A
 * primary's is in sector 0, a logical drive's in its own link of the
 * extended chain (entry 0 counts from the link, entry 1 from the
 * container).  A GPT disk, a drive with no table (at sector 0), a file
 * or a driver's drive are left as they are, as is an entry that is not
 * a FAT16 type.  FORMAT's walk (fm_settype); failures are quiet.
 */
static void part_retype( void )
{
    DRVREC rec;
    uint8_t sec[512], *ent;
    uint32_t secs, container = 0, link, next;
    int index, links;

    if ( sys_drive_rec( drive, &rec ) != 0 || !(rec.flags & DRVF_PRESENT) ||
         (rec.flags & (DRVF_DRIVER | DRVF_IMAGE | DRVF_CDROM)) || rec.start == 0 ) {
        return;
    }
    secs = rec.secs ? rec.secs : vol.tot_sec;
    if ( sys_abs_read( rec.bios, 0, sec ) != 0 || RD16( sec + 510 ) != 0xAA55 ) {
        return;
    }
    for ( index = 0; index < PART_MAX; index++ ) {
        ent = sec + PART_OFF + index * PE_LEN;
        if ( ent[PE_TYPE] == PT_GPT ) {
            return;
        }
        if ( ent[PE_TYPE] == PT_EXTENDED || ent[PE_TYPE] == PT_EXTENDL ) {
            container = RD32( ent + PE_START );
        } else if ( ent[PE_TYPE] != 0 && RD32( ent + PE_START ) == rec.start ) {
            type_set( ent, &rec, secs );
            sys_abs_write( rec.bios, 0, sec );
            return;
        }
    }
    for ( link = container, links = 0; link != 0 && links < 64; links++ ) {
        if ( sys_abs_read( rec.bios, link, sec ) != 0 || RD16( sec + 510 ) != 0xAA55 ) {
            return;
        }
        ent = sec + PART_OFF;
        if ( ent[PE_TYPE] != 0 && RD32( ent + PE_START ) + link == rec.start ) {
            type_set( ent, &rec, secs );
            sys_abs_write( rec.bios, link, sec );
            return;
        }
        next = RD32( sec + PART_OFF + PE_LEN + PE_START );
        if ( next == 0 ) {
            return;
        }
        link = container + next;
    }
}

/*
 * The reserved sectors as a FAT32 drive has them: FSInfo at 1 and its
 * copy at 7, the boot sector's copy at 6, stage 2 at 9, all of which
 * the drive does not use until the boot sector says so; then the boot
 * sector that says so, and the drive mounted again; then everything
 * else in the reserved area cleared, the old FATs and root directory
 * and the FSInfo and stage 2 the conversion used.  Last, the partition
 * type.  A write that fails ends this with the drive FAT32 (M_LATE).
 */
void fat32_finish( void )
{
    int rc;

    boot_make( NEW_FSINFO, NEW_BKBOOT, NEW_STAGE2 );
    rc = write_secs( NEW_FSINFO, 1, fsinfo, WR_UNKNOWN );
    if ( rc == 0 ) {
        rc = write_secs( NEW_FSICOPY, 1, fsinfo, WR_UNKNOWN );
    }
    if ( rc == 0 ) {
        rc = write_secs( NEW_STAGE2, STAGE2_SECS, stage2, WR_UNKNOWN );
    }
    if ( rc == 0 ) {
        rc = write_secs( NEW_BKBOOT, 1, boot_new, WR_UNKNOWN );
    }
    if ( rc == 0 && !boot_sound() ) {
        rc = DE_GENERAL;
    }
    if ( rc == 0 ) {
        rc = write_secs( 0, 1, boot_new, WR_UNKNOWN );
    }
    if ( rc != 0 ) {
        disk_fail( rc, 1 );
    }
    sys_remount( drive );
    if ( sys_fs_width( drive ) != 32 ) {
        /* back to the boot sector that was taken */
        boot_make( nv.fsinfo, 0, nv.stage2 );
        write_secs( 0, 1, boot_new, WR_UNKNOWN );
        sys_remount( drive );
        commit_refused();
    }
    rc = zero_secs( 2, NEW_BKBOOT - 2 );
    if ( rc == 0 ) {
        rc = zero_secs( NEW_FSICOPY + 1, NEW_STAGE2 - NEW_FSICOPY - 1 );
    }
    if ( rc == 0 ) {
        rc = zero_secs( NEW_STAGE2 + STAGE2_SECS, nv.rsvd - NEW_STAGE2 - STAGE2_SECS );
    }
    if ( rc != 0 ) {
        disk_fail( rc, 1 );
    }
    part_retype();
    sys_reset_drive( drive );
    work_add( 1 );
}

/* what fat32_make held */
void newfat_free( void )
{
    xfree( hosts );
    hosts = NULL;
    xfree( pos_last );
    pos_last = NULL;
    xfree( vbuf );
    vbuf = NULL;
    xfree( stage2 );
    stage2 = NULL;
}
