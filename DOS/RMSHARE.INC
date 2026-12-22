;=====================================================================
; RMSHARE.INC - file sharing and record locking under Windows, as
;               Windows for Workgroups 3.11 answers them on MS-DOS 6.22
;               with its VSHARE.386 (VSH.TXT, sections 3 and 11)
;
; UNTIL 2026-12-13 RMDOS HAD NONE.  Every open succeeded whatever the
; file's other opens had asked to deny, 5Ch said "done" and locked
; nothing, a read or a write went through anyone's lock, and a file
; another box had open could be deleted - its holder then wrote into
; clusters the FAT said were free.  VSHARE.386 loads and waits to be
; called through SHARE's jump table, which RMDOS never calls.
;
; THE RULES ARE VSHARE'S, measured on WfW 3.11 on MS-DOS 6.22:
;
;   OPEN.  A new open is judged against every other open of the SAME
;   FILE - one drive, directory sector and entry: SFT_DRIVE, SFT_DIRLBA,
;   SFT_DIROFF - by SHARE's table (INC\CUCA.INC), read as VSHARE reads
;   it: a compatibility-mode read is a deny-write read, and a
;   compatibility-mode write or read/write is deny-both, except that it
;   may stand beside a deny-none read.  Two compatibility opens of one
;   virtual machine never conflict.  An FCB opens in compatibility
;   mode, read and write (for reading alone if the file is read-only).
;   A refusal is 5, with 59h 20h at 0Ah/02h/02h, and no INT 24h.
;
;   DELETE AND RENAME.  41h, 56h and the FCB's 13h and 17h refuse a
;   file that is open - after closing it, if every open of it is the
;   caller's own in compatibility mode (ShCloseFile).  41h and 13h say
;   5 and 59h 5 at 03h/03h/02h; 56h and 17h 5 and 59h 20h.  No INT 24h.
;
;   LOCK.  5Ch locks a range of a file through a handle; one that
;   overlaps any lock on the file is 21h, a full table 24h, and an
;   unlock must name a lock this handle took in this program, exactly.
;   A read or a write that meets a lock taken through another handle,
;   or by another program, is 5 with 59h 21h - asked about first
;   through a compatibility-mode or FCB handle: INT 24h, DI = 0Ch, AH =
;   1Eh reading and 1Fh writing, and 59h 83 after a Fail.
;
;   AND EVERY OPEN OF A FILE KNOWS ITS LENGTH.  A write that makes the
;   file longer, a truncation, a close's time stamp - each goes to the
;   file's other opens at once (ShSU), so that one does not write at an
;   end that is no longer the end, nor give the file a first cluster of
;   its own when another open has given it one already.
;
; WHO OWNS AN OPEN is (User_ID, PSP): the PSP alone is the same number
; in two boxes, and DOSMGR gives each virtual machine its own User_ID
; at the swappable area's 1Eh, as on MS-DOS, and swaps it with the area
; (RMINFO.INC, 5D06h).
; It is kept for each entry of the file table in the owner table, and
; with each lock.
;
; A BOX THAT IS TERMINATED, OR CRASHES, leaves its files open here -
; nothing tells a DOS.  VSHARE forgets them then.  PMDOS.386 keeps the
; numbers of such machines (PDAPI_GONE), and an open or a lock in the
; way is asked about before it refuses anything: one whose machine is
; gone is forgotten.  Its entry of the file table stays taken until
; Windows ends.  A box that ends in the ordinary way with a program
; resident holding a file keeps the file, as under VSHARE.
;
; SHARE=OFF in the kernel's CONFIG.SYS is none of this, as MS-DOS 6.22
; with neither SHARE nor VSHARE: every open and delete goes through,
; and 5Ch is 1.  The kernel says which, and how many locks, in the RMX_
; table (RMX_SHARE); 0 there is off, as from a kernel before it.
;
; BEHIND THE STACK SLOTS, where the room is: what is in front of them
; is a CALL at each place, and no more.
;=====================================================================

ERR_LOCKVIOL    EQU     21h             ; a lock is in the way
ERR_SHAREBUF    EQU     24h             ; the lock table is full
RNC_SHARE       EQU     2               ; rd_netcf: this DOS's sharing refused
RS_MINLK        EQU     20              ; the build keeps room for this many
                                        ; locks: SHARE.EXE's /L: default
RS_PDGONE       EQU     5               ; PMDOS.386's PDAPI_GONE

;--- the owner table: one entry for each entry of the file table ------
RSO_UID         EQU     0               ; dw  User_ID of the machine
RSO_PSP         EQU     2               ; dw  and the PSP that opened it
RSO_LEN         EQU     4
RSO_GONE        EQU     0FFFFh          ; RSO_UID: its machine is gone

;--- the lock table --------------------------------------------------
RSL_SFT         EQU     0               ; dw  the entry it is on, 0 = free
RSL_UID         EQU     2               ; dw  who took it: the machine
RSL_PSP         EQU     4               ; dw  ...and the program
RSL_START       EQU     6               ; dd  the first byte
RSL_END         EQU     10              ; dd  one past the last, saturated
RSL_LEN         EQU     14

;=====================================================================
; rs_layout - rd_layout's: the owner table and the lock table, after
;             the file table's second block and the pool's tags,
;             zeroed.  An owner for each entry of the first block and of
;             the pool (sft_borrow), which follows it.  As many locks as
;             the kernel's SHARE= says, or as fit before RD_TAILEND if
;             that is fewer.  With SHARE=OFF, or no room for the owners
;             (a trace build's file table may take it all), none of it.
;=====================================================================
rs_layout:
        pusha
        push    es
        push    cs
        pop     es
        xor     ax,ax
        mov     byte ptr [rs_on],al
        mov     [rs_nlk],ax
        mov     [rs_held],ax
        mov     di,[rd_nback]
        shl     di,2                    ; SBT_LEN each
        add     di,[rd_btagp]           ; past the second block and the tags
        mov     [rs_ownp],di
        mov     ax,[rd_nsft]
        add     ax,[rd_nback]
        shl     ax,2                    ; RSO_LEN each
        add     ax,di
        jc      rly_none
        cmp     ax,RD_TAILEND
        ja      rly_none
        mov     [rs_lockp],ax
        mov     bx,word ptr [rd_rows + RMX_SHARE]
        or      bx,bx
        jz      rly_none                ; SHARE=OFF
        mov     cx,RD_TAILEND
        sub     cx,ax
        mov     ax,cx                   ; the room left...
        xor     dx,dx
        mov     cx,RSL_LEN
        div     cx                      ; ...in locks
        cmp     bx,ax
        jbe     rly_count
        mov     bx,ax
rly_count:
        mov     [rs_nlk],bx
        mov     byte ptr [rs_on],1
        imul    cx,bx,RSL_LEN
        add     cx,[rs_lockp]
        sub     cx,di                   ; both tables, from the owners'
        xor     al,al
        cld
        rep     stosb
rly_none:
        pop     es
        popa
        ret

;=====================================================================
; rs_open - sub_open's and sub_create's, before the entry dir_findfcb
;           found (rp_drv, rd_delba, rd_deoff) is made an open file: may
;           it be opened in [rd_opmode]?  CF and AX = 20h if not, with
;           59h to say 20h at 0Ah/02h/02h and the call 5 (rs_refuse).
;           FCB opens come through here too, in fb_mode: 2, or 0 for a
;           read-only file - compatibility mode either way.  Every other
;           register is kept.
;=====================================================================
rs_open:
        cmp     byte ptr [rs_on],0
        jne     rop_go
        clc
        ret
rop_go:
        pushad
        call    rs_iddir
        call    rs_me
        mov     al,byte ptr [rd_opmode]
        call    rs_index
        mov     [rs_ni],bx
        mov     di,[rd_sftp]
        sub     di,SFT_LEN
rop_lp:
        call    rs_next
        jc      rop_ok
        mov     al,byte ptr [di+SFT_MODE]
        call    rs_compat
        jne     rop_judge
        mov     al,byte ptr [rd_opmode]
        call    rs_compat
        jne     rop_old
        push    si                      ; both compatibility: one machine's
        mov     si,di                   ; never conflict
        call    rs_ownof
        pop     si
        mov     dx,[bx+RSO_UID]
        cmp     dx,[rs_uid]
        je      rop_lp
rop_old:
        mov     al,byte ptr [di+SFT_MODE]
rop_judge:
        call    rs_index                ; -> BX, the old open's
        call    rs_clash
        jnc     rop_lp
        call    rs_gone                 ; in the way - unless its machine
        jc      rop_lp                  ; is gone
        popad
        mov     ax,ERR_SHARING
        jmp     rs_refuse
rop_ok:
        popad
        clc
        ret

;---------------------------------------------------------------------
; rs_index - AL = an open's mode byte -> BL = its row in the table as
;            VSHARE reads it, BH = 1 for a compatibility-mode write or
;            read/write (deny-both, but not against a deny-none read).
;            Every other register is kept.
;---------------------------------------------------------------------
rs_index:
        push    ax
        mov     bl,al
        and     bl,3
        cmp     bl,2
        jbe     rsix_acc
        mov     bl,2                    ; no such access: as read/write
rsix_acc:
        xor     bh,bh
        call    rs_compat
        je      rsix_compat
        and     al,70h
        shr     al,4
        mov     ah,3
        mul     ah                      ; the sharing mode, times 3
        add     bl,al
        pop     ax
        ret
rsix_compat:
        or      bl,bl
        jnz     rsix_cw
        mov     bl,6                    ; a compat read: deny-write read
        pop     ax
        ret
rsix_cw:
        add     bl,3                    ; a compat write: deny-both...
        inc     bh                      ; ...with the exception
        pop     ax
        ret

;--- rs_compat - AL = a mode byte: ZF if it is compatibility mode - 0,
;--- or a network FCB's 70h, which is the same thing, or one no open
;--- is given (50h, 60h; rd_okmode refuses them).  All kept.
rs_compat:
        push    ax
        and     al,70h
        jz      rsq_out
        cmp     al,40h
        jbe     rsq_deny
        cmp     al,al
        jmp     short rsq_out
rsq_deny:
        or      al,al                   ; 10h-40h: NZ
rsq_out:
        pop     ax
        ret

;--- rs_clash - BX = an open's row and flag (rs_index), [rs_ni] the new
;--- one's: CF if the two may not stand together.  AX, BX, CX lost.
rs_clash:
        cmp     byte ptr [rs_ni+1],0
        je      rscl_new
        cmp     bl,12                   ; a compat write beside a deny-none
        je      rscl_ok                 ; read, either way round
rscl_new:
        or      bh,bh
        jz      rscl_table
        cmp     byte ptr [rs_ni],12
        je      rscl_ok
rscl_table:
        movzx   cx,bl
        inc     cx
        movzx   bx,byte ptr [rs_ni]
        shl     bx,1
        mov     ax,[rs_cuca + bx]
        bt      ax,cx                   ; CF = the bit: they conflict
        ret
rscl_ok:
        clc
        ret

;=====================================================================
; rs_own - sub_fromdir's, SI = the entry it has just made an open file:
;          whose it is - and, if the file is open already, what the
;          other open knows of it: the length, first cluster and time
;          the directory entry may not have yet (ShSU's New_Sft).  All
;          kept.
;=====================================================================
rs_own:
        cmp     byte ptr [rs_on],0
        je      rsw_none
        pushad
        call    rs_ownof
        call    rs_me
        mov     ax,[rs_uid]
        mov     [bx+RSO_UID],ax
        mov     ax,[rd_psp]
        mov     [bx+RSO_PSP],ax
        call    rs_idsft
        mov     di,[rd_sftp]
        sub     di,SFT_LEN
rsw_lp:
        call    rs_next
        jc      rsw_out
        cmp     di,si
        je      rsw_lp
        mov     eax,dword ptr [di+SFT_SIZE]
        mov     dword ptr [si+SFT_SIZE],eax
        mov     eax,dword ptr [di+SFT_START]
        mov     dword ptr [si+SFT_START],eax
        mov     [si+SFT_CLUSLO],ax
        mov     eax,dword ptr [di+SFT_TIME]     ; and SFT_DATE after it
        mov     dword ptr [si+SFT_TIME],eax
rsw_out:
        popad
rsw_none:
        ret

;=====================================================================
; rs_sync - SI = an open whose file a write has just made longer, or
;           given a first cluster: the length and the chain go to every
;           other open of the file (ShSU's growth).  rs_cut - the same
;           after a truncation (file_trunc), and the others' places in
;           the chain are forgotten, since the chain was cut (ShSU's
;           shrink).  sft_grow walks on from a remembered end to the
;           real one, and fat_freechain forgets it, so rd_growsft needs
;           nothing here.  All kept.
;=====================================================================
rs_cut:
        mov     byte ptr [rs_cutf],1
        jmp     short rsy_go
rs_sync:
        mov     byte ptr [rs_cutf],0
rsy_go:
        cmp     byte ptr [rs_on],0
        je      rsy_none
        pushad
        call    rs_idsft
        mov     di,[rd_sftp]
        sub     di,SFT_LEN
rsy_lp:
        call    rs_next
        jc      rsy_out
        cmp     di,si
        je      rsy_lp
        mov     eax,dword ptr [si+SFT_SIZE]
        mov     dword ptr [di+SFT_SIZE],eax
        mov     eax,dword ptr [si+SFT_START]
        cmp     byte ptr [rs_cutf],0
        jne     rsy_new
        cmp     eax,dword ptr [di+SFT_START]
        je      rsy_lp                  ; the chain it knows, longer
rsy_new:
        mov     dword ptr [di+SFT_START],eax
        mov     [di+SFT_CLUSLO],ax
        mov     dword ptr [di+SFT_CURCLUS],0    ; walks start again from
        mov     dword ptr [di+SFT_CURIDX],0     ; the front
        jmp     short rsy_lp
rsy_out:
        popad
rsy_none:
        ret

;--- rs_stamp - file_commit's, SI = an open whose time and date have
;--- just been written: every other open of the file takes them, so
;--- that the last close does not put back an older one (ShSU's time).
;--- All kept.
rs_stamp:
        cmp     byte ptr [rs_on],0
        je      rstm_none
        pushad
        call    rs_idsft
        mov     di,[rd_sftp]
        sub     di,SFT_LEN
rstm_lp:
        call    rs_next
        jc      rstm_out
        cmp     di,si
        je      rstm_lp
        mov     eax,dword ptr [si+SFT_TIME]     ; and SFT_DATE after it
        mov     dword ptr [di+SFT_TIME],eax
        jmp     short rstm_lp
rstm_out:
        popad
rstm_none:
        ret

;=====================================================================
; rs_io - file_io's first instruction jumps here: the lock check, the
;         transfer (fio_body, the rest of file_io), and after a write
;         the length to the file's other opens.  As file_io: SI = the
;         entry, ES:DI the buffer, ECX the bytes, [rd_iowr] which way.
;         A lock in the way is CF, AX = 21h and ECX = 0 (rs_iochk).
;         A write past it dates the file (sft_touch), one refused
;         there does not.
;=====================================================================
rs_io:
        call    rs_iochk
        jc      rsio_out
        cmp     byte ptr [rd_iowr],0
        je      rsio_body
        call    sft_touch
rsio_body:
        call    fio_body
        pushf
        cmp     byte ptr [rd_iowr],0
        je      rsio_read
        call    rs_sync
rsio_read:
        popf
rsio_out:
        ret

;---------------------------------------------------------------------
; rs_iochk - may ECX bytes at SFT_POS of the entry SI be read or written
;            ([rd_iowr])?  CF, AX = 21h and ECX = 0 if a lock somebody
;            else took is in the way: "somebody else" is any other
;            handle, or this one in another program.  Asked about first
;            through a compatibility-mode or FCB handle (rs_ask), as DOS
;            asks (DOS4SRC dos\disk2.asm, READ_LOCK_VIOLATION); after a
;            Fail it is RCE_FAILED's 83.  Every other register is kept.
;---------------------------------------------------------------------
rs_iochk:
        ; A WRITE WITH SHARING ON IS AT LOCUS 2, and one with it off at 1:
        ; MS-DOS 6.22 with and without VSHARE, measured (LOC5.TXT; the
        ; kernel's share_iochk)
        cmp     byte ptr [rs_on],0
        je      rsck_held
        jecxz   rsck_held
        cmp     byte ptr [rd_iowr],0
        je      rsck_held
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jnz     rsck_held
        mov     byte ptr [rd_callloc],2
rsck_held:
        cmp     word ptr [rs_held],0
        je      rsck_ok                 ; no lock anywhere: the usual case
        jecxz   rsck_ok
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jnz     rsck_ok
        pushad
        call    rs_me
        call    rs_idsft
        mov     eax,dword ptr [si+SFT_POS]
        mov     [rs_lo],eax
        add     eax,ecx
        jnc     rsck_end
        mov     eax,0FFFFFFFFh
rsck_end:
        mov     [rs_hi],eax
rsck_again:
        mov     di,[rs_lockp]
        mov     cx,[rs_nlk]
        jcxz    rsck_free
rsck_lp:
        mov     bx,[di+RSL_SFT]
        or      bx,bx
        jz      rsck_next
        call    rs_lsame
        jne     rsck_next
        cmp     bx,si
        jne     rsck_test
        call    rs_lmine
        je      rsck_next               ; ours, through this handle
rsck_test:
        call    rs_over
        jnc     rsck_next
        call    rs_lgone                ; its machine is gone: so is it
        jnc     rsck_viol
rsck_next:
        add     di,RSL_LEN
        loop    rsck_lp
rsck_free:
        popad
rsck_ok:
        clc
        ret
rsck_viol:
        mov     al,byte ptr [si+SFT_MODE]
        call    rs_compat               ; an FCB's mode is 2 or 0: compat
        jne     rsck_no                 ; a deny mode: no question
        call    rs_ask
        cmp     al,CRA_RETRY
        je      rsck_again
        popad
        mov     ax,ERR_LOCKVIOL
        xor     ecx,ecx
        stc
        ret
rsck_no:
        popad
        mov     ax,ERR_LOCKVIOL
        xor     ecx,ecx
        jmp     rs_refuse

;---------------------------------------------------------------------
; rs_ask - a lock in the way of a transfer through the compatibility-
;          mode or FCB entry SI: INT 24h, DI = 0Ch (general failure),
;          AH = 1Eh reading or 1Fh writing - the data area, Retry and
;          Fail on offer - and 59h saying 21h meanwhile; 83 at 0Dh/04h/
;          01h after a Fail, as MS-DOS 6.22 says it in a WfW box (VSH.TXT,
;          section 11, T4 g).  -> AL = CRA_RETRY or CRA_FAIL; the rest
;          kept.
;---------------------------------------------------------------------
rs_ask:
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    es
        mov     al,[si+SFT_DRIVE]
        mov     ah,06h OR CEA_FAIL OR CEA_RETRY ; the data area
        cmp     byte ptr [rd_iowr],0
        je      rak_read
        or      ah,CEA_WRITE
rak_read:
        mov     byte ptr [rd_xcode],CERR_GENERAL
        mov     word ptr [rcr_hdp],OFFSET rd_blkdev
        mov     word ptr [rd_csay],ERR_LOCKVIOL
        call    rcr_given
        mov     word ptr [rd_csay],0
        mov     word ptr [rd_f59],010Dh         ; class 0Dh, locus 01h
        mov     byte ptr [rd_f59+2],04h         ; action 04h
        pop     es
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        ret

;=====================================================================
; rs_lock - 5Ch (fn5C jumps here).  BX = the handle, AL = 0 lock or 1
;           unlock, CX:DX the first byte, SI:DI how many.
;
; A REDIRECTOR'S FILE is the redirector's (rlk_net), sharing or not, as
; DOS hands its 5Ch over (DOS4SRC dos\lock.asm).  A device's is "done".
; With SHARE=OFF, 1.  AL above 1 is 1 before the handle is looked at,
; and 0 bytes are 21h, lock or unlock (DOS4SRC dos\lock.asm; 6.22 SHARE,
; FCB3.TXT B1, B3).
;=====================================================================
rs_lock:
        cmp     byte ptr [bp+F_AX],1
        ja      rlk_func
        call    i21_hsft                ; -> SI (6 if the handle is not)
        call    sft_isnet
        je      rlk_net                 ; LCK
        cmp     byte ptr [rs_on],0
        je      rlk_func                ; SHARE=OFF: 1, as with no SHARE
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jnz     rlk_ok
        call    rs_me
        call    rs_idsft
        mov     ax,[bp+F_CX]
        shl     eax,16
        mov     ax,[bp+F_DX]
        mov     [rs_lo],eax
        mov     cx,[bp+F_SI]
        shl     ecx,16
        mov     cx,[bp+F_DI]
        or      ecx,ecx                 ; nothing to hold, or to let go:
        jz      rlk_viol                ; 21h
        add     eax,ecx
        jnc     rlk_end
        mov     eax,0FFFFFFFFh          ; past the end of everything
rlk_end:
        mov     [rs_hi],eax
        cmp     byte ptr [bp+F_AX],0
        jne     rlk_unlock
rlk_again:
        mov     di,[rs_lockp]
        mov     cx,[rs_nlk]
        xor     dx,dx                   ; DX = a free one, when one is seen
        or      cx,cx
        jz      rlk_full
rlk_scan:
        mov     bx,[di+RSL_SFT]
        or      bx,bx
        jnz     rlk_used
        or      dx,dx
        jnz     rlk_snext
        mov     dx,di
        jmp     short rlk_snext
rlk_used:
        call    rs_lsame                ; any lock on the file that
        jne     rlk_snext               ; overlaps, this handle's too
        call    rs_over
        jnc     rlk_snext
        call    rs_lgone                ; (a machine that is gone: its
        jc      rlk_again               ; lock goes, and the look again)
        jmp     short rlk_viol
rlk_snext:
        add     di,RSL_LEN
        loop    rlk_scan
        or      dx,dx
        jz      rlk_full
        mov     di,dx
        mov     [di+RSL_SFT],si
        mov     ax,[rs_uid]
        mov     [di+RSL_UID],ax
        mov     ax,[rd_psp]
        mov     [di+RSL_PSP],ax
        mov     eax,[rs_lo]
        mov     dword ptr [di+RSL_START],eax
        mov     eax,[rs_hi]
        mov     dword ptr [di+RSL_END],eax
        inc     word ptr [rs_held]
rlk_ok:
        jmp     i21_ok
rlk_unlock:
        mov     di,[rs_lockp]
        mov     cx,[rs_nlk]
        or      cx,cx
        jz      rlk_viol
rlk_ulp:
        cmp     [di+RSL_SFT],si
        jne     rlk_unext
        call    rs_lmine
        jne     rlk_unext
        mov     eax,[rs_lo]
        cmp     eax,dword ptr [di+RSL_START]
        jne     rlk_unext
        mov     eax,[rs_hi]
        cmp     eax,dword ptr [di+RSL_END]
        jne     rlk_unext
        mov     word ptr [di+RSL_SFT],0
        dec     word ptr [rs_held]
        jmp     short rlk_ok
rlk_unext:
        add     di,RSL_LEN
        loop    rlk_ulp
rlk_viol:
        mov     ax,ERR_LOCKVIOL
        call    rs_refuse
        jmp     i21_fail
rlk_full:
        mov     ax,ERR_SHAREBUF
        jmp     i21_fail
rlk_func:
        jmp     i21_unsup

;---------------------------------------------------------------------
; rlk_net - rs_lock's for the redirector's file SI (LCK, 2026-12-21;
; AFTER-REVIEW 9 R13).  It was "done", and nothing was locked: DOS's
; hand-off (DOS4SRC dos\lock.asm, $LockOper) - INT 2Fh 110Ah, ES:DI the
; entry, BX the caller's AX, CX = 1 range, DS:DX -> Lock_Buffer, the
; first byte and the length.  Lock_Buffer is the SDA's second name here,
; which no 5Ch uses.  A redirector that answers 1 - RMCD's, or an
; SMBFS.SYS from before REDIR_LOCK - leaves the call "done", as before.
; 0 bytes are the redirector's too, as DOS hands them over (LK53,
; 2026-12-21; AFTER-REVIEW 53 Q2, Q3): Windows for Workgroups' VREDIR
; refuses each one 21h and asks no server, and SMBFS answers the same;
; MSCDEX has every 5Ch done, and RMCD's 1 leaves it so (measured,
; LK53.TXT).  They were "done" here, with nothing asked, until now.
;---------------------------------------------------------------------
rlk_net:
        push    es
        mov     es,word ptr [rd_lowseg]
        mov     di,RL_SDA + SD_FN2
        mov     ax,[bp+F_DX]
        mov     es:[di],ax              ; the first byte
        mov     ax,[bp+F_CX]
        mov     es:[di+2],ax
        mov     ax,[bp+F_DI]
        mov     es:[di+4],ax            ; the length
        mov     ax,[bp+F_SI]
        mov     es:[di+6],ax
        pop     es
        mov     bx,[bp+F_AX]
        mov     cx,1
        mov     dx,RL_SDA + SD_FN2
        mov     ax,110Ah
        call    net_sft                 ; RMNET.INC
        jnc     rlk_ok
        cmp     ax,ERR_FUNC
        je      rlk_ok                  ; not served: "done"
        jmp     i21_fail

;--- rs_close - sft_release's, SI = an entry nothing points at any more:
;--- its locks go.  rs_unlock - the same for an entry being forgotten.
;--- All kept.
rs_close:
        cmp     byte ptr [rs_on],0
        je      rcz_none
rs_unlock:
        push    cx
        push    di
        mov     di,[rs_lockp]
        mov     cx,[rs_nlk]
        jcxz    rcz_out
rcz_lp:
        cmp     [di+RSL_SFT],si
        jne     rcz_next
        mov     word ptr [di+RSL_SFT],0
        dec     word ptr [rs_held]
rcz_next:
        add     di,RSL_LEN
        loop    rcz_lp
rcz_out:
        pop     di
        pop     cx
rcz_none:
        ret

;--- rs_lsame - BX = a lock's entry: ZF if it is open on the file rs_id
;--- names.  All kept.
rs_lsame:
        push    eax
        mov     al,[bx+SFT_DRIVE]
        cmp     al,[rs_drv]
        jne     rlsm_out
        mov     ax,[bx+SFT_DIROFF]
        cmp     ax,[rs_off]
        jne     rlsm_out
        mov     eax,dword ptr [bx+SFT_DIRLBA]
        cmp     eax,[rs_lba]
rlsm_out:
        pop     eax                     ; POP keeps the flags
        ret

;--- rs_lmine - DI = a lock: ZF if this program in this machine took
;--- it.  All kept.
rs_lmine:
        push    ax
        mov     ax,[rs_uid]
        cmp     ax,[di+RSL_UID]
        jne     rlm_out
        mov     ax,[rd_psp]
        cmp     ax,[di+RSL_PSP]
rlm_out:
        pop     ax
        ret

;--- rs_lgone - DI = a lock in the way: CF if the machine that took it is
;--- gone, and the lock with it now.  All kept.
rs_lgone:
        push    ax
        mov     ax,[di+RSL_UID]
        call    rs_dead
        jnc     rlg_out
        mov     word ptr [di+RSL_SFT],0
        dec     word ptr [rs_held]
        stc
rlg_out:
        pop     ax
        ret

;--- rs_over - DI = a lock: CF if it meets [rs_lo, rs_hi).  All kept.
rs_over:
        push    eax
        mov     eax,[rs_lo]
        cmp     eax,dword ptr [di+RSL_END]
        jae     rov_no                  ; this begins after it ends
        mov     eax,[rs_hi]
        cmp     eax,dword ptr [di+RSL_START]
        jbe     rov_no                  ; this ends before it begins
        pop     eax
        stc
        ret
rov_no:
        pop     eax
        clc
        ret

;=====================================================================
; rs_del - fn41's, after the read-only test, and rs_ren - fn56's, once
; the old name is found: may the file dir_find found be deleted or
; renamed?  Returns if so.  Otherwise the call ends here: its opens were
; all the caller's, in compatibility mode, and are closed now - and the
; call starts again, since a close writes the directory - or another
; open stands in the way, and the call is refused as WfW on 6.22 refuses
; it, with no INT 24h: 41h 5 with 59h 5, 56h 5 with 59h 20h (VSH.TXT,
; sections 3 and 11).  For a handler's first level only: nothing may be
; on the stack over the handler's own return (i21_hsft's rule).
;
; rs_f13 - fn13's, BX = a matching entry in the directory window: one
; that another has open is passed over, as a read-only one is (13h is
; FFh and 59h 5 if nothing went); its own opens closed, the sector is
; looked at again.
;=====================================================================
rs_del:
        cmp     byte ptr [rs_on],0
        je      rsd_ok
        call    rs_iddir
        call    rs_busy
        or      al,al
        jz      rsd_ok
        pop     bx                      ; not back into fn41
        dec     al
        jnz     rsd_deny
        jmp     fn41
rsd_deny:
        mov     ax,ERR_ACCESS
        call    rs_refuse
        jmp     i21_fail
rsd_ok:
        ret

rs_ren:
        cmp     byte ptr [rs_on],0
        je      rsr_ok
        call    rs_iddir
        call    rs_busy
        or      al,al
        jz      rsr_ok
        pop     bx                      ; not back into fn56
        dec     al
        jnz     rsr_deny
        jmp     fn56
rsr_deny:
        mov     ax,ERR_SHARING
        call    rs_refuse
        jmp     i21_fail
rsr_ok:
        ret

rs_f13:
        cmp     byte ptr [rs_on],0
        je      rsf_ok
        push    eax
        mov     al,[rp_drv]
        mov     [rs_drv],al
        mov     eax,dword ptr [rd_dfsec]
        mov     [rs_lba],eax
        mov     [rs_off],bx
        call    rs_busy
        or      al,al
        pop     eax                     ; (POP keeps the flags)
        jz      rsf_ok
        pop     cx                      ; not back into fn13
        cmp     byte ptr [rs_who],1
        jne     rsf_pass
        jmp     f13_sector
rsf_pass:
        push    ax
        mov     ax,ERR_ACCESS           ; 59h's, if nothing goes
        call    rs_refuse
        pop     ax
        jmp     f13_next
rsf_ok:
        ret

;---------------------------------------------------------------------
; rs_busy - who has the file rs_id names open?  -> AL (and rs_who) =
;           0 nobody; 1 the caller alone, every open in compatibility
;           mode and every reference to it in the caller's own handle
;           table or FCBs - and those opens are closed now (ShCloseFile,
;           DOS4SRC cmd\share\gshare2.asm); 2 another.  An open whose
;           machine is gone is forgotten on the way.  All else kept.
;---------------------------------------------------------------------
rs_busy:
        pushad
        call    rs_me
        mov     byte ptr [rs_who],0
        mov     di,[rd_sftp]
        sub     di,SFT_LEN
rsb_lp:
        call    rs_next
        jc      rsb_done
        call    rs_mine
        jne     rsb_other
        mov     byte ptr [rs_who],1
        jmp     short rsb_lp
rsb_other:
        call    rs_gone
        jc      rsb_lp
        mov     byte ptr [rs_who],2
rsb_done:
        cmp     byte ptr [rs_who],1
        jne     rsb_out
        mov     di,[rd_sftp]            ; all the caller's: closed, every
        sub     di,SFT_LEN              ; one, as 3Eh and 10h close them
rsb_shut:
        call    rs_next
        jc      rsb_out
        mov     cx,1
        call    rs_refs
        jmp     short rsb_shut
rsb_out:
        popad
        mov     al,[rs_who]
        ret

;--- rs_mine - DI = an open of the file: ZF if the caller may close it -
;--- its machine's and program's, in compatibility mode, and nothing
;--- but the caller's handle table and FCBs pointing at it.  AX, BX lost.
rs_mine:
        push    si
        mov     si,di
        call    rs_ownof
        pop     si
        mov     ax,[bx+RSO_UID]
        cmp     ax,[rs_uid]
        jne     rmi_out
        mov     ax,[bx+RSO_PSP]
        cmp     ax,[rd_psp]
        jne     rmi_out
        mov     al,byte ptr [di+SFT_MODE]
        call    rs_compat
        jne     rmi_out
        push    cx
        xor     cx,cx                   ; count them
        call    rs_refs
        cmp     cx,[di+SFT_REF]
        pop     cx
rmi_out:
        ret

;---------------------------------------------------------------------
; rs_refs - DI = an entry of the file table: every entry of the
;           caller's handle table (rd_psp's), and every FCB of the
;           caller's, that points at it.  CX = 0: counted, CX = their
;           number on the way out.  CX = 1: closed as 3Eh and 10h close
;           them - the handle by sft_release and FFh, the FCB by
;           fb_close - and CX is lost.  All else kept.
;---------------------------------------------------------------------
rs_refs:
        push    eax
        push    bx
        push    dx
        push    si
        push    di
        push    es
        mov     [rs_doclose],cl
        mov     si,di
        call    sft_sfnof               ; -> AL, its number in the chain
        mov     dl,al                   ; DL = its index
        xor     si,si                   ; SI = how many
        mov     es,[rd_psp]
        call    jft_ptr                 ; -> ES:DI, CX
        xor     bx,bx
rrf_lp:
        cmp     bx,cx
        jae     rrf_fcb
        cmp     es:[di+bx],dl
        jne     rrf_next
        inc     si
        cmp     byte ptr [rs_doclose],0
        je      rrf_next
        pusha
        push    es
        call    sft_release             ; BX = the handle, as 3Eh closes it
        pop     es
        popa
        mov     byte ptr es:[di+bx],0FFh
rrf_next:
        inc     bx
        jmp     short rrf_lp
rrf_fcb:
        xor     bx,bx
rrf_flp:
        cmp     word ptr [fb_stamp + bx],0
        je      rrf_fnext
        cmp     byte ptr [fb_sft + bx],dl
        jne     rrf_fnext
        mov     ax,[fb_own + bx]
        cmp     ax,[rd_psp]
        jne     rrf_fnext
        inc     si
        cmp     byte ptr [rs_doclose],0
        je      rrf_fnext
        call    fb_close                ; BX = the slot; keeps the rest
rrf_fnext:
        add     bx,2
        cmp     bx,FB_MAX * 2
        jb      rrf_flp
        mov     cx,si
        pop     es
        pop     di
        pop     si
        pop     dx
        pop     bx
        pop     eax
        ret

;--- rs_gone - DI = an open in the way: CF if its machine is gone, and
;--- the open is forgotten now - it refuses nothing, and its locks go.
;--- AX, BX lost.
rs_gone:
        push    si
        mov     si,di
        call    rs_ownof
        mov     ax,[bx+RSO_UID]
        call    rs_dead
        jnc     rsg_out
        mov     word ptr [bx+RSO_UID],RSO_GONE
        call    rs_unlock
        stc
rsg_out:
        pop     si
        ret

;---------------------------------------------------------------------
; rs_dead - AX = a machine's User_ID: CF if that virtual machine was
;           terminated or crashed, which PMDOS.386 says (PDAPI_GONE).
;           0, the caller's own, and any answer but "gone" - no
;           PMDOS.386, an older one, standard mode, no Windows - are a
;           machine that runs.  All kept.
;---------------------------------------------------------------------
rs_dead:
        or      ax,ax
        jz      rsdd_live
        cmp     ax,[rs_uid]
        je      rsdd_live
        pushad
        push    es
        push    ax
        mov     byte ptr [n2_apitried],0        ; asked again: the first
        call    n2_getapi                       ; try may have come before
        pop     bx                              ; Windows had its devices
        jc      rsdd_livep
        mov     ax,RS_PDGONE
        call    dword ptr [n2_apient]   ; BX = the User_ID -> AX = 1: gone
        jc      rsdd_livep
        cmp     ax,1
        jne     rsdd_livep
        pop     es
        popad
        stc
        ret
rsdd_livep:
        pop     es
        popad
rsdd_live:
        clc
        ret

;=====================================================================
; 59h's locus, which MS-DOS keeps in the SDA's SD_LOCUS and DOSMGR swaps
; with each machine: a failure writes its code's there (DOS4SRC dos\
; ms_code.asm, CAL_LK; rd_errloc), and each later call but 0-0Ch and 59h
; the one it leaves (rd_callloc), which starts at 1 (DOS4SRC dos\
; disp.asm).  MS-DOS 6.22 measured (LOC5.TXT 2.11): 2 after a 3Dh of a
; file not there, 1 if a 30h came between, 4 if a write to NUL did; and
; IFSMGR writes it for the calls it answers itself.  A refusal of this
; DOS's own sharing is at the block device, 2, where 20h's row says 3, a
; redirector's.  THIS DOS'S REDIRECTOR'S REFUSAL (n2_fail, a share of
; the kernel's) OF AN FCB'S FIND, DELETE, CREATE OR RENAME (11h-13h,
; 16h, 17h) IS AT 3, the network's, as Microsoft's redirector answers
; them on a share under MS-DOS 6.22 and the kernel does (FCB.TXT R1;
; err_onnet 2).  Another redirector's - IFSMGR's for a disk with 32-bit
; file access - is the row's, as DOS's CAL_LK writes it after the
; redirector (6.22: 2).  Until 2026-12-20 only a code at the call's
; locus (LOC_CALL, 5, and file_commit's 2) moved with the calls after
; it: every other failure cleared the byte, fn59 read the code's row,
; and the rows of 2, 3, 15, 16, 18 and 80 said 1.
;=====================================================================

;--- rs_end - rd_netout's first line, at every call's end; BP = the
;--- frame.  All kept.
rs_end:
        push    ax
        push    si
        push    es
        les     si,dword ptr [bp+F_OWNOFF]
        mov     al,es:[si+F_AX+1]       ; the function, as it was asked
        cmp     al,I21_MAX              ; NO SUCH FUNCTION (i21_bad): 59h
        jb      rse_known               ; and the locus as they were, with
        cmp     al,0F1h                 ; the caller's carry or not, as
        jne     rse_out                 ; MS-DOS 6.22 (LOC6.TXT A4; 32-bit
rse_known:                              ; file access had them 1 here)
        test    byte ptr [bp+F_FL],FL_CF
        jnz     rse_failed
        cmp     byte ptr [bp+F_AX],0FFh
        jne     rse_worked
        call    i21_isfcb               ; an FCB call that failed: a 13h
        je      rse_failed              ; that passed one file over and
rse_worked:                             ; deleted another did not
        cmp     al,0Ch                  ; a call that leaves the locus
        jbe     rse_out                 ; as it was (rd_locbegin)
        cmp     al,59h
        je      rse_out
        mov     byte ptr [rd_callerr],0
        jmp     short rse_call
rse_failed:
        cmp     byte ptr [rd_netcf],RNC_SHARE
        jne     rse_fother
        mov     ax,[rs_code]            ; this DOS's own sharing: its
        mov     [rd_lasterr],ax         ; code, at 2
        mov     byte ptr [rd_callerr],0
        mov     al,2
        jmp     short rse_put
rse_fother:
        ; A CODE NOTED AT THE CALL'S LOCUS - the 2 of a close whose entry
        ; was gone (file_commit) - is at the locus the call leaves, as a
        ; LOC_CALL code is.  46h's close of CX and the sweep at a
        ; program's end note it in a call that works (rse_worked).
        cmp     byte ptr [rd_callerr],2
        mov     byte ptr [rd_callerr],0 ; (MOV keeps the flags)
        je      rse_call
        push    bx
        push    cx
        push    ax                      ; AL = the function
        mov     ax,[rd_lasterr]
        call    rd_errloc               ; -> CH (RMDEV3.INC)
        pop     bx                      ; BL = the function
        cmp     ax,ERR_FAIL24
        je      rse_fput                ; the failed question's own
        cmp     byte ptr [rd_n2no],0
        je      rse_fput                ; not this DOS's redirector (n2_fail)
        cmp     ax,ERR_LOCKVIOL         ; LCK: a server's lock, in any call,
        je      rse_fnet                ; is at 3 (LCK.TXT, w2)
        sub     bl,11h
        cmp     bl,17h - 11h
        ja      rse_fput                ; not 11h-17h
        cmp     bl,13h - 11h
        jbe     rse_fnet                ; 11h-13h
        cmp     bl,16h - 11h
        jb      rse_fput                ; 14h, 15h
rse_fnet:
        mov     ch,3
rse_fput:
        mov     al,ch
        pop     cx
        pop     bx
        jmp     short rse_put
rse_call:
        mov     al,[rd_callloc]
rse_put:
        mov     es,[rd_lowseg]
        mov     es:[RL_SDA + SD_LOCUS],al
rse_out:
        pop     es
        pop     si
        pop     ax
        ret

;--- rs_unmark - the locus is no longer this DOS's: rcr_note's, as a
;--- critical error is noted.  All kept.
rs_unmark:
        push    es
        mov     es,[rd_lowseg]
        mov     byte ptr es:[RL_SDA + SD_LOCUS],0
        pop     es
        ret

;--- rs_abandon - crit_abandon's: a call an INT 24h handler left will
;--- never end, so what it set for its own length goes back - 6Ch's mode
;--- and rs_ask's code - and then the FCB calls' loans (fb_abandon).
;--- Every register kept.
rs_abandon:
        mov     word ptr [rd_crmode],2
        mov     word ptr [rd_csay],0
        jmp     fb_abandon

;--- rs_loc - fn59's: CH = the SDA's locus where there is one - the
;--- failure's, or the call's since (rs_end), or IFSMGR's for a call it
;--- answered itself; none while a critical error is being asked
;--- (rs_unmark).  All else kept.
rs_loc:
        push    es
        mov     es,[rd_lowseg]
        cmp     byte ptr es:[RL_SDA + SD_LOCUS],0
        je      rlc_out
        mov     ch,es:[RL_SDA + SD_LOCUS]
rlc_out:
        pop     es
        ret

;=====================================================================
; The small things every routine above starts from
;=====================================================================

;--- rs_me - the caller's machine into rs_uid: DOSMGR's word for it,
;--- the swappable area's USER_ID.  All kept.
rs_me:
        push    dx
        call    sb_me
        mov     [rs_uid],dx
        pop     dx
        ret

;--- rs_iddir - the file dir_find found is the one asked about;
;--- rs_idsft - SI's file is.  All kept.
rs_iddir:
        push    eax
        mov     al,[rp_drv]
        mov     [rs_drv],al
        mov     eax,dword ptr [rd_delba]
        mov     [rs_lba],eax
        mov     ax,[rd_deoff]
        mov     [rs_off],ax
        pop     eax
        ret
rs_idsft:
        push    eax
        mov     al,[si+SFT_DRIVE]
        mov     [rs_drv],al
        mov     eax,dword ptr [si+SFT_DIRLBA]
        mov     [rs_lba],eax
        mov     ax,[si+SFT_DIROFF]
        mov     [rs_off],ax
        pop     eax
        ret

;--- rs_ownof - SI = an entry of the file table -> BX = its owner.
rs_ownof:
        push    ax
        push    dx
        mov     ax,si
        sub     ax,[rd_sftp]
        xor     dx,dx
        mov     bx,SFT_LEN
        div     bx
        shl     ax,2                    ; RSO_LEN
        add     ax,[rs_ownp]
        mov     bx,ax
        pop     dx
        pop     ax
        ret

;---------------------------------------------------------------------
; rs_next - DI = an entry of the file table, or rd_sftp - SFT_LEN to
;           begin -> DI = the next one after it that is a file of this
;           DOS's, open on the file rs_id names, whose machine is not
;           known to be gone.  CF when there is none.  AX, BX, EDX lost.
;           The first block's entries and then the pool's (sft_borrow),
;           every machine's: the second block's header ends them.
;---------------------------------------------------------------------
rs_next:
        mov     ax,[rd_sftep]           ; the end of the table
rsn_lp:
        add     di,SFT_LEN
        cmp     di,ax
        jae     rsn_none
        cmp     word ptr [di+SFT_REF],0
        je      rsn_lp
        test    byte ptr [di+SFT_FLAGS],SFF_DEVICE
        jnz     rsn_lp
        mov     dx,word ptr [di+SFT_DEVINFO]
        and     dx,8080h
        cmp     dx,8000h                ; a redirector's (sft_isnet)
        je      rsn_lp
        mov     dl,[rs_drv]
        cmp     dl,[di+SFT_DRIVE]
        jne     rsn_lp
        mov     dx,[rs_off]
        cmp     dx,[di+SFT_DIROFF]
        jne     rsn_lp
        mov     edx,[rs_lba]
        cmp     edx,dword ptr [di+SFT_DIRLBA]
        jne     rsn_lp
        push    si
        mov     si,di
        call    rs_ownof
        pop     si
        cmp     word ptr [bx+RSO_UID],RSO_GONE
        je      rsn_lp
        clc
        ret
rsn_none:
        stc
        ret

;--- rs_refuse - AX = 20h, 21h or 5, a refusal of this DOS's own
;--- sharing: CF.  The call answers in its own words - an open's 20h is
;--- 5 - and 59h says AX at the block device (rd_netout, rs_end).
rs_refuse:
        mov     [rs_code],ax
        mov     byte ptr [rd_netcf],RNC_SHARE
        stc
        ret

;=====================================================================
; THE POOL: DOSMGR'S ENTRIES, HANDED OUT (2026-12-20, AFTER-REVIEW 21)
;
; In 386 enhanced mode DOSMGR links a block of its own after the second
; one, PerVMFiles= entries (ten), and gives each virtual machine its own
; copy of it: the same address, each machine's own contents.  MS-DOS
; 6.22 numbers the entries across every block of the chain (DOS4SRC
; dos\util.asm, SFFromSFN) and hands out the first free one (SFNFree),
; so a box has the blocks in front of DOSMGR's, which every machine
; shares, and ten of its own after them.  Measured on 6.22 under WfW
; 3.11 (SFT21.TXT): a box that opens files until refused leaves the
; next box its ten, and the next box starts.  RMDOS handed out its own
; first block only, and the next box did not start ("Insufficient file
; handles").
;
; THE ENTRIES STAY HERE.  RMDOS reaches an entry through a near pointer
; in more than 250 places.  So when its first block is full,
; sft_alloc takes an entry of the pool (rd_backp, between the first
; block and the second, where no walker of the chain looks) and gives
; the program the number of a free entry in DOSMGR's block.  A tag
; says which machine's number the pool entry is (the SDA's USER_ID,
; as RMSHARE's owners), and sft_ofsfn finds the pool entry again from
; that machine's number.  DOSMGR's entry itself is marked taken at once,
; and at the end of every call (i21_out, and RMMEM.INC's two ways out
; that skip it: a child's start, a program's end) sft_pub writes each of
; the caller's pool entries over the entry in DOSMGR's block it stands
; for, where a walker of the chain reads the file as it is - and lets go
; of the pool entries whose count is 0.  The pool is every machine's,
; so RMSHARE sees each box's opens of a file, as VSHARE sees them on
; 6.22 (B refused, SFT21.TXT).
;
; THE POOL HAS SFT_BACK ENTRIES, for every machine together; 6.22 has
; no such bound.  It has fewer, SFT_BACKMIN at least, when SHARE= asks
; for more locks than fit beside SFT_BACK (sft_poolsz): Charlie's
; choice, 2026-12-20 - the locks SHARE= asks for come before the pool's
; entries past SFT_BACKMIN.  A full pool is "too many open files", as a
; full table is.  A pool entry of a machine that crashed or was terminated
; (rs_dead) is taken back when the pool is full; one a box kept when
; it ended in the ordinary way (a resident program's file) stays taken
; until Windows ends, as that file's entry in the first block does.
; FCBs keep to the first block (fb_open).
;=====================================================================

;---------------------------------------------------------------------
; sft_poolsz - rd_layout's, in 386 enhanced mode: AX = the first block's
;              entries -> CX = the pool's.  SFT_BACK when SHARE='s locks
;              fit beside them in the room after the image; when they do
;              not, as many as leave the locks their room, SFT_BACKMIN at
;              least - and the locks get what is left then, as rs_layout
;              gives it.  Each pool entry takes SB_EACH: itself, its tag
;              and its owner.  SHARE='s default 20 locks always fit
;              beside SFT_BACK (the build's check at rd_imgend).  All
;              else kept.
;---------------------------------------------------------------------
SB_EACH         EQU     SFT_LEN + SBT_LEN + RSO_LEN
sft_poolsz:
        push    eax
        push    edx
        movzx   edx,ax
        imul    edx,edx,SFT_LEN + RSO_LEN       ; the first block, its owners
        mov     ax,OFFSET rd_imgend + 15
        and     ax,0FFF0h               ; where rd_layout starts
        movzx   eax,ax
        add     edx,eax
        add     edx,12 + SFT_LEN        ; two headers, the second's entry
        movzx   eax,word ptr [rd_rows + RMX_SHARE]
        imul    eax,eax,RSL_LEN         ; SHARE='s locks (0: SHARE=OFF)
        add     edx,eax
        mov     eax,RD_TAILEND
        sub     eax,edx                 ; EAX = what is left for the pool
        mov     cx,SFT_BACK
        cmp     eax,SFT_BACK * SB_EACH
        jge     sps_out                 ; all of it
        mov     cx,SFT_BACKMIN
        cmp     eax,SFT_BACKMIN * SB_EACH
        jl      sps_out                 ; the least, and fewer locks
        xor     dx,dx                   ; (EAX is below SFT_BACK * SB_EACH)
        mov     cx,SB_EACH
        div     cx
        mov     cx,ax                   ; as many as fit
sps_out:
        pop     edx
        pop     eax
        ret

;--- sb_me - DX = the caller's machine: the swappable area's USER_ID,
;--- which DOSMGR gives each one.  All else kept.
sb_me:
        push    es
        mov     es,[rd_lowseg]
        mov     dx,es:[RL_SDA + SD_USERID]
        pop     es
        ret

;--- sft_ofsfn - AL = an entry's number, as a handle table holds it ->
;--- SI = the entry: the first block's, or the caller's machine's pool
;--- entry for that number.  CF if it is neither.  All else kept.
sft_ofsfn:
        cmp     al,byte ptr [rd_nsft]
        jae     sof_far
        movzx   si,al
        imul    si,si,SFT_LEN           ; not MUL: see sft_get
        add     si,[rd_sftp]
        clc
        ret
sof_far:
        push    bx
        push    cx
        push    dx
        call    sb_me
        mov     bx,[rd_btagp]
        mov     si,[rd_backp]
        mov     cx,[rd_nback]
        jcxz    sof_none
sof_lp:
        cmp     [bx+SBT_SFN],al
        jne     sof_next
        cmp     [bx+SBT_UID],dx
        je      sof_out                 ; (CF clear)
sof_next:
        add     bx,SBT_LEN
        add     si,SFT_LEN
        loop    sof_lp
sof_none:
        stc
sof_out:
        pop     dx
        pop     cx
        pop     bx
        ret

;--- sft_sfnof - SI = an entry of the first block or the pool -> AX =
;--- its number, as the handle table of the pool entry's machine holds
;--- it.  All else kept.
sft_sfnof:
        push    bx
        push    dx
        mov     ax,si
        sub     ax,[rd_sftp]
        xor     dx,dx
        mov     bx,SFT_LEN
        div     bx                      ; AX = which entry, counted from 0
        sub     ax,[rd_nsft]
        jae     ssn_pool
        add     ax,[rd_nsft]            ; the first block's: that number
        jmp     short ssn_out
ssn_pool:
        shl     ax,2                    ; SBT_LEN each
        mov     bx,ax
        add     bx,[rd_btagp]
        movzx   ax,byte ptr [bx+SBT_SFN]
ssn_out:
        pop     dx
        pop     bx
        ret

;--- sft_farptr - AL = a number past the first block -> ES:DI = that
;--- entry in the chain, from the second block on, as SFFromSFN finds
;--- one.  CF if the chain is shorter (or longer than sixteen blocks).
;--- All else kept.
sft_farptr:
        push    ax
        push    cx
        movzx   ax,al
        sub     ax,[rd_nsft]
        push    cs
        pop     es
        mov     di,[rd_sftep]
        mov     cx,16
sfp_lp:
        cmp     ax,es:[di+4]
        jb      sfp_here
        sub     ax,es:[di+4]
        les     di,es:[di]
        cmp     di,0FFFFh
        je      sfp_none
        loop    sfp_lp
sfp_none:
        stc
        jmp     short sfp_out
sfp_here:
        imul    ax,ax,SFT_LEN
        add     di,ax
        add     di,6                    ; past the block's header
        clc
sfp_out:
        pop     cx
        pop     ax
        ret

;---------------------------------------------------------------------
; sft_borrow - sft_alloc's, its first block full: a pool entry for the
;              first free entry after the second block -> SI, AL = that
;              entry's number.  CF if there is none, or no pool entry
;              free.  The entry in the chain is marked taken; the pool
;              entry is sa_got's to clear.  All else kept.
;---------------------------------------------------------------------
sft_borrow:
        push    bx
        push    cx
        push    dx
        push    di
        push    es
        cmp     word ptr [rd_nback],0
        je      sbk_none
        call    sft_pub                 ; the caller's closed ones are free
        mov     bx,[rd_btagp]
        mov     si,[rd_backp]
        mov     cx,[rd_nback]
sbk_slot:
        cmp     byte ptr [bx+SBT_SFN],0
        je      sbk_free
        add     bx,SBT_LEN
        add     si,SFT_LEN
        loop    sbk_slot
        push    ax                      ; (AH, as sft_alloc keeps it)
        call    sbk_dead                ; none: a gone machine's, maybe
        pop     ax
        jc      sbk_none
sbk_free:
        call    sb_me                   ; DX = the caller's machine
        mov     al,byte ptr [rd_nsft]
        inc     al                      ; past the second block's one entry
sbk_far:
        call    sft_farptr              ; -> ES:DI
        jc      sbk_none
        cmp     word ptr es:[di+SFT_REF],0
        jne     sbk_next
        push    si
        call    sft_ofsfn               ; one of the caller's already?
        pop     si
        jnc     sbk_next
        mov     word ptr es:[di+SFT_REF],1      ; taken, to every walker
        mov     [bx+SBT_UID],dx
        mov     [bx+SBT_SFN],al
        inc     word ptr [rd_nbused]
        clc
        jmp     short sbk_out
sbk_next:
        inc     al
        cmp     al,0FFh                 ; (FFh is a closed handle)
        jb      sbk_far
sbk_none:
        stc
sbk_out:
        pop     es
        pop     di
        pop     dx
        pop     cx
        pop     bx
        ret

;--- sbk_dead - every pool entry is taken: the first whose machine is
;--- gone (rs_dead) is let go, and its locks with it, since they name
;--- the entry and not the file - and -> BX = its tag, SI = the entry.
;--- CF if there is none.  AX, CX lost.
sbk_dead:
        call    rs_me                   ; (rs_dead: the caller's is not gone)
        mov     bx,[rd_btagp]
        mov     si,[rd_backp]
        mov     cx,[rd_nback]
sbd_lp:
        mov     ax,[bx+SBT_UID]
        call    rs_dead
        jc      sbd_got
        add     bx,SBT_LEN
        add     si,SFT_LEN
        loop    sbd_lp
        stc
        ret
sbd_got:
        call    rs_unlock
        mov     byte ptr [bx+SBT_SFN],0
        dec     word ptr [rd_nbused]
        clc
        ret

;---------------------------------------------------------------------
; sft_pub - the end of a call: each of the caller's pool entries over
;           the entry in the chain it stands for, and the ones whose
;           count is 0 let go.  Every register kept, but not the flags
;           when no pool entry is taken.
;---------------------------------------------------------------------
sft_pub:
        cmp     word ptr [rd_nbused],0
        jne     spb_go
        ret
spb_go:
        pushf
        pusha
        push    es
        call    sb_me                   ; DX = the caller's machine
        mov     bx,[rd_btagp]
        mov     si,[rd_backp]
        mov     cx,[rd_nback]
spb_lp:
        mov     al,[bx+SBT_SFN]
        or      al,al
        jz      spb_next
        cmp     [bx+SBT_UID],dx
        jne     spb_next
        call    sft_farptr              ; -> ES:DI
        jc      spb_lost
        push    cx
        push    si
        mov     cx,SFT_LEN
        cld
        rep     movsb
        pop     si
        pop     cx
        cmp     word ptr [si+SFT_REF],0
        jne     spb_next
        jmp     short spb_drop
spb_lost:
        ; THE CHAIN NO LONGER HAS THE ENTRY - its block was taken out.
        ; Nothing can reach the file through its number any more, so it
        ; is closed here, as far as this DOS goes: no locks, no count.
        call    rs_unlock
        mov     word ptr [si+SFT_REF],0
spb_drop:
        mov     byte ptr [bx+SBT_SFN],0
        dec     word ptr [rd_nbused]
spb_next:
        add     bx,SBT_LEN
        add     si,SFT_LEN
        loop    spb_lp
        pop     es
        popa
        popf
        ret

;---------------------------------------------------------------------
; rs_share - i2F's 1000h (RMINFO.INC), is SHARE loaded: yes, AL = FFh,
;            but while Windows in 386 enhanced mode starts (rd_winit,
;            from its 1605h to its 1608h): no, AL = 0.  DOSMGR asks
;            then, and links its PerVMFiles= block only for a DOS with
;            no SHARE, whose machines may have files of their own;
;            MS-DOS 6.22 with SHARE.EXE has none, and RMDOS without
;            VSHARE had none (measured, SFT21.TXT).  With VSHARE the
;            block is there whatever this said, on 6.22 and here.
;            RMDOS's sharing sees the pool, every machine's, as VSHARE
;            sees the boxes' own entries.
;---------------------------------------------------------------------
rs_share:
        mov     al,0FFh
        cmp     byte ptr cs:[rd_winit],0
        je      rssh_out
        xor     al,al
rssh_out:
        iret

;--- rs_winup - i2F's 1608h: Windows has started.  IRET.
rs_winup:
        mov     byte ptr cs:[rd_winit],0
        iret

;=====================================================================
; Data
;=====================================================================
rs_cuca     LABEL   WORD                ; SHARE's table, as VSHARE reads it
        INCLUDE CUCA.INC
rs_ownp     dw  0                       ; the owner table (rs_layout)
rs_lockp    dw  0                       ; the lock table
rs_nlk      dw  0                       ; ...how many it holds
rs_held     dw  0                       ; ...how many are held now
rs_uid      dw  0                       ; the caller's machine (rs_me)
rs_lba      dd  0                       ; the file asked about: its entry's
rs_off      dw  0                       ; sector and offset,
rs_drv      db  0                       ; and its drive
rs_on       db  0                       ; SHARE= is on
rs_cutf     db  0                       ; rs_sync: a truncation
rs_who      db  0                       ; rs_busy's answer
rs_doclose  db  0                       ; rs_refs: close them too
rs_ni       dw  0                       ; rs_open's new row and flag
rs_code     dw  0                       ; 59h's code for a refusal here
rs_lo       dd  0                       ; the range a lock or a transfer
rs_hi       dd  0                       ; asks about: [rs_lo, rs_hi)
rd_backp    dw  0                       ; the pool's entries (rd_layout)
rd_nback    dw  0                       ; ...how many (sft_poolsz), or none
rd_btagp    dw  0                       ; ...their tags, SBT_LEN each
rd_nbused   dw  0                       ; ...how many tags are taken
rd_winit    db  0                       ; 386 enhanced mode is starting:
                                        ; 1000h says no SHARE (rs_share)
rd_csay     dw  0                       ; rcr_note: 59h's code meanwhile
rd_crmode   dw  2                       ; the mode sub_create opens with:
                                        ; 6Ch's BL while it runs
