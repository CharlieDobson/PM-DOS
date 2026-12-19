/*
 * RT.H - the minimal runtime the native C programs carry instead of a
 * C library: memory, strings, a heap and formatting.  One copy for every
 * program, in CMD\LIB; each program links the objects it uses:
 *
 *   rtmem.obj    the memory and string calls every program makes
 *   rtstr.obj    lower case, compares with a length, searching memory,
 *                digits read, a path cut to its end, PATH walked
 *   rtdec.obj    fmt_dec
 *   rtheap.obj   the heap: try_alloc, xfree, try_realloc
 *   rtalloc.obj  xalloc and what is built on it: for a program that
 *                supplies out_of_memory and mem_reclaim (below)
 *   rtfmt.obj    sfmt, a small printf
 *   rt64.obj     64-bit arithmetic and cluster lists (RT64.H)
 *   rttext.obj   lines of text (RTTEXT.H)
 *   rtpool.obj   pools (RTPOOL.H)
 *
 * The last three have headers of their own because their names - TEXT,
 * U64, list_add, pool_new - are other things in programs that do not
 * link those objects.
 *
 * mem_cpy copies either way round, so it is the one to use when the
 * two ranges overlap.
 */
#ifndef RT_H
#define RT_H

#include "types.h"

/* rtmem.obj */
void         mem_set( void *dst, int val, unsigned int len );
void         mem_cpy( void *dst, const void *src, unsigned int len );
int          mem_cmp( const void *lhs, const void *rhs, unsigned int len );
unsigned int str_len( const char *str );
char        *str_cpy( char *dst, const char *src );
int          str_cpyn( char *dst, const char *src, unsigned int max );  /* 0 = it did not fit: cut, ended */
int          str_catn( char *dst, const char *src, unsigned int max );  /* 0 = it did not fit: cut, ended */
char        *str_chr( const char *str, int ch );
char        *str_rchr( const char *str, int ch );
int          str_cmp( const char *lhs, const char *rhs );
int          str_icmp( const char *lhs, const char *rhs );
int          str_nicmp( const char *lhs, const char *rhs, unsigned int len );
int          ch_upper( int ch );

/* rtstr.obj */
int          ch_lower( int ch );
int          str_ncmp( const char *lhs, const char *rhs, unsigned int len );
int          str_cpy_tail( char *dst, const char *src, unsigned int max );  /* a path: its end, 0 = cut */
unsigned int dec_parse( const char *str, int *ok ); /* digits only; ok = 0 if none */
/* "needle" in "len" bytes at "hay": where, or -1.  Letters in either
   case for mem_ifind. */
int          mem_ifind( const uint8_t *hay, unsigned int len, const char *needle );
int          mem_find( const uint8_t *hay, unsigned int len, const char *needle );
/* PATH a directory at a time: "*list" starts at PATH's value ("C:\DOS;
   D:\BIN\", or NULL); each call makes "dir\name" in "out" ("max" bytes)
   from the next directory and steps "*list" past it -> 1, or -> 0 when
   there are no more.  A directory too long to take the name is passed
   over. */
int          path_next( const char **list, const char *name, char *out, unsigned int max );

/* rtdec.obj: decimal, right-aligned in at least "width" characters */
char        *fmt_dec( unsigned int val, int width, char *buf );

/* rtheap.obj: first fit over blocks bought from 48h */
void        *try_alloc( unsigned int size );  /* NULL when out of memory */
void         xfree( void *ptr );
void        *try_realloc( void *ptr, unsigned int size ); /* NULL, and ptr kept, if there is no room */
unsigned int mem_size( void *ptr );           /* what a block can hold */
/* A full array of "*cap" items made bigger, by half again and by
   "step" at the least, the first "used" items kept: the new block, or
   NULL with the old one as it was.  *cap is the new capacity. */
void        *vec_grow( void *vec, unsigned int used, unsigned int *cap,
                       unsigned int item_size, unsigned int step );
unsigned int heap_in_use( void );             /* bytes handed out and not given back */
/* What the heap asks DOS for when it has run out (a request larger
   than that is asked for as it is), and the least a free block must
   have left over to be split: 64K and 64 bytes unless the program says
   otherwise here, before its first allocation. */
void         heap_setup( unsigned int chunk, unsigned int min_split );

/* rtalloc.obj */
void        *xalloc( unsigned int size );     /* never returns NULL (exits instead) */
void        *xzalloc( unsigned int size );    /* xalloc + zero fill */
void        *vec_xgrow( void *vec, unsigned int used, unsigned int *cap,
                        unsigned int item_size, unsigned int step );   /* never NULL */
char        *str_dup( const char *str );      /* xalloc'd */
/* "C:\" + "X" -> "C:\X",  "C:\A" + "X" -> "C:\A\X", xalloc'd */
char        *path_dup( const char *dir, const char *name );

/*
 * rtfmt.obj: sfmt - printf into "buf", never more than "max" bytes with
 * the NUL.
 *
 *   %s %c %d %u %x %X %%      d, u, x and X take an unsigned long or an
 *                             int, which are the same size here
 *   %-12s %5u %04X            a width, '-' to pad on the right, '0' to
 *                             pad a number with zeroes
 *   %*s                       the width from the arguments
 *   %,u                       grouped in threes with the country's
 *                             separator (fmt_group_set)
 *
 * Returns the length written.
 */
int   __cdecl sfmt( char *buf, unsigned int max, const char *fmt, ... );
int   vfmt( char *buf, unsigned int max, const char *fmt, char *args );
void  fmt_group_set( int ch );
int   fmt_group_get( void );

/* the arguments of a function declared with "..." */
#define VA_SIZE( type )       ((sizeof( type ) + sizeof( int ) - 1) & ~(sizeof( int ) - 1))
#define VA_START( last )      ((char *)&(last) + VA_SIZE( last ))
#define VA_NEXT( args, type ) (*(type *)(((args) += VA_SIZE( type )) - VA_SIZE( type )))

/* JMP.ASM, in the program that has one: setjmp and longjmp, by other
   names so that nothing mistakes them for a library's */
typedef struct {
    uint32_t regs[6];           /* EBX ESI EDI EBP ESP EIP */
} JMPBUF;
int   __cdecl rt_setjmp( JMPBUF *buf );
void  __cdecl rt_longjmp( JMPBUF *buf, int val );

/* Supplied by the program, for rtalloc.obj and rtpool.obj.  mem_reclaim
   empties a cache and returns 1, or returns 0 when there is nothing
   left to give back; out_of_memory then says so, and when out_of_memory
   returns, xalloc ends the program with exit code 8. */
int   mem_reclaim( void );
void  out_of_memory( void );

/* supplied by the program's SYS_D32.C (or the test host's SYS_NT.C) */
void *sys_mem_alloc( unsigned int size );
void  sys_exit( int code );

#endif
