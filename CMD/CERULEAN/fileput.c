/*
 * FILEPUT.C - a file written whole (FILEPUT.H).
 *
 * Everything Cerulean writes is written this way: a page saved, a file
 * of the cache, and the small files it keeps beside itself (the
 * settings, the favorites, the cookies) and in the cache (the index).
 * Every write is checked.  A file that could not be written whole is
 * taken away again, and a small file that is there already is not
 * touched until its successor is on the disk.
 *
 * What is taken away goes past the delete protection
 * (sys_delete_nokeep): a half-written file and last time's settings
 * are nothing to keep for UNDELETE.
 */
#include "cbase.h"
#include "sys.h"
#include "fileput.h"

#define PIECE   32768U          /* the most bytes in one write */

int file_store( const char *path, const void *data, unsigned int len )
{
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t       handle;
    unsigned int   at = 0, piece, done;
    int            rc = sys_create( path, &handle ), closed;

    if ( rc != 0 ) {
        return rc;
    }
    while ( rc == 0 && at < len ) {
        piece = len - at > PIECE ? PIECE : len - at;
        done = 0;
        rc = sys_write( handle, bytes + at, piece, &done );
        if ( rc == 0 && done != piece ) {
            rc = ERR_DISKFULL;
        }
        at += piece;
    }
    closed = sys_close( handle );
    if ( rc == 0 ) {
        rc = closed;
    }
    if ( rc != 0 ) {
        sys_delete_nokeep( path );
    }
    return rc;
}

int file_replace( const char *path, const void *data, unsigned int len )
{
    char         temp[PATH_LEN];
    unsigned int size = str_len( path ), dot = size, index;
    int          rc, stays;

    /* the same name with another ending, so that it is beside the file */
    for ( index = size; index > 0 && path[index - 1] != '\\' && path[index - 1] != '/' && path[index - 1] != ':';
          index-- ) {
        if ( path[index - 1] == '.' ) {
            dot = index - 1;
            break;
        }
    }
    if ( dot + 5 > PATH_LEN ) {
        return ERR_NOPATH;
    }
    mem_cpy( temp, path, dot );
    str_cpy( temp + dot, ".$$$" );
    rc = file_store( temp, data, len );
    if ( rc != 0 ) {
        return rc;
    }
    stays = sys_delete_nokeep( path );  /* not 0 when there was none, or when it cannot be deleted */
    rc = sys_rename( temp, path );
    if ( rc != 0 && stays != 0 ) {
        sys_delete_nokeep( temp );      /* the old file is as it was */
    }
    return rc;
}
