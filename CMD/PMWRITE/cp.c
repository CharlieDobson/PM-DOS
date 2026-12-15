/*
 * CP.C - code pages, UTF-8 and UTF-16 (FMT.H).
 *
 * The document is Unicode.  Every old format is bytes in some code
 * page, and the text screen is one too, so text is turned one way when
 * a file is read and the other when it is written or shown.  The
 * tables are CPTAB.C's, a hundred and twenty-eight entries for the
 * upper half of each page, and the kernel's for the code page in use
 * (below); the lower half of every page here is ASCII.
 *
 * WHAT A CODE PAGE HAS NOT GOT is written as the nearest thing in
 * ASCII (uni_fallback) - a curly quote as a straight one, a letter
 * without its accent - before it is given up as a question mark.  The
 * text screen (cp_screen) first tries a character of the page that
 * looks the same, and the PC's pictures below 20h: a Greek beta as the
 * page's sharp s, a section sign as picture 15h.
 */
#include "fmt.h"
#include "sys.h"

extern const uint16_t cp_tab_437[128], cp_tab_850[128], cp_tab_852[128], cp_tab_860[128],
                 cp_tab_863[128], cp_tab_865[128], cp_tab_866[128], cp_tab_1250[128],
                 cp_tab_1251[128], cp_tab_1252[128], cp_tab_1253[128], cp_tab_1254[128],
                 cp_tab_10000[128];

static const struct {
    int             page;
    const uint16_t *high;
} pages[] = {
    { CP_437, cp_tab_437 },   { CP_850, cp_tab_850 },   { CP_852, cp_tab_852 },
    { CP_860, cp_tab_860 },   { CP_863, cp_tab_863 },   { CP_865, cp_tab_865 },
    { CP_866, cp_tab_866 },   { CP_1250, cp_tab_1250 }, { CP_1251, cp_tab_1251 },
    { CP_1252, cp_tab_1252 }, { CP_1253, cp_tab_1253 }, { CP_1254, cp_tab_1254 },
    { CP_MAC, cp_tab_10000 }
};

#define NPAGES  (sizeof( pages ) / sizeof( pages[0] ))

/* THE CODE PAGE IN USE - the screen's, the keyboard's, a text file's on
 * this machine - goes through the kernel's own table for it
 * (sys_cp_table): what COUNTRY.SYS holds for the country and page,
 * wherever COUNTRY= put the file, so a page with no table here (737,
 * 857...) is shown and typed too.  Asked once, at the first character:
 * no code page changes while PMWRITE runs.  For a pair its file has no
 * table for (MS-DOS's own COUNTRY.SYS has none) the kernel answers with
 * 437's, which says nothing about any other page: that page keeps the
 * table here, if there is one.  A kernel from before the call, and
 * Windows, have no table to give, and the tables here are all there
 * is, as before. */
static uint16_t inuse_high[128];        /* the kernel's table... */
static int      inuse_page;             /* ...for this page; 0 for none */
static int      inuse_asked;

static const uint16_t *high_of( int codepage )
{
    unsigned int index;

    if ( !inuse_asked ) {
        inuse_asked = 1;
        inuse_page = sys_cp_table( inuse_high );
        if ( inuse_page != CP_437 && mem_cmp( inuse_high, cp_tab_437, sizeof( inuse_high ) ) == 0 ) {
            inuse_page = 0;             /* 437's, standing in for a pair without one */
        }
    }
    if ( inuse_page != 0 && codepage == inuse_page ) {
        return inuse_high;
    }
    for ( index = 0; index < NPAGES; index++ ) {
        if ( pages[index].page == codepage ) {
            return pages[index].high;
        }
    }
    return NULL;
}

int cp_known( int codepage )
{
    return codepage == CP_ASCII || codepage == CP_LATIN1 || codepage == CP_UTF8 ||
           high_of( codepage ) != NULL;
}

/* THE WAY BACK, from Unicode to a byte, is asked for every character a
 * writer saves and every cell the text screen paints that is not
 * ASCII.  A page's table is in byte order, so two pages at a time (the
 * screen's, and a file's while it is saved) are given a hash from
 * character to byte, made the first time each is asked for.  A table
 * that has a character twice keeps its first byte, as a walk of the
 * table from 80h would. */
#define REV_SLOTS       256     /* twice the 128 a page can hold */

typedef struct {
    int             page;       /* 0 (CP_ASCII, which has no table) until made */
    const uint16_t *high;       /* high_of( page ): NULL for a page with no table */
    uint16_t        code[REV_SLOTS];    /* a character, 0 for an empty place... */
    uint8_t         byte[REV_SLOTS];    /* ...and its byte less 80h */
} CPREV;

static CPREV rev[2];
static unsigned int rev_next;           /* the one made over next */

#define REV_HASH( code )    ((((code) * 40503u) >> 8) & (REV_SLOTS - 1))

static const CPREV *rev_of( int codepage )
{
    CPREV *slot;
    unsigned int index, at;
    uint16_t code;

    if ( rev[0].page == codepage ) {
        return &rev[0];
    }
    if ( rev[1].page == codepage ) {
        return &rev[1];
    }
    slot = &rev[rev_next];
    rev_next ^= 1;
    mem_set( slot->code, 0, sizeof( slot->code ) );
    slot->page = codepage;
    slot->high = high_of( codepage );
    for ( index = 0; slot->high != NULL && index < 128; index++ ) {
        code = slot->high[index];
        if ( code == 0 ) {
            continue;                   /* below 80h: never asked for here */
        }
        for ( at = REV_HASH( code ); slot->code[at] != 0 && slot->code[at] != code; at = (at + 1) & (REV_SLOTS - 1) ) {
        }
        if ( slot->code[at] == 0 ) {
            slot->code[at] = code;
            slot->byte[at] = (uint8_t)index;
        }
    }
    return slot;
}

uint16_t cp_to_uni( int codepage, int byte )
{
    const uint16_t *high;

    byte &= 0xFF;
    if ( byte < 0x80 ) {
        return (uint16_t)byte;
    }
    if ( codepage == CP_LATIN1 ) {
        return (uint16_t)byte;
    }
    high = rev_of( codepage )->high;
    return high == NULL ? 0xFFFD : high[byte - 0x80];
}

int cp_from_uni( int codepage, uint32_t code )
{
    const CPREV *slot;
    unsigned int at;

    if ( code < 0x80 ) {
        return (int)code;
    }
    if ( codepage == CP_LATIN1 ) {
        return code < 0x100 ? (int)code : -1;
    }
    slot = rev_of( codepage );
    if ( slot->high == NULL || code > 0xFFFF || code == 0xFFFD ) {
        return -1;
    }
    for ( at = REV_HASH( code ); slot->code[at] != 0; at = (at + 1) & (REV_SLOTS - 1) ) {
        if ( slot->code[at] == code ) {
            return slot->byte[at] + 0x80;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* the nearest thing in ASCII                                          */
/* ------------------------------------------------------------------ */

/* U+00C0 to U+00FF without their accents; a space where there is no
   letter under one */
static const char latin1_base[] =
    "AAAAAAACEEEEIIII" "DNOOOOOxOUUUUY s" "aaaaaaaceeeeiiii" "dnooooo/ouuuuy y";

/* U+0100 to U+017F the same way */
static const char latina_base[] =
    "AaAaAaCcCcCcCcDd" "DdEeEeEeEeEeGgGg" "GgGgHhHhIiIiIiIi" "IiJjJjKkkLlLlLlL"
    "lLlNnNnNnnNnOoOo" "OoOoRrRrRrSsSsSs" "SsTtTtTtUuUuUuUu" "UuUuWwYyYZzZzZzs";

static const struct {
    uint16_t    code;
    const char *text;
} nearest[] = {
    { 0x00A0, " " },   { 0x00A1, "!" },   { 0x00A4, "*" },   { 0x00A6, "|" },
    { 0x00A8, "\"" },  { 0x00A9, "(c)" }, { 0x00AB, "<<" },  { 0x00AD, "-" },
    { 0x00AE, "(R)" }, { 0x00AF, "-" },   { 0x00B1, "+/-" }, { 0x00B2, "2" },
    { 0x00B3, "3" },   { 0x00B4, "'" },   { 0x00B7, "." },   { 0x00B8, "," },
    { 0x00B9, "1" },   { 0x00BB, ">>" },  { 0x00BC, "1/4" }, { 0x00BD, "1/2" },
    { 0x00BE, "3/4" }, { 0x00BF, "?" },   { 0x00C6, "AE" },  { 0x00DE, "Th" },
    { 0x00DF, "ss" },  { 0x00E6, "ae" },  { 0x00FE, "th" },  { 0x0152, "OE" },
    { 0x0153, "oe" },  { 0x0192, "f" },   { 0x02C6, "^" },   { 0x02C7, "v" },
    { 0x02DC, "~" },   { 0x2002, " " },   { 0x2003, " " },   { 0x2009, " " },
    { 0x2010, "-" },   { 0x2011, "-" },   { 0x2012, "-" },   { 0x2013, "-" },
    { 0x2014, "--" },  { 0x2015, "--" },  { 0x2018, "'" },   { 0x2019, "'" },
    { 0x201A, "," },   { 0x201B, "'" },   { 0x201C, "\"" },  { 0x201D, "\"" },
    { 0x201E, "\"" },  { 0x2020, "+" },   { 0x2021, "#" },   { 0x2022, "*" },
    { 0x2026, "..." }, { 0x2030, "o/oo" }, { 0x2032, "'" },  { 0x2033, "\"" },
    { 0x2039, "<" },   { 0x203A, ">" },   { 0x2044, "/" },   { 0x20AC, "EUR" },
    { 0x2122, "(TM)" }, { 0x2190, "<-" }, { 0x2192, "->" },  { 0x2212, "-" },
    { 0x2215, "/" },   { 0x2217, "*" },   { 0x2219, "." },   { 0x2260, "<>" },
    { 0x2264, "<=" },  { 0x2265, ">=" },  { 0x22C5, "." },   { 0x25A0, "*" },
    { 0x25AA, "*" },   { 0x25CB, "o" },   { 0x25CF, "*" },   { 0x25E6, "o" },
    { 0xFB00, "ff" },  { 0xFB01, "fi" },  { 0xFB02, "fl" },  { 0xFB03, "ffi" },
    { 0xFB04, "ffl" }
};

int uni_fallback( uint32_t code, char *out )
{
    unsigned int low = 0, high = sizeof( nearest ) / sizeof( nearest[0] ), mid;
    int len;
    char base;

    /* "nearest" is in the order of its codes */
    out[0] = 0;
    while ( low < high ) {
        mid = (low + high) / 2;
        if ( nearest[mid].code < code ) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    if ( low < sizeof( nearest ) / sizeof( nearest[0] ) && nearest[low].code == code ) {
        for ( len = 0; nearest[low].text[len]; len++ ) {
            out[len] = nearest[low].text[len];
        }
        out[len] = 0;
        return len;
    }
    base = ' ';
    if ( code >= 0xC0 && code <= 0xFF ) {
        base = latin1_base[code - 0xC0];
    } else if ( code >= 0x100 && code <= 0x17F ) {
        base = latina_base[code - 0x100];
    }
    if ( base == ' ' ) {
        return 0;
    }
    out[0] = base;
    out[1] = 0;
    return 1;
}

/* For the screen only, never for a file: a character the code page has
   not got, drawn as one it has that looks the same... */
static const struct {
    uint16_t code, like;
} alike[] = {
    { 0x03B2, 0x00DF }, { 0x03BC, 0x00B5 }, { 0x2022, 0x2219 }, { 0x22C5, 0x00B7 },
    { 0x25AA, 0x25A0 }, { 0x25CF, 0x2219 }
};

/* ...or as one of the PC's own pictures at 01h-1Fh and 7Fh, which the
   font of every DOS code page draws */
static const struct {
    uint16_t code;
    uint8_t  byte;
} pictures[] = {
    { 0x00A7, 0x15 }, { 0x00B6, 0x14 }, { 0x0394, 0x7F }, { 0x2206, 0x7F }, { 0x2666, 0x04 }
};

static int screen_byte( int codepage, uint32_t code )
{
    unsigned int index;

    for ( index = 0; index < sizeof( alike ) / sizeof( alike[0] ); index++ ) {
        if ( alike[index].code == code ) {
            return cp_from_uni( codepage, alike[index].like );
        }
    }
    for ( index = 0; index < sizeof( pictures ) / sizeof( pictures[0] ); index++ ) {
        if ( pictures[index].code == code ) {
            return pictures[index].byte;
        }
    }
    return -1;
}

static int put_one( int codepage, uint32_t code, char *out, int screen )
{
    int byte = cp_from_uni( codepage, code );
    int len;

    if ( byte < 0 && screen ) {
        byte = screen_byte( codepage, code );
    }
    if ( byte >= 0 ) {
        out[0] = (char)byte;
        return 1;
    }
    len = uni_fallback( code, out );
    if ( len == 0 ) {
        out[0] = '?';
        len = 1;
    }
    return len;
}

int cp_put( int codepage, uint32_t code, char *out )
{
    return put_one( codepage, code, out, 0 );
}

int cp_screen( int codepage, uint32_t code, char *out )
{
    return put_one( codepage, code, out, 1 );
}

/* ------------------------------------------------------------------ */
/* UTF-8 and UTF-16                                                    */
/* ------------------------------------------------------------------ */

uint32_t utf8_get( const uint8_t **cur, const uint8_t *end )
{
    const uint8_t *walk = *cur;
    uint32_t code, least;
    int more;

    if ( walk >= end ) {
        return 0xFFFD;
    }
    code = *walk++;
    if ( code < 0x80 ) {
        *cur = walk;
        return code;
    }
    if ( code >= 0xC2 && code <= 0xDF ) {
        more = 1;
        code &= 0x1F;
        least = 0x80;
    } else if ( code >= 0xE0 && code <= 0xEF ) {
        more = 2;
        code &= 0x0F;
        least = 0x800;
    } else if ( code >= 0xF0 && code <= 0xF4 ) {
        more = 3;
        code &= 0x07;
        least = 0x10000UL;
    } else {
        *cur = walk;
        return 0xFFFD;
    }
    while ( more-- ) {
        if ( walk >= end || (*walk & 0xC0) != 0x80 ) {
            *cur = walk;
            return 0xFFFD;
        }
        code = (code << 6) | (uint32_t)(*walk++ & 0x3F);
    }
    *cur = walk;
    if ( code < least || code > 0x10FFFFUL || (code >= 0xD800 && code <= 0xDFFF) ) {
        return 0xFFFD;
    }
    return code;
}

int utf8_put( uint8_t *out, uint32_t code )
{
    if ( code < 0x80 ) {
        out[0] = (uint8_t)code;
        return 1;
    }
    if ( code < 0x800 ) {
        out[0] = (uint8_t)(0xC0 | (code >> 6));
        out[1] = (uint8_t)(0x80 | (code & 0x3F));
        return 2;
    }
    if ( code < 0x10000UL ) {
        out[0] = (uint8_t)(0xE0 | (code >> 12));
        out[1] = (uint8_t)(0x80 | ((code >> 6) & 0x3F));
        out[2] = (uint8_t)(0x80 | (code & 0x3F));
        return 3;
    }
    if ( code > 0x10FFFFUL ) {
        code = 0xFFFD;
        return utf8_put( out, code );
    }
    out[0] = (uint8_t)(0xF0 | (code >> 18));
    out[1] = (uint8_t)(0x80 | ((code >> 12) & 0x3F));
    out[2] = (uint8_t)(0x80 | ((code >> 6) & 0x3F));
    out[3] = (uint8_t)(0x80 | (code & 0x3F));
    return 4;
}

uint32_t utf16_get( const uint16_t *text, unsigned int len, unsigned int *pos )
{
    uint32_t code = text[(*pos)++];
    uint32_t low;

    if ( code >= 0xD800 && code <= 0xDBFF && *pos < len ) {
        low = text[*pos];
        if ( low >= 0xDC00 && low <= 0xDFFF ) {
            (*pos)++;
            return 0x10000UL + ((code - 0xD800) << 10) + (low - 0xDC00);
        }
    }
    if ( code >= 0xD800 && code <= 0xDFFF ) {
        return 0xFFFD;                  /* half a pair on its own */
    }
    return code;
}

void utf8_copy( char *dst, unsigned int max, const uint16_t *text, unsigned int len )
{
    uint8_t one[4];
    unsigned int pos = 0, used = 0;
    int count;

    if ( max == 0 ) {
        return;
    }
    while ( pos < len ) {
        count = utf8_put( one, utf16_get( text, len, &pos ) );
        if ( used + (unsigned int)count >= max ) {
            break;
        }
        mem_cpy( dst + used, one, (unsigned int)count );
        used += (unsigned int)count;
    }
    dst[used] = 0;
}
