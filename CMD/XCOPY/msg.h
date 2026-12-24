/*
 * MSG.H - XCOPY's text and console output.
 *
 * All user-visible text lives in MSG.C.  Templates take %1 and %2 as
 * already-formatted string arguments, and "\n" becomes CR LF on output.
 * Everything goes to standard output except what err_msg() writes: the
 * reason XCOPY stops before it copies, "File cannot be copied onto
 * itself" and "Unable to create directory", which MS-DOS 6.22's XCOPY
 * writes to standard error (measured 2026-12-24, SH61 m622X6 E1-EB;
 * AFTER-REVIEW item 61 SD36).  "File not found", the names and the
 * count stay on standard output, as there.  So does each question but
 * one: "Overwrite ... (Yes/No/All)?" and its answer are on standard
 * error (err_prompt, err_raw), as 6.22 asks it (measured 2026-12-24,
 * SH61 m622TRK, m622OWKc; AFTER-REVIEW item 61 SD42).
 */
#ifndef MSG_H
#define MSG_H

#include "types.h"

extern const char M_HELP[];
extern const char M_NOMEM[];
extern const char M_BADDATE[];
extern const char M_BADSW[];
extern const char M_NPARMS[];
extern const char M_NOTFOUND[];
extern const char M_BADDRIVE[];
extern const char M_BADPATH[];
extern const char M_COPYERR[];
extern const char M_MKDIR[];
extern const char M_FILEDIR[];
extern const char M_YESNO[];
extern const char M_PRESSKEY[];
extern const char M_READING[];
extern const char M_COPIED[];
extern const char M_FILES[];
extern const char M_LONGWARN[];
extern const char M_CYCLIC[];
extern const char M_SELF[];
extern const char M_OVERWRITE[];
extern const char M_ARROW[];
extern const char M_FROMDEV[];
extern const char M_TODEV[];
extern const char M_DIRBIG[];

const char *msg_error( int code );          /* a DOS error code as text */

void  out_text( const char *str );
void  out_line( const char *str );
void  out_msg( const char *tmpl, const char *a1, const char *a2 );   /* + newline */
void  out_prompt( const char *tmpl, const char *a1 );               /* no newline */
void  err_msg( const char *tmpl, const char *a1 );     /* standard error, + newline */
void  err_prompt( const char *tmpl, const char *a1 );  /* standard error, no newline */
void  err_raw( const char *buf, unsigned int len );    /* standard error, as it is */
void  out_key( int key );                   /* a question's answer, + newline */

#endif
