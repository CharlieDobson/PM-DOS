/*
 * MOVE.C - the old clusters where the FAT32 tables go (2 to nv.zone)
 * moved past them, while the drive is still FAT16.
 *
 * One cluster at a time, lowest first, each to the lowest free cluster
 * past the zone, in DEFRAG's order (its MOVE.C), which leaves every
 * file whole after every write: a power cut costs at worst a lost
 * cluster, which SCANDISK frees.
 *
 *   1. the cluster's data written to the free one (a directory's first
 *      cluster with its "." entry naming the new place)
 *   2. the new cluster given the old one's FAT entry: a lost cluster
 *      until the next step
 *   3. what pointed at the old cluster pointed at the new one: the FAT
 *      entry before it in the chain, or the directory entry
 *   4. a directory's subdirectories' ".." entries pointed at the new
 *      cluster: until then they name the old one, which is still there
 *   5. the old cluster freed
 *
 * The FAT is held whole and each change is written at once, its one
 * sector to every copy.
 */
#include "fsconv.h"

static uint8_t *mbuf;           /* one old cluster */
static uint8_t  sec[512];
static uint32_t search;         /* the last free cluster handed out */

/* FAT entry "clus" made "val", and the sector holding it written to
   every copy */
static void fat_put( uint32_t clus, uint32_t val )
{
    uint32_t idx = clus * 2 / vol.bps, copy;
    int rc;

    fat_set( clus, val );
    for ( copy = 0; copy < vol.nfats; copy++ ) {
        rc = write_secs( vol.rsvd + copy * vol.fatsz + idx, 1, vol.fat + idx * vol.bps, WR_FAT );
        if ( rc != 0 ) {
            disk_fail( rc, 1 );
        }
    }
}

/* the lowest free cluster past the zone; MAIN.C counted enough of
   them before anything was moved */
static uint32_t free_target( void )
{
    uint32_t clus = search > nv.zone ? search : nv.zone;

    while ( ++clus <= vol.maxclus ) {
        if ( cmap[clus] == 0 && fat_get( clus ) == 0 ) {
            search = clus;
            return clus;
        }
    }
    changed_fail();
    return 0;
}

/* the sector at "lba" read into sec[] */
static void sec_read( uint32_t lba )
{
    int rc = read_secs( lba, 1, sec );

    if ( rc != 0 ) {
        disk_fail( rc, 0 );
    }
}

static void sec_write( uint32_t lba )
{
    int rc = write_secs( lba, 1, sec, WR_DIR );

    if ( rc != 0 ) {
        disk_fail( rc, 1 );
    }
}

/* a directory's first cluster, in "buf": its "." entries made to name
   cluster "now" in place of "was" */
static void dot_patch( uint8_t *buf, uint32_t bytes, uint32_t was, uint32_t now )
{
    uint32_t off;
    int kind;

    for ( off = 0; off < bytes; off += DE_LEN ) {
        kind = entry_kind( buf + off );
        if ( kind == EK_END ) {
            return;
        }
        if ( kind == EK_DOT && RD16( buf + off + DE_CLUSLO ) == was ) {
            WR16( buf + off + DE_CLUSLO, now );
        }
    }
}

/* subdirectory "child": its ".." entry, in its first sector, made to
   name cluster "now" in place of "was" */
static void dotdot_patch( uint32_t child, uint32_t was, uint32_t now )
{
    uint32_t lba = clus_lba( dirs[child].first ), off;
    int kind;

    sec_read( lba );
    for ( off = 0; off < vol.bps; off += DE_LEN ) {
        kind = entry_kind( sec + off );
        if ( kind == EK_END ) {
            return;
        }
        if ( kind == EK_DOTDOT && RD16( sec + off + DE_CLUSLO ) == was ) {
            WR16( sec + off + DE_CLUSLO, now );
            sec_write( lba );
            return;
        }
    }
}

/* entry "ent" of directory "dir" made to start at "now"; the entry must
   start at "was" */
static void entry_repoint( uint32_t dir, uint32_t ent, uint32_t was, uint32_t now )
{
    uint32_t lba;
    uint8_t *at;

    if ( chain_sector( dir, ent, &lba ) != 0 ) {
        changed_fail();
    }
    sec_read( lba );
    at = sec + (ent * DE_LEN) % vol.bps;
    if ( RD16( at + DE_CLUSLO ) != was ) {
        changed_fail();
    }
    WR16( at + DE_CLUSLO, now );
    sec_write( lba );
}

static void move_one( uint32_t clus )
{
    ZONEREF *ref = &zone[clus - 2];
    uint32_t dest = free_target(), next, self = ref->self, child, last;
    int rc, kind = CK_KIND( clus );

    rc = read_secs( clus_lba( clus ), vol.spc, mbuf );
    if ( rc != 0 ) {
        disk_fail( rc, 0 );
    }
    if ( self != 0 ) {
        dot_patch( mbuf, vol.bpc, clus, dest );
    }
    rc = write_secs( clus_lba( dest ), vol.spc, mbuf, kind == CK_DIR ? WR_DIR : WR_DATA );
    if ( rc != 0 ) {
        disk_fail( rc, 1 );
    }
    next = fat_get( clus );
    fat_put( dest, next );
    if ( ref->prev != 0 ) {
        fat_put( ref->prev, dest );
    } else {
        entry_repoint( ref->dir, ref->ent, clus, dest );
    }
    if ( self != 0 ) {
        dirs[self - 1].first = dest;
        last = dirs[self - 1].child + dirs[self - 1].nchild;
        for ( child = dirs[self - 1].child; child < last; child++ ) {
            dotdot_patch( child, clus, dest );
        }
    }
    fat_put( clus, 0 );
    cmap[dest] = cmap[clus];
    cmap[clus] = 0;
    if ( CLUS_OK( next ) && next <= nv.zone ) {
        zone[next - 2].prev = dest;
    }
    work_add( 1 );
}

void zone_clear( void )
{
    uint32_t clus;

    mbuf = (uint8_t *)xalloc( vol.bpc );
    search = nv.zone;
    for ( clus = 2; clus <= nv.zone; clus++ ) {
        if ( CK_KIND( clus ) == CK_FILE || CK_KIND( clus ) == CK_DIR ) {
            move_one( clus );
        }
    }
    xfree( mbuf );
    mbuf = NULL;
}
