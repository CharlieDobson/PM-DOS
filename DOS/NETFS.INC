;=====================================================================
; NETFS.INC - the network-drive file branches
;
; A drive letter whose drv_tbl row carries NET_DRV_TYPE is a share on
; an SMB server, reached through the one loaded NDTF_REDIR driver
; (DRV\SMBFS).  The native kernel has no redirector and no CDS
; (ISO9660.INC says why): a letter is a volume and vol_fs says which
; filesystem it is.  So the INT 21h file functions test the letter at
; their entry and, for a net one, route the request here instead of to
; fat_search and the cluster layer.  Everything SMB - the session, the
; names, the bytes - is the driver's; this file marshals a request
; block (INC\REDIR.INC) and copies the result into the caller's frame.
;
; THE PATH WORK IS THE DRIVER'S TOO.  The kernel strips the "X:" drive
; prefix and hands the rest over as typed; the driver folds "." and
; ".." , turns '/' into '\' and, for a find, splits the directory from
; the wildcard.  Keeping it in C keeps the delicate string handling out
; of the kernel and where it can be read.
;
; Included by DOSMAIN.ASM after NDLOAD.INC (nd_find_flag / nd_call_row)
; and INT21.INC (i21_ok / i21_fail / buf_deny / the F_* frame).
;=====================================================================

;---------------------------------------------------------------------
; net_drive_present - AL = a drive letter (0 = A).  CF clear if that
;                     letter is a present network drive.  Preserves all
;                     the general registers.
;---------------------------------------------------------------------
net_drive_present:
        push    ebx
        cmp     al,MAX_DRIVES
        jae     ndp_no
        call    drv_slot                        ; EBX -> the row, AL kept
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        jz      ndp_no
        cmp     byte ptr [ebx+DRV_TYPE],NET_DRV_TYPE
        jne     ndp_no
        pop     ebx
        clc
        ret
ndp_no:
        pop     ebx
        stc
        ret

;---------------------------------------------------------------------
; net_drive_num - ESI -> an ASCIIZ path.  CF clear with AL = the net
;                 drive the path names (its "X:" prefix, or the default
;                 drive) when that drive is a network one; CF set
;                 otherwise.  ESI is preserved.
;---------------------------------------------------------------------
net_drive_num:
        push    esi
        cmp     byte ptr [esi+1],':'
        jne     ndn_default
        mov     al,[esi]
        or      al,20h
        sub     al,'a'
        jmp     short ndn_check
ndn_default:
        mov     al,[cur_drive]
ndn_check:
        call    net_drive_present               ; CF + AL
        pop     esi
        ret

;---------------------------------------------------------------------
; net_drive_file - net_drive_num for an open or a create: CF set as
;                  well when the path names a device.  "> NUL" and
;                  "> PRN" with a share the current drive are the
;                  device, as on any drive (dev_find: any directory,
;                  any extension), and not a file of that name on the
;                  server; the local open and create take devices
;                  first.  ESI is preserved.
;---------------------------------------------------------------------
net_drive_file:
        call    net_drive_num
        jc      ndf_out
        push    eax
        call    dev_find                        ; CF clear: a device
        pop     eax
        cmc
ndf_out:
        ret

;---------------------------------------------------------------------
; net_wild - ESI -> an ASCIIZ path.  CF if a '*' or a '?' is anywhere in
;            it.  41h and 56h refuse such a name with 3 before any
;            redirector is asked, as $UNLINK and $RENAME do (their cMeta
;            test, DOS4SRC dos\file.asm); the driver cannot, because an
;            FCB delete sends it one on purpose.  Registers kept.
;---------------------------------------------------------------------
net_wild:
        push    esi
nwl_lp:
        cmp     byte ptr [esi],0
        je      nwl_none
        cmp     byte ptr [esi],'*'
        je      nwl_yes
        cmp     byte ptr [esi],'?'
        je      nwl_yes
        inc     esi
        jmp     short nwl_lp
nwl_yes:
        pop     esi
        stc
        ret
nwl_none:
        pop     esi
        clc
        ret

;---------------------------------------------------------------------
; net_copyz - copy an ASCIIZ string, bounded.  ESI -> source, EDI ->
;             destination, ECX = the destination's capacity (with the
;             NUL).  Stops at the source NUL or capacity.  Preserves the
;             general registers; the destination is always terminated.
;---------------------------------------------------------------------
net_copyz:
        pushad
        or      ecx,ecx
        jz      ncz_done
        dec     ecx                             ; room for the NUL
ncz_lp:
        or      ecx,ecx
        jz      ncz_term
        mov     al,[esi]
        or      al,al
        jz      ncz_term
        mov     [edi],al
        inc     esi
        inc     edi
        dec     ecx
        jmp     short ncz_lp
ncz_term:
        mov     byte ptr [edi],0
ncz_done:
        popad
        ret

;---------------------------------------------------------------------
; net_req_begin - EBX = a REDIR_* op, AL = the net drive.  Zero the
;                 request block and set its op and drive, and whose call
;                 it is: the running program (NR_OWNER, LCK - the driver
;                 keeps a lock for it, and lets its reads and writes
;                 through that lock).  Preserves the general registers.
;---------------------------------------------------------------------
net_req_begin:
        pushad
        mov     edi,OFFSET net_req
        movzx   edx,al                          ; keep the drive
        xor     eax,eax
        mov     ecx,NR_SIZE / 4
        cld
        rep     stosd
        mov     [net_req+NR_OP],ebx
        mov     [net_req+NR_DRIVE],edx
        mov     eax,[cur_own]                   ; LCK
        mov     [net_req+NR_OWNER],eax
        popad
        ret

;---------------------------------------------------------------------
; net_setpath - ESI -> a path (maybe with an "X:" prefix).  Copy it,
;               without the prefix, into the request's NR_PATH, from
;               the share's root (net_putpath).  Preserves the general
;               registers.
;---------------------------------------------------------------------
net_setpath:
        pushad
        mov     edi,OFFSET net_req + NR_PATH
        mov     ecx,NET_PATH_MAX
        call    net_putpath
        popad
        ret

;---------------------------------------------------------------------
; net_putpath - ESI -> a path, EDI -> where it goes, ECX = the room
;               there.  Copied without its "X:" prefix and otherwise as
;               typed: THE DRIVER KEEPS THE DRIVE'S CURRENT DIRECTORY
;               (3Bh, net_chdir) and takes a relative path from it, in
;               the server's long names, which the kernel's 8.3 cwd
;               could not hold.  Preserves the general registers.
;---------------------------------------------------------------------
net_putpath:
        pushad
        cmp     byte ptr [esi+1],':'
        jne     npp_copy
        add     esi,2
npp_copy:
        call    net_copyz
        popad
        ret

;---------------------------------------------------------------------
; net_fire - call the one loaded NDTF_REDIR driver with the op in
;            NR_OP.  CF clear when the call was made (NR_STATUS then
;            holds the DOS result); CF set when no redirector is loaded
;            or it has no CALL entry.  Preserves the general registers.
;---------------------------------------------------------------------
; INTERRUPTS MUST BE ON while the driver runs.  Its SMB conversation
; waits on the network card's receive interrupt and on the clock tick
; (for its timeouts), and INT 21h is entered through an interrupt gate
; with them off.  Left off, the first socket wait spins forever: no
; frame is taken from the card and the tick count never moves.  So the
; caller's flags are saved, interrupts enabled for the call, and the
; flags put back - the driver is a long operation like a driver INIT,
; which the kernel also runs with interrupts on.
;
; NOT WHILE THE DRIVERS ARE PARKED (NDLOAD.INC nd_down): CF, as for no
; redirector.  The network stack has stopped there, and the one call
; that comes then - park_go's dos_commit, net_commitall - has nothing
; left to send (OP56).
net_fire:
        pushad
        pushfd
        cmp     byte ptr [nd_down],0
        jne     nf_fail
        sti
        mov     eax,NDTF_REDIR
        xor     edx,edx
        call    nd_find_flag                    ; ESI -> the redirector's row
        jc      nf_fail
        mov     ebx,[net_req+NR_OP]
        mov     edi,OFFSET net_req
        mov     ecx,NR_SIZE
        call    nd_call_row                     ; -> EAX / CF, results in net_req
        jc      nf_fail
        popfd
        popad
        clc
        ret
nf_fail:
        popfd
        popad
        stc
        ret

;---------------------------------------------------------------------
; Common error tails - set AX and fail.
;---------------------------------------------------------------------
net_err_general:
        mov     ax,ERR_GENERAL
        jmp     short net_fail
net_err_status:
        mov     ax,word ptr [net_req+NR_STATUS]

;---------------------------------------------------------------------
; net_fail - the end of a call on a net drive that failed: AX = the
;            redirector's code.  The caller gets the code its call may
;            give (err_narrow) and 59h keeps the redirector's own.
;
; AS MS-DOS ANSWERS FOR MICROSOFT'S REDIRECTOR, measured on MS-DOS 6.22
; under Windows for Workgroups 3.11 with the server gone (NET3.TXT, and
; KERN3.TXT for the other calls): the redirector says 54, "network
; busy"; 3Dh and 4300h answer 5 and 4Eh 18, and 59h says 54 (class 2,
; action 2, locus 2) after each.  SMBFS gives the redirector's codes
; since 2026-12-08, and until now they went to the caller as they came:
; 54 from an open, where a program looks for 2, 3 or 5.
;
; A LONG-NAME CALL (71xxh) ANSWERS AS ITS CLASSIC TWIN: 716Ch as 6Ch,
; 714Eh as 4Eh, 7141h as 41h - the twin is the call's AL.  A choice, not
; a measurement: Windows 95 with a server gone was not measured, and a
; program that handles a classic call's codes handles these.
;---------------------------------------------------------------------
net_fail:
        mov     edx,eax                         ; 59h's
        mov     bl,byte ptr [ebp+F_EAX+1]       ; the call, as it was asked
        cmp     bl,71h
        jne     nfl_call
        mov     bl,byte ptr [ebp+F_EAX]         ; a long-name call: its twin
nfl_call:
        call    err_narrow
        jmp     i21_failx

;---------------------------------------------------------------------
; net_crit - AL = a net drive whose server is gone or whose listing
;            broke off part way, AH = INT 24h's AH for what was being
;            done (CE_*: a read or a write, and the answers offered).
;            The critical error "not ready" for that drive.  -> AL = the
;            answer: CERR_RETRY or CERR_FAIL (an Abort does not come
;            back).  Everything else preserved.
;
; MS-DOS 6.22 UNDER MICROSOFT'S REDIRECTOR RAISES EXACTLY THIS (NET3.TXT
; and KERN3.TXT, measured): INT 24h with DI = 2, and AH = 18h - reading,
; Retry and Fail - at a find-next that could not be answered and at a
; read on a handle whose server is gone; AH = 08h, Fail alone, at the
; close of a handle whose written bytes could not be delivered.  After
; Fail the call says its own code (18, 5 or 6) and 59h says 83, class 5,
; action 4, locus 2.  SMBFS reads a whole listing at the find-first, so
; that is the find it is raised in here; a Retry asks again.
;---------------------------------------------------------------------
net_crit:
        push    edi
        mov     edi,CERR_NOTREADY
        call    net_critdi
        pop     edi
        ret
;--- net_critdi - net_crit with EDI = the code INT 24h is given (net_share)
net_critdi:
        call    crit_raise
        cmp     al,CERR_FAIL
        jne     nct_out
        mov     word ptr [crit_f59],0205h       ; 59h's class and locus for
        mov     byte ptr [crit_f59+2],04h       ; the 83 (err_classify), and
nct_out:                                        ; its action
        ret

;---------------------------------------------------------------------
; net_share - AX = why the open or create in net_req failed (net_newsft).
;             -> ZF and AL = the net drive for a Retry, the request to be
;             made again from the start; else NZ and AX = the code to
;             fail with (net_fail).  EDX lost.
;
; A FILE OPEN ELSEWHERE, AS MS-DOS 6.22 ANSWERS IT UNDER MICROSOFT'S
; REDIRECTOR (Windows for Workgroups 3.11, a DOS box, measured
; 2026-12-13, KDT): an open in a deny mode that the server refuses is 5
; with 59h 32, and no question; one in compatibility mode, and 3Ch and
; 5Bh, ask INT 24h with DI = 20h - the code as it is, not less 13h - and
; AH = 18h, Retry and Fail.  Retry opens again, and Fail is 5 with 59h
; 83.  Until 2026-12-13 the sharing never reached the server, and every
; open of a file somebody else had was taken.  An FCB's sharing (7) is
; asked about as compatibility mode is, which is what SHARE takes it as.
;
; AND 59h SAYS IT AS THAT REDIRECTOR DOES (SHR.TXT, measured 2026-12-13):
; 32, class 0Ah, action 2, locus 3 - the network's - for the refusal and
; inside the handler; after a Fail 83, with the same class, action and
; locus.  It said 51 (20h plus 19), class 0Dh, inside the handler, 83 at
; class 5, locus 2 after the Fail, and locus 2 for the refusal (KDT).
;---------------------------------------------------------------------
net_share:
        cmp     ax,ERR_SHARING
        jne     nsh_out                         ; NZ: as it came
        mov     dl,byte ptr [net_req+NR_COUNT]
        and     dl,OM_SHARE                     ; the sharing
        jz      net_shareask                    ; OM_COMPAT
        cmp     dl,OM_NETFCB                    ; an FCB's
        jne     nsh_out                         ; a deny mode: NZ, 32
;--- net_shareask - the question itself, for the request in net_req:
;--- INT 24h with DI = 32 and AH = Retry and Fail.  -> ZF and AL = the
;--- drive for a Retry; else NZ and AX = 83.  EDX lost.
net_shareask:
        push    edi
        mov     edi,ERR_SHARING                 ; DI as Microsoft's gives it
nsa_code:                                       ; (LCK: net_lockask's, DI 33)
        mov     al,byte ptr [net_req+NR_DRIVE]
        push    eax
        mov     ah,CE_FAIL_OK OR CE_RETRY_OK
        mov     word ptr [crit_say],di          ; and 59h meanwhile: the code,
        mov     byte ptr [crit_sayn],1          ; a share's (crit_raise)
        call    net_critdi                      ; -> AL = the answer
        mov     word ptr [crit_f59],030Ah       ; 83's: the sharing's own
        mov     byte ptr [crit_f59+2],02h       ; (used after a Fail only)
        mov     dl,al
        pop     eax                             ; AL = the drive again
        pop     edi
        cmp     dl,CERR_RETRY
        je      nsh_out                         ; ZF: open again
        mov     ax,ERR_FAIL24                   ; (MOV keeps the NZ)
nsh_out:
        ret

;---------------------------------------------------------------------
; net_held - AX = why the delete or rename in net_req failed.  -> ZF
;            and AL = the net drive for a Retry, the request to be made
;            again from the start; else NZ and AX = the code to fail
;            with (net_fail, or an FCB call's own reason).  EDX lost.
;
; A FILE OPEN ELSEWHERE, AS MS-DOS 6.22 ANSWERS ITS DELETE AND RENAME
; UNDER MICROSOFT'S REDIRECTOR (Windows for Workgroups 3.11, a DOS box,
; measured 2026-12-20, FCB2.TXT, Q3): 41h, 56h, 13h and 17h ask INT 24h
; as an open in compatibility mode does (net_share), whatever the
; holder's sharing.  After a Fail, 41h and 56h are 5 and 13h and 17h
; FFh, and 59h says 83 at 0Ah/2/3.  They were 5, and 59h 5 at 3/3/2,
; with no question.
;
; THE PROGRAM'S OWN OPEN IS ASKED ABOUT TOO (LCK, 2026-12-21; AFTER-REVIEW
; 17 B5).  A rename was 5 with no question while the program had a file
; on the drive open in compatibility mode or by an FCB (net_owncompat,
; gone): the refusal might have been of its own open, which that
; redirector was thought to let it rename.  Measured (LCK.TXT, part e):
; WfW's redirector asks INT 24h as above for a file the program has open
; through a handle in compatibility mode, and deletes or renames a file
; it has open only by FCBs - which SMBFS does now (fcb_let_go: their
; handles at the server are closed first), so the server refuses only
; what that redirector refuses.
;---------------------------------------------------------------------
net_held:
        cmp     ax,ERR_SHARING
        je      net_shareask                    ; LCK: whoever's it is
        ret                                     ; NZ: as it came

;---------------------------------------------------------------------
; net_lockq - ESI -> a net handle's SFT entry whose read or write a lock
;             was in the way of (AX = 33, the driver's).  -> ZF and AL =
;             the drive for a Retry; else NZ and AX = the code to fail
;             with (net_fail).  EDX lost.  (LCK, 2026-12-21)
;
; AS MS-DOS 6.22 ANSWERS UNDER MICROSOFT'S REDIRECTOR (WfW 3.11, a DOS
; box, measured, LCK.TXT parts a and b): through a handle in a deny mode
; the call is 5 and 59h 33 at 0Ah/2/3, with no question; through one in
; compatibility mode, or an FCB's, INT 24h with DI = 21h - the code as it
; is - AH = 18h (Retry and Fail, "reading" for a write too) and 59h 33
; meanwhile; Fail is 5 and 59h 83 at 0Ah/2/3, as for a sharing question
; (net_shareask).  Until now nothing was locked on a share at all.
;---------------------------------------------------------------------
net_lockq:
        mov     dl,byte ptr [esi+SFT_SHARE]
        and     dl,OM_SHARE
        jz      net_lockask                     ; compatibility mode
        cmp     dl,OM_NETFCB
        je      net_lockask                     ; an FCB's
        mov     ax,ERR_LOCKVIOL                 ; a deny mode: 33 (MOV keeps NZ)
        ret
;--- net_lockask - net_shareask's question with DI = 33
net_lockask:
        push    edi
        mov     edi,ERR_LOCKVIOL
        jmp     nsa_code

;=====================================================================
; net_lock - 5Ch on a net handle (fn5C, INT21.INC).  ESI -> the SFT
;            entry, AL = 0 lock / 1 unlock, EBX = the first byte, ECX =
;            how many.  Ends the call.  (LCK, 2026-12-21)
;
; THE SERVER KEEPS A SHARE'S LOCKS, as DOS hands a share's 5Ch to its
; redirector (DOS4SRC dos\lock.asm, Net_Xlock), SHARE or not: REDIR_LOCK,
; for the running program (NR_OWNER), through the handle.  Until now this
; kernel kept them in its own table (share_lock), where every file of a
; share was one file - SFT_DIRENT and SFT_DIRSTART are 0 for all of them
; - so a lock on one file refused a lock on another (AFTER-REVIEW 17 B4),
; the server never heard of any, and with SHARE=OFF every lock was
; granted.  Measured under WfW 3.11 on MS-DOS 6.22 (LCK.TXT): a lock over
; any lock on the file is 21h, the program's own too; an unlock of a
; lock it did not take through the handle 21h; 59h 33 at 0Ah/2/3 - the
; network's locus (err_classify).  A driver from before REDIR_LOCK,
; which leaves NR_STATUS as it found it, has all of it answered as
; before (share_lock).
;
; NOTHING TO HOLD OR LET GO GOES TO THE DRIVER TOO (LK53, 2026-12-21;
; AFTER-REVIEW 53 Q2), as DOS hands it to its redirector.  WfW's VREDIR
; refuses a 0-byte lock or unlock 21h, 59h 33 at 0Ah/2/3, whatever is
; locked, its oplock held or not, and sends the server nothing
; (measured, LK53.TXT); SMBFS answers so.  It was share_lock's: 21h at
; 0Ah/2/2 with SHARE, granted with SHARE=OFF.
;=====================================================================
net_lock:
        push    eax
        push    ebx
        mov     eax,[esi+SFT_DRIVE]
        mov     ebx,REDIR_LOCK
        call    net_req_begin                   ; AL = the drive
        pop     ebx
        pop     eax
        mov     [net_req+NR_POSLO],ebx
        mov     [net_req+NR_COUNT],ecx
        movzx   edx,al
        mov     [net_req+NR_SPARE],edx
        mov     edx,[esi+SFT_CLUSTER]
        mov     [net_req+NR_HANDLE],edx
        mov     dword ptr [net_req+NR_STATUS],ERR_FUNC  ; an old driver's
        call    net_send
        jnc     nlk_ok
        cmp     dword ptr [net_req+NR_STATUS],ERR_FUNC
        jne     net_fail                        ; AX = the driver's: 33, 36...
        mov     al,byte ptr [net_req+NR_SPARE]  ; a driver with no REDIR_LOCK
nlk_local:
        call    share_lock                      ; as before LCK
        jc      nlk_fail
nlk_ok:
        jmp     i21_ok
nlk_fail:
        jmp     i21_fail

;---------------------------------------------------------------------
; net_send - net_fire, with the answer as a DOS call gives one: CF
;            clear when the server said yes; else CF and AX =
;            ERR_GENERAL (no redirector) or the server's status.  The
;            general registers kept but EAX.
;
; A CALLED ROUTINE MAY NOT JUMP TO i21_fail: that ends with the RET to
; the dispatcher, and from in here the RET would land in the caller.
; So the error comes back in AX, and the handler does the jumping.
;---------------------------------------------------------------------
net_send:
        call    net_fire
        jc      nsd_general
        cmp     dword ptr [net_req+NR_STATUS],0
        jne     nsd_status
        ret                                     ; (a CMP with 0 leaves CF clear)
nsd_general:
        mov     ax,ERR_GENERAL                  ; CF still set
        ret
nsd_status:
        mov     ax,word ptr [net_req+NR_STATUS]
        stc
        ret

;---------------------------------------------------------------------
; net_newsft - send the open waiting in net_req and give the file the
;              server opened a new SFT entry: flags, the driver's
;              handle, size, drive and time filled, position 0.  ->
;              ESI = the entry and [net_tmph] = its handle; or CF and
;              AX = the error.  The caller fills SFT_MODE and SFT_SHARE.
;              EBX lost.
;
; A FILE OF 4GB OR MORE IS HELD AS THE KERNEL HOLDS AN exFAT ONE (EXFAT.INC,
; the entry fill and xv_sftbind): its size here is FFFFFFFFh, and it opens
; for reading only - for writing, or reading and writing, it is 5, "access
; denied", as the read-only file the driver lists it as (SMBFS dos_attr).
; A handle keeps the size and the position in 32 bits.  Until 2026-12-12
; such a file opened with its size less 4GB, and for writing: a program
; that went to the end to add to it wrote into the middle of it.  An open
; that empties a file comes back with a size of 0, and the driver will not
; empty one this big (SMBFS do_open).  MOUNT's images on a share do not
; come here: IMAGE.INC opens them through the driver itself, at 64-bit
; offsets, and keeps their whole size.
;---------------------------------------------------------------------
net_newsft:
        push    dword ptr [net_req+NR_COUNT]    ; the open mode asked for
        call    net_send
        pop     ebx                             ; (POP keeps CF)
        jc      nns_out
        cmp     dword ptr [net_req+NR_SIZEHI],0
        je      nns_sized
        test    bl,3                            ; the access: 0 reading only
        jnz     nns_big
        mov     dword ptr [net_req+NR_SIZELO],0FFFFFFFFh
nns_sized:
        call    sft_new                         ; -> AX = handle, ESI = entry
        jc      nns_full
        mov     [net_tmph],ax
        mov     dword ptr [esi+SFT_FLAGS],SFTF_INUSE OR SFTF_NET
        mov     eax,[net_req+NR_HANDLE]
        mov     [esi+SFT_CLUSTER],eax            ; the driver's open-file handle
        mov     eax,[net_req+NR_SIZELO]
        mov     [esi+SFT_SIZE],eax
        mov     dword ptr [esi+SFT_POS],0
        mov     dword ptr [esi+SFT_CURCLUS],0
        mov     dword ptr [esi+SFT_DIRENT],0
        mov     eax,[net_req+NR_DRIVE]
        mov     [esi+SFT_DRIVE],eax
        mov     eax,[net_req+NR_TIMEDATE]
        mov     [esi+SFT_TIME],eax
        clc
nns_out:
        ret
        ; THE SERVER HAS THE FILE OPEN BY NOW, and with no entry here
        ; nothing would ever close it: the driver keeps sixteen open files
        ; a share, so a program that opened until "too many open files"
        ; lost one of the sixteen each time, until nothing on the share
        ; would open at all (until 2026-11-30).  It goes back at once -
        ; and so does a file of 4GB or more asked for writing.
nns_big:
        mov     ebx,ERR_ACCESS
        jmp     short nns_back
nns_full:
        mov     ebx,ERR_NOHANDLES
nns_back:
        push    ebx                             ; the answer
        push    dword ptr [net_req+NR_HANDLE]
        mov     eax,[net_req+NR_DRIVE]
        mov     ebx,REDIR_CLOSE
        call    net_req_begin                   ; AL = drive
        pop     dword ptr [net_req+NR_HANDLE]
        call    net_fire                        ; best effort
        pop     eax                             ; AX = the answer
        stc
        ret

;---------------------------------------------------------------------
; net_rw - EBX = REDIR_READ or REDIR_WRITE, ESI -> the SFT entry: ECX
;          bytes at EDI (a flat address), from or to the entry's
;          position.  -> EAX = the count the driver gives, never more
;          than was sent; or CF and AX = the error.  The position is
;          the caller's to move (net_wrote for a write).  ESI, ECX and
;          EDI kept, EDX lost.  3Fh and 40h come here (net_read,
;          net_write), and the console calls' standard input and output
;          (INT21.INC, std_in and std_write).
;
; NO FURTHER THAN FFFFFFFFh, the size a file of 4GB or more is given
; (net_newsft), as an exFAT file's reads stop at that size.  The position
; is 32 bits, and until 2026-12-12 a read that ended at 4GB left it at 0:
; the next read of a 4GB or 5GB file began again at its first byte, so a
; COPY of one read on until the destination was full.  The count is cut
; to what lies below FFFFFFFFh: there a read answers 0, the end of the
; file, and a write 0, a full disk - and nothing is sent, because a write
; of nothing would cut the file there (net_write).
;---------------------------------------------------------------------
net_rw:
        mov     eax,[esi+SFT_DRIVE]
        call    net_req_begin                   ; AL = drive (NR_POSHI 0)
        mov     eax,[esi+SFT_CLUSTER]
        mov     [net_req+NR_HANDLE],eax
        mov     edx,[esi+SFT_POS]
        mov     [net_req+NR_POSLO],edx
        mov     eax,ecx
        not     edx                             ; EDX = the bytes below FFFFFFFFh
        cmp     eax,edx
        jbe     nrw_fits
        mov     eax,edx
        or      eax,eax
        jz      nrw_out                         ; none: 0 moved (OR clears CF)
nrw_fits:
        mov     [net_req+NR_COUNT],eax
        mov     [net_req+NR_BUFPTR],edi
        call    net_send
        jc      nrw_out
        mov     eax,[net_req+NR_RESULT]
        cmp     eax,[net_req+NR_COUNT]          ; never more than was asked
        jbe     nrw_sent
        mov     eax,[net_req+NR_COUNT]
nrw_sent:
        ; AND 59h SAYS 0, class and action 0, its locus kept, as Windows
        ; for Workgroups' redirector leaves a read or a write that worked
        ; (measured in its box, RM66.TXT round 6, R6.3: 3Fh, 40h, a 40h
        ; of nothing, FCB 14h, 21h and 22h; err_classify).  It kept the
        ; error before until 2026-12-24 (AFTER-REVIEW item 65 RN27).
        mov     word ptr [last_err],0
        mov     byte ptr [err_onnet],0
        clc                                     ; (a short answer left CF set)
nrw_out:
        ret

;---------------------------------------------------------------------
; net_wrote - ESI -> a net handle's SFT entry that net_rw wrote EAX of
;             ECX bytes to.  The position moves on by EAX.  A write
;             past the old size grows the file, and a write of nothing
;             (ECX 0) leaves it ending at the position, cut or stretched:
;             the driver told the server so (until 2026-11-30 the size
;             here stayed).  A write that moved no byte of the ones
;             asked - the server's disk full, or FFFFFFFFh (net_rw) -
;             grows nothing, wherever the position stands.  EDX lost.
;
; AND THE FILE IS A WRITTEN ONE (SFTF_NETWR): its closes date it by the
; clock (net_close, net_stamp), a 5701h before the write forgotten, as
; WfW's redirector dates a written file (measured, SFT36.TXT N2: write,
; 5701h, write, and the CLOSE sends the clock), and 4400h no longer says
; "not written" (SFTF_DIRTY, until a 68h: 000Ah, then 004Ah for K:).
;---------------------------------------------------------------------
net_wrote:
        or      dword ptr [esi+SFT_FLAGS],SFTF_NETWR OR SFTF_DIRTY
        and     dword ptr [esi+SFT_FLAGS],NOT SFTF_SETDT
        add     [esi+SFT_POS],eax
        mov     edx,[esi+SFT_POS]
        jecxz   nwd_size
        or      eax,eax
        jz      nwd_out
        cmp     edx,[esi+SFT_SIZE]
        jbe     nwd_out
nwd_size:
        mov     [esi+SFT_SIZE],edx
nwd_out:
        ret

;=====================================================================
; net_open - 3Dh on a net drive.  AL = the net drive; the path is at
;            F_EDX and the open mode is in F_EAX's low byte.  Fills a
;            new SFT and answers the handle, or fails.
;=====================================================================
net_open:
        mov     ebx,REDIR_OPEN
        call    net_req_begin                   ; AL = drive
        mov     esi,[ebp+F_EDX]
        call    net_setpath
        movzx   eax,byte ptr [ebp+F_EAX]        ; the access (0 read 1 write
        and     eax,OM_SHARE OR 3               ; 2 both) and the sharing:
        mov     [net_req+NR_COUNT],eax         ; the server keeps it (net_share).
                                                ; NR_SPARE stays 0: 3Dh opens
                                                ; an existing file, never creates
        call    net_newsft                      ; -> ESI = the entry
        jc      nop_why
        movzx   eax,byte ptr [ebp+F_EAX]
        and     eax,3
        mov     [esi+SFT_MODE],eax
        movzx   eax,byte ptr [ebp+F_EAX]
        mov     [esi+SFT_SHARE],eax
net_tellh:                                      ; the new handle is the answer
        movzx   eax,word ptr [net_tmph]
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
nop_why:                                        ; refused: Retry opens again
        call    net_share
        je      net_open
        jmp     net_fail

;=====================================================================
; net_create - 3Ch/5Bh create on a net drive.  AL = the net drive; the
;              path is at F_EDX and the attributes in F_ECX.  Creates
;              (or truncates) the file on the server and hands back a
;              read/write handle.
;=====================================================================
net_create:
        mov     ebx,REDIR_OPEN
        call    net_req_begin                   ; AL = drive
        mov     esi,[ebp+F_EDX]
        call    net_setpath
        mov     dword ptr [net_req+NR_COUNT],OM_COMPAT OR OM_RDWR
        call    net_crattr
        mov     dword ptr [net_req+NR_SPARE],NR_OVERWRITEIF
        cmp     byte ptr [create_new],0          ; 5Bh: a new file or nothing -
        je      ncr_fire                         ; until 2026-11-26 it emptied
        mov     dword ptr [net_req+NR_SPARE],NR_CREATENEW ; the old one
ncr_fire:
        call    net_newsft                      ; -> ESI = the entry
        jc      ncr_why
        mov     dword ptr [esi+SFT_MODE],2
        mov     dword ptr [esi+SFT_SHARE],0
        jmp     net_tellh
ncr_why:                                        ; refused: Retry makes it again
        call    net_share
        je      net_create
        jmp     net_fail

;--- net_crattr - a create's attributes (F_ECX) into NR_ATTR: read-only,
;--- hidden, system and archive, which the server gives a file it makes,
;--- as Microsoft's redirector sends them (WfW 3.11, measured
;--- 2026-12-13: 01h, 02h and 21h came back as given).  Until then a file
;--- made read-only on a share was a plain one.  EAX lost.
net_crattr:
        mov     eax,[ebp+F_ECX]
        and     eax,27h
        mov     [net_req+NR_ATTR],eax
        ret

;=====================================================================
; net_lopen - 716Ch (LFN open/create) on a net drive.  AL = the net
;             drive; F_ESI = path, F_EBX = access mode, F_EDX = action
;             (bit 0 open existing, bit 1 truncate, bit 4 create).  The
;             action becomes an SMB disposition, all five of them since
;             2026-11-26 (truncate-only and create-only had been made
;             or opened anyway); CX comes back 1 opened, 2 created or 3
;             emptied, as the server says it did (REDIR.H).
;=====================================================================
net_lopen:
        mov     ebx,REDIR_OPEN
        call    net_req_begin                   ; AL = drive
        mov     esi,[ebp+F_ESI]
        call    net_setpath
        movzx   eax,byte ptr [ebp+F_EBX]
        and     eax,OM_SHARE OR 3
        mov     [net_req+NR_COUNT],eax           ; access and sharing (net_open)
        call    net_crattr                       ; CX, for a file it makes
        mov     dword ptr [net_req+NR_SPARE],NR_OPEN    ; 01h
        movzx   edx,byte ptr [ebp+F_EDX]
        test    dl,2
        jz      nlo_t1
        mov     dword ptr [net_req+NR_SPARE],NR_OVERWRITE ; 02h: empty one
        test    dl,10h                                    ; that is there
        jz      nlo_fire
        mov     dword ptr [net_req+NR_SPARE],NR_OVERWRITEIF ; 12h: or make it
        jmp     short nlo_fire
nlo_t1:
        test    dl,10h
        jz      nlo_fire
        mov     dword ptr [net_req+NR_SPARE],NR_CREATENEW ; 10h: only a new one
        test    dl,1
        jz      nlo_fire
        mov     dword ptr [net_req+NR_SPARE],NR_OPENIF  ; 11h: open or make it
nlo_fire:
        call    net_newsft                      ; -> ESI = the entry
        jc      nlo_why
        movzx   eax,byte ptr [ebp+F_EBX]
        and     eax,3
        mov     [esi+SFT_MODE],eax
        mov     dword ptr [esi+SFT_SHARE],0
        mov     word ptr [ebp+F_ECX],1          ; opened
        mov     eax,[net_req+NR_RESULT]         ; what the server did
        dec     eax
        cmp     eax,3                           ; 1 to 3: say that
        jae     nlo_guess
        inc     eax
        mov     word ptr [ebp+F_ECX],ax
        jmp     short nlo_done
nlo_guess:                                      ; it did not say: a guess
        cmp     dword ptr [net_req+NR_SPARE],NR_OPEN
        je      nlo_done
        mov     word ptr [ebp+F_ECX],2          ; created
nlo_done:
        jmp     net_tellh
nlo_why:                                        ; refused: Retry opens again
        call    net_share
        je      net_lopen
        jmp     net_fail

;=====================================================================
; net_read - 3Fh on a net handle.  ESI -> the SFT entry (SFTF_NET).
;            The destination (F_EDX) has already been bounds-checked by
;            3Fh, the count is F_ECX.  Answers F_EAX = bytes delivered.
;=====================================================================
net_read:
        mov     ebx,REDIR_READ
        mov     ecx,[ebp+F_ECX]
        mov     edi,[ebp+F_EDX]
        call    net_rw                          ; -> EAX = bytes read
        jc      nrd_fail
        add     [esi+SFT_POS],eax
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
        ; A HANDLE WHOSE SERVER IS GONE (54) is the critical error "not
        ; ready", reading, Retry and Fail, as MS-DOS 6.22 raises it under
        ; Microsoft's redirector (net_crit): Retry reads again, Fail ends
        ; the call with 5 and 59h says 83.  Any other refusal is the
        ; call's code at once.
nrd_fail:
        cmp     ax,ERR_LOCKVIOL                 ; LCK: a lock in the way
        jne     nrd_gone
        call    net_lockq
        je      net_read
        jmp     net_fail                        ; 33 or 83: the call's 5
nrd_gone:
        cmp     ax,ERR_NETBUSY
        jne     net_fail
        call    nrw_crit
        je      net_read
        jmp     net_fail                        ; AX = 83: the call's 5

;---------------------------------------------------------------------
; nrw_crit - ESI -> a net handle's SFT entry whose server is gone (a
;            3Fh's or a 40h's).  net_crit for its drive, with AH = 18h:
;            "reading", Retry and Fail - for a write too, which is what
;            MS-DOS 6.22 asks under Microsoft's redirector for a 40h it
;            cannot deliver, of 16K or of nothing (KERN3.TXT, measured).
;            -> ZF for Retry; NZ and AX = ERR_FAIL24 for Fail.  ESI kept.
;
; NO QUESTION AT THE CLOSE.  MS-DOS asks one there (AH = 08h, Fail ->
; 6) only for bytes its redirector kept back from a short 40h and could
; not deliver; this redirector keeps none back - every 40h reaches the
; server or fails, and asks, at once - so a close, as MS-DOS's after a
; 40h that failed, has nothing to ask about.
;---------------------------------------------------------------------
nrw_crit:
        mov     al,byte ptr [esi+SFT_DRIVE]
        mov     ah,CE_FAIL_OK OR CE_RETRY_OK
        call    net_crit
        cmp     al,CERR_RETRY
        je      nrc_out
        mov     ax,ERR_FAIL24                   ; (MOV keeps the NZ)
nrc_out:
        ret

;=====================================================================
; net_write - 40h on a net handle.  ESI -> the SFT entry.  The source
;             (F_EDX) has been bounds-checked by 40h, the count F_ECX.
;             A zero count cuts (or stretches) the file at the position:
;             the driver tells the server, and the size here follows.
;             Answers F_EAX = bytes written.
;=====================================================================
net_write:
        mov     ebx,REDIR_WRITE
        mov     ecx,[ebp+F_ECX]
        mov     edi,[ebp+F_EDX]
        call    net_rw                          ; -> EAX = bytes written
        jc      nwr_fail
        call    net_wrote                       ; the position and the size
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
        ; a handle whose server is gone: the question, as for a read
        ; (nrw_crit); Retry writes again, Fail is 5 and 59h 83
nwr_fail:
        cmp     ax,ERR_LOCKVIOL                 ; LCK: a lock in the way
        jne     nwr_gone
        call    net_lockq
        je      net_write
        jmp     net_fail
nwr_gone:
        cmp     ax,ERR_NETBUSY
        jne     net_fail
        call    nrw_crit
        je      net_write
        jmp     net_fail

;=====================================================================
; net_close - CLOSE a net handle on the server and free the SFT entry.
;             ESI -> the SFT entry.  Called from 3Eh and from sft_close
;             (process termination).  Preserves the general registers;
;             the entry is freed (SFT_FLAGS = 0) either way.  CF when the
;             driver says the close failed: SMBFS's 59 for a file whose
;             writes or locks it kept were lost (OP56) - sft_close's
;             refusal, which 3Eh answers 6, as for a disk that refuses
;             (sc_body).  It said "done" whatever the driver answered.
;=====================================================================
net_close:
        pushad
        mov     byte ptr [net_cl_bad],0
        call    net_stamp                       ; written: the clock's time
        call    net_twin                        ; -> EDI, another copy
        jnc     ncl_shared
        mov     ebx,REDIR_CLOSE
        mov     eax,[esi+SFT_DRIVE]
        mov     [net_cl_esi],esi
        call    net_req_begin
        mov     esi,[net_cl_esi]
        mov     eax,[esi+SFT_CLUSTER]
        mov     [net_req+NR_HANDLE],eax
        ; 5701h dated it (fn57 sets SFTF_SETDT): the date goes with the
        ; close, or the server keeps the time of the last write.  AND A
        ; WRITTEN FILE'S, the clock's at this close (net_stamp), as WfW's
        ; CLOSE carries it (measured, DUPDT.TXT N2, SFT36.TXT); this sent
        ; none until 2026-12-21, and the server kept the last write's.
        test    dword ptr [esi+SFT_FLAGS],SFTF_SETDT OR SFTF_NETWR
        jz      ncl_send
        movzx   eax,word ptr [esi+SFT_DATE]
        shl     eax,16
        mov     ax,word ptr [esi+SFT_TIME]
        mov     [net_req+NR_TIMEDATE],eax
ncl_send:
        call    net_fire
        mov     esi,[net_cl_esi]
        jc      ncl_free                        ; no driver: nothing to say
        cmp     dword ptr [net_req+NR_STATUS],0
        je      ncl_free
        mov     byte ptr [net_cl_bad],1
ncl_free:
        ; ITS LOCKS GO WITH IT, as sft_close lets a disk file's go
        ; (share_release).  A share's 5Ch locks are kept here too
        ; (share_lock), and until 2026-12-20 they outlived the entry: a
        ; child's lock on a file it opened stayed after its end, and the
        ; range was refused (21h) to everyone until the slot was reused.
        call    share_release
        mov     dword ptr [esi+SFT_FLAGS],0
        popad
        cmp     byte ptr [net_cl_bad],0
        jne     ncl_bad
        ret                                     ; (CMP equal: CF clear)
ncl_bad:
        stc
        ret
        ; ANOTHER COPY OF THE ENTRY KEEPS THE FILE OPEN ON THE SERVER.  45h
        ; and 46h copy an entry, the server's handle with it (INT21.INC,
        ; fn45), and CMD.EXE's "> K:\X.TXT" closes the handle it opened as
        ; soon as 46h has made a copy of it handle 1 (CMD\REDIR.INC).
        ; Until 2026-12-12 that close closed the file on the server under
        ; handle 1: ECHO's bytes went nowhere, and the driver was free to
        ; give the same handle to the next file opened.  The last copy to
        ; close closes the file, with a date 5701h gave this one - or,
        ; written through this one, the clock's at its close (net_stamp),
        ; which 5700h through the other gives from now on, as WfW's does
        ; (SFT36.TXT N4).
ncl_shared:
        test    dword ptr [esi+SFT_FLAGS],SFTF_SETDT
        jnz     ncl_setdt
        test    dword ptr [esi+SFT_FLAGS],SFTF_NETWR
        jz      ncl_free
        or      dword ptr [edi+SFT_FLAGS],SFTF_NETWR OR SFTF_DIRTY
        and     dword ptr [edi+SFT_FLAGS],NOT SFTF_SETDT
        jmp     short ncl_date
ncl_setdt:
        or      dword ptr [edi+SFT_FLAGS],SFTF_SETDT
ncl_date:
        mov     ax,word ptr [esi+SFT_DATE]
        mov     word ptr [edi+SFT_DATE],ax
        mov     ax,word ptr [esi+SFT_TIME]
        mov     word ptr [edi+SFT_TIME],ax
        jmp     short ncl_free

;---------------------------------------------------------------------
; net_twin - ESI -> a net handle's SFT entry.  CF clear and EDI -> another
;            entry in use for the same file on the server (the same drive
;            and the driver's same handle: a 45h's or a 46h's copy); CF
;            set when there is none.  EAX and ECX kept.
;---------------------------------------------------------------------
net_twin:
        push    eax
        push    ecx
        mov     edi,OFFSET sft_tbl
        mov     ecx,MAX_HANDLES
ntw_each:
        cmp     edi,esi
        je      ntw_next
        mov     eax,[edi+SFT_FLAGS]
        and     eax,SFTF_INUSE OR SFTF_NET
        cmp     eax,SFTF_INUSE OR SFTF_NET
        jne     ntw_next
        mov     eax,[edi+SFT_DRIVE]
        cmp     eax,[esi+SFT_DRIVE]
        jne     ntw_next
        mov     eax,[edi+SFT_CLUSTER]
        cmp     eax,[esi+SFT_CLUSTER]
        je      ntw_found                       ; (JE: CF clear)
ntw_next:
        add     edi,SFT_LEN
        loop    ntw_each
        stc
ntw_found:
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; net_stamp - ESI -> a net handle's SFT entry at a close, a copy's or the
;             last.  Written (SFTF_NETWR) and no 5701h date after the
;             write (SFTF_SETDT): SFT_TIME and SFT_DATE become the
;             clock's, as WfW's redirector dates the entry at each close
;             of a written file - 5700h through the original after a 45h
;             copy that wrote has closed gives that close's time
;             (measured, DUPDT.TXT N4).  net_close and a DOS program's
;             copy (JFT.INC, jft_release) call it.  All registers kept.
;---------------------------------------------------------------------
net_stamp:
        test    dword ptr [esi+SFT_FLAGS],SFTF_NETWR
        jz      nst_out
        test    dword ptr [esi+SFT_FLAGS],SFTF_SETDT
        jnz     nst_out
        push    eax
        call    get_dostime
        mov     word ptr [esi+SFT_TIME],ax
        call    get_dosdate
        mov     word ptr [esi+SFT_DATE],ax
        pop     eax
nst_out:
        ret

;=====================================================================
; net_commit - 68h on a net handle (sc_body).  ESI -> the SFT entry.
;              REDIR_COMMIT: what the driver keeps of the file goes to the
;              server, and the server is asked to put the file on its
;              disk.  CF when the driver says a write it kept was lost
;              (SMBFS's 59), which 68h answers 6, as for a disk that
;              refuses.  Preserves the general registers.
;
; AS WfW's REDIRECTOR DOES AT 68h (measured, OP56 M1.11, D1): the bytes
; it gathered go out, then an SMB FLUSH.  This sent nothing, and a 68h
; on a share said "done" with the server's own cache unwritten.  A
; driver from before REDIR_COMMIT answers ERR_FUNC (CF): nothing it
; keeps, and the commit is done.
;=====================================================================
net_commit:
        pushad
        mov     eax,[esi+SFT_DRIVE]
        mov     ebx,REDIR_COMMIT
        mov     edx,[esi+SFT_CLUSTER]           ; the driver's handle
        call    net_req_begin                   ; AL = the drive
        mov     [net_req+NR_HANDLE],edx
        call    net_fire
        jc      ncm_ok                          ; an old driver, or none
        cmp     dword ptr [net_req+NR_STATUS],0
        jne     ncm_bad
ncm_ok:
        popad
        clc
        ret
ncm_bad:
        popad
        stc
        ret

;---------------------------------------------------------------------
; net_commitall - 0Dh's and dos_commit's share of it: every write the
;                 redirector keeps goes to its server (REDIR_COMMIT,
;                 handle 0).  net_parkall: the same before a park (NR_SPARE
;                 1), and the closes it holds go too, while the network
;                 can still carry them (PARK.INC park_run, OP56).  The
;                 driver's answer is not looked at.  All registers kept.
;---------------------------------------------------------------------
net_parkall:
        push    edx
        mov     edx,1
        jmp     short nca_go
net_commitall:
        push    edx
        xor     edx,edx
nca_go:
        pushad
        mov     ebx,REDIR_COMMIT
        mov     al,0FFh                         ; no drive's
        call    net_req_begin
        mov     [net_req+NR_SPARE],edx          ; (NR_HANDLE 0: every file)
        call    net_fire
        popad
        pop     edx
        ret

;=====================================================================
; net_find - 4Eh on a net drive.  AL = the net drive.  The DTA is set
;            (4Eh checked dta_ok); the path is at F_EDX and the search
;            attributes in F_ECX.  Lists the directory through the
;            driver and fills the DTA with the first match.
;=====================================================================
net_find:
        mov     [net_fdrv],al
        mov     esi,[ebp+F_EDX]
        call    find_dev                ; a device's name: found, in any
        jnc     nfi_dev                 ; directory, as Microsoft's
                                        ; redirector answers it (find_dev)
nfi_again:
        mov     al,[net_fdrv]
        mov     ebx,REDIR_FINDFIRST
        call    net_req_begin                   ; AL = drive
        mov     esi,[ebp+F_EDX]
        call    net_setpath
        movzx   eax,byte ptr [ebp+F_ECX]
        or      al,SRCH_FILTER                  ; a directory search, as fn4E's
        mov     [net_req+NR_ATTR],eax          ; own path marks it (hidden and
                                                ; system stay out unless asked)
        call    net_fire
        jc      net_err_general
        cmp     dword ptr [net_req+NR_STATUS],0
        jne     nf_status
        call    net_fill_dta
        jmp     i21_okw0                        ; AX = 0, as on a disk (f4E_found)
nf_status:
        ; "Nothing matched" is the driver's ERR_NOFILE and 4Eh's
        ; ERR_NOMORE, as fn4E says it on a local drive.  714Eh shares
        ; the driver's answer and keeps the 2 (nlf_nomatch).
        cmp     dword ptr [net_req+NR_STATUS],ERR_NOFILE
        je      nf_none
        ; A LISTING THAT BROKE OFF is the critical error (net_crit): a
        ; Retry lists again; a Fail ends the call with its own code,
        ; 18, and 59h says 83.
        cmp     dword ptr [net_req+NR_STATUS],ERR_NOTRDY
        jne     net_err_status
        mov     al,[net_fdrv]
        mov     ah,CE_FAIL_OK OR CE_RETRY_OK    ; reading
        call    net_crit
        cmp     al,CERR_RETRY
        je      nfi_again
        jmp     net_err_status
nf_none:
        mov     ax,ERR_NOMORE
        jmp     i21_failn
        ; a listing id no find has: the 4Fh after it is the driver's "no
        ; more" (a new find ran), 18
nfi_dev:
        mov     edi,[dta_ptr]
        mov     al,[net_fdrv]
        mov     [edi],al
        mov     word ptr [edi+0Dh],0FFFFh
        mov     dword ptr [edi+0Fh],0FFFFFFFFh
        call    find_devfill
        jmp     i21_okw0

;=====================================================================
; net_findnext - 4Fh on a net drive.  AL = the net drive, EDI = the
;                DTA, which holds the listing id and the next index.
;=====================================================================
net_findnext:
        mov     ebx,REDIR_FINDNEXT
        call    net_req_begin                   ; AL = drive
        mov     edi,[dta_ptr]
        movzx   eax,word ptr [edi+0Dh]          ; the next index
        mov     [net_req+NR_COUNT],eax
        mov     eax,[edi+0Fh]                   ; the listing id
        mov     [net_req+NR_GEN],eax
        call    net_fire
        jc      net_err_general
        cmp     dword ptr [net_req+NR_STATUS],0
        jne     net_findnext_none
        call    net_fill_dta
        jmp     i21_okw0                        ; AX = 0 (f4E_found)
net_findnext_none:
        ; The end of the listing is 18, whichever of 2 and 18 the driver
        ; calls it; anything else is 18 to the caller as well (4Fh has no
        ; other code) and itself to 59h (net_fail).
        mov     ax,word ptr [net_req+NR_STATUS]
        cmp     ax,ERR_NOFILE
        jne     net_fail
        mov     ax,ERR_NOMORE
        jmp     i21_failn

;---------------------------------------------------------------------
; net_fill_dta - copy the entry the driver returned in net_req into the
;                caller's DTA, in the classic 4Eh/4Fh layout, and store
;                the continuation (drive, listing id, next index) in the
;                record's reserved bytes.  Preserves the general
;                registers.
;---------------------------------------------------------------------
net_fill_dta:
        pushad
        mov     edi,[dta_ptr]
        mov     eax,[net_req+NR_DRIVE]         ; +00 : the drive (as classic)
        mov     [edi],al
        mov     eax,[net_req+NR_GEN]           ; +0F : the listing id
        mov     [edi+0Fh],eax
        mov     eax,[net_req+NR_COUNT]         ; +0D : the next index
        mov     [edi+0Dh],ax
        mov     eax,[net_req+NR_ATTR]          ; +15 : attributes
        mov     [edi+15h],al
        mov     eax,[net_req+NR_TIMEDATE]      ; +16 : time, +18 : date
        mov     [edi+16h],ax
        shr     eax,16
        mov     [edi+18h],ax
        mov     eax,[net_req+NR_SIZELO]        ; +1A : size
        mov     [edi+1Ah],eax
        add     edi,1Eh                         ; +1E : the 8.3 name, ASCIIZ
        mov     esi,OFFSET net_req + NR_NAME
        mov     ecx,13                          ; with the NUL: the record ends at +2A
        call    net_copyz
        popad
        ret

;=====================================================================
; net_lfn_find - 714Eh on a net drive.  AL = the net drive; the path is
;                at F_EDX, CL = allowable attrs, CH = required, and the
;                318-byte record goes to F_EDI (714E checked it).  The
;                driver lists the directory and matches the pattern; the
;                find is handle-based, so a find handle (the same table
;                4Eh's LFN find uses) carries the listing id and the
;                resume index.  Answers the handle in AX.
;
; CL AND CH AS ON A DISK (fn714E's attribute gate): the driver is given
; CL, and keeps out what has bits CL does not allow - a directory among
; them - and an entry without every bit of CH is passed over here
; (net_lfn_want).  Until 2026-12-12 a directory was allowed whatever CL
; said and CH was not looked at, so on a share a search for files gave
; directories too: DELTREE took each one for a file ("Error 2 deleting
; K:\X", "Access denied - K:\" for "..") and left the tree in place.
;=====================================================================
net_lfn_find:
        mov     [net_lfndrv],al
        mov     ebx,[find_tblp]                 ; a free handle
        or      ebx,ebx
        jz      nlf_nohandles
        xor     ecx,ecx
nlf_slot:
        cmp     byte ptr [ebx+FH_INUSE],0
        je      nlf_have
        add     ebx,FH_SIZE
        inc     ecx
        cmp     ecx,FIND_MAX
        jb      nlf_slot
nlf_nohandles:
        jmp     i21_enohandles
nlf_have:
        mov     [net_fh],ebx
        mov     [net_fhidx],ecx
        mov     eax,[cur_own]
        mov     [ebx+FH_OWNER],eax
        mov     al,[net_lfndrv]
        mov     [ebx+FH_DRIVE],al
        mov     al,[ebp+F_ECX+1]                ; CH = required attributes
        mov     [ebx+FH_REQ],al
        test    byte ptr [ebp+F_ECX+1],NOT 40h ; a device's name, as 4Eh
        jnz     nlf_again                       ; finds it (net_find, and
        mov     esi,[ebp+F_EDX]                 ; fn714E's f7e_dev)
        call    find_dev
        jnc     nlf_dev

nlf_again:
        mov     al,[net_lfndrv]
        mov     ebx,REDIR_FINDFIRST
        call    net_req_begin
        mov     esi,[ebp+F_EDX]
        call    net_setpath
        movzx   eax,byte ptr [ebp+F_ECX]        ; CL = allowable attributes
        or      al,SRCH_FILTER                  ; a directory search
        mov     [net_req+NR_ATTR],eax
        mov     dword ptr [net_req+NR_SPARE],1  ; long names, matched and back
        call    net_fire
        jc      nlf_general
        cmp     dword ptr [net_req+NR_STATUS],0
        jne     nlf_nomatch
        mov     ebx,[net_fh]
        mov     eax,[net_req+NR_GEN]
        mov     [ebx+FH_DIR],eax                ; the listing id
        mov     eax,[net_req+NR_COUNT]
        mov     [ebx+FH_NEXT],eax               ; the resume index
        mov     byte ptr [ebx+FH_INUSE],1
        call    net_lfn_want                    ; CH's bits, or the next
        jc      nlf_noreq                       ; one that has them
        call    net_lfn_fill
        mov     eax,[net_fhidx]
        mov     word ptr [ebp+F_EAX],ax
        mov     word ptr [ebp+F_ECX],0
        jmp     i21_ok
nlf_nomatch:
        ; a listing that broke off: the critical error, as for 4Eh
        ; (net_crit).  Then the call answers as 4Eh does (net_fail):
        ; nothing matched keeps the driver's 2 and a directory that is
        ; not there its 3, as before; after a Fail, or with the server
        ; gone, 18.
        cmp     dword ptr [net_req+NR_STATUS],ERR_NOTRDY
        jne     nlf_code
        mov     al,[net_lfndrv]
        mov     ah,CE_FAIL_OK OR CE_RETRY_OK    ; reading
        call    net_crit
        cmp     al,CERR_RETRY
        je      nlf_again
nlf_code:
        mov     ax,word ptr [net_req+NR_STATUS]
        jmp     net_fail
nlf_general:
        mov     ax,ERR_GENERAL
        jmp     net_fail
nlf_noreq:
        ; none with CH's bits: the handle goes back, and the end of the
        ; listing is "nothing matched", 2, as on a disk (f71_nomore)
        mov     ebx,[net_fh]
        mov     byte ptr [ebx+FH_INUSE],0
        jmp     net_fail
nlf_dev:
        mov     ebx,[net_fh]
        mov     dword ptr [ebx+FH_DIR],0FFFFFFFFh       ; no find's listing id:
        mov     dword ptr [ebx+FH_NEXT],0FFFFFFFFh      ; 714Fh is 18 (nfi_dev)
        mov     byte ptr [ebx+FH_INUSE],1
        call    lfn_devrec
        mov     eax,[net_fhidx]
        mov     word ptr [ebp+F_EAX],ax
        mov     word ptr [ebp+F_ECX],0
        jmp     i21_ok

;=====================================================================
; net_lfn_next - 714Fh on a net find handle.  EBX -> the handle entry,
;                AL = its (net) drive.  The record goes to F_EDI.
;=====================================================================
net_lfn_next:
        mov     [net_fh],ebx
        call    net_lfn_step                    ; the next entry...
        jc      nln_fail
        call    net_lfn_want                    ; ...that has CH's bits
        jc      nln_fail
        call    net_lfn_fill
        jmp     i21_ok
        ; 18 to the caller whatever stopped it, as 4Fh (net_findnext_none):
        ; the end of the listing, or the driver's own reason, which 59h
        ; keeps (net_fail)
nln_fail:
        cmp     ax,ERR_NOFILE
        jne     net_fail
        mov     ax,ERR_NOMORE
        jmp     i21_failn

;---------------------------------------------------------------------
; net_lfn_step - the next entry of the find whose handle entry is at
;                [net_fh], into net_req, and the handle's resume index
;                moved past it.  CF with AX = the error when there is
;                none: the driver's (2 at the end) or 31.  EBX is used.
;---------------------------------------------------------------------
net_lfn_step:
        mov     ebx,[net_fh]
        mov     al,[ebx+FH_DRIVE]
        mov     ebx,REDIR_FINDNEXT
        call    net_req_begin                   ; AL = drive
        mov     ebx,[net_fh]
        mov     eax,[ebx+FH_NEXT]
        mov     [net_req+NR_COUNT],eax
        mov     eax,[ebx+FH_DIR]                ; the listing id
        mov     [net_req+NR_GEN],eax
        call    net_fire
        jc      nls_general
        cmp     dword ptr [net_req+NR_STATUS],0
        jne     nls_status
        mov     eax,[net_req+NR_COUNT]
        mov     [ebx+FH_NEXT],eax
        clc
        ret
nls_general:
        mov     ax,ERR_GENERAL
        stc
        ret
nls_status:
        mov     ax,word ptr [net_req+NR_STATUS]
        stc
        ret

;---------------------------------------------------------------------
; net_lfn_want - the entry in net_req, if it has every attribute bit
;                the find's CH asked for (FH_REQ of the handle entry at
;                [net_fh]); otherwise the next one that has them.  CF
;                and AX as net_lfn_step when none is left.  EBX is used.
;---------------------------------------------------------------------
net_lfn_want:
        mov     ebx,[net_fh]
        mov     al,byte ptr [net_req+NR_ATTR]
        mov     ah,[ebx+FH_REQ]
        and     al,ah
        cmp     al,ah
        je      nlw_out                         ; (CF clear)
        call    net_lfn_step
        jnc     net_lfn_want
nlw_out:
        ret

;---------------------------------------------------------------------
; net_lfn_fill - fill the 318-byte LFN find record at F_EDI from the
;                entry the driver returned in net_req, in the same shape
;                714Eh's own fill uses (DOS attribute and DOS date/time).
;                The long name is the one the driver put in NR_PATH, the
;                8.3 one in NR_NAME.  Preserves the general registers.
;---------------------------------------------------------------------
net_lfn_fill:
        pushad
        mov     edi,[ebp+F_EDI]
        push    edi
        xor     eax,eax
        mov     ecx,79
        cld
        rep     stosd
        stosw                                   ; 79*4 + 2 = 318, zeroed
        pop     edi
        mov     eax,[net_req+NR_ATTR]
        mov     [edi],eax
        mov     eax,[net_req+NR_TIMEDATE]       ; (date << 16) | time
        mov     [edi+4],eax
        mov     [edi+0Ch],eax
        mov     [edi+14h],eax
        mov     eax,[net_req+NR_SIZELO]
        mov     [edi+20h],eax
        lea     esi,[net_req+NR_NAME]           ; 8.3 name at +130h
        push    edi
        add     edi,130h
        mov     ecx,14                          ; the short-name slot
        call    net_copyz
        pop     edi
        lea     esi,[net_req+NR_PATH]           ; long name at +2Ch: the
        cmp     byte ptr [esi],0                ; driver's, or the 8.3 one
        jne     nlf_long
        lea     esi,[net_req+NR_NAME]
nlf_long:
        add     edi,2Ch
        mov     ecx,LFN_MAX                     ; the record's 260 bytes
        call    net_copyz
        popad
        ret

;=====================================================================
; net_pathop - a path-only operation (delete, mkdir, rmdir) on a net
;              drive.  EBX = the REDIR_* op, AL = the net drive, the path
;              is at F_EDX.
;=====================================================================
net_pathop:
        call    net_req_begin                   ; EBX = op, AL = drive
        mov     esi,[ebp+F_EDX]
        call    net_setpath
        cmp     ebx,REDIR_DELETE
        je      net_heldfin
net_finish:                             ; the request goes, and its answer is the call's
        call    net_fire
        jc      net_err_general
        cmp     dword ptr [net_req+NR_STATUS],0
        jne     net_err_status
        jmp     i21_ok

;--- net_heldfin - net_finish for a delete or a rename: a file open
;--- elsewhere is asked about (net_held), and a Retry builds the request
;--- again from the caller's names.
net_heldfin:
        call    net_fire
        jc      net_err_general
        cmp     dword ptr [net_req+NR_STATUS],0
        je      i21_ok
        mov     ax,word ptr [net_req+NR_STATUS]
        call    net_held                        ; -> ZF, AL = the drive: Retry
        jne     net_fail
        cmp     dword ptr [net_req+NR_OP],REDIR_RENAME
        je      net_rename
        jmp     net_delete

net_delete:                                     ; AL = drive
        mov     ebx,REDIR_DELETE
        jmp     net_pathop
net_mkdir:
        mov     ebx,REDIR_MKDIR
        jmp     net_pathop
net_rmdir:
        mov     ebx,REDIR_RMDIR
        jmp     net_pathop

;=====================================================================
; net_rename - 56h on a net drive.  AL = the old name's net drive; the
;              old name is at F_EDX and the new one at F_EDI.  Both go
;              to the driver past their "X:" prefixes, the old in
;              NR_PATH and the new in NR_SHARE (REDIR.H gives the
;              MOUNT-only field to RENAME), as RMNET2.INC's 1111h does
;              for a DOS box.  56h used to take a net drive down the FAT
;              path, where every rename on a share was "file not found".
;              A new name on another drive is refused as on a disk: a
;              rename never copies.
;=====================================================================
net_rename:
        mov     dl,al                           ; the old name's drive
        mov     esi,[ebp+F_EDI]
        call    net_drive_num                   ; AL = the new name's, if a net one
        jc      nren_notsame
        cmp     al,dl
        jne     nren_notsame
        mov     ebx,REDIR_RENAME
        call    net_req_begin                   ; EBX = op, AL = drive
        mov     esi,[ebp+F_EDX]
        call    net_setpath                     ; the old name -> NR_PATH
        mov     esi,[ebp+F_EDI]
        mov     edi,OFFSET net_req + NR_SHARE   ; the new name -> NR_SHARE
        mov     ecx,NR_USER - NR_SHARE
        call    net_putpath
        jmp     net_heldfin
        ; THE NEW NAME ON ANOTHER DRIVE: 17 - unless that drive is not
        ; there at all, which is 3, as 56h answers it on a disk (its
        ; resolve_parent) and MS-DOS 6.22 does (RENDEL; it was 17 here).
nren_notsame:
        mov     esi,[ebp+F_EDI]
        mov     al,[cur_drive]
        cmp     byte ptr [esi+1],':'
        jne     nren_drv
        mov     al,[esi]
        or      al,20h
        sub     al,'a'
nren_drv:
        cmp     al,MAX_DRIVES
        jae     nren_nodrv
        call    drv_slot                        ; EBX -> the row, AL kept
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        jz      nren_nodrv
        mov     ax,ERR_NOTSAME
        jmp     i21_fail
nren_nodrv:
        mov     ax,ERR_NOPATH
        jmp     i21_fail

;=====================================================================
; net_info - 36h on a net drive.  AL = the net drive.  The server's
;            figures (net_size) as 32K clusters - 64 sectors of 512 -
;            in 36h's 16-bit registers, so a share over 2GB says 2GB,
;            as on MS-DOS 7; 7303h (net_f73) gives the whole figure.
;            A server that will not say gets 65,535 clusters, all free;
;            one that is gone, AX = FFFFh (ni_why).
;=====================================================================
net_info:
        call    net_size
        jc      ni_why
        mov     word ptr [ebp+F_EAX],64         ; sectors per cluster
        mov     word ptr [ebp+F_ECX],512        ; bytes per sector
        mov     eax,dword ptr [net_tsec]
        mov     edx,dword ptr [net_tsec+4]
        call    ni_clus
        mov     word ptr [ebp+F_EDX],ax         ; total clusters
        mov     eax,dword ptr [net_fsec]
        mov     edx,dword ptr [net_fsec+4]
        call    ni_clus
        mov     word ptr [ebp+F_EBX],ax         ; free clusters
        jmp     i21_ok
        ; A SERVER THAT IS GONE (54): AX = FFFFh, as for a drive that is
        ; not there, with 59h saying 54 - what MS-DOS 6.22 answers under
        ; Microsoft's redirector (KERN3.TXT, measured).  36h has no carry.
ni_why:
        cmp     dword ptr [net_req+NR_STATUS],ERR_NETBUSY
        jne     ni_guess
        mov     word ptr [ebp+F_EAX],0FFFFh
        mov     word ptr [last_err],ERR_NETBUSY
        mov     byte ptr [err_onnet],1
        call    err_live                ; at 2 (INT21.INC)
        jmp     i21_ok
ni_guess:
        mov     word ptr [ebp+F_EAX],64
        mov     word ptr [ebp+F_ECX],512
        mov     word ptr [ebp+F_EDX],0FFFFh
        mov     word ptr [ebp+F_EBX],0FFFFh
        jmp     i21_ok

; EDX:EAX = 512-byte sectors -> EAX = 32K clusters, at most 0FFFFh
ni_clus:
        shrd    eax,edx,6
        shr     edx,6
        or      edx,edx
        jnz     nic_full
        cmp     eax,0FFFFh
        jbe     nic_out
nic_full:
        mov     eax,0FFFFh
nic_out:
        ret

;---------------------------------------------------------------------
; net_f73 - 7303h's figures for a net drive.  AL = the drive.  Fills
;           f73_rec's sizes from the server (net_size): a cluster of
;           one sector, so clusters x sectors x bytes is the server's
;           own figure to the byte, and 512 bytes a sector - or larger
;           ones when the share's count of them would not fit in 32
;           bits, as on a share of more than 2TB.  CF
;           when the server would not say (f73_rec untouched).
;           Preserves the general registers.
;---------------------------------------------------------------------
net_f73:
        pushad
        call    net_size
        jc      nf73_fail
        mov     eax,dword ptr [net_tsec]
        mov     edx,dword ptr [net_tsec+4]
        mov     esi,dword ptr [net_fsec]
        mov     edi,dword ptr [net_fsec+4]
        mov     ebx,512                         ; EBX = bytes per sector
nf73_fit:
        mov     ecx,edx
        or      ecx,edi
        jz      nf73_fits                       ; both counts in 32 bits
        cmp     ebx,32768
        jae     nf73_full
        shl     ebx,1                           ; sectors twice the size,
        shrd    eax,edx,1                       ; half as many
        shr     edx,1
        shrd    esi,edi,1
        shr     edi,1
        jmp     short nf73_fit
nf73_full:
        or      edx,edx                         ; no sector size is enough:
        jz      nf73_tok                        ; the most 32 bits can say
        mov     eax,0FFFFFFFFh
nf73_tok:
        or      edi,edi
        jz      nf73_fits
        mov     esi,0FFFFFFFFh
nf73_fits:
        mov     dword ptr [f73_rec+F73_SPC],1
        mov     dword ptr [f73_rec+F73_BPS],ebx
        mov     dword ptr [f73_rec+F73_TOTSEC],eax
        mov     dword ptr [f73_rec+F73_FREESEC],esi
        mov     dword ptr [f73_rec+F73_TOTCL],eax
        mov     dword ptr [f73_rec+F73_TOTAU],eax
        mov     dword ptr [f73_rec+F73_FREECL],esi
        mov     dword ptr [f73_rec+F73_FREEAU],esi
        popad
        clc
        ret
nf73_fail:
        popad
        stc
        ret

;---------------------------------------------------------------------
; net_size - AL = a net drive.  Ask the driver (REDIR_INFO) and leave
;            the share's size and free space in net_tsec and net_fsec,
;            as 64-bit counts of 512-byte sectors.  CF when the server
;            would not say.  Preserves the general registers.
;---------------------------------------------------------------------
net_size:
        pushad
        mov     ebx,REDIR_INFO
        call    net_req_begin                   ; AL = drive
        call    net_fire
        jc      nsz_fail
        cmp     dword ptr [net_req+NR_STATUS],0
        jne     nsz_fail
        mov     eax,[net_req+NR_COUNT]          ; sectors per unit
        mul     dword ptr [net_req+NR_RESULT]   ; x bytes per sector
        jc      nsz_fail                        ; a unit over 4GB: not a share
        or      eax,eax
        jz      nsz_fail
        mov     ebx,eax                         ; EBX = bytes per unit
        mov     esi,[net_req+NR_SIZELO]
        mov     edi,[net_req+NR_SIZEHI]
        call    nsz_conv
        mov     dword ptr [net_tsec],eax
        mov     dword ptr [net_tsec+4],edx
        mov     esi,[net_req+NR_POSLO]
        mov     edi,[net_req+NR_POSHI]
        call    nsz_conv
        mov     dword ptr [net_fsec],eax
        mov     dword ptr [net_fsec+4],edx
        popad
        clc
        ret
nsz_fail:
        popad
        stc
        ret

; EDI:ESI = units, EBX = bytes per unit -> EDX:EAX = 512-byte sectors,
; at the most a 64-bit count of bytes can say.  ECX is lost.
nsz_conv:
        mov     eax,edi
        mul     ebx                             ; the high units' bytes
        or      edx,edx
        jnz     nszc_full
        mov     ecx,eax
        mov     eax,esi
        mul     ebx                             ; the low units' bytes
        add     edx,ecx
        jc      nszc_full
        shrd    eax,edx,9
        shr     edx,9
        ret
nszc_full:
        mov     eax,0FFFFFFFFh
        mov     edx,007FFFFFh                   ; (2^64 - 1) / 512
        ret

;=====================================================================
; net_attr - 43h/7143h on a net drive.  AL = the net drive, [f43_sub]
;            the subfunction, the path at F_EDX.  Reading asks the
;            server (REDIR_GETATTR) and answers CX.  Setting them
;            (REDIR_SETATTR, since 2026-11-26 - it was refused) sends
;            the four bits 43h may change, as on a FAT drive (f43_set);
;            the driver keeps the directory bit the entry has.  Set, AX
;            is left as the caller had it, 4301h: what MS-DOS 6.22 leaves
;            on a share of Microsoft's own redirector (a DOS box of WfW
;            3.11, measured 2026-12-01; its C: gave 0202h, as f43_set).
;=====================================================================
net_attr:
        cmp     byte ptr [f43_sub],0
        jne     nat_set
        mov     ebx,REDIR_GETATTR
        call    net_req_begin                   ; AL = drive
        mov     esi,[ebp+F_EDX]
        call    net_setpath
        call    net_fire
        jc      net_err_general
        cmp     dword ptr [net_req+NR_STATUS],0
        jne     net_err_status
        movzx   eax,byte ptr [net_req+NR_ATTR]
        jmp     f43_got                 ; CX, and AX for 4300h, as on a disk
nat_set:
        mov     ebx,REDIR_SETATTR
        call    net_req_begin                   ; AL = drive
        mov     esi,[ebp+F_EDX]
        call    net_setpath
        movzx   eax,byte ptr [ebp+F_ECX]
        and     al,ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_ARCHIVE
        mov     dword ptr [net_req+NR_ATTR],eax
        jmp     net_finish

;=====================================================================
; net_chdir - 3Bh on a net drive.  AL = the net drive, the path at
;             F_EDX.  THE DRIVER KEEPS THE CURRENT DIRECTORY (REDIR_
;             CHDIR): it walks the path on the server a component at a
;             time, by long or short names, and keeps it in both forms -
;             the long one for paths and 7147h, the 8.3 one for 47h.
;             With LFN=OFF a component must be an 8.3 name, as on any
;             drive: names_83 reads the path as typed and refuses a
;             long one.  NOT resolve_core, which this asked until
;             2026-12-27: it takes a relative path from the kernel's
;             cwd for the letter, the root on a net drive since the
;             driver keeps the real one, so "CD .." with LFN=OFF was a
;             climb above the root and failed in every directory.
;=====================================================================
net_chdir:
        mov     [net_cddrv],al
        cmp     byte ptr [lfn_on],0
        jne     ncd_ask
        mov     esi,[ebp+F_EDX]
        call    names_83                        ; AX = 3 for a long name
        jc      ncd_fail
ncd_ask:
        mov     al,[net_cddrv]
        mov     ebx,REDIR_CHDIR
        call    net_req_begin
        mov     esi,[ebp+F_EDX]
        call    net_setpath
        cmp     byte ptr [lfn_on],0
        jne     ncd_fire
        mov     dword ptr [net_req+NR_SPARE],1  ; its 8.3 form within 63
ncd_fire:
        call    net_fire                        ; net_finish, but AX = 0 when
        jc      net_err_general                 ; it worked, as MS-DOS 6.22
        cmp     dword ptr [net_req+NR_STATUS],0 ; answers 3Bh on a share
        jne     net_err_status                  ; (KERN3.TXT, measured) and
        jmp     i21_okw0                        ; fn3B on a disk
ncd_fail:
        jmp     i21_fail

;---------------------------------------------------------------------
; net_text - AL = a net drive, EBX = REDIR_GETCWD or REDIR_CANON, EDX =
;            NR_SPARE (0 the 8.3 form, 1 the long one), ESI -> a path
;            for CANON.  Asks the driver; the answer is in net_req's
;            NR_PATH, share-relative with no leading backslash.  CF with
;            AX = the error.  Preserves the other general registers.
;---------------------------------------------------------------------
net_text:
        push    edi
        call    net_req_begin
        mov     [net_req+NR_SPARE],edx
        cmp     ebx,REDIR_CANON
        jne     ntx_fire
        call    net_setpath
ntx_fire:
        call    net_fire
        jc      ntx_gen
        mov     eax,[net_req+NR_STATUS]
        or      eax,eax
        jnz     ntx_err
        pop     edi
        clc
        ret
ntx_gen:
        mov     eax,ERR_GENERAL
ntx_err:
        pop     edi
        stc
        ret

;---------------------------------------------------------------------
; net_textout - copy net_req's NR_PATH to EDI, which has ECX bytes (the
;               NUL included).  CF with AX = ERR_NOPATH when it does
;               not fit, which 47h's 64 bytes are the usual reason for.
;               Preserves the general registers but EAX.
;---------------------------------------------------------------------
net_textout:
        push    ecx
        push    esi
        push    edi
        mov     esi,OFFSET net_req + NR_PATH
nto_lp:
        or      ecx,ecx
        jz      nto_long
        mov     al,[esi]
        mov     [edi],al
        or      al,al
        jz      nto_done
        inc     esi
        inc     edi
        dec     ecx
        jmp     short nto_lp
nto_done:
        pop     edi
        pop     esi
        pop     ecx
        clc
        ret
nto_long:
        pop     edi
        pop     esi
        pop     ecx
        mov     ax,ERR_NOPATH
        stc
        ret

;=====================================================================
; net_getcwd - 47h and 7147h on a net drive.  AL = the drive, EDX = 0
;              for 47h (the 8.3 form, into 64 bytes) or 1 for 7147h
;              (the long form, into 260).  The caller's buffer at F_ESI
;              is checked here.  DOS style: no drive, no backslash.
;=====================================================================
net_getcwd:
        mov     ecx,64
        or      edx,edx
        jz      ngc_room
        mov     ecx,LFN_MAX
ngc_room:
        push    eax
        call    cbuf_si
        pop     eax
        jc      buf_deny
        push    ecx
        xor     edx,1                           ; GETCWD's NR_SPARE: 1 = 8.3
        mov     ebx,REDIR_GETCWD
        call    net_text
        pop     ecx
        jc      i21_fail
        mov     edi,[ebp+F_ESI]
        call    net_textout
        jc      i21_fail
        jmp     i21_ok

;=====================================================================
; net_canon - 60h and 7160h on a net drive.  AL = the drive, ESI -> the
;             path, EDX = 0 the 8.3 form (60h, 7160h CL=0 and 1) or 1
;             the long form (7160h CL=2), ECX = the caller's room at
;             F_EDI, already checked.  The answer is "X:\" and the
;             driver's text: intermediates looked up on the server, a
;             final name that is not there as typed.
;=====================================================================
net_canon:
        push    eax
        push    ecx
        mov     ebx,REDIR_CANON
        call    net_text
        pop     ecx
        pop     edx                             ; DL = the drive
        jc      i21_fail
        mov     edi,[ebp+F_EDI]
        add     dl,'A'
        mov     [edi],dl
        mov     byte ptr [edi+1],':'
        mov     byte ptr [edi+2],'\'
        add     edi,3
        sub     ecx,3
        call    net_textout
        jc      i21_fail
        jmp     i21_ok

;=====================================================================
; fF1_netuse - 21h/F1h AL=27h: NET USE, for a native NET.EXE.  Bits
;              16-23 of EAX = NETUSE_*, EDI -> a netuse_req of ECX bytes
;              which the kernel checks.  Native programs only.
;=====================================================================
fF1_netuse:
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     i21_unsup
        mov     eax,[ebp+F_EAX]
        shr     eax,16
        cmp     al,NETUSE_PWL
        je      fnu_pwl
        mov     ecx,NU_SIZE
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]                 ; flat, checked
        mov     eax,[ebp+F_EAX]
        shr     eax,16
        movzx   eax,al
        cmp     eax,NETUSE_MAP
        je      fnu_map
        cmp     eax,NETUSE_UNMAP
        je      fnu_unmap
        cmp     eax,NETUSE_QUERY
        je      fnu_query
        jmp     i21_unsup

;--- NETUSE_MAP: \\server\share -> a drive letter -------------------
fnu_map:
        mov     eax,[edi+NU_DRIVE]
        cmp     eax,[drv_ceil]                  ; past LASTDRIVE= is no letter
        jae     fnu_baddrv
        mov     [net_nudrive],al
        call    drv_slot                        ; EBX -> the row (AL in)
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        jz      fnu_build
        cmp     byte ptr [ebx+DRV_TYPE],NET_DRV_TYPE
        jne     fnu_inuse                       ; a local drive holds the letter
fnu_build:
        ; the credentials, from the program's buffer into the request
        mov     al,[net_nudrive]
        mov     ebx,REDIR_MOUNT
        call    net_req_begin
        call    ndsv_stamp                      ; the DOS clock, by which the
        mov     [net_req+NR_TIMEDATE],eax       ; driver shows an SMB2 server's
                                                ; UTC times in this machine's zone
        mov     edi,[ebp+F_EDI]
        lea     esi,[edi+NU_SERVER]
        mov     edi,OFFSET net_req + NR_SERVER
        mov     ecx,64
        call    net_copyz
        mov     edi,[ebp+F_EDI]
        lea     esi,[edi+NU_SHARE]
        mov     edi,OFFSET net_req + NR_SHARE
        mov     ecx,80
        call    net_copyz
        mov     edi,[ebp+F_EDI]
        lea     esi,[edi+NU_USER]
        mov     edi,OFFSET net_req + NR_USER
        mov     ecx,64
        call    net_copyz
        mov     edi,[ebp+F_EDI]
        lea     esi,[edi+NU_PASS]
        mov     edi,OFFSET net_req + NR_PASS
        mov     ecx,64
        call    net_copyz
        mov     edi,[ebp+F_EDI]
        lea     esi,[edi+NU_DOMAIN]
        mov     edi,OFFSET net_req + NR_DOMAIN
        mov     ecx,64
        call    net_copyz
        ; the protocol: NUF_SMB1 picks the down-level SMB1 client, else
        ; SMB2/3.  net_req_begin zeroed NR_SPARE (= SMB2) already.
        mov     edi,[ebp+F_EDI]
        test    dword ptr [edi+NU_FLAGS],NUF_SMB1
        jz      fnu_smb2
        or      dword ptr [net_req+NR_SPARE],1
fnu_smb2:
        ; NUF_SAVED: the password from the password list (NET LOGON),
        ; which the driver holds - NR_SPARE bit 1
        test    dword ptr [edi+NU_FLAGS],NUF_SAVED
        jz      fnu_fire
        or      dword ptr [net_req+NR_SPARE],2
fnu_fire:
        call    net_fire
        jc      fnu_nodrv
        cmp     dword ptr [net_req+NR_STATUS],0
        jne     fnu_mapfail
        ; the session is up: mark the drive row
        mov     al,[net_nudrive]
        call    drv_slot
        mov     byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        mov     byte ptr [ebx+DRV_TYPE],NET_DRV_TYPE
        mov     al,[net_nudrive]
        mov     [ebx+DRV_BIOS],al
        mov     byte ptr [ebx+DRV_PIDX],0FFh
        mov     dword ptr [ebx+DRV_START],0
        mov     dword ptr [ebx+DRV_SECS],0
        ; raise the drive high-water mark if this letter is past it
        movzx   eax,byte ptr [net_nudrive]
        inc     eax
        cmp     al,[drv_count]
        jbe     fnu_counted
        mov     [drv_count],al
fnu_counted:
        xor     eax,eax
        mov     edi,[ebp+F_EDI]
        mov     [edi+NU_STATUS],eax
        jmp     i21_ok

fnu_mapfail:
        ; which step failed and what the server said, for NET.EXE to
        ; name (REDIR.H MNT_*)
        mov     edi,[ebp+F_EDI]
        mov     eax,[net_req+NR_COUNT]
        mov     [edi+NU_STEP],eax
        mov     eax,[net_req+NR_RESULT]
        mov     [edi+NU_SRVSTATUS],eax
        mov     eax,[net_req+NR_STATUS]
        mov     [edi+NU_STATUS],eax
        mov     ax,word ptr [net_req+NR_STATUS]
        jmp     i21_fail
fnu_nodrv:
        mov     edi,[ebp+F_EDI]
        mov     dword ptr [edi+NU_STATUS],ERR_GENERAL
        mov     dword ptr [edi+NU_STEP],MNT_NODRIVER
        mov     dword ptr [edi+NU_SRVSTATUS],0
        jmp     i21_egeneral
fnu_inuse:
        mov     edi,[ebp+F_EDI]
        mov     dword ptr [edi+NU_STATUS],85    ; ERROR_ALREADY_ASSIGNED
        mov     ax,85
        jmp     i21_fail
fnu_baddrv:
        jmp     i21_ebaddrv

;--- NETUSE_UNMAP: take the letter back -----------------------------
fnu_unmap:
        mov     eax,[edi+NU_DRIVE]
        cmp     eax,MAX_DRIVES
        jae     fnu_baddrv
        mov     [net_nudrive],al
        call    drv_slot
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        jz      fnu_notmapped
        cmp     byte ptr [ebx+DRV_TYPE],NET_DRV_TYPE
        jne     fnu_notmapped
        ; NOT WHILE AN IMAGE IS MOUNTED FROM IT.  The image reads through
        ; a handle on this drive's session (IMAGE.INC, IMF_NET), and the
        ; session goes with the letter.  ERR_ACCESS, which NET.EXE says
        ; in those words.
        mov     al,[net_nudrive]
        call    img_netbusy
        jc      fnu_imgbusy
        mov     al,[net_nudrive]
        mov     ebx,REDIR_UMOUNT
        call    net_req_begin
        call    net_fire                        ; best effort
        mov     al,[net_nudrive]
        call    drv_slot
        mov     byte ptr [ebx+DRV_FLAGS],0
        mov     byte ptr [ebx+DRV_TYPE],0
        mov     byte ptr [ebx+DRV_BIOS],0
        ; AND FORGET THE LETTER'S MOUNT, whichever volume is current.  Only
        ; the current one's was cleared, so a letter unmapped while another
        ; was current kept fat_ok and vol_fs = FS_NET with no row behind
        ; them: DIR of it said "Volume in drive P" and walked a share as
        ; FAT, where it should have said the drive is not there.
        mov     al,[net_nudrive]
        call    vol_swap                        ; its state, no mount
        mov     byte ptr [fat_ok],0
        xor     eax,eax
        mov     edi,[ebp+F_EDI]
        mov     [edi+NU_STATUS],eax
        jmp     i21_ok
fnu_notmapped:
        mov     edi,[ebp+F_EDI]
        mov     dword ptr [edi+NU_STATUS],ERR_BADDRIVE
        jmp     i21_ebaddrv
fnu_imgbusy:
        mov     edi,[ebp+F_EDI]
        mov     dword ptr [edi+NU_STATUS],ERR_ACCESS
        jmp     i21_eaccess

;--- NETUSE_QUERY: is this letter a net drive, and to where? -------
; The server and the share come from what the driver keeps for the
; letter (REDIR_UNC), which asks no server, so a list of every drive
; costs no traffic; NUF_DOWN when the connection is gone and the next
; use of the drive makes it again.  NET USE lists them (2026-12-27):
; until then this said only that the letter was a net drive.  A driver
; that cannot answer leaves both names empty.
fnu_query:
        mov     eax,[edi+NU_DRIVE]
        cmp     eax,MAX_DRIVES
        jae     fnu_baddrv
        mov     [net_nudrive],al
        mov     dword ptr [edi+NU_FLAGS],0
        mov     dword ptr [edi+NU_STATUS],0
        mov     byte ptr [edi+NU_SERVER],0
        mov     byte ptr [edi+NU_SHARE],0
        call    net_drive_present               ; AL in, CF out
        jc      fnu_q_done
        mov     dword ptr [edi+NU_FLAGS],NUF_INUSE
        mov     ebx,REDIR_UNC
        call    net_req_begin                   ; AL = the drive
        call    net_fire
        jc      fnu_q_done
        cmp     dword ptr [net_req+NR_STATUS],0
        jne     fnu_q_done
        mov     esi,OFFSET net_req + NR_SERVER
        mov     edi,[ebp+F_EDI]
        add     edi,NU_SERVER
        mov     ecx,64
        call    net_copyz
        mov     esi,OFFSET net_req + NR_SHARE
        mov     edi,[ebp+F_EDI]
        add     edi,NU_SHARE
        mov     ecx,80
        call    net_copyz
        cmp     dword ptr [net_req+NR_RESULT],0
        je      fnu_q_done
        mov     edi,[ebp+F_EDI]
        or      dword ptr [edi+NU_FLAGS],NUF_DOWN
fnu_q_done:
        jmp     i21_ok

;--- NETUSE_PWL: the password list (NET LOGON) -----------------------
; The whole block goes to the redirector, which keeps the list: the
; kernel checks that it is the program's to write and passes its flat
; address, and the driver answers inside it (REDIR.H pwl_req).  Nothing
; here reads it, so nothing here holds a copy.
fnu_pwl:
        mov     ecx,PWLR_SIZE
        call    cbuf_di
        jc      buf_deny
        mov     al,0FFh                         ; no drive
        mov     ebx,REDIR_PWL
        call    net_req_begin
        mov     eax,[ebp+F_EDI]                 ; flat, checked
        mov     [net_req+NR_BUFPTR],eax
        mov     dword ptr [net_req+NR_COUNT],PWLR_SIZE
        call    net_fire
        jc      fnu_pwlnone
        cmp     dword ptr [net_req+NR_STATUS],0
        jne     fnu_pwlnone                     ; a driver without the list
        jmp     i21_ok
fnu_pwlnone:
        jmp     i21_egeneral                  ; no redirector to keep one
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; Data
;=====================================================================
net_nudrive db  0
net_lfndrv  db  0
net_cddrv   db  0                       ; net_chdir: the drive
net_fdrv    db  0                       ; net_find: the drive, for a Retry
net_tmph    dw  0
net_cl_bad  db  0                       ; net_close: the driver said it failed
            db  0
net_cl_esi  dd  0
net_fh      dd  0                       ; the find handle being filled
net_fhidx   dd  0                       ; ...and its index (the 714Eh handle)
net_tsec    dd  0,0                     ; net_size: the share's size and its
net_fsec    dd  0,0                     ; free space, in 512-byte sectors

; The request block.  One, in the kernel's data: a net file operation
; runs to completion inside one INT 21h call and never nests, so a
; single block is enough and it is never an interrupt's.
net_req     dd  (NR_SIZE / 4) dup(0)
_DDATA  ENDS
_DOS    SEGMENT
