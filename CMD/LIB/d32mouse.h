/*
 * D32MOUSE.H - the mouse (CMD\LIB\D32MOUSE.C): INT 33h, positions in the
 * driver's virtual pixels.  For a program whose DOSINT.ASM has int33.
 */
#ifndef D32MOUSE_H
#define D32MOUSE_H

#include "d32core.h"

int   sys_mouse_reset( void );  /* -> buttons, 0 for no mouse; hides it */
int   sys_mouse_buttons( void );        /* the last reset's answer, -1 before one */
void  sys_mouse_show( int show );
void  sys_mouse_state( int *x, int *y, int *buttons );
int   sys_mouse_count( int release, int button, int *x, int *y );
void  sys_mouse_extent( int *xmax, int *ymax );
void  sys_mouse_range( int xmax, int ymax );    /* 0..xmax, 0..ymax */
void  sys_mouse_move( int x, int y );
void  sys_mouse_inject( int buttons );  /* test mode: buttons as if pressed */
void  sys_mouse_turn( int notches );    /* test mode: the wheel as if turned */
/* notches the wheel turned since last asked; 0 for a driver that has no
   wheel */
int   sys_mouse_wheel( void );

#endif
