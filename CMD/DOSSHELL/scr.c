/*
 * SCR.C - the display modes, the colors, icons and scroll bars, and the
 * screen as DOS programs expect to find it.  The screen in memory, the
 * keyboard and the mouse are CMD\LIB\SCR.C's (scrg.obj, whose cells a
 * graphics screen can paint), now shared with EDIT, HELP, PMD, DEFRAG
 * and SCANDISK.
 *
 * ONE SCREEN, TWO WAYS TO SHOW IT.  The rest of the shell draws cells
 * and does not care which: on a text screen a run of changed cells goes
 * to the kernel (21h/F0h AL=4) and the kernel's mouse driver keeps the
 * pointer; on a graphics screen each changed cell is painted into
 * GFX.C's picture from the ROM's font, and GFX.C keeps the pointer and
 * the cursor.  A cell may carry an icon and edge lines, which a text
 * screen never sees - what draws them asks gfx_on first and writes
 * characters instead.
 *
 * THE KEYS ARE THE SHELL'S OWN in two ways (SCR.H's scr_style): Ctrl
 * and a letter is a key of its own (a drive), and Shift marks only the
 * plain movement keys.
 *
 * TEST MODE: DSTEST names the log, DSHOLD stays on the last screen when
 * the key file runs out (LIB\SCR.H).  Every screen in the log ends with
 * the display mode's name, and a picture is named after the log: T.SCR's
 * are T01.BMP on.  TOOLS\MKDSKEYS.PL writes the key files.
 */
#include "shell.h"

#define MAX_ROWS        60
#define MAX_COLS        SCR_MAX_COLS

const DMODE dmodes[NDMODES] = {
    { VK_TEXT, 25,  0, "text25", "Text",     "25 lines   Low resolution" },
    { VK_TEXT, 50,  0, "text50", "Text",     "50 lines   High resolution" },
    { VK_EGA,  25, 14, "ega25",  "Graphics", "25 lines   EGA 640x350, 16 colors" },
    { VK_EGA,  43,  8, "ega43",  "Graphics", "43 lines   EGA 640x350, 16 colors" },
    { VK_VGA,  30, 16, "vga30",  "Graphics", "30 lines   VGA 640x480, 16 colors" },
    { VK_VGA,  34, 14, "vga34",  "Graphics", "34 lines   VGA 640x480, 16 colors" },
    { VK_VGA,  60,  8, "vga60",  "Graphics", "60 lines   VGA 640x480, 16 colors" },
    { VK_VBE,  30, 16, "vbe30",  "Graphics", "30 lines   VBE 640x480, 256 colors" },
    { VK_VBE,  34, 14, "vbe34",  "Graphics", "34 lines   VBE 640x480, 256 colors" },
    { VK_VBE,  60,  8, "vbe60",  "Graphics", "60 lines   VBE 640x480, 256 colors" }
};

PALETTE pal;
int scr_mode;

static void dump_lead( char *line, unsigned int size );

static const SCRSTYLE shell_style = {
    SCR_CTRL_LETTERS | SCR_PLAIN_MOVES | SCR_SHOT_STEM | SCR_WHEEL,
    dump_lead, NULL,
    CF_UNDER,
    0,                          /* an icon's cells are blanks already */
    NULL,
    gfx_caret
};

static int  dos_rows;           /* the lines the shell was started on */
static int  scheme_now;

/* ------------------------------------------------------------------ */
/* the modes                                                           */
/* ------------------------------------------------------------------ */

int scr_mode_ok( int index )
{
    if ( index < 0 || index >= NDMODES ) {
        return 0;
    }
    switch ( dmodes[index].kind ) {
    case VK_TEXT: return 1;
    case VK_EGA:  return gfx_adapter >= VK_EGA;
    case VK_VGA:  return gfx_adapter == VK_VGA;
    case VK_VBE:  return gfx_adapter == VK_VGA && gfx_vbe != 0;
    }
    return 0;
}

/* a text screen of at least that many lines; 0Ah's "more than 25" is
   the 8x8 font, which is 50 lines on a VGA and 43 on an EGA */
static void text_mode( int lines )
{
    int rows, cols;

    sys_screen_size( &rows, &cols );
    if ( (lines > 25) != (rows > 25) || cols < 80 ) {
        sys_set_lines( lines );
        sys_screen_size( &rows, &cols );
    }
    scr_rows = rows > MAX_ROWS ? MAX_ROWS : rows;
    scr_cols = cols > MAX_COLS ? MAX_COLS : cols;
}

int scr_set_mode( int index )
{
    const DMODE *mode;
    int ok = 1;

    if ( !scr_mode_ok( index ) ) {
        return 0;
    }
    mode = &dmodes[index];
    mouse_done();
    if ( gfx_on ) {
        gfx_leave();
        gfx_on = 0;
    }
    if ( mode->kind == VK_TEXT ) {
        text_mode( mode->rows );
    } else if ( gfx_enter( mode ) ) {
        gfx_on = 1;
        scr_rows = mode->rows;
        scr_cols = 80;
    } else {
        ok = 0;                         /* the BIOS would not: text, then */
        index = 0;
        text_mode( 25 );
    }
    scr_mode = index;
    scr_clear();
    scr_repaint();
    scr_palette( scheme_now );
    mouse_init();
    return ok;
}

int scr_init( int index )
{
    int cols;

    sys_screen_size( &dos_rows, &cols );
    scr_style( &shell_style );
    scr_cells( MAX_ROWS, MAX_COLS );
    scr_cursor( 0, 0, CUR_HIDE );       /* until something wants one */
    gfx_adapter = gfx_probe();
    gfx_probe_vbe();
    if ( !scr_mode_ok( index ) ) {
        index = 0;
    }
    scr_set_mode( index );
    return scr_mode;
}

/* the screen as DOS programs expect to find it: text, the lines the
   shell was started on, empty, the cursor at the top */
static void dos_screen( void )
{
    int rows, cols;

    mouse_done();
    if ( gfx_on ) {
        gfx_leave();
        gfx_on = 0;
    }
    sys_screen_size( &rows, &cols );
    if ( (rows > 25) != (dos_rows > 25) ) {
        sys_set_lines( dos_rows );
    }
    sys_cls();
    sys_cursor_shape( CUR_LINE );
    sys_cursor( 0, 0 );
}

void scr_done( void )
{
    dos_screen();
}

void scr_suspend( void )
{
    dos_screen();
}

void scr_resume( void )
{
    scr_set_mode( scr_mode );
}

void scr_palette( int scheme )
{
    scheme_now = scheme;
    scheme_fill( scheme, gfx_on, &pal );
    if ( gfx_on ) {
        gfx_scheme( scheme );
    }
}

/* the log: the mode's name before the cursor */
static void dump_lead( char *line, unsigned int size )
{
    str_catn( line, "[", size );
    str_catn( line, dmodes[scr_mode].tag, size );
    str_catn( line, "] ", size );
}

/* ------------------------------------------------------------------ */
/* what a graphics screen draws more of                                */
/* ------------------------------------------------------------------ */

/* The lines along the top and bottom of a title bar - where a cell has
   lines to spare for them.  An 8-line cell is all character, and a bar
   there is its color and nothing else. */
uint32_t scr_bar_edges( void )
{
    return gfx_on && dmodes[scr_mode].font > 8 ? CF_TOP | CF_BOTTOM : 0;
}

/* an icon, as many cells as it is wide - on a graphics screen only */
int scr_icon( int row, int col, int icon, uint8_t attr )
{
    int cells = icons[icon].width / 8, slice;

    if ( !gfx_on ) {
        return 0;
    }
    for ( slice = 0; slice < cells; slice++ ) {
        scr_cell( row, col + slice, ((uint32_t)attr << 8) | ' ' | CELL_ICON( icon, slice ) );
    }
    return cells;
}

/* ------------------------------------------------------------------ */
/* scroll bars                                                         */
/*                                                                     */
/* An arrow at each end and a track between them, with a box in the    */
/* track when there is more than fits - one cell, placed by how far    */
/* down the list the first line showing is.                            */
/* ------------------------------------------------------------------ */

static int thumb_row( int top, int bottom, int first, int shown_n, int total )
{
    int track = bottom - top - 1, range = total - shown_n;

    if ( track < 1 || range < 1 ) {
        return -1;
    }
    if ( first > range ) {
        first = range;
    }
    return top + 1 + (track > 1 ? first * (track - 1) / range : 0);
}

void sbar_draw( int top, int bottom, int col, int first, int shown_n, int total )
{
    int row, thumb = thumb_row( top, bottom, first, shown_n, total );

    if ( bottom - top < 1 ) {
        return;
    }
    for ( row = top + 1; row < bottom; row++ ) {
        scr_ch( row, col, gfx_on ? ' ' : 0xB0, pal.scroll );
    }
    if ( gfx_on ) {
        scr_icon( top, col, IC_ARROW_UP, pal.scroll );
        scr_icon( bottom, col, IC_ARROW_DOWN, pal.scroll );
        for ( row = top; row <= bottom; row++ ) {
            scr_flag( row, col, 1, CF_LEFT );
        }
        if ( thumb >= 0 ) {
            scr_ch( thumb, col, ' ', pal.thumb );
            scr_flag( thumb, col, 1, CF_TOP | CF_BOTTOM | CF_LEFT | CF_RIGHT );
        }
    } else {
        scr_ch( top, col, 0x18, pal.scroll );
        scr_ch( bottom, col, 0x19, pal.scroll );
        if ( thumb >= 0 ) {
            scr_ch( thumb, col, 0xDB, pal.thumb );
        }
    }
}

int sbar_hit( int top, int bottom, int col, int first, int shown_n, int total, int row )
{
    int thumb = thumb_row( top, bottom, first, shown_n, total );

    (void)col;
    if ( row == top ) {
        return SB_UP;
    }
    if ( row == bottom ) {
        return SB_DOWN;
    }
    if ( row < top || row > bottom || thumb < 0 ) {
        return SB_NONE;
    }
    if ( row == thumb ) {
        return SB_THUMB;
    }
    return row < thumb ? SB_PGUP : SB_PGDN;
}

/* the box dragged to "row": the first line that should show */
int sbar_drag( int top, int bottom, int shown_n, int total, int row )
{
    int track = bottom - top - 1, range = total - shown_n;

    if ( track < 2 || range < 1 ) {
        return 0;
    }
    row -= top + 1;
    if ( row < 0 ) {
        row = 0;
    }
    if ( row > track - 1 ) {
        row = track - 1;
    }
    return (row * range + (track - 1) / 2) / (track - 1);
}
