/*
 * D32SYS.H - inside the system-call layer: what CMD\LIB's D32*.C and each
 * program's own SYS_D32.C make their calls with.  Nothing else includes
 * it; the rest of a program sees the calls through the D32*.H headers
 * its SYS.H names (and a test host's SYS_NT.C answers the same calls on
 * Windows).
 *
 * A native program is a D32 image (DOSINT.ASM with -dD32), loaded at
 * offset 2000h of a program slot (512K to start with; 48h grows it) and
 * run at ring 3 with every pointer a 32-bit offset within the slot.  INT
 * 21h is the real-mode interface widened to 32 bits: pointers in EDX,
 * ESI, EDI and EBX, counts in ECX, CF and AX for errors.  Where PM-DOS
 * differs from DOS:
 *
 *   - 48h takes BYTES in EBX and returns the block's offset in EAX.
 *   - PSP+2Ch holds the environment as a 32-bit offset in the slot.
 *   - 714Eh always fills the 8.3 name at +130h, where Windows leaves it
 *     empty when the long name is a valid 8.3 one; both are handled.
 *
 * THE LONG-NAME CALLS FIRST.  Every call that takes a name tries its
 * 71xxh form, and the first "7100h, not supported" answer - which is
 * what the kernel says with LFN=OFF in CONFIG.SYS - switches the whole
 * program to the classic calls (lfn_missing), which on PM-DOS accept
 * long names anyway (they are LFN-transparent) and on any other DOS do
 * not.
 */
#ifndef D32SYS_H
#define D32SYS_H

#include "rt.h"

typedef struct {
    uint32_t eax, ebx, ecx, edx, esi, edi;
    uint32_t flags;             /* in: bit 0 = CF before the INT */
} REGS;

/* DOSINT.ASM, the program's own: int21 in every one, int33 in the ones
   with a mouse */
void __cdecl int21( REGS *regs );
void __cdecl int33( REGS *regs );

#define CF( regs )      ((regs).flags & 1)
#define AX( regs )      ((regs).eax & 0xFFFF)
#define F0( al )        (0xF000UL | (al))
#define F1( al, fn )    (0xF100UL | (al) | ((uint32_t)(fn) << 16))

/* Every block is cleared before its call.  A macro, so that the fill is
   written in place, as each program's own static clear() was. */
#define clear( regs )   mem_set( (regs), 0, sizeof( REGS ) )

/* the long-name API's own limit, NUL included: the room for a path */
#define PATH_MAX        260

/* D32CORE.C */
extern uint8_t *psp;            /* 62h's answer: sys_psp_init */
extern int      lfn_ok;         /* 0 once the kernel has answered 7100h */
void  call21( REGS *regs, uint32_t eax );
int   result( REGS *regs );     /* the DOS error, or 0 */
int   lfn_missing( REGS *regs );    /* CF with AX = 7100h: no long-name call */

/* D32FILE.C: a name opened by 716Ch - mode in BX, action in DX; -1 when
   there is no such call - and by a classic call, 3Ch or 3Dh with its AL */
int   open_ext( const char *path, uint32_t mode, uint32_t action, uint32_t *handle );
int   open_classic( const char *path, uint32_t func, uint32_t *handle );

/* D32CON.C: the character cell's height in scan lines, from F0h/03h */
extern int      char_height;

#endif
