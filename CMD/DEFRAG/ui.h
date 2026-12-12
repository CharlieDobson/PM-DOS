/*
 * UI.H - DEFRAG's screen: SCR.C (DEFRAG's colors and its own keys; the
 * screen in memory, the keyboard and the mouse are CMD\LIB\SCR.C's,
 * SCR.H), GFX.C (the same screen drawn in a graphics mode - DOSSHELL's),
 * UI.C (the menu, a box, buttons, a list, a window of text) and
 * SCREEN.C (DEFRAG's own screen and the questions it asks).  None of it
 * is in the host build.
 */
#ifndef UI_H
#define UI_H

#include "defrag.h"
#define SCR_GFX                 /* 32-bit cells, which GFX.C may paint */
#include "scr.h"
#include "gfx.h"

/* ------------------------------------------------------------------ */
/* DEFRAG's own keys                                                   */
/* ------------------------------------------------------------------ */
int   key_poll( void );             /* K_TICK when there is nothing */
void  key_poll_init( void );        /* after key_init: DFPOLL */
int   key_log_drive( void );        /* test mode: the drive the log is on */

/* ------------------------------------------------------------------ */
/* the screen                                                          */
/*                                                                     */
/* A cell is a character and its colors, as on a text screen.  On a    */
/* graphics screen a cell can be more - a picture in place of the      */
/* character, a line along one of its edges - and those bits a text    */
/* screen never sees.                                                  */
/* ------------------------------------------------------------------ */
#define CF_PIC_SHIFT    SCR_PIC_SHIFT   /* bits 16-21: a PIC_*, and the
                                           character is what it needs told */
#define CF_PIC_MASK     0x003F0000UL
#define CF_TOP          0x00400000UL    /* a line along the cell's top... */
#define CF_BOTTOM       0x00800000UL
#define CF_LEFT         0x01000000UL
#define CF_RIGHT        0x02000000UL
#define CF_UNDER        0x08000000UL    /* the character underlined */

enum {
    PIC_NONE,
    PIC_BAR,                    /* a piece of the progress bar: the character
                                   is how many of its eight columns are done,
                                   and the color outside it in the top four
                                   bits */
    PIC_BLOCK,                  /* a block of the map: the character is a BK_* */
    PIC_RADIO,                  /* a round button, two cells: bit 0 its right
                                   half, bit 1 it is the one chosen */
    PIC_CLOSE,                  /* the box in the corner of a title: two
                                   cells, bit 0 the right one */
    PIC_DRIVE,                  /* a drive, three cells: bits 0-1 which, bit 2
                                   a diskette drive */
    PIC_COUNT
};

/* what a block of the map shows */
enum { BK_UNUSED, BK_USED, BK_DONE, BK_FIXED, BK_BAD, BK_READ, BK_WRITE, BK_NONE };

typedef struct {
    uint8_t desk;         /* the screen, the map, the two boxes under it */
    uint8_t desk_title;   /* a box's title, a heading */
    uint8_t done;         /* a block that has been optimized */
    uint8_t bar;          /* the top line */
    uint8_t bar_hot;      /* a letter that chooses, there and in the menu */
    uint8_t bar_sel;      /* the menu's name while it is open, an item lit */
    uint8_t hint;         /* the bottom line */
    uint8_t hint_rule;    /* the stroke between what it says and the name */
    uint8_t dlg;          /* a box */
    uint8_t dlg_title;    /* its title, the name of a group in it */
    uint8_t dlg_caption;  /* graphics: the bar its title is in */
    uint8_t dlg_focus;    /* the round button the keys are on */
    uint8_t err;          /* a box that says something is wrong */
    uint8_t err_title;
    uint8_t btn;          /* a button */
    uint8_t btn_default;  /* the one Enter presses */
    uint8_t btn_focus;    /* ...when the keys are on it */
    uint8_t list_sel;     /* the line of a list that is chosen */
    uint8_t track;        /* a scroll bar */
    uint8_t shadow;
} PALETTE;

extern PALETTE pal;

void  scr_init( int graphics );
void  scr_done( void );
void  scr_center( int row, int left, int width, const char *text, uint8_t attr );

/* ------------------------------------------------------------------ */
/* GFX.C - what DEFRAG's cells are on a graphics screen; the screen    */
/* itself is CMD\LIB\GFX.C's (GFX.H)                                   */
/* ------------------------------------------------------------------ */
int   gfx_enter( void );                /* 1 = the mode is on */

/* ------------------------------------------------------------------ */
/* UI.C - what the screen's boxes are made of                          */
/* ------------------------------------------------------------------ */

/* what is under a box: called before the box is drawn, every time */
void  ui_backdrop( void (*paint)( void ) );
void  ui_paint_under( void );
/* the line at the bottom of the screen while a box is up */
void  ui_hint( const char *text );
const char *ui_hint_now( void );

/* a key every box takes the same way: the test mode's own, F1.  1 = it
   was one of those and has been seen to */
int   ui_common_key( int key );
void  ui_help( void );              /* the window of text F1 opens */

/* A box.  "title" NULL: one with no title.  "error": in the colors of
   something wrong. */
void  ui_frame( int top, int left, int bottom, int right, const char *title, int error );
/* 1 = the mouse event is a press on the box in a title's corner */
int   ui_close_hit( int top, int left );

#define BTN_MAX 3

typedef struct {
    const char *label;          /* '&' before a letter that chooses it; the
                                   '&' is not shown, nor the letter marked */
    int id;                     /* what choosing it answers; never 0 */
} BTN;

/* a row, or a column, of buttons, where they were last drawn */
typedef struct {
    const BTN *btn;
    int     count;
    int     width;              /* of each */
    int     chosen;             /* the one Enter presses */
    int     focus;              /* 1 = the keys are on the buttons */
    int     armed;              /* the one the mouse went down on, or -1 */
    int     row[BTN_MAX], col[BTN_MAX];
    uint8_t ground;             /* the colors they stand on */
} BTNROW;

void  btn_set( BTNROW *row, const BTN *btn, int count, int width, int chosen );
void  btn_draw_at( BTNROW *row, int index, int at_row, int col, uint8_t ground );
/* all of them along one row, centered in "width" cells from "left" */
void  btn_draw( BTNROW *row, int at_row, int left, int width, int gap, uint8_t ground );
int   btn_key( BTNROW *row, int key );  /* an id when one is chosen, else 0 */

/* a group of round buttons, one of them chosen */
typedef struct {
    const char *const *label;
    int count;
    int chosen;
    int at;                     /* the one the keys are on */
    int row, col;               /* the first one's "( )" */
    int step;                   /* rows from one to the next */
    int gap;                    /* cells from a "( )" to its label */
    int wide;                   /* cells the mouse may press: both */
} RADIO;

void  radio_draw( const RADIO *grp, int focus, uint8_t attr );
int   radio_key( RADIO *grp, int key );     /* 1 = it took the key */
int   radio_mouse( RADIO *grp );            /* 1 = the mouse chose one */

/* the Optimize menu.  -> a GO_*, or 0 when it was left with nothing
   chosen.  "open": pulled down from the start. */
int   ui_menu( int open );
void  ui_menu_bar( int lit );       /* the top line */
int   ui_menu_hit( void );          /* the mouse event is on the menu's name */

/* a box with lines of text and buttons; the id of the button chosen, and
   "esc" for Esc.  "error": in red. */
int   ui_ask( const char *title, const char *text, const BTN *btn, int count, int width,
              int chosen, int esc, int error );

#endif
