/*
 * CHARSET.C - a page's bytes turned into UTF-8 (CHARSET.H).
 */
#include "charset.h"

extern const uint16_t cp_tab_437[128], cp_tab_850[128], cp_tab_852[128], cp_tab_866[128],
                      cp_tab_1250[128], cp_tab_1251[128], cp_tab_1252[128], cp_tab_1253[128],
                      cp_tab_1254[128];

static const struct {
    const char *label;
    int         charset;
} labels[] = {
    { "utf-8", CS_UTF8 },            { "utf8", CS_UTF8 },            { "unicode-1-1-utf-8", CS_UTF8 },
    { "utf-16", CS_UTF16LE },        { "utf-16le", CS_UTF16LE },     { "utf-16be", CS_UTF16BE },
    { "iso-8859-1", CS_1252 },       { "iso8859-1", CS_1252 },       { "iso_8859-1", CS_1252 },
    { "latin1", CS_1252 },           { "l1", CS_1252 },              { "us-ascii", CS_1252 },
    { "ascii", CS_1252 },            { "windows-1252", CS_1252 },    { "cp1252", CS_1252 },
    { "x-cp1252", CS_1252 },         { "iso-8859-15", CS_8859_15 },  { "iso8859-15", CS_8859_15 },
    { "iso_8859-15", CS_8859_15 },   { "latin9", CS_8859_15 },       { "l9", CS_8859_15 },
    { "windows-1250", CS_1250 },     { "cp1250", CS_1250 },          { "x-cp1250", CS_1250 },
    { "windows-1251", CS_1251 },     { "cp1251", CS_1251 },          { "x-cp1251", CS_1251 },
    { "windows-1253", CS_1253 },     { "cp1253", CS_1253 },          { "windows-1254", CS_1254 },
    { "cp1254", CS_1254 },           { "iso-8859-9", CS_1254 },      { "latin5", CS_1254 },
    { "ibm437", CS_437 },            { "cp437", CS_437 },            { "437", CS_437 },
    { "ibm850", CS_850 },            { "cp850", CS_850 },            { "850", CS_850 },
    { "ibm852", CS_852 },            { "cp852", CS_852 },            { "852", CS_852 },
    { "ibm866", CS_866 },            { "cp866", CS_866 },            { "866", CS_866 }
};

int charset_find( const char *label, unsigned int len )
{
    unsigned int i;

    while ( len > 0 && ( IS_SPACE( label[0] ) || label[0] == '"' || label[0] == '\'' ) ) {
        label++;
        len--;
    }
    while ( len > 0 && ( IS_SPACE( label[len - 1] ) || label[len - 1] == '"' || label[len - 1] == '\'' ) ) len--;
    for ( i = 0; i < sizeof( labels ) / sizeof( labels[0] ); i++ ) {
        if ( strn_ieq( label, len, labels[i].label ) ) return labels[i].charset;
    }
    return CS_UNKNOWN;
}

/* the name after "charset" at "pos", when an '=' comes between: CS_* */
static int named_after( const uint8_t *data, unsigned int len, unsigned int pos )
{
    unsigned int start;

    while ( pos < len && IS_SPACE( data[pos] ) ) pos++;
    if ( pos >= len || data[pos] != '=' ) return CS_UNKNOWN;
    pos++;
    while ( pos < len && ( IS_SPACE( data[pos] ) || data[pos] == '"' || data[pos] == '\'' ) ) pos++;
    start = pos;
    while ( pos < len && !IS_SPACE( data[pos] ) && data[pos] != '"' && data[pos] != '\'' && data[pos] != ';' &&
            data[pos] != '>' && data[pos] != '/' ) pos++;
    return charset_find( (const char *)data + start, pos - start );
}

int charset_sniff( const uint8_t *data, unsigned int len, int kind )
{
    unsigned int pos = 0;

    if ( kind == CK_CSS ) {
        /* @charset "name"; and nothing in front of it */
        if ( len > 11 && mem_cmp( data, "@charset \"", 10 ) == 0 ) {
            for ( pos = 10; pos < len && pos < 60 && data[pos] != '"'; pos++ ) {
            }
            return charset_find( (const char *)data + 10, pos - 10 );
        }
        return CS_UNKNOWN;
    }
    if ( kind != CK_HTML ) return CS_UNKNOWN;

    /* <meta charset=name> or <meta http-equiv ... content="...;
       charset=name">, in the first bytes of the page */
    if ( len > 2048 ) len = 2048;
    while ( pos < len ) {
        int at = mem_ifind( data + pos, len - pos, "<meta" );
        unsigned int tag, close;

        if ( at < 0 ) break;
        tag = pos + (unsigned int)at + 5;
        for ( close = tag; close < len && data[close] != '>'; close++ ) {
        }
        pos = tag;
        while ( pos < close ) {
            int found = mem_ifind( data + pos, close - pos, "charset" );
            int charset;

            if ( found < 0 ) break;
            pos += (unsigned int)found + 7;
            charset = named_after( data, close, pos );
            if ( charset != CS_UNKNOWN ) {
                /* a page that can be read this far and says UTF-16 is not */
                return ( charset == CS_UTF16LE || charset == CS_UTF16BE ) ? CS_UTF8 : charset;
            }
        }
        pos = close;
    }
    return CS_UNKNOWN;
}

static const uint16_t *table_of( int charset )
{
    switch ( charset ) {
    case CS_1250: return cp_tab_1250;
    case CS_1251: return cp_tab_1251;
    case CS_1253: return cp_tab_1253;
    case CS_1254: return cp_tab_1254;
    case CS_437:  return cp_tab_437;
    case CS_850:  return cp_tab_850;
    case CS_852:  return cp_tab_852;
    case CS_866:  return cp_tab_866;
    default:      return cp_tab_1252;
    }
}

/* ISO 8859-15 is Latin-1 with eight places changed */
static uint32_t latin9( unsigned int byte )
{
    switch ( byte ) {
    case 0xA4: return 0x20AC;
    case 0xA6: return 0x0160;
    case 0xA8: return 0x0161;
    case 0xB4: return 0x017D;
    case 0xB8: return 0x017E;
    case 0xBC: return 0x0152;
    case 0xBD: return 0x0153;
    case 0xBE: return 0x0178;
    default:   return cp_tab_1252[byte - 0x80];
    }
}

char *charset_decode( const uint8_t *data, unsigned int len, const char *label, int kind, unsigned int *out_len )
{
    int          charset = CS_UNKNOWN;
    unsigned int pos = 0, made = 0, room;
    char        *out;

    /* marks at the start win over everything said */
    if ( len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF ) {
        charset = CS_UTF8;
        pos = 3;
    } else if ( len >= 2 && data[0] == 0xFF && data[1] == 0xFE ) {
        charset = CS_UTF16LE;
        pos = 2;
    } else if ( len >= 2 && data[0] == 0xFE && data[1] == 0xFF ) {
        charset = CS_UTF16BE;
        pos = 2;
    }
    if ( charset == CS_UNKNOWN && label ) charset = charset_find( label, str_len( label ) );
    if ( charset == CS_UNKNOWN ) charset = charset_sniff( data, len, kind );
    if ( charset == CS_UNKNOWN ) charset = CS_UTF8;

    /* the most a byte becomes is three bytes (a character of the first
       65,536); two bytes of UTF-16 become three as well, and a pair of
       surrogates - four bytes - becomes four */
    if ( charset == CS_UTF8 ) room = len;
    else if ( len > 0x10000000UL ) return NULL;
    else room = len * 3;
    out = (char *)try_alloc( room + 1 );
    if ( out == NULL ) return NULL;

    if ( charset == CS_UTF8 ) {
        made = len - pos;
        mem_cpy( out, data + pos, made );
    } else if ( charset == CS_UTF16LE || charset == CS_UTF16BE ) {
        int big = charset == CS_UTF16BE;

        while ( pos + 1 < len ) {
            uint32_t code = big ? ( (uint32_t)data[pos] << 8 ) | data[pos + 1]
                                : ( (uint32_t)data[pos + 1] << 8 ) | data[pos];

            pos += 2;
            if ( code >= 0xD800 && code <= 0xDBFF && pos + 1 < len ) {
                uint32_t low = big ? ( (uint32_t)data[pos] << 8 ) | data[pos + 1]
                                   : ( (uint32_t)data[pos + 1] << 8 ) | data[pos];

                if ( low >= 0xDC00 && low <= 0xDFFF ) {
                    code = 0x10000UL + ( ( code - 0xD800 ) << 10 ) + ( low - 0xDC00 );
                    pos += 2;
                }
            }
            if ( code >= 0xD800 && code <= 0xDFFF ) code = 0xFFFD;
            made += (unsigned int)utf8_put( out + made, code );
        }
    } else {
        const uint16_t *high = table_of( charset );

        for ( ; pos < len; pos++ ) {
            unsigned int byte = data[pos];

            if ( byte < 0x80 ) {
                out[made++] = (char)byte;
            } else {
                uint32_t code = ( charset == CS_8859_15 ) ? latin9( byte ) : high[byte - 0x80];

                made += (unsigned int)utf8_put( out + made, code );
            }
        }
    }
    out[made] = 0;
    if ( out_len ) *out_len = made;
    return out;
}
