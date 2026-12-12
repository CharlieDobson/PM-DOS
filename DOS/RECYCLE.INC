;=====================================================================
; RECYCLE.INC - delete protection: UNDELETE=ON|OFF
;
; With UNDELETE=ON (the default) a deleted file is KEPT.  Its clusters
; are not freed; its directory entry is moved into X:\RECYCLED under a
; name of its own, and a record in X:\RECYCLED\UNDELETE.DAT says where
; it was and what it was called.  UNDELETE.EXE reads the records and
; renames files back, or empties the directory for good.  The format
; is in PMDOS.INC, under DELETE PROTECTION.
;
; ONE ROUTINE DOES EVERY DELETE THE KERNEL MAKES - rcy_delete - and the
; three ways in are 41h (and 7141h, which IS 41h here), the FCB API's
; 13h, and F1h AL=19h.  A 16-bit program in a DOS box calls the same
; handlers a native one does, so there is nothing more to hook for it.
;
; MOVING THE ENTRY IS THE WHOLE TRICK, and it is why this costs about
; what a rename costs.  A delete already knows the entry and its
; directory; the file goes into \RECYCLED the way 56h moves a file
; between directories, and the long name - which the move would lose -
; goes into the record instead.
;
; WHAT IS NOT KEPT, and is deleted exactly as before:
;   - anything with UNDELETE=OFF, or deleted through F1h AL=19h
;   - *.TMP and *.$$$.  The shells make and delete %PIPEn.$$$ for every
;     pipe and CMD.EXE's FOR /F makes %FORF.$$$; keeping those would
;     fill the allowance with plumbing
;   - anything deleted from inside \RECYCLED, which is how UNDELETE
;     /PURGE gets rid of things
;   - anything not on a FAT volume
;   - a file bigger than the whole allowance, and a file whose
;     directory path is too long to write into the record
;   - anything, when \RECYCLED or its index cannot be made or read:
;     the program asked for a delete, and a delete it gets.  An
;     UNDELETE.DAT that is not ours (wrong signature) is left alone
;
; THE ALLOWANCE is UNDEL_PCT percent of what would be free with nothing
; kept: kept <= PCT% of (free + kept), which after the file being
; deleted has been added to "kept" is
;
;       (100 - PCT) * kept  <=  PCT * free
;
; in clusters.  The free clusters are the volume's kept count (FAT.INC,
; fat_freecount): a walk of the whole FAT the first time and nothing
; after.  It was a walk on every delete, stopped early when it could
; be, and DELTREE of a few hundred files spent most of its time there
; (2026-11-28).  Files go oldest first until the new one fits; the
; arithmetic after each is done on the numbers in hand rather than by
; counting again.
;
; Included by DOSMAIN.ASM after INT21.INC.
;=====================================================================

;---------------------------------------------------------------------
; rcy_delete - delete, or keep, the file fat_search just found.
;
;   The directory context is the file's directory, EBX = the entry's
;   index in it, ESI -> the entry, and [lfn_ok]/[lfn_first]/lfn_buf
;   still describe its long name.  [rcy_pnames]/[rcy_pcnt] = that
;   directory's path, as 11-byte canonical components from the root.
;   [rcy_perm] = 1 means do not keep it.  The caller has already made
;   every refusal (directory, read-only, mounted image).
;
;   -> CF with AX = the error.  Anything is trashed; a caller that
;      wants its context, its EBX or [srch_attr] back saves them.
;---------------------------------------------------------------------
rcy_delete:
        mov     eax,[crit_nfail]        ; see rcy_giveup
        mov     [rcy_nfail],eax

        ; everything the plain delete needs, before anything moves
        mov     [rcy_slot],ebx
        push    esi
        mov     edi,OFFSET rcy_ent
        mov     ecx,8
        rep     movsd
        pop     esi
        call    ctx_save
        mov     [rcy_disroot],al
        mov     [rcy_dstart],edx
        mov     al,[lfn_ok]
        mov     [rcy_haslfn],al
        mov     eax,[lfn_first]
        mov     [rcy_lfirst],eax

        cmp     byte ptr [rcy_perm],0
        jne     rcy_plain
        cmp     byte ptr [undel_on],0
        je      rcy_plain
        cmp     byte ptr [vol_fs],FS_FAT
        jne     rcy_plain

        ; a temporary file?
        mov     edi,OFFSET rcy_temps
ydl_tmp:
        cmp     byte ptr [edi],0
        je      ydl_nottmp
        mov     al,[rcy_ent+8]
        cmp     al,[edi]
        jne     ydl_tnext
        mov     al,[rcy_ent+9]
        cmp     al,[edi+1]
        jne     ydl_tnext
        mov     al,[rcy_ent+10]
        cmp     al,[edi+2]
        je      rcy_plain
ydl_tnext:
        add     edi,3
        jmp     short ydl_tmp
ydl_nottmp:

        ; from inside \RECYCLED?
        cmp     dword ptr [rcy_pcnt],0
        je      ydl_notbin
        mov     esi,[rcy_pnames]
        mov     edi,OFFSET rcy_dname
        mov     ecx,11
        repe    cmpsb
        je      rcy_plain
ydl_notbin:

        ; THE RECORD, built now while the path components are still
        ; the caller's - everything below resolves paths of its own.
        mov     edi,OFFSET rcy_rec
        xor     eax,eax
        mov     ecx,UDR_LEN / 4
        rep     stosd
        mov     byte ptr [rcy_rec+UDR_FLAGS],UDRF_USED
        mov     al,[rcy_ent+DE_ATTR]
        mov     [rcy_rec+UDR_ATTR],al
        mov     eax,dword ptr [rcy_ent+DE_SIZE]
        mov     dword ptr [rcy_rec+UDR_SIZE],eax
        mov     esi,OFFSET rcy_ent
        call    de_getclus
        mov     dword ptr [rcy_rec+UDR_CLUS],eax
        call    get_dostime
        mov     word ptr [rcy_rec+UDR_DTIME],ax
        call    get_dosdate
        mov     word ptr [rcy_rec+UDR_DDATE],ax

        mov     esi,OFFSET rcy_ent      ; "NAME.EXT"
        mov     ecx,1
        mov     edi,OFFSET rcy_rec+UDR_SHORT
        call    names_string

        mov     esi,[rcy_pnames]        ; "\DIR\SUB", if it fits
        mov     ecx,[rcy_pcnt]
        call    names_len
        cmp     eax,UDR_DIRMAX - 2      ; the leading '\' and the NUL
        jae     rcy_plain
        mov     byte ptr [rcy_rec+UDR_DIR],'\'
        mov     edi,OFFSET rcy_rec+UDR_DIR+1
        call    names_string

        cmp     byte ptr [rcy_haslfn],0
        je      ydl_nolong
        mov     esi,OFFSET lfn_buf
        mov     edi,OFFSET rcy_rec+UDR_LONG
        mov     ecx,UDR_LONGMAX - 1
ydl_lcopy:
        mov     al,[esi]
        or      al,al
        jz      ydl_nolong
        mov     [edi],al
        inc     esi
        inc     edi
        loop    ydl_lcopy
ydl_nolong:

        ; how many clusters it holds, by its size
        mov     eax,[fat_spc]
        shl     eax,9
        mov     [rcy_clbytes],eax
        mov     eax,dword ptr [rcy_ent+DE_SIZE]
        call    rcy_clus
        mov     [rcy_need],eax

        call    rcy_open                ; \RECYCLED and its index
        jc      rcy_giveup
        call    rcy_cached              ; what the last delete left, if
        jnc     ydl_scanned             ; nothing has written since
        call    rcy_rescan
        jc      rcy_giveup
ydl_scanned:

        ; THE ALLOWANCE: are there as many free clusters as the kept
        ; files, this one included, would need?
        call    fat_freecount
        mov     [rcy_free],eax
        mov     eax,[rcy_bin]
        add     eax,[rcy_need]
        call    rcy_want
        cmp     eax,[rcy_free]
        jbe     ydl_fits

        ; Would it fit with nothing else kept?  If not, it is bigger
        ; than the allowance and is not kept either.
        mov     eax,[rcy_need]
        call    rcy_want
        mov     edx,[rcy_free]
        add     edx,[rcy_bin]
        cmp     eax,edx
        ja      rcy_giveup

        ; then the oldest go, one at a time, until it does.  Each one's
        ; clusters leave the kept total and its record becomes a free
        ; one; the next oldest is already in rcy_olds.
ydl_purge:
        call    rcy_oldest              ; -> EAX = its record
        jc      rcy_giveup
        or      eax,eax
        jz      rcy_giveup              ; nothing left to let go of
        call    rcy_purge               ; -> EAX = clusters freed
        jc      rcy_giveup
        add     [rcy_free],eax
        mov     eax,dword ptr [rcy_head+UDR_SIZE]
        call    rcy_clus
        sub     [rcy_bin],eax
        call    rcy_olddrop
        mov     eax,[rcy_bin]
        add     eax,[rcy_need]
        call    rcy_want
        cmp     eax,[rcy_free]
        ja      ydl_purge

ydl_fits:
        call    rcy_slotget             ; where its record goes
        jc      rcy_giveup

        ; ITS NAME IN \RECYCLED: 'D', the sequence number in seven hex
        ; digits, and its own extension.  A file of that name may be
        ; there already - put in by hand, or left by a record that was
        ; since overwritten - so each candidate is looked for first,
        ; unless its number is above every D name the directory has
        ; (rcy_dmax), when there is nothing it could collide with.
        mov     dword ptr [rcy_tries],64
ydl_name:
        dec     dword ptr [rcy_tries]
        jz      rcy_giveup
        mov     eax,[rcy_seq]
        mov     dword ptr [rcy_rec+UDR_SEQ],eax
        inc     dword ptr [rcy_seq]
        call    rcy_mkname
        and     eax,0FFFFFFFh           ; the seven digits the name has
        cmp     eax,[rcy_dmax]
        ja      ydl_named
        mov     eax,[rcy_rdir]
        call    ctx_chain
        mov     byte ptr [srch_attr],ATTR_DIR
        mov     dword ptr [srch_long],0
        mov     byte ptr [srch_lonly],0
        xor     ebx,ebx
        mov     edi,OFFSET rcy_rec+UDR_STORED
        call    fat_search
        jnc     ydl_name
ydl_named:

        ; the record, and the header's next number, before the move -
        ; a record whose file never arrived is harmless, and UNDELETE
        ; says "missing"; a file with no record is space nobody can
        ; see
        mov     eax,[rcy_seq]
        mov     dword ptr [rcy_hdr+UDH_NEXTSEQ],eax
        xor     eax,eax
        mov     edi,OFFSET rcy_hdr
        mov     ecx,UDH_NEXTSEQ + 4
        call    rcy_write
        jc      rcy_giveup

        ; The record is written from the cluster the last one ended in,
        ; when the index is still the one that was (rcy_cached), rather
        ; than by a walk of its chain from the front - which on the end
        ; of a long index was a fat_next per kilobyte of it, every time.
        ; file_wchunk goes back to the front itself for a record before
        ; that cluster.
        cmp     byte ptr [rcy_seedok],0
        je      ydl_noseed
        mov     eax,[rcy_ccidx]
        mov     dword ptr [rcy_sft+SFT_HANDLE],eax      ; (the cluster's
        mov     eax,[rcy_ccclus]                        ; place in the
        mov     dword ptr [rcy_sft+SFT_CURCLUS],eax     ; chain)
ydl_noseed:
        mov     eax,[rcy_slotrec]
        mov     edi,OFFSET rcy_rec
        mov     ecx,UDR_LEN
        call    rcy_write
        jc      rcy_giveup
        call    rcy_added               ; the summary learns of it
        mov     eax,dword ptr [rcy_sft+SFT_HANDLE]
        mov     [rcy_ccidx],eax
        mov     eax,dword ptr [rcy_sft+SFT_CURCLUS]
        mov     [rcy_ccclus],eax
        mov     eax,dword ptr [rcy_sft+SFT_CLUSTER]
        mov     [rcy_cclus],eax         ; the index as the next delete
        mov     eax,dword ptr [rcy_sft+SFT_SIZE]
        mov     [rcy_csize],eax         ; will find it
        call    rcy_close

        ; THE MOVE.  The entry goes into \RECYCLED whole - clusters,
        ; size, stamp, attributes - with the new name over the old.  In
        ; the first free entry, which is not below rcy_dfree.
        mov     eax,[rcy_rdir]
        call    ctx_chain
        mov     ebx,[rcy_dfree]
        call    fat_findfrom
        jc      ydl_unrecord
        mov     [rcy_dhere],ebx
        mov     edi,esi
        push    esi
        mov     esi,OFFSET rcy_ent
        mov     ecx,8
        rep     movsd
        pop     edi
        mov     esi,OFFSET rcy_rec+UDR_STORED
        mov     ecx,11
        rep     movsb
        call    fat_dirupdate
        jc      ydl_ioerr
        mov     eax,[rcy_dhere]         ; nothing free below the next one
        inc     eax
        mov     [rcy_dfree],eax
        mov     eax,[rcy_oaddi]         ; and if it went on the end of
        cmp     eax,-1                  ; rcy_olds, there is where its
        je      ydl_leave               ; entry is
        lea     eax,[eax+eax*2]
        mov     ecx,[rcy_dhere]
        mov     dword ptr [rcy_olds+eax*4+8],ecx
ydl_leave:

        ; ...and leaves where it was: long name first, then the entry
        mov     al,[rcy_disroot]
        mov     edx,[rcy_dstart]
        call    ctx_restore
        call    rcy_tomb
        jc      ydl_ioerr
        mov     byte ptr [esi],0E5h
        call    fat_dirupdate
        jc      ydl_ioerr
        call    fat_flush
        jc      ydl_ioerr

        ; Kept.  The summary stands for the index as it is now, and goes
        ; on standing until something else writes (rcy_cached).
        mov     al,[cur_vol]
        mov     [rcy_cvol],al
        mov     eax,[rcy_wgen]
        mov     [rcy_cgen],eax
        mov     byte ptr [rcy_cok],1
        clc
        ret

; \RECYCLED would not take the entry.  The record goes again and the
; file is deleted as it would have been without any of this.
ydl_unrecord:
        mov     byte ptr [rcy_cok],0
        call    rcy_open
        jc      rcy_plain
        mov     byte ptr [rcy_rec+UDR_FLAGS],0
        mov     eax,[rcy_slotrec]
        mov     edi,OFFSET rcy_rec
        mov     ecx,1
        call    rcy_write
        jmp     short rcy_giveup
ydl_ioerr:
        mov     byte ptr [rcy_cok],0
        mov     ax,ERR_ACCESS
        stc
        ret

; rcy_giveup - close the index if it is open, and delete the file -
;              unless keeping it failed because the disk refused, the
;              user was asked, and the answer was Fail.  The delete is
;              writes to the same disk, so trying it would only ask the
;              same question again; the caller gets "access denied",
;              which is what a plain delete answered Fail returns too
;              (and 41h answers 2 for both, as MS-DOS 6.22 does: fn41).
rcy_giveup:
        mov     byte ptr [rcy_cok],0    ; the summary may be part-way
        call    rcy_close
        mov     eax,[crit_nfail]
        cmp     eax,[rcy_nfail]
        je      rcy_plain
        mov     ax,ERR_ACCESS
        stc
        ret

;---------------------------------------------------------------------
; rcy_plain - the delete there always was: the long name, the chain,
;             the entry.  Works from what rcy_delete saved, so it may
;             be reached after anything.
;---------------------------------------------------------------------
rcy_plain:
        mov     al,[rcy_disroot]
        mov     edx,[rcy_dstart]
        call    ctx_restore
        call    rcy_tomb
        jc      ypl_nofile
        call    de_getclus
        call    fat_freechain
        mov     byte ptr [esi],0E5h
        call    fat_dirupdate
        jc      ypl_deny
        call    fat_flush
        jc      ypl_deny
        mov     dword ptr [clusbuf_clus],-1     ; cached data now stale
        clc
        ret
ypl_nofile:
        mov     ax,ERR_NOFILE
        stc
        ret
ypl_deny:
        mov     ax,ERR_ACCESS
        stc
        ret

;---------------------------------------------------------------------
; rcy_tomb - the saved entry's long-name chain goes, and ESI -> the
;            entry itself.  The context must be its directory.  CF if
;            the entry cannot be reached.
;
; lfn_tomb works from what the last fat_search left, and a great deal
; has searched since, so the chain is put back from what was saved -
; the same repair f56_tomb makes for a rename.
;---------------------------------------------------------------------
rcy_tomb:
        mov     ebx,[rcy_slot]
        cmp     byte ptr [rcy_haslfn],0
        je      ytb_seek
        mov     eax,[rcy_lfirst]
        mov     [lfn_first],eax
        mov     byte ptr [lfn_ok],1
        call    lfn_tomb
ytb_seek:
        mov     ebx,[rcy_slot]
        call    dir_seek
        ret

;---------------------------------------------------------------------
; rcy_open - find \RECYCLED on the loaded volume, making it if need
;            be, then UNDELETE.DAT in it, making that too.  The index
;            is opened on rcy_sft, a handle that belongs to no program,
;            and its header is read into rcy_hdr.  CF if any of it
;            cannot be had.
;---------------------------------------------------------------------
rcy_open:
        mov     dword ptr [rcy_sft+SFT_FLAGS],0
        call    rcy_finddir
        jnc     yop_have
        mov     al,[cur_vol]            ; "X:\RECYCLED", hidden and system
        add     al,'A'
        mov     [rcy_mkpath],al
        mov     esi,OFFSET rcy_mkpath
        mov     byte ptr [mk_attr],ATTR_DIR OR ATTR_HIDDEN OR ATTR_SYSTEM
        call    mkdir_core
        jc      yop_fail
        call    rcy_finddir
        jc      yop_fail
yop_have:
        test    byte ptr [esi+DE_ATTR],ATTR_DIR
        jz      yop_fail                ; a FILE called RECYCLED
        call    de_getclus
        or      eax,eax
        jz      yop_fail
        mov     [rcy_rdir],eax
        call    ctx_chain

        mov     byte ptr [srch_attr],0
        mov     dword ptr [srch_long],0
        mov     byte ptr [srch_lonly],0
        xor     ebx,ebx
        mov     edi,OFFSET rcy_iname
        call    fat_search
        jnc     yop_open

        ; no index yet: an empty file, hidden and system like its
        ; directory
        call    fat_findfree
        jc      yop_fail
        push    esi
        mov     edi,esi
        xor     eax,eax
        mov     ecx,8
        rep     stosd
        pop     esi
        push    esi
        mov     edi,esi
        mov     esi,OFFSET rcy_iname
        mov     ecx,11
        rep     movsb
        pop     esi
        mov     byte ptr [esi+DE_ATTR],ATTR_ARCHIVE OR ATTR_HIDDEN OR ATTR_SYSTEM
        call    get_dostime
        mov     [esi+DE_TIME],ax
        call    get_dosdate
        mov     [esi+DE_DATE],ax
        call    fat_dirupdate
        jc      yop_fail

yop_open:
        ; the handle, filled in as open_core fills one
        mov     edi,OFFSET rcy_sft
        push    esi
        push    edi
        xor     eax,eax
        mov     ecx,SFT_LEN / 4
        rep     stosd
        pop     edi
        pop     esi
        mov     dword ptr [edi+SFT_FLAGS],SFTF_INUSE
        mov     dword ptr [edi+SFT_MODE],2
        call    de_getclus
        mov     [edi+SFT_CLUSTER],eax
        mov     [edi+SFT_CURCLUS],eax
        mov     eax,[esi+DE_SIZE]
        mov     [edi+SFT_SIZE],eax
        mov     eax,[esi+DE_TIME]
        mov     [edi+SFT_TIME],eax
        mov     [edi+SFT_DIRENT],ebx
        mov     esi,edi
        call    sft_setdir              ; the context is \RECYCLED

        ; A NEW INDEX GETS ITS HEADER; an old one must have ours
        cmp     dword ptr [rcy_sft+SFT_SIZE],UDR_LEN
        jae     yop_readhdr
        mov     edi,OFFSET rcy_hdr
        xor     eax,eax
        mov     ecx,UDR_LEN / 4
        rep     stosd
        mov     esi,OFFSET rcy_magic
        mov     edi,OFFSET rcy_hdr
        mov     ecx,8
        rep     movsb
        mov     word ptr [rcy_hdr+UDH_VERSION],1
        mov     word ptr [rcy_hdr+UDH_RECLEN],UDR_LEN
        mov     dword ptr [rcy_hdr+UDH_NEXTSEQ],1
        xor     eax,eax
        mov     edi,OFFSET rcy_hdr
        mov     ecx,UDR_LEN
        call    rcy_write
        jc      yop_fail
yop_readhdr:
        xor     eax,eax
        mov     edi,OFFSET rcy_hdr
        mov     ecx,UDH_NEXTSEQ + 4
        call    rcy_read
        jc      yop_fail
        mov     esi,OFFSET rcy_magic
        mov     edi,OFFSET rcy_hdr
        mov     ecx,8
        repe    cmpsb
        jne     yop_fail
        cmp     word ptr [rcy_hdr+UDH_RECLEN],UDR_LEN
        jne     yop_fail
        mov     eax,dword ptr [rcy_hdr+UDH_NEXTSEQ]
        mov     [rcy_seq],eax
        clc
        ret
yop_fail:
        call    rcy_close
        stc
        ret

; rcy_finddir - \RECYCLED in the root: ESI -> its entry, CF if absent
rcy_finddir:
        call    ctx_root
        mov     byte ptr [srch_attr],ATTR_DIR
        mov     dword ptr [srch_long],0
        mov     byte ptr [srch_lonly],0
        xor     ebx,ebx
        mov     edi,OFFSET rcy_dname
        call    fat_search
        ret

;---------------------------------------------------------------------
; rcy_close - put the index's size and chain back in its entry, if it
;             is open.  Registers preserved.
;---------------------------------------------------------------------
rcy_close:
        test    dword ptr [rcy_sft+SFT_FLAGS],SFTF_INUSE
        jz      ycl_out
        push    esi
        mov     esi,OFFSET rcy_sft
        call    sft_close
        pop     esi
ycl_out:
        ret

;---------------------------------------------------------------------
; rcy_read / rcy_write - ECX bytes at record EAX of the index, into or
;                        out of EDI.  CF if they could not all be moved.
;                        Registers preserved.
;---------------------------------------------------------------------
rcy_read:
        pushad
        imul    eax,UDR_LEN
        mov     esi,OFFSET rcy_sft
        mov     [esi+SFT_POS],eax
        push    ecx
        call    file_read
        pop     ecx
        jmp     short yrw_check
rcy_write:
        pushad
        imul    eax,UDR_LEN
        mov     esi,OFFSET rcy_sft
        mov     [esi+SFT_POS],eax
        push    ecx
        call    file_write
        pop     ecx
yrw_check:
        jc      yrw_fail
        cmp     edx,ecx
        jne     yrw_fail                ; end of file, or a full disk
        popad
        clc
        ret
yrw_fail:
        popad
        stc
        ret

;---------------------------------------------------------------------
; THE SUMMARY OF THE INDEX, KEPT FROM ONE DELETE TO THE NEXT
; (2026-11-28).  Every keep used to read the head of every record (the
; total the kept files hold, the oldest one, the first free record) and
; search \RECYCLED from its first entry twice (the name, a free entry);
; with a purge it read the index again after each one and searched for
; the purged file as well.  So the work of one keep grew with the files
; already kept, and DELTREE of 476 files read UNDELETE.DAT some 150,000
; times.  Now rcy_rescan makes a summary, and a keep brings it up to
; date by what it did itself:
;
;   rcy_bin     the clusters the kept files hold
;   rcy_nrec    the records, the header included
;   rcy_olds    the RCY_K oldest kept files, oldest first, as (sequence
;               number, record, entry in \RECYCLED or -1) triples.
;               rcy_omore says there are kept files it does not hold -
;               every one younger than all it does, because a new file
;               is always the youngest
;   rcy_frees   the RCY_K lowest free records, lowest first; rcy_fmore
;               says there are more, all higher
;   rcy_dmax    the highest number a "D" + seven hex digits name in
;               \RECYCLED has; a new name above it cannot be there
;   rcy_dfree   an entry of \RECYCLED with none free below it
;   rcy_ccidx   where in the index's chain the last record ended, and
;   rcy_ccclus  ...in which cluster, for the next record to start from
;
; When a list runs dry and its "more" is set, it is all made again.
;
; IT IS ONLY BELIEVED WHILE NOTHING ELSE HAS WRITTEN.  rcy_wgen moves
; on every write the filesystem makes (disk_write), on every mount and
; vol_forget - INT 26h, INT 13h from a DOS box and 440Dh writes end
; there, and so does every volume when Windows gives the disks back -
; and on a raw write through F1h.  A keep notes the clock when it is
; done; the next one believes the summary only if the clock has not
; moved, the volume is the same, and the index has the same first
; cluster and size.  UNDELETE.EXE restoring a file, a program writing
; anywhere, DELTREE removing a directory: each costs the next delete a
; read of the index and a walk of \RECYCLED, which is what every delete
; cost before.
;---------------------------------------------------------------------
RCY_K           EQU     32
RCY_OLDLEN      EQU     12              ; bytes a rcy_olds triple

; rcy_cached - CF clear if the summary stands for the index rcy_open
;              just opened.  Registers preserved.
rcy_cached:
        push    eax
        cmp     byte ptr [rcy_cok],0
        je      ych_no
        mov     eax,[rcy_wgen]
        cmp     eax,[rcy_cgen]
        jne     ych_no
        mov     al,[cur_vol]
        cmp     al,[rcy_cvol]
        jne     ych_no
        mov     eax,dword ptr [rcy_sft+SFT_CLUSTER]
        cmp     eax,[rcy_cclus]
        jne     ych_no
        mov     eax,dword ptr [rcy_sft+SFT_SIZE]
        cmp     eax,[rcy_csize]
        jne     ych_no
        mov     byte ptr [rcy_seedok],1
        pop     eax
        clc
        ret
ych_no:
        mov     byte ptr [rcy_cok],0
        mov     byte ptr [rcy_seedok],0
        pop     eax
        stc
        ret

; rcy_rescan - the whole summary, from the index and from \RECYCLED.
;              CF on a read error.  The context is left at \RECYCLED.
rcy_rescan:
        call    rcy_scan
        jc      yrs_out
        call    rcy_dscan
yrs_out:
        ret

;---------------------------------------------------------------------
; rcy_scan - read the head of every record: rcy_bin, rcy_nrec, rcy_olds
;            (with no entries known) and rcy_frees.  CF on a read error.
;---------------------------------------------------------------------
rcy_scan:
        mov     byte ptr [rcy_cok],0
        mov     eax,dword ptr [rcy_sft+SFT_SIZE]
        xor     edx,edx
        mov     ecx,UDR_LEN
        div     ecx
        mov     [rcy_nrec],eax
        xor     eax,eax
        mov     [rcy_bin],eax
        mov     [rcy_nold],eax
        mov     [rcy_nfree],eax
        mov     byte ptr [rcy_omore],al
        mov     byte ptr [rcy_fmore],al
        mov     ebx,1                   ; record 0 is the header
ysc_lp:
        cmp     ebx,[rcy_nrec]
        jae     ysc_done
        mov     eax,ebx
        mov     edi,OFFSET rcy_head
        mov     ecx,UDR_SIZE + 4
        call    rcy_read
        jc      ysc_fail
        test    byte ptr [rcy_head+UDR_FLAGS],UDRF_USED
        jnz     ysc_used
        mov     eax,ebx
        call    rcy_freeadd
        jmp     short ysc_next
ysc_used:
        mov     eax,dword ptr [rcy_head+UDR_SIZE]
        call    rcy_clus
        add     [rcy_bin],eax
        mov     eax,dword ptr [rcy_head+UDR_SEQ]
        call    rcy_oldadd
ysc_next:
        inc     ebx
        jmp     short ysc_lp
ysc_done:
        clc
        ret
ysc_fail:
        stc
        ret

;---------------------------------------------------------------------
; rcy_dscan - one walk of \RECYCLED: rcy_dmax, rcy_dfree, and the entry
;             of each file in rcy_olds that has a name of ours.  A name
;             is matched on its number alone; rcy_purge checks the whole
;             name before it believes the entry.  The context is left
;             at \RECYCLED.  Registers preserved.
;---------------------------------------------------------------------
rcy_dscan:
        pushad
        mov     dword ptr [rcy_dmax],0
        mov     dword ptr [rcy_dfree],-1
        mov     eax,[rcy_rdir]
        call    ctx_chain
        xor     ebx,ebx
yds_lp:
        call    dir_seek                ; ESI -> entry EBX, CF past the end
        jc      yds_end
        mov     al,[esi]
        or      al,al
        jz      yds_last                ; this and all after it are free
        cmp     al,0E5h
        je      yds_free
        cmp     byte ptr [esi+DE_ATTR],0Fh
        je      yds_next                ; a piece of a long name
        cmp     al,'D'
        jne     yds_next
        xor     edx,edx                 ; seven hex digits, upper case,
        mov     ecx,7                   ; as rcy_mkname writes them
        lea     edi,[esi+1]
yds_hex:
        mov     al,[edi]
        sub     al,'0'
        cmp     al,9
        jbe     yds_dig
        sub     al,'A' - '0'
        cmp     al,5
        ja      yds_next                ; not a name of ours
        add     al,10
yds_dig:
        shl     edx,4
        or      dl,al
        inc     edi
        loop    yds_hex
        cmp     edx,[rcy_dmax]
        jbe     yds_map
        mov     [rcy_dmax],edx
yds_map:
        mov     ecx,[rcy_nold]          ; one of the oldest?
        mov     edi,OFFSET rcy_olds
yds_old:
        jecxz   yds_next
        mov     eax,[edi]
        and     eax,0FFFFFFFh
        cmp     eax,edx
        jne     yds_onext
        mov     [edi+8],ebx
yds_onext:
        add     edi,RCY_OLDLEN
        dec     ecx
        jmp     short yds_old
yds_free:
        cmp     dword ptr [rcy_dfree],-1
        jne     yds_next
        mov     [rcy_dfree],ebx
yds_next:
        inc     ebx
        jmp     short yds_lp
yds_last:
yds_end:
        cmp     dword ptr [rcy_dfree],-1
        jne     yds_out
        mov     [rcy_dfree],ebx         ; none free: the first entry past
yds_out:                                ; them, which fat_findfrom makes
        popad
        clc                             ; (the compare above can leave CF
        ret                             ; set: dfree is below FFFFFFFFh)

;---------------------------------------------------------------------
; rcy_oldadd - the kept file of record EBX, sequence number EAX, into
;              rcy_olds, if it is among the RCY_K oldest.  On equal
;              numbers the one met first stays first, as the scan this
;              replaced chose.  Registers preserved.
;---------------------------------------------------------------------
rcy_oldadd:
        pushad
        mov     ecx,[rcy_nold]
        cmp     ecx,RCY_K
        jb      yoa_room
        mov     byte ptr [rcy_omore],1  ; one the list will not hold:
        cmp     eax,dword ptr [rcy_olds+(RCY_K-1)*RCY_OLDLEN]
        jae     yoa_out                 ; this one,
        dec     ecx                     ; or the youngest it holds now
        jmp     short yoa_ins
yoa_room:
        inc     dword ptr [rcy_nold]
yoa_ins:
        lea     edi,[ecx+ecx*2]
        lea     edi,[rcy_olds+edi*4]    ; EDI -> the place being filled
yoa_lp:
        cmp     edi,OFFSET rcy_olds
        je      yoa_put
        cmp     eax,dword ptr [edi-RCY_OLDLEN]
        jae     yoa_put
        mov     edx,[edi-12]
        mov     [edi],edx
        mov     edx,[edi-8]
        mov     [edi+4],edx
        mov     edx,[edi-4]
        mov     [edi+8],edx
        sub     edi,RCY_OLDLEN
        jmp     short yoa_lp
yoa_put:
        mov     [edi],eax
        mov     [edi+4],ebx
        mov     dword ptr [edi+8],-1    ; its entry: rcy_dscan's business
yoa_out:
        popad
        ret

;---------------------------------------------------------------------
; rcy_freeadd - record EAX is free: into rcy_frees, if it is among the
;               RCY_K lowest.  Registers preserved.
;
; WHEN THE LIST IS NOT EVERY FREE RECORD (rcy_fmore), the ones it lacks
; are all above its last, and a new one goes in only if it is below
; that last too - or a purge after some records had been taken put a
; high record in while a lower one stayed out, and the next file took
; the high one (found comparing the trace with 0.72's, 2026-11-28).
;---------------------------------------------------------------------
rcy_freeadd:
        pushad
        mov     ecx,[rcy_nfree]
        cmp     byte ptr [rcy_fmore],0
        je      yfa_every
        jecxz   yfa_out                 ; none in it: nothing to be below
        cmp     eax,dword ptr [rcy_frees+ecx*4-4]
        jae     yfa_out                 ; one of those it lacks
        cmp     ecx,RCY_K
        jb      yfa_room
        dec     ecx                     ; full: its last goes to make room
        jmp     short yfa_ins
yfa_every:
        cmp     ecx,RCY_K
        jb      yfa_room
        mov     byte ptr [rcy_fmore],1
        cmp     eax,dword ptr [rcy_frees+(RCY_K-1)*4]
        jae     yfa_out
        dec     ecx
        jmp     short yfa_ins
yfa_room:
        inc     dword ptr [rcy_nfree]
yfa_ins:
        jecxz   yfa_put
        cmp     eax,dword ptr [rcy_frees+ecx*4-4]
        jae     yfa_put
        mov     edx,dword ptr [rcy_frees+ecx*4-4]
        mov     dword ptr [rcy_frees+ecx*4],edx
        dec     ecx
        jmp     short yfa_ins
yfa_put:
        mov     dword ptr [rcy_frees+ecx*4],eax
yfa_out:
        popad
        ret

;---------------------------------------------------------------------
; rcy_oldest - EAX = the record of the oldest kept file, 0 for none,
;              and [rcy_pdir] = its entry in \RECYCLED or -1.  CF on a
;              read error (when the list had to be made again).
;---------------------------------------------------------------------
rcy_oldest:
        mov     dword ptr [rcy_pdir],-1
        cmp     dword ptr [rcy_nold],0
        jne     yod_have
        xor     eax,eax
        cmp     byte ptr [rcy_omore],0
        je      yod_out                 ; none kept: 0, CF clear
        call    rcy_rescan
        jc      yod_out
        xor     eax,eax
        cmp     dword ptr [rcy_nold],0
        je      yod_out
yod_have:
        mov     eax,dword ptr [rcy_olds+8]
        mov     [rcy_pdir],eax
        mov     eax,dword ptr [rcy_olds+4]
        clc
yod_out:
        ret

;---------------------------------------------------------------------
; rcy_olddrop - the oldest has been purged: off the list, and its
;               record into the free ones.  Registers preserved.
;---------------------------------------------------------------------
rcy_olddrop:
        pushad
        mov     ebx,dword ptr [rcy_olds+4]
        mov     ecx,[rcy_nold]
        dec     ecx
        mov     [rcy_nold],ecx
        lea     ecx,[ecx+ecx*2]         ; three dwords a triple
        mov     esi,OFFSET rcy_olds+RCY_OLDLEN
        mov     edi,OFFSET rcy_olds
        rep     movsd
        mov     eax,ebx
        call    rcy_freeadd
        popad
        ret

;---------------------------------------------------------------------
; rcy_slotget - [rcy_slotrec] = where a new record goes: the lowest
;               free record, or the end of the index.  CF on a read
;               error (when the list had to be made again).
;---------------------------------------------------------------------
rcy_slotget:
        cmp     dword ptr [rcy_nfree],0
        jne     ysg_take
        cmp     byte ptr [rcy_fmore],0
        je      ysg_end
        call    rcy_rescan
        jc      ysg_fail
        cmp     dword ptr [rcy_nfree],0
        je      ysg_end
ysg_take:
        pushad
        mov     eax,dword ptr [rcy_frees]
        mov     [rcy_slotrec],eax
        mov     ecx,[rcy_nfree]
        dec     ecx
        mov     [rcy_nfree],ecx
        mov     esi,OFFSET rcy_frees+4
        mov     edi,OFFSET rcy_frees
        rep     movsd
        popad
        clc
        ret
ysg_end:
        push    eax
        mov     eax,[rcy_nrec]
        mov     [rcy_slotrec],eax
        pop     eax
        clc
        ret
ysg_fail:
        ret

;---------------------------------------------------------------------
; rcy_added - the record just written at [rcy_slotrec] joins the
;             summary.  It is the newest kept file there is, so it goes
;             on the end of rcy_olds - if that list holds every kept
;             file and has room - and [rcy_oaddi] says where, -1 if it
;             did not, for the move to fill its entry in.  Its name's
;             number is the highest in \RECYCLED now.  Registers
;             preserved.
;---------------------------------------------------------------------
rcy_added:
        pushad
        mov     dword ptr [rcy_oaddi],-1
        mov     eax,[rcy_slotrec]
        cmp     eax,[rcy_nrec]
        jb      yad_inside
        inc     dword ptr [rcy_nrec]    ; it went on the end
yad_inside:
        mov     eax,[rcy_need]
        add     [rcy_bin],eax
        mov     eax,dword ptr [rcy_rec+UDR_SEQ]
        and     eax,0FFFFFFFh
        cmp     eax,[rcy_dmax]
        jbe     yad_dmax
        mov     [rcy_dmax],eax
yad_dmax:
        cmp     byte ptr [rcy_omore],0
        jne     yad_out
        mov     ecx,[rcy_nold]
        cmp     ecx,RCY_K
        jb      yad_room
        mov     byte ptr [rcy_omore],1
        jmp     short yad_out
yad_room:
        mov     [rcy_oaddi],ecx
        lea     edi,[ecx+ecx*2]
        lea     edi,[rcy_olds+edi*4]
        mov     eax,dword ptr [rcy_rec+UDR_SEQ]
        mov     [edi],eax
        mov     eax,[rcy_slotrec]
        mov     [edi+4],eax
        mov     dword ptr [edi+8],-1
        inc     dword ptr [rcy_nold]
yad_out:
        popad
        ret

;---------------------------------------------------------------------
; rcy_purge - the kept file of record EAX goes for good, and so does
;             its record.  [rcy_pdir] = the entry of \RECYCLED it is
;             thought to be in, -1 if that is not known (rcy_oldest).
;             -> EAX = the clusters that freed (0 if the file was not
;             there to free), CF on an I/O error.
;---------------------------------------------------------------------
rcy_purge:
        mov     [rcy_pidx],eax
        mov     dword ptr [rcy_pfreed],0
        mov     edi,OFFSET rcy_head
        mov     ecx,UDR_STORED + 11
        call    rcy_read
        jc      ypg_fail

        mov     eax,[rcy_rdir]
        call    ctx_chain

        ; where the walk of \RECYCLED saw it - if it is still a file of
        ; that name there - and otherwise a search, as there always was
        mov     ebx,[rcy_pdir]
        cmp     ebx,-1
        je      ypg_search
        call    dir_seek                ; ESI -> the entry
        jc      ypg_search
        test    byte ptr [esi+DE_ATTR],ATTR_DIR OR ATTR_VOLUME
        jnz     ypg_search              ; (a long name's pieces have 08h)
        push    esi
        mov     edi,OFFSET rcy_head+UDR_STORED
        mov     ecx,11
        repe    cmpsb
        pop     esi
        je      ypg_found
ypg_search:
        mov     byte ptr [srch_attr],0
        mov     dword ptr [srch_long],0
        mov     byte ptr [srch_lonly],0
        xor     ebx,ebx
        mov     edi,OFFSET rcy_head+UDR_STORED
        call    fat_search
        jc      ypg_record              ; gone already: only the record
ypg_found:
        cmp     ebx,[rcy_dfree]         ; its entry is free in a moment,
        jae     ypg_above               ; and may be the lowest one
        mov     [rcy_dfree],ebx
ypg_above:
        call    de_getclus
        call    fat_freechain
        mov     byte ptr [esi],0E5h
        call    fat_dirupdate
        jc      ypg_fail
        mov     dword ptr [clusbuf_clus],-1
        mov     eax,dword ptr [rcy_head+UDR_SIZE]
        call    rcy_clus
        mov     [rcy_pfreed],eax
ypg_record:
        mov     byte ptr [rcy_head+UDR_FLAGS],0
        mov     eax,[rcy_pidx]
        mov     edi,OFFSET rcy_head
        mov     ecx,1
        call    rcy_write
        jc      ypg_fail
        mov     eax,[rcy_pfreed]
        clc
        ret
ypg_fail:
        stc
        ret

;---------------------------------------------------------------------
; rcy_mkname - rcy_rec's UDR_STORED from the number in EAX and the
;              extension of rcy_ent: "D" + seven hex digits + the ext.
;---------------------------------------------------------------------
rcy_mkname:
        pushad
        mov     edi,OFFSET rcy_rec+UDR_STORED
        mov     byte ptr [edi],'D'
        mov     edx,eax
        shl     edx,4                   ; seven digits: the top nibble goes
        mov     ecx,7
ymn_lp:
        rol     edx,4
        mov     al,dl
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     ymn_dig
        add     al,'A' - '9' - 1
ymn_dig:
        inc     edi
        mov     [edi],al
        loop    ymn_lp
        mov     ax,word ptr [rcy_ent+8]
        mov     word ptr [rcy_rec+UDR_STORED+8],ax
        mov     al,[rcy_ent+10]
        mov     [rcy_rec+UDR_STORED+10],al
        popad
        ret

;---------------------------------------------------------------------
; rcy_clus - EAX = a size in bytes -> EAX = the clusters it takes on
;            this volume.  [rcy_clbytes] must be set.
;---------------------------------------------------------------------
rcy_clus:
        push    ecx
        push    edx
        xor     edx,edx
        mov     ecx,[rcy_clbytes]
        div     ecx
        or      edx,edx
        jz      ycs_out
        inc     eax
ycs_out:
        pop     edx
        pop     ecx
        ret

;---------------------------------------------------------------------
; rcy_want - EAX = clusters kept -> EAX = the free clusters there must
;            be for that to be within the allowance:
;            ceil( kept * (100 - PCT) / PCT ).  Cannot overflow - a
;            FAT32 volume has under 2^28 clusters.
;---------------------------------------------------------------------
rcy_want:
        push    ecx
        push    edx
        mov     ecx,100 - UNDEL_PCT
        mul     ecx
        mov     ecx,UNDEL_PCT
        div     ecx
        or      edx,edx
        jz      ywt_out
        inc     eax
ywt_out:
        pop     edx
        pop     ecx
        ret
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; State
;=====================================================================
undel_on    db  1                       ; UNDELETE=ON|OFF
rcy_perm    db  0                       ; this delete is not to be kept
rcy_disroot db  0                       ; the file's directory, as
rcy_haslfn  db  0                       ; ctx_save gives it, and whether
rcy_dstart  dd  0                       ; it had a long name
rcy_lfirst  dd  0                       ; ...whose chain starts here
rcy_slot    dd  0                       ; the entry's index
rcy_pnames  dd  0                       ; the directory's path, as the
rcy_pcnt    dd  0                       ; caller has it
rcy_rdir    dd  0                       ; \RECYCLED's first cluster
rcy_clbytes dd  0
rcy_need    dd  0                       ; clusters: this file,
rcy_bin     dd  0                       ; ...the kept ones,
rcy_free    dd  0                       ; ...and the free ones
rcy_nrec    dd  0                       ; records, the header included
rcy_slotrec dd  0                       ; where the new record goes
rcy_seq     dd  0                       ; the next sequence number
rcy_tries   dd  0
rcy_pidx    dd  0
rcy_pfreed  dd  0
rcy_nfail   dd  0                       ; crit_nfail when this delete began

; the summary of the index (see rcy_cached) and the clock it goes by
rcy_wgen    dd  0                       ; moves on every write (disk_write,
                                        ; fat_mount, vol_forget, F1h raw)
rcy_cgen    dd  0                       ; rcy_wgen when the summary was right
rcy_cclus   dd  0                       ; the index's first cluster and
rcy_csize   dd  0                       ; size then
rcy_nold    dd  0                       ; triples in rcy_olds
rcy_nfree   dd  0                       ; records in rcy_frees
rcy_dmax    dd  0                       ; highest D-name number in \RECYCLED
rcy_dfree   dd  0                       ; no free entry there below this
rcy_ccidx   dd  0                       ; where the last record ended: its
rcy_ccclus  dd  0                       ; cluster's place, and the cluster
rcy_pdir    dd  -1                      ; the entry rcy_purge tries first
rcy_oaddi   dd  -1                      ; where rcy_added put the new file
rcy_dhere   dd  0                       ; the entry the move took
rcy_cok     db  0                       ; there is a summary
rcy_cvol    db  0                       ; ...of the index on this volume
rcy_omore   db  0                       ; kept files rcy_olds does not hold
rcy_fmore   db  0                       ; free records rcy_frees does not
rcy_seedok  db  0                       ; rcy_cached believed it this time
            db  0,0,0
rcy_olds    dd  RCY_K * 3 dup(0)        ; (sequence, record, entry), oldest
                                        ; first
rcy_frees   dd  RCY_K dup(0)            ; free records, lowest first

rcy_temps   db  'TMP', '$$$', 0         ; extensions that are never kept
rcy_dname   db  'RECYCLED   '
rcy_iname   db  'UNDELETEDAT'
rcy_magic   db  'PMUNDEL', 1Ah
rcy_mkpath  db  'X:\RECYCLED', 0
            db  0,0,0
rcy_ent     db  32 dup(0)               ; the entry, as it was
rcy_head    db  32 dup(0)               ; one record's head, scanning
rcy_sft     db  SFT_LEN dup(0)          ; the index's handle
rcy_rec     db  UDR_LEN dup(0)          ; the record being written
rcy_hdr     db  UDR_LEN dup(0)          ; the index's header
_DDATA  ENDS
_DOS    SEGMENT
