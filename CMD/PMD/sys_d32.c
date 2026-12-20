/*
 * SYS_D32.C - PMD's system calls, PM-DOS native: what only PMD has.
 * The calls the native programs share are CMD\LIB's D32*.C: D32SYS.H
 * says how a native program calls the kernel, D32CON.C has the screen
 * and the keyboard, D32VID.C the first megabyte and the BIOS.  The
 * mouse is INT 33h, as EDIT's.
 *
 * THE MACHINE is the second half of this file.  A program at ring 3
 * can see none of it for itself - its segment is its slot - so every
 * fact on every page is one of four things:
 *
 *   21h/F1h      the kernel's own account: memory, drives, disks, the
 *                interrupt lines, the PCI bus, the coprocessor
 *   F1h AL=20h   bytes of the first megabyte copied into a buffer: the
 *                BIOS data area, the vectors, the ROMs, and the memory
 *                blocks and device headers a DOS box's programs live
 *                among
 *   F1h AL=21h   a BIOS call out of the kernel's list of the ones that
 *                only ask
 *   IN and OUT   which fault at ring 3 and are carried out by the
 *                kernel, as they are for a DOS box (DOSINT.ASM)
 */
#include "d32sys.h"
#include "pmd.h"

void __cdecl crit_handler( void );

static char     tail[300];

void __cdecl dos_entry( void )
{
    pmd_main();
}

/* ------------------------------------------------------------------ */
/* the program                                                         */
/* ------------------------------------------------------------------ */

int sys_init( void )
{
    REGS regs;
    char probe[PATH_MAX];

    sys_psp_init( tail, sizeof( tail ) );
    sys_get_cwd( sys_get_drive(), probe, sizeof( probe ) );    /* are there long names? */

    /* a drive that will not answer is failed, not asked about */
    clear( &regs );
    regs.edx = (uint32_t)crit_handler;
    call21( &regs, 0x2524 );

    /* the thousands separator: 38h's block, byte 7 */
    mem_set( probe, 0, 40 );
    clear( &regs );
    regs.edx = (uint32_t)probe;
    call21( &regs, 0x3800 );
    if ( !CF( regs ) && probe[7] ) {
        fmt_group_set( probe[7] );
    }
    return 0;
}

const char *sys_env_block( void )
{
    return (const char *)*(uint32_t *)(psp + 0x2C);
}

/* where PMD.EXE itself is */
const char *sys_program_path( void )
{
    return sys_self( "PMD.EXE", 0 );
}

/* 0Ah: a line as the user types it, with DOS's editing.  For the
   customer's details /F asks for before the screen is taken over. */
int sys_stdin_line( char *buf, int max )
{
    static uint8_t line[130];
    REGS regs;
    int len;

    line[0] = (uint8_t)(max > 126 ? 126 : max);
    line[1] = 0;
    clear( &regs );
    regs.edx = (uint32_t)line;
    call21( &regs, 0x0A00 );
    len = line[1];
    if ( len >= max ) {
        len = max - 1;
    }
    mem_cpy( buf, line + 2, (unsigned int)len );
    buf[len] = 0;
    sys_stdout( "\r\n", 2 );
    return len;
}

static void call33( REGS *regs, uint32_t eax )
{
    regs->eax = eax;
    int33( regs );
}

/* What the reset at the start said - asking again would hide the
   pointer the screen is using - then 24h: the version, the kind of
   mouse and its line; 1Bh: how far the pointer goes for a movement */
void sys_mouse_info( MOUSEINFO *info )
{
    REGS regs;
    int buttons = sys_mouse_buttons();

    mem_set( info, 0, sizeof( *info ) );
    if ( buttons < 0 ) {
        buttons = sys_mouse_reset();
    }
    if ( buttons == 0 ) {
        return;
    }
    info->present = 1;
    info->buttons = buttons;
    clear( &regs );
    call33( &regs, 0x0024 );
    info->version = (int)(regs.ebx & 0xFFFF);
    info->type = (int)((regs.ecx >> 8) & 0xFF);
    info->irq = (int)(regs.ecx & 0xFF);
    clear( &regs );
    call33( &regs, 0x001B );
    info->horiz = (int)(regs.ebx & 0xFFFF);
    info->vert = (int)(regs.ecx & 0xFFFF);
    info->threshold = (int)(regs.edx & 0xFFFF);
}

/* ------------------------------------------------------------------ */
/* the first megabyte, and the BIOS                                    */
/* ------------------------------------------------------------------ */

uint8_t peek_b( uint32_t addr )
{
    uint8_t val;

    sys_peek( addr, &val, 1 );
    return val;
}

uint16_t peek_w( uint32_t addr )
{
    uint16_t val;

    sys_peek( addr, &val, 2 );
    return val;
}

uint32_t peek_d( uint32_t addr )
{
    uint32_t val;

    sys_peek( addr, &val, 4 );
    return val;
}

int sys_ram_test( uint32_t addr )
{
    REGS regs;

    clear( &regs );
    regs.ebx = addr;
    call21( &regs, F1( 0x20, 1 ) );
    return !CF( regs ) && regs.eax == 1;
}

/* ------------------------------------------------------------------ */
/* the kernel's accounts                                               */
/* ------------------------------------------------------------------ */

void sys_dos_version( int *major, int *minor, int *oem, uint32_t *serial )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0x3000 );
    *major = (int)(regs.eax & 0xFF);
    *minor = (int)((regs.eax >> 8) & 0xFF);
    *oem = (int)((regs.ebx >> 8) & 0xFF);
    *serial = ((regs.ebx & 0xFF) << 16) | (regs.ecx & 0xFFFF);
}

void sys_true_version( int *major, int *minor, int *revision, int *flags )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0x3306 );
    *major = (int)(regs.ebx & 0xFF);
    *minor = (int)((regs.ebx >> 8) & 0xFF);
    *revision = (int)(regs.edx & 0x07);
    *flags = (int)((regs.edx >> 8) & 0xFF);
}

void sys_ext_memory( uint32_t *bios_kb, uint32_t *top )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0xF104 );
    *bios_kb = regs.eax;
    *top = regs.ebx;
}

int sys_mem_block( int arena, unsigned int index, MEMBLK *blk )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)arena;
    regs.ebx = index;
    regs.edi = (uint32_t)blk;
    call21( &regs, 0xF108 );
    return !CF( regs );
}

int sys_ems( uint32_t *frame_seg, uint32_t *total_pages, uint32_t *free_pages )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0xF109 );
    *frame_seg = regs.ebx & 0xFFFF;
    *total_pages = regs.ecx;
    *free_pages = regs.edx;
    return !CF( regs ) && regs.eax == 1;
}

uint32_t sys_xms_largest( void )
{
    REGS regs;

    clear( &regs );
    call21( &regs, F1( 0x1A, 4 ) );
    return CF( regs ) ? 0 : regs.ecx;
}

uint32_t sys_fpu_flags( void )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0xF113 );
    return CF( regs ) ? 0 : regs.eax;
}

int sys_drive_rec( int drv, DRVREC *rec, int *letters )
{
    REGS regs;

    mem_set( rec, 0, sizeof( *rec ) );
    clear( &regs );
    regs.edx = (uint32_t)drv;
    regs.edi = (uint32_t)rec;
    call21( &regs, 0xF106 );
    if ( letters ) {
        *letters = (int)regs.ecx;
    }
    return !CF( regs );
}

/* this MOUNTS the volume, so it is not asked of a drive whose medium
   may not be there */
int sys_fat_type( int drv )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, 0xF101 );
    return CF( regs ) ? 0 : (int)(regs.eax & 0xFF);
}

int sys_disk_rec( int bios, DSKREC *rec )
{
    REGS regs;

    mem_set( rec, 0, sizeof( *rec ) );
    clear( &regs );
    regs.edx = (uint32_t)bios;
    regs.edi = (uint32_t)rec;
    call21( &regs, 0xF10C );
    return !CF( regs ) && (rec->flags & 1);
}

/* FDF_TYPE: what CMOS says the drive is - 1 360K, 2 1.2M, 3 720K,
   4 1.44M, 5 2.88M - and its largest format */
int sys_floppy_type( int drive, int *spt, int *cyls, int *heads )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)drive;
    call21( &regs, F1( 0x14, 0 ) );
    if ( CF( regs ) ) {
        return 0;
    }
    *spt = (int)(regs.ecx & 0xFF);
    *cyls = (int)((regs.ecx >> 8) & 0xFF);
    *heads = (int)((regs.edx >> 8) & 0xFF);
    return (int)(regs.ebx & 0xFF);
}

int sys_cdrom_units( void )
{
    static uint8_t unit[64];
    REGS regs;

    clear( &regs );
    regs.edx = 0;
    regs.edi = (uint32_t)unit;
    call21( &regs, 0xF117 );
    return regs.ecx > 8 ? 0 : (int)regs.ecx;
}

int sys_irq_stat( int irq, uint32_t *flags, uint32_t *taken )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)irq;
    call21( &regs, F1( 0x12, 0x20 ) );
    *flags = regs.eax;
    *taken = regs.ebx;
    return !CF( regs );
}

int sys_pci_here( int *last_bus, int *functions )
{
    REGS regs;

    clear( &regs );
    call21( &regs, F1( 0x12, 0x00 ) );
    *last_bus = (int)regs.ebx;
    *functions = (int)regs.ecx;
    return !CF( regs ) && regs.eax == 1;
}

int sys_pci_enum( int index, uint32_t *addr, uint32_t *ident, uint32_t *class_rev )
{
    REGS regs;

    clear( &regs );
    regs.esi = (uint32_t)index;
    call21( &regs, F1( 0x12, 0x01 ) );
    *addr = regs.ebx;
    *ident = regs.eax;
    *class_rev = regs.ecx;
    return !CF( regs );
}

int sys_pci_irq( uint32_t addr, int *line, int *pin )
{
    REGS regs;

    clear( &regs );
    regs.ebx = addr;
    call21( &regs, F1( 0x12, 0x07 ) );
    *line = (int)(regs.eax & 0xFF);
    *pin = (int)((regs.eax >> 8) & 0xFF);
    return !CF( regs );
}

int sys_pnp_cards( int *read_port )
{
    REGS regs;

    clear( &regs );
    call21( &regs, F1( 0x12, 0x30 ) );
    *read_port = (int)regs.ebx;
    return CF( regs ) ? 0 : (int)regs.eax;
}

/* one of the strings 4F00h's block points at: "" where there is none */
static void vbe_string( const uint8_t *block, unsigned int at, char *out, unsigned int max )
{
    const char *text = (const char *)*(const uint32_t *)(block + at);
    unsigned int len = text ? str_len( text ) : 0;

    if ( len > max - 1 ) {
        len = max - 1;
    }
    if ( len ) {
        mem_cpy( out, text, len );
    }
    out[len] = 0;
}

/* VBF_INFO: 4F00h's block, with its strings copied into it and its
   pointers made ours.  The product name is VBE 2.0's: "" before that. */
int sys_vbe_info( int *version, char *oem, unsigned int oem_max, char *product,
                  unsigned int product_max, int *memory_64k, int *modes )
{
    static uint8_t block[512];
    REGS regs;

    mem_set( block, 0, sizeof( block ) );
    clear( &regs );
    regs.edi = (uint32_t)block;
    call21( &regs, F1( 0x1F, 0 ) );
    if ( CF( regs ) ) {
        return 0;
    }
    *version = (int)(regs.eax & 0xFFFF);
    *modes = (int)regs.ecx;
    *memory_64k = *(uint16_t *)(block + 0x12);
    vbe_string( block, 0x06, oem, oem_max );
    vbe_string( block, 0x1A, product, product_max );
    return 1;
}

/* SHARE is part of the kernel and CONFIG.SYS can switch it off; no
   call says which.  So it is tried: a file opened to the exclusion of
   everybody cannot be opened again where sharing is enforced, and can
   where it is not.  The file is this program's own. */
int sys_share_active( void )
{
    const char *path = sys_program_path();
    uint32_t first, second;
    int rc;

    if ( open_classic( path, 0x3D10, &first ) ) {       /* read, deny all */
        return 0;
    }
    rc = open_classic( path, 0x3D40, &second );         /* read, deny none */
    if ( rc == 0 ) {
        sys_close( second );
    }
    sys_close( first );
    crit_take();                        /* a refusal may arrive as an INT 24h too */
    return rc != 0;
}
