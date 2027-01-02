/*
 * IMAGE.C - pictures turned into the screen's pixels (IMAGE.H): where
 * a decoder's rows go, and the PNG, GIF and BMP decoders.  JPEG.C is
 * the fourth.
 *
 * EVERY NUMBER A FILE GIVES IS CHECKED against the file's length and
 * against IMAGE_MAX_SIDE and IMG_WORK_MOST before it is used as a size
 * or a place.  A file that is wrong part-way gives the rows it had.
 *
 * Inflating is PMWRITE's FLATE.C.
 */
#include "imgint.h"
#include "disp.h"
#include "flate.h"

/* ------------------------------------------------------------------ */
/* the palette (DISP.H's contract)                                     */
/* ------------------------------------------------------------------ */
static const uint8_t vga_rgb[16][3] = {
    {   0,   0,   0 }, {   0,   0, 170 }, {   0, 170,   0 }, {   0, 170, 170 },
    { 170,   0,   0 }, { 170,   0, 170 }, { 170,  85,   0 }, { 170, 170, 170 },
    {  85,  85,  85 }, {  85,  85, 255 }, {  85, 255,  85 }, {  85, 255, 255 },
    { 255,  85,  85 }, { 255,  85, 255 }, { 255, 255,  85 }, { 255, 255, 255 }
};

uint32_t palette_rgb( int pixel )
{
    uint32_t level;

    pixel &= 255;
    if ( pixel < 16 ) {
        return ( (uint32_t)vga_rgb[pixel][0] << 16 ) | ( (uint32_t)vga_rgb[pixel][1] << 8 ) | vga_rgb[pixel][2];
    }
    if ( pixel < 232 ) {
        pixel -= 16;
        return ( (uint32_t)( pixel / 36 * 51 ) << 16 ) | ( (uint32_t)( pixel / 6 % 6 * 51 ) << 8 ) |
               (uint32_t)( pixel % 6 * 51 );
    }
    level = (uint32_t)( 8 + 10 * ( pixel - 232 ) );
    return ( level << 16 ) | ( level << 8 ) | level;
}

/* ------------------------------------------------------------------ */
/* dithering                                                           */
/*                                                                     */
/* A pixel lies between two colors the screen has; which of the two it */
/* becomes depends on where it is, by a pattern four pixels square, so */
/* that an area of one color comes out as the right mixture of both.   */
/* On 256 colors a grey pixel uses the 26 greys there are and a        */
/* colored one the cube.  The sixteen colors are no cube, so there a   */
/* colored pixel is moved a little by the pattern and becomes the      */
/* nearest of the sixteen (looked up in a table of 4,096 colors); a    */
/* grey one uses the four greys.                                       */
/* ------------------------------------------------------------------ */
static const uint8_t pattern[4][4] = {
    {  0,  8,  2, 10 }, { 12,  4, 14,  6 }, {  3, 11,  1,  9 }, { 15,  7, 13,  5 }
};

static uint8_t cube_level[256], cube_part[256];     /* the cube's level below a value, and how far past it (0-15) */
static uint8_t grey_step[256], grey_part[256];      /* the same for the greys */
static uint8_t grey_pixel[27];
static uint8_t four_step[256], four_part[256];      /* ...and for the four greys of 16 colors */
static const uint8_t four_pixel[5] = { 0, 8, 7, 15, 15 };
static uint8_t nearest16[4096];                     /* four bits each of red, green, blue -> the nearest of 16 */
static int     tables_made;

static void make_tables( void )
{
    int value, step, levels[27];

    levels[0] = 0;
    grey_pixel[0] = 16;
    for ( step = 1; step <= 24; step++ ) {
        levels[step] = 8 + 10 * ( step - 1 );
        grey_pixel[step] = (uint8_t)( 232 + step - 1 );
    }
    levels[25] = 255;
    grey_pixel[25] = 231;
    levels[26] = 256;
    grey_pixel[26] = 231;

    step = 0;
    for ( value = 0; value < 256; value++ ) {
        cube_level[value] = (uint8_t)( value * 5 / 255 );
        cube_part[value] = (uint8_t)( value * 5 % 255 * 16 / 255 );
        while ( value >= levels[step + 1] ) step++;
        grey_step[value] = (uint8_t)step;
        grey_part[value] = (uint8_t)( ( value - levels[step] ) * 16 / ( levels[step + 1] - levels[step] ) );
        four_step[value] = (uint8_t)( value / 85 );
        four_part[value] = (uint8_t)( value % 85 * 16 / 85 );
    }
    for ( value = 0; value < 4096; value++ ) {
        int red = ( value >> 8 ) * 17, green = ( ( value >> 4 ) & 15 ) * 17, blue = ( value & 15 ) * 17;
        int best = 0, color;
        long best_apart = 0x7FFFFFFFL;

        for ( color = 0; color < 16; color++ ) {
            long by_red = red - vga_rgb[color][0], by_green = green - vga_rgb[color][1], by_blue = blue - vga_rgb[color][2];
            long apart = by_red * by_red * 3 + by_green * by_green * 4 + by_blue * by_blue * 2;

            if ( apart < best_apart ) {
                best_apart = apart;
                best = color;
            }
        }
        nearest16[value] = (uint8_t)best;
    }
    tables_made = 1;
}

/* a row of the result, as red, green, blue and solid, into the picture */
static void put_row( SINK *sink, int row, const uint8_t *rgba )
{
    PIXMAP        *map = sink->map;
    uint8_t       *out = map->pixels + (unsigned int)row * (unsigned int)map->width;
    uint8_t       *solid = map->alpha ? map->alpha + (unsigned int)row * (unsigned int)map->width : NULL;
    const uint8_t *across = pattern[row & 3];
    int            x, width = map->width;

    for ( x = 0; x < width; x++, rgba += 4 ) {
        int level = across[x & 3], red = rgba[0], green = rgba[1], blue = rgba[2];

        if ( solid ) {
            solid[x] = rgba[3];
            if ( rgba[3] != 255 ) sink->any_clear = 1;
        }
        if ( sink->colors == 256 ) {
            if ( red == green && green == blue ) {
                out[x] = grey_pixel[grey_step[red] + ( grey_part[red] > level )];
            } else {
                out[x] = (uint8_t)( 16 + 36 * ( cube_level[red] + ( cube_part[red] > level ) ) +
                                    6 * ( cube_level[green] + ( cube_part[green] > level ) ) +
                                    ( cube_level[blue] + ( cube_part[blue] > level ) ) );
            }
        } else if ( red == green && green == blue ) {
            out[x] = four_pixel[four_step[red] + ( four_part[red] > level )];
        } else {
            int move = ( level * 2 - 15 ) * 3;

            red += move;
            green += move;
            blue += move;
            red = red < 0 ? 0 : red > 255 ? 255 : red;
            green = green < 0 ? 0 : green > 255 ? 255 : green;
            blue = blue < 0 ? 0 : blue > 255 ? 255 : blue;
            out[x] = nearest16[( ( red >> 4 ) << 8 ) | ( ( green >> 4 ) << 4 ) | ( blue >> 4 )];
        }
    }
}

/* ------------------------------------------------------------------ */
/* the sink                                                            */
/* ------------------------------------------------------------------ */
void pixmap_free( PIXMAP *map )
{
    if ( map == NULL ) return;
    xfree( map->pixels );
    xfree( map->alpha );
    xfree( map );
}

unsigned int pixmap_bytes( const PIXMAP *map )
{
    unsigned int area = (unsigned int)map->width * (unsigned int)map->height;

    return sizeof( *map ) + area + ( map->alpha ? area : 0 );
}

int sink_start( SINK *sink, int src_w, int src_h, int has_alpha )
{
    PIXMAP      *map;
    int          dst_w, dst_h;
    unsigned int area;

    if ( sink->map || src_w < 1 || src_h < 1 || src_w > IMAGE_MAX_SIDE || src_h > IMAGE_MAX_SIDE ) return 0;
    if ( !tables_made ) make_tables();
    dst_w = sink->want_w > 0 ? sink->want_w : src_w;
    dst_h = sink->want_h > 0 ? sink->want_h : src_h;
    if ( dst_w > IMAGE_MAX_SIDE ) dst_w = IMAGE_MAX_SIDE;
    if ( dst_h > IMAGE_MAX_SIDE ) dst_h = IMAGE_MAX_SIDE;
    /* never so much smaller that a sum of what goes into one pixel
       could pass 32 bits: 257 by 257 pixels of 255 is far below */
    if ( dst_w < ( src_w + 255 ) / 256 ) dst_w = ( src_w + 255 ) / 256;
    if ( dst_h < ( src_h + 255 ) / 256 ) dst_h = ( src_h + 255 ) / 256;
    area = (unsigned int)dst_w * (unsigned int)dst_h;

    map = (PIXMAP *)try_alloc( sizeof( *map ) );
    if ( map == NULL ) {
        sink->no_memory = 1;
        return 0;
    }
    mem_set( map, 0, sizeof( *map ) );
    sink->map = map;
    map->width = dst_w;
    map->height = dst_h;
    map->colors = sink->colors;
    map->pixels = (uint8_t *)try_alloc( area );
    if ( has_alpha ) map->alpha = (uint8_t *)try_alloc( area );
    sink->src_w = src_w;
    sink->src_h = src_h;
    sink->scaled = dst_w != src_w || dst_h != src_h;
    if ( sink->scaled ) {
        sink->sum = (uint32_t *)try_alloc( (unsigned int)dst_w * 16 );
        sink->count = (uint32_t *)try_alloc( (unsigned int)dst_w * 4 );
        sink->line = (uint8_t *)try_alloc( (unsigned int)dst_w * 4 );
    }
    if ( map->pixels == NULL || ( has_alpha && map->alpha == NULL ) ||
         ( sink->scaled && ( sink->sum == NULL || sink->count == NULL || sink->line == NULL ) ) ) {
        sink->no_memory = 1;
        pixmap_free( map );
        sink->map = NULL;
        return 0;
    }
    mem_set( map->pixels, 15, area );
    if ( map->alpha ) mem_set( map->alpha, 0, area );
    if ( sink->scaled ) {
        mem_set( sink->sum, 0, (unsigned int)dst_w * 16 );
        mem_set( sink->count, 0, (unsigned int)dst_w * 4 );
    }
    return 1;
}

/* one pixel of the picture added to the sums of a pixel of the result.
   A pixel that is partly clear counts for as much color as it is
   solid, so that the clear ones round a shape do not darken its edge. */
static void sum_add( SINK *sink, int at, const uint8_t *pixel )
{
    uint32_t    *sum = sink->sum + at * 4;
    unsigned int solid = pixel[3];

    if ( solid == 255 ) {
        sum[0] += pixel[0];
        sum[1] += pixel[1];
        sum[2] += pixel[2];
    } else {
        sum[0] += ( pixel[0] * ( solid + 1 ) ) >> 8;
        sum[1] += ( pixel[1] * ( solid + 1 ) ) >> 8;
        sum[2] += ( pixel[2] * ( solid + 1 ) ) >> 8;
    }
    sum[3] += solid;
    sink->count[at]++;
}

void sink_row( SINK *sink, const uint8_t *rgba )
{
    PIXMAP *map = sink->map;
    int     row = sink->next_src, x, at, part, until;
    int     dst_w, src_w = sink->src_w;

    if ( map == NULL || row >= sink->src_h ) return;
    sink->next_src = row + 1;
    if ( !sink->scaled ) {
        put_row( sink, row, rgba );
        sink->next_dst = row + 1;
        return;
    }
    dst_w = map->width;

    /* across: several of the picture's pixels into one, or one into several */
    if ( dst_w <= src_w ) {
        for ( x = 0, at = 0, part = 0; x < src_w; x++ ) {
            sum_add( sink, at, rgba + x * 4 );
            part += dst_w;
            if ( part >= src_w ) {
                part -= src_w;
                at++;
            }
        }
    } else {
        for ( x = 0, at = 0, part = 0; x < dst_w; x++ ) {
            sum_add( sink, x, rgba + at * 4 );
            part += src_w;
            if ( part >= dst_w ) {
                part -= dst_w;
                at++;
            }
        }
    }

    /* down: the rows of the result this row of the picture completes */
    until = (int)( (uint32_t)( row + 1 ) * (uint32_t)map->height / (uint32_t)sink->src_h );
    if ( until <= sink->next_dst ) return;
    for ( x = 0; x < dst_w; x++ ) {
        uint32_t *sum = sink->sum + x * 4, count = sink->count[x];
        uint8_t  *out = sink->line + x * 4;

        if ( sum[3] == 255 * count ) {
            out[0] = (uint8_t)( sum[0] / count );
            out[1] = (uint8_t)( sum[1] / count );
            out[2] = (uint8_t)( sum[2] / count );
            out[3] = 255;
        } else if ( sum[3] == 0 ) {
            out[0] = out[1] = out[2] = out[3] = 0;
        } else {
            int32_t red = muldiv( (int32_t)sum[0], 255, (int32_t)sum[3] );
            int32_t green = muldiv( (int32_t)sum[1], 255, (int32_t)sum[3] );
            int32_t blue = muldiv( (int32_t)sum[2], 255, (int32_t)sum[3] );

            out[0] = (uint8_t)MIN( red, 255 );
            out[1] = (uint8_t)MIN( green, 255 );
            out[2] = (uint8_t)MIN( blue, 255 );
            out[3] = (uint8_t)( sum[3] / count );
        }
        sum[0] = sum[1] = sum[2] = sum[3] = 0;
        sink->count[x] = 0;
    }
    while ( sink->next_dst < until && sink->next_dst < map->height ) {
        put_row( sink, sink->next_dst, sink->line );
        sink->next_dst++;
    }
}

/* A PICTURE THAT CLAIMS FAR MORE THAN ITS FILE HOLDS is not decoded: a
   file of fifty bytes may say it is 8192 pixels each way, and every
   row of that would be made and scaled all the same.  "has" of
   "claimed" rows or pixels are there; 1 when that is under one part in
   "parts" of a claim big enough to matter.  A picture cut short in the
   ordinary way keeps far more of itself than that. */
static int claims_too_much( unsigned int has, unsigned int claimed, unsigned int parts )
{
    return claimed > 4096 && has < claimed / parts;
}

/* ------------------------------------------------------------------ */
/* numbers out of a file                                               */
/* ------------------------------------------------------------------ */
static uint32_t be32( const uint8_t *at )
{
    return ( (uint32_t)at[0] << 24 ) | ( (uint32_t)at[1] << 16 ) | ( (uint32_t)at[2] << 8 ) | at[3];
}

static uint32_t le32( const uint8_t *at )
{
    return ( (uint32_t)at[3] << 24 ) | ( (uint32_t)at[2] << 16 ) | ( (uint32_t)at[1] << 8 ) | at[0];
}

static unsigned int le16( const uint8_t *at )
{
    return ( (unsigned int)at[1] << 8 ) | at[0];
}

/* ------------------------------------------------------------------ */
/* PNG                                                                 */
/* ------------------------------------------------------------------ */
static const uint8_t png_mark[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };

typedef struct {
    int            width, height;
    int            depth, ctype, interlace;
    int            channels, pixel_bits;
    const uint8_t *plte;
    int            nplte;
    const uint8_t *trns;
    int            ntrns;
    int            key_set;             /* one color is clear: key[] */
    unsigned int   key[3];
} PNGINFO;

/* the header chunk: 0 when it says what PNG does not allow */
static int png_header( const uint8_t *body, PNGINFO *info )
{
    uint32_t width = be32( body ), height = be32( body + 4 );

    if ( width < 1 || height < 1 || width > IMAGE_MAX_SIDE || height > IMAGE_MAX_SIDE ) return 0;
    info->width = (int)width;
    info->height = (int)height;
    info->depth = body[8];
    info->ctype = body[9];
    info->interlace = body[12];
    if ( body[10] != 0 || body[11] != 0 || info->interlace > 1 ) return 0;
    switch ( info->ctype ) {
    case 0:
        info->channels = 1;
        if ( info->depth != 1 && info->depth != 2 && info->depth != 4 && info->depth != 8 && info->depth != 16 ) return 0;
        break;
    case 3:
        info->channels = 1;
        if ( info->depth != 1 && info->depth != 2 && info->depth != 4 && info->depth != 8 ) return 0;
        break;
    case 2:
        info->channels = 3;
        if ( info->depth != 8 && info->depth != 16 ) return 0;
        break;
    case 4:
        info->channels = 2;
        if ( info->depth != 8 && info->depth != 16 ) return 0;
        break;
    case 6:
        info->channels = 4;
        if ( info->depth != 8 && info->depth != 16 ) return 0;
        break;
    default:
        return 0;
    }
    info->pixel_bits = info->channels * info->depth;
    return 1;
}

/* a row as it was before the encoder's filter: "step" is a pixel's
   bytes, "prior" the row above as it is now, or NULL for the first */
static void png_unfilter( uint8_t *row, const uint8_t *prior, unsigned int bytes, unsigned int step, int filter )
{
    unsigned int i;

    switch ( filter ) {
    case 1:
        for ( i = step; i < bytes; i++ ) row[i] = (uint8_t)( row[i] + row[i - step] );
        break;
    case 2:
        if ( prior ) {
            for ( i = 0; i < bytes; i++ ) row[i] = (uint8_t)( row[i] + prior[i] );
        }
        break;
    case 3:
        for ( i = 0; i < bytes; i++ ) {
            unsigned int left = i >= step ? row[i - step] : 0, up = prior ? prior[i] : 0;

            row[i] = (uint8_t)( row[i] + ( ( left + up ) >> 1 ) );
        }
        break;
    case 4:
        for ( i = 0; i < bytes; i++ ) {
            int left = i >= step ? row[i - step] : 0, up = prior ? prior[i] : 0;
            int corner = ( prior && i >= step ) ? prior[i - step] : 0;
            int guess = left + up - corner;
            int from_left = guess > left ? guess - left : left - guess;
            int from_up = guess > up ? guess - up : up - guess;
            int from_corner = guess > corner ? guess - corner : corner - guess;
            int pick = ( from_left <= from_up && from_left <= from_corner ) ? left
                       : ( from_up <= from_corner ) ? up : corner;

            row[i] = (uint8_t)( row[i] + pick );
        }
        break;
    default:
        break;
    }
}

/* "width" pixels of an unfiltered row as red, green, blue, solid */
static void png_expand( const PNGINFO *info, const uint8_t *row, int width, uint8_t *out )
{
    int x, depth = info->depth;

    switch ( info->ctype ) {
    case 0:
        for ( x = 0; x < width; x++, out += 4 ) {
            unsigned int value, grey;

            if ( depth == 16 ) {
                value = ( (unsigned int)row[x * 2] << 8 ) | row[x * 2 + 1];
                grey = row[x * 2];
            } else if ( depth == 8 ) {
                value = grey = row[x];
            } else {
                value = ( row[( x * depth ) >> 3] >> ( 8 - depth - ( ( x * depth ) & 7 ) ) ) & ( ( 1u << depth ) - 1 );
                grey = value * 255 / ( ( 1u << depth ) - 1 );
            }
            out[0] = out[1] = out[2] = (uint8_t)grey;
            out[3] = (uint8_t)( ( info->key_set && value == info->key[0] ) ? 0 : 255 );
        }
        break;
    case 2:
        for ( x = 0; x < width; x++, out += 4 ) {
            if ( depth == 16 ) {
                const uint8_t *at = row + x * 6;

                out[0] = at[0];
                out[1] = at[2];
                out[2] = at[4];
                out[3] = (uint8_t)( ( info->key_set && ( ( (unsigned int)at[0] << 8 ) | at[1] ) == info->key[0] &&
                                      ( ( (unsigned int)at[2] << 8 ) | at[3] ) == info->key[1] &&
                                      ( ( (unsigned int)at[4] << 8 ) | at[5] ) == info->key[2] ) ? 0 : 255 );
            } else {
                const uint8_t *at = row + x * 3;

                out[0] = at[0];
                out[1] = at[1];
                out[2] = at[2];
                out[3] = (uint8_t)( ( info->key_set && at[0] == info->key[0] && at[1] == info->key[1] &&
                                      at[2] == info->key[2] ) ? 0 : 255 );
            }
        }
        break;
    case 3:
        for ( x = 0; x < width; x++, out += 4 ) {
            int entry = depth == 8 ? row[x]
                        : ( row[( x * depth ) >> 3] >> ( 8 - depth - ( ( x * depth ) & 7 ) ) ) & ( ( 1 << depth ) - 1 );

            if ( entry < info->nplte ) {
                out[0] = info->plte[entry * 3];
                out[1] = info->plte[entry * 3 + 1];
                out[2] = info->plte[entry * 3 + 2];
            } else {
                out[0] = out[1] = out[2] = 0;
            }
            out[3] = (uint8_t)( entry < info->ntrns ? info->trns[entry] : 255 );
        }
        break;
    case 4:
        for ( x = 0; x < width; x++, out += 4 ) {
            const uint8_t *at = row + x * ( depth == 16 ? 4 : 2 );

            out[0] = out[1] = out[2] = at[0];
            out[3] = at[depth == 16 ? 2 : 1];
        }
        break;
    default:
        for ( x = 0; x < width; x++, out += 4 ) {
            if ( depth == 16 ) {
                const uint8_t *at = row + x * 8;

                out[0] = at[0];
                out[1] = at[2];
                out[2] = at[4];
                out[3] = at[6];
            } else {
                mem_cpy( out, row + x * 4, 4 );
            }
        }
        break;
    }
}

/* the seven passes of an interlaced PNG: where each starts and how far
   its pixels are apart */
static const uint8_t pass_x0[7] = { 0, 4, 0, 2, 0, 1, 0 }, pass_y0[7] = { 0, 0, 4, 0, 2, 0, 1 };
static const uint8_t pass_dx[7] = { 8, 8, 4, 4, 2, 2, 1 }, pass_dy[7] = { 8, 8, 8, 4, 4, 2, 2 };

static int png_size( const uint8_t *data, unsigned int len, int *width, int *height )
{
    PNGINFO info;

    if ( len < 33 || mem_cmp( data + 12, "IHDR", 4 ) != 0 || be32( data + 8 ) < 13 ) return 0;
    mem_set( &info, 0, sizeof( info ) );
    if ( !png_header( data + 16, &info ) ) return 0;
    *width = info.width;
    *height = info.height;
    return 1;
}

/* One row of a pass of an interlaced picture that did not all come:
   each of its pixels is put over the whole square the pass gives it
   (8 by 8 in the first pass, down to 1 by 1 in the last), so that what
   a later pass would have filled in is not left empty. */
static void png_spread( uint8_t *whole, const PNGINFO *info, int pass, int row, int across, const uint8_t *line )
{
    static const uint8_t wide[7] = { 8, 4, 4, 2, 2, 1, 1 }, high[7] = { 8, 8, 4, 4, 2, 2, 1 };
    int top = pass_y0[pass] + row * pass_dy[pass], x, i, j;

    for ( x = 0; x < across; x++ ) {
        int left = pass_x0[pass] + x * pass_dx[pass];

        for ( j = 0; j < high[pass] && top + j < info->height; j++ ) {
            uint8_t *to = whole + ( (unsigned int)( top + j ) * (unsigned int)info->width + (unsigned int)left ) * 4;

            for ( i = 0; i < wide[pass] && left + i < info->width; i++ ) {
                mem_cpy( to + i * 4, line + x * 4, 4 );
            }
        }
    }
}

static int png_decode( const uint8_t *data, unsigned int len, SINK *sink )
{
    PNGINFO        info;
    unsigned int   pos = 8, packed_len = 0, row_bytes, step, raw_size = 0, made = 0, offset = 0;
    int            have_header = 0, npacked = 0, has_alpha, pass, row, ok = 0, part = 0;
    const uint8_t *packed = NULL;
    uint8_t       *joined = NULL, *raw = NULL, *line = NULL, *whole = NULL;

    mem_set( &info, 0, sizeof( info ) );
    while ( len - pos >= 12 ) {
        uint32_t       size = be32( data + pos );
        const uint8_t *type = data + pos + 4, *body = data + pos + 8;
        int            cut = size > len - pos - 12;     /* the file ends inside this chunk */

        if ( cut ) {
            /* of a chunk of pixels, what there is of it counts */
            if ( !have_header || mem_cmp( type, "IDAT", 4 ) != 0 ) break;
            size = len - pos - 8;
        }
        if ( mem_cmp( type, "IHDR", 4 ) == 0 ) {
            if ( have_header || size < 13 || !png_header( body, &info ) ) return 0;
            have_header = 1;
        } else if ( !have_header ) {
            return 0;
        } else if ( mem_cmp( type, "PLTE", 4 ) == 0 ) {
            info.plte = body;
            info.nplte = (int)MIN( size / 3, 256 );
        } else if ( mem_cmp( type, "tRNS", 4 ) == 0 ) {
            if ( info.ctype == 3 ) {
                info.trns = body;
                info.ntrns = (int)MIN( size, 256 );
            } else if ( info.ctype == 0 && size >= 2 ) {
                info.key_set = 1;
                info.key[0] = ( (unsigned int)body[0] << 8 ) | body[1];
            } else if ( info.ctype == 2 && size >= 6 ) {
                info.key_set = 1;
                info.key[0] = ( (unsigned int)body[0] << 8 ) | body[1];
                info.key[1] = ( (unsigned int)body[2] << 8 ) | body[3];
                info.key[2] = ( (unsigned int)body[4] << 8 ) | body[5];
            }
        } else if ( mem_cmp( type, "IDAT", 4 ) == 0 ) {
            if ( npacked == 0 ) packed = body;
            if ( size > IMG_WORK_MOST - packed_len ) return 0;
            packed_len += size;
            npacked++;
        } else if ( mem_cmp( type, "IEND", 4 ) == 0 ) {
            break;
        }
        if ( cut ) break;
        pos += 12 + size;
    }
    if ( !have_header || packed_len == 0 ) return 0;
    if ( info.ctype == 3 && info.nplte == 0 ) return 0;
    /* a color key of fewer than 16 bits is compared with the sample as
       the file holds it */
    if ( info.key_set && info.depth == 8 ) {
        info.key[0] &= 255;
        info.key[1] &= 255;
        info.key[2] &= 255;
    }
    has_alpha = info.ctype == 4 || info.ctype == 6 || info.ntrns > 0 || info.key_set;

    /* how many bytes the pixels are before they are packed */
    row_bytes = ( (unsigned int)info.width * (unsigned int)info.pixel_bits + 7 ) / 8;
    step = (unsigned int)( info.pixel_bits + 7 ) / 8;
    if ( !info.interlace ) {
        raw_size = (unsigned int)info.height * ( row_bytes + 1 );
    } else {
        for ( pass = 0; pass < 7; pass++ ) {
            int across = ( info.width - pass_x0[pass] + pass_dx[pass] - 1 ) / pass_dx[pass];
            int down = ( info.height - pass_y0[pass] + pass_dy[pass] - 1 ) / pass_dy[pass];

            if ( across > 0 && down > 0 ) {
                raw_size += (unsigned int)down * ( ( (unsigned int)across * (unsigned int)info.pixel_bits + 7 ) / 8 + 1 );
            }
        }
    }
    if ( raw_size > IMG_WORK_MOST ) return 0;
    if ( info.interlace && (unsigned int)info.width * (unsigned int)info.height > IMG_WORK_MOST / 4 ) return 0;

    /* the packed bytes in one piece */
    if ( npacked > 1 ) {
        unsigned int at = 0;

        joined = (uint8_t *)try_alloc( packed_len );
        if ( joined == NULL ) {
            sink->no_memory = 1;
            return 0;
        }
        pos = 8;
        while ( len - pos >= 12 ) {
            uint32_t size = be32( data + pos );
            int      cut = size > len - pos - 12;

            if ( cut ) size = len - pos - 8;            /* as the first reading took it */
            if ( mem_cmp( data + pos + 4, "IDAT", 4 ) == 0 && size <= packed_len - at ) {
                mem_cpy( joined + at, data + pos + 8, size );
                at += size;
            } else if ( mem_cmp( data + pos + 4, "IEND", 4 ) == 0 ) {
                break;
            }
            if ( cut ) break;
            pos += 12 + size;
        }
        packed = joined;
    }

    raw = (uint8_t *)try_alloc( raw_size );
    line = (uint8_t *)try_alloc( (unsigned int)info.width * 4 );
    if ( info.interlace ) whole = (uint8_t *)try_alloc( (unsigned int)info.width * (unsigned int)info.height * 4 );
    if ( raw == NULL || line == NULL || ( info.interlace && whole == NULL ) ) {
        sink->no_memory = 1;
    } else {
        /* A FILE CUT SHORT SHOWS WHAT CAME OF IT.  The rows that were
           decoded are shown and the rest is clear; of an interlaced
           picture, every pixel that came fills the square it stands
           for, so the picture is whole but coarse where the later
           passes are missing. */
        part = !zlib_inflate_part( packed, packed_len, raw, raw_size, &made ) || made < raw_size;
    }
    if ( made > 0 && made <= raw_size && sink_start( sink, info.width, info.height, has_alpha || ( part && info.interlace ) ) ) {
        ok = 1;
        if ( !info.interlace ) {
            for ( row = 0; row < info.height; row++ ) {
                uint8_t *at = raw + (unsigned int)row * ( row_bytes + 1 );

                if ( (unsigned int)( row + 1 ) * ( row_bytes + 1 ) > made ) break;
                png_unfilter( at + 1, row ? at - row_bytes : NULL, row_bytes, step, at[0] );
                png_expand( &info, at + 1, info.width, line );
                sink_row( sink, line );
            }
        } else {
            int cut = 0;

            mem_set( whole, 0, (unsigned int)info.width * (unsigned int)info.height * 4 );
            for ( pass = 0; pass < 7 && !cut; pass++ ) {
                int          across = ( info.width - pass_x0[pass] + pass_dx[pass] - 1 ) / pass_dx[pass];
                int          down = ( info.height - pass_y0[pass] + pass_dy[pass] - 1 ) / pass_dy[pass];
                unsigned int bytes;
                int          x;

                if ( across <= 0 || down <= 0 ) continue;
                bytes = ( (unsigned int)across * (unsigned int)info.pixel_bits + 7 ) / 8;
                for ( row = 0; row < down; row++ ) {
                    uint8_t *at = raw + offset, *to;

                    if ( offset + bytes + 1 > made ) {
                        cut = 1;
                        break;
                    }
                    png_unfilter( at + 1, row ? at - bytes : NULL, bytes, step, at[0] );
                    png_expand( &info, at + 1, across, line );
                    to = whole + ( (unsigned int)( pass_y0[pass] + row * pass_dy[pass] ) * (unsigned int)info.width +
                                   pass_x0[pass] ) * 4;
                    for ( x = 0; x < across; x++ ) {
                        mem_cpy( to + (unsigned int)x * pass_dx[pass] * 4, line + x * 4, 4 );
                    }
                    if ( part ) {
                        png_spread( whole, &info, pass, row, across, line );
                    }
                    offset += bytes + 1;
                }
            }
            for ( row = 0; row < info.height; row++ ) {
                sink_row( sink, whole + (unsigned int)row * (unsigned int)info.width * 4 );
            }
        }
    }
    xfree( joined );
    xfree( raw );
    xfree( line );
    xfree( whole );
    return ok;
}

/* ------------------------------------------------------------------ */
/* GIF                                                                 */
/* ------------------------------------------------------------------ */
typedef struct {
    int            screen_w, screen_h;  /* the whole picture */
    int            left, top, width, height;    /* the first image in it */
    int            interlaced;
    const uint8_t *colors;              /* its palette: three bytes an entry */
    int            ncolors;
    int            clear;               /* the entry that is clear, or -1 */
    unsigned int   data;                /* where its packed pixels begin: the code size byte */
} GIFINFO;

/* the file walked to its first image: 0 when there is none (yet) */
static int gif_walk( const uint8_t *data, unsigned int len, GIFINFO *info )
{
    unsigned int   pos = 13;
    const uint8_t *global = NULL;
    int            nglobal = 0;

    if ( len < 13 || mem_cmp( data, "GIF8", 4 ) != 0 || ( data[4] != '7' && data[4] != '9' ) || data[5] != 'a' ) return 0;
    mem_set( info, 0, sizeof( *info ) );
    info->screen_w = (int)le16( data + 6 );
    info->screen_h = (int)le16( data + 8 );
    info->clear = -1;
    if ( data[10] & 0x80 ) {
        nglobal = 1 << ( ( data[10] & 7 ) + 1 );
        if ( len - pos < (unsigned int)nglobal * 3 ) return 0;
        global = data + pos;
        pos += (unsigned int)nglobal * 3;
    }
    while ( pos < len ) {
        int kind = data[pos++];

        if ( kind == 0x21 ) {
            /* an extension: its label, then blocks to an empty one */
            if ( len - pos < 2 ) return 0;
            if ( data[pos] == 0xF9 && data[pos + 1] >= 4 && len - pos >= 6 ) {
                info->clear = ( data[pos + 2] & 1 ) ? data[pos + 5] : -1;
            }
            pos++;
            for ( ;; ) {
                unsigned int size;

                if ( pos >= len ) return 0;
                size = data[pos++];
                if ( size == 0 ) break;
                if ( len - pos < size ) return 0;
                pos += size;
            }
        } else if ( kind == 0x2C ) {
            if ( len - pos < 9 ) return 0;
            info->left = (int)le16( data + pos );
            info->top = (int)le16( data + pos + 2 );
            info->width = (int)le16( data + pos + 4 );
            info->height = (int)le16( data + pos + 6 );
            info->interlaced = ( data[pos + 8] & 0x40 ) != 0;
            info->colors = global;
            info->ncolors = nglobal;
            if ( data[pos + 8] & 0x80 ) {
                int count = 1 << ( ( data[pos + 8] & 7 ) + 1 );

                if ( len - pos - 9 < (unsigned int)count * 3 ) return 0;
                info->colors = data + pos + 9;
                info->ncolors = count;
                pos += (unsigned int)count * 3;
            }
            pos += 9;
            info->data = pos;
            if ( info->width < 1 || info->height < 1 ) return 0;
            if ( info->screen_w < 1 || info->screen_h < 1 ) {
                /* a file that gives the whole no size: the image is the whole */
                info->screen_w = info->left + info->width;
                info->screen_h = info->top + info->height;
            }
            return info->screen_w <= IMAGE_MAX_SIDE && info->screen_h <= IMAGE_MAX_SIDE;
        } else {
            return 0;                   /* the end mark, or nothing a GIF has */
        }
    }
    return 0;
}

typedef struct {
    const uint8_t *data;
    unsigned int   len, pos;
    unsigned int   in_block;            /* bytes left in the block being read */
    uint32_t       bits;
    int            nbits;
    int            ended;
} GIFBITS;

static int gif_code( GIFBITS *in, int size )
{
    int code;

    while ( in->nbits < size ) {
        if ( in->ended ) return -1;
        if ( in->in_block == 0 ) {
            /* the next block; an empty one is the end of the pixels */
            if ( in->pos >= in->len || in->data[in->pos] == 0 ) {
                in->ended = 1;
                return -1;
            }
            in->in_block = in->data[in->pos++];
        }
        if ( in->pos >= in->len ) {
            in->ended = 1;
            return -1;
        }
        in->bits |= (uint32_t)in->data[in->pos++] << in->nbits;
        in->nbits += 8;
        in->in_block--;
    }
    code = (int)( in->bits & ( ( 1u << size ) - 1 ) );
    in->bits >>= size;
    in->nbits -= size;
    return code;
}

static int gif_decode( const uint8_t *data, unsigned int len, SINK *sink )
{
    static const uint8_t pass_start[4] = { 0, 4, 2, 1 }, pass_step[4] = { 8, 8, 4, 2 };
    GIFINFO      info;
    GIFBITS      in;
    uint16_t    *prefix;
    uint8_t     *suffix, *stack, *frame, *line;
    unsigned int area, written = 0;
    int          least, clear_code, end_code, next, size, prev = -1, first = 0;
    int          x = 0, y = 0, pass = 0, row, has_alpha, ok = 0;

    if ( !gif_walk( data, len, &info ) || info.data >= len ) return 0;
    least = data[info.data];
    if ( least < 2 || least > 8 ) return 0;
    /* the first picture's own size is the file's word too, and is held
       to the same limits as the screen's before it is a size of memory */
    if ( info.width < 1 || info.height < 1 || info.width > IMAGE_MAX_SIDE || info.height > IMAGE_MAX_SIDE ) return 0;
    area = (unsigned int)info.width * (unsigned int)info.height;
    if ( area > IMG_WORK_MOST || claims_too_much( area, (unsigned int)info.screen_w * (unsigned int)info.screen_h, 64 ) ) {
        return 0;
    }
    has_alpha = info.clear >= 0 || info.left != 0 || info.top != 0 || info.width < info.screen_w ||
                info.height < info.screen_h;

    prefix = (uint16_t *)try_alloc( 4096 * sizeof( uint16_t ) );
    suffix = (uint8_t *)try_alloc( 4096 );
    stack = (uint8_t *)try_alloc( 4096 );
    frame = (uint8_t *)try_alloc( area );
    line = (uint8_t *)try_alloc( (unsigned int)info.screen_w * 4 );
    if ( prefix == NULL || suffix == NULL || stack == NULL || frame == NULL || line == NULL ) {
        sink->no_memory = 1;
        goto done;
    }
    mem_set( frame, info.clear >= 0 ? info.clear : 0, area );

    mem_set( &in, 0, sizeof( in ) );
    in.data = data;
    in.len = len;
    in.pos = info.data + 1;
    clear_code = 1 << least;
    end_code = clear_code + 1;
    next = clear_code + 2;
    size = least + 1;
    while ( written < area ) {
        int code = gif_code( &in, size ), walk, depth = 0;

        if ( code < 0 || code == end_code ) break;
        if ( code == clear_code ) {
            next = clear_code + 2;
            size = least + 1;
            prev = -1;
            continue;
        }
        if ( prev < 0 ) {
            if ( code >= clear_code ) break;
            stack[depth++] = (uint8_t)code;
            first = code;
        } else {
            if ( code > next || ( code == next && next >= 4096 ) ) break;
            walk = code;
            if ( code == next ) {
                stack[depth++] = (uint8_t)first;
                walk = prev;
            }
            while ( walk >= clear_code && depth < 4095 ) {
                stack[depth++] = suffix[walk];
                walk = prefix[walk];
            }
            if ( walk >= clear_code ) break;
            stack[depth++] = (uint8_t)walk;
            first = walk;
            if ( next < 4096 ) {
                prefix[next] = (uint16_t)prev;
                suffix[next] = (uint8_t)first;
                next++;
                if ( next == ( 1 << size ) && size < 12 ) size++;
            }
        }
        prev = code;

        /* the string comes off the stack the right way round, a pixel
           at a time to where the image's order puts it */
        while ( depth > 0 && written < area ) {
            frame[(unsigned int)y * (unsigned int)info.width + (unsigned int)x] = stack[--depth];
            written++;
            if ( ++x == info.width ) {
                x = 0;
                if ( !info.interlaced ) {
                    y++;
                } else {
                    y += pass_step[pass];
                    while ( y >= info.height && pass < 3 ) {
                        pass++;
                        y = pass_start[pass];
                    }
                }
                if ( y >= info.height ) written = area;
            }
        }
    }

    if ( claims_too_much( written, area, 16 ) ) goto done;
    if ( !sink_start( sink, info.screen_w, info.screen_h, has_alpha ) ) goto done;
    ok = 1;
    for ( row = 0; row < info.screen_h; row++ ) {
        int from_y = row - info.top;

        mem_set( line, 0, (unsigned int)info.screen_w * 4 );
        if ( from_y >= 0 && from_y < info.height ) {
            const uint8_t *from = frame + (unsigned int)from_y * (unsigned int)info.width;

            for ( x = 0; x < info.width; x++ ) {
                int at = info.left + x, entry = from[x];

                if ( at >= info.screen_w ) break;
                if ( entry != info.clear && entry < info.ncolors ) {
                    line[at * 4] = info.colors[entry * 3];
                    line[at * 4 + 1] = info.colors[entry * 3 + 1];
                    line[at * 4 + 2] = info.colors[entry * 3 + 2];
                    line[at * 4 + 3] = 255;
                } else if ( entry != info.clear ) {
                    line[at * 4 + 3] = 255;     /* a color the palette has not got: black */
                }
            }
        }
        sink_row( sink, line );
    }

done:
    xfree( prefix );
    xfree( suffix );
    xfree( stack );
    xfree( frame );
    xfree( line );
    return ok;
}

/* ------------------------------------------------------------------ */
/* BMP                                                                 */
/* ------------------------------------------------------------------ */
typedef struct {
    int          width, height, top_down;
    int          bits;
    unsigned int pixels;                /* where they are in the file */
    unsigned int palette;               /* where the colors are, and how big each is */
    int          entry, ncolors;
    uint32_t     mask[3];               /* 16 and 32 bits: where red, green and blue are */
} BMPINFO;

static int bmp_header( const uint8_t *data, unsigned int len, BMPINFO *info )
{
    uint32_t head, packing = 0;
    int32_t  width, height;

    if ( len < 26 || data[0] != 'B' || data[1] != 'M' ) return 0;
    mem_set( info, 0, sizeof( *info ) );
    info->pixels = le32( data + 10 );
    head = le32( data + 14 );
    if ( head == 12 ) {
        width = (int32_t)le16( data + 18 );
        height = (int32_t)le16( data + 20 );
        info->bits = (int)le16( data + 24 );
        info->entry = 3;
    } else if ( head >= 40 && head <= 0x10000UL && len >= 54 ) {
        width = (int32_t)le32( data + 18 );
        height = (int32_t)le32( data + 22 );
        info->bits = (int)le16( data + 28 );
        packing = le32( data + 30 );
        info->entry = 4;
    } else {
        return 0;
    }
    if ( height < 0 ) {
        info->top_down = 1;
        height = -height;
    }
    if ( width < 1 || height < 1 || width > IMAGE_MAX_SIDE || height > IMAGE_MAX_SIDE ) return 0;
    info->width = (int)width;
    info->height = (int)height;
    info->palette = 14 + head;
    switch ( info->bits ) {
    case 1: case 4: case 8:
        if ( packing != 0 ) return 0;
        info->ncolors = 1 << info->bits;
        if ( info->palette > len || ( len - info->palette ) / (unsigned int)info->entry < (unsigned int)info->ncolors ) {
            info->ncolors = info->palette > len ? 0 : (int)( ( len - info->palette ) / (unsigned int)info->entry );
        }
        break;
    case 16: case 32:
        if ( packing == 3 && len >= 66 ) {
            info->mask[0] = le32( data + 54 );
            info->mask[1] = le32( data + 58 );
            info->mask[2] = le32( data + 62 );
        } else if ( packing == 0 && info->bits == 16 ) {
            info->mask[0] = 0x7C00;
            info->mask[1] = 0x03E0;
            info->mask[2] = 0x001F;
        } else if ( packing == 0 ) {
            info->mask[0] = 0xFF0000UL;
            info->mask[1] = 0x00FF00UL;
            info->mask[2] = 0x0000FFUL;
        } else {
            return 0;
        }
        break;
    case 24:
        if ( packing != 0 ) return 0;
        break;
    default:
        return 0;
    }
    return 1;
}

/* the part of a pixel a mask picks, as 0 to 255 */
static unsigned int mask_part( uint32_t pixel, uint32_t mask )
{
    int shift = 0, bits = 0;

    if ( mask == 0 ) return 0;
    while ( !( ( mask >> shift ) & 1 ) ) shift++;
    while ( bits < 32 - shift && ( ( mask >> ( shift + bits ) ) & 1 ) ) bits++;
    pixel = ( pixel & mask ) >> shift;
    if ( bits >= 8 ) return (unsigned int)( pixel >> ( bits - 8 ) );
    return (unsigned int)( pixel * 255 / ( ( 1u << bits ) - 1 ) );
}

static int bmp_decode( const uint8_t *data, unsigned int len, SINK *sink )
{
    BMPINFO      info;
    unsigned int stride, need;
    uint8_t     *line;
    int          row, x;

    if ( !bmp_header( data, len, &info ) ) return 0;
    stride = ( ( (unsigned int)info.width * (unsigned int)info.bits + 31 ) / 32 ) * 4;
    if ( claims_too_much( info.pixels < len ? ( len - info.pixels ) / stride : 0, (unsigned int)info.height, 16 ) ) return 0;
    need = ( (unsigned int)info.width * (unsigned int)info.bits + 7 ) / 8;
    line = (uint8_t *)try_alloc( (unsigned int)info.width * 4 );
    if ( line == NULL ) {
        sink->no_memory = 1;
        return 0;
    }
    if ( !sink_start( sink, info.width, info.height, 0 ) ) {
        xfree( line );
        return 0;
    }
    for ( row = 0; row < info.height; row++ ) {
        unsigned int   file_row = (unsigned int)( info.top_down ? row : info.height - 1 - row );
        const uint8_t *from;
        uint8_t       *out = line;

        /* a row the file has not got is white */
        if ( info.pixels > len || file_row * stride > len - info.pixels ||
             len - info.pixels - file_row * stride < need ) {
            mem_set( line, 255, (unsigned int)info.width * 4 );
            sink_row( sink, line );
            continue;
        }
        from = data + info.pixels + file_row * stride;
        for ( x = 0; x < info.width; x++, out += 4 ) {
            out[3] = 255;
            if ( info.bits <= 8 ) {
                int entry = info.bits == 8 ? from[x]
                            : ( from[( x * info.bits ) >> 3] >> ( 8 - info.bits - ( ( x * info.bits ) & 7 ) ) ) &
                              ( ( 1 << info.bits ) - 1 );

                if ( entry < info.ncolors ) {
                    const uint8_t *color = data + info.palette + (unsigned int)entry * (unsigned int)info.entry;

                    out[0] = color[2];
                    out[1] = color[1];
                    out[2] = color[0];
                } else {
                    out[0] = out[1] = out[2] = 0;
                }
            } else if ( info.bits == 24 ) {
                out[0] = from[x * 3 + 2];
                out[1] = from[x * 3 + 1];
                out[2] = from[x * 3];
            } else {
                uint32_t pixel = info.bits == 16 ? le16( from + x * 2 ) : le32( from + x * 4 );

                out[0] = (uint8_t)mask_part( pixel, info.mask[0] );
                out[1] = (uint8_t)mask_part( pixel, info.mask[1] );
                out[2] = (uint8_t)mask_part( pixel, info.mask[2] );
            }
        }
        sink_row( sink, line );
    }
    xfree( line );
    return 1;
}

/* ------------------------------------------------------------------ */
/* any picture                                                         */
/* ------------------------------------------------------------------ */
static int kind_of( const uint8_t *data, unsigned int len )
{
    if ( len >= 8 && mem_cmp( data, png_mark, 8 ) == 0 ) return IK_PNG;
    if ( len >= 6 && mem_cmp( data, "GIF8", 4 ) == 0 ) return IK_GIF;
    if ( len >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF ) return IK_JPEG;
    if ( len >= 2 && data[0] == 'B' && data[1] == 'M' ) return IK_BMP;
    return IK_NONE;
}

int image_info( const uint8_t *data, unsigned int len, int *width, int *height )
{
    int     kind = kind_of( data, len ), known = 0;
    GIFINFO gif;
    BMPINFO bmp;

    switch ( kind ) {
    case IK_PNG:
        known = png_size( data, len, width, height );
        break;
    case IK_GIF:
        known = gif_walk( data, len, &gif );
        if ( known ) {
            *width = gif.screen_w;
            *height = gif.screen_h;
        }
        break;
    case IK_JPEG:
        known = jpeg_size( data, len, width, height );
        break;
    case IK_BMP:
        known = bmp_header( data, len, &bmp );
        if ( known ) {
            *width = bmp.width;
            *height = bmp.height;
        }
        break;
    default:
        break;
    }
    return known ? kind : IK_NONE;
}

PIXMAP *image_decode( const uint8_t *data, unsigned int len, int want_w, int want_h, int colors, int *refused )
{
    SINK    sink;
    PIXMAP *map;

    mem_set( &sink, 0, sizeof( sink ) );
    sink.want_w = want_w;
    sink.want_h = want_h;
    sink.colors = colors == 16 ? 16 : 256;
    switch ( kind_of( data, len ) ) {
    case IK_PNG:  png_decode( data, len, &sink ); break;
    case IK_GIF:  gif_decode( data, len, &sink ); break;
    case IK_JPEG: jpeg_decode( data, len, &sink ); break;
    case IK_BMP:  bmp_decode( data, len, &sink ); break;
    default:      break;
    }
    xfree( sink.sum );
    xfree( sink.count );
    xfree( sink.line );
    map = sink.map;
    if ( map == NULL || sink.next_dst == 0 ) {
        pixmap_free( map );
        if ( refused ) *refused = !sink.no_memory;
        return NULL;
    }
    if ( refused ) *refused = 0;

    if ( sink.next_dst < map->height ) {
        /* the file was cut off: the rows it had not got are clear, or
           white when there is no memory to say so */
        unsigned int area = (unsigned int)map->width * (unsigned int)map->height;
        unsigned int have = (unsigned int)map->width * (unsigned int)sink.next_dst;

        if ( map->alpha == NULL ) {
            map->alpha = (uint8_t *)try_alloc( area );
            if ( map->alpha ) {
                mem_set( map->alpha, 255, have );
                mem_set( map->alpha + have, 0, area - have );
            }
        }
    } else if ( map->alpha && !sink.any_clear ) {
        xfree( map->alpha );            /* it said it had clear parts and had none */
        map->alpha = NULL;
    }
    return map;
}

/* ------------------------------------------------------------------ */
/* onto the screen                                                     */
/* ------------------------------------------------------------------ */
void pixmap_draw( const PIXMAP *map, int x, int y, int x0, int y0, int x1, int y1 )
{
    int left = MAX( x, x0 ), top = MAX( y, y0 );
    int right = MIN( x + map->width - 1, x1 ), bottom = MIN( y + map->height - 1, y1 );
    int row, col, shown = gfx_colors == 16 ? 15 : 255;

    left = MAX( left, 0 );
    top = MAX( top, 0 );
    right = MIN( right, gfx_width - 1 );
    bottom = MIN( bottom, gfx_height - 1 );
    if ( left > right || top > bottom ) return;
    if ( map->alpha == NULL ) {
        gfx_blit( left, top, right - left + 1, bottom - top + 1,
                  map->pixels + (unsigned int)( top - y ) * (unsigned int)map->width + ( left - x ), map->width );
        return;
    }
    for ( row = top; row <= bottom; row++ ) {
        unsigned int   at = (unsigned int)( row - y ) * (unsigned int)map->width + (unsigned int)( left - x );
        const uint8_t *from = map->pixels + at, *solid = map->alpha + at;
        uint8_t       *to = gfx_row( row );

        if ( to == NULL ) continue;
        to += left;
        for ( col = 0; col <= right - left; col++ ) {
            unsigned int part = solid[col];

            if ( part == 255 ) {
                to[col] = from[col];
            } else if ( part > 0 ) {
                uint32_t     under = palette_rgb( to[col] & shown ), over = palette_rgb( from[col] );
                unsigned int rest = 255 - part;
                unsigned int red = ( ( ( over >> 16 ) & 255 ) * part + ( ( under >> 16 ) & 255 ) * rest + 127 ) / 255;
                unsigned int green = ( ( ( over >> 8 ) & 255 ) * part + ( ( under >> 8 ) & 255 ) * rest + 127 ) / 255;
                unsigned int blue = ( ( over & 255 ) * part + ( under & 255 ) * rest + 127 ) / 255;

                to[col] = (uint8_t)gfx_rgb( ( (uint32_t)red << 16 ) | ( (uint32_t)green << 8 ) | blue );
            }
        }
    }
    gfx_dirty( left, top, right, bottom );
}
