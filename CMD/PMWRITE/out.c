/*
 * OUT.C - bytes going to a file or into memory (FMT.H says how it is
 * used).
 *
 * A FILE'S BYTES go through 4K of buffer.  Going back to fill in a
 * length (out_seek) empties the buffer and moves the file, and what is
 * written from there overwrites; the end is remembered, so going
 * forward again to it is another out_seek.
 *
 * MEMORY doubles as it fills.
 */
#include "fmt.h"
#include "sys.h"

#define BUF_LEN         4096
#define MEM_FIRST       4096

struct OUT {
    int          in_mem;
    int          error;
    uint32_t     pos;           /* where the next byte goes */
    uint32_t     size;          /* the furthest any byte has gone */
    /* a file */
    uint32_t     handle;
    uint32_t     buf_at;        /* the file offset buf[0] is for */
    unsigned int buf_len;
    uint8_t     *buf;
    /* memory */
    uint8_t     *data;
    unsigned int cap;
};

OUT *out_file( const char *path )
{
    OUT *out = (OUT *)try_alloc( sizeof( OUT ) + BUF_LEN );

    if ( out == NULL ) {
        return NULL;
    }
    mem_set( out, 0, sizeof( OUT ) );
    out->buf = (uint8_t *)(out + 1);
    if ( sys_create( path, &out->handle ) != 0 ) {
        xfree( out );
        return NULL;
    }
    return out;
}

OUT *out_mem( void )
{
    OUT *out = (OUT *)try_alloc( sizeof( OUT ) );

    if ( out == NULL ) {
        return NULL;
    }
    mem_set( out, 0, sizeof( OUT ) );
    out->in_mem = 1;
    return out;
}

static void file_flush( OUT *out )
{
    uint32_t done;
    int rc;

    if ( out->buf_len && !out->error ) {
        rc = sys_write( out->handle, out->buf, out->buf_len, &done );
        if ( rc != 0 ) {
            out->error = rc;
        } else if ( done != out->buf_len ) {
            out->error = ERR_DISKFULL;
        }
    }
    out->buf_at += out->buf_len;
    out->buf_len = 0;
}

int out_close( OUT *out )
{
    int error;

    if ( out == NULL ) {
        return WE_NOMEM;
    }
    if ( out->in_mem ) {
        xfree( out->data );
    } else {
        file_flush( out );
        if ( sys_close( out->handle ) != 0 && !out->error ) {
            out->error = ERR_ACCESS;
        }
    }
    error = out->error;
    xfree( out );
    return error;
}

int out_error( const OUT *out )
{
    return out == NULL ? WE_NOMEM : out->error;
}

void out_fail( OUT *out, int error )
{
    if ( out != NULL && !out->error ) {
        out->error = error;
    }
}

static int mem_room( OUT *out, unsigned int need )
{
    unsigned int cap;
    uint8_t *data;

    if ( need <= out->cap ) {
        return 1;
    }
    cap = out->cap ? out->cap : MEM_FIRST;
    while ( cap < need ) {
        if ( cap >= 0x40000000UL ) {
            out->error = WE_NOMEM;
            return 0;
        }
        cap *= 2;
    }
    data = (uint8_t *)try_realloc( out->data, cap );
    if ( data == NULL ) {
        out->error = WE_NOMEM;
        return 0;
    }
    out->data = data;
    out->cap = mem_size( data );
    return 1;
}

void out_put( OUT *out, const void *data, unsigned int len )
{
    const uint8_t *src = (const uint8_t *)data;
    unsigned int part;

    if ( out == NULL || out->error || len == 0 ) {
        return;
    }
    if ( len > 0xFFFFFFFFUL - out->pos ) {
        out->error = WE_NOMEM;
        return;
    }
    if ( out->in_mem ) {
        if ( !mem_room( out, out->pos + len ) ) {
            return;
        }
        mem_cpy( out->data + out->pos, src, len );
        out->pos += len;
    } else {
        while ( len ) {
            part = BUF_LEN - out->buf_len;
            if ( part > len ) {
                part = len;
            }
            mem_cpy( out->buf + out->buf_len, src, part );
            out->buf_len += part;
            out->pos += part;
            src += part;
            len -= part;
            if ( out->buf_len == BUF_LEN ) {
                file_flush( out );
                if ( out->error ) {
                    return;
                }
            }
        }
    }
    if ( out->pos > out->size ) {
        out->size = out->pos;
    }
}

unsigned int plain_run( const uint16_t *text, unsigned int len, uint8_t *dst, unsigned int room,
                        const char *special )
{
    uint32_t stop[4];               /* a bit for each of 00h-7Fh: 1 ends the run */
    unsigned int count, unit;

    stop[0] = 0xFFFFFFFFUL;         /* 00h-1Fh */
    stop[1] = 0;
    stop[2] = 0;
    stop[3] = 0x80000000UL;         /* 7Fh */
    while ( *special ) {
        unit = (uint8_t)*special++ & 0x7F;
        stop[unit >> 5] |= 1UL << (unit & 31);
    }
    if ( len > room ) {
        len = room;
    }
    for ( count = 0; count < len; count++ ) {
        unit = text[count];
        if ( unit >= 0x80 || ((stop[unit >> 5] >> (unit & 31)) & 1) ) {
            break;
        }
        dst[count] = (uint8_t)unit;
    }
    return count;
}

unsigned int out_plain( OUT *out, const uint16_t *text, unsigned int len, const char *special )
{
    uint8_t buf[256];
    unsigned int took = 0, part;

    do {
        part = plain_run( text + took, len - took, buf, sizeof( buf ), special );
        out_put( out, buf, part );
        took += part;
    } while ( part == sizeof( buf ) );
    return took;
}

void out_byte( OUT *out, int value )
{
    uint8_t one = (uint8_t)value;

    out_put( out, &one, 1 );
}

void put_le16( uint8_t *at, uint32_t value )
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
}

void put_le32( uint8_t *at, uint32_t value )
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
    at[2] = (uint8_t)(value >> 16);
    at[3] = (uint8_t)(value >> 24);
}

int clamp_int( int value, int low, int high )
{
    return value < low ? low : value > high ? high : value;
}

int le16_signed( const uint8_t *at )
{
    return (int16_t)LE16( at );
}

int jpeg_frame( const uint8_t *data, uint32_t len, JPEGINFO *info )
{
    uint32_t pos = 2, seg;
    int marker;

    mem_set( info, 0, sizeof( JPEGINFO ) );
    if ( data == NULL || len < 4 || data[0] != 0xFF || data[1] != 0xD8 ) {
        return 0;
    }
    while ( IN_RANGE( pos, 4, len ) ) {
        if ( data[pos] != 0xFF ) {
            return 0;
        }
        marker = data[pos + 1];
        if ( marker == 0xFF ) {
            pos++;                              /* fill bytes before a marker */
            continue;
        }
        if ( marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7) ) {
            pos += 2;                           /* these have nothing after them */
            continue;
        }
        if ( marker == 0xD9 || marker == 0xDA ) {
            return 0;                           /* the end, or the picture: no frame */
        }
        seg = BE16( data + pos + 2 );
        if ( seg < 2 || !IN_RANGE( pos + 2, seg, len ) ) {
            return 0;
        }
        if ( marker == 0xE0 && seg >= 16 && mem_cmp( data + pos + 4, "JFIF", 5 ) == 0 ) {
            if ( data[pos + 11] == 1 ) {
                info->dpi_x = BE16( data + pos + 12 );
                info->dpi_y = BE16( data + pos + 14 );
            } else if ( data[pos + 11] == 2 ) {     /* to the centimeter */
                info->dpi_x = BE16( data + pos + 12 ) * 254 / 100;
                info->dpi_y = BE16( data + pos + 14 ) * 254 / 100;
            }
        }
        if ( marker == 0xEE && seg >= 14 && mem_cmp( data + pos + 4, "Adobe", 5 ) == 0 ) {
            info->adobe = 1;
        }
        if ( marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC ) {
            if ( seg < 8 ) {
                return 0;
            }
            info->bits = data[pos + 4];
            info->height = BE16( data + pos + 5 );
            info->width = BE16( data + pos + 7 );
            info->comps = data[pos + 9];
            return marker;
        }
        pos += 2 + seg;
    }
    return 0;
}

void out_le16( OUT *out, uint32_t value )
{
    uint8_t raw[2];

    put_le16( raw, value );
    out_put( out, raw, 2 );
}

void out_le32( OUT *out, uint32_t value )
{
    uint8_t raw[4];

    put_le32( raw, value );
    out_put( out, raw, 4 );
}

void out_fill( OUT *out, int value, unsigned int count )
{
    uint8_t block[64];
    unsigned int part;

    mem_set( block, value, sizeof( block ) );
    while ( count ) {
        part = count > sizeof( block ) ? sizeof( block ) : count;
        out_put( out, block, part );
        count -= part;
    }
}

void out_str( OUT *out, const char *text )
{
    out_put( out, text, str_len( text ) );
}

/* what a line can come to when a caller hands a long string to %s */
#define FMT_MOST        0x100000UL

void __cdecl out_fmt( OUT *out, const char *fmt, ... )
{
    char line[512];
    char *big;
    unsigned int size = sizeof( line );
    int len;

    len = vfmt( line, sizeof( line ), fmt, VA_START( fmt ) );
    if ( (unsigned int)len + 1 < sizeof( line ) ) {
        out_put( out, line, (unsigned int)len );
        return;
    }
    /* the line filled the buffer, so some of it may be missing: made
       again in a block that is big enough, and never written cut */
    while ( out != NULL && !out->error ) {
        size *= 4;
        big = size <= FMT_MOST ? (char *)try_alloc( size ) : NULL;
        if ( big == NULL ) {
            out->error = WE_NOMEM;
            return;
        }
        len = vfmt( big, size, fmt, VA_START( fmt ) );
        if ( (unsigned int)len + 1 < size ) {
            out_put( out, big, (unsigned int)len );
            xfree( big );
            return;
        }
        xfree( big );
    }
}

uint32_t out_tell( const OUT *out )
{
    return out == NULL ? 0 : out->pos;
}

uint32_t out_size( const OUT *out )
{
    return out == NULL ? 0 : out->size;
}

void out_seek( OUT *out, uint32_t pos )
{
    int rc;

    if ( out == NULL || out->error || pos == out->pos ) {
        return;
    }
    if ( pos > out->size ) {
        out->error = ERR_ACCESS;
        return;
    }
    if ( !out->in_mem ) {
        file_flush( out );
        if ( out->error ) {
            return;
        }
        rc = sys_seek( out->handle, pos );
        if ( rc != 0 ) {
            out->error = rc;
            return;
        }
        out->buf_at = pos;
    }
    out->pos = pos;
}

uint8_t *out_data( OUT *out, uint32_t *len )
{
    if ( out == NULL || !out->in_mem ) {
        *len = 0;
        return NULL;
    }
    *len = out->size;
    return out->data;
}
