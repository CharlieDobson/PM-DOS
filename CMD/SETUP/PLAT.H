/*
 * PLAT.H - what SETUP asks of the operating system underneath it.
 *
 *   PLAT16.C   real-mode MS-DOS (and anything that answers like it):
 *              INT 21h, INT 25h/26h, the BIOS, the screen at B800h
 *   PLAT32.C   PM-DOS native: INT 21h widened to 32 bits, 21h/F0h for
 *              the screen and keys, 21h/F1h for disks and the restart
 *
 * Errors are DOS error codes, 0 is success.  Drives are 0-based
 * (0 = A:).  A length is uint16_t: nothing moves more than COPYBUF at once,
 * so the 16-bit half needs no huge pointers.
 */
#ifndef PLAT_H
#define PLAT_H

#include "types.h"

/* what this half may do (plat_caps) */
#define PC_32BIT        0x0001  /* the PM-DOS half                       */
#define PC_PARTITION    0x0002  /* may write a partition table           */
#define PC_RESTART      0x0004  /* may restart the machine itself        */
extern unsigned plat_caps;

/* The half being compiled: wcc386 defines __386__, wcc does not.  Code
   and words only one half can reach are left out of the other with
   "#if HALF32" and "#if !HALF32" - the partitioning, the format and
   SETUP /W are the 32-bit half's alone, Uninstall the 16-bit half's.
   plat_caps still says the same at run time; the #if keeps the bytes
   out of the half that would never use them.  (A test build on another
   system may set HALF32 itself.) */
#ifndef HALF32
#ifdef __386__
#define HALF32          1
#else
#define HALF32          0
#endif
#endif

/* file attributes */
#define FA_RDONLY       0x01
#define FA_HIDDEN       0x02
#define FA_SYSTEM       0x04
#define FA_LABEL        0x08
#define FA_DIR          0x10
#define FA_ARCH         0x20

/* DOS error codes SETUP looks at */
#define E_NOFILE        2
#define E_NOPATH        3
#define E_ACCESS        5
#define E_EXISTS        80

typedef struct {
    uint8_t  attr;
    uint16_t time, date;
    uint32_t size;
    char     name[13];
    uint8_t  reserved[48];      /* the platform's own search state       */
} FINDDATA;

/* a drive letter (plat_drive) */
#define DI_PRESENT      0x01
#define DI_FLOPPY       0x02    /* a diskette drive                      */
#define DI_CDROM        0x04
#define DI_REMOTE       0x08    /* a network drive (or anything not ours) */
#define DI_REMOVABLE    0x10    /* a USB disk, a Zip                     */
#define DI_FIXED        0x20    /* a hard disk partition                 */

typedef struct {
    unsigned flags;             /* DI_*                                  */
    int      bios;              /* its BIOS drive, -1 = unknown          */
    uint8_t  ptype;             /* the partition type byte, 0 = unknown  */
    uint32_t start, secs;       /* the partition, when it is one         */
} DRIVEINFO;

/* a physical disk (plat_disk) */
typedef struct {
    int      present;
    int      removable;         /* a USB disk                            */
    uint16_t spt, heads;
    uint32_t total;             /* its size in sectors                   */
    uint32_t chs;               /* as far as CHS reaches, 0 = unknown    */
} DISKINFO;

/* the program */
int   plat_init( void );                /* 0 = ok                        */
const char *plat_tail( void );          /* the command tail              */
const char *plat_self( void );          /* SETUP.EXE's own path, "" when
                                           the system does not say       */
const char *plat_getenv( const char *name );
void  plat_exit( int code );
void *plat_alloc( uint32_t size );      /* NULL = no memory              */
void  plat_free( void *ptr );
void  plat_line( const char *text );    /* to standard output            */
int   plat_stdin_byte( void );          /* the test mode's keys; -1 = end */

/* the DOS underneath */
void  plat_dosver( int *major, int *minor );
#if !HALF32
int   plat_pmdos( void );               /* PM-DOS's version * 100, or 0  */
int   plat_windows( void );             /* nonzero under Windows         */
int   plat_cpu386( void );
#endif
int   plat_boot_drive( void );
int   plat_country_code( void );
int   plat_packed( int drive );         /* what the running DOS says of the
                                           drive's compression: a PK_ of
                                           SETUP.H, 0 = none it knows of */

/* the clock */
void  plat_get_date( int *year, int *month, int *day );
void  plat_get_time( int *hour, int *minute );
int   plat_set_date( int year, int month, int day );
int   plat_set_time( int hour, int minute );

/* the screen: cells are character | attribute << 8 */
void  plat_screen_open( void );
void  plat_screen_put( int pos, const uint16_t *cells, int count );
#if HALF32
void  plat_screen_get( int pos, uint16_t *cells, int count );  /* PLAT32.C's own */
#endif
void  plat_cursor( int row, int col, int shown );
void  plat_screen_close( void );

/* the keyboard: ASCII, or 100h + scan code */
int   plat_key_ready( void );
int   plat_key_read( void );

void  plat_idle( void );                /* nothing to do just now        */

/* files */
int   plat_open( const char *path, int write, uint16_t *handle );
int   plat_create( const char *path, uint16_t *handle );
int   plat_read( uint16_t handle, void *buf, uint16_t len, uint16_t *done );
int   plat_write( uint16_t handle, const void *buf, uint16_t len, uint16_t *done );
int   plat_close( uint16_t handle );
int   plat_seek( uint16_t handle, uint32_t pos );
int   plat_size( uint16_t handle, uint32_t *size );
int   plat_get_ftime( uint16_t handle, uint16_t *date, uint16_t *time );
int   plat_set_ftime( uint16_t handle, uint16_t date, uint16_t time );
int   plat_delete( const char *path );
int   plat_rename( const char *from, const char *to );
int   plat_get_attr( const char *path, uint16_t *attr );
int   plat_set_attr( const char *path, uint16_t attr );
int   plat_mkdir( const char *path );
int   plat_find_first( const char *spec, uint16_t attr, FINDDATA *fd );
int   plat_find_next( FINDDATA *fd );
int   plat_disk_free( int drive, uint32_t *free_kb, uint32_t *cluster_bytes ); /* KB: no 4GB ceiling */
int   plat_current_dir( char *buf, int max );   /* "C:\SUB\", 0 = ok   */
#if !HALF32
int   plat_rmdir( const char *path );   /* Uninstall's */
#endif
void  plat_flush( void );               /* everything onto the disks     */

/* drives and disks */
int   plat_drive( int drive, DRIVEINFO *di );   /* 0 = there is one      */
int   plat_disk( int bios, DISKINFO *dk );      /* 0 = there is one      */
int   plat_disk_read( int bios, uint32_t lba, uint16_t count, void *buf );
int   plat_disk_write( int bios, uint32_t lba, uint16_t count, const void *buf );
int   plat_vol_read( int drive, uint32_t sector, uint16_t count, void *buf );
int   plat_vol_write( int drive, uint32_t sector, uint16_t count, const void *buf );
int   plat_vol_remount( int drive );    /* what is on it was rewritten   */

/* diskettes: a track at a time (FLOPPY.C) */
int   plat_fd_type( int drive );        /* FDT_ as CMOS calls it, 0 none */
/* a diskette format: FLOPPY.C's table has one for each kind of drive */
typedef struct {
    uint8_t  type;                      /* FDT_*                         */
    uint16_t total;
    uint8_t  spt, heads, cyls, spc;
    uint16_t rootents;
    uint8_t  spf, media;
} FLGEO;
/* begin, a track, end: 0 = done, 3 = write-protected, else failed.  The
   end tells the system what the disk now is (and must follow a begin) */
int   plat_fd_begin( int drive, const FLGEO *geo );
int   plat_fd_track( int drive, const FLGEO *geo, int cyl, int head );
void  plat_fd_end( int drive, const FLGEO *geo );
#define FDT_NONE        0
#define FDT_360         1
#define FDT_1200        2
#define FDT_720         3
#define FDT_1440        4
#define FDT_2880        5

void  plat_restart( void );

#endif
