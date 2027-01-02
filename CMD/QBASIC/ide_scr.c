/*
 * IDE_SCR.C - QBasic's colors and the editor's screen.  The screen in
 * memory, the keyboard and the mouse are CMD\LIB\SCR.C's, as EDIT's
 * are, told by the style below of the three ways QBasic 1.1 differs:
 *
 *   Alt held down.  QBasic shows the menu bar's access letters while Alt
 *   is down and nothing else has been pressed: Alt going down comes as
 *   K_TICK so that the bar can show them, and key_alt_held() says when.
 *
 *   Alt with the keypad's + and - sizes the windows, as Alt+= and Alt+-.
 *
 *   A hidden cursor goes where it is put: QBasic 1.1 parks it at the
 *   corner while the bar or a menu has the keys (measured).
 *
 * And the program's screen.  A running program draws through CONS.C and
 * GFX.C straight to the hardware, so when the editor comes back what it
 * last sent is not what is there: scr_invalidate() says so, and the next
 * flush sends every cell.
 *
 * TEST MODE is EDIT's: with QBTEST naming a log file and standard input
 * a file, the keys come from the file (TOOLS\MKEDKEYS.PL writes them).
 */
#include "ide.h"

PALETTE pal;

static int lines_set;

static const SCRSTYLE qb_style = { SCR_ALT_TICK | SCR_ALT_PAD | SCR_HIDE_MOVES | SCR_WHEEL, NULL, NULL };

/* ------------------------------------------------------------------ */
/* colors: QBasic's own                                                */
/* ------------------------------------------------------------------ */

void scr_palette( void )
{
    pal.text = 0x17;            /* grey on blue */
    pal.select = 0x71;          /* blue on grey */
    pal.frame = 0x17;
    pal.title = 0x71;
    pal.current = 0x1F;         /* bright white on blue */
    pal.bkpt = 0x47;            /* grey on red */
    pal.bkpt_current = 0x4F;
    pal.scroll = 0x70;
    pal.thumb = 0x07;
    pal.menu = 0x70;            /* black on grey */
    pal.menu_hot = 0x7F;        /* bright white on grey */
    pal.menu_sel = 0x07;        /* grey on black */
    pal.menu_sel_hot = 0x0F;
    pal.menu_off = 0x78;        /* dark grey on grey */
    pal.status = 0x3F;          /* bright white on cyan */
    pal.status_right = 0x30;    /* black on cyan */
    pal.field_sel = 0x07;
    pal.shadow = 0x08;
    pal.help = 0x07;
    pal.help_bold = 0x0F;
    pal.help_link = 0x0A;
}

/* ------------------------------------------------------------------ */
/* the screen                                                          */
/* ------------------------------------------------------------------ */

void scr_init( int lines )
{
    sys_screen_size( &scr_rows, &scr_cols );
    if ( lines > scr_rows ) {
        sys_set_lines( lines );
        lines_set = 1;
        sys_screen_size( &scr_rows, &scr_cols );
    }
    if ( scr_rows > 60 ) {
        scr_rows = 60;
    }
    if ( scr_cols != 80 ) {
        sys_text_mode( 3, scr_rows > 25 ? 50 : 25 );     /* the editor is 80 wide */
        sys_screen_size( &scr_rows, &scr_cols );
    }
    scr_style( &qb_style );
    scr_cells( scr_rows, scr_cols );
    scr_palette();
}

void scr_done( void )
{
    mouse_done();
    if ( lines_set ) {
        sys_set_lines( 25 );
    }
    sys_cursor_qb( CUR_LINE );
}

void scr_invalidate( void )
{
    int rows, cols;

    sys_screen_size( &rows, &cols );
    if ( rows != scr_rows || cols != scr_cols ) {
        sys_text_mode( 3, scr_rows );
        sys_screen_size( &rows, &cols );
        if ( rows > 60 ) {
            rows = 60;
        }
        /* the BIOS cannot make the editor's size again (28, 30, 34 or 60
           rows from the start mode): the editor takes the one made, when
           there is memory for its cells */
        if ( (rows != scr_rows || cols != scr_cols) && scr_cells_resize( rows, cols ) ) {
            scr_rows = rows;
            scr_cols = cols;
            app_layout();
        }
    }
    scr_repaint();
}

/* ------------------------------------------------------------------ */
/* the keyboard                                                        */
/* ------------------------------------------------------------------ */

/* the next key for a loop that waits on the keys ("hundredths" as
   key_get_timed takes it, -1 for no limit).  In test mode the end of the
   key file ends the run, and a dump asked for is made with "dump" and
   the wait begins again. */
int key_next( int hundredths, void (*dump)( void ) )
{
    int key;

    for ( ;; ) {
        key = key_get_timed( hundredths );
        if ( key == K_EOF ) {
            app_abandon();
        }
        if ( key != K_DUMP ) {
            return key;
        }
        dump();
    }
}

/* test mode: the program's screen as the display has it, text modes only */
void scr_dump_output( void )
{
    uint8_t cells[132 * 2], cols = 80, rows = 24;
    uint16_t start = 0;
    char line[140];
    int row, col;

    if ( key_log_path() == NULL ) {
        return;
    }
    sys_peek( 0x44A, &cols, 1 );
    sys_peek( 0x484, &rows, 1 );
    sys_peek( 0x44E, &start, 2 );
    if ( cols == 0 || cols > 132 ) {
        cols = 80;
    }
    if ( rows == 0 || rows > 59 ) {
        rows = 24;
    }
    for ( row = 0; row <= rows; row++ ) {
        if ( !sys_peek( 0xB8000UL + start + (uint32_t)row * cols * 2, cells, (unsigned int)cols * 2 ) ) {
            break;
        }
        for ( col = 0; col < cols; col++ ) {
            line[col] = (char)(cells[col * 2] < ' ' ? '.' : cells[col * 2]);
        }
        while ( col > 0 && line[col - 1] == ' ' ) {
            col--;
        }
        line[col++] = '\r';
        line[col++] = '\n';
        key_log( line, (unsigned int)col );
    }
    key_log( "[output screen]\r\n", 17 );
}
