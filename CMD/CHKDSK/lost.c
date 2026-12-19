/*
 * LOST.C - lost allocation units (DOS CHKMAP, FINDCHAIN and CHAINREC).
 *
 * Anything the FAT shows as allocated that no directory entry claimed is
 * lost.  Lost clusters are grouped into chains; with /F the user may
 * turn every chain into a FILEnnnn.CHK file in the root directory, or
 * free them.  Without /F (or when part of the tree could not be read,
 * so "lost" may not really be lost) nothing is changed and CHKDSK only
 * reports how much space would be freed.  Following the chains, the
 * FILEnnnn.CHK names and the root's free entries are CMD\LIB\FATDIR.C's.
 */
#include "chkdsk.h"

static void recover( unsigned int chains, uint32_t lost )
{
    DIRBUF root;
    uint32_t clus;
    unsigned int slot, pos = 0, seq = 0, made = 0, grown;
    uint64_t sz;
    uint8_t *ent, name[11];
    int rc;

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
        if ( !next_name( &root, name, &seq ) ) {
            out_blank();
            out_line( H_OUT, M_CREAT );
            break;
        }
        grown = 0;
        rc = free_slot( &root, &pos, &slot, &grown, 0, fat_write_entry );
        st.root_clus += grown;
        if ( rc != 0 ) {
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
    chains = find_chains( !simulate, 0 );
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
