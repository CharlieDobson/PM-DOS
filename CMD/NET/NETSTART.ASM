;
; NETSTART.ASM - the start of a networking command written in C
;
; The same as TOOLS\CSTART.ASM (the D32 program header, ES made DS, the
; BSS cleared, dos_entry() called, and the INT 21h thunk), for the
; shipped network clients - FTP, TELNET, WGET, SNTP - which share it and
; CMD\NET\SOCKLIB.C.  It is first on each client's link line.
;
;       REGS  +0 EAX  +4 EBX  +8 ECX  +12 EDX  +16 ESI  +20 EDI
;             +24 FLAGS (bit 0 on input: carry flag set before the INT)
;
        .386p
        .model  flat

        include pmdos.inc
        include d32crt.inc
D32STACK        equ     10000h          ; a client's buffers live on it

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

D32END  segment dword public 'D32END'
        db      'D32END',0,0
D32END  ends

DGROUP  group   _TEXT, D32END

        end     start
