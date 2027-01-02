/*
 * PAGE.C - a page from its address to what is drawn (PAGE.H).
 *
 * THE ORDER OF THINGS.  The page's bytes come (FETCH.C) and are made a
 * tree (HTML.C).  The tree names style sheets - <link>, <style>, and
 * the sheets those import - and every one of them has to be here
 * before anything is drawn, or the page would jump about as they came.
 * Then the styles are worked out (STYLE.C), which says what fonts the
 * page wants of those its sheets offer; those are waited for a few
 * seconds, and the boxes are made (LAYOUT.C).  Pictures come when they
 * come: one whose size the page did not give makes the boxes be laid
 * out again, and those are held back a little so that twenty pictures
 * arriving together cost one layout and not twenty.
 *
 * WHEN THERE IS NO MEMORY for a tree, the styles or the boxes, what
 * was started is freed and the page is one that says so.  Nothing here
 * ends the program.
 *
 * A PICTURE'S FILE is kept until its pixels have been made, and a
 * small one after that; a file that has been let go is asked for again
 * when its pixels are wanted at another size - the cache has it
 * (CACHE.C), so that is a read from the disk.
 */
#include "page.h"
#include "forms.h"
#include "cssint.h"
#include "url.h"
#include "charset.h"
#include "image.h"
#include "woff.h"
#include "net.h"
#include "disp.h"

#define SLOTS_MOST      (SHEETS_MAX - 2)
#define IMPORT_DEPTH    4
#define FONTS_MOST      12
#define FONT_WAIT       300             /* hundredths: how long a page waits for its fonts */
#define PICTURES_MOST   2000
#define KEEP_SMALL      16384           /* a picture's file this small is kept after its pixels are made */
#define BYTES_MOST      0x200000UL      /* pictures' files held, in all */
#define IDLE_SHEETS     6               /* sheets kept that no page uses now */
#define TILE_LEAST      64              /* a background that repeats is drawn in pieces this big at least */
#define RETRY_AFTER     500             /* hundredths before pixels that found no memory are tried again */

/* a sheet that pages share */
typedef struct SHARED {
    struct SHARED *next;
    char          *url;
    uint32_t       hash;        /* of the bytes it was read from... */
    unsigned int   len;         /* ...and how many */
    SHEET         *sheet;
    int            refs;
    uint32_t       used;
} SHARED;

/* one of a page's sheets, in the order the cascade takes them */
typedef struct SHEETSLOT {
    struct SHEETSLOT *next;
    char             *url;      /* NULL for a <style>'s */
    FETCH            *fetch;
    SHEET            *sheet;    /* NULL: not here yet, or it could not be had */
    ARENA            *arena;    /* a <style>'s own */
    SHARED           *shared;
    MEDIA            *media;    /* when it counts; NULL for always */
    struct SHEETSLOT *from;     /* the sheet that imported it */
    int               depth;
} SHEETSLOT;

typedef struct WEBFONT {
    struct WEBFONT *next;
    char           *url;
    const char     *family;     /* in its sheet's arena */
    int             bold, italic;
    FETCH          *fetch;
} WEBFONT;

/* a picture's pixels at one size */
typedef struct SIZED {
    struct SIZED *next;
    int           w, h, tiled;
    PIXMAP       *map;          /* NULL: they could not be made */
    int           refused;      /* ...and never will be */
    uint32_t      tried;
    uint32_t      drawn;        /* the drawing they were last part of */
} SIZED;

typedef struct PICTURE {
    struct PICTURE *next;
    char           *url;
    uint32_t        hash;
    FETCH          *fetch;
    uint8_t        *data;       /* its file, while that is kept */
    unsigned int    len;
    int             width, height;      /* its own size; 0 until that is known */
    int             failed;     /* it cannot be had */
    SIZED          *sizes;
} PICTURE;

static PAGE        *pages;
static SHARED      *shared_sheets;
static unsigned int pix_held, pix_most = 8192UL * 1024UL, bytes_held;
static uint32_t     paint_tick;
static PICTURE     *busy_picture;       /* the one whose file is being read: not to be reclaimed */
static char        *carried;            /* a heap block held across something that may leave through the trap */

/* ------------------------------------------------------------------ */
/* small things                                                        */
/* ------------------------------------------------------------------ */
static void put_escaped( BUF *out, const char *text, unsigned int len )
{
    unsigned int at;

    for ( at = 0; at < len; at++ ) {
        switch ( text[at] ) {
        case '<':   buf_puts( out, "&lt;" ); break;
        case '>':   buf_puts( out, "&gt;" ); break;
        case '&':   buf_puts( out, "&amp;" ); break;
        case '"':   buf_puts( out, "&quot;" ); break;
        default:    buf_putc( out, text[at] ); break;
        }
    }
}

/* is "word" one of the words of "list", whatever its case? */
static int has_word( const char *list, const char *word )
{
    unsigned int len = str_len( word );

    while ( *list != 0 ) {
        const char *start;

        while ( IS_SPACE( *list ) ) {
            list++;
        }
        start = list;
        while ( *list != 0 && !IS_SPACE( *list ) ) {
            list++;
        }
        if ( (unsigned int)(list - start) == len && str_nicmp( start, word, len ) == 0 ) {
            return 1;
        }
    }
    return 0;
}

/* May what is at "from" have "url" fetched for it?  A file of this
   computer is for a page that is a file itself: a site gets nothing
   read off the disks. */
static int fetchable( const char *url, const char *from )
{
    int scheme = url_scheme( url );

    if ( scheme == US_FILE ) {
        return url_scheme( from ) == US_FILE;
    }
    return scheme == US_HTTP || scheme == US_HTTPS || scheme == US_DATA;
}

static int fetch_over( const FETCH *fetch )
{
    return fetch->state == FS_DONE || fetch->state == FS_FAILED;
}

/* ------------------------------------------------------------------ */
/* sheets that pages share                                             */
/* ------------------------------------------------------------------ */
static void shared_free( SHARED *item )
{
    SHARED **link;

    for ( link = &shared_sheets; *link != NULL; link = &(*link)->next ) {
        if ( *link == item ) {
            *link = item->next;
            break;
        }
    }
    sheet_free( item->sheet );
    xfree( item->url );
    xfree( item );
}

/* the idle ones beyond "keep", the least lately used first: how many went */
static int shared_trim( int keep )
{
    int went = 0;

    for ( ;; ) {
        SHARED *item, *oldest = NULL;
        int     idle = 0;

        for ( item = shared_sheets; item != NULL; item = item->next ) {
            if ( item->refs == 0 ) {
                idle++;
                if ( oldest == NULL || net_since( item->used ) > net_since( oldest->used ) ) {
                    oldest = item;
                }
            }
        }
        if ( idle <= keep ) {
            return went;
        }
        shared_free( oldest );
        went++;
    }
}

static void shared_release( SHARED *item )
{
    if ( item != NULL && item->refs > 0 ) {
        item->refs--;
        item->used = net_clock();
        shared_trim( IDLE_SHEETS );
    }
}

/* Addresses in a sheet are against the sheet's own, and a style knows
   only the page's: the background pictures' are made whole here, once.
   A rule list's declarations are shared by its selectors, so one may
   be met again - whole by then, and passed over. */
static void rebase_rules( SHEET *sheet, RULE *rule, const char *base )
{
    for ( ; rule != NULL; rule = rule->next ) {
        DECL        *decls = (DECL *)rule->decls;
        unsigned int index;

        for ( index = 0; index < rule->ndecls; index++ ) {
            const char *ref = (const char *)decls[index].value.ptr;

            if ( decls[index].prop != P_BACKGROUND_IMAGE || decls[index].type != VT_URL || ref == NULL ||
                 url_scheme( ref ) != US_NONE ) {
                continue;
            }
            carried = url_resolve( base, ref );
            if ( carried != NULL ) {
                decls[index].value.ptr = arena_str( sheet->arena, carried, str_len( carried ) );
                xfree( carried );
                carried = NULL;
            }
        }
    }
}

/* a sheet from its text; NULL when there is no memory for it */
static SHEET *parse_sheet( const char *text, unsigned int len, const char *base, ARENA **arena )
{
    OOMTRAP      trap;
    SHEET       *sheet;
    unsigned int index;

    *arena = NULL;
    if ( oom_enter( &trap ) ) {
        arena_free( *arena );
        *arena = NULL;
        xfree( carried );
        carried = NULL;
        return NULL;
    }
    sheet = sheet_parse( text, len, arena );
    if ( base != NULL ) {
        for ( index = 0; index < SHEET_HASH; index++ ) {
            rebase_rules( sheet, sheet->by_id[index], base );
            rebase_rules( sheet, sheet->by_class[index], base );
            rebase_rules( sheet, sheet->by_attr[index], base );
            rebase_rules( sheet, sheet->by_tag[index], base );
        }
        rebase_rules( sheet, sheet->any, base );
    }
    oom_leave( &trap );
    return sheet;
}

/* the shared sheet for what a fetch brought: the one already read from
   the same bytes, or a new one; NULL when it cannot be read */
static SHARED *shared_for( const FETCH *fetch )
{
    uint32_t     hash = hash_bytes( (const char *)fetch->body.data, fetch->body.len );
    SHARED      *item;
    ARENA       *arena;
    char        *text;
    unsigned int len;

    for ( item = shared_sheets; item != NULL; item = item->next ) {
        if ( item->hash == hash && item->len == fetch->body.len && str_cmp( item->url, fetch->url ) == 0 ) {
            return item;
        }
    }
    item = (SHARED *)try_alloc( sizeof( SHARED ) );
    if ( item == NULL ) {
        return NULL;
    }
    mem_set( item, 0, sizeof( SHARED ) );
    item->url = try_dup( fetch->url );
    text = charset_decode( fetch->body.data, fetch->body.len, fetch->charset[0] ? fetch->charset : NULL, CK_CSS, &len );
    if ( item->url != NULL && text != NULL ) {
        item->sheet = parse_sheet( text, len, item->url, &arena );
    }
    xfree( text );
    if ( item->sheet == NULL ) {
        xfree( item->url );
        xfree( item );
        return NULL;
    }
    item->hash = hash;
    item->len = fetch->body.len;
    item->used = net_clock();
    item->next = shared_sheets;
    shared_sheets = item;
    return item;
}

/* ------------------------------------------------------------------ */
/* a page's sheets                                                     */
/* ------------------------------------------------------------------ */
static unsigned int slot_count( const PAGE *page )
{
    const SHEETSLOT *slot;
    unsigned int     count = 0;

    for ( slot = page->slots; slot != NULL; slot = slot->next ) {
        count++;
    }
    return count;
}

static SHEETSLOT *slot_new( void )
{
    SHEETSLOT *slot = (SHEETSLOT *)try_alloc( sizeof( SHEETSLOT ) );

    if ( slot != NULL ) {
        mem_set( slot, 0, sizeof( SHEETSLOT ) );
    }
    return slot;
}

static void slot_append( PAGE *page, SHEETSLOT *slot )
{
    SHEETSLOT **link;

    for ( link = &page->slots; *link != NULL; link = &(*link)->next ) {
    }
    *link = slot;
}

static void slots_free( PAGE *page )
{
    SHEETSLOT *slot;

    while ( (slot = page->slots) != NULL ) {
        page->slots = slot->next;
        fetch_free( slot->fetch );
        shared_release( slot->shared );
        arena_free( slot->arena );
        xfree( slot->url );
        xfree( slot );
    }
}

/* does the sheet count for the window as it is? */
static int slot_holds( const PAGE *page, SHEETSLOT *slot )
{
    for ( ; slot != NULL; slot = slot->from ) {
        if ( slot->media != NULL && !media_holds( slot->media, page->view_w, page->view_h ) ) {
            return 0;
        }
    }
    return 1;
}

/* The sheets a sheet imports come before it, in the order it names
   them.  "base" is what their addresses are against. */
static void slot_imports( PAGE *page, SHEETSLOT *slot, const char *base )
{
    SHEETSLOT **link = &page->slots;
    IMPORT     *import;

    while ( *link != NULL && *link != slot ) {
        link = &(*link)->next;
    }
    if ( *link == NULL || page->stopped ) {
        return;
    }
    for ( import = slot->sheet->imports; import != NULL; import = import->next ) {
        SHEETSLOT *other, *fresh;
        char      *whole;

        if ( slot->depth >= IMPORT_DEPTH || slot_count( page ) >= SLOTS_MOST ) {
            return;
        }
        whole = url_resolve( base, import->url );
        if ( whole == NULL ) {
            return;
        }
        for ( other = page->slots; other != NULL; other = other->next ) {
            if ( other->url != NULL && str_cmp( other->url, whole ) == 0 ) {
                break;
            }
        }
        fresh = other == NULL && fetchable( whole, page->url ) ? slot_new() : NULL;
        if ( fresh == NULL ) {
            xfree( whole );
            continue;
        }
        fresh->url = whole;
        fresh->media = import->media;
        fresh->from = slot;
        fresh->depth = slot->depth + 1;
        fresh->fetch = fetch_get( whole, base, FF_STYLE | page->flags, fresh );
        fresh->next = slot;
        *link = fresh;
        link = &fresh->next;
    }
}

/* a <link>'s or an import's bytes have come, or will not */
static void slot_arrived( PAGE *page, SHEETSLOT *slot )
{
    FETCH *fetch = slot->fetch;

    slot->fetch = NULL;
    if ( fetch->state == FS_DONE && fetch->status < 400 && str_cmp( fetch->mime, "text/html" ) != 0 ) {
        slot->shared = shared_for( fetch );
        if ( slot->shared != NULL ) {
            slot->shared->refs++;
            slot->sheet = slot->shared->sheet;
            slot_imports( page, slot, slot->shared->url );
        }
    }
    fetch_free( fetch );
}

static MEDIA *media_attr( PAGE *page, const NODE *node )
{
    const char *text = node_attr( node, A_media );

    if ( text == NULL || text[0] == 0 ) {
        return NULL;
    }
    return css_parse_media( page->doc_arena, text, str_len( text ), NULL );
}

static int css_type( const NODE *node )
{
    const char *type = node_attr( node, A_type );

    return type == NULL || type[0] == 0 || str_nicmp( type, "text/css", 8 ) == 0;
}

static void link_sheet( PAGE *page, const NODE *node )
{
    const char *rel = node_attr( node, A_rel ), *href = node_attr( node, A_href );
    MEDIA      *media;
    SHEETSLOT  *slot;
    char       *whole;

    if ( rel == NULL || href == NULL || href[0] == 0 || !has_word( rel, "stylesheet" ) || has_word( rel, "alternate" ) ||
         !css_type( node ) || node_has_attr( node, A_disabled ) || slot_count( page ) >= SLOTS_MOST ) {
        return;
    }
    media = media_attr( page, node );
    whole = url_resolve( page->base, href );
    if ( whole == NULL ) {
        return;
    }
    slot = fetchable( whole, page->url ) ? slot_new() : NULL;
    if ( slot == NULL ) {
        xfree( whole );
        return;
    }
    slot->url = whole;
    slot->media = media;
    slot->fetch = fetch_get( whole, page->url, FF_STYLE | page->flags, slot );
    slot_append( page, slot );
}

static void style_sheet( PAGE *page, const NODE *node )
{
    MEDIA     *media;
    SHEETSLOT *slot;
    BUF        inner;

    if ( !css_type( node ) || slot_count( page ) >= SLOTS_MOST ) {
        return;
    }
    media = media_attr( page, node );
    slot = slot_new();
    if ( slot == NULL ) {
        return;
    }
    slot->media = media;
    slot_append( page, slot );
    buf_init( &inner );
    node_text( node, &inner );
    if ( !inner.failed && inner.len > 0 ) {
        slot->sheet = parse_sheet( (const char *)inner.data, inner.len, NULL, &slot->arena );
    }
    buf_free( &inner );
    if ( slot->sheet != NULL ) {
        slot_imports( page, slot, page->base );
    }
}

/* ------------------------------------------------------------------ */
/* pictures                                                            */
/* ------------------------------------------------------------------ */
static void sized_free( SIZED *sized )
{
    if ( sized->map != NULL ) {
        pix_held -= pixmap_bytes( sized->map );
        pixmap_free( sized->map );
    }
    xfree( sized );
}

static void picture_unsize( PICTURE *picture )
{
    SIZED *sized;

    while ( (sized = picture->sizes) != NULL ) {
        picture->sizes = sized->next;
        sized_free( sized );
    }
}

static void picture_unfile( PICTURE *picture )
{
    if ( picture->data != NULL ) {
        bytes_held -= picture->len;
        xfree( picture->data );
        picture->data = NULL;
        picture->len = 0;
    }
}

static void pictures_free( PAGE *page )
{
    PICTURE *picture;

    while ( (picture = page->pictures) != NULL ) {
        page->pictures = picture->next;
        fetch_free( picture->fetch );
        picture_unsize( picture );
        picture_unfile( picture );
        xfree( picture->url );
        xfree( picture );
    }
    page->npictures = 0;
    page->waiting = 0;
    mem_set( page->recent, 0, sizeof( page->recent ) );
}

/* files held beyond what is allowed go, the biggest first; "keep" stays */
static void bytes_trim( const PICTURE *keep )
{
    while ( bytes_held > BYTES_MOST ) {
        PAGE    *page;
        PICTURE *picture, *biggest = NULL;

        for ( page = pages; page != NULL; page = page->next ) {
            for ( picture = page->pictures; picture != NULL; picture = picture->next ) {
                if ( picture->data != NULL && picture != keep && picture != busy_picture &&
                     (biggest == NULL || picture->len > biggest->len) ) {
                    biggest = picture;
                }
            }
        }
        if ( biggest == NULL ) {
            return;
        }
        picture_unfile( biggest );
    }
}

/* pixels held beyond what is allowed go, the least lately drawn first;
   what the drawing now going on has used stays */
static void pix_trim( void )
{
    while ( pix_held > pix_most ) {
        PAGE    *page;
        PICTURE *picture, *owner = NULL;
        SIZED   *sized, *oldest = NULL, **link;

        for ( page = pages; page != NULL; page = page->next ) {
            for ( picture = page->pictures; picture != NULL; picture = picture->next ) {
                for ( sized = picture->sizes; sized != NULL; sized = sized->next ) {
                    if ( sized->map != NULL && sized->drawn != paint_tick &&
                         (oldest == NULL || paint_tick - sized->drawn > paint_tick - oldest->drawn) ) {
                        oldest = sized;
                        owner = picture;
                    }
                }
            }
        }
        if ( oldest == NULL ) {
            return;
        }
        for ( link = &owner->sizes; *link != oldest; link = &(*link)->next ) {
        }
        *link = oldest->next;
        sized_free( oldest );
    }
}

static void picture_fetch( PAGE *page, PICTURE *picture, int flags )
{
    /* a page that was stopped sends for nothing new; a file it had
       once is still read again from the cache */
    if ( picture->fetch != NULL || (page->stopped && !(flags & FF_HISTORY)) ) {
        return;
    }
    picture->fetch = fetch_get( picture->url, page->url, FF_IMAGE | flags, picture );
    if ( picture->fetch != NULL ) {
        page->waiting++;
    } else if ( picture->width == 0 ) {
        picture->failed = 1;
    }
}

/* the page's picture for an address as the page or a sheet wrote it;
   it is asked for if it is new.  NULL when it cannot be one. */
static PICTURE *picture_get( PAGE *page, const char *ref )
{
    char    *whole = url_resolve( page->base, ref );
    PICTURE *picture;
    uint32_t hash;

    if ( whole == NULL ) {
        return NULL;
    }
    hash = hash_bytes( whole, str_len( whole ) );
    for ( picture = page->pictures; picture != NULL; picture = picture->next ) {
        if ( picture->hash == hash && str_cmp( picture->url, whole ) == 0 ) {
            xfree( whole );
            return picture;
        }
    }
    picture = page->npictures < PICTURES_MOST && fetchable( whole, page->url ) ? (PICTURE *)try_alloc( sizeof( PICTURE ) ) : NULL;
    if ( picture == NULL ) {
        xfree( whole );
        return NULL;
    }
    mem_set( picture, 0, sizeof( PICTURE ) );
    picture->url = whole;
    picture->hash = hash;
    picture->next = page->pictures;
    page->pictures = picture;
    page->npictures++;
    picture_fetch( page, picture, page->flags );
    return picture;
}

/* The pixels of a picture at a size, made if they are not there; NULL
   when they cannot be had now. */
static PIXMAP *picture_map( PAGE *page, PICTURE *picture, int w, int h )
{
    SIZED   *sized, **link;
    PIXMAP  *map;
    uint32_t area = (uint32_t)w * (uint32_t)h;
    int      refused = 0;

    for ( link = &picture->sizes; (sized = *link) != NULL; link = &sized->next ) {
        if ( sized->w != w || sized->h != h || sized->tiled ) {
            continue;
        }
        if ( sized->map != NULL && sized->map->colors == gfx_colors ) {
            sized->drawn = paint_tick;
            return sized->map;
        }
        if ( sized->map == NULL && (sized->refused || net_since( sized->tried ) < RETRY_AFTER) ) {
            return NULL;
        }
        *link = sized->next;            /* for another screen, or worth another try */
        sized_free( sized );
        break;
    }
    if ( picture->failed || area == 0 || area > pix_most ) {
        return NULL;
    }
    if ( picture->data == NULL ) {
        picture_fetch( page, picture, FF_HISTORY );
        return NULL;
    }
    sized = (SIZED *)try_alloc( sizeof( SIZED ) );
    if ( sized == NULL ) {
        return NULL;
    }
    busy_picture = picture;
    map = image_decode( picture->data, picture->len, w, h, gfx_colors, &refused );
    busy_picture = NULL;
    mem_set( sized, 0, sizeof( SIZED ) );
    sized->w = w;
    sized->h = h;
    sized->map = map;
    sized->refused = refused;
    sized->tried = net_clock();
    sized->drawn = paint_tick;
    sized->next = picture->sizes;
    picture->sizes = sized;
    if ( map != NULL ) {
        pix_held += pixmap_bytes( map );
        pix_trim();
        if ( picture->len > KEEP_SMALL ) {
            picture_unfile( picture );
        }
    }
    return map;
}

/* A picture at its own size, repeated until it is TILE_LEAST pixels
   each way: what a background that repeats is drawn with, so that a
   pattern of two pixels by two is not drawn a hundred thousand times. */
static PIXMAP *picture_tiles( PAGE *page, PICTURE *picture )
{
    int          across = picture->width >= TILE_LEAST ? 1 : (TILE_LEAST + picture->width - 1) / picture->width;
    int          down = picture->height >= TILE_LEAST ? 1 : (TILE_LEAST + picture->height - 1) / picture->height;
    int          w = picture->width * across, h = picture->height * down, row, col;
    SIZED       *sized;
    PIXMAP      *plain, *map;
    unsigned int area = (unsigned int)w * (unsigned int)h;

    if ( across == 1 && down == 1 ) {
        return picture_map( page, picture, w, h );
    }
    for ( sized = picture->sizes; sized != NULL; sized = sized->next ) {
        if ( sized->tiled && sized->map != NULL && sized->map->colors == gfx_colors ) {
            sized->drawn = paint_tick;
            return sized->map;
        }
    }
    plain = picture_map( page, picture, picture->width, picture->height );
    if ( plain == NULL ) {
        return NULL;
    }
    /* one of this picture's for another screen is replaced */
    for ( sized = picture->sizes; sized != NULL; sized = sized->next ) {
        if ( sized->tiled ) {
            break;
        }
    }
    if ( sized == NULL ) {
        sized = (SIZED *)try_alloc( sizeof( SIZED ) );
        if ( sized == NULL ) {
            return NULL;
        }
        mem_set( sized, 0, sizeof( SIZED ) );
        sized->tiled = 1;
        sized->next = picture->sizes;
        picture->sizes = sized;
    } else if ( sized->map != NULL ) {
        pix_held -= pixmap_bytes( sized->map );
        pixmap_free( sized->map );
        sized->map = NULL;
    }
    sized->w = w;
    sized->h = h;
    map = (PIXMAP *)try_alloc( sizeof( PIXMAP ) );
    if ( map == NULL ) {
        return NULL;
    }
    mem_set( map, 0, sizeof( PIXMAP ) );
    map->width = w;
    map->height = h;
    map->colors = plain->colors;
    map->pixels = (uint8_t *)try_alloc( area );
    map->alpha = plain->alpha != NULL ? (uint8_t *)try_alloc( area ) : NULL;
    if ( map->pixels == NULL || (plain->alpha != NULL && map->alpha == NULL) ) {
        pixmap_free( map );
        return NULL;
    }
    for ( row = 0; row < h; row++ ) {
        unsigned int from = (unsigned int)(row % picture->height) * (unsigned int)picture->width;
        unsigned int to = (unsigned int)row * (unsigned int)w;

        for ( col = 0; col < across; col++ ) {
            mem_cpy( map->pixels + to + (unsigned int)(col * picture->width), plain->pixels + from,
                     (unsigned int)picture->width );
            if ( map->alpha != NULL ) {
                mem_cpy( map->alpha + to + (unsigned int)(col * picture->width), plain->alpha + from,
                         (unsigned int)picture->width );
            }
        }
    }
    sized->map = map;
    sized->drawn = paint_tick;
    pix_held += pixmap_bytes( map );
    pix_trim();
    return map;
}

void *picture_for( void *owner, NODE *node, int32_t *width, int32_t *height )
{
    PICTURE *picture = owner != NULL && node->tag == A_img ? (PICTURE *)node->control : NULL;

    *width = picture != NULL ? picture->width : 0;
    *height = picture != NULL ? picture->height : 0;
    return picture;
}

int picture_draw( void *owner, void *image, int x, int y, int w, int h, int x0, int y0, int x1, int y1 )
{
    PAGE    *page = (PAGE *)owner;
    PICTURE *picture = (PICTURE *)image;
    PIXMAP  *map;

    if ( page == NULL || picture == NULL || picture->width <= 0 || w <= 0 || h <= 0 || w > IMAGE_MAX_SIDE ||
         h > IMAGE_MAX_SIDE ) {
        return 0;
    }
    if ( x > x1 || y > y1 || x + w <= x0 || y + h <= y0 ) {
        return 1;                       /* none of it shows */
    }
    map = picture_map( page, picture, w, h );
    if ( map == NULL ) {
        return 0;
    }
    pixmap_draw( map, x, y, x0, y0, x1, y1 );
    return 1;
}

void backdrop_draw( void *owner, const STYLE *style, int x, int y, int w, int h, int x0, int y0, int x1, int y1 )
{
    PAGE        *page = (PAGE *)owner;
    PICTURE     *picture = NULL;
    PIXMAP      *map;
    unsigned int slot;
    int          across = style->background_repeat == KW_repeat || style->background_repeat == KW_repeat_x;
    int          down = style->background_repeat == KW_repeat || style->background_repeat == KW_repeat_y;
    int          left, top, step_x, step_y, tile_x, tile_y, off;

    if ( page == NULL || style->background_image == NULL ) {
        return;
    }
    for ( slot = 0; slot < 8; slot++ ) {
        if ( page->recent[slot].ref == style->background_image ) {
            picture = page->recent[slot].picture;
            break;
        }
    }
    if ( slot == 8 ) {
        picture = picture_get( page, style->background_image );
        for ( slot = 7; slot > 0; slot-- ) {
            page->recent[slot] = page->recent[slot - 1];
        }
        page->recent[0].ref = style->background_image;
        page->recent[0].picture = picture;
    }
    if ( picture == NULL || picture->width <= 0 ) {
        return;
    }
    left = x + (int)clen_px( &style->background_x, (int32_t)w - picture->width );
    top = y + (int)clen_px( &style->background_y, (int32_t)h - picture->height );
    map = across && down ? picture_tiles( page, picture )
                         : picture_map( page, picture, picture->width, picture->height );
    if ( map == NULL ) {
        return;
    }
    step_x = map->width;
    step_y = map->height;
    if ( across ) {
        off = (x0 - left) % step_x;
        left = x0 - (off < 0 ? off + step_x : off);
    } else {
        x0 = MAX( x0, left );
        x1 = MIN( x1, left + picture->width - 1 );
    }
    if ( down ) {
        off = (y0 - top) % step_y;
        top = y0 - (off < 0 ? off + step_y : off);
    } else {
        y0 = MAX( y0, top );
        y1 = MIN( y1, top + picture->height - 1 );
    }
    for ( tile_y = top; tile_y <= y1; tile_y += step_y ) {
        for ( tile_x = left; tile_x <= x1; tile_x += step_x ) {
            pixmap_draw( map, tile_x, tile_y, x0, y0, x1, y1 );
            if ( !across ) {
                break;
            }
        }
        if ( !down ) {
            break;
        }
    }
}

/* A picture's size has become known.  1 when a box's size hangs on it,
   so that the page has to be laid out again; a box whose size the page
   gave is only told which picture it shows. */
static int picture_moves( PAGE *page, PICTURE *picture )
{
    NODE *node;
    int   moves = 0;

    if ( page->doc == NULL || page->lay.arena == NULL ) {
        return 0;
    }
    for ( node = page->doc->root; node != NULL; node = node_after( node, page->doc->root ) ) {
        if ( node->type == NODE_ELEMENT && node->tag == A_img && node->control == picture && node->box != NULL &&
             node->style != NULL ) {
            const STYLE *style = node->style;

            if ( style->width.kind == L_LEN && style->width.pct == 0 && style->height.kind == L_LEN &&
                 style->height.pct == 0 ) {
                node->box->u.obj.image = picture;
                node->box->u.obj.natural_w = picture->width;
                node->box->u.obj.natural_h = picture->height;
            } else {
                moves = 1;
            }
        }
    }
    return moves;
}

static int pictures_poll( PAGE *page )
{
    PICTURE *picture;
    int      changes = 0;

    for ( picture = page->pictures; picture != NULL; picture = picture->next ) {
        FETCH *fetch = picture->fetch;
        int    width = 0, height = 0;

        if ( fetch == NULL || !fetch_over( fetch ) ) {
            continue;
        }
        picture->fetch = NULL;
        page->waiting--;
        if ( fetch->state == FS_DONE && fetch->status < 400 && picture->data == NULL &&
             image_info( fetch->body.data, fetch->body.len, &width, &height ) != IK_NONE && width > 0 && height > 0 &&
             width <= IMAGE_MAX_SIDE && height <= IMAGE_MAX_SIDE ) {
            int fresh = picture->width != width || picture->height != height;

            if ( fresh ) {
                picture_unsize( picture );
            }
            picture->width = width;
            picture->height = height;
            picture->failed = 0;
            picture->data = buf_take( &fetch->body, &picture->len );
            if ( picture->data != NULL ) {
                bytes_held += picture->len;
                bytes_trim( picture );
            } else {
                picture->len = 0;
            }
            if ( fresh && picture_moves( page, picture ) ) {
                page->stale = 1;
            }
            changes |= PG_PAINT;
        } else if ( picture->data == NULL ) {
            picture->failed = 1;
        }
        fetch_free( fetch );
    }
    return changes;
}

/* ------------------------------------------------------------------ */
/* fonts the sheets offer                                              */
/* ------------------------------------------------------------------ */
static void fonts_free( PAGE *page )
{
    WEBFONT *font;

    while ( (font = page->fonts) != NULL ) {
        page->fonts = font->next;
        fetch_free( font->fetch );
        xfree( font->url );
        xfree( font );
    }
}

static int names_family( const STYLE *style, const char *family, const char **last )
{
    const char *name;

    if ( style == NULL || style->inh->fonts == NULL || style->inh->fonts == *last ) {
        return 0;
    }
    *last = style->inh->fonts;
    for ( name = style->inh->fonts; *name != 0; name += str_len( name ) + 1 ) {
        if ( str_cmp( name, family ) == 0 ) {
            return 1;
        }
    }
    return 0;
}

/* does anything on the page ask for the family? */
static int family_used( const PAGE *page, const char *family )
{
    const char *last = NULL;
    NODE       *node;

    for ( node = page->doc->root; node != NULL; node = node_after( node, page->doc->root ) ) {
        if ( node->type == NODE_ELEMENT &&
             (names_family( node->style, family, &last ) || names_family( node->before, family, &last ) ||
              names_family( node->after, family, &last )) ) {
            return 1;
        }
    }
    return 0;
}

/* From an @font-face's "src" - "url( a.woff2 ) format( 'woff2' ),
   url( a.woff ) format( 'woff' )" - the address of the first file of a
   kind that can be read, whole; NULL for none. */
static char *face_source( const char *src, const char *base )
{
    const char *pos = src, *end = src + str_len( src );

    while ( pos < end ) {
        const char *stop = css_find( pos, end, "," ), *entry = css_skip( pos, stop );

        pos = stop < end ? stop + 1 : end;
        if ( stop - entry > 4 && str_nicmp( entry, "url(", 4 ) == 0 ) {
            const char *start = entry + 4, *close = css_find( start, stop, ")" ), *fin = close, *after;
            int         good;

            after = css_skip( close < stop ? close + 1 : stop, stop );
            start = css_skip( start, close );
            while ( fin > start && IS_SPACE( fin[-1] ) ) {
                fin--;
            }
            if ( fin - start >= 2 && (*start == '"' || *start == '\'') && fin[-1] == *start ) {
                start++;
                fin--;
            }
            if ( fin <= start ) {
                continue;
            }
            if ( stop - after > 7 && str_nicmp( after, "format(", 7 ) == 0 ) {
                const char *kind = css_skip( after + 7, stop );

                if ( kind < stop && (*kind == '"' || *kind == '\'') ) {
                    kind++;
                }
                good = (stop - kind >= 4 && str_nicmp( kind, "woff", 4 ) == 0 && (stop - kind == 4 || kind[4] != '2')) ||
                       (stop - kind >= 8 && (str_nicmp( kind, "truetype", 8 ) == 0 || str_nicmp( kind, "opentype", 8 ) == 0));
            } else {
                /* nothing says what it is: anything but the kinds a name gives away */
                const char *tail = start;

                while ( tail < fin && *tail != '?' && *tail != '#' ) {
                    tail++;
                }
                good = !(tail - start >= 6 && str_nicmp( tail - 6, ".woff2", 6 ) == 0) &&
                       !(tail - start >= 4 && (str_nicmp( tail - 4, ".eot", 4 ) == 0 || str_nicmp( tail - 4, ".svg", 4 ) == 0));
            }
            if ( good ) {
                char *ref = try_dupn( start, (unsigned int)(fin - start) ), *whole;

                if ( ref == NULL ) {
                    return NULL;
                }
                whole = url_resolve( base, ref );
                xfree( ref );
                if ( whole != NULL && fetchable( whole, base ) ) {
                    return whole;
                }
                xfree( whole );
            }
        }
    }
    return NULL;
}

/* the fonts the page's styles ask for, of those its sheets offer, are
   sent for */
static void fonts_wanted( PAGE *page )
{
    SHEETSLOT   *slot;
    unsigned int count = 0;

    if ( page->doc == NULL || page->fonts != NULL || page->stopped ) {
        return;
    }
    for ( slot = page->slots; slot != NULL; slot = slot->next ) {
        const FONTFACE *face, *asked = NULL;
        const char     *base = slot->shared != NULL ? slot->shared->url : page->base;
        int             used = 0;

        if ( slot->sheet == NULL ) {
            continue;
        }
        for ( face = slot->sheet->faces; face != NULL && count < FONTS_MOST; face = face->next ) {
            WEBFONT *font;
            char    *whole;

            if ( asked == NULL || str_cmp( asked->family, face->family ) != 0 ) {
                used = family_used( page, face->family );
                asked = face;
            }
            if ( !used ) {
                continue;
            }
            whole = face_source( face->src, base );
            font = whole != NULL ? (WEBFONT *)try_alloc( sizeof( WEBFONT ) ) : NULL;
            if ( font == NULL ) {
                xfree( whole );
                continue;
            }
            mem_set( font, 0, sizeof( WEBFONT ) );
            font->url = whole;
            font->family = face->family;
            font->bold = face->bold;
            font->italic = face->italic;
            font->fetch = fetch_get( whole, base, FF_STYLE | (page->flags & FF_RELOAD), font );
            font->next = page->fonts;
            page->fonts = font;
            count++;
        }
    }
}

/* fonts that have come are taken in: how many are still on the way,
   and *came is set when one was added */
static unsigned int fonts_poll( PAGE *page, int *came )
{
    WEBFONT     *font;
    unsigned int pending = 0;

    for ( font = page->fonts; font != NULL; font = font->next ) {
        FETCH       *fetch = font->fetch;
        uint8_t     *plain = NULL;
        unsigned int len = 0;

        if ( fetch == NULL ) {
            continue;
        }
        if ( !fetch_over( fetch ) ) {
            pending++;
            continue;
        }
        font->fetch = NULL;
        if ( fetch->state == FS_DONE && fetch->status < 400 && fetch->body.len >= 12 ) {
            const uint8_t *data = fetch->body.data;

            if ( woff_is( data, fetch->body.len ) ) {
                plain = woff_unpack( data, fetch->body.len, &len );
            } else if ( mem_cmp( data, "\0\1\0\0", 4 ) == 0 || mem_cmp( data, "true", 4 ) == 0 ||
                        mem_cmp( data, "OTTO", 4 ) == 0 ) {
                plain = buf_take( &fetch->body, &len );
            }
        }
        fetch_free( fetch );
        /* the bytes are FONT.C's from here, whether it can draw with them or not */
        if ( plain != NULL && font_add( page, font->family, font->bold, font->italic, plain, len ) ) {
            *came = 1;
        }
    }
    return pending;
}

/* ------------------------------------------------------------------ */
/* the tree, the styles, the boxes                                     */
/* ------------------------------------------------------------------ */
static void nodes_forget( PAGE *page, int styles )
{
    NODE *node;

    if ( page->doc == NULL ) {
        return;
    }
    for ( node = page->doc->root; node != NULL; node = node_after( node, page->doc->root ) ) {
        node->box = NULL;
        if ( styles ) {
            node->style = node->before = node->after = NULL;
        }
    }
}

static void boxes_drop( PAGE *page )
{
    arena_free( page->lay.arena );
    mem_set( &page->lay, 0, sizeof( LAYOUT ) );
    page->lay.canvas = 0xFFFFFF;
    nodes_forget( page, 0 );
}

static void styles_drop( PAGE *page )
{
    boxes_drop( page );
    font_forget();              /* the styles' lists of font names go with the arena */
    arena_free( page->styler.arena );
    mem_set( &page->styler, 0, sizeof( STYLER ) );
    mem_set( page->recent, 0, sizeof( page->recent ) );
    nodes_forget( page, 1 );
}

/* everything a page is made of but its address */
static void page_empty( PAGE *page )
{
    styles_drop( page );
    fonts_free( page );
    font_drop( page );
    slots_free( page );
    pictures_free( page );
    forms_free( &page->controls );      /* before the nodes they belong to */
    page->focus = NULL;
    arena_free( page->doc_arena );
    page->doc_arena = NULL;
    page->doc = NULL;
}

static int parse_into( PAGE *page, const char *text, unsigned int len )
{
    OOMTRAP trap;

    page->doc = NULL;
    page->doc_arena = NULL;
    if ( oom_enter( &trap ) ) {
        arena_free( page->doc_arena );
        page->doc_arena = NULL;
        page->doc = NULL;
        return 0;
    }
    page->doc = html_parse( text, len, &page->doc_arena );
    oom_leave( &trap );
    return 1;
}

static int page_style( PAGE *page )
{
    OOMTRAP    trap;
    SHEETSLOT *slot;

    styles_drop( page );
    if ( page->doc == NULL ) {
        return 1;
    }
    page->styler.doc = page->doc;
    page->styler.width = page->view_w;
    page->styler.height = page->view_h;
    page->styler.match.target = page->target;
    for ( slot = page->slots; slot != NULL; slot = slot->next ) {
        if ( slot->sheet != NULL && page->styler.nsheets < SHEETS_MAX && slot_holds( page, slot ) ) {
            page->styler.sheets[page->styler.nsheets++] = slot->sheet;
        }
    }
    if ( oom_enter( &trap ) ) {
        styles_drop( page );
        return 0;
    }
    style_document( &page->styler );
    oom_leave( &trap );
    return 1;
}

static int page_boxes( PAGE *page )
{
    OOMTRAP  trap;
    uint32_t start = net_clock();

    boxes_drop( page );
    page->stale = 0;
    if ( page->doc == NULL || page->styler.arena == NULL ) {
        return 1;
    }
    page->lay.doc = page->doc;
    page->lay.owner = page;
    page->lay.view_w = page->view_w;
    page->lay.view_h = page->view_h;
    if ( oom_enter( &trap ) ) {
        boxes_drop( page );
        return 0;
    }
    layout_document( &page->lay );
    oom_leave( &trap );
    page->laid_at = net_clock();
    page->laid_took = net_since( start );
    return 1;
}

/* the page becomes one that says something of Cerulean's own */
static void message_page( PAGE *page, const char *heading, const char *text )
{
    BUF html;

    page_empty( page );
    page->failed = 1;
    buf_init( &html );
    buf_puts( &html, "<html><head><title>" );
    put_escaped( &html, heading, str_len( heading ) );
    buf_puts( &html, "</title></head><body><h2>" );
    put_escaped( &html, heading, str_len( heading ) );
    buf_puts( &html, "</h2><p>" );
    put_escaped( &html, text, str_len( text ) );
    buf_puts( &html, "</p><p><small>" );
    if ( page->url != NULL && url_scheme( page->url ) != US_DATA ) {
        put_escaped( &html, page->url, str_len( page->url ) );
    }
    buf_puts( &html, "</small></p></body></html>" );
    if ( !html.failed ) {
        parse_into( page, (const char *)html.data, html.len );
    }
    buf_free( &html );
}

static void no_memory_page( PAGE *page )
{
    if ( page->failed ) {
        page_empty( page );             /* not even for saying so */
        return;
    }
    pages_reclaim();
    font_reclaim();
    message_page( page, "This page cannot be shown", "There is not enough memory to show this page." );
}

/* styles and, with "boxes", the layout: when memory runs out the
   caches are given back and it is tried again, and after that the page
   is one that says so */
static void page_make( PAGE *page, int boxes )
{
    int round;

    for ( round = 0; round < 3; round++ ) {
        if ( (boxes == 2 || page_style( page )) && (!boxes || page_boxes( page )) ) {
            return;
        }
        if ( round == 0 ) {
            pages_reclaim();
            font_reclaim();
        } else if ( round == 1 ) {
            no_memory_page( page );
        }
        if ( boxes == 2 ) {
            boxes = 1;                  /* the styles went with the caches or the page */
        }
    }
    styles_drop( page );
}

/* what the page's own bytes are */
enum { DK_HTML, DK_TEXT, DK_IMAGE, DK_FILE };

static int kind_of( const FETCH *fetch )
{
    const char    *mime = fetch->mime;
    const uint8_t *data = fetch->body.data;
    unsigned int   len = fetch->body.len, at;
    int            width, height;

    if ( str_cmp( mime, "text/html" ) == 0 || str_cmp( mime, "application/xhtml+xml" ) == 0 ) {
        return DK_HTML;
    }
    if ( image_info( data, len, &width, &height ) != IK_NONE ) {
        return DK_IMAGE;
    }
    if ( str_nicmp( mime, "text/", 5 ) == 0 || str_cmp( mime, "application/json" ) == 0 ||
         str_cmp( mime, "application/javascript" ) == 0 || str_cmp( mime, "application/xml" ) == 0 ) {
        return DK_TEXT;
    }
    if ( mime[0] != 0 ) {
        return DK_FILE;
    }
    /* nobody said: a tag in front is a page; bytes no text has are a file */
    for ( at = 0; at < len && IS_SPACE( data[at] ); at++ ) {
    }
    if ( at < len && data[at] == '<' ) {
        return DK_HTML;
    }
    for ( at = 0; at < len && at < 512; at++ ) {
        if ( data[at] == 0 ) {
            return DK_FILE;
        }
    }
    return DK_TEXT;
}

static void set_address( PAGE *page, const char *url )
{
    char *copy = try_dup( url ), *base = try_dup( url );
    char  part[256];

    if ( copy == NULL || base == NULL ) {
        xfree( copy );
        xfree( base );
        return;
    }
    xfree( page->url );
    xfree( page->base );
    xfree( page->target );
    page->url = copy;
    page->base = base;
    page->target = url_fragment( url, part, sizeof( part ) ) ? try_dup( part ) : NULL;
}

/* the sheets and the pictures the tree names are sent for */
static void collect( PAGE *page )
{
    OOMTRAP trap;
    NODE   *node;

    if ( page->doc == NULL ) {
        return;
    }
    if ( page->doc->base != NULL ) {
        char *whole = url_resolve( page->url, page->doc->base );

        if ( whole != NULL ) {
            xfree( page->base );
            page->base = whole;
        }
    }
    if ( oom_enter( &trap ) ) {
        return;                         /* with the sheets there are so far */
    }
    node = page->doc->root;
    while ( node != NULL ) {
        if ( node->type == NODE_ELEMENT ) {
            if ( node->tag == A_template ) {
                node = node_skip( node, page->doc->root );
                continue;
            }
            if ( node->tag == A_link ) {
                link_sheet( page, node );
            } else if ( node->tag == A_style ) {
                style_sheet( page, node );
            } else if ( node->tag == A_img ) {
                const char *src = node_attr( node, A_src );

                if ( src != NULL && src[0] != 0 ) {
                    node->control = picture_get( page, src );
                }
            }
        }
        node = node_after( node, page->doc->root );
    }
    oom_leave( &trap );
}

/* the page's own bytes have come, or will not: the tree */
static void document_from( PAGE *page )
{
    FETCH       *fetch = page->fetch;
    char         text[200], *decoded;
    const char  *label = fetch->charset[0] ? fetch->charset : NULL;
    unsigned int len = 0;
    int          kind, made = 0;
    BUF          html;

    set_address( page, fetch->url );
    if ( fetch->state == FS_FAILED ) {
        fetch_error_text( fetch, text, sizeof( text ) );
        fetch_free( fetch );
        page->fetch = NULL;
        message_page( page, "This page cannot be shown", text );
        page->state = PS_STYLES;
        return;
    }
    if ( fetch->body.len == 0 && fetch->status >= 400 ) {
        fetch_host( fetch, text, 100 );
        sfmt( text + str_len( text ), 60, " answered with error %d.", fetch->status );
        fetch_free( fetch );
        page->fetch = NULL;
        message_page( page, "This page cannot be shown", text );
        page->state = PS_STYLES;
        return;
    }
    kind = fetch->body.len == 0 ? DK_HTML : kind_of( fetch );
    if ( kind == DK_FILE ) {
        page->state = PS_FILE;
        return;
    }
    buf_init( &html );
    switch ( kind ) {
    case DK_HTML:
        decoded = charset_decode( fetch->body.data, fetch->body.len, label, CK_HTML, &len );
        made = decoded != NULL && parse_into( page, decoded, len );
        xfree( decoded );
        break;
    case DK_TEXT:
        decoded = charset_decode( fetch->body.data, fetch->body.len, label, CK_PLAIN, &len );
        buf_puts( &html, "<html><head><title>" );
        put_escaped( &html, fetch->url, str_len( fetch->url ) );
        buf_puts( &html, "</title></head><body><pre>\n" );
        if ( decoded != NULL ) {
            put_escaped( &html, decoded, len );
        }
        buf_puts( &html, "</pre></body></html>" );
        made = decoded != NULL && !html.failed && parse_into( page, (const char *)html.data, html.len );
        xfree( decoded );
        break;
    default:
        buf_puts( &html, "<html><head><title>" );
        put_escaped( &html, fetch->url, str_len( fetch->url ) );
        buf_puts( &html, "</title></head><body><img src=\"" );
        put_escaped( &html, fetch->url, str_len( fetch->url ) );
        buf_puts( &html, "\" alt=\"\"></body></html>" );
        made = !html.failed && parse_into( page, (const char *)html.data, html.len );
        break;
    }
    buf_free( &html );
    fetch_free( fetch );
    page->fetch = NULL;
    if ( !made ) {
        no_memory_page( page );
    } else {
        collect( page );
    }
    page->state = PS_STYLES;
}

/* ------------------------------------------------------------------ */
/* the page as its owner sees it                                       */
/* ------------------------------------------------------------------ */
void pages_start( void )
{
    pages = NULL;
    shared_sheets = NULL;
    pix_held = bytes_held = 0;
    paint_tick = 1;
}

void pages_stop( void )
{
    while ( pages != NULL ) {
        page_free( pages );
    }
    shared_trim( 0 );
}

void pages_picture_room( unsigned int kbytes )
{
    pix_most = MAX( kbytes, 256U ) * 1024U;
    pix_trim();
}

int pages_reclaim( void )
{
    PAGE    *page;
    PICTURE *picture;
    SIZED   *sized;
    int      went = shared_trim( 0 );

    for ( page = pages; page != NULL; page = page->next ) {
        for ( picture = page->pictures; picture != NULL; picture = picture->next ) {
            if ( picture == busy_picture ) {
                continue;
            }
            if ( picture->data != NULL ) {
                picture_unfile( picture );
                went = 1;
            }
            for ( sized = picture->sizes; sized != NULL; sized = sized->next ) {
                /* the entry stays, to be filled again when it is next drawn */
                if ( sized->map != NULL && sized->drawn != paint_tick ) {
                    pix_held -= pixmap_bytes( sized->map );
                    pixmap_free( sized->map );
                    sized->map = NULL;
                    sized->refused = 0;
                    sized->tried = net_clock() - RETRY_AFTER;
                    went = 1;
                }
            }
        }
    }
    return went;
}

static PAGE *page_new( int flags, int view_w, int view_h )
{
    PAGE *page = (PAGE *)try_alloc( sizeof( PAGE ) );

    if ( page == NULL ) {
        return NULL;
    }
    mem_set( page, 0, sizeof( PAGE ) );
    page->state = PS_LOADING;
    page->flags = flags & (FF_RELOAD | FF_HISTORY);
    page->view_w = view_w;
    page->view_h = view_h;
    page->lay.canvas = 0xFFFFFF;
    page->was_busy = 1;
    page->next = pages;
    pages = page;
    return page;
}

static PAGE *page_begin( PAGE *page, FETCH *fetch )
{
    if ( page == NULL || fetch == NULL ) {
        fetch_free( fetch );
        page_free( page );
        return NULL;
    }
    fetch->owner = page;
    page->fetch = fetch;
    set_address( page, fetch->url );
    if ( page->url == NULL ) {
        page_free( page );
        return NULL;
    }
    return page;
}

PAGE *page_open( const char *url, const char *referer, int flags, int view_w, int view_h )
{
    return page_begin( page_new( flags, view_w, view_h ),
                       fetch_get( url, referer, FF_PAGE | (flags & (FF_RELOAD | FF_HISTORY)), NULL ) );
}

PAGE *page_post( const char *url, const char *referer, const char *type, const uint8_t *body, unsigned int len,
                 int view_w, int view_h )
{
    return page_begin( page_new( 0, view_w, view_h ), fetch_post( url, referer, type, body, len, NULL ) );
}

void page_free( PAGE *page )
{
    PAGE **link;

    if ( page == NULL ) {
        return;
    }
    for ( link = &pages; *link != NULL; link = &(*link)->next ) {
        if ( *link == page ) {
            *link = page->next;
            break;
        }
    }
    fetch_free( page->fetch );
    page_empty( page );
    xfree( page->url );
    xfree( page->base );
    xfree( page->target );
    xfree( page );
    /* The last page gone, and with it the last tree and style: the
       names they brought (classes, ids, attributes - a table that only
       grows while pages are open) go too, once no sheet holds any. */
    if ( pages == NULL ) {
        shared_trim( 0 );
        if ( shared_sheets == NULL ) {
            style_done();
            atoms_reset();
        }
    }
}

int page_busy( const PAGE *page )
{
    const WEBFONT *font;

    if ( page->state == PS_FILE ) {
        return 0;
    }
    if ( page->state != PS_SHOWN || page->waiting > 0 || page->stale ) {
        return 1;
    }
    for ( font = page->fonts; font != NULL; font = font->next ) {
        if ( font->fetch != NULL ) {
            return 1;
        }
    }
    return 0;
}

void page_stop( PAGE *page )
{
    SHEETSLOT *slot;
    WEBFONT   *font;
    PICTURE   *picture;

    page->stopped = 1;
    for ( slot = page->slots; slot != NULL; slot = slot->next ) {
        fetch_free( slot->fetch );
        slot->fetch = NULL;
    }
    for ( font = page->fonts; font != NULL; font = font->next ) {
        fetch_free( font->fetch );
        font->fetch = NULL;
    }
    for ( picture = page->pictures; picture != NULL; picture = picture->next ) {
        fetch_free( picture->fetch );
        picture->fetch = NULL;
    }
    page->waiting = 0;
}

int page_poll( PAGE *page )
{
    SHEETSLOT *slot;
    int        changes = 0, came = 0, busy;

    if ( page->state == PS_LOADING ) {
        if ( !fetch_over( page->fetch ) ) {
            return 0;
        }
        document_from( page );
        changes |= PG_STATE;
    }
    if ( page->state == PS_STYLES ) {
        unsigned int pending;

        do {
            pending = 0;
            for ( slot = page->slots; slot != NULL; slot = slot->next ) {
                if ( slot->fetch == NULL ) {
                    continue;
                }
                if ( fetch_over( slot->fetch ) ) {
                    slot_arrived( page, slot );         /* which may put others in front of it */
                    break;
                }
                pending++;
            }
        } while ( slot != NULL );
        if ( pending > 0 ) {
            pictures_poll( page );      /* what has come is taken in, and held to the limit on bytes */
            return changes;
        }
        page_make( page, 0 );
        fonts_wanted( page );
        page->since = net_clock();
        page->state = PS_FONTS;
        changes |= PG_STATE;
    }
    if ( page->state == PS_FONTS ) {
        if ( fonts_poll( page, &came ) > 0 && net_since( page->since ) < FONT_WAIT ) {
            pictures_poll( page );
            return changes;
        }
        page_make( page, 2 );
        page->state = PS_SHOWN;
        return changes | PG_STATE | PG_LAYOUT | PG_PAINT;
    }
    if ( page->state == PS_SHOWN ) {
        fonts_poll( page, &came );
        if ( came ) {
            page->stale = 1;
        }
        changes |= pictures_poll( page );
        if ( page->stale && (came || page->waiting == 0 ||
                             net_since( page->laid_at ) >= MAX( 100U, 3 * page->laid_took )) ) {
            page_make( page, 2 );
            changes |= PG_LAYOUT | PG_PAINT;
        }
        busy = page_busy( page );
        if ( busy != page->was_busy ) {
            page->was_busy = busy;
            changes |= PG_STATE;
        }
    }
    return changes;
}

void page_resize( PAGE *page, int view_w, int view_h )
{
    if ( page->view_w == view_w && page->view_h == view_h ) {
        return;
    }
    page->view_w = view_w;
    page->view_h = view_h;
    if ( page->state == PS_FONTS ) {
        page_make( page, 0 );
    } else if ( page->state == PS_SHOWN ) {
        page_make( page, 1 );
    }
}

void page_paint( PAGE *page, int screen_x, int screen_y, int x0, int y0, int x1, int y1 )
{
    paint_tick++;
    if ( x0 > x1 || y0 > y1 ) {
        return;
    }
    if ( page == NULL || page->state != PS_SHOWN ) {
        gfx_clip( x0, y0, x1, y1 );
        gfx_rect( x0, y0, x1 - x0 + 1, y1 - y0 + 1, gfx_rgb( 0xFFFFFF ) );
        return;
    }
    paint_document( &page->lay, screen_x, screen_y, page->scroll_x, page->scroll_y, x0, y0, x1, y1 );
}

static void describe( const FETCH *fetch, char *out, unsigned int max )
{
    char host[100];

    fetch_host( fetch, host, sizeof( host ) );
    if ( host[0] == 0 ) {
        out[0] = 0;
        return;
    }
    switch ( fetch->state ) {
    case FS_WAITING:    sfmt( out, max, "Waiting to connect to %s", host ); break;
    case FS_LOOKUP:     sfmt( out, max, "Looking up %s", host ); break;
    case FS_CONNECT:    sfmt( out, max, "Connecting to %s", host ); break;
    case FS_SENDING:
    case FS_REPLY:      sfmt( out, max, "Waiting for %s to answer", host ); break;
    case FS_RECEIVING:
        if ( fetch->expect > 0 ) {
            sfmt( out, max, "Receiving from %s: %u of %u K", host, fetch->arrived / 1024, (fetch->expect + 1023) / 1024 );
        } else {
            sfmt( out, max, "Receiving from %s: %u K", host, fetch->arrived / 1024 );
        }
        break;
    default:            out[0] = 0; break;
    }
}

void page_status( const PAGE *page, char *out, unsigned int max )
{
    const SHEETSLOT *slot;
    const WEBFONT   *font;
    const PICTURE   *picture;

    out[0] = 0;
    if ( max < 2 ) {
        return;
    }
    switch ( page->state ) {
    case PS_LOADING:
        describe( page->fetch, out, max );
        break;
    case PS_STYLES:
        for ( slot = page->slots; slot != NULL; slot = slot->next ) {
            if ( slot->fetch != NULL ) {
                describe( slot->fetch, out, max );
                break;
            }
        }
        break;
    case PS_FONTS:
        for ( font = page->fonts; font != NULL; font = font->next ) {
            if ( font->fetch != NULL ) {
                describe( font->fetch, out, max );
                break;
            }
        }
        break;
    case PS_SHOWN:
        if ( page->waiting > 0 ) {
            for ( picture = page->pictures; picture != NULL; picture = picture->next ) {
                if ( picture->fetch != NULL && picture->fetch->state != FS_WAITING ) {
                    char host[100];

                    fetch_host( picture->fetch, host, sizeof( host ) );
                    if ( host[0] != 0 ) {
                        sfmt( out, max, "Receiving pictures from %s (%u left)", host, page->waiting );
                    } else {
                        sfmt( out, max, "Reading pictures (%u left)", page->waiting );
                    }
                    break;
                }
            }
        }
        break;
    default:
        break;
    }
}

const char *page_title( const PAGE *page )
{
    return page->doc != NULL ? page->doc->title : NULL;
}

int page_anchor( const PAGE *page, const char *name, int32_t *y )
{
    ATOM  id = atom_find( name, str_len( name ) );
    NODE *node;

    if ( page->state != PS_SHOWN || page->doc == NULL || name[0] == 0 ) {
        return 0;
    }
    for ( node = page->doc->root; node != NULL; node = node_after( node, page->doc->root ) ) {
        const char *named;

        if ( node->type != NODE_ELEMENT ) {
            continue;
        }
        named = node->tag == A_a ? node_attr( node, A_name ) : NULL;
        if ( (id != 0 && node->id == id) || (named != NULL && str_cmp( named, name ) == 0) ) {
            int32_t x = 0;

            /* an element with no box of its own is where the next thing that has one is */
            while ( node != NULL && node->box == NULL ) {
                node = node_after( node, page->doc->root );
            }
            if ( node == NULL ) {
                *y = page->lay.doc_h;
                return 1;
            }
            box_place( node->box, &x, y );
            return 1;
        }
    }
    return 0;
}

char *page_link( const PAGE *page, const BOX *box )
{
    NODE       *node;
    const char *href;

    while ( box != NULL && box->node == NULL ) {
        box = box->parent;
    }
    if ( box == NULL || page->base == NULL ) {
        return NULL;
    }
    for ( node = box->node; node != NULL; node = node->parent ) {
        if ( node->type == NODE_ELEMENT && (node->tag == A_a || node->tag == A_area) ) {
            href = node_attr( node, A_href );
            if ( href != NULL ) {
                return url_resolve( page->base, href );
            }
        }
    }
    return NULL;
}
