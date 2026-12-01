;
; DOSINT.ASM - entry point and the interrupt thunks for XARC.EXE.
; Open Watcom WASM.
;
; SCANDISK's startup: the D32 header first - so this module is FIRST on
; the link line - then make ES equal DS, clear the BSS and call
; dos_entry().  int21 and int33 load a REGS block into the registers,
; issue the interrupt and store the registers and flags back:
;
;       REGS  +0 EAX  +4 EBX  +8 ECX  +12 EDX  +16 ESI  +20 EDI
;             +24 FLAGS (bit 0 on input: carry flag set before the INT)
;
; THE STACK IS 128K, what the DOS build found it needed: the deepest
; chain - an extraction inside a dialog inside the menu, down through a
; RAR solid stream's sink - has frames of ten kilobytes.  The kernel
; wants the image, the BSS and this stack inside the 512K slot a
; program starts with; only the heap grows past it (48h).
;
; A CRITICAL ERROR IS FAILED AND WRITTEN DOWN.  The handler cannot put a
; box up - it runs inside the kernel's call, part way through it - so it
; notes the drive (AL), the error (DI) and whether it was a write (bit 0
; of AH), answers "fail", and the call comes back with an error.  The
; program then asks about it (UI.C: "No disk in drive A:", Retry or
; Cancel) and makes the call again for Retry.  Only the text screen
; installs it: the command-line forms keep the shell's prompt, which is
; what a batch file expects.
;
; THE GRAPHICS SCREEN IS WRITTEN HERE.  A graphics mode's video memory is
; not in the program's segment: the kernel answers a mode set with a
; selector for it (21h/F1h AL=1Fh), which C's flat pointers cannot name.
; vid_put loads it into ES for the length of one string instruction and
; puts ES back, because the compiler's code takes ES to be DS.  The
; ports are here too: IN and OUT fault at ring 3 and the kernel carries
; them out, a byte at a time.
;
        .386p
        .model  flat

        include pmdos.inc
        include d32crt.inc
D32STACK        equ     20000h

        extrn   _dos_entry:near
        extrn   _edata:byte
        extrn   _end:byte

        .code

        D32_HEAD SLOT_IMAGE,<OFFSET start>,0,D32STACK

        D32C_START 4CFFh   ; not reached: exit() ends us

        public  _int21
        D32C_INT _int21, 21h

; The same for INT 33h, the mouse: a native program reaches the driver
; with the registers Microsoft's takes, whole, and a pointer in EDX
        public  _int33
        D32C_INT33

; INT 23h: note the break and let the kernel carry on
        public  _break_handler
        D32C_BREAK_FLAG

; INT 24h: write down what failed, and fail the call that met it - or
; ignore it, for the rare error that may not be failed
        public  _crit_handler
        D32C_CRIT_NOTE

; void vid_put( unsigned long selector, unsigned long offset,
;               const void *src, unsigned long len )
; "len" bytes from the program's memory to the frame buffer.
        public  _vid_put
        D32C_VIDPUT

; void port_out( uint16_t port, uint8_t value ) - one byte
        public  _port_out
        D32C_PORTOUT

; unsigned port_in( unsigned port ) - one byte
        public  _port_in
        D32C_PORTIN

        .data
saved_esp       dd      0
        public  _break_hit
        public  _crit_hits
        public  _crit_drive
        public  _crit_flags
        public  _crit_code
_crit_hits      dd      0
_crit_code      dw      0
_break_hit      db      0
_crit_drive     db      0
_crit_flags     db      0
                db      0,0,0

; THE LAST BYTES OF THE IMAGE, so that wlink writes the BSS out as
; zeroes to reach them (the link orders class D32END after BSS) and the
; kernel's 48h heap starts past it.
D32END  segment dword public 'D32END'
        db      'D32END',0,0
D32END  ends

DGROUP  group   _TEXT, D32END

        end     start
