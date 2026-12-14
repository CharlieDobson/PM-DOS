/*
 * LOST.C - lost allocation units (DOS CHKMAP, FINDCHAIN and CHAINREC).
 *
 * Anything the FAT shows as allocated that no directory entry claimed is
 * lost.  Lost clusters are grouped into chains; with /F the user may
 * turn every chain into a FILEnnnn.CHK file in the root directory, or
 * free them.  Without /F (or when part of the tree could not be read,
 * so "lost" may not really be lost) nothing is changed and CHKDSK only
 * reports how much space would be freed.
 */
#include "chkdsk.h"

/*
 * Make every lost chain well formed: follow each chain from its head,
 * end it where it leaves the lost set, loops, or merges into a chain
 * already seen.  A chain that runs into another chain's head absorbs
 * it; one that runs back into its own head is a loop and is cut.
 * Returns the number of chains.
 */
static unsigned int find_chains( int simulate )
{
    uint32_t clus, cur, next;
    unsigned int chains = 0;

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
                if ( !simulate ) {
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

/* next FILEnnnn.CHK name not already present in the root; -1 if none */
static int next_name( DIRBUF *root, uint8_t *name, unsigned int *seq )
{
    unsigned int i, num;
    int used;

    for ( ; *seq < 10000; (*seq)++ ) {
        mem_cpy( name, "FILE0000CHK", 11 );
        num = *seq;
        name[7] = (uint8_t)('0' + num % 10);  num /= 10;
        name[6] = (uint8_t)('0' + num % 10);  num /= 10;
        name[5] = (uint8_t)('0' + num % 10);  num /= 10;
        name[4] = (uint8_t)('0' + num % 10);
        used = 0;
        for ( i = 0; i < root->nent; i++ ) {
            const uint8_t *ent = root->data + i * DE_LEN;
            if ( ent[0] == 0 ) {
                break;
            }
            if ( ent[0] != DEL_MARK && !IS_LFN( ent ) &&
                 mem_cmp( ent, name, 11 ) == 0 ) {
                used = 1;
                break;
            }
        }
        if ( !used ) {
            (*seq)++;
            return 0;
        }
    }
    return -1;
}

/* free slot in the root: deleted, or the end marker (DOS CHAINREC) */
static unsigned int free_slot( DIRBUF *root, unsigned int *pos )
{
    unsigned int i;

    for ( ;; ) {
        for ( i = *pos; i < root->nent; i++ ) {
            uint8_t ch = root->data[i * DE_LEN];
            if ( ch == 0 && i + 1 == root->nent && !root->fixed_root &&
                 root->clus.count != 0 &&
                 CLUS_OK( fat_get( root->clus.items[root->clus.count - 1] ) ) ) {
                /* an end mark in the last entry loaded, with the chain
                   going on past the 2 MB limit: the entry after it is
                   on disk, not here, and cannot be made the end mark */
                break;
            }
            if ( ch == DEL_MARK || ch == 0 ) {
                *pos = i + 1;
                return i;
            }
        }
        *pos = root->nent;
        if ( dir_extend( root ) != 0 ) {          /* FAT32 only */
            return 0xFFFFFFFFul;
        }
        st.root_clus++;
    }
}

static void recover( unsigned int chains, uint32_t lost )
{
    DIRBUF root;
    uint32_t clus;
    unsigned int slot, pos = 0, seq = 0, made = 0;
    uint64_t sz;
    uint8_t *ent, name[11];

    st.orph_clus = lost;
    if ( dir_load_root( &root ) != 0 ) {
        dir_free( &root );
        out_blank();
        out_line( H_OUT, M_CREAT );
        return;
    }
    for ( clus = 2; clus <= vol.maxclus && made < chains; clus++ ) {
        if ( (vol.map[clus] & (MF_HEAD | MF_LOST)) != (MF_HEAD | MF_LOST) ) {
            continue;
        }
        if ( next_name( &root, name, &seq ) != 0 ) {
            out_blank();
            out_line( H_OUT, M_CREAT );
            break;
        }
        slot = free_slot( &root, &pos );
        if ( slot == 0xFFFFFFFFul ) {
            out_blank();
            out_line( H_OUT, M_CREAT );
            break;
        }
        ent = root.data + slot * DE_LEN;
        /* the end mark moves down one, past the new entry; it goes to
           disk first, so old data after the new entry is never live */
        if ( ent[0] == 0 && slot + 1 < root.nent && ent[DE_LEN] != 0 ) {
            mem_set( ent + DE_LEN, 0, DE_LEN );
            dir_fix( &root, slot + 1 );
        }
        mem_set( ent, 0, DE_LEN );
        mem_cpy( ent, name, 11 );
        entry_stamp( ent );
        entry_set_first( ent, clus );
        sz = mul32( chain_length( clus ), vol.bpc );
        WR32( ent + DE_SIZE, hi32( sz ) ? 0xFFFFFFFFul : lo32( sz ) );
        dir_fix( &root, slot );
        made++;
    }
    dir_free( &root );
    st.orph_cnt = made;
}

void lost_chains( void )
{
    uint32_t clus, val, lost = 0, nfree = 0;
    unsigned int chains;
    int simulate = !opt.dofix || st.ftrunc;
    char num[40], num2[40], pad[48];

    for ( clus = 2; clus <= vol.maxclus; clus++ ) {
        if ( vol.map[clus] & MF_USED ) {
            continue;
        }
        val = fat_get( clus );
        if ( val == 0 ) {
            nfree++;
            continue;
        }
        if ( val == vol.bad_val ) {
            vol.map[clus] |= MF_BAD;
            st.bad_clus++;
        } else {
            vol.map[clus] |= MF_LOST;
            lost++;
        }
    }
    /* a claimed cluster's entry is never zero (claim_chain ends a chain
       that links to 0), so these are all the free clusters; fat_set
       keeps the count from here on */
    vol.nfree = nfree;
    vol.free_known = 1;
    if ( lost == 0 ) {
        return;
    }

    nofix_notice();
    out_blank();
    chains = find_chains( simulate );
    out_msg( H_OUT, M_ORPH, fmt_num( lost, num ), fmt_num( chains, num2 ),
             NULL );

    if ( !simulate && prompt_yn( M_FREEMES ) ) {
        recover( chains, lost );
        return;
    }
    if ( !simulate ) {
        for ( clus = 2; clus <= vol.maxclus; clus++ ) {
            if ( vol.map[clus] & MF_LOST ) {
                fat_set( clus, 0 );
            }
        }
    } else {
        st.lost_kept = lost;
    }
    fmt_right( fmt_num( mul32( lost, vol.bpc ), num ), 13, pad );
    out_msg( H_OUT, simulate ? M_WOULDFREE : M_FREED, pad, NULL, NULL );
}
