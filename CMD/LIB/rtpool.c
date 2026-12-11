/*
 * RTPOOL.C - pools (RTPOOL.H): small things cut from 8K chunks, big
 * ones a heap block each, every block of a pool on one list so that it
 * goes back with one call.
 */
#include "rtpool.h"

typedef struct PCHUNK {
    struct PCHUNK *next, *prev;
    POOL          *pool;
    unsigned int   size;        /* of the payload */
} PCHUNK;

struct POOL {
    PCHUNK      *chunks;        /* every block, the big ones as well */
    uint8_t     *cur;           /* the small-object chunk being filled */
    unsigned int left;
};

#define HDR         8u          /* RTHEAP.C's block header */
#define POOL_CHUNK  (8u * 1024u)
#define POOL_SMALL  1024u       /* anything larger is a block of its own */

POOL *pool_new( void )
{
    POOL *pool = (POOL *)xalloc( sizeof( POOL ) );

    pool->chunks = NULL;
    pool->cur = NULL;
    pool->left = 0;
    return pool;
}

static void *chunk_new( POOL *pool, unsigned int size, int must )
{
    PCHUNK *chunk;

    if ( size > 0xFFFFFF00UL - HDR - sizeof( PCHUNK ) ) {
        if ( must ) {
            out_of_memory();            /* there is never room for it */
            sys_exit( 8 );
        }
        return NULL;
    }
    chunk = (PCHUNK *)(must ? xalloc( size + sizeof( PCHUNK ) )
                            : try_alloc( size + sizeof( PCHUNK ) ));
    if ( chunk == NULL ) {
        return NULL;
    }
    chunk->pool = pool;
    chunk->size = size;
    chunk->prev = NULL;
    chunk->next = pool->chunks;
    if ( pool->chunks ) {
        pool->chunks->prev = chunk;
    }
    pool->chunks = chunk;
    mem_set( chunk + 1, 0, size );
    return chunk + 1;
}

/* up to a multiple of four bytes; a size too large to round is left as
   it is, for chunk_new to turn down */
static unsigned int round4( unsigned int size )
{
    return size > 0xFFFFFF00UL ? size : (size + 3u) & ~3u;
}

void *pool_alloc( POOL *pool, unsigned int size )
{
    void *ptr;

    size = round4( size );
    if ( size > POOL_SMALL ) {
        return chunk_new( pool, size, 1 );
    }
    if ( size > pool->left ) {
        pool->cur = (uint8_t *)chunk_new( pool, POOL_CHUNK, 1 );
        pool->left = POOL_CHUNK;
    }
    ptr = pool->cur;
    pool->cur += size;
    pool->left -= size;
    return ptr;
}

void *pool_big( POOL *pool, unsigned int size )
{
    return chunk_new( pool, round4( size ), 1 );
}

void *pool_try_big( POOL *pool, unsigned int size )
{
    return chunk_new( pool, round4( size ), 0 );
}

void pool_unbig( void *ptr )
{
    PCHUNK *chunk;

    if ( ptr == NULL ) {
        return;
    }
    chunk = (PCHUNK *)ptr - 1;
    if ( chunk->prev ) {
        chunk->prev->next = chunk->next;
    } else {
        chunk->pool->chunks = chunk->next;
    }
    if ( chunk->next ) {
        chunk->next->prev = chunk->prev;
    }
    xfree( chunk );
}

void pool_free( POOL *pool )
{
    PCHUNK *chunk, *next;

    if ( pool == NULL ) {
        return;
    }
    for ( chunk = pool->chunks; chunk; chunk = next ) {
        next = chunk->next;
        xfree( chunk );
    }
    xfree( pool );
}

/* Everything given back but one chunk for small things, which is kept
   to be filled again: for a pool emptied thousands of times a page. */
void pool_reset( POOL *pool )
{
    PCHUNK *chunk, *next, *small = NULL;
    unsigned int used = POOL_CHUNK;

    for ( chunk = pool->chunks; chunk; chunk = next ) {
        next = chunk->next;
        if ( small == NULL && chunk->size == POOL_CHUNK ) {
            small = chunk;
        } else {
            xfree( chunk );
        }
    }
    pool->chunks = small;
    if ( small == NULL ) {
        pool->cur = NULL;
        pool->left = 0;
    }
    if ( small ) {
        /* only what was used needs to be zero again */
        if ( pool->cur > (uint8_t *)(small + 1) && pool->cur <= (uint8_t *)(small + 1) + POOL_CHUNK ) {
            used = (unsigned int)(pool->cur - (uint8_t *)(small + 1));
        }
        small->next = small->prev = NULL;
        pool->cur = (uint8_t *)(small + 1);
        pool->left = POOL_CHUNK;
        mem_set( pool->cur, 0, used );
    }
}

char *pool_str( POOL *pool, const char *str )
{
    unsigned int len = str_len( str ) + 1;
    char *copy = (char *)pool_alloc( pool, len );

    mem_cpy( copy, str, len );
    return copy;
}
