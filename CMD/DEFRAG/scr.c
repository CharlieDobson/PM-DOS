/*
 * SCR.C - DEFRAG's colors, the screen DEFRAG was started on, and the
 * keys a drive being optimized looks for.  The screen in memory, the
 * keyboard and the mouse are CMD\LIB\SCR.C's (scrg.obj, whose cells a
 * graphics screen can paint): EDIT's, by way of PMD and SCANDISK, now
 * shared with EDIT, HELP, PMD, DOSSHELL and SCANDISK.
 *
 * THE COLORS ARE MS-DOS DEFRAG'S: white on bright blue, a white line
 * along the top and the bottom, boxes that are bright cyan.  Every one
 * of those is a background a text screen does not have until the
 * adapter is told that the top bit of a cell's colors means "bright"
 * and not "blink" - which INT 10h/1003h would do, and a native program
 * has no INT 10h.  On a VGA the bit is in the attribute controller's
 * mode register, and CMD\LIB\GFXBLINK.C sets it there and puts it
 * back; on anything else the same screen is drawn in the eight
 * backgrounds there are: blue, gray and cyan.
 *
 * THE KEYBOARD AND THE MOUSE arrive through key_get(), which waits, and
 * key_poll(), which does not: a drive that is being optimized looks for
 * a key between one move and the next.
 *
 * TEST MODE: DFTEST names the log, DFHOLD stays on the last screen when
 * the key file runs out (LIB\SCR.H).  NEITHER FILE MAY BE ON THE DRIVE
 * BEING OPTIMIZED: see MAIN.C.  A drive that is being optimized does
 * not take keys from the file - they are for the questions - unless
 * DFPOLL=n is set, and then its n-th look for a key, and every look
 * after that, takes the next one: that is how Esc in the middle of a
 * run is tested.
 */
#include "ui.h"

PALETTE pal;

static char dump_char( CELL cell );

static const SCRSTYLE defrag_style = {
    SCR_UNDER_ALWAYS,           /* a letter that chooses is underlined in
                                   any colors */
    NULL, NULL,                 /* the log's cursor line as it is */
    CF_UNDER, CF_PIC_MASK,
    dump_char,
    NULL                        /* no cursor on a graphics screen */
};

static uint16_t *dos_screen;    /* what DEFRAG started on */
static int       dos_rows, dos_cols, dos_row, dos_col;

/* ------------------------------------------------------------------ */
/* colors                                                              */
/* ------------------------------------------------------------------ */

static int bright_bg;            /* a text screen with sixteen backgrounds:
                                   gfx_blink_off, CMD\LIB\GFXBLINK.C */

static void scr_palette( void )
{
    if ( gfx_on || bright_bg ) {
        pal.desk = 0x9F;            /* white on bright blue */
        pal.desk_title = 0x9E;      /* yellow */
        pal.done = 0x9E;
        pal.bar = 0xF0;             /* black on white */
        pal.bar_hot = 0xF4;         /* red */
        pal.bar_sel = 0x0F;
        pal.hint = 0xF4;
        pal.hint_rule = 0xF0;
        pal.dlg = 0xB0;             /* black on bright cyan */
        pal.dlg_title = 0xBC;       /* bright red */
        pal.dlg_caption = 0xF1;     /* blue on white */
        pal.dlg_focus = 0xBC;
        pal.err = 0x4F;             /* white on red */
        pal.err_title = 0x4E;
        pal.btn = 0x70;             /* black on gray */
        pal.btn_default = 0x71;     /* blue */
        pal.btn_focus = 0xF1;       /* blue on white */
        pal.list_sel = 0x0F;
        pal.track = 0xF0;
        pal.shadow = 0x07;
        return;
    }
    /* a text screen whose top bit still blinks */
    pal.desk = 0x1F;                /* white on blue */
    pal.desk_title = 0x1E;
    pal.done = 0x1E;
    pal.bar = 0x70;                 /* black on gray */
    pal.bar_hot = 0x74;
    pal.bar_sel = 0x0F;
    pal.hint = 0x74;
    pal.hint_rule = 0x70;
    pal.dlg = 0x30;                 /* black on cyan */
    pal.dlg_title = 0x34;
    pal.dlg_caption = 0x30;
    pal.dlg_focus = 0x34;
    pal.err = 0x4F;
    pal.err_title = 0x4E;
    pal.btn = 0x70;
    pal.btn_default = 0x71;
    pal.btn_focus = 0x1F;           /* white on blue */
    pal.list_sel = 0x0F;
    pal.track = 0x70;
    pal.shadow = 0x07;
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
    scr_style( &defrag_style );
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
    /* it may be taken again: another program is run from the middle */
    scr_cells_free();
    xfree( dos_screen );
    dos_screen = NULL;
}

/* a string in the middle of "width" cells from "left" */
void scr_center( int row, int left, int width, const char *text, uint8_t attr )
{
    int len = (int)str_len( text );

    scr_put( row, left + (width > len ? (width - len) / 2 : 0), text, attr );
}

/* ------------------------------------------------------------------ */
/* the keys a drive being optimized looks for                          */
/* ------------------------------------------------------------------ */

static unsigned int poll_from;  /* test mode: a run takes keys too, from
                                   this look for one on (0 = never) */
static unsigned int polls;

/* after key_init: DFPOLL, in test mode */
void key_poll_init( void )
{
    const char *from = sys_getenv( "DFPOLL" );

    if ( !key_testing() ) {
        return;
    }
    for ( poll_from = 0; from && *from >= '0' && *from <= '9'; from++ ) {
        poll_from = poll_from * 10 + (unsigned int)(*from - '0');
    }
}

/* A look, and back at once.  In test mode the key file is for the
   questions, not for a drive that is being optimized - unless DFPOLL
   says from which look on the keys are for that as well. */
int key_poll( void )
{
    if ( key_testing() && (poll_from == 0 || ++polls < poll_from) ) {
        return K_TICK;
    }
    return key_wait_for( 0 );
}

/* test mode: the drive the log is being written to, which must not be
   the one optimized; -1 when there is no log */
int key_log_drive( void )
{
    const char *log = key_log_path();

    if ( log == NULL ) {
        return -1;
    }
    if ( log[0] && log[1] == ':' ) {
        return ch_upper( log[0] ) - 'A';
    }
    return sys_get_drive();
}

/* ------------------------------------------------------------------ */
/* the test log                                                        */
/* ------------------------------------------------------------------ */

/* a cell as one character of the log: the pictures of a graphics screen
   and the characters below a space as what they are on the screen */
static char dump_char( CELL cell )
{
    int ch = (int)(cell & 0xFF), pic = (int)((cell & CF_PIC_MASK) >> CF_PIC_SHIFT);
    int yellow = ((cell >> 8) & 0x0F) == 0x0E;

    switch ( pic ) {
    case PIC_BAR:
        return (char)((ch & 0x0F) >= 4 ? 0xDB : 0xB0);
    case PIC_BLOCK:
        return (char)(ch == BK_USED ? '#' : ch == BK_DONE ? '@' : 0xB1);
    case PIC_RADIO:
        return (char)((ch & 1) ? ((ch & 2) ? '*' : ' ') : '(');
    case PIC_CLOSE:
        return '-';
    case PIC_DRIVE:
        return (char)((ch & 4) ? 'f' : 'h');
    }
    switch ( ch ) {
    case 0x07:  return '*';
    case 0x08:  return (char)(yellow ? '@' : '#');
    case 0x10:  return '>';
    case 0x11:  return '<';
    case 0x18:  return '^';
    case 0x19:  return 'v';
    }
    return (char)(ch < ' ' ? '.' : ch);
}
