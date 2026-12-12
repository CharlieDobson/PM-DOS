/*
 * GFX.C - what ScanDisk's cells are on a graphics screen: 640x480 on a
 * VGA (mode 12h, thirty lines of the 8x16 font), 640x350 on an EGA
 * (mode 10h, twenty-five lines of the 8x14).  The modes, the fonts, the
 * picture, the pointer and the picture as a .BMP are CMD\LIB\GFX.C's
 * (GFX.H), shared with DOSSHELL and DEFRAG; this paints a cell.
 *
 * THE SCREEN IS STILL CELLS.  SCR.C keeps eighty columns of them and
 * hands over each one that changed; gfx_cell() paints it into the
 * picture, and gfx_flush() sends the scan lines that changed to the
 * screen.  So every screen ScanDisk has is the same screen in both
 * modes, and what a graphics mode adds is in the bits of a cell a text
 * screen never sees (UI.H):
 *
 *   a button     a raised face with its label on it, four scan lines
 *                taller than the text at the top and at the bottom - the
 *                cells above and below the label carry those
 *   a panel      a box's edge, in light and shade
 *   the bar      the progress bar, moving a pixel at a time
 *   the map      two blocks of the surface map in one cell, so the map
 *                has twice the rows a text screen has room for
 *   pictures     the tick against a finished check, and the sign in a
 *                box that asks or warns
 */
#include "ui.h"

/* a button: the scan lines it takes of the rows above and below, and
   the colors of its face and its edges */
#define CAP             4
#define BORDER          3
#define FACE            7
#define LIGHT           15
#define SHADE           8
#define OUTLINE         0

/* a picture's pixel that is not one */
#define CLEAR           0xFF
#define AS_TEXT         0xFE    /* the cell's own foreground color */

#define ICON_W          32
#define ICON_H          28      /* two rows of an EGA's 14-line cells */
#define SMALL_H         14

static GFXCELL  blk;            /* the cell being painted */
static uint8_t  icons[PIC_COUNT][ICON_W * ICON_H];
static int      map_todo = 3, map_read = 14, map_bad = 12;

static const char *const tick_shape[SMALL_H] = {
    "................",
    "..............##",
    ".............###",
    "............###.",
    "...........###..",
    "..........###...",
    ".##......###....",
    ".###....###.....",
    "..###..###......",
    "...######.......",
    "....####........",
    ".....##.........",
    "................",
    "................"
};

static const char *const now_shape[SMALL_H] = {
    "................",
    "................",
    "........##......",
    "........###.....",
    "........####....",
    "..###########...",
    "..############..",
    "..############..",
    "..###########...",
    "........####....",
    "........###.....",
    "........##......",
    "................",
    "................"
};

/* ------------------------------------------------------------------ */
/* the pictures                                                        */
/* ------------------------------------------------------------------ */

static void small_icon( uint8_t *px, const char *const shape[] )
{
    int line, col;

    for ( line = 0; line < SMALL_H; line++ ) {
        for ( col = 0; col < 16; col++ ) {
            px[line * ICON_W + col] = shape[line][col] == '#' ? AS_TEXT : CLEAR;
        }
    }
}

/* A sign 32 pixels by 28: a disc, or a triangle for a warning, with an
   outline and one character of the font on it, drawn twice a pixel
   apart to make it bold. */
static void sign_icon( uint8_t *px, int triangle, int color, int ch, int ink )
{
    int line, col, dx, dy, dist, half, bits, top, row;

    mem_set( px, CLEAR, ICON_W * ICON_H );
    for ( line = 0; line < ICON_H; line++ ) {
        for ( col = 0; col < ICON_W; col++ ) {
            if ( triangle ) {
                /* the point at the top, 16 pixels each way at the foot */
                half = (line - 1) * 15 / (ICON_H - 3);
                if ( line < 1 || line > ICON_H - 2 || col < 15 - half - 1 || col > 16 + half + 1 ) {
                    continue;
                }
                px[line * ICON_W + col] = (uint8_t)(line == ICON_H - 2 || line == 1 || col <= 15 - half
                                                    || col >= 16 + half ? OUTLINE : color);
            } else {
                dx = 2 * col - (ICON_W - 1);
                dy = 2 * line - (ICON_H - 1);
                dist = dx * dx + dy * dy;
                if ( dist <= 27 * 27 ) {
                    px[line * ICON_W + col] = (uint8_t)(dist > 24 * 24 ? OUTLINE : color);
                }
            }
        }
    }
    top = triangle ? ICON_H - gfx_cell_h - 3 : (ICON_H - gfx_cell_h) / 2;
    for ( line = 0; line < gfx_cell_h; line++ ) {
        row = top + line;
        if ( row < 0 || row >= ICON_H ) {
            continue;
        }
        bits = gfx_font[ch * gfx_cell_h + line];
        for ( col = 0; col < 9; col++ ) {
            if ( (col < 8 && (bits & (0x80 >> col))) || (col > 0 && (bits & (0x80 >> (col - 1)))) ) {
                px[row * ICON_W + 12 + col] = (uint8_t)ink;
            }
        }
    }
}

static void icons_build( void )
{
    mem_set( icons, CLEAR, sizeof( icons ) );
    small_icon( icons[PIC_TICK], tick_shape );
    small_icon( icons[PIC_NOW], now_shape );
    sign_icon( icons[PIC_ASK], 0, 2, '?', LIGHT );
    sign_icon( icons[PIC_WARN], 1, 14, '!', OUTLINE );
    sign_icon( icons[PIC_INFO], 0, 1, 'i', LIGHT );
}

void gfx_map_colors( int todo, int read, int bad )
{
    map_todo = todo;
    map_read = read;
    map_bad = bad;
}

/* ------------------------------------------------------------------ */
/* into the mode                                                       */
/* ------------------------------------------------------------------ */

/* a VGA's mode 12h with thirty lines of the 8x16 font, or an EGA's mode
   10h with twenty-five of the 8x14; the pictures are drawn with the
   font of the mode */
int gfx_enter( void )
{
    switch ( gfx_probe() ) {
    case GA_VGA:
        if ( !gfx_open( GA_VGA, 16, 30 ) ) {
            return 0;
        }
        break;
    case GA_EGA:
        if ( !gfx_open( GA_EGA, 14, 25 ) ) {
            return 0;
        }
        break;
    default:
        return 0;
    }
    icons_build();
    return 1;
}

/* ------------------------------------------------------------------ */
/* a cell into the picture                                             */
/* ------------------------------------------------------------------ */

/* One block of the map: seven pixels across with a pixel between it
   and the next.  Hollow for clusters nobody uses, half filled where
   some are in use, filled where all are; a cross through one with a
   bad cluster; white while the scan is reading it. */
static void map_block( int top, int height, int state, int now )
{
    int color = now ? LIGHT : (state & MB_BAD) ? map_bad : (state & MB_READ) ? map_read : map_todo;
    int row, col, on, slope;

    for ( row = 0; row < height; row++ ) {
        slope = height > 1 ? row * 6 / (height - 1) : 0;
        for ( col = 0; col < 7; col++ ) {
            on = col == 0 || col == 6 || row == 0 || row == height - 1;
            if ( now || (state & MB_ALL) ) {
                on = 1;
            } else if ( state & MB_BAD ) {
                on = !(col == slope || 6 - col == slope);
            } else if ( state & MB_SOME ) {
                on = on || col <= slope;
            }
            blk[top + row][col] = (uint8_t)(on ? color : 0);
        }
    }
}

static void paint_map( int data, int flags )
{
    int half = gfx_cell_h / 2;

    mem_set( blk, 0, sizeof( blk ) );
    if ( flags & MC_UPPER ) {
        map_block( 0, half - 1, data & 0x0F, flags & MC_UPPER_NOW );
    }
    if ( flags & MC_LOWER ) {
        map_block( half, half - 1, (data >> 4) & 0x0F, flags & MC_LOWER_NOW );
    }
}

/* a slice of a picture: "data" is which, counted along and then down */
static void paint_icon( int kind, int data, int fg, int bg )
{
    int big = kind >= PIC_ASK;
    int left = (data & 3) * 8, height = big ? ICON_H : SMALL_H;
    int first = big ? ((data >> 2) & 1) * gfx_cell_h - (2 * gfx_cell_h - ICON_H) / 2
                : -(gfx_cell_h - SMALL_H) / 2;
    int line, px, row;
    uint8_t dot;

    for ( line = 0; line < gfx_cell_h; line++ ) {
        row = first + line;
        for ( px = 0; px < 8; px++ ) {
            dot = row < 0 || row >= height ? CLEAR : icons[kind][row * ICON_W + left + px];
            blk[line][px] = (uint8_t)(dot == CLEAR ? bg : dot == AS_TEXT ? fg : dot);
        }
    }
}

/* the edges of a panel: one line in the cell's color, or - raised - a
   black line with a light one inside it at the top and the left and a
   dark one at the bottom and the right */
static void paint_edges( CELL cell, int fg )
{
    int raised = (cell & CF_RAISED) != 0, line, px, edge = raised ? OUTLINE : fg;

    if ( raised ) {
        for ( px = 0; px < 8; px++ ) {
            if ( cell & CF_TOP ) {
                blk[1][px] = LIGHT;
            }
        }
        for ( line = 0; line < gfx_cell_h; line++ ) {
            if ( cell & CF_LEFT ) {
                blk[line][1] = LIGHT;
            }
        }
        for ( px = 0; px < 8; px++ ) {
            if ( cell & CF_BOTTOM ) {
                blk[gfx_cell_h - 2][px] = SHADE;
            }
        }
        for ( line = 0; line < gfx_cell_h; line++ ) {
            if ( (cell & CF_RIGHT) && !((cell & CF_TOP) && line < 1) ) {
                blk[line][6] = SHADE;
            }
        }
    }
    for ( px = 0; px < 8; px++ ) {
        if ( cell & CF_TOP ) {
            blk[0][px] = (uint8_t)edge;
        }
        if ( cell & CF_BOTTOM ) {
            blk[gfx_cell_h - 1][px] = (uint8_t)edge;
        }
    }
    for ( line = 0; line < gfx_cell_h; line++ ) {
        if ( cell & CF_LEFT ) {
            blk[line][0] = (uint8_t)edge;
        }
        if ( cell & CF_RIGHT ) {
            blk[line][7] = (uint8_t)edge;
        }
    }
}

/* The part of a button this cell has.  A button is CAP scan lines of
   the row above, its row of text and CAP of the row below; round it a
   black line - two for the button Enter presses - then a light edge at
   the top and the left and a dark one at the bottom and the right, the
   other way about while the button is held down.  The corners are left
   to what is behind, which rounds them. */
static void paint_button( CELL cell, int part )
{
    int focus = (cell & CF_FOCUS) != 0, down = (cell & CF_DOWN) != 0;
    int total = gfx_cell_h + 2 * CAP, black = focus ? 2 : 1;
    int line, px, from_top, from_bottom, from_left, from_right, near_tl, near_br, ring, color;

    for ( line = 0; line < gfx_cell_h; line++ ) {
        from_top = part == BP_ABOVE ? line - (gfx_cell_h - CAP) : part == BP_LABEL ? CAP + line
                   : CAP + gfx_cell_h + line;
        if ( from_top < 0 || from_top >= total ) {
            continue;
        }
        from_bottom = total - 1 - from_top;
        for ( px = 0; px < 8; px++ ) {
            from_left = (cell & CF_LEFT) ? px : 99;
            from_right = (cell & CF_RIGHT) ? 7 - px : 99;
            near_tl = from_left < from_top ? from_left : from_top;
            near_br = from_right < from_bottom ? from_right : from_bottom;
            ring = near_tl < near_br ? near_tl : near_br;
            if ( (from_left == 0 || from_right == 0) && (from_top == 0 || from_bottom == 0) ) {
                continue;
            }
            if ( ring < black ) {
                color = OUTLINE;
            } else if ( ring < BORDER ) {
                if ( near_tl <= near_br ) {
                    color = down ? SHADE : LIGHT;
                } else {
                    color = down ? FACE : SHADE;
                }
            } else if ( part == BP_LABEL ) {
                continue;                       /* the label is there already */
            } else {
                color = FACE;
            }
            blk[line][px] = (uint8_t)color;
        }
    }
}

void gfx_cell( int row, int col, CELL cell )
{
    int ch = (int)(cell & 0xFF), fg = (int)((cell >> 8) & 0x0F), bg = (int)((cell >> 12) & 0x0F);
    int kind = (int)((cell & CF_PIC_MASK) >> CF_PIC_SHIFT);
    int part = (int)((cell & CF_PART_MASK) >> CF_PART_SHIFT);

    if ( gfx_pic == NULL || row < 0 || row >= gfx_rows || col < 0 || col >= GFX_W / 8 ) {
        return;
    }
    switch ( kind ) {
    case PIC_NONE:
        gfx_paint_char( blk, ch, fg, bg, (cell & CF_UNDER) != 0 );
        break;
    case PIC_BAR:
        gfx_paint_bar( blk, ch, fg, bg, (cell & CF_LEFT) != 0, (cell & CF_RIGHT) != 0 );
        break;
    case PIC_MAP:
        paint_map( ch, (int)((cell >> 8) & 0xFF) );
        break;
    default:
        if ( kind < PIC_COUNT ) {
            paint_icon( kind, ch, fg, bg );
        } else {
            gfx_paint_char( blk, ' ', fg, bg, 0 );
        }
        break;
    }
    /* in a button's cell "left" and "right" are the button's ends, and
       the panel's own top or bottom edge still runs through the cell */
    if ( part != BP_NONE ) {
        if ( cell & (CF_TOP | CF_BOTTOM) ) {
            paint_edges( cell & ~(CF_LEFT | CF_RIGHT), fg );
        }
        paint_button( cell, part );
    } else if ( kind != PIC_BAR && (cell & (CF_TOP | CF_BOTTOM | CF_LEFT | CF_RIGHT)) ) {
        paint_edges( cell, fg );
    }
    gfx_put_cell( row, col, blk );
}
