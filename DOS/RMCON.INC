;=====================================================================
; RMCON.INC - the console, and the character calls that go through it
;
; Everything here is the BIOS underneath: INT 10h AH=0Eh out, INT 16h
; in.  That is not a shortcut, it is the only choice - while Windows
; owns the machine it owns the video hardware too, and a console that
; wrote screen memory directly would be writing into whatever mode
; Windows has the adapter in.  The BIOS is the one path that is still
; the BIOS afterwards.
;
; A TAB IS SPACES WHERE DOS COOKS ITS OUTPUT, as MS-DOS 6.22 has it
; (the kernel's con_put and dos_outt; measured, KERN3\src\K3TAB.ASM and
; K3TB2.ASM): 02h, 09h, a cooked write to CON and the echoes make it
; spaces to the next eighth column OF DOS'S OWN COUNT (rd_carpos) - the
; characters it has written since its last CR, a BS one back, a control
; code's glyph not counted, whatever handle 1 is - and 06h, a raw write
; to CON and INT 29h draw its glyph.  AH=0Eh does carriage return, line
; feed, backspace and bell and draws a glyph for a TAB.  Until 2026-12-10
; every path made spaces, to the next eighth column of the cursor.
;=====================================================================

;---------------------------------------------------------------------
; con_out - DL = the character, to the console as a cooked write puts
;           it: counted (con_count), a TAB as spaces.  All registers
;           preserved.
; con_raw - DL to the console as it is (06h, INT 29h, a raw write): a
;           TAB its glyph, and nothing counted.  All registers preserved.
;---------------------------------------------------------------------
con_out:
        push    ax
        push    bx
        push    cx
        push    dx
        cmp     dl,9
        jne     co_one
        call    con_tabn
        mov     dl,' '
co_tab:
        push    cx
        call    con_count
        call    co_raw
        pop     cx
        loop    co_tab
        jmp     short co_done
co_one:
        call    con_count
        jmp     short co_put
con_raw:
        push    ax
        push    bx
        push    cx
        push    dx
co_put:
        call    co_raw
co_done:
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

;--- con_count - rd_carpos, DOS's column, for DL written cooked: from a
;--- space up one on, but DEL; CR back to 0; BS one back; any other code -
;--- its glyph - nothing, as the kernel's con_count.  Everything kept.
con_count:
        cmp     dl,20h
        jb      cct_ctl
        cmp     dl,7Fh
        je      cct_out
        inc     byte ptr cs:[rd_carpos]
        ret
cct_ctl:
        cmp     dl,13
        jne     cct_bs
        mov     byte ptr cs:[rd_carpos],0
        ret
cct_bs:
        cmp     dl,8
        jne     cct_out
        dec     byte ptr cs:[rd_carpos]
cct_out:
        ret

;--- con_tabn - CX = the spaces a TAB is now, 1 to 8: to the next eighth
;--- column of rd_carpos
con_tabn:
        mov     cl,cs:[rd_carpos]
        and     cx,7
        neg     cx
        add     cx,8
        ret

co_raw:
        ; A LOADED CON - ANSI.SYS - takes it instead, when there is one
        ; (drv_coninit, RMDEV.INC).
        cmp     word ptr cs:[rd_condrv+2],0
        jne     co_drv
        push    ax
        push    bx
        mov     al,dl
        mov     ah,0Eh
        mov     bx,0007h
        int     10h
        pop     bx
        pop     ax
        ret
co_drv:
        jmp     drv_putc

;---------------------------------------------------------------------
; con_in - a character from the keyboard into AL, waiting for one.
;
; An extended key arrives from the BIOS as AL=0 with the scan code in
; AH, and DOS hands that to a program as TWO calls: a zero, and then
; the scan code.  The pending byte below is that second call, and it is
; why every path in has to come through here.
;
; THE BREAK KEY IS A MARK AND NOT A KEY.  INT 1Bh is still the kernel's
; handler down here (GNLS_BRKSTUB, PMDOS.INC), and like IO.SYS's it
; marks the key and no more (RL_BRKFLAG): that mark is the ^C, read
; before anything in the BIOS's buffer, and the 0000h the BIOS leaves
; behind it is skipped - so a program whose own INT 1Bh did not pass
; the call on gets no ^C, as under MS-DOS (mscon.asm, CHRIN).  And
; Ctrl+PrtSc, 7200h, is ^P.
;---------------------------------------------------------------------
con_in:
        push    bx
        cmp     byte ptr [con_pend],0
        je      ci_wait
        mov     al,[con_pend]
        mov     byte ptr [con_pend],0
        pop     bx
        ret
ci_wait:
        call    con_marked
        jnz     ci_break
        mov     ah,01h
        call    con_kbd                 ; (RMCON2.INC: 11h and 10h on a
        jnz     ci_take                 ; 101-key BIOS)
        call    con_kwait
        jmp     short ci_wait
ci_take:
        xor     ah,ah
        call    con_kbd
        or      ax,ax                   ; the Break key's leftover
        jz      ci_wait
        cmp     ax,7200h
        je      ci_prtsc
        or      al,al
        jnz     ci_have
        mov     [con_pend],ah           ; the scan code, next time round
        xor     al,al
        jmp     short ci_have
ci_prtsc:
        mov     al,'P' - '@'
        jmp     short ci_have
ci_break:
        call    con_unmark
        mov     al,3
ci_have:
        pop     bx
        ret

;---------------------------------------------------------------------
; con_idle  - one pass of waiting for a key.
; con_kwait - the same, but the pass lasts until the BIOS has a key or
;             the Break key's mark is waiting (con_in, con_inck).
; Both keep every register.
;
; WAIT BY SAYING SO.  A DOS with nothing to do calls INT 28h, which is
; where a TSR gets its turn and, under Windows, where DOSMGR lets another
; virtual machine run while this one waits for a key.  That other
; machine may call this DOS, so the process state is published before
; the call and read back after it - see sda_sync in RMINFO.INC.  Without
; the INT 28h a DOS box waiting at a prompt holds InDOS at one and
; Windows waits with it.
;---------------------------------------------------------------------
;
; 0Ah'S LINE WAITS ON THIS STACK, and DOS's column with it.  RMDOS has one
; copy of them (r0a_state, RMCON2.INC; rd_carpos), where MS-DOS has one
; for each box - Windows instances its CARPOS, STARTPOS and INBUF - and
; another box's call may use them while this one waits: two boxes, each
; at its prompt.  So they are put by before the INT 28h and back after
; it, by every waiter, which is right because each puts back its own
; before it looks at them again.  (Until 2026-12-10 0Ah kept its line on
; the stack itself.)  The column is each box's under enhanced mode too
; (rd_sisin, RMCON2.INC); the copy here is the same byte, kept.
;
; THE KEY IS WAITED FOR OUTSIDE THE CRITICAL SECTION (2026-12-22), as
; MS-DOS waits: DOS 4.0's STATCHK polls the keyboard and calls INT 28h
; with no EnterCrit round either (CTRLC.ASM, STATCHK and SPOOLINT), and
; 6.22 with SHARE, traced, takes none in 0Ah's wait or a cooked read's.
; RMDOS took the section back after every INT 28h and asked the BIOS
; for the key holding it.  Now the section is let go once, the BIOS is
; asked between INT 28h's, and the section is taken back when there is
; something to read.  Nothing in the loop writes RMDOS's own data.
; (B58.TXT.  It does not cure the crash of AFTER-REVIEW item 58, which
; is QEMU's BIOS: B58.TXT sections 2 and 4.)
con_kwait:
        push    ax
        mov     ah,1                    ; wait here for the key
        jmp     short cid_go
con_idle:
        push    ax
        xor     ah,ah                   ; one INT 28h
cid_go:
        push    cx
        push    dx
        push    si
        push    di
        push    es
        push    ds
        push    cs
        pop     ds
        mov     dl,[rd_carpos]
        push    dx
        mov     cx,OFFSET r0a_line      ; the state, and the line so far
        sub     cx,OFFSET r0a_state
        add     cl,[r0a_n]
        adc     ch,0
        sub     sp,cx
        mov     di,sp
        push    cx
        push    ss
        pop     es
        mov     si,OFFSET r0a_state
        cld
        rep     movsb
        call    sda_sync
        mov     al,[rd_errmode]         ; read while the section is ours
        call    crit_out                ; another machine may have DOS
        ; NO INT 28h WHILE AN INT 24h HANDLER WAITS for its key through
        ; 01h-0Ch: MS-DOS 6.22 calls none then, at the prompt or in a
        ; Windows box (DOS4SRC dos\ctrlc.asm, SPOOLINT, tests ErrorMode;
        ; measured, FS63.TXT N4).  One went after every poll until
        ; 2026-12-23 (AFTER-REVIEW.TXT 62 N4).
cid_pass:
        or      al,al
        jnz     cid_quiet
        push    ax
        int     28h                     ; while this one waits
        pop     ax
cid_quiet:
        or      ah,ah
        jz      cid_back
        call    con_marked
        jnz     cid_back
        push    ax
        mov     ah,01h
        call    con_kbd
        pop     ax
        jz      cid_pass
cid_back:
        call    crit_in
        call    sda_pull
        pop     cx
        mov     dx,cx
        mov     si,sp
        push    ss
        pop     ds
        push    cs
        pop     es
        mov     di,OFFSET r0a_state
        cld
        rep     movsb
        push    cs
        pop     ds
        add     sp,dx
        pop     dx
        mov     [rd_carpos],dl
        pop     ds
        pop     es
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     ax
        ret

;---------------------------------------------------------------------
; con_marked - ZF clear if the Break key's mark is waiting (con_in).
;              Flags only.
; con_unmark - take the mark.  All registers and flags preserved.
;---------------------------------------------------------------------
con_marked:
        push    es
        mov     es,word ptr cs:[rd_lowseg]
        cmp     byte ptr es:[RL_BRKFLAG],0
        pop     es
        ret
con_unmark:
        push    es
        mov     es,word ptr cs:[rd_lowseg]
        mov     byte ptr es:[RL_BRKFLAG],0
        pop     es
        ret

;---------------------------------------------------------------------
; con_stat - ZF clear if a character is waiting.  AL = it, unconsumed,
;            as con_in will read it: 03h for the Break key's mark, 10h
;            for Ctrl+PrtSc.  The Break key's 0000h is taken out of the
;            way and the buffer looked at again, as MS-DOS's CON does
;            (mscon.asm, CON$RDND).
;---------------------------------------------------------------------
con_stat:
        cmp     byte ptr [con_pend],0
        jne     cs_yes
        mov     al,3
        call    con_marked
        jnz     cs_yes
        push    bx
cs_again:
        mov     ah,01h
        call    con_kbd
        jz      cs_none
        or      ax,ax
        jnz     cs_key
        xor     ah,ah                   ; a Break's 0000h: gone
        call    con_kbd
        jmp     short cs_again
cs_key:
        pop     bx
        cmp     ax,7200h
        jne     cs_yes
        mov     al,'P' - '@'
cs_yes:
        or      sp,sp                   ; ZF = 0, and nothing else touched
        ret
cs_none:
        pop     bx
        cmp     sp,sp                   ; ZF = 1
        ret

R0A_3F      EQU 0BFh                    ; the frame's AH while 3Fh's line is
                                        ; typed (rd_conln)

;---------------------------------------------------------------------
; con_break - AL = a character just read.  If it is Ctrl-C and
;             checking is on, run the program's INT 23h.
;
; INT 23h RETURNING is the interesting case and the one that gets
; forgotten: a handler may simply IRET, which means "carry on", and
; the call that was interrupted has to finish normally.  Only a
; handler that terminates does not come back here.
;---------------------------------------------------------------------
con_break:
        cmp     al,3
        jne     cb_no
        push    ax
        mov     dl,'^'
        call    con_outp
        mov     dl,'C'
        call    con_outp
        mov     dl,13
        call    con_outp
        mov     dl,10
        call    con_outp
con_brk23:                              ; (rd_auxbrk, RMCON2.INC: the ^C
        push    word ptr cs:[r0a_bpsp]  ; was said at the terminal; AX on
        int     23h                     ; the stack.)  r0a_bpsp kept: a
        pop     word ptr cs:[r0a_bpsp]  ; handler that reads a line moves it
        pop     ax
        cmp     byte ptr [bp+F_AX+1],0Ah        ; a handler that went back
        je      r0a_again               ; during 0Ah: the call starts again
        cmp     byte ptr [bp+F_AX+1],R0A_3F     ; (RMCON2.INC), during 3Fh's
        je      rcl_again               ; line: the line starts again
cb_no:
        ret

;---------------------------------------------------------------------
; con_chkc - a ^C at the front of the BIOS's buffer is taken, and
;            con_break runs the program's INT 23h.  Anything else
;            waiting is left there.  All registers preserved.
;
; The kernel's brk_check, and MS-DOS's DSKSTATCHK: only at the
; outermost level, the keyboard and not standard input, only the key at
; the front - and the Break key's mark even with half an extended key
; owed.
;
; con_chkin is con_chkc for a read through handle 0 (rd_byte0 and
; rd_auxget, RMCON2.INC), but not for 07h's and 06h's ([rd_inraw]),
; which take a ^C as a key.
;---------------------------------------------------------------------
con_chkin:
        cmp     byte ptr [rd_inraw],0
        jne     ckc_out
con_chkc:
        cmp     byte ptr [rd_indos],1
        jne     ckc_out
        push    ax
        push    bx
        push    dx
        call    con_marked
        jnz     ckc_take                ; the Break key
        cmp     byte ptr [con_pend],0
        jne     ckc_no                  ; a scan code is owed first
        mov     ah,01h
        call    con_kbd
        jz      ckc_no
        cmp     al,3
        jne     ckc_no
ckc_take:
        mov     byte ptr [con_pend],0
        call    con_in                  ; the mark or the key: 03h either way
        call    con_break
ckc_no:
        pop     dx
        pop     bx
        pop     ax
ckc_out:
        ret

;---------------------------------------------------------------------
; con_statchk - the kernel's stat_check, MS-DOS's STATCHK: con_chkc,
;               and then ^S or ^P at the front of the buffer, either of
;               which is taken.  ^S holds everything until another key
;               is pressed, and that key is taken too unless it is ^P
;               (the echo turns over) or a ^C (a break); ^P turns the
;               printer echo on or off (con_echo).  CF set if a key was
;               taken here.  All registers preserved.
;
; The keyboard is what RMDOS's console calls read, whatever standard
; input is, and so it is what this looks at.
;---------------------------------------------------------------------
con_statchk:
        call    con_chkc
        cmp     byte ptr [con_pend],0
        jne     csk_no                  ; Alt+Q's and Alt+R's scan codes
        push    ax                      ; are ^P's and ^S's
        push    dx
        call    con_stat
        jz      csk_none
        cmp     al,'S' - '@'
        je      csk_stop
        cmp     al,'P' - '@'
        jne     csk_none
        call    con_in                  ; the ^P
        cmp     al,3
        je      csk_go                  ; ...or the Break key, which got
        not     byte ptr [rd_pflag]     ; there first (stat_check says how)
        jmp     short csk_took
csk_stop:
        call    con_in                  ; the ^S
        cmp     al,3
        je      csk_go                  ; ...or the Break key
        call    con_in                  ; and the key that ends the wait,
        mov     byte ptr [con_pend],0   ; taken whole
        cmp     al,'P' - '@'
        jne     csk_go
        not     byte ptr [rd_pflag]
        jmp     short csk_took
csk_go:
        cmp     byte ptr [rd_indos],1   ; con_chkc's rules for a ^C
        jne     csk_took
        call    con_break
csk_took:
        pop     dx
        pop     ax
        stc
        ret
csk_none:
        pop     dx
        pop     ax
csk_no:
        clc
        ret

;---------------------------------------------------------------------
; con_inck - con_in for 01h, 08h, 0Ah and a read of CON in cooked mode,
;            which leave ^S, ^P and ^C at the front to con_statchk
;            while they wait, as MS-DOS's 08h does.  06h and 07h read
;            them as keys.
;---------------------------------------------------------------------
con_inck:
        cmp     byte ptr [con_pend],0
        jne     con_in
cik_wait:
        call    con_stat
        jnz     cik_key
        call    con_kwait
        jmp     short cik_wait
cik_key:
        call    con_statchk
        jc      cik_wait                ; that one was DOS's
        call    con_stat
        jz      cik_wait                ; ...and so was a ^C con_chkc took
        jmp     con_in

;---------------------------------------------------------------------
; con_outchk - CX more characters are going to the screen through 02h,
;              09h or a write to CON.  Each 64th looks at the keyboard
;              (con_statchk), BREAK ON or OFF, as MS-DOS's OUTT does: it
;              is how ^C stops DIR and TYPE with BREAK OFF, and ^S holds
;              them.  All registers preserved.
;---------------------------------------------------------------------
con_outchk:
        push    ax
        mov     ax,[rd_charco]
        add     [rd_charco],cx
        xor     ax,[rd_charco]
        and     ax,0FFC0h               ; a multiple of 64 crossed
        pop     ax
        jz      coc_out
        jmp     con_statchk
coc_out:
        ret

;---------------------------------------------------------------------
; con_outp  - DL to the screen (con_out), and to the printer as well
;             while ^P has the echo on; a TAB as spaces on both, as
;             MS-DOS 6.22's echo has it (K3TB2.ASM).  All registers
;             preserved.
; con_echo  - the printer half alone, for DL just written to the screen
;             through 01h, 02h, 09h, 0Ah, or a write to CON in cooked
;             mode.
; con_echos - the same for CX bytes at ES:DI.
;
; As the kernel's pe_char: only while standard output is a device, to
; LPT1 the way PRN goes (rd_chrout, RMDEV3.INC): a byte the printer
; refuses is the critical error, as on MS-DOS, and the echo stays on
; until ^P - it turned itself off until 2026-12-08.
;---------------------------------------------------------------------
;--- rco_lerr - rd_chrout's (RMDEV3.INC), here for the room: AH = an INT
;--- 17h status -> CF and DI = the code, or CF clear.  "Selected" and
;--- "out of paper" at once is no printer, an I/O error 0Ah; out of paper
;--- 09h; an I/O error 0Ah; a time-out 02h - the kernel's lpt_err.
rco_lerr:
        mov     di,0Ah
        mov     al,ah
        and     al,30h
        cmp     al,30h
        je      rle_err
        mov     di,09h
        test    ah,20h
        jnz     rle_err
        mov     di,0Ah
        test    ah,08h
        jnz     rle_err
        mov     di,02h
        test    ah,01h
        jnz     rle_err
        ret                             ; (TEST leaves the carry clear)
rle_err:
        stc
        ret

con_outp:
        cmp     dl,9
        je      cop_tab
        call    con_out
con_echo:
        cmp     byte ptr cs:[rd_pflag],0
        jne     ce_on
        ret
ce_on:
        pushad
        push    ds
        push    es
        push    cs
        pop     ds
        mov     bx,1
        call    sft_get                 ; -> SI; DX survives it
        jc      ce_dev                  ; no handle 1: the console
        test    byte ptr [si+2Bh],01h   ; SFT_FLAGS and SFF_DEVICE, as in
        jz      ce_out                  ; con_write
ce_dev:
        cmp     byte ptr [rd_errmode],0 ; a handler asking: its own text is
        jne     ce_out                  ; not echoed (the kernel's pe_char)
        mov     al,dl
        mov     bl,DEV_CON              ; the echo's own question
        xor     dx,dx                   ; LPT1
        call    rd_chrout               ; and asked about if refused, as
ce_out:                                 ; PRN is (RMDEV3.INC)
        pop     es
        pop     ds
        popad
        ret
cop_tab:                                ; a TAB: spaces, on paper too
        push    cx
        push    dx
        call    con_tabn
        mov     dl,' '
cop_lp:
        call    con_outp
        loop    cop_lp
        pop     dx
        pop     cx
        ret

con_echos:
        cmp     byte ptr cs:[rd_pflag],0
        je      ces_out
        jcxz    ces_out
        push    cx
        push    dx
        push    di
ces_lp:
        mov     dl,es:[di]
        call    con_echo
        inc     di
        loop    ces_lp
        pop     di
        pop     dx
        pop     cx
ces_out:
        ret

;---------------------------------------------------------------------
; rd_brkcall - BREAK ON: the call in the frame looks for a ^C before it
;              starts.  The calls left out are the kernel's (brk_call in
;              INT21.INC says why).  All registers preserved.
;---------------------------------------------------------------------
rd_brkcall:
        cmp     byte ptr [rd_brkchk],0
        je      rbc_out
        push    ax
        mov     al,byte ptr [bp+F_AX+1]
        cmp     al,0Ch
        jbe     rbc_skip
        cmp     al,33h
        je      rbc_skip
        cmp     al,4Ch
        je      rbc_skip
        cmp     al,50h
        je      rbc_skip
        cmp     al,51h
        je      rbc_skip
        cmp     al,59h
        je      rbc_skip
        cmp     al,62h
        je      rbc_skip
        call    con_chkc
rbc_skip:
        pop     ax
rbc_out:
        ret

;=====================================================================
; 00h - terminate.  The DOS 1 call, and CS is the PSP.
;=====================================================================
fn00:
        mov     word ptr [bp+F_AX],4C00h
        jmp     fn4C

;=====================================================================
; con_write - ES:DI = bytes, ECX = how many, out through HANDLE 1 of
;             the running program, which is where DOS sends 02h, 06h
;             and 09h.  Redirected, they go to the file; otherwise to
;             the console, through dev_write and so through con_out
;             and its tab expansion.  A program with no handle 1 at
;             all gets the console.
;
; Until v0.63 the three calls went straight to con_out, and a program
; in a Windows DOS box whose output was sent to a file - SDSTAT >>
; CACHEBOX.TXT, the first one to try - printed on the screen instead
; and left the file empty.  COMMAND.COM's own ECHO and COPY went
; through 40h and were fine, which is why nothing had noticed.
;=====================================================================
con_write:
        pushad
        push    ds
        push    es
        or      ecx,ecx
        jz      cw_out
        mov     bx,1
        call    sft_get                 ; -> SI, the handle's file
        jc      cw_console
        call    sft_isnet               ; a redirector's file (RMNET.INC)?
        je      cw_net
        test    byte ptr [si+2Bh],01h    ; SFT_FLAGS and SFF_DEVICE, which
        jnz     cw_dev                  ; RMFILE.INC defines after this file
                                        ; and wasm will not take early
        mov     byte ptr [rd_iowr],1
        call    file_io                 ; (dated there: rs_io)
        jmp     short cw_out
cw_dev:
        call    dev_write
        jmp     short cw_out
cw_net:
        mov     ax,1109h
        call    net_xfer                ; ES:DI and CX are the bytes already
        jmp     short cw_out
cw_console:
        push    es
        pop     ds
        mov     si,di
cw_loop:
        lodsb
        mov     dl,al
        push    ecx
        push    si
        push    ds
        mov     ax,cs
        mov     ds,ax
        call    con_out
        pop     ds
        pop     si
        pop     ecx
        dec     ecx
        jnz     cw_loop
cw_out:
        pop     es
        pop     ds
        popad
        ret

;=====================================================================
; 02h - write the character in DL
;=====================================================================
fn02:
        mov     cx,1                    ; every 64th looks at the keyboard
        call    con_outchk
        mov     dl,byte ptr [bp+F_DX]
        call    rd_outt                 ; and ^P prints it as well
        mov     byte ptr [bp+F_AX],dl
        jmp     i21_ok

;=====================================================================
; 06h - direct console I/O.  DL = FFh reads, anything else writes.
;
; The one console call with NO Ctrl-C checking, which is the whole
; reason it exists: an editor wants the keystroke, not an interrupt.
;=====================================================================
fn06:
        mov     dl,byte ptr [bp+F_DX]
        cmp     dl,0FFh
        je      f06_in
        call    rd_h1scr                ; the screen takes it as it is, a
        jne     f06_hnd                 ; TAB its glyph, as 6.22's 06h
        call    con_raw
        jmp     short f06_said
f06_hnd:
        mov     [rd_conch],dl
        push    cs
        pop     es
        mov     di,OFFSET rd_conch
        mov     ecx,1
        call    con_write
f06_said:
        mov     byte ptr [bp+F_AX],dl
        jmp     i21_ok
f06_in:
        jmp     rd_06in                 ; through handle 0 (RMCON2.INC)

;=====================================================================
; 3Fh FROM CON IN COOKED MODE - a line typed with 0Ah's editor and given
; out as it is asked for, as MS-DOS 6.22's READCON gives it (DOS4SRC
; dos\disk.asm).  The line goes into DOS's own buffer (rd_conbuf: 127
; characters and the CR), echoed on the screen whatever handle 1 is,
; from the keyboard whatever handle 0 is, the line before it the
; template (r0a_edit, RMCON2.INC).  Each read takes the next bytes of it
; up to its count, an LF after the CR, and the LF is echoed as a read
; takes it.  What a read leaves is the next read's (rd_contpos), through
; any handle on CON, in any program; 0Ah, 01h and 08h read the keyboard
; and leave it.  A line that begins with ^Z is the end of the input: AX
; = 0, the ^Z in the buffer but not counted, an LF echoed.  A ^C whose
; handler goes back starts the line again, as 6.22 starts the call again
; (con_break, rcl_again).  All measured on MS-DOS 6.22, at its prompt and
; in a WfW 3.11 box (CON55.TXT, 2026-12-21).  Until then a cooked read
; took the keys one at a time, with no echo and no editing, up to a CR
; and an LF added if there was room.
;
; EACH BOX ITS OWN LINE.  rd_contpos and rd_conbuf are one instance item
; (rd_inst, RMCON2.INC), as each machine has its own on 6.22: two boxes,
; each in a COPY CON and typed at in turn, each read their own lines.
;=====================================================================

;--- rd_conln - dev_read's (RMFILE2.INC): ES:DI = the buffer, CX = the
;--- count, not 0 -> CX = what was read.  AX and DX lost; all else kept.
rd_conln:
        push    bx
        push    si
        cld
        mov     si,[rd_contpos]
        or      si,si
        jnz     rcl_give                ; the rest of the last line
        push    cx
        push    di
        push    es
        mov     al,R0A_3F               ; while the line is typed the frame
        xchg    al,byte ptr [bp+F_AX+1] ; says so (con_break)
        push    ax
        call    rcl_edit
        pop     ax
        mov     byte ptr [bp+F_AX+1],al
        pop     es
        pop     di
        pop     cx
        mov     si,OFFSET rd_conbuf + 2
        cmp     byte ptr [si],1Ah
        jne     rcl_give
        mov     byte ptr es:[di],1Ah    ; ^Z first: the end of the input,
        xor     cx,cx                   ; nothing counted
        mov     bx,cx
        jmp     short rcl_lf
rcl_give:
        mov     bx,cx
rcl_lp:
        lodsb
        stosb
        cmp     al,13
        jne     rcl_ncr
        mov     byte ptr [si],10        ; an LF follows the CR
rcl_ncr:
        cmp     al,10
        loopne  rcl_lp
        jne     rcl_part                ; the count came first: the rest kept
rcl_lf:
        xor     si,si                   ; the line is all given out, and its
        mov     dl,10                   ; LF shown
        call    con_outp
rcl_part:
        sub     bx,cx
        mov     cx,bx
        mov     [rd_contpos],si
        pop     si
        pop     bx
        ret

;--- rcl_edit  - a new line into rd_conbuf, with the line before it the
;---             template (0FF80h: 128 bytes and none, as 6.22 sets it).
;--- rcl_again - con_break's, for a ^C whose handler went back: the stack
;---             as rcl_edit found it, and the line again.
rcl_again:
        mov     sp,bp
        sub     sp,cs:[r0a_bpsp]
rcl_edit:
        mov     ax,bp                   ; where the stack is, for rcl_again
        sub     ax,sp
        mov     [r0a_bpsp],ax
        cmp     byte ptr [rd_conbuf],128
        je      rce_go
        mov     word ptr [rd_conbuf],0FF80h
rce_go:
        mov     word ptr [r0a_buf],OFFSET rd_conbuf
        mov     word ptr [r0a_buf+2],cs
        mov     byte ptr [r0a_room],127
        mov     word ptr [r0a_kind],0100h       ; the keyboard (RIN_CON), the
        jmp     r0a_edit                        ; echo on the screen (r0a_scr)

;--- r0a_byte - the next byte of 0Ah's line (r0a_get): handle 0's
;---            (rd_byte0), or for 3Fh's line the keyboard's, a ^C a
;---            break.  CF at the end of the input.
;--- r0a_out  - DL, 0Ah's echo: through handle 1 (rd_outt), or for 3Fh's
;---            line on the screen (con_outp).  All registers preserved.
r0a_byte:
        cmp     byte ptr [r0a_scr],0
        je      rd_byte0
        call    con_inck
        cmp     al,3
        clc
        jne     r0y_out
        call    con_break
        jmp     short r0a_byte
r0y_out:
        ret

r0a_out:
        cmp     byte ptr [r0a_scr],0
        je      rd_outt
        jmp     con_outp

;=====================================================================
; 01h, 07h, 08h, 09h, 0Ah, 0Bh, 0Ch and 06h's input are in RMCON2.INC,
; behind the stack slots, where the room is: they read through handle
; 0, a TAB is spaces in a file too, and 0Ah has the template.
;=====================================================================

;=====================================================================
; Data
;=====================================================================
con_pend    db  0                       ; the second byte of an extended key
rd_conch    db  0                       ; the one byte 02h and 06h write
rd_pflag    db  0                       ; ^P: FFh while the printer echoes
                                        ; the screen (con_echo)
rd_carpos   db  0                       ; DOS's column (con_count)
rd_contpos  dw  0                       ; the rest of 3Fh's line in rd_conbuf
                                        ; (rd_conln), 0 if none
rd_conbuf   db  131 dup (0)             ; 3Fh's line: 0Ah's buffer of 128
                                        ; bytes, and the LF after its CR
