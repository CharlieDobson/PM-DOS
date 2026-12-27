/*
 * SYS.H - host interface for FSCONV.
 *
 * Every call FSCONV makes to the operating system goes through the
 * functions below and CMD\LIB's D32*.H: SYS_D32.C has them for
 * FSCONV.EXE, SYS_NT.C for FSCONVNT.EXE, which works on a disk image
 * on Windows for the tests (MKHOST.CMD).
 *
 * Drive numbers are 0-based (0 = A:) throughout.
 */
#ifndef SYS_H
#define SYS_H

#include "d32core.h"
#include "d32disk.h"
#include "d32dir.h"
#include "d32brk.h"
#include "d32ver.h"

#define H_OUT   1               /* standard output */
#define H_ERR   2               /* standard error  */

#ifndef PATH_MAX
#define PATH_MAX 260            /* as D32SYS.H has it */
#endif

/*
 * Disk errors: sys_read_sec() and sys_write_sec() return 0 or a DOS
 * extended error code, the INT 24h codes plus 19.  MSG.C holds their
 * text, and any other code is told as a general failure.
 */
#define DE_FIRST    19
#define DE_GENERAL  31
#define DE_LAST     31

/* 21h/F1h AL=06h: what a drive letter is (INC\PMDOS.INC, DRV_*) */
typedef struct {
    uint8_t  bios;              /* the disk the letter is on              */
    uint8_t  type;              /* the partition type, 0 = whole medium   */
    uint8_t  flags;             /* DRVF_*                                 */
    uint8_t  pidx;
    uint32_t start;             /* first sector, from the disk's start    */
    uint32_t secs;              /* sectors, 0 = the BPB says              */
} DRVREC;

#define DRVF_PRESENT 0x01
#define DRVF_FLOPPY  0x02
#define DRVF_DRIVER  0x04       /* a loaded block driver's                */
#define DRVF_CDROM   0x08
#define DRVF_IMAGE   0x10       /* a file mounted as a drive              */
#define DRVF_USB     0x80

/* 21h/F1h AL=1Dh: the clean-shutdown flag (INC\PMDOS.INC, VLS_*) */
#define VLS_KEPT     0x01       /* the volume has one                     */
#define VLS_DIRTY    0x02       /* ...and it is off                       */
#define VLS_HOLD     0x04       /* ...and was found off at the mount      */

/* 21h/F1h AL=01h's answer for exFAT */
#define FS_EXFAT     0xEF

int      sys_init( void );                      /* 0 = ok */
int      sys_read_line( char *buf, int room );  /* 0Ah, room chars; -1 = end */
int      sys_out_is_device( void );             /* stdout is not a file */
int      sys_handle_drive( int handle );        /* a file's drive, -1: a device */
void     sys_prompt( int on );                  /* ^C ends the program while on */
int      sys_break_take( void );                /* ^C since the last call */

int      sys_fs_width( int drv );               /* 12, 16, 32, FS_EXFAT; 0 = none */
int      sys_remount( int drv );                /* 0 = mounted again */
int      sys_drive_rec( int drv, DRVREC *rec ); /* 0 = ok */
int      sys_vol_flags( int drv );              /* VLS_* */
int      sys_chdir( int drv, const char *dir ); /* "" = the root */

/* the physical disk under a letter: its CHS reach in sectors (0 when
   unknown), and one sector of it read or written */
uint32_t sys_disk_chs( int bios );
int      sys_abs_read( int bios, uint32_t lba, void *buf );
int      sys_abs_write( int bios, uint32_t lba, const void *buf );

#endif
