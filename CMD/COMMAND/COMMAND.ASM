;=====================================================================
; COMMAND.ASM - COMMAND.COM, the 16-bit command interpreter
;
; The shell DOS PROGRAMS get.  PM-DOS's own interpreter is CMD.EXE, a
; native 32-bit program (CMD\CMD.ASM).  This one exists because a DOS
; program that shells out runs whatever COMSPEC names, as a real-mode
; program in its DOS box - and under Windows 3.1 standard mode the
; kernel is parked and RMDOS runs the machine, so nothing 32-bit can
; run at all.  Every MS-DOS Prompt Windows opens is this program.
;
; So it is written against the DOS API and nothing else.  It asks no
; PM-DOS question it cannot do without (VER is the one place it asks
; at all), and it runs on real MS-DOS too - which is how its output is
; checked against MS-DOS 6.22's own COMMAND.COM.  It does assume a 386,
; which PM-DOS requires anyway, for the 32-bit arithmetic DIR and COPY
; need.
;
; The command set is DOS 6.22's:
;   BREAK CALL CD CHCP CHDIR CLS COPY CTTY DATE DEL DIR ECHO ERASE EXIT
;   FOR GOTO IF LH LOADHIGH MD MKDIR PATH PAUSE PROMPT RD REM REN RENAME
;   RMDIR SET SHIFT TIME TRUENAME TYPE VER VERIFY VOL,  plus  X:  drive
;   changes.
; No long names, no FOR /F, and no editor of its own: a DOSKEY that has
; been loaded is asked for the line (INT 2Fh AX=4810h), exactly as
; DOS's COMMAND.COM asked it, and DOS's own 0Ah edits it otherwise.
;
; The file, and memory, from 100h up:
;   the resident part   code, data and zeroed work areas
;   resident_end        the stack, which OVERLAYS what follows - both
;                       of these are only ever needed once:
;   help texts          read back out of the file when /? asks
;   init                runs once, on its own small stack at the end
;
; Linked with:  wlink form raw bin order clname CODE offset=0x100
;=====================================================================
        .386
        INCLUDE PMVER.INC

LINE_MAX        EQU     128             ; DOS's own: 127 characters + CR
TAIL_MAX        EQU     126             ; what a PSP command tail holds
PATH_MAX        EQU     80              ; a DOS path: d:\ + 64 + a name
NAME_MAX        EQU     96              ; a path we build, with room
TRUE_MAX        EQU     128             ; what 60h may write: its contract
CTN_MAX         EQU     260             ; ...and 7160h (FILECOPY.INC)
EXP_MAX         EQU     255             ; a batch line after %-expansion
VERB_MAX        EQU     80              ; a command's name: 79 characters
STACK_SIZE      EQU     3072
BAT_MAX         EQU     32              ; CALL nesting
RD_MAX          EQU     8               ; redirections in force at once
BATRAW_LEN      EQU     256             ; one read of a batch file

; The PSP, as this program reads it.  Absolute, with ds: - the image
; is linked at 100h from ORG 0, so a bare [2Ch] would be relocated.
PSP_TERM        EQU     0Ah
PSP_PARENT      EQU     16h
PSP_ENV         EQU     2Ch
PSP_JFTPTR      EQU     34h
PSP_TAIL        EQU     80h

; single_mode: what /C and /K asked for
SM_NONE         EQU     0               ; interactive
SM_C            EQU     1               ; /C: one command, then leave
SM_KEEP         EQU     2               ; /K: one command, then stay
SM_DONE         EQU     3               ; /C's command has been run

; One batch level - see bat_push.  Only the running level is addressed
; directly (bat_cur); the ones it CALLed from are parked in blocks of
; their own, so a level costs nothing until it is nested.
; The name is 60h's answer, and 60h may write TRUE_MAX bytes: until
; 2026-12-07 it had 96, and a batch file run by a relative name from a
; deep current directory wrote its name over BCO_POS and BCO_SHIFT.
BCO_NAME        EQU     0               ; the file, fully qualified
BCO_POS         EQU     TRUE_MAX        ; dd: where its next line starts
BCO_SHIFT       EQU     BCO_POS + 4     ; dw: SHIFTs so far
BCO_ARGS        EQU     BCO_SHIFT + 2   ; "%0 %1 ...", as it was called
BCO_LEN         EQU     BCO_ARGS + LINE_MAX + 2
BCO_PARAS       EQU     (BCO_LEN + 15) / 16
IF BCO_PARAS * 16 LT BCO_LEN
        .ERR    <COMMAND.ASM: BCO_PARAS does not hold BCO_LEN>
ENDIF

; A row of int_table
IT_NAME         EQU     0
IT_FUNC         EQU     2
IT_HELP         EQU     4               ; the help text: FILE offset
IT_HLEN         EQU     6               ; and length
IT_FLAGS        EQU     8
IT_SIZE         EQU     10
ITF_PREFIX      EQU     1               ; "CD.." and "ECHO." - see find_internal
ITF_LATE        EQU     2               ; IF: in a FOR's item the redirection
                                        ; waits for its command (dispatch)

OPEN_SLOTS      EQU     4               ; open_hdls - see abandon
FOR_PARKMAX     EQU     16              ; FORs parked by for_nest at once -
                                        ; NOT FOR_SAVES: wasm folds case, so
                                        ; that name WAS the table for_saves,
                                        ; and [for_saves+di] assembled as
                                        ; [di+10h], into our own PSP's saved
                                        ; vectors, parent and handle table

; INT 24h's AH
CE_WRITE        EQU     01h
CE_FAIL_OK      EQU     08h
CE_RETRY_OK     EQU     10h
CE_IGNORE_OK    EQU     20h
CE_NOTDISK      EQU     80h
CE_MAXCODE      EQU     0Fh

_TEXT   SEGMENT USE16 PUBLIC 'CODE'
        ASSUME  CS:_TEXT, DS:_TEXT, ES:_TEXT, SS:_TEXT
        ORG     0

start:
        jmp     init

;=====================================================================
; The read-eval loop.  SP is put back at the top of every turn, because
; this is also where a ^C and an Abort land, and they arrive with
; whatever was on the stack when the command was abandoned.
;=====================================================================
main_loop:
        mov     sp,[main_sp]
        mov     word ptr [ab_sp],0      ; no exec_frame is left on the stack
        mov     word ptr [cc_broken],0  ; and call_flag
        mov     byte ptr [out_fail],0   ; the prompt is written (out_w)
        mov     byte ptr [out_stop],0
        call    get_command
        jc      main_loop
        push    si                      ; an empty line owes no line end
        call    skip_bl                 ; before the next prompt (gc_prompt)
        cmp     byte ptr [si],0
        pop     si
        setne   byte ptr [crlf_owed]
        call    exec_line
        jmp     main_loop               ; (an Abort comes back through
                                        ; abort_entry)

;---------------------------------------------------------------------
; get_command - the next line to run.  CF clear: SI -> it, ASCIIZ.
;               CF set: nothing this time round.
;
; A batch file outranks everything, /C's command included - COMMAND /C
; X.BAT has to run X.BAT to its end before it leaves.
;---------------------------------------------------------------------
get_command:
        cmp     word ptr [bat_depth],0
        je      gc_nobat
        jmp     bat_next
gc_nobat:
        mov     al,[single_mode]
        cmp     al,SM_NONE
        je      gc_prompt
        cmp     al,SM_DONE
        je      gc_exit
        mov     byte ptr [single_mode],SM_DONE
        cmp     al,SM_KEEP
        jne     gc_single
        mov     byte ptr [single_mode],SM_NONE
gc_single:
        mov     si,OFFSET single_cmd
        clc
        ret
gc_exit:
        jmp     exit_shell

gc_prompt:
        ; NOTHING IS OWED TO A DISK WHEN THE PROMPT APPEARS.  Disk
        ; reset is where PM-DOS's write cache commits, exactly as
        ; CMD.EXE uses it, and on any other DOS it is a flush.
        mov     ah,0Dh
        int     21h

        ; A PROMPT ON A SCREEN THAT CAN SHOW IT.  A program that ends in
        ; a graphics mode leaves it on, as under MS-DOS, and a batch
        ; file's next program finds it there.  But PM-DOS's console
        ; writes characters into the text page, which no graphics mode
        ; shows, so 21h/F0h AL=0Eh sets the text mode the last program
        ; started on when the screen is in a graphics one.  On PM-DOS
        ; only: another DOS draws the prompt into a graphics screen
        ; through the BIOS, and has no F0h.
        cmp     byte ptr [on_pmdos],0
        je      gcp_shown
        mov     ax,0F00Eh
        int     21h
gcp_shown:
        cmp     byte ptr [echo_on],0    ; ECHO OFF at the prompt hides
        je      gcp_read                ; the prompt, as it always has
        ; THE LINE END BEFORE THE PROMPT comes after a line with a
        ; command in it, and not after an empty one: MS-DOS 6.22 puts
        ; the prompts one under the other when Enter is pressed on an
        ; empty line (measured 2026-12-09, SHELL3 q\m6p1).  crlf_owed is
        ; set in main_loop.
        cmp     byte ptr [crlf_owed],0
        je      gcp_noeol
        call    crlf
gcp_noeol:
        call    show_prompt
gcp_read:
        call    read_line
        jnc     gcp_have
        ; Redirected input has run out.  A shell reading a script from
        ; a file has nothing left to do; a permanent one cannot leave,
        ; so it goes back to the console instead.
        cmp     byte ptr [permanent],0
        je      gc_exit
        call    stdin_to_con
        stc
        ret
gcp_have:
        clc
        ret

;---------------------------------------------------------------------
; read_line - one line from standard input.  CF: end of file.  SI -> the
;             text, ASCIIZ, in cmd_text (line_buf is 0Ah's, and stays).
;
; From the console, DOSKEY first and DOS's 0Ah if it is not there -
; AX=4810h comes back unchanged when nobody answers it, which is the
; test DOS's COMMAND.COM made.  From a FILE, byte by byte: a 0Ah on a
; redirected stdin never reports end of file, and a shell fed a script
; must see the end of it.  Those lines are echoed, so a transcript
; reads the way the session would have.
;---------------------------------------------------------------------
read_line:
        mov     ax,4400h
        xor     bx,bx
        int     21h
        jc      rl_file
        test    dl,80h
        jz      rl_file

        ; THE BUFFER IS 0Ah's TEMPLATE TOO.  Its count and its CR are
        ; left as the last line left them, so F3, F1 and the other
        ; template keys give that line back, as at MS-DOS 6.22's prompt;
        ; the line is parsed from a copy (cmd_text), because parsing cuts
        ; it up.  Until 2026-12-10 the count was set to 0 before each call
        ; and the CR overwritten after it, and there was never a template.
        mov     byte ptr [line_buf],LINE_MAX
        mov     dx,OFFSET line_buf
        mov     ax,4810h
        int     2Fh
        or      ax,ax
        jz      rl_got
        mov     dx,OFFSET line_buf
        mov     ah,0Ah
        int     21h
rl_got:
        mov     al,0Ah                  ; 0Ah echoed the CR and stopped
        call    putc
        mov     si,OFFSET line_buf+2
        movzx   cx,byte ptr [line_buf+1]
        call    rl_copy
        clc
        ret

; rl_copy - the CX characters at SI into cmd_text, ending in a 0, and
;           SI -> cmd_text.  CX is at most 127, 0Ah's own limit.
rl_copy:
        mov     di,OFFSET cmd_text
rlc_lp:
        jcxz    rlc_end
        mov     al,[si]
        mov     [di],al
        inc     si
        inc     di
        dec     cx
        jmp     short rlc_lp
rlc_end:
        mov     byte ptr [di],0
        mov     si,OFFSET cmd_text
        ret

rl_file:
        mov     di,OFFSET cmd_text      ; (never into 0Ah's template)
        xor     cx,cx
rlf_next:
        push    cx
        mov     dx,OFFSET rl_byte
        mov     cx,1
        xor     bx,bx
        mov     ah,3Fh
        int     21h
        pop     cx
        jc      rlf_eof
        or      ax,ax
        jz      rlf_eof
        mov     al,[rl_byte]
        cmp     al,1Ah
        je      rlf_eof
        cmp     al,0Ah
        je      rlf_end
        cmp     al,0Dh
        je      rlf_next
        cmp     cx,LINE_MAX - 1
        jae     rlf_next
        stosb
        inc     cx
        jmp     rlf_next
rlf_eof:
        or      cx,cx
        jnz     rlf_end                 ; a last line with no newline
        stc
        ret
rlf_end:
        mov     byte ptr [di],0
        mov     si,OFFSET cmd_text
        call    puts
        call    crlf
        mov     si,OFFSET cmd_text
        clc
        ret

;---------------------------------------------------------------------
; stdin_to_con - point standard input back at the console.
;---------------------------------------------------------------------
stdin_to_con:
        mov     dx,OFFSET dev_con
        mov     ax,3D00h
        int     21h
        jc      stc_out
        mov     bx,ax
        xor     cx,cx
        mov     ah,46h
        int     21h
        mov     ah,3Eh
        int     21h
stc_out:
        ret

;=====================================================================
; show_prompt - PROMPT's text, with its $ codes, or $P$G if it is unset.
;
; $P$G and not DOS's bare "C>": a DOS box is opened FROM CMD.EXE, whose
; prompt is $P$G, and a second shell that looked different from the
; first would only make the user wonder which one they were in.
;=====================================================================
show_prompt:
        push    es
        push    si
        push    di
        mov     si,OFFSET name_prompt
        call    env_find                ; ES:BX -> the value
        jc      sp_dflt
        cmp     byte ptr es:[bx],0
        jne     sp_have
sp_dflt:
        push    cs
        pop     es
        mov     bx,OFFSET dflt_prompt
sp_have:
        mov     di,bx
sp_loop:
        mov     al,es:[di]
        inc     di
        or      al,al
        jz      sp_done
        cmp     al,'$'
        je      sp_meta
        call    putc
        jmp     sp_loop
sp_meta:
        mov     al,es:[di]
        or      al,al
        jz      sp_done
        inc     di
        call    upcase
        mov     si,OFFSET prompt_codes
sp_find:
        cmp     byte ptr [si],0
        je      sp_loop                 ; not a code: DOS drops it
        cmp     al,[si]
        je      sp_code
        add     si,3
        jmp     sp_find
sp_code:
        push    di
        call    word ptr [si+1]
        pop     di
        jmp     sp_loop
sp_done:
        pop     di
        pop     si
        pop     es
        ret

pm_path:                                ; $P
        push    es
        push    cs
        pop     es
        mov     ah,19h
        int     21h
        mov     dl,al
        add     al,'A'
        call    putc
        mov     al,':'
        call    putc
        mov     al,'\'
        call    putc
        inc     dl
        mov     si,OFFSET pm_cwd
        mov     ah,47h
        int     21h
        jc      pmp_out
        call    puts
pmp_out:
        pop     es
        ret
pm_drive:                               ; $N
        mov     ah,19h
        int     21h
        add     al,'A'
        jmp     putc
pm_gt:  mov     al,'>'
        jmp     putc
pm_lt:  mov     al,'<'
        jmp     putc
pm_bar: mov     al,'|'
        jmp     putc
pm_eq:  mov     al,'='
        jmp     putc
pm_dol: mov     al,'$'
        jmp     putc
pm_esc: mov     al,1Bh
        jmp     putc
pm_bs:  mov     al,8                    ; $H: back over the last character
        call    putc
        mov     al,' '
        call    putc
        mov     al,8
        jmp     putc
; $T, $D, $V and $_ are put_time_now, put_date_now, put_version and crlf,
; named in prompt_codes itself: each had a stub here that only called it
; (2026-12-23: fifteen resident bytes, toward the eleven of fp_trydir's
; bound, AFTER-REVIEW item 61 SQ2).

;=====================================================================
; exit_shell - EXIT, or /C with nothing left to do.
;
; What our PSP said on the way in goes back first: this shell has been
; its own parent all along (see init), and DOS decides where a
; terminating program returns to from exactly those two fields.
; So do the standard handles ("EXIT > F"): what one was before a
; redirection is held outside the handle table (redir_push), where the
; 4Ch's closing of the table would never let its reference go.
;=====================================================================
exit_shell:
        cmp     byte ptr [permanent],0
        jne     xs_perm
xs_redir:
        call    redir_pop
        jnc     xs_redir
        mov     ax,[orig_parent]
        mov     ds:[PSP_PARENT],ax
        mov     ax,word ptr [orig_term]
        mov     ds:[PSP_TERM],ax
        mov     ax,word ptr [orig_term+2]
        mov     ds:[PSP_TERM+2],ax
        mov     al,[errlevel]
        mov     ah,4Ch
        int     21h
xs_perm:
        mov     byte ptr [single_mode],SM_NONE
        ret

;=====================================================================
; exec_line - run one line: pipes first, then each stage on its own.
;=====================================================================
exec_line:
        push    si
        call    find_pipe
        pop     si
        or      di,di
        jnz     el_pipe
        jmp     exec_simple
el_pipe:
        call    pipe_empty
        jnc     pipeline
        mov     si,OFFSET msg_syntax
        jmp     puts_err

; pipe_empty - CF when a stage of the pipeline at SI has no command in
;              it - "ECHO X |", "| ECHO X": MS-DOS 6.22 says "Syntax error"
;              to such a line and runs none of it (measured 2026-12-13).
;              Until then the stages that were there ran.  SI kept.
pipe_empty:
        push    si
pem_stage:
        push    si
        call    find_pipe               ; DI -> this stage's '|', or 0
        pop     si
        call    skip_dl                 ; AL = the first that is not one
        or      al,al
        jz      pem_bad                 ; nothing up to the end
        cmp     si,di
        je      pem_bad                 ; nothing before the '|'
        or      di,di
        jz      pem_good
        lea     si,[di+1]
        jmp     pem_stage
pem_bad:
        pop     si
        stc
        ret
pem_good:
        pop     si
        clc
        ret

; find_pipe - DI -> the first '|' in the ASCIIZ at SI, or 0.  A '|'
;             between two quotes is text (q_pair): ECHO "a | b" prints
;             it, as MS-DOS 6.22 and Windows 98 both do (measured
;             2026-12-07).  Until then it was a pipe here.
find_pipe:
        mov     di,si
fpp_loop:
        mov     al,[di]
        or      al,al
        jz      fpp_none
        cmp     al,'"'
        jne     fpp_bar
        call    q_pair
        jmp     short fpp_step
fpp_bar:
        cmp     al,'|'
        je      fpp_out
fpp_step:
        inc     di
        jmp     fpp_loop
fpp_none:
        xor     di,di
fpp_out:
        ret

;---------------------------------------------------------------------
; q_pair - DI -> a '"' in a line searched for < > or |.  When another
;          '"' follows, DI comes back on it and what is between them is
;          text; when none does, DI is left on this one, which is an
;          ordinary character - "ECHO Don"t > F" writes F, under MS-DOS
;          6.22 and Windows 98 alike.  AL is lost.
;---------------------------------------------------------------------
q_pair:
        push    di
qp_look:
        inc     di
        mov     al,[di]
        or      al,al
        jz      qp_alone
        cmp     al,'"'
        jne     qp_look
        add     sp,2                    ; keep the partner's DI
        ret
qp_alone:
        pop     di
        ret

;---------------------------------------------------------------------
; pipeline - A | B | C, the way DOS did it: each stage runs to the end
;            with its output in a temporary file, and the next stage
;            reads that file.  DOS is single-tasking; there is no other
;            way.  Each file is deleted as soon as its reader is done.
;---------------------------------------------------------------------
pipeline:
        mov     [pl_this],si            ; the stage about to run
        mov     byte ptr [pl_first],1
pl_stage:
        mov     si,[pl_this]
        call    find_pipe
        mov     [pl_bar],di
        or      di,di
        jz      pl_last
        mov     byte ptr [di],0         ; this stage ends here...
        inc     di
        mov     [pl_rest],di            ; ...and the next starts here
pl_last:
        xor     cx,cx                   ; redirections this stage made
        cmp     byte ptr [pl_first],0
        jne     pl_noin
        mov     dx,OFFSET pa_name       ; the last stage's output
        mov     ax,3D00h
        int     21h
        jc      pl_noin
        xor     bx,bx
        call    redir_push
        jc      pl_noin
        inc     cx
pl_noin:
        cmp     word ptr [pl_bar],0
        je      pl_run
        mov     di,OFFSET pb_name
        call    pipe_new
        jc      pl_nofile
        mov     byte ptr [pb_live],1
        mov     bx,1
        call    redir_push
        jc      pl_run
        inc     cx
pl_run:
        push    cx
        mov     si,[pl_this]
        call    exec_simple
        pop     cx
        cmp     byte ptr [cc_broken],0  ; a stage ended by ^C or Abort, or
        je      pl_unwind               ; whose redirection failed (rd_apply),
        mov     word ptr [pl_bar],0     ; ends the pipe: no stage after it
        jmp     short pl_unwind         ; runs
pl_nofile:
        mov     si,OFFSET msg_pipefail
        call    puts_err
        mov     word ptr [pl_bar],0     ; and no further stages
pl_unwind:
        jcxz    pl_popped
pl_pop:
        call    redir_pop
        loop    pl_pop
pl_popped:
        cmp     byte ptr [pa_live],0    ; the input file has been read
        je      pl_next
        mov     dx,OFFSET pa_name
        mov     ah,41h
        int     21h
        mov     byte ptr [pa_live],0
pl_next:
        mov     byte ptr [pl_first],0
        ; this stage's output is the next one's input - or, when the pipe
        ; ends early, a file to delete as the input was above.  It was
        ; left on the disk until 2026-12-23.
        mov     si,OFFSET pb_name
        mov     di,OFFSET pa_name
        call    strcpy
        mov     al,[pb_live]
        mov     [pa_live],al
        mov     byte ptr [pb_live],0
        cmp     word ptr [pl_bar],0
        je      pl_end
        mov     ax,[pl_rest]
        mov     [pl_this],ax
        jmp     pl_stage
pl_end:
        cmp     byte ptr [pa_live],0
        jne     pl_popped
        ret

;---------------------------------------------------------------------
; pipe_new - create a temporary file for a pipe.  DI -> where its name
;            goes.  AX = the handle, CF on failure.
;
; In TEMP if that is set and usable, in the root of the current drive
; otherwise, which is where DOS put them.  The name is ours rather than
; 5Ah's: RMDOS has no 5Ah, and a counter with 5Bh (create NEW) is just
; as unique - two shells in one pipeline cannot pick the same name,
; because the second 5Bh fails and it moves on.
;---------------------------------------------------------------------
pipe_new:
        push    bx
        push    cx
        push    si
        mov     [pn_dest],di
        mov     byte ptr [pn_triedroot],0
        mov     si,OFFSET name_temp
        call    env_find
        jc      pn_root
        ; TEMP's value, and a backslash if it has none
        mov     di,[pn_dest]            ; (env_find answered in DI)
        mov     si,bx
        mov     cx,PATH_MAX - 14
pn_tcp:
        mov     al,es:[si]
        or      al,al
        jz      pn_tend
        mov     [di],al
        inc     si
        inc     di
        loop    pn_tcp
pn_tend:
        push    cs
        pop     es
        cmp     di,[pn_dest]
        je      pn_root
        cmp     byte ptr [di-1],'\'
        je      pn_name
        mov     byte ptr [di],'\'
        inc     di
        jmp     short pn_name
pn_root:
        push    cs
        pop     es
        mov     byte ptr [pn_triedroot],1
        mov     di,[pn_dest]
        mov     ah,19h
        int     21h
        add     al,'A'
        mov     [di],al
        mov     byte ptr [di+1],':'
        mov     byte ptr [di+2],'\'
        add     di,3
pn_name:
        mov     [pn_tail],di
        mov     cx,200                  ; tries before giving up
pn_try:
        mov     di,[pn_tail]
        mov     si,OFFSET pipe_stem     ; "%PIPE"
        call    strcpy
        inc     word ptr [pipe_ctr]
        mov     ax,[pipe_ctr]
        and     ax,0FFFh
        call    hex3                    ; three hex digits at DI
        mov     si,OFFSET pipe_ext      ; ".$$$"
        call    strcpy
        push    cx
        mov     dx,[pn_dest]
        xor     cx,cx
        mov     ah,5Bh
        int     21h
        pop     cx
        jnc     pn_ok
        cmp     ax,50h                  ; exists: another number
        je      pn_again
        cmp     byte ptr [pn_triedroot],0
        jne     pn_fail
        jmp     pn_root                 ; TEMP names nowhere usable
pn_again:
        loop    pn_try
pn_fail:
        stc
pn_ok:
        pop     si
        pop     cx
        pop     bx
        ret

; hex3 - AX (0-FFFh) as three hex digits at DI; DI after them
hex3:
        push    cx
        mov     cx,3
        shl     ax,4
h3_loop:
        rol     ax,4
        push    ax
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     h3_d
        add     al,7
h3_d:
        mov     [di],al
        inc     di
        pop     ax
        loop    h3_loop
        mov     byte ptr [di],0
        pop     cx
        ret

;=====================================================================
; exec_simple - one command with no '|' in it: take < > >> off it, run
;               what is left with them in force, and take them away.
;
; FOR keeps its redirections.  DOS applied them to each command the
; loop ran, not to the loop - which is why FOR ... DO TYPE %F >> ALL
; is written with >> - so the body is left to find them itself.
;
; FOR'S %v GOES IN AS ITS COMMAND IS COPIED HERE, AND NOT INTO A
; REDIRECTION'S NAME: FOR %%A IN (a b) DO ECHO %%A > F%%A.TXT writes one
; file, F%A.TXT, twice - "b" is what is left in it - and "FIND X < %%A"
; reads a file called %A, as MS-DOS 6.22's FOR does (measured 2026-12-23,
; SH61 m622FR, m622EI; AFTER-REVIEW item 61 SD3).  for_run hands its
; body over as it stands (SI = for_body) and es_put puts the item in.
; The item used to go into a copy of the whole body first: F A.TXT and
; F B.TXT, and "< %%A" read the item.
;
; THE REDIRECTIONS ARE PUT IN FORCE ONCE THE COMMAND IS FOUND (rd_apply,
; from dispatch and run_external).  A program that is not there opens,
; makes and empties nothing - "NOSUCH > OLD.TXT" leaves OLD.TXT as it
; was, and "NOSUCH < NOFILE" is "Bad command or file name" - as on 6.22
; (measured 2026-12-23, SH61 m622SR; AFTER-REVIEW item 61 SD7).  Our own
; commands, IF among them, have theirs in force before they start, as
; there; a drive change and a line with no command open nothing (SQ17).
; Everything was opened here, before the search.
;
; A FOR'S ITEM OPENS ITS REDIRECTION ONCE ITS COMMAND IS FOUND, as
; CMD.EXE's does, and IF leaves it to the command after it: FOR %%A IN
; (ECHO NOSUCH) DO %%A x > QE leaves "x " in QE, and FOR %%A IN (a b) DO
; IF %%A==a ECHO %%A > QC leaves "a " in QC, as on 6.22 (measured
; 2026-12-23, SH61 m622RD5, m622RD2; AFTER-REVIEW item 61 SD28).  The
; FOR opens it once before the first item and puts it back (cmd_for):
; FOR %%A IN (1) DO NOSUCH > O8 empties O8 there, and with no diskette
; in A: FOR %%A IN (1 2) DO ECHO %%A > A:\F3 asks once, an Abort or a
; file that cannot be made ending the FOR (m622RD1, m622RD4; SD29).
; Until 2026-12-24 an item opened it before its command was looked for,
; and an Abort there was asked again for the next item.
;=====================================================================
exec_simple:
        xor     eax,eax                 ; output on (out_w), nothing for
        mov     dword ptr [out_fail],eax ; rd_apply yet (and verb_quoted)
        push    si
        call    skip_dl
        mov     di,OFFSET cn_for
        call    word_is
        pop     si
        jnz     es_redir
        jmp     dispatch

es_redir:
        mov     di,OFFSET seg_buf
        xor     eax,eax
        mov     [rd_inname],al
        mov     [rd_outname],al
        mov     dword ptr [rd_append],eax ; and rd_long, rd_want, rd_lastq
        cmp     si,OFFSET for_body
        jne     es_novar
        mov     al,[for_var]
es_novar:
        mov     [es_var],al
es_copy:
        lodsb
        or      al,al
        jz      es_copied
        cmp     al,'"'
        je      es_quote
        cmp     al,'<'
        je      es_lt
        cmp     al,'>'
        je      es_gt
        call    es_put
        jmp     es_copy
es_quote:
        ; A QUOTED < OR > IS TEXT, as find_pipe's '|' is: the quote, what
        ; follows it up to its partner and the partner go through as
        ; they are (q_pair; none: the quote alone).
        push    di
        lea     di,[si-1]
        call    q_pair
        mov     bx,di                   ; BX -> the span's last character
        pop     di
        dec     si
es_qcp:
        lodsb
        call    es_put
        cmp     si,bx
        jbe     es_qcp
        jmp     es_copy
es_lt:
        or      byte ptr [rd_want],1
        mov     bx,OFFSET rd_inname
        call    rd_name
        jmp     es_copy
es_gt:
        or      byte ptr [rd_want],2
        mov     byte ptr [rd_append],0
        cmp     byte ptr [si],'>'
        jne     es_gt1
        inc     si
        mov     byte ptr [rd_append],1
es_gt1:
        ; The redirection is taken out and nothing put in its place, as
        ; DOS did: "ECHO text>F" writes "text" with no blank after it,
        ; and the blank that ends the file name in "PROG>F ARG" still
        ; keeps PROG and ARG apart.
        mov     bx,OFFSET rd_outname
        call    rd_name
        mov     al,[rd_lastq]
        mov     [rd_outq],al
        jmp     es_copy
es_copied:
        mov     byte ptr [di],0
        cmp     byte ptr [rd_long],0    ; a name cut to fit would be some
        jne     es_toolong              ; other file: the command stops
        inc     byte ptr [rd_pending]   ; 1, or 2 at a FOR's start (cmd_for)
        push    word ptr [rd_depth]     ; what is in force now stays
        ; AT A FOR'S START ITS REDIRECTION IS OPENED AND PUT BACK, nothing
        ; run: 6.22 makes PH%A.TXT for FOR %%A IN (1 2) DO NOSUCH >
        ; PH%%A.TXT, and says "File not found" once for FOR %%A IN (1 2) DO
        ; ECHO %%A < NOFILE (measured 2026-12-23, SH61 m622RF, m622SR).
        ; [rd_pending] stays set when it could not be opened.
        cmp     byte ptr [rd_pending],2
        jne     es_run
        call    rd_apply
        jmp     short es_ran
es_run:
        mov     si,OFFSET seg_buf
        call    dispatch
es_ran:
        pop     ax

; rd_unwind - redirections undone, from the inside out, until AX are
;             left in force.
rd_unwind:
        cmp     [rd_depth],ax
        jbe     ru_out
        call    redir_pop
        jmp     rd_unwind
ru_out:
        ret

es_toolong:
        mov     si,OFFSET msg_rdlong
        jmp     puts_err

; es_put - AL into seg_buf at DI, while there is room.  A '%' with
;          FOR's variable after it ([es_var], 0 when the line is not
;          FOR's) puts the item there instead ([for_valp]).  SI is moved
;          past the variable; BX and DX are kept.
es_put:
        cmp     al,'%'
        jne     esp_one
        mov     ah,[es_var]
        or      ah,ah
        jz      esp_one
        cmp     ah,[si]
        jne     esp_one
        inc     si
        push    si
        mov     si,[for_valp]
esp_val:
        lodsb
        or      al,al
        jz      esp_vend
        call    esp_one
        jmp     esp_val
esp_vend:
        pop     si
        ret
esp_one:
        cmp     di,OFFSET seg_buf + EXP_MAX
        jae     esp_out
        stosb
esp_out:
        ret

; rd_name - the file after < or >: SI after the sign, BX -> buffer.
;           Delimiters first, then everything up to a delimiter, a '/',
;           a sign or the end.  SI is left ON what ended it, which stays
;           in the command line.
;
; THE DELIMITERS ARE , ; = AS WELL AS BLANKS, as MS-DOS 6.22 reads a
; redirection (measured 2026-12-07): "ECHO x > F1,F2" writes "x ,F2" into
; F1, "> ,P1" is P1, "> I1/I2" is I1 and "/I2" goes to the command, and
; "SORT < A.TXT,B.TXT" reads A.TXT and hands SORT ",B.TXT".  Until then
; the name ran to the next blank, and "> A,B.TXT" made A,B.TXT.
;
; QUOTES IN THE NAME GROUP AND ARE DROPPED, as Windows 98's COMMAND.COM
; reads one in a batch file, at its prompt and after /C (measured
; 2026-12-07 and -08): > "R30 File.TXT" b writes R30 File.TXT and leaves
; " b" to the command, > "Long"Name.txt makes LongName.txt.  MS-DOS 6.22
; said "Syntax error" to both.  (Until 2026-12-08 a quote at the prompt
; was part of the name.)  [rd_lastq] says whether there was a quote: a
; quoted output name is made through 716Ch (open_output, lfn_create).
rd_name:
        call    skip_dl
        push    di
        push    dx
        mov     di,bx
        xor     cx,cx
        xor     dl,dl                   ; DL = inside a quoted span
        mov     byte ptr [rd_lastq],0
rdn_loop:
        mov     al,[si]
        or      al,al
        jz      rdn_end
        cmp     al,'"'
        jne     rdn_qin
        xor     dl,1
        mov     byte ptr [rd_lastq],1
        inc     si
        jmp     rdn_loop
rdn_qin:
        or      dl,dl
        jnz     rdn_take
rdn_unq:
        call    is_dl                   ; blank, tab , ; =
        je      rdn_end
        cmp     al,'/'
        je      rdn_end
        cmp     al,'<'
        je      rdn_end
        cmp     al,'>'
        je      rdn_end
        cmp     al,'|'
        je      rdn_end
rdn_take:
        inc     si
        cmp     cx,PATH_MAX - 1
        jae     rdn_over
        mov     [di],al
        inc     di
        inc     cx
        jmp     rdn_loop
rdn_over:
        mov     byte ptr [rd_long],1    ; too long to be a DOS path
        jmp     rdn_loop
rdn_end:
        ; ONE ':' ON THE END IS A DEVICE'S, and MS-DOS 6.22 takes it off:
        ; "> NUL:" is NUL, "< FOO:" reads FOO, "> NUL::" asks for NUL:
        ; (and is refused), "> NUL:.TXT" keeps its colon.  The kernel
        ; refuses a ':' in a new name, as that DOS does; until 2026-12-07
        ; "> NUL:" made a file called NUL:.
        jcxz    rdn_term
        cmp     byte ptr [di-1],':'
        jne     rdn_term
        dec     di
rdn_term:
        mov     byte ptr [di],0
        pop     dx
        pop     di
        ret

;---------------------------------------------------------------------
; open_output - DX -> a name; [rd_append] says >>.  AX = the handle,
;               CF if it could not be made.
;
; >> onto a file that ends in ^Z backs up over it, as DOS did, or
; everything appended would sit after the end-of-file mark where TYPE
; and every ASCII copy would never see it.
;
; THE FILE IS h_misc's WHILE IT IS READ for the ^Z, until it goes back
; to redir_push: an Abort answered at that read (abort_entry), or a ^C
; (cmd_home), closes it with the command's other files (abandon).  It
; was in no table there, and stayed open for good.
;---------------------------------------------------------------------
open_output:
        push    bx
        push    cx
        push    dx
        cmp     byte ptr [rd_append],0
        je      oo_create
        mov     ax,3D02h                ; read AND write, for the ^Z
        int     21h
        jc      oo_wronly
        mov     bx,ax
        mov     [h_misc],ax             ; abandon's, until oo_have
        xor     cx,cx
        xor     dx,dx
        mov     ax,4202h
        int     21h
        jc      oo_have
        mov     cx,dx
        mov     dx,ax
        or      ax,cx
        jz      oo_have                 ; empty: nothing to back over
        sub     dx,1
        sbb     cx,0
        push    cx
        push    dx
        mov     ax,4200h
        int     21h
        mov     dx,OFFSET rl_byte
        mov     cx,1
        mov     ah,3Fh
        int     21h
        pop     dx
        pop     cx
        jc      oo_end
        cmp     byte ptr [rl_byte],1Ah
        jne     oo_end
        mov     ax,4200h                ; onto the ^Z, to write over it
        int     21h
        jmp     short oo_have
oo_end:
        xor     cx,cx
        xor     dx,dx
        mov     ax,4202h
        int     21h
        jmp     short oo_have
oo_wronly:
        pop     dx
        push    dx
        mov     ax,3D01h                ; a read-only... no: a device
        int     21h                     ; that will not be read
        jc      oo_create
        mov     bx,ax
        xor     cx,cx
        xor     dx,dx
        mov     ax,4202h
        int     21h
        jmp     short oo_have
oo_create:
        pop     dx
        push    dx
        mov     al,[rd_outq]            ; > "A,B+C.TXT": 716Ch (lfn_create)
        call    lfn_create
        jc      oo_fail
        mov     bx,ax
oo_have:
        mov     word ptr [h_misc],-1    ; redir_push's from here
        mov     ax,bx
        clc
oo_fail:
        pop     dx
        pop     cx
        pop     bx
        ret

;---------------------------------------------------------------------
; redir_push - BX = 0 or 1, AX = an open file.  Make the file that
;              standard handle, remembering what it was.  The file's
;              own handle is left free: from here on only the standard
;              one refers to it.  CF on failure (the file is closed
;              anyway).  Everything but AX preserved.
;
; redir_pop  - undo the most recent one.  CF if none is in force.
;              Everything preserved.
;
; A stack rather than locals, so that a ^C can undo every redirection
; in force, from the inside out, without knowing whose they were.
;
; WHAT THE STANDARD HANDLE WAS IS KEPT OUT OF THE HANDLE TABLE, as
; MS-DOS 6.22's COMMAND.COM keeps it (measured 2026-12-22, agent H57,
; at its prompt and in a WfW 3.11 box): the file's table entry moves
; into the standard slot, the file's own slot is left free, and the
; standard slot's old entry goes onto rd_stack still holding its
; reference, so that nothing is closed or opened on the way in or out.
; A program run under "<", ">", ">>" or a pipe inherits handles 0 to 4
; and nothing else, and its first two opens are 5 and 6, as on 6.22.
; The old entry used to be kept by a 45h dup, in the lowest free slot
; - 6 - which every program run under the redirection inherited: its
; second open was 7 (8 under "<" and ">" together), in a Windows box
; and at a COMMAND.COM prompt alike.  AFTER-REVIEW.TXT item 57.
;
; THE OLD ENTRY IS COMMITTED (68h) BEFORE IT LEAVES THE TABLE.  A box
; ended from Windows (Ctrl+Alt+Del, Enter) has the handle tables of its
; programs closed, and every close writes the file's directory entry,
; but nothing closes what rd_stack holds: with "PROG > G" inside
; "COMMAND /C X.BAT > F", F was left 0 bytes long on the disk.  The
; dup's 46h closed the standard handle, which wrote F's entry; 6.22
; writes it only when Windows ends (measured, H57.TXT).
;---------------------------------------------------------------------
redir_push:
        push    bx
        push    si
        push    di
        push    es
        cmp     word ptr [rd_depth],RD_MAX
        jae     rp_fail
        push    ax
        mov     ah,68h                  ; BX: what it has written, on
        int     21h                     ; the disk (a device, a closed
        pop     ax                      ; handle: nothing to do)
        les     si,ds:[PSP_JFTPTR]      ; our own handle table, which AX
        mov     di,si                   ; indexes: DOS has just given it
        add     di,ax                   ; ES:DI -> the file's slot
        add     si,bx                   ; ES:SI -> the standard one
        mov     al,0FFh
        xchg    al,es:[di]              ; the file's entry; its slot free
        xchg    al,es:[si]              ; the file is the standard handle,
        mov     di,[rd_depth]           ; and AL = what that was
        shl     di,2
        mov     [rd_stack+di],bx
        mov     byte ptr [rd_stack+di+2],al
        inc     word ptr [rd_depth]
        clc
        jmp     short rp_out
rp_fail:
        mov     bx,ax
        mov     ah,3Eh
        int     21h
        stc
rp_out:
        pop     es
        pop     di
        pop     si
        pop     bx
        ret

; THE ENTRY LEAVES RD_STACK AFTER THE CLOSE, NOT BEFORE.  The close can
; meet a disk that is gone, and an Abort there (int24_hand) comes back
; through abort_entry, whose abandon pops only what rd_stack still
; holds.  An entry taken off first left 0 or 1 empty for good, and the
; shell wrote nothing more, its prompt included (measured on MS-DOS
; 6.22, 2026-12-22, H57 R1).  Popped again, the entry's 3Eh does
; nothing: before any INT 24h is asked DOS has emptied the slot and let
; the file's reference go, so the second close is error 6 alone - on
; 6.22, in RMDOS and in the kernel (H57 R1).
redir_pop:
        push    ax
        push    bx
        push    di
        push    es
        mov     di,[rd_depth]
        sub     di,1
        jc      rpp_out                 ; none: CF
        shl     di,2
        mov     bx,[rd_stack+di]        ; which standard handle
        mov     ah,3Eh                  ; the file's reference goes
        int     21h
        mov     al,byte ptr [rd_stack+di+2]     ; what it was, back
        les     di,ds:[PSP_JFTPTR]
        mov     es:[di+bx],al
        dec     word ptr [rd_depth]
        clc
rpp_out:
        pop     es
        pop     di
        pop     bx
        pop     ax
        ret

;=====================================================================
; dispatch - one plain command: a drive change, an internal command,
;            or a program to find.  SI -> the text, ASCIIZ.
;=====================================================================
dispatch:
        ; NO COMMAND OR A DRIVE CHANGE OPENS NOTHING: "> N6" makes no N6
        ; and "C: > N7" leaves N7 as it was, as on 6.22 (measured
        ; 2026-12-23, SH61 m622RD1; AFTER-REVIEW item 61 SD24).  Both were
        ; opened until 2026-12-24.
        ;
        ; A LABEL IS A BATCH FILE'S LINE THAT STARTS WITH ':' (bat_next),
        ; and nothing else is: "@:X > N9", "IF 1==1 :X", "FOR %%A IN (:X)
        ; DO %%A" and ":X" typed are "Bad command or file name", as MS-DOS
        ; 6.22 says them (measured 2026-12-24, SH61 m622LB7; AFTER-REVIEW
        ; item 61 SD32).  They ran as labels here, saying nothing.
        call    skip_dl
        mov     al,[si]
        or      al,al                   ; no command
        jz      dp_none
        mov     [verb_start],si
        call    get_verb
        mov     [args_ptr],si

        cmp     byte ptr [verb_quoted],0
        je      dp_plain
        ; A QUOTED VERB is a program or a batch file, never one of ours:
        ; quotes make it a file, as Windows 98 runs CALL "CALLED.BAT" X.
        ; In its 8.3 form (q_short), for find_program's 4Eh; one cut to
        ; fit verb_buf would be some other file.
        cmp     byte ptr [verb_quoted],1
        jne     dp_badverb
        cmp     byte ptr [verb_buf],0
        je      dp_badverb
        mov     si,OFFSET verb_buf
        mov     cx,VERB_MAX
        xor     al,al
        call    q_short
        jmp     short dp_external
dp_badverb:
        mov     si,OFFSET msg_badcmd
        jmp     puts_err
dp_plain:
        cmp     byte ptr [verb_buf+2],0 ; X:
        jne     dp_notdrv
        cmp     byte ptr [verb_buf+1],':'
        jne     dp_notdrv
        jmp     drive_change
dp_notdrv:
        call    find_internal
        or      bx,bx
        jz      dp_external
        test    byte ptr [bx+IT_FLAGS],ITF_LATE
        jz      dp_open
        cmp     byte ptr [es_var],0     ; IF in a FOR's item: its command
        jne     dp_late                 ; opens the FOR's redirection
dp_open:
        call    rd_apply
        jc      dp_none
dp_late:
        mov     si,[args_ptr]
        call    want_help
        jc      dp_help
        mov     word ptr [ga_to],0      ; the first item starts at SI
        mov     si,[args_ptr]
        call    word ptr [bx+IT_FUNC]
dp_none:
        ret
dp_help:
        jmp     show_help
dp_external:
        jmp     run_external

;---------------------------------------------------------------------
; rd_apply - what exec_simple took off the line put in force, while
;            [rd_pending] says it waits: dispatch calls it before one
;            of our own commands starts, run_external when the program
;            has been found, es_copied at a FOR's start.  CF: a file
;            could not be opened, that has been said, the command is not
;            run, and [rd_pending] stays set (cmd_for).  BX is kept; AX,
;            DX and SI are lost.
;
; A SIGN WITH NO NAME AFTER IT is refused as MS-DOS 6.22 refuses it
; (measured 2026-12-13): "ECHO X <" is "File not found", "ECHO X >"
; and "ECHO X >>" "File creation error", and nothing runs.  Until
; then the sign was dropped and ECHO wrote "X " to the screen.
;---------------------------------------------------------------------
rd_apply:
        cmp     byte ptr [rd_pending],0
        je      ra_out                  ; (CF clear)
        push    bx
        mov     ax,2                    ; (ra_innf: "File not found")
        cmp     byte ptr [rd_inname],0
        jne     ra_in
        test    byte ptr [rd_want],1
        jnz     ra_innf
        jmp     short ra_noin
ra_in:
        mov     dx,OFFSET rd_inname
        mov     ax,3D00h
        int     21h
        jc      ra_innf
        xor     bx,bx
        call    redir_push
        jc      ra_ok
ra_noin:
        cmp     byte ptr [rd_outname],0
        jne     ra_outnamed
        test    byte ptr [rd_want],2
        jz      ra_ok
        jmp     short ra_nocreate
ra_outnamed:
        mov     dx,OFFSET rd_outname
        call    open_output
        jc      ra_nocreate
        mov     bx,1
        call    redir_push
ra_ok:
        mov     byte ptr [rd_pending],0 ; once
        clc
ra_pop:
        pop     bx
ra_out:
        ret
ra_innf:
        ; AX = the open's error.  A directory or a drive that is not there
        ; is "Path not found", as 6.22 says "ECHO X < C:\NODIR\X.TXT" and
        ; "< Q:\X.TXT" (measured 2026-12-13); it was "File not found".
        mov     si,OFFSET msg_pathnf
        cmp     ax,3
        je      ra_say
        cmp     ax,15
        je      ra_say
        mov     si,OFFSET msg_notfound
        jmp     short ra_say
ra_nocreate:
        mov     si,OFFSET msg_nocreate
ra_say:
        ; ...AND THE FOR OR THE PIPE THE COMMAND IS PART OF ENDS THERE
        ; (cc_broken), as 6.22 ends them: ECHO x < NOFILE | FIND "x" >
        ; PF.TXT says "File not found" once and makes no PF.TXT (measured
        ; 2026-12-23, SH61 m622RF, m622RD3; AFTER-REVIEW item 61 SQ13).  The
        ; stages after it ran until 2026-12-23, and PF.TXT was emptied.
        mov     byte ptr [cc_broken],1
        call    puts_err
        stc
        jmp     ra_pop

;---------------------------------------------------------------------
; get_verb - the command word at SI into verb_buf, upper case.  SI is
;            left on the character that ended it, which is where the
;            arguments start - "DIR/W" hands DIR "/W".
;
; A verb that starts with a quote is read as get_arg reads a name -
; quotes anywhere group and are dropped - and kept as typed;
; [verb_quoted] says so (2: it did not fit).  It is always a program or
; a batch file: Windows 98's COMMAND /C "DIR /B" is "Bad command or file
; name" (measured 2026-12-08).
;
; A NAME OF UP TO 79 CHARACTERS IS KEPT, as MS-DOS 6.22 runs a program
; typed by its full path in a 63-character directory - 75 and 79
; characters - and refuses 80 and more (measured 2026-12-23, SH61
; m622RV; AFTER-REVIEW item 63 RN1).  One that does not fit sets
; [verb_quoted] to 2 as well: "Bad command or file name", where it was
; cut to fit and looked for - some other file, or none.  65 characters
; were kept until 2026-12-23.
;---------------------------------------------------------------------
get_verb:
        mov     di,OFFSET verb_buf
        xor     cx,cx
        mov     byte ptr [verb_quoted],0
        cmp     byte ptr [si],'"'
        jne     gv_loop
        mov     byte ptr [verb_quoted],1
        push    dx
        xor     dl,dl                   ; DL = inside a quoted span
gv_qlp:
        mov     al,[si]
        or      al,al
        jz      gv_qend
        cmp     al,'"'
        jne     gv_qch
        xor     dl,1
        inc     si
        jmp     gv_qlp
gv_qch:
        or      dl,dl
        jnz     gv_qtake
        call    is_dl
        je      gv_qend
        cmp     al,'/'
        je      gv_qend
gv_qtake:
        inc     si
        cmp     cx,VERB_MAX - 1
        jae     gv_qlong
        mov     [di],al
        inc     di
        inc     cx
        jmp     gv_qlp
gv_qlong:
        mov     byte ptr [verb_quoted],2
        jmp     gv_qlp
gv_qend:
        pop     dx
        jmp     short gv_end
gv_loop:
        mov     al,[si]
        or      al,al
        jz      gv_end
        call    is_dl
        je      gv_end
        cmp     al,'/'
        je      gv_end
        cmp     al,'+'
        je      gv_end
        cmp     al,'"'
        je      gv_end
        inc     si
        cmp     cx,VERB_MAX - 1
        jae     gv_long
        call    upcase
        mov     [di],al
        inc     di
        inc     cx
        jmp     gv_loop
gv_long:
        mov     byte ptr [verb_quoted],2
        jmp     gv_loop
gv_end:
        mov     byte ptr [di],0
        ret

;---------------------------------------------------------------------
; find_internal - BX = the int_table row verb_buf names, or 0.
;
; "CD..", "CD\DOS" and "ECHO." are one word to get_verb and a command
; plus its argument to DOS.  So a row flagged ITF_PREFIX also matches a
; verb that STARTS with its name and goes on with '.' or '\', and the
; arguments are moved back to begin there.  Only those rows: "CLS.BAT"
; is a batch file, not CLS.
;---------------------------------------------------------------------
find_internal:
        mov     bx,OFFSET int_table
fi_row:
        mov     si,[bx+IT_NAME]
        or      si,si
        jz      fi_none
        mov     di,OFFSET verb_buf
fi_cmp:
        mov     al,[si]
        or      al,al
        jz      fi_nameend
        cmp     al,[di]
        jne     fi_next
        inc     si
        inc     di
        jmp     fi_cmp
fi_nameend:
        mov     al,[di]
        or      al,al
        jz      fi_hit
        test    byte ptr [bx+IT_FLAGS],ITF_PREFIX
        jz      fi_next
        cmp     al,'.'
        je      fi_prefix
        cmp     al,'\'
        je      fi_prefix
fi_next:
        add     bx,IT_SIZE
        jmp     fi_row
fi_prefix:
        sub     di,OFFSET verb_buf      ; get_verb copied one for one,
        add     di,[verb_start]         ; so this is the same place in
        mov     [args_ptr],di           ; the line
fi_hit:
        ret
fi_none:
        xor     bx,bx
        ret

; want_help - CF if the arguments at SI begin with /?
want_help:
        call    skip_bl
        cmp     byte ptr [si],'/'
        jne     wh_no
        cmp     byte ptr [si+1],'?'
        jne     wh_no
        stc
        ret
wh_no:
        clc
        ret

;---------------------------------------------------------------------
; show_help - BX = the command's row.  Its text is in this file, past
;             the end of what stays in memory (see the header), so it
;             is read back from the file named when we were started.
;---------------------------------------------------------------------
show_help:
        mov     cx,[bx+IT_HLEN]
        jcxz    shl_none
        mov     [hl_len],cx
        mov     ax,[bx+IT_HELP]
        mov     [hl_pos],ax
        cmp     byte ptr [self_path],0
        je      shl_none
        mov     bx,cx
        add     bx,15
        shr     bx,4
        call    work_alloc
        jc      shl_none
        mov     dx,OFFSET self_path
        mov     ax,3D00h
        int     21h
        jc      shl_free
        mov     bx,ax
        mov     [h_misc],ax
        xor     cx,cx
        mov     dx,[hl_pos]
        mov     ax,4200h
        int     21h
        push    ds
        mov     ds,cs:[work_seg]
        xor     dx,dx
        mov     cx,cs:[hl_len]
        mov     ah,3Fh
        int     21h
        pop     ds
        pushf
        push    ax
        mov     ah,3Eh
        int     21h
        mov     word ptr [h_misc],-1
        pop     cx
        popf
        jc      shl_free
        push    ds
        mov     ds,cs:[work_seg]
        xor     dx,dx
        mov     bx,1
        mov     ah,40h
        int     21h
        pop     ds
shl_free:
        jmp     work_free
shl_none:
        mov     si,OFFSET msg_nohelp
        jmp     puts_err

;---------------------------------------------------------------------
; drive_change - "X:".  The drive is taken if DOS says it now is the
;                current one, which is DOS's own test: 0Eh reports how
;                many drives there are, not whether this one exists.
;---------------------------------------------------------------------
drive_change:
        mov     dl,[verb_buf]
        sub     dl,'A'
        cmp     dl,26
        jae     dc_bad
        mov     ah,0Eh
        int     21h
        mov     ah,19h
        int     21h
        cmp     al,dl
        je      dc_out
dc_bad:
        mov     si,OFFSET msg_baddrv
        call    puts_err
dc_out:
        ret

;=====================================================================
; run_external - not internal: find it and run it, or say so.  What
;                exec_simple took off the line is put in force once it
;                has been found, and not before (rd_apply).
;=====================================================================
run_external:
        call    find_program
        jc      rx_bad
        call    rd_apply
        jc      dc_out                  ; (a RET)
        cmp     byte ptr [prog_isbat],0
        jne     rx_bat
        jmp     exec_program
rx_bat:
        jmp     batch_start
        ; A DRIVE THAT IS NOT THERE is said as that: "Q:NOSUCH" with no Q:
        ; is "Invalid drive specification" on standard error, a path or an
        ; extension after it or not, as MS-DOS 6.22 says it (measured
        ; 2026-12-24, SH61 m622Q5 Q1-Q8; AFTER-REVIEW item 61 SD17), and
        ; as CMD.EXE's ext_drive does.  It was "Bad command or file name".
rx_bad:
        mov     si,OFFSET verb_buf
        call    drive_gone
        jc      say_baddrv
        mov     si,OFFSET msg_badcmd
        jmp     puts_err

;---------------------------------------------------------------------
; find_program - verb_buf as a program.  CF clear: prog_path names it
;                and prog_isbat says whether it is a batch file.
;
; Where it has a path, there and only there.  Otherwise the current
; directory, then each PATH entry in order - and in each directory
; .COM, .EXE and .BAT in that order, which is the order DOS used and
; the reason a FOO.COM hides a FOO.EXE beside it.  A name with an
; extension of its own is looked for with that extension only, and
; anything but those three is not a program.
;---------------------------------------------------------------------
find_program:
        mov     si,OFFSET verb_buf
fpg_wild:
        lodsb
        or      al,al
        jz      fpg_nowild
        cmp     al,'*'
        je      fpg_no
        cmp     al,'?'
        je      fpg_no
        jmp     fpg_wild
fpg_nowild:
        ; where does the name part start, and has it an extension?
        mov     si,OFFSET verb_buf
        call    name_part               ; DI -> the name within it
        mov     [fp_name],di
        mov     byte ptr [fp_hasext],0
fpg_ext:
        mov     al,[di]
        or      al,al
        jz      fpg_extdone
        inc     di
        cmp     al,'.'
        jne     fpg_ext
        mov     byte ptr [fp_hasext],4  ; (".COM"'s length: fp_full)
        mov     [fp_extp],di
        mov     si,OFFSET ext_list
fpg_extok:
        cmp     byte ptr [si],0
        je      fpg_no                  ; .TXT is not a program
        push    si
        push    di
        call    stricmp
        pop     di
        pop     si
        je      fpg_extdone
        add     si,5
        jmp     fpg_extok
fpg_extdone:
        call    fp_full
        cmp     word ptr [fp_name],OFFSET verb_buf
        je      fpg_search
        jmp     fp_trydir               ; a path of its own: that directory
                                        ; and nowhere else
fpg_search:
        call    fp_trydir               ; the current directory first
        jnc     fpg_found
        mov     word ptr [fp_pathpos],0
fpg_pathnext:
        call    fp_nextpath             ; fp_dir <- the next PATH entry
        jc      fpg_no
        ; AN ENTRY ON A DRIVE THAT IS NOT THERE is said, on standard
        ; output, each time a search comes to it, as MS-DOS 6.22 says it
        ; (measured 2026-12-13: PATH Q:\;R:\;C:\ says it twice before "Bad
        ; command or file name", PATH Q:\;C:\ once before running ZY.BAT
        ; from C:\, and not at all for DIR).  It was passed over in silence.
        mov     si,OFFSET fp_dir
        call    drive_gone
        jnc     fpg_trypath
        mov     si,OFFSET msg_pathdrv
        call    puts
        jmp     fpg_pathnext
fpg_trypath:
        call    fp_trydir
        jc      fpg_pathnext
fpg_found:
        ret
fpg_no:
        stc
        ret

;---------------------------------------------------------------------
; fp_full - fp_dir <- the directory of the name in verb_buf, made full:
;           the drive, then - unless what was typed starts at the root -
;           '\', the drive's current directory and '\', then the
;           directory part as typed (verb_buf up to [fp_name]).
;
; 4B00h IS GIVEN THE PROGRAM'S FULL NAME, as MS-DOS 6.22's COMMAND.COM
; gives it, and DOS puts that name behind the program's environment,
; where a program looks for its own files: "ENVD" in C:\T is C:\T\ENVD.COM,
; "T\ENVD" from C:\ C:\T\ENVD.COM, "C:ENVD" in C:\T the same, and what
; was typed is kept, "..\ENVD" from C:\T\D being C:\T\D\..\ENVD.COM
; (measured 2026-12-23, SH61 m622E8; AFTER-REVIEW item 61 K8).  A PATH
; entry is used as it stands, "T" giving T\ENVD.COM there too.  The name
; as typed, "ENVD.COM", was given until 2026-12-23.
;
; A FULL NAME THAT WOULD BE LONGER THAN A DOS PATH (PATH_MAX - 1, with
; ".COM" and the name) - a deep current directory and a long relative
; path - is left as typed: prog_path has room for that, and DOS finds it.
; ".COM" is counted only when no extension was typed: 6.22 gives the 77
; characters "\T\...\ENVDXXXX.COM" the name C:\T\...\ENVDXXXX.COM, 79
; (measured 2026-12-23, SH61 m622RV; AFTER-REVIEW item 63 RQ1).
;---------------------------------------------------------------------
fp_full:
        mov     si,OFFSET verb_buf
        mov     di,OFFSET fp_dir
        mov     ah,19h
        int     21h                     ; AL = the current drive, 0 = A:
        cmp     byte ptr [si+1],':'
        jne     ff_drive
        lodsw                           ; "X:" typed: that drive
        call    upcase                  ; (a quoted name is as typed)
        sub     al,'A'
ff_drive:
        mov     dl,al
        add     al,'A'
        mov     ah,':'
        stosw
        cmp     byte ptr [si],'\'
        je      ff_typed                ; from the root: no directory first
        mov     al,'\'
        stosb
        push    si
        mov     si,di
        inc     dx                      ; 47h's DL: 1 = A:
        mov     ah,47h
        int     21h                     ; 64 bytes at most, and fp_dir has
        pop     si                      ; PATH_MAX past "D:\"
        jc      ff_astyped
ff_end:
        cmp     byte ptr [di],0
        je      ff_sep
        inc     di
        jmp     ff_end
ff_sep:
        cmp     byte ptr [di-1],'\'     ; the root's is there already
        je      ff_typed
        mov     al,'\'
        stosb
ff_typed:
        call    strlen                  ; CX = the rest, name and all
        add     cx,di                   ; the length of the full name with
        sub     cx,OFFSET fp_dir - 4    ; ".COM" on it...
        mov     al,[fp_hasext]
        cbw
        sub     cx,ax                   ; ...unless it has one already
        cmp     cx,PATH_MAX - 1
        ja      ff_astyped
ff_cp:
        cmp     si,[fp_name]
        je      ff_done
        movsb
        jmp     ff_cp
ff_done:
        mov     byte ptr [di],0
        ret
ff_astyped:
        mov     si,OFFSET verb_buf
        mov     di,OFFSET fp_dir
        jmp     ff_cp

;---------------------------------------------------------------------
; fp_trydir - look in fp_dir for the name.  CF clear if found.
;
; A NAME THAT WILL NOT FIT IN prog_path IS NOT IN THAT DIRECTORY.  The
; directory (fp_full's, at most PATH_MAX - 6 characters, or a PATH
; entry, at most PATH_MAX - 14), a '\', the name (up to VERB_MAX
; characters) and ".COM" could come to 138 bytes, and prog_path has
; NAME_MAX: up to 42 bytes ran on into fp_dir.  Nothing was seen to go
; wrong - fp_dir is filled again before it is read, and no DOS path is
; that long - but the copy now stops short and the next directory is
; tried, as when the name is not there (AFTER-REVIEW item 61 SQ2,
; 2026-12-23).
;---------------------------------------------------------------------
fp_trydir:
        mov     di,OFFSET prog_path
        mov     si,OFFSET fp_dir
        call    strcpy
        cmp     di,OFFSET prog_path
        je      fpt_noslash
        mov     al,[di-1]
        cmp     al,'\'
        je      fpt_noslash
        cmp     al,':'
        je      fpt_noslash
        mov     byte ptr [di],'\'
        inc     di
fpt_noslash:
        mov     si,[fp_name]
        call    strlen                  ; the name, and room after it for
        add     cx,di                   ; '.', an extension and the NUL
        cmp     cx,OFFSET prog_path + NAME_MAX - 5
        ja      fpt_none
        call    strcpy                  ; DI at its NUL
        mov     [fp_end],di
        cmp     byte ptr [fp_hasext],0
        je      fpt_each
        call    fp_exists
        jc      fpt_out
        mov     si,[fp_extp]
        jmp     short fpt_kind
fpt_each:
        mov     si,OFFSET ext_list
fpt_next:
        cmp     byte ptr [si],0
        je      fpt_none
        mov     di,[fp_end]
        mov     byte ptr [di],'.'
        inc     di
        push    si
        call    strcpy
        pop     si
        call    fp_exists
        jnc     fpt_kind
        add     si,5
        jmp     fpt_next
fpt_none:
        stc
fpt_out:
        ret
fpt_kind:
        ; SI -> the extension it was found with
        mov     byte ptr [prog_isbat],0
        mov     di,OFFSET ext_bat
        push    si
        call    stricmp
        pop     si
        jne     fpt_prog
        mov     byte ptr [prog_isbat],1
fpt_prog:
        clc
        ret

; fp_exists - CF clear if prog_path names a file
fp_exists:
        push    si
        call    set_dta
        mov     dx,OFFSET prog_path
        xor     cx,cx
        mov     ah,4Eh
        int     21h
        pop     si
        ret

; fp_nextpath - the next ';'-separated entry of PATH into fp_dir.  CF
;               when there are no more.  [fp_pathpos] is how far in.
fp_nextpath:
        push    es
        mov     si,OFFSET name_path
        call    env_find
        jc      fnp_none
        add     bx,[fp_pathpos]
fnp_skip:
        mov     al,es:[bx]
        or      al,al
        jz      fnp_none
        cmp     al,';'
        je      fnp_sep
        cmp     al,' '
        jne     fnp_copy
fnp_sep:
        inc     bx
        inc     word ptr [fp_pathpos]
        jmp     fnp_skip
fnp_copy:
        mov     di,OFFSET fp_dir
        xor     cx,cx
fnp_cp:
        mov     al,es:[bx]
        or      al,al
        jz      fnp_end
        cmp     al,';'
        je      fnp_end
        inc     bx
        inc     word ptr [fp_pathpos]
        cmp     cx,PATH_MAX - 14
        jae     fnp_cp
        mov     [di],al
        inc     di
        inc     cx
        jmp     fnp_cp
fnp_end:
        mov     byte ptr [di],0
        pop     es
        clc
        ret
fnp_none:
        pop     es
        stc
        ret

;---------------------------------------------------------------------
; exec_program - run prog_path with the arguments at [args_ptr].
;
; The tail is the text after the name exactly as it was typed, blank
; and all - "DIR /W" hands DIR " /W" and "PROG/X" hands PROG "/X" -
; and the two FCBs are its first two arguments, parsed by 29h, because
; programs from DOS 1 still read their arguments out of those.
;
; THE ARGUMENTS ARE CUT AS MS-DOS 6.22'S COMMAND.COM CUTS THEM (measured,
; K61.TXT 3: 40 tails at its prompt and in its WfW box; the kernel's
; vdm_fcbs does the same at the PM-DOS prompt): at blanks, tabs, commas,
; semicolons and equal signs, and a switch's '/' starts an argument of
; its own and is stepped over before 29h.  So "FOO\X.TXT BAR" is FOO and
; BAR, "/X FOO" is X and FOO, "FOO+BAR X" is FOO and X.  The second FCB
; went on where 29h had left the first until 2026-12-23: BAR was lost
; behind the '\', "/X" was two blanks (AFTER-REVIEW item 61 K6).  What
; 29h then makes of an argument is DOS's own.
;---------------------------------------------------------------------
exec_program:
        mov     si,[args_ptr]
        mov     di,OFFSET exec_tail+1
        xor     cx,cx
ep_tail:
        lodsb
        or      al,al
        jz      ep_tailend
        cmp     cx,TAIL_MAX
        jae     ep_tailend
        stosb
        inc     cx
        jmp     ep_tail
ep_tailend:
        mov     byte ptr [di],0Dh
        mov     [exec_tail],cl

        ; (29h writes the drive, the name and the extension, all twelve
        ; bytes, every time; nothing writes the rest of the two FCBs)
        mov     si,[args_ptr]
        mov     di,OFFSET fcb1
        call    ep_fcb                  ; SI -> the first argument
        cmp     byte ptr [si],'/'       ; past it: a switch's '/' is its
        jne     ep_fnext                ; own, and one later starts the
ep_fstep:                               ; next argument
        inc     si
ep_fnext:
        mov     al,[si]
        or      al,al
        jz      ep_fsecond
        cmp     al,'/'
        je      ep_fsecond
        call    is_dl
        jne     ep_fstep
ep_fsecond:
        mov     di,OFFSET fcb2
        call    ep_fcb

        ; (parm_block is filled once: init sets its segments)
        ; DOS 2 lost every register but CS:IP across an EXEC, SS:SP
        ; included, and nothing since has promised otherwise.
        mov     [exec_sp],sp
        mov     dx,OFFSET prog_path
        mov     bx,OFFSET parm_block
        mov     ax,4B00h
        int     21h
        cli
        mov     bx,cs
        mov     ss,bx
        mov     sp,cs:[exec_sp]
        sti
        mov     ds,bx
        mov     es,bx
        cld
        jc      ep_fail

        mov     ah,4Dh
        int     21h
        mov     [errlevel],al
        call    set_dta                 ; the child had its own
        call    set_vectors
        ; ENDED BY ^C (1) OR BY AN ABORT AT THE CRITICAL ERROR PROMPT
        ; (2): its FOR or pipeline goes with it.  The batch question is
        ; asked after a ^C only.  After an Abort a batch file goes on
        ; with its next line, under /C or not, as MS-DOS 6.22's does
        ; (S61 m622CX, m622DXN, m622DXY; AFTER-REVIEW item 61 S1).
        cmp     ah,2
        ja      ep_out                  ; 3: it stayed resident
        cmp     ah,1
        jb      ep_out                  ; 0: it ended
        mov     byte ptr [cc_broken],1
        je      ask_endbat              ; (the flags are cmp's)
ep_out:
        ret

ep_fail:
        mov     si,OFFSET msg_badcmd
        cmp     ax,2
        je      ep_say
        cmp     ax,3
        je      ep_say
        mov     si,OFFSET msg_denied
        cmp     ax,5
        jne     ep_notden
        jmp     err_line                ; (msg_denied has no line end)
ep_notden:
        mov     si,OFFSET msg_toobig
        cmp     ax,8
        je      ep_say
        mov     si,OFFSET msg_execfail
ep_say:
        jmp     puts_err

; ep_fcb - SI -> the delimiters in front of an argument (is_dl): SI past
;          them, to the argument, and 29h AL=1 from it - from past its
;          '/' for a switch - into the FCB at DI.  AX lost.
ep_fcb:
        call    skip_dl
        push    si
        cmp     byte ptr [si],'/'
        jne     epf_parse
        inc     si
epf_parse:
        mov     ax,2901h
        int     21h
        pop     si
        ret

;=====================================================================
; The ^C and critical-error handlers, and where they come home to.
;=====================================================================

;---------------------------------------------------------------------
; int23_hand - ^C.  Whose program is running decides everything.
;
; A CHILD'S: return with RETF and the carry set, which is how an INT
; 23h handler tells DOS to terminate the program - DOS then comes back
; through our EXEC and 4Dh says it was a ^C.
;
; OURS: abandon the command.  DOS calls this handler with the stack as
; it was when we made the DOS call, having finished with its own, so
; putting SP back at the top of the main loop leaves nothing of DOS's
; behind.
;---------------------------------------------------------------------
int23_hand:
        push    ax
        push    bx
        mov     ah,62h
        int     21h
        mov     ax,cs
        cmp     bx,ax
        pop     bx
        pop     ax
        je      cmd_home
        stc
        retf

;---------------------------------------------------------------------
; abort_entry - an Abort answered in one of our own commands, arrived at
;               from DOS: our PSP's terminate address points here (see
;               init), and this is where DOS sends us after it has
;               "terminated" us.  Being our own parent is what makes DOS
;               leave our memory and files alone.  The command is
;               abandoned and the loop that ran it goes on: main_loop, or
;               the innermost exec_frame - a FOR's next item, the next
;               line of a file a FOR has CALLed.
;
; NO LINE END OF ITS OWN, as MS-DOS 6.22 writes none after an Abort:
; the blank line under "Abort, Retry, Fail?a" at the prompt is the
; prompt's own (crlf_owed, set for the line that ran), and a batch file
; goes on with its next line straight under it (measured 2026-12-23,
; S61 m622DA, m622DZN).  NOR A BATCH QUESTION: a batch file goes on
; with its next line, under /C or not, as 6.22's does (S61 m622CY,
; m622DYN, m622DZN, m622FD1; AFTER-REVIEW item 61 S1).  A ^C keeps its
; question (cmd_home).
;---------------------------------------------------------------------
abort_entry:
        cli
        mov     ax,cs
        mov     ss,ax
        mov     sp,cs:[main_sp]
        cmp     word ptr cs:[ab_sp],0
        je      ae_stack
        mov     sp,cs:[ab_sp]           ; the frame's, past its exec_line
ae_stack:
        sti
        mov     ds,ax
        mov     es,ax
        cld
        call    set_vectors             ; DOS put the parent's back
        ; THE BATCH FILE ITSELF COULD NOT BE READ (bat_read): every batch
        ; file ends there, with no word and no question, as MS-DOS 6.22's
        ; does with its diskette taken out (measured 2026-12-23, S61
        ; m622BD, m622BC).  Read again, it would only be asked about again.
        cmp     byte ptr [br_live],0
        je      ae_where
        mov     byte ptr [br_live],0
        call    bat_end_all
ae_where:
        cmp     word ptr [ab_sp],0
        jne     ae_frame
        call    abandon
        jmp     main_loop
ae_frame:
        call    abandon_cmd
        stc                             ; as if what the frame called had
        jmp     ef_back                 ; returned, with CF

;---------------------------------------------------------------------
; exec_frame - exec_line with a place for abort_entry to come back to,
;              for the lines that FOR (for_run) and a file a FOR has
;              CALLed (run_until) run.  AN ABORT IN OUR OWN COMMAND THERE
;              ENDS THAT COMMAND ONLY: the FOR goes on with its next item,
;              the CALLed file with its next line, as MS-DOS 6.22's do
;              (measured 2026-12-23: FOR %%A IN (1 2) DO DIR A: asks twice
;              and goes on, S61 m622FC1, FD1; FOR ... DO CALL Z3.BAT runs
;              Z3.BAT's line after its DIR A:, twice, m622FC2, FD2).  The
;              old build made that Abort a Fail, and the loop went on that
;              way.  Frames nest; main_loop runs outside them all (ab_sp
;              0).  SI -> the line, as for exec_line; no register is kept.
; frame_call - the same for the routine at BX: CF when an Abort ended
;              it (abandon_cmd), or as the routine left it.  AX is lost;
;              the routine gets the other registers as they were.  FOR's
;              4Eh and 4Fh are made in one (for_find).
;---------------------------------------------------------------------
exec_frame:
        mov     bx,OFFSET exec_line
frame_call:
        push    word ptr [ab_sp]
        push    word ptr [ab_rd]
        push    word ptr [ab_pipe]
        mov     ax,[rd_depth]           ; what is in force now stays
        mov     [ab_rd],ax
        mov     al,[pb_live]
        shl     al,1
        or      al,[pa_live]
        xor     ah,ah
        mov     [ab_pipe],ax
        mov     [ab_sp],sp
        call    bx
ef_back:
        pop     word ptr [ab_pipe]
        pop     word ptr [ab_rd]
        pop     word ptr [ab_sp]
        ret

;---------------------------------------------------------------------
; cmd_home - abandon the command and go back to the loop, asking the
;            batch question on the way if a batch file is running.
;---------------------------------------------------------------------
cmd_home:
        cli
        mov     ax,cs
        mov     ss,ax
        mov     sp,cs:[main_sp]
        sti
        mov     ds,ax
        mov     es,ax
        cld
        call    abandon
        call    crlf
        call    ask_endbat
        mov     byte ptr [crlf_owed],0  ; the line end above is the one 6.22
        jmp     main_loop               ; writes after a ^C: one blank line
                                        ; under "^C" (SHELL3 q\m6r3)

;---------------------------------------------------------------------
; abandon     - undo everything a command in progress may have left: the
;               files it had open, the redirections in force, the pipe
;               files, the memory it borrowed, the DTA, and every FOR.
; abandon_cmd - the same for the command an exec_frame ran, leaving what
;               was there when the frame began: the redirections below
;               ab_rd, the pipe files ab_pipe names, and the FORs.
;---------------------------------------------------------------------
abandon:
        xor     eax,eax
        mov     [for_active],al
        mov     dword ptr [ab_rd],eax   ; and ab_pipe
        call    abandon_cmd
        jmp     for_unpark

abandon_cmd:
        mov     byte ptr [call_flag],0
        mov     byte ptr [br_live],0    ; (h_bat is closed below)
        mov     si,OFFSET open_hdls
        mov     cx,OPEN_SLOTS
ab_close:
        mov     bx,[si]
        cmp     bx,-1
        je      ab_nc
        mov     ah,3Eh
        int     21h
        mov     word ptr [si],-1
ab_nc:
        add     si,2
        loop    ab_close
        mov     ax,[ab_rd]              ; from the inside out
        call    rd_unwind
ab_pa:
        test    byte ptr [ab_pipe],1
        jnz     ab_pb
        cmp     byte ptr [pa_live],0
        je      ab_pb
        mov     dx,OFFSET pa_name
        mov     ah,41h
        int     21h
        mov     byte ptr [pa_live],0
ab_pb:
        test    byte ptr [ab_pipe],2
        jnz     ab_mem
        cmp     byte ptr [pb_live],0
        je      ab_mem
        mov     dx,OFFSET pb_name
        mov     ah,41h
        int     21h
        mov     byte ptr [pb_live],0
ab_mem:
        call    work_free
        jmp     set_dta

;---------------------------------------------------------------------
; ask_endbat - "Terminate batch job (Y/N)?", if a batch file is running.
;---------------------------------------------------------------------
ask_endbat:
        cmp     word ptr [bat_depth],0
        je      aeb_out
        ; UNDER /C THERE IS NO QUESTION: the batch file ends.  That is
        ; 6.22's ContC (SingleCom set, straight to ContCTerm), and the
        ; /C command ends with it.
        cmp     byte ptr [single_mode],SM_DONE
        je      aeb_end
        ; ...AND WHAT WAS TYPED AHEAD DOES NOT ANSWER IT.  6.22 asks with
        ; 0C01h, flushing the keyboard before it reads, so a key pressed
        ; before the question was on the screen cannot end the batch.
        mov     ax,0C00h
        int     21h
        mov     si,OFFSET msg_termbat
        call    ask_yn_err
        cmp     al,'Y'
        jne     aeb_out
aeb_end:
        call    bat_end_all
aeb_out:
        ret

;---------------------------------------------------------------------
; int24_hand - Abort, Retry, Ignore, Fail?
;
; ONLY 01h-0Ch MAY BE CALLED HERE, which is DOS's rule and not ours:
; the handler runs inside DOS, on DOS's own stack.  Those functions
; read and write standard input and output - which the command that
; hit the error may well have redirected to a file on the very disk
; that failed.  So, as DOS's COMMAND.COM did, the current program's
; handles 0 and 1 are pointed at OUR standard error for the length of
; the question (savhand/resthand), and put back after.
;
; ABORT IS ABORT, in our own commands as in a child's.  A child ends and
; our EXEC returns; in one of ours DOS "terminates" the shell, which is
; its own parent, and so is sent to abort_entry with its memory and
; files kept: one question, then the prompt, as MS-DOS 6.22's DIR A:
; with no diskette (H57 d622b; S61 m622DA, m622DS).  Until 2026-12-23
; the answer was made a Fail where Fail was allowed, so that the shell
; would not be terminated: DIR A: then asked four times and said
; "Stopped by Fail", and an Abort of a write said "Stopped by Fail"
; (AFTER-REVIEW item 61 N7, N2).  A box's RMDOS keeps the handles and
; memory of a process that is its own parent since item 61's B5
; (2026-12-22), as DOS does.
;---------------------------------------------------------------------
int24_hand:
        sti
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        push    ds
        push    es
        push    cs
        pop     ds
        cld
        mov     [ce_flags],ah
        mov     [ce_drive],al
        mov     [ce_code],di
        mov     [ce_devoff],si
        mov     [ce_devseg],bp

        cmp     byte ptr [crit_fail],0  ; COMMAND /F: never ask
        je      ce_ask
        mov     al,3
        test    byte ptr [ce_flags],CE_FAIL_OK
        jnz     ce_answer
        mov     al,2
        jmp     ce_answer

ce_ask:
        call    savhand
        ; A LINE END BEFORE THE MESSAGE, always, as MS-DOS 6.22 and
        ; Windows 98 write theirs (measured 2026-12-09, SHELL3 q\m6c1,
        ; m6q5, w98q5): a blank line under a finished line, the next line
        ; under a half-written one.
        mov     si,OFFSET ce_crlf
        call    ce_puts
        mov     bx,[ce_code]
        xor     bh,bh
        cmp     bl,CE_MAXCODE
        jbe     ce_known
        mov     bl,0Ch
ce_known:
        shl     bx,1
        mov     si,[ce_msgs+bx]
        call    ce_puts
        mov     si,OFFSET ce_reading
        test    byte ptr [ce_flags],CE_WRITE
        jz      ce_rw
        mov     si,OFFSET ce_writing
ce_rw:
        call    ce_puts
        test    byte ptr [ce_flags],CE_NOTDISK
        jz      ce_disk
        les     di,dword ptr [ce_devoff]
        test    byte ptr es:[di+5],80h  ; a character device: its name
        jz      ce_disk
        mov     si,OFFSET ce_device
        call    ce_puts
        mov     cx,8
ce_devname:
        mov     dl,es:[di+0Ah]
        cmp     dl,' '
        je      ce_nl
        mov     ah,02h
        int     21h
        inc     di
        loop    ce_devname
        jmp     short ce_nl
ce_disk:
        mov     si,OFFSET ce_drvword
        call    ce_puts
        mov     dl,[ce_drive]
        add     dl,'A'
        mov     ah,02h
        int     21h
ce_nl:
        push    cs
        pop     es
        mov     si,OFFSET ce_crlf
        call    ce_puts

        ; the question, with only the answers AH allows
ce_question:
        mov     si,OFFSET ce_abort
        call    ce_puts
        test    byte ptr [ce_flags],CE_RETRY_OK
        jz      ce_q2
        mov     si,OFFSET ce_retry
        call    ce_puts
ce_q2:
        test    byte ptr [ce_flags],CE_IGNORE_OK
        jz      ce_q3
        mov     si,OFFSET ce_ignore
        call    ce_puts
ce_q3:
        test    byte ptr [ce_flags],CE_FAIL_OK
        jz      ce_q4
        mov     si,OFFSET ce_fail
        call    ce_puts
ce_q4:
        mov     si,OFFSET ce_query
        call    ce_puts
        ; EVERY KEY IS SHOWN AS TYPED, and one that is not an answer
        ; offered gets the question again on the next line, as MS-DOS
        ; 6.22 asks it (measured 2026-12-09: "Abort, Retry, Ignore,
        ; Fail?x", then the question again).  An extended key is one key:
        ; its scan code is read too, and a blank shown for the pair.
        mov     ah,08h
        int     21h
        mov     dl,al                   ; DL = the key as typed
        or      al,al
        jnz     ce_keyin
        mov     ah,08h
        int     21h
        mov     dl,' '
        jmp     short ce_nokey
ce_keyin:
        call    upcase
        mov     ah,[ce_flags]
        mov     bl,2
        cmp     al,'A'
        je      ce_keyok
        mov     bl,1
        cmp     al,'R'
        jne     ce_notr
        test    ah,CE_RETRY_OK
        jnz     ce_keyok
        jmp     short ce_nokey
ce_notr:
        xor     bl,bl
        cmp     al,'I'
        jne     ce_noti
        test    ah,CE_IGNORE_OK
        jnz     ce_keyok
        jmp     short ce_nokey
ce_noti:
        mov     bl,3
        cmp     al,'F'
        jne     ce_nokey
        test    ah,CE_FAIL_OK
        jnz     ce_keyok
ce_nokey:
        cmp     dl,08h                  ; Backspace: 6.22's echo steps back
        je      ce_nobs                 ; onto the '?', which stays, and
        mov     ah,02h                  ; the line end follows - the same
        int     21h                     ; screen as writing nothing, where
ce_nobs:                                ; PM-DOS's 02h rubs the '?' out
        mov     si,OFFSET ce_crlf
        call    ce_puts
        jmp     ce_question
ce_keyok:
        mov     ah,02h
        int     21h
        mov     si,OFFSET ce_crlf
        call    ce_puts
        call    resthand
        mov     al,bl                   ; the answer, as given
ce_answer:
        pop     es
        pop     ds
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        iret

; ce_puts - ASCIIZ at SI, through 02h: the only output allowed here
ce_puts:
        push    ax
        push    dx
cep_loop:
        mov     dl,[si]
        or      dl,dl
        jz      cep_out
        mov     ah,02h
        int     21h
        inc     si
        jmp     cep_loop
cep_out:
        pop     dx
        pop     ax
        ret

; savhand - the current program's handles 0 and 1 -> our standard error
savhand:
        push    ax
        push    bx
        push    si
        push    es
        mov     ah,62h
        int     21h
        mov     es,bx
        les     si,es:[PSP_JFTPTR]
        mov     word ptr [ce_jft],si
        mov     word ptr [ce_jft+2],es
        mov     ax,es:[si]
        mov     [ce_save01],ax
        push    es
        les     bx,ds:[PSP_JFTPTR]      ; ours
        mov     al,es:[bx+2]
        pop     es
        mov     ah,al
        mov     es:[si],ax
        pop     es
        pop     si
        pop     bx
        pop     ax
        ret

; resthand - and back
resthand:
        push    ax
        push    si
        push    es
        les     si,dword ptr [ce_jft]
        mov     ax,[ce_save01]
        mov     es:[si],ax
        pop     es
        pop     si
        pop     ax
        ret

;---------------------------------------------------------------------
; set_vectors - INT 23h and 24h are ours.  Again after every program:
;               DOS restores them from the child's PSP, which is right,
;               but a child that hooked them and never went through
;               termination would leave them pointing at nothing.
;---------------------------------------------------------------------
set_vectors:
        push    ax
        push    dx
        mov     dx,OFFSET int23_hand
        mov     ax,2523h
        int     21h
        mov     dx,OFFSET int24_hand
        mov     ax,2524h
        int     21h
        pop     dx
        pop     ax
        ret

; set_dta - the DTA back to ours
set_dta:
        push    ax
        push    dx
        mov     dx,OFFSET dta
        mov     ah,1Ah
        int     21h
        pop     dx
        pop     ax
        ret

;=====================================================================
; Output.  Everything goes through handle 1 with 40h, which is what
; makes > work on it.
;=====================================================================

; putc - AL to standard output.  Everything preserved.
putc:
        push    cx
        push    dx
        mov     [pc_byte],al
        mov     dx,OFFSET pc_byte
        mov     cx,1
        call    out_w
        pop     dx
        pop     cx
        ret

;---------------------------------------------------------------------
; out_w - CX bytes at DS:DX to standard output (putc, puts, puts_n).
;         Everything preserved.
;
; A WRITE THERE THAT INT 24h'S FAIL ENDED ENDS THE COMMAND'S OUTPUT at
; the end of that line, as MS-DOS 6.22's COMMAND.COM stops (measured
; 2026-12-08, a printer that is off): the line's end is still written -
; "ECHO X > PRN" asks twice, for "X " and for the line end, VER once, for
; its opening blank line - and then nothing more is, and fail_note says
; "Fail on INT 24".  What comes between on that line is not tried.
; Until then every write was asked about in turn: VER > PRN asked eight
; times.  exec_simple starts each command with output on, main_loop the
; prompt.  TYPE writes for itself, and 6.22's TYPE says nothing after a
; Fail either.
;---------------------------------------------------------------------
out_w:
        cmp     byte ptr cs:[out_stop],0
        jne     ow_out
        jcxz    ow_out
        push    ax
        push    bx
        push    si
        mov     si,dx
        add     si,cx                   ; SI -> past the last byte
        cmp     byte ptr cs:[out_fail],0
        je      ow_write
        cmp     byte ptr [si-1],10      ; after a Fail only the line end
        jne     ow_done                 ; is tried
ow_write:
        mov     bx,1
        mov     ah,40h
        int     21h
        jnc     ow_wrote
        mov     byte ptr cs:[out_fail],1
ow_wrote:
        cmp     byte ptr cs:[out_fail],0
        je      ow_done
        cmp     byte ptr [si-1],10      ; the line is finished
        jne     ow_done
        xor     si,si
        call    fail_note
        jc      ow_stop
        mov     byte ptr cs:[out_fail],0   ; not a Fail: output goes on
        jmp     short ow_done
ow_stop:
        mov     byte ptr cs:[out_stop],1
ow_done:
        pop     si
        pop     bx
        pop     ax
ow_out:
        ret

; puts - the ASCIIZ at DS:SI.  Everything preserved.
; puts_err - the same, to standard error.  EVERY ERROR MESSAGE GOES
;            THERE, as DOS 6's did (its CError path is Std_EPrintf):
;            "Bad command or file name" is not part of a command's
;            output and must not land in the file it was redirected to.
puts_err:
        push    ax
        push    bx
        mov     bx,2
        jmp     short pts_h
puts:
        push    ax
        push    bx
        mov     bx,1
pts_h:
        push    cx
        push    dx
        push    di
        mov     di,si
        xor     cx,cx
pts_len:
        cmp     byte ptr [di],0
        je      pts_go
        inc     di
        inc     cx
        jmp     pts_len
pts_go:
        jcxz    pts_out
        mov     dx,si
        cmp     bx,1
        jne     pts_raw
        call    out_w                   ; standard output: see out_w
        jmp     short pts_out
pts_raw:
        mov     ah,40h
        int     21h
pts_out:
        pop     di
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

; puts_n - CX bytes at DS:SI
puts_n:
        push    dx
        mov     dx,si
        call    out_w
        pop     dx
        ret

crlf:
        push    si
        mov     si,OFFSET str_crlf
        call    puts
        pop     si
        ret

;---------------------------------------------------------------------
; fail_note - after a call that failed: when it failed because INT 24h
;             was answered Fail (59h: 83), "Fail on INT 24" on standard
;             error - with " - " and the name at SI after it when SI is
;             not 0 - and CF set.  CF clear: some other error, and
;             nothing said.  MS-DOS 6.22 reports a Fail so after ECHO,
;             COPY and MD (measured 2026-12-08: "ECHO X > PRN" to a
;             printer that is off, COPY and MD onto a write-protected
;             diskette), in those words: "Fail on INT 24 - A:\X" (NAMES.TXT
;             part 2).  It said "Stopped by Fail" until 2026-12-23
;             (AFTER-REVIEW item 61 SQ1).  Every register kept.
;
;             A NETWORK DRIVE WHOSE SERVER IS GONE (A10, 2026-12-08): the
;             DOS answers each call with one of its own codes (5, 3, 18)
;             and keeps the redirector's 54 for 59h - MS-DOS under Windows
;             for Workgroups, and PM-DOS's kernel (KERN3\A10-INTERFACE.
;             TXT).  The command's own message would say "Access denied"
;             or "File not found" of a file that may well be there; 59h's
;             54 is said instead (msg_netgone, no name), and [fn_net] set.
;---------------------------------------------------------------------
fail_note:
        pusha
        call    ask59
        cmp     ax,54                   ; a network drive's server is gone
        je      fno_net                 ; (A10, above)
        cmp     ax,83
        jne     fno_not
        push    ds                      ; the messages and the names are
        push    cs                      ; ours, whatever DS the caller had
        pop     ds
        mov     si,OFFSET msg_failed
        call    puts_err
        mov     bp,sp
        mov     si,[bp+4]               ; pusha's SI, past the DS pushed
        or      si,si
        jz      fno_end
        push    si
        mov     si,OFFSET msg_faildash
        call    puts_err
        pop     si
        call    puts_err
fno_end:
        call    crlf_err
        pop     ds
        popa
        stc
        ret
fno_net:
        ; with no name and no more from the command: MS-DOS 6.22's
        ; COMMAND.COM says its "Extended Error 54" alone after DIR's
        ; volume line, TYPE, COPY (no count), DEL, REN, MD, RD and CD
        ; (measured under Windows for Workgroups, 2026-12-08)
        push    ds
        push    cs
        pop     ds
        mov     si,OFFSET msg_netgone
        call    puts_err
        call    crlf_err
        mov     byte ptr [fn_net],1     ; (COPY: no count after it)
        pop     ds
        popa
        stc
        ret
fno_not:
        popa
        clc
        ret

; ask59 - AX = the extended error 59h holds (the last call that failed);
;         every other register kept (59h loses BX, CX, DX, SI, DI, BP,
;         DS and ES)
ask59:
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        push    ds
        push    es
        mov     ah,59h
        xor     bx,bx
        int     21h
        pop     es
        pop     ds
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        ret

; drive_gone - SI -> a path.  CF when it starts with a drive ("X:") that
;              is not there: 47h fails for it, which asks no server (as
;              DIR finds out, LISTDIR.INC).  Every register kept.
drive_gone:
        push    ax
        push    dx
        push    si
        cmp     byte ptr [si+1],':'
        clc
        jne     dg_out                  ; no drive named: the current one
        mov     dl,[si]
        call    upcase_dl
        sub     dl,'A' - 1
        mov     si,OFFSET pm_cwd
        mov     ah,47h
        int     21h                     ; CF: no such drive
dg_out:
        pop     si
        pop     dx
        pop     ax
        ret

crlf_err:
        push    si
        mov     si,OFFSET str_crlf
        call    puts_err
        pop     si
        ret

; putc_err - AL to standard error
putc_err:
        push    si
        mov     [pce_buf],al
        mov     si,OFFSET pce_buf
        call    puts_err
        pop     si
        ret

; putsp - CX blanks
putsp:
        jcxz    psp_out
        push    ax
        push    cx
psp_loop:
        mov     al,' '
        call    putc
        loop    psp_loop
        pop     cx
        pop     ax
psp_out:
        ret

;---------------------------------------------------------------------
; Numbers.
;
; fmt_num - EAX in decimal at num_buf, with the country's thousands
;           separator if [fn_sep] says so.  SI -> the digits, CX = how
;           many characters.
; put_num - the same, printed right-justified in a field of BX.
; put_numw - put_num for EDX:EAX: DIR's free space, which on a network
;           share or a large disk is more than 32 bits of bytes.
; put_dec - EAX, plain, no field.
; put_2d  - AL as two digits, zero-filled.
;---------------------------------------------------------------------
fmt_num:
        mov     dword ptr [fn_hi],0
fmt_numw:                               ; EDX:EAX, [fn_hi] = EDX already
        push    eax
        push    edx
        push    ebx
        push    di
        push    bp
        mov     di,OFFSET num_end - 1
        mov     byte ptr [di],0
        xor     cx,cx                   ; characters
        xor     bp,bp                   ; digits since the last separator
        mov     ebx,10
fn_digit:
        push    eax                     ; EDX:EAX / 10 as two 32-bit
        mov     eax,[fn_hi]             ; divisions: the high half,
        xor     edx,edx
        div     ebx
        mov     [fn_hi],eax
        pop     eax                     ; then its remainder and the low
        div     ebx
        cmp     bp,3
        jne     fn_nosep
        cmp     byte ptr [fn_sep],0
        je      fn_nosep
        dec     di
        push    ax
        mov     al,[ctry_thou]
        mov     [di],al
        pop     ax
        inc     cx
        xor     bp,bp
fn_nosep:
        add     dl,'0'
        dec     di
        mov     [di],dl
        inc     cx
        inc     bp
        or      eax,eax
        jnz     fn_digit
        cmp     dword ptr [fn_hi],0
        jne     fn_digit
        mov     si,di
        pop     bp
        pop     di
        pop     ebx
        pop     edx
        pop     eax
        ret

put_numw:
        push    cx
        push    si
        mov     [fn_hi],edx
        call    fmt_numw
        jmp     short pnm_pad
put_num:
        push    cx
        push    si
        call    fmt_num
pnm_pad:
        push    cx
        neg     cx
        add     cx,bx
        jle     pnm_nopad
        call    putsp
pnm_nopad:
        pop     cx
        call    puts_n
        pop     si
        pop     cx
        ret

put_dec:
        push    cx
        push    si
        push    word ptr [fn_sep]
        mov     byte ptr [fn_sep],0
        call    fmt_num
        call    puts_n
        pop     word ptr [fn_sep]
        pop     si
        pop     cx
        ret

put_2d:
        push    ax
        aam                             ; AH = tens, AL = units
        xchg    al,ah
        add     ax,'00'
        call    putc
        mov     al,ah
        call    putc
        pop     ax
        ret

;=====================================================================
; Strings and characters.
;=====================================================================

; upcase - AL to upper case (ASCII only - the country table's case map
;          is a far call nobody on a DOS 6 machine would notice missing)
upcase:
        cmp     al,'a'
        jb      uc_out
        cmp     al,'z'
        ja      uc_out
        sub     al,20h
uc_out:
        ret

; is_dl - ZF if AL is one of DOS's argument delimiters
is_dl:
        cmp     al,' '
        je      idl_out
        cmp     al,9
        je      idl_out
        cmp     al,','
        je      idl_out
        cmp     al,';'
        je      idl_out
        cmp     al,'='
idl_out:
        ret

; skip_bl - SI past blanks and tabs
skip_bl:
        cmp     byte ptr [si],' '
        je      sb_step
        cmp     byte ptr [si],9
        jne     sb_out
sb_step:
        inc     si
        jmp     skip_bl
sb_out:
        ret

; skip_dl - SI past every delimiter
skip_dl:
        mov     al,[si]
        or      al,al
        jz      sd_out
        call    is_dl
        jne     sd_out
        inc     si
        jmp     skip_dl
sd_out:
        ret

; strcpy - ASCIIZ from SI to DI.  DI is left ON the copied NUL, so a
;          second strcpy appends.  SI after the source's NUL.
strcpy:
        lodsb
        mov     [di],al
        or      al,al
        jz      scp_out
        inc     di
        jmp     strcpy
scp_out:
        ret

; strlen - CX = length of the ASCIIZ at SI
strlen:
        push    si
        xor     cx,cx
sl_loop:
        cmp     byte ptr [si],0
        je      sl_out
        inc     si
        inc     cx
        jmp     sl_loop
sl_out:
        pop     si
        ret

; colon_cut - the ASCIIZ name at SI as MS-DOS 6.22's DEL and REN read a
;             name (measured 2026-12-07): ':'s in front of it are dropped
;             (":D7" is D7), and it ends at a ':' past the drive's own,
;             whatever follows ("DEL FOO:" is FOO, "D1::" D1, "D3:X" D3,
;             "D5:.TXT" D5; "REN R3:X R4" renames R3).  A bare "X:" is
;             still a drive.  In place; every register kept.  Until then
;             "DEL FOO:" here was "FOO:*.*", and asked whether to delete
;             every file in the current directory.  (COPY's items end at
;             such a ':' in cp_parse, and a redirection's name loses one
;             in rd_name.)
colon_cut:
        push    ax
        push    cx
        push    di
        push    si
ccu_lead:
        cmp     byte ptr [si],':'
        jne     ccu_led
        inc     si
        jmp     ccu_lead
ccu_led:
        pop     di                      ; the text moves back over them
        push    di
        cmp     si,di
        je      ccu_scan
        call    strcpy
ccu_scan:
        pop     si
        push    si
        xor     cx,cx
ccu_lp:
        mov     al,[si]
        or      al,al
        jz      ccu_out
        cmp     al,':'
        jne     ccu_next
        cmp     cx,2                    ; the second character's is a drive's
        jb      ccu_next
        mov     byte ptr [si],0
        jmp     short ccu_out
ccu_next:
        inc     si
        inc     cx
        jmp     ccu_lp
ccu_out:
        pop     si
        pop     di
        pop     cx
        pop     ax
        ret

; stricmp - ZF if the ASCIIZ at SI and DI are equal, case ignored
stricmp:
        push    ax
sic_loop:
        mov     al,[si]
        call    upcase
        mov     ah,al
        mov     al,[di]
        call    upcase
        cmp     al,ah
        jne     sic_out
        or      al,al
        jz      sic_out
        inc     si
        inc     di
        jmp     sic_loop
sic_out:
        pop     ax
        ret

;---------------------------------------------------------------------
; word_is - ZF if the text at SI starts with the ASCIIZ word at DI (in
;           upper case) followed by something that ends a word.  SI is
;           advanced past the word when it matches.
;---------------------------------------------------------------------
word_is:
        push    si
        push    ax
wi_loop:
        mov     al,[di]
        or      al,al
        jz      wi_end
        mov     ah,al
        mov     al,[si]
        call    upcase
        cmp     al,ah
        jne     wi_no
        inc     si
        inc     di
        jmp     wi_loop
wi_end:
        mov     al,[si]
        or      al,al
        jz      wi_yes
        call    is_dl
        je      wi_yes
        cmp     al,'/'
        je      wi_yes
wi_no:
        pop     ax
        pop     si
        or      sp,sp                   ; NZ
        ret
wi_yes:
        pop     ax
        add     sp,2                    ; keep the advanced SI
        cmp     ax,ax                   ; ZF
        ret

;---------------------------------------------------------------------
; name_part - DI -> the last component of the path at SI: after the
;             last '\' or ':', or SI itself.
;---------------------------------------------------------------------
name_part:
        mov     di,si
        push    si
np_loop:
        lodsb
        or      al,al
        jz      np_out
        cmp     al,'\'
        je      np_mark
        cmp     al,':'
        jne     np_loop
np_mark:
        mov     di,si
        jmp     np_loop
np_out:
        pop     si
        ret

; has_wild - CF if the ASCIIZ at SI has * or ? in it
has_wild:
        push    si
        push    ax
hw_loop:
        lodsb
        or      al,al
        jz      hw_no
        cmp     al,'*'
        je      hw_yes
        cmp     al,'?'
        jne     hw_loop
hw_yes:
        stc
        jmp     short hw_out
hw_no:
        clc
hw_out:
        pop     ax
        pop     si
        ret

;---------------------------------------------------------------------
; get_arg - the next argument at SI into the buffer at DI (at most
;           PATH_MAX - 1 characters), ended by a delimiter or a '/'.
;           SI is left after it; CX = its length (0: there was none).
;
; A NAME MAY BE QUOTED, as Windows 95's COMMAND.COM reads one in a batch
; file, at its prompt and after /C (Windows 98 SE measured, 2026-12-07
; and -08): a '"' anywhere opens or closes a quoted span, nothing inside
; one ends the argument, a span nobody closes runs to the end of the
; line, and the quotes themselves are dropped - TYPE "Long Directory
; Name\A.BAS", TYPE "A".TXT, MD Q"D (QD), TYPE "" ("Required parameter
; missing").  [ga_quoted] says whether there was a quote (see q_short).
; Until 2026-12-08 a quote at the prompt was an ordinary character.
;
; WHERE THE ITEM'S TEXT BEGINS AND ENDS is kept for parse_err: [ga_from]
; and [ga_to].  Straight on from the item before (SI where the last call
; left it), the delimiters there went with that item and the text starts
; after them; anywhere else it starts at SI, blanks and all - the blank
; after the command's name is the first item's.  That is the text MS-DOS
; 6.22's parser quotes (measured 2026-12-13: "MD X1 X2" is "Too many
; parameters - X2", "VER  X" "... -   X").  dispatch starts each command
; with [ga_to] = 0, which no text is at.
;---------------------------------------------------------------------
get_arg:
        cmp     si,[ga_to]
        jne     ga_start
        call    skip_dl
ga_start:
        mov     [ga_from],si
        call    skip_dl
        push    di
        push    dx
        xor     cx,cx
        xor     dx,dx                   ; DL = inside quotes, DH = quoted
ga_loop:
        mov     al,[si]
        or      al,al
        jz      ga_end
        cmp     al,'"'
        jne     ga_qin
        xor     dl,1
        mov     dh,1
        inc     si
        jmp     ga_loop
ga_qin:
        or      dl,dl
        jz      ga_unq
        inc     si                      ; inside quotes: part of the name
        cmp     cx,PATH_MAX - 1
        jae     ga_cut
        mov     [di],al
        inc     di
        inc     cx
        jmp     ga_loop
ga_cut:
        ; NO ROOM FOR THE REST, and a name cut to fit would be some other
        ; file - "DEL" of one could delete it.  Its last character becomes
        ; a '"', which no DOS takes in a name, so whatever the command
        ; does with it fails ("File not found").  Until 2026-12-07 the
        ; name was cut short and used.
        mov     byte ptr [di-1],'"'
        jmp     ga_loop
ga_unq:
        call    is_dl
        je      ga_end
        cmp     al,'/'
        jne     ga_take
        or      cx,cx                   ; a '/' ends a word, and starts
        jnz     ga_end                  ; a switch that is a word itself
ga_take:
        inc     si
        cmp     cx,PATH_MAX - 1
        jae     ga_cut
        mov     [di],al
        inc     di
        inc     cx
        cmp     al,'/'                  ; "/X": the switch letter too
        jne     ga_loop
        mov     al,[si]
        or      al,al
        jz      ga_end
        inc     si
        mov     [di],al
        inc     di
        inc     cx
        ; and "/A:HS" - a switch's own argument, up to the next word
ga_swarg:
        mov     al,[si]
        or      al,al
        jz      ga_end
        call    is_dl
        je      ga_end
        cmp     al,'/'
        je      ga_end
        inc     si
        cmp     cx,PATH_MAX - 1
        jae     ga_swcut
        mov     [di],al
        inc     di
        inc     cx
        jmp     ga_swarg
ga_swcut:
        mov     byte ptr [di-1],'"'     ; as ga_cut: "Invalid switch"
        jmp     ga_swarg
ga_end:
        mov     byte ptr [di],0
        mov     [ga_quoted],dh
        mov     [ga_to],si
        pop     dx
        pop     di
        ret

;---------------------------------------------------------------------
; Messages about an item, as MS-DOS 6.22 says them: the message, " - "
; and the item, then CR LF, all on standard error.  Every register kept.
;
; parse_err - SI -> the message (no line end).  The item is the one
;             get_arg read last, as it stands in the line: from [ga_from]
;             to past the delimiters after it ("REN /X A.TXT C.TXT" is
;             "Invalid switch -  /X ", measured 2026-12-13).
; err_named - SI -> the message, DI -> the item, ASCIIZ.
; err_span  - SI -> the message, DI -> the item, CX bytes of it.
; err_line  - SI -> a message with no line end: it and CR LF.
;---------------------------------------------------------------------
parse_err:
        push    ax
        push    cx
        push    di
        push    si
        mov     si,[ga_to]
        call    skip_dl
        mov     cx,si
        mov     di,[ga_from]
        sub     cx,di
        pop     si
        call    err_span
        pop     di
        pop     cx
        pop     ax
        ret

err_named:
        push    cx
        push    si
        mov     si,di
        call    strlen
        pop     si
        call    err_span
        pop     cx
        ret

err_span:
        pusha
        call    puts_err
        mov     si,OFFSET msg_faildash
        call    puts_err
        jcxz    esn_end
        mov     dx,di
        mov     bx,2
        mov     ah,40h
        int     21h
esn_end:
        call    crlf_err
        popa
        ret

err_line:
        call    puts_err
        jmp     crlf_err

;---------------------------------------------------------------------
; q_short - SI -> a name that came out of quotes, in a
;           buffer of CX bytes.  Its 8.3 form goes in its place when the
;           DOS can say what that is (7160h CL=1), because every command
;           here works through the classic calls and 4Eh matches only
;           8.3 names: DEL "Joined File.TXT" finds C:\QT\JOINED~1.TXT.
;           A name that is not there, or whose last part is a pattern,
;           is left as typed - the classic calls find long directories
;           on the way, so DEL "Long Directory Name\*.TXT" works and
;           shows the names as typed - unless AL = 1: then the
;           directories before the last part take their 8.3 form, for
;           DIR, whose "Directory of" comes from 60h, and 60h answers
;           only for 8.3 directories ("Long Directory Name\*.TXT" is
;           C:\QT\LONGDI~1\*.TXT).  A device's answer ("C:/NUL"), an
;           answer that will not fit, and a DOS without 7160h leave the
;           name as it was, and so does a name that is 8.3 all through
;           (q_plain): COPY "A.TXT" + "B.TXT" X shows A.TXT and B.TXT as
;           they were typed.  Every register kept.
;---------------------------------------------------------------------
q_short:
        pusha
        call    q_plain
        jnc     qs_out
        mov     [qs_dirsok],al
        mov     [qs_name],si
        mov     [qs_size],cx
        call    name_part               ; DI -> the last part
        mov     [qs_last],di
        push    si
        mov     si,di
        call    has_wild
        pop     si
        jc      qs_dirs                 ; a pattern: the directories only
        call    qs_ask
        jc      qs_dirs
        jmp     short qs_put
qs_dirs:
        ; the directories before the last part, for DIR - when there are
        ; any, and they are more than "\" or "X:\", which have no other
        ; form
        cmp     byte ptr [qs_dirsok],0
        je      qs_out
        mov     di,[qs_last]
        cmp     di,si
        je      qs_out
        cmp     byte ptr [di-1],'\'
        jne     qs_out                  ; "X:NAME": a drive's own place
        lea     ax,[si+1]
        cmp     di,ax
        je      qs_out                  ; "\NAME"
        cmp     byte ptr [di-2],':'
        je      qs_out                  ; "X:\NAME"
        mov     byte ptr [di-1],0       ; the directories alone...
        call    qs_ask
        mov     byte ptr [di-1],'\'     ; (MOV keeps the flags)
        jc      qs_out
        ; ...then "\" and the last part after them, in ctn_buf
        push    si
        mov     si,OFFSET ctn_buf
        call    strlen
        mov     bx,cx                   ; BX = the directories' length
        mov     si,[qs_last]
        call    strlen
        add     cx,bx
        add     cx,2                    ; the '\' and the NUL
        cmp     cx,CTN_MAX
        pop     si
        ja      qs_out
        mov     di,OFFSET ctn_buf
        add     di,bx
        mov     byte ptr [di],'\'
        inc     di
        push    si
        mov     si,[qs_last]
        call    strcpy
        pop     si
qs_put:
        ; the answer in ctn_buf over the name, if it fits
        push    si
        mov     si,OFFSET ctn_buf
        call    strlen
        pop     si
        inc     cx                      ; and its NUL
        cmp     cx,[qs_size]
        ja      qs_out
        mov     di,si
        mov     si,OFFSET ctn_buf
        call    strcpy
qs_out:
        popa
        ret

; q_plain - CF clear when every part of the path at SI is an 8.3 name
;           as it stands: up to 8 characters, then at most one dot and 3
;           more (or "." or ".."), and no blank and none of + , ; = [ ]
;           in it.  Wildcards count as characters.  Every register kept.
q_plain:
        push    ax
        push    bx
        push    cx
        push    si
qpl_part:
        xor     bx,bx                   ; BX = characters in this field
        xor     cx,cx                   ; CL = dots, CH = 1 after a character
qpl_lp:
        lodsb
        or      al,al
        jz      qpl_yes
        cmp     al,'\'
        je      qpl_part
        cmp     al,'/'
        je      qpl_part
        cmp     al,':'
        je      qpl_part
        cmp     al,'.'
        je      qpl_dot
        push    di
        mov     di,OFFSET qpl_bad
qpl_bl:
        cmp     byte ptr [di],0
        je      qpl_good
        cmp     al,[di]
        je      qpl_badch
        inc     di
        jmp     qpl_bl
qpl_badch:
        pop     di
        jmp     short qpl_no
qpl_good:
        pop     di
        or      ch,ch
        jnz     qpl_char
        or      cl,cl
        jnz     qpl_no                  ; ".X": a dot first, then a name
qpl_char:
        mov     ch,1
        inc     bx
        or      cl,cl
        jnz     qpl_ext
        cmp     bx,8
        ja      qpl_no
        jmp     qpl_lp
qpl_ext:
        cmp     bx,3
        ja      qpl_no
        jmp     qpl_lp
qpl_dot:
        or      ch,ch
        jz      qpl_lead                ; "." or "..", so far
        or      cl,cl
        jnz     qpl_no                  ; a second dot after a name
        inc     cl
        xor     bx,bx
        jmp     qpl_lp
qpl_lead:
        inc     cl
        cmp     cl,2
        ja      qpl_no
        jmp     qpl_lp
qpl_yes:
        clc
        jmp     short qpl_out
qpl_no:
        stc
qpl_out:
        pop     si
        pop     cx
        pop     bx
        pop     ax
        ret

qpl_bad     db  ' +,;=[]',0

; qs_ask - 7160h CL=1 for the ASCIIZ at SI into ctn_buf.  CF if there is
;          no answer, or the answer is a device's ("C:/NUL").  SI kept.
qs_ask:
        push    di
        push    si
        mov     di,OFFSET ctn_buf
        mov     cx,1                    ; CL = 1: the 8.3 form, CH = 0
        mov     ax,7160h
        stc
        int     21h
        pop     si
        pop     di
        jc      qsa_out
        cmp     byte ptr [ctn_buf+2],'/'
        clc
        jne     qsa_out
        stc
qsa_out:
        ret

;---------------------------------------------------------------------
; THE LONG-NAME CALLS, FOR A QUOTED NAME (2026-12-08).  Windows 98's
; COMMAND.COM makes, renames and removes through 71xxh, so a quoted
; "A,B+C.TXT", "D;E=F.TXT", "G+H.TXT" or "M,N" is made as a long name with
; an 8.3 alias of its own (measured on Windows 98 SE: QTB.BAT b1-b11 and
; c13, in a batch file, at the prompt and after /C).  A DOS program's
; classic calls refuse such a name, as MS-DOS 6.22's do, and that rule is
; kept for a name typed bare.  Each helper takes AL = 1 for a quoted name
; and asks the classic call when AL = 0, or when the DOS has no long-name
; calls (7100h: PM-DOS with LFN=OFF in CONFIG.SYS, or MS-DOS itself),
; which then refuses the name as before.
;
; lfn_create - DX -> a name: make it, or empty it if it is there (3Ch
;              with CX = 0; 716Ch, action 12h).  AX = the handle.
; lfn_mkdir  - DX -> a name: 39h / 7139h.
; lfn_rmdir  - DX -> a name: 3Ah / 713Ah.
; lfn_chdir  - DX -> a name: 3Bh / 713Bh.
; lfn_rename - DX -> the old name, DI -> the new one (ES = DS): 56h /
;              7156h.
; All four: CF, and AX = the error, on failure.  Every other register
; kept.
;---------------------------------------------------------------------
lfn_create:
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        or      al,al
        jz      lcr_classic
        mov     si,dx                   ; DS:SI = the name
        mov     bx,0002h                ; read and write, as 3Ch opens it
        xor     cx,cx                   ; no attributes
        mov     dx,0012h                ; empty it if there, make it if not
        xor     di,di                   ; no number for the alias
        mov     ax,716Ch
        stc
        int     21h
        jnc     lcr_out
        cmp     ax,7100h                ; no long-name calls: the classic
        je      lcr_none                ; one
        stc
        jmp     short lcr_out
lcr_none:
        mov     dx,si
lcr_classic:
        xor     cx,cx
        mov     ah,3Ch
        int     21h
lcr_out:
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        ret

lfn_mkdir:
        mov     ah,39h
        jmp     short lfn_dircall
lfn_rmdir:
        mov     ah,3Ah
        jmp     short lfn_dircall
lfn_chdir:
        mov     ah,3Bh
        jmp     short lfn_dircall
lfn_rename:
        mov     ah,56h
lfn_dircall:                            ; AH = the classic call, AL = quoted
        push    bx
        mov     bl,ah                   ; BL = it, for the second try
        or      al,al
        jz      ldc_classic
        mov     al,ah                   ; 71h and the classic number in AL:
        mov     ah,71h                  ; 7139h, 713Ah, 713Bh, 7156h
        stc
        int     21h
        jnc     ldc_out
        cmp     ax,7100h
        je      ldc_classic
        stc
        jmp     short ldc_out
ldc_classic:
        mov     ah,bl
        int     21h
ldc_out:
        pop     bx
        ret

;---------------------------------------------------------------------
; Keyboard.
;
; get_key - one key, no echo, through 08h so that ^C still works.
; ask_yn_err - SI -> a question, asked on standard error; Y or N,
;              echoed, in AL (upper case).  (The batch question.)
; in_eof  - CF when standard input is a file with nothing left in it, or
;           NUL.  Every register kept.  A question asked there is
;           answered No: the DOS gives an empty line (0Ah) or a ^Z (08h)
;           for ever, and MS-DOS 6.22's DEL asks again and again
;           (measured 2026-12-13, DEL *.* with its answers in a file
;           that ran out).
;---------------------------------------------------------------------
get_key:
        mov     ah,08h
        int     21h
        or      al,al
        jnz     gk_out
        mov     ah,08h                  ; an extended key: its second
        int     21h                     ; half, thrown away
        xor     al,al
gk_out:
        ret

ask_yn_err:
        call    puts_err
        call    ayn_key
        call    putc_err
        jmp     crlf_err

ayn_key:
        call    get_key
        call    upcase
        cmp     al,'Y'
        je      ayn_got
        cmp     al,'N'
        jne     ayn_key
ayn_got:
        ret

in_eof:
        push    ax
        push    bx
        push    dx
        xor     bx,bx
        mov     ax,4400h
        int     21h
        jc      ie_no
        test    dl,80h
        jz      ie_file
        test    dl,04h                  ; NUL
        jz      ie_no                   ; another device: it waits
        jmp     short ie_yes
ie_file:
        mov     ax,4406h
        int     21h
        jc      ie_no
        or      al,al
        jnz     ie_no
ie_yes:
        pop     dx
        pop     bx
        pop     ax
        stc
        ret
ie_no:
        pop     dx
        pop     bx
        pop     ax
        clc
        ret

;---------------------------------------------------------------------
; Memory for a command's working space: one block at a time, freed by
; the command when it is done and by abandon when it is not.
;
; work_alloc - BX paragraphs.  CF (and "Insufficient memory") if not.
;---------------------------------------------------------------------
work_alloc:
        push    ax
        call    work_free
        mov     ah,48h
        int     21h
        jc      wa_fail
        mov     [work_seg],ax
        pop     ax
        clc
        ret
wa_fail:
        mov     si,OFFSET msg_nomem
        call    puts_err
        pop     ax
        stc
        ret

work_free:
        push    ax
        push    es
        mov     ax,[work_seg]
        or      ax,ax
        jz      wf_out
        mov     es,ax
        mov     ah,49h
        int     21h
        mov     word ptr [work_seg],0
wf_out:
        pop     es
        pop     ax
        ret

;=====================================================================
; The environment.  It lives in a block of its own, [env_seg], of
; [env_size] bytes: NAME=value strings, each ASCIIZ, and an empty one
; to end them.  Children are handed it by EXEC, which copies it.
;=====================================================================

;---------------------------------------------------------------------
; env_find - SI -> a name.  CF clear: found, ES:DI -> its entry and
;            ES:BX -> its value.  CF set: ES:DI -> the empty string at
;            the end.  ES is the environment's either way - callers put
;            it back.
;---------------------------------------------------------------------
env_find:
        push    ax
        push    si
        mov     es,[env_seg]
        xor     di,di
ef_entry:
        cmp     byte ptr es:[di],0
        je      ef_none
        mov     bx,di
        push    si
ef_cmp:
        mov     al,[si]
        or      al,al
        jz      ef_nameend
        call    upcase
        mov     ah,al
        mov     al,es:[bx]
        call    upcase
        cmp     al,ah
        jne     ef_diff
        inc     si
        inc     bx
        jmp     ef_cmp
ef_nameend:
        cmp     byte ptr es:[bx],'='
        jne     ef_diff
        pop     si
        inc     bx
        pop     si
        pop     ax
        clc
        ret
ef_diff:
        pop     si
ef_skip:
        cmp     byte ptr es:[di],0
        je      ef_skipped
        inc     di
        jmp     ef_skip
ef_skipped:
        inc     di
        jmp     ef_entry
ef_none:
        pop     si
        pop     ax
        stc
        ret

;---------------------------------------------------------------------
; env_set - SI -> "NAME=value" (NAME already upper case).  An empty
;           value removes NAME.  CF and "Out of environment space" if
;           it does not fit - in which case NAME keeps the value it had.
;---------------------------------------------------------------------
env_set:
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    es
        ; the name, on its own, for the search
        mov     di,OFFSET env_name
        mov     bx,si
es1_name:
        mov     al,[bx]
        or      al,al
        jz      es1_bad
        cmp     al,'='
        je      es1_named
        mov     [di],al
        inc     di
        inc     bx
        cmp     di,OFFSET env_name + PATH_MAX - 1
        jb      es1_name
es1_bad:
        jmp     esx_ok                  ; no '=': nothing to do
es1_named:
        mov     byte ptr [di],0
        mov     dx,bx                   ; DX -> the '='
        ; how much room is there, counting what NAME already holds?
        push    si
        mov     si,OFFSET env_name
        call    env_find
        pop     si
        mov     cx,0                    ; CX = bytes NAME frees
        jc      es1_nosize
        push    di
es1_old:
        inc     cx
        cmp     byte ptr es:[di],0
        je      es1_olddone
        inc     di
        jmp     es1_old
es1_olddone:
        pop     di
es1_nosize:
        call    env_end                 ; AX = offset of the final NUL
        mov     bx,dx
        cmp     byte ptr [bx+1],0       ; "NAME=": remove, nothing more
        je      es1_remove
        push    cx
        call    strlen                  ; CX = length of the new entry
        mov     bx,cx
        pop     cx
        inc     bx                      ; its NUL
        ; need: AX - CX (after removal) + BX + 1 (the final NUL) <= size
        push    ax
        sub     ax,cx
        add     ax,bx
        inc     ax
        cmp     ax,[env_size]
        pop     ax
        ja      esx_full
es1_remove:
        push    si
        mov     si,OFFSET env_name
        call    env_del
        pop     si
        mov     bx,dx
        cmp     byte ptr [bx+1],0
        je      esx_ok
        call    env_end
        mov     di,ax                   ; the new entry goes at the end
        mov     es,[env_seg]
es1_copy:
        lodsb
        stosb
        or      al,al
        jnz     es1_copy
        mov     byte ptr es:[di],0      ; and the end after it
esx_ok:
        clc
        jmp     short esx_out
esx_full:
        mov     si,OFFSET msg_envfull
        call    puts_err
        stc
esx_out:
        pop     es
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

; env_end - AX = the offset of the environment's final (empty) string
env_end:
        push    es
        push    di
        mov     es,[env_seg]
        xor     di,di
ee_entry:
        cmp     byte ptr es:[di],0
        je      ee_out
ee_skip:
        inc     di
        cmp     byte ptr es:[di-1],0
        jne     ee_skip
        jmp     ee_entry
ee_out:
        mov     ax,di
        pop     di
        pop     es
        ret

; env_del - SI -> a name; remove it if it is there
env_del:
        push    ax
        push    bx
        push    cx
        push    si
        push    di
        push    ds
        push    es
        call    env_find
        jc      ed_out
        mov     si,di                   ; ES:SI -> after the entry
ed_skip:
        inc     si
        cmp     byte ptr es:[si-1],0
        jne     ed_skip
        call    env_end                 ; AX = the final NUL
        mov     cx,ax
        sub     cx,si
        inc     cx                      ; up to and including it
        push    es
        pop     ds
        rep     movsb
        ; zero what is left over, so the block never holds a ghost
        mov     cx,cs:[env_size]
        sub     cx,di
        jbe     ed_out
        xor     al,al
        rep     stosb
ed_out:
        pop     es
        pop     ds
        pop     di
        pop     si
        pop     cx
        pop     bx
        pop     ax
        ret

        INCLUDE BUILTIN.INC
        INCLUDE BATFILE.INC
        INCLUDE LISTDIR.INC
        INCLUDE FILECOPY.INC

;=====================================================================
; The table of internal commands.  A name, its routine, where its /?
; text is in the file and how long, and its ITF_ flags: whether it takes
; "CD.." forms, and whether a FOR's redirection waits past it.
;=====================================================================
int_table:
        dw      OFFSET cn_break, OFFSET cmd_break, hl_break - start, hl_break_end - hl_break, 0
        dw      OFFSET cn_call, OFFSET cmd_call, hl_call - start, hl_call_end - hl_call, 0
        dw      OFFSET cn_cd, OFFSET cmd_cd, hl_cd - start, hl_cd_end - hl_cd, ITF_PREFIX
        dw      OFFSET cn_chcp, OFFSET cmd_chcp, hl_chcp - start, hl_chcp_end - hl_chcp, 0
        dw      OFFSET cn_chdir, OFFSET cmd_cd, hl_cd - start, hl_cd_end - hl_cd, ITF_PREFIX
        dw      OFFSET cn_cls, OFFSET cmd_cls, hl_cls - start, hl_cls_end - hl_cls, 0
        dw      OFFSET cn_copy, OFFSET cmd_copy, hl_copy - start, hl_copy_end - hl_copy, 0
        dw      OFFSET cn_ctty, OFFSET cmd_ctty, hl_ctty - start, hl_ctty_end - hl_ctty, 0
        dw      OFFSET cn_date, OFFSET cmd_date, hl_date - start, hl_date_end - hl_date, 0
        dw      OFFSET cn_del, OFFSET cmd_del, hl_del - start, hl_del_end - hl_del, 0
        dw      OFFSET cn_dir, OFFSET cmd_dir, hl_dir - start, hl_dir_end - hl_dir, ITF_PREFIX
        dw      OFFSET cn_echo, OFFSET cmd_echo, hl_echo - start, hl_echo_end - hl_echo, ITF_PREFIX
        dw      OFFSET cn_erase, OFFSET cmd_del, hl_del - start, hl_del_end - hl_del, 0
        dw      OFFSET cn_exit, OFFSET cmd_exit, hl_exit - start, hl_exit_end - hl_exit, 0
        dw      OFFSET cn_for, OFFSET cmd_for, hl_for - start, hl_for_end - hl_for, 0
        dw      OFFSET cn_goto, OFFSET cmd_goto, hl_goto - start, hl_goto_end - hl_goto, 0
        dw      OFFSET cn_if, OFFSET cmd_if, hl_if - start, hl_if_end - hl_if, ITF_LATE
        dw      OFFSET cn_lh, OFFSET cmd_lh, hl_lh - start, hl_lh_end - hl_lh, 0
        dw      OFFSET cn_loadhigh, OFFSET cmd_lh, hl_lh - start, hl_lh_end - hl_lh, 0
        dw      OFFSET cn_md, OFFSET cmd_md, hl_md - start, hl_md_end - hl_md, ITF_PREFIX
        dw      OFFSET cn_mkdir, OFFSET cmd_md, hl_md - start, hl_md_end - hl_md, ITF_PREFIX
        dw      OFFSET cn_path, OFFSET cmd_path, hl_path - start, hl_path_end - hl_path, 0
        dw      OFFSET cn_pause, OFFSET cmd_pause, hl_pause - start, hl_pause_end - hl_pause, 0
        dw      OFFSET cn_prompt, OFFSET cmd_prompt, hl_prompt - start, hl_prompt_end - hl_prompt, 0
        dw      OFFSET cn_rd, OFFSET cmd_rd, hl_rd - start, hl_rd_end - hl_rd, ITF_PREFIX
        dw      OFFSET cn_rem, OFFSET cmd_rem, hl_rem - start, hl_rem_end - hl_rem, 0
        dw      OFFSET cn_ren, OFFSET cmd_ren, hl_ren - start, hl_ren_end - hl_ren, 0
        dw      OFFSET cn_rename, OFFSET cmd_ren, hl_ren - start, hl_ren_end - hl_ren, 0
        dw      OFFSET cn_rmdir, OFFSET cmd_rd, hl_rd - start, hl_rd_end - hl_rd, ITF_PREFIX
        dw      OFFSET cn_set, OFFSET cmd_set, hl_set - start, hl_set_end - hl_set, 0
        dw      OFFSET cn_shift, OFFSET cmd_shift, hl_shift - start, hl_shift_end - hl_shift, 0
        dw      OFFSET cn_time, OFFSET cmd_time, hl_time - start, hl_time_end - hl_time, 0
        dw      OFFSET cn_truename, OFFSET cmd_truename, hl_truename - start, hl_truename_end - hl_truename, 0
        dw      OFFSET cn_type, OFFSET cmd_type, hl_type - start, hl_type_end - hl_type, 0
        dw      OFFSET cn_ver, OFFSET cmd_ver, hl_ver - start, hl_ver_end - hl_ver, 0
        dw      OFFSET cn_verify, OFFSET cmd_verify, hl_verify - start, hl_verify_end - hl_verify, 0
        dw      OFFSET cn_vol, OFFSET cmd_vol, hl_vol - start, hl_vol_end - hl_vol, 0
        dw      0

cn_break    db  'BREAK',0
cn_call     db  'CALL',0
cn_cd       db  'CD',0
cn_chcp     db  'CHCP',0
cn_chdir    db  'CHDIR',0
cn_cls      db  'CLS',0
cn_copy     db  'COPY',0
cn_ctty     db  'CTTY',0
cn_date     db  'DATE',0
cn_del      db  'DEL',0
cn_dir      db  'DIR',0
cn_echo     db  'ECHO',0
cn_erase    db  'ERASE',0
cn_exit     db  'EXIT',0
cn_for      db  'FOR',0
cn_goto     db  'GOTO',0
cn_if       db  'IF',0
cn_lh       db  'LH',0
cn_loadhigh db  'LOADHIGH',0
cn_md       db  'MD',0
cn_mkdir    db  'MKDIR',0
cn_path     LABEL BYTE                  ; the command's name and the
name_path   db  'PATH',0                ; variable's (env_find)
cn_pause    db  'PAUSE',0
cn_prompt   LABEL BYTE
name_prompt db  'PROMPT',0
cn_rd       db  'RD',0
cn_rem      db  'REM',0
cn_ren      db  'REN',0
cn_rename   db  'RENAME',0
cn_rmdir    db  'RMDIR',0
cn_set      db  'SET',0
cn_shift    db  'SHIFT',0
cn_time     db  'TIME',0
cn_truename db  'TRUENAME',0
cn_type     db  'TYPE',0
cn_ver      db  'VER',0
cn_verify   db  'VERIFY',0
cn_vol      db  'VOL',0

; the $ codes of PROMPT: a letter and its routine (show_prompt keeps DI
; around the call; the routine may use any other register but SP)
prompt_codes:
        db      'P'
        dw      OFFSET pm_path
        db      'G'
        dw      OFFSET pm_gt
        db      'L'
        dw      OFFSET pm_lt
        db      'B'
        dw      OFFSET pm_bar
        db      'Q'
        dw      OFFSET pm_eq
        db      '$'
        dw      OFFSET pm_dol
        db      'T'
        dw      OFFSET put_time_now
        db      'D'
        dw      OFFSET put_date_now
        db      'V'
        dw      OFFSET put_version
        db      'N'
        dw      OFFSET pm_drive
        db      '_'
        dw      OFFSET crlf
        db      'E'
        dw      OFFSET pm_esc
        db      'H'
        dw      OFFSET pm_bs
        db      0

; the program extensions, in the order they are tried - five bytes each
ext_list    db  'COM',0,0
ext_exe     db  'EXE',0,0
ext_bat     db  'BAT',0,0
            db  0

;=====================================================================
; Messages - DOS 6.22's words wherever DOS 6.22 had them.
;=====================================================================
str_crlf    db  13,10,0
msg_badcmd  db  'Bad command or file name',13,10,0
msg_notfound db 'File not found',13,10,0
msg_pathnf  db  'Path not found',13,10,0
msg_pnf2    db  'Path not found',0      ; TYPE, with " - " and the name
msg_baddrv  db  'Invalid drive specification',13,10,0
msg_denied  db  'Access denied ',0      ; 6.22's blank (err_line, err_named)
msg_toobig  db  'Program too big to fit in memory',13,10,0
msg_execfail db 'EXEC failure',13,10,0
msg_nocreate db 'File creation error',13,10,0
msg_failed  db  'Fail on INT 24',0      ; fail_note: 6.22's words (SQ1)
msg_netgone db  'Network server not answering',0        ; fail_note: 59h 54
fn_net      db  0                       ; fail_note said msg_netgone
msg_faildash db ' - ',0
msg_rdlong  db  'Redirection path too long',13,10,0
msg_pipefail db 'Intermediate file error during pipe',13,10,0
msg_nomem   db  'Insufficient memory',13,10,0
msg_envfull db  'Out of environment space',13,10,0
msg_termbat db  'Terminate batch job (Y/N)? ',0
msg_nohelp  db  'Help is not available',13,10,0
msg_syntax  db  'Syntax error',13,10,0
msg_reqparm db  'Required parameter missing',13,10,0
msg_badparm db  'Invalid parameter',13,10,0
msg_toomany db  'Too many parameters',0 ; these four: parse_err (or err_line)
msg_badsw   db  'Invalid switch',0
msg_badfmt  db  'Parameter format not correct',0
msg_badrange db 'Parameter value not in allowed range',0
msg_pathdrv db  'Invalid drive in search path',13,10,0

ce_msgs     dw  OFFSET ce_m00, OFFSET ce_m01, OFFSET ce_m02, OFFSET ce_m03
            dw  OFFSET ce_m04, OFFSET ce_m05, OFFSET ce_m06, OFFSET ce_m07
            dw  OFFSET ce_m08, OFFSET ce_m09, OFFSET ce_m0A, OFFSET ce_m0B
            dw  OFFSET ce_m0C, OFFSET ce_m0D, OFFSET ce_m0E, OFFSET ce_m0F
ce_m00      db  'Write protect error',0
ce_m01      db  'Invalid unit',0
ce_m02      db  'Not ready',0
ce_m03      db  'Invalid device request',0
ce_m04      db  'Data error',0
ce_m05      db  'Invalid device request parameters',0
ce_m06      db  'Seek error',0
ce_m07      db  'Invalid media type',0
ce_m08      db  'Sector not found',0
ce_m09      db  'Printer out of paper error',0
ce_m0A      db  'Write fault error',0
ce_m0B      db  'Read fault error',0
ce_m0C      db  'General failure',0
ce_m0D      db  'Sharing violation',0
ce_m0E      db  'Lock violation',0
ce_m0F      db  'Invalid disk change',0
ce_reading  db  ' reading',0
ce_writing  db  ' writing',0
ce_drvword  db  ' drive ',0
ce_device   db  ' device ',0
ce_abort    db  'Abort',0
ce_retry    db  ', Retry',0
ce_ignore   db  ', Ignore',0
ce_fail     db  ', Fail',0
ce_query    db  '?',0
ce_crlf     db  13,10,0

name_temp  db  'TEMP',0
name_comspec db 'COMSPEC',0
name_dircmd db  'DIRCMD',0
name_copycmd db 'COPYCMD',0
dflt_prompt db  '$P$G',0
dev_con     db  'CON',0
pipe_stem   db  '%PIPE',0
pipe_ext    db  '.$$$',0

;=====================================================================
; State
;=====================================================================
main_sp     dw  0
; EXEC's parameter block (exec_program), filled once: the environment is
; our own block, which DOS copies for the child, and the tail and the
; FCBs are always the same buffers.  init puts CS in the three segments.
parm_block  LABEL WORD
env_seg     LABEL WORD
pb_env      dw  0
pb_tail     dw  OFFSET exec_tail, 0
pb_fcb1     dw  OFFSET fcb1, 0
pb_fcb2     dw  OFFSET fcb2, 0
env_size    dw  0
orig_parent dw  0
orig_term   dd  0
bat_depth   dw  0
rd_depth    dw  0
work_seg    dw  0
pipe_ctr    dw  0
permanent   db  0
single_mode db  SM_NONE
echo_on     db  1
crlf_owed   db  1                       ; a line end before the next prompt
errlevel    db  0
crit_fail   db  0
ab_sp       dw  0                       ; exec_frame's SP for abort_entry, 0:
ab_rd       dw  0                       ; none; rd_depth at its start, and
ab_pipe     dw  0                       ; pa_live (bit 0), pb_live (bit 1)
ga_quoted   db  0                      ; get_arg's argument had a quote
ga_from     dw  0                       ; ...and its text, for parse_err
ga_to       dw  0
out_fail    db  0                       ; a write to standard output failed,
out_stop    db  0                       ; ...and the command's output ends
                                        ; (out_w)
rd_pending  db  0                       ; exec_simple's redirections wait for
                                        ; rd_apply.  THESE FOUR IN THIS ORDER:
                                        ; exec_simple clears them in one go
verb_quoted db  0                       ; get_verb's verb was quoted: 2 = cut
for_active  db  0                       ; THESE THREE IN THIS ORDER: for_active
cc_broken   db  0                       ; is set with cc_broken cleared, and
call_flag   db  0                       ; cc_broken cleared with call_flag.
                                        ; cc_broken: a child ended by ^C or
                                        ; Abort, or a redirection that failed
                                        ; (rd_apply): the FOR or pipe it was
                                        ; part of stops
bat_gone    db  0
br_live     db  0                       ; bat_read has the file in hand
prog_isbat  db  0
pa_live     db  0
pb_live     db  0
pl_first    db  0
fp_hasext   db  0                       ; 4: an extension typed (fp_full)
rd_append   db  0                      ; (these four: es_redir clears them
rd_long     db  0                       ; a redirection's name did not fit
rd_want     db  0                       ; 1: a '<' was there, 2: a '>'
rd_lastq    db  0                       ; rd_name's name had a quote in it)
rd_outq     db  0                       ; ...and so did the output's
es_var      db  0                       ; FOR's variable, in FOR's command
pn_triedroot db 0
on_pmdos    db  0                       ; 30h's OEM byte said PM-DOS's kernel
fn_sep      db  1, 0                    ; a word: put_dec saves it whole

; the files our own commands have open, for abandon to close
open_hdls   LABEL WORD
h_src       dw  -1
h_dst       dw  -1
h_bat       dw  -1
h_misc      dw  -1

; the country: filled in by init from 38h, DOS's USA values until then
ctry_date   dw  0                       ; 0 m-d-y, 1 d-m-y, 2 y-m-d
ctry_thou   db  ',',0
ctry_dsep   db  '-',0
ctry_tsep   db  ':',0
ctry_dec    db  '.',0
ctry_24h    db  0

; INT 24h's
ce_flags    db  0
ce_drive    db  0
ce_code     dw  0
ce_devoff   dw  0
ce_devseg   dw  0
ce_jft      dd  0
ce_save01   dw  0

;=====================================================================
; Work areas.  Zero in the file; nothing in them survives a command
; except where a comment says so.
;=====================================================================
pc_byte     db  0
pce_buf     db  0, 0
rl_byte     db  0
args_ptr    dw  0
verb_start  dw  0
pl_rest     dw  0
pl_bar      dw  0
pl_this     dw  0
pn_dest     dw  0
pn_tail     dw  0
qs_name     dw  0                       ; q_short: the name, its buffer's
qs_size     dw  0                       ; size, and where its last part
qs_last     dw  0                       ; starts, and whether its directories
qs_dirsok   db  0                       ; may be shortened alone
fp_name     dw  0
fp_extp     dw  0
fp_end      dw  0
fp_pathpos  dw  0
hl_pos      dw  0
hl_len      dw  0
exec_sp     dw  0
rd_stack    dw  RD_MAX * 2 dup(0)
bat_segs    dw  BAT_MAX dup(0)
self_path   db  PATH_MAX dup(0)         ; this file - for /? (set by init)
dta         db  44 dup(0)
line_buf    db  LINE_MAX + 4 dup(0)     ; 0Ah's buffer, and its template
cmd_text    db  LINE_MAX + 2 dup(0)     ; the line read, to parse (read_line)
single_cmd  db  LINE_MAX + 2 dup(0)
seg_buf     db  EXP_MAX + 3 dup(0)
exp_line    db  EXP_MAX + 3 dup(0)
bat_raw     db  BATRAW_LEN + 2 dup(0)
bat_line    db  LINE_MAX + 2 dup(0)
bat_cur     db  BCO_LEN dup(0)
verb_buf    db  VERB_MAX + 2 dup(0)
prog_path   db  NAME_MAX dup(0)
fp_dir      db  PATH_MAX dup(0)
exec_tail   db  TAIL_MAX + 4 dup(0)
fcb1        db  37 dup(0)
fcb2        db  37 dup(0)
rd_inname   db  PATH_MAX dup(0)
rd_outname  db  PATH_MAX dup(0)
pa_name     db  NAME_MAX dup(0)
pb_name     db  NAME_MAX dup(0)
env_name    db  PATH_MAX dup(0)
pm_cwd      db  68 dup(0)
num_buf     db  28 dup(0)               ; 26 characters of a 64-bit figure, NUL
num_end     label byte
fn_hi       dd  0                       ; fmt_numw: the figure's high half

;=====================================================================
; resident_end - everything above this line stays in memory.  The
; stack is the next STACK_SIZE bytes, laid over the help texts and the
; start-up code below, neither of which is wanted once it is running.
;=====================================================================
resident_end    LABEL BYTE

        INCLUDE HELPTEXT.INC

        INCLUDE INIT16.INC

init_stack  db  512 dup(0)
init_top    LABEL BYTE
image_end   LABEL BYTE

_TEXT   ENDS
        END     start
