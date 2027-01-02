/*
 * VIEW.C - a file's contents, as text or in hexadecimal.
 *
 * THE FILE STAYS ON THE DISK.  What is on the screen is read through a
 * small window of the file kept in memory, so a file of any size opens
 * at once and costs the same.  For the text view the file is read
 * through once first, to note where each line of the screen starts: a
 * line ends at a line feed or when the screen is full, and a tab goes
 * to the next eighth column.  The hexadecimal view needs no such list -
 * sixteen bytes a line, wherever they fall.  A file with more lines than
 * memory can list is not opened at all: a box says there is not enough
 * memory, and the file list comes back.
 *
 * F9 changes between the two views, as it opened the viewer.
 */
#include "shell.h"

#define CACHE_SIZE      (16u * 1024u)

static uint32_t     handle;
static uint32_t     size;
static uint8_t     *cache;
static uint32_t     cache_pos;
static unsigned int cache_len;
static uint32_t    *line_at;       /* where each line of the text view starts */
static unsigned int nlines, line_cap;
static int          hex;
static unsigned int top;           /* the first line showing */
static const char *shown_path;

static const char no_memory[] = "There is not enough memory to show the file.";

/* The window of the file round "pos" read into the cache, unless it is
   there already: 0, or the read's error.  The cache may then still end
   before "pos" - a file shorter now than its size said.  A read that
   fails leaves the cache empty, not holding part of what it held. */
static int cache_load( uint32_t pos )
{
    uint32_t start;
    unsigned int done;
    int rc;

    if ( pos >= cache_pos && pos < cache_pos + cache_len ) {
        return 0;
    }
    start = pos & ~(CACHE_SIZE / 2 - 1);
    rc = sys_seek( handle, start );
    if ( rc == 0 ) {
        rc = sys_read( handle, cache, CACHE_SIZE, &done );
    }
    cache_pos = start;
    cache_len = rc == 0 ? done : 0;
    return rc;
}

static int byte_at( uint32_t pos )
{
    if ( pos >= size || cache_load( pos ) != 0 || pos >= cache_pos + cache_len ) {
        return -1;
    }
    return cache[pos - cache_pos];
}

static int line_note( uint32_t pos )
{
    uint32_t *bigger;

    if ( nlines == line_cap ) {
        bigger = (uint32_t *)vec_grow( line_at, nlines, &line_cap, sizeof( uint32_t ), 4096 );
        if ( bigger == NULL ) {
            return 0;
        }
        line_at = bigger;
    }
    line_at[nlines++] = pos;
    return 1;
}

/* Where the lines start, for a screen "width" columns wide: 0, or why
   the list ends before the file does - -1 when there is no memory for
   more of it, or the read's error.  The file is gone through a cache's
   worth at a time, by a pointer: a call for every byte was the cost of
   opening a large file. */
static int index_lines( int width )
{
    uint32_t pos = 0, end;
    const uint8_t *at;
    int col = 0, ch, rc;

    nlines = 0;
    if ( !line_note( 0 ) ) {
        return -1;
    }
    while ( pos < size ) {
        rc = cache_load( pos );
        if ( rc != 0 ) {
            return rc;
        }
        end = cache_pos + cache_len < size ? cache_pos + cache_len : size;
        if ( pos >= end ) {
            break;                              /* shorter now: that is its end */
        }
        for ( at = cache + (pos - cache_pos); pos < end; pos++ ) {
            ch = *at++;
            if ( ch == '\n' ) {
                if ( pos + 1 < size && !line_note( pos + 1 ) ) {
                    return -1;
                }
                col = 0;
                continue;
            }
            if ( ch == '\r' ) {
                continue;
            }
            col = ch == '\t' ? (col + 8) & ~7 : col + 1;
            if ( col > width ) {                /* this one starts a new line */
                if ( !line_note( pos ) ) {
                    return -1;
                }
                col = ch == '\t' ? 8 : 1;
            }
        }
        if ( busy_due() ) {
            busy_show( "Reading the file...", shown_path );
        }
    }
    return 0;
}

static unsigned int total_lines( void )
{
    return hex ? (size + 15) / 16 : nlines;
}

static void draw_text_line( int row, unsigned int line, int width )
{
    uint32_t pos = line_at[line], end = line + 1 < nlines ? line_at[line + 1] : size;
    int col = 0, ch;

    /* A line feed ends the line: in a whole list it is the line's last
       byte anyway, and the last line of a list that stopped short would
       otherwise run the rest of the file together. */
    for ( ; pos < end && col < width; pos++ ) {
        ch = byte_at( pos );
        if ( ch < 0 || ch == '\n' ) {
            break;
        }
        if ( ch == '\r' ) {
            continue;
        }
        if ( ch == '\t' ) {
            col = (col + 8) & ~7;
            continue;
        }
        scr_ch( row, 1 + col, ch ? ch : ' ', pal.pane );
        col++;
    }
}

static void draw_hex_line( int row, unsigned int line )
{
    static const char digits[] = "0123456789ABCDEF";
    uint32_t pos = line * 16;
    int index, ch, col;
    char addr[9];

    for ( index = 0; index < 8; index++ ) {
        addr[index] = digits[(pos >> (28 - index * 4)) & 15];
    }
    addr[8] = 0;
    scr_put( row, 1, addr, pal.pane );
    for ( index = 0; index < 16; index++ ) {
        ch = byte_at( pos + index );
        if ( ch < 0 ) {
            break;
        }
        col = 11 + index * 3 + (index >= 8 ? 1 : 0);
        scr_ch( row, col, digits[ch >> 4], pal.pane );
        scr_ch( row, col + 1, digits[ch & 15], pal.pane );
        scr_ch( row, 62 + index, ch ? ch : '.', pal.pane );
    }
}

static void draw( void )
{
    int rows = scr_rows - 3, row, width = scr_cols - 2;
    char title[PATH_MAX + 32];
    unsigned int total = total_lines();

    str_cpy( title, "View File Contents - " );
    str_catn( title, shown_path, sizeof( title ) );
    scr_fill( 0, 0, scr_cols, ' ', pal.title );
    scr_putn( 0, 1, title, (int)str_len( title ) < scr_cols - 2 ? (int)str_len( title )
              : scr_cols - 2, pal.title );
    scr_flag( 0, 0, scr_cols, CF_GRAD );
    for ( row = 0; row < rows + 1; row++ ) {
        scr_fill( 1 + row, 0, scr_cols, ' ', pal.pane );
    }
    for ( row = 0; row < rows && top + row < total; row++ ) {
        if ( hex ) {
            draw_hex_line( 2 + row, top + (unsigned int)row );
        } else {
            draw_text_line( 2 + row, top + (unsigned int)row, width );
        }
    }
    if ( size == 0 ) {
        scr_put( 2, 1, "The file is empty.", pal.pane );
    }
    sbar_draw( 2, scr_rows - 2, scr_cols - 1, (int)top, rows, (int)total );
    scr_fill( scr_rows - 1, 0, scr_cols, ' ', pal.status );
    scr_put( scr_rows - 1, 1, hex
             ? "Arrows, PgUp, PgDn, Home, End=Scroll   F9=Text   Esc=Close"
             : "Arrows, PgUp, PgDn, Home, End=Scroll   F9=Hex   Esc=Close", pal.status );
}

static void scroll_to( long line )
{
    long last = (long)total_lines() - (scr_rows - 3);

    if ( line > last ) {
        line = last;
    }
    if ( line < 0 ) {
        line = 0;
    }
    top = (unsigned int)line;
}

/* the file closed and its line list let go of, as the viewer ends */
static void view_close( void )
{
    sys_close( handle );
    xfree( line_at );
    line_at = NULL;
    nlines = line_cap = 0;
}

void view_file( const char *path )
{
    int key, rc, rows, part;

    rc = sys_open_read( path, &handle );
    if ( rc == 0 ) {
        rc = sys_file_size( handle, &size );
    }
    if ( rc ) {
        msg_error( path, rc );
        return;
    }
    if ( cache == NULL ) {
        cache = (uint8_t *)try_alloc( CACHE_SIZE );
    }
    if ( cache == NULL ) {
        view_close();
        msg_box( no_memory, MB_OK );
        return;
    }
    shown_path = path;
    cache_len = 0;
    hex = 0;
    top = 0;
    busy_show( "Reading the file...", path );
    rc = index_lines( scr_cols - 2 );
    if ( rc == -1 ) {
        /* more lines than memory can list: the file is not shown */
        view_close();
        msg_box( no_memory, MB_OK );
        return;
    }
    if ( rc != 0 ) {
        msg_error( path, rc );
    }
    for ( ;; ) {
        rows = scr_rows - 3;
        scr_cursor( 0, 0, CUR_HIDE );
        draw();
        scr_flush();
        key = key_get();
        if ( key_service( key ) ) {
            continue;
        }
        if ( key == K_MOUSE ) {
            if ( mouse.kind == ME_WHEEL ) {     /* WHEEL_LINES lines a notch */
                scroll_to( (long)top + (long)mouse.wheel * WHEEL_LINES );
                continue;
            }
            if ( (mouse.kind == ME_DOWN || mouse.kind == ME_DOUBLE) && mouse.col == scr_cols - 1 ) {
                part = sbar_hit( 2, scr_rows - 2, 0, (int)top, rows, (int)total_lines(), mouse.row );
                scroll_to( part == SB_UP ? (long)top - 1 : part == SB_DOWN ? (long)top + 1
                           : part == SB_PGUP ? (long)top - (rows - 1)
                           : part == SB_PGDN ? (long)top + (rows - 1) : (long)top );
            }
            continue;
        }
        switch ( key & ~K_SHIFT ) {
        case K_ESC:
        case K_ENTER:
        case K_F3:
            view_close();
            return;
        case K_F9:
            /* the same place in the file, in the other view */
            if ( hex ) {
                uint32_t pos = top * 16;
                unsigned int line;
                for ( line = 0; line + 1 < nlines && line_at[line + 1] <= pos; line++ ) {
                }
                hex = 0;
                scroll_to( (long)line );
            } else {
                uint32_t pos = nlines ? line_at[top < nlines ? top : nlines - 1] : 0;
                hex = 1;
                scroll_to( (long)(pos / 16) );
            }
            break;
        case K_F1:      help_show( HELP_VIEWER );           break;
        case K_UP:      scroll_to( (long)top - 1 );         break;
        case K_DOWN:    scroll_to( (long)top + 1 );         break;
        case K_PGUP:    scroll_to( (long)top - (rows - 1) ); break;
        case K_PGDN:    scroll_to( (long)top + (rows - 1) ); break;
        case K_HOME:
        case K_CHOME:   scroll_to( 0 );                     break;
        case K_END:
        case K_CEND:    scroll_to( 0x7FFFFFFFL );           break;
        }
    }
}
