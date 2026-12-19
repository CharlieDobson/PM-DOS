/*
 * CHKDSK.H - shared definitions for CHKDSK/32.
 */
#ifndef CHKDSK_H
#define CHKDSK_H

#include "types.h"
#include "rt.h"
#include "sys.h"
#include "msg.h"
#include "fat.h"
#include "fatent.h"

/* cluster map flags (vol.map, one byte per cluster) */
#define MF_USED    0x01          /* claimed by a file or directory          */
#define MF_SEEN    0x02          /* lost chain scan: visited                */
#define MF_BAD     0x04          /* marked bad in the FAT                   */
#define MF_LOST    0x08          /* allocated but claimed by nothing        */
#define MF_CROSS   0x10          /* claimed more than once                  */
#define MF_HEAD    0x80          /* lost chain scan: first cluster of chain */

typedef struct {
    int   drive;
    int   dofix;                /* /F */
    int   noisy;                /* /V */
    char *filespec;             /* [path]filename to check, or NULL */
} OPTIONS;

typedef struct {
    unsigned int hid_cnt;
    uint32_t     hid_clus;
    unsigned int dir_cnt;
    uint32_t     dir_clus;
    unsigned int fil_cnt;
    uint32_t     fil_clus;
    uint32_t     root_clus;        /* FAT32 root directory clusters */
    uint32_t     bad_clus;
    unsigned int orph_cnt;         /* recovered (or would-be) files  */
    uint32_t     orph_clus;
    uint32_t     lost_kept;        /* lost clusters left allocated   */
    unsigned int cross_cnt;
    int          ftrunc;           /* part of the tree was not processed */
} STATS;

extern OPTIONS opt;
extern STATS   st;

/* MAIN.C */
void chkdsk_main( void );       /* called by each SYS_*.C entry point */
void chkdsk_abort( void );      /* unlock the drive and exit 255      */

/* SCAN.C */
void     scan_pass1( void );
void     scan_pass2( void );
void     nofix_notice( void );
int      errors_seen( void );
void     report_error( const char *path, const char *text );
int      prompt_yn( const char *text );
uint32_t entry_first( const uint8_t *ent );
void     entry_set_first( uint8_t *ent, uint32_t clus );
void     entry_stamp( uint8_t *ent );
int      dir_fix( DIRBUF *dir, unsigned int idx );

/* LOST.C */
void lost_chains( void );

/* FRAG.C */
void frag_check( void );

#endif
