/*
 * FATENT.H - a FAT directory entry (CMD\LIB\FATENT.C): its layout, the
 * VFAT long name in front of it gathered and checked, its 8.3 name as
 * text, and names matched against wildcards.  The layout is for every
 * program that reads directories off the disk (CHKDSK, SCANDISK,
 * DEFRAG, LABEL); the code is for CHKDSK and SCANDISK.
 */
#ifndef FATENT_H
#define FATENT_H

#include "types.h"

/* the 32 bytes of an entry */
#define DE_NAME      0
#define DE_ATTR     11
#define DE_NTRES    12
#define DE_CTENTH   13
#define DE_CTIME    14
#define DE_CDATE    16
#define DE_ADATE    18
#define DE_CLUSHI   20
#define DE_TIME     22
#define DE_DATE     24
#define DE_CLUSLO   26
#define DE_SIZE     28
#define DE_LEN      32

#define A_RDONLY  0x01
#define A_HIDDEN  0x02
#define A_SYSTEM  0x04
#define A_VOLID   0x08
#define A_DIR     0x10
#define A_ARCH    0x20
#define A_LFN     0x0F          /* RDONLY|HIDDEN|SYSTEM|VOLID */
/* reserved bits ignored */
#define IS_LFN( ent ) (((ent)[DE_ATTR] & 0x3F) == A_LFN)

#define DEL_MARK  0xE5          /* deleted entry */

/* a long name */
#define LFN_MAX 255
typedef struct {
    int          active;        /* collecting a run of LFN entries    */
    int          ok;            /* run is consistent so far           */
    unsigned int start;         /* index of the first entry of run    */
    int          expect;        /* next sequence number expected      */
    uint8_t      sum;           /* checksum every entry must carry    */
    uint16_t     name[LFN_MAX + 14];
    int          len;           /* characters (from first entry)      */
} LFNRUN;

uint8_t lfn_checksum( const uint8_t *sfn );
void    lfn_begin( LFNRUN *run );
int     lfn_add( LFNRUN *run, const uint8_t *ent, unsigned int idx ); /* 0 = previous run broken */
int     lfn_match( LFNRUN *run, const uint8_t *sfn );                 /* complete & valid for sfn */
void    lfn_oem( const LFNRUN *run, char *out );                      /* LFN_MAX+1 bytes */
void    sfn_name( const uint8_t *ent, char *out );                    /* "NAME.EXT", 13 bytes */
int     sfn_is_dot( const uint8_t *ent );                             /* 1 = ".", 2 = ".." */
int     wild_match( const char *pat, const char *name );
int     fcb_match( const char *pat, const uint8_t *sfn );

#endif
