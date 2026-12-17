/*
 * XARC.H - XARC.EXE's front end: XArchive's DOS text screen as a native
 * PM-DOS program.
 *
 *   SCR.C      the screen as cells, the keyboard and the mouse
 *   GFX.C      the same cells in VGA graphics (XARC /G)
 *   UI.C       boxes, buttons, message boxes, the title and status
 *              lines, and the critical-error question
 *   UIWID.C    fields, check boxes, the progress and wait boxes, and the
 *              text viewer
 *   MENU.C     the menu bar
 *   LIST.C     the list, flat or as a tree
 *   DIRS.C     a directory as rows, and the drives and folders as a tree
 *   FIND.C     the directory search and whether a drive is there
 *              (declared in XSYS.H; TREEVIEW and PMDOSPLT.C use it too)
 *   FILEBOX.C  the folder and file chooser
 *   ARCVIEW.C  folders over an archive's flat entry list
 *   ARCICON.C  the icons the graphics screen puts beside each row
 *   COMPDLG.C  File > Compress
 *   XARC.C     the program: the window, the menus, every action
 *   CLI.C      XARC L, T, X, A and MEM
 *   MAIN.C     the start: switches, preferences, which of the two
 *
 * It is the DOS front end (DU32\XARCHIVE\DOSBUILD, C++ on the DOSForms
 * toolkit) rewritten in C, screen for screen: the same layout, colours,
 * keys, mouse and words.  The toolkit's half - SCR, GFX, UI, UIWID and
 * MENU - is declared in DFORMS.H, which TREEVIEW includes as well; this
 * file has the rest.
 */
#ifndef XARC_H
#define XARC_H

#include "dforms.h"
#include <direct.h>
#include <sys/stat.h>
#include "arcfile.h"
#include "arccomp.h"
#include "numfmt.h"
#include "arcpref.h"
#include "arccryp.h"

/* ------------------------------------------------------------------ */
/* LIST.C                                                              */
/* ------------------------------------------------------------------ */
typedef void (*ROWFILL)( void *user, int row, char *buf, int buflen );
typedef void (*ROWACT)( void *user, int row );
typedef int  (*ROWINT)( void *user, int row );
typedef void (*ROWNAME)( void *user, int row, char *buf, int buflen );

/* what the rows on the screen were drawn from, besides the rows' own
   data and the marks: the bar can move without drawing the rest only
   while all of it is the same */
typedef struct {
    int      fg, bg, mark_fg, mark_icon, name_width, icons, count, top;
    ROWFILL  fill;
    void    *user;
    ROWINT   row_icon, depth, has_kids, expanded;
    ROWNAME  label;
} LISTLOOK;

typedef struct {
    RECT     at;                        /* the frame, from 0 */
    int      fg, bg, sel_fg, sel_bg, mark_fg;
    char     header[128];
    int      count, sel, top;
    uint8_t *marks;
    int      mark_count;
    void    *user;
    ROWFILL  fill;
    ROWACT   on_activate, on_double;
    void  (*on_marks)( void *user );
    ROWINT   can_mark, row_icon;
    int      mark_icon;
    /* a tree: the list owns the name field at the left */
    ROWINT   depth, has_kids, expanded, toggle;
    ROWNAME  label;
    int      name_width;
    int      last_click_row;
    uint32_t last_click_at;
    /* the list as list_draw last left it on the screen */
    DRAWN    drawn;
    LISTLOOK drawn_look;
    int      drawn_sel;
} LIST;

void  list_init( LIST *lst, int fg, int bg );
void  list_free( LIST *lst );
void  list_region( LIST *lst, int row, int col, int end_row, int end_col );
void  list_header( LIST *lst, const char *text );
void  list_data( LIST *lst, int count, ROWFILL fill, void *user );
void  list_count( LIST *lst, int count );       /* the same list, more or fewer */
void  list_tree( LIST *lst, ROWINT depth, ROWINT has_kids, ROWINT expanded,
                 ROWINT toggle, ROWNAME label, int name_width );
void  list_toggle_node( LIST *lst, int row );
void  list_select( LIST *lst, int row );
int   list_marked( const LIST *lst, int row );
void  list_mark( LIST *lst, int row, int on );
void  list_mark_all( LIST *lst );
void  list_unmark_all( LIST *lst );
void  list_invert( LIST *lst );
int   list_get_marked( const LIST *lst, int *out, int max );
void  list_draw( LIST *lst );
int   list_event( LIST *lst, const EVENT *ev );    /* 1 = the list's */

/* ------------------------------------------------------------------ */
/* DIRS.C                                                              */
/* ------------------------------------------------------------------ */
#define DS_PATHLEN      260

enum { DS_PARENT, DS_DRIVE, DS_DIR, DS_FILE };

typedef struct {
    unsigned name;              /* where its name is in the pool */
    int      kind;
    uint64_t size;              /* all 64 bits the search gave */
    uint16_t date, time;
    uint8_t  attr;
} DSENT;

typedef struct {
    DSENT   *ents;
    int      count, cap;
    char    *pool;              /* the names, one after another */
    unsigned pool_used, pool_cap;
    char     path[DS_PATHLEN];
    int      drives;            /* the drive list, not a directory */
    char     filter[64];
    int      files_only;
    int      cut;               /* more entries than the list could hold */
} DIRSCAN;

void     dirscan_init( DIRSCAN *ds );
void     dirscan_free( DIRSCAN *ds );
int      dirscan_rescan( DIRSCAN *ds );
int      dirscan_path( DIRSCAN *ds, const char *dir ); /* by name, not by moving */
void     dirscan_empty( DIRSCAN *ds );
void     dirscan_show_directory( DIRSCAN *ds );
int      dirscan_items( const DIRSCAN *ds );
int      dirscan_kind( const DIRSCAN *ds, int row );
const char *dirscan_name( const DIRSCAN *ds, int row );
void     dirscan_disp( const DIRSCAN *ds, int row, char *buf, int buflen );
uint64_t dirscan_size( const DIRSCAN *ds, int row );
int      dirscan_is_dir( const DIRSCAN *ds, int row );
int      dirscan_is_up( const DIRSCAN *ds, int row );
void     dirscan_date( const DIRSCAN *ds, int row, char *buf, int buflen );
void     dirscan_attr( const DIRSCAN *ds, int row, char *buf, int buflen );
void     dirscan_full( const DIRSCAN *ds, int row, char *dst, int size );
int      dirscan_enter( DIRSCAN *ds, int row );
int      dirscan_up( DIRSCAN *ds );

#define DT_MAX_DEPTH    34

/* a row of the tree; its name is in the tree's pool */
typedef struct {
    uint32_t name;              /* where its name is in the pool */
    uint8_t  depth;
    uint8_t  flags;
} DTNODE;

#define DT_OPEN     0x01
#define DT_KIDS     0x02
#define DT_DRIVE    0x04

/* the rows grow by doubling, and so does the pool, which drops the
   names of shut branches when it has to grow */
typedef struct {
    DTNODE  *nodes;
    int      count, cap;
    char    *pool;              /* the names, one after another */
    uint32_t pool_used, pool_cap;
} DIRTREE;

#define DT_NAME( dt, row )  ((dt)->pool + (dt)->nodes[row].name)

void  dirtree_init( DIRTREE *dt );
void  dirtree_free( DIRTREE *dt );
int   dirtree_build( DIRTREE *dt );
void  dirtree_path( const DIRTREE *dt, int row, char *dst, int size );
int   dirtree_open( DIRTREE *dt, int row );
int   dirtree_close( DIRTREE *dt, int row );
int   dirtree_reveal( DIRTREE *dt, const char *path );

/* ------------------------------------------------------------------ */
/* FILEBOX.C                                                           */
/* ------------------------------------------------------------------ */
enum { FB_OPEN, FB_SAVE, FB_DIR };

/* "start" is the folder the tree opens on (NULL: the current one) and
   "name" the file's name suggested for FB_SAVE; what was chosen goes
   to "out".  1 = something was chosen. */
int   file_box( const char *title, const char *prompt, int mode, const char *filter,
                const char *start, const char *name, char *out, int size );

/* ------------------------------------------------------------------ */
/* ARCVIEW.C                                                           */
/* ------------------------------------------------------------------ */
void  view_attach( ArcFile *arc );
void  view_folder_mode( int on );
int   view_is_folder_mode( void );
int   view_rebuild( void );
int   view_count( void );
const char *view_cwd( void );
int   view_is_up( int row );
int   view_is_dir( int row );
int   view_index( int row );
void  view_row_name( int row, char *dst, int size );
int   view_enter( int row );
int   view_up( void );
void  view_set_cwd( const char *path );
int   view_expand_one( int row, int *out, int max );
int   view_expand( const int *rows, int nrows, int *out, int max );
int   view_max_expanded( void );

/* ------------------------------------------------------------------ */
/* ARCICON.C                                                           */
/* ------------------------------------------------------------------ */
void  icons_register( void );
int   icon_up( void );
int   icon_drive( void );
int   icon_folder( void );
int   icon_file( void );
int   icon_mark( void );
int   icon_for_name( const char *name );
int   name_is_archive( const char *name );     /* Enter opens it            */
int   name_is_text( const char *name );        /* Enter shows it            */
const char *name_ext( const char *path );      /* last component's, or NULL */

/* ------------------------------------------------------------------ */
/* COMPDLG.C                                                           */
/* ------------------------------------------------------------------ */
#define CD_PATH_MAX     260

typedef struct {
    char archive[CD_PATH_MAX];
    int  fmt;                   /* ARC_CF_ZIP, ARC_CF_7Z */
    int  keep_paths;
    int  clear_arc;
    char exclude[TF_TEXT_MAX];
} COMPRESULT;

int   compress_dialog( const char *what, COMPRESULT *res );

/* ------------------------------------------------------------------ */
/* XARC.C, CLI.C                                                       */
/* ------------------------------------------------------------------ */
int   tui_run( const char *open_first, int graphics );
int   cli_is_help( const char *arg );
int   cli_is_mem( const char *arg );
int   cli_is_cmd( const char *arg );
void  cli_usage( void );
int   cli_memory( void );
int   cli_run( int argc, char **argv );
int   cli_video_switch( const char *arg, int *graphics );
void  mem_warn_text( char *buf, int size );
const char *test_passed_text( ArcFile *arc );
const char *mem_hint( int rc );
extern const char not_written[];
uint32_t comp_percent( uint32_t in, uint32_t out );
void  fmt_total( uint64_t val, char *buf );     /* grouped */
const char *base_name( const char *path );

#endif
