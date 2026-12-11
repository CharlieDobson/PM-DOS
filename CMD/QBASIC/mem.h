/*
 * MEM.H - QBASIC's own heap and pools (MEM.C).
 *
 * MEM.C is the heap behind RT.H's try_alloc, xalloc, xfree, try_realloc
 * and mem_size here: size classes for the small blocks an interpreter
 * frees as often as it allocates.  QBASIC does not link CMD\LIB's heap
 * (rtheap.obj) or its pools (rtpool.obj).
 */
#ifndef MEM_H
#define MEM_H

#include "rt.h"

unsigned int mem_avail( void );               /* the most one allocation could have now */

/* A POOL is memory with one lifetime: the compiler takes its names and
   records from one and gives them back together.  pool_new, pool_alloc
   and pool_strn return NULL when memory runs out. */
typedef struct POOL POOL;
POOL *pool_new( void );
void *pool_alloc( POOL *pool, unsigned int size );  /* zeroed */
char *pool_strn( POOL *pool, const char *text, unsigned int len );
void  pool_free( POOL *pool );

#endif
