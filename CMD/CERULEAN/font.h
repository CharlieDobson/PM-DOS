/*
 * FONT.H - type: how wide text is in a font, and the drawing of it
 * (FONT.C).
 *
 * PM-DOS has no fonts.  Cerulean draws with three things:
 *
 *   - TrueType files the user has: FONTS beside CERULEAN.EXE, and
 *     \WINDOWS\SYSTEM and \WINDOWS\FONTS on drive C: and on the
 *     program's own drive;
 *   - fonts a page brings (font_add), which are the page's only;
 *   - the built-in face PMWRITE and the PDF reader draw with
 *     (PMWRITE\PDF\SFONT.C: every letter as the path of a pen), spaced
 *     as Times, Helvetica or Courier are.  That one is always there,
 *     and it is what draws a character a file has not got.
 *
 * A FONT is one of those at one size in one style.  Everything is in
 * whole pixels: text is set to the pixel grid, as a screen of 640 by
 * 480 wants it.
 */
#ifndef FONT_H
#define FONT_H

#include "cbase.h"

typedef struct FONT FONT;

void  font_init( void );
void  font_done( void );                /* every font, file and shape given back */

/* when memory is short: the shapes that are kept, given back (each is
   made again when it is next drawn).  1 if there were any. */
int   font_reclaim( void );

/*
 * The font for a style: "families" is a font-family's names in order,
 * in lower case, each ended by a NUL and the list by another; "size"
 * is pixels, 16.16; "weight" is 100 to 900.  Never NULL, and the same
 * arguments give the same FONT.  A family the machine has not got is
 * passed over; "serif", "sans-serif" and "monospace" are always had.
 * A style a family has no file for is made: sloped for italic, drawn
 * wider for bold.  "owner" is whose page fonts may be used (font_add);
 * NULL for the machine's only.
 */
FONT *font_get( void *owner, const char *families, FIX size, int weight, int italic );

/* family names for the built-in face itself, whatever files there are */
#define FONT_OWN_SERIF  "-cerulean-serif"
#define FONT_OWN_SANS   "-cerulean-sans"
#define FONT_OWN_MONO   "-cerulean-mono"

/* above and below the baseline, and the extra between lines: pixels */
void  font_metrics( const FONT *font, int *ascent, int *descent, int *gap );
int   font_size( const FONT *font );    /* pixels */

/* how far a character moves the pen */
int   font_advance( FONT *font, uint32_t code );

/* ...and a run of UTF-8, with "spacing" more pixels after each
   character (letter-spacing) */
int   font_width( FONT *font, const char *text, unsigned int len, int spacing );

/*
 * A run of UTF-8 drawn with its baseline starting at x, y, through
 * DISP.H's gfx_cover: "fg" and "bg" are pixel numbers, and bg < 0 is
 * whatever is there already.  The clip rectangle cuts it.
 */
void  font_draw( FONT *font, int x, int y, const char *text, unsigned int len, int spacing, int fg, int bg );

/*
 * A font a page brought: "data" is a TrueType file's bytes (a WOFF is
 * unpacked first, by whoever fetched it), which are FONT.C's from now
 * on (xfree) whether it takes them or not.  "owner" is whatever the
 * caller likes - a tab - and font_drop gives back every font added
 * with it.  0 if the bytes are not a font that can be drawn.
 */
int   font_add( void *owner, const char *family, int bold, int italic, uint8_t *data, unsigned int len );
void  font_drop( void *owner );
/* The lists of names font_get was given are gone (a page's styles were
   freed): it remembers none of them by where they were. */
void  font_forget( void );

/* more places to look for TrueType files, "C:\A;D:\B": to be called
   before the first font_get */
void  font_dirs( const char *dirs );

#endif
