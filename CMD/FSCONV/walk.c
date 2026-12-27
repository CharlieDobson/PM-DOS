/*
 * WALK.C - the drive read before anything is written: the FAT, held
 * whole and checked against its copies; the FAT32 layout worked out
 * from the BPB; and every directory walked, every chain followed and
 * claimed, so that the conversion starts from a drive with no errors
 * in it.  Anything wrong - a chain into a free or bad cluster, two
 * files with one cluster, a file shorter or longer than its chain, a
 * cluster nothing claims - stops FSCONV here and SCANDISK is asked for.
 * Nothing on the drive has been changed by then.
 */
#include "fsconv.h"
#define FATFIT_NO_FAT12
#include "fatfit.h"

NEWVOL    nv;
uint8_t  *cmap;
DIRINFO  *dirs;
uint32_t  ndirs;
ZONEREF  *zone;
uint32_t  in_zone;
uint32_t  positions;

static unsigned int dirs_cap;
static uint8_t     *cbuf;               /* one old cluster */

/* ------------------------------------------------------------------ */
/* entries                                                             */
/* ------------------------------------------------------------------ */

int entry_kind( const uint8_t *ent )
{
    if ( ent[0] == 0 ) {
        return EK_END;
    }
    if ( IS_LFN( ent ) ) {
        return EK_LFN;                  /* deleted ones too */
    }
    if ( ent[DE_ATTR] & A_VOLID ) {
        return EK_LABEL;
    }
    if ( ent[0] == DEL_MARK ) {
        return EK_DELETED;
    }
    switch ( sfn_is_dot( ent ) ) {
    case 1:
        return EK_DOT;
    case 2:
        return EK_DOTDOT;
    }
    return (ent[DE_ATTR] & A_DIR) ? EK_DIR : EK_FILE;
}

/* ------------------------------------------------------------------ */
/* the FAT                                                             */
/* ------------------------------------------------------------------ */

/*
 * The FAT held whole, from the first copy; MOVE.C writes the sector of
 * each change itself, to every copy.  Every other copy must say the same,
 * but for entry 1, whose top bits are flags the kernel keeps.  Where the
 * kernel keeps the clean-shutdown flag it turns the flag off before the
 * first write and on again when the program ends, so the copy in memory
 * has the flag off from the start: a FAT write of the first sector then
 * leaves it as the kernel has it (DEFRAG's way, its VOL.C).
 */
void fat16_load( void )
{
    uint32_t nsec, piece, off, len, copy;
    uint8_t *other;
    int rc;

    fat_extent();
    fat_whole( 0 );
    nsec = vol.fatbytes / vol.bps;
    rc = read_secs( vol.rsvd, nsec, vol.fat );
    if ( rc != 0 ) {
        disk_fail( rc, 0 );
    }
    piece = 32768u;
    other = (uint8_t *)xalloc( piece );
    for ( copy = 1; copy < vol.nfats; copy++ ) {
        for ( off = 0; off < vol.fatbytes; off += len ) {
            len = vol.fatbytes - off < piece ? vol.fatbytes - off : piece;
            rc = read_secs( vol.rsvd + copy * vol.fatsz + off / vol.bps, len / vol.bps, other );
            if ( rc != 0 ) {
                disk_fail( rc, 0 );
            }
            if ( off == 0 ) {
                other[2] = vol.fat[2];
                other[3] = vol.fat[3];
            }
            if ( mem_cmp( other, vol.fat + off, len ) != 0 ) {
                xfree( other );
                tree_fail_fats();
            }
        }
    }
    xfree( other );
    if ( flag_kept ) {
        vol.fat[3] &= 0x7F;
    }
}

/* ------------------------------------------------------------------ */
/* the FAT32 layout                                                    */
/* ------------------------------------------------------------------ */

/* sectors per cluster as FORMAT gives a FAT32 drive (INC\FATNEW.INC) */
static uint32_t spc_for( uint32_t total )
{
    if ( total <= 16777216ul ) {
        return 8;
    }
    if ( total <= 33554432ul ) {
        return 16;
    }
    if ( total <= 67108864ul ) {
        return 32;
    }
    return 64;
}

/*
 * The FAT32 drive, worked out from the FAT16 BPB.  The reserved area
 * runs to past the end of the FAT16 root directory, with room for an
 * FSInfo sector and stage 2 after it while the conversion is under way
 * (they move to sectors 1 and 9 at the end), and then as many sectors
 * more as put cluster 2 on an old cluster boundary.  The old clusters
 * from 2 to nv.zone are where the new FATs go.
 */
int plan_layout( void )
{
    uint32_t d16 = vol.data_sec, total = vol.tot_sec, spc = spc_for( total );
    uint32_t rsvd_min, nclus, spf, pad, room;

    if ( vol.spc < spc || vol.spc % spc != 0 ) {
        return -1;
    }
    rsvd_min = d16 + 1 + STAGE2_SECS;
    if ( rsvd_min >= total ) {
        return -1;
    }
    nclus = fat_fit( total - rsvd_min, spc, FF_FAT32, &spf );
    pad = (d16 % spc + spc - (rsvd_min + 2 * spf) % spc) % spc;
    nv.spc = spc;
    nv.bpc = spc * vol.bps;
    nv.ratio = vol.spc / spc;
    nv.rsvd = rsvd_min + pad;
    nv.spf = spf;
    nv.data = nv.rsvd + 2 * spf;
    if ( nv.rsvd > 0xFFFFu || nv.data >= total ) {
        return -1;
    }
    nv.nclus = (total - nv.data) / spc;
    /* fat_fit sized the FAT for at least this many clusters; the kernel
       decides FAT32 by the count */
    if ( nv.nclus > nclus || nv.nclus < FAT32_MINCLUS || nv.nclus > 0x0FFFFFF5ul ||
         (nv.nclus + 2) > spf * (vol.bps / 4) ) {
        return -1;
    }
    room = nv.data - d16;
    if ( room % spc != 0 ) {
        return -1;
    }
    nv.base = room / spc;
    nv.zone = 1 + (room + vol.spc - 1) / vol.spc;
    if ( nv.zone >= vol.maxclus ) {
        return -1;
    }
    nv.fsinfo = d16;
    nv.stage2 = d16 + 1;
    zone = (ZONEREF *)xzalloc( (nv.zone - 1) * sizeof( ZONEREF ) );
    return 0;
}

/* where part "part" of old cluster "old" (past the zone) is on FAT32 */
uint32_t new_clus( uint32_t old, uint32_t part )
{
    return 2 + (old - 2) * nv.ratio + part - nv.base;
}

/* ------------------------------------------------------------------ */
/* the directories                                                     */
/* ------------------------------------------------------------------ */

static void claim( uint32_t clus, int kind, uint32_t used )
{
    cmap[clus] = (uint8_t)(kind | (used << CK_USE_SHIFT));
}

static void zone_note( uint32_t clus, uint32_t prev, uint32_t dir, uint32_t ent, uint32_t self )
{
    ZONEREF *ref = &zone[clus - 2];

    ref->prev = prev;
    ref->dir = dir;
    ref->ent = ent;
    ref->self = self;
}

/* the sector entry "ent" of directory "dir" is in, the directory as it
   lies now: 0, or -1 when the chain is too short */
int chain_sector( uint32_t dir, uint32_t ent, uint32_t *lba )
{
    uint32_t off = ent * DE_LEN, clus, hops;

    if ( dir == 0 ) {
        if ( off >= vol.root_secs * vol.bps ) {
            return -1;
        }
        *lba = vol.root_sec + off / vol.bps;
        return 0;
    }
    clus = dirs[dir].first;
    for ( hops = off / vol.bpc; hops > 0; hops-- ) {
        if ( !CLUS_OK( clus ) ) {
            return -1;
        }
        clus = fat_get( clus );
    }
    if ( !CLUS_OK( clus ) ) {
        return -1;
    }
    *lba = clus_lba( clus ) + (off % vol.bpc) / vol.bps;
    return 0;
}

/* A file's chain, claimed: as many clusters as the size needs, the
   last one ending the chain.  How much of each cluster the file uses,
   in FAT32 clusters, goes into the map. */
static void file_claim( uint32_t dir, uint32_t ent, uint32_t first, uint32_t size )
{
    uint32_t count = size / vol.bpc + (size % vol.bpc != 0);
    uint32_t clus = first, prev = 0, next, index, rem, used;

    if ( count == 0 && first != 0 ) {
        tree_fail();
    }
    for ( index = 0; index < count; index++ ) {
        if ( !CLUS_OK( clus ) || cmap[clus] != 0 ) {
            tree_fail();
        }
        next = fat_get( clus );
        if ( next == 0 || next == vol.bad_val ) {
            tree_fail();
        }
        if ( index + 1 < count ) {
            if ( !CLUS_OK( next ) ) {
                tree_fail();
            }
            used = nv.ratio;
        } else {
            if ( !IS_EOC( next ) ) {
                tree_fail();
            }
            rem = size - index * vol.bpc;
            used = rem / nv.bpc + (rem % nv.bpc != 0);
        }
        claim( clus, CK_FILE, used );
        if ( clus <= nv.zone ) {
            zone_note( clus, prev, dir, ent, 0 );
        }
        prev = clus;
        clus = next;
    }
}

/* One entry of directory "dir": a file's chain claimed, a subdirectory
   added to dirs[] (its chain is claimed when its turn comes) */
static void entry_take( uint32_t dir, uint32_t index, const uint8_t *ent )
{
    uint32_t first = RD16( ent + DE_CLUSLO );

    switch ( entry_kind( ent ) ) {
    case EK_DOT:
    case EK_DOTDOT:
        if ( dir == 0 ) {
            tree_fail();
        }
        break;
    case EK_FILE:
        file_claim( dir, index, first, RD32( ent + DE_SIZE ) );
        break;
    case EK_DIR:
        if ( !CLUS_OK( first ) ) {
            tree_fail();
        }
        if ( ndirs == dirs_cap ) {
            dirs = (DIRINFO *)vec_xgrow( dirs, ndirs, &dirs_cap, sizeof( DIRINFO ), 64 );
        }
        mem_set( &dirs[ndirs], 0, sizeof( DIRINFO ) );
        dirs[ndirs].first = first;
        dirs[ndirs].parent = dir;
        dirs[dir].nchild++;
        if ( first <= nv.zone ) {
            zone_note( first, 0, dir, index, ndirs + 1 );
        }
        ndirs++;
        break;
    }
}

/* the entries of one piece of directory "dir", from entry "*index" on,
   until the end mark: 1 once that has been met */
static int entries_take( uint32_t dir, const uint8_t *buf, uint32_t bytes, uint32_t *index )
{
    uint32_t off;

    for ( off = 0; off < bytes; off += DE_LEN ) {
        if ( buf[off] == 0 ) {
            dirs[dir].used = *index;
            return 1;
        }
        entry_take( dir, *index, buf + off );
        (*index)++;
    }
    dirs[dir].used = *index;
    return 0;
}

static void root_walk( void )
{
    uint32_t done = 0, nsec, per = vol.bpc / vol.bps, index = 0;
    int rc;

    while ( done < vol.root_secs ) {
        nsec = vol.root_secs - done < per ? vol.root_secs - done : per;
        rc = read_secs( vol.root_sec + done, nsec, cbuf );
        if ( rc != 0 ) {
            disk_fail( rc, 0 );
        }
        if ( entries_take( 0, cbuf, nsec * vol.bps, &index ) ) {
            return;
        }
        done += nsec;
    }
}

/* a subdirectory's chain, claimed, and its entries read */
static void dir_walk( uint32_t dir )
{
    uint32_t clus = dirs[dir].first, prev = 0, next, length = 0, index = 0;
    int ended = 0, rc;

    for ( ;; ) {
        if ( !CLUS_OK( clus ) || cmap[clus] != 0 ) {
            tree_fail();
        }
        next = fat_get( clus );
        if ( next == 0 || next == vol.bad_val || (!IS_EOC( next ) && !CLUS_OK( next )) ) {
            tree_fail();
        }
        claim( clus, CK_DIR, 0 );
        if ( clus <= nv.zone && prev != 0 ) {
            zone_note( clus, prev, 0, 0, 0 );
        }
        length++;
        if ( length > MAX_DIR_BYTES / vol.bpc ) {
            tree_fail();
        }
        if ( !ended ) {
            rc = read_secs( clus_lba( clus ), vol.spc, cbuf );
            if ( rc != 0 ) {
                disk_fail( rc, 0 );
            }
            ended = entries_take( dir, cbuf, vol.bpc, &index );
        }
        if ( IS_EOC( next ) ) {
            break;
        }
        prev = clus;
        clus = next;
    }
}

/*
 * Every directory, a level at a time from the root, so that the
 * subdirectories of one directory sit together in dirs[], in the order
 * of their entries.  Then every cluster the FAT gives to something must
 * have been claimed, and the bad ones are marked.  Last, where each
 * directory's FAT32 copy goes: its places in the run of new directory
 * clusters, as many as its entries fill.
 */
void tree_read( void )
{
    uint32_t dir, clus, val, pos;

    cmap = (uint8_t *)xzalloc( vol.maxclus + 1 );
    cbuf = (uint8_t *)xalloc( vol.bpc );
    dirs = (DIRINFO *)vec_xgrow( NULL, 0, &dirs_cap, sizeof( DIRINFO ), 64 );
    mem_set( &dirs[0], 0, sizeof( DIRINFO ) );
    ndirs = 1;
    for ( dir = 0; dir < ndirs; dir++ ) {
        if ( sys_break_take() ) {
            finish( EX_NOTHING );
        }
        dirs[dir].child = ndirs;
        if ( dir == 0 ) {
            root_walk();
        } else {
            dir_walk( dir );
        }
    }
    xfree( cbuf );
    cbuf = NULL;

    in_zone = 0;
    for ( clus = 2; clus <= vol.maxclus; clus++ ) {
        val = fat_get( clus );
        if ( val == vol.bad_val ) {
            claim( clus, CK_BAD, 0 );
            if ( clus <= nv.zone ) {
                zone_bad_fail();
            }
        } else if ( val != 0 && cmap[clus] == 0 ) {
            tree_fail();                /* lost: allocated, claimed by nothing */
        }
        if ( clus <= nv.zone && cmap[clus] != 0 ) {
            in_zone++;
        }
    }

    pos = 0;
    for ( dir = 0; dir < ndirs; dir++ ) {
        dirs[dir].pos = pos;
        dirs[dir].count = (dirs[dir].used * DE_LEN + nv.bpc - 1) / nv.bpc;
        if ( dirs[dir].count == 0 ) {
            dirs[dir].count = 1;
        }
        pos += dirs[dir].count;
    }
    positions = pos;
}

/* free clusters past the zone: where moved clusters and the new
   directories can go */
uint32_t free_above_zone( void )
{
    uint32_t clus, count = 0;

    for ( clus = nv.zone + 1; clus <= vol.maxclus; clus++ ) {
        if ( cmap[clus] == 0 && fat_get( clus ) == 0 ) {
            count++;
        }
    }
    return count;
}

/* what WALK.C holds, let go of at the end */
void walk_free( void )
{
    xfree( cmap );
    cmap = NULL;
    xfree( dirs );
    dirs = NULL;
    ndirs = dirs_cap = 0;
    xfree( zone );
    zone = NULL;
    fat_drop();
}

/* FAT32 clusters the drive will use: the files', the directories' and
   the bad ones */
uint32_t new_used( void )
{
    uint32_t clus, used = positions;

    for ( clus = 2; clus <= vol.maxclus; clus++ ) {
        switch ( CK_KIND( clus ) ) {
        case CK_FILE:
            used += CK_USED( clus );
            break;
        case CK_BAD:
            used += nv.ratio;
            break;
        }
    }
    return used;
}
