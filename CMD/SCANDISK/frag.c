/*
 * FRAG.C - SCANDISK /FRAGMENT [drive:][path]filename: which of the
 * named files are in more than one piece.  CHKDSK's fragmentation
 * report, on its own: the walk to the files and the count of each
 * one's pieces are CMD\LIB\FATWALK.C's, which says how names and
 * wildcards are matched.  Nothing is written.
 */
#include "scandisk.h"
#include "fatwalk.h"

static void tell_pieces( const char *name, unsigned int pieces )
{
    char line[LFN_MAX + 80];

    sfmt( line, sizeof( line ), "%s is in %,u pieces\r\n", name, pieces );
    say( line );
}

int frag_report( int drive, const char *spec )
{
    if ( drive_open( drive ) != 0 || fat_load( vol.mirror ? 0 : vol.active_fat ) != 0 ) {
        say( "Invalid drive specification\r\n" );
        return 1;
    }
    switch ( frag_files( spec, tell_pieces ) ) {
    case FRAG_BADPATH:
        say( "Path not found\r\n" );
        break;
    case FRAG_NONE:
        say( "File not found\r\n" );
        break;
    case FRAG_WHOLE:
        say( "None of the files is fragmented\r\n" );
        break;
    }
    vol_close();
    return 0;
}
