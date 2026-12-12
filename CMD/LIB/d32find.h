/*
 * D32FIND.H - searching a directory (CMD\LIB\D32FIND.C): 714Eh and
 * 714Fh, or 4Eh and 4Fh in the DTA once the long-name calls are gone.
 */
#ifndef D32FIND_H
#define D32FIND_H

#include "d32core.h"

typedef struct {
    uint8_t  attr;
    uint32_t size;
    uint16_t time, date;        /* DOS's packed forms */
    char     name[260];         /* the long name - the 8.3 when there is none */
    char     alias[14];         /* the 8.3 name */
} FINDREC;

/* "attrs": the attributes a name may have in the low byte, and the ones
   it must have in the high byte */
int   sys_find_first( const char *pattern, uint16_t attrs, FINDREC *rec, uint32_t *handle );
int   sys_find_next( uint32_t handle, FINDREC *rec );
void  sys_find_close( uint32_t handle );

#endif
