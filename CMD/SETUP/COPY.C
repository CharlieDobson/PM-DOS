/*
 * COPY.C - where the Setup files are, the disks they are on, and
 * copying them.
 *
 * THE SOURCE.  The 16-bit half is told its own path by DOS (the name
 * after the environment).  A native PM-DOS program is not, so the
 * 32-bit half looks: the current directory, the root of the drive the
 * machine started from, and then every drive that is a diskette, a CD,
 * a USB disk or a network drive.  Of the places with a SETUP.INF the
 * one holding the most disks' tag files wins - which is how a machine
 * started from the CD (the BIOS shows disk 1 as drive A:) ends up
 * reading everything from the disc instead of asking for disk 2.
 *
 * THE DISKS.  Every Setup disk carries a file named in SETUP.INF's
 * [disks], DISK1 on disk 1 and so on, and that is what Setup looks for.
 * A wrong disk brings the same request back, as 6.22's did.  A source
 * that is not a diskette has all the tags; should one be missing, the
 * files of that disk are tried all the same, and a file that is not
 * there gets its own error box (copy_all).
 *
 * PACKED FILES are SZDD, the format MS-DOS 5's EXPAND reads: a 14-byte
 * header, then LZSS with a 4K window that starts full of spaces and is
 * written from 4096-16, a flag byte read from its low bit up, 1 for a
 * byte as it is and 0 for a 12-bit position and a 4-bit length less 3.
 *
 * THE GAUGE counts bytes as they are written, against the size of all
 * that will be written, and stays at 99% until the last file is shut.
 * Above the gauge is the billboard of the disk being copied (BBOARD.C,
 * from SETUP.MSG), or "Setup is copying" when that disk has none.
 */
#include "setup.h"
#include "text.h"

char srcdir[PATHLEN];
int  src_drive;
int  src_removable;

static uint8_t *buf_in, *buf_out;
static uint8_t window[4096];
static uint32_t gauge_done, gauge_total;
static char status_text[40];

/* ------------------------------------------------------------------ */
/* the source                                                          */
/* ------------------------------------------------------------------ */

static int tags_in( const char *dir )
{
    char path[PATHLEN];
    uint16_t attr;
    int disk, have = 0;

    for ( disk = 1; disk <= inf.ndisks; disk++ ) {
        path_join( path, dir, inf.disktag[disk], sizeof( path ) );
        if ( plat_get_attr( path, &attr ) == 0 ) {
            have++;
        }
    }
    return have;
}

static int has_inf( const char *dir )
{
    char path[PATHLEN];
    uint16_t attr;

    path_join( path, dir, "SETUP.INF", sizeof( path ) );
    return plat_get_attr( path, &attr ) == 0;
}

static void set_source( const char *dir )
{
    DRIVEINFO di;

    str_cpyn( srcdir, dir, sizeof( srcdir ) );
    if ( srcdir[0] && srcdir[str_len( srcdir ) - 1] != '\\' ) {
        str_catn( srcdir, "\\", sizeof( srcdir ) );
    }
    str_upper( srcdir );
    src_drive = srcdir[0] - 'A';
    src_removable = 0;
    if ( plat_drive( src_drive, &di ) == 0 && (di.flags & DI_FLOPPY) ) {
        src_removable = 1;
    }
}

/* Where the Setup files are.  -> 0 when SETUP.INF was found (srcdir is
   set; inf is NOT loaded yet). */
int source_find( void )
{
    char dir[PATHLEN];
    const char *self = plat_self();
    char *slash;
    DRIVEINFO di;
    int drive;

    if ( self[0] ) {
        str_cpyn( dir, self, sizeof( dir ) );
        slash = str_rchr( dir, '\\' );
        if ( slash ) {
            slash[1] = 0;
            if ( has_inf( dir ) ) {
                set_source( dir );
                return 0;
            }
        }
    }
    /* the current directory, then the root Setup started from */
    if ( plat_current_dir( dir, sizeof( dir ) ) == 0 && has_inf( dir ) ) {
        set_source( dir );
        return 0;
    }
    dir[0] = (char)('A' + plat_boot_drive());
    dir[1] = ':';
    dir[2] = '\\';
    dir[3] = 0;
    if ( has_inf( dir ) ) {
        set_source( dir );
        return 0;
    }
    for ( drive = 0; drive < 26; drive++ ) {
        if ( plat_drive( drive, &di ) || !(di.flags & DI_PRESENT) ||
             (di.flags & DI_FIXED) ) {
            continue;
        }
        if ( (di.flags & DI_FLOPPY) && drive != plat_boot_drive() ) {
            continue;                   /* no need to rattle B: */
        }
        dir[0] = (char)('A' + drive);
        if ( has_inf( dir ) ) {
            set_source( dir );
            return 0;
        }
    }
    return 1;
}

/* With SETUP.INF read: if the source lacks disks another drive holds
   all of (a CD after a start from its floppy image), use that one. */
void source_better( void )
{
    char dir[4];
    DRIVEINFO di;
    int drive, have = tags_in( srcdir );

    if ( have >= inf.ndisks ) {
        return;
    }
    dir[1] = ':';
    dir[2] = '\\';
    dir[3] = 0;
    for ( drive = 2; drive < 26; drive++ ) {
        if ( drive == src_drive || plat_drive( drive, &di ) ||
             !(di.flags & DI_PRESENT) || !(di.flags & (DI_CDROM | DI_REMOVABLE | DI_REMOTE)) ) {
            continue;
        }
        dir[0] = (char)('A' + drive);
        if ( has_inf( dir ) && tags_in( dir ) == inf.ndisks ) {
            set_source( dir );
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* the disks                                                           */
/* ------------------------------------------------------------------ */

static int disk_now;

/* the next disk_wanted asks, whatever was in the drive before */
void disk_forget( void )
{
    disk_now = 0;
}

/* 0 = that disk is where Setup can read it */
int disk_wanted( int disk )
{
    static const int keys[] = { K_ENTER, 0 };
    char path[PATHLEN], line[60];
    uint16_t attr;
    DLG dlg;

    for ( ;; ) {
        path_join( path, srcdir, inf.disktag[disk], sizeof( path ) );
        if ( plat_get_attr( path, &attr ) == 0 ) {
            disk_now = disk;
            return 0;
        }
        if ( !src_removable ) {
            return 1;
        }
        sfmt( line, sizeof( line ), tx_insert_1, srcdir[0] );
        dlg_start( &dlg, "", 44 );
        dlg_blank( &dlg );
        dlg_center( &dlg, line );
        dlg_blank( &dlg );
        dlg_center( &dlg, inf.diskname[disk] );
        dlg_blank( &dlg );
        dlg_center( &dlg, tx_insert_3 );
        dlg_blank( &dlg );
        dlg_run( &dlg, A_NOTE, tx_keys_ex, keys, 1 );
        plat_vol_remount( src_drive );
    }
}

/* ------------------------------------------------------------------ */
/* copying                                                             */
/* ------------------------------------------------------------------ */

static void show( const char *what, const char *name )
{
    char lower[16];
    int i;

    str_cpyn( lower, name, sizeof( lower ) );
    for ( i = 0; lower[i]; i++ ) {
        if ( lower[i] >= 'A' && lower[i] <= 'Z' ) {
            lower[i] = (char)(lower[i] + 32);
        }
    }
    sfmt( status_text, sizeof( status_text ), "%s%s", what, lower );
    scr_status( "", status_text );
}

static void tick( uint32_t bytes )
{
    gauge_done += bytes;
    if ( gauge_total ) {
        scr_gauge( gauge_done, gauge_total );
        scr_flush();
    }
}

/* Where copied bytes go: a file, or memory (a startup floppy made in
   the drive the Setup disks are read from has to be read in first) */
typedef struct {
    uint16_t handle;
    HELD    *held;                      /* NULL = the file               */
} SINK;

/* Memory runs out as a write error would: the caller then writes what
   it holds and comes back for the rest.  The budget leaves the rest of
   Setup room to work in - 256K in the 16-bit half, under MS-DOS. */
static uint32_t held_total;

static int hold_bytes( HELD *held, const uint8_t *data, uint16_t len )
{
    uint32_t budget = (plat_caps & PC_32BIT) ? 0x800000ul : 0x40000ul;
    uint16_t room, step;

    while ( len ) {
        if ( held->n == 0 || held->len[held->n - 1] == COPYBUF ) {
            if ( held->n == HELD_PIECES || held_total + COPYBUF > budget ) {
                return 1;
            }
            held->piece[held->n] = (uint8_t *)plat_alloc( COPYBUF );
            if ( held->piece[held->n] == NULL ) {
                return 1;
            }
            held_total += COPYBUF;
            held->len[held->n++] = 0;
        }
        room = COPYBUF - held->len[held->n - 1];
        step = len < room ? len : room;
        mem_cpy( held->piece[held->n - 1] + held->len[held->n - 1], data, step );
        held->len[held->n - 1] += step;
        data += step;
        len -= step;
    }
    return 0;
}

static int write_all( SINK *sink, const uint8_t *data, uint16_t len )
{
    uint16_t done;

    if ( len == 0 ) {
        return 0;
    }
    if ( sink->held ) {
        if ( hold_bytes( sink->held, data, len ) ) {
            return 1;
        }
    } else if ( plat_write( sink->handle, data, len, &done ) || done != len ) {
        return 1;
    }
    tick( len );
    return 0;
}

/* SZDD in, plain out.  -> 0, or 1 for a bad file, 2 for a write error */
static int expand_into( uint16_t in, SINK *out, uint32_t *written )
{
    uint16_t have = 0, at = 0, outlen = 0, got;
    uint32_t total = 0, want;
    int pos = 4096 - 16, bits = 0, flags = 0, i, len, from;
    uint8_t byte, low;

#define NEXT( var ) \
    if ( at == have ) { \
        if ( plat_read( in, buf_in, COPYBUF, &got ) ) return 1; \
        have = got; at = 0; \
        if ( have == 0 ) goto ended; \
    } \
    var = buf_in[at++]

#define EMIT( val ) \
    buf_out[outlen++] = (val); \
    window[pos] = (val); \
    pos = (pos + 1) & 4095; \
    total++; \
    if ( outlen == COPYBUF ) { \
        if ( write_all( out, buf_out, outlen ) ) return 2; \
        outlen = 0; \
    }

    if ( plat_read( in, buf_in, 14, &got ) || got != 14 ||
         mem_cmp( buf_in, "SZDD\x88\xF0\x27\x33", 8 ) || buf_in[8] != 'A' ) {
        return 1;
    }
    want = RD32( buf_in + 10 );
    mem_set( window, ' ', sizeof( window ) );
    for ( ;; ) {
        if ( bits == 0 ) {
            NEXT( byte );
            flags = byte;
            bits = 8;
        }
        if ( flags & 1 ) {
            NEXT( byte );
            EMIT( byte );
        } else {
            NEXT( low );
            NEXT( byte );
            from = low | ((byte & 0xF0) << 4);
            len = (byte & 0x0F) + 3;
            for ( i = 0; i < len; i++ ) {
                uint8_t val = window[(from + i) & 4095];
                EMIT( val );
            }
        }
        flags >>= 1;
        bits--;
    }
ended:
    if ( write_all( out, buf_out, outlen ) ) {
        return 2;
    }
    *written = total;
    return total == want ? 0 : 1;
#undef NEXT
#undef EMIT
}

static int raw_copy( uint16_t in, SINK *out, uint32_t *written )
{
    uint16_t got;
    uint32_t total = 0;

    for ( ;; ) {
        if ( plat_read( in, buf_in, COPYBUF, &got ) ) {
            return 1;
        }
        if ( got == 0 ) {
            break;
        }
        if ( write_all( out, buf_in, got ) ) {
            return 2;
        }
        total += got;
    }
    *written = total;
    return 0;
}

/* The file's whole path on the target drive */
void copy_dest( const INFFILE *file, char *dest, int max )
{
    char dir[PATHLEN];

    if ( file->where == WH_ROOT ) {
        dir[0] = (char)('A' + tgt.drive);
        dir[1] = ':';
        dir[2] = '\\';
        dir[3] = 0;
    } else {
        str_cpyn( dir, opt.dosdir, sizeof( dir ) );
        dir[0] = (char)('A' + tgt.drive);       /* C: when PM-DOS runs */
    }
    path_join( dest, dir, file->dst, max );
}

/* Is the DOS directory the root itself ("C:\"), as a reinstall over a
   disk MKDISK made finds it? */
int dosdir_is_root( void )
{
    return str_len( opt.dosdir ) <= 3;
}

/* A file installed in the DOS directory that has a copy in the root too
   (R in SETUP.LST): CMD.EXE, which the kernel looks for in the root when
   the startup files are bypassed.  None when the DOS directory is the
   root itself (dosdir_is_root) */
static int has_rootcopy( const INFFILE *file )
{
    return file->where == WH_DOS && (file->flags & FF_ROOTTOO) && !dosdir_is_root();
}

/* The root copy of a file installed in the DOS directory (has_rootcopy).
   -> 1 and its path, or 0 if it has none */
int copy_rootdest( const INFFILE *file, char *dest, int max )
{
    INFFILE root;

    if ( !has_rootcopy( file ) ) {
        return 0;
    }
    root = *file;
    root.where = WH_ROOT;
    copy_dest( &root, dest, max );
    return 1;
}

/* A file that could not be read or written.  ENTER tries again.  ESC
   does what "esc" says - skips the one file (tx_cperr_skip), or goes on
   without the Uninstall disk - and with "esc" NULL, for a file PM-DOS
   can't start without, ESC is not offered: F3 is the way out.
   -> 1 = ENTER, try again; 0 = ESC */
int copy_retry_box( const char *fmt, const char *name, const char *esc )
{
    static const int retry_esc[] = { K_ENTER, K_ESC, 0 };
    static const int retry[] = { K_ENTER, 0 };
    char line[PATHLEN + 40];
    DLG dlg;

    sfmt( line, sizeof( line ), fmt, name );
    dlg_start( &dlg, tx_cperr_title, 44 );
    dlg_blank( &dlg );
    dlg_para( &dlg, line );
    dlg_blank( &dlg );
    if ( esc == NULL ) {
        dlg_para( &dlg, tx_cperr_need );
        dlg_blank( &dlg );
    }
    dlg_para( &dlg, tx_cperr_retry );
    dlg_para( &dlg, esc ? esc : tx_exit_f3 );
    dlg_blank( &dlg );
    return dlg_run( &dlg, A_BAR, esc ? tx_keys_retry : tx_keys_retry_x,
                    esc ? retry_esc : retry, 1 ) == K_ENTER;
}

/* The files PM-DOS cannot start without: the two system files the boot
   code loads (S and F in SETUP.LST: PMIO.SYS and PMDOS.SYS) and the
   interpreter, the DOS file with a copy in the root (R: CMD.EXE).  The
   error box for one of them offers no ESC; a startup floppy needs the
   same three. */
int file_needed( const INFFILE *file )
{
    return (file->flags & FF_ROOTTOO) ||
           (file->flags & (FF_SYSTEM | FF_FLOPPY)) == (FF_SYSTEM | FF_FLOPPY);
}

/* After a read error, before the source is read again: a diskette may
   have been taken out and put back, and PM-DOS would still see the old
   one.  Done for ESC as well as ENTER, for the files after it. */
void source_again( void )
{
    if ( src_removable ) {
        plat_vol_remount( src_drive );
    }
}

/* A read-only, hidden or system file refuses 3Ch and 41h: those
   attributes taken off a file Setup is about to write over or delete.
   -> the attributes it had, 0 when there is no such file */
uint16_t attr_off( const char *path )
{
    uint16_t attr;

    if ( plat_get_attr( path, &attr ) ) {
        return 0;
    }
    if ( attr & (FA_RDONLY | FA_HIDDEN | FA_SYSTEM) ) {
        plat_set_attr( path, 0 );
    }
    return attr;
}

/* One try at a file.  -> 0 done, 1 the source could not be read, 2
   "dest" could not be written.  A failed try leaves no "dest" and
   takes back what it added to the gauge. */
static int copy_try( const INFFILE *file, const char *dest, int quiet )
{
    char src[PATHLEN];
    uint16_t in, out, date, time;
    uint32_t written = 0, gauge_at = gauge_done;
    SINK sink;
    int rc;

    path_join( src, srcdir, file->src, sizeof( src ) );
    if ( !quiet ) {
        show( tx_reading, file->dst );
    }
    if ( plat_open( src, 0, &in ) ) {
        return 1;
    }
    if ( plat_get_ftime( in, &date, &time ) ) {
        date = time = 0;
    }
    attr_off( dest );
    if ( plat_create( dest, &out ) ) {
        plat_close( in );
        return 2;
    }
    if ( !quiet ) {
        show( tx_writing, file->dst );
    }
    sink.handle = out;
    sink.held = NULL;
    rc = (file->flags & FF_PACKED) ? expand_into( in, &sink, &written )
                                   : raw_copy( in, &sink, &written );
    if ( rc == 0 && date ) {
        plat_set_ftime( out, date, time );
    }
    plat_close( in );
    if ( plat_close( out ) && rc == 0 ) {
        rc = 2;
    }
    if ( rc == 0 && file->size && written != file->size ) {
        rc = 1;
    }
    if ( rc ) {
        plat_delete( dest );
        gauge_done = gauge_at;
        return rc;
    }
    if ( file->flags & FF_SYSTEM ) {
        plat_set_attr( dest, FA_RDONLY | FA_HIDDEN | FA_SYSTEM );
    }
    return 0;
}

/* One file from the source to "dest", expanded on the way if packed.
   On an error the user picks: try again, or skip the file - but for
   one PM-DOS can't start without, only try again (or F3).
   -> 0 done, 1 not done (the user was told unless "quiet") */
int copy_one( const INFFILE *file, const char *dest, int quiet )
{
    int rc, again;

    if ( buf_in == NULL ) {
        buf_in = (uint8_t *)xalloc( COPYBUF );
        buf_out = (uint8_t *)xalloc( COPYBUF );
    }
    while ( (rc = copy_try( file, dest, quiet )) != 0 ) {
        if ( quiet ) {
            return 1;
        }
        again = copy_retry_box( rc == 2 ? tx_cperr_write : tx_cperr_read,
                                rc == 2 ? dest : file->src,
                                file_needed( file ) ? NULL : tx_cperr_skip );
        if ( rc == 1 ) {
            source_again();             /* either way: the next file too */
        }
        if ( !again ) {
            return 1;
        }
    }
    return 0;
}

/* A file as it is, its date and time kept: a copy of a file Setup is
   about to change, or one of the Windows support's files put where
   Windows looks for it.  A copy that failed is deleted.  0 = copied */
int file_copy( const char *from, const char *to )
{
    uint8_t *buf = (uint8_t *)xalloc( COPYBUF );
    uint16_t in, out, got, done, date, time;
    int rc = 0;

    if ( plat_open( from, 0, &in ) ) {
        xfree( buf );
        return 1;
    }
    if ( plat_create( to, &out ) ) {
        plat_close( in );
        xfree( buf );
        return 1;
    }
    for ( ;; ) {
        if ( plat_read( in, buf, COPYBUF, &got ) ) {
            rc = 1;
            break;
        }
        if ( got == 0 ) {
            break;
        }
        if ( plat_write( out, buf, got, &done ) || done != got ) {
            rc = 1;
            break;
        }
    }
    if ( rc == 0 && plat_get_ftime( in, &date, &time ) == 0 ) {
        plat_set_ftime( out, date, time );
    }
    plat_close( in );
    if ( plat_close( out ) ) {
        rc = 1;
    }
    if ( rc ) {
        plat_delete( to );
    }
    xfree( buf );
    return rc;
}

/* Whether the choices install the file: the Windows support's (W) only
   with it, Networking's (L) only with Networking, a file that is both
   (PMNET.DRV, WINSOCK.DLL) only with both.  /W installs the Windows
   support's files and nothing else. */
int file_wanted( const INFFILE *file )
{
    if ( file->where == WH_SETUP ) {
        return 0;
    }
    if ( opt.win_only && !(file->flags & FF_WIN) ) {
        return 0;
    }
    if ( (file->flags & FF_WIN) && !opt.want_win ) {
        return 0;
    }
    if ( (file->flags & FF_NET) && !opt.want_net ) {
        return 0;
    }
    return 1;
}

/* the bytes the gauge counts to */
uint32_t copy_total( int floppy )
{
    uint32_t total = 0;
    int i;

    for ( i = 0; i < inf.nfiles; i++ ) {
        if ( inf.file[i].where == WH_SETUP ) {
            continue;
        }
        if ( floppy && !(inf.file[i].flags & FF_FLOPPY) ) {
            continue;
        }
        if ( !floppy && !file_wanted( &inf.file[i] ) ) {
            continue;
        }
        total += inf.file[i].size;
        /* the root copy, written twice on drive C: (a floppy has one) */
        if ( !floppy && has_rootcopy( &inf.file[i] ) ) {
            total += inf.file[i].size;
        }
    }
    return total;
}

/* the disk whose files are being copied: its billboard is up */
static int copy_disk;

static void copy_screen( void )
{
    scr_desk( setup_title() );
    if ( billboard_draw( copy_disk ) ) {
        scr_para( 4, tx_copying );
    }
    scr_gauge( gauge_done, gauge_total );
    scr_status( "", status_text );
    scr_flush();
}

/* Every file to drive C:, disk by disk.  The directory is made first;
   on an upgrade the old command each new one replaces is moved out of
   the way (UNDO.C) before the new one is written.
   A file the user skips at its error box is marked FF_MISSED and the
   copy goes on with the next file.  A source that is not a diskette
   and lacks a disk's tag file is read all the same: each file of that
   disk it does not have gets its own box, which names the file.
   -> how many files were not copied, 0 = every one */
int copy_all( void )
{
    char dest[PATHLEN];
    int disk, i, missed = 0;
    INFFILE *file;

    gauge_done = 0;
    gauge_total = copy_total( 0 );
    status_text[0] = 0;
    copy_disk = 1;
    copy_screen();
    for ( disk = 1; disk <= inf.ndisks; disk++ ) {
        for ( i = 0; i < inf.nfiles; i++ ) {
            file = &inf.file[i];
            /* a file the choices leave out is never asked for: nor is a
               disk that holds nothing else */
            if ( file->disk != disk || !file_wanted( file ) ) {
                continue;
            }
            /* the next disk: a diskette is asked for until it is in, and
               its billboard put up */
            if ( disk_now != disk || copy_disk != disk ) {
                disk_wanted( disk );
                copy_disk = disk;
                copy_screen();
            }
            copy_dest( file, dest, sizeof( dest ) );
            if ( opt.upgrade && file->where == WH_DOS ) {
                undo_save( dest );
            }
            /* ...and its root copy, from the same disk.  An upgrade does
               not keep an old file of that name: no DOS has one there.
               A file skipped is counted by the gauge all the same, and
               so is the root copy that goes with it */
            if ( copy_one( file, dest, 0 ) ) {
                gauge_done += file->size;
                if ( copy_rootdest( file, dest, sizeof( dest ) ) ) {
                    gauge_done += file->size;
                }
                file->flags |= FF_MISSED;
                missed++;
            } else if ( copy_rootdest( file, dest, sizeof( dest ) ) && copy_one( file, dest, 0 ) ) {
                gauge_done += file->size;
                file->flags |= FF_MISSED;
                missed++;
            }
            copy_screen();
        }
    }
    gauge_done = gauge_total;
    copy_screen();
    return missed;
}

/* "Setup could not copy all of the PM-DOS files. Files not copied:
   EDIT.EXE, HELP.HLP and 3 more." - the files skipped (FF_MISSED), the
   first six by name */
void copy_missed_text( char *text, int max )
{
    char names[6 * 14 + 24], more[12];
    int i, count = 0, shown = 0, len;

    names[0] = 0;
    for ( i = 0; i < inf.nfiles; i++ ) {
        if ( inf.file[i].flags & FF_MISSED ) {
            count++;
        }
    }
    for ( i = 0; i < inf.nfiles && shown < 6; i++ ) {
        if ( !(inf.file[i].flags & FF_MISSED) ) {
            continue;
        }
        if ( shown ) {
            str_catn( names, shown == count - 1 ? tx_and : ", ", sizeof( names ) );
        }
        str_catn( names, inf.file[i].dst, sizeof( names ) );
        shown++;
    }
    if ( count > shown ) {
        sfmt( more, sizeof( more ), tx_more, count - shown );
        str_catn( names, tx_and, sizeof( names ) );
        str_catn( names, more, sizeof( names ) );
    }
    str_cpyn( text, tx_copy_part, max );
    str_catn( text, " ", max );
    len = str_len( text );
    sfmt( text + len, max - len, tx_copy_names, names );
}

/* ------------------------------------------------------------------ */
/* files held in memory                                                */
/* ------------------------------------------------------------------ */

void held_free( HELD *held )
{
    while ( held->n > 0 ) {
        held->n--;
        xfree( held->piece[held->n] );
        held_total -= COPYBUF;
    }
}

/* A file read whole, as it is.  0 = read */
int held_read( HELD *held, const char *path )
{
    SINK sink;
    uint16_t in;
    uint32_t written;
    int rc;

    if ( buf_in == NULL ) {
        buf_in = (uint8_t *)xalloc( COPYBUF );
        buf_out = (uint8_t *)xalloc( COPYBUF );
    }
    held->n = 0;
    held->date = held->time = 0;
    if ( plat_open( path, 0, &in ) ) {
        return 1;
    }
    plat_get_ftime( in, &held->date, &held->time );
    sink.held = held;
    rc = raw_copy( in, &sink, &written );
    plat_close( in );
    if ( rc ) {
        held_free( held );
    }
    return rc;
}

/* A file from the Setup disk, expanded.  0 = read, 1 = it could not
   be, 3 = there is no memory left for it.  A failure takes back what
   the gauge counted, so the file can be tried again. */
int held_copy( HELD *held, const INFFILE *file )
{
    char src[PATHLEN];
    SINK sink;
    uint16_t in;
    uint32_t written, gauge_at = gauge_done;
    int rc;

    if ( buf_in == NULL ) {
        buf_in = (uint8_t *)xalloc( COPYBUF );
        buf_out = (uint8_t *)xalloc( COPYBUF );
    }
    held->n = 0;
    path_join( src, srcdir, file->src, sizeof( src ) );
    show( tx_reading, file->dst );
    if ( plat_open( src, 0, &in ) ) {
        return 1;
    }
    if ( plat_get_ftime( in, &held->date, &held->time ) ) {
        held->date = held->time = 0;
    }
    sink.held = held;
    rc = (file->flags & FF_PACKED) ? expand_into( in, &sink, &written )
                                   : raw_copy( in, &sink, &written );
    plat_close( in );
    if ( rc ) {
        held_free( held );
        gauge_done = gauge_at;
        return rc == 2 ? 3 : 1;
    }
    return 0;
}

/* What is held, written out as "path".  0 = written.  A failure keeps
   what is held and takes back what the gauge counted, for a retry. */
int held_write( HELD *held, const char *path, uint16_t attr )
{
    uint16_t handle, done;
    uint32_t gauge_at = gauge_done;
    int i, rc = 0;

    attr_off( path );
    if ( plat_create( path, &handle ) ) {
        return 1;
    }
    for ( i = 0; i < held->n && rc == 0; i++ ) {
        if ( held->len[i] &&
             (plat_write( handle, held->piece[i], held->len[i], &done ) || done != held->len[i]) ) {
            rc = 1;
        } else {
            tick( held->len[i] );
        }
    }
    if ( rc == 0 && held->date ) {
        plat_set_ftime( handle, held->date, held->time );
    }
    if ( plat_close( handle ) ) {
        rc = 1;
    }
    if ( rc == 0 && attr ) {
        plat_set_attr( path, attr );
    }
    if ( rc ) {
        plat_delete( path );
        gauge_done = gauge_at;
    }
    return rc;
}

void gauge_start( uint32_t total )
{
    gauge_done = 0;
    gauge_total = total;
    status_text[0] = 0;
}

void gauge_finish( void )
{
    gauge_done = gauge_total;
    scr_gauge( gauge_done, gauge_total );
    scr_status( "", NULL );
    scr_flush();
}
