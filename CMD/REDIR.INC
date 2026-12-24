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
; through.
;
; THEY ARE OPENED ONCE THE COMMAND IS FOUND (rd_open, from exec_core):
; our own command before it starts, a program or a batch file once the
; search has found it.  A drive change and a line with no command open
; nothing, as on 6.22 (SH61 m622RD1; SD24; opened until 2026-12-24).  A
; program that is not there opens, makes and empties nothing - "NOSUCH >
; OLD.TXT" leaves OLD.TXT as it was, and "NOSUCH < NOFILE" is "Bad
; command or file name" - as on MS-DOS 6.22 (measured 2026-12-23, SH61
; m622SR, m622RD1; AFTER-REVIEW item 61 SD14).  Everything was opened
; before the search until then, and a typing slip emptied the file.
; IF still has its redirection in force before it looks at its
; condition - a false IF leaves an empty target file - as 6.22's does.
;
; A FOR'S REDIRECTION IS OPENED BEFORE THE FOR STARTS AND AGAIN FOR EACH
; ITEM, once the item's command is found (for_exec), as 6.22's FOR opens
; it: FOR %%A IN (a b) DO ECHO %%A > F leaves "b" in F, >> adds both,
; FIND's output for the last item is all that is left, and one that
; cannot be opened is said once and ends the FOR (measured 2026-12-23,
; SH61 m622RD2, m622RF; AFTER-REVIEW item 61 SD13, SQ15).  The FOR's
; items all went into one file, opened once, until then.
;
; Pipes are DOS pipes: sequential, through temp files in the current
; directory (%PIPE1.$$$ and %PIPE2.$$$, alternating), stage by stage
; left to right.  Nothing runs concurrently, exactly like the real
; thing.  A stage's pipe files are opened at once, whatever the stage
; is; its own < and > when its command is found, over them.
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
IF RXNAME_MAX NE SPATH_MAX
        .ERR    for_rdin and for_rdout (BATCH.INC) are SPATH_MAX long
ENDIF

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
; xl_stage - the command at ESI, with no '|' in it: its < > >> taken
;            off (redir_parse) to be opened once it is found (redir_run);
;            nothing redirected costs nothing.
xl_stage:
        call    redir_parse
        cmp     byte ptr [rx_flags],0
        jne     redir_run
        jmp     xl_core
xl_pipe:
        pop     esi
        jmp     exec_pipeline

;---------------------------------------------------------------------
; redir_run - exec_core on the stripped line at ESI, with what
;             redir_parse found waiting in a record (rd_mark) for
;             rd_open, and the standard handles put back afterwards.
;
; THE RECORD IS ON THE STACK, not in statics: exec_core can re-enter
; exec_line (IF, FOR, CALL), and an inner line parses over the statics -
; rd_open has used them by then, and the record keeps what it opened.
;
; rd_mark - a record onto the CALLER's stack, and made the one waiting
;           ([rd_slot]): EDX -> the names (the input's, then the
;           output's RXNAME_MAX on), AL = the RX_ flags, AH = 1 for a
;           FOR's item (IF leaves it to its command: tbl_run).  The
;           parked handles' depth is [own_depth] now.  EAX and EDI lost.
; rd_drop - the caller's record off its stack, [rd_slot] as it was
;           before it, and the handles it opened put back
;           (redir_restore).  EBX, ECX and EDI lost.
;---------------------------------------------------------------------
redir_run:
        mov     al,[rx_flags]
        xor     ah,ah
        mov     edx,OFFSET rx_inname
        call    rd_mark
        call    xl_core
        call    rd_drop
        ret

rd_mark:
        pop     edi                     ; the way back
        push    dword ptr [rd_slot]     ; RR_OUTER
        push    edx                     ; RR_NAMES
        movzx   eax,ax                  ; AL the flags, AH "an item"
        shl     eax,8
        mov     al,[own_depth]
        xchg    al,ah
        push    eax                     ; RR_FLAGS, RR_DEPTH, RR_ITEM
        push    -1                      ; RR_OUT: nothing parked yet
        push    -1                      ; RR_IN
        mov     [rd_slot],esp
        jmp     edi

rd_drop:
        pop     edi
        pop     ebx                     ; RR_IN
        pop     ecx                     ; RR_OUT
        add     esp,8
        pop     dword ptr [rd_slot]     ; RR_OUTER
        push    edi
        jmp     redir_restore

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
; Abort stopped, goes with them), and the FOR's flags as they were.  The
; command's own redirection is opened inside the frame (rd_open), but
; the copies it parks are listed at the depth outside it (RR_DEPTH), so
; own_pass leaves them and the record's owner (redir_run, for_exec,
; exec_pipeline) still puts them back.  Each command run this way costs
; two 45h and two 3Eh; outside a FOR nothing changes.  Registers as
; exec_core leaves them.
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
        ; A record made in the command went with its stack.  Whoever made
        ; one outside puts [rd_slot] back as it drops it (rd_drop), and no
        ; command runs before that.
        mov     dword ptr [rd_slot],0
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
;             ECHO or a SET, or an IF, a FOR or a CALL, whose own
;             command is trimmed or kept when it comes back through
;             exec_line.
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
        cmp     eax,00544553h           ; "SET"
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
; SH61 m622EI; AFTER-REVIEW item 61 SN11).  NOR SET'S: "SET X=abc   "
; sets "abc   ", and "SET Y=   " three blanks, tabs kept too, as 6.22's
; SET and COMMAND.COM's do (measured 2026-12-24, SH61 m622S5, m622KS5;
; AFTER-REVIEW item 61 SD23).  SET's were cut until 2026-12-24, and
; "SET Y=   " took Y away.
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
; rd_open - what the waiting record ([rd_slot], rd_mark) holds put in
;           force, once: exec_core calls it when the command is found -
;           before one of our own commands starts, when a program or a
;           batch file has been found (tx_found).  CF set when a file
;           cannot be opened: the message has been said, [rx_failed] is
;           set, and the command must not run; what did open is put back
;           when the record goes (rd_drop).  Nothing waiting: CF clear.
;           [rd_last] is the record, or 0, for FOR (for_rdtake).  Every
;           register kept.
;---------------------------------------------------------------------
rd_open:
        pushad
        mov     ebp,[rd_slot]
        mov     [rd_last],ebp
        or      ebp,ebp
        jz      rdo_out                 ; (CF clear)
        mov     dword ptr [rd_slot],0   ; once
        mov     bl,[ebp+RR_FLAGS]
        mov     edx,OFFSET msg_rxlong
        test    bl,RX_LONG
        jnz     rdo_say
        mov     edx,[ebp+RR_NAMES]
        xor     ecx,ecx                 ; < over handle 0
        test    bl,RX_IN
        jz      rdo_noin
        call    rd_one
        jc      rdo_fail
rdo_noin:
        test    bl,RX_OUT
        jz      rdo_done
        add     edx,RXNAME_MAX          ; > and >> over handle 1
        inc     ecx
        mov     al,bl
        call    rd_one
        jc      rdo_fail
rdo_done:
        call    od_reset                ; handle 1 may be a device now
        clc
rdo_out:
        popad
        ret
rdo_say:
        call    eprint
rdo_fail:
        mov     byte ptr [rx_failed],1
        stc
        jmp     short rdo_out

;---------------------------------------------------------------------
; rd_one - the file EDX names over handle ECX: 0, opened to read; 1,
;          made new - or, with RX_APP in AL, opened at its end and made
;          only when it is not there.  The handle it replaces is kept in
;          a copy that the record at EBP holds (RR_IN, RR_OUT) and lists
;          at the record's depth (RR_DEPTH), so that an Abort in the
;          command leaves the copy for the record's owner to put back.
;          CF set, the message said and the file closed, when it cannot
;          be done.  EAX and EDI are lost.
;
; A SIGN WITH NO NAME AFTER IT ("DIR <") is a syntax error.
;---------------------------------------------------------------------
rd_one:
        push    ebx
        push    ecx
        push    edx
        cmp     byte ptr [edx],0
        je      ro_syntax
        jecxz   ro_read
        test    al,RX_APP
        jz      ro_make
        mov     ax,3D01h                ; >>: opened to write ...
        int     21h
        jc      ro_make                 ; ... or made if new
        movzx   edi,ax
        movzx   eax,ax                  ; every handle here goes on the
        call    own_open                ; ^C list (own_add, CMD.ASM)
        mov     ebx,edi
        xor     ecx,ecx
        xor     edx,edx
        mov     ax,4202h                ; ... standing at the END
        int     21h
        jmp     short ro_park
ro_make:
        xor     ecx,ecx                 ; plain attributes
        mov     ah,3Ch                  ; made, or emptied
        int     21h
        jc      ro_nocreate
        jmp     short ro_got
ro_read:
        mov     ax,3D00h
        int     21h
        jc      ro_nofile
ro_got:
        movzx   edi,ax                  ; EDI = the file
        movzx   eax,ax
        call    own_open
ro_park:
        mov     ebx,[esp+4]             ; the handle (ECX at entry)
        mov     ah,45h                  ; a copy of what it is now
        int     21h
        jc      ro_full
        movzx   eax,ax
        mov     dl,[ebp+RR_DEPTH]
        xchg    dl,[own_depth]
        call    own_open                ; listed at the record's depth
        mov     [own_depth],dl
        mov     [ebp+ebx*4],eax         ; RR_IN or RR_OUT
        mov     ecx,ebx
        mov     ebx,edi
        mov     ah,46h                  ; the file becomes the handle
        int     21h
        call    own_shut                ; and its own handle goes
        clc
ro_back:
        pop     edx
        pop     ecx
        pop     ebx
        ret
ro_full:
        mov     ebx,edi                 ; the file opened but not put in
        call    own_shut
        mov     edx,OFFSET msg_handles
        jmp     short ro_say
ro_syntax:
        mov     edx,OFFSET msg_syntax
        jmp     short ro_say
ro_nofile:
        mov     edx,OFFSET msg_notfound
        jmp     short ro_say
ro_nocreate:
        mov     edx,OFFSET msg_nocreate
ro_say:
        call    eprint                  ; standard error, which no
        stc                             ; redirection has moved
        jmp     short ro_back

;---------------------------------------------------------------------
; redir_restore - undo rd_one.  EBX/ECX = the parked handles a record
;                 kept (rd_drop); -1 means that direction was never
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
;
; A STAGE'S PIPE FILES ARE OPENED AT ONCE, whatever the stage is, as
; 6.22 makes them: NOSUCH | FIND "x" > F says "Bad command or file name"
; and FIND reads an empty pipe into F (measured 2026-12-23, SH61 m622SR,
; m622RD3).  The stage's own < and > are opened over them once its
; command is found (redir_run).
;
; A STAGE WHOSE OWN REDIRECTION FAILS ENDS THE PIPE, as 6.22 ends it:
; ECHO x < NOFILE | FIND "x" > PF.TXT says "File not found" once and
; makes no PF.TXT (measured 2026-12-23, SH61 m622RF, m622RD3; AFTER-
; REVIEW item 61 SD16).  The next stage ran until 2026-12-23, said "File
; not found" again for the pipe file that was never made, and stopped.
;=====================================================================
exec_pipeline:
        push    dword ptr [rd_slot]     ; nothing waiting outside this line
        mov     dword ptr [rd_slot],0   ; is the stages' (a FOR's item)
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
        xor     eax,eax                 ; a record for the pipe files,
        call    rd_mark                 ; which rd_open finds empty
        mov     ebp,esp
        mov     edx,[rx_pin]            ; what the stage before wrote
        or      edx,edx
        jz      pip_noin
        xor     ecx,ecx
        call    rd_one
        jc      pip_fail
pip_noin:
        cmp     dword ptr [pip_next],0  ; last stage keeps real stdout
        je      pip_run
        call    pip_wname
        mov     ecx,1
        xor     eax,eax                 ; made new
        call    rd_one
        jc      pip_fail
pip_run:
        call    od_reset                ; handle 1 may be a file now
        mov     byte ptr [rx_failed],0
        mov     esi,[pip_cur]
        call    xl_stage                ; the stage's own < and >
pip_ran:
        call    rd_drop
        cmp     byte ptr [rx_failed],0  ; its redirection failed: the
        jne     pip_done                ; rest of the line does not run
        cmp     dword ptr [pip_next],0
        je      pip_done
        call    pip_wname               ; what this stage wrote is
        mov     [rx_pin],edx            ; what the next one reads
        xor     byte ptr [pip_toggle],1
        mov     eax,[pip_next]
        mov     [pip_cur],eax
        jmp     pip_stage
pip_fail:
        mov     byte ptr [rx_failed],1    ; a pipe file: said, and the end
        jmp     short pip_ran
pip_done:
        mov     edx,OFFSET pipe1_name   ; take the plumbing down
        mov     ah,41h
        int     21h
        mov     edx,OFFSET pipe2_name
        mov     ah,41h
        int     21h
        mov     byte ptr [pip_live],0
        pop     dword ptr [rd_slot]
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
rd_slot     dd  0                       ; the record whose redirections wait
                                        ; for rd_open (rd_mark), or 0
rd_last     dd  0                       ; the one rd_open last took, or 0
rx_failed   db  0                       ; rd_open could not open one: the
                                        ; pipe or the FOR ends (cleared by
                                        ; exec_pipeline and for_exec)
pip_cur     dd  0
pip_next    dd  0

pipe1_name  db  '%PIPE1.$$$',0
pipe2_name  db  '%PIPE2.$$$',0

msg_nocreate db 'File creation error',13,10,'$'
msg_handles db  'Too many open files',13,10,'$'
msg_rxlong  db  'Redirection path too long',13,10,'$'
