/*
 * MOUSE.C - the mouse a BASIC program reaches.
 *
 * QBASIC HAS NO STATEMENT FOR THE MOUSE.  A program that wants one puts
 * a few bytes of machine code in an array - load the registers, INT 33h,
 * store the registers - and runs them with CALL ABSOLUTE.  CPU86.C
 * carries that code out and brings its INT 33h here, and mou_int33 hands
 * the call to the kernel's driver (IO\MOUSE.INC, which answers as
 * Microsoft's does) and gives the registers back.  A pointer in ES:DX
 * means the program's megabyte, which the driver cannot see: the cursor
 * masks (09h) and the saved state (16h, 17h) go through a block of
 * QBASIC's own.
 *
 * A STATE TO RESTORE (17h) IS THE PROGRAM'S BYTES, and the driver would
 * take whatever they say - handlers to call included.  So each block
 * 16h hands out is remembered, and 17h restores only a block that is
 * one of those, byte for byte; any other block restores nothing.
 *
 * WHAT IS NOT PASSED ON:
 *   0Ch, 14h, 18h  an event handler is machine code the driver would
 *                  call whenever the mouse moves, and that code exists
 *                  only while CPU86.C reads it.  Taking a handler away
 *                  (no events asked for) works; setting one stops the
 *                  program with "Advanced feature unavailable", and 18h
 *                  says FFFFh, its own word for "not installed".
 *   1Fh, 20h       the driver is the editor's too, and is not turned
 *                  off: 1Fh hides the pointer and says it did.
 *   4Dh, 6Dh       the copyright and version strings are in the 16-bit
 *                  stub, which a native program cannot address.
 *
 * THE WHEEL IS TOLD ONLY TO A PROGRAM THAT ASKS ABOUT IT (11h).  The
 * driver tells each program that has asked, and the editor asks for
 * itself, so to the driver QBASIC.EXE is a program that knows: 03h
 * would put the wheel's notches in BH and 05h and 06h in AH for every
 * BASIC program, and a program written for two buttons would read them
 * as buttons.  Until the BASIC program has called 11h itself those are
 * zero, and 05h and 06h asked for the wheel (BX = FFFFh) are asked for
 * a button there is not, as they would be of a mouse with no wheel.
 *
 * THE POINTER IS ONE DRIVER'S, AND THE EDITOR USES THAT DRIVER.  So the
 * state goes with the screen: when the editor takes the screen back,
 * the program's state is put by (16h) and the driver reset for the
 * editor; when the program's screen comes back, so does its state
 * (17h).  A program that never calls INT 33h costs none of this.
 *
 * A NEW SCREEN MODE is something Microsoft's driver sees for itself, by
 * watching INT 10h: the pointer goes off and may move anywhere on the
 * new screen.  The kernel's driver is not told of SCREEN and WIDTH, so
 * GFX.C and CONS.C say so here.
 *
 * THE PICTURE IS COPIED TO THE SCREEN BEHIND THE PROGRAM'S BACK (GFX.C's
 * gfx_flush), not when the program draws, so the program's own "hide,
 * draw, show" does not keep the pointer out of the way of the copy.
 * gfx_flush asks for that itself: 10h keeps the pointer off the part
 * being written, and 01h puts it back.
 */
#include "qb.h"
#include "cpu86.h"

#define EVENTS      0x007F      /* 0Ch's conditions: movement and the buttons */
#define REACH_X     64          /* how far from a rectangle the pointer's picture */
#define REACH_Y     32          /* can still touch it, in the driver's positions */

static int          used;       /* the program has called the driver */
static int          wheel_asked;    /* ...and asked it about the wheel (11h) */
static int          parked;     /* the editor has the screen and the driver */
static int          reset_due;  /* ...and has not reset it yet */
static int          kept_ok;    /* "kept" holds the program's state */
static uint8_t     *kept;       /* 16h's block */
static unsigned int kept_size;

#define SAVES       4           /* states a program can have put by at once */
static uint8_t     *saved[SAVES];       /* what 16h gave the program */
static unsigned int saved_size[SAVES];
static int          saved_next;

int  gfx_width_px( void );
int  gfx_height_px( void );
void con_need_screen( void );

static void call( MREGS *regs, unsigned int func, void *block )
{
    regs->ax = (uint16_t)func;
    sys_mouse_call( regs, block );
}

/* a call that takes nothing: -> what it leaves in AX */
static unsigned int ask( unsigned int func )
{
    MREGS regs;

    mem_set( &regs, 0, sizeof( regs ) );
    call( &regs, func, NULL );
    return regs.ax;
}

/* is the pointer showing?  2Ah gives the driver's count: 0 for shown */
static int shown( void )
{
    return ask( 0x2A ) == 0;
}

/* room in "kept" for the driver's state: -> its size, 0 for none */
static unsigned int state_room( void )
{
    MREGS regs;
    uint8_t *block;

    mem_set( &regs, 0, sizeof( regs ) );
    call( &regs, 0x15, NULL );
    if ( regs.bx > kept_size ) {
        block = (uint8_t *)try_alloc( regs.bx );
        if ( block == NULL ) {
            return 0;
        }
        xfree( kept );
        kept = block;
        kept_size = regs.bx;
        kept_ok = 0;
    }
    return regs.bx;
}

/* 16h has filled "kept" with "size" bytes for the program: remembered
   in the place of the oldest.  -> 0 when there is no memory for it */
static int state_given( unsigned int size )
{
    uint8_t *copy = (uint8_t *)try_alloc( size );

    if ( copy == NULL ) {
        return 0;
    }
    mem_cpy( copy, kept, size );
    xfree( saved[saved_next] );
    saved[saved_next] = copy;
    saved_size[saved_next] = size;
    saved_next = (saved_next + 1) % SAVES;
    return 1;
}

/* are the "size" bytes in "kept" a state 16h gave? */
static int state_known( unsigned int size )
{
    int i;

    for ( i = 0; i < SAVES; i++ ) {
        if ( saved[i] != NULL && saved_size[i] == size && mem_cmp( saved[i], kept, size ) == 0 ) {
            return 1;
        }
    }
    return 0;
}

static void states_drop( void )
{
    int i;

    for ( i = 0; i < SAVES; i++ ) {
        xfree( saved[i] );
        saved[i] = NULL;
    }
}

/* the whole of the program's screen is the pointer's to move on */
static void full_range( void )
{
    MREGS regs;

    mem_set( &regs, 0, sizeof( regs ) );
    regs.dx = 639;
    call( &regs, 0x07, NULL );
    mem_set( &regs, 0, sizeof( regs ) );
    regs.dx = (uint16_t)(gfx_mode() ? gfx_height_px() - 1 : con_rows() * 8 - 1);
    call( &regs, 0x08, NULL );
}

/* ------------------------------------------------------------------ */
/* the screen changing hands                                           */
/* ------------------------------------------------------------------ */

/* a run starts.  The state of a program the editor has taken the screen
   from is that program's, and goes; one still on the screen (CHAIN)
   carries on. */
void mou_run_reset( void )
{
    states_drop();
    if ( parked ) {
        parked = 0;
        used = 0;
        wheel_asked = 0;
        kept_ok = 0;
    }
}

/* the editor is about to take the screen: the program's state put by */
void mou_keep( void )
{
    MREGS regs;

    if ( !used || parked ) {
        return;
    }
    kept_ok = state_room() != 0;
    if ( kept_ok ) {
        mem_set( &regs, 0, sizeof( regs ) );
        call( &regs, 0x16, kept );
    }
    parked = 1;
    reset_due = 1;
}

/* ...and the editor's screen is up: the driver as the editor expects it */
void mou_editor( void )
{
    if ( reset_due ) {
        reset_due = 0;
        ask( 0x00 );
    }
}

/* the program's screen is back, and its pointer with it */
void mou_program( void )
{
    MREGS regs;

    if ( !parked ) {
        return;
    }
    parked = 0;
    reset_due = 0;
    if ( kept_ok ) {
        mem_set( &regs, 0, sizeof( regs ) );
        call( &regs, 0x17, kept );
    }
}

/* QBASIC is leaving: no pointer stays on DOS's screen */
void mou_exit( void )
{
    if ( used && !parked ) {
        ask( 0x00 );
    }
    used = 0;
    wheel_asked = 0;
    parked = 0;                                 /* a state put by is not shown again on the way out */
    states_drop();
}

/* the program is about to set a screen mode, and has set one */
void mou_mode_before( void )
{
    if ( used && !parked && shown() ) {
        ask( 0x02 );
    }
}

void mou_mode_after( void )
{
    if ( used && !parked ) {
        full_range();
    }
}

/* Pixels x0,y0 - x1,y1 of the picture are about to be written to the
   screen.  -> what mou_draw_end wants */
int mou_draw_begin( int x0, int y0, int x1, int y1 )
{
    MREGS regs;

    if ( !used || parked || !shown() ) {
        return 0;
    }
    if ( gfx_width_px() == 320 ) {
        x0 *= 2;                                /* the driver counts such a screen as 640 wide */
        x1 = x1 * 2 + 1;
    }
    mem_set( &regs, 0, sizeof( regs ) );
    regs.cx = (uint16_t)(x0 - REACH_X);
    regs.dx = (uint16_t)(y0 - REACH_Y);
    regs.si = (uint16_t)(x1 + REACH_X);
    regs.di = (uint16_t)(y1 + REACH_Y);
    call( &regs, 0x10, NULL );
    return 1;
}

void mou_draw_end( int began )
{
    if ( began ) {
        ask( 0x01 );                            /* ends 10h's rectangle, and shows the pointer if 10h hid it */
    }
}

/* ------------------------------------------------------------------ */
/* INT 33h                                                             */
/* ------------------------------------------------------------------ */

int mou_int33( CPU86 *cpu )
{
    MREGS regs;
    uint8_t masks[64];
    unsigned int func = cpu->reg[R_AX], size = 0, i;
    uint32_t lin = ((uint32_t)cpu->seg[S_ES] << 4) + cpu->reg[R_DX];
    void *block = NULL;
    int val, rc;

    con_need_screen();                          /* (an Immediate line: the program's screen first) */
    mou_program();
    regs.ax = (uint16_t)func;
    regs.bx = cpu->reg[R_BX];
    regs.cx = cpu->reg[R_CX];
    regs.dx = cpu->reg[R_DX];
    regs.si = cpu->reg[R_SI];
    regs.di = cpu->reg[R_DI];
    if ( !used ) {
        used = 1;
        if ( func != 0x00 && func != 0x21 ) {
            full_range();                       /* no reset first: the driver still has the editor's screen */
        }
    }
    switch ( func ) {
    case 0x00:
    case 0x01:
    case 0x21:
        con_flush();                            /* what the program has drawn is there before the pointer is */
        break;
    case 0x05:
    case 0x06:
        if ( !wheel_asked && regs.bx == 0xFFFF ) {
            regs.bx = 0xFFFE;                   /* the wheel, not asked about: no such button */
        }
        break;
    case 0x09:
        for ( i = 0; i < sizeof( masks ); i++ ) {
            val = mach_peek( (lin + i) & 0xFFFFFUL );
            if ( val < 0 ) {
                return E_OUT_OF_STRSPACE;
            }
            masks[i] = (uint8_t)val;
        }
        block = masks;
        break;
    case 0x0C:
    case 0x14:
        if ( regs.cx & EVENTS ) {
            return E_ADVANCED;
        }
        regs.dx = 0;
        break;
    case 0x18:
        cpu->reg[R_AX] = 0xFFFF;
        return 0;
    case 0x16:
    case 0x17:
        size = state_room();
        if ( size == 0 ) {
            return 0;
        }
        if ( func == 0x17 ) {
            for ( i = 0; i < size; i++ ) {
                val = mach_peek( (lin + i) & 0xFFFFFUL );
                if ( val < 0 ) {
                    return E_OUT_OF_STRSPACE;
                }
                kept[i] = (uint8_t)val;
            }
            if ( !state_known( size ) ) {
                return 0;                       /* not a state 16h gave: nothing is restored */
            }
        }
        block = kept;
        break;
    case 0x1F:
        if ( shown() ) {
            ask( 0x02 );
        }
        cpu->reg[R_BX] = 0;
        cpu->seg[S_ES] = 0;
        return 0;
    case 0x20:
    case 0x4D:
    case 0x6D:
        return 0;
    }
    sys_mouse_call( &regs, block );
    switch ( func ) {
    case 0x03:
        if ( !wheel_asked ) {
            regs.bx &= 0x00FF;                  /* BH: the wheel's notches */
        }
        break;
    case 0x05:
    case 0x06:
        if ( !wheel_asked ) {
            regs.ax &= 0x00FF;                  /* AH: the same */
        }
        break;
    case 0x11:
        if ( regs.ax == 0x574D ) {
            wheel_asked = 1;
        }
        break;
    case 0x14:
        regs.dx = 0;                            /* there was no handler before */
        cpu->seg[S_ES] = 0;
        break;
    case 0x16:
        if ( !state_given( size ) ) {
            return E_OUT_OF_MEMORY;
        }
        for ( i = 0; i < size; i++ ) {
            rc = mach_poke( (lin + i) & 0xFFFFFUL, kept[i] );
            if ( rc != 0 ) {
                return rc;
            }
        }
        break;
    }
    cpu->reg[R_AX] = regs.ax;
    cpu->reg[R_BX] = regs.bx;
    cpu->reg[R_CX] = regs.cx;
    cpu->reg[R_DX] = regs.dx;
    cpu->reg[R_SI] = regs.si;
    cpu->reg[R_DI] = regs.di;
    return 0;
}
