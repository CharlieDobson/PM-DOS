;
; DOSINT.ASM - entry point, the INT 21h thunk and port I/O for MODE.EXE,
; the PM-DOS native MODE.  Open Watcom WASM, -dD32.
;
; The program links no C runtime, so this is its whole startup: make
; ES equal DS (flat model code assumes it), clear the BSS and call
; dos_entry().  The thunk loads a REGS block into the registers, issues
; the interrupt and stores the registers and flags back:
;
;       REGS  +0 EAX  +4 EBX  +8 ECX  +12 EDX  +16 ESI  +20 EDI
;             +24 FLAGS (bit 0 on input: carry flag set before the INT)
;
; The same D32 layout as TREE's and XCOPY's (see LABEL\DOSINT.ASM for
; why the image is one group and why it ends with D32END): the kernel
; loads the file whole at slot offset 2000h, so this module is FIRST on
; the link line and the header is the first thing in it.
;
; PORT I/O.  A native program runs at IOPL 0, so IN and OUT fault and
; the kernel does them for it (pm3_fault, IO\VM86.INC) - every port but
; the A20 gate's goes to the hardware.  MODE writes a serial port's
; registers and a CGA's CRT controller that way, as MS-DOS's MODE did
; with the same instructions.
;
; No ^C handler: MODE does one thing and ends, and the kernel's INT 23h
; ends it between two calls as well as anywhere.
;
        .386p
        .model  flat

        include pmdos.inc
        include d32crt.inc
D32STACK        equ     4000h

        extrn   _dos_entry:near
        extrn   _edata:byte
        extrn   _end:byte

        .code

        D32_HEAD SLOT_IMAGE,<OFFSET start>,0,D32STACK

        D32C_START 4CFFh   ; not reached: sys_exit() ends us

        public  _int21
        D32C_INT _int21, 21h

; void port_out( u32 port, u32 value ) - one byte
        public  _port_out
        D32C_PORTOUT

        .data
saved_esp       dd      0

; THE LAST BYTES OF THE IMAGE, so that wlink writes the BSS out as
; zeroes to reach them (the link orders class D32END after BSS).
D32END  segment dword public 'D32END'
        db      'D32END',0,0
D32END  ends

DGROUP  group   _TEXT, D32END

        end     start
