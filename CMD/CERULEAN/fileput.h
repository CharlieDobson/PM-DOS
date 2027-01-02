/*
 * FILEPUT.H - a file written whole, and checked (FILEPUT.C).
 *
 * Both answer 0, or the DOS error code: ERR_DISKFULL when the disk took
 * fewer bytes than there were.
 */
#ifndef FILEPUT_H
#define FILEPUT_H

/* "len" bytes as the file "path", made or made again.  When it cannot
   all be written there is no such file afterwards. */
int file_store( const char *path, const void *data, unsigned int len );

/* The same for a file whose last contents are worth more than none: the
   bytes go to the same name ending .$$$ first, and take the file's
   place only when every one of them is on the disk.  When that fails
   the file is as it was. */
int file_replace( const char *path, const void *data, unsigned int len );

#endif
