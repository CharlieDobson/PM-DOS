/*
 * GFX.C - what DEFRAG's cells are on a graphics screen: 640x480 on a
 * VGA (mode 12h, thirty lines of the 8x16 font), 640x350 on an EGA
 * (mode 10h, twenty-five lines of the 8x14).  The modes, the fonts, the
 * picture, the pointer and the picture as a .BMP are CMD\LIB\GFX.C's
 * (GFX.H), shared with DOSSHELL and SCANDISK; this paints a cell.
 *
 * THE SCREEN IS STILL CELLS.  SCR.C keeps eighty columns of them and
 * hands over each one that changed; gfx_cell() paints it into the
 * picture, and gfx_flush() sends the scan lines that changed to the
 * screen.  So every screen DEFRAG has is the same screen in both modes,
 * and what a graphics mode adds is in the bits of a cell a text screen
 * never sees (UI.H):
 *
 *   a block      a block of the map: a tile with a gap round it, so
 *                that the map is a grid and not a smear - white for
 *                space in use, yellow once it has been optimized, a
 *                faint pattern for space that is free
 *   the bar      the progress bar, moving a pixel at a time
 *   a button     the round kind, drawn round
 *   a line       along an edge of a cell: a box has one all the way
 *                round, where a text screen spends a row and two
 *                columns of characters on its frame
 *   pictures     a drive in the list of drives, the small box in the
 *                corner of a title
 *
 * MS-DOS's DEFRAG gets its look by loading shapes of its own into the
 * text screen's font.  This does the same drawing with pixels, which a
 * native program can reach and a font it cannot.
 */
#include "ui.h"

static GFXCELL blk;             /* the cell being painted */

/* a round button, sixteen pixels across: its ring, and the dot of the
   one that is chosen */
static const char *const radio_shape[12] = {
    "....#####.......",
    "..##.....##.....",
    ".#.........#....",
    ".#...ooo...#....",
    "#...ooooo...#...",
    "#...ooooo...#...",
    "#...ooooo...#...",
    "#...ooooo...#...",
    ".#...ooo...#....",
    ".#.........#....",
    "..##.....##.....",
    "....#####......."
};

/* the box in the corner of a title */
static const char *const close_shape[10] = {
    "kkkkkkkkkkkkkkkk",
    "kkkkkkkkkkkkkkkk",
    "kkkkkkkkkkkkkkkk",
    "kkkkkkkkkkkkkkkk",
    "kkWWWWWWWWWWWWkk",
    "kkWWWWWWWWWWWWkk",
    "kkkkkkkkkkkkkkkk",
    "kkkkkkkkkkkkkkkk",
    "kkkkkkkkkkkkkkkk",
    "kkkkkkkkkkkkkkkk"
};

/* a drive, twenty-four pixels across: a hard disk and a diskette drive */
static const char *const drive_shape[2][10] = {
    {
        "........................",
        "..####################..",
        "..#..................#..",
        "..#..................#..",
        "..#...............##.#..",
        "..#...............##.#..",
        "..#..................#..",
        "..####################..",
        "........................",
        "........................"
    },
    {
        "........................",
        "..####################..",
        "..#..................#..",
        "..#...############...#..",
        "..#..................#..",
        "..#.......####.......#..",
        "..#.......####.......#..",
        "..####################..",
        "........................",
        "........................"
    }
};

/* ------------------------------------------------------------------ */
/* into the mode                                                       */
/* ------------------------------------------------------------------ */

/* a VGA's mode 12h with thirty lines of the 8x16 font, or an EGA's mode
   10h with twenty-five of the 8x14 */
int gfx_enter( void )
{
    switch ( gfx_probe() ) {
    case GA_VGA:
        return gfx_open( GA_VGA, 16, 30 );
    case GA_EGA:
        return gfx_open( GA_EGA, 14, 25 );
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* a cell into the picture                                             */
/* ------------------------------------------------------------------ */

/*
 * A block of the map: a tile seven pixels wide with a line of the
 * screen's color above and below it and a column of it to the right,
 * so that neighbors do not run together.  Space in use is a solid
 * tile with a dot in its middle, as MS-DOS DEFRAG's is; free space is
 * every other pixel of the same tile.
 */
static void paint_block( int kind, int fg, int bg )
{
    int line, px, mid = gfx_cell_h / 2, on;

    for ( line = 0; line < gfx_cell_h; line++ ) {
        for ( px = 0; px < 8; px++ ) {
            on = px < 7 && line >= 1 && line < gfx_cell_h - 1;
            if ( on && kind == BK_UNUSED ) {
                on = ((px + line) & 1) == 0;
            } else if ( on && px >= 3 && px <= 4 && (line == mid - 1 || line == mid) ) {
                on = 0;                         /* the dot */
            }
            blk[line][px] = (uint8_t)(on ? fg : bg);
        }
    }
}

/* one cell of a picture that is "wide" pixels across and "high" lines:
   '#' the cell's own color, 'o' the same when "dot" is set, 'k' black,
   'W' white, anything else what is behind */
static void paint_shape( const char *const shape[], int high, int left, int dot, int fg, int bg )
{
    int line, px, row, first = (gfx_cell_h - high) / 2;
    char ch;

    for ( line = 0; line < gfx_cell_h; line++ ) {
        row = line - first;
        for ( px = 0; px < 8; px++ ) {
            ch = row < 0 || row >= high ? '.' : shape[row][left + px];
            blk[line][px] = (uint8_t)(ch == '#' || (ch == 'o' && dot) ? fg : ch == 'k' ? 0
                                      : ch == 'W' ? 15 : bg);
        }
    }
}

/* a line along an edge of the cell, in its own color */
static void paint_edges( CELL cell, int fg )
{
    int line, px;

    for ( px = 0; px < 8; px++ ) {
        if ( cell & CF_TOP ) {
            blk[0][px] = (uint8_t)fg;
        }
        if ( cell & CF_BOTTOM ) {
            blk[gfx_cell_h - 1][px] = (uint8_t)fg;
        }
    }
    for ( line = 0; line < gfx_cell_h; line++ ) {
        if ( cell & CF_LEFT ) {
            blk[line][0] = (uint8_t)fg;
        }
        if ( cell & CF_RIGHT ) {
            blk[line][7] = (uint8_t)fg;
        }
    }
}

void gfx_cell( int row, int col, CELL cell )
{
    int ch = (int)(cell & 0xFF), fg = (int)((cell >> 8) & 0x0F), bg = (int)((cell >> 12) & 0x0F);
    int kind = (int)((cell & CF_PIC_MASK) >> CF_PIC_SHIFT);

    if ( gfx_pic == NULL || row < 0 || row >= gfx_rows || col < 0 || col >= GFX_W / 8 ) {
        return;
    }
    switch ( kind ) {
    case PIC_BAR:
        gfx_paint_bar( blk, ch, fg, bg, (cell & CF_LEFT) != 0, (cell & CF_RIGHT) != 0 );
        break;
    case PIC_BLOCK:
        paint_block( ch, fg, bg );
        break;
    case PIC_RADIO:
        paint_shape( radio_shape, 12, (ch & 1) * 8, ch & 2, fg, bg );
        break;
    case PIC_CLOSE:
        paint_shape( close_shape, 10, (ch & 1) * 8, 0, fg, bg );
        break;
    case PIC_DRIVE:
        paint_shape( drive_shape[(ch >> 2) & 1], 10, (ch & 3) * 8, 0, fg, bg );
        break;
    default:
        gfx_paint_char( blk, ch, fg, bg, (cell & CF_UNDER) != 0 );
        break;
    }
    if ( kind != PIC_BAR && (cell & (CF_TOP | CF_BOTTOM | CF_LEFT | CF_RIGHT)) ) {
        paint_edges( cell, fg );
    }
    gfx_put_cell( row, col, blk );
}
