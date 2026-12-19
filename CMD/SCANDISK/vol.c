/*
 * VOL.C - SCANDISK's own part of a volume; the BPB, the sectors, the
 * FAT's entries and directories in memory are CMD\LIB\FATVOL.C's and
 * FATDIR.C's, which CHKDSK, DEFRAG and LABEL use too.  Here: the drive
 * opened, the working FAT loaded from a copy, the copies compared and
 * made one, the FSInfo count.  CHKDSK's FAT.C, changed in the one way
 * that matters:
 *
 * NOTHING IS CORRECTED IN MEMORY THAT IS NOT GOING TO THE DISK.  CHKDSK
 * puts its corrections into the FAT it holds whether or not it may
 * write, and works the rest of its report out from that.  ScanDisk asks
 * about each problem, and "Don't Fix It" has to leave the disk AND the
 * rest of the check with the volume as it is - so the FAT held here is
 * the disk's, a repair changes it and fat_commit() writes exactly the
 * sectors that repair touched, to every copy the volume keeps.  A
 * check can therefore be left at any point between two repairs.
 *
 * EVERY WRITE GOES THROUGH write_secs(), which hands the Undo file what
 * is about to be written over before it writes (undo_hook, UNDO.C).
 *
 * SDBAD=X:n[,n...] in the environment makes those sectors of drive X:
 * fail to read and write.  It is how the tests have a bad sector to
 * find; there is no other way to give DOSBox-X or 86Box one.
 */
#include "scandisk.h"

/* a FAT32 FAT's window: blocks held before one is used again */
#define FW_CLEAN    64u

/* ------------------------------------------------------------------ */
/* the volume                                                          */
/* ------------------------------------------------------------------ */

/* every write but one into a cluster nothing used (WR_NOUNDO) */
static void undo_hook( uint32_t lba, uint32_t count, const void *buf, int kind )
{
    if ( !(kind & WR_NOUNDO) ) {
        undo_note( lba, count, buf );
    }
}

int drive_open( int drive )
{
    bad_load( "SDBAD", drive );
    xfer_note = undo_hook;
#ifdef HOSTBUILD
    return vol_open( drive, FV_CLEAR );
#else
    /* the system describes every FAT volume it has mounted; without
       that the size it transfers sectors in is not known */
    return vol_open( drive, FV_CLEAR | FV_NEED_DPB );
#endif
}

void vol_close( void )
{
    fat_drop();
    xfree( vol.map );
    vol.map = NULL;
}

/* ------------------------------------------------------------------ */
/* the file allocation table                                           */
/* ------------------------------------------------------------------ */

/* check_fats() read this copy through once already, so a block of it
   that will not read now is a disk that has changed under ScanDisk */
static void fat_lost( unsigned int copy )
{
    (void)copy;
    log_line( "A file allocation table of drive %c: stopped answering.", 'A' + vol.drive );
    scan_quit( Q_DRIVE );
}

/* A FAT12 or FAT16 FAT is held whole, with a flag for each of its
   sectors that a repair has changed; a FAT32 FAT is read through the
   window, a block at a time as it is asked about.  fat_commit() after
   each repair is what keeps the window's changed blocks few. */
int fat_load( unsigned int copy )
{
    fat_drop();
    fat_extent();
    fat_use_window( FW_CLEAN, copy, fat_lost );
    if ( vol.fattype == 32 ) {
        return 0;                               /* a block at a time, as asked */
    }
    fat_whole( 1 );
    return read_secs( vol.rsvd + copy * vol.fatsz, vol.fatbytes / vol.bps, vol.fat ) != 0 ? -1 : 0;
}

/* Entry 1 is not a cluster's: its top bits are the "shut down cleanly"
   and "no disk errors" flags, which the kernel turns off and on as the
   volume is written to.  Two copies that differ only there are the
   same FAT, so both get the bits set before they are compared. */
static void flags_mask( uint8_t *piece, uint32_t off )
{
    if ( off != 0 ) {
        return;
    }
    if ( vol.fattype == 16 ) {
        piece[3] |= 0xC0;
    } else if ( vol.fattype == 32 ) {
        piece[7] |= 0x0C;
    }
}

/* entries of a piece of FAT that point at nothing a chain could hold */
static unsigned int count_invalid( const uint8_t *piece, uint32_t off, uint32_t len )
{
    uint32_t clus, last, val;
    unsigned int bad = 0;

    if ( vol.fattype == 12 ) {
        for ( clus = 2; clus <= vol.maxclus; clus++ ) {
            val = piece[clus + (clus >> 1)] | ((uint32_t)piece[clus + (clus >> 1) + 1] << 8);
            val = (clus & 1) ? val >> 4 : val & 0xFFF;
            if ( val != 0 && val < vol.bad_val && !CLUS_OK( val ) ) {
                bad++;
            }
        }
        return bad;
    }
    clus = off / (uint32_t)(vol.fattype / 8);
    last = (off + len) / (uint32_t)(vol.fattype / 8);
    for ( ; clus < last && clus <= vol.maxclus; clus++, piece += vol.fattype / 8 ) {
        if ( clus < 2 ) {
            continue;
        }
        val = vol.fattype == 16 ? RD16( piece ) : RD32( piece ) & 0x0FFFFFFFul;
        if ( val != 0 && val < vol.bad_val && !CLUS_OK( val ) ) {
            bad++;
        }
    }
    return bad;
}

/*
 * Every copy read through, a piece at a time, and each compared with
 * the first: how many sectors differ, which copies will not read, and
 * how many entries of each point nowhere - which is how the better of
 * two that disagree is told.  A FAT12 FAT is one piece, because its
 * entries do not end where sectors do.
 */
int fat_compare( FATSTAT stat[], uint32_t *differing )
{
    uint32_t piece, off, len, sec, nsec;
    unsigned int copy;
    uint8_t *base, *other;
    int base_ok;

    fat_extent();
    piece = vol.fattype == 12 ? vol.fatbytes : FW_BLOCK;
    base = (uint8_t *)try_alloc( piece + 2 );
    other = (uint8_t *)try_alloc( piece + 2 );
    if ( base == NULL || other == NULL ) {
        out_of_memory();
    }
    *differing = 0;
    for ( copy = 0; copy < vol.nfats; copy++ ) {
        stat[copy].unreadable = 0;
        stat[copy].invalid = 0;
    }
    for ( off = 0; off < vol.fatbytes; off += piece ) {
        len = vol.fatbytes - off < piece ? vol.fatbytes - off : piece;
        nsec = len / vol.bps;
        base_ok = 0;
        for ( copy = 0; copy < vol.nfats; copy++ ) {
            uint8_t *buf = base_ok ? other : base;

            if ( !fat_copy_kept( copy ) ) {
                continue;
            }
            buf[len] = buf[len + 1] = 0;
            if ( read_secs( vol.rsvd + copy * vol.fatsz + off / vol.bps, nsec, buf ) != 0 ) {
                stat[copy].unreadable = 1;
                continue;
            }
            stat[copy].invalid += count_invalid( buf, off, len );
            flags_mask( buf, off );
            if ( !base_ok ) {
                base_ok = 1;
                continue;
            }
            for ( sec = 0; sec < nsec; sec++ ) {
                if ( mem_cmp( base + sec * vol.bps, other + sec * vol.bps, vol.bps ) != 0 ) {
                    (*differing)++;
                }
            }
        }
        fe_progress( off + len, vol.fatbytes );
    }
    xfree( other );
    xfree( base );
    return 0;
}

/* Every copy made the same as the working FAT: only the sectors that
   differ are written, so the Undo file keeps only those. */
int fat_rewrite( void )
{
    uint32_t piece = vol.fattype == 12 ? vol.fatbytes : FW_BLOCK;
    uint32_t off, len, sec, nsec, lba;
    unsigned int copy;
    HOLD *hold = hold_new();
    uint8_t *mine, *theirs;
    int bad = 0, same;

    mine = (uint8_t *)hold_alloc( hold, 0, piece );
    theirs = (uint8_t *)hold_alloc( hold, 1, piece );
    for ( off = 0; off < vol.fatbytes; off += piece ) {
        len = vol.fatbytes - off < piece ? vol.fatbytes - off : piece;
        nsec = len / vol.bps;
        for ( copy = 0; copy < vol.nfats; copy++ ) {
            if ( !fat_copy_kept( copy ) ) {
                continue;
            }
            for ( sec = 0; sec < nsec; sec++ ) {
                lba = vol.rsvd + copy * vol.fatsz + off / vol.bps + sec;
                mem_cpy( mine, fat_piece( off ) + sec * vol.bps, vol.bps );
                same = 0;
                if ( read_secs( lba, 1, theirs ) == 0 ) {
                    if ( off == 0 && sec == 0 ) {
                        /* the flags stay as that copy has them */
                        if ( vol.fattype == 16 ) {
                            mine[3] = theirs[3];
                        } else if ( vol.fattype == 32 ) {
                            mine[7] = theirs[7];
                        }
                    }
                    same = mem_cmp( mine, theirs, vol.bps ) == 0;
                }
                if ( !same && write_secs( lba, 1, mine, WR_FAT ) != 0 ) {
                    bad = 1;
                }
            }
        }
        scan_tick();
    }
    hold_end( hold );
    return bad ? -1 : 0;
}

/* FAT32: keep the FSInfo free cluster count honest after a repair */
void fsinfo_update( uint32_t free_clusters )
{
    HOLD *hold;
    uint8_t *fsi;

    if ( !fsinfo_kept() ) {
        return;
    }
    hold = hold_new();
    fsi = (uint8_t *)hold_alloc( hold, 0, vol.bps );
    fsinfo_set( fsi, free_clusters, NULL );
    hold_end( hold );
}
