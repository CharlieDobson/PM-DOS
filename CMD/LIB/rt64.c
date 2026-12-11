/*
 * RT64.C - 64-bit arithmetic and cluster lists (RT64.H).
 */
#include "rt64.h"

uint64_t mul32( uint32_t lhs, uint32_t rhs )
{
    U64 prod;
    uint32_t al = lhs & 0xFFFFu, ah = lhs >> 16;
    uint32_t bl = rhs & 0xFFFFu, bh = rhs >> 16;
    uint32_t p0 = al * bl, p1 = al * bh, p2 = ah * bl, p3 = ah * bh;
    uint32_t mid = p1 + p2;
    uint32_t cmid = (mid < p1) ? 0x10000u : 0;
    uint32_t lo = p0 + (mid << 16);
    uint32_t clo = (lo < p0) ? 1u : 0;

    prod.parts.lo = lo;
    prod.parts.hi = p3 + (mid >> 16) + cmid + clo;
    return prod.whole;
}

uint32_t div64( uint64_t *num, uint32_t divisor )
{
    U64 split;
    uint32_t rem, part, qh, ql;

    split.whole = *num;
    qh = split.parts.hi / divisor;
    rem = split.parts.hi % divisor;
    part = (rem << 16) | (split.parts.lo >> 16);
    ql = (part / divisor) << 16;
    rem = part % divisor;
    part = (rem << 16) | (split.parts.lo & 0xFFFFu);
    ql |= part / divisor;
    rem = part % divisor;
    split.parts.hi = qh;
    split.parts.lo = ql;
    *num = split.whole;
    return rem;
}

uint32_t lo32( uint64_t val )
{
    U64 split;

    split.whole = val;
    return split.parts.lo;
}

uint32_t hi32( uint64_t val )
{
    U64 split;

    split.whole = val;
    return split.parts.hi;
}

void list_add( U32LIST *list, uint32_t val )
{
    uint32_t *grown;

    if ( list->count == list->cap ) {
        list->cap = list->cap ? list->cap * 2 : 16;
        grown = (uint32_t *)xalloc( list->cap * sizeof( uint32_t ) );
        if ( list->count ) {
            mem_cpy( grown, list->items, list->count * sizeof( uint32_t ) );
        }
        xfree( list->items );
        list->items = grown;
    }
    list->items[list->count++] = val;
}

void list_free( U32LIST *list )
{
    xfree( list->items );
    list->items = NULL;
    list->count = list->cap = 0;
}
