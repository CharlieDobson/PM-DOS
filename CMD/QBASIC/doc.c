/*
 * DOC.C - the lines of one text: the module, or one procedure.  EDIT's
 * document, with what QBasic needs: a line carries its breakpoint (so the
 * mark moves with the line as lines come and go above it), and whole
 * lines are set, put in and taken out by the loader and the editor.
 *
 * A line has a block of its own; there are no pools here, because a
 * program is read in through PROG.C, a line at a time, and is a few
 * thousand lines at most.
 *
 * What the two documents still have the same - a line's block, the
 * array of lines, columns and tabs, putting text in and taking it out -
 * is CMD\LIB\DOCLINE.C (DOCLINE.H says what of QBASIC's it uses).
 */
#include "docline.h"


int tab_size = 8;

void doc_free( DOC *doc )
{
    unsigned int index;

    if ( doc == NULL ) {
        return;
    }
    for ( index = 0; index < doc->count; index++ ) {
        line_release( &doc->lines[index] );
    }
    xfree( doc->lines );
    xfree( doc );
}

LINE *doc_line( DOC *doc, unsigned int line )
{
    return line < doc->count ? &doc->lines[line] : NULL;
}

/* a line's text replaced; its breakpoint stays */
int doc_set_line( DOC *doc, unsigned int line, const char *text, unsigned int len )
{
    LINE *ln = &doc->lines[line];

    if ( len > MAX_LINE ) {
        len = MAX_LINE;
    }
    if ( !line_reserve( ln, len ? len : 1 ) ) {
        return 0;
    }
    mem_cpy( ln->text, text, len );
    ln->len = (uint16_t)len;
    return 1;
}

/* a whole line put in before "at" */
int doc_insert_line( DOC *doc, unsigned int at, const char *text, unsigned int len )
{
    LINE fresh;

    mem_set( &fresh, 0, sizeof( fresh ) );
    if ( len > MAX_LINE ) {
        len = MAX_LINE;
    }
    if ( !lines_reserve( doc, doc->count + 1 ) || !line_reserve( &fresh, len ? len : 1 ) ) {
        xfree( fresh.text );
        return 0;
    }
    mem_cpy( fresh.text, text, len );
    fresh.len = (uint16_t)len;
    mem_cpy( doc->lines + at + 1, doc->lines + at, (doc->count - at) * sizeof( LINE ) );
    doc->lines[at] = fresh;
    doc->count++;
    return 1;
}

/* a line at the end; a new document's first, empty line is used first */
int doc_append( DOC *doc, const char *text, unsigned int len )
{
    return doc_insert_line( doc, doc->count, text, len );
}

int doc_delete_lines( DOC *doc, unsigned int at, unsigned int count )
{
    unsigned int index;

    if ( at + count > doc->count ) {
        count = doc->count - at;
    }
    for ( index = at; index < at + count; index++ ) {
        line_release( &doc->lines[index] );
    }
    mem_cpy( doc->lines + at, doc->lines + at + count, (doc->count - at - count) * sizeof( LINE ) );
    doc->count -= count;
    mem_set( doc->lines + doc->count, 0, count * sizeof( LINE ) );
    if ( doc->count == 0 ) {
        doc->count = 1;                         /* never no lines at all */
    }
    return 1;
}

/* "len" bytes of one line at "at" give way to "text" (no line breaks in
   it), and "at" moves past the new text.  0 when the line would pass
   MAX_LINE or there is no memory - and then the line is as it was. */
int doc_replace( DOC *doc, POS *at, unsigned int len, const char *text, unsigned int text_len )
{
    LINE *line = &doc->lines[at->line];
    unsigned int new_len;

    if ( at->col > line->len || len > line->len - at->col ) {
        return 0;
    }
    new_len = line->len - len + text_len;
    if ( new_len > MAX_LINE || !line_reserve( line, new_len ) ) {
        return 0;
    }
    mem_cpy( line->text + at->col + text_len, line->text + at->col + len, line->len - at->col - len );
    mem_cpy( line->text + at->col, text, text_len );
    line->len = (uint16_t)new_len;
    at->col += text_len;
    return 1;
}
