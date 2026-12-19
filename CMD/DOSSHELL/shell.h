/*
 * SHELL.H - what the parts of DOSSHELL share.
 *
 *   MAIN.C   the command line, the lists on the screen, the loop
 *   SCR.C    the display modes, colors, icons, scroll bars; the screen
 *            in memory, the keyboard and the mouse are CMD\LIB\SCR.C's
 *   GFX.C    a cell on a graphics screen; the modes, the fonts, the
 *            picture and the pointer are CMD\LIB\GFX.C's (GFX.H)
 *   ICONS.C  the pictures a graphics screen puts beside names
 *   UI.C     the menus, message boxes, and a dialog's look on a
 *            graphics screen; the menu bar and the dialogs are
 *            CMD\LIB\UI.C's
 *   TREE.C   a drive's directories
 *   FILES.C  the files of a directory, or of a whole drive
 *   OPS.C    copy, move, delete, rename, attributes, new directories
 *   VIEW.C   a file's contents, as text or in hexadecimal
 *   PROGS.C  program groups, DOSSHELL.INI, and running a program
 *   DLGS.C   the Options dialogs, Search, Run, Associate, About
 *   HELP.C   the help viewer and its text
 */
#ifndef SHELL_H
#define SHELL_H

#include "types.h"
#include "rt.h"
#include "sys.h"
#define SCR_GFX                 /* 32-bit cells, which GFX.C may paint */
#include "scr.h"
#include "gfx.h"
#include "ui.h"

/* ------------------------------------------------------------------ */
/* RT.C: DOSSHELL's own, beside the runtime in CMD\LIB                 */
/* ------------------------------------------------------------------ */
/* fmt_dec and fmt_group_set are declared in RT.H and are DOSSHELL's
   own here (RT.C): its fmt_dec is fmt_num without the separator */
void        str_upper( char *str );
/* decimal, right-aligned in at least "width" characters, with the
   country's separator between the thousands */
char       *fmt_num( unsigned int val, int width, char *buf );
char       *fmt_dec2( unsigned int val, char *buf );  /* two digits, a leading zero */
const char *path_name( const char *path );  /* what follows the last \ or : */
const char *path_ext( const char *path );   /* what follows the name's last dot, or "" */
int         path_join( char *dst, const char *dir, const char *name, unsigned int max );
int         wild_match( const char *pattern, const char *name );

/* ------------------------------------------------------------------ */
/* the screen                                                          */
/*                                                                     */
/* A cell is a character and its colors, as on a text screen, and on   */
/* a graphics screen it may be more: a slice of an icon in place of    */
/* the character, and lines along its edges.                           */
/* ------------------------------------------------------------------ */
#define CF_TOP          0x04000000UL    /* a line along the cell's top... */
#define CF_BOTTOM       0x08000000UL
#define CF_LEFT         0x10000000UL
#define CF_RIGHT        0x20000000UL
#define CF_UNDER        0x40000000UL    /* the character underlined */
#define CF_GRAD         0x80000000UL    /* 256 colors: a shaded background */
#define CELL_ICON( id, slice )  (((uint32_t)(id) << 16) | ((uint32_t)(slice) << 24))

typedef struct {
    uint8_t desk;        /* the lines with the path and the drives */
    uint8_t title;       /* the shell's own title bar */
    uint8_t menu;        /* the menu bar and menus */
    uint8_t menu_hot;    /* an access key in them */
    uint8_t menu_sel;    /* the highlighted item */
    uint8_t menu_sel_hot;
    uint8_t menu_off;    /* an item that cannot be chosen now */
    uint8_t pane;        /* a list's text */
    uint8_t pane_title;  /* a list's title bar */
    uint8_t pane_focus;  /* ...when the keys go to that list */
    uint8_t select;      /* a selected entry */
    uint8_t select_off;  /* ...in a list the keys are not in */
    uint8_t drive_sel;   /* the drive in use */
    uint8_t scroll;      /* scroll bars */
    uint8_t thumb;       /* the scroll box in them */
    uint8_t status;      /* the status bar */
    uint8_t status_hot;
    uint8_t dlg;         /* a dialog box */
    uint8_t dlg_hot;
    uint8_t dlg_title;
    uint8_t field;       /* an entry field in it */
    uint8_t field_sel;
    uint8_t button;
    uint8_t button_focus;
    uint8_t shadow;
} PALETTE;

/* the screens there are: text ones, and graphics ones on three kinds
   of hardware (GFX.H's GA_*, which gfx_open takes) */
enum { VK_TEXT = GA_NONE, VK_EGA = GA_EGA, VK_VGA = GA_VGA, VK_VBE = GA_VBE };

typedef struct {
    uint8_t kind;               /* VK_* */
    uint8_t rows;
    uint8_t font;               /* a character's height in a graphics mode */
    const char *tag;            /* its name in DOSSHELL.INI */
    const char *kind_name;      /* the Display dialog's three columns */
    const char *res_name;
} DMODE;

#define NDMODES         10
extern const DMODE dmodes[NDMODES];

extern PALETTE pal;
extern int scr_mode;            /* the dmodes[] entry on the screen */

int      scr_mode_ok( int index );      /* this machine can show it */
int      scr_init( int index );         /* the mode it settled on */
int      scr_set_mode( int index );     /* 1 = set */
void     scr_done( void );
void     scr_suspend( void );           /* the DOS screen, for a program */
void     scr_resume( void );
void     scr_palette( int scheme );
uint32_t scr_bar_edges( void );         /* CF_TOP | CF_BOTTOM, where there is room */
int      scr_icon( int row, int col, int icon, uint8_t attr );   /* -> cells it took */

/* a scroll bar down a column: drawn, and what a press on it means
   (UI.H's SB_*) */
void  sbar_draw( int top, int bottom, int col, int first, int shown, int total );
int   sbar_hit( int top, int bottom, int col, int first, int shown, int total, int row );
int   sbar_drag( int top, int bottom, int shown, int total, int row );  /* -> first */

/* ------------------------------------------------------------------ */
/* GFX.C - a cell on a graphics screen; the screen itself is           */
/* CMD\LIB\GFX.C's (GFX.H)                                             */
/* ------------------------------------------------------------------ */
enum { IC_NONE, IC_DIR, IC_DIR_PLUS, IC_DIR_MINUS, IC_FILE, IC_PROG,
       IC_GROUP, IC_ITEM, IC_FLOPPY, IC_FIXED, IC_CDROM, IC_OTHER,
       IC_ARROW_UP, IC_ARROW_DOWN, IC_CHECK_OFF, IC_CHECK_ON, IC_RADIO_OFF,
       IC_RADIO_ON, IC_COUNT };

typedef struct {
    uint8_t width;              /* pixels: 8, 16 or 32 */
    const char *const *rows;    /* sixteen strings, a character a pixel */
} ICON;

extern const ICON icons[IC_COUNT];

extern int gfx_adapter;         /* VK_TEXT (no graphics), VK_EGA or VK_VGA */

int   gfx_enter( const DMODE *mode );   /* 1 = the mode is on */
void  gfx_scheme( int scheme );         /* the colors a new scheme or mode needs */

/* ------------------------------------------------------------------ */
/* a drive's directories                                               */
/* ------------------------------------------------------------------ */
#define TN_KIDS         0x01    /* it has directories of its own */
#define TN_OPEN         0x02    /* ...and they are showing */
#define TN_LAST         0x04    /* the last of its parent's */

typedef struct {
    char   *name;               /* the root's is "" */
    int     parent;             /* -1 for the root */
    uint8_t depth;
    uint8_t flags;
} TNODE;

typedef struct {
    int      drive;             /* 0 = A: */
    int      valid;             /* it was read */
    TNODE   *node;              /* in the order they are listed */
    int      count, cap;
    int     *vis;               /* the nodes that are showing */
    int      nvis, vis_cap;
    char     label[12];
    uint32_t free_kb, total_kb;
    int      failed;            /* why the last read failed: -1 memory, a DOS error */
} DTREE;

DTREE *tree_get( int drive, int reread );       /* NULL: the drive cannot be read */
int    tree_failed( int drive );                /* ...and why: -1 memory, a DOS error */
extern int tree_reading;                        /* inside tree_get, reading a drive */
void   tree_path( DTREE *tree, int node, char *buf );   /* "C:\A\B"; the root is "C:\" */
void   drive_root( char *buf, int drive );              /* "C:\": 4 bytes */
int    tree_find( DTREE *tree, const char *path );      /* the nearest node there is */
int    tree_vis_of( DTREE *tree, int node );    /* its line, opening what hides it */
void   tree_open( DTREE *tree, int node, int whole_branch );
void   tree_open_all( DTREE *tree );
void   tree_close( DTREE *tree, int node );
int    tree_add( DTREE *tree, int parent, const char *name );  /* -1: no memory */
void   tree_remove( DTREE *tree, int node );
void   tree_space( DTREE *tree );               /* free and total, asked again */

/* ------------------------------------------------------------------ */
/* files                                                               */
/* ------------------------------------------------------------------ */
typedef struct {
    char        *name;          /* in the list's name blocks */
    uint32_t     size;
    uint16_t     date, time;
    uint8_t      attr;
    uint8_t      sel;
    uint16_t     ext;           /* where path_ext( name ) starts in it */
    int          dir;           /* the tree node the file is in */
    unsigned int order;         /* where the disk had it */
} FENT;

/* a sum of sizes, which can pass four gigabytes: K, and the bytes over */
typedef struct {
    uint32_t kb, rest;
} BIGSIZE;

void  big_add( BIGSIZE *sum, uint32_t bytes );
char *big_fmt( const BIGSIZE *sum, char *buf );     /* 20 bytes */

typedef struct NBLOCK NBLOCK;   /* FILES.C's: a block of names */

typedef struct {
    FENT *ent;
    int   count, cap;
    NBLOCK *names;              /* where the entries' names are */
    unsigned int serial;        /* which read of the disk it is: 0 none */
    BIGSIZE total;              /* all of them together */
    int   nsel;
    BIGSIZE selected;           /* the selected ones: flist_count() */
} FLIST;

enum { SORT_NAME, SORT_EXT, SORT_DATE, SORT_SIZE, SORT_DISK };

void  flist_free( FLIST *list );
int   flist_read_dir( FLIST *list, DTREE *tree, int node, const char *filter );
int   flist_read_all( FLIST *list, DTREE *tree, const char *filter );
void  flist_sort( FLIST *list );
/* Shell sort's gaps, for flist_sort and the tree's names: the place in
   sort_gaps[] to start from for "count" items */
extern const int sort_gaps[];
int   sort_gap_top( int count );
void  flist_count( FLIST *list );               /* nsel and sel_bytes */
void  flist_path( DTREE *tree, const FENT *ent, char *buf );
void  fmt_date( uint16_t date, char *buf );     /* eight characters */
void  fmt_time( uint16_t time, char *buf );     /* "10:42a" or "22:42" */

/* ------------------------------------------------------------------ */
/* the application                                                     */
/* ------------------------------------------------------------------ */
enum { VIEW_SINGLE, VIEW_DUAL, VIEW_ALL, VIEW_PROGFILE, VIEW_PROGS };
enum { AREA_DRIVES, AREA_TREE, AREA_FILES, AREA_PROGS };

typedef struct {
    int  display;               /* a dmodes[] index */
    int  scheme;
    int  view;                  /* VIEW_* */
    int  sort_key, sort_desc;
    char filter[64];
    int  show_hidden;
    int  confirm_delete, confirm_replace, confirm_mouse;
    int  select_across;
} OPTIONS;

extern OPTIONS opt;

typedef struct {
    int    drive;
    int    drive_cur;           /* the drive the keys are on, in the drive line */
    DTREE *tree;
    int    node;                /* the directory the files are of */
    int    tree_top;            /* the first line of the tree showing */
    FLIST  files;
    int    cur, top;            /* the file the keys are on; the first showing */
    int    anchor;              /* where a Shift selection began */
    int    add_mode;            /* Shift+F8: moving does not select */
    int    stale;               /* the files are to be read again */
    int    search;              /* the list is a search's answer: 1 for one
                                   directory's, 2 for the whole drive's */
    char   search_for[64];
    /* where it is on the screen, from app_layout */
    int    row_path, row_drives, row_head, row_top, row_bot;
    int    tree_left, tree_right, file_left, file_right;
} FWIN;

extern FWIN wins[2];
extern int  nwins;
extern int  focus_win, focus_area;

enum {
    CMD_NONE,
    CMD_OPEN, CMD_RUN, CMD_PRINT, CMD_ASSOCIATE, CMD_SEARCH, CMD_VIEWFILE,
    CMD_MOVE, CMD_COPY, CMD_DELETE, CMD_RENAME, CMD_ATTRIB, CMD_MKDIR,
    CMD_SELALL, CMD_DESELALL, CMD_EXIT,
    CMD_PNEW, CMD_POPEN, CMD_PCOPY, CMD_PDELETE, CMD_PPROPS, CMD_PREORDER,
    CMD_CONFIRM, CMD_FILEOPTS, CMD_ACROSS, CMD_INFO, CMD_DISPLAY, CMD_COLORS,
    CMD_VSINGLE, CMD_VDUAL, CMD_VALL, CMD_VPROGFILE, CMD_VPROGS,
    CMD_REPAINT, CMD_REFRESH,
    CMD_EXPAND1, CMD_EXPANDBR, CMD_EXPANDALL, CMD_COLLAPSE,
    CMD_HINDEX, CMD_HKEYS, CMD_HBASICS, CMD_HCOMMANDS, CMD_HPROCS, CMD_HUSING,
    CMD_ABOUT, CMD_PROMPT
};

void  shell_main( void );
const char *err_text( int rc );     /* a DOS error, as a sentence */
void  app_layout( void );
void  app_draw( void );             /* everything under the dialogs */
void  app_status( const char *text );   /* a hint in the status bar */
void  app_command( int cmd );
int   app_can( int cmd );           /* can it be chosen right now? */
int   app_checked( int cmd );       /* does its menu line carry a mark? */
int   app_files_menu( void );       /* the keys are on files, not programs */
void  app_abandon( void );          /* test mode's end */
void  app_set_view( int view );
void  app_mode_changed( void );     /* the screen has another size now */
FWIN *app_win( void );              /* the file window the keys are in */
void  win_set_drive( FWIN *win, int drive );
void  win_set_node( FWIN *win, int node );
void  win_reload( FWIN *win );      /* its files, read again now */
void  wins_stale_all( void );       /* every window's files, to be read again */
void  wins_reread( int drive );     /* ...and the drive's directories too */
void  wins_reread_shown( void );    /* wins_reread of each drive showing */
void  wins_mark( int drive );       /* round a tree_add or tree_remove: the */
void  wins_restore( int drive );    /* windows' directories, found again */
void  app_chdir( void );            /* DOS's current directory = the window's */
void  drives_kinds( void );         /* what kind each listed drive is, asked again */
int   win_ok( const FWIN *win );    /* it has a drive that was read */

/* Select Across Directories: files that stay selected while another
   directory is the one showing */
int   kept_count( void );
const char *kept_path( int index );
void  kept_clear( void );
/* ------------------------------------------------------------------ */
/* menus, dialogs, message boxes: CMD\LIB\UI.H; UI.C has the shell's  */
/* menus, its message boxes and the look of a dialog on a graphics    */
/* screen                                                             */
/* ------------------------------------------------------------------ */
#define ID_USER         10      /* a dialog's own buttons count from here */

#define MENU_ROW        1       /* the menu bar's line; the title is above it */

int   msg_box( const char *text, int buttons );
int   msg_box2( const char *line1, const char *line2, int buttons );
int   msg_text( const char *title, const char *text, int buttons, int help );   /* lines, \n between */
void  msg_error( const char *what, int rc );    /* "what" and err_text( rc ) */
void  dlg_frame( int top, int left, int rows, int cols, const char *title );

/* a box that says what is going on while it goes on: no buttons, drawn
   when asked.  busy_show( NULL, NULL ) takes it away.  The others keep
   to the clock: busy_tick shows its lines when busy_due says so and
   keeps them otherwise, busy_poll shows the kept ones when they are
   due, busy_flush shows them now if the box is still up. */
void  busy_show( const char *line1, const char *line2 );
void  busy_gone( void );                /* app_draw drew over the box */
int   busy_due( void );                 /* 1: a fifth of a second since the box */
void  busy_tick( const char *line1, const char *line2 );
void  busy_poll( void );
void  busy_flush( void );

/* controls, filled in a line at a time */
void  ctl_label( CTL *ctl, int row, int col, const char *text );
void  ctl_text( CTL *ctl, int row, int col, int width, const char *text );
void  ctl_edit( CTL *ctl, int row, int col, int width, char *buf, int max );
void  ctl_check( CTL *ctl, int row, int col, const char *text, int *value );
void  ctl_radio( CTL *ctl, int row, int col, const char *text, int *value, int id );
void  ctl_button( CTL *ctl, int row, int col, const char *text, int id, int is_default );

/* ------------------------------------------------------------------ */
/* OPS.C - what is done to files                                       */
/* ------------------------------------------------------------------ */
typedef struct {
    char    *path;              /* whole */
    uint32_t size;
    uint16_t date, time;
    uint8_t  attr;
    uint8_t  is_dir;
} PICK;

typedef struct {
    PICK    *item;
    int      count;
    unsigned int cap;
    uint32_t bytes;
} PICKS;

int   picks_take( PICKS *picks );   /* what the command applies to: 0 = nothing */
void  picks_free( PICKS *picks );

void  op_copy( int move );
void  op_delete( void );
void  op_rename( void );
void  op_attrib( void );
void  op_mkdir( void );
void  op_print( void );
void  op_drop( PICKS *picks, const char *dest_dir, int move );  /* the mouse let go there */
int   copy_file( const char *from, const char *to, uint16_t attr );

/* VIEW.C */
void  view_file( const char *path );

/* ------------------------------------------------------------------ */
/* PROGS.C - program groups, DOSSHELL.INI, running a program           */
/* ------------------------------------------------------------------ */
#define MAX_ITEMS       160
#define TITLE_MAX       24
#define CMDS_MAX        256
#define DIR_MAX         68
#define HELP_MAX        256
#define PASS_MAX        20
#define MAX_PROMPTS     3

typedef struct {
    char title[30];             /* the box's title */
    char info[78];              /* a line of advice in it */
    char label[30];             /* what stands before the field */
    char value[64];             /* what the field starts with */
} PPROMPT;

typedef struct {
    int   is_group;
    int   parent;               /* an items[] index; -1 for the top group */
    char  title[TITLE_MAX];
    char  help[HELP_MAX];
    char  password[PASS_MAX];
    /* a program's */
    char  cmds[CMDS_MAX];       /* commands, a ; between them */
    char  dir[DIR_MAX];         /* where to start, or "" */
    int   pause;                /* wait for a key before coming back */
    PPROMPT prompt[MAX_PROMPTS];    /* the boxes %1 to %3 are asked with */
} PITEM;

extern PITEM *items;            /* items[0] is the top group, "Main" */
extern int    nitems;
extern int    prog_group;       /* the group that is showing */
extern int    prog_cur, prog_top;

int   prog_count( void );                   /* lines the list has now */
int   prog_at( int line );                  /* -> an items[] index; -1 is "back" */
int   prog_lines( int *out );               /* every line's prog_at, at once:
                                               MAX_ITEMS + 1 of them at most */
void  prog_open( void );
int   prog_help( void );                    /* 1 = the entry's own help was shown */
void  prog_new( void );
void  prog_copy( void );
void  prog_delete( void );
void  prog_props( void );
void  prog_reorder( void );
void  prog_back( void );                    /* out of a group, to the one above */

void  ini_load( void );
void  ini_save( void );

/* a command line handed to the interpreter, the screen given up for it */
int   run_command( const char *cmds, const char *dir, int pause );
int   is_program( const char *name );       /* .EXE, .COM, .BAT or .CMD */
void  run_prompt( void );                   /* Shift+F9 */
void  run_file( const char *path );         /* a program, or a file an extension is tied to */

const char *assoc_program( const char *ext );       /* NULL for none */
void  assoc_set( const char *ext, const char *program );
int   assoc_count( void );
const char *assoc_ext( int index );
const char *assoc_prog_at( int index );

/* ------------------------------------------------------------------ */
/* DLGS.C                                                              */
/* ------------------------------------------------------------------ */
void  dlg_confirmation( void );
void  dlg_file_options( void );
void  dlg_display( void );
void  dlg_colors( void );
void  dlg_show_info( void );
int   info_line( FWIN *win, int line, char *buf, unsigned int max ); /* 0 past the last */
void  dlg_search( void );
void  dlg_run_line( void );
void  dlg_associate( void );
void  dlg_about( void );
int   input_box( const char *title, const char *info, const char *label,
                 char *buf, int max, int width, int help, int hidden );
const char *scheme_name( int index );
int   scheme_count( void );
void  scheme_fill( int index, int graphics, PALETTE *out );

/* HELP.C */
enum { HELP_INDEX, HELP_KEYS, HELP_BASICS, HELP_COMMANDS, HELP_PROCS, HELP_USING,
       HELP_FILES, HELP_PROGRAMS, HELP_DISPLAY, HELP_DIALOGS, HELP_VIEWER,
       HELP_TOPICS };
void  help_show( int topic );

#endif
