/*
 * RTPOOL.H - rtpool.obj: pools, for PMWRITE.  It uses rtalloc.obj.
 *
 * A POOL is memory with one lifetime: everything a page needs is taken
 * from the page's pool and given back together.  pool_big is a block
 * that can also go back early (pool_unbig) - a decompressor's window,
 * a row of an image.  pool_alloc and pool_big never return NULL: they
 * take their memory with xalloc.  (QBASIC has pools of its own,
 * QBASIC\MEM.H, which do return NULL.)
 */
#ifndef RTPOOL_H
#define RTPOOL_H

#include "rt.h"

typedef struct POOL POOL;
POOL *pool_new( void );
void *pool_alloc( POOL *pool, unsigned int size );    /* zeroed */
void *pool_big( POOL *pool, unsigned int size );      /* zeroed */
void *pool_try_big( POOL *pool, unsigned int size );  /* NULL if there is none */
void  pool_unbig( void *ptr );
void  pool_free( POOL *pool );
void  pool_reset( POOL *pool );                       /* empty, and ready to be filled again */
char *pool_str( POOL *pool, const char *str );

#endif
