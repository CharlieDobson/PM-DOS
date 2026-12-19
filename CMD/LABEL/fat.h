/*
 * FAT.H - LABEL's part of a volume: the drive opened, sector transfers
 * that end the program when they fail, the root directory and the boot
 * sector label field.  The volume "vol" and its BPB are CMD\LIB\FATVOL.H's.
 */
#ifndef FAT_H
#define FAT_H

#include "fatvol.h"

int      drive_open( int drive );                             /* 0, or a DE_* code */

/* sector transfers; an error is reported and ends the program */
void read_or_end( uint32_t lba, uint32_t count, void *buf );
void write_or_end( uint32_t lba, uint32_t count, const void *buf, int kind );

/*
 * The root directory, read completely into memory.  On FAT32 it is the
 * cluster chain from the BPB; on FAT12/16 the fixed root region.
 */
typedef struct {
    U32LIST      clus;          /* FAT32: the chain, in order               */
    unsigned int nent;          /* 32-byte entries                          */
    uint32_t     nsec;          /* sectors in data                          */
    uint8_t     *data;
    uint8_t     *dirty;         /* one flag per sector of data              */
    int          can_grow;      /* FAT32: chain ends in a proper end mark   */
} ROOTDIR;

void root_load( ROOTDIR *root );
void root_free( ROOTDIR *root );
int  root_next_label( ROOTDIR *root, unsigned int from );  /* entry index, -1 = none */
int  root_free_slot( ROOTDIR *root );                      /* entry index, -1 = full */
int  root_grow( ROOTDIR *root );                           /* FAT32; -1 = disk full */
void root_touch( ROOTDIR *root, unsigned int idx );        /* entry idx was changed */
void root_write( ROOTDIR *root );                          /* changed sectors    */

void boot_set_label( const uint8_t *label );    /* 11 bytes */

/* exFAT: the label entry in the root, the only place exFAT keeps one */
int  xf_get_label( char *name );            /* 1 = a label, in name[12]; 0 = none */
int  xf_set_label( const uint8_t *label );  /* 11 bytes, NULL = none; -1 = full */

#endif
