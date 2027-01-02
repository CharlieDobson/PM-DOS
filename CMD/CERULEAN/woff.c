/*
 * WOFF.C - a font as the web sends it, made a TrueType file again.
 *
 * A WOFF file (version 1) is a TrueType file with each of its tables
 * packed on its own as a zlib stream, and a directory in front that
 * says where each one is and how long it was.  Unpacking is the
 * directory written out the TrueType way and the tables one after
 * another, each on a four-byte boundary.
 *
 * WOFF 2 is packed with another method altogether and is not read
 * here: a sheet that offers both is asked for the first kind (PAGE.C).
 */
#include "woff.h"
#include "flate.h"

#define WOFF_HEAD       44
#define WOFF_ENTRY      20
#define SFNT_HEAD       12
#define SFNT_ENTRY      16
#define TABLES_MOST     256
#define FONT_MOST       0x1000000UL     /* sixteen megabytes unpacked */

static uint32_t be32( const uint8_t *from )
{
    return ((uint32_t)from[0] << 24) | ((uint32_t)from[1] << 16) | ((uint32_t)from[2] << 8) | from[3];
}

static void put32( uint8_t *to, uint32_t value )
{
    to[0] = (uint8_t)(value >> 24);
    to[1] = (uint8_t)(value >> 16);
    to[2] = (uint8_t)(value >> 8);
    to[3] = (uint8_t)value;
}

static void put16( uint8_t *to, unsigned int value )
{
    to[0] = (uint8_t)(value >> 8);
    to[1] = (uint8_t)value;
}

int woff_is( const uint8_t *data, unsigned int len )
{
    return len >= 4 && data[0] == 'w' && data[1] == 'O' && data[2] == 'F' && data[3] == 'F';
}

uint8_t *woff_unpack( const uint8_t *data, unsigned int len, unsigned int *out_len )
{
    unsigned int tables, index, power, shift;
    uint32_t     total, at;
    uint8_t     *out;

    *out_len = 0;
    if ( len < WOFF_HEAD || !woff_is( data, len ) ) {
        return NULL;
    }
    tables = ((unsigned int)data[12] << 8) | data[13];
    if ( tables == 0 || tables > TABLES_MOST || (len - WOFF_HEAD) / WOFF_ENTRY < tables ) {
        return NULL;
    }
    /* how big the whole is, and every table inside the file */
    total = SFNT_HEAD + (uint32_t)tables * SFNT_ENTRY;
    for ( index = 0; index < tables; index++ ) {
        const uint8_t *entry = data + WOFF_HEAD + index * WOFF_ENTRY;
        uint32_t       offset = be32( entry + 4 ), packed = be32( entry + 8 ), plain = be32( entry + 12 );

        if ( offset > len || packed > len - offset || packed > plain || plain > FONT_MOST ) {
            return NULL;
        }
        total += (plain + 3) & ~(uint32_t)3;
        if ( total > FONT_MOST ) {
            return NULL;
        }
    }
    out = (uint8_t *)try_alloc( total );
    if ( out == NULL ) {
        return NULL;
    }
    mem_set( out, 0, total );
    mem_cpy( out, data + 4, 4 );                /* what kind of outlines */
    put16( out + 4, tables );
    for ( power = 1, shift = 0; power * 2 <= tables; power *= 2 ) {
        shift++;
    }
    put16( out + 6, power * 16 );
    put16( out + 8, shift );
    put16( out + 10, tables * 16 - power * 16 );

    at = SFNT_HEAD + (uint32_t)tables * SFNT_ENTRY;
    for ( index = 0; index < tables; index++ ) {
        const uint8_t *entry = data + WOFF_HEAD + index * WOFF_ENTRY;
        uint8_t       *record = out + SFNT_HEAD + index * SFNT_ENTRY;
        uint32_t       offset = be32( entry + 4 ), packed = be32( entry + 8 ), plain = be32( entry + 12 );
        uint32_t       made = 0;

        mem_cpy( record, entry, 4 );            /* its name */
        mem_cpy( record + 4, entry + 16, 4 );   /* its checksum */
        put32( record + 8, at );
        put32( record + 12, plain );
        if ( packed == plain ) {
            mem_cpy( out + at, data + offset, plain );
        } else if ( !zlib_inflate_mem( data + offset, packed, out + at, plain, &made ) || made != plain ) {
            xfree( out );
            return NULL;
        }
        at += (plain + 3) & ~(uint32_t)3;
    }
    *out_len = (unsigned int)total;
    return out;
}
