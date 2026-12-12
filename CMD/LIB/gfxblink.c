/*
 * GFXBLINK.C - a VGA text screen with sixteen backgrounds (GFX.H):
 * DEFRAG's and SCANDISK's, which each had a copy of it.
 *
 * The top bit of a cell's colors means "blink" until the adapter is
 * told it means "bright" - which INT 10h/1003h would do, and a native
 * program has no INT 10h.  On a VGA the bit is in the attribute
 * controller's mode register: it is set there, and put back.  An EGA
 * cannot be asked what its register holds, so it is left alone.  Its
 * own file because it reads a port (port_in), which DOSSHELL's
 * DOSINT.ASM does not have.
 */
#include "rt.h"
#include "d32vid.h"
#include "gfx.h"

#define ATTR_STATUS     6       /* the status port, counted from the CRTC's */
#define ATTR_INDEX      0x3C0
#define ATTR_READ       0x3C1
#define ATTR_MODE       0x30    /* the mode register, the screen left on */
#define ATTR_BLINK      0x08

static int      bright_bg;      /* a text screen with sixteen backgrounds */
static uint8_t  attr_mode;      /* the mode register as it was found */
static uint16_t crtc_port;

static void attr_mode_set( unsigned value )
{
    port_in( crtc_port + ATTR_STATUS );     /* the next write is an index */
    port_out( ATTR_INDEX, ATTR_MODE );
    port_out( ATTR_INDEX, value );
}

int gfx_blink_off( void )
{
    if ( gfx_probe() != GA_VGA || !sys_peek( 0x463, &crtc_port, 2 ) ||
         (crtc_port != 0x3D4 && crtc_port != 0x3B4) ) {
        return bright_bg;
    }
    port_in( crtc_port + ATTR_STATUS );
    port_out( ATTR_INDEX, ATTR_MODE );
    attr_mode = (uint8_t)port_in( ATTR_READ );
    port_in( crtc_port + ATTR_STATUS );     /* and the next write is an index again */
    if ( (attr_mode & 0x01) || attr_mode == 0xFF ) {
        return bright_bg;                   /* not a text screen's: not believed */
    }
    attr_mode_set( attr_mode & ~ATTR_BLINK );
    bright_bg = 1;
    return bright_bg;
}

void gfx_blink_back( void )
{
    if ( bright_bg ) {
        attr_mode_set( attr_mode );
        bright_bg = 0;
    }
}
