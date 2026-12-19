/*
 * VOL.C - DEFRAG's own part of a volume; the BPB, the sectors and the
 * FAT's entries are CMD\LIB\FATVOL.C's, which CHKDSK, SCANDISK and LABEL
 * use too.  Here: the drive opened, the FAT loaded and compared with
 * its other copies, the FSInfo sector, and directories read into memory
 * DEFRAG's way.  What follows from what DEFRAG does with a drive:
 *
 * THE WHOLE FAT IS IN MEMORY, whatever its size.  ScanDisk reads a
 * FAT32 FAT through a window, because it looks at most of it once;
 * DEFRAG asks about clusters all over the drive for every file it
 * moves, and a window would be reading the same blocks for ever.  Four
 * bytes a cluster, and a flag for each sector a move has changed, so
 * that fat_commit() writes those sectors and no others.
 *
 * THERE IS NO UNDO FILE.  A move is put on the disk in an order that
 * leaves every file whole wherever it is stopped (MOVE.C), which is the
 * only kind of undo a program that rewrites a whole drive can have.
 *
 * DFBAD=X:n[,n...] in the environment makes those sectors of drive X:
 * fail to read and write.  It is how the tests have a bad sector to
 * meet; there is no other way to give DOSBox-X or 86Box one.
 */
#include "defrag.h"

int drive_open( int drive )
{
    bad_load( "DFBAD", drive );
#ifdef HOSTBUILD
    return vol_open( drive, FV_CLEAR );
#else
    /* every FAT volume the kernel has mounted answers 7302h; without
       it there is no sector size to hold the boot sector's to */
    return vol_open( drive, FV_CLEAR | FV_NEED_DPB );
#endif
}

/* ------------------------------------------------------------------ */
/* the file allocation table                                           */
/* ------------------------------------------------------------------ */

/*
 * Entry 1 is not a cluster's: its top bits are the "shut down cleanly"
 * and "no disk errors" flags.  The kernel turns the first of them off
 * before the first sector is written behind its back, and on again at
 * the next commit point when nothing is owed - and after each write
 * that lands on the flag it reads the flag back, and turns it off once
 * more if what was written had it on.  So the copy in memory has it
 * off from the start, where the kernel keeps the flag at all: the
 * first sector of the FAT is the one a move near the front of the
 * drive rewrites again and again.
 */
static void flag_off( void )
{
    if ( !(sys_vol_flags( vol.drive ) & VLS_KEPT) ) {
        return;
    }
    if ( vol.fattype == 16 ) {
        vol.fat[3] &= 0x7F;
    } else if ( vol.fattype == 32 ) {
        vol.fat[7] &= 0xF7;
    }
}

/* the FAT held whole, from the copy in use, with a flag for each sector
   a move changes (fat_commit) */
int fat_load( void )
{
    unsigned int copy = vol.mirror ? 0 : vol.active_fat;

    fat_drop();
    fat_extent();
    fat_whole( 1 );
    if ( read_secs( vol.rsvd + copy * vol.fatsz, vol.fatbytes / vol.bps, vol.fat ) != 0 ) {
        return -1;
    }
    flag_off();
    return 0;
}

/* The other copies, a piece at a time, against the one in memory: how
   many sectors of them say something else.  The flags of entry 1 are
   not part of what a FAT says. */
uint32_t fat_differing( void )
{
    uint32_t     piece = 16384u - 16384u % vol.bps, off, len, sec, nsec, differing = 0;
    unsigned int copy, loaded = vol.mirror ? 0 : vol.active_fat;
    uint8_t *other, *mine = (uint8_t *)xalloc( vol.bps );

    other = (uint8_t *)xalloc( piece );
    for ( copy = 0; copy < vol.nfats; copy++ ) {
        if ( !fat_copy_kept( copy ) || copy == loaded ) {
            continue;
        }
        for ( off = 0; off < vol.fatbytes; off += piece ) {
            len = vol.fatbytes - off < piece ? vol.fatbytes - off : piece;
            nsec = len / vol.bps;
            if ( read_secs( vol.rsvd + copy * vol.fatsz + off / vol.bps, nsec, other ) != 0 ) {
                differing += nsec;
                continue;
            }
            for ( sec = 0; sec < nsec; sec++ ) {
                mem_cpy( mine, vol.fat + off + sec * vol.bps, vol.bps );
                if ( off == 0 && sec == 0 ) {
                    if ( vol.fattype == 16 ) {
                        mine[3] = other[3];
                    } else if ( vol.fattype == 32 ) {
                        mine[7] = other[7];
                    }
                }
                if ( mem_cmp( mine, other + sec * vol.bps, vol.bps ) != 0 ) {
                    differing++;
                }
            }
        }
    }
    xfree( other );
    xfree( mine );
    return differing;
}

/* FAT32: the FSInfo sector's count of free clusters, and where a search
   for one might start - a drive that has been packed has them all
   behind its last file */
void fsinfo_update( uint32_t free_clusters, uint32_t next_free )
{
    uint8_t *fsi;

    if ( !fsinfo_kept() ) {
        return;
    }
    fsi = (uint8_t *)xalloc( vol.bps );
    fsinfo_set( fsi, free_clusters, &next_free );
    xfree( fsi );
}

/* ------------------------------------------------------------------ */
/* directory buffers                                                   */
/* ------------------------------------------------------------------ */

/* DIRECTORIES ARE HELD AS FAR AS THEIR END MARK.  Nothing past it is
   ever looked at, and a directory is a whole number of clusters however
   few entries it has: kept whole, a thousand directories of 32K
   clusters would take 32MB of memory for what is mostly empty.  The
   rest of a directory's sectors is read only when the directory is
   written whole, moved or put in order where it lies (DIRS.C:
   dir_whole), and let go again afterwards - so what is written is what
   it always was, the sectors past the end mark as the disk has them. */

uint32_t dir_read_rest( const DIRBUF *dir, unsigned int from, uint8_t *image )
{
    unsigned int index, run, part = from % vol.spc;

    index = from / vol.spc;
    if ( part != 0 && index < dir->clus.count ) {
        /* the rest of the cluster "from" is in */
        if ( read_secs( clus_lba( dir->clus.items[index] ) + part, vol.spc - part,
                        image + from * vol.bps ) != 0 ) {
            return dir->clus.items[index];
        }
        index++;
    }
    /* whole clusters, one read for each run of them that lie one after
       another on the disk */
    for ( ; index < dir->clus.count; index += run ) {
        for ( run = 1; index + run < dir->clus.count &&
                       dir->clus.items[index + run] == dir->clus.items[index] + run; run++ ) {
        }
        if ( read_secs( clus_lba( dir->clus.items[index] ), run * vol.spc,
                        image + index * vol.bpc ) != 0 ) {
            return dir->clus.items[index];
        }
    }
    return 0;
}

/* the entries held up to the end of the sector with the end mark: all
   of them when there is none */
static unsigned int live_ents( const DIRBUF *dir )
{
    unsigned int per = vol.bps / 32, idx;

    for ( idx = 0; idx < dir->nent && dir->data[idx * 32] != 0; idx++ ) {
    }
    return idx < dir->nent ? (idx / per + 1) * per : dir->nent;
}

/* only the first "keep" entries held, in a block of their size - or in
   the larger one still, when memory has no other */
static void hold_only( DIRBUF *dir, unsigned int keep )
{
    uint8_t *data = (uint8_t *)try_alloc( keep * 32 );

    if ( data != NULL ) {
        mem_cpy( data, dir->data, keep * 32 );
        xfree( dir->data );
        dir->data = data;
    }
    dir->nent = keep;
}

void dir_drop_rest( DIRBUF *dir )
{
    unsigned int keep;

    if ( dir->fixed_root ) {
        return;
    }
    keep = live_ents( dir );
    if ( keep < dir->nent ) {
        hold_only( dir, keep );
    }
}

uint32_t dir_load_rest( DIRBUF *dir )
{
    uint8_t *data;
    uint32_t bad;

    if ( dir->nent >= dir->cap ) {
        return 0;
    }
    data = (uint8_t *)xalloc( dir->cap * 32 );
    mem_cpy( data, dir->data, dir->nent * 32 );
    bad = dir_read_rest( dir, dir->nent / (vol.bps / 32), data );
    if ( bad != 0 ) {
        xfree( data );
        return bad;
    }
    xfree( dir->data );
    dir->data = data;
    dir->nent = dir->cap;
    return 0;
}

/* A directory read cluster after cluster up to the one with its end
   mark, then held as far as the end mark */
int dir_hold_list( DIRBUF *dir, const U32LIST *clus )
{
    unsigned int index, nclus = clus->count, per_clus = vol.bpc / 32, room = 0, idx, keep;
    uint8_t *grown;

    mem_set( dir, 0, sizeof( *dir ) );
    if ( nclus > MAX_DIR_BYTES / vol.bpc ) {
        nclus = MAX_DIR_BYTES / vol.bpc;
    }
    for ( index = 0; index < nclus; index++ ) {
        list_add( &dir->clus, clus->items[index] );
    }
    dir->cap = nclus * per_clus;
    if ( nclus == 0 ) {
        dir->data = (uint8_t *)try_alloc( 32 );
        if ( dir->data == NULL ) {
            out_of_memory();
        }
        return 0;
    }
    for ( index = 0; index < nclus; index++ ) {
        if ( index == room ) {
            /* room for twice as many clusters, or all of them */
            room = room ? room * 2 : 1;
            if ( room > nclus ) {
                room = nclus;
            }
            grown = (uint8_t *)try_alloc( room * vol.bpc );
            if ( grown == NULL ) {
                out_of_memory();
            }
            if ( dir->data != NULL ) {
                mem_cpy( grown, dir->data, index * vol.bpc );
                xfree( dir->data );
            }
            dir->data = grown;
        }
        if ( read_secs( clus_lba( clus->items[index] ), vol.spc,
                        dir->data + index * vol.bpc ) != 0 ) {
            return -1;
        }
        dir->nent = (index + 1) * per_clus;
        for ( idx = index * per_clus; idx < dir->nent && dir->data[idx * 32] != 0; idx++ ) {
        }
        if ( idx < dir->nent ) {
            break;                      /* the end mark */
        }
    }
    keep = live_ents( dir );
    if ( keep < room * per_clus ) {
        hold_only( dir, keep );
    }
    return 0;
}

/* the FAT12/16 root: the sectors between the FATs and the clusters */
int dir_hold_root( DIRBUF *dir )
{
    mem_set( dir, 0, sizeof( *dir ) );
    dir->fixed_root = 1;
    dir->nent = dir->cap = vol.root_ents;
    dir->data = (uint8_t *)try_alloc( vol.root_secs ? vol.root_secs * vol.bps : 32 );
    if ( dir->data == NULL ) {
        out_of_memory();
    }
    return read_secs( vol.root_sec, vol.root_secs, dir->data ) != 0 ? -1 : 0;
}

/* one sector of a directory out of "image", which is laid out as the
   directory's own copy is but need not be it */
int dir_write_sec( DIRBUF *dir, const uint8_t *image, unsigned int sec )
{
    uint32_t lba, per = vol.spc;

    if ( dir->fixed_root ) {
        lba = vol.root_sec + sec;
    } else {
        lba = clus_lba( dir->clus.items[sec / per] ) + sec % per;
    }
    return write_secs( lba, 1, image + sec * vol.bps, WR_DIR ) != 0 ? -1 : 0;
}

/* The whole directory, where it is, from its first sector to its last.
   That order matters: see DIRS.C.  Only a directory held whole is
   written whole (DIRS.C: dir_arrange). */
int dir_write_all( DIRBUF *dir )
{
    unsigned int index;

    if ( dir->fixed_root ) {
        return write_secs( vol.root_sec, vol.root_secs, dir->data, WR_DIR ) != 0 ? -1 : 0;
    }
    if ( dir->nent < dir->cap ) {
        return -1;
    }
    for ( index = 0; index < dir->clus.count; index++ ) {
        if ( write_secs( clus_lba( dir->clus.items[index] ), vol.spc,
                         dir->data + index * vol.bpc, WR_DIR ) != 0 ) {
            return -1;
        }
    }
    return 0;
}

