/*
 * MAIN.C - Setup, from the first screen to the restart.
 *
 * THE ORDER IS 6.22 SETUP'S: the welcome; the hard disk made ready if
 * it needs to be (the unallocated space set up and the machine
 * restarted, or the drive formatted); the system settings; the
 * directory; the copying; "remove the disks"; "Setup complete" and a
 * restart.  An upgrade of another DOS adds what 6.x's Upgrade added -
 * a last question before anything changes, and the Uninstall disk.
 *
 * WHAT IS PM-DOS'S OWN:
 *   - the 32-bit half, which is the one a machine started from the
 *     Setup disk runs, can leave Setup for the prompt to change the
 *     partitions with FDISK whenever the disk has partitions already,
 *     and it installs on a FAT drive with nothing on it;
 *   - a PM-DOS already on the disk is upgraded, or reinstalled over when
 *     it is the same version (tgt.pmver);
 *   - the system files go in the root and everything else in the DOS
 *     directory, with SHELL= saying where (see CFG.C); a reinstall puts
 *     them where the installed CMD.EXE is, even the root (CFG.C pm_dir),
 *     and with no CMD.EXE found makes the directory and names it in
 *     CONFIG.SYS and AUTOEXEC.BAT;
 *   - two optional parts, chosen on a page of their own as 6.22 chose its
 *     programs: Networking, and the Windows support, which is offered
 *     only when Windows is on the drive.  Setup then offers to change
 *     Windows' settings (WINCFG.C).  SETUP /W adds the Windows support
 *     later, to a PM-DOS that is installed, and offers the same;
 *   - a drive with disk compression on it, or on another drive, is not
 *     upgraded: the 32-bit half offers to format drive C: and install
 *     PM-DOS on the empty drive instead.
 *
 * WHAT IS LEFT OUT: 6.22's F5 and /B (no monochrome screens on PM-DOS;
 * /B is still taken, so old batch files run), /E (its Windows programs;
 * /W is PM-DOS's own), DriveSpace.
 */
#include "setup.h"
#include "text.h"

CHOICES opt;
static char title[64];
#if HALF32
static int  made_partition;             /* Setup made it this run, or the */
                                        /* run before the restart         */
#endif
static int  undo_made;                  /* the Uninstall disk was made    */

const char *setup_title( void )
{
    return title;
}

void leave( int code )
{
    scr_close();
    plat_exit( code );
}

void fatal( const char *text )
{
    ui_notice( tx_cannot_title, text, A_BAR, tx_keys_e );
    leave( 1 );
}

/* a line before the screen opens, and out */
static void say_and_go( const char *text )
{
    plat_line( text );
    plat_exit( 1 );
}

/* the box 6.22 called Setup Cannot Continue, and out */
static void cannot_text( const char *text )
{
    static const int keys[] = { K_ENTER, 0 };
    DLG dlg;

    dlg_start( &dlg, tx_cannot_title, 52 );
    dlg_blank( &dlg );
    dlg_para( &dlg, text );
    dlg_blank( &dlg );
    dlg_bullet( &dlg, tx_leave_enter );
    dlg_blank( &dlg );
    dlg_run( &dlg, A_BAR, tx_keys_e, keys, 0 );
    leave( 1 );
}

/* the same, the text naming the drive (%c) */
static void cannot( const char *fmt )
{
    char text[300];

    sfmt( text, sizeof( text ), fmt, 'A' + (tgt.drive >= 0 ? tgt.drive : 2) );
    cannot_text( text );
}

static void restart( void )
{
    if ( plat_getenv( "SETUPNOBOOT" ) ) {
        leave( 98 );                    /* the test rigs restart it */
    }
    scr_close();
    plat_flush();
    plat_restart();
}

/* ------------------------------------------------------------------ */
/* the first screen                                                    */
/* ------------------------------------------------------------------ */

static int floppy_confirm( void )
{
    static const int keys[] = { K_ENTER, K_ESC, 0 };
    DLG dlg;
    int key;

    for ( ;; ) {
        dlg_start( &dlg, tx_fl_confirm_title, 52 );
        dlg_blank( &dlg );
        dlg_para( &dlg, tx_fl_confirm );
        dlg_blank( &dlg );
        dlg_bullet( &dlg, tx_fl_confirm_enter );
        dlg_blank( &dlg );
        dlg_bullet( &dlg, tx_fl_confirm_esc );
        dlg_blank( &dlg );
        key = dlg_run( &dlg, A_BAR, tx_keys_ehxp, keys, 1 );
        if ( key == K_F1 ) {
            ui_help( tx_h_flconfirm, tx_h_flconfirm_text );
            continue;
        }
        return key == K_ENTER;
    }
}

/* 1 = the hard disk, 2 = a floppy (F7) */
static int welcome( void )
{
    char line[100];
    int row, key;

    for ( ;; ) {
        scr_desk( title );
        scr_para( 4, tx_wel_1 );
        sfmt( line, sizeof( line ), tx_wel_2, inf.version );
        row = 6 + scr_para( 6, line ) + 1;
        row += scr_bullet( row, tx_wel_enter ) + 1;
        row += scr_bullet( row, tx_wel_f1 ) + 1;
        row += scr_bullet( row, tx_wel_f3 ) + 1;
        row += scr_note( row, tx_note, tx_wel_note ) + 1;
        scr_para( row, tx_wel_last );
        scr_status( tx_keys_welcome, NULL );
        key = key_get();
        switch ( key ) {
        case K_ENTER:
            return 1;
        case K_F1:
            ui_help( tx_h_using, tx_h_using_text );
            break;
        case K_F3:
            ui_exit_box();
            break;
        case K_F7:
            if ( floppy_confirm() ) {
                return 2;
            }
            break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* the pages that are a paragraph or two and a short list              */
/* ------------------------------------------------------------------ */

/* The text from row 4, the list one row below it, the two lines about
   the keys one row below that.  -> the item chosen */
static int choice_page( const char *para1, const char *para2,
                        const char **items, int count,
                        const char *keys, const char *help_head,
                        const char *help_text )
{
    LIST list;
    int row;

    scr_desk( title );
    row = 4 + scr_para( 4, para1 ) + 1;
    if ( para2 ) {
        row += scr_para( row, para2 ) + 1;
    }
    mem_set( &list, 0, sizeof( list ) );
    list.top = row;
    list.rows = count;
    list.items = items;
    list.count = count;
    list.sel = 0;
    list.first = 0;
    list.flags = LS_NOESC;
    list.help_head = help_head;
    list.help_text = help_text;
    row += count + 3;
    scr_para( row, tx_list_accept );
    scr_para( row + 1, tx_list_change );
    scr_status( keys, NULL );
    return ui_list( &list );
}

#if HALF32
/* The partitioning and the format, the 32-bit half's alone (PLAT.H) */

/* the restart after the partition is written */
static void restart_box( void )
{
    static const int keys[] = { K_ENTER, 0 };
    DLG dlg;

    dlg_start( &dlg, "", 44 );
    dlg_blank( &dlg );
    dlg_center( &dlg, tx_restart_1 );
    dlg_center( &dlg, src_removable ? tx_restart_2 : tx_restart_2x );
    dlg_blank( &dlg );
    dlg_bullet( &dlg, tx_restart_go );
    dlg_blank( &dlg );
    dlg_run( &dlg, A_NOTE, tx_keys_e, keys, 0 );
    restart();
}

static void format_progress( uint32_t done, uint32_t total )
{
    static int last = -1;
    char line1[40], line2[40];
    int pct = total ? (int)(done / (total / 100 + 1)) : 0;
    DLG dlg;

    if ( done >= total ) {
        pct = 100;
    }
    if ( pct == last ) {
        return;
    }
    last = pct;
    sfmt( line1, sizeof( line1 ), tx_fmt_drive, 'A' + tgt.drive );
    sfmt( line2, sizeof( line2 ), tx_fmt_pct, pct );
    /* one length, so the two lines start in one column */
    while ( str_len( line1 ) < str_len( line2 ) ) {
        str_catn( line1, " ", sizeof( line1 ) );
    }
    dlg_start( &dlg, "", 30 );
    dlg_blank( &dlg );
    dlg_center( &dlg, line1 );
    dlg_center( &dlg, line2 );
    dlg_blank( &dlg );
    dlg_draw( &dlg, A_NOTE );
    scr_flush();
}

static void format_drive( void )
{
    scr_desk( title );
    scr_para( 4, tx_fmt_head );
    scr_para( 6, tx_fmt_text );
    scr_status( "", NULL );
    format_progress( 0, 1 );
    if ( disk_format( format_progress ) ) {
        cannot( tx_cant_format );
    }
}
#endif

/* "1,234 KB", or "1,234 MB" from ten megabytes up */
static void size_text( char *buf, int max, uint32_t kb )
{
    if ( kb >= 10240ul ) {
        sfmt( buf, max, "%,lu MB", kb / 1024 );
    } else {
        sfmt( buf, max, "%,lu KB", kb );
    }
}

/* "0.70" -> major*256+minor, the form of tgt.pmver */
static uint16_t version_number( const char *text )
{
    const char *end;
    uint32_t major = parse_u32( text, &end ), minor = 0;

    if ( *end == '.' ) {
        minor = parse_u32( end + 1, (const char **)0 );
    }
    return (uint16_t)((major << 8) | (minor & 0xFF));
}

/* the name of a kind of disk compression, for the screens */
static const char *packed_name( int kind )
{
    switch ( kind ) {
    case PK_DBLSPACE:   return "DoubleSpace";
    case PK_DRVSPACE:   return "DriveSpace";
    case PK_STACKER:    return "Stacker";
    case PK_SUPERSTOR:  return "SuperStor";
    }
    return "";
}

/* "Drive D: is compressed with Stacker ...": what was found, where.  The
   texts take the drive it was found on, the program's name (the named
   ones), and drive C: */
static void packed_text( char *text, int max )
{
    int here = tgt.packed_drive == tgt.drive;
    char packed = (char)('A' + tgt.packed_drive), target = (char)('A' + tgt.drive);

    if ( tgt.packed == PK_OTHER ) {
        sfmt( text, max, here ? tx_pk_other : tx_pk_other_x, packed, target );
    } else {
        sfmt( text, max, here ? tx_pk_named : tx_pk_named_x, packed,
              packed_name( tgt.packed ), target );
    }
}

/* Disk compression on drive C: or another drive: no upgrade.  The 32-bit
   half offers to format drive C: and install PM-DOS on the empty drive;
   the 16-bit half, which runs from that drive, says how. */
static void packed_page( void )
{
#if !HALF32
    char para[400];

    packed_text( para, sizeof( para ) );
    str_catn( para, " ", sizeof( para ) );
    str_catn( para, tx_pk_16, sizeof( para ) );
    cannot_text( para );
#else
    static const int keys[] = { 'Y', 'y', K_ESC, 0 };
    const char *items[2];
    char para[400], para2[300], item0[60];
    DLG dlg;
    int key;

    packed_text( para, sizeof( para ) );
    sfmt( para2, sizeof( para2 ), tx_pk_2, 'A' + tgt.drive, 'A' + tgt.drive );
    sfmt( item0, sizeof( item0 ), tx_pk_item, 'A' + tgt.drive );
    items[0] = item0;
    items[1] = tx_item_exit;
    for ( ;; ) {
        if ( choice_page( para, para2, items, 2, tx_keys_ehx, tx_h_pk, tx_h_pk_text ) != 0 ) {
            leave( 2 );
        }
        sfmt( para2, sizeof( para2 ), tx_pk_sure, 'A' + tgt.drive );
        dlg_start( &dlg, tx_pk_sure_title, 50 );
        dlg_blank( &dlg );
        dlg_para( &dlg, para2 );
        dlg_blank( &dlg );
        sfmt( item0, sizeof( item0 ), tx_pk_sure_y, 'A' + tgt.drive );
        dlg_bullet( &dlg, item0 );
        dlg_blank( &dlg );
        dlg_bullet( &dlg, tx_pk_sure_esc );
        dlg_blank( &dlg );
        key = dlg_run( &dlg, A_BAR, tx_keys_pk_sure, keys, 1 );
        if ( key == 'Y' || key == 'y' ) {
            break;
        }
        /* ESC: the page again, its text as it was */
        sfmt( para2, sizeof( para2 ), tx_pk_2, 'A' + tgt.drive, 'A' + tgt.drive );
        sfmt( item0, sizeof( item0 ), tx_pk_item, 'A' + tgt.drive );
    }
    format_drive();
    tgt.packed = PK_NONE;
#endif
}

/* The second item of the upgrade and reinstall pages: the 32-bit half
   can leave for FDISK, the 16-bit half only leave */
#if HALF32
#define ITEM_LEAVE      tx_item_fdisk
#else
#define ITEM_LEAVE      tx_item_exit
#endif

/* The system on drive C:, upgraded or reinstalled over: its country and
   keyboard are the settings' defaults, and its directory is where the
   files go - for a PM-DOS, where its CMD.EXE is (CFG.C pm_dir).  A
   PM-DOS whose CMD.EXE Setup can't find gets the directory made, and
   named in CONFIG.SYS and AUTOEXEC.BAT (opt.new_dir) */
static void current_system( void )
{
    cfg_read_current();
    if ( tgt.olddir[0] ) {
        str_cpyn( opt.dosdir, tgt.olddir, sizeof( opt.dosdir ) );
    }
    opt.new_dir = tgt.state == TG_PMDOS && !tgt.cmd_found;
}

/* Get drive C: ready, or decide it is.  Comes back when the settings
   are next; restarts or leaves otherwise. */
static void prepare_disk( void )
{
    const char *items[2];
    char item0[70], para[400];

    ui_working( tx_checking );
    disk_examine();

    /* compression first: the drive is formatted (TG_BLANK), or Setup
       leaves */
    if ( tgt.packed != PK_NONE && (tgt.state == TG_BLANK || tgt.state == TG_MSDOS ||
                                   tgt.state == TG_PMDOS || tgt.state == TG_WIN9X) ) {
        packed_page();
    }

    switch ( tgt.state ) {
#if !HALF32
    /* the 16-bit half installs over a DOS that runs, or on a drive that
       DOS formatted and holds no system */
    case TG_NODISK:
    case TG_EMPTY:
    case TG_FREE:
    case TG_FULL:
    case TG_RAW:
        cannot( tx_cant_nodos );
        break;
    case TG_BLANK:
        break;
#else
    case TG_NODISK:
        cannot( tx_cant_nodisk );
        break;
    case TG_EMPTY:
    case TG_FREE:
        items[0] = tx_unal_item;
        items[1] = tgt.state == TG_EMPTY ? tx_item_exit : tx_item_fdisk;
        if ( choice_page( tx_unal_1, tx_unal_2, items, 2, tx_keys_ehx,
                          tx_h_unal, tx_h_unal_text ) != 0 ) {
            leave( 2 );
        }
        if ( disk_partition() ) {
            cannot( tx_cant_part );
        }
        restart_box();
        break;
    case TG_FULL:
        cannot( tx_cant_full );
        break;
    case TG_RAW:
        made_partition = disk_marked();
        if ( !made_partition ) {
            sfmt( para, sizeof( para ), tx_raw_1, 'A' + tgt.drive );
            sfmt( item0, sizeof( item0 ), tx_raw_item, 'A' + tgt.drive );
            items[0] = item0;
            items[1] = tx_item_exit;
            if ( choice_page( para, NULL, items, 2, tx_keys_ehx,
                              tx_h_raw, tx_h_raw_text ) != 0 ) {
                leave( 2 );
            }
        }
        format_drive();
        break;
    case TG_BLANK: {
        char free_text[24];
        size_text( free_text, sizeof( free_text ), tgt.free_kb );
        sfmt( para, sizeof( para ), tx_inst_1, 'A' + tgt.drive, free_text );
        sfmt( item0, sizeof( item0 ), tx_inst_item, 'A' + tgt.drive );
        items[0] = item0;
        items[1] = tx_item_fdisk;
        if ( choice_page( para, tx_inst_2, items, 2, tx_keys_ehx,
                          tx_h_inst, tx_h_inst_text ) != 0 ) {
            leave( 2 );
        }
        break;
    }
#endif
    case TG_MSDOS: {
        char para2[300];
        current_system();
        sfmt( para, sizeof( para ), tx_upg_1, tgt.sysname, 'A' + tgt.drive );
        sfmt( para2, sizeof( para2 ), opt.no_uninstall ? tx_upg_2g : tx_upg_2,
              "OLD_DOS" );
        sfmt( item0, sizeof( item0 ), tx_upg_item, tgt.sysname );
        items[0] = item0;
        items[1] = ITEM_LEAVE;
        if ( choice_page( para, para2, items, 2, tx_keys_ehx,
                          tx_h_upg, tx_h_upg_text ) != 0 ) {
            leave( 2 );
        }
        opt.upgrade = 1;
        break;
    }
    case TG_PMDOS: {
        /* an older PM-DOS is upgraded, the same one reinstalled */
        uint16_t mine = version_number( inf.version );
        int up = tgt.pmver < mine, len;
        char was[8];

        current_system();
        sfmt( was, sizeof( was ), "%u.%02u", tgt.pmver >> 8, tgt.pmver & 0xFF );
        if ( tgt.pmver == 0 ) {
            sfmt( para, sizeof( para ), tx_up_old, 'A' + tgt.drive, inf.version );
        } else if ( up ) {
            sfmt( para, sizeof( para ), tx_up_1, was, 'A' + tgt.drive, inf.version );
        } else if ( tgt.pmver > mine ) {
            sfmt( para, sizeof( para ), tx_re_newer, was, 'A' + tgt.drive );
        } else {
            sfmt( para, sizeof( para ), tx_re_1, 'A' + tgt.drive );
        }
        str_catn( para, " ", sizeof( para ) );
        len = str_len( para );
        if ( opt.new_dir ) {
            sfmt( para + len, sizeof( para ) - len, tx_re_nocmd, 'A' + tgt.drive, opt.dosdir );
        } else {
            str_catn( para, tx_re_keep, sizeof( para ) );
        }
        items[0] = up ? tx_up_item : tgt.pmver > mine ? tx_re_newer_item : tx_re_item;
        items[1] = ITEM_LEAVE;
        if ( choice_page( para, NULL, items, 2, tx_keys_ehx,
                          up ? tx_h_up : tx_h_re, up ? tx_h_up_text : tx_h_re_text ) != 0 ) {
            leave( 2 );
        }
        opt.upgrade = 1;
        break;
    }
    case TG_WIN9X:
        cannot( tx_cant_win9x );
        break;
    default:
        cannot( tx_cant_foreign );
        break;
    }
}

/* ------------------------------------------------------------------ */
/* the settings                                                        */
/* ------------------------------------------------------------------ */

/* "10/24/26" in the country's order and separator */
static void date_text( char *buf, int max, int y, int m, int d )
{
    const COUNTRYDEF *c = opt.country;
    char sep = c ? c->date_sep : '/';
    int order = c ? c->date_order : 0;

    y %= 100;
    if ( order == 1 ) {
        sfmt( buf, max, "%02d%c%02d%c%02d", d, sep, m, sep, y );
    } else if ( order == 2 ) {
        sfmt( buf, max, "%02d%c%02d%c%02d", y, sep, m, sep, d );
    } else {
        sfmt( buf, max, "%02d%c%02d%c%02d", m, sep, d, sep, y );
    }
}

static void date_form( char *buf, int max )
{
    const COUNTRYDEF *c = opt.country;
    char sep = c ? c->date_sep : '/';
    int order = c ? c->date_order : 0;

    if ( order == 1 ) {
        sfmt( buf, max, "dd%cmm%cyy", sep, sep );
    } else if ( order == 2 ) {
        sfmt( buf, max, "yy%cmm%cdd", sep, sep );
    } else {
        sfmt( buf, max, "mm%cdd%cyy", sep, sep );
    }
}

static void time_text( char *buf, int max, int h, int mi )
{
    sfmt( buf, max, "%02d%c%02d", h, opt.country ? opt.country->time_sep : ':', mi );
}

/* three numbers, whatever separates them */
static int numbers( const char *text, int *val, int count )
{
    int n = 0;
    const char *end;

    while ( *text && n < count ) {
        if ( *text >= '0' && *text <= '9' ) {
            val[n++] = (int)parse_u32( text, &end );
            text = end;
        } else {
            text++;
        }
    }
    return n;
}

static int parse_date( const char *text )
{
    int v[3], y, m, d, order = opt.country ? opt.country->date_order : 0;
    static const uint8_t days[] = { 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

    if ( numbers( text, v, 3 ) != 3 ) {
        return 1;
    }
    if ( order == 1 ) {
        d = v[0]; m = v[1]; y = v[2];
    } else if ( order == 2 ) {
        y = v[0]; m = v[1]; d = v[2];
    } else {
        m = v[0]; d = v[1]; y = v[2];
    }
    if ( y < 100 ) {
        y += y >= 80 ? 1900 : 2000;
    }
    if ( y < 1980 || y > 2079 || m < 1 || m > 12 || d < 1 || d > days[m - 1] ||
         (m == 2 && d == 29 && (y % 4)) ) {
        return 1;
    }
    opt.year = y;
    opt.month = m;
    opt.day = d;
    return 0;
}

static int parse_time( const char *text )
{
    int v[2];

    if ( numbers( text, v, 2 ) != 2 || v[0] > 23 || v[1] > 59 ) {
        return 1;
    }
    opt.hour = v[0];
    opt.minute = v[1];
    return 0;
}

static void bad_value( const char *title_text, const char *fmt, const char *form )
{
    char text[100];

    sfmt( text, sizeof( text ), fmt, form );
    ui_notice( title_text, text, A_BAR, tx_keys_ex );
}

static void date_time_page( void )
{
    char date[12], time[8], form[12], help[300];
    FIELD fld;
    int which = 0, key, y, m, d, h, mi;

    date_text( date, sizeof( date ), opt.year, opt.month, opt.day );
    time_text( time, sizeof( time ), opt.hour, opt.minute );
    for ( ;; ) {
        scr_desk( title );
        scr_para( 4, tx_dt_1 );
        scr_box( 6, 10, 9, 35, A_DESK, NULL );
        scr_put( 7, 12, A_DESK, tx_dt_date );
        scr_put( 8, 12, A_DESK, tx_dt_time );
        scr_put( 7, 25, A_DESK, date );
        scr_put( 8, 25, A_DESK, time );
        scr_para( 11, tx_dt_2 );
        scr_para( 13, tx_dt_3 );
        scr_status( tx_keys_ehxp, NULL );
        mem_set( &fld, 0, sizeof( fld ) );
        fld.row = which ? 8 : 7;
        fld.col = 25;
        fld.width = which ? 5 : 8;
        fld.buf = which ? time : date;
        fld.max = which ? 6 : 9;
        fld.pos = -1;
        fld.accept = "0123456789/-.:";
        key = ui_field( &fld );
        switch ( key ) {
        case K_UP:
        case K_DOWN:
            which = !which;
            break;
        case K_ESC:
            return;
        case K_F1:
            if ( which ) {
                char sep[2];
                sep[0] = opt.country ? opt.country->time_sep : ':';
                sep[1] = 0;
                sfmt( help, sizeof( help ), tx_h_time_text, sep, sep[0] );
                ui_help( tx_h_time, help );
            } else {
                date_form( form, sizeof( form ) );
                sfmt( help, sizeof( help ), tx_h_date_text, form );
                ui_help( tx_h_date, help );
            }
            break;
        case K_F3:
            ui_exit_box();
            break;
        case K_ENTER:
            y = opt.year; m = opt.month; d = opt.day; h = opt.hour; mi = opt.minute;
            if ( parse_date( date ) ) {
                date_form( form, sizeof( form ) );
                bad_value( tx_baddate_title, tx_baddate, form );
                which = 0;
                break;
            }
            if ( parse_time( time ) ) {
                opt.year = y; opt.month = m; opt.day = d;
                time_text( form, sizeof( form ), 0, 0 );
                form[0] = form[1] = 'h';
                form[3] = form[4] = 'm';
                bad_value( tx_badtime_title, tx_badtime, form );
                which = 1;
                break;
            }
            if ( opt.year != y || opt.month != m || opt.day != d ) {
                plat_set_date( opt.year, opt.month, opt.day );
            }
            if ( opt.hour != h || opt.minute != mi ) {
                plat_set_time( opt.hour, opt.minute );
            }
            (void)mi;
            return;
        }
    }
}

static int shares_page( const uint16_t *one, int n1, const uint16_t *two, int n2 )
{
    int i, j;

    for ( i = 0; i < n1; i++ ) {
        for ( j = 0; j < n2; j++ ) {
            if ( one[i] == two[j] ) {
                return 1;
            }
        }
    }
    return 0;
}

/* the country list, or the keyboard list */
static void nls_page( int keyboards )
{
    const char **names;
    LIST list;
    int count = keyboards ? inf.nkeyboards : inf.ncountries, i, pick;

    names = (const char **)xalloc( sizeof( char * ) * (uint32_t)count );
    mem_set( &list, 0, sizeof( list ) );
    for ( i = 0; i < count; i++ ) {
        names[i] = keyboards ? inf.keyboard[i].name : inf.country[i].name;
        if ( keyboards ? &inf.keyboard[i] == opt.keyboard : &inf.country[i] == opt.country ) {
            list.sel = i;
        }
    }
    list.first = -1;
    for ( ;; ) {
        scr_desk( title );
        scr_para( 4, keyboards ? tx_kb_1 : tx_ctry_1 );
        scr_para( 18, tx_list_accept );
        scr_para( 19, tx_list_change );
        scr_status( tx_keys_ehxp, NULL );
        list.top = 7;
        list.rows = count < 8 ? count : 8;
        list.items = names;
        list.count = count;
        list.help_head = keyboards ? tx_h_kb : tx_h_ctry;
        list.help_text = keyboards ? tx_h_kb_text : tx_h_ctry_text;
        pick = ui_list( &list );
        if ( pick < 0 ) {
            break;
        }
        if ( keyboards ) {
            const KEYBDEF *kb = &inf.keyboard[pick];
            if ( opt.country && !shares_page( kb->page, kb->npages,
                                              opt.country->page, opt.country->npages ) ) {
                ui_notice( tx_cp_title, tx_cp_kb, A_NOTE, tx_keys_e );
                continue;
            }
            opt.keyboard = kb;
        } else {
            const COUNTRYDEF *ctry = &inf.country[pick];
            if ( opt.keyboard && !shares_page( ctry->page, ctry->npages,
                                               opt.keyboard->page, opt.keyboard->npages ) ) {
                ui_notice( tx_cp_title, tx_cp_ctry, A_NOTE, tx_keys_e );
                continue;
            }
            opt.country = ctry;
        }
        break;
    }
    xfree( (void *)names );
}

static void floppy_drive_page( void )
{
    static char item_a[12], item_b[12];
    const char *items[2];
    LIST list;
    int count = 1, pick;

    sfmt( item_a, sizeof( item_a ), tx_fl_drive_item, 'A' );
    sfmt( item_b, sizeof( item_b ), tx_fl_drive_item, 'B' );
    items[0] = item_a;
    items[1] = item_b;
    if ( plat_fd_type( 1 ) != FDT_NONE ) {
        count = 2;
    }
    mem_set( &list, 0, sizeof( list ) );
    scr_desk( title );
    scr_para( 4, tx_fl_drive_1 );
    scr_status( tx_keys_ehxp, NULL );
    list.top = 6;
    list.rows = count;
    list.items = items;
    list.count = count;
    list.sel = floppy_drive();
    list.help_head = tx_h_fldrive;
    list.help_text = tx_h_fldrive_text;
    pick = ui_list( &list );
    if ( pick >= 0 ) {
        floppy_target( pick );
    }
}

/* The settings page: the highlight starts on "The settings are
   correct." and goes back there after every choice, as in 6.22. */
static void settings( int floppy )
{
    static char line[4][70];
    const char *items[5];
    char value[40];
    LIST list;
    int count, pick, changed = 0;
    const COUNTRYDEF *was_country = opt.country;
    const KEYBDEF *was_keyboard = opt.keyboard;

    for ( ;; ) {
        plat_get_date( &opt.year, &opt.month, &opt.day );
        plat_get_time( &opt.hour, &opt.minute );
        date_text( value, sizeof( value ), opt.year, opt.month, opt.day );
        sfmt( line[0], sizeof( line[0] ), "%-18s%s  ", tx_set_date, value );
        time_text( value, sizeof( value ), opt.hour, opt.minute );
        str_catn( line[0], value, sizeof( line[0] ) );
        if ( floppy ) {
            sfmt( line[1], sizeof( line[1] ), "%-18s%c:\\", tx_set_to, 'A' + floppy_drive() );
            items[0] = line[0];
            items[1] = line[1];
            items[2] = "";
            items[3] = tx_set_ok;
            count = 4;
        } else {
            sfmt( line[1], sizeof( line[1] ), "%-18s%s", tx_set_country,
                  opt.country ? opt.country->name : "" );
            sfmt( line[2], sizeof( line[2] ), "%-18s%s", tx_set_keyb,
                  opt.keyboard ? opt.keyboard->name : "" );
            items[0] = line[0];
            items[1] = line[1];
            items[2] = line[2];
            items[3] = "";
            items[4] = tx_set_ok;
            count = 5;
        }
        scr_desk( title );
        scr_para( 4, tx_set_1 );
        scr_para( 6 + count + 2, tx_set_2 );
        scr_para( 6 + count + 4, tx_set_3 );
        scr_status( tx_keys_ehx, NULL );
        mem_set( &list, 0, sizeof( list ) );
        list.top = 6;
        list.rows = count;
        list.items = items;
        list.count = count;
        list.sel = count - 1;
        list.first = 0;
        list.flags = LS_NOESC;
        list.help_head = floppy ? tx_h_flset : tx_h_set;
        list.help_text = floppy ? tx_h_flset_text : tx_h_set_text;
        pick = ui_list( &list );
        if ( pick == count - 1 ) {
            break;
        }
        if ( pick == 0 ) {
            date_time_page();
        } else if ( floppy ) {
            floppy_drive_page();
        } else if ( pick == 1 ) {
            nls_page( 0 );
        } else if ( pick == 2 ) {
            nls_page( 1 );
        }
    }
    changed = opt.country != was_country || opt.keyboard != was_keyboard;
    opt.nls_changed = changed;
}

/* ------------------------------------------------------------------ */
/* the directory                                                       */
/* ------------------------------------------------------------------ */

/* every level of it; 0 = it is there */
/* The directories make_dir made, as PM-DOS will name them, shallowest
   first: an Uninstall takes away the ones it leaves empty */
char made_dirs[MADE_DIRS][PATHLEN];
int  nmade_dirs;

static int make_dir( const char *final_path )
{
    char path[PATHLEN];
    uint16_t attr;
    int i;

    str_cpyn( path, final_path, sizeof( path ) );
    path[0] = (char)('A' + tgt.drive);
    for ( i = 3; ; i++ ) {
        if ( path[i] == '\\' || path[i] == 0 ) {
            char keep = path[i];
            path[i] = 0;
            if ( plat_get_attr( path, &attr ) ) {
                if ( plat_mkdir( path ) ) {
                    return 1;
                }
                if ( nmade_dirs < MADE_DIRS ) {      /* for Uninstall */
                    str_cpyn( made_dirs[nmade_dirs], final_path, i + 1 );
                    nmade_dirs++;
                }
            } else if ( !(attr & FA_DIR) ) {
                return 1;
            }
            path[i] = keep;
            if ( keep == 0 ) {
                return 0;
            }
        }
    }
}

static void directory_page( void )
{
    static const int keys[] = { K_ENTER, 0 };
    char path[PATHLEN], text[120];
    FIELD fld;
    DLG dlg;
    int key;

    str_cpyn( path, opt.dosdir, sizeof( path ) );
    mem_set( &fld, 0, sizeof( fld ) );
    fld.pos = -1;
    for ( ;; ) {
        scr_desk( title );
        scr_para( 4, tx_dir_1 );
        scr_para( 9, tx_dir_2 );
        scr_para( 11, tx_dir_3 );
        scr_status( tx_keys_ehx, NULL );
        fld.row = 7;
        fld.col = 10;
        fld.width = DIRFIELD;
        fld.buf = path;
        fld.max = DIRFIELD + 1;
        fld.fixed = 3;
        key = ui_field( &fld );
        if ( key == K_F1 ) {
            ui_help( tx_h_dir, tx_h_dir_text );
            continue;
        }
        if ( key == K_F3 ) {
            ui_exit_box();
            continue;
        }
        if ( key != K_ENTER ) {
            continue;
        }
        if ( !path_valid( path ) ) {
            dlg_start( &dlg, tx_baddir_title, 36 );
            dlg_blank( &dlg );
            dlg_center( &dlg, tx_baddir_1 );
            dlg_center( &dlg, tx_baddir_2 );
            dlg_center( &dlg, tx_baddir_3 );
            dlg_blank( &dlg );
            dlg_run( &dlg, A_BAR, tx_keys_ex, keys, 1 );
            continue;
        }
        if ( make_dir( path ) ) {
            sfmt( text, sizeof( text ), tx_mkdir, path );
            ui_notice( tx_mkdir_title, text, A_BAR, tx_keys_ex );
            continue;
        }
        str_cpyn( opt.dosdir, path, sizeof( opt.dosdir ) );
        return;
    }
}

/* A reinstall that found no CMD.EXE (opt.new_dir): the directory is made
   as directory_page makes it, without the page.  When it can't be, the
   box says so and the page follows, for another path. */
static void dir_for_reinstall( void )
{
    char text[PATHLEN + 80];

    if ( make_dir( opt.dosdir ) == 0 ) {
        return;
    }
    scr_desk( title );                  /* not over the settings page */
    sfmt( text, sizeof( text ), tx_mkdir, opt.dosdir );
    ui_notice( tx_mkdir_title, text, A_BAR, tx_keys_ex );
    directory_page();
}

/* ------------------------------------------------------------------ */
/* the optional parts                                                  */
/* ------------------------------------------------------------------ */

/* Networking and the Windows support, laid out as 6.22 laid out its
   optional programs: a line each, ENTER on one to change it, and a last
   line to go on.  Both are installed unless the user says otherwise; the
   Windows support is on the page only when Windows is on the drive. */
static void components_page( void )
{
    static char line[2][70];
    const char *items[4];
    LIST list;
    int count, pick, has_win = win_find();

    opt.want_net = 1;
    opt.want_win = has_win;
    for ( ;; ) {
        sfmt( line[0], sizeof( line[0] ), "%-22s%s", tx_comp_net,
              opt.want_net ? tx_comp_yes : tx_comp_no );
        items[0] = line[0];
        count = 1;
        if ( has_win ) {
            sfmt( line[1], sizeof( line[1] ), "%-22s%s", tx_comp_win,
                  opt.want_win ? tx_comp_yes : tx_comp_no );
            items[count++] = line[1];
        }
        items[count++] = "";
        items[count++] = tx_comp_ok;
        scr_desk( title );
        scr_para( 4, tx_comp_1 );
        scr_para( 6 + count + 2, tx_comp_2 );
        scr_para( 6 + count + 4, tx_comp_3 );
        scr_status( tx_keys_ehx, NULL );
        mem_set( &list, 0, sizeof( list ) );
        list.top = 6;
        list.rows = count;
        list.items = items;
        list.count = count;
        list.sel = count - 1;
        list.first = 0;
        list.flags = LS_NOESC;
        list.help_head = tx_h_comp;
        list.help_text = tx_h_comp_text;
        pick = ui_list( &list );
        if ( pick == count - 1 ) {
            break;
        }
        if ( pick == 0 ) {
            opt.want_net = !opt.want_net;
        } else if ( pick == 1 && has_win ) {
            opt.want_win = !opt.want_win;
        }
    }
}

/* What Setup would change in Windows' settings, and whether to.  "only"
   is SETUP /W, which also offers to install the files and nothing else,
   and to leave.  -> 1 change the settings, 0 leave them.  With nothing to
   change, 1 (and no page, but for /W): win_apply then only puts this
   version's PMDOS.386, PMNET.DRV and WINSOCK.DLL over the copies in
   Windows' directory that the settings already name */
static int windows_page( int only )
{
    const char *items[3];
    char para[200];
    LIST list;
    int row, i, pick, count;

    win_plan();
    if ( win.nchange == 0 && !only ) {
        return 1;
    }
    for ( ;; ) {
        scr_desk( title );
        if ( win.nchange ) {
            sfmt( para, sizeof( para ), tx_ws_1, win.dir );
            row = 4 + scr_para( 4, para ) + 1;
            for ( i = 0; i < win.nchange; i++ ) {
                row += scr_bullet( row, win.change[i] );
            }
            row += 1 + scr_para( row + 1, tx_ws_2 ) + 1;
            items[0] = only ? tx_ws_only_yes : tx_ws_yes;
            items[1] = only ? tx_ws_only_no : tx_ws_no;
            count = 2;
        } else {
            sfmt( para, sizeof( para ), tx_ws_none, win.dir, opt.dosdir );
            row = 4 + scr_para( 4, para ) + 1;
            items[0] = tx_ws_only_go;
            count = 1;
        }
        if ( only ) {
            items[count++] = tx_item_exit;
        }
        mem_set( &list, 0, sizeof( list ) );
        list.top = row;
        list.rows = count;
        list.items = items;
        list.count = count;
        list.sel = 0;
        list.first = 0;
        list.flags = LS_NOESC;
        list.help_head = tx_h_ws;
        list.help_text = tx_h_ws_text;
        scr_para( row + count + 3, tx_list_accept );
        scr_para( row + count + 4, tx_list_change );
        scr_status( tx_keys_ehx, NULL );
        pick = ui_list( &list );
        if ( pick < 0 ) {
            continue;
        }
        if ( only && pick == count - 1 ) {
            leave( 2 );
        }
        return pick == 0;
    }
}

#if HALF32
/* SETUP /W: the Windows support for a PM-DOS that is installed, after
   Windows came.  No restart: the files are PM-DOS's own and Windows
   reads its settings when it starts.  The 32-bit half's alone: the
   16-bit half refuses /W before its screen opens. */
static void windows_only( void )
{
    char path[PATHLEN];
    uint16_t attr;

    ui_working( tx_checking );
    disk_examine();
    if ( tgt.state != TG_PMDOS ) {
        cannot( tx_w_nopm );
    }
    /* the files go where the installed CMD.EXE is; with none found, PM-DOS
       is not whole, and /W has nowhere to put them */
    current_system();
    if ( opt.new_dir ) {
        cannot( tx_w_nocmd );
    }
    if ( !win_find() ) {
        cannot( tx_w_nowin );
    }
    opt.want_win = 1;
    /* Networking is there when CONFIG.SYS loads TCPIP.SYS, or its file is
       in the PM-DOS directory */
    str_cpyn( path, opt.dosdir, sizeof( path ) );
    path[0] = (char)('A' + tgt.drive);
    path_join( path, path, "TCPIP.SYS", sizeof( path ) );
    opt.want_net = cfg_has_device( "TCPIP.SYS" ) || plat_get_attr( path, &attr ) == 0;
    opt.win_change = windows_page( 1 );
    /* Windows' settings never name files that were not copied */
    if ( copy_all() ) {
        char text[400];
        copy_missed_text( text, sizeof( text ) );
        note_add( text, sizeof( text ), tx_w_again );
        cannot_text( text );
    }
    if ( opt.win_change && win_apply() ) {
        cannot_text( tx_w_cant );
    }
    plat_flush();
}
#endif

/* ------------------------------------------------------------------ */
/* the end                                                             */
/* ------------------------------------------------------------------ */

static void remove_disks( void )
{
    static const int keys[] = { K_ENTER, 0 };
    DLG dlg;

    dlg_start( &dlg, "", 44 );
    dlg_blank( &dlg );
    dlg_para( &dlg, tx_remove );
    dlg_blank( &dlg );
    dlg_run( &dlg, A_NOTE, "", keys, 0 );
}

/* "Setup changed the Windows settings. The files as they were are kept
   as C:\WINDOWS\SYSTEM.PMD and C:\AUTOEXEC.PMD." - 0 when nothing was
   changed */
static int kept_text( char *text, int max )
{
    char names[4 * PATHLEN + 16];
    int i;

    if ( !opt.win_change || win.nbackup == 0 ) {
        return 0;
    }
    names[0] = 0;
    for ( i = 0; i < win.nbackup; i++ ) {
        if ( i ) {
            str_catn( names, i == win.nbackup - 1 ? tx_and : ", ", sizeof( names ) );
        }
        str_catn( names, win.backup[i], sizeof( names ) );
    }
    sfmt( text, max, tx_done_win, names );
    return 1;
}

#if HALF32
/* the last box of SETUP /W: no restart */
static void windows_done( void )
{
    static const int keys[] = { K_ENTER, 0 };
    char line[100], kept[300];
    DLG dlg;

    scr_desk( title );                  /* the copying's gauge and billboard go */
    scr_status( "", NULL );
    dlg_start( &dlg, tx_w_done_title, 48 );
    dlg_blank( &dlg );
    if ( dosdir_is_root() ) {
        sfmt( line, sizeof( line ), tx_w_done_root, opt.dosdir[0] );
    } else {
        sfmt( line, sizeof( line ), tx_w_done, opt.dosdir );
    }
    dlg_para( &dlg, line );
    if ( kept_text( kept, sizeof( kept ) ) ) {
        dlg_blank( &dlg );
        dlg_para( &dlg, kept );
    }
    dlg_blank( &dlg );
    dlg_bullet( &dlg, tx_w_done_enter );
    dlg_blank( &dlg );
    dlg_run( &dlg, A_NOTE, tx_keys_e, keys, 0 );
}
#endif

/* One try at one of drive C:'s files: "which" is CF_CONFIG, CF_AUTOEXEC,
   or CF_NET for Networking's lines in CONFIG.SYS.  What is written is
   decided by what is on the drive: another DOS's files are upgraded, a
   PM-DOS's get only a changed country or keyboard - and the directory
   Setup made, when it found no CMD.EXE (opt.new_dir) - a new system gets
   SETUP.INF's.  0 = written, or nothing to write */
static int cfg_step( int which )
{
    int parts;

    if ( which == CF_NET ) {
        return cfg_net();
    }
    if ( tgt.state == TG_MSDOS ) {
        return cfg_upgrade( UP_FULL, which );
    }
    if ( tgt.state == TG_PMDOS ) {
        parts = (opt.nls_changed ? UP_NLS : 0) | (opt.new_dir ? UP_DIR : 0);
        return parts ? cfg_upgrade( parts, which ) : 0;
    }
    return cfg_write_new( which );
}

/* CONFIG.SYS, AUTOEXEC.BAT and Networking's lines, each offered again
   while it fails (cfg_retry).  Networking's lines go only in a new system
   and over another DOS - a PM-DOS upgrade keeps its CONFIG.SYS as it is -
   and not into a CONFIG.SYS the user skipped, which stays as it was.
   -> the CF_ bits of what was not written */
static int cfg_files( void )
{
    char path[20];
    int which, bad = 0;

    for ( which = CF_CONFIG; which <= CF_NET; which <<= 1 ) {
        if ( which == CF_NET && (!opt.want_net || tgt.state == TG_PMDOS) ) {
            continue;
        }
        if ( which == CF_NET && (bad & CF_CONFIG) ) {
            if ( inf.nnetcfg && !cfg_has_device( "TCPIP.SYS" ) ) {
                bad |= CF_NET;          /* named in the note instead */
            }
            continue;
        }
        sfmt( path, sizeof( path ), "%c:\\%s", 'A' + tgt.drive,
              which == CF_AUTOEXEC ? "AUTOEXEC.BAT" : "CONFIG.SYS" );
        if ( cfg_retry( cfg_step, which, path ) ) {
            bad |= which;
        }
    }
    return bad;
}

/* What could not be written is saved whole in the PM-DOS directory - the
   lines meant for CONFIG.SYS as CONFIG.NEW, for AUTOEXEC.BAT as
   AUTOEXEC.NEW - for the user to copy into place once PM-DOS starts.
   The same calls write them (cfg_save_to), reading the files in the root
   as they are.  Networking's lines go into a CONFIG.NEW only with the
   rest of the file: never into one without the SHELL= line.  A NAME.NEW
   a Setup before left is cleared first.  No box here: what cannot be
   saved is left out of the note, which then reads as before.
   -> the CF_ bits saved */
static int cfg_save_new( int bad )
{
    char dir[PATHLEN], path[PATHLEN];
    int saved = 0;

    str_cpyn( dir, opt.dosdir, sizeof( dir ) );
    dir[0] = (char)('A' + tgt.drive);   /* the directory as it is now */
    if ( bad & (CF_CONFIG | CF_NET) ) {
        path_join( path, dir, "CONFIG.NEW", sizeof( path ) );
        attr_off( path );
        plat_delete( path );
    }
    if ( bad & CF_AUTOEXEC ) {
        path_join( path, dir, "AUTOEXEC.NEW", sizeof( path ) );
        attr_off( path );
        plat_delete( path );
    }
    cfg_save_to( dir );
    if ( (bad & CF_CONFIG) && cfg_step( CF_CONFIG ) == 0 ) {
        saved |= CF_CONFIG;
    }
    if ( (bad & CF_NET) && ((saved & CF_CONFIG) || !(bad & CF_CONFIG)) &&
         cfg_step( CF_NET ) == 0 ) {
        saved |= CF_NET;
    }
    if ( (bad & CF_AUTOEXEC) && cfg_step( CF_AUTOEXEC ) == 0 ) {
        saved |= CF_AUTOEXEC;
    }
    cfg_save_to( NULL );
    return saved;
}

/* "Setup saved the lines it meant to write in C:\DOS\CONFIG.NEW. Once
   PM-DOS starts, type COPY C:\DOS\CONFIG.NEW C:\CONFIG.SYS." */
static void saved_step( char *text, int max, const char *saved, const char *name )
{
    char from[PATHLEN], to[20], para[300];

    path_join( from, opt.dosdir, saved, sizeof( from ) );
    sfmt( to, sizeof( to ), "%c:\\%s", tgt.final, name );
    sfmt( para, sizeof( para ), tx_fix_saved, from, from, to );
    note_add( text, max, para );
}

/* The note after CONFIG.SYS or AUTOEXEC.BAT could not be written (CF_
   bits "bad"), and what to do once PM-DOS starts.  A file saved as NAME.NEW
   (CF_ bits "saved") is to be copied into place; for one that could not
   be saved: the line CONFIG.SYS needs to find the system, the lines of
   Networking, the PATH - or, for a PM-DOS reinstalled, Setup again for
   the country and keyboard; a reinstall into a directory Setup made
   (opt.new_dir) needs the SHELL= line and the PATH, as a new system does,
   and Setup again for a country or keyboard that was changed */
static void cfg_failed( int bad, int saved )
{
    char names[48], one[20], lines[400], para[400], text[900];
    const char *dir = opt.dosdir;
    char final = tgt.final;
    uint16_t attr;
    int nls = 0, same_dir = tgt.state == TG_PMDOS && !opt.new_dir;

    if ( !bad ) {
        return;
    }
    cfg_names( names, sizeof( names ), bad, final );
    sfmt( text, sizeof( text ), tx_cant_cfg, names );
    if ( saved & (CF_CONFIG | CF_NET) ) {
        saved_step( text, sizeof( text ), "CONFIG.NEW", "CONFIG.SYS" );
        if ( (bad & CF_NET) && !(saved & CF_NET) ) {
            cfg_net_text( lines, sizeof( lines ) );
            sfmt( para, sizeof( para ), tx_fix_net, lines );
            str_catn( text, " ", sizeof( text ) );
            str_catn( text, para, sizeof( text ) );
        }
    } else if ( same_dir ) {
        nls = bad & CF_CONFIG;
    } else {
        if ( bad & CF_CONFIG ) {
            sfmt( para, sizeof( para ), tx_fix_cfg, dir, final, dir );
            note_add( text, sizeof( text ), para );
            nls = tgt.state == TG_PMDOS && opt.nls_changed;
        }
        if ( bad & CF_NET ) {
            cfg_net_text( lines, sizeof( lines ) );
            if ( bad & CF_CONFIG ) {
                sfmt( para, sizeof( para ), tx_fix_net, lines );
                str_catn( text, " ", sizeof( text ) );
                str_catn( text, para, sizeof( text ) );
            } else {
                sfmt( para, sizeof( para ), tx_fix_net_only, dir, final, lines );
                note_add( text, sizeof( text ), para );
            }
        }
    }
    if ( saved & CF_AUTOEXEC ) {
        saved_step( text, sizeof( text ), "AUTOEXEC.NEW", "AUTOEXEC.BAT" );
    } else if ( (bad & CF_AUTOEXEC) && same_dir ) {
        nls = 1;
    } else if ( bad & CF_AUTOEXEC ) {
        /* with no AUTOEXEC.BAT at all, the PATH line is a new line */
        sfmt( one, sizeof( one ), "%c:\\AUTOEXEC.BAT", 'A' + tgt.drive );
        sfmt( para, sizeof( para ), plat_get_attr( one, &attr ) == 0 ? tx_fix_path
                                                                   : tx_fix_path_new,
              dir, final, dir );
        note_add( text, sizeof( text ), para );
        if ( tgt.state == TG_PMDOS && opt.nls_changed ) {
            nls = 1;
        }
    }
    if ( nls ) {
        note_add( text, sizeof( text ), tx_fix_nls );
    }
    ui_notice_wide( text );
}

/* The note after a copy the user skipped files of: which, and what to
   do next */
static void copy_failed( void )
{
    char text[400];

    copy_missed_text( text, sizeof( text ) );
    note_add( text, sizeof( text ), tx_copy_again );
    ui_notice_wide( text );
}

/* "whole" = every file copied and written: only then does the box say
   PM-DOS is installed, or the startup disk finished.  When it is not, the
   box says so, and that the notes before it said what to finish (and,
   after an upgrade with an Uninstall disk, that the disk puts the old DOS
   back); the line about HELP makes room for that */
static void complete( int floppy, int whole )
{
    static const int keys[] = { K_ENTER, 0 };
    char line[200], old[100], kept[300];
    DLG dlg;

    dlg_start( &dlg, floppy || !whole ? "" : tx_done_title, 48 );
    dlg_blank( &dlg );
    if ( floppy ) {
        dlg_para( &dlg, whole ? tx_fl_done : tx_fl_part );
        dlg_blank( &dlg );
        dlg_bullet( &dlg, tx_leave_enter );
    } else {
        sfmt( line, sizeof( line ), whole ? tx_done_1 : tx_done_part, inf.version );
        if ( !whole ) {
            str_catn( line, " ", sizeof( line ) );
            str_catn( line, tx_done_steps, sizeof( line ) );
        }
        dlg_para( &dlg, line );
        if ( !whole && undo_made ) {
            dlg_blank( &dlg );
            dlg_para( &dlg, tx_done_undo );
        }
        if ( tgt.state == TG_MSDOS ) {
            sfmt( old, sizeof( old ), tx_done_old, undo_dir() );
            dlg_blank( &dlg );
            dlg_para( &dlg, old );
        }
        if ( kept_text( kept, sizeof( kept ) ) ) {
            dlg_blank( &dlg );
            dlg_para( &dlg, kept );
        }
        dlg_blank( &dlg );
        dlg_bullet( &dlg, tx_done_enter );
        if ( whole ) {
            dlg_blank( &dlg );
            dlg_bullet( &dlg, tx_done_help );
        }
    }
    dlg_blank( &dlg );
    dlg_run( &dlg, A_NOTE, tx_keys_e, keys, 0 );
}

static int commit( void )
{
    static const int keys[] = { 'Y', 'y', 0 };
    char text[200];
    DLG dlg;

    sfmt( text, sizeof( text ), tx_commit, 'A' + tgt.drive );
    dlg_start( &dlg, tx_commit_title, 48 );
    dlg_blank( &dlg );
    dlg_para( &dlg, text );
    dlg_blank( &dlg );
    dlg_bullet( &dlg, tx_commit_y );
    dlg_blank( &dlg );
    dlg_bullet( &dlg, tx_commit_f3 );
    dlg_blank( &dlg );
    dlg_run( &dlg, A_BAR, tx_keys_commit, keys, 1 );
    return 1;
}

static void space_check( void )
{
    char have[24], need_text[24];
    uint32_t need = copy_total( 0 ), cluster = 4096;

    /* each file takes up to a cluster more than its bytes */
    need += (uint32_t)inf.nfiles * cluster;
    if ( tgt.state == TG_PMDOS && !opt.new_dir ) {
        return;                         /* the old files make room */
    }
    if ( !disk_space_ok( need ) ) {
        size_text( have, sizeof( have ), tgt.free_kb );
        size_text( need_text, sizeof( need_text ), need / 1024 + 1 );
        {
            char text[200];
            sfmt( text, sizeof( text ), tx_cant_space, 'A' + tgt.drive, have, need_text );
            cannot_text( text );
        }
    }
}

/* ------------------------------------------------------------------ */
/* the program                                                         */
/* ------------------------------------------------------------------ */

static void switches( int *floppy )
{
    const char *tail = plat_tail();
    char word[20];
    int len;

    for ( ;; ) {
        tail = skip_blanks( tail );
        if ( !*tail ) {
            return;
        }
        len = 0;
        word[len++] = *tail++;
        while ( *tail && *tail != ' ' && *tail != '\t' && *tail != '/' && len < 19 ) {
            word[len++] = *tail++;
        }
        word[len] = 0;
        if ( word[0] == '/' && len == 2 ) {
            switch ( ch_upper( (uint8_t)word[1] ) ) {
            case 'F':
                *floppy = 1;
                continue;
            case 'G':
                opt.no_uninstall = 1;
                continue;
            case 'W':
                opt.win_only = 1;
                continue;
            case 'B':
                continue;               /* monochrome: not on PM-DOS */
            case '?':
                plat_line( tx_usage );
                plat_exit( 0 );
            }
        }
        {
            char line[60];
            sfmt( line, sizeof( line ), tx_badswitch, word );
            say_and_go( line );
        }
    }
}

void setup_main( void )
{
#if !HALF32
    char name[16];
#endif
    int floppy = 0, resumed, stopped, bad;

    test_mode = plat_getenv( "SETUPTEST" ) != NULL;
    mem_set( &opt, 0, sizeof( opt ) );
#if !HALF32
    /* the 16-bit half is Uninstall too, under that name (UNDO.C) */
    path_name( name, plat_self(), sizeof( name ) );
    if ( !str_icmp( name, "UNINSTAL.EXE" ) ) {
        plat_exit( uninstall_main() );
    }
#endif
    switches( &floppy );

#if !HALF32
    if ( opt.win_only ) {
        say_and_go( tx_w_16 );          /* /W is for a PM-DOS installed */
    }
    if ( !plat_cpu386() ) {
        say_and_go( tx_need386 );
    }
    if ( plat_windows() ) {
        say_and_go( tx_inwin );
    }
    if ( plat_pmdos() ) {
        say_and_go( tx_onrmdos );       /* PM-DOS's real-mode DOS */
    }
#endif
    if ( source_find() ) {
        say_and_go( tx_noinf );
    }
    {
        char path[PATHLEN];
        path_join( path, srcdir, "SETUP.INF", sizeof( path ) );
        if ( inf_load( path ) ) {
            say_and_go( tx_badinf );
        }
    }
    source_better();
    if ( disk_load_code() ) {
        say_and_go( tx_badinf );
    }
    billboard_load();
    str_cpyn( opt.dosdir, inf.dosdir, sizeof( opt.dosdir ) );
    opt.country = inf_country( "001" );
    {
        char code[8];
        sfmt( code, sizeof( code ), "%d", plat_country_code() );
        if ( inf_country( code ) ) {
            opt.country = inf_country( code );
        }
    }
    if ( opt.country == NULL ) {
        opt.country = &inf.country[0];
    }
    opt.keyboard = inf_keyboard( "US", 0 );
    if ( opt.keyboard == NULL ) {
        opt.keyboard = &inf.keyboard[0];
    }
    floppy_target( 0 );

    sfmt( title, sizeof( title ), floppy ? tx_title_floppy : tx_title,
          inf.product, inf.version );
    scr_open();

    resumed = 0;
#if HALF32
    if ( opt.win_only ) {
        windows_only();
        windows_done();
        leave( 0 );
    }

    /* Started again after the restart that follows the partitioning:
       Setup's own partition, not yet formatted, goes straight to the
       format, without the welcome - as 6.22's second pass did */
    if ( !floppy ) {
        disk_examine();
        resumed = tgt.state == TG_RAW && disk_marked();
    }
#endif
    if ( !floppy && !resumed && welcome() == 2 ) {
        floppy = 1;
        sfmt( title, sizeof( title ), tx_title_floppy, inf.product, inf.version );
    }
    if ( floppy ) {
        settings( 1 );
        stopped = floppy_install();     /* 1: its note said what is missing */
        complete( 1, !stopped );
        leave( stopped ? 1 : 0 );
    }

    prepare_disk();                     /* and current_system for an upgrade */
    settings( 0 );
    if ( tgt.state != TG_PMDOS ) {
        directory_page();
    } else if ( opt.new_dir ) {
        dir_for_reinstall();
    }
    /* decided before anything changes: an upgrade's Uninstall disk says
       what the Windows support will do */
    components_page();
    if ( opt.want_win ) {
        opt.win_change = windows_page( 0 );
    }
    space_check();

    if ( tgt.state == TG_MSDOS ) {
        commit();
        if ( undo_prepare() ) {
            cannot( tx_cant_boot );
        }
        if ( !opt.no_uninstall ) {
            undo_made = undo_disk() == 0;
        }
    }
    /* Files the user skipped, or a CONFIG.SYS or AUTOEXEC.BAT that could
       not be written, are named with what to do about them, and the last
       box does not say PM-DOS is installed */
    stopped = copy_all();
    if ( stopped ) {
        copy_failed();
    }
    bad = cfg_files();
    cfg_failed( bad, bad ? cfg_save_new( bad ) : 0 );
    if ( opt.want_win && opt.win_change && win_apply() ) {
        ui_notice( "", tx_w_cant, A_BAR, tx_keys_e );
    }
    if ( disk_bootable() ) {
        cannot( tx_cant_boot );
    }
#if HALF32
    disk_activate( made_partition );
#endif
    undo_finish();
    plat_flush();
    remove_disks();
    complete( 0, !stopped && !bad );
    restart();
}
