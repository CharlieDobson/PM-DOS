;=====================================================================
; RMFCB.INC - the FCB calls under Windows: 0Fh-12h, 14h-17h, 21h-24h,
;             27h and 28h (13h is RMFILE2.INC's), on the handle paths
;
; A DOS BOX UNDER WINDOWS FOR WORKGROUPS ON PM-DOS HAD NO FCB FILES.
; Every one of these calls was i21_unsup until 2026-12-13: AL = 01h,
; which a program reads as "failed" for an open and as "end of file"
; for a read, on C: and on a share alike.  Windows for Workgroups on
; MS-DOS 6.22 opens, reads, writes, finds and renames through an FCB
; on both (measured: FQ, FCB.TXT).  The kernel's own FCB calls are
; FCB.INC; this is the same API for the DOS underneath Windows, built
; out of what RMDOS already has rather than a second file system.
;
; AN FCB HERE IS A FILE TABLE ENTRY THAT NO HANDLE POINTS AT.  The open
; is sub_open's, the create sub_create's, the close sub_close's and the
; finds 4Eh's and 4Fh's, each on a disk and on a redirector's drive as
; the handle calls are.  Two things are borrowed for the length of a
; call and given back before it ends:
;
;   - THE PROCESS'S HANDLE TABLE.  sub_open and sub_close work through
;     a handle, and an FCB has none.  The PSP's table pointer is turned
;     to fb_jft, one free entry, while they run (fb_jon, fb_joff), so
;     the entry they fill in is ours and a program with all twenty of
;     its handles open can still open an FCB, as on MS-DOS.
;
;   - A FRAME FOR 4Eh, 4Fh AND 56h (fb_hcall), whose answer comes back
;     in it and not in the caller's; the finds answer into fb_sbuf, not
;     the caller's DTA.
;
; FB_MAX FCBS ARE OPEN AT ONCE, MS-DOS's FCBS=4.  The fifth open closes
; the one used longest ago, and an FCB that has lost its entry that way
; - or by 10h, or by its program ending - is opened again by its name
; the next time it is used, as the kernel's are (FCB.INC, fcb_bind).
; MS-DOS with SHARE, which WfW's VSHARE is, cannot reopen one and asks
; INT 24h "FCB unavailable" instead (measured, R_FQCC); the kernel's
; way is kept, so a program that opens twenty FCBs runs here as it runs
; natively.  Which entry an FCB was given, and proof that the entry is
; still its own, are in its eight reserved bytes: a slot here, a stamp
; never handed out twice, and the program that opened it.
;
; WHAT IT COSTS A DOS BOX: NOTHING.  RMDOS is parked in a 64K segment
; of its own whatever its image weighs (PARK.INC, plr_low), so code here
; moves nothing a DOS box can see: the largest free block in a WfW DOS
; box was 493,296 bytes before and after (MEMQ, FCB.TXT).
;
; WHAT IS NOT HERE: SHARE on a disk (RMDOS has none for handles either,
; SHR.TXT Q-D); a volume label made through an extended FCB (16h with
; attribute 08h is refused with 5); and a read through an FCB open on
; CON is a raw read, as the kernel's is.
;=====================================================================

FB_MAX          EQU     4               ; FCBs open at once: MS-DOS's FCBS=4

;--- the FCB, from its drive byte (past an extended FCB's seven) ------
FBB_DRV         EQU     00h             ; db  0 = the current drive
FBB_NAME        EQU     01h             ; 11 bytes
FBB_BLK         EQU     0Ch             ; dw  the current block
FBB_RSZ         EQU     0Eh             ; dw  the record size
FBB_SIZE        EQU     10h             ; dd  the file's size
FBB_NEW         EQU     10h             ; 17h: the new name, after a drive byte
FBB_DATE        EQU     14h             ; dw
FBB_TIME        EQU     16h             ; dw
FBB_SRCH0       EQU     15h             ; 11h/12h: the search's first byte
FBB_SLOT        EQU     18h             ; db  ours: which of fb_sft
FBB_WROTE       EQU     19h             ; db  ours: 1 = written since its open
FBB_STAMP       EQU     1Ah             ; dw  ours: that slot's stamp
FBB_OWN         EQU     1Ch             ; dw  ours: the PSP that opened it
FBB_REC         EQU     20h             ; db  the record in the block
FBB_RR          EQU     21h             ; dd  the random record

;--- what a transfer is (fb_io), and what it answers ----------------
FBO_READ        EQU     01h
FBO_RAND        EQU     02h
FBO_BLOCK       EQU     04h
FBE_EOF         EQU     01h             ; FCBIO's FEOF
FBE_TRIM        EQU     02h             ; ...and FTRIM: the DTA's segment ended

;=====================================================================
; 0Fh - open.  Read and write, or reading alone for a read-only file,
;       as DOS opens an FCB (DOS4SRC dos\open.asm); hidden and system
;       files only through an extended FCB that asks; the name may hold
;       "?", and the first file it matches is opened (measured).
;=====================================================================
fn0F:
        call    fb_get
        call    fb_reopen               ; -> SI = the entry
        jc      fb_fail
        call    fb_fill
        jmp     i21_ok0

;=====================================================================
; 10h - close.  An FCB no longer open has nothing to close and is
;       answered AL = 0, as $FCB_Close answers one whose entry it cannot
;       find (DOS4SRC dos\fcbio.asm).
;       BUT WITH NEITHER SHARE NOR VSHARE (rs_on 0) one on this DOS's
;       disk that was written since its open is opened again by its name
;       and closed, and FFh with 2 if the file is gone: FCBRegen makes
;       its entry again, dirty, from the FCB (DOS4SRC dos\fcbio.asm),
;       and MS-DOS 6.22 and WfW without VSHARE answer so (measured,
;       FCB3.TXT C3).  It said 0 until 2026-12-20.
;=====================================================================
fn10:
        call    fb_get
        call    fb_bound                ; -> BX = its slot
        jnc     fb10_have
        cmp     byte ptr [rs_on],0
        jne     fb10_none
        les     si,dword ptr [fb_fptr]
        test    byte ptr es:[si+FBB_WROTE],1
        jz      fb10_none
        mov     di,OFFSET fb_name
        call    fb_mkname
        call    fb_isnet
        jnz     fb10_none
        call    fb_reopen               ; -> BX
        jc      fb_fail
fb10_have:
        call    fb_close
        jc      fb10_gone
fb10_none:
        jmp     i21_ok0
        ; THE ENTRY NO LONGER THE FILE'S: FFh, and the 2 the close noted
        ; for 59h (file_commit), as MS-DOS 6.22's $FCB_Close answers it
        ; (DOS4SRC dos\fcbio.asm; LOC5.TXT item 4).  It said 0.
fb10_gone:
        jmp     i21_okff

;=====================================================================
; 11h - find first, 12h - find next, in the current directory of the
;       FCB's drive.  The search is 4Eh's, kept where $DIR_SEARCH_FIRST
;       keeps it (DOS4SRC dos\search.asm): its first byte at 15h and the
;       other twenty at 01h, over the name.  The answer goes to the DTA
;       as an FCB: an extended one's seven bytes, with the attribute the
;       search was given, then the drive and the directory entry whole.
;       Attribute 08h alone finds the volume label, in the root.
;=====================================================================
fn11:
        call    fb_get
        cmp     byte ptr [fb_attr],ATTR_VOLUME
        jne     fb11_rel
        mov     byte ptr [fb_root],1    ; the label is the root's
fb11_rel:
        mov     di,OFFSET fb_name
        call    fb_mkname
        mov     al,[fb_attr]
        call    fb_first
        jmp     short fb11_got

fn12:
        call    fb_get
        mov     al,es:[si+FBB_SRCH0]    ; the search, back as 4Fh takes it
        mov     [fb_sbuf],al
        inc     si
        push    ds
        push    es
        pop     ds
        push    cs
        pop     es
        mov     di,OFFSET fb_sbuf + 1
        mov     cx,20
        cld
        rep     movsb
        pop     ds
        call    fb_next
fb11_got:
        jc      fb_fail
        cmp     byte ptr [fb_attr],ATTR_VOLUME
        jne     fb11_have
        test    byte ptr [fb_dent + DE_ATTR],ATTR_VOLUME
        jnz     fb11_have
        call    fb_next                 ; the label alone: on past the rest
        jmp     short fb11_got
fb11_have:
        les     di,dword ptr [fb_fptr]  ; the search, into the FCB
        mov     al,[fb_sbuf]
        mov     es:[di+FBB_SRCH0],al
        inc     di
        mov     si,OFFSET fb_sbuf + 1
        mov     cx,20
        cld
        rep     movsb
        mov     es,[rd_dtaseg]          ; and the answer, into the DTA
        mov     di,[rd_dtaoff]
        cmp     byte ptr [fb_isx],0
        je      fb11_plain
        mov     al,0FFh
        stosb
        xor     ax,ax
        stosw
        stosw
        stosb
        mov     al,[fb_attr]
        stosb
fb11_plain:
        mov     al,[fb_drv]
        stosb
        mov     si,OFFSET fb_dent
        mov     cx,DE_LEN / 2
        rep     movsw
        jmp     i21_ok0

;=====================================================================
; 16h - create, or empty a file that is there.  One that is there is
;       5 if it is a directory, read-only, or hidden or system without
;       an extended FCB asking (measured); otherwise sub_create, which
;       keeps its attribute.  A new file has the extended FCB's
;       attribute and archive.
;=====================================================================
fn16:
        call    fb_get
        mov     ax,ERR_ACCESS
        test    byte ptr [fb_attr],ATTR_VOLUME
        jnz     fb_fail
        mov     di,OFFSET fb_name
        call    fb_mkname
        mov     al,ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_DIR
        call    fb_first
        jc      fb16_new
        ; THE FILE IS THERE, AND THE CALL AT ITS DISK: 59h's locus 2 for
        ; the refusals below, as a disk's find leaves it (rd_path) and as
        ; MS-DOS 6.22 says when IFSMGR refuses the create (LOC5.TXT)
        mov     byte ptr [rd_callloc],2
        mov     ax,ERR_ACCESS
        mov     cl,[fb_dent + DE_ATTR]
        test    cl,ATTR_DIR OR ATTR_VOLUME OR ATTR_READONLY
        jnz     fb_fail
        mov     ch,[fb_attr]
        not     ch
        and     cl,ch
        test    cl,ATTR_HIDDEN OR ATTR_SYSTEM
        jnz     fb_fail
fb16_new:
        mov     al,[fb_attr]
        mov     [rd_crattr],al
        mov     byte ptr [rd_crnew],0
        mov     byte ptr [fb_new],1
        mov     dx,OFFSET fb_name
        call    fb_open
        mov     byte ptr [fb_new],0     ; (MOV keeps the carry)
        jc      fb_fail
        call    fb_fill
        jmp     i21_ok0

;=====================================================================
; 17h - rename every file the FCB matches to the name at 11h, where a
;       "?" keeps the old name's character.  Each is 56h's, in place;
;       on a disk the first refusal ends it (5 for a name that is
;       taken); on a share the rest are renamed and the answer is the
;       last refusal's (80 for a name that is taken).
;=====================================================================
fn17:
        call    fb_get
        mov     di,OFFSET fb_name
        call    fb_mkname
        mov     byte ptr [fb_did],0
        mov     al,[fb_attr]
        and     al,ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_DIR
        call    fb_first
        jc      fb17_end
        test    byte ptr [fb_sbuf],80h
        jz      fb17_lp                 ; (NC)
        call    fb_netdrop              ; a share's: the program's FCB files
        clc                             ; there closed first, as for 13h
fb17_lp:
        jc      fb17_end
        push    cs
        pop     es
        mov     si,OFFSET fb_dent       ; the old name: the entry's
        call    fb_tmpname
        mov     di,OFFSET fb_name2
        call    fb_mkname
        push    ds
        lds     si,dword ptr cs:[fb_fptr]
        add     si,FBB_NEW + 1
        mov     di,OFFSET fb_tmp + 1
        mov     cx,11
fb17_ch:
        lodsb
        cmp     al,'?'
        jne     fb17_put
        mov     al,es:[di]              ; the old name's, still there
fb17_put:
        stosb
        loop    fb17_ch
        pop     ds
        mov     si,OFFSET fb_tmp
        mov     di,OFFSET fb_name3
        call    fb_mkname
        mov     dx,OFFSET fb_name2
        mov     ax,5600h
        mov     si,OFFSET fn56
        call    fb_hcall
        ; EVERY FILE BUT THE FIRST IS AT LOCUS 1 WITHOUT SHARING, done or
        ; refused: DOS_RENAME asks SHARE about each (REN_DEL_Check) and
        ; walks the path of the new name after the first only (DOS4SRC
        ; dos\rename.asm).  59h said 2 here; MS-DOS 6.22 in a box without
        ; VSHARE says 1 (measured, FCB35.TXT).  Not on a share.
        pushf
        test    byte ptr [fb_sbuf],80h
        jnz     fb17_loc
        test    byte ptr [fb_did],1
        jz      fb17_loc
        call    rd_nsfcb                ; (RMDEV3.INC)
fb17_loc:
        popf
        jc      fb17_bad
        or      byte ptr [fb_did],1
fb17_more:
        call    fb_next
        jmp     short fb17_lp
fb17_end:
        test    byte ptr [fb_did],2     ; a share's refusal: the answer
        jnz     fb17_last
        cmp     byte ptr [fb_did],0
        je      fb_fail
        jmp     i21_ok0
fb17_last:
        mov     ax,[fb_why]
        jmp     short fb_fail
fb17_bad:
        test    byte ptr [fb_sbuf],80h
        jnz     fb17_nbad
        cmp     ax,ERR_EXISTS           ; on a disk "taken" is DOS's 5
        jne     fb_fail
        mov     ax,ERR_ACCESS
        jmp     short fb_fail
fb17_nbad:
        ; ON A SHARE "TAKEN" IS 80, as WfW on 6.22 and the kernel's f17_net
        ; answer it (measured); the server's 5 is asked about.  AND THE
        ; RENAME GOES ON to the next file, as WfW's and f17_net's do
        ; (measured, FCB3.TXT A6); it stopped at the first refusal until
        ; 2026-12-20.
        cmp     ax,ERR_ACCESS
        jne     fb17_keep
        push    ax
        mov     ax,4300h
        mov     dx,OFFSET fb_name3
        push    cs
        pop     es
        mov     si,OFFSET fn43
        call    fb_hcall                ; is the new name there?
        pop     ax
        jc      fb17_keep
        mov     ax,ERR_EXISTS
fb17_keep:
        mov     [fb_why],ax
        or      byte ptr [fb_did],2
        jmp     short fb17_more

;--- fb_fail - AX = why: AL = FFh, and 59h says AX - 2 for a name that
;--- matched nothing (a find's 18).  A share's sharing refusal answered
;--- Fail is 83 at 0Dh/4/1 for an FCB, as WfW's redirector says it
;--- (wfw\fq2); the server left the handle call's 0Ah/2/3 (n2o_why).
;--- 13h's and 17h's on a share stay 0Ah/2/3 (fbf_dr).
fb_fail:
        cmp     ax,ERR_NOMORE
        jne     fbf_code
        cmp     byte ptr [bp+F_AX+1],11h
        je      fbf_code
        cmp     byte ptr [bp+F_AX+1],12h
        je      fbf_code
        mov     ax,ERR_NOFILE
fbf_code:
        mov     [rd_lasterr],ax
        cmp     ax,ERR_FAIL24
        jne     fbf_out
        cmp     byte ptr [bp+F_AX+1],13h
        je      fbf_dr
        cmp     byte ptr [bp+F_AX+1],17h
        jne     fbf_f59
fbf_dr:
        ; BUT 13h AND 17h ON A SHARE KEEP THE SHARING QUESTION'S 0Ah/2/3
        ; (n2_held, RMNET3.INC), as WfW's redirector says it after a
        ; delete or a rename of a file open elsewhere (FCB2.TXT, Q3)
        test    byte ptr [fb_sbuf],80h
        jnz     fbf_out
fbf_f59:
        mov     word ptr [rd_f59],010Dh
        mov     byte ptr [rd_f59+2],04h
fbf_out:
        jmp     i21_okff

;=====================================================================
; 23h - the file's size in records, rounded up, into the random record
;       (the record size 0 counting as 128 and left 0): $Get_FCB_File_
;       Length (DOS4SRC dos\fcbio.asm).  The name may hold "?".
;=====================================================================
fn23:
        call    fb_get
        mov     di,OFFSET fb_name
        call    fb_mkname
        mov     al,[fb_attr]
        and     al,ATTR_HIDDEN OR ATTR_SYSTEM
        call    fb_first
        jc      fb_fail
        call    fb_netwild              ; a share's: 2 for a "?" (measured)
        jc      fb_fail
        les     si,dword ptr [fb_fptr]
        mov     eax,dword ptr [fb_dent + DE_SIZE]
        movzx   ebx,word ptr es:[si+FBB_RSZ]
        or      bx,bx
        jnz     fb23_div
        mov     bx,128
fb23_div:
        xor     edx,edx
        div     ebx
        or      edx,edx
        jz      fb23_put
        inc     eax
fb23_put:
        mov     es:[si+FBB_RR],ax
        shr     eax,16
        mov     es:[si+FBB_RR+2],al
        or      ah,ah                   ; a fourth byte only if it is not 0
        jz      fb23_ok
        mov     es:[si+FBB_RR+3],ah
fb23_ok:
        jmp     i21_ok0

;=====================================================================
; 24h - the random record from the block and the record in it.
;=====================================================================
fn24:
        call    fb_get
        call    fb_getext
        call    fb_putrr
        jmp     i21_ok0

;=====================================================================
; 13h on a redirector's drive (fn13, RMFILE2.INC, jumps here): each file
; the FCB matches - hidden and system only if it asks - deleted by its
; name through 41h, as the kernel's f13_net deletes them.  The server's
; delete takes no "?" and no search attribute: until 2026-12-13 a
; pattern was "access denied" and a plain FCB deleted a hidden file.
; Done if every file that matched went; the server's reason if it
; refused one, even when others went, as WfW's redirector answers
; (measured, FCB3.TXT A7; it said done if one went until 2026-12-20);
; 2 if none matched.  The program's FCB files on shares are closed
; first, as WfW's redirector closes them (measured: "0Fh > 13h").
;=====================================================================
fb13_net:
        call    fb_netdrop
        mov     byte ptr [fb_hit],0     ; 1: one matched, 2: one stayed
        les     si,dword ptr [fb_fptr]
        mov     di,OFFSET fb_name
        call    fb_mkname
        mov     al,[fb_attr]
        and     al,ATTR_HIDDEN OR ATTR_SYSTEM
        call    fb_first
fb13_lp:
        jc      fb13_end
        test    byte ptr [fb_dent + DE_ATTR],ATTR_DIR OR ATTR_VOLUME
        jnz     fb13_next
        or      byte ptr [fb_hit],1
        push    cs
        pop     es
        mov     si,OFFSET fb_dent
        call    fb_tmpname
        mov     di,OFFSET fb_name2
        call    fb_mkname
        mov     dx,OFFSET fb_name2
        mov     ax,4100h
        mov     si,OFFSET fn41
        call    fb_hcall
        jnc     fb13_next
        mov     [fb_why],ax
        or      byte ptr [fb_hit],2
fb13_next:
        call    fb_next
        jmp     short fb13_lp
fb13_end:
        cmp     byte ptr [fb_hit],1
        je      fb13_ok                 ; every one went
        jb      fb13_fail               ; none matched: AX = the find's: 18,
        mov     ax,[fb_why]             ; made 2
fb13_fail:
        jmp     fb_fail
fb13_ok:
        jmp     i21_ok0

;=====================================================================
; 14h, 15h, 21h, 22h, 27h, 28h - read and write records.  FCBIO, step
; for step (DOS4SRC dos\fcbio2.asm): the count trimmed to what is left
; of the DTA's segment (AL = 2 if it was), the position the records
; times their size as far as 32 bits go, a short read padded with
; zeroes to a whole record (AL = 3), nothing read or written at all
; AL = 1.  A write of no records (28h, CX = 0) sets the file's length
; to the position.  An FCB open for reading, or on a read-only file,
; writes nothing: AL = 1 (measured, R_FQCB).
;=====================================================================
fn14:
        mov     al,FBO_READ
        jmp     short fb_io
fn15:
        mov     al,0
        jmp     short fb_io
fn21:
        mov     al,FBO_READ OR FBO_RAND
        jmp     short fb_io
fn22:
        mov     al,FBO_RAND
        jmp     short fb_io
fn27:
        mov     al,FBO_READ OR FBO_RAND OR FBO_BLOCK
        jmp     short fb_io
fn28:
        mov     al,FBO_RAND OR FBO_BLOCK
fb_io:
        mov     [fb_op],al
        mov     byte ptr [fb_err],0
        call    fb_get                  ; ES:SI = the FCB
        mov     ax,1
        test    byte ptr [fb_op],FBO_BLOCK
        jz      fbio_one
        mov     ax,[bp+F_CX]
fbio_one:
        mov     [fb_crec],ax
        movzx   ebx,word ptr es:[si+FBB_RSZ]
        or      bx,bx
        jnz     fbio_rsz
        mov     bx,128
        mov     es:[si+FBB_RSZ],bx      ; written back, as GetRecSize does
fbio_rsz:
        mov     [fb_rsz],bx
        call    fb_getext               ; EAX = the record
        test    byte ptr [fb_op],FBO_RAND
        jz      fbio_pos
        mov     eax,es:[si+FBB_RR]
        cmp     bx,64
        jb      fbio_pos
        and     eax,00FFFFFFh           ; three bytes of it, at 64 or more
fbio_pos:
        mov     [fb_rpos],eax
        call    fb_setext
        mul     ebx
        mov     [fb_bpos],eax           ; the byte, as far as 32 bits go
        movzx   eax,word ptr [fb_crec]
        mul     ebx                     ; EAX = the bytes
        movzx   edx,word ptr [rd_dtaoff]
        add     edx,eax
        cmp     edx,0FFFFh
        jbe     fbio_fits
        or      byte ptr [fb_err],FBE_TRIM
        mov     ax,[rd_dtaoff]          ; the whole records that fit
        neg     ax
        jnz     fbio_room
        dec     ax                      ; from offset 0: FFFFh, as FCBIO
fbio_room:
        xor     dx,dx
        div     bx
        mov     [fb_crec],ax
        mul     bx
        movzx   eax,ax
fbio_fits:
        mov     [fb_cbyte],eax
        xor     eax,eax
        mov     [fb_cres],eax
        mov     [fb_isdev],al
        cmp     [fb_cbyte],eax
        jne     fbio_do
        test    byte ptr [fb_err],FBE_TRIM
        jnz     fbio_after              ; no whole record fits: none moves
fbio_do:
        call    fb_bind                 ; -> SI = the entry
        jc      fbio_dead
        test    byte ptr [si+SFT_DEVINFO],80h
        jz      fbio_file
        mov     byte ptr [fb_isdev],1
fbio_file:
        mov     eax,[fb_bpos]
        mov     dword ptr [si+SFT_POS],eax
        mov     ecx,[fb_cbyte]
        mov     es,[rd_dtaseg]
        mov     di,[rd_dtaoff]
        test    byte ptr [fb_op],FBO_READ
        jz      fbio_wr
        call    fb_read
        jmp     short fbio_moved
fbio_wr:
        call    fb_write
fbio_moved:
        jc      fbio_dead
        mov     [fb_cres],ecx
        mov     eax,dword ptr [si+SFT_SIZE]
        les     di,dword ptr [fb_fptr]
        mov     es:[di+FBB_SIZE],eax
fbio_after:
        mov     eax,[fb_cres]
        xor     edx,edx
        movzx   ebx,word ptr [fb_rsz]
        div     ebx                     ; EAX records, EDX a part of one
        mov     [fb_crr],ax
        add     [fb_rpos],eax
        cmp     ax,[fb_crec]
        je      fbio_part
        test    byte ptr [fb_op],FBO_READ
        jnz     fbio_eof
        cmp     byte ptr [fb_isdev],0
        jne     fbio_part               ; a device's short write is no end
fbio_eof:
        mov     byte ptr [fb_err],FBE_EOF       ; MOV, as FCBIO's SetEOF
fbio_part:
        or      edx,edx
        jz      fbio_ext
        inc     dword ptr [fb_rpos]
        test    byte ptr [fb_op],FBO_READ
        jz      fbio_ext
        inc     word ptr [fb_crr]
        mov     byte ptr [fb_err],FBE_TRIM OR FBE_EOF
        mov     cx,bx
        sub     cx,dx                   ; the rest of the record: zeroes
        mov     es,[rd_dtaseg]
        mov     di,[rd_dtaoff]
        add     di,word ptr [fb_cres]
        xor     al,al
        cld
        rep     stosb
fbio_ext:
        les     si,dword ptr [fb_fptr]
        mov     eax,[fb_rpos]
        test    byte ptr [fb_op],FBO_RAND
        jz      fbio_set
        test    byte ptr [fb_op],FBO_BLOCK
        jz      fbio_rr
fbio_set:
        call    fb_setext
fbio_rr:
        test    byte ptr [fb_op],FBO_BLOCK
        jz      fbio_date
        call    fb_putrr
fbio_date:
        test    byte ptr [fb_op],FBO_READ
        jnz     fbio_cx
        mov     byte ptr es:[si+FBB_WROTE],1    ; for fn10
        call    rd_stamp                ; AX = the time, DX = the date
        mov     es:[si+FBB_DATE],dx
        mov     es:[si+FBB_TIME],ax
fbio_cx:
        test    byte ptr [fb_op],FBO_BLOCK
        jz      fbio_al
        mov     ax,[fb_crr]
        mov     [bp+F_CX],ax
fbio_al:
        mov     al,[fb_err]
        jmp     i21_okal
fbio_dead:
        ; FCBIO's FCBDeath: 59h says why, no record moved, the end of the
        ; file, and the position as it was
        mov     [rd_lasterr],ax
        mov     word ptr [fb_crr],0
        mov     byte ptr [fb_err],FBE_EOF
        jmp     short fbio_cx

;--- fb_read / fb_write - SI = the entry, ES:DI = the DTA, ECX = the
;--- bytes: 3Fh's and 40h's three ways, a redirector's file, a device
;--- and a file of this DOS's.  -> ECX = what moved; CF and AX.
fb_read:
        call    sft_isnet
        jne     fbrd_ours
        mov     ax,1108h
        jmp     net_xfer
fbrd_ours:
        test    byte ptr [si+SFT_DEVINFO],80h
        jz      fbrd_file
        jmp     dev_read
fbrd_file:
        mov     byte ptr [rd_iowr],0
        jmp     file_io

;---
;--- A REDIRECTOR'S FILE THAT ITS ENTRY CALLS READ-ONLY IS REFUSED TOO, as
;--- DOS_WRITE refuses an FCB's before it asks whether the file is a
;--- network one (DOS4SRC dos\disk.asm, Check_FCB_RO): IFSMGR's, with
;--- Windows for Workgroups' 32-bit file access, after 16h made it so -
;--- AL = 01 and nothing written, as on MS-DOS 6.22 (measured, FCB35.TXT).
;--- Written until 2026-12-21.  Not the bridge's (n2_sftmine): on a share
;--- the server decides, and Microsoft's redirector writes such a file.
fb_write:
        mov     ax,ERR_ACCESS
        test    byte ptr [si+SFT_MODE],3
        jz      fbwr_deny               ; opened for reading
        call    sft_isnet
        jne     fbwr_ours
        push    es
        push    di
        push    ds
        pop     es
        mov     di,si
        call    n2_sftmine              ; ZF: the bridge's
        pop     di
        pop     es
        je      fbwr_net
        test    byte ptr [si+SFT_ATTR],ATTR_READONLY
        jnz     fbwr_deny
fbwr_net:
        mov     ax,1109h                ; (no bytes: the server cuts there;
        jmp     net_xfer                ; and a file 16h made read-only is
fbwr_ours:                              ; written there, as WfW writes it)
        test    byte ptr [si+SFT_ATTR],ATTR_READONLY
        jnz     fbwr_deny               ; made read-only by 16h itself
        test    byte ptr [si+SFT_DEVINFO],80h
        jz      fbwr_file
        jmp     dev_write
fbwr_file:
        or      ecx,ecx
        jz      fbwr_cut
        mov     byte ptr [rd_iowr],1
        jmp     file_io                 ; (dated there: rs_io)
fbwr_cut:
        call    sft_touch               ; a cut is a write too
        call    file_trunc              ; no records: the length is here
        clc
        ret
fbwr_deny:
        stc
        ret

;--- fb_isio - AL = a function.  ZF if it moves records, NZ if not:
;--- i21_cfail answers those AL = 1 after a Fail, as FCBIO's FCBDeath
;--- does (measured, R_FQCA "14h after close"), and the rest AL = FFh.
fb_isio:
        cmp     al,14h
        je      fbis_out
        cmp     al,15h
        je      fbis_out
        cmp     al,21h
        je      fbis_out
        cmp     al,22h
        je      fbis_out
        cmp     al,27h
        je      fbis_out
        cmp     al,28h
fbis_out:
        ret

;=====================================================================
; The FCB
;=====================================================================

;--- fb_get - the caller's DS:DX as an FCB: ES:SI and [fb_fptr] = past
;--- an extended FCB's seven bytes, [fb_isx] and [fb_attr] its mark and
;--- attribute (0 for a plain FCB), [fb_drv] the drive, 1-based, and
;--- [fb_root] clear.  AX lost.
fb_get:
        call    rd_esdx
        xor     ax,ax
        cmp     byte ptr es:[si],0FFh
        jne     fbg_std
        mov     ah,es:[si+6]
        inc     ax
        add     si,7
fbg_std:
        mov     [fb_isx],al
        mov     [fb_attr],ah
        mov     [fb_fptr],si
        mov     [fb_fptr+2],es
        mov     byte ptr [fb_root],0
        mov     al,es:[si+FBB_DRV]
        or      al,al
        jnz     fbg_drv
        mov     al,[rd_drive]
        inc     al
fbg_drv:
        mov     [fb_drv],al
        ret

;--- fb_mkname - ES:SI -> a drive byte and an eleven-byte name, DI -> ours:
;--- "D:NAME.EXT", the blanks dropped, as TransFCB makes it - the drive's
;--- current directory understood, or its root if [fb_root].  DI past the
;--- NUL comes back where it was; every register but DI kept.
fb_mkname:
        push    ax
        push    bx
        push    cx
        push    di
        mov     al,es:[si]
        or      al,al
        jnz     fbm_drv
        mov     al,[rd_drive]
        inc     al
fbm_drv:
        add     al,'A' - 1
        mov     [di],al
        mov     byte ptr [di+1],':'
        add     di,2
        cmp     byte ptr [fb_root],0
        je      fbm_rel
        mov     byte ptr [di],'\'
        inc     di
fbm_rel:
        lea     bx,[si+1]
        mov     cx,8
        call    fb_part
        cmp     byte ptr es:[si+9],' '
        je      fbm_noext
        mov     byte ptr [di],'.'
        inc     di
        lea     bx,[si+9]
        mov     cx,3
        call    fb_part
fbm_noext:
        mov     byte ptr [di],0
        pop     di
        pop     cx
        pop     bx
        pop     ax
        ret

;--- fb_part - CX bytes at ES:BX, less their trailing blanks, to DS:DI
fb_part:
        push    si
fbp_trim:
        mov     si,cx
        cmp     byte ptr es:[bx + si - 1],' '
        jne     fbp_copy
        loop    fbp_trim
        pop     si
        ret
fbp_copy:
        mov     al,es:[bx]
        mov     [di],al
        inc     bx
        inc     di
        loop    fbp_copy
        pop     si
        ret

;--- fb_tmpname - ES:SI -> an entry's eleven-byte name: fb_tmp = the
;--- FCB's drive and that name; ES:SI -> fb_tmp.  CX lost.
fb_tmpname:
        mov     al,[fb_drv]
        mov     [fb_tmp],al
        mov     di,OFFSET fb_tmp + 1
        mov     cx,11
        push    ds
        push    es
        pop     ds
        push    cs
        pop     es
        cld
        rep     movsb
        pop     ds
        mov     si,OFFSET fb_tmp
        ret

;--- fb_getext - ES:SI = the FCB -> EAX = the block's record number:
;--- the block times 128 and the record in it, its top bit not counted
;--- (GetExtent).  fb_setext - EAX = a record: the block and the record
;--- in it set from it (SetExtent).  Both keep every other register.
fb_getext:
        push    dx
        movzx   eax,word ptr es:[si+FBB_BLK]
        shl     eax,7
        mov     dl,es:[si+FBB_REC]
        and     dl,7Fh
        or      al,dl
        pop     dx
        ret
fb_setext:
        push    eax
        and     al,7Fh
        mov     es:[si+FBB_REC],al
        pop     eax
        push    eax
        shr     eax,7
        mov     es:[si+FBB_BLK],ax
        pop     eax
        ret

;--- fb_putrr - EAX = a record, ES:SI = the FCB: the random record, its
;--- fourth byte only for records under 64 bytes, as $Get_FCB_Position
;--- writes it (DOS4SRC dos\fcbio.asm).  EAX lost.
fb_putrr:
        mov     es:[si+FBB_RR],ax
        shr     eax,16
        mov     es:[si+FBB_RR+2],al
        cmp     word ptr es:[si+FBB_RSZ],64
        jae     fbpr_out
        mov     es:[si+FBB_RR+3],ah
fbpr_out:
        ret

;--- fb_fill - SI = the entry just opened: the FCB's open fields, as
;--- $FCB_Open fills them - the drive (not for a device), block 0,
;--- records of 128 bytes, the time, the date and the size.
fb_fill:
        les     di,dword ptr [fb_fptr]
        mov     byte ptr es:[di+FBB_WROTE],0    ; not written yet (fn10)
        test    byte ptr [si+SFT_DEVINFO],80h
        jnz     fbfl_dev
        mov     al,[fb_drv]
        mov     es:[di+FBB_DRV],al
fbfl_dev:
        mov     word ptr es:[di+FBB_BLK],0
        mov     word ptr es:[di+FBB_RSZ],128
        mov     ax,[si+SFT_TIME]
        mov     es:[di+FBB_TIME],ax
        mov     ax,[si+SFT_DATE]
        mov     es:[di+FBB_DATE],ax
        mov     eax,dword ptr [si+SFT_SIZE]
        mov     es:[di+FBB_SIZE],eax
        ret

;=====================================================================
; The slots: which file table entry each open FCB has
;=====================================================================

;--- fb_bound - is the FCB (fb_fptr) still open on the entry it was
;--- given?  NC: BX = its slot (times 2), SI = the entry, and it is the
;--- most recently used now.  CF if not.  AX lost.
fb_bound:
        push    es
        push    di
        les     di,dword ptr [fb_fptr]
        movzx   bx,byte ptr es:[di+FBB_SLOT]
        cmp     bx,FB_MAX
        jae     fbb_no
        shl     bx,1
        mov     ax,es:[di+FBB_STAMP]
        or      ax,ax                   ; a cleared FCB is never bound
        jz      fbb_no
        cmp     ax,[fb_stamp + bx]
        jne     fbb_no
        mov     ax,es:[di+FBB_OWN]
        cmp     ax,[fb_own + bx]
        jne     fbb_no
        call    fb_sftof
        cmp     word ptr [si+SFT_REF],0
        je      fbb_no
        call    fb_touch
        pop     di
        pop     es
        clc
        ret
fbb_no:
        pop     di
        pop     es
        stc
        ret

;--- fb_bind - the FCB's file, open: where it was, or opened again by its
;--- name.  -> SI = the entry, BX its slot; CF and AX if it cannot be.
fb_bind:
        call    fb_bound
        jc      fb_reopen
        ret

;--- fb_reopen - the FCB's file opened and the FCB bound to it: a device
;--- by its name, a file as the first entry its name matches - hidden
;--- and system only if fb_attr asks - for reading alone if read-only,
;--- and on a redirector's drive with an FCB's sharing, 7, as DOS sends
;--- it.  -> SI = the entry, BX its slot; CF and AX (2, not 18, for
;--- nothing there).
;--- A DIRECTORY on this DOS's disk is found when fb_attr asks for one
;--- (10h), and is 5, as DOS_Open refuses it (DOS4SRC dos\open.asm); on
;--- a redirector's drive it is always found and its open is the
;--- redirector's to answer, as DOS sends a share's FCB open by name -
;--- 5 under 32-bit file access, the server's answer on a share
;--- (measured, FCB3.TXT A4, L3).  Both were 2, and a "?" name opened
;--- the next file after a directory, until 2026-12-20.
fb_reopen:
        les     si,dword ptr [fb_fptr]
        mov     di,OFFSET fb_name
        call    fb_mkname
        push    cs
        pop     es
        mov     si,OFFSET fb_name
        call    dev_name                ; CF: not a device's name
        jc      fbro_file
        mov     word ptr [fb_mode],2
        mov     dx,OFFSET fb_name
        jmp     short fb_open
fbro_file:
        call    fb_isnet                ; a share's server opens hidden and
        mov     al,[fb_attr]            ; system files by name, as WfW on
        jz      fbro_local              ; 6.22 and the kernel (fcb_hidden)
        mov     al,ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_DIR ; open them there
fbro_local:                             ; (measured)
        and     al,ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_DIR
        call    fb_first
        jc      fbro_none
        call    fb_netwild              ; and take no "?" there
        jc      fbro_fail
        test    byte ptr [fb_dent + DE_ATTR],ATTR_DIR
        jz      fbro_name
        test    byte ptr [fb_sbuf],80h  ; a redirector's directory: its open
        jnz     fbro_name               ; answers
        mov     ax,ERR_ACCESS
        stc
        ret
fbro_name:
        push    cs
        pop     es
        mov     si,OFFSET fb_dent       ; the name found, not the pattern
        call    fb_tmpname
        mov     di,OFFSET fb_name2
        call    fb_mkname
        mov     ax,2
        test    byte ptr [fb_dent + DE_ATTR],ATTR_READONLY
        jz      fbro_rw
        xor     ax,ax
fbro_rw:
        test    byte ptr [fb_sbuf],80h  ; a redirector's search: its file
        jz      fbro_mode
        or      al,70h
fbro_mode:
        mov     [fb_mode],ax
        mov     dx,OFFSET fb_name2
        jmp     short fb_open
fbro_none:
        cmp     ax,ERR_NOMORE
        jne     fbro_fail
        mov     ax,ERR_NOFILE
fbro_fail:
        stc
        ret

;--- fb_open - DX -> a name of ours: opened with [fb_mode], or created
;--- if [fb_new] (rd_crattr, rd_crnew), into a slot of its own - the
;--- FCB used longest ago closed for it if all are taken, and FCBs
;--- closed while the file table has no free entry - and the FCB bound
;--- to it.  -> SI = the entry, BX its slot; CF and AX.
fb_open:
        call    fb_slot                 ; -> BX
fbop_room:
        mov     si,[rd_sftp]            ; a free entry in the file table?
        mov     cx,[rd_nsft]
fbop_scan:
        cmp     word ptr [si+SFT_REF],0
        je      fbop_try
        add     si,SFT_LEN
        loop    fbop_scan
        push    bx                      ; no: one of ours gives its up
        call    fb_lruslot
        jc      fbop_none               ; (none of ours has one: 4 it is)
        call    fb_close
        pop     bx
        jmp     short fbop_room
fbop_none:
        pop     bx
fbop_try:
        mov     byte ptr [fb_jft],0FFh
        call    fb_jon
        push    bx
        push    dx
        push    cs
        pop     es
        mov     si,dx
        mov     ax,[fb_mode]
        cmp     byte ptr [fb_new],0
        je      fbop_old
        call    sub_create
        jmp     short fbop_done
fbop_old:
        call    sub_open
fbop_done:
        pop     dx
        pop     bx
        call    fb_joff
        jnc     fbop_bind
        ret
fbop_bind:
        mov     al,[fb_jft]
        mov     byte ptr [fb_sft + bx],al
        inc     word ptr [fb_lastst]
        jnz     fbop_st
        inc     word ptr [fb_lastst]    ; a stamp is never 0
fbop_st:
        mov     ax,[fb_lastst]
        mov     [fb_stamp + bx],ax
        mov     ax,[rd_psp]
        mov     [fb_own + bx],ax
        call    fb_touch
        call    fb_sftof
        or      byte ptr [si+SFT_MODE+1],80h    ; an FCB's: DOS's sf_isfcb
        les     di,dword ptr [fb_fptr]
        mov     ax,bx
        shr     ax,1
        mov     es:[di+FBB_SLOT],al
        mov     ax,[fb_stamp + bx]
        mov     es:[di+FBB_STAMP],ax
        mov     ax,[fb_own + bx]
        mov     es:[di+FBB_OWN],ax
        clc
        ret

;--- fb_slot - BX = a free slot (times 2): the FCB used longest ago is
;--- closed for it if every one is taken.  AX lost.
fb_slot:
        xor     bx,bx
fbs_lp:
        cmp     word ptr [fb_stamp + bx],0
        je      fbs_out
        add     bx,2
        cmp     bx,FB_MAX * 2
        jb      fbs_lp
        call    fb_lruslot
        call    fb_close
fbs_out:
        ret

;--- fb_lruslot - BX = the slot in use that was used longest ago (times
;--- 2); CF if none is in use.  Ages are counted back from fb_tick, so a
;--- tick that has gone round past 0 does not reorder them.
fb_lruslot:
        push    ax
        push    cx
        push    dx
        mov     cx,-1
        xor     dx,dx
        xor     bx,bx
fbl_lp:
        cmp     word ptr [fb_stamp + bx],0
        je      fbl_next
        mov     ax,[fb_tick]
        sub     ax,[fb_lru + bx]
        cmp     cx,-1
        je      fbl_take
        cmp     ax,dx
        jbe     fbl_next
fbl_take:
        mov     dx,ax
        mov     cx,bx
fbl_next:
        add     bx,2
        cmp     bx,FB_MAX * 2
        jb      fbl_lp
        mov     bx,cx
        cmp     cx,-1
        jne     fbl_out                 ; (NC: CX is not FFFFh)
        stc
fbl_out:
        pop     dx
        pop     cx
        pop     ax
        ret

;--- fb_close - BX = a slot (times 2): its entry closed as a handle's
;--- is, the directory entry written, and the slot free.  CF if the
;--- entry was not the file's any more (sft_release).  The sixteen-bit
;--- registers are kept (fb_open holds its name in DX across one).
fb_close:
        cmp     word ptr [fb_stamp + bx],0
        je      fbc_out
        pusha
        push    es
        mov     al,byte ptr [fb_sft + bx]
        mov     [fb_jft],al
        call    fb_jon
        xor     bx,bx
        call    sub_close
        call    fb_joff
        pop     es
        popa
        mov     word ptr [fb_stamp + bx],0
        mov     byte ptr [fb_sft + bx],0FFh
fbc_out:
        ret

;--- fb_endproc - the process in rd_psp is ending (term_common): its own
;--- handle table back if a call it never finished had lent it, before
;--- proc_close goes through the table, and the FCBs it opened closed, as
;--- DOS_Abort frees the FCB entries a process owned (DOS4SRC
;--- dos\abort.asm) - and written, as a close writes them.  Every
;--- register kept.
fb_endproc:
        call    fb_abandon
        pusha
        push    es
        xor     bx,bx
fbe_lp:
        cmp     word ptr [fb_stamp + bx],0
        je      fbe_next
        mov     ax,[fb_own + bx]
        cmp     ax,[rd_psp]
        jne     fbe_next
        call    fb_close
fbe_next:
        add     bx,2
        cmp     bx,FB_MAX * 2
        jb      fbe_lp
        pop     es
        popa
        ret

;--- fb_netdrop - before a 13h or a 17h on a share: the FCB files this
;--- program has open on redirectors' drives closed, as WfW's redirector
;--- closes an FCB's file before its delete (measured, "0Fh > 13h").  An
;--- FCB used again opens its file again (fb_bind).  AX lost.
fb_netdrop:
        push    bx
        push    si
        xor     bx,bx
fbnd_lp:
        cmp     word ptr [fb_stamp + bx],0
        je      fbnd_next
        mov     ax,[fb_own + bx]
        cmp     ax,[rd_psp]
        jne     fbnd_next
        call    fb_sftof
        call    sft_isnet
        jne     fbnd_next
        call    fb_close
fbnd_next:
        add     bx,2
        cmp     bx,FB_MAX * 2
        jb      fbnd_lp
        pop     si
        pop     bx
        ret

;--- fb_isnet - fb_name made: NZ if its drive is a redirector's, ZF if
;--- it is this DOS's or no drive at all (net_canon).  Others kept.
fb_isnet:
        push    ax
        push    es
        push    si
        push    cs
        pop     es
        mov     si,OFFSET fb_name
        call    net_canon
        pop     si
        pop     es
        pop     ax
        jnc     fbin_out
        cmp     ax,ax                   ; ZF: not a share
fbin_out:
        ret

;--- fb_netwild - after fb_first: CF and AX = 2 if the search was a
;--- redirector's and the FCB's name has a "?" in it - WfW's redirector
;--- opens no such name and sizes none (measured) - NC if not.  AL lost.
fb_netwild:
        test    byte ptr [fb_sbuf],80h
        jz      fbnw_no                 ; (NC)
        push    cx
        push    di
        push    es
        les     di,dword ptr [fb_fptr]
        inc     di
        mov     cx,11
        mov     al,'?'
        cld
        repne   scasb
        pop     es
        pop     di
        pop     cx
        jne     fbnw_no
        mov     ax,ERR_NOFILE
        stc
        ret
fbnw_no:
        clc
        ret

;--- fb_sftof - BX = a slot (times 2) -> SI = its entry
fb_sftof:
        movzx   si,byte ptr [fb_sft + bx]
        imul    si,si,SFT_LEN
        add     si,[rd_sftp]
        ret

;--- fb_touch - BX = a slot (times 2): the most recently used.  AX lost.
fb_touch:
        inc     word ptr [fb_tick]
        mov     ax,[fb_tick]
        mov     [fb_lru + bx],ax
        ret

;--- fb_jon / fb_joff - the process's handle table is fb_jft, one entry,
;--- for sub_open, sub_create and sub_close, and then its own again.
;--- fb_joff keeps every register and the flags, and does nothing if the
;--- table is not lent: a call that never ended may have left it so, and
;--- crit_abandon and term_common give it back (fb_abandon, fb_endproc).
fb_jon:
        push    es
        push    ax
        mov     ax,[rd_psp]
        mov     [fb_jpsp],ax
        mov     es,ax
        mov     ax,es:[32h]
        mov     [fb_psav],ax
        mov     ax,es:[34h]
        mov     [fb_psav+2],ax
        mov     ax,es:[36h]
        mov     [fb_psav+4],ax
        mov     word ptr es:[32h],1
        mov     word ptr es:[34h],OFFSET fb_jft
        mov     es:[36h],cs
        pop     ax
        pop     es
        ret
fb_joff:
        pushf
        push    es
        push    ax
        mov     ax,[fb_jpsp]
        or      ax,ax
        jz      fbjo_out
        mov     es,ax
        mov     ax,[fb_psav]
        mov     es:[32h],ax
        mov     ax,[fb_psav+2]
        mov     es:[34h],ax
        mov     ax,[fb_psav+4]
        mov     es:[36h],ax
        mov     word ptr [fb_jpsp],0
fbjo_out:
        pop     ax
        pop     es
        popf
        ret

;--- fb_abandon - crit_abandon: the call an INT 24h handler left will
;--- never end, so what it had borrowed goes back, and a create it was
;--- making is not one the next open makes.  Every register kept.
fb_abandon:
        mov     byte ptr [fb_new],0
        jmp     fb_joff

;=====================================================================
; The finds, and the handlers called on a frame of their own
;=====================================================================

;--- fb_first - fb_name and AL the search attribute: 4Eh.  fb_next - the
;--- search in fb_sbuf: 4Fh.  -> fb_sbuf as 4Eh answers a DTA, fb_dent
;--- the entry found, whole: a redirector's after its twenty-one bytes
;--- in SEARCHBUF, this DOS's in the directory window, behind the next
;--- one 4Fh will look at.  CF and AX (18 for none).  The caller's DTA
;--- is put back.  Registers but DS lost.
fb_first:
        movzx   cx,al
        mov     dx,OFFSET fb_name
        mov     ax,4E00h
        mov     si,OFFSET fn4E
        jmp     short fbn_call
fb_next:
        mov     ax,4F00h
        mov     si,OFFSET fn4F
fbn_call:
        push    word ptr [rd_dtaseg]
        push    word ptr [rd_dtaoff]
        mov     [rd_dtaseg],cs
        mov     word ptr [rd_dtaoff],OFFSET fb_sbuf
        call    fb_hcall
        pop     word ptr [rd_dtaoff]
        pop     word ptr [rd_dtaseg]
        jc      fbn_out
        push    ds
        push    cs
        pop     es
        mov     di,OFFSET fb_dent
        test    byte ptr [fb_sbuf],80h
        jz      fbn_ours
        mov     ds,word ptr cs:[rd_lowseg]
        mov     si,RL_SDA + SD_SRCH + 21
        jmp     short fbn_copy
fbn_ours:
        mov     si,[rd_ffent]
        add     si,OFFSET rd_dirbuf - DE_LEN
fbn_copy:
        mov     cx,DE_LEN / 2
        cld
        rep     movsw
        pop     ds
        clc
fbn_out:
        ret

;--- fb_hcall - SI = an INT 21h handler, called on a frame of its own on
;--- this stack: AX BX CX DX DI ES as given, DS ours, the call's own
;--- frame's owner and slot.  -> AX and CX as it answered, CF its carry;
;--- BX DX SI DI ES lost.  The handler ends through i21_ok or i21_fail,
;--- which are RETs, and writes its answer here and not in the caller's.
fb_hcall:
        push    bp
        sub     sp,F_LEN + 6
        mov     bp,sp
        mov     [bp+F_AX],ax
        mov     [bp+F_BX],bx
        mov     [bp+F_CX],cx
        mov     [bp+F_DX],dx
        mov     [bp+F_DI],di
        mov     [bp+F_ES],es
        mov     [bp+F_DS],cs
        mov     word ptr [bp+F_FL],0
        mov     bx,[bp+F_LEN+6]         ; the call's own frame
        mov     ax,ss:[bx+F_OWNOFF]
        mov     [bp+F_OWNOFF],ax
        mov     ax,ss:[bx+F_OWNSEG]
        mov     [bp+F_OWNSEG],ax
        mov     ax,ss:[bx+F_SLOT]
        mov     [bp+F_SLOT],ax
        push    cs
        pop     es
        cld
        call    si
        mov     ax,[bp+F_AX]
        mov     cx,[bp+F_CX]
        bt      word ptr [bp+F_FL],0    ; FL_CF
        lea     sp,[bp+F_LEN+6]
        pop     bp
        ret

;=====================================================================
; Data
;=====================================================================
fb_sft      dw  FB_MAX dup(0FFh)        ; each slot's entry, in its low byte
fb_stamp    dw  FB_MAX dup(0)           ; ...its stamp, 0 = free
fb_own      dw  FB_MAX dup(0)           ; ...the PSP that opened it
fb_lru      dw  FB_MAX dup(0)           ; ...when it was last used
fb_lastst   dw  0                       ; the last stamp handed out
fb_tick     dw  0                       ; the use count fb_lru is taken from
fb_jft      db  0FFh                    ; the handle table fb_jon lends
fb_jpsp     dw  0                       ; ...to this PSP, 0 = not lent
fb_psav     dw  3 dup(0)                ; ...and the PSP's own, kept
fb_fptr     dw  0, 0                    ; the FCB, past an extended one's 7
fb_isx      db  0                       ; an extended FCB
fb_attr     db  0                       ; ...its attribute
fb_drv      db  0                       ; the FCB's drive, 1-based
fb_root     db  0                       ; fb_mkname: the root's, not the cwd's
fb_new      db  0                       ; fb_open: a create
fb_did      db  0                       ; 17h: 1 something went, 2 a share
                                        ; refused one
fb_hit      db  0                       ; 13h: 1 something matched, 2 it
                                        ; stayed
fb_why      dw  0                       ; ...and why it did not go
fb_op       db  0                       ; fb_io: FBO_*
fb_err      db  0                       ; ...FBE_*, AL's answer
fb_isdev    db  0                       ; ...the entry is a device
fb_mode     dw  0                       ; fb_open's mode
fb_crec     dw  0                       ; records asked for
fb_rsz      dw  0                       ; ...of this size
fb_crr      dw  0                       ; records moved
fb_rpos     dd  0                       ; the record
fb_bpos     dd  0                       ; ...as a byte
fb_cbyte    dd  0                       ; bytes asked for
fb_cres     dd  0                       ; ...and moved
fb_name     db  16 dup(0)               ; "D:\NAME????.EXT", its NUL the 16th
fb_name2    db  16 dup(0)
fb_name3    db  16 dup(0)
fb_tmp      db  12 dup(0)               ; a drive and an eleven-byte name
fb_sbuf     db  43 dup(0)               ; a 4Eh answer: the search, the file
fb_dent     db  DE_LEN dup(0)           ; the entry found, whole
