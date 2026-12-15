/*
 * RTHEAP.C - the heap (RT.H): a first-fit free list, in address order,
 * on top of blocks bought from sys_mem_alloc() (21h/48h).  A block that
 * comes back is merged with the free neighbours it touches.  Nothing is
 * ever given back to DOS.
 *
 * How much is bought at a time is the program's to say (heap_setup):
 * a big chunk means few calls, a small one means less memory held that
 * nothing uses.
 */
#include "rt.h"

typedef struct HBLK {
    uint32_t     size;          /* whole block including this header */
    struct HBLK *next;          /* free list link (free blocks only) */
} HBLK;

#define HDR         8u

static HBLK        *free_list;
static unsigned int in_use;
static unsigned int chunk_size = 64u * 1024u;
static unsigned int min_split = 64u;

void heap_setup( unsigned int chunk, unsigned int split )
{
    chunk_size = chunk;
    /* what is split off is a free block, which needs room for its
       header */
    min_split = split < HDR ? HDR : split;
}

static void heap_insert( HBLK *blk )
{
    HBLK **link = &free_list;
    HBLK  *prev = NULL;

    while ( *link && *link < blk ) {
        prev = *link;
        link = &(*link)->next;
    }
    blk->next = *link;
    *link = blk;
    if ( blk->next && (uint8_t *)blk + blk->size == (uint8_t *)blk->next ) {
        blk->size += blk->next->size;
        blk->next = blk->next->next;
    }
    if ( prev && (uint8_t *)prev + prev->size == (uint8_t *)blk ) {
        prev->size += blk->size;
        prev->next = blk->next;
    }
}

void *try_alloc( unsigned int size )
{
    HBLK **link, *blk, *rest;
    unsigned int need, chunk;
    void *mem;
    int pass;

    if ( size > 0xFFFFFF00UL - HDR ) {
        return NULL;
    }
    need = (size + HDR + 7u) & ~7u;
    for ( pass = 0; pass < 2; pass++ ) {
        for ( link = &free_list; (blk = *link) != NULL; link = &blk->next ) {
            if ( blk->size < need ) {
                continue;
            }
            if ( blk->size - need >= min_split ) {
                rest = (HBLK *)((uint8_t *)blk + need);
                rest->size = blk->size - need;
                rest->next = blk->next;
                *link = rest;
                blk->size = need;
            } else {
                *link = blk->next;
            }
            in_use += blk->size;
            return (uint8_t *)blk + HDR;
        }
        if ( pass ) {
            break;
        }
        chunk = need > chunk_size ? need : chunk_size;
        mem = sys_mem_alloc( chunk );
        if ( mem == NULL && chunk > need ) {
            chunk = need;
            mem = sys_mem_alloc( chunk );
        }
        if ( mem == NULL ) {
            return NULL;
        }
        blk = (HBLK *)mem;
        blk->size = chunk & ~7u;
        heap_insert( blk );
    }
    return NULL;
}

void xfree( void *ptr )
{
    if ( ptr != NULL ) {
        in_use -= ((HBLK *)((uint8_t *)ptr - HDR))->size;
        heap_insert( (HBLK *)((uint8_t *)ptr - HDR) );
    }
}

unsigned int heap_in_use( void )
{
    return in_use;
}

/* what a block can hold, which may be a little more than was asked */
unsigned int mem_size( void *ptr )
{
    return ptr == NULL ? 0 : ((HBLK *)((uint8_t *)ptr - HDR))->size - HDR;
}

/*
 * A block made larger or smaller.  NULL when there is no memory for
 * it, and then the block is as it was: a paragraph that cannot grow is
 * still a paragraph.  A block that is big enough already is kept, so a
 * buffer that doubles as it fills is copied a handful of times in all.
 */
void *try_realloc( void *ptr, unsigned int size )
{
    void *fresh;
    unsigned int have;

    if ( ptr == NULL ) {
        return try_alloc( size );
    }
    have = mem_size( ptr );
    if ( size <= have ) {
        return ptr;
    }
    fresh = try_alloc( size );
    if ( fresh == NULL ) {
        return NULL;
    }
    mem_cpy( fresh, ptr, have );
    xfree( ptr );
    return fresh;
}

/* room for "count" items of "item_size" bytes, or NULL */
static void *vec_alloc( unsigned int count, unsigned int item_size )
{
    if ( item_size == 0 || count > (0xFFFFFF00UL - HDR) / item_size ) {
        return NULL;
    }
    return try_alloc( count * item_size );
}

/*
 * A full array made bigger: half as many items again, and "step" more
 * at the least, with the "used" items copied over and the old block
 * freed.  When there is no memory for that, "step" more alone is asked
 * for.  NULL, with the array and *cap as they were, when there is no
 * memory even for that.  Growing by a fixed step copied the whole array
 * at every step: 20,000 file entries 128 at a time were 37MB of copies.
 */
void *vec_grow( void *vec, unsigned int used, unsigned int *cap, unsigned int item_size,
                unsigned int step )
{
    unsigned int more = *cap / 2 > step ? *cap / 2 : step, grown = *cap + more;
    void *fresh = grown > *cap ? vec_alloc( grown, item_size ) : NULL;

    if ( fresh == NULL && more > step ) {
        grown = *cap + step;
        fresh = grown > *cap ? vec_alloc( grown, item_size ) : NULL;
    }
    if ( fresh == NULL ) {
        return NULL;
    }
    if ( used ) {
        mem_cpy( fresh, vec, used * item_size );
    }
    xfree( vec );
    *cap = grown;
    return fresh;
}
