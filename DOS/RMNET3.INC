;=====================================================================
; RMNET3.INC - more of the network redirector server (RMNET2.INC),
;              behind the stack slots
;
; Included from RMDOS.ASM after RMXOPEN.INC.  The code in front of the
; slots is pinned at RD_STKORG and full (RMSTK.INC), so what the server
; gains from 0.72 on is here, and RMNET2.INC's dispatch jumps to it.
;=====================================================================

;---------------------------------------------------------------------
; 110Eh SET ATTRIBUTES - the SDA's WFP_START names the file, and the new
; attributes are the word the client pushed before its INT 2Fh (RMNET.INC,
; net_call): above the interrupt's three words and the DS and ES
; n2_serve pushed.  The driver sets them on the server (REDIR_SETATTR)
; and answers 0, "file not found" or "access denied".  File Manager sets
; a file's attributes after it renames one; until 2026-11-26 the call was
; not served and the 4301h failed with "invalid function".  Done, AX is
; 4301h: DOS hands the caller what the redirector leaves in AX (fn43,
; RMFILE2.INC), and 4301h is what a program sees after it sets a file's
; attributes on a share of Microsoft's own redirector - a DOS box of
; WfW 3.11 on MS-DOS 6.22, measured 2026-12-01 - and what the kernel
; leaves on its own net letters.
;---------------------------------------------------------------------
n2_setattr:
        push    bp
        mov     bp,sp
        mov     ax,[bp+12]              ; BP ES DS IP CS FLAGS, then the word
        pop     bp
        call    n2_reqzero              ; keeps EAX
        mov     dword ptr [n2_req+NR_OP],REDIR_SETATTR
        mov     word ptr [n2_req+NR_ATTR],ax
        call    n2_setpath
        call    n2_do                           ; AX = why, on failure
        jc      n2_fail
        mov     ax,4301h
        jmp     n2_ok

;---------------------------------------------------------------------
; n2_crwhich - called by n2_open for 1117h: [n2_crdisp] = what the create
; is.  The client pushed the attribute in AL and, in AH, whether a file
; that is there is refused (5Bh, and 6Ch's "create it only if it is not
; there") rather than emptied (RMNET.INC, sc2_net).  Until 2026-11-26
; that byte was not read and every create emptied the file.  Under the
; call's return: n2_serve's ES and DS, the interrupt's IP CS FLAGS, and
; the word.  All registers kept.
;---------------------------------------------------------------------
n2_crwhich:
        push    bp
        mov     bp,sp
        push    ax
        mov     al,[bp+14]                      ; the word's AL: the attribute,
        and     al,27h                          ; read-only, hidden, system,
        mov     [n2_crattr],al                  ; archive (n2_opath)
        pop     ax
        mov     byte ptr [n2_crdisp],1          ; create or empty
        cmp     byte ptr [bp+15],0              ; BP ret ES DS IP CS FL, word's AH
        je      n2cw_out
        mov     byte ptr [n2_crdisp],3          ; a new file only (REDIR.H)
n2cw_out:
        pop     bp
        ret

;---------------------------------------------------------------------
; n2_opath - n2_open's n2_setpath, and NR_ATTR = the attribute a create
; gives the file (n2_crwhich), as Microsoft's redirector sends it (WfW
; 3.11, measured 2026-12-13); an open sends none.  Until then a file 3Ch
; made read-only on a share was a plain one.  Registers kept.
;---------------------------------------------------------------------
n2_opath:
        call    n2_setpath
        cmp     byte ptr [n2_crdisp],0
        je      n2op_out                        ; 1116h: an open
        push    ax
        mov     al,[n2_crattr]
        mov     byte ptr [n2_req+NR_ATTR],al
        pop     ax
n2op_out:
        ret

;---------------------------------------------------------------------
; n2o_why - n2_open's refusal, AX = the driver's DOS error.  A file open
; elsewhere (32) is answered as MS-DOS 6.22 answers it under Microsoft's
; redirector (the kernel's net_share, NETFS.INC, says what was
; measured): an open in compatibility mode or an FCB's, and a create,
; asks INT 24h with DI = 20h and AH = 18h - Retry opens again, Fail is
; 83, which the client makes 5 - and an open in a deny mode is 32, which
; the client makes 5.  Any other refusal fails as it came.
;---------------------------------------------------------------------
IFNDEF ERR_SHARING
ERR_SHARING     EQU     20h
ENDIF
n2o_why:
        cmp     ax,ERR_SHARING
        jne     n2ow_out
        les     di,dword ptr [n2_sftptr]
        mov     al,byte ptr es:[di+SFT_MODE]
        and     al,70h                          ; the sharing
        jz      n2ow_ask                        ; 0: compatibility
        cmp     al,70h                          ; 7: an FCB's
        mov     ax,ERR_SHARING                  ; (MOV keeps the flags)
        jne     n2ow_out                        ; a deny mode
n2ow_ask:
        call    n2_shareask
        jne     n2ow_out                        ; AX = 83
        les     di,dword ptr [n2_sftptr]
        jmp     n2o_nocreate
n2ow_out:
        jmp     n2_fail

;--- n2_shareask - the sharing question for the drive in n2_letter:
;--- INT 24h with DI = 20h and AH = 18h, Retry and Fail.  -> ZF for a
;--- Retry; else NZ and AX = 83, whose 59h is 0Ah/2/3.  AL lost.
;--- n2_codeask - the same with DI = [rd_xcode] (n2_lockask's 21h).
n2_shareask:
        mov     byte ptr [rd_xcode],20h         ; the code as it is
n2_codeask:
        mov     al,[n2_letter]
        mov     ah,CEA_FAIL OR CEA_RETRY
        call    rd_ncode
        mov     word ptr [rd_f59],030Ah         ; 83's after a Fail: the
        mov     byte ptr [rd_f59+2],02h         ; sharing's own, 0Ah/2/3
        cmp     al,CRA_RETRY
        mov     ax,ERR_FAIL24                   ; (MOV keeps the flags)
        ret

;---------------------------------------------------------------------
; n2_pathno, n2_renno - n2_pathop's and n2_rename's refusal, AX = the
; driver's DOS error.  A DELETE OR A RENAME OF A FILE OPEN ELSEWHERE (32)
; asks INT 24h as an open in compatibility mode does (n2o_why): MS-DOS
; 6.22 asks it so under Microsoft's redirector for 41h, 56h, 13h and 17h,
; whatever the holder's sharing (measured 2026-12-20, FCB2.TXT, Q3; the
; kernel's net_held, NETFS.INC).  Retry sends the call again; Fail is 83,
; which the client makes 5 (rd_netout) or an FCB call's FFh.  It was 5
; with no question.
;
; THE PROGRAM'S OWN OPEN IS ASKED ABOUT TOO (LCK, 2026-12-21; AFTER-
; REVIEW 17 B5).  It was 5 with no question while the program had a file
; of the drive open in compatibility mode through a handle (n2_owncompat,
; gone) - a handle from its parent counted as its own.  That redirector
; asks then, and deletes or renames a file open only by FCBs, which the
; driver now closes at the server first (SMBFS, fcb_let_go): measured,
; LCK.TXT, part e; the kernel's net_held.
;---------------------------------------------------------------------
n2_renno:
        mov     dword ptr [n2_pathfn],REDIR_RENAME      ; what a Retry makes
        jmp     short n2_held
n2_pathno:
        cmp     dword ptr [n2_pathfn],REDIR_DELETE
        jne     n2hd_out                        ; MD, RD, CD, 4300h: as it came
n2_held:
        cmp     ax,ERR_SHARING
        jne     n2hd_out
        call    n2_shareask
        jne     n2hd_out                        ; AX = 83
        cmp     dword ptr [n2_pathfn],REDIR_RENAME
        je      n2_rename
        jmp     n2_delete
n2hd_out:
        jmp     n2_fail

;---------------------------------------------------------------------
; 1107h COMMIT - ES:DI = the SFT (2026-12-21, AFTER-REVIEW item 50 S2).
; DOS sends it for a 68h on a file whose flags word is not clean (fn68,
; RMFILE2.INC; DOS4SRC dos\close.asm, DOS_COMMIT).  A write here is at
; the server when 1109h answers, so nothing is held to send: the file
; is clean again, and 4400h says 004Ah after the 68h, as Windows for
; Workgroups' redirector says it (measured, DEV47.TXT 2.5).  SFF_WRITTEN
; stays, so the close still dates the file by the clock (n2_close).
; Until then 1107h was not this server's, and 68h was not asked.
;---------------------------------------------------------------------
n2_commit:
        or      byte ptr es:[di+SFT_DEVINFO],NF_CLEAN
        jmp     n2_ok

;--- n2_simine - SI = a file table entry in this segment (DS = CS): ZF
;--- if it is one of this server's files, as n2_sftmine asks of ES:DI.
;--- Every register is kept.
n2_simine:
        push    ax
        cmp     word ptr [si+SFT_DEVPTR],OFFSET n2_sig
        jne     n2si_out
        mov     ax,cs
        cmp     word ptr [si+SFT_DEVPTR+2],ax
n2si_out:
        pop     ax
        ret

;=====================================================================
; A SHARE'S LOCKS ARE THE SERVER'S (LCK, 2026-12-21; AFTER-REVIEW 9 R13).
; A 5Ch on a share in a box was "done" and locked nothing: DOS hands it to
; the redirector (DOS4SRC dos\lock.asm, Net_Xlock, INT 2Fh 110Ah), and
; RMDOS did not (RMSHARE.INC, rs_lock, does now) nor did this server
; answer it.  Now the driver locks the range at the server for the
; program - its machine and its PSP (n2_owner) - through the handle, as
; the kernel's own 5Ch does (NETFS.INC, net_lock), and lets what the
; program left locked go when it ends (111Dh, REDIR_ENDED).
;=====================================================================

;---------------------------------------------------------------------
; 110Ah LOCK - ES:DI = the SFT, BL = 0 lock or 1 unlock, CX = the ranges
; (DOS sends 1), and the caller's DS:DX -> the range: its first byte and
; its length, two dwords (Lock_Buffer).  The caller's DS is under n2_serve's
; ES on the stack.  A driver from before REDIR_LOCK leaves NR_STATUS as it
; found it, 1: the client then answers as before.
;---------------------------------------------------------------------
n2_lockin:
        call    n2_sftmine              ; ZF + n2_letter: ours
        jnz     n2_notours              ; another redirector's (RMCD's: 1)
        mov     eax,dword ptr es:[di+SFT_START] ; the driver's handle
        call    n2_reqzero              ; keeps EAX
        mov     dword ptr [n2_req+NR_OP],REDIR_LOCK
        mov     dword ptr [n2_req+NR_HANDLE],eax
        movzx   eax,bl
        mov     dword ptr [n2_req+NR_SPARE],eax
        push    bp
        mov     bp,sp
        push    es
        mov     es,[bp+4]               ; BP ES DS: the caller's DS
        mov     si,dx
        mov     eax,es:[si]
        mov     dword ptr [n2_req+NR_POSLO],eax
        mov     eax,es:[si+4]
        mov     dword ptr [n2_req+NR_COUNT],eax
        pop     es
        pop     bp
        mov     dword ptr [n2_req+NR_STATUS],ERR_FUNC
        push    bx
        call    n2_do                   ; AX = why, on failure
        pop     bx                      ; (POP keeps the flags)
        jc      n2_fail
        or      bl,bl
        jnz     n2lk_ok
        mov     byte ptr [n2_locked],1  ; a lock was taken: tell 111Dh
n2lk_ok:
        jmp     n2_ok

;---------------------------------------------------------------------
; 111Dh - a process is ending, not to stay resident, and its files are
; closed (RMMEM.INC, term_common): what it still has locked through a
; handle that stays open - its parent's - goes, REDIR_ENDED for it
; (n2_owner).  Asked of the driver only once a lock has been granted
; here (n2_locked): until then there is nothing to let go.  Answered as
; before, not ours: the call is every redirector's, and nobody looks at
; the answer.
;---------------------------------------------------------------------
n2_endin:
        cmp     byte ptr [n2_locked],0
        je      n2ei_out
        pushad                          ; term_common's registers
        mov     al,REDIR_ENDED
        call    n2_reqop
        call    n2_pdapi                ; best effort
        popad
n2ei_out:
        jmp     n2_notours

;--- n2_owner - n2_reqzero's: NR_OWNER = whose call it is, 80000000h |
;--- (the machine's User_ID << 16) | the PSP - the pair RMSHARE.INC tells
;--- programs apart by (rs_me, rd_psp), and bit 31 says "a box's" to the
;--- driver.  Registers kept.
n2_owner:
        push    eax
        push    dx
        call    sb_me                   ; DX = the machine
        movzx   eax,dx
        or      ax,8000h
        shl     eax,16
        mov     ax,[rd_psp]
        mov     dword ptr [n2_req+NR_OWNER],eax
        pop     dx
        pop     eax
        ret

n2_locked   db  0                       ; a 110Ah lock was granted (n2_endin)

n2_crattr   db  0                       ; a create's attribute (n2_crwhich)

;---------------------------------------------------------------------
; n2o_big - n2_open's file of 4GB or more (NR_SIZEHI not 0), ES:DI = its
; SFT.  For reading it goes on as a file of FFFFFFFFh bytes, read-only, as
; the driver lists it; asked for writing, the server's handle goes back
; and the open is 5 - as the kernel's net_newsft (NETFS.INC) holds one,
; and says why.
;---------------------------------------------------------------------
n2o_big:
        test    byte ptr es:[di+SFT_MODE],3     ; the access: 0 reading only
        jnz     n2ob_deny
        mov     dword ptr [n2_req+NR_SIZELO],0FFFFFFFFh
        or      byte ptr [n2_req+NR_ATTR],ATTR_READONLY
        jmp     n2o_sized
n2ob_deny:
        mov     eax,dword ptr [n2_req+NR_HANDLE]
        call    n2_reqzero                      ; keeps EAX
        mov     dword ptr [n2_req+NR_OP],REDIR_CLOSE
        mov     dword ptr [n2_req+NR_HANDLE],eax
        call    n2_pdapi                        ; best effort
        mov     ax,ERR_ACCESS
        jmp     n2_fail

;---------------------------------------------------------------------
; n2_uncapi - INT 2Fh AX=PMN_API, BX=PMN_SIG (RMINFO.INC): which share a
; NET USE letter is, for PMNET.DRV, the Windows network driver that shows
; the kernel's letters as network connections (0.72).  DL = the drive,
; 0 = A; ES:DI -> PMN_NAMELEN bytes.  -> BX = PMN_ANS, and AX = 0 with
; "\server\share" there; AX = 15 for a letter that is not one of the
; kernel's NET USE letters; AX = 21 while n2_req is out for another VM
; (ask again).  BX anything else: not this call, nothing touched.
; Windows for Workgroups' own redirector answers DOS's 5F02h list itself
; and never passes it on, so the driver asks here.  CX, DX, SI, DI, DS
; and ES kept.
;---------------------------------------------------------------------
n2_uncapi:
        cmp     bx,PMN_SIG
        jne     nua_ret
        sti
        cld
        push    ds
        push    cx
        push    dx
        push    si
        push    di
        push    cs
        pop     ds
        mov     ax,21                           ; busy: ask again
        cmp     byte ptr [n2_busy],0
        jne     nua_out
        mov     ax,15                           ; not a NET USE letter
        cmp     dl,RMX_NROWS
        jae     nua_out
        movzx   ecx,dl
        bt      dword ptr [rd_netmap],ecx
        jnc     nua_out
        mov     [n2_letter],dl
        mov     al,REDIR_UNC
        call    n2_reqop
        call    n2_do
        mov     ax,15                           ; (MOV: the carry stays)
        jc      nua_out
        mov     si,OFFSET n2_req + NR_PATH      ; ASCIIZ, cut to the buffer
        mov     cx,PMN_NAMELEN - 1
nua_copy:
        lodsb
        or      al,al
        jz      nua_end
        stosb
        loop    nua_copy
nua_end:
        mov     byte ptr es:[di],0
        xor     ax,ax
nua_out:
        mov     bx,PMN_ANS
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     ds
nua_ret:
        iret

;=====================================================================
; WHEN A SERVER IS GONE (2026-12-08): what MS-DOS 6.22 answers under
; Windows for Workgroups 3.11's own redirector, measured (KERN3.TXT),
; and what the kernel answers on its own NET USE letters (NETFS.INC):
; each call in its own words with 59h keeping the redirector's code, and
; the critical error "not ready" for a listing that broke off and for a
; read or a write on a handle whose server is gone.  Behind the slots,
; for the room: the code in front of them is full.
;=====================================================================

;---------------------------------------------------------------------
; rd_ncrit - rd_crit's question for a redirector's drive (RMDISK.INC):
;            AL = the drive (A: = 0), AH = INT 24h's AH (what was being
;            done, and the answers offered); DI is 2, "not ready", and
;            BP:SI the block stand-in.  -> AL = CRA_RETRY or CRA_FAIL;
;            everything else kept.  After it 59h's 83 is class 5, locus
;            2 (rd_f59), as MS-DOS says it then.  For this DOS's own
;            redirector, RMNET2.INC - MS-DOS asks the same question under
;            Microsoft's (the kernel's net_crit, NETFS.INC).
;---------------------------------------------------------------------
rd_ncrit:
        mov     byte ptr [rd_xcode],2           ; not ready
;--- rd_ncode - rd_ncrit with DI given in [rd_xcode] (n2o_why)
rd_ncode:
        mov     word ptr [rcr_hdp],OFFSET rd_blkdev
        call    rcr_given
        mov     word ptr [rd_f59],0205h         ; hardware, block device,
        mov     byte ptr [rd_f59+2],04h         ; abort
        ret
;--- rcr_given - AX = INT 24h's AX, [rd_xcode] its DI, [rcr_hdp] its
;--- BP:SI: rd_crit's question asked with them as given (rcr_netask).
rcr_given:
        mov     [rcr_net],ax
        mov     byte ptr [rcr_isnet],1
        jmp     rcr_may                         ; rd_crit past its first lines
rcr_netask:                                     ; rd_crit's, for rcr_given
        mov     ax,[rcr_net]
        mov     [cr24_ah],ah
        mov     [cr24_drv],al
        mov     ax,[rcr_hdp]
        mov     word ptr [cr24_hdr],ax
        mov     word ptr [cr24_hdr+2],cs        ; both headers are ours
        jmp     rcr_hdr

;---------------------------------------------------------------------
; RMNET2.INC's ends for these.  nff_broke: a find-first whose listing
; broke off (21) - the critical error, reading; Retry lists again, Fail
; is 83, which the client makes 18.  nrd_fail / nwr_fail: a read's or a
; write's trip failed (AX = why) - for a server that is gone (54) the
; critical error, Retry the trip again, Fail 83 (the client makes it
; 5); any other reason the call's failure as it came.  ndi_why: 110Ch
; with the server gone fails (the client's 36h then says FFFFh, and 59h
; 54) where a server that only would not say is given a guess.
;---------------------------------------------------------------------
nff_broke:
        call    n2_rwgone
        je      n2_findfirst
        jmp     n2_fail
nrd_fail:
        call    n2_rwgone
        je      nrd_loop
        jmp     n2_fail
nwr_fail:
        call    n2_rwgone
        je      nwr_loop
        jmp     n2_fail
ndi_why:
        cmp     ax,ERR_NETBUSY
        jne     ndi_guess
        pop     edi                             ; n2_diskinfo's
        pop     esi
        jmp     n2_fail

;--- n2_rwgone - AX = why a read's or a write's trip failed.  -> ZF for a
;--- Retry; NZ and AX = 83 for a Fail, or AX as it came when the server is
;--- not what is gone.  Other registers kept.  A lock in the way is
;--- n2_lockask's.
n2_rwgone:
        cmp     ax,21h                          ; LCK: ERR_LOCKVIOL (RMSHARE.INC)
        je      n2_lockask
        cmp     ax,ERR_NOTRDY                   ; (a listing, nff_broke)
        je      nrg_ask
        cmp     ax,ERR_NETBUSY
        jne     nrg_out                         ; NZ: as it came
nrg_ask:
        mov     al,[n2_letter]
        mov     ah,CEA_FAIL OR CEA_RETRY        ; "reading", for a write
        call    rd_ncrit                        ; too: MS-DOS's AH (18h)
        cmp     al,CRA_RETRY
        je      nrg_out
        mov     ax,ERR_FAIL24                   ; (MOV keeps the NZ)
nrg_out:
        ret

;--- n2_lockask - n2_rwgone's: a lock at the server in the way of a read
;--- or a write (33) through the file in n2_sftptr (LCK, 2026-12-21).  In
;--- compatibility mode or an FCB's, INT 24h with DI = 21h and AH = 18h,
;--- Retry and Fail, 59h saying 21h at the network's locus meanwhile
;--- (rcr_note), and 83 at 0Ah/2/3 after a Fail; in a deny mode 33 with
;--- no question.  As MS-DOS 6.22 answers under Microsoft's redirector
;--- (measured, LCK.TXT, w2 a and b; the kernel's net_lockq).  -> as
;--- n2_rwgone.
n2_lockask:
        push    es
        push    di
        les     di,dword ptr [n2_sftptr]
        mov     al,byte ptr es:[di+SFT_MODE]
        pop     di
        pop     es
        and     al,70h                          ; the sharing
        jz      nla_ask                         ; 0: compatibility
        cmp     al,70h                          ; 7: an FCB's
        mov     ax,21h                          ; (MOV keeps the flags)
        jne     nrg_out                         ; a deny mode: NZ, 33
nla_ask:
        mov     byte ptr [rd_xcode],21h         ; the code as it is
        jmp     n2_codeask

;--- f36_nbad - RMDISK.INC's 36h on a redirector's drive that would not
;--- say: AX = FFFFh, and 59h the redirector's reason (54 for a server
;--- that is gone, as MS-DOS says it), at its locus (rd_note).
f36_nbad:
        call    rd_note
        jmp     f36_bad

;---------------------------------------------------------------------
; n2_waitset - a bridge call's wait starts: n2_since = now, the BIOS
; tick (rd_ticks), and the op not yet the driver's (n2_mine).  Called
; where n2_pdrun (RMNET2.INC) and rb_redir (RMBRG.INC) begin to poll.
; Registers kept.
;
; n2_waited - after a poll that left [n2_req] unfinished: -> CF while
; fewer than N2_WAITMAX ticks have passed since n2_since; NC, and
; NR_STATUS = AX = N2_ELOST, once they have: the op is given up
; (RMNET2.INC, at N2_WAITMAX, says why it is so long).  The first poll
; after which the block says REDIR_PENDING - a slice of the op has run,
; so the driver has it - starts the count again: the time a call waits
; for the driver (another box's op, or one given up before) is counted
; apart from its own op's.  40:6C goes back to 0 at midnight,
; RD_DAYTICKS (1800B0h) into the day (rd_hund), so a count below the
; start is the next day's.  Registers kept but AX at the limit: EAX's
; top half may be the program's (RMDOS's INT 21h saves the 16-bit
; registers only), and the count these replace did not touch it.
;
; One wait at a time: a box's DOS call holds DOSMGR's critical section
; (crit_in, RMDOS.ASM) while it polls, and there is one n2_req.  The start
; is kept here, not in a register, so that the poll loop in front of the
; stack slots, where room is short, costs no more than the count did.
;---------------------------------------------------------------------
n2_since    dd  0                               ; the tick the wait started
n2_mine     db  0                               ; 1 once the driver has the op
n2_waitset:
        push    eax
        mov     byte ptr [n2_mine],0
        call    rd_ticks                        ; (RMDISK.INC)
        mov     [n2_since],eax
        pop     eax
        ret
n2_waited:
        push    eax
        cmp     byte ptr [n2_mine],0
        jne     nwt_count                       ; the driver's already
        cmp     byte ptr [n2_req+NR_STATUS],REDIR_PENDING
        jne     nwt_count                       ; not yet: still waiting for it
        call    n2_waitset                      ; the driver's from this poll:
        inc     byte ptr [n2_mine]              ; its own time starts now
nwt_count:
        call    rd_ticks
        sub     eax,[n2_since]
        jnc     nwt_since
        add     eax,RD_DAYTICKS                 ; past midnight
nwt_since:
        cmp     eax,N2_WAITMAX
        pop     eax                             ; (POP keeps the flags)
        jb      nwt_out                         ; CF: wait on
        mov     byte ptr [n2_req+NR_STATUS],N2_ELOST    ; (it was 0 or
        mov     ax,N2_ELOST                     ; 0FFh; NC, from the CMP)
nwt_out:
        ret
