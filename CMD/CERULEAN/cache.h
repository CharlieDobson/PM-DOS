/*
 * CACHE.H - what came from the network, kept on the disk so that it
 * need not come again: pages, style sheets, pictures, fonts.
 *
 * WHERE.  In the folder NETCACHE under the folder TEMP names (then TMP;
 * then Cerulean's own folder when neither is set or usable).  The
 * folder is made when it is not there.
 *
 * THE FILES ARE ALL NAMED *.TMP - C0000001.TMP and so on for what was
 * fetched, INDEX.TMP for the list that says which address each one is.
 * PM-DOS never keeps a deleted *.TMP for UNDELETE, and every file here
 * is removed with the call that says "do not keep this" besides
 * (sys_delete_nokeep), so nothing the cache throws away takes up room
 * in the recycle store.
 *
 * HOW MUCH.  Up to a limit in kilobytes (cache_limit); when that is
 * passed the files used longest ago go first.  A file that was in
 * the list and is gone from the disk - somebody cleaned TEMP - is
 * simply fetched again.
 *
 * TIMES here are seconds since 1970, by this computer's clock
 * (stamp_now).  A server's times are never compared with the clock,
 * only with each other: "good for an hour" is an hour here as well.
 */
#ifndef CACHE_H
#define CACHE_H

#include "cbase.h"

typedef struct CENTRY {
    struct CENTRY *next;
    char        *url;
    uint32_t     hash;          /* of the address */
    uint32_t     file;          /* the number in its file's name */
    uint32_t     size;          /* bytes */
    uint32_t     stored;        /* when it came */
    uint32_t     fresh_until;   /* until when it may be used without asking; 0: always ask */
    uint32_t     used;          /* a count that rises with every use: which was used last */
    char         mime[48];
    char         charset[24];
    char        *etag;          /* what the server calls this version, or NULL */
    char        *modified;      /* when it says it was last changed, or NULL */
} CENTRY;

void  cache_start( void );
void  cache_stop( void );               /* the list written, memory freed */
const char *cache_dir( void );          /* "C:\TEMP\NETCACHE", or NULL when there is no cache */

CENTRY *cache_find( const char *url );  /* NULL when it is not held */

/* the bytes of an entry in a heap block (a NUL after it) for the caller
   to xfree; NULL when the file cannot be read, and then the entry is
   gone */
uint8_t *cache_read( CENTRY *entry, unsigned int *len );

/* a file kept; whatever was held for the address is replaced.  "etag"
   and "modified" may be NULL. */
void  cache_store( const char *url, const uint8_t *data, unsigned int len, const char *mime, const char *charset,
                   const char *etag, const char *modified, uint32_t fresh_until );

void  cache_drop( CENTRY *entry );      /* one entry and its file */
void  cache_clear( void );              /* every one */
void  cache_limit( unsigned int kbytes );
unsigned int cache_kbytes( void );      /* how much is held */

/* now, and a date as servers write one ("Sun, 06 Nov 1994 08:49:37
   GMT" and the two older forms): seconds since 1970; 0 for a date that
   cannot be read */
uint32_t stamp_now( void );
uint32_t stamp_parse( const char *text );

#endif
