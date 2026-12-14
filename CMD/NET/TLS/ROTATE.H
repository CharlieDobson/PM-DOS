/* ==========================================================================
 * ROTATE.H - a 32-bit word rotated left or right.
 * ==========================================================================
 * Open Watcom 1.9 makes no ROL or ROR of the C idiom (x << n) | (x >> (32 -
 * n)): it shifts twice and ORs, and the extra temporaries push the hash's
 * working words out to the stack.  So under 32-bit Open Watcom (wcc386)
 * the rotate is the instruction itself (#pragma aux, in line); any other
 * compiler gets the idiom.  0 < n < 32.
 * ========================================================================== */
#ifndef ROTATE_H
#define ROTATE_H

#include <stdint.h>

#if defined( __WATCOMC__ ) && defined( __386__ )

uint32_t rot32_left( uint32_t value, unsigned int count );
#pragma aux rot32_left = "rol eax,cl" parm [eax] [ecx] value [eax] modify exact [eax];
uint32_t rot32_right( uint32_t value, unsigned int count );
#pragma aux rot32_right = "ror eax,cl" parm [eax] [ecx] value [eax] modify exact [eax];

#define ROTL32( x, n )  rot32_left( (x), (n) )
#define ROTR32( x, n )  rot32_right( (x), (n) )

#else

#define ROTL32( x, n )  ( ( (x) << (n) ) | ( (x) >> ( 32 - (n) ) ) )
#define ROTR32( x, n )  ( ( (x) >> (n) ) | ( (x) << ( 32 - (n) ) ) )

#endif

#endif /* ROTATE_H */
