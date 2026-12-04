;=====================================================================
; DPMIEXC.ASM - DPMIEXC.COM, what a DPMI host leaves a client alone in,
;               and where the exceptions go that it has no handler for
;
; DPMIVEC asks whether a client's handlers are called.  This asks two
; things that found DOS/32A out, and were never looked at before it:
;
; FS AND GS ARE THE CLIENT'S.  No call the host answers changes them,
; and every call that went to real mode used to come back with both
; null - the IRETD out of the kernel nulled the kernel's selector that
; real mode had left in them.  DOS/32A keeps selectors there, and its
; loader read WCC386.EXE into the vector table at 0:0.
;
; THE LOW EXCEPTIONS ARE INTERRUPTS.  With no 0203h handler, exceptions
; 0 to 5 and 7 go to the client's interrupt of the same number: its own
; handler if it has put one there (0205h), and for a trap the real-mode
; one if it has not.  They used to end the client.  And a write to the
; first sixteen bytes of memory, which the kernel watches for null
; pointers, is a client's business when it writes its own vector table.
;
; THE ONE-BYTE INT3 AND INTO came to the host as a #GP it did not know,
; and ended the client: they are delivered as the traps they are now.
;
; Fourteen checks, all but the first made from protected mode:
;
;    1  the switch
;    2  FS and GS through 0300h (INT 1Ah, in real mode)
;    3  ...through INT 1Ah, which has a gate of its own
;    4  ...through INT 21h, printing
;    5  ...through three clock ticks
;    6  a divide error goes to the client's INT 0 (0205h)
;    7  single steps go to its INT 1, eight of them, one deep
;    8  ...and with no handler, to real mode's, and back (the
;       real-mode vectors here are the test's own: DOSBox-X's BIOS
;       has its reset on INT 3)
;    9  a write to 0:0 through a selector based there, and no
;       exception 1 for it to a 0203h handler
;   10  INT3 (CCh) goes to the client's INT 3
;   11  ...and to its exception 3 handler (0203h) first
;   12  INTO (CEh) with the overflow flag set goes to its INT 4, and
;       with the flag clear nowhere
;   13  INT3 and INTO with no protected-mode handler: real mode's,
;       and back
;   14  FS and GS still, after all of it
;
; Assembled twice: as it stands it is DPMIEXC.COM, a 16-bit client, and
; with -dCLIENT32 it is DPMIE32.COM, the same program as a 32-bit one
; (see DPMIVEC.ASM).
;
; Linked with:  wlink form raw bin order clname CODE offset=0x100
;=====================================================================
        .386
        INCLUDE TQPUT.INC

_DE     SEGMENT USE16 PUBLIC 'CODE'
        ASSUME  CS:_DE, DS:_DE, ES:_DE, SS:_DE
        ORG     0

STEPS           EQU     8               ; instructions run with TF set

IFDEF CLIENT32
PMIRET          MACRO
        db      66h
        iret
                ENDM
PMRETF          MACRO
        db      66h
        retf
                ENDM
ELSE
PMIRET          MACRO
        iret
                ENDM
PMRETF          MACRO
        retf
                ENDM
ENDIF

start:
        mov     ah,4Ah                  ; a .COM is given all the memory
        mov     bx,1000h                ; there is, and the host wants some
        int     21h

        mov     dx,OFFSET msg_hi
        call    puts
        mov     word ptr [resptr],OFFSET results
        mov     [rm_seg],cs             ; where rm01, rm03 and rm04 are

;=====================================================================
; 1 - into protected mode
;=====================================================================
        mov     dx,OFFSET msg_t1
        call    puts
        mov     ax,1687h
        int     2Fh
        or      ax,ax
        jnz     t1_none
        mov     [entry_off],di
        mov     [entry_seg],es
        push    cs
        pop     es
        mov     bx,si
        or      bx,bx
        jz      t1_switch
        mov     ah,48h
        int     21h
        jc      t1_none
        mov     es,ax
t1_switch:
IFDEF CLIENT32
        mov     ax,1                    ; a 32-bit client
ELSE
        xor     ax,ax                   ; a 16-bit client
ENDIF
        call    dword ptr [entry_off]
        jc      t1_none
        mov     [pm_ds],ds
        mov     [pm_cs],cs
        push    ds
        pop     es
        mov     ax,0002h                ; the BIOS data area: the clock,
        mov     bx,0040h                ; and a second selector for GS
        int     31h
        jc      t1_bad
        mov     [bdasel],ax
        call    good
        jmp     short t2
t1_bad:
        call    bad
        jmp     finish
t1_none:
        push    cs
        pop     es
        mov     dl,'-'
        call    tally
        mov     dx,OFFSET msg_nodpmi
        call    puts
        jmp     finish

;=====================================================================
; 2 - 0300h, which runs INT 1Ah in real mode for us
;=====================================================================
t2:
        mov     dx,OFFSET msg_t2
        call    puts
        mov     di,OFFSET rmcs
        mov     cx,32h
        xor     al,al
        cld
        rep     stosb
        call    fsgs_set
        mov     ax,0300h
        mov     bx,001Ah
        xor     cx,cx
        mov     di,OFFSET rmcs
        movzx   edi,di
        int     31h
        jc      t2_bad
        call    fsgs_chk
        jc      t2_bad
        call    good
        jmp     short t3
t2_bad:
        call    bad

;=====================================================================
; 3 - INT 1Ah, which the host runs in real mode itself
;=====================================================================
t3:
        mov     dx,OFFSET msg_t3
        call    puts
        call    fsgs_set
        xor     ah,ah
        int     1Ah
        call    fsgs_chk
        jc      t3_bad
        call    good
        jmp     short t4
t3_bad:
        call    bad

;=====================================================================
; 4 - INT 21h, printing a line
;=====================================================================
t4:
        mov     dx,OFFSET msg_t4
        call    puts
        call    fsgs_set
        mov     dx,OFFSET msg_via
        call    puts
        call    fsgs_chk
        jc      t4_bad
        call    good
        jmp     short t5
t4_bad:
        call    bad

;=====================================================================
; 5 - three ticks of the clock, every one an interrupt while we spin
;=====================================================================
t5:
        mov     dx,OFFSET msg_t5
        call    puts
        call    fsgs_set
        mov     ax,3
        call    waitt
        jc      t5_bad
        call    fsgs_chk
        jc      t5_bad
        call    good
        jmp     short t6
t5_bad:
        call    bad

;=====================================================================
; 6 - a divide error, and a handler on INT 0 but none on exception 0.
;     The handler steps over the two bytes of the DIV.
;=====================================================================
t6:
        mov     dx,OFFSET msg_t6
        call    puts
        mov     ax,0204h
        mov     bl,00h
        int     31h
        mov     [old00],dx
        mov     [old00+2],cx
        mov     ax,0205h
        mov     bl,00h
        mov     cx,[pm_cs]
        mov     dx,OFFSET pm00
        movzx   edx,dx
        int     31h
        jc      t6_bad
        mov     [spwas],sp
        mov     ax,1234h
        xor     cl,cl
        div     cl                      ; two bytes: F6 F1
        cmp     sp,[spwas]
        jne     t6_bad
        mov     ax,[n00]
        call    put4
        cmp     ax,1
        jne     t6_bad
        call    t6_off
        call    good
        jmp     short t7
t6_bad:
        mov     sp,[spwas]
        call    t6_off
        call    bad
        jmp     short t7
t6_off:
        mov     ax,0205h
        mov     bl,00h
        mov     cx,[old00+2]
        mov     dx,[old00]
        movzx   edx,dx
        int     31h
        ret

;=====================================================================
; 7 - single steps, and a handler on INT 1.  It counts them, and how
;     deep it is: a handler entered with TF still set would step into
;     itself.
;=====================================================================
t7:
        mov     dx,OFFSET msg_t7
        call    puts
        mov     ax,0204h
        mov     bl,01h
        int     31h
        mov     [old01],dx
        mov     [old01+2],cx
        mov     ax,0205h
        mov     bl,01h
        mov     cx,[pm_cs]
        mov     dx,OFFSET pm01
        movzx   edx,dx
        int     31h
        jc      t7_bad
        mov     word ptr [n01],0
        mov     byte ptr [deepest],0
        call    stepped
        mov     ax,[n01]
        call    put4
        cmp     ax,STEPS
        jne     t7_bad
        cmp     byte ptr [deepest],1
        jne     t7_bad
        call    t7_off
        call    good
        jmp     short t8
t7_bad:
        call    t7_off
        call    bad
        jmp     short t8
t7_off:
        mov     ax,0205h
        mov     bl,01h
        mov     cx,[old01+2]
        mov     dx,[old01]
        movzx   edx,dx
        int     31h
        ret

;=====================================================================
; 8 - the same steps with nobody's handler on INT 1: each goes to the
;     real-mode vector, and back.  The vector is ours for the check (a
;     counting IRET, rm01): what the BIOS has there is the BIOS's
;     business, and DOSBox-X's INT 3 is its reset.
;=====================================================================
t8:
        mov     dx,OFFSET msg_t8
        call    puts
        mov     bl,01h
        mov     dx,OFFSET rm01
        call    rmhook
        mov     word ptr [n01],0
        mov     word ptr [nrm01],0
        mov     ax,5678h
        call    stepped
        mov     bl,01h
        call    rmunhook
        cmp     ax,5678h
        jne     t8_bad
        cmp     word ptr [n01],0        ; and not ours: it is off
        jne     t8_bad
        mov     ax,word ptr [nrm01]
        call    put4
        cmp     ax,STEPS
        jne     t8_bad
        call    good
        jmp     short t9
t8_bad:
        call    bad

;=====================================================================
; 9 - INT 0's vector, written back as it was through a selector based
;     at 0: the four bytes the kernel's null guard watches first.  The
;     guard's debug exception is the kernel's, and a handler on
;     exception 1 (0203h), which DOS/4GW has for every exception, must
;     not be given it.
;=====================================================================
t9:
        mov     dx,OFFSET msg_t9
        call    puts
        mov     ax,0202h
        mov     bl,01h
        int     31h
        mov     [oldx1],dx
        mov     [oldx1+2],cx
        mov     ax,0203h
        mov     bl,01h
        mov     cx,[pm_cs]
        mov     dx,OFFSET px01
        movzx   edx,dx
        int     31h
        jc      t9_bad
        mov     word ptr [nx01],0
        xor     ax,ax                   ; 0000h: one descriptor
        mov     cx,1
        int     31h
        jc      t9_bad
        mov     [zsel],ax
        mov     bx,ax
        mov     ax,0007h                ; based at 0
        xor     cx,cx
        xor     dx,dx
        int     31h
        jc      t9_free
        mov     ax,0008h                ; over the vector table
        xor     cx,cx
        mov     dx,03FFh
        int     31h
        jc      t9_free
        push    es
        mov     es,[zsel]
        xor     bx,bx
        mov     eax,es:[bx]
        mov     es:[bx],eax
        mov     edx,es:[bx]
        pop     es
        cmp     eax,edx
        jne     t9_free
        call    t9_off
        mov     ax,[nx01]
        call    put4
        or      ax,ax
        jnz     t9_bad
        call    good
        jmp     short t10
t9_free:
        call    t9_off
t9_bad:
        call    t9_exc
        call    bad
        jmp     short t10
t9_off:
        mov     ax,0001h
        mov     bx,[zsel]
        int     31h
t9_exc:
        mov     ax,0203h
        mov     bl,01h
        mov     cx,[oldx1+2]
        mov     dx,[oldx1]
        movzx   edx,dx
        int     31h
        ret

;=====================================================================
; 10 - INT3, the one-byte breakpoint, and a handler on INT 3.  It is a
;      trap: the handler is given the address after the byte, and
;      nothing has to be stepped over.
;=====================================================================
t10:
        mov     dx,OFFSET msg_t10
        call    puts
        mov     ax,0204h
        mov     bl,03h
        int     31h
        mov     [old03],dx
        mov     [old03+2],cx
        mov     ax,0205h
        mov     bl,03h
        mov     cx,[pm_cs]
        mov     dx,OFFSET pm03
        movzx   edx,dx
        int     31h
        jc      t10_bad
        mov     [spwas],sp
        mov     ax,4321h
        db      0CCh                    ; INT3
        cmp     ax,4321h
        jne     t10_bad
        cmp     sp,[spwas]
        jne     t10_bad
        mov     ax,[n03]
        call    put4
        cmp     ax,1
        jne     t10_bad
        call    good
        jmp     short t11
t10_bad:
        mov     sp,[spwas]
        call    bad

;=====================================================================
; 11 - and an exception 3 handler as well, which comes first: it is
;      where a debugger keeps its breakpoints
;=====================================================================
t11:
        mov     dx,OFFSET msg_t11
        call    puts
        mov     ax,0202h
        mov     bl,03h
        int     31h
        mov     [oldx3],dx
        mov     [oldx3+2],cx
        mov     ax,0203h
        mov     bl,03h
        mov     cx,[pm_cs]
        mov     dx,OFFSET px03
        movzx   edx,dx
        int     31h
        jc      t11_bad
        mov     word ptr [n03],0
        mov     [spwas],sp
        db      0CCh                    ; INT3
        cmp     sp,[spwas]
        jne     t11_bad
        mov     ax,[nx03]
        call    put4
        cmp     ax,1
        jne     t11_bad
        cmp     word ptr [n03],0        ; and not the INT 3 handler
        jne     t11_bad
        call    t11_off
        call    good
        jmp     short t12
t11_bad:
        mov     sp,[spwas]
        call    t11_off
        call    bad
        jmp     short t12
t11_off:
        mov     ax,0203h
        mov     bl,03h
        mov     cx,[oldx3+2]
        mov     dx,[oldx3]
        movzx   edx,dx
        int     31h
        mov     ax,0205h
        mov     bl,03h
        mov     cx,[old03+2]
        mov     dx,[old03]
        movzx   edx,dx
        int     31h
        ret

;=====================================================================
; 12 - INTO, twice: with the overflow flag set it is INT 4, with it
;      clear it does nothing
;=====================================================================
t12:
        mov     dx,OFFSET msg_t12
        call    puts
        mov     ax,0204h
        mov     bl,04h
        int     31h
        mov     [old04],dx
        mov     [old04+2],cx
        mov     ax,0205h
        mov     bl,04h
        mov     cx,[pm_cs]
        mov     dx,OFFSET pm04
        movzx   edx,dx
        int     31h
        jc      t12_bad
        mov     [spwas],sp
        mov     al,7Fh
        add     al,1                    ; 7Fh + 1: the overflow flag
        into
        mov     al,1
        add     al,1                    ; 1 + 1: not
        into
        cmp     sp,[spwas]
        jne     t12_bad
        mov     ax,[n04]
        call    put4
        cmp     ax,1
        jne     t12_bad
        call    t12_off
        call    good
        jmp     short t13
t12_bad:
        mov     sp,[spwas]
        call    t12_off
        call    bad
        jmp     short t13
t12_off:
        mov     ax,0205h
        mov     bl,04h
        mov     cx,[old04+2]
        mov     dx,[old04]
        movzx   edx,dx
        int     31h
        ret

;=====================================================================
; 13 - both with no protected-mode handler: each goes to the real-mode
;      vector - counting IRETs of ours, as in check 8 - and back with
;      the registers as they were
;=====================================================================
t13:
        mov     dx,OFFSET msg_t13
        call    puts
        mov     bl,03h
        mov     dx,OFFSET rm03
        call    rmhook
        mov     bl,04h
        mov     dx,OFFSET rm04
        call    rmhook
        mov     word ptr [nrm03],0
        mov     word ptr [nrm04],0
        mov     [spwas],sp
        mov     ax,5A5Ah
        mov     bx,0A5A5h
        db      0CCh                    ; INT3
        mov     cl,7Fh
        add     cl,1
        into
        mov     cx,bx                   ; (rmunhook takes BL)
        mov     bl,03h
        call    rmunhook
        mov     bl,04h
        call    rmunhook
        cmp     ax,5A5Ah
        jne     t13_bad
        cmp     cx,0A5A5h
        jne     t13_bad
        cmp     sp,[spwas]
        jne     t13_bad
        mov     ax,word ptr [nrm03]
        call    put4
        cmp     ax,1
        jne     t13_bad
        mov     ax,word ptr [nrm04]
        call    put4
        cmp     ax,1
        jne     t13_bad
        call    good
        jmp     short t14
t13_bad:
        mov     sp,[spwas]
        call    bad

;=====================================================================
; 14 - FS and GS once more, around a call answered without real mode,
;      after the traps and the faults above
;=====================================================================
t14:
        mov     dx,OFFSET msg_t14
        call    puts
        call    fsgs_set
        mov     ax,0400h                ; a call answered without real mode
        int     31h
        call    fsgs_chk
        jc      t14_bad
        call    good
        jmp     short finish
t14_bad:
        call    bad

finish:
        TQ_WRAPUP fin_say, dx

;=====================================================================
; fsgs_set - FS = our data, GS = the BIOS data area
; fsgs_chk - CF unless they still are
;=====================================================================
fsgs_set:
        push    ax
        mov     ax,[pm_ds]
        mov     fs,ax
        mov     ax,[bdasel]
        mov     gs,ax
        pop     ax
        ret
fsgs_chk:
        push    ax
        mov     ax,fs
        cmp     ax,[pm_ds]
        jne     fc_bad
        mov     ax,gs
        cmp     ax,[bdasel]
        jne     fc_bad
        pop     ax
        clc
        ret
fc_bad:
        pop     ax
        stc
        ret

;=====================================================================
; stepped - eight instructions with TF set: from after the POPF that
;           sets it to the POPF that clears it, which is stepped as
;           well.  AX is kept.
;=====================================================================
stepped:
        push    bx
        mov     bx,ax
        pushf
        pop     ax
        or      ah,01h                  ; TF
        push    ax
        popf                            ; the first trap is after the next
        nop                             ; 1
        nop                             ; 2
        nop                             ; 3
        pushf                           ; 4
        pop     ax                      ; 5
        and     ah,0FEh                 ; 6
        push    ax                      ; 7
        popf                            ; 8: TF was set when it began
        mov     ax,bx
        pop     bx
        ret

;=====================================================================
; The handlers, in protected mode.  A code segment cannot be written
; through, so each finds the data selector in the code segment.  The
; return address is at BP+2 in both widths, and its low word is the
; one to move.
;=====================================================================
pm00:
        push    bp
        mov     bp,sp
        add     word ptr [bp+2],2       ; past the DIV CL
        push    ds
        mov     ds,word ptr cs:[pm_ds]
        inc     word ptr [n00]
        pop     ds
        pop     bp
        PMIRET

pm01:
        push    ds
        mov     ds,word ptr cs:[pm_ds]
        inc     word ptr [n01]
        inc     byte ptr [depth]
        push    ax
        mov     al,[depth]
        cmp     al,[deepest]
        jbe     p01_kept
        mov     [deepest],al
p01_kept:
        pop     ax
        dec     byte ptr [depth]
        pop     ds
        PMIRET

; INT3 and INTO: past the byte already, so only counted.
pm03:
        push    ds
        mov     ds,word ptr cs:[pm_ds]
        inc     word ptr [n03]
        pop     ds
        PMIRET

pm04:
        push    ds
        mov     ds,word ptr cs:[pm_ds]
        inc     word ptr [n04]
        pop     ds
        PMIRET

; In real mode: counted, and back.  CS is the program's own segment
; there, and may be written through.
rm01:
        inc     word ptr cs:[nrm01]
        iret
rm03:
        inc     word ptr cs:[nrm03]
        iret
rm04:
        inc     word ptr cs:[nrm04]
        iret

;--- rmhook - BL = a vector, DX = a real-mode handler in this program:
;--- the vector is pointed at it, and what was there kept for
;--- rmunhook.  Every register kept.
rmhook:
        pushad
        mov     di,dx
        movzx   si,bl
        shl     si,2
        mov     ax,0200h
        int     31h                     ; CX:DX = what is there now
        mov     word ptr [rmold+si],dx
        mov     word ptr [rmold+si+2],cx
        mov     ax,0201h
        mov     cx,[rm_seg]
        mov     dx,di
        movzx   edx,dx
        int     31h
        popad
        ret

;--- rmunhook - BL = the vector: back to what rmhook found
rmunhook:
        pushad
        movzx   si,bl
        shl     si,2
        mov     ax,0201h
        mov     dx,word ptr [rmold+si]
        mov     cx,word ptr [rmold+si+2]
        movzx   edx,dx
        int     31h
        popad
        ret

; Exception handlers, which return with a far RET to the host.
px01:
        push    ds
        mov     ds,word ptr cs:[pm_ds]
        inc     word ptr [nx01]
        pop     ds
        PMRETF

px03:
        push    ds
        mov     ds,word ptr cs:[pm_ds]
        inc     word ptr [nx03]
        pop     ds
        PMRETF

;=====================================================================
; waitt - AX = ticks to wait, by the clock in the BIOS data area,
;         through the selector 0002h made for it.  CF if the clock
;         was not moving.  (DPMIVEC's: TQ_WAITT loads segment 40h,
;         which is real mode's.)
;=====================================================================
waitt:
        push    bx
        push    dx
        push    es
        push    ecx
        mov     es,[bdasel]
        mov     dx,ax
wt_tick:
        or      dx,dx
        jz      wt_done
        mov     bx,es:[6Ch]
        mov     ecx,08000000h
wt_spin:
        cmp     bx,es:[6Ch]
        jne     wt_moved
        dec     ecx
        jnz     wt_spin
        pop     ecx
        pop     es
        pop     dx
        pop     bx
        stc
        ret
wt_moved:
        dec     dx
        jmp     short wt_tick
wt_done:
        pop     ecx
        pop     es
        pop     dx
        pop     bx
        clc
        ret

;=====================================================================
        TQ_GOOD_TALLY dx
        TQ_BAD_TALLY dx
        TQ_TALLY bx

        TQ_PUTS_DPMI
        TQ_PUTC
        TQ_PUT4_SP

;=====================================================================
entry_off   dw  0
entry_seg   dw  0
pm_ds       dw  0
pm_cs       dw  0
bdasel      dw  0
zsel        dw  0
old00       dw  0,0                     ; offset, then selector
old01       dw  0,0
oldx1       dw  0,0                     ; 0202h's: offset, then selector
old03       dw  0,0
old04       dw  0,0
oldx3       dw  0,0
n00         dw  0
n01         dw  0
nx01        dw  0
n03         dw  0
n04         dw  0
nx03        dw  0
nrm01       dw  0                       ; real mode's INT 1, 3 and 4: ours
nrm03       dw  0
nrm04       dw  0
rm_seg      dw  0
rmold       dw  16 dup (0)              ; vectors 0-7 as they were
spwas       dw  0
resptr      dw  0
depth       db  0
deepest     db  0
fails       db  0
rmcs        db  32h dup (0)
results     db  20 dup('$')

IFDEF CLIENT32
msg_hi      db  13,10,'DPMIE32 - what a host leaves a 32-bit client alone '
            db  'in, and where its exceptions go',13,10,13,10,'$'
ELSE
msg_hi      db  13,10,'DPMIEXC - what a host leaves a client alone in, '
            db  'and where its exceptions go',13,10,13,10,'$'
ENDIF
msg_t1      db  ' 1 into protected mode                   $'
msg_t2      db  ' 2 FS and GS through 0300h               $'
msg_t3      db  ' 3 FS and GS through INT 1Ah             $'
msg_t4      db  ' 4 FS and GS through INT 21h$'
msg_via     db  ' (this)     $'
msg_t5      db  ' 5 FS and GS through three ticks         $'
msg_t6      db  ' 6 a divide error to INT 0         $'
msg_t7      db  ' 7 single steps to INT 1           $'
msg_t8      db  ' 8 ...and to real mode''s INT 1     $'
msg_t9      db  ' 9 a write to 0:0: exception 1     $'
msg_t10     db  '10 INT3 to INT 3                   $'
msg_t11     db  '11 ...to an exception 3 handler    $'
msg_t12     db  '12 INTO to INT 4                   $'
msg_t13     db  '13 INT3, INTO to real mode''s  $'
msg_t14     db  '14 FS and GS at the end                  $'
msg_nodpmi  db  'no DPMI host (skipped)',13,10,'$'
msg_ok      db  ' ok',13,10,'$'
msg_bad     db  ' FAILED',13,10,'$'
msg_res     db  13,10,'Result: ','$'
msg_crlf    db  13,10,'$'
IFDEF CLIENT32
msg_pass    db  'DPMIE32: all checks passed',13,10,'$'
msg_fail    db  'DPMIE32: FAILURES',13,10,'$'
ELSE
msg_pass    db  'DPMIEXC: all checks passed',13,10,'$'
msg_fail    db  'DPMIEXC: FAILURES',13,10,'$'
ENDIF

_DE     ENDS
        END     start
