/*
 * PMD.H - what the parts of PMD share.
 *
 *   MAIN.C     the command line, the main screen, the commands
 *   SCR.C      the colors and the screen PMD started on; the screen in
 *              memory, the keyboard and the mouse are CMD\LIB\SCR.C's
 *   UI.C       the menus, the text window; the menu bar, dialogs and
 *              message boxes are CMD\LIB\UI.C's
 *   TEXT.C     a page as lines of text; reading the ROMs
 *   CPU.C      the processor: CPUID where there is one
 *   PGSYS.C    the pages Computer, Video, OS Version, Network, Mouse,
 *              Other Adapters
 *   PGMEM.C    Memory, TSR Programs, Device Drivers
 *   PGPORT.C   Disk Drives, LPT Ports, COM Ports, IRQ Status
 *   REPORT.C   the report: /F /P /S and File, Print Report
 *   TOOLS.C    Find File, the file viewer, Memory Block Display, Memory
 *              Browser, Insert Command, Test Printer, About
 *   SYS_D32.C  every call to the kernel
 *   DOSINT.ASM startup, the interrupt thunks, ports, the processor
 *   ..\LIB     the runtime instead of a C library (RT.H)
 */
#ifndef PMD_H
#define PMD_H

#include "types.h"
#include "rt.h"
#include "sys.h"
#include "scr.h"

#define PMD_VERSION     "1.00"

/* ------------------------------------------------------------------ */
/* the colors                                                          */
/* ------------------------------------------------------------------ */
typedef struct {
    uint8_t desk;        /* the main screen behind the buttons */
    uint8_t summary;     /* the text beside a button */
    uint8_t push;        /* a button on the main screen */
    uint8_t push_hot;    /* its access key */
    uint8_t push_focus;  /* the one Enter would press */
    uint8_t push_shadow;
    uint8_t menu;        /* the menu bar and menus */
    uint8_t menu_hot;    /* an access key in them */
    uint8_t menu_sel;    /* the highlighted item */
    uint8_t menu_sel_hot;
    uint8_t menu_off;    /* an item that cannot be chosen now */
    uint8_t status;      /* the status bar */
    uint8_t dlg;         /* a dialog box or a page */
    uint8_t dlg_hot;
    uint8_t field;       /* an entry field in it */
    uint8_t field_sel;
    uint8_t button;
    uint8_t button_focus;
    uint8_t shadow;
    uint8_t map;         /* the memory map's cells */
    uint8_t map_sel;     /* the block picked out in it */
} PALETTE;

extern PALETTE pal;

void  scr_init( void );
void  scr_done( void );

/* ------------------------------------------------------------------ */
/* a page: lines of text                                               */
/* ------------------------------------------------------------------ */
typedef struct {
    char **line;
    int    count, cap;
    int    failed;                  /* a line was lost for want of memory */
} TEXT;

void  tx_init( TEXT *text );
void  tx_free( TEXT *text );
void  tx_add( TEXT *text, const char *line );
void  __cdecl tx_addf( TEXT *text, const char *fmt, ... );
int   tx_width( const TEXT *text );
/* "Label: value", the labels of a page ending in one column */
void  tx_field( TEXT *text, int label_width, const char *label, const char *value );
void  __cdecl tx_fieldf( TEXT *text, int label_width, const char *label, const char *fmt, ... );

/* the ROMs, through sys_peek */
uint8_t     *rom_load( uint32_t addr, unsigned int len ); /* xfree it; NULL = no memory */
int          rom_find_name( const uint8_t *rom, unsigned int len, const char *const *names ); /* index, or -1 */
int          rom_versions( const uint8_t *rom, unsigned int len, char found[3][64] );
int          rom_date( const uint8_t *rom, unsigned int len, char *date ); /* "mm/dd/yy" */
/* the readable text round rom[at]: its start and length, lines and all */
unsigned int rom_string( const uint8_t *rom, unsigned int len, unsigned int at, unsigned int *length );

/* ------------------------------------------------------------------ */
/* the pages                                                           */
/* ------------------------------------------------------------------ */
enum {
    PG_COMPUTER, PG_MEMORY, PG_VIDEO, PG_NETWORK, PG_OS, PG_MOUSE, PG_OTHER,
    PG_DISK, PG_LPT, PG_COM, PG_IRQ, PG_TSR, PG_DEVICE, PG_COUNT
};

#define SUM_WIDTH       18      /* a summary line beside a button */

extern const char *const page_names[PG_COUNT];

/* "report": for paper - the memory map in letters, not block characters */
void  page_build( int page, TEXT *text, int report );
void  page_summary( int page, char *line1, char *line2 );

/* CPU.C */
typedef struct {
    char name[64];              /* "Intel Pentium II", "486DX", "80386" */
    char vendor[16];            /* CPUID's twelve letters, or "" */
    char brand[52];             /* CPUID's own name for it, or "" */
    char features[80];
    int  cpuid;                 /* there is a CPUID instruction */
    int  family, model, stepping;
    int  level;                 /* 3 for a 386, 4, 5, 6... */
    int  fpu_internal;          /* the coprocessor is part of it */
} CPUINFO;
void  cpu_identify( CPUINFO *cpu );

/* PGSYS.C */
void  pg_computer( TEXT *text );
void  pg_video( TEXT *text );
void  pg_os( TEXT *text );
void  pg_network( TEXT *text );
void  pg_mouse( TEXT *text );
void  pg_other( TEXT *text );
void  sum_computer( char *line1, char *line2 );
void  sum_video( char *line1, char *line2 );
void  sum_os( char *line1, char *line2 );
void  sum_network( char *line1, char *line2 );
void  sum_mouse( char *line1, char *line2 );
void  sum_other( char *line1, char *line2 );
int   bus_is_mca( void );
int   mouse_com_port( void );       /* 1..4 when the mouse is a serial one, or 0 */
int   game_port( int stick[4], int *switches );     /* 1 = there is one */

/* PGMEM.C */
#define MAP_ROWS        24      /* A000h to FC00h, 16K a row */
#define MAP_COLS        16      /* 1K a cell */
enum { MC_EMPTY, MC_RAM, MC_ROM, MC_MAYBE, MC_FRAME, MC_UMB_USED, MC_UMB_FREE };

typedef struct {
    char     name[20];
    uint32_t seg;               /* the block's header */
    uint32_t size;              /* bytes */
    char     params[34];
} MEMITEM;

void  pg_memory( TEXT *text, int report );
void  pg_tsr( TEXT *text );
void  pg_device( TEXT *text );
void  sum_memory( char *line1, char *line2 );
void  mem_map( uint8_t map[MAP_ROWS][MAP_COLS] );  /* what is at each K above 640K */
int   mem_map_char( int kind, int report );
int   mem_items( MEMITEM **items );                /* the blocks below 1MB; xfree it */
const char *mem_owner_name( uint32_t seg );        /* who owns an address below 1MB */
int   dev_present( const char *name );           /* a character device of that name is loaded */

/* PGPORT.C */
void  pg_disk( TEXT *text );
void  pg_lpt( TEXT *text );
void  pg_com( TEXT *text );
void  pg_irq( TEXT *text );
void  sum_disk( char *line1, char *line2 );
void  sum_lpt( char *line1, char *line2 );
void  sum_com( char *line1, char *line2 );
int   lpt_port( int index );                    /* 0..2 -> its address, or 0 */
int   com_port( int index );                    /* 0..3 -> its address, or 0 */

/* ------------------------------------------------------------------ */
/* the application                                                     */
/* ------------------------------------------------------------------ */
enum {
    CMD_NONE,
    CMD_FIND, CMD_REPORT, CMD_EXIT,
    CMD_BLOCKS, CMD_BROWSE, CMD_INSERT, CMD_PRINTER,
    CMD_ABOUT,
    CMD_VIEW1,              /* ...to CMD_VIEW1 + MAX_VIEWS - 1: show that file */
    CMD_PAGE = 100          /* + PG_*: show that page */
};

#define MAX_VIEWS       6

extern int  view_count;
extern char view_names[MAX_VIEWS][14];
extern char view_paths[MAX_VIEWS][PATH_MAX];

const char *err_text( int rc );     /* a DOS error, as a sentence */
void  app_draw( void );             /* everything under the dialogs */
void  app_status( const char *text );   /* a hint in the status bar */
int   app_can( int cmd );
void  app_abandon( void );          /* test mode's end */
void  pmd_main( void );
void  out_of_memory( void );

/* ------------------------------------------------------------------ */
/* menus, dialogs, message boxes: CMD\LIB\UI.H; UI.C has PMD's menus  */
/* ------------------------------------------------------------------ */
#include "ui.h"

int   msg_box( const char *text, int buttons );
int   msg_box2( const char *line1, const char *line2, int buttons );

/* a window of text with a title and an OK button: a page, or a file.
   "mark" picks out a block of it in another color - the memory map -
   or is NULL */
typedef struct {
    int     first, lines;           /* which lines of the text */
    int     col, width;             /* and which columns of them */
    uint8_t attr;
} TEXTMARK;

void  text_window( const char *title, const TEXT *text, const TEXTMARK *mark );

/* REPORT.C */
#define RPT_CUSTOMER    0
#define RPT_SUMMARY     1
#define RPT_PAGE        2       /* + PG_*: thirteen of them */
#define RPT_BROWSER     (RPT_PAGE + PG_COUNT)
#define RPT_FILE        (RPT_BROWSER + 1)   /* + a view_names index */
#define RPT_ITEMS       (RPT_FILE + MAX_VIEWS)

typedef struct {
    char field[8][52];          /* name, company, two address lines, city,
                                   country, telephone, comments */
} CUSTOMER;

extern const char *const customer_labels[8];
extern const char *const port_names[7];     /* LPT1-LPT3, COM1-COM4; Test Printer's too */

int   report_write( const char *path, const uint8_t *items, const CUSTOMER *who ); /* DOS error */
void  report_summary_text( TEXT *text );
void  cmd_report( void );           /* File, Print Report... */

/* TOOLS.C */
void  views_find( void );           /* which of the files to view exist, and where */
void  cmd_view( int index );
void  cmd_find_file( void );
void  cmd_blocks( void );
void  cmd_browse( void );
void  cmd_insert( void );
void  cmd_printer( void );
void  cmd_about( void );
int   file_to_text( const char *path, TEXT *text );         /* DOS error */
void  browse_text( TEXT *text );    /* the strings of every ROM, for the report */

#endif
