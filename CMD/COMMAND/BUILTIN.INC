;=====================================================================
; BUILTIN.INC - the internal commands that are one DOS call or a few:
; everything but the batch language (BATFILE.INC), DIR (LISTDIR.INC)
; and COPY (FILECOPY.INC).  Each is entered with SI -> its arguments,
; which start right after the command's name.
;=====================================================================

;---------------------------------------------------------------------
; on_off - SI -> the arguments of BREAK, VERIFY or ECHO.
;          CF clear: AL = 1 for ON, 0 for OFF, and nothing after it.
;          CF set:   AL = 0 if there was nothing at all, 1 otherwise.
;---------------------------------------------------------------------
on_off:
        call    skip_dl
        cmp     byte ptr [si],0
        je      oo2_none
        mov     di,OFFSET w_on
        call    word_is
        mov     al,1
        je      oo2_end
        mov     di,OFFSET w_off
        call    word_is
        mov     al,0
        je      oo2_end
oo2_other:
        mov     al,1
        stc
        ret
oo2_none:
        xor     al,al
        stc
        ret
oo2_end:
        push    ax
        call    skip_dl
        cmp     byte ptr [si],0
        pop     ax
        jne     oo2_other
        clc
        ret

; put_onoff - "on" or "off" for AL, and the line ends
put_onoff:
        mov     si,OFFSET w_onlc
        or      al,al
        jnz     pof_say
        mov     si,OFFSET w_offlc
pof_say:
        call    puts
        jmp     crlf

;---------------------------------------------------------------------
; BREAK [ON|OFF]  and  VERIFY [ON|OFF]
;---------------------------------------------------------------------
cmd_break:
        call    on_off
        jc      cbk_show
        mov     dl,al
        mov     ax,3301h
        int     21h
        ret
cbk_show:
        or      al,al
        jnz     onoff_err
        mov     ax,3300h
        int     21h
        mov     si,OFFSET msg_breakis
        call    puts
        mov     al,dl
        jmp     put_onoff
onoff_err:
        mov     si,OFFSET msg_onoff
        jmp     puts_err

cmd_verify:
        call    on_off
        jc      cvf_show
        xor     dl,dl
        mov     ah,2Eh
        int     21h
        ret
cvf_show:
        or      al,al
        jnz     onoff_err
        mov     ah,54h
        int     21h
        push    ax
        mov     si,OFFSET msg_verifyis
        call    puts
        pop     ax
        jmp     put_onoff

;---------------------------------------------------------------------
; ECHO [ON|OFF|message]
;
; The character after ECHO is a separator and is thrown away - exactly
; one of them, which is DOS's rule and the reason "ECHO." prints an
; empty line and "ECHO   x" keeps two of its three blanks.
;---------------------------------------------------------------------
cmd_echo:
        push    si
        call    on_off
        pop     si
        jc      ce2_text
        mov     [echo_on],al
        ret
ce2_text:
        or      al,al
        jnz     ce2_print
        ; nothing but blanks: the state
        mov     si,OFFSET msg_echois
        call    puts
        mov     al,[echo_on]
        jmp     put_onoff
ce2_print:
        cmp     byte ptr [si],0
        je      ce2_line
        inc     si
ce2_line:
        call    puts                    ; (a printer that is off: out_w)
        jmp     crlf

;---------------------------------------------------------------------
; REM - nothing.  (It was echoed already, if echoing was on.)
;---------------------------------------------------------------------
cmd_rem:
        ret

;---------------------------------------------------------------------
; PAUSE
;
; The words end their line before the key is waited for, and one more
; line end follows the key, as MS-DOS 6.22's PAUSE does (measured
; 2026-12-13: "Press any key to continue . . ." CR LF, the cursor in
; column 0 of the next line while it waits, CR LF after).  DIR /P's
; question is the same (del2_rows).  The words had a blank after them,
; the cursor waited there, and one line end followed.
;---------------------------------------------------------------------
cmd_pause:
        mov     si,OFFSET msg_pause
        call    puts
        call    get_key
        jmp     crlf

;---------------------------------------------------------------------
; EXIT
;---------------------------------------------------------------------
cmd_exit:
        jmp     exit_shell

;---------------------------------------------------------------------
; CD [path]  /  CHDIR [path]  /  CD X:
;---------------------------------------------------------------------
cmd_cd:
        call    one_arg                 ; one name and no switch, or said
        jc      cd_out
        or      cx,cx
        jnz     cd_arg
        xor     dl,dl                   ; the current drive's
        jmp     short cd_show
cd_arg:
        ; "X:" and nothing else asks, rather than tells
        cmp     byte ptr [arg1+1],':'
        jne     cd_set
        cmp     byte ptr [arg1+2],0
        jne     cd_set
        mov     dl,[arg1]
        call    upcase_dl
        sub     dl,'A' - 1
        jmp     short cd_show
cd_set:
        mov     dx,OFFSET arg1
        mov     al,[ga_quoted]          ; CD "M,N": 713Bh (lfn_chdir)
        call    lfn_chdir
        jnc     cd_out
        mov     si,OFFSET arg1
        call    fail_note               ; a network server that is gone
        jc      cd_out
        call    drive_gone              ; "CD Q:\X": the drive, as 6.22 says
        mov     si,OFFSET msg_baddrv    ; (measured 2026-12-13); it was
        jc      cd_say                  ; "Invalid directory"
        mov     si,OFFSET msg_baddir
cd_say:
        call    puts_err
cd_out:
        ret

; cd_show - DL = the drive (0 = current): print its current directory
cd_show:
        mov     al,dl
        or      al,al
        jnz     cds_drv
        mov     ah,19h
        int     21h
        inc     al
cds_drv:
        mov     [cd_drv],al
        mov     dl,al
        mov     si,OFFSET pm_cwd
        mov     ah,47h
        int     21h
        jc      cds_bad
        mov     al,[cd_drv]
        add     al,'A' - 1
        call    putc
        mov     al,':'
        call    putc
        mov     al,'\'
        call    putc
        mov     si,OFFSET pm_cwd
        call    puts
        jmp     crlf
cds_bad:
        mov     si,OFFSET msg_baddrv
        jmp     puts_err

upcase_dl:
        xchg    al,dl
        call    upcase
        xchg    al,dl
        ret

;---------------------------------------------------------------------
; MD path / MKDIR path    and    RD path / RMDIR path
;
; As MS-DOS 6.22 answers them (measured 2026-12-13): a drive that is not
; there is "Invalid drive specification", MD of a directory that is
; there "Directory already exists" (of a file, or of a root, still
; "Unable to create directory"), and RD of the current directory
; "Attempt to remove current directory - " and the name as it was typed.
; All three were the command's one message before.
;---------------------------------------------------------------------
cmd_md:
        call    one_arg                 ; one name and no switch, or said
        jc      md_out
        or      cx,cx
        jz      need_arg
        mov     dx,OFFSET arg1
        mov     al,[ga_quoted]          ; MD "M,N": 7139h (lfn_mkdir)
        call    lfn_mkdir
        jnc     md_out
        mov     si,OFFSET arg1          ; answered Fail: "Fail on INT 24 -
        call    fail_note               ; A:\X", as 6.22 names it
        jc      md_out
        call    drive_gone
        jc      md_drive
        call    is_dirname              ; (SI -> arg1)
        mov     si,OFFSET msg_mdexists
        jnc     md_say
        mov     si,OFFSET msg_mdfail
md_say:
        jmp     puts_err
md_drive:
        jmp     say_baddrv
md_out:
        ret

cmd_rd:
        call    one_arg
        jc      rd_out
        or      cx,cx
        jz      need_arg
        mov     dx,OFFSET arg1
        mov     al,[ga_quoted]          ; RD "M,N": 713Ah (lfn_rmdir)
        call    lfn_rmdir
        jnc     rd_out
        mov     si,OFFSET arg1
        call    fail_note               ; a network server that is gone
        jc      rd_out
        call    drive_gone
        jc      md_drive
        cmp     ax,16                   ; (AX kept)
        jne     rd_other
        ; 16 IS THE ROOT'S AND A PATTERN'S ANSWER TOO, which 6.22 answers
        ; with its usual words ("RD C:\", measured 2026-12-13): the
        ; current directory is said only when the name is that directory
        ; (60h of both the same, and not a root)
        mov     di,OFFSET arg2
        mov     ah,60h
        int     21h
        jc      rd_other
        cmp     byte ptr [arg2+3],0
        je      rd_other
        mov     al,[arg2]
        mov     [arg3],al
        mov     word ptr [arg3+1],'.:'  ; "X:."
        mov     byte ptr [arg3+3],0
        mov     si,OFFSET arg3
        mov     di,OFFSET arg4
        mov     ah,60h
        int     21h
        jc      rd_other
        mov     si,OFFSET arg2
        mov     di,OFFSET arg4
        call    stricmp
        jne     rd_other
        mov     si,OFFSET msg_rdcur
        mov     di,OFFSET arg1
        jmp     err_named
rd_other:
        mov     si,OFFSET msg_rdfail
        call    puts_err
rd_out:
        ret

; say_baddrv - "Invalid drive specification" on standard error
say_baddrv:
        mov     si,OFFSET msg_baddrv
        jmp     puts_err

; is_dirname - CF clear when the name at SI (no pattern in it) is an
;              entry that is a directory.  A root is no entry, and 4Eh
;              does not find one.  The DTA is ours (set_dta).  AX, CX, DX
;              are lost.
is_dirname:
        call    has_wild
        jc      idn_out
        call    set_dta
        mov     dx,si
        mov     cx,10h
        mov     ah,4Eh
        int     21h
        jc      idn_out
        test    byte ptr [dta + 15h],10h
        jnz     idn_out                 ; (CF clear from TEST)
        stc
idn_out:
        ret

;---------------------------------------------------------------------
; one_arg - the arguments at SI as MS-DOS 6.22 takes those of CD, MD,
;           RD, TYPE, TRUENAME and CTTY: one name at most, and no switch.
;           The name goes to arg1, CX = its length (0: none) and
;           [ga_quoted] is its own.  CF, with the message said, for a
;           switch ("Invalid switch -  /X") or a second name ("Too many
;           parameters - Y") wherever either stands (measured 2026-12-13).
;           Until then CD, MD and RD took the first word and left the
;           rest unread, and TYPE A.TXT B.TXT typed A.TXT.
;---------------------------------------------------------------------
one_arg:
        mov     di,OFFSET arg1
        call    get_arg
        jcxz    oa_none
        mov     di,OFFSET arg1
        call    arg_is_sw
        je      oa_bad
        push    cx
        mov     al,[ga_quoted]
        push    ax
        mov     di,OFFSET arg3          ; a second one?
        call    get_arg
        pop     ax                      ; AL = the first one's [ga_quoted]
        jcxz    oa_one
        pop     cx
        mov     di,OFFSET arg3
oa_bad:
        mov     si,OFFSET msg_badsw
        call    arg_is_sw
        je      oa_say
        mov     si,OFFSET msg_toomany
oa_say:
        call    parse_err
        stc
        ret
oa_one:
        mov     [ga_quoted],al
        pop     cx
oa_none:
        clc
        ret

; arg_is_sw - ZF when the word get_arg just put at DI is a switch: it
;             starts with '/' and was not quoted.  Registers kept.
arg_is_sw:
        cmp     byte ptr [ga_quoted],0
        jne     ais_out                 ; (NZ)
        cmp     byte ptr [di],'/'
ais_out:
        ret

need_arg:
        mov     si,OFFSET msg_reqparm
        jmp     puts_err

;---------------------------------------------------------------------
; CLS
;
; Through the BIOS when standard output is the screen, in the colour
; already under the cursor; as ESC [2J when it is anything else, which
; is what DOS sent - a file or a terminal gets a clear-screen it can
; act on, and nobody gets a BIOS call they cannot see.
;
; AND AS ESC [2J WHEN ANSI.SYS SAYS IT IS THERE (INT 2Fh AX=1A00h, AL =
; FFh), which is MS-DOS's first test (tcmd2a.asm): the screen then
; clears in the colours ANSI.SYS was told to use, as a prompt that set
; them expects.
;---------------------------------------------------------------------
cmd_cls:
        call    skip_dl                 ; "CLS /X" is "Invalid switch", with
        cmp     byte ptr [si],'/'       ; nothing after it, and no clearing;
        jne     cls_go                  ; "CLS X" clears - MS-DOS 6.22's
        mov     si,OFFSET msg_badsw     ; answers (measured 2026-12-13)
        jmp     err_line
cls_go:
        mov     ax,1A00h
        int     2Fh
        cmp     al,0FFh
        je      cls_esc
        mov     ax,4400h
        mov     bx,1
        int     21h
        jc      cls_esc
        test    dl,80h                  ; a device...
        jz      cls_esc
        test    dl,10h                  ; ...that is the screen: bit 4, as
        jz      cls_esc                 ; MS-DOS's CLS asks (devid_SPECIAL).
                                        ; Not the console bits, which CTTY
                                        ; gives a terminal on COM1 as well -
                                        ; whose screen ESC [2J clears
        mov     ah,0Fh
        int     10h                     ; AH = columns, BH = page
        mov     [cls_cols],ah
        mov     ah,08h
        int     10h                     ; AH = the attribute here
        mov     bh,ah
        push    es
        mov     ax,40h
        mov     es,ax
        mov     dh,es:[84h]             ; rows - 1, if the BIOS keeps it
        pop     es
        or      dh,dh
        jnz     cls_rows
        mov     dh,24
cls_rows:
        mov     dl,[cls_cols]
        dec     dl
        xor     cx,cx
        mov     ax,0600h
        int     10h
        mov     ah,0Fh
        int     10h
        xor     dx,dx
        mov     ah,02h
        int     10h
        ret
cls_esc:
        mov     si,OFFSET str_cls
        jmp     puts

;---------------------------------------------------------------------
; CTTY device
;
; As MS-DOS's (tcmd2b.asm): a CR LF to the device first, which has to
; go, then 4401h with bits 0 and 1 - the device is the console's input
; and output, and the kernel reads a line from it through 3Fh as from
; the keyboard, edited and echoed.
;---------------------------------------------------------------------
cmd_ctty:
        ; NO DEVICE is "Invalid device" on standard output, as MS-DOS
        ; 6.22's CTTY answers a bare CTTY (measured 2026-12-13); it was
        ; "Required parameter missing".  A second name is "Too many
        ; parameters" here; 6.22 says "Parse Error 1051" to it.
        call    one_arg
        jc      ctty_out
        jcxz    ctty_bad
        mov     dx,OFFSET arg1
        mov     ax,3D02h
        int     21h
        jc      ctty_bad
        mov     bx,ax
        mov     ax,4400h
        int     21h
        jc      ctty_close
        test    dl,80h
        jz      ctty_close              ; a file is not a terminal
        push    dx
        mov     dx,OFFSET str_crlf
        mov     cx,2
        mov     ah,40h
        int     21h
        pop     dx
        jc      ctty_close
        xor     dh,dh
        or      dl,3                    ; the console's input and output
        mov     ax,4401h
        int     21h
        xor     cx,cx
ctty_dup:
        mov     ah,46h
        int     21h
        inc     cx
        cmp     cx,3
        jb      ctty_dup
        mov     ah,3Eh
        int     21h
        ret
ctty_close:
        mov     ah,3Eh
        int     21h
ctty_bad:
        mov     si,OFFSET msg_baddev    ; standard output: MS-DOS 6.22's
        jmp     puts                    ; CTTY writes it there (measured
                                        ; 2026-12-12, KBIG)
ctty_out:
        ret

;---------------------------------------------------------------------
; SET [name=[value]]
;
; The name goes to upper case and the value does not, trailing blanks
; and all - DOS kept them, and batch files have depended on both.
;---------------------------------------------------------------------
cmd_set:
        call    skip_bl
        cmp     byte ptr [si],0
        je      set_list
        mov     di,OFFSET set_buf
        xor     cx,cx
set_name:
        lodsb
        or      al,al
        jz      set_syntax
        cmp     al,'='
        je      set_value
        call    upcase
        stosb
        inc     cx
        cmp     cx,PATH_MAX - 1
        jb      set_name
        jmp     short set_syntax
set_value:
        or      cx,cx
        jz      set_syntax              ; "SET =x"
        stosb                           ; the '='
set_vcp:
        lodsb
        stosb
        or      al,al
        jz      set_do
        cmp     di,OFFSET set_buf + LINE_MAX + PATH_MAX
        jb      set_vcp
        mov     byte ptr [di],0
set_do:
        mov     si,OFFSET set_buf
        jmp     env_set
set_syntax:
        mov     si,OFFSET msg_syntax
        jmp     puts_err

set_list:
        push    ds
        mov     ds,cs:[env_seg]
        xor     si,si
sl2_loop:
        cmp     byte ptr [si],0
        je      sl2_done
        call    strlen
        call    puts_n
        add     si,cx
        inc     si
        push    ds
        push    cs
        pop     ds
        call    crlf
        pop     ds
        jmp     sl2_loop
sl2_done:
        pop     ds
        ret

;---------------------------------------------------------------------
; PATH [[;] | dirs]
;---------------------------------------------------------------------
cmd_path:
        call    skip_bl
        cmp     byte ptr [si],'='
        jne     pth_1
        inc     si
        call    skip_bl
pth_1:
        cmp     byte ptr [si],0
        je      pth_show
        cmp     byte ptr [si],';'
        jne     pth_set
        push    si
        inc     si
        call    skip_bl
        cmp     byte ptr [si],0
        pop     si
        jne     pth_set
        mov     si,OFFSET name_path     ; "PATH ;": none at all
        jmp     env_del
pth_set:
        mov     di,OFFSET set_buf
        push    si
        mov     si,OFFSET lit_pathe     ; "PATH="
        call    strcpy
        pop     si
pth_cp:
        lodsb
        call    upcase                  ; DOS gave PATH in capitals
        mov     [di],al
        or      al,al
        jz      pth_trim
        inc     di
        cmp     di,OFFSET set_buf + LINE_MAX + PATH_MAX
        jb      pth_cp
        mov     byte ptr [di],0
pth_trim:
        cmp     di,OFFSET set_buf + 5
        jbe     pth_go
        cmp     byte ptr [di-1],' '
        jne     pth_go
        dec     di
        mov     byte ptr [di],0
        jmp     pth_trim
pth_go:
        mov     si,OFFSET set_buf
        jmp     env_set
pth_show:
        push    es
        mov     si,OFFSET name_path
        call    env_find
        jc      pth_none
        cmp     byte ptr es:[bx],0
        je      pth_none
        mov     si,OFFSET lit_pathe
        call    puts
        push    ds
        push    es
        pop     ds
        mov     si,bx
        call    puts
        pop     ds
        pop     es
        jmp     crlf
pth_none:
        pop     es
        mov     si,OFFSET msg_nopath
        call    puts
        jmp     crlf                    ; DOS 6.22 left a blank line here

;---------------------------------------------------------------------
; PROMPT [text]
;---------------------------------------------------------------------
cmd_prompt:
        call    skip_bl
        cmp     byte ptr [si],'='
        jne     prm_1
        inc     si
        call    skip_bl
prm_1:
        cmp     byte ptr [si],0
        jne     prm_set
        mov     si,OFFSET name_prompt
        jmp     env_del
prm_set:
        mov     di,OFFSET set_buf
        push    si
        mov     si,OFFSET lit_prompte   ; "PROMPT="
        call    strcpy
        pop     si
        call    strcpy
        mov     si,OFFSET set_buf
        jmp     env_set

;---------------------------------------------------------------------
; VER
;
; On PM-DOS the kernel is asked (21h/F1h AL=0) and its version is what
; is printed, as CMD.EXE prints it: the system's version, not a claim
; about this file.  Anywhere else - RMDOS under Windows, or a real DOS
; this was copied to - it says what it is and what it is running on.
; F1h is only asked when 30h's OEM byte says PM-DOS, because on
; another DOS an unknown function is not an error and leaves BX alone.
;
; NOTHING AFTER IT BUT /R, as MS-DOS 6.22's VER takes it (measured
; 2026-12-13): "VER X" is "Too many parameters -  X" and "VER /X"
; "Invalid switch -  /X".  6.22's /R adds its revision letter and
; whether DOS is in low memory or the HMA; PM-DOS has neither, and /R
; gives the version alone.  Anything after VER was ignored before.
;---------------------------------------------------------------------
cmd_ver:
        mov     di,OFFSET arg3
        call    get_arg
        jcxz    cv_show
        mov     di,OFFSET arg3
        call    arg_is_sw
        jne     cv_many
        mov     al,[arg3+1]
        call    upcase
        cmp     al,'R'
        jne     cv_badsw
        cmp     byte ptr [arg3+2],0
        je      cmd_ver
cv_badsw:
        mov     si,OFFSET msg_badsw
        jmp     parse_err
cv_many:
        mov     si,OFFSET msg_toomany
        jmp     parse_err
cv_show:
        call    crlf
        call    put_version
        call    crlf
        jmp     crlf

put_version:
        mov     ah,30h
        int     21h
        mov     [ver_dos],ax
        cmp     bh,03h                  ; PMDOS_OEM
        jne     pv_other
        mov     bx,0FFFFh
        mov     ax,0F100h
        int     21h
        jc      pv_other
        cmp     bx,0FFFFh
        je      pv_other
        push    bx
        mov     si,OFFSET msg_pmver
        call    puts
        pop     bx
        movzx   eax,bh
        call    put_dec
        mov     al,'.'
        call    putc
        mov     al,bl
        jmp     put_2d
pv_other:
        mov     si,OFFSET msg_c16ver
        call    puts
        mov     eax,PMDOS_MAJOR
        call    put_dec
        mov     al,'.'
        call    putc
        mov     al,PMDOS_MINOR
        call    put_2d
        mov     si,OFFSET msg_runson
        call    puts
        movzx   eax,byte ptr [ver_dos]
        call    put_dec
        mov     al,'.'
        call    putc
        mov     al,byte ptr [ver_dos+1]
        jmp     put_2d

;---------------------------------------------------------------------
; VOL [X:]
;
; As MS-DOS 6.22 answers (measured 2026-12-13): "VOL X" is "Parameter
; format not correct -  X", "VOL Q:" with no Q: "Invalid drive
; specification" (this showed a volume with no label), "VOL C: C:" "Too
; many parameters - C:", "VOL /X" "Invalid switch -  /X".
;---------------------------------------------------------------------
cmd_vol:
        xor     dl,dl
        mov     di,OFFSET arg1
        call    get_arg
        jcxz    vol_go
        mov     di,OFFSET arg1
        call    arg_is_sw
        je      vol_badsw
        cmp     cx,2
        jne     vol_fmt
        cmp     byte ptr [arg1+1],':'
        jne     vol_fmt
        mov     di,OFFSET arg3
        call    get_arg
        jcxz    vol_drive
        mov     di,OFFSET arg3
        call    arg_is_sw
        je      vol_badsw
        mov     si,OFFSET msg_toomany
        jmp     parse_err
vol_drive:
        ; A DRIVE THAT IS NOT THERE: 4409h asks the drive table, not the
        ; disk, so A: with no diskette is asked about once, by the label's
        ; find, and has "no label", as on MS-DOS 6.22 (measured
        ; 2026-12-24, SH61 m622V7; AFTER-REVIEW item 61 KD34).  47h asked
        ; there and failed (drive_gone): "Invalid drive specification".
        mov     dl,[arg1]
        call    upcase_dl
        sub     dl,'A' - 1
        mov     bl,dl
        push    dx
        mov     ax,4409h
        int     21h
        pop     dx
        jnc     vol_go
        jmp     say_baddrv
vol_go:
        call    crlf
        jmp     vol_header              ; LISTDIR.INC
vol_fmt:
        mov     si,OFFSET msg_badfmt
        jmp     parse_err
vol_badsw:
        mov     si,OFFSET msg_badsw
        jmp     parse_err

;---------------------------------------------------------------------
; TYPE file
;
; To the first ^Z, which is where DOS's TYPE stopped: it is an ASCII
; command, and the ^Z is the end of an ASCII file.
;---------------------------------------------------------------------
cmd_type:
        call    one_arg                 ; one name and no switch, or said
        jc      type_nfout
        or      cx,cx
        jz      type_need
        mov     si,OFFSET arg1
        call    has_wild
        jc      type_nfname
        mov     dx,OFFSET arg1
        mov     ax,3D00h
        int     21h
        jc      type_nf
        mov     [h_src],ax
        mov     bx,800h                 ; 32K, or whatever there is
        call    work_big
        jc      type_close
type_rd:
        mov     bx,[h_src]
        mov     cx,[work_len]
        push    ds
        mov     ds,cs:[work_seg]
        xor     dx,dx
        mov     ah,3Fh
        int     21h
        pop     ds
        jc      type_done
        or      ax,ax
        jz      type_done
        mov     cx,ax
        ; to the ^Z, if there is one in this piece
        push    es
        mov     es,[work_seg]
        xor     di,di
        mov     al,1Ah
        mov     bx,cx
        repne   scasb
        pop     es
        jne     type_whole
        mov     cx,di
        dec     cx                      ; up to, not including, the ^Z
        mov     byte ptr [type_eof],1
        jmp     short type_wr
type_whole:
        mov     cx,bx
        mov     byte ptr [type_eof],0
type_wr:
        push    ds
        mov     ds,cs:[work_seg]
        xor     dx,dx
        mov     bx,1
        mov     ah,40h
        int     21h
        pop     ds
        cmp     byte ptr [type_eof],0
        je      type_rd
type_done:
        call    work_free
type_close:
        mov     bx,[h_src]
        mov     ah,3Eh
        int     21h
        mov     word ptr [h_src],-1
        ret
type_need:
        jmp     need_arg
type_nf:
        ; "File not found - NAME", in capitals, as MS-DOS 6.22's TYPE
        ; says it (measured 2026-12-08: "TYPE sub\nosuch.txt" is "File not
        ; found - SUB\NOSUCH.TXT").  The name was left out.  A network
        ; server that is gone (59h 54) is said as that (fail_note).  A
        ; directory that is not there is "Path not found - NAME", as 6.22
        ; says "TYPE C:\NODIR\X.TXT" (KBIG, measured 2026-12-12).
        ;
        ; AS 6.22 GOES ON (measured 2026-12-13): a drive that is not there
        ; is "Invalid drive specification", a directory "Access denied  -
        ; T" (6.22's message has a blank of its own), and a pattern
        ; "Invalid filename or file not found", with no name.  Until then
        ; all three were "File not found - NAME".
        mov     si,OFFSET arg1
        call    fail_note
        jc      type_nfout
        call    drive_gone
        jnc     type_drvok
        jmp     say_baddrv
type_drvok:
        mov     bx,OFFSET msg_pnf2
        cmp     ax,3                    ; AX = the open's error (kept)
        je      type_nfsay
        mov     bx,OFFSET msg_denied
        cmp     ax,5
        je      type_nfsay
        mov     dx,si                   ; whatever the error, a directory
        mov     ax,4300h                ; is "Access denied"
        int     21h
        jc      type_nffile
        test    cl,10h
        jnz     type_nfsay
type_nffile:
        mov     bx,OFFSET msg_fnf2
type_nfsay:
        mov     si,bx
        call    puts_err
        mov     si,OFFSET msg_faildash
        call    puts_err
        mov     si,OFFSET arg1
type_nfch:
        lodsb
        or      al,al
        jz      type_nfend
        call    upcase
        call    putc_err
        jmp     type_nfch
type_nfend:
        jmp     crlf_err
type_nfname:                            ; (a pattern: no call was made)
        mov     si,OFFSET msg_badfname
        jmp     puts_err
type_nfout:
        ret

;---------------------------------------------------------------------
; work_big - a work block of up to BX paragraphs, or the largest there
;            is if that is less (but at least 32).  [work_len] = its
;            size in bytes, rounded down to 512 so a read never
;            straddles a sector for no reason.
;---------------------------------------------------------------------
work_big:
        push    ax
        push    bx
        call    work_free
        mov     ah,48h
        int     21h
        jnc     wb_got
        cmp     bx,32
        jb      wb_fail
        mov     ah,48h
        int     21h
        jc      wb_fail
wb_got:
        mov     [work_seg],ax
        cmp     bx,0FFFh
        jbe     wb_len
        mov     bx,0FFFh
wb_len:
        shl     bx,4
        and     bx,0FE00h
        mov     [work_len],bx
        pop     bx
        pop     ax
        clc
        ret
wb_fail:
        mov     si,OFFSET msg_nomem
        call    puts_err
        pop     bx
        pop     ax
        stc
        ret

;---------------------------------------------------------------------
; TRUENAME [path]
;
; As MS-DOS 6.22's (measured 2026-12-13): the name follows a blank line,
; a drive that is not there is "Invalid drive specification", and one
; name at most, with no switch (one_arg).  The name had no blank line
; before it, "TRUENAME A.TXT B.TXT" named A.TXT and "TRUENAME /X" C:\X.
;---------------------------------------------------------------------
cmd_truename:
        call    one_arg
        jc      tn_out
        or      cx,cx
        jnz     tn_go
        mov     word ptr [arg1],'.'     ; no argument: where we are
tn_go:
        mov     si,OFFSET arg1
        call    drive_gone
        jc      tn_baddrv
        mov     di,OFFSET arg2
        mov     ah,60h
        int     21h
        jc      tn_bad
        call    crlf
        mov     si,OFFSET arg2
        call    puts
        jmp     crlf
tn_bad:
        mov     si,OFFSET msg_badpath
        jmp     puts_err
tn_baddrv:
        jmp     say_baddrv
tn_out:
        ret

;---------------------------------------------------------------------
; CHCP [nnn]
;
; As MS-DOS 6.22's CHCP with NLSFUNC loaded (measured 2026-12-13), the
; code pages being PM-DOS's own: one number from 100 to 999, said
; wrong with the text it stands in - "Invalid switch -  /X", "Parameter
; format not correct -  ABC", "Parameter value not in allowed range -
; 1000", "Too many parameters - 850" - and a number in range that the
; DOS will not take "Invalid code page".  Each word is judged before
; the next is read: "CHCP 1 2" is the range of "1".  Without NLSFUNC
; 6.22 says "NLSFUNC not installed" for every number in range; PM-DOS
; has the code pages built in and NLSFUNC is not there to be loaded,
; so that is never said.  Until then every one of these was "Invalid
; code page", and CHCP 0, CHCP 65536 and CHCP 437 850 said nothing.
; A page DOS takes that DISPLAY.SYS has not got (6602h, CF and 41h)
; is "Code page nnn not prepared for all devices", and is in use.
;---------------------------------------------------------------------
cmd_chcp:
        mov     di,OFFSET arg1
        call    get_arg
        jcxz    chcp_show
        call    arg_is_sw
        je      chcp_badsw
        push    si
        mov     si,OFFSET arg1
        xor     bx,bx                   ; the number, stopped at 1000
chn_loop:
        lodsb
        or      al,al
        jz      chn_end
        sub     al,'0'
        cmp     al,9
        ja      chn_fmt
        cmp     bx,1000
        jae     chn_loop                ; too big already: only digits matter
        imul    bx,bx,10
        movzx   ax,al
        add     bx,ax
        jmp     chn_loop
chn_fmt:
        pop     si
        mov     si,OFFSET msg_badfmt
        jmp     parse_err
chn_end:
        pop     si
        cmp     bx,100
        jb      chn_range
        cmp     bx,999
        ja      chn_range
        mov     di,OFFSET arg3          ; a second word?
        call    get_arg
        jcxz    chcp_set
        mov     si,OFFSET msg_toomany
        call    arg_is_sw
        jne     chn_say
chcp_badsw:
        mov     si,OFFSET msg_badsw
chn_say:
        jmp     parse_err
chn_range:
        mov     si,OFFSET msg_badrange
        jmp     parse_err
chcp_show:
        mov     ax,6601h
        int     21h
        jc      chcp_bad
        push    bx
        mov     si,OFFSET msg_codepage
        call    puts
        pop     ax
        movzx   eax,ax
        call    put_dec
        jmp     crlf
chcp_set:
        mov     ax,6602h
        int     21h
        jnc     chcp_out
        cmp     ax,41h
        jne     chcp_bad
        push    bx
        mov     si,OFFSET msg_cpnot
        call    puts_err
        pop     ax
        movzx   eax,ax
        push    word ptr [fn_sep]
        mov     byte ptr [fn_sep],0
        call    fmt_num                 ; -> SI, CX: the page's digits
        pop     word ptr [fn_sep]
        mov     dx,si
        mov     bx,2                    ; standard error, as puts_err
        mov     ah,40h
        int     21h
        mov     si,OFFSET msg_cpnotall
        jmp     short chcp_say
chcp_bad:
        mov     si,OFFSET msg_badcp
chcp_say:
        call    puts_err
chcp_out:
        ret

; get_num - a decimal number at SI into AX; CF if there are no digits
get_num:
        xor     ax,ax
        xor     cx,cx
gn_loop:
        mov     dl,[si]
        sub     dl,'0'
        cmp     dl,9
        ja      gn_end
        inc     si
        inc     cx
        push    dx
        mov     dx,10
        mul     dx
        pop     dx
        xor     dh,dh
        add     ax,dx
        jmp     gn_loop
gn_end:
        or      cx,cx
        jnz     gn_ok
        stc
        ret
gn_ok:
        clc
        ret

;---------------------------------------------------------------------
; LH [/L:...] [/S] program  /  LOADHIGH
;
; Upper memory first, conventional if it is full: link the UMBs in and
; ask for "first fit, high then low", run the program, and put both
; settings back.  /L and /S place a program in a chosen region; PM-DOS
; has one UMB pool, so they are accepted and do nothing more.
;
; AS MS-DOS 6.22'S LOADHIGH (measured 2026-12-13): /L's regions are
; numbers, each with a size after a ',' if it likes, and ';' between
; them - "/L:Z" and "/L:" are "A bad UMB number has been specified",
; "/L" and "/L:1,Z" "LoadHigh: Invalid argument", any other switch
; "Unrecognized switch".  The program is a file, found as any program
; is: a batch file is "Cannot Loadhigh batch file", and a name that
; is not a program - DIR among them - "File not found", after "Invalid
; drive specification" on standard output for a drive that is not
; there.  Until then the switches were not read, the rest of the line
; was run as a command - DIR listed, a batch file ran - and a program
; not found was "Bad command or file name".
;---------------------------------------------------------------------
cmd_lh:
        call    skip_dl
        cmp     byte ptr [si],'/'
        jne     lh_prog
        inc     si
        mov     al,[si]
        call    upcase
        inc     si
        cmp     al,'S'
        je      lh_swend
        cmp     al,'L'
        jne     lh_unrec
        cmp     byte ptr [si],':'
        jne     lh_inval
        inc     si
lh_region:
        call    lh_digits
        jc      lh_badumb
        cmp     byte ptr [si],','
        jne     lh_regend
        inc     si
        call    lh_digits
        jc      lh_inval
lh_regend:
        cmp     byte ptr [si],';'
        jne     lh_swend
        inc     si
        jmp     lh_region
lh_swend:
        mov     al,[si]                 ; the switch ends here, or it is
        or      al,al                   ; not one LOADHIGH has
        jz      cmd_lh
        cmp     al,'/'
        je      cmd_lh
        call    is_dl
        je      cmd_lh
lh_unrec:
        mov     si,OFFSET msg_lhsw
        jmp     puts_err
lh_inval:
        mov     si,OFFSET msg_lhinval
        jmp     puts_err
lh_badumb:
        mov     si,OFFSET msg_lhumb
        jmp     puts_err
lh_prog:
        cmp     byte ptr [si],0
        jne     lh_name
        jmp     need_arg
lh_name:
        mov     [verb_start],si
        call    get_verb
        mov     [args_ptr],si
        cmp     byte ptr [verb_quoted],0
        je      lh_drive
        cmp     byte ptr [verb_quoted],1
        jne     lh_nf
        mov     si,OFFSET verb_buf
        mov     cx,VERB_MAX
        xor     al,al
        call    q_short
lh_drive:
        mov     si,OFFSET verb_buf
        call    drive_gone
        jnc     lh_find
        mov     si,OFFSET msg_baddrv
        call    puts
        jmp     short lh_nf
lh_find:
        call    find_program
        jc      lh_nf
        cmp     byte ptr [prog_isbat],0
        je      lh_run
        mov     si,OFFSET msg_lhbat
        jmp     puts_err
lh_nf:
        mov     si,OFFSET msg_notfound
        jmp     puts_err
lh_run:
        mov     ax,5800h
        int     21h
        mov     [lh_strat],ax
        mov     ax,5802h
        int     21h
        mov     [lh_link],al
        mov     ax,5803h
        mov     bx,1
        int     21h
        mov     ax,5801h
        mov     bx,80h
        int     21h
        call    exec_program
        mov     ax,5801h
        mov     bx,[lh_strat]
        int     21h
        mov     ax,5803h
        movzx   bx,byte ptr [lh_link]
        int     21h
        ret

; lh_digits - SI past one or more digits; CF if there were none
lh_digits:
        mov     al,[si]
        sub     al,'0'
        cmp     al,9
        ja      lhd_none
lhd_more:
        inc     si
        mov     al,[si]
        sub     al,'0'
        cmp     al,9
        jbe     lhd_more
        clc
        ret
lhd_none:
        stc
        ret

;---------------------------------------------------------------------
; DATE [date]  and  TIME [time]
;---------------------------------------------------------------------
cmd_date:
        call    skip_dl
        cmp     byte ptr [si],0
        jne     date_try
        mov     si,OFFSET msg_curdate
        call    puts
        call    put_date_now
        call    crlf
date_ask:
        mov     si,OFFSET msg_newdate
        call    puts
        mov     si,[date_fmts]
        call    put_datefmt
        mov     si,OFFSET str_colsp
        call    puts
        call    read_short
        call    skip_dl
        cmp     byte ptr [si],0
        je      date_out
date_try:
        call    parse_date
        jnc     date_out
        mov     si,OFFSET msg_baddate   ; standard output, with the question
        call    puts                    ; after it, as MS-DOS 6.22 writes it
        jmp     date_ask                ; (measured 2026-12-12, KBIG), and
                                        ; a line end before it (measured
                                        ; 2026-12-13: "DATE 13-45-1999"
                                        ; is CR LF "Invalid date" CR LF;
                                        ; TIME's is the same)
date_out:
        ret

cmd_time:
        call    skip_dl
        cmp     byte ptr [si],0
        jne     time_try
        mov     si,OFFSET msg_curtime
        call    puts
        call    put_time_12
        call    crlf
time_ask:
        mov     si,OFFSET msg_newtime
        call    puts
        call    read_short
        call    skip_dl
        cmp     byte ptr [si],0
        je      time_out
time_try:
        call    parse_time
        jnc     time_out
        mov     si,OFFSET msg_badtime   ; standard output, as DATE's
        call    puts
        jmp     time_ask
time_out:
        ret

; read_short - DATE's and TIME's answer: a line of up to 127 characters
;              from the keyboard, and a line end after it; SI -> the
;              line, ASCIIZ.  127 IS MS-DOS 6.22'S ROOM, and each key
;              past it a BEL (measured 2026-12-23, S61 m622DL2; AFTER-
;              REVIEW item 61 S2).  It was 29: 29 blanks and a date lost
;              the date and kept the old one (S61 apDNC).
; read_raw   - DEL's question: up to 29, with no line end after it
;
; 0AH READS INTO bat_raw, which is bat_read's and nobody else's, and is
; spent once bat_read returns: these commands read no batch file.  The
; 34 bytes this had of its own are given back, so the longer answer
; costs the resident part nothing.
read_short:
        mov     al,LINE_MAX
        call    read_al
        jmp     crlf                    ; (SI kept)
read_raw:
        mov     al,30
read_al:
        mov     [bat_raw],al
        mov     byte ptr [bat_raw+1],0
        mov     dx,OFFSET bat_raw
        mov     ah,0Ah
        int     21h
        movzx   bx,byte ptr [bat_raw+1]
        mov     byte ptr [bat_raw+2+bx],0
        mov     si,OFFSET bat_raw+2
        ret

; put_datefmt - "mm-dd-yy" in the country's order, WITH HYPHENS WHATEVER
;               THE COUNTRY'S SEPARATOR, as MS-DOS 6.22 asks: "(dd-mm-yy)"
;               under COUNTRY=044 and 049, "(yy-mm-dd)" under 036, whose
;               dates have '/', '.' and '.' (measured 2026-12-23, SH61
;               m622N001-N049; AFTER-REVIEW item 61 S3).  It put the
;               country's separator there.
put_datefmt:
        mov     cx,3
pdf_loop:
        lodsw                           ; two letters
        push    ax
        call    putc
        pop     ax
        mov     al,ah
        call    putc
        dec     cx
        jz      pdf_out
        mov     al,'-'
        call    putc
        jmp     pdf_loop
pdf_out:
        ret

;---------------------------------------------------------------------
; put_date_now - "Fri 09-25-2026": the day and the date, in the
;                country's order, with a four-digit year.
; put_date     - CX year, DH month, DL day; [pd_year4] says how wide.
;---------------------------------------------------------------------
put_date_now:
        mov     ah,2Ah
        int     21h
        push    dx
        push    cx
        movzx   bx,al
        shl     bx,2
        lea     si,[day_names+bx]
        call    puts
        mov     al,' '
        call    putc
        pop     cx
        pop     dx
        mov     byte ptr [pd_year4],1
        ; fall into put_date
put_date:
        mov     [pd_y],cx
        mov     [pd_m],dh
        mov     [pd_d],dl
        mov     ax,[ctry_date]
        cmp     ax,1
        je      pd_dmy
        cmp     ax,2
        je      pd_ymd
        mov     al,[pd_m]               ; USA: m-d-y
        call    put_2d
        call    pd_sep
        mov     al,[pd_d]
        call    put_2d
        call    pd_sep
        jmp     pd_year
pd_dmy:
        mov     al,[pd_d]
        call    put_2d
        call    pd_sep
        mov     al,[pd_m]
        call    put_2d
        call    pd_sep
        jmp     pd_year
pd_ymd:
        call    pd_year
        call    pd_sep
        mov     al,[pd_m]
        call    put_2d
        call    pd_sep
        mov     al,[pd_d]
        jmp     put_2d
pd_sep:
        mov     al,[ctry_dsep]
        jmp     putc
pd_year:
        mov     ax,[pd_y]
        cmp     byte ptr [pd_year4],0
        je      pdy_2
        movzx   eax,ax
        jmp     put_dec
pdy_2:
        xor     dx,dx
        mov     bx,100
        div     bx
        mov     al,dl
        jmp     put_2d

;---------------------------------------------------------------------
; put_time_12 - " 4:39:05.77p" the way TIME shows it: twelve-hour with
;               a/p unless the country keeps a 24-hour clock, and then
;               THE HOUR IN THREE COLUMNS, "  9:04:59,94" and " 13:04:59,98",
;               as MS-DOS 6.22's TIME shows it under COUNTRY=044, 036, 046
;               and 049 (measured 2026-12-23, S61 m622THG, SH61 m622N044-
;               N049; AFTER-REVIEW item 61 S4).  It had two.
; put_time_now - "16:39:05.77", which is PROMPT's $T: 24-hour, the hour
;               in two columns, in every country (SH61 m622N001-N049).
;---------------------------------------------------------------------
pt_24:
        mov     al,' '
        call    putc
        jmp     short pt_any
put_time_12:
        mov     ah,2Ch
        int     21h
        mov     byte ptr [pt_ap],0
        cmp     byte ptr [ctry_24h],0
        jne     pt_24
        mov     byte ptr [pt_ap],'a'
        cmp     ch,12
        jb      pt_am
        mov     byte ptr [pt_ap],'p'
        sub     ch,12
pt_am:
        or      ch,ch
        jnz     pt_any
        mov     ch,12
        jmp     short pt_any
put_time_now:
        mov     ah,2Ch
        int     21h
        mov     byte ptr [pt_ap],0
pt_any:
        push    dx
        mov     al,ch
        cmp     al,10
        jae     pt_h2
        push    ax
        mov     al,' '
        call    putc
        pop     ax
        add     al,'0'
        call    putc
        jmp     short pt_m
pt_h2:
        call    put_2d
pt_m:
        mov     al,[ctry_tsep]
        call    putc
        mov     al,cl
        call    put_2d
        mov     al,[ctry_tsep]
        call    putc
        pop     dx
        mov     al,dh
        call    put_2d
        mov     al,[ctry_dec]
        call    putc
        mov     al,dl
        call    put_2d
        mov     al,[pt_ap]
        or      al,al
        jz      pt_out
        call    putc
pt_out:
        ret

;---------------------------------------------------------------------
; parse_date - SI -> a date in the country's order, with '-', '/' or
;              '.' (or the country's own) between the parts.  Set it.
;              CF if it is not one.  Two-digit years are 1980-2079.
;---------------------------------------------------------------------
parse_date:
        call    get_num
        jc      pdt_bad
        mov     [pdn_a],ax
        call    date_sep
        jc      pdt_bad
        call    get_num
        jc      pdt_bad
        mov     [pdn_b],ax
        call    date_sep
        jc      pdt_bad
        call    get_num
        jc      pdt_bad
        mov     [pdn_c],ax
        call    skip_dl
        cmp     byte ptr [si],0
        jne     pdt_bad
        ; in m, d, y
        mov     ax,[ctry_date]
        cmp     ax,1
        je      pdt_dmy
        cmp     ax,2
        je      pdt_ymd
        mov     dh,byte ptr [pdn_a]
        mov     dl,byte ptr [pdn_b]
        mov     cx,[pdn_c]
        jmp     short pdt_year
pdt_dmy:
        mov     dl,byte ptr [pdn_a]
        mov     dh,byte ptr [pdn_b]
        mov     cx,[pdn_c]
        jmp     short pdt_year
pdt_ymd:
        mov     cx,[pdn_a]
        mov     dh,byte ptr [pdn_b]
        mov     dl,byte ptr [pdn_c]
pdt_year:
        cmp     cx,100
        jae     pdt_set
        add     cx,1900
        cmp     cx,1980
        jae     pdt_set
        add     cx,100
pdt_set:
        mov     ah,2Bh
        int     21h
        or      al,al
        jnz     pdt_bad
        clc
        ret
pdt_bad:
        stc
        ret

date_sep:
        mov     al,[si]
        cmp     al,'-'
        je      ds_ok
        cmp     al,'/'
        je      ds_ok
        cmp     al,'.'
        je      ds_ok
        cmp     al,[ctry_dsep]
        je      ds_ok
        stc
        ret
ds_ok:
        inc     si
        clc
        ret

;---------------------------------------------------------------------
; parse_time - SI -> h[:m[:s[.cc]]][a|p].  Set it; CF if it is not one.
;
; A SEPARATOR WITH NOTHING AFTER IT IS A TIME, and what is missing is 0:
; MS-DOS 6.22 sets 9:00 for "9:" and 8:19 for "8:19:" in each of the 40
; countries of COUNTRY.DEF (measured 2026-12-24, SH61 m622T7001-T7421
; cases 15, 16, 25, 26), 11:00 for "11: ", 9:30 for "9:30:", 21:00 for
; "9:p" and 20:19 for "8:19:p" (m622T7B001; m622T7B049 the same but
; for the a or p, which a 24-hour country refuses).  AFTER-REVIEW item
; 61 SD50; they were "Invalid time" until then.  AN a OR p GOES STRAIGHT
; AFTER AN HOUR ALONE: 6.22 takes "10p" and says "Invalid time" for "9
; p" (m622T7B001, SD51), which set 21:00 here.  CMD.EXE's time_set does
; the same.
;---------------------------------------------------------------------
parse_time:
        call    get_num
        jc      ptm_bad
        mov     [ptn_h],ax
        xor     ax,ax                   ; no minutes, seconds or
        mov     [ptn_m],ax              ; hundredths yet
        mov     [ptn_s],ax
        mov     [ptn_c],ax
        call    time_sep
        jc      ptm_apat                ; the hour alone
        call    get_num
        jc      ptm_ap                  ; nothing after the separator
        mov     [ptn_m],ax
        call    time_sep
        jc      ptm_ap
        call    get_num
        jc      ptm_ap
        mov     [ptn_s],ax
        ; THE HUNDREDTHS FOLLOW '.' OR ',' IN EVERY COUNTRY, as MS-DOS
        ; 6.22's TIME takes "1:26:30,40" under 001 and 044 as under 049
        ; (measured 2026-12-24, SH61 m622T7001-T7421; AFTER-REVIEW item
        ; 61 SD39).  The country's decimal point was the other one until
        ; then; every country in COUNTRY.DEF has '.' or ','.  NOTHING
        ; AFTER THE POINT IS NO HUNDREDTHS: 6.22 sets 7:20:30.00 for
        ; "7:20:30." and "7:20:30," (m622T7001-T7421 cases 17 and 27),
        ; and "3:43:30," was taken here where ',' was no point.
        mov     al,[si]
        cmp     al,'.'
        je      ptm_cs
        cmp     al,','
        jne     ptm_ap
ptm_cs:
        inc     si
        call    get_num
        jc      ptm_ap
        mov     [ptn_c],ax
ptm_ap:
        call    skip_bl
ptm_apat:
        mov     al,[si]
        call    upcase
        cmp     al,'A'
        je      ptm_am
        cmp     al,'P'
        jne     ptm_end
        cmp     word ptr [ptn_h],12
        jae     ptm_skipm
        add     word ptr [ptn_h],12
        jmp     short ptm_skipm
ptm_am:
        cmp     word ptr [ptn_h],12
        jne     ptm_skipm
        mov     word ptr [ptn_h],0
ptm_skipm:
        ; NO a OR p WHERE THE COUNTRY KEEPS A 24-HOUR CLOCK: "1:02p" is
        ; "Invalid time" under COUNTRY=049 on MS-DOS 6.22 (measured
        ; 2026-12-23, S61 m622DTG; AFTER-REVIEW item 61 S5).  It set
        ; 13:02 here.
        cmp     byte ptr [ctry_24h],0
        jne     ptm_bad
        inc     si
        mov     al,[si]
        call    upcase
        cmp     al,'M'
        jne     ptm_end
        inc     si
ptm_end:
        call    skip_dl
        cmp     byte ptr [si],0
        jne     ptm_bad
        mov     ch,byte ptr [ptn_h]
        mov     cl,byte ptr [ptn_m]
        mov     dh,byte ptr [ptn_s]
        mov     dl,byte ptr [ptn_c]
        mov     ah,2Dh
        int     21h
        or      al,al
        jnz     ptm_bad
        clc
        ret
ptm_bad:
        stc
        ret

; time_sep - past the separator at SI and CF clear, or CF: ':' or '.' in
;            every country, as MS-DOS 6.22's TIME takes "13.06.00" and
;            "5.22.30" under 001 and 049 as under 039 (measured
;            2026-12-24, SH61 m622T001-T358, m622T7001-T7421 cases 19,
;            21, 22; AFTER-REVIEW item 61 SD21), or the country's own.
;            Only a '.' country took '.' here until then.
time_sep:
        mov     al,[si]
        cmp     al,':'
        je      ts_ok
        cmp     al,'.'
        je      ts_ok
        cmp     al,[ctry_tsep]
        je      ts_ok
        stc
        ret
ts_ok:
        inc     si
        clc
        ret

;---------------------------------------------------------------------
; DEL / ERASE filespec [/P]
;
; A directory means everything in it, as it did in DOS 6.22, and
; everything in a directory - *.* - is asked about first.  Files are
; deleted as they are found: DOS's own search carries on correctly
; past an entry that has just been removed.
;---------------------------------------------------------------------
cmd_del:
        mov     byte ptr [del_ask],0
        mov     byte ptr [del_quoted],0
        mov     byte ptr [arg1],0
del_args:
        ; Each word in turn, and the first that is wrong is said, with
        ; the text it stands in, as MS-DOS 6.22's DEL says it (measured
        ; 2026-12-13): "DEL /X" is "Invalid switch -  /X", "DEL A.TXT
        ; B.TXT,C.TXT" "Too many parameters - B.TXT,".  Until then the
        ; switch was said without the blank, and the too many with no
        ; name at all.
        mov     di,OFFSET arg2
        call    get_arg
        jcxz    del_argsdone
        call    arg_is_sw
        jne     del_spec
        mov     al,[arg2+1]
        call    upcase
        cmp     al,'P'
        jne     del_badsw
        cmp     byte ptr [arg2+2],0
        jne     del_badsw
        mov     byte ptr [del_ask],1
        jmp     del_args
del_spec:
        cmp     byte ptr [arg1],0
        jne     del_toomany
        mov     al,[ga_quoted]
        mov     [del_quoted],al
        push    si
        mov     si,OFFSET arg2
        mov     di,OFFSET arg1
        call    strcpy
        pop     si
        jmp     del_args
del_badsw:
        mov     si,OFFSET msg_badsw
        jmp     parse_err
del_toomany:
        mov     si,OFFSET msg_toomany
        jmp     parse_err
del_argsdone:
        cmp     byte ptr [arg1],0
        jne     del_have
        jmp     need_arg
del_have:
        mov     si,OFFSET arg1
        call    colon_cut               ; "DEL FOO:" is FOO, "D3:X" D3, as 6.22
        ; BEFORE ANY QUESTION, as MS-DOS 6.22 (measured 2026-12-13): a
        ; drive that is not there is "Invalid drive specification" ("DEL
        ; Q:X.TXT"; it was "Path not found"), and a name that ends in a
        ; '\' not a root's own is "Path not found" ("DEL C:\KB\T\"; it
        ; was everything in T, asked about first).
        call    drive_gone
        jnc     del_drvok
        jmp     say_baddrv
del_drvok:
        call    cp_tailbs
        jc      del_pathnf
        cmp     byte ptr [del_quoted],0 ; DEL "Joined File.TXT": its 8.3
        je      del_plain               ; form, for 4Eh (q_short)
        mov     cx,NAME_MAX - 4         ; room for dir_to_spec's "\*.*"
        xor     al,al
        call    q_short
del_plain:
        call    dir_to_spec             ; a directory -> dir\*.*
        ; *.* is everything, and asked about
        mov     si,OFFSET arg1
        call    name_part
        mov     si,di
        mov     di,OFFSET pat_all
        call    stricmp
        jne     del_go
        cmp     byte ptr [del_ask],0
        jne     del_go                  ; /P asks about each anyway
        ; a directory on the way that is not there is said before the
        ; question, as 6.22 says "DEL C:\NODIR\*.*" (measured 2026-12-13)
        call    set_dta
        mov     dx,OFFSET arg1
        xor     cx,cx
        mov     ah,4Eh
        int     21h
        jnc     del_sure
        xor     si,si
        call    fail_note
        jc      del_out
        cmp     ax,3
        je      del_pathnf
del_sure:
        call    del_allq
        jc      del_out
del_go:
        mov     si,OFFSET arg1
        call    name_part
        mov     [del_namep],di          ; the directory part ends here
        mov     byte ptr [del_found],0
        call    set_dta
        mov     dx,OFFSET arg1
        xor     cx,cx
        mov     ah,4Eh
        int     21h
        jnc     del_each
        xor     si,si
        call    fail_note               ; a network server that is gone
        jc      del_out                 ; (59h 54): said, and that is all
        cmp     ax,3                    ; a directory on the way that is
        jne     del_none                ; not there: "path not found", as
del_pathnf:                             ; DOS says
        mov     si,OFFSET msg_pathnf
        jmp     puts_err
del_each:
        ; the full name: the directory part, then what was found
        mov     si,OFFSET arg1
        mov     di,OFFSET arg2
del_dir:
        cmp     si,[del_namep]
        je      del_dirdone
        movsb
        jmp     del_dir
del_dirdone:
        mov     si,OFFSET dta + 1Eh
        call    strcpy
        mov     al,[del_found]
        mov     byte ptr [del_found],1
        cmp     byte ptr [del_ask],0
        je      del_now
        or      al,al                   ; a line end before the first
        jnz     del_asknext             ; question, and only then (6.22,
        call    crlf                    ; measured 2026-12-13)
del_asknext:
        mov     si,OFFSET arg2
        call    del_oneq
        jc      del_next
del_now:
        mov     dx,OFFSET arg2
        mov     ah,41h
        int     21h
        jnc     del_next
        xor     si,si
        call    fail_note               ; a network server that is gone
        jc      del_next
        mov     si,OFFSET msg_denied    ; "Access denied ", 6.22's blank
        call    err_line                ; and all (measured 2026-12-13)
del_next:
        call    set_dta
        mov     ah,4Fh
        int     21h
        jnc     del_each
del_none:
        cmp     byte ptr [del_found],0
        jne     del_out
        mov     si,OFFSET msg_notfound
        call    puts_err
del_out:
        ret

;---------------------------------------------------------------------
; DEL's questions, asked as MS-DOS 6.22 asks them (measured 2026-12-13).
;
; del_allq - "All files in directory will be deleted!" and "Are you
;            sure (Y/N)?", answered with a line (0Ah): Y first is yes,
;            and a line end follows it; N first is no, and nothing
;            follows; an empty line asks again, with no line end;
;            anything else is a line end and the question again.  CF:
;            no.  The answer was one key, echoed, and the question had a
;            blank after it.
; del_oneq - SI -> a name: the name and ",    Delete (Y/N)?", answered
;            with one key, echoed as it was typed, and a line end; a key
;            that is not Y or N asks again.  CF: no.  The question had a
;            blank after it, and other keys were not echoed.
;
; Standard input that has run out (in_eof) answers No: 6.22 asked again
; for ever.
;---------------------------------------------------------------------
del_allq:
        mov     si,OFFSET msg_delall
        call    puts
        call    in_eof
        jc      dal_no
        call    read_raw
        mov     al,[si]
        or      al,al
        jz      del_allq
        call    upcase
        cmp     al,'N'
        je      dal_no
        call    crlf
        cmp     al,'Y'
        jne     del_allq
        clc
        ret
dal_no:
        stc
        ret

del_oneq:
        call    puts
        push    si
        mov     si,OFFSET msg_delq
        call    puts
        pop     si
        call    in_eof
        jc      doq_eof
        call    get_key
        or      al,al                   ; an extended key: nothing to show
        jz      doq_shown
        call    putc
doq_shown:
        call    crlf
        call    upcase
        cmp     al,'N'
        je      doq_no
        cmp     al,'Y'
        jne     del_oneq
        clc
        ret
doq_eof:
        call    crlf
doq_no:
        stc
        ret

;---------------------------------------------------------------------
; dir_to_spec - the path at SI names a directory (it is one, or it
;               ends in '\', or is a bare drive "X:", or its last part
;               is . or ..): add
;               *.* to it, in place.  Room for it is the caller's.
;---------------------------------------------------------------------
dir_to_spec:
        push    si
        call    strlen
        mov     di,si
        add     di,cx                   ; DI -> the NUL
        or      cx,cx
        jz      dts_add                 ; nothing: everything here
        mov     al,[di-1]
        cmp     al,'\'
        je      dts_add
        cmp     al,':'                  ; "X:" is a drive; "FOO:" is not,
        jne     dts_notdrv              ; and is not FOO:*.* either
        cmp     cx,2
        je      dts_add
dts_notdrv:
        call    has_wild
        jc      dts_out
        ; "." or ".." as the last part
        push    di
        call    name_part
        cmp     byte ptr [di],'.'
        jne     dts_attr
        cmp     byte ptr [di+1],0
        je      dts_dotdir
        cmp     byte ptr [di+1],'.'
        jne     dts_attr
        cmp     byte ptr [di+2],0
        je      dts_dotdir
dts_attr:
        pop     di
        push    di
        mov     dx,si
        mov     ax,4300h
        int     21h
        pop     di
        jc      dts_out
        test    cl,10h
        jz      dts_out
        jmp     short dts_slash
dts_dotdir:
        pop     di
dts_slash:
        mov     byte ptr [di],'\'
        inc     di
dts_add:
        push    si
        mov     si,OFFSET pat_all
        call    strcpy
        pop     si
dts_out:
        pop     si
        ret

;---------------------------------------------------------------------
; REN / RENAME old new
;
; Wildcards on both sides, with DOS's rules for what a '?' or a '*' in
; the new name takes from the old (apply_pattern), and directories as
; well as files - which DOS 6.22's REN refused and its MOVE did not.
; The new name is a NAME: a path in it is refused, as DOS refused it,
; because REN renames in place and never moves.
;
; The matches are collected before any of them is renamed.  Renaming
; while the search is still open would show the search a name it has
; not reached yet, and REN *.TXT *.TX would then see its own work.
;---------------------------------------------------------------------
cmd_ren:
        ; The words in turn, and the first that is wrong is said with the
        ; text it stands in, as MS-DOS 6.22's REN says it (measured
        ; 2026-12-13): "REN /X A.TXT C.TXT" is "Invalid switch -  /X ",
        ; a third name "Too many parameters - " and that name.  Until
        ; then a switch was taken for a name, and the too many had none.
        mov     di,OFFSET arg1
        call    ren_word
        jc      ren_ret
        jcxz    ren_need
        mov     al,[ga_quoted]
        mov     [del_quoted],al
        mov     di,OFFSET arg2
        call    ren_word
        jc      ren_ret
        jcxz    ren_need
        mov     al,[ga_quoted]
        mov     [ren_quoted],al
        mov     di,OFFSET arg3
        call    ren_word
        jc      ren_ret
        jcxz    ren_2args
        mov     si,OFFSET msg_toomany
        jmp     parse_err
ren_need:
        jmp     need_arg
ren_2args:
        mov     si,OFFSET arg1          ; "REN R1: R2:" is R1 to R2, and
        call    colon_cut               ; "REN R3:X R4" R3 to R4, as MS-DOS
        call    drive_gone              ; 6.22's REN reads them; a drive
        jnc     ren_drvok               ; that is not there is "Invalid
        jmp     say_baddrv              ; drive specification" (6.22,
ren_drvok:                              ; measured 2026-12-13)
        mov     si,OFFSET arg2
        call    colon_cut
ren_chk:
        lodsb
        or      al,al
        jz      ren_ok
        cmp     al,'\'
        je      ren_badparm
        cmp     al,':'
        jne     ren_chk
ren_badparm:
        mov     si,OFFSET msg_badparm
        jmp     puts_err
ren_ok:
        ; QUOTED NAMES (get_arg): the old one in its 8.3 form, for 4Eh
        ; (q_short), and a new one with no '*' or '?' is taken whole,
        ; as typed - apply_pattern would keep only its first two dotted
        ; parts, and REN "Copy of A.BAS" "Renamed.A.BAS" means that name
        cmp     byte ptr [ren_quoted],0
        je      ren_newpat
        mov     si,OFFSET arg2
        call    has_wild
        jc      ren_newpat
        mov     byte ptr [ren_quoted],2 ; 2: arg2 is the name, whole
ren_newpat:
        cmp     byte ptr [del_quoted],0
        je      ren_oldok
        mov     si,OFFSET arg1
        mov     cx,NAME_MAX - 13        ; arg3 holds its directory and
        xor     al,al                   ; an 8.3 name
        call    q_short
ren_oldok:
        mov     si,OFFSET arg1
        call    name_part
        mov     [del_namep],di
        ; collect: 13 bytes a name, in a work block
        mov     bx,1000h
        call    work_big
        jc      ren_out
        xor     ax,ax
        mov     [ren_count],ax
        call    set_dta
        mov     dx,OFFSET arg1
        mov     cx,10h                  ; directories too
        mov     ah,4Eh
        int     21h
        jnc     ren_collect
        cmp     ax,3                    ; a directory on the way that is
        jne     ren_none                ; not there: "path not found", as
        call    work_free               ; DOS says
        mov     si,OFFSET msg_pathnf
        jmp     puts_err
ren_collect:
        mov     si,OFFSET dta + 1Eh
        cmp     byte ptr [si],'.'       ; never . or ..
        je      ren_cnext
        mov     ax,[ren_count]
        mov     cx,13
        mul     cx
        add     ax,13
        cmp     ax,[work_len]
        ja      ren_cnext               ; full: the rest are not done
        sub     ax,13
        mov     di,ax
        push    es
        mov     es,[work_seg]
        mov     cx,13
        rep     movsb
        pop     es
        inc     word ptr [ren_count]
ren_cnext:
        mov     ah,4Fh
        int     21h
        jnc     ren_collect
        cmp     word ptr [ren_count],0
        je      ren_none
        ; now rename them
        mov     byte ptr [ren_err],0
        xor     bx,bx
ren_each:
        cmp     bx,[ren_count]
        jae     ren_done
        push    bx
        mov     ax,13
        mul     bx
        mov     si,ax
        push    ds
        mov     ds,cs:[work_seg]
        mov     di,OFFSET ren_old
        mov     cx,13
        rep     movsb
        pop     ds
        ; the old name and the new one, both with the directory part
        mov     si,OFFSET arg1
        mov     di,OFFSET arg3
        call    ren_dirpart
        mov     si,OFFSET ren_old
        call    strcpy
        mov     si,OFFSET arg1
        mov     di,OFFSET arg4
        call    ren_dirpart
        cmp     byte ptr [ren_quoted],2
        je      ren_whole
        mov     si,OFFSET ren_old
        mov     bx,OFFSET arg2
        call    apply_pattern           ; onto DI
        jmp     short ren_call
ren_whole:
        mov     si,OFFSET arg2
        call    strcpy
ren_call:
        mov     dx,OFFSET arg3
        mov     di,OFFSET arg4
        mov     al,[ren_quoted]         ; a quoted new name: 7156h, so
        call    lfn_rename              ; "G+H.TXT" can be made (lfn_rename)
        pop     bx
        jnc     ren_next
        mov     byte ptr [ren_err],1
ren_next:
        inc     bx
        jmp     ren_each
ren_done:
        call    work_free
        cmp     byte ptr [ren_err],0
        je      ren_out
        jmp     short ren_dup
ren_none:
        call    work_free
ren_dup:
        xor     si,si
        call    fail_note               ; a network server that is gone
        jc      ren_out
        mov     si,OFFSET msg_dupfile
        call    puts_err
ren_out:
        ret

; ren_word - get_arg onto DI; CF, with "Invalid switch" said, for a
;            switch.  ([ga_quoted] and CX as get_arg leaves them.)
ren_word:
        call    get_arg
        jcxz    rnw_ok
        call    arg_is_sw
        jne     rnw_ok
        mov     si,OFFSET msg_badsw
        call    parse_err
        stc
        ret
rnw_ok:
        clc
ren_ret:
        ret

; ren_dirpart - copy SI up to [del_namep] onto DI (DI left after it)
ren_dirpart:
        cmp     si,[del_namep]
        je      rdp_out
        movsb
        jmp     ren_dirpart
rdp_out:
        mov     byte ptr [di],0
        ret

;---------------------------------------------------------------------
; apply_pattern - SI -> a name ("NAME.EXT"), BX -> a pattern for it,
;                 DI -> where the result goes (DI left on its NUL).
;
; DOS's rule, one field at a time - the name, then the extension: a
; '?' in the pattern takes the character in the same place in the
; source, a '*' takes the rest of the source's field, and anything
; else is itself.  So *.BAK keeps the name and changes the extension,
; and A?C.* keeps the second letter.
;---------------------------------------------------------------------
apply_pattern:
        push    ax
        push    bx
        push    cx
        push    si
        ; the two fields of the source: name at SI, extension at [ap_ext]
        push    si
ap_findext:
        mov     al,[si]
        or      al,al
        jz      ap_noext
        inc     si
        cmp     al,'.'
        jne     ap_findext
        mov     [ap_ext],si
        jmp     short ap_gotext
ap_noext:
        mov     [ap_ext],si             ; the NUL: an empty extension
ap_gotext:
        pop     si
        mov     [ap_out],di
        ; the name field
        call    ap_field
        ; the pattern's extension, if it has one
        cmp     byte ptr [bx],'.'
        jne     ap_done
        inc     bx
        mov     byte ptr [di],'.'
        inc     di
        mov     [ap_dot],di
        mov     si,[ap_ext]
        call    ap_field
        cmp     di,[ap_dot]             ; nothing after the dot: no dot
        jne     ap_done
        dec     di
ap_done:
        mov     byte ptr [di],0
        pop     si
        pop     cx
        pop     bx
        pop     ax
        ret

; ap_field - one field: pattern at BX (to '.' or NUL), source at SI
;            (to '.' or NUL), output at DI.  BX is left on the '.'.
ap_field:
        mov     al,[bx]
        or      al,al
        jz      apf_out
        cmp     al,'.'
        je      apf_out
        inc     bx
        cmp     al,'*'
        je      apf_star
        cmp     al,'?'
        je      apf_q
        mov     [di],al                 ; a literal
        inc     di
        call    apf_step
        jmp     ap_field
apf_q:
        call    apf_src                 ; the source's character, if any
        jmp     ap_field
apf_star:
        call    apf_src
        jnc     apf_star
        ; skip the rest of this field of the pattern
apf_skip:
        mov     al,[bx]
        or      al,al
        jz      apf_out
        cmp     al,'.'
        je      apf_out
        inc     bx
        jmp     apf_skip
apf_out:
        ret
; apf_src - copy the source character here, if the field has one; CF not
apf_src:
        mov     al,[si]
        or      al,al
        jz      apfs_none
        cmp     al,'.'
        je      apfs_none
        mov     [di],al
        inc     di
        inc     si
        clc
        ret
apfs_none:
        stc
        ret
; apf_step - a literal used up a place: the source moves past one too
apf_step:
        mov     al,[si]
        or      al,al
        jz      apst_out
        cmp     al,'.'
        je      apst_out
        inc     si
apst_out:
        ret

;---------------------------------------------------------------------
; Data
;---------------------------------------------------------------------
w_on        db  'ON',0
w_off       db  'OFF',0
w_onlc      db  'on',0
w_offlc     db  'off',0
msg_breakis db  'BREAK is ',0
msg_verifyis db 'VERIFY is ',0
msg_echois  db  'ECHO is ',0
msg_onoff   db  'Must specify ON or OFF',13,10,0
msg_pause   db  'Press any key to continue . . .',13,10,0
msg_baddir  db  'Invalid directory',13,10,0
msg_mdfail  db  'Unable to create directory',13,10,0
msg_mdexists db 'Directory already exists',13,10,0
msg_rdcur   db  'Attempt to remove current directory',0     ; err_named
msg_rdfail  db  'Invalid path, not directory,',13,10
            db  'or directory not empty',13,10,0
msg_baddev  db  'Invalid device',13,10,0
msg_nopath  db  'No Path',13,10,0
msg_badpath db  'Invalid path',13,10,0
msg_pmver   db  'PM-DOS version ',0
msg_c16ver  db  'PM-DOS COMMAND.COM version ',0
msg_runson  db  ', running on DOS ',0
msg_codepage db 'Active code page: ',0
msg_badcp   db  'Invalid code page',13,10,0
msg_cpnot   db  'Code page ',0
msg_cpnotall db ' not prepared for all devices',13,10,0
msg_curdate db  'Current date is ',0
msg_newdate db  'Enter new date (',0
msg_baddate db  13,10,'Invalid date',13,10,0
msg_curtime db  'Current time is ',0
msg_newtime db  'Enter new time: ',0
msg_badtime db  13,10,'Invalid time',13,10,0
msg_delall  db  'All files in directory will be deleted!',13,10
            db  'Are you sure (Y/N)?',0
msg_delq    db  ',    Delete (Y/N)?',0
msg_dupfile db  'Duplicate file name or file not found',13,10,0
msg_badfname db 'Invalid filename or file not found',13,10,0
msg_lhsw    db  'Unrecognized switch',13,10,0
msg_lhinval db 'LoadHigh: Invalid argument',13,10,0
msg_lhumb   db  'A bad UMB number has been specified',13,10,0
msg_lhbat   db  'Cannot Loadhigh batch file',13,10,0
str_colsp   db  '): ',0
str_cls     db  27,'[2J',0
lit_pathe   db  'PATH=',0
lit_prompte db  'PROMPT=',0
pat_all     db  '*.*',0
day_names   db  'Sun',0,'Mon',0,'Tue',0,'Wed',0,'Thu',0,'Fri',0,'Sat',0
date_fmts   dw  OFFSET dfmt_mdy
dfmt_mdy    db  'mmddyy'
dfmt_dmy    db  'ddmmyy'
dfmt_ymd    db  'yymmdd'

cls_cols    db  0
cd_drv      db  0
type_eof    db  0
del_ask     db  0
del_quoted  db  0                       ; DEL's name, REN's old or new name
ren_quoted  db  0                       ; came out of quotes (get_arg)
del_found   db  0
ren_err     db  0
lh_link     db  0
pd_year4    db  0
pd_m        db  0
pd_d        db  0
pt_ap       db  0
ver_dos     dw  0
lh_strat    dw  0
pd_y        dw  0
pdn_a       dw  0
pdn_b       dw  0
pdn_c       dw  0
ptn_h       dw  0
ptn_m       dw  0
ptn_s       dw  0
ptn_c       dw  0
work_len    dw  0
del_namep   dw  0
ren_count   dw  0
ap_ext      dw  0
ap_out      dw  0
ap_dot      dw  0
arg1        db  NAME_MAX dup(0)
arg2        db  TRUE_MAX dup(0)         ; TRUENAME's 60h answer goes here
arg3        db  NAME_MAX dup(0)
; REN's new name: the old one's directory (up to 82 characters, see
; ren_oldok) and a pattern's result (up to 79 typed plus the source's 11).
; It had NAME_MAX, and a long directory and a long new name ran past it.
arg4        db  NAME_MAX + PATH_MAX dup(0)
ren_old     db  14 dup(0)
set_buf     db  LINE_MAX + PATH_MAX + 2 dup(0)
