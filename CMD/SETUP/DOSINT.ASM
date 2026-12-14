;
; DOSINT.ASM - entry point and the interrupt thunks for SETUP.EXE's
; 32-bit half.  Open Watcom WASM and MASM 6.1x.
;
; SCANDISK's startup (see SCANDISK\DOSINT.ASM): the D32 header first -
; so this module is FIRST on the link line - then make ES equal DS,
; clear the BSS and call dos_entry().  int21 loads a REGS block into the
; registers, issues the interrupt and stores the registers and flags
; back:
;
;       REGS  +0 EAX  +4 EBX  +8 ECX  +12 EDX  +16 ESI  +20 EDI
;             +24 FLAGS (bit 0 on input: carry flag set before the INT)
;
; A CRITICAL ERROR IS FAILED, and remembered: Setup asks about an empty
; diskette drive itself, with its own box, as 6.22 Setup did.
;
        .386p
        .model  flat

        include pmdos.inc
        include d32crt.inc
D32STACK        equ     10000h

        extrn   _dos_entry:near
        extrn   _edata:byte
        extrn   _end:byte

        .code

        D32_HEAD SLOT_IMAGE,<OFFSET start>,0,D32STACK

        D32C_START 4CFFh   ; not reached: plat_exit() ends us

        public  _int21
        D32C_INT _int21, 21h

; INT 24h: fail the call that met the error, and remember there was one
        public  _crit_handler
        D32C_CRIT_HIT

; INT 23h: Setup is not stopped by Ctrl+C - F3 is the way out
        public  _break_handler
        D32C_BREAK_NONE

        .data
saved_esp       dd      0
        public  _crit_hit
_crit_hit       db      0,0,0,0

; THE LAST BYTES OF THE IMAGE, so that wlink writes the BSS out as
; zeroes to reach them (the link orders class D32END after BSS) and the
; kernel's 48h heap starts past it.
D32END  segment dword public 'D32END'
        db      'D32END',0,0
D32END  ends

DGROUP  group   _TEXT, D32END

; start (D32C_START) is the entry point, as in the other programs: the
; link's "option eliminate" keeps what is reached from it and no more.
        end     start
