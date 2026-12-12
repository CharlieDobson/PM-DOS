/*
 * SCR.C - PMD's colors, and the screen PMD was started on, which the
 * end puts back.  The screen in memory, the keyboard and the mouse are
 * CMD\LIB\SCR.C's: EDIT's, as PMD had them, now shared with EDIT, HELP,
 * DOSSHELL, DEFRAG and SCANDISK.
 *
 * TEST MODE: PMDTEST names the log, PMDHOLD stays on the last screen
 * when the key file runs out (LIB\SCR.H), and every screen in the log
 * ends with the largest block of memory there is.  TOOLS\MKEDKEYS.PL,
 * which writes EDIT's key files, writes these too.
 */
#include "pmd.h"

PALETTE pal;

static const SCRSTYLE pmd_style = { 0, NULL, scr_dump_memory };

static uint16_t *dos_screen;    /* what PMD started on */
static int       dos_rows, dos_cols, dos_row, dos_col;

/* ------------------------------------------------------------------ */
/* colors                                                             */
/* ------------------------------------------------------------------ */

static void scr_palette( void )
{
    pal.desk = 0x17;            /* grey on blue */
    pal.summary = 0x1F;         /* white on blue */
    pal.push = 0x70;            /* black on grey */
    pal.push_hot = 0x7F;        /* white on grey */
    pal.push_focus = 0x0F;      /* held down: white on black */
    pal.push_shadow = 0x10;     /* black, on the blue */
    pal.menu = 0x70;
    pal.menu_hot = 0x7F;
    pal.menu_sel = 0x07;        /* grey on black */
    pal.menu_sel_hot = 0x0F;
    pal.menu_off = 0x78;        /* dark grey on grey */
    pal.status = 0x70;
    pal.dlg = 0x70;
    pal.dlg_hot = 0x7F;
    pal.field = 0x07;
    pal.field_sel = 0x70;
    pal.button = 0x70;
    pal.button_focus = 0x7F;
    pal.shadow = 0x08;
    pal.map = 0x0F;             /* white on black */
    pal.map_sel = 0x4F;         /* white on red */
}

/* ------------------------------------------------------------------ */
/* the screen                                                          */
/* ------------------------------------------------------------------ */

void scr_init( void )
{
    sys_screen_size( &dos_rows, &dos_cols );
    sys_get_cursor( &dos_row, &dos_col );
    dos_screen = (uint16_t *)try_alloc( (unsigned int)dos_rows * dos_cols * 2 );
    if ( dos_screen ) {
        sys_get_cells( 0, dos_screen, (unsigned int)dos_rows * dos_cols );
    }
    sys_screen_size( &scr_rows, &scr_cols );
    if ( scr_rows > 60 ) {
        scr_rows = 60;
    }
    if ( scr_cols > SCR_MAX_COLS ) {
        scr_cols = SCR_MAX_COLS;
    }
    scr_style( &pmd_style );
    scr_cells( scr_rows, scr_cols );
    scr_palette();
}

void scr_done( void )
{
    mouse_done();
    if ( dos_screen ) {
        sys_put_cells( 0, dos_screen, (unsigned int)dos_rows * dos_cols );
    }
    sys_cursor_shape( CUR_LINE );
    sys_cursor( dos_row, dos_col );
}
