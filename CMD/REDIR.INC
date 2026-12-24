;=====================================================================
; REDIR.INC - redirection and pipes for PM-DOS COMMAND.COM
;
; The layer between get_line and exec_core.  Every line runs through
; exec_line below, which peels < file, > file, >> file and | off the
; text (compacting it in place) before the verb parser ever sees it,
; then points the standard handles where the tokens said and puts
; them back afterwards.
;
; The kernel side of this is 21h/45h (DUP) and 46h (FORCEDUP): the
; console is PARKED in a spare handle with 45h, the file is installed
; over handle 0 or 1 with 46h, and restoring is 46h back the other
; way - which is also what closes and flushes the file.  Programs
; never know: every 01h/02h/09h/0Ah in the kernel goes through the
; standard handles, so a child writes into the file as blindly as
; COMMAND itself does.
;
; Tokens only ever exist at the OUTERMOST level of a line.  This
; layer strips them before exec_core parses the verb, so a line
; re-fed by IF or FOR arrives here already clean and drops straight
; through.  That ordering is DOS's own: redirection is set up before
; IF even looks at its condition - a false IF still leaves an empty
; target file - and FOR's iterations all land in ONE open file
; rather than each reopening and truncating it.
;
; Pipes are DOS pipes: sequential, through temp files in the current
; directory (%PIPE1.$$$ and %PIPE2.$$$, alternating), stage by stage
; left to right.  Nothing runs concurrently, exactly like the real
; thing.
;
; Included by COMMAND.ASM.
;=====================================================================

RX_IN           EQU     1               ; rx_flags bits
RX_OUT          EQU     2
RX_APP          EQU     4
RX_LONG         EQU     8               ; a name was too long to keep
; A redirection's file name.  It was 80 bytes and a longer name was CUT
; to fit, so "> C:\A\LONG\PATH\FILE.TXT" wrote - and with > emptied -
; whatever file the first 79 characters happened to name.  A name that
; will not fit now stops the command instead.
RXNAME_MAX      EQU     SPATH_MAX

;=====================================================================
; exec_line - run the command line at ESI, honouring < > >> and |.
;=====================================================================
exec_line:
        call    od_reset                ; a command line: output on (CMD.ASM)
        push    esi
        xor     ah,ah                   ; AH = inside a quoted span
xl_pscan:
        mov     al,[esi]
        or      al,al
        jz      xl_plain
        cmp     byte ptr [adv_parse],0  ; in advanced mode a quoted
        je      xl_pnq                  ; '|' is text, not a pipe
        cmp     al,'"'
        jne     xl_pnq
        call    q_toggle
xl_pnq:
        or      ah,ah
        jnz     xl_pstep
        cmp     al,'|'
        je      xl_pipe
xl_pstep:
        inc     esi
        jmp     short xl_pscan
xl_plain:
        pop     esi
        mov     dword ptr [rx_pin],0    ; no pipe plumbing this run
        mov     dword ptr [rx_pout],0
        call    redir_parse
        cmp     byte ptr [rx_flags],0
        jne     xl_wrap
        jmp     xl_core                 ; nothing redirected: zero cost
xl_wrap:
        jmp     redir_run
xl_pipe:
        pop     esi
        jmp     exec_pipeline

;---------------------------------------------------------------------
; redir_run - apply what redir_parse found (plus any pipe plumbing in
;             rx_pin/rx_pout), run exec_core on the stripped line at
;             ESI, and put the standard handles back.
;
; The parked handles live on the STACK, not in statics: exec_core can
; re-enter exec_line (IF, FOR), and an inner run zeroes the parse
; statics - an outer restore must not depend on them.
;---------------------------------------------------------------------
redir_run:
        call    redir_apply             ; -> EBX/ECX = parked 0 and 1
        jc      rdx_out                 ;    (-1 = never touched)
        push    ebx
        push    ecx
        call    xl_core
        pop     ecx
        pop     ebx
        call    redir_restore
rdx_out:
        ret

;---------------------------------------------------------------------
; xl_core - exec_core on the line at ESI.  Inside a FOR - its passes,
;           and the lines of a file a pass CALLed ([for_busy], or a FOR
;           parked in [fx_parked]) - with a way back for an Abort.
;
; AN ABORT ENDS THE COMMAND AND NOT THE FOR, as MS-DOS 6.22's FOR goes
; on with its next item (measured: S61 m622FD1, SH61 m622FD3; AFTER-
; REVIEW item 61 SN1).  The frame below is at [ab_esp] while exec_core
; runs, and cmd_gohome comes back to it (xc_abort) with what the command
; had open given back: the standard handles are put back from the
; copies made here (the command's own redirection, or the half of one an
; Abort stopped, goes with them), and the FOR's flags as they were.  A
; redirection around this command has its parked handles on the stack
; above the frame, so redir_run still puts them back.  Each command run
; this way costs two 45h and two 3Eh; outside a FOR nothing changes.
; Registers as exec_core leaves them.
;---------------------------------------------------------------------
xl_core:
        cmp     byte ptr [for_busy],0
        jne     xc_guard
        cmp     dword ptr [fx_parked],0
        jne     xc_guard
        jmp     exec_core
xc_guard:
        push    dword ptr [ab_esp]      ; XC_OUTER
        push    dword ptr [fx_parked]   ; XC_PARKED
        call    xc_flags
        push    eax                     ; XC_STATE
        push    esi
        xor     ebx,ebx
        call    xc_dup                  ; EAX = a copy of handle 0
        xchg    eax,[esp]               ; XC_DUP0, and EAX = the line
        push    eax
        mov     ebx,1
        call    xc_dup                  ; ...and of handle 1
        pop     esi
        push    eax                     ; XC_DUP1
        inc     byte ptr [own_depth]    ; what the command takes from here
        mov     [ab_esp],esp
        call    exec_core
xc_back:
        mov     al,byte ptr [esp+XC_STATE+3]
        mov     [own_depth],al
        pop     ebx
        call    xc_undup
        pop     ebx
        call    xc_undup
        add     esp,8
        pop     dword ptr [ab_esp]
        ret

;---------------------------------------------------------------------
; xc_try - call the routine at EDX with xl_core's way back from an Abort,
;          for the shell's own work that changes no handle: FOR's search
;          of a pattern (fr_find).  An Abort at the critical-error prompt
;          comes back here as if the routine had returned.  Registers are
;          not kept.
;
; xc_flags - EAX = XC_STATE's dword: for_busy, call_flag, fx_stop and
;            the depth outside (own_depth)
;---------------------------------------------------------------------
xc_try:
        push    dword ptr [ab_esp]      ; XC_OUTER
        push    dword ptr [fx_parked]   ; XC_PARKED
        call    xc_flags
        push    eax                     ; XC_STATE
        or      eax,-1
        push    eax                     ; XC_DUP0 and XC_DUP1: no copies
        push    eax
        inc     byte ptr [own_depth]
        mov     [ab_esp],esp
        call    edx
        jmp     xc_back

xc_flags:
        movzx   eax,byte ptr [fx_stop]
        mov     ah,[own_depth]
        shl     eax,16
        mov     al,[for_busy]
        mov     ah,[call_flag]
        ret

; xc_abort - cmd_gohome, after an Abort in the command: ESP is [ab_esp]
xc_abort:
        mov     ebx,[esp+XC_DUP0]
        xor     ecx,ecx
        call    xc_force
        mov     ebx,[esp+XC_DUP1]
        mov     ecx,1
        call    xc_force
        mov     eax,[esp+XC_STATE]
        mov     [for_busy],al
        mov     [call_flag],ah
        shr     eax,16
        mov     [fx_stop],al
        mov     eax,[esp+XC_PARKED]
        mov     [fx_parked],eax
        jmp     xc_back

; xc_dup   - EAX = a copy (45h) of handle EBX, on the ^C list; -1 if none
; xc_undup - the copy in EBX closed and off the list (nothing for -1)
; xc_force - the copy in EBX over handle ECX (46h; nothing for -1)
xc_dup:
        mov     ah,45h
        int     21h
        jc      xcd_none
        movzx   eax,ax
        jmp     own_open
xcd_none:
        or      eax,-1
        ret
xc_undup:
        cmp     ebx,-1
        je      xcu_out
        call    own_shut
xcu_out:
        ret
xc_force:
        cmp     ebx,-1
        je      xcu_out
        mov     ah,46h
        int     21h
        ret

;---------------------------------------------------------------------
; redir_parse - strip < file, > file and >> file out of the line at
;               ESI, compacting it in place, and record what was
;               found.  The name may hug its redirector or stand
;               clear: DIR>F, DIR >F and DIR > F are all the same
;               command.  ESI is preserved.
;---------------------------------------------------------------------
redir_parse:
        push    eax
        push    esi
        push    edi
        mov     byte ptr [rx_flags],0
        mov     edi,esi                 ; write pointer chases read
        xor     ah,ah                   ; AH = inside a quoted span
rdp_lp:
        mov     al,[esi]
        or      al,al
        jz      rdp_end
        cmp     byte ptr [adv_parse],0  ; a quoted < > is text and is
        je      rdp_nq                  ; copied through, quotes kept
        cmp     al,'"'                  ; for the argument parsing
        jne     rdp_nq                  ; downstream
        call    q_toggle
        jmp     short rdp_copy
rdp_nq:
        or      ah,ah
        jnz     rdp_copy
        cmp     al,'<'
        je      rdp_in
        cmp     al,'>'
        je      rdp_out
rdp_copy:
        mov     [edi],al
        inc     esi
        inc     edi
        jmp     short rdp_lp
rdp_in:
        inc     esi
        push    edi
        mov     edi,OFFSET rx_inname
        call    rdp_name
        pop     edi
        or      byte ptr [rx_flags],RX_IN
        jmp     short rdp_lp
rdp_out:
        inc     esi
        cmp     byte ptr [esi],'>'      ; ">>" appends
        jne     rdp_one
        inc     esi
        or      byte ptr [rx_flags],RX_APP
rdp_one:
        push    edi
        mov     edi,OFFSET rx_outname
        call    rdp_name
        pop     edi
        or      byte ptr [rx_flags],RX_OUT
        jmp     short rdp_lp
rdp_end:
        ; The blanks in front of a '>' stay in the line: the internal
        ; commands lose them in tail_trim (exec_core), and a program
        ; is handed them (SQ7, there).
        mov     byte ptr [edi],0
        pop     edi
        pop     esi
        pop     eax
        ret

;---------------------------------------------------------------------
; rdp_keeps - ZF set when the line at ESI keeps its trailing blanks: an
;             ECHO, or an IF, a FOR or a CALL, whose own command is
;             trimmed or kept when it comes back through exec_line.
;             Blanks, tabs and '@' first, then the word in either case
;             and what ends a verb there - the end, '.', '/', or a
;             delimiter (is_dosdl).  The four bytes read are inside the
;             line's buffer, or past its NUL in the same buffer.  Every
;             register kept.
;---------------------------------------------------------------------
rdp_keeps:
        push    eax
        push    ecx
        push    esi
rie_lead:
        lodsb
        cmp     al,' '
        je      rie_lead
        cmp     al,9
        je      rie_lead
        cmp     al,'@'
        je      rie_lead
        dec     esi
        mov     eax,[esi]
        and     eax,0DFDFDFDFh          ; letters to upper case
        mov     ecx,4                   ; ECX = the word's length
        cmp     eax,4F484345h           ; "ECHO"
        je      rie_end
        cmp     eax,4C4C4143h           ; "CALL"
        je      rie_end
        dec     ecx
        and     eax,00FFFFFFh
        cmp     eax,00524F46h           ; "FOR"
        je      rie_end
        dec     ecx
        and     eax,0000FFFFh
        cmp     eax,00004649h           ; "IF"
        jne     rie_out
rie_end:
        mov     al,[esi+ecx]
        or      al,al
        jz      rie_out
        cmp     al,'.'
        je      rie_out
        cmp     al,'/'
        je      rie_out
        call    is_dosdl
rie_out:
        pop     esi
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; tail_trim - exec_core, for an internal command: the blanks and tabs
;             at the end of the line at [arg_ptr] cut off, unless the
;             line at [verb_start] keeps them (rdp_keeps).  Every
;             register kept.
;
; "TYPE FILE > OUT" COMPACTS TO "TYPE FILE " - the space in front of the
; '>' is ordinary text and is copied through (redir_parse) - and a
; command that takes its argument raw then opens a name with a space on
; the end of it.  DIR and DEL never saw this because sw_scan trims for
; them; TYPE, MD, CD and RD do not call sw_scan.
;
; BUT NOT ECHO'S: its text is everything up to the sign, blanks and all.
; "ECHO l > F" writes "l", a blank and the line end, four bytes, as
; MS-DOS 6.22's ECHO and COMMAND.COM's do (measured 2026-12-23, SH61
; m622MV; AFTER-REVIEW item 64 M10).  NOR IF'S, FOR'S OR CALL'S, whose
; command comes back through exec_line and is looked at here again:
; 6.22 writes "l " for "IF 1==1 ECHO l > F", "FOR %%A IN (l) DO ECHO %%A
; > F", "CALL ECHO l > F", IF in IF and IF in FOR (measured 2026-12-23,
; SH61 m622EI; AFTER-REVIEW item 61 SN11).
;
; NOR A PROGRAM'S, which is never trimmed: "PROG FOO  > F" hands PROG
; " FOO  ", as MS-DOS 6.22's COMMAND.COM does with or without the '>',
; and "COMMAND /C ECHO l  > F" writes "l  " (measured 2026-12-23, SH61
; m622TL; AFTER-REVIEW item 61 SQ7).  Every line that went through
; redir_parse was trimmed until 2026-12-23, programs' too.
;---------------------------------------------------------------------
tail_trim:
        pushad
        mov     esi,[verb_start]
        call    rdp_keeps
        je      ttr_out
        mov     esi,[arg_ptr]           ; past the leading blanks
        mov     edi,esi                 ; (skip_blanks): the cut ends there
ttr_end:
        cmp     byte ptr [edi],0
        je      ttr_back
        inc     edi
        jmp     short ttr_end
ttr_back:
        cmp     edi,esi
        jbe     ttr_cut
        cmp     byte ptr [edi-1],' '
        je      ttr_dec
        cmp     byte ptr [edi-1],9
        jne     ttr_cut
ttr_dec:
        dec     edi
        jmp     short ttr_back
ttr_cut:
        mov     byte ptr [edi],0
ttr_out:
        popad
        ret

;---------------------------------------------------------------------
; rdp_name - copy the filename at ESI (leading delimiters skipped) to
;            EDI, ASCIIZ.  Stops at a delimiter, a '/', another
;            redirector, a pipe, or the end of the line; ESI is left ON
;            what stopped it, which stays in the command line.
;
; THE DELIMITERS ARE , ; = AS WELL AS BLANKS, as MS-DOS 6.22 reads a
; redirection (measured 2026-12-07): "ECHO x > F1,F2" writes "x ,F2" into
; F1, "> ,P1" is P1, "> I1/I2" is I1 and "/I2" goes to the command, and
; "SORT < A.TXT,B.TXT" reads A.TXT and hands SORT ",B.TXT".  Until then
; the name ran to the next blank, and "> A,B.TXT" made A,B.TXT.  At the
; prompt and in a .CMD file a quoted name runs to its closing quote; in
; a .BAT file quotes anywhere in the name group and are dropped, as
; Windows 98's COMMAND.COM reads one (measured 2026-12-07): "> "R30
; File.TXT" b" writes R30 File.TXT and leaves " b" to the command, and
; > "Long"Name.txt and > S5"X.TXT make LongName.txt and S5X.TXT.
; (MS-DOS 6.22 said "Syntax error" to all three.)
;---------------------------------------------------------------------
rdp_name:
        push    ecx
        push    edx
rdn_skip:
        mov     al,[esi]
        call    is_dosdl
        jne     rdn_go
        inc     esi
        jmp     short rdn_skip
rdn_go:
        xor     ecx,ecx
        xor     dh,dh                   ; DH = inside a quoted span
        cmp     byte ptr [adv_parse],AP_NT      ; a quoted name runs to the
        jne     rdn_lp                  ; closing quote, spaces and
        cmp     byte ptr [esi],'"'      ; all, and the quotes are
        jne     rdn_lp                  ; shed - the kernel never
        inc     esi                     ; sees them
rdn_qlp:
        mov     al,[esi]
        or      al,al
        jz      rdn_end
        cmp     al,'"'
        je      rdn_qend
        cmp     ecx,RXNAME_MAX - 1
        jae     rdn_qlong
        mov     [edi],al
        inc     edi
        inc     ecx
rdn_qsk:
        inc     esi
        jmp     short rdn_qlp
rdn_qlong:
        or      byte ptr [rx_flags],RX_LONG
        jmp     short rdn_qsk
rdn_qend:
        inc     esi
        jmp     short rdn_end
rdn_lp:
        mov     al,[esi]
        or      al,al
        jz      rdn_end
        cmp     byte ptr [adv_parse],AP_W95
        jne     rdn_unq
        cmp     al,'"'
        jne     rdn_qin
        xor     dh,1
        jmp     short rdn_full
rdn_qin:
        or      dh,dh
        jnz     rdn_take
rdn_unq:
        call    is_dosdl                ; blank, tab , ; =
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
        cmp     ecx,RXNAME_MAX - 1
        jae     rdn_long
        mov     [edi],al
        inc     edi
        inc     ecx
rdn_full:
        inc     esi
        jmp     short rdn_lp
rdn_long:
        or      byte ptr [rx_flags],RX_LONG
        jmp     short rdn_full
rdn_end:
        ; ONE ':' ON THE END IS A DEVICE'S, as MS-DOS 6.22's COMMAND.COM
        ; reads it, and it is taken off: "> NUL:" is NUL, "< FOO:" reads
        ; FOO, "> NUL::" asks for NUL: (and is refused), "> NUL:.TXT"
        ; keeps its colon.  The kernel refuses a ':' in a new name, as
        ; that DOS does; until 2026-12-07 "> NUL:" made a file NUL:.
        jecxz   rdn_term
        cmp     byte ptr [edi-1],':'
        jne     rdn_term
        dec     edi
rdn_term:
        mov     byte ptr [edi],0
        pop     edx
        pop     ecx
        ret

;---------------------------------------------------------------------
; redir_apply - point handles 0/1 at the named files.  An explicit
;               < or > beats the pipe plumbing; the pipe fills
;               whichever direction the stage left open.
;               -> EBX = parked stdin, ECX = parked stdout, -1 for a
;               direction never touched.  CF set on failure with the
;               message printed and everything already undone - the
;               command must not run.
;---------------------------------------------------------------------
redir_apply:
        push    esi
        push    edi
        mov     ebx,-1
        mov     ecx,-1
        test    byte ptr [rx_flags],RX_LONG
        jnz     rda_long

        ; --- stdin -----------------------------------------------
        mov     edx,OFFSET rx_inname
        test    byte ptr [rx_flags],RX_IN
        jnz     rda_havein
        mov     edx,[rx_pin]
        or      edx,edx
        jz      rda_indone
rda_havein:
        cmp     byte ptr [edx],0        ; "DIR <" names nothing
        je      rda_syntax
        mov     ax,3D00h                ; open to read
        int     21h
        jc      rda_nofile
        movzx   edi,ax                  ; EDI = the source file
        movzx   eax,ax                  ; every handle here goes on the
        call    own_open                ; ^C list (own_add, CMD.ASM)

        mov     ebx,0
        mov     ah,45h                  ; park the real stdin
        int     21h
        jc      rda_full
        movzx   ebx,ax                  ; EBX = the parked copy
        movzx   eax,ax
        call    own_open

        push    ebx
        push    ecx
        mov     ebx,edi
        xor     ecx,ecx
        mov     ah,46h                  ; the file becomes handle 0
        int     21h
        call    own_shut                ; the opening handle can go
        pop     ecx
        pop     ebx
rda_indone:

        ; --- stdout ----------------------------------------------
        mov     edx,OFFSET rx_outname
        test    byte ptr [rx_flags],RX_OUT
        jnz     rda_haveout
        mov     edx,[rx_pout]
        or      edx,edx
        jz      rda_outdone
rda_haveout:
        cmp     byte ptr [edx],0
        je      rda_syntax
        test    byte ptr [rx_flags],RX_APP
        jz      rda_creat
        mov     ax,3D01h                ; >>: open to write ...
        int     21h
        jc      rda_creat               ; ... or create if new
        movzx   edi,ax
        movzx   eax,ax
        call    own_open
        push    ebx
        push    ecx
        movzx   ebx,ax
        xor     ecx,ecx
        mov     ax,4202h                ; ... standing at the END
        int     21h
        pop     ecx
        pop     ebx
        jmp     short rda_gotout
rda_creat:
        push    ecx
        xor     ecx,ecx                 ; plain attributes
        mov     ah,3Ch                  ; create / truncate
        int     21h
        pop     ecx
        jc      rda_nocreate
        movzx   edi,ax
        movzx   eax,ax
        call    own_open
rda_gotout:
        push    ebx
        mov     ebx,1
        mov     ah,45h                  ; park the real stdout
        int     21h
        pop     ebx
        jc      rda_full
        movzx   ecx,ax                  ; ECX = the parked copy
        movzx   eax,ax
        call    own_open

        push    ebx
        push    ecx
        mov     ebx,edi
        mov     ecx,1
        mov     ah,46h                  ; the file becomes handle 1
        int     21h
        call    own_shut
        pop     ecx
        pop     ebx
rda_outdone:
        call    od_reset                ; handle 1 may be a device now
        pop     edi
        pop     esi
        clc
        ret

        ; failures: close strays, put back whatever went in, say why
rda_full:
        push    ebx
        mov     ebx,edi                 ; the file we opened but never
        call    own_shut                ; installed
        pop     ebx
        mov     edx,OFFSET msg_handles
        jmp     short rda_err
rda_syntax:
        mov     edx,OFFSET msg_syntax
        jmp     short rda_err
rda_long:
        mov     edx,OFFSET msg_rxlong
        jmp     short rda_err
rda_nofile:
        mov     edx,OFFSET msg_notfound
        jmp     short rda_err
rda_nocreate:
        mov     edx,OFFSET msg_nocreate
rda_err:
        call    eprint                  ; standard error, which no
                                        ; redirection has moved
        call    redir_restore           ; the -1s make this safe here
        pop     edi
        pop     esi
        stc
        ret

;---------------------------------------------------------------------
; redir_restore - undo redir_apply.  EBX/ECX = the parked handles it
;                 returned; -1 means that direction was never
;                 touched.  Restoring is what CLOSES the target file:
;                 46h flushes and frees whatever the slot held before
;                 installing the parked console over it.
;---------------------------------------------------------------------
redir_restore:
        push    eax
        push    ebx
        push    ecx
        cmp     ecx,-1
        je      rdr_in
        push    ebx
        mov     ebx,ecx                 ; the parked stdout ...
        mov     ecx,1
        mov     ah,46h                  ; ... back over handle 1
        int     21h
        call    own_shut                ; parking slot freed
        pop     ebx
rdr_in:
        cmp     ebx,-1
        je      rdr_done
        xor     ecx,ecx
        mov     ah,46h
        int     21h
        call    own_shut
rdr_done:
        call    od_reset                ; ...and back to what it was
        pop     ecx
        pop     ebx
        pop     eax
        ret

;=====================================================================
; exec_pipeline - a line with '|' in it.  Stages run left to right,
; each one's stdout caught in a temp file the next one reads.  The
; statics are safe: an inner exec_line never sees a '|' (this split
; consumed them all), so pipelines cannot nest.
;=====================================================================
exec_pipeline:
        mov     [pip_cur],esi
        mov     byte ptr [pip_toggle],0
        mov     byte ptr [pip_live],1   ; a ^C deletes the files too:
                                        ; see cmd_gohome
        mov     dword ptr [rx_pin],0    ; stage 1 keeps the real stdin
pip_stage:
        mov     esi,[pip_cur]
        mov     dword ptr [pip_next],0
        xor     ah,ah                   ; AH = inside a quoted span
pip_scan:
        mov     al,[esi]
        or      al,al
        jz      pip_cut
        cmp     byte ptr [adv_parse],0
        je      pip_nq
        cmp     al,'"'
        jne     pip_nq
        call    q_toggle
pip_nq:
        or      ah,ah
        jnz     pip_step
        cmp     al,'|'
        je      pip_bar
pip_step:
        inc     esi
        jmp     short pip_scan
pip_bar:
        mov     byte ptr [esi],0        ; this stage ends here
        inc     esi
        mov     [pip_next],esi
pip_cut:
        mov     dword ptr [rx_pout],0
        cmp     dword ptr [pip_next],0  ; last stage keeps real stdout
        je      pip_run
        call    pip_wname
        mov     [rx_pout],edx
pip_run:
        mov     esi,[pip_cur]
        call    redir_parse             ; the stage's own < and >
        call    redir_run               ; a failed stage still lets
                                        ; the rest of the line try
        cmp     dword ptr [pip_next],0
        je      pip_done
        call    pip_wname               ; what this stage wrote is
        mov     [rx_pin],edx            ; what the next one reads
        xor     byte ptr [pip_toggle],1
        mov     eax,[pip_next]
        mov     [pip_cur],eax
        jmp     pip_stage
pip_done:
        mov     edx,OFFSET pipe1_name   ; take the plumbing down
        mov     ah,41h
        int     21h
        mov     edx,OFFSET pipe2_name
        mov     ah,41h
        int     21h
        mov     byte ptr [pip_live],0
        ret

; pip_wname - EDX = the pipe file the CURRENT stage writes into
pip_wname:
        mov     edx,OFFSET pipe1_name
        cmp     byte ptr [pip_toggle],0
        je      pip_wout
        mov     edx,OFFSET pipe2_name
pip_wout:
        ret

;=====================================================================
; Redirection state and messages
;=====================================================================
rx_flags    db  0
pip_toggle  db  0
pip_live    db  0                       ; a pipeline is running: its files
                                        ; may be on the disk
rx_inname   db  RXNAME_MAX dup(0)
rx_outname  db  RXNAME_MAX dup(0)
rx_pin      dd  0                       ; pipe feed for this stage, or 0
rx_pout     dd  0                       ; pipe catch for this stage, or 0
pip_cur     dd  0
pip_next    dd  0

pipe1_name  db  '%PIPE1.$$$',0
pipe2_name  db  '%PIPE2.$$$',0

msg_nocreate db 'File creation error',13,10,'$'
msg_handles db  'Too many open files',13,10,'$'
msg_rxlong  db  'Redirection path too long',13,10,'$'
