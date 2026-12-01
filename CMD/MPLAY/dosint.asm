;
; DOSINT.ASM - entry point, the interrupt thunks and the few things C
; cannot say, for PMWRITE.EXE, the PM-DOS word processor.  Open Watcom
; WASM and MASM 6.1x.
;
; DOSSHELL's startup (see DOSSHELL\DOSINT.ASM): the D32 header first -
; so this module is FIRST on the link line - then make ES equal DS,
; clear the BSS and call dos_entry().  int21 and int33 load a REGS block
; into the registers, issue the interrupt and store the registers and
; flags back:
;
;       REGS  +0 EAX  +4 EBX  +8 ECX  +12 EDX  +16 ESI  +20 EDI
;             +24 FLAGS (bit 0 on input: carry flag set before the INT)
;
; THE FRAME BUFFER IS WRITTEN HERE.  A graphics mode's video memory is
; not in the program's segment: the kernel answers a mode set with a
; selector for it (21h/F1h AL=1Fh), and a selector is something C's
; flat pointers cannot name.  vid_put loads it into ES for
; the length of one string instruction and put ES back, because the
; compiler's code takes ES to be DS.
;
; THE PORTS ARE READ AND WRITTEN HERE TOO.  IN and OUT fault at ring 3
; and the kernel carries them out, a byte at a time; the planar modes
; need the sequencer's map mask once for each plane of a picture, and
; the timer chip's counter is read for a clock finer than a tick.
;
; THE STACK IS 64K.  A document is laid out and a page drawn by routines
; that call themselves (a table in a table, a PDF's forms), and the
; image, the BSS and the stack together have to fit the 512K a program
; starts with - only the heap grows past that.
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

        D32C_START 4CFFh   ; not reached: sys_exit() ends us

        public  _int21
        D32C_INT _int21, 21h

; The same for INT 33h, the mouse: a native program reaches the driver
; with the registers Microsoft's takes, whole, and a pointer in EDX
        public  _int33
        D32C_INT33

; INT 23h: ^C is a key here, as it is in EDIT - a document that has not
; been saved is not thrown away by a slip of the hand
        public  _break_handler
        D32C_BREAK_NONE

; INT 24h: a drive that will not answer is failed, and the program says
; so in a box of its own.  A diskette drive with nothing in the drive
; is the usual one.
        public  _crit_handler
        D32C_CRIT_SEEN

; int crit_take( void ) - 1 if a critical error was failed since the
; last call
        public  _crit_take
        D32C_CRIT_TAKE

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
crit_seen       db      0

; THE LAST BYTES OF THE IMAGE, so that wlink writes the BSS out as
; zeroes to reach them (the link orders class D32END after BSS) and the
; kernel's 48h heap starts past it.
D32END  segment dword public 'D32END'
        db      'D32END',0,0
D32END  ends

DGROUP  group   _TEXT, D32END

        end     start
