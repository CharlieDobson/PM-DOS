/*
 * IDE_DLGS.C - the dialogs: Open, Save As, Print, Make EXE File, New SUB
 * and New FUNCTION, SUBs, Find and Change, Display, Help Path, About,
 * and the box QBasic greets you with.  Each is where QBasic puts its own
 * (Make EXE File, which QBasic has not got, where QuickBASIC 4.5 puts
 * it), with the same controls in the same order; the sentences in them
 * are this program's.  EDIT's DLGS.C is where the file lists and the
 * searching come from.
 */
#include "ide.h"

char help_path[PATH_MAX];

/* ------------------------------------------------------------------ */
/* lists of names                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    char **item;
    int    count, cap;
} STRLIST;

static void sl_free( STRLIST *list )
{
    int index;

    for ( index = 0; index < list->count; index++ ) {
        xfree( list->item[index] );
    }
    xfree( list->item );
    list->item = NULL;
    list->count = list->cap = 0;
}

static int sl_add( STRLIST *list, const char *text )
{
    char **grown, *copy;

    if ( list->count == list->cap ) {
        int cap = list->cap ? list->cap * 2 : 32;
        grown = (char **)try_alloc( (unsigned int)cap * sizeof( char * ) );
        if ( grown == NULL ) {
            return 0;
        }
        if ( list->count ) {
            mem_cpy( grown, list->item, (unsigned int)list->count * sizeof( char * ) );
        }
        xfree( list->item );
        list->item = grown;
        list->cap = cap;
    }
    copy = (char *)try_alloc( str_len( text ) + 1 );
    if ( copy == NULL ) {
        return 0;
    }
    str_cpy( copy, text );
    list->item[list->count++] = copy;
    return 1;
}

static int sl_before( const char *lhs, const char *rhs )
{
    int lrank = lhs[0] == '.' ? 0 : lhs[0] == '[' ? 2 : 1;
    int rrank = rhs[0] == '.' ? 0 : rhs[0] == '[' ? 2 : 1;

    if ( lrank != rrank ) {
        return lrank < rrank;
    }
    return str_icmp( lhs, rhs ) < 0;
}

static void sl_sort( STRLIST *list )
{
    int index, back;
    char *hold;

    for ( index = 1; index < list->count; index++ ) {
        hold = list->item[index];
        for ( back = index; back > 0 && sl_before( hold, list->item[back - 1] ); back-- ) {
            list->item[back] = list->item[back - 1];
        }
        list->item[back] = hold;
    }
}

/* a control at a place in its dialog */
static CTL *put( CTL *ctl, int type, int row, int col, int width, const char *text )
{
    mem_set( ctl, 0, sizeof( *ctl ) );
    ctl->type = type;
    ctl->row = row;
    ctl->col = col;
    ctl->width = width;
    ctl->text = text;
    return ctl;
}

static CTL *button( CTL *ctl, int row, int col, const char *text, int id, int is_default )
{
    put( ctl, CT_BUTTON, row, col, 0, text );
    ctl->id = id;
    ctl->is_default = is_default;
    return ctl;
}

/* ------------------------------------------------------------------ */
/* Open and Save As                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    STRLIST files, dirs;
    char    name[PATH_MAX];
    char    pattern[PATH_MAX];
    char    dirtext[PATH_MAX + 3];
    char    start[PATH_MAX + 3];        /* "X:\DIR" the box opened in, for Cancel */
    char    result[PATH_MAX];
    int     name_ctl, files_ctl, dirs_ctl;
} FDATA;

/* "X:\DIR" into "max" bytes (at least 4) */
static void cur_dir( char *out, unsigned int max )
{
    int drv = sys_get_drive();

    out[0] = (char)('A' + drv);
    out[1] = ':';
    out[2] = '\\';
    if ( sys_get_cwd( drv, out + 3, max - 3 ) != 0 ) {
        out[3] = 0;
    }
}

/* the full name of what was typed: -> 0 if it will not fit a path */
static int make_path( const char *name, char *out )
{
    int drv;
    const char *rest = name;
    char dir[PATH_MAX];

    if ( name[0] && name[1] == ':' ) {
        drv = ch_upper( name[0] ) - 'A';
        rest = name + 2;
    } else {
        drv = sys_get_drive();
    }
    out[0] = (char)('A' + drv);
    out[1] = ':';
    out[2] = 0;
    if ( rest[0] == '\\' || rest[0] == '/' ) {
        return str_catn( out, rest, PATH_MAX );
    }
    out[2] = '\\';
    out[3] = 0;
    if ( sys_get_cwd( drv, dir, sizeof( dir ) ) == 0 && dir[0] ) {
        if ( !str_catn( out, dir, PATH_MAX ) || !str_catn( out, "\\", PATH_MAX ) ) {
            return 0;
        }
    }
    return str_catn( out, rest, PATH_MAX );
}

static void fill_lists( FDATA *fd, int with_files )
{
    FINDREC rec;
    uint32_t handle;
    char spec[PATH_MAX], drive[8];
    int drv;

    sl_free( &fd->files );
    sl_free( &fd->dirs );
    cur_dir( fd->dirtext, sizeof( fd->dirtext ) );
    if ( with_files && sys_find_first( fd->pattern, ATTR_READONLY | ATTR_ARCHIVE, &rec, &handle ) == 0 ) {
        do {
            if ( !(rec.attr & ATTR_DIR) ) {
                sl_add( &fd->files, rec.alias[0] ? rec.alias : rec.name );
            }
        } while ( sys_find_next( handle, &rec ) == 0 );
        sys_find_close( handle );
    }
    str_cpy( spec, "*.*" );
    if ( sys_find_first( spec, ATTR_DIR | (ATTR_DIR << 8), &rec, &handle ) == 0 ) {
        do {
            if ( (rec.attr & ATTR_DIR) && str_cmp( rec.name, "." ) != 0 ) {
                sl_add( &fd->dirs, rec.alias[0] ? rec.alias : rec.name );
            }
        } while ( sys_find_next( handle, &rec ) == 0 );
        sys_find_close( handle );
    }
    for ( drv = 0; drv < 26; drv++ ) {
        if ( sys_drive_valid( drv ) ) {
            drive[0] = '[';
            drive[1] = '-';
            drive[2] = (char)('A' + drv);
            drive[3] = '-';
            drive[4] = ']';
            drive[5] = 0;
            sl_add( &fd->dirs, drive );
        }
    }
    sl_sort( &fd->files );
    sl_sort( &fd->dirs );
}

static const char *files_item( DLG *dlg, int index )
{
    FDATA *fd = (FDATA *)dlg->data;

    return index < fd->files.count ? fd->files.item[index] : "";
}

static const char *dirs_item( DLG *dlg, int index )
{
    FDATA *fd = (FDATA *)dlg->data;

    return index < fd->dirs.count ? fd->dirs.item[index] : "";
}

/* the lists filled afresh, nothing chosen in either (QBasic 1.1's: the
   first arrow chooses the first entry) */
static void refresh( DLG *dlg, int with_files )
{
    FDATA *fd = (FDATA *)dlg->data;

    fill_lists( fd, with_files );
    if ( fd->files_ctl >= 0 ) {
        dlg->ctl[fd->files_ctl].count = fd->files.count;
        dlg->ctl[fd->files_ctl].sel = -1;
        dlg->ctl[fd->files_ctl].top = 0;
    }
    dlg->ctl[fd->dirs_ctl].count = fd->dirs.count;
    dlg->ctl[fd->dirs_ctl].sel = -1;
    dlg->ctl[fd->dirs_ctl].top = 0;
}

/* After another directory or pattern: the lists afresh, the pattern in
   the name field and the focus there - QBasic 1.1's Open and Save As
   (Save As shows "*.BAS" too). */
static void file_moved( DLG *dlg )
{
    FDATA *fd = (FDATA *)dlg->data;

    str_cpy( fd->name, fd->pattern );
    refresh( dlg, fd->files_ctl >= 0 );
    dlg->focus = fd->name_ctl;
    dlg_edit_fresh( &dlg->ctl[fd->name_ctl] );
}

static int change_to( const char *where )
{
    char path[PATH_MAX];
    unsigned int len;

    if ( where[0] == '[' && where[1] == '-' ) {
        sys_set_drive( ch_upper( where[2] ) - 'A' );
        return 1;
    }
    str_cpyn( path, where, sizeof( path ) );
    len = str_len( path );
    if ( len == 2 && path[1] == ':' ) {
        if ( !sys_drive_valid( ch_upper( path[0] ) - 'A' ) ) {
            return 0;
        }
        sys_set_drive( ch_upper( path[0] ) - 'A' );
        return 1;
    }
    if ( path[1] == ':' && sys_drive_valid( ch_upper( path[0] ) - 'A' ) ) {
        sys_set_drive( ch_upper( path[0] ) - 'A' );
    }
    return sys_chdir( path ) == 0;
}

/* Another directory or drive made current, and read once to see that it
   answers.  A drive that will not is asked about over the dialog, as
   QBasic 1.1 asks (msg_disk_retry()): Retry tries again, Cancel goes back to
   the directory the dialog shows, its lists, name and focus as they were.
   -> 1 moved, 0 not (no such directory), -1 Cancel */
static int enter_dir( DLG *dlg, const char *where )
{
    FDATA *fd = (FDATA *)dlg->data;
    FINDREC rec;
    uint32_t handle;
    int moved, answer;

    for ( ;; ) {
        sys_crit_since();                       /* none left from before */
        moved = change_to( where );
        if ( moved && sys_find_first( "*.*", ATTR_DIR, &rec, &handle ) == 0 ) {
            sys_find_close( handle );
        }
        answer = msg_disk_retry();
        if ( answer < 0 ) {
            return moved;
        }
        if ( answer == 0 ) {
            change_to( fd->dirtext );
            return -1;
        }
    }
}

/* A typed name's attributes, a drive that will not answer asked about as
   enter_dir() asks.  -> 0 found, 1 not there, -1 Cancel */
static int name_attr( const char *name, uint16_t *attr )
{
    int answer;

    for ( ;; ) {
        sys_crit_since();                       /* none left from before */
        if ( sys_get_attr( name, attr ) == 0 ) {
            return 0;
        }
        answer = msg_disk_retry();
        if ( answer < 0 ) {
            return 1;
        }
        if ( answer == 0 ) {
            return -1;
        }
    }
}

/* The entry chosen in a list, into the name field as QBasic 1.1 puts it:
   a file by its name; a directory as "SUB1\" and a drive as "C:", each
   with the pattern after it in Open ("SUB1\*.BAS", "C:*.BAS"). */
static void file_changed( DLG *dlg, int ctl )
{
    FDATA *fd = (FDATA *)dlg->data;
    CTL *name = &dlg->ctl[fd->name_ctl];
    int sel = dlg->ctl[ctl].sel;
    const char *item;

    if ( ctl == fd->files_ctl && sel >= 0 && sel < fd->files.count ) {
        str_cpyn( fd->name, fd->files.item[sel], sizeof( fd->name ) );
    } else if ( ctl == fd->dirs_ctl && sel >= 0 && sel < fd->dirs.count ) {
        item = fd->dirs.item[sel];
        if ( item[0] == '[' && item[1] == '-' ) {
            fd->name[0] = item[2];
            fd->name[1] = ':';
            fd->name[2] = 0;
        } else {
            str_cpyn( fd->name, item, sizeof( fd->name ) );
            str_catn( fd->name, "\\", sizeof( fd->name ) );
        }
        if ( fd->files_ctl >= 0 ) {
            str_catn( fd->name, fd->pattern, sizeof( fd->name ) );
        }
    } else {
        return;
    }
    dlg_edit_fresh( name );
}

static int has_wild( const char *name )
{
    return str_chr( name, '*' ) != NULL || str_chr( name, '?' ) != NULL;
}

static int file_activate( DLG *dlg, int ctl )
{
    FDATA *fd = (FDATA *)dlg->data;
    char where[PATH_MAX];
    const char *pattern;
    uint16_t attr;
    char *last;
    unsigned int len;
    int dir_named, moved, found = 1;

    if ( dlg->ctl[ctl].type == CT_BUTTON && dlg->ctl[ctl].id == ID_CANCEL ) {
        return ID_CANCEL;
    }
    dlg->stay = 1;                              /* not OK yet, but for a file named */
    if ( ctl == fd->dirs_ctl && dlg->ctl[ctl].sel >= 0 && dlg->ctl[ctl].sel < fd->dirs.count ) {
        if ( enter_dir( dlg, fd->dirs.item[dlg->ctl[ctl].sel] ) > 0 ) {
            file_moved( dlg );
        }
        return 0;
    }
    if ( ctl == fd->files_ctl || ctl == fd->dirs_ctl ) {
        file_changed( dlg, ctl );               /* nothing chosen: the name as it is */
    }
    if ( fd->name[0] == 0 ) {
        return 0;
    }
    /* The field is left as typed until the drive has answered: a Cancel
       in the box about the drive keeps it so, as QBasic 1.1's does. */
    if ( has_wild( fd->name ) ) {
        where[0] = 0;
        last = str_rchr( fd->name, '\\' );
        if ( last ) {
            pattern = last + 1;
            len = (unsigned int)(last - fd->name);
            if ( len == 0 || (len == 2 && fd->name[1] == ':') ) {
                len++;                          /* \*.BAS, C:\*.BAS: the root, not C:'s directory */
            }
            str_cpyn( where, fd->name, len + 1 );
        } else if ( fd->name[1] == ':' ) {
            pattern = fd->name + 2;
            str_cpyn( where, fd->name, 3 );
        } else {
            pattern = fd->name;
        }
        if ( where[0] && enter_dir( dlg, where ) < 0 ) {
            return 0;
        }
        str_cpyn( fd->pattern, pattern, sizeof( fd->pattern ) );
        file_moved( dlg );
        return 0;
    }
    /* a directory: "SUB1", "C:", or one ending in "\" as the list puts
       it there ("SUB1\", "..\"), the "\" dropped but for the root's */
    str_cpyn( where, fd->name, sizeof( where ) );
    len = str_len( where );
    dir_named = where[len - 1] == '\\' || where[len - 1] == '/';
    if ( dir_named && len > 1 && where[len - 2] != ':' ) {
        where[len - 1] = 0;
    }
    if ( !dir_named && !(len == 2 && where[1] == ':') ) {
        found = name_attr( where, &attr );
        if ( found < 0 ) {
            return 0;
        }
    }
    if ( dir_named || (len == 2 && where[1] == ':') || (found == 0 && (attr & ATTR_DIR)) ) {
        moved = enter_dir( dlg, where );
        if ( moved > 0 ) {
            file_moved( dlg );
        } else if ( moved == 0 ) {
            str_cpy( fd->name, where );         /* no such directory: the name as it went */
        }
        return 0;
    }
    if ( !make_path( fd->name, fd->result ) ) {
        msg_box( "Bad file name", MB_OK, 1 );   /* too long a path */
        return 0;
    }
    /* a name with no extension is a .BAS file */
    last = str_rchr( fd->result, '\\' );
    if ( str_chr( last ? last : fd->result, '.' ) == NULL
      && !str_catn( fd->result, ".BAS", sizeof( fd->result ) ) ) {
        msg_box( "Bad file name", MB_OK, 1 );
        return 0;
    }
    /* a directory that is not there is said over the dialog, which stays
       for the name to be put right - QBasic 1.1's Open and Save As; a
       missing file is the caller's to say, the dialog gone */
    last = str_rchr( fd->result, '\\' );
    if ( last != NULL && last > fd->result + 2 ) {
        char dir[PATH_MAX];

        str_cpyn( dir, fd->result, (unsigned int)(last - fd->result) + 1 );
        if ( sys_get_attr( dir, &attr ) != 0 || !(attr & ATTR_DIR) ) {
            msg_box( err_text( ERR_NOPATH ), MB_OK, 1 );
            return 0;
        }
    }
    return ID_OK;
}

/* Open's and Save As's run: the lists filled, the box run, the full name
   chosen into "path" on OK; on Cancel the drive and directory the box
   started in are made current again (QBasic 1.1's: Esc keeps no change
   of directory).  -> 1 for OK */
static int file_dlg_run( DLG *dlg, FDATA *fd, char *path )
{
    int answer;

    cur_dir( fd->start, sizeof( fd->start ) );
    dlg->data = fd;
    dlg->changed = file_changed;
    dlg->activate = file_activate;
    refresh( dlg, fd->files_ctl >= 0 );
    answer = dlg_run( dlg );
    if ( answer == ID_OK ) {
        str_cpy( path, fd->result );
    } else {
        change_to( fd->start );
    }
    sl_free( &fd->files );
    sl_free( &fd->dirs );
    return answer == ID_OK;
}

int dlg_open( char *path )
{
    static FDATA fd;
    CTL ctl[9];
    DLG dlg;

    mem_set( &fd, 0, sizeof( fd ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    str_cpy( fd.pattern, "*.BAS" );
    str_cpy( fd.name, fd.pattern );
    fd.name_ctl = 1;
    fd.files_ctl = 3;
    fd.dirs_ctl = 4;
    put( &ctl[0], CT_LABEL, 2, 2, 0, "File &Name:" );
    put( &ctl[1], CT_EDIT, 2, 14, 50, NULL );
    ctl[1].buf = fd.name;
    ctl[1].max = PATH_MAX;
    put( &ctl[2], CT_TEXT, 4, 2, 0, fd.dirtext );
    put( &ctl[3], CT_LIST, 6, 2, 45, "&Files" );
    ctl[3].height = 10;
    ctl[3].columns = 3;
    ctl[3].item = files_item;
    put( &ctl[4], CT_LIST, 6, 49, 16, "&Dirs/Drives" );
    ctl[4].height = 10;
    ctl[4].item = dirs_item;
    button( &ctl[5], 18, 12, " OK ", ID_OK, 1 );
    button( &ctl[6], 18, 28, " Cancel ", ID_CANCEL, 0 );
    button( &ctl[7], 18, 48, " &Help ", ID_HELP, 0 );
    dlg.title = "Open";
    dlg.top = 2;
    dlg.left = 6;
    dlg.rows = 20;
    dlg.cols = 67;
    dlg.sep = 17;
    dlg.ctl = ctl;
    dlg.nctl = 8;
    dlg.focus = 1;
    dlg.help = "d.open";
    return file_dlg_run( &dlg, &fd, path );
}

int dlg_saveas( char *path )
{
    static FDATA fd;
    CTL ctl[7];
    DLG dlg;
    const char *last;

    mem_set( &fd, 0, sizeof( fd ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    if ( path[0] ) {
        last = str_rchr( path, '\\' );
        str_cpyn( fd.name, last ? last + 1 : path, sizeof( fd.name ) );
    }
    str_cpy( fd.pattern, "*.BAS" );                 /* the name field after another directory */
    fd.name_ctl = 1;
    fd.files_ctl = -1;
    fd.dirs_ctl = 3;
    put( &ctl[0], CT_LABEL, 2, 2, 0, "File &Name:" );
    put( &ctl[1], CT_EDIT, 2, 14, 25, NULL );
    ctl[1].buf = fd.name;
    ctl[1].max = PATH_MAX;
    put( &ctl[2], CT_TEXT, 4, 2, 0, fd.dirtext );
    put( &ctl[3], CT_LIST, 6, 13, 16, "&Dirs/Drives" );
    ctl[3].height = 9;
    ctl[3].item = dirs_item;
    button( &ctl[4], 16, 7, " OK ", ID_OK, 1 );
    button( &ctl[5], 16, 17, " Cancel ", ID_CANCEL, 0 );
    button( &ctl[6], 16, 31, " &Help ", ID_HELP, 0 );
    dlg.title = "Save As";
    dlg.top = 3;
    dlg.left = 19;
    dlg.rows = 18;
    dlg.cols = 42;
    dlg.sep = 15;
    dlg.ctl = ctl;
    dlg.nctl = 7;
    dlg.focus = 1;
    dlg.help = "d.saveas";
    return file_dlg_run( &dlg, &fd, path );
}

/* ------------------------------------------------------------------ */
/* Print                                                               */
/* ------------------------------------------------------------------ */

static int print_what = 3;

static int print_lines( uint32_t handle, DOC *doc, POS from, POS to )
{
    unsigned int line, start, end, done;
    LINE *text;
    int rc = 0;

    for ( line = from.line; line <= to.line && line < doc->count && rc == 0; line++ ) {
        text = doc_line( doc, line );
        start = line == from.line ? from.col : 0;
        end = line == to.line ? to.col : text->len;
        if ( end > text->len ) {
            end = text->len;
        }
        if ( end > start ) {
            rc = sys_write( handle, text->text + start, end - start, &done );
        }
        if ( rc == 0 ) {
            rc = sys_write( handle, "\r\n", 2, &done );
        }
    }
    return rc;
}

void dlg_print( void )
{
    CTL ctl[6];
    DLG dlg;
    VIEW *view = app_view();
    POS from, to;
    uint32_t handle;
    unsigned int done;
    int rc = 0, t;

    mem_set( &dlg, 0, sizeof( dlg ) );
    print_what = view_has_sel( view ) ? 1 : 3;
    put( &ctl[0], CT_RADIO, 2, 7, 0, "&Selected Text Only" );
    ctl[0].value = &print_what;
    ctl[0].id = 1;
    put( &ctl[1], CT_RADIO, 3, 7, 0, "&Current Window" );
    ctl[1].value = &print_what;
    ctl[1].id = 2;
    put( &ctl[2], CT_RADIO, 4, 7, 0, "&Entire Program" );
    ctl[2].value = &print_what;
    ctl[2].id = 3;
    button( &ctl[3], 7, 3, " OK ", ID_OK, 1 );
    button( &ctl[4], 7, 11, " Cancel ", ID_CANCEL, 0 );
    button( &ctl[5], 7, 23, " &Help ", ID_HELP, 0 );
    dlg.title = "Print";
    dlg.top = 7;
    dlg.left = 20;
    dlg.rows = 9;
    dlg.cols = 34;
    dlg.sep = 6;
    dlg.ctl = ctl;
    dlg.nctl = 6;
    dlg.focus = print_what - 1;
    dlg.help = "d.print";
    if ( dlg_run( &dlg ) != ID_OK ) {
        return;
    }
    rc = sys_open_write( "PRN", &handle );
    if ( rc != 0 ) {
        msg_box( "The printer could not be reached.", MB_OK, 1 );
        return;
    }
    if ( print_what == 1 && view_has_sel( view ) ) {
        view_sel_range( view, &from, &to );
        rc = print_lines( handle, view->doc, from, to );
    } else if ( print_what == 2 || print_what == 1 ) {
        from.line = 0;
        from.col = 0;
        to.line = view->doc->count - 1;
        to.col = doc_line( view->doc, to.line )->len;
        rc = print_lines( handle, view->doc, from, to );
    } else {
        for ( t = 0; t < ptext.ntexts && rc == 0; t++ ) {
            DOC *doc = ptext.texts[t];
            from.line = 0;
            from.col = 0;
            to.line = doc->count - 1;
            to.col = doc_line( doc, to.line )->len;
            rc = print_lines( handle, doc, from, to );
        }
    }
    if ( rc == 0 ) {
        rc = sys_write( handle, "\f", 1, &done );
    }
    sys_close( handle );
    if ( rc != 0 ) {
        msg_box( "The printer could not be written to.", MB_OK, 1 );
    }
}

/* ------------------------------------------------------------------ */
/* Make EXE File                                                       */
/* ------------------------------------------------------------------ */

static int make_debug = 1;

/* QuickBASIC 4.5's dialog as its Easy Menus have it: the file's name and
   Produce Debug Code (there is only the stand-alone kind of .EXE here) */
int dlg_makeexe( char *path, int *debug )
{
    CTL ctl[7];
    DLG dlg;
    int answer;

    mem_set( &dlg, 0, sizeof( dlg ) );
    put( &ctl[0], CT_LABEL, 2, 2, 0, "EXE File &Name:" );
    put( &ctl[1], CT_EDIT, 2, 18, 46, NULL );
    ctl[1].buf = path;
    ctl[1].max = PATH_MAX;
    put( &ctl[2], CT_CHECK, 5, 4, 0, "Produce &Debug Code" );
    ctl[2].value = &make_debug;
    button( &ctl[3], 9, 4, " &Make EXE ", ID_OK, 1 );
    button( &ctl[4], 9, 19, " Make EXE and E&xit ", ID_MAKEEXIT, 0 );
    button( &ctl[5], 9, 43, " Cancel ", ID_CANCEL, 0 );
    button( &ctl[6], 9, 56, " &Help ", ID_HELP, 0 );
    dlg.title = "Make EXE File";
    dlg.top = 7;
    dlg.left = 6;
    dlg.rows = 11;
    dlg.cols = 67;
    dlg.sep = 8;
    dlg.ctl = ctl;
    dlg.nctl = 7;
    dlg.focus = 1;
    dlg.help = "d.makeexe";
    answer = dlg_run( &dlg );
    *debug = make_debug;
    return answer == ID_OK || answer == ID_MAKEEXIT ? answer : 0;
}

/* ------------------------------------------------------------------ */
/* New SUB, New FUNCTION                                               */
/* ------------------------------------------------------------------ */

int dlg_newproc( int kind, char *name )
{
    static char buf[NAME_MAX + 2];
    CTL ctl[5];
    DLG dlg;
    char word[NAME_MAX + 2];

    mem_set( &dlg, 0, sizeof( dlg ) );
    view_word_at( app_view(), word, sizeof( word ) );
    str_cpy( buf, kw_lookup( word, str_len( word ) ) < 0 ? word : "" );
    put( &ctl[0], CT_LABEL, 2, 2, 0, "&Name:" );
    put( &ctl[1], CT_EDIT, 2, 9, 26, NULL );
    ctl[1].buf = buf;
    ctl[1].max = NAME_MAX + 1;
    button( &ctl[2], 6, 3, " OK ", ID_OK, 1 );
    button( &ctl[3], 6, 13, " Cancel ", ID_CANCEL, 0 );
    button( &ctl[4], 6, 27, " &Help ", ID_HELP, 0 );
    dlg.title = kind == PK_SUB ? "New SUB" : "New FUNCTION";
    dlg.top = 8;
    dlg.left = 21;
    dlg.rows = 8;
    dlg.cols = 38;
    dlg.sep = 5;
    dlg.ctl = ctl;
    dlg.nctl = 5;
    dlg.focus = 1;
    dlg.help = kind == PK_SUB ? "d.newsub" : "d.newfunc";
    if ( dlg_run( &dlg ) != ID_OK ) {
        return 0;
    }
    if ( buf[0] == 0 ) {
        msg_box( "A name is needed.", MB_OK, 1 );  /* QBasic 1.1 says so, the box gone */
        return 0;
    }
    str_cpy( name, buf );
    return 1;
}

/* ------------------------------------------------------------------ */
/* SUBs                                                                */
/* ------------------------------------------------------------------ */

static char subs_info[PATH_MAX + 64];
static char subs_line[NAME_MAX + 8];

static const char *subs_item( DLG *dlg, int index )
{
    (void)dlg;
    if ( index == 0 ) {
        return ptext.name;
    }
    str_cpy( subs_line, "  " );
    str_catn( subs_line, ptext.texts[index]->pname, sizeof( subs_line ) );
    return subs_line;
}

static void subs_changed( DLG *dlg, int ctl )
{
    int sel = dlg->ctl[1].sel;

    (void)ctl;
    if ( sel == 0 ) {
        str_cpyn( subs_info, ptext.name, sizeof( subs_info ) );
        str_catn( subs_info, " is the program's main module", sizeof( subs_info ) );
    } else {
        str_cpyn( subs_info, ptext.texts[sel]->pname, sizeof( subs_info ) );
        str_catn( subs_info, ptext.texts[sel]->pkind == PK_SUB ? " is a SUB in " : " is a FUNCTION in ",
                  sizeof( subs_info ) );
        str_catn( subs_info, ptext.name, sizeof( subs_info ) );
    }
}

static int subs_activate( DLG *dlg, int ctl )
{
    int sel = dlg->ctl[1].sel;
    char text[120];

    if ( dlg->ctl[ctl].type == CT_LIST || dlg->ctl[ctl].id == ID_OK ) {
        return ID_OK;                               /* the list's Enter, Edit in Active */
    }
    /* Delete, as QBasic 1.1's: the main module is the whole program,
       put away as New does (the question about changes first); a SUB or
       FUNCTION goes after a question with OK, Cancel and Help.  Either
       way the box then starts again: the first entry chosen, the focus
       on the list. */
    if ( dlg->ctl[ctl].id == ID_NO ) {
        if ( sel == 0 ) {
            app_unload();
        } else if ( sel > 0 && sel < ptext.ntexts ) {
            str_cpy( text, "Delete " );
            str_catn( text, ptext.texts[sel]->pname, sizeof( text ) );
            str_catn( text, " and all of its lines?", sizeof( text ) );
            if ( msg_box( text, MB_OKCANCEL, 1 ) == ID_OK ) {
                int index;
                for ( index = 0; index < 3; index++ ) {
                    if ( views[index].text == sel ) {
                        view_show_text( &views[index], 0 );
                    } else if ( views[index].text > sel ) {
                        views[index].text--;
                    }
                }
                prog_delete_proc( sel );
                app_edited();
            }
        }
        dlg->ctl[1].count = ptext.ntexts;
        dlg->ctl[1].sel = 0;
        dlg->ctl[1].top = 0;
        dlg->focus = 1;
        subs_changed( dlg, 1 );
        return 0;
    }
    return 0;
}

int dlg_subs( void )
{
    CTL ctl[8];
    DLG dlg;
    int answer;

    mem_set( &dlg, 0, sizeof( dlg ) );
    /* QBasic 1.1's letters: C for the list, A for Edit in Active */
    put( &ctl[0], CT_LABEL, 2, 2, 0, "&Choose the part of the program to edit" );
    put( &ctl[1], CT_LIST, 3, 2, 70, NULL );
    ctl[1].height = 11;
    ctl[1].columns = 3;
    ctl[1].count = ptext.ntexts;
    ctl[1].item = subs_item;
    put( &ctl[2], CT_TEXT, 14, 2, 0, subs_info );
    button( &ctl[3], 16, 6, " Edit in &Active ", ID_OK, 1 );
    button( &ctl[4], 16, 29, " &Delete ", ID_NO, 0 );
    button( &ctl[5], 16, 45, " Cancel ", ID_CANCEL, 0 );
    button( &ctl[6], 16, 60, " &Help ", ID_HELP, 0 );
    dlg.title = "SUBs";
    dlg.top = 2;
    dlg.left = 3;
    dlg.rows = 18;
    dlg.cols = 74;
    dlg.sep = 15;
    dlg.ctl = ctl;
    dlg.nctl = 7;
    dlg.focus = 1;
    dlg.help = "d.subs";
    dlg.changed = subs_changed;
    dlg.activate = subs_activate;
    subs_changed( &dlg, 1 );
    answer = dlg_run( &dlg );
    return answer == ID_OK ? ctl[1].sel : -1;
}

/* ------------------------------------------------------------------ */
/* Find and Change                                                     */
/* ------------------------------------------------------------------ */

static char find_text[128], change_text[128];
static int  match_case, whole_word, have_find;

int find_can_repeat( void )
{
    return 1;
}

static int word_ch( int ch )
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')
           || ch == '_' || ch == '.';
}

static int match_at( LINE *line, unsigned int at, unsigned int len )
{
    unsigned int pos;
    int lhs, rhs;

    if ( at + len > line->len ) {
        return 0;
    }
    for ( pos = 0; pos < len; pos++ ) {
        lhs = (uint8_t)line->text[at + pos];
        rhs = (uint8_t)find_text[pos];
        if ( !match_case ) {
            lhs = ch_upper( lhs );
            rhs = ch_upper( rhs );
        }
        if ( lhs != rhs ) {
            return 0;
        }
    }
    if ( whole_word ) {
        if ( at > 0 && word_ch( (uint8_t)line->text[at - 1] ) ) {
            return 0;
        }
        if ( at + len < line->len && word_ch( (uint8_t)line->text[at + len] ) ) {
            return 0;
        }
    }
    return 1;
}

/* the next match in a text at or after "from"; 1 = found */
static int search_text( DOC *doc, POS from, POS *found )
{
    unsigned int len = str_len( find_text ), line, at;
    LINE *text;

    if ( len == 0 ) {
        return 0;
    }
    for ( line = from.line; line < doc->count; line++ ) {
        text = doc_line( doc, line );
        for ( at = line == from.line ? from.col : 0; at + len <= text->len; at++ ) {
            if ( match_at( text, at, len ) ) {
                found->line = line;
                found->col = at;
                return 1;
            }
        }
    }
    return 0;
}

/* QBasic looks through the whole program: on from the cursor in this
   text, then through the texts that follow it, and round again to the
   cursor.  -> the text it is in, or -1 */
static int search_program( int text, POS from, POS *found )
{
    int t, tries;
    POS top;

    top.line = 0;
    top.col = 0;
    if ( search_text( ptext.texts[text], from, found ) ) {
        return text;
    }
    for ( tries = 1, t = text; tries <= ptext.ntexts; tries++ ) {
        t = (t + 1) % ptext.ntexts;
        if ( t == text ) {
            if ( search_text( ptext.texts[t], top, found )
                 && (found->line < from.line || (found->line == from.line && found->col < from.col)) ) {
                return t;
            }
            return -1;
        }
        if ( search_text( ptext.texts[t], top, found ) ) {
            return t;
        }
    }
    return -1;
}

static void select_match( VIEW *view, int text, POS at )
{
    LINE *line;
    unsigned int start;

    if ( view->text != text ) {
        view_show_text( view, text );
    }
    /* The match lit, with the cursor at its start.  The window follows as
       for any move (view_keep_visible), first to the column just after
       the match and then to the one just before it, which is where QBasic
       1.1's Find leaves it (measured, LIB2's QBASIC'S VIEW KEYS: a match
       near the window's edge comes in with a column to spare, one far
       off ends 19 columns in). */
    line = doc_line( view->doc, at.line );
    start = doc_col_of( view->doc, line, at.col );
    view->sel = 1;
    view->sel_line = at.line;
    view->sel_col = doc_col_of( view->doc, line, at.col + str_len( find_text ) );
    view->line = at.line;
    view->col = view->sel_col;
    view_keep_visible( view );
    view->col = start > 0 ? start - 1 : 0;
    view_keep_visible( view );
    view->col = start;
    view->want = view->col;
}

static int find_from_cursor( void )
{
    VIEW *view = app_view();
    POS from, found;
    LINE *line;
    int text;

    if ( view->text < 0 ) {
        return 0;
    }
    from = view_pos( view );
    line = doc_line( view->doc, from.line );
    if ( view_has_sel( view ) ) {
        from.col++;                             /* past the match that is lit */
    }
    if ( from.col > line->len ) {
        from.col = line->len;
    }
    text = search_program( view->text, from, &found );
    if ( text < 0 ) {
        msg_box( "Match not found", MB_OK, 1 );
        return 0;
    }
    select_match( view, text, found );
    return 1;
}

void find_again( void )
{
    if ( !have_find || find_text[0] == 0 ) {
        dlg_find( 0 );
        return;
    }
    find_from_cursor();
}

/* one match: Change, Skip or Cancel, in a box low on the screen */
static int ask_change( void )
{
    CTL ctl[5];
    DLG dlg;
    int row;

    mem_set( &dlg, 0, sizeof( dlg ) );
    put( &ctl[0], CT_TEXT, 1, 1, 0, "" );
    button( &ctl[1], 3, 4, " &Change ", ID_YES, 1 );
    button( &ctl[2], 3, 16, " &Skip ", ID_NO, 0 );
    button( &ctl[3], 3, 28, " Cancel ", ID_CANCEL, 0 );
    button( &ctl[4], 3, 41, " &Help ", ID_HELP, 0 );
    dlg.title = "Change";
    /* at the foot of the screen, unless the match is on one of its rows:
       then near the top - QBasic 1.1's, on 25 and 50 lines alike */
    dlg.top = scr_rows - 6;
    row = view_screen_row( app_view() );
    if ( row >= dlg.top && row < dlg.top + 5 ) {
        dlg.top = dlg_top( 2, 5 );
    }
    dlg.placed = 1;
    dlg.left = 13;
    dlg.rows = 5;
    dlg.cols = 53;
    dlg.sep = 2;
    dlg.ctl = ctl;
    dlg.nctl = 5;
    dlg.focus = 1;
    dlg.help = "d.verify";
    return dlg_run( &dlg );
}

/* the lines a Change All could not change, as many as the box names */
#define UNCHANGED_MAX   12
#define UNCHANGED_COLS  64      /* the most the line naming them holds */

typedef struct {
    int          text;
    unsigned int line;          /* 0-based, in its text */
} UNCHANGED;

/* the box after a Change All that met changes it could not make: those
   lines, by the line number the status bar shows in the module or in the
   procedure, and then that the others were made */
static void report_unchanged( const UNCHANGED *list, int named, int total, int changes, int why )
{
    static const char *const reasons[] = { "", "too long", "out of memory", "too long or out of memory" };
    char head[80], where[UNCHANGED_COLS + 24], item[NAME_MAX + 24], num[16];
    const char *lines[3];
    int i, shown = 0, text = -1;

    str_cpy( head, total == 1 ? "The change could not be made on this line (" : "The change could not be made on these lines (" );
    str_catn( head, reasons[why & 3], sizeof( head ) );
    str_catn( head, "):", sizeof( head ) );
    where[0] = 0;
    for ( i = 0; i < named; i++ ) {
        /* "GORILLA.BAS line 12, 40; Center line 3" */
        item[0] = 0;
        if ( list[i].text != text ) {
            if ( i > 0 ) {
                str_catn( item, "; ", sizeof( item ) );
            }
            str_catn( item, list[i].text == 0 ? ptext.name : ptext.texts[list[i].text]->pname, sizeof( item ) );
            str_catn( item, " line ", sizeof( item ) );
        } else {
            str_catn( item, ", ", sizeof( item ) );
        }
        num_fmt_l( (int32_t)(list[i].line + 1), num );
        str_catn( item, num, sizeof( item ) );
        if ( str_len( where ) + str_len( item ) > UNCHANGED_COLS ) {
            break;
        }
        str_catn( where, item, sizeof( where ) );
        text = list[i].text;
        shown++;
    }
    if ( shown < total ) {
        str_catn( where, " and ", sizeof( where ) );
        num_fmt_l( (int32_t)(total - shown), num );
        str_catn( where, num, sizeof( where ) );
        str_catn( where, " more", sizeof( where ) );
    }
    lines[0] = head;
    lines[1] = where;
    lines[2] = "All other changes were made.";
    msg_box_lines( lines, changes > 0 ? 3 : 2, MB_OK, 0 );
}

/* the places change_all follows through a listing (view_relist_line) */
enum { AT_END, AT_START, AT_COUNT };

/* The changes, from the cursor round to it again, each one asked about
   first when "verify" is set.  QBasic 1.1's (measured): Cancel in that
   box ends it with nothing said; otherwise the end is said in a box, over
   the last match asked about, or after Change All with the window at the
   last change made in its own text (or in the procedure a change there
   made).  Either way the window is then put back as it was when the
   Change began - the text, the cursor and the scroll - the cursor moved
   along with any change made before it on its line.
   Each change is listed at once, as the cursor leaving its line would
   list it: keywords in capitals, QBasic's spacing, a name's new case in
   every line, a SUB or FUNCTION line in the module made a procedure.
   The search goes on from the change's end where the listing put it
   (QBasic 1.1 goes on at the column it had, which can be inside its own
   change: "x = b" with b changed to a+b), and the start behind a change
   on its line moves the same way.  A line that then has an error ends
   the Change there, and no box tells of the changes made: the window
   goes to the line, the error is shown, and the cursor stays at the
   error.  Another text a Change All goes through keeps its cursor at the
   start of the line of its last change (QBasic 1.1's, measured). */
static void change_all( int verify )
{
    VIEW *view = app_view();
    int text = view->text, start_text = view->text, wrapped = 0, changes = 0, answer = 0;
    int named = 0, total = 0, why = 0, last_text = -1, moved = 0, failed = 0, made, behind;
    int window_text = view->text, done = 0;     /* the window's text, its last change at done_at */
    unsigned int last_line = 0, back_top = view->top, back_left = view->left, back_col = view->col;
    unsigned int cols[AT_COUNT];        /* followed through the listing */
    POS at = view_pos( view ), found, start = at, done_at = at;
    unsigned int find_len = str_len( find_text ), change_len = str_len( change_text );
    DOC *doc;
    LINE *ln;
    CERR err;
    UNCHANGED list[UNCHANGED_MAX];

    if ( text < 0 ) {
        return;
    }
    if ( at.col > doc_line( view->doc, at.line )->len ) {
        at.col = doc_line( view->doc, at.line )->len;
        start = at;
    }
    for ( ;; ) {
        doc = ptext.texts[text];
        if ( !search_text( doc, at, &found )
             || (wrapped && text == start_text
                 && (found.line > start.line || (found.line == start.line && found.col >= start.col))) ) {
            /* this text done: the next one, and round to where it began */
            if ( wrapped && text == start_text ) {
                break;
            }
            text = (text + 1) % ptext.ntexts;
            at.line = 0;
            at.col = 0;
            if ( text == start_text ) {
                wrapped = 1;
            }
            continue;
        }
        if ( verify ) {
            select_match( view, text, found );
            answer = ask_change();
            if ( answer == ID_CANCEL ) {
                break;
            }
            if ( answer == ID_NO ) {
                at = found;
                at.col += find_len ? find_len : 1;
                continue;
            }
        }
        /* the match and its change in one step: a change that cannot be
           made leaves the match where it was, its line is noted (once),
           and the search goes on past it */
        at = found;
        if ( !doc_replace( doc, &at, find_len, change_text, change_len ) ) {
            why |= doc_line( doc, found.line )->len - find_len + change_len > MAX_LINE ? 1 : 2;
            if ( total == 0 || last_text != text || last_line != found.line ) {
                if ( named < UNCHANGED_MAX ) {
                    list[named].text = text;
                    list[named].line = found.line;
                    named++;
                }
                last_text = text;
                last_line = found.line;
                total++;
            }
            at = found;
            at.col += find_len ? find_len : 1;
            continue;
        }
        behind = text == start_text && found.line == start.line && found.col < start.col;
        if ( behind ) {
            /* where the search began moves with the text before it */
            start.col = found.col + find_len <= start.col ? start.col - find_len + change_len
                                                          : found.col + change_len;
            moved = 1;
        }
        doc->modified = 1;
        ptext.modified = 1;
        app_edited();
        changes++;
        /* the line listed again (QBasic 1.1's, measured: at once, before
           the next match on the same line is looked for), the change's end
           and the start behind it followed */
        cols[AT_END] = at.col;
        cols[AT_START] = start.col;
        if ( !view_relist_line( text, found.line, cols, behind ? AT_COUNT : AT_START, &err ) ) {
            failed = 1;
            break;
        }
        made = view_split_proc( text, found.line );
        if ( made == SPLIT_FAILED ) {
            failed = 2;
            break;
        }
        if ( made >= 0 ) {
            /* the line has gone to a procedure of its own: the search goes
               on at the line now in its place, and where the search began
               moves up with the lines below it */
            if ( text == start_text && start.line >= found.line ) {
                if ( start.line == found.line ) {
                    start.col = 0;
                    moved = 1;
                } else {
                    start.line--;
                }
            }
            at.line = found.line;
            at.col = 0;
            if ( text == window_text ) {
                /* the window goes with the line, as for a line typed, to
                   where typing it leaves the cursor */
                window_text = made;
                done_at.line = ptext.texts[made]->at_line;
                done_at.col = 0;
                done = 1;
            }
            continue;
        }
        /* on from the change's end as listed (a change to nothing that
           the listing puts back is passed over, where QBasic 1.1's Change
           All finds it again for ever) */
        at.col = cols[AT_END];
        if ( behind ) {
            start.col = cols[AT_START];
        }
        /* the cursor of the text changed goes to the start of the line
           (QBasic 1.1's, measured: another text's, wherever it was) */
        if ( text == window_text ) {
            done_at.line = found.line;
            done_at.col = 0;
            done = 1;
        }
        if ( !verify && text != view->text ) {
            doc->at_line = found.line;
            doc->at_col = 0;
        }
    }
    view->sel = 0;
    view_fixup( view->doc );
    if ( failed ) {
        /* the Change ends at the line: an error shown there (a box has
           already said why a procedure could not be made) */
        if ( view->text != text ) {
            view_show_text( view, text );
        }
        if ( failed == 1 ) {
            view_show_error( view, found.line, &err );
        } else {
            view_goto( view, found.line, doc_col_of( view->doc, doc_line( view->doc, found.line ), found.col ), 0 );
            view->want = view->col;
        }
        return;
    }
    if ( answer != ID_CANCEL ) {
        if ( !verify && done ) {
            /* while the box is up the window stands at its last change,
               as Find leaves it at a match (QBasic 1.1's, measured: its
               scroll box there; a procedure the Change made of a line in
               it shown; changes in other texts leave it be) */
            select_match( view, window_text, done_at );
            view->sel = 0;
        }
        if ( total > 0 ) {
            report_unchanged( list, named, total, changes, why );
        } else {
            msg_box( changes ? "Change complete" : "Match not found", MB_OK, 1 );
        }
    }
    if ( view->text != start_text ) {
        view_show_text( view, start_text );
    }
    view->sel = 0;
    view->line = start.line < view->doc->count ? start.line : view->doc->count - 1;
    if ( moved ) {
        /* (a listing may have made the line shorter) */
        ln = doc_line( view->doc, view->line );
        view->col = doc_col_of( view->doc, ln, start.col < ln->len ? start.col : ln->len );
    } else {
        view->col = back_col;
    }
    view->want = view->col;
    view->top = back_top < view->doc->count ? back_top : view->doc->count - 1;
    view->left = back_left;
    view_keep_visible( view );
}

static int find_press( DLG *dlg, int ctl )
{
    int id = dlg->ctl[ctl].id;

    if ( id == ID_CANCEL ) {
        return ID_CANCEL;
    }
    if ( dlg->ctl[1].buf[0] == 0 ) {            /* nothing to look for: the box stays */
        return 0;
    }
    return id;
}

/* the word at the cursor, or the selection on one line, to offer */
static void offer_word( char *out, unsigned int max )
{
    VIEW *view = app_view();
    POS from, to;
    LINE *line;

    out[0] = 0;
    if ( view->text < 0 ) {
        return;
    }
    if ( view_has_sel( view ) ) {
        view_sel_range( view, &from, &to );
        line = doc_line( view->doc, from.line );
        if ( from.line == to.line && to.col - from.col < max ) {
            mem_cpy( out, line->text + from.col, to.col - from.col );
            out[to.col - from.col] = 0;
        }
        return;
    }
    view_word_at( view, out, max );
}

/* The box works on copies, put back only by an answer other than Cancel:
   Esc keeps none of what was typed or ticked (QBasic 1.1's). */
int dlg_find( int change )
{
    CTL ctl[11];
    DLG dlg;
    int answer, count = 0, case_box = match_case, whole_box = whole_word;
    char what[sizeof( find_text )], to[sizeof( change_text )];

    mem_set( &dlg, 0, sizeof( dlg ) );
    offer_word( what, sizeof( what ) );
    if ( what[0] == 0 ) {
        str_cpy( what, find_text );
    }
    str_cpy( to, change_text );
    /* the letters QBasic 1.1's Find and Change have (W is Whole Word) */
    put( &ctl[count++], CT_LABEL, 2, 2, 0, "&Find What:" );
    put( &ctl[count], CT_EDIT, 2, 14, change ? 41 : 42, NULL );
    ctl[count].buf = what;
    ctl[count++].max = sizeof( what );
    if ( change ) {
        put( &ctl[count++], CT_LABEL, 5, 2, 0, "Change &To:" );
        put( &ctl[count], CT_EDIT, 5, 14, 41, NULL );
        ctl[count].buf = to;
        ctl[count++].max = sizeof( to );
        put( &ctl[count], CT_CHECK, 9, 5, 0, "&Match Upper/Lowercase" );
        ctl[count++].value = &case_box;
        put( &ctl[count], CT_CHECK, 9, 37, 0, "&Whole Word" );
        ctl[count++].value = &whole_box;
        button( &ctl[count++], 12, 2, " Find and &Verify ", ID_YES, 1 );
        button( &ctl[count++], 12, 22, " &Change All ", ID_NO, 0 );
        button( &ctl[count++], 12, 37, " Cancel ", ID_CANCEL, 0 );
        button( &ctl[count++], 12, 48, " &Help ", ID_HELP, 0 );
        dlg.title = "Change";
        dlg.top = 5;
        dlg.left = 11;
        dlg.rows = 14;
        dlg.cols = 58;
        dlg.sep = 11;
        dlg.help = "d.change";
    } else {
        put( &ctl[count], CT_CHECK, 6, 5, 0, "&Match Upper/Lowercase" );
        ctl[count++].value = &case_box;
        put( &ctl[count], CT_CHECK, 6, 38, 0, "&Whole Word" );
        ctl[count++].value = &whole_box;
        button( &ctl[count++], 9, 9, " OK ", ID_OK, 1 );
        button( &ctl[count++], 9, 24, " Cancel ", ID_CANCEL, 0 );
        button( &ctl[count++], 9, 42, " &Help ", ID_HELP, 0 );
        dlg.title = "Find";
        dlg.top = 7;
        dlg.left = 10;
        dlg.rows = 11;
        dlg.cols = 59;
        dlg.sep = 8;
        dlg.help = "d.find";
    }
    dlg.ctl = ctl;
    dlg.nctl = count;
    dlg.focus = 1;
    dlg.activate = find_press;
    answer = dlg_run( &dlg );
    if ( answer == ID_CANCEL || what[0] == 0 ) {
        return 0;
    }
    str_cpy( find_text, what );
    str_cpy( change_text, to );
    match_case = case_box;
    whole_word = whole_box;
    have_find = 1;
    if ( !change ) {
        find_from_cursor();
        return 1;
    }
    change_all( answer == ID_YES );
    return 1;
}

/* ------------------------------------------------------------------ */
/* Display                                                             */
/* ------------------------------------------------------------------ */

static const char *colour_names[16] = {
    "Black", "Blue", "Green", "Cyan", "Red", "Magenta", "Brown", "White",
    "Gray", "BrBlue", "BrGreen", "BrCyan", "BrRed", "Pink", "Yellow", "BrWhite"
};

static const char *colour_item( DLG *dlg, int index )
{
    (void)dlg;
    return colour_names[index & 15];
}

static int     disp_part = 1;
static uint8_t disp_attr[4];        /* [1] normal, [2] current, [3] breakpoint */

static void display_pick( DLG *dlg, int ctl )
{
    if ( ctl >= 2 && ctl <= 4 ) {           /* another part: its colours in the lists */
        dlg->ctl[8].sel = disp_attr[disp_part] & 0x0F;
        dlg->ctl[9].sel = (disp_attr[disp_part] >> 4) & 0x07;
    } else if ( ctl == 8 || ctl == 9 ) {    /* a colour chosen: the sample shows it */
        disp_attr[disp_part] = (uint8_t)((dlg->ctl[9].sel << 4) | dlg->ctl[8].sel);
    }
    dlg->ctl[5].attr = disp_attr[1];
    dlg->ctl[6].attr = disp_attr[2];
    dlg->ctl[7].attr = disp_attr[3];
}

void dlg_display( void )
{
    CTL ctl[17];
    DLG dlg;
    char tabs[8];
    int bars = scroll_bars, ok;
    unsigned int value;

    mem_set( &dlg, 0, sizeof( dlg ) );
    disp_attr[1] = pal.text;
    disp_attr[2] = pal.current;
    disp_attr[3] = pal.bkpt;
    disp_part = 1;
    num_fmt_l( tab_size, tabs );
    put( &ctl[0], CT_FRAME, 1, 2, 56, "Colors" );
    ctl[0].height = 14;
    put( &ctl[1], CT_FRAME, 16, 2, 56, "Display Options" );
    ctl[1].height = 3;
    put( &ctl[2], CT_RADIO, 4, 4, 0, "&1." );
    ctl[2].value = &disp_part;
    ctl[2].id = 1;
    put( &ctl[3], CT_RADIO, 6, 4, 0, "&2." );
    ctl[3].value = &disp_part;
    ctl[3].id = 2;
    put( &ctl[4], CT_RADIO, 8, 4, 0, "&3." );
    ctl[4].value = &disp_part;
    ctl[4].id = 3;
    put( &ctl[5], CT_SAMPLE, 4, 11, 0, " Normal Text       " );
    put( &ctl[6], CT_SAMPLE, 6, 11, 0, " Current Statement " );
    put( &ctl[7], CT_SAMPLE, 8, 11, 0, " Breakpoint Lines  " );
    /* the names over the lists a column right of the middle, as QBasic
       1.1 has them (the space before each) */
    put( &ctl[8], CT_LIST, 3, 31, 11, " &Foreground" );
    ctl[8].height = 10;
    ctl[8].count = 16;
    ctl[8].item = colour_item;
    put( &ctl[9], CT_LIST, 3, 44, 11, " &Background" );
    ctl[9].height = 10;
    ctl[9].count = 8;
    ctl[9].item = colour_item;
    put( &ctl[10], CT_CHECK, 17, 6, 0, "&Scroll Bars" );
    ctl[10].value = &bars;
    put( &ctl[11], CT_LABEL, 17, 39, 0, "&Tab Stops:" );
    put( &ctl[12], CT_EDIT, 17, 50, 3, NULL );
    ctl[12].height = 1;
    ctl[12].buf = tabs;
    ctl[12].max = 3;
    button( &ctl[13], 20, 10, " OK ", ID_OK, 1 );
    button( &ctl[14], 20, 24, " Cancel ", ID_CANCEL, 0 );
    button( &ctl[15], 20, 42, " &Help ", ID_HELP, 0 );
    dlg.title = "Display";
    dlg.top = 1;
    dlg.left = 10;
    dlg.rows = 22;
    dlg.cols = 60;
    dlg.sep = 19;
    dlg.ctl = ctl;
    dlg.nctl = 16;
    dlg.focus = 2;
    dlg.help = "d.display";
    dlg.changed = display_pick;
    display_pick( &dlg, 2 );
    for ( ;; ) {
        if ( dlg_run( &dlg ) != ID_OK ) {
            return;
        }
        value = dec_parse( tabs, &ok );
        if ( ok && value >= 1 && value <= 99 ) {
            break;
        }
        msg_box( "Tab stops go from 1 to 99.", MB_OK, 0 );
        dlg.focus = 12;
    }
    tab_size = (int)value;
    scroll_bars = bars;
    pal.text = disp_attr[1];
    pal.frame = disp_attr[1];
    pal.current = disp_attr[2];
    pal.bkpt = disp_attr[3];
    pal.bkpt_current = (uint8_t)((disp_attr[3] & 0xF0) | (disp_attr[2] & 0x0F));
    pal.select = (uint8_t)(((disp_attr[1] & 0x07) << 4) | ((disp_attr[1] >> 4) & 0x07));
    pal.title = pal.select;
    app_layout();
}

/* ------------------------------------------------------------------ */
/* Help Path, About, and the welcome                                   */
/* ------------------------------------------------------------------ */

void dlg_helppath( void )
{
    CTL ctl[5];
    DLG dlg;
    char path[PATH_MAX];

    mem_set( &dlg, 0, sizeof( dlg ) );
    str_cpy( path, help_path );
    put( &ctl[0], CT_TEXT, 2, 1, 53, "The directory QBASIC.HLP is in, if QBasic cannot find it:" );
    put( &ctl[1], CT_EDIT, 5, 3, 49, NULL );
    ctl[1].buf = path;
    ctl[1].max = PATH_MAX;
    button( &ctl[2], 8, 10, " OK ", ID_OK, 1 );
    button( &ctl[3], 8, 23, " Cancel ", ID_CANCEL, 0 );
    button( &ctl[4], 8, 40, " &Help ", ID_HELP, 0 );
    dlg.title = "Help Path";
    dlg.top = 7;
    dlg.left = 12;
    dlg.rows = 10;
    dlg.cols = 55;
    dlg.sep = 7;
    dlg.ctl = ctl;
    dlg.nctl = 5;
    dlg.focus = 1;
    dlg.help = "d.helppath";
    if ( dlg_run( &dlg ) == ID_OK ) {
        str_cpy( help_path, path );
        help_init();
    }
}

void dlg_about( void )
{
    CTL ctl[2];
    DLG dlg;

    mem_set( &dlg, 0, sizeof( dlg ) );
    put( &ctl[0], CT_TEXT, 2, 1, 51, "QBasic for PM-DOS\nVersion 1.0\nA BASIC interpreter, part of PM-DOS" );
    button( &ctl[1], 7, 22, "  OK  ", ID_OK, 1 );
    dlg.top = 8;
    dlg.left = 13;
    dlg.rows = 9;
    dlg.cols = 53;
    dlg.sep = 6;
    dlg.ctl = ctl;
    dlg.nctl = 2;
    dlg.focus = 1;
    dlg.help = "d.about";
    dlg_run( &dlg );
}

/* the box at the start: Enter for the Survival Guide, Esc to begin */
int dlg_welcome( void )
{
    static const char enter[] = " Press Enter to read Getting Started ";
    static const char esc[] = " Press Esc to start a program ";
    CTL ctl[3];
    DLG dlg;

    mem_set( &dlg, 0, sizeof( dlg ) );
    put( &ctl[0], CT_TEXT, 2, 1, 56, "Welcome to QBasic for PM-DOS\n\nA BASIC interpreter, part of PM-DOS" );
    button( &ctl[1], 7, (58 - (int)sizeof( enter ) - 1) / 2, enter, ID_OK, 1 );
    button( &ctl[2], 9, (58 - (int)sizeof( esc ) - 1) / 2, esc, ID_CANCEL, 0 );
    dlg.top = 5;
    dlg.left = 12;
    dlg.rows = 11;
    dlg.cols = 58;
    dlg.sep = 8;
    dlg.ctl = ctl;
    dlg.nctl = 3;
    dlg.focus = 1;
    dlg.help = "survival";
    return dlg_run( &dlg ) == ID_OK;
}
