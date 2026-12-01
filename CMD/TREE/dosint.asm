;
; DOSINT.ASM - entry point, the INT 21h thunk and the ^C handler for
; TREE.EXE, the PM-DOS native TREE.  Open Watcom WASM, -dD32.
;
; The program links no C runtime, so this is its whole startup: make
; ES equal DS (flat model code assumes it), clear the BSS and call
; dos_entry().  The thunk loads a REGS block into the registers, issues
; the interrupt and stores the registers and flags back:
;
;       REGS  +0 EAX  +4 EBX  +8 ECX  +12 EDX  +16 ESI  +20 EDI
;             +24 FLAGS (bit 0 on input: carry flag set before the INT)
;
; The same D32 layout as XCOPY's (see LABEL\DOSINT.ASM for why the
; image is one group and why it ends with D32END): the kernel loads the
; file whole at slot offset 2000h, so this module is FIRST on the link
; line and the header is the first thing in it.
;
; THE ^C HANDLER only raises a flag.  An IRET from INT 23h tells DOS to
; carry on with the call it was in - a line half written to the screen
; is finished - and WALK.C notices the flag after the line and ends
; with errorlevel 3, which is what 6.22's TREE said about a break.
; TREE changes no directory and no drive, so there is nothing to put
; back on the way out.
;
        .386p
        .model  flat

        include pmdos.inc
        include d32crt.inc
D32STACK        equ     10000h          ; recursion, one frame a level

        extrn   _dos_entry:near
        extrn   _edata:byte
        extrn   _end:byte

        .code

        D32_HEAD SLOT_IMAGE,<OFFSET start>,0,D32STACK

        D32C_START 4CFFh   ; not reached: sys_exit() ends us

        public  _int21
        D32C_INT _int21, 21h

; INT 23h: note the break and let DOS carry on
        public  _break_handler
        D32C_BREAK_FLAG

        .data
saved_esp       dd      0
        public  _break_hit
_break_hit      db      0,0,0,0

; THE LAST BYTES OF THE IMAGE, so that wlink writes the BSS out as
; zeroes to reach them (the link orders class D32END after BSS).
D32END  segment dword public 'D32END'
        db      'D32END',0,0
D32END  ends

DGROUP  group   _TEXT, D32END

        end     start
