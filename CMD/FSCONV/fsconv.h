/*
 * FSCONV.H - shared definitions for FSCONV.EXE, which converts a FAT16
 * drive to FAT32 in place.  One way: nothing turns FAT32 back.
 *
 *   MAIN.C     the command line, the checks, the question, the order
 *              of the work and the end
 *   WALK.C     the FAT read and checked, every directory walked, and
 *              the FAT32 layout worked out
 *   MOVE.C     what is in the way of the new FATs moved, as FAT16
 *   NEWFAT.C   the FAT32 directories and FATs written, the boot sector
 *              that makes the drive FAT32, and what is done after
 *   MSG.C      every word the program says
 *   SYS_D32.C  the PM-DOS calls (SYS_NT.C: an image file, for tests)
 *   FSBOOT.ASM the PM-DOS FAT32 boot sector and stage 2 (BOOTIMG.INC)
 *
 * THE LAYOUT.  FAT32's reserved area is made big enough to hold the
 * whole of the FAT16 boot sector, FATs and root directory, so nothing
 * FAT16 needs is written over until the drive is already FAT32.  The
 * new FATs go where the first data clusters were; whatever is there
 * is moved first (MOVE.C), and the drive stays a sound FAT16 drive at
 * every write.  Cluster 2 of the FAT32 drive is placed so that every
 * old cluster boundary is a new one too: an old cluster of r times
 * the new size is r new clusters, and file data never moves.  The
 * directories are written again, as FAT32 directories, into clusters
 * FAT16 has free, and the FATs are made from the old FAT.  One sector
 * - the boot sector - then turns the drive from the one to the other.
 */
#ifndef FSCONV_H
#define FSCONV_H

#include "fatvol.h"
#include "sys.h"
#include "msg.h"

/* the 4400h drive bits for a file handle are 0.73's */
#define FSCONV_NEEDS_PMDOS PM_VERSION( 0, 73 )

/* exit codes */
#define EX_DONE     0           /* the drive is FAT32                      */
#define EX_NOTHING  1           /* nothing was done: the command line, the
                                   drive, a refusal, the answer No         */
#define EX_ERRORS   2           /* the drive has errors: SCANDISK first    */
#define EX_NOROOM   3           /* not enough free space                   */
#define EX_DISK     4           /* a disk error, or PM-DOS refused the new
                                   drive: still FAT16 (or FAT32, said)     */
#define EX_MEMORY   8

/* the least drive converted, in sectors of 512 bytes: FAT32 is not made
   below 512MB, as FORMAT has it (FAT32_MINSECS in PMDOS.INC) */
#define FAT32_MIN   1048576ul

/* FAT32 needs this many clusters at the least (the kernel decides by
   the count) */
#define FAT32_MINCLUS 65525ul

/* the reserved sectors of the FAT32 drive when it is finished */
#define NEW_FSINFO   1          /* FSInfo                                  */
#define NEW_BKBOOT   6          /* the backup boot sector                  */
#define NEW_FSICOPY  7          /* the backup FSInfo                       */
#define NEW_STAGE2   9          /* stage 2 of the boot code (S2_START32)   */
#define STAGE2_SECS  8          /* S2_SECTORS                              */
#define S2_FIELD     0x1F8      /* where stage 1 finds stage 2's sector    */

/* what an old cluster is (cmap: the low three bits) and how many new
   clusters of it are used (the bits above) */
#define CK_FREE      0
#define CK_FILE      1
#define CK_DIR       2
#define CK_BAD       3
#define CK_HOST      4          /* free in FAT16, and holds new directories */
#define CK_MASK      7
#define CK_USE_SHIFT 3
#define CK_KIND( clus )  (cmap[clus] & CK_MASK)
#define CK_USED( clus )  ((uint32_t)(cmap[clus] >> CK_USE_SHIFT))

/* a directory: dirs[0] is the root, and the subdirectories of one
   directory follow each other, in the order of their entries */
typedef struct {
    uint32_t first;             /* first cluster, as it is now; 0: root    */
    uint32_t parent;            /* dirs[] index of the parent (root: 0)    */
    uint32_t used;              /* entries before the end mark             */
    uint32_t child;             /* dirs[] index of the first subdirectory  */
    uint32_t nchild;            /* how many subdirectories                 */
    uint32_t pos;               /* the first of its new clusters' places   */
    uint32_t count;             /* how many new clusters it takes          */
} DIRINFO;

/* what points at an old cluster that has to move (zone[clus - 2]) */
typedef struct {
    uint32_t prev;              /* the cluster whose FAT entry it is, or 0
                                   for a first cluster                     */
    uint32_t dir;               /* a first cluster: the directory whose
                                   entry names it (dirs[] index)           */
    uint32_t ent;               /* ...and the entry's index in it          */
    uint32_t self;              /* a directory's first cluster: its dirs[]
                                   index plus 1; 0 for anything else       */
} ZONEREF;

/* the FAT32 drive being made */
typedef struct {
    uint32_t spc;               /* sectors per cluster                     */
    uint32_t bpc;               /* bytes per cluster                       */
    uint32_t ratio;             /* new clusters in an old one              */
    uint32_t rsvd;              /* reserved sectors                        */
    uint32_t spf;               /* sectors per FAT (two FATs)              */
    uint32_t data;              /* first sector of cluster 2               */
    uint32_t nclus;             /* clusters                                */
    uint32_t base;              /* new clusters between the old cluster 2
                                   and the new one                         */
    uint32_t zone;              /* old clusters 2 to this lie where the new
                                   FATs and reserved sectors go            */
    uint32_t root;              /* the root directory's first cluster      */
    uint32_t fsinfo;            /* FSInfo until the end: the old data start */
    uint32_t stage2;            /* stage 2 until the end: just after it    */
    uint32_t nfree;             /* free clusters                           */
    uint32_t next_free;         /* the first of them                       */
} NEWVOL;

extern NEWVOL    nv;
extern int       drive;         /* 0 = A:                                  */
extern uint8_t  *cmap;          /* one byte per old cluster                */
extern DIRINFO  *dirs;
extern uint32_t  ndirs;
extern ZONEREF  *zone;          /* old clusters 2 to nv.zone               */
extern uint32_t  in_zone;       /* how many of those are used              */
extern uint32_t  positions;     /* new directory clusters in all           */
extern int       flag_kept;     /* the kernel keeps a clean-shutdown flag  */

/* MAIN.C: the ends.  Each says what happened, and where writing has
   begun whether the drive is still FAT16 or already FAT32, and exits. */
void fsconv_main( void );       /* called by each SYS_*.C entry point     */
void finish( int code );
void disk_fail( int code, int writing );    /* a disk error              */
void tree_fail( void );         /* the drive has errors: SCANDISK         */
void tree_fail_fats( void );    /* ...the FAT copies differ               */
void zone_bad_fail( void );     /* bad clusters where the new FATs go     */
void changed_fail( void );      /* the drive is not what was read         */
void verify_fail( void );       /* a write did not read back the same     */
void commit_refused( void );    /* the kernel would not mount FAT32       */
void committed( void );         /* the drive is FAT32 from here on        */
void work_add( uint32_t units );            /* progress                  */

/* WALK.C */
int      entry_kind( const uint8_t *ent );  /* EK_*                      */
#define EK_END      0           /* the end mark                            */
#define EK_DELETED  1
#define EK_LFN      2
#define EK_LABEL    3
#define EK_DOT      4
#define EK_DOTDOT   5
#define EK_FILE     6
#define EK_DIR      7
void     fat16_load( void );
int      plan_layout( void );   /* 0, or -1: the drive cannot be FAT32    */
void     tree_read( void );
uint32_t free_above_zone( void );           /* free clusters past the zone */
uint32_t new_used( void );      /* FAT32 clusters the drive will use      */
int      chain_sector( uint32_t dir, uint32_t ent, uint32_t *lba );     /* entry's sector */
uint32_t new_clus( uint32_t old, uint32_t part );   /* old cluster's part  */
void     walk_free( void );

/* MOVE.C */
void     zone_clear( void );

/* NEWFAT.C */
int      boot_keep( void );     /* the FAT16 boot sector read and kept    */
uint32_t hosts_needed( void );
void     fat32_make( void );    /* directories, FATs, FSInfo, stage 2     */
void     fat32_commit( void );  /* the boot sector: the drive is FAT32    */
void     fat32_finish( void );  /* the reserved sectors made final        */
void     newfat_free( void );

/* FSBOOT.ASM: the PM-DOS FAT32 boot sector (512 bytes) and stage 2 */
typedef struct {
    const uint8_t *fat32;
    const uint8_t *stage2;
    uint32_t       stage2_len;
} BOOTIMAGES;

extern const BOOTIMAGES boot_images;

#endif
