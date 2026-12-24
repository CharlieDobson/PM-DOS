;=====================================================================
; FCB.INC - the file control block API: 0Fh-17h, 21h-24h, 27h-29h
;
; The oldest half of the DOS file interface, and the last one PM-DOS
; did not have.  A program written before 1983 - and a surprising
; number written long after, because the API never went away - does
; not know what a handle is: it hands DOS a 37-byte structure of its
; own, DOS fills the rest of it in, and every later call finds the
; file by being given that same structure back.
;
; THE WHOLE DIFFICULTY IS THAT THE STRUCTURE IS THE CALLER'S.  A
; handle is a number the kernel chose and can look up in a table it
; owns; an FCB is memory a program allocated, may copy, may hand to a
; child, may forget about entirely, and will certainly still be
; holding when the kernel has long since given the table entry to
; somebody else.  So the kernel cannot simply put a pointer in it and
; trust what comes back.  What it puts there instead is an INDEX AND
; A CLAIM ID (see SFT_STAMP in PMDOS.INC), and when the id does not
; match, the file is opened again from the name the FCB is still
; carrying.  That is not a workaround for having a small table - real
; DOS does exactly the same thing, and its FCBS= statement exists to
; size the pool this recycling runs over.  A program that opens forty
; FCBs and closes none of them is not misbehaving; it is using the
; API the way the API was meant to be used, and a kernel that refuses
; the thirty-third is a kernel it does not run on.
;
; WHAT IS DELIBERATELY NOT HERE:
;
;   - A read from an FCB open on CON gives raw characters rather than
;     an edited line.  The handle API's 3Fh has the line editor and
;     this does not; a CP/M-era program reading the console through
;     an FCB gets what INT 21h/07h would give it.  Stated because it
;     is a choice, not an oversight - the editor is a hundred lines
;     inside 3Fh's console branch and nothing has ever asked for it
;     through this door.
;
;   - The 05h-means-E5h name convention is honoured where it matters
;     (a search compares the FCB's bytes against the directory's, and
;     both hold 05h, so they match) and NOT where it does not: 0Fh and
;     16h render the FCB back into a path for the resolver, and a name
;     whose first byte is 05h renders as a control character the path
;     parser will refuse.  A file whose real name begins with E5h can
;     therefore be found and deleted through an FCB but not opened
;     through one.  It costs a line to say so and would cost a
;     special case in the resolver to fix, for a filename nobody has.
;
; Included by DOSMAIN.ASM LAST, after RING3.INC: fcb_room asks how big
; the running program's slot is, and r3_base is declared in there.
;=====================================================================

; Where a rename FCB keeps the second name.  There is no separate
; structure for it - 17h simply reads eleven more bytes out of the
; middle of the FCB, at the offset the file size and the date would
; be in an open one.
FCB_NEWNAME     EQU     11h

; The search continuation record 11h writes into the caller's FCB, on
; top of the name it was just given.  REAL DOS DOES THIS TOO and it is
; not tidiness: 12h is handed the FCB and nothing else, so the only
; place the state can live is inside it.  A program that keeps its
; pattern somewhere else and re-fills the FCB between calls is a
; program that searches the first file for ever, on any DOS.
FSC_DRV         EQU     01h             ; db - the drive being searched
FSC_PAT         EQU     02h             ; 11 bytes - the pattern
FSC_IDX         EQU     0Dh             ; dw - the next entry to look at
FSC_ATTR        EQU     0Fh             ; db - the search attribute
FSC_ROOT        EQU     10h             ; db - directory context: is it the root
FSC_START       EQU     11h             ; dd - directory context: where it starts
; ON A SHARE (f11_net) the driver keeps the listing: FSC_ROOT says so,
; FSC_START holds the listing's id and FSC_IDX the next entry in it.
FSCR_NET        EQU     2

; The room for a name the driver lists (REDIR.INC NR_NAME: 16 bytes).
FQ_ONELEN       EQU     16

;=====================================================================
; 0Fh - open a file (or a device) through an FCB
;
; There is no access mode in an FCB, so everything is opened for both
; reading and writing, which is what DOS has always done here.
;
; A NAME WITH A WILDCARD OPENS THE FIRST FILE IT MATCHES (fcb_path), and
; a directory is not there for an FCB that did not ask for directories
; (fcb_hidden): MS-DOS 6.22, measured (FCB2.TXT).
;=====================================================================
fn0F:
        mov     edx,[ebp+F_EDX]
        call    fcb_get
        call    fcb_wild                ; a wildcard: fcb_path's search
        jz      f0F_path                ; judges what it finds
        mov     ax,ERR_NOFILE
        call    fcb_hidden              ; hidden, system or a directory, not
        jc      f0F_bad                 ; asked for: not there for this FCB
f0F_path:
        call    fcb_path
        jc      f0F_bad
        mov     eax,2                   ; read and write
        call    fcb_openx               ; -> AX = index, ESI = the entry
        jc      f0F_bad
        movzx   ebx,ax
        mov     edi,esi
        call    fcb_adopt               ; the FCB remembers which entry...
        call    fcb_fill                ; ...and what is in the file
        jmp     fcb_ok
f0F_bad:
        jmp     fcb_fail

;=====================================================================
; 10h - close an FCB
;
; The close has to find the file even when the entry it was open on
; has since been recycled, because closing is exactly when the size
; and the timestamp are written back.  fcb_bind will re-open it if
; that has happened, which costs a directory search and gets the
; right answer instead of a fast wrong one.
;
; BUT NOT ON A SHARE: the server has the size and the time already, so
; an FCB there that is no longer open - closed, or recycled - has
; nothing to close and is answered AL = 0 at once, as DOS answers it
; (DOS4SRC dos\fcbio.asm, $FCB_Close: no SFT is regenerated for a
; network FCB's close, and the close says it went well).
;
; NOR WITH SHARE: AL = 0 and 59h as it was, locus too, as $FCB_Close
; answers with the sharer present, where FCBRegen makes no entry
; (DOS4SRC dos\fcbio.asm), and MS-DOS 6.22 with SHARE answers, the file
; deleted or not (measured, FCB3.TXT C2; FCB35.TXT).  It said FFh and 2
; until 2026-12-20, and until 2026-12-21 it opened the file again,
; which left 59h's locus at 2.
;
; NOR WITHOUT IT, FOR AN FCB NOT WRITTEN SINCE ITS OPEN (FCBR_WROTE):
; the same answer, as MS-DOS 6.22 without SHARE gives it for one whose
; file was deleted (measured, FCB35.TXT).  One that was written is
; opened again and closed, FFh and 2 if the file is gone, as FCBRegen
; makes its entry again, dirty (FCB3.TXT C3).  RMDOS's fn10 is the
; same (FBB_WROTE).  Every one was opened again until 2026-12-21.
;=====================================================================
fn10:
        mov     edx,[ebp+F_EDX]
        call    fcb_get
        call    fcb_bound               ; still open on its entry?
        jnc     f10_have
        call    fcb_netdrv              ; a share's that is not: nothing
        jnc     fcb_ok                  ; to close
        cmp     byte ptr [share_on],0
        jne     fcb_ok
        mov     esi,[fq_ptr]
        test    byte ptr [esi+FCBR_DRV],FCBR_WROTE
        jz      fcb_ok
        call    fcb_bind
        jc      fcb_fail                ; AX = why (fcb_reopen)
f10_have:
        mov     esi,edi
        call    sft_close
        call    fcb_unbind
        cmp     byte ptr [sc_gone],0
        jne     f10_gone
        jmp     fcb_ok
        ; THE ENTRY NO LONGER THE FILE'S: FFh, and the 2 the close noted
        ; for 59h (sc_body), as MS-DOS 6.22's $FCB_Close answers it
        ; (DOS4SRC dos\fcbio.asm; measured, LOC5.TXT item 4).  It said 0.
f10_gone:
        mov     byte ptr [ebp+F_EAX],0FFh
        jmp     i21_ok

;=====================================================================
; 11h - find first, 12h - find next
;
; The answer goes to the DTA as an UNOPENED FCB: the drive byte and
; then the directory entry itself, all thirty-two bytes of it, which
; is why a program can hand the result straight back to 0Fh.  An
; extended FCB in, an extended FCB out - seven bytes of hat first, and
; the search attribute is what makes a volume label or a directory
; findable at all.
;
; ON A SHARE THE DRIVER LISTS THE DIRECTORY (f11_net, 2026-12-13): it
; failed there with 59h 18 until then, as every FCB call did on a share.
;=====================================================================
fn11:
        mov     edx,[ebp+F_EDX]
        call    fcb_get
        call    fcb_netdrv              ; AL = a share's drive
        jnc     f11_net
        call    fcb_setdir              ; the drive's current directory
        jc      f11_none
        call    fcb_pat                 ; fq_name = the pattern
        mov     al,[fq_attr]
        or      al,SRCH_FILTER          ; a DIRECTORY search: hidden and
        mov     [srch_attr],al          ; system stay out unless asked for
        call    srch_labelroot          ; the label alone: in the root
        xor     ebx,ebx                 ; from the top
        jmp     short f11_go

fn12:
        mov     edx,[ebp+F_EDX]
        call    fcb_get
        mov     esi,[fq_ptr]
        movzx   eax,byte ptr [esi+FSC_DRV]
        mov     [fq_drv],al
        dec     eax                     ; the record keeps it 1-based
        call    net_drive_present       ; a share's listing (f11_net)
        jnc     f12_net
        call    vol_select
        jc      f11_none

        push    esi                     ; the pattern 11h left behind
        add     esi,FSC_PAT
        mov     edi,OFFSET fq_name
        mov     ecx,11
        rep     movsb
        pop     esi

        mov     al,[esi+FSC_ATTR]
        mov     [srch_attr],al
        mov     al,[esi+FSC_ROOT]       ; and the directory it was in
        mov     edx,[esi+FSC_START]
        call    ctx_restore
        movzx   ebx,word ptr [esi+FSC_IDX]

f11_go:
        mov     dword ptr [srch_long],0 ; an FCB cannot spell a long name,
        mov     byte ptr [srch_lonly],0 ; so this search is pure 8.3
        mov     edi,OFFSET fq_name
        call    fat_search
        jc      f11_nomore

        ; ESI -> the live entry inside the sector cache and EBX is its
        ; index.  Copy it out before anything else touches the disk.
        push    ebx
        mov     edi,OFFSET fq_ent
        mov     ecx,32
        rep     movsb
        pop     ebx
        inc     ebx                     ; where find-next picks up

        ; the continuation record, into the caller's FCB
        mov     esi,[fq_ptr]
        mov     al,[fq_drv]
        mov     [esi+FSC_DRV],al
        mov     [esi+FSC_IDX],bx
        mov     al,[srch_attr]
        mov     [esi+FSC_ATTR],al
        call    ctx_save                ; AL = is-root, EDX = where
        mov     [esi+FSC_ROOT],al
        mov     [esi+FSC_START],edx
        push    esi
        mov     edi,esi
        add     edi,FSC_PAT
        mov     esi,OFFSET fq_name
        mov     ecx,11
        rep     movsb
        pop     esi

        ; and the answer, into the DTA - 33 bytes, or 40 behind an
        ; extended FCB, and measured like any other caller's buffer
f11_dta:
        mov     eax,[dta_ptr]
        mov     ecx,33
        cmp     byte ptr [fq_isx],0
        je      f11_dtalen
        add     ecx,FCBX_LEN
f11_dtalen:
        call    cbuf_ok
        jc      fcb_deny
        mov     edi,[dta_ptr]
        cmp     byte ptr [fq_isx],0
        je      f11_plain
        mov     byte ptr [edi],FCBX_SIG
        mov     dword ptr [edi+1],0     ; five unused bytes...
        mov     byte ptr [edi+5],0
        ; ...THEN THE ATTRIBUTE THE SEARCH WAS GIVEN, not the one found:
        ; MS-DOS 6.22 on a disk and under Microsoft's redirector both
        ; answer a search for 02h with 02h for a plain file too (FCB.TXT,
        ; measured).  It said the entry's attribute, 20h, until 2026-12-13;
        ; the entry's own is in the directory entry that follows.
        mov     al,[fq_attr]
        mov     [edi+FCBX_ATTR],al
        add     edi,FCBX_LEN
f11_plain:
        mov     al,[fq_drv]
        mov     [edi],al
        inc     edi
        mov     esi,OFFSET fq_ent
        mov     ecx,32
        rep     movsb
        jmp     fcb_ok

f11_nomore:
        ; NOTHING (MORE) THERE: 59h says 18, as MS-DOS 6.22 says after
        ; 11h and 12h (KERN4.TXT, K4 W; DOS4SRC search.asm, the search's
        ; own error).  It said 2.
        mov     ax,ERR_NOMORE
        jmp     fcb_fail
f11_none:
        mov     ax,ERR_NOFILE
        jmp     fcb_fail

;---------------------------------------------------------------------
; 11h and 12h on a share.  AL = the drive (fcb_netdrv) for 11h; for 12h
; ESI -> the FCB, whose FSC_DRV names a share.
;
; THE DRIVER LISTS THE DIRECTORY (REDIR_FINDFIRST, as 4Eh's net_find
; asks it) and keeps the listing; 12h needs its id and the index of the
; next entry, and they go in the caller's FCB where a disk's search
; keeps its directory and its entry (FSC_START and FSC_IDX), FSC_ROOT
; saying which kind of search it is.  A drive keeps 32 listings at once
; (SMBFS NET_FIND_LISTS), so a search inside another does not end it.
; The entry goes to the DTA as a disk's does, with cluster 0 - what
; Microsoft's redirector gives (Windows for Workgroups 3.11, measured,
; FCB.TXT) - and the drive in the drive byte, where that redirector
; leaves a stray byte.  Nothing (more) found is 18, at the network's
; locus, as it says.
;---------------------------------------------------------------------
f11_net:
        mov     byte ptr [fq_onnet],2   ; the network's locus (fcb_fail)
        call    fcb_netpat              ; fq_name, fq_path "D:PATTERN"
        mov     al,[fq_attr]
        or      al,SRCH_FILTER          ; hidden and system only if asked
        mov     [srch_attr],al
        call    fcb_netfirst            ; -> fq_ent, fq_lid, fq_lidx
        jc      f11_nfail
        mov     esi,[fq_ptr]            ; the pattern, for the record
        mov     edi,esi
        add     edi,FSC_PAT
        mov     esi,OFFSET fq_name
        mov     ecx,11
        rep     movsb
        jmp     short f11_nfound
f12_net:
        mov     [fq_ndrv],al
        mov     byte ptr [fq_onnet],2
        mov     al,[esi+FSC_ATTR]
        mov     [srch_attr],al
        movzx   eax,word ptr [esi+FSC_IDX]
        mov     [fq_lidx],eax
        mov     eax,[esi+FSC_START]
        mov     [fq_lid],eax
        call    fcb_netnext
        jc      f11_nfail
f11_nfound:
        mov     esi,[fq_ptr]            ; the continuation, into the FCB
        mov     al,[fq_drv]
        mov     [esi+FSC_DRV],al
        mov     eax,[fq_lidx]
        mov     [esi+FSC_IDX],ax
        mov     al,[srch_attr]
        mov     [esi+FSC_ATTR],al
        mov     byte ptr [esi+FSC_ROOT],FSCR_NET
        mov     eax,[fq_lid]
        mov     [esi+FSC_START],eax
        jmp     f11_dta
f11_nfail:
        cmp     ax,ERR_NOFILE           ; the driver's "nothing (more) there"
        jne     fcb_fail
        jmp     f11_nomore

;=====================================================================
; 13h - delete every file matching the FCB
;
; The FCB API's delete takes wildcards where the handle API's 41h
; refuses them, and that is not an inconsistency: 41h is the newer
; call and DOS moved the expansion out into the shell.  Here it has to
; happen in the kernel, because the program passing "*.BAK" has no
; find-first to expand it with.
;
; ON A SHARE TOO (f13_net, 2026-12-13): the driver lists what matches
; and each file is deleted by name.  It failed there until then.
;=====================================================================
fn13:
        mov     edx,[ebp+F_EDX]
        call    fcb_get
        call    fcb_netdrv              ; AL = a share's drive
        jnc     f13_net
        call    fcb_setdir
        jc      f13_none
        call    fcb_pat
        mov     al,[fq_attr]
        or      al,SRCH_FILTER
        mov     [srch_attr],al
        mov     byte ptr [fq_hit],0     ; a file went
        mov     byte ptr [fq_bad],0     ; a file matched and stayed
        xor     ebx,ebx
f13_lp:
        mov     dword ptr [srch_long],0
        mov     byte ptr [srch_lonly],0
        mov     edi,OFFSET fq_name
        call    fat_search
        jc      f13_end

        ; THE CHECKS COME BEFORE THE TOMBSTONING, and 41h has them the
        ; other way round: it calls lfn_tomb and only then discovers
        ; the entry is a directory or read-only, by which time the long
        ; name is already gone from a file that is still there.  Same
        ; two calls, opposite order, and only one of the orders can be
        ; undone.
        test    byte ptr [esi+DE_ATTR],ATTR_DIR
        jnz     f13_next
        ; A READ-ONLY FILE GOES when an extended FCB's attribute asks for
        ; read-only (01h), as DOS_DELETE deletes it then (DOS4SRC dos\
        ; delete.asm) and MS-DOS 6.22 answers (measured, FCB3.TXT A1).  It
        ; was kept with 5 until 2026-12-20.
        test    byte ptr [esi+DE_ATTR],ATTR_READONLY
        jz      f13_rw
        test    byte ptr [fq_attr],ATTR_READONLY
        jz      f13_kept
f13_rw:

        ; NOR ONE A PROGRAM HAS OPEN, with SHARE on (share_busy, as for
        ; 41h): asked about, and after a Fail passed over as a read-only
        ; one is (DOS4SRC dos\delete.asm, DOS_DELETE) - FFh and 59h 83
        ; if nothing went.  The caller's own compatibility-mode opens are
        ; closed, and the entry is found again where the scan was.
        call    ctx_save                ; (a close may move the context)
        push    eax
        push    edx
        call    share_busy
        pop     edx
        pop     ecx                     ; CL = isroot, as ctx_save gave it
        jc      f13_kept
        or      al,al
        jz      f13_free
        mov     al,cl
        call    ctx_restore
        mov     al,[fq_attr]
        or      al,SRCH_FILTER
        mov     [srch_attr],al
        jmp     f13_lp
f13_free:

        ; NOR A FILE THAT IS A DRIVE LETTER - 41h's refusal, which this
        ; never had: "DEL *.IMG" through an FCB freed the chain of a
        ; mounted image while the volume went on writing to it.
        push    ebx
        call    de_getclus
        mov     ebx,eax
        mov     al,[cur_vol]
        call    img_locked
        pop     ebx
        jc      f13_kept
        call    dir_seek                ; ESI -> the entry again
        jc      f13_end

        ; The delete, or the keeping - RECYCLE.INC.  It works in other
        ; directories and changes the search filter, so the scan's
        ; place is put back afterwards.  The directory's path is the
        ; volume's current one, which is where fcb_setdir put us.
        mov     byte ptr [rcy_perm],0
        mov     dword ptr [rcy_pnames],OFFSET cwd_names
        mov     eax,[cwd_cnt]
        mov     [rcy_pcnt],eax
        push    ebx
        call    ctx_save
        push    eax
        push    edx
        movzx   eax,byte ptr [srch_attr]
        push    eax
        call    rcy_delete
        pop     eax
        mov     [srch_attr],al
        pop     edx
        pop     eax                     ; flags survive the pops and the
        call    ctx_restore             ; restore: it sets no flags
        pop     ebx
        jc      f13_end
        mov     byte ptr [fq_hit],1
        ; 59h'S LOCUS IS 1 AFTER IT WITHOUT SHARE: DOS_DELETE asks SHARE
        ; about each file it deletes (REN_DEL_Check, DOS4SRC dos\
        ; delete.asm), and MS-DOS 6.22 without SHARE says 1 for a 13h
        ; that deleted one (measured, FCB35.TXT).  It said 2.
        call    loc_noshare
        jmp     short f13_next

        ; A FILE THAT MATCHED AND STAYED - read-only, held open, or a
        ; mounted image: when nothing went, the answer is 5, "access
        ; denied", not 2 (DOS4SRC dos\delete.asm, DOS_DELETE's fileFound;
        ; MS-DOS 6.22, measured, FCB2.TXT).  It said 2 until 2026-12-20.
f13_kept:
        mov     byte ptr [fq_bad],1
f13_next:
        inc     ebx                     ; the entry is E5h now, so the scan
        jmp     f13_lp            ; can only move forwards
f13_end:
        cmp     byte ptr [fq_hit],0
        jne     fcb_ok
        cmp     byte ptr [fq_bad],0
        je      f13_none
        mov     ax,ERR_ACCESS
        jmp     fcb_fail
f13_none:
        mov     ax,ERR_NOFILE
        jmp     fcb_fail

;---------------------------------------------------------------------
; 13h on a share.  AL = the drive (fcb_netdrv).
;
; THE KERNEL EXPANDS THE PATTERN and the driver deletes one file at a
; time: SMB2 has no delete by wildcard.  The answer is Microsoft's
; redirector's (Windows for Workgroups 3.11 on MS-DOS 6.22, measured,
; FCB3.TXT A7): done when every file that matched went; the server's
; reason when it refused one, even if others went; 2 when none
; matched.  It said done when one went, as DOS_DELETE on a disk does,
; until 2026-12-20.  A read-only file is the server's to refuse.  A
; file open elsewhere is asked about with INT 24h and is 83 after a
; Fail (net_held, NETFS.INC), as Microsoft's redirector answers it
; (measured, FCB2.TXT, Q3).
;
; THE PROGRAM'S OWN FCB FILES ON THE DRIVE ARE CLOSED FIRST
; (fcb_netdrop), as Microsoft's redirector closes an FCB's file before
; the delete of it (Windows for Workgroups 3.11, measured, FCB.TXT); an
; FCB of the program's that is used again opens its file again.
;---------------------------------------------------------------------
f13_net:
        mov     byte ptr [fq_onnet],2   ; the network's locus (fcb_fail)
        call    fcb_netpat
        call    fcb_netdrop
        mov     byte ptr [fq_hit],0     ; 1: a file matched, 2: one stayed
        mov     al,[fq_attr]
        or      al,SRCH_FILTER
        mov     [srch_attr],al
        call    fcb_netfirst
f13_nlp:
        jc      f13_nend
        test    byte ptr [fq_ent+DE_ATTR],ATTR_DIR OR ATTR_VOLUME
        jnz     f13_nnext
        or      byte ptr [fq_hit],1
f13_nsend:
        mov     al,[fq_ndrv]
        mov     ebx,REDIR_DELETE
        call    net_req_begin
        mov     esi,OFFSET fq_one       ; the name the listing gave
        call    net_setpath
        call    net_send
        jnc     f13_nnext
        call    net_held                ; open elsewhere: asked (NETFS.INC)
        je      f13_nsend               ; Retry
        mov     [fq_why],ax
        or      byte ptr [fq_hit],2
f13_nnext:
        call    fcb_netnext             ; the listing is the driver's, so
        jmp     f13_nlp                 ; a delete does not disturb it
f13_nend:
        cmp     byte ptr [fq_hit],1
        je      fcb_ok                  ; every one went
        jb      fcb_fail                ; none matched: AX = the find's
        mov     ax,[fq_why]
        jmp     fcb_fail

;=====================================================================
; 14h - sequential read       15h - sequential write
; 21h - random read           22h - random write
; 27h - random block read     28h - random block write
;
; Six entry points, one engine, and the differences between them are
; three bits: where the position comes from, which way the bytes go,
; and whether CX holds a record count.  Real DOS merged them the same
; way for the same reason - the arithmetic around the transfer is far
; longer than the transfer, and six copies of it would be six places
; for the extent/record bookkeeping to drift.
;=====================================================================
fn14:
        mov     al,FIOP_READ
        jmp     short fcb_io
fn15:
        mov     al,0
        jmp     short fcb_io
fn21:
        mov     al,FIOP_READ OR FIOP_RANDOM
        jmp     short fcb_io
fn22:
        mov     al,FIOP_RANDOM
        jmp     short fcb_io
fn27:
        mov     al,FIOP_READ OR FIOP_RANDOM OR FIOP_BLOCK
        jmp     short fcb_io
fn28:
        mov     al,FIOP_RANDOM OR FIOP_BLOCK
        jmp     short fcb_io

;---------------------------------------------------------------------
; fcb_io - the whole of FCB record I/O.
;
; The order of operations below is real DOS's, step for step, because
; the order is observable: the extent and record fields are written
; back BEFORE the transfer as well as after it, a random call leaves
; them pointing at the record it just did, a block call also updates
; the random record field, and a write stamps the FCB with the time
; whether or not anything reached the disk.  Programs depend on all
; four - they are how a program that mixes sequential and random calls
; on the same FCB knows where it is.
;---------------------------------------------------------------------
fcb_io:
        mov     [fq_op],al
        mov     byte ptr [fq_err],FIOR_OK
        mov     dword ptr [fq_sft],0
        mov     edx,[ebp+F_EDX]
        call    fcb_get

        mov     ecx,1                   ; one record unless CX says more
        test    byte ptr [fq_op],FIOP_BLOCK
        jz      fio_one
        movzx   ecx,word ptr [ebp+F_ECX]
fio_one:
        mov     [fq_cnt],ecx

        call    fcb_recsz               ; EBX = record size, never zero
        mov     [fq_recsz],ebx

        call    fcb_getext              ; where a sequential call is
        test    byte ptr [fq_op],FIOP_RANDOM
        jz      fio_havepos
        call    fcb_getrr               ; where a random one says to go
fio_havepos:
        mov     [fq_recpos],eax
        call    fcb_setext              ; DOS writes it back here, before
                                        ; the transfer, for all six calls

        mul     ebx                     ; EDX:EAX = the byte position
        or      edx,edx
        setnz   byte ptr [fq_far]       ; past 4GB: there is no such byte,
        mov     [fq_bpos],eax           ; but the trim is asked about first

        mov     eax,[fq_cnt]            ; and how many bytes are wanted
        mul     ebx
        or      edx,edx
        jz      fio_fits
        mov     eax,-1                  ; more than 4GB asked for; the trim
fio_fits:                               ; below is about to cut it down
        mov     [fq_bytes],eax

        ; WILL IT FIT WHERE THE DTA IS?  Real DOS asks whether the
        ; transfer would run off the end of the DTA's 64K segment and
        ; trims it to whole records if so, answering 2.  PM-DOS has no
        ; segment to run off, so the question becomes the one that
        ; actually matters here - whether it would run off the end of
        ; the program's own memory - plus the API's own 64K ceiling,
        ; which is kept because a 16-bit program asking for 100 records
        ; of 1000 bytes has already made an arithmetic mistake and DOS
        ; has always told it so.
        ;
        ; A DOS BOX'S PROGRAM HAS THE SEGMENT, and is held to DOS's own
        ; rule first (fcb_segleft): a transfer that would REACH the end of
        ; the DTA's segment is cut to the whole records before it, a DTA
        ; at offset 0 counting FFFFh bytes, and AL = 2 says so even when
        ; the cut leaves the count as it was; no room for a record is
        ; AL = 2 and nothing moved (DOS4SRC dos\fcbio2.asm, FCBIO; MS-DOS
        ; 6.22, measured, FCB2.TXT).  Until 2026-12-20 only the 64K
        ; ceiling below held it, and 21h with records of FFFFh at offset
        ; 1040h read one and answered 1 where DOS reads none and says 2.
        call    fcb_segleft             ; -> EAX: CF when it does not apply
        jc      fio_flat
        cmp     [fq_bytes],eax
        jb      fio_flat
        cmp     eax,10000h
        jb      fio_segcut
        dec     eax                     ; offset 0: FFFFh
fio_segcut:
        call    fio_cut
fio_flat:
        call    fcb_room                ; -> EAX, and EBX survives
        cmp     [fq_bytes],eax
        jbe     fio_go
        call    fio_cut
fio_go:
        mov     dword ptr [fq_done],0
        cmp     dword ptr [fq_bytes],0
        jne     fio_far
        cmp     byte ptr [fq_err],FIOR_TRIM
        je      fio_tail                ; no room for even one record, so
                                        ; the file is not touched at all -
                                        ; wherever the record is: DOS trims
                                        ; before it looks (MS-DOS 6.22: 21h
                                        ; at RR FFFFFFh, records of FFFFh,
                                        ; DTA offset 1040h, is 2)
fio_far:
        cmp     byte ptr [fq_far],0
        jne     fio_dead                ; past 4GB (fcb_io's MUL)

fio_bind:
        call    fcb_bind                ; -> EDI = the table entry
        jc      fio_dead
        mov     [fq_sft],edi
        mov     eax,[fq_bpos]
        mov     [edi+SFT_POS],eax

        test    dword ptr [edi+SFT_FLAGS],SFTF_DEVICE
        jnz     fio_dev
        test    dword ptr [edi+SFT_FLAGS],SFTF_NET
        jnz     fio_net

        ; ANOTHER PROGRAM'S LOCK IN THE WAY IS ASKED ABOUT with SHARE, as
        ; for a handle in compatibility mode (share_rwchk): INT 24h with
        ; DI = 0Ch, AH = 1Eh reading and 1Fh writing, Retry and Fail, 59h
        ; 33 meanwhile.  Fail is AL = 1, no byte moved, the FCB's fields
        ; as fio_dead leaves them, and 59h 83 at class 0Dh, action 4,
        ; locus 1 (fio_lockv) - MS-DOS 6.22, measured (FCB53.TXT part a,
        ; FS63.TXT Q1; DOS4SRC dos\disk2.asm, READ_LOCK_VIOLATION).
        ; Until 2026-12-23 the records moved, the lock or not.
        mov     esi,edi
        mov     ecx,[fq_bytes]
        mov     edi,[dta_ptr]
        test    byte ptr [fq_op],FIOP_READ
        jz      fio_write
        mov     al,CE_AREA_DATA
        call    share_rwchk
        jc      fio_lockv
        call    file_read
        jc      fio_dead
        mov     [fq_done],edx
        jmp     fio_after
fio_write:
        cmp     dword ptr [esi+SFT_MODE],0
        je      fio_dead                ; a read-only file's (open_core)
        ; NOR A FILE ITS OWN 16h MADE READ-ONLY, not even the cut of 28h
        ; with CX = 0: AL = 1 and the size 0, as MS-DOS 6.22 answers
        ; (measured, FCB2.TXT; DOS4SRC dos\disk.asm, Check_FCB_RO - a
        ; handle may write the file it created read-only, an FCB not).
        ; It was written until 2026-12-20.
        test    dword ptr [esi+SFT_FLAGS],SFTF_FCBRO
        jnz     fio_dead
        mov     al,CE_AREA_DATA OR CE_WRITE
        call    share_rwchk             ; the cut of 28h CX = 0 as well
        jc      fio_lockv
        or      ecx,ecx
        jz      fio_wtrunc
        push    dword ptr [esi+SFT_SIZE]        ; the size before, for 59h's
        call    file_write                      ; locus (loc_wrote)
        pop     eax
        jc      fio_dead
        mov     [fq_done],edx
        call    loc_wrote
        jmp     short fio_after

;--- 28h with CX = 0: the file becomes exactly as long as the random
;--- record field says.  The one call in this API that changes a file
;--- without moving a byte, and the only way a pre-handle program can
;--- truncate one at all.
fio_wtrunc:
        call    sft_seldrv
        jc      fio_dead
        call    file_trunc
        jmp     short fio_after

;--- a character device.  Position means nothing, end of file means
;--- nothing, and a device that gives back less than was asked for is
;--- not failing - it is just a device.
fio_dev:
        mov     esi,edi
        call    sft_dev                 ; DL = which one
        mov     ecx,[fq_bytes]
        mov     edi,[dta_ptr]
        xor     ebx,ebx
        test    byte ptr [fq_op],FIOP_READ
        jz      fio_dwr
fio_drd:
        cmp     ebx,ecx
        jae     fio_ddone
        call    dev_in
        jc      fio_ddone               ; end of input
        mov     [edi+ebx],al
        inc     ebx
        jmp     short fio_drd
fio_dwr:
        cmp     ebx,ecx
        jae     fio_ddone
        mov     al,[edi+ebx]
        push    dword ptr [crit_nfail]  ; a Fail to INT 24h ends the record,
        call    dev_out                 ; as it ends a 40h (fn40), rather
        pop     eax                     ; than asking again for each byte
        cmp     eax,[crit_nfail]
        jne     fio_ddone
        inc     ebx
        jmp     short fio_dwr
fio_ddone:
        mov     [fq_done],ebx

fio_after:
        ; The size goes back into the FCB after every transfer, because
        ; the FCB is where it will still be when the table entry has
        ; been given to somebody else.
        mov     edi,[fq_sft]
        mov     esi,[fq_ptr]
        mov     eax,[edi+SFT_SIZE]
        mov     [esi+FCB_FILSIZ],eax
        test    byte ptr [fq_op],FIOP_READ
        jnz     fio_tail
        or      byte ptr [esi+FCBR_DRV],FCBR_WROTE     ; for fn10
        call    get_dostime             ; a write stamps the FCB, exactly as
        mov     [esi+FCB_FTIME],ax      ; the close will stamp the directory
        call    get_dosdate
        mov     [esi+FCB_FDATE],ax

fio_tail:
        mov     eax,[fq_done]
        xor     edx,edx
        div     dword ptr [fq_recsz]    ; EAX = whole records, EDX = a part
        mov     ecx,eax                 ; ECX = what to report in CX
        add     eax,[fq_recpos]
        mov     [fq_recpos],eax

        cmp     ecx,[fq_cnt]
        je      fio_whole
        test    byte ptr [fq_op],FIOP_READ
        jnz     fio_seteof              ; short read = end of file
        mov     edi,[fq_sft]            ; short write = disk full, unless
        or      edi,edi                 ; it was a device, where it never
        jz      fio_seteof              ; meant anything and 2.0 programs
        test    dword ptr [edi+SFT_FLAGS],SFTF_DEVICE    ; rely on that
        jnz     fio_whole
fio_seteof:
        mov     byte ptr [fq_err],FIOR_EOF
fio_whole:
        or      edx,edx
        jz      fio_setpos
        inc     dword ptr [fq_recpos]   ; a part-record still moves the
        test    byte ptr [fq_op],FIOP_READ      ; position past it
        jz      fio_setpos
        inc     ecx                     ; and on a read it counts as one
        mov     byte ptr [fq_err],FIOR_PART
        push    ecx                     ; the rest of the record is zeroed:
        mov     ecx,[fq_recsz]          ; a program reading the last record
        sub     ecx,edx                 ; of a file gets a record, not the
        mov     edi,[dta_ptr]           ; leftovers of whatever was in the
        add     edi,[fq_done]           ; DTA before
        xor     al,al
        rep     stosb
        pop     ecx

fio_setpos:
        mov     eax,[fq_recpos]
        test    byte ptr [fq_op],FIOP_RANDOM
        jz      fio_ext                 ; sequential: always
        test    byte ptr [fq_op],FIOP_BLOCK
        jz      fio_rr                  ; single random: leave them alone
fio_ext:
        mov     ebx,[fq_recsz]
        call    fcb_setext
fio_rr:
        test    byte ptr [fq_op],FIOP_BLOCK
        jz      fio_out
        mov     eax,[fq_recpos]
        mov     ebx,[fq_recsz]
        call    fcb_setrr
fio_out:
        test    byte ptr [fq_op],FIOP_BLOCK
        jz      fio_ret
        mov     word ptr [ebp+F_ECX],cx ; records actually transferred
fio_ret:
        mov     al,[fq_err]
        mov     byte ptr [ebp+F_EAX],al
        jmp     i21_ok

;--- the file could not be reached at all: no records, and the answer
;--- DOS gives for it, which is the same one it gives for end of file.
;--- A program that wants to know why asks 59h.
fio_dead:
        mov     byte ptr [fq_err],FIOR_EOF
        mov     dword ptr [fq_done],0
        xor     ecx,ecx
        jmp     short fio_out

;--- a file on a share: the driver moves the bytes (net_rw), and a write
;--- of none - 28h with CX = 0 - cuts or stretches the file at the
;--- position, as 40h's does there (net_wrote).  Every FCB record call
;--- failed on a share until 2026-12-13.
;
; ANOTHER PROGRAM'S LOCK IN THE WAY IS ASKED ABOUT, as MS-DOS 6.22 asks
; under Microsoft's redirector (Windows for Workgroups 3.11, two DOS
; boxes, measured, FCB53.TXT part b): INT 24h with DI = 21h, AH = 18h
; (Retry and Fail, "reading" for a write too) and 59h 33 meanwhile, as
; for a handle in compatibility mode (net_lockq).  Retry moves the
; records again from the same place; Fail is AL = 1, no byte moved, the
; FCB's fields as fio_dead leaves them (WfW's), and 59h 83 at class 0Dh,
; action 4, locus 1, as after an FCB's open there (fcb_netf24).  Until
; 2026-12-23 the call ended at once as the end of the file, or a full
; disk, with no question and 59h as it was (AFTER-REVIEW.TXT 53 N2).
fio_net:
        mov     esi,edi
fio_nagain:
        mov     ecx,[fq_bytes]
        mov     edi,[dta_ptr]
        mov     ebx,REDIR_READ
        test    byte ptr [fq_op],FIOP_READ
        jnz     fio_nrw
        test    byte ptr [esi+SFT_MODE],3       ; open for reading only (a
        jz      fio_dead                        ; read-only file, fcb_netopen):
        mov     ebx,REDIR_WRITE                 ; no write, not even the cut
fio_nrw:                                        ; of 28h CX = 0, as on MS-DOS
        call    net_rw                  ; -> EAX = bytes moved
        jc      fio_nfail
        mov     [fq_done],eax
        test    byte ptr [fq_op],FIOP_READ
        jz      fio_nwrote
        add     [esi+SFT_POS],eax
        jmp     fio_after
fio_nwrote:
        call    net_wrote               ; the position, and the size
        jmp     fio_after
fio_nfail:
        cmp     ax,ERR_LOCKVIOL
        jne     fio_dead                ; any other refusal: as it was
        call    net_lockq               ; ZF: Retry (ESI kept, the position
        je      fio_nagain              ; not moved: net_rw)
        call    fcb_netf24              ; 83's class, action and locus
fio_lockv:                              ; (a disk's: crit_raise's)
        call    err_notecr              ; 59h: 83 after the Fail
        jmp     fio_dead

;=====================================================================
; 16h - create a file through an FCB
;
; An existing file is truncated, which is what this call has always
; done and is why it is not the same as 0Fh.  An extended FCB's
; attribute byte comes along, so a program can make a hidden or
; system file the old way.
;=====================================================================
fn16:
        mov     edx,[ebp+F_EDX]
        call    fcb_get
        mov     ax,ERR_ACCESS
        call    fcb_hidden              ; hidden or system, not asked for:
        jc      f16_bad                 ; never emptied
        call    fcb_mkpath
        jc      f16_bad
        xor     ecx,ecx
        cmp     byte ptr [fq_isx],0
        je      f16_plain
        movzx   ecx,byte ptr [fq_attr]
f16_plain:
        mov     byte ptr [create_new],0
        call    fcb_createx
        jc      f16_bad
        ; A FILE THIS CALL MADE READ-ONLY IS NOT WRITTEN THROUGH AN FCB
        ; (fio_write) - on a disk: a share's server writes it, as under
        ; Microsoft's redirector (FCB.TXT)
        test    byte ptr [fq_attr],ATTR_READONLY
        jz      f16_rw
        test    dword ptr [esi+SFT_FLAGS],SFTF_NET
        jnz     f16_rw
        or      dword ptr [esi+SFT_FLAGS],SFTF_FCBRO
f16_rw:
        movzx   ebx,ax
        mov     edi,esi
        call    fcb_adopt
        call    fcb_fill
        jmp     fcb_ok
f16_bad:
        jmp     fcb_fail

;=====================================================================
; 17h - rename every file matching the FCB
;
; The FCB carries both names: the pattern at the front and the new
; name eleven bytes further in.  A '?' in the NEW name means "keep
; whatever this file had here", which is how "REN *.TXT *.BAK" works
; when the shell hands the job down to this call - so the target name
; can only be worked out one file at a time.
;
; The rename is done IN PLACE, over the eleven bytes of the directory
; entry, and not through 56h's move-the-entry machinery.  Two reasons:
; there is no long name to invent for an 8.3 target, and an entry that
; stays where it is keeps the forward scan below honest - a renamed
; entry that moved could be found again further down and renamed
; twice.
;
; ON A SHARE TOO (f17_net, 2026-12-13), one file at a time by name.
;=====================================================================
fn17:
        mov     edx,[ebp+F_EDX]
        call    fcb_get
        call    fcb_newpat              ; fq_new = the pattern to become
        call    fcb_netdrv              ; AL = a share's drive
        jnc     f17_net
        call    fcb_setdir
        jc      f17_none
        call    fcb_pat                 ; fq_name = the pattern to find

        mov     byte ptr [fq_hit],0
        xor     ebx,ebx
f17_lp:
        mov     al,[fq_attr]
        or      al,SRCH_FILTER
        mov     [srch_attr],al
        mov     dword ptr [srch_long],0
        mov     byte ptr [srch_lonly],0
        mov     edi,OFFSET fq_name
        call    fat_search
        jc      f17_end

        test    byte ptr [esi+DE_ATTR],ATTR_DIR
        jnz     f17_next

        ; NOR ONE A PROGRAM HAS OPEN, with SHARE on (share_busy, as for
        ; 56h): asked about, and after a Fail the call ends there, FFh
        ; and 59h 83, as DOS_RENAME ends at the first REN_DEL_Check that
        ; refuses (DOS4SRC dos\rename.asm).  The caller's own
        ; compatibility-mode opens are closed and the entry found again.
        call    ctx_save                ; (a close may move the context)
        push    eax
        push    edx
        call    share_busy
        pop     edx
        pop     ecx                     ; CL = isroot, as ctx_save gave it
        jc      f17_none
        or      al,al
        jz      f17_free
        mov     al,cl
        call    ctx_restore
        jmp     f17_lp                  ; (which sets srch_attr again)
f17_free:

        ; EVERY FILE BUT THE FIRST IS AT LOCUS 1 WITHOUT SHARE, renamed
        ; or refused: DOS_RENAME asks SHARE about each (REN_DEL_Check)
        ; and walks the path of the new name after the first only
        ; (DOS4SRC dos\rename.asm).  A taken name after a file renamed
        ; was 5 at 2 here; MS-DOS 6.22 without SHARE says 1 (measured,
        ; FCB35.TXT).
        cmp     byte ptr [fq_hit],0
        je      f17_first
        call    loc_noshare
f17_first:

        ; ITS LONG NAME, IF IT HAS ONE, IS NOTED NOW.  The search for
        ; the target name below leaves lfn_ok and lfn_first describing
        ; the last entry IT passed, so lfn_tomb after that search found
        ; nothing to erase and the renamed file kept a chain that no
        ; longer matched it.  56h keeps its own the same way (ren_first).
        mov     al,[lfn_ok]
        mov     [fq_haslfn],al
        mov     eax,[lfn_first]
        mov     [fq_first],eax

        ; build this file's target name: the new pattern, with '?'
        ; taking whatever the old name has in that position
        push    ebx
        call    fcb_target              ; -> fq_targ

        ; is the target name already taken?  The search runs over the
        ; same directory from the top, so a rename to the file's own
        ; name finds itself and is refused - which is what DOS does.
        mov     al,ATTR_DIR OR SRCH_FILTER
        mov     [srch_attr],al
        mov     dword ptr [srch_long],0
        mov     byte ptr [srch_lonly],0
        xor     ebx,ebx
        mov     edi,OFFSET fq_targ
        call    fat_search
        pop     ebx
        jnc     f17_taken

        call    dir_seek                ; back onto our own entry
        jc      f17_end
        mov     al,[fq_haslfn]          ; the chain the first search found
        mov     [lfn_ok],al
        mov     eax,[fq_first]
        mov     [lfn_first],eax
        call    lfn_tomb                ; an 8.3 rename orphans any long
        call    dir_seek                ; name: its checksum no longer
        jc      f17_end                 ; matches the entry it belongs to
        push    ebx
        mov     edi,esi
        mov     esi,OFFSET fq_targ
        mov     ecx,11
        rep     movsb
        pop     ebx
        call    fat_dirupdate
        jc      f17_end
        call    fat_flush
        jc      f17_end
        mov     byte ptr [fq_hit],1
        jmp     short f17_next

        ; A NEW NAME THAT IS TAKEN ENDS THE CALL, a file's own name among
        ; them: 5, "access denied", what went before it staying renamed
        ; and what comes after it not tried (DOS4SRC dos\rename.asm,
        ; DOS_RENAME; MS-DOS 6.22, measured, FCB2.TXT).  Until 2026-12-20
        ; the rest were renamed and the answer was 2.
f17_taken:
        mov     ax,ERR_ACCESS
        jmp     fcb_fail
f17_next:
        inc     ebx
        jmp     f17_lp
f17_end:
        cmp     byte ptr [fq_hit],0
        je      f17_none
        jmp     fcb_ok
f17_none:
        mov     ax,ERR_NOFILE
        jmp     fcb_fail

;---------------------------------------------------------------------
; 17h on a share.  AL = the drive (fcb_netdrv), fq_new the new pattern.
;
; AS MICROSOFT'S REDIRECTOR ANSWERS IT (Windows for Workgroups 3.11 on
; MS-DOS 6.22, measured, FCB.TXT): every match is renamed that can be;
; a file whose new name is its own is left as it is and counts as done
; (on a disk that is 5); a new name that is taken is 80 (5 on a disk);
; nothing matched is 2.  The driver says a taken name as 5, so a 5 is
; asked about: if the new name is there, it is 80.  The program's own
; FCB files on the drive are closed first, as for 13h, and a file open
; elsewhere is asked about with INT 24h, as for 13h (net_held).
;---------------------------------------------------------------------
f17_net:
        mov     byte ptr [fq_onnet],2   ; the network's locus (fcb_fail)
        call    fcb_netpat
        call    fcb_netdrop
        mov     byte ptr [fq_hit],0
        mov     byte ptr [fq_bad],0
        mov     al,[fq_attr]
        or      al,SRCH_FILTER
        mov     [srch_attr],al
        call    fcb_netfirst
f17_nlp:
        jc      f17_nend
        test    byte ptr [fq_ent+DE_ATTR],ATTR_DIR OR ATTR_VOLUME
        jnz     f17_nnext
        mov     byte ptr [fq_hit],1
        mov     esi,OFFSET fq_ent
        call    fcb_target              ; -> fq_targ
        mov     edi,OFFSET fq_targ
        mov     ecx,11
        repe    cmpsb
        je      f17_nnext               ; its own name: nothing to ask
        mov     esi,OFFSET fq_targ
        mov     edi,OFFSET fq_two
        call    name83_str              ; "NAME.EXT"
f17_nsend:
        mov     al,[fq_ndrv]
        mov     ebx,REDIR_RENAME
        call    net_req_begin
        mov     esi,OFFSET fq_one       ; the old name -> NR_PATH
        call    net_setpath
        mov     esi,OFFSET fq_two       ; the new one -> NR_SHARE (net_rename)
        mov     edi,OFFSET net_req + NR_SHARE
        mov     ecx,NR_USER - NR_SHARE
        call    net_putpath
        call    net_send
        jnc     f17_nnext
        call    net_held                ; open elsewhere: asked (NETFS.INC)
        je      f17_nsend               ; Retry
        cmp     ax,ERR_ACCESS
        jne     f17_nbad
        push    eax
        mov     esi,OFFSET fq_two
        call    fcb_netattr             ; is the new name there?
        pop     eax
        jc      f17_nbad
        mov     ax,ERR_EXISTS
f17_nbad:
        mov     [fq_why],ax
        mov     byte ptr [fq_bad],1
f17_nnext:
        call    fcb_netnext
        jmp     f17_nlp
f17_nend:
        cmp     byte ptr [fq_hit],0
        je      fcb_fail                ; AX = the find's: 2, or why not
        cmp     byte ptr [fq_bad],0
        je      fcb_ok
        mov     ax,[fq_why]
        jmp     fcb_fail

;=====================================================================
; 23h - file size, in records
;
; The FCB is UNOPENED and the record size field is the question: the
; answer is how many records of that size the file takes, rounded up,
; left in the random record field.  A record size of zero means 128,
; the same default an open would have written - BUT IS NOT WRITTEN: the
; field stays 0, as MS-DOS 6.22 leaves it on a disk and under Microsoft's
; redirector (measured, FCB.TXT; DOS4SRC dos\fcbio.asm,
; $Get_FCB_File_Length).  It said 128 until 2026-12-13.
;
; ON A SHARE (f23_net, 2026-12-13) the driver gives the size.  A name
; with a wildcard is 2 there, as Microsoft's redirector answers it.
;=====================================================================
fn23:
        mov     edx,[ebp+F_EDX]
        call    fcb_get
        call    fcb_netdrv              ; AL = a share's drive
        jnc     f23_net
        call    fcb_setdir
        jc      f23_none
        call    fcb_pat
        mov     al,[fq_attr]
        or      al,SRCH_FILTER
        mov     [srch_attr],al
        mov     dword ptr [srch_long],0
        mov     byte ptr [srch_lonly],0
        xor     ebx,ebx
        mov     edi,OFFSET fq_name
        call    fat_search
        jc      f23_none
        mov     eax,[esi+DE_SIZE]
f23_size:                               ; EAX = the file's size in bytes
        mov     [fq_bytes],eax          ; out of the cache before anything
                                        ; else can recycle it
        mov     esi,[fq_ptr]
        movzx   ebx,word ptr [esi+FCB_RECSIZ]
        or      ebx,ebx
        jnz     f23_recsz
        mov     ebx,128                 ; (not written back: see above)
f23_recsz:
        mov     eax,[fq_bytes]
        add     eax,ebx                 ; round up...
        jc      f23_huge
        dec     eax                     ; ...and a size of zero stays zero
        xor     edx,edx
        div     ebx
        call    fcb_setrr
        jmp     fcb_ok
f23_huge:
        mov     eax,-1                  ; a file this big cannot exist on a
        call    fcb_setrr               ; FAT volume, but the arithmetic
        jmp     fcb_ok                  ; must not wrap if one ever does
f23_none:
        mov     ax,ERR_NOFILE
        jmp     fcb_fail

; 23h on a share.  AL = the drive (fcb_netdrv).  Hidden and system files
; are found as the redirector's own "get attributes" finds them.
f23_net:
        mov     byte ptr [fq_onnet],1   ; the block device's locus, as that
        call    fcb_netpat              ; redirector says it (fcb_fail)
        call    net_wild                ; ESI = fq_path
        jc      f23_none
        mov     byte ptr [srch_attr],ATTR_HIDDEN OR ATTR_SYSTEM OR SRCH_FILTER
        call    fcb_netfirst
        jc      fcb_fail                ; AX = the find's: 2, or why not
        mov     eax,dword ptr [fq_ent+DE_SIZE]
        jmp     f23_size

;=====================================================================
; 24h - set the random record field from the current position
;
; The other direction of the same arithmetic every read and write
; does, exposed so that a program can switch from sequential to random
; access without working it out itself.  It cannot fail.
;=====================================================================
fn24:
        mov     edx,[ebp+F_EDX]
        call    fcb_get
        call    fcb_recsz               ; EBX, for the four-byte rule
        call    fcb_getext
        call    fcb_setrr
        jmp     fcb_ok

;=====================================================================
; 29h - parse a filename into an FCB
;
;   DS:SI -> the text, ES:DI -> the FCB, AL = what to do about the
;   fields the text does not mention:
;       bit 0 - skip leading separators
;       bit 1 - keep the drive field if the text names no drive
;       bit 2 - keep the name field if the text names no file
;       bit 3 - keep the extension likewise
;   -> AL = 0 (a plain name), 1 (it has wildcards) or FFh (bad drive),
;      SI advanced past what was parsed.
;
; This is the routine that makes the rest of the API usable, and it is
; the one worth getting exactly right, because every DOS program that
; ever read a command line called it and inherited its quirks.  Two in
; particular are reproduced deliberately:
;
;   A NAME LONGER THAN THE FIELD IS NOT AN ERROR AND NOT A STOP.  DOS
;   keeps scanning and throws the extra characters away, so
;   "LONGFILENAME.TXT" parses to LONGFILE.TXT with SI left after the
;   whole thing.  The DOS 4 source calls this a "horrible bug" in a
;   comment and then ships it, because by 1993 far too much depended
;   on it.  A parser that stopped at the eighth character would leave
;   SI in the middle of a name and every caller would then see the
;   remainder as the next argument.
;
;   '*' FILLS THE REST OF THE FIELD WITH '?' AND NOTHING ELSE.  That
;   is why "*.*" is eleven question marks, why "A*B.TXT" loses the B,
;   and why the wildcard flag in AL comes back set for both.
;=====================================================================
fn29:
        mov     al,[ebp+F_EAX]
        mov     [fq_pflag],al
        mov     byte ptr [fq_amb],0
        mov     byte ptr [fq_bad],0
        mov     dword ptr [p29_adv],0   ; a refused parse got nowhere, and
                                        ; the bridges add this to SI
        mov     ecx,FCB_EXTENT          ; drive and the eleven of the name,
        call    cbuf_di                 ; which end where the extent starts
        jc      fcb_deny
        mov     esi,[ebp+F_ESI]
        mov     edi,[ebp+F_EDI]
        mov     [fq_pstart],esi         ; where the text began, so that the
                                        ; answer can be handed back as a
                                        ; distance as well as an address -
                                        ; see p29_adv

        ; the fields the caller did not ask us to leave alone
        test    byte ptr [fq_pflag],02h
        jnz     f29_keepdrv
        mov     byte ptr [edi+FCB_DRIVE],0
f29_keepdrv:
        test    byte ptr [fq_pflag],04h
        jnz     f29_keepnam
        push    edi
        add     edi,FCB_NAME
        mov     ecx,8
        mov     al,' '
        rep     stosb
        pop     edi
f29_keepnam:
        test    byte ptr [fq_pflag],08h
        jnz     f29_keepext
        push    edi
        add     edi,FCB_EXT
        mov     ecx,3
        mov     al,' '
        rep     stosb
        pop     edi
f29_keepext:
        ; DOS zeroes the two words past the extension whatever the
        ; flags say - the current block and the record size - so that
        ; a freshly parsed FCB is one an open can be handed.
        mov     word ptr [edi+FCB_EXTENT],0
        mov     word ptr [edi+FCB_RECSIZ],0

        test    byte ptr [fq_pflag],01h
        jz      f29_blanks
        call    f29_scanb               ; blanks and tabs first...
        mov     al,[esi]
        call    f29_issep               ; ...then ONE separator, if the
        jne     f29_noscan              ; next thing is one
        inc     esi
f29_blanks:
        call    f29_scanb
f29_noscan:

        ; a drive letter?
        cmp     byte ptr [esi+1],':'
        jne     f29_name
        mov     al,[esi]
        call    fsr_fold
        sub     al,'@'                  ; A: = 1, as an FCB counts them
        jbe     f29_baddrv
        cmp     al,LASTDRIVE
        ja      f29_baddrv
        call    ld_past                 ; and LASTDRIVE= (INT21.INC)
        jc      f29_baddrv
        ; ...AND A DRIVE BEHIND IT, as MS-DOS's MakeFcb asks GetVisDrv:
        ; under LASTDRIVE=Z, Q: is a letter and still no drive, and 29h
        ; says FFh for it (DOS4SRC dos/fcb.asm).
        push    eax
        push    ebx
        dec     al
        call    drv_slot
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        pop     ebx
        pop     eax
        jz      f29_baddrv
        mov     [edi+FCB_DRIVE],al
        add     esi,2
        jmp     short f29_name
        ; A DRIVE NOT THERE STILL GOES IN AS THE NUMBER THE LETTER GAVE,
        ; AL = FFh saying it is none: Q: 11h, Z: 1Ah, "1:" F1h, in the
        ; FCB and in a new program's PSP alike (VDM.INC, vdm_fcbs) - MS-DOS
        ; 6.22, measured (K61.TXT N24, FS63.TXT K1; DOS4SRC dos\fcb.asm,
        ; MakeFcb: BADDRV sets only the answer, HAVDRV stores AL).  FFh
        ; went in until 2026-12-23.
f29_baddrv:
        mov     byte ptr [fq_bad],1
        mov     [edi+FCB_DRIVE],al
        add     esi,2

f29_name:
        push    edi
        add     edi,FCB_NAME
        mov     ecx,8
        call    f29_field
        pop     edi
        cmp     byte ptr [esi],'.'
        jne     f29_done
        inc     esi                     ; eat the dot
        push    edi
        add     edi,FCB_EXT
        mov     ecx,3
        call    f29_field
        pop     edi
f29_done:
        mov     [ebp+F_ESI],esi         ; where the scan stopped...
        sub     esi,[fq_pstart]         ; ...and how far that is from where
        mov     [p29_adv],esi           ; it started, for the bridges
        mov     al,[fq_amb]
        cmp     byte ptr [fq_bad],0
        je      f29_al
        mov     al,0FFh
f29_al:
        mov     byte ptr [ebp+F_EAX],al
        jmp     i21_ok

;--- f29_field - copy up to ECX characters into the field at EDI,
;--- stopping at a delimiter.  See the two quirks in the header.
f29_field:
        push    ebx
f29_flp:
        mov     al,[esi]
        or      al,al
        jz      f29_fout
        call    f29_isdelim
        je      f29_fout
        inc     esi
        or      ecx,ecx
        jz      f29_flp                 ; field full: keep eating, store
                                        ; nothing.  This is the quirk.
        cmp     al,'*'
        je      f29_star
        call    nls_upname              ; as a file name is folded
        cmp     al,'?'
        jne     f29_store
        mov     byte ptr [fq_amb],1
f29_store:
        mov     [edi],al
        inc     edi
        dec     ecx
        jmp     short f29_flp
f29_star:
        mov     byte ptr [fq_amb],1
        mov     al,'?'
f29_fill:
        mov     [edi],al
        inc     edi
        dec     ecx
        jnz     f29_fill
        jmp     short f29_flp
f29_fout:
        pop     ebx
        ret

;--- f29_scanb - eat blanks and tabs
f29_scanb:
        mov     al,[esi]
        cmp     al,' '
        je      f29_seat
        cmp     al,9
        jne     f29_sout
f29_seat:
        inc     esi
        jmp     short f29_scanb
f29_sout:
        ret

;--- f29_isdelim - ZF set if AL ends a filename field.  The set is
;--- DOS's: the characters a filename may not contain, plus the
;--- control characters, plus the blank.
f29_isdelim:
        cmp     al,20h
        jb      f29_dyes                ; every control character
        push    ecx
        push    edi
        mov     edi,OFFSET f29_delims
        mov     ecx,f29_ndelim
        repne   scasb
        pop     edi
        pop     ecx
        ret
f29_dyes:
        cmp     al,al                   ; ZF
        ret

;--- f29_issep - ZF set if AL is one of the "one time only" separators
;--- that bit 0 of the flags asks to be skipped.  A shorter list, and
;--- a different one: '.' ends a name but does not separate arguments.
f29_issep:
        push    ecx
        push    edi
        mov     edi,OFFSET f29_seps
        mov     ecx,f29_nsep
        repne   scasb
        pop     edi
        pop     ecx
        ret

f29_delims  db  ' ','"','+',',','.','/',':',';','<','=','>','[','\',']','|'
f29_ndelim  EQU $ - f29_delims
f29_seps    db  '+',',',':',';','<','=','>','|'
f29_nsep    EQU $ - f29_seps

;=====================================================================
; The plumbing every one of them stands on
;=====================================================================

;---------------------------------------------------------------------
; fcb_get - EDX -> whatever the caller passed.  Sorts out whether it
;           is an extended FCB, remembers the attribute byte if it is,
;           and leaves the PLAIN FCB in ESI and in [fq_ptr].
;
; THE WHOLE FCB IS MEASURED FIRST, because every call here writes into
; it - the extent, the record, the size, the search state 11h plants -
; and nothing had asked whether all of it was the caller's.  An FCB at
; FFFF:FFF0 has its last five bytes inside PMDOS.SYS.  A bad one is
; answered "access denied" and the call does not happen, which needs
; this routine to leave its CALLER: every handler calls it first, with
; nothing of its own on the stack, so dropping the one return address
; and taking fcb_deny's path returns from the handler itself - with
; AL = FFh, which is how every FCB call says no.
;---------------------------------------------------------------------
fcb_get:
        mov     byte ptr [fq_onnet],0   ; a disk's error until a share's
        push    eax
        push    ecx
        mov     eax,edx
        mov     ecx,FCB_LEN
        cmp     byte ptr [edx],FCBX_SIG
        jne     fg_len
        mov     ecx,FCBX_LEN + FCB_LEN
fg_len:
        call    cbuf_ok
        pop     ecx
        pop     eax
        jnc     fg_ok
        add     esp,4                   ; the handler's frame, not ours:
        jmp     fcb_deny                ; see above
fg_ok:
        mov     [fq_user],edx
        mov     byte ptr [fq_isx],0
        mov     byte ptr [fq_attr],0
        mov     esi,edx
        cmp     byte ptr [esi],FCBX_SIG
        jne     fcb_gplain
        mov     byte ptr [fq_isx],1
        mov     al,[esi+FCBX_ATTR]
        mov     [fq_attr],al
        add     esi,FCBX_LEN
fcb_gplain:
        mov     [fq_ptr],esi
        ret

;---------------------------------------------------------------------
; fcb_mkpath - render the FCB as "D:NAME.EXT" in fq_path and hand it
;              back in ESI, which is what the resolver wants.  CF with
;              AX = error if the drive byte names no drive.
;
; The rendering is the exact inverse of what 29h produced, so a name
; that came in through 29h comes out unchanged.  A name a program
; built by hand with a blank in the middle does not - the blank ends
; the field here, as it ends it everywhere else in DOS.
;---------------------------------------------------------------------
fcb_mkpath:
        push    eax
        push    ecx
        push    edx
        push    edi
        mov     esi,[fq_ptr]
        mov     edi,OFFSET fq_path
        movzx   eax,byte ptr [esi+FCB_DRIVE]
        or      al,al
        jnz     fcb_mletter
        mov     al,[cur_drive]          ; 0 means "whatever is current",
        inc     al                      ; and an FCB counts from 1
fcb_mletter:
        cmp     al,LASTDRIVE
        ja      fcb_mbad
        call    ld_past
        jc      fcb_mbad
        add     al,'A'-1
        mov     [edi],al
        mov     byte ptr [edi+1],':'
        add     edi,2
        add     esi,FCB_NAME            ; the eleven bytes, as "NAME.EXT"
        call    name83_put              ; (INT21.INC)
IF FCB_EXT NE FCB_NAME + 8
        .ERR    <fcb_mkpath: the FCB's name and extension are not eleven bytes together>
ENDIF
        mov     byte ptr [edi],0
        pop     edi
        pop     edx
        pop     ecx
        pop     eax
        mov     esi,OFFSET fq_path
        clc
        ret
fcb_mbad:
        pop     edi
        pop     edx
        pop     ecx
        pop     eax
        mov     ax,ERR_BADDRIVE
        stc
        ret

;---------------------------------------------------------------------
; fcb_path - the path 0Fh opens and fcb_reopen opens again: ESI ->
;            fq_path, or CF with AX = the error.  EBX, ECX, EDX and EDI
;            kept, and EAX when there is no error.
;
; A NAME WITH A WILDCARD OPENS THE FIRST FILE IT MATCHES, in the order
; of the directory and by the FCB's attribute - hidden and system files
; only when asked for, a directory or the volume label "access denied"
; - as MS-DOS 6.22 opens it (measured, FCB2.TXT; DOS4SRC dos\open.asm
; refuses a volume label).  The FCB keeps its own name.  Until
; 2026-12-20 the wildcard went to the resolver as a name and the answer
; was 2.  ON A SHARE the server is given the name, and 2 is what
; Microsoft's redirector answers there too (Windows for Workgroups 3.11,
; measured).  A name without a wildcard is fcb_mkpath's.
;---------------------------------------------------------------------
fcb_path:
        call    fcb_wild
        jnz     fcb_mkpath
        call    fcb_netdrv
        jnc     fcb_mkpath
        push    ebx
        push    ecx
        push    edx
        push    edi
        push    eax
        call    fcb_setdir              ; the drive's current directory
        jc      fph_fail
        call    fcb_pat
        mov     al,[fq_attr]
        or      al,SRCH_FILTER
        mov     [srch_attr],al
        mov     dword ptr [srch_long],0
        mov     byte ptr [srch_lonly],0
        xor     ebx,ebx
        mov     edi,OFFSET fq_name
        call    fat_search
        mov     ax,ERR_NOFILE
        jc      fph_fail
        mov     ax,ERR_ACCESS
        test    byte ptr [esi+DE_ATTR],ATTR_DIR OR ATTR_VOLUME
        jnz     fph_fail
        mov     edi,OFFSET fq_path + 2  ; after fcb_setdir's "D:"
        call    name83_put              ; the name it found
        mov     byte ptr [edi],0
        mov     esi,OFFSET fq_path
        pop     eax
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret
fph_fail:
        add     esp,4                   ; AX is the answer
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret

;--- fcb_wild - ZF set if the FCB's name has a '?' in it.  Registers kept.
fcb_wild:
        push    eax
        push    ecx
        push    edi
        mov     edi,[fq_ptr]
        add     edi,FCB_NAME
        mov     ecx,11
        mov     al,'?'
        repne   scasb
        pop     edi
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; fcb_setdir - select the FCB's drive and put the directory context on
;              that drive's current directory, which is the only
;              directory an FCB can name: there is no path in one.
;              [fq_drv] gets the drive, 1-based and resolved, because
;              a search has to remember which drive it was on and "0
;              means the default" stops being true the moment the
;              default moves.
;---------------------------------------------------------------------
fcb_setdir:
        push    esi
        push    edi
        push    ecx
        push    edx
        mov     esi,[fq_ptr]
        movzx   eax,byte ptr [esi+FCB_DRIVE]
        or      al,al
        jnz     fcb_sdhave
        mov     al,[cur_drive]
        inc     al
fcb_sdhave:
        cmp     al,LASTDRIVE
        ja      fcb_sdbad
        call    ld_past
        jc      fcb_sdbad
        mov     [fq_drv],al
        add     al,'A'-1
        mov     byte ptr [fq_path],al
        mov     byte ptr [fq_path+1],':'
        mov     byte ptr [fq_path+2],0
        mov     esi,OFFSET fq_path      ; a drive and nothing else: the
        call    resolve_dir             ; resolver walks to its current
        jc      fcb_sdbad               ; directory and stops there
        mov     al,[fq_drv]
        pop     edx
        pop     ecx
        pop     edi
        pop     esi
        clc
        ret
fcb_sdbad:
        pop     edx
        pop     ecx
        pop     edi
        pop     esi
        mov     ax,ERR_BADDRIVE
        stc
        ret

;---------------------------------------------------------------------
; fcb_pat - the FCB's eleven name bytes, as a search pattern.  '?' is
;           already the wildcard the directory matcher wants and '*'
;           never gets this far: 29h turned it into question marks at
;           parse time, which is where DOS turns it into them too.
;---------------------------------------------------------------------
fcb_pat:
        push    esi
        push    edi
        push    ecx
        mov     esi,[fq_ptr]
        add     esi,FCB_NAME
        mov     edi,OFFSET fq_name
fcb_pcopy:
        mov     ecx,11
        rep     movsb
        pop     ecx
        pop     edi
        pop     esi
        ret

;--- fcb_newpat - 17h's new name, eleven bytes into fq_new
fcb_newpat:
        push    esi
        push    edi
        push    ecx
        mov     esi,[fq_ptr]
        add     esi,FCB_NEWNAME
        mov     edi,OFFSET fq_new
        jmp     short fcb_pcopy

;---------------------------------------------------------------------
; fcb_target - ESI -> the eleven bytes of a name 17h found: fq_targ is
;              its new name, fq_new with each '?' taking the found
;              name's byte in that place.  Registers kept.
;---------------------------------------------------------------------
fcb_target:
        push    eax
        push    ecx
        xor     ecx,ecx
ftg_lp:
        mov     al,[fq_new+ecx]
        cmp     al,'?'
        jne     ftg_keep
        mov     al,[esi+ecx]
ftg_keep:
        mov     [fq_targ+ecx],al
        inc     ecx
        cmp     ecx,11
        jb      ftg_lp
        pop     ecx
        pop     eax
        ret

;=====================================================================
; The FCB calls on a share (NETFS.INC has the driver's side).  The
; driver keeps the drive's current directory and the FCB names a file
; in it, so a path is "D:NAME.EXT" (fcb_mkpath), the "D:" stripped on
; the way out (net_setpath).
;=====================================================================

;---------------------------------------------------------------------
; fcb_netdrv - is the FCB's drive (0, the default, resolved) a share?
;              CF clear with AL = it (0 = A), and fq_ndrv and fq_drv
;              (1-based) set; CF set if not.  Others kept.
;---------------------------------------------------------------------
fcb_netdrv:
        push    esi
        mov     esi,[fq_ptr]
        mov     al,[esi+FCB_DRIVE]
        dec     al                      ; an FCB counts from 1, and 0 is
        cmp     al,0FFh                 ; the default drive
        jne     fnd_have
        mov     al,[cur_drive]
fnd_have:
        call    net_drive_present       ; CF, AL kept
        jc      fnd_out
        mov     [fq_ndrv],al
        inc     al
        mov     [fq_drv],al
        dec     al                      ; (INC and DEC keep CF clear)
fnd_out:
        pop     esi
        ret

;---------------------------------------------------------------------
; fcb_hidden - AX = an error.  CF with AX kept if the FCB names a file
;              on a disk of this DOS that is hidden or system, or a
;              directory, and the FCB did not ask for that (an extended
;              FCB's attribute); CF clear with AX kept otherwise, a
;              share's file and a file not there among them.  Others
;              kept.
;
; AN FCB SEES ONLY WHAT ITS ATTRIBUTE LETS IT SEE, as DOS searches for
; an FCB's file with the FCB's attribute (DOS4SRC dos\open.asm, dos\
; mknode.asm): MS-DOS 6.22 answers a plain FCB's 0Fh of a hidden file 2
; and its 16h 5, the file kept (measured, FCB.TXT).  Here 0Fh opened
; it, and 16h emptied it and took its hidden bit away, until
; 2026-12-13.  A share's server judges its own (fcb_netopen).  A
; DIRECTORY the same way: 0Fh 2 for a plain FCB, 5 with 10h asked for
; (the open's), and 16h 5 (MS-DOS 6.22, measured, FCB2.TXT).  0Fh said
; 5 for both until 2026-12-20.
;---------------------------------------------------------------------
fcb_hidden:
        pushad
        call    fcb_netdrv
        jnc     fhd_no
        call    fcb_setdir
        jc      fhd_lost
        call    fcb_pat
        mov     byte ptr [srch_attr],ATTR_DIR   ; a lookup by name: hidden
        mov     dword ptr [srch_long],0         ; too, and directories
        mov     byte ptr [srch_lonly],0
        xor     ebx,ebx
        mov     edi,OFFSET fq_name
        call    fat_search
        jc      fhd_lost
        mov     al,[esi+DE_ATTR]
        mov     ah,[fq_attr]
        not     ah
        and     al,ah
        test    al,ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_DIR
        jz      fhd_no
        popad
        stc
        ret
fhd_lost:
        ; NOT FOUND, or the drive not read.  A disk whose INT 24h was
        ; answered Fail ends the call here, so that it is asked once, as
        ; before; anything else is the open's or the create's to say.
        cmp     byte ptr [crit_failed],0
        je      fhd_no
        mov     [esp+28],ax             ; PUSHAD's AX: the drive's reason
        popad
        stc
        ret
fhd_no:
        popad
        clc
        ret

;--- fcb_netpat - fq_name the pattern and fq_path "D:NAME.EXT" (fcb_pat,
;--- fcb_mkpath), for a drive fcb_netdrv found: ESI = fq_path
fcb_netpat:
        call    fcb_pat
        jmp     fcb_mkpath              ; (its drive is there: no CF)

;---------------------------------------------------------------------
; fcb_netfirst - list fq_path's matches on the share fq_ndrv, with the
;                search attribute in srch_attr: the first one into
;                fq_ent as a directory entry (fcb_netent) and its name
;                into fq_one, the listing's id and the next index into
;                fq_lid and fq_lidx.  fcb_netnext - the next one, from
;                fq_lid and fq_lidx.  CF and AX = the driver's error when
;                there is none: 2 at the end.  EBX, ECX, ESI, EDI lost.
;
; THE LISTING IS THE DRIVER'S, made whole at the first call and let go
; after its last entry (SMBFS find_from), so a delete or a rename
; between two calls does not move the next one.
;---------------------------------------------------------------------
fcb_netfirst:
        mov     al,[fq_ndrv]
        mov     ebx,REDIR_FINDFIRST
        call    net_req_begin
        mov     esi,OFFSET fq_path
        call    net_setpath
        movzx   eax,byte ptr [srch_attr]
        mov     [net_req+NR_ATTR],eax
        jmp     short fnf_send
fcb_netnext:
        mov     al,[fq_ndrv]
        mov     ebx,REDIR_FINDNEXT
        call    net_req_begin
        mov     eax,[fq_lidx]
        mov     [net_req+NR_COUNT],eax
        mov     eax,[fq_lid]
        mov     [net_req+NR_GEN],eax
fnf_send:
        call    net_send
        jc      fnf_out
        mov     eax,[net_req+NR_GEN]
        mov     [fq_lid],eax
        mov     eax,[net_req+NR_COUNT]
        mov     [fq_lidx],eax
        mov     esi,OFFSET net_req + NR_NAME
        mov     edi,OFFSET fq_one
        mov     ecx,FQ_ONELEN
        call    net_copyz
        call    fcb_netent
        clc
fnf_out:
        ret

;---------------------------------------------------------------------
; fcb_netent - the entry the driver gave in net_req, as the directory
;              entry 11h hands a program: the 8.3 name in its eleven
;              bytes, attributes, time, date and size, and cluster 0, as
;              Microsoft's redirector gives it.  Into fq_ent.  Registers
;              kept.
;---------------------------------------------------------------------
fcb_netent:
        pushad
        mov     edi,OFFSET fq_ent
        xor     eax,eax
        mov     ecx,32 / 4
        rep     stosd
        mov     esi,OFFSET net_req + NR_NAME
        mov     edi,OFFSET fq_ent
        call    fcb_to11
        mov     eax,[net_req+NR_ATTR]
        mov     [fq_ent+DE_ATTR],al
        mov     eax,[net_req+NR_TIMEDATE]       ; time, then date, as an
        mov     dword ptr [fq_ent+DE_TIME],eax  ; entry keeps them
IF DE_DATE NE DE_TIME + 2
        .ERR    <fcb_netent: an entry's date does not follow its time>
ENDIF
        mov     eax,[net_req+NR_SIZELO]
        mov     dword ptr [fq_ent+DE_SIZE],eax
        popad
        ret

;---------------------------------------------------------------------
; fcb_to11 - ESI -> "NAME.EXT" (ASCIIZ, at most 12 characters read):
;            the eleven bytes at EDI, blank-padded; "." and ".." as they
;            are, and a first byte of E5h kept as 05h, as a directory
;            keeps it.  Registers kept.
;---------------------------------------------------------------------
fcb_to11:
        pushad
        mov     ebx,edi
        mov     ecx,11
        mov     al,' '
        rep     stosb
        mov     edi,ebx
        cmp     byte ptr [esi],'.'
        jne     ft11_name
        movsb                           ; "." or ".."
        cmp     byte ptr [esi],'.'
        jne     ft11_done
        movsb
        jmp     short ft11_done
ft11_name:
        mov     ecx,8                   ; the room left in this part
        mov     edx,12                  ; and the characters left to read
ft11_lp:
        lodsb
        or      al,al
        jz      ft11_e5
        cmp     al,'.'
        je      ft11_ext
        jecxz   ft11_next               ; past the room: dropped
        stosb
        dec     ecx
ft11_next:
        dec     edx
        jnz     ft11_lp
        jmp     short ft11_e5
ft11_ext:
        lea     edi,[ebx+8]
        mov     ecx,3
        jmp     short ft11_next
ft11_e5:
        cmp     byte ptr [ebx],0E5h
        jne     ft11_done
        mov     byte ptr [ebx],05h
ft11_done:
        popad
        ret

;---------------------------------------------------------------------
; fcb_netattr - ESI -> a name on the share fq_ndrv.  CF clear and AL =
;               its attributes (REDIR_GETATTR), or CF and AX = why not.
;               EBX lost.
;---------------------------------------------------------------------
fcb_netattr:
        mov     al,[fq_ndrv]
        mov     ebx,REDIR_GETATTR
        call    net_req_begin
        call    net_setpath
        call    net_send
        jc      fnat_out
        mov     al,byte ptr [net_req+NR_ATTR]
fnat_out:
        ret

;---------------------------------------------------------------------
; fcb_netdrop - close the running program's FCB files on the share
;               fq_ndrv, before a 13h or a 17h there.  Their FCBs open
;               them again when used (fcb_bind).  Registers kept.
;---------------------------------------------------------------------
fcb_netdrop:
        pushad
        mov     esi,OFFSET sft_tbl
        mov     ecx,MAX_HANDLES
fdp_lp:
        mov     eax,[esi+SFT_FLAGS]
        and     eax,SFTF_INUSE OR SFTF_NET
        cmp     eax,SFTF_INUSE OR SFTF_NET
        jne     fdp_next
        cmp     dword ptr [esi+SFT_FCBLRU],0
        je      fdp_next                ; a handle's
        mov     eax,[esi+SFT_OWNER]
        cmp     eax,[cur_own]
        jne     fdp_next
        movzx   eax,byte ptr [fq_ndrv]
        cmp     eax,[esi+SFT_DRIVE]
        jne     fdp_next
        call    sft_close               ; (keeps the registers)
fdp_next:
        add     esi,SFT_LEN
        loop    fdp_lp
        popad
        ret

;---------------------------------------------------------------------
; fcb_recsz - EBX = the FCB's record size, with the zero case turned
;             into 128 AND WRITTEN BACK, because DOS writes it back
;             and a program can see that it did.
;---------------------------------------------------------------------
fcb_recsz:
        push    esi
        mov     esi,[fq_ptr]
        movzx   ebx,word ptr [esi+FCB_RECSIZ]
        or      ebx,ebx
        jnz     fcb_rsout
        mov     ebx,128
        mov     word ptr [esi+FCB_RECSIZ],bx
fcb_rsout:
        pop     esi
        ret

;---------------------------------------------------------------------
; fcb_getext / fcb_setext - the sequential position, which DOS keeps
;             in two fields for reasons that were good in 1981: a
;             block of 128 records, and the record within it.  The
;             record byte holds seven bits and the eighth bit of it
;             belongs to the block number, which is why this is a
;             shift and not a pair of loads.
;---------------------------------------------------------------------
fcb_getext:                             ; -> EAX = record number
        push    esi
        push    edx
        mov     esi,[fq_ptr]
        movzx   eax,word ptr [esi+FCB_EXTENT]
        shl     eax,7
        movzx   edx,byte ptr [esi+FCB_NR]
        and     dl,7Fh
        add     eax,edx
        pop     edx
        pop     esi
        ret

fcb_setext:                             ; EAX = record number
        push    esi
        push    eax
        push    edx
        mov     esi,[fq_ptr]
        mov     edx,eax
        and     dl,7Fh
        mov     [esi+FCB_NR],dl
        shr     eax,7
        mov     [esi+FCB_EXTENT],ax
        pop     edx
        pop     eax
        pop     esi
        ret

;---------------------------------------------------------------------
; fcb_getrr / fcb_setrr - the random record field, which is four bytes
;             or three depending on the record size.  That rule is not
;             a mistake anybody made: the field was three bytes until
;             DOS 2, the fourth byte was added where it could not
;             break anything, and "record size under 64" is where it
;             could not.  EBX = the record size on both.
;---------------------------------------------------------------------
fcb_getrr:                              ; -> EAX = the random record
        push    esi
        mov     esi,[fq_ptr]
        mov     eax,[esi+FCB_RR]
        cmp     ebx,64
        jb      fcb_grout
        and     eax,00FFFFFFh
fcb_grout:
        pop     esi
        ret

fcb_setrr:                              ; EAX = the random record
        push    esi
        push    eax
        mov     esi,[fq_ptr]
        mov     [esi+FCB_RR],ax
        shr     eax,16
        mov     [esi+FCB_RR+2],al
        cmp     ebx,64
        jae     fcb_srout
        mov     [esi+FCB_RR+3],ah
fcb_srout:
        pop     eax
        pop     esi
        ret

;--- fio_cut - fcb_io's transfer cut to the whole records in EAX bytes
;--- (EBX = the record size): fq_cnt and fq_bytes, and AL = 2 to come.
;--- EAX and EDX lost.
fio_cut:
        mov     byte ptr [fq_err],FIOR_TRIM
        xor     edx,edx
        div     ebx                     ; whole records only
        mov     [fq_cnt],eax
        mul     ebx
        mov     [fq_bytes],eax
        ret

;---------------------------------------------------------------------
; fcb_segleft - a DOS box's call, with the DTA its program gave (1Ah, or
;               PSP:0080 at its start): CF clear and EAX = 10000h less
;               the DTA's offset, the bytes from it to its segment's end.
;               CF set for any other caller, and for a DTA the box did
;               not give that way (VDM.INC vdm_setdta).  Others kept.
;---------------------------------------------------------------------
fcb_segleft:
        cmp     word ptr [ebp+F_CS],SEL_CODE32
        jne     fsl_no
        cmp     dword ptr [ebp+F_EIP],1
        jne     fsl_no                  ; the kernel's own call
        mov     eax,[dta_ptr]
        cmp     eax,dword ptr ds:[vdm_dtaflat]
        jne     fsl_no                  ; moved since, by someone else
        mov     eax,10000h
        sub     eax,dword ptr ds:[vdm_dtaoff]
        clc
        ret
fsl_no:
        stc
        ret

;---------------------------------------------------------------------
; fcb_room - how many bytes may be moved at the DTA.  EAX; everything
;            else preserved.  See the long note in fcb_io for what
;            this is standing in for.
;---------------------------------------------------------------------
fcb_room:
        push    ecx
        push    edx
        mov     eax,10000h              ; the API's own ceiling
        mov     edx,[dta_ptr]
        mov     ecx,[r3_base]           ; is the DTA inside the running
        or      ecx,ecx                 ; program's slot?  A DOS box's is
        jz      fcb_rmout               ; not, and is bounded below instead
        cmp     edx,ecx
        jb      fcb_rmout
        add     ecx,[r3_size]
        cmp     edx,ecx
        jae     fcb_rmout
        sub     ecx,edx
        cmp     eax,ecx
        jbe     fcb_rmout
        mov     eax,ecx

;--- AND THE SAME QUESTION buf_ok ANSWERS FOR 3Fh, asked here instead
;--- because this routine exists to TRIM rather than to refuse: a
;--- block read that runs out of room is a short read, which the API
;--- has a way of saying, and 27h answering "1 record" is a better
;--- answer than 27h answering "access denied".
;---
;--- A DTA at FFFF:FFF0 is sixteen bytes from PMDOS.SYS, and a block
;--- read of 128-byte records crosses that without any part of the
;--- copy loop noticing.  A DTA down in the real-mode stack is the
;--- other half of it, and 1Ah will set one anywhere at all.
fcb_rmout:
        cmp     edx,DOS_BASE
        jae     fcb_rmk                 ; a slot's DTA; bounded above already
        mov     ecx,DOS_BASE
        sub     ecx,edx
        cmp     eax,ecx
        jbe     fcb_rmk
        mov     eax,ecx
fcb_rmk:
        mov     ecx,eax
        mov     eax,edx
        call    cbuf_ok                 ; preserves both, so EAX comes back
        mov     eax,ecx                 ; as the DTA and ECX as the room
        jnc     fcb_rmdone
        xor     eax,eax                 ; no room at all: fcb_io then leaves
fcb_rmdone:                             ; the file untouched and says so
        pop     edx
        pop     ecx
        ret

;---------------------------------------------------------------------
; fcb_bind - hand back the table entry this FCB's file is open on, in
;            EDI, opening it again if the entry has been recycled.
;            CF with AX = error if the file cannot be reached at all.
;
; THE COMPARISON IS THE WHOLE ROUTINE.  An index alone proves nothing
; - index seven is index seven whoever is in it - so the FCB carries
; the claim id the entry had when it was opened and the owner it was
; opened for, and all three have to agree before the cached binding is
; believed.  Any disagreement is not an error: it means the entry has
; been reused since, and the file is simply opened again from the name
; the FCB is still carrying.
;---------------------------------------------------------------------
fcb_bind:
        call    fcb_bound               ; still open where it was?
        jnc     fbd_ret
        push    eax
        push    ebx
        push    ecx
        push    esi
        jmp     fcb_reopen

;---------------------------------------------------------------------
; fcb_bound - fcb_bind's comparison alone: CF clear and EDI = the entry
;             when the FCB is still open on it (and it is now the most
;             recently used); CF set when it is not.  10h asks this
;             first, because a share's FCB that is no longer open has
;             nothing to close (fn10).  Others kept.
;---------------------------------------------------------------------
fcb_bound:
        push    eax
        push    esi
        mov     esi,[fq_ptr]
        movzx   eax,byte ptr [esi+FCBR_SFN]

        ; AND AN FCB FULL OF ZEROES MUST NOT LOOK LIKE A BINDING.  It
        ; is the commonest FCB there is - a program clears a buffer and
        ; fills in the name - and index zero is a real, in-use entry:
        ; it is the standard input.  The stamp would have agreed with
        ; it too, because the three standard entries are planted by
        ; sft_init and never go through sft_new, so nothing ever gave
        ; them one and theirs is zero as well.  A freshly cleared FCB
        ; therefore bound itself to CON, and the first record read
        ; waited for somebody to type ninety-six bytes.  Two tests are
        ; cheaper than one: the standard handles are never an FCB's,
        ; and a claim id of zero was never handed out.
        cmp     eax,3
        jb      fbd_no
        cmp     eax,MAX_HANDLES
        jae     fbd_no
        mov     edi,eax
        imul    edi,SFT_LEN
        add     edi,OFFSET sft_tbl
        test    dword ptr [edi+SFT_FLAGS],SFTF_INUSE
        jz      fbd_no
        movzx   eax,word ptr [esi+FCBR_STAMP]
        or      eax,eax
        jz      fbd_no
        cmp     eax,[edi+SFT_STAMP]
        jne     fbd_no
        mov     eax,[esi+FCBR_OWN]
        cmp     eax,[edi+SFT_OWNER]
        jne     fbd_no
        call    fcb_touch               ; still ours, and now the most
        pop     esi                     ; recently used of the FCBs
        pop     eax
        clc
fbd_ret:
        ret
fbd_no:
        pop     esi
        pop     eax
        stc
        ret

fcb_reopen:                             ; (fcb_bind's four pushes)
        call    fcb_path                ; a wildcard's first match, as 0Fh
        jc      fcb_bbad
        mov     eax,2
        call    fcb_openx
        jc      fcb_bbad
        movzx   ebx,ax
        mov     edi,esi                 ; open_core hands back the entry
        call    fcb_adopt
        pop     esi
        pop     ecx
        pop     ebx
        pop     eax
        clc
        ret
        ; AX = WHY, kept: it was popped over until 2026-12-13, and 10h's
        ; 59h said whatever EAX had held before the call
fcb_bbad:
        pop     esi
        pop     ecx
        pop     ebx
        add     esp,4
        stc
        ret

;---------------------------------------------------------------------
; fcb_openx / fcb_createx - open_core and create_core with the pool's
;             recycling behind them: when the table is full, close the
;             FCB that has waited longest and try once more.
;
;   fcb_openx    ESI -> path, EAX = mode
;   fcb_createx  ESI -> path, ECX = attributes, [create_new] set
;   both -> AX = index, ESI = the entry, or CF with AX = error
;
; THE ERROR KEEPS ITS CF.  Until 2026-12-13 the CMP that asks whether it
; was "too many open files" was the last thing before the return, and
; it clears CF for every code above 4: an FCB open or create refused
; with 5 (a directory, an image in use) or 32 (a file another program
; holds in a deny mode) came back AL = 0, the FCB stamped with the code
; as its table index (SHR.TXT).
;
; EVERY DOOR INTO THE TABLE NEEDS THIS, not just the re-open.  The
; first version had the eviction inside fcb_bind alone, on the
; reasoning that recycling is what a stale FCB needs - and the
; thirty-third 0Fh in a row then failed with "too many open files",
; which is precisely the case the recycling exists to prevent.  Real
; DOS calls its LRUFcb from the open and the create as well as from
; the regeneration, for the same reason.
;
; IN THE FCB TABLE'S SLOTS: fq_tab is set while either runs, and the
; entry is one past the handles' (sft_find, fcb_tabroom).
;---------------------------------------------------------------------
fcb_openx:
        mov     byte ptr [fq_tab],1
        call    fcb_openx1
        mov     byte ptr [fq_tab],0     ; MOV keeps the CF
        ret
fcb_createx:
        mov     byte ptr [fq_tab],1
        call    fcb_createx1
        mov     byte ptr [fq_tab],0
        ret

fcb_openx1:
        mov     [fq_opath],esi
        mov     [fq_omode],eax
        call    net_drive_file          ; a share's file: the driver opens
        jnc     fcb_netopen             ; it (AL = the drive)
        mov     esi,[fq_opath]
        mov     eax,[fq_omode]
        mov     dword ptr [open_share],OM_COMPAT OR OM_RDWR   ; as SHARE judged
        mov     byte ptr [oc_fcb],1                            ; see open_core
        call    open_core                                      ; every FCB open
        jnc     fcb_oxout
        cmp     ax,ERR_NOHANDLES
        je      fcb_oxevict
fcb_oxfail:
        mov     byte ptr [oc_fcb],0
        stc                             ; the CMP took it away
        ret
fcb_oxevict:
        call    fcb_evict
        jc      fcb_oxfull
        mov     esi,[fq_opath]
        mov     eax,[fq_omode]
        mov     dword ptr [open_share],OM_COMPAT OR OM_RDWR
        call    open_core
fcb_oxout:
        mov     byte ptr [oc_fcb],0     ; MOV keeps open_core's CF
        ret
fcb_oxfull:
        mov     byte ptr [oc_fcb],0
        mov     ax,ERR_NOHANDLES
        stc
        ret

; AND THE CREATE IS JUDGED AS A CREATE IN COMPATIBILITY MODE: 3Ch's own
; open_share, which create_core gives SHARE.  fcb_createx did not set it
; until 2026-12-13, and a 16h was judged in the mode of whatever open
; came before it - after a 3Dh in deny none, a file another program held
; in deny write was emptied without a question (FCB.TXT, F2).
fcb_createx1:
        mov     [fq_opath],esi
        mov     [fq_omode],ecx
        call    net_drive_file          ; a share's file: the driver makes
        jnc     fcb_netcreate           ; it (AL = the drive)
        mov     esi,[fq_opath]
        mov     ecx,[fq_omode]
        mov     dword ptr [open_share],OM_COMPAT OR OM_RDWR
        call    create_core
        jnc     fcb_cxout
        cmp     ax,ERR_NOHANDLES
        jne     fcb_oxfail              ; (oc_fcb is 0 already)
        call    fcb_evict
        jc      fcb_oxfull
        mov     esi,[fq_opath]
        mov     ecx,[fq_omode]
        mov     byte ptr [create_new],0
        mov     dword ptr [open_share],OM_COMPAT OR OM_RDWR
        call    create_core
fcb_cxout:
        ret

;---------------------------------------------------------------------
; fcb_netopen / fcb_netcreate - fcb_openx's and fcb_createx's on a
;             share.  AL = the drive, [fq_opath] the path, [fq_omode] a
;             create's attributes.  -> AX = index, ESI = the entry, or
;             CF and AX = why not.
;
; THE OPEN IS AN FCB'S AT THE SERVER: sharing 7 (OM_NETFCB), which the
; driver sends as compatibility mode (SMBFS judged) - Microsoft's
; redirector sends an FCB's open as "FCB mode" (access 00FFh, measured
; under Windows for Workgroups 3.11, FCB.TXT), and a server takes that as
; compatibility mode.  A file another program holds in a way that
; refuses it asks INT 24h, as an open in compatibility mode does on a
; share (net_share): Retry opens again, and Fail is AL = FFh with 59h 83
; - at class 0Dh, action 4, locus 1, which is what that redirector
; leaves after an FCB's (fcb_netf24).  A read-only file opens for reading
; (DOS4SRC dos\open.asm: a network FCB's open of a read-only file is
; read access), and a directory is "file not found", as there.
;
; THE DRIVER KEEPS SIXTEEN FILES OPEN A SHARE (SMBFS NET_OPEN_MAX).  When
; it says "too many open files", the FCB file on the share that has
; waited longest is closed and the open asked again, as the table's own
; recycling does (fcb_evict): a program's twentieth FCB on a share opens.
; The table is made room in first (fcb_mkroom), so that a 4 from the
; open is the driver's.
;---------------------------------------------------------------------
fcb_netopen:
        mov     [fq_ndrv],al
        mov     byte ptr [fq_onnet],1   ; the block device's locus (fcb_fail)
        mov     byte ptr [fq_nacc],OM_NETFCB OR OM_RDWR
fno_again:
        call    fcb_mkroom
        jc      fno_ret
        mov     al,[fq_ndrv]
        mov     ebx,REDIR_OPEN
        call    net_req_begin
        mov     esi,[fq_opath]
        call    net_setpath
        movzx   eax,byte ptr [fq_nacc]  ; NR_SPARE 0: open, never create
        mov     [net_req+NR_COUNT],eax
        call    net_newsft              ; -> ESI = the entry
        jc      fno_why
        movzx   eax,byte ptr [fq_nacc]
        mov     [esi+SFT_SHARE],eax
        and     eax,3
        mov     [esi+SFT_MODE],eax
fno_have:
        movzx   eax,word ptr [net_tmph]
        clc
fno_ret:
        ret
fno_why:
        cmp     ax,ERR_NOHANDLES
        jne     fno_access
        call    fcb_netroom
        jnc     fno_again
        jmp     short fno_full
fno_access:
        cmp     ax,ERR_ACCESS
        jne     fno_share
        test    byte ptr [fq_nacc],3
        jz      fno_share               ; refused for reading as well
        mov     esi,[fq_opath]
        call    fcb_netattr             ; -> AL
        jc      fno_deny
        test    al,ATTR_DIR
        jnz     fno_dir
        test    al,ATTR_READONLY
        jz      fno_deny
        mov     byte ptr [fq_nacc],OM_NETFCB    ; for reading
        jmp     fno_again
fno_dir:
        mov     ax,ERR_NOFILE
        stc
        ret
fno_deny:
        mov     ax,ERR_ACCESS
        stc
        ret
fno_full:
        mov     ax,ERR_NOHANDLES
        stc
        ret
fno_share:
        call    net_share               ; ZF: Retry
        je      fno_again
        jmp     fcb_netf24

fcb_netcreate:
        mov     [fq_ndrv],al
        mov     byte ptr [fq_onnet],2   ; the network's locus (fcb_fail)
fnc_again:
        call    fcb_mkroom
        jc      fno_ret
        mov     al,[fq_ndrv]
        mov     ebx,REDIR_OPEN
        call    net_req_begin
        mov     esi,[fq_opath]
        call    net_setpath
        mov     dword ptr [net_req+NR_COUNT],OM_NETFCB OR OM_RDWR
        mov     eax,[fq_omode]          ; the attributes a file is made with,
        and     eax,ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM
        or      eax,ATTR_ARCHIVE        ; and archive, as Microsoft's
        mov     [net_req+NR_ATTR],eax   ; redirector sends an FCB's (FCB.TXT)
        mov     dword ptr [net_req+NR_SPARE],NR_OVERWRITEIF
        call    net_newsft              ; -> ESI = the entry
        jc      fnc_why
        mov     dword ptr [esi+SFT_MODE],OM_RDWR
        mov     dword ptr [esi+SFT_SHARE],OM_NETFCB OR OM_RDWR
        jmp     short fno_have
fnc_why:
        cmp     ax,ERR_NOHANDLES
        jne     fnc_share
        call    fcb_netroom
        jnc     fnc_again
        jmp     short fno_full
fnc_share:
        call    net_share               ; ZF: Retry
        je      fnc_again
;--- fcb_netf24 - CF and AX = why an FCB's open or create on a share
;--- failed.  After a Fail to INT 24h, 59h's 83 is at class 0Dh, action 4
;--- and locus 1: what MS-DOS 6.22 says after an FCB's open there under
;--- Microsoft's redirector (FCB.TXT); a handle's open says 0Ah, 2, 3.
;--- And after an FCB's record call there that a lock was in the way of
;--- (fio_nfail, FCB53.TXT); a handle's read or write says 0Ah, 2, 3.
fcb_netf24:
        cmp     ax,ERR_FAIL24
        jne     fnf24_out
        mov     word ptr [crit_f59],010Dh       ; class, locus
        mov     byte ptr [crit_f59+2],04h       ; action
fnf24_out:
        stc
        ret

;---------------------------------------------------------------------
; fcb_mkroom - a free entry in the table, the FCB entry that has waited
;              longest closed for it if need be (fcb_evict).  CF and AX =
;              ERR_NOHANDLES if every entry is a handle's.  Others kept.
; fcb_netroom - close the FCB entry on the share fq_ndrv that has waited
;              longest (fcb_evictd).  CF if there is none.  Others kept.
;
; THE ENTRY sft_new WILL CLAIM, asked of sft_find (INT21.INC).  This had
; a copy of the search without its jft_ref test, so a slot a disk change
; left named in a DOS program's table passed for free: nothing was
; closed, the server made or emptied the file, and sft_new then said 4
; (AFTER-REVIEW item 65 LN12).
;---------------------------------------------------------------------
fcb_mkroom:
        push    ebx
        push    esi
        call    sft_find
        jnc     fmr_out
        call    fcb_evict
        jnc     fmr_out
        mov     ax,ERR_NOHANDLES
fmr_out:
        pop     esi
        pop     ebx
        ret

fcb_netroom:
        push    eax
        mov     al,[fq_ndrv]
        mov     [fq_evdrv],al
        pop     eax
        jmp     fcb_evictd

;---------------------------------------------------------------------
; fcb_adopt - EDI = a table entry, EBX = its index.  Stamp the FCB
;             with everything needed to recognise it again, and note
;             the PSP current for a DOS program's call (fq_psp, 0 for
;             the kernel's and a native program's): fcb_pspend's.
;---------------------------------------------------------------------
fcb_adopt:
        push    eax
        push    esi
        mov     esi,[fq_ptr]
        mov     [esi+FCBR_SFN],bl
        mov     eax,[edi+SFT_STAMP]
        mov     [esi+FCBR_STAMP],ax
        mov     eax,[edi+SFT_OWNER]
        mov     [esi+FCBR_OWN],eax
        mov     eax,[edi+SFT_DRIVE]
        inc     eax
        and     byte ptr [esi+FCBR_DRV],FCBR_WROTE     ; (fcb_fill's to clear)
        or      [esi+FCBR_DRV],al
        call    fcb_touch
        xor     eax,eax
        test    byte ptr [ebp+F_CS],4           ; a DPMI client's
        jnz     fad_psp
        cmp     word ptr [ebp+F_CS],SEL_CODE32
        jne     fad_set                         ; a native program's
        cmp     dword ptr [ebp+F_EIP],1
        jne     fad_set                         ; the kernel's own
fad_psp:
        mov     ax,word ptr ds:[vdm_curpsp]     ; a DOS box's (fcb_segleft)
fad_set:
        mov     word ptr [fq_psp+ebx*2],ax
        pop     esi
        pop     eax
        ret

;---------------------------------------------------------------------
; fcb_unbind - this FCB no longer has a file.  Only the close needs
;              it; everything else leaves the binding in place on
;              purpose, so the next call finds it still there.
;---------------------------------------------------------------------
fcb_unbind:
        push    esi
        mov     esi,[fq_ptr]
        mov     byte ptr [esi+FCBR_SFN],FCBR_NONE
        pop     esi
        ret

;---------------------------------------------------------------------
; fcb_touch - EDI = a table entry: mark it the most recently used of
;             the FCB entries.  Zero means "not an FCB's" and is
;             skipped on the wrap, because a handle must never look
;             like the oldest FCB.
;---------------------------------------------------------------------
fcb_touch:
        push    eax
        mov     eax,[fq_lru]
        inc     eax
        jnz     fcb_tok
        inc     eax
fcb_tok:
        mov     [fq_lru],eax
        mov     [edi+SFT_FCBLRU],eax
        pop     eax
        ret

;---------------------------------------------------------------------
; fcb_evict - close the FCB entry that has waited longest, freeing a
;             table slot.  CF if there is not one - which means every
;             entry in the table is a real handle and the caller is
;             simply out of files.
; fcb_evictd - the same among one drive's FCB entries only, the drive
;              (0 = A) in [fq_evdrv]: a share whose driver has no room.
;---------------------------------------------------------------------
fcb_evict:
        mov     byte ptr [fq_evdrv],0FFh        ; any drive's
fcb_evictd:
        push    eax
        push    ebx
        push    ecx
        push    edx
        push    esi
        xor     edx,edx                 ; the candidate, 0 = none yet
        mov     eax,-1                  ; and its age
        mov     esi,OFFSET sft_tbl
        mov     ecx,MAX_HANDLES
fcb_evlp:
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jz      fcb_evnext
        mov     ebx,[esi+SFT_FCBLRU]
        or      ebx,ebx
        jz      fcb_evnext              ; a handle, not an FCB
        cmp     byte ptr [fq_evdrv],0FFh
        je      fcb_evany
        push    eax
        mov     eax,[esi+SFT_DRIVE]
        cmp     al,[fq_evdrv]
        pop     eax
        jne     fcb_evnext              ; another drive's
fcb_evany:
        cmp     ebx,eax
        jae     fcb_evnext
        mov     eax,ebx
        mov     edx,esi
fcb_evnext:
        add     esi,SFT_LEN
        loop    fcb_evlp
        or      edx,edx
        jz      fcb_evnone
        mov     esi,edx
        call    sft_close               ; writes the size and stamp back,
                                        ; then frees the entry
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        clc
        ret
fcb_evnone:
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; fcb_tabroom - sft_find's slots for an FCB's file (fq_tab), EAX = one
;               past the handles' on entry.  -> EBX = the first slot and
;               EAX one past the last; CF if the FCB table has all the
;               entries it may have, which fcb_evict makes one of.  With
;               no slot past the handles' the handles' are kept, as
;               before: only if FCB_TOP (PMDOS.INC) is made 0, as it
;               keeps 16 past FILES=64.  The rest kept.
;
; MS-DOS 6.22 OPENS AN FCB'S FILE IN A TABLE OF ITS OWN, never in the
; handles' (FCBS=; DOS4SRC dos\fcbio2.asm, LRUFcb): measured, six FCBs
; take no handle, and with every handle open an FCB's 0Fh and 16h still
; work; past the table's size the entry the longest unused is taken.
; It has 4 entries (FCBS=4,0), or 16 with SHARE and no FCBS= line
; (KC61.TXT round 8, R8-3).  Here the FCB table is the slots past
; FILES=, 80 minus FILES= of them, and as many of those as FCBS= says
; (fcb_tabmax, CONFIG.INC cfg_fcbs; 0 for no FCBS= line).  Until
; 2026-12-24 an FCB took a handle's slot, and with the handles used up
; its open answered FFh (AFTER-REVIEW item 61 KQ13, KD59).
;---------------------------------------------------------------------
FCB_TABNONE     EQU     4               ; FCBS='s default
FCB_TABSHARE    EQU     16              ; ...and SHARE's
fcb_tabroom:
        cmp     eax,MAX_HANDLES
        jae     ftr_handles             ; no slot past the handles'
        push    ecx
        push    edx
        push    esi
        mov     ebx,eax                 ; the first FCB slot
        movzx   ecx,byte ptr [fcb_tabmax]
        or      ecx,ecx
        jnz     ftr_count
        mov     ecx,FCB_TABNONE
        cmp     byte ptr [share_on],0
        je      ftr_count
        mov     ecx,FCB_TABSHARE
ftr_count:
        xor     edx,edx                 ; EDX = the entries in use
        mov     esi,ebx
        imul    esi,SFT_LEN
        add     esi,OFFSET sft_tbl
ftr_lp:
        cmp     eax,MAX_HANDLES
        jae     ftr_counted
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jz      ftr_next
        inc     edx
ftr_next:
        add     esi,SFT_LEN
        inc     eax
        jmp     short ftr_lp
ftr_counted:                            ; EAX = MAX_HANDLES
        cmp     edx,ecx
        pop     esi
        pop     edx
        pop     ecx
        jae     ftr_full
        clc
        ret
ftr_full:
        stc
        ret
ftr_handles:
        mov     ebx,3
        clc
        ret

;---------------------------------------------------------------------
; fcb_pspend - AX = a child PSP that has ended (VDM.INC, vdm_kidendt):
;              the files FCBs opened while it was current are closed
;              (fq_psp).  Everything preserved.
;
; AS MS-DOS 6.22 ENDS ONE: a 55h child or a 4Bh AL=1 child that opened
; an FCB's file and ended by 4Ch, a ^C, a fault or INT 20h has let the
; entry go - with SHARE closed, the size on the disk; without it
; dropped (DOS4SRC dos\abort.asm, DOS_ABORT: the sharer's close by the
; PSP, then the PSP's FCB entries zeroed).  The parent's next call
; through the FCB opens the file again (fcb_bind), as 6.22 does without
; SHARE (measured, KC61.TXT round 8, R8-1).  Until 2026-12-24 the file
; stayed open until the program ended (AFTER-REVIEW item 61 KD3).
;---------------------------------------------------------------------
fcb_pspend:
        pushad
        movzx   eax,ax
        or      eax,eax
        jz      fpe_out
        mov     edx,[cur_own]
        mov     esi,OFFSET sft_tbl + 3 * SFT_LEN
        mov     ebx,3                   ; the slot ESI is
fpe_lp:
        cmp     ebx,MAX_HANDLES
        jae     fpe_out
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jz      fpe_next
        cmp     dword ptr [esi+SFT_FCBLRU],0
        je      fpe_next                ; a handle's
        cmp     [esi+SFT_OWNER],edx
        jne     fpe_next                ; another program's
        cmp     ax,word ptr [fq_psp+ebx*2]
        jne     fpe_next                ; opened with another PSP current
        cmp     byte ptr [jft_ref+ebx],0
        jne     fpe_next                ; a table names it after all
        push    eax
        push    ebx
        push    edx
        push    esi
        call    sft_close
        pop     esi
        pop     edx
        pop     ebx
        pop     eax
fpe_next:
        add     esi,SFT_LEN
        inc     ebx
        jmp     short fpe_lp
fpe_out:
        popad
        ret

;---------------------------------------------------------------------
; fcb_fill - EDI = the entry just opened or created: put what an open
;            is supposed to put in the caller's FCB.
;
; The record size becomes 128 and the current block becomes zero.  The
; CURRENT RECORD BYTE IS DELIBERATELY LEFT ALONE, because DOS leaves
; it alone: the documented sequence is "open, then zero the record
; yourself", and a program that sets it before the open would find its
; setting thrown away by a kernel that was tidier than the one it was
; written for.
;---------------------------------------------------------------------
fcb_fill:
        push    eax
        push    esi
        mov     esi,[fq_ptr]
        and     byte ptr [esi+FCBR_DRV],(NOT FCBR_WROTE) AND 0FFh ; (fn10)
        mov     word ptr [esi+FCB_RECSIZ],128
        mov     word ptr [esi+FCB_EXTENT],0
        mov     eax,[edi+SFT_SIZE]
        mov     [esi+FCB_FILSIZ],eax
        ; NOT one dword: the table keeps time then date, the FCB keeps
        ; date then time, and the two fields are adjacent in both.
        mov     ax,[edi+SFT_TIME]
        mov     [esi+FCB_FTIME],ax
        mov     ax,[edi+SFT_DATE]
        mov     [esi+FCB_FDATE],ax
        test    dword ptr [edi+SFT_FLAGS],SFTF_DEVICE
        jnz     fcb_flout               ; a device has no drive to report
        mov     eax,[edi+SFT_DRIVE]
        inc     eax
        mov     [esi+FCB_DRIVE],al
fcb_flout:
        pop     esi
        pop     eax
        ret

;---------------------------------------------------------------------
; How an FCB call answers.  There is no carry flag in this API and no
; error code either - a byte of AL is the whole vocabulary - so the
; failure path still records the reason where 59h can find it, which
; is the only way a program can ask what went wrong.
;---------------------------------------------------------------------
fcb_ok:
        mov     byte ptr [ebp+F_EAX],0
        jmp     i21_ok

fcb_deny:                               ; a caller's FCB or DTA that is not
        mov     ax,ERR_ACCESS           ; all its own - see fcb_get
fcb_fail:                               ; AX = the reason, for 59h
        call    err_notecr              ; 83 after a Fail (INT21.INC)
        ; AND WHERE: a share's error is at the locus Microsoft's
        ; redirector gives it under MS-DOS 6.22 (FCB.TXT, measured) - 2,
        ; the block device's, for 0Fh and 23h; 3, the network's, for 11h,
        ; 12h, 13h, 16h and 17h.  Each net path sets fq_onnet; it said 1
        ; for every one, as for a disk's, until 2026-12-13.  ON A DISK
        ; (fq_onnet 0) the code's row says it: 2 for 2, 3, 18 and 80, as
        ; MS-DOS 6.22 answers 23h, 0Fh, 11h-13h, 16h and 17h (FCB.TXT
        ; R2); the rows said 1 until 2026-12-20 (err_xlat).  err_live
        ; writes it once err_onnet is the call's.
        push    eax
        mov     al,[fq_onnet]
        mov     [err_onnet],al
        pop     eax
        call    err_live
        mov     byte ptr [ebp+F_EAX],0FFh
        jmp     i21_ok
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; State.  One FCB call at a time, like every other INT 21h here.
;=====================================================================
fq_user     dd  0                       ; what the caller passed
fq_ptr      dd  0                       ; and the plain FCB inside it
fq_isx      db  0                       ; it was an extended one
fq_attr     db  0                       ; and this was its attribute byte
fq_drv      db  0                       ; the drive, 1-based and resolved
fq_hit      db  0                       ; a wildcard call did something (13h
                                        ; on a share: 1 matched, 2 refused)
fq_bad      db  0                       ; ...and something else went wrong
fq_haslfn   db  0                       ; 17h: the file found has a long name
fq_first    dd  0                       ; ...and its chain starts at this slot
fq_pflag    db  0                       ; 29h's flag bits
fq_amb      db  0                       ; 29h saw a wildcard
            db  0
fq_op       db  0                       ; which of the six I/O calls
fq_err      db  0                       ; the answer being assembled
fq_far      db  0                       ; ...the record is past 4GB
            db  0
fq_sft      dd  0                       ; the entry it is running on
fq_cnt      dd  0                       ; records asked for
fq_recsz    dd  0
fq_recpos   dd  0                       ; in records
fq_bpos     dd  0                       ; the same, in bytes
fq_bytes    dd  0                       ; how many to move
fq_done     dd  0                       ; how many moved
fq_lru      dd  0                       ; the FCB clock
fq_pstart   dd  0                       ; where 29h's text began
fq_opath    dd  0                       ; what fcb_openx is retrying
fq_omode    dd  0
fq_path     db  20 dup(0)               ; "D:NAME.EXT"
fq_name     db  11 dup(0)               ; the 8.3 pattern
fq_new      db  11 dup(0)               ; 17h's replacement pattern
fq_targ     db  11 dup(0)               ; and what it comes to for one file
            db  0
fq_ent      db  32 dup(0)               ; a directory entry, copied out
; on a share
fq_lid      dd  0                       ; the driver's listing: its id
fq_lidx     dd  0                       ; and the next entry in it
fq_why      dw  0                       ; 13h, 17h: why a file was refused
fq_ndrv     db  0                       ; the share's drive, 0 = A
fq_nacc     db  0                       ; the open mode an open is asking
fq_onnet    db  0                       ; err_onnet for fcb_fail: 0 a disk's
fq_evdrv    db  0                       ; fcb_evictd's drive, FFh any
fq_tab      db  0                       ; 1: sft_find's slot is an FCB's
fcb_tabmax  db  0                       ; FCBS='s number, 0 = none given
fq_one      db  FQ_ONELEN dup(0)        ; the name the listing gave
fq_two      db  16 dup(0)               ; 17h: the name it is to have
fq_psp      dw  MAX_HANDLES dup(0)      ; the PSP each FCB entry was
                                        ; opened under (fcb_adopt)
_DDATA  ENDS
_DOS    SEGMENT
