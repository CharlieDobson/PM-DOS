/*
 * GFX.H - a graphics screen 640 pixels across under SCR.C's cells
 * (CMD\LIB\GFX.C): DOSSHELL, DEFRAG and SCANDISK.  The modes, the
 * fonts, the picture, the pointer and the cursor, and the picture as a
 * .BMP file are shared; what a cell becomes in pixels is each
 * program's own gfx_cell() (SCR.H), which paints into gfx_pic and says
 * so with gfx_mark().
 *
 * The program's DOSINT.ASM gives vid_put and port_out (and port_in,
 * for GFXBLINK.C).
 */
#ifndef GFX_H
#define GFX_H

#include "types.h"

#define GFX_W           640     /* pixels across, in every mode */
#define GFX_MAX_H       480     /* scan lines, at most */

/* the hardware, and the kind of mode gfx_open sets: EGA 640x350 and
   VGA 640x480 in 16 colors (BIOS modes 10h and 12h), VBE 640x480 in
   256 (gfx_vbe) */
enum { GA_NONE, GA_EGA, GA_VGA, GA_VBE };

extern uint8_t       *gfx_pic;      /* GFX_W bytes a scan line, a byte a pixel */
extern const uint8_t *gfx_font;     /* the mode's font: gfx_cell_h bytes a character */
extern int            gfx_rows;     /* lines of text */
extern int            gfx_colors;   /* 16, or 256 in a VBE mode */
extern int            gfx_vbe;      /* gfx_probe_vbe's mode, or 0 */
/* the colors of a VBE mode and of a picture's palette: blue, green,
   red and a zero, six bits each.  gfx_open sets the first sixteen to
   the VGA's and the rest to black; a program with more puts them in
   after, and gfx_dac_send() gives them to a VBE mode. */
extern uint8_t        gfx_dac[256][4];
/* gfx_cell_h and gfx_height, gfx_cell, gfx_flush, gfx_pointer and
   gfx_snapshot are in SCR.H */

int   gfx_probe( void );                /* GA_NONE, GA_EGA or GA_VGA; asked once */
int   gfx_probe_vbe( void );            /* a VGA's 640x480 VBE mode in 256 colors,
                                           with a linear frame buffer or drawn
                                           through the BIOS's window: gfx_vbe */
/* GA_EGA, GA_VGA or GA_VBE, "font_h" lines a character (8, 14 or 16),
   "rows" lines of text: 1 = the mode is on, the picture black; 0 for
   rows that do not fit the mode, and for VBE with no gfx_vbe */
int   gfx_open( int kind, int font_h, int rows );
void  gfx_leave( void );
void  gfx_dac_send( void );
void  gfx_mark( int x0, int y0, int x1, int y1 );  /* pixels of the picture changed */
void  gfx_caret( int row, int col, int kind, int color );  /* CUR_*, laid over */

/* What a painter may use: a cell's pixels as it makes them, the arms of
   the box-drawing characters (1 up, 2 down, 4 left, 8 right), a
   character of the font, a piece of a progress bar, and the cell into
   the picture. */
typedef uint8_t GFXCELL[16][8];

int   gfx_box_arms( int ch );
void  gfx_paint_char( GFXCELL blk, int ch, int fg, int bg, int under );
/* "done" (the low four bits of "data") of eight columns in "fg" and
   the rest in "bg", between two lines, with the color in the high four
   bits above and below them; "left" and "right": an edge there */
void  gfx_paint_bar( GFXCELL blk, int data, int fg, int bg, int left, int right );
void  gfx_put_cell( int row, int col, GFXCELL blk );

/* GFXBLINK.C - a VGA text screen with sixteen backgrounds: the top bit
   of a cell's colors made "bright" and not "blink", 1 = it is; and put
   back as it was */
int   gfx_blink_off( void );
void  gfx_blink_back( void );

/* the program's DOSINT.ASM */
void     __cdecl vid_put( uint32_t selector, uint32_t offset, const void *src, uint32_t len );
void     __cdecl port_out( unsigned port, unsigned value );
unsigned __cdecl port_in( unsigned port );

#endif
