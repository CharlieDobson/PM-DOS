;=====================================================================
; D32CRT.INC - what the C programs' start-up stubs have in common.
;
; Every native C program is linked behind a small assembly module - its
; DOSINT.ASM, NETSTART.ASM or TOOLS\CSTART.ASM - that carries the D32
; header, clears the BSS, calls dos_entry() and holds the few things C
; cannot say: an interrupt with the registers in a REGS block, a write
; through a selector, a port.  Twenty-two of those modules had the same
; routines typed out, byte for byte; they are here once, as macros, and
; each module invokes the ones its program needs, in the order its code
; has always stood in - the order is the order of the bytes.
;
; MACROS ONLY: including this file assembles nothing.  Each module
; still says its own D32_HEAD line, its own D32STACK, and declares the
; data its handlers set (saved_esp always; crit_seen, _break_hit,
; _crit_hit and the rest where it uses the macro that names them).
;
;       REGS  +0 EAX  +4 EBX  +8 ECX  +12 EDX  +16 ESI  +20 EDI
;             +24 FLAGS (bit 0 on input: carry flag set before the INT)
;
; CHKDSK and LABEL keep a thunk macro of their own: their stubs also
; assemble without PMDOS.INC, for a build with no include path.
;=====================================================================

;---------------------------------------------------------------------
; D32C_START exitcode - the entry point: ES made equal to DS, the BSS
; cleared, dos_entry() called.  "exitcode" is what the program ends
; with if dos_entry() ever returns, which it does not.
;---------------------------------------------------------------------
D32C_START MACRO exitcode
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
        mov     eax,exitcode
        int     21h
        ENDM

;---------------------------------------------------------------------
; D32C_INT procname, intnum - void procname( REGS * ): the registers
; loaded from the block, the interrupt, and registers and flags stored
; back.  ESP is kept in saved_esp across the call: INT 21h's EXEC does
; not keep it.
;---------------------------------------------------------------------
D32C_INT MACRO  procname, intnum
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
        ENDM

;---------------------------------------------------------------------
; D32C_INT33 - void int33( REGS * ): the mouse driver, with the
; registers Microsoft's takes, whole.  No flags either way.
;---------------------------------------------------------------------
D32C_INT33 MACRO
_int33  proc    near
        push    ebp
        push    ebx
        push    esi
        push    edi
        mov     eax,[esp+20]            ; REGS *
        push    eax
        mov     ebx,[eax+4]
        mov     ecx,[eax+8]
        mov     edx,[eax+12]
        mov     esi,[eax+16]
        mov     edi,[eax+20]
        mov     eax,[eax]
        int     33h
        xchg    eax,[esp]               ; EAX = REGS *, [ESP] = result EAX
        mov     [eax+4],ebx
        mov     [eax+8],ecx
        mov     [eax+12],edx
        mov     [eax+16],esi
        mov     [eax+20],edi
        pop     ebx
        mov     [eax],ebx
        cld
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_int33  endp
        ENDM

;---------------------------------------------------------------------
; INT 23h, two ways.
;   D32C_BREAK_NONE - ^C is a key like any other: nothing happens.
;   D32C_BREAK_FLAG - _break_hit is set, and DOS carries on.
;---------------------------------------------------------------------
D32C_BREAK_NONE MACRO
_break_handler proc near
        iretd
_break_handler endp
        ENDM

D32C_BREAK_FLAG MACRO
_break_handler proc near
        mov     byte ptr ds:[_break_hit],1
        iretd
_break_handler endp
        ENDM

;---------------------------------------------------------------------
; INT 24h, three ways.  Each fails the call that met the error.
;   D32C_CRIT_SEEN - crit_seen is set
;   D32C_CRIT_TAKE - int crit_take( void ): 1 if one was failed since
;                    the last call.  Goes with D32C_CRIT_SEEN.
;   D32C_CRIT_HIT  - _crit_hit is set
;   D32C_CRIT_NOTE - what failed is written down (_crit_hits,
;                    _crit_drive, _crit_flags, _crit_code), and the
;                    rare error that may not be failed is ignored
;---------------------------------------------------------------------
D32C_CRIT_SEEN MACRO
_crit_handler proc near
        mov     byte ptr crit_seen,1
        mov     al,CERR_FAIL
        iretd
_crit_handler endp
        ENDM

D32C_CRIT_TAKE MACRO
_crit_take proc near
        xor     eax,eax
        xchg    al,byte ptr crit_seen
        ret
_crit_take endp
        ENDM

D32C_CRIT_HIT MACRO
_crit_handler proc near
        mov     byte ptr ds:[_crit_hit],1
        mov     al,CERR_FAIL
        iretd
_crit_handler endp
        ENDM

D32C_CRIT_NOTE MACRO
_crit_handler proc near
        inc     dword ptr ds:[_crit_hits]
        mov     byte ptr ds:[_crit_drive],al
        mov     byte ptr ds:[_crit_flags],ah
        mov     word ptr ds:[_crit_code],di
        mov     al,CERR_FAIL
        test    ah,CE_FAIL_OK
        jnz     crh_out
        test    ah,CE_IGNORE_OK
        jz      crh_out                 ; neither: fail, and the kernel decides
        mov     al,CERR_IGNORE
crh_out:
        iretd
_crit_handler endp
        ENDM

;---------------------------------------------------------------------
; THE FRAME BUFFER.  A graphics mode's video memory is not in the
; program's segment: the kernel answers a mode set with a selector for
; it, and a selector is something C's flat pointers cannot name.  ES
; holds it for the length of one string instruction and is put back,
; because the compiler's code takes ES to be DS.
;
;   D32C_VIDPUT  - void vid_put( unsigned long selector, unsigned long
;                  offset, const void *src, unsigned long len )
;   D32C_VIDFILL - void vid_fill( unsigned long selector, unsigned long
;                  offset, unsigned long value, unsigned long len )
;---------------------------------------------------------------------
D32C_VIDPUT MACRO
_vid_put proc   near
        push    esi
        push    edi
        push    es
        mov     eax,[esp+16]
        mov     edi,[esp+20]
        mov     esi,[esp+24]
        mov     ecx,[esp+28]
        mov     es,ax
        cld
        mov     edx,ecx
        shr     ecx,2
        rep     movsd
        mov     ecx,edx
        and     ecx,3
        rep     movsb
        pop     es
        pop     edi
        pop     esi
        ret
_vid_put endp
        ENDM

D32C_VIDFILL MACRO
_vid_fill proc  near
        push    edi
        push    es
        mov     eax,[esp+12]
        mov     edi,[esp+16]
        mov     edx,[esp+20]
        mov     ecx,[esp+24]
        mov     es,ax
        mov     al,dl
        cld
        rep     stosb
        pop     es
        pop     edi
        ret
_vid_fill endp
        ENDM

;---------------------------------------------------------------------
; THE PORTS.  At ring 3 an IN or an OUT goes to the hardware through
; the TSS's I/O bitmap (VM86.INC, v86_init), at the width it was
; written, except at the ports the kernel keeps: the A20 gate, the
; interrupt controllers, the timer and the DMA controllers.  Those
; fault, and the kernel carries them out a byte at a time.
;   D32C_PORTOUT  - void port_out( unsigned port, unsigned value )
;   D32C_PORTIN   - unsigned port_in( unsigned port )
;   D32C_PORTOUTW - void port_outw( unsigned port, unsigned value )
;   D32C_PORTINW  - unsigned port_inw( unsigned port )
; The last two are one word-wide access each, for a card that does
; not take a word register as two bytes.
;---------------------------------------------------------------------
D32C_PORTOUT MACRO
_port_out proc  near
        mov     edx,[esp+4]
        mov     eax,[esp+8]
        out     dx,al
        ret
_port_out endp
        ENDM

D32C_PORTIN MACRO
_port_in proc   near
        mov     edx,[esp+4]
        xor     eax,eax
        in      al,dx
        ret
_port_in endp
        ENDM

D32C_PORTOUTW MACRO
_port_outw proc near
        mov     edx,[esp+4]
        mov     eax,[esp+8]
        out     dx,ax
        ret
_port_outw endp
        ENDM

D32C_PORTINW MACRO
_port_inw proc  near
        mov     edx,[esp+4]
        xor     eax,eax
        in      ax,dx
        ret
_port_inw endp
        ENDM
