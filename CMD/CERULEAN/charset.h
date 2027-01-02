/*
 * CHARSET.H - a page's bytes turned into UTF-8, which is what every
 * other part of Cerulean reads.
 *
 * WHAT ENCODING A PAGE IS IN is decided the way HTML says: marks at
 * its very start (a byte order mark), then what the server said, then
 * what the page says of itself (<meta charset>, or @charset in a style
 * sheet), and UTF-8 when nobody said.  Bytes that are not UTF-8 in a
 * page taken for UTF-8 are read as Windows-1252 where they stand
 * (CBASE.H's utf8_next), so a page that never said and is not UTF-8
 * comes out right too.
 *
 * The code pages are PMWRITE's tables (CPTAB.C).
 */
#ifndef CHARSET_H
#define CHARSET_H

#include "cbase.h"

enum { CS_UNKNOWN, CS_UTF8, CS_UTF16LE, CS_UTF16BE,
       CS_1252, CS_8859_15, CS_1250, CS_1251, CS_1253, CS_1254,
       CS_437, CS_850, CS_852, CS_866 };

/* a name as servers and pages write it ("ISO-8859-1", "utf8") -> CS_* */
int   charset_find( const char *label, unsigned int len );

/* what a file says of itself: CS_UNKNOWN when it says nothing */
enum { CK_PLAIN, CK_HTML, CK_CSS };
int   charset_sniff( const uint8_t *data, unsigned int len, int kind );

/* "len" bytes as UTF-8 in a heap block (a NUL after it) that the caller
   xfrees; NULL when there is no memory.  "label" is what the server
   said, or NULL. */
char *charset_decode( const uint8_t *data, unsigned int len, const char *label, int kind, unsigned int *out_len );

#endif
