/*
 * D32MOUSE.C - the mouse (D32MOUSE.H): INT 33h, which the kernel answers
 * as Microsoft's driver does - widened, so a pointer is an offset in
 * EDX - and F0h/08h wakes for it as well as for a key when asked to.
 * F0h/0Bh presses buttons for the test key files, where there is nobody
 * to press them.  Positions are the driver's 16-bit words: whatever is
 * above them in ECX and EDX is not taken.
 */
#include "d32sys.h"
#include "d32mouse.h"

static int buttons_found = -1;  /* the last reset's answer; -1 before one */
static int wheel_known, wheel_there, wheel_turned;

static void call33( REGS *regs, uint32_t eax )
{
    regs->eax = eax;
    int33( regs );
}

/* 00h: the buttons, 0 for no mouse; a driver that says FFFFh means two */
int sys_mouse_reset( void )
{
    REGS regs;
    int buttons;

    clear( &regs );
    call33( &regs, 0x0000 );
    buttons = (regs.eax & 0xFFFF) == 0xFFFF ? (int)(regs.ebx & 0xFFFF) : 0;
    if ( buttons == 0xFFFF ) {
        buttons = 2;
    }
    buttons_found = buttons;
    return buttons;
}

/* what the last sys_mouse_reset said, without asking again (which would
   hide the pointer); -1 when there has been none */
int sys_mouse_buttons( void )
{
    return buttons_found;
}

void sys_mouse_show( int show )
{
    REGS regs;

    clear( &regs );
    call33( &regs, show ? 0x0001 : 0x0002 );
}

void sys_mouse_state( int *x, int *y, int *buttons )
{
    REGS regs;

    clear( &regs );
    call33( &regs, 0x0003 );
    *buttons = (int)(regs.ebx & 7);
    *x = (int)(regs.ecx & 0xFFFF);
    *y = (int)(regs.edx & 0xFFFF);
    if ( wheel_there ) {
        wheel_turned += (int)(int8_t)((regs.ebx >> 8) & 0xFF); /* BH: since the last 03h */
    }
}

/*
 * A WHEEL, where the mouse has one: the kernel's driver reports a PS/2
 * or a USB mouse's wheel (IO\MOUSE.INC), but a mouse may have none, and
 * nothing may count on one.  The call is the one CuteMouse added and
 * others took up: 11h answers AX = 574Dh ("WM") with bit 0 of CX set
 * when there is a wheel, and from then on 03h's BH is how far it turned
 * since the last 03h, signed, away from the hand negative.  Returns
 * that, added up since it was last asked; always 0 on a driver that does
 * not know the call, and until the first time it is asked.
 */
static void wheel_ask( void )
{
    REGS regs;

    wheel_known = 1;
    clear( &regs );
    call33( &regs, 0x0011 );
    wheel_there = (regs.eax & 0xFFFF) == 0x574D && (regs.ecx & 1);
}

int sys_mouse_wheel( void )
{
    int turned;

    if ( !wheel_known ) {
        wheel_ask();
    }
    turned = wheel_turned;
    wheel_turned = 0;
    return turned;
}

/* 05h and 06h: the presses (or releases) of a button since last asked,
   and where the last one happened */
int sys_mouse_count( int release, int button, int *x, int *y )
{
    REGS regs;

    clear( &regs );
    regs.ebx = (uint32_t)button;
    call33( &regs, release ? 0x0006 : 0x0005 );
    *x = (int)(regs.ecx & 0xFFFF);
    *y = (int)(regs.edx & 0xFFFF);
    return (int)(regs.ebx & 0xFFFF);
}

/* 26h: the largest position the driver will give on this screen */
void sys_mouse_extent( int *xmax, int *ymax )
{
    REGS regs;

    clear( &regs );
    call33( &regs, 0x0026 );
    *xmax = (int)(regs.ecx & 0xFFFF);
    *ymax = (int)(regs.edx & 0xFFFF);
}

/* 07h and 08h: the driver knows the BIOS's own graphics modes and
   nothing of a VBE one, so the screen's size is told to it */
void sys_mouse_range( int xmax, int ymax )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)xmax;
    call33( &regs, 0x0007 );
    clear( &regs );
    regs.edx = (uint32_t)ymax;
    call33( &regs, 0x0008 );
}

void sys_mouse_move( int x, int y )
{
    REGS regs;

    clear( &regs );
    regs.ecx = (uint32_t)x;
    regs.edx = (uint32_t)y;
    call33( &regs, 0x0004 );
}

/* 21h/F0h AL=0Bh: the buttons as if the mouse had changed them where it
   stands - how the test key files press and let go */
void sys_mouse_inject( int buttons )
{
    REGS regs;

    clear( &regs );
    regs.ebx = (uint32_t)(buttons & 7);
    call21( &regs, 0xF00B );
}

static void wheel_inject( int notches )
{
    REGS regs;

    clear( &regs );
    regs.ebx = 0x0400;
    regs.ecx = (uint32_t)(notches & 0xFF);
    call21( &regs, 0xF00B );
}

/* ...and the wheel as if it had been turned, "notches" toward the hand
   (negative: away).  The kernel counts notches only for a program that
   has asked about a wheel that is there; and the call makes the mouse
   one with a wheel, whatever is plugged in.  So where there was none, a
   turn of nothing comes first, and the wheel is asked about again. */
void sys_mouse_turn( int notches )
{
    if ( !wheel_known ) {
        wheel_ask();
    }
    if ( !wheel_there ) {
        wheel_inject( 0 );
        wheel_ask();
    }
    wheel_inject( notches );
}
