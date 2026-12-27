/*
 * MSG.H - message text and console output for FSCONV.
 *
 * All user-visible text lives in MSG.C.  %1, %2 and %3 in a message are
 * replaced by the (already formatted) string arguments, and "\n"
 * becomes CR LF on output.
 */
#ifndef MSG_H
#define MSG_H

#include "types.h"
#include "sys.h"

extern const char M_HELP[];
extern const char M_NOPARM[];
extern const char M_BADPARM[];
extern const char M_BADDRV[];
extern const char M_NONET[];
extern const char M_NOCD[];
extern const char M_SUBST[];
extern const char M_NOTFAT16[];
extern const char M_ISFAT32[];
extern const char M_SMALL[];
extern const char M_SECSIZE[];
extern const char M_ODD[];
extern const char M_REDIR[];
extern const char M_IMAGE[];
extern const char M_OPEN[];
extern const char M_NOLOCK[];
extern const char M_NOMEM[];
extern const char M_READ[];
extern const char M_NOTCLEAN[];
extern const char M_ERRORS[];
extern const char M_FATSDIFFER[];
extern const char M_BADZONE[];
extern const char M_NOROOM[];
extern const char M_OLDFS[];
extern const char M_NEWFS[];
extern const char M_NOUNDO[];
extern const char M_ASK[];
extern const char M_CONVERTING[];
extern const char M_PERCENT[];
extern const char M_DONE[];
extern const char M_READING[];
extern const char M_WRITING[];
extern const char M_STILL16[];
extern const char M_CHANGED[];
extern const char M_VERIFY[];
extern const char M_REFUSED[];
extern const char M_LATE[];
extern const char M_CRLF[];

const char *msg_disk_error( int code );     /* text of a DE_* code */

void  out_text( int handle, const char *str );
void  out_line( int handle, const char *str );
void  out_msg( int handle, const char *tmpl, const char *a1, const char *a2 );
void  out_msg3( int handle, const char *tmpl, const char *a1, const char *a2, const char *a3 );
void  out_fill( int handle, const char *tmpl, const char *a1, const char *a2, const char *a3 );
void  out_flush( void );

/* a byte count, grouped with the country's separator */
char *fmt_bytes( uint64_t val, char *buf );     /* 32 bytes */

#endif
