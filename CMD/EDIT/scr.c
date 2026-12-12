/*
 * SCR.C - EDIT's colors, and the screen EDIT was started on, which F4
 * shows and the end puts back.  The screen in memory, the keyboard and
 * the mouse are CMD\LIB\SCR.C's: EDIT's own, as they were, now shared
 * with HELP, PMD, DOSSHELL, DEFRAG and SCANDISK.
 *
 * TEST MODE: EDTEST names the log, EDHOLD stays on the last screen when
 * the key file runs out (LIB\SCR.H), and every screen in the log ends
 * with the largest block of memory there is.  TOOLS\MKEDKEYS.PL writes
 * the key files.
 */
#include "edit.h"

PALETTE pal;

static const SCRSTYLE edit_style = { 0, NULL, scr_dump_memory };

static uint16_t *dos_screen;    /* what EDIT started on */
static int       dos_rows, dos_cols, dos_row, dos_col;
static int       lines_set;     /* /H changed the mode */

/* ------------------------------------------------------------------ */
/* colors                                                             */
/* ------------------------------------------------------------------ */

void scr_palette( int mono )
{
    if ( mono ) {
        pal.text = 0x07;
        pal.select = 0x70;
        pal.frame = 0x07;
        pal.title = 0x70;
        pal.scroll = 0x07;
        pal.thumb = 0x70;
        pal.menu = 0x70;
        pal.menu_hot = 0x7F;
        pal.menu_sel = 0x07;
        pal.menu_sel_hot = 0x0F;
        pal.menu_off = 0x70;
        pal.status = 0x70;
        pal.status_hot = 0x7F;
        pal.dlg = 0x70;
        pal.dlg_hot = 0x7F;
        pal.field = 0x07;
        pal.field_sel = 0x70;
        pal.button = 0x70;
        pal.button_focus = 0x0F;
        pal.shadow = 0x07;
        return;
    }
    pal.text = 0x17;            /* grey on blue */
    pal.select = 0x71;          /* blue on grey */
    pal.frame = 0x17;
    pal.title = 0x71;
    pal.scroll = 0x70;
    pal.thumb = 0x07;
    pal.menu = 0x70;            /* black on grey */
    pal.menu_hot = 0x7F;        /* white on grey */
    pal.menu_sel = 0x07;        /* grey on black */
    pal.menu_sel_hot = 0x0F;
    pal.menu_off = 0x78;        /* dark grey on grey */
    pal.status = 0x30;          /* black on cyan */
    pal.status_hot = 0x3F;
    pal.dlg = 0x70;
    pal.dlg_hot = 0x7F;
    pal.field = 0x07;
    pal.field_sel = 0x70;
    pal.button = 0x70;
    pal.button_focus = 0x7F;
    pal.shadow = 0x08;
}

/* ------------------------------------------------------------------ */
/* the screen                                                          */
/* ------------------------------------------------------------------ */

void scr_init( int mono, int lines )
{
    sys_screen_size( &dos_rows, &dos_cols );
    sys_get_cursor( &dos_row, &dos_col );
    dos_screen = (uint16_t *)try_alloc( (unsigned int)dos_rows * dos_cols * 2 );
    if ( dos_screen ) {
        sys_get_cells( 0, dos_screen, (unsigned int)dos_rows * dos_cols );
    }
    if ( lines > dos_rows ) {
        sys_set_lines( lines );
        lines_set = 1;
    }
    sys_screen_size( &scr_rows, &scr_cols );
    if ( scr_rows > 60 ) {
        scr_rows = 60;
    }
    if ( scr_cols > SCR_MAX_COLS ) {
        scr_cols = SCR_MAX_COLS;
    }
    scr_style( &edit_style );
    scr_cells( scr_rows, scr_cols );
    scr_palette( mono );
}

void scr_done( void )
{
    mouse_done();
    if ( lines_set ) {
        sys_set_lines( 25 );
    }
    if ( dos_screen ) {
        sys_put_cells( 0, dos_screen, (unsigned int)dos_rows * dos_cols );
    }
    sys_cursor_shape( CUR_LINE );
    sys_cursor( dos_row, dos_col );
}

/* F4: the screen as it was before EDIT, until a key is pressed */
void scr_show_dos( void )
{
    int row, col, rows = dos_rows < scr_rows ? dos_rows : scr_rows;
    int cols = dos_cols < scr_cols ? dos_cols : scr_cols;
    uint16_t cell;

    scr_clear();
    if ( dos_screen ) {
        for ( row = 0; row < rows; row++ ) {
            for ( col = 0; col < cols; col++ ) {
                cell = dos_screen[row * dos_cols + col];
                scr_ch( row, col, cell & 0xFF, (uint8_t)(cell >> 8) );
            }
        }
    }
    scr_cursor( dos_row, dos_col, CUR_LINE );
    scr_flush();
    for ( ;; ) {
        int key = key_get();
        if ( key == K_EOF ) {
            app_abandon();
        }
        if ( key == K_DUMP ) {
            scr_dump();
            continue;
        }
        if ( key == K_MOUSE && mouse.kind != ME_DOWN && mouse.kind != ME_DOUBLE ) {
            continue;                           /* a click ends it, not a letting go */
        }
        break;
    }
}
