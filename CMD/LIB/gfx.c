/*
 * GFX.C - a graphics screen 640 pixels across (GFX.H): DOSSHELL's, as
 * DEFRAG and SCANDISK each had a copy of it cut down to the two planar
 * modes.  What a cell becomes in pixels stays each program's (its own
 * GFX.C's gfx_cell); this is the rest.
 *
 * THREE KINDS OF SCREEN, ONE PICTURE.  A program paints each cell that
 * changed into "gfx_pic", 640 pixels across and a byte a pixel,
 * whatever the hardware is - and gfx_flush() copies the scan lines that
 * changed to the screen in the form the mode wants:
 *
 *   EGA 640x350 and VGA 640x480, 16 colors (BIOS modes 10h and 12h):
 *   four bit planes behind one 64K window.  The changed lines are
 *   turned into planes in memory first, BAND_LINES of them at a time,
 *   and then written a plane at a time, so a band costs four writes to
 *   the sequencer's map mask and not one for every byte - which
 *   matters here, because a port write from ring 3 is a fault the
 *   kernel has to answer.
 *
 *   VBE 640x480, 256 colors (mode 101h, or whichever the BIOS lists
 *   for that): a linear frame buffer, a byte a pixel as the picture
 *   is, copied a line at a time.  A mode that has none - a VBE 1.2
 *   BIOS's, on a card the kernel found no memory of - is drawn in by
 *   the kernel through the BIOS's window, many lines' changed runs to
 *   a call (sys_video_add).  The first sixteen colors are the VGA's;
 *   the rest are the program's (gfx_dac).
 *
 * THE KERNEL SETS THE MODE (21h/F1h AL=1Fh) and answers with a
 * selector for the frame buffer, which is all a native program is
 * given of video memory; VID_PUT in the program's DOSINT.ASM writes
 * through it.
 *
 * THE FONTS ARE THE VIDEO BIOS'S, read out of the ROM with 21h/F1h
 * AL=20h, since no native program can ask the BIOS where they are:
 * INT 10h/1130h answers in ES:BP and the kernel's list of BIOS calls a
 * program may make carries no pointers back.  But a mode set leaves the
 * font of that mode in interrupt vector 43h and the height of its
 * characters at 0040:0085 - the BIOS's own graphics-mode text needs
 * them there - so mode 12h is how the 8x16 font is found and mode 10h
 * the 8x14.  The 8x8 font's first half is at F000:FA6E in every BIOS
 * since the PC's, and vector 1Fh has its second half.  A font is read
 * once; a mode that uses another mode's font (34 lines on a VGA is the
 * 8x14 font in mode 12h) costs one extra mode set, the first time.
 *
 * WITH A CODE PAGE ON THE SCREEN the vector is DISPLAY.SYS's, pointing
 * at that page's characters after each mode set, so the fonts read are
 * the page's - the 8x8 from mode 6, since the ROM's table at F000:FA6E
 * is the BIOS's own.  They are read again when the page has changed
 * since (font_fresh).
 *
 * NOT EVERY VGA BIOS HAS AN 8x14 FONT.  Cirrus Logic's ROMs for the
 * GD5436, GD5446 and GD5480 hold the 8x8 and the 8x16 and nothing
 * between: in mode 10h the BIOS says 14 lines at 0040:0085 and points
 * vector 43h at the 8x16 table.  Read as 14 lines a character, that
 * table is every character sliced across two - a screen of dashes and
 * fragments.  So a table is checked before it is believed (FONT_SANE:
 * a space with nothing in it), and a VGA without the 8x14 font gets
 * one made from the 8x16 by dropping the top and the bottom line of
 * every character.
 *
 * THE POINTER AND THE CURSOR ARE NOT IN THE PICTURE.  They are laid
 * over each scan line as it is copied out, so moving the pointer is
 * two small rectangles copied again and nothing redrawn.  The kernel's
 * mouse driver could draw a pointer in modes 10h and 12h but not in a
 * VBE mode, so the pointer is drawn here in all three and the driver's
 * is left hidden.
 */
#include "rt.h"
#include "d32core.h"
#include "d32con.h"             /* CUR_* */
#include "d32file.h"
#include "d32vid.h"
#define SCR_GFX
#include "scr.h"
#include "gfx.h"

#define LINE_BYTES      (GFX_W / 8)
#define BAND_LINES      32      /* the lines "planes" holds */
#define OUTLINE         0       /* the color of a progress bar's lines */

#define BDA_POINTS      0x485   /* a character's height, a word */
#define ROM_FONT8       0xFFA6EUL
#define VEC( n )        ((uint32_t)(n) * 4)

#define SEQ_INDEX       0x3C4
#define SEQ_DATA        0x3C5
#define SEQ_MAPMASK     2

uint8_t       *gfx_pic;
const uint8_t *gfx_font;
int            gfx_rows = 30;
int            gfx_cell_h = 16;
int            gfx_height = GFX_MAX_H;
int            gfx_colors = 16;
int            gfx_vbe;
uint8_t        gfx_dac[256][4];

static int      adapter = -1;       /* GA_*, once asked */
static uint32_t vid_sel, vid_bytes, vid_pitch;
static uint32_t mode_now = 0xFFFF;  /* the mode sys_video_set last set */
static int      planar = 1;
static int      windowed;           /* gfx_vbe is drawn through the BIOS's window */
static VIDLIST  runs;               /* ...and its runs, waiting to go */

static uint8_t *planes;             /* up to BAND_LINES changed lines as four planes */
static uint8_t  font8[8 * 256], font14[14 * 256], font16[16 * 256];
static int      have8, have14, have16;
static int      tried14, tried16;   /* the BIOS has been asked for that one */
static int      font_page = -2;     /* the code page they are, sys_screen_cp: -1
                                       for none, -2 before the first */

/* a scan line's changed pixels, first and last: first > last for none */
static uint16_t dirty_lo[GFX_MAX_H], dirty_hi[GFX_MAX_H];

static int      ptr_x, ptr_y, ptr_on;
static int      car_row, car_col, car_kind = CUR_HIDE, car_color;
static uint32_t c2p_tab[16];

static const uint8_t vga16[16][3] = {   /* red, green, blue: six bits each */
    {  0,  0,  0 }, {  0,  0, 42 }, {  0, 42,  0 }, {  0, 42, 42 },
    { 42,  0,  0 }, { 42,  0, 42 }, { 42, 21,  0 }, { 42, 42, 42 },
    { 21, 21, 21 }, { 21, 21, 63 }, { 21, 63, 21 }, { 21, 63, 63 },
    { 63, 21, 21 }, { 63, 21, 63 }, { 63, 63, 21 }, { 63, 63, 63 }
};

/* the pointer: k its black edge, W its white inside */
static const char *const pointer_shape[16] = {
    "k...............",
    "kk..............",
    "kWk.............",
    "kWWk............",
    "kWWWk...........",
    "kWWWWk..........",
    "kWWWWWk.........",
    "kWWWWWWk........",
    "kWWWWWWWk.......",
    "kWWWWWWWWk......",
    "kWWWWWkkkkk.....",
    "kWWkWWk.........",
    "kWk.kWWk........",
    "kk..kWWk........",
    "k....kWWk.......",
    ".....kkkk......."
};

/* ------------------------------------------------------------------ */
/* what the machine has                                                */
/* ------------------------------------------------------------------ */

int gfx_probe( void )
{
    BREGS regs;
    uint8_t probe;
    int code;

    if ( adapter >= 0 ) {
        return adapter;
    }
    adapter = GA_NONE;
    if ( !sys_peek( 0x449, &probe, 1 ) ) {
        return adapter;                 /* no way to read a font: text only */
    }
    /* 1Ah: a VGA BIOS answers with the display in BL; an EGA's does not
       know the call, and 12h/BL=10h is how one of those is found */
    mem_set( &regs, 0, sizeof( regs ) );
    regs.eax = 0x1A00;
    if ( !sys_bios( 0x10, &regs ) ) {
        adapter = GA_VGA;               /* nobody to ask: what a 386 has */
    } else if ( (regs.eax & 0xFF) == 0x1A ) {
        code = (int)(regs.ebx & 0xFF);
        if ( code == 7 || code == 8 ) {
            adapter = GA_VGA;
        } else if ( code == 4 || code == 5 ) {
            adapter = GA_EGA;
        }
    } else {
        mem_set( &regs, 0, sizeof( regs ) );
        regs.eax = 0x1200;
        regs.ebx = 0x10;
        if ( sys_bios( 0x10, &regs ) && (regs.ebx & 0xFF) != 0x10 ) {
            adapter = GA_EGA;
        }
    }
    return adapter;
}

/* 640x480, a byte a pixel: 2 through a linear frame buffer ("lfb_ok":
   the BIOS, or the kernel for it, is VBE 2.0), 1 through the BIOS's
   window with the kernel copying, 0 for a mode that is neither */
static int vbe_mode_fits( int mode, int lfb_ok )
{
    static uint8_t info[256];

    if ( !sys_vbe_mode( mode, info ) ) {
        return 0;
    }
    if ( (*(uint16_t *)info & 0x11) != 0x11     /* there, graphics */
         || *(uint16_t *)(info + 0x12) != 640 || *(uint16_t *)(info + 0x14) != 480
         || info[0x19] != 8 || info[0x1B] != 4 ) {
        return 0;
    }
    if ( lfb_ok && (*(uint16_t *)info & 0x80) && *(uint32_t *)(info + 0x28) != 0 ) {
        return 2;
    }
    return (*(uint32_t *)(info + VMODE_KERNEL) & VMODE_WINDOWED) ? 1 : 0;
}

int gfx_probe_vbe( void )
{
    static uint16_t modes[112];
    int count, index, version, lfb_ok, kind, best;

    gfx_vbe = 0;
    windowed = 0;
    if ( gfx_probe() != GA_VGA ) {
        return 0;
    }
    version = sys_vbe_version( modes, 112, &count );
    if ( version == 0 ) {
        return 0;
    }
    /* mode 101h first, and it is the one when it has a frame buffer;
       without one, the first on the list that has - and failing that,
       the first the window reaches */
    lfb_ok = version >= 0x0200;
    best = vbe_mode_fits( 0x101, lfb_ok );
    if ( best ) {
        gfx_vbe = 0x101;
    }
    for ( index = 0; index < count && best < 2; index++ ) {
        if ( modes[index] < 0x100 || modes[index] == 0x101 ) {
            continue;
        }
        kind = vbe_mode_fits( modes[index], lfb_ok );
        if ( kind > best ) {
            best = kind;
            gfx_vbe = modes[index];
        }
    }
    windowed = best == 1;
    return gfx_vbe;
}

/* ------------------------------------------------------------------ */
/* the fonts                                                           */
/* ------------------------------------------------------------------ */

static int set_mode( uint32_t mode )
{
    if ( mode == mode_now ) {
        return 1;
    }
    if ( sys_video_set( mode, &vid_sel, &vid_bytes, &vid_pitch ) != 0 ) {
        mode_now = 0xFFFF;
        return 0;
    }
    mode_now = mode;
    return 1;
}

static int read_far( uint32_t farptr, uint8_t *dst, unsigned int len )
{
    uint32_t addr = ((farptr >> 16) << 4) + (farptr & 0xFFFF);

    if ( farptr == 0 || addr + len > 0x100000UL ) {
        return 0;
    }
    return sys_peek( addr, dst, len );
}

/* every line of one character, ORed together */
static int glyph_bits( const uint8_t *data, int height, int ch )
{
    int line, bits = 0;

    for ( line = 0; line < height; line++ ) {
        bits |= data[ch * height + line];
    }
    return bits;
}

/* A table of characters that many lines high has an empty space,
   something in its capital A and something in its second half.  A
   table of another height fails the first of those: its space is read
   from the middle of some other character. */
static int font_sane( const uint8_t *data, int height )
{
    return glyph_bits( data, height, ' ' ) == 0 && glyph_bits( data, height, 'A' ) != 0
           && glyph_bits( data, height, 0xDB ) != 0;
}

/* the table vector 43h points at, if that is a font of this height */
static int font_at_vector( int height, uint8_t *dst )
{
    uint32_t vec;

    return sys_peek( VEC( 0x43 ), &vec, 4 ) && read_far( vec, dst, 256u * height )
           && font_sane( dst, height );
}

/* the font the BIOS left in vector 43h for the mode that is set */
static int font_of_mode( int height, uint8_t *dst )
{
    uint16_t points;

    if ( !sys_peek( BDA_POINTS, &points, 2 ) || points != height ) {
        return 0;
    }
    return font_at_vector( height, dst );
}

/* a font of another height: 16 and 14 lose or gain the top and the
   bottom line, 8 is every other line */
static void font_stretch( const uint8_t *src, int src_h, uint8_t *dst, int dst_h )
{
    int ch, line, from;

    for ( ch = 0; ch < 256; ch++ ) {
        for ( line = 0; line < dst_h; line++ ) {
            from = line * src_h / dst_h;
            if ( src_h == 16 && dst_h == 14 ) {
                from = line + 1;                /* the top and bottom lines go */
            } else if ( src_h == 14 && dst_h == 16 ) {
                from = line - 1;
            }
            dst[ch * dst_h + line] = from < 0 || from >= src_h ? 0 : src[ch * src_h + from];
        }
    }
}

/* The BIOS's 8x14 font, by way of mode 10h, asked for once.  A VGA
   BIOS that has none leaves its 8x16 font in the vector there, and
   that is taken while the mode is set. */
static void rom14( void )
{
    if ( have14 || tried14 ) {
        return;
    }
    tried14 = 1;
    if ( !set_mode( 0x10 ) ) {
        return;
    }
    if ( font_of_mode( 14, font14 ) ) {
        have14 = 1;
    } else if ( !have16 && font_at_vector( 16, font16 ) ) {
        have16 = 1;
    }
}

/* the BIOS's 8x16 font, by way of mode 12h, asked for once */
static void rom16( void )
{
    if ( have16 || tried16 ) {
        return;
    }
    tried16 = 1;
    if ( set_mode( 0x12 ) && font_of_mode( 16, font16 ) ) {
        have16 = 1;
    }
}

/* The fonts read so far are of the code page that was on the screen
   then; when DISPLAY.SYS shows another now (CHCP or MODE in a program
   run from this one), they are read again. */
static void font_fresh( void )
{
    int page = sys_screen_cp();

    if ( page != font_page ) {
        have8 = have14 = have16 = 0;
        tried14 = tried16 = 0;
        font_page = page;
    }
}

/* 1 = that font is in memory, the BIOS's own or one made from the
   BIOS's nearest.  May leave another mode set. */
static int font_load( int height )
{
    uint32_t vec;

    switch ( height ) {
    case 14:
        if ( !have14 ) {
            rom14();
            if ( !have14 && adapter == GA_VGA ) {
                rom16();
                if ( have16 ) {
                    font_stretch( font16, 16, font14, 14 );
                    have14 = 1;
                }
            }
        }
        return have14;
    case 16:
        if ( !have16 ) {
            rom16();
            if ( !have16 ) {
                rom14();
                if ( !have16 && have14 ) {
                    font_stretch( font14, 14, font16, 16 );
                    have16 = 1;
                }
            }
        }
        return have16;
    }
    if ( have8 ) {
        return 1;
    }
    /* A CODE PAGE ON THE SCREEN (DISPLAY.SYS) is in vector 43h after a
       mode set, all 256 characters of it in mode 6; the ROM's table and
       vector 1Fh are the BIOS's own characters */
    if ( font_page >= 0 && set_mode( 0x06 ) && font_of_mode( 8, font8 ) ) {
        have8 = 1;
        return 1;
    }
    sys_peek( ROM_FONT8, font8, 8 * 128 );
    if ( sys_peek( VEC( 0x1F ), &vec, 4 ) ) {
        read_far( vec, font8 + 8 * 128, 8 * 128 );
    }
    if ( font_sane( font8, 8 ) ) {
        have8 = 1;
    } else if ( set_mode( 0x06 ) && font_of_mode( 8, font8 ) ) {
        have8 = 1;      /* a BIOS without the PC's table: mode 6 uses the 8x8 font */
    } else if ( font_load( adapter == GA_VGA ? 16 : 14 ) ) {
        if ( adapter == GA_VGA ) {
            font_stretch( font16, 16, font8, 8 );
        } else {
            font_stretch( font14, 14, font8, 8 );
        }
        have8 = 1;
    }
    return have8;
}

/* ------------------------------------------------------------------ */
/* into and out of a mode                                              */
/* ------------------------------------------------------------------ */

void gfx_mark( int x0, int y0, int x1, int y1 )
{
    int line;

    if ( x0 < 0 ) {
        x0 = 0;
    }
    if ( y0 < 0 ) {
        y0 = 0;
    }
    if ( x1 > GFX_W - 1 ) {
        x1 = GFX_W - 1;
    }
    if ( y1 > gfx_height - 1 ) {
        y1 = gfx_height - 1;
    }
    if ( x0 > x1 ) {
        return;
    }
    for ( line = y0; line <= y1; line++ ) {
        if ( dirty_lo[line] > dirty_hi[line] ) {
            dirty_lo[line] = (uint16_t)x0;
            dirty_hi[line] = (uint16_t)x1;
        } else {
            if ( x0 < dirty_lo[line] ) {
                dirty_lo[line] = (uint16_t)x0;
            }
            if ( x1 > dirty_hi[line] ) {
                dirty_hi[line] = (uint16_t)x1;
            }
        }
    }
}

static void clean_all( void )
{
    int line;

    for ( line = 0; line < GFX_MAX_H; line++ ) {
        dirty_lo[line] = 1;
        dirty_hi[line] = 0;
    }
}

int gfx_open( int kind, int font_h, int rows )
{
    uint32_t vmode;
    int color, bit;

    /* a mode there is, a font there is (a cell is GFXCELL's 16 lines at
       most), and every row inside the picture */
    if ( (kind != GA_EGA && kind != GA_VGA && (kind != GA_VBE || gfx_vbe == 0))
         || (font_h != 8 && font_h != 14 && font_h != 16)
         || rows < 1 || rows * font_h > (kind == GA_EGA ? 350 : GFX_MAX_H) ) {
        return 0;
    }
    if ( gfx_pic == NULL ) {
        gfx_pic = (uint8_t *)try_alloc( (unsigned int)GFX_W * GFX_MAX_H );
        planes = (uint8_t *)try_alloc( 4u * LINE_BYTES * BAND_LINES );
        if ( gfx_pic == NULL || planes == NULL ) {
            xfree( gfx_pic );
            xfree( planes );
            gfx_pic = planes = NULL;
            return 0;
        }
        for ( color = 0; color < 16; color++ ) {
            for ( bit = 0; bit < 4; bit++ ) {
                if ( color & (1 << bit) ) {
                    c2p_tab[color] |= 0x80UL << (8 * bit);
                }
            }
        }
    }
    vmode = kind == GA_EGA ? 0x10 : kind == GA_VGA ? 0x12
            : windowed ? (uint32_t)gfx_vbe : ((uint32_t)gfx_vbe | VMODE_LFB);
    runs.count = 0;
    font_fresh();
    /* the font first: finding one may set a mode of its own */
    if ( !font_load( font_h ) || !set_mode( vmode ) ) {
        gfx_leave();
        return 0;
    }
    gfx_font = font_h == 8 ? font8 : font_h == 14 ? font14 : font16;
    gfx_cell_h = font_h;
    gfx_rows = rows;
    planar = kind != GA_VBE;
    gfx_height = kind == GA_EGA ? 350 : 480;
    gfx_colors = planar ? 16 : 256;
    if ( !planar && (vid_pitch < GFX_W || vid_bytes < vid_pitch * (uint32_t)(gfx_height - 1) + GFX_W) ) {
        gfx_leave();
        return 0;
    }
    mem_set( gfx_dac, 0, sizeof( gfx_dac ) );
    for ( color = 0; color < 16; color++ ) {
        gfx_dac[color][0] = vga16[color][2];
        gfx_dac[color][1] = vga16[color][1];
        gfx_dac[color][2] = vga16[color][0];
    }
    /* a mode set clears the screen, and so the picture starts the same */
    mem_set( gfx_pic, 0, (unsigned int)GFX_W * GFX_MAX_H );
    clean_all();
    ptr_on = 0;
    car_kind = CUR_HIDE;
    return 1;
}

void gfx_leave( void )
{
    sys_video_restore();
    mode_now = 0xFFFF;
    ptr_on = 0;
}

/* a VBE mode's 256 colors, as gfx_dac has them; a planar mode keeps
   the sixteen the mode set gave it */
void gfx_dac_send( void )
{
    if ( !planar && mode_now != 0xFFFF ) {
        sys_video_palette( 0, 256, &gfx_dac[0][0] );
    }
}

/* ------------------------------------------------------------------ */
/* what a painter may use                                              */
/* ------------------------------------------------------------------ */

/* the lines of the box-drawing characters: which of a cell's four
   arms each one has (1 up, 2 down, 4 left, 8 right).  They are drawn
   one pixel thick, where the font's are two and look like a text
   screen. */
int gfx_box_arms( int ch )
{
    switch ( ch ) {
    case 0xB3: case 0xBA: return 1 | 2;
    case 0xC4: case 0xCD: return 4 | 8;
    case 0xDA: case 0xC9: return 2 | 8;
    case 0xBF: case 0xBB: return 2 | 4;
    case 0xC0: case 0xC8: return 1 | 8;
    case 0xD9: case 0xBC: return 1 | 4;
    case 0xC3: case 0xCC: return 1 | 2 | 8;
    case 0xB4: case 0xB9: return 1 | 2 | 4;
    case 0xC2: case 0xCB: return 2 | 4 | 8;
    case 0xC1: case 0xCA: return 1 | 4 | 8;
    case 0xC5: case 0xCE: return 1 | 2 | 4 | 8;
    }
    return 0;
}

/* four pixels of a character from four bits of its font: FFh in the
   byte of each pixel whose bit is set, the high bit's pixel first */
static const uint32_t nib_mask[16] = {
    0x00000000ul, 0xFF000000ul, 0x00FF0000ul, 0xFFFF0000ul,
    0x0000FF00ul, 0xFF00FF00ul, 0x00FFFF00ul, 0xFFFFFF00ul,
    0x000000FFul, 0xFF0000FFul, 0x00FF00FFul, 0xFFFF00FFul,
    0x0000FFFFul, 0xFF00FFFFul, 0x00FFFFFFul, 0xFFFFFFFFul
};

void gfx_paint_char( GFXCELL blk, int ch, int fg, int bg, int under )
{
    int line, px, bits, arms = gfx_box_arms( ch ), mid = gfx_cell_h / 2;
    uint32_t fgw = (uint8_t)fg * 0x01010101ul, bgw = (uint8_t)bg * 0x01010101ul, mask;
    const uint8_t *glyph = gfx_font + ch * gfx_cell_h;

    for ( line = 0; line < gfx_cell_h; line++ ) {
        if ( arms ) {
            WR32( blk[line], bgw );
            WR32( blk[line] + 4, bgw );
            if ( (line <= mid && (arms & 1)) || (line >= mid && (arms & 2)) ) {
                blk[line][3] = (uint8_t)fg;
            }
            if ( line == mid ) {
                for ( px = 0; px < 8; px++ ) {
                    if ( (px <= 3 && (arms & 4)) || (px >= 3 && (arms & 8)) ) {
                        blk[line][px] = (uint8_t)fg;
                    }
                }
            }
            continue;
        }
        bits = glyph[line];
        if ( under && line == gfx_cell_h - 2 ) {
            bits = 0xFF;
        }
        mask = nib_mask[bits >> 4];
        WR32( blk[line], (fgw & mask) | (bgw & ~mask) );
        mask = nib_mask[bits & 0x0F];
        WR32( blk[line] + 4, (fgw & mask) | (bgw & ~mask) );
    }
}

void gfx_paint_bar( GFXCELL blk, int data, int fg, int bg, int left, int right )
{
    int done = data & 0x0F, outside = (data >> 4) & 0x0F, line, px, color;

    for ( line = 0; line < gfx_cell_h; line++ ) {
        for ( px = 0; px < 8; px++ ) {
            if ( line < 2 || line > gfx_cell_h - 3 ) {
                color = outside;
            } else if ( line == 2 || line == gfx_cell_h - 3 || (left && px == 0)
                        || (right && px == 7) ) {
                color = OUTLINE;
            } else {
                color = px < done ? fg : bg;
            }
            blk[line][px] = (uint8_t)color;
        }
    }
}

void gfx_put_cell( int row, int col, GFXCELL blk )
{
    int left = col * 8, top = row * gfx_cell_h, line;
    uint8_t *dst = gfx_pic + (unsigned int)top * GFX_W + left;

    for ( line = 0; line < gfx_cell_h; line++, dst += GFX_W ) {
        WR32( dst, RD32( blk[line] ) );
        WR32( dst + 4, RD32( blk[line] + 4 ) );
    }
    gfx_mark( left, top, left + 7, top + gfx_cell_h - 1 );
}

/* ------------------------------------------------------------------ */
/* the pointer and the cursor                                          */
/* ------------------------------------------------------------------ */

static void caret_rect( int *x0, int *y0, int *x1, int *y1 )
{
    *x0 = car_col * 8;
    *x1 = *x0 + 7;
    *y1 = car_row * gfx_cell_h + gfx_cell_h - 1;
    *y0 = car_kind == CUR_BLOCK ? car_row * gfx_cell_h : *y1 - 1;
}

void gfx_caret( int row, int col, int kind, int color )
{
    int x0, y0, x1, y1;

    if ( row < 0 || row >= gfx_rows || col < 0 || col >= GFX_W / 8 ) {
        kind = CUR_HIDE;
    }
    if ( row == car_row && col == car_col && kind == car_kind && color == car_color ) {
        return;
    }
    if ( car_kind != CUR_HIDE ) {
        caret_rect( &x0, &y0, &x1, &y1 );
        gfx_mark( x0, y0, x1, y1 );
    }
    car_row = row;
    car_col = col;
    car_kind = kind;
    car_color = color;
    if ( car_kind != CUR_HIDE ) {
        caret_rect( &x0, &y0, &x1, &y1 );
        gfx_mark( x0, y0, x1, y1 );
    }
}

void gfx_pointer( int px, int py, int show )
{
    if ( ptr_on ) {
        if ( show && px == ptr_x && py == ptr_y ) {
            return;
        }
        gfx_mark( ptr_x, ptr_y, ptr_x + 15, ptr_y + 15 );
    }
    ptr_x = px;
    ptr_y = py;
    ptr_on = show;
    if ( ptr_on ) {
        gfx_mark( ptr_x, ptr_y, ptr_x + 15, ptr_y + 15 );
    }
}

/* a scan line as it goes to the screen: the picture's, with the cursor
   and then the pointer laid over the pixels from "lo" to "hi" */
static const uint8_t *compose( int line, int lo, int hi, uint8_t *buf )
{
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0, px, at;
    const char *shape;
    int over = 0;

    if ( car_kind != CUR_HIDE ) {
        caret_rect( &x0, &y0, &x1, &y1 );
        if ( line >= y0 && line <= y1 && x0 <= hi && x1 >= lo ) {
            over |= 1;
        }
    }
    if ( ptr_on && line >= ptr_y && line < ptr_y + 16 && ptr_x <= hi && ptr_x + 15 >= lo ) {
        over |= 2;
    }
    if ( !over ) {
        return gfx_pic + (unsigned int)line * GFX_W;
    }
    mem_cpy( buf + lo, gfx_pic + (unsigned int)line * GFX_W + lo, (unsigned int)(hi - lo + 1) );
    if ( over & 1 ) {
        for ( px = x0; px <= x1; px++ ) {
            if ( px >= lo && px <= hi ) {
                buf[px] = (uint8_t)car_color;
            }
        }
    }
    if ( over & 2 ) {
        shape = pointer_shape[line - ptr_y];
        for ( px = 0; px < 16; px++ ) {
            at = ptr_x + px;
            if ( at >= lo && at <= hi && shape[px] != '.' ) {
                buf[at] = (uint8_t)(shape[px] == 'k' ? 0 : 15);
            }
        }
    }
    return buf;
}

/* ------------------------------------------------------------------ */
/* the picture to the screen                                           */
/* ------------------------------------------------------------------ */

/* Lines "first" to "last", every one of them changed, on a planar
   screen, BAND_LINES at a time: bytes "blo" to "bhi" of each line are
   made into four planes in memory, and then each plane is written with
   the sequencer letting only that plane take the write. */
static void flush_band( int first, int last, int blo, int bhi )
{
    static uint8_t buf[GFX_W];
    const uint8_t *src;
    uint8_t *out;
    uint32_t acc;
    int top, end, line, byte, plane;

    for ( top = first; top <= last; top = end + 1 ) {
        end = last - top < BAND_LINES ? last : top + BAND_LINES - 1;
        for ( line = top; line <= end; line++ ) {
            src = compose( line, blo * 8, bhi * 8 + 7, buf ) + blo * 8;
            out = planes + (unsigned int)(line - top) * LINE_BYTES + blo;
            for ( byte = blo; byte <= bhi; byte++, src += 8, out++ ) {
                acc = c2p_tab[src[0] & 15] | (c2p_tab[src[1] & 15] >> 1)
                      | (c2p_tab[src[2] & 15] >> 2) | (c2p_tab[src[3] & 15] >> 3)
                      | (c2p_tab[src[4] & 15] >> 4) | (c2p_tab[src[5] & 15] >> 5)
                      | (c2p_tab[src[6] & 15] >> 6) | (c2p_tab[src[7] & 15] >> 7);
                out[0] = (uint8_t)acc;
                out[LINE_BYTES * BAND_LINES] = (uint8_t)(acc >> 8);
                out[2 * LINE_BYTES * BAND_LINES] = (uint8_t)(acc >> 16);
                out[3 * LINE_BYTES * BAND_LINES] = (uint8_t)(acc >> 24);
            }
        }
        for ( plane = 0; plane < 4; plane++ ) {
            port_out( SEQ_INDEX, SEQ_MAPMASK );
            port_out( SEQ_DATA, 1u << plane );
            for ( line = top; line <= end; line++ ) {
                vid_put( vid_sel, (uint32_t)line * LINE_BYTES + blo,
                         planes + (unsigned int)plane * LINE_BYTES * BAND_LINES
                         + (unsigned int)(line - top) * LINE_BYTES + blo,
                         (uint32_t)(bhi - blo + 1) );
            }
        }
    }
    port_out( SEQ_INDEX, SEQ_MAPMASK );
    port_out( SEQ_DATA, 0x0F );
}

void gfx_flush( void )
{
    static uint8_t buf[GFX_W];
    const uint8_t *src;
    int line, first, lo, hi;

    if ( gfx_pic == NULL || mode_now == 0xFFFF ) {
        return;
    }
    if ( !planar ) {
        for ( line = 0; line < gfx_height; line++ ) {
            lo = dirty_lo[line];
            hi = dirty_hi[line];
            if ( lo > hi ) {
                continue;
            }
            src = compose( line, lo, hi, buf );
            if ( windowed ) {
                /* a line made in "buf" goes before "buf" is used again */
                sys_video_add( &runs, (uint32_t)line * vid_pitch + lo, src + lo, (uint32_t)(hi - lo + 1), src != buf );
            } else {
                vid_put( vid_sel, (uint32_t)line * vid_pitch + lo, src + lo, (uint32_t)(hi - lo + 1) );
            }
            dirty_lo[line] = 1;
            dirty_hi[line] = 0;
        }
        if ( windowed ) {
            sys_video_send( &runs );
        }
        return;
    }
    line = 0;
    while ( line < gfx_height ) {
        if ( dirty_lo[line] > dirty_hi[line] ) {
            line++;
            continue;
        }
        first = line;
        lo = dirty_lo[line];
        hi = dirty_hi[line];
        while ( line < gfx_height && dirty_lo[line] <= dirty_hi[line] ) {
            if ( dirty_lo[line] < lo ) {
                lo = dirty_lo[line];
            }
            if ( dirty_hi[line] > hi ) {
                hi = dirty_hi[line];
            }
            dirty_lo[line] = 1;
            dirty_hi[line] = 0;
            line++;
        }
        flush_band( first, line - 1, lo / 8, hi / 8 );
    }
}

/* ------------------------------------------------------------------ */
/* test mode: the picture as a file                                    */
/* ------------------------------------------------------------------ */

static void put32( uint8_t *at, uint32_t val )
{
    at[0] = (uint8_t)val;
    at[1] = (uint8_t)(val >> 8);
    at[2] = (uint8_t)(val >> 16);
    at[3] = (uint8_t)(val >> 24);
}

/* a Windows bitmap, a byte a pixel: what is in the picture, with the
   pointer and the cursor, which is what the screen was sent */
int gfx_snapshot( const char *path )
{
    static uint8_t head[54 + 1024], buf[GFX_W];
    uint32_t handle;
    unsigned int done;
    int line, color, rc;

    if ( gfx_pic == NULL || sys_create( path, &handle ) != 0 ) {
        return 0;
    }
    mem_set( head, 0, sizeof( head ) );
    head[0] = 'B';
    head[1] = 'M';
    put32( head + 2, sizeof( head ) + (uint32_t)GFX_W * gfx_height );
    put32( head + 10, sizeof( head ) );
    put32( head + 14, 40 );
    put32( head + 18, GFX_W );
    put32( head + 22, (uint32_t)gfx_height );
    head[26] = 1;
    head[28] = 8;
    put32( head + 34, (uint32_t)GFX_W * gfx_height );
    put32( head + 46, 256 );
    for ( color = 0; color < 256; color++ ) {
        head[54 + color * 4] = (uint8_t)(gfx_dac[color][0] << 2 | gfx_dac[color][0] >> 4);
        head[54 + color * 4 + 1] = (uint8_t)(gfx_dac[color][1] << 2 | gfx_dac[color][1] >> 4);
        head[54 + color * 4 + 2] = (uint8_t)(gfx_dac[color][2] << 2 | gfx_dac[color][2] >> 4);
    }
    rc = sys_write( handle, head, sizeof( head ), &done );
    for ( line = gfx_height - 1; line >= 0 && rc == 0; line-- ) {
        rc = sys_write( handle, compose( line, 0, GFX_W - 1, buf ), GFX_W, &done );
    }
    sys_close( handle );
    return rc == 0;
}
