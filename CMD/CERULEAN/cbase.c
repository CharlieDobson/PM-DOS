/*
 * CBASE.C - arenas, atoms, a growing buffer, UTF-8 and numbers: see
 * CBASE.H.
 */
#include "cbase.h"
#include "atoms.h"

/* ------------------------------------------------------------------ */
/* arenas                                                              */
/* ------------------------------------------------------------------ */
typedef struct ACHUNK {
    struct ACHUNK *next;
    unsigned int   size;        /* of the bytes after this header */
    unsigned int   used;
} ACHUNK;

struct ARENA {
    ACHUNK      *chunks;        /* the newest first */
    unsigned int chunk;
    unsigned int total;
};

OOMTRAP *oom_trap;

void oom_raise( void )
{
    OOMTRAP *trap = oom_trap;

    if ( trap == NULL ) {
        out_of_memory();
        sys_exit( 8 );
    }
    oom_trap = trap->outer;
    rt_longjmp( &trap->jump, 1 );
}

/* the heap asked, and asked again for as long as a cache gives
   something back */
static void *heap_must( unsigned int size )
{
    void *block;

    for ( ;; ) {
        block = try_alloc( size );
        if ( block != NULL ) {
            return block;
        }
        if ( !mem_reclaim() ) {
            oom_raise();
        }
    }
}

ARENA *arena_new( unsigned int chunk )
{
    ARENA *arena = (ARENA *)heap_must( sizeof( ARENA ) );

    arena->chunks = NULL;
    arena->chunk = chunk < 1024 ? 1024 : chunk;
    arena->total = 0;
    return arena;
}

void *arena_alloc( ARENA *arena, unsigned int size )
{
    ACHUNK      *chunk = arena->chunks;
    unsigned int want;
    uint8_t     *block;

    if ( size > 0x7FFFFFF0UL ) {
        oom_raise();
    }
    size = (size + 3) & ~3U;
    if ( chunk == NULL || chunk->size - chunk->used < size ) {
        want = size > arena->chunk ? size : arena->chunk;
        chunk = (ACHUNK *)heap_must( sizeof( ACHUNK ) + want );
        chunk->size = want;
        chunk->used = 0;
        /* a block asked for whole goes behind the one being filled, so
           that the room left in that one is not lost */
        if ( size > arena->chunk && arena->chunks != NULL ) {
            chunk->next = arena->chunks->next;
            arena->chunks->next = chunk;
        } else {
            chunk->next = arena->chunks;
            arena->chunks = chunk;
        }
    }
    block = (uint8_t *)(chunk + 1) + chunk->used;
    chunk->used += size;
    arena->total += size;
    mem_set( block, 0, size );
    return block;
}

void *arena_copy( ARENA *arena, const void *src, unsigned int size )
{
    void *block = arena_alloc( arena, size );

    mem_cpy( block, src, size );
    return block;
}

char *arena_str( ARENA *arena, const char *text, unsigned int len )
{
    char *copy = (char *)arena_alloc( arena, len + 1 );

    mem_cpy( copy, text, len );
    copy[len] = 0;
    return copy;
}

void arena_free( ARENA *arena )
{
    ACHUNK *chunk, *next;

    if ( arena == NULL ) {
        return;
    }
    for ( chunk = arena->chunks; chunk != NULL; chunk = next ) {
        next = chunk->next;
        xfree( chunk );
    }
    xfree( arena );
}

unsigned int arena_used( const ARENA *arena )
{
    return arena->total;
}

/* ------------------------------------------------------------------ */
/* a buffer that grows                                                 */
/* ------------------------------------------------------------------ */
void buf_init( BUF *buf )
{
    buf->data = NULL;
    buf->len = 0;
    buf->cap = 0;
    buf->failed = 0;
}

int buf_room( BUF *buf, unsigned int more )
{
    unsigned int want, cap;
    uint8_t     *grown;

    if ( buf->failed ) {
        return 0;
    }
    /* one more than asked: buf_take ends the block with a NUL */
    if ( more >= 0x7FFFFFF0UL - buf->len ) {
        buf->failed = 1;
        return 0;
    }
    want = buf->len + more + 1;
    if ( want <= buf->cap ) {
        return 1;
    }
    cap = buf->cap + buf->cap / 2;
    if ( cap < want ) {
        cap = want;
    }
    if ( cap < 256 ) {
        cap = 256;
    }
    for ( ;; ) {
        grown = (uint8_t *)try_realloc( buf->data, cap );
        if ( grown != NULL ) {
            break;
        }
        if ( cap > want ) {
            cap = want;         /* ask for no more than is needed */
            continue;
        }
        if ( !mem_reclaim() ) {
            buf->failed = 1;
            return 0;
        }
    }
    buf->data = grown;
    buf->cap = cap;
    return 1;
}

int buf_put( BUF *buf, const void *src, unsigned int len )
{
    if ( !buf_room( buf, len ) ) {
        return 0;
    }
    mem_cpy( buf->data + buf->len, src, len );
    buf->len += len;
    return 1;
}

int buf_putc( BUF *buf, int ch )
{
    if ( !buf_room( buf, 1 ) ) {
        return 0;
    }
    buf->data[buf->len++] = (uint8_t)ch;
    return 1;
}

int buf_puts( BUF *buf, const char *text )
{
    return buf_put( buf, text, str_len( text ) );
}

void buf_free( BUF *buf )
{
    if ( buf->data != NULL ) {
        xfree( buf->data );
    }
    buf_init( buf );
}

uint8_t *buf_take( BUF *buf, unsigned int *len )
{
    uint8_t *data;

    if ( buf->data == NULL && !buf_room( buf, 0 ) ) {
        if ( len != NULL ) {
            *len = 0;
        }
        return NULL;
    }
    data = buf->data;
    data[buf->len] = 0;
    if ( len != NULL ) {
        *len = buf->len;
    }
    buf_init( buf );
    return data;
}

int32_t fix_round( FIX value )
{
    return value > 0x7FFF7FFFL ? 32767L : (value + 0x8000L) >> 16;
}

FIX fix_add( FIX lhs, FIX rhs )
{
    if ( rhs > 0 && lhs > 0x7FFFFFFFL - rhs ) {
        return 0x7FFFFFFFL;
    }
    if ( rhs < 0 && lhs < -0x7FFFFFFFL - rhs ) {
        return -0x7FFFFFFFL;
    }
    return lhs + rhs;
}

/* ------------------------------------------------------------------ */
/* atoms                                                               */
/* ------------------------------------------------------------------ */
#define ATOM_MAX        65535           /* names: an ATOM is sixteen bits.  Past the last, atom 0 for the rest */
#define ATOM_FIRST      4096            /* names the tables are made for: they double as they fill */
#define ATOM_LEN_MOST   255             /* bytes of one name */
#define ATOM_HASH       8192            /* a power of two */
#define ATOM_BLOCK      16384           /* the names' text is bought this much at a time */

static const char *const predefined[] = {
    "",
#define ATOM_X( name )          #name,
#define ATOM_Y( name, text )    text,
    ATOM_LIST( ATOM_X, ATOM_Y )
#undef ATOM_X
#undef ATOM_Y
};

static const char **atom_names;         /* ATOM_MAX of them */
static ATOM        *atom_chain;         /* the next atom with the same hash */
static ATOM        *atom_heads;         /* ATOM_HASH of them */
static unsigned int atom_count;
static unsigned int atom_room;          /* names the tables have room for */
static char        *atom_pool;
static unsigned int atom_pool_left;

/* the names' text is in blocks, each with where the one before it is
   in front, so that atoms_reset can give them back */
typedef struct POOLBLOCK {
    struct POOLBLOCK *before;
} POOLBLOCK;
static POOLBLOCK   *atom_blocks;

uint32_t hash_bytes( const char *text, unsigned int len )
{
    uint32_t     hash = 2166136261UL;
    unsigned int i;

    for ( i = 0; i < len; i++ ) {
        hash = (hash ^ (uint8_t)text[i]) * 16777619UL;
    }
    return hash;
}

/* A name is its bytes up to a NUL here (atom_find tells two apart by
   the NUL after them), so one with a NUL inside is no name: it would
   answer for its own first part. */
static int name_whole( const char *text, unsigned int len )
{
    unsigned int i;

    for ( i = 0; i < len; i++ ) {
        if ( text[i] == 0 ) {
            return 0;
        }
    }
    return 1;
}

/* the tables made twice as long: 0 at ATOM_MAX, or with no memory */
static int atoms_grow( void )
{
    unsigned int room = atom_room * 2 > ATOM_MAX ? ATOM_MAX : atom_room * 2;
    const char **names;
    ATOM        *chain;

    if ( atom_room >= ATOM_MAX ) {
        return 0;
    }
    names = (const char **)try_alloc( room * sizeof( char * ) );
    chain = (ATOM *)try_alloc( room * sizeof( ATOM ) );
    if ( names == NULL || chain == NULL ) {
        xfree( (void *)names );
        xfree( chain );
        return 0;
    }
    mem_cpy( (void *)names, atom_names, atom_count * sizeof( char * ) );
    mem_cpy( chain, atom_chain, atom_count * sizeof( ATOM ) );
    xfree( (void *)atom_names );
    xfree( atom_chain );
    atom_names = names;
    atom_chain = chain;
    atom_room = room;
    return 1;
}

static ATOM atom_add( const char *text, unsigned int len, uint32_t hash, int permanent )
{
    ATOM  atom;
    char *copy;

    if ( len > ATOM_LEN_MOST || !name_whole( text, len ) || (atom_count >= atom_room && !atoms_grow()) ) {
        return 0;
    }
    if ( permanent ) {
        copy = (char *)text;
    } else {
        if ( len + 1 > atom_pool_left ) {
            POOLBLOCK *block = (POOLBLOCK *)try_alloc( sizeof( POOLBLOCK ) + ATOM_BLOCK );

            if ( block == NULL ) {
                return 0;
            }
            block->before = atom_blocks;
            atom_blocks = block;
            atom_pool = (char *)(block + 1);
            atom_pool_left = ATOM_BLOCK;
        }
        copy = atom_pool;
        mem_cpy( copy, text, len );
        copy[len] = 0;
        atom_pool += len + 1;
        atom_pool_left -= len + 1;
    }
    atom = (ATOM)atom_count++;
    atom_names[atom] = copy;
    atom_chain[atom] = atom_heads[hash & (ATOM_HASH - 1)];
    atom_heads[hash & (ATOM_HASH - 1)] = atom;
    return atom;
}

void atoms_init( void )
{
    atom_room = ATOM_FIRST;
    atom_names = (const char **)xzalloc( atom_room * sizeof( char * ) );
    atom_chain = (ATOM *)xzalloc( atom_room * sizeof( ATOM ) );
    atom_heads = (ATOM *)xzalloc( ATOM_HASH * sizeof( ATOM ) );
    atom_blocks = NULL;
    atoms_reset();
}

void atoms_reset( void )
{
    unsigned int i;

    while ( atom_blocks != NULL ) {
        POOLBLOCK *before = atom_blocks->before;

        xfree( atom_blocks );
        atom_blocks = before;
    }
    atom_pool = NULL;
    atom_pool_left = 0;
    mem_set( atom_heads, 0, ATOM_HASH * sizeof( ATOM ) );
    atom_count = 0;
    for ( i = 0; i < A_PREDEFINED; i++ ) {
        unsigned int len = str_len( predefined[i] );

        atom_add( predefined[i], len, hash_bytes( predefined[i], len ), 1 );
    }
}

ATOM atom_find( const char *text, unsigned int len )
{
    uint32_t hash = hash_bytes( text, len );
    ATOM     atom;

    if ( len == 0 || len > ATOM_LEN_MOST || !name_whole( text, len ) ) {
        return 0;
    }
    for ( atom = atom_heads[hash & (ATOM_HASH - 1)]; atom != 0; atom = atom_chain[atom] ) {
        const char *name = atom_names[atom];

        if ( mem_cmp( name, text, len ) == 0 && name[len] == 0 ) {
            return atom;
        }
    }
    return 0;
}

ATOM atom_get( const char *text, unsigned int len )
{
    ATOM atom = atom_find( text, len );

    if ( atom == 0 && len != 0 ) {
        atom = atom_add( text, len, hash_bytes( text, len ), 0 );
    }
    return atom;
}

ATOM atom_lower( const char *text, unsigned int len )
{
    char         lower[64];
    unsigned int i;

    if ( len > sizeof( lower ) ) {
        len = sizeof( lower );
    }
    for ( i = 0; i < len; i++ ) {
        lower[i] = (char)ch_lower( (uint8_t)text[i] );
    }
    return atom_get( lower, len );
}

const char *atom_text( ATOM atom )
{
    return atom < atom_count ? atom_names[atom] : "";
}

/* ------------------------------------------------------------------ */
/* characters                                                          */
/* ------------------------------------------------------------------ */
int hex_val( int ch )
{
    if ( ch >= '0' && ch <= '9' ) {
        return ch - '0';
    }
    ch |= 0x20;
    if ( ch >= 'a' && ch <= 'f' ) {
        return ch - 'a' + 10;
    }
    return -1;
}

/* Windows-1252's 80h to 9Fh; the rest of it is Latin-1, which is
   Unicode's first 256 */
static const uint16_t cp1252_high[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178
};

char *try_dupn( const char *text, unsigned int len )
{
    char *copy = (char *)try_alloc( len + 1 );

    if ( copy ) {
        mem_cpy( copy, text, len );
        copy[len] = 0;
    }
    return copy;
}

char *try_dup( const char *text )
{
    return try_dupn( text, str_len( text ) );
}

uint32_t cp1252_to_unicode( int byte )
{
    byte &= 0xFF;
    return byte >= 0x80 && byte <= 0x9F ? cp1252_high[byte - 0x80] : (uint32_t)byte;
}

uint32_t utf8_next( const char **pos, const char *end )
{
    const uint8_t *text = (const uint8_t *)*pos;
    const uint8_t *stop = (const uint8_t *)end;
    uint32_t       code, least;
    int            more, i;

    code = *text;
    if ( code < 0x80 ) {
        *pos = (const char *)(text + 1);
        return code;
    }
    if ( code >= 0xC2 && code <= 0xDF ) {
        more = 1;
        least = 0x80;
        code &= 0x1F;
    } else if ( code >= 0xE0 && code <= 0xEF ) {
        more = 2;
        least = 0x800;
        code &= 0x0F;
    } else if ( code >= 0xF0 && code <= 0xF4 ) {
        more = 3;
        least = 0x10000UL;
        code &= 0x07;
    } else {
        *pos = (const char *)(text + 1);
        return cp1252_to_unicode( (int)code );
    }
    if ( stop - text <= more ) {
        *pos = (const char *)(text + 1);
        return cp1252_to_unicode( *text );
    }
    for ( i = 1; i <= more; i++ ) {
        if ( (text[i] & 0xC0) != 0x80 ) {
            *pos = (const char *)(text + 1);
            return cp1252_to_unicode( *text );
        }
        code = (code << 6) | (text[i] & 0x3F);
    }
    if ( code < least || code > 0x10FFFFUL || (code >= 0xD800 && code <= 0xDFFF) ) {
        *pos = (const char *)(text + 1);
        return 0xFFFD;
    }
    *pos = (const char *)(text + more + 1);
    return code;
}

int utf8_put( char *out, uint32_t code )
{
    if ( code < 0x80 ) {
        out[0] = (char)code;
        return 1;
    }
    if ( code < 0x800 ) {
        out[0] = (char)(0xC0 | (code >> 6));
        out[1] = (char)(0x80 | (code & 0x3F));
        return 2;
    }
    if ( code >= 0xD800 && code <= 0xDFFF ) {
        code = 0xFFFD;          /* half of a pair is no character */
    }
    if ( code < 0x10000UL ) {
        out[0] = (char)(0xE0 | (code >> 12));
        out[1] = (char)(0x80 | ((code >> 6) & 0x3F));
        out[2] = (char)(0x80 | (code & 0x3F));
        return 3;
    }
    if ( code > 0x10FFFFUL ) {
        code = 0xFFFD;
        return utf8_put( out, code );
    }
    out[0] = (char)(0xF0 | (code >> 18));
    out[1] = (char)(0x80 | ((code >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((code >> 6) & 0x3F));
    out[3] = (char)(0x80 | (code & 0x3F));
    return 4;
}

unsigned int utf8_fit( const char *text, unsigned int len, unsigned int most )
{
    if ( len <= most ) {
        return len;
    }
    /* back to the first byte of the character the cut falls in */
    while ( most > 0 && ((uint8_t)text[most] & 0xC0) == 0x80 ) {
        most--;
    }
    return most;
}

unsigned int utf8_count( const char *text, unsigned int len )
{
    const char  *end = text + len;
    unsigned int count = 0;

    while ( text < end ) {
        utf8_next( &text, end );
        count++;
    }
    return count;
}

int str_ieq( const char *lhs, const char *rhs )
{
    return str_icmp( lhs, rhs ) == 0;
}

int strn_ieq( const char *lhs, unsigned int len, const char *word )
{
    unsigned int i;

    for ( i = 0; i < len; i++ ) {
        if ( word[i] == 0 || ch_lower( (uint8_t)lhs[i] ) != ch_lower( (uint8_t)word[i] ) ) {
            return 0;
        }
    }
    return word[len] == 0;
}

int strn_eq( const char *lhs, unsigned int len, const char *word )
{
    unsigned int i;

    for ( i = 0; i < len; i++ ) {
        if ( word[i] == 0 || lhs[i] != word[i] ) {
            return 0;
        }
    }
    return word[len] == 0;
}

/* ------------------------------------------------------------------ */
/* numbers                                                             */
/* ------------------------------------------------------------------ */

/* a * b / c without signs: FFFFFFFFh when the answer does not fit, so
   the DIV below never sees a quotient it cannot hold */
uint32_t umuldiv( uint32_t lhs, uint32_t rhs, uint32_t div );
#pragma aux umuldiv =       \
    "mul edx"               \
    "cmp edx, ebx"          \
    "jae short toobig"      \
    "div ebx"               \
    "jmp short done"        \
    "toobig: mov eax, -1"   \
    "done:"                 \
    parm [eax] [edx] [ebx] value [eax] modify [edx];

int32_t muldiv( int32_t lhs, int32_t rhs, int32_t div )
{
    int      negative = (lhs < 0) ^ (rhs < 0) ^ (div < 0);
    uint32_t left = lhs < 0 ? 0UL - (uint32_t)lhs : (uint32_t)lhs;
    uint32_t right = rhs < 0 ? 0UL - (uint32_t)rhs : (uint32_t)rhs;
    uint32_t below = div < 0 ? 0UL - (uint32_t)div : (uint32_t)div;
    uint32_t size;

    if ( below == 0 ) {
        return 0;
    }
    size = umuldiv( left, right, below );
    if ( size > 0x7FFFFFFFUL ) {
        size = 0x7FFFFFFFUL;
    }
    return negative ? -(int32_t)size : (int32_t)size;
}

FIX fix_parse( const char **pos, const char *end )
{
    const char *text = *pos;
    uint32_t    whole = 0, frac = 0, scale = 1;
    int         negative = 0, digits = 0, exponent = 0, exp_neg = 0;
    FIX         value;

    if ( text < end && (*text == '+' || *text == '-') ) {
        negative = *text == '-';
        text++;
    }
    while ( text < end && IS_DIGIT( *text ) ) {
        if ( whole < 100000UL ) {
            whole = whole * 10 + (uint32_t)(*text - '0');
        }
        text++;
        digits++;
    }
    if ( text + 1 < end && *text == '.' && IS_DIGIT( text[1] ) ) {
        text++;
        while ( text < end && IS_DIGIT( *text ) ) {
            if ( scale < 100000UL ) {
                frac = frac * 10 + (uint32_t)(*text - '0');
                scale *= 10;
            }
            text++;
            digits++;
        }
    }
    if ( digits == 0 ) {
        return 0;
    }
    /* an exponent only when digits follow it: "1em" is one em */
    if ( text < end && (*text == 'e' || *text == 'E') ) {
        const char *mark = text + 1;

        if ( mark < end && (*mark == '+' || *mark == '-') ) {
            exp_neg = *mark == '-';
            mark++;
        }
        if ( mark < end && IS_DIGIT( *mark ) ) {
            while ( mark < end && IS_DIGIT( *mark ) ) {
                if ( exponent < 100 ) {
                    exponent = exponent * 10 + (*mark - '0');
                }
                mark++;
            }
            text = mark;
        }
    }
    if ( whole > 32767 ) {
        whole = 32767;
        frac = 0;
    }
    value = (FIX)(whole << 16) + (FIX)muldiv( (int32_t)frac, FIX_ONE, (int32_t)scale );
    while ( exponent > 0 ) {
        if ( exp_neg ) {
            value /= 10;
        } else if ( value > 0x7FFFFFFFL / 10 ) {
            value = 0x7FFFFFFFL;
        } else {
            value *= 10;
        }
        exponent--;
    }
    *pos = text;
    return negative ? -value : value;
}
