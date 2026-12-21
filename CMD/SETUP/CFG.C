/*
 * CFG.C - CONFIG.SYS and AUTOEXEC.BAT.
 *
 * A NEW SYSTEM gets SETUP.INF's [config] and [autoexec] with %DOSDIR%
 * filled in.  A line that is %COUNTRY% or %KEYB% by itself becomes the
 * COUNTRY= line or the KEYB line for what was chosen, or goes, for the
 * United States.  %DISPLAY% and %CODEPAGE% become the DISPLAY.SYS line
 * and the two MODE CON CODEPAGE lines that put the country's code page
 * on the screen, as 6.22's Setup wrote them, when that page is not the
 * card's own (437); otherwise they go too.  A CONFIG.SYS or AUTOEXEC.BAT
 * already there is kept as CONFIG.OLD / AUTOEXEC.OLD, as 6.22 kept them.
 *
 * AN UPGRADE keeps the user's own files and changes only what PM-DOS
 * needs (the copies as they were are in OLD_DOS, see UNDO.C):
 *   - a line loading a program SETUP.INF names in [config.remove] or
 *     [autoexec.remove] becomes "REM " and the line - PM-DOS does the
 *     work of HIMEM, EMM386, SMARTDRV, SHARE, MSCDEX and the rest itself;
 *   - SHELL= becomes PM-DOS's interpreter, which is what tells the
 *     kernel where the rest of the system is;
 *   - the COUNTRY= and KEYB lines become what was chosen, and so do the
 *     DISPLAY.SYS and MODE CON CODEPAGE lines, which follow the country:
 *     the old ones become REM lines, and new ones are written when the
 *     country's code page needs them;
 *   - SET COMSPEC= becomes a REM line too (the kernel sets it);
 *   - PATH gets the DOS directory if it lacks it;
 *   - the lines of [config.add] are added if missing;
 *   - a DEVICE= line for SETVER.EXE is added if none loads it.  PM-DOS
 *     reports its own version, 0.x, and SETVER's table tells the DOS
 *     programs 6.22 (its "*" entry) - without it they refuse to run;
 *   - and one for X87EMU.SYS, the coprocessor emulator for a 386 or a
 *     486SX.  It stays loaded only on a machine that has no coprocessor,
 *     and says nothing on one that has.
 * New lines go at the top of CONFIG.SYS, before any [menu] block, where
 * every configuration reads them.
 *
 * A REINSTALL of PM-DOS writes its files where the installed CMD.EXE is
 * (cfg_read_current), the root of a disk MKDISK made among them.  It
 * changes only the COUNTRY= and KEYB lines and the code page lines that
 * follow the country, and only when the country or the keyboard layout
 * was changed on the settings screen - and, when no CMD.EXE was found and
 * Setup made the directory (MAIN.C), the SHELL= line, the PATH and the
 * DEVICE= lines of PM-DOS's own drivers, so that they name the new
 * directory as a new install's do.
 *
 * NETWORKING, when it is installed on a new system or over another DOS,
 * adds [config.net]'s lines - the NE2000 driver, TCPIP.SYS and SMBFS.SYS
 * - unless CONFIG.SYS loads TCPIP.SYS already (cfg_net).
 */
#include "setup.h"
#include "text.h"

/* A file's lines (LINES, SETUP.H), each as long as it is: a CONFIG.SYS
   line Setup does not change goes back exactly as it came, however long,
   and however many lines there are.  (They were fixed buffers of LINELEN
   until a review found that a long line came back cut short.)  WINCFG.C
   edits Windows' .INI files with them too. */
void lines_init( LINES *lines, int cap )
{
    lines->n = 0;
    lines->cap = cap < 16 ? 16 : cap;
    lines->line = (char **)xalloc( sizeof( char * ) * (uint32_t)lines->cap );
}

void lines_free( LINES *lines )
{
    int i;

    for ( i = 0; i < lines->n; i++ ) {
        xfree( lines->line[i] );
    }
    xfree( lines->line );
    lines->line = NULL;
    lines->n = lines->cap = 0;
}

static void lines_room( LINES *lines )
{
    char **more;
    int i;

    if ( lines->n < lines->cap ) {
        return;
    }
    more = (char **)xalloc( sizeof( char * ) * (uint32_t)lines->cap * 2 );
    for ( i = 0; i < lines->n; i++ ) {
        more[i] = lines->line[i];
    }
    xfree( lines->line );
    lines->line = more;
    lines->cap *= 2;
}

void lines_insert( LINES *lines, int at, const char *text )
{
    int i;

    lines_room( lines );
    for ( i = lines->n; i > at; i-- ) {
        lines->line[i] = lines->line[i - 1];
    }
    lines->line[at] = str_dup( text );
    lines->n++;
}

void lines_add( LINES *lines, const char *text )
{
    lines_insert( lines, lines->n, text );
}

/* a line replaced by another, which may be longer */
void lines_set( LINES *lines, int at, const char *text )
{
    xfree( lines->line[at] );
    lines->line[at] = str_dup( text );
}

/* a line taken out, the ones after it moved up */
void lines_delete( LINES *lines, int at )
{
    int i;

    if ( at < 0 || at >= lines->n ) {
        return;
    }
    xfree( lines->line[at] );
    for ( i = at; i < lines->n - 1; i++ ) {
        lines->line[i] = lines->line[i + 1];
    }
    lines->n--;
}

/* a file's lines; 0 = read (an absent file is no lines, and read).
   Either way "lines" is set up and the caller frees it */
int lines_read( LINES *lines, const char *path )
{
    uint16_t handle, done;
    unsigned int i, count = 1;
    uint32_t size;
    char *text, *line, *end;

    lines_init( lines, 16 );
    if ( plat_open( path, 0, &handle ) ) {
        return 0;
    }
    if ( plat_size( handle, &size ) || size > 30000u ) {
        plat_close( handle );
        return 1;
    }
    text = (char *)xalloc( size + 1 );
    if ( plat_read( handle, text, (uint16_t)size, &done ) ) {
        plat_close( handle );
        xfree( text );
        return 1;
    }
    plat_close( handle );
    text[done] = 0;
    for ( i = 0; i < done; i++ ) {
        if ( text[i] == '\n' ) {
            count++;
        }
    }
    lines_free( lines );
    lines_init( lines, count + 16 );    /* and room for what is added */
    for ( line = text; *line && *line != 0x1A; line = end ) {
        end = line;
        while ( *end && *end != '\n' && *end != 0x1A ) {
            end++;
        }
        if ( *end == '\n' ) {
            *end++ = 0;
        } else {
            *end = 0;
        }
        if ( str_len( line ) && line[str_len( line ) - 1] == '\r' ) {
            line[str_len( line ) - 1] = 0;
        }
        lines_add( lines, line );
    }
    xfree( text );
    return 0;
}

/* "path" with the extension .$$$, in the same directory: where a file
   Setup rewrites is written first.  1 = there is no such name */
static int temp_path( char *temp, const char *path, int max )
{
    char *dot, *slash;

    str_cpyn( temp, path, max );
    dot = str_rchr( temp, '.' );
    slash = str_rchr( temp, '\\' );
    if ( dot == NULL || (slash && dot < slash) ) {
        dot = temp + str_len( temp );
    }
    if ( (int)(dot - temp) + 5 > max ) {
        return 1;
    }
    *dot = 0;
    str_catn( temp, ".$$$", max );
    return !str_icmp( temp, path );
}

/* The lines as the file "path".  They go into a new file beside it
   (NAME.$$$), which takes the old file's place only once every line is
   written: a full disk or a write error leaves the old file as it was.
   A read-only, hidden or system file keeps those attributes.  0 = the
   file is written whole */
int lines_write( LINES *lines, const char *path )
{
    char temp[PATHLEN];
    uint16_t handle, done, attr;
    int i, rc = 0;

    if ( temp_path( temp, path, sizeof( temp ) ) ) {
        return 1;
    }
    attr_off( temp );                   /* one a stopped Setup left */
    plat_delete( temp );
    if ( plat_create( temp, &handle ) ) {
        return 1;
    }
    for ( i = 0; i < lines->n && rc == 0; i++ ) {
        int len = str_len( lines->line[i] );
        if ( plat_write( handle, lines->line[i], (uint16_t)len, &done ) || done != (uint16_t)len ||
             plat_write( handle, "\r\n", 2, &done ) || done != 2 ) {
            rc = 1;
        }
    }
    if ( plat_close( handle ) ) {
        rc = 1;
    }
    if ( rc == 0 ) {
        /* the old file goes only now: 56h does not write over a file */
        attr = attr_off( path ) & (FA_RDONLY | FA_HIDDEN | FA_SYSTEM | FA_ARCH);
        rc = plat_delete( path );
        if ( rc == E_NOFILE ) {
            rc = 0;                     /* a new file */
        }
        if ( rc == 0 ) {
            if ( plat_rename( temp, path ) ) {
                return 1;               /* the new text is left in NAME.$$$ */
            }
            if ( attr & (FA_RDONLY | FA_HIDDEN | FA_SYSTEM) ) {
                plat_set_attr( path, (uint16_t)(attr | FA_ARCH) );
            }
            return 0;
        }
        if ( attr & (FA_RDONLY | FA_HIDDEN | FA_SYSTEM) ) {
            plat_set_attr( path, attr );        /* left as it was */
        }
    }
    plat_delete( temp );
    return 1;
}

/* After a lines_write that failed: when the old file had gone and
   NAME.$$$, written whole, could not take its name, the rename is
   tried again.  Only a retry after such a failure calls this - a
   NAME.$$$ found at any other time is one a stopped Setup left part
   written, and lines_write clears it.  1 = "path" is there now */
int lines_settle( const char *path )
{
    char temp[PATHLEN];
    uint16_t attr;

    if ( temp_path( temp, path, sizeof( temp ) ) || plat_get_attr( path, &attr ) == 0 ||
         plat_get_attr( temp, &attr ) ) {
        return 0;
    }
    return plat_rename( temp, path ) == 0;
}

/* One of the files Setup writes, offered again while it fails: "write"
   is one try at it (0 = written), and the box is the one a file that
   could not be copied gets - ENTER tries again, ESC skips the file.
   "path" is the file's name in the box.  Each try reads the file as it
   is, which lines_write leaves whole when it fails; lines_settle first
   finishes a rename the try before could not.  At ESC too: a new file
   that only lacks its name is better in its place than no file at all.
   -> 0 = written, 1 = the user skipped it */
int cfg_retry( int (*write)( int which ), int which, const char *path )
{
    while ( write( which ) ) {
        if ( !copy_retry_box( tx_cperr_write, path, tx_cperr_skip ) ) {
            return lines_settle( path ) ? 0 : 1;
        }
        if ( lines_settle( path ) ) {
            return 0;
        }
    }
    return 0;
}

/* "C:\CONFIG.SYS", "C:\AUTOEXEC.BAT", or both joined by " and ": the
   files of "bad" (CF_ bits; CF_NET is CONFIG.SYS too) on the drive of
   "letter", for a note */
void cfg_names( char *names, int max, int bad, int letter )
{
    char one[20];

    names[0] = 0;
    if ( bad & (CF_CONFIG | CF_NET) ) {
        sfmt( names, max, "%c:\\CONFIG.SYS", letter );
    }
    if ( bad & CF_AUTOEXEC ) {
        sfmt( one, sizeof( one ), "%c:\\AUTOEXEC.BAT", letter );
        if ( names[0] ) {
            str_catn( names, tx_and, max );
        }
        str_catn( names, one, max );
    }
}

/* "C:\CONFIG.SYS" on the drive as it is now */
static void root_path( char *path, const char *name )
{
    sfmt( path, PATHLEN, "%c:\\%s", 'A' + tgt.drive, name );
}

/* SAVING WHAT COULD NOT BE WRITTEN.  When the user goes on without drive
   C:'s CONFIG.SYS or AUTOEXEC.BAT, Setup writes the same lines again into
   the PM-DOS directory as CONFIG.NEW or AUTOEXEC.NEW (MAIN.C cfg_save_new),
   for the user to copy into place.  While save_dir is set, the functions
   below still read the files in the root as they are, and write NAME.NEW
   there instead; Networking's lines go into the CONFIG.NEW just saved, if
   there is one.  Empty = the root, as always. */
static char save_dir[PATHLEN];

void cfg_save_to( const char *dir )
{
    str_cpyn( save_dir, dir ? dir : "", sizeof( save_dir ) );
}

/* where Setup writes "name" (CONFIG.SYS, AUTOEXEC.BAT): the root, or
   NAME.NEW in save_dir */
static void out_path( char *path, const char *name )
{
    char base[16], *dot;

    if ( !save_dir[0] ) {
        root_path( path, name );
        return;
    }
    str_cpyn( base, name, sizeof( base ) );
    dot = str_chr( base, '.' );
    if ( dot ) {
        *dot = 0;
    }
    str_catn( base, ".NEW", sizeof( base ) );
    path_join( path, save_dir, base, PATHLEN );
}

/* ------------------------------------------------------------------ */
/* the pieces of a line                                                */
/* ------------------------------------------------------------------ */

/* CONFIG.SYS: the keyword, upper case ("DEVICEHIGH") */
static void cfg_keyword( const char *line, char *word, int max )
{
    int len = 0;

    line = skip_blanks( line );
    while ( *line && *line != '=' && *line != ' ' && *line != '\t' && len < max - 1 ) {
        word[len++] = (char)ch_upper( (uint8_t)*line++ );
    }
    word[len] = 0;
}

/* the program a DEVICE=, INSTALL= or batch line runs: its base name,
   upper case, without the path ("HIMEM.SYS", or "SMARTDRV" in a batch) */
void program_of( const char *cmd, char *name, int max, int keep_ext )
{
    char word[PATHLEN];
    int len = 0;
    char *slash, *dot;

    cmd = skip_blanks( cmd );
    while ( *cmd && *cmd != ' ' && *cmd != '\t' && *cmd != '/' && len < (int)sizeof( word ) - 1 ) {
        word[len++] = *cmd++;
    }
    word[len] = 0;
    str_upper( word );
    slash = str_rchr( word, '\\' );
    if ( slash == NULL ) {
        slash = str_rchr( word, ':' );
    }
    str_cpyn( name, slash ? slash + 1 : word, max );
    if ( !keep_ext ) {
        dot = str_chr( name, '.' );
        if ( dot ) {
            *dot = 0;
        }
    }
}

/* what follows the keyword and its '=' - and past DEVICEHIGH's own
   switches (/L:... /S, SIZE=n) to the file name */
static const char *cfg_value( const char *line )
{
    const char *eq;

    eq = str_chr( line, '=' );
    if ( eq == NULL ) {
        return "";
    }
    eq = skip_blanks( eq + 1 );
    for ( ;; ) {
        if ( *eq == '/' ) {             /* DEVICEHIGH /L:1,12345 = ... */
            while ( *eq && *eq != ' ' && *eq != '=' ) {
                eq++;
            }
            eq = skip_blanks( eq );
            if ( *eq == '=' ) {
                eq = skip_blanks( eq + 1 );
            }
            continue;
        }
        if ( !str_nicmp( eq, "SIZE=", 5 ) ) {
            eq += 5;
            while ( *eq && *eq != ' ' ) {
                eq++;
            }
            eq = skip_blanks( eq );
            continue;
        }
        return eq;
    }
}

/* the command of a batch line, past '@' and LH / LOADHIGH and theirs */
const char *bat_command( const char *line )
{
    line = skip_blanks( line );
    if ( *line == '@' ) {
        line = skip_blanks( line + 1 );
    }
    if ( (!str_nicmp( line, "LH", 2 ) && (line[2] == ' ' || line[2] == '\t')) ||
         (!str_nicmp( line, "LOADHIGH", 8 ) && (line[8] == ' ' || line[8] == '\t')) ) {
        line = skip_blanks( line + (line[2] == ' ' || line[2] == '\t' ? 2 : 8) );
        while ( *line == '/' ) {
            while ( *line && *line != ' ' ) {
                line++;
            }
            line = skip_blanks( line );
        }
    }
    return line;
}

/* what follows a batch command's word ("GR,,C:\DOS\KEYBOARD.SYS" after
   "C:\DOS\KEYB.COM"): the word ends where program_of ends it, at a
   blank, a tab or a '/', however long its path */
const char *bat_args( const char *cmd )
{
    cmd = skip_blanks( cmd );
    while ( *cmd && *cmd != ' ' && *cmd != '\t' && *cmd != '/' ) {
        cmd++;
    }
    return skip_blanks( cmd );
}

static int named_in( char **list, int count, const char *name )
{
    char base[16], entry[16];
    char *dot;
    int i;

    str_cpyn( base, name, sizeof( base ) );
    dot = str_chr( base, '.' );
    for ( i = 0; i < count; i++ ) {
        str_cpyn( entry, list[i], sizeof( entry ) );
        str_upper( entry );
        if ( !str_icmp( entry, base ) ) {
            return 1;
        }
        /* "SMARTDRV" in the list stands for SMARTDRV.EXE as well */
        if ( dot && !str_chr( entry, '.' ) && str_len( entry ) == (int)(dot - base) &&
             !str_nicmp( entry, base, (int)(dot - base) ) ) {
            return 1;
        }
    }
    return 0;
}

void lines_rem( LINES *lines, int at )
{
    int len = str_len( lines->line[at] ) + 5;
    char *line = (char *)xalloc( (uint32_t)len );

    str_cpyn( line, "REM ", len );
    str_catn( line, lines->line[at], len );
    xfree( lines->line[at] );
    lines->line[at] = line;
}

/* "COUNTRY=049" for what was chosen, "" for the United States on its
   first code page */
static void country_line( char *line, int max )
{
    const COUNTRYDEF *ctry = opt.country;

    line[0] = 0;
    if ( ctry && parse_u32( ctry->code, NULL ) != 1 ) {
        sfmt( line, max, "COUNTRY=%s", ctry->code );
    }
}

/* "KEYB GR", with the code page the country uses when the layout has
   more than one, and /ID: when the code has more than one layout */
static void keyb_line( char *line, int max )
{
    const KEYBDEF *kb = opt.keyboard;
    char id[12];

    line[0] = 0;
    if ( kb == NULL || !str_icmp( kb->code, "US" ) ) {
        return;
    }
    id[0] = 0;
    if ( kb->id && inf_keyboard( kb->code, 0 ) != kb ) {
        sfmt( id, sizeof( id ), " /ID:%u", kb->id );
    }
    sfmt( line, max, "KEYB %s%s", kb->code, id );
}

/* The screen fonts: which .CPI file has a code page.  The pages are
   those of MS-DOS 6.22's EGA.CPI, EGA2.CPI and EGA3.CPI, which
   TOOLS\MKCPI.PS1 gives PM-DOS's files too; a page in more than one
   file is named in the first. */
#define CPI_PAGES       6
static const struct {
    const char *file;
    uint16_t   page[CPI_PAGES];
} cpi_file[] = {
    { "EGA.CPI",  { 437, 850, 852, 860, 863, 865 } },
    { "EGA2.CPI", { 850, 852, 857, 861, 869, 737 } },
    { "EGA3.CPI", { 437, 850, 852, 855, 866, 0 } }
};
#define CPI_FILES       ((int)(sizeof( cpi_file ) / sizeof( cpi_file[0] )))

/* The code page the screen needs for the country chosen, and the .CPI
   file with that page; 0 when the card's own characters (437) are the
   country's, or no file has the page */
static uint16_t screen_page( const char **file )
{
    uint16_t page;
    int i, j;

    *file = NULL;
    if ( opt.country == NULL || opt.country->npages == 0 ) {
        return 0;
    }
    page = opt.country->page[0];
    if ( page == 437 ) {
        return 0;
    }
    for ( i = 0; i < CPI_FILES; i++ ) {
        for ( j = 0; j < CPI_PAGES; j++ ) {
            if ( cpi_file[i].page[j] == page ) {
                *file = cpi_file[i].file;
                return page;
            }
        }
    }
    return 0;
}

/* "DEVICE=C:\DOS\SETVER.EXE": "head", then "name" in the PM-DOS
   directory, then "tail".  The directory may be the root, "C:\", on a
   reinstall (cfg_read_current), which takes no second '\' */
static void dos_line( char *line, int max, const char *head, const char *name,
                      const char *tail )
{
    char path[PATHLEN];

    path_join( path, opt.dosdir, name, sizeof( path ) );
    sfmt( line, max, "%s%s%s", head, path, tail );
}

/* "DEVICE=C:\DOS\DISPLAY.SYS CON=(EGA,,1)" when the screen needs a code
   page of its own (screen_page), "" when it does not */
static void display_line( char *line, int max )
{
    const char *file;

    line[0] = 0;
    if ( screen_page( &file ) ) {
        dos_line( line, max, "DEVICE=", "DISPLAY.SYS", " CON=(EGA,,1)" );
    }
}

/* The two AUTOEXEC.BAT lines that load the country's code page into
   DISPLAY.SYS and put it on the screen:
       MODE CON CODEPAGE PREPARE=((866) C:\DOS\EGA3.CPI)
       MODE CON CODEPAGE SELECT=866
   "" both when the screen needs no code page of its own */
static void codepage_lines( char *prepare, char *select, int max )
{
    const char *file;
    char head[40];
    uint16_t page = screen_page( &file );

    prepare[0] = 0;
    select[0] = 0;
    if ( page ) {
        sfmt( head, sizeof( head ), "MODE CON CODEPAGE PREPARE=((%u) ", page );
        dos_line( prepare, max, head, file, ")" );
        sfmt( select, max, "MODE CON CODEPAGE SELECT=%u", page );
    }
}

/* A CONFIG.SYS line ("word" its keyword, "val" what follows the '=')
   that loads DISPLAY.SYS */
static int loads_display( const char *word, const char *val )
{
    char name[16];

    if ( str_icmp( word, "DEVICE" ) && str_icmp( word, "DEVICEHIGH" ) ) {
        return 0;
    }
    program_of( val, name, sizeof( name ), 1 );
    return !str_icmp( name, "DISPLAY.SYS" );
}

/* A MODE command ("cmd" past any @ or LOADHIGH) that prepares, selects
   or refreshes a code page: MODE CON CODEPAGE ..., MODE CON CP ... */
static int mode_codepage( const char *cmd )
{
    char name[16];
    int i;

    program_of( cmd, name, sizeof( name ), 0 );
    if ( str_icmp( name, "MODE" ) ) {
        return 0;
    }
    for ( i = 0; cmd[i]; i++ ) {
        if ( !str_nicmp( cmd + i, "CODEPAGE", 8 ) || !str_nicmp( cmd + i, " CP ", 4 ) ) {
            return 1;
        }
    }
    return 0;
}

static void fill_dosdir( char *out, const char *in, int max )
{
    int len = 0;

    while ( *in && len < max - 1 ) {
        if ( in[0] == '%' && !str_nicmp( in, "%DOSDIR%", 8 ) ) {
            const char *dir = opt.dosdir;
            while ( *dir && len < max - 1 ) {
                out[len++] = *dir++;
            }
            in += 8;
            if ( len && out[len - 1] == '\\' && *in == '\\' ) {
                in++;                   /* the root, "C:\", and its '\' */
            }
        } else {
            out[len++] = *in++;
        }
    }
    out[len] = 0;
}

/* ------------------------------------------------------------------ */
/* what the system being upgraded uses                                 */
/* ------------------------------------------------------------------ */

static int dir_exists( const char *dir )
{
    uint16_t attr;

    return plat_get_attr( dir, &attr ) == 0 && (attr & FA_DIR);
}

static int has_command( const char *dir, const char *name )
{
    char path[PATHLEN];
    uint16_t attr;

    path_join( path, dir, name, sizeof( path ) );
    return plat_get_attr( path, &attr ) == 0;
}

/* A directory Setup can install into: the root ("C:\", a PM-DOS's only),
   or a path_valid one with room for a '\' and an 8.3 name after it */
static int dir_fits( const char *dir )
{
    if ( str_len( dir ) == 3 && dir[1] == ':' && dir[2] == '\\' ) {
        return 1;
    }
    return path_valid( dir ) && str_len( dir ) <= PATHLEN - 1 - 13;
}

/* The directory of the program a SHELL= line loads ("val" is past the
   '='), as PM-DOS names it - "C:\DOS", or "C:\" for the root - when the
   program is CMD.EXE on drive C:; "" for another program or drive.  The
   kernel reads CONFIG.SYS in the root of drive C:, so a name with no
   drive is on drive C:, and one with no directory is in the root. */
static void shell_cmd_dir( const char *val, char *dir, int max )
{
    char word[PATHLEN], *path, *slash;
    int len = 0;

    dir[0] = 0;
    val = skip_blanks( val );
    while ( *val && *val != ' ' && *val != '\t' && *val != '/' &&
            len < (int)sizeof( word ) - 1 ) {
        word[len++] = *val++;
    }
    word[len] = 0;
    str_upper( word );
    path = word;
    if ( word[0] && word[1] == ':' ) {
        if ( word[0] != tgt.final ) {
            return;
        }
        path = word + 2;
    }
    slash = str_rchr( path, '\\' );
    if ( str_icmp( slash ? slash + 1 : path, "CMD.EXE" ) ) {
        return;
    }
    if ( slash == NULL || slash == path ) {
        sfmt( dir, max, "%c:\\", tgt.final );
        return;
    }
    *slash = 0;
    sfmt( dir, max, "%c:%s%s", tgt.final, *path == '\\' ? "" : "\\", path );
}

/* WHERE AN INSTALLED PM-DOS IS.  A reinstall puts its files where the
   CMD.EXE the kernel starts is, found as the kernel finds it (DOS\
   DOSMAIN.ASM, "NOT THERE, OR NOT OURS"): the one CONFIG.SYS's SHELL=
   line names - "shell", from the last SHELL= line, which is the one the
   kernel keeps - else CMD.EXE in the root.  That directory is the
   system's own: the kernel looks there for COUNTRY.SYS, RMCD.SYS and the
   rest (sys_open), the PATH finds the commands there, and the SHELL=
   line, which a reinstall leaves alone, loads the new CMD.EXE from there.
   It is C:\DOS on a disk Setup made and the root on one MKDISK made,
   which has no SHELL= line.  A SHELL= directory counts while it is
   there, even with its CMD.EXE gone: the line still names it, and the
   reinstall puts CMD.EXE back.  The PATH is not asked (MKDISK's names
   C:\TESTS as well), nor is a C:\DOS that no SHELL= line names, which
   may be another DOS's left behind.  Found: olddir is the directory and
   cmd_found is 1.  Not found, or a directory Setup cannot name: neither
   changes, and the rules after this in cfg_read_current pick the
   directory, which MAIN.C then makes (opt.new_dir). */
static void pm_dir( const char *shell )
{
    char here[PATHLEN];

    if ( shell[0] ) {
        str_cpyn( here, shell, sizeof( here ) );
        here[0] = (char)('A' + tgt.drive);
        if ( !here[3] || dir_exists( here ) ) {
            if ( dir_fits( shell ) ) {
                str_cpyn( tgt.olddir, shell, sizeof( tgt.olddir ) );
                tgt.cmd_found = 1;
            }
            return;
        }
    }
    sfmt( here, sizeof( here ), "%c:\\", 'A' + tgt.drive );
    if ( has_command( here, "CMD.EXE" ) ) {
        sfmt( tgt.olddir, sizeof( tgt.olddir ), "%c:\\", tgt.final );
        tgt.cmd_found = 1;
    }
}

/* The country and keyboard the system uses now, and where its commands
   are - the defaults for the settings and the directory screens, and a
   PM-DOS's own directory (pm_dir) */
void cfg_read_current( void )
{
    LINES lines;
    char path[PATHLEN], word[24], dir[PATHLEN], name[16], shell[PATHLEN];
    const char *val;
    char *slash;
    int i;

    tgt.olddir[0] = 0;
    tgt.cmd_found = 0;
    shell[0] = 0;
    root_path( path, "CONFIG.SYS" );
    lines_read( &lines, path );
    for ( i = 0; i < lines.n; i++ ) {
        cfg_keyword( lines.line[i], word, sizeof( word ) );
        val = cfg_value( lines.line[i] );
        if ( !str_icmp( word, "COUNTRY" ) ) {
            const COUNTRYDEF *ctry = inf_country( val );
            if ( ctry ) {
                opt.country = ctry;
            }
        } else if ( !str_icmp( word, "SHELL" ) ) {
            program_of( val, name, sizeof( name ), 1 );
            str_cpyn( dir, skip_blanks( val ), sizeof( dir ) );
            for ( slash = dir; *slash && *slash != ' ' && *slash != '/'; slash++ ) {
            }
            *slash = 0;
            slash = str_rchr( dir, '\\' );
            if ( slash && slash > dir + 2 ) {   /* not the root */
                *slash = 0;
                str_upper( dir );
                str_cpyn( tgt.olddir, dir, sizeof( tgt.olddir ) );
            }
            shell_cmd_dir( val, shell, sizeof( shell ) );
        }
    }
    lines_free( &lines );
    if ( tgt.state == TG_PMDOS ) {
        pm_dir( shell );
    }

    root_path( path, "AUTOEXEC.BAT" );
    lines_read( &lines, path );
    for ( i = 0; i < lines.n; i++ ) {
        const char *cmd = bat_command( lines.line[i] );
        program_of( cmd, name, sizeof( name ), 0 );
        if ( !str_icmp( name, "KEYB" ) ) {
            const KEYBDEF *kb;
            char code[4];
            int n = 0;
            cmd = bat_args( cmd );
            while ( n < 2 && *cmd && *cmd != ',' && *cmd != ' ' ) {
                code[n++] = (char)ch_upper( (uint8_t)*cmd++ );
            }
            code[n] = 0;
            kb = inf_keyboard( code, 0 );
            if ( kb ) {
                opt.keyboard = kb;
            }
        } else if ( !tgt.olddir[0] && (!str_icmp( name, "PATH" ) ||
                    (!str_icmp( name, "SET" ) && !str_nicmp( skip_blanks( cmd + 3 ), "PATH", 4 ))) ) {
            /* the first directory of the PATH with the DOS commands */
            const char *list = str_chr( cmd, '=' );
            list = list ? list + 1 : skip_blanks( cmd + 4 );
            while ( *list && !tgt.olddir[0] ) {
                int len = 0;
                list = skip_blanks( list );
                while ( *list && *list != ';' && len < (int)sizeof( dir ) - 1 ) {
                    dir[len++] = *list++;
                }
                dir[len] = 0;
                if ( *list == ';' ) {
                    list++;
                }
                str_upper( dir );
                if ( len > 3 && dir[len - 1] == '\\' ) {
                    dir[len - 1] = 0;
                }
                if ( dir[0] == tgt.final && dir[1] == ':' && len > 3 ) {
                    char here[PATHLEN];
                    str_cpyn( here, dir, sizeof( here ) );
                    here[0] = (char)('A' + tgt.drive);
                    if ( has_command( here, "FORMAT.COM" ) || has_command( here, "CMD.EXE" ) ) {
                        str_cpyn( tgt.olddir, dir, sizeof( tgt.olddir ) );
                    }
                }
            }
        }
    }
    lines_free( &lines );

    if ( !tgt.olddir[0] ) {
        sfmt( dir, sizeof( dir ), "%c:\\DOS", 'A' + tgt.drive );
        if ( dir_exists( dir ) ) {
            str_cpyn( tgt.olddir, inf.dosdir, sizeof( tgt.olddir ) );
        }
    }
    if ( tgt.olddir[0] ) {
        tgt.olddir[0] = tgt.final;
        if ( !dir_fits( tgt.olddir ) ) {
            tgt.olddir[0] = 0;
        }
    }
}

/* ------------------------------------------------------------------ */
/* a new system                                                        */
/* ------------------------------------------------------------------ */

static int write_template( char **tmpl, int count, const char *name )
{
    LINES lines;
    char path[PATHLEN], old[PATHLEN], line[LINELEN], prepare[LINELEN];
    int i, rc;
    uint16_t attr;

    lines_init( &lines, 16 );
    for ( i = 0; i < count; i++ ) {
        if ( !str_icmp( tmpl[i], "%COUNTRY%" ) ) {
            country_line( line, sizeof( line ) );
        } else if ( !str_icmp( tmpl[i], "%KEYB%" ) ) {
            keyb_line( line, sizeof( line ) );
        } else if ( !str_icmp( tmpl[i], "%DISPLAY%" ) ) {
            display_line( line, sizeof( line ) );
        } else if ( !str_icmp( tmpl[i], "%CODEPAGE%" ) ) {
            codepage_lines( prepare, line, sizeof( line ) );
            if ( prepare[0] ) {
                lines_add( &lines, prepare );
            }
        } else {
            fill_dosdir( line, tmpl[i], sizeof( line ) );
            if ( !line[0] ) {
                continue;
            }
        }
        if ( line[0] ) {
            lines_add( &lines, line );
        }
    }
    out_path( path, name );
    if ( !save_dir[0] && plat_get_attr( path, &attr ) == 0 ) {
        str_cpyn( old, path, sizeof( old ) );
        str_cpyn( str_rchr( old, '.' ), ".OLD", 5 );
        plat_set_attr( old, 0 );
        plat_delete( old );
        plat_set_attr( path, 0 );
        plat_rename( path, old );
    }
    rc = lines_write( &lines, path );
    lines_free( &lines );
    return rc;
}

/* A new system's CONFIG.SYS or AUTOEXEC.BAT ("which": CF_CONFIG or
   CF_AUTOEXEC).  0 = written */
int cfg_write_new( int which )
{
    if ( which == CF_CONFIG ) {
        return write_template( inf.config, inf.nconfig, "CONFIG.SYS" );
    }
    return write_template( inf.autoexec, inf.nautoexec, "AUTOEXEC.BAT" );
}

/* ------------------------------------------------------------------ */
/* an upgrade                                                          */
/* ------------------------------------------------------------------ */

/* A DEVICE= or INSTALL= line for a program PM-DOS has a version of
   (SETVER.EXE) names it in the PM-DOS directory, which need not be the
   one the old DOS was in - when the program is copied there: an optional
   part's driver that was not chosen keeps its line as it was.  "val"
   points at the file name in the line. */
static void device_path( LINES *lines, int at, const char *val, const char *name )
{
    INFFILE *file = inf_file( name );
    const char *line = lines->line[at], *end = val;
    char *made, path[PATHLEN];
    int size;

    if ( file == NULL || file->where != WH_DOS || !file_wanted( file ) ) {
        return;
    }
    while ( *end && *end != ' ' && *end != '\t' && *end != '/' ) {
        end++;
    }
    path_join( path, opt.dosdir, name, sizeof( path ) );
    size = (int)(val - line) + str_len( path ) + str_len( end ) + 1;
    made = (char *)xalloc( (uint32_t)size );
    str_cpyn( made, line, (int)(val - line) + 1 );
    str_catn( made, path, size );
    str_catn( made, end, size );
    lines_set( lines, at, made );
    xfree( made );
}

/* a character that ends a file name in a COUNTRY= or MODE line */
static int name_ends( char ch )
{
    return ch == 0 || ch == ' ' || ch == '\t' || ch == ',' || ch == '(' || ch == ')' ||
           ch == '=' || ch == ';' || ch == '/';
}

/* Every file of the PM-DOS directory that a line names, with a path or
   without one, named in the PM-DOS directory as SETUP.INF names it:
   "COUNTRY=049,850,C:\COUNTRY.SYS" and "MODE CON CODEPAGE PREPARE=((850)
   C:\EGA.CPI)" on a reinstall that makes the directory (UP_DIR alone),
   so that this release's copy loads and not the older one left in the
   root.  A file of an optional part that was not chosen keeps its name,
   as in device_path. */
static void files_follow( LINES *lines, int at )
{
    INFFILE *file;
    char name[16], path[PATHLEN], *made;
    int start = 0, end, base, size;

    for ( ;; ) {
        const char *line = lines->line[at];

        while ( line[start] && name_ends( line[start] ) ) {
            start++;
        }
        if ( !line[start] ) {
            return;
        }
        end = base = start;
        while ( !name_ends( line[end] ) ) {
            if ( line[end] == '\\' || line[end] == ':' ) {
                base = end + 1;
            }
            end++;
        }
        if ( end - base < (int)sizeof( name ) ) {
            str_cpyn( name, line + base, end - base + 1 );
            file = inf_file( name );
            if ( file != NULL && file->where == WH_DOS && file_wanted( file ) ) {
                path_join( path, opt.dosdir, file->dst, sizeof( path ) );
                size = start + str_len( path ) + str_len( line + end ) + 1;
                made = (char *)xalloc( (uint32_t)size );
                str_cpyn( made, line, start + 1 );
                str_catn( made, path, size );
                str_catn( made, line + end, size );
                lines_set( lines, at, made );
                xfree( made );
                end = start + str_len( path );
            }
        }
        start = end;
    }
}

/* CONFIG.SYS: "parts" (UP_ bits) say which lines change */
static int upgrade_config( int parts )
{
    LINES lines;
    char path[PATHLEN], word[24], name[16], line[LINELEN];
    const char *val;
    int i, j, top = 0, have_country = 0, have_setver = 0, have_x87 = 0, rc;
    int emm_ems = 0;

    root_path( path, "CONFIG.SYS" );
    if ( lines_read( &lines, path ) ) {
        lines_free( &lines );
        return 1;
    }
    for ( i = 0; i < lines.n; i++ ) {
        cfg_keyword( lines.line[i], word, sizeof( word ) );
        val = cfg_value( lines.line[i] );
        if ( !str_icmp( word, "COUNTRY" ) ) {
            if ( parts & UP_NLS ) {
                lines_rem( &lines, i );
                have_country = 1;
            } else if ( parts & UP_DIR ) {
                files_follow( &lines, i );      /* COUNTRY.SYS, if named */
            }
        } else if ( loads_display( word, val ) ) {
            if ( parts & UP_NLS ) {
                lines_rem( &lines, i );         /* follows the country: below */
            } else if ( parts & UP_DIR ) {
                program_of( val, name, sizeof( name ), 1 );
                device_path( &lines, i, val, name );
            }
        } else if ( !str_icmp( word, "SHELL" ) ) {
            if ( parts & UP_DIR ) {
                lines_rem( &lines, i );
            }
        } else if ( !(parts & (UP_DIR | UP_DOS)) ) {
            continue;
        } else if ( !str_icmp( word, "DEVICE" ) || !str_icmp( word, "DEVICEHIGH" ) ||
                    !str_icmp( word, "INSTALL" ) || !str_icmp( word, "INSTALLHIGH" ) ) {
            /* PM-DOS's own drivers follow the directory (device_path);
               another DOS's that PM-DOS does the work of become REMs */
            program_of( val, name, sizeof( name ), 1 );
            if ( (parts & UP_DOS) && named_in( inf.cfgdrop, inf.ncfgdrop, name ) ) {
                if ( !str_icmp( name, "EMM386.EXE" ) ) {
                    char upper[LINELEN];
                    str_cpyn( upper, val, sizeof( upper ) );
                    str_upper( upper );
                    emm_ems = 1;
                    for ( j = 0; upper[j]; j++ ) {
                        if ( !str_nicmp( upper + j, "NOEMS", 5 ) ) {
                            emm_ems = 0;
                        }
                    }
                }
                lines_rem( &lines, i );
            } else {
                if ( !str_icmp( name, "SETVER.EXE" ) ) {
                    have_setver = 1;
                }
                if ( !str_icmp( name, "X87EMU.SYS" ) ) {
                    have_x87 = 1;
                }
                device_path( &lines, i, val, name );
            }
        }
    }
    /* the new lines, at the top */
    if ( parts & UP_DIR ) {
        dos_line( line, sizeof( line ), "SHELL=", "CMD.EXE", " /P" );
        lines_insert( &lines, top++, line );
    }
    if ( parts & UP_DOS ) {
        if ( !have_setver ) {
            dos_line( line, sizeof( line ), "DEVICE=", "SETVER.EXE", "" );
            lines_insert( &lines, top++, line );
        }
        if ( !have_x87 ) {
            dos_line( line, sizeof( line ), "DEVICE=", "X87EMU.SYS", "" );
            lines_insert( &lines, top++, line );
        }
    }
    if ( parts & UP_NLS ) {
        country_line( line, sizeof( line ) );
        if ( line[0] && ((parts & UP_DOS) || have_country || opt.country) ) {
            lines_insert( &lines, top++, line );
        }
        display_line( line, sizeof( line ) );
        if ( line[0] ) {
            lines_insert( &lines, top++, line );
        }
    }
    if ( parts & UP_DOS ) {
        for ( j = 0; j < inf.ncfgadd; j++ ) {
            int found = 0;
            cfg_keyword( inf.cfgadd[j], word, sizeof( word ) );
            for ( i = top; i < lines.n; i++ ) {
                char other[24];
                cfg_keyword( lines.line[i], other, sizeof( other ) );
                if ( !str_icmp( other, word ) ) {
                    found = 1;
                }
            }
            if ( !found ) {
                lines_insert( &lines, top++, inf.cfgadd[j] );
            }
        }
        if ( emm_ems ) {
            int found = 0;
            for ( i = 0; i < lines.n; i++ ) {
                cfg_keyword( lines.line[i], word, sizeof( word ) );
                if ( !str_icmp( word, "EMS" ) ) {
                    found = 1;
                }
            }
            if ( !found ) {
                lines_insert( &lines, top++, "EMS=AUTO" );
            }
        }
    }
    out_path( path, "CONFIG.SYS" );
    rc = lines_write( &lines, path );
    lines_free( &lines );
    return rc;
}

static int path_has( const char *list, const char *dir )
{
    int len = str_len( dir );

    while ( *list ) {
        list = skip_blanks( list );
        if ( !str_nicmp( list, dir, len ) &&
             (list[len] == ';' || list[len] == 0 || list[len] == ' ' ||
              (list[len] == '\\' && (list[len + 1] == ';' || !list[len + 1]))) ) {
            return 1;
        }
        while ( *list && *list != ';' ) {
            list++;
        }
        if ( *list ) {
            list++;
        }
    }
    return 0;
}

/* Line "at" is PATH (or SET PATH=) without the DOS directory.  PM-DOS's
   CMD.EXE runs the new AUTOEXEC.BAT and keeps 159 characters of a batch
   line, %PATH% and all once it is expanded - so no second line that adds
   to %PATH% can help a long one.  The directory goes in front when that
   fits; else it takes the old DOS directory's place in the list (an
   install in a directory of its own, the old one named on the PATH);
   and only when neither fits does the line run long. */
#define BATCH_LINE      127

static void path_first( LINES *lines, int at, const char *how, const char *list )
{
    char *line, *old;
    int len = str_len( how ) + str_len( opt.dosdir ) + 1 + str_len( list ) + 1;
    int olen = str_len( tgt.olddir ), i;

    line = (char *)xalloc( (uint32_t)len + 1 );
    sfmt( line, len, "%s%s%s%s", how, opt.dosdir, *list ? ";" : "", list );
    if ( len - 1 > BATCH_LINE && olen && str_icmp( tgt.olddir, opt.dosdir ) ) {
        /* the old directory, as a whole entry of the list */
        for ( i = 0; list[i]; i++ ) {
            if ( (i == 0 || list[i - 1] == ';') && !str_nicmp( list + i, tgt.olddir, olen ) &&
                 (list[i + olen] == ';' || list[i + olen] == 0 ||
                  (list[i + olen] == '\\' && (list[i + olen + 1] == ';' || !list[i + olen + 1]))) ) {
                int rest = str_len( list + i + olen ), size;
                size = str_len( how ) + i + str_len( opt.dosdir ) + rest + 1;
                if ( size - 1 <= BATCH_LINE ) {
                    old = (char *)xalloc( (uint32_t)size );
                    str_cpyn( old, how, size );
                    str_catn( old, list, str_len( how ) + i + 1 );
                    str_catn( old, opt.dosdir, size );
                    str_catn( old, list + i + olen, size );
                    xfree( line );
                    line = old;
                }
                break;
            }
        }
    }
    lines_set( lines, at, line );
    xfree( line );
}

/* A PATH or SET PATH= line: the MODE and KEYB lines come after one, as
   they name their programs without a directory */
static int sets_path( const char *cmd, const char *name )
{
    const char *var;

    if ( !str_icmp( name, "PATH" ) ) {
        return 1;
    }
    if ( str_icmp( name, "SET" ) ) {
        return 0;
    }
    var = skip_blanks( cmd + 3 );
    return !str_nicmp( var, "PATH", 4 ) && *skip_blanks( var + 4 ) == '=';
}

/* Where a line goes at the top of AUTOEXEC.BAT: after an @ECHO line */
static int top_line( const LINES *lines )
{
    return lines->n && !str_nicmp( skip_blanks( lines->line[0] ), "@ECHO", 5 ) ? 1 : 0;
}

/* AUTOEXEC.BAT: "parts" (UP_ bits) say which lines change */
static int upgrade_autoexec( int parts )
{
    LINES lines;
    char path[PATHLEN], name[16], line[LINELEN], keyb[LINELEN];
    char prepare[LINELEN], select[LINELEN];
    const char *cmd;
    int i, have_path = 0, keyb_at = -1, mode_at = -1, path_at = -1, rc, at;

    root_path( path, "AUTOEXEC.BAT" );
    if ( lines_read( &lines, path ) ) {
        lines_free( &lines );
        return 1;
    }
    for ( i = 0; i < lines.n; i++ ) {
        cmd = bat_command( lines.line[i] );
        program_of( cmd, name, sizeof( name ), 0 );
        if ( !str_icmp( name, "REM" ) || !name[0] || name[0] == ':' ) {
            continue;
        }
        if ( !str_icmp( name, "KEYB" ) ) {
            if ( parts & UP_NLS ) {
                if ( keyb_at < 0 ) {
                    keyb_at = i;
                }
                lines_rem( &lines, i );
            }
            continue;
        }
        if ( mode_codepage( cmd ) ) {
            if ( parts & UP_NLS ) {
                mode_at = i;                    /* follows the country: below */
                lines_rem( &lines, i );
            } else if ( parts & UP_DIR ) {
                files_follow( &lines, i );      /* the .CPI file it names */
            }
            continue;
        }
        if ( sets_path( cmd, name ) ) {
            path_at = i;                        /* the last one */
        }
        if ( !(parts & UP_DIR) ) {
            continue;
        }
        if ( !str_icmp( name, "SET" ) ) {
            const char *var = skip_blanks( cmd + 3 );
            if ( !str_nicmp( var, "COMSPEC", 7 ) ) {
                if ( parts & UP_DOS ) {
                    lines_rem( &lines, i );
                }
            } else if ( !str_nicmp( var, "PATH", 4 ) && str_chr( var, '=' ) ) {
                have_path = 1;
                if ( !path_has( str_chr( var, '=' ) + 1, opt.dosdir ) ) {
                    path_first( &lines, i, "SET PATH=", skip_blanks( str_chr( var, '=' ) + 1 ) );
                }
            }
        } else if ( !str_icmp( name, "PATH" ) ) {
            const char *list = cmd + 4;
            have_path = 1;
            list = skip_blanks( list );
            if ( *list == '=' ) {
                list = skip_blanks( list + 1 );
            }
            if ( *list != ';' && !path_has( list, opt.dosdir ) ) {
                path_first( &lines, i, "PATH ", list );
            }
        } else if ( (parts & UP_DOS) && named_in( inf.autodrop, inf.nautodrop, name ) ) {
            lines_rem( &lines, i );
        }
    }
    /* the code page lines, then KEYB: where the old KEYB line was, or
       else the old code page lines, or else after the PATH line - and
       never above the PATH line, or MODE and KEYB are not found.  With
       no PATH line at all, an upgrade that names the directory puts one
       at the top, and these go just below it rather than at the end,
       past a WIN */
    prepare[0] = select[0] = keyb[0] = 0;
    if ( parts & UP_NLS ) {
        codepage_lines( prepare, select, sizeof( prepare ) );
        keyb_line( keyb, sizeof( keyb ) );
    }
    at = keyb_at >= 0 ? keyb_at + 1 : mode_at >= 0 ? mode_at + 1 :
         path_at >= 0 ? path_at + 1 : (parts & UP_DIR) && !have_path ? top_line( &lines ) : lines.n;
    if ( path_at >= at ) {
        at = path_at + 1;
    }
    if ( prepare[0] ) {
        lines_insert( &lines, at++, prepare );
        lines_insert( &lines, at++, select );
    }
    if ( keyb[0] ) {
        lines_insert( &lines, at, keyb );
    }
    if ( (parts & UP_DIR) && !have_path ) {
        sfmt( line, sizeof( line ), "PATH %s", opt.dosdir );
        lines_insert( &lines, top_line( &lines ), line );
    }
    out_path( path, "AUTOEXEC.BAT" );
    rc = lines_write( &lines, path );
    lines_free( &lines );
    return rc;
}

/* "parts": UP_FULL for an upgrade from another DOS; for a reinstall of
   PM-DOS, UP_NLS for the country and keyboard lines, UP_DIR for the
   SHELL= line, the PATH and PM-DOS's DEVICE= lines when Setup made the
   directory, or both.  One file ("which": CF_CONFIG or CF_AUTOEXEC);
   0 = written */
int cfg_upgrade( int parts, int which )
{
    return which == CF_CONFIG ? upgrade_config( parts ) : upgrade_autoexec( parts );
}

/* The first of "names" a DEVICE=, DEVICEHIGH=, INSTALL= or INSTALLHIGH=
   line of a CONFIG.SYS's lines loads - in any configuration of a menu,
   and not in a REM line.  -> its index, or -1 */
static int lines_load( const LINES *lines, const char *const *names, int count )
{
    char word[24], prog[16];
    int i, j, found = -1;

    for ( i = 0; i < lines->n && found < 0; i++ ) {
        cfg_keyword( lines->line[i], word, sizeof( word ) );
        if ( !str_icmp( word, "DEVICE" ) || !str_icmp( word, "DEVICEHIGH" ) ||
             !str_icmp( word, "INSTALL" ) || !str_icmp( word, "INSTALLHIGH" ) ) {
            program_of( cfg_value( lines->line[i] ), prog, sizeof( prog ), 1 );
            for ( j = 0; j < count && found < 0; j++ ) {
                if ( !str_icmp( prog, names[j] ) ) {
                    found = j;
                }
            }
        }
    }
    return found;
}

/* the same for drive C:'s CONFIG.SYS.  -> its index, or -1 */
int cfg_loads( const char *const *names, int count )
{
    LINES lines;
    char path[PATHLEN];
    int found = -1;

    root_path( path, "CONFIG.SYS" );
    if ( lines_read( &lines, path ) == 0 ) {
        found = lines_load( &lines, names, count );
    }
    lines_free( &lines );
    return found;
}

/* nonzero when drive C:'s CONFIG.SYS loads "name" (TCPIP.SYS) */
int cfg_has_device( const char *name )
{
    return cfg_loads( &name, 1 ) >= 0;
}

/* Networking: SETUP.INF's [config.net] lines (the NE2000 card driver,
   TCPIP.SYS and SMBFS.SYS), %DOSDIR% filled in, unless CONFIG.SYS
   loads TCPIP.SYS already.  They go before the first [menu] block, where
   every configuration reads them, or at the end of a file with none.
   While Setup saves what it could not write, the file is the CONFIG.NEW
   saved just before, if there is one.
   0 = done or nothing to do, 1 = CONFIG.SYS not changed */
int cfg_net( void )
{
    static const char *const tcpip[] = { "TCPIP.SYS" };
    LINES lines;
    char path[PATHLEN], line[LINELEN];
    uint16_t attr;
    int i, at, rc;

    if ( inf.nnetcfg == 0 ) {
        return 0;
    }
    out_path( path, "CONFIG.SYS" );
    if ( !save_dir[0] || plat_get_attr( path, &attr ) ) {
        root_path( path, "CONFIG.SYS" );
    }
    if ( lines_read( &lines, path ) ) {
        lines_free( &lines );
        return 1;
    }
    if ( lines_load( &lines, tcpip, 1 ) >= 0 ) {
        lines_free( &lines );
        return 0;
    }
    for ( at = 0; at < lines.n; at++ ) {
        if ( *skip_blanks( lines.line[at] ) == '[' ) {
            break;
        }
    }
    for ( i = 0; i < inf.nnetcfg; i++ ) {
        fill_dosdir( line, inf.netcfg[i], sizeof( line ) );
        if ( line[0] ) {
            lines_insert( &lines, at++, line );
        }
    }
    out_path( path, "CONFIG.SYS" );
    rc = lines_write( &lines, path );
    lines_free( &lines );
    return rc ? 1 : 0;
}

/* [config.net]'s lines as the user would type them, for a note: "DEVICE=
   C:\DOS\NE2000.SYS, DEVICE=C:\DOS\TCPIP.SYS and DEVICE=C:\DOS\SMBFS.SYS" */
void cfg_net_text( char *text, int max )
{
    char line[LINELEN];
    int i;

    text[0] = 0;
    for ( i = 0; i < inf.nnetcfg; i++ ) {
        fill_dosdir( line, inf.netcfg[i], sizeof( line ) );
        if ( i ) {
            str_catn( text, i == inf.nnetcfg - 1 ? tx_and : ", ", max );
        }
        str_catn( text, line, max );
    }
}

/* A startup floppy's CONFIG.SYS or AUTOEXEC.BAT ("which": CF_CONFIG or
   CF_AUTOEXEC).  0 = written */
int cfg_floppy( int drive, int which )
{
    LINES lines;
    char path[PATHLEN], line[LINELEN];
    int i, rc;

    lines_init( &lines, 16 );
    if ( which == CF_CONFIG ) {
        for ( i = 0; i < inf.nbootcfg; i++ ) {
            if ( !str_icmp( inf.bootcfg[i], "%COUNTRY%" ) ) {
                country_line( line, sizeof( line ) );
            } else {
                str_cpyn( line, inf.bootcfg[i], sizeof( line ) );
            }
            if ( line[0] ) {
                lines_add( &lines, line );
            }
        }
        sfmt( path, sizeof( path ), "%c:\\CONFIG.SYS", 'A' + drive );
    } else {
        lines_add( &lines, "@ECHO OFF" );
        lines_add( &lines, "PROMPT $P$G" );
        sfmt( line, sizeof( line ), "PATH %c:\\", 'A' + drive );
        lines_add( &lines, line );
        keyb_line( line, sizeof( line ) );
        if ( line[0] ) {
            lines_add( &lines, line );
        }
        sfmt( path, sizeof( path ), "%c:\\AUTOEXEC.BAT", 'A' + drive );
    }
    rc = lines_write( &lines, path );
    lines_free( &lines );
    return rc;
}
