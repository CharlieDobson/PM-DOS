/*
 * UI.H - SCANDISK's screens: SCR.C (ScanDisk's colors, its pictures and
 * its own keys; the screen in memory, the keyboard and the mouse are
 * CMD\LIB\SCR.C's, SCR.H), GFX.C (ScanDisk's cells on a graphics screen;
 * the screen itself is CMD\LIB\GFX.C's, GFX.H), UI.C (buttons, boxes, a
 * window of text) and SCREEN.C (ScanDisk's own screens).  None of it is
 * in the host build.
 */
#ifndef UI_H
#define UI_H

#include "scandisk.h"
#define SCR_GFX                 /* 32-bit cells, which GFX.C may paint */
#include "scr.h"
#include "gfx.h"

/* ------------------------------------------------------------------ */
/* ScanDisk's own keys                                                 */
/* ------------------------------------------------------------------ */
int   key_poll( void );             /* K_TICK when there is nothing */
void  key_poll_init( void );        /* after key_init: SDPOLL */
void  key_poll_phase( int phase );  /* test mode: which check is running */

/* ------------------------------------------------------------------ */
/* the screen                                                          */
/*                                                                     */
/* A cell is a character and its colors, as on a text screen.  On a    */
/* graphics screen a cell can be more - a picture in place of the      */
/* character, the edge of a panel, part of a button - and those bits   */
/* a text screen never sees.                                           */
/* ------------------------------------------------------------------ */
#define CF_PIC_SHIFT    SCR_PIC_SHIFT   /* bits 16-21: a PIC_*, and the
                                           character is what it needs told */
#define CF_PIC_MASK     0x003F0000UL
#define CF_TOP          0x00400000UL    /* a line along the cell's top... */
#define CF_BOTTOM       0x00800000UL
#define CF_LEFT         0x01000000UL    /* (a button's first cell) */
#define CF_RIGHT        0x02000000UL    /* (a button's last cell) */
#define CF_RAISED       0x04000000UL    /* ...in light and shade: a panel */
#define CF_UNDER        0x08000000UL    /* the character underlined */
#define CF_PART_SHIFT   28              /* bits 28-29: a BP_* of a button */
#define CF_PART_MASK    0x30000000UL
#define CF_FOCUS        0x40000000UL    /* button: the one Enter presses */
#define CF_DOWN         0x80000000UL    /* button: held down */

/* a button on a graphics screen is its row of text and four scan lines
   of the rows above and below */
enum { BP_NONE, BP_ABOVE, BP_LABEL, BP_BELOW };

enum {
    PIC_NONE,
    PIC_BAR,                    /* a piece of the progress bar: the character
                                   is how many of its eight columns are done */
    PIC_MAP,                    /* two blocks of the surface map, one above
                                   the other: MB_* of the upper in the low
                                   four bits of the character and of the lower
                                   in the high four, MC_* where the colors go */
    PIC_TICK,                   /* a check that is done: two cells */
    PIC_NOW,                    /* the check being made: two cells */
    PIC_ASK,                    /* a question: four cells by two rows */
    PIC_WARN,                   /* a problem */
    PIC_INFO,                   /* something to be read */
    PIC_COUNT
};

/* a block of the surface map */
#define MB_SOME         0x01    /* some of its clusters are in use */
#define MB_ALL          0x02    /* all of them */
#define MB_BAD          0x04    /* one at least is bad */
#define MB_READ         0x08    /* the scan has been over it */

#define MC_UPPER        0x01    /* there is an upper block */
#define MC_LOWER        0x02
#define MC_UPPER_NOW    0x04    /* ...and the scan is reading it */
#define MC_LOWER_NOW    0x08

typedef struct {
    uint8_t desk;           /* the screen, and ordinary text on it */
    uint8_t bright;         /* the title, the verdict, the line at the bottom */
    uint8_t rule;           /* the lines under the title and over the bottom */
    uint8_t mark;           /* the tick against a check that has finished */
    uint8_t button;         /* < A button > */
    uint8_t button_hot;     /* its access key */
    uint8_t button_focus;   /* the one Enter would press */
    uint8_t button_down;    /* held down by the mouse */
    uint8_t button_shadow;  /* the shadow a button on the screen casts */
    uint8_t dlg;            /* a box */
    uint8_t dlg_frame;      /* its lines and its title */
    uint8_t dlg_bright;     /* a heading in it */
    uint8_t dlg_caption;    /* graphics: the bar its title is in */
    uint8_t shadow;
    uint8_t bar_done;       /* the progress bar */
    uint8_t bar_todo;
    uint8_t map;            /* the surface map: blocks not yet read */
    uint8_t map_read;       /* ...and read */
    uint8_t map_bad;
} PALETTE;

extern PALETTE pal;

void  scr_init( int graphics );
void  scr_done( void );
void  scr_icon( int row, int col, int pic, uint8_t attr ); /* all its cells */

/* ------------------------------------------------------------------ */
/* GFX.C - ScanDisk's cells on a graphics screen; the screen itself is */
/* CMD\LIB\GFX.C's (GFX.H), and what SCR.C asks of it is in SCR.H      */
/* ------------------------------------------------------------------ */
int   gfx_enter( void );                /* 1 = the mode is on */
void  gfx_map_colors( int todo, int read, int bad );

/* ------------------------------------------------------------------ */
/* buttons, boxes, a window of text                                    */
/* ------------------------------------------------------------------ */
#define BTN_MAX 5

typedef struct {
    const char *label;          /* with '&' before the access key */
    int id;                     /* what choosing it answers; never 0 */
} BTN;

/* a row of buttons, where they were last drawn */
typedef struct {
    const BTN *btn;
    int count;
    int focus;                  /* the one Enter presses, or -1: none is lit
                                   and only the letters and the mouse work */
    int armed;                  /* the one the mouse went down on, or -1 */
    int row, col[BTN_MAX], len[BTN_MAX];
    int on_desk;                /* on the screen, not in a box: shadows */
} BTNROW;

void  btn_set( BTNROW *row, const BTN *btn, int count, int focus, int on_desk );
void  btn_draw( BTNROW *row, int at_row, int left, int width );     /* centered in that span */
void  btn_draw_from( BTNROW *row, int at_row, int col );            /* from that column on */
int   btn_width( const BTNROW *row );
int   btn_key( BTNROW *row, int key );  /* an id when one is chosen, else 0 */

/* what is under a box: called before the box is drawn, every time */
void  ui_backdrop( void (*paint)( void ) );
int   ui_box_up( void );            /* a box is on the screen now */

/* a box's frame: its lines and title, a rule across it over the row
   its buttons are in, and its shadow */
void  ui_frame( int top, int left, int bottom, int right, const char *title );

/* a box with a title, a paragraph or more of text and buttons; the id
   of the button chosen.  Ctrl+C answers "ctrlc" when that is not 0.
   "pic" is a PIC_* a graphics screen shows beside the text, or 0. */
int   ui_dialog( const char *title, const TEXT *body, const BTN *btn, int count, int focus,
                 int ctrlc, int pic );
/* the same from one paragraph, wrapped to fit */
int   ui_ask( const char *title, const char *para, const BTN *btn, int count, int focus,
              int ctrlc, int pic );
/* a window of text that scrolls, with buttons under it; a line that
   begins with '\1' is a heading.  Esc answers "esc". */
int   ui_text( const char *title, const TEXT *text, const BTN *btn, int count, int ctrlc,
               int esc );
/* a paragraph in that window */
int   ui_info( const char *title, const char *para, const BTN *btn, int count, int ctrlc,
               int esc );

#endif
