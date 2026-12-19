/*
 * DOCLINE.H - what CMD\LIB\DOCLINE.C, the line store EDIT and QBASIC
 * share, is to know of QBASIC's document: its types, and which parts
 * it has (DOCLINE.C says what each switch is).
 */
#ifndef DOCLINE_H
#define DOCLINE_H

#include "qb.h"

#define DOC_LINE_FLAGS

int  line_reserve( LINE *line, unsigned int need );     /* 0: no memory */
void line_release( LINE *line );
int  lines_reserve( DOC *doc, unsigned int need );      /* 0: no memory */

#endif
