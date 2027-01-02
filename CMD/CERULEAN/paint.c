/*
 * PAINT.C - the boxes drawn, and what is under a point (BOX.H).
 *
 * THE ORDER.  For each box: its background and border; then, of what
 * it holds, what is positioned behind (a z-index below 0), the blocks
 * in the order of the page, the floats, the lines of text, and last
 * what is positioned, those with a z-index above 0 after the rest.
 * That is the order CSS asks for, done a box at a time and not a layer
 * at a time: right for pages as they are usually made.
 *
 * layout_hit walks the same way and keeps the last thing it meets at
 * the point, which is the one drawn on top.
 *
 * COLORS.  A color with some of what is under it showing through is
 * mixed with the color known to be under it - the nearest background
 * above - and drawn solid.  Text is drawn through gfx_cover over
 * whatever the picture holds.
 *
 * ON A SCREEN OF SIXTEEN COLORS A FILL IS TWO OR THREE OF THEM MIXED.
 * The nearest of the sixteen to most colors of a page is a grey, so a
 * page drawn in nearest colors is a page in black, white and grey: a
 * forum's dull blue came out dark grey on a plain VGA.  A fill is
 * drawn there as a pattern of colors in the shares that give the color
 * wanted (mix_find), set out from the corner of the page, not of the
 * screen, so that what scrolls and what is painted after still meet.
 * A color close to one of the sixteen is that one, solid.  Text, and
 * anything too thin to hold a pattern - a border, an underline, the
 * rows a bullet is made of - is one color: the nearest to the color
 * wanted made as strong as its brightness allows (ink_of), so that a
 * link in a dull blue is blue and not grey.  A screen of 256 colors is
 * drawn as before.
 *
 * Only what lies between the top and the bottom of the clip rectangle
 * is visited at all: every box knows how far what is in it reaches
 * (box->top, box->bottom).
 */
#include "layint.h"
#include "forms.h"
#include "image.h"
#include "disp.h"

int input_kind( const NODE *node );     /* LAYOUT.C */

enum { PH_NONE, PH_BELOW, PH_FLOW, PH_FLOAT, PH_ABOVE, PH_TOP };

typedef struct {
    const LAYOUT *lay;
    int32_t  dx, dy;            /* a point of the page is this far from its place on the screen */
    int      x0, y0, x1, y1;    /* the clip rectangle, on the screen */
    uint32_t last_rgb;          /* the color last turned into a pixel number... */
    int      last_pixel;        /* ...and the number; -1 for none yet */
} PAINT;

static void paint_box( PAINT *pt, BOX *box, int32_t ox, int32_t oy, uint32_t under );

/* when a child of a box is drawn */
static int phase_of( const BOX *box, int in_lines )
{
    int32_t layer = box->style->z_index;

    if ( box->kind == BK_MARKER ) {
        return (box->flags & BF_OUTSIDE) ? PH_FLOW : PH_NONE;
    }
    if ( box->kind != BK_BLOCK && box->kind != BK_REPLACED ) {
        return PH_NONE;
    }
    if ( (box->flags & BF_ABS) || (box->style->position != KW_static && !in_lines && !(box->flags & BF_FLOAT)) ) {
        return layer == Z_AUTO || layer == 0 ? PH_ABOVE : layer < 0 ? PH_BELOW : PH_TOP;
    }
    if ( box->flags & BF_FLOAT ) {
        return PH_FLOAT;
    }
    return in_lines ? PH_NONE : PH_FLOW;
}

/* "color" (0xAARRGGBB) over "under" */
static uint32_t over( uint32_t under, uint32_t color )
{
    uint32_t alpha = color >> 24, red, green, blue;

    if ( alpha >= 255 ) {
        return color & 0xFFFFFF;
    }
    red = (((color >> 16) & 0xFF) * alpha + ((under >> 16) & 0xFF) * (255 - alpha) + 127) / 255;
    green = (((color >> 8) & 0xFF) * alpha + ((under >> 8) & 0xFF) * (255 - alpha) + 127) / 255;
    blue = ((color & 0xFF) * alpha + (under & 0xFF) * (255 - alpha) + 127) / 255;
    return (red << 16) | (green << 8) | blue;
}

/* ------------------------------------------------------------------ */
/* sixteen colors                                                      */
/* ------------------------------------------------------------------ */
#define MIX_KEPT        24      /* the colors whose mixes are remembered */
#define MIX_SHARES      16      /* a pattern's pixels: 4 by 4 */
#define MIX_TRIED       6       /* the nearest of the sixteen a mix is made from */
#define MIX_THIN        2       /* a fill this thin is one color */
#define MIX_NEAR        800     /* this near one of the sixteen (squares, three parts) is that one */
/* Of two mixes as near the color, the one that shows least as a pattern
   is wanted.  What two colors of a mix are apart in hue costs a 64th of
   it (squares), and what they are apart in brightness the same: light
   blue is white, light cyan and light blue, which are all blue, before
   it is light cyan and light magenta, which only add up to it. */
#define MIX_HUE         64
#define MIX_BRIGHT      64
#define INK_GREY        24      /* a color whose parts are this near each other is a grey */
#define INK_MOST        3       /* how many times as strong a color is made, at most */

typedef struct {
    uint32_t rgb;
    uint8_t  used;
    uint8_t  solid;                 /* one color: tile[0] */
    uint8_t  tile[MIX_SHARES];      /* the color of each pixel of a pattern, by mix_order's number */
} MIX;

static MIX          mixes[MIX_KEPT];
static unsigned int mix_turn;           /* the next one to give up its place */
static uint8_t      as_light[256];      /* a part of a color as the light of it... */
static uint8_t      as_part[256];       /* ...and light as the part that gives it */
static uint8_t      vga_part[16][3], vga_light[16][3];
static int          vga_bright[16];     /* how bright each of the sixteen looks */
static uint32_t     vga_clash[16][16];  /* what two of them in one mix cost */
static int          mix_ready;

/* the order in which a pattern's pixels are given out */
static const uint8_t mix_order[4][4] = {
    {  0,  8,  2, 10 }, { 12,  4, 14,  6 }, {  3, 11,  1,  9 }, { 15,  7, 13,  5 }
};

static unsigned int part_apart( int one, int other )
{
    return (unsigned int)((one - other) * (one - other));
}

static int bright_of( int red, int green, int blue )
{
    return (2 * red + 5 * green + blue) / 8;
}

/* A screen shows a part of 128 at about a quarter of the light of 255,
   not half, so colors are mixed as light and the mix turned back.  The
   square and its root are near enough to the screen's curve. */
static void mix_tables( void )
{
    unsigned int value, light, root = 0;
    int          color, other;

    for ( value = 0; value < 256; value++ ) {
        as_light[value] = (uint8_t)((value * value + 127) / 255);
    }
    for ( light = 0; light < 256; light++ ) {
        while ( root < 255 && (root + 1) * (root + 1) <= light * 255 ) {
            root++;
        }
        as_part[light] = (uint8_t)root;
    }
    for ( color = 0; color < 16; color++ ) {
        uint32_t rgb = palette_rgb( color );

        vga_part[color][0] = (uint8_t)(rgb >> 16);
        vga_part[color][1] = (uint8_t)(rgb >> 8);
        vga_part[color][2] = (uint8_t)rgb;
        vga_light[color][0] = as_light[vga_part[color][0]];
        vga_light[color][1] = as_light[vga_part[color][1]];
        vga_light[color][2] = as_light[vga_part[color][2]];
        vga_bright[color] = bright_of( vga_part[color][0], vga_part[color][1], vga_part[color][2] );
    }
    for ( color = 0; color < 16; color++ ) {
        for ( other = 0; other < 16; other++ ) {
            /* hue: red and blue with the brightness taken out */
            unsigned int hue = part_apart( vga_part[color][0] - vga_bright[color],
                                           vga_part[other][0] - vga_bright[other] )
                               + part_apart( vga_part[color][2] - vga_bright[color],
                                             vga_part[other][2] - vga_bright[other] );

            vga_clash[color][other] = hue / MIX_HUE
                                      + part_apart( vga_bright[color], vga_bright[other] ) / MIX_BRIGHT;
        }
    }
    mix_ready = 1;
}

/* how far "rgb" is from each of the sixteen -> the nearest */
static int vga_nearest( uint32_t rgb, unsigned int *apart )
{
    int          red = (int)((rgb >> 16) & 0xFF), green = (int)((rgb >> 8) & 0xFF), blue = (int)(rgb & 0xFF);
    int          color, best = 0;
    unsigned int gap, least = 0;

    for ( color = 0; color < 16; color++ ) {
        gap = part_apart( vga_part[color][0], red ) + part_apart( vga_part[color][1], green )
              + part_apart( vga_part[color][2], blue );
        if ( apart != NULL ) {
            apart[color] = gap;
        }
        if ( color == 0 || gap < least ) {
            least = gap;
            best = color;
        }
    }
    return best;
}

/* The mix for "rgb": one of the sixteen when it is near enough, and
   otherwise the two or three of the MIX_TRIED nearest, in sixteenths,
   that come nearest - 15 pairs in 15 shares and 20 threes in 105. */
static void mix_find( uint32_t rgb, MIX *mix )
{
    int          want[3], tried[MIX_TRIED], taken[16], colors[3], shares[3], best_colors[3], best_shares[3];
    int          first, second, third, part, index, color, fill;
    unsigned int apart[16], cost, clash, least = 0xFFFFFFFFUL;

    want[0] = (int)((rgb >> 16) & 0xFF);
    want[1] = (int)((rgb >> 8) & 0xFF);
    want[2] = (int)(rgb & 0xFF);
    mix->rgb = rgb;
    mix->used = 1;
    mix->solid = 1;
    mix->tile[0] = (uint8_t)vga_nearest( rgb, apart );
    if ( apart[mix->tile[0]] <= MIX_NEAR ) {
        return;
    }
    for ( color = 0; color < 16; color++ ) {
        taken[color] = 0;
    }
    for ( index = 0; index < MIX_TRIED; index++ ) {
        tried[index] = -1;
        for ( color = 0; color < 16; color++ ) {
            if ( !taken[color] && (tried[index] < 0 || apart[color] < apart[tried[index]]) ) {
                tried[index] = color;
            }
        }
        taken[tried[index]] = 1;
    }
    best_colors[0] = best_colors[1] = best_colors[2] = mix->tile[0];
    best_shares[0] = MIX_SHARES;
    best_shares[1] = best_shares[2] = 0;
    for ( first = 0; first < MIX_TRIED - 1; first++ ) {
        for ( second = first + 1; second < MIX_TRIED; second++ ) {
            /* third == second: the two alone */
            for ( third = second; third < MIX_TRIED; third++ ) {
                colors[0] = tried[first];
                colors[1] = tried[second];
                colors[2] = tried[third];
                clash = vga_clash[colors[0]][colors[1]];
                if ( third != second ) {
                    clash = MAX( clash, MAX( vga_clash[colors[0]][colors[2]], vga_clash[colors[1]][colors[2]] ) );
                }
                if ( clash >= least ) {
                    continue;           /* no shares of these can do better */
                }
                for ( shares[0] = 1; shares[0] < MIX_SHARES; shares[0]++ ) {
                    for ( shares[1] = 1; shares[0] + shares[1] <= MIX_SHARES; shares[1]++ ) {
                        shares[2] = MIX_SHARES - shares[0] - shares[1];
                        if ( (third == second) != (shares[2] == 0) ) {
                            continue;   /* two colors have two shares, three have three */
                        }
                        cost = clash;
                        for ( part = 0; part < 3; part++ ) {
                            unsigned int light = ((unsigned int)vga_light[colors[0]][part] * (unsigned int)shares[0]
                                                  + (unsigned int)vga_light[colors[1]][part] * (unsigned int)shares[1]
                                                  + (unsigned int)vga_light[colors[2]][part] * (unsigned int)shares[2]
                                                  + MIX_SHARES / 2) / MIX_SHARES;

                            cost += part_apart( as_part[light], want[part] );
                        }
                        if ( cost < least ) {
                            least = cost;
                            for ( part = 0; part < 3; part++ ) {
                                best_colors[part] = colors[part];
                                best_shares[part] = shares[part];
                            }
                        }
                    }
                }
            }
        }
    }
    /* the darkest first: the pattern's pixels are given out in an order
       that spreads each color's evenly */
    for ( first = 0; first < 2; first++ ) {
        for ( second = first + 1; second < 3; second++ ) {
            if ( vga_bright[best_colors[second]] < vga_bright[best_colors[first]] ) {
                color = best_colors[first];
                best_colors[first] = best_colors[second];
                best_colors[second] = color;
                color = best_shares[first];
                best_shares[first] = best_shares[second];
                best_shares[second] = color;
            }
        }
    }
    fill = 0;
    for ( index = 0; index < 3; index++ ) {
        for ( part = 0; part < best_shares[index] && fill < MIX_SHARES; part++ ) {
            mix->tile[fill++] = (uint8_t)best_colors[index];
        }
    }
    while ( fill < MIX_SHARES ) {
        mix->tile[fill++] = (uint8_t)best_colors[2];
    }
    mix->solid = (uint8_t)(mix->tile[0] == mix->tile[MIX_SHARES - 1]);
}

/* the mix for a color: one of the MIX_KEPT last asked for, or found now */
static const MIX *mix_of( uint32_t rgb )
{
    unsigned int index;
    MIX         *mix;

    if ( !mix_ready ) {
        mix_tables();
    }
    for ( index = 0; index < MIX_KEPT; index++ ) {
        if ( mixes[index].used && mixes[index].rgb == rgb ) {
            return &mixes[index];
        }
    }
    mix = &mixes[mix_turn];
    mix_turn = (mix_turn + 1) % MIX_KEPT;
    mix_find( rgb, mix );
    return mix;
}

/* The one of the sixteen for text and thin lines.  The nearest to a
   dull color is a grey; the color is first made as strong as it can be
   at the brightness it has - each part moved away from the brightness,
   as far as one of them reaches 0 or 255 - and the nearest to that
   taken.  A grey stays a grey, and a color keeps how light it is. */
static int ink_of( uint32_t rgb )
{
    int part[3], index, bright, low, high, times = INK_MOST * 16;

    if ( !mix_ready ) {
        mix_tables();
    }
    part[0] = (int)((rgb >> 16) & 0xFF);
    part[1] = (int)((rgb >> 8) & 0xFF);
    part[2] = (int)(rgb & 0xFF);
    low = MIN( part[0], MIN( part[1], part[2] ) );
    high = MAX( part[0], MAX( part[1], part[2] ) );
    if ( high - low >= INK_GREY ) {
        bright = bright_of( part[0], part[1], part[2] );
        /* "times" is in sixteenths: the most that keeps every part in 0 to 255 */
        for ( index = 0; index < 3; index++ ) {
            if ( part[index] < bright ) {
                times = MIN( times, bright * 16 / (bright - part[index]) );
            } else if ( part[index] > bright ) {
                times = MIN( times, (255 - bright) * 16 / (part[index] - bright) );
            }
        }
        if ( times > 16 ) {
            for ( index = 0; index < 3; index++ ) {
                part[index] = bright + (part[index] - bright) * times / 16;
                part[index] = part[index] < 0 ? 0 : part[index] > 255 ? 255 : part[index];
            }
        }
    }
    return vga_nearest( ((uint32_t)part[0] << 16) | ((uint32_t)part[1] << 8) | (uint32_t)part[2], NULL );
}

/* a color as the one pixel number for it: text, and a fill where the
   screen has the colors */
static int pixel_of( PAINT *pt, uint32_t rgb )
{
    rgb &= 0xFFFFFF;
    if ( pt->last_pixel < 0 || rgb != pt->last_rgb ) {
        pt->last_rgb = rgb;
        pt->last_pixel = gfx_colors == 16 ? ink_of( rgb ) : gfx_rgb( rgb );
    }
    return pt->last_pixel;
}

/* a rectangle of the screen in "rgb", inside the clip rectangle */
static void fill_screen( PAINT *pt, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb )
{
    const MIX *mix;
    int32_t    left, top, right, bottom, row, col;

    rgb &= 0xFFFFFF;
    if ( gfx_colors != 16 || w <= MIX_THIN || h <= MIX_THIN ) {
        gfx_rect( (int)x, (int)y, (int)w, (int)h, pixel_of( pt, rgb ) );
        return;
    }
    mix = mix_of( rgb );
    if ( mix->solid ) {
        gfx_rect( (int)x, (int)y, (int)w, (int)h, mix->tile[0] );
        return;
    }
    left = MAX( x, MAX( (int32_t)pt->x0, 0 ) );
    top = MAX( y, MAX( (int32_t)pt->y0, 0 ) );
    right = MIN( x + w - 1, MIN( (int32_t)pt->x1, (int32_t)gfx_width - 1 ) );
    bottom = MIN( y + h - 1, MIN( (int32_t)pt->y1, (int32_t)gfx_height - 1 ) );
    if ( left > right || top > bottom ) {
        return;
    }
    for ( row = top; row <= bottom; row++ ) {
        uint8_t       *to = gfx_row( (int)row );
        const uint8_t *order = mix_order[(row - pt->dy) & 3];

        if ( to == NULL ) {
            continue;
        }
        for ( col = left; col <= right; col++ ) {
            to[col] = mix->tile[order[(col - pt->dx) & 3]];
        }
    }
    gfx_dirty( (int)left, (int)top, (int)right, (int)bottom );
}

static void fill( PAINT *pt, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb )
{
    if ( w > 0 && h > 0 ) {
        fill_screen( pt, x + pt->dx, y + pt->dy, w, h, rgb );
    }
}

/* the clip rectangle made smaller: 0 if nothing is left of it.  "keep"
   is what to give clip_back afterwards, either way. */
static int clip_in( PAINT *pt, int32_t x, int32_t y, int32_t w, int32_t h, PAINT *keep )
{
    int32_t left = x + pt->dx, top = y + pt->dy;

    *keep = *pt;
    pt->x0 = (int)MAX( (int32_t)pt->x0, left );
    pt->y0 = (int)MAX( (int32_t)pt->y0, top );
    pt->x1 = (int)MIN( (int32_t)pt->x1, left + w - 1 );
    pt->y1 = (int)MIN( (int32_t)pt->y1, top + h - 1 );
    if ( pt->x0 > pt->x1 || pt->y0 > pt->y1 ) {
        return 0;
    }
    gfx_clip( pt->x0, pt->y0, pt->x1, pt->y1 );
    return 1;
}

static void clip_back( PAINT *pt, const PAINT *keep )
{
    pt->x0 = keep->x0;
    pt->y0 = keep->y0;
    pt->x1 = keep->x1;
    pt->y1 = keep->y1;
    gfx_clip( pt->x0, pt->y0, pt->x1, pt->y1 );
}

/* ------------------------------------------------------------------ */
/* backgrounds and borders                                             */
/* ------------------------------------------------------------------ */
static uint32_t shade( uint32_t rgb, int lighter )
{
    uint32_t red = (rgb >> 16) & 0xFF, green = (rgb >> 8) & 0xFF, blue = rgb & 0xFF;

    if ( lighter ) {
        red += (255 - red) * 2 / 3;
        green += (255 - green) * 2 / 3;
        blue += (255 - blue) * 2 / 3;
    } else {
        red /= 2;
        green /= 2;
        blue /= 2;
    }
    return (red << 16) | (green << 8) | blue;
}

/* one side of a border: the rectangle it fills, drawn as its style says */
static void border_side( PAINT *pt, int side, int style, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb )
{
    int     flat = side == SIDE_TOP || side == SIDE_BOTTOM, near_side = side == SIDE_TOP || side == SIDE_LEFT;
    int32_t thick = flat ? h : w, length = flat ? w : h, step, at, third, shown;

    switch ( style ) {
    case KW_dotted: case KW_dashed:
        step = style == KW_dotted ? thick : thick * 3;
        if ( step < 1 ) {
            return;
        }
        /* from the last mark before the part that shows to the end of
           that part: a side may be far longer than the screen */
        at = (flat ? (int32_t)pt->x0 - pt->dx - x : (int32_t)pt->y0 - pt->dy - y) / (step * 2) * (step * 2);
        shown = (flat ? (int32_t)pt->x1 - pt->dx - x : (int32_t)pt->y1 - pt->dy - y) + 1;
        length = MIN( length, shown );
        for ( at = MAX( at, 0 ); at < length; at += step * 2 ) {
            if ( flat ) {
                fill( pt, x + at, y, MIN( step, length - at ), h, rgb );
            } else {
                fill( pt, x, y + at, w, MIN( step, length - at ), rgb );
            }
        }
        return;
    case KW_double:
        if ( thick >= 3 ) {
            third = (thick + 1) / 3;
            if ( flat ) {
                fill( pt, x, y, w, third, rgb );
                fill( pt, x, y + h - third, w, third, rgb );
            } else {
                fill( pt, x, y, third, h, rgb );
                fill( pt, x + w - third, y, third, h, rgb );
            }
            return;
        }
        break;
    case KW_inset:
        rgb = shade( rgb, !near_side );
        break;
    case KW_outset:
        rgb = shade( rgb, near_side );
        break;
    case KW_groove: case KW_ridge:
        if ( thick >= 2 ) {
            uint32_t outer = shade( rgb, (style == KW_ridge) == near_side );
            uint32_t inner = shade( rgb, (style == KW_ridge) != near_side );

            if ( flat ) {
                fill( pt, x, side == SIDE_TOP ? y : y + h / 2, w, h / 2, side == SIDE_TOP ? outer : inner );
                fill( pt, x, side == SIDE_TOP ? y + h / 2 : y, w, h - h / 2, side == SIDE_TOP ? inner : outer );
            } else {
                fill( pt, side == SIDE_LEFT ? x : x + w / 2, y, w / 2, h, side == SIDE_LEFT ? outer : inner );
                fill( pt, side == SIDE_LEFT ? x + w / 2 : x, y, w - w / 2, h, side == SIDE_LEFT ? inner : outer );
            }
            return;
        }
        break;
    }
    fill( pt, x, y, w, h, rgb );
}

/* A box's background and border in the rectangle x, y, w, h of the
   page; "sides" is which borders to draw (1 << SIDE_*).  -> the color
   that is under what is drawn next. */
static uint32_t paint_back( PAINT *pt, const BOX *box, int32_t x, int32_t y, int32_t w, int32_t h,
                            unsigned int sides, uint32_t under )
{
    const STYLE *style = box->style;
    uint32_t     back = style->background_color;
    int32_t      top = (sides & (1U << SIDE_TOP)) ? box->bor[SIDE_TOP] : 0;
    int32_t      bottom = (sides & (1U << SIDE_BOTTOM)) ? box->bor[SIDE_BOTTOM] : 0;
    int32_t      left = (sides & (1U << SIDE_LEFT)) ? box->bor[SIDE_LEFT] : 0;
    int32_t      right = (sides & (1U << SIDE_RIGHT)) ? box->bor[SIDE_RIGHT] : 0;

    if ( (back >> 24) == 0 ) {
        back = style->background_gradient;
    }
    if ( (back >> 24) != 0 ) {
        under = over( under, back );
        if ( style != pt->lay->canvas_back ) {  /* the page's own is there already */
            fill( pt, x, y, w, h, under );
        }
    }
    if ( style->background_image != NULL && pt->lay->owner != NULL && style != pt->lay->canvas_back ) {
        /* cut to the box, and set out from the corner of its padding */
        int32_t left_edge = MAX( (int32_t)pt->x0, x + pt->dx ), top_edge = MAX( (int32_t)pt->y0, y + pt->dy );
        int32_t right_edge = MIN( (int32_t)pt->x1, x + pt->dx + w - 1 );
        int32_t bottom_edge = MIN( (int32_t)pt->y1, y + pt->dy + h - 1 );

        if ( left_edge <= right_edge && top_edge <= bottom_edge ) {
            backdrop_draw( pt->lay->owner, style, (int)(x + left + pt->dx), (int)(y + top + pt->dy),
                           (int)(w - left - right), (int)(h - top - bottom),
                           (int)left_edge, (int)top_edge, (int)right_edge, (int)bottom_edge );
        }
    }
    if ( top > 0 && (style->border_color[SIDE_TOP] >> 24) != 0 ) {
        border_side( pt, SIDE_TOP, style->border_style[SIDE_TOP], x, y, w, top,
                     over( under, style->border_color[SIDE_TOP] ) );
    }
    if ( bottom > 0 && (style->border_color[SIDE_BOTTOM] >> 24) != 0 ) {
        border_side( pt, SIDE_BOTTOM, style->border_style[SIDE_BOTTOM], x, y + h - bottom, w, bottom,
                     over( under, style->border_color[SIDE_BOTTOM] ) );
    }
    if ( left > 0 && (style->border_color[SIDE_LEFT] >> 24) != 0 ) {
        border_side( pt, SIDE_LEFT, style->border_style[SIDE_LEFT], x, y + top, left, h - top - bottom,
                     over( under, style->border_color[SIDE_LEFT] ) );
    }
    if ( right > 0 && (style->border_color[SIDE_RIGHT] >> 24) != 0 ) {
        border_side( pt, SIDE_RIGHT, style->border_style[SIDE_RIGHT], x + w - right, y + top, right,
                     h - top - bottom, over( under, style->border_color[SIDE_RIGHT] ) );
    }
    return under;
}

/* ------------------------------------------------------------------ */
/* small shapes                                                        */
/* ------------------------------------------------------------------ */

#define DISC_MOST       2048

/* a disc "size" pixels across with its top left at x, y: row by row,
   each as wide as a circle is there */
static void disc( PAINT *pt, int32_t x, int32_t y, int32_t size, uint32_t rgb )
{
    int32_t row, across, inset, first, last;

    /* only the rows that show, of a disc no bigger than a screen */
    size = MIN( size, DISC_MOST );
    first = MAX( (int32_t)pt->y0 - pt->dy - y, 0 );
    last = MIN( (int32_t)pt->y1 - pt->dy - y, size - 1 );
    for ( row = first; row <= last; row++ ) {
        /* (2 row + 1 - size)^2 + across^2 <= size^2, in half pixels */
        int32_t from_mid = 2 * row + 1 - size, limit = size * size - from_mid * from_mid;

        for ( across = size; across > 0 && across * across > limit; across-- ) {
        }
        inset = (size - across) / 2;
        fill( pt, x + inset, y + row, size - 2 * inset, 1, rgb );
    }
}

/* a triangle pointing down (or right), "size" wide */
static void triangle( PAINT *pt, int32_t x, int32_t y, int32_t size, int right, uint32_t rgb )
{
    int32_t row, half = (size + 1) / 2;

    for ( row = 0; row < half; row++ ) {
        if ( right ) {
            fill( pt, x + row, y + row, 1, size - 2 * row, rgb );
        } else {
            fill( pt, x + row, y + row, size - 2 * row, 1, rgb );
        }
    }
}

/* ------------------------------------------------------------------ */
/* text                                                                */
/* ------------------------------------------------------------------ */
static void text_out( PAINT *pt, FONT *font, int32_t x, int32_t baseline, const char *text, unsigned int len,
                      const INHERIT *inh, uint32_t rgb )
{
    int          pixel = pixel_of( pt, rgb ), space;
    unsigned int from = 0, at;

    if ( inh == NULL || inh->word_spacing == 0 ) {
        font_draw( font, (int)(x + pt->dx), (int)(baseline + pt->dy), text, len, inh != NULL ? inh->letter_spacing : 0,
                   pixel, -1 );
        return;
    }
    /* spaces are wider than the font makes them: a word at a time */
    space = font_advance( font, ' ' ) + inh->letter_spacing + inh->word_spacing;
    for ( at = 0; at <= len; at++ ) {
        if ( at == len || text[at] == ' ' ) {
            if ( at > from ) {
                font_draw( font, (int)(x + pt->dx), (int)(baseline + pt->dy), text + from, at - from,
                           inh->letter_spacing, pixel, -1 );
                x += font_width( font, text + from, at - from, inh->letter_spacing );
            }
            x += at < len ? space : 0;
            from = at + 1;
        }
    }
}

/* text kept inside a rectangle */
static void text_in( PAINT *pt, FONT *font, int32_t x, int32_t y, int32_t w, int32_t h, int32_t baseline,
                     const char *text, unsigned int len, uint32_t rgb, int centered )
{
    PAINT   keep;
    int32_t left = x;

    if ( len == 0 ) {
        return;
    }
    if ( centered ) {
        left += MAX( (w - font_width( font, text, len, 0 )) / 2, 0 );
    }
    if ( clip_in( pt, x, y, w, h, &keep ) ) {
        text_out( pt, font, left, baseline, text, len, NULL, rgb );
    }
    clip_back( pt, &keep );
}

static void decorate( PAINT *pt, const FRAG *frag, FONT *font, int32_t x, int32_t baseline )
{
    const INHERIT *inh = frag->box->style->inh;
    int            ascent, descent, gap, thick;
    uint32_t       rgb = inh->deco_color & 0xFFFFFF;

    if ( inh->decorations == 0 || frag->w <= 0 ) {
        return;
    }
    font_metrics( font, &ascent, &descent, &gap );
    thick = MAX( font_size( font ) / 14, 1 );
    if ( inh->decorations & DECO_UNDERLINE ) {
        fill( pt, x, baseline + MAX( descent / 4, 1 ), frag->w, thick, rgb );
    }
    if ( inh->decorations & DECO_OVERLINE ) {
        fill( pt, x, baseline - ascent, frag->w, thick, rgb );
    }
    if ( inh->decorations & DECO_THROUGH ) {
        fill( pt, x, baseline - ascent * 3 / 10, frag->w, thick, rgb );
    }
}

/* ------------------------------------------------------------------ */
/* the text in fields and text areas                                   */
/* ------------------------------------------------------------------ */

/* how wide "len" bytes of a field's text are as they are shown: a
   secret field shows a star for each character */
static int32_t field_width( FONT *font, int secret, const char *text, unsigned int len )
{
    if ( secret ) {
        return (int32_t)utf8_count( text, len ) * font_advance( font, '*' );
    }
    return font_width( font, text, len, 0 );
}

/* the bytes of a line of text before the point "along" pixels into it,
   to the nearest character's edge */
static unsigned int line_point( FONT *font, int secret, const char *text, unsigned int len, int32_t along )
{
    const char *pos = text, *end = text + len, *before;
    int32_t     used = 0, wide;
    uint32_t    code;

    while ( pos < end ) {
        before = pos;
        code = utf8_next( &pos, end );
        wide = font_advance( font, secret ? '*' : code );
        if ( along < used + (wide + 1) / 2 ) {
            return (unsigned int)(before - text);
        }
        used += wide;
    }
    return len;
}

/* A text area's line that starts at byte "from" (which is below "len")
   in a box "width" wide -> where the next line starts, and *shown the
   bytes of this one that are drawn.  A word is kept whole where a line
   can hold one; a line end in the text ends the line and is not drawn. */
static unsigned int area_line( FONT *font, const char *text, unsigned int len, unsigned int from, int32_t width,
                               unsigned int *shown )
{
    const char  *pos = text + from, *end = text + len, *before;
    unsigned int space = 0;             /* the byte after the line's last space; 0 for none */
    int32_t      used = 0;
    uint32_t     code;

    while ( pos < end ) {
        before = pos;
        code = utf8_next( &pos, end );
        if ( code == '\n' ) {
            *shown = (unsigned int)(before - text) - from;
            return (unsigned int)(pos - text);
        }
        used += font_advance( font, code );
        if ( used > width && (unsigned int)(before - text) > from ) {
            unsigned int stop = space != 0 ? space : (unsigned int)(before - text);

            *shown = stop - from;
            return stop;
        }
        if ( code == ' ' ) {
            space = (unsigned int)(pos - text);
        }
    }
    *shown = len - from;
    return len;
}

/* Where byte "caret" of a text area's text is: *line, from 0, and
   *along it in pixels.  -> how many lines the text makes (one at
   least: after a line end at the very end, and in no text at all, is
   a line with nothing on it). */
static int area_find( FONT *font, const char *text, unsigned int len, int32_t width, unsigned int caret,
                      int *line, int32_t *along )
{
    unsigned int from = 0, next, shown;
    int          count = 0, found = 0;

    *line = 0;
    *along = 0;
    while ( from < len ) {
        next = area_line( font, text, len, from, width, &shown );
        /* a caret at the place a line was folded is at the start of
           the next one; at the end of the text it is on the last line */
        if ( !found && caret >= from && (caret < next || (next >= len && text[len - 1] != '\n')) ) {
            found = 1;
            *line = count;
            *along = font_width( font, text + from, MIN( caret - from, shown ), 0 );
        }
        count++;
        from = next;
    }
    if ( len == 0 || text[len - 1] == '\n' ) {
        if ( !found ) {
            *line = count;
        }
        count++;
    }
    return count;
}

/* the byte of a text area's text nearest the point "along" pixels from
   the text's left and "down" from its top; lines are "step" apart */
static unsigned int area_point( FONT *font, const char *text, unsigned int len, int32_t width, int32_t step,
                                int32_t along, int32_t down )
{
    unsigned int from = 0, next, shown;
    int32_t      top = 0;

    while ( from < len ) {
        next = area_line( font, text, len, from, width, &shown );
        if ( down < top + step || (next >= len && text[len - 1] != '\n') ) {
            return from + line_point( font, 0, text + from, shown, along );
        }
        top += step;
        from = next;
    }
    return len;
}

/* a field's or a text area's box: where its contents are on the page */
static BOX *control_box( LAYOUT *lay, const NODE *node, FONT **font, int32_t *cx, int32_t *cy, int32_t *cw, int32_t *ch )
{
    BOX    *box = node->box;
    int32_t x, y;

    if ( box == NULL || node->control == NULL ) {
        return NULL;
    }
    box_place( box, &x, &y );
    *cx = x + edge_left( box );
    *cy = y + edge_top( box );
    *cw = box->w - edge_w( box );
    *ch = box->h - edge_h( box );
    *font = box_font( lay, box );
    return *cw > 0 && *ch > 0 ? box : NULL;
}

int control_caret( LAYOUT *lay, NODE *node, int32_t *x, int32_t *y, int32_t *h )
{
    CONTROL    *ctl = (CONTROL *)node->control;
    FONT       *font;
    int32_t     cx, cy, cw, ch, along, whole, top, most, step;
    BOX        *box = control_box( lay, node, &font, &cx, &cy, &cw, &ch );
    int         ascent, descent, gap, line, lines;
    const char *text;
    unsigned int caret;

    if ( box == NULL ) {
        return 0;
    }
    font_metrics( font, &ascent, &descent, &gap );
    text = (const char *)ctl->text.data;
    caret = MIN( ctl->caret, ctl->text.len );
    if ( node->tag == A_textarea ) {
        step = MAX( line_height( box->style, font ), 1 );
        lines = area_find( font, text, ctl->text.len, cw, caret, &line, &along );
        top = (int32_t)line * step;
        most = MAX( (int32_t)lines * step - ch, 0 );
        if ( top < ctl->scroll_y ) {
            ctl->scroll_y = top;
        }
        if ( top + step > ctl->scroll_y + ch ) {
            ctl->scroll_y = top + step - ch;
        }
        ctl->scroll_y = MAX( MIN( ctl->scroll_y, most ), 0 );
        *x = cx + along;
        *y = cy + top - ctl->scroll_y;
        *h = MIN( (int32_t)(ascent + descent), step );
    } else {
        along = field_width( font, form_secret( node ), text, caret );
        whole = field_width( font, form_secret( node ), text, ctl->text.len );
        if ( along - ctl->scroll_x > cw - 1 ) {
            ctl->scroll_x = along - cw + 1;
        }
        if ( along < ctl->scroll_x ) {
            ctl->scroll_x = along;
        }
        if ( whole < cw ) {
            ctl->scroll_x = 0;
        }
        *x = cx + along - ctl->scroll_x;
        *y = cy + (ch - ascent - descent) / 2;
        *h = ascent + descent;
    }
    return 1;
}

unsigned int control_point( LAYOUT *lay, NODE *node, int32_t x, int32_t y )
{
    CONTROL *ctl = (CONTROL *)node->control;
    FONT    *font;
    int32_t  cx, cy, cw, ch;
    BOX     *box = control_box( lay, node, &font, &cx, &cy, &cw, &ch );

    if ( box == NULL ) {
        return ctl != NULL ? ctl->caret : 0;
    }
    if ( node->tag == A_textarea ) {
        return area_point( font, (const char *)ctl->text.data, ctl->text.len, cw,
                           MAX( line_height( box->style, font ), 1 ), x - cx, MAX( y - cy + ctl->scroll_y, 0 ) );
    }
    return line_point( font, form_secret( node ), (const char *)ctl->text.data, ctl->text.len, x - cx + ctl->scroll_x );
}

/* ------------------------------------------------------------------ */
/* pictures and controls                                               */
/* ------------------------------------------------------------------ */
static void paint_object( PAINT *pt, BOX *box, int32_t x, int32_t y, uint32_t under )
{
    const NODE  *node = box->node, *option;
    const STYLE *style = box->style;
    FONT        *font = box_font( (LAYOUT *)pt->lay, box );
    uint32_t     ink = over( under, style->inh->color );
    int32_t      cx = x + edge_left( box ), cy = y + edge_top( box );
    int32_t      cw = box->w - edge_w( box ), ch = box->h - edge_h( box ), baseline;
    const CONTROL *ctl = node->tag == A_img ? NULL : (const CONTROL *)node->control;
    int          ascent, descent, gap, checked;
    unsigned int count;
    const char  *text;
    BUF          label;
    PAINT        keep;

    if ( cw <= 0 || ch <= 0 ) {
        return;
    }
    font_metrics( font, &ascent, &descent, &gap );
    baseline = cy + (ch - ascent - descent) / 2 + ascent;
    switch ( node->tag ) {
    case A_img:
        if ( box->u.obj.image != NULL &&
             picture_draw( pt->lay->owner, box->u.obj.image, (int)(cx + pt->dx), (int)(cy + pt->dy), (int)cw, (int)ch,
                           pt->x0, pt->y0, pt->x1, pt->y1 ) ) {
            break;
        }
        text = node_attr( node, A_alt );
        if ( text != NULL ) {
            text_in( pt, font, cx, cy, cw, ch, cy + ascent, text, str_len( text ), ink, 0 );
        }
        break;
    case A_input:
        checked = form_checked( node );
        switch ( input_kind( node ) ) {
        case 1:
            text = node_attr( node, A_value );
            if ( text == NULL ) {
                text = node_attr( node, A_type ) != NULL && str_ieq( node_attr( node, A_type ), "reset" )
                       ? "Reset" : node_attr( node, A_type ) != NULL &&
                                   str_ieq( node_attr( node, A_type ), "submit" ) ? "Submit" : "";
            }
            text_in( pt, font, cx, cy, cw, ch, baseline, text, str_len( text ), ink, 1 );
            break;
        case 2:
            text = node_attr( node, A_type );
            if ( text != NULL && str_ieq( text, "radio" ) ) {
                disc( pt, cx, cy, MIN( cw, ch ), 0x808080 );
                disc( pt, cx + 1, cy + 1, MIN( cw, ch ) - 2, 0xFFFFFF );
                if ( checked ) {
                    disc( pt, cx + 4, cy + 4, MIN( cw, ch ) - 8, 0x000000 );
                }
            } else {
                fill( pt, cx, cy, cw, ch, 0x808080 );
                fill( pt, cx + 1, cy + 1, cw - 2, ch - 2, 0xFFFFFF );
                if ( checked ) {
                    fill( pt, cx + 3, cy + 3, cw - 6, ch - 6, 0x000000 );
                }
            }
            break;
        case 3:
            text = node_attr( node, A_alt );
            if ( text != NULL ) {
                text_in( pt, font, cx, cy, cw, ch, baseline, text, str_len( text ), ink, 0 );
            }
            break;
        default:
            text = form_text( node, &count );
            if ( text != NULL && count > 0 ) {
                /* moved left by as much as keeps the caret in the box */
                int32_t left = cx - (ctl != NULL ? ctl->scroll_x : 0);

                if ( clip_in( pt, cx, cy, cw, ch, &keep ) ) {
                    if ( form_secret( node ) ) {
                        unsigned int stars = utf8_count( text, count );

                        for ( ; stars > 0; stars-- ) {
                            text_out( pt, font, left, baseline, "*", 1, NULL, ink );
                            left += font_advance( font, '*' );
                        }
                    } else {
                        text_out( pt, font, left, baseline, text, count, NULL, ink );
                    }
                }
                clip_back( pt, &keep );
            } else {
                text = node_attr( node, A_placeholder );
                if ( text != NULL ) {
                    text_in( pt, font, cx, cy, cw, ch, baseline, text, str_len( text ), over( under, 0x80808080UL ), 0 );
                }
            }
            break;
        }
        break;
    case A_select:
        option = form_chosen( node );
        if ( option != NULL ) {
            buf_init( &label );
            form_option_label( option, &label );
            if ( label.len > 0 ) {
                text_in( pt, font, cx, cy, cw - 16, ch, baseline, (const char *)label.data, label.len, ink, 0 );
            }
            buf_free( &label );
        }
        fill( pt, cx + cw - 16, cy, 16, ch, 0xC0C0C0 );
        fill( pt, cx + cw - 16, cy, 1, ch, 0xFFFFFF );
        triangle( pt, cx + cw - 12, cy + ch / 2 - 2, 7, 0, 0x000000 );
        break;
    case A_textarea:
        buf_init( &label );
        text = form_text( node, &count );
        if ( text == NULL ) {
            node_text( node, &label );  /* nothing typed yet: the page's own words */
            text = (const char *)label.data;
            count = label.len;
        }
        if ( count > 0 && !label.failed && clip_in( pt, cx, cy, cw, ch, &keep ) ) {
            unsigned int from = 0, next, shown;
            int32_t      step = MAX( line_height( style, font ), 1 );
            int32_t      line = cy + ascent - (ctl != NULL ? ctl->scroll_y : 0);

            while ( from < count && line - ascent < cy + ch ) {
                next = area_line( font, text, count, from, cw, &shown );
                if ( shown > 0 && line + descent >= cy ) {
                    text_out( pt, font, cx, line, text + from, shown, NULL, ink );
                }
                from = next;
                line += step;
            }
        }
        if ( count > 0 && !label.failed ) {
            clip_back( pt, &keep );
        }
        buf_free( &label );
        break;
    default:
        break;
    }
}

static void paint_marker( PAINT *pt, BOX *box, int32_t x, int32_t y, uint32_t under )
{
    const INHERIT *inh = box->style->inh;
    FONT          *font = box_font( (LAYOUT *)pt->lay, box );
    uint32_t       ink = over( under, inh->color );
    int32_t        size = font_size( font ), dot = MAX( (size + 2) / 3, 3 ), top;

    if ( box->u.text.len > 0 ) {
        text_out( pt, font, x, y + box->baseline, box->u.text.chars, box->u.text.len, NULL, ink );
        return;
    }
    top = y + box->baseline - size / 3 - dot / 2;
    switch ( inh->list_style_type ) {
    case KW_circle:
        disc( pt, x, top, dot, ink );
        disc( pt, x + 1, top + 1, dot - 2, under );
        break;
    case KW_square:
        fill( pt, x, top, dot, dot, ink );
        break;
    case KW_disclosure_open:
        triangle( pt, x, top + 1, dot + 2, 0, ink );
        break;
    case KW_disclosure_closed:
        triangle( pt, x + 1, top - 1, dot + 2, 1, ink );
        break;
    default:
        disc( pt, x, top, dot, ink );
        break;
    }
}

/* ------------------------------------------------------------------ */
/* the walk                                                            */
/* ------------------------------------------------------------------ */

/* the children of a box that are drawn in "phase", those under its
   elements in lines among them */
static void paint_kids( PAINT *pt, BOX *parent, int32_t x, int32_t y, uint32_t under, int phase, int in_lines )
{
    BOX *child;

    for ( child = parent->first; child != NULL; child = child->next ) {
        if ( child->kind == BK_INLINE ) {
            paint_kids( pt, child, x, y, under, phase, in_lines );
        } else if ( phase_of( child, in_lines ) == phase ) {
            paint_box( pt, child, x, y, under );
        }
    }
}

static void paint_lines( PAINT *pt, BOX *box, int32_t x, int32_t y, uint32_t under )
{
    LINE    *line;
    FRAG    *frag;
    BOX     *piece;
    FONT    *font;
    int32_t  baseline, top;
    int      ascent, descent, gap;
    unsigned int sides;

    for ( line = box->lines; line != NULL; line = line->next ) {
        /* tall letters and what is raised can reach out of a line: a
           line's own height is left as slack either way */
        if ( y + line->y + 2 * line->h + pt->dy < pt->y0 || y + line->y - line->h + pt->dy > pt->y1 ) {
            continue;
        }
        baseline = y + line->y + line->baseline;
        for ( frag = line->frags; frag != NULL; frag = frag->next ) {
            piece = frag->box;
            switch ( frag->kind ) {
            case FR_BOX:
                paint_box( pt, piece, x, y, under );
                break;
            case FR_INLINE:
                if ( piece->style->inh->visibility != KW_visible ||
                     ((piece->style->background_color >> 24) == 0 &&
                      (piece->style->background_gradient >> 24) == 0 && edge_w( piece ) + edge_h( piece ) == 0) ) {
                    break;
                }
                font = box_font( (LAYOUT *)pt->lay, piece );
                font_metrics( font, &ascent, &descent, &gap );
                top = baseline - frag->rise - ascent - edge_top( piece );
                sides = (1U << SIDE_TOP) | (1U << SIDE_BOTTOM) |
                        ((frag->flags & FF_FIRST) ? 1U << SIDE_LEFT : 0) |
                        ((frag->flags & FF_LAST) ? 1U << SIDE_RIGHT : 0);
                paint_back( pt, piece, x + frag->x, top, frag->w, ascent + descent + edge_h( piece ), sides, under );
                break;
            default:
                if ( piece->style->inh->visibility != KW_visible || frag->len == 0 ) {
                    break;
                }
                font = box_font( (LAYOUT *)pt->lay, piece );
                text_out( pt, font, x + frag->x, baseline - frag->rise, piece->u.text.chars + frag->start,
                          frag->len, piece->style->inh, over( under, piece->style->inh->color ) );
                decorate( pt, frag, font, x + frag->x, baseline - frag->rise );
                break;
            }
        }
    }
}

static void paint_box( PAINT *pt, BOX *box, int32_t ox, int32_t oy, uint32_t under )
{
    int32_t x = ox + box->x, y = oy + box->y;
    int     shown = box->style->inh->visibility == KW_visible, in_lines;
    PAINT   keep;

    if ( y + box->bottom + pt->dy < pt->y0 || y + box->top + pt->dy > pt->y1 || box->style->opacity == 0 ) {
        return;
    }
    if ( box->kind == BK_MARKER ) {
        if ( shown ) {
            paint_marker( pt, box, x, y, under );
        }
        return;
    }
    if ( shown ) {
        under = paint_back( pt, box, x, y, box->w, box->h, 15, under );
    }
    if ( box->kind == BK_REPLACED ) {
        if ( shown ) {
            paint_object( pt, box, x, y, under );
        }
        return;
    }
    if ( (box->flags & BF_CLIP) &&
         !clip_in( pt, x + box->bor[SIDE_LEFT], y + box->bor[SIDE_TOP],
                   box->w - box->bor[SIDE_LEFT] - box->bor[SIDE_RIGHT],
                   box->h - box->bor[SIDE_TOP] - box->bor[SIDE_BOTTOM], &keep ) ) {
        clip_back( pt, &keep );
        return;
    }
    in_lines = (box->flags & BF_INLINES) != 0;
    paint_kids( pt, box, x, y, under, PH_BELOW, in_lines );
    paint_kids( pt, box, x, y, under, PH_FLOW, in_lines );
    paint_kids( pt, box, x, y, under, PH_FLOAT, in_lines );
    if ( in_lines ) {
        paint_lines( pt, box, x, y, under );
    }
    paint_kids( pt, box, x, y, under, PH_ABOVE, in_lines );
    paint_kids( pt, box, x, y, under, PH_TOP, in_lines );
    if ( box->flags & BF_CLIP ) {
        clip_back( pt, &keep );
    }
}

void paint_document( const LAYOUT *lay, int screen_x, int screen_y, int32_t scroll_x, int32_t scroll_y,
                     int clip_x0, int clip_y0, int clip_x1, int clip_y1 )
{
    PAINT pt;

    if ( clip_x0 > clip_x1 || clip_y0 > clip_y1 ) {
        return;
    }
    pt.lay = lay;
    pt.dx = screen_x - scroll_x;
    pt.dy = screen_y - scroll_y;
    pt.x0 = clip_x0;
    pt.y0 = clip_y0;
    pt.x1 = clip_x1;
    pt.y1 = clip_y1;
    pt.last_rgb = 0;
    pt.last_pixel = -1;
    gfx_clip( clip_x0, clip_y0, clip_x1, clip_y1 );
    fill_screen( &pt, clip_x0, clip_y0, (int32_t)clip_x1 - clip_x0 + 1, (int32_t)clip_y1 - clip_y0 + 1, lay->canvas );
    if ( lay->canvas_back != NULL && lay->canvas_back->background_image != NULL && lay->owner != NULL ) {
        /* the page's picture, set out from the page's corner and as far
           as the page or the window reaches */
        backdrop_draw( lay->owner, lay->canvas_back, (int)pt.dx, (int)pt.dy,
                       (int)MAX( lay->doc_w, (int32_t)lay->view_w ), (int)MAX( lay->doc_h, (int32_t)lay->view_h ),
                       clip_x0, clip_y0, clip_x1, clip_y1 );
    }
    if ( lay->root != NULL ) {
        paint_box( &pt, lay->root, 0, 0, lay->canvas );
    }
    gfx_clip( clip_x0, clip_y0, clip_x1, clip_y1 );
}

/* ------------------------------------------------------------------ */
/* what is at a point                                                  */
/* ------------------------------------------------------------------ */
typedef struct {
    int32_t x, y;
    BOX    *found;
} HIT;

static void hit_box( HIT *ht, BOX *box, int32_t ox, int32_t oy );

static void hit_kids( HIT *ht, BOX *parent, int32_t x, int32_t y, int phase, int in_lines )
{
    BOX *child;

    for ( child = parent->first; child != NULL; child = child->next ) {
        if ( child->kind == BK_INLINE ) {
            hit_kids( ht, child, x, y, phase, in_lines );
        } else if ( phase_of( child, in_lines ) == phase ) {
            hit_box( ht, child, x, y );
        }
    }
}

static void hit_box( HIT *ht, BOX *box, int32_t ox, int32_t oy )
{
    int32_t x = ox + box->x, y = oy + box->y;
    int     inside, in_lines;
    LINE   *line;
    FRAG   *frag;

    if ( ht->y < y + box->top || ht->y >= y + box->bottom || box->style->opacity == 0 ) {
        return;
    }
    inside = ht->x >= x && ht->x < x + box->w && ht->y >= y && ht->y < y + box->h;
    if ( inside && box->style->inh->visibility == KW_visible ) {
        ht->found = box;
    }
    if ( box->kind != BK_BLOCK || ((box->flags & BF_CLIP) && !inside) ) {
        return;
    }
    in_lines = (box->flags & BF_INLINES) != 0;
    hit_kids( ht, box, x, y, PH_BELOW, in_lines );
    hit_kids( ht, box, x, y, PH_FLOW, in_lines );
    hit_kids( ht, box, x, y, PH_FLOAT, in_lines );
    for ( line = box->lines; line != NULL; line = line->next ) {
        if ( ht->y < y + line->y || ht->y >= y + line->y + line->h ) {
            continue;
        }
        for ( frag = line->frags; frag != NULL; frag = frag->next ) {
            if ( frag->kind == FR_BOX ) {
                hit_box( ht, frag->box, x, y );
            } else if ( ht->x >= x + frag->x && ht->x < x + frag->x + frag->w &&
                        frag->box->style->inh->visibility == KW_visible ) {
                ht->found = frag->box;
            }
        }
    }
    hit_kids( ht, box, x, y, PH_ABOVE, in_lines );
    hit_kids( ht, box, x, y, PH_TOP, in_lines );
}

BOX *layout_hit( const LAYOUT *lay, int32_t x, int32_t y )
{
    HIT ht;

    ht.x = x;
    ht.y = y;
    ht.found = NULL;
    if ( lay->root != NULL ) {
        hit_box( &ht, lay->root, 0, 0 );
    }
    return ht.found;
}
