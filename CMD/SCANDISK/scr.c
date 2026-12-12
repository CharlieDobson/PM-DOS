/*
 * SCR.C - ScanDisk's colors, the screen ScanDisk was started on, its
 * pictures, and the keys a running check looks for.  The screen in
 * memory, the keyboard and the mouse are CMD\LIB\SCR.C's (scrg.obj,
 * whose cells a graphics screen can paint): EDIT's, by way of PMD, now
 * shared with EDIT, HELP, PMD, DOSSHELL and DEFRAG.
 *
 * THE COLORS ARE MS-DOS SCANDISK'S: gray and light cyan on blue, gray
 * boxes with white lines, buttons that are dark gray.  Dark gray is a
 * background a text screen does not have until the adapter is told that
 * the top bit of a cell's colors means "bright" and not "blink" -
 * which INT 10h/1003h would do, and a native program has no INT 10h.
 * On a VGA the bit is in the attribute controller's mode register, and
 * CMD\LIB\GFXBLINK.C sets it there and puts it back; on anything else
 * the buttons are black instead.
 *
 * THE KEYBOARD AND THE MOUSE arrive through key_get(), which waits, and
 * key_poll(), which does not: a check that is running looks for a key
 * between one piece of work and the next.
 *
 * TEST MODE: SDTEST names the log, SDHOLD stays on the last screen when
 * the key file runs out (LIB\SCR.H).  A running check does not take
 * keys from the file - they are for the questions it stops to ask -
 * unless SDPOLL is set, and then each look for a key takes the next
 * one: that is how Pause and Exit are tested.  SDPOLL=4 keeps the keys
 * for the surface scan, SDPOLL=2 for the directory check, and so on.
 */
#include "ui.h"

PALETTE pal;

static const SCRSTYLE scandisk_style = {
    SCR_UNDER_ALWAYS,           /* a letter that chooses is underlined in
                                   any colors */
    NULL, NULL,                 /* the log's cursor line as it is */
    CF_UNDER, CF_PIC_MASK,      /* a picture is '*' in the log */
    NULL,
    NULL                        /* no cursor on a graphics screen */
};

static uint16_t *dos_screen;    /* what ScanDisk started on */
static int       dos_rows, dos_cols, dos_row, dos_col;

/* ------------------------------------------------------------------ */
/* colors                                                              */
/* ------------------------------------------------------------------ */

static int bright_bg;            /* a text screen with sixteen backgrounds:
                                   gfx_blink_off, CMD\LIB\GFXBLINK.C */

static void scr_palette( void )
{
    pal.desk = 0x17;                /* gray on blue */
    pal.bright = 0x1B;              /* light cyan on blue */
    pal.rule = 0x1B;
    pal.mark = 0x1B;
    pal.button = 0x87;              /* gray on dark gray */
    pal.button_hot = 0x8F;
    pal.button_focus = 0x8F;        /* white on dark gray */
    pal.button_down = 0x70;
    pal.button_shadow = 0x10;       /* black, on the screen's blue */
    pal.dlg = 0x70;                 /* black on gray */
    pal.dlg_frame = 0x7F;           /* white on gray */
    pal.dlg_bright = 0x7F;
    pal.dlg_caption = 0x1F;
    pal.shadow = 0x08;
    pal.bar_done = 0x1E;            /* yellow */
    pal.bar_todo = 0x17;
    pal.map = 0x0B;                 /* light cyan on black */
    pal.map_read = 0x0E;            /* yellow on black */
    pal.map_bad = 0x4F;             /* white on red */
    if ( gfx_on ) {
        /* a button is a gray face with black on it whatever is lit, and
           the bar is two colors of pixels: done on what is not */
        pal.button = pal.button_hot = pal.button_focus = pal.button_down = 0x70;
        pal.dlg_frame = 0x78;
        pal.dlg_bright = 0x71;
        pal.mark = 0x1A;
        pal.bar_done = 0x0E;
        gfx_map_colors( 11, 14, 12 );
    } else if ( !bright_bg ) {
        pal.button = 0x07;          /* no dark gray to be had */
        pal.button_hot = 0x0F;
        pal.button_focus = 0x0F;
    }
}

/* ------------------------------------------------------------------ */
/* the screen                                                          */
/* ------------------------------------------------------------------ */

void scr_init( int graphics )
{
    sys_screen_size( &dos_rows, &dos_cols );
    sys_get_cursor( &dos_row, &dos_col );
    dos_screen = (uint16_t *)try_alloc( (unsigned int)dos_rows * dos_cols * 2 );
    if ( dos_screen ) {
        sys_get_cells( 0, dos_screen, (unsigned int)dos_rows * dos_cols );
    }
    scr_rows = dos_rows > 60 ? 60 : dos_rows;
    scr_cols = dos_cols > SCR_MAX_COLS ? SCR_MAX_COLS : dos_cols;
    if ( graphics && gfx_enter() ) {
        gfx_on = 1;
        scr_rows = gfx_rows;
        scr_cols = 80;
    } else {
        bright_bg = gfx_blink_off();
    }
    scr_style( &scandisk_style );
    scr_cells( scr_rows, scr_cols );
    scr_palette();
}

void scr_done( void )
{
    mouse_done();
    if ( gfx_on ) {
        gfx_leave();
        gfx_on = 0;
    }
    gfx_blink_back();
    bright_bg = 0;
    if ( dos_screen ) {
        sys_put_cells( 0, dos_screen, (unsigned int)dos_rows * dos_cols );
    }
    sys_cursor_shape( CUR_LINE );
    sys_cursor( dos_row, dos_col );
}

/* graphics: every cell of a picture - two for a tick, four by two rows
   for a sign */
void scr_icon( int row, int col, int pic, uint8_t attr )
{
    int wide = pic >= PIC_ASK ? 4 : 2, high = pic >= PIC_ASK ? 2 : 1, down, along;

    for ( down = 0; down < high; down++ ) {
        for ( along = 0; along < wide; along++ ) {
            scr_pic( row + down, col + along, pic, down * 4 + along, attr );
        }
    }
}

/* ------------------------------------------------------------------ */
/* the keys a running check looks for                                  */
/* ------------------------------------------------------------------ */

static int poll_keys;           /* test mode: a running check takes keys too... */
static int poll_on = 1;         /* ...in the check that is running now */

/* after key_init: SDPOLL, in test mode */
void key_poll_init( void )
{
    const char *poll = sys_getenv( "SDPOLL" );

    if ( key_testing() ) {
        poll_keys = poll != NULL ? poll[0] : 0;
    }
}

/* A look, and back at once.  In test mode the key file is for the
   questions, not for a check that is running - unless SDPOLL says the
   keys are for the check as well. */
int key_poll( void )
{
    if ( key_testing() && !(poll_keys && poll_on) ) {
        return K_TICK;
    }
    return key_wait_for( 0 );
}

/* SDPOLL=n: only while check n (0 the media descriptor ... 4 the
   surface scan) is the one running; any other value, all of them */
void key_poll_phase( int phase )
{
    poll_on = poll_keys < '0' || poll_keys > '9' || poll_keys - '0' == phase;
}
