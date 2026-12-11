/*
 * RTMEM.C - the memory and string calls every native program makes
 * (RT.H).  The copies and the fills are the processor's own string
 * instructions, four bytes a turn; ES = DS in a D32 program
 * (INC\D32CRT.INC) and in a Windows test host, and the direction flag
 * is clear.
 */
#include "rt.h"

static void rep_stos( void *dst, uint32_t val, uint32_t len );
#pragma aux rep_stos =  \
    "mov  edx,ecx"      \
    "shr  ecx,2"        \
    "rep  stosd"        \
    "mov  ecx,edx"      \
    "and  ecx,3"        \
    "rep  stosb"        \
    parm [edi] [eax] [ecx] modify [ecx edx edi];

static void rep_movs( void *dst, const void *src, uint32_t len );
#pragma aux rep_movs =  \
    "mov  edx,ecx"      \
    "shr  ecx,2"        \
    "rep  movsd"        \
    "mov  ecx,edx"      \
    "and  ecx,3"        \
    "rep  movsb"        \
    parm [edi] [esi] [ecx] modify [ecx edx esi edi];

void mem_set( void *dst, int val, unsigned int len )
{
    rep_stos( dst, ((uint32_t)val & 0xFF) * 0x01010101UL, len );
}

/* forward when the destination is below the source or the two do not
   overlap; a destination inside the source is copied from the end */
void mem_cpy( void *dst, const void *src, unsigned int len )
{
    uint8_t *dcur = (uint8_t *)dst;
    const uint8_t *scur = (const uint8_t *)src;

    if ( dcur <= scur || dcur >= scur + len ) {
        rep_movs( dst, src, len );
    } else {
        dcur += len;
        scur += len;
        while ( len-- ) {
            *--dcur = *--scur;
        }
    }
}

int mem_cmp( const void *lhs, const void *rhs, unsigned int len )
{
    const uint8_t *lcur = (const uint8_t *)lhs;
    const uint8_t *rcur = (const uint8_t *)rhs;

    for ( ; len; len--, lcur++, rcur++ ) {
        if ( *lcur != *rcur ) {
            return (int)*lcur - (int)*rcur;
        }
    }
    return 0;
}

unsigned int str_len( const char *str )
{
    unsigned int len = 0;

    while ( str[len] ) {
        len++;
    }
    return len;
}

char *str_cpy( char *dst, const char *src )
{
    char *start = dst;

    while ( (*dst++ = *src++) != 0 ) {
    }
    return start;
}

/* a copy that stops short of "max" bytes including the NUL: what does
   not fit is cut, the copy is ended all the same, and 0 says it was cut */
int str_cpyn( char *dst, const char *src, unsigned int max )
{
    unsigned int len = str_len( src );

    if ( max == 0 ) {
        return 0;
    }
    if ( len + 1 > max ) {
        mem_cpy( dst, src, max - 1 );
        dst[max - 1] = 0;
        return 0;
    }
    mem_cpy( dst, src, len + 1 );
    return 1;
}

int str_catn( char *dst, const char *src, unsigned int max )
{
    unsigned int have = str_len( dst );

    if ( have >= max ) {
        return 0;
    }
    return str_cpyn( dst + have, src, max - have );
}

char *str_chr( const char *str, int ch )
{
    for ( ; *str; str++ ) {
        if ( *str == (char)ch ) {
            return (char *)str;
        }
    }
    return NULL;
}

char *str_rchr( const char *str, int ch )
{
    const char *found = NULL;

    for ( ; *str; str++ ) {
        if ( *str == (char)ch ) {
            found = str;
        }
    }
    return (char *)found;
}

int str_cmp( const char *lhs, const char *rhs )
{
    while ( *lhs && *lhs == *rhs ) {
        lhs++;
        rhs++;
    }
    return (int)(uint8_t)*lhs - (int)(uint8_t)*rhs;
}

int ch_upper( int ch )
{
    ch &= 0xFF;
    if ( ch >= 'a' && ch <= 'z' ) {
        ch -= 'a' - 'A';
    }
    return ch;
}

int str_icmp( const char *lhs, const char *rhs )
{
    int lch, rch;

    for ( ;; ) {
        lch = ch_upper( *lhs++ );
        rch = ch_upper( *rhs++ );
        if ( lch != rch ) {
            return lch - rch;
        }
        if ( lch == 0 ) {
            return 0;
        }
    }
}

int str_nicmp( const char *lhs, const char *rhs, unsigned int len )
{
    int lch, rch;

    for ( ; len; len-- ) {
        lch = ch_upper( *lhs++ );
        rch = ch_upper( *rhs++ );
        if ( lch != rch ) {
            return lch - rch;
        }
        if ( lch == 0 ) {
            return 0;
        }
    }
    return 0;
}
