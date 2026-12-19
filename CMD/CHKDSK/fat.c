/*
 * FAT.C - CHKDSK's own part of the FAT (FAT.H): the copy it reads, the
 * FAT written back at the end, an entry written at once, the FSInfo
 * count, and the messages for each, as DOS CHKDSK has them.  The rest -
 * the BPB, the sectors, the FAT's entries - is CMD\LIB\FATVOL.C's.
 *
 * A FAT12 or FAT16 FAT is held whole - 6K and 128K at the most.  A FAT32
 * FAT is read through FATVOL.C's window of blocks, 16 of them before one
 * is used again.  CHKDSK corrects the FAT in memory whether or not it
 * may write - without /F the corrected FAT is what the rest of the
 * check and the report are worked out from, and it is never written -
 * so until fat_write() a changed block is the only copy of the change
 * there is, and the window never lets go of one.
 */
#include "chkdsk.h"

#define FW_CLEAN    16u                 /* blocks held before one is used again */

/* a block of the FAT copy in use stopped reading after fat_load() read
   that copy through: the disk has changed under CHKDSK */
static void fat_lost( unsigned int copy )
{
    char num[12];

    out_msg( H_ERR, M_BADR, fmt_u32( copy + 1, num ), NULL, NULL );
    chkdsk_abort();
}

/* read the first usable copy of the FAT; messages as DOS CHKDSK.  A
   FAT32 copy is read through as well, a block at a time, so that a copy
   with an unreadable sector is passed over here exactly as it is when
   the FAT is held whole - but nothing of it is kept but the window. */
int fat_load( void )
{
    unsigned int index, copy;
    uint8_t *buf = NULL;
    int bad;
    char num[12];

    fat_extent();
    if ( vol.fattype == 32 ) {
        vol.fat = NULL;
        buf = (uint8_t *)xalloc( FW_BLOCK );
    } else {
        fat_whole( 0 );
    }

    for ( index = 0; index < vol.nfats; index++ ) {
        copy = (vol.active_fat + index) % vol.nfats;
        if ( buf != NULL ) {
            bad = fat_read_through( copy, buf ) != 0;
        } else {
            bad = read_secs( vol.rsvd + copy * vol.fatsz, vol.fatbytes / vol.bps,
                             vol.fat ) != 0;
        }
        if ( !bad ) {
            if ( !vol.mirror ) {
                vol.active_fat = copy;
            }
            fat_use_window( FW_CLEAN, copy, fat_lost );
            xfree( buf );
            return 0;
        }
        out_msg( H_ERR, M_BADR, fmt_u32( copy + 1, num ), NULL, NULL );
    }
    xfree( buf );
    return -1;
}

/* FAT16 or FAT32: the sector holding cluster clus's entry, from memory
   to every copy in use, now.  -1 if a copy refused it. */
int fat_write_entry( uint32_t clus )
{
    uint32_t off = clus * (uint32_t)(vol.fattype / 8);
    const uint8_t *sec = fat_entry_sec( clus );
    unsigned int index;
    int rc = 0;
    char num[12];

    for ( index = 0; index < vol.nfats; index++ ) {
        if ( !fat_copy_kept( index ) ) {
            continue;
        }
        if ( write_secs( vol.rsvd + index * vol.fatsz + off / vol.bps, 1, sec,
                         WR_FAT ) != 0 ) {
            out_msg( H_ERR, M_BADW, fmt_u32( index + 1, num ), NULL, NULL );
            rc = -1;
        }
    }
    return rc;
}

/* write the FAT back to every copy in use - the whole table, or every
   changed block of the window; -1 if no copy was written */
int fat_write( void )
{
    unsigned int index, count = 0, bad = 0;
    uint32_t first;
    int rc;
    char num[12];

    for ( index = 0; index < vol.nfats; index++ ) {
        if ( !fat_copy_kept( index ) ) {
            continue;
        }
        count++;
        first = vol.rsvd + index * vol.fatsz;
        if ( vol.fat != NULL ) {
            rc = write_secs( first, vol.fatbytes / vol.bps, vol.fat, WR_FAT );
        } else {
            rc = fat_write_blocks( first, 1 );
        }
        if ( rc != 0 ) {
            out_msg( H_ERR, M_BADW, fmt_u32( index + 1, num ), NULL, NULL );
            bad++;
        }
    }
    fat_blocks_clean();
    vol.fat_dirty = 0;
    return (count && bad == count) ? -1 : 0;
}

/* FAT32: keep the FSInfo free cluster count honest after a /F run */
void fsinfo_update( uint32_t free_clusters )
{
    uint8_t *fsi;

    if ( !fsinfo_kept() || !vol.writes ) {
        return;
    }
    fsi = (uint8_t *)xalloc( vol.bps );
    fsinfo_set( fsi, free_clusters, NULL );
    xfree( fsi );
}
