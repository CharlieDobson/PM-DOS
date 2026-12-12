/*
 * SYS_D32.C - PM-DOS host (the production CHKDSK.EXE).
 *
 * No DOS extender and no C library: DOSINT.ASM holds the entry point
 * and the INT thunks, this file and CMD\LIB's D32*.C (the calls the
 * native programs share: D32SYS.H) are every system call CHKDSK makes.
 *
 * THE PM-DOS NATIVE ABI
 * ---------------------
 * CHKDSK.EXE is a D32 image (DOSINT.ASM, assembled with -dD32, puts the
 * header in front).  PM-DOS loads it at offset 2000h of a program slot
 * (512K to start with; 48h grows it) and runs it at ring 3 with CS, DS,
 * ES and SS all based at the
 * slot, so every pointer is a plain 32-bit offset within it.  INT 21h
 * is the real-mode DOS register interface widened to 32 bits:
 *
 *   - Wherever real-mode DOS takes seg:reg for a pointer, the offset
 *     goes in the full 32-bit register (DS:DX -> EDX, DS:SI -> ESI,
 *     ES:DI -> EDI, DS:BX -> EBX).  Segment registers are not used.
 *   - Byte counts in CX become ECX.
 *   - CF set on return means failure, error code in AX, as in DOS.
 *   - The 21h/7305h disk packet keeps the DOS layout, but its buffer
 *     field (offset 6) is a 32-bit offset.  ECX = 0FFFFFFFFh.
 *   - 21h/62h returns the PSP's offset in EBX.  The command tail at 80h
 *     is as in DOS; the top of memory is a DWORD at PSP+4 (the first
 *     offset past the slot), not DOS's paragraph word at PSP+2.
 *   - 21h/48h takes BYTES in EBX, not paragraphs, and returns the
 *     block's offset in EAX; the block comes out of the slot, between
 *     the end of the image and the stack.
 *   - 21h/7302h is DOS 7.1's (DL = drive, DOS 7.1's extended DPB) since
 *     PM-DOS v0.60, which named the drive with a path until then.
 *   - 21h/4409h never reports a drive as remote.  21h/F101h (PM-DOS's
 *     own) names the filesystem instead, and a CD-ROM is the drive whose
 *     answer is not a FAT width.  See sys_drive_type() (D32DISK.C).
 *   - INT 25h/26h take the sector, count and buffer in EDX, ECX and EBX
 *     and have no packet form, so they are no fallback for 7305h - which
 *     PM-DOS always has.
 *
 * Functions used: 0Ah 19h 2Ah 2Ch 3800h 3Fh 40h 4400h 4409h 440Dh
 * (084Ah/086Ah, 484Ah/486Ah) 47h 48h 4Ch 60h 62h 710Dh 7147h 7302h
 * 7305h F101h F11Dh.  PM-DOS answers 440Dh and 710Dh with "invalid
 * function": the first is taken as "no lock needed", which is what it
 * means there (the kernel serves one program at a time and flushes
 * round every 7305h), and the second is followed by 0Dh anyway.  Each
 * call is isolated in one small function, here or in CMD\LIB's D32*.C
 * (the disk calls are D32DISK.C's), so adapting to a different kernel
 * convention means changing only that function.
 */
#include "d32sys.h"
#include "chkdsk.h"

static char     tail[260];

void __cdecl dos_entry( void )
{
    chkdsk_main();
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

int sys_read_line( char *buf, int max )
{
    REGS regs;
    uint8_t kb[258];
    int len = 0;
    char ch;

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
        clear( &regs );
        regs.ebx = 0;
        regs.ecx = 1;
        regs.edx = (uint32_t)&ch;
        call21( &regs, 0x3F00 );
        if ( CF( regs ) || regs.eax == 0 ) {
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
            buf[len++] = ch;
        }
    }
    buf[len] = 0;
    sys_put( H_OUT, buf, (unsigned int)len );
    sys_put( H_OUT, "\r\n", 2 );
    return len;
}

/* DOS CHKDSK arithmetic - the top of memory less where the PSP is - on
   PM-DOS's terms: the top is the dword at PSP+4, and it is the end of
   this program's slot, which is all the memory a program has there */
void sys_mem_info( uint32_t *total, uint32_t *avail )
{
    uint32_t top = RD32( psp + 4 );

    *total = top;
    *avail = top > (uint32_t)psp ? top - (uint32_t)psp : 0;
}

