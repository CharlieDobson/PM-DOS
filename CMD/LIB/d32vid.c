/*
 * D32VID.C - a graphics screen and the BIOS (D32VID.H).  A native program
 * cannot set a video mode or reach video memory.  21h/F1h AL=1Fh does
 * the first (VBF_SET: a BIOS mode, or a VBE one with its linear frame
 * buffer) and answers with a selector for the second, which VID_PUT in
 * the program's DOSINT.ASM writes through.  A VBE mode with no frame
 * buffer is set without one and drawn in by the kernel (VBF_PUT), which
 * reaches it through the BIOS's window.  The planar modes also want
 * the sequencer's map mask, and the ports are reached with plain OUT
 * instructions: they fault at ring 3 and the kernel carries them out.
 * The first megabyte is read with 21h/F1h AL=20h, and a BIOS call that
 * only asks is 21h/F1h AL=21h.
 */
#include "d32sys.h"
#include "d32vid.h"

int sys_peek( uint32_t addr, void *buf, unsigned int len )
{
    REGS regs;

    clear( &regs );
    regs.ebx = addr;
    regs.ecx = len;
    regs.edi = (uint32_t)buf;
    call21( &regs, F1( 0x20, 0 ) );
    if ( CF( regs ) ) {
        mem_set( buf, 0, len );
        return 0;
    }
    return 1;
}

int sys_bios( int vector, BREGS *bregs )
{
    REGS regs;

    bregs->es = bregs->ds = 0;
    bregs->flags = 0;
    clear( &regs );
    regs.edx = (uint32_t)vector;
    regs.esi = (uint32_t)bregs;
    call21( &regs, 0xF121 );
    return !CF( regs );
}

/* VBF_INFO: 4F00h's block, its mode list copied into it and its
   pointer made ours */
int sys_vbe_version( uint16_t *modes, int max, int *count )
{
    static uint8_t block[512];
    REGS regs;
    const uint16_t *list;
    int found = 0;

    *count = 0;
    mem_set( block, 0, sizeof( block ) );
    clear( &regs );
    regs.edi = (uint32_t)block;
    call21( &regs, F1( 0x1F, 0 ) );
    if ( CF( regs ) ) {
        return 0;
    }
    list = (const uint16_t *)*(uint32_t *)(block + 0x0E);
    if ( list ) {
        while ( *list != 0xFFFF && found < max ) {
            modes[found++] = *list++;
        }
    }
    *count = found;
    return (int)(regs.eax & 0xFFFF);
}

int sys_vbe_mode( int mode, uint8_t *info )
{
    REGS regs;

    mem_set( info, 0, 256 );
    clear( &regs );
    regs.ecx = (uint32_t)mode;
    regs.edi = (uint32_t)info;
    call21( &regs, F1( 0x1F, 1 ) );
    return !CF( regs );
}

int sys_video_set( uint32_t mode, uint32_t *selector, uint32_t *bytes, uint32_t *pitch )
{
    REGS regs;

    clear( &regs );
    regs.ebx = mode;
    call21( &regs, F1( 0x1F, 2 ) );
    if ( CF( regs ) ) {
        return result( &regs );
    }
    *selector = regs.eax & 0xFFFF;
    *bytes = regs.ecx;
    *pitch = regs.edx;
    return 0;
}

/* VBF_PUT: the kernel checks every run before it draws any */
int sys_video_put( const VIDRUN *runs, int count )
{
    REGS regs;

    clear( &regs );
    regs.ecx = (uint32_t)count;
    regs.esi = (uint32_t)runs;
    call21( &regs, F1( 0x1F, 7 ) );
    return !CF( regs );
}

/* The kernel refuses a list with a run past the screen and draws none
   of it.  A caller's runs come from a mode whose size it checked, so
   there is nothing to do about a refusal but go on. */
void sys_video_send( VIDLIST *list )
{
    if ( list->count ) {
        sys_video_put( list->runs, list->count );
        list->count = 0;
    }
}

void sys_video_add( VIDLIST *list, uint32_t at, const void *from, uint32_t bytes, int keeps )
{
    VIDRUN *run = &list->runs[list->count++];

    run->at = at;
    run->bytes = bytes;
    run->from = from;
    if ( !keeps || list->count == VIDRUN_MAX ) {
        sys_video_send( list );
    }
}

void sys_video_restore( void )
{
    REGS regs;

    clear( &regs );
    call21( &regs, F1( 0x1F, 3 ) );
}

int sys_video_palette( int first, int count, const uint8_t *entries )
{
    REGS regs;

    clear( &regs );
    regs.ebx = 0;
    regs.ecx = (uint32_t)count;
    regs.edx = (uint32_t)first;
    regs.edi = (uint32_t)entries;
    call21( &regs, F1( 0x1F, 4 ) );
    return !CF( regs );
}

/* The code page DISPLAY.SYS has on the screen, or -1 when there is no
   such driver or no page selected: 440Ch 036Ah on CON.  A font read
   from the BIOS's vectors is that page's characters, and is read again
   when the page changes. */
int sys_screen_cp( void )
{
    REGS regs;
    uint16_t block[2];
    int handle, page = -1;

    clear( &regs );
    regs.edx = (uint32_t)"CON";
    call21( &regs, 0x3D00 );
    if ( CF( regs ) ) {
        return -1;
    }
    handle = (int)AX( regs );
    block[0] = 2;
    block[1] = 0xFFFF;
    clear( &regs );
    regs.ebx = (uint32_t)handle;
    regs.ecx = 0x036A;
    regs.edx = (uint32_t)block;
    call21( &regs, 0x440C );
    if ( !CF( regs ) && block[1] != 0xFFFF ) {
        page = block[1];
    }
    clear( &regs );
    regs.ebx = (uint32_t)handle;
    call21( &regs, 0x3E00 );
    return page;
}
