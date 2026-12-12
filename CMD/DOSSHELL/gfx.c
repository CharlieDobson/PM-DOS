/*
 * GFX.C - what DOSSHELL's cells are on a graphics screen: EGA 640x350
 * and VGA 640x480 in 16 colors, VBE 640x480 in 256.  The modes, the
 * fonts, the picture, the pointer and the cursor, and the picture as a
 * .BMP are CMD\LIB\GFX.C's (GFX.H), shared with DEFRAG and SCANDISK;
 * this paints a cell, and gives a VBE mode the shades that title bars
 * fade through (CF_GRAD).
 *
 * A cell is a character of the mode's font, a line of a box-drawing
 * character drawn one pixel thick, or a slice of an icon (ICONS.C),
 * with a line along any of its edges that the cell asks for.
 */
#include "shell.h"

#define RAMP_FIRST      16      /* the first DAC entry of the shades */
#define RAMP_STEPS      30
#define RAMP_COLORS     8       /* backgrounds 0 to 7 have a ramp each */

int gfx_adapter = VK_TEXT;

/* ------------------------------------------------------------------ */
/* colors                                                              */
/* ------------------------------------------------------------------ */

/* A ramp for each of the eight plain colors: darker than the color
   at the left of the screen, lighter at the right.  The first sixteen
   entries are the VGA's colors, which gfx_open put there. */
static void build_ramps( void )
{
    int color, step, part, dark, light, base;

    for ( color = 0; color < RAMP_COLORS; color++ ) {
        for ( step = 0; step < RAMP_STEPS; step++ ) {
            for ( part = 0; part < 3; part++ ) {
                base = gfx_dac[color][part];
                dark = base * 5 / 8;
                light = base + (63 - base) * 3 / 8;
                gfx_dac[RAMP_FIRST + color * RAMP_STEPS + step][part] =
                    (uint8_t)(dark + (light - dark) * step / (RAMP_STEPS - 1));
            }
        }
    }
}

/* A new scheme, or a new mode: the strip below the last line of text,
   which no cell covers, takes the color of the screen behind the
   lists.  The DAC is set when the mode is. */
void gfx_scheme( int scheme )
{
    int top = gfx_rows * gfx_cell_h;

    (void)scheme;
    if ( gfx_pic == NULL || top >= gfx_height ) {
        return;
    }
    mem_set( gfx_pic + (unsigned int)top * GFX_W, pal.desk >> 4,
             (unsigned int)(gfx_height - top) * GFX_W );
    gfx_mark( 0, top, GFX_W - 1, gfx_height - 1 );
}

/* ------------------------------------------------------------------ */
/* into a mode                                                         */
/* ------------------------------------------------------------------ */

/* a DMODE's kind is a GFX.H GA_* (SHELL.H) */
int gfx_enter( const DMODE *mode )
{
    if ( !gfx_open( mode->kind, mode->font, mode->rows ) ) {
        return 0;
    }
    build_ramps();
    gfx_dac_send();
    return 1;
}

/* ------------------------------------------------------------------ */
/* a cell into the picture                                             */
/* ------------------------------------------------------------------ */

static int icon_color( int ch, int fg, int bg )
{
    switch ( ch ) {
    case '#': return fg;
    case 'k': return 0;
    case 'b': return 1;
    case 'g': return 2;
    case 'c': return 3;
    case 'r': return 4;
    case 'm': return 5;
    case 'n': return 6;
    case 'w': return 7;
    case 'd': return 8;
    case 'B': return 9;
    case 'G': return 10;
    case 'C': return 11;
    case 'R': return 12;
    case 'M': return 13;
    case 'y': return 14;
    case 'W': return 15;
    }
    return bg;
}

/* which of an icon's sixteen lines a cell's line shows */
static int icon_line( int line )
{
    if ( gfx_cell_h == 16 ) {
        return line;
    }
    if ( gfx_cell_h == 14 ) {
        return line + 1;
    }
    return line * 2 + 1;
}

void gfx_cell( int row, int col, CELL cell )
{
    int x = col * 8, y = row * gfx_cell_h, line, px, bits, arms, mid = gfx_cell_h / 2;
    int ch = (int)(cell & 0xFF), fg = (int)((cell >> 8) & 0x0F), bg = (int)((cell >> 12) & 0x0F);
    int icon = (int)((cell >> 16) & 0xFF), slice = (int)((cell >> 24) & 3);
    int under = gfx_cell_h == 8 ? 7 : gfx_cell_h - 2, grad = 0;
    const char *src;
    uint8_t *dst, back[8];

    if ( gfx_pic == NULL || row < 0 || row >= gfx_rows || col < 0 || col >= GFX_W / 8 ) {
        return;
    }
    if ( (cell & CF_GRAD) && gfx_colors == 256 && bg < RAMP_COLORS ) {
        grad = 1;
    }
    for ( px = 0; px < 8; px++ ) {
        back[px] = grad ? (uint8_t)(RAMP_FIRST + bg * RAMP_STEPS + (x + px) * RAMP_STEPS / GFX_W)
                   : (uint8_t)bg;
    }
    arms = icon ? 0 : gfx_box_arms( ch );
    for ( line = 0; line < gfx_cell_h; line++ ) {
        dst = gfx_pic + (unsigned int)(y + line) * GFX_W + x;
        if ( icon && icon < IC_COUNT ) {
            src = icons[icon].rows[icon_line( line )] + slice * 8;
            for ( px = 0; px < 8; px++ ) {
                dst[px] = src[px] == '.' ? back[px] : (uint8_t)icon_color( src[px], fg, bg );
            }
        } else if ( arms ) {
            for ( px = 0; px < 8; px++ ) {
                dst[px] = back[px];
            }
            if ( (line <= mid && (arms & 1)) || (line >= mid && (arms & 2)) ) {
                dst[3] = (uint8_t)fg;
            }
            if ( line == mid ) {
                for ( px = 0; px < 8; px++ ) {
                    if ( (px <= 3 && (arms & 4)) || (px >= 3 && (arms & 8)) ) {
                        dst[px] = (uint8_t)fg;
                    }
                }
            }
        } else {
            bits = gfx_font[ch * gfx_cell_h + line];
            if ( (cell & CF_UNDER) && line == under ) {
                bits = 0xFF;
            }
            for ( px = 0; px < 8; px++ ) {
                dst[px] = (bits & (0x80 >> px)) ? (uint8_t)fg : back[px];
            }
        }
        /* an 8-line cell has no line to spare above its character */
        if ( ((cell & CF_TOP) && line == 0 && gfx_cell_h > 8)
             || ((cell & CF_BOTTOM) && line == gfx_cell_h - 1) ) {
            for ( px = 0; px < 8; px++ ) {
                dst[px] = (uint8_t)fg;
            }
        }
        if ( cell & CF_LEFT ) {
            dst[0] = (uint8_t)fg;
        }
        if ( cell & CF_RIGHT ) {
            dst[7] = (uint8_t)fg;
        }
    }
    gfx_mark( x, y, x + 7, y + gfx_cell_h - 1 );
}
