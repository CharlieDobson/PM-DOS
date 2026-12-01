;
; DOSINT.ASM - entry point and the INT 21h thunk for FC.EXE, the PM-DOS
; native FC.  Open Watcom WASM.
;
; LABEL's startup with only the one thunk FC needs (see LABEL\DOSINT.ASM
; for the reasoning): the D32 header first - so this module is FIRST on
; the link line - then make ES equal DS, clear the BSS and call
; dos_entry().  The thunk loads a REGS block into the registers, issues
; the interrupt and stores the registers and flags back:
;
;       REGS  +0 EAX  +4 EBX  +8 ECX  +12 EDX  +16 ESI  +20 EDI
;             +24 FLAGS (bit 0 on input: carry flag set before the INT)
;
        .386p
        .model  flat

        include pmdos.inc
        include d32crt.inc
D32STACK        equ     8000h           ; no recursion worth the name

        extrn   _dos_entry:near
        extrn   _edata:byte
        extrn   _end:byte

        .code

        D32_HEAD SLOT_IMAGE,<OFFSET start>,0,D32STACK

        D32C_START 4CFFh   ; not reached: fc_exit() ends us

        public  _int21
        D32C_INT _int21, 21h

        .data
saved_esp       dd      0

; THE LAST BYTES OF THE IMAGE, so that wlink writes the BSS out as
; zeroes to reach them (the link orders class D32END after BSS) and the
; kernel's 48h heap starts past it.
D32END  segment dword public 'D32END'
        db      'D32END',0,0
D32END  ends

DGROUP  group   _TEXT, D32END

        end     start
