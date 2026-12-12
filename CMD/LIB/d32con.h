/*
 * D32CON.H - the text screen and the keyboard of a full-screen program,
 * and its standard input and output (CMD\LIB\D32CON.C).
 */
#ifndef D32CON_H
#define D32CON_H

#include "d32core.h"

/* the shift state, 40:17's bits */
#define SH_RSHIFT       0x01
#define SH_LSHIFT       0x02
#define SH_SHIFT        0x03
#define SH_CTRL         0x04
#define SH_ALT          0x08
#define SH_KEYS         0x0F

unsigned int sys_mem_largest( void );   /* the largest block 48h could give now */
void  sys_stdout( const char *buf, unsigned int len );
int   sys_stdin_byte( void );           /* -1 at the end */

/* the screen */
void  sys_cls( void );
void  sys_screen_size( int *rows, int *cols );
void  sys_put_cells( unsigned int first, const uint16_t *cells, unsigned int count );
void  sys_get_cells( unsigned int first, uint16_t *cells, unsigned int count );
void  sys_cursor( int row, int col );
void  sys_get_cursor( int *row, int *col );
#define CUR_HIDE        0
#define CUR_LINE        1
#define CUR_BLOCK       2
void  sys_cursor_shape( int kind );
void  sys_cursor_lines( int first, int last );  /* CGA's lines, scaled as a VGA does */
int   sys_set_lines( int lines );       /* -> rows now */

/* the keyboard: a key is AL = ASCII, AH = scan code */
#define KW_NOWAIT       0x01    /* sys_key_wait: look, and come back */
#define KW_MOUSE        0x02    /* ...and the mouse wakes it too */
int      sys_key_wait( int shift_seen, int *shift_now, int flags );
                                /* 1 = key waiting, 2 = the mouse moved */
int      sys_key_read( int *shift_now );
int      sys_shift( void );
uint32_t sys_hundredths( void );        /* the time of day, for double clicks */

#endif
