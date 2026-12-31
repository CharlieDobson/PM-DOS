/*
 * UI.C - the DOSForms toolkit's boxes, as C, for XARC and TREEVIEW (which
 * links this object from CMD\XARC): a box that puts back what it covered
 * (POPUP), buttons, the scroll bar of a list or a tree, the message box
 * that sizes itself to its text or goes where it is put, the title and
 * status lines, and the question asked when a disk is not there.
 * XARC's other widgets are in UIWID.C.
 *
 * Each is the toolkit's class of the same name done over (DOSFORMS.CPP,
 * POPUP.CPP, BUTTON.CPP, DLGBOX.CPP, TITLEBAR.CPP, STATBAR.CPP,
 * CRITERR.CPP) with the same sizes, places, colors and keys, so that
 * the screens are the DOS programs'.  What changed is underneath: a box
 * waits in ev_wait for an event instead of spinning on kbhit and the
 * mouse driver, and a click is an event SCR.C has already found the
 * edge of, so none of the toolkit's "seed the edge detector" care is
 * needed here.
 */
#include "dforms.h"

/* ------------------------------------------------------------------ */
/* boxes                                                               */
/* ------------------------------------------------------------------ */

void draw_box( int top, int left, int bottom, int right, int style, int fg, int bg )
{
    char edge[134], side[2];
    int tl, tr, bl, br, hz, vt, width, at, row;

    if ( style == BORDER_NONE || bottom < top || right < left ) {
        return;
    }
    if ( style == BORDER_DOUBLE ) {
        tl = 201; tr = 187; bl = 200; br = 188; hz = 205; vt = 186;
    } else {
        tl = 218; tr = 191; bl = 192; br = 217; hz = 196; vt = 179;
    }
    width = right - left + 1;
    if ( width > (int)sizeof( edge ) - 1 ) {
        width = (int)sizeof( edge ) - 1;
    }
    edge[0] = (char)tl;
    for ( at = 1; at < width - 1; at++ ) {
        edge[at] = (char)hz;
    }
    edge[width - 1] = (char)tr;
    edge[width] = 0;
    df_text( top, left, edge, fg, bg );
    side[0] = (char)vt;
    side[1] = 0;
    for ( row = top + 1; row < bottom; row++ ) {
        df_text( row, left, side, fg, bg );
        df_text( row, right, side, fg, bg );
    }
    edge[0] = (char)bl;
    edge[width - 1] = (char)br;
    df_text( bottom, left, edge, fg, bg );
}

void popup_init( POPUP *pop, int fg, int bg, const char *title )
{
    memset( pop, 0, sizeof( *pop ) );
    pop->fg = fg;
    pop->bg = bg;
    pop->border = BORDER_NONE;
    pop->just = JUST_LEFT;
    pop->shadow = 1;
    if ( title ) {
        strncpy( pop->title, title, sizeof( pop->title ) - 1 );
    }
}

void popup_place( POPUP *pop, int row, int col, int end_row, int end_col )
{
    if ( end_row < row || end_col < col ) {
        return;
    }
    pop->at.row = row;
    pop->at.col = col;
    pop->at.end_row = end_row;
    pop->at.end_col = end_col;
}

static int popup_save( POPUP *pop )
{
    RECT box = pop->at;
    unsigned want;

    if ( pop->shadow ) {
        box.end_row += 1;
        box.end_col += 2;
    }
    if ( box.end_row > df_rows() - 1 ) {
        box.end_row = df_rows() - 1;
    }
    if ( box.end_col > df_cols() - 1 ) {
        box.end_col = df_cols() - 1;
    }
    if ( box.end_row < box.row || box.end_col < box.col ) {
        return 0;
    }
    want = (unsigned)(box.end_row - box.row + 1) * (unsigned)(box.end_col - box.col + 1);
    if ( want > pop->save_cells ) {
        CELL *grown = (CELL *)malloc( want * sizeof( CELL ) );

        if ( grown == NULL ) {
            return 0;
        }
        free( pop->save );
        pop->save = grown;
        pop->save_cells = want;
    }
    df_cells_read( box.row + 1, box.col + 1, box.end_row + 1, box.end_col + 1, pop->save );
    pop->saved_at = box;
    pop->saved = 1;
    return 1;
}

void popup_draw( POPUP *pop )
{
    int top = pop->at.row + 1, left = pop->at.col + 1;
    int bottom = pop->at.end_row + 1, right = pop->at.end_col + 1;
    int len, title_col;
    char temp[40];

    if ( pop->at.end_row == 0 && pop->at.end_col == 0 ) {
        return;
    }
    if ( !popup_save( pop ) ) {
        return;
    }
    if ( pop->shadow ) {
        df_shade( top + 1, left + 2, bottom + 1, right + 2 );
    }
    draw_box( top, left, bottom, right, pop->border, pop->fg, pop->bg );
    df_fill( top + 1, left + 1, bottom - 1, right - 1, pop->bg );
    if ( pop->title[0] ) {
        len = (int)strlen( pop->title );
        if ( pop->just == JUST_CENTER ) {
            title_col = pop->at.col + (pop->at.end_col - pop->at.col) / 2 - len / 2;
        } else if ( pop->just == JUST_RIGHT ) {
            title_col = pop->at.end_col - len - 3;
        } else {
            title_col = pop->at.col + 3;
        }
        sprintf( temp, " %s ", pop->title );
        df_text( pop->at.row + 1, title_col + 1, temp, pop->fg, pop->bg );
    }
}

void popup_restore( POPUP *pop )
{
    if ( !pop->save || !pop->saved ) {
        return;
    }
    df_cells_write( pop->saved_at.row + 1, pop->saved_at.col + 1,
                    pop->saved_at.end_row + 1, pop->saved_at.end_col + 1, pop->save );
}

void popup_free( POPUP *pop )
{
    free( pop->save );
    pop->save = NULL;
    pop->save_cells = 0;
    pop->saved = 0;
}

/* ------------------------------------------------------------------ */
/* access letters (DOSFORMS.CPP)                                       */
/* ------------------------------------------------------------------ */

int hot_color( int fg, int bg )
{
    if ( bg == BG_WHITE ) {
        return fg == FG_RED ? FG_BLUE : FG_RED;
    }
    return fg == FG_YELLOW ? FG_BRIGHT_WHITE : FG_YELLOW;
}

int hot_index( const char *text, char letter )
{
    int at, want;

    if ( text == NULL || letter == 0 ) {
        return -1;
    }
    want = toupper( (unsigned char)letter );
    for ( at = 0; text[at]; at++ ) {
        if ( (at == 0 || text[at - 1] == ' ') && toupper( (unsigned char)text[at] ) == want ) {
            return at;
        }
    }
    for ( at = 0; text[at]; at++ ) {
        if ( toupper( (unsigned char)text[at] ) == want ) {
            return at;
        }
    }
    return -1;
}

void df_hot_text( int row, int col, const char *text, char letter, int fg, int bg )
{
    char one[2];
    int at;

    if ( text == NULL ) {
        return;
    }
    df_text( row, col, text, fg, bg );
    at = hot_index( text, letter );
    if ( at < 0 ) {
        return;
    }
    one[0] = text[at];
    one[1] = 0;
    df_text( row, col + at, one, hot_color( fg, bg ), bg );
}

int alt_letter( int key )
{
    static const char top[] = "QWERTYUIOP";
    static const char home[] = "ASDFGHJKL";
    static const char bottom[] = "ZXCVBNM";
    static const char digits[] = "1234567890";
    int scan;

    if ( key < 0x100 || key > 0x1FF ) {
        return 0;
    }
    scan = key & 0xFF;
    if ( scan >= 0x10 && scan <= 0x19 ) {
        return top[scan - 0x10];
    }
    if ( scan >= 0x1E && scan <= 0x26 ) {
        return home[scan - 0x1E];
    }
    if ( scan >= 0x2C && scan <= 0x32 ) {
        return bottom[scan - 0x2C];
    }
    if ( scan >= 0x78 && scan <= 0x81 ) {
        return digits[scan - 0x78];
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* buttons: "[ Label ]" on one row                                     */
/* ------------------------------------------------------------------ */

void button_init( BUTTON *btn, int fg, int bg, const char *label )
{
    memset( btn, 0, sizeof( *btn ) );
    btn->fg = fg;
    btn->bg = bg;
    strncpy( btn->label, label, sizeof( btn->label ) - 1 );
}

void button_row( BUTTON *btn, int row, int col )
{
    int width = btn->label[0] ? (int)strlen( btn->label ) + 4 : 4;

    btn->at.row = btn->at.end_row = row;
    btn->at.col = col;
    btn->at.end_col = col + width - 1;
}

/* With the focus the whole button is one color pair, the letter
   included: it says "Enter presses this", as BUTTON.CPP draws it, and
   the brackets become arrowheads (CP437 11h and 10h). */
void button_draw( const BUTTON *btn )
{
    int top = btn->at.row + 1, left = btn->at.col + 1, right = btn->at.end_col + 1;
    int inner = right - left - 1, len;
    int fg = btn->focus ? FOCUS_FG : btn->fg, bg = btn->focus ? FOCUS_BG : btn->bg;
    char temp[24];

    df_fill( top, left, top, right, bg );
    df_text( top, left, btn->focus ? "\x11" : "[", fg, bg );
    df_text( top, right, btn->focus ? "\x10" : "]", fg, bg );
    if ( btn->label[0] && inner > 0 ) {
        len = (int)strlen( btn->label );
        if ( len > inner ) {
            len = inner;
        }
        memcpy( temp, btn->label, (size_t)len );
        temp[len] = 0;
        df_hot_text( top, left + 1 + (inner - len) / 2, temp, btn->focus ? 0 : btn->hot, fg, bg );
    }
}

int button_hit( const BUTTON *btn, int x, int y )
{
    return y >= btn->at.row && y <= btn->at.end_row && x >= btn->at.col && x <= btn->at.end_col;
}

/* ------------------------------------------------------------------ */
/* a scroll bar: XARC's list and TREEVIEW's folder pane                */
/* ------------------------------------------------------------------ */

/* "vis" cells down from row, col (from 1), only when "count" rows do not
   fit in them: an arrow at each end once there are three cells, the
   track between, and the thumb as big a share of the track as "vis" is
   of "count", as far down it as "top" is down the rows */
void sbar_draw( int row, int col, int vis, int count, int top, int fg, int bg )
{
    int track, max_top, thumb, pos, at, local;
    char cell[2];

    if ( count <= vis || vis <= 0 ) {
        return;
    }
    track = vis >= 3 ? vis - 2 : vis;
    max_top = count - vis;
    thumb = (int)((long)track * vis / count);
    if ( thumb < 1 ) {
        thumb = 1;
    }
    if ( thumb > track ) {
        thumb = track;
    }
    pos = max_top > 0 ? (int)((long)top * (track - thumb) / max_top) : 0;
    cell[1] = 0;
    for ( at = 0; at < vis; at++ ) {
        if ( vis >= 3 && at == 0 ) {
            cell[0] = 0x18;
        } else if ( vis >= 3 && at == vis - 1 ) {
            cell[0] = 0x19;
        } else {
            local = vis >= 3 ? at - 1 : at;
            cell[0] = (char)(local >= pos && local < pos + thumb ? 0xDB : 0xB1);
        }
        df_text( row + at, col, cell, fg, bg );
    }
}

/* A click on cell "at" (from 0) of that bar: an arrow is one row up or
   down from "sel" (and "*arrow" says so, when given), the track the row
   as far down the rows as the click was down the track.  The new row. */
int sbar_pick( int at, int vis, int count, int sel, int *arrow )
{
    int track, local;

    if ( arrow ) {
        *arrow = 0;
    }
    if ( vis >= 3 && (at == 0 || at == vis - 1) ) {
        if ( arrow ) {
            *arrow = 1;
        }
        if ( at == 0 ) {
            return sel > 0 ? sel - 1 : sel;
        }
        return sel < count - 1 ? sel + 1 : sel;
    }
    track = vis >= 3 ? vis - 2 : vis;
    local = at - (vis >= 3 ? 1 : 0);
    if ( local < 0 ) {
        local = 0;
    }
    if ( local > track - 1 ) {
        local = track - 1;
    }
    return track > 1 ? (int)((long)local * (count - 1) / (track - 1)) : 0;
}

/* ------------------------------------------------------------------ */
/* message boxes (DLGBOX.CPP)                                          */
/* ------------------------------------------------------------------ */

#define DLG_MSG_MAX     1024
#define DLG_WRAP_LINES  24
#define DLG_WRAP_COLS   78
#define DLG_MAX_BUTTONS 4

static char dlg_line[DLG_WRAP_LINES][DLG_WRAP_COLS];
static int  dlg_lines, dlg_widest;

/* One wrapper, for the sizing and the painting alike: '\n' starts a
   line where it stands, and everything else breaks at a space, a word
   going to the next line whole unless it is longer than a line. */
static void dlg_wrap( const char *text, int width, int max_lines )
{
    const char *at = text, *scan;
    int len, brk;

    dlg_lines = dlg_widest = 0;
    if ( width < 1 ) {
        width = 1;
    }
    if ( width > DLG_WRAP_COLS - 1 ) {
        width = DLG_WRAP_COLS - 1;
    }
    if ( max_lines > DLG_WRAP_LINES ) {
        max_lines = DLG_WRAP_LINES;
    }
    if ( max_lines < 1 ) {
        max_lines = 1;
    }
    while ( text && *at && dlg_lines < max_lines ) {
        scan = at;
        len = 0;
        brk = -1;
        while ( *scan && *scan != '\n' && len < width ) {
            if ( *scan == ' ' ) {
                brk = len;
            }
            dlg_line[dlg_lines][len++] = *scan++;
        }
        if ( *scan && *scan != '\n' && *scan != ' ' && brk > 0 ) {
            len = brk;
            scan = at + brk;
        }
        while ( len > 0 && dlg_line[dlg_lines][len - 1] == ' ' ) {
            len--;
        }
        dlg_line[dlg_lines][len] = 0;
        if ( len > dlg_widest ) {
            dlg_widest = len;
        }
        dlg_lines++;
        while ( *scan == ' ' ) {
            scan++;
        }
        if ( *scan == '\n' ) {
            scan++;
        }
        at = scan;
    }
    if ( dlg_lines == 0 ) {
        dlg_line[0][0] = 0;
        dlg_lines = 1;
    }
}

/* the first letter of each word not already taken, or any free letter */
static void dlg_hotkeys( const char *const *labels, int count, char *keys )
{
    char used[DLG_MAX_BUTTONS + 1];
    int nused = 0, one, at, prev;
    char ch;

    for ( one = 0; one < count; one++ ) {
        keys[one] = 0;
        for ( at = 0; labels[one][at] && !keys[one]; at++ ) {
            if ( at > 0 && labels[one][at - 1] != ' ' ) {
                continue;
            }
            ch = (char)toupper( (unsigned char)labels[one][at] );
            if ( !isalnum( (unsigned char)ch ) ) {
                continue;
            }
            for ( prev = 0; prev < nused && used[prev] != ch; prev++ ) {
            }
            if ( prev == nused ) {
                keys[one] = ch;
            }
        }
        for ( at = 0; labels[one][at] && !keys[one]; at++ ) {
            ch = (char)toupper( (unsigned char)labels[one][at] );
            if ( !isalnum( (unsigned char)ch ) ) {
                continue;
            }
            for ( prev = 0; prev < nused && used[prev] != ch; prev++ ) {
            }
            if ( prev == nused ) {
                keys[one] = ch;
            }
        }
        if ( keys[one] ) {
            used[nused++] = keys[one];
        }
    }
}

/* The box, sized to its text and centred, or where "place" puts it
   (DiskStat's About box was given its rectangle); the text in it, as
   lines centred one by one or (block) sharing a left edge; buttons on
   the bottom row; and the answer - Enter the button "enter" (the first,
   except where Yes cannot be taken back), Esc the last. */
static int dlg_run( int fg, int bg, const char *title, const char *text, int block,
                    const char *const *labels, int count, int enter, const RECT *place )
{
    POPUP box;
    BUTTON btn[DLG_MAX_BUTTONS];
    char keys[DLG_MAX_BUTTONS], message[DLG_MSG_MAX];
    int rows = df_rows(), cols = df_cols(), wrap, max_lines, w, h, top, left;
    int inner_width, inner_top, inner_height, start_row, line, len, col;
    int total, start, at, result = -1;
    EVENT ev;

    strncpy( message, text ? text : "", sizeof( message ) - 1 );
    message[sizeof( message ) - 1] = 0;

    wrap = cols - 8;
    if ( wrap < 16 ) {
        wrap = 16;
    }
    max_lines = rows - 6;
    dlg_wrap( message, wrap, max_lines );
    w = dlg_widest + 6;
    if ( w < 24 ) {
        w = 24;
    }
    if ( w > cols ) {
        w = cols;
    }
    h = dlg_lines + 5;
    if ( h > rows ) {
        h = rows;
    }
    left = (cols - w) / 2;
    top = (rows - h) / 2;

    popup_init( &box, fg, bg, title );
    box.border = BORDER_DOUBLE;
    box.just = JUST_CENTER;
    if ( place ) {
        popup_place( &box, place->row, place->col, place->end_row, place->end_col );
    } else {
        popup_place( &box, top, left, top + h - 1, left + w - 1 );
    }
    popup_draw( &box );

    inner_width = box.at.end_col - box.at.col - 2;
    inner_top = box.at.row + 1;
    inner_height = box.at.end_row - 2 - inner_top;
    if ( inner_height < 1 ) {
        inner_height = 1;
    }
    dlg_wrap( message, inner_width, inner_height );
    start_row = inner_top + (inner_height - dlg_lines) / 2;
    if ( start_row < inner_top ) {
        start_row = inner_top;
    }
    for ( line = 0; line < dlg_lines; line++ ) {
        len = block ? dlg_widest : (int)strlen( dlg_line[line] );
        col = box.at.col + 1 + (inner_width - len) / 2;
        df_text( start_row + line + 1, col + 1, dlg_line[line], fg, bg );
    }

    dlg_hotkeys( labels, count, keys );
    total = (count - 1) * 2;
    for ( at = 0; at < count; at++ ) {
        total += (int)strlen( labels[at] ) + 4;
    }
    start = box.at.col + 1 + (inner_width - total) / 2;
    if ( start < box.at.col + 1 ) {
        start = box.at.col + 1;
    }
    for ( at = 0; at < count; at++ ) {
        button_init( &btn[at], FG_BLACK, BG_WHITE, labels[at] );
        button_row( &btn[at], box.at.end_row - 1, start );
        button_draw( &btn[at] );
        start += (int)strlen( labels[at] ) + 4 + 2;
    }

    while ( result < 0 ) {
        ev_wait( &ev );
        if ( ev.kind == EV_MOUSE && (ev.press & LEFT_BUTTON) ) {
            for ( at = 0; at < count; at++ ) {
                if ( button_hit( &btn[at], ev.x, ev.y ) ) {
                    result = at;
                    break;
                }
            }
        } else if ( ev.kind == EV_KEY ) {
            if ( ev.key == KEY_ENTER ) {
                result = enter;
            } else if ( ev.key == KEY_ESC ) {
                result = count - 1;
            } else if ( ev.key > 0 && ev.key < 0x100 ) {
                for ( at = 0; at < count; at++ ) {
                    if ( keys[at] && toupper( ev.key ) == keys[at] ) {
                        result = at;
                        break;
                    }
                }
            }
        }
    }
    popup_restore( &box );
    popup_free( &box );
    return result;
}

static const char *const ok_only[] = { "OK" };

int msg_box( int fg, int bg, const char *title, const char *text, int buttons )
{
    static const char *const okcancel[] = { "OK", "Cancel" };
    static const char *const yesno[] = { "Yes", "No" };
    int picked;

    if ( buttons == DB_YESNO || buttons == DB_YESNO_NO ) {
        picked = dlg_run( fg, bg, title, text, 0, yesno, 2, buttons == DB_YESNO_NO ? 1 : 0, NULL );
        return picked == 0 ? ANS_YES : ANS_NO;
    }
    if ( buttons == DB_OKCANCEL ) {
        picked = dlg_run( fg, bg, title, text, 0, okcancel, 2, 0, NULL );
        return picked == 0 ? ANS_OK : ANS_CANCEL;
    }
    return msg_ok( fg, bg, title, text, NULL );
}

int msg_ok( int fg, int bg, const char *title, const char *text, const RECT *at )
{
    dlg_run( fg, bg, title, text, 0, ok_only, 1, 0, at );
    return ANS_OK;
}

void msg_block( const char *title, const char *text )
{
    dlg_run( FG_BLACK, BG_WHITE, title, text, 1, ok_only, 1, 0, NULL );
}

int msg_choose( int fg, int bg, const char *title, const char *text,
                const char *const *labels, int count )
{
    if ( count > DLG_MAX_BUTTONS ) {
        count = DLG_MAX_BUTTONS;
    }
    return dlg_run( fg, bg, title, text, 0, labels, count, 0, NULL );
}

/* ------------------------------------------------------------------ */
/* the title and status lines (TITLEBAR.CPP, STATBAR.CPP)              */
/* ------------------------------------------------------------------ */

static char title_text[35];
static char status_text[160];
static int  title_fg = FG_BLACK, title_bg = BG_CYAN;    /* XArc's; TreeView sets its own */
static int  status_fg = FG_BLACK, status_bg = BG_CYAN;

void title_set( const char *text )
{
    strncpy( title_text, text, sizeof( title_text ) - 1 );
    title_text[sizeof( title_text ) - 1] = 0;
}

void title_colors( int fg, int bg )
{
    title_fg = fg;
    title_bg = bg;
}

void status_colors( int fg, int bg )
{
    status_fg = fg;
    status_bg = bg;
}

/* row 1, centred, and the close box in the corner: "[-]" with the box
   line's dash, which is what the toolkit drew when there was a mouse
   object at all - and XArc and DiskStat always made one */
void title_draw( void )
{
    char box[4];
    int len = (int)strlen( title_text ), cols = df_cols();

    df_clear_row( 1, title_fg, title_bg );
    if ( title_text[0] ) {
        df_text( 1, len < cols ? (cols - len) / 2 + 1 : 1, title_text, title_fg, title_bg );
    }
    box[0] = '[';
    box[1] = (char)196;
    box[2] = ']';
    box[3] = 0;
    df_text( 1, 1, box, title_fg, title_bg );
}

/* clipped to the width less three, as the toolkit's was */
void status_set( const char *text )
{
    int room = df_cols() - 3;

    if ( room > (int)sizeof( status_text ) - 1 ) {
        room = (int)sizeof( status_text ) - 1;
    }
    if ( room < 1 ) {
        room = 1;
    }
    status_text[0] = 0;
    if ( text ) {
        strncpy( status_text, text, (size_t)room );
        status_text[room] = 0;
    }
    status_draw();
}

void status_draw( void )
{
    df_clear_row( df_rows(), status_fg, status_bg );
    if ( status_text[0] ) {
        df_text( df_rows(), 1, status_text, status_fg, status_bg );
    }
}

/* ------------------------------------------------------------------ */
/* a disk that is not there (CRITERR.CPP)                              */
/* ------------------------------------------------------------------ */

#define CE_WRITE        0x01
#define CE_CHARDEV      0x80

void crit_install( void )
{
    REGS regs;

    xa_clear( &regs );
    regs.edx = (uint32_t)crit_handler;
    xa_dos( &regs, 0x2524 );
}

void crit_clear( void )
{
    crit_hits = 0;
    crit_code = 0;
    crit_drive = 0;
    crit_flags = 0;
}

int crit_hit( void )
{
    return (int)crit_hits;
}

void crit_text( char *buf, int size )
{
    char line[80];
    char letter = (char)('A' + crit_drive);
    int code = crit_code & 0xFF;

    if ( size <= 0 ) {
        return;
    }
    if ( crit_flags & CE_CHARDEV ) {
        strcpy( line, "Device error." );
    } else if ( code == 0x02 ) {
        sprintf( line, "No disk in drive %c:.", letter );
    } else if ( code == 0x00 ) {
        sprintf( line, "The disk in drive %c: is write-protected.", letter );
    } else {
        sprintf( line, "Error %s drive %c:.", (crit_flags & CE_WRITE) ? "writing" : "reading",
                 letter );
    }
    strncpy( buf, line, (size_t)size - 1 );
    buf[size - 1] = 0;
}

/* Retry or Cancel.  Retry has the kernel forget its buffers first (0Dh),
   or what it kept of the sector it could not read would be read again. */
int crit_ask( void )
{
    static const char *const labels[] = { "Retry", "Cancel" };
    REGS regs;
    char text[80];

    crit_text( text, sizeof( text ) );
    if ( msg_choose( FG_BLACK, BG_WHITE, "Error", text, labels, 2 ) != 0 ) {
        return 0;
    }
    xa_clear( &regs );
    xa_dos( &regs, 0x0D00 );
    return 1;
}
