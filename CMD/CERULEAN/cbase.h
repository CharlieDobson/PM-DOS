/*
 * CBASE.H - what every part of Cerulean stands on: memory that is
 * given back all at once, names turned into numbers, a buffer that
 * grows, UTF-8, and arithmetic that needs no floating point.
 *
 * MEMORY.  A page is thousands of small things - nodes, rules, boxes -
 * that all go when the page goes, so they come out of an ARENA: blocks
 * of the heap handed out from the front and freed together.  Nothing
 * taken from an arena is freed on its own.
 *
 * WHEN THERE IS NO MEMORY an arena does not return NULL.  It asks
 * mem_reclaim for the caches (CERULEAN.C's), and if that is not
 * enough it leaves through the trap the caller set: a page is built
 * between oom_enter and oom_leave, and whoever built it frees the
 * page's arenas and says the page was too big.  With no trap set the
 * program ends, as xalloc ends it.
 *
 * The things that are NOT a page's - a file coming in from the
 * network, a picture's pixels - use the heap directly (try_alloc, a
 * BUF) and are told when there is no room.
 */
#ifndef CBASE_H
#define CBASE_H

#include "rt.h"

/* ------------------------------------------------------------------ */
/* arenas                                                              */
/* ------------------------------------------------------------------ */
typedef struct ARENA ARENA;

ARENA *arena_new( unsigned int chunk );         /* "chunk": what it asks the heap for at a time */
void  *arena_alloc( ARENA *arena, unsigned int size );  /* zeroed, on a 4-byte boundary, never NULL */
void  *arena_copy( ARENA *arena, const void *src, unsigned int size );
char  *arena_str( ARENA *arena, const char *text, unsigned int len );  /* the bytes and a NUL */
void   arena_free( ARENA *arena );              /* NULL is allowed */
unsigned int arena_used( const ARENA *arena );  /* bytes handed out */

/* the way out when memory runs out: oom_enter returns 0 now and 1 when
   an allocation failed somewhere below - the stack is then the
   caller's again and the trap is the one from before */
typedef struct OOMTRAP {
    JMPBUF          jump;
    struct OOMTRAP *outer;
} OOMTRAP;

extern OOMTRAP *oom_trap;

#define oom_enter( trap )   ((trap)->outer = oom_trap, oom_trap = (trap), rt_setjmp( &(trap)->jump ))
#define oom_leave( trap )   (oom_trap = (trap)->outer)
void   oom_raise( void );                       /* what a failed allocation calls; does not return */

/* ------------------------------------------------------------------ */
/* a buffer that grows, on the heap                                    */
/* ------------------------------------------------------------------ */
typedef struct {
    uint8_t     *data;
    unsigned int len, cap;
    int          failed;        /* 1: no memory at some point - what is here is cut short */
} BUF;

void  buf_init( BUF *buf );
int   buf_room( BUF *buf, unsigned int more );  /* 1: "more" bytes can be added */
int   buf_put( BUF *buf, const void *src, unsigned int len );
int   buf_putc( BUF *buf, int ch );
int   buf_puts( BUF *buf, const char *text );
void  buf_free( BUF *buf );
uint8_t *buf_take( BUF *buf, unsigned int *len );   /* the block is the caller's now (xfree); NUL after it */

/* a copy of a string on the heap for the caller to xfree; NULL when
   there is no memory (str_dup ends the program then) */
char *try_dup( const char *text );
char *try_dupn( const char *text, unsigned int len );

/* ------------------------------------------------------------------ */
/* atoms: a name is a number                                           */
/*                                                                     */
/* Tag names, attribute names, classes and ids are compared all the    */
/* time, so each becomes a small number once.  The names Cerulean      */
/* knows have fixed numbers (ATOMS.H).  Names are kept as they are     */
/* given: whoever wants HTML's names in lower case lowers them first.  */
/* ------------------------------------------------------------------ */
typedef uint16_t ATOM;

void  atoms_init( void );
/* Every name that was not built in is forgotten, and its memory given
   back.  Only when nothing holds an atom: no page, no sheet, no style. */
void  atoms_reset( void );
ATOM  atom_get( const char *text, unsigned int len );   /* made if new; 0 when the table is full */
ATOM  atom_find( const char *text, unsigned int len );  /* 0 when there is none */
ATOM  atom_lower( const char *text, unsigned int len ); /* atom_get of the name in lower case */
const char *atom_text( ATOM atom );

/* ------------------------------------------------------------------ */
/* characters                                                          */
/* ------------------------------------------------------------------ */
#define IS_SPACE( ch )  ((ch) == ' ' || (ch) == '\t' || (ch) == '\n' || (ch) == '\r' || (ch) == '\f')
#define IS_DIGIT( ch )  ((ch) >= '0' && (ch) <= '9')
#define IS_ALPHA( ch )  ((((ch) | 0x20) >= 'a') && (((ch) | 0x20) <= 'z'))
#define IS_ALNUM( ch )  (IS_ALPHA( ch ) || IS_DIGIT( ch ))

int   hex_val( int ch );                        /* 0 to 15, or -1 */

/* One character of UTF-8 at *pos (below "end"), and *pos past it.  A
   byte that is not UTF-8 is taken as the Windows-1252 character it
   would be, which is what a page that lied about its encoding meant. */
uint32_t utf8_next( const char **pos, const char *end );
int      utf8_put( char *out, uint32_t code );  /* -> bytes written, 1 to 4 */
unsigned int utf8_count( const char *text, unsigned int len );  /* characters */
/* "len" bytes held to "most" without cutting a character in two -> how many */
unsigned int utf8_fit( const char *text, unsigned int len, unsigned int most );
uint32_t cp1252_to_unicode( int byte );         /* 80h-9Fh are the extras */

int   str_ieq( const char *lhs, const char *rhs );      /* the same but for case (ASCII) */
int   strn_ieq( const char *lhs, unsigned int len, const char *word );  /* "len" bytes are the word */
int   strn_eq( const char *lhs, unsigned int len, const char *word );
uint32_t hash_bytes( const char *text, unsigned int len );

/* ------------------------------------------------------------------ */
/* arithmetic                                                          */
/* ------------------------------------------------------------------ */

/* a * b / c with the product held in 64 bits.  The numbers come from
   pages, so nothing here can fault: an answer too big for 32 bits is
   the biggest there is, and a division by 0 gives 0. */
int32_t muldiv( int32_t lhs, int32_t rhs, int32_t div );

/* numbers with a fraction are 16.16 */
typedef int32_t FIX;
#define FIX_ONE         0x10000L
#define FIX_INT( val )  ((FIX)(val) << 16)
#define FIX_ROUND( val ) fix_round( val )
/* to the nearest whole number, and a sum, neither of which wraps: a
   number at the top of its range (muldiv stops there) stays there */
int32_t fix_round( FIX value );
FIX     fix_add( FIX lhs, FIX rhs );
#define fix_mul( lhs, rhs )  muldiv( (lhs), (rhs), FIX_ONE )
#define fix_div( lhs, rhs )  muldiv( (lhs), FIX_ONE, (rhs) )

/* digits with an optional sign, fraction and exponent at *pos, as CSS
   and HTML write numbers -> 16.16, held to what 16.16 can hold; *pos
   past them.  0 and *pos unmoved when there is no number. */
FIX   fix_parse( const char **pos, const char *end );

#define MIN( lhs, rhs ) ((lhs) < (rhs) ? (lhs) : (rhs))
#define MAX( lhs, rhs ) ((lhs) > (rhs) ? (lhs) : (rhs))

#endif
