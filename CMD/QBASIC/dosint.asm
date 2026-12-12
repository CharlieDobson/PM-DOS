;
; DOSINT.ASM - entry point, the interrupt thunks and the few things C
; cannot say, for QBASIC.EXE.  Open Watcom WASM, -dD32.
;
; EDIT's startup (see EDIT\DOSINT.ASM): the D32 header first - so this
; module is FIRST on the link line - then make ES equal DS, clear the
; BSS and call dos_entry().  int21 and int33 load a REGS block into the
; registers, issue the interrupt and store the registers and flags
; back:
;
;       REGS  +0 EAX  +4 EBX  +8 ECX  +12 EDX  +16 ESI  +20 EDI
;             +24 FLAGS (bit 0 on input: carry flag set before the INT)
;
; THE FRAME BUFFER AND THE PORTS are DOSSHELL's way (see its DOSINT.ASM):
; a graphics mode's video memory is reached through the selector the
; kernel hands out, loaded into ES for one string instruction; IN and
; OUT fault at ring 3 and the kernel carries them out a byte at a time.
; INP and OUT in a BASIC program come here too.
;
; ^C AND CTRL+BREAK are keys here, as in EDIT: the kernel's console
; hands Ctrl+Break over as key 0003h, and the interpreter stops the
; program it is running when it reads one.  INT 23h only IRETs.
;
        .386p
        .model  flat

        include pmdos.inc
        include d32crt.inc
D32STACK        equ     10000h          ; 64K: the compiler's expressions
                                        ; and statements nest

        extrn   _dos_entry:near
        extrn   _edata:byte
        extrn   _end:byte

        .code

        D32_HEAD SLOT_IMAGE,<OFFSET start>,0,D32STACK

        D32C_START 4CFFh   ; not reached: sys_exit() ends us

        public  _int21
        D32C_INT _int21, 21h

; The same for INT 33h, the mouse: a native program reaches the driver
; with the registers Microsoft's takes, whole, and a pointer in EDX
        public  _int33
        D32C_INT33

; INT 23h: nothing to do - ^C and Ctrl+Break are read as keys
        public  _break_handler
        D32C_BREAK_NONE

; INT 24h: a drive that will not answer is failed and written down, never
; the shell's "Abort, Retry, Fail?" over the editor or a program's screen.
; SYS_D32.C's sys_crit_error and sys_crit_since read what was written:
; the IDE asks Retry or Cancel in a box of its own, a running program
; gets QBasic's error.
        public  _crit_handler
        D32C_CRIT_NOTE

; void vid_put( unsigned long selector, unsigned long offset,
;               const void *src, unsigned long len )
; "len" bytes from the program's memory to the frame buffer.
        public  _vid_put
        D32C_VIDPUT

; void port_out( unsigned port, unsigned value ) - one byte
        public  _port_out
        D32C_PORTOUT

; unsigned port_in( unsigned port ) - one byte
        public  _port_in
        D32C_PORTIN

        .data
saved_esp       dd      0
        public  _crit_hits
        public  _crit_drive
        public  _crit_flags
        public  _crit_code
_crit_hits      dd      0               ; critical errors failed so far
_crit_code      dw      0               ; the last one's: DI, AL and AH
_crit_drive     db      0
_crit_flags     db      0

; THE LAST BYTES OF THE IMAGE, so that wlink writes the BSS out as
; zeroes to reach them (the link orders class D32END after BSS) and the
; kernel's 48h heap starts past it.  d32_tail is the first byte past
; the image: the kernel loads the whole file, so in QBRUN.EXE the
; program Make EXE File put behind the image is there.
D32END  segment dword public 'D32END'
        db      'D32END',0,0
        public  _d32_tail
_d32_tail       label   byte
D32END  ends

DGROUP  group   _TEXT, D32END

        end     start
