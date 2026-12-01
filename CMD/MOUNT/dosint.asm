;
; DOSINT.ASM - entry point and the INT 21h thunk for MOUNT.EXE, the
; PM-DOS native MOUNT.  Open Watcom WASM, -dD32.
;
; The program links no C runtime, so this is its whole startup: make
; ES equal DS (flat model code assumes it), clear the BSS and call
; dos_entry().  The thunk loads a REGS block into the registers, issues
; the interrupt and stores the registers and flags back:
;
;       REGS  +0 EAX  +4 EBX  +8 ECX  +12 EDX  +16 ESI  +20 EDI
;             +24 FLAGS (bit 0 on input: carry flag set before the INT)
;
; DELTREE's, which is XCOPY's (see LABEL\DOSINT.ASM for why the image
; is one group and why it ends with D32END): the kernel loads the file
; whole at slot offset 2000h, so this module is FIRST on the link line
; and the header is the first thing in it.
;
; THERE IS NO ^C HANDLER.  The kernel's own ends the program.  A break
; while a loaded image is being saved leaves the drive mounted with its
; changes, so MOUNT /U can be run again and writes the whole file anew.
;
        .386p
        .model  flat

        include pmdos.inc
        include d32crt.inc
D32STACK        equ     8000h           ; inflate and deflate keep their
                                        ; tables on the heap, not here

        extrn   _dos_entry:near
        extrn   _edata:byte
        extrn   _end:byte

        .code

        D32_HEAD SLOT_IMAGE,<OFFSET start>,0,D32STACK

        D32C_START 4CFFh   ; not reached: sys_exit() ends us

        public  _int21
        D32C_INT _int21, 21h

        .data
saved_esp       dd      0

; THE LAST BYTES OF THE IMAGE, so that wlink writes the BSS out as
; zeroes to reach them (the link orders class D32END after BSS).
D32END  segment dword public 'D32END'
        db      'D32END',0,0
D32END  ends

DGROUP  group   _TEXT, D32END

        end     start
