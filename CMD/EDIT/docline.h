/*
 * DOCLINE.H - what CMD\LIB\DOCLINE.C, the line store EDIT and QBASIC
 * share, is to know of EDIT's document: its types, and which parts
 * it has (DOCLINE.C says what each switch is).
 */
#ifndef DOCLINE_H
#define DOCLINE_H

#include "edit.h"

#define DOC_BINARY
#define DOC_MODIFIED

int  line_reserve( LINE *line, unsigned int need );     /* 0: no memory */
void line_release( LINE *line );
int  lines_reserve( DOC *doc, unsigned int need );      /* 0: no memory */

#endif
