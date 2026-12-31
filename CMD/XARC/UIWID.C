/*
 * UIWID.C - the DOSForms toolkit's widgets that XARC uses beyond UI.C's
 * boxes, as C: a field to type in and the box around one, check boxes
 * and a set of choices, the progress and "please wait" boxes, and the
 * text viewer.  TREEVIEW has no use for them and does not link this.
 *
 * Each is the toolkit's class of the same name done over (TEXTFLD.CPP,
 * INPUTBOX.CPP, CHECKBOX.CPP, PROGBOX.CPP, TEXTVIEW.CPP) with the same
 * sizes, places, colors and keys, so that the screens are the DOS
 * program's.
 */
#include "dforms.h"

/* Keep the TAIL of a name that will not fit: the file at the end is what
   identifies it.  "dst" holds room + 1. */
void shorten_tail( char *dst, int room, const char *text )
{
    int len;

    if ( text == NULL ) {
        text = "";
    }
    len = (int)strlen( text );
    if ( room < 4 ) {
        dst[0] = 0;
        return;
    }
    if ( len <= room ) {
        strcpy( dst, text );
        return;
    }
    strcpy( dst, "..." );
    strcat( dst, text + (len - (room - 3)) );
}

/* ------------------------------------------------------------------ */
/* a field (TEXTFLD.CPP)                                               */
/* ------------------------------------------------------------------ */

void field_init( FIELD *fld, int fg, int bg )
{
    memset( fld, 0, sizeof( *fld ) );
    fld->fg = fg;
    fld->bg = bg;
    fld->maxlen = TF_TEXT_MAX - 1;
}

/* one column kept free at the right, for the cursor past the last
   character to sit in */
static void field_clamp( FIELD *fld )
{
    if ( fld->cur < 0 ) {
        fld->cur = 0;
    }
    if ( fld->cur > fld->len ) {
        fld->cur = fld->len;
    }
    if ( fld->width < 1 ) {
        fld->scroll = 0;
        return;
    }
    if ( fld->width < 3 ) {
        fld->scroll = fld->cur;
        return;
    }
    if ( fld->cur < fld->scroll ) {
        fld->scroll = fld->cur;
    }
    if ( fld->cur > fld->scroll + fld->width - 2 ) {
        fld->scroll = fld->cur - (fld->width - 2);
    }
    if ( fld->scroll < 0 ) {
        fld->scroll = 0;
    }
}

void field_place( FIELD *fld, int row, int col, int width )
{
    fld->row = row;
    fld->col = col;
    fld->width = width > TF_TEXT_MAX - 1 ? TF_TEXT_MAX - 1 : width;
    fld->scroll = 0;
    field_clamp( fld );
}

void field_set( FIELD *fld, const char *text )
{
    fld->buffer[0] = 0;
    if ( text ) {
        strncpy( fld->buffer, text, (size_t)fld->maxlen );
        fld->buffer[fld->maxlen] = 0;
    }
    fld->len = (int)strlen( fld->buffer );
    fld->cur = fld->len;
    fld->scroll = 0;
    field_clamp( fld );
}

void field_max( FIELD *fld, int max )
{
    if ( max < 1 ) {
        max = 1;
    }
    if ( max > TF_TEXT_MAX - 1 ) {
        max = TF_TEXT_MAX - 1;
    }
    fld->maxlen = max;
    if ( fld->len > max ) {
        fld->len = max;
        fld->buffer[max] = 0;
    }
    field_clamp( fld );
}

int field_hit( const FIELD *fld, int x, int y )
{
    return y == fld->row && x >= fld->col && x < fld->col + fld->width;
}

void field_draw( FIELD *fld )
{
    char out[TF_TEXT_MAX], cell[2];
    int at, src;

    if ( fld->width < 1 ) {
        return;
    }
    field_clamp( fld );
    for ( at = 0; at < fld->width; at++ ) {
        src = fld->scroll + at;
        out[at] = src < fld->len ? (fld->masked ? (char)250 : fld->buffer[src]) : ' ';
    }
    out[fld->width] = 0;
    df_text( fld->row + 1, fld->col + 1, out, fld->fg, fld->bg );
    if ( fld->focus && fld->cur - fld->scroll >= 0 && fld->cur - fld->scroll < fld->width ) {
        cell[0] = fld->cur < fld->len ? (fld->masked ? (char)250 : fld->buffer[fld->cur]) : ' ';
        cell[1] = 0;
        df_text( fld->row + 1, fld->col + 1 + (fld->cur - fld->scroll), cell, FG_WHITE, BG_BLACK );
    }
}

int field_event( FIELD *fld, const EVENT *ev )
{
    int at;

    if ( ev->kind == EV_MOUSE ) {
        if ( !(ev->press & LEFT_BUTTON) || !field_hit( fld, ev->x, ev->y ) ) {
            return 0;
        }
        fld->focus = 1;
        fld->cur = fld->scroll + (ev->x - fld->col);
        if ( fld->cur > fld->len ) {
            fld->cur = fld->len;
        }
        field_draw( fld );
        return 1;
    }
    if ( ev->kind != EV_KEY || !fld->focus ) {
        return 0;
    }
    switch ( ev->key ) {
    case KEY_LEFT:
        if ( fld->cur > 0 ) {
            fld->cur--;
        }
        break;
    case KEY_RIGHT:
        if ( fld->cur < fld->len ) {
            fld->cur++;
        }
        break;
    case KEY_HOME:
        fld->cur = 0;
        break;
    case KEY_END:
        fld->cur = fld->len;
        break;
    case KEY_DEL:
        if ( fld->cur < fld->len ) {
            for ( at = fld->cur; at < fld->len - 1; at++ ) {
                fld->buffer[at] = fld->buffer[at + 1];
            }
            fld->buffer[--fld->len] = 0;
        }
        break;
    case KEY_BS:
        if ( fld->cur > 0 ) {
            for ( at = fld->cur - 1; at < fld->len - 1; at++ ) {
                fld->buffer[at] = fld->buffer[at + 1];
            }
            fld->buffer[--fld->len] = 0;
            fld->cur--;
        }
        break;
    default:
        if ( ev->key < 32 || ev->key > 255 || ev->key == 127 ) {
            return 0;
        }
        if ( fld->len >= fld->maxlen ) {
            break;
        }
        for ( at = fld->len; at > fld->cur; at-- ) {
            fld->buffer[at] = fld->buffer[at - 1];
        }
        fld->buffer[fld->cur++] = (char)ev->key;
        fld->buffer[++fld->len] = 0;
        break;
    }
    field_draw( fld );
    return 1;
}

/* ------------------------------------------------------------------ */
/* the input box (INPUTBOX.CPP)                                        */
/* ------------------------------------------------------------------ */

#define IB_W_MIN    62
#define IB_H        8

int input_box( int fg, int bg, const char *title, const char *prompt,
               char *text, int maxlen, int flags )
{
    POPUP box;
    FIELD fld;
    BUTTON ok, cancel, skip;
    char shown[128];
    int rows = df_rows(), cols = df_cols(), want, room, top, left, row, wide, oc;
    int result = -1, has_skip = (flags & IB_SKIPBTN) != 0;
    EVENT ev;

    want = prompt ? (int)strlen( prompt ) + 6 : IB_W_MIN;
    if ( want < IB_W_MIN ) {
        want = IB_W_MIN;
    }
    if ( want > cols - 2 ) {
        want = cols - 2;
    }
    if ( want < 24 ) {
        want = 24;
    }
    room = want - 6;
    if ( room > (int)sizeof( shown ) - 1 ) {
        room = (int)sizeof( shown ) - 1;
    }
    shown[0] = 0;
    if ( prompt && room > 0 ) {
        strncpy( shown, prompt, (size_t)room );
        shown[room] = 0;
    }
    left = (cols - want) / 2;
    top = (rows - IB_H) / 2;

    popup_init( &box, fg, bg, title );
    box.border = BORDER_DOUBLE;
    box.just = JUST_CENTER;
    popup_place( &box, top, left, top + IB_H - 1, left + want - 1 );
    popup_draw( &box );
    df_text( box.at.row + 3, box.at.col + 4, shown, fg, bg );

    row = box.at.row + IB_H - 2;
    wide = has_skip ? 33 : 20;
    oc = box.at.col + (want - wide) / 2;
    if ( oc < box.at.col + 2 ) {
        oc = box.at.col + 2;
    }
    button_init( &ok, FG_WHITE, BG_CYAN, "OK" );
    button_init( &skip, FG_WHITE, BG_CYAN, "Skip F3" );
    button_init( &cancel, FG_WHITE, BG_CYAN, "Cancel" );
    button_row( &ok, row, oc );
    if ( has_skip ) {
        button_row( &skip, row, oc + 8 );
        button_row( &cancel, row, oc + 21 );
    } else {
        button_row( &cancel, row, oc + 10 );
    }
    button_draw( &ok );
    if ( has_skip ) {
        button_draw( &skip );
    }
    button_draw( &cancel );

    field_init( &fld, FG_BLACK, BG_WHITE );
    fld.focus = 1;
    fld.masked = (flags & IB_MASKED) != 0;
    if ( maxlen > 0 ) {
        field_max( &fld, maxlen );
    }
    field_set( &fld, text );
    field_place( &fld, box.at.row + 4, box.at.col + 3, want - 6 < 8 ? 8 : want - 6 );
    field_draw( &fld );

    while ( result < 0 ) {
        ev_wait( &ev );
        if ( ev.kind == EV_KEY ) {
            if ( has_skip && ev.key == KEY_F3 ) {
                result = IB_SKIP;
            } else if ( ev.key == KEY_ENTER ) {
                result = IB_OK;
            } else if ( ev.key == KEY_ESC ) {
                result = IB_CANCEL;
            } else {
                field_event( &fld, &ev );
            }
        } else if ( ev.kind == EV_MOUSE && (ev.press & LEFT_BUTTON) ) {
            if ( button_hit( &ok, ev.x, ev.y ) ) {
                result = IB_OK;
            } else if ( has_skip && button_hit( &skip, ev.x, ev.y ) ) {
                result = IB_SKIP;
            } else if ( button_hit( &cancel, ev.x, ev.y ) ) {
                result = IB_CANCEL;
            } else {
                field_event( &fld, &ev );
            }
        }
    }
    popup_restore( &box );
    popup_free( &box );
    if ( result == IB_OK ) {
        strcpy( text, fld.buffer );
    }
    return result;
}

/* ------------------------------------------------------------------ */
/* check boxes and a set of choices (CHECKBOX.CPP)                     */
/* ------------------------------------------------------------------ */

void check_init( CHECK *chk, int fg, int bg, const char *label, int row, int col )
{
    memset( chk, 0, sizeof( *chk ) );
    chk->fg = fg;
    chk->bg = bg;
    strncpy( chk->label, label, sizeof( chk->label ) - 1 );
    chk->row = row;
    chk->col = col;
    chk->end_col = col + 3 + (int)strlen( chk->label );
}

void check_draw( const CHECK *chk )
{
    df_text( chk->row + 1, chk->col + 1, chk->checked ? "[X] " : "[ ] ", chk->fg, chk->bg );
    if ( chk->focus ) {
        df_text( chk->row + 1, chk->col + 5, chk->label, FOCUS_FG, FOCUS_BG );
    } else {
        df_hot_text( chk->row + 1, chk->col + 5, chk->label, chk->hot, chk->fg, chk->bg );
    }
}

static int check_hit( const CHECK *chk, int x, int y )
{
    return y == chk->row && x >= chk->col && x <= chk->end_col;
}

int check_event( CHECK *chk, const EVENT *ev )
{
    if ( (ev->kind == EV_MOUSE && (ev->press & LEFT_BUTTON) && check_hit( chk, ev->x, ev->y ))
         || (ev->kind == EV_KEY && chk->focus && ev->key == ' ') ) {
        chk->checked = !chk->checked;
        check_draw( chk );
        return 1;
    }
    return 0;
}

void radio_init( RADIO *rad, int fg, int bg, int row, int col )
{
    memset( rad, 0, sizeof( *rad ) );
    rad->fg = fg;
    rad->bg = bg;
    rad->row = row;
    rad->col = col;
}

void radio_add( RADIO *rad, const char *label, char key )
{
    if ( rad->count < RG_MAX ) {
        strncpy( rad->item[rad->count], label, sizeof( rad->item[0] ) - 1 );
        rad->key[rad->count] = key;
        rad->count++;
    }
}

/* the chosen item shows the focus while the set has it; every other
   label shows its letter */
void radio_draw( const RADIO *rad )
{
    int at, row;

    for ( at = 0; at < rad->count; at++ ) {
        row = rad->row + 1 + at;
        df_text( row, rad->col + 1, at == rad->chosen ? "(*) " : "( ) ", rad->fg, rad->bg );
        if ( rad->focused && at == rad->chosen ) {
            df_text( row, rad->col + 5, rad->item[at], FOCUS_FG, FOCUS_BG );
        } else {
            df_hot_text( row, rad->col + 5, rad->item[at], rad->key[at], rad->fg, rad->bg );
        }
    }
}

/* the item at a cell, or -1 */
static int radio_hit( const RADIO *rad, int x, int y )
{
    int at = y - rad->row;

    if ( at < 0 || at >= rad->count || x < rad->col
         || x > rad->col + 3 + (int)strlen( rad->item[at] ) ) {
        return -1;
    }
    return at;
}

/* the item a letter names, or -1 */
static int radio_find( const RADIO *rad, int letter )
{
    int at;

    if ( letter <= 0 || letter >= 0x100 ) {
        return -1;
    }
    for ( at = 0; at < rad->count; at++ ) {
        if ( rad->key[at] && toupper( letter ) == toupper( (unsigned char)rad->key[at] ) ) {
            return at;
        }
    }
    return -1;
}

/* a click picks a line and gives the arrows to the set, as the
   toolkit's did; until then the arrows are somebody else's */
int radio_event( RADIO *rad, const EVENT *ev )
{
    int at;

    if ( ev->kind == EV_MOUSE ) {
        if ( !(ev->press & LEFT_BUTTON) ) {
            return 0;
        }
        at = radio_hit( rad, ev->x, ev->y );
        if ( at < 0 ) {
            return 0;
        }
        rad->focused = 1;
        rad->chosen = at;
        radio_draw( rad );
        return 1;
    }
    if ( ev->kind != EV_KEY || !rad->focused ) {
        return 0;
    }
    at = radio_find( rad, ev->key );
    if ( at >= 0 ) {
        rad->chosen = at;
        radio_draw( rad );
        return 1;
    }
    if ( ev->key == KEY_UP ) {
        if ( rad->chosen > 0 ) {
            rad->chosen--;
            radio_draw( rad );
        }
        return 1;
    }
    if ( ev->key == KEY_DOWN ) {
        if ( rad->chosen < rad->count - 1 ) {
            rad->chosen++;
            radio_draw( rad );
        }
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* the Tab order of one dialog (DOSFORMS.CPP's DfFocusRing): DFORMS.H  */
/* says what each key does                                             */
/* ------------------------------------------------------------------ */

void ring_init( RING *ring )
{
    memset( ring, 0, sizeof( *ring ) );
    ring->current = -1;
    ring->pressed = -1;
}

int ring_add( RING *ring, int kind, void *ctl, char hot )
{
    if ( ctl == NULL || ring->count >= RING_MAX ) {
        return -1;
    }
    ring->kind[ring->count] = kind;
    ring->ctl[ring->count] = ctl;
    ring->hot[ring->count] = (char)toupper( (unsigned char)hot );
    return ring->count++;
}

static void ring_mark( RING *ring, int index, int on )
{
    switch ( ring->kind[index] ) {
    case RC_FIELD:
        ((FIELD *)ring->ctl[index])->focus = on;
        break;
    case RC_BUTTON:
        ((BUTTON *)ring->ctl[index])->focus = on;
        break;
    case RC_CHECK:
        ((CHECK *)ring->ctl[index])->focus = on;
        break;
    default:
        ((RADIO *)ring->ctl[index])->focused = on;
        break;
    }
}

static void ring_draw( RING *ring, int index )
{
    switch ( ring->kind[index] ) {
    case RC_FIELD:
        field_draw( (FIELD *)ring->ctl[index] );
        break;
    case RC_BUTTON:
        button_draw( (BUTTON *)ring->ctl[index] );
        break;
    case RC_CHECK:
        check_draw( (CHECK *)ring->ctl[index] );
        break;
    default:
        radio_draw( (RADIO *)ring->ctl[index] );
        break;
    }
}

/* the control's own response to a key or a click */
static int ring_offer( RING *ring, int index, const EVENT *ev )
{
    switch ( ring->kind[index] ) {
    case RC_FIELD:
        return field_event( (FIELD *)ring->ctl[index], ev );
    case RC_CHECK:
        return check_event( (CHECK *)ring->ctl[index], ev );
    case RC_RADIO:
        return radio_event( (RADIO *)ring->ctl[index], ev );
    }
    return 0;
}

static int ring_hit( RING *ring, int index, int x, int y )
{
    switch ( ring->kind[index] ) {
    case RC_FIELD:
        return field_hit( (FIELD *)ring->ctl[index], x, y );
    case RC_BUTTON:
        return button_hit( (BUTTON *)ring->ctl[index], x, y );
    case RC_CHECK:
        return check_hit( (CHECK *)ring->ctl[index], x, y );
    }
    return radio_hit( (RADIO *)ring->ctl[index], x, y ) >= 0;
}

/* does the letter belong to the control: the one given to ring_add, or
   its own */
static int ring_has( RING *ring, int index, char letter )
{
    const CHECK *chk;

    if ( ring->hot[index] == letter ) {
        return 1;
    }
    switch ( ring->kind[index] ) {
    case RC_BUTTON:
        return toupper( (unsigned char)((BUTTON *)ring->ctl[index])->hot ) == letter;
    case RC_CHECK:
        chk = (const CHECK *)ring->ctl[index];
        return chk->hot && toupper( (unsigned char)chk->hot ) == letter;
    case RC_RADIO:
        return radio_find( (RADIO *)ring->ctl[index], letter ) >= 0;
    }
    return 0;
}

void ring_start( RING *ring, int index )
{
    int at;

    if ( index < 0 || index >= ring->count ) {
        index = ring->count > 0 ? 0 : -1;
    }
    for ( at = 0; at < ring->count; at++ ) {
        ring_mark( ring, at, at == index );
    }
    ring->current = index;
}

void ring_focus( RING *ring, int index )
{
    int was = ring->current;

    if ( index < 0 || index >= ring->count || index == was ) {
        return;
    }
    ring->current = index;
    if ( was >= 0 ) {
        ring_mark( ring, was, 0 );
        ring_draw( ring, was );
    }
    ring_mark( ring, index, 1 );
    ring_draw( ring, index );
}

static void ring_next( RING *ring )
{
    if ( ring->count > 0 ) {
        ring_focus( ring, (ring->current + 1) % ring->count );
    }
}

static void ring_prev( RING *ring )
{
    if ( ring->count > 0 ) {
        ring_focus( ring, ring->current <= 0 ? ring->count - 1 : ring->current - 1 );
    }
}

/* an access letter: the focus goes there, and a button is pressed while
   a check box is toggled and a set of choices takes the item named */
static int ring_fire( RING *ring, int index, char letter )
{
    CHECK *chk;
    RADIO *rad;
    int at;

    ring_focus( ring, index );
    switch ( ring->kind[index] ) {
    case RC_BUTTON:
        ring->pressed = index;
        return RING_PRESSED;
    case RC_CHECK:
        chk = (CHECK *)ring->ctl[index];
        chk->checked = !chk->checked;
        check_draw( chk );
        break;
    case RC_RADIO:
        rad = (RADIO *)ring->ctl[index];
        at = radio_find( rad, letter );
        if ( at >= 0 ) {
            rad->chosen = at;
            radio_draw( rad );
        }
        break;
    }
    return RING_USED;
}

static int ring_find( RING *ring, char letter )
{
    int at;

    for ( at = 0; at < ring->count; at++ ) {
        if ( ring_has( ring, at, letter ) ) {
            return at;
        }
    }
    return -1;
}

int ring_key( RING *ring, int key )
{
    int kind = ring->current >= 0 ? ring->kind[ring->current] : -1, at;
    char letter;
    EVENT ev;

    ring->pressed = -1;
    if ( ring->count < 1 || key == 0 ) {
        return RING_UNUSED;
    }
    if ( key == KEY_TAB ) {
        ring_next( ring );
        return RING_USED;
    }
    if ( key == KEY_SHTAB ) {
        ring_prev( ring );
        return RING_USED;
    }
    if ( kind == RC_BUTTON && (key == KEY_ENTER || key == ' ') ) {
        ring->pressed = ring->current;
        return RING_PRESSED;
    }
    letter = (char)alt_letter( key );
    if ( letter ) {
        at = ring_find( ring, letter );
        return at >= 0 ? ring_fire( ring, at, letter ) : RING_UNUSED;
    }
    /* a button is offered no keys: Enter and Space are above, and its
       letter is found below like any other control's */
    if ( kind >= 0 && kind != RC_BUTTON ) {
        memset( &ev, 0, sizeof( ev ) );
        ev.kind = EV_KEY;
        ev.key = key;
        if ( ring_offer( ring, ring->current, &ev ) ) {
            return RING_USED;
        }
    }
    if ( kind == RC_FIELD ) {
        return RING_UNUSED;
    }
    if ( key > 0 && key < 0x80 && isalnum( key ) ) {
        letter = (char)toupper( key );
        at = ring_find( ring, letter );
        if ( at >= 0 ) {
            return ring_fire( ring, at, letter );
        }
    }
    if ( key == KEY_LEFT || key == KEY_UP ) {
        ring_prev( ring );
        return RING_USED;
    }
    if ( key == KEY_RIGHT || key == KEY_DOWN ) {
        ring_next( ring );
        return RING_USED;
    }
    return RING_UNUSED;
}

int ring_click( RING *ring, const EVENT *ev )
{
    int at;

    ring->pressed = -1;
    if ( ev->kind != EV_MOUSE || !(ev->press & LEFT_BUTTON) ) {
        return RING_UNUSED;
    }
    for ( at = 0; at < ring->count; at++ ) {
        if ( !ring_hit( ring, at, ev->x, ev->y ) ) {
            continue;
        }
        ring_focus( ring, at );
        if ( ring->kind[at] == RC_BUTTON ) {
            ring->pressed = at;
            return RING_PRESSED;
        }
        ring_offer( ring, at, ev );     /* the field's cursor, the box's tick */
        return RING_USED;
    }
    return RING_UNUSED;
}

/* ------------------------------------------------------------------ */
/* the progress box and the wait box (PROGBOX.CPP)                     */
/* ------------------------------------------------------------------ */

#define PB_HEIGHT   6

static POPUP prog_box;
static int   prog_opened, prog_cancelled;

void prog_open( const char *title )
{
    int rows = df_rows(), cols = df_cols(), bw = PB_WIDTH, left, top;

    if ( prog_opened ) {
        return;
    }
    if ( bw > cols ) {
        bw = cols;
    }
    left = (cols - bw) / 2;
    top = (rows - PB_HEIGHT) / 2;
    popup_init( &prog_box, FG_BLACK, BG_WHITE, title );
    prog_box.border = BORDER_DOUBLE;
    prog_box.just = JUST_CENTER;
    popup_place( &prog_box, top, left, top + PB_HEIGHT - 1, left + bw - 1 );
    popup_draw( &prog_box );
    df_bar( top + 4, left + 3, PB_ROOM, 0, 1, FG_BLUE, BG_WHITE );
    df_text( top + 5, left + 3, "Press Esc to cancel", FG_BLACK, BG_WHITE );
    prog_cancelled = 0;
    prog_opened = 1;
    df_flush();
}

int prog_is_open( void )
{
    return prog_opened;
}

/* the name line and the bar, then a look for Esc that does not wait.
   Once the answer is "stop" it stays "stop". */
int prog_update( const char *text, uint32_t done, uint32_t total )
{
    char line[PB_ROOM + 2];
    int row, col, room, len;
    EVENT ev;

    if ( prog_cancelled ) {
        return 0;
    }
    if ( !prog_opened ) {
        return 1;
    }
    if ( total < 1 ) {
        total = 1;
    }
    if ( done > total ) {
        done = total;
    }
    row = prog_box.at.row;
    col = prog_box.at.col;
    room = prog_box.at.end_col - prog_box.at.col - 5;
    if ( room > PB_ROOM ) {
        room = PB_ROOM;
    }
    if ( room < 1 ) {
        room = 1;
    }
    if ( text ) {
        shorten_tail( line, room, text );
        for ( len = (int)strlen( line ); len < room; len++ ) {
            line[len] = ' ';
        }
        line[room] = 0;
        df_text( row + 3, col + 3, line, FG_BLACK, BG_WHITE );
    }
    df_bar( row + 4, col + 3, room, done, total, FG_BLUE, BG_WHITE );
    while ( ev_poll( &ev ) ) {
        if ( ev.kind == EV_KEY && ev.key == KEY_ESC ) {
            prog_cancelled = 1;
        }
    }
    return !prog_cancelled;
}

void prog_close( void )
{
    if ( !prog_opened ) {
        return;
    }
    prog_opened = 0;
    popup_restore( &prog_box );
    popup_free( &prog_box );
}

static POPUP wait_box;
static int   wait_opened;

void wait_open( const char *message )
{
    int rows = df_rows(), cols = df_cols(), bh = 5, w, bw, left, top;
    char shown[128];

    if ( wait_opened ) {
        return;
    }
    w = message ? (int)strlen( message ) : 0;
    if ( w > cols - 6 ) {
        w = cols - 6;
    }
    if ( w > (int)sizeof( shown ) - 1 ) {
        w = (int)sizeof( shown ) - 1;
    }
    bw = w + 6;
    if ( bw < 24 ) {
        bw = 24;
    }
    if ( bw > cols ) {
        bw = cols;
    }
    left = (cols - bw) / 2;
    top = (rows - bh) / 2;
    popup_init( &wait_box, FG_BLACK, BG_WHITE, "Please Wait" );
    wait_box.border = BORDER_DOUBLE;
    wait_box.just = JUST_CENTER;
    popup_place( &wait_box, top, left, top + bh - 1, left + bw - 1 );
    popup_draw( &wait_box );
    if ( message ) {
        memcpy( shown, message, (size_t)w );
    }
    shown[w] = 0;
    df_text( top + 3, left + (bw - w) / 2 + 1, shown, FG_BLACK, BG_WHITE );
    wait_opened = 1;
    df_flush();
}

void wait_close( void )
{
    if ( !wait_opened ) {
        return;
    }
    wait_opened = 0;
    popup_restore( &wait_box );
    popup_free( &wait_box );
}

/* ------------------------------------------------------------------ */
/* the text viewer (TEXTVIEW.CPP)                                      */
/* ------------------------------------------------------------------ */

#define TV_MAX_BYTES    (192L * 1024L)
#define TV_MAX_LINES    8192
#define TV_TAB          8
#define TV_LINEBUF      168
#define TV_FIND_MAX     64

typedef struct {
    char  *text;
    long   text_len;
    char **line;
    int    lines, truncated, top, left;
    char   find[TV_FIND_MAX];
    int    hit, not_found;
    char   title[40];
    POPUP  box;
    BUTTON close;
} VIEWER;

/* tabs to spaces, CRs dropped, control bytes as '.', and the lines
   indexed by pointing into the one buffer */
static int tv_index( VIEWER *tv, const char *raw, long got, int cut )
{
    long at, out_len = 0;
    int col = 0, pad;
    unsigned char ch;

    tv->truncated = cut;
    for ( at = 0; at < got; at++ ) {
        if ( raw[at] == '\t' ) {
            out_len += TV_TAB - col % TV_TAB;
            col += TV_TAB - col % TV_TAB;
        } else if ( raw[at] == '\n' ) {
            out_len++;
            col = 0;
        } else if ( raw[at] != '\r' ) {
            out_len++;
            col++;
        }
    }
    tv->text = (char *)malloc( (size_t)out_len + 2 );
    if ( tv->text == NULL ) {
        return -1;
    }
    col = 0;
    tv->text_len = 0;
    for ( at = 0; at < got; at++ ) {
        ch = (unsigned char)raw[at];
        if ( ch == '\t' ) {
            for ( pad = TV_TAB - col % TV_TAB; pad > 0; pad-- ) {
                tv->text[tv->text_len++] = ' ';
                col++;
            }
        } else if ( ch == '\n' ) {
            tv->text[tv->text_len++] = '\n';
            col = 0;
        } else if ( ch == '\r' ) {
            /* dropped: CRLF and LF look the same here */
        } else if ( ch < 32 || ch == 127 ) {
            tv->text[tv->text_len++] = '.';
            col++;
        } else {
            tv->text[tv->text_len++] = (char)ch;
            col++;
        }
    }
    tv->text[tv->text_len] = 0;
    tv->line = (char **)malloc( (size_t)TV_MAX_LINES * sizeof( char * ) );
    if ( tv->line == NULL ) {
        free( tv->text );
        tv->text = NULL;
        return -1;
    }
    tv->lines = 0;
    tv->line[tv->lines++] = tv->text;
    for ( at = 0; at < tv->text_len && tv->lines < TV_MAX_LINES; at++ ) {
        if ( tv->text[at] == '\n' ) {
            tv->text[at] = 0;
            tv->line[tv->lines++] = tv->text + at + 1;
        }
    }
    /* the table is full: the last line it holds still ends at its own
       newline, and only what follows that is left out */
    if ( tv->lines >= TV_MAX_LINES ) {
        for ( ; at < tv->text_len && tv->text[at] != '\n'; at++ ) {
        }
        if ( at < tv->text_len ) {
            tv->text[at] = 0;
            if ( at + 1 < tv->text_len ) {
                tv->truncated = 1;
            }
        }
    }
    if ( tv->lines > 1 && tv->line[tv->lines - 1][0] == 0 ) {
        tv->lines--;
    }
    return tv->lines;
}

static int tv_vis_rows( const VIEWER *tv )
{
    int h = tv->box.at.end_row - tv->box.at.row + 1 - 3;

    return h < 1 ? 1 : h;
}

static int tv_vis_cols( const VIEWER *tv )
{
    int w = tv->box.at.end_col - tv->box.at.col + 1;

    if ( w < 1 ) {
        w = 1;
    }
    return w > TV_LINEBUF - 2 ? TV_LINEBUF - 2 : w;
}

static void tv_clamp( VIEWER *tv )
{
    int vis = tv_vis_rows( tv ), max_top = tv->lines > vis ? tv->lines - vis : 0;

    if ( tv->top > max_top ) {
        tv->top = max_top;
    }
    if ( tv->top < 0 ) {
        tv->top = 0;
    }
    if ( tv->left < 0 ) {
        tv->left = 0;
    }
    if ( tv->left > 512 ) {
        tv->left = 512;
    }
}

static void tv_render( VIEWER *tv )
{
    int vis = tv_vis_rows( tv ), iw = tv_vis_cols( tv ), at, idx, len, used, last;
    int row0 = tv->box.at.row, col0 = tv->box.at.col, fg, bg;
    char out[TV_LINEBUF];
    const char *src;

    df_fill( row0 + 1, col0 + 1, tv->box.at.end_row + 1, tv->box.at.end_col + 1, BG_WHITE );

    /* the title, centred on the first row */
    len = (int)strlen( tv->title );
    used = 0;
    for ( at = (iw - len) / 2; at > 0 && used < iw; at-- ) {
        out[used++] = ' ';
    }
    for ( at = 0; tv->title[at] && used < iw; at++ ) {
        out[used++] = tv->title[at];
    }
    while ( used < iw ) {
        out[used++] = ' ';
    }
    out[used] = 0;
    df_text( row0 + 1, col0 + 1, out, FG_BLACK, BG_CYAN );

    for ( at = 0; at < vis; at++ ) {
        idx = tv->top + at;
        src = "";
        if ( idx < tv->lines ) {
            len = (int)strlen( tv->line[idx] );
            src = tv->left < len ? tv->line[idx] + tv->left : "";
        }
        for ( used = 0; src[used] && used < iw; used++ ) {
            out[used] = src[used];
        }
        while ( used < iw ) {
            out[used++] = ' ';
        }
        out[iw] = 0;
        fg = FG_BLACK;
        bg = BG_WHITE;
        if ( idx == tv->hit && idx < tv->lines ) {
            bg = BG_CYAN;
        }
        df_text( row0 + 2 + at, col0 + 1, out, fg, bg );
    }

    last = tv->top + vis;
    if ( last > tv->lines ) {
        last = tv->lines;
    }
    sprintf( out, " Lines %d-%d of %d   F=Find  F3=Again%s%s",
             tv->lines ? tv->top + 1 : 0, last, tv->lines,
             tv->truncated ? "   (TRUNCATED - too big to show it all)" : "",
             tv->not_found ? "   NOT FOUND" : (tv->left ? "   >>" : "") );
    for ( used = (int)strlen( out ); used < iw; used++ ) {
        out[used] = ' ';
    }
    out[iw] = 0;
    df_text( row0 + 2 + vis, col0 + 1, out, FG_YELLOW, BG_WHITE );
    button_draw( &tv->close );
}

static const char *find_nocase( const char *hay, const char *needle )
{
    int len = (int)strlen( needle ), at, k;

    if ( len == 0 ) {
        return hay;
    }
    for ( at = 0; hay[at]; at++ ) {
        for ( k = 0; k < len; k++ ) {
            if ( !hay[at + k] ) {
                return NULL;
            }
            if ( toupper( (unsigned char)hay[at + k] ) != toupper( (unsigned char)needle[k] ) ) {
                break;
            }
        }
        if ( k == len ) {
            return hay + at;
        }
    }
    return NULL;
}

static int tv_find_from( VIEWER *tv, int start )
{
    int at;

    if ( !tv->find[0] || tv->lines < 1 ) {
        return 0;
    }
    if ( start < 0 ) {
        start = 0;
    }
    for ( at = start; at < tv->lines; at++ ) {
        if ( find_nocase( tv->line[at], tv->find ) ) {
            tv->hit = at;
            tv->top = at - tv_vis_rows( tv ) / 3;
            tv_clamp( tv );
            return 1;
        }
    }
    return 0;
}

static void tv_show( VIEWER *tv )
{
    int rows = df_rows(), cols = df_cols(), vis, before, before_left, oc;
    char find[TF_TEXT_MAX];
    EVENT ev;

    popup_init( &tv->box, FG_BLACK, BG_WHITE, tv->title );
    tv->box.border = BORDER_NONE;
    tv->box.shadow = 0;
    popup_place( &tv->box, 0, 0, rows - 1, cols - 1 );
    popup_draw( &tv->box );
    oc = (cols - 9) / 2;
    button_init( &tv->close, FG_WHITE, BG_CYAN, "Close" );
    button_row( &tv->close, rows - 1, oc < 0 ? 0 : oc );
    tv_clamp( tv );
    tv_render( tv );
    vis = tv_vis_rows( tv );

    for ( ;; ) {
        ev_wait( &ev );
        if ( ev.kind == EV_MOUSE ) {
            if ( (ev.press & LEFT_BUTTON) && button_hit( &tv->close, ev.x, ev.y ) ) {
                break;
            }
            continue;
        }
        if ( ev.key == KEY_ESC || ev.key == KEY_ENTER ) {
            break;
        }
        if ( ev.key == 'f' || ev.key == 'F' ) {
            strcpy( find, tv->find );
            if ( input_box( FG_BLUE, BG_WHITE, "Find", "Text to look for:", find,
                            TV_FIND_MAX - 1, 0 ) == IB_OK ) {
                strncpy( tv->find, find, sizeof( tv->find ) - 1 );
                tv->find[sizeof( tv->find ) - 1] = 0;
                tv->hit = -1;
                tv->not_found = tv_find_from( tv, 0 ) ? 0 : 1;
            }
            tv_render( tv );
            continue;
        }
        before = tv->top;
        before_left = tv->left;
        switch ( ev.key ) {
        case KEY_UP:    tv->top--;              break;
        case KEY_DOWN:  tv->top++;              break;
        case KEY_PGUP:  tv->top -= vis;         break;
        case KEY_PGDN:  tv->top += vis;         break;
        case KEY_HOME:  tv->top = 0; tv->left = 0; break;
        case KEY_END:   tv->top = tv->lines;    break;
        case KEY_LEFT:  tv->left -= 8;          break;
        case KEY_RIGHT: tv->left += 8;          break;
        case KEY_F3:
            if ( tv->find[0] ) {
                tv->not_found = (tv_find_from( tv, tv->hit + 1 ) || tv_find_from( tv, 0 )) ? 0 : 1;
            }
            tv_render( tv );
            continue;
        default:
            continue;
        }
        tv_clamp( tv );
        if ( tv->top != before || tv->left != before_left ) {
            tv_render( tv );
        }
    }
    popup_restore( &tv->box );
    popup_free( &tv->box );
}

static void tv_init( VIEWER *tv, const char *title )
{
    memset( tv, 0, sizeof( *tv ) );
    tv->hit = -1;
    strncpy( tv->title, title ? title : "", sizeof( tv->title ) - 1 );
}

static void tv_free( VIEWER *tv )
{
    free( tv->text );
    free( tv->line );
}

int view_file( const char *path, const char *title )
{
    VIEWER tv;
    FILE *fp;
    char *raw;
    long got;
    int lines;

    tv_init( &tv, title );
    fp = fopen( path, "rb" );
    if ( fp == NULL ) {
        return -1;
    }
    raw = (char *)malloc( (size_t)TV_MAX_BYTES + 1 );
    if ( raw == NULL ) {
        fclose( fp );
        return -1;
    }
    got = (long)fread( raw, 1, (size_t)TV_MAX_BYTES, fp );
    raw[got] = 0;
    lines = tv_index( &tv, raw, got, fgetc( fp ) != EOF );
    fclose( fp );
    free( raw );
    if ( lines >= 0 ) {
        tv_show( &tv );
    }
    tv_free( &tv );
    return lines;
}

int view_text( const char *text, const char *title )
{
    VIEWER tv;
    long len;
    int lines;

    if ( text == NULL ) {
        return -1;
    }
    tv_init( &tv, title );
    len = (long)strlen( text );
    lines = tv_index( &tv, text, len > TV_MAX_BYTES ? TV_MAX_BYTES : len, len > TV_MAX_BYTES );
    if ( lines >= 0 ) {
        tv_show( &tv );
    }
    tv_free( &tv );
    return lines;
}
