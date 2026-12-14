/*
 * RT64.C - 64-bit arithmetic and cluster lists (RT64.H).
 */
#include "rt64.h"

/* EDX:EAX = EAX * EDX */
static uint64_t mul_asm( uint32_t lhs, uint32_t rhs );
#pragma aux mul_asm = \
    "mul edx" \
    parm [eax] [edx] value [edx eax] modify exact [eax edx];

/* EDX:EAX / ECX with EDX below ECX: the quotient into *quot, the
   remainder back */
static uint32_t div_asm( uint32_t hi, uint32_t lo, uint32_t divisor, uint32_t *quot );
#pragma aux div_asm = \
    "div ecx" \
    "mov [ebx],eax" \
    parm [edx] [eax] [ecx] [ebx] value [edx] modify exact [eax edx];

uint64_t mul32( uint32_t lhs, uint32_t rhs )
{
    return mul_asm( lhs, rhs );
}

uint32_t div64( uint64_t *num, uint32_t divisor )
{
    U64 split;
    uint32_t qhi, qlo, rem;

    split.whole = *num;
    qhi = split.parts.hi / divisor;
    rem = div_asm( split.parts.hi % divisor, split.parts.lo, divisor, &qlo );
    split.parts.hi = qhi;
    split.parts.lo = qlo;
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
