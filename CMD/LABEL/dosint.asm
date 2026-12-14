;
; DOSINT.ASM - entry point and software interrupt thunk of LABEL.EXE,
; the PM-DOS native program.  Open Watcom WASM.
;
; The program links no C runtime, so this is its whole startup: make
; ES equal DS (flat model code assumes it), clear the BSS and call
; dos_entry().  The thunk loads a REGS block into the registers, issues
; the interrupt and stores the registers and flags back:
;
;       REGS  +0 EAX  +4 EBX  +8 ECX  +12 EDX  +16 ESI  +20 EDI
;             +24 FLAGS (bit 0 on input: carry flag set before the INT)
;
; ESP is saved in memory around the INT, so a handler that leaves the
; flags on the stack does no harm.
;
; It is the start of LABEL.EXE, a D32 image: the kernel loads the file
; whole at slot offset 2000h and enters at the offset the header names,
; so this module has to be FIRST on the link line and the header has to
; be the first thing in it.  There is no STACK segment - PM-DOS puts the
; stack at the top of the slot and sizes it from the header.  The BSS is
; written out as zeros to reach D32END at the bottom, and D32BIND /T cuts
; them off the file again into the header's BSS field.
;
        .386p
        .model  flat

        include pmdos.inc
D32STACK        equ     8000h           ; no recursion, 130-byte buffers

        extrn   _dos_entry:near
        extrn   _edata:byte
        extrn   _end:byte

        .code

        D32_HEAD SLOT_IMAGE,<OFFSET start>,0,D32STACK

start:
        push    ds
        pop     es
        cld
        mov     edi,offset _edata
        mov     ecx,offset _end
        sub     ecx,edi
        xor     eax,eax
        rep     stosb
        call    _dos_entry
        mov     eax,4CFFh               ; not reached: sys_exit() ends us
        int     21h

INTCALL macro   procname, intnum
        public  procname
procname proc   near
        push    ebp
        push    ebx
        push    esi
        push    edi
        mov     eax,[esp+20]            ; REGS *
        push    eax
        mov     saved_esp,esp
        mov     ebx,[eax+4]
        mov     ecx,[eax+8]
        mov     edx,[eax+12]
        mov     esi,[eax+16]
        mov     edi,[eax+20]
        bt      dword ptr [eax+24],0    ; CF = requested carry
        mov     eax,[eax]
        int     intnum
        mov     esp,saved_esp
        xchg    eax,[esp]               ; EAX = REGS *, [ESP] = result EAX
        mov     [eax+4],ebx
        mov     [eax+8],ecx
        mov     [eax+12],edx
        mov     [eax+16],esi
        mov     [eax+20],edi
        pushfd
        pop     ebx
        mov     [eax+24],ebx
        pop     ebx
        mov     [eax],ebx
        cld
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
procname endp
        endm

        INTCALL _int21, 21h

        .data
saved_esp       dd      0

; THE LAST BYTES OF THE IMAGE, and they are here to be last: wlink's raw
; output ends at the last byte anything INITIALISED, so without them the
; BSS would not be in the file at all and the kernel would build its
; 48h heap on top of it.  The link orders class D32END after BSS, which
; makes wlink write the BSS out as zeroes to reach this.
D32END  segment dword public 'D32END'
        db      'D32END',0,0
D32END  ends

; AND THE WHOLE IMAGE IS ONE GROUP, which is not a formality.  wlink's
; raw writer keeps the gaps between segments INSIDE a group but writes
; one group straight after another - so with the code in a group of its
; own, the alignment padding between the end of _TEXT and the start of
; the data was simply left out, and every string and table in the file
; sat a few bytes short of the address the code used for it.
DGROUP  group   _TEXT, D32END

        end     start
