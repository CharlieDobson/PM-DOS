/*
 * CER.H - Cerulean the program: what MAIN.C, TABS.C and SHELL.C share.
 *
 *   MAIN.C     the start, the settings, the loop, memory
 *   TABS.C     the tabs, going from page to page, the page's part of
 *              the screen, the favorites
 *   SHELL.C    everything round the page: title, menus, toolbar,
 *              address line, tab strip, status bar, and the commands
 *
 * THE SCREEN is a graphics one always (DISP.H): Cerulean does not start
 * on a machine that has none.  From the top: the title, the menu bar,
 * the toolbar, the address line, the tabs, the page with its scroll
 * bar, the status bar.  View > Full Screen leaves the tabs and the
 * page.
 *
 * TEXT ON THE SCREEN'S BARS is in the screen's code page; a page's own
 * text - its title, an address - is UTF-8 and is turned into that with
 * to_screen before it is shown in cells.
 */
#ifndef CER_H
#define CER_H

#include "sys.h"
#include "dui.h"
#include "page.h"
#include "url.h"
#include "cache.h"
#include "cookie.h"
#include "net.h"

#define TABS_MOST       8
#define HIST_MOST       40              /* pages a tab remembers */
#define HIST_MENU       9               /* ...and how many the Go menu lists */
#define FAVS_MOST       60
#define FAV_NAME_MOST   255             /* bytes of a favorite's name */
#define FAVS_MENU       14
#define ADDR_MAX        1024

#define PANE_TOOLBAR    0
#define PANE_PAGE       1
#define PANE_TABS       2

enum { CMD_NONE,
       CMD_NEWTAB, CMD_OPEN, CMD_SAVEAS, CMD_CLOSETAB, CMD_EXIT,
       CMD_TOOLBAR, CMD_STATUSBAR, CMD_STOP, CMD_REFRESH, CMD_FULLSCREEN, CMD_SCREEN, CMD_OPTIONS,
       CMD_BACK, CMD_FORWARD, CMD_HOME,
       CMD_ADDFAV, CMD_ORGFAV,
       CMD_ABOUT,
       CMD_NEXTTAB, CMD_PREVTAB, CMD_ADDRESS, CMD_FAVMENU,
       CMD_LINK_OPEN, CMD_LINK_NEWTAB, CMD_LINK_FAV,
       CMD_HIST_FIRST = 100,            /* + 0 .. HIST_MENU - 1 */
       CMD_FAV_FIRST = 200 };           /* + 0 .. FAVS_MOST - 1 */

/* how a page that is on its way takes its place among those the tab
   remembers */
enum { NAV_NEW,                 /* after the one shown; what was ahead is forgotten */
       NAV_JUMP,                /* it IS one of those remembered: Back, Forward */
       NAV_RELOAD };            /* in place of the one shown */

typedef struct {
    char   *url;
    char   *title;              /* UTF-8; NULL when it had none */
    int32_t scroll_y;
} HISTENT;

typedef struct {
    PAGE   *page;               /* the one shown; NULL before the first has come */
    PAGE   *next;               /* the one on its way */
    int     next_kind, next_at; /* NAV_*; NAV_JUMP: which of hist[] it is */
    HISTENT hist[HIST_MOST];
    int     hist_count, hist_at;        /* hist_at: the one shown, -1 for none */
    int     paint_due;          /* the page changed and has not been drawn since */
    uint32_t painted;           /* when it last was */
} TAB;

typedef struct {
    int  show_toolbar, show_status;
    int  mode_w, mode_h;
    int  cache_kb;
    char home[ADDR_MAX];
    char font_dirs[PATH_LEN];
} SETTINGS;

typedef struct {
    int title_row, menu_row;
    int tool_row, tool_rows;
    int addr_row, tabs_row;
    int page_top, page_rows, page_cols;
    int status_row;
} PLAN;

typedef struct {
    char *title, *url;          /* UTF-8 */
} FAVORITE;

/* MAIN.C */
extern SETTINGS set;
void  settings_save( void );
void  app_quit( void );
void  no_memory( void );
/* UTF-8 into the screen's code page, cut to fit; a character the code
   page has not got is a '?'.  And the other way, added to "out". */
void  to_screen( const char *utf8, char *out, unsigned int max );
void  from_screen( const char *text, BUF *out );

/* TABS.C */
extern TAB  tabs[TABS_MOST];
extern int  ntabs, cur_tab;
extern int  full_screen;
extern FAVORITE favs[FAVS_MOST];
extern int  nfavs;
#define TAB_NOW         (&tabs[cur_tab])

void  tabs_init( void );
void  tabs_done( void );
int   tab_new( void );                  /* -> its number, or -1 when there are TABS_MOST */
void  tab_close( int index );
void  tab_show( int index );
/* the tab's title for the strip, in the screen's code page */
void  tab_title( const TAB *tab, char *out, unsigned int max );
int   tab_busy( const TAB *tab );
/* the address the tab is at, or going to: "" for none */
const char *tab_address( const TAB *tab );

/* Go to an address (UTF-8 or ASCII, whole).  "flags" is FF_RELOAD,
   FF_HISTORY or 0; "linked" says the page shown sent us there. */
void  tab_go( TAB *tab, const char *url, int flags, int kind, int at, int linked );
void  tab_typed( TAB *tab, const char *text );  /* what was typed in the address line, as the screen has it */
void  tab_back( TAB *tab, int steps );          /* below 0: forward */
void  tab_stop( TAB *tab );
void  tab_reload( TAB *tab );
void  tab_save( TAB *tab );                     /* the page's own bytes into a file the user names */
int   tab_can_back( const TAB *tab );
int   tab_can_forward( const TAB *tab );

/* every tab moved along: 1 when the screen has to be drawn again */
int   tabs_poll( void );
int   tabs_busy( void );

void  page_place( void );               /* app_draw's: the page's pane and its scroll bar */
void  page_mouse( void );               /* the mouse in them */
int   page_typing( void );               /* the keys go to a field of the page */
void  page_unfocus( void );
int   page_field_key( int key );         /* 1: the field took it */
int   page_key( int key );              /* 1: the key was the page's */
void  page_wheel( int notches );
const char *page_hover( void );         /* the address under the pointer, for the status bar; NULL */
void        page_unhover( void );       /* the pointer is on the bars, not on the page */

void  favs_load( void );
int   fav_fits( const char *url );      /* 1: an address the favorites can keep */
int   fav_add( const char *title, const char *url );
void  fav_delete( int index );

/* SHELL.C */
extern PLAN plan;
void  shell_init( void );
void  shell_layout( void );
void  shell_draw( void );               /* everything but the page */
int   shell_mouse( void );              /* -> a command, 0 for none, -1 when the mouse was not on a bar */
int   shell_key( int key );             /* the address line's keys: 1 when it took the key */
int   list_pick( const char *title, const char *const *names, int count, int start );    /* -> the entry, or -1 */
void  shell_menus( void );             /* the Go and Favorites menus as they are now */
int   cmd_of_key( int key );
void  cmd_do( int cmd );
void  address_show( void );             /* the address line shows where the tab is */
void  address_refresh( void );          /* ...unless an address is being typed into it */
void  address_focus( void );
int   address_focused( void );
void  shell_tick( void );               /* the moving picture moves on */
void  screen_apply( int mode_index );
void  link_menu( const char *url, int row, int col );   /* the right button on a link */

#endif
