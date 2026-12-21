/*
 * SETUP.H - everything the parts of SETUP.EXE share.
 *
 * SETUP.EXE IS TWO PROGRAMS IN ONE FILE.  The same C is compiled twice:
 *
 *   PLAT16.C   a 16-bit real-mode MS-DOS program (Open Watcom, large
 *              model).  This is the half an MS-DOS user starts: it
 *              upgrades the DOS on drive C: to PM-DOS.
 *   PLAT32.C   a PM-DOS native (D32) program.  This is the half that
 *              runs when the machine was started from the Setup disk,
 *              CD or USB stick: it can partition and format a hard
 *              disk, install on an empty one or upgrade the DOS on it.
 *
 * TOOLS\D32BIND puts the 16-bit .EXE in front of the D32 image, so
 * MS-DOS runs the first and PM-DOS the second (see D32BIND.C).  What
 * the halves are allowed to do differs only through the platform layer
 * (PLAT.H) and the plat_caps bits it sets; every screen, every file
 * rule and the copying itself are this one source.  What only one half
 * can reach - the partitioning, the format and SETUP /W, or Uninstall -
 * is left out of the other at compile time (HALF32, PLAT.H), the words
 * with it (TEXT.H).
 *
 * WRITTEN FOR A 16-BIT INT.  An "int" here is only ever a small count,
 * a row, a key or a flag.  Sizes, sector numbers and offsets are uint32_t,
 * and a product of two of them is cast first.  No uint64_t anywhere: the
 * 16-bit half has no library helpers for it and a sector count fits in
 * 32 bits.  No object is larger than 32K.
 *
 * THE SCREENS ARE MS-DOS 6.22 SETUP'S: where everything is, the colours,
 * what each key does.  The wording is PM-DOS's own (TEXT.C).
 */
#ifndef SETUP_H
#define SETUP_H

#include "types.h"
#include "plat.h"

/* ------------------------------------------------------------------ */
/* limits                                                              */
/* ------------------------------------------------------------------ */

#define PATHLEN         80      /* a DOS path, as 6.22's own field holds */
#define DIRFIELD        44      /* the directory field's width on screen */
#define MAX_FILES       160     /* lines in SETUP.INF's [files]          */
#define MAX_DISKS       9       /* Setup disks                           */
#define MAX_COUNTRIES   64
#define MAX_KEYBOARDS   48
#define MAX_PAGES       4       /* code pages a country or layout names  */
#define MAX_LINES       200     /* lines of a CONFIG.SYS or AUTOEXEC.BAT */
#define LINELEN         160     /* and the longest of them               */
#define COPYBUF         16384u

/* ------------------------------------------------------------------ */
/* keys: ASCII below 100h, 100h + scan code for the rest               */
/* ------------------------------------------------------------------ */

#define K_ENTER         0x0D
#define K_ESC           0x1B
#define K_BKSP          0x08
#define K_TAB           0x09
#define K_EXT( scan )   (0x100 | (scan))
#define K_F1            K_EXT( 0x3B )
#define K_F3            K_EXT( 0x3D )
#define K_F5            K_EXT( 0x3F )
#define K_F7            K_EXT( 0x41 )
#define K_UP            K_EXT( 0x48 )
#define K_DOWN          K_EXT( 0x50 )
#define K_LEFT          K_EXT( 0x4B )
#define K_RIGHT         K_EXT( 0x4D )
#define K_HOME          K_EXT( 0x47 )
#define K_END           K_EXT( 0x4F )
#define K_PGUP          K_EXT( 0x49 )
#define K_PGDN          K_EXT( 0x51 )
#define K_DEL           K_EXT( 0x53 )
#define K_INS           K_EXT( 0x52 )

/* ------------------------------------------------------------------ */
/* SETUP.INF                                                           */
/* ------------------------------------------------------------------ */

/* where an installed file goes */
#define WH_ROOT         0       /* the root of the target drive          */
#define WH_DOS          1       /* the DOS directory                     */
#define WH_SETUP        2       /* nowhere: Setup's own (the boot code)  */

/* file flags */
#define FF_SYSTEM       0x01    /* read-only, hidden and system          */
#define FF_PACKED       0x02    /* SZDD-compressed on the Setup disk     */
#define FF_FLOPPY       0x04    /* part of the system a floppy gets (F7) */
#define FF_UNINST       0x08    /* goes on the Uninstall disk too        */
#define FF_ROOTTOO      0x10    /* a DOS file with a copy in the root:   */
                                /* CMD.EXE, for a bypassed start         */
#define FF_WIN          0x20    /* part of the Windows support (W)       */
#define FF_NET          0x40    /* part of Networking (L); with FF_WIN,  */
                                /* only when both are installed          */
#define FF_MISSED       0x80    /* not SETUP.INF's: the user skipped the */
                                /* file at its error box (copy_all,      */
                                /* floppy_install)                       */

typedef struct {
    uint8_t  disk;              /* 1..                                   */
    uint8_t  where;             /* WH_*                                  */
    uint8_t  flags;             /* FF_*                                  */
    char     src[13];           /* the name on the Setup disk            */
    char     dst[13];           /* the name it is installed under        */
    uint32_t size;              /* its size once expanded                */
} INFFILE;

typedef struct {
    char     code[4];           /* "001"                                 */
    char     name[24];
    uint16_t page[MAX_PAGES];   /* the first is what COUNTRY=code gets   */
    uint8_t  npages;
    uint8_t  date_order;        /* 0 = M D Y, 1 = D M Y, 2 = Y M D       */
    char     date_sep, time_sep;
    uint8_t  clock24;
} COUNTRYDEF;

typedef struct {
    char     code[3];           /* "GR"                                  */
    char     name[28];
    uint16_t id;                /* /ID: when the code has more than one  */
    uint16_t page[MAX_PAGES];
    uint8_t  npages;
} KEYBDEF;

typedef struct {
    char product[16];           /* "PM-DOS"                              */
    char version[8];            /* "0.65"                                */
    char dosdir[PATHLEN];       /* the default, "C:\DOS"                 */
    char label[12];             /* the volume label of a new C:          */
    int  ndisks;
    char disktag[MAX_DISKS + 1][13];    /* a file only that disk carries */
    char diskname[MAX_DISKS + 1][40];   /* what to ask the user for      */
    int  nfiles;
    INFFILE *file;
    int  ncountries;
    COUNTRYDEF *country;
    int  nkeyboards;
    KEYBDEF *keyboard;
    /* sections taken whole: lines of text */
    char **config;      int nconfig;    /* CONFIG.SYS of a new system    */
    char **autoexec;    int nautoexec;  /* AUTOEXEC.BAT of a new system  */
    char **cfgadd;      int ncfgadd;    /* lines an upgrade adds         */
    char **cfgdrop;     int ncfgdrop;   /* programs an upgrade REMs out: */
    char **autodrop;    int nautodrop;  /* CONFIG.SYS and AUTOEXEC.BAT   */
    char **bootcfg;     int nbootcfg;   /* the F7 floppy's CONFIG.SYS    */
    char **netcfg;      int nnetcfg;    /* CONFIG.SYS lines Networking   */
                                        /* adds                          */
} INF;

extern INF inf;

int  inf_load( const char *path );      /* 0 = read; else a TX_ message */
const COUNTRYDEF *inf_country( const char *code );
const KEYBDEF    *inf_keyboard( const char *code, uint16_t id );
INFFILE          *inf_file( const char *dst );

/* ------------------------------------------------------------------ */
/* what Setup found and what it is going to do                         */
/* ------------------------------------------------------------------ */

/* how drive C: looks (disk_examine) */
#define TG_NODISK       0       /* no hard disk at all                   */
#define TG_EMPTY        1       /* a disk with no partition table        */
#define TG_FREE         2       /* partitions, none for DOS, room for one */
#define TG_FULL         3       /* partitions, none for DOS, no room     */
#define TG_RAW          4       /* a DOS partition, not formatted        */
#define TG_BLANK        5       /* formatted, nothing installed          */
#define TG_MSDOS        6       /* another DOS: an upgrade               */
#define TG_PMDOS        7       /* PM-DOS already: a reinstall           */
#define TG_WIN9X        8       /* Windows 95/98's DOS: refused          */
#define TG_FOREIGN      10      /* C: is a network drive, a CD...        */

/* disk compression found on a drive (tgt.packed) */
#define PK_NONE         0
#define PK_DBLSPACE     1       /* DoubleSpace (MS-DOS 6.0 and 6.2)      */
#define PK_DRVSPACE     2       /* DriveSpace (MS-DOS 6.22)              */
#define PK_STACKER      3       /* Stacker, and PC DOS 6.3 and 7's       */
#define PK_SUPERSTOR    4       /* SuperStor (DR DOS 6, PC DOS 6.1)      */
#define PK_OTHER        5       /* a driver or a volume file Setup does  */
                                /* not know by name                      */

typedef struct {
    /* the disk */
    int      bios;                 /* its BIOS number, 80h or 81h        */
    int      state;                /* TG_*                               */
    uint32_t disk_secs;            /* its size                           */
    uint32_t chs_secs;             /* as far as the BIOS's CHS reaches   */
    uint32_t part_end;             /* where partitions may end (part_limit) */
    uint16_t spt, heads;           /* its geometry                       */
    uint32_t gap_lba, gap_secs;    /* the free area Setup would use      */
    int      slot;                 /* the partition slot for it, 0..3    */
    /* the volume */
    int      drive;                /* its letter NOW, 0 = A: (-1 = none) */
    char     final;                /* its letter when PM-DOS starts: 'C' */
    uint32_t part_lba, part_secs;  /* where the partition is             */
    int      part_type;            /* its type byte                      */
    uint32_t free_kb;              /* free space, in KB                */
    uint16_t reserved;             /* reserved sectors in its BPB        */
    int      fat;                  /* 12, 16, 32                         */
    /* the system on it */
    char     sysname[24];          /* "MS-DOS 6.22", for the screens     */
    char     sysfile[2][13];       /* IO.SYS / MSDOS.SYS, or IBM's names */
    char     olddir[PATHLEN];      /* where its commands are, as PM-DOS  */
                                   /* names it; TG_PMDOS: "C:\" = the root */
    int      cmd_found;            /* TG_PMDOS: olddir is where its      */
                                   /* CMD.EXE is (cfg_read_current)      */
    uint16_t pmver;                /* TG_PMDOS: major*256+minor, 0 = before 0.70 */
    /* disk compression, on this drive or another (disk_examine) */
    int      packed;               /* PK_*                               */
    int      packed_drive;         /* where it was found, 0 = A:         */
} TARGET;

extern TARGET tgt;

typedef struct {
    int  year, month, day, hour, minute;
    const COUNTRYDEF *country;
    const KEYBDEF    *keyboard;
    char dosdir[PATHLEN];       /* as it will be: "C:\DOS"               */
    int  floppy;                /* F7: a system on a diskette            */
    int  floppy_drive;          /* 0 = A:                                */
    int  no_uninstall;          /* /G                                    */
    int  upgrade;               /* tgt.state is TG_MSDOS or TG_PMDOS     */
    int  new_dir;               /* TG_PMDOS with no CMD.EXE found: dosdir */
                                /* is made, and CONFIG.SYS and           */
                                /* AUTOEXEC.BAT get to name it           */
    int  nls_changed;           /* the country or keyboard was changed   */
    int  want_net;              /* Networking is installed               */
    int  want_win;              /* the Windows support is installed      */
    int  win_change;            /* ...and Windows' settings are changed  */
    int  win_only;              /* /W: the Windows support alone         */
} CHOICES;

extern CHOICES opt;

/* where the Setup files are, "A:\" or "D:\PMDOS\" (with the '\') */
extern char srcdir[PATHLEN];
extern int  src_drive;          /* its letter, 0 = A:                    */
extern int  src_removable;      /* a diskette: ask for the other disks   */

/* ------------------------------------------------------------------ */
/* the screen (SCR.C)                                                  */
/* ------------------------------------------------------------------ */

/* MS-DOS 6.22 Setup's colours */
#define A_DESK          0x17    /* light grey on blue                    */
#define A_BAR           0x70    /* black on light grey: the status line, */
                                /* the highlight, the warning boxes      */
#define A_NOTE          0x30    /* black on cyan: notices and prompts    */
#define A_HELPHEAD      0x71    /* blue on grey: "Setup Help"            */
#define A_GAUGE         0x0E    /* yellow on black: the gauge's blocks   */

#define SCR_ROWS        25
#define SCR_COLS        80
#define STATUS_ROW      24
#define STATUS_SPLIT    57      /* the bar dividing the status line      */

void scr_open( void );
void scr_close( void );
void scr_flush( void );
void scr_put( int row, int col, int attr, const char *text );
void scr_putn( int row, int col, int attr, const char *text, int len );
void scr_fill( int row, int col, int rows, int cols, int attr, int ch );
void scr_attr( int row, int col, int cols, int attr );
void scr_cursor( int row, int col );    /* an underline there            */
void scr_nocursor( void );
void scr_save( uint16_t *cells );       /* SCR_ROWS * SCR_COLS of them   */
void scr_restore( const uint16_t *cells );

/* the parts every screen is made of */
void scr_desk( const char *title );     /* blue, the title, the rule     */
void scr_status( const char *keys, const char *right );
int  scr_text( int row, int col, int width, int attr, const char *para );
int  scr_para( int row, const char *para );     /* body text at col 10   */
int  scr_bullet( int row, const char *para );
int  scr_note( int row, const char *label, const char *para );
void scr_box( int top, int left, int bottom, int right, int attr,
              const char *title );
void scr_gauge( uint32_t done, uint32_t total );

/* keys */
int  key_get( void );                   /* waits                         */
void test_dump( void );                 /* the screen into the test log  */

const char *status_now( void );         /* the status line's keys        */

/* boxes laid out as 6.22 laid them (UI.C) */
#define DLG_LINES       22
typedef struct {
    const char *line[DLG_LINES];        /* [0] is the title              */
    int  n, width, used;
    char buf[1400];
} DLG;
void dlg_start( DLG *dlg, const char *title, int width );
void dlg_blank( DLG *dlg );
void dlg_center( DLG *dlg, const char *text );
void dlg_para( DLG *dlg, const char *text );
void dlg_bullet( DLG *dlg, const char *text );
void dlg_draw( DLG *dlg, int attr );
int  dlg_run( DLG *dlg, int attr, const char *status, const int *keys, int f3 );

/* the in-page list */
#define LS_NOESC        0x01            /* ESC does nothing here         */
typedef struct {
    int  top, rows;                     /* the box's top line, the window */
    const char **items;                 /* "" = a gap the bar steps over */
    int  count, sel, first;             /* first = -1: place it for me   */
    int  flags;
    const char *help_head, *help_text;
    int  (*other)( int key );           /* nonzero = this key ends it too */
} LIST;
int  ui_list( LIST *list );             /* the item, -1 = ESC, -2-key    */

typedef struct {
    int  row, col, width;
    char *buf;
    int  max, fixed, pos;
    const char *accept;                 /* the characters it takes, NULL = all */
} FIELD;
int  ui_field( FIELD *fld );            /* -> the key that ended it      */

int  ui_notice( const char *title, const char *text, int attr,
                const char *keys );    /* waits for ENTER               */
void ui_notice_wide( const char *text );        /* the same, 56 wide, for */
                                        /* a note of what to do next     */
void note_add( char *text, int max, const char *para ); /* "\n\n" para   */
int  ui_exit_box( void );               /* F3                            */
void ui_help( const char *heading, const char *text );
int  scr_page( int row, int attr, const char *text );
void ui_working( const char *what );    /* "Setup is ..." in a box       */
void leave( int code );                 /* the screen put back, then out */

/* ------------------------------------------------------------------ */
/* the parts of the work                                               */
/* ------------------------------------------------------------------ */

/* DISK.C */
int  disk_load_code( void );            /* the boot code, from the source */
void disk_examine( void );              /* fills tgt                     */
int  disk_marked( void );               /* Setup made this partition     */
int  disk_partition( void );            /* 0 = the table is written      */
int  disk_format( void (*progress)( uint32_t done, uint32_t total ) );
int  disk_bootable( void );             /* the boot sector + stage 2     */
int  disk_activate( int made );
int  disk_space_ok( uint32_t need );
extern uint8_t *code_floppy;

/* a file held in memory, in COPYBUF pieces (COPY.C) */
#define HELD_PIECES     48
typedef struct {
    uint8_t *piece[HELD_PIECES];
    uint16_t len[HELD_PIECES];
    int      n;
    uint16_t date, time;
} HELD;
int  held_read( HELD *held, const char *path );
int  held_copy( HELD *held, const INFFILE *file );
int  held_write( HELD *held, const char *path, uint16_t attr );
void held_free( HELD *held );
void gauge_start( uint32_t total );
void gauge_finish( void );

/* COPY.C */
int      copy_all( void );              /* -> the files not copied, 0 = all */
int      copy_one( const INFFILE *file, const char *dest, int quiet );
int      source_find( void );           /* 0 = SETUP.INF was found       */
void     source_better( void );         /* a source with every disk      */
int      disk_wanted( int disk );       /* 0 = the disk is in the drive  */
uint32_t copy_total( int floppy );
void     copy_dest( const INFFILE *file, char *dest, int max );
int      copy_rootdest( const INFFILE *file, char *dest, int max ); /* 1 = has one */
int      dosdir_is_root( void );        /* 1 = opt.dosdir is "C:\"        */
int      copy_retry_box( const char *fmt, const char *name, const char *esc );
                                        /* 1 = retry, 0 = skip; esc = what */
                                        /* ESC does, NULL = not offered   */
int      file_needed( const INFFILE *file );    /* PM-DOS can't start    */
                                        /* without it: never skipped     */
void     copy_missed_text( char *text, int max );       /* the FF_MISSED  */
                                        /* files, for a note             */
void     source_again( void );          /* a diskette source read afresh */
void     disk_forget( void );
int      file_wanted( const INFFILE *file );    /* the choices install it */
int      file_copy( const char *from, const char *to ); /* 0 = copied     */
uint16_t attr_off( const char *path );  /* read-only, hidden, system off;
                                           -> what it had, 0 = no file   */

/* BBOARD.C - what Setup shows above the gauge for each disk, from
   SETUP.MSG (the file's format is at the top of BBOARD.C) */
void billboard_load( void );            /* SETUP.MSG, if the source has one */
int  billboard_draw( int disk );        /* 0 = drawn; 1 = the disk has none */

/* CFG.C.  One file at a time, so that the one that fails can be tried
   again (cfg_retry): "which" is CF_CONFIG or CF_AUTOEXEC, and each
   answers 0 when the file is written whole */
#define CF_CONFIG       0x01            /* CONFIG.SYS                    */
#define CF_AUTOEXEC     0x02            /* AUTOEXEC.BAT                  */
#define CF_NET          0x04            /* Networking's lines in CONFIG.SYS */
/* what cfg_upgrade changes ("parts") */
#define UP_NLS          0x01            /* the country, keyboard and code page lines */
#define UP_DIR          0x02            /* SHELL=, the PATH, PM-DOS's drivers: its directory */
#define UP_DOS          0x04            /* the rest of an upgrade over another DOS */
#define UP_FULL         (UP_NLS | UP_DIR | UP_DOS)
int  cfg_write_new( int which );
int  cfg_upgrade( int parts, int which );
int  cfg_floppy( int drive, int which );
int  cfg_retry( int (*write)( int which ), int which, const char *path );
                                        /* write offered again while it
                                           fails: 0 = written, 1 = skipped */
void cfg_save_to( const char *dir );    /* the calls above write NAME.NEW
                                           in "dir" instead, NULL = the
                                           root again (MAIN.C cfg_save_new) */
void cfg_net_text( char *text, int max );       /* "DEVICE=..., ... and   */
                                        /* DEVICE=...": [config.net]'s   */
void cfg_names( char *names, int max, int bad, int letter );
                                        /* "C:\CONFIG.SYS and C:\AUTOEXEC.BAT" */
void cfg_read_current( void );          /* country, keyboard and DOS dir
                                           of the system being upgraded;
                                           a PM-DOS's: where its CMD.EXE
                                           is (tgt.cmd_found)            */
int  cfg_has_device( const char *name );        /* CONFIG.SYS loads it */
int  cfg_loads( const char *const *names, int count ); /* which, or -1   */
int  cfg_net( void );                   /* [config.net]'s lines, if no   */
                                        /* TCPIP.SYS is loaded: 0 = done */

/* A text file as its lines, each as long as it is (CFG.C).  WINCFG.C
   edits Windows' .INI files with the same calls. */
typedef struct {
    char **line;
    int  n, cap;
} LINES;
void lines_init( LINES *lines, int cap );
void lines_free( LINES *lines );
void lines_insert( LINES *lines, int at, const char *text );
void lines_add( LINES *lines, const char *text );
void lines_set( LINES *lines, int at, const char *text );
void lines_delete( LINES *lines, int at );
void lines_rem( LINES *lines, int at ); /* "REM " in front               */
int  lines_read( LINES *lines, const char *path );  /* 0 = read; absent = none */
int  lines_write( LINES *lines, const char *path ); /* 0 = written whole */
int  lines_settle( const char *path );  /* a NAME.$$$ that lines_write
                                           could not rename: 1 = it is
                                           "path" now                    */
const char *bat_command( const char *line );    /* past @ and LOADHIGH  */
const char *bat_args( const char *cmd );        /* past the command word */
void program_of( const char *cmd, char *name, int max, int keep_ext );

/* WINCFG.C - Windows 3.1 and Windows for Workgroups 3.11 on the drive,
   and what the Windows support changes in their settings */
#define WC_MAX          12              /* changes win_plan can list      */
typedef struct {
    int  found;                 /* Windows is on the drive               */
    char dir[PATHLEN];          /* its directory, as PM-DOS names it     */
    char now[PATHLEN];          /* ...and as it is reached now           */
    int  wfw_net;               /* Windows for Workgroups' own network,  */
                                /* with a card                           */
    int  tcpip32;               /* Microsoft TCP/IP-32 is set up         */
    int  nchange;
    const char *change[WC_MAX]; /* what win_apply would do: TEXT.C lines */
    char backup[4][PATHLEN];    /* the copies win_apply kept             */
    int  nbackup;
} WININFO;
extern WININFO win;
int  win_find( void );                  /* fills win; 1 = Windows found  */
void win_plan( void );                  /* win.change: what would change */
int  win_apply( void );                 /* 0 = done                      */
void win_undo_lines( char *dat, uint16_t size ); /* for UNINSTAL.DAT     */

/* UNDO.C */
int  undo_prepare( void );              /* OLD_DOS.n and what is in it   */
void undo_save( const char *path );     /* move an old file out of the way */
int  undo_keep( const char *path );     /* a copy of a file Setup changes,
                                           for Uninstall to put back     */
void undo_finish( void );
const char *undo_dir( void );          /* OLD_DOS.n as PM-DOS sees it   */
int  undo_disk( void );                 /* the Uninstall disk            */
void label_page( const char *intro, const char *name, const char *note,
                 const char *help_head, const char *help_text );
int  uninstall_main( void );

/* FLOPPY.C */
int  floppy_format( int drive, const char *label,
                    void (*progress)( uint32_t done, uint32_t total ) );
int  floppy_has_tag( int drive, const char *tag );
int  floppy_install( void );            /* 0 = the startup disk is whole */
int  floppy_is_startup( int drive );
int  startup_again( void );
void floppy_target( int drive );
int  floppy_drive( void );

/* MAIN.C */
#define MADE_DIRS       8               /* levels of the DOS directory made */
extern char made_dirs[MADE_DIRS][PATHLEN];
extern int  nmade_dirs;
void setup_main( void );
void fatal( const char *text );         /* a box, then out               */
const char *setup_title( void );
extern int test_mode;

/* RT.C - the runtime both halves carry */
void     mem_set( void *dst, int val, uint16_t len );
void     mem_cpy( void *dst, const void *src, uint16_t len );
int      mem_cmp( const void *lhs, const void *rhs, uint16_t len );
int      str_len( const char *str );
void     str_cpyn( char *dst, const char *src, int max );
void     str_catn( char *dst, const char *src, int max );
int      str_icmp( const char *lhs, const char *rhs );
int      str_nicmp( const char *lhs, const char *rhs, int len );
int      ch_upper( int ch );
char    *str_chr( const char *str, int ch );
char    *str_rchr( const char *str, int ch );
char    *str_dup( const char *str );
void     str_upper( char *str );
char    *skip_blanks( const char *str );
void     path_join( char *dst, const char *dir, const char *name, int max );
void     path_name( char *dst, const char *path, int max ); /* the last part */
int      path_valid( const char *path );
void    *xalloc( uint32_t size );       /* never NULL: exits instead     */
void     xfree( void *ptr );
int   __cdecl sfmt( char *buf, int max, const char *fmt, ... );
uint32_t parse_u32( const char *str, const char **end );

#endif
