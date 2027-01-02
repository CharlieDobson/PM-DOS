/*
 * IMAGE.H - pictures: PNG, GIF, JPEG and BMP files turned into pixels
 * the screen can show.
 *
 * A PICTURE IS KEPT AS THE SCREEN'S OWN PIXELS.  The screen has 256
 * colors or 16 (DISP.H's palette), so a picture is decoded straight
 * into palette numbers, a byte a pixel, dithered - a photograph of
 * two megabytes of color is half a megabyte here, and showing it is a
 * copy.  It is also decoded AT THE SIZE IT IS SHOWN AT: the rows are
 * averaged down (or repeated) as they come out of the decoder, so a
 * big photograph on a small page costs what the page shows.  When the
 * size or the screen's colors change, the picture is decoded again
 * from its file, which the cache has.
 *
 * A picture with clear parts keeps, beside its pixels, how solid each
 * one is (0 to 255), and is mixed with what is under it when drawn.
 *
 * WHAT IS DECODED.  PNG: every kind, interlaced too.  GIF: the first
 * picture of the file (one that moves stands still).  JPEG: baseline,
 * extended and progressive, grey, color and CMYK (JPEG.C).  BMP:
 * uncompressed, 1 to 32 bits a pixel.
 */
#ifndef IMAGE_H
#define IMAGE_H

#include "cbase.h"

#define IMAGE_MAX_SIDE  8192            /* a picture wider or taller is refused */

enum { IK_NONE, IK_PNG, IK_GIF, IK_JPEG, IK_BMP };

typedef struct {
    int      width, height;     /* the pixels held */
    int      colors;            /* the screen they were made for: 16 or 256 */
    uint8_t *pixels;            /* palette numbers, width * height, the top row first */
    uint8_t *alpha;             /* NULL when every pixel is solid; else how solid each is */
} PIXMAP;

/* What kind of picture the bytes are, and its size.  IK_NONE when they
   are none this knows, or when too little of the file is there yet to
   say how big the picture is: a file still arriving is asked again
   when more has come. */
int   image_info( const uint8_t *data, unsigned int len, int *width, int *height );

/* The picture at "want_w" by "want_h" pixels (0 and 0: the size it has)
   for a screen of "colors" colors.  NULL when it cannot be had, and
   *refused says why: 1 when the file is one this cannot decode and
   never will, 0 when memory was short.  A file that is cut off gives
   the rows it has, the rest clear. */
PIXMAP *image_decode( const uint8_t *data, unsigned int len, int want_w, int want_h, int colors, int *refused );
void  pixmap_free( PIXMAP *map );               /* NULL is allowed */
unsigned int pixmap_bytes( const PIXMAP *map ); /* the memory it holds */

/* The picture with its top left at x, y on the screen, cut to the
   rectangle x0, y0 to x1, y1 (both corners included). */
void  pixmap_draw( const PIXMAP *map, int x, int y, int x0, int y0, int x1, int y1 );

/* the color a palette number stands for, 0x00RRGGBB */
uint32_t palette_rgb( int pixel );

#endif
