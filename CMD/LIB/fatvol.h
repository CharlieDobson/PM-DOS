/*
 * FATVOL.H - a FAT volume as CHKDSK, SCANDISK, DEFRAG and LABEL see it:
 *
 *   FATVOL.C   the BPB and the volume's geometry, its sectors, its file
 *              allocation table (held whole, or a FAT32 FAT through a
 *              window of blocks), the FSInfo sector, a directory buffer
 *              let go of, an entry's sector written, an entry's first
 *              cluster: all that DEFRAG and LABEL link
 *   FATDIR.C   directories read into memory whole, an entry's stamp,
 *              one more cluster for a FAT32 root, and lost chains made
 *              files in the root: CHKDSK's and SCANDISK's
 *   FATWALK.H  a path walked by name, and which files are in pieces
 *
 * One VOLUME, "vol", for whichever of the four programs links these.
 * Where the four do a thing differently the program says which way:
 * vol_open's FV_* flags, the window's size and what a block that stops
 * reading does (fat_use_window), fat_whole's flags, dir_extend's DX_*
 * flags, find_chains' "fresh", vol.chain_need.  Each program keeps for
 * itself only what is its own: how it reads the FAT in and writes it
 * back, and what it says.
 */
#ifndef FATVOL_H
#define FATVOL_H

#include "types.h"
#include "rt.h"
#include "rt64.h"
#include "d32disk.h"
#include "fatent.h"

/* cluster map flags (vol.map, one byte per cluster) */
#define MF_USED    0x01         /* claimed by a file or directory          */
#define MF_SEEN    0x02         /* lost chain scan: visited                */
#define MF_BAD     0x04         /* marked bad in the FAT                   */
#define MF_LOST    0x08         /* allocated but claimed by nothing        */
#define MF_CROSS   0x10         /* claimed more than once                  */
#define MF_INFAT   0x20         /* SCANDISK: in use in the FAT when
                                   check_fats read it                     */
#define MF_CUR     0x40         /* SCANDISK: claimed by the chain being
                                   walked now                             */
#define MF_HEAD    0x80         /* lost chain scan: first cluster of chain */

typedef struct {
    int      drive;             /* 0 = A:                                  */
    int      fattype;           /* 12, 16 or 32 (0: LABEL's exFAT)         */
    uint32_t bps;               /* bytes per sector                        */
    uint32_t spc;               /* sectors per cluster                     */
    uint32_t bpc;               /* bytes per cluster                       */
    uint32_t rsvd;              /* reserved sectors                        */
    uint32_t nfats;
    uint32_t fatsz;             /* sectors per FAT                         */
    uint32_t root_ents;         /* FAT12/16 root directory entries         */
    uint32_t root_sec;          /* FAT12/16 first root directory sector    */
    uint32_t root_secs;         /* FAT12/16 root directory sectors         */
    uint32_t root_clus;         /* FAT32 first root directory cluster      */
    uint32_t data_sec;          /* first sector of cluster 2               */
    uint32_t tot_sec;
    uint32_t nclus;             /* number of data clusters                 */
    uint32_t maxclus;           /* highest valid cluster number (nclus+1)  */
    uint32_t eoc_min;           /* entries >= this end a chain             */
    uint32_t bad_val;           /* bad cluster marker                      */
    uint32_t eoc_val;           /* value written to end a chain            */
    int      mirror;            /* FAT32: all FATs kept in step            */
    uint32_t active_fat;        /* FAT32: the FAT used when they are not   */
    uint32_t fsinfo_sec;        /* FAT32: FSInfo sector, 0 = none          */
    uint32_t backup_sec;        /* FAT32: the backup boot sector, 0 = none */
    int      has_serial;
    uint32_t serial;            /* 0 when there is none                    */
    uint8_t  media;             /* the BPB's media descriptor              */
    int      boot_ok;           /* the boot sector itself gave the BPB     */
    char     label[12];         /* the BPB's label, or ""                  */
    int      exfat;             /* LABEL: exFAT, fattype 0, rsvd the FAT's
                                   offset and root_clus the root's cluster */
    uint8_t *fat;               /* the FAT held whole, or NULL (a window)  */
    uint32_t fatbytes;          /* the part of a FAT that describes clusters */
    uint8_t *map;               /* one flag byte per cluster (MF_*)        */
    uint8_t  chain_need;        /* CHKDSK: dir_load_chain follows only
                                   clusters the map has these flags for    */
    int      writes;            /* CHKDSK: /F, fixes go to the disk        */
    int      fat_dirty;         /* CHKDSK: fat_set has changed something   */
    int      free_known;        /* CHKDSK: nfree is the FAT's free count   */
    uint32_t nfree;             /* ...kept by fat_set once that is so      */
} VOLUME;

extern VOLUME vol;

#define CLUS_OK( clus ) ((clus) >= 2 && (clus) <= vol.maxclus)
#define IS_EOC( val )   ((val) >= vol.eoc_min)

/* no directory is read past 65536 entries, as in the DOS kernel */
#define MAX_DIR_BYTES (65536ul * 32ul)

/* ------------------------------------------------------------------ */
/* FATVOL.C: the volume                                                */
/* ------------------------------------------------------------------ */

/* vol_open's ways */
#define FV_CLEAR    0x01        /* vol emptied first                       */
#define FV_NEED_DPB 0x02        /* no DPB for the drive: no volume         */

/* The volume in "drive": its BPB into vol (bpb_choose).  0, or -1 when
   there is no BPB to go by.  A program that has sectors fail for its
   tests calls bad_load first. */
int      vol_open( int drive, unsigned int how );
int      bpb_parse( const uint8_t *boot );          /* 0 = a FAT BPB, into vol */
int      bpb_choose( const uint8_t *boot, const uint8_t *dpb );
uint32_t clus_lba( uint32_t clus );

/* Sectors that are to fail, for the tests: the variable (SDBAD, DFBAD)
   holds X:n[,n...]; those sectors of drive X: answer a data error to
   every transfer that touches them.  Nothing fails until this is
   called. */
void     bad_load( const char *var, int drive );
int      bad_in( uint32_t lba, uint32_t count );

/* "count" sectors from "lba" on, read (XF_READ) or written (a WR_*
   kind), no more than SYS_MAX_XFER in one transfer.  "look", if given,
   is asked before each transfer, and a nonzero answer ends the work
   there: XF_STOPPED.  Otherwise 0 or a DOS error code.  A write goes
   to xfer_note first, when a program has set it; WR_NOUNDO and any
   other bit above the kind are for xfer_note alone. */
#define XF_READ     (-1)        /* xfer_secs: a read, not a WR_* write    */
#define XF_STOPPED  (-1)        /* ...ended by "look"                      */
#define WR_NOUNDO   0x100       /* SCANDISK: written into a cluster nothing
                                   used, so the Undo file need not keep
                                   what was there                         */
extern void (*xfer_note)( uint32_t lba, uint32_t count, const void *buf, int kind );
int      xfer_secs( uint32_t lba, uint32_t count, void *buf, int kind, int (*look)( void ) );
int      read_secs( uint32_t lba, uint32_t count, void *buf );
int      write_secs( uint32_t lba, uint32_t count, const void *buf, int kind );

/* the FAT: how much of it describes clusters (vol.fatbytes), and the
   copies the volume keeps (all of them, or FAT32's active one) */
void     fat_extent( void );
int      fat_copy_kept( unsigned int copy );

/* The FAT held whole (vol.fat, two bytes more, zeroed: a FAT12 entry
   at the end is read in two), with a flag for each sector a change
   touches when "flags" is set - for fat_commit - or without.  No
   memory ends the program (out_of_memory). */
void     fat_whole( int flags );

/* A FAT32 FAT read through a window of 4K blocks from copy "copy":
   "clean" blocks are held before the least recently used unchanged one
   is used again (a changed block is never dropped), and a block that
   will not read is handed to "lost", which does not return.  Copy
   "copy" is also what fat_forget reads a whole FAT again from. */
#define FW_BLOCK    4096u       /* a multiple of any sector size */
void     fat_use_window( unsigned int clean, unsigned int copy, void (*lost)( unsigned int copy ) );
void     fat_drop( void );         /* the FAT, window and flags let go of */

uint32_t fat_get( uint32_t clus );
void     fat_set( uint32_t clus, uint32_t val );
const uint8_t *fat_piece( uint32_t off );   /* the FAT from byte off on: to the
                                               block's end in a window */
const uint8_t *fat_entry_sec( uint32_t clus );  /* the sector holding clus's
                                                   entry (FAT16/32) */
int      fat_commit( void );       /* what changed, to every copy kept */
void     fat_forget( void );       /* changes not yet written are dropped */
int      fat_write_blocks( uint32_t first, int stop );   /* the changed window
                                   blocks to the copy at "first"; "stop" at
                                   the first refusal */
int      fat_read_through( unsigned int copy, uint8_t *buf );  /* every block of a
                                   copy read, into buf (FW_BLOCK bytes): 0 = all */
void     fat_blocks_clean( void ); /* ...and then marked unchanged */
uint32_t fat_free_after( uint32_t clus );  /* a cluster nothing uses, 0 = none */
uint32_t fat_count_free( void );
/* What a pass over the whole FAT found, kept while nothing in the
   working FAT can have changed: fat_mark() remembers the FAT as it is
   now and fat_unchanged() says whether it still is; fat_free_is() is
   the free clusters counted, for fat_count_free(). */
void     fat_mark( void );
int      fat_unchanged( void );
void     fat_free_is( uint32_t nfree );

/* FAT32: the FSInfo sector keeps a free cluster count (and where a
   search for one might start); fsinfo_kept says whether the volume has
   one, and fsinfo_set reads it into "fsi" (a sector's room) and writes
   it back when the count, or the hint if "next" is given, says
   otherwise */
int      fsinfo_kept( void );
void     fsinfo_set( uint8_t *fsi, uint32_t free_clusters, const uint32_t *next );

/* ------------------------------------------------------------------ */
/* directories in memory                                               */
/* ------------------------------------------------------------------ */

/* A directory read into memory.  A FAT12/16 root has fixed_root set;
   everything else is a list of clusters.  CHKDSK and SCANDISK hold one
   whole (nent = cap); DEFRAG as far as its end mark (DEFRAG\VOL.C). */
typedef struct {
    int          fixed_root;
    U32LIST      clus;
    unsigned int nent;          /* 32-byte entries in data */
    unsigned int cap;           /* DEFRAG: ...in all of its sectors */
    uint8_t     *data;
} DIRBUF;

/* FATVOL.C */
void     dir_free( DIRBUF *dir );
int      dir_write_entry( DIRBUF *dir, unsigned int idx );   /* the sector it is in */
uint32_t entry_first( const uint8_t *ent );
void     entry_set_first( uint8_t *ent, uint32_t clus );

/* FATDIR.C: read in whole (DEFRAG holds its own as far as their end
   marks, DEFRAG\VOL.C) */
int      dir_load_root( DIRBUF *dir );     /* the FAT's chain on FAT32 */
int      dir_load_list( DIRBUF *dir, const U32LIST *clus );
/* the chain from "first" through the FAT as it stands: at most "limit"
   clusters (0 = all), and only clusters the map gives vol.chain_need */
int      dir_load_chain( DIRBUF *dir, uint32_t first, uint32_t limit );
int      dir_load_first( DIRBUF *dir, uint32_t first );  /* 0 = the root */
void     entry_stamp( uint8_t *ent );   /* now: written, made, used */

/* FAT32 only: one zeroed cluster more for a directory (the root), the
   FAT on the disk as it goes when vol.writes is set or DX_WRITE asks:
   the new cluster's end mark, then the link to it, each through
   "put" (the FAT entry of a cluster to every copy kept; 0 = written).
   0; -1 when there is no room for one (not FAT32, more chain than was
   loaded, no free cluster), or a write was refused, or (without
   DX_MEMORY_ENDS) no memory. */
#define DX_FROM_LAST   0x01     /* the first free cluster after the
                                   directory's last; else from cluster 2 */
#define DX_MEMORY_ENDS 0x02     /* no memory for the grown directory ends
                                   the program (xalloc)                   */
#define DX_TAKE_FIRST  0x04     /* the directory takes the grown copy
                                   before the FAT is touched; else after,
                                   and a refused write leaves it as it was */
#define DX_NOUNDO      0x08     /* the zeros written WR_NOUNDO             */
#define DX_REFUSED_2   0x10     /* a refused write answers -2, not -1      */
#define DX_WRITE       0x20     /* the writes whatever vol.writes says     */
int      dir_extend( DIRBUF *dir, unsigned int how, int (*put)( uint32_t clus ) );

/* Lost chains.  find_chains follows each chain of MF_LOST clusters from
   its head and ends it where it leaves the lost set, loops, or merges
   into a chain already seen; a chain that runs into another's head
   takes it in.  With "cut" the FAT is made to say so; "fresh" clears
   the map's MF_SEEN and MF_HEAD first.  The number of chains. */
unsigned int find_chains( int cut, int fresh );
uint32_t chain_length( uint32_t clus );
/* the next FILEnnnn.CHK name, from *seq on, that the root has not: 1,
   in name[11]; 0 when there is none up to FILE9999 */
int      next_name( const DIRBUF *root, uint8_t *name, unsigned int *seq );
/* A free entry of the root from *pos on, a deleted one or the end mark,
   into *slot: 0.  Else the root grown by a cluster (FAT32, dir_extend
   with "how" and "put"; *grown counts them) and looked at again, or
   what dir_extend answered when it could not be. */
int      free_slot( DIRBUF *root, unsigned int *pos, unsigned int *slot, unsigned int *grown,
                    unsigned int how, int (*put)( uint32_t clus ) );

#endif
