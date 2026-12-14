/*
 * BLKMOVE.H - a block of memory copied, cleared or filled a doubleword
 * at a time
 *
 * The drivers and programs that link no C library each wrote memcpy and
 * memset as a loop over bytes: eight instructions a byte, about ten
 * clocks a byte on a 486 and twenty on a 386.  Every frame, every TCP
 * segment and every SMB read and write passes through several such
 * copies.  These three are REP MOVSD / REP STOSD for the doublewords and
 * REP MOVSB / REP STOSB for the last 0-3 bytes: three or four clocks a
 * doubleword, the same bytes in the same places.
 *
 * Forward only: the blocks must not overlap, except with "to" below
 * "from", which a forward copy takes as well.  ES must be DS, as it is
 * in every PM-DOS driver (NDSTART.ASM's entries) and native program.
 * Each clears the direction flag itself.
 *
 * In line wherever they are used (Open Watcom's #pragma aux, 32-bit
 * wcc386 only); any other compiler gets the byte loops.
 */
#ifndef BLKMOVE_H
#define BLKMOVE_H

#if defined( __WATCOMC__ ) && defined( __386__ )

void blk_copy( void *to, const void *from, unsigned int len );
#pragma aux blk_copy = \
    "cld" \
    "mov eax,ecx" \
    "shr ecx,2" \
    "rep movsd" \
    "mov ecx,eax" \
    "and ecx,3" \
    "rep movsb" \
    parm [edi] [esi] [ecx] modify exact [eax ecx esi edi];

void blk_zero( void *to, unsigned int len );
#pragma aux blk_zero = \
    "cld" \
    "xor eax,eax" \
    "mov edx,ecx" \
    "shr ecx,2" \
    "rep stosd" \
    "mov ecx,edx" \
    "and ecx,3" \
    "rep stosb" \
    parm [edi] [ecx] modify exact [eax ecx edx edi];

/* every byte of the block = the low byte of value */
void blk_fill( void *to, unsigned int value, unsigned int len );
#pragma aux blk_fill = \
    "cld" \
    "mov ah,al" \
    "mov dx,ax" \
    "shl eax,16" \
    "mov ax,dx" \
    "mov edx,ecx" \
    "shr ecx,2" \
    "rep stosd" \
    "mov ecx,edx" \
    "and ecx,3" \
    "rep stosb" \
    parm [edi] [eax] [ecx] modify exact [eax ecx edx edi];

#else

static void blk_copy( void *to, const void *from, unsigned int len )
{
    unsigned char *dst = (unsigned char *)to;
    const unsigned char *src = (const unsigned char *)from;
    while ( len-- ) *dst++ = *src++;
}

static void blk_fill( void *to, unsigned int value, unsigned int len )
{
    unsigned char *dst = (unsigned char *)to;
    while ( len-- ) *dst++ = (unsigned char)value;
}

#define blk_zero( to, len )  blk_fill( to, 0, len )

#endif

#endif /* BLKMOVE_H */
