/*
 * SYS.H - every call PMD makes to the operating system.
 *
 * SYS_D32.C is the one implementation: PM-DOS, native, with the calls
 * the native programs share in CMD\LIB (the D32*.H below) - the
 * screen, the keyboard and files, through 21h/F0h and the long-name
 * calls, the first megabyte read into a buffer (F1h AL=20h) and a BIOS
 * call that only asks (F1h AL=21h).  The rest is what a diagnostics
 * program needs and nothing else does: the kernel's own accounts of the
 * machine (21h/F1h), the mouse's details, the ports, and the processor.
 *
 * Errors are DOS error codes (D32CORE.H); 0 is success.  Drives are
 * 0-based.
 */
#ifndef SYS_H
#define SYS_H

#include "d32core.h"
#include "d32brk.h"
#include "d32dir.h"
#include "d32path.h"
#include "d32file.h"
#include "d32find.h"
#include "d32con.h"
#include "d32mouse.h"
#include "d32vid.h"
#include "d32prog.h"
#include "d32boot.h"
#include "d32self.h"

#define PATH_MAX        260

int          sys_init( void );
const char *sys_env_block( void );          /* NAME=VALUE, NUL; a second NUL ends it */
const char *sys_program_path( void );       /* the path this program was run from */
int          sys_stdin_line( char *buf, int max ); /* a line typed at the prompt */

/* the mouse's details (INT 33h 24h and 1Bh) */
typedef struct {
    int present;
    int buttons;
    int version;                /* 0820h is 8.20 */
    int type;                   /* 1 bus, 2 serial, 3 InPort, 4 PS/2, 5 HP */
    int irq;
    int horiz, vert, threshold; /* sensitivity, 1..100 */
} MOUSEINFO;
void  sys_mouse_info( MOUSEINFO *info );

/* files and directories */
int   sys_share_active( void );                /* SHARE=ON: file sharing is enforced */

/* ------------------------------------------------------------------ */
/* the machine                                                         */
/* ------------------------------------------------------------------ */

/* PMDOS.INC, as DOSINT.ASM laid it out */
typedef struct {
    uint32_t lol;               /* a DOS box's list of lists, flat */
    uint32_t dosdata;           /* the segment it is in, flat */
    uint32_t first_mcb;         /* the conventional arena's first block */
    uint32_t ems_version;       /* BCD */
    uint32_t dpmi_major, dpmi_minor;
    uint32_t lastdrive;         /* how many letters there are */
} KFACTS;
extern KFACTS kernel_facts;

/* the first megabyte (sys_peek, D32VID.H).  A far pointer is seg:off. */
uint8_t  peek_b( uint32_t addr );
uint16_t peek_w( uint32_t addr );
uint32_t peek_d( uint32_t addr );
#define FAR_FLAT( seg, off )    (((uint32_t)(seg) << 4) + (uint32_t)(off))
int      sys_ram_test( uint32_t addr );     /* 1 = a byte written there is kept */

unsigned __cdecl port_in( unsigned port );
void     __cdecl port_out( unsigned port, unsigned value );
unsigned __cdecl port_inw( unsigned port );                 /* one word-wide access */
void     __cdecl port_outw( unsigned port, unsigned value );
int      __cdecl cpu_flag_holds( uint32_t mask );
void     __cdecl cpu_id( uint32_t leaf, uint32_t *regs );
int      __cdecl cpu_div_keeps_flags( void );
int      __cdecl fpu_is_287( void );
int      __cdecl crit_take( void );

#define EFL_AC          0x00040000UL
#define EFL_ID          0x00200000UL

/* the kernel (and sys_version, D32PROG.H; sys_boot_drive, D32BOOT.H) */
void  sys_dos_version( int *major, int *minor, int *oem, uint32_t *serial );
void  sys_true_version( int *major, int *minor, int *revision, int *flags );
void  sys_ext_memory( uint32_t *bios_kb, uint32_t *top );

#define ARENA_KERNEL    0       /* above 2MB: what native programs are given */
#define ARENA_CONV      1       /* the one a DOS box lives in */
#define ARENA_UPPER     2       /* and its upper memory */
typedef struct {
    uint32_t sig;               /* 'M' used, 'Z' free, 'E' the end */
    uint32_t size;              /* bytes */
    uint32_t owner;             /* an owner id, or a PSP segment below 1MB */
    uint32_t addr;              /* the block's header, flat */
} MEMBLK;
int   sys_mem_block( int arena, unsigned int index, MEMBLK *blk ); /* 0 past the end */

int      sys_ems( uint32_t *frame_seg, uint32_t *total_pages, uint32_t *free_pages );
uint32_t sys_xms_largest( void );                       /* bytes */

#define FPUF_X87        0x01
#define FPUF_FXSR       0x02
#define FPUF_SSE        0x04
#define FPUF_SSE2       0x08
#define FPUF_MMX        0x10
uint32_t sys_fpu_flags( void );

/* the volume table: a letter */
#define DRVF_PRESENT    0x01
#define DRVF_FLOPPY     0x02
#define DRVF_DRIVER     0x04
#define DRVF_CDROM      0x08
#define DRVF_IMAGE      0x10
typedef struct {
    uint8_t  bios, type, flags, pidx;
    uint32_t start, sectors;
} DRVREC;
int   sys_drive_rec( int drv, DRVREC *rec, int *letters );  /* 0 past the table */
int   sys_fat_type( int drv );                              /* 12, 16, 32; 0 */

/* a physical disk */
typedef struct {
    uint8_t  bios, flags;
    uint16_t spt, heads, cyls;
    uint32_t total, chs;
} DSKREC;
int   sys_disk_rec( int bios, DSKREC *rec );            /* 1 = there is one */
int   sys_floppy_type( int drive, int *spt, int *cyls, int *heads );
int   sys_cdrom_units( void );

/* the buses */
#define IRQF_KERNEL     0x01
#define IRQF_HOOKED     0x02
#define IRQF_BOXWANT    0x04
#define IRQF_LEVEL      0x20
#define IRQF_OPEN       0x40
#define IRQF_DEAD       0x80
int   sys_irq_stat( int irq, uint32_t *flags, uint32_t *taken );
int   sys_pci_here( int *last_bus, int *functions );
int   sys_pci_enum( int index, uint32_t *addr, uint32_t *ident, uint32_t *class_rev );
int   sys_pci_irq( uint32_t addr, int *line, int *pin );
int   sys_pnp_cards( int *read_port );

/* VBE: 1 and the version (0200h is 2.0) when the video BIOS has it */
int   sys_vbe_info( int *version, char *oem, unsigned int oem_max, char *product,
                    unsigned int product_max, int *memory_64k, int *modes );

#endif
