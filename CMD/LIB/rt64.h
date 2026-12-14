/*
 * RT64.H - rt64.obj: 64-bit arithmetic and lists of cluster numbers,
 * for the disk tools (CHKDSK, LABEL, SCANDISK, DEFRAG).
 *
 * Open Watcom compiles 64-bit add, subtract and compare inline, but
 * calls library helpers (__U8M, __U8D, __U8LS, __U8RS) for multiply,
 * divide and shifts.  Nothing is linked from the C library, so code
 * uses mul32() and div64() below instead of those operators on uint64_t
 * values.
 */
#ifndef RT64_H
#define RT64_H

#include "rt.h"

typedef union {
    uint64_t whole;
    struct { uint32_t lo, hi; } parts;
} U64;

uint64_t mul32( uint32_t lhs, uint32_t rhs );       /* full 32x32 -> 64 product */
uint32_t div64( uint64_t *num, uint32_t divisor );  /* *num /= divisor, returns the
                                                       remainder; any divisor but 0 */
uint32_t lo32( uint64_t val );
uint32_t hi32( uint64_t val );

/* growable list of uint32_t (cluster lists); xalloc'd, so a program
   that links rt64.obj links rtalloc.obj too */
typedef struct {
    uint32_t    *items;
    unsigned int count;
    unsigned int cap;
} U32LIST;
void  list_add( U32LIST *list, uint32_t val );
void  list_free( U32LIST *list );

#endif
