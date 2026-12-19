/*
 * FATVOL.C - a FAT volume (FATVOL.H): the BPB, the sectors, the file
 * allocation table, the FSInfo sector, a directory buffer and an
 * entry's first cluster.  CHKDSK's FAT.C, SCANDISK's and DEFRAG's VOL.C
 * and LABEL's FAT.C each kept a copy of this; where they did a thing
 * differently the program says which way.  LABEL, which reads two FAT
 * entries at the most and exFAT's too, keeps its own window onto the
 * FAT (LABEL\FAT.C).
 *
 * THE FAT is held one of two ways.  WHOLE (fat_whole): FAT12 and FAT16
 * everywhere, and DEFRAG's FAT32, which it asks about all over the
 * drive for every file it moves.  With "flags" a change marks the
 * sectors it touches, and fat_commit() writes those sectors and no
 * others, to every copy the volume keeps.  Through a WINDOW of 4K
 * blocks (fat_use_window): a FAT32 FAT for CHKDSK and SCANDISK, which
 * have no ceiling on it otherwise - four bytes a cluster - so the only
 * table that grows with the volume is the cluster map.  A block that
 * has been changed is never dropped from the window: SCANDISK writes
 * them at each repair (fat_commit), CHKDSK when it ends (its FAT.C).
 * When every block in the window has been changed the window grows
 * instead.  CHKDSK holds 16 blocks before it uses one again and
 * SCANDISK 64.
 */
#include "fatvol.h"

VOLUME vol;
void (*xfer_note)( uint32_t lba, uint32_t count, const void *buf, int kind );

/* ------------------------------------------------------------------ */
/* sectors that are to fail, for the tests                             */
/* ------------------------------------------------------------------ */

#define BAD_MAX 64

static uint32_t bad_secs[BAD_MAX];
static int bad_count;

void bad_load( const char *var, int drive )
{
    const char *list = sys_getenv( var );
    uint32_t val;

    bad_count = 0;
    if ( list == NULL || ch_upper( list[0] ) != 'A' + drive || list[1] != ':' ) {
        return;
    }
    list += 2;
    while ( *list >= '0' && *list <= '9' && bad_count < BAD_MAX ) {
        for ( val = 0; *list >= '0' && *list <= '9'; list++ ) {
            val = val * 10 + (uint32_t)(*list - '0');
        }
        bad_secs[bad_count++] = val;
        if ( *list == ',' ) {
            list++;
        }
    }
}

int bad_in( uint32_t lba, uint32_t count )
{
    int index;

    for ( index = 0; index < bad_count; index++ ) {
        if ( bad_secs[index] >= lba && bad_secs[index] - lba < count ) {
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* boot sector                                                         */
/* ------------------------------------------------------------------ */

int bpb_parse( const uint8_t *boot )
{
    uint32_t bps = RD16( boot + 11 ), spc = boot[13], rsvd = RD16( boot + 14 );
    uint32_t nfats = boot[16], rootents = RD16( boot + 17 );
    uint32_t tot16 = RD16( boot + 19 ), fatsz16 = RD16( boot + 22 ),
        tot32 = RD32( boot + 32 );
    uint32_t fatsz, fats, tot, rootsecs, data, nclus, cap, maxv, ext, sig_off;
    uint64_t fatbytes;
    int index;

    if ( bps < 128 || bps > 4096 || (bps & (bps - 1)) ) {
        return -1;
    }
    if ( spc == 0 || (spc & (spc - 1)) ) {
        return -1;
    }
    if ( rsvd == 0 || nfats == 0 ) {
        return -1;
    }
    fatsz = fatsz16 ? fatsz16 : RD32( boot + 36 );
    tot = tot16 ? tot16 : tot32;
    if ( fatsz == 0 || tot == 0 || fatsz > 0xFFFFFFFFul / nfats ) {
        return -1;
    }
    rootsecs = (rootents * 32 + bps - 1) / bps;
    /* each region must fit in what is left of the volume, so that no
       sum can wrap and put the root or the data over the FATs */
    fats = nfats * fatsz;
    if ( rsvd >= tot || fats >= tot - rsvd || rootsecs >= tot - rsvd - fats ) {
        return -1;
    }
    data = rsvd + fats + rootsecs;
    nclus = (tot - data) / spc;
    if ( nclus == 0 ) {
        return -1;
    }

    /* a zero 16-bit FAT size marks the FAT32 BPB layout (as the DOS 7.1
       kernel decides); otherwise the cluster count picks FAT12/16 */
    if ( fatsz16 == 0 ) {
        vol.fattype = 32;
        maxv = 0x0FFFFFF6ul;
    } else if ( nclus < 4085 ) {
        vol.fattype = 12;
        maxv = 0xFF6;
    } else {
        vol.fattype = 16;
        maxv = 0xFFF6;
    }

    /* never trust more clusters than the FAT can describe */
    fatbytes = mul32( fatsz, bps );
    if ( hi32( fatbytes ) ) {
        cap = 0xFFFFFFFFul;
    } else if ( vol.fattype == 12 ) {
        cap = lo32( fatbytes ) / 3 * 2;
    } else {
        cap = lo32( fatbytes ) / (uint32_t)(vol.fattype / 8);
    }
    if ( nclus + 1 > maxv ) {
        nclus = maxv - 1;
    }
    if ( nclus + 2 > cap ) {
        nclus = cap - 2;
    }

    vol.bps = bps;
    vol.spc = spc;
    vol.bpc = bps * spc;
    vol.rsvd = rsvd;
    vol.nfats = nfats;
    vol.fatsz = fatsz;
    vol.root_ents = rootents;
    vol.root_sec = rsvd + nfats * fatsz;
    vol.root_secs = rootsecs;
    vol.data_sec = data;
    vol.tot_sec = tot;
    vol.nclus = nclus;
    vol.maxclus = nclus + 1;
    vol.media = boot[21];
    vol.mirror = 1;
    vol.active_fat = 0;
    vol.fsinfo_sec = 0;
    vol.backup_sec = 0;
    vol.root_clus = 0;
    vol.has_serial = 0;
    vol.serial = 0;
    vol.label[0] = 0;

    switch ( vol.fattype ) {
    case 12:
        vol.eoc_min = 0xFF8;    vol.bad_val = 0xFF7;    vol.eoc_val = 0xFFF;
        break;
    case 16:
        vol.eoc_min = 0xFFF8;   vol.bad_val = 0xFFF7;   vol.eoc_val = 0xFFFF;
        break;
    default:
        vol.eoc_min = 0x0FFFFFF8ul;
        vol.bad_val = 0x0FFFFFF7ul;
        vol.eoc_val = 0x0FFFFFFFul;
        break;
    }

    sig_off = 38;
    if ( vol.fattype == 32 ) {
        ext = RD16( boot + 40 );
        if ( ext & 0x80 ) {
            vol.mirror = 0;
            vol.active_fat = ext & 0x0F;
            if ( vol.active_fat >= nfats ) {
                vol.active_fat = 0;
            }
        }
        vol.root_clus = RD32( boot + 44 );
        vol.fsinfo_sec = RD16( boot + 48 );
        if ( vol.fsinfo_sec == 0xFFFF || vol.fsinfo_sec >= rsvd ) {
            vol.fsinfo_sec = 0;
        }
        vol.backup_sec = RD16( boot + 50 );
        if ( vol.backup_sec == 0xFFFF || vol.backup_sec >= rsvd ) {
            vol.backup_sec = 0;
        }
        sig_off = 66;
    }
    /* the extended boot signature: 28h has the serial, 29h the label
       and the file system's name after it too */
    if ( boot[sig_off] == 0x29 || boot[sig_off] == 0x28 ) {
        vol.has_serial = 1;
        vol.serial = RD32( boot + sig_off + 1 );
        if ( boot[sig_off] == 0x29 ) {
            mem_cpy( vol.label, boot + sig_off + 5, 11 );
            vol.label[11] = 0;
            for ( index = 10; index >= 0 && vol.label[index] == ' '; index-- ) {
                vol.label[index] = 0;
            }
        }
    }
    return 0;
}

/*
 * The BPB the volume is read by: the boot sector's ("boot", NULL when
 * it would not read), or when that is no FAT BPB the system's DPB as a
 * boot sector ("dpb", NULL when there is none).  The system transfers
 * sectors in its own (DPB) size, so a boot sector that disagrees with
 * the DPB must not size the transfer buffers: the DPB's BPB is taken
 * then, with the boot sector's serial and label.  vol.boot_ok says
 * whether the boot sector gave a BPB.  0, or -1 when there is none.
 */
int bpb_choose( const uint8_t *boot, const uint8_t *dpb )
{
    int has_serial;
    uint32_t serial;
    char label[12];

    vol.boot_ok = 0;
    if ( boot == NULL || bpb_parse( boot ) != 0 ) {
        if ( dpb == NULL || bpb_parse( dpb ) != 0 ) {
            return -1;
        }
        return 0;
    }
    vol.boot_ok = 1;
    if ( dpb != NULL && RD16( dpb + 11 ) != vol.bps ) {
        has_serial = vol.has_serial;
        serial = vol.serial;
        str_cpy( label, vol.label );
        if ( bpb_parse( dpb ) != 0 ) {
            return -1;
        }
        vol.has_serial = has_serial;
        vol.serial = serial;
        str_cpy( vol.label, label );
    }
    return 0;
}

int vol_open( int drive, unsigned int how )
{
    uint8_t *boot = (uint8_t *)xzalloc( 4096 );
    uint8_t *dpb = (uint8_t *)xzalloc( 512 );
    int rc, have_dpb, have_boot;

    if ( how & FV_CLEAR ) {
        mem_set( &vol, 0, sizeof( vol ) );
    }
    vol.drive = drive;
    have_dpb = sys_get_bpb( drive, dpb ) == 0;
    have_boot = sys_read_sec( drive, 0, 1, 512, boot ) == 0 && !bad_in( 0, 1 );
    rc = bpb_choose( have_boot ? boot : NULL, have_dpb ? dpb : NULL );
    /* every FAT volume the kernel has mounted answers 7302h; without it
       there is no sector size to hold the boot sector's to */
    if ( (how & FV_NEED_DPB) && !have_dpb ) {
        rc = -1;
    }
    xfree( dpb );
    xfree( boot );
    return rc;
}

/* ------------------------------------------------------------------ */
/* sector and cluster I/O                                              */
/* ------------------------------------------------------------------ */

uint32_t clus_lba( uint32_t clus )
{
    return vol.data_sec + (clus - 2) * vol.spc;
}

int xfer_secs( uint32_t lba, uint32_t count, void *buf, int kind, int (*look)( void ) )
{
    uint32_t per = SYS_MAX_XFER / vol.bps, nsec;
    uint8_t *at = (uint8_t *)buf;
    int rc;

    if ( per == 0 ) {
        per = 1;
    }
    if ( kind != XF_READ && xfer_note != NULL ) {
        xfer_note( lba, count, buf, kind );
    }
    while ( count ) {
        if ( look != NULL && look() ) {
            return XF_STOPPED;
        }
        nsec = count < per ? count : per;
        if ( bad_in( lba, nsec ) ) {
            return 23;                          /* a data error */
        }
        if ( kind == XF_READ ) {
            rc = sys_read_sec( vol.drive, lba, nsec, vol.bps, at );
        } else {
            rc = sys_write_sec( vol.drive, lba, nsec, vol.bps, at, kind & 0xFF );
        }
        if ( rc != 0 ) {
            return rc;
        }
        lba += nsec;
        count -= nsec;
        at += nsec * vol.bps;
    }
    return 0;
}

int read_secs( uint32_t lba, uint32_t count, void *buf )
{
    return xfer_secs( lba, count, buf, XF_READ, NULL );
}

int write_secs( uint32_t lba, uint32_t count, const void *buf, int kind )
{
    return xfer_secs( lba, count, (void *)buf, kind, NULL );
}

/* ------------------------------------------------------------------ */
/* the file allocation table                                           */
/* ------------------------------------------------------------------ */

#define FW_NONE     0xFFFFFFFFul

typedef struct {
    uint32_t     off;           /* FAT byte offset of the block             */
    unsigned int used;          /* last use, for least recently used        */
    int          dirty;
    uint8_t     *data;
} FWBLK;

static FWBLK       *fw;
static unsigned int fw_n, fw_cap, fw_tick, fw_last;
static unsigned int fw_copy;    /* the FAT copy the working FAT was read from */
static unsigned int fw_clean;   /* blocks held before one is used again */
static void       (*fw_lost)( unsigned int copy );
/* fw_block and fat_write_blocks, from fat_use_window on: a program that
   holds its FAT whole (DEFRAG) never asks for a window and so links
   none of it */
static FWBLK       *(*fw_find)( uint32_t off );
static int          (*fw_flush)( uint32_t first, int stop );
static uint8_t     *sec_dirty;  /* a whole FAT: a flag for each sector      */
static int          secs_marked;            /* ...and dirty_lo to dirty_hi */
static uint32_t     dirty_lo, dirty_hi;     /* the first and the last flagged */
static int          any_dirty;
/* Bumped whenever what the working FAT says may have changed: a store,
   a load, changes dropped, a block that stopped reading.  What a pass
   over it found holds while the count is the same (fat_mark). */
static uint32_t     fat_changes;
static uint32_t     marked_at = 0xFFFFFFFFul;
static uint32_t     free_count, free_at = 0xFFFFFFFFul;

void fat_extent( void )
{
    uint32_t need, secs;

    if ( vol.fattype == 12 ) {
        need = vol.maxclus + (vol.maxclus >> 1) + 2;
    } else {
        need = (vol.maxclus + 1) * (uint32_t)(vol.fattype / 8);
    }
    secs = (need + vol.bps - 1) / vol.bps;
    if ( secs > vol.fatsz ) {
        secs = vol.fatsz;
    }
    vol.fatbytes = secs * vol.bps;
}

int fat_copy_kept( unsigned int copy )
{
    return vol.mirror || copy == vol.active_fat;
}

void fat_whole( int flags )
{
    uint32_t nsec = vol.fatbytes / vol.bps;

    if ( !flags ) {
        vol.fat = (uint8_t *)try_alloc( vol.fatbytes );
        if ( vol.fat == NULL ) {
            out_of_memory();
        }
        return;
    }
    vol.fat = (uint8_t *)try_alloc( vol.fatbytes + 2 );
    sec_dirty = (uint8_t *)try_alloc( nsec + 2 );
    if ( vol.fat == NULL || sec_dirty == NULL ) {
        out_of_memory();
    }
    mem_set( sec_dirty, 0, nsec + 2 );
    secs_marked = 0;
    vol.fat[vol.fatbytes] = vol.fat[vol.fatbytes + 1] = 0;
}

static FWBLK *fw_block( uint32_t off );

void fat_use_window( unsigned int clean, unsigned int copy, void (*lost)( unsigned int copy ) )
{
    fw_find = fw_block;
    fw_flush = fat_write_blocks;
    fw_clean = clean;
    fw_copy = copy;
    fw_lost = lost;
}

void fat_drop( void )
{
    unsigned int index;

    for ( index = 0; index < fw_n; index++ ) {
        xfree( fw[index].data );
    }
    xfree( fw );
    fw = NULL;
    fw_n = fw_cap = fw_tick = fw_last = 0;
    xfree( vol.fat );
    vol.fat = NULL;
    xfree( sec_dirty );
    sec_dirty = NULL;
    secs_marked = 0;
    any_dirty = 0;
    fat_changes++;
}

/* sectors in the block at byte offset off: the last one may be short */
static uint32_t fw_secs( uint32_t off )
{
    uint32_t len = vol.fatbytes - off;

    return (len < FW_BLOCK ? len : FW_BLOCK) / vol.bps;
}

int fat_read_through( unsigned int copy, uint8_t *buf )
{
    uint32_t off;

    for ( off = 0; off < vol.fatbytes; off += FW_BLOCK ) {
        if ( read_secs( vol.rsvd + copy * vol.fatsz + off / vol.bps, fw_secs( off ), buf ) != 0 ) {
            return -1;
        }
    }
    return 0;
}

/* the block holding FAT byte off, read in if need be */
static FWBLK *fw_block( uint32_t off )
{
    uint32_t base = off - off % FW_BLOCK;
    unsigned int index, victim = FW_NONE, oldest = FW_NONE;
    FWBLK *blk;

    fw_tick++;
    if ( fw_last < fw_n && fw[fw_last].off == base ) {
        fw[fw_last].used = fw_tick;
        return &fw[fw_last];
    }
    for ( index = 0; index < fw_n; index++ ) {
        if ( fw[index].off == base ) {
            fw[index].used = fw_tick;
            fw_last = index;
            return &fw[index];
        }
        if ( !fw[index].dirty && fw[index].used < oldest ) {
            oldest = fw[index].used;
            victim = index;
        }
    }
    if ( fw_n < fw_clean || victim == FW_NONE ) {
        if ( fw_n == fw_cap ) {
            fw_cap = fw_cap ? fw_cap * 2 : fw_clean;
            blk = (FWBLK *)xalloc( fw_cap * sizeof( FWBLK ) );
            if ( fw_n ) {
                mem_cpy( blk, fw, fw_n * sizeof( FWBLK ) );
            }
            xfree( fw );
            fw = blk;
        }
        victim = fw_n++;
        fw[victim].data = (uint8_t *)xalloc( FW_BLOCK );
    }
    blk = &fw[victim];
    blk->off = base;
    blk->used = fw_tick;
    blk->dirty = 0;
    fw_last = victim;
    /* the program read this copy through once already, so a failure
       here is a disk that has changed under it */
    if ( read_secs( vol.rsvd + fw_copy * vol.fatsz + base / vol.bps,
                    fw_secs( base ), blk->data ) != 0 ) {
        mem_set( blk->data, 0, FW_BLOCK );
        blk->off = FW_NONE;                     /* not one to find again */
        fat_changes++;
        fw_lost( fw_copy );
    }
    return blk;
}

/* sector "sec" of a FAT held whole has been changed */
static void sec_changed( uint32_t sec )
{
    if ( sec_dirty == NULL ) {
        return;
    }
    sec_dirty[sec] = 1;
    if ( !secs_marked ) {
        dirty_lo = dirty_hi = sec;
        secs_marked = 1;
    } else if ( sec < dirty_lo ) {
        dirty_lo = sec;
    } else if ( sec > dirty_hi ) {
        dirty_hi = sec;
    }
}

/* FAT16/32: the bytes of FAT entry clus; a write marks them changed */
static uint8_t *fat_entry( uint32_t clus, int write )
{
    uint32_t off = clus * (uint32_t)(vol.fattype / 8);
    FWBLK *blk;

    if ( vol.fat != NULL ) {
        if ( write ) {
            sec_changed( off / vol.bps );
        }
        return vol.fat + off;
    }
    blk = fw_find( off );
    if ( write ) {
        blk->dirty = 1;
    }
    return blk->data + (off - blk->off);
}

uint32_t fat_get( uint32_t clus )
{
    const uint8_t *src;
    uint32_t val;

    if ( clus > vol.maxclus ) {
        return vol.eoc_val;
    }
    switch ( vol.fattype ) {
    case 12:
        src = vol.fat + clus + (clus >> 1);
        val = src[0] | ((uint32_t)src[1] << 8);
        return (clus & 1) ? val >> 4 : val & 0xFFF;
    case 16:
        /* a FAT held whole is read in place: DEFRAG asks this for every
           cluster of every file it looks at */
        return RD16( vol.fat != NULL ? vol.fat + clus * 2 : fat_entry( clus, 0 ) );
    default:
        return RD32( vol.fat != NULL ? vol.fat + clus * 4 : fat_entry( clus, 0 ) ) & 0x0FFFFFFFul;
    }
}

/* CHKDSK counts the free clusters once and has fat_set keep the count
   (vol.free_known) */
void fat_set( uint32_t clus, uint32_t val )
{
    uint8_t *dst;
    uint32_t old, off;
    int      counted = vol.free_known && clus >= 2, was_free = 0, now_free;

    if ( clus > vol.maxclus ) {
        return;
    }
    if ( counted ) {
        was_free = fat_get( clus ) == 0;
    }
    switch ( vol.fattype ) {
    case 12:
        off = clus + (clus >> 1);
        dst = vol.fat + off;
        if ( clus & 1 ) {
            dst[0] = (uint8_t)((dst[0] & 0x0F) | ((val & 0x0F) << 4));
            dst[1] = (uint8_t)(val >> 4);
        } else {
            dst[0] = (uint8_t)val;
            dst[1] = (uint8_t)((dst[1] & 0xF0) | ((val >> 8) & 0x0F));
        }
        sec_changed( off / vol.bps );           /* an entry can lie across two */
        sec_changed( (off + 1) / vol.bps );
        break;
    case 16:
        WR16( fat_entry( clus, 1 ), val );
        break;
    default:
        dst = fat_entry( clus, 1 );
        old = RD32( dst );
        WR32( dst, (old & 0xF0000000ul) | (val & 0x0FFFFFFFul) );
        break;
    }
    any_dirty = 1;
    vol.fat_dirty = 1;
    fat_changes++;
    if ( counted ) {
        now_free = fat_get( clus ) == 0;
        if ( was_free && !now_free ) {
            vol.nfree--;
        } else if ( now_free && !was_free ) {
            vol.nfree++;
        }
    }
}

const uint8_t *fat_piece( uint32_t off )
{
    return vol.fat != NULL ? vol.fat + off : fw_find( off )->data;
}

const uint8_t *fat_entry_sec( uint32_t clus )
{
    uint32_t off = clus * (uint32_t)(vol.fattype / 8);

    return fat_entry( clus, 0 ) - off % vol.bps;
}

int fat_write_blocks( uint32_t first, int stop )
{
    unsigned int index;
    int bad = 0;

    for ( index = 0; index < fw_n; index++ ) {
        if ( fw[index].dirty && fw[index].off != FW_NONE &&
             write_secs( first + fw[index].off / vol.bps, fw_secs( fw[index].off ),
                         fw[index].data, WR_FAT ) != 0 ) {
            if ( stop ) {
                return -1;
            }
            bad = 1;
        }
    }
    return bad ? -1 : 0;
}

void fat_blocks_clean( void )
{
    unsigned int index;

    for ( index = 0; index < fw_n; index++ ) {
        fw[index].dirty = 0;
    }
}

int fat_commit( void )
{
    uint32_t index, first, run, nsec = vol.fatbytes / vol.bps;
    unsigned int copy;
    int bad = 0;

    if ( !any_dirty ) {
        return 0;
    }
    for ( copy = 0; copy < vol.nfats; copy++ ) {
        if ( !fat_copy_kept( copy ) ) {
            continue;
        }
        first = vol.rsvd + copy * vol.fatsz;
        if ( vol.fat == NULL ) {
            if ( fw_flush( first, 0 ) != 0 ) {
                bad = 1;
            }
            continue;
        }
        for ( index = dirty_lo; secs_marked && index <= dirty_hi && index < nsec; index += run ) {
            run = 1;
            if ( !sec_dirty[index] ) {
                continue;
            }
            while ( index + run < nsec && sec_dirty[index + run] ) {
                run++;
            }
            if ( write_secs( first + index, run, vol.fat + index * vol.bps, WR_FAT ) != 0 ) {
                bad = 1;
            }
        }
    }
    if ( secs_marked ) {
        mem_set( sec_dirty + dirty_lo, 0, dirty_hi - dirty_lo + 1 );
        secs_marked = 0;
    }
    fat_blocks_clean();
    any_dirty = 0;
    return bad ? -1 : 0;
}

void fat_forget( void )
{
    unsigned int index;

    if ( !any_dirty ) {
        return;
    }
    fat_changes++;
    /* what was changed and not written is read again when it is wanted */
    if ( vol.fat != NULL ) {
        read_secs( vol.rsvd + fw_copy * vol.fatsz, vol.fatbytes / vol.bps, vol.fat );
        if ( sec_dirty != NULL ) {
            mem_set( sec_dirty, 0, vol.fatbytes / vol.bps );
        }
        secs_marked = 0;
    }
    for ( index = 0; index < fw_n; index++ ) {
        if ( fw[index].dirty ) {
            fw[index].dirty = 0;
            fw[index].off = FW_NONE;
        }
    }
    any_dirty = 0;
}

/* the next cluster after "clus" that the FAT has free and nothing in
   the map has a claim on; round to the start once */
uint32_t fat_free_after( uint32_t clus )
{
    unsigned int tried;
    uint32_t cur = clus;

    for ( tried = 0; tried < vol.nclus; tried++ ) {
        cur++;
        if ( cur > vol.maxclus || cur < 2 ) {
            cur = 2;
        }
        if ( fat_get( cur ) == 0 &&
             (vol.map == NULL || !(vol.map[cur] & (MF_USED | MF_LOST | MF_BAD))) ) {
            return cur;
        }
    }
    return 0;
}

void fat_mark( void )
{
    marked_at = fat_changes;
}

int fat_unchanged( void )
{
    return marked_at == fat_changes;
}

void fat_free_is( uint32_t nfree )
{
    free_count = nfree;
    free_at = fat_changes;
}

uint32_t fat_count_free( void )
{
    uint32_t clus, nfree = 0;

    if ( free_at == fat_changes ) {
        return free_count;
    }
    for ( clus = 2; clus <= vol.maxclus; clus++ ) {
        if ( fat_get( clus ) == 0 ) {
            nfree++;
        }
    }
    fat_free_is( nfree );
    return nfree;
}

/* ------------------------------------------------------------------ */
/* a directory in memory, and an entry's first cluster                 */
/* ------------------------------------------------------------------ */

void dir_free( DIRBUF *dir )
{
    xfree( dir->data );
    dir->data = NULL;
    list_free( &dir->clus );
    dir->nent = dir->cap = 0;
}

int dir_write_entry( DIRBUF *dir, unsigned int idx )
{
    unsigned int off = idx * 32;
    uint32_t lba;

    if ( dir->fixed_root ) {
        lba = vol.root_sec + off / vol.bps;
    } else {
        lba = clus_lba( dir->clus.items[off / vol.bpc] ) + (off % vol.bpc) / vol.bps;
    }
    return write_secs( lba, 1, dir->data + (off / vol.bps) * vol.bps, WR_DIR ) != 0 ? -1 : 0;
}

uint32_t entry_first( const uint8_t *ent )
{
    uint32_t clus = RD16( ent + DE_CLUSLO );

    if ( vol.fattype == 32 ) {
        clus |= (uint32_t)RD16( ent + DE_CLUSHI ) << 16;
    }
    return clus;
}

void entry_set_first( uint8_t *ent, uint32_t clus )
{
    WR16( ent + DE_CLUSLO, clus );
    if ( vol.fattype == 32 ) {
        WR16( ent + DE_CLUSHI, clus >> 16 );
    }
}

/* ------------------------------------------------------------------ */
/* the FSInfo sector                                                   */
/* ------------------------------------------------------------------ */

/* the FSInfo layout assumes at least a 512-byte sector */
int fsinfo_kept( void )
{
    return vol.fattype == 32 && vol.fsinfo_sec != 0 && vol.bps >= 512;
}

void fsinfo_set( uint8_t *fsi, uint32_t free_clusters, const uint32_t *next )
{
    if ( read_secs( vol.fsinfo_sec, 1, fsi ) == 0 &&
         RD32( fsi ) == 0x41615252ul && RD32( fsi + 484 ) == 0x61417272ul &&
         (RD32( fsi + 488 ) != free_clusters || (next != NULL && RD32( fsi + 492 ) != *next)) ) {
        WR32( fsi + 488, free_clusters );
        if ( next != NULL ) {
            WR32( fsi + 492, *next );
        }
        write_secs( vol.fsinfo_sec, 1, fsi, WR_UNKNOWN );
    }
}
