/*
 * D32SELF.C - where the program itself is (D32SELF.H).
 *
 * A native program is not told where it was loaded from in a register.
 * Behind the environment's strings the kernel puts what DOS 3 and later
 * put there: a word that is 1, and the program's own path, whole (DOS\
 * INT21.INC, exec_setenv).  A block too full for the path has a 0
 * there, and then the program is looked for the way the shell found it
 * - here, then along PATH - and, found nowhere, is taken to be beside
 * the work.
 */
#include "d32sys.h"
#include "d32self.h"
#include "d32dir.h"

static char found[PATH_MAX];    /* "C:\DIR\NAME.EXE", once found */
static char folder[PATH_MAX];   /* "C:\DIR\" */

const char *sys_self( const char *exe, int dir )
{
    char trial[PATH_MAX];
    const char *env = (const char *)*(uint32_t *)(psp + 0x2C);
    const char *path;
    uint16_t attr;
    unsigned int len, end, cut, pos;

    if ( found[0] == 0 ) {
        if ( env != NULL ) {
            while ( *env ) {
                env += str_len( env ) + 1;
            }
            env++;                              /* the empty string that ends them */
            /* believed only if it reads like a whole path: "C:\..." or "\\..." */
            if ( *(const uint16_t *)env == 1 && str_len( env + 2 ) < PATH_MAX
                 && ((env[2] && env[3] == ':') || (env[2] == '\\' && env[3] == '\\')) ) {
                str_cpy( found, env + 2 );
            }
        }
        if ( found[0] == 0 && sys_get_attr( exe, &attr ) == 0 ) {
            sys_truename( exe, found, 0 );
        }
        path = sys_getenv( "PATH" );
        while ( found[0] == 0 && path && *path ) {
            for ( len = 0; path[len] && path[len] != ';'; len++ ) {
            }
            if ( len && len < PATH_MAX - 16 ) {
                mem_cpy( trial, path, len );
                end = len;                      /* "len" stays the entry's, to step past it */
                if ( trial[end - 1] != '\\' && trial[end - 1] != ':' ) {
                    trial[end++] = '\\';
                }
                trial[end] = 0;
                str_catn( trial, exe, sizeof( trial ) );
                if ( sys_get_attr( trial, &attr ) == 0 ) {
                    sys_truename( trial, found, 0 );
                }
            }
            path += len;
            if ( *path == ';' ) {
                path++;
            }
        }
        if ( found[0] == 0 ) {                  /* nowhere: beside the work, then */
            sys_truename( exe, found, 0 );
        }
        if ( found[0] == 0 ) {                  /* not even that: the name alone */
            str_cpyn( found, exe, sizeof( found ) );
        }
        cut = 0;
        for ( pos = 0; found[pos]; pos++ ) {    /* what follows the last \ or : */
            if ( found[pos] == '\\' || found[pos] == '/' || found[pos] == ':' ) {
                cut = pos + 1;
            }
        }
        mem_cpy( folder, found, cut );
        folder[cut] = 0;
    }
    return dir ? folder : found;
}
