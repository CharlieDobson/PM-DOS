/*
 * D32FILE.H - files by handle (CMD\LIB\D32FILE.C).  A name is opened by
 * its long name first (716Ch), then by the classic call.
 */
#ifndef D32FILE_H
#define D32FILE_H

#include "d32core.h"

int   sys_open_read( const char *path, uint32_t *handle );
int   sys_open_write( const char *path, uint32_t *handle );    /* devices too: PRN */
int   sys_create( const char *path, uint32_t *handle );    /* made, or emptied; read and write */
int   sys_read( uint32_t handle, void *buf, unsigned int len, unsigned int *done );
/* ERR_DISKFULL when fewer bytes than "len" went */
int   sys_write( uint32_t handle, const void *buf, unsigned int len, unsigned int *done );
int   sys_close( uint32_t handle );
int   sys_seek( uint32_t handle, uint32_t pos );        /* from the start */
int   sys_seek_end( uint32_t handle );
int   sys_file_size( uint32_t handle, uint32_t *size ); /* and back to the start */
int   sys_rewind( uint32_t handle );
int   sys_get_ftime( uint32_t handle, uint16_t *time, uint16_t *date );
int   sys_set_ftime( uint32_t handle, uint16_t time, uint16_t date );
int   sys_is_device( uint32_t handle );                 /* 1: a character device */

#endif
