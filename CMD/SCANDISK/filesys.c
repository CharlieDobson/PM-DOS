/*
 * FILESYS.C - the fourth check: what the directory walk left over.
 *
 * LOST CLUSTERS are CHKDSK's (LOST.C there: DOS CHKMAP, FINDCHAIN and
 * CHAINREC).  Anything the FAT shows in use that no directory entry
 * claimed is lost; the lost clusters are grouped into chains, and each
 * chain can be made a FILEnnnn.CHK in the root directory, or freed.
 * When part of the tree could not be read, "lost" may only mean "in a
 * directory nobody could look in", and nothing is offered.
 *
 * CROSS-LINKED FILES are two entries whose chains run into the same
 * clusters.  CHKDSK names them and leaves them; ScanDisk gives the
 * second one clusters of its own, a copy of what the two shared, so
 * that each is a whole file again and the one whose data it really is
 * has it.  A directory that runs into another file's clusters is ended
 * where it does instead: a copy of a file is no part of a directory.
 * Two entries alike in every byte, long name and all, in one directory
 * are not two files but one entry written twice - what a directory
 * rewrite stopped part way leaves (DEFRAG's sort) - and the second is
 * deleted instead; so is the one without the long name, when only one of
 * the two has its long name.
 */
#include "scandisk.h"

/* ------------------------------------------------------------------ */
/* lost clusters                                                       */
/* ------------------------------------------------------------------ */

/*
 * Follow each lost chain from its head: it ends where it leaves the
 * lost set, loops, or merges into a chain already seen.  A chain that
 * runs into another chain's head absorbs it.  With "cut" the FAT is
 * made to say so; without, the chains are only counted.
 */
static unsigned int find_chains( int cut )
{
    uint32_t     clus, cur, next;
    unsigned int chains = 0;

    for ( clus = 2; clus <= vol.maxclus; clus++ ) {
        vol.map[clus] &= ~(MF_SEEN | MF_HEAD);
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

static uint32_t chain_length( uint32_t clus )
{
    uint32_t len = 0;

    while ( CLUS_OK( clus ) && len <= vol.nclus ) {
        len++;
        clus = fat_get( clus );
    }
    return len;
}

/* next FILEnnnn.CHK name not already present in the root */
static int next_name( DIRBUF *root, uint8_t *name, unsigned int *seq )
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

/* A free slot in the root, a deleted entry or the end marker, into
   *slot: 0.  -1 when the root has no room for one, -2 when the cluster
   it was to grow by would not take a write. */
static int free_slot( DIRBUF *root, unsigned int *pos, unsigned int *slot )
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
                   (as CHKDSK's LOST.C and LABEL's FAT.C have it) */
                break;
            }
            if ( first == DEL_MARK || first == 0 ) {
                *pos = idx + 1;
                /* the entry after a used end marker is the end now */
                if ( first == 0 && idx + 1 < root->nent ) {
                    root->data[(idx + 1) * DE_LEN] = 0;
                }
                *slot = idx;
                return 0;
            }
        }
        *pos = root->nent;
        rc = dir_extend( root );                /* FAT32 only */
        if ( rc != 0 ) {
            return rc;
        }
        st.root_clus++;
    }
}

/* each chain a file in the root; -> how many were made.  *why is NULL
   when the root's room is what ran out, or else what went wrong. */
static unsigned int recover( unsigned int chains, const char **why )
{
    HOLD *hold = hold_new();    /* the root */
    DIRBUF *root = &hold->dir;
    uint32_t     clus;
    unsigned int slot, pos = 0, seq = 0, made = 0;
    uint32_t     len, walk;
    uint64_t size;
    uint8_t *ent, name[11];
    int rc;

    *why = NULL;
    if ( dir_load_root( root ) != 0 ) {
        hold_end( hold );
        *why = "The root directory cannot be read.";
        return 0;
    }
    for ( clus = 2; clus <= vol.maxclus && made < chains; clus++ ) {
        if ( (vol.map[clus] & (MF_HEAD | MF_LOST)) != (MF_HEAD | MF_LOST) ) {
            continue;
        }
        rc = free_slot( root, &pos, &slot );
        if ( rc == -2 ) {
            *why = "A sector could not be written.";
            break;
        }
        if ( rc != 0 || !next_name( root, name, &seq ) ) {
            break;
        }
        ent = root->data + slot * DE_LEN;
        mem_set( ent, 0, DE_LEN );
        mem_cpy( ent, name, 11 );
        ent[DE_ATTR] = A_ARCH;
        entry_stamp( ent );
        entry_set_first( ent, clus );
        len = chain_length( clus );
        size = mul32( len, vol.bpc );
        WR32( ent + DE_SIZE, hi32( size ) ? 0xFFFFFFFFul : lo32( size ) );
        /* the next entry's sector first, when it is another one: the end
           mark may have moved there, and so old entries behind the new
           one are never live, and a write that fails leaves the root as
           it was (CHKDSK's order) */
        if ( (slot + 1 < root->nent && (slot + 1) * DE_LEN / vol.bps != slot * DE_LEN / vol.bps &&
              dir_write_entry( root, slot + 1 ) != 0) ||
             dir_write_entry( root, slot ) != 0 ) {
            *why = "A sector could not be written.";
            break;
        }
        for ( walk = clus; CLUS_OK( walk ) && len; len-- ) {
            vol.map[walk] = (uint8_t)((vol.map[walk] & ~(MF_LOST | MF_HEAD)) | MF_USED);
            walk = fat_get( walk );
        }
        st.orph_clus += chain_length( clus );
        made++;
        scan_tick();
    }
    hold_end( hold );
    return made;
}

static void lost_clusters( void )
{
    uint32_t     clus, val, lost = 0;
    unsigned int chains, made;
    const char *why;
    char bytes[40];
    int act, as_read = fat_unchanged(), in_use;

    for ( clus = 2; clus <= vol.maxclus; clus++ ) {
        if ( !(vol.map[clus] & (MF_USED | MF_BAD)) ) {
            /* while the FAT is as check_fats() read it, the map has what
               it said, and an entry marked bad has MF_BAD */
            if ( as_read ) {
                in_use = (vol.map[clus] & MF_INFAT) != 0;
            } else {
                val = fat_get( clus );
                in_use = val != 0 && val != vol.bad_val;
            }
            if ( in_use ) {
                vol.map[clus] |= MF_LOST;
                lost++;
            }
        }
        if ( (clus & 0xFFF) == 0 ) {
            fe_progress( clus, vol.maxclus * 2 );
        }
    }
    if ( lost == 0 ) {
        return;
    }
    if ( st.ftrunc ) {
        /* a directory nobody could read may be where they belong */
        st.lost_kept = lost;
        log_line( "" );
        log_line( "%,u clusters of drive %c: are in use by nothing that could be read.",
                  lost, 'A' + vol.drive );
        log_para( "Part of the directory tree could not be read, so the clusters may belong "
                  "to files there and have been left as they are." );
        return;
    }

    chains = find_chains( 0 );
    fmt_bytes( mul32( lost, vol.bpc ), bytes );
    act = pb_found( PB_LOST,
                    "Drive %c: has %,u lost cluster%s in %,u chain%s: %s bytes that the file "
                    "allocation table shows as in use, and that no file or directory has.",
                    'A' + vol.drive, lost, lost == 1 ? "" : "s", chains, chains == 1 ? "" : "s",
                    bytes );
    if ( act == ACT_SAVE ) {
        chains = find_chains( 1 );
        if ( fat_commit() != 0 ) {
            pb_failed( "A sector of the file allocation table could not be written." );
            st.lost_kept = lost;
            return;
        }
        made = recover( chains, &why );
        /* what is left to write: the cluster a FAT32 root was to grow by,
           free again after its end mark was refused (VOL.C: dir_extend) */
        if ( fat_commit() != 0 && why == NULL ) {
            why = "A sector of the file allocation table could not be written.";
        }
        st.orph_cnt = made;
        st.lost_kept = lost - st.orph_clus;
        if ( why != NULL ) {
            pb_failed( "%s", why );
        } else if ( made == chains ) {
            pb_fixed();
            log_line( "   Saved as %,u file%s named FILEnnnn.CHK in the root directory.",
                      made, made == 1 ? "" : "s" );
        } else {
            pb_failed( "The root directory has room for only %,u of the %,u files.  Move "
                       "some files out of the root directory and run ScanDisk again.",
                       made, chains );
        }
    } else if ( act == ACT_DELETE ) {
        for ( clus = 2; clus <= vol.maxclus; clus++ ) {
            if ( vol.map[clus] & MF_LOST ) {
                fat_set( clus, 0 );
                vol.map[clus] &= ~(MF_LOST | MF_HEAD | MF_SEEN);
            }
        }
        if ( fat_commit() == 0 ) {
            pb_fixed();
        } else {
            pb_failed( "A sector of the file allocation table could not be written." );
        }
    } else {
        st.lost_kept = lost;
    }
}

/* ------------------------------------------------------------------ */
/* cross-linked files                                                  */
/* ------------------------------------------------------------------ */

/* the entry is still what the walk saw: its chain reaches the shared
   cluster the same way */
static int cross_stands( const CROSSREC *cr, DIRBUF *dir )
{
    const uint8_t *ent;

    if ( dir_load_first( dir, cr->dir_first ) != 0 || cr->idx >= dir->nent ) {
        return 0;
    }
    ent = dir->data + cr->idx * DE_LEN;
    if ( ent[0] == 0 || ent[0] == DEL_MARK || IS_LFN( ent ) ) {
        return 0;
    }
    return cr->prev ? fat_get( cr->prev ) == cr->clus : entry_first( ent ) == cr->clus;
}

/*
 * The second file given clusters of its own; NULL, or why not.
 *
 * It gets as many of the shared clusters as its size says it has, and
 * no more: a file of ten clusters that runs into the middle of a file
 * of a thousand is a file of ten clusters afterwards, not one that has
 * grown the other's tail.  When its own clusters already hold all its
 * size asks for, the chain is simply ended before the shared one.
 */
static const char *cross_copy( const CROSSREC *cr, DIRBUF *dir )
{
    HOLD *hold = hold_new();    /* the shared clusters, the copy's, and a cluster */
    U32LIST *src = &hold->list[0], *dst = &hold->list[1];
    uint32_t     clus;
    unsigned int index;
    uint32_t     fresh = 1, own = 0, need, take, size, right;
    uint8_t *buf, *ent = dir->data + cr->idx * DE_LEN;
    const char *why = NULL;
    uint64_t bytes;

    size = RD32( ent + DE_SIZE );
    if ( cr->prev ) {
        for ( clus = entry_first( ent ); CLUS_OK( clus ) && own <= vol.nclus; clus = fat_get( clus ) ) {
            own++;
            if ( clus == cr->prev ) {
                break;
            }
        }
    }
    need = size / vol.bpc + (size % vol.bpc ? 1 : 0);
    take = need > own ? need - own : 0;
    for ( clus = cr->clus; CLUS_OK( clus ) && src->count < take; clus = fat_get( clus ) ) {
        if ( vol.map[clus] & MF_CUR ) {
            break;                              /* the chain came round again */
        }
        vol.map[clus] |= MF_CUR;
        list_add( src, clus );
        if ( IS_EOC( fat_get( clus ) ) ) {
            break;
        }
    }
    for ( index = 0; index < src->count; index++ ) {
        vol.map[src->items[index]] &= ~MF_CUR;
    }
    for ( index = 0; index < src->count; index++ ) {
        fresh = fat_free_after( fresh );
        if ( fresh == 0 ) {
            why = "There is not enough free space on the drive for a copy of the clusters.";
            break;
        }
        vol.map[fresh] |= MF_USED;              /* not to be handed out twice */
        list_add( dst, fresh );
    }
    buf = (uint8_t *)hold_alloc( hold, 0, vol.bpc );
    for ( index = 0; why == NULL && index < src->count; index++ ) {
        if ( read_secs( clus_lba( src->items[index] ), vol.spc, buf ) != 0 ) {
            mem_set( buf, 0, vol.bpc );         /* the surface scan's to report */
        }
        if ( write_secs( clus_lba( dst->items[index] ), vol.spc, buf, WR_DATA | WR_NOUNDO ) != 0 ) {
            why = "A cluster of the copy could not be written.";
        }
        scan_tick();
    }
    hold_drop( hold, 0 );
    if ( why == NULL ) {
        for ( index = 0; index < dst->count; index++ ) {
            fat_set( dst->items[index], index + 1 < dst->count ? dst->items[index + 1] : vol.eoc_val );
        }
        if ( cr->prev ) {
            fat_set( cr->prev, dst->count ? dst->items[0] : vol.eoc_val );
        } else {
            entry_set_first( ent, dst->count ? dst->items[0] : 0 );
        }
        /* and its size, should the clusters it has now not bear it out */
        bytes = mul32( own + dst->count, vol.bpc );
        if ( (uint64_t)size > bytes || bytes - size >= (uint64_t)vol.bpc ) {
            right = hi32( bytes ) ? 0xFFFFFFFFul : lo32( bytes );
            WR32( ent + DE_SIZE, right );
        }
        if ( fat_commit() != 0 || dir_write_entry( dir, cr->idx ) != 0 ) {
            why = "A sector could not be written.";
        }
    } else {
        for ( index = 0; index < dst->count; index++ ) {
            vol.map[dst->items[index]] &= ~MF_USED;
        }
    }
    hold_end( hold );
    return why;
}

/* the long name's entries right in front of entry "idx" */
static unsigned int lfn_count( const DIRBUF *dir, unsigned int idx )
{
    const uint8_t *ent;
    unsigned int count = 0;

    while ( count < idx ) {
        ent = dir->data + (idx - count - 1) * DE_LEN;
        if ( ent[0] == 0 || ent[0] == DEL_MARK || !IS_LFN( ent ) ) {
            break;
        }
        count++;
    }
    return count;
}

/* the "count" entries in front of entry "idx" are its whole long name:
   every one carries the 8.3 name's checksum, numbered down to 1, the
   first marked as the last part */
static int lfn_whole( const DIRBUF *dir, unsigned int idx, unsigned int count )
{
    const uint8_t *ent;
    uint8_t sum = lfn_checksum( dir->data + idx * DE_LEN );
    unsigned int part;

    for ( part = 0; part < count; part++ ) {
        ent = dir->data + (idx - count + part) * DE_LEN;
        if ( ent[13] != sum || (unsigned int)(ent[0] & 0x3F) != count - part ||
             ((ent[0] & 0x40) != 0) != (part == 0) ) {
            return 0;
        }
    }
    return count != 0;
}

/* The file's entry and the owner's are one entry there twice - what a
   directory rewrite stopped part way leaves: in the same directory, both
   the first cluster's, alike in every byte of the 8.3 entry, and the long
   name the same - or one of the two with its whole long name and the
   other with none.  1, and in *victim the entry to delete: the second
   one, or the one without the long name - never the one with it.
   Anything less is a cross-link. */
static int cross_twin( const CROSSREC *cr, const OWNER *own, const DIRBUF *dir, unsigned int *victim )
{
    unsigned int count, own_count;

    if ( cr->is_dir || own->is_dir || own->is_root || own->dir_first != cr->dir_first ||
         own->prev != 0 || cr->prev != 0 || own->idx == cr->idx || own->idx >= dir->nent ||
         mem_cmp( dir->data + own->idx * DE_LEN, dir->data + cr->idx * DE_LEN, DE_LEN ) != 0 ) {
        return 0;
    }
    count = lfn_count( dir, cr->idx );
    own_count = lfn_count( dir, own->idx );
    *victim = cr->idx;
    if ( count == own_count &&
         mem_cmp( dir->data + (own->idx - count) * DE_LEN, dir->data + (cr->idx - count) * DE_LEN,
                  count * DE_LEN ) == 0 ) {
        return 1;
    }
    if ( count == 0 && lfn_whole( dir, own->idx, own_count ) ) {
        return 1;
    }
    if ( own_count == 0 && lfn_whole( dir, cr->idx, count ) ) {
        *victim = own->idx;
        return 1;
    }
    return 0;
}

/* Entry "victim" of the directory deleted, with its long name if it has
   one: NULL, or why not.  The 8.3 entry's sector goes first, so that what
   is left for a moment is a long name in front of a deleted entry, which
   belongs to nothing. */
static const char *twin_delete( unsigned int victim, DIRBUF *dir )
{
    unsigned int count = lfn_count( dir, victim ), part, idx, sec, last_sec = 0;
    const uint8_t *ent = dir->data + victim * DE_LEN;

    for ( part = 0; part <= count; part++ ) {
        dir->data[(victim - part) * DE_LEN] = DEL_MARK;
    }
    for ( part = 0; part <= count; part++ ) {
        idx = victim - part;
        sec = idx * DE_LEN / vol.bps;
        if ( part == 0 || sec != last_sec ) {
            if ( dir_write_entry( dir, idx ) != 0 ) {
                return "A sector could not be written.";
            }
            last_sec = sec;
        }
    }
    if ( ent[DE_ATTR] & A_HIDDEN ) {
        st.hid_cnt--;                           /* the walk counted it */
    } else {
        st.fil_cnt--;
    }
    return NULL;
}

static void cross_links( void )
{
    HOLD *hold;                 /* the entry's directory, and the owner's path */
    CROSSREC *cr;
    DIRBUF *dir;
    OWNER own;
    const char *why;
    unsigned int index, victim;
    int act;

    if ( cross_count == 0 ) {
        return;
    }
    hold = hold_new();
    dir = &hold->dir;
    for ( index = 0; index < cross_count; index++ ) {
        cr = &cross_list[index];
        fe_progress( cross_count + index, cross_count * 2 );
        if ( !cross_stands( cr, dir ) ) {
            dir_free( dir );
            continue;
        }
        owner_find( cr->clus, &own );
        hold->block[0] = own.path;
        if ( !own.found || (own.dir_first == cr->dir_first && own.idx == cr->idx) ) {
            hold_drop( hold, 0 );               /* the other one has gone */
            dir_free( dir );
            continue;
        }
        if ( cross_twin( cr, &own, dir, &victim ) ) {
            /* named by the entry that stays: the one with the long name */
            if ( lfn_count( dir, cr->idx ) == lfn_count( dir, own.idx ) ) {
                act = pb_found( PB_TWIN,
                                "The file %s is in its directory twice: two entries alike in "
                                "every way.  ScanDisk can delete the second entry; the file is "
                                "not touched.", cr->path );
            } else {
                act = pb_found( PB_TWIN,
                                "The file %s is in its directory twice: two entries alike in "
                                "every way, but only one has the long name.  ScanDisk can "
                                "delete the one without it; the file is not touched.",
                                victim == cr->idx ? own.path : cr->path );
            }
            if ( act == ACT_FIX ) {
                why = twin_delete( victim, dir );
                if ( why == NULL ) {
                    pb_fixed();
                } else {
                    pb_failed( "%s", why );
                }
            }
        } else if ( cr->is_dir ) {
            if ( pb_found( PB_CROSS,
                           "The directory %s and %s are cross-linked: from cluster %,u on, "
                           "both are recorded as being in the same clusters.  The directory "
                           "can be ended before them.", cr->path, own.path,
                           cr->clus ) == ACT_FIX ) {
                fat_set( cr->prev, vol.eoc_val );
                if ( fat_commit() == 0 ) {
                    pb_fixed();
                } else {
                    pb_failed( "A sector of the file allocation table could not be written." );
                }
            }
        } else if ( pb_found( PB_CROSS,
                              "The files %s and %s are cross-linked: from cluster %,u on, both "
                              "are recorded as being in the same clusters.  At most one of "
                              "them is whole.", own.path, cr->path, cr->clus ) == ACT_FIX ) {
            why = cross_copy( cr, dir );
            if ( why == NULL ) {
                pb_fixed();
                log_para( "Each file has clusters of its own now.  Look at both: the one the "
                          "clusters did not belong to has another file's data from that "
                          "point on." );
            } else {
                pb_failed( "%s", why );
            }
        }
        hold_drop( hold, 0 );                   /* own.path */
        dir_free( dir );
    }
    hold_end( hold );
}

void check_filesys( void )
{
    fe_progress( 0, 1 );
    lost_clusters();
    cross_links();
    if ( st.fixed && vol.fattype == 32 ) {
        fsinfo_update( fat_count_free() );
    }
    fe_progress( 1, 1 );
}
