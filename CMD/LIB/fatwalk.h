/*
 * FATWALK.H - a directory's entries one by one with their long names,
 * a path followed down from the root or the current directory, and
 * "[path]filename: which files are in more than one piece", as CHKDSK
 * reports after its check and SCANDISK /FRAGMENT on its own (FATWALK.C).
 * On a volume FATVOL.C has open, its FAT read in.
 */
#ifndef FATWALK_H
#define FATWALK_H

#include "fatvol.h"
#include "d32dir.h"

typedef struct {
    DIRBUF      *dir;
    unsigned int idx;
    LFNRUN       run;
    char         lname[LFN_MAX + 1];    /* long name, or "" */
    char         sname[13];             /* 8.3 name */
} DITER;

void     iter_init( DITER *it, DIRBUF *dir );
/* the next 8.3 entry of the directory, with its long name if it has
   one; NULL at the end mark or the end */
uint8_t *dir_next( DITER *it );
/* The "\"-separated components of "src" followed from directory *cur
   (0 = the root), in 8.3 or long names, "." and ".." too; *path grows
   by each name as stored on the disk.  0 = all found. */
int      path_walk( uint32_t *cur, char **path, const char *src, DITER *it );
/* the pieces a chain is in: 0 for no chain */
unsigned int chain_pieces( uint32_t clus );

/* frag_files' answers */
#define FRAG_BADPATH    (-1)    /* the path is not there                   */
#define FRAG_NONE       0       /* no file matches                         */
#define FRAG_WHOLE      1       /* files match, none of them in pieces     */
#define FRAG_SOME       2       /* "tell" was given one or more            */

/* The ordinary files "spec" names ([path]filename, a path from the
   current directory unless it starts with "\"; wildcards against the
   8.3 name by FCB rules and against the long name by Windows 95's),
   and each one in more than one piece to "tell", with its full path. */
int      frag_files( const char *spec, void (*tell)( const char *name, unsigned int pieces ) );

#endif
