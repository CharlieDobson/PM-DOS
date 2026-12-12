/*
 * HELP.H - what the parts of HELP share.
 *
 *   MAIN.C   the command line, the commands, the status bar, the loop
 *   HLP.C    the help file: loading it, its topics and contexts, and
 *            a line of it rendered into characters, colors and links
 *   VIEW.C   the help window: drawing, the cursor, the links, the
 *            scroll bar, the mouse
 *   SCR.C    the colors and the screen HELP started on; the screen in
 *            memory, the keyboard and the mouse are CMD\LIB\SCR.C's
 *   UI.C     the menus; the menu bar, dialogs and message boxes are
 *            CMD\LIB\UI.C's
 *   DLGS.C   Find, Print, Printer Setup, About
 *
 * The screen, keyboard, mouse, menu and dialog code is EDIT's (CMD\EDIT),
 * as PMD's is; what is new is the help file and its window.
 */
#ifndef HELP_H
#define HELP_H

#include "types.h"
#include "rt.h"
#include "sys.h"

/* ------------------------------------------------------------------ */
/* the screen, the keys and the mouse: CMD\LIB\SCR.H                   */
/* ------------------------------------------------------------------ */
#include "scr.h"

/* ------------------------------------------------------------------ */
/* the colors                                                          */
/* ------------------------------------------------------------------ */
typedef struct {
    uint8_t text;       /* the topic's text */
    uint8_t bold;       /* \b text */
    uint8_t italic;     /* \i text, and the brackets round a link */
    uint8_t under;      /* \u text */
    uint8_t frame;      /* the window's frame */
    uint8_t title;      /* the window's title */
    uint8_t scroll;     /* the scroll bar */
    uint8_t thumb;      /* the scroll box in it */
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

/* ------------------------------------------------------------------ */
/* the help file                                                       */
/* ------------------------------------------------------------------ */
typedef struct {
    const char *name;       /* the context, as written, NUL-terminated */
    int   topic;
} CONTEXT;

typedef struct {
    const char *title;          /* .topic's text, or its first context */
    unsigned int first;         /* its first line in hlines */
    unsigned int count;         /* how many lines */
    int          freeze;        /* .freeze: lines kept at the top */
} TOPIC;

typedef struct {
    const char *text;       /* the line as written, escapes and all */
    uint16_t len;
} HLINE;

extern TOPIC       *topics;
extern int          ntopics;
extern CONTEXT     *contexts;
extern int          ncontexts;
extern HLINE       *hlines;
extern unsigned int nhlines;

#define RL_MAX      256     /* columns a rendered line can have */
#define RL_LINKS    40      /* links on one line */

typedef struct {
    int   start, end;       /* columns [start, end) of the link's text */
    const char *ctx;        /* the context it leads to */
    int   ctx_len;
} HLINK;

typedef struct {
    uint8_t ch[RL_MAX];
    uint8_t attr[RL_MAX];
    int     len;
    HLINK   links[RL_LINKS];
    int     nlinks;
} RLINE;

int   hlp_load( const char *path );                 /* a DOS error, -1 no memory, -2 not a help file */
int   hlp_find( const char *context );              /* a topic, or -1 */
int   hlp_find_n( const char *context, int len );
void  hlp_render( unsigned int line, RLINE *out );  /* a line of hlines, as it is shown */
void  hlp_plain( unsigned int line, char *out, int max ); /* ...as text alone, for printing and finding */
const HLINE *hlp_line( int topic, unsigned int line ); /* a topic's line */

/* ------------------------------------------------------------------ */
/* the help window                                                     */
/* ------------------------------------------------------------------ */
typedef struct {
    int          topic;         /* -1: nothing shown */
    unsigned int top;           /* the first scrolled line shown (after the frozen ones) */
    unsigned int line, col;     /* the cursor */
    unsigned int want;          /* the column Up and Down try to keep */
} HVIEW;

extern HVIEW view;

int   view_rows( void );                                 /* text rows in the window */
int   view_cols( void );
void  view_show( int topic );                            /* a topic, cursor at its first link */
void  view_draw( void );
void  view_place_cursor( void );
int   view_key( int key );                               /* 1 = the window took it */
void  view_keep_visible( void );
void  view_goto( unsigned int line, unsigned int col );  /* the cursor, and scroll to it */
int   view_link_at_cursor( HLINK *link );                /* 1 = the cursor is on a link */
int   view_next_link( int step, int letter );            /* Tab, Shift+Tab, a letter: moves the cursor */
void  view_scroll( int lines );
int   view_lines( void );                                /* lines in the topic shown */
void  view_dump( char *buf, unsigned int max );          /* test mode: the window's numbers */

/* the parts of the window a mouse can press */
enum { VH_NONE, VH_TEXT, VH_UP, VH_DOWN, VH_PGUP, VH_PGDN, VH_VTHUMB };
int   view_hit( int row, int col );
void  view_scroll_part( int part, int row, int col );
void  view_mouse_to( int row, int col );

/* ------------------------------------------------------------------ */
/* the application                                                     */
/* ------------------------------------------------------------------ */
enum {
    CMD_NONE, CMD_PRINT, CMD_EXIT, CMD_FIND, CMD_REPEAT, CMD_HOWTO, CMD_ABOUT,
    CMD_CONTENTS, CMD_NEXT, CMD_PREV, CMD_BACK
};

/* contexts the viewer itself looks for in the help file */
#define CTX_CONTENTS    "Contents"
#define CTX_HOWTO       "Help on Help"
#define CTX_MENU_FILE   "File Menu"
#define CTX_MENU_SEARCH "Search Menu"
#define CTX_MENU_HELP   "Help Menu"
#define CTX_PRINT_CMD   "Print Command"
#define CTX_EXIT_CMD    "Exit Command"
#define CTX_FIND_CMD    "Find Command"
#define CTX_REPEAT_CMD  "Repeat Last Find Command"
#define CTX_HOWTO_CMD   "Help on Help Command"
#define CTX_ABOUT_CMD   "About Command"
#define CTX_FIND_DLG    "Find Dialog"
#define CTX_PRINT_DLG   "Print Dialog"
#define CTX_SETUP_DLG   "Printer Setup Dialog"
#define CTX_NOTFOUND    "Match Not Found"   /* the "Match not found" box's own topic */

const char *err_text( int rc );     /* a DOS error, as a sentence */
void  app_draw( void );             /* everything under the dialogs */
void  app_status( const char *text );   /* a hint in the status bar */
void  app_command( int cmd );
int   app_can( int cmd );           /* can it be chosen right now? */
void  app_show( int topic );        /* a topic, remembering where we were */
void  app_show_ctx( const char *context );  /* ...by name; nothing when there is none */
void  app_find_next( void );
void  help_main( void );
void  out_of_memory( void );        /* says so, and goes on */
void  app_abandon( void );          /* test mode's end: out */
void  help_show( const char *context );     /* F1 in a dialog or a menu */

extern char print_port[8];

/* ------------------------------------------------------------------ */
/* menus, dialogs, message boxes: CMD\LIB\UI.H; UI.C has HELP's menus */
/* ------------------------------------------------------------------ */
#include "ui.h"

/* "help" is the context F1 and a Help button show */
int   msg_box( const char *text, int buttons, const char *help );
int   msg_box2( const char *line1, const char *line2, int buttons, const char *help );

/* DLGS.C */
int   dlg_find( void );             /* 1 = a search was asked for and done */
int   find_can_repeat( void );
void  find_again( void );
int   dlg_print( void );
void  dlg_about( void );

#endif
