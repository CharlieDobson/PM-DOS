/*
 * D32CON.C - the text screen and the keyboard of a full-screen program
 * (D32CON.H).  A program at ring 3 has no video memory, no BIOS data
 * area and no BIOS of its own, so they are 21h/F0h, the kernel's
 * console calls:
 *
 *   F0h/00h       clear the screen      F0h/06h       the cursor's shape
 *   F0h/01h, 02h  the cursor position   F0h/07h       a key and the shift
 *   F0h/03h       screen size and the                 state
 *                 character height      F0h/08h       wait for a key, or a
 *   F0h/04h, 05h  cells to and from the               change of shift
 *                 screen                F0h/09h       the shift state
 *   F0h/0Ch       25, 43 or 50 lines    F0h/0Ah       25 or "more", on a
 *                 (MODE's call)                       kernel before 0Ch
 *
 * and standard input and output, which a full-screen program uses
 * before and after its screen.
 */
#include "d32sys.h"
#include "d32con.h"

/* the character cell's height in scan lines, from F0h/03h: the cursor's
   shape is set in it (D32SYS.H, for a program's own shapes) */
int char_height = 16;

/* the largest block 48h could give now: it refuses the impossible and
   says in EBX what would have fitted, as DOS does.  For the test log. */
unsigned int sys_mem_largest( void )
{
    REGS regs;

    clear( &regs );
    regs.ebx = 0x7FFFFFF0UL;
    call21( &regs, 0x4800 );
    return CF( regs ) ? regs.ebx : 0;
}

void sys_stdout( const char *buf, unsigned int len )
{
    REGS regs;

    clear( &regs );
    regs.ebx = 1;
    regs.ecx = len;
    regs.edx = (uint32_t)buf;
    call21( &regs, 0x4000 );
}

int sys_stdin_byte( void )
{
    REGS regs;
    uint8_t ch;

    clear( &regs );
    regs.ebx = 0;
    regs.ecx = 1;
    regs.edx = (uint32_t)&ch;
    call21( &regs, 0x3F00 );
    if ( CF( regs ) || regs.eax == 0 ) {
        return -1;
    }
    return ch;
}

void sys_cls( void )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0xF000 );
}

void sys_screen_size( int *rows, int *cols )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0xF003 );
    *rows = (int)((regs.edx >> 8) & 0xFF);
    *cols = (int)(regs.edx & 0xFF);
    if ( *rows < 5 ) {
        *rows = 25;
    }
    if ( *cols < 40 ) {
        *cols = 80;
    }
    char_height = (int)(regs.ecx & 0xFF);
    if ( char_height < 4 || char_height > 32 ) {
        char_height = 16;
    }
}

void sys_put_cells( unsigned int first, const uint16_t *cells, unsigned int count )
{
    REGS regs;

    clear( &regs );
    regs.ebx = first;
    regs.ecx = count;
    regs.esi = (uint32_t)cells;
    call21( &regs, 0xF004 );
}

void sys_get_cells( unsigned int first, uint16_t *cells, unsigned int count )
{
    REGS regs;

    clear( &regs );
    regs.ebx = first;
    regs.ecx = count;
    regs.edi = (uint32_t)cells;
    call21( &regs, 0xF005 );
}

void sys_cursor( int row, int col )
{
    REGS regs;

    clear( &regs );
    regs.edx = (((uint32_t)row & 0xFF) << 8) | ((uint32_t)col & 0xFF);
    call21( &regs, 0xF002 );
}

void sys_get_cursor( int *row, int *col )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0xF001 );
    *row = (int)((regs.edx >> 8) & 0xFF);
    *col = (int)(regs.edx & 0xFF);
}

/* A shape given in CGA's terms, as INT 10h AH=01h takes it: the start
   and end lines of an 8-line cell.  On a VGA the BIOS's cursor
   emulation scales a shape that ends within those 8 lines to the font's
   height; F0h/06h takes scan lines as they are, so the scaling - the
   VGA BIOS's own rule - is done here.  Measured on QBasic 1.1 with a
   16-line font: 6-7 shows 14-15, 0-7 1-15, 7-7 15-15, 3-3 7-7, and
   12-13 stays 12-13; on the 8-line font of 43 and 50 lines nothing is
   scaled. */
void sys_cursor_lines( int first, int last )
{
    REGS regs;
    int start = first & 0x1F, end = last & 0x1F;

    if ( char_height > 8 && end < 8 ) {
        if ( end != start + 1 ) {
            start = (start + 1) * char_height / 8 - 1;
        } else {
            start = (end + 1) * char_height / 8 - 2;
        }
        end = (end + 1) * char_height / 8 - 1;
    }
    clear( &regs );
    regs.ecx = ((uint32_t)start << 8) | (uint32_t)end;
    call21( &regs, 0xF006 );
}

/* The shapes MS-DOS's own full-screen programs give (6.22's HELP, MSD,
   DEFRAG and QBasic, DOS 7's EDIT; measured): the underline CGA's 6-7,
   the block 0-7 - lines 14-15 and 1-15 of a 16-line font, 6-7 and 0-7
   of an 8-line one. */
void sys_cursor_shape( int kind )
{
    REGS regs;

    if ( kind == CUR_HIDE ) {
        clear( &regs );
        regs.ecx = 0x2000;
        call21( &regs, 0xF006 );
    } else if ( kind == CUR_BLOCK ) {
        sys_cursor_lines( 0, 7 );
    } else {
        sys_cursor_lines( 6, 7 );
    }
}

/* A text screen 80 columns wide with 25 lines, or 43, or 50.  F0h/0Ch
   is MODE's call: mode 3 with the scan lines chosen first (BH: 2 is
   350, 3 is 400) and the 8x8 font put in after it (CL = 1) - 350 lines
   of 8 are 43 rows and 400 are 50.  An EGA has 350 lines whatever it
   is asked for, so 43 is all it gives.  A kernel from before that call
   has F0h/0Ah, which knows 25 lines and "more". */
int sys_set_lines( int lines )
{
    REGS regs;
    int rows, cols;

    clear( &regs );
    regs.ebx = 0x0003 | (lines > 25 && lines < 50 ? 0x0200UL : 0x0300UL);
    regs.ecx = lines > 25 ? 1 : 0;
    call21( &regs, 0xF00C );
    if ( CF( regs ) ) {
        clear( &regs );
        regs.ebx = (uint32_t)lines;
        call21( &regs, 0xF00A );
    }
    sys_screen_size( &rows, &cols );
    return rows;
}

/* DH: bit 0 not to wait, bit 1 for the mouse to end the wait as well
   (AL = 2 then: INT 33h says what happened) */
int sys_key_wait( int shift_seen, int *shift_now, int flags )
{
    REGS regs;

    clear( &regs );
    regs.edx = ((uint32_t)(flags & 3) << 8) | (uint32_t)(shift_seen & 0xFF);
    call21( &regs, 0xF008 );
    *shift_now = (int)(regs.ebx & 0xFFFF);
    return (int)(regs.eax & 0xFF);
}

int sys_key_read( int *shift_now )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0xF007 );
    *shift_now = (int)(regs.ebx & 0xFFFF);
    return (int)(regs.eax & 0xFFFF);
}

int sys_shift( void )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0xF009 );
    return (int)(regs.ebx & 0xFFFF);
}

/* 2Ch, as hundredths of a second since midnight */
uint32_t sys_hundredths( void )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0x2C00 );
    return ((((regs.ecx >> 8) & 0xFF) * 60 + (regs.ecx & 0xFF)) * 60
            + ((regs.edx >> 8) & 0xFF)) * 100 + (regs.edx & 0xFF);
}
