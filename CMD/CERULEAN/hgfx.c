/*
 * HGFX.C - CERHOST's screen: a picture in memory that answers the
 * pixel calls of CMD\LIB\DISP.H the way DGFX.C does, and is written
 * out as a .BMP to be looked at.  Not shipped.
 *
 * The palette, gfx_rgb and the mixing in gfx_cover are DGFX.C's own
 * arithmetic, so a picture made here has the pixel numbers the real
 * screen would have: 256 colors, or 16 when asked.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cbase.h"
#include "disp.h"
#include "hgfx.h"

int gfx_width, gfx_height;
int gfx_colors = 256;

static uint8_t *pic;
static uint32_t pal[256];       /* 00RRGGBB */
static int      clip_x0, clip_y0, clip_x1, clip_y1;
static int      cover_cut = 128;

static const uint8_t vga16[16][3] = {   /* red, green, blue: six bits */
    {  0,  0,  0 }, {  0,  0, 42 }, {  0, 42,  0 }, {  0, 42, 42 },
    { 42,  0,  0 }, { 42,  0, 42 }, { 42, 21,  0 }, { 42, 42, 42 },
    { 21, 21, 21 }, { 21, 21, 63 }, { 21, 63, 21 }, { 21, 63, 63 },
    { 63, 21, 21 }, { 63, 21, 63 }, { 63, 63, 21 }, { 63, 63, 63 }
};

int hgfx_open( int width, int height, int colors )
{
    int color, level;

    free( pic );
    pic = (uint8_t *)calloc( (size_t)width, (size_t)height );
    if ( pic == NULL ) {
        return 0;
    }
    gfx_width = width;
    gfx_height = height;
    gfx_colors = colors == 16 ? 16 : 256;
    for ( color = 0; color < 16; color++ ) {
        pal[color] = ((uint32_t)(vga16[color][0] << 2 | vga16[color][0] >> 4) << 16) |
                     ((uint32_t)(vga16[color][1] << 2 | vga16[color][1] >> 4) << 8) |
                     (uint32_t)(vga16[color][2] << 2 | vga16[color][2] >> 4);
    }
    for ( color = 16; color < 232; color++ ) {
        pal[color] = ((uint32_t)(((color - 16) / 36) * 51) << 16) |
                     ((uint32_t)((((color - 16) / 6) % 6) * 51) << 8) | (uint32_t)(((color - 16) % 6) * 51);
    }
    for ( color = 232; color < 256; color++ ) {
        level = 8 + 10 * (color - 232);
        pal[color] = ((uint32_t)level << 16) | ((uint32_t)level << 8) | (uint32_t)level;
    }
    gfx_clip_all();
    return 1;
}

void hgfx_close( void )
{
    free( pic );
    pic = NULL;
    gfx_width = gfx_height = 0;
}

static void put16( FILE *file, unsigned int value )
{
    fputc( (int)(value & 0xFF), file );
    fputc( (int)((value >> 8) & 0xFF), file );
}

static void put32( FILE *file, uint32_t value )
{
    put16( file, (unsigned int)(value & 0xFFFF) );
    put16( file, (unsigned int)(value >> 16) );
}

/* the picture as an 8-bit .BMP; 0 if it could not be written */
int hgfx_save( const char *path )
{
    FILE    *file = fopen( path, "wb" );
    uint32_t row_bytes = ((uint32_t)gfx_width + 3) & ~3UL;
    int      line, color, pad;

    if ( file == NULL || pic == NULL ) {
        if ( file != NULL ) {
            fclose( file );
        }
        return 0;
    }
    fputc( 'B', file );
    fputc( 'M', file );
    put32( file, 54 + 1024 + row_bytes * (uint32_t)gfx_height );
    put32( file, 0 );
    put32( file, 54 + 1024 );
    put32( file, 40 );
    put32( file, (uint32_t)gfx_width );
    put32( file, (uint32_t)gfx_height );
    put16( file, 1 );
    put16( file, 8 );
    put32( file, 0 );
    put32( file, row_bytes * (uint32_t)gfx_height );
    put32( file, 2835 );
    put32( file, 2835 );
    put32( file, 256 );
    put32( file, 0 );
    for ( color = 0; color < 256; color++ ) {
        put32( file, pal[gfx_colors == 16 ? (color & 15) : color] );
    }
    for ( line = gfx_height - 1; line >= 0; line-- ) {
        fwrite( pic + (size_t)line * gfx_width, 1, (size_t)gfx_width, file );
        for ( pad = gfx_width; pad < (int)row_bytes; pad++ ) {
            fputc( 0, file );
        }
    }
    return fclose( file ) == 0;
}

/* ------------------------------------------------------------------ */
/* DISP.H's calls                                                      */
/* ------------------------------------------------------------------ */
void gfx_clip( int x0, int y0, int x1, int y1 )
{
    clip_x0 = x0 < 0 ? 0 : x0;
    clip_y0 = y0 < 0 ? 0 : y0;
    clip_x1 = x1 >= gfx_width ? gfx_width - 1 : x1;
    clip_y1 = y1 >= gfx_height ? gfx_height - 1 : y1;
}

void gfx_clip_all( void )
{
    clip_x0 = clip_y0 = 0;
    clip_x1 = gfx_width - 1;
    clip_y1 = gfx_height - 1;
}

static int cut( int *x0, int *y0, int *x1, int *y1 )
{
    if ( pic == NULL ) {
        return 0;
    }
    if ( *x0 < clip_x0 ) {
        *x0 = clip_x0;
    }
    if ( *y0 < clip_y0 ) {
        *y0 = clip_y0;
    }
    if ( *x1 > clip_x1 ) {
        *x1 = clip_x1;
    }
    if ( *y1 > clip_y1 ) {
        *y1 = clip_y1;
    }
    return *x0 <= *x1 && *y0 <= *y1;
}

static unsigned int sq( int val )
{
    return (unsigned int)(val * val);
}

static unsigned int distance( uint32_t rgb, int red, int green, int blue )
{
    return sq( (int)((rgb >> 16) & 0xFF) - red ) + sq( (int)((rgb >> 8) & 0xFF) - green ) +
           sq( (int)(rgb & 0xFF) - blue );
}

int gfx_rgb( uint32_t rgb )
{
    int red = (int)((rgb >> 16) & 0xFF), green = (int)((rgb >> 8) & 0xFF), blue = (int)(rgb & 0xFF);
    int color, best = 0, index, level;
    unsigned int err, least = 0xFFFFFFFFUL;

    for ( color = 0; color < 16; color++ ) {
        err = distance( pal[color], red, green, blue );
        if ( err < least ) {
            least = err;
            best = color;
        }
    }
    if ( gfx_colors != 256 || least == 0 ) {
        return best;
    }
    index = 16 + ((red + 25) / 51) * 36 + ((green + 25) / 51) * 6 + (blue + 25) / 51;
    err = distance( pal[index], red, green, blue );
    if ( err < least ) {
        least = err;
        best = index;
    }
    level = ((red + green + blue) / 3 - 8 + 5) / 10;
    level = level < 0 ? 0 : level > 23 ? 23 : level;
    err = distance( pal[232 + level], red, green, blue );
    if ( err < least ) {
        best = 232 + level;
    }
    return best;
}

void gfx_rect( int x, int y, int w, int h, int color )
{
    int x0 = x, y0 = y, x1 = x + w - 1, y1 = y + h - 1, line;

    if ( w <= 0 || h <= 0 || !cut( &x0, &y0, &x1, &y1 ) ) {
        return;
    }
    for ( line = y0; line <= y1; line++ ) {
        memset( pic + (size_t)line * gfx_width + x0, color, (size_t)(x1 - x0 + 1) );
    }
}

void gfx_hline( int x, int y, int len, int color )
{
    gfx_rect( x, y, len, 1, color );
}

void gfx_vline( int x, int y, int len, int color )
{
    gfx_rect( x, y, 1, len, color );
}

void gfx_outline( int x, int y, int w, int h, int color )
{
    if ( w <= 0 || h <= 0 ) {
        return;
    }
    gfx_hline( x, y, w, color );
    gfx_hline( x, y + h - 1, w, color );
    gfx_vline( x, y, h, color );
    gfx_vline( x + w - 1, y, h, color );
}

void gfx_blit( int x, int y, int w, int h, const uint8_t *src, int stride )
{
    int x0 = x, y0 = y, x1 = x + w - 1, y1 = y + h - 1, line;

    if ( w <= 0 || h <= 0 || src == NULL || !cut( &x0, &y0, &x1, &y1 ) ) {
        return;
    }
    for ( line = y0; line <= y1; line++ ) {
        memcpy( pic + (size_t)line * gfx_width + x0, src + (long)(line - y) * stride + (x0 - x),
                (size_t)(x1 - x0 + 1) );
    }
}

static int mix( uint32_t from, uint32_t to, int level )
{
    uint32_t red = (((from >> 16) & 0xFF) * (16 - level) + ((to >> 16) & 0xFF) * level + 8) / 16;
    uint32_t green = (((from >> 8) & 0xFF) * (16 - level) + ((to >> 8) & 0xFF) * level + 8) / 16;
    uint32_t blue = ((from & 0xFF) * (16 - level) + (to & 0xFF) * level + 8) / 16;

    return gfx_rgb( (red << 16) | (green << 8) | blue );
}

void gfx_cover_cut( int level )
{
    cover_cut = level < 1 ? 1 : level > 255 ? 255 : level;
}

void gfx_cover( int x, int y, int w, int h, const uint8_t *cov, int stride, int fg, int bg )
{
    int x0 = x, y0 = y, x1 = x + w - 1, y1 = y + h - 1, line, at, level, count;
    const uint8_t *src;
    uint8_t *dst, ramp[17];

    if ( w <= 0 || h <= 0 || cov == NULL || !cut( &x0, &y0, &x1, &y1 ) ) {
        return;
    }
    fg &= 0xFF;
    if ( gfx_colors == 256 && bg >= 0 ) {
        for ( level = 0; level <= 16; level++ ) {
            ramp[level] = (uint8_t)mix( pal[bg & 0xFF], pal[fg], level );
        }
        ramp[0] = (uint8_t)bg;
        ramp[16] = (uint8_t)fg;
    }
    count = x1 - x0 + 1;
    for ( line = y0; line <= y1; line++ ) {
        src = cov + (long)(line - y) * stride + (x0 - x);
        dst = pic + (size_t)line * gfx_width + x0;
        for ( at = 0; at < count; at++ ) {
            if ( gfx_colors != 256 ) {
                if ( src[at] >= cover_cut ) {
                    dst[at] = (uint8_t)fg;
                } else if ( bg >= 0 ) {
                    dst[at] = (uint8_t)bg;
                }
                continue;
            }
            level = (src[at] * 16 + 127) / 255;
            if ( bg >= 0 ) {
                dst[at] = ramp[level];
            } else if ( level == 16 ) {
                dst[at] = (uint8_t)fg;
            } else if ( level > 0 ) {
                dst[at] = (uint8_t)mix( pal[dst[at]], pal[fg], level );
            }
        }
    }
}

uint8_t *gfx_row( int y )
{
    return pic != NULL && y >= 0 && y < gfx_height ? pic + (size_t)y * gfx_width : NULL;
}

void gfx_dirty( int x0, int y0, int x1, int y1 )
{
    (void)x0;
    (void)y0;
    (void)x1;
    (void)y1;
}
