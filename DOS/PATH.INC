;=====================================================================
; PATH.INC - path resolution and the current directory
;
; A path is normalized into an array of 11-byte components (absolute
; paths start empty, relative ones start from the current directory,
; "." and ".." are folded away), then walked from the volume root one
; directory at a time.
;
;   resolve_parent  path -> context = parent dir, name_buf = last
;                   component ([rp_noname]=1 when the path IS a
;                   directory reference like "\" or "..")
;   resolve_dir     path -> context = the directory itself
;   cwd_install     adopt the last resolution as the current directory
;
; Included by DOSMAIN.ASM (after FAT.INC).
;=====================================================================

;=====================================================================
; resolve_core - normalize the path at ESI into rp_names/rp_cnt.
;                A drive prefix (or its absence, meaning the default
;                drive) selects and if necessary mounts that volume,
;                so everything after this operates on the right disk.
;                CF set with AX = error on a bad drive or malformed
;                component.
;=====================================================================
resolve_core:
        pushad
        mov     byte ptr [rp_noname],0
        mov     byte ptr [rp_baddrv],0

;--- drive prefix ----------------------------------------------------
        cmp     byte ptr [esi+1],':'
        jne     rc_nodrive
        mov     al,[esi]
        or      al,20h
        sub     al,'a'
        cmp     al,MAX_DRIVES
        jae     rc_baddrive
        add     esi,2
        jmp     short rc_seldrv
rc_nodrive:
        mov     al,[cur_drive]          ; no prefix: the default drive
rc_seldrv:
        call    vol_select
        jc      rc_mntfail
        ; THE CALL IS AT THE DISK NOW, locus 2, where MS-DOS's GetPath
        ; puts it before the walk (DOS4SRC dos\dir2.asm; err_classify)
        mov     byte ptr [call_loc],2

        ; forget any long components from the previous resolution -
        ; and DISARM any long match a caller armed but never ran, or
        ; a later search would compare against a dead buffer.
        ; Components seeded from the cwd never have long text (the
        ; cwd is stored canonicalized to 8.3 aliases, deliberately).
        mov     dword ptr [srch_long],0
        mov     byte ptr [srch_lonly],0
        push    ecx
        push    edi
        mov     edi,OFFSET rp_lptr
        xor     eax,eax
        mov     ecx,MAX_DEPTH
rc_zlong:
        mov     dword ptr [edi],eax
        add     edi,4
        loop    rc_zlong
        mov     edi,OFFSET rp_lflag
        mov     ecx,MAX_DEPTH
rc_zflag:
        mov     byte ptr [edi],al
        inc     edi
        loop    rc_zflag
        pop     edi
        pop     ecx

;--- absolute or relative start --------------------------------------
        xor     ecx,ecx                 ; ECX = component count
        cmp     byte ptr [esi],'\'
        je      rc_absolute
        cmp     byte ptr [esi],'/'
        je      rc_absolute

        ; relative: seed with the current directory
        mov     ecx,[cwd_cnt]
        push    esi
        mov     esi,OFFSET cwd_names
        mov     edi,OFFSET rp_names
        push    ecx
        imul    ecx,11
        rep     movsb
        pop     ecx
        pop     esi
        jmp     short rc_components

rc_absolute:
        inc     esi                     ; eat the slash

;--- component loop --------------------------------------------------
rc_components:
        cmp     byte ptr [esi],0
        je      rc_done

        ; "." and ".." get folded here, before 8.3 conversion
        cmp     byte ptr [esi],'.'
        jne     rc_normal
        cmp     byte ptr [esi+1],'.'
        je      rc_dotdot
        ; single "." - must be followed by \ / or end
        mov     al,[esi+1]
        or      al,al
        jz      rc_dot_eat
        cmp     al,'\'
        je      rc_dot_eat
        cmp     al,'/'
        je      rc_dot_eat
        jmp     short rc_normal         ; a name starting with '.'
rc_dot_eat:
        inc     esi
        jmp     short rc_sep
rc_dotdot:
        mov     al,[esi+2]
        or      al,al
        jz      rc_dd_eat
        cmp     al,'\'
        je      rc_dd_eat
        cmp     al,'/'
        je      rc_dd_eat
        jmp     short rc_normal
rc_dd_eat:
        ; ".." ABOVE THE ROOT IS "PATH NOT FOUND", as MS-DOS 6.22 answers
        ; it in every call that takes a path - 3Bh, 3Dh, 3Ch, 4300h, 4Eh,
        ; 39h, 3Ah, 4B00h and 60h each said 3 for "..", "C:\..", "..\X"
        ; and "C:\OCT\..\..\OCT\F.DAT" (OPENCR2, NOTES 2026-12-01), and its
        ; own COMMAND says "Invalid directory" to "CD .." in the root and
        ; to "DIR ..\" there.  From v0.60 to 2026-12-01 this took the
        ; root's parent to be the root, on the belief that a real DOS
        ; did - so "C:\..\X.DAT" made C:\X.DAT, where MS-DOS refuses.
        add     esi,2
        or      ecx,ecx
        jz      rc_badpath
        dec     ecx
        jmp     short rc_sep

rc_normal:
        cmp     ecx,MAX_DEPTH
        jae     rc_badpath
        mov     edi,ecx
        imul    edi,11
        add     edi,OFFSET rp_names
        mov     [rc_start],esi          ; where this component's text is
        mov     byte ptr [fc_long],0
        mov     byte ptr [fc_x83],0
        call    fn_conv                 ; ESI advances to the separator
        jc      rc_badpath
        ; keep the raw text beside the 8.3 rendering: when fn_conv was
        ; lossy the walk matches it against long names instead, and
        ; the 71h find uses it as the long half of its pattern always.
        ; A pointer into the CALLER's string is enough - it lives for
        ; the whole INT 21h call, which is all a resolution lasts.
        mov     eax,[rc_start]
        mov     [rp_lptr+ecx*4],eax
        mov     eax,esi
        sub     eax,[rc_start]
        cmp     eax,LFN_MAX-1           ; a component longer than a
        ja      rc_badpath              ; whole LFN can never match
        mov     [rp_llen+ecx*4],eax
        mov     al,[fc_long]            ; RPL_LOSSY and RPL_NO83
        or      al,[fc_x83]
        mov     [rp_lflag+ecx],al
        inc     ecx

rc_sep:
        cmp     byte ptr [esi],'\'
        je      rc_eat
        cmp     byte ptr [esi],'/'
        je      rc_eat
        jmp     rc_components
rc_eat:
        inc     esi
        cmp     byte ptr [esi],0        ; trailing separator: the path
        jne     rc_components           ; names a directory
        mov     byte ptr [rp_noname],1
        jmp     short rc_done

rc_done:
        mov     [rp_cnt],ecx
        popad
        clc
        ret
;--- No such drive letter, or a drive whose volume will not mount -
;--- and after a critical error the user answered "fail", the second
;--- of those is much the commoner.  The flag exists so a caller can
;--- tell "the disk is not there" from "the file is not there": both
;--- came back as "file not found" until v0.20, which is how DIR of
;--- an empty drive used to say "No files found" and then ask about
;--- the same dead disk a second time.
;---
;--- A VOLUME FORMAT NEVER MADE, and the question answered Fail (fm_fail,
;--- fm_badvol): rp_baddrv 2, and 4Eh answers 18 for it, as MS-DOS 6.22
;--- does, where a drive that is not there or a diskette that is not in
;--- is 3 (KC61.TXT round 6; AFTER-REVIEW item 64 FN16).
rc_mntfail:
        movzx   eax,byte ptr [cur_vol]
        bt      dword ptr [fm_badvol],eax
        jnc     rc_baddrive
        popad
        mov     byte ptr [rp_baddrv],2
        jmp     short rc_bdcode
rc_baddrive:
        popad
        mov     byte ptr [rp_baddrv],1
rc_bdcode:
        mov     ax,ERR_BADDRIVE
        stc
        ret
rc_badpath:
        popad
        mov     ax,ERR_NOPATH
        stc
        ret

;=====================================================================
; names_83 - ESI -> a path as typed, perhaps with an "X:" prefix.  CF
;            with AX = ERR_NOPATH when one of its names could only be a
;            long one (fn_conv's fc_long or fc_x83, which resolve_core
;            keeps in rp_lflag), or when a separator follows another,
;            as resolve_core refuses it.  "." and ".." are names to
;            fn_conv and pass.  NOTHING IS RESOLVED: no drive selected,
;            no current directory read, no ".." folded.  For LFN=OFF on
;            a net drive (net_chdir), whose current directory and ".."
;            the driver keeps: resolve_core seeds a relative path from
;            the kernel's cwd for the letter, which for a net drive is
;            always the root, so "CD .." there was a climb above the
;            root and "path not found" (2026-12-27).  Preserves the
;            general registers but EAX.
;=====================================================================
names_83:
        push    esi
        push    edi
        sub     esp,12                  ; fn_conv's 11 bytes, not kept
        cmp     byte ptr [esi],0
        je      nm83_ok
        cmp     byte ptr [esi+1],':'
        jne     nm83_lead
        add     esi,2
nm83_lead:
        cmp     byte ptr [esi],'\'      ; one separator may lead
        je      nm83_eat
        cmp     byte ptr [esi],'/'
        jne     nm83_name
nm83_eat:
        inc     esi
nm83_name:
        cmp     byte ptr [esi],0
        je      nm83_ok
        mov     byte ptr [fc_long],0
        mov     byte ptr [fc_x83],0
        mov     edi,esp
        call    fn_conv                 ; ESI to the separator or the NUL
        jc      nm83_bad                ; empty: two separators together
        mov     al,[fc_long]
        or      al,[fc_x83]
        jnz     nm83_bad
        cmp     byte ptr [esi],0
        je      nm83_ok
        inc     esi                     ; past the separator
        jmp     short nm83_name
nm83_ok:
        add     esp,12
        pop     edi
        pop     esi
        clc
        ret
nm83_bad:
        add     esp,12
        pop     edi
        pop     esi
        mov     ax,ERR_NOPATH
        stc
        ret

;=====================================================================
; walk_to - set the directory context by walking the first ECX
;           components of rp_names from the volume root.
;           CF set with AX = ERR_NOPATH when something on the way is
;           missing or not a directory.
;=====================================================================
walk_to:
        pushad
        call    ctx_root
        xor     edx,edx                 ; components consumed
wt_lp:
        cmp     edx,ecx
        jae     wt_done

        push    ecx
        push    edx
        mov     edi,edx
        imul    edi,11
        add     edi,OFFSET rp_names
        call    rp_armlong              ; its long text, when it has to be
        mov     al,[srch_attr]          ; preserve the caller's filter
        push    eax
        mov     byte ptr [srch_attr],ATTR_DIR
        xor     ebx,ebx
        call    fat_search
        jnc     wt_found
        pop     eax
        mov     [srch_attr],al
        pop     edx
        pop     ecx
        popad
        mov     ax,ERR_NOPATH
        stc
        ret
wt_found:
        pop     eax
        mov     [srch_attr],al
        ; canonicalize: whichever name matched, the component becomes
        ; the entry's own 8.3 name.  The cwd and everything stored
        ; downstream stay pure 8.3 - which is how classic 47h keeps
        ; its 64-byte promise no matter what the user typed.
        push    ecx
        push    esi
        push    edi
        mov     ecx,11
        rep     movsb                   ; entry name -> rp_names slot
        pop     edi
        pop     esi
        pop     ecx
        test    byte ptr [esi+DE_ATTR],ATTR_DIR
        jz      wt_notdir
        call    de_getclus              ; EAX = the subdirectory chain
        or      eax,eax
        jz      wt_isroot               ; ".." stored as 0 = the root
        call    ctx_chain
        jmp     short wt_next
wt_isroot:
        call    ctx_root
wt_next:
        pop     edx
        pop     ecx
        inc     edx
        jmp     wt_lp
wt_notdir:
        pop     edx
        pop     ecx
        popad
        mov     ax,ERR_NOPATH
        stc
        ret
wt_done:
        popad
        clc
        ret

;---------------------------------------------------------------------
; rp_armlong - arm fat_search's long half for component EDX of rp_names
;              by what rp_lflag says of it: its typed text ONLY when the
;              8.3 rendering lost something (RPL_LOSSY - anything that
;              rendering matches is another file with a similar name);
;              its typed text BESIDE the 8.3 rendering when it holds one
;              of + , ; = [ ] (RPL_NO83 - "A+B.TXT" is the long name of
;              A_B~1.TXT, and the 8.3 entry an older kernel wrote with a
;              '+' in it is still found by its name).  Nothing when it is
;              neither.  fat_search consumes what this arms.  EAX is used.
;              The walk, resolve_parent and path_render (INT21.INC) each
;              had the lossy half of this written out.
;---------------------------------------------------------------------
rp_armlong:
        mov     al,[rp_lflag+edx]
        or      al,al
        jz      ral_out
        and     al,RPL_LOSSY
        mov     [srch_lonly],al
        mov     eax,[rp_lptr+edx*4]
        mov     [srch_long],eax
        mov     eax,[rp_llen+edx*4]
        mov     [srch_llen],eax
ral_out:
        ret

;=====================================================================
; resolve_parent - ESI = ASCIIZ path.  On success the directory
; context is the path's parent and name_buf holds the final component
; as an 11-byte pattern.  [rp_noname] = 1 when the path referred to a
; directory itself (root, ".." or trailing '\') - name_buf is then
; all '?'.  CF with AX = error otherwise.
;=====================================================================
resolve_parent:
        push    ecx
        push    esi
        push    edi
        call    resolve_core
        jc      rpx_out

        mov     ecx,[rp_cnt]
        or      ecx,ecx
        jz      rpx_asdir               ; no components at all
        cmp     byte ptr [rp_noname],0
        jne     rpx_asdir               ; trailing '\': a directory

        dec     ecx                     ; walk to the parent...
        call    walk_to
        jc      rpx_out

        push    esi                     ; ...and hand back the last name
        mov     esi,[rp_cnt]
        dec     esi
        imul    esi,11
        add     esi,OFFSET rp_names
        mov     edi,OFFSET name_buf
        push    ecx
        mov     ecx,11
        rep     movsb
        pop     ecx
        pop     esi

        ; export the final component's raw text, and when its 8.3
        ; rendering was lossy or holds + , ; = [ ], ARM the long-name
        ; match for the caller's own fat_search (consume-once - 4Eh
        ; disarms it to keep the classic find pure 8.3)
        ; (when lossy, the 8.3 pattern in name_buf is a lie about this
        ; name - see the long note in fat_search.  It is still filled
        ; in, because a CREATE needs somewhere to start from when it
        ; goes looking for a free ~N alias; it just may not MATCH.)
        push    edx
        mov     edx,[rp_cnt]
        dec     edx
        mov     al,[rp_lflag+edx]
        and     al,RPL_LOSSY
        mov     [rp_flong],al
        mov     eax,[rp_lptr+edx*4]
        mov     [rp_fptr],eax
        mov     eax,[rp_llen+edx*4]
        mov     [rp_flen],eax
        call    rp_armlong
        pop     edx
        clc
        jmp     short rpx_out

rpx_asdir:
        mov     byte ptr [rp_flong],0
        mov     dword ptr [rp_fptr],0
        mov     dword ptr [rp_flen],0
        mov     ecx,[rp_cnt]
        call    walk_to                 ; context = the directory itself
        jc      rpx_out
        mov     byte ptr [rp_noname],1
        push    edi                     ; name_buf = match-anything
        push    ecx
        mov     edi,OFFSET name_buf
        mov     ecx,11
        mov     al,'?'
rpx_fill:
        mov     [edi],al
        inc     edi
        loop    rpx_fill
        pop     ecx
        pop     edi
        clc
rpx_out:
        pop     edi
        pop     esi
        pop     ecx
        ret

;=====================================================================
; resolve_dir - ESI = ASCIIZ path.  Context becomes the directory the
; whole path names.  CF with AX = error if it is not a directory.
;=====================================================================
resolve_dir:
        push    ecx
        call    resolve_core
        jc      rd_out
        mov     ecx,[rp_cnt]
        call    walk_to
rd_out:
        pop     ecx
        ret

;=====================================================================
; cwd_install - adopt rp_names/rp_cnt (already verified by a walk) as
; the current directory.  EAX = the directory's start cluster (0 for
; the root).  Fails (CF) if the resulting path would not fit in the
; 64-byte buffer DOS promises 47h callers.
;=====================================================================
cwd_install:
        pushad

        ; measure the dotted rendering first - the REAL one.  64 bytes
        ; is what 47h promises its caller, so 63 characters and a NUL
        ; is the whole of the limit, and it is a limit on the TEXT and
        ; never on the number of directories.  See names_len.
        ; EAX IS THE INPUT - the directory's start cluster - and
        ; names_len answers in it, so it is pushed rather than trusted.
        mov     ecx,[rp_cnt]
        cmp     ecx,MAX_DEPTH
        ja      ci_toolong
        push    eax
        mov     esi,OFFSET rp_names
        call    names_len
        cmp     eax,63
        pop     eax
        ja      ci_toolong

        mov     [cwd_clus],eax
        mov     ecx,[rp_cnt]
        mov     [cwd_cnt],ecx
        imul    ecx,11
        mov     esi,OFFSET rp_names
        mov     edi,OFFSET cwd_names
        rep     movsb
        popad
        clc
        ret
ci_toolong:
        popad
        mov     ax,ERR_NOPATH
        stc
        ret

;=====================================================================
; cwd_string - render the current directory as "DIR1\DIR2" (no drive,
; no leading backslash, DOS 47h style) into the buffer at EDI.
;=====================================================================
cwd_string:
        pushad
        mov     ecx,[cwd_cnt]
        mov     esi,OFFSET cwd_names
        jmp     short names_go

;=====================================================================
; names_string - the same rendering of any component list: ESI -> an
; array of 11-byte 8.3 names, ECX = how many, EDI = where the text
; goes.  21h/60h uses it on rp_names, which after resolve_core IS the
; canonical form of whatever path the caller asked about - with '.'
; and '..' already collapsed and a relative path already seeded from
; the current directory.  That is the whole of TRUENAME's work, done
; by the resolver as a side effect of its ordinary job.
;=====================================================================
names_string:
        pushad
names_go:
        or      ecx,ecx
        jz      cs_term
cs_comp:
        call    name83_put              ; this one as "NAME.EXT" (INT21.INC)
        add     esi,11
        dec     ecx
        jz      cs_term
        mov     byte ptr [edi],'\'
        inc     edi
        jmp     short cs_comp
cs_term:
        mov     byte ptr [edi],0
        popad
        ret

;=====================================================================
; names_len - how long names_string's answer WOULD be, in characters,
;             not counting the NUL.  ESI -> 11-byte names, ECX = how
;             many.  EAX = the length; everything else preserved.
;
; THIS EXISTS BECAUSE THE OLD MEASURE WAS A GUESS AND THE GUESS WAS
; THE LIMIT.  cwd_install used to refuse a current directory by
; computing "components times thirteen" and comparing that with 63 -
; twelve characters plus a separator, the worst a component can be -
; which made the ceiling FOUR directories deep whatever they were
; called.  \A\B\C\D\E renders to nine characters and was refused as
; sixty-five.
;
; A worst case is the right measure when the thing being protected is
; a buffer being written NOW and the contents are not known yet.  Here
; the contents are known - they are sitting in rp_names - so the only
; reason to estimate was that nothing had been written to measure
; them.  MEASURE WHAT YOU HAVE; ESTIMATE ONLY WHAT YOU CANNOT SEE.
;=====================================================================
names_len:
        push    ebx
        push    ecx
        push    edx
        push    esi
        mov     edx,ecx                 ; EDX = components left
        xor     ebx,ebx                 ; EBX = the length so far
        or      edx,edx
        jz      nl_done
nl_comp:
        mov     ecx,8                   ; the name part, as name83_put
        call    n83_part                ; shows it
        add     ebx,ecx
        push    esi
        add     esi,8
        mov     ecx,3                   ; an extension, and its dot
        call    n83_part
        pop     esi
        jecxz   nl_sep
        lea     ebx,[ebx+ecx+1]
nl_sep:
        add     esi,11
        dec     edx
        jz      nl_done
        inc     ebx                     ; the backslash between them
        jmp     short nl_comp
nl_done:
        mov     eax,ebx
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; n83_part - how much of a blank-padded 8.3 part to show: ESI -> it, ECX
;            = its width (8 or 3) -> ECX = the count.  Up to its first
;            blank; with [n83_inner] set, up to its last non-blank, a
;            blank inside kept - "LONG DIR" for "Long Directory Name",
;            as MS-DOS 6.22's and Windows 98's 60h render a component
;            typed with one (measured 2026-12-07).  Others kept.
;            names_len and name83_put (INT21.INC) both ask it, so the
;            measure and the rendering cannot disagree.
;---------------------------------------------------------------------
n83_part:
        push    eax
        cmp     byte ptr [n83_inner],0
        jne     n8p_last
        xor     eax,eax
n8p_first:
        cmp     eax,ecx
        jae     n8p_out
        cmp     byte ptr [esi+eax],' '
        je      n8p_out
        inc     eax
        jmp     short n8p_first
n8p_last:
        mov     eax,ecx
n8p_back:
        or      eax,eax
        jz      n8p_out
        cmp     byte ptr [esi+eax-1],' '
        jne     n8p_out
        dec     eax
        jmp     short n8p_back
n8p_out:
        mov     ecx,eax
        pop     eax
        ret

;---------------------------------------------------------------------
; rp_chktext - does component EDX's text, as typed, hold a character no
;              name of its kind may?  AH = 0: a long name's rule - a
;              control character, " : < > | (ch_bad); AH = 1: an 8.3
;              name's - those and + , ; = [ ] (ch_no83).  CF when it
;              does.  Registers kept.  A component the current
;              directory seeded has no text, and passes.
; rp_chkall  - every component of the last resolution through it (AH as
;              there).  CF with AX = ERR_NOFILE when the one that fails
;              is the last and names a file (no "\" after it), and
;              ERR_NOPATH when it is any other - Windows 98's answers to
;              60h and 7160h (measured 2026-12-07: "C:\TN\A+B.TXT" 2 and
;              "C:\TN\X+Y\Z.TXT" 3 to 60h, "A|B.TXT" 2 to both).
;---------------------------------------------------------------------
rp_chktext:
        push    eax
        push    ecx
        push    esi
        mov     esi,[rp_lptr+edx*4]
        or      esi,esi
        jz      rct_ok
        mov     ecx,[rp_llen+edx*4]
        jecxz   rct_ok
rct_lp:
        mov     al,[esi]
        call    ch_bad
        je      rct_bad
        or      ah,ah
        jz      rct_next
        call    ch_no83
        je      rct_bad
rct_next:
        inc     esi
        loop    rct_lp
rct_ok:
        pop     esi
        pop     ecx
        pop     eax
        clc
        ret
rct_bad:
        pop     esi
        pop     ecx
        pop     eax
        stc
        ret

rp_chkall:
        push    ecx
        push    edx
        xor     edx,edx
rca_lp:
        cmp     edx,[rp_cnt]
        jae     rca_ok
        call    rp_chktext
        jc      rca_bad
        inc     edx
        jmp     short rca_lp
rca_ok:
        pop     edx
        pop     ecx
        clc
        ret
rca_bad:
        mov     ecx,[rp_cnt]
        dec     ecx
        mov     eax,ERR_NOPATH
        cmp     edx,ecx
        jne     rca_out
        cmp     byte ptr [rp_noname],0
        jne     rca_out
        mov     eax,ERR_NOFILE
rca_out:
        pop     edx
        pop     ecx
        stc
        ret
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; Path state
;=====================================================================
rp_cnt      dd  0
n83_inner   db  0                       ; n83_part: show a blank inside a
            db  0,0,0                   ; part (60h's answer)
rp_noname   db  0
rp_baddrv   db  0                       ; the DRIVE is what failed: 1, or 2
            db  0,0                     ; for no file system (rc_mntfail)
rp_names    db  MAX_DEPTH * 11 dup(0)

; the long-name shadow of rp_names: per component, a pointer into the
; CALLER's path string plus its length, and flags: RPL_LOSSY, the 8.3
; rendering was lossy (so only the long text can really match it), and
; RPL_NO83, it holds + , ; = [ ] (so the long text may match it too)
rc_start    dd  0                       ; scratch: component text start
rp_lptr     dd  MAX_DEPTH dup(0)
rp_llen     dd  MAX_DEPTH dup(0)
rp_lflag    db  MAX_DEPTH dup(0)
            db  0,0,0
rp_fptr     dd  0                       ; the FINAL component's text...
rp_flen     dd  0                       ; ...its length...
rp_flong    db  0                       ; ...and its was-lossy flag
            db  0,0,0

; (cwd_cnt / cwd_clus / cwd_names live inside vol_state in FAT.INC -
;  each drive keeps its own current directory across vol_select.)
_DDATA  ENDS
_DOS    SEGMENT
