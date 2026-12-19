/*
 * FATDIR.C - directories of a FAT volume in memory (FATVOL.H), for
 * CHKDSK and SCANDISK: read in whole, an entry stamped, one more cluster
 * for a FAT32 root, and the lost-chain work the two share (DOS CHKMAP,
 * FINDCHAIN and CHAINREC).  DEFRAG reads its directories its own way,
 * as far as their end marks (DEFRAG\VOL.C).
 */
#include "fatvol.h"

/* the clusters items[0] to items[nclus - 1] into data, one read for
   each run of them that lie one after another on the disk */
static int read_clusters( const uint32_t *items, unsigned int nclus, uint8_t *data )
{
    unsigned int index, run;

    for ( index = 0; index < nclus; index += run ) {
        for ( run = 1; index + run < nclus &&
                       items[index + run] == items[index] + run; run++ ) {
        }
        if ( read_secs( clus_lba( items[index] ), run * vol.spc,
                        data + index * vol.bpc ) != 0 ) {
            return -1;
        }
    }
    return 0;
}

/* the clusters in dir->clus read into memory */
static int dir_read( DIRBUF *dir )
{
    unsigned int nclus = dir->clus.count;

    dir->nent = dir->cap = nclus * (vol.bpc / 32);
    dir->data = (uint8_t *)xalloc( nclus ? nclus * vol.bpc : 32 );
    return read_clusters( dir->clus.items, nclus, dir->data );
}

int dir_load_list( DIRBUF *dir, const U32LIST *clus )
{
    unsigned int index, nclus = clus->count;

    mem_set( dir, 0, sizeof( *dir ) );
    if ( nclus > MAX_DIR_BYTES / vol.bpc ) {
        nclus = MAX_DIR_BYTES / vol.bpc;
    }
    for ( index = 0; index < nclus; index++ ) {
        list_add( &dir->clus, clus->items[index] );
    }
    return dir_read( dir );
}

/* The chain goes straight into the directory's own list: a FAT32 FAT
   block that stops answering leaves SCANDISK's check from inside
   fat_get(), and the list is then let go of with the directory
   (SCANDISK's HOLD). */
int dir_load_chain( DIRBUF *dir, uint32_t first, uint32_t limit )
{
    uint32_t clus = first, next;

    mem_set( dir, 0, sizeof( *dir ) );
    while ( CLUS_OK( clus ) && dir->clus.count < vol.nclus ) {
        if ( limit && dir->clus.count >= limit ) {
            break;
        }
        if ( vol.chain_need && vol.map && (vol.map[clus] & vol.chain_need) != vol.chain_need ) {
            break;
        }
        if ( dir->clus.count * vol.bpc >= MAX_DIR_BYTES ) {
            break;
        }
        list_add( &dir->clus, clus );
        next = fat_get( clus );
        if ( IS_EOC( next ) ) {
            break;
        }
        clus = next;
    }
    return dir_read( dir );
}

int dir_load_root( DIRBUF *dir )
{
    if ( vol.fattype == 32 ) {
        return dir_load_chain( dir, vol.root_clus, 0 );
    }
    mem_set( dir, 0, sizeof( *dir ) );
    dir->fixed_root = 1;
    dir->nent = dir->cap = vol.root_ents;
    dir->data = (uint8_t *)xalloc( vol.root_secs ? vol.root_secs * vol.bps : 32 );
    return read_secs( vol.root_sec, vol.root_secs, dir->data ) != 0 ? -1 : 0;
}

int dir_load_first( DIRBUF *dir, uint32_t first )
{
    mem_set( dir, 0, sizeof( *dir ) );
    return first == 0 ? dir_load_root( dir ) : dir_load_chain( dir, first, 0 );
}

/* the time a new entry is given: written, made and last used now */
void entry_stamp( uint8_t *ent )
{
    uint16_t date, time;

    sys_get_datetime( &date, &time );
    WR16( ent + DE_TIME, time );
    WR16( ent + DE_DATE, date );
    WR16( ent + DE_CTIME, time );
    WR16( ent + DE_CDATE, date );
    WR16( ent + DE_ADATE, date );
    ent[DE_CTENTH] = 0;
}

/* ------------------------------------------------------------------ */
/* a FAT32 root that grows                                             */
/* ------------------------------------------------------------------ */

/*
 * The FAT goes to the disk in two steps, each to every copy kept
 * before the next begins: the new cluster's end mark, then the link to
 * it from the directory's last cluster.  A write refused in the first
 * step leaves at most a lost cluster, and in the second a chain that
 * ends where it did or in the new cluster - never a chain that runs
 * into a free one, in any copy.
 *
 * CHKDSK (how 0) puts each entry's sector to the disk (its "put"), only
 * with /F; it looks for the cluster from cluster 2, does without the
 * cluster when memory is short, and keeps the directory as it was when
 * a write is refused.  SCANDISK (DX_* all set) commits what changed
 * (its "put"), looks from the directory's last cluster on, and lets the
 * directory take the new memory before the FAT is touched: a FAT32
 * block read can leave its check (scan_quit), and whoever holds the
 * directory lets go of it then.
 */
int dir_extend( DIRBUF *dir, unsigned int how, int (*put)( uint32_t clus ) )
{
    uint32_t clus, last;
    unsigned int nclus = dir->clus.count;
    uint8_t *grown;
    int writes = vol.writes || (how & DX_WRITE);
    int refused = (how & DX_REFUSED_2) ? -2 : -1;

    if ( vol.fattype != 32 || nclus == 0 ) {
        return -1;
    }
    last = dir->clus.items[nclus - 1];
    /* only a chain loaded to its end mark can take another cluster */
    if ( !IS_EOC( fat_get( last ) ) ) {
        return -1;
    }
    clus = fat_free_after( (how & DX_FROM_LAST) ? last : 1 );
    if ( clus == 0 ) {
        return -1;
    }
    if ( how & DX_MEMORY_ENDS ) {
        grown = (uint8_t *)xalloc( (nclus + 1) * vol.bpc );
    } else {
        grown = (uint8_t *)try_alloc( (nclus + 1) * vol.bpc );
        if ( grown == NULL ) {
            return -1;
        }
    }
    mem_cpy( grown, dir->data, nclus * vol.bpc );
    mem_set( grown + nclus * vol.bpc, 0, vol.bpc );
    if ( writes &&
         write_secs( clus_lba( clus ), vol.spc, grown + nclus * vol.bpc,
                     (how & DX_NOUNDO) ? WR_DIR | WR_NOUNDO : WR_DIR ) != 0 ) {
        xfree( grown );
        return refused;
    }
    if ( how & DX_TAKE_FIRST ) {
        xfree( dir->data );
        dir->data = grown;
        list_add( &dir->clus, clus );
        dir->nent += vol.bpc / 32;
        dir->cap = dir->nent;
    }
    fat_set( clus, vol.eoc_val );
    if ( writes && put( clus ) != 0 ) {
        /* nothing links to it: free again in memory, and in every copy
           when the FAT is next written */
        fat_set( clus, 0 );
        if ( !(how & DX_TAKE_FIRST) ) {
            xfree( grown );
        }
        return refused;
    }
    if ( vol.map ) {
        vol.map[clus] |= MF_USED;
    }
    fat_set( last, clus );
    if ( writes && put( last ) != 0 ) {
        /* the link stays in memory and goes to every copy again when
           the FAT is next written */
        if ( !(how & DX_TAKE_FIRST) ) {
            xfree( grown );
        }
        return refused;
    }
    if ( !(how & DX_TAKE_FIRST) ) {
        xfree( dir->data );
        dir->data = grown;
        list_add( &dir->clus, clus );
        dir->nent += vol.bpc / 32;
        dir->cap = dir->nent;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* lost chains                                                         */
/* ------------------------------------------------------------------ */

unsigned int find_chains( int cut, int fresh )
{
    uint32_t     clus, cur, next;
    unsigned int chains = 0;

    if ( fresh ) {
        for ( clus = 2; clus <= vol.maxclus; clus++ ) {
            vol.map[clus] &= ~(MF_SEEN | MF_HEAD);
        }
    }
    for ( clus = 2; clus <= vol.maxclus; clus++ ) {
        if ( !(vol.map[clus] & MF_LOST) || (vol.map[clus] & MF_SEEN) ) {
            continue;
        }
        vol.map[clus] |= MF_HEAD | MF_SEEN;
        chains++;
        for ( cur = clus;; ) {
            next = fat_get( cur );
            if ( IS_EOC( next ) ) {
                break;
            }
            if ( !CLUS_OK( next ) || next == cur || next == clus ||
                 !(vol.map[next] & MF_LOST) ||
                 ((vol.map[next] & MF_SEEN) && !(vol.map[next] & MF_HEAD)) ) {
                if ( cut ) {
                    fat_set( cur, vol.eoc_val );
                }
                break;
            }
            if ( vol.map[next] & MF_HEAD ) {
                vol.map[next] &= ~MF_HEAD;
                chains--;
                break;
            }
            vol.map[next] |= MF_SEEN;
            cur = next;
        }
    }
    return chains;
}

uint32_t chain_length( uint32_t clus )
{
    uint32_t len = 0;

    while ( CLUS_OK( clus ) && len <= vol.nclus ) {
        len++;
        clus = fat_get( clus );
    }
    return len;
}

int next_name( const DIRBUF *root, uint8_t *name, unsigned int *seq )
{
    unsigned int idx, num;
    const uint8_t *ent;
    int used;

    for ( ; *seq < 10000; (*seq)++ ) {
        mem_cpy( name, "FILE0000CHK", 11 );
        num = *seq;
        name[7] = (uint8_t)('0' + num % 10);  num /= 10;
        name[6] = (uint8_t)('0' + num % 10);  num /= 10;
        name[5] = (uint8_t)('0' + num % 10);  num /= 10;
        name[4] = (uint8_t)('0' + num % 10);
        used = 0;
        for ( idx = 0; idx < root->nent; idx++ ) {
            ent = root->data + idx * DE_LEN;
            if ( ent[0] == 0 ) {
                break;
            }
            if ( ent[0] != DEL_MARK && !IS_LFN( ent ) && mem_cmp( ent, name, 11 ) == 0 ) {
                used = 1;
                break;
            }
        }
        if ( !used ) {
            (*seq)++;
            return 1;
        }
    }
    return 0;
}

int free_slot( DIRBUF *root, unsigned int *pos, unsigned int *slot, unsigned int *grown,
               unsigned int how, int (*put)( uint32_t clus ) )
{
    unsigned int idx;
    uint8_t first;
    int rc;

    for ( ;; ) {
        for ( idx = *pos; idx < root->nent; idx++ ) {
            first = root->data[idx * DE_LEN];
            if ( first == 0 && idx + 1 == root->nent && !root->fixed_root &&
                 root->clus.count != 0 &&
                 CLUS_OK( fat_get( root->clus.items[root->clus.count - 1] ) ) ) {
                /* an end mark in the last entry loaded, with the chain
                   going on past the 2 MB limit: the entry after it is
                   on disk, not here, and cannot be made the end mark
                   (as LABEL's FAT.C has it too) */
                break;
            }
            if ( first == DEL_MARK || first == 0 ) {
                *pos = idx + 1;
                *slot = idx;
                return 0;
            }
        }
        *pos = root->nent;
        rc = dir_extend( root, how, put );      /* FAT32 only */
        if ( rc != 0 ) {
            return rc;
        }
        (*grown)++;
    }
}
