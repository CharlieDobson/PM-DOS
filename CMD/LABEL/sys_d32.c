/*
 * SYS_D32.C - PM-DOS host (the production LABEL.EXE).
 *
 * No DOS extender and no C library: DOSINT.ASM holds the entry point
 * and the INT thunks, this file and CMD\LIB's D32*.C are every system
 * call LABEL makes.
 *
 * THE PM-DOS NATIVE ABI
 * ---------------------
 * D32SYS.H has it: a D32 image at ring 3, INT 21h widened to 32 bits,
 * 48h in bytes.  Where PM-DOS differs from DOS for LABEL as well:
 *
 *   - 21h/7302h is DOS 7.1's (DL = drive, DOS 7.1's extended DPB) since
 *     PM-DOS v0.60, which named the drive with a path until then.
 *   - 21h/4409h never reports a drive as remote; 21h/F101h names the
 *     filesystem instead, and anything but FAT is a CD-ROM here.
 *   - 21h/7305h fails with DOS's extended errors, 13h-1Fh, since PM-DOS
 *     v0.60 (0Bh or 08h before, so write-protect read as a general
 *     failure).  PM-DOS always has 7305h, and its INT 25h/26h have no
 *     packet form, so there is no fallback to them.
 *
 * Functions used: 0Ah 19h 2Ah 2Ch 40h 4400h 4406h 4409h 440Dh
 * (084Ah/086Ah, 484Ah/486Ah) 48h 4Ch 60h 62h 6520h 710Dh 7302h 7305h
 * F101h.  PM-DOS answers 440Dh and 710Dh with "invalid function", which
 * is taken as "no lock needed" and followed by 0Dh respectively.  Each
 * call is isolated in one small function, here or in CMD\LIB's D32*.C
 * (the disk calls are D32DISK.C's), so adapting to a different kernel
 * convention means changing only that function.
 */
#include "d32sys.h"
#include "label.h"

static char  tail[260];

void __cdecl dos_entry( void )
{
    label_main();
}

int sys_init( void )
{
    sys_psp_init( tail, sizeof( tail ) );
    return 0;
}

/* what handle h is, from 4400h: a file, the console's keyboard (or its
   screen), or another device - NUL, AUX, a printer */
#define IS_FILE     0
#define IS_CONSOLE  1
#define IS_DEVICE   2

static int handle_kind( uint32_t handle )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    call21( &regs, 0x4400 );
    if ( CF( regs ) || !(regs.edx & 0x80) ) {
        return IS_FILE;
    }
    return (regs.edx & 0x03) ? IS_CONSOLE : IS_DEVICE;
}

/* 4406h: a file read to its end has nothing left for 0Ah */
static int input_at_end( void )
{
    REGS regs;

    clear( &regs );
    regs.ebx = 0;
    call21( &regs, 0x4406 );
    return !CF( regs ) && (regs.eax & 0xFF) == 0;
}

/*
 * A line read by DOS with 0Ah, room characters at most and the CR, into
 * buf (room + 1 bytes); its length.  DOS echoes it on standard output,
 * typed or redirected, as MS-DOS 6.22's LABEL has it echoed: each
 * character, a bell for each one past the room, and the CR alone
 * (measured 2026-12-24, SH61 m622L5, m622L6, m622LK5; AFTER-REVIEW item
 * 61 SD20).  -1 at the end of a redirected file (an empty line that
 * reaches the end too: only the LF of the last CR LF was left), and for
 * an empty line from a device that is not the console (NUL gives
 * nothing but those), so that no question is asked for ever; 6.22
 * waits at the file's end instead.  Redirected input was read
 * here byte by byte and echoed with CR LF, and a Y/N answer was one
 * key, until 2026-12-24.
 */
int sys_read_line( char *buf, int room )
{
    REGS regs;
    uint8_t kb[258];
    int len, kind;

    if ( room > 254 ) {
        room = 254;
    }
    kind = handle_kind( 0 );
    if ( kind == IS_FILE && input_at_end() ) {
        buf[0] = 0;
        return -1;
    }
    kb[0] = (uint8_t)(room + 1);
    kb[1] = 0;
    clear( &regs );
    regs.edx = (uint32_t)kb;
    call21( &regs, 0x0A00 );
    len = kb[1];
    if ( len > room ) {
        len = room;
    }
    mem_cpy( buf, kb + 2, (unsigned int)len );
    buf[len] = 0;
    if ( len == 0 && (kind == IS_DEVICE ||
                      (kind == IS_FILE && input_at_end())) ) {
        return -1;
    }
    return len;
}

/* standard output is a device (the screen, NUL, a printer), not a file */
int sys_out_is_device( void )
{
    return handle_kind( 1 ) != IS_FILE;
}

/* 6520h: capitalize one character by the country table */
int sys_upcase( int ch )
{
    REGS regs;

    clear( &regs );
    regs.edx = (uint32_t)ch & 0xFF;
    call21( &regs, 0x6520 );
    return CF( regs ) ? ch : (int)(regs.edx & 0xFF);
}
