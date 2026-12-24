;=====================================================================
; RMNAME.INC - the calls that make, unmake and rename names:
;              39h MD, 3Ah RD, 56h rename and move, 60h TRUENAME, and
;              29h, which parses a name into an FCB.
;
; ALL FIVE WERE "FUNCTION NOT SUPPORTED" UNTIL v0.60.  Nothing that ran
; on RMDOS before then asked: Windows' start-up only reads.  The first
; thing that did was the 16-bit COMMAND.COM in a Windows DOS session,
; which is a DOS prompt - MD, RD and REN are three of its commands, and
; it asks 60h for the batch file it is running, for DIR's heading and
; for COPY's "a file cannot be copied onto itself".  A DOS box that
; cannot rename a file is not a DOS box.
;
; Built on the same three pieces as everything else here: rd_path for
; where a name lives, dir_find for whether it is there, dir_alloc for
; a new entry.  Long names are not made - RMDOS is an 8.3 DOS - but
; they are not orphaned either: an entry that is renamed or removed
; takes the long-name pieces in front of it with it.
;=====================================================================

IFNDEF ERR_CURDIR
ERR_CURDIR      EQU     16              ; attempt to remove the current directory
ENDIF
IFNDEF ERR_NOTSAME
ERR_NOTSAME     EQU     17              ; not the same device
ENDIF

;---------------------------------------------------------------------
; rn_badname - CF if rd_fcb cannot be the name of a new entry: blank,
;              a dot, or wildcards in it.
;---------------------------------------------------------------------
rn_badname:
        push    cx
        push    si
        mov     si,OFFSET rd_fcb
        cmp     byte ptr [si],' '
        je      rnb_bad
        cmp     byte ptr [si],'.'
        je      rnb_bad
        mov     cx,11
rnb_scan:
        cmp     byte ptr [si],'?'
        je      rnb_bad
        inc     si
        loop    rnb_scan
        pop     si
        pop     cx
        clc
        ret
rnb_bad:
        pop     si
        pop     cx
        stc
        ret

;---------------------------------------------------------------------
; rn_fill - a fresh directory entry at rd_dirbuf + BX: the eleven bytes
;           at DS:SI, attribute AL, first cluster EDX, size 0, now.
;---------------------------------------------------------------------
rn_fill:
        pushad
        push    es
        push    cs
        pop     es
        lea     di,[rd_dirbuf + bx]
        cld
        mov     cx,11
        rep     movsb
        stosb                           ; the attribute, at +0Bh
        xor     al,al
        mov     cx,DE_LEN - 12
        rep     stosb                   ; everything after it, zero
        mov     word ptr [rd_dirbuf + bx + DE_CLUSLO],dx
        shr     edx,16
        mov     word ptr [rd_dirbuf + bx + DE_CLUSHI],dx
        call    rd_stamp                ; -> AX time, DX date
        mov     word ptr [rd_dirbuf + bx + DE_TIME],ax
        mov     word ptr [rd_dirbuf + bx + DE_DATE],dx
        pop     es
        popad
        ret

;---------------------------------------------------------------------
; rn_droplfn - BX = an 8.3 entry in rd_dirbuf.  The long-name pieces
;              in front of it, in this sector, are marked deleted: an
;              entry renamed or removed by a DOS that cannot make long
;              names must not leave one pointing at the wrong file.
;              (Pieces in the sector before are left; their checksum
;              no longer matches anything, which is how an LFN reader
;              knows to ignore them.)
;---------------------------------------------------------------------
rn_droplfn:
        push    ax
        push    bx
rdl_back:
        sub     bx,DE_LEN
        jb      rdl_out
        mov     al,byte ptr [rd_dirbuf + bx + DE_ATTR]
        and     al,3Fh
        cmp     al,0Fh
        jne     rdl_out
        cmp     byte ptr [rd_dirbuf + bx],0E5h
        je      rdl_out
        mov     byte ptr [rd_dirbuf + bx],0E5h
        jmp     short rdl_back
rdl_out:
        pop     bx
        pop     ax
        ret

;---------------------------------------------------------------------
; rn_cwdat - CF if some drive is standing in the directory whose first
;            cluster is EBX, on the volume [rn_vol].  Every drive's, not
;            just this one's.  A redirector's drive is passed over - the
;            cluster word in its CDS is its own, not a cluster.  SI is
;            used.  The volume is asked of vol_row, the table: rd_getvol
;            would mount the drive, and a diskette drive whose CDS had the
;            same number in it would be read - or "not ready" asked about
;            - in the middle of a REN on C:.
;---------------------------------------------------------------------
rn_cwdat:
        push    eax
        push    cx
        push    dx
        push    di
        push    fs
        mov     fs,word ptr cs:[rd_lowseg]      ; the CDS is in the block
        xor     cx,cx                           ; below 64K
rcw_cds:
        mov     ax,CDS_LEN
        mul     cx
        mov     di,ax
        test    byte ptr fs:[RL_CDS + di + CDS_FLAGS + 1],NC_ISNET
        jnz     rcw_next
        cmp     ebx,dword ptr fs:[RL_CDS + di + CDS_CLUS]
        jne     rcw_next
        mov     al,cl
        call    vol_row                 ; -> SI
        jc      rcw_next
        cmp     si,[rn_vol]
        jne     rcw_next
        stc
        jmp     short rcw_out
rcw_next:
        inc     cx
        cmp     cx,LASTDRIVE
        jb      rcw_cds
        clc
rcw_out:
        pop     fs
        pop     di
        pop     dx
        pop     cx
        pop     eax
        ret

;---------------------------------------------------------------------
; rn_cwdfix - a directory has just been renamed where it stands:
;             rd_canbuf is its old name as rd_canon spells it
;             ("C:\A\OLD"), rn_new its new eleven bytes.  Every drive on
;             the volume [rn_vol] standing BELOW it has the name changed
;             in its CDS text, which is what a relative name is walked
;             from here.  MS-DOS leaves the old text there and goes on
;             from the cluster in the CDS; with the old text this DOS
;             answered "path not found" for every relative name until
;             the next CD.  A text that would no longer fit the CDS (66
;             characters and the NUL - 64 bytes for 47h after "C:\") is
;             left as it was.  rd_pathbuf is the scratch.  No disk is
;             touched.  Registers kept.
;---------------------------------------------------------------------
RCF_TEXT        EQU     CDS_FLAGS       ; the text's 67 bytes, which end
                                        ; where the flags start
rn_cwdfix:
        pushad
        push    es
        push    fs
        push    cs
        pop     es
        mov     fs,word ptr cs:[rd_lowseg]
        cld

        ; the old name's length, and where its last component starts
        mov     si,OFFSET rd_canbuf
        mov     bx,si
rcf_len:
        lodsb
        or      al,al
        jz      rcf_lened
        cmp     al,'\'
        jne     rcf_len
        mov     bx,si                   ; just past this '\'
        jmp     short rcf_len
rcf_lened:
        dec     si
        sub     si,OFFSET rd_canbuf
        mov     [rcf_oldlen],si
        sub     bx,OFFSET rd_canbuf
        mov     [rcf_cut],bx

        ; the new name as text, as rd_canon spells one: "NAME.EXT"
        mov     si,OFFSET rn_new
        mov     di,OFFSET rcf_new
        mov     cx,8
rcf_base:
        lodsb
        cmp     al,' '
        je      rcf_baseend
        stosb
        loop    rcf_base
rcf_baseend:
        mov     si,OFFSET rn_new + 8
        cmp     byte ptr [si],' '
        je      rcf_newend
        mov     al,'.'
        stosb
        mov     cx,3
rcf_ext:
        lodsb
        cmp     al,' '
        je      rcf_newend
        stosb
        loop    rcf_ext
rcf_newend:
        sub     di,OFFSET rcf_new
        mov     [rcf_newlen],di

        xor     cx,cx
rcf_cds:
        mov     ax,CDS_LEN
        mul     cx
        mov     bx,ax
        add     bx,RL_CDS               ; FS:BX = this drive's structure
        test    byte ptr fs:[bx+CDS_FLAGS+1],NC_ISNET
        jnz     rcf_next
        mov     al,cl
        call    vol_row                 ; -> SI: the table, no mount
        jc      rcf_next
        cmp     si,[rn_vol]
        jne     rcf_next
        cmp     word ptr fs:[bx+CDS_TEXT+1],'\:'
        jne     rcf_next                ; not "X:\..."

        ; Its text after "X:\" is the old name's, and a '\' after that?
        ; (The old name is the shorter: the CDS's NUL comes first if not.)
        mov     si,3
rcf_cmp:
        cmp     si,[rcf_oldlen]
        jae     rcf_cmpd
        mov     al,fs:[bx+si]
        cmp     al,[rd_canbuf+si]
        jne     rcf_next
        inc     si
        jmp     short rcf_cmp
rcf_cmpd:
        cmp     byte ptr fs:[bx+si],'\'
        jne     rcf_next                ; the directory itself, or another
                                        ; whose name only starts the same

        ; The new text in rd_pathbuf: up to the name, the new name, and
        ; the rest from the '\' on.  At most RCF_TEXT bytes, the NUL's
        ; included, or it stays as it was.
        push    cx
        mov     di,OFFSET rd_pathbuf
        xor     si,si
rcf_head:
        cmp     si,[rcf_cut]
        jae     rcf_name
        mov     al,fs:[bx+si]
        stosb
        inc     si
        jmp     short rcf_head
rcf_name:
        mov     si,OFFSET rcf_new
        mov     cx,[rcf_newlen]
        rep     movsb
        mov     si,[rcf_oldlen]
rcf_tail:
        cmp     si,RCF_TEXT
        jae     rcf_skip                ; no NUL in the text: leave it be
        mov     al,fs:[bx+si]
        stosb
        inc     si
        or      al,al
        jnz     rcf_tail
        mov     cx,di
        sub     cx,OFFSET rd_pathbuf    ; its length, with the NUL
        cmp     cx,RCF_TEXT
        ja      rcf_skip
        mov     si,OFFSET rd_pathbuf
        xor     di,di
rcf_put:
        lodsb
        mov     fs:[bx+di],al
        inc     di
        loop    rcf_put
rcf_skip:
        pop     cx
rcf_next:
        inc     cx
        cmp     cx,LASTDRIVE
        jb      rcf_cds

        pop     fs
        pop     es
        popad
        ret

;---------------------------------------------------------------------
; rn_trail - CF if the caller's path at ES:SI ends in "\" or "/" after a
;            name ("C:\DIR\"), which DOS answers with 3 in 41h and 56h.
;            "\" and "C:\" are the root and pass.  rd_canon drops the
;            separator, so the caller's own text is looked at.  At most
;            256 characters; a longer one is rd_canon's to refuse.
;---------------------------------------------------------------------
rn_trail:
        push    cx
        push    di
        mov     di,si
        mov     cx,256
rtr_end:
        cmp     byte ptr es:[di],0
        je      rtr_last
        inc     di
        loop    rtr_end
        jmp     short rtr_no
rtr_last:
        cmp     di,si
        je      rtr_no                  ; empty
        dec     di                      ; the last character
        cmp     byte ptr es:[di],'\'
        je      rtr_sep
        cmp     byte ptr es:[di],'/'
        jne     rtr_no
rtr_sep:
        cmp     di,si
        je      rtr_no                  ; "\" alone
        cmp     byte ptr es:[di-1],':'
        je      rtr_no                  ; "C:\"
        pop     di
        pop     cx
        stc
        ret
rtr_no:
        pop     di
        pop     cx
        clc
        ret

;=====================================================================
; 39h - make a directory.  DS:DX -> its name.
;
; A cluster for it, cleared; "." and ".." in its first sector; then its
; entry in the parent.  In that order, so that a parent that cannot
; take another entry costs a cluster given straight back and never a
; name that points at nothing.
;=====================================================================
fn39:
        call    net_canon_dx            ; a redirector's drive?  1103h
        jc      md_nopath
        jz      md_ours
        call    net_nometa              ; a wildcard: 3, before it is asked
        jc      md_nopath               ; ($MKDIR's cMeta; it made one)
        mov     ax,1103h
        jmp     net_simple
md_ours:
        ; MS-DOS 6.22's answers (OPENCR2, 2026-12-01): a name that ends in
        ; "\" and a wildcard are 3, the root 5.  rd_canon drops the "\",
        ; so "MD C:\NEW\" made C:\NEW here, and a wildcard was 5.  The "\"
        ; is net_canon's now, for a redirector's drive too.
        call    rd_path                 ; -> EBX parent, rd_fcb, SI volume
        jc      md_nopath
        call    rn_badname
        jc      md_bad
        ; NONE DEEPER THAN A CURRENT DIRECTORY CAN BE: 5 for a name past 66
        ; characters, as $MKDIR's Check_PathLen refuses it (DOS4SRC
        ; dos\path.asm; MS-DOS 6.22 in a WfW box, SN6, 2026-12-23), so
        ; that CD reaches every directory there is.  Until then this made
        ; one that no CD could stand in.
        cmp     word ptr [rc_nul],OFFSET rd_canbuf + RC_DIRMAX
        ja      md_access
        mov     [rn_vol],si
        mov     dword ptr [rn_parent],ebx
        call    dir_findfcb
        jnc     md_access               ; a file or directory has the name

        call    fat_alloc               ; -> EAX, marked end of chain
        or      eax,eax
        jz      md_access               ; the disk is full
        mov     dword ptr [rn_clus],eax
        call    dir_zero
        jc      md_undo

        ; "." is itself and ".." its parent - 0 for the root, on FAT32
        ; as well, which is what DOS writes and what a walker expects
        mov     eax,dword ptr [rn_clus]
        call    clus2lba
        call    dir_win
        jc      md_undo
        xor     bx,bx
        mov     si,OFFSET rn_dot
        mov     al,ATTR_DIR
        mov     edx,dword ptr [rn_clus]
        call    rn_fill
        mov     bx,DE_LEN
        mov     si,OFFSET rn_dotdot
        mov     edx,dword ptr [rn_parent]
        call    rn_fill
        call    dir_commit

        ; and its name in the parent
        mov     si,[rn_vol]
        mov     eax,dword ptr [rn_parent]
        call    dir_alloc
        jc      md_full                 ; no room: 82, answered 5
        mov     bx,[rd_deoff]
        mov     si,OFFSET rd_fcb
        mov     al,ATTR_DIR
        mov     edx,dword ptr [rn_clus]
        call    rn_fill
        call    dir_commit
        jmp     i21_okflush

md_full:
        mov     ax,ERR_CANTMAKE         ; 5, and 59h 82, as MS-DOS 6.22
        jmp     short md_free           ; answers it (R11)
md_undo:
        mov     ax,ERR_ACCESS
md_free:
        push    ax
        mov     si,[rn_vol]
        mov     eax,dword ptr [rn_clus]
        call    fat_freechain
        call    rd_flush
        pop     ax
        jmp     i21_failmk
md_access:
        jmp     i21_eaccess
md_bad:
        call    rn_wild                 ; a wildcard 3; the root, or ".X", 5
        jc      md_nopath
        jmp     short md_access
md_nopath:
        jmp     i21_enopath

;--- rn_wild - CF if rd_fcb has a '?' in it.  Registers kept.
rn_wild:
        push    ax
        push    cx
        push    di
        push    es
        push    cs
        pop     es
        mov     di,OFFSET rd_fcb
        mov     cx,11
        mov     al,'?'
        cld
        repne   scasb
        pop     es
        pop     di
        pop     cx
        pop     ax
        je      rnw_yes
        clc
        ret
rnw_yes:
        stc
        ret

;=====================================================================
; 3Ah - remove a directory.  DS:DX -> its name.
;
; Refused, as DOS refuses it, when it is not empty (5), when it is where
; some drive is standing (16), and when it is the root.
;=====================================================================
fn3A:
        call    net_canon_dx            ; a redirector's drive?  1101h
        jc      rmd_nopath
        jz      rmd_ours
        call    net_nometa              ; a wildcard, or a drive's current
        jc      rmd_curdir              ; directory: 16, before it is asked,
        call    net_iscwd               ; as $RMDIR answers both (it was
        jc      rmd_curdir              ; given them)
        mov     ax,1101h
        jmp     net_simple
rmd_ours:
        ; MS-DOS 6.22's answers (OPENCR2, 2026-12-01): a name that ends in
        ; "\" is 3 (net_canon's), a wildcard and the root ("C:\DOS\.."
        ; too) are 16 (the root 5 where no drive stands in it: rmd_notone),
        ; a file is 5.  rd_canon drops the "\", so "RD C:\DOS\"
        ; removed C:\DOS here; the rest were 5, 5 and 3.
        call    rd_path
        jc      rmd_nopath
        call    rn_badname              ; the root, ".", or wildcards
        jc      rmd_notone
        mov     [rn_vol],si
        mov     dword ptr [rn_parent],ebx
        call    dir_findfcb
        jc      rmd_nopath
        mov     bx,[rd_deoff]
        test    byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_DIR
        jz      rmd_access              ; a file: 5
        call    rd_declus               ; -> EBX
        mov     dword ptr [rn_clus],ebx
        call    rn_cwdat                ; somebody's current directory?
        jc      rmd_curdir

        ; Empty?  Nothing in it but ".", ".." and deleted entries.
        mov     si,[rn_vol]
        mov     eax,dword ptr [rn_clus]
        call    dir_first
        jc      rmd_empty
rmd_sector:
        mov     eax,dword ptr [rd_dfsec]
        call    dir_win
        jc      rmd_access
        xor     bx,bx
rmd_entry:
        mov     al,byte ptr [rd_dirbuf + bx]
        or      al,al
        jz      rmd_empty               ; the end of the directory
        cmp     al,0E5h
        je      rmd_skip
        cmp     al,'.'
        je      rmd_skip                ; "." and ".."
        mov     al,byte ptr [rd_dirbuf + bx + DE_ATTR]
        and     al,3Fh
        cmp     al,0Fh
        jne     rmd_access              ; a real entry: not empty
rmd_skip:
        add     bx,DE_LEN
        cmp     bx,SECSIZE
        jb      rmd_entry
        call    dir_next
        jnc     rmd_sector
rmd_empty:
        ; The walk moved the window: find the entry again, then go
        mov     si,[rn_vol]
        mov     eax,dword ptr [rn_parent]
        mov     di,OFFSET rd_fcb
        call    dir_find
        jc      rmd_nopath
        mov     bx,[rd_deoff]
        call    rn_droplfn
        mov     byte ptr [rd_dirbuf + bx],0E5h
        call    dir_commit
        mov     eax,dword ptr [rn_clus]
        call    fat_freechain
        jmp     i21_okflush

rmd_notone:
        ; THE ROOT IS 16 ONLY WHERE A DRIVE STANDS IN IT, and 5 where
        ; none does: $RMDIR answers 16 for a path that is some drive's
        ; current directory, and DOS_RMDIR 5 for the root (DOS4SRC
        ; dos\path.asm; MS-DOS 6.22 measured, LOC6.TXT A2).  16 always
        ; until 2026-12-20.  A CDS may spell the root 0 (CDS_CLUS).
        cmp     byte ptr [rd_fcb],' '
        jne     rmd_wild
        mov     [rn_vol],si
        call    rn_cwdat                ; EBX = the root's (rd_path)
        jc      rmd_curdir
        xor     ebx,ebx
        call    rn_cwdat
        jc      rmd_curdir
        jmp     short rmd_access
rmd_wild:
        call    rn_wild                 ; a wildcard: 16
        jnc     rmd_access              ; ".X": 5, as before
rmd_curdir:
        mov     ax,ERR_CURDIR
        jmp     i21_fail
rmd_access:
        jmp     i21_eaccess
rmd_nopath:
        jmp     i21_enopath

;=====================================================================
; 56h - rename.  DS:DX -> the old name, ES:DI -> the new one.
;
; In place when both are in one directory - the eleven bytes change and
; nothing else does, which is how a directory is renamed too.  A FILE
; can also move to another directory of the same drive, as DOS 3+
; allows: its entry is copied there under the new name and the old one
; deleted.  A directory cannot move - its ".." would lie - and DOS
; refuses that too.  No wildcards: COMMAND.COM expands REN's itself.
;=====================================================================
fn56:
        ; A DEVICE AT EITHER END IS 5, as DOS answers it - on a
        ; redirector's drive too (it was 17 there until 2026-12-01).  The
        ; new name was not looked at, so "REN X.TXT NUL" made a file called
        ; NUL - one nothing could open again, every open of the name being
        ; the device's.
        call    rd_esdx                 ; ES:SI = the caller's DS:DX
        call    dev_name
        jnc     ren_access
        mov     es,[bp+F_ES]
        mov     si,[bp+F_DI]
        call    dev_name
        jnc     ren_access

        ; A REDIRECTOR'S DRIVE: 1111h, the old name as the SDA's first and
        ; the new one as its second, and both on the one drive (DOS4SRC
        ; dos/rename.asm and $RENAME, whose search attribute this is).
        ; $RENAME refuses first, as on a disk: a wildcard or a "\" at the
        ; end of either name 3, the old name a drive's current directory
        ; 16, the new one on a letter nobody has 3.  Until 2026-12-01 the
        ; redirector was given them.
        call    net_canon_dx
        jc      ren_nopath
        jz      ren_ours
        mov     [rn_drv2],al
        call    net_nometa
        jc      ren_nopath
        call    net_iscwd
        jc      ren_curdir
        mov     es,[bp+F_ES]
        mov     si,[bp+F_DI]
        call    rn_trail
        jc      ren_nopath
        call    rd_canon                ; -> rd_canbuf, AL = drive
        jc      ren_nopath
        cmp     al,[rn_drv2]
        jne     ren_netother
        call    net_nometa
        jc      ren_nopath
        call    net_name2
        mov     al,ATTR_DIR OR ATTR_HIDDEN OR ATTR_SYSTEM
        call    net_sattr
        mov     ax,1111h
        jmp     net_simple
ren_netother:
        call    cds_inuse               ; ZF: nobody's letter (RMNET.INC)
        jz      ren_nopath
        jmp     ren_notsame

ren_ours:
        mov     es,[bp+F_ES]            ; the new name first, while its
        mov     si,[bp+F_DI]            ; pointer is in hand: a bad path,
        ; a trailing "\" or a wildcard is 3 (DOS4SRC dos\rename.asm)
        call    rn_trail
        jc      ren_nopath
        call    rd_path
        jc      ren_nopath
        call    rn_badname
        jc      ren_nopath
        mov     [rn_drv2],al
        mov     [rn_vol],si
        mov     dword ptr [rn_parent2],ebx
        mov     si,OFFSET rd_fcb
        mov     di,OFFSET rn_new
        call    rn_copy11

        mov     es,[bp+F_DS]
        mov     si,[bp+F_DX]            ; (its "\" was net_canon's to refuse)
        call    rd_path
        jc      ren_nopath
        cmp     al,[rn_drv2]
        jne     ren_notsame
        call    rn_badname
        jc      ren_nopath
        mov     dword ptr [rn_parent],ebx
        mov     si,OFFSET rd_fcb
        mov     di,OFFSET rn_old
        call    rn_copy11

        ; the new name must be free...
        mov     si,[rn_vol]
        mov     eax,dword ptr [rn_parent2]
        mov     di,OFFSET rn_new
        call    dir_find
        jnc     ren_taken
        ; ...and the old one there
        mov     eax,dword ptr [rn_parent]
        mov     di,OFFSET rn_old
        call    dir_find
        jc      ren_nofile
        mov     bx,[rd_deoff]
        test    byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_VOLUME
        jnz     ren_nofile

        ; A DIRECTORY SOME DRIVE STANDS IN KEEPS ITS NAME, as RD keeps
        ; it: 16, as DOS answers ($RENAME's look at every CDS).  Its CDS
        ; would otherwise name a directory that is no longer there.
        test    byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_DIR
        jz      ren_there
        call    rd_declus               ; -> EBX
        call    rn_cwdat
        jc      ren_curdir
        mov     si,[rn_vol]             ; rn_cwdat may have moved the
        mov     eax,dword ptr [rn_parent]       ; window: the entry again
        mov     di,OFFSET rn_old
        call    dir_find
        jc      ren_nofile
        mov     bx,[rd_deoff]
ren_there:
        call    rs_ren                  ; nor one that is open (RMSHARE)

        mov     eax,dword ptr [rn_parent]
        cmp     eax,dword ptr [rn_parent2]
        jne     ren_move

        ; one directory: the name changes where it stands
        call    rn_droplfn
        mov     si,OFFSET rn_new
        lea     di,[rd_dirbuf + bx]
        call    rn_copy11
        mov     al,byte ptr [rd_dirbuf + bx + DE_ATTR]
        push    ax
        call    dir_commit
        pop     ax
        test    al,ATTR_DIR
        jz      ren_done
        call    rn_cwdfix               ; drives standing below it
ren_done:
        jmp     i21_okflush

ren_move:
        test    byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_DIR
        jnz     ren_access
        lea     si,[rd_dirbuf + bx]     ; the whole entry, before the
        mov     di,OFFSET rn_ent        ; window moves
        mov     cx,DE_LEN
        push    es
        push    cs
        pop     es
        cld
        rep     movsb
        pop     es
        mov     eax,dword ptr [rd_delba]
        mov     dword ptr [rn_oldlba],eax
        mov     [rn_oldoff],bx

        mov     si,[rn_vol]
        mov     eax,dword ptr [rn_parent2]
        call    dir_alloc
        jc      ren_access
        mov     bx,[rd_deoff]
        mov     si,OFFSET rn_ent
        lea     di,[rd_dirbuf + bx]
        mov     cx,DE_LEN
        push    es
        push    cs
        pop     es
        cld
        rep     movsb
        pop     es
        mov     si,OFFSET rn_new
        lea     di,[rd_dirbuf + bx]
        call    rn_copy11
        call    dir_commit

        mov     si,[rn_vol]
        mov     eax,dword ptr [rn_oldlba]
        call    dir_win
        jc      ren_access
        mov     bx,[rn_oldoff]
        call    rn_droplfn
        mov     byte ptr [rd_dirbuf + bx],0E5h
        call    dir_commit
        jmp     i21_okflush

ren_notsame:
        mov     ax,ERR_NOTSAME
        jmp     i21_fail
ren_curdir:
        mov     ax,ERR_CURDIR
        jmp     i21_fail
ren_taken:
        ; DOS looks for the old name before the new one: an old name that
        ; is not there is 2 even when the new one is taken
        mov     si,[rn_vol]
        mov     eax,dword ptr [rn_parent]
        mov     di,OFFSET rn_old
        call    dir_find
        jc      ren_nofile
        mov     bx,[rd_deoff]
        test    byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_VOLUME
        jnz     ren_nofile
        call    rs_ren                  ; and an open one before that, as
                                        ; $RENAME has REN_DEL_Check first
ren_access:
        jmp     i21_eaccess
ren_nofile:
        jmp     i21_enofile
ren_nopath:
        jmp     i21_enopath

;--- rn_copy11 - DS:SI -> DS:DI, eleven bytes.  All ours.
rn_copy11:
        push    cx
        push    si
        push    di
        push    es
        push    cs
        pop     es
        mov     cx,11
        cld
        rep     movsb
        pop     es
        pop     di
        pop     si
        pop     cx
        ret

;=====================================================================
; 60h - TRUENAME.  DS:SI -> a name, ES:DI -> 128 bytes for its one true
; spelling (rd_canon).  A device answers as DOS answers it: "C:/CON",
; with the forward slash that says it is not a file in any directory.
;=====================================================================
fn60:
        mov     es,[bp+F_DS]
        mov     si,[bp+F_SI]
        ; MS-DOS 6.22's answers (OPENCR2, 2026-12-01): "" is 2, a drive
        ; with no structure in use is 3, and a name that ends in "\"
        ; keeps it - "C:\DOS\".  This said 3, answered for any letter,
        ; and dropped the "\".
        cmp     byte ptr es:[si],0
        je      f60_noname
        call    rd_canon
        jc      f60_bad
        push    si
        push    fs
        mov     fs,word ptr cs:[rd_lowseg]
        movzx   si,al
        imul    si,si,CDS_LEN
        test    word ptr fs:[RL_CDS + si + CDS_FLAGS],0C000h
        pop     fs
        pop     si
        jz      f60_nodrive             ; neither ours nor a redirector's
        call    rn_trail
        jnc     f60_named
        push    di                      ; "\" back on the end, if there is
        mov     di,OFFSET rd_canbuf     ; room for it and it is not there
f60_end:                                ; already ("C:\")
        cmp     byte ptr [di],0
        je      f60_atend
        inc     di
        jmp     short f60_end
f60_atend:
        cmp     byte ptr [di-1],'\'
        je      f60_slok
        cmp     di,OFFSET rd_canbuf + RC_MAX - 2
        jae     f60_slok
        mov     word ptr [di],'\'       ; "\" and the NUL
f60_slok:
        pop     di
f60_named:

        ; the last component: a device?
        mov     si,OFFSET rd_canbuf + 2
        mov     di,si
f60_last:
        inc     si
        cmp     byte ptr [si],0
        je      f60_gotlast
        cmp     byte ptr [si],'\'
        jne     f60_last
        mov     di,si
        jmp     short f60_last
f60_gotlast:
        inc     di                      ; past the '\' before it
        push    di
        mov     si,di
        mov     di,OFFSET rc_n83
        push    es
        push    cs
        pop     es
        call    rd_name83
        pop     es
        pop     di
        mov     si,OFFSET rd_devtab
f60_dev:
        cmp     byte ptr [si],0FFh
        je      f60_copy
        push    si
        push    di
        inc     si
        mov     di,OFFSET rc_n83
        mov     cx,8
        push    es
        push    cs
        pop     es
        cld
        repe    cmpsb
        pop     es
        pop     di
        pop     si
        je      f60_isdev
        add     si,9
        jmp     short f60_dev
f60_isdev:
        ; "D:/NAME" - the drive, a slash, and the name without the path
        ; or any extension, as DOS 6 spells it
        mov     byte ptr [rd_canbuf + 2],'/'
        mov     si,OFFSET rc_n83
        mov     di,OFFSET rd_canbuf + 3
        mov     cx,8
f60_devname:
        mov     al,[si]
        cmp     al,' '
        je      f60_devend
        mov     [di],al
        inc     si
        inc     di
        loop    f60_devname
f60_devend:
        mov     byte ptr [di],0

f60_copy:
        mov     es,[bp+F_ES]
        mov     di,[bp+F_DI]
        mov     si,OFFSET rd_canbuf
        cld
f60_out:
        lodsb
        stosb
        or      al,al
        jnz     f60_out
        jmp     i21_okw0
f60_bad:
        cmp     ax,ERR_BADDRIVE         ; past LASTDRIVE: 3 as well
        je      f60_nodrive
        jmp     i21_fail
f60_noname:
        jmp     i21_enofile
f60_nodrive:
        jmp     i21_enopath

;=====================================================================
; 5Ah - create a uniquely named file.  DS:DX -> a directory's path with
; room for 13 more bytes behind it, CX = the attributes.  -> AX = the
; handle, and the name made on the end of the caller's path.
;
; MS-DOS 6.22'S, as the real thing answered beside the kernel (OPENCR2,
; NOTES 2026-12-01; the name measured again 2026-12-04): an
; attribute a file cannot have is 5; a "\" goes on the end of the path
; if it has none; the name is eight letters A to P, a nibble each, of
; the time of day - hours, minutes, seconds, hundredths - as MS-DOS's
; clock gives it from the BIOS's tick count; the file is made as 5Bh
; makes one, and a name that is taken - or refused, unless INT 24h was
; answered Fail - is tried again a hundredth later.  A directory that is
; not there is 3, as 5Bh answers it.  UNTIL 2026-12-01 THIS WAS "INVALID
; FUNCTION", which is what a compiler or an installer running in a
; Windows DOS box was told.
;=====================================================================
F5A_DAY     EQU     8640000             ; hundredths in a day
fn5A:
        test    word ptr [bp+F_CX],NOT (ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_ARCHIVE)
        jnz     f5A_deny
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
        mov     cx,RC_MAX               ; the NUL, within a path's length
        xor     al,al
        cld
        repne   scasb
        jne     f5A_nopath
        dec     di                      ; DI -> the NUL
        cmp     di,[bp+F_DX]
        je      f5A_sep
        cmp     byte ptr es:[di-1],'\'
        je      f5A_sepok
        cmp     byte ptr es:[di-1],'/'
        je      f5A_sepok
f5A_sep:
        mov     al,'\'
        stosb
f5A_sepok:
        mov     [f5a_tail],di
        call    rd_hund                 ; the time of day (RMINFO.INC)
        mov     dword ptr [f5a_seed],eax
        mov     word ptr [f5a_try],64   ; tries, and then 5
f5A_next:
        mov     es,[bp+F_DS]
        mov     di,[f5a_tail]
        mov     eax,dword ptr [f5a_seed]
        call    f5a_pack                ; hours:minutes:seconds:hundredths
        mov     cx,8
f5A_dig:
        rol     eax,4
        push    ax
        and     al,0Fh
        add     al,'A'
        stosb
        pop     ax
        loop    f5A_dig
        xor     al,al
        stosb
        mov     si,[bp+F_DX]            ; ES:SI = the whole name
        mov     cx,[bp+F_CX]
        mov     [rd_crattr],cl
        mov     byte ptr [rd_crnew],1   ; not over one that is there
        call    sub_create              ; -> BX, or CF and AX
        jnc     f5A_made
        cmp     ax,ERR_EXISTS
        je      f5A_again
        cmp     ax,ERR_ACCESS
        jne     f5A_fail
        test    byte ptr [rd_cerr],RCE_FAILED   ; refused by the user: stop
        jnz     f5A_fail
f5A_again:
        mov     eax,dword ptr [f5a_seed]        ; a hundredth on
        inc     eax
        cmp     eax,F5A_DAY
        jb      f5A_seeded
        xor     eax,eax                         ; midnight
f5A_seeded:
        mov     dword ptr [f5a_seed],eax
        dec     word ptr [f5a_try]
        jnz     f5A_next
f5A_deny:
        mov     ax,ERR_ACCESS
f5A_fail:
        jmp     i21_failmk              ; 82 is 5 (RMDOS.ASM)
f5A_nopath:
        mov     ax,ERR_NOPATH
        jmp     short f5A_fail
f5A_made:
        mov     [bp+F_AX],bx
        jmp     i21_ok

f5a_seed    dd  0                       ; 5Ah's time, in hundredths
f5a_tail    dw  0                       ; where its name goes
f5a_try     dw  0                       ; and how many more it may try

;=====================================================================
; F1h - PM-DOS's own calls.  The kernel has many; RMDOS has one, and any
; other AL is answered as a function number past the table is.
;
; AL = 2Ah: THE LONG NAME OF A FILE.  DS:DX -> its 8.3 path, ES:DI -> 261
; bytes for the name, one byte a character as the kernel's own lfn_buf
; has it.  CF with AX = 2 if the file has none.  UNDELETE.386 asks,
; because the rename that moves a file into \RECYCLED drops the name.
;
; It goes to the disk even when a redirector holds the drive: with
; 32-bit file access IFSMGR does, and it has no long names to give.  A
; name only counts if its pieces run down to 1 with the checksum of the
; entry behind them, so a stale sector can only ever mean "none".
;=====================================================================
fnF1:
        cmp     byte ptr [bp+F_AX],2Ah
        je      lf_go
        jmp     i21_ok0
lf_go:
        call    rd_esdx                 ; ES:SI = the caller's DS:DX
        call    rd_path                 ; -> EBX parent, rd_fcb, SI volume
        jc      lf_none
        mov     byte ptr [lf_expect],0
        mov     eax,ebx
        call    dir_first
        jc      lf_none
lf_sector:
        mov     eax,dword ptr [rd_dfsec]
        call    dir_win
        jc      lf_none
        xor     bx,bx
lf_entry:
        mov     al,byte ptr [rd_dirbuf + bx]
        or      al,al
        jz      lf_none                 ; the end of the directory
        cmp     al,0E5h
        je      lf_reset
        mov     ah,byte ptr [rd_dirbuf + bx + DE_ATTR]
        and     ah,3Fh
        cmp     ah,0Fh
        je      lf_frag

        ; an ordinary entry: is it the file?
        push    si
        push    es
        push    cs
        pop     es
        lea     si,[rd_dirbuf + bx]
        mov     di,OFFSET rd_fcb
        mov     cx,11
        cld
        call    rd_ncmp
        pop     es
        pop     si
        je      lf_found
lf_reset:
        mov     byte ptr [lf_expect],0
lf_next:
        add     bx,DE_LEN
        cmp     bx,SECSIZE
        jb      lf_entry
        call    dir_next
        jnc     lf_sector
lf_none:
        jmp     i21_enofile

lf_found:
        cmp     byte ptr [lf_expect],1  ; did the pieces run down to 1?
        jne     lf_none
        xor     al,al                   ; ...for this entry?
        mov     cx,11
lf_sum:
        ror     al,1
        add     al,byte ptr [rd_dirbuf + bx]
        inc     bx
        loop    lf_sum
        cmp     al,[lf_ck]
        jne     lf_none
        jmp     i21_okw0

lf_frag:
        mov     al,byte ptr [rd_dirbuf + bx]
        mov     ah,byte ptr [rd_dirbuf + bx + 0Dh]
        test    al,40h
        jz      lf_more
        and     al,3Fh                  ; the first piece met is the last
        jz      lf_reset                ; of the name
        cmp     al,20
        ja      lf_reset
        mov     [lf_expect],al
        mov     [lf_ck],ah
        movzx   di,al                   ; the NUL goes where the name ends
        imul    di,di,13
        add     di,[bp+F_DI]
        mov     es,[bp+F_ES]
        mov     byte ptr es:[di],0
        jmp     short lf_copy
lf_more:
        and     al,3Fh
        jz      lf_reset
        cmp     ah,[lf_ck]
        jne     lf_reset
        mov     ah,[lf_expect]
        or      ah,ah
        jz      lf_reset
        dec     ah                      ; exactly the next one down
        cmp     al,ah
        jne     lf_reset
        mov     [lf_expect],al
lf_copy:
        movzx   di,byte ptr [lf_expect]
        dec     di
        imul    di,di,13
        add     di,[bp+F_DI]
        mov     es,[bp+F_ES]
        push    si
        cld
        lea     si,[rd_dirbuf + bx + 1]
        mov     cx,5
        call    lf_ucs
        lea     si,[rd_dirbuf + bx + 0Eh]
        mov     cx,6
        call    lf_ucs
        lea     si,[rd_dirbuf + bx + 1Ch]
        mov     cx,2
        call    lf_ucs
        pop     si
        jmp     lf_next

;--- lf_ucs - CX characters at DS:SI -> bytes at ES:DI.  As the kernel's
;--- lw_ucs: anything past ASCII's byte range becomes '_'.
lf_ucs:
        lodsw
        or      ah,ah
        jz      lfu_put
        mov     al,'_'
lfu_put:
        stosb
        loop    lf_ucs
        ret

;=====================================================================
; 29h - parse a file name into an FCB.  DS:SI -> the text, ES:DI -> the
; FCB, AL = what to leave alone:
;
;   bit 0   scan off one leading separator ( : . ; , = + )
;   bit 1   the drive, if the text names none
;   bit 2   the name, if the text has none
;   bit 3   the extension, if the text has none
;
; -> AL = 0, or 1 if a '?' or '*' was in it, or FFh if the drive letter
;    names no drive; DS:SI past what was parsed.  COMMAND.COM fills the
;    two FCBs of every program it starts this way.
;=====================================================================
fn29:
        push    fs
        mov     fs,[bp+F_DS]
        mov     si,[bp+F_SI]
        mov     es,[bp+F_ES]
        mov     di,[bp+F_DI]
        mov     cl,byte ptr [bp+F_AX]
        mov     byte ptr [p29_res],0
        mov     byte ptr [p29_wild],0
        call    p29_blanks
        test    cl,1
        jz      p29_drive
        mov     al,fs:[si]
        call    p29_issep
        jne     p29_drive
        inc     si
        call    p29_blanks
p29_drive:
        cmp     byte ptr fs:[si+1],':'
        jne     p29_nodrive
        mov     al,fs:[si]
        call    rd_upcase
        cmp     al,'A'
        jb      p29_nodrive
        cmp     al,'Z'
        ja      p29_nodrive
        sub     al,'A'
        add     si,2
        push    si
        call    cds_inuse               ; a drive of ours or a redirector's,
        jnz     p29_gooddrv             ; as DOS's GetThisDrv sees it
p29_baddrv:
        mov     byte ptr [p29_res],0FFh
p29_gooddrv:
        pop     si
        inc     al                      ; 1 = A in an FCB
        mov     es:[di],al
        jmp     short p29_name
p29_nodrive:
        test    cl,2
        jnz     p29_name
        mov     byte ptr es:[di],0
p29_name:
        push    di
        inc     di                      ; FCB+1, the name
        mov     bx,8
        mov     dl,cl
        and     dl,4
        call    p29_field
        pop     di
        push    di
        add     di,9                    ; FCB+9, the extension
        mov     bx,3
        cmp     byte ptr fs:[si],'.'
        jne     p29_noext
        inc     si
        xor     dl,dl                   ; a dot says there IS one, if empty
        jmp     short p29_ext
p29_noext:
        mov     dl,cl
        and     dl,8
p29_ext:
        call    p29_field
        pop     di
        mov     [bp+F_SI],si
        mov     al,[p29_res]            ; FFh for a bad drive, whatever else
        or      al,al
        jnz     p29_ans
        mov     al,[p29_wild]
p29_ans:
        mov     byte ptr [bp+F_AX],al
        pop     fs
        jmp     i21_ok

;--- p29_blanks - skip spaces and tabs at FS:SI
p29_blanks:
        mov     al,fs:[si]
        cmp     al,' '
        je      p29b_next
        cmp     al,9
        jne     p29b_out
p29b_next:
        inc     si
        jmp     short p29_blanks
p29b_out:
        ret

;--- p29_issep - ZF if AL is one of the separators bit 0 scans off
p29_issep:
        push    di
        push    cx
        push    es
        push    cs
        pop     es
        mov     di,OFFSET p29_seps
        mov     cx,P29_NSEPS
        cld
        repne   scasb
        pop     es
        pop     cx
        pop     di
        ret

;--- p29_isterm - ZF if AL ends a name: a control character, a space,
;--- or one of the characters no FCB name may hold.
p29_isterm:
        cmp     al,' '
        jbe     p29t_yes
        push    di
        push    cx
        push    es
        push    cs
        pop     es
        mov     di,OFFSET p29_terms
        mov     cx,P29_NTERMS
        cld
        repne   scasb
        pop     es
        pop     cx
        pop     di
        ret
p29t_yes:
        cmp     al,al                   ; ZF
        ret

;--- p29_field - FS:SI -> text, ES:DI -> a field of BX bytes.  The name
;--- up to a terminator, upper case, '*' filling the rest with '?',
;--- anything past the field's length skipped.  DL nonzero: leave the
;--- field as it was when the text has nothing for it.  SI moves on.
p29_field:
        mov     al,fs:[si]
        call    p29_isterm
        jne     pf_some
        or      dl,dl
        jnz     pf_out                  ; nothing given, and left alone
        mov     cx,bx
        mov     al,' '
        cld
        rep     stosb
        ret
pf_some:
        mov     cx,bx
        cld
pf_loop:
        mov     al,fs:[si]
        call    p29_isterm
        je      pf_pad
        inc     si
        cmp     al,'*'
        je      pf_star
        jcxz    pf_loop                 ; past the field: swallowed
        call    rd_nlsup                ; as a file name is folded
        cmp     al,'?'
        jne     pf_store
        mov     byte ptr [p29_wild],1
pf_store:
        stosb
        dec     cx
        jmp     short pf_loop
pf_star:
        jcxz    pf_loop
        mov     byte ptr [p29_wild],1
        mov     al,'?'
        rep     stosb
        jmp     short pf_loop
pf_pad:
        mov     al,' '
        rep     stosb
pf_out:
        ret

;=====================================================================
; Data
;=====================================================================
rn_vol      dw  0
rn_parent   dd  0
rn_parent2  dd  0
rn_clus     dd  0
rn_oldlba   dd  0
rn_oldoff   dw  0
rn_drv2     db  0
rn_new      db  11 dup(' ')
rn_old      db  11 dup(' ')
rn_ent      db  DE_LEN dup(0)
rcf_oldlen  dw  0                       ; rn_cwdfix: the old name's length,
rcf_cut     dw  0                       ; where its last component starts,
rcf_newlen  dw  0                       ; and the new component as text
rcf_new     db  12 dup(0)
lf_expect   db  0                       ; F1h AL=2Ah: the piece due next,
lf_ck       db  0                       ; and their checksum
rn_dot      db  '.          '
rn_dotdot   db  '..         '
p29_res     db  0                       ; FFh: the drive letter is no drive
p29_wild    db  0                       ; 1: a wildcard was in it
p29_seps    db  ':.;,=+'
P29_NSEPS   EQU $ - p29_seps
p29_terms   db  '."/\[]:|<>+=;,'
P29_NTERMS  EQU $ - p29_terms
