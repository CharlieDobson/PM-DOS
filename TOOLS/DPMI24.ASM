;=====================================================================
; DPMI24.COM - a DPMI client whose critical-error handler calls DOS.
;
; A 16-bit client puts a real-mode callback on vector 24h and opens a
; file on drive A:, which has no diskette in it on the test machines.
; The handler prints a line through INT 21h/09h and answers Fail.  That
; is a DOS call made while the client's own is still open, and until
; 2026-11-29 the host kept what it had changed for a call in one set
; of cells: the open came back with the HANDLER'S DX in the client's
; DX.  The registers the open had are printed afterwards.
;
; With a diskette in A: the open just fails, the handler does not run
; and the first line says 0000.
;
; Linked with:  wlink form raw bin order clname CODE offset=0x100
;=====================================================================
        .386
_DP     SEGMENT USE16 PUBLIC 'CODE'
        ASSUME  CS:_DP, DS:_DP, ES:_DP, SS:_DP
        ORG     0
start:
        mov     ah,4Ah
        mov     bx,200h
        int     21h
        mov     ax,1687h
        int     2Fh
        or      ax,ax
        jz      found
        mov     dx,OFFSET msg_nohost
        jmp     die
found:
        mov     [entry_off],di
        mov     [entry_seg],es
        mov     bx,si
        or      bx,bx
        jz      switch
        mov     ah,48h
        int     21h
        jnc     havemem
        mov     dx,OFFSET msg_nomem
        jmp     die
havemem:
        mov     es,ax
switch:
        xor     ax,ax
        call    dword ptr [entry_off]
        jnc     in_pm
        mov     dx,OFFSET msg_noswitch
        jmp     die

in_pm:
        mov     [pm_ds],ds
        mov     [pm_cs],cs
        push    ds
        push    es
        push    ds
        pop     es
        mov     di,OFFSET cb_rmcs
        mov     ax,[pm_cs]
        mov     ds,ax
        mov     si,OFFSET cb24
        mov     ax,0303h
        int     31h
        pop     es
        pop     ds
        jc      bad
        mov     [cb_seg],cx
        mov     [cb_off],dx
        mov     ax,0200h
        mov     bl,24h
        int     31h
        mov     [old_seg],cx
        mov     [old_off],dx
        mov     ax,0201h
        mov     bl,24h
        mov     cx,[cb_seg]
        mov     dx,[cb_off]
        int     31h
        jc      bad

        mov     bx,1111h
        mov     si,2222h
        mov     di,3333h
        mov     dx,OFFSET name_a
        mov     ax,3D00h
        int     21h
        pushf
        mov     [got_ax],ax
        mov     [got_dx],dx
        mov     [got_si],si
        mov     [got_di],di
        mov     [got_bx],bx
        pop     ax
        mov     [got_fl],ax

        mov     ax,0201h
        mov     bl,24h
        mov     cx,[old_seg]
        mov     dx,[old_off]
        int     31h

        mov     dx,OFFSET msg_hits
        call    puts
        mov     al,[hits]
        xor     ah,ah
        call    hex16
        call    crlf
        mov     dx,OFFSET msg_carry
        call    puts
        mov     ax,[got_fl]
        and     ax,1
        call    hex16
        mov     dx,OFFSET msg_ax
        call    puts
        mov     ax,[got_ax]
        call    hex16
        call    crlf
        mov     dx,OFFSET msg_dx
        call    puts
        mov     ax,[got_dx]
        call    hex16
        mov     dx,OFFSET msg_was
        call    puts
        mov     ax,OFFSET name_a
        call    hex16
        mov     dx,OFFSET msg_same
        mov     ax,[got_dx]
        cmp     ax,OFFSET name_a
        je      saydx
        mov     dx,OFFSET msg_wrong
saydx:
        call    puts
        mov     dx,OFFSET msg_rest
        call    puts
        mov     ax,[got_bx]
        call    hex16
        mov     dl,' '
        call    putc
        mov     ax,[got_si]
        call    hex16
        mov     dl,' '
        call    putc
        mov     ax,[got_di]
        call    hex16
        call    crlf
        jmp     short done
bad:
        mov     dx,OFFSET msg_bad
die:
        call    puts
done:
        mov     ax,4C00h
        int     21h

; the critical-error handler, entered in protected mode: DS:SI the
; real-mode stack, ES:DI the register structure
cb24:
        mov     ax,word ptr ds:[si]
        mov     word ptr es:[di+2Ah],ax         ; IP
        mov     ax,word ptr ds:[si+2]
        mov     word ptr es:[di+2Ch],ax         ; CS
        mov     ax,word ptr ds:[si+4]
        mov     word ptr es:[di+20h],ax         ; FLAGS
        add     word ptr es:[di+2Eh],6          ; SP, past the three
        mov     byte ptr es:[di+1Ch],3          ; AL = Fail
        mov     ax,word ptr cs:[pm_ds]
        mov     ds,ax
        inc     byte ptr [hits]
        mov     dx,OFFSET msg_inside
        mov     ah,09h
        int     21h
        iret

puts:
        mov     ah,09h
        int     21h
        ret
putc:
        mov     ah,02h
        int     21h
        ret
crlf:
        mov     dx,OFFSET msg_crlf
        jmp     short puts
hex16:
        push    cx
        push    dx
        mov     cx,4
hx_one:
        rol     ax,4
        push    ax
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     hx_put
        add     al,7
hx_put:
        mov     dl,al
        mov     ah,02h
        int     21h
        pop     ax
        loop    hx_one
        pop     dx
        pop     cx
        ret

entry_off   dw  0
entry_seg   dw  0
pm_ds       dw  0
pm_cs       dw  0
cb_seg      dw  0
cb_off      dw  0
old_seg     dw  0
old_off     dw  0
got_ax      dw  0
got_dx      dw  0
got_si      dw  0
got_di      dw  0
got_bx      dw  0
got_fl      dw  0
hits        db  0
name_a      db  'A:\NOFILE.TXT',0
msg_nohost  db  'no DPMI host',13,10,'$'
msg_nomem   db  'no memory for the host',13,10,'$'
msg_noswitch db 'the switch failed',13,10,'$'
msg_bad     db  'a DPMI call failed',13,10,'$'
msg_inside  db  '  (the handler, printing through DOS)',13,10,'$'
msg_hits    db  'handler ran, times: $'
msg_carry   db  'open: carry $'
msg_ax      db  ', AX $'
msg_dx      db  'DX after the open: $'
msg_was     db  ', sent as $'
msg_same    db  ' - the same',13,10,'$'
msg_wrong   db  ' - NOT THE SAME',13,10,'$'
msg_rest    db  'BX SI DI after: $'
msg_crlf    db  13,10,'$'
cb_rmcs     db  50 dup(0)
_DP     ENDS
        END     start
