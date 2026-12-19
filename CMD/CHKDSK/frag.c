/*
 * FRAG.C - CHKDSK [drive:][path]filename: report fragmented files.
 *
 * Runs after the status report, as in DOS.  The walk to the files and
 * the count of each one's pieces are CMD\LIB\FATWALK.C's, which says
 * how names and wildcards are matched; the words are CHKDSK's.
 */
#include "chkdsk.h"
#include "fatwalk.h"

static void tell_extent( const char *name, unsigned int pieces )
{
    char num[40];

    out_msg( H_OUT, M_EXTENT, name, fmt_num( pieces, num ), NULL );
}

void frag_check( void )
{
    out_blank();
    switch ( frag_files( opt.filespec, tell_extent ) ) {
    case FRAG_BADPATH:
        out_line( H_ERR, M_INVPATH );
        break;
    case FRAG_NONE:
        out_line( H_ERR, M_OPNERR );
        break;
    case FRAG_WHOLE:
        out_line( H_OUT, M_NOEXT );
        break;
    }
}
