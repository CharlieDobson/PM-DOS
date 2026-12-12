/*
 * EDIT.H - what the parts of EDIT share.
 *
 *   MAIN.C   the command line, the windows, the commands, the loop
 *   DOC.C    a file in memory: lines, loading, saving, editing
 *   VIEW.C   a window onto a document: drawing, the cursor, selection
 *   SCR.C    the colors and the screen EDIT started on; the screen in
 *            memory, the keyboard and the mouse are CMD\LIB\SCR.C's
 *   UI.C     the menus; the menu bar, dialogs and message boxes are
 *            CMD\LIB\UI.C's
 *   DLGS.C   Open, Save As, Find, Replace, Print, Settings, Colors
 *   HELP.C   the help viewer and its text
 */
#ifndef EDIT_H
#define EDIT_H

#include "types.h"
#include "rt.h"
#include "sys.h"

#define MAX_DOCS        9       /* files open at once */
#define MAX_LINE        4096    /* bytes in one line */
#define MAX_COL         4095    /* the rightmost column the cursor reaches */

/* ------------------------------------------------------------------ */
/* the screen, the keys and the mouse: CMD\LIB\SCR.H                   */
/* ------------------------------------------------------------------ */
#include "scr.h"

#define CTRL( ch )      ((ch) & 0x1F)

/* ------------------------------------------------------------------ */
/* the colors                                                          */
/* ------------------------------------------------------------------ */
typedef struct {
    uint8_t text;       /* a window's text */
    uint8_t select;     /* selected text */
    uint8_t frame;      /* a window's frame and title */
    uint8_t title;      /* the active window's title */
    uint8_t scroll;     /* scroll bars */
    uint8_t thumb;      /* the scroll box in them */
    uint8_t menu;       /* the menu bar and menus */
    uint8_t menu_hot;   /* an access key in them */
    uint8_t menu_sel;   /* the highlighted item */
    uint8_t menu_sel_hot;
    uint8_t menu_off;   /* an item that cannot be chosen now */
    uint8_t status;     /* the status bar */
    uint8_t status_hot;
    uint8_t dlg;        /* a dialog box */
    uint8_t dlg_hot;
    uint8_t field;      /* an entry field or list in it */
    uint8_t field_sel;  /* the selected entry of a list */
    uint8_t button;
    uint8_t button_focus;
    uint8_t shadow;
} PALETTE;

extern PALETTE pal;

void  scr_init( int mono, int lines );
void  scr_done( void );
void  scr_palette( int mono );
void  scr_show_dos( void );         /* the screen EDIT was started on, until a key */

/* ------------------------------------------------------------------ */
/* a document                                                          */
/* ------------------------------------------------------------------ */
/* cap == 0 with text: the line lives in one of the document's pools,
   packed as it was loaded, until an edit needs it to grow */
typedef struct {
    char    *text;
    uint16_t len, cap;
} LINE;

typedef struct {
    LINE        *lines;
    unsigned int count, cap;
    char       **pools;            /* the blocks loaded lines are packed into */
    unsigned int npools, pool_cap;
    char         path[PATH_MAX];   /* full path; "" for a new file */
    char         name[PATH_MAX];   /* what the title bar shows */
    int          untitled;         /* UNTITLEDn's n */
    int          modified;
    int          readonly;         /* /R */
    int          binary;           /* /nnn: the line width, 0 for text */
    int          split;            /* a line longer than MAX_LINE was cut on loading */
    unsigned int at_line, at_col;  /* where its cursor was, when no window shows it */
    unsigned int at_top, at_left;
} DOC;

typedef struct {
    unsigned int line, col;     /* a byte position */
} POS;

extern int tab_size;

DOC         *doc_new( void );
void         doc_free( DOC *doc );
int          doc_load( DOC *doc, const char *path );  /* DOS error, or -1 no memory */
int          doc_save( DOC *doc, const char *path );
void         doc_set_path( DOC *doc, const char *path );
LINE        *doc_line( DOC *doc, unsigned int line );
int          doc_insert( DOC *doc, POS *at, const char *text, unsigned int len );  /* moves "at" */
int          doc_delete( DOC *doc, POS from, POS to );
unsigned int doc_joined_len( DOC *doc, POS from, POS to );    /* the line a join leaves */
int          doc_replace( DOC *doc, POS at, unsigned int old_len, const char *text,
                          unsigned int new_len );       /* -1 = the line would be too long */
char        *doc_extract( DOC *doc, POS from, POS to, unsigned int *len );         /* xfree it */
unsigned int doc_col_of( DOC *doc, LINE *line, unsigned int index );  /* byte -> screen column */
unsigned int doc_index_of( DOC *doc, LINE *line, unsigned int col );  /* screen column -> byte */
uint32_t     doc_size( DOC *doc );

/* ------------------------------------------------------------------ */
/* a window                                                            */
/* ------------------------------------------------------------------ */
typedef struct {
    DOC         *doc;
    unsigned int top;               /* the first line shown */
    unsigned int left;              /* the first column shown */
    unsigned int line;              /* the cursor's line */
    unsigned int col;               /* ...and screen column (may be past the end) */
    unsigned int want;              /* the column up and down try to keep */
    int          sel;               /* a selection is on */
    unsigned int sel_line, sel_col; /* its other end */
    int          row, height;       /* on the screen: the title row and how many rows */
} VIEW;

extern int insert_mode;

void  view_draw( VIEW *view, int active );
void  view_place_cursor( VIEW *view );
int   view_key( VIEW *view, int key );             /* 1 = it was an editing key */
void  view_goto( VIEW *view, unsigned int line, unsigned int col, int select );
void  view_sel_range( VIEW *view, POS *from, POS *to );   /* 0 if none */
int   view_has_sel( VIEW *view );
void  view_sel_clear( VIEW *view );
void  view_keep_visible( VIEW *view );
int   view_text_rows( VIEW *view );
int   view_text_cols( void );
POS   view_pos( VIEW *view );
void  view_delete_sel( VIEW *view );
int   view_insert_text( VIEW *view, const char *text, unsigned int len );
void  view_fixup( DOC *doc );       /* after a document changes under other views */

/* the parts of a window a mouse can press */
enum { VH_NONE, VH_TITLE, VH_TEXT, VH_UP, VH_DOWN, VH_PGUP, VH_PGDN, VH_VTHUMB,
       VH_LEFT, VH_RIGHT, VH_PGLEFT, VH_PGRIGHT, VH_HTHUMB };
int   view_hit( VIEW *view, int row, int col );
void  view_mouse_to( VIEW *view, int row, int col, int select );
void  view_select_word( VIEW *view );
void  view_scroll_part( VIEW *view, int part, int row, int col );

/* ------------------------------------------------------------------ */
/* the application                                                     */
/* ------------------------------------------------------------------ */
enum {
    CMD_NONE, CMD_NEW, CMD_OPEN, CMD_SAVE, CMD_SAVEAS, CMD_CLOSE, CMD_PRINT,
    CMD_EXIT, CMD_CUT, CMD_COPY, CMD_PASTE, CMD_CLEAR, CMD_FIND, CMD_REPEAT,
    CMD_REPLACE, CMD_SPLIT, CMD_SIZE, CMD_CLOSEWIN, CMD_OUTPUT, CMD_SETTINGS,
    CMD_COLORS, CMD_HELPCMDS, CMD_HELPKEYS, CMD_ABOUT,
    CMD_DOC1               /* ...to CMD_DOC1 + 8: bring that file forward */
};

extern DOC  *docs[MAX_DOCS];
extern int   ndocs;
extern VIEW  views[2];
extern int   nviews;
extern int   active;
extern char  clip_text_empty;
extern int   short_names;       /* /S */
extern int   split_at;          /* the top window's height when split */
extern char  print_port[8];

const char *err_text( int rc );     /* a DOS error, as a sentence */
void  app_layout( void );

void  app_draw( void );             /* everything under the dialogs */
void  app_status( const char *text );   /* a hint in the status bar */
void  app_command( int cmd );
int   app_can( int cmd );           /* can it be chosen right now? */
DOC  *app_doc( void );
VIEW *app_view( void );
int   app_save( DOC *doc, int ask_name );    /* 1 = saved */
int   app_open_file( const char *path );     /* 1 = opened */
int   clip_has( void );
void  clip_set( char *text, unsigned int len );  /* takes the block over */
void  edit_main( void );
void  out_of_memory( void );        /* says so, and goes on */
void  line_too_long( void );        /* the same, for a line past MAX_LINE */
extern const char too_long_line[];  /* ...and what it says */
void  app_abandon( void );          /* test mode's end: out, saving nothing */
void  app_show_doc( VIEW *view, DOC *doc );
/* ------------------------------------------------------------------ */
/* menus, dialogs, message boxes: CMD\LIB\UI.H; UI.C has EDIT's menus */
/* ------------------------------------------------------------------ */
#include "ui.h"

int   msg_box( const char *text, int buttons );
int   msg_box2( const char *line1, const char *line2, int buttons );
/* DLGS.C */
int   dlg_open( char *path );
int   dlg_saveas( DOC *doc, char *path );
int   dlg_find( int replace );
void  find_again( void );
int   find_can_repeat( void );
int   dlg_print( void );
void  dlg_settings( void );
void  dlg_colors( void );
void  dlg_about( void );
void  dlg_size_window( void );

/* HELP.C */
enum { HELP_INDEX, HELP_KEYS, HELP_MENUS, HELP_SELECT, HELP_DIALOGS, HELP_CMDLINE,
       HELP_OPEN, HELP_SAVE, HELP_FIND, HELP_REPLACE, HELP_PRINT, HELP_SETTINGS,
       HELP_COLORS, HELP_MOUSE, HELP_TOPICS };
void  help_show( int topic );

#endif
