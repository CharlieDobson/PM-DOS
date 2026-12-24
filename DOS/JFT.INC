;=====================================================================
; JFT.INC - a DOS program's own handle table, and the reference counts
;           that make its handles DOS handles.
;
; IN DOS A HANDLE IS AN INDEX INTO THE PROGRAM'S OWN TABLE, the job file
; table in its PSP, and what that table holds is an index into the one
; system file table.  Two levels, and the second is SHARED: a DUP is a
; second entry pointing at the same open file, so the two advance one
; file position; a child inherits its parent's entries, so a closed
; handle in the child is a reference dropped and not a file closed; and
; a program can only ever name the files in its own table.
;
; PM-DOS HAD ONE LEVEL until v0.60: a handle was a slot in the kernel's
; table, for every program, and 45h/46h COPIED a slot rather than
; sharing it.  Native programs are written for that and keep it.  DOS
; programs are not, and MS-DOS 6.22's own COMMAND.COM is what showed
; how far apart the two are.  After every command it closes handles 5
; to 19 - its own table's, which DOS keeps empty - and here those were
; the kernel's slots: the one holding CMD.EXE's saved standard output
; among them.  CMD.EXE could not put its redirection back, and wrote a
; file size that lost everything the DOS program had appended.
;
; So a DOS program - V86 code in a box, or a DPMI client, which is the
; same process in protected mode - now has the table its PSP has always
; had room for, and this file is what reads it:
;
;   jft_pre / jft_post   around every INT 21h a guest makes: a handle
;                        in BX becomes its slot on the way in and is put
;                        back on the way out; a slot a create or open
;                        hands back becomes the program's lowest free
;                        handle, which is what DOS gave; and 3Eh, 45h,
;                        46h and 67h are done here outright, because
;                        they ARE the table
;   jft_inherit          a new PSP's table: the parent's entries, less
;                        any opened no-inherit, or for the first program
;                        of a box CMD.EXE's three and AUX and PRN
;   jft_exit             a program's references, given back when it ends
;                        (jft_end at its end, with 59h's notes)
;
; jft_ref counts the table entries that point at each slot.  A slot is
; closed when its count falls to zero - EXCEPT slots 0-2, which are the
; standard handles and are never a guest's to close.
;
; The PSP that counts is vdm_curpsp, the one 51h/62h answer, because it
; is DOS's rule: a TSR that switches PSP with 50h to do its file I/O is
; asking to use the table of the PSP it switched to.
;=====================================================================

JFT_STD         EQU     3               ; slots 0-2: the standard handles,
                                        ; never closed here - as 3Eh keeps them
JFT_MAXLEN      EQU     255             ; the most entries a table is taken at
JFT_KIDLEN      EQU     20              ; the most a child takes (jft_inherit)

; jft_room's DL: whose copies the entries are about to be
JFR_DUP         EQU     0               ; 45h's or 46h's: every file
JFR_CHILD       EQU     1               ; a child's (jft_inherit): not a
                                        ; file opened no-inherit

; The per-call record, in the frame's F_ESP slot: popad never reads
; that one back, and a frame is per call, so these nest where a global
; could not - a guest's critical-error handler makes DOS calls while
; the call that failed is still open.  Low word: the guest's handle.
; High word: what jft_post has to do.
JOP_NONE        EQU     0
JOP_RESTBX      EQU     1               ; BX was a handle: put it back
JOP_NEWH        EQU     2               ; AX will be a new slot: make it a handle
JOP_STD         EQU     3               ; a character call: std_set put back
                                        ; (low word = the old AL, AH for it)

;=====================================================================
; jft_where - the current guest PSP's table.  ESI = its flat address,
;             ECX = how many entries.  CF if there is no guest table to
;             use: no box, no PSP (a DEVICE= driver's INIT has neither),
;             or a PSP whose table is not believable.
;=====================================================================
jft_where:
        push    eax
        push    edx
        cmp     dword ptr ds:[vdm_busy],0
        je      jw_none
        movzx   eax,word ptr ds:[vdm_curpsp]
        or      eax,eax
        jz      jw_none
        shl     eax,4
        movzx   ecx,word ptr [eax+RSP_JFTLEN]
        or      ecx,ecx
        jz      jw_none
        cmp     ecx,JFT_MAXLEN
        jbe     jw_len
        mov     ecx,JFT_MAXLEN
jw_len:
        movzx   esi,word ptr [eax+RSP_JFTPTR+2] ; segment
        shl     esi,4
        movzx   edx,word ptr [eax+RSP_JFTPTR]   ; offset
        add     esi,edx
        lea     edx,[esi+ecx]
        cmp     edx,110000h                     ; a real-mode address or
        ja      jw_none                         ; it is not one
        pop     edx
        pop     eax
        clc
        ret
jw_none:
        pop     edx
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; jft_h2s - EBX = a guest handle, ESI/ECX = its table.  EBX = the slot
;           it names; CF if it names nothing.
;---------------------------------------------------------------------
jft_h2s:
        cmp     ebx,ecx
        jae     jh_bad
        movzx   ebx,byte ptr [esi+ebx]
        cmp     ebx,MAX_HANDLES
        jae     jh_bad                  ; FFh - closed - lands here too
        push    eax
        mov     eax,ebx
        imul    eax,SFT_LEN
        test    dword ptr [sft_tbl+eax+SFT_FLAGS],SFTF_INUSE
        pop     eax
        jz      jh_bad
        clc
        ret
jh_bad:
        stc
        ret

;---------------------------------------------------------------------
; jft_free - ESI/ECX = a table.  EAX = its lowest free entry; CF if it
;            is full.  Lowest, because that is the number DOS hands out
;            and programs have been caught assuming the first file they
;            open is handle 5.
;---------------------------------------------------------------------
jft_free:
        xor     eax,eax
jf_loop:
        cmp     eax,ecx
        jae     jf_full
        cmp     byte ptr [esi+eax],0FFh
        je      jf_got
        inc     eax
        jmp     short jf_loop
jf_got:
        clc
        ret
jf_full:
        stc
        ret

;---------------------------------------------------------------------
; jft_room - EAX = handle table entries, flat; ECX = how many of them
;            are about to be held once more each; DL = JFR_DUP for the
;            one entry 45h or 46h copies, or JFR_CHILD for a child's
;            copy of its parent's (jft_inherit, for 4Bh and 55h).  CF
;            if a slot they name would then be named more than 255
;            times, the most its count holds (jft_ref, a byte): its
;            count now and one more for each of those entries naming
;            it.  Closed entries and slots not in use add nothing, and
;            in a child's copy neither does a file opened no-inherit,
;            which jft_inherit passes over.  Everything preserved.
;
; ONE CHILD CAN TAKE A SLOT TWENTY TIMES: handles 45h or 46h made all
; name the one slot, and each is held again.  So the test is the count
; plus the entries, not the count alone (a count of 250 and fifteen
; entries would come round to 9, and the first close would shut the
; file under the other holders).
;
; ONE TEST FOR ALL FOUR CALLS (2026-12-23; 55h's since KC61).  6.22's
; counts are words, and it refuses none of them; here each answers 4,
; too many open files, and changes nothing.
;---------------------------------------------------------------------
jft_room:
        pushad
        mov     esi,eax
        mov     edi,ecx                         ; EDI = the entries
        movzx   ebp,dl                          ; EBP = JFR_DUP or JFR_CHILD
        xor     ebx,ebx                         ; EBX = the one asked about
jrm_one:
        cmp     ebx,edi
        jae     jrm_ok
        movzx   eax,byte ptr [esi+ebx]
        cmp     eax,MAX_HANDLES
        jae     jrm_next                        ; closed
        imul    edx,eax,SFT_LEN
        test    dword ptr [sft_tbl+edx+SFT_FLAGS],SFTF_INUSE
        jz      jrm_next
        test    byte ptr [sft_tbl+edx+SFT_SHARE],80h
        jz      jrm_count
        cmp     ebp,JFR_CHILD                   ; no-inherit: a child's copy
        je      jrm_next                        ; passes it over
jrm_count:
        movzx   edx,byte ptr [jft_ref+eax]      ; its count, and one for
        xor     ecx,ecx                         ; each entry naming it
jrm_cnt:
        cmp     byte ptr [esi+ecx],al
        jne     jrm_cnext
        inc     edx
jrm_cnext:
        inc     ecx
        cmp     ecx,edi
        jb      jrm_cnt
        cmp     edx,0FFh
        ja      jrm_full
jrm_next:
        inc     ebx
        jmp     short jrm_one
jrm_ok:
        popad
        clc
        ret
jrm_full:
        popad
        stc
        ret

;---------------------------------------------------------------------
; jft_kidtbl - EAX = a PSP's segment.  ESI = its handle table, flat,
;              and ECX = how many of its entries a child takes: twenty
;              at most.  CF if the table is not a real-mode address.
;              Everything else preserved.
;---------------------------------------------------------------------
jft_kidtbl:
        push    edx
        movzx   ecx,ax
        shl     ecx,4
        movzx   esi,word ptr [ecx+RSP_JFTPTR+2]
        shl     esi,4
        movzx   edx,word ptr [ecx+RSP_JFTPTR]
        add     esi,edx
        movzx   ecx,word ptr [ecx+RSP_JFTLEN]
        cmp     ecx,JFT_KIDLEN
        jbe     jkt_len
        mov     ecx,JFT_KIDLEN
jkt_len:
        lea     edx,[esi+ecx]
        cmp     edx,110000h
        ja      jkt_bad
        pop     edx
        clc
        ret
jkt_bad:
        pop     edx
        stc
        ret

;---------------------------------------------------------------------
; jft_release - EBX = a slot one table entry has stopped naming.  The
;               last reference closes it, unless it is a standard one;
;               any other writes the directory entry of a file that was
;               written, as 68h does.  CF if that close or commit
;               answered 6 (a write answered Fail, or the entry was not
;               the file's: fn3E, fn68), the slot freed all the same if
;               it was the last.  Everything else preserved.
;
; NOT THE LAST REFERENCE IS A CLOSE TOO: MS-DOS 6.22 writes a written
; file's entry at every close of a handle, a 45h copy's or one a child
; inherited, and at 46h's close of CX (DOS4SRC dos\close.asm, DOS_CLOSE
; runs CloseEntry whatever the count; measured, LOC5.TXT item 6).
; Until 2026-12-20 only the last one wrote it, so a program that closed
; a copy and went on with the original had a size on disk from before
; its writes.
;
; AND A STANDARD SLOT'S FILE TOO, which is not closed: a program's
; handle 1 sent to a file ("> FILE") is slot 1 here, and MS-DOS 6.22
; writes that file's entry when the program closes its handle 1, as any
; other (measured, LOC6.TXT F2).  It stayed 0 bytes long on the disk
; until the program that made it closed it.  A file written, then
; committed, is still owed a stamp (SFTF_RESTAMP, sc_body).
;---------------------------------------------------------------------
jft_release:
        pushad
        cmp     ebx,MAX_HANDLES
        jae     jr_out
        cmp     byte ptr [jft_ref+ebx],0
        je      jr_last                 ; (a count that was never taken)
        dec     byte ptr [jft_ref+ebx]
        jnz     jr_more
jr_last:
        cmp     ebx,JFT_STD
        jb      jr_more                 ; never closed, but committed
        mov     eax,ebx
        imul    eax,SFT_LEN
        test    dword ptr [sft_tbl+eax+SFT_FLAGS],SFTF_INUSE
        jz      jr_out
        mov     eax,3E00h               ; the kernel's own close, on the
jr_call:                                ; slot - k21 frames nest
        call    k21
        jc      jr_refused
jr_out:
        popad
        clc
        ret
jr_refused:
        popad
        stc
        ret
jr_more:
        mov     eax,ebx
        imul    eax,SFT_LEN
        lea     esi,[sft_tbl+eax]
        mov     eax,dword ptr [esi+SFT_FLAGS]
        test    eax,SFTF_DEVICE
        jnz     jr_out
        test    eax,SFTF_INUSE
        jz      jr_out
        ; A SHARE'S FILE: nothing to commit, but a written one is dated by
        ; this close, as WfW's redirector dates its entry (net_stamp,
        ; NETFS.INC; SFT36.TXT N4).  Its time went to the server with
        ; the last close only, and still does (DUPDT.TXT Q1).
        test    eax,SFTF_NET
        jz      jr_local
        call    net_stamp
        jmp     short jr_out
jr_local:
        test    eax,SFTF_DIRTY OR SFTF_RESTAMP
        jz      jr_out                  ; nothing owed on this disk
        mov     eax,6800h               ; the kernel's own commit
        jmp     short jr_call

;=====================================================================
; jft_pre - EBP = the frame of a guest's INT 21h, before the handler.
;           CF clear: go on and dispatch it.  CF set: it has been done
;           here, answer and all, and must not be dispatched.
;=====================================================================
jft_pre:
        mov     dword ptr [ebp+F_ESP],JOP_NONE
        pushad
        call    jft_where
        jc      jp_pass
        mov     al,byte ptr [ebp+F_EAX+1]       ; AH
        mov     dl,byte ptr [ebp+F_EAX]         ; AL
        cmp     al,3Eh
        je      jp_close
        cmp     al,45h
        je      jp_dup
        cmp     al,46h
        je      jp_dup2
        cmp     al,67h
        je      jp_count
        cmp     al,01h                          ; the character functions:
        jb      jp_notchar                      ; they read handle 0 and
        cmp     al,0Ch                          ; write handle 1, whatever
        jbe     jp_char                         ; this program's 0 and 1 are
jp_notchar:

        ; a handle in BX
        cmp     al,3Fh
        je      jp_bx
        cmp     al,40h
        je      jp_bx
        cmp     al,42h
        je      jp_bx
        cmp     al,57h
        je      jp_al01
        cmp     al,5Ch
        je      jp_al01
        cmp     al,68h
        je      jp_bx
        cmp     al,6Ah
        je      jp_bx
        cmp     al,44h
        jne     jp_not44
        mov     edi,OFFSET jft_ioctlh           ; the IOCTLs that take a
jp_44:                                          ; handle, not a drive
        cmp     byte ptr [edi],0FFh
        je      jp_pass
        cmp     dl,[edi]
        je      jp_bx
        inc     edi
        jmp     short jp_44
jp_not44:
        cmp     al,71h
        jne     jp_not71
        cmp     dl,0A6h                         ; get file info by handle
        je      jp_bx
        cmp     dl,6Ch                          ; long-name open
        je      jp_create
        jmp     short jp_pass
jp_not71:
        ; a new handle in AX afterwards
        cmp     al,3Ch
        je      jp_create
        cmp     al,3Dh
        je      jp_create
        cmp     al,5Ah
        je      jp_create
        cmp     al,5Bh
        je      jp_create
        cmp     al,6Ch
        je      jp_create
jp_pass:
        popad
        clc
        ret

        ; 57h'S AND 5Ch'S AL IS LOOKED AT BEFORE THE HANDLE: one that is
        ; not 0 or 1 is 1, "invalid function", whatever BX is, as
        ; $File_Times (DOS4SRC dos\handle.asm) and $LockOper (dos\lock.asm)
        ; test AL first and MS-DOS 6.22 answers (measured: FCB35.TXT for
        ; 5Ch; DEV47.TXT for 57h, AL 02h-07h and FFh with an unopened
        ; handle and FFFFh).  fn57 and fn5C say it.  A bad handle with
        ; such an AL was 6 here until 2026-12-21 (57h: AFTER-REVIEW item
        ; 47).
jp_al01:
        cmp     dl,1
        ja      jp_pass
jp_bx:
        movzx   ebx,word ptr [ebp+F_EBX]
        push    ebx
        call    jft_h2s
        pop     eax
        jc      jp_badh
        or      eax,JOP_RESTBX SHL 16           ; remember the guest's BX...
        mov     dword ptr [ebp+F_ESP],eax
        mov     word ptr [ebp+F_EBX],bx         ; ...and hand over the slot
        popad
        clc
        ret

        ; A FREE ENTRY FIRST, before anything is created or opened: none
        ; is 4 with the file untouched, as DOS4SRC dos\file.asm takes a
        ; free JFN (AccessFile, JFNFree) before the open or create does
        ; anything.  Until 2026-12-23 the entry was looked for after the
        ; call, so a 3Ch of an existing file with every handle in use
        ; emptied the file and then failed (measured; jq_full).
jp_create:
        call    jft_free
        jc      jp_full
        mov     dword ptr [ebp+F_ESP],JOP_NEWH SHL 16
        popad
        clc
        ret

;--- 01h-0Ch: aim std_in and std_out at this program's 0 and 1 ---------
; What they pointed at before is written down to go back afterwards.
; A handle that names nothing leaves that side where it was.
jp_char:
        movzx   eax,word ptr [std_islot]        ; std_islot, std_oslot
        or      eax,JOP_STD SHL 16
        mov     dword ptr [ebp+F_ESP],eax
        mov     edx,eax                         ; DL/DH: the current pair
        xor     ebx,ebx
        call    jft_h2s
        jc      jpc_out
        mov     dl,bl
jpc_out:
        mov     ebx,1
        call    jft_h2s
        jc      jpc_set
        mov     dh,bl
jpc_set:
        mov     eax,edx
        call    std_set
        popad
        clc
        ret

;--- 3Eh: the entry goes, and the slot if nothing else names it -------
jp_close:
        movzx   ebx,word ptr [ebp+F_EBX]
        mov     edx,ebx
        call    jft_h2s
        jc      jp_cdrop
        mov     byte ptr [esi+edx],0FFh
        call    jft_release
        jnc     jp_ok
        ; REFUSED: 6, the handle gone all the same - MS-DOS 6.22's close
        ; on a disk that will not take the entry (KERN4.TXT, K4 W and S),
        ; and its close of a file whose entry is gone (LOC5.TXT item 4).
        ; 59h's 83 or 2 is the close's or commit's inside (fn3E, fn68:
        ; jft_release), as it noted it.  Until 2026-12-20 this said 83
        ; for both.
        mov     word ptr [ebp+F_EAX],ERR_BADHANDLE
        or      dword ptr [ebp+F_FLAGS],FL_CF
        popad
        stc
        ret

        ; AN ENTRY WHOSE SLOT WAS DROPPED goes too, and its reference, and
        ; the answer is 6 as for any handle that names nothing.  A disk
        ; seen to change takes the slots of its open files away
        ; (sft_dropdrv) and leaves the tables naming them; this close was
        ; error 6 with the entry and the count left behind until
        ; 2026-12-22, and a program that put the entry back (COMMAND's
        ; redir_pop) kept a count on a slot that nothing could close.  The
        ; next file opened in that slot was never closed, and a delete of
        ; it was a sharing violation (H57.TXT section 14, B3).  A 3Eh of
        ; such a handle on MS-DOS 6.22 empties the entry and lets the
        ; file's reference go before anything is asked (DOS4SRC
        ; dos\handle.asm, $Close: FreeJFN before DOS_Close).
jp_cdrop:
        cmp     edx,ecx
        jae     jp_badh
        movzx   ebx,byte ptr [esi+edx]
        cmp     ebx,MAX_HANDLES
        jae     jp_badh                 ; closed already: nothing to let go
        mov     byte ptr [esi+edx],0FFh
        call    jft_release             ; a count only: the slot is not
        jmp     jp_badh                 ; in use, and nothing is closed

;--- 45h: a second entry naming the same slot -------------------------
; 4, and nothing changed, when the slot is named 255 times already, the
; most its count holds (jft_room).
jp_dup:
        movzx   ebx,word ptr [ebp+F_EBX]
        call    jp_duproom              ; CF: no room in its count
        jc      jp_full
        call    jft_h2s
        jc      jp_badh
        call    jft_free
        jc      jp_full
        mov     [esi+eax],bl
        inc     byte ptr [jft_ref+ebx]
        mov     word ptr [ebp+F_EAX],ax
        jmp     jp_ok

;--- 46h: CX names what BX names; what CX named is let go first --------
; AS 3Eh LETS IT GO: CX's entry is empty before its file is closed or
; written, so a question that close asks sees CX closed, and a Fail
; there still makes the copy (DOS4SRC dos\handle.asm, $Dup2: $Close of
; CX, its answer not looked at, then the dup).  AX = CX, as $Dup2's
; answer is (MS-DOS 6.22: CF clear, AX 6 for CX 6; H57.TXT section 13).
; The new entry went in first and AX was left as it came until
; 2026-12-22 (B2).  BX's slot named 255 times already is 4, asked
; before CX is let go, so that CX keeps its file (jft_room).
jp_dup2:
        movzx   ebx,word ptr [ebp+F_EBX]
        push    ebx
        call    jft_h2s
        pop     edi                     ; EDI = the handle, for the room
        jc      jp_badh
        movzx   edx,word ptr [ebp+F_ECX]
        cmp     edx,ecx
        jae     jp_badh
        mov     word ptr [ebp+F_EAX],dx
        movzx   eax,byte ptr [esi+edx]
        cmp     eax,ebx
        je      jp_ok                   ; already the same file
        xchg    ebx,edi
        call    jp_duproom              ; CF: no room in its count
        xchg    ebx,edi
        jc      jp_full
        mov     byte ptr [esi+edx],0FFh
        cmp     eax,MAX_HANDLES
        jae     jp_d2put                ; CX was closed: nothing to let go
        push    ebx
        mov     ebx,eax
        call    jft_release
        pop     ebx
jp_d2put:
        mov     [esi+edx],bl
        inc     byte ptr [jft_ref+ebx]
        jmp     jp_ok

; jp_duproom - EBX = a handle in the table at ESI/ECX: CF if the slot
; it names is named 255 times already (jft_room).  A handle out of the
; table, or naming nothing, is clear: the caller's jft_h2s says 6.
; Everything preserved.
jp_duproom:
        cmp     ebx,ecx
        jae     jdr_out                 ; (CF clear)
        push    eax
        push    ecx
        push    edx
        lea     eax,[esi+ebx]           ; its entry, held once more
        mov     ecx,1
        mov     dl,JFR_DUP
        call    jft_room
        pop     edx
        pop     ecx
        pop     eax
jdr_out:
        ret

;--- 67h: a bigger table, in the program's own memory -----------------
; Never a smaller one - DOS refused that while handles were open above
; the new size, and succeeding without shrinking is the same answer to
; every program that asks for insurance.  And not refused for want of
; memory either, though DOS would have: a .COM asks at start-up while
; it still owns every paragraph, and it is asking for insurance - the
; kernel always answered 67h yes, and a program that really does open
; more than twenty is told so at the open that does not fit.  The old table's entries are
; copied and the rest are closed; an old table that was not the PSP's
; own twenty bytes was 67h's before, and goes back.
jp_count:
        movzx   ebx,word ptr [ebp+F_EBX]
        cmp     ebx,ecx
        jbe     jp_ok
        cmp     ebx,JFT_MAXLEN
        jbe     jp_cnt
        mov     ebx,JFT_MAXLEN
jp_cnt:
        mov     [jft_newlen],ebx
        add     ebx,15
        shr     ebx,4
        call    lm_alloc                ; -> AX = the segment; ECX and
        jc      jp_ok                   ; ESI (the old table) survive it
        mov     word ptr [jft_newseg],ax
        mov     dx,word ptr ds:[vdm_curpsp]
        call    lm_setown
        movzx   edi,ax
        shl     edi,4
        push    ecx
        rep     movsb                   ; the old entries
        pop     ecx
        neg     ecx
        add     ecx,[jft_newlen]
        mov     al,0FFh
        rep     stosb                   ; and the new ones closed
        ; the old table goes back if an earlier 67h made it
        movzx   edx,word ptr ds:[vdm_curpsp]
        shl     edx,4
        movzx   eax,word ptr [edx+RSP_JFTPTR+2]
        cmp     ax,word ptr ds:[vdm_curpsp]
        je      jp_cntown
        cmp     word ptr [edx+RSP_JFTPTR],0
        jne     jp_cntown
        call    lm_free
jp_cntown:
        movzx   edx,word ptr ds:[vdm_curpsp]
        shl     edx,4
        mov     ebx,[jft_newlen]
        mov     word ptr [edx+RSP_JFTLEN],bx
        mov     word ptr [edx+RSP_JFTPTR],0
        mov     ax,word ptr [jft_newseg]
        mov     word ptr [edx+RSP_JFTPTR+2],ax
        jmp     jp_ok

jp_ok:
        and     dword ptr [ebp+F_FLAGS],NOT FL_CF
        popad
        stc
        ret
jp_badh:
        mov     word ptr [ebp+F_EAX],ERR_BADHANDLE
        jmp     jp_err
jp_full:
        mov     word ptr [ebp+F_EAX],ERR_NOHANDLES
        jmp     jp_err
jp_nomem:
        mov     word ptr [ebp+F_EAX],ERR_NOMEM
jp_err:
        or      dword ptr [ebp+F_FLAGS],FL_CF
        mov     ax,word ptr [ebp+F_EAX]
        call    err_note                ; and 59h says so (INT21.INC)
        popad
        stc
        ret

; the 44h subfunctions whose BX is a handle
jft_ioctlh      db      00h, 01h, 02h, 03h, 06h, 07h, 0Ah, 0Ch, 10h, 0FFh

;=====================================================================
; jft_post - EBP = the same frame, after the handler.  What jft_pre
;            wrote down is done now.  Everything preserved.
;=====================================================================
jft_post:
        pushad
        mov     eax,dword ptr [ebp+F_ESP]
        mov     edx,eax
        shr     edx,16
        cmp     edx,JOP_RESTBX
        je      jq_restbx
        cmp     edx,JOP_NEWH
        je      jq_newh
        cmp     edx,JOP_STD
        jne     jq_out
        call    std_set                         ; AX: the pair it was
jq_out:
        mov     dword ptr [ebp+F_ESP],JOP_NONE
        popad
        ret
jq_restbx:
        mov     word ptr [ebp+F_EBX],ax
        jmp     short jq_out

jq_newh:
        test    dword ptr [ebp+F_FLAGS],FL_CF
        jnz     jq_out                  ; it failed: there is no slot
        movzx   ebx,word ptr [ebp+F_EAX]
        cmp     ebx,MAX_HANDLES
        jae     jq_out
        call    jft_where
        jc      jq_out
        call    jft_free
        jc      jq_full
        mov     [esi+eax],bl
        inc     byte ptr [jft_ref+ebx]
        mov     word ptr [ebp+F_EAX],ax
        jmp     short jq_out
jq_full:
        ; No room in the program's table: the file it just opened is
        ; closed again and the open fails.  jp_create has found a free
        ; entry first, so only a table filled while the call ran - by a
        ; critical-error handler's own opens - comes here.
        call    jft_release
        mov     ax,ERR_NOHANDLES
        mov     word ptr [ebp+F_EAX],ax
        or      dword ptr [ebp+F_FLAGS],FL_CF
        call    err_note
        jmp     short jq_out

;=====================================================================
; jft_inherit - EDI = a new PSP, flat; [vdm_parpsp] = the program that
;               is starting it, or 0 for the first program of a box.
;               Its twenty-entry table, filled in.
;
; A CHILD INHERITS WHAT ITS PARENT HAS OPEN, which is how redirection
; survives an EXEC: the parent points 1 at a file, and the child's 1 is
; that file.  A file opened with the no-inherit bit (80h in the open
; mode) stays behind.  More than twenty entries are never passed on -
; the child's table is twenty long until it asks 67h for more.  Room in
; the counts for them has been asked already (jft_room: vdm_load for
; 4Bh, vdm_childpsp for 55h).
;
; The first program of a box has no DOS parent, and gets what CMD.EXE
; has - its three standard handles, slots 0 to 2 - and AUX and PRN.
; So does a DOS program a 32-bit program starts: the 32-bit program's
; 0-2, which are slots 0-2 themselves - or, when a DOS program started
; the 32-bit one, that DOS program's slots (d32_map, VDM.INC).
;=====================================================================
jft_inherit:
        pushad
        mov     ebx,edi
        lea     edi,[ebx+RSP_JFT]
        mov     ecx,20
        mov     al,0FFh
        rep     stosb
        movzx   eax,word ptr ds:[vdm_parpsp]
        or      eax,eax
        jz      ji_top
        call    jft_kidtbl              ; -> ESI, ECX: twenty at most
        jc      ji_out                  ; a parent with no believable table
        xor     edx,edx
ji_one:
        cmp     edx,ecx
        jae     ji_out
        movzx   eax,byte ptr [esi+edx]
        cmp     eax,MAX_HANDLES
        jae     ji_next
        push    eax
        imul    eax,SFT_LEN
        test    dword ptr [sft_tbl+eax+SFT_FLAGS],SFTF_INUSE
        jz      ji_skip
        test    byte ptr [sft_tbl+eax+SFT_SHARE],80h
        jnz     ji_skip                 ; opened no-inherit: the bit is in
                                        ; the mode as given (SFT_SHARE);
                                        ; SFT_MODE keeps only the access,
                                        ; so this never skipped one
                                        ; (measured 2026-12-20)
        pop     eax
        mov     byte ptr [ebx+RSP_JFT+edx],al
        inc     byte ptr [jft_ref+eax]
        jmp     short ji_next
ji_skip:
        pop     eax
ji_next:
        inc     edx
        jmp     short ji_one
ji_top:
        xor     eax,eax
ji_std:
        movzx   edx,byte ptr [d32_map+eax]     ; slot 0-2 itself, or under
        mov     byte ptr [ebx+RSP_JFT+eax],dl  ; a bridge the slot the DOS
        inc     byte ptr [jft_ref+edx]         ; program's handle names
        inc     eax
        cmp     eax,JFT_STD
        jb      ji_std

        ; 3 AND 4 ARE AUX AND PRN, OPENED FOR THIS BOX.  They are not
        ; slots 3 and 4: PM-DOS keeps three standard slots and no more
        ; (3Eh protects 0-2), so 3 and 4 are ordinary slots that may
        ; hold anybody's file - the box used to be handed them anyway,
        ; and a guest writing to its printer through handle 4 wrote
        ; into whatever file that was.  jft_exit closes these again.
        mov     edx,OFFSET jft_auxnm
        mov     edi,3
        call    ji_dev
        mov     edx,OFFSET jft_prnnm
        mov     edi,4
        call    ji_dev
ji_out:
        popad
        ret

; ji_dev - open the device named at EDX and make it entry EDI of the
;          table at EBX (the PSP).  A device that will not open leaves
;          the entry closed.
ji_dev:
        push    ebx
        mov     eax,3D02h
        call    k21
        pop     ebx
        jc      jd_out
        movzx   eax,ax
        cmp     eax,MAX_HANDLES
        jae     jd_out
        mov     byte ptr [ebx+RSP_JFT+edi],al
        mov     byte ptr [jft_ref+eax],1
jd_out:
        ret

jft_auxnm       db      'AUX',0
jft_prnnm       db      'PRN',0

;=====================================================================
; jft_exit - the program ending is [vdm_pspseg]'s: every entry in its
;            table is let go.  A slot nobody else names closes, which is
;            the sweep DOS does at termination.
; jft_end  - the same at a program's end (VDM.INC, vdm_cleanup), as
;            59h sees it: an entry that names nothing is a close that
;            fails with 6, and a close that fails says why (fn3E).
;
; THE SWEEP IS MS-DOS'S CLOSE OF EVERY ENTRY, THE LAST FIRST (DOS4SRC
; dos\abort.asm, DOS_ABORT: $close for each), and a close of an entry
; that names nothing fails with 6.  So after any program ends its
; parent's 59h says 6 at 07/04/01, or the code of the lowest-numbered
; handle whose close failed - 2 for a file deleted while it was open
; and written - at locus 1: MS-DOS 6.22, measured (LOC6.TXT C5).  This
; went first to last and noted nothing for an empty entry, so the
; parent's 59h said whatever the child's own last failure had been.
; Not for a load that failed (VDM.INC, vl_undo): no program ran.
;=====================================================================
jft_end:
        mov     byte ptr [jft_noting],1
        jmp     short jx_go
jft_exit:
        mov     byte ptr [jft_noting],0
jx_go:
        pushad
        movzx   eax,word ptr ds:[vdm_pspseg]
        or      eax,eax
        jz      jx_out
        shl     eax,4
        movzx   ecx,word ptr [eax+RSP_JFTLEN]
        cmp     ecx,JFT_MAXLEN
        jbe     jx_len
        mov     ecx,JFT_MAXLEN
jx_len:
        movzx   esi,word ptr [eax+RSP_JFTPTR+2]
        shl     esi,4
        movzx   edx,word ptr [eax+RSP_JFTPTR]
        add     esi,edx
        lea     edx,[esi+ecx]
        cmp     edx,110000h
        ja      jx_out
        xor     edi,edi                 ; EDI = 1: a close failed
jx_one:
        jecxz   jx_swept
        dec     ecx                     ; the last entry first
        movzx   ebx,byte ptr [esi+ecx]
        cmp     ebx,0FFh
        je      jx_none
        mov     byte ptr [esi+ecx],0FFh
        call    jft_release             ; a refusal noted its own code
        jnc     jx_one
        mov     edi,1
        jmp     short jx_one
jx_none:
        cmp     byte ptr [jft_noting],0
        je      jx_one
        mov     ax,ERR_BADHANDLE        ; 6, at its row's locus
        call    err_note
        mov     edi,1
        jmp     short jx_one
jx_swept:
        cmp     byte ptr [jft_noting],0
        je      jx_out
        or      edi,edi
        jz      jx_out
        mov     byte ptr [call_loc],1   ; where 6.22's sweep leaves it
jx_out:
        popad
        ret
_DOS    ENDS
_DDATA  SEGMENT

jft_noting      db      0               ; jft_end, not jft_exit
jft_newlen      dd      0
jft_newseg      dd      0
jft_ref         db      MAX_HANDLES dup(0)
_DDATA  ENDS
_DOS    SEGMENT
