/*
 * SCR.H - the screen in memory, the keyboard and the mouse of a full-
 * screen program (CMD\LIB\SCR.C): EDIT, HELP, PMD, DOSSHELL, DEFRAG,
 * SCANDISK and QBASIC's editor.
 *
 * EVERYTHING IS DRAWN INTO MEMORY FIRST.  A program paints its whole
 * screen into cells on every turn of its loop, and scr_flush() sends
 * only the cells that differ from what the screen was last given.
 *
 * TWO BUILDS OF ONE FILE.  A program whose screen is only ever text
 * links scr.obj: a cell is 16 bits, a character and its colors.  A
 * program that can draw the same screen in a graphics mode (GFX.C)
 * defines SCR_GFX before it includes this header and links scrg.obj: a
 * cell is 32 bits, and the bits above the colors are the program's own
 * (a picture, lines along the cell's edges, an underline), which only
 * its GFX.C reads.  Such a program supplies gfx_cell, gfx_flush,
 * gfx_pointer, gfx_snapshot, gfx_cell_h and gfx_height (below).
 *
 * WHAT DIFFERS FROM PROGRAM TO PROGRAM is said once, with scr_style():
 * the keys DOSSHELL reads its own way, what the test log shows, which
 * of a graphics cell's bits underline and which make a picture.
 *
 * TEST MODE: with the variable key_init() names holding a log file and
 * standard input taken from a file, the keys come from the file - the
 * bytes 21h/07h would have handed back, a zero and a scan code for an
 * extended key - with FFh and a byte to set the shift state, FFh FFh to
 * write the screen into the log (K_DUMP), FFh FEh for a picture of a
 * graphics screen beside the log (K_SHOT, graphics builds), and FEh and
 * three bytes for the mouse: the buttons, a row and a column, which
 * INT 33h is told as if the mouse had done it.  TOOLS\MKEDKEYS.PL and
 * MKDSKEYS.PL write such files.
 */
#ifndef SCR_H
#define SCR_H

#include "types.h"
#include "d32con.h"             /* CUR_*, SH_* */

/* ------------------------------------------------------------------ */
/* keys: ASCII as itself, extended keys as 100h + scan code            */
/* ------------------------------------------------------------------ */
#define K_EXT( scan )   (0x100 | (scan))
#define K_SHIFT         0x1000  /* added to a movement key with Shift down */
#define K_CTRL( letter ) (0x400 | (letter))    /* SCR_CTRL_LETTERS */

#define K_CTRLC         0x03
#define K_BS            0x08
#define K_TAB           0x09
#define K_ENTER         0x0D
#define K_CBSLASH       0x1C
#define K_ESC           0x1B
#define K_SHTAB         K_EXT( 0x0F )
#define K_F1            K_EXT( 0x3B )
#define K_F2            K_EXT( 0x3C )
#define K_F3            K_EXT( 0x3D )
#define K_F4            K_EXT( 0x3E )
#define K_F5            K_EXT( 0x3F )
#define K_F6            K_EXT( 0x40 )
#define K_F7            K_EXT( 0x41 )
#define K_F8            K_EXT( 0x42 )
#define K_F9            K_EXT( 0x43 )
#define K_F10           K_EXT( 0x44 )
#define K_HOME          K_EXT( 0x47 )
#define K_UP            K_EXT( 0x48 )
#define K_PGUP          K_EXT( 0x49 )
#define K_LEFT          K_EXT( 0x4B )
#define K_RIGHT         K_EXT( 0x4D )
#define K_END           K_EXT( 0x4F )
#define K_DOWN          K_EXT( 0x50 )
#define K_PGDN          K_EXT( 0x51 )
#define K_INS           K_EXT( 0x52 )
#define K_DEL           K_EXT( 0x53 )
#define K_SHF1          K_EXT( 0x54 )
#define K_SHF2          K_EXT( 0x55 )
#define K_SHF5          K_EXT( 0x58 )
#define K_SHF6          K_EXT( 0x59 )
#define K_SHF8          K_EXT( 0x5B )
#define K_SHF9          K_EXT( 0x5C )
#define K_CTRLF1        K_EXT( 0x5E )
#define K_CTRLF2        K_EXT( 0x5F )
#define K_CTRLF4        K_EXT( 0x61 )
#define K_CTRLF6        K_EXT( 0x63 )
#define K_CTRLF8        K_EXT( 0x65 )
#define K_CTRLF10       K_EXT( 0x67 )
#define K_ALTF1         K_EXT( 0x68 )
#define K_ALTF4         K_EXT( 0x6B )
#define K_CLEFT         K_EXT( 0x73 )
#define K_CRIGHT        K_EXT( 0x74 )
#define K_CEND          K_EXT( 0x75 )
#define K_CPGDN         K_EXT( 0x76 )
#define K_CHOME         K_EXT( 0x77 )
#define K_ALTMINUS      K_EXT( 0x82 )   /* and the keypad's, SCR_ALT_PAD */
#define K_ALTPLUS       K_EXT( 0x83 )   /* Alt+=, ...the keypad's + likewise */
#define K_CPGUP         K_EXT( 0x84 )
#define K_CUP           K_EXT( 0x8D )
#define K_CDOWN         K_EXT( 0x91 )
#define K_CINS          K_EXT( 0x92 )
#define K_CDEL          K_EXT( 0x93 )
#define K_CSLASH        K_EXT( 0x95 )
#define K_CSTAR         K_EXT( 0x96 )

#define K_ALTTAP        0x2000  /* Alt pressed and let go on its own */
#define K_DUMP          0x2001  /* test mode: write the screen to the log */
#define K_EOF           0x2002  /* test mode: the key file ran out */
#define K_MOUSE         0x2003  /* the mouse: "mouse" says what it did */
#define K_TICK          0x2004  /* nothing came in the time, or at the look */
#define K_SHOT          0x2005  /* test mode: a picture of a graphics screen */

/* Test mode from "test_var" (the log) and "hold_var" (stay on the last
   screen when the key file runs out), when standard input is a file. */
void  key_init( const char *test_var, const char *hold_var );
int   key_testing( void );
const char *key_log_path( void );   /* the test log, or NULL */
int   key_get( void );
int   key_get_timed( int hundredths );  /* K_TICK when nothing came; no
                                           time passes in test mode */
int   key_wait_for( int hundredths );   /* K_TICK after that long; 0 is
                                           one look */
unsigned int key_count( void );     /* how often key_get and key_get_timed
                                       have been asked */
/* the next thing while a mouse button is held - K_MOUSE, a key, or
   K_TICK after "hundredths" - with "frame" drawing the screen before
   each wait and the test file's own keys seen to (key_service) */
int   key_held( int hundredths, void (*frame)( void ) );
void  key_log( const char *text, unsigned int len );   /* test mode: into the log */
int   key_shift( void );
int   key_alt_held( void );         /* Alt is down by itself, no key since */
int   key_alt_letter( int key );    /* 'A'..'Z', '0'..'9', or 0 */
/* the test harness's own keys: K_EOF abandons the program (its
   app_abandon), K_DUMP and K_SHOT are written.  1 = it was one. */
int   key_service( int key );
void  app_abandon( void );          /* the program's own */
/* a window of text "page" lines high whose first line is *first, of
   0 to max_first: Up, Down, PgUp, PgDn, Home, Ctrl+Home, End and
   Ctrl+End move it.  1 = the key was one of those. */
int   scroll_key( int key, int *first, int max_first, int page );
/* which of a scroll bar's "track" cells the box is in */
int   scroll_thumb( int first, int max_first, int track );
/* scroll_thumb turned round: the first line, of 0 to max_first, for the
   box dragged to cell "at" of the track (kept on the track); -1 when
   the track or the range is too short to drag the box along */
int   scroll_from_thumb( int at, int max_first, int track );
/* a vertical scroll bar "rows" cells high in column "col": an arrow at
   each end in "attr", "track_ch" between them, and the box "thumb"
   cells below the top arrow in "box"; of two rows only the arrows, of
   one only the track */
void  scr_vbar( int top, int col, int rows, int track_ch, int thumb, uint8_t attr, uint8_t box );
/* 1 when "col" is on "word" (letter case aside) where it first stands
   in "text", a line shown from screen column "origin": a status line's
   words, clicked */
int   scr_word_at( const char *text, int origin, const char *word, int col );

/* ------------------------------------------------------------------ */
/* the mouse: the left button, as events on screen cells               */
/* ------------------------------------------------------------------ */
enum { ME_DOWN, ME_UP, ME_DRAG, ME_DOUBLE,
       ME_WHEEL };              /* the wheel turned (SCR_WHEEL): "wheel"
                                   notches, away from the hand negative */

#define WHEEL_LINES     3       /* lines a notch of the wheel scrolls */
#define WHEEL_MOST      127     /* the most notches one ME_WHEEL says */

typedef struct {
    int kind;                   /* ME_* */
    int row, col;               /* the cell it happened on; the wheel's is
                                   the cell the pointer was on */
    int shift;                  /* the shift keys at the time */
    int wheel;                  /* ME_WHEEL */
} MEVENT;

extern MEVENT mouse;            /* what the last K_MOUSE was */

void  mouse_init( void );       /* after the screen has its size (and mode) */
void  mouse_done( void );
void  mouse_where( int *row, int *col );    /* the pointer, now */
/* a text screen's pointer off while another program has the screen,
   and on again after it, the screen's size asked afresh */
void  mouse_hide( int hide );

/* ------------------------------------------------------------------ */
/* the screen                                                          */
/* ------------------------------------------------------------------ */
#define SCR_MAX_COLS    132     /* the most columns a screen may have */

#ifdef SCR_GFX
typedef uint32_t SCR_CELL;
extern int gfx_on;              /* the screen is a graphics one */
#else
typedef uint16_t SCR_CELL;
#endif
#ifndef SCR_OWN_CELL            /* defined by a program whose CELL is */
typedef SCR_CELL CELL;          /* something else (QBASIC's stack) */
#endif

/* how this program's screen layer differs from the others' */
#define SCR_CTRL_LETTERS 0x01   /* Ctrl+letter arrives as K_CTRL( 'A'..'Z' ) */
#define SCR_PLAIN_MOVES  0x02   /* Shift marks only the plain movement keys
                                   and Ctrl+Home/End, not Ctrl+arrows,
                                   Ctrl+PgUp/PgDn, Del and Ins */
#define SCR_UNDER_ALWAYS 0x04   /* scr_hot underlines its letter even in the
                                   colors of the rest */
#define SCR_SHOT_STEM    0x08   /* a picture is named from the log's first
                                   six letters, and the log line gives the
                                   name only */
#define SCR_ALT_TICK     0x10   /* Alt going down by itself, and another
                                   shift key joining it, come as K_TICK, so
                                   that letters shown while Alt is held
                                   (key_alt_held) can come and go */
#define SCR_ALT_PAD      0x20   /* Alt with the keypad's + and - comes as
                                   K_ALTPLUS and K_ALTMINUS (QBasic 1.1) */
#define SCR_HIDE_MOVES   0x40   /* a hidden cursor is moved where it is put
                                   all the same, as scr_cursor_park does
                                   (QBasic 1.1 parks it at the corner while
                                   the bar has the keys) */
#define SCR_WHEEL        0x80   /* the mouse's wheel comes as ME_WHEEL.  A
                                   program that does not say this is never
                                   told of the wheel */

typedef struct {
    int options;                /* SCR_* */
    /* scr_dump: added before "[cursor ...]" and after it, or NULL */
    void (*dump_lead)( char *line, unsigned int size );
    void (*dump_tail)( char *line, unsigned int size );
#ifdef SCR_GFX
    SCR_CELL under;             /* the bit that underlines a character */
    SCR_CELL pictures;          /* the bits that make the character a
                                   picture's data: shown as '*' in the log,
                                   a blank in a shadow */
    char (*dump_char)( SCR_CELL cell );     /* a cell in the log, or NULL */
    /* the cursor on a graphics screen, drawn by the program, or NULL */
    void (*caret)( int row, int col, int kind, int color );
#endif
} SCRSTYLE;

void  scr_style( const SCRSTYLE *style );  /* kept, not copied */
void  scr_dump_memory( char *line, unsigned int size );    /* " [memory NK]" */

extern int scr_rows, scr_cols;  /* the screen's size, which the program sets */

/* the cells, for at most "rows" by "cols" (cols up to SCR_MAX_COLS):
   nothing wanted yet, and nothing taken as shown */
void  scr_cells( int rows, int cols );
void  scr_cells_free( void );
/* scr_cells for a screen whose size changed while the program runs:
   0, and the cells there were kept, when there is no memory for these */
int   scr_cells_resize( int rows, int cols );
void  scr_clear( void );            /* every cell wanted 0 */
void  scr_repaint( void );          /* every cell sent again at the next flush */

void  scr_ch( int row, int col, int ch, uint8_t attr );
SCR_CELL scr_at( int row, int col );   /* a cell as it is wanted; 0 off the screen */
void  scr_putn( int row, int col, const char *text, int len, uint8_t attr );
/* "len" characters, each in the colors of its own byte of "attrs" */
void  scr_putattr( int row, int col, const char *text, const uint8_t *attrs, int len );
void  scr_put( int row, int col, const char *text, uint8_t attr );
void  scr_putw( int row, int col, const char *text, int width, uint8_t attr ); /* padded or cut to "width" */
/* "&File": the character after '&' in hot_attr, the '&' not shown; on a
   graphics screen underlined too when hot_attr is not attr */
void  scr_hot( int row, int col, const char *text, uint8_t attr, uint8_t hot_attr );
int   scr_hotlen( const char *text );
int   scr_hotkey( const char *text );
void  scr_fill( int row, int col, int len, int ch, uint8_t attr );
void  scr_recolor( int row, int col, int len, uint8_t attr );  /* the rest kept */
void  scr_plain( int row, int col, int len, uint8_t attr );    /* the character only */
void  scr_box( int top, int left, int bottom, int right, uint8_t attr );
void  scr_box2( int top, int left, int bottom, int right, uint8_t attr );  /* double lines */
/* the shadow a box casts: two columns to its right, one row below */
void  scr_shadow( int top, int left, int bottom, int right, uint8_t attr );
void  scr_cursor( int row, int col, int kind );     /* CUR_* */
/* the cursor hidden, and moved to "row" and "col" all the same, as a
   program that parks it there while it is hidden does */
void  scr_cursor_park( int row, int col );
/* typing over (1) or inserting (0): one state for the program's text and
   its dialogs' fields, as in DOS 7's EDIT and 6.22's HELP; while it is
   on, a cursor given as CUR_LINE is shown as CUR_BLOCK */
void  scr_overtype( int on );
int   scr_overtyping( void );
void  scr_flush( void );
void  scr_dump( void );             /* test mode: the screen into the log */

#ifdef SCR_GFX
/* graphics only; a text screen is left as it is */
void  scr_flag( int row, int col, int len, uint32_t flags );
#define SCR_PIC_SHIFT   16      /* a picture's number, in the cell */
void  scr_pic( int row, int col, int pic, int data, uint8_t attr );
void  scr_shot( void );             /* test mode: the picture beside the log */
/* a whole cell, its bits as they are given: for what asks gfx_on itself */
void  scr_cell( int row, int col, SCR_CELL cell );
void  scr_cell_run( int row, int col, const SCR_CELL *cells, int len );   /* "len" of them */

/* the program's GFX.C */
extern int gfx_cell_h;          /* scan lines in a cell */
extern int gfx_height;          /* scan lines on the screen */
void  gfx_cell( int row, int col, SCR_CELL cell );
void  gfx_flush( void );
void  gfx_pointer( int px, int py, int show );
int   gfx_snapshot( const char *path );     /* the picture as a .BMP file */
#endif

#endif
