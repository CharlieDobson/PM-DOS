/*
 * DOCLINE.C - the lines of a text in memory, EDIT's and QBASIC's: a
 * line's block, the array of lines, columns and tabs, putting text in
 * and taking it out.  QBASIC's editor began as a copy of EDIT's, and
 * this is the part of the two documents that is still the same.
 *
 * Each program gives its own DOCLINE.H, found in its own folder
 * (BUILD.CMD compiles this file there with -i=.): the program's LINE,
 * DOC, POS and MAX_LINE, and which of these its document has -
 *   DOC_BINARY      doc->binary: a tab is a byte one column wide (EDIT)
 *   DOC_MODIFIED    an edit sets doc->modified (EDIT)
 *   DOC_LINE_FLAGS  a line's flags, cleared when the line goes (QBASIC)
 * A line with text and cap 0 is packed in one of EDIT's pools and is
 * not a block of its own; QBASIC has no pools, and a line of its with
 * cap 0 has no text, so the test is the same there.
 */
#include "docline.h"

#ifdef DOC_BINARY
#define IS_TAB( doc, ch )       ((ch) == '\t' && !(doc)->binary)
#else
#define IS_TAB( doc, ch )       ((void)(doc), (ch) == '\t')
#endif

#ifdef DOC_MODIFIED
#define MARK_MODIFIED( doc )    ((doc)->modified = 1)
#else
#define MARK_MODIFIED( doc )    ((void)(doc))
#endif

/* a line's own block, big enough for "need" bytes - moving it out of
   its pool if it is still there */
int line_reserve( LINE *line, unsigned int need )
{
    unsigned int cap;
    char *grown;

    if ( need > 65535u ) {
        return 0;                               /* a LINE's length is 16 bits */
    }
    if ( need <= line->cap ) {
        return 1;
    }
    if ( line->cap ) {
        cap = line->cap * 2u;
    } else {
        cap = need < 16 ? 16 : need + need / 4;
    }
    while ( cap < need ) {
        cap *= 2;
    }
    if ( cap > 65535u ) {
        cap = 65535u;
    }
    grown = (char *)try_alloc( cap );
    if ( grown == NULL ) {
        grown = (char *)try_alloc( need );
        if ( grown == NULL ) {
            return 0;
        }
        cap = need;
    }
    if ( line->len ) {
        mem_cpy( grown, line->text, line->len );
    }
    if ( line->cap ) {
        xfree( line->text );                    /* a pooled line's is not ours */
    }
    line->text = grown;
    line->cap = (uint16_t)cap;
    return 1;
}

void line_release( LINE *line )
{
    if ( line->cap ) {
        xfree( line->text );
    }
    line->text = NULL;
    line->len = line->cap = 0;
#ifdef DOC_LINE_FLAGS
    line->flags = 0;
#endif
}

/* the most lines an array of them can hold before its size in bytes
   no longer fits in 32 bits */
#define LINES_MAX   (0xFFFFFFFFUL / sizeof( LINE ))

int lines_reserve( DOC *doc, unsigned int need )
{
    unsigned int cap;
    LINE *grown;

    if ( need <= doc->cap ) {
        return 1;
    }
    /* A file of nothing but line ends counts one line a byte, and the
       first pass asks for all of them at once: half a gigabyte of them
       made cap * sizeof( LINE ) wrap round to a small block. */
    if ( need > LINES_MAX ) {
        return 0;
    }
    cap = doc->cap ? doc->cap + doc->cap / 2 + 16 : 64;
    if ( cap < need || cap > LINES_MAX ) {
        cap = need;
    }
    grown = (LINE *)try_alloc( cap * sizeof( LINE ) );
    if ( grown == NULL ) {
        cap = need;
        grown = (LINE *)try_alloc( cap * sizeof( LINE ) );
        if ( grown == NULL ) {
            return 0;
        }
    }
    if ( doc->count ) {
        mem_cpy( grown, doc->lines, doc->count * sizeof( LINE ) );
    }
    mem_set( grown + doc->count, 0, (cap - doc->count) * sizeof( LINE ) );
    xfree( doc->lines );
    doc->lines = grown;
    doc->cap = cap;
    return 1;
}

DOC *doc_new( void )
{
    DOC *doc = (DOC *)try_alloc( sizeof( DOC ) );

    if ( doc == NULL ) {
        return NULL;
    }
    mem_set( doc, 0, sizeof( DOC ) );
    if ( !lines_reserve( doc, 1 ) ) {
        xfree( doc );
        return NULL;
    }
    doc->count = 1;
    return doc;
}

/* ------------------------------------------------------------------ */
/* columns: a tab reaches the next tab stop                            */
/* ------------------------------------------------------------------ */

/* In a binary file (/nnn) a tab is a byte like any other, one column
   wide: a line there is exactly nnn bytes of the file, and a tab that
   reached a tab stop would push the rest of the line out of place. */
unsigned int doc_col_of( DOC *doc, LINE *line, unsigned int index )
{
    unsigned int pos, col = 0;

    for ( pos = 0; pos < index && pos < line->len; pos++ ) {
        if ( IS_TAB( doc, line->text[pos] ) ) {
            col = (col / tab_size + 1) * tab_size;
        } else {
            col++;
        }
    }
    if ( index > line->len ) {
        col += index - line->len;
    }
    return col;
}

/* the byte at a column - the one a tab starts at, for a column inside
   the tab - or past the end by as many columns as it is past */
unsigned int doc_index_of( DOC *doc, LINE *line, unsigned int col )
{
    unsigned int pos, at = 0, width;

    for ( pos = 0; pos < line->len; pos++ ) {
        width = IS_TAB( doc, line->text[pos] ) ? (at / tab_size + 1) * tab_size - at : 1;
        if ( at + width > col ) {
            return pos;
        }
        at += width;
    }
    return line->len + (col - at);
}

/* ------------------------------------------------------------------ */
/* editing                                                             */
/* ------------------------------------------------------------------ */

/* "text" (with '\n' between lines) into the document at "at", which is
   moved to the end of it.  0 when there was no memory - and then the
   document is as it was. */
int doc_insert( DOC *doc, POS *at, const char *text, unsigned int len )
{
    LINE *line = &doc->lines[at->line];
    unsigned int breaks = 0, pos, seg, index, tail_len;
    LINE *fresh;
    char *tail;

    for ( pos = 0; pos < len; pos++ ) {
        if ( text[pos] == '\n' ) {
            breaks++;
        }
    }
    if ( at->col > line->len ) {                /* past the end: spaces first */
        if ( !line_reserve( line, at->col ) ) {
            return 0;
        }
        mem_set( line->text + line->len, ' ', at->col - line->len );
        line->len = (uint16_t)at->col;
    }
    if ( breaks == 0 ) {
        if ( line->len + len > MAX_LINE || !line_reserve( line, line->len + len ) ) {
            return 0;
        }
        mem_cpy( line->text + at->col + len, line->text + at->col, line->len - at->col );
        mem_cpy( line->text + at->col, text, len );
        line->len = (uint16_t)(line->len + len);
        at->col += len;
        MARK_MODIFIED( doc );
        return 1;
    }

    /* more than one line: everything that can fail, first */
    if ( !lines_reserve( doc, doc->count + breaks ) ) {
        return 0;
    }
    line = &doc->lines[at->line];
    fresh = (LINE *)try_alloc( breaks * sizeof( LINE ) );
    if ( fresh == NULL ) {
        return 0;
    }
    mem_set( fresh, 0, breaks * sizeof( LINE ) );
    tail_len = line->len - at->col;
    pos = 0;
    while ( pos < len && text[pos] != '\n' ) {
        pos++;
    }
    if ( at->col + pos > MAX_LINE || !line_reserve( line, at->col + pos ) ) {
        xfree( fresh );
        return 0;
    }
    index = 0;
    seg = ++pos;                                /* past the first break */
    for ( ; pos <= len; pos++ ) {
        if ( pos == len || text[pos] == '\n' ) {
            unsigned int want = pos - seg + (index == breaks - 1 ? tail_len : 0);
            if ( want > MAX_LINE || !line_reserve( &fresh[index], want ? want : 1 ) ) {
                for ( ;; ) {
                    xfree( fresh[index].text );
                    if ( index == 0 ) {
                        break;
                    }
                    index--;
                }
                xfree( fresh );
                return 0;
            }
            mem_cpy( fresh[index].text, text + seg, pos - seg );
            fresh[index].len = (uint16_t)(pos - seg);
            index++;
            seg = pos + 1;
        }
    }

    /* and now nothing can: split the line and put the new ones in */
    tail = line->text + at->col;
    mem_cpy( fresh[breaks - 1].text + fresh[breaks - 1].len, tail, tail_len );
    fresh[breaks - 1].len = (uint16_t)(fresh[breaks - 1].len + tail_len);
    seg = 0;
    while ( seg < len && text[seg] != '\n' ) {
        seg++;
    }
    mem_cpy( line->text + at->col, text, seg );
    line->len = (uint16_t)(at->col + seg);
    mem_cpy( doc->lines + at->line + 1 + breaks, doc->lines + at->line + 1,
             (doc->count - at->line - 1) * sizeof( LINE ) );
    mem_cpy( doc->lines + at->line + 1, fresh, breaks * sizeof( LINE ) );
    doc->count += breaks;
    xfree( fresh );
    at->line += breaks;
    at->col = doc->lines[at->line].len - tail_len;
    MARK_MODIFIED( doc );
    return 1;
}

/* the length of the line a delete from "from" to "to" leaves, when it
   joins two lines (MAX_LINE is the most a line may be) */
unsigned int doc_joined_len( DOC *doc, POS from, POS to )
{
    LINE *last = &doc->lines[to.line];

    return from.col + (to.col < last->len ? last->len - to.col : 0);
}

/* the text from "from" up to (not including) "to".  0 when there was no
   memory, or when the line it would leave is longer than MAX_LINE - and
   then the document is as it was. */
int doc_delete( DOC *doc, POS from, POS to )
{
    LINE *first, *last;
    unsigned int index, keep;

    if ( to.line < from.line || (to.line == from.line && to.col <= from.col) ) {
        return 1;
    }
    if ( from.col > MAX_LINE || (to.line > from.line && doc_joined_len( doc, from, to ) > MAX_LINE) ) {
        return 0;
    }
    first = &doc->lines[from.line];
    if ( from.col > first->len ) {              /* past the end: pad it out */
        if ( !line_reserve( first, from.col ) ) {
            return 0;
        }
        mem_set( first->text + first->len, ' ', from.col - first->len );
        first->len = (uint16_t)from.col;
    }
    last = &doc->lines[to.line];
    if ( to.col > last->len ) {
        to.col = last->len;
    }
    if ( from.line == to.line ) {
        if ( to.col > from.col ) {
            mem_cpy( first->text + from.col, first->text + to.col, first->len - to.col );
            first->len = (uint16_t)(first->len - (to.col - from.col));
        }
        MARK_MODIFIED( doc );
        return 1;
    }
    keep = last->len - to.col;
    if ( !line_reserve( first, from.col + keep ) ) {
        return 0;
    }
    last = &doc->lines[to.line];
    mem_cpy( first->text + from.col, last->text + to.col, keep );
    first->len = (uint16_t)(from.col + keep);
    for ( index = from.line + 1; index <= to.line; index++ ) {
        line_release( &doc->lines[index] );          /* pooled or its own */
    }
    mem_cpy( doc->lines + from.line + 1, doc->lines + to.line + 1,
             (doc->count - to.line - 1) * sizeof( LINE ) );
    doc->count -= to.line - from.line;
    mem_set( doc->lines + doc->count, 0, (to.line - from.line) * sizeof( LINE ) );
    MARK_MODIFIED( doc );
    return 1;
}

char *doc_extract( DOC *doc, POS from, POS to, unsigned int *len )
{
    unsigned int total = 0, index, start, end;
    LINE *line;
    char *text;

    for ( index = from.line; index <= to.line; index++ ) {
        line = &doc->lines[index];
        start = index == from.line ? from.col : 0;
        end = index == to.line ? to.col : line->len;
        if ( end > line->len ) {
            end = line->len;
        }
        if ( end > start ) {
            total += end - start;
        }
        if ( index < to.line ) {
            total++;
        }
    }
    text = (char *)try_alloc( total + 1 );
    if ( text == NULL ) {
        return NULL;
    }
    total = 0;
    for ( index = from.line; index <= to.line; index++ ) {
        line = &doc->lines[index];
        start = index == from.line ? from.col : 0;
        end = index == to.line ? to.col : line->len;
        if ( end > line->len ) {
            end = line->len;
        }
        if ( end > start ) {
            mem_cpy( text + total, line->text + start, end - start );
            total += end - start;
        }
        if ( index < to.line ) {
            text[total++] = '\n';
        }
    }
    text[total] = 0;
    *len = total;
    return text;
}
