;=====================================================================
; RMDEV3.INC - a device's name in a directory, and PRN and AUX - behind
;              the stack slots
;
; Included from RMDOS.ASM after RMNET3.INC.  What came on 2026-12-08,
; when the default cache gave up 128K of its tables in RMDOS's segment
; for code, and on 2026-12-09, when the cache left for RMCACHE.SYS.  The
; kernel has each of these too (INT21.INC, CRITERR.INC), measured
; against MS-DOS 6.22 and Windows 98 (KERN3.TXT, K3W.COM).
;=====================================================================

;---------------------------------------------------------------------
; r4_dev - 4Eh comes here first (the dispatch table, RMDOS.ASM).  A device's name in
; a directory that is there - or under \DEV\, or on a redirector's drive
; - is found, as MS-DOS 6.22 finds it: AX = 0, attribute 40h, the time
; and date now, size 0, the name without its extension, and the 4Fh
; after it 18 (the record names no drive).  Not for a search for the
; volume label alone (CX = 08h).  In a directory that is not there: 3.
; Anything else is 4Eh's own (fn4E, RMFILE2.INC).
;---------------------------------------------------------------------
r4_dev:
        cmp     byte ptr [bp+F_CX],08h
        je      r4_go
        call    rd_esdx                 ; ES:SI = the caller's DS:DX
        call    dev_name
        jc      r4_go
        call    rd_devdir
        jc      r4_fail
        mov     es,[rd_dtaseg]
        mov     di,[rd_dtaoff]
        mov     byte ptr es:[di],7Fh    ; no drive: the 4Fh after it is 18
        mov     byte ptr es:[di+15h],40h        ; a device
        call    rd_stamp                ; AX = the time, DX = the date
        mov     es:[di+16h],ax
        mov     es:[di+18h],dx
        and     dword ptr es:[di+1Ah],0 ; size 0
        add     di,1Eh
        mov     si,OFFSET rd_devname
        mov     cx,8
        cld
r4_name:
        lodsb
        cmp     al,' '
        je      r4_end
        stosb
        loop    r4_name
r4_end:
        mov     byte ptr es:[di],0
        jmp     i21_okw0
r4_fail:
        jmp     i21_enopath
r4_go:
        jmp     fn4E


;---------------------------------------------------------------------
; sdo_unit - sub_devopen's (RMFILE2.INC): SI = the new entry, AL = its
; DEV_*.  An LPTn or a COMn keeps its own name in the entry, where
; sft_devname wrote PRN or AUX: dw_prn reads the port's number from it.
; Only these four characters, and never CON's (sft_devname says why).
; Every register kept.
;---------------------------------------------------------------------
sdo_unit:
        cmp     al,DEV_PRN
        je      sdu_name
        cmp     al,DEV_AUX
        jne     sdu_out
sdu_name:
        push    dword ptr [rd_devname]
        pop     dword ptr [si+SFT_NAME]
sdu_out:
        ret

;---------------------------------------------------------------------
; dw_prn - dev_write's PRN and AUX (dw_own, RMFILE2.INC; SI and DS are
; pushed, dw_sink takes them): ECX bytes at ES:DI, each to its port
; (rd_chrout); an answer of Fail stops it, and the call fails as MS-DOS
; fails it (i21_cfail: 5, 59h 83).  Until 2026-12-08 RMDOS's PRN and
; AUX took every byte and sent none.
;---------------------------------------------------------------------
dw_prn:
        push    ecx
        push    di
        mov     bl,al                   ; DEV_PRN or DEV_AUX
        mov     dl,byte ptr [si+SFT_NAME+3]     ; "LPT2": its digit
        sub     dl,'1'
        cmp     dl,4
        jb      dwp_unit
        xor     dl,dl                   ; PRN, AUX: the first
dwp_unit:
        xor     dh,dh
dwp_lp:
        or      ecx,ecx
        jz      dwp_out
        mov     al,es:[di]
        call    rd_chrout
        jc      dwp_out
        inc     di
        dec     ecx
        jmp     short dwp_lp
dwp_out:
        pop     di
        pop     ecx
        jmp     dw_sink

;---------------------------------------------------------------------
; rd_chrout - AL to a port: BL = DEV_PRN (LPTn) or DEV_AUX (COMn), or
;             DEV_CON for ^P's echo to LPTn; DX = n - 1.  As the
;             kernel's crit_prn and crit_aux: a printer is
;             asked its status first, two goes, and the byte sent only
;             if that is not an error; a serial port is sent the byte and
;             a time-out is 0Ah.  A refusal is the critical error
;             (rd_ccrit): Retry sends it again, Ignore goes on, Fail
;             -> CF.  Every register kept.
;
; ^P'S ECHO IS ONE CHARACTER ON ITS OWN, two requests on MS-DOS 6.22 - an
; output status, then the byte - and each is asked about (the kernel's
; crit_prn, CPN_CHAR; measured, KERN3\src\K3Q.ASM and K3QC.ASM): Ignore
; at the status's question sends the byte anyway, and a byte refused then
; is asked about again, Retry sending that byte again.  An Ignore that
; was not offered (the echo on: Abort and Retry) loses the character, as
; a Fail would.  And the echo's question is not the call's (the kernel's
; pe_char): a Fail to it leaves the call as it was.  Until 2026-12-09 the
; echo was one question, the status's.
;---------------------------------------------------------------------
rd_chrout:
        pusha
        mov     bh,al                   ; the byte
        mov     al,[rd_cerr]
        mov     [rco_cerr],al           ; for the echo's way out
rco_send:
        cmp     bl,DEV_AUX
        je      rco_aux
        mov     cx,2
rco_stat:
        mov     ah,02h                  ; the printer's status
        int     17h
        call    rco_lerr                ; -> CF, DI = the code
        jnc     rco_byte
        loop    rco_stat
        call    rd_ccrit                ; the status is an error -> AL
        cmp     al,CRA_RETRY
        je      rco_send
        cmp     bl,DEV_CON
        jne     rco_ans                 ; a write to PRN: done with the byte
        or      al,al
        jnz     rco_ans                 ; the echo, Failed: not sent
        test    byte ptr [cr24_ah],CEA_IGNORE
        jz      rco_ans                 ; an Ignore not offered: not sent
rco_byte:
        mov     al,bh
        mov     ah,00h
        int     17h
        test    ah,01h                  ; after the byte, a time-out alone
        jz      rco_ok
        call    rco_lerr
        call    rd_ccrit                ; -> AL
        cmp     al,CRA_RETRY
        jne     rco_ans
        cmp     bl,DEV_CON
        je      rco_byte                ; the echo: the byte again
        jmp     short rco_send          ; PRN: from the status again
rco_aux:
        mov     al,bh
        mov     ah,01h
        int     14h
        test    ah,80h                  ; timed out
        jz      rco_ok
        mov     di,0Ah                  ; write fault
        call    rd_ccrit                ; -> AL
        cmp     al,CRA_RETRY
        je      rco_send
rco_ans:
        cmp     bl,DEV_CON
        jne     rco_call
        ; the echo: a Fail to it is not the call's - but an Abort still is
        test    byte ptr [rd_cerr],RCE_ABORT
        jnz     rco_call
        mov     ah,[rco_cerr]
        mov     [rd_cerr],ah
        jmp     short rco_ok
rco_call:
        cmp     al,CRA_FAIL
        jae     rco_fail
        test    byte ptr [cr24_ah],CEA_IGNORE
        jnz     rco_ok                  ; Ignore: on to the next
        or      byte ptr [rd_cerr],RCE_FAILED   ; one not offered (^P's echo
rco_fail:                               ; on) is Fail, as DOS makes it
        popa
        stc
        ret
rco_ok:
        popa
        clc
        ret
rco_cerr    db  0                       ; rd_cerr as the echo found it

;---------------------------------------------------------------------
; rd_ccrit - a port refused a byte: DI = the code, BL = DEV_PRN or
;            DEV_AUX (DEV_CON: ^P's echo, to LPT1), DX = the port's
;            number less one.  The critical error as MS-DOS asks it for
;            a character device (AH = BFh: a write to the data area, all
;            four answers; 59h's 83 is then class 13, locus 1; while ^P's
;            echo is on 97h, Abort and Retry alone, for the echo and for
;            every other device - the echo as it is when the byte is
;            refused, the kernel's crit_chrok, measured on 6.22: K3QC.ASM;
;            an Ignore not offered loses the character alone, rd_crit),
;            BP:SI at a character device's header with
;            the port's own name - PRN, AUX, LPT2, COM3 - as MS-DOS's own
;            header for it says (the handler reads the attribute and the
;            name).  -> AL = the answer; every other register kept.
;---------------------------------------------------------------------
rd_ccrit:
        push    eax
        mov     ax,di
        mov     [rd_xcode],al
        mov     eax,' NRP'              ; "PRN " (stored reversed)
        or      dl,dl
        jz      rcc_prn
        mov     eax,'1TPL'              ; "LPT1", and the number on it
rcc_prn:
        cmp     bl,DEV_AUX
        jne     rcc_name                ; PRN, LPTn, and ^P's echo
        mov     eax,' XUA'              ; "AUX "
        or      dl,dl
        jz      rcc_name
        mov     eax,'1MOC'              ; "COM1"
rcc_name:
        mov     dword ptr [rcc_dev+0Ah],eax
        add     byte ptr [rcc_dev+0Dh],dl
        mov     word ptr [rcc_dev+4],0A0C0h     ; PRN's and LPTn's attribute,
        cmp     bl,DEV_AUX                      ; as their header has it
        jne     rcc_attr                        ; (RMINFO.INC, rsi_devtab)
        mov     word ptr [rcc_dev+4],8000h      ; AUX's and COMn's
rcc_attr:
        mov     word ptr [rcr_hdp],OFFSET rcc_dev
        pop     eax
        mov     ax,0BF00h               ; ^P's echo off: all four
        cmp     byte ptr [rd_pflag],0
        je      rcc_ask
        mov     ah,97h                  ; on: Abort and Retry
rcc_ask:
        call    rcr_given
        mov     word ptr [rd_f59],010Dh         ; unknown, unknown, and
        mov     byte ptr [rd_f59+2],04h         ; abort
        ret

rcc_dev     dd  -1                      ; the header rd_ccrit shows: a
            dw  8000h                   ; character device, the attribute of
            dw  0, 0                    ; PRN's or AUX's, and the name
            db  8 dup(' ')

;--- f36_bdrv - RMDISK.INC's 36h on a drive that is not there: AX =
;--- FFFFh, and 59h says 15, as MS-DOS 6.22's does, at 2, its row's
;--- (DOS4SRC dos\getset.asm: FCB_RET_ERR).  It said the error before,
;--- and then 15 at 1.
f36_bdrv:
        mov     ax,ERR_BADDRIVE
        call    rd_note
        jmp     f36_bad

;---------------------------------------------------------------------
; rcr_note - rd_crit's (RMDISK.INC), as the question is about to be
;            asked: 59h says it from now on - INT 24h's code plus 19
;            ([rd_xcode]), and a disk's locus, 2, or a character
;            device's, 4, for the rows that leave the locus to the
;            device - inside the handler, and after the call when the
;            answer was Ignore or a Retry that worked.  A Fail makes it
;            83 (i21_cfail).  The kernel's crit_raise; MS-DOS 6.22
;            measured (KERN3\src\K3E.ASM): 19 0Bh/07h/2 for a write-
;            protected diskette, 31 0Dh/04h/2 for an empty drive, 29
;            05h/04h/4 for a printer that refuses, and after the Ignore
;            still.  59h kept what came before until 2026-12-09.  The
;            call is at that locus from then on (rd_note), as the kernel's
;            crit_raise has it (err_live).  Every register kept.
;---------------------------------------------------------------------
rcr_note:
        push    ax
        movzx   ax,byte ptr [rd_xcode]
        cmp     al,20h                  ; a redirector's own code, given as
        jae     rcn_own                 ; it is (n2o_why): 59h says it so
        add     ax,ERR_WRPROT
rcn_own:
        cmp     word ptr [rd_csay],0    ; a lock in the way: 59h says 21h
        je      rcn_put                 ; while the handler runs (rs_ask) -
        mov     ax,[rd_csay]            ; HardErr notes the code before it
rcn_put:                                ; makes DI 0Ch (DOS4SRC dos\ctrlc.asm)
        call    rs_unmark
        mov     byte ptr [rd_c24loc],2  ; a block device
        test    byte ptr [cr24_ah],80h
        jz      rcn_net
        mov     byte ptr [rd_c24loc],4  ; a character device
rcn_net:
        cmp     byte ptr [rd_xcode],21h ; LCK: a server's lock in the way
        jne     rcn_loc                 ; (n2_lockask) is the network's, 3,
        mov     byte ptr [rd_c24loc],3  ; as MS-DOS 6.22 says it (LCK.TXT)
rcn_loc:
        call    rd_note                 ; 59h's code, at its locus
        pop     ax
        ret

;---------------------------------------------------------------------
; icf_setcode - i21_cfail's (RMDOS.ASM): a call that thought it had
;               worked, though a write in it was answered Fail.  AL = the
;               function -> [BP+F_AX] = what MS-DOS 6.22 answers then: 2
;               for a delete and an attribute set, 3 for a rename, 6 for
;               a close and a commit, 5 for the rest (measured, KERN4.TXT,
;               K4 W and S; the kernel's i21_failcr and sft_close).  It
;               was 5 for all.  6Ah is 68h's other number.  SI is kept.
;
; A CREATE THAT FAILED SO GIVES NO HANDLE, and the one it had made goes
; again here, with nothing more written for it (ICF_DROP).  The program
; was told 5 and not the handle, and kept it open to the end: a create
; refused on a write-protected diskette cost a handle each time, and
; the next 3Dh's handle was five higher than MS-DOS 6.22's (KERN4.TXT,
; K4 W parked).
;---------------------------------------------------------------------
ICF_DROP    EQU 80h                     ; icf_tab: and the handle goes

icf_setcode:
        push    si
        mov     si,OFFSET icf_tab - 2
ics_next:
        add     si,2
        cmp     byte ptr [si],0
        je      ics_got                 ; not one of them: 5
        cmp     al,[si]
        jne     ics_next
ics_got:
        mov     al,[si+1]
        test    al,ICF_DROP
        jz      ics_set
        push    ax
        push    bx
        mov     bx,[bp+F_AX]            ; the handle it was to give back
        call    sft_get                 ; -> SI
        jc      ics_gone
        and     byte ptr [si+SFT_FLAGS],NOT SFF_WRITTEN AND 0FFh
        call    sub_close               ; closed, and nothing written
ics_gone:
        pop     bx
        pop     ax
        and     al,NOT ICF_DROP AND 0FFh
ics_set:
        mov     ah,0
        mov     word ptr [bp+F_AX],ax
        pop     si
        ret

icf_tab     db  41h,ERR_NOFILE,     43h,ERR_NOFILE,     56h,ERR_NOPATH
            db  3Eh,ERR_BADHANDLE,  68h,ERR_BADHANDLE,  6Ah,ERR_BADHANDLE
            db  3Ch,ERR_ACCESS OR ICF_DROP,     5Ah,ERR_ACCESS OR ICF_DROP
            db  5Bh,ERR_ACCESS OR ICF_DROP,     6Ch,ERR_ACCESS OR ICF_DROP
            db  0,ERR_ACCESS

;---------------------------------------------------------------------
; rd_lastwild - after net_canon (rd_canbuf "D:\..."): CF if the last name
;               has a '*' or a '?' in it.  An open or a create of one is
;               2 whether the directories in front of it are there or not
;               - MS-DOS 6.22 measured (K3W.ASM -dWILD: C:\NOSUCH\*.*,
;               C:\DEV\*.*, C:\K3D\DEV\*.*, as C:\K3D\*.*) and the
;               kernel's oc_lastwild - where RMDOS walked the path first
;               and said 3.  Every register kept.
;---------------------------------------------------------------------
rd_lastwild:
        push    ax
        push    si
        mov     si,OFFSET rd_canbuf
        mov     ah,0                    ; nothing wild in this name yet
        cld
rlw_lp:
        lodsb
        or      al,al
        jz      rlw_end
        cmp     al,'\'
        jne     rlw_char
        mov     ah,0                    ; a new name starts
        jmp     short rlw_lp
rlw_char:
        cmp     al,'*'
        je      rlw_wild
        cmp     al,'?'
        jne     rlw_lp
rlw_wild:
        mov     ah,1
        jmp     short rlw_lp
rlw_end:
        cmp     ah,1                    ; CF if AH is 0: not wild
        cmc
        pop     si
        pop     ax
        ret

;---------------------------------------------------------------------
; f43_dev - fn43's (RMFILE2.INC): 4300h of a device's name.  2 where the
;           device is - "NUL", "C:\DIR\NUL", "\DEV\NUL", a redirector's
;           drive - and 3 where the directory in front of it is not
;           (rd_devdir), as MS-DOS 6.22's Get_File_Info answers (the
;           kernel's dev_hide).  \DEV\NUL said 3 until 2026-12-09.
;           ES:SI = the name.  Does not come back.
;---------------------------------------------------------------------
f43_dev:
        call    rd_devdir
        jc      f43_nopath
        jmp     f43_nofile

;=====================================================================
; 59h - the last error, with its class, action and locus.
;
; Derived from the code rather than stored, exactly as the kernel does
; it - which is why there is a table here and not three variables.  In
; RMINFO.INC, in front of the stack slots, until 2026-12-09.  THE LOCUS
; IS THE SDA'S (rs_loc): the failure writes its row's there and every
; later call its own (rs_end), as MS-DOS's EXTERR_LOCUS and the kernel's
; call_loc.  The row's, as at the failure, where the SDA has none.
;=====================================================================
fn59:
        mov     ax,[rd_lasterr]
        mov     [bp+F_AX],ax
        call    rd_errloc
        call    rs_loc
        ; THE CLASS AND ACTION ARE THE SDA'S TOO (sda_sync), as MS-DOS's
        ; 59h reads them: IFSMGR's for a call it answered itself, and 0
        ; with code 0, locus and all (MS-DOS 6.22 after a write with 32-bit
        ; file access: 0000 00/00/00).  The row's until 2026-12-20 (LOC6.TXT
        ; A5).
        push    es
        mov     es,[rd_lowseg]
        mov     bx,word ptr es:[RL_SDA + SD_ACTION]
        or      ax,ax
        jnz     f59_put
        mov     ch,byte ptr es:[RL_SDA + SD_LOCUS]
f59_put:
        pop     es
        mov     [bp+F_BX],bx
        mov     byte ptr [bp+F_CX+1],ch
        jmp     i21_ok

;--- rd_errloc - AX = an error code -> BH class, BL action and CH locus
;--- as a failure with it writes them: its row of rd_errtab, FFh there
;--- the critical error's locus (rcr_note) and LOC_CALL the call's
;--- (rd_callloc), and 83's three the failed question's (rd_f59), as
;--- the kernel's err_classify.  fn59's, rs_end's and rd_note's.  All
;--- else kept.
rd_errloc:
        push    si
        call    rd_errrow
        mov     bh,[si+1]
        mov     bl,[si+2]
        mov     ch,[si+3]
        cmp     ch,0FFh
        jne     rel_call
        mov     ch,[rd_c24loc]
rel_call:
        cmp     ch,LOC_CALL
        jne     rel_f24
        mov     ch,[rd_callloc]
rel_f24:
        cmp     ax,ERR_FAIL24
        jne     rel_out
        mov     bh,byte ptr [rd_f59]
        mov     ch,byte ptr [rd_f59+1]
        mov     bl,byte ptr [rd_f59+2]
rel_out:
        pop     si
        ret

;--- rd_note - AX = an error noted where no failure ends the call (36h's
;--- FFFFh, a critical error's question): 59h says it, and the call is
;--- at its locus (rd_errloc), as i21_fail's are at rs_end.  All but the
;--- flags kept.
rd_note:
        mov     [rd_lasterr],ax
        push    bx
        push    cx
        call    rd_errloc
        mov     [rd_callloc],ch
        pop     cx
        pop     bx
        ret

;--- rd_errrow - AX = an error code -> SI = its row of rd_errtab, or
;--- rd_errunk's for a code not there.  rd_errloc's.  All else kept.
rd_errrow:
        push    cx
        mov     si,OFFSET rd_errtab
rer_scan:
        movzx   cx,byte ptr [si]
        jcxz    rer_none
        cmp     cx,ax
        je      rer_out
        add     si,4
        jmp     short rer_scan
rer_none:
        mov     si,OFFSET rd_errunk
rer_out:
        pop     cx
        ret

;--- rd_locbegin - BL = the function of a call that is starting: the
;--- locus goes back to 1 for every one but 0-0Ch and 59h, as the
;--- kernel's loc_begin (INT21.INC) and MS-DOS's dispatcher put it
;--- (DOS4SRC dos\disp.asm, DSKROUT).  rd_path makes it 2, rd_devdir 1
;--- again, a file's read 2 and its write 2 with sharing on (rs_iochk),
;--- a device's read or write 4, 4400h 2 or 4 and a redirector what it
;--- leaves (net_call), as the kernel's (err_classify); rs_end keeps it
;--- for 59h.  All kept.
rd_locbegin:
        cmp     bl,0Ch
        jbe     rlb_out
        cmp     bl,59h
        je      rlb_out
        mov     byte ptr [rd_callloc],1
        mov     byte ptr [rd_n2no],0    ; and no refusal yet (rs_end)
rlb_out:
        ret

;--- rd_noshare - a file's open, create, delete (41h) or 4301h has worked
;--- on this DOS's disk: without sharing (SHARE=OFF, rs_on) its locus is
;--- 1, with it 2 (rd_path's).  MS-DOS 6.22 asks SHARE about these four,
;--- and without SHARE, or in a box of Windows for Workgroups without
;--- VSHARE, 59h's locus is 1 after them (LOC6.TXT C1; the kernel's
;--- loc_noshare).  Both said 2.  sub_open, sub_create, fn41 and fn43's.
;--- Not for an FCB's call (AH below 30h: 0Fh that works is 2 in 6.22
;--- either way, LOC6.TXT G7) nor 4Bh's open, as the kernel's: the
;--- function as it was asked (rs_end), which 4301h's AX has replaced in
;--- this frame by now.  All but the flags kept.
;---
;--- rd_nsfcb - the same for a file 13h deletes or 17h renames, which
;--- MS-DOS 6.22 asks SHARE about too (REN_DEL_Check, DOS4SRC dos\
;--- delete.asm): 59h's locus 1 after it without sharing (measured,
;--- FCB35.TXT).  The function is not looked at.  All but the flags kept.
rd_noshare:
        cmp     byte ptr [rs_on],0
        jne     rns_out
        push    es
        push    si
        les     si,dword ptr [bp+F_OWNOFF]
        cmp     byte ptr es:[si+F_AX+1],30h
        jb      rns_pop
        cmp     byte ptr es:[si+F_AX+1],4Bh
        je      rns_pop
        mov     byte ptr [rd_callloc],1
rns_pop:
        pop     si
        pop     es
rns_out:
        ret
rd_nsfcb:
        cmp     byte ptr [rs_on],0
        jne     rns_out
        mov     byte ptr [rd_callloc],1
        ret

;--- sda_userax - AX = the caller's AX (RMDOS.ASM, i21): USER_IN_AX in
;--- the SDA, where MS-DOS's dispatcher leaves it and a redirector looks
;--- to see which call one of its own is part of, and the process into
;--- PROC_ID.  All but the flags kept.  RMINFO.INC's until 2026-12-20.
;---
;--- AS MS-DOS WRITES THEM (DOS4SRC dos\disp.asm): PROC_ID for every
;--- call, USER_IN_AX for 0 and the calls above 0Ch but 59h, and neither
;--- for 33h, 50h, 51h, 62h, 64h and a function there is none of, which
;--- are answered first.  MS-DOS 6.22, measured (LOC6.TXT B1, B2).  This
;--- wrote USER_IN_AX for every call and PROC_ID only for a redirector's
;--- (net_call) until 2026-12-20.  The kernel's is sda_callin.
sda_userax:
        cmp     ah,33h
        je      sua_out
        cmp     ah,50h
        je      sua_out
        cmp     ah,51h
        je      sua_out
        cmp     ah,62h
        je      sua_out
        cmp     ah,64h
        je      sua_out
        cmp     ah,I21_MAX
        jb      sua_known
        cmp     ah,0F1h                 ; PM-DOS's own (RMDOS.ASM, i21_past)
        jne     sua_out
sua_known:
        push    es
        push    dx
        mov     es,word ptr cs:[rd_lowseg]
        mov     dx,word ptr cs:[rd_psp]
        mov     word ptr es:[RL_SDA + SD_PROCID],dx
        pop     dx
        or      ah,ah
        jz      sua_ax
        cmp     ah,0Ch
        jbe     sua_pop
        cmp     ah,59h
        je      sua_pop
sua_ax:
        mov     word ptr es:[RL_SDA + SD_USERAX],ax
sua_pop:
        pop     es
sua_out:
        ret

;--- sda_err - sda_sync's (RMINFO.INC), ES = the low segment: 59h's code
;--- into the published SDA, and its class and action with it.  All kept.
;---
;--- THE CLASS AND ACTION ARE KEPT WITH THE CODE, where MS-DOS keeps them
;--- (06h, 07h) and fn59 reads them: 0 here until 2026-12-20 (LOC6.TXT
;--- B3).  Only for a code that is new: one IFSMGR wrote for a call it
;--- answered itself stays as IFSMGR wrote it.  0 for code 0.  83's every
;--- time: its class is the failed question's (rd_errloc).
sda_err:
        pushf
        push    ax
        mov     ax,word ptr cs:[rd_lasterr]
        cmp     ax,word ptr es:[RL_SDA + SD_EXTERR]
        jne     sde_new
        cmp     ax,ERR_FAIL24
        jne     sde_out
sde_new:
        mov     word ptr es:[RL_SDA + SD_EXTERR],ax
        push    bx
        push    cx
        xor     bx,bx
        or      ax,ax
        jz      sde_put
        push    ds
        push    cs
        pop     ds
        call    rd_errloc               ; -> BH class, BL action
        pop     ds
sde_put:
        mov     word ptr es:[RL_SDA + SD_ACTION],bx
        pop     cx
        pop     bx
sde_out:
        pop     ax
        popf
        ret

;--- code, class, action, locus: the kernel's err_xlat, row for row,
;--- whose "m" rows are MS-DOS 6.22's measured answers (INT21.INC says
;--- which).  A locus of FFh is the device's (rcr_note), and LOC_CALL
;--- the call's (rd_callloc, rs_end).  12, 16, 17 and 19-36 came on
;--- 2026-12-09, with the room.  2, 3, 15, 16, 18 and 80 said 1 until
;--- 2026-12-20, when the locus came to be written at the failure
;--- (rs_end): MS-DOS 6.22 says 2 (FCB.TXT R1, LOC5.TXT 2.11).  A zero
;--- code ends it.
rd_errtab:
        db  ERR_FUNC,      07h, 04h, 01h
        db  ERR_NOFILE,    08h, 03h, 02h
        db  ERR_NOPATH,    08h, 03h, 02h
        db  ERR_NOHANDLES, 01h, 04h, 01h
        db  ERR_ACCESS,    03h, 03h, LOC_CALL
        db  ERR_BADHANDLE, 07h, 04h, 01h
        db  ERR_BADMCB,    04h, 05h, 05h
        db  ERR_NOMEM,     01h, 04h, 05h   ; m: 8, 9 and 17 said 1
        db  ERR_BADBLOCK,  07h, 04h, 05h   ; m  until 2026-12-20 (LOC6)
        db  ERR_EXEFMT,    09h, 04h, 01h
        db  ERR_BADACCESS, 07h, 04h, 01h
        db  ERR_BADDRIVE,  08h, 03h, 02h
        db  ERR_CURDIR,    03h, 03h, 02h
        db  ERR_NOTSAME,   0Dh, 03h, 02h   ; m
        db  ERR_NOMORE,    08h, 03h, 02h
        db  ERR_WRPROT,    0Bh, 07h, 0FFh
        db  20,            04h, 05h, 01h
        db  ERR_NOTRDY,    05h, 07h, 0FFh
        db  ERR_BADFUNC,   04h, 05h, 01h
        db  23,            0Bh, 04h, 0FFh
        db  24,            04h, 05h, 01h
        db  25,            05h, 01h, 0FFh
        db  ERR_NOTDOS,    0Bh, 07h, 0FFh
        db  27,            0Bh, 04h, 0FFh
        db  28,            02h, 07h, 04h
        db  29,            05h, 04h, 0FFh
        db  30,            05h, 04h, 0FFh
        db  31,            0Dh, 04h, 0FFh
        db  32,            0Ah, 02h, 03h   ; redirector; ours at 2 (rs_loc)
        db  33,            0Ah, 02h, 0FFh
        db  34,            0Bh, 07h, 0FFh
        db  35,            07h, 04h, 01h
        db  36,            01h, 04h, 05h
        db  ERR_NETBUSY,   02h, 02h, 02h
        db  ERR_EXISTS,    0Ch, 03h, 02h
        db  ERR_FAIL24,    0Dh, 04h, 01h
        db  ERR_CANTMAKE,  01h, 04h, 02h   ; measured, R11; RMDOS's alone
        db  0
rd_errunk:
        db  0, 0Dh, 07h, 01h
rd_c24loc   db  2                       ; the critical error's locus (rcr_note)
rd_callloc  db  1                       ; the locus the call is at, which
                                        ; rs_end puts in the SDA: each
                                        ; box's, with rd_c24loc (RMCON2.INC,
                                        ; rd_inst)
rd_callerr  db  0                       ; 2: 59h's code was noted in this
                                        ; call at the call's locus, though
                                        ; its row is not LOC_CALL
                                        ; (file_commit); rs_end clears it.
                                        ; Each box's, with the two above
IF (OFFSET rd_callloc - OFFSET rd_c24loc) NE 1
        .ERR    <RMDEV3.INC: rd_c24loc and rd_callloc are no longer two bytes in a row>
ENDIF
IF (OFFSET rd_callerr - OFFSET rd_callloc) NE 1
        .ERR    <RMDEV3.INC: rd_callloc and rd_callerr are no longer two bytes in a row>
ENDIF
