;=====================================================================
; RMCON2.INC - the console calls that need the room behind the stack
; slots: 04h and 05h, 09h, 0Ah's line editor, and DOS's cooked output
; through handle 1 (rd_outt), which 01h, 02h, 09h and 0Ah share.  The
; rest of the console is RMCON.INC, in front.  (2026-12-10)
;=====================================================================

;---------------------------------------------------------------------
; rd_h1scr - ZF set if handle 1 is the screen: CON, or no handle 1 at
;            all (con_write).  All registers preserved.
;---------------------------------------------------------------------
rd_h1scr:
        pushad
        push    ds
        push    cs
        pop     ds
        mov     bx,1
        call    sft_get                 ; -> SI
        jc      rhs_scr
        call    sft_isnet
        je      rhs_not                 ; a redirector's file
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jz      rhs_not
        cmp     byte ptr [si+SFT_DRIVE],DEV_CON
        jmp     short rhs_out           ; ZF: CON
rhs_not:
        or      sp,sp                   ; ZF clear
        jmp     short rhs_out
rhs_scr:
        cmp     sp,sp                   ; ZF set
rhs_out:
        pop     ds
        popad
        ret

;---------------------------------------------------------------------
; rd_outt - DL through handle 1 as DOS's cooked character output puts
;           it - 01h's and 0Ah's echo, 02h, 09h: DOS's column counted
;           wherever handle 1 goes, a TAB as spaces to that count's next
;           eighth column, and each character on paper too while ^P has
;           the echo on.  The kernel's dos_outt.  All registers
;           preserved.
;
; MS-DOS 6.22 makes a TAB spaces in a file and down a serial port as on
; the screen, and counts what goes there (measured, KERN3\src\K3TB2.ASM,
; 2026-12-10).
;---------------------------------------------------------------------
rd_outt:
        call    rd_h1scr
        je      con_outp                ; the screen: con_out counts
        cmp     dl,9
        je      rot_tab
        pushad
        push    ds
        push    es
        push    cs
        pop     ds
        call    con_count
        mov     [rd_conch],dl
        push    cs
        pop     es
        mov     di,OFFSET rd_conch
        mov     ecx,1
        call    con_write
        pop     es
        pop     ds
        popad
        jmp     con_echo                ; only while handle 1 is a device
rot_tab:
        push    cx
        push    dx
        call    con_tabn
        mov     dl,' '
rot_lp:
        call    rd_outt
        loop    rot_lp
        pop     dx
        pop     cx
        ret

;---------------------------------------------------------------------
; con_cooks - ECX bytes at ES:DI to the screen as a cooked write puts
;             them, each on paper too with ^P (con_outp).  All
;             registers preserved.
; con_cnts  - DOS's column moved over the ECX bytes at ES:DI, written
;             somewhere else than the screen (con_count).  All
;             registers preserved.
;---------------------------------------------------------------------
con_cooks:
        pushad
        jecxz   ccs_out
ccs_lp:
        mov     dl,es:[di]
        call    con_outp
        inc     di
        loop    ccs_lp
ccs_out:
        popad
        ret

con_cnts:
        pushad
        jecxz   cnt_out
cnt_lp:
        mov     dl,es:[di]
        call    con_count
        inc     di
        loop    cnt_lp
cnt_out:
        popad
        ret

;=====================================================================
; 04h / 05h - a byte to AUX (COM1) and to PRN (LPT1).  DL = the byte.
;
; AS THE KERNEL'S, and they were missing here until 2026-12-10, so a
; program in a DOS box under Windows that printed through 05h was told
; nothing and printed nothing.  The keyboard is looked at first, as
; MS-DOS's STATCHK.  05h is one character on its own, as ^P's echo is:
; the printer's status, then the byte, each asked about if refused, with
; the echo's rules for the question (rd_chrout, DEV_CON).  A refusal
; is the critical error; a Fail loses the byte and the call still ends
; well, as neither call has an error to give - an Abort ends the
; program.
;=====================================================================
fn04:
        call    con_statchk
        mov     ah,[rd_cerr]            ; as the call found it
        mov     al,byte ptr [bp+F_DX]
        mov     bl,DEV_AUX
        xor     dx,dx                   ; COM1
        call    rd_chrout
        test    byte ptr [rd_cerr],RCE_ABORT
        jnz     f04_out
        mov     [rd_cerr],ah            ; a Fail is not the call's
f04_out:
        jmp     i21_ok

fn05:
        call    con_statchk
        mov     al,byte ptr [bp+F_DX]
        mov     bl,DEV_CON              ; one character on its own, to LPT1
        xor     dx,dx                   ; (a Fail to it is not the call's)
        call    rd_chrout
        jmp     i21_ok

;=====================================================================
; 09h - write the $-terminated string at DS:DX, through handle 1 as
;       cooked output: to the screen as a cooked write to CON; to a
;       file or another device the runs between TABs a write each, a
;       TAB as spaces (rd_outt) and DOS's column counted, as MS-DOS
;       6.22's 09h (K3TB2.ASM).  Until 2026-12-10 a file got the TAB.
;=====================================================================
fn09:
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
        xor     ecx,ecx                 ; up to the dollar
f09_len:
        cmp     byte ptr es:[di],'$'
        je      f09_have
        inc     di
        inc     cx
        jnz     f09_len                 ; 64K without one: enough
f09_have:
        call    con_outchk              ; the keyboard every 64th, as 02h
        mov     di,[bp+F_DX]
        call    rd_h1scr
        jne     f09_run
        call    con_cooks
        jmp     short f09_end
f09_run:
        jecxz   f09_end
        xor     bx,bx
f09_scan:
        cmp     bx,cx
        jae     f09_wr
        cmp     byte ptr es:[di+bx],9
        je      f09_wr
        inc     bx
        jmp     short f09_scan
f09_wr:
        or      bx,bx
        jz      f09_tab
        push    ecx
        movzx   ecx,bx
        call    con_write
        call    con_cnts
        call    con_echos
        pop     ecx
        add     di,bx
        sub     cx,bx
        jmp     short f09_run
f09_tab:
        mov     dl,9
        call    rd_outt
        inc     di
        dec     cx
        jmp     short f09_run
f09_end:
        mov     byte ptr [bp+F_AX],'$'
        jmp     i21_ok

;=====================================================================
; 0Ah - buffered input at DS:DX.  [0] = room, [1] = how much was read,
;       [2..] = the text, ending in a carriage return.
;
; THE KERNEL'S EDITOR, MS-DOS 6.22's (fn0A in INT21.INC says it key by
; key; measured, KERN3\src\K30A.ASM, 2026-12-10).  The buffer as it
; comes is the template, if its count is less than its room and a CR
; follows the text; the line is built in r0a_line and the buffer gets it
; at Enter.  F1 and Right copy one of the template, F2 x up to x, F3 the
; rest, F4 x skips up to x, Del skips one, Ins inserts, F5 makes the
; line the template ("@" and a new line), Esc gives the line up ("\"
; and a new line), F6 types a ^Z and F7 a 00h; BS, DEL and Left rub out,
; a TAB by as many as 6.22 does; ^J is a new line kept out of the
; buffer; a control code is shown "^A".  The echo goes through handle 1
; (rd_outt).  The keys are the keyboard's, as all of this DOS's console
; calls read them.  Until 2026-12-10 there was no template, an extended
; key's scan code went into the line as a character - F1 was ";" - and
; control keys were dropped.
;
; A ^C WHOSE INT 23h HANDLER GOES BACK STARTS THE CALL AGAIN, as MS-DOS
; 6.22 restarts it (measured, KERN3\src\K3CC.ASM: "ab" ^C "c" gives
; "c", and the template is the buffer's again) and as the kernel's DOS
; box does: con_break comes to r0a_again, which puts the stack back as
; it was when the call came in.  The line went on until 2026-12-10.
;=====================================================================
r0a_again:
        mov     sp,bp
        sub     sp,cs:[r0a_bpsp]
fn0A:
        mov     ax,bp                   ; where the stack is, for r0a_again
        sub     ax,sp
        mov     cs:[r0a_bpsp],ax
        mov     ax,[bp+F_DX]
        mov     word ptr [r0a_buf],ax
        mov     ax,[bp+F_DS]
        mov     word ptr [r0a_buf+2],ax
        les     bx,[r0a_buf]
        mov     al,es:[bx]              ; room, with the CR
        or      al,al
        jz      r0a_done
        dec     al
        mov     [r0a_room],al
        movzx   si,byte ptr es:[bx+1]   ; the template: the count less than
        mov     ax,si                   ; the room, and a CR after the text
        cmp     al,es:[bx]
        jae     r0a_notmpl
        cmp     byte ptr es:[bx+si+2],13
        je      r0a_tmpl
r0a_notmpl:
        xor     al,al
r0a_tmpl:
        mov     [r0a_tlen],al
r0a_new:                                ; a line begins, or begins again
        mov     al,[rd_carpos]
        mov     [r0a_col],al
        xor     al,al
        mov     [r0a_n],al
        mov     [r0a_tp],al
        mov     [r0a_ins],al
        call    r0a_get
        cmp     al,10                   ; a LF first is not part of a line
        jne     r0a_have
r0a_key:
        call    r0a_get
r0a_have:
        or      al,al
        jz      r0a_ext
        cmp     al,6                    ; ^F: nothing
        je      r0a_key
        cmp     al,8
        je      r0a_bs
        cmp     al,7Fh
        je      r0a_bs
        cmp     al,13
        je      r0a_cr
        cmp     al,10
        je      r0a_lf
        cmp     al,1Bh
        je      r0a_kill
r0a_save:                               ; AL into the line, shown
        movzx   si,byte ptr [r0a_n]
        mov     dx,si
        cmp     dl,[r0a_room]
        jae     r0a_full
        mov     [r0a_line+si],al
        inc     byte ptr [r0a_n]
        call    r0a_show
        cmp     byte ptr [r0a_ins],0
        jne     r0a_key                 ; inserting: the template stays put
        mov     dl,[r0a_tp]
        cmp     dl,[r0a_tlen]
        jae     r0a_key
        inc     byte ptr [r0a_tp]       ; typing over the template
        jmp     short r0a_key
r0a_full:
        mov     dl,7                    ; the bell, and the key is lost
        call    rd_outt
        jmp     short r0a_key
r0a_ext:                                ; AH = the key's scan code
        mov     si,OFFSET r0a_keys
r0a_xlp:
        cmp     byte ptr [si],0
        je      r0a_key                 ; not an editing key: nothing
        cmp     ah,[si]
        je      r0a_xgo
        add     si,3
        jmp     short r0a_xlp
r0a_xgo:
        jmp     word ptr [si+1]

r0a_f6:
        mov     al,1Ah                  ; F6: a ^Z, typed
        jmp     short r0a_save
r0a_f7:
        xor     al,al                   ; F7: a 00h, typed
        jmp     short r0a_save
r0a_inskey:
        not     byte ptr [r0a_ins]
        jmp     short r0a_key
r0a_skip1:                              ; Del: one of the template passed
        mov     al,[r0a_tp]
        cmp     al,[r0a_tlen]
        jae     r0a_key
        inc     byte ptr [r0a_tp]
        jmp     r0a_key
r0a_skipto:                             ; F4 x: the template passed over up
        call    r0a_find                ; to the next x
        jc      r0a_kj
        add     [r0a_tp],cl
r0a_kj:
        jmp     r0a_key
r0a_copy1:                              ; F1, Right: one of the template
        mov     cx,1
        jmp     short r0a_copyn
r0a_copyall:                            ; F3: the rest of it
        mov     cl,[r0a_tlen]
        sub     cl,[r0a_tp]
        xor     ch,ch
        jmp     short r0a_copyn
r0a_copyto:                             ; F2 x: up to the next x
        call    r0a_find
        jc      r0a_kj
r0a_copyn:                              ; CX of the template into the line
        mov     byte ptr [r0a_ins],0    ; (any copy ends inserting)
r0a_cplp:
        jcxz    r0a_kj
        mov     dl,[r0a_n]
        cmp     dl,[r0a_room]
        jae     r0a_kj                  ; the line is full
        movzx   si,byte ptr [r0a_tp]
        mov     dx,si
        cmp     dl,[r0a_tlen]
        jae     r0a_kj                  ; the template is used up
        les     bx,[r0a_buf]
        mov     al,es:[bx+si+2]
        movzx   si,byte ptr [r0a_n]
        mov     [r0a_line+si],al
        inc     byte ptr [r0a_n]
        inc     byte ptr [r0a_tp]
        call    r0a_show
        dec     cx
        jmp     short r0a_cplp

r0a_bs:                                 ; BS, DEL, Left: the last one off
        movzx   si,byte ptr [r0a_n]
        or      si,si
        jz      r0a_bsback
        dec     si
        mov     ax,si
        mov     [r0a_n],al
        mov     al,[r0a_line+si]
        mov     cx,1                    ; the cells it took: one...
        cmp     al,20h
        jae     r0a_rub
        cmp     al,14h
        je      r0a_rub
        cmp     al,15h
        je      r0a_rub
        inc     cx                      ; ...two for "^X"...
        cmp     al,9
        jne     r0a_rub
        call    r0a_tabw                ; ...a TAB's spaces
r0a_rub:
        jcxz    r0a_bsback
        mov     dl,8
        call    rd_outt
        mov     dl,' '
        call    rd_outt
        mov     dl,8
        call    rd_outt
        loop    r0a_rub
r0a_bsback:
        cmp     byte ptr [r0a_ins],0    ; and the template one back
        jne     r0a_kj
        cmp     byte ptr [r0a_tp],0
        je      r0a_kj
        dec     byte ptr [r0a_tp]
        jmp     r0a_key

r0a_lf:                                 ; ^J: a new line on the screen, and
        mov     dl,13                   ; nothing in the buffer
        call    rd_outt
        mov     dl,10
        call    rd_outt
        jmp     r0a_key

r0a_reedit:                             ; F5: "@", and what is typed is the
        mov     dl,'@'                  ; template from here on
        call    rd_outt
        mov     cl,[r0a_n]
        mov     [r0a_tlen],cl
        xor     ch,ch
        jcxz    r0a_putnew
        les     di,[r0a_buf]
        add     di,2
        mov     si,OFFSET r0a_line
        cld
        rep     movsb
        jmp     short r0a_putnew
r0a_kill:                               ; Esc: "\", and the line given up
        mov     dl,'\'
        call    rd_outt
r0a_putnew:                             ; a new line, under where this one
        mov     dl,13                   ; began, and the typing again
        call    rd_outt
        mov     dl,10
        call    rd_outt
        movzx   cx,byte ptr [r0a_col]
        jcxz    r0a_pngo
        mov     dl,' '
r0a_pnlp:
        call    rd_outt
        loop    r0a_pnlp
r0a_pngo:
        jmp     r0a_new

r0a_cr:                                 ; Enter: the CR echoed, and the line
        mov     dl,13                   ; and its CR the caller's
        call    rd_outt
        movzx   cx,byte ptr [r0a_n]
        les     di,[r0a_buf]
        mov     es:[di+1],cl
        mov     si,cx
        mov     byte ptr [r0a_line+si],13
        inc     cx
        add     di,2
        mov     si,OFFSET r0a_line
        cld
        rep     movsb
        mov     byte ptr [r0a_n],0      ; nothing for con_idle to keep now
r0a_done:
        jmp     i21_ok

;--- r0a_get - the next key -> AX: AL the character, or AL = 0 and AH
;--- the scan code of a key that has none.  ^C breaks (con_break), and a
;--- handler that comes back starts the call again (r0a_again).  ^S and
;--- ^P are DOS's (con_inck).  Every other register kept.  The line and
;--- its state wait on this call's stack while Windows runs another box
;--- (con_idle, RMCON.INC).
r0a_get:
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    es
r0g_again:
        call    con_inck
        cmp     al,3
        jne     r0g_key
        call    con_break               ; back only if not inside 0Ah
        jmp     short r0g_again
r0g_key:
        or      al,al
        jnz     r0g_back
        call    con_inck                ; the scan code, owed (con_pend)
        mov     ah,al
        xor     al,al
r0g_back:
        pop     es
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        ret

;--- r0a_show - AL, a character put in the line, shown as 6.22 shows it:
;--- from a space up as it is, a TAB as spaces, 14h and 15h as their
;--- glyphs, any other control code "^" and its letter.  Through handle
;--- 1 (rd_outt).  All registers preserved.
r0a_show:
        push    dx
        mov     dl,al
        cmp     al,20h
        jae     r0s_put
        cmp     al,9
        je      r0s_put
        cmp     al,14h
        je      r0s_put
        cmp     al,15h
        je      r0s_put
        mov     dl,'^'
        call    rd_outt
        mov     dl,al
        or      dl,40h
r0s_put:
        call    rd_outt
        pop     dx
        ret

;--- r0a_tabw - CX = the cells to rub out for the TAB at r0a_line+SI, as
;--- the kernel's f0A_tabw: the characters back to the TAB before it - or
;--- to the line's start, and the column it began in - and one more for
;--- each control code among them; 8 less that modulo 8.
r0a_tabw:
        push    ax
        push    si
        xor     cx,cx
r0t_lp:
        or      si,si
        jz      r0t_start
        dec     si
        mov     al,[r0a_line+si]
        cmp     al,9
        je      r0t_have
        inc     cx
        cmp     al,20h
        jae     r0t_lp
        inc     cx                      ; a control code: one more
        jmp     short r0t_lp
r0t_start:
        mov     al,[r0a_col]
        xor     ah,ah
        add     cx,ax
r0t_have:
        and     cx,7
        neg     cx
        add     cx,8
        pop     si
        pop     ax
        ret

;--- r0a_find - the key typed after F2 or F4, looked for in the template
;--- from the character after the next one -> CX = how far ahead of the
;--- template's place it is; CF if it is not there, or the key has no
;--- character (dropped).  AX, BX, SI and ES are used.
r0a_find:
        call    r0a_get
        or      al,al
        jz      r0f_no
        movzx   si,byte ptr [r0a_tp]
        mov     cl,[r0a_tlen]
        sub     cl,[r0a_tp]
        xor     ch,ch                   ; what is left of the template
        cmp     cx,1
        jbe     r0f_no                  ; nothing after the next one
        dec     cx
        les     bx,[r0a_buf]
r0f_lp:
        inc     si
        cmp     es:[bx+si+2],al
        je      r0f_yes
        loop    r0f_lp
r0f_no:
        stc
        ret
r0f_yes:
        movzx   cx,byte ptr [r0a_tp]
        neg     cx
        add     cx,si
        clc
        ret

r0a_keys    db  3Bh                     ; the keys with no character
            dw  r0a_copy1               ; F1
            db  4Dh
            dw  r0a_copy1               ; Right
            db  3Ch
            dw  r0a_copyto              ; F2
            db  3Dh
            dw  r0a_copyall             ; F3
            db  3Eh
            dw  r0a_skipto              ; F4
            db  3Fh
            dw  r0a_reedit              ; F5
            db  40h
            dw  r0a_f6                  ; F6
            db  41h
            dw  r0a_f7                  ; F7
            db  4Bh
            dw  r0a_bs                  ; Left
            db  52h
            dw  r0a_inskey              ; Ins
            db  53h
            dw  r0a_skip1               ; Del
            db  0
r0a_state   LABEL BYTE                  ; what r0a_get puts by - in this
r0a_buf     dd  0                       ; order, the line last: the caller's
r0a_bpsp    dw  0                       ; buffer, BP less SP as 0Ah came in,
r0a_col     db  0                       ; where the line began (rd_carpos),
r0a_room    db  0                       ; the characters it can hold, the
r0a_tlen    db  0                       ; template's length and the place in
r0a_tp      db  0                       ; it, the characters typed, FFh while
r0a_n       db  0                       ; inserting
r0a_ins     db  0
r0a_line    db  256 dup (0)             ; the line as it is typed
