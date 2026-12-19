/*
 * XFMT.C - what F_DOCX.C and F_ODT.C have in common (XFMT.H says what).
 */
#include "xfmt.h"
#include "sys.h"

/* PW_PEAK: ZIPHOST.EXE's build, which reports the most heap a file took */
#ifdef PW_PEAK
extern unsigned int pw_peak_heap; /* F_DOCX.C's */
#define PEAK()  if ( heap_in_use() > pw_peak_heap ) { pw_peak_heap = heap_in_use(); }
#else
#define PEAK()
#endif

/* ------------------------------------------------------------------ */
/* properties                                                          */
/* ------------------------------------------------------------------ */

void xchp_over( XCHP *dst, const XCHP *src, int toggle )
{
    if ( src->set & XC_FONT ) {
        dst->font = src->font;
    }
    if ( src->set & XC_SIZE ) {
        dst->size = src->size;
    }
    if ( src->set & XC_COLOR ) {
        dst->color = src->color;
    }
    if ( src->set & XC_HILITE ) {
        dst->hilite = src->hilite;
    }
    if ( src->set & XC_UNDER ) {
        dst->under = src->under;
    }
    if ( src->set & XC_VERT ) {
        dst->vert = src->vert;
    }
    dst->set |= src->set;
    if ( toggle ) {
        dst->tog ^= src->tog & src->tog_set;
    } else {
        dst->tog = (uint16_t)((dst->tog & ~src->tog_set) | (src->tog & src->tog_set));
    }
    dst->tog_set |= src->tog_set;
}

void xchp_chp( const XCHP *from, CHP *chp )
{
    chp->font = from->font;
    chp->size = from->size;
    chp->flags = (uint16_t)((from->tog & CF_TOGGLES) | from->under | from->vert);
    chp->hilite = from->hilite;
    chp->spare = 0;
    chp->color = from->color;
}

void xf_tabs_keep( WTAB **keep, uint8_t *count, const WTAB *tabs, int ntabs, int *nomem )
{
    WTAB *fresh = NULL;

    if ( ntabs > 0 ) {
        fresh = (WTAB *)try_alloc( (unsigned int)ntabs * sizeof( WTAB ) );
        if ( fresh == NULL ) {
            *nomem = 1;
            ntabs = 0;
        } else {
            mem_cpy( fresh, tabs, (unsigned int)ntabs * sizeof( WTAB ) );
        }
    }
    xfree( *keep );
    *keep = fresh;
    *count = (uint8_t)ntabs;
}

/* ------------------------------------------------------------------ */
/* reading                                                             */
/* ------------------------------------------------------------------ */

int xf_pool_start( XPOOL *pool )
{
    pool->text = (char *)try_alloc( 2048 );
    if ( pool->text == NULL ) {
        return 0;
    }
    pool->text[0] = 0;
    pool->len = 1;
    pool->cap = 2048;
    return 1;
}

unsigned int xf_pool_add( XPOOL *pool, const char *text, int *nomem )
{
    char *fresh;
    unsigned int len, want, at;

    if ( text == NULL ) {
        return 0;
    }
    len = str_len( text );
    if ( len == 0 || len > 0x00FFFFFFUL || pool->len > 0x3FFFFFFFUL ) {
        return 0;
    }
    if ( len + 1 > pool->cap - pool->len ) {
        want = pool->cap * 2;
        while ( want - pool->len < len + 1 ) {
            want *= 2;
        }
        fresh = (char *)try_realloc( pool->text, want );
        if ( fresh == NULL ) {
            *nomem = 1;
            return 0;
        }
        pool->text = fresh;
        pool->cap = want;
    }
    at = pool->len;
    mem_cpy( pool->text + at, text, len + 1 );
    pool->len += len + 1;
    return at;
}

XML *xf_xml( const uint8_t *data, uint32_t len, const XSPACE *spaces, unsigned int count, int *nomem )
{
    XML *xml = xml_open( data, len );
    unsigned int index;

    if ( xml == NULL ) {
        *nomem = 1;
        return NULL;
    }
    for ( index = 0; index < count; index++ ) {
        if ( !xml_ns( xml, spaces[index].uri, spaces[index].id ) ) {
            *nomem = 1;
            xml_close( xml );
            return NULL;
        }
    }
    return xml;
}

int xf_int( const char *text, int *out )
{
    int value = 0;
    int minus = 0, digits = 0;

    if ( text == NULL ) {
        return 0;
    }
    if ( *text == '-' || *text == '+' ) {
        minus = *text++ == '-';
    }
    for ( ; *text >= '0' && *text <= '9'; text++, digits++ ) {
        if ( value < 100000000L ) {
            value = value * 10 + (*text - '0');
        }
    }
    *out = minus ? -value : value;
    return digits != 0;
}

int xf_sniff( const uint8_t *data, uint32_t len )
{
    if ( len >= 8 && mem_cmp( data, "\x89PNG\r\n\x1A\n", 8 ) == 0 ) {
        return IMG_PNG;
    }
    if ( len >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF ) {
        return IMG_JPEG;
    }
    if ( len >= 6 && mem_cmp( data, "GIF8", 4 ) == 0 ) {
        return IMG_GIF;
    }
    if ( len >= 14 && data[0] == 'B' && data[1] == 'M' ) {
        return IMG_BMP;
    }
    if ( len >= 8 && (mem_cmp( data, "II*\0", 4 ) == 0 || mem_cmp( data, "MM\0*", 4 ) == 0) ) {
        return IMG_TIFF;
    }
    if ( len >= 44 && LE32( data ) == 1 && mem_cmp( data + 40, " EMF", 4 ) == 0 ) {
        return IMG_EMF;
    }
    if ( len >= 22 && (LE32( data ) == 0x9AC6CDD7UL || (LE16( data ) <= 2 && LE16( data + 2 ) == 9 &&
                                                          (LE16( data + 4 ) & 0xFEFF) == 0x0200)) ) {
        return IMG_WMF;
    }
    return IMG_UNKNOWN;
}

WPARA *xf_last_para( const STORY *story )
{
    return story->count ? story->para[story->count - 1] : NULL;
}

/* ------------------------------------------------------------------ */
/* writing                                                             */
/* ------------------------------------------------------------------ */

int xf_drain( OUT *part, ZIPW *zipw, int all )
{
    uint8_t *data;
    uint32_t len = out_tell( part ), size;
    int ok = 1;

    if ( out_error( part ) ) {
        return 0;
    }
    if ( len == 0 || (!all && len < DRAIN_AT) ) {
        return 1;
    }
    data = out_data( part, &size );
    if ( !zipw_write( zipw, data, len ) ) {
        ok = 0;
    }
    out_seek( part, 0 );
    PEAK();
    return ok;
}

int xf_grid_add( int *grid, int count, int pos )
{
    int at, move;

    for ( at = 0; at < count && grid[at] < pos; at++ ) {
    }
    if ( (at < count && grid[at] == pos) || count > MAX_GRIDW ) {
        return count;
    }
    for ( move = count; move > at; move-- ) {
        grid[move] = grid[move - 1];
    }
    grid[at] = pos;
    return count + 1;
}

int xf_grid_at( const int *grid, int count, int pos )
{
    int at = 0;

    while ( at + 1 < count && grid[at + 1] <= pos ) {
        at++;
    }
    return at;
}

uint16_t xf_under( uint16_t flags )
{
    return (uint16_t)(flags & CF_DUNDER ? CF_DUNDER : flags & CF_WUNDER ? CF_WUNDER : flags & CF_UNDER);
}

uint16_t xf_vert( uint16_t flags )
{
    return (uint16_t)(flags & CF_SUPER ? CF_SUPER : flags & CF_SUB);
}
