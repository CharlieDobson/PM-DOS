;
; CSTART.ASM - the start of a TEST written in C: the D32 header, the
; BSS cleared, dos_entry() called, and the INT 21h thunk.  Open Watcom
; WASM.
;
; What CMD\FC\DOSINT.ASM is for FC.EXE, for a test in TOOLS\ whose body
; is C (NICTEST.C is the first): the D32 header first - so this module
; is FIRST on the link line - then make ES equal DS, clear the BSS and
; call dos_entry().  The thunk loads a REGS block into the registers,
; issues the interrupt and stores the registers and flags back:
;
;       REGS  +0 EAX  +4 EBX  +8 ECX  +12 EDX  +16 ESI  +20 EDI
;             +24 FLAGS (bit 0 on input: carry flag set before the INT)
;
; Linked as FC is: file cstart.obj,<test>.obj, order clname CODE clname
; DATA clname BSS clname D32END, option offset=0x2000.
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

        D32C_START 4C00h   ; dos_entry came back: errorlevel 0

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
