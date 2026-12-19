/*
 * DOC.C - a file in memory.
 *
 * AN ARRAY OF LINES.  Every edit EDIT makes is to one line or joins or
 * splits two, and a line of a few dozen bytes is cheap to change where
 * a gap in a whole file is not when the file is most of the memory
 * there is: a program slot is half a megabyte, and the editor, nine
 * files and a clipboard share it.
 *
 * AND MEMORY IS WHAT DECIDES HOW BIG A FILE CAN BE, so a loaded file
 * costs as little over its own size as it can: its lines are packed
 * end to end into a few large POOLS, each line entry is eight bytes,
 * and the entries are counted before they are made so the array is the
 * right size first time.  A line leaves its pool for a block of its
 * own the first time an edit makes it longer (cap 0 means "pooled").
 * A block per line from the start, grown by doubling, cost more than
 * half as much again as the file - a 477K file did not fit, and a
 * 300K one of short lines would not have either.
 *
 * WHAT IS LOADED IS WHAT IS SAVED.  A line is the bytes between line
 * ends, tabs and all - they are shown at their tab stops, not turned
 * into spaces - and CR LF, a bare LF and a bare CR each end a line.  A
 * file saved without changes comes out with CR LF line ends and is
 * otherwise the file that went in: a last line with no line end after
 * it still has none, and one that had one gets it back, because that
 * file ends with an empty line.
 *
 * /nnn (binary) is the other way round: nothing ends a line, every
 * byte is text, and the file is cut into lines nnn bytes long just to
 * show it.  Saving puts the lines back together with nothing between
 * them, so the bytes are the file.
 *
 * Everything that can run out of memory says so rather than stopping
 * the program: an editor that exits when it cannot grow a line takes
 * every unsaved file with it.
 *
 * The line store itself - a line's block, the array of lines, columns
 * and tabs, putting text in and taking it out - is CMD\LIB\DOCLINE.C,
 * which QBASIC's editor shares (DOCLINE.H says what of EDIT's it uses).
 */
#include "docline.h"

int tab_size = 8;

#define POOL_SIZE   32768u
#define LOAD_BUF    8192u       /* small: it is freed again, and a hole below
                                   the pools is memory no file can use */

static void free_lines( DOC *doc )
{
    unsigned int index;

    for ( index = 0; index < doc->count; index++ ) {
        line_release( &doc->lines[index] );
    }
    for ( index = 0; index < doc->npools; index++ ) {
        xfree( doc->pools[index] );
    }
    xfree( doc->pools );
    doc->pools = NULL;
    doc->npools = doc->pool_cap = 0;
    xfree( doc->lines );
    doc->lines = NULL;
    doc->count = doc->cap = 0;
}

/* a new pool of "size" bytes, remembered so it is freed with the file */
static char *pool_new( DOC *doc, unsigned int size )
{
    char **grown;
    char *pool;

    if ( doc->npools == doc->pool_cap ) {
        unsigned int cap = doc->pool_cap ? doc->pool_cap * 2 : 16;
        grown = (char **)try_alloc( cap * sizeof( char * ) );
        if ( grown == NULL ) {
            return NULL;
        }
        if ( doc->npools ) {
            mem_cpy( grown, doc->pools, doc->npools * sizeof( char * ) );
        }
        xfree( doc->pools );
        doc->pools = grown;
        doc->pool_cap = cap;
    }
    pool = (char *)try_alloc( size );
    if ( pool ) {
        doc->pools[doc->npools++] = pool;
    }
    return pool;
}

void doc_free( DOC *doc )
{
    if ( doc ) {
        free_lines( doc );
        xfree( doc );
    }
}

LINE *doc_line( DOC *doc, unsigned int line )
{
    return &doc->lines[line];
}

/* the title: the name without its directory - or, with /S, the 8.3 */
void doc_set_path( DOC *doc, const char *path )
{
    char shortform[PATH_MAX];
    const char *use = path;
    const char *last;

    str_cpyn( doc->path, path, sizeof( doc->path ) );
    if ( short_names && sys_truename( path, shortform, 1 ) == 0 ) {
        use = shortform;
    }
    last = str_rchr( use, '\\' );
    str_cpyn( doc->name, last ? last + 1 : use, sizeof( doc->name ) );
}

/* ------------------------------------------------------------------ */
/* loading: the lines packed into pools as they are read               */
/* ------------------------------------------------------------------ */

typedef struct {
    DOC         *doc;
    char        *pool;          /* the pool being filled */
    unsigned int used, size;    /* its finished lines, and how big it is */
    unsigned int len;           /* the line being read, at pool + used */
    uint32_t     left;          /* bytes of the file still to come */
} LOADER;

/* room for one more byte of the line being read: a new pool when this
   one is full, with the line so far moved into it */
static int ld_room( LOADER *ld )
{
    char *fresh;
    unsigned int size;

    if ( ld->pool && ld->used + ld->len < ld->size ) {
        return 1;
    }
    size = ld->left + ld->len + 64;             /* no bigger than what is left */
    if ( size > POOL_SIZE ) {
        size = POOL_SIZE;
    }
    fresh = pool_new( ld->doc, size );
    if ( fresh == NULL ) {
        return 0;
    }
    if ( ld->len ) {
        mem_cpy( fresh, ld->pool + ld->used, ld->len );
    }
    ld->pool = fresh;
    ld->used = 0;
    ld->size = size;
    return 1;
}

/* the line is finished: an entry for it, pointing into the pool */
static int ld_end( LOADER *ld )
{
    DOC *doc = ld->doc;
    LINE *line;

    if ( !lines_reserve( doc, doc->count + 1 ) ) {
        return 0;
    }
    line = &doc->lines[doc->count++];
    line->text = ld->len ? ld->pool + ld->used : NULL;
    line->len = (uint16_t)ld->len;
    line->cap = 0;
    ld->used += ld->len;
    ld->len = 0;
    return 1;
}

/* "count" bytes of the line being read - a run with no line end in it -
   into the pool, as many at a time as the line and the pool have room
   for.  A line at its longest is ended first, and a full pool gives way
   to a new one, at the same bytes as a byte at a time: a call for every
   byte, and two inside it, was most of the time a load took. */
static int ld_run( LOADER *ld, const uint8_t *text, unsigned int count )
{
    unsigned int most = MAX_LINE, take, room;

    if ( ld->doc->binary && (unsigned int)ld->doc->binary < most ) {
        most = (unsigned int)ld->doc->binary;
    }
    while ( count ) {
        if ( ld->len >= most ) {
            if ( !ld->doc->binary ) {
                ld->doc->split = 1;             /* saving will add a line end */
            }
            if ( !ld_end( ld ) ) {
                return 0;
            }
        }
        if ( !ld_room( ld ) ) {
            return 0;
        }
        take = most - ld->len;
        room = ld->size - (ld->used + ld->len);
        if ( take > room ) {
            take = room;
        }
        if ( take > count ) {
            take = count;
        }
        mem_cpy( ld->pool + ld->used + ld->len, text, take );
        ld->len += take;
        text += take;
        count -= take;
    }
    return 1;
}

/* Two passes: the first counts the lines, so the array of them is the
   right size before any is made; the second makes them.  The second
   reads every byte into a pool, so an array grown as it went would
   have been the one thing still allocated twice over.  A /nnn file's
   lines come from its size, so it is read once, not counted. */
int doc_load( DOC *doc, const char *path )
{
    LOADER ld;
    uint8_t *buf;
    uint32_t handle, size = 0;
    unsigned int got, pos, start, lines = 1;
    int rc, ok = 1, last_cr = 0, pass;

    rc = sys_open_read( path, &handle );
    if ( rc != 0 ) {
        return rc;
    }
    buf = (uint8_t *)try_alloc( LOAD_BUF );
    if ( buf == NULL ) {
        sys_close( handle );
        return -1;
    }
    free_lines( doc );
    sys_file_size( handle, &size );
    mem_set( &ld, 0, sizeof( ld ) );
    ld.doc = doc;
    ld.left = size;
    for ( pass = doc->binary ? 1 : 0; pass < 2 && ok && rc == 0; pass++ ) {
        if ( pass == 1 ) {
            if ( doc->binary ) {
                lines = size / (unsigned int)doc->binary + 1;
            }
            if ( !lines_reserve( doc, lines + 16 ) ) {
                ok = 0;
                break;
            }
            sys_rewind( handle );
            last_cr = 0;
            ld.left = size;                     /* the count read it all once */
        }
        for ( ;; ) {
            rc = sys_read( handle, buf, LOAD_BUF, &got );
            if ( rc != 0 || got == 0 || !ok ) {
                break;
            }
            ld.left = ld.left > got ? ld.left - got : 0;
            if ( doc->binary ) {
                ok = ld_run( &ld, buf, got );   /* every byte is text */
                continue;
            }
            for ( pos = 0; pos < got && ok; ) {
                if ( buf[pos] == '\n' ) {
                    if ( !last_cr ) {
                        if ( pass == 0 ) {
                            lines++;
                        } else {
                            ok = ld_end( &ld );
                        }
                    }
                    last_cr = 0;
                    pos++;
                } else if ( buf[pos] == '\r' ) {
                    if ( pass == 0 ) {
                        lines++;
                    } else {
                        ok = ld_end( &ld );
                    }
                    last_cr = 1;
                    pos++;
                } else {
                    for ( start = pos; pos < got && buf[pos] != '\n' && buf[pos] != '\r'; pos++ ) {
                    }
                    if ( pass == 1 ) {
                        ok = ld_run( &ld, buf + start, pos - start );
                    }
                    last_cr = 0;
                }
            }
        }
    }
    if ( ok && rc == 0 ) {
        ok = ld_end( &ld );                     /* the last line, empty or not */
    }
    xfree( buf );
    sys_close( handle );
    if ( !ok || rc != 0 ) {
        free_lines( doc );
        lines_reserve( doc, 1 );
        doc->count = 1;
        return ok ? rc : -1;
    }
    doc_set_path( doc, path );
    doc->modified = 0;
    return 0;
}

int doc_save( DOC *doc, const char *path )
{
    uint8_t *buf;
    uint32_t handle;
    unsigned int used = 0, done, index, pos, take;
    LINE *line;
    int rc;

    buf = (uint8_t *)try_alloc( 16384 );
    if ( buf == NULL ) {
        return ERR_NOMEM;
    }
    rc = sys_create( path, &handle );
    if ( rc != 0 ) {
        xfree( buf );
        return rc;
    }
    for ( index = 0; index < doc->count && rc == 0; index++ ) {
        line = &doc->lines[index];
        /* as much of the line as the buffer has room for at a time */
        for ( pos = 0; pos < line->len && rc == 0; pos += take ) {
            take = line->len - pos;
            if ( take > 16384 - used ) {
                take = 16384 - used;
            }
            mem_cpy( buf + used, line->text + pos, take );
            used += take;
            if ( used == 16384 ) {
                rc = sys_write( handle, buf, used, &done );
                used = 0;
            }
        }
        if ( !doc->binary && index + 1 < doc->count && rc == 0 ) {
            buf[used++] = '\r';
            if ( used == 16384 ) {
                rc = sys_write( handle, buf, used, &done );
                used = 0;
            }
            buf[used++] = '\n';
            if ( used == 16384 && rc == 0 ) {
                rc = sys_write( handle, buf, used, &done );
                used = 0;
            }
        }
    }
    if ( used && rc == 0 ) {
        rc = sys_write( handle, buf, used, &done );
    }
    if ( sys_close( handle ) != 0 && rc == 0 ) {
        rc = ERR_ACCESS;
    }
    xfree( buf );
    if ( rc == 0 ) {
        doc_set_path( doc, path );
        doc->modified = 0;
    }
    return rc;
}

/* ------------------------------------------------------------------ */
/* editing: one line changed in place (the rest is DOCLINE.C's)        */
/* ------------------------------------------------------------------ */

/* "old_len" bytes at "at", on one line, in place of "new_len" bytes of
   "text" (no line end in it): one step of Change.  1 when done; 0 when
   there was no memory and -1 when the line would be longer than
   MAX_LINE - and then the line is as it was.  Everything that can fail
   is asked first, the tail of the line moves once, and a line still in
   its pool stays there unless it grows. */
int doc_replace( DOC *doc, POS at, unsigned int old_len, const char *text, unsigned int new_len )
{
    LINE *line = &doc->lines[at.line];
    unsigned int tail;

    if ( at.col > line->len ) {
        at.col = line->len;
    }
    if ( old_len > line->len - at.col ) {
        old_len = line->len - at.col;
    }
    if ( line->len - old_len + new_len > MAX_LINE ) {
        return -1;
    }
    if ( new_len > old_len && !line_reserve( line, line->len - old_len + new_len ) ) {
        return 0;
    }
    tail = line->len - at.col - old_len;
    mem_cpy( line->text + at.col + new_len, line->text + at.col + old_len, tail );
    mem_cpy( line->text + at.col, text, new_len );
    line->len = (uint16_t)(line->len - old_len + new_len);
    doc->modified = 1;
    return 1;
}
