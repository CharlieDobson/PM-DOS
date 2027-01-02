/*
 * SCR.C - the screen in memory, the keyboard and the mouse of a full-
 * screen program (SCR.H): EDIT's, as HELP, PMD, DOSSHELL, DEFRAG,
 * SCANDISK and QBASIC's editor each had a copy of it.  Compiled
 * twice: scr.obj, whose cells are 16 bits, and scrg.obj (-dSCR_GFX),
 * whose cells are 32 bits and may be painted on a graphics screen by
 * the program's GFX.C.
 *
 * EVERYTHING IS DRAWN INTO MEMORY FIRST.  The whole screen is painted
 * into "want" on every turn of a program's loop, and scr_flush() sends
 * only the cells that differ from "shown", what the screen was last
 * given: on a text screen the runs of changed cells go to the kernel
 * (21h/F0h AL=4), on a graphics screen each changed cell goes to
 * gfx_cell().  Nothing ever has to remember what was under a dialog.
 *
 * THE KEYBOARD knows one thing the kernel's key calls do not say: that
 * Alt was pressed and let go with no key in between, which is how a
 * menu bar is reached.  21h/F0h AL=8 comes back when a key arrives OR
 * the shift keys change, and the change is watched here.
 *
 * THE MOUSE arrives the same way, as K_MOUSE with "mouse" saying what
 * the left button did and on which cell - see mouse_poll.
 *
 * TEST MODE is described in SCR.H.
 */
#include "rt.h"
#include "d32core.h"
#include "d32con.h"
#include "d32file.h"
#include "d32mouse.h"
#include "scr.h"

#define LOG_MAX         260     /* a path, with its NUL */

int scr_rows = 25, scr_cols = 80;
#ifdef SCR_GFX
int gfx_on;
#endif

static const SCRSTYLE plain_style = { 0 };     /* nothing differs */
static const SCRSTYLE *style = &plain_style;

static CELL *want;              /* the screen as it should be */
static CELL *shown;             /* the screen as it was last given */
static int   cell_rows, stride; /* what the cells were made for */
static int   cur_row, cur_col, cur_kind = CUR_LINE;
static int   cur_park;          /* hidden, and moved all the same */
static int   shown_row = -1, shown_col = -1, shown_kind = -1;
static int   typing_over;       /* scr_overtype: a line shown as a block */

/* test mode */
static int         testing;
static int         test_shift;
static const char *hold_name;   /* stay on the last screen when it is set */
static uint32_t    dump_handle;
static int         dump_open;
static char        log_path[LOG_MAX];
#ifdef SCR_GFX
static unsigned int shots;
#endif

void scr_style( const SCRSTYLE *with )
{
    style = with != NULL ? with : &plain_style;
}

/* ------------------------------------------------------------------ */
/* the cells                                                           */
/* ------------------------------------------------------------------ */

void scr_cells( int rows, int cols )
{
    unsigned int size;

    if ( rows < 1 ) {
        rows = 1;
    }
    if ( cols < 1 ) {
        cols = 1;
    }
    if ( cols > SCR_MAX_COLS ) {
        cols = SCR_MAX_COLS;
    }
    scr_cells_free();
    size = (unsigned int)rows * (unsigned int)cols * sizeof( CELL );
    want = (CELL *)xalloc( size );
    shown = (CELL *)xalloc( size );
    cell_rows = rows;
    stride = cols;
    scr_clear();
    scr_repaint();
}

/* the screen may be taken again: another program is run from the middle */
void scr_cells_free( void )
{
    xfree( want );
    xfree( shown );
    want = shown = NULL;
    cell_rows = stride = 0;
    shown_row = shown_col = shown_kind = -1;
}

int scr_cells_resize( int rows, int cols )
{
    unsigned int size;
    CELL *new_want, *new_shown;

    if ( rows < 1 ) {
        rows = 1;
    }
    if ( cols < 1 ) {
        cols = 1;
    }
    if ( cols > SCR_MAX_COLS ) {
        cols = SCR_MAX_COLS;
    }
    size = (unsigned int)rows * (unsigned int)cols * sizeof( CELL );
    new_want = (CELL *)try_alloc( size );
    new_shown = (CELL *)try_alloc( size );
    if ( new_want == NULL || new_shown == NULL ) {
        xfree( new_want );
        xfree( new_shown );
        return 0;
    }
    xfree( want );
    xfree( shown );
    want = new_want;
    shown = new_shown;
    cell_rows = rows;
    stride = cols;
    scr_clear();
    scr_repaint();
    return 1;
}

void scr_clear( void )
{
    if ( want != NULL ) {
        mem_set( want, 0, (unsigned int)cell_rows * (unsigned int)stride * sizeof( CELL ) );
    }
}

void scr_repaint( void )
{
    if ( shown != NULL ) {
        mem_set( shown, 0xFF, (unsigned int)cell_rows * (unsigned int)stride * sizeof( CELL ) );
    }
    shown_row = shown_col = shown_kind = -1;
}

/* the rows and columns there are cells for and the screen shows */
static int rows_now( void )
{
    return scr_rows < cell_rows ? scr_rows : cell_rows;
}

static int cols_now( void )
{
    return scr_cols < stride ? scr_cols : stride;
}

static CELL *cell_at( int row, int col )
{
    if ( row < 0 || row >= rows_now() || col < 0 || col >= cols_now() ) {
        return NULL;
    }
    return want + (unsigned int)row * (unsigned int)stride + (unsigned int)col;
}

/* "len" cells of "row" from "col", cut to the ones that are on the
   screen - the cells cell_at() would give one at a time: the first of
   them, *len cut to how many, and *skip how many were cut from the
   front; NULL when none are */
static CELL *run_at( int row, int col, int *len, int *skip )
{
    int cols = cols_now();

    *skip = 0;
    if ( row < 0 || row >= rows_now() || *len <= 0 || col >= cols ) {
        return NULL;
    }
    if ( col < 0 ) {
        if ( *len <= -col ) {
            return NULL;
        }
        *skip = -col;
        *len += col;
        col = 0;
    }
    if ( *len > cols - col ) {
        *len = cols - col;
    }
    return want + (unsigned int)row * (unsigned int)stride + (unsigned int)col;
}

/* ------------------------------------------------------------------ */
/* drawing                                                             */
/* ------------------------------------------------------------------ */

void scr_ch( int row, int col, int ch, uint8_t attr )
{
    CELL *cell = cell_at( row, col );

    if ( cell != NULL ) {
        *cell = (CELL)(((CELL)attr << 8) | (CELL)(ch & 0xFF));
    }
}

CELL scr_at( int row, int col )
{
    CELL *cell = cell_at( row, col );

    return cell != NULL ? *cell : 0;
}

void scr_putn( int row, int col, const char *text, int len, uint8_t attr )
{
    CELL high = (CELL)attr << 8, *cell;
    int skip;

    cell = run_at( row, col, &len, &skip );
    if ( cell == NULL ) {
        return;
    }
    for ( text += skip; len > 0; len-- ) {
        *cell++ = (CELL)(high | (uint8_t)*text++);
    }
}

/* a row of text in colors that change along it - a line of a file with
   a selection in it, a help line with its links - in one call, where a
   call a character was the cost of drawing it */
void scr_putattr( int row, int col, const char *text, const uint8_t *attrs, int len )
{
    CELL *cell;
    int skip;

    cell = run_at( row, col, &len, &skip );
    if ( cell == NULL ) {
        return;
    }
    for ( text += skip, attrs += skip; len > 0; len-- ) {
        *cell++ = (CELL)(((CELL)*attrs++ << 8) | (uint8_t)*text++);
    }
}

void scr_put( int row, int col, const char *text, uint8_t attr )
{
    scr_putn( row, col, text, (int)str_len( text ), attr );
}

void scr_putw( int row, int col, const char *text, int width, uint8_t attr )
{
    int len = (int)str_len( text );

    if ( len > width ) {
        len = width;
    }
    scr_putn( row, col, text, len, attr );
    scr_fill( row, col + len, width - len, ' ', attr );
}

void scr_hot( int row, int col, const char *text, uint8_t attr, uint8_t hot_attr )
{
    int hot = 0;

    for ( ; *text; text++ ) {
        if ( *text == '&' && !hot ) {
            hot = 1;
            continue;
        }
        if ( hot == 1 ) {
            scr_ch( row, col, (uint8_t)*text, hot_attr );
#ifdef SCR_GFX
            if ( hot_attr != attr || (style->options & SCR_UNDER_ALWAYS) ) {
                scr_flag( row, col, 1, style->under );
            }
#endif
            hot = 2;
        } else {
            scr_ch( row, col, (uint8_t)*text, attr );
        }
        col++;
    }
}

int scr_hotlen( const char *text )
{
    int len = 0;

    for ( ; *text; text++ ) {
        if ( *text != '&' ) {
            len++;
        }
    }
    return len;
}

int scr_hotkey( const char *text )
{
    const char *amp = str_chr( text, '&' );

    return amp && amp[1] ? ch_upper( amp[1] ) : 0;
}

void scr_fill( int row, int col, int len, int ch, uint8_t attr )
{
    CELL value = (CELL)(((CELL)attr << 8) | (CELL)(ch & 0xFF)), *cell;
    int skip;

    cell = run_at( row, col, &len, &skip );
    if ( cell == NULL ) {
        return;
    }
    for ( ; len > 0; len-- ) {
        *cell++ = value;
    }
}

/* other colors for what is there, whatever else the cells carry */
void scr_recolor( int row, int col, int len, uint8_t attr )
{
    CELL *cell;
    int skip;

    cell = run_at( row, col, &len, &skip );
    if ( cell == NULL ) {
        return;
    }
    for ( ; len > 0; len--, cell++ ) {
        *cell = (CELL)((*cell & ~(CELL)0xFF00) | ((CELL)attr << 8));
    }
}

/* other colors, and the cells are their characters and nothing else: a
   graphics cell loses its edges and its underline, and a picture is a
   blank */
void scr_plain( int row, int col, int len, uint8_t attr )
{
    CELL *cell, ch;
    int skip;

    cell = run_at( row, col, &len, &skip );
    if ( cell == NULL ) {
        return;
    }
    for ( ; len > 0; len--, cell++ ) {
        ch = *cell & 0xFF;
#ifdef SCR_GFX
        if ( *cell & style->pictures ) {
            ch = ' ';
        }
#endif
        *cell = (CELL)(ch | ((CELL)attr << 8));
    }
}

static void box_lines( int top, int left, int bottom, int right, uint8_t attr, const uint8_t *use )
{
    int row;

    scr_ch( top, left, use[0], attr );
    scr_fill( top, left + 1, right - left - 1, use[1], attr );
    scr_ch( top, right, use[2], attr );
    for ( row = top + 1; row < bottom; row++ ) {
        scr_ch( row, left, use[3], attr );
        scr_fill( row, left + 1, right - left - 1, ' ', attr );
        scr_ch( row, right, use[3], attr );
    }
    scr_ch( bottom, left, use[4], attr );
    scr_fill( bottom, left + 1, right - left - 1, use[1], attr );
    scr_ch( bottom, right, use[5], attr );
}

void scr_box( int top, int left, int bottom, int right, uint8_t attr )
{
    static const uint8_t single[6] = { 0xDA, 0xC4, 0xBF, 0xB3, 0xC0, 0xD9 };

    box_lines( top, left, bottom, right, attr, single );
}

void scr_box2( int top, int left, int bottom, int right, uint8_t attr )
{
    static const uint8_t twice[6] = { 0xC9, 0xCD, 0xBB, 0xBA, 0xC8, 0xBC };

    box_lines( top, left, bottom, right, attr, twice );
}

/* What is under the shadow keeps its characters and takes the shadow's
   colors - and loses a graphics cell's lines and pictures, which have
   colors of their own. */
void scr_shadow( int top, int left, int bottom, int right, uint8_t attr )
{
    int row;

    for ( row = top + 1; row <= bottom + 1; row++ ) {
        scr_plain( row, right + 1, 2, attr );
    }
    scr_plain( bottom + 1, left + 2, right - left + 1, attr );
}

void scr_cursor( int row, int col, int kind )
{
    cur_row = row;
    cur_col = col;
    cur_kind = kind;
    cur_park = 0;
}

void scr_cursor_park( int row, int col )
{
    scr_cursor( row, col, CUR_HIDE );
    cur_park = 1;
}

void scr_overtype( int on )
{
    typing_over = on != 0;
}

int scr_overtyping( void )
{
    return typing_over;
}

/* the cursor's shape as it is shown: a line is a block while typing over */
static int kind_shown( void )
{
    return cur_kind == CUR_LINE && typing_over ? CUR_BLOCK : cur_kind;
}

#ifdef SCR_GFX
void scr_flag( int row, int col, int len, uint32_t flags )
{
    CELL *cell;
    int skip;

    if ( !gfx_on ) {
        return;
    }
    cell = run_at( row, col, &len, &skip );
    if ( cell == NULL ) {
        return;
    }
    for ( ; len > 0; len-- ) {
        *cell++ |= flags;
    }
}

void scr_cell( int row, int col, CELL value )
{
    CELL *cell = cell_at( row, col );

    if ( cell != NULL ) {
        *cell = value;
    }
}

/* "len" whole cells in a row, as scr_cell() would put each of them */
void scr_cell_run( int row, int col, const CELL *cells, int len )
{
    CELL *cell;
    int skip;

    cell = run_at( row, col, &len, &skip );
    if ( cell != NULL ) {
        mem_cpy( cell, cells + skip, (unsigned int)len * sizeof( CELL ) );
    }
}

/* a picture in a cell, and what the picture needs told */
void scr_pic( int row, int col, int pic, int data, uint8_t attr )
{
    if ( gfx_on ) {
        scr_cell( row, col, ((CELL)pic << SCR_PIC_SHIFT) | ((CELL)attr << 8) | (CELL)(data & 0xFF) );
    }
}
#endif

/* ------------------------------------------------------------------ */
/* the screen given what changed                                       */
/* ------------------------------------------------------------------ */

static void flush_text( void )
{
#ifdef SCR_GFX
    static uint16_t run[SCR_MAX_COLS];
    int col;
#endif
    int row, first, last, rows = rows_now(), cols = cols_now();
    CELL *wrow, *srow;

    for ( row = 0; row < rows; row++ ) {
        wrow = want + (unsigned int)row * (unsigned int)stride;
        srow = shown + (unsigned int)row * (unsigned int)stride;
        for ( first = 0; first < cols && wrow[first] == srow[first]; first++ ) {
        }
        if ( first == cols ) {
            continue;
        }
        for ( last = cols - 1; wrow[last] == srow[last]; last-- ) {
        }
#ifdef SCR_GFX
        for ( col = first; col <= last; col++ ) {
            run[col - first] = (uint16_t)wrow[col];
            srow[col] = wrow[col];
        }
        sys_put_cells( (unsigned int)row * scr_cols + first, run, (unsigned int)(last - first + 1) );
#else
        sys_put_cells( (unsigned int)row * scr_cols + first, wrow + first, (unsigned int)(last - first + 1) );
        mem_cpy( srow + first, wrow + first, (unsigned int)(last - first + 1) * sizeof( CELL ) );
#endif
    }
    if ( kind_shown() != shown_kind ) {
        shown_kind = kind_shown();
        sys_cursor_shape( shown_kind );
    }
    if ( (cur_kind != CUR_HIDE || cur_park || (style->options & SCR_HIDE_MOVES))
         && (cur_row != shown_row || cur_col != shown_col) ) {
        sys_cursor( cur_row, cur_col );
        shown_row = cur_row;
        shown_col = cur_col;
    }
}

void scr_flush( void )
{
#ifdef SCR_GFX
    int row, col, rows, cols;
    CELL *wrow, *srow, *under;

    if ( gfx_on ) {
        rows = rows_now();
        cols = cols_now();
        for ( row = 0; row < rows; row++ ) {
            wrow = want + (unsigned int)row * (unsigned int)stride;
            srow = shown + (unsigned int)row * (unsigned int)stride;
            for ( col = 0; col < cols; col++ ) {
                if ( wrow[col] != srow[col] ) {
                    gfx_cell( row, col, wrow[col] );
                    srow[col] = wrow[col];
                }
            }
        }
        if ( style->caret != NULL ) {
            under = cell_at( cur_row, cur_col );
            style->caret( cur_row, cur_col, kind_shown(), under != NULL ? (int)((*under >> 8) & 0x0F) : 0 );
        }
        gfx_flush();
        return;
    }
#endif
    flush_text();
}

/* ------------------------------------------------------------------ */
/* the test log                                                        */
/* ------------------------------------------------------------------ */

static void log_write( const char *text, unsigned int len )
{
    unsigned int done;

    sys_write( dump_handle, text, len, &done );
}

void key_log( const char *text, unsigned int len )
{
    if ( dump_open ) {
        log_write( text, len );
    }
}

/* "val" in decimal at the end of "line" */
static void cat_dec( char *line, unsigned int size, unsigned int val )
{
    char digits[12];
    int pos = (int)sizeof( digits ) - 1;

    digits[pos] = 0;
    do {
        digits[--pos] = (char)('0' + val % 10);
        val /= 10;
    } while ( val != 0 && pos > 0 );
    str_catn( line, digits + pos, size );
}

static char dump_char( CELL cell )
{
    int ch = (int)(cell & 0xFF);

#ifdef SCR_GFX
    if ( style->dump_char != NULL ) {
        return style->dump_char( cell );
    }
    if ( cell & style->pictures ) {
        return '*';
    }
#endif
    return (char)(ch < ' ' ? '.' : ch);
}

/* the screen as text into the log, and where the cursor is */
void scr_dump( void )
{
    char line[SCR_MAX_COLS + 8];
    int row, col, rows, cols;

    if ( !dump_open ) {
        return;
    }
    rows = rows_now();
    cols = cols_now();
    for ( row = 0; row < rows; row++ ) {
        for ( col = 0; col < cols; col++ ) {
            line[col] = dump_char( want[(unsigned int)row * (unsigned int)stride + (unsigned int)col] );
        }
        while ( col > 0 && line[col - 1] == ' ' ) {
            col--;
        }
        line[col++] = '\r';
        line[col++] = '\n';
        log_write( line, (unsigned int)col );
    }
    line[0] = 0;
    if ( style->dump_lead != NULL ) {
        style->dump_lead( line, sizeof( line ) );
    }
    str_catn( line, "[cursor ", sizeof( line ) );
    cat_dec( line, sizeof( line ), (unsigned int)cur_row );
    str_catn( line, ",", sizeof( line ) );
    cat_dec( line, sizeof( line ), (unsigned int)cur_col );
    str_catn( line, kind_shown() == CUR_BLOCK ? " block]" : cur_kind == CUR_HIDE ?
              " hidden]" : " line]", sizeof( line ) );
    if ( style->dump_tail != NULL ) {
        style->dump_tail( line, sizeof( line ) );
    }
    str_catn( line, "\r\n", sizeof( line ) );
    log_write( line, str_len( line ) );
}

/* what EDIT, HELP and PMD add after the cursor: the largest block of
   memory there is */
void scr_dump_memory( char *line, unsigned int size )
{
    str_catn( line, " [memory ", size );
    cat_dec( line, size, sys_mem_largest() / 1024 );
    str_catn( line, "K]", size );
}

#ifdef SCR_GFX
/* where the name starts in a path */
static char *name_of( char *path )
{
    char *name = path;

    for ( ; *path; path++ ) {
        if ( *path == '\\' || *path == '/' || *path == ':' ) {
            name = path + 1;
        }
    }
    return name;
}

/* A graphics screen as a .BMP file beside the log, and a line in the
   log saying so.  The picture is named after the log, with two digits
   in place of its extension - DF.TXT's first is DF01.BMP - and the line
   gives its path; SCR_SHOT_STEM: from the log's first six letters, so
   that the name stays 8.3, and the line gives the name. */
void scr_shot( void )
{
    char path[LOG_MAX + 8], line[LOG_MAX + 40], digits[3], *name, *dot;
    int len, ok;

    if ( !dump_open || !gfx_on ) {
        return;
    }
    shots++;
    if ( style->options & SCR_SHOT_STEM ) {
        str_cpyn( path, log_path, LOG_MAX - 8 );
        name = name_of( path );
        dot = str_rchr( name, '.' );
        if ( dot != NULL && dot[1] != 0 ) {
            *dot = 0;
        }
        if ( str_len( name ) > 6 ) {
            name[6] = 0;
        }
    } else {
        str_cpy( path, log_path );
        len = (int)str_len( path );
        while ( len > 0 && path[len - 1] != '.' && path[len - 1] != '\\' ) {
            len--;
        }
        if ( len > 0 && path[len - 1] == '.' ) {
            path[len - 1] = 0;
        }
    }
    digits[0] = (char)('0' + shots / 10 % 10);
    digits[1] = (char)('0' + shots % 10);
    digits[2] = 0;
    str_catn( path, digits, sizeof( path ) );
    str_catn( path, ".BMP", sizeof( path ) );
    ok = gfx_snapshot( path );
    if ( style->options & SCR_SHOT_STEM ) {
        str_cpy( line, ok ? "[picture " : "[no picture " );
        str_catn( line, name_of( path ), sizeof( line ) );
    } else {
        str_cpy( line, "[picture " );
        str_catn( line, path, sizeof( line ) );
        if ( !ok ) {
            str_catn( line, " NOT WRITTEN", sizeof( line ) );
        }
    }
    str_catn( line, "]\r\n", sizeof( line ) );
    log_write( line, str_len( line ) );
}
#endif

/* ------------------------------------------------------------------ */
/* the mouse                                                           */
/*                                                                     */
/* The driver keeps the buttons and the position; this turns what it   */
/* says into events on screen cells - the left button pressed, let go, */
/* dragged across a cell, pressed twice - and queues them behind the   */
/* keys.  21h/F0h AL=8 is asked to wake for the mouse too, and every   */
/* wake is a look at INT 33h: 05h and 06h for the presses and releases */
/* since the last look, which a fast click would otherwise lose        */
/* between two looks, and 03h for where the pointer is now.  On a      */
/* graphics screen the same look moves the pointer GFX.C draws.        */
/* ------------------------------------------------------------------ */

#define MQ_SIZE         16
#define DOUBLE_TIME     40      /* hundredths: a second press in this */

MEVENT mouse;

static int      mouse_on, mouse_hidden;
static int      mouse_xmax = 639, mouse_ymax = 199;
static MEVENT   mqueue[MQ_SIZE];
static int      mq_head, mq_tail;
static int      m_row = -1, m_col = -1, m_down;
static int      last_row = -1, last_col = -1;   /* the last press */
static uint32_t last_time;
static int      click_here;     /* test mode: the input just before was
                                   a release, and where it was */

static void to_cell( int x, int y, int *row, int *col )
{
#ifdef SCR_GFX
    if ( gfx_on ) {
        *col = x / 8;
        *row = y / gfx_cell_h;
    } else
#endif
    {
        *col = (int)((long)x * scr_cols / (mouse_xmax + 1));
        *row = (int)((long)y * scr_rows / (mouse_ymax + 1));
    }
    if ( *col >= scr_cols ) {
        *col = scr_cols - 1;
    }
    if ( *row >= scr_rows ) {
        *row = scr_rows - 1;
    }
}

static void queue_event( int kind, int row, int col, int wheel )
{
    int next = (mq_tail + 1) % MQ_SIZE;
    uint32_t now;

    if ( kind == ME_DOWN ) {
        /* a second press on the same cell, soon enough, is a double one;
           in test mode "soon" is "with nothing typed in between" */
        now = testing ? 0 : sys_hundredths();
        if ( row == last_row && col == last_col
             && (testing ? click_here : now - last_time < DOUBLE_TIME) ) {
            kind = ME_DOUBLE;
            last_row = -1;              /* and a third press starts again */
        } else {
            last_row = row;
            last_col = col;
        }
        last_time = now;
    }
    if ( next == mq_head ) {
        return;                         /* full: a slow program loses a drag */
    }
    mqueue[mq_tail].kind = kind;
    mqueue[mq_tail].row = row;
    mqueue[mq_tail].col = col;
    mqueue[mq_tail].shift = key_shift();
    mqueue[mq_tail].wheel = wheel;
    mq_tail = next;
}

/* the wheel: notches turned while the last ones still wait go with
   those, so a wheel spun fast fills no queue; and one event is never
   more than WHEEL_MOST notches, whatever a slow program let pile up */
static void queue_wheel( int row, int col, int turned )
{
    int last = (mq_tail + MQ_SIZE - 1) % MQ_SIZE, merge;

    merge = mq_head != mq_tail && mqueue[last].kind == ME_WHEEL;
    if ( merge ) {
        turned += mqueue[last].wheel;
    }
    if ( turned > WHEEL_MOST ) {
        turned = WHEEL_MOST;
    }
    if ( turned < -WHEEL_MOST ) {
        turned = -WHEEL_MOST;
    }
    if ( merge ) {
        mqueue[last].wheel = turned;
        mqueue[last].row = row;
        mqueue[last].col = col;
        return;
    }
    queue_event( ME_WHEEL, row, col, turned );
}

/* what the driver has to say since the last look */
static void mouse_poll( void )
{
    int x, y, buttons, row, col, presses, releases, px, py, rx, ry;
    int prow, pcol, rrow, rcol, turned;

    if ( !mouse_on ) {
        return;
    }
    presses = sys_mouse_count( 0, 0, &px, &py );
    releases = sys_mouse_count( 1, 0, &rx, &ry );
    sys_mouse_state( &x, &y, &buttons );
#ifdef SCR_GFX
    if ( gfx_on ) {
        gfx_pointer( x, y, 1 );
        gfx_flush();
    }
#endif
    to_cell( x, y, &row, &col );
    to_cell( px, py, &prow, &pcol );
    to_cell( rx, ry, &rrow, &rcol );
    /* the order they happened in: a button down now was pressed last */
    if ( buttons & 1 ) {
        if ( releases && m_down ) {
            queue_event( ME_UP, rrow, rcol, 0 );
        }
        if ( presses ) {
            queue_event( ME_DOWN, prow, pcol, 0 );
        }
    } else {
        if ( presses ) {
            queue_event( ME_DOWN, prow, pcol, 0 );
        }
        if ( releases && (m_down || presses) ) {
            queue_event( ME_UP, rrow, rcol, 0 );
        }
    }
    m_down = buttons & 1;
    if ( m_down && (row != m_row || col != m_col) && !presses ) {
        queue_event( ME_DRAG, row, col, 0 );
    }
    m_row = row;
    m_col = col;
    if ( style->options & SCR_WHEEL ) {
        turned = sys_mouse_wheel();
        if ( turned ) {
            queue_wheel( row, col, turned );
        }
    }
}

/* the wheel's notches from before now are nobody's: a program that ran
   in between, or the time the pointer was hidden.  The first time, this
   is also what asks the driver about the wheel. */
static void wheel_drop( void )
{
    int x, y, buttons;

    if ( style->options & SCR_WHEEL ) {
        sys_mouse_state( &x, &y, &buttons );
        sys_mouse_wheel();
    }
}

/* After the screen has its size, and again after every mode set or
   program run: the driver works the screen out again on a reset.  A
   text screen's pointer is the driver's own; a graphics screen's is
   GFX.C's, so the driver's stays hidden and is only asked where it is -
   in pixels, once it has been told how many there are. */
void mouse_init( void )
{
    int x, y;

    mq_head = mq_tail = 0;                  /* nothing from before */
    last_row = last_col = -1;
    if ( sys_mouse_reset() == 0 ) {
        return;
    }
    mouse_on = 1;
#ifdef SCR_GFX
    if ( gfx_on ) {
        mouse_xmax = 639;
        mouse_ymax = gfx_height - 1;
        sys_mouse_range( mouse_xmax, mouse_ymax );
        sys_mouse_move( 320, mouse_ymax / 2 );
    } else
#endif
    {
        sys_mouse_extent( &mouse_xmax, &mouse_ymax );
        if ( mouse_xmax < 1 || mouse_ymax < 1 ) {
            mouse_xmax = 639;
            mouse_ymax = 199;
        }
    }
    sys_mouse_state( &x, &y, &m_down );
    m_down &= 1;
    to_cell( x, y, &m_row, &m_col );
    sys_mouse_count( 0, 0, &x, &y );        /* nothing from before we started */
    sys_mouse_count( 1, 0, &x, &y );
    wheel_drop();
#ifdef SCR_GFX
    if ( gfx_on ) {
        sys_mouse_state( &x, &y, &m_down );
        m_down &= 1;
        gfx_pointer( x, y, 1 );
        return;
    }
#endif
    sys_mouse_show( 1 );
}

void mouse_done( void )
{
    if ( mouse_on ) {
#ifdef SCR_GFX
        if ( gfx_on ) {
            gfx_pointer( 0, 0, 0 );
        }
#endif
        sys_mouse_reset();                  /* which hides it */
        mouse_on = 0;
    }
}

void mouse_where( int *row, int *col )
{
    int x, y, buttons;

    if ( mouse_on && !testing ) {
        sys_mouse_state( &x, &y, &buttons );
        to_cell( x, y, row, col );
        return;
    }
    *row = m_row;
    *col = m_col;
}

/* the driver's pointer off while another program draws on the screen,
   and on again after: the driver is told the screen's size again, which
   the program may have changed, and what the buttons did meanwhile is
   dropped; and no waking for the mouse while it is off */
void mouse_hide( int hide )
{
    int x, y;

    if ( !mouse_on || hide == mouse_hidden ) {
        return;
    }
    mouse_hidden = hide;
    if ( !hide ) {
        wheel_drop();
    }
#ifdef SCR_GFX
    if ( gfx_on ) {
        return;
    }
#endif
    if ( hide ) {
        sys_mouse_show( 0 );
        return;
    }
    sys_mouse_extent( &mouse_xmax, &mouse_ymax );
    if ( mouse_xmax < 1 || mouse_ymax < 1 ) {
        mouse_xmax = 639;
        mouse_ymax = 199;
    }
    sys_mouse_count( 0, 0, &x, &y );
    sys_mouse_count( 1, 0, &x, &y );
    sys_mouse_show( 1 );
}

/* test mode: FEh, the buttons, a row and a column - the pointer is put
   on that cell (04h) and the buttons set there (21h/F0h AL=0Bh), and
   what that amounts to is read back through INT 33h like anything the
   mouse does */
static void test_mouse( int buttons, int row, int col )
{
    int was_up = !m_down, prow = m_row, pcol = m_col;

    if ( !mouse_on ) {
        return;
    }
#ifdef SCR_GFX
    if ( gfx_on ) {
        sys_mouse_move( col * 8 + 4, row * gfx_cell_h + gfx_cell_h / 2 );
    } else
#endif
    {
        sys_mouse_move( col * (mouse_xmax + 1) / scr_cols, row * (mouse_ymax + 1) / scr_rows );
    }
    sys_mouse_inject( buttons );
    mouse_poll();
    if ( was_up && (buttons & 1) == 0 ) {
        click_here = 0;
    }
    if ( !was_up && (buttons & 1) == 0 && prow == row && pcol == col ) {
        click_here = 1;                     /* a click: the next press here
                                               is a double one */
    }
}

/* test mode: FFh FBh and a signed byte - the wheel turned that many
   notches where the pointer stands (21h/F0h AL=0Bh, BH=4), read back
   through INT 33h as well.  Nothing, for a program that has not asked
   for the wheel (SCR_WHEEL). */
static void test_wheel( int notches )
{
    if ( !mouse_on || !(style->options & SCR_WHEEL) ) {
        return;
    }
    sys_mouse_turn( notches );
    mouse_poll();
}

/* a queued mouse event into "mouse": 1 if there was one */
static int mouse_next( void )
{
    if ( mq_head == mq_tail ) {
        return 0;
    }
    mouse = mqueue[mq_head];
    mq_head = (mq_head + 1) % MQ_SIZE;
    return 1;
}

/* ------------------------------------------------------------------ */
/* the keyboard                                                        */
/* ------------------------------------------------------------------ */

static int shift_seen;
static int alt_armed;

void key_init( const char *test_var, const char *hold_var )
{
    const char *log = sys_getenv( test_var );

    hold_name = hold_var;
    if ( log && *log && !sys_stdin_is_console() ) {
        testing = 1;
        str_cpyn( log_path, log, sizeof( log_path ) );
        if ( sys_create( log, &dump_handle ) == 0 ) {
            dump_open = 1;
        }
    }
    shift_seen = sys_shift() & SH_KEYS;
}

int key_testing( void )
{
    return testing;
}

const char *key_log_path( void )
{
    return dump_open ? log_path : NULL;
}

int key_shift( void )
{
    return testing ? test_shift : sys_shift();
}

int key_alt_held( void )
{
    return alt_armed;
}

static int is_move( int key )
{
    switch ( key ) {
    case K_HOME: case K_END: case K_UP: case K_DOWN: case K_LEFT: case K_RIGHT:
    case K_PGUP: case K_PGDN: case K_CHOME: case K_CEND:
        return 1;
    case K_CLEFT: case K_CRIGHT: case K_CPGUP: case K_CPGDN: case K_DEL: case K_INS:
        return !(style->options & SCR_PLAIN_MOVES);
    }
    return 0;
}

static int with_shift( int key, int shift )
{
    if ( shift & SH_SHIFT ) {
        if ( is_move( key ) ) {
            return key | K_SHIFT;
        }
        if ( key == K_TAB ) {
            return K_SHTAB;
        }
    }
    return key;
}

/* SCR_CTRL_LETTERS: Ctrl and a letter is a key of its own, and three of
   them are also Backspace, Tab and Enter: the scan code tells those from
   Ctrl+H, I and M */
static int translate( int raw, int shift )
{
    int ascii = raw & 0xFF;
    int scan = (raw >> 8) & 0xFF;

    /* SCR_ALT_PAD: Alt with the keypad's + and - is Alt+= and Alt+-, which
       the main keyboard gives as 83h and 82h */
    if ( (style->options & SCR_ALT_PAD) && (shift & SH_ALT) && (scan == 0x4E || scan == 0x4A) ) {
        return scan == 0x4E ? K_ALTPLUS : K_ALTMINUS;
    }
    /* E0h with a scan code is a grey key's mark.  With none it is a
       character: the Cyrillic er on code page 866, O acute on 850 and
       852, or Alt and 224 */
    if ( ascii == 0 || ( ascii == 0xE0 && scan != 0 ) ) {
        return with_shift( K_EXT( scan ), shift );
    }
    if ( (style->options & SCR_CTRL_LETTERS) && ascii >= 1 && ascii <= 26 && (shift & SH_CTRL)
         && scan != 0x0E && scan != 0x0F && scan != 0x1C ) {
        return K_CTRL( 'A' + ascii - 1 );
    }
    return with_shift( ascii, shift );
}

static int test_key( void )
{
    int byte, next, before, was;

    for ( ;; ) {
        byte = sys_stdin_byte();
        if ( byte < 0 ) {
            /* the hold variable: stay on whatever is showing, for a
               screenshot - the keyboard from here on, which nobody is
               typing at */
            if ( hold_name != NULL && sys_getenv( hold_name ) ) {
                testing = 0;
                return key_get();
            }
            return K_EOF;
        }
        if ( byte == 0xFE ) {                   /* the mouse: buttons, row, col */
            int buttons = sys_stdin_byte(), row = sys_stdin_byte(), col = sys_stdin_byte();
            if ( col < 0 ) {
                return K_EOF;
            }
            test_mouse( buttons, row, col );
            if ( mouse_next() ) {
                return K_MOUSE;
            }
            continue;
        }
        click_here = 0;
        if ( byte != 0xFF ) {
            alt_armed = 0;                      /* a key: Alt is not alone now */
        }
        if ( byte == 0 ) {
            next = sys_stdin_byte();
            return next < 0 ? K_EOF : with_shift( K_EXT( next ), test_shift );
        }
        if ( byte != 0xFF ) {
            if ( (style->options & SCR_CTRL_LETTERS) && byte <= 26
                 && byte != K_BS && byte != K_TAB && byte != K_ENTER ) {
                return K_CTRL( 'A' + byte - 1 );
            }
            return with_shift( byte, test_shift );
        }
        next = sys_stdin_byte();
        if ( next < 0 ) {
            return K_EOF;
        }
        if ( next == 0xFF ) {
            return K_DUMP;
        }
        if ( next == 0xFB ) {                   /* the wheel: notches, signed */
            next = sys_stdin_byte();
            if ( next < 0 ) {
                return K_EOF;
            }
            test_wheel( (int)(int8_t)next );
            if ( mouse_next() ) {
                return K_MOUSE;
            }
            continue;
        }
#ifdef SCR_GFX
        if ( next == 0xFE ) {
            return K_SHOT;
        }
#endif
        before = test_shift;
        test_shift = next & SH_KEYS;
        was = alt_armed;
        alt_armed = test_shift == SH_ALT && (before == SH_ALT ? was : 1);
        if ( before == SH_ALT && test_shift == 0 ) {
            alt_armed = 0;
            return K_ALTTAP;
        }
        if ( alt_armed != was && (style->options & SCR_ALT_TICK) ) {
            return K_TICK;
        }
    }
}

/* A key, the mouse, or - with a time limit, "hundredths" not negative -
   K_TICK when neither came.  A limit of nothing is one look; any other
   waits by looking and looking again, which is what holding a scroll
   arrow down costs. */
static int key_wait( int hundredths )
{
    int shift, raw, got, flags;
    uint32_t start = hundredths > 0 ? sys_hundredths() : 0;

    for ( ;; ) {
        if ( mouse_next() ) {
            alt_armed = 0;
            return K_MOUSE;
        }
        if ( testing ) {
            return test_key();
        }
        flags = mouse_on && !mouse_hidden ? KW_MOUSE : 0;
        if ( hundredths >= 0 ) {
            flags |= KW_NOWAIT;
        }
        got = sys_key_wait( shift_seen, &shift, flags );
        if ( got == 1 ) {
            raw = sys_key_read( &shift );
            shift_seen = shift & SH_KEYS;
            alt_armed = 0;
            return translate( raw, shift );
        }
        if ( got == 2 ) {
            mouse_poll();
            continue;
        }
        shift &= SH_KEYS;
        if ( (shift & SH_ALT) && !(shift_seen & SH_ALT) ) {
            alt_armed = shift == SH_ALT;
            if ( alt_armed && (style->options & SCR_ALT_TICK) ) {
                shift_seen = shift;
                return K_TICK;
            }
        } else if ( !(shift & SH_ALT) && (shift_seen & SH_ALT) && alt_armed ) {
            alt_armed = 0;
            shift_seen = shift;
            return K_ALTTAP;
        } else if ( shift & ~SH_ALT ) {
            if ( alt_armed && (style->options & SCR_ALT_TICK) ) {
                alt_armed = 0;
                shift_seen = shift;
                return K_TICK;
            }
            alt_armed = 0;
        }
        shift_seen = shift;
        if ( hundredths == 0 || (hundredths > 0 && sys_hundredths() - start >= (uint32_t)hundredths) ) {
            return K_TICK;
        }
    }
}

static unsigned int keys_asked;

unsigned int key_count( void )
{
    return keys_asked;
}

int key_get( void )
{
    keys_asked++;
    return key_wait( -1 );
}

/* in test mode there is no time: the key file says what happens next */
int key_get_timed( int hundredths )
{
    keys_asked++;
    return key_wait( testing ? -1 : hundredths );
}

int key_wait_for( int hundredths )
{
    return key_wait( hundredths );
}

int key_service( int key )
{
    switch ( key ) {
    case K_EOF:
        app_abandon();
        return 1;
    case K_DUMP:
        scr_dump();
        return 1;
#ifdef SCR_GFX
    case K_SHOT:
        scr_shot();
        return 1;
#endif
    }
    return 0;
}

int key_held( int hundredths, void (*frame)( void ) )
{
    int key;

    for ( ;; ) {
        frame();
        key = key_get_timed( hundredths );
        if ( !key_service( key ) ) {
            return key;
        }
    }
}

int scroll_key( int key, int *first, int max_first, int page )
{
    int at = *first;

    switch ( key ) {
    case K_UP:    at--;             break;
    case K_DOWN:  at++;             break;
    case K_PGUP:  at -= page;       break;
    case K_PGDN:  at += page;       break;
    case K_HOME:
    case K_CHOME: at = 0;           break;
    case K_END:
    case K_CEND:  at = max_first;   break;
    default:
        return 0;
    }
    *first = at > max_first ? max_first : at < 0 ? 0 : at;
    return 1;
}

int scroll_thumb( int first, int max_first, int track )
{
    return max_first ? (int)((long)first * (track - 1) / max_first) : 0;
}

int scroll_from_thumb( int at, int max_first, int track )
{
    if ( track < 2 || max_first < 1 ) {
        return -1;
    }
    if ( at < 0 ) {
        at = 0;
    }
    if ( at > track - 1 ) {
        at = track - 1;
    }
    return (int)((long)at * max_first / (track - 1));
}

void scr_vbar( int top, int col, int rows, int track_ch, int thumb, uint8_t attr, uint8_t box )
{
    int row;

    for ( row = 0; row < rows; row++ ) {
        scr_ch( top + row, col, track_ch, attr );
    }
    if ( rows >= 2 ) {
        scr_ch( top, col, 0x18, attr );
        scr_ch( top + rows - 1, col, 0x19, attr );
    }
    if ( rows >= 3 ) {
        scr_ch( top + 1 + thumb, col, ' ', box );
    }
}

int scr_word_at( const char *text, int origin, const char *word, int col )
{
    unsigned int len = str_len( word ), start;

    for ( start = 0; text[start]; start++ ) {
        if ( str_nicmp( text + start, word, len ) == 0 ) {
            return col >= origin + (int)start && col < origin + (int)(start + len);
        }
    }
    return 0;
}

/* Alt+letter and Alt+digit arrive as a zero and the key's scan code */
int key_alt_letter( int key )
{
    static const char row1[] = "QWERTYUIOP";    /* 10h..19h */
    static const char row2[] = "ASDFGHJKL";     /* 1Eh..26h */
    static const char row3[] = "ZXCVBNM";       /* 2Ch..32h */
    int scan;

    if ( (key & 0xFF00) != 0x100 ) {
        return 0;
    }
    scan = key & 0xFF;
    if ( scan >= 0x10 && scan <= 0x19 ) {
        return row1[scan - 0x10];
    }
    if ( scan >= 0x1E && scan <= 0x26 ) {
        return row2[scan - 0x1E];
    }
    if ( scan >= 0x2C && scan <= 0x32 ) {
        return row3[scan - 0x2C];
    }
    if ( scan >= 0x78 && scan <= 0x80 ) {
        return '1' + (scan - 0x78);
    }
    if ( scan == 0x81 ) {
        return '0';
    }
    return 0;
}
