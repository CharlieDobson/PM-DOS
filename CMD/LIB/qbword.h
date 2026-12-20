/*
 * QBWORD.H - what a word is, and which letters are one letter in two
 * cases, in QBasic 1.1's editor and help: QBASIC's, and HELP's (MS-DOS
 * 6.22's HELP is QBASIC.EXE /QHELP).  QBWORD.C has the tables and how
 * they were measured.
 */
#ifndef QBWORD_H
#define QBWORD_H

#include "rt.h"

#define QBW_WORD    1           /* in a word: Ctrl+Left and Ctrl+Right, the word Find offers */
#define QBW_WHOLE   2           /* a letter to Whole Word, which wants none beside a match */

extern const uint8_t qb_class[256];     /* QBW_ bits */
extern const uint8_t qb_upper[256];     /* the capital Find compares, Match Upper/Lowercase off */

#define QB_WORD( ch )   (qb_class[(uint8_t)(ch)] & QBW_WORD)
#define QB_WHOLE( ch )  (qb_class[(uint8_t)(ch)] & QBW_WHOLE)
#define QB_UPPER( ch )  (qb_upper[(uint8_t)(ch)])

/* 1 if the "len" bytes at "lhs" and at "rhs" have the same capitals */
int qb_same_upper( const char *lhs, const char *rhs, unsigned int len );

#endif
