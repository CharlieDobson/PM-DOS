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
 * Functions used: 0Ah 0C08h 19h 2Ah 2Ch 3Fh 40h 4400h 4409h 440Dh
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

static int stdin_is_device( void )
{
    REGS regs;

    clear( &regs );
    regs.ebx = 0;
    call21( &regs, 0x4400 );
    return !CF( regs ) && (regs.edx & 0x80);
}

/* one byte of redirected input; -1 at the end */
static int read_byte( void )
{
    REGS regs;
    uint8_t ch;

    clear( &regs );
    regs.ebx = 0;
    regs.ecx = 1;
    regs.edx = (uint32_t)&ch;
    call21( &regs, 0x3F00 );
    if ( CF( regs ) || regs.eax == 0 ) {
        return -1;
    }
    return ch;
}

int sys_read_line( char *buf, int max )
{
    REGS regs;
    uint8_t kb[258];
    int len = 0, ch;

    if ( stdin_is_device() ) {                  /* DOS echoes the line */
        kb[0] = (uint8_t)(max > 255 ? 255 : max);
        kb[1] = 0;
        clear( &regs );
        regs.edx = (uint32_t)kb;
        call21( &regs, 0x0A00 );
        len = kb[1];
        if ( len > max - 1 ) {
            len = max - 1;
        }
        mem_cpy( buf, kb + 2, (unsigned int)len );
        buf[len] = 0;
        sys_put( H_OUT, "\n", 1 );            /* DOS echoed only CR */
        return len;
    }
    for ( ;; ) {                                /* redirected input */
        ch = read_byte();
        if ( ch < 0 ) {
            buf[len] = 0;
            sys_put( H_OUT, buf, (unsigned int)len );
            sys_put( H_OUT, "\r\n", 2 );
            return len ? len : -1;
        }
        if ( ch == '\r' ) {
            continue;
        }
        if ( ch == '\n' ) {
            break;
        }
        if ( len < max - 1 ) {
            buf[len++] = (char)ch;
        }
    }
    buf[len] = 0;
    sys_put( H_OUT, buf, (unsigned int)len );
    sys_put( H_OUT, "\r\n", 2 );
    return len;
}

/* a keystroke, as the DOS message services read a Y/N answer (0C08h);
   redirected input skips line ends */
int sys_read_key( void )
{
    REGS regs;
    char ch;
    int key;

    if ( stdin_is_device() ) {
        clear( &regs );
        call21( &regs, 0x0C08 );        /* flush type-ahead, no echo */
        key = (int)(regs.eax & 0xFF);
        if ( key == 0 ) {               /* extended key: drop the scan code */
            clear( &regs );
            call21( &regs, 0x0800 );
        }
    } else {
        do {
            key = read_byte();
        } while ( key == '\r' || key == '\n' );
        if ( key < 0 ) {
            return -1;
        }
    }
    if ( key >= ' ' ) {
        ch = (char)key;
        sys_put( H_OUT, &ch, 1 );
    }
    return key;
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
