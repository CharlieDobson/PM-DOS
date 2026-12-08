/*
 * WINCFG.C - Windows 3.1 and Windows for Workgroups 3.11 on the drive,
 * and what PM-DOS's Windows support changes in their settings.
 *
 * FINDING WINDOWS: the first directory on drive C: with WIN.COM and
 * SYSTEM.INI in it - on AUTOEXEC.BAT's PATH, then C:\WINDOWS, then any
 * directory in the root.  (Windows 95 and 98 never get this far: Setup
 * refuses their drive, DISK.C.)
 *
 * WHAT CHANGES - win_plan lists it, win_apply does it:
 *   - SYSTEM.INI's [386Enh] loads PMDOS.386, the bridge that gives Windows
 *     PM-DOS's network drives, USB disks and images, and UNDELETE.386,
 *     which keeps the files Windows deletes as PM-DOS keeps them at the
 *     prompt: device= lines naming both in the PM-DOS directory.
 *   With Networking:
 *   - Windows for Workgroups' own network gets PMDOS.386 as its card
 *     (netcard=PMDOS.386, the file copied into Windows' directory) in
 *     place of the card's own driver, which can't share the card with
 *     PM-DOS's.  PROTOCOL.INI calls the card MS$PMDOS where it named the
 *     old one, and AUTOEXEC.BAT's NET START becomes a REM line (PM-DOS's
 *     NET has no START: the line is the WfW network's real-mode start).
 *     PMDOS.386 is then on no device= line: Windows refuses to start with
 *     the same driver loaded twice.
 *   - Microsoft TCP/IP-32 comes out: its VxDs from netmisc= and transport=,
 *     the [MSTCP], [DNS] and [NBT] sections and the card bindings [MSTCP]
 *     names, and in PROTOCOL.INI its transport and lana lines and its own
 *     section.  It can't share the card either: PM-DOS keeps every IP and
 *     ARP frame (DRV\TCPIP\TCPIP.C eth_input).  Windows programs get
 *     TCP/IP from PM-DOS's WINSOCK.DLL.
 *   - PMNET.DRV, which shows NET USE drives in File Manager with their
 *     share names: [boot] network.drv=pmnet.drv when Windows has no
 *     network, or secondnet.drv=pmnet.drv and [Network] multinet=pmnet
 *     beside Windows for Workgroups' own.  Copied into Windows' directory.
 *   - WINSOCK.DLL in Windows' directory, which Windows searches before
 *     its SYSTEM directory, where TCP/IP-32 put its own.  Someone else's
 *     WINSOCK.DLL already there is kept as WINSOCK.PMD.
 * Every file is kept as NAME.PMD beside itself before it changes (NAME.PM1
 * to .PM9 when that is taken), and on an upgrade of another DOS also in
 * OLD_DOS.n, for Uninstall (undo_keep, win_undo_lines).
 *
 * THE PLAN AND THE CHANGES ARE ONE PIECE OF CODE (work_out): it edits
 * the three files in memory and notes what it did; win_plan throws the
 * edits away, win_apply writes them.  Nothing changes the files between
 * the two, so the page shows what is then done.
 */
#include "setup.h"
#include "text.h"

WININFO win;

static LINES sys, proto, autoexec;      /* SYSTEM.INI, PROTOCOL.INI, AUTOEXEC.BAT */
static int   have_proto;                /* PROTOCOL.INI is there, read    */
static int   sys_ok, auto_ok;           /* ...and these two were read whole: */
                                        /* a file that was not is never   */
                                        /* changed, nor written           */
static int   sys_dirty, proto_dirty, auto_dirty;
static int   copy_pmdos, copy_pmnet, copy_winsock;  /* into Windows' directory */
static int   keep_winsock;              /* someone else's WINSOCK.DLL there */

/* ------------------------------------------------------------------ */
/* .INI files as lines                                                 */
/* ------------------------------------------------------------------ */

static int is_header( const char *line )
{
    return *skip_blanks( line ) == '[';
}

/* the line is "[name]" */
static int is_section( const char *line, const char *name )
{
    int len = str_len( name );

    line = skip_blanks( line );
    return line[0] == '[' && !str_nicmp( line + 1, name, len ) && line[len + 1] == ']';
}

/* the line of "[name]", or -1 */
static int ini_section( LINES *ini, const char *name )
{
    int i;

    for ( i = 0; i < ini->n; i++ ) {
        if ( is_section( ini->line[i], name ) ) {
            return i;
        }
    }
    return -1;
}

/* where the section that starts at "head" ends: the next one's line */
static int ini_end( LINES *ini, int head )
{
    int i;

    for ( i = head + 1; i < ini->n && !is_header( ini->line[i] ); i++ ) {
    }
    return i;
}

/* where a line added to the section goes: after its last line that is
   not blank */
static int ini_append_at( LINES *ini, int head )
{
    int end = ini_end( ini, head );

    while ( end > head + 1 && *skip_blanks( ini->line[end - 1] ) == 0 ) {
        end--;
    }
    return end;
}

/* "key=value" -> the value; NULL when the line is not the key's */
static const char *ini_value( const char *line, const char *key )
{
    int len = str_len( key );

    line = skip_blanks( line );
    if ( str_nicmp( line, key, len ) ) {
        return NULL;
    }
    line = skip_blanks( line + len );
    if ( *line != '=' ) {
        return NULL;
    }
    return skip_blanks( line + 1 );
}

/* the key's first line in the section at "head", from line "from" on;
   -1 = none */
static int ini_key( LINES *ini, int head, const char *key, int from )
{
    int end, i;

    if ( head < 0 ) {
        return -1;
    }
    end = ini_end( ini, head );
    for ( i = from > head ? from : head + 1; i < end; i++ ) {
        if ( ini_value( ini->line[i], key ) ) {
            return i;
        }
    }
    return -1;
}

/* the key's value in the section, "" when there is none */
static const char *ini_get( LINES *ini, const char *section, const char *key )
{
    int at = ini_key( ini, ini_section( ini, section ), key, 0 );

    return at < 0 ? "" : ini_value( ini->line[at], key );
}

/* the section's line, made at the end of the file if there is none */
static int ini_make( LINES *ini, const char *name )
{
    char line[40];
    int head = ini_section( ini, name );

    if ( head >= 0 ) {
        return head;
    }
    if ( ini->n && *skip_blanks( ini->line[ini->n - 1] ) ) {
        lines_add( ini, "" );
    }
    sfmt( line, sizeof( line ), "[%s]", name );
    lines_add( ini, line );
    return ini->n - 1;
}

/* key=value in the section: its first line changed, or one added */
static void ini_set( LINES *ini, const char *section, const char *key, const char *value )
{
    char line[LINELEN];
    int head = ini_make( ini, section ), at = ini_key( ini, head, key, 0 );

    sfmt( line, sizeof( line ), "%s=%s", key, value );
    if ( at >= 0 ) {
        lines_set( ini, at, line );
    } else {
        lines_insert( ini, ini_append_at( ini, head ), line );
    }
}

/* a whole section out, its name line and all; 1 = there was one */
static int ini_drop( LINES *ini, const char *name )
{
    int head = ini_section( ini, name ), end;

    if ( head < 0 ) {
        return 0;
    }
    end = ini_end( ini, head );
    while ( end > head ) {
        lines_delete( ini, --end );
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* the comma lists of a value                                          */
/* ------------------------------------------------------------------ */

/* field n (0 first) of a comma list, trimmed */
static void field_of( const char *list, int n, char *out, int max )
{
    int len = 0;

    while ( n > 0 && *list ) {
        if ( *list++ == ',' ) {
            n--;
        }
    }
    list = skip_blanks( list );
    while ( n == 0 && *list && *list != ',' && len < max - 1 ) {
        out[len++] = *list++;
    }
    while ( len > 0 && (out[len - 1] == ' ' || out[len - 1] == '\t') ) {
        len--;
    }
    out[len] = 0;
}

/* the same file, whatever path either name has ("C:\DOS\PMDOS.386") */
static int same_file( const char *one, const char *two )
{
    char a[16], b[16];

    path_name( a, one, sizeof( a ) );
    path_name( b, two, sizeof( b ) );
    return !str_icmp( a, b );
}

/* how many fields a comma list has */
static int fields_in( const char *list )
{
    int n = 1;

    while ( *list ) {
        if ( *list++ == ',' ) {
            n++;
        }
    }
    return n;
}

/* "a,b,c" again without the items that are files in "drop", or with
   "from" changed to "to" (drop NULL).  Empty items go.  1 = an item went
   or changed; 0 = none did, or the new list would not fit in "out", and
   the caller leaves the line as it is */
static int list_edit( const char *list, const char *const *drop, int ndrop,
                      const char *from, const char *to, char *out, int max )
{
    char item[PATHLEN];
    int changed = 0, n, count = fields_in( list ), j, skip;

    if ( str_len( list ) >= max ) {
        out[0] = 0;
        return 0;                       /* nothing it holds could fit */
    }

    out[0] = 0;
    for ( n = 0; n < count; n++ ) {
        field_of( list, n, item, sizeof( item ) );
        if ( !item[0] ) {
            continue;
        }
        skip = 0;
        for ( j = 0; j < ndrop; j++ ) {
            if ( same_file( item, drop[j] ) ) {
                skip = 1;
            }
        }
        if ( skip ) {
            changed = 1;
            continue;
        }
        if ( from && !str_icmp( item, from ) ) {
            str_cpyn( item, to, sizeof( item ) );
            changed = 1;
        }
        if ( str_len( out ) + 1 + str_len( item ) >= max ) {
            return 0;                   /* would be cut short: no change */
        }
        if ( out[0] ) {
            str_catn( out, ",", max );
        }
        str_catn( out, item, max );
    }
    return changed;
}

/* nonzero when an item of the list is the file "name" */
static int list_has( const char *list, const char *name )
{
    char item[PATHLEN];
    int n, count = fields_in( list );

    for ( n = 0; n < count; n++ ) {
        field_of( list, n, item, sizeof( item ) );
        if ( item[0] && same_file( item, name ) ) {
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* finding Windows                                                     */
/* ------------------------------------------------------------------ */

static int file_there( const char *dir, const char *name )
{
    char path[PATHLEN];
    uint16_t attr;

    path_join( path, dir, name, sizeof( path ) );
    return plat_get_attr( path, &attr ) == 0 && !(attr & FA_DIR);
}

/* "now" is a directory with WIN.COM and SYSTEM.INI: Windows is there */
static int take_dir( const char *now )
{
    if ( !file_there( now, "WIN.COM" ) || !file_there( now, "SYSTEM.INI" ) ) {
        return 0;
    }
    str_cpyn( win.now, now, sizeof( win.now ) );
    str_cpyn( win.dir, now, sizeof( win.dir ) );
    win.dir[0] = tgt.final;
    str_upper( win.dir );
    str_upper( win.now );
    win.found = 1;
    return 1;
}

/* the directories of AUTOEXEC.BAT's PATH on drive C:, in order */
static int find_on_path( void )
{
    LINES lines;
    char path[PATHLEN], dir[PATHLEN], name[16];
    const char *cmd, *list;
    int i, len;

    sfmt( path, sizeof( path ), "%c:\\AUTOEXEC.BAT", 'A' + tgt.drive );
    if ( lines_read( &lines, path ) ) {
        lines_free( &lines );
        return 0;
    }
    for ( i = 0; i < lines.n && !win.found; i++ ) {
        cmd = bat_command( lines.line[i] );
        program_of( cmd, name, sizeof( name ), 0 );
        if ( !str_icmp( name, "PATH" ) ) {
            list = skip_blanks( cmd + 4 );
            if ( *list == '=' ) {
                list++;
            }
        } else if ( !str_icmp( name, "SET" ) && !str_nicmp( skip_blanks( cmd + 3 ), "PATH", 4 ) &&
                    str_chr( cmd, '=' ) ) {
            list = str_chr( cmd, '=' ) + 1;
        } else {
            continue;
        }
        while ( *list && !win.found ) {
            len = 0;
            list = skip_blanks( list );
            while ( *list && *list != ';' && len < (int)sizeof( dir ) - 1 ) {
                dir[len++] = *list++;
            }
            if ( *list == ';' ) {
                list++;
            }
            while ( len > 3 && (dir[len - 1] == '\\' || dir[len - 1] == ' ') ) {
                len--;
            }
            dir[len] = 0;
            if ( len > 3 && ch_upper( (uint8_t)dir[0] ) == tgt.final && dir[1] == ':' &&
                 path_valid( dir ) ) {
                dir[0] = (char)('A' + tgt.drive);
                take_dir( dir );
            }
        }
    }
    lines_free( &lines );
    return win.found;
}

/* every directory in the root */
static int find_in_root( void )
{
    char spec[8], dir[PATHLEN];
    FINDDATA fd;

    sfmt( spec, sizeof( spec ), "%c:\\*.*", 'A' + tgt.drive );
    if ( plat_find_first( spec, FA_DIR, &fd ) ) {
        return 0;
    }
    do {
        if ( (fd.attr & FA_DIR) && fd.name[0] != '.' ) {
            sfmt( dir, sizeof( dir ), "%c:\\%s", 'A' + tgt.drive, fd.name );
            if ( take_dir( dir ) ) {
                break;
            }
        }
    } while ( plat_find_next( &fd ) == 0 );
    return win.found;
}

/* The three files' lines.  One too big for lines_read (30000 bytes) or
   that could not be read comes back as no lines, and is marked so that
   nothing writes it: an empty SYSTEM.INI written over a real one would
   leave Windows unable to start. */
static void load_files( void )
{
    char path[PATHLEN];

    path_join( path, win.now, "SYSTEM.INI", sizeof( path ) );
    sys_ok = lines_read( &sys, path ) == 0 && sys.n > 0;
    path_join( path, win.now, "PROTOCOL.INI", sizeof( path ) );
    have_proto = file_there( win.now, "PROTOCOL.INI" ) && lines_read( &proto, path ) == 0;
    if ( !have_proto ) {
        lines_free( &proto );
        lines_init( &proto, 16 );
    }
    sfmt( path, sizeof( path ), "%c:\\AUTOEXEC.BAT", 'A' + tgt.drive );
    auto_ok = lines_read( &autoexec, path ) == 0;
}

static void free_files( void )
{
    lines_free( &sys );
    lines_free( &proto );
    lines_free( &autoexec );
}

static const char *const tcp_misc[] = { "wsock.386", "wstcp.386" };
static const char *const tcp_vxds[] = {
    "vip.386", "vdhcp.386", "vtdi.386", "vtcp.386", "vnbt.386"
};

/* TCP/IP-32 is set up: any of its VxDs in [386Enh], or its sections */
static int tcpip32_there( void )
{
    const char *transport = ini_get( &sys, "386Enh", "transport" );
    const char *misc = ini_get( &sys, "386Enh", "netmisc" );
    int i;

    for ( i = 0; i < 5; i++ ) {
        if ( list_has( transport, tcp_vxds[i] ) ) {
            return 1;
        }
    }
    for ( i = 0; i < 2; i++ ) {
        if ( list_has( misc, tcp_misc[i] ) ) {
            return 1;
        }
    }
    return ini_section( &sys, "MSTCP" ) >= 0 || ini_section( &proto, "MSTCP32" ) >= 0;
}

int win_find( void )
{
    char dir[PATHLEN];

    mem_set( &win, 0, sizeof( win ) );
    if ( tgt.drive < 0 ) {
        return 0;
    }
    if ( !find_on_path() ) {
        sfmt( dir, sizeof( dir ), "%c:\\WINDOWS", 'A' + tgt.drive );
        if ( !take_dir( dir ) ) {
            find_in_root();
        }
    }
    if ( !win.found ) {
        return 0;
    }
    load_files();
    win.wfw_net = same_file( ini_get( &sys, "boot", "network.drv" ), "WFWNET.DRV" ) &&
                  ini_get( &sys, "386Enh", "netcard" )[0] != 0;
    win.tcpip32 = tcpip32_there();
    free_files();
    return 1;
}

/* ------------------------------------------------------------------ */
/* the changes                                                         */
/* ------------------------------------------------------------------ */

static void noted( const char *what )
{
    if ( win.nchange < WC_MAX ) {
        win.change[win.nchange++] = what;
    }
}

/* the [386Enh] device= line that loads "name", or -1 */
static int device_line( const char *name )
{
    int head = ini_section( &sys, "386Enh" ), at = head;

    while ( (at = ini_key( &sys, head, "device", at + 1 )) >= 0 ) {
        if ( same_file( ini_value( sys.line[at], "device" ), name ) ) {
            return at;
        }
    }
    return -1;
}

/* device=C:\DOS\NAME in [386Enh], unless a line loads it already */
static int add_device( const char *name )
{
    char value[PATHLEN], line[LINELEN];

    if ( device_line( name ) >= 0 ) {
        return 0;
    }
    path_join( value, opt.dosdir, name, sizeof( value ) );
    sfmt( line, sizeof( line ), "device=%s", value );
    lines_insert( &sys, ini_append_at( &sys, ini_make( &sys, "386Enh" ) ), line );
    sys_dirty = 1;
    return 1;
}

/* NET START in AUTOEXEC.BAT: the WfW network's real-mode start, which
   would load the card's old real-mode driver */
static void net_start_out( void )
{
    char name[16];
    const char *cmd;
    int i;

    if ( !auto_ok ) {
        return;
    }
    for ( i = 0; i < autoexec.n; i++ ) {
        cmd = bat_command( autoexec.line[i] );
        program_of( cmd, name, sizeof( name ), 0 );
        if ( str_icmp( name, "NET" ) ) {
            continue;
        }
        if ( !str_nicmp( bat_args( cmd ), "START", 5 ) ) {
            lines_rem( &autoexec, i );
            auto_dirty = 1;
        }
    }
}

/* PMDOS.386 as Windows for Workgroups' network card.  0 = it is (now or
   already), 1 = it can't be: PROTOCOL.INI is missing or names more than
   one card */
static int card_swap( void )
{
    char value[512], id[40], card[40], line[512 + 16];
    const char *val;
    int ns, at, cards = 0, card_at = -1, i, head, end;

    if ( same_file( ini_get( &sys, "386Enh", "netcard" ), "PMDOS.386" ) ) {
        return 0;
    }
    ns = ini_section( &proto, "network.setup" );
    if ( !have_proto || ns < 0 ) {
        return 1;
    }
    for ( at = ns; (at = ini_key( &proto, ns, "netcard", at + 1 )) >= 0; ) {
        cards++;
        card_at = at;
    }
    if ( cards != 1 ) {
        return 1;
    }
    val = ini_value( proto.line[card_at], "netcard" );
    field_of( val, 0, id, sizeof( id ) );           /* "tcm$elnk3"   */
    field_of( val, 2, card, sizeof( card ) );       /* "TCM$ELNK3"   */
    if ( !id[0] || !card[0] ) {
        return 1;
    }

    /* SYSTEM.INI */
    ini_set( &sys, "386Enh", "netcard", "PMDOS.386" );
    if ( ini_section( &sys, "network drivers" ) >= 0 ) {
        ini_set( &sys, "network drivers", "netcard", "PMDOS.386" );
        ini_set( &sys, "network drivers", "LoadRMDrivers", "No" );
    }
    at = device_line( "PMDOS.386" );
    if ( at >= 0 ) {
        lines_delete( &sys, at );
    }
    sys_dirty = 1;

    /* PROTOCOL.INI: the card is MS$PMDOS wherever it was the old one */
    lines_set( &proto, card_at, "netcard=ms$pmdos,1,MS$PMDOS,1" );
    end = ini_end( &proto, ns );
    for ( i = ns + 1; i < end; i++ ) {
        const char *v = skip_blanks( proto.line[i] );
        if ( !str_nicmp( v, "lana", 4 ) && (val = str_chr( v, '=' )) != NULL ) {
            char first[40];
            field_of( val + 1, 0, first, sizeof( first ) );
            if ( !str_icmp( first, id ) ) {
                /* the key, its '=' and the new list must all fit, or the
                   line stays as it is - as list_edit leaves a list */
                if ( list_edit( val + 1, NULL, 0, id, "ms$pmdos", value, sizeof( value ) ) &&
                     (int)(val - v) + 2 + str_len( value ) <= (int)sizeof( line ) ) {
                    str_cpyn( line, v, (int)(val - v) + 2 );    /* "lana0=" */
                    str_catn( line, value, sizeof( line ) );
                    lines_set( &proto, i, line );
                }
            }
        }
    }
    for ( i = 0; i < proto.n; i++ ) {
        val = ini_value( proto.line[i], "BINDINGS" );
        if ( val && list_edit( val, NULL, 0, card, "MS$PMDOS", value, sizeof( value ) ) ) {
            sfmt( line, sizeof( line ), "BINDINGS=%s", value );
            lines_set( &proto, i, line );
        }
    }
    /* the old card's section, and its card type's ([ELNK3] Adapters=) */
    ini_drop( &proto, card );
    for ( i = 0; i < proto.n; i++ ) {
        val = ini_value( proto.line[i], "Adapters" );
        if ( val && !str_icmp( val, card ) ) {
            for ( head = i; head > 0 && !is_header( proto.line[head] ); head-- ) {
            }
            if ( is_header( proto.line[head] ) ) {
                end = ini_end( &proto, head );
                while ( end > head ) {
                    lines_delete( &proto, --end );
                }
                i = head - 1;
            }
        }
    }
    if ( ini_section( &proto, "MS$PMDOS" ) < 0 ) {
        ini_set( &proto, "MS$PMDOS", "DriverName", "PMDOS$" );
    }
    if ( ini_section( &proto, "PMDOS" ) < 0 ) {
        ini_set( &proto, "PMDOS", "Adapters", "MS$PMDOS" );
    }
    proto_dirty = 1;
    net_start_out();
    return 0;
}

/* a VxD list of [386Enh] without TCP/IP-32's; the line goes when nothing
   is left of it */
static void drop_vxds( const char *key, const char *const *drop, int ndrop )
{
    char value[512], line[512 + 16];
    int head = ini_section( &sys, "386Enh" ), at = ini_key( &sys, head, key, 0 );

    if ( at < 0 || !list_edit( ini_value( sys.line[at], key ), drop, ndrop, NULL, NULL,
                               value, sizeof( value ) ) ) {
        return;
    }
    if ( value[0] ) {
        sfmt( line, sizeof( line ), "%s=%s", key, value );
        lines_set( &sys, at, line );
    } else {
        lines_delete( &sys, at );
    }
    sys_dirty = 1;
}

static void tcpip32_out( void )
{
    char item[40], id[40], sect[40];
    const char *val;
    int n, ns, i;

    drop_vxds( "netmisc", tcp_misc, 2 );
    drop_vxds( "transport", tcp_vxds, 5 );
    /* the bindings [MSTCP] names ([tcm$elnk30]), then its own sections */
    val = ini_get( &sys, "MSTCP", "Interfaces" );
    for ( n = 0; n < 8; n++ ) {
        field_of( val, n, item, sizeof( item ) );
        if ( item[0] ) {
            sys_dirty |= ini_drop( &sys, item );
            val = ini_get( &sys, "MSTCP", "Interfaces" );   /* the lines moved */
        }
    }
    sys_dirty |= ini_drop( &sys, "MSTCP" );
    sys_dirty |= ini_drop( &sys, "DNS" );
    sys_dirty |= ini_drop( &sys, "NBT" );

    /* PROTOCOL.INI: transport=tcpip-32r,MSTCP32, the lanas that name it
       and its section.  Lines go, so [network.setup] is looked up again
       for every one found. */
    for ( ;; ) {
        ns = ini_section( &proto, "network.setup" );
        for ( i = ns + 1; ns >= 0 && i < ini_end( &proto, ns ); i++ ) {
            val = ini_value( proto.line[i], "transport" );
            if ( !val ) {
                continue;
            }
            field_of( val, 0, id, sizeof( id ) );
            field_of( val, 1, sect, sizeof( sect ) );
            if ( !str_icmp( sect, "MSTCP32" ) || !str_nicmp( id, "tcpip", 5 ) ) {
                break;
            }
        }
        if ( ns < 0 || i >= ini_end( &proto, ns ) ) {
            break;
        }
        lines_delete( &proto, i );
        for ( n = ns + 1; n < ini_end( &proto, ns ); n++ ) {
            const char *v = skip_blanks( proto.line[n] );
            if ( !str_nicmp( v, "lana", 4 ) && str_chr( v, '=' ) ) {
                field_of( str_chr( v, '=' ) + 1, 2, item, sizeof( item ) );
                if ( !str_icmp( item, id ) ) {
                    lines_delete( &proto, n-- );
                }
            }
        }
        if ( sect[0] ) {
            ini_drop( &proto, sect );
        }
        proto_dirty = 1;
    }
    proto_dirty |= ini_drop( &proto, "MSTCP32" );
}

/* PMNET.DRV as Windows' network driver, or as WfW's second network */
static void pmnet_in( void )
{
    const char *net = ini_get( &sys, "boot", "network.drv" );
    const char *second = ini_get( &sys, "boot", "secondnet.drv" );
    const char *multi = ini_get( &sys, "Network", "multinet" );

    if ( same_file( net, "PMNET.DRV" ) || same_file( second, "PMNET.DRV" ) ) {
        copy_pmnet = 1;                 /* set up already: the file again */
        return;
    }
    if ( !net[0] ) {
        ini_set( &sys, "boot", "network.drv", "pmnet.drv" );
    } else if ( same_file( net, "WFWNET.DRV" ) && !second[0] &&
                (!multi[0] || !str_icmp( multi, "nonet" )) ) {
        ini_set( &sys, "boot", "secondnet.drv", "pmnet.drv" );
        ini_set( &sys, "Network", "multinet", "pmnet" );
    } else {
        noted( tx_wc_pmnet_no );        /* another network has the place */
        return;
    }
    sys_dirty = 1;
    copy_pmnet = 1;
    noted( tx_wc_pmnet );
}

/* nonzero when the file is PM-DOS's WINSOCK.DLL: its module description
   says so (CMD\NET\WINSOCK\MKWSK.CMD) */
static int ours( const char *path )
{
    static const char mark[] = "PM-DOS Windows Sockets";
    uint8_t *buf = (uint8_t *)xalloc( COPYBUF + 32 );
    uint16_t handle, done, have, keep = 0;
    int found = 0;
    unsigned int i;

    if ( plat_open( path, 0, &handle ) == 0 ) {
        while ( !found && plat_read( handle, buf + keep, COPYBUF, &done ) == 0 && done ) {
            have = (uint16_t)(keep + done);
            for ( i = 0; i + sizeof( mark ) - 1 <= have; i++ ) {
                if ( buf[i] == 'P' && mem_cmp( buf + i, mark, sizeof( mark ) - 1 ) == 0 ) {
                    found = 1;
                    break;
                }
            }
            keep = have < sizeof( mark ) ? have : sizeof( mark ) - 1;
            mem_cpy( buf, buf + have - keep, keep );
        }
        plat_close( handle );
    }
    xfree( buf );
    return found;
}

/* The changes, made to the three files in memory.  "plan" = only to list
   them (win.change). */
static void work_out( void )
{
    char path[PATHLEN];
    int card_done = 0;

    win.nchange = 0;
    sys_dirty = proto_dirty = auto_dirty = 0;
    copy_pmdos = copy_pmnet = copy_winsock = keep_winsock = 0;
    load_files();
    if ( !sys_ok ) {
        noted( tx_wc_sysbad );          /* and nothing else changes */
        return;
    }

    if ( opt.want_net && win.wfw_net ) {
        int was = same_file( ini_get( &sys, "386Enh", "netcard" ), "PMDOS.386" );
        if ( card_swap() == 0 ) {
            card_done = 1;
            copy_pmdos = 1;
            if ( !was ) {
                noted( tx_wc_card );
            }
        } else {
            noted( tx_wc_card_no );
        }
    }
    if ( !card_done && add_device( "PMDOS.386" ) ) {
        noted( tx_wc_pmdos );
    }
    if ( add_device( "UNDELETE.386" ) ) {
        noted( tx_wc_undel );
    }
    if ( opt.want_net ) {
        if ( win.tcpip32 ) {
            tcpip32_out();
            noted( tx_wc_tcpip );
        }
        pmnet_in();
        copy_winsock = 1;
        path_join( path, win.now, "WINSOCK.DLL", sizeof( path ) );
        if ( !file_there( win.now, "WINSOCK.DLL" ) ) {
            noted( tx_wc_winsock_new );
        } else if ( !ours( path ) ) {
            keep_winsock = 1;
            noted( tx_wc_winsock );
        }
    }
}

/* NAME.PMD beside the file, or NAME.PM1 to .PM9 when that is taken (a
   second run keeps the first copy, which is the file as it was before
   PM-DOS).  -> 0 and the name as it is now */
static int backup_name( const char *path, char *out, int max )
{
    char *dot, *slash;
    uint16_t attr;
    int n;

    for ( n = 0; n < 10; n++ ) {
        str_cpyn( out, path, max );
        dot = str_rchr( out, '.' );
        slash = str_rchr( out, '\\' );
        if ( dot == NULL || (slash && dot < slash) ) {
            dot = out + str_len( out );
        }
        *dot = 0;
        if ( n == 0 ) {
            str_catn( out, ".PMD", max );
        } else {
            char ext[8];
            sfmt( ext, sizeof( ext ), ".PM%d", n );
            str_catn( out, ext, max );
        }
        if ( plat_get_attr( out, &attr ) ) {
            return 0;
        }
    }
    return 1;
}

/* a kept copy's name, as PM-DOS will call it, for the last screen */
static void note_backup( const char *copy )
{
    if ( win.nbackup < 4 ) {
        str_cpyn( win.backup[win.nbackup], copy, PATHLEN );
        win.backup[win.nbackup][0] = tgt.final;
        win.nbackup++;
    }
}

/* The file kept as NAME.PMD, and in OLD_DOS.n when "for_undo" (Windows'
   own files - AUTOEXEC.BAT is already there, as AUTOEXEC.DAT), then the
   new one written */
static int keep_and_write( LINES *lines, const char *path, int for_undo )
{
    char copy[PATHLEN];

    if ( backup_name( path, copy, sizeof( copy ) ) || file_copy( path, copy ) ) {
        return 1;
    }
    if ( for_undo ) {
        undo_keep( path );
    }
    note_backup( copy );
    return lines_write( lines, path );
}

/* one of the Windows support's files, from the PM-DOS directory into
   Windows' */
static int put_in_windows( const char *name )
{
    char from[PATHLEN], to[PATHLEN];

    str_cpyn( from, opt.dosdir, sizeof( from ) );
    from[0] = (char)('A' + tgt.drive);
    path_join( from, from, name, sizeof( from ) );
    path_join( to, win.now, name, sizeof( to ) );
    plat_set_attr( to, 0 );
    return file_copy( from, to );
}

void win_plan( void )
{
    if ( !win.found ) {
        win.nchange = 0;
        return;
    }
    work_out();
    free_files();
}

int win_apply( void )
{
    char path[PATHLEN];
    int rc = 0;

    if ( !win.found ) {
        return 1;
    }
    work_out();
    win.nbackup = 0;
    if ( keep_winsock ) {
        char copy[PATHLEN];
        path_join( path, win.now, "WINSOCK.DLL", sizeof( path ) );
        undo_keep( path );
        /* someone else's DLL is never written over: kept, or left */
        plat_set_attr( path, 0 );
        if ( backup_name( path, copy, sizeof( copy ) ) == 0 && plat_rename( path, copy ) == 0 ) {
            note_backup( copy );
        } else {
            copy_winsock = 0;
            rc = 1;
        }
    }
    if ( copy_pmdos ) {
        rc |= put_in_windows( "PMDOS.386" );
    }
    if ( copy_pmnet ) {
        rc |= put_in_windows( "PMNET.DRV" );
    }
    if ( copy_winsock ) {
        rc |= put_in_windows( "WINSOCK.DLL" );
    }
    if ( sys_dirty ) {
        path_join( path, win.now, "SYSTEM.INI", sizeof( path ) );
        rc |= keep_and_write( &sys, path, 1 );
    }
    if ( proto_dirty && have_proto ) {
        path_join( path, win.now, "PROTOCOL.INI", sizeof( path ) );
        rc |= keep_and_write( &proto, path, 1 );
    }
    if ( auto_dirty ) {
        sfmt( path, sizeof( path ), "%c:\\AUTOEXEC.BAT", 'A' + tgt.drive );
        rc |= keep_and_write( &autoexec, path, 0 );
    }
    free_files();
    plat_flush();
    return rc;
}

/* UNINSTAL.DAT's lines for what win_apply will do, as win_plan found it:
   del= for the files it puts in Windows' directory, put= for the ones it
   changes, which undo_keep copies into OLD_DOS.n first.  AUTOEXEC.BAT
   needs none: Uninstall puts the old one back anyway. */
void win_undo_lines( char *dat, uint16_t size )
{
    static const char *const added[] = { "PMDOS.386", "PMNET.DRV", "WINSOCK.DLL" };
    char line[PATHLEN * 2 + 8], path[PATHLEN];
    int flags[3], i;

    if ( !win.found ) {
        return;
    }
    flags[0] = copy_pmdos;
    flags[1] = copy_pmnet;
    flags[2] = copy_winsock;
    for ( i = 0; i < 3; i++ ) {
        if ( flags[i] ) {
            path_join( path, win.dir, added[i], sizeof( path ) );
            sfmt( line, sizeof( line ), "del=%s\r\n", path );
            str_catn( dat, line, size );
        }
    }
    if ( keep_winsock ) {
        path_join( path, win.dir, "WINSOCK.DLL", sizeof( path ) );
        sfmt( line, sizeof( line ), "put=WINSOCK.DLL,%s\r\n", path );
        str_catn( dat, line, size );
    }
    if ( sys_dirty ) {
        path_join( path, win.dir, "SYSTEM.INI", sizeof( path ) );
        sfmt( line, sizeof( line ), "put=SYSTEM.INI,%s\r\n", path );
        str_catn( dat, line, size );
    }
    if ( proto_dirty && have_proto ) {
        path_join( path, win.dir, "PROTOCOL.INI", sizeof( path ) );
        sfmt( line, sizeof( line ), "put=PROTOCOL.INI,%s\r\n", path );
        str_catn( dat, line, size );
    }
}
