/*
 * DLGS.C - the dialogs: Open, Save As, Find, Replace, Print, Settings,
 * Colors, About, and moving the line between two windows.
 */
#include "edit.h"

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

/* by name, ignoring case; ".." first, drives last */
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

/* ------------------------------------------------------------------ */
/* buttons                                                             */
/* ------------------------------------------------------------------ */

/* a button at "col" of the row, "width" from < to >: a dialog laid out
   as DOS 7's gives each button DOS 7's width, so that the label sits
   where DOS 7's does */
static void put_button( CTL *ctl, int row, int col, int width, const char *text, int id )
{
    ctl->type = CT_BUTTON;
    ctl->row = row;
    ctl->col = col;
    ctl->width = width;
    ctl->text = text;
    ctl->id = id;
}

/* ------------------------------------------------------------------ */
/* Open and Save As                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    STRLIST files, dirs;
    char    name[PATH_MAX];
    char    keep[PATH_MAX];             /* Save As: the name File Name comes back to */
    char    pattern[PATH_MAX];
    char    dirtext[PATH_MAX + 3];      /* "X:\" and the longest directory 7147h gives */
    char    result[PATH_MAX];
    int     files_ctl, dirs_ctl;
    int     save;                       /* Save As, not Open */
    int     dir_room;                   /* the directory line's width, a blank short of the frame */
} FDATA;

/* "X:\DIR" into "max" bytes (at least 4).  0 when the directory does
   not fit */
static int cur_dir( char *out, unsigned int max )
{
    int drv = sys_get_drive();

    out[0] = (char)('A' + drv);
    out[1] = ':';
    out[2] = '\\';
    return sys_get_cwd( drv, out + 3, max - 3 ) == 0;
}

/* a name as typed, made whole: drive, directory and all.  0 when the
   whole of it does not fit in a path - a cut one would name another
   file. */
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

static void fill_lists( FDATA *fd )
{
    FINDREC rec;
    uint32_t handle;
    char spec[PATH_MAX], drive[8];
    int drv;

    sl_free( &fd->files );
    sl_free( &fd->dirs );
    cur_dir( fd->dirtext, sizeof( fd->dirtext ) );
    /* a directory too long for its line is shown by its end */
    str_cpy_tail( fd->dirtext, fd->dirtext, (unsigned int)fd->dir_room + 1 );
    if ( sys_find_first( fd->pattern, ATTR_READONLY | ATTR_ARCHIVE, &rec, &handle ) == 0 ) {
        do {
            if ( !(rec.attr & ATTR_DIR) ) {
                sl_add( &fd->files, short_names ? rec.alias : rec.name );
            }
        } while ( sys_find_next( handle, &rec ) == 0 );
        sys_find_close( handle );
    }
    str_cpy( spec, "*.*" );
    if ( sys_find_first( spec, ATTR_DIR | (ATTR_DIR << 8), &rec, &handle ) == 0 ) {
        do {
            if ( (rec.attr & ATTR_DIR) && str_cmp( rec.name, "." ) != 0 ) {
                sl_add( &fd->dirs, short_names ? rec.alias : rec.name );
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

/* the lists afresh, nothing chosen in them: as in DOS 7's EDIT the
   first arrow in a list chooses its first entry */
static void refresh( DLG *dlg )
{
    FDATA *fd = (FDATA *)dlg->data;

    fill_lists( fd );
    dlg->ctl[fd->files_ctl].count = fd->files.count;
    dlg->ctl[fd->files_ctl].sel = -1;
    dlg->ctl[fd->files_ctl].top = 0;
    dlg->ctl[fd->dirs_ctl].count = fd->dirs.count;
    dlg->ctl[fd->dirs_ctl].sel = -1;
    dlg->ctl[fd->dirs_ctl].top = 0;
}

/* "C:\", "[-A-]", ".." or a directory: go there.  1 = went */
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

/* a list's entry is chosen: not none, and in the list */
static int chosen( const CTL *list )
{
    return list->sel >= 0 && list->sel < list->count;
}

/* A directory or a drive chosen in the list: File Name shows where it
   leads, as DOS 7's EDIT does - "SUB1\*.*" or "C:*.*" in Open, the
   pattern kept, "SUB1\" or "C:" in Save As - and OK goes there.  Open's
   pattern is left off when there is no room for it; a name too long
   for a path leaves File Name empty, so that OK does nothing. */
static void dir_chosen( FDATA *fd, const char *entry )
{
    char text[PATH_MAX];
    unsigned int len;

    if ( entry[0] == '[' && entry[1] == '-' ) {         /* "[-C-]" */
        text[0] = entry[2];
        text[1] = ':';
        text[2] = 0;
    } else if ( !str_cpyn( text, entry, sizeof( text ) ) || !str_catn( text, "\\", sizeof( text ) ) ) {
        fd->name[0] = 0;
        return;
    }
    len = str_len( text );
    if ( !fd->save && !str_catn( text, fd->pattern, sizeof( text ) ) ) {
        text[len] = 0;
    }
    str_cpy( fd->name, text );
}

/* an entry chosen in a list: a file's name, or where a directory leads,
   into File Name */
static void file_changed( DLG *dlg, int ctl )
{
    FDATA *fd = (FDATA *)dlg->data;
    const CTL *list = &dlg->ctl[ctl];

    if ( (ctl != fd->files_ctl && ctl != fd->dirs_ctl) || !chosen( list ) ) {
        return;
    }
    if ( ctl == fd->files_ctl ) {
        str_cpyn( fd->name, fd->files.item[list->sel], sizeof( fd->name ) );
    } else {
        dir_chosen( fd, fd->dirs.item[list->sel] );
    }
    dlg->ctl[1].caret = (int)str_len( fd->name );
    dlg->ctl[1].fresh = 1;
}

/* the directory or the pattern changed: File Name back to Open's
   pattern, or to the name Save As began with, offered whole with the
   caret at its start, so that typing replaces it (measured on DOS 7's) */
static void name_back( DLG *dlg )
{
    FDATA *fd = (FDATA *)dlg->data;

    str_cpy( fd->name, fd->save ? fd->keep : fd->pattern );
    dlg->ctl[1].caret = 0;
    dlg->ctl[1].fresh = 1;
}

static int has_wild( const char *name )
{
    return str_chr( name, '*' ) != NULL || str_chr( name, '?' ) != NULL;
}

/* "\" or "C:\": a root, which has no attributes to ask for */
static int is_root( const char *name )
{
    if ( name[0] && name[1] == ':' ) {
        name += 2;
    }
    return name[0] == '\\' && name[1] == 0;
}

/* OK, or Enter on a list: what the typed name means */
static int file_activate( DLG *dlg, int ctl )
{
    FDATA *fd = (FDATA *)dlg->data;
    uint16_t attr;
    char *last, dir[PATH_MAX];
    unsigned int len;
    int slash;

    if ( dlg->ctl[ctl].type == CT_BUTTON && dlg->ctl[ctl].id == ID_CANCEL ) {
        return ID_CANCEL;
    }
    /* Enter on Directories: the entry chosen into File Name, and the
       default button's call that follows (UI.C's enter_key) goes there
       - the button's work stays in the button's call */
    if ( ctl == fd->dirs_ctl ) {
        file_changed( dlg, ctl );
        return 0;
    }
    if ( ctl == fd->files_ctl ) {
        file_changed( dlg, ctl );
    }
    if ( fd->name[0] == 0 ) {
        return 0;
    }
    if ( has_wild( fd->name ) ) {                  /* a new pattern, maybe elsewhere */
        last = str_rchr( fd->name, '\\' );
        if ( last ) {
            str_cpyn( fd->pattern, last + 1, sizeof( fd->pattern ) );
            /* a root keeps its backslash: "\*.*", "C:\*.*" */
            last[last == fd->name || (last == fd->name + 2 && fd->name[1] == ':') ? 1 : 0] = 0;
            change_to( fd->name );
        } else if ( fd->name[1] == ':' ) {
            char drive[3];
            drive[0] = fd->name[0];
            drive[1] = ':';
            drive[2] = 0;
            change_to( drive );
            str_cpyn( fd->pattern, fd->name + 2, sizeof( fd->pattern ) );
        } else {
            str_cpyn( fd->pattern, fd->name, sizeof( fd->pattern ) );
        }
        name_back( dlg );
        refresh( dlg );
        return 0;
    }
    /* a directory: one chosen in Save As ends in a backslash ("SUB1\",
       "..\"), as only a directory's name can */
    str_cpy( dir, fd->name );
    len = str_len( dir );
    slash = len > 1 && dir[len - 1] == '\\' && !is_root( dir );
    if ( slash ) {
        dir[len - 1] = 0;
    }
    if ( slash || (str_len( dir ) == 2 && dir[1] == ':') || is_root( dir ) || str_cmp( dir, ".." ) == 0
         || (sys_get_attr( dir, &attr ) == 0 && (attr & ATTR_DIR)) ) {
        if ( change_to( dir ) ) {
            name_back( dlg );
            refresh( dlg );
        }
        return 0;
    }
    if ( !make_path( fd->name, fd->result ) ) {
        msg_box2( fd->name, err_text( ERR_TOOLONG ), MB_OK | MB_PATH1 );
        return 0;
    }
    return ID_OK;
}

/* Open and Save As, run: the chosen file's whole name into "path".
   Cancel or Esc goes back to the directory the box began in, as DOS 7's
   EDIT does (measured), so that only OK moves EDIT's directory. */
static int file_box_run( DLG *dlg, char *path )
{
    FDATA *fd = (FDATA *)dlg->data;
    char start[PATH_MAX];
    int known, answer;

    known = cur_dir( start, sizeof( start ) );
    fd->dir_room = dlg->cols - 2 - dlg->ctl[2].col;
    refresh( dlg );
    answer = dlg_run( dlg );
    if ( answer == ID_OK ) {
        str_cpy( path, fd->result );
    } else if ( known ) {
        change_to( start );
    }
    sl_free( &fd->files );
    sl_free( &fd->dirs );
    return answer == ID_OK;
}

int dlg_open( char *path )
{
    static FDATA fd;
    CTL ctl[8];
    DLG dlg;

    mem_set( &fd, 0, sizeof( fd ) );
    mem_set( ctl, 0, sizeof( ctl ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    str_cpy( fd.pattern, "*.TXT" );
    str_cpy( fd.name, fd.pattern );
    fd.files_ctl = 3;
    fd.dirs_ctl = 4;
    ctl[0].type = CT_LABEL; ctl[0].row = 2; ctl[0].col = 2; ctl[0].text = "File &Name:";
    ctl[1].type = CT_EDIT;  ctl[1].row = 2; ctl[1].col = 14; ctl[1].width = 50;
    ctl[1].buf = fd.name;   ctl[1].max = PATH_MAX;
    ctl[2].type = CT_TEXT;  ctl[2].row = 4; ctl[2].col = 2; ctl[2].text = fd.dirtext;
    ctl[3].type = CT_LIST;  ctl[3].row = 5; ctl[3].col = 2; ctl[3].width = 44; ctl[3].height = 11;
    ctl[3].text = "&Files"; ctl[3].item = files_item;
    ctl[4].type = CT_LIST;  ctl[4].row = 5; ctl[4].col = 48; ctl[4].width = 18; ctl[4].height = 11;
    ctl[4].text = "&Dirs/Drives"; ctl[4].item = dirs_item;
    ctl[5].type = CT_BUTTON; ctl[5].row = 17; ctl[5].col = 14; ctl[5].text = "OK";
    ctl[5].id = ID_OK; ctl[5].is_default = 1;
    ctl[6].type = CT_BUTTON; ctl[6].row = 17; ctl[6].col = 26; ctl[6].text = "Cancel";
    ctl[6].id = ID_CANCEL;
    ctl[7].type = CT_BUTTON; ctl[7].row = 17; ctl[7].col = 42; ctl[7].text = "&Help";
    ctl[7].id = ID_HELP;
    dlg.title = "Open";
    dlg.rows = 19;
    dlg.cols = 68;
    dlg.ctl = ctl;
    dlg.nctl = 8;
    dlg.focus = 1;
    dlg.help = HELP_OPEN;
    dlg.data = &fd;
    dlg.changed = file_changed;
    dlg.activate = file_activate;
    return file_box_run( &dlg, path );
}

/* DOS 7's layout, measured: 22 rows of 49 columns; File Name; the
   directory; Existing Files (the directory's files, *.* or the pattern
   typed) beside Directories; OK, Cancel and Help along the bottom */
int dlg_saveas( DOC *doc, char *path )
{
    static FDATA fd;
    CTL ctl[10];
    DLG dlg;
    const char *last;

    mem_set( &fd, 0, sizeof( fd ) );
    mem_set( ctl, 0, sizeof( ctl ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    if ( doc->path[0] ) {
        last = str_rchr( doc->path, '\\' );
        str_cpyn( fd.name, last ? last + 1 : doc->path, sizeof( fd.name ) );
    }
    str_cpy( fd.keep, fd.name );
    str_cpy( fd.pattern, "*.*" );
    fd.save = 1;
    fd.files_ctl = 4;
    fd.dirs_ctl = 6;
    ctl[0].type = CT_LABEL; ctl[0].row = 2; ctl[0].col = 2; ctl[0].text = "File &Name:";
    ctl[1].type = CT_EDIT;  ctl[1].row = 2; ctl[1].col = 14; ctl[1].width = 32;
    ctl[1].buf = fd.name;   ctl[1].max = PATH_MAX;
    ctl[2].type = CT_TEXT;  ctl[2].row = 4; ctl[2].col = 2; ctl[2].text = fd.dirtext;
    ctl[3].type = CT_LABEL; ctl[3].row = 6; ctl[3].col = 3; ctl[3].text = "Existing &Files:";
    ctl[4].type = CT_LIST;  ctl[4].row = 7; ctl[4].col = 2; ctl[4].width = 23; ctl[4].height = 12;
    ctl[4].item = files_item;
    ctl[5].type = CT_LABEL; ctl[5].row = 6; ctl[5].col = 27; ctl[5].text = "&Directories:";
    ctl[6].type = CT_LIST;  ctl[6].row = 7; ctl[6].col = 26; ctl[6].width = 21; ctl[6].height = 12;
    ctl[6].item = dirs_item;
    put_button( &ctl[7], 20, 4, 8, "OK", ID_OK );
    ctl[7].is_default = 1;
    put_button( &ctl[8], 20, 19, 10, "Cancel", ID_CANCEL );
    put_button( &ctl[9], 20, 37, 8, "&Help", ID_HELP );
    dlg.title = "Save As";
    dlg.rows = 22;
    dlg.cols = 49;
    dlg.ctl = ctl;
    dlg.nctl = 10;
    dlg.focus = 1;
    dlg.help = HELP_SAVE;
    dlg.data = &fd;
    dlg.changed = file_changed;
    dlg.activate = file_activate;
    return file_box_run( &dlg, path );
}

/* ------------------------------------------------------------------ */
/* Find and Replace                                                    */
/* ------------------------------------------------------------------ */

static char find_text[128], change_text[128];
static int  match_case, whole_word, have_find;

int find_can_repeat( void )
{
    return have_find && find_text[0];
}

static int word_ch( int ch )
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')
           || ch == '_';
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

/* The next match at or after "from", before "limit"; 1 = found.  The
   first character is compared in the loop, against the two ways it can
   be written, before match_at is called: a call and two more inside it
   for every position was the cost of a search that found nothing. */
static int search_range( DOC *doc, POS from, POS limit, POS *found )
{
    unsigned int len = str_len( find_text ), line, at, end;
    int one = (uint8_t)find_text[0], two = one, ch;
    LINE *text;

    if ( len == 0 ) {
        return 0;
    }
    if ( !match_case ) {
        one = ch_upper( one );
        two = ch_lower( one );
    }
    for ( line = from.line; line < doc->count && line <= limit.line; line++ ) {
        text = doc_line( doc, line );
        at = line == from.line ? from.col : 0;
        end = line == limit.line ? limit.col : text->len;
        for ( ; at + len <= text->len && at <= end; at++ ) {
            if ( line == limit.line && at + len > end && end < text->len ) {
                break;
            }
            ch = (uint8_t)text->text[at];
            if ( ch != one && ch != two ) {
                continue;
            }
            if ( match_at( text, at, len ) ) {
                found->line = line;
                found->col = at;
                return 1;
            }
        }
    }
    return 0;
}

/* from "from" to the end, and then round from the top to "from" */
static int search_wrap( DOC *doc, POS from, POS *found )
{
    POS end, top;

    end.line = doc->count - 1;
    end.col = doc_line( doc, end.line )->len;
    if ( search_range( doc, from, end, found ) ) {
        return 1;
    }
    top.line = 0;
    top.col = 0;
    return search_range( doc, top, from, found );
}

static void select_match( VIEW *view, POS at )
{
    LINE *line = doc_line( view->doc, at.line );

    view->sel = 1;
    view->sel_line = at.line;
    view->sel_col = doc_col_of( view->doc, line, at.col );
    view->line = at.line;
    view->col = doc_col_of( view->doc, line, at.col + str_len( find_text ) );
    view->want = view->col;
    view_keep_visible( view );
}

void find_again( void )
{
    VIEW *view = app_view();
    POS from = view_pos( view ), found;
    LINE *line = doc_line( view->doc, from.line );

    if ( !find_can_repeat() ) {
        dlg_find( 0 );
        return;
    }
    if ( from.col > line->len ) {
        from.col = line->len;
    }
    if ( search_wrap( view->doc, from, &found ) ) {
        select_match( view, found );
    } else {
        msg_box( "Match not found.", MB_OK );
    }
}

/* the word under the cursor, to offer in the Find field */
static void word_at_cursor( char *out, unsigned int max )
{
    VIEW *view = app_view();
    LINE *line = doc_line( view->doc, view->line );
    POS from, to;
    unsigned int start, end;

    out[0] = 0;
    if ( view_has_sel( view ) ) {
        view_sel_range( view, &from, &to );
        if ( from.line == to.line && to.col - from.col < max ) {
            mem_cpy( out, line->text + from.col, to.col - from.col );
            out[to.col - from.col] = 0;
        }
        return;
    }
    start = doc_index_of( view->doc, line, view->col );
    if ( start >= line->len || !word_ch( (uint8_t)line->text[start] ) ) {
        return;
    }
    while ( start > 0 && word_ch( (uint8_t)line->text[start - 1] ) ) {
        start--;
    }
    end = start;
    while ( end < line->len && word_ch( (uint8_t)line->text[end] ) ) {
        end++;
    }
    if ( end - start < max ) {
        mem_cpy( out, line->text + start, end - start );
        out[end - start] = 0;
    }
}

/* one match: Replace, Skip or Cancel - DOS 7's box, 6 rows of 45
   columns low on the screen, no Help button (F1 still works) */
static int ask_change( void )
{
    CTL ctl[4];
    DLG dlg;

    mem_set( ctl, 0, sizeof( ctl ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    ctl[0].type = CT_TEXT; ctl[0].row = 2; ctl[0].col = 1; ctl[0].width = 43;
    ctl[0].text = "Replace this one?";
    put_button( &ctl[1], 4, 3, 11, "&Replace", ID_YES );
    ctl[1].is_default = 1;
    put_button( &ctl[2], 4, 19, 8, "&Skip", ID_NO );
    put_button( &ctl[3], 4, 32, 10, "Cancel", ID_CANCEL );
    dlg.title = "Replace";
    dlg.rows = 6;
    dlg.cols = 45;
    dlg.top = scr_rows - 8;                 /* low, out of the match's way */
    dlg.ctl = ctl;
    dlg.nctl = 4;
    dlg.focus = 1;
    dlg.help = HELP_REPLACE;
    return dlg_run( &dlg );
}

/* the lines a Replace (All, or one at a time) could not change - each
   would be too long - to name at its end: the first ones met, and how
   many there were */
#define SKIP_KEEP       12
#define SKIP_ROOM       68      /* the list's line in the box */

typedef struct {
    unsigned int line[SKIP_KEEP];   /* numbered from 1 */
    unsigned int kept, total, last;
} SKIPS;

/* a line a change could not be made in, counted once */
static void skip_note( SKIPS *skips, unsigned int line )
{
    unsigned int index;

    if ( skips->total && skips->last == line ) {
        return;
    }
    for ( index = 0; index < skips->kept; index++ ) {
        if ( skips->line[index] == line ) {
            return;
        }
    }
    skips->last = line;
    if ( skips->kept < SKIP_KEEP ) {
        skips->line[skips->kept++] = line;
    }
    skips->total++;
}

/* "The change could not be made on lines 12, 40 and 41." with the
   first "shown" numbers, and "and n more" for the rest */
static void skip_list( char *out, unsigned int max, const SKIPS *skips, unsigned int shown )
{
    char num[12];
    unsigned int index;

    str_cpyn( out, skips->total == 1 ? "The change could not be made on line "
              : "The change could not be made on lines ", max );
    for ( index = 0; index < shown; index++ ) {
        if ( index > 0 ) {
            str_catn( out, index + 1 == shown && shown == skips->total ? " and " : ", ", max );
        }
        str_catn( out, fmt_dec( skips->line[index], 0, num ), max );
    }
    if ( shown < skips->total ) {
        str_catn( out, " and ", max );
        str_catn( out, fmt_dec( skips->total - shown, 0, num ), max );
        str_catn( out, " more", max );
    }
    str_catn( out, ".", max );
}

/* after a Replace: why some lines were not changed, which ones - as
   many as fit, in order down the file - and, when it is so, that every
   other change was made */
static void skip_report( SKIPS *skips, int others )
{
    static char text[200];
    char list[160];
    CTL ctl[2];
    DLG dlg;
    unsigned int shown, index, back, hold;
    int lines = others ? 3 : 2, width = SKIP_ROOM + 4;

    if ( width > scr_cols - 4 ) {
        width = scr_cols - 4;
    }
    for ( index = 1; index < skips->kept; index++ ) {
        hold = skips->line[index];
        for ( back = index; back > 0 && skips->line[back - 1] > hold; back-- ) {
            skips->line[back] = skips->line[back - 1];
        }
        skips->line[back] = hold;
    }
    shown = skips->kept;
    for ( ;; ) {
        skip_list( list, sizeof( list ), skips, shown );
        if ( shown == 1 || (int)str_len( list ) <= width - 4 ) {
            break;
        }
        shown--;
    }
    str_cpyn( text, too_long_line, sizeof( text ) );
    str_catn( text, "\n", sizeof( text ) );
    str_catn( text, list, sizeof( text ) );
    if ( others ) {
        str_catn( text, "\nEvery other change was made.", sizeof( text ) );
    }
    mem_set( ctl, 0, sizeof( ctl ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    ctl[0].type = CT_TEXT; ctl[0].row = 2; ctl[0].col = 1; ctl[0].width = width - 2;
    ctl[0].text = text;
    ctl[1].type = CT_BUTTON; ctl[1].row = lines + 3; ctl[1].col = (width - 8) / 2 + 1;
    ctl[1].text = "OK"; ctl[1].id = ID_OK; ctl[1].is_default = 1;
    dlg.rows = lines + 5;
    dlg.cols = width;
    dlg.ctl = ctl;
    dlg.nctl = 2;
    dlg.focus = 1;
    dlg.help = HELP_REPLACE;
    dlg_run( &dlg );
}

static void replace_all( int verify )
{
    VIEW *view = app_view();
    DOC *doc = view->doc;
    POS at = view_pos( view ), limit, found, end;
    unsigned int find_len = str_len( find_text ), change_len = str_len( change_text );
    int wrapped = 0, changed = 0, stopped = 0, cancelled = 0, answer, rc;
    LINE *line = doc_line( doc, at.line );
    SKIPS skips;

    if ( at.col > line->len ) {
        at.col = line->len;
    }
    mem_set( &skips, 0, sizeof( skips ) );
    limit = at;                             /* where it started, to stop at */
    for ( ;; ) {
        end.line = doc->count - 1;
        end.col = doc_line( doc, end.line )->len;
        if ( !search_range( doc, at, wrapped ? limit : end, &found ) ) {
            if ( wrapped ) {
                break;
            }
            wrapped = 1;
            at.line = 0;
            at.col = 0;
            continue;
        }
        if ( verify ) {
            select_match( view, found );
            answer = ask_change();
            if ( answer == ID_CANCEL ) {
                cancelled = 1;
                break;
            }
            if ( answer == ID_NO ) {
                at = found;
                at.col += find_len ? find_len : 1;
                continue;
            }
        }
        /* one call that changes nothing unless the new text fits: the
           match is never taken out with nothing put in its place */
        rc = doc_replace( doc, found, find_len, change_text, change_len );
        if ( rc == 0 ) {                    /* no memory: the change stops here */
            out_of_memory();
            stopped = 1;
            break;
        }
        if ( rc < 0 ) {
            /* the line would be too long: this match stays as it is, and
               the change goes on past it.  Named at the end; said now as
               well when each change is asked for. */
            if ( verify ) {
                line_too_long();
            }
            skip_note( &skips, found.line + 1 );
            at = found;
            at.col += find_len ? find_len : 1;
            continue;
        }
        at = found;
        at.col += change_len;
        /* a change before the starting point, on its line, moves it */
        if ( found.line == limit.line && found.col < limit.col ) {
            limit.col = limit.col + change_len - find_len;
        }
        changed++;
    }
    view->sel = 0;
    view_fixup( doc );
    if ( changed ) {
        view_goto( view, at.line, doc_col_of( doc, doc_line( doc, at.line ), at.col ), 0 );
    }
    if ( skips.total ) {
        /* "every other change" only when it went through to its end */
        skip_report( &skips, changed && !stopped && !cancelled );
    } else if ( !stopped ) {
        msg_box( changed ? "Change complete." : "Match not found.", MB_OK );
    }
}

static int find_press( DLG *dlg, int ctl )
{
    int id = dlg->ctl[ctl].id;

    if ( id == ID_CANCEL ) {
        return ID_CANCEL;
    }
    if ( ((const char *)dlg->data)[0] == 0 ) {
        return 0;                               /* nothing to look for: stays open */
    }
    return id;
}

/* DOS 7's boxes, measured: Find 10 rows of 50 columns, Replace 12 of
   58; the field 31 or 36 wide; the check boxes one over the other; the
   buttons as wide as DOS 7's, so that each label sits where DOS 7's
   does.  The box works on copies, put back by any answer but Cancel:
   Esc keeps nothing that was typed or ticked, as in DOS 7's EDIT and
   6.22's. */
int dlg_find( int replace )
{
    CTL ctl[10];
    DLG dlg;
    int answer, row, count = 0, use_case = match_case, use_word = whole_word;
    int field = replace ? 18 : 15, width = replace ? 36 : 31;
    char text[sizeof( find_text )], change[sizeof( change_text )];

    mem_set( ctl, 0, sizeof( ctl ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    word_at_cursor( text, sizeof( text ) );
    if ( text[0] == 0 ) {
        str_cpy( text, find_text );
    }
    str_cpy( change, change_text );
    ctl[count].type = CT_LABEL; ctl[count].row = 2; ctl[count].col = 3;
    ctl[count++].text = "Fi&nd What:";
    ctl[count].type = CT_EDIT; ctl[count].row = 2; ctl[count].col = field; ctl[count].width = width;
    ctl[count].buf = text; ctl[count++].max = sizeof( text );
    row = 4;
    if ( replace ) {
        ctl[count].type = CT_LABEL; ctl[count].row = 4; ctl[count].col = 3;
        ctl[count++].text = "Re&place With:";
        ctl[count].type = CT_EDIT; ctl[count].row = 4; ctl[count].col = field; ctl[count].width = width;
        ctl[count].buf = change; ctl[count++].max = sizeof( change );
        row = 6;
    }
    ctl[count].type = CT_CHECK; ctl[count].row = row; ctl[count].col = 3;
    ctl[count].text = "Match &Whole Word Only"; ctl[count++].value = &use_word;
    ctl[count].type = CT_CHECK; ctl[count].row = row + 1; ctl[count].col = 3;
    ctl[count].text = "Match &Case"; ctl[count++].value = &use_case;
    if ( replace ) {
        put_button( &ctl[count], row + 4, 2, 11, "&Replace", ID_YES );
        ctl[count++].is_default = 1;
        put_button( &ctl[count++], row + 4, 16, 15, "Replace &All", ID_NO );
        put_button( &ctl[count++], row + 4, 34, 10, "Cancel", ID_CANCEL );
        put_button( &ctl[count++], row + 4, 47, 8, "&Help", ID_HELP );
    } else {
        put_button( &ctl[count], row + 4, 5, 8, "OK", ID_OK );
        ctl[count++].is_default = 1;
        put_button( &ctl[count++], row + 4, 20, 10, "Cancel", ID_CANCEL );
        put_button( &ctl[count++], row + 4, 37, 8, "&Help", ID_HELP );
    }
    dlg.title = replace ? "Replace" : "Find";
    dlg.rows = row + 6;
    dlg.cols = replace ? 58 : 50;
    dlg.ctl = ctl;
    dlg.nctl = count;
    dlg.focus = 1;
    dlg.help = replace ? HELP_REPLACE : HELP_FIND;
    dlg.data = text;                    /* the text typed, for find_press */
    dlg.activate = find_press;
    answer = dlg_run( &dlg );
    if ( answer == ID_CANCEL || text[0] == 0 ) {
        return 0;
    }
    str_cpy( find_text, text );
    str_cpy( change_text, change );
    match_case = use_case;
    whole_word = use_word;
    have_find = 1;
    if ( !replace ) {
        VIEW *view = app_view();
        POS from = view_pos( view ), found;
        LINE *line = doc_line( view->doc, from.line );
        if ( from.col > line->len ) {
            from.col = line->len;
        }
        if ( search_wrap( view->doc, from, &found ) ) {
            select_match( view, found );
        } else {
            msg_box( "Match not found.", MB_OK );
        }
        return 1;
    }
    replace_all( answer == ID_YES );
    return 1;
}

/* ------------------------------------------------------------------ */
/* Print                                                               */
/* ------------------------------------------------------------------ */

static int print_what;

/* DOS 7's box, measured: 10 rows of 42 columns, the port named over
   the two options */
int dlg_print( void )
{
    CTL ctl[6];
    DLG dlg;
    char port_line[40];
    VIEW *view = app_view();
    DOC *doc = view->doc;
    POS from, to;
    uint32_t handle;
    unsigned int done, line, start, end;
    LINE *text;
    int rc;

    mem_set( ctl, 0, sizeof( ctl ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    print_what = view_has_sel( view ) ? 1 : 2;
    str_cpy( port_line, "Print to the printer on " );
    str_catn( port_line, print_port, sizeof( port_line ) );
    ctl[0].type = CT_TEXT;  ctl[0].row = 2; ctl[0].col = 6; ctl[0].text = port_line;
    ctl[1].type = CT_RADIO; ctl[1].row = 4; ctl[1].col = 9; ctl[1].text = "&Selected Text Only";
    ctl[1].value = &print_what; ctl[1].id = 1;
    ctl[2].type = CT_RADIO; ctl[2].row = 5; ctl[2].col = 9; ctl[2].text = "&Complete Document";
    ctl[2].value = &print_what; ctl[2].id = 2;
    put_button( &ctl[3], 8, 3, 8, "OK", ID_OK );
    ctl[3].is_default = 1;
    put_button( &ctl[4], 8, 15, 10, "Cancel", ID_CANCEL );
    put_button( &ctl[5], 8, 29, 8, "&Help", ID_HELP );
    dlg.title = "Print";
    dlg.rows = 10;
    dlg.cols = 42;
    dlg.ctl = ctl;
    dlg.nctl = 6;
    dlg.focus = print_what == 1 ? 1 : 2;
    dlg.help = HELP_PRINT;
    if ( dlg_run( &dlg ) != ID_OK ) {
        return 0;
    }
    if ( print_what == 1 && view_has_sel( view ) ) {
        view_sel_range( view, &from, &to );
    } else {
        from.line = 0;
        from.col = 0;
        to.line = doc->count - 1;
        to.col = doc_line( doc, to.line )->len;
    }
    rc = sys_open_write( print_port, &handle );
    if ( rc != 0 ) {
        msg_box2( print_port, err_text( rc ), MB_OK );
        return 0;
    }
    for ( line = from.line; line <= to.line && rc == 0; line++ ) {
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
    if ( rc == 0 ) {
        rc = sys_write( handle, "\f", 1, &done );
    }
    sys_close( handle );
    if ( rc != 0 ) {
        msg_box2( "The printer could not be written to.", err_text( rc ), MB_OK );
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Settings                                                            */
/* ------------------------------------------------------------------ */

static const char *ports[] = { "PRN", "LPT1", "LPT2", "LPT3", "COM1", "COM2" };

void dlg_settings( void )
{
    CTL ctl[12];
    DLG dlg;
    char tabs[8];
    int port = 0, index, ok;
    unsigned int value;

    mem_set( ctl, 0, sizeof( ctl ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    fmt_dec( (unsigned int)tab_size, 0, tabs );
    for ( index = 0; index < 6; index++ ) {
        if ( str_icmp( print_port, ports[index] ) == 0 ) {
            port = index;
        }
    }
    ctl[0].type = CT_LABEL; ctl[0].row = 2; ctl[0].col = 3; ctl[0].text = "&Tab Stops:";
    ctl[1].type = CT_EDIT;  ctl[1].row = 2; ctl[1].col = 15; ctl[1].width = 4;
    ctl[1].buf = tabs; ctl[1].max = 3;
    ctl[2].type = CT_LABEL; ctl[2].row = 4; ctl[2].col = 3; ctl[2].text = "Print Port:";
    for ( index = 0; index < 6; index++ ) {
        ctl[3 + index].type = CT_RADIO;
        ctl[3 + index].row = 5 + index % 3;
        ctl[3 + index].col = 5 + (index / 3) * 14;
        ctl[3 + index].text = index == 0 ? "&PRN" : ports[index];
        ctl[3 + index].value = &port;
        ctl[3 + index].id = index;
    }
    ctl[9].type = CT_BUTTON; ctl[9].row = 9; ctl[9].col = 5; ctl[9].text = "OK";
    ctl[9].id = ID_OK; ctl[9].is_default = 1;
    ctl[10].type = CT_BUTTON; ctl[10].row = 9; ctl[10].col = 15; ctl[10].text = "Cancel";
    ctl[10].id = ID_CANCEL;
    ctl[11].type = CT_BUTTON; ctl[11].row = 9; ctl[11].col = 27; ctl[11].text = "&Help";
    ctl[11].id = ID_HELP;
    dlg.title = "Settings";
    dlg.rows = 11;
    dlg.cols = 38;
    dlg.ctl = ctl;
    dlg.nctl = 12;
    dlg.focus = 1;
    dlg.help = HELP_SETTINGS;
    for ( ;; ) {
        if ( dlg_run( &dlg ) != ID_OK ) {
            return;
        }
        value = dec_parse( tabs, &ok );
        if ( ok && value >= 1 && value <= 99 ) {
            break;
        }
        msg_box( "Tab stops have to be from 1 to 99.", MB_OK );
        dlg.focus = 1;
    }
    tab_size = (int)value;
    str_cpy( print_port, ports[port] );
    for ( index = 0; index < nviews; index++ ) {
        view_keep_visible( &views[index] );
    }
}

/* ------------------------------------------------------------------ */
/* Colors                                                              */
/* ------------------------------------------------------------------ */

static const char *colors[16] = {
    "Black", "Blue", "Green", "Cyan", "Red", "Magenta", "Brown", "White",
    "Gray", "Bright Blue", "Bright Green", "Bright Cyan", "Bright Red", "Pink",
    "Yellow", "Bright White"
};

static const char *color_item( DLG *dlg, int index )
{
    (void)dlg;
    return colors[index & 15];
}

static int color_part;

static void color_pick( DLG *dlg, int ctl )
{
    uint8_t attr = color_part == 0 ? pal.text : color_part == 1 ? pal.menu : pal.status;

    if ( ctl == 3 || ctl == 4 || ctl == 5 ) {   /* another part: show its colors */
        dlg->ctl[7].sel = attr & 0x0F;
        dlg->ctl[8].sel = (attr >> 4) & 0x07;
    }
}

static void color_apply( int part, int fg, int bg )
{
    uint8_t attr = (uint8_t)((bg << 4) | fg);
    uint8_t inverse = (uint8_t)(((fg & 7) << 4) | bg);

    if ( part == 0 ) {
        pal.text = attr;
        pal.frame = attr;
        pal.select = inverse;
        pal.title = inverse;
    } else if ( part == 1 ) {
        pal.menu = attr;
        pal.dlg = attr;
        pal.button = attr;
        pal.menu_hot = (uint8_t)((bg << 4) | 0x0F);
        pal.dlg_hot = pal.menu_hot;
        pal.button_focus = pal.menu_hot;
        pal.menu_sel = inverse;
        pal.menu_sel_hot = (uint8_t)(inverse | 0x08);
        pal.menu_off = (uint8_t)((bg << 4) | 0x08);
        pal.scroll = attr;
    } else {
        pal.status = attr;
        pal.status_hot = (uint8_t)((bg << 4) | 0x0F);
    }
}

void dlg_colors( void )
{
    CTL ctl[12];
    DLG dlg;
    PALETTE before = pal;
    int answer;

    mem_set( ctl, 0, sizeof( ctl ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    color_part = 0;
    ctl[0].type = CT_TEXT; ctl[0].row = 2; ctl[0].col = 3; ctl[0].text = "Choose a part of the screen and its colors.";
    ctl[1].type = CT_TEXT; ctl[1].row = 3; ctl[1].col = 3; ctl[1].text = "They last until the editor is left.";
    ctl[2].type = CT_LABEL; ctl[2].row = 5; ctl[2].col = 3; ctl[2].text = "Part:";
    ctl[3].type = CT_RADIO; ctl[3].row = 6; ctl[3].col = 4; ctl[3].text = "&Text";
    ctl[3].value = &color_part; ctl[3].id = 0;
    ctl[4].type = CT_RADIO; ctl[4].row = 7; ctl[4].col = 4; ctl[4].text = "&Menus and dialogs";
    ctl[4].value = &color_part; ctl[4].id = 1;
    ctl[5].type = CT_RADIO; ctl[5].row = 8; ctl[5].col = 4; ctl[5].text = "&Status bar";
    ctl[5].value = &color_part; ctl[5].id = 2;
    ctl[6].type = CT_TEXT; ctl[6].row = 10; ctl[6].col = 3; ctl[6].text = "";
    ctl[7].type = CT_LIST; ctl[7].row = 5; ctl[7].col = 28; ctl[7].width = 18; ctl[7].height = 8;
    ctl[7].text = "&Foreground"; ctl[7].count = 16; ctl[7].item = color_item;
    ctl[8].type = CT_LIST; ctl[8].row = 5; ctl[8].col = 48; ctl[8].width = 18; ctl[8].height = 8;
    ctl[8].text = "&Background"; ctl[8].count = 8; ctl[8].item = color_item;
    ctl[9].type = CT_BUTTON; ctl[9].row = 14; ctl[9].col = 14; ctl[9].text = "OK";
    ctl[9].id = ID_OK; ctl[9].is_default = 1;
    ctl[10].type = CT_BUTTON; ctl[10].row = 14; ctl[10].col = 26; ctl[10].text = "Cancel";
    ctl[10].id = ID_CANCEL;
    ctl[11].type = CT_BUTTON; ctl[11].row = 14; ctl[11].col = 40; ctl[11].text = "&Help";
    ctl[11].id = ID_HELP;
    dlg.title = "Colors";
    dlg.rows = 16;
    dlg.cols = 70;
    dlg.ctl = ctl;
    dlg.nctl = 12;
    dlg.focus = 3;
    dlg.help = HELP_COLORS;
    dlg.changed = color_pick;
    color_pick( &dlg, 3 );
    for ( ;; ) {
        answer = dlg_run( &dlg );
        if ( answer != ID_OK ) {
            pal = before;
            return;
        }
        if ( (ctl[7].sel & 7) == ctl[8].sel ) {
            msg_box( "The text would not show: its color is the background's.", MB_OK );
            continue;
        }
        color_apply( color_part, ctl[7].sel, ctl[8].sel );
        return;
    }
}

/* ------------------------------------------------------------------ */
/* About, and the line between the windows                             */
/* ------------------------------------------------------------------ */

void dlg_about( void )
{
    msg_box2( "PM-DOS Editor, version 1.0", "Part of PM-DOS.  A text editor for DOS files.",
              MB_OK );
}

void dlg_size_window( void )
{
    int key;

    app_status( "Up and Down, or the mouse, move the line between the windows; Enter when done" );
    for ( ;; ) {
        app_layout();
        app_draw();
        scr_cursor( 0, 0, CUR_HIDE );
        scr_flush();
        key = key_get();
        if ( key == K_EOF ) {
            app_abandon();
        }
        if ( key == K_DUMP ) {
            scr_dump();
            continue;
        }
        if ( key == K_UP ) {
            split_at--;
        } else if ( key == K_DOWN ) {
            split_at++;
        } else if ( key == K_MOUSE ) {
            /* the line follows the pointer while the button is down, and
               letting go puts it there */
            if ( mouse.kind != ME_UP ) {
                split_at = mouse.row - 1;
            } else {
                break;
            }
        } else if ( key == K_ENTER || key == K_ESC ) {
            break;
        }
    }
    app_status( NULL );
}
