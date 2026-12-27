/*
 * D32DISK.H - what the disk tools ask of the kernel (CMD\LIB\D32DISK.C):
 * the kind of a drive, its DPB as a boot sector, the lock, sectors read
 * and written, the buffers flushed, the clean-shutdown bit, the date and
 * time for a directory entry, the country's formats, the files open on
 * a drive and the images mounted from one.  CHKDSK, LABEL, DEFRAG,
 * SCANDISK and FSCONV; the test builds of DEFRAG, SCANDISK and FSCONV
 * (SYS_NT.C) answer the same calls their own way.
 */
#ifndef D32DISK_H
#define D32DISK_H

#include "d32core.h"

/* sys_drive_type() results */
#define DRV_INVALID     (-1)
#define DRV_LOCAL       0
#define DRV_REMOTE      1       /* a network drive, a CD-ROM              */
#define DRV_SUBST       2       /* SUBSTed                                */
#define DRV_EXFAT       3       /* exFAT, which only PM-DOS's F101h names */

/* sys_write_sec() kinds (INT 21h/7305h write flags) */
#define WR_UNKNOWN      0
#define WR_FAT          1
#define WR_DIR          2
#define WR_DATA         3

/* the largest single sector transfer the disk tools ask for */
#define SYS_MAX_XFER    32768u

typedef struct {
    int  date_fmt;              /* 0 = M D Y, 1 = D M Y, 2 = Y M D */
    char date_sep;
    char time_sep;
    char thou_sep;
    int  time_24;               /* nonzero = 24-hour clock */
} COUNTRY;

int   sys_drive_type( int drv );
int   sys_truename_drive( int drv );            /* real drive of "X:\", -1 = unknown */
int   sys_get_bpb( int drv, uint8_t *sector );  /* a boot sector made from the DPB, 0 = ok */
int   sys_lock( int drv, int fat32 );           /* 0 = locked, or no lock needed */
void  sys_unlock( int drv, int fat32 );
int   sys_open_files( int drv );                /* files open on drv; -1 = not known */
int   sys_image_on( int drv );                  /* a drive mounted from an image file
                                                   on drv; -1 = none */
/* 0, or the DOS error code (31 when the kernel gave none) */
int   sys_read_sec( int drv, uint32_t lba, uint32_t count, uint32_t bps, void *buf );
int   sys_write_sec( int drv, uint32_t lba, uint32_t count, uint32_t bps, const void *buf,
                     int kind );
void  sys_reset_drive( int drv );               /* flush and forget */
void  sys_mark_checked( int drv );              /* the volume is sound: PM-DOS may set
                                                   its clean bit */
void  sys_get_datetime( uint16_t *dos_date, uint16_t *dos_time );
void  sys_get_country( COUNTRY *ctry );

#endif
