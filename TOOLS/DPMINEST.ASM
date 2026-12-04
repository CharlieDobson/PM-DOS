;=====================================================================
; DPMINEST.ASM - DPMINEST.COM, a DPMI client whose program starts DPMI
;                clients of its own
;
; DJGPP's gcc does this for a living: it is a DPMI program, and it runs
; cc1, as and ld - DPMI programs too - through a simulated INT 21h
; (0300h).  The host had one of everything and refused the second
; switch ("Load error: can't switch mode").  Now the running client is
; put aside whole while the one it started runs, and comes back when
; that one ends (DPMI.INC, dpmi_nest and dpmi_unnest).  This program
; starts copies of itself and looks at what it had before and after.
;
; Eight checks, all but the first made from protected mode:
;
;    1  the switch
;    2  a child, started through 0300h, that is a client too: it ran,
;       and said 42 - which it says only if its own descriptor, its
;       64K block, its INT 60h handler all worked, and it was given a
;       callback landing pad other than this program's
;    3  this program as it left it: a descriptor's base, its 64K
;       block's bytes, its INT 60h handler, FS and GS
;    4  its callback still answers, through 0301h
;    5  five more children: the largest free block the same after
;    6  a child that starts a client of its own: it said 44
;    7  a child that faults with no handler: it is ended (4Dh AH = 2)
;       and this program goes on
;    8  this program as it left it, after all of that
;
; The children are this program again.  /C is the child of check 2,
; which ends with 42, or 43 if something was wrong, and leaves its block
; for the end of the program to give back; /N starts a /C of its own
; and ends with 44 if that said 42 (45 if not); /F executes an invalid
; opcode, which it has no handler for.  Any of them that cannot switch
; ends with 41.
;
; Linked with:  wlink form raw bin order clname CODE offset=0x100
;=====================================================================
        .386
        INCLUDE TQPUT.INC

_DN     SEGMENT USE16 PUBLIC 'CODE'
        ASSUME  CS:_DN, DS:_DN, ES:_DN, SS:_DN
        ORG     0

RMCS_EAX        EQU     1Ch
RMCS_EBX        EQU     10h
RMCS_EDX        EQU     14h
RMCS_FLAGS      EQU     20h
RMCS_ES         EQU     22h
RMCS_DS         EQU     24h
RMCS_IP         EQU     2Ah
RMCS_CS         EQU     2Ch
RMCS_SP         EQU     2Eh
RMCS_LEN        EQU     32h
NCHILD          EQU     5
ANSWER60        EQU     6060h
PBASE_HI        EQU     0012h                   ; this program's descriptor's
PBASE_LO        EQU     3450h                   ; base, which nobody touches
CBASE_HI        EQU     00ABh                   ; and the child's
CBASE_LO        EQU     0C000h

start:
        mov     ah,4Ah                  ; 64K for this program, and the rest
        mov     bx,1000h                ; for its children
        int     21h
        mov     [rm_seg],cs

        ; Which one this is: the tail at 81h, "/C", "/N" or "/F".
        mov     si,81h
dn_skip:
        lodsb
        cmp     al,' '
        je      dn_skip
        cmp     al,'/'
        jne     dn_parent
        lodsb
        and     al,0DFh                 ; upper case
        mov     [mode],al
dn_parent:
        call    ownpath                 ; for the children's children
        cmp     byte ptr [mode],0
        je      parent
        jmp     child

;=====================================================================
; THE PARENT
;=====================================================================
parent:
        mov     dx,OFFSET msg_hi
        call    puts
        mov     word ptr [resptr],OFFSET results

;=====================================================================
; 1 - into protected mode, and what this program keeps through all of
;     the rest: a descriptor, a 64K block, an INT 60h handler, a
;     callback, and FS and GS
;=====================================================================
        mov     dx,OFFSET msg_t1
        call    puts
        call    pmswitch
        jnc     t1_in
        push    cs
        pop     es
        mov     dl,'-'
        call    tally
        mov     dx,OFFSET msg_nodpmi
        call    puts
        jmp     finish
t1_in:
        mov     ax,0002h                ; the BIOS data area, for GS
        mov     bx,0040h
        int     31h
        jc      t1_bad
        mov     [bdasel],ax

        xor     ax,ax                   ; a descriptor, based where
        mov     cx,1                    ; nothing is
        int     31h
        jc      t1_bad
        mov     [psel],ax
        mov     bx,ax
        mov     ax,0007h
        mov     cx,PBASE_HI
        mov     dx,PBASE_LO
        int     31h
        jc      t1_bad

        mov     bx,1                    ; 64K, and a descriptor over it
        call    newblock
        jc      t1_bad
        mov     [pblk],ax
        mov     es,ax
        call    fillblk
        push    ds
        pop     es

        mov     ax,0205h                ; INT 60h
        mov     bl,60h
        mov     cx,[pm_cs]
        mov     dx,OFFSET pm60
        movzx   edx,dx
        int     31h
        jc      t1_bad

        mov     ax,[pm_cs]              ; a callback: DS:SI the procedure,
        push    ds                      ; ES:DI its structure
        mov     di,OFFSET cbrmcs
        movzx   edi,di
        mov     si,OFFSET pmcb
        movzx   esi,si
        mov     ds,ax
        mov     ax,0303h
        int     31h
        pop     ds
        jc      t1_bad
        mov     [cbseg],cx
        mov     [cboff],dx

        call    fsgs_set
        call    good
        jmp     short t2
t1_bad:
        call    bad
        jmp     finish

;=====================================================================
; 2 - a child that is a client too
;=====================================================================
t2:
        mov     dx,OFFSET msg_t2
        call    puts
        mov     si,OFFSET tail_c
        call    spawn
        jc      t2_bad
        call    put4
        cmp     ax,002Ah                ; ended normally, with 42
        jne     t2_bad
        call    good
        jmp     short t3
t2_bad:
        call    bad

;=====================================================================
; 3 - this program as it left it
;=====================================================================
t3:
        mov     dx,OFFSET msg_t3
        call    puts
        call    mine
        jc      t3_bad
        call    good
        jmp     short t4
t3_bad:
        call    bad

;=====================================================================
; 4 - its callback, through 0301h to the landing pad it was given: the
;     table the children had has been its own again since
;=====================================================================
t4:
        mov     dx,OFFSET msg_t4
        call    puts
        mov     word ptr [ncb],0
        call    rmcs_clear
        mov     ax,[cboff]
        mov     word ptr [rmcs+RMCS_IP],ax
        mov     ax,[cbseg]
        mov     word ptr [rmcs+RMCS_CS],ax
        mov     ax,0301h
        xor     bx,bx
        xor     cx,cx
        mov     di,OFFSET rmcs
        movzx   edi,di
        int     31h
        jc      t4_bad
        mov     ax,[ncb]
        call    put4
        cmp     ax,1
        jne     t4_bad
        call    good
        jmp     short t5
t4_bad:
        call    bad

;=====================================================================
; 5 - five more children, and the memory they had all comes back
;=====================================================================
t5:
        mov     dx,OFFSET msg_t5
        call    puts
        call    largest
        mov     [before],eax
        mov     word ptr [ngood],0
        mov     cx,NCHILD
t5_one:
        push    cx
        mov     si,OFFSET tail_c
        call    spawn
        pop     cx
        jc      t5_next
        cmp     ax,002Ah
        jne     t5_next
        inc     word ptr [ngood]
t5_next:
        loop    t5_one
        mov     ax,[ngood]
        call    put4
        cmp     ax,NCHILD
        jne     t5_bad
        call    largest
        cmp     eax,[before]
        jne     t5_bad
        call    good
        jmp     short t6
t5_bad:
        call    bad

;=====================================================================
; 6 - a child that starts a client of its own: two put aside at once
;=====================================================================
t6:
        mov     dx,OFFSET msg_t6
        call    puts
        mov     si,OFFSET tail_n
        call    spawn
        jc      t6_bad
        call    put4
        cmp     ax,002Ch
        jne     t6_bad
        call    good
        jmp     short t7
t6_bad:
        call    bad

;=====================================================================
; 7 - a child that faults.  The host reports it on the screen and ends
;     it; this program's 4Bh comes back, and 4Dh says how it ended.
;=====================================================================
t7:
        mov     dx,OFFSET msg_t7
        call    puts
        mov     si,OFFSET tail_f
        call    spawn
        jc      t7_bad
        mov     al,ah                   ; AH: 2, ended by the system
        xor     ah,ah
        call    put4
        cmp     ax,2
        jne     t7_bad
        call    good
        jmp     short t8
t7_bad:
        call    bad

;=====================================================================
; 8 - and this program as it left it, once more
;=====================================================================
t8:
        mov     dx,OFFSET msg_t8
        call    puts
        call    mine
        jc      t8_bad
        call    good
        jmp     short finish
t8_bad:
        call    bad

finish:
        TQ_WRAPUP fin_say, dx

;=====================================================================
; mine - CF unless this program's own are as it left them: the
;        descriptor's base, the block's bytes, INT 60h, FS and GS
;=====================================================================
mine:
        call    fsgs_chk
        jc      mn_bad
        mov     ax,0006h
        mov     bx,[psel]
        int     31h
        jc      mn_bad
        cmp     cx,PBASE_HI
        jne     mn_bad
        cmp     dx,PBASE_LO
        jne     mn_bad
        push    es
        mov     es,[pblk]
        call    chkblk
        pop     es
        jc      mn_bad
        mov     word ptr [n60],0
        xor     ax,ax
        int     60h
        cmp     ax,ANSWER60
        jne     mn_bad
        cmp     word ptr [n60],1
        jne     mn_bad
        call    fsgs_set                ; (chkblk and INT 60h are ours,
        clc                             ; but the next check starts clean)
        ret
mn_bad:
        call    fsgs_set
        stc
        ret

;=====================================================================
; THE CHILDREN
;=====================================================================
child:
        call    pmswitch
        jnc     ch_in
        mov     ax,4C29h                ; 41: no switch
        int     21h
ch_in:
        cmp     byte ptr [mode],'N'
        je      child_n
        cmp     byte ptr [mode],'F'
        je      child_f

;--- /C: its own of everything, and 42 if all of it worked -----------
        xor     ax,ax
        mov     cx,1
        int     31h
        jc      cc_bad
        mov     bx,ax
        mov     ax,0007h
        mov     cx,CBASE_HI
        mov     dx,CBASE_LO
        int     31h
        jc      cc_bad
        mov     ax,0006h
        int     31h
        jc      cc_bad
        cmp     cx,CBASE_HI
        jne     cc_bad
        cmp     dx,CBASE_LO
        jne     cc_bad

        mov     bx,1                    ; 64K, written and read back -
        call    newblock                ; and not freed: the end of the
        jc      cc_bad                  ; program gives it back
        mov     es,ax
        call    fillblk
        call    chkblk
        push    ds
        pop     es
        jc      cc_bad

        mov     ax,0205h
        mov     bl,60h
        mov     cx,[pm_cs]
        mov     dx,OFFSET pm60
        movzx   edx,dx
        int     31h
        jc      cc_bad
        mov     word ptr [n60],0
        xor     ax,ax
        int     60h
        cmp     ax,ANSWER60
        jne     cc_bad
        cmp     word ptr [n60],1
        jne     cc_bad

        ; A callback: not the parent's landing pad, which is slot 0 and
        ; held - so slot 1, two bytes on.
        mov     ax,[pm_cs]
        push    ds
        mov     di,OFFSET cbrmcs
        movzx   edi,di
        mov     si,OFFSET pmcb
        movzx   esi,si
        mov     ds,ax
        mov     ax,0303h
        int     31h
        pop     ds
        jc      cc_bad
        cmp     dx,2
        jne     cc_bad

        mov     ax,4C2Ah                ; 42
        int     21h
cc_bad:
        mov     ax,4C2Bh                ; 43
        int     21h

;--- /N: a /C of its own ----------------------------------------------
child_n:
        mov     si,OFFSET tail_c
        call    spawn
        jc      cn_bad
        cmp     ax,002Ah
        jne     cn_bad
        mov     ax,4C2Ch                ; 44
        int     21h
cn_bad:
        mov     ax,4C2Dh                ; 45
        int     21h

;--- /F: an invalid opcode, and no handler for it ---------------------
child_f:
        db      0Fh, 0Bh                ; UD2
        mov     ax,4C2Eh                ; (never: 46)
        int     21h

;=====================================================================
; pmswitch - into protected mode as a 16-bit client.  CF if there is no
;            host, or it said no.  Afterwards DS = ES = this program.
;=====================================================================
pmswitch:
        mov     ax,1687h
        int     2Fh
        or      ax,ax
        jnz     ps_no
        mov     [entry_off],di
        mov     [entry_seg],es
        push    cs
        pop     es
        mov     bx,si
        or      bx,bx
        jz      ps_go
        mov     ah,48h
        int     21h
        jc      ps_no
        mov     es,ax
ps_go:
        xor     ax,ax
        call    dword ptr [entry_off]
        jc      ps_no
        mov     [pm_ds],ds
        mov     [pm_cs],cs
        push    ds
        pop     es
        clc
        ret
ps_no:
        push    cs
        pop     es
        stc
        ret

;=====================================================================
; spawn - SI = a command tail: this program again with it, through
;         0300h's INT 21h 4B00h, and 4Dh's answer in AX.  CF if the
;         4Bh failed.
;=====================================================================
spawn:
        push    bx
        push    cx
        push    dx
        push    di
        mov     ax,[rm_seg]
        mov     word ptr [pb_env],0             ; ours
        mov     word ptr [pb_tail],si
        mov     word ptr [pb_tail+2],ax
        mov     word ptr [pb_fcb1],5Ch
        mov     word ptr [pb_fcb1+2],ax
        mov     word ptr [pb_fcb2],6Ch
        mov     word ptr [pb_fcb2+2],ax
        call    rmcs_clear
        mov     word ptr [rmcs+RMCS_EAX],4B00h
        mov     word ptr [rmcs+RMCS_EDX],OFFSET pathbuf
        mov     word ptr [rmcs+RMCS_EBX],OFFSET pb_env
        mov     ax,[rm_seg]
        mov     word ptr [rmcs+RMCS_DS],ax
        mov     word ptr [rmcs+RMCS_ES],ax
        call    rmint21
        jc      sp_fail
        test    byte ptr [rmcs+RMCS_FLAGS],1
        jnz     sp_fail
        call    rmcs_clear
        mov     word ptr [rmcs+RMCS_EAX],4D00h
        call    rmint21
        jc      sp_fail
        mov     ax,word ptr [rmcs+RMCS_EAX]
        pop     di
        pop     dx
        pop     cx
        pop     bx
        clc
        ret
sp_fail:
        pop     di
        pop     dx
        pop     cx
        pop     bx
        stc
        ret

;--- rmint21 - 0300h: INT 21h in real mode with the registers in rmcs -
rmint21:
        push    ax
        push    bx
        push    cx
        push    di
        mov     ax,0300h
        mov     bx,0021h
        xor     cx,cx
        mov     di,OFFSET rmcs
        movzx   edi,di
        int     31h
        pop     di
        pop     cx
        pop     bx
        pop     ax
        ret

;--- rmcs_clear - rmcs all zeros: the host's own real-mode stack -----
rmcs_clear:
        push    ax
        push    cx
        push    di
        mov     di,OFFSET rmcs
        mov     cx,RMCS_LEN
        xor     al,al
        cld
        rep     stosb
        pop     di
        pop     cx
        pop     ax
        ret

;=====================================================================
; newblock - BX = 64K units: 0501h, and a descriptor over the block.
;            AX = the selector, CF if either failed.
;=====================================================================
newblock:
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        mov     ax,0501h                ; BX:CX bytes
        xor     cx,cx
        int     31h
        jc      nb_out
        push    bx                      ; the linear address, BX:CX
        push    cx
        xor     ax,ax
        mov     cx,1
        int     31h
        pop     dx
        pop     cx
        jc      nb_out
        mov     bx,ax
        push    ax
        mov     ax,0007h                ; CX:DX the base
        int     31h
        pop     bx
        jc      nb_out
        push    bx
        mov     ax,0008h
        xor     cx,cx
        mov     dx,0FFFFh
        int     31h
        pop     ax
nb_out:
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        ret

;--- fillblk / chkblk - ES = a 64K block: each byte is its offset's low
;--- byte XOR A5h.  chkblk: CF if one is not.
fillblk:
        push    ax
        push    di
        xor     di,di
fb_one:
        mov     ax,di
        xor     al,0A5h
        mov     es:[di],al
        inc     di
        jnz     fb_one
        pop     di
        pop     ax
        ret
chkblk:
        push    ax
        push    di
        xor     di,di
cb_one:
        mov     ax,di
        xor     al,0A5h
        cmp     es:[di],al
        jne     cb_bad
        inc     di
        jnz     cb_one
        pop     di
        pop     ax
        clc
        ret
cb_bad:
        pop     di
        pop     ax
        stc
        ret

;--- largest - EAX = 0500h's largest free block ----------------------
largest:
        push    di
        mov     di,OFFSET freeinfo
        movzx   edi,di
        mov     ax,0500h
        int     31h
        mov     eax,dword ptr [freeinfo]
        pop     di
        ret

;--- fsgs_set / fsgs_chk - FS = our data, GS = the BIOS data area -----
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
; The handlers, in protected mode.  A code segment cannot be written
; through, so each finds the data selector in the code segment.
;=====================================================================
pm60:
        push    ds
        mov     ds,word ptr cs:[pm_ds]
        inc     word ptr [n60]
        pop     ds
        mov     ax,ANSWER60
        iret

; The callback procedure: DS:SI is the real-mode stack, ES:DI the
; structure.  It does the far return the caller made, by hand.
pmcb:
        cld
        lodsw
        mov     es:[di+RMCS_IP],ax
        lodsw
        mov     es:[di+RMCS_CS],ax
        add     word ptr es:[di+RMCS_SP],4
        push    ds
        mov     ds,word ptr cs:[pm_ds]
        inc     word ptr [ncb]
        pop     ds
        iret

;=====================================================================
        TQ_OWNPATH 80
        TQ_GOOD_TALLY dx
        TQ_BAD_TALLY dx
        TQ_TALLY bx

        TQ_PUTS_DPMI
        TQ_PUTC
        TQ_PUT4_SP

;=====================================================================
entry_off   dw  0
entry_seg   dw  0
rm_seg      dw  0
pm_ds       dw  0
pm_cs       dw  0
bdasel      dw  0
psel        dw  0
pblk        dw  0
cbseg       dw  0
cboff       dw  0
n60         dw  0
ncb         dw  0
ngood       dw  0
resptr      dw  0
before      dd  0
mode        db  0
fails       db  0
pb_env      dw  0
pb_tail     dd  0
pb_fcb1     dd  0
pb_fcb2     dd  0
tail_c      db  3,' /C',0Dh
tail_n      db  3,' /N',0Dh
tail_f      db  3,' /F',0Dh
rmcs        db  RMCS_LEN dup (0)
cbrmcs      db  RMCS_LEN dup (0)
freeinfo    db  30h dup (0)
pathbuf     db  80 dup (0)
results     db  12 dup('$')

msg_hi      db  13,10,'DPMINEST - a client whose program starts clients '
            db  'of its own',13,10,13,10,'$'
msg_t1      db  ' 1 into protected mode, and its own      $'
msg_t2      db  ' 2 a child client: 42                $'
msg_t3      db  ' 3 its own, as it left them              $'
msg_t4      db  ' 4 its callback still answers        $'
msg_t5      db  ' 5 five more, and memory back        $'
msg_t6      db  ' 6 a child with a client: 44         $'
msg_t7      db  ' 7 a child that faults: ended        $'
msg_t8      db  ' 8 its own, after all of it              $'
msg_nodpmi  db  'no DPMI host (skipped)',13,10,'$'
msg_ok      db  ' ok',13,10,'$'
msg_bad     db  ' FAILED',13,10,'$'
msg_res     db  13,10,'Result: ','$'
msg_crlf    db  13,10,'$'
msg_pass    db  'DPMINEST: all checks passed',13,10,'$'
msg_fail    db  'DPMINEST: FAILURES',13,10,'$'

_DN     ENDS
        END     start
