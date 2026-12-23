;=====================================================================
; SHARE.INC - file sharing and record locking, in the kernel
;
; SHARE.EXE was the part of DOS that made the sharing bits of an open
; mean something and made 5Ch lock anything.  Without it a second
; open in deny-write mode succeeded, a locked record was a record
; anyone could write, and INT 2Fh AX=1000h said so - which is why
; Windows, Word, dBASE and every installer that wants to be sure of
; its files asked, and some refused to run without it.  It was a
; program because DOS was a program's worth of memory away from
; having it inside; here it is the forty lines it should have been,
; and CONFIG.SYS says how many locks:
;
;       SHARE=locks[,space]     SHARE.EXE's /L: and /F: - the second
;                               is accepted for the line's sake and
;                               means nothing here, because no names
;                               are stored: a file is known by where
;                               its directory entry is
;       SHARE=ON                on, with SHARE_DFLTLK locks (the default)
;       SHARE=OFF               as DOS without SHARE: every open
;                               succeeds, 5Ch on a file or device of
;                               this machine's is 1, "invalid
;                               function" (share_lock), and 2Fh/1000h
;                               says nobody is home
;
;---------------------------------------------------------------------
; THE RULES ARE SHARE.EXE'S, out of DOS4SRC\cmd\share\gshare.asm,
; and they are three:
;
;   OPEN.  A new open is judged against every existing open of the
;   SAME FILE - the same volume, directory and entry, which is what
;   SFT_DRIVE, SFT_DIRSTART and SFT_DIRENT say - by the table CUCA
;   below, indexed by (sharing mode * 3 + access) of each.  Two
;   compatibility-mode opens never conflict on one machine (SHARE
;   compared user ids, and a machine has one); a compatibility open
;   against any deny mode always does, both ways.  A compatibility
;   read of a READ-ONLY file counts as deny-write read, so that two
;   programs reading a read-only file in compat mode do not fight
;   (GOM).  A conflict is refused with 32, "sharing violation", which
;   the call answers as 5 and 59h keeps (INT21.INC, i21_fshare).  It is
;   ASKED ABOUT FIRST ONLY WHEN THE NEW OPEN IS IN COMPATIBILITY MODE as
;   the program gave it - an FCB's, 3Ch's, and a compatibility read of a
;   read-only file among them: INT 24h with DI = 0Ch, general failure,
;   and AH = 1Ch, Retry and Fail on offer, with 59h saying 32 meanwhile.
;   Retry judges again; Fail is 5 with 59h 83.  An open in a deny mode
;   is refused with no question.
;
;   LOCK.  5Ch locks a byte range on the file behind a handle.  It is
;   refused, error 21h, if it overlaps ANY lock on the same file,
;   including this handle's own; unlocking must name a lock exactly,
;   through the handle and by the program that took it - a parent may
;   not unlock what its child locked on a handle it inherited (21h).
;   A close releases the locks taken through the handle.  A DOS
;   program's end closes the handles it opened, and their locks go;
;   one it took on a handle it inherited stays until that handle is
;   closed, as MS-DOS 6.22 keeps it (measured, FCB2.TXT, item 9).  A
;   native program's end releases every lock it took (fn4C).
;
;   READ AND WRITE.  A transfer that overlaps a lock is refused
;   unless the lock was taken through THIS handle BY THIS program -
;   which is SLE's rule, and is what lets a child lock a range on a
;   handle it inherited and then use it.  The refusal is 33, "lock
;   violation", which 3Fh and 40h answer as 5; asked about first only
;   through a handle in compatibility mode, as an open is - DI = 0Ch,
;   AH = 1Eh reading and 1Fh writing, 59h saying 33 meanwhile.
;
;   DELETE AND RENAME.  41h, 56h and the FCB's 13h and 17h may not
;   take away a file that is open (share_busy) - unless every open of
;   it is the caller's own and in compatibility mode, and then those
;   opens are closed first and the call goes on.  Anything else is
;   asked about, as an open is: DI = 0Ch, AH = 1Ch, 59h saying 32.
;
; THE CODES AND THE QUESTIONS ARE MS-DOS 6.22's with SHARE.EXE /L:20,
; measured (SHR.TXT, 2026-12-13, probe SQ.C).  Until then every conflict
; was asked about - 0Dh for an open, 0Eh for a transfer, AH = 18h - and
; failed with 32 or 33 as they came.
;
; WHAT IS DELIBERATELY NOT HERE: the retry count and delay of 44h/0Bh
; (a wait for another process on a machine that runs one at a time),
; the MFT of file names (the identity above does the job with no
; string compares), and 2Fh/10xxh beyond the install check (SHARE's
; internal entry points, which the DOS kernel called and this kernel
; is).
;
; Included by DOSMAIN.ASM after JFT.INC: it walks sft_tbl and calls
; crit_raise.
;=====================================================================

; One lock.  LK_SFT is zero when the slot is free, which is what the
; segment starts as.
LK_SFT          EQU     0               ; dd - the SFT entry it was taken on
LK_START        EQU     4               ; dd - first byte
LK_END          EQU     8               ; dd - one past the last, saturated
LK_OWNER        EQU     12              ; dd - cur_own when it was taken
LK_LEN          EQU     16

;=====================================================================
; share_check - may this open happen?  AL = the open mode byte as the
;               program gave it, DL = the file's attribute byte, EBX =
;               its directory index, and [cur_vol], [dc_start] and
;               [dc_isroot] say which directory - the state resolve
;               and fat_search leave, which is why this is called
;               right after them.  CF set and AX = ERR_SHARING if not.
;               Everything but AX preserved.
;
; A refusal of an open in compatibility mode goes to INT 24h first
; (share_ask).  Retry asks the table again, which on this machine
; changes nothing unless a TSR closed something meanwhile - but it is
; what DOS did and a handler that says Retry is not lying to.
;=====================================================================
share_check:
        cmp     byte ptr [share_on],0
        je      shc_ok
        pushad
        mov     [shc_attr],dl
        mov     [shc_given],al          ; the question is the given mode's
        mov     byte ptr [shc_have],0
        call    share_gom               ; AL -> the mode as judged, and
        call    share_csi               ; kept in shc_new; EAX = its index
        mov     dx,[share_cuca+eax*2]
        mov     [shc_word],dx
shc_again:
        mov     esi,OFFSET sft_tbl
        mov     ebp,MAX_HANDLES
shc_lp:
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jz      shc_next
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jnz     shc_next
        call    share_samefile          ; ESI against the context and EBX
        jne     shc_next

        mov     al,[esi+SFT_SHARE]
        mov     dl,[shc_attr]
        call    share_gom
        mov     ah,al
        and     ah,OM_SHARE             ; old sharing mode
        mov     dl,[shc_new]
        and     dl,OM_SHARE
        or      ah,dl
        jz      shc_next                ; both compat: one machine, one user
        call    share_csi               ; -> EAX = the old one's index
        lea     ecx,[eax+1]             ; bit 0 of the word is unused
        movzx   edx,word ptr [shc_word]
        shr     edx,cl
        test    dl,1
        jnz     shc_conflict
shc_next:
        add     esi,SFT_LEN
        dec     ebp
        jnz     shc_lp
        popad
shc_ok:
        clc
        ret

shc_conflict:
        mov     al,[shc_given]
        call    share_asks              ; a deny mode: no question
        jnc     shc_refused
        mov     al,[cur_vol]
        mov     ah,CE_AREA_DIR
        mov     dx,ERR_SHARING
        call    share_raise
        cmp     al,CERR_RETRY
        je      shc_again
shc_refused:
        popad
        mov     ax,ERR_SHARING
        stc
        ret

;---------------------------------------------------------------------
; share_samefile - is the open at ESI the file being resolved?  ZF set
;                  if so.  EBX = the directory index; the directory
;                  is the resolver's context.  Preserves all.
;---------------------------------------------------------------------
share_samefile:
        push    eax
        cmp     [esi+SFT_DIRENT],ebx
        jne     ssf_out
        movzx   eax,byte ptr [cur_vol]
        cmp     [esi+SFT_DRIVE],eax
        jne     ssf_out
        mov     eax,[dc_start]
        cmp     [esi+SFT_DIRSTART],eax
        jne     ssf_out
        mov     eax,[esi+SFT_FLAGS]
        and     eax,SFTF_DIRROOT
        cmp     byte ptr [dc_isroot],0
        je      ssf_notroot
        cmp     eax,SFTF_DIRROOT        ; ZF = that open is in the root too
        jmp     short ssf_out
ssf_notroot:
        test    eax,eax                 ; ZF = neither is
ssf_out:
        pop     eax                     ; POP leaves the flags alone
        ret

;---------------------------------------------------------------------
; share_gom - AL = a mode byte, DL = the file's attribute -> AL = the
;             mode as the table judges it (SHARE's GOM): a network
;             FCB is compat; a compat open of a read-only file is
;             deny-write read.  The judged NEW mode is also kept in
;             shc_new the first time through.
;---------------------------------------------------------------------
share_gom:
        push    eax
        and     al,OM_SHARE
        cmp     al,OM_NETFCB
        pop     eax
        jne     sgm_notnet
        and     al,OM_ACCESS            ; compat, same access
sgm_notnet:
        test    al,OM_SHARE
        jnz     sgm_out                 ; not compat: as given
        test    dl,ATTR_READONLY
        jz      sgm_out
        mov     al,OM_DENYWR OR OM_READ
sgm_out:
        cmp     byte ptr [shc_have],0
        jne     sgm_kept
        mov     [shc_new],al
        mov     byte ptr [shc_have],1
sgm_kept:
        ret

;---------------------------------------------------------------------
; share_csi - AL = a judged mode -> EAX = (sharing * 3) + access, the
;             index into share_cuca.  An access of 3 or more is not
;             one, and is judged as read/write.
;---------------------------------------------------------------------
share_csi:
        push    ecx
        movzx   ecx,al
        and     ecx,OM_ACCESS
        cmp     ecx,OM_RDWR
        jbe     scs_acc
        mov     ecx,OM_RDWR
scs_acc:
        movzx   eax,al
        and     eax,OM_SHARE
        shr     eax,4                   ; 0..4
        lea     eax,[eax+eax*2]         ; * 3
        add     eax,ecx
        pop     ecx
        ret

;---------------------------------------------------------------------
; share_asks - AL = an open mode byte -> CF when a refusal of an open in
;              it, or of a transfer through a handle opened in it, is
;              asked about first: compatibility mode, and an FCB's (7),
;              which is compatibility mode too.  Every register kept.
;---------------------------------------------------------------------
share_asks:
        push    eax
        and     al,OM_SHARE
        jz      sha_yes
        cmp     al,OM_NETFCB
        je      sha_yes
        pop     eax
        clc
        ret
sha_yes:
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; share_raise - the question for a refusal share_asks has one for.  AL =
;               the volume, AH = what was being done (CE_AREA_DIR for an
;               open, CE_AREA_DATA for a transfer and CE_WRITE with it for
;               a write), DX = the code 59h says meanwhile, 32 or 33.  INT
;               24h with DI = 0Ch, general failure, and Retry and Fail on
;               offer, as MS-DOS 6.22 asks it (AH = 1Ch, 1Eh, 1Fh) -> AL =
;               the handler's answer.  Preserves the rest.
;---------------------------------------------------------------------
share_raise:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        push    ebp
        mov     word ptr [crit_say],dx
        or      ah,CE_FAIL_OK OR CE_RETRY_OK
        mov     edi,CERR_GENERAL
        call    crit_raise
        pop     ebp
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; share_busy - may the file the resolver has just found be deleted or
;              renamed?  For 41h, 56h, 13h and 17h.  EBX = its
;              directory index, and the directory is the resolver's
;              context, as for share_check.
;
;   CF clear, AL = 0    nothing has it open: go on.
;   CF clear, AL = 1    it WAS open, and is not now: the opens were all
;                       the caller's and in compatibility mode, and
;                       are closed, the caller's handles with them.
;                       A close writes the directory, so the caller
;                       finds the file again before it goes on.
;   CF set              refused, AX = ERR_SHARING: another program
;                       has it open, or the caller in a deny mode.
;                       INT 24h was asked first, and answered Fail.
;
; Everything else is preserved.
;
; WITHOUT THIS A FILE THAT WAS OPEN COULD BE DELETED, and its holder
; then wrote into clusters the FAT said were free - the next file
; made was given them, and the two shared them (VSH.TXT, R9; FCB.TXT,
; A10).  MS-DOS 6.22 with SHARE refuses (REN_DEL_Check in DOS4SRC
; dos\delete.asm), after closing what the caller itself has open in
; compatibility mode, because programs written for DOS 2 delete files
; they still hold (ShCloseFile, cmd\share\gshare2.asm).  Measured on
; 6.22 with SHARE /L:20 (VSH.TXT, section 11): Fail is 2 from 41h, 5
; from 56h, FFh from 13h and 17h, and 59h 83 after each.
;
; SHARE=OFF lets it all through, as DOS without SHARE.EXE did.
;=====================================================================
share_busy:
        cmp     byte ptr [share_on],0
        je      sbz_none
        call    share_who
        cmp     al,SHW_MINE
        jb      sbz_none                ; nobody has it open
        ja      sbz_ask
        call    share_shut              ; only the caller, compat: close
        mov     al,1
        clc
        ret
sbz_ask:
        pushad
sbz_again:
        mov     al,[cur_vol]
        mov     ah,CE_AREA_DIR
        mov     dx,ERR_SHARING
        call    share_raise
        cmp     al,CERR_RETRY
        jne     sbz_refused
        call    share_who               ; Retry: is it still open?  Only
        cmp     al,SHW_MINE             ; a pop-up could have closed it,
        ja      sbz_again               ; and SHARE asked again the same
        jb      sbz_gone
        call    share_shut              ; the caller's alone now: as above
sbz_gone:
        popad
        mov     al,1                    ; the handler ran: find it again
        clc
        ret
sbz_refused:
        popad
        mov     ax,ERR_SHARING
        stc
        ret
sbz_none:
        xor     al,al                   ; CF clear too
        ret

;---------------------------------------------------------------------
; share_who - who has the file share_busy is asking about open?  ->
;             AL = SHW_NONE, SHW_MINE (only the caller, every open in
;             compatibility mode or an FCB's, and no other program's
;             handle table naming one) or SHW_OTHER.  Preserves the
;             rest.
;
; A handle table other than the caller's naming the entry is a child
; that went resident, or a PSP made with 26h or 55h: DOS closed those
; handles too (CPS), but here only the current table is known, and an
; open that cannot be closed everywhere is not closed at all - the
; call is refused instead.  The standard slots are never closed.
;---------------------------------------------------------------------
SHW_NONE        EQU     0
SHW_MINE        EQU     1
SHW_OTHER       EQU     2

share_who:
        push    ecx
        push    edx
        push    esi
        push    edi
        push    ebp
        xor     dl,dl                   ; SHW_NONE until one is seen
        xor     edi,edi                 ; share_named: count, do not empty
        mov     esi,OFFSET sft_tbl
        xor     ebp,ebp                 ; EBP = the slot
shw_lp:
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jz      shw_next
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jnz     shw_next
        call    share_samefile
        jne     shw_next
        mov     dl,SHW_MINE
        cmp     ebp,JFT_STD
        jb      shw_theirs
        mov     eax,[cur_own]
        cmp     [esi+SFT_OWNER],eax
        jne     shw_theirs
        mov     al,[esi+SFT_SHARE]
        call    share_asks              ; CF: compatibility mode or an
        jnc     shw_theirs              ; FCB's, which is what may close
        call    share_named             ; ECX = the current table's names
        movzx   eax,byte ptr [jft_ref+ebp]
        cmp     eax,ecx
        jne     shw_theirs              ; another table names it too
shw_next:
        add     esi,SFT_LEN
        inc     ebp
        cmp     ebp,MAX_HANDLES
        jb      shw_lp
        mov     al,dl
        jmp     short shw_out
shw_theirs:
        mov     al,SHW_OTHER
shw_out:
        pop     ebp
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        ret

;---------------------------------------------------------------------
; share_named - EBP = a slot -> ECX = how many entries of the current
;               handle table name it; 0 when there is no table (a
;               native program, whose handle IS the slot).  With EDI
;               set, they are also emptied and jft_ref counts them off.
;               Preserves the rest.
;---------------------------------------------------------------------
share_named:
        push    eax
        push    edx
        push    esi
        xor     edx,edx
        push    ecx
        call    jft_where               ; ESI, ECX = the table
        jc      snm_none
        mov     eax,ebp
snm_lp:
        cmp     [esi],al
        jne     snm_next
        inc     edx
        or      edi,edi
        jz      snm_next
        mov     byte ptr [esi],0FFh
        cmp     byte ptr [jft_ref+ebp],0
        je      snm_next
        dec     byte ptr [jft_ref+ebp]
snm_next:
        inc     esi
        loop    snm_lp
snm_none:
        pop     ecx
        mov     ecx,edx
        pop     esi
        pop     edx
        pop     eax
        ret

;---------------------------------------------------------------------
; share_shut - close every open of the file share_busy is asking about:
;              share_who has said each is the caller's to close.  The
;              caller's table entries naming each go first, so that
;              the handle is gone (6, as on MS-DOS 6.22) rather than
;              left naming a slot the next open is given.
;
; sft_close writes the entry of a file that was written, which moves
; the context - onto this same directory, since each of these is open
; on it, so share_samefile goes on answering for the same file.
;---------------------------------------------------------------------
share_shut:
        pushad
        mov     esi,OFFSET sft_tbl
        xor     ebp,ebp
ssh_lp:
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jz      ssh_next
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jnz     ssh_next
        call    share_samefile
        jne     ssh_next
        mov     edi,1                   ; empty them
        call    share_named
        call    sft_close               ; CF (a write refused) frees the
ssh_next:                               ; slot all the same
        add     esi,SFT_LEN
        inc     ebp
        cmp     ebp,MAX_HANDLES
        jb      ssh_lp
        popad
        ret

;=====================================================================
; share_lock - 5Ch.  ESI = the SFT entry, AL = 0 lock / 1 unlock,
;              EBX = the first byte, ECX = how many.  CF and AX on a
;              refusal.  Preserves the rest.
;
; SHARE=OFF IS 1, "INVALID FUNCTION", for a file on this machine and
; for a device, as MS-DOS 6.22 answers every 5Ch with no SHARE.EXE
; loaded (measured, FCB2.TXT, item 9: 59h 1 at 07h/04h/01h, CON's
; included).  DOS hands a local lock to SHARE (DOS4SRC dos\lock.asm,
; JShare), and with no SHARE there is nobody to take it.  A program
; that locks asks 5Ch or 2Fh/1000h first, and 1 is how it learns there
; is no locking.  A file on a share is granted, as it was: DOS hands a
; share's 5Ch to the redirector, SHARE or not.  It granted everything
; until 2026-12-20, which no DOS did.
;
; A CD-ROM'S FILE IS DONE, lock or unlock, any length, SHARE or not,
; and nothing is held.  MSCDEX is a redirector, so DOS hands it every
; 5Ch on its drive (DOS4SRC dos\lock.asm, Net_Xlock), and MSCDEX 2.23
; on MS-DOS 6.22 answers each one done, with SHARE.EXE and without,
; at the prompt and in a WfW box (measured, LK53.TXT, Q3).  This
; table refused a second lock of the same bytes with 21h until
; 2026-12-21.
;=====================================================================
share_lock:
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE OR SFTF_NET
        jnz     shl_notcd
        push    eax
        push    edx
        mov     eax,[esi+SFT_DRIVE]
        movzx   edx,byte ptr [drv_count]
        cmp     eax,edx
        mov     dl,0                    ; no row: not a CD-ROM
        jae     shl_cdtest
        imul    eax,eax,DRV_LEN
        mov     dl,[drv_tbl+eax+DRV_FLAGS]
shl_cdtest:
        test    dl,DRVF_CDROM
        pop     edx
        pop     eax
        jnz     shl_ok
shl_notcd:
        cmp     byte ptr [share_on],0
        je      shl_off
        pushad
        mov     [shl_op],al
        mov     [shl_start],ebx
        add     ebx,ecx
        jnc     shl_endok
        mov     ebx,0FFFFFFFFh          ; past the end of everything
shl_endok:
        mov     [shl_end],ebx
        cmp     byte ptr [shl_op],0
        jne     shl_unlock
        or      ecx,ecx                 ; nothing to hold: 21h, as 6.22's
        jz      shl_viol                ; SHARE (FCB3.TXT B1); granted until
                                        ; 2026-12-20.  Unlocking 0 bytes
                                        ; finds no lock, 21h too

        ; any lock on this file that overlaps is a refusal - own ones
        ; too, which is SHARE's rule for setting (SLE with Z clear)
        mov     edi,OFFSET share_lk
        mov     ecx,[share_nlk]
        xor     ebp,ebp                 ; EBP = a free slot, if seen
shl_scan:
        cmp     dword ptr [edi+LK_SFT],0
        jne     shl_used
        or      ebp,ebp
        jnz     shl_snext
        mov     ebp,edi
        jmp     short shl_snext
shl_used:
        call    share_samesft           ; ZF = the lock is on this file
        jne     shl_snext
        call    share_overlap           ; CF = it overlaps
        jc      shl_viol
shl_snext:
        add     edi,LK_LEN
        loop    shl_scan
        or      ebp,ebp
        jz      shl_full
        mov     [ebp+LK_SFT],esi
        mov     eax,[shl_start]
        mov     [ebp+LK_START],eax
        mov     eax,[shl_end]
        mov     [ebp+LK_END],eax
        mov     eax,[cur_own]
        mov     [ebp+LK_OWNER],eax
        call    share_count
shl_done:
        popad
shl_ok:
        clc
        ret
shl_off:
        test    dword ptr [esi+SFT_FLAGS],SFTF_NET
        jnz     shl_ok                  ; a share's: granted
        mov     ax,ERR_FUNC
        stc
        ret

        ; UNLOCKING NAMES THE LOCK, THE HANDLE AND THE PROGRAM: a lock
        ; another program took through this handle - a child's, on a
        ; handle it inherited - is 21h, as MS-DOS 6.22 answers (measured,
        ; FCB2.TXT, item 9) and RMDOS's rs_lmine has it.  Any program
        ; could let go of any lock on the handle until 2026-12-20.
shl_unlock:
        mov     edi,OFFSET share_lk
        mov     ecx,[share_nlk]
shl_ulp:
        cmp     [edi+LK_SFT],esi
        jne     shl_unext
        mov     eax,[cur_own]
        cmp     [edi+LK_OWNER],eax
        jne     shl_unext
        mov     eax,[shl_start]
        cmp     [edi+LK_START],eax
        jne     shl_unext
        mov     eax,[shl_end]
        cmp     [edi+LK_END],eax
        jne     shl_unext
        mov     dword ptr [edi+LK_SFT],0
        call    share_count
        jmp     short shl_done
shl_unext:
        add     edi,LK_LEN
        loop    shl_ulp
shl_viol:
        popad
        mov     ax,ERR_LOCKVIOL
        stc
        ret
shl_full:
        popad
        mov     ax,ERR_SHAREBUF
        stc
        ret

;---------------------------------------------------------------------
; share_samesft - is the lock at EDI on the file the SFT at ESI is
;                 open on?  ZF set if so.  The same handle is the
;                 same file; two handles are compared by where the
;                 directory entry is.  Preserves all.
;---------------------------------------------------------------------
share_samesft:
        push    eax
        push    edx
        mov     edx,[edi+LK_SFT]
        cmp     edx,esi
        je      sss_out
        mov     eax,[edx+SFT_DIRENT]
        cmp     [esi+SFT_DIRENT],eax
        jne     sss_out
        mov     eax,[edx+SFT_DIRSTART]
        cmp     [esi+SFT_DIRSTART],eax
        jne     sss_out
        mov     eax,[edx+SFT_DRIVE]
        cmp     [esi+SFT_DRIVE],eax
        jne     sss_out
        mov     eax,[edx+SFT_FLAGS]
        xor     eax,[esi+SFT_FLAGS]
        test    eax,SFTF_DIRROOT        ; ZF = the same kind of directory
sss_out:
        pop     edx
        pop     eax
        ret

;---------------------------------------------------------------------
; share_overlap - does [shl_start, shl_end) meet the lock at EDI?
;                 CF set if so.  Preserves all.
;---------------------------------------------------------------------
share_overlap:
        push    eax
        mov     eax,[shl_start]
        cmp     eax,[edi+LK_END]
        jae     sov_no                  ; we begin after it ends
        mov     eax,[shl_end]
        cmp     eax,[edi+LK_START]
        jbe     sov_no                  ; we end before it begins
        pop     eax
        stc
        ret
sov_no:
        pop     eax
        clc
        ret

;=====================================================================
; share_iochk - a read or a write is about to happen: ESI = the SFT
;               entry, ECX = bytes, from SFT_POS, AL = CE_AREA_DATA, and
;               CE_WRITE with it for a write.  CF and AX = ERR_LOCKVIOL
;               if a lock somebody else holds is in the way - asked about
;               first through a handle in compatibility mode (share_asks,
;               share_raise).  Preserves the rest.
;
; "Somebody else" is SLE's rule: a lock is the caller's own when it
; was taken on this very handle by the program now running, and only
; then.  The same program through another handle is refused, and so
; is a parent using a handle its child locked and then left locked.
;=====================================================================
share_iochk:
        cmp     byte ptr [share_on],0
        je      sio_ok
        jecxz   sio_ok
        ; A WRITE WITH SHARE IS AT LOCUS 2, and one without it at 1:
        ; MS-DOS 6.22, measured (LOC5.TXT; err_classify, INT21.INC)
        test    al,CE_WRITE
        jz      sio_held
        mov     byte ptr [call_loc],2
sio_held:
        cmp     dword ptr [share_held],0
        je      sio_ok                  ; no lock anywhere: the usual case
        mov     [sio_what],al
        pushad
        mov     eax,[esi+SFT_POS]
        mov     [shl_start],eax
        add     eax,ecx
        jnc     sio_end
        mov     eax,0FFFFFFFFh
sio_end:
        mov     [shl_end],eax
sio_again:
        mov     edi,OFFSET share_lk
        mov     ecx,[share_nlk]
sio_lp:
        cmp     dword ptr [edi+LK_SFT],0
        je      sio_next
        call    share_samesft
        jne     sio_next
        cmp     [edi+LK_SFT],esi
        jne     sio_test
        mov     eax,[cur_own]
        cmp     [edi+LK_OWNER],eax
        je      sio_next                ; our own, through this handle
sio_test:
        call    share_overlap
        jc      sio_viol
sio_next:
        add     edi,LK_LEN
        loop    sio_lp
        popad
sio_ok:
        clc
        ret
sio_viol:
        mov     al,[esi+SFT_SHARE]
        call    share_asks              ; a deny mode: no question
        jnc     sio_refused
        mov     eax,[esi+SFT_DRIVE]      ; the file's volume, which is not
        mov     ah,[sio_what]            ; necessarily the current one
        mov     dx,ERR_LOCKVIOL
        call    share_raise
        cmp     al,CERR_RETRY
        je      sio_again
sio_refused:
        popad
        mov     ax,ERR_LOCKVIOL
        stc
        ret

;---------------------------------------------------------------------
; share_rwchk - share_iochk over the bytes MS-DOS 6.22 asks about: a read
;               as far as the end of the file and none from there on
;               (DOS4SRC dos\disk2.asm, DISKREAD), and a write of none -
;               a cut - over FFFFh bytes from the position (dos\disk.asm,
;               CHECK_WRITE_LOCK: 28h with CX = 0 at 2466 is refused by a
;               lock at 68000, at 2465 not; FS63.TXT Q1).  ESI, ECX and
;               AL as for share_iochk.  For FCB.INC's fcb_io; INT21.INC's
;               3Fh asks share_iochk over the whole count, and its 40h
;               with CX = 0 asks nothing (FS63.TXT, NEW DIFFERENCES).
;               Preserves the rest.
;---------------------------------------------------------------------
share_rwchk:
        push    ecx
        test    al,CE_WRITE
        jz      srw_read
        or      ecx,ecx
        jnz     srw_ask
        mov     ecx,0FFFFh
        jmp     short srw_ask
srw_read:
        push    eax
        mov     eax,[esi+SFT_SIZE]
        sub     eax,[esi+SFT_POS]
        ja      srw_left
        xor     eax,eax                 ; at or past the end: nothing to ask
srw_left:
        cmp     ecx,eax
        jbe     srw_cut
        mov     ecx,eax
srw_cut:
        pop     eax
srw_ask:
        call    share_iochk
        pop     ecx
        ret

;=====================================================================
; share_release - the SFT entry at ESI is being freed: its locks go.
; share_relown  - the program EDX is ending: every lock it took goes,
;                 on handles it inherited as much as its own.
; Both preserve everything.
;=====================================================================
share_release:
        pushad
        mov     edi,OFFSET share_lk
        mov     ecx,SHARE_MAXLK         ; the whole table, whatever SHARE=
srl_lp:                                 ; says now: it may have been larger
        cmp     [edi+LK_SFT],esi
        jne     srl_next
        mov     dword ptr [edi+LK_SFT],0
srl_next:
        add     edi,LK_LEN
        loop    srl_lp
        call    share_count
        popad
        ret

share_relown:
        pushad
        mov     edi,OFFSET share_lk
        mov     ecx,SHARE_MAXLK
sro_lp:
        cmp     dword ptr [edi+LK_SFT],0
        je      sro_next
        cmp     [edi+LK_OWNER],edx
        jne     sro_next
        mov     dword ptr [edi+LK_SFT],0
sro_next:
        add     edi,LK_LEN
        loop    sro_lp
        call    share_count
        popad
        ret

; share_count - how many locks are held, into share_held: the cheap
;               test share_iochk makes before it walks anything.
share_count:
        push    eax
        push    ecx
        push    edi
        xor     eax,eax
        mov     edi,OFFSET share_lk
        mov     ecx,SHARE_MAXLK
sct_lp:
        cmp     dword ptr [edi+LK_SFT],0
        je      sct_next
        inc     eax
sct_next:
        add     edi,LK_LEN
        loop    sct_lp
        mov     [share_held],eax
        pop     edi
        pop     ecx
        pop     eax
        ret

;=====================================================================
; share_int2F - INT 2Fh AX=1000h, the SHARE install check.  CF clear
;               if it was ours.  AL = FFh: installed.  With SHARE=OFF
;               the call goes down the chain and a SHARE.EXE may load,
;               which is right - the user said there was no SHARE.
;
; The body runs inside pushad, for cache_int2F's reason.
;=====================================================================
share_int2F:
        pushad
        mov     byte ptr [s2f_ours],0
        cmp     word ptr [vdm_ctx+V86C_EAX],1000h
        jne     s2f_out
        cmp     byte ptr [share_on],0
        je      s2f_out
        mov     byte ptr [vdm_ctx+V86C_EAX],0FFh
        mov     byte ptr [s2f_ours],1
s2f_out:
        popad
        cmp     byte ptr [s2f_ours],0
        je      s2f_chain
        clc
        ret
s2f_chain:
        stc
        ret
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; The use-conflict table, SHARE's CUCA: row = the NEW open's index,
; bit (old index + 1) set = refuse.  Bit 0 is unused.  Microsoft's
; fifteen words and their notice are in INC\CUCA.INC, which RMDOS's
; own sharing reads as well (RMSHARE.INC).
;=====================================================================
share_cuca  LABEL   WORD
        INCLUDE CUCA.INC

;=====================================================================
; Data
;=====================================================================
share_on    db  1                       ; SHARE=OFF clears it
shc_attr    db  0                       ; share_check's file attribute
shc_have    db  0                       ; ...has shc_new been set
shc_new     db  0                       ; ...the new open's judged mode
shl_op      db  0                       ; share_lock's function
s2f_ours    db  0
shc_given   db  0                       ; share_check's mode as given
sio_what    db  0                       ; share_iochk's AL: read or write
shc_word    dw  0                       ; the CUCA row for the new open
            dw  0
shl_start   dd  0                       ; the range being locked, tested
shl_end     dd  0                       ; or unlocked
share_nlk   dd  SHARE_DFLTLK            ; locks SHARE= allows
share_held  dd  0                       ; locks held right now

; The lock table, below the arena and not in the file.
_DDATA    ENDS
_KBSS   SEGMENT
share_lk    db  SHARE_MAXLK * LK_LEN dup(?)
IF ($ - kbss_start) AND 3
        .ERR    what follows share_lk in _KBSS is not on a dword
ENDIF
_KBSS   ENDS
_DDATA    SEGMENT
_DDATA  ENDS
_DOS    SEGMENT
