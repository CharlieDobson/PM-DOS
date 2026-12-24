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
; rd_sisin - Windows in enhanced mode is starting, and RMDOS is about to
; hand back its INT 2Fh AX=1605h (rd_resume, RMDOS.ASM): RMDOS's own
; startup block goes at the front of the chain the broadcast carries in
; ES:BX, as a program with data of its own for each machine puts its
; block there (SMARTDRV's, MS-DOS's).  Its instance list names what is
; one console's, so WIN386 gives each virtual machine its own copy and
; swaps them as it switches, as MS-DOS 6.22 keeps them for each machine:
;   con_pend, rd_conch, rd_pflag, rd_carpos (4 bytes, in a row) - the
;     owed half of an extended key, 02h's and 06h's byte, ^P's echo, and
;     DOS's column;
;   rd_charco - the count of characters out, for the look at the keyboard
;     every 64th (con_outchk);
;   RL_BRKFLAG, in the low block - the Break key's mark, which the INT 1Bh
;     of the box whose keyboard it was makes;
;   rd_cerr to rd_frss (13 bytes, in a row) - the call's refusals, its
;     frame and the critical error's stack: a call waiting for a key lets
;     go of DOS (con_idle), another box's call comes in, and the first
;     must find its own when it goes on;
;   rd_f59 and rd_c24loc - what 59h tells of a critical error answered
;     Fail, as the error itself is each box's (the swappable area); and
;     after rd_f59 (RD_CALLOWN bytes in a row, RMDOS.ASM's Data) the rest
;     of what a call reads when it goes on after a question that let go
;     of DOS - a server's lock in the way of a read or a write
;     (rcr_mayfree, RMDISK.INC, 2026-12-23): rd_netcf and rd_n2no, the
;     question (cr24_*), RMNET2.INC's trip and RMFCB.INC's records;
;   rd_callloc, after rd_c24loc - the locus a call is at (rs_end), which
;     a call waiting for a key must find as it left it (LOC5, 2026-12-20),
;     and rd_callerr after it - that 59h's code is at that locus, as the
;     2 of a close whose entry was gone is (file_commit);
;   rd_contpos and rd_conbuf (133 bytes, in a row, RMCON.INC) - the line
;     a read of CON typed and the part of it still to be read
;     (rd_conln): two boxes in a COPY CON each read their own, as on
;     MS-DOS 6.22 (CON55, 2026-12-21).
; The machine DOSMGR says a box is (callout 0's User_ID, which it writes
; as each one starts) was here too, at a word of its own, from VSH plan
; B until LOC5 (2026-12-20): before plan B one word for all, the last box
; started, and two boxes' opens in compatibility mode were one machine's
; to RMDOS's sharing (RMSHARE.INC).  It is the swappable area's 1Eh now,
; as on MS-DOS 6.22 (2 in the first box, 3 in the second, as INT 2Fh
; 1683h says), and DOSMGR swaps it with the area (RMINFO.INC, 5D06h).
; Each was one for all until 2026-12-10: a TAB in one box stopped where
; another's output had left the count, ^P in one box printed another's
; output, a key's scan code owed to one box was read by another, and
; Ctrl+Break in one box broke the next box to read.  Not here: 0Ah's
; line (con_idle keeps it on the waiting call's stack; the template
; between calls is the caller's buffer), and the rest of the critical
; error's state (rcc_dev, rcr_net): a call keeps hold of DOS while its
; INT 24h handler runs (crit_in), so no other box's call comes in - but
; for a server's lock, whose question is each box's (above).
; Already each box's: BREAK ON/OFF, the process, DTA, drive and last
; error (the swappable area DOSMGR instances, sda_sync), INT 23h and 24h
; (each box's vectors and PSPs), and a CTTY device (handles 0-2 in the
; process's own table).  Machine-wide: the drivers, the volumes, the
; caches, the file table.  Standard mode (DX bit 0 set) runs one DOS
; program at a time and gets nothing.
;=====================================================================
rd_sisin:
        mov     byte ptr cs:[rd_winit],0
        cmp     word ptr cs:[h_frame + RMI_GS - RMH_IRET],1605h
        jne     rsi_out                 ; not Windows' broadcast
        test    byte ptr cs:[h_frame + RMI_EDX - RMH_IRET],1
        jnz     rsi_out                 ; standard mode
        mov     byte ptr cs:[rd_winit],1        ; starting: rs_share's
        push    ax                              ; (RMSHARE.INC)
        mov     ax,word ptr cs:[h_frame + RMI_EBX - RMH_IRET]
        mov     word ptr cs:[rd_sis + 2],ax     ; the chain as it came
        mov     ax,word ptr cs:[h_frame + RMI_ES - RMH_IRET]
        mov     word ptr cs:[rd_sis + 4],ax
        mov     word ptr cs:[rd_sis + 10h],cs   ; the list, and its items,
        mov     word ptr cs:[rd_inst + 2],cs    ; in this segment...
        mov     word ptr cs:[rd_inst + 8],cs
        mov     word ptr cs:[rd_inst + 20],cs
        mov     word ptr cs:[rd_inst + 26],cs
        mov     word ptr cs:[rd_inst + 32],cs
        mov     word ptr cs:[rd_inst + 38],cs
        mov     ax,word ptr cs:[rd_lowseg]      ; ...and in the low block
        mov     word ptr cs:[rd_inst + 14],ax
        mov     word ptr cs:[h_frame + RMI_EBX - RMH_IRET],OFFSET rd_sis
        mov     word ptr cs:[h_frame + RMI_ES - RMH_IRET],cs
        pop     ax
rsi_out:
        ret

rd_sis      db  3, 0                    ; version 3.0
            dd  0                       ; the next block in the chain
            dd  0                       ; a virtual device to load: none
            dd  0                       ; its reference data
            dw  OFFSET rd_inst, 0       ; the instance list
rd_inst     dw  OFFSET con_pend, 0, 4   ; con_pend to rd_carpos
            dw  OFFSET rd_charco, 0, 2
            dw  RL_BRKFLAG, 0, 1        ; (the low block's segment)
            dw  OFFSET rd_cerr, 0, 13   ; rd_cerr to rd_frss
            dw  OFFSET rd_f59, 0, RD_CALLOWN    ; to fb_cres
            dw  OFFSET rd_c24loc, 0, 3  ; rd_c24loc to rd_callerr
            dw  OFFSET rd_contpos, 0, 133       ; and rd_conbuf
            dd  0                       ; the list's end
IF (OFFSET rd_carpos - OFFSET con_pend) NE 3
        .ERR    <RMCON2.INC: con_pend, rd_conch, rd_pflag, rd_carpos are no longer four bytes in a row>
ENDIF
IF (OFFSET rd_conbuf - OFFSET rd_contpos) NE 2
        .ERR    <RMCON2.INC: rd_contpos and rd_conbuf (RMCON.INC) are no longer one item>
ENDIF
; (rd_c24loc to rd_callerr: RMDEV3.INC checks they are three in a row)
; (rd_cerr to rd_frss: RMDOS.ASM checks they are thirteen bytes in a row)
; (rd_f59 to fb_cres: RMDOS.ASM checks they are RD_CALLOWN bytes in a row)

;=====================================================================
; INPUT THROUGH HANDLE 0.  01h, 06h, 07h, 08h, 0Ah and 0Bh read what
; standard input is, as the kernel's do (std_in) and MS-DOS's: the
; keyboard when it is CON, a serial port's terminal after CTTY COM1, a
; file when it is redirected.  Until 2026-12-10 they read the keyboard
; whatever handle 0 was: "PROG < FILE" in a DOS box under Windows read
; the keyboard, and after CTTY COM1 the terminal's keys never came.
;
; AT THE END OF A FILE, as the kernel: 01h, 07h and 08h answer 1Ah,
; 0Ah ends its line, 0Bh says nothing is waiting and 06h gives nothing.
; (MS-DOS 6.22 answers 0Bh and 06h the same, and waits for ever in the
; other four until ^C - KERN3\src\K3RD.ASM.)  NUL gives a 00h at once
; and 0Bh says one is waiting, as MS-DOS 6.22's NUL (K3RD); 0Ah takes
; NUL, PRN and a printer as the end of the line, as the kernel does.
;=====================================================================
RIN_CON     EQU 0                       ; the keyboard: CON, or no handle 0
RIN_AUX     EQU 1                       ; a serial port, DL its number
RIN_NUL     EQU 2                       ; NUL
RIN_DEV     EQU 3                       ; PRN, or a driver CONFIG.SYS loaded
RIN_FILE    EQU 4                       ; a file, here or a redirector's

;--- rd_in0 - what handle 0 is -> AL = RIN_*, SI = its entry (if it has
;--- one), DL = a serial port's number (0 for COM1).  DS = CS.  Every
;--- other register kept.
rd_in0:
        push    bx
        xor     bx,bx
        call    sft_get                 ; -> SI
        mov     al,RIN_CON
        jc      ri0_out                 ; no handle 0: the keyboard
        call    sft_isnet
        je      ri0_file
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jz      ri0_file
        mov     bl,[si+SFT_DRIVE]
        cmp     bl,DEV_CON
        je      ri0_out
        mov     al,RIN_NUL
        cmp     bl,DEV_NUL
        je      ri0_out
        mov     al,RIN_DEV
        cmp     bl,DEV_AUX
        jne     ri0_out
        mov     al,RIN_AUX
        mov     dl,byte ptr [si+SFT_NAME+3]     ; "COM2": its digit (dw_prn)
        sub     dl,'1'
        cmp     dl,4
        jb      ri0_out
        xor     dl,dl                   ; AUX: COM1
        jmp     short ri0_out
ri0_file:
        mov     al,RIN_FILE
ri0_out:
        pop     bx
        ret

;--- rd_byte0 - the next byte through handle 0 for 01h, 07h, 08h and
;--- 0Ah, waited for -> AL; CF set at the end of the input (a file's
;--- end, NUL, PRN).  The keyboard's keys as con_inck and con_in give
;--- them (an extended key a 00h, then its scan code); ^C, at the
;--- keyboard whatever handle 0 is, or at a serial port's terminal,
;--- breaks - not for 07h ([rd_inraw]), which reads it as a key.  Every
;--- other register kept.
rd_byte0:
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    es
rb0_again:
        call    rd_in0
        cmp     al,RIN_CON
        je      rb0_con
        cmp     al,RIN_AUX
        je      rb0_aux
        cmp     al,RIN_FILE
        je      rb0_file
        cmp     al,RIN_DEV
        jne     rb0_end                 ; NUL
        cmp     byte ptr [si+SFT_DRIVE],DEV_DRV
        je      rb0_file
        cmp     byte ptr [si+SFT_DRIVE],DEV_CLOCK
        jne     rb0_end                 ; PRN: nothing to read; CLOCK$
                                        ; its record's first byte (dr_clock)
rb0_file:                               ; one byte, as 3Fh reads it, after
        call    con_chkin               ; a ^C at the keyboard: MS-DOS 6.22
                                        ; takes it with standard input a
                                        ; file (measured in a box, RM66.TXT
                                        ; R5.2; not taken until 2026-12-24)
        mov     cx,1
        push    cs
        pop     es
        mov     di,OFFSET rd_inch
        call    rd_hread
        jc      rb0_end
        jcxz    rb0_end
        mov     al,[rd_inch]
        jmp     short rb0_ok
rb0_con:
        cmp     byte ptr [rd_inraw],0
        jne     rb0_raw
        call    con_inck
        cmp     al,3
        jne     rb0_ok
        call    con_break               ; back only if the handler went back
        jmp     short rb0_again         ; (and not inside 0Ah): another key
rb0_raw:
        call    con_in
        jmp     short rb0_ok
rb0_aux:
        call    rd_auxget
        jc      rb0_end
        or      al,al                   ; a 00h from a serial port is lost,
        jz      rb0_aux                 ; as MS-DOS 6.22's AUX loses it
                                        ; (K3CT.ASM; the kernel's std_in)
        cmp     al,3
        jne     rb0_ok
        cmp     byte ptr [rd_inraw],0
        jne     rb0_ok
        call    rd_auxbrk
        jmp     short rb0_again
rb0_ok:
        clc
        jmp     short rb0_out
rb0_end:
        stc
rb0_out:
        pop     es
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        ret

;--- rd_hread - CX bytes through the entry at SI into ES:DI, as 3Fh
;--- reads them -> CX moved; CF and AX if the read failed.
rd_hread:
        call    sft_isnet
        jne     rhr_own
        mov     ax,1108h                ; a redirector's file (RMNET.INC)
        jmp     net_xfer
rhr_own:
        movzx   ecx,cx
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jnz     rhr_dev
        mov     byte ptr [rd_iowr],0
        jmp     file_io
rhr_dev:
        jmp     dev_read

;--- rd_auxget - DL = a serial port: its next byte, waited for, as the
;--- kernel's dev_get -> AL; CF if the wait ended without one (the port
;--- is not there, or the Break key was pressed and not acted on).
;--- Between looks the keyboard is asked for a ^C (not for 07h) and
;--- INT 28h has its turn.  A receive with a time-out, framing or parity
;--- error gives nothing, and the wait goes on.
rd_auxget:
        push    bx
        push    dx
        push    es
        movzx   bx,dl
        shl     bx,1
        mov     ax,40h
        mov     es,ax
        cmp     word ptr es:[bx],0      ; 40:00 - no such port
        je      rag_end
        xor     dh,dh
rag_poll:
        mov     ah,03h                  ; the line's status
        int     14h
        test    ah,01h                  ; data ready?
        jz      rag_idle
        mov     ah,02h
        int     14h
        test    ah,8Ch
        jnz     rag_idle
        clc
        jmp     short rag_out
rag_idle:
        call    con_chkin               ; a ^C at the keyboard
        call    con_marked
        jnz     rag_end                 ; a Break not acted on: no more
        call    con_idle
        jmp     short rag_poll
rag_end:
        stc
rag_out:
        pop     es
        pop     dx
        pop     bx
        ret

;--- rd_auxbrk - a ^C typed at CTTY's terminal: "^C" and a new line back
;--- down the wire (handle 1), and the program's INT 23h, as con_break
;--- (and inside 0Ah the call starts again).  Back only if the handler
;--- went back.
rd_auxbrk:
        push    ax
        push    dx
        mov     dl,'^'
        call    rd_outt
        mov     dl,'C'
        call    rd_outt
        mov     dl,13
        call    rd_outt
        mov     dl,10
        call    rd_outt
        pop     dx
        jmp     con_brk23               ; AX is on the stack, as it wants

;--- rd_statck - the keyboard looked at before 0Bh, 04h and 05h, as the
;--- kernel's stat_check: a ^C always (con_chkc); ^S and ^P only while
;--- handle 0 is the keyboard - to a program reading a file they are
;--- its data, not DOS's.  Every register kept.
rd_statck:
        push    ax
        push    dx
        push    si
        call    rd_in0
        cmp     al,RIN_CON
        pop     si
        pop     dx
        pop     ax
        je      con_statchk             ; its RET is ours
        jmp     con_chkc

;=====================================================================
; 01h - a character through handle 0, echoed through handle 1.  At the
;       end of a file 1Ah and no echo, from NUL a 00h (rd_byte0).
;=====================================================================
fn01:
        mov     byte ptr [rd_inraw],0
        call    rd_byte0
        jc      f01_end
        push    ax
        mov     dl,al
        call    rd_outt
        pop     ax
        jmp     i21_okal
f01_end:
        call    rd_endch                ; 1Ah, or NUL's 00h
        jmp     i21_okal

;--- rd_endch - AL for a read that found the end of handle 0's input:
;--- 00h for NUL (MS-DOS 6.22's: a NUL read gives a 00h), 1Ah else.
rd_endch:
        push    dx
        push    si
        call    rd_in0
        cmp     al,RIN_NUL
        mov     al,0
        je      rec_out
        mov     al,1Ah
rec_out:
        pop     si
        pop     dx
        ret

;=====================================================================
; 07h / 08h - a character through handle 0, no echo; 07h reads ^C as a
;             key, 08h breaks on it.
;=====================================================================
fn07:
        mov     byte ptr [rd_inraw],1
        jmp     short f08_go
fn08:
        mov     byte ptr [rd_inraw],0
f08_go:
        call    rd_byte0
        mov     byte ptr [rd_inraw],0
        jnc     f08_have
        call    rd_endch
f08_have:
        jmp     i21_okal

;=====================================================================
; 06h with DL = FFh - a character through handle 0 if one is there,
;       without waiting (ZF clear), or ZF set and AL = 0.  No ^C check:
;       an editor wants the keystroke.  From NUL a 00h, ZF clear, as
;       MS-DOS 6.22 gives it (K3RD).
;=====================================================================
rd_06in:
        call    rd_in0
        cmp     al,RIN_CON
        je      r06_con
        cmp     al,RIN_FILE
        je      r06_file
        cmp     al,RIN_NUL
        je      r06_nul
        cmp     al,RIN_AUX
        jne     r06_none                ; PRN, a loaded driver
        xor     dh,dh                   ; a serial port: a byte if one has
        mov     ah,03h                  ; come in
        int     14h
        test    ah,01h
        jz      r06_none
        mov     ah,02h
        int     14h
        test    ah,8Ch
        jnz     r06_none
        jmp     short r06_got
r06_file:
        mov     byte ptr [rd_inraw],1
        call    rd_byte0
        mov     byte ptr [rd_inraw],0
        jc      r06_none
        jmp     short r06_got
r06_nul:
        xor     al,al
        jmp     short r06_got
r06_con:
        call    con_stat
        jz      r06_none
        call    con_in
r06_got:
        mov     byte ptr [bp+F_AX],al
        and     word ptr [bp+F_FL],NOT FL_ZF
        jmp     i21_ok
r06_none:
        mov     byte ptr [bp+F_AX],0
        or      word ptr [bp+F_FL],FL_ZF
        jmp     i21_ok

;=====================================================================
; 0Bh - is a character waiting at handle 0?  AL = FFh yes, 00h no.  A
;       ^C at the keyboard is acted on first, BREAK ON or OFF, and ^S
;       and ^P too while handle 0 is the keyboard (rd_statck).  A file
;       has one until its end; a serial port when a byte has come in;
;       NUL always (MS-DOS 6.22's, K3RD); PRN and a loaded driver never.
;=====================================================================
fn0B:
        call    rd_statck
        call    rd_in0
        cmp     al,RIN_CON
        je      f0B_con
        cmp     al,RIN_NUL
        je      f0B_yes
        cmp     al,RIN_FILE
        je      f0B_file
        cmp     al,RIN_AUX
        jne     f0B_no
        xor     dh,dh
        mov     ah,03h
        int     14h
        test    ah,01h
        jz      f0B_no
        jmp     short f0B_yes
f0B_file:
        mov     eax,dword ptr [si+SFT_POS]
        cmp     eax,dword ptr [si+SFT_SIZE]
        jb      f0B_yes
        jmp     short f0B_no
f0B_con:
        call    con_stat
        jz      f0B_no
f0B_yes:
        jmp     i21_okff
f0B_no:
        jmp     i21_ok0

;=====================================================================
; con_kbd - INT 16h function AH, 00h (read a key) or 01h (look at the
;           next), and the BIOS's answer back, ZF too: as function 10h
;           or 11h when the BIOS has the enhanced keyboard's calls
;           (con_kfn).  A grey key's E0h in AL is made 00h then, the
;           scan code in AH kept, as function 00h makes it.  DS may be
;           anything (con_kwait calls this after INT 28h).  (con_in,
;           con_kwait, con_stat, con_chkc, 0Ch.)
;
; FUNCTIONS 00h AND 01h OF A 101-KEY BIOS DO NOT GIVE OUT THE KEYS AN
; 84-KEY BOARD LACKS: F11, F12, Ctrl+Up, Alt+F11, Ctrl+Tab and the
; rest, and the ones the BIOS marks with F0h (Alt+Backspace, Alt+[),
; are thrown away and the next key given.  MS-DOS 6.22 reads with 10h
; and polls with 11h, and its boxes get those keys; a box on RMDOS lost
; all of them on a real BIOS (B58.TXT section 11).  6.22 chooses once:
; clearing bit 4 of 40:96h later does not change its calls (measured).
; A BIOS without the calls leaves the bit clear and is asked with 00h
; and 01h, as before, its answers not touched.  Alt and 224 on the
; keypad is 00E0h: AH is 0, and the E0h stays a character.
;=====================================================================
con_kbd:
        or      ah,byte ptr cs:[con_kfn]
        int     16h
        pushf
        cmp     byte ptr cs:[con_kfn],0
        je      ckb_out
        cmp     al,0E0h
        jne     ckb_out
        or      ah,ah
        jz      ckb_out
        xor     al,al
ckb_out:
        popf
        ret

con_kfn     db  0                       ; 10h: the enhanced calls (rd_sysinit,
                                        ; RMSTK.INC, from 40:96h bit 4)

;=====================================================================
; 0Ch - throw away what is typed ahead, then do the input call in AL.
;
; Only 01h, 06h, 07h, 08h and 0Ah may follow; anything else is a flush
; and nothing more, which is what DOS did and what programs rely on to
; clear the buffer without reading.  Only the keyboard is flushed, as
; the kernel's: a file's input is not typed ahead, and draining it would
; eat it.
;=====================================================================
fn0C:
        call    rd_in0
        cmp     al,RIN_CON
        jne     f0C_dry
f0C_drain:
        mov     ah,01h                  ; the BIOS's buffer
        call    con_kbd
        jz      f0C_flushed
        xor     ah,ah
        call    con_kbd
        jmp     short f0C_drain
f0C_flushed:
        mov     byte ptr [con_pend],0
        call    con_unmark              ; and the Break key's ^C, as MS-DOS's
                                        ; CON's flush clears ALTAH
f0C_dry:
        mov     al,byte ptr [bp+F_AX]
        cmp     al,01h
        je      f0C_go
        cmp     al,06h
        je      f0C_go
        cmp     al,07h
        je      f0C_go
        cmp     al,08h
        je      f0C_go
        cmp     al,0Ah
        je      f0C_go
        jmp     i21_ok0
f0C_go:
        movzx   bx,al
        shl     bx,1
        mov     byte ptr [bp+F_AX+1],al ; the frame has to say which call it
        call    word ptr [i21_tab + bx] ; became, for the ones that look
        mov     byte ptr [bp+F_AX+1],0Ch ; (con_break), and then 0Ch again:
        ret                             ; MS-DOS 6.22 gives AH back 0Ch
                                        ; (measured in a box, RM66.TXT
                                        ; R5.2; AL's call until 2026-12-24)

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
        call    rd_statck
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
        call    rd_statck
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
;
; 3Fh FROM CON types its line with the same editor (r0a_edit), into
; DOS's own buffer, from the keyboard and echoed on the screen
; (rd_conln, RMCON.INC; 2026-12-21).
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
        mov     byte ptr [rd_inraw],0
        call    rd_in0                  ; what handle 0 is
        mov     [r0a_kind],al
        mov     byte ptr [r0a_scr],0    ; the echo through handle 1
        cmp     al,RIN_FILE
        je      r0a_file
        call    r0a_edit
r0a_done:
        jmp     i21_ok

;--- r0a_edit - a line typed at [r0a_kind] into the buffer at r0a_buf,
;--- [r0a_room] characters and the CR, the buffer as it comes the
;--- template; echoed through handle 1, or for 3Fh's line (r0a_scr) on
;--- the screen.  Every register but BP and the segments lost.
r0a_edit:
        les     bx,[r0a_buf]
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
        jc      r0a_end
        cmp     al,10                   ; a LF first is not part of a line
        jne     r0a_have
r0a_key:
        call    r0a_get
        jc      r0a_end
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
        call    r0a_out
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
        call    r0a_out
        mov     dl,' '
        call    r0a_out
        mov     dl,8
        call    r0a_out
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
        call    r0a_out
        mov     dl,10
        call    r0a_out
        jmp     r0a_key

r0a_reedit:                             ; F5: "@", and what is typed is the
        mov     dl,'@'                  ; template from here on
        call    r0a_out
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
        call    r0a_out
r0a_putnew:                             ; a new line, under where this one
        mov     dl,13                   ; began, and the typing again
        call    r0a_out
        mov     dl,10
        call    r0a_out
        movzx   cx,byte ptr [r0a_col]
        jcxz    r0a_pngo
        mov     dl,' '
r0a_pnlp:
        call    r0a_out
        loop    r0a_pnlp
r0a_pngo:
        jmp     r0a_new

r0a_cr:                                 ; Enter: the CR echoed, and the line
        mov     dl,13                   ; and its CR the caller's
        call    r0a_out
r0a_end:                                ; (the input's end: the line as typed)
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
        ret

;--- 0Ah FROM A FILE, as the kernel's (f0A_file): one line of it, echoed
;--- through handle 1 as MS-DOS 6.22 echoes it - each character as its
;--- editor shows it (r0a_show), a bell for each one past the room, and
;--- the CR - but not edited; CR LF ends the line, and a bare LF too (the
;--- CR echoed), so a file of LF lines reads line by line; the file's end
;--- ends it, with no echo.  (6.22 runs its editor over a file's bytes
;--- and waits at the file's end - H57.TXT 17.)  Until 2026-12-23 there
;--- was no echo (AFTER-REVIEW item 61 N11).
;--- THE LF AFTER THE CR IS LEFT FOR THE NEXT READ, as the kernel leaves
;--- it: the CR ends the line, and a LF first on a line is passed over
;--- unshown, so a 3Fh or an 08h after 0Ah reads that LF, as on 6.22
;--- (measured in a box, KC61.TXT R8, P0A).  A bare LF inside a line
;--- ends it and is left for the next read too (PM-DOS's own, as the
;--- kernel's).  The LF after a CR was read here until 2026-12-23.
r0a_file:
        xor     cx,cx                   ; CX = the count
        call    rd_byte0
        jc      rf_eol                  ; the end: no echo
        cmp     al,10
        jne     rf_have                 ; a LF first: passed over
rf_lp:
        call    rd_byte0
        jc      rf_eol
rf_have:
        cmp     al,13
        je      rf_lf
        cmp     al,10
        je      rf_bare
        cmp     cl,[r0a_room]
        jae     rf_full
        les     bx,[r0a_buf]
        mov     si,cx
        mov     es:[bx+si+2],al
        inc     cx
        call    r0a_show
        jmp     short rf_lp
rf_full:
        mov     dl,7                    ; past the room: the bell, and the
        call    r0a_out                 ; character is passed over
        jmp     short rf_lp
rf_bare:
        call    rd_in0                  ; -> SI, handle 0's entry
        dec     dword ptr [si+SFT_POS]  ; the LF un-read, for the next read
rf_lf:
        mov     dl,13                   ; the CR, as Enter echoes it
        call    r0a_out
rf_eol:
        les     bx,[r0a_buf]
        mov     si,cx
        mov     byte ptr es:[bx+si+2],13
        mov     es:[bx+1],cl
        jmp     i21_ok

;--- r0a_get - the next key through handle 0 (for 3Fh's line the
;--- keyboard's) -> AX: AL the character, or
;--- AL = 0 and AH the scan code of a key that has none; CF at the end of
;--- the input (NUL, PRN).  ^C breaks (rd_byte0), and a handler that
;--- comes back starts the call again (r0a_again).  ^S and ^P are DOS's
;--- (con_inck).  Every other register kept.  The line and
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
        call    r0a_byte                ; through handle 0; ^C breaks there
        jc      r0g_back                ; the end of the input
        or      al,al
        jnz     r0g_back
        cmp     byte ptr [r0a_kind],RIN_CON
        jne     r0g_again               ; from a device a 00h is lost, as at
                                        ; MS-DOS 6.22's CTTY (the kernel's
                                        ; f0A_get)
        call    r0a_byte                ; the keyboard: the scan code, owed
        mov     ah,al                   ; (con_pend)
        xor     al,al
        clc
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
;--- 1, or on the screen for 3Fh's line (r0a_out).  All registers
;--- preserved.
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
        call    r0a_out
        mov     dl,al
        or      dl,40h
r0s_put:
        call    r0a_out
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
        jc      r0f_no                  ; (the next r0a_get ends the line)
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
r0a_state   LABEL BYTE                  ; what con_idle puts by - in this
r0a_buf     dd  0                       ; order, the line last: the caller's
r0a_bpsp    dw  0                       ; buffer, BP less SP as 0Ah came in,
r0a_col     db  0                       ; where the line began (rd_carpos),
r0a_room    db  0                       ; the characters it can hold, the
r0a_tlen    db  0                       ; template's length and the place in
r0a_tp      db  0                       ; it, the characters typed, FFh while
r0a_n       db  0                       ; inserting
r0a_ins     db  0
r0a_kind    db  0                       ; what handle 0 is (RIN_*)
r0a_scr     db  0                       ; 1: 3Fh's line (r0a_byte, r0a_out)
rd_inraw    db  0                       ; 1: 07h's read, ^C a key
rd_inch     db  0                       ; the byte rd_byte0 read
r0a_line    db  256 dup (0)             ; the line as it is typed
IF (OFFSET r0a_scr - OFFSET r0a_kind) NE 1
        .ERR    <RMCON2.INC: rcl_edit (RMCON.INC) sets r0a_kind and r0a_scr as one word>
ENDIF
IF RIN_CON NE 0
        .ERR    <RMCON2.INC: rcl_edit (RMCON.INC) takes RIN_CON to be 0>
ENDIF
