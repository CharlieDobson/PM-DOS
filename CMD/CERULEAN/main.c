/*
 * MAIN.C - Cerulean, a web browser for PM-DOS: the start, the
 * settings, the loop (CER.H).
 *
 * THE LOOP never waits while anything is on its way: it moves the
 * network and the pages along (tabs_poll), draws, and looks for a key
 * for a fiftieth of a second.  When every tab is at rest it waits for
 * a key the ordinary way, with the network still looked after from
 * inside the wait (key_idle) so that a connection kept open is closed
 * when its time is up.
 *
 * IN TEST MODE (DISP.H) there is no time - a key file's next key is
 * there at once - so the loop takes no key while a page is loading:
 * the key after "open this address" finds the page shown.
 */
#include "cer.h"
#include "font.h"
#include "fileput.h"

extern const uint16_t cp_tab_437[128], cp_tab_850[128], cp_tab_852[128], cp_tab_866[128];

SETTINGS set;

static int screen_on;                   /* disp_init has been called */

/* ------------------------------------------------------------------ */
/* memory                                                              */
/* ------------------------------------------------------------------ */
int mem_reclaim( void )
{
    int went = pages_reclaim();

    if ( font_reclaim() ) {
        went = 1;
    }
    return went;
}

void no_memory( void )
{
    msg_box( "There is not enough memory to do that.", MB_OK );
}

void out_of_memory( void )
{
    static const char said[] = "CERULEAN: out of memory.\r\n";

    if ( screen_on ) {
        disp_done();
    }
    sys_stdout( said, sizeof( said ) - 1 );
    sys_exit( 8 );
}

/* ------------------------------------------------------------------ */
/* the screen's characters                                             */
/* ------------------------------------------------------------------ */
static const uint16_t *screen_table( void )
{
    switch ( country.codepage ) {
    case 850:   return cp_tab_850;
    case 852:   return cp_tab_852;
    case 866:   return cp_tab_866;
    }
    return cp_tab_437;
}

void to_screen( const char *utf8, char *out, unsigned int max )
{
    const char     *pos = utf8, *end = utf8 + str_len( utf8 );
    const uint16_t *table = screen_table();
    unsigned int    used = 0, index;

    if ( max == 0 ) {
        return;
    }
    while ( pos < end && used + 1 < max ) {
        uint32_t code = utf8_next( &pos, end );
        int      ch = '?';

        if ( code < 0x80 ) {
            ch = code < 0x20 ? ' ' : (int)code;
        } else {
            for ( index = 0; index < 128 && table[index] != code; index++ ) {
            }
            if ( index < 128 ) {
                ch = 0x80 + (int)index;
            } else {
                /* what a typesetter's page has and a code page has not */
                switch ( code ) {
                case 0xA0:                      ch = ' '; break;
                case 0x2018: case 0x2019:       ch = '\''; break;
                case 0x201C: case 0x201D:       ch = '"'; break;
                case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014:
                                                ch = '-'; break;
                case 0x2026:                    ch = '.'; break;
                case 0x2022: case 0xB7:         ch = '*'; break;
                }
            }
        }
        out[used++] = (char)ch;
    }
    out[used] = 0;
}

void from_screen( const char *text, BUF *out )
{
    const uint16_t *table = screen_table();
    char            bytes[4];

    for ( ; *text != 0; text++ ) {
        uint8_t ch = (uint8_t)*text;

        if ( ch < 0x80 ) {
            buf_putc( out, ch );
        } else {
            buf_put( out, bytes, (unsigned int)utf8_put( bytes, table[ch - 0x80] ) );
        }
    }
}

/* ------------------------------------------------------------------ */
/* CERULEAN.INI                                                        */
/* ------------------------------------------------------------------ */
#define INI_MOST        8192

static void ini_path( char *path )
{
    sfmt( path, PATH_LEN, "%sCERULEAN.INI", sys_program_dir() );
}

/* the line "key=value" in the file's text: the value into "out" */
static int ini_get( const char *text, const char *key, char *out, unsigned int max )
{
    unsigned int key_len = str_len( key ), len;
    const char  *pos = text;

    while ( *pos != 0 ) {
        const char *line = pos;

        while ( *pos != 0 && *pos != '\r' && *pos != '\n' ) {
            pos++;
        }
        if ( (unsigned int)(pos - line) > key_len && line[key_len] == '=' && str_nicmp( line, key, key_len ) == 0 ) {
            len = (unsigned int)(pos - line) - key_len - 1;
            if ( len >= max ) {
                len = max - 1;
            }
            mem_cpy( out, line + key_len + 1, len );
            out[len] = 0;
            return 1;
        }
        while ( *pos == '\r' || *pos == '\n' ) {
            pos++;
        }
    }
    return 0;
}

static void ini_number( const char *text, const char *key, int *value, int least, int most )
{
    char number[12];
    int  ok, got;

    if ( !ini_get( text, key, number, sizeof( number ) ) ) {
        return;
    }
    got = (int)dec_parse( number, &ok );
    if ( ok && got >= least && got <= most ) {
        *value = got;
    }
}

static void settings_load( void )
{
    static char  text[INI_MOST + 1];
    char         path[PATH_LEN];
    uint32_t     handle;
    unsigned int got = 0;

    set.show_toolbar = set.show_status = 1;
    set.mode_w = set.mode_h = 0;
    set.cache_kb = 20480;
    str_cpy( set.home, "about:home" );
    set.font_dirs[0] = 0;
    ini_path( path );
    if ( sys_open_read( path, &handle ) != 0 ) {
        return;
    }
    if ( sys_read( handle, text, INI_MOST, &got ) != 0 ) {
        got = 0;
    }
    sys_close( handle );
    text[got] = 0;
    ini_number( text, "Toolbar", &set.show_toolbar, 0, 1 );
    ini_number( text, "StatusBar", &set.show_status, 0, 1 );
    ini_number( text, "ScreenWidth", &set.mode_w, 0, 4096 );
    ini_number( text, "ScreenHeight", &set.mode_h, 0, 4096 );
    ini_number( text, "CacheKB", &set.cache_kb, 0, 2000000 );
    ini_get( text, "Home", set.home, sizeof( set.home ) );
    ini_get( text, "Fonts", set.font_dirs, sizeof( set.font_dirs ) );
    if ( set.home[0] == 0 ) {
        str_cpy( set.home, "about:home" );
    }
}

void settings_save( void )
{
    static char  text[ADDR_MAX + PATH_LEN + 200];
    char         path[PATH_LEN];

    sfmt( text, sizeof( text ), "Toolbar=%u\r\nStatusBar=%u\r\nScreenWidth=%u\r\nScreenHeight=%u\r\nCacheKB=%u\r\nHome=%s\r\n",
          (unsigned int)set.show_toolbar, (unsigned int)set.show_status, (unsigned int)set.mode_w,
          (unsigned int)set.mode_h, (unsigned int)set.cache_kb, set.home );
    if ( set.font_dirs[0] != 0 ) {
        sfmt( text + str_len( text ), PATH_LEN + 10, "Fonts=%s\r\n", set.font_dirs );
    }
    ini_path( path );
    file_replace( path, text, str_len( text ) );     /* a disk that cannot be written: last time's stay */
}

/* ------------------------------------------------------------------ */
/* the program                                                         */
/* ------------------------------------------------------------------ */
static void idle( void )
{
    fetch_poll();
}

/* FOR TESTING: with CELOG in the environment naming a file, a line goes
   there for every fetch as it ends - the seconds since the program
   began, how it ended, the site's answer, the bytes, whether the cache
   had it, and the address. */
static uint32_t log_handle, log_began;
static int      log_open;

static void log_fetch( const FETCH *fetch )
{
    char         line[200];
    unsigned int done;
    uint32_t     passed = net_since( log_began );       /* hundredths */

    sfmt( line, sizeof( line ), "%u.%02u %s %d e%d/%d %u%s ", (unsigned int)( passed / 100 ), (unsigned int)( passed % 100 ),
          fetch->state == FS_DONE ? "done" : "FAILED", fetch->status,
          fetch->error, fetch->reason, fetch->body.len, fetch->from_cache ? " cache" : "" );
    sys_write( log_handle, line, str_len( line ), &done );
    if ( fetch->url != NULL ) {
        sys_write( log_handle, fetch->url, str_len( fetch->url ), &done );
    }
    sys_write( log_handle, "\r\n", 2, &done );
}

static void log_start( void )
{
    const char *name = sys_getenv( "CELOG" );

    if ( name != NULL && name[0] != 0 && sys_create( name, &log_handle ) == 0 ) {
        log_open = 1;
        log_began = net_clock();
        fetch_seen = log_fetch;
    }
}

static void log_stop( void )
{
    if ( log_open ) {
        fetch_seen = NULL;
        sys_close( log_handle );
        log_open = 0;
    }
}

/* Cerulean's own pages: "about:home" is what a new installation starts
   on.  NULL for an address that has none (an empty page). */
static const char *about_page( const char *url )
{
    if ( str_icmp( url, "about:home" ) == 0 ) {
        return "<html><head><title>Cerulean</title><style>"
               "body { font-family: sans-serif; margin: 40px; color: #123 }"
               "h1 { color: #007ba7; border-bottom: 2px solid #007ba7 }"
               "kbd { font-family: sans-serif; border: 1px solid #888; padding: 0 4px; background: #eee }"
               "</style></head><body><h1>Cerulean</h1>"
               "<p>A web browser for PM-DOS.</p>"
               "<p>To open a page, type its address in the Address line and press <kbd>Enter</kbd>. "
               "<kbd>Alt+D</kbd> moves the keys to the Address line.</p>"
               "<p><kbd>Ctrl+T</kbd> opens a new tab, and <kbd>Ctrl+Tab</kbd> goes from tab to tab. "
               "A link clicked with <kbd>Ctrl</kbd> held opens in a new tab.</p>"
               "<p>Options on the View menu sets the page Cerulean starts on.</p>"
               "</body></html>";
    }
    return NULL;
}

void app_quit( void )
{
    settings_save();
    tabs_done();
    pages_stop();
    fetch_stop();
    log_stop();
    style_done();
    font_done();
    disp_done();
    sys_exit( 0 );
}

void app_abandon( void )
{
    fetch_stop();
    log_stop();
    disp_done();
    sys_exit( 0 );
}

static const char usage[] =
    "Shows pages of the World Wide Web.\r\n"
    "\r\n"
    "CERULEAN [address] [/G:width]\r\n"
    "\r\n"
    "  address   The page to open: a site's address, or a file's name.\r\n"
    "  /G:width  Starts on a screen 640, 800, 1024 or 1280 pixels wide.\r\n";

/* the next word of the command line, quotes taken off: 0 at the end */
static int next_word( const char **line, char *word, unsigned int max )
{
    const char  *cur = *line;
    unsigned int used = 0;
    int          quoted = 0;

    while ( *cur == ' ' || *cur == '\t' ) {
        cur++;
    }
    if ( *cur == 0 ) {
        *line = cur;
        return 0;
    }
    while ( *cur != 0 && (quoted || (*cur != ' ' && *cur != '\t')) ) {
        if ( *cur == '"' ) {
            quoted = !quoted;
        } else if ( used + 1 < max ) {
            word[used++] = *cur;
        }
        cur++;
    }
    word[used] = 0;
    *line = cur;
    return 1;
}

static void say( const char *text )
{
    sys_stdout( text, str_len( text ) );
}

void cer_main( void )
{
    static const int widths[] = { 800, 640, 1024, 1280 };
    static const int heights[] = { 600, 480, 768, 1024 };
    static char  word[ADDR_MAX], first[ADDR_MAX];
    const char  *line;
    uint32_t     busy_since = 0;
    unsigned int room;
    int          key, cmd, index, mode = -1, want_w = 0, ok, was_busy = 0;

    sys_init();
    sys_break_install();
    atoms_init();
    first[0] = 0;
    line = sys_cmdline();
    while ( next_word( &line, word, sizeof( word ) ) ) {
        if ( word[0] != '/' ) {
            if ( first[0] == 0 ) {
                str_cpy( first, word );
            }
        } else if ( word[1] == '?' ) {
            say( usage );
            sys_exit( 0 );
        } else if ( ch_upper( word[1] ) == 'G' && (word[2] == 0 || word[2] == ':') ) {
            want_w = word[2] == ':' ? (int)dec_parse( word + 3, &ok ) : 640;
        } else {
            say( "Invalid switch - " );
            say( word );
            say( "\r\n" );
            sys_exit( 1 );
        }
    }
    /* on a screen of sixteen colors type is all ink or none: at this
       level a thin stroke that falls across two pixels keeps both */
    gfx_cover_cut( 96 );
    disp_init( "CE" );
    ui_name = "Cerulean";
    screen_on = 1;
    settings_load();

    /* the screen asked for, the one of last time, and then the first
       there is of the list above */
    for ( index = 0; index < 4 && mode < 0; index++ ) {
        if ( want_w == widths[index] ) {
            mode = disp_mode_find( widths[index], heights[index] );
        }
    }
    if ( mode < 0 && set.mode_w > 0 ) {
        mode = disp_mode_find( set.mode_w, set.mode_h );
    }
    for ( index = 0; index < 4 && mode < 0; index++ ) {
        mode = disp_mode_find( widths[index], heights[index] );
    }
    if ( mode >= 0 ) {
        screen_apply( mode );
    }
    if ( !gfx_on ) {
        disp_done();
        say( "CERULEAN: This computer has no graphics screen that Cerulean can use.\r\n" );
        sys_exit( 1 );
    }
    font_dirs( set.font_dirs );
    font_init();
    fetch_about = about_page;
    log_start();
    fetch_start();
    pages_start();
    cache_limit( (unsigned int)set.cache_kb );
    /* a quarter of what is free for pictures' pixels, within reason */
    room = sys_mem_largest() / 4096;
    pages_picture_room( room < 1024 ? 1024 : room > 16384 ? 16384 : room );
    favs_load();
    tabs_init();
    shell_init();
    key_idle = idle;
    mouse_moves( 1 );
    shell_layout();
    tab_typed( TAB_NOW, first[0] != 0 ? first : set.home );

    for ( ;; ) {
        int busy;

        tabs_poll();
        app_draw();
        scr_flush();
        busy = tabs_busy();
        if ( busy && !was_busy ) {
            busy_since = net_clock();
        }
        was_busy = busy;
        if ( busy && key_testing() && net_since( busy_since ) < 9000 ) {
            shell_tick();
            continue;
        }
        key = busy ? key_get_timed( 2 ) : key_get();
        if ( key == K_TICK ) {
            shell_tick();
            continue;
        }
        app_status( NULL );
        if ( key_service( key ) ) {
            continue;
        }
        if ( !full_screen && menu_wants( key ) ) {
            shell_menus();
            cmd_do( menu_run( key ) );
            continue;
        }
        if ( key == K_MOUSE ) {
            if ( mouse.kind == ME_WHEEL ) {
                page_wheel( mouse.wheel );
                continue;
            }
            cmd = shell_mouse();
            if ( cmd < 0 ) {
                page_mouse();
            } else {
                page_unhover();         /* on the bars: the status bar names no link */
                if ( cmd > 0 ) {
                    cmd_do( cmd );
                }
            }
            continue;
        }
        if ( shell_key( key ) || page_field_key( key ) ) {
            continue;
        }
        cmd = cmd_of_key( key );
        if ( cmd != CMD_NONE ) {
            cmd_do( cmd );
        } else {
            page_key( key );
        }
    }
}
