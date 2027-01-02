/*
 * IMGINT.H - between the decoders (IMAGE.C, JPEG.C) and where their
 * rows go.
 *
 * A decoder finds the picture's size, calls sink_start, and then hands
 * over every row from the top down as red, green, blue and how solid,
 * a byte each.  The sink makes the rows the size that was asked for
 * and turns them into the screen's pixels.
 */
#ifndef IMGINT_H
#define IMGINT_H

#include "image.h"

/* the most one working block of a decoder may be: a file that needs
   more is refused */
#define IMG_WORK_MOST   0x2000000UL

typedef struct {
    PIXMAP   *map;              /* what is being made; NULL until sink_start */
    int       want_w, want_h;   /* 0: as the picture is */
    int       colors;
    int       no_memory;        /* 1: an allocation failed */
    int       src_w, src_h;
    int       scaled;           /* the rows are not the size of the picture's own */
    int       next_src;         /* the row of the picture that comes next */
    int       next_dst;         /* the row of the result that is written next */
    int       any_clear;        /* a pixel that is not solid was seen */
    uint32_t *sum;              /* for each pixel across the result: red, green, blue, solid */
    uint32_t *count;            /* ...and how many pixels are in the sums */
    uint8_t  *line;             /* a row of the result before it is dithered */
} SINK;

/* 1 when the result is ready for rows; 0 and the decoder gives up
   (sink->no_memory says whether memory was why) */
int   sink_start( SINK *sink, int src_w, int src_h, int has_alpha );
void  sink_row( SINK *sink, const uint8_t *rgba );

/* JPEG.C */
int   jpeg_size( const uint8_t *data, unsigned int len, int *width, int *height );
int   jpeg_decode( const uint8_t *data, unsigned int len, SINK *sink );     /* 0: refused */

#endif
