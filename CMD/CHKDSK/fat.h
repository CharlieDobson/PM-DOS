/*
 * FAT.H - CHKDSK's own part of the FAT: which copy is read, how it is
 * written back and what is said when a copy will not read or write.
 * The volume, the FAT's entries and the directory buffers are
 * CMD\LIB\FATVOL.H's.
 */
#ifndef FAT_H
#define FAT_H

#include "fatvol.h"

int      fat_load( void );
int      fat_write( void );
int      fat_write_entry( uint32_t clus );  /* the entry's sector to every copy, now */
void     fsinfo_update( uint32_t free_clusters );

#endif
