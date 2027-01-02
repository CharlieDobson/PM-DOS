/*
 * MAIN.C - HELP: the command line, the commands and the loop.
 *
 *   HELP [/H] [topic]   the help window, at the contents or at a topic;
 *                       /H in as many lines as the display can show
 *   HELP /?             a line about itself
 *
 * THE MODEL IS MS-DOS 6's HELP - QBASIC /QHELP and HELP.HLP: a menu
 * bar (File, Search, Help), a window with the topic in it, links in
 * brackets that Tab walks and Enter follows, Alt+C for the contents,
 * Alt+N for the next topic, Alt+B back, a Find across every topic, and
 * printing.  Its words are this program's own, and so is HELP.HLP's
 * text; its format is HELPMAKE's source (see HLP.C).
 *
 * ONE LOOP: draw everything (app_draw), put the cursor in the window,
 * flush, read a key, and either run a command with it or give it to
 * the window.  Menus and dialogs have loops of their own that draw the
 * same way and return a command or an answer.
 */
#include "help.h"

static const char *status_hint;
static const char  status_text[] = "<Alt+C=Contents> <Alt+N=Next> <Alt+B=Back>";
static int         ui_ready;
static char        asked[128];          /* the topic the command line named */
static int         opt_lines;           /* /H: the lines to ask for */
static char        hlp_path[PATH_MAX];

static const char usage[] =
    "Shows help about PM-DOS, its commands and CONFIG.SYS.\r\n"
    "\r\n"
    "HELP [/H] [topic]\r\n"
    "\r\n"
    "  /H      Displays the maximum number of lines possible for your hardware.\r\n"
    "  topic   the command or subject to open at, such as DIR or COPY;\r\n"
    "          with none, the contents.\r\n"
    "\r\n"
    "The text comes from HELP.HLP, looked for in the current directory,\r\n"
    "beside HELP.EXE, and along the PATH.\r\n";

/* the topics visited: Alt+B goes back through them */
typedef struct {
    int topic;
    unsigned int top, line, col;
} PLACE;

#define HIST_MAX 32
static PLACE history[HIST_MAX];
static int   depth;

/* ------------------------------------------------------------------ */
/* odds and ends the rest of the program asks for                      */
/* ------------------------------------------------------------------ */

const char *err_text( int rc )
{
    switch ( rc ) {
    case ERR_NOFILE:    return "File not found.";
    case ERR_NOPATH:    return "Path not found.";
    case ERR_NOHANDLES: return "Too many files are open.";
    case ERR_ACCESS:    return "Access denied.";
    case ERR_BADDRIVE:  return "That drive does not exist.";
    case ERR_DISKFULL:  return "The disk is full.";
    case 19:            return "The disk is write-protected.";
    case 21:            return "The drive is not ready.";
    case ERR_NOMEM:
    case -1:            return "There is not enough memory.";
    }
    return "The disk could not be read or written.";
}

void out_of_memory( void )
{
    if ( ui_ready ) {
        msg_box( "There is not enough memory to do that.", MB_OK, NULL );
    } else {
        sys_stdout( "Not enough memory\r\n", 19 );
    }
}

/* xalloc asks this before it gives up: HELP keeps nothing it could
   give back */
int mem_reclaim( void )
{
    return 0;
}

void app_status( const char *text )
{
    status_hint = text;
}

void app_abandon( void )
{
    scr_done();
    sys_exit( 0 );
}

/* ------------------------------------------------------------------ */
/* the screen                                                          */
/* ------------------------------------------------------------------ */

/* the status line: the hint, or HELP's own line with the lock keys and
   the cursor's place */
static void draw_status( void )
{
    char right[16];
    const char *left;
    int row = scr_rows - 1, shift;

    scr_fill( row, 0, scr_cols, ' ', pal.status );
    left = status_hint ? status_hint : status_text;
    scr_put( row, 1, left, pal.status );
    if ( (int)str_len( left ) > scr_cols - 22 ) {
        return;                             /* a long hint has the whole line */
    }
    scr_ch( row, scr_cols - 18, 0xB3, pal.status );
    shift = key_shift();
    if ( shift & 0x40 ) {
        scr_ch( row, scr_cols - 14, 'C', pal.status );
    }
    if ( shift & 0x20 ) {
        scr_ch( row, scr_cols - 12, 'N', pal.status );
    }
    sfmt( right, sizeof( right ), "%05u:%03u", view.topic < 0 ? 0 : view.line + 1,
          view.topic < 0 ? 0 : view.col + 1 );
    scr_put( row, scr_cols - 10, right, pal.status );
}

void app_draw( void )
{
    /* the bar's letters while Alt is held, as in 6.22 - not while a
       dialog is up */
    menu_draw_bar( -1, key_alt_held() && ui_depth() == 0 );
    view_draw();
    draw_status();
}

/* ------------------------------------------------------------------ */
/* topics                                                              */
/* ------------------------------------------------------------------ */

static void remember( void )
{
    if ( view.topic < 0 ) {
        return;
    }
    if ( depth == HIST_MAX ) {
        mem_cpy( history, history + 1, sizeof( PLACE ) * (HIST_MAX - 1) );
        depth--;
    }
    history[depth].topic = view.topic;
    history[depth].top = view.top;
    history[depth].line = view.line;
    history[depth].col = view.col;
    depth++;
}

void app_show( int topic )
{
    if ( topic < 0 || topic >= ntopics ) {
        return;
    }
    remember();
    view_show( topic );
}

void app_show_ctx( const char *context )
{
    int topic = hlp_find( context );

    if ( topic >= 0 ) {
        app_show( topic );
    }
}

static void go_back( void )
{
    PLACE *place;

    if ( depth == 0 ) {
        return;
    }
    place = &history[--depth];
    view_show( place->topic );
    view.top = place->top;
    view.line = place->line;
    view.col = place->col;
    view.want = place->col;
    view_keep_visible();
}

static int contents_topic( void )
{
    int topic = hlp_find( CTX_CONTENTS );

    return topic >= 0 ? topic : 0;
}

/* the link under the cursor, followed */
static void follow_link( void )
{
    HLINK link;
    RLINE *rl;
    char name[RL_MAX + 1];
    int topic, len;

    if ( !view_link_at_cursor( &link ) ) {
        return;
    }
    if ( link.ctx ) {
        topic = hlp_find_n( link.ctx, link.ctx_len );
        if ( topic < 0 ) {
            len = link.ctx_len < RL_MAX ? link.ctx_len : RL_MAX;
            mem_cpy( name, link.ctx, (unsigned int)len );
            name[len] = 0;
        }
    } else {
        /* a link with no name of its own leads to the context its text names */
        rl = (RLINE *)xalloc( sizeof( RLINE ) );
        hlp_render( topics[view.topic].first + view.line, rl );
        len = link.end - link.start;
        mem_cpy( name, rl->ch + link.start, (unsigned int)len );
        name[len] = 0;
        xfree( rl );
        topic = hlp_find( name );
    }
    if ( topic < 0 ) {
        msg_box2( "There is no topic named", name, MB_OK, NULL );
        return;
    }
    app_show( topic );
}

/* ------------------------------------------------------------------ */
/* the help box                                                        */
/* ------------------------------------------------------------------ */

/* F1 in a menu or a dialog: the topic in a box over whatever is showing.
   MS-DOS 6.22's HELP has QBasic 1.1's help box (measured, LIB2's TWO
   RULES AGAIN AND HELP'S HELP BOX): 68 columns in the middle of the
   screen, the topic's lines in an inner box - 15 at most, with a scroll
   bar in the inner box's right side when they do not all fit - and OK
   under them.  The focus starts in the text, the cursor on its first
   line a column in from the inner box's side.  There Up and Left go a
   line back and Down and Right a line on, stopping at the ends; Home
   and End, and Ctrl with them, go to the first line and the last; PgUp
   and PgDn move the text a window, the cursor kept on its line while
   that line is shown and brought to the window's edge when it is not.
   F1, Space and letters do nothing.  Tab and Shift+Tab go between the
   text and OK, where the arrows do nothing.  Enter and Esc close the
   box, and Space on OK.
   The box is drawn over the screen as it was - a menu pulled down stays
   under it, as in 6.22 - and only the status line changes there.  F1 in
   the box does nothing, so there is one box at a time and the buffers
   kept here are its own.
   6.22's topics fit the box; HELP.HLP's are written for the window, so
   a line wider than the box is not cut at the scroll bar but broken
   between words, and the rest of its paragraph flowed after it (hb_rows).
   The cursor and the keys go by the box's rows. */

#define HB_COLS     68          /* the box's width */
#define HB_LINES    15          /* the most rows of text it shows */
#define HB_WIDTH    (HB_COLS - 7)   /* the text's columns, up to the scroll bar */

/* a row of the box, as drawn from the text's first column */
typedef struct {
    uint16_t len;
    char     text[HB_WIDTH];
} HROW;

typedef struct {
    int   topic;
    HROW *rows;                 /* the text's rows, "count" of them */
    int   count;
    int   inner;                /* the rows the box shows */
    int   first, line;          /* the first row shown, the cursor's row */
    int   on_ok;                /* the focus is on OK, not in the text */
    int   top, left;            /* the box's corner */
} HBOX;

static RLINE hb_rl;
static char  hb_title[HB_COLS - 1];
static char  hb_held[RL_MAX + HB_WIDTH + 2];   /* a paragraph's words not yet in rows */

/* one more row: "indent" blanks, then "len" characters of "text" ("rows"
   NULL: only counted).  indent + len is at most HB_WIDTH. */
static void hb_row( HROW *rows, int *count, int indent, const char *text, int len )
{
    HROW *row;

    while ( len > 0 && text[len - 1] == ' ' ) {
        len--;
    }
    if ( rows ) {
        row = &rows[*count];
        mem_set( row->text, ' ', (unsigned int)indent );
        mem_cpy( row->text + indent, text, (unsigned int)len );
        row->len = (uint16_t)(indent + len);
    }
    (*count)++;
}

/* The first "len" characters of hb_held, which start with a word, as
   rows "indent" in, each ending at the last blank that lets it fit (a
   word wider than the box cut at the edge).  When they took more than
   one row the last row's words are kept, at the start of hb_held, for
   the paragraph's next line: their length, 0 when none were kept. */
static int hb_flow( HROW *rows, int *count, int indent, int len )
{
    int pos = 0, room = HB_WIDTH - indent, cut, made = 0;

    for ( ;; ) {
        if ( len - pos <= room ) {
            if ( made ) {
                mem_cpy( hb_held, hb_held + pos, (unsigned int)(len - pos) );
                return len - pos;
            }
            hb_row( rows, count, indent, hb_held + pos, len - pos );
            return 0;
        }
        cut = pos + room;
        while ( cut > pos && hb_held[cut] != ' ' ) {
            cut--;
        }
        if ( cut == pos ) {
            cut = pos + room;
        }
        hb_row( rows, count, indent, hb_held + pos, cut - pos );
        made = 1;
        for ( pos = cut; pos < len && hb_held[pos] == ' '; pos++ ) {
        }
        if ( pos >= len ) {
            return 0;
        }
    }
}

/* The topic as the box's rows ("rows" NULL: only counted).  A line that
   fits is a row as it is.  A wider one is broken between words, its
   rows after the first indented as it is (at most half the box), and
   the words of its last row go on with the paragraph's next line - one
   indented the same - flowed the same way. */
static int hb_lines( int topic, HROW *rows )
{
    unsigned int line, lines = topics[topic].count;
    int count = 0, held = 0, indent = 0, join = 0, lead, len, end;

    for ( line = 0; line < lines; line++ ) {
        hlp_render( topics[topic].first + line, &hb_rl );
        for ( len = hb_rl.len; len > 0 && hb_rl.ch[len - 1] == ' '; len-- ) {
        }
        for ( lead = 0; lead < len && hb_rl.ch[lead] == ' '; lead++ ) {
        }
        if ( held > 0 ) {
            if ( len > 0 && lead == join ) {
                end = hb_held[held - 1];
                hb_held[held++] = ' ';
                if ( end == '.' || end == '?' || end == '!' ) {
                    hb_held[held++] = ' ';      /* two blanks after a sentence, as written */
                }
                mem_cpy( hb_held + held, hb_rl.ch + lead, (unsigned int)(len - lead) );
                held = hb_flow( rows, &count, indent, held + len - lead );
                continue;
            }
            hb_row( rows, &count, indent, hb_held, held );
            held = 0;
        }
        if ( len <= HB_WIDTH ) {
            hb_row( rows, &count, 0, (const char *)hb_rl.ch, len );
            continue;
        }
        join = lead;
        indent = lead < HB_WIDTH / 2 ? lead : HB_WIDTH / 2;
        mem_cpy( hb_held, hb_rl.ch + lead, (unsigned int)(len - lead) );
        held = hb_flow( rows, &count, indent, len - lead );
    }
    if ( held > 0 ) {
        hb_row( rows, &count, indent, hb_held, held );
    }
    return count;
}

/* the topic's rows: "box->rows" made, 0 out of memory */
static int hb_rows( HBOX *box )
{
    int count = hb_lines( box->topic, NULL );

    box->rows = (HROW *)try_alloc( (unsigned int)(count > 0 ? count : 1) * sizeof( HROW ) );
    if ( box->rows == NULL ) {
        return 0;
    }
    box->count = hb_lines( box->topic, box->rows );
    return 1;
}

static int hb_last_first( const HBOX *box )
{
    return box->count > box->inner ? box->count - box->inner : 0;
}

/* the cursor's line brought into the window, after the window moved */
static void hb_cursor_in( HBOX *box )
{
    if ( box->line < box->first ) {
        box->line = box->first;
    } else if ( box->line >= box->first + box->inner ) {
        box->line = box->first + box->inner - 1;
    }
}

/* the window brought round the cursor's line, after the cursor moved */
static void hb_window_on( HBOX *box )
{
    if ( box->line < box->first ) {
        box->first = box->line;
    } else if ( box->line >= box->first + box->inner ) {
        box->first = box->line - box->inner + 1;
    }
}

static void hb_draw( const HBOX *box )
{
    int bottom = box->top + box->inner + 5, right = box->left + HB_COLS - 1;
    int bar = right - 2, text = box->left + 4, row, col, len;
    const HROW *shown;

    scr_box( box->top, box->left, bottom, right, pal.dlg );
    scr_shadow( box->top, box->left, bottom, right, pal.shadow );
    len = (int)str_len( hb_title );
    scr_put( box->top, box->left + (HB_COLS - len) / 2, hb_title, pal.dlg );
    scr_box( box->top + 1, box->left + 2, box->top + 2 + box->inner, bar, pal.dlg );
    for ( row = 0; row < box->inner && box->first + row < box->count; row++ ) {
        shown = &box->rows[box->first + row];
        for ( col = 0; col < shown->len; col++ ) {
            scr_ch( box->top + 2 + row, text + col, shown->text[col], pal.dlg );
        }
    }
    if ( box->count > box->inner ) {            /* inner is HB_LINES here */
        scr_ch( box->top + 2, bar, 0x18, pal.dlg );
        for ( row = 1; row < box->inner - 1; row++ ) {
            scr_ch( box->top + 2 + row, bar, 0xB0, pal.dlg );
        }
        scr_ch( box->top + 1 + box->inner, bar, 0x19, pal.dlg );
        scr_ch( box->top + 3 + box->first * (box->inner - 3) / hb_last_first( box ), bar, ' ',
                pal.thumb );
    }
    scr_ch( bottom - 2, box->left, 0xC3, pal.dlg );
    scr_fill( bottom - 2, box->left + 1, HB_COLS - 2, 0xC4, pal.dlg );
    scr_ch( bottom - 2, right, 0xB4, pal.dlg );
    col = box->left + (HB_COLS - 8) / 2;        /* OK: Enter's button, its < > lit */
    scr_ch( bottom - 1, col, '<', pal.button_focus );
    scr_put( bottom - 1, col + 1, "  OK  ", pal.button );
    scr_ch( bottom - 1, col + 7, '>', pal.button_focus );
    if ( box->on_ok ) {
        scr_cursor( bottom - 1, col + 3, CUR_LINE );
    } else {
        scr_cursor( box->top + 2 + box->line - box->first, text, CUR_LINE );
    }
}

/* the mouse in the box: 1 when it closes the box.  A button let go on OK
   that went down there; on the scroll bar the arrows move the text a
   line and the bar above or below the scroll box a window; in the text
   the cursor goes to the line pressed. */
static int hb_mouse( HBOX *box, int *armed )
{
    int bottom = box->top + box->inner + 5, ok = box->left + (HB_COLS - 8) / 2;
    int bar = box->left + HB_COLS - 3, on_ok, row = mouse.row - (box->top + 2), thumb, last;

    on_ok = mouse.row == bottom - 1 && mouse.col >= ok && mouse.col < ok + 8;
    if ( mouse.kind == ME_WHEEL ) {
        /* the wheel: the text, WHEEL_LINES lines a notch */
        if ( box->count > box->inner ) {
            last = hb_last_first( box );
            box->first += mouse.wheel * WHEEL_LINES;
            if ( box->first > last ) {
                box->first = last;
            }
            if ( box->first < 0 ) {
                box->first = 0;
            }
            hb_cursor_in( box );
        }
        return 0;
    }
    if ( mouse.kind == ME_UP ) {
        if ( *armed && on_ok ) {
            return 1;
        }
        *armed = 0;
        return 0;
    }
    if ( mouse.kind == ME_DRAG ) {
        return 0;
    }
    if ( on_ok ) {
        *armed = 1;
        box->on_ok = 1;
        return 0;
    }
    if ( row < 0 || row >= box->inner ) {
        return 0;
    }
    if ( mouse.col == bar && box->count > box->inner ) {
        last = hb_last_first( box );
        thumb = 1 + box->first * (box->inner - 3) / last;
        if ( row == 0 ) {
            if ( box->first > 0 ) {
                box->first--;
            }
        } else if ( row == box->inner - 1 ) {
            if ( box->first < last ) {
                box->first++;
            }
        } else if ( row < thumb ) {
            box->first = box->first > box->inner ? box->first - box->inner : 0;
        } else if ( row > thumb ) {
            box->first = box->first + box->inner < last ? box->first + box->inner : last;
        }
        hb_cursor_in( box );
    } else if ( mouse.col > box->left + 2 && mouse.col < bar && box->first + row < box->count ) {
        box->on_ok = 0;
        box->line = box->first + row;
    }
    return 0;
}

void help_show( const char *context )
{
    static int showing;
    HBOX box;
    int key, armed = 0, last;

    if ( showing ) {
        return;
    }
    box.topic = context ? hlp_find( context ) : -1;
    if ( box.topic < 0 ) {
        box.topic = hlp_find( CTX_HOWTO );
    }
    if ( box.topic < 0 ) {
        return;
    }
    showing = 1;
    if ( !hb_rows( &box ) ) {
        out_of_memory();                        /* F1 in that box does nothing either */
        showing = 0;
        return;
    }
    box.inner = box.count < HB_LINES ? (box.count > 1 ? box.count : 1) : HB_LINES;
    box.first = 0;
    box.line = 0;
    box.on_ok = 0;
    box.left = (scr_cols - HB_COLS) / 2;
    box.top = (scr_rows - (box.inner + 6)) / 2;
    last = hb_last_first( &box );
    str_cpy( hb_title, " PM-DOS Help: " );
    str_catn( hb_title, topics[box.topic].title ? topics[box.topic].title : "", sizeof( hb_title ) - 1 );
    str_catn( hb_title, " ", sizeof( hb_title ) );
    app_status( ui_look.dlg_hint );
    for ( ;; ) {
        draw_status();
        hb_draw( &box );
        scr_flush();
        key = key_get();
        if ( key_service( key ) ) {
            continue;
        }
        if ( key == K_MOUSE ) {
            if ( hb_mouse( &box, &armed ) ) {
                break;
            }
            continue;
        }
        key &= ~K_SHIFT;                        /* Shift+arrow is the arrow */
        if ( key == K_ENTER || key == K_ESC || (key == ' ' && box.on_ok) ) {
            break;
        }
        if ( key == K_TAB || key == K_SHTAB ) {
            box.on_ok = !box.on_ok;
            continue;
        }
        if ( box.on_ok ) {
            continue;
        }
        switch ( key ) {
        case K_UP:
        case K_LEFT:
            if ( box.line > 0 ) {
                box.line--;
            }
            break;
        case K_DOWN:
        case K_RIGHT:
            if ( box.line + 1 < box.count ) {
                box.line++;
            }
            break;
        case K_HOME:
        case K_CHOME:
            box.line = 0;
            break;
        case K_END:
        case K_CEND:
            box.line = box.count > 0 ? box.count - 1 : 0;
            break;
        case K_PGUP:
            box.first = box.first > box.inner ? box.first - box.inner : 0;
            hb_cursor_in( &box );
            break;
        case K_PGDN:
            box.first = box.first + box.inner < last ? box.first + box.inner : last;
            hb_cursor_in( &box );
            break;
        }
        hb_window_on( &box );
    }
    xfree( box.rows );
    showing = 0;
    app_status( NULL );
}

/* ------------------------------------------------------------------ */
/* the commands                                                        */
/* ------------------------------------------------------------------ */

int app_can( int cmd )
{
    switch ( cmd ) {
    case CMD_PRINT:
        return view.topic >= 0;
    case CMD_BACK:
        return depth > 0;
    }
    return 1;
}

void app_command( int cmd )
{
    switch ( cmd ) {
    case CMD_PRINT:
        dlg_print();
        break;
    case CMD_EXIT:
        scr_done();
        sys_exit( 0 );
        break;
    case CMD_FIND:
        dlg_find();
        break;
    case CMD_REPEAT:
        find_again();
        break;
    case CMD_HOWTO:
        app_show_ctx( CTX_HOWTO );
        break;
    case CMD_ABOUT:
        dlg_about();
        break;
    case CMD_CONTENTS:
        app_show( contents_topic() );
        break;
    case CMD_NEXT:
        if ( view.topic + 1 < ntopics ) {
            app_show( view.topic + 1 );
        }
        break;
    case CMD_PREV:
        if ( view.topic > 0 ) {
            app_show( view.topic - 1 );
        }
        break;
    case CMD_BACK:
        go_back();
        break;
    }
}

/* ------------------------------------------------------------------ */
/* the command line                                                    */
/* ------------------------------------------------------------------ */

/* a switch comes before the topic, as 6.22 has it: after one it is
   part of the topic, and so is any other switch */
static void parse_line( const char *line )
{
    unsigned int used = 0;

    for ( ;; ) {
        while ( *line == ' ' || *line == '\t' ) {
            line++;
        }
        if ( line[0] != '/' ) {
            break;
        }
        if ( line[1] == '?' ) {
            sys_stdout( usage, str_len( usage ) );
            sys_exit( 0 );
        }
        if ( ch_upper( line[1] ) != 'H' || (unsigned char)line[2] > ' ' ) {
            break;
        }
        opt_lines = 50;
        line += 2;
    }
    while ( *line && *line != '\r' && *line != '\n' ) {
        if ( *line != '"' && used < sizeof( asked ) - 1 ) {
            asked[used++] = *line;
        }
        line++;
    }
    while ( used > 0 && (asked[used - 1] == ' ' || asked[used - 1] == '\t') ) {
        used--;
    }
    asked[used] = 0;
}

/* HELP.HLP: in the current directory, beside HELP.EXE, then along the PATH */
static int find_help_file( void )
{
    const char *own = sys_program_path(), *path = sys_getenv( "PATH" ), *slash;
    uint16_t attr;
    unsigned int len;

    if ( sys_get_attr( "HELP.HLP", &attr ) == 0 ) {
        str_cpy( hlp_path, "HELP.HLP" );
        return 1;
    }
    slash = str_rchr( own, '\\' );
    if ( slash ) {
        len = (unsigned int)(slash + 1 - own);
        if ( len < PATH_MAX - 10 ) {
            mem_cpy( hlp_path, own, len );
            str_cpy( hlp_path + len, "HELP.HLP" );
            if ( sys_get_attr( hlp_path, &attr ) == 0 ) {
                return 1;
            }
        }
    }
    while ( path_next( &path, "HELP.HLP", hlp_path, sizeof( hlp_path ) ) ) {
        if ( sys_get_attr( hlp_path, &attr ) == 0 ) {
            return 1;
        }
    }
    hlp_path[0] = 0;
    return 0;
}

static void say( const char *text )
{
    sys_stdout( text, str_len( text ) );
}

/* ------------------------------------------------------------------ */
/* the mouse                                                           */
/* ------------------------------------------------------------------ */

static void app_frame( void )
{
    app_draw();
    view_place_cursor();
    scr_flush();
}

/* a scroll bar: its arrows and its track again and again while the button
   stays on them, and its box wherever it is dragged */
static void scroll_held( int part )
{
    int key, row, col, delay = 40, thumb = part == VH_VTHUMB;

    view_scroll_part( part, mouse.row, mouse.col );
    for ( ;; ) {
        key = key_held( delay, app_frame );
        if ( key == K_MOUSE ) {
            if ( mouse.kind == ME_UP ) {
                return;
            }
            if ( mouse.kind == ME_DRAG && thumb ) {
                view_scroll_part( part, mouse.row, mouse.col );
            }
        } else if ( key == K_TICK && !thumb ) {
            mouse_where( &row, &col );
            if ( view_hit( row, col ) == part ) {
                view_scroll_part( part, row, col );
            }
            delay = 5;
        }
    }
}

/* the status bar's buttons, clicked, are the keys they name */
static int status_word( const char *word )
{
    return scr_word_at( status_text, 1, word, mouse.col );
}

/* the menus, and the command chosen there - its menu's title lit on the
   bar until the command is done, as in 6.22 (UI_BAR_HOLD) */
static void menu_command( int key )
{
    int cmd = menu_run( key );

    if ( cmd ) {
        app_command( cmd );
        menu_release();
    }
}

static void app_mouse( void )
{
    int part, steps, key;

    if ( mouse.kind == ME_WHEEL ) {
        /* the wheel: the text scrolls as Ctrl+Up and Ctrl+Down scroll
           it, WHEEL_LINES lines a notch */
        steps = mouse.wheel * WHEEL_LINES;
        key = steps < 0 ? K_CUP : K_CDOWN;
        if ( steps < 0 ) {
            steps = -steps;
        }
        while ( steps-- > 0 ) {
            view_key( key );
        }
        return;
    }
    if ( mouse.kind != ME_DOWN && mouse.kind != ME_DOUBLE ) {
        return;                             /* nothing was pressed here */
    }
    if ( mouse.row == 0 ) {
        menu_command( K_MOUSE );
        return;
    }
    if ( mouse.row == scr_rows - 1 ) {
        if ( status_hint ) {
            return;
        }
        if ( status_word( "<Alt+C=Contents>" ) ) {
            app_command( CMD_CONTENTS );
        } else if ( status_word( "<Alt+N=Next>" ) ) {
            app_command( CMD_NEXT );
        } else if ( status_word( "<Alt+B=Back>" ) ) {
            app_command( CMD_BACK );
        }
        return;
    }
    part = view_hit( mouse.row, mouse.col );
    if ( part == VH_TEXT ) {
        view_mouse_to( mouse.row, mouse.col );
        follow_link();                      /* a click on a link reads it */
    } else if ( part != VH_NONE ) {
        scroll_held( part );
    }
}

/* ------------------------------------------------------------------ */

static void global_key( int key )
{
    int letter;

    if ( key == K_MOUSE ) {
        app_mouse();
        return;
    }
    letter = key_alt_letter( key );
    if ( letter == 'C' ) {
        app_command( CMD_CONTENTS );
        return;
    }
    if ( letter == 'N' ) {
        app_command( CMD_NEXT );
        return;
    }
    if ( letter == 'B' ) {
        app_command( CMD_BACK );
        return;
    }
    if ( key == K_F10 || key == K_ALTTAP || letter ) {
        menu_command( key );
        return;
    }
    switch ( key ) {
    case K_F1:
    case K_SHF1:
        app_command( CMD_HOWTO );
        return;
    case K_F3:
        app_command( CMD_REPEAT );
        return;
    case K_INS:                 /* typing over: only the cursor shows it here */
        scr_overtype( !scr_overtyping() );
        return;
    case K_CTRLF1:
        app_command( (key_shift() & SH_SHIFT) ? CMD_PREV : CMD_NEXT );
        return;
    case K_ENTER:
        follow_link();
        return;
    case K_ESC:
        return;
    }
    view_key( key );
}

void help_main( void )
{
    int key, rc, topic = -1;

    /* the heap grows 8K at a time: a big block goes to DOS as it is,
       and a chunk mostly empty is memory no file gets */
    heap_setup( 8u * 1024u, 64u );
    sys_init();
    sys_break_install();
    parse_line( sys_cmdline() );
    if ( !find_help_file() ) {
        say( "The help file HELP.HLP was not found.\r\n" );
        sys_exit( 1 );
    }
    rc = hlp_load( hlp_path );
    if ( rc == -1 ) {
        say( "Not enough memory\r\n" );
        sys_exit( 8 );
    }
    if ( rc == -2 ) {
        say( "HELP.HLP has no topics in it.\r\n" );
        sys_exit( 1 );
    }
    if ( rc ) {
        say( "HELP.HLP could not be read: " );
        say( err_text( rc ) );
        say( "\r\n" );
        sys_exit( 1 );
    }
    if ( asked[0] ) {
        topic = hlp_find( asked );
    }
    key_init( "HLPTEST", "HLPHOLD" );
    scr_init( 0, opt_lines );
    mouse_init();                           /* after the screen has its size */
    ui_ready = 1;
    view.topic = -1;
    if ( topic >= 0 ) {
        view_show( topic );
    } else if ( asked[0] ) {
        app_frame();
        msg_box( "Match not found", MB_OKHELP, CTX_NOTFOUND );
        view_show( contents_topic() );
    } else {
        view_show( contents_topic() );
    }
    for ( ;; ) {
        app_frame();
        key = key_get();
        if ( key_service( key ) ) {
            continue;
        }
        global_key( key );
    }
}
