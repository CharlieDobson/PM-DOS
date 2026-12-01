;=====================================================================
; TQPUT.INC - the helpers the test programs have in common.
;
; Ninety-odd tests in this folder each carried their own puts, putc,
; hex and decimal printers, crlf, ok/bad/good verdicts and tally.  The
; copies had settled into a few versions apiece - the same text in a
; dozen or forty files - and each version that three or more tests
; share is here once, as a macro.  A test invokes the macro where its
; routine stood, so its code is in the same order and the program the
; same bytes; a test whose routine is a version of its own keeps it.
;
; MACROS ONLY: including this file assembles nothing.  Each macro makes
; the routine and its label.  The data a routine names - msg_ok, fails,
; resptr, outh and the rest - is the test's own, as it was.
;
; THE FALL-THROUGH IS KEPT.  TQ_PUT8, TQ_PUT4 and TQ_PUT2_FALL end
; without a RET and run into the next printer down, as the routines
; they stand for did; the test invokes them in that order.
;
; Register parameters say which width a 16-bit or a 32-bit test uses
; (ax or eax, dx or edx, bx or ebx).  "entry" is the routine's label.
;=====================================================================

;--- puts: DS:DX (or EDX) -> a '$'-ended text, through 21h/09h -------
TQ_PUTS MACRO   reg
puts:
        push    reg
        mov     ah,09h
        int     21h
        pop     reg
        ret
        ENDM

;--- ...for a test whose DS is not its own when it prints
TQ_PUTS_CS MACRO
puts:
        push    ax
        push    ds
        push    cs
        pop     ds
        mov     ah,09h
        int     21h
        pop     ds
        pop     ax
        ret
        ENDM

;--- ...for a DPMI client, whose 09h takes all of EDX
TQ_PUTS_DPMI MACRO
puts:
        push    ax
        movzx   edx,dx
        mov     ah,09h
        int     21h
        pop     ax
        ret
        ENDM

;--- putc: DL, through 21h/02h ----------------------------------------
TQ_PUTC MACRO
putc:
        push    ax
        push    dx
        mov     ah,02h
        int     21h
        pop     dx
        pop     ax
        ret
        ENDM

TQ_PUTC_EAX MACRO
putc:
        push    eax
        mov     ah,02h
        int     21h
        pop     eax
        ret
        ENDM

;--- ...through handle [outh], one byte at onech
TQ_PUTC_OUTH MACRO
putc:
        push    ax
        push    bx
        push    cx
        push    dx
        mov     [onech],dl
        mov     dx,OFFSET onech
        mov     cx,1
        mov     bx,[outh]
        mov     ah,40h
        int     21h
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret
        ENDM

;--- say: DS:DX -> a '$'-ended text, written to handle [outh] ----------
TQ_SAY_OUTH MACRO
say:
        push    ax
        push    bx
        push    cx
        push    di
        push    es
        push    ds
        pop     es
        mov     di,dx
        mov     al,'$'
        mov     cx,0FFFFh
        cld
        repne   scasb
        mov     cx,di
        sub     cx,dx
        dec     cx
        mov     bx,[outh]
        mov     ah,40h
        int     21h
        pop     es
        pop     di
        pop     cx
        pop     bx
        pop     ax
        ret
        ENDM

;--- hex: put8 EAX, put4 AX, put2 AL, put1 AL's low four bits ---------
TQ_PUT8 MACRO                           ; and into put4
put8:
        push    eax
        shr     eax,16
        call    put4
        pop     eax
        ENDM

TQ_PUT4 MACRO                           ; and into put2
put4:
        push    ax
        mov     al,ah
        call    put2
        pop     ax
        ENDM

TQ_PUT4_CALL MACRO
put4:
        push    ax
        mov     al,ah
        call    put2
        pop     ax
        call    put2
        ret
        ENDM

TQ_PUT2 MACRO
put2:
        push    ax
        shr     al,4
        call    put1
        pop     ax
        push    ax
        and     al,0Fh
        call    put1
        pop     ax
        ret
        ENDM

TQ_PUT2_FALL MACRO                      ; and into put1, for the low digit
put2:
        push    ax
        shr     al,4
        call    put1
        pop     ax
        ENDM

;--- put1 keeping nothing, keeping DX, keeping AX
TQ_PUT1 MACRO
put1:
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     tqx_p1
        add     al,7
tqx_p1:
        mov     dl,al
        call    putc
        ret
        ENDM

TQ_PUT1_DX MACRO
put1:
        push    dx
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     tqx_p1
        add     al,7
tqx_p1:
        mov     dl,al
        call    putc
        pop     dx
        ret
        ENDM

TQ_PUT1_AX MACRO
put1:
        push    ax
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     tqx_p1
        add     al,7
tqx_p1:
        mov     dl,al
        call    putc
        pop     ax
        ret
        ENDM

;--- ...for an AL that is a digit already, through 21h/02h
TQ_PUT1_INT MACRO
put1:
        add     al,'0'
        cmp     al,'9'
        jbe     tqx_p1
        add     al,7
tqx_p1:
        mov     dl,al
        push    ax
        mov     ah,02h
        int     21h
        pop     ax
        ret
        ENDM

;--- decimal: putdec AX or EAX, put2d AL, no padding ------------------
TQ_PUTDEC MACRO
putdec:
        push    ax
        push    bx
        push    cx
        push    dx
        mov     bx,10
        xor     cx,cx
tqx_dd:
        xor     dx,dx
        div     bx
        push    dx
        inc     cx
        or      ax,ax
        jnz     tqx_dd
tqx_do:
        pop     dx
        add     dl,'0'
        mov     ah,02h
        int     21h
        loop    tqx_do
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret
        ENDM

TQ_PUTDEC_EAX MACRO
putdec:
        pushad
        mov     ecx,10
        xor     ebx,ebx
tqx_dd:
        xor     edx,edx
        div     ecx
        push    edx
        inc     ebx
        or      eax,eax
        jnz     tqx_dd
tqx_do:
        pop     edx
        add     dl,'0'
        mov     ah,02h
        int     21h
        dec     ebx
        jnz     tqx_do
        popad
        ret
        ENDM

TQ_PUT2D MACRO
put2d:
        push    ax
        push    bx
        push    cx
        push    dx
        movzx   ax,al
        mov     bx,10
        xor     cx,cx
tqx_2d:
        xor     dx,dx
        div     bx
        push    dx
        inc     cx
        or      ax,ax
        jnz     tqx_2d
tqx_2o:
        pop     ax
        add     al,'0'
        mov     dl,al
        call    putc
        loop    tqx_2o
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret
        ENDM

;--- a new line, two ways that take no message ------------------------
TQ_CRLF_INT MACRO
crlf:
        mov     dl,13
        mov     ah,02h
        int     21h
        mov     dl,10
        mov     ah,02h
        int     21h
        ret
        ENDM

TQ_CRLF_PUTC MACRO
crlf:
        push    dx
        mov     dl,13
        call    putc
        mov     dl,10
        call    putc
        pop     dx
        ret
        ENDM

;--- entry: one fixed message through a printer, the register kept ----
;--- (ok, good and crlf in their commonest forms)
TQ_SAYMSG MACRO entry, reg, msg, printer
entry:
        push    reg
        mov     reg,OFFSET msg
        call    printer
        pop     reg
        ret
        ENDM

;--- entry: a fixed message and then the caller's own, both by puts
TQ_SAYMSG2 MACRO entry, msg
entry:
        push    dx
        mov     dx,OFFSET msg
        call    puts
        pop     dx
        call    puts
        ret
        ENDM

;--- ...and a failure counted in [nfail]
TQ_FAIL_COUNT MACRO
fail:
        push    dx
        mov     dx,OFFSET m_fail
        call    puts
        pop     dx
        call    puts
        inc     word ptr [nfail]
        ret
        ENDM

;--- the verdicts -----------------------------------------------------
TQ_BAD  MACRO
bad:
        push    dx
        mov     dx,OFFSET msg_bad
        call    puts
        inc     byte ptr [fails]
        pop     dx
        ret
        ENDM

;--- ...with the failure counted after the message, in [counter]
TQ_BAD_AFTER MACRO msg, printer, counter
bad:
        push    dx
        mov     dx,OFFSET msg
        call    printer
        pop     dx
        inc     byte ptr [counter]
        ret
        ENDM

;--- ...and an 'X' or a '.' into the row of results first
TQ_BAD_TALLY MACRO reg
bad:
        push    reg
        mov     dl,'X'
        call    tally
        mov     reg,OFFSET msg_bad
        call    puts
        inc     byte ptr [fails]
        pop     reg
        ret
        ENDM

TQ_GOOD_TALLY MACRO reg
good:
        push    reg
        mov     dl,'.'
        call    tally
        mov     reg,OFFSET msg_ok
        call    puts
        pop     reg
        ret
        ENDM

;--- tally: DL onto the '$'-ended row at [resptr] (reg: bx or ebx)
TQ_TALLY MACRO  reg
tally:
        push    reg
        mov     reg,[resptr]
        mov     [reg],dl
        inc     reg
        mov     byte ptr [reg],'$'
        mov     [resptr],reg
        pop     reg
        ret
        ENDM

;--- say_ok / say_fail: the verdict, then the caller's text, by 09h ----
TQ_SAY_OK MACRO
say_ok:
        push    dx
        mov     dx,OFFSET msg_ok
        mov     ah,09h
        int     21h
        pop     dx
        mov     ah,09h
        int     21h
        ret
        ENDM

TQ_SAY_FAIL MACRO
say_fail:
        mov     byte ptr [failed],1
        push    dx
        mov     dx,OFFSET msg_fail
        mov     ah,09h
        int     21h
        pop     dx
        mov     ah,09h
        int     21h
        ret
        ENDM

;--- the CMOS clock: rtcget AL = register -> AL; rtcput AH into it -----
TQ_RTCGET MACRO
rtcget:
        out     rtc_index,al
        jmp     short $+2
        in      al,rtc_data
        ret
        ENDM

TQ_RTCPUT MACRO
rtcput:
        out     rtc_index,al
        jmp     short $+2
        mov     al,ah
        out     rtc_data,al
        ret
        ENDM

;--- ownpath: DS:DX -> this program's path, copied out of the
;--- environment into pathbuf, which is "size" bytes.  CF if there is no
;--- environment, if it has no path, or if the path will not fit -
;--- which is not this program's path either.  AL, CX, SI, DI are used.
TQ_OWNPATH MACRO size
ownpath:
        push    es
        mov     cx,word ptr ds:[2Ch]
        jcxz    tqx_on                  ; no environment at all
        mov     es,cx
        xor     di,di
        mov     cx,8000h
        xor     al,al
        cld
tqx_ov:
        cmp     byte ptr es:[di],0
        je      tqx_oe
        repne   scasb
        jmp     short tqx_ov
tqx_oe:
        inc     di
        cmp     word ptr es:[di],1
        jb      tqx_on
        add     di,2
        mov     si,OFFSET pathbuf
        mov     cx,size - 1             ; and room for the NUL
tqx_oc:
        mov     al,es:[di]
        mov     [si],al
        inc     di
        inc     si
        or      al,al
        jz      tqx_od
        loop    tqx_oc
        mov     byte ptr [si],0         ; pathbuf's last byte is its NUL
        cmp     byte ptr es:[di],0
        jne     tqx_on                  ; and more to come: too long, no path
tqx_od:
        pop     es
        mov     dx,OFFSET pathbuf
        clc
        ret
tqx_on:
        pop     es
        stc
        ret
        ENDM

;--- find_self: this program's own path, out of the end of its
;--- environment, into self, which is "size" bytes: as much as fits, and
;--- its NUL.  With no environment, self is empty.  AX, CX, SI, DI used.
TQ_FIND_SELF MACRO size
find_self:
        push    ds
        mov     ax,word ptr ds:[2Ch]
        or      ax,ax
        jz      tqx_fn                  ; no environment: no path
        mov     ds,ax
        xor     si,si
tqx_fv:
        cmp     byte ptr [si],0
        je      tqx_fe
tqx_fs:
        lodsb
        or      al,al
        jnz     tqx_fs
        jmp     short tqx_fv
tqx_fe:
        add     si,3                    ; the NUL and the string count
        mov     di,OFFSET self
        mov     cx,size - 1             ; and no further than self holds
tqx_fc:
        lodsb
        mov     byte ptr cs:[di],al
        inc     di
        or      al,al
        jz      tqx_fd
        loop    tqx_fc
        mov     byte ptr cs:[di],0
tqx_fd:
        pop     ds
        ret
tqx_fn:
        pop     ds
        mov     byte ptr cs:[self],0
        ret
        ENDM

;--- waitt: AX ticks of the BIOS count; CF if the clock stands still ---
TQ_WAITT MACRO
waitt:
        push    bx
        push    dx
        push    es
        push    ecx
        mov     bx,40h
        mov     es,bx
        mov     dx,ax
tqx_wt:
        or      dx,dx
        jz      tqx_wd
        mov     bx,es:[6Ch]
        mov     ecx,08000000h
tqx_ws:
        cmp     bx,es:[6Ch]
        jne     tqx_wn
        dec     ecx
        jnz     tqx_ws
        pop     ecx
        pop     es
        pop     dx
        pop     bx
        stc
        ret
tqx_wn:
        dec     dx
        jmp     short tqx_wt
tqx_wd:
        pop     ecx
        pop     es
        pop     dx
        pop     bx
        clc
        ret
        ENDM

;--- the end of a test, which it jumps to: "Result:", the row of results
;--- and a new line, then msg_pass and 4C00h, or msg_fail and 4C01h when
;--- [fails] is not zero.  reg is dx or edx.
TQ_WRAPUP MACRO entry, reg              ; block: jumped to, not called
entry:
        mov     reg,OFFSET msg_res
        call    puts
        mov     reg,OFFSET results
        call    puts
        mov     reg,OFFSET msg_crlf
        call    puts
        cmp     byte ptr [fails],0
        jne     tqx_wf
        mov     reg,OFFSET msg_pass
        call    puts
        mov     ax,4C00h
        int     21h
tqx_wf:
        mov     reg,OFFSET msg_fail
        call    puts
        mov     ax,4C01h
        int     21h
        ENDM

;=====================================================================
; ROUTINES TWO TESTS SHARE.  Each is the routine as the two tests had
; it, word for word, with its local labels numbered.
;=====================================================================
;--- phex2: AL as two hex digits, through putc
TQ_PHEX2 MACRO
phex2:
        push    ecx
        mov     ecx,2
        shl     eax,24
tqx_100:
        push    edx
tqx_101:
        rol     eax,4
        mov     dl,al
        and     dl,0Fh
        add     dl,'0'
        cmp     dl,'9'
        jbe     tqx_102
        add     dl,7
tqx_102:
        call    putc
        dec     ecx
        jnz     tqx_101
        pop     edx
        pop     ecx
        ret
        ENDM

;--- putc: AL, through 21h/02h
TQ_PUTC_AL MACRO
putc:
        push    ax
        push    dx
        mov     dl,al
        mov     ah,02h
        int     21h
        pop     dx
        pop     ax
        ret
        ENDM

;--- putdec: EAX in decimal, built in numbuf and said by 09h
TQ_PUTDEC_BUF MACRO
putdec:
        pushad
        mov     edi,OFFSET numbuf + 11
        mov     byte ptr [edi],'$'
        mov     ecx,10
tqx_103:
        xor     edx,edx
        div     ecx
        add     dl,'0'
        dec     edi
        mov     [edi],dl
        or      eax,eax
        jnz     tqx_103
        mov     edx,edi
        mov     ah,09h
        int     21h
        popad
        ret
        ENDM

;--- putc: DL to handle [outh], with DS made CS's
TQ_PUTC_OUTH_CS MACRO
putc:
        push    ax
        push    bx
        push    cx
        push    dx
        push    ds
        push    cs
        pop     ds
        mov     [onech],dl
        mov     dx,OFFSET onech
        mov     cx,1
        mov     bx,[outh]
        mov     ah,40h
        int     21h
        pop     ds
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret
        ENDM

;--- put4: AX as four hex digits and a space, through putc
TQ_PUT4_SP MACRO
put4:
        push    ax
        push    cx
        push    dx
        mov     cx,4
tqx_104:
        rol     ax,4
        push    ax
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     tqx_105
        add     al,7
tqx_105:
        mov     dl,al
        call    putc
        pop     ax
        loop    tqx_104
        mov     dl,' '
        call    putc
        pop     dx
        pop     cx
        pop     ax
        ret
        ENDM

;--- bad: msg_bad through puts, counted in [fails]
TQ_BAD_32 MACRO
bad:
        push    edx
        mov     edx,OFFSET msg_bad
        call    puts
        inc     byte ptr [fails]
        pop     edx
        ret
        ENDM

;--- puts: DS:SI -> a NUL-ended text, to port E9h
TQ_PUTS_E9 MACRO
puts:
        lodsb
        or      al, al
        jz      tqx_106
        out     0E9h, al
        jmp     puts
tqx_106:
        ret
        ENDM

;--- crlf: m_crlf by 09h, AX and DX kept
TQ_CRLF_09 MACRO
crlf:
        push    ax
        push    dx
        mov     dx,OFFSET m_crlf
        mov     ah,09h
        int     21h
        pop     dx
        pop     ax
        ret
        ENDM

;--- put4: AX as four hex digits, through 02h
TQ_PUT4_ROL MACRO
put4:
        push    ax
        push    cx
        push    dx
        mov     cx,4
tqx_108:
        rol     ax,4
        push    ax
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     tqx_107
        add     al,7
tqx_107:
        mov     dl,al
        mov     ah,02h
        int     21h
        pop     ax
        loop    tqx_108
        pop     dx
        pop     cx
        pop     ax
        ret
        ENDM

;--- puthex: AX as four hex digits, through 02h
TQ_PUTHEX MACRO
puthex:
        push    ax
        push    cx
        push    dx
        mov     cx,4
tqx_110:
        rol     ax,4
        push    ax
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     tqx_109
        add     al,7
tqx_109:
        mov     dl,al
        mov     ah,02h
        int     21h
        pop     ax
        loop    tqx_110
        pop     dx
        pop     cx
        pop     ax
        ret
        ENDM

;--- pdec: EAX in decimal
TQ_PDEC MACRO
pdec:
        pushad
        mov     edi,OFFSET decbuf + 11
        mov     byte ptr [edi],'$'
        mov     ebx,10
tqx_111:
        xor     edx,edx
        div     ebx
        add     dl,'0'
        dec     edi
        mov     [edi],dl
        or      eax,eax
        jnz     tqx_111
        mov     edx,edi
        call    puts
        popad
        ret
        ENDM

;--- drain: the keys waiting in the BIOS buffer read and dropped
TQ_DRAIN MACRO
drain:
        push    ax
tqx_113:
        mov     ah,01h
        int     16h
        jz      tqx_112
        mov     ah,00h
        int     16h
        jmp     short tqx_113
tqx_112:
        pop     ax
        ret
        ENDM

;--- putc: DL, through 21h/02h, AX kept
TQ_PUTC_AX MACRO
putc:
        push    ax
        mov     ah,02h
        int     21h
        pop     ax
        ret
        ENDM

;--- chk: EAX against EBX, the first miss kept
TQ_CHK_MISS MACRO
chk:
        cmp     eax,ebx
        je      tqx_114
        cmp     byte ptr [miss],0
        jne     tqx_114
        mov     byte ptr [miss],1
        mov     [miss_got],eax
        mov     [miss_want],ebx
        mov     al,[chkn]
        mov     [miss_n],al
tqx_114:
        inc     byte ptr [chkn]
        ret
        ENDM

;--- verdict: ok, or the first check that missed, and bad
TQ_VERDICT_MISS MACRO
verdict:
        pushad
        cmp     byte ptr [miss],0
        jne     tqx_115
        SAY     msg_ok
        jmp     short tqx_116
tqx_115:
        SAY     msg_chk
        movzx   eax,byte ptr [miss_n]
        call    puthex
        SAY     msg_got
        mov     eax,[miss_got]
        call    puthex
        SAY     msg_want
        mov     eax,[miss_want]
        call    puthex
        SAY     msg_bad
        inc     byte ptr [fails]
tqx_116:
        mov     byte ptr [miss],0
        mov     byte ptr [chkn],0
        popad
        ret
        ENDM

;--- puthex: EAX as eight hex digits, built in numbuf, through puts
TQ_PUTHEX_BUF MACRO
puthex:
        pushad
        mov     edi,OFFSET numbuf
        mov     ecx,8
tqx_117:
        rol     eax,4
        mov     bl,al
        and     bl,0Fh
        add     bl,'0'
        cmp     bl,'9'
        jbe     tqx_118
        add     bl,7
tqx_118:
        mov     [edi],bl
        inc     edi
        loop    tqx_117
        mov     byte ptr [edi],'$'
        mov     edx,OFFSET numbuf
        call    puts
        popad
        ret
        ENDM

;--- sayoem: the OEM number 30h gives, and a new line
TQ_SAYOEM MACRO
sayoem:
        push    ax
        push    bx
        push    cx
        push    dx
        mov     ah,30h
        int     21h
        mov     ax,bx
        call    put4
        call    crlf
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret
        ENDM

;--- crlf: msg_crlf through puts, AX and DX kept
TQ_CRLF_MSG_AX MACRO
crlf:
        push    ax
        push    dx
        mov     dx,OFFSET msg_crlf
        call    puts
        pop     dx
        pop     ax
        ret
        ENDM

;--- puts: DS:DX -> a NUL-ended text, to handle 1 by 40h
TQ_PUTS_ASCIIZ MACRO
puts:
        push    ax
        push    bx
        push    cx
        push    si
        mov     si,dx
        xor     cx,cx
tqx_119:
        cmp     byte ptr [si],0
        je      tqx_120
        inc     si
        inc     cx
        jmp     tqx_119
tqx_120:
        mov     bx,1
        mov     ah,40h
        int     21h
        pop     si
        pop     cx
        pop     bx
        pop     ax
        ret
        ENDM

