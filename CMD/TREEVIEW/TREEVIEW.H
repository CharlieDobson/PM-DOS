/*
 * TREEVIEW.H - TREEVIEW.EXE: DiskStat, the Dobson Utilities' drive
 * space and folder-size viewer, as a native PM-DOS program.
 *
 *   SCAN.C      the disk: free space, folder sizes, the tree's rows
 *   USAGEBAR.C  the left pane: the bar, or the pie on /G, and the legend
 *   FOLDTREE.C  the right pane: the folders with their sizes
 *   MAIN.C      the start, the menus and the loop
 *
 * It is the DOS DiskStat (DUSOURCE\DISKSTAT: DOSMAIN, SCAN, USAGEBAR
 * and FOLDTREE .CPP on the DOSForms toolkit) in C, screen for screen.
 * The toolkit's part is XARC.EXE's, which made the same move first:
 * SCR, GFX, MENU and UI are compiled in CMD\XARC and linked from there,
 * and DFORMS.H declares them; LIBC, LIBIO, FIND (the directory search),
 * XSYS.H and INC\ are XARC's C library, used the same way.  As in XARC,
 * the drawing calls (df_*) count rows and columns from 1 and a widget's
 * rectangle counts them from 0, the way the toolkit had them.
 */
#ifndef TREEVIEW_H
#define TREEVIEW_H

#include "dforms.h"

#define APP_NAME        "TreeView"

/* ------------------------------------------------------------------ */
/* SCAN.C - the disk model, as DISKMODL.HPP had it                     */
/* ------------------------------------------------------------------ */
#define NODE_HAS_CHILDREN   0x01
#define NODE_EXPANDED       0x02

typedef struct {
    char    *name;              /* the folder's name, long if it has one */
    uint64_t total_size;        /* bytes in the files of its whole subtree */
    uint8_t  depth;             /* nesting level (0 = a child of the root) */
    uint8_t  flags;             /* NODE_HAS_CHILDREN | NODE_EXPANDED */
} NODE;

extern int      current_drive;  /* 1 = A:, 2 = B:, 3 = C:, ... */
extern uint64_t total_disk_space;
extern uint64_t free_disk_space;
extern uint64_t used_disk_space;
extern NODE    *tree_nodes;
extern int      tree_count;
extern int      selected_node;  /* -1 = none, else the cursor's row */
extern int      data_valid;

int   detect_drives( int *drives, int max );    /* C: and up */
int   drive_ready( int drive );                 /* 0 = Cancel */
int   scan_drive_ask( void );                   /* 0 = figures short */
void  expand_node_ask( int idx );
void  collapse_node( int idx );
void  clear_scan( void );

/* "1,234.5 MB": a size as the panes show it, digits grouped by the
   country; and "12.3%" of the disk */
void     format_size( uint64_t bytes, char *buf );
void     format_pct( uint64_t part, uint64_t whole, char *buf );
uint32_t per_whole( uint64_t part, uint64_t whole, uint32_t scale ); /* part * scale / whole */
void     shorten_name( char *dst, int room, const char *name );

/* ------------------------------------------------------------------ */
/* USAGEBAR.C, FOLDTREE.C                                              */
/* ------------------------------------------------------------------ */
void  usage_region( int row, int col, int end_row, int end_col );
void  usage_draw( void );

void  tree_region( int row, int col, int end_row, int end_col );
void  tree_after_scan( void );
void  tree_draw( void );
int   tree_event( const EVENT *ev );   /* 1 = the tree's */

#endif
