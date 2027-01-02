/*
 * CSSPROP.C - a declaration's value read: "margin: 0 auto" into four
 * lengths, "#369" into a color, "calc(100% - 2rem)" into so much of
 * each unit (CSS.H).
 *
 * A VALUE THAT IS NOT UNDERSTOOD MAKES NO DECLARATION.  That is not
 * tidiness: sheets are written to it.  A page says "display: block;
 * display: flex" and means the second for whoever knows it and the
 * first for whoever does not, and "@supports" asks the same question
 * out loud.  So everything here either reads the whole value or
 * refuses it.
 *
 * A SHORTHAND becomes its longhands here, once, so that the cascade
 * only ever weighs one property against the same property.
 */
#include "css.h"
#include "cssint.h"

typedef char keywords_fit_a_byte[KW_COUNT <= 254 ? 1 : -1];

/* ------------------------------------------------------------------ */
/* keywords                                                            */
/* ------------------------------------------------------------------ */
static const char *const keyword_names[KW_COUNT] = {
#define KW_K( name )            #name,
#define KW_K2( name, text )     text,
    KEYWORD_LIST( KW_K, KW_K2 )
#undef KW_K
#undef KW_K2
};

#define KW_HASH         512
static uint8_t  kw_heads[KW_HASH];      /* keyword + 1; 0 is none */
static uint8_t  kw_chain[KW_COUNT];
static int      kw_ready;

static uint32_t hash_lower( const char *text, unsigned int len )
{
    uint32_t     hash = 2166136261UL;
    unsigned int i;

    for ( i = 0; i < len; i++ ) {
        hash = (hash ^ (uint8_t)ch_lower( (uint8_t)text[i] )) * 16777619UL;
    }
    return hash;
}

static void props_init( void );

static void tables_init( void )
{
    unsigned int index;

    if ( kw_ready ) {
        return;
    }
    kw_ready = 1;
    for ( index = 0; index < KW_COUNT; index++ ) {
        unsigned int slot = hash_lower( keyword_names[index], str_len( keyword_names[index] ) ) & (KW_HASH - 1);

        kw_chain[index] = kw_heads[slot];
        kw_heads[slot] = (uint8_t)(index + 1);
    }
    props_init();
}

int keyword_find( const char *text, unsigned int len )
{
    unsigned int slot;

    tables_init();
    for ( slot = kw_heads[hash_lower( text, len ) & (KW_HASH - 1)]; slot != 0; slot = kw_chain[slot - 1] ) {
        if ( strn_ieq( text, len, keyword_names[slot - 1] ) ) {
            return (int)slot - 1;
        }
    }
    return -1;
}

const char *keyword_text( int keyword )
{
    return keyword >= 0 && keyword < KW_COUNT ? keyword_names[keyword] : "";
}

/* ------------------------------------------------------------------ */
/* terms: a value a piece at a time                                    */
/* ------------------------------------------------------------------ */
enum { T_END, T_IDENT, T_NUMBER, T_DIMENSION, T_PERCENT, T_STRING, T_HASH, T_FUNCTION,
       T_COMMA, T_SLASH, T_OTHER };

typedef struct {
    int          type;
    const char  *text;          /* the ident, the function's name, the string's or hash's characters, the unit */
    unsigned int len;
    FIX          num;
    int          whole;         /* the number was written without a point */
    const char  *args, *args_end;       /* a function's, between its brackets */
    const char  *stop;          /* ...and past its closing one */
} TERM;

int css_name_char( int ch )
{
    return IS_ALNUM( ch ) || ch == '-' || ch == '_' || (ch & 0x80) || ch == '\\';
}

const char *css_skip( const char *pos, const char *end )
{
    for ( ;; ) {
        while ( pos < end && IS_SPACE( *pos ) ) {
            pos++;
        }
        if ( pos + 1 < end && pos[0] == '/' && pos[1] == '*' ) {
            pos += 2;
            while ( pos + 1 < end && !(pos[0] == '*' && pos[1] == '/') ) {
                pos++;
            }
            pos = pos + 1 < end ? pos + 2 : end;
            continue;
        }
        return pos;
    }
}

const char *css_find( const char *pos, const char *end, const char *stops )
{
    int depth = 0;

    while ( pos < end ) {
        char ch = *pos;

        if ( ch == '"' || ch == '\'' ) {
            /* a string ends with its line if nothing closed it: one
               stray apostrophe must not take the rest of the sheet */
            pos++;
            while ( pos < end && *pos != ch && *pos != '\n' ) {
                if ( *pos == '\\' && pos + 1 < end ) {
                    pos++;
                }
                pos++;
            }
        } else if ( ch == '/' && pos + 1 < end && pos[1] == '*' ) {
            pos = css_skip( pos, end );
            continue;
        } else if ( ch == '\\' && pos + 1 < end ) {
            pos++;
        } else if ( depth == 0 && ch != 0 && str_chr( stops, ch ) != NULL ) {
            return pos;
        } else if ( ch == '(' || ch == '[' || ch == '{' ) {
            depth++;
        } else if ( (ch == ')' || ch == ']' || ch == '}') && depth > 0 ) {
            depth--;
        }
        pos++;
    }
    return end;
}

static const char *term_next( const char *pos, const char *end, TERM *term )
{
    const char *start;

    pos = css_skip( pos, end );
    term->text = pos;
    term->args = term->args_end = term->stop = pos;
    term->len = 0;
    term->num = 0;
    term->whole = 0;
    if ( pos >= end ) {
        term->type = T_END;
        return end;
    }
    start = pos;
    if ( *pos == ',' ) {
        term->type = T_COMMA;
        return pos + 1;
    }
    if ( *pos == '/' ) {
        term->type = T_SLASH;
        return pos + 1;
    }
    if ( *pos == '"' || *pos == '\'' ) {
        char quote = *pos++;

        term->type = T_STRING;
        term->text = pos;
        while ( pos < end && *pos != quote ) {
            if ( *pos == '\\' && pos + 1 < end ) {
                pos++;
            }
            pos++;
        }
        term->len = (unsigned int)(pos - term->text);
        return pos < end ? pos + 1 : end;
    }
    if ( *pos == '#' ) {
        pos++;
        term->type = T_HASH;
        term->text = pos;
        while ( pos < end && css_name_char( *pos ) ) {
            pos++;
        }
        term->len = (unsigned int)(pos - term->text);
        return pos;
    }
    if ( IS_DIGIT( *pos ) ||
         ((*pos == '.' || *pos == '+' || *pos == '-') && pos + 1 < end &&
          (IS_DIGIT( pos[1] ) || (pos[1] == '.' && pos + 2 < end && IS_DIGIT( pos[2] )))) ) {
        const char *mark = pos;

        term->num = fix_parse( &pos, end );
        if ( pos == mark ) {
            term->type = T_OTHER;
            return pos + 1;
        }
        term->whole = 1;
        while ( mark < pos ) {
            if ( *mark == '.' || *mark == 'e' || *mark == 'E' ) {
                term->whole = 0;
            }
            mark++;
        }
        if ( pos < end && *pos == '%' ) {
            term->type = T_PERCENT;
            return pos + 1;
        }
        if ( pos < end && (IS_ALPHA( *pos ) || *pos == '_') ) {
            term->type = T_DIMENSION;
            term->text = pos;
            while ( pos < end && css_name_char( *pos ) ) {
                pos++;
            }
            term->len = (unsigned int)(pos - term->text);
            return pos;
        }
        term->type = T_NUMBER;
        return pos;
    }
    if ( css_name_char( *pos ) ) {
        while ( pos < end && css_name_char( *pos ) ) {
            if ( *pos == '\\' && pos + 1 < end ) {
                pos++;
            }
            pos++;
        }
        term->len = (unsigned int)(pos - start);
        if ( pos < end && *pos == '(' ) {
            term->type = T_FUNCTION;
            term->args = pos + 1;
            term->args_end = css_find( pos + 1, end, ")" );
            term->stop = term->args_end < end ? term->args_end + 1 : end;
            return term->stop;
        }
        term->type = T_IDENT;
        return pos;
    }
    term->type = T_OTHER;
    term->len = 1;
    return pos + 1;
}

/* nothing but white space from "pos" on */
static int at_end( const char *pos, const char *end )
{
    return css_skip( pos, end ) >= end;
}

#define TERM_IS( term, word )   strn_ieq( (term)->text, (term)->len, word )

/* ------------------------------------------------------------------ */
/* what a handler writes its declarations through                      */
/* ------------------------------------------------------------------ */
typedef struct {
    ARENA       *arena;
    DECL        *out;
    unsigned int max, count;
    int          important;
    int          overflow;
} PCTX;

static DECL *emit( PCTX *pc, int prop, int type )
{
    static DECL spill;
    DECL       *decl;

    if ( pc->count >= pc->max ) {
        pc->overflow = 1;
        return &spill;
    }
    decl = &pc->out[pc->count++];
    decl->prop = (uint8_t)prop;
    decl->important = (uint8_t)pc->important;
    decl->type = (uint8_t)type;
    decl->unit = 0;
    decl->value.ptr = NULL;
    return decl;
}

static void emit_keyword( PCTX *pc, int prop, int keyword )
{
    emit( pc, prop, VT_KEYWORD )->value.num = keyword;
}

static void emit_length( PCTX *pc, int prop, FIX value, int unit )
{
    DECL *decl = emit( pc, prop, VT_LENGTH );

    decl->unit = (uint8_t)unit;
    decl->value.num = value;
}

static void emit_color( PCTX *pc, int prop, uint32_t color )
{
    emit( pc, prop, VT_COLOR )->value.color = color;
}

char *css_string( ARENA *arena, const char *text, unsigned int len )
{
    char       *copy = (char *)arena_alloc( arena, len * 2 + 1 ), *dst = copy;
    const char *pos = text, *end = text + len;

    while ( pos < end ) {
        if ( *pos == '\\' && pos + 1 < end ) {
            pos++;
            if ( hex_val( *pos ) >= 0 ) {
                uint32_t code = 0;
                int      digits = 0;

                while ( pos < end && digits < 6 && hex_val( *pos ) >= 0 ) {
                    code = code * 16 + (uint32_t)hex_val( *pos );
                    pos++;
                    digits++;
                }
                if ( pos < end && IS_SPACE( *pos ) ) {
                    pos++;
                }
                if ( code == 0 || code > 0x10FFFFUL ) {
                    code = 0xFFFD;
                }
                dst += utf8_put( dst, code );
            } else if ( *pos == '\n' ) {
                pos++;
            } else {
                *dst++ = *pos++;
            }
        } else {
            *dst++ = *pos++;
        }
    }
    *dst = 0;
    return copy;
}

/* ------------------------------------------------------------------ */
/* colors                                                              */
/* ------------------------------------------------------------------ */
typedef struct {
    const char *name;
    uint32_t    rgb;
} COLORNAME;

/* CSS's names, in order of name */
static const COLORNAME color_names[] = {
    { "aliceblue", 0xF0F8FF }, { "antiquewhite", 0xFAEBD7 }, { "aqua", 0x00FFFF },
    { "aquamarine", 0x7FFFD4 }, { "azure", 0xF0FFFF }, { "beige", 0xF5F5DC },
    { "bisque", 0xFFE4C4 }, { "black", 0x000000 }, { "blanchedalmond", 0xFFEBCD },
    { "blue", 0x0000FF }, { "blueviolet", 0x8A2BE2 }, { "brown", 0xA52A2A },
    { "burlywood", 0xDEB887 }, { "buttonface", 0xC0C0C0 }, { "buttontext", 0x000000 },
    { "cadetblue", 0x5F9EA0 }, { "canvas", 0xFFFFFF }, { "canvastext", 0x000000 },
    { "chartreuse", 0x7FFF00 }, { "chocolate", 0xD2691E }, { "coral", 0xFF7F50 },
    { "cornflowerblue", 0x6495ED }, { "cornsilk", 0xFFF8DC }, { "crimson", 0xDC143C },
    { "cyan", 0x00FFFF }, { "darkblue", 0x00008B }, { "darkcyan", 0x008B8B },
    { "darkgoldenrod", 0xB8860B }, { "darkgray", 0xA9A9A9 }, { "darkgreen", 0x006400 },
    { "darkgrey", 0xA9A9A9 }, { "darkkhaki", 0xBDB76B }, { "darkmagenta", 0x8B008B },
    { "darkolivegreen", 0x556B2F }, { "darkorange", 0xFF8C00 }, { "darkorchid", 0x9932CC },
    { "darkred", 0x8B0000 }, { "darksalmon", 0xE9967A }, { "darkseagreen", 0x8FBC8F },
    { "darkslateblue", 0x483D8B }, { "darkslategray", 0x2F4F4F }, { "darkslategrey", 0x2F4F4F },
    { "darkturquoise", 0x00CED1 }, { "darkviolet", 0x9400D3 }, { "deeppink", 0xFF1493 },
    { "deepskyblue", 0x00BFFF }, { "dimgray", 0x696969 }, { "dimgrey", 0x696969 },
    { "dodgerblue", 0x1E90FF }, { "field", 0xFFFFFF }, { "fieldtext", 0x000000 },
    { "firebrick", 0xB22222 }, { "floralwhite", 0xFFFAF0 }, { "forestgreen", 0x228B22 },
    { "fuchsia", 0xFF00FF }, { "gainsboro", 0xDCDCDC }, { "ghostwhite", 0xF8F8FF },
    { "gold", 0xFFD700 }, { "goldenrod", 0xDAA520 }, { "gray", 0x808080 },
    { "graytext", 0x808080 }, { "green", 0x008000 }, { "greenyellow", 0xADFF2F },
    { "grey", 0x808080 }, { "highlight", 0x000080 }, { "highlighttext", 0xFFFFFF },
    { "honeydew", 0xF0FFF0 }, { "hotpink", 0xFF69B4 }, { "indianred", 0xCD5C5C },
    { "indigo", 0x4B0082 }, { "ivory", 0xFFFFF0 }, { "khaki", 0xF0E68C },
    { "lavender", 0xE6E6FA }, { "lavenderblush", 0xFFF0F5 }, { "lawngreen", 0x7CFC00 },
    { "lemonchiffon", 0xFFFACD }, { "lightblue", 0xADD8E6 }, { "lightcoral", 0xF08080 },
    { "lightcyan", 0xE0FFFF }, { "lightgoldenrodyellow", 0xFAFAD2 }, { "lightgray", 0xD3D3D3 },
    { "lightgreen", 0x90EE90 }, { "lightgrey", 0xD3D3D3 }, { "lightpink", 0xFFB6C1 },
    { "lightsalmon", 0xFFA07A }, { "lightseagreen", 0x20B2AA }, { "lightskyblue", 0x87CEFA },
    { "lightslategray", 0x778899 }, { "lightslategrey", 0x778899 }, { "lightsteelblue", 0xB0C4DE },
    { "lightyellow", 0xFFFFE0 }, { "lime", 0x00FF00 }, { "limegreen", 0x32CD32 },
    { "linen", 0xFAF0E6 }, { "linktext", 0x0000EE }, { "magenta", 0xFF00FF },
    { "maroon", 0x800000 }, { "mediumaquamarine", 0x66CDAA }, { "mediumblue", 0x0000CD },
    { "mediumorchid", 0xBA55D3 }, { "mediumpurple", 0x9370DB }, { "mediumseagreen", 0x3CB371 },
    { "mediumslateblue", 0x7B68EE }, { "mediumspringgreen", 0x00FA9A },
    { "mediumturquoise", 0x48D1CC }, { "mediumvioletred", 0xC71585 },
    { "midnightblue", 0x191970 }, { "mintcream", 0xF5FFFA }, { "mistyrose", 0xFFE4E1 },
    { "moccasin", 0xFFE4B5 }, { "navajowhite", 0xFFDEAD }, { "navy", 0x000080 },
    { "oldlace", 0xFDF5E6 }, { "olive", 0x808000 }, { "olivedrab", 0x6B8E23 },
    { "orange", 0xFFA500 }, { "orangered", 0xFF4500 }, { "orchid", 0xDA70D6 },
    { "palegoldenrod", 0xEEE8AA }, { "palegreen", 0x98FB98 }, { "paleturquoise", 0xAFEEEE },
    { "palevioletred", 0xDB7093 }, { "papayawhip", 0xFFEFD5 }, { "peachpuff", 0xFFDAB9 },
    { "peru", 0xCD853F }, { "pink", 0xFFC0CB }, { "plum", 0xDDA0DD },
    { "powderblue", 0xB0E0E6 }, { "purple", 0x800080 }, { "rebeccapurple", 0x663399 },
    { "red", 0xFF0000 }, { "rosybrown", 0xBC8F8F }, { "royalblue", 0x4169E1 },
    { "saddlebrown", 0x8B4513 }, { "salmon", 0xFA8072 }, { "sandybrown", 0xF4A460 },
    { "seagreen", 0x2E8B57 }, { "seashell", 0xFFF5EE }, { "sienna", 0xA0522D },
    { "silver", 0xC0C0C0 }, { "skyblue", 0x87CEEB }, { "slateblue", 0x6A5ACD },
    { "slategray", 0x708090 }, { "slategrey", 0x708090 }, { "snow", 0xFFFAFA },
    { "springgreen", 0x00FF7F }, { "steelblue", 0x4682B4 }, { "tan", 0xD2B48C },
    { "teal", 0x008080 }, { "thistle", 0xD8BFD8 }, { "tomato", 0xFF6347 },
    { "turquoise", 0x40E0D0 }, { "violet", 0xEE82EE }, { "visitedtext", 0x551A8B },
    { "wheat", 0xF5DEB3 }, { "white", 0xFFFFFF }, { "whitesmoke", 0xF5F5F5 },
    { "yellow", 0xFFFF00 }, { "yellowgreen", 0x9ACD32 }
};

#define NCOLORS         (sizeof( color_names ) / sizeof( color_names[0] ))

static int color_by_name( const char *text, unsigned int len, uint32_t *color )
{
    char lower[24];
    int  low = 0, high = (int)NCOLORS - 1;
    unsigned int i;

    if ( len == 0 || len >= sizeof( lower ) ) {
        return 0;
    }
    for ( i = 0; i < len; i++ ) {
        lower[i] = (char)ch_lower( (uint8_t)text[i] );
    }
    lower[len] = 0;
    while ( low <= high ) {
        int mid = (low + high) / 2;
        int order = str_cmp( lower, color_names[mid].name );

        if ( order == 0 ) {
            *color = 0xFF000000UL | color_names[mid].rgb;
            return 1;
        }
        if ( order < 0 ) {
            high = mid - 1;
        } else {
            low = mid + 1;
        }
    }
    return 0;
}

static int color_by_hex( const char *text, unsigned int len, uint32_t *color )
{
    uint32_t     value = 0;
    unsigned int i;

    for ( i = 0; i < len; i++ ) {
        int digit = hex_val( text[i] );

        if ( digit < 0 ) {
            return 0;
        }
        value = (value << 4) | (uint32_t)digit;
    }
    switch ( len ) {
    case 3:
        *color = 0xFF000000UL | ((value & 0xF00) * 0x1100) | ((value & 0x0F0) * 0x110) | ((value & 0x00F) * 0x11);
        return 1;
    case 4:
        *color = (((value & 0x000F) * 0x11) << 24) | (((value >> 12) & 0xF) * 0x110000UL) |
                 (((value >> 8) & 0xF) * 0x1100) | (((value >> 4) & 0xF) * 0x11);
        return 1;
    case 6:
        *color = 0xFF000000UL | value;
        return 1;
    case 8:
        *color = ((value & 0xFF) << 24) | (value >> 8);
        return 1;
    default:
        return 0;
    }
}

/* a part of a color - 0 to "full" - as 0 to 255 */
static int channel( FIX value, int32_t full )
{
    int32_t scaled;

    if ( value <= 0 ) {
        return 0;
    }
    if ( value >= FIX_INT( full ) ) {
        return 255;
    }
    scaled = (muldiv( value, 510, FIX_INT( full ) ) + 1) / 2;
    return scaled > 255 ? 255 : (int)scaled;
}

/* hue in degrees, the others 0 to 1, all 16.16 */
static uint32_t hsl_to_rgb( FIX hue, FIX sat, FIX light )
{
    FIX chroma, second, least, red = 0, green = 0, blue = 0, sector, within;

    sat = sat < 0 ? 0 : sat > FIX_ONE ? FIX_ONE : sat;
    light = light < 0 ? 0 : light > FIX_ONE ? FIX_ONE : light;
    hue %= FIX_INT( 360 );
    if ( hue < 0 ) {
        hue += FIX_INT( 360 );
    }
    chroma = fix_mul( FIX_ONE - (2 * light > FIX_ONE ? 2 * light - FIX_ONE : FIX_ONE - 2 * light), sat );
    sector = hue / 60;                          /* 0 to 6, 16.16 */
    within = sector % (2 * FIX_ONE) - FIX_ONE;  /* -1 to 1 */
    if ( within < 0 ) {
        within = -within;
    }
    second = fix_mul( chroma, FIX_ONE - within );
    switch ( (int)(sector >> 16) ) {
    case 0:  red = chroma; green = second; break;
    case 1:  red = second; green = chroma; break;
    case 2:  green = chroma; blue = second; break;
    case 3:  green = second; blue = chroma; break;
    case 4:  red = second; blue = chroma; break;
    default: red = chroma; blue = second; break;
    }
    least = light - chroma / 2;
    return ((uint32_t)channel( red + least, 1 ) << 16) | ((uint32_t)channel( green + least, 1 ) << 8) |
           (uint32_t)channel( blue + least, 1 );
}

static int color_function( const TERM *func, uint32_t *color )
{
    const char *pos = func->args, *end = func->args_end;
    TERM        term;
    FIX         part[4];
    int         percent[4], count = 0, hsl;

    if ( TERM_IS( func, "rgb" ) || TERM_IS( func, "rgba" ) ) {
        hsl = 0;
    } else if ( TERM_IS( func, "hsl" ) || TERM_IS( func, "hsla" ) ) {
        hsl = 1;
    } else {
        return 0;
    }
    part[3] = FIX_ONE;
    percent[3] = 0;
    for ( ;; ) {
        pos = term_next( pos, end, &term );
        if ( term.type == T_END ) {
            break;
        }
        if ( term.type == T_COMMA || term.type == T_SLASH ) {
            continue;
        }
        if ( count == 4 ) {
            return 0;
        }
        if ( term.type == T_NUMBER ) {
            percent[count] = 0;
        } else if ( term.type == T_PERCENT ) {
            percent[count] = 1;
        } else if ( term.type == T_DIMENSION && hsl && count == 0 ) {
            percent[count] = 0;         /* degrees; the other angles are rare enough to be wrong */
        } else if ( term.type == T_IDENT && TERM_IS( &term, "none" ) ) {
            term.num = 0;
            percent[count] = 0;
        } else {
            return 0;
        }
        part[count++] = term.num;
    }
    if ( count < 3 ) {
        return 0;
    }
    if ( hsl ) {
        *color = hsl_to_rgb( part[0], part[1] / 100, part[2] / 100 );
    } else {
        *color = ((uint32_t)channel( part[0], percent[0] ? 100 : 255 ) << 16) |
                 ((uint32_t)channel( part[1], percent[1] ? 100 : 255 ) << 8) |
                 (uint32_t)channel( part[2], percent[2] ? 100 : 255 );
    }
    *color |= (uint32_t)channel( part[3], percent[3] ? 100 : 1 ) << 24;
    return 1;
}

/* 1: the term is a color.  "currentcolor" is *current = 1. */
static int term_color( const TERM *term, uint32_t *color, int *current )
{
    *current = 0;
    switch ( term->type ) {
    case T_HASH:
        return color_by_hex( term->text, term->len, color );
    case T_IDENT:
        if ( TERM_IS( term, "transparent" ) ) {
            *color = 0;
            return 1;
        }
        if ( TERM_IS( term, "currentcolor" ) ) {
            *current = 1;
            return 1;
        }
        return color_by_name( term->text, term->len, color );
    case T_FUNCTION:
        return color_function( term, color );
    default:
        return 0;
    }
}

static void emit_term_color( PCTX *pc, int prop, uint32_t color, int current )
{
    if ( current ) {
        emit_keyword( pc, prop, KW_currentcolor );
    } else {
        emit_color( pc, prop, color );
    }
}

int css_parse_color( const char *text, unsigned int len, uint32_t *color )
{
    const char *end = text + len, *pos;
    TERM        term;
    int         current;

    while ( len > 0 && IS_SPACE( *text ) ) {
        text++;
        len--;
    }
    while ( len > 0 && IS_SPACE( text[len - 1] ) ) {
        len--;
    }
    end = text + len;
    pos = term_next( text, end, &term );
    if ( at_end( pos, end ) && term_color( &term, color, &current ) && !current && (*color >> 24) != 0 ) {
        *color |= 0xFF000000UL;
        return 1;
    }
    /* "FF8800", as an old page's bgcolor has it */
    if ( (len == 6 || len == 3) && color_by_hex( text, len, color ) ) {
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* lengths                                                             */
/* ------------------------------------------------------------------ */

/* a dimension's unit: 1 and the value in one of U_*, 0 for a unit that
   is no length */
static int unit_of( const TERM *term, FIX *value, int *unit )
{
    static const struct {
        const char *name;
        uint8_t     unit;
        int32_t     mul, div;   /* into that unit */
    } units[] = {
        { "px", U_PX, 1, 1 },      { "em", U_EM, 1, 1 },       { "rem", U_REM, 1, 1 },
        { "vw", U_VW, 1, 1 },      { "vh", U_VH, 1, 1 },       { "vmin", U_VMIN, 1, 1 },
        { "vmax", U_VMAX, 1, 1 },  { "ex", U_EX, 1, 1 },       { "ch", U_CH, 1, 1 },
        { "pt", U_PX, 4, 3 },      { "pc", U_PX, 16, 1 },      { "in", U_PX, 96, 1 },
        { "cm", U_PX, 9600, 254 }, { "mm", U_PX, 960, 254 },   { "q", U_PX, 240, 254 },
        { "dvw", U_VW, 1, 1 },     { "dvh", U_VH, 1, 1 },      { "svw", U_VW, 1, 1 },
        { "svh", U_VH, 1, 1 },     { "lvw", U_VW, 1, 1 },      { "lvh", U_VH, 1, 1 },
        { "rlh", U_REM, 6, 5 },    { "lh", U_EM, 6, 5 }
    };
    unsigned int index;

    for ( index = 0; index < sizeof( units ) / sizeof( units[0] ); index++ ) {
        if ( TERM_IS( term, units[index].name ) ) {
            *unit = units[index].unit;
            *value = units[index].div == 1 && units[index].mul == 1
                     ? term->num : muldiv( term->num, units[index].mul, units[index].div );
            return 1;
        }
    }
    return 0;
}

/* calc(): the sum from "pos" to "end" into so much of each unit, or a
   plain number */
typedef struct {
    CALC sum;
    FIX  number;
    int  is_number;
} CVAL;

static int calc_sum( const char **pos, const char *end, CVAL *out, int depth );

static void cval_scale( CVAL *val, FIX mul, FIX div )
{
    val->sum.px = muldiv( val->sum.px, mul, div );
    val->sum.pct = muldiv( val->sum.pct, mul, div );
    val->sum.em = muldiv( val->sum.em, mul, div );
    val->sum.rem = muldiv( val->sum.rem, mul, div );
    val->sum.vw = muldiv( val->sum.vw, mul, div );
    val->sum.vh = muldiv( val->sum.vh, mul, div );
    val->number = muldiv( val->number, mul, div );
}

static int calc_value( const char **pos, const char *end, CVAL *out, int depth )
{
    const char *here = css_skip( *pos, end );
    TERM        term;
    int         unit;
    FIX         value;

    mem_set( out, 0, sizeof( *out ) );
    if ( depth > 16 || here >= end ) {
        return 0;
    }
    if ( *here == '(' ) {
        const char *close = css_find( here + 1, end, ")" );

        here++;
        if ( !calc_sum( &here, close, out, depth + 1 ) || !at_end( here, close ) ) {
            return 0;
        }
        *pos = close < end ? close + 1 : end;
        return 1;
    }
    here = term_next( here, end, &term );
    switch ( term.type ) {
    case T_NUMBER:
        out->number = term.num;
        out->is_number = 1;
        break;
    case T_PERCENT:
        out->sum.pct = term.num;
        break;
    case T_DIMENSION:
        if ( !unit_of( &term, &value, &unit ) ) {
            return 0;
        }
        switch ( unit ) {
        case U_PX:   out->sum.px = value; break;
        case U_EM:   out->sum.em = value; break;
        case U_REM:  out->sum.rem = value; break;
        case U_VW:   out->sum.vw = value; break;
        case U_VH:   out->sum.vh = value; break;
        case U_VMIN: out->sum.vh = value; break;       /* a screen is wider than it is high */
        case U_VMAX: out->sum.vw = value; break;
        default:     out->sum.em = value / 2; break;    /* ex, ch */
        }
        break;
    case T_FUNCTION: {
        const char *args = term.args;

        if ( TERM_IS( &term, "calc" ) ) {
            if ( !calc_sum( &args, term.args_end, out, depth + 1 ) || !at_end( args, term.args_end ) ) {
                return 0;
            }
        } else if ( TERM_IS( &term, "min" ) || TERM_IS( &term, "max" ) || TERM_IS( &term, "clamp" ) ) {
            /* the first of min's and max's, and clamp's middle one:
               which is right cannot be known before the layout */
            const char *comma = args;
            int         want = TERM_IS( &term, "clamp" ) ? 1 : 0;
            int         nest = 0;

            while ( want > 0 && comma < term.args_end ) {
                if ( *comma == '(' ) {
                    nest++;
                } else if ( *comma == ')' ) {
                    nest--;
                } else if ( *comma == ',' && nest == 0 ) {
                    want--;
                }
                comma++;
            }
            args = comma;
            if ( !calc_sum( &args, term.args_end, out, depth + 1 ) ) {
                return 0;
            }
        } else if ( TERM_IS( &term, "env" ) ) {
            break;              /* the edges of a phone's screen: nothing */
        } else {
            return 0;
        }
        break;
    }
    default:
        return 0;
    }
    *pos = here;
    return 1;
}

static int calc_product( const char **pos, const char *end, CVAL *out, int depth )
{
    const char *here;
    CVAL        right;

    if ( !calc_value( pos, end, out, depth ) ) {
        return 0;
    }
    for ( ;; ) {
        here = css_skip( *pos, end );
        if ( here >= end || (*here != '*' && *here != '/') ) {
            return 1;
        }
        *pos = here + 1;
        if ( !calc_value( pos, end, &right, depth ) ) {
            return 0;
        }
        if ( *here == '*' ) {
            if ( right.is_number ) {
                cval_scale( out, right.number, FIX_ONE );
            } else if ( out->is_number ) {
                cval_scale( &right, out->number, FIX_ONE );
                *out = right;
            } else {
                return 0;
            }
        } else {
            if ( !right.is_number || right.number == 0 ) {
                return 0;
            }
            cval_scale( out, FIX_ONE, right.number );
        }
    }
}

static int calc_sum( const char **pos, const char *end, CVAL *out, int depth )
{
    const char *here;
    CVAL        right;

    if ( !calc_product( pos, end, out, depth ) ) {
        return 0;
    }
    for ( ;; ) {
        here = css_skip( *pos, end );
        if ( here >= end || (*here != '+' && *here != '-') ) {
            return 1;
        }
        *pos = here + 1;
        if ( !calc_product( pos, end, &right, depth ) ) {
            return 0;
        }
        if ( right.is_number != out->is_number ) {
            /* a bare 0 may stand with lengths */
            if ( right.is_number && right.number == 0 ) {
                continue;
            }
            if ( out->is_number && out->number == 0 ) {
                if ( *here == '-' ) {
                    cval_scale( &right, -FIX_ONE, FIX_ONE );
                }
                *out = right;
                continue;
            }
            return 0;
        }
        if ( *here == '-' ) {
            cval_scale( &right, -FIX_ONE, FIX_ONE );
        }
        out->sum.px = fix_add( out->sum.px, right.sum.px );
        out->sum.pct = fix_add( out->sum.pct, right.sum.pct );
        out->sum.em = fix_add( out->sum.em, right.sum.em );
        out->sum.rem = fix_add( out->sum.rem, right.sum.rem );
        out->sum.vw = fix_add( out->sum.vw, right.sum.vw );
        out->sum.vh = fix_add( out->sum.vh, right.sum.vh );
        out->number = fix_add( out->number, right.number );
    }
}

#define LF_PERCENT      0x01    /* a percentage is allowed */
#define LF_NEGATIVE     0x02    /* ...a length below zero */
#define LF_NUMBER       0x04    /* ...a bare number, which stays a number (line-height) */
#define LF_QUIRK        0x08    /* ...a bare number that means pixels (SVG's attributes) */
#define LF_NOLEN        0x10    /* no length at all: keywords only */
#define LF_AUTO         0x20    /* a pair's parts may be "auto" */

/* One term as a length into a declaration of "prop": 1 if it was one.
   Zero needs no unit. */
static int term_length( PCTX *pc, int prop, const TERM *term, unsigned int flags )
{
    FIX value;
    int unit;

    switch ( term->type ) {
    case T_NUMBER:
        if ( flags & LF_NUMBER ) {
            if ( term->num < 0 ) {
                return 0;
            }
            emit( pc, prop, VT_NUMBER )->value.num = term->num;
            return 1;
        }
        if ( term->num != 0 && !(flags & LF_QUIRK) ) {
            return 0;
        }
        if ( term->num < 0 && !(flags & LF_NEGATIVE) ) {
            return 0;
        }
        emit_length( pc, prop, term->num, U_PX );
        return 1;
    case T_PERCENT:
        if ( !(flags & LF_PERCENT) || (term->num < 0 && !(flags & LF_NEGATIVE)) ) {
            return 0;
        }
        emit_length( pc, prop, term->num, U_PCT );
        return 1;
    case T_DIMENSION:
        if ( !unit_of( term, &value, &unit ) || (value < 0 && !(flags & LF_NEGATIVE)) ) {
            return 0;
        }
        emit_length( pc, prop, value, unit );
        return 1;
    case T_FUNCTION:
        if ( TERM_IS( term, "calc" ) || TERM_IS( term, "min" ) || TERM_IS( term, "max" ) ||
             TERM_IS( term, "clamp" ) || TERM_IS( term, "env" ) ) {
            const char *pos = term->text;
            CVAL        val;
            int         parts;

            if ( !calc_value( &pos, term->stop, &val, 0 ) ) {
                return 0;
            }
            if ( val.is_number ) {
                if ( flags & LF_NUMBER ) {
                    emit( pc, prop, VT_NUMBER )->value.num = val.number;
                    return 1;
                }
                if ( val.number != 0 ) {
                    return 0;
                }
            }
            if ( val.sum.pct != 0 && !(flags & LF_PERCENT) ) {
                return 0;
            }
            parts = (val.sum.px != 0) + (val.sum.pct != 0) + (val.sum.em != 0) + (val.sum.rem != 0) +
                    (val.sum.vw != 0) + (val.sum.vh != 0);
            if ( parts == 0 ) {
                emit_length( pc, prop, 0, U_PX );
            } else if ( parts > 1 ) {
                emit( pc, prop, VT_CALC )->value.ptr = arena_copy( pc->arena, &val.sum, sizeof( CALC ) );
            } else if ( val.sum.px != 0 ) {
                emit_length( pc, prop, val.sum.px, U_PX );
            } else if ( val.sum.pct != 0 ) {
                emit_length( pc, prop, val.sum.pct, U_PCT );
            } else if ( val.sum.em != 0 ) {
                emit_length( pc, prop, val.sum.em, U_EM );
            } else if ( val.sum.rem != 0 ) {
                emit_length( pc, prop, val.sum.rem, U_REM );
            } else if ( val.sum.vw != 0 ) {
                emit_length( pc, prop, val.sum.vw, U_VW );
            } else {
                emit_length( pc, prop, val.sum.vh, U_VH );
            }
            return 1;
        }
        return 0;
    default:
        return 0;
    }
}

/* ------------------------------------------------------------------ */
/* the table of properties                                             */
/* ------------------------------------------------------------------ */
struct PROPDEF;
typedef int (*HANDLER)( PCTX *pc, const struct PROPDEF *def, const char *pos, const char *end );

typedef struct PROPDEF {
    const char    *name;
    HANDLER        handler;
    uint8_t        prop;        /* the property, or a shorthand's first */
    uint8_t        flags;       /* LF_* and the handler's own */
    const uint8_t *list;        /* the keywords it takes, ended by 0xFF; or a shorthand's properties, ended by 0 */
} PROPDEF;

#define KEND    0xFF

static int in_list( const uint8_t *list, int keyword )
{
    if ( list == NULL || keyword < 0 ) {
        return 0;
    }
    while ( *list != KEND ) {
        if ( *list == keyword ) {
            return 1;
        }
        list++;
    }
    return 0;
}

static int term_keyword( const TERM *term )
{
    return term->type == T_IDENT ? keyword_find( term->text, term->len ) : -1;
}

/* one keyword of the property's list */
static int h_keyword( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    TERM term;
    int  keyword;

    pos = term_next( pos, end, &term );
    keyword = term_keyword( &term );
    if ( !at_end( pos, end ) || !in_list( def->list, keyword ) ) {
        return 0;
    }
    emit_keyword( pc, def->prop, keyword );
    return 1;
}

/* a length, or one keyword of the list */
static int one_length( PCTX *pc, const PROPDEF *def, int prop, const TERM *term )
{
    int keyword = term_keyword( term );

    if ( in_list( def->list, keyword ) ) {
        emit_keyword( pc, prop, keyword );
        return 1;
    }
    return (def->flags & LF_NOLEN) ? 0 : term_length( pc, prop, term, def->flags );
}

static int h_length( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    TERM term;

    pos = term_next( pos, end, &term );
    return at_end( pos, end ) && one_length( pc, def, def->prop, &term );
}

/* one to four lengths for the four sides, top first: the property is
   the top one and the others follow it */
static int h_sides( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    static const uint8_t which[4][4] = { { 0, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 1, 2, 1 }, { 0, 1, 2, 3 } };
    TERM     term[4];
    int      count = 0, side;
    unsigned int before = pc->count;

    for ( ;; ) {
        TERM next;

        pos = term_next( pos, end, &next );
        if ( next.type == T_END ) {
            break;
        }
        if ( count == 4 ) {
            return 0;
        }
        term[count++] = next;
    }
    if ( count == 0 ) {
        return 0;
    }
    for ( side = 0; side < 4; side++ ) {
        if ( !one_length( pc, def, def->prop + side, &term[which[count - 1][side]] ) ) {
            pc->count = before;
            return 0;
        }
    }
    return 1;
}

/* two lengths for a pair of properties named in the list (margin-inline
   and its kind); one stands for both */
static int h_pair( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    static const uint8_t only_auto[] = { KW_auto, KEND };
    PROPDEF      each = *def;
    TERM         first, second;
    unsigned int before = pc->count;

    each.list = (def->flags & LF_AUTO) ? only_auto : NULL;
    pos = term_next( pos, end, &first );
    pos = term_next( pos, end, &second );
    if ( first.type == T_END || !at_end( pos, end ) ) {
        return 0;
    }
    if ( second.type == T_END ) {
        second = first;
    }
    if ( one_length( pc, &each, def->list[0], &first ) && one_length( pc, &each, def->list[1], &second ) ) {
        return 1;
    }
    pc->count = before;
    return 0;
}

static int h_color( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    TERM     term;
    uint32_t color;
    int      current;

    pos = term_next( pos, end, &term );
    if ( !at_end( pos, end ) || !term_color( &term, &color, &current ) ) {
        return 0;
    }
    emit_term_color( pc, def->prop, color, current );
    return 1;
}

/* one to four colors for the four sides */
static int h_side_colors( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    static const uint8_t which[4][4] = { { 0, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 1, 2, 1 }, { 0, 1, 2, 3 } };
    uint32_t color[4];
    int      current[4], count = 0, side;

    for ( ;; ) {
        TERM term;

        pos = term_next( pos, end, &term );
        if ( term.type == T_END ) {
            break;
        }
        if ( count == 4 || !term_color( &term, &color[count], &current[count] ) ) {
            return 0;
        }
        count++;
    }
    if ( count == 0 ) {
        return 0;
    }
    for ( side = 0; side < 4; side++ ) {
        emit_term_color( pc, def->prop + side, color[which[count - 1][side]], current[which[count - 1][side]] );
    }
    return 1;
}

/* a number: "flags" LF_NEGATIVE lets it be below zero */
static int h_number( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    TERM term;

    pos = term_next( pos, end, &term );
    if ( !at_end( pos, end ) ) {
        return 0;
    }
    if ( term.type == T_PERCENT && def->prop == P_OPACITY ) {
        term.num /= 100;
        term.type = T_NUMBER;
    }
    if ( term.type != T_NUMBER || (term.num < 0 && !(def->flags & LF_NEGATIVE)) ) {
        return 0;
    }
    emit( pc, def->prop, VT_NUMBER )->value.num = term.num;
    return 1;
}

/* a whole number, or a keyword of the list */
static int h_integer( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    TERM term;
    int  keyword;

    pos = term_next( pos, end, &term );
    if ( !at_end( pos, end ) ) {
        return 0;
    }
    keyword = term_keyword( &term );
    if ( in_list( def->list, keyword ) ) {
        emit_keyword( pc, def->prop, keyword );
        return 1;
    }
    if ( term.type != T_NUMBER || !term.whole ) {
        return 0;
    }
    emit( pc, def->prop, VT_INTEGER )->value.num = term.num >> 16;
    return 1;
}

static const uint8_t kw_display[] = {
    KW_none, KW_block, KW_inline, KW_inline_block, KW_list_item, KW_table, KW_inline_table,
    KW_table_row_group, KW_table_header_group, KW_table_footer_group, KW_table_row, KW_table_cell,
    KW_table_column, KW_table_column_group, KW_table_caption, KW_flex, KW_inline_flex, KW_grid,
    KW_inline_grid, KW_contents, KW_flow_root, KEND };

static int h_display( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    TERM term;

    pos = term_next( pos, end, &term );
    if ( !at_end( pos, end ) || term.type != T_IDENT ) {
        return 0;
    }
    /* the names flex had before it was agreed */
    if ( TERM_IS( &term, "-webkit-flex" ) || TERM_IS( &term, "-ms-flexbox" ) || TERM_IS( &term, "-webkit-box" ) ||
         TERM_IS( &term, "-moz-box" ) ) {
        emit_keyword( pc, P_DISPLAY, KW_flex );
        return 1;
    }
    if ( TERM_IS( &term, "-webkit-inline-flex" ) || TERM_IS( &term, "-ms-inline-flexbox" ) ||
         TERM_IS( &term, "-webkit-inline-box" ) ) {
        emit_keyword( pc, P_DISPLAY, KW_inline_flex );
        return 1;
    }
    if ( !in_list( def->list, term_keyword( &term ) ) ) {
        return 0;
    }
    emit_keyword( pc, P_DISPLAY, term_keyword( &term ) );
    return 1;
}

static const uint8_t kw_border_style[] = {
    KW_none, KW_hidden, KW_solid, KW_dashed, KW_dotted, KW_double, KW_groove, KW_ridge, KW_inset,
    KW_outset, KEND };
static const uint8_t kw_border_width[] = { KW_thin, KW_medium, KW_thick, KEND };

/* "1px solid red" in any order, for the sides the list names (each a
   side's number, 0 to 3, ended by 0xFF) */
static int h_border( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    TERM     term, width;
    uint32_t color = 0;
    int      have_width = 0, have_style = 0, have_color = 0, current = 0, style = KW_none, side;
    const uint8_t *sides;

    width.type = T_END;
    for ( ;; ) {
        int keyword;

        pos = term_next( pos, end, &term );
        if ( term.type == T_END ) {
            break;
        }
        keyword = term_keyword( &term );
        if ( !have_style && in_list( kw_border_style, keyword ) ) {
            style = keyword;
            have_style = 1;
        } else if ( !have_width && (in_list( kw_border_width, keyword ) || term.type == T_DIMENSION ||
                                    term.type == T_NUMBER ||
                                    (term.type == T_FUNCTION && TERM_IS( &term, "calc" ))) ) {
            width = term;
            have_width = 1;
        } else if ( !have_color && term_color( &term, &color, &current ) ) {
            have_color = 1;
        } else {
            return 0;
        }
    }
    if ( !have_width && !have_style && !have_color ) {
        return 0;
    }
    for ( sides = def->list; *sides != KEND; sides++ ) {
        unsigned int before = pc->count;

        side = *sides;
        if ( !have_width ) {
            emit_keyword( pc, P_BORDER_TOP_WIDTH + side, KW_medium );
        } else if ( in_list( kw_border_width, term_keyword( &width ) ) ) {
            emit_keyword( pc, P_BORDER_TOP_WIDTH + side, term_keyword( &width ) );
        } else if ( !term_length( pc, P_BORDER_TOP_WIDTH + side, &width, 0 ) ) {
            pc->count = before;
            return 0;
        }
        emit_keyword( pc, P_BORDER_TOP_STYLE + side, style );
        if ( have_color ) {
            emit_term_color( pc, P_BORDER_TOP_COLOR + side, color, current );
        } else {
            emit_keyword( pc, P_BORDER_TOP_COLOR + side, KW_currentcolor );
        }
    }
    return 1;
}

/* a gradient's colors run together into one: what is drawn in its place */
static int gradient_color( const TERM *func, uint32_t *color )
{
    const char *pos = func->args;
    uint32_t    first = 0, last = 0, found;
    int         count = 0, current;
    TERM        term;

    for ( ;; ) {
        pos = term_next( pos, func->args_end, &term );
        if ( term.type == T_END ) {
            break;
        }
        if ( (term.type == T_HASH || term.type == T_FUNCTION || term.type == T_IDENT) &&
             term_color( &term, &found, &current ) && !current ) {
            if ( count == 0 ) {
                first = found;
            }
            last = found;
            count++;
        }
    }
    if ( count == 0 ) {
        return 0;
    }
    *color = ((((first >> 24) + (last >> 24)) / 2) << 24) |
             (((((first >> 16) & 0xFF) + ((last >> 16) & 0xFF)) / 2) << 16) |
             (((((first >> 8) & 0xFF) + ((last >> 8) & 0xFF)) / 2) << 8) |
             (((first & 0xFF) + (last & 0xFF)) / 2);
    return 1;
}

static int is_gradient( const TERM *term )
{
    return term->type == T_FUNCTION && term->len > 9 &&
           str_nicmp( term->text + term->len - 9, "-gradient", 9 ) == 0;
}

/* url( x ): the address, into the arena; NULL if the term is not one */
static const char *term_url( PCTX *pc, const TERM *term )
{
    const char *start, *stop;

    if ( term->type != T_FUNCTION || !TERM_IS( term, "url" ) ) {
        return NULL;
    }
    start = term->args;
    stop = term->args_end;
    while ( start < stop && IS_SPACE( *start ) ) {
        start++;
    }
    while ( stop > start && IS_SPACE( stop[-1] ) ) {
        stop--;
    }
    if ( stop - start >= 2 && (*start == '"' || *start == '\'') && stop[-1] == *start ) {
        start++;
        stop--;
    }
    return css_string( pc->arena, start, (unsigned int)(stop - start) );
}

/* an image term: 1 and the declarations for it */
static int term_image( PCTX *pc, const TERM *term )
{
    const char *url = term_url( pc, term );
    uint32_t    color;

    if ( url != NULL ) {
        emit( pc, P_BACKGROUND_IMAGE, VT_URL )->value.ptr = url;
        emit_color( pc, P_BACKGROUND_GRADIENT, 0 );
        return 1;
    }
    if ( term->type == T_IDENT && TERM_IS( term, "none" ) ) {
        emit_keyword( pc, P_BACKGROUND_IMAGE, KW_none );
        emit_color( pc, P_BACKGROUND_GRADIENT, 0 );
        return 1;
    }
    if ( is_gradient( term ) && gradient_color( term, &color ) ) {
        emit_keyword( pc, P_BACKGROUND_IMAGE, KW_none );
        emit_color( pc, P_BACKGROUND_GRADIENT, color );
        return 1;
    }
    if ( term->type == T_FUNCTION && (TERM_IS( term, "image-set" ) || TERM_IS( term, "-webkit-image-set" )) ) {
        emit_keyword( pc, P_BACKGROUND_IMAGE, KW_none );
        emit_color( pc, P_BACKGROUND_GRADIENT, 0 );
        return 1;
    }
    return 0;
}

static int h_bg_image( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    TERM term;

    (void)def;
    pos = term_next( pos, end, &term );
    /* of several layers, the top one */
    return term_image( pc, &term );
}

/* a place along one axis: 1 and a declaration.  "axis" 0 is across. */
static int position_part( PCTX *pc, int axis, const TERM *term )
{
    int prop = axis == 0 ? P_BACKGROUND_POSITION_X : P_BACKGROUND_POSITION_Y;

    switch ( term_keyword( term ) ) {
    case KW_left: case KW_top:
        emit_length( pc, prop, 0, U_PCT );
        return 1;
    case KW_center:
        emit_length( pc, prop, FIX_INT( 50 ), U_PCT );
        return 1;
    case KW_right: case KW_bottom:
        emit_length( pc, prop, FIX_INT( 100 ), U_PCT );
        return 1;
    default:
        return term_length( pc, prop, term, LF_PERCENT | LF_NEGATIVE );
    }
}

static int position_pair( PCTX *pc, const TERM *first, const TERM *second )
{
    int kw_first = term_keyword( first ), kw_second = second->type == T_END ? KW_center : term_keyword( second );
    unsigned int before = pc->count;

    /* "top left" is "left top" */
    if ( kw_first == KW_top || kw_first == KW_bottom || kw_second == KW_left || kw_second == KW_right ) {
        const TERM *swap = first;

        if ( second->type == T_END ) {
            emit_length( pc, P_BACKGROUND_POSITION_X, FIX_INT( 50 ), U_PCT );
            return position_part( pc, 1, first );
        }
        first = second;
        second = swap;
    }
    if ( !position_part( pc, 0, first ) ) {
        pc->count = before;
        return 0;
    }
    if ( second->type == T_END ) {
        emit_length( pc, P_BACKGROUND_POSITION_Y, FIX_INT( 50 ), U_PCT );
        return 1;
    }
    if ( !position_part( pc, 1, second ) ) {
        pc->count = before;
        return 0;
    }
    return 1;
}

/* A place as it was written, in one to four terms.  With three or four
   ("right 10px top 5px") the edges are kept and the distances from
   them are not. */
static int position_terms( PCTX *pc, const TERM *terms, int count )
{
    TERM none, edges[2];
    int  index, kept = 0;

    none.type = T_END;
    if ( count <= 2 ) {
        return count > 0 && position_pair( pc, &terms[0], count == 2 ? &terms[1] : &none );
    }
    for ( index = 0; index < count && kept < 2; index++ ) {
        if ( term_keyword( &terms[index] ) >= 0 ) {
            edges[kept++] = terms[index];
        }
    }
    return kept > 0 && position_pair( pc, &edges[0], kept == 2 ? &edges[1] : &none );
}

static int h_bg_position( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    TERM terms[4];
    int  count = 0;

    (void)def;
    for ( ;; ) {
        TERM term;

        pos = term_next( pos, end, &term );
        if ( term.type == T_END || term.type == T_COMMA ) {
            break;              /* of several layers, the top one */
        }
        if ( count == 4 ) {
            return 0;
        }
        terms[count++] = term;
    }
    return position_terms( pc, terms, count );
}

static const uint8_t kw_bg_repeat[] = { KW_repeat, KW_repeat_x, KW_repeat_y, KW_no_repeat, KEND };

/* background: the color, the picture, how it repeats and where, of the
   top layer; the color of the bottom one */
static int h_background( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    unsigned int before = pc->count;
    uint32_t     color = 0;
    int          have_color = 0, current = 0, have_image = 0, have_repeat = 0, have_pos = 0;
    int          layer = 0, after_slash = 0, repeat = KW_repeat;
    TERM         term, place[4];

    (void)def;
    for ( ;; ) {
        int keyword;

        pos = term_next( pos, end, &term );
        if ( term.type == T_END ) {
            break;
        }
        if ( term.type == T_COMMA ) {
            layer++;
            after_slash = 0;
            continue;
        }
        if ( term.type == T_SLASH ) {
            after_slash = 1;            /* the size: stepped over */
            continue;
        }
        keyword = term_keyword( &term );
        if ( term_color( &term, &color, &current ) ) {
            have_color = 1;
            after_slash = 0;
            continue;
        }
        if ( layer > 0 ) {
            continue;
        }
        if ( !have_image && term_image( pc, &term ) ) {
            have_image = 1;
            after_slash = 0;
        } else if ( in_list( kw_bg_repeat, keyword ) ) {
            if ( !have_repeat ) {
                repeat = keyword;
                have_repeat = 1;
            }
            after_slash = 0;
        } else if ( keyword == KW_scroll || keyword == KW_fixed || keyword == KW_border_box ||
                    keyword == KW_padding_box || keyword == KW_content_box || keyword == KW_text ||
                    (term.type == T_IDENT && TERM_IS( &term, "local" )) ) {
            after_slash = 0;
        } else if ( after_slash ) {
            if ( keyword != KW_auto && keyword != KW_cover && keyword != KW_contain &&
                 term.type != T_DIMENSION && term.type != T_PERCENT && term.type != T_NUMBER &&
                 term.type != T_FUNCTION ) {
                pc->count = before;
                return 0;
            }
        } else if ( have_pos < 4 && (keyword == KW_left || keyword == KW_right || keyword == KW_top ||
                                     keyword == KW_bottom || keyword == KW_center ||
                                     term.type == T_DIMENSION || term.type == T_PERCENT ||
                                     term.type == T_NUMBER || term.type == T_FUNCTION) ) {
            place[have_pos++] = term;
        } else {
            pc->count = before;
            return 0;
        }
    }
    if ( !have_image ) {
        emit_keyword( pc, P_BACKGROUND_IMAGE, KW_none );
        emit_color( pc, P_BACKGROUND_GRADIENT, 0 );
    }
    emit_keyword( pc, P_BACKGROUND_REPEAT, repeat );
    if ( have_pos > 0 ) {
        if ( !position_terms( pc, place, have_pos ) ) {
            pc->count = before;
            return 0;
        }
    } else {
        emit_length( pc, P_BACKGROUND_POSITION_X, 0, U_PCT );
        emit_length( pc, P_BACKGROUND_POSITION_Y, 0, U_PCT );
    }
    if ( have_color ) {
        emit_term_color( pc, P_BACKGROUND_COLOR, color, current );
    } else {
        emit_color( pc, P_BACKGROUND_COLOR, 0 );
    }
    return 1;
}

static const uint8_t kw_font_size[] = {
    KW_xx_small, KW_x_small, KW_small, KW_medium, KW_large, KW_x_large, KW_xx_large, KW_xxx_large,
    KW_smaller, KW_larger, KEND };

static int h_font_weight( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    TERM term;
    int  keyword;

    (void)def;
    pos = term_next( pos, end, &term );
    if ( !at_end( pos, end ) ) {
        return 0;
    }
    keyword = term_keyword( &term );
    if ( keyword == KW_normal || keyword == KW_bold || keyword == KW_bolder || keyword == KW_lighter ) {
        emit_keyword( pc, P_FONT_WEIGHT, keyword );
        return 1;
    }
    if ( term.type == T_NUMBER && term.num >= FIX_INT( 1 ) && term.num <= FIX_INT( 1000 ) ) {
        emit( pc, P_FONT_WEIGHT, VT_INTEGER )->value.num = term.num >> 16;
        return 1;
    }
    return 0;
}

/* the families from "pos" on: names with a NUL after each, in lower
   case, and one more NUL */
static int font_families( PCTX *pc, const char *pos, const char *end )
{
    char        *list = (char *)arena_alloc( pc->arena, (unsigned int)(end - pos) * 2 + 2 ), *dst = list;
    int          count = 0, in_name = 0;
    TERM         term;

    for ( ;; ) {
        pos = term_next( pos, end, &term );
        if ( term.type == T_END || term.type == T_COMMA ) {
            if ( in_name ) {
                *dst++ = 0;
                count++;
                in_name = 0;
            }
            if ( term.type == T_END ) {
                break;
            }
            continue;
        }
        if ( term.type == T_STRING ) {
            char        *name = css_string( pc->arena, term.text, term.len );
            unsigned int i, len = str_len( name );

            if ( in_name ) {
                return 0;
            }
            for ( i = 0; i < len; i++ ) {
                *dst++ = (char)ch_lower( (uint8_t)name[i] );
            }
            in_name = 1;
        } else if ( term.type == T_IDENT ) {
            unsigned int i;

            if ( in_name ) {
                *dst++ = ' ';   /* a name of several words */
            }
            for ( i = 0; i < term.len; i++ ) {
                *dst++ = (char)ch_lower( (uint8_t)term.text[i] );
            }
            in_name = 1;
        } else {
            return 0;
        }
    }
    if ( count == 0 ) {
        return 0;
    }
    *dst = 0;
    emit( pc, P_FONT_FAMILY, VT_FONTS )->value.ptr = list;
    return 1;
}

static int h_font_family( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    (void)def;
    return font_families( pc, pos, end );
}

/* font: [style] [weight] size[/line-height] family */
static int h_font( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    static const PROPDEF size_def = { "", NULL, P_FONT_SIZE, LF_PERCENT, kw_font_size };
    unsigned int before = pc->count;
    int          style = KW_normal, weight = KW_normal, weight_number = 0, keyword;
    TERM         term;
    const char  *next;

    (void)def;
    next = term_next( pos, end, &term );
    keyword = term_keyword( &term );
    if ( at_end( next, end ) &&
         (keyword == KW_caption || keyword == KW_icon || keyword == KW_menu || keyword == KW_message_box ||
          keyword == KW_small_caption || keyword == KW_status_bar) ) {
        static const char system_font[] = "sans-serif\0";

        emit_keyword( pc, P_FONT_STYLE, KW_normal );
        emit_keyword( pc, P_FONT_WEIGHT, KW_normal );
        emit_length( pc, P_FONT_SIZE, FIX_INT( 13 ), U_PX );
        emit_keyword( pc, P_LINE_HEIGHT, KW_normal );
        emit( pc, P_FONT_FAMILY, VT_FONTS )->value.ptr = system_font;
        return 1;
    }
    for ( ;; ) {
        next = term_next( pos, end, &term );
        keyword = term_keyword( &term );
        if ( keyword == KW_italic || keyword == KW_oblique ) {
            style = keyword;
        } else if ( keyword == KW_bold || keyword == KW_bolder || keyword == KW_lighter ) {
            weight = keyword;
        } else if ( keyword == KW_normal || keyword == KW_small_caps ) {
            /* nothing to set */
        } else if ( term.type == T_NUMBER && term.whole && term.num >= FIX_INT( 1 ) &&
                    term.num <= FIX_INT( 1000 ) ) {
            weight_number = term.num >> 16;
        } else {
            break;
        }
        pos = next;
    }
    emit_keyword( pc, P_FONT_STYLE, style );
    if ( weight_number != 0 ) {
        emit( pc, P_FONT_WEIGHT, VT_INTEGER )->value.num = weight_number;
    } else {
        emit_keyword( pc, P_FONT_WEIGHT, weight );
    }
    if ( !one_length( pc, &size_def, P_FONT_SIZE, &term ) ) {
        pc->count = before;
        return 0;
    }
    pos = next;
    next = term_next( pos, end, &term );
    if ( term.type == T_SLASH ) {
        pos = term_next( next, end, &term );
        if ( term_keyword( &term ) == KW_normal ) {
            emit_keyword( pc, P_LINE_HEIGHT, KW_normal );
        } else if ( !term_length( pc, P_LINE_HEIGHT, &term, LF_PERCENT | LF_NUMBER ) ) {
            pc->count = before;
            return 0;
        }
    } else {
        emit_keyword( pc, P_LINE_HEIGHT, KW_normal );
    }
    if ( !font_families( pc, pos, end ) ) {
        pc->count = before;
        return 0;
    }
    return 1;
}

static const uint8_t kw_valign[] = {
    KW_baseline, KW_sub, KW_super, KW_top, KW_text_top, KW_middle, KW_bottom, KW_text_bottom, KEND };
static const uint8_t kw_list_type[] = {
    KW_none, KW_disc, KW_circle, KW_square, KW_decimal, KW_decimal_leading_zero, KW_lower_alpha,
    KW_upper_alpha, KW_lower_latin, KW_upper_latin, KW_lower_roman, KW_upper_roman,
    KW_disclosure_open, KW_disclosure_closed, KEND };
static const uint8_t kw_list_pos[] = { KW_inside, KW_outside, KEND };

static int list_type_term( PCTX *pc, const TERM *term )
{
    int keyword = term_keyword( term );

    if ( in_list( kw_list_type, keyword ) ) {
        emit_keyword( pc, P_LIST_STYLE_TYPE, keyword );
        return 1;
    }
    if ( term->type == T_STRING ) {
        emit( pc, P_LIST_STYLE_TYPE, VT_STRING )->value.ptr = css_string( pc->arena, term->text, term->len );
        return 1;
    }
    return 0;
}

static int h_list_type( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    TERM term;

    (void)def;
    pos = term_next( pos, end, &term );
    return at_end( pos, end ) && list_type_term( pc, &term );
}

static int h_list_style( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    unsigned int before = pc->count;
    int          have_type = 0, have_pos = 0, nones = 0;
    TERM         term;

    (void)def;
    for ( ;; ) {
        int keyword;

        pos = term_next( pos, end, &term );
        if ( term.type == T_END ) {
            break;
        }
        keyword = term_keyword( &term );
        if ( keyword == KW_none ) {
            nones++;
        } else if ( !have_pos && in_list( kw_list_pos, keyword ) ) {
            emit_keyword( pc, P_LIST_STYLE_POSITION, keyword );
            have_pos = 1;
        } else if ( !have_type && list_type_term( pc, &term ) ) {
            have_type = 1;
        } else if ( term.type == T_FUNCTION && TERM_IS( &term, "url" ) ) {
            /* a picture for a bullet: the bullet is kept */
        } else {
            pc->count = before;
            return 0;
        }
    }
    if ( !have_type ) {
        emit_keyword( pc, P_LIST_STYLE_TYPE, nones > 0 ? KW_none : KW_disc );
    }
    if ( !have_pos ) {
        emit_keyword( pc, P_LIST_STYLE_POSITION, KW_outside );
    }
    return 1;
}

/* text-decoration: the lines, and a color if there is one */
static int h_text_decoration( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    uint32_t color = 0;
    int      lines = 0, have_color = 0, current = 0, any = 0;
    TERM     term;

    for ( ;; ) {
        int keyword;

        pos = term_next( pos, end, &term );
        if ( term.type == T_END ) {
            break;
        }
        keyword = term_keyword( &term );
        any = 1;
        if ( keyword == KW_underline ) {
            lines |= 1;
        } else if ( keyword == KW_overline ) {
            lines |= 2;
        } else if ( keyword == KW_line_through ) {
            lines |= 4;
        } else if ( keyword == KW_none || keyword == KW_blink ) {
            /* no line */
        } else if ( def->prop == P_NONE && (keyword == KW_solid || keyword == KW_double || keyword == KW_dotted ||
                                            keyword == KW_dashed || keyword == KW_wavy || keyword == KW_auto ||
                                            term.type == T_DIMENSION || term.type == T_PERCENT ||
                                            (term.type == T_IDENT && TERM_IS( &term, "from-font" ))) ) {
            /* the line's kind and thickness: one kind is drawn */
        } else if ( def->prop == P_NONE && !have_color && term_color( &term, &color, &current ) ) {
            have_color = 1;
        } else {
            return 0;
        }
    }
    if ( !any ) {
        return 0;
    }
    emit( pc, P_TEXT_DECORATION_LINE, VT_INTEGER )->value.num = lines;
    if ( def->prop == P_NONE ) {
        /* the shorthand sets the color too: the text's when none is named */
        emit_term_color( pc, P_TEXT_DECORATION_COLOR, color, !have_color || current );
    }
    return 1;
}

/* flex: none | auto | grow [shrink] [basis] */
static int h_flex( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    unsigned int before = pc->count;
    FIX          grow = FIX_ONE, shrink = FIX_ONE;
    int          numbers = 0, have_basis = 0, keyword;
    TERM         term, basis;
    const char  *next;

    (void)def;
    next = term_next( pos, end, &term );
    keyword = term_keyword( &term );
    if ( at_end( next, end ) && (keyword == KW_none || keyword == KW_auto || keyword == KW_initial) ) {
        emit( pc, P_FLEX_GROW, VT_NUMBER )->value.num = keyword == KW_auto ? FIX_ONE : 0;
        emit( pc, P_FLEX_SHRINK, VT_NUMBER )->value.num = keyword == KW_none ? 0 : FIX_ONE;
        emit_keyword( pc, P_FLEX_BASIS, KW_auto );
        return 1;
    }
    basis.type = T_END;
    for ( ;; ) {
        pos = term_next( pos, end, &term );
        if ( term.type == T_END ) {
            break;
        }
        if ( term.type == T_NUMBER && term.num >= 0 && numbers < 2 ) {
            if ( numbers == 0 ) {
                grow = term.num;
            } else {
                shrink = term.num;
            }
            numbers++;
        } else if ( !have_basis ) {
            basis = term;
            have_basis = 1;
        } else {
            return 0;
        }
    }
    if ( numbers == 0 && !have_basis ) {
        return 0;
    }
    emit( pc, P_FLEX_GROW, VT_NUMBER )->value.num = grow;
    emit( pc, P_FLEX_SHRINK, VT_NUMBER )->value.num = shrink;
    if ( !have_basis ) {
        emit_length( pc, P_FLEX_BASIS, 0, U_PCT );
    } else {
        keyword = term_keyword( &basis );
        if ( keyword == KW_auto || keyword == KW_content || keyword == KW_min_content ||
             keyword == KW_max_content || keyword == KW_fit_content ) {
            emit_keyword( pc, P_FLEX_BASIS, keyword );
        } else if ( !term_length( pc, P_FLEX_BASIS, &basis, LF_PERCENT ) ) {
            pc->count = before;
            return 0;
        }
    }
    return 1;
}

static const uint8_t kw_flex_direction[] = { KW_row, KW_row_reverse, KW_column, KW_column_reverse, KEND };
static const uint8_t kw_flex_wrap[] = { KW_nowrap, KW_wrap, KW_wrap_reverse, KEND };

static int h_flex_flow( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    unsigned int before = pc->count;
    int          have_dir = 0, have_wrap = 0;
    TERM         term;

    (void)def;
    for ( ;; ) {
        int keyword;

        pos = term_next( pos, end, &term );
        if ( term.type == T_END ) {
            break;
        }
        keyword = term_keyword( &term );
        if ( !have_dir && in_list( kw_flex_direction, keyword ) ) {
            emit_keyword( pc, P_FLEX_DIRECTION, keyword );
            have_dir = 1;
        } else if ( !have_wrap && in_list( kw_flex_wrap, keyword ) ) {
            emit_keyword( pc, P_FLEX_WRAP, keyword );
            have_wrap = 1;
        } else {
            pc->count = before;
            return 0;
        }
    }
    if ( !have_dir && !have_wrap ) {
        return 0;
    }
    if ( !have_dir ) {
        emit_keyword( pc, P_FLEX_DIRECTION, KW_row );
    }
    if ( !have_wrap ) {
        emit_keyword( pc, P_FLEX_WRAP, KW_nowrap );
    }
    return 1;
}

/* one value or two for the two properties of the list: gap, overflow,
   border-spacing */
static int h_two( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    PROPDEF  each = *def;
    TERM     first, second;
    unsigned int before = pc->count;
    const uint8_t *props = def->list;

    each.list = def->prop == P_OVERFLOW_X ? props + 3 : NULL;
    pos = term_next( pos, end, &first );
    pos = term_next( pos, end, &second );
    if ( first.type == T_END || !at_end( pos, end ) ) {
        return 0;
    }
    if ( second.type == T_END ) {
        second = first;
    }
    if ( def->prop == P_OVERFLOW_X ) {
        int kw_first = term_keyword( &first ), kw_second = term_keyword( &second );

        if ( !in_list( each.list, kw_first ) || !in_list( each.list, kw_second ) ) {
            return 0;
        }
        emit_keyword( pc, props[0], kw_first );
        emit_keyword( pc, props[1], kw_second );
        return 1;
    }
    if ( one_length( pc, &each, props[0], &first ) && one_length( pc, &each, props[1], &second ) ) {
        return 1;
    }
    pc->count = before;
    return 0;
}

/* content: strings, attr( name ), quotes; none and normal */
static int h_content( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    CONTENT *first = NULL, **link = &first, *item;
    TERM     term;
    int      keyword, count = 0;

    (void)def;
    for ( ;; ) {
        pos = term_next( pos, end, &term );
        if ( term.type == T_END || term.type == T_SLASH ) {
            break;              /* after a slash comes what a screen reader says */
        }
        keyword = term_keyword( &term );
        if ( count == 0 && (keyword == KW_none || keyword == KW_normal) && at_end( pos, end ) ) {
            emit_keyword( pc, P_CONTENT, keyword );
            return 1;
        }
        item = (CONTENT *)arena_alloc( pc->arena, sizeof( CONTENT ) );
        if ( term.type == T_STRING ) {
            item->kind = CI_STRING;
            item->text = css_string( pc->arena, term.text, term.len );
        } else if ( term.type == T_FUNCTION && TERM_IS( &term, "attr" ) ) {
            const char *name = term.args, *stop;

            while ( name < term.args_end && IS_SPACE( *name ) ) {
                name++;
            }
            stop = name;
            while ( stop < term.args_end && css_name_char( *stop ) ) {
                stop++;
            }
            item->kind = CI_ATTR;
            item->attr = atom_lower( name, (unsigned int)(stop - name) );
        } else if ( keyword == KW_open_quote ) {
            item->kind = CI_OPEN_QUOTE;
        } else if ( keyword == KW_close_quote ) {
            item->kind = CI_CLOSE_QUOTE;
        } else if ( keyword == KW_no_open_quote || keyword == KW_no_close_quote ||
                    (term.type == T_FUNCTION && (TERM_IS( &term, "counter" ) || TERM_IS( &term, "counters" ))) ) {
            item->kind = CI_STRING;
            item->text = "";
        } else if ( term.type == T_FUNCTION && TERM_IS( &term, "url" ) ) {
            item->kind = CI_STRING;
            item->text = "";
        } else {
            return 0;
        }
        *link = item;
        link = &item->next;
        count++;
    }
    if ( count == 0 ) {
        return 0;
    }
    emit( pc, P_CONTENT, VT_CONTENT )->value.ptr = first;
    return 1;
}

/* a color or none, for an SVG's fill and stroke */
static int h_paint( PCTX *pc, const PROPDEF *def, const char *pos, const char *end )
{
    TERM term;

    term_next( pos, end, &term );
    if ( term_keyword( &term ) == KW_none ) {
        emit_keyword( pc, def->prop, KW_none );
        return 1;
    }
    return h_color( pc, def, pos, end );
}

/* the keywords each plain property takes */
static const uint8_t kw_position[] = { KW_static, KW_relative, KW_absolute, KW_fixed, KW_sticky, KEND };
static const uint8_t kw_float[] = { KW_none, KW_left, KW_right, KEND };
static const uint8_t kw_clear[] = { KW_none, KW_left, KW_right, KW_both, KEND };
static const uint8_t kw_visibility[] = { KW_visible, KW_hidden, KW_collapse, KEND };
static const uint8_t kw_box_sizing[] = { KW_content_box, KW_border_box, KEND };
static const uint8_t kw_auto[] = { KW_auto, KEND };
static const uint8_t kw_size[] = { KW_auto, KW_min_content, KW_max_content, KW_fit_content, KEND };
static const uint8_t kw_max_size[] = { KW_none, KW_min_content, KW_max_content, KW_fit_content, KEND };
static const uint8_t kw_normal[] = { KW_normal, KEND };
static const uint8_t kw_font_style[] = { KW_normal, KW_italic, KW_oblique, KEND };
static const uint8_t kw_text_align[] = {
    KW_left, KW_right, KW_center, KW_justify, KW_start, KW_end, KW_match_parent, KEND };
static const uint8_t kw_text_transform[] = { KW_none, KW_uppercase, KW_lowercase, KW_capitalize, KEND };
static const uint8_t kw_white_space[] = {
    KW_normal, KW_nowrap, KW_pre, KW_pre_wrap, KW_pre_line, KW_break_spaces, KEND };
static const uint8_t kw_word_break[] = { KW_normal, KW_break_all, KW_keep_all, KW_break_word, KEND };
static const uint8_t kw_overflow_wrap[] = { KW_normal, KW_break_word, KW_anywhere, KEND };
static const uint8_t kw_text_overflow[] = { KW_clip, KW_ellipsis, KEND };
static const uint8_t kw_overflow[] = { KW_visible, KW_hidden, KW_scroll, KW_auto, KW_clip, KEND };
static const uint8_t kw_border_collapse[] = { KW_collapse, KW_separate, KEND };
static const uint8_t kw_table_layout[] = { KW_auto, KW_fixed, KEND };
static const uint8_t kw_caption_side[] = { KW_top, KW_bottom, KEND };
static const uint8_t kw_justify[] = {
    KW_normal, KW_flex_start, KW_flex_end, KW_center, KW_space_between, KW_space_around,
    KW_space_evenly, KW_start, KW_end, KW_left, KW_right, KW_stretch, KEND };
static const uint8_t kw_align_items[] = {
    KW_normal, KW_stretch, KW_flex_start, KW_flex_end, KW_center, KW_baseline, KW_start, KW_end,
    KW_self_start, KW_self_end, KEND };
static const uint8_t kw_align_self[] = {
    KW_auto, KW_normal, KW_stretch, KW_flex_start, KW_flex_end, KW_center, KW_baseline, KW_start,
    KW_end, KW_self_start, KW_self_end, KEND };
static const uint8_t kw_align_content[] = {
    KW_normal, KW_stretch, KW_flex_start, KW_flex_end, KW_center, KW_space_between, KW_space_around,
    KW_space_evenly, KW_start, KW_end, KEND };
static const uint8_t kw_cursor[] = { KW_auto, KW_default, KW_pointer, KW_text, KW_none, KEND };
static const uint8_t kw_basis[] = {
    KW_auto, KW_content, KW_min_content, KW_max_content, KW_fit_content, KEND };

/* the sides a border shorthand sets, and the properties of a pair */
static const uint8_t sides_all[] = { 0, 1, 2, 3, KEND };
static const uint8_t sides_top[] = { 0, KEND };
static const uint8_t sides_right[] = { 1, KEND };
static const uint8_t sides_bottom[] = { 2, KEND };
static const uint8_t sides_left[] = { 3, KEND };
static const uint8_t sides_block[] = { 0, 2, KEND };
static const uint8_t sides_inline[] = { 3, 1, KEND };
static const uint8_t pair_margin_inline[] = { P_MARGIN_LEFT, P_MARGIN_RIGHT };
static const uint8_t pair_margin_block[] = { P_MARGIN_TOP, P_MARGIN_BOTTOM };
static const uint8_t pair_padding_inline[] = { P_PADDING_LEFT, P_PADDING_RIGHT };
static const uint8_t pair_padding_block[] = { P_PADDING_TOP, P_PADDING_BOTTOM };
static const uint8_t pair_inset_inline[] = { P_LEFT, P_RIGHT };
static const uint8_t pair_inset_block[] = { P_TOP, P_BOTTOM };
static const uint8_t two_gap[] = { P_ROW_GAP, P_COLUMN_GAP };
static const uint8_t two_spacing[] = { P_BORDER_SPACING_H, P_BORDER_SPACING_V };
static const uint8_t two_overflow[] = { P_OVERFLOW_X, P_OVERFLOW_Y, 0,
                                        KW_visible, KW_hidden, KW_scroll, KW_auto, KW_clip, KEND };

/* the longhands of each shorthand, for "margin: inherit" */
static const uint8_t longs_margin[] = { P_MARGIN_TOP, P_MARGIN_RIGHT, P_MARGIN_BOTTOM, P_MARGIN_LEFT, 0 };
static const uint8_t longs_padding[] = { P_PADDING_TOP, P_PADDING_RIGHT, P_PADDING_BOTTOM, P_PADDING_LEFT, 0 };
static const uint8_t longs_inset[] = { P_TOP, P_RIGHT, P_BOTTOM, P_LEFT, 0 };
static const uint8_t longs_border[] = {
    P_BORDER_TOP_WIDTH, P_BORDER_RIGHT_WIDTH, P_BORDER_BOTTOM_WIDTH, P_BORDER_LEFT_WIDTH,
    P_BORDER_TOP_STYLE, P_BORDER_RIGHT_STYLE, P_BORDER_BOTTOM_STYLE, P_BORDER_LEFT_STYLE,
    P_BORDER_TOP_COLOR, P_BORDER_RIGHT_COLOR, P_BORDER_BOTTOM_COLOR, P_BORDER_LEFT_COLOR, 0 };
static const uint8_t longs_border_width[] = {
    P_BORDER_TOP_WIDTH, P_BORDER_RIGHT_WIDTH, P_BORDER_BOTTOM_WIDTH, P_BORDER_LEFT_WIDTH, 0 };
static const uint8_t longs_border_style[] = {
    P_BORDER_TOP_STYLE, P_BORDER_RIGHT_STYLE, P_BORDER_BOTTOM_STYLE, P_BORDER_LEFT_STYLE, 0 };
static const uint8_t longs_border_color[] = {
    P_BORDER_TOP_COLOR, P_BORDER_RIGHT_COLOR, P_BORDER_BOTTOM_COLOR, P_BORDER_LEFT_COLOR, 0 };
static const uint8_t longs_border_top[] = { P_BORDER_TOP_WIDTH, P_BORDER_TOP_STYLE, P_BORDER_TOP_COLOR, 0 };
static const uint8_t longs_border_right[] = { P_BORDER_RIGHT_WIDTH, P_BORDER_RIGHT_STYLE, P_BORDER_RIGHT_COLOR, 0 };
static const uint8_t longs_border_bottom[] = { P_BORDER_BOTTOM_WIDTH, P_BORDER_BOTTOM_STYLE, P_BORDER_BOTTOM_COLOR, 0 };
static const uint8_t longs_border_left[] = { P_BORDER_LEFT_WIDTH, P_BORDER_LEFT_STYLE, P_BORDER_LEFT_COLOR, 0 };
static const uint8_t longs_background[] = {
    P_BACKGROUND_COLOR, P_BACKGROUND_IMAGE, P_BACKGROUND_REPEAT, P_BACKGROUND_POSITION_X,
    P_BACKGROUND_POSITION_Y, P_BACKGROUND_GRADIENT, 0 };
static const uint8_t longs_bg_position[] = { P_BACKGROUND_POSITION_X, P_BACKGROUND_POSITION_Y, 0 };
static const uint8_t longs_bg_image[] = { P_BACKGROUND_IMAGE, P_BACKGROUND_GRADIENT, 0 };
static const uint8_t longs_font[] = {
    P_FONT_STYLE, P_FONT_WEIGHT, P_FONT_SIZE, P_LINE_HEIGHT, P_FONT_FAMILY, 0 };
static const uint8_t longs_list_style[] = { P_LIST_STYLE_TYPE, P_LIST_STYLE_POSITION, 0 };
static const uint8_t longs_text_decoration[] = { P_TEXT_DECORATION_LINE, P_TEXT_DECORATION_COLOR, 0 };
static const uint8_t longs_flex[] = { P_FLEX_GROW, P_FLEX_SHRINK, P_FLEX_BASIS, 0 };
static const uint8_t longs_flex_flow[] = { P_FLEX_DIRECTION, P_FLEX_WRAP, 0 };
static const uint8_t longs_gap[] = { P_ROW_GAP, P_COLUMN_GAP, 0 };
static const uint8_t longs_overflow[] = { P_OVERFLOW_X, P_OVERFLOW_Y, 0 };
static const uint8_t longs_spacing[] = { P_BORDER_SPACING_H, P_BORDER_SPACING_V, 0 };
static const uint8_t longs_margin_inline[] = { P_MARGIN_LEFT, P_MARGIN_RIGHT, 0 };
static const uint8_t longs_margin_block[] = { P_MARGIN_TOP, P_MARGIN_BOTTOM, 0 };
static const uint8_t longs_padding_inline[] = { P_PADDING_LEFT, P_PADDING_RIGHT, 0 };
static const uint8_t longs_padding_block[] = { P_PADDING_TOP, P_PADDING_BOTTOM, 0 };
static const uint8_t longs_inset_inline[] = { P_LEFT, P_RIGHT, 0 };
static const uint8_t longs_inset_block[] = { P_TOP, P_BOTTOM, 0 };
static const uint8_t longs_border_block[] = {
    P_BORDER_TOP_WIDTH, P_BORDER_TOP_STYLE, P_BORDER_TOP_COLOR,
    P_BORDER_BOTTOM_WIDTH, P_BORDER_BOTTOM_STYLE, P_BORDER_BOTTOM_COLOR, 0 };
static const uint8_t longs_border_inline[] = {
    P_BORDER_LEFT_WIDTH, P_BORDER_LEFT_STYLE, P_BORDER_LEFT_COLOR,
    P_BORDER_RIGHT_WIDTH, P_BORDER_RIGHT_STYLE, P_BORDER_RIGHT_COLOR, 0 };

typedef struct {
    PROPDEF        def;
    const uint8_t *longs;       /* NULL for a longhand */
} PROPROW;

#define LONGHAND( name, handler, prop, flags, list )        { { name, handler, prop, flags, list }, NULL }
#define SHORTHAND( name, handler, prop, flags, list, longs ) { { name, handler, prop, flags, list }, longs }

static const PROPROW prop_rows[] = {
    LONGHAND( "display", h_display, P_DISPLAY, 0, kw_display ),
    LONGHAND( "position", h_keyword, P_POSITION, 0, kw_position ),
    LONGHAND( "float", h_keyword, P_FLOAT, 0, kw_float ),
    LONGHAND( "clear", h_keyword, P_CLEAR, 0, kw_clear ),
    LONGHAND( "visibility", h_keyword, P_VISIBILITY, 0, kw_visibility ),
    LONGHAND( "box-sizing", h_keyword, P_BOX_SIZING, 0, kw_box_sizing ),
    LONGHAND( "top", h_length, P_TOP, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "right", h_length, P_RIGHT, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "bottom", h_length, P_BOTTOM, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "left", h_length, P_LEFT, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "inset-block-start", h_length, P_TOP, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "inset-inline-end", h_length, P_RIGHT, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "inset-block-end", h_length, P_BOTTOM, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "inset-inline-start", h_length, P_LEFT, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    SHORTHAND( "inset", h_sides, P_TOP, LF_PERCENT | LF_NEGATIVE, kw_auto, longs_inset ),
    SHORTHAND( "inset-inline", h_pair, P_LEFT, LF_PERCENT | LF_NEGATIVE | LF_AUTO, pair_inset_inline, longs_inset_inline ),
    SHORTHAND( "inset-block", h_pair, P_TOP, LF_PERCENT | LF_NEGATIVE | LF_AUTO, pair_inset_block, longs_inset_block ),
    LONGHAND( "width", h_length, P_WIDTH, LF_PERCENT, kw_size ),
    LONGHAND( "height", h_length, P_HEIGHT, LF_PERCENT, kw_size ),
    LONGHAND( "min-width", h_length, P_MIN_WIDTH, LF_PERCENT, kw_size ),
    LONGHAND( "min-height", h_length, P_MIN_HEIGHT, LF_PERCENT, kw_size ),
    LONGHAND( "max-width", h_length, P_MAX_WIDTH, LF_PERCENT, kw_max_size ),
    LONGHAND( "max-height", h_length, P_MAX_HEIGHT, LF_PERCENT, kw_max_size ),
    LONGHAND( "inline-size", h_length, P_WIDTH, LF_PERCENT, kw_size ),
    LONGHAND( "block-size", h_length, P_HEIGHT, LF_PERCENT, kw_size ),
    LONGHAND( "min-inline-size", h_length, P_MIN_WIDTH, LF_PERCENT, kw_size ),
    LONGHAND( "min-block-size", h_length, P_MIN_HEIGHT, LF_PERCENT, kw_size ),
    LONGHAND( "max-inline-size", h_length, P_MAX_WIDTH, LF_PERCENT, kw_max_size ),
    LONGHAND( "max-block-size", h_length, P_MAX_HEIGHT, LF_PERCENT, kw_max_size ),
    LONGHAND( "margin-top", h_length, P_MARGIN_TOP, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "margin-right", h_length, P_MARGIN_RIGHT, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "margin-bottom", h_length, P_MARGIN_BOTTOM, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "margin-left", h_length, P_MARGIN_LEFT, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "margin-block-start", h_length, P_MARGIN_TOP, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "margin-inline-end", h_length, P_MARGIN_RIGHT, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "margin-block-end", h_length, P_MARGIN_BOTTOM, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    LONGHAND( "margin-inline-start", h_length, P_MARGIN_LEFT, LF_PERCENT | LF_NEGATIVE, kw_auto ),
    SHORTHAND( "margin", h_sides, P_MARGIN_TOP, LF_PERCENT | LF_NEGATIVE, kw_auto, longs_margin ),
    SHORTHAND( "margin-inline", h_pair, P_MARGIN_LEFT, LF_PERCENT | LF_NEGATIVE | LF_AUTO, pair_margin_inline, longs_margin_inline ),
    SHORTHAND( "margin-block", h_pair, P_MARGIN_TOP, LF_PERCENT | LF_NEGATIVE | LF_AUTO, pair_margin_block, longs_margin_block ),
    LONGHAND( "padding-top", h_length, P_PADDING_TOP, LF_PERCENT, NULL ),
    LONGHAND( "padding-right", h_length, P_PADDING_RIGHT, LF_PERCENT, NULL ),
    LONGHAND( "padding-bottom", h_length, P_PADDING_BOTTOM, LF_PERCENT, NULL ),
    LONGHAND( "padding-left", h_length, P_PADDING_LEFT, LF_PERCENT, NULL ),
    LONGHAND( "padding-block-start", h_length, P_PADDING_TOP, LF_PERCENT, NULL ),
    LONGHAND( "padding-inline-end", h_length, P_PADDING_RIGHT, LF_PERCENT, NULL ),
    LONGHAND( "padding-block-end", h_length, P_PADDING_BOTTOM, LF_PERCENT, NULL ),
    LONGHAND( "padding-inline-start", h_length, P_PADDING_LEFT, LF_PERCENT, NULL ),
    SHORTHAND( "padding", h_sides, P_PADDING_TOP, LF_PERCENT, NULL, longs_padding ),
    SHORTHAND( "padding-inline", h_pair, P_PADDING_LEFT, LF_PERCENT, pair_padding_inline, longs_padding_inline ),
    SHORTHAND( "padding-block", h_pair, P_PADDING_TOP, LF_PERCENT, pair_padding_block, longs_padding_block ),
    LONGHAND( "border-top-width", h_length, P_BORDER_TOP_WIDTH, 0, kw_border_width ),
    LONGHAND( "border-right-width", h_length, P_BORDER_RIGHT_WIDTH, 0, kw_border_width ),
    LONGHAND( "border-bottom-width", h_length, P_BORDER_BOTTOM_WIDTH, 0, kw_border_width ),
    LONGHAND( "border-left-width", h_length, P_BORDER_LEFT_WIDTH, 0, kw_border_width ),
    LONGHAND( "border-top-style", h_keyword, P_BORDER_TOP_STYLE, 0, kw_border_style ),
    LONGHAND( "border-right-style", h_keyword, P_BORDER_RIGHT_STYLE, 0, kw_border_style ),
    LONGHAND( "border-bottom-style", h_keyword, P_BORDER_BOTTOM_STYLE, 0, kw_border_style ),
    LONGHAND( "border-left-style", h_keyword, P_BORDER_LEFT_STYLE, 0, kw_border_style ),
    LONGHAND( "border-top-color", h_color, P_BORDER_TOP_COLOR, 0, NULL ),
    LONGHAND( "border-right-color", h_color, P_BORDER_RIGHT_COLOR, 0, NULL ),
    LONGHAND( "border-bottom-color", h_color, P_BORDER_BOTTOM_COLOR, 0, NULL ),
    LONGHAND( "border-left-color", h_color, P_BORDER_LEFT_COLOR, 0, NULL ),
    SHORTHAND( "border-width", h_sides, P_BORDER_TOP_WIDTH, 0, kw_border_width, longs_border_width ),
    SHORTHAND( "border-style", h_sides, P_BORDER_TOP_STYLE, LF_NOLEN, kw_border_style, longs_border_style ),
    SHORTHAND( "border-color", h_side_colors, P_BORDER_TOP_COLOR, 0, NULL, longs_border_color ),
    SHORTHAND( "border", h_border, P_BORDER_TOP_WIDTH, 0, sides_all, longs_border ),
    SHORTHAND( "border-top", h_border, P_BORDER_TOP_WIDTH, 0, sides_top, longs_border_top ),
    SHORTHAND( "border-right", h_border, P_BORDER_RIGHT_WIDTH, 0, sides_right, longs_border_right ),
    SHORTHAND( "border-bottom", h_border, P_BORDER_BOTTOM_WIDTH, 0, sides_bottom, longs_border_bottom ),
    SHORTHAND( "border-left", h_border, P_BORDER_LEFT_WIDTH, 0, sides_left, longs_border_left ),
    SHORTHAND( "border-block-start", h_border, P_BORDER_TOP_WIDTH, 0, sides_top, longs_border_top ),
    SHORTHAND( "border-inline-end", h_border, P_BORDER_RIGHT_WIDTH, 0, sides_right, longs_border_right ),
    SHORTHAND( "border-block-end", h_border, P_BORDER_BOTTOM_WIDTH, 0, sides_bottom, longs_border_bottom ),
    SHORTHAND( "border-inline-start", h_border, P_BORDER_LEFT_WIDTH, 0, sides_left, longs_border_left ),
    SHORTHAND( "border-block", h_border, P_BORDER_TOP_WIDTH, 0, sides_block, longs_border_block ),
    SHORTHAND( "border-inline", h_border, P_BORDER_LEFT_WIDTH, 0, sides_inline, longs_border_inline ),
    LONGHAND( "color", h_color, P_COLOR, 0, NULL ),
    LONGHAND( "background-color", h_color, P_BACKGROUND_COLOR, 0, NULL ),
    SHORTHAND( "background-image", h_bg_image, P_BACKGROUND_IMAGE, 0, NULL, longs_bg_image ),
    LONGHAND( "background-repeat", h_keyword, P_BACKGROUND_REPEAT, 0, kw_bg_repeat ),
    SHORTHAND( "background-position", h_bg_position, P_BACKGROUND_POSITION_X, 0, NULL, longs_bg_position ),
    LONGHAND( "background-position-x", h_length, P_BACKGROUND_POSITION_X, LF_PERCENT | LF_NEGATIVE, NULL ),
    LONGHAND( "background-position-y", h_length, P_BACKGROUND_POSITION_Y, LF_PERCENT | LF_NEGATIVE, NULL ),
    SHORTHAND( "background", h_background, P_BACKGROUND_COLOR, 0, NULL, longs_background ),
    LONGHAND( "font-family", h_font_family, P_FONT_FAMILY, 0, NULL ),
    LONGHAND( "font-size", h_length, P_FONT_SIZE, LF_PERCENT, kw_font_size ),
    LONGHAND( "font-weight", h_font_weight, P_FONT_WEIGHT, 0, NULL ),
    LONGHAND( "font-style", h_keyword, P_FONT_STYLE, 0, kw_font_style ),
    SHORTHAND( "font", h_font, P_FONT_STYLE, 0, NULL, longs_font ),
    LONGHAND( "line-height", h_length, P_LINE_HEIGHT, LF_PERCENT | LF_NUMBER, kw_normal ),
    LONGHAND( "text-align", h_keyword, P_TEXT_ALIGN, 0, kw_text_align ),
    LONGHAND( "text-decoration-line", h_text_decoration, P_TEXT_DECORATION_LINE, 0, NULL ),
    LONGHAND( "text-decoration-color", h_color, P_TEXT_DECORATION_COLOR, 0, NULL ),
    SHORTHAND( "text-decoration", h_text_decoration, P_NONE, 0, NULL, longs_text_decoration ),
    LONGHAND( "text-transform", h_keyword, P_TEXT_TRANSFORM, 0, kw_text_transform ),
    LONGHAND( "text-indent", h_length, P_TEXT_INDENT, LF_PERCENT | LF_NEGATIVE, NULL ),
    LONGHAND( "white-space", h_keyword, P_WHITE_SPACE, 0, kw_white_space ),
    LONGHAND( "vertical-align", h_length, P_VERTICAL_ALIGN, LF_PERCENT | LF_NEGATIVE, kw_valign ),
    LONGHAND( "letter-spacing", h_length, P_LETTER_SPACING, LF_NEGATIVE, kw_normal ),
    LONGHAND( "word-spacing", h_length, P_WORD_SPACING, LF_NEGATIVE, kw_normal ),
    LONGHAND( "word-break", h_keyword, P_WORD_BREAK, 0, kw_word_break ),
    LONGHAND( "overflow-wrap", h_keyword, P_OVERFLOW_WRAP, 0, kw_overflow_wrap ),
    LONGHAND( "word-wrap", h_keyword, P_OVERFLOW_WRAP, 0, kw_overflow_wrap ),
    LONGHAND( "text-overflow", h_keyword, P_TEXT_OVERFLOW, 0, kw_text_overflow ),
    LONGHAND( "overflow-x", h_keyword, P_OVERFLOW_X, 0, kw_overflow ),
    LONGHAND( "overflow-y", h_keyword, P_OVERFLOW_Y, 0, kw_overflow ),
    SHORTHAND( "overflow", h_two, P_OVERFLOW_X, 0, two_overflow, longs_overflow ),
    LONGHAND( "opacity", h_number, P_OPACITY, 0, NULL ),
    LONGHAND( "z-index", h_integer, P_Z_INDEX, 0, kw_auto ),
    LONGHAND( "list-style-type", h_list_type, P_LIST_STYLE_TYPE, 0, NULL ),
    LONGHAND( "list-style-position", h_keyword, P_LIST_STYLE_POSITION, 0, kw_list_pos ),
    SHORTHAND( "list-style", h_list_style, P_LIST_STYLE_TYPE, 0, NULL, longs_list_style ),
    LONGHAND( "content", h_content, P_CONTENT, 0, NULL ),
    LONGHAND( "border-collapse", h_keyword, P_BORDER_COLLAPSE, 0, kw_border_collapse ),
    SHORTHAND( "border-spacing", h_two, P_BORDER_SPACING_H, 0, two_spacing, longs_spacing ),
    LONGHAND( "table-layout", h_keyword, P_TABLE_LAYOUT, 0, kw_table_layout ),
    LONGHAND( "caption-side", h_keyword, P_CAPTION_SIDE, 0, kw_caption_side ),
    LONGHAND( "flex-direction", h_keyword, P_FLEX_DIRECTION, 0, kw_flex_direction ),
    LONGHAND( "flex-wrap", h_keyword, P_FLEX_WRAP, 0, kw_flex_wrap ),
    SHORTHAND( "flex-flow", h_flex_flow, P_FLEX_DIRECTION, 0, NULL, longs_flex_flow ),
    LONGHAND( "justify-content", h_keyword, P_JUSTIFY_CONTENT, 0, kw_justify ),
    LONGHAND( "align-items", h_keyword, P_ALIGN_ITEMS, 0, kw_align_items ),
    LONGHAND( "align-self", h_keyword, P_ALIGN_SELF, 0, kw_align_self ),
    LONGHAND( "align-content", h_keyword, P_ALIGN_CONTENT, 0, kw_align_content ),
    LONGHAND( "flex-grow", h_number, P_FLEX_GROW, 0, NULL ),
    LONGHAND( "flex-shrink", h_number, P_FLEX_SHRINK, 0, NULL ),
    LONGHAND( "flex-basis", h_length, P_FLEX_BASIS, LF_PERCENT, kw_basis ),
    SHORTHAND( "flex", h_flex, P_FLEX_GROW, 0, NULL, longs_flex ),
    LONGHAND( "order", h_integer, P_ORDER, 0, NULL ),
    LONGHAND( "row-gap", h_length, P_ROW_GAP, LF_PERCENT, kw_normal ),
    LONGHAND( "column-gap", h_length, P_COLUMN_GAP, LF_PERCENT, kw_normal ),
    LONGHAND( "grid-row-gap", h_length, P_ROW_GAP, LF_PERCENT, kw_normal ),
    LONGHAND( "grid-column-gap", h_length, P_COLUMN_GAP, LF_PERCENT, kw_normal ),
    SHORTHAND( "gap", h_two, P_ROW_GAP, LF_PERCENT, two_gap, longs_gap ),
    SHORTHAND( "grid-gap", h_two, P_ROW_GAP, LF_PERCENT, two_gap, longs_gap ),
    LONGHAND( "cursor", h_keyword, P_CURSOR, 0, kw_cursor ),
    LONGHAND( "fill", h_paint, P_FILL, 0, NULL ),
    LONGHAND( "stroke", h_paint, P_STROKE, 0, NULL ),
    LONGHAND( "stroke-width", h_length, P_STROKE_WIDTH, LF_QUIRK | LF_PERCENT, NULL )
};

#define NPROPS          (sizeof( prop_rows ) / sizeof( prop_rows[0] ))
#define PROP_HASH       256

static uint8_t prop_heads[PROP_HASH];   /* row + 1 */
static uint8_t prop_chain[NPROPS];

typedef char properties_fit_a_byte[NPROPS <= 254 ? 1 : -1];

static void props_init( void )
{
    unsigned int index;

    for ( index = 0; index < NPROPS; index++ ) {
        const char  *name = prop_rows[index].def.name;
        unsigned int slot = hash_lower( name, str_len( name ) ) & (PROP_HASH - 1);

        prop_chain[index] = prop_heads[slot];
        prop_heads[slot] = (uint8_t)(index + 1);
    }
}

/* the row for a property's name, or -1.  A name with a maker's prefix
   is looked for without it. */
static int prop_find( const char *name, unsigned int len )
{
    unsigned int slot;

    tables_init();
    if ( len > 4 && name[0] == '-' ) {
        static const char *const prefixes[] = { "-webkit-", "-moz-", "-ms-", "-o-" };
        unsigned int index;

        for ( index = 0; index < 4; index++ ) {
            unsigned int plen = str_len( prefixes[index] );

            if ( len > plen && str_nicmp( name, prefixes[index], plen ) == 0 ) {
                name += plen;
                len -= plen;
                break;
            }
        }
    }
    for ( slot = prop_heads[hash_lower( name, len ) & (PROP_HASH - 1)]; slot != 0; slot = prop_chain[slot - 1] ) {
        if ( strn_ieq( name, len, prop_rows[slot - 1].def.name ) ) {
            return (int)slot - 1;
        }
    }
    return -1;
}

/* does "var(" stand anywhere in the value? */
static int has_var( const char *pos, const char *end )
{
    while ( pos + 4 <= end ) {
        if ( (pos[0] == 'v' || pos[0] == 'V') && str_nicmp( pos, "var(", 4 ) == 0 ) {
            return 1;
        }
        pos++;
    }
    return 0;
}

static unsigned int parse_row( ARENA *arena, int row, const char *value, unsigned int value_len,
                               int important, DECL *out, unsigned int max, int allow_var )
{
    const PROPROW *found = &prop_rows[row];
    const char    *pos = value, *end = value + value_len;
    PCTX           pc;
    TERM           term;
    const char    *next;
    int            keyword;

    pc.arena = arena;
    pc.out = out;
    pc.max = max;
    pc.count = 0;
    pc.important = important;
    pc.overflow = 0;

    if ( has_var( pos, end ) ) {
        PENDING *pending;

        if ( !allow_var ) {
            return 0;
        }
        pending = (PENDING *)arena_alloc( arena, sizeof( PENDING ) );
        pending->def = (uint16_t)row;
        pending->text = arena_str( arena, value, value_len );
        emit( &pc, P_PENDING, VT_PENDING )->value.ptr = pending;
        return pc.count;
    }

    /* inherit, initial and unset stand for any value, of every
       property a shorthand sets */
    next = term_next( pos, end, &term );
    keyword = term_keyword( &term );
    if ( at_end( next, end ) &&
         (keyword == KW_inherit || keyword == KW_initial || keyword == KW_unset || keyword == KW_revert) ) {
        if ( found->longs == NULL ) {
            emit_keyword( &pc, found->def.prop, keyword );
        } else {
            const uint8_t *longs;

            for ( longs = found->longs; *longs != 0; longs++ ) {
                emit_keyword( &pc, *longs, keyword );
            }
        }
        return pc.overflow ? 0 : pc.count;
    }
    if ( !found->def.handler( &pc, &found->def, pos, end ) || pc.overflow ) {
        return 0;
    }
    return pc.count;
}

unsigned int css_parse_decl( ARENA *arena, const char *name, unsigned int name_len,
                             const char *value, unsigned int value_len, int important,
                             DECL *out, unsigned int max )
{
    int row;

    while ( value_len > 0 && IS_SPACE( *value ) ) {
        value++;
        value_len--;
    }
    while ( value_len > 0 && IS_SPACE( value[value_len - 1] ) ) {
        value_len--;
    }
    if ( name_len > 2 && name[0] == '-' && name[1] == '-' ) {
        CUSTOM *custom;

        if ( max == 0 ) {
            return 0;
        }
        custom = (CUSTOM *)arena_alloc( arena, sizeof( CUSTOM ) );
        custom->name = atom_get( name, name_len );
        custom->text = arena_str( arena, value, value_len );
        out->prop = P_CUSTOM;
        out->important = (uint8_t)important;
        out->type = VT_CUSTOM;
        out->unit = 0;
        out->value.ptr = custom;
        return custom->name != 0 ? 1 : 0;
    }
    row = prop_find( name, name_len );
    if ( row < 0 || value_len == 0 ) {
        return 0;
    }
    return parse_row( arena, row, value, value_len, important, out, max, 1 );
}

unsigned int css_parse_pending( ARENA *arena, unsigned int def, const char *value, unsigned int value_len,
                                int important, DECL *out, unsigned int max )
{
    while ( value_len > 0 && IS_SPACE( *value ) ) {
        value++;
        value_len--;
    }
    while ( value_len > 0 && IS_SPACE( value[value_len - 1] ) ) {
        value_len--;
    }
    if ( def >= NPROPS || value_len == 0 ) {
        return 0;
    }
    return parse_row( arena, (int)def, value, value_len, important, out, max, 0 );
}

#ifdef CER_HOST
/* the host's check of what is built by hand here: the colors in order
   of name (they are looked up by halving), and every property's name
   found again */
int css_tables_ok( void )
{
    unsigned int index;

    for ( index = 1; index < NCOLORS; index++ ) {
        if ( str_cmp( color_names[index - 1].name, color_names[index].name ) >= 0 ) {
            return 0;
        }
    }
    for ( index = 0; index < NPROPS; index++ ) {
        if ( prop_find( prop_rows[index].def.name, str_len( prop_rows[index].def.name ) ) != (int)index ) {
            return 0;
        }
    }
    for ( index = 0; index < KW_COUNT; index++ ) {
        if ( keyword_find( keyword_names[index], str_len( keyword_names[index] ) ) != (int)index ) {
            return 0;
        }
    }
    return 1;
}

/* a property's name, for the host's listings */
const char *css_prop_name( int prop )
{
    unsigned int index;

    if ( prop == P_CUSTOM ) {
        return "(custom)";
    }
    if ( prop == P_PENDING ) {
        return "(pending)";
    }
    if ( prop == P_BACKGROUND_GRADIENT ) {
        return "(gradient)";
    }
    for ( index = 0; index < NPROPS; index++ ) {
        if ( prop_rows[index].longs == NULL && prop_rows[index].def.prop == prop ) {
            return prop_rows[index].def.name;
        }
    }
    for ( index = 0; index < NPROPS; index++ ) {
        if ( prop_rows[index].def.prop == prop && prop_rows[index].def.handler != h_border ) {
            return prop_rows[index].def.name;
        }
    }
    return "?";
}
#endif
