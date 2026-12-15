/*
 * IMG.H - the pictures in a document: what kind a file is, how big,
 * and its pixels.
 *
 * A document keeps a picture as the file it came as (WDOC.H).  To show
 * it, or to put it in a PDF, it is decoded here into rows of pixels,
 * three bytes each - blue, green, red - the top row first.  What can
 * be decoded: PNG (every kind, interlaced too; a picture that is
 * partly clear is set on white), BMP and the headerless form of it
 * that Windows calls a DIB, and JPEG through the PDF code's decoder
 * (PDFVIEW.H), which does the baseline kind.  GIF, TIFF, WMF and the
 * rest are sized where that is easy, and shown as an empty frame.
 */
#ifndef IMG_H
#define IMG_H

#include "wdoc.h"

/* the kind a picture file is, from its first bytes: IMG_* (WDOC.H),
   IMG_UNKNOWN when it is none this knows */
int   img_kind( const uint8_t *data, uint32_t len );

/* its size in pixels, and how many of them it says go to an inch (0
   when it does not say).  1 if the size could be read. */
int   img_size( const uint8_t *data, uint32_t len, uint32_t *width, uint32_t *height, uint32_t *dpi_x, uint32_t *dpi_y );

/* its pixels: a heap block of width * height * 3 bytes that the caller
   xfrees, or NULL - a kind that is not decoded, a damaged file, a
   picture of more than IMG_MAX_SIDE pixels a side, or no memory.  With
   NULL, *refused (when "refused" is not NULL) is 1 when the file itself
   was refused, so that it would be again, and 0 when memory may have
   been short */
#define IMG_MAX_SIDE    4096
uint8_t *img_decode( const uint8_t *data, uint32_t len, uint32_t *width, uint32_t *height, int *refused );

/* the size a picture is shown at when its file is all there is to go
   by: its pixels at the resolution it names, or at 96 to the inch,
   and never wider than six inches.  In twips. */
void  img_natural( const uint8_t *data, uint32_t len, int *width, int *height );

#endif
