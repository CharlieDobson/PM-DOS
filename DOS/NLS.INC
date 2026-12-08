;=====================================================================
; NLS.INC - the country: COUNTRY.SYS, and what 38h, 65h and 66h answer
;           from once CONFIG.SYS has named one
;
; THE KERNEL KNOWS ONE COUNTRY AND READS THE REST.  The United States
; and code page 437 are built in, as they are in MS-DOS, and they are
; what a machine with no COUNTRY= line has.  Every other country is a
; row in COUNTRY.SYS: its 34 bytes of 38h, the capitals of 80h-FFh,
; the collating weights and the letters for yes and no.  The file is
; in MS-DOS's own layout (CSYS_ in PMDOS.INC), so either DOS's file
; does.
;
; AND THERE IS NO NLSFUNC.  MS-DOS loaded the country it booted with
; from sysinit and needed a resident program for anything asked about
; another one afterwards - 38h for a country that is not the current
; one, 6501h, CHCP.  That program existed because DOS could not open a
; file from inside a DOS call.  This kernel can, so the three ask
; nls_load and nls_load reads the file.
;
; WHAT IS NOT DONE WITH IT.  The tables go where 65h's callers look
; (GNLS_ in PMDOS.INC) and 6520h-6522h answer from them.  An 8.3 name
; is not put through them: it is upper-cased in ASCII and a byte from
; 80h up is stored as it was typed, as before.  A LONG name is: it is
; UCS-2 on the disk, and nls_fromuni and nls_touni turn it into the
; code page's bytes and back by the pair's table of what 80h-FFh are
; (CSI_UNICODE, which TOOLS\MKNLS.PS1 writes; MS-DOS's own file has
; none and gets code page 437's).  And nothing here changes what the
; screen shows - a code page is a set of tables and a keyboard layout,
; and the font is the video card's.
;
; Included by DOSMAIN.ASM.
;=====================================================================

; what nls_load says went wrong
NLE_NOFILE      EQU     1               ; the file would not open
NLE_BAD         EQU     2               ; it is not a COUNTRY.SYS
NLE_NOPAIR      EQU     3               ; no such country and code page in it

NLH_INFO        EQU     01h             ; what a pair's tables had: the
NLH_UCASE       EQU     02h             ; country block, the capitals,
NLH_COLLATE     EQU     04h             ; the weights, yes and no
NLH_YESNO       EQU     08h
NLH_UNICODE     EQU     10h             ; and what 80h-FFh are in UCS-2

CTRY_PATHMAX    EQU     80

;=====================================================================
; nls_load - EAX = a country code, EDX = a code page or 0 for the first
;            one the file has for that country, CL = 1 to make the pair
;            the one the system uses, 0 to read it and no more.
;
; -> CF clear: the pair's tables are in nls_s* - and are the system's
;    too, if that was asked.  CF set: EAX = an NLE_* reason, and
;    nothing has changed.
;
; Read into the staging area whole before anything is committed, so
; that a file with half a country in it leaves the one in use alone.
;=====================================================================
nls_load:
        pushad
        mov     dword ptr [nls_wcode],eax
        mov     dword ptr [nls_wpage],edx
        mov     byte ptr [nls_commit],cl
        mov     byte ptr [nls_have],0

        ; until COUNTRY= names a file it is COUNTRY.SYS where the
        ; system's other files are - beside the interpreter, or in the
        ; root of the drive the system started from (sys_open).  Looked
        ; for each time, and not remembered: the '?' stays, and says no
        ; file has been named.
        mov     dword ptr [nls_err],NLE_NOFILE
        cmp     byte ptr [ctry_path],'?'
        jne     nl_named
        mov     esi,OFFSET ctry_path + 3
        xor     al,al
        call    sys_open
        jc      nl_fail
        jmp     nl_opened
nl_named:
        mov     edx,OFFSET ctry_path
        mov     eax,3D00h
        call    k21
        jc      nl_fail
        movzx   eax,ax
nl_opened:
        mov     dword ptr [nls_hnd],eax

;--- the header: FFh,'COUNTRY', and where the list of pairs is --------
        mov     dword ptr [nls_err],NLE_BAD
        xor     ecx,ecx
        mov     edx,CSYS_HDRLEN
        call    nl_readat
        jc      nl_close
        cmp     dword ptr [nls_buf],554F43FFh           ; FFh,'COU'
        jne     nl_close
        cmp     dword ptr [nls_buf+4],5952544Eh         ; 'NTRY'
        jne     nl_close
        cmp     byte ptr [nls_buf+CSYS_TYPE],1
        jne     nl_close
        mov     ecx,dword ptr [nls_buf+CSYS_LIST]
        mov     edx,2
        call    nl_readat
        jc      nl_close
        movzx   ebx,word ptr [nls_buf]          ; how many pairs
        cmp     ebx,CSYS_MAXLIST
        ja      nl_close
        add     ecx,2

;--- the pair -------------------------------------------------------
nl_pair:
        or      ebx,ebx
        jz      nl_nopair
        mov     edx,CSE_SIZE
        call    nl_readat
        jc      nl_close
        movzx   eax,word ptr [nls_buf+CSE_COUNTRY]
        cmp     eax,dword ptr [nls_wcode]
        jne     nl_nextpair
        movzx   eax,word ptr [nls_buf+CSE_PAGE]
        cmp     dword ptr [nls_wpage],0         ; any page: the first is the
        je      nl_found                        ; country's own
        cmp     eax,dword ptr [nls_wpage]
        je      nl_found
nl_nextpair:
        movzx   eax,word ptr [nls_buf+CSE_LEN]
        lea     ecx,[ecx+eax+2]
        dec     ebx
        jmp     nl_pair
nl_nopair:
        mov     dword ptr [nls_err],NLE_NOPAIR
        jmp     nl_close

;--- its tables, one at a time ----------------------------------------
nl_found:
        mov     word ptr [nls_spage],ax
        mov     eax,dword ptr [nls_wcode]
        mov     word ptr [nls_scode],ax
        mov     ecx,dword ptr [nls_buf+CSE_TABLES]
        mov     edx,2
        call    nl_readat
        jc      nl_close
        movzx   ebx,word ptr [nls_buf]
        cmp     ebx,CSYS_MAXTAB
        ja      nl_close
        add     ecx,2
nl_tab:
        or      ebx,ebx
        jz      nl_tabsdone
        mov     edx,CSB_SIZE
        call    nl_readat
        jc      nl_close
        movzx   eax,word ptr [nls_buf+CSB_LEN]
        lea     eax,[ecx+eax+2]
        push    eax                             ; where the next entry is
        movzx   eax,word ptr [nls_buf+CSB_ID]
        mov     ecx,dword ptr [nls_buf+CSB_DATA]
        call    nl_table
        pop     ecx
        jc      nl_close
        dec     ebx
        jmp     nl_tab
nl_tabsdone:
        test    byte ptr [nls_have],NLH_INFO
        jz      nl_close                        ; a pair with no country block
        mov     dword ptr [nls_err],0           ; is not one

        ; the last read: the UCS-2 table, left in nls_buf for nls_use.
        ; A short one, or one that will not read, is none - and code
        ; page 437's is used, as for MS-DOS's own file, which has none.
        test    byte ptr [nls_have],NLH_UNICODE
        jz      nl_close
        mov     ecx,dword ptr [nls_sunipos]
        mov     edx,CSD_DATA + 256
        call    nl_readat
        jc      nl_nouni
        cmp     byte ptr [nls_buf],0FFh
        jne     nl_nouni
        cmp     word ptr [nls_buf+CSD_LEN],256
        jae     nl_close
nl_nouni:
        and     byte ptr [nls_have],NOT NLH_UNICODE

nl_close:
        mov     ebx,dword ptr [nls_hnd]
        mov     eax,3E00h
        call    k21
        cmp     dword ptr [nls_err],0
        jne     nl_fail
        cmp     byte ptr [nls_commit],0
        je      nl_ok
        call    nls_use
nl_ok:
        popad
        clc
        ret
nl_fail:
        popad
        mov     eax,dword ptr [nls_err]
        stc
        ret

;---------------------------------------------------------------------
; nl_readat - ECX = where in the file, EDX = how many bytes, 512 at
;             most -> they are in nls_buf.  CF if the file ends first.
;             Everything preserved.
;---------------------------------------------------------------------
nl_readat:
        push    eax
        push    ebx
        push    ecx
        push    edx
        mov     ebx,dword ptr [nls_hnd]
        mov     eax,4200h               ; k21's 42h takes the offset in ECX
        xor     edx,edx
        call    k21
        jc      nra_bad
        mov     edx,[esp]               ; the count
        mov     ecx,edx
        mov     ebx,dword ptr [nls_hnd]
        mov     edx,OFFSET nls_buf
        mov     eax,3F00h
        call    k21
        jc      nra_bad
        cmp     eax,[esp]
        jne     nra_bad
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        clc
        ret
nra_bad:
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; nl_table - EAX = which table (CSI_*), ECX = where it is in the file.
;            The ones the kernel keeps go into the staging area; the
;            rest are passed over.  CF if one it keeps is not sound.
;
; Each is FFh, a seven-letter name, a length, and the bytes.  The name
; is not looked at - MS-DOS's own file calls table 4 "UCASE" in most of
; its entries and "FUCASE" in the rest.
;---------------------------------------------------------------------
nl_table:
        push    esi
        push    edi
        push    edx
        cmp     eax,CSI_INFO
        je      nlt_info
        cmp     eax,CSI_UCASE
        je      nlt_ucase
        cmp     eax,CSI_COLLATE
        je      nlt_collate
        cmp     eax,CSI_YESNO
        je      nlt_yesno
        cmp     eax,CSI_UNICODE
        je      nlt_unicode
        jmp     nlt_ok                  ; 4, 5 and 7: file names keep the
                                        ; kernel's own rules, and there are
                                        ; no double-byte pages here

nlt_info:
        mov     edx,CSD_DATA + 4 + CTRY_SIZE
        call    nl_readat
        jc      nlt_bad
        cmp     byte ptr [nls_buf],0FFh
        jne     nlt_bad
        cmp     word ptr [nls_buf+CSD_LEN],4 + CTRY_SIZE
        jb      nlt_bad
        mov     esi,OFFSET nls_buf + CSD_DATA + 4       ; past the country
        mov     edi,OFFSET nls_sinfo                    ; and the code page
        mov     ecx,CTRY_SIZE
        rep     movsb
        or      byte ptr [nls_have],NLH_INFO
        jmp     nlt_ok

nlt_ucase:
        mov     edx,CSD_DATA + 128
        call    nl_readat
        jc      nlt_bad
        cmp     word ptr [nls_buf+CSD_LEN],128
        jb      nlt_bad
        mov     esi,OFFSET nls_buf + CSD_DATA
        mov     edi,OFFSET nls_sup
        mov     ecx,128
        rep     movsb
        or      byte ptr [nls_have],NLH_UCASE
        jmp     nlt_ok

nlt_collate:
        mov     edx,CSD_DATA + 256
        call    nl_readat
        jc      nlt_bad
        cmp     word ptr [nls_buf+CSD_LEN],256
        jb      nlt_bad
        mov     esi,OFFSET nls_buf + CSD_DATA
        mov     edi,OFFSET nls_scol
        mov     ecx,256
        rep     movsb
        or      byte ptr [nls_have],NLH_COLLATE
        jmp     nlt_ok

nlt_yesno:
        mov     edx,CSD_DATA + 4
        call    nl_readat
        jc      nlt_ok                  ; MS-DOS 6's file has none, and a
        cmp     word ptr [nls_buf+CSD_LEN],3    ; short one is none
        jb      nlt_ok
        mov     al,byte ptr [nls_buf+CSD_DATA]
        mov     byte ptr [nls_syes],al
        mov     al,byte ptr [nls_buf+CSD_DATA+2]
        mov     byte ptr [nls_sno],al
        or      byte ptr [nls_have],NLH_YESNO
        jmp     short nlt_ok

        ; WHAT 80h-FFh ARE IN UCS-2 is only marked here: where it is.
        ; There is no room to keep 256 bytes more aside, so nl_tabsdone
        ; reads the table into nls_buf when everything else was sound,
        ; and nls_use takes it from there.
nlt_unicode:
        mov     dword ptr [nls_sunipos],ecx
        or      byte ptr [nls_have],NLH_UNICODE
nlt_ok:
        pop     edx
        pop     edi
        pop     esi
        clc
        ret
nlt_bad:
        pop     edx
        pop     edi
        pop     esi
        stc
        ret

;---------------------------------------------------------------------
; nls_use - what is staged becomes the country the system answers for.
;           Everything preserved.
;
; The tables go straight into the DOS data segment, where 65h's
; callers were handed pointers to them: a program that asked 6502h
; once and kept the answer reads the new country's capitals, which is
; what MS-DOS's did.  A pair with no table of capitals has the
; identity, and one with no weights keeps the weights there were.
;---------------------------------------------------------------------
nls_use:
        pushad
        mov     esi,OFFSET nls_sinfo
        mov     edi,OFFSET ctry_block
        mov     ecx,CTRY_SIZE
        rep     movsb
        mov     dword ptr [ctry_block+CTRY_CASEMAP],0   ; patched per call
        mov     ax,word ptr [nls_scode]
        mov     word ptr [ctry_code],ax
        mov     ax,word ptr [nls_spage]
        mov     word ptr [ctry_page],ax

        mov     edi,DOSDATA + GNLS_UPCASE + 2
        test    byte ptr [nls_have],NLH_UCASE
        jz      nlu_ident
        mov     esi,OFFSET nls_sup
        mov     ecx,128
        rep     movsb
        jmp     nlu_weights
nlu_ident:
        mov     al,80h
nlu_idlp:
        mov     [edi],al
        inc     edi
        inc     al
        jnz     nlu_idlp
nlu_weights:
        test    byte ptr [nls_have],NLH_COLLATE
        jz      nlu_yesno
        mov     esi,OFFSET nls_scol
        mov     edi,DOSDATA + GNLS_COLLATE + 2
        mov     ecx,256
        rep     movsb
nlu_yesno:
        ; what 80h-FFh are in UCS-2: the pair's table, which nl_tabsdone
        ; left in nls_buf, or code page 437's
        mov     esi,OFFSET nls_buf + CSD_DATA
        test    byte ptr [nls_have],NLH_UNICODE
        jnz     nlu_uni
        mov     esi,OFFSET nls_uni437
nlu_uni:
        mov     edi,OFFSET nls_uni
        mov     ecx,128 / 2
        rep     movsd
        mov     ax,'N' * 256 + 'Y'
        test    byte ptr [nls_have],NLH_YESNO
        jz      nlu_yn
        mov     al,byte ptr [nls_syes]
        mov     ah,byte ptr [nls_sno]
nlu_yn:
        mov     byte ptr [ctry_yes],al
        mov     byte ptr [ctry_no],ah
        popad
        ret

;---------------------------------------------------------------------
; nls_upchar - AL in upper case: ASCII's, and the country's table for
;              80h and up - the one 6502h hands out.
;---------------------------------------------------------------------
nls_upchar:
        cmp     al,80h
        jae     nuc_high
        jmp     fsr_fold
nuc_high:
        push    ebx
        movzx   ebx,al
        mov     al,byte ptr ds:[DOSDATA + GNLS_UPCASE + 2 + ebx - 80h]
        pop     ebx
        ret

;=====================================================================
; nls_fromuni - AX = a UCS-2 character -> AL = the byte the code page
;               in use spells it with.  CF set when the page has no
;               such character.  The rest of EAX is not kept.
; nls_touni   - AL = a byte of a name -> AX = the character it is.
;
; A LONG NAME IS UCS-2 ON THE DISK - VFAT's, exFAT's, Joliet's and
; UDF's - and a DOS program is handed bytes.  Between the two is the
; code page: nls_uni has the 128 characters of 80h-FFh, code page 437's
; until COUNTRY= or CHCP brings another pair's out of COUNTRY.SYS
; (table CSI_UNICODE).  Below 80h a byte is its own character.
;
; THE TABLE IS THE ANSWER AND A COMPARISON IS NOT.  There is no
; arithmetic between Unicode and a code page above 7Eh - 437's 128 are
; four alphabets, a currency set and the box drawing, in the order IBM
; put them in a ROM in 1981 - so the mapping is written out and looked
; up.  A name is a few characters long, so the scan costs less than
; the code a binary search would need.
;
; It is EXACT and not approximate: 'e' with an acute accent is 82h in
; 437 because 437 has it at 82h, and a letter the page does not have
; is refused and becomes an underscore at the caller.  Stripping
; accents to get a letter would make two different files list under
; one name.
;=====================================================================
nls_fromuni:
        cmp     ax,80h
        jae     nfu_scan
        clc
        ret
nfu_scan:
        push    ecx
        push    edi
        mov     edi,OFFSET nls_uni
        mov     ecx,128
        cld
        repne   scasw
        jne     nfu_none
        sub     edi,OFFSET nls_uni
        shr     edi,1                   ; bytes -> entries, and the scan
        add     edi,80h - 1             ; stepped PAST the one it matched
        mov     eax,edi
        pop     edi
        pop     ecx
        clc
        ret
nfu_none:
        pop     edi
        pop     ecx
        stc
        ret

nls_touni:
        xor     ah,ah
        cmp     al,80h
        jb      ntu_out
        push    ebx
        movzx   ebx,al
        mov     ax,word ptr [nls_uni+ebx*2-100h]
        pop     ebx
ntu_out:
        ret

;=====================================================================
; nls_upname - AL, a character of a file name, in upper case: a to z,
;              and the country's table for 80h and up.  CF SET WHEN AN
;              ACCENT WAS LOST - the page has no such capital, so the
;              table gave the plain letter (a with a grave is A in 437).
; nls_uplong - AL folded for comparing LONG names: the same, but a
;              letter whose capital the page has not got stays itself.
;
; A FILE NAME IS FOLDED BY THE COUNTRY, as MS-DOS folds it.  Until
; 2026-11-29 only a to z were: an e with an acute accent was stored in
; an 8.3 name as it was typed, small, where Windows and MS-DOS store
; the capital, and two long names the same but for the case of their
; Cyrillic or accented letters were two files here and one to Windows.
;
; THE TWO FOLDS DIFFER BY THE LOST ACCENT.  An 8.3 name is what the
; table makes of it, lost accents and all - VOILA for a name with a
; grave on its last letter - and the callers who must not take that for
; the name itself are told by the carry (fn_conv then lets only the
; long name answer, as it does for a name cut short).  A long name
; loses nothing: its small and capital letters match and its accents
; stay, so the same name without the accent is another file.
;=====================================================================
nls_upname:
        cmp     al,80h
        jae     nun_high
        call    fsr_fold
        clc
        ret
nun_high:
        push    ebx
        movzx   ebx,al
        mov     al,byte ptr ds:[DOSDATA + GNLS_UPCASE + 2 + ebx - 80h]
        pop     ebx
        cmp     al,80h                  ; carry: it came back a plain letter
        ret

nls_uplong:
        cmp     al,80h
        jb      fsr_fold
        push    ebx
        movzx   ebx,al
        mov     al,byte ptr ds:[DOSDATA + GNLS_UPCASE + 2 + ebx - 80h]
        cmp     al,80h
        jae     nul_out
        mov     al,bl                   ; no such capital here: itself
nul_out:
        pop     ebx
        ret

;=====================================================================
; fF1_cpuni - 21h/F1h AL=2Ch: what bytes 80h-FFh of the code page in use
;             are in Unicode.  EDI -> 256 bytes: the 128 UCS-2 words of
;             nls_uni, 80h's first.  -> EAX = the code page, EBX = the
;             country.  A DOS box's program too: ES:DI (VDM.INC's
;             vdm_subptr).
;
; THE TABLE A LONG NAME GOES THROUGH, so a program that turns names into
; Unicode itself - XARC writing a 7z or a zip, PMWRITE - makes the same
; characters the kernel does.  XARC read it out of COUNTRY.SYS for want
; of this, and missed it when COUNTRY= named a file somewhere else.
;=====================================================================
fF1_cpuni:
        mov     ecx,128 * 2
        call    cbuf_di
        jc      buf_deny
        mov     esi,OFFSET nls_uni
        mov     edi,[ebp+F_EDI]
        mov     ecx,128 * 2 / 4
        cld
        rep     movsd
        movzx   eax,word ptr [ctry_page]
        mov     [ebp+F_EAX],eax
        movzx   eax,word ptr [ctry_code]
        mov     [ebp+F_EBX],eax
        jmp     i21_ok

;---------------------------------------------------------------------
; nls_mapptr - EAX = the far address a 16-bit program calls to have AL
;              upper-cased: the twelve bytes at GNLS_CASEMAP.
;---------------------------------------------------------------------
nls_mapptr:
        movzx   eax,word ptr ds:[vdm_lolseg]
        shl     eax,16
        mov     ax,GNLS_CASEMAP
        ret

;=====================================================================
; COUNTRY=code[,[page][,file]] - CONFIG.SYS, as MS-DOS takes it.
;
;   COUNTRY=049             Germany, in the first code page the file
;                           has for Germany
;   COUNTRY=049,850         ...in code page 850
;   COUNTRY=049,,C:\DOS\COUNTRY.SYS     ...out of that file
;
; With no file named it is COUNTRY.SYS beside the interpreter, which is
; where the system's files are, or in the root of the drive the system
; started from.  38h, 6501h and CHCP go back to the same file for a
; country or a code page that is not the one in use.
;
; This sat with the statements that do nothing until there were tables
; to load, with a note saying a second country was a data problem and
; not a parsing one.  COUNTRY.SYS is the data.
;=====================================================================
cfg_country:
        call    cfg_num
        jc      cfg_badparm
        or      eax,eax
        jz      cfg_badparm
        mov     dword ptr [nls_ccode],eax
        mov     dword ptr [nls_cpage],0
        mov     byte ptr [nls_newpath],0
        call    cfg_blanks
        cmp     byte ptr [esi],0
        je      ccy_load
        cmp     byte ptr [esi],','
        jne     cfg_badparm
        inc     esi
        call    cfg_blanks
        cmp     byte ptr [esi],0
        je      ccy_load
        cmp     byte ptr [esi],','
        je      ccy_file
        call    cfg_num
        jc      cfg_badparm
        or      eax,eax
        jz      cfg_badparm
        mov     dword ptr [nls_cpage],eax
        call    cfg_blanks
        cmp     byte ptr [esi],0
        je      ccy_load
        cmp     byte ptr [esi],','
        jne     cfg_badparm
ccy_file:
        inc     esi
        call    cfg_blanks
        cmp     byte ptr [esi],0
        je      ccy_load
        mov     edi,OFFSET ctry_path
        xor     ecx,ecx
ccy_name:
        mov     al,[esi]
        cmp     ecx,CTRY_PATHMAX - 1
        jae     cfg_badparm             ; before anything is changed: the
        or      al,al                   ; name goes in below
        jz      ccy_named
        inc     esi
        inc     ecx
        jmp     ccy_name
ccy_named:
        push    esi                     ; the file in use until now, in
        push    ecx                     ; case this one will not do
        mov     esi,OFFSET ctry_path
        mov     edi,OFFSET nls_oldpath
        mov     ecx,CTRY_PATHMAX
        rep     movsb
        pop     ecx
        pop     esi
        mov     byte ptr [nls_newpath],1
        mov     edi,OFFSET ctry_path
        sub     esi,ecx
        inc     ecx                     ; and its zero
        rep     movsb

ccy_load:
        mov     eax,dword ptr [nls_ccode]
        mov     edx,dword ptr [nls_cpage]
        mov     cl,1
        call    nls_load
        jc      ccy_fail
        mov     ax,word ptr [ctry_page]         ; the page the system starts
        mov     word ptr [ctry_syspage],ax      ; in: 6601h's DX
        ret
ccy_fail:
        push    eax
        call    cfg_show_line
        pop     eax
        mov     esi,OFFSET msgCtryNoFile
        cmp     eax,NLE_NOFILE
        je      ccy_say
        mov     esi,OFFSET msgCtryBad
        cmp     eax,NLE_BAD
        je      ccy_say
        mov     esi,OFFSET msgCtryNoPair
ccy_say:
        call    dword ptr ds:[IOS_CONSTR]
        mov     esi,OFFSET ctry_path
        cmp     byte ptr [esi],'?'      ; no file was named: the name alone,
        jne     ccy_which               ; or the one sys_open found
        add     esi,3
        cmp     dword ptr [nls_err],NLE_NOFILE
        je      ccy_which
        mov     esi,OFFSET sys_path
ccy_which:
        call    dword ptr ds:[IOS_CONSTR]
        mov     esi,OFFSET msgCrLf
        call    dword ptr ds:[IOS_CONSTR]
        ; a file that would not do is not the one 38h and CHCP go
        ; back to: the one before it is
        cmp     byte ptr [nls_newpath],0
        je      ccy_out
        mov     esi,OFFSET nls_oldpath
        mov     edi,OFFSET ctry_path
        mov     ecx,CTRY_PATHMAX
        rep     movsb
ccy_out:
        ret

;=====================================================================
; kl_check - the record in kl_buf, ECX bytes of it: is it a layout the
;            keyboard driver can follow without looking where it steps?
;            CF if not.  Everything preserved.
;
; KEYB reads it out of a file and anybody can write a file, and the
; driver walks it from an interrupt: so every count is checked against
; the length here, once, and the driver checks nothing.
;=====================================================================
kl_check:
        pushad
        cmp     word ptr [kl_buf+KBL_SIG],KBL_MAGIC
        jne     klc_bad
        movzx   eax,byte ptr [kl_buf+KBL_NKEYS]
        cmp     eax,KBL_MAXKEYS
        ja      klc_bad
        movzx   edx,byte ptr [kl_buf+KBL_NDEAD]
        cmp     edx,KBL_MAXDEAD
        ja      klc_bad
        imul    ebx,eax,KBLK_LEN
        add     ebx,KBL_KEYS            ; EBX = where the dead keys start
        cmp     ebx,ecx
        ja      klc_bad

        ; a key that says one of its levels is a dead key names one
        ; there is
        mov     esi,OFFSET kl_buf + KBL_KEYS
klc_key:
        or      eax,eax
        jz      klc_dead
        mov     edi,3
klc_level:
        push    ecx
        mov     ecx,edi
        mov     ch,KBLK_DEAD
        shl     ch,cl
        test    byte ptr [esi+KBLK_FLAGS],ch
        pop     ecx
        jz      klc_notdead
        cmp     byte ptr [esi+KBLK_CHARS+edi],dl
        jae     klc_bad
klc_notdead:
        dec     edi
        jns     klc_level
        add     esi,KBLK_LEN
        dec     eax
        jmp     klc_key

        ; and each dead key's pairs end inside the record
klc_dead:
        or      edx,edx
        jz      klc_ok
        lea     eax,[ebx+2]
        cmp     eax,ecx
        ja      klc_bad
        movzx   eax,byte ptr [kl_buf+ebx+1]
        lea     ebx,[ebx+2+eax*2]
        cmp     ebx,ecx
        ja      klc_bad
        dec     edx
        jmp     klc_dead
klc_ok:
        popad
        clc
        ret
klc_bad:
        popad
        stc
        ret
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; Data
;=====================================================================
ctry_code   dw  CTRY_USA                ; the country in use,
ctry_page   dw  CTRY_CP437              ; its code page, which CHCP can
ctry_syspage dw CTRY_CP437              ; change, and the one it began with
ctry_yes    db  'Y'                     ; what 6523h takes for yes
ctry_no     db  'N'                     ; ...and for no
ctry_path   db  '?:\COUNTRY.SYS',0      ; the file COUNTRY= named; '?', none
            db  CTRY_PATHMAX - 15 dup(0)        ; yet, and nls_load looks for
                                                ; the name after it

nls_wcode   dd  0                       ; the pair nls_load is after
nls_wpage   dd  0
nls_ccode   dd  0                       ; ...and the one COUNTRY= named
nls_cpage   dd  0
nls_hnd     dd  0
nls_err     dd  0
nls_scode   dw  0                       ; the pair that was found
nls_spage   dw  0
nls_commit  db  0
nls_have    db  0                       ; NLH_*: which tables it had
nls_syes    db  0
nls_sno     db  0
nls_newpath db  0                       ; COUNTRY= named a file of its own
            db  0,0,0
nls_sunipos dd  0                       ; where the pair's UCS-2 table is

; what 80h-FFh are in UCS-2: the code page in use, and code page 437
NLS_437WORDS MACRO
            dw 0C7h,0FCh,0E9h,0E2h,0E4h,0E0h,0E5h,0E7h      ; 80h
            dw 0EAh,0EBh,0E8h,0EFh,0EEh,0ECh,0C4h,0C5h      ; 88h
            dw 0C9h,0E6h,0C6h,0F4h,0F6h,0F2h,0FBh,0F9h      ; 90h
            dw 0FFh,0D6h,0DCh,0A2h,0A3h,0A5h,20A7h,0192h    ; 98h
            dw 0E1h,0EDh,0F3h,0FAh,0F1h,0D1h,0AAh,0BAh      ; A0h
            dw 0BFh,2310h,0ACh,0BDh,0BCh,0A1h,0ABh,0BBh     ; A8h
            dw 2591h,2592h,2593h,2502h,2524h,2561h,2562h,2556h
            dw 2555h,2563h,2551h,2557h,255Dh,255Ch,255Bh,2510h
            dw 2514h,2534h,252Ch,251Ch,2500h,253Ch,255Eh,255Fh
            dw 255Ah,2554h,2569h,2566h,2560h,2550h,256Ch,2567h
            dw 2568h,2564h,2565h,2559h,2558h,2552h,2553h,256Bh
            dw 256Ah,2518h,250Ch,2588h,2584h,258Ch,2590h,2580h
            dw 03B1h,0DFh,0393h,03C0h,03A3h,03C3h,0B5h,03C4h ; E0h
            dw 03A6h,0398h,03A9h,03B4h,221Eh,03C6h,03B5h,2229h
            dw 2261h,0B1h,2265h,2264h,2320h,2321h,0F7h,2248h ; F0h
            dw 0B0h,2219h,0B7h,221Ah,207Fh,0B2h,25A0h,0A0h
            ENDM
nls_uni     LABEL WORD
            NLS_437WORDS
nls_uni437  LABEL WORD
            NLS_437WORDS

msgCtryNoFile   db  'COUNTRY=: cannot open ',0
msgCtryBad      db  'COUNTRY=: not a country information file: ',0
msgCtryNoPair   db  'COUNTRY=: no such country code or code page in ',0

; Below the arena and not in the file - see KBSS_BASE in PMDOS.INC.
_DDATA    ENDS
_KBSS   SEGMENT
IF ($ - kbss_start) AND 3
        .ERR    nls_buf in _KBSS is not on a dword
ENDIF
nls_buf     db  512 dup(?)              ; a piece of COUNTRY.SYS
nls_sinfo   db  CTRY_SIZE dup(?)        ; what a pair had: 38h's block,
            db  2 dup(?)
nls_sup     db  128 dup(?)              ; the capitals of 80h-FFh,
nls_scol    db  256 dup(?)              ; and a weight a character
nls_oldpath db  CTRY_PATHMAX dup(?)     ; ctry_path, while COUNTRY= tries
                                        ; another
kl_buf      db  KBL_MAX dup(?)          ; KEYB's layout, which the keyboard
                                        ; driver reads where it lies
IF ($ - kbss_start) AND 3
        .ERR    what follows kl_buf in _KBSS is not on a dword
ENDIF
_KBSS   ENDS
_DDATA    SEGMENT
_DDATA  ENDS
_DOS    SEGMENT
