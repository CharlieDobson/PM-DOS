/*
 * SCR.C - HELP's colors, and the screen HELP was started on, which the
 * end puts back.  The screen in memory, the keyboard and the mouse are
 * CMD\LIB\SCR.C's: EDIT's, which HELP had a copy of.
 *
 * TEST MODE: HLPTEST names the log, HLPHOLD stays on the last screen
 * when the key file runs out (LIB\SCR.H), and every screen in the log
 * ends with the largest block of memory there is and the help window's
 * numbers.  TOOLS\MKEDKEYS.PL writes the key files (its HELP scripts).
 */
#include "help.h"

PALETTE pal;

static void dump_tail( char *line, unsigned int size );

/* Alt going down by itself lights a dialog's letters (UI_HOT_ALT) */
static const SCRSTYLE help_style = { SCR_ALT_TICK | SCR_WHEEL, NULL, dump_tail };

static uint16_t *dos_screen;    /* what HELP started on */
static int       dos_rows, dos_cols, dos_row, dos_col;
static int       lines_set;     /* /H changed the mode */

/* ------------------------------------------------------------------ */
/* colors                                                             */
/* ------------------------------------------------------------------ */

void scr_palette( int mono )
{
    /* the original's colors: grey on black, bold white, links and the
       brackets round them bright green, menus and dialogs black on grey */
    (void)mono;
    pal.text = 0x07;
    pal.bold = 0x0F;
    pal.italic = 0x0A;
    pal.under = 0x0B;
    pal.frame = 0x07;
    pal.title = 0x70;
    pal.scroll = 0x07;
    pal.thumb = 0x07;
    pal.menu = 0x70;            /* black on grey */
    pal.menu_hot = 0x7F;        /* white on grey */
    pal.menu_sel = 0x07;        /* grey on black */
    pal.menu_sel_hot = 0x0F;
    pal.menu_off = 0x78;        /* dark grey on grey */
    pal.status = 0x70;
    pal.status_hot = 0x7F;
    pal.dlg = 0x70;
    pal.dlg_hot = 0x7F;
    pal.field = 0x70;           /* the box's own color, as in 6.22 */
    pal.field_sel = 0x07;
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
    scr_style( &help_style );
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

/* test mode: after the cursor, the memory and the help window's numbers */
static void dump_tail( char *line, unsigned int size )
{
    unsigned int len;

    scr_dump_memory( line, size );
    len = str_len( line );
    view_dump( line + len, size - len );
}
