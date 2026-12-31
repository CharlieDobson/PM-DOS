/*
 * DFORMS.H - the screen half of XARC and TREEVIEW: the DOSForms toolkit
 * (DUSOURCE's DOS programs, C++) as C, written for XARC and linked by
 * TREEVIEW from CMD\XARC.  XARC.H and TREEVIEW.H include it.
 *
 *   SCR.C      the screen as cells, the keyboard and the mouse
 *   GFX.C      the same cells in VGA graphics (/G), and TREEVIEW's pie
 *   UI.C       boxes, buttons, the scroll bar, message boxes, the title
 *              and status lines, and the critical-error question
 *   UIWID.C    fields, check boxes, the progress and wait boxes, the text
 *              viewer: XARC's only
 *   MENU.C     the menu bar
 *
 * The toolkit's classes are structs and functions here, and its
 * coordinates are kept as it had them - the drawing calls (df_*) count
 * rows and columns from 1, the widgets' own rectangles from 0 - so the
 * two can be read side by side.
 */
#ifndef DFORMS_H
#define DFORMS_H

#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "xsys.h"

/* ------------------------------------------------------------------ */
/* colours: the toolkit's names for the sixteen and the eight          */
/* ------------------------------------------------------------------ */
enum {
    FG_BLACK, FG_BLUE, FG_GREEN, FG_CYAN, FG_RED, FG_MAGENTA, FG_BROWN, FG_WHITE,
    FG_DARK_GRAY, FG_LIGHT_BLUE, FG_LIGHT_GREEN, FG_LIGHT_CYAN, FG_LIGHT_RED,
    FG_LIGHT_MAGENTA, FG_YELLOW, FG_BRIGHT_WHITE
};
enum { BG_BLACK, BG_BLUE, BG_GREEN, BG_CYAN, BG_RED, BG_MAGENTA, BG_BROWN, BG_WHITE };

enum { BORDER_NONE, BORDER_SINGLE, BORDER_DOUBLE };
enum { JUST_LEFT, JUST_CENTER, JUST_RIGHT };

/* ------------------------------------------------------------------ */
/* keys and events                                                     */
/* ------------------------------------------------------------------ */
#define KEY_EXT( scan ) (0x100 | (scan))
#define KEY_BS          8
#define KEY_TAB         9
#define KEY_ENTER       13
#define KEY_ESC         27
#define KEY_SHTAB       KEY_EXT( 0x0F )
#define KEY_F1          KEY_EXT( 0x3B )
#define KEY_F2          KEY_EXT( 0x3C )
#define KEY_F3          KEY_EXT( 0x3D )
#define KEY_F4          KEY_EXT( 0x3E )
#define KEY_F5          KEY_EXT( 0x3F )
#define KEY_F6          KEY_EXT( 0x40 )
#define KEY_F7          KEY_EXT( 0x41 )
#define KEY_F8          KEY_EXT( 0x42 )
#define KEY_HOME        KEY_EXT( 0x47 )
#define KEY_UP          KEY_EXT( 0x48 )
#define KEY_PGUP        KEY_EXT( 0x49 )
#define KEY_LEFT        KEY_EXT( 0x4B )
#define KEY_RIGHT       KEY_EXT( 0x4D )
#define KEY_END         KEY_EXT( 0x4F )
#define KEY_DOWN        KEY_EXT( 0x50 )
#define KEY_PGDN        KEY_EXT( 0x51 )
#define KEY_INS         KEY_EXT( 0x52 )
#define KEY_DEL         KEY_EXT( 0x53 )
#define KEY_ALT         0x200   /* Alt pressed and let go on its own */

#define LEFT_BUTTON     0x01
#define RIGHT_BUTTON    0x02

enum { EV_NONE, EV_KEY, EV_MOUSE };

typedef struct {
    int kind;
    int key;                    /* EV_KEY: ASCII, or 100h + scan code */
    int x, y;                   /* EV_MOUSE: the cell, from 0 */
    int buttons;                /* EV_MOUSE: the buttons down after it */
    int press;                  /* EV_MOUSE: the buttons that went down in it */
} EVENT;

/* ------------------------------------------------------------------ */
/* SCR.C                                                               */
/* ------------------------------------------------------------------ */
/* A cell: the character in bits 0-7 and its colours in 8-15, as video
   memory has them, and in bits 16-23 what a graphics screen draws
   instead of the character - an icon, a slice of a progress bar, or a
   part of the picture.  A text screen never sees bits 16 and up. */
typedef uint32_t CELL;

#define CELL_CHAR( c )      ((uint8_t)((c) & 0xFF))
#define CELL_ATTR( c )      ((uint8_t)(((c) >> 8) & 0xFF))
#define CELL_EXTRA( c )     ((uint8_t)(((c) >> 16) & 0xFF))
#define CELL_MAKE( ch, at ) ((CELL)(uint8_t)(ch) | ((CELL)(uint8_t)(at) << 8))
#define CELL_WITH( c, ex )  (((c) & 0xFFFFUL) | ((CELL)(uint8_t)(ex) << 16))

/* the three kinds never overlap: an icon is 1 to ICON_MAX, a bar slice
   40h and up to 7Fh, the picture 80h */
#define EXTRA_ICON( id )        ((uint8_t)((id) + 1))
#define EXTRA_IS_ICON( e )      ((e) >= 1 && (e) <= ICON_MAX)
#define EXTRA_BAR               0x40    /* | how many of 8 columns are full */
#define EXTRA_BAR_LEFT          0x10
#define EXTRA_BAR_RIGHT         0x20
#define EXTRA_IS_BAR( e )       (((e) & 0xC0) == EXTRA_BAR)
#define EXTRA_PICTURE           0x80    /* the character is the drawing's number */

#define ICON_MAX        24
#define ICON_NONE       (-1)

int   scr_open( int graphics );         /* 1 = the graphics screen came up */
void  scr_close( void );
int   scr_graphics( int on );           /* switch; 0 and gfx_error() if it would not */
int   df_rows( void );
int   df_cols( void );
int   df_is_graphics( void );
int   df_has_icons( void );
int   df_has_pictures( void );

/* drawing: rows and columns count from 1, as the toolkit's did */
void  df_text( int row, int col, const char *text, int fg, int bg );
void  df_fill( int top, int left, int bottom, int right, int bg );
void  df_clear( int fg, int bg );
void  df_clear_row( int row, int fg, int bg );
void  df_shade( int top, int left, int bottom, int right );
void  df_bar( int row, int col, int cells, uint32_t done, uint32_t total, int fg, int bg );
void  df_icon( int row, int col, int icon, int bg );
void  df_cells_read( int top, int left, int bottom, int right, CELL *buf );
void  df_cells_write( int top, int left, int bottom, int right, const CELL *buf );
CELL  df_cell_at( int row, int col );
void  df_flush( void );

/* What a widget last drew in a rectangle, kept so that it can tell
   whether the screen still holds just that: then a change to a row or
   two needs only those rows drawn again (LIST.C, FOLDTREE.C).  Zeroed
   is empty; df_drawn_free gives the copy back. */
typedef struct {
    CELL *cells;
    int   size;                         /* cells there is room for */
    int   top, left, bottom, right;
    int   kept;                         /* 0: draw it all next time */
} DRAWN;

void  df_drawn_keep( DRAWN *dr, int top, int left, int bottom, int right );
int   df_drawn_same( const DRAWN *dr, int top, int left, int bottom, int right );
void  df_drawn_rows( DRAWN *dr, int top, int bottom );
void  df_drawn_free( DRAWN *dr );

int   df_icon_register( const char *const *art, int rows );
const char *const *df_icon_art( int icon, int *rows );

/* The picture: cells top..bottom, left..right that the graphics screen
   fills with pixels instead of characters.  Opening it paints it all
   in "bg" and hands those cells to it; a span is pixels x0..x1 of
   pixel row y, counted from the picture's top left corner.  0 from the
   open on a text screen, or with no memory for it. */
int   df_picture_open( int top, int left, int bottom, int right, int bg );
void  df_picture_span( int y, int x0, int x1, int color );

/* Which picture was opened last: a number that is never given twice.
   df_picture_keep puts that picture's cells back as they were, where it
   is still the last one and the cells are the same - nothing is painted,
   since its pixels are still there.  0 if not: open one and draw it. */
uint32_t df_picture_id( void );
int   df_picture_keep( uint32_t id, int top, int left, int bottom, int right, int bg );
int   df_cell_w( void );
int   df_cell_h( void );

/* input.  ev_wait sends the screen first and waits; ev_poll looks and
   comes back - in test mode with nothing, unless the POLL variable says
   the keys are for a running job too.  ev_init's "tag" names the test
   variables: "XA" is XATEST, XAPOLL and XAHOLD. */
int      ev_wait( EVENT *ev );
int      ev_poll( EVENT *ev );
int      ev_mouse_on( void );
int      ev_buttons( void );               /* the buttons down now */
void     ev_mouse_cell( int *x, int *y );  /* where the pointer is, as a cell */
void     ev_mouse_reset( void );           /* after a change of screen */
uint32_t ev_clock( void );                 /* hundredths, for double clicks */
int      ev_testing( void );
void     ev_init( const char *tag );
void     ev_break_off( void );             /* ^C is a key, not the end */

/* test mode, from the key file: the screen as text into the log */
void  scr_dump( const char *why );

/* ------------------------------------------------------------------ */
/* GFX.C                                                               */
/* ------------------------------------------------------------------ */
#define GFX_ROWS        30
#define GFX_CELL_H      16

int   gfx_start( void );                /* 1 = mode 12h is on */
void  gfx_stop( void );
const char *gfx_error( void );
void  gfx_cell( int row, int col, CELL cell );
void  gfx_flush( void );
void  gfx_pointer( int x, int y, int show );
int   gfx_snapshot( const char *path );
int   gfx_picture_open( int row, int col, int rows, int cols, int bg );   /* from 0 */
void  gfx_picture_span( int y, int x0, int x1, int color );

/* ------------------------------------------------------------------ */
/* UI.C                                                                */
/* ------------------------------------------------------------------ */
typedef struct {
    int row, col, end_row, end_col;     /* from 0, the frame included */
} RECT;

/* a box that puts back what it covered */
typedef struct {
    RECT     at;
    int      fg, bg;
    int      border;                    /* BORDER_* */
    char     title[35];
    int      just;                      /* where the title goes: JUST_* */
    int      shadow;
    CELL    *save;
    unsigned save_cells;
    int      saved;
    RECT     saved_at;
} POPUP;

void  popup_init( POPUP *pop, int fg, int bg, const char *title );
void  popup_place( POPUP *pop, int row, int col, int end_row, int end_col );
void  popup_draw( POPUP *pop );
void  popup_restore( POPUP *pop );
void  popup_free( POPUP *pop );

void  draw_box( int top, int left, int bottom, int right, int style, int fg, int bg );

/* Access letters (DOSFORMS.CPP's DfHotColor and DfHotTextOut).  A
   letter is drawn red on white (blue in red text), yellow on anything
   else (bright white in yellow text).  The letter shown is the first
   one starting a word, or failing that the first anywhere. */
#define FOCUS_FG    FG_BRIGHT_WHITE     /* the control with the focus */
#define FOCUS_BG    BG_BLACK

int   hot_color( int fg, int bg );
int   hot_index( const char *text, char letter );   /* -1 if not in it */
void  df_hot_text( int row, int col, const char *text, char letter, int fg, int bg );
int   alt_letter( int key );            /* Alt+letter or digit: 'A'-'Z', '0'-'9'; else 0 */

/* "[ Label ]" on one row; with the focus, the label in FOCUS_FG on
   FOCUS_BG between arrowheads */
typedef struct {
    RECT at;
    char label[24];
    int  fg, bg;
    char hot;                           /* its access letter, or 0 */
    int  focus;
} BUTTON;

void  button_init( BUTTON *btn, int fg, int bg, const char *label );
void  button_row( BUTTON *btn, int row, int col );     /* from 0 */
void  button_draw( const BUTTON *btn );
int   button_hit( const BUTTON *btn, int x, int y );

/* a scroll bar "vis" cells down from row, col (from 1) for "count" rows
   from "top", drawn only when they do not fit; and the row a click on
   its cell "at" (from 0) asks for, "*arrow" (if given) 1 for an arrow */
void  sbar_draw( int row, int col, int vis, int count, int top, int fg, int bg );
int   sbar_pick( int at, int vis, int count, int sel, int *arrow );

/* message boxes; DB_YESNO_NO is Yes and No with Enter answering No */
enum { DB_OK, DB_OKCANCEL, DB_YESNO, DB_YESNO_NO };
enum { ANS_OK, ANS_CANCEL, ANS_YES, ANS_NO };

int   msg_box( int fg, int bg, const char *title, const char *text, int buttons );
/* OK alone: sized to the text, or ("at", from 0) where it is put */
int   msg_ok( int fg, int bg, const char *title, const char *text, const RECT *at );
void  msg_block( const char *title, const char *text );    /* lines kept as a table */
/* buttons named by the caller; the index of the one used, Esc the last */
int   msg_choose( int fg, int bg, const char *title, const char *text,
                  const char *const *labels, int count );

/* the title and status lines; black on cyan unless told otherwise */
void  title_set( const char *text );
void  title_colors( int fg, int bg );
void  title_draw( void );
void  status_set( const char *text );
void  status_colors( int fg, int bg );
void  status_draw( void );

/* a drive that was not there: "No disk in drive A:", Retry or Cancel */
void  crit_install( void );
void  crit_clear( void );
int   crit_hit( void );
int   crit_ask( void );                 /* 1 = try again */
void  crit_text( char *buf, int size );

/* ------------------------------------------------------------------ */
/* UIWID.C                                                             */
/* ------------------------------------------------------------------ */
/* one line to type in: room for the longest path the kernel takes (259
   characters), so a folder typed or picked is never cut to another one */
#define TF_TEXT_MAX     260

typedef struct {
    int  row, col, width;               /* from 0 */
    char buffer[TF_TEXT_MAX];
    int  len, cur, scroll, maxlen;
    int  focus, masked;
    int  fg, bg;
} FIELD;

void  field_init( FIELD *fld, int fg, int bg );
void  field_place( FIELD *fld, int row, int col, int width );
void  field_set( FIELD *fld, const char *text );
void  field_max( FIELD *fld, int max );
int   field_hit( const FIELD *fld, int x, int y );
void  field_draw( FIELD *fld );
int   field_event( FIELD *fld, const EVENT *ev );       /* 1 = it was the field's */

enum { IB_CANCEL, IB_OK, IB_SKIP };
#define IB_MASKED   0x01
#define IB_SKIPBTN  0x02

/* ask for a line; the answer's text into "text" (TF_TEXT_MAX) */
int   input_box( int fg, int bg, const char *title, const char *prompt,
                 char *text, int maxlen, int flags );

/* check boxes and a set of choices; with the focus, the label (the
   chosen item's) in FOCUS_FG on FOCUS_BG */
typedef struct {
    int  row, col, end_col;
    char label[48];
    int  checked;
    int  fg, bg;
    char hot;                           /* its access letter, or 0 */
    int  focus;
} CHECK;

void  check_init( CHECK *chk, int fg, int bg, const char *label, int row, int col );
void  check_draw( const CHECK *chk );
int   check_event( CHECK *chk, const EVENT *ev );   /* a click; Space with the focus */

#define RG_MAX  8
typedef struct {
    int  row, col;
    char item[RG_MAX][48];
    char key[RG_MAX];                   /* each item's access letter, or 0 */
    int  count, chosen, focused;
    int  fg, bg;
} RADIO;

void  radio_init( RADIO *rad, int fg, int bg, int row, int col );
void  radio_add( RADIO *rad, const char *label, char key );
void  radio_draw( const RADIO *rad );
int   radio_event( RADIO *rad, const EVENT *ev );   /* a click; Up and Down with the focus */

/* The Tab order of one dialog (DOSFORMS.CPP's DfFocusRing).  The dialog
   adds its controls in the order Tab visits them, hands each key to
   ring_key and each left press to ring_click, and acts on the answer:

     RING_UNUSED    not the ring's: Esc, Enter away from a button
     RING_USED      taken: the focus moved, or the control used it
     RING_PRESSED   a button was pressed - Enter or Space on it, its
                    letter, or a click; "pressed" says which

   Tab and Shift+Tab go round.  Alt+letter goes to the control with that
   letter from anywhere: it takes the focus and is pressed, toggled or
   set to the item the letter names.  A plain letter does the same,
   except while a field has the focus and the letter is typing.  An
   arrow the control has no use for moves the focus: a set of choices
   keeps Up and Down, a field keeps all four.  A field's letter is its
   label's, given to ring_add; the other controls have their own.
   ring_start paints nothing, so it comes before the dialog is drawn. */
#define RING_MAX    16
enum { RING_UNUSED, RING_USED, RING_PRESSED };
enum { RC_FIELD, RC_BUTTON, RC_CHECK, RC_RADIO };

typedef struct {
    int   kind[RING_MAX];               /* RC_* */
    void *ctl[RING_MAX];
    char  hot[RING_MAX];                /* the letter given to ring_add, or 0 */
    int   count, current, pressed;
} RING;

void  ring_init( RING *ring );
int   ring_add( RING *ring, int kind, void *ctl, char hot );    /* its index; -1 if full */
void  ring_start( RING *ring, int index );
void  ring_focus( RING *ring, int index );
int   ring_key( RING *ring, int key );
int   ring_click( RING *ring, const EVENT *ev );

/* work that can say how far it has got, and work that cannot */
#define PB_WIDTH    62
#define PB_ROOM     (PB_WIDTH - 6)

void  prog_open( const char *title );
int   prog_update( const char *text, uint32_t done, uint32_t total ); /* 0 = stop */
void  prog_close( void );
int   prog_is_open( void );
void  wait_open( const char *message );
void  wait_close( void );

/* a file, or text in memory, to read */
int   view_file( const char *path, const char *title );    /* -1 = unreadable */
int   view_text( const char *text, const char *title );

void  shorten_tail( char *dst, int room, const char *text );

/* ------------------------------------------------------------------ */
/* MENU.C                                                              */
/* ------------------------------------------------------------------ */
/* an item's action, and the number the item was given (menu_item) */
typedef void (*MENUACT)( int arg );

int   menu_add( const char *label, char hotkey );
int   menu_item( int menu, const char *label, char hotkey, MENUACT action, int arg );
void  menu_relabel( int menu, int item, const char *label );
void  menu_row( int row );
void  menu_draw( void );
int   menu_event( const EVENT *ev );   /* 1 = the menu took it */

#endif
