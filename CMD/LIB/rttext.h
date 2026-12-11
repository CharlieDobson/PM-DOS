/*
 * RTTEXT.H - rttext.obj: lines of text - a box, a page of help, the
 * log, a "More Info" page - and a 64-bit count in grouped digits, for
 * SCANDISK and DEFRAG.  It uses rtalloc.obj, rtfmt.obj and rt64.obj.
 */
#ifndef RTTEXT_H
#define RTTEXT_H

#include "rt64.h"

typedef struct {
    char **line;
    int    count, cap;
} TEXT;
void  tx_init( TEXT *text );
void  tx_free( TEXT *text );
void  tx_add( TEXT *text, const char *line );
void  __cdecl tx_addf( TEXT *text, const char *fmt, ... );
/* a paragraph broken into lines of at most "width" characters; '\n' in
   it starts a new line */
void  tx_wrap( TEXT *text, const char *para, int width );

/* a 64-bit count, grouped with the separator sfmt uses; "buf" takes 26
   characters and the NUL */
char *fmt_bytes( uint64_t val, char *buf );

#endif
