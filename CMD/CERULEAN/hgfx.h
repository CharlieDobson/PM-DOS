/*
 * HGFX.H - CERHOST's screen in memory (HGFX.C).  Not shipped.
 */
#ifndef HGFX_H
#define HGFX_H

int  hgfx_open( int width, int height, int colors );    /* 16 or 256; 0 = no memory */
int  hgfx_save( const char *path );                     /* an 8-bit .BMP; 0 = not written */
void hgfx_close( void );

#endif
