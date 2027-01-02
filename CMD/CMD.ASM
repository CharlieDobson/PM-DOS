;=====================================================================
; CMD.ASM - CMD.EXE, the PM-DOS command interpreter
;
; A D32 executable, loaded by PMDOS into a slot of its own and re-loaded
; whenever it terminates.  Until v0.60 it was called COMMAND.COM.
;
; IT IS NOT THE SHELL DOS PROGRAMS GET, and that is why it was renamed.
; A DOS program that shells out runs whatever COMSPEC names, in its DOS
; box, as a real-mode program - and under Windows standard mode the
; kernel is parked and nothing 32-bit can run at all.  So COMSPEC names
; CMD\COMMAND\COMMAND.ASM's COMMAND.COM, a 16-bit interpreter with DOS
; 6.22's command set, and this one - the one the machine boots into -
; took the name OS/2 and NT gave theirs (see set_comspec).
;
; Talks to the system exclusively through INT 21h - if a command
; cannot be written against the DOS API, the API is what gets fixed.
;
; Internal commands:
;   BREAK CALL CD CHCP CHDIR CLS COPY CTTY DATE DEL DIR DOSKEY ECHO ERASE
;   EXIT FOR GOTO IF LH LOADHIGH MD MKDIR PATH PAUSE PROMPT RD REM REN
;   RENAME RMDIR SET SHIFT TIME TYPE VER VERIFY VOL  plus  A: / B:  drive
;   changes.  DOSKEY is internal here and its editor always on - see
;   DOSKEY.INC.  CHOICE and MEM are deliberately NOT here: both are
;   externals in MS-DOS and externals here - CMD\CHOICE\CHOICE.ASM and
;   CMD\MEM\MEM.ASM.
; Anything else is handed to INT 21h/4Bh EXEC as NAME.COM / NAME.EXE,
; or interpreted as NAME.BAT - see BATCH.INC.
;
; Linked with:  wlink form raw bin option offset=0x141000
;=====================================================================
        .386
        INCLUDE PMDOS.INC
        INCLUDE CQPUT.INC               ; in_eof (macros only)

CMDLINE_MAX     EQU     128             ; a typed line, CR in: 127 characters,
                                        ; MS-DOS 6.22's room (SH61 m622K7;
                                        ; AFTER-REVIEW item 61 SD33), where
                                        ; it was 119 until 2026-12-24
ASK_MAX         EQU     128             ; DATE's and TIME's answer, CR in:
                                        ; 127 characters, MS-DOS 6.22's
                                        ; room (S61 m622DL2; AFTER-REVIEW
                                        ; item 61 S2), where it was 39
ENV_SIZE        EQU     1024
BM_ROOM         EQU     14              ; PMDOS_BATCH=1 and its NUL, past
                                        ; ENV_SIZE: bm_on's entry fits a
                                        ; full environment (2026-12-24)
QVERB_MAX       EQU     128             ; a quoted verb (a long path)
PATHDIR_MAX     EQU     128             ; one PATH= directory
COPYBUF_SIZE    EQU     8192
; One path the shell puts together itself - COPY's source and target,
; DEL's victim, DIR's directory, REN's old and new names.  LFN_MAX
; because that is the kernel's own ceiling: 7160h writes up to that
; many bytes, and a found long name alone can be 259 characters.  Every
; join into one of these goes through path_cat, which refuses a path
; that will not fit rather than writing past the end of the buffer.
SPATH_MAX       EQU     LFN_MAX

; adv_parse: how a line's quotes are read.  bat_getline sets it for
; each line of a batch file, the prompt and COMMAND /C for theirs.
AP_STRICT       EQU     0               ; a quote is an ordinary character
AP_NT           EQU     1               ; the prompt and .CMD files: NT's
                                        ; reading, a leading quote groups
AP_W95          EQU     2               ; .BAT files: Windows 95's
                                        ; COMMAND.COM's reading (q_word)

; Command switches, as sw_scan reports them: one bit per letter, bit 0
; for /A up to bit 25 for /Z.  Up here rather than beside sw_scan
; because wasm cannot size a forward-referenced EQU used as an
; immediate - the uses come hundreds of lines before the definition.
SW_A            EQU     00000001h       ; bit 'A' - 'A'
SW_B            EQU     00000002h       ; bit 'B' - 'A'
SW_C            EQU     00000004h       ; bit 'C' - 'A'
SW_L            EQU     00000800h       ; bit 'L' - 'A'
SW_O            EQU     00004000h       ; bit 'O' - 'A'
SW_P            EQU     00008000h       ; bit 'P' - 'A'
SW_S            EQU     00040000h       ; bit 'S' - 'A'
SW_V            EQU     00200000h       ; bit 'V' - 'A'
SW_W            EQU     00400000h       ; bit 'W' - 'A'

; Per-switch argument text: "/A:-H-S-D-A-R" is eleven characters after
; the letter, which is why this is sixteen and not the eight it was
; when /O's "-G-N" was the longest thing anybody stuck to a switch.
SW_ARGSH        EQU     4               ; log2 of it, for the indexing
SW_ARGMAX       EQU     16

; A row of cmd_table: the verb, what runs it, the help /? prints, and
; the flags that say how /? is recognised for it.  Same reason as the
; block above for being up here - tbl_miss and help_wanted are both
; a long way in front of the table itself.
CMDE_NAME       EQU     0
CMDE_FUNC       EQU     4
CMDE_HELP       EQU     8
CMDE_FLAGS      EQU     12
CMDE_SIZE       EQU     16

CF_HELPALONE    EQU     00000001h       ; /? only when it is the whole
                                        ; argument (see help_wanted)
CF_PREFIX       EQU     00000002h       ; "CD..", "CD\DOS", "DIR\TESTS":
                                        ; the verb may run straight into
                                        ; a '.' or a '\' (see tbl_prefix)

DIR_PAGE        EQU     SCR_ROWS - 1    ; listing lines between /P stops
DIR_MAXKEY      EQU     8               ; sort keys in one /O
DIR_MAXDEPTH    EQU     32              ; how far /S will descend
DIR_SUBNAME     EQU     16              ; one subdirectory's 8.3 name

; COPY's /A and /B, per item.  UNSET is a third state and has to be:
; the DEFAULT depends on whether the whole command turned out to be a
; concatenation, which is not known until the line has been read.
CPM_ASCII       EQU     0
CPM_BINARY      EQU     1
CPM_UNSET       EQU     0FFh

; /O's collected entry.  A find record is 318 bytes and a directory
; can hold thousands of them, so what is kept is the six fields the
; listing actually prints and nothing else - and printing puts them
; back into a find record, so that the two code paths that draw a row
; stay one piece of code.
DR_ATTR         EQU     0               ; db
DR_TIME         EQU     2               ; dw
DR_DATE         EQU     4               ; dw
DR_SIZE         EQU     8               ; dd
DR_NAME         EQU     12              ; 13 bytes - the 8.3 alias
DR_LONG         EQU     28              ; 132 bytes - the long name
DR_LEN          EQU     160

; TWO SEGMENTS, ONE GROUP, as FDISK and PMDOS.SYS are laid out: _CMD is
; the file and _CMDB is the buffers behind it that start out empty,
; which the link places after the code and the raw output does not
; write.  The copy buffer and the environment were nine kilobytes of
; zeros in a file the boot diskette has no cluster to spare for.  A
; buffer goes there by closing _CMD, declaring it in _CMDB with dup(?)
; and opening _CMD again; the kernel clears what the header's BSS field
; counts, and the header takes the count from the two labels.
CMDG    GROUP   _CMD, _CMDB

_CMDB   SEGMENT USE32 DWORD PUBLIC 'BSS'
cmdb_start  LABEL BYTE
_CMDB   ENDS

_CMD    SEGMENT USE32 PUBLIC 'CODE'
        ASSUME  CS:CMDG, DS:CMDG, ES:CMDG, SS:CMDG
        ORG     0

;=====================================================================
; D32 header - the file is the memory image, less _CMDB
;=====================================================================
        D32_HEAD SLOT_IMAGE,<OFFSET cmd_entry>,<cmdb_end - cmdb_start + 16>,32768
                                        ; +16: the BSS segment is aligned

;=====================================================================
; Entry
;=====================================================================
; NO BANNER.  The interpreter says nothing on load - which matters
; more than it looks, because cmd_entry runs again on every reload of
; the shell, so a banner would be printed on every EXIT as well as at
; boot.  VER still reports the version, and that is where a version
; belongs.
cmd_entry:
        mov     edx,OFFSET dta
        mov     ah,1Ah                  ; our DTA
        int     21h

        ; THE COUNTRY'S WAY OF WRITING A NUMBER, A DATE AND A TIME, from
        ; 38h: the thousands separator for DIR's numbers, the order a
        ; date's three numbers come in and what goes between them, and
        ; what goes between hours and minutes.  COUNTRY= in CONFIG.SYS
        ; decides; without one the kernel answers for the United
        ; States, and what is here already is that.  Asked on every
        ; reload of the interpreter, so CHCP and a program that sets
        ; the country are seen at the next prompt.
        mov     edx,OFFSET ctry_buf
        mov     ax,3800h
        int     21h
        jc      ce_nosep
        mov     al,[ctry_buf+7]
        or      al,al
        jz      ce_nodec
        cmp     al,'$'                  ; 09h would end the number there
        je      ce_nodec                ; (as MEM refuses it)
        mov     [dec_sep],al
ce_nodec:
        mov     al,[ctry_buf+09h]       ; the decimal point (dir_putbytes)
        or      al,al
        jz      ce_nopt
        cmp     al,'$'
        je      ce_nopt
        mov     [dec_pt],al
ce_nopt:
        mov     al,[ctry_buf+0Bh]
        or      al,al
        jz      ce_nodate
        mov     [date_sep],al
ce_nodate:
        mov     al,[ctry_buf+0Dh]
        or      al,al
        jz      ce_notime
        mov     [time_sep],al
ce_notime:
        mov     al,[ctry_buf+11h]       ; TIME /T: twelve hours or 24
        and     al,1
        mov     [clock24],al
        mov     al,[ctry_buf]           ; 0 month first, 1 day first, 2
        cmp     al,2                    ; year first
        ja      ce_nosep
        mov     [date_ord],al
ce_nosep:

        ; ^C is OURS: hook INT 23h so a break lands back at the
        ; prompt (or terminates a running child) instead of taking
        ; the whole interpreter down through the kernel's default.
        ; The saved ESP is the longjmp target - the entry-level
        ; stack IS the main-loop-level stack.
        mov     [break_esp],esp
        mov     edx,OFFSET int23_hand
        mov     ax,2523h
        int     21h

        ; ...and so is the Abort, Retry, Fail? prompt.  The kernel's
        ; own INT 24h answers "fail" silently, which is no use to a
        ; person standing in front of an empty floppy drive.
        mov     edx,OFFSET int24_hand
        mov     ax,2524h
        int     21h

        call    ky_init                 ; DOSKEY's pool: history and macros
        call    inherit_env             ; what CONFIG.SYS SET= left us
        mov     esi,OFFSET bm_clear     ; not ours: whoever started us was
        call    env_set                 ; running a batch file (bm_on)
        call    set_comspec             ; before AUTOEXEC can read it
        call    cmd_startup             ; /P, /C and AUTOEXEC.BAT

;=====================================================================
; The read-eval loop.  Getting the line and running it are separate so
; that a batch file can be the source just as easily as the keyboard,
; and so that IF and FOR can feed a line straight back in.
;=====================================================================
main_loop:
        call    get_line
        jc      ml_blank                ; blank, label, or batch EOF
        push    esi                     ; a line with a command in it owes
        call    skip_blanks             ; a line end before the next
        cmp     byte ptr [esi],0        ; prompt; an empty one, a label or
        pop     esi                     ; a batch EOF owes none
        setne   byte ptr [pr_owed]      ; (pr_linestart)
        call    exec_line
        jmp     main_loop
ml_blank:
        mov     byte ptr [pr_owed],0
        jmp     main_loop

;---------------------------------------------------------------------
; inherit_env - seed our environment block from the one we were given.
;
; A PROGRAM'S ENVIRONMENT ARRIVES BEHIND ITS PSP and the interpreter
; is a program like any other: PSP+2Ch holds the offset of a run of
; ASCIIZ "NAME=value" strings ended by an empty one.  The kernel fills
; it in from CONFIG.SYS's SET= lines, so PATH and TEMP set before the
; shell existed are here waiting when it starts.
;
; It runs BEFORE set_comspec on purpose.  COMSPEC is what this
; interpreter actually is, and a stale one inherited from anywhere
; would name a program that may not be running - so it is written
; afterwards and wins.
;
; Nothing here fails loudly.  An empty or absent block (no SET= line,
; which is the usual case) leaves the environment exactly as it was.
;---------------------------------------------------------------------
inherit_env:
        push    eax
        push    ecx
        push    esi
        push    edi
        ; ds: IS LOAD-BEARING AND ITS ABSENCE COST AN AFTERNOON.  Without
        ; the override wasm makes this a reference INTO _CMD, and wlink's
        ; "option offset=0x2000" then biases it - so the read lands two
        ; pages inside our own image, finds whatever is there, and the
        ; environment silently does not exist.  R3TEST.ASM writes every
        ; one of its PSP reads the same way for the same reason.
        mov     esi,ds:[SLOT_PSP + PSP_ENV]
        or      esi,esi
        jz      ie_out                  ; no environment: nothing to take
ie_str:
        cmp     byte ptr [esi],0
        je      ie_out                  ; the empty string ends the block

        ; env_set wants one ASCIIZ string and this block is a run of
        ; them, so each is copied out before it is offered - env_set
        ; writes into the block it is scanning and must not be handed
        ; a pointer into another one.
        mov     edi,OFFSET set_scratch
        mov     ecx,SCRATCH_MAX - 1
ie_cp:
        mov     al,[esi]
        mov     [edi],al
        inc     esi
        or      al,al
        jz      ie_cpend
        inc     edi
        dec     ecx
        jnz     ie_cp
        mov     byte ptr [edi],0        ; a variable longer than the buffer
ie_skip:                                ; is not silently half-taken: the
        mov     al,[esi]                ; rest of it is stepped over and the
        inc     esi                     ; entry is dropped
        or      al,al
        jnz     ie_skip
        jmp     short ie_str
ie_cpend:

        push    esi
        mov     esi,OFFSET set_scratch
        call    env_set
        pop     esi
        jmp     short ie_str
ie_out:
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; set_comspec - COMSPEC = the 16-bit COMMAND.COM beside this program.
;
; COMSPEC IS READ BY DOS PROGRAMS AND BY NOTHING ELSE, which is the
; whole reason it no longer names this interpreter.  A DOS program
; shelling out - system(), an editor's DOS shell, an installer's
; COMMAND /C SETUP.BAT - runs what COMSPEC says, in its DOS box, and a
; D32 program there prints "This application requires 32-bit DOS mode"
; and stops.  What it needs is a real-mode interpreter, and PM-DOS has
; one: CMD\COMMAND\COMMAND.ASM, installed as COMMAND.COM in the same
; directory as this program.  That is the name OS/2 and NT settled on
; too - CMD.EXE for the system, COMMAND.COM for the DOS sessions.
;
; Where this interpreter is comes from the kernel (21h/F1h AL=3),
; because a SHELL= line can put it anywhere; the file name is swapped
; for COMMAND.COM.  Anything that wants THIS interpreter asks F1h/3
; itself - FOR /F does - and never reads COMSPEC.
;
; An inherited COMSPEC is left alone: a SET COMSPEC= in CONFIG.SYS, or
; one a parent shell passed down, is somebody's choice - MS-DOS's own
; COMMAND.COM, say, for the DOS boxes.  Set before AUTOEXEC.BAT runs,
; because %COMSPEC% in an AUTOEXEC is the whole point.
;---------------------------------------------------------------------
set_comspec:
        mov     esi,OFFSET name_comspec
        call    env_find
        jnc     sc_out                  ; somebody already chose one
        mov     esi,OFFSET lit_comspec  ; "COMSPEC=" into the scratch
        mov     edi,OFFSET set_scratch
        mov     ecx,COMSPEC_PFX
sc_pfx:
        lodsb
        stosb
        loop    sc_pfx
        mov     edx,edi                 ; the kernel appends the path
        mov     ax,0F103h
        int     21h
        jc      sc_out                  ; an older kernel: no COMSPEC
        cmp     byte ptr [edi],0        ; nor an empty one
        je      sc_out
        mov     esi,edi                 ; the directory: up to the last
sc_dir:                                 ; '\' or ':'
        lodsb
        or      al,al
        jz      sc_named
        cmp     al,'\'
        je      sc_mark
        cmp     al,':'
        jne     sc_dir
sc_mark:
        mov     edi,esi
        jmp     short sc_dir
sc_named:
        mov     esi,OFFSET lit_dosshell ; and the 16-bit shell's name
sc_name:
        lodsb
        stosb
        or      al,al
        jnz     sc_name
        mov     esi,OFFSET set_scratch
        call    env_set
sc_out:
        ret

;---------------------------------------------------------------------
; get_line - the next command to run.  CF clear: ESI -> ASCIIZ text.
;---------------------------------------------------------------------
get_line:
        cmp     dword ptr [bat_cur],0
        jne     bat_getline             ; a batch file is running

        ; COMMAND /C: the one command, and then - once any batch file
        ; it started has run to its end, which is why this is after the
        ; test above - the errorlevel it left, back to whoever ran us.
        cmp     byte ptr [c_once],0
        je      gl_console
        cmp     byte ptr [c_once],1
        jne     gl_leave
        mov     byte ptr [c_once],2
        mov     byte ptr [adv_parse],1  ; typed, in effect, at a prompt
        mov     esi,OFFSET c_line
        clc
        ret
gl_leave:
        mov     al,[errorlevel]
        mov     ah,4Ch
        int     21h
gl_console:

        ; NOTHING IS OWED TO A DISK WHEN THE PROMPT APPEARS.  AH=0Dh
        ; is DOS's disk reset and the kernel's write cache treats it
        ; as the commit point: every sector held is on the medium
        ; before the cursor comes back, so the window in which turning
        ; the machine off loses a write is one command long and never
        ; includes the time the user spends thinking.  It costs
        ; nothing when there is nothing dirty, which is most prompts.
        mov     ah,0Dh
        int     21h

        ; A PROMPT ON A SCREEN THAT CAN SHOW IT.  A DOS program that ends
        ; in a graphics mode leaves it on, as under MS-DOS, and a batch
        ; file's next program finds it there - which is why this is here
        ; and not after every program.  But the console writes characters
        ; into the text page, which no graphics mode shows: the prompt
        ; and everything typed at it would be invisible.  21h/F0h AL=0Eh
        ; sets the text mode the last DOS program started on when the
        ; screen is in a graphics one, and does nothing otherwise.
        mov     ax,0F00Eh
        int     21h

        mov     byte ptr [adv_parse],1  ; the console speaks quotes
        mov     byte ptr [step_flag],0  ; /Y was for the batch file that
                                        ; ran before this prompt

        ; A MACRO OR A Ctrl+T LEFT COMMANDS WAITING: each gets a prompt
        ; of its own and is shown on it, the way DOSKEY feeds them in.
        call    ky_pending
        jnc     gl_out

        ; ECHO OFF HIDES THE PROMPT, line end and all, until ECHO ON, as
        ; in MS-DOS 6.22 (measured 2026-12-09): what is typed meanwhile
        ; starts where the last output stopped, and a PROMPT set
        ; meanwhile is the one ECHO ON shows.
        cmp     byte ptr [echo_flag],0
        je      gl_noprompt
        call    put_prompt
gl_noprompt:
        mov     esi,OFFSET cmd_buf
        mov     byte ptr [esi],CMDLINE_MAX
        call    ky_readline             ; the editor, history and all -
        jnc     gl_edited               ; when both ends are the console
        mov     edx,OFFSET cmd_buf
        mov     ah,0Ah
        int     21h
        call    gl_term
        clc
        ret
gl_edited:
        call    gl_term
        call    ky_expand               ; CF: it became waiting commands,
gl_out:                                 ; and the first comes round next
        ret

; gl_term - the line in cmd_buf, as 0Ah leaves it, into an ASCIIZ at
;           ESI; the cursor to the next line, which 0Ah does not do.
gl_term:
        call    put_crlf
        mov     esi,OFFSET cmd_buf
        movzx   ecx,byte ptr [esi+1]
        mov     byte ptr [esi+ecx+2],0  ; CR -> NUL
        lea     esi,[esi+2]
        ret

;=====================================================================
; int23_hand - the INT 23h handler.  Two very different ^Cs:
;
; A child program running: the break belongs to IT.  Terminate it
; with 4Ch right from here - the kernel unwinds into our own EXEC
; frame and try_exec returns normally, which is precisely what the
; default kernel handler would have done.
;
; Our own command, batch file or prompt: longjmp back to the main
; loop.  The stack is reset wholesale (both interrupt frames and
; whatever parsing was underway are abandoned), what the command had
; open is given back (own_free), the standard handles are forced back
; onto CON, because a break in the middle of a redirected command
; would otherwise leave a FILE installed as stdout - forcing CON over
; the slots also closes, and flushes, that file on the way - and a
; batch file that was running asks whether to go on (brk_batch).
;
; A child that a ^C ends here is noted (child_brk): try_exec, once it
; is back, goes home the same way, and the batch question is asked
; after a program too, as MS-DOS asks it.
;
; A ^C WHILE THE QUESTION IS UP is ignored: the handler IRETs, and the
; kernel takes that as the ^C swallowed.
;=====================================================================
int23_hand:
        cmp     byte ptr [brk_asking],0
        jne     i23_ignore
        mov     byte ptr [brk_abort],0  ; a ^C: the batch question
        cmp     byte ptr [in_child],0
        je      cmd_gohome
        mov     byte ptr [child_brk],1  ; try_exec asks once it is back
        mov     ax,4C00h                ; the child dies; we come back
        int     21h                     ; through our own EXEC call
i23_ignore:
        iretd

;---------------------------------------------------------------------
; cmd_gohome - abandon whatever was running and come up at the prompt.
;
; Both a ^C and an Abort at the critical-error prompt end here, and
; the first thing either of them does is tell the kernel that the
; handler it called is not coming back.  The kernel holds INT 24h
; locked against itself for the length of a handler, and a longjmp
; would carry that lock off with it - after which every critical
; error would quietly answer itself "fail" forever.  For a plain ^C
; the call is a no-op, which is the cheapest kind of correctness.
;
; AN ABORT INSIDE A FOR ENDS THAT ONE COMMAND, AND THE FOR GOES ON with
; its next item, as MS-DOS 6.22's does (measured: S61 m622FD1, SH61
; m622FD3; AFTER-REVIEW item 61 SN1); the line of a file a pass CALLed
; is one command too, and the file goes on.  Every command run inside a
; FOR has a way back (xl_core, REDIR.INC, [ab_esp]): what the command
; had open is given back (own_pass), VERIFY too, and xl_core puts the
; standard handles back as they were when the command began.  So has
; FOR's search of a pattern in its set (fr_find, BATCH.INC; xc_try).  A
; ^C, and an Abort outside a FOR, come home as before.  Until 2026-12-23
; an Abort ended the FOR too.
;---------------------------------------------------------------------
XC_DUP1         EQU     0               ; xl_core's frame, at [ab_esp]: the
XC_DUP0         EQU     4               ; copies of handles 1 and 0 (-1:
                                        ; none), then for_busy, call_flag,
XC_STATE        EQU     8               ; fx_stop and the depth outside
XC_PARKED       EQU     12              ; (bytes 0-3), fx_parked and the
XC_OUTER        EQU     16              ; [ab_esp] of the command around it

RR_IN           EQU     0               ; a redirection's record (rd_mark,
RR_OUT          EQU     4               ; REDIR.INC): the copies parked of
RR_FLAGS        EQU     8               ; handles 0 and 1 (-1: none), the
RR_DEPTH        EQU     9               ; RX_ flags, the depth they are
RR_ITEM         EQU     10              ; listed at, 1 for a FOR's item, the
RR_NAMES        EQU     12              ; names, and the [rd_slot] before it
RR_OUTER        EQU     16

cmd_gohome:
        mov     ax,0F105h
        int     21h
        cmp     byte ptr [brk_abort],0
        je      cg_home
        mov     eax,[ab_esp]
        or      eax,eax
        jz      cg_home
        mov     esp,eax                 ; the command's way back
        sti
        mov     al,byte ptr [esp+XC_STATE+3]    ; the depth outside it,
        inc     al                              ; and what was taken at
        mov     [own_depth],al                  ; its own goes back
        call    own_pass
        cmp     byte ptr [cp_vfyset],0
        je      cg_pvfy
        call    cp_vfyback
cg_pvfy:
        mov     byte ptr [brk_abort],0  ; brk_batch's part: no question
        jmp     xc_abort
cg_home:
        mov     esp,[break_esp]
        sti                             ; the gate cleared IF; nothing
                                        ; below IRETs to restore it
        call    own_free                ; what the command had open
        cmp     byte ptr [cp_vfyset],0  ; and VERIFY, if a COPY /V was
        je      cg_vfyok                ; under way
        call    cp_vfyback
cg_vfyok:
        mov     dword ptr [rd_slot],0   ; no record waits: the stack it was
                                        ; on has gone (rd_mark)
        mov     dword ptr [ab_esp],0    ; no FOR's command is running
        mov     byte ptr [own_depth],0
        mov     byte ptr [for_busy],0
        mov     dword ptr [fx_parked],0 ; a FOR waiting on a CALLed file
        mov     byte ptr [fx_stop],0
        mov     byte ptr [call_flag],0
        mov     dword ptr [ky_pendp],0  ; and the rest of a macro with it
        mov     byte ptr [pr_owed],1    ; a line end before the prompt, as
                                        ; 6.22 writes one after an Abort
                                        ; (SHELL3 q\m6c2; pr_linestart)

        mov     edx,OFFSET ctty_name    ; consoles back over 0 and 1 - and
                                        ; the CONSOLE, which is not always
                                        ; CON once CTTY has been used
        mov     ax,3D02h
        int     21h
        jc      cb_prompt               ; no CON?  soldier on
        movzx   eax,ax
        mov     [cb_hdl],eax
        mov     ebx,eax
        ; ...and it is told it is the console again, as CTTY told it
        ; (cmd_ctty): a fresh open of COM1 is a plain serial port, and
        ; after a ^C at the terminal FIND and SORT would read it without
        ; an echo.  CON is the console whatever is set.
        mov     ax,4400h
        int     21h
        jc      cb_force
        test    dl,80h
        jz      cb_force
        movzx   edx,dl
        or      dl,3
        mov     ax,4401h
        int     21h
cb_force:
        mov     ebx,[cb_hdl]
        xor     ecx,ecx
        mov     ah,46h
        int     21h
        mov     ebx,[cb_hdl]
        mov     ecx,1
        mov     ah,46h
        int     21h
        mov     ebx,[cb_hdl]
        mov     ah,3Eh
        int     21h
cb_prompt:
        ; A PIPE'S FILES GO TOO, once the console is back over whichever
        ; of them was standard input or output and so is closed.
        cmp     byte ptr [pip_live],0
        je      cb_nopipe
        mov     byte ptr [pip_live],0
        mov     edx,OFFSET pipe1_name
        mov     ah,41h
        int     21h
        mov     edx,OFFSET pipe2_name
        mov     ah,41h
        int     21h
cb_nopipe:
        call    brk_batch               ; and the batch job: ask, or end it
        jmp     main_loop

;---------------------------------------------------------------------
; brk_batch - after a ^C or an Abort, "Terminate batch job (Y/N)?" when
;             a batch file is running, as MS-DOS 6.22 asks (COMMAND1.ASM
;             ContC).  Y ends every batch level; N goes on with the
;             line after the one that was stopped.  The command, and a
;             FOR or a pipe that was running, are over either way, as
;             in ContC: cmd_gohome has let them go.  Under /C there is
;             no question: the batch file ends, and /C with it.
;
; AFTER AN ABORT AT THE CRITICAL ERROR PROMPT THERE IS NO QUESTION, and
; the batch file goes on with its next line, under /C too, as MS-DOS
; 6.22's does (measured 2026-12-22, S61 m622DXN, m622DZN, m622CX,
; m622CZ; AFTER-REVIEW item 61 S1): ce_aborted sets [brk_abort], a ^C
; (int23_hand) and each program run (try_exec) clear it.  Until
; 2026-12-23 an Abort asked, and under /C ended the batch file.  6.22's
; FOR goes on with its next item too (m622FD1); this one's FOR is over.
;
; THE ANSWER IS READ FROM THE CONSOLE, which cmd_gohome has just put
; back over handles 0 and 1, with what was typed ahead thrown away
; first (6.22 asks with 0C01h for the same reason): a key pressed
; before the question was on the screen does not end the job.  07h
; does not look for ^C, so a second ^C arrives here as 03h and is a
; Y, and int23_hand lets one that comes while the question is printed
; go by (brk_asking).
;---------------------------------------------------------------------
brk_batch:
        cmp     byte ptr [brk_abort],0
        je      bb_ask
        mov     byte ptr [brk_abort],0  ; an Abort: no question, and the
        ret                             ; batch file goes on
bb_ask:
        cmp     dword ptr [bat_cur],0
        je      bb_out                  ; no batch file: nothing to ask
        cmp     byte ptr [c_once],0
        jne     bb_end                  ; COMMAND /C: no question
        mov     byte ptr [brk_asking],1
        mov     ax,0C00h                ; typed-ahead keys out
        int     21h
        mov     edx,OFFSET msg_termbat
        call    print
bb_key:
        mov     ah,07h
        int     21h
        or      al,al
        jnz     bb_char
        mov     ah,07h                  ; the second half of a function or
        int     21h                     ; arrow key, which is not an answer
        jmp     short bb_key
bb_char:
        cmp     al,3                    ; ^C at the question: yes, and
        jne     bb_yn                   ; shown as ^C
        mov     dl,'^'
        mov     ah,02h
        int     21h
        mov     dl,'C'
        mov     al,'Y'
        jmp     short bb_say
bb_yn:
        mov     dl,al                   ; the answer is shown as typed
        call    upcase
        cmp     al,'Y'
        je      bb_say
        cmp     al,'N'
        jne     bb_key
bb_say:
        push    eax
        mov     ah,02h                  ; DL
        int     21h
        call    put_crlf
        pop     eax
        cmp     al,'Y'
        jne     bb_out
bb_end:
        call    bat_popall
bb_out:
        mov     byte ptr [brk_asking],0
        ret

;=====================================================================
; WHAT A COMMAND HAS OPEN, for the ^C that abandons it.
;
; cmd_gohome jumps home from the middle of a command, so the command's
; own clean-up never runs: a file TYPE or COPY had open, a search DIR
; had going, the block DIR /O was sorting in, the console a redirection
; had parked.  None of it comes back - handles are the kernel's slots,
; shared with every native program, and the heap is this program's
; until it exits, which the shell does not.  A ^C at the prompt was
; rare enough that it did not show; with BREAK ON, and with ^C looked
; for while DIR and TYPE print, it is not rare.  COMMAND.COM keeps a
; list for the same reason (open_hdls); this one has three kinds.
;
; own_add  - EAX = a file handle, a find handle or a block, and CL =
;            which (OWN_*).  Remembered.  A full table forgets it, and
;            the leak is then the one there always was.
; own_del  - the same two registers.  Forgotten: the command is giving
;            it back itself, now.
; own_free - give back everything still remembered.
; own_pass - give back what was remembered at [own_depth] or deeper: what
;            the command an Abort ended inside a FOR had taken, and not
;            what the FOR and the commands around it hold (cmd_gohome;
;            xl_core counts the depth).
;
; All four preserve every register.  Closing all of handles 5 and up
; instead, as MS-DOS's COMMAND.COM does, would close a parent shell's
; parked console along with ours - a native program's handles are not
; its own table's (JFT.INC says so at length).
;=====================================================================
OWN_FILE        EQU     1               ; 3Eh gives it back
OWN_FIND        EQU     2               ; 71A1h
OWN_BLOCK       EQU     3               ; 49h
OWN_MAX         EQU     64              ; DIR /S holds a block a level, to
                                        ; DIR_MAXDEPTH; a redirection two
                                        ; handles a level, and a command
                                        ; inside a FOR two (xl_core); then
                                        ; the command's.  It was 48 until
                                        ; xl_core's two came, 2026-12-23

own_add:
        push    ebx
        push    edx
        xor     ebx,ebx
oa_scan:
        cmp     byte ptr [own_kind+ebx],0
        je      oa_put
        inc     ebx
        cmp     ebx,OWN_MAX
        jb      oa_scan
        jmp     short oa_out
oa_put:
        mov     [own_kind+ebx],cl
        mov     [own_val+ebx*4],eax
        mov     dl,[own_depth]
        mov     [own_lvl+ebx],dl
oa_out:
        pop     edx
        pop     ebx
        ret

own_del:
        push    ebx
        xor     ebx,ebx
od_scan:
        cmp     [own_kind+ebx],cl
        jne     od_next
        cmp     [own_val+ebx*4],eax
        je      od_hit
od_next:
        inc     ebx
        cmp     ebx,OWN_MAX
        jb      od_scan
        pop     ebx
        ret
od_hit:
        mov     byte ptr [own_kind+ebx],0
        pop     ebx
        ret

;--- own_open - EAX = a file just opened: on the list.  All registers
;---            preserved.
;--- own_shut - EBX = a file own_open listed: off the list, and closed.
;---            AX and the carry as 3Eh leaves them; the rest preserved.
own_open:
        push    ecx
        mov     cl,OWN_FILE
        call    own_add
        pop     ecx
        ret

own_shut:
        push    eax
        push    ecx
        mov     eax,ebx
        mov     cl,OWN_FILE
        call    own_del
        pop     ecx
        pop     eax
        mov     ah,3Eh
        int     21h
        ret

own_free:
        pushad
        xor     ebp,ebp                 ; EBP = the depth from which: all
        jmp     short of_go
own_pass:
        pushad
        movzx   ebp,byte ptr [own_depth]
of_go:
        mov     byte ptr [ob_on],0      ; ^C in a DIR to a file: what was
        mov     dword ptr [ob_n],0      ; waiting to be written is dropped
        mov     byte ptr [brl_keep],0   ; a GOTO's search, if ^C came in
                                        ; one: its file is shut below
        xor     esi,esi
of_lp:
        movzx   ecx,byte ptr [own_kind+esi]
        or      ecx,ecx
        jz      of_next
        movzx   eax,byte ptr [own_lvl+esi]
        cmp     eax,ebp
        jb      of_next                 ; taken outside: not this one's
        mov     byte ptr [own_kind+esi],0
        mov     ebx,[own_val+esi*4]
        cmp     ecx,OWN_FILE
        jne     of_find
        mov     ah,3Eh
        int     21h
        jmp     short of_next
of_find:
        cmp     ecx,OWN_FIND
        jne     of_block
        mov     ax,71A1h
        int     21h
        jmp     short of_next
of_block:
        mov     edx,ebx
        mov     ah,49h
        int     21h
of_next:
        inc     esi
        cmp     esi,OWN_MAX
        jb      of_lp
        popad
        ret

;=====================================================================
; int24_hand - the INT 24h handler: Abort, Retry, Fail?
;
; AH says what happened and what may be answered, AL is the drive and
; DI the error code; PMDOS.INC has the bit layout.  The message goes
; to STDERR and the answer is read from CON opened for the purpose,
; because the command that hit the error is quite likely to have had
; its output redirected into a file - on the very disk that just
; failed, at that.
;
; Abort is the interesting answer.  With a child program running the
; error belongs to IT: answer 2 and the kernel terminates it, handing
; us back through our own EXEC exactly as a ^C does.  For our own
; commands we go home ourselves instead, because answering 2 would
; have the kernel terminate the SHELL - which means reloading
; COMMAND.COM, and running AUTOEXEC.BAT again, off a disk drive that
; has just proved it cannot be read.
;
; Only the answers AH allows are offered, and Abort is always one of
; them - DOS never made abort optional and neither does this.
;=====================================================================
int24_hand:
        sti                             ; the gate cleared IF and the
                                        ; keyboard is about to be asked
        mov     [ce_flags],ah
        mov     [ce_drive],al
        mov     [ce_code],di

;--- THE DEVICE'S NAME, for "Write fault error writing device PRN" as
;--- MS-DOS 6.22 says it.  The kernel copies the header of the device that
;--- failed onto this handler's stack just above the IRETD frame, and ESI
;--- is the copy (KERN3, 2026-12-08: PMDOS.INC, the note above CE_WRITE);
;--- an older kernel handed a kernel address there, which this program
;--- cannot read - never ESP + 12, so that is the test.  The name is
;--- taken now: an Abort of our own command leaves through cmd_gohome,
;--- which gives the stack back.
        mov     byte ptr [ce_dname],0   ; no name known
        lea     ebx,[esp+12]
        cmp     esi,ebx
        jne     ce_named
        test    word ptr [esi+DEVH_ATTR],8000h
        jz      ce_named                ; a disk's stand-in: no name in it
        xor     ecx,ecx
ce_namelp:                              ; the eight characters, up to the
        mov     al,[esi+DEVH_NAME+ecx]  ; first blank
        cmp     al,' '
        jbe     ce_nameend
        mov     [ce_dname+ecx],al
        inc     ecx
        cmp     ecx,8
        jb      ce_namelp
ce_nameend:
        mov     byte ptr [ce_dname+ecx],0
ce_named:

;--- A LINE END BEFORE THE MESSAGE, always, as MS-DOS 6.22 and Windows
;--- 98 write theirs (measured 2026-12-09, SHELL3 q\m6c1, m6q5, w98q5):
;--- a blank line under a line that was finished - the command line,
;--- the answer before - and the next line under a half-written one, so
;--- " Volume in drive is Not ready reading drive B" is never one line.
        mov     esi,OFFSET ce_crlf
        call    ce_puts

;--- "Not ready reading drive A" -------------------------------------
        movzx   eax,byte ptr [ce_code]
        cmp     al,CERR_MAXCODE
        jbe     ce_known
        mov     al,CERR_GENERAL
ce_known:
        mov     esi,dword ptr [ce_msgtbl+eax*4]
        call    ce_puts
        test    byte ptr [ce_flags],CE_CHARDEV
        jz      ce_where                ; a disk: its drive letter
        cmp     byte ptr [ce_dname],0   ; a device: its name, when the
        je      ce_nodrive              ; kernel gave one
ce_where:
        mov     esi,OFFSET ce_reading   ; " reading" / " writing"
        test    byte ptr [ce_flags],CE_WRITE
        jz      ce_dir
        mov     esi,OFFSET ce_writing
ce_dir:
        call    ce_puts
        test    byte ptr [ce_flags],CE_CHARDEV
        jz      ce_drvname
        mov     esi,OFFSET ce_devword   ; " device PRN"
        call    ce_puts
        mov     esi,OFFSET ce_dname
        call    ce_puts
        jmp     short ce_nodrive
ce_drvname:
        mov     esi,OFFSET ce_drvword   ; " drive A"
        call    ce_puts
        mov     al,[ce_drive]
        add     al,'A'
        mov     [ce_letter],al
        mov     esi,OFFSET ce_letter
        call    ce_puts
ce_nodrive:
        mov     esi,OFFSET ce_crlf
        call    ce_puts

;--- The console, for the answer.  No console, no question: fail and
;--- get on.  By NAME and not through handle 2, because the command
;--- that hit the error has very likely had its output redirected
;--- into a file on the disk that just failed - and by the name CTTY
;--- last set, because after a CTTY the console is not CON.
        mov     edx,OFFSET ctty_name
        mov     ax,3D00h
        int     21h
        jc      ce_nocon
        movzx   eax,ax
        mov     [ce_hdl],eax

;--- HANDLE 0 ON THAT CONSOLE while the question is up, and the key read
;--- through 21h/08h: the way COMMAND.COM reads it (savhand), and the
;--- way MS-DOS 6.22 and Windows 98 read theirs.  Every key comes back on
;--- its own, Backspace and the arrow and function keys too, and the
;--- kernel still takes Ctrl+P - the printer echo on or off, which is the
;--- way out of the echo's Abort/Retry loop.  Standard input may be a
;--- file; the copy parked here (ce_in0) is put back before the answer
;--- goes (ce_unpark).  No handle to spare: the console is read through
;--- 3Fh instead, which echoes the key itself (ce_getkey).
        mov     dword ptr [ce_in0],-1
        xor     ebx,ebx
        mov     ah,45h
        int     21h
        jc      ce_ask
        movzx   eax,ax
        mov     [ce_in0],eax
        mov     ebx,[ce_hdl]
        xor     ecx,ecx
        mov     ah,46h
        int     21h
        jnc     ce_ask
        call    ce_unpark               ; (handle 0 as it was)

;--- "Abort, Retry, Fail?" -------------------------------------------
ce_ask:
        mov     esi,OFFSET ce_abort
        call    ce_puts
        test    byte ptr [ce_flags],CE_RETRY_OK
        jz      ce_p2
        mov     esi,OFFSET ce_retry
        call    ce_puts
ce_p2:
        test    byte ptr [ce_flags],CE_IGNORE_OK
        jz      ce_p3
        mov     esi,OFFSET ce_ignore
        call    ce_puts
ce_p3:
        test    byte ptr [ce_flags],CE_FAIL_OK
        jz      ce_p4
        mov     esi,OFFSET ce_fail
        call    ce_puts
ce_p4:
        mov     esi,OFFSET ce_query
        call    ce_puts

;--- EVERY KEY IS SHOWN AFTER THE '?' AS TYPED (ce_showkey), and one
;--- that is not an answer offered gets the question again on the next
;--- line - as MS-DOS 6.22 and Windows 98 ask it, key for key (measured
;--- 2026-12-09: "Abort, Retry?f", then "Abort, Retry?" below; SHELL3
;--- q\m6q5, w98q5).  An arrow or function key is one key: its scan code
;--- is read too, and a blank shown for the pair, where they show the
;--- 00h they read first.
ce_key1:
        call    ce_getkey
        jc      ce_badkey               ; CON at end of file: no answer
        mov     [ce_key],al
        or      al,al
        jnz     ce_keyin
        call    ce_getkey
        mov     byte ptr [ce_key],' '
        jmp     short ce_nokey
ce_keyin:
        call    upcase
        mov     ah,[ce_flags]
        cmp     al,'A'                  ; abort is never disallowed
        jne     ce_notA
        mov     al,CERR_ABORT
        jmp     short ce_answer
ce_notA:
        cmp     al,'R'
        jne     ce_notR
        test    ah,CE_RETRY_OK
        jz      ce_nokey
        mov     al,CERR_RETRY
        jmp     short ce_answer
ce_notR:
        cmp     al,'I'
        jne     ce_notI
        test    ah,CE_IGNORE_OK
        jz      ce_nokey
        mov     al,CERR_IGNORE
        jmp     short ce_answer
ce_notI:
        cmp     al,'F'
        jne     ce_nokey
        test    ah,CE_FAIL_OK
        jnz     ce_isfail
ce_nokey:
        call    ce_showkey
        mov     esi,OFFSET ce_crlf
        call    ce_puts
        jmp     ce_ask
ce_isfail:
        mov     al,CERR_FAIL

ce_answer:
        mov     [ce_resp],al
        call    ce_showkey
        mov     esi,OFFSET ce_crlf
        call    ce_puts
        call    ce_unpark
        mov     ebx,[ce_hdl]
        mov     ah,3Eh
        int     21h
        cmp     byte ptr [ce_resp],CERR_ABORT
        je      ce_aborted
        movzx   eax,byte ptr [ce_resp]
        iretd

ce_badkey:
        call    ce_unpark
        mov     ebx,[ce_hdl]
        mov     ah,3Eh
        int     21h
ce_nocon:
        mov     eax,CERR_FAIL
        iretd

;--- Abort.  Whose program is it? ------------------------------------
ce_aborted:
        mov     byte ptr [brk_abort],1  ; no batch question (brk_batch)
        cmp     byte ptr [in_child],0
        je      ce_ourown
        mov     byte ptr [child_brk],1  ; try_exec asks once it is back
        mov     eax,CERR_ABORT          ; the kernel ends the child and
        iretd                           ; try_exec returns as usual
ce_ourown:
        jmp     cmd_gohome              ; our own command: straight
                                        ; back to the prompt

;---------------------------------------------------------------------
; ce_getkey - AL = the next key of the answer.  Through 21h/08h when
;             handle 0 is on the console (ce_in0), as COMMAND.COM reads
;             it: no echo, every key on its own, Ctrl+P taken by the
;             kernel.  Otherwise one byte of ce_hdl through 3Fh, which
;             echoes it.  CF: nothing to read.  EAX, EBX, ECX, EDX lost.
;---------------------------------------------------------------------
ce_getkey:
        cmp     dword ptr [ce_in0],-1
        je      cgk_con
        mov     ah,08h
        int     21h
        clc
        ret
cgk_con:
        mov     ebx,[ce_hdl]
        mov     ecx,1
        mov     edx,OFFSET ce_key
        mov     ah,3Fh
        int     21h
        jc      cgk_none
        or      eax,eax
        jz      cgk_none
        mov     al,[ce_key]
        clc
        ret
cgk_none:
        stc
        ret

;---------------------------------------------------------------------
; ce_showkey - the key in ce_key after the '?', as MS-DOS 6.22 shows it.
;              Nothing when 3Fh read it (it showed it itself), and
;              nothing for Backspace: 6.22's echo steps back onto the
;              '?', which stays, and the line end follows - the same
;              screen as writing nothing, where PM-DOS's console would
;              rub the '?' out.  Every register kept.
;---------------------------------------------------------------------
ce_showkey:
        cmp     dword ptr [ce_in0],-1
        je      csk_out
        cmp     byte ptr [ce_key],08h
        je      csk_out
        push    esi
        mov     esi,OFFSET ce_key       ; (ce_key+1 is the 0 after it)
        call    ce_puts
        pop     esi
csk_out:
        ret

;---------------------------------------------------------------------
; ce_unpark - handle 0 back as it was before the question, and the copy
;             parked in ce_in0 closed.  Every register kept.
;---------------------------------------------------------------------
ce_unpark:
        pushad
        mov     ebx,[ce_in0]
        cmp     ebx,-1
        je      ceu_out
        xor     ecx,ecx
        mov     ah,46h
        int     21h
        mov     ebx,[ce_in0]
        mov     ah,3Eh
        int     21h
        mov     dword ptr [ce_in0],-1
ceu_out:
        popad
        ret

;---------------------------------------------------------------------
; ce_puts - the ASCIIZ string at ESI to STDERR, which redirection
;           never touches.  Preserves everything.
;---------------------------------------------------------------------
ce_puts:
        pushad
        mov     edi,esi
        xor     ecx,ecx
cep_len:
        cmp     byte ptr [edi],0
        je      cep_go
        inc     edi
        inc     ecx
        jmp     short cep_len
cep_go:
        jecxz   cep_out
        mov     edx,esi
        mov     ebx,2
        mov     ah,40h
        int     21h
cep_out:
        popad
        ret

ce_msgtbl:
        dd      OFFSET ce_m00, OFFSET ce_m01, OFFSET ce_m02, OFFSET ce_m03
        dd      OFFSET ce_m04, OFFSET ce_m05, OFFSET ce_m06, OFFSET ce_m07
        dd      OFFSET ce_m08, OFFSET ce_m09, OFFSET ce_m0A, OFFSET ce_m0B
        dd      OFFSET ce_m0C, OFFSET ce_m0D, OFFSET ce_m0E

ce_m00      db  'Write protect error',0
ce_m01      db  'Invalid unit',0
ce_m02      db  'Not ready',0
ce_m03      db  'Unknown command',0
ce_m04      db  'Data error',0
ce_m05      db  'Bad request structure length',0
ce_m06      db  'Seek error',0
ce_m07      db  'Invalid media type',0
ce_m08      db  'Sector not found',0
ce_m09      db  'Printer out of paper error',0      ; (with "error", as
ce_m0A      db  'Write fault error',0               ; COMMAND.COM's and
ce_m0B      db  'Read fault error',0                ; MS-DOS 6.22's say them)
ce_m0C      db  'General failure',0
ce_m0D      db  'Sharing violation',0
ce_m0E      db  'Lock violation',0

ce_reading  db  ' reading',0
ce_writing  db  ' writing',0
ce_drvword  db  ' drive ',0
ce_devword  db  ' device ',0
ce_dname    db  9 dup(0)                ; the device's name (int24_hand)
ce_abort    db  'Abort',0
ce_retry    db  ', Retry',0
ce_ignore   db  ', Ignore',0
ce_fail     db  ', Fail',0
ce_query    db  '?',0                   ; the key's echo right after, as 6.22
ce_crlf     db  13,10,0
ce_letter   db  0,0
ce_key      db  0,0

ce_flags    db  0
ce_drive    db  0
ce_resp     db  0
            db  0
ce_code     dw  0
            dw  0
ce_hdl      dd  0
ce_in0      dd  -1                      ; handle 0 parked while the question
                                        ; is up, or -1 (int24_hand)

;=====================================================================
; exec_core - run the single command at ESI.  Callers go through
; exec_line (REDIR.INC), which peels < > >> and | off the line first;
; by the time control gets here the line is plain.
;
; Re-entrant as far as IF, FOR and CALL need: the parse buffers are
; only live between here and the handler's first instruction, and
; anything a handler wants to survive a nested command it keeps on
; its own stack.
;
; THE LINE'S REDIRECTIONS ARE OPENED ONCE ITS COMMAND IS FOUND (rd_open,
; REDIR.INC): here for ECHO. and our own commands; in try_exts (tx_found)
; for a program or a batch file.  A LINE WITH NO COMMAND AND A DRIVE
; CHANGE OPEN NOTHING: "> N6" makes no N6 and "C: > N7" leaves N7 as it
; was, as on 6.22 (measured 2026-12-23, SH61 m622RD1; AFTER-REVIEW item
; 61 SD24).  Both were opened until 2026-12-24.
;=====================================================================
exec_core:
        call    skip_blanks
        cmp     byte ptr [esi],0
        je      el_empty
        cmp     byte ptr [esi],'@'      ; echo suppression, already
        jne     el_go                   ; acted on by bat_getline
        inc     esi
        call    skip_blanks
        cmp     byte ptr [esi],0
        jne     el_go
el_empty:
        ret                             ; no command: nothing opened
el_go:

;--- "ECHO." and "ECHO.text" -----------------------------------------
; Caught here, before the verb is uppercased, because the whole point
; of the form is to echo text that has no space to separate it - and
; uppercasing it on the way past would be no kindness.
        push    esi
        mov     edi,OFFSET lit_echodot
        mov     ecx,5
el_ed:
        mov     al,[esi]
        call    upcase
        cmp     al,[edi]
        jne     el_ed_no
        inc     esi
        inc     edi
        loop    el_ed
        pop     eax                     ; drop the saved start
        mov     [arg_ptr],esi
        call    rd_open
        jc      el_done
        call    cmd_echodot
        ret
el_ed_no:
        pop     esi

;--- a quoted verb: "C:\Some Dir\prog" args --------------------------
; The quoted span is a program path, taken as typed - long names keep
; their case, and the kernel matches case-insensitively anyway.  An
; internal command is never quoted (quotes make it a FILE, as NT's
; shell had it), so the table and the drive-change forms are skipped.
; Advanced parsing only: to a .BAT file a quote is just a character.
        mov     byte ptr [verb_quoted],0
        mov     dword ptr [verb_slash],0
        mov     byte ptr [tail_glued],0
        mov     [verb_start],esi
        cmp     byte ptr [adv_parse],0
        je      vb_plain
        cmp     byte ptr [esi],'"'
        jne     vb_plain
        inc     esi
        mov     edi,OFFSET qverb_buf
        xor     ecx,ecx
qvb_lp:
        mov     al,[esi]
        or      al,al
        jz      qvb_end
        cmp     al,'"'
        je      qvb_close
        cmp     ecx,QVERB_MAX - 1
        jae     qvb_skip
        mov     [edi],al
        inc     edi
        inc     ecx
qvb_skip:
        inc     esi
        jmp     short qvb_lp
qvb_close:
        inc     esi                     ; past the closing quote
qvb_end:
        mov     byte ptr [edi],0
        or      ecx,ecx
        jz      bad_command             ; a bare "" runs nothing
        mov     byte ptr [verb_quoted],1
        mov     [arg_raw],esi
        call    skip_blanks
        mov     [arg_ptr],esi
        jmp     external

vb_plain:
;--- verb -> verb_buf, uppercased ------------------------------------
        mov     edi,OFFSET verb_buf
        xor     ecx,ecx
vb_lp:
        mov     al,[esi]
        or      al,al
        jz      vb_end
        cmp     al,' '
        je      vb_end
        cmp     al,9
        je      vb_end
        cmp     al,'='                  ; separators, not name
        je      vb_end                  ; characters: PATH=C:\DOS is
        cmp     al,';'                  ; the form every AUTOEXEC
        je      vb_end                  ; uses, and PATH; clears it
        cmp     al,','                  ; a comma is a DOS delimiter like
        je      vb_end                  ; any other - which is the whole
                                        ; mechanism behind "DIR," (see
                                        ; cmd_dir), and costs nothing
                                        ; anywhere else: no verb anybody
                                        ; types has a comma in it

        ; "DIR/?" - the glued form, which DOS has always taken and
        ; which this scanner otherwise reads as a command named
        ; "DIR/?".  ONLY WHEN A '?' FOLLOWS.  Making '/' a delimiter
        ; in general is the obvious change and it is the wrong one: a
        ; verb is a path as often as it is a name, and a shell that
        ; splits "C:/TESTS/APITEST.COM" has broken something nobody
        ; asked it to look at in order to fix a help switch.
        ;
        ; "DIR/W" IS THE SAME FORM AND WAS A BAD COMMAND, which a real
        ; machine said the first time somebody typed it.  The scan
        ; still goes on past a '/', for the path's sake, but where the
        ; FIRST one stood is kept: that is where DOS ends the verb, and
        ; tbl_prefix and ext_fail go back to it when the whole word
        ; turns out to be nothing.
        cmp     al,'/'
        jne     vb_noqm
        cmp     byte ptr [esi+1],'?'
        je      vb_end
        cmp     dword ptr [verb_slash],0
        jne     vb_noqm
        jecxz   vb_noqm                 ; a verb has to have a name
        mov     [verb_slash],esi
vb_noqm:
        call    upcase

        ; TWELVE IS THE LENGTH OF A NAME AND THIS IS A PATH.  The cap
        ; used to be 12 - "FILENAME.EXT" - and verb_buf was sixteen
        ; bytes, which is right for an internal command and wrong for
        ; every other thing a verb can be:
        ;
        ;     C:\TESTS\APITEST.COM
        ;
        ; is twenty characters, arrived as "C:\TESTS\API", and came
        ; back "Bad command or file name" about a program that runs
        ; perfectly well when PATH finds it - because PATH builds the
        ; SAME string in path_buf and never goes through here.  A
        ; quoted verb already had the room (qverb_buf, QVERB_MAX),
        ; so the shell could run what it could not be told plainly.
        ;
        ; The table match below is unaffected: no internal command is
        ; twelve characters long, so a longer verb simply misses every
        ; row as it always did.
        cmp     ecx,QVERB_MAX - 1
        jae     vb_skip
        mov     [edi],al
        inc     edi
        inc     ecx
vb_skip:
        inc     esi
        jmp     short vb_lp
vb_end:
        mov     byte ptr [edi],0
        cmp     byte ptr [esi],'='      ; the separator itself is not
        jne     vb_noeq                 ; part of the argument
        inc     esi
vb_noeq:
        mov     [arg_raw],esi           ; before the blanks are eaten -
        call    skip_blanks             ; ECHO has to keep its indentation
        mov     [arg_ptr],esi           ; the rest of the line

;--- drive change: "A:" or "B:" --------------------------------------
        mov     esi,OFFSET verb_buf
        cmp     byte ptr [esi+1],':'
        jne     not_drive
        cmp     byte ptr [esi+2],0
        jne     not_drive
        mov     dl,[esi]
        sub     dl,'A'
        ; A: TO Z:, AND 21h/0Eh DECIDES WHICH OF THEM THIS MACHINE HAS.
        ; This used to stop at four, from when four letters was all
        ; there were - so on a machine with two disks and a CD-ROM,
        ; typing H: to get to the CD answered "Bad command or file
        ; name" while DIR H: worked perfectly.  The letter was never
        ; the thing to check: the two calls below are, and always were.
        ; 0Eh mounts the volume or leaves the current drive alone, and
        ; 19h says which of those happened.
        cmp     dl,26
        jae     bad_command
        mov     bl,dl                   ; remember what we asked for
        mov     ah,0Eh
        int     21h
        mov     ah,19h                  ; did the volume mount?
        int     21h
        cmp     al,bl
        je      drv_ok
        mov     edx,OFFSET msg_baddrv
        call    eprint
drv_ok:
        ret
not_drive:

;--- internal command table ------------------------------------------
        mov     ebx,OFFSET cmd_table
tbl_lp:
        mov     esi,[ebx]
        or      esi,esi
        jz      tbl_prefix             ; table exhausted
        mov     edi,OFFSET verb_buf
tbl_cmp:
        mov     al,[esi]
        cmp     al,[edi]
        jne     tbl_miss
        or      al,al
        jz      tbl_hit
        inc     esi
        inc     edi
        jmp     short tbl_cmp
tbl_miss:
        add     ebx,CMDE_SIZE
        jmp     short tbl_lp
tbl_hit:
        ; /? IS THE SHELL'S BUSINESS AND NOT THE COMMAND'S.  The check
        ; sits here, once, in front of every handler, rather than at
        ; the top of twenty-nine of them - so a verb cannot be added
        ; without help and cannot be written in a way that forgets to
        ; look for it.  The two rules below are MS-DOS 6.22's, as its
        ; COMMAND.COM answered them (measured, 2026-12-04).
        call    tail_trim               ; (REDIR.INC; a program's tail
        call    help_wanted             ; keeps its blanks)
        jnc     tbl_run
        call    rd_open                 ; the help goes where the line says
        jc      el_done
        ; NUL-TERMINATED AND NOT '$'-TERMINATED, and it is PROMPT that
        ; says why: its help has to print $P, $N, $G and $_ to be of
        ; any use, and 21h/09h stops at the first '$' it meets.  The
        ; screen ended after "PROMPT [text]" and the list of codes -
        ; the entire content of that help - was never printed.  A
        ; terminator that can appear in the text is not a terminator.
        mov     esi,[ebx+CMDE_HELP]
        call    print_asciiz
        ret
tbl_run:
        ; OUR OWN COMMANDS HAVE THE LINE'S REDIRECTIONS IN FORCE BEFORE THEY
        ; START, IF and FOR among them: IF 1==2 ECHO X > F empties F, and
        ; FOR ... DO NOSUCH > F makes F, as on 6.22 (measured 2026-12-23,
        ; SH61 m622RD1, m622SR).  BUT IN A FOR'S ITEM, IF LEAVES THE FOR'S
        ; REDIRECTION TO THE COMMAND AFTER IT: FOR %%A IN (a b) DO IF
        ; %%A==a ECHO %%A > F leaves "a" in F there (m622RD2).
        cmp     dword ptr [ebx+CMDE_FUNC],OFFSET cmd_if
        jne     tbl_open
        mov     eax,[rd_slot]
        or      eax,eax
        jz      tbl_go                  ; nothing waits
        cmp     byte ptr [eax+RR_ITEM],0
        jne     tbl_go
tbl_open:
        call    rd_open                 ; (FOR takes [rd_last] from it)
        jc      el_done
tbl_go:
        call    dword ptr [ebx+CMDE_FUNC]
el_done:
        ret

;--- no row IS the verb.  Is one the front of it? --------------------
; "DIR/W", "CD..", "CD\DOS" and "DIR\TESTS" are one word to the scanner
; above and a command with its argument to DOS.  A '/' ends any
; command's name.  A '.' or a '\' ends only the ones flagged CF_PREFIX,
; which are the ones COMMAND.COM allows it to: "CLS.BAT" is a batch
; file and not CLS.  The arguments then start AT that character, in
; the line as it was typed - the verb was copied one for one, so the
; same offset is the same place.
tbl_prefix:
        mov     ebx,OFFSET cmd_table
tpx_lp:
        mov     esi,[ebx]
        or      esi,esi
        jz      external               ; nor that: a program, then
        mov     edi,OFFSET verb_buf
tpx_cmp:
        mov     al,[esi]
        or      al,al
        jz      tpx_nameend
        cmp     al,[edi]
        jne     tpx_miss
        inc     esi
        inc     edi
        jmp     short tpx_cmp
tpx_nameend:
        mov     al,[edi]
        cmp     al,'/'
        je      tpx_hit
        test    dword ptr [ebx+CMDE_FLAGS],CF_PREFIX
        jz      tpx_miss
        cmp     al,'.'
        je      tpx_hit
        cmp     al,'\'
        je      tpx_hit
tpx_miss:
        add     ebx,CMDE_SIZE
        jmp     short tpx_lp
tpx_hit:
        sub     edi,OFFSET verb_buf
        add     edi,[verb_start]
        mov     [arg_raw],edi
        mov     [arg_ptr],edi
        jmp     tbl_hit

;---------------------------------------------------------------------
; help_wanted - EBX -> the matched command table row.  CF set if this
;               invocation is a request for the command's help.
;
; TWO RULES, BECAUSE THE COMMANDS ARE TWO KINDS.  Most of them answer
; /? wherever it turns up among their arguments: "DIR *.SYS /?" is a
; question about DIR and there is nothing else it could be.  But the
; ones whose argument IS text - ECHO, REM, PROMPT, SET - and the ones
; whose argument is ANOTHER COMMAND - IF, FOR, GOTO, CALL, LOADHIGH -
; must see it standing alone or not at all, or
;
;       ECHO Run SETUP /? for help
;
; prints a help screen about ECHO.  MS-DOS 6.22 keeps exactly REM,
; PAUSE, SET, PROMPT, ECHO, GOTO, IF and FOR to that rule (measured,
; 2026-12-04); CALL, LH and LOADHIGH are kept to it here as well, which
; DOS does not do - 6.22 shows CALL's help for "CALL X.BAT /?" - because
; the argument they are handed is a whole command line and the /? in
; it belongs to the command at the front of it, not to the verb that
; ran it.
;---------------------------------------------------------------------
help_wanted:
        push    esi
        push    eax
        mov     esi,[arg_ptr]
        call    skip_blanks
        test    dword ptr [ebx+CMDE_FLAGS],CF_HELPALONE
        jnz     hlpw_alone

hlpw_tok:                                 ; anywhere, as its own word
        mov     al,[esi]
        or      al,al
        jz      hlpw_no
        cmp     al,'/'
        jne     hlpw_next
        cmp     byte ptr [esi+1],'?'
        jne     hlpw_next
        mov     al,[esi+2]              ; and ending there: "/?" is the
        or      al,al                   ; switch, "/??" is a pattern
        jz      hlpw_yes
        cmp     al,' '
        je      hlpw_yes
        cmp     al,9
        je      hlpw_yes
hlpw_next:
        inc     esi
        jmp     short hlpw_tok

hlpw_alone:                               ; the whole argument or nothing
        cmp     byte ptr [esi],'/'
        jne     hlpw_no
        cmp     byte ptr [esi+1],'?'
        jne     hlpw_no
        add     esi,2
        call    skip_blanks
        cmp     byte ptr [esi],0
        jne     hlpw_no
hlpw_yes:
        pop     eax
        pop     esi
        stc
        ret
hlpw_no:
        pop     eax
        pop     esi
        clc
        ret

bad_command:
        mov     edx,OFFSET msg_bad
        call    eprint
        ret

;=====================================================================
; External command: try VERB.COM then VERB.EXE via EXEC, with the rest
; of the line as the tail.  A verb with a dot is tried literally, in the
; same places, when the dot is one of ext_tbl's (try_exts).
;=====================================================================
external:
        ; build the DOS-style tail once: len, ' ' + args, 0Dh
        ;
        ; THE BLANKS IN FRONT OF THE ARGUMENTS GO AS THEY WERE TYPED:
        ; "PROG    FOO" hands PROG "    FOO", tabs and all, as MS-DOS
        ; 6.22's COMMAND.COM does (measured, K61.TXT; AFTER-REVIEW item
        ; 61 K2).  They are the ones between [arg_raw] and [arg_ptr];
        ; anything else there (a ',' after the verb) gets the one blank.
        ; One blank went, whatever was typed, until 2026-12-23.
        ;
        ; SO DO THE BLANKS AFTER THEM, and blanks with nothing after
        ; them: "PROG FOO  > F" hands PROG " FOO  " and "PROG   > F"
        ; "   ", as 6.22's COMMAND.COM does (measured 2026-12-23, SH61
        ; m622TL, m622TL2; AFTER-REVIEW item 61 SQ7).  redir_parse cut
        ; them off every line until then; tail_trim (REDIR.INC) cuts
        ; them off for our own commands alone.
        mov     edi,OFFSET tail_buf
        mov     esi,[arg_ptr]
        xor     ecx,ecx
        cmp     byte ptr [tail_glued],0 ; "MEM/C": the tail is "/C", as
        jne     ext_tail_cp             ; DOS hands it over
        mov     eax,[arg_raw]
        cmp     eax,esi
        je      ext_tail_one            ; none typed: the one blank
ext_tail_bl:
        cmp     eax,esi
        je      ext_tail_raw
        cmp     byte ptr [eax],' '
        je      ext_tail_bstep
        cmp     byte ptr [eax],9
        jne     ext_tail_one
ext_tail_bstep:
        inc     eax
        jmp     short ext_tail_bl
ext_tail_raw:
        mov     esi,[arg_raw]           ; blanks and tabs only: from there
        jmp     short ext_tail_cp
ext_tail_one:
        cmp     byte ptr [esi],0        ; no arguments: no blank either
        je      ext_tail_done
        mov     byte ptr [edi+1],' '
        inc     ecx
ext_tail_cp:
        mov     al,[esi]
        or      al,al
        jz      ext_tail_done
        cmp     ecx,7Eh
        jae     ext_tail_done
        mov     [edi+ecx+1],al
        inc     ecx
        inc     esi
        jmp     short ext_tail_cp
ext_tail_done:
        mov     [edi],cl
        mov     byte ptr [edi+ecx+1],0Dh

        ; which buffer holds the verb?
        mov     esi,OFFSET verb_buf
        cmp     byte ptr [verb_quoted],0
        je      ext_haveverb
        mov     esi,OFFSET qverb_buf
ext_haveverb:
        mov     [verb_src],esi

        ; does the verb already have an extension?  A dot only counts
        ; after the LAST path separator - a dot in a directory name
        ; ("C:\V1.2\TOOL") is not one.
        xor     ebx,ebx
ext_dot:
        mov     al,[esi]
        or      al,al
        jz      ext_dotdone
        cmp     al,'.'
        jne     ext_dsep
        mov     ebx,1
        jmp     short ext_dstep
ext_dsep:
        cmp     al,'\'
        je      ext_dclr
        cmp     al,':'
        jne     ext_dstep
ext_dclr:
        xor     ebx,ebx
ext_dstep:
        inc     esi
        jmp     short ext_dot
ext_dotdone:
        ; A NAME THAT ALREADY HAS ITS EXTENSION is that name and no
        ; other - but it is looked for where one without would be: the
        ; current directory, and then along PATH.  DOS and NT both do;
        ; this tried it in the current directory only, so "ARGS.COM"
        ; was a bad command wherever ARGS was a good one.  try_exts
        ; knows, from ext_lit, not to put extensions on it.
        mov     [ext_lit],bl

;--- the current directory first, then every PATH= directory, trying
;--- VERB.COM/.EXE/.BAT/.CMD in each (NT's order) - or the name itself
;--- in each, when it came with an extension
ext_search:
        mov     edi,OFFSET path_buf     ; empty prefix = current dir
        call    try_exts
        jnc     ext_ran

        ; a verb that carries its own directory is not PATH's business
        mov     esi,[verb_src]
ext_sep:
        mov     al,[esi]
        or      al,al
        jz      ext_path
        cmp     al,'\'
        je      ext_fail
        cmp     al,':'
        je      ext_drive
        inc     esi
        jmp     short ext_sep

        ; A DRIVE THAT IS NOT THERE is said as that: "Q:NOSUCH" with no
        ; Q: is "Invalid drive specification" on standard error, a path
        ; or an extension after it or not, as MS-DOS 6.22 says it
        ; (measured 2026-12-24, SH61 m622Q5 Q1-Q8; AFTER-REVIEW item 61
        ; SD17).  It was "Bad command or file name".
ext_drive:
        mov     esi,[verb_src]
        call    drv_bad
        jnc     ext_fail
        mov     edx,OFFSET msg_baddrv
        call    eprint
        ret

ext_path:
        mov     esi,OFFSET name_path
        call    env_find
        jc      ext_fail
ext_pdir:
        cmp     byte ptr [esi],0
        je      ext_fail
        cmp     byte ptr [esi],';'      ; empty elements step over
        jne     ext_pcopy
        inc     esi
        jmp     short ext_pdir
ext_pcopy:
        mov     edi,OFFSET path_buf     ; the directory...
        xor     ecx,ecx
ext_pcp:
        mov     al,[esi]
        or      al,al
        jz      ext_pcend
        cmp     al,';'
        je      ext_pcend
        cmp     ecx,PATHDIR_MAX
        jae     ext_pskip
        mov     [edi],al
        inc     edi
        inc     ecx
ext_pskip:
        inc     esi
        jmp     short ext_pcp
ext_pcend:
        cmp     byte ptr [edi-1],'\'    ; ...with one trailing slash
        je      ext_pnosl
        cmp     byte ptr [edi-1],':'    ; "C:" stays drive-relative
        je      ext_pnosl
        mov     byte ptr [edi],'\'
        inc     edi
ext_pnosl:
        ; AN ENTRY ON A DRIVE THAT IS NOT THERE is said on standard output
        ; each time a search comes to it, and the search goes on, as
        ; MS-DOS 6.22 and COMMAND.COM say it (measured 2026-12-24, SH61
        ; m622Q5 QB; AFTER-REVIEW item 61 SD34).  It was passed over in
        ; silence.  drv_bad asks the drive table, not a disk.
        push    esi
        mov     esi,OFFSET path_buf
        call    drv_bad
        pop     esi
        jnc     ext_ptry
        mov     edx,OFFSET msg_pathdrv
        call    print
        jmp     short ext_pdir
ext_ptry:
        push    esi
        call    try_exts
        pop     esi
        jnc     ext_ran
        jmp     short ext_pdir

ext_fail:
        ; "MEM/C" - AND NOTHING IS CALLED THAT, as a path or as a name.
        ; DOS ends a verb at its first '/', so what DOS would have run
        ; is tried before giving up: the name in front of the slash,
        ; and the rest as its arguments.  Once - verb_slash is spent
        ; here - and only for a verb short enough to be in verb_buf
        ; whole.
        mov     esi,[verb_slash]
        or      esi,esi
        jz      bad_command
        mov     dword ptr [verb_slash],0
        mov     edi,esi
        sub     edi,[verb_start]
        cmp     edi,QVERB_MAX - 1
        jae     bad_command
        mov     byte ptr [verb_buf+edi],0
        mov     [arg_raw],esi
        mov     [arg_ptr],esi
        mov     byte ptr [tail_glued],1
        jmp     external
ext_ran:
        ret

;---------------------------------------------------------------------
; try_exts - path_buf holds a directory prefix ending at EDI (empty
;            for the current directory).  Glue the verb on and try
;            .COM, .EXE, .BAT, .CMD.  CF set if none of them ran.
;---------------------------------------------------------------------
try_exts:
        mov     esi,[verb_src]
tx_vcp:
        mov     al,[esi]
        or      al,al
        jz      tx_vend
        mov     [edi],al
        inc     edi
        inc     esi
        jmp     short tx_vcp
tx_vend:
        cmp     byte ptr [ext_lit],0
        jne     tx_literal
        mov     [ext_at],edi            ; the dot goes here, four times
        mov     ebx,OFFSET ext_tbl
tx_next:
        mov     esi,[ebx]
        or      esi,esi
        jz      tx_none
        mov     edi,[ext_at]
        mov     ecx,5                   ; ".XXX",0
tx_ecp:
        lodsb
        mov     [edi],al
        inc     edi
        loop    tx_ecp
        mov     edx,OFFSET path_buf
        call    tx_found                ; CF: not there
        jc      tx_step
        jnz     tx_ran                  ; there, and a redirection failed
        cmp     dword ptr [ebx+4],0     ; 0 = EXEC it, 1 = interpret it
        jne     tx_bat
        mov     edx,OFFSET path_buf
        push    ebx                     ; try_exec loads EBX with the
        call    try_exec                ; parameter block - the table
        pop     ebx                     ; cursor does not survive it
        jnc     tx_ran
        jmp     short tx_step
tx_bat:
        mov     edx,OFFSET path_buf
        mov     eax,[verb_src]          ; %0 as typed
        mov     [bl_name0],eax
        push    ebx
        call    bat_launch
        pop     ebx
        jnc     tx_ran
tx_step:
        add     ebx,8
        jmp     short tx_next
;--- the name as it stands, with its own extension: .COM or .EXE is an
;--- image to load, .BAT or .CMD a batch file to interpret, and any
;--- other is no program.  "A.TXT" WAS LOADED AS AN IMAGE: 4Bh takes a
;--- file with no "MZ" for a .COM, as MS-DOS's does, so the text ran as
;--- code and the box faulted at its second byte (measured 2026-12-13,
;--- 0BE0:0101, "lpha").  MS-DOS 6.22's COMMAND.COM says "Bad command
;--- or file name" to "A.TXT" (measured, SHW case 004); so does this.
tx_literal:
        mov     byte ptr [edi],0
        mov     esi,OFFSET path_buf
        call    ext_kind
        jc      tx_none
        mov     edx,esi
        call    tx_found
        jc      tx_none
        jnz     tx_ran
        or      eax,eax
        jnz     tx_litbat
        mov     edx,OFFSET path_buf
        call    try_exec
        jnc     tx_ran
        jmp     short tx_none
tx_litbat:
        mov     edx,OFFSET path_buf
        mov     eax,[verb_src]          ; %0 as typed
        mov     [bl_name0],eax
        call    bat_launch
        jnc     tx_ran
tx_none:
        stc
        ret
tx_ran:
        clc
        ret

;---------------------------------------------------------------------
; tx_found - EDX -> a name the search came to.  CF set when there is no
;            such file (4300h; a directory is none).  CF clear when there
;            is: the line's redirections are put in force (rd_open), and
;            ZF is clear when one of them could not be - the message has
;            been said, and nothing runs.  Every register kept.
;
; 4Bh WAS THE SEARCH: each name was handed to it until one ran, so a
; redirection had to be in force before the first try - and "NOSUCH >
; OLD.TXT" emptied OLD.TXT (AFTER-REVIEW item 61 SD14).
;---------------------------------------------------------------------
tx_found:
        push    eax
        push    ecx
        mov     ax,4300h
        int     21h
        jc      txf_out                 ; not there
        test    cl,10h
        stc
        jnz     txf_out                 ; a directory
        call    rd_open
        sbb     eax,eax                 ; ZF: opened (or nothing waited)
        clc
txf_out:
        pop     ecx
        pop     eax
        ret

ext_tbl:
        dd      OFFSET lit_xcom, 0
        dd      OFFSET lit_xexe, 0
        dd      OFFSET lit_bat,  1
        dd      OFFSET lit_cmd,  1
        dd      0, 0
lit_xcom    db  '.COM',0
lit_xexe    db  '.EXE',0

;---------------------------------------------------------------------
; try_exec - EDX -> path.  CF set if it could not be run.
;
; XCOPY.EXE or MOVE.EXE started from a batch file or a /C command finds
; PMDOS_BATCH=1 in its environment, and that is how the program knows
; not to ask "Overwrite" (bm_on).
;---------------------------------------------------------------------
try_exec:
        call    bm_on
        mov     eax,OFFSET tail_buf
        mov     [parm_blk+4],eax
        mov     eax,OFFSET env_blk      ; a 16-bit child is given a copy of
        mov     [parm_blk],eax          ; this below 1MB; a D32 one ignores
        mov     ebx,OFFSET parm_blk     ; it and reads ours through 21h
        mov     byte ptr [child_brk],0
        mov     byte ptr [brk_abort],0
        mov     byte ptr [in_child],1   ; a ^C now belongs to the child
        mov     ax,4B00h
        int     21h
        mov     byte ptr [in_child],0
        call    bm_off                  ; flags and registers kept
        jc      te_out

        ; Latch the exit code.  21h/4Dh clears it as it reads, but a
        ; run of consecutive IF ERRORLEVEL lines - the whole idiom -
        ; must all see the same number, so COMMAND keeps its own copy.
        push    eax
        mov     ah,4Dh
        int     21h
        mov     [errorlevel],al
        ; ENDED BY ^C OR BY AN ABORT: what MS-DOS's ContC does for a
        ; program - the batch question, and the FOR or pipe it was part
        ; of over (cmd_gohome).  A DOS program's own ^C is the box's
        ; (4Dh's AH is 1); a 32-bit program's ^C, and an Abort at our
        ; critical-error prompt, came through our own handlers
        ; (child_brk).  AH=2 IS NOT ASKED ABOUT: the kernel says 2 too
        ; for a DOS program it ended for a fault or a HLT with
        ; interrupts off (VDX_CRITERR), which MS-DOS never had to
        ; answer, and a crash is not a question for the batch file.
        cmp     ah,1
        je      te_broken
        cmp     byte ptr [child_brk],0
        jne     te_broken
        pop     eax
        clc
te_out:
        ret
te_broken:
        jmp     cmd_gohome

;---------------------------------------------------------------------
; RUN FROM A BATCH FILE, AS MS-DOS 6.22's PROGRAMS SEE IT (measured
; 2026-12-24, SH61 m622TR1, m622TRK, m622PSK, m622OW1, m622OW2,
; m622OWKc, m622OWKE, m622BXK, m622BXB; AFTER-REVIEW item 61 SQ26).
; 6.22's XCOPY, MOVE and COPY do not ask "Overwrite" when the shell
; that ran the program is running a batch file or a /C command: typed
; at the prompt they ask, and from a batch file, from "COMMAND /C
; XCOPY" typed or in a batch file, and from "COMMAND /C X.BAT" typed,
; they do not.  Typed at the prompt of a second COMMAND.COM they ask,
; one started from a batch file too, and from a batch file run there
; they do not.  A box's shell at its prompt asks, and its batch file
; does not.  What they go by is that shell's memory - no DOS call asks
; for it: the calls they make are the same typed and in a batch file.
;
; A native program sees no memory but its own, so the shell says so in
; the environment it gives the program: PMDOS_BATCH=1, put in for the
; child and taken out again after it (bm_on, bm_off).  Only XCOPY.EXE
; and MOVE.EXE are told, as only those two read it: no other program's
; environment has the variable.
; (Told all, ARGS, EXECTST and DPMITEST of RUNTESTS listed one more
; variable and the 16-bit ones' PSPs moved up a paragraph, SH61 round 8
; sh68.)  A shell does not keep one it was given (taken out after
; inherit_env; COMMAND.COM's in_batchvar), as a new shell at its
; prompt asks.
;---------------------------------------------------------------------

;---------------------------------------------------------------------
; bat_like - CF set when this shell is running a batch file or a /C
;            command: no "Overwrite" question for COPY, nor for what it
;            runs.  Every register kept.
;---------------------------------------------------------------------
bat_like:
        cmp     dword ptr [bat_cur],0
        jne     blk_yes
        cmp     byte ptr [c_once],0
        je      blk_out                 ; (CF clear)
blk_yes:
        stc
blk_out:
        ret

;---------------------------------------------------------------------
; bm_on - EDX -> the program about to run.  PMDOS_BATCH=1 into env_blk
;         for it when bat_like says so, the program is XCOPY.EXE or
;         MOVE.EXE (bm_progs), and the name is not there already;
;         bm_set says it was put in.  Every register kept.
;
; A full environment takes it all the same: BM_ROOM bytes past
; ENV_SIZE are kept for this one entry, and bm_off takes the entry out
; before the next line runs (SH61 round 8, LIM1).
;---------------------------------------------------------------------
bm_on:
        mov     byte ptr [bm_set],0
        call    bat_like
        jnc     bmo_out
        pushad
        mov     esi,edx                 ; the name's last element
        mov     edi,edx
bmo_base:
        lodsb
        or      al,al
        jz      bmo_cmp
        cmp     al,'\'
        je      bmo_elem
        cmp     al,':'
        jne     bmo_base
bmo_elem:
        mov     edi,esi
        jmp     short bmo_base
bmo_cmp:
        mov     ebx,OFFSET bm_progs
bmo_prog:
        cmp     byte ptr [ebx],0
        je      bmo_pop                 ; not one of them: nothing said
        mov     esi,edi
bmo_wch:
        mov     al,[esi]
        call    upcase
        cmp     al,[ebx]
        jne     bmo_skip
        inc     esi
        inc     ebx
        or      al,al
        jnz     bmo_wch
        jmp     short bmo_tell
bmo_skip:
        mov     al,[ebx]                ; on past this name
        inc     ebx
        or      al,al
        jnz     bmo_skip
        jmp     short bmo_prog
bmo_tell:
        mov     esi,OFFSET bm_name
        call    env_find
        jnc     bmo_pop                 ; there already: left as it is
        mov     esi,OFFSET bm_entry
        add     dword ptr [env_lim],BM_ROOM     ; the room kept for it
        call    env_set
        pushfd
        sub     dword ptr [env_lim],BM_ROOM
        popfd
        jc      bmo_pop                 ; no room: the child will ask
        mov     byte ptr [bm_set],1
bmo_pop:
        popad
bmo_out:
        ret

;---------------------------------------------------------------------
; bm_off - PMDOS_BATCH out of env_blk again, if bm_on put it in.
;          Every register and the flags kept.
;---------------------------------------------------------------------
bm_off:
        pushfd
        cmp     byte ptr [bm_set],0
        je      bmf_out
        pushad
        mov     esi,OFFSET bm_clear
        call    env_set
        popad
        mov     byte ptr [bm_set],0
bmf_out:
        popfd
        ret

;---------------------------------------------------------------------
; ext_kind - the ASCIIZ at ESI against ext_tbl: CF clear and EAX = the
;            row's kind (0 an image to load, 1 a batch file - .BAT and
;            .CMD, which bat_launch tells apart) when the name ends in
;            one of the table's extensions; CF set when it ends in none
;            of them and is no program.  Keeps every other register.
;---------------------------------------------------------------------
ext_kind:
        push    ebx
        push    edx
        mov     ebx,OFFSET ext_tbl
ek_next:
        mov     edx,[ebx]
        or      edx,edx
        jz      ek_none
        call    ends_with
        jnc     ek_found
        add     ebx,8
        jmp     short ek_next
ek_found:
        mov     eax,[ebx+4]
        pop     edx
        pop     ebx
        clc
        ret
ek_none:
        pop     edx
        pop     ebx
        stc
        ret

;---------------------------------------------------------------------
; ends_with - CF clear if the ASCIIZ at ESI ends with the 4-character
;             uppercase suffix at EDX.  Preserves everything.
;---------------------------------------------------------------------
ends_with:
        push    eax
        push    ecx
        push    esi
        push    edi
        mov     edi,esi
ib_end:
        cmp     byte ptr [edi],0
        je      ib_back
        inc     edi
        jmp     short ib_end
ib_back:
        sub     edi,4
        cmp     edi,esi
        jb      ib_no
        mov     esi,edx
        mov     ecx,4
ib_cmp:
        mov     al,[edi]
        call    upcase
        cmp     al,[esi]
        jne     ib_no
        inc     edi
        inc     esi
        loop    ib_cmp
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        clc
        ret
ib_no:
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        stc
        ret

;=====================================================================
; The find family, LFN first with a classic fallback.  When the
; kernel answers 714Eh with AX=7100h (LFN=OFF in CONFIG.SYS), the
; walk drops to the classic 4Eh/4Fh pair and the result is recast
; into the same find_data record - the long-name field then carries
; the 8.3 text, so DIR's long column simply disappears.  Adaptive
; per call: no startup probe, no flag to go stale.
;
; xfind_first: EDX -> pattern, CL = allowable attributes.
;              Fills find_data.  CF set: nothing found.
;              AX = handle for xfind_next / xfind_close.
; xfind_next:  BX = the handle.  CF set: no more.
; xfind_close: BX = the handle.
;=====================================================================
XFIND_CLASSIC   EQU     0FFFFh

xfind_first:
        mov     edi,OFFSET find_data
        mov     ax,714Eh
        int     21h
        jc      xf_nolfn
        push    eax                     ; a search a ^C would leave open
        push    ecx
        movzx   eax,ax
        mov     cl,OWN_FIND
        call    own_add
        pop     ecx
        pop     eax
        call    xf_alias
        jmp     short xf_out
xf_nolfn:
        cmp     ax,7100h                ; unsupported - not "no files"
        jne     xf_none
        push    edx
        push    ecx
        mov     edx,OFFSET dta          ; our own DTA - a child may
        mov     ah,1Ah                  ; have moved the kernel's
        int     21h
        pop     ecx
        pop     edx
        movzx   ecx,cl
        mov     ah,4Eh
        int     21h
        jc      xf_none
        call    xf_recast
        mov     ax,XFIND_CLASSIC
xf_out:
        clc
        ret
xf_none:
        stc
        ret

xfind_next:
        cmp     bx,XFIND_CLASSIC
        je      xn_classic
        movzx   ebx,bx
        mov     edi,OFFSET find_data
        mov     ax,714Fh
        int     21h
        jc      xf_none
        call    xf_alias
        clc
        ret
xn_classic:
        push    edx
        mov     edx,OFFSET dta          ; 4Fh resumes from the DTA -
        mov     ah,1Ah                  ; make sure it is still ours
        int     21h
        pop     edx
        mov     ah,4Fh
        int     21h
        jc      xf_none
        call    xf_recast
        clc
        ret

xfind_close:
        cmp     bx,XFIND_CLASSIC
        je      xc_out                  ; nothing to give back
        movzx   ebx,bx
        push    ecx
        mov     eax,ebx
        mov     cl,OWN_FIND
        call    own_del
        pop     ecx
        mov     ax,71A1h
        int     21h
xc_out:
        ret

; xf_alias - a long-name result whose 8.3 field is empty gets the long
;            name there.  Windows 98 leaves the field empty for a device
;            ("DIR NUL"), and so does the PM-DOS kernel; DIR, DEL and COPY
;            read the 8.3 field.  A long name too long for the field leaves
;            the field empty.  Registers kept; flags not.
xf_alias:
        cmp     byte ptr [find_data+130h],0
        jne     xa_out
        push    eax
        push    ecx
        push    esi
        push    edi
        mov     esi,OFFSET find_data + 2Ch
        mov     edi,OFFSET find_data + 130h
        mov     ecx,13                  ; an 8.3 name and its NUL
xa_cp:
        mov     al,[esi]
        mov     [edi],al
        or      al,al
        jz      xa_done
        inc     esi
        inc     edi
        loop    xa_cp
        mov     byte ptr [find_data+130h],0     ; did not fit
xa_done:
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
xa_out:
        ret

; xf_recast - the classic DTA result into the find_data record
xf_recast:
        push    eax
        push    esi
        push    edi
        movzx   eax,byte ptr [dta+15h]  ; attributes
        mov     dword ptr [find_data],eax
        mov     ax,word ptr [dta+16h]   ; time
        mov     word ptr [find_data+14h],ax
        mov     ax,word ptr [dta+18h]   ; date
        mov     word ptr [find_data+16h],ax
        mov     eax,dword ptr [dta+1Ah] ; size
        mov     dword ptr [find_data+20h],eax
        mov     esi,OFFSET dta + 1Eh    ; the 8.3, into BOTH name
        mov     edi,OFFSET find_data + 2Ch      ; fields
xr_cp:
        lodsb
        mov     [edi],al
        mov     [edi+104h],al           ; +130h = +2Ch + 104h
        inc     edi
        or      al,al
        jnz     xr_cp
        pop     edi
        pop     esi
        pop     eax
        ret

;=====================================================================
; DIR [pattern]
;=====================================================================
cmd_dir:
        call    ob_begin                ; to a file or a pipe: a buffer at a
        call    cmd_dir0                ; time (out_dl)
        jmp     ob_end
cmd_dir0:
        mov     edx,OFFSET dta     ; a child may have moved it
        mov     ah,1Ah
        int     21h

        ; "DIR," - MS-DOS's undocumented "show me everything".  A comma
        ; where the argument should be means hidden and system files are
        ; listed too, and it survives because it is quicker to type than
        ; /A:HS and because a comma is a delimiter, so the shell hands it
        ; over as an argument in the first place rather than looking for
        ; a command called "DIR,".
        ;
        ; THE COMMA IS THE WHOLE ARGUMENT OR IT IS NOTHING.  It is not a
        ; prefix and it does not combine: "DIR, /P", "DIR, /W" and
        ; "DIR,*.SYS" are all invalid under 6.x, and treating the comma
        ; as a switch that happens to be spelled oddly - which is what a
        ; first version here did - invents a form of the command that no
        ; DOS ever had.  So anything at all after it, bar the trailing
        ; blanks nobody can see, and this is not the form: the comma is
        ; left where it is and goes on to be a pattern that matches
        ; nothing, which is the failure it deserves.
        mov     dword ptr [dir_all],0
        mov     esi,[arg_ptr]
        cmp     byte ptr [esi],','
        jne     dir_notall
        inc     esi
        call    skip_blanks             ; a space at the end is not a parameter
        cmp     byte ptr [esi],0
        jne     dir_notall
        mov     [arg_ptr],esi           ; nothing left: list the cwd
        mov     dword ptr [dir_all],ATTR_HIDDEN OR ATTR_SYSTEM
dir_notall:

        mov     esi,[arg_ptr]           ; /4 is not a letter, so sw_scan
        call    dir_strip4              ; would leave it as the pattern
        mov     esi,[arg_ptr]           ; the switches come out of the
        call    sw_scan                 ; argument before anything reads
        mov     [dir_sw],eax            ; it as a pattern
        mov     eax,[sw_negm]
        mov     [dir_neg],eax
        call    dir_dircmd              ; ...and DIRCMD underneath them
        ; ONE LINE ON THE PAGE ALREADY, the one the command was typed
        ; on: the first stop's line end scrolls that line away, as it
        ; scrolls away MS-DOS 6.22's blank line before its heading, and
        ; the listing's first line stays on the screen.
        mov     dword ptr [dir_lines],1
        mov     dword ptr [dir_where],0
        mov     dword ptr [dir_col],0
        mov     dword ptr [dir_total],0
        mov     dword ptr [dir_tbytes],0
        mov     dword ptr [dir_tbyteshi],0
        mov     dword ptr [dir_depth],0
        mov     dword ptr [dir_errs],0
        mov     dword ptr [dir_hdrdone],0
        call    dir_order               ; /O, into a list of sort keys
        call    dir_attrs               ; /A, into what the find allows
                                        ; and what the listing keeps
        cmp     byte ptr [dir_abad],0
        je      dir_attrok
        mov     edx,OFFSET msg_badattr
        call    eprint
        ret
dir_attrok:

;--- header: volume label + directory line ---------------------------
; The label is looked for BEFORE a word of the header is printed.  It
; is the first thing DIR touches on the disk, so it is where a dead
; drive announces itself - and half a header followed by "Not ready
; reading drive B" is not a line anybody wants to read.  Only the blank
; line comes first (drv_blank), as in MS-DOS 6.22's DIR.
;
; /B asks for the same find and prints none of it: a bare listing is
; names and nothing else, and it is still the question that tells a
; dead drive from an empty one.
;
; arg_drive takes the quotes off first, and [arg_ptr] keeps the bare
; text for everything below.
        call    arg_drive               ; EDX -> "\*.*" on the listed drive
        test    dword ptr [dir_sw],SW_B
        jnz     dir_lblfind
        call    drv_blank               ; first, as 6.22's DIR has it
dir_lblfind:
        mov     [dir_lblpat],edx        ; (dir_hdrfail looks again)
        mov     ecx,ATTR_VOLUME
        mov     ah,4Eh
        int     21h
        jnc     dir_lblfound
        call    lbl_gone                ; no such drive: there is nothing
        jc      dir_baddrv              ; to list.  AX = 59h's answer
        mov     byte ptr [dir_netgone],1        ; a network drive whose
        cmp     ax,ERR_NETBUSY                  ; server is gone: the
        je      dir_nolabel                     ; label's find answers 18
        mov     byte ptr [dir_netgone],2        ; with 59h 54.  Or its read
        cmp     ax,ERR_FAIL24                   ; was answered Fail (59h
        je      dir_nolabel                     ; 83): dir_hdrfail
        mov     byte ptr [dir_netgone],0
dir_nolabel:
        mov     al,0                    ; AL = whether a label is in the DTA
        jmp     short dir_haslabel
dir_lblfound:
        mov     byte ptr [dir_netgone],0
        mov     al,1
dir_haslabel:
        test    dword ptr [dir_sw],SW_B
        jnz     dir_hdrnet
        call    vol_line
        cmp     byte ptr [dir_netgone],0        ; the volume line waits for
        jne     dir_volend                      ; the heading to end it -
        call    dir_serial                      ; or the serial number's,
        test    dword ptr [dir_sw],SW_S         ; which follows it (SN2).
        jz      dir_hdrnet                      ; /S: a blank line under
        call    dir_endline                     ; it, as 6.22's (SD35)
        jmp     short dir_hdrnet
dir_volend:
        call    put_crlf
dir_hdrnet:
        ; THE SERVER IS GONE: the volume line, then that, and no more -
        ; MS-DOS 6.22's DIR under Windows for Workgroups says "Volume in
        ; drive K has no label" and "Extended Error 54" and stops
        ; (measured 2026-12-08); this went on to "Directory of" and "No
        ; files found", an empty directory.
        cmp     byte ptr [dir_netgone],0
        je      dir_hdr2
        cmp     byte ptr [dir_netgone],1
        jne     dir_hdrfail
        mov     edx,OFFSET msg_netdir
        call    eprint
        ret
dir_hdrfail:
        ; THE LABEL'S READ WAS ANSWERED FAIL - A: with no diskette, or a
        ; partition FORMAT never ran on: the volume line with no label
        ; and no serial number, one more look at the disk, and "Fail on
        ; INT 24" on standard error when that is answered Fail too, as
        ; MS-DOS 6.22's DIR has it, two questions in all (measured
        ; 2026-12-24, SH61 m622V7; AFTER-REVIEW item 61 KD34, KD35).  It
        ; was "Invalid drive specification" after one question on A:,
        ; and six questions and "Directory of D:\" on such a partition.
        ; A disk that can be read by then is listed.
        mov     edx,[dir_lblpat]
        mov     ecx,ATTR_DIR OR ATTR_HIDDEN OR ATTR_SYSTEM
        mov     ah,4Eh
        int     21h
        jnc     dir_hdr2
        call    ask59
        cmp     ax,ERR_FAIL24
        jne     dir_hdr2
        mov     edx,OFFSET msg_faildir
        call    eprint
        ret
dir_baddrv:
        mov     edx,OFFSET msg_baddrv
        call    eprint
        ret
dir_hdr2:

;--- work out WHAT is being listed before saying where it is ---------
; The "Directory of" line used to print the listed drive's current
; directory whatever the argument said, so DIR C:\SUB headlined
; C:\<cwd>.  The pattern has to be resolved first, and then the line
; comes out of the pattern rather than out of the cwd.
        mov     dword ptr [dir_count],0
        mov     dword ptr [dir_bytes],0
        mov     dword ptr [dir_byteshi],0

        mov     esi,[arg_ptr]           ; unquoted above, so DIR "" is
        cmp     byte ptr [esi],0        ; DIR: dir_tail below reads the
        jne     dir_havearg             ; character after the last, and
        mov     esi,OFFSET pat_all      ; an empty argument has none - it
        jmp     dir_pat                 ; read past the end

dir_havearg:
        ; "DIR NAME\", "DIR ." OR "DIR ..": the text says directory, and
        ; one that is not there is "Invalid directory" under the volume's
        ; two lines, as MS-DOS 6.22's DIR says it (measured 2026-12-27:
        ; "C:\NODIR\", "C:\X.TXT\", ".." in the root, "C:\NODIR\.").
        ; This listed the root or nothing under a heading and said "File
        ; not found", and nothing at all under /B.
        call    dir_mustdir
        jc      dir_pathmsg             ; EDX -> what to say instead

        ; "DIR SOMEDIR" means the contents, not the entry: when the
        ; argument has no wildcards and names a directory, list
        ; SOMEDIR\*.* instead.  The probe goes through the long find
        ; so a quoted "DIR "Long Directory"" resolves too.

        ; "DIR D:" and "DIR PATH\" already SAY directory - glue *.*
        ; straight on, no probing.  No backslash after the colon, so
        ; the drive form lists that drive's CURRENT directory,
        ; exactly as DOS does.
        push    esi
        mov     edi,esi
dir_tail:
        cmp     byte ptr [edi+1],0
        je      dir_lastch
        inc     edi
        jmp     short dir_tail
dir_lastch:
        mov     al,[edi]
        pop     esi
        cmp     al,':'
        je      dir_glue
        cmp     al,'\'
        je      dir_glue
        call    is_dotdir               ; "." and "..": no probe, which
        jnc     dir_isdir               ; finds nothing when one is the root
        call    has_wild
        jnc     dir_probe
        jmp     dir_pat
dir_glue:
        push    esi
        mov     edi,OFFSET dir_scratch
        mov     edx,OFFSET dir_scratch + SPATH_MAX
        call    path_cat
        jc      dirg_long
        mov     esi,OFFSET pat_all
        call    path_cat
        jc      dirg_long
        pop     esi
        mov     esi,OFFSET dir_scratch
        jmp     dir_pat
dirg_long:
        pop     esi                     ; no room for the "*.*": the
        jmp     dir_pat                 ; text as typed, to fail below
dir_probe:
        mov     edx,esi
        mov     ecx,ATTR_DIR            ; CL = allowable
        push    esi
        call    xfind_first
        pop     esi
        jc      dir_pat                 ; nothing there - let it fail below
        push    esi
        mov     bx,ax                   ; the probe handle can go at once
        call    xfind_close
        pop     esi
        test    byte ptr [find_data],ATTR_DIR
        jz      dir_pat
dir_isdir:
        push    esi
        mov     edi,OFFSET dir_scratch  ; arg + "\*.*"
        mov     edx,OFFSET dir_scratch + SPATH_MAX
        call    path_cat
        jc      dirx_long
        mov     esi,OFFSET pat_root
        call    path_cat
        jc      dirx_long
        pop     esi
        mov     esi,OFFSET dir_scratch
        jmp     short dir_pat
dirx_long:
        pop     esi

dir_pat:
        ; THE DIRECTORY THE PATTERN NAMES IS ASKED FOR FIRST: one that is
        ; not there is "Path not found", and a file named as one "Access
        ; denied", under the volume's two lines and before any "Directory
        ; of", /B and /S too, as MS-DOS 6.22's DIR says them (measured
        ; 2026-12-27).  The heading came first and the empty listing
        ; after it, so this said "File not found" under "Directory of
        ; C:\NODIR" (LFN=OFF) or of the current directory (LFN=ON), and
        ; nothing at all under /B.
        call    dir_curok
        jc      dir_pathmsg             ; EDX -> what to say instead

        ; THE PATTERN IS SPLIT ONCE, HERE, and everything below works
        ; from the two halves rather than from the text as typed.  That
        ; is what /S needs: "list *.TXT in this directory" and "and in
        ; every directory under it" are the same operation with the
        ; directory half changed, and nothing else about the listing
        ; knows or cares which directory it is being run in.
        call    dir_resolve
        jc      dir_pat_plain

        mov     dword ptr [dir_found],0
        mov     dword ptr [walk_act],OFFSET dir_one
        mov     dword ptr [walk_rec],0
        test    dword ptr [dir_sw],SW_S
        jz      dir_go
        mov     dword ptr [walk_rec],1
dir_go:
        call    tree_walk
        cmp     dword ptr [dir_found],0
        je      dir_none

        test    dword ptr [dir_sw],SW_S  ; the grand total, which only a
        jz      dir_free                 ; recursive listing has
        test    dword ptr [dir_sw],SW_B  ; ...and only when it is not bare
        jnz     dir_free
        call    dir_endline              ; a blank line, the words
        mov     edx,OFFSET msg_totlist
        call    print
        call    dir_endline
        mov     eax,[dir_total]
        call    pgrp10
        mov     edx,OFFSET msg_files
        call    print
        mov     eax,[dir_tbytes]
        mov     edx,[dir_tbyteshi]
        call    dir_putbytes
        jmp     dir_free

; 7160h would not truename it - a drive with nothing mounted, most
; likely.  Fall back to the listing this command has always done: the
; pattern exactly as typed, in one directory, which is right for every
; form with no path in it and is most of them.
dir_pat_plain:
        test    dword ptr [dir_sw],SW_B
        jnz     dir_plainnohdr
        call    dir_sayplace            ; ESI is the pattern as typed
dir_plainnohdr:
        mov     dword ptr [dir_hdrdone],1
        mov     edx,esi
        call    dir_list
        jc      dir_none
        call    dir_subtot
        jmp     dir_free

;---------------------------------------------------------------------
; dir_list - list one directory's worth of the pattern in EDX.
;            CF set if the find found nothing at all; [dir_ferr] then
;            says why - the find's own error, or 0 when it answered and
;            /A turned every entry away (see dir_ferrmsg).
;
; Sorted first when /O asked for it, which is the only reason this is
; two loops instead of one: an order cannot be decided until every
; entry has been seen, so /O collects the whole directory before it
; prints a line of it and the plain listing streams as it always did.
;---------------------------------------------------------------------
dir_list:
        cmp     dword ptr [dir_nkey],0
        jne     dir_sorted

        ; the listing walks the LONG-name find (714Eh): same entries,
        ; but each row arrives with the long name alongside the 8.3.
        ; (Under LFN=OFF the wrapper drops to the classic 4Eh/4Fh.)
        ;
        ; WHAT THE FIND IS ALLOWED TO RETURN IS NOT WHAT THE LISTING
        ; KEEPS.  The find can only be told which attributes may be
        ; PRESENT; /A can also say one must be ABSENT ("-D"), and the
        ; archive and read-only bits are not the find's business at
        ; all.  So the find is asked as wide as /A needs and dir_want
        ; decides each entry - and a directory whose every entry was
        ; turned away has listed nothing, which is "File not found" as
        ; surely as an empty one.
        mov     ecx,[dir_allow]
        call    xfind_first
        jc      dir_listerr
        mov     word ptr [dir_hdl],ax
        mov     dword ptr [dir_kept],0
dir_row:
        call    dir_want
        jc      dir_rownext
        call    dir_drawrow
        inc     dword ptr [dir_kept]
dir_rownext:
        mov     bx,word ptr [dir_hdl]
        call    xfind_next
        jnc     dir_row
        mov     bx,word ptr [dir_hdl]   ; the walk is over - let the
        call    xfind_close             ; kernel have the handle back
        cmp     dword ptr [dir_kept],0
        je      dir_listnone
        clc
        ret
dir_listnone:                           ; the find answered; nothing kept
        mov     dword ptr [dir_ferr],0
        stc
        ret
dir_listerr:                            ; the find failed: AX = why
        movzx   eax,ax
        mov     [dir_ferr],eax
        ; ...or 59h, when it tells more: a network drive whose server is
        ; gone answers the find 18, as an empty directory does, and
        ; keeps 54 for 59h (KERN3\A10-INTERFACE.TXT)
        call    ask59
        cmp     ax,ERR_NETBUSY
        je      dlr_59h
        cmp     ax,ERR_FAIL24           ; a listing that broke off, and INT
        jne     dlr_out                 ; 24h answered Fail
dlr_59h:
        movzx   eax,ax
        mov     [dir_ferr],eax
dlr_out:
        stc
        ret

;---------------------------------------------------------------------
; dir_want - CF if the entry in find_data is to be left out: /A's
;            required and refused attributes, and under /B the two
;            entries that are not files at all, "." and "..".
;---------------------------------------------------------------------
dir_want:
        push    eax
        mov     al,byte ptr [find_data]
        test    dword ptr [dir_sw],SW_B
        jz      dwt_attrs
        cmp     byte ptr [find_data+130h],'.'
        je      dwt_skip                ; no 8.3 name starts with a dot
dwt_attrs:                              ; but those two
        cmp     byte ptr [dir_ause],0
        je      dwt_take
        mov     ah,al
        and     ah,[dir_areq]
        cmp     ah,[dir_areq]           ; every bit /A named, present
        jne     dwt_skip
        test    al,[dir_aexc]           ; and every "-x", absent
        jnz     dwt_skip
dwt_take:
        pop     eax
        clc
        ret
dwt_skip:
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; dir_attrs - /A[[:]attributes] into three things: the attributes the
;             find may return (dir_allow), and what dir_want insists an
;             entry has and has not.
;
; MS-DOS 6.22's rules (measured, 2026-12-04): WITHOUT /A hidden and
; system files are not listed; /A alone lists everything; letters after
; it are H S D A R, each meaning "must have" and with a '-' in front
; "must not have" - and once /A is given, hidden and system are
; attributes like the others and no longer excluded on their own
; account.  /-A, which DIRCMD is the reason for, is the same as no /A.
; A letter that is not one of the five is refused, as DOS refuses it.
;---------------------------------------------------------------------
dir_attrs:
        pushad
        mov     byte ptr [dir_abad],0
        mov     byte ptr [dir_ause],0
        mov     byte ptr [dir_areq],0
        mov     byte ptr [dir_aexc],0
        mov     eax,ATTR_DIR            ; directories too, and everything
        or      eax,[dir_all]           ; else if "DIR,"
        mov     [dir_allow],eax
        test    dword ptr [dir_sw],SW_A
        jz      dxa_out
        mov     byte ptr [dir_ause],1
        mov     dword ptr [dir_allow],ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_DIR
        mov     al,'A'
        call    sw_arg
        cmp     byte ptr [esi],':'
        jne     dxa_lp
        inc     esi
dxa_lp:
        mov     al,[esi]
        or      al,al
        jz      dxa_out
        xor     bl,bl                   ; 0 = must have, 1 = must not
        cmp     al,'-'
        jne     dxa_letter
        mov     bl,1
        inc     esi
        mov     al,[esi]
dxa_letter:
        inc     esi
        call    upcase
        mov     ah,ATTR_HIDDEN
        cmp     al,'H'
        je      dxa_bit
        mov     ah,ATTR_SYSTEM
        cmp     al,'S'
        je      dxa_bit
        mov     ah,ATTR_DIR
        cmp     al,'D'
        je      dxa_bit
        mov     ah,ATTR_ARCHIVE
        cmp     al,'A'
        je      dxa_bit
        mov     ah,ATTR_READONLY
        cmp     al,'R'
        je      dxa_bit
        mov     byte ptr [dir_abad],1   ; nothing DOS knows: refused
        jmp     short dxa_out
dxa_bit:
        or      bl,bl
        jnz     dxa_not
        or      [dir_areq],ah
        jmp     short dxa_lp
dxa_not:
        or      [dir_aexc],ah
        jmp     short dxa_lp
dxa_out:
        popad
        ret

;---------------------------------------------------------------------
; dir_drawrow - one line of the listing, out of find_data.
;
; A subroutine rather than the middle of the loop because the SORTED
; listing draws the same rows from somewhere else - it puts a stored
; record back into find_data and calls this.  One piece of code draws
; every row in either order, which is the point.
;---------------------------------------------------------------------
dir_drawrow:
        call    dir_heading             ; with /S, the first match is what
                                        ; proves the directory is worth
                                        ; naming - see dir_walk
        test    dword ptr [dir_sw],SW_L
        jz      dir_cased
        call    dir_lower               ; /L: the names in lower case
dir_cased:
        test    byte ptr [find_data],ATTR_DIR   ; the byte total counts
        jnz     dir_fmt                         ; files in either format
        mov     eax,dword ptr [find_data+20h]
        add     [dir_bytes],eax
        adc     dword ptr [dir_byteshi],0       ; four 4GB files are 16GB
dir_fmt:
        test    dword ptr [dir_sw],SW_B ; /B beats /W, as in DOS: a bare
        jz      dir_notbare             ; name is one to a line
        call    dir_bare
        jmp     dir_counted
dir_notbare:
        test    dword ptr [dir_sw],SW_W
        jz      dir_full
        call    dir_wide
        jmp     dir_counted
dir_full:
        mov     esi,OFFSET find_data + 130h     ; the 8.3 name
        xor     ecx,ecx
dir_name:
        mov     dl,[esi]
        or      dl,dl
        jz      dir_pad
        call    out_dl
        inc     esi
        inc     ecx
        jmp     short dir_name
dir_pad:
        cmp     ecx,14
        jae     dir_size
        mov     dl,' '
        call    out_dl
        inc     ecx
        jmp     short dir_pad
dir_size:
        test    byte ptr [find_data],ATTR_DIR
        jz      dir_isfile
        mov     edx,OFFSET msg_isdir    ; "<DIR>" instead of a size
        call    print
        jmp     short dir_stamp
dir_isfile:
        mov     eax,dword ptr [find_data+20h]
        call    pgrp14
dir_stamp:
        mov     edx,OFFSET msg_2sp
        call    print

        movzx   eax,word ptr [find_data+16h]    ; date
        mov     ebx,eax
        shr     ebx,5
        and     ebx,0Fh                 ; EBX = the month
        mov     ecx,eax
        and     ecx,1Fh                 ; ECX = the day
        shr     eax,9
        add     eax,1980                ; EAX = the year
        call    pdate
        mov     edx,OFFSET msg_2sp
        call    print

        movzx   eax,word ptr [find_data+14h]    ; time
        mov     ebx,eax
        shr     ebx,11
        push    eax
        mov     eax,ebx
        call    pdec2
        mov     dl,[time_sep]
        call    out_dl
        pop     eax
        shr     eax,5
        and     eax,3Fh
        call    pdec2
        call    dir_lfncol              ; the long name, when it has one
        call    dir_endline
dir_counted:
        inc     dword ptr [dir_count]
        ret

;---------------------------------------------------------------------
; dir_bare - /B: the name and nothing else, and with /S the whole path
;            in front of it, so that the output is a list of files a
;            batch file or a FOR /F can use as it stands.  The long name
;            where there is one - the 8.3 is in that field too when
;            there is not.
;---------------------------------------------------------------------
dir_bare:
        test    dword ptr [dir_sw],SW_S
        jz      dbr_name
        mov     esi,OFFSET dir_showbuf
        call    print_asciiz
        xor     ecx,ecx
dbr_len:
        cmp     byte ptr [esi+ecx],0
        je      dbr_sep
        inc     ecx
        jmp     short dbr_len
dbr_sep:
        or      ecx,ecx
        jz      dbr_name
        cmp     byte ptr [esi+ecx-1],'\'        ; "C:\" has its own
        je      dbr_name
        mov     dl,'\'
        call    out_dl
dbr_name:
        mov     esi,OFFSET find_data + 2Ch
        call    print_asciiz
        call    dir_endline
        ret

;---------------------------------------------------------------------
; dir_lower - /L: both names in find_data folded to lower case.
;---------------------------------------------------------------------
dir_lower:
        push    esi
        mov     esi,OFFSET find_data + 2Ch
        call    dlw_str
        mov     esi,OFFSET find_data + 130h
        call    dlw_str
        pop     esi
        ret
dlw_str:
        push    eax
dlw_lp:
        mov     al,[esi]
        or      al,al
        jz      dlw_out
        cmp     al,'A'
        jb      dlw_next
        cmp     al,'Z'
        ja      dlw_next
        add     al,20h
        mov     [esi],al
dlw_next:
        inc     esi
        jmp     short dlw_lp
dlw_out:
        pop     eax
        ret

;---------------------------------------------------------------------
; dir_subtot - the two lines under one directory's listing.  Not under
;              /B, which is names and nothing else.
;---------------------------------------------------------------------
dir_subtot:
        test    dword ptr [dir_sw],SW_B
        jnz     dir_done
        cmp     dword ptr [dir_col],0   ; /W may have left a part row
        je      dir_totals
        mov     dword ptr [dir_col],0
        call    dir_endline
dir_totals:
        mov     eax,[dir_count]
        call    pgrp10
        mov     edx,OFFSET msg_files
        call    print
        mov     eax,[dir_bytes]
        mov     edx,[dir_byteshi]
        call    dir_putbytes
        ret

;---------------------------------------------------------------------
; dir_putbytes - EDX:EAX, a byte total: in 14 columns and " bytes", or,
;                when it is more than 32 bits, in megabytes to two
;                places and " MB", as Windows 98's DIR gives such a
;                total (measured 2026-12-12: 4,294,967,295 bytes, but
;                4,296,011,677 is "4,097.00 MB" - rounded - and
;                4,294,967,300 "4,096.00 MB").  The figure ends where
;                the bytes would, and the line ends (dir_endline).
;                Until 2026-12-12 the total was 32 bits: three files of
;                4,294,967,295 bytes came to 4,294,967,293.  Every
;                register kept.
;---------------------------------------------------------------------
dir_putbytes:
        pushad
        or      edx,edx
        jnz     dpb_mb
        call    pgrp14
        mov     edx,OFFSET msg_bytes
        jmp     short dpb_end
dpb_mb:
        ; hundredths of a megabyte, rounded: (bytes x 100 + 2^19) / 2^20
        mov     ecx,edx
        mov     ebx,100
        mul     ebx                     ; the low half x 100
        mov     esi,eax
        mov     edi,edx
        mov     eax,ecx
        mul     ebx                     ; the high half x 100
        add     edi,eax                 ; EDI:ESI = the bytes x 100
        add     esi,80000h
        adc     edi,0
        shrd    esi,edi,20
        shr     edi,20                  ; EDI:ESI = the hundredths
        mov     eax,edi
        xor     edx,edx
        div     ebx
        mov     edi,eax
        mov     eax,esi
        div     ebx                     ; EDI:EAX = whole megabytes,
        push    edx                     ; EDX the two places
        mov     edx,edi
        call    pgrp11w
        mov     dl,[dec_pt]
        call    out_dl
        pop     eax
        call    pdec2                   ; two digits, 0-filled
        mov     edx,OFFSET msg_mb
dpb_end:
        call    print
        call    dir_endline
        popad
        ret

dir_free:
        test    dword ptr [dir_sw],SW_B ; /B: no free-space line either
        jnz     dir_done
        ; Free space through 7303h, whose fields are 32 bits wide.  36h
        ; would do the same arithmetic in 16-bit registers and saturate
        ; at 65535 clusters, which is how a 40MB volume used to report
        ; itself as 32MB.  It is still the fallback: an older kernel
        ; answers 7303h with CF.
        mov     al,[dir_drv]            ; the listed drive, not the cwd's
        or      al,al
        jnz     dir_fsltr
        mov     ah,19h
        int     21h
        add     al,'A'
        jmp     short dir_fspath
dir_fsltr:
        add     al,'A'-1
dir_fspath:
        mov     [dir_fsbuf],al
        mov     byte ptr [dir_fsbuf+1],':'
        mov     byte ptr [dir_fsbuf+2],'\'
        mov     byte ptr [dir_fsbuf+3],0
        mov     edx,OFFSET dir_fsbuf
        mov     edi,OFFSET dir_fsrec
        mov     ecx,F73_SIZE
        mov     ax,7303h
        int     21h
        jc      dir_fs36
        ; IN 64 BITS: a network share is routinely more than 4GB free,
        ; and so is a large FAT32 disk, and 32 bits of bytes wrapped
        ; round to a small number.
        mov     eax,dword ptr [dir_fsrec+F73_FREECL]
        mul     dword ptr [dir_fsrec+F73_SPC]   ; EDX:EAX = free sectors
        mov     ecx,edx
        mul     dword ptr [dir_fsrec+F73_BPS]   ; the low half's bytes
        push    eax
        push    edx
        mov     eax,ecx
        mul     dword ptr [dir_fsrec+F73_BPS]   ; the high half's
        pop     edx
        add     edx,eax                         ; EDX:EAX = free bytes
        pop     eax
        jmp     short dir_fsout
dir_fs36:
        mov     dl,[dir_drv]            ; AX=spc BX=free CX=bps DX=total
        mov     ah,36h
        int     21h
        cmp     ax,0FFFFh
        je      dir_done
        movzx   eax,ax
        movzx   ebx,bx
        movzx   ecx,cx
        imul    eax,ebx
        mul     ecx                     ; EDX:EAX = free bytes
dir_fsout:
        ; UNDER THE BYTES, NOT UNDER THE FILE COUNT.  Both totals are
        ; printed right-justified in ten columns, so the free figure on
        ; its own started at column 0 and lined up with the number of
        ; files - two quantities that have nothing to do with each other.
        ; The one it wants to be read against is the byte total above it,
        ; which pgrp14 put in columns 20 to 33 because " file(s)  " is
        ; ten characters wide.  So the line is indented by exactly that
        ; much and the two columns of bytes sit under one another.
        push    edx
        mov     edx,OFFSET msg_freepad
        call    print
        pop     edx
        call    pgrp14w
        mov     edx,OFFSET msg_free
        call    print
        call    dir_endline
dir_done:
        ret
dir_none:
        cmp     dword ptr [dir_errs],0  ; an error was said where it
        jne     dn_out                  ; happened: nothing to add
        ; /S that found nothing anywhere has printed no heading - each
        ; waits for its directory's first match - so the volume line is
        ; still without its line end.  Say where the walk looked, as
        ; MS-DOS 6.22 does (the heading, then "File not found" -
        ; measured, 2026-12-04): the heading of the directory it
        ; started in, which dir_dirpath is again once the walk is over.
        cmp     dword ptr [dir_hdrdone],0
        jne     dn_say
        call    dir_showpath
        call    dir_heading
dn_say:
        ; "FILE NOT FOUND", AND NOTHING AT ALL UNDER /B, as MS-DOS 6.22's
        ; DIR and COMMAND.COM's say it, on standard error (measured
        ; 2026-12-24, SH61 m622Q5 D1-DA; AFTER-REVIEW item 61 SD18).  It
        ; was "No files found", /B too.  A find that failed says why, /B
        ; or not.
        mov     edx,OFFSET msg_notfound
        call    dir_ferrmsg             ; ...or the find's own error
        jnc     dn_tell
        test    dword ptr [dir_sw],SW_B
        jnz     dn_out
dn_tell:
        call    eprint
dn_out:
        ret

;---------------------------------------------------------------------
; dir_pathmsg - EDX -> what DIR says instead of a listing (dir_mustdir,
;               dir_curok).  The volume's two lines end first - the
;               serial number's line is still open, unless /S ended it
;               or /B printed none - and the message goes to standard
;               error, with no "Directory of".
;---------------------------------------------------------------------
dir_pathmsg:
        test    dword ptr [dir_sw],SW_B OR SW_S
        jnz     dpm_say
        call    dir_endline
dpm_say:
        jmp     eprint

;---------------------------------------------------------------------
; dir_mustdir - ESI -> the argument as typed.  When the text can only
;               name a directory - it ends in '\' or '/' after a name,
;               or its last part is "." or ".." - and 4300h says it is
;               not one, CF with EDX -> "Invalid directory".  The
;               separator at the end is left out of the question, so
;               "DIR C:\DOS\" lists C:\DOS as it always has.  6.22 says
;               "Invalid directory" to that too (measured 2026-12-27):
;               its DIR changes to the path, and its CD takes no '\' at
;               the end.  "\" and "X:\" are the root and not asked.  ESI
;               kept.
;---------------------------------------------------------------------
dir_mustdir:
        push    eax
        push    ecx
        push    edx
        push    edi
        mov     edi,esi
dmd_end:
        cmp     byte ptr [edi],0
        je      dmd_atend
        inc     edi
        jmp     short dmd_end
dmd_atend:                              ; EDI -> the NUL; the argument
        mov     edx,esi                 ; is never empty
        mov     al,[edi-1]
        cmp     al,'\'
        je      dmd_sep
        cmp     al,'/'
        je      dmd_sep
        call    is_dotdir               ; "." and "..": asked as typed
        jc      dmd_ok
        call    dir_askdir
        jnc     dmd_ok
        jmp     short dmd_bad
dmd_sep:
        dec     edi                     ; EDI -> the separator
        cmp     edi,esi
        je      dmd_ok                  ; "\" alone is the root
        cmp     byte ptr [edi-1],':'
        je      dmd_ok                  ; and so is "X:\"
        push    eax                     ; AL = the separator
        mov     byte ptr [edi],0        ; asked without it
        call    dir_askdir
        pop     eax                     ; (POP and MOV keep the flags)
        mov     [edi],al
        jnc     dmd_ok
dmd_bad:
        pop     edi
        pop     edx
        pop     ecx
        pop     eax
        mov     edx,OFFSET msg_cdfail   ; "Invalid directory"
        stc
        ret
dmd_ok:
        pop     edi
        pop     edx
        pop     ecx
        pop     eax
        clc
        ret

;---------------------------------------------------------------------
; dir_curok - ESI -> the pattern about to be listed.  The directory it
;             names, everything before its last '\' or '/', has to be
;             there: CF with EDX -> "Path not found" when it is not, or
;             -> "Access denied" when it is a file.  4300h answers,
;             once.  No directory part, "\" and "X:\" are not asked.  An
;             error other than 2 or 3 (a server gone, a disk that
;             failed) is left to the listing, which says what those
;             are.  ESI kept.
;---------------------------------------------------------------------
dir_curok:
        push    eax
        push    ecx
        push    edx
        push    edi
        xor     edi,edi                 ; EDI -> the last separator
        mov     ecx,esi
dco_scan:
        mov     al,[ecx]
        or      al,al
        jz      dco_have
        cmp     al,'\'
        je      dco_mark
        cmp     al,'/'
        jne     dco_next
dco_mark:
        mov     edi,ecx
dco_next:
        inc     ecx
        jmp     short dco_scan
dco_have:
        or      edi,edi
        jz      dco_ok                  ; no directory part
        cmp     edi,esi
        je      dco_ok                  ; "\NAME": the root
        cmp     byte ptr [edi-1],':'
        je      dco_ok                  ; "X:\NAME"
        mov     al,[edi]
        push    eax                     ; AL = the separator
        mov     byte ptr [edi],0        ; the directory part on its own
        mov     edx,esi
        call    dir_askdir
        pop     ecx                     ; (POP and MOV keep the flags)
        mov     [edi],cl
        jnc     dco_ok
        mov     edx,OFFSET msg_denied
        or      eax,eax
        jz      dco_bad                 ; a file
        mov     edx,OFFSET msg_pathnf
        cmp     eax,ERR_NOPATH
        je      dco_bad
        cmp     eax,ERR_NOFILE          ; "C:\NODIR": its last part
        je      dco_bad
dco_ok:
        pop     edi
        pop     edx
        pop     ecx
        pop     eax
        clc
        ret
dco_bad:
        pop     edi
        add     esp,4                   ; EDX answers, not its saved copy
        pop     ecx
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; dir_askdir - EDX -> a path.  CF clear when 4300h says it is a
;              directory.  CF set otherwise, with EAX = 0 for a file or
;              4300h's error.  ECX lost.
;---------------------------------------------------------------------
dir_askdir:
        mov     ax,4300h
        int     21h
        jc      dad_err
        test    cl,ATTR_DIR             ; TEST clears CF
        jz      dad_file
        ret
dad_file:
        xor     eax,eax
        stc
        ret
dad_err:
        movzx   eax,ax                  ; MOVZX keeps CF
        ret

;---------------------------------------------------------------------
; dir_ferrmsg - a listing found nothing.  When that was because the find
;               failed - no memory, no access, no find handle left, the
;               drive failing - rather than because nothing was there,
;               EDX -> what to say, CF clear.  CF set otherwise, EDX as
;               it came.  A network drive that cannot hold a directory's
;               listing answers ERR_NOMEM: "File not found" there would
;               say the directory is empty.
;---------------------------------------------------------------------
dir_ferrmsg:
        mov     eax,[dir_ferr]
        cmp     eax,ERR_NOMEM
        jne     dfm_denied
        mov     edx,OFFSET msg_rwmem
        clc
        ret
dfm_denied:
        cmp     eax,ERR_ACCESS
        jne     dfm_handles
        mov     edx,OFFSET msg_denied
        clc
        ret
dfm_handles:
        cmp     eax,ERR_NOHANDLES
        jne     dfm_general
        mov     edx,OFFSET msg_toomany
        clc
        ret
dfm_general:
        cmp     eax,ERR_GENERAL
        jne     dfm_net
        mov     edx,OFFSET msg_genfail
        clc
        ret
dfm_net:
        cmp     eax,ERR_NETBUSY         ; the server of a network drive is
        jne     dfm_fail                ; gone (dir_listerr)
        mov     edx,OFFSET msg_netdir
        clc
        ret
dfm_fail:
        cmp     eax,ERR_FAIL24          ; the listing broke off and the
        jne     dfm_none                ; question was answered Fail: said
        mov     edx,OFFSET msg_faildir  ; as the other commands say it
        clc                             ; (fail_note), not "File not found"
        ret
dfm_none:
        stc
        ret

; dir_lfncol - two spaces and the long name, when the entry has one
; (the kernel hands back the 8.3 in both fields when it does not)
;---------------------------------------------------------------------
; dir_sayplace - the "Directory of" line, taken from the PATTERN in
; ESI rather than from the current directory.  true_pat renders the
; pattern absolute (its final component as typed, wildcards and all),
; and cutting that final component off leaves precisely the directory
; being listed - which is what DIR C:\SUB should have said all along
; instead of headlining the drive's cwd.  If the kernel will not
; truename it, the cwd line is still right for every form with no
; path in it, which is most of them.
;---------------------------------------------------------------------
dir_sayplace:
        pushad
        mov     edi,OFFSET dir_hdrbuf
        mov     cl,2                    ; the long form
        call    true_pat
        jc      dsp_cwd

        mov     edi,OFFSET dir_hdrbuf
        xor     edx,edx                 ; EDX = index just past the last '\'
        xor     ecx,ecx
dsp_scan:
        mov     al,[edi+ecx]
        or      al,al
        jz      dsp_cut
        inc     ecx
        cmp     al,'\'
        jne     dsp_scan
        mov     edx,ecx
        jmp     short dsp_scan
dsp_cut:
        or      edx,edx
        jz      dsp_cwd                 ; no separator at all
        cmp     edx,3                   ; "X:\" keeps its backslash;
        jbe     dsp_keep                ; anything deeper drops it
        dec     edx
dsp_keep:
        mov     byte ptr [edi+edx],0
        mov     esi,OFFSET dir_hdrbuf
        jmp     short dsp_tail
dsp_cwd:
        xor     esi,esi                 ; the drive's current directory
dsp_tail:
        call    dir_dirof
        popad
        ret

;---------------------------------------------------------------------
; dir_endline - end one line of the listing, and with /P stop for a
;               key every screenful.  It counts LINES rather than
;               entries, so the wide form pauses in the same places.
;               EVERY LINE DIR WRITES ENDS HERE - the headings, the
;               totals and the free space as well as the entries - as
;               MS-DOS 6.22 counts its page; they went by uncounted, and
;               a page of 23 entries pushed the heading off the top of a
;               25-line screen before the first stop.  Every register
;               kept.
;---------------------------------------------------------------------
dir_endline:
        call    put_crlf
        test    dword ptr [dir_sw],SW_P
        jz      dle_out
        inc     dword ptr [dir_lines]

        ; How tall is the screen?  Asked, not assumed: a program run
        ; in a DOS box can have set 43 or 50 lines and left them that
        ; way, and a /P that counts 25 of them stops twice in the
        ; middle of a page and calls it a screenful.
        push    eax
        push    edx
        mov     eax,0F003h
        int     21h
        movzx   eax,dh
        dec     eax                     ; the screen less the question's
        cmp     eax,2                   ; line, as COMMAND.COM's page
        jae     dle_page
        mov     eax,DIR_PAGE            ; a screen too short to page
dle_page:
        cmp     dword ptr [dir_lines],eax
        pop     edx
        pop     eax
        jb      dle_out
        ; PAUSE'S WORDS, WHICH END THEIR LINE, the key, one line end and
        ; "(continuing C:\WHERE)", as MS-DOS 6.22's DIR /P stops and
        ; COMMAND.COM's (LISTDIR.INC dir_endline).  The words had a blank
        ; after them and no line said where the listing went on.  The
        ; two lines after the key are this page's (dir_lines).
        pushad
        mov     dword ptr [dir_lines],2
        mov     edx,OFFSET msg_pause
        call    print
        mov     ah,08h
        int     21h
        call    put_crlf
        mov     edx,OFFSET msg_contin
        call    print
        mov     esi,[dir_where]
        call    dir_putplace
        mov     edx,OFFSET msg_contend
        call    print
        popad
dle_out:
        ret

;---------------------------------------------------------------------
; dir_putplace - the directory at ESI, or with ESI = 0 the listed
;                drive's current one.  Every register kept.
;---------------------------------------------------------------------
dir_putplace:
        or      esi,esi
        jz      put_dcwd
        jmp     print_asciiz

;---------------------------------------------------------------------
; dir_dirof - the "Directory of" heading: the end of the line before it
;             (the volume line, or the blank one after a directory's
;             totals), the words and the directory at ESI (0: the
;             listed drive's current one), and a blank line.  ESI is
;             then what a /P stop's "(continuing" names.  Every register
;             kept.  Under /S the words start at the left edge and the
;             first heading has a blank line over it (the header's), as
;             MS-DOS 6.22's DIR /S and COMMAND.COM's have them, found or
;             not (measured 2026-12-24, SH61 m622DS7; AFTER-REVIEW item
;             61 SD35).
;---------------------------------------------------------------------
dir_dirof:
        push    edx
        mov     [dir_where],esi
        call    dir_endline
        mov     edx,OFFSET msg_dirof
        test    dword ptr [dir_sw],SW_S
        jz      ddo_words
        inc     edx                     ; no leading blank under /S
ddo_words:
        call    print
        call    dir_putplace
        call    dir_endline
        call    dir_endline
        pop     edx
        ret

;---------------------------------------------------------------------
; dir_wide - one entry as a /W column: the 8.3 name, a directory in
;            [brackets], five to a line.
;---------------------------------------------------------------------
DIR_WCOLS       EQU     5
DIR_WWIDE       EQU     15              ; 5 x 15 = 75, clear of the wrap

dir_wide:
        mov     esi,OFFSET find_data + 130h
        xor     ecx,ecx                 ; ECX = characters emitted
        test    byte ptr [find_data],ATTR_DIR
        jz      dw_name
        mov     dl,'['
        call    out_dl
        inc     ecx
dw_name:
        mov     dl,[esi]
        or      dl,dl
        jz      dw_close
        call    out_dl
        inc     esi
        inc     ecx
        jmp     short dw_name
dw_close:
        test    byte ptr [find_data],ATTR_DIR
        jz      dw_pad
        mov     dl,']'
        call    out_dl
        inc     ecx
dw_pad:
        cmp     ecx,DIR_WWIDE
        jae     dw_col
        mov     dl,' '
        call    out_dl
        inc     ecx
        jmp     short dw_pad
dw_col:
        inc     dword ptr [dir_col]
        cmp     dword ptr [dir_col],DIR_WCOLS
        jb      dw_out
        mov     dword ptr [dir_col],0
        call    dir_endline
dw_out:
        ret

dir_lfncol:
        mov     esi,OFFSET find_data + 2Ch
        mov     edi,OFFSET find_data + 130h
dlc_cmp:
        mov     al,[esi]
        cmp     al,[edi]
        jne     dlc_show
        or      al,al
        jz      dlc_out                 ; identical: nothing to add
        inc     esi
        inc     edi
        jmp     short dlc_cmp
dlc_show:
        mov     edx,OFFSET msg_2sp
        call    print
        mov     esi,OFFSET find_data + 2Ch
        call    print_asciiz
dlc_out:
        ret

;---------------------------------------------------------------------
; dir_strip4 - every "/4" out of the ASCIIZ at ESI, in place.
;
; DOS 7's switch for four-digit years.  This DIR has always printed
; four, so there is nothing for it to do and it is taken rather than
; refused - but sw_scan only knows letters, and would leave "/4" in
; the argument to be read as the pattern.
;---------------------------------------------------------------------
dir_strip4:
        pushad
        mov     edi,esi
ds4_lp:
        mov     al,[esi]
        or      al,al
        jz      ds4_end
        cmp     al,'/'
        jne     ds4_keep
        cmp     byte ptr [esi+1],'4'
        jne     ds4_keep
        mov     ah,[esi+2]              ; and nothing stuck to it
        or      ah,ah
        jz      ds4_skip
        cmp     ah,' '
        je      ds4_skip
        cmp     ah,9
        je      ds4_skip
        cmp     ah,'/'
        jne     ds4_keep
ds4_skip:
        add     esi,2
        jmp     short ds4_lp
ds4_keep:
        mov     [edi],al
        inc     edi
        inc     esi
        jmp     short ds4_lp
ds4_end:
        mov     byte ptr [edi],0
        popad
        ret

;=====================================================================
; DIRCMD - the switches a user wants on every listing.
;
; MS-DOS reads this variable and puts its contents in front of the
; command line, which is a description of the effect rather than of
; the mechanism: what is in it is switches, and switches are already
; lifted out of the line and turned into a mask before anything else
; happens.  So the merge is done on the masks, where the rule can be
; stated exactly - THE COMMAND LINE WINS - instead of on text, where
; it would depend on which of two /O switches came first.
;
; The rule is the whole reason "/-x" exists.  A DIRCMD of "/W" with no
; way to say "not this time" is a variable nobody would set.
;---------------------------------------------------------------------
dir_dircmd:
        pushad
        mov     esi,OFFSET env_dircmd
        call    env_find                ; CF: no such variable
        jc      dc_out
        mov     edi,OFFSET dir_ecmd     ; copied out, because sw_scan
        mov     edx,edi                 ; rewrites what it is given and
        mov     ecx,143                 ; the environment is not scratch
        call    dir_cpn

        mov     esi,OFFSET dir_ecmd
        call    dir_strip4

        ; THE COMMAND LINE'S ARGUMENTS ARE KEPT ASIDE FIRST: its scan has
        ; already run, and DIRCMD's below clears sw_args before it fills
        ; them.  Until 2027-01-02 they were saved after DIRCMD's scan, so
        ; with any DIRCMD set the "D" of "DIR /AD" was gone and it listed
        ; everything, "/O-N" sorted as /OGN, and a DIRCMD of /AD beat the
        ; line's /A-D.
        mov     esi,OFFSET sw_args
        mov     edi,OFFSET dir_eargs
        mov     ecx,(26 * SW_ARGMAX) / 4
        rep     movsd
        mov     esi,OFFSET dir_ecmd
        call    sw_scan                 ; sw_args = DIRCMD's arguments now
        mov     ebx,eax

        ; the environment's, minus what it turned off, minus what the
        ; command line mentioned either way
        mov     eax,[sw_negm]
        not     eax
        and     ebx,eax
        mov     eax,[dir_sw]
        or      eax,[dir_neg]
        not     eax
        and     ebx,eax                 ; EBX = what only DIRCMD asked for
        or      [dir_sw],ebx

        ; and those switches' arguments, for the same letters, join the
        ; command line's; then the whole merged set goes back in sw_args
        xor     ecx,ecx
dc_arg:
        cmp     ecx,26
        jae     dc_done
        bt      ebx,ecx
        jnc     dc_next
        push    ecx
        mov     esi,ecx
        shl     esi,SW_ARGSH
        mov     edi,esi
        add     esi,OFFSET sw_args
        add     edi,OFFSET dir_eargs
        mov     ecx,SW_ARGMAX
        rep     movsb
        pop     ecx
dc_next:
        inc     ecx
        jmp     short dc_arg
dc_done:
        mov     esi,OFFSET dir_eargs
        mov     edi,OFFSET sw_args
        mov     ecx,(26 * SW_ARGMAX) / 4
        rep     movsd
        mov     eax,[dir_neg]           ; and last of all, said again: a
        not     eax                     ; "/-x" on the line beats anything
        and     [dir_sw],eax            ; DIRCMD had to say about it
dc_out:
        popad
        ret

;=====================================================================
; /O - the sort order, as a list of keys.
;
;   N name   E extension   D date and time   S size   G directories
;   first, and a '-' in front of any of them reverses it.
;
; A bare /O is /OGN, which is what MS-DOS 6 documents it as and is the
; order anybody typing /O without thinking about it means.
;=====================================================================
dir_order:
        pushad
        mov     dword ptr [dir_nkey],0
        test    dword ptr [dir_sw],SW_O
        jz      do_out

        mov     al,'O'
        call    sw_arg                  ; ESI -> what was stuck to it
        cmp     byte ptr [esi],0
        jne     do_parse
        mov     esi,OFFSET dir_dfltord  ; "GN"
do_parse:
        cmp     byte ptr [esi],':'
        jne     do_lp
        inc     esi
do_lp:
        mov     al,[esi]
        or      al,al
        jz      do_out
        mov     ah,0                    ; ascending unless a sign says not
        cmp     al,'-'
        jne     do_nosign
        mov     ah,1
        inc     esi
        mov     al,[esi]
do_nosign:
        cmp     al,'+'
        jne     do_have
        inc     esi
        mov     al,[esi]
do_have:
        or      al,al
        jz      do_out
        call    upcase
        inc     esi
        cmp     al,'N'
        je      do_add
        cmp     al,'E'
        je      do_add
        cmp     al,'D'
        je      do_add
        cmp     al,'S'
        je      do_add
        cmp     al,'C'                  ; compression ratio: taken, and
        je      do_add                  ; every file's is the same here
        cmp     al,'G'
        jne     do_lp                   ; anything else is not a key
do_add:
        mov     ecx,[dir_nkey]
        cmp     ecx,DIR_MAXKEY
        jae     do_lp
        shl     ecx,1
        mov     [dir_keys+ecx],al
        mov     [dir_keys+ecx+1],ah
        inc     dword ptr [dir_nkey]
        jmp     short do_lp
do_out:
        popad
        ret

dir_dfltord db  'GN',0

;=====================================================================
; dir_resolve - split the pattern in ESI into the DIRECTORY it lives
;               in and the PATTERN within that directory.
;
; true_pat renders the thing absolute, wildcards and all, and the
; last backslash is the join between the two halves.  Splitting once
; here is what lets /S exist: every directory of the walk lists the
; same dir_fpat, and nothing below this knows where it is.
;=====================================================================
dir_resolve:
        pushad
        mov     edi,OFFSET dir_hdrbuf
        mov     cl,2                    ; the long form
        ; LFN=OFF takes the whole 71h family away, and this used to take
        ; /S with it: DIR /S listed one directory, DEL /S deleted in one,
        ; and neither said so.  The classic TRUENAME answers the same
        ; question in 8.3 names, which is all such a system has - and
        ; true_name asks it then.
        call    true_pat
        jc      drs_fail
drs_have:
        mov     esi,OFFSET dir_hdrbuf
        xor     edx,edx                 ; index just past the last '\'
        xor     ecx,ecx
drs_scan:
        mov     al,[esi+ecx]
        or      al,al
        jz      drs_split
        inc     ecx
        cmp     al,'\'
        jne     drs_scan
        mov     edx,ecx
        jmp     short drs_scan
drs_split:
        or      edx,edx
        jz      drs_fail                ; no separator at all
        cmp     byte ptr [esi+edx],0
        je      drs_fail                ; nothing after it to match

        mov     esi,OFFSET dir_hdrbuf   ; the tail is the pattern
        add     esi,edx
        mov     edi,OFFSET dir_fpat
        push    edx
        mov     edx,OFFSET dir_fpat + SPATH_MAX
        call    path_cat
        pop     edx
        jc      drs_fail

        cmp     edx,3                  ; "X:\" keeps its backslash;
        jbe     drs_keep                ; anything deeper drops it
        dec     edx
drs_keep:
        mov     esi,OFFSET dir_hdrbuf
        mov     edi,OFFSET dir_dirpath
        mov     ecx,edx
        rep     movsb
        mov     byte ptr [edi],0
        popad
        clc
        ret
drs_fail:
        popad
        stc
        ret

;---------------------------------------------------------------------
; dir_join - dir_scratch = dir_dirpath + '\' + dir_fpat.  CF if the
;            two together are too long to be a path.
;---------------------------------------------------------------------
dir_join:
        pushad
        mov     ebx,OFFSET dir_scratch
        mov     edi,ebx
        mov     edx,OFFSET dir_scratch + SPATH_MAX
        mov     esi,OFFSET dir_dirpath
        call    path_cat
        jc      dj_out
        call    path_sep
        jc      dj_out
        mov     esi,OFFSET dir_fpat
        call    path_cat
dj_out:
        popad
        ret

;=====================================================================
; tree_walk - do [walk_act] to dir_dirpath, and if walk_rec says so to
;             every directory under it.
;
; ONE WALKER, TWO COMMANDS.  DIR /S and DEL /S are the same traversal
; with a different thing done at each stop, and the traversal is the
; part with the difficulties in it - so it is written once and the
; command supplies the verb.  dir_one lists; del_one deletes.
;
; RECURSIVE, AND THE FIND IS NOT HELD OPEN ACROSS THE RECURSION.  It
; cannot be: under LFN=OFF the wrapper falls back to 4Eh/4Fh, which
; resume out of one DTA, so a second search started inside the first
; would take the first one's place.  So a directory's subdirectory
; NAMES are collected into a block first, the find is closed, and the
; walk goes down the list - which costs one allocation per level and
; works the same whether long names are on or off.
;
; A directory that will not open is stepped over in silence, which is
; what a walk of a tree with something unreadable in it should do: the
; unreadable part is not the part that was asked for.
;=====================================================================
tree_walk:
        push    ebp
        push    ebx
        push    esi
        push    edi
        sub     esp,8
        mov     ebp,esp                 ; [ebp] = block, [ebp+4] = count

        call    dword ptr [walk_act]    ; whatever this walk is FOR

        cmp     dword ptr [walk_rec],0
        jz      dw_done
        mov     eax,[dir_depth]
        cmp     eax,DIR_MAXDEPTH
        jae     dw_done

        call    dir_subcount            ; -> ECX subdirectories
        or      ecx,ecx
        jz      dw_done
        mov     dword ptr [ebp+4],ecx
        mov     eax,ecx
        imul    eax,DIR_SUBNAME
        mov     ebx,eax
        mov     ah,48h
        int     21h
        jc      dw_done                 ; no room to remember them: this
        mov     [ebp],eax               ; branch is as far as the walk goes
        mov     cl,OWN_BLOCK            ; for a ^C: see own_add
        call    own_add
        mov     edi,eax
        mov     ecx,[ebp+4]
        call    dir_subfill

        xor     ebx,ebx
dw_each:
        cmp     ebx,[ebp+4]
        jae     dw_free
        mov     esi,[ebp]
        mov     eax,ebx
        imul    eax,DIR_SUBNAME
        add     esi,eax
        call    dir_descend
        inc     ebx
        jmp     short dw_each
dw_free:
        mov     edx,[ebp]
        mov     eax,edx
        mov     cl,OWN_BLOCK
        call    own_del
        mov     ah,49h
        int     21h
dw_done:
        add     esp,8
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret

;---------------------------------------------------------------------
; dir_one - what DIR does at one stop of the walk.
;---------------------------------------------------------------------
dir_one:
        mov     dword ptr [dir_count],0
        mov     dword ptr [dir_bytes],0
        mov     dword ptr [dir_byteshi],0
        mov     dword ptr [dir_hdrdone],0
        call    dir_showpath

        test    dword ptr [dir_sw],SW_S ; WITHOUT /S the heading comes
        jnz     do1_defer               ; first, so that a listing with
        call    dir_heading             ; nothing in it still says where
do1_defer:                              ; it looked.  WITH /S it waits for
                                        ; the first match, or a walk of a
                                        ; whole disk is one heading per
                                        ; directory and five matches
        call    dir_join
        jc      do1_out                 ; too deep to name: stepped over
        mov     edx,OFFSET dir_scratch
        call    dir_list
        jc      do1_none

        inc     dword ptr [dir_found]
        call    dir_subtot
        mov     eax,[dir_count]
        add     [dir_total],eax
        mov     eax,[dir_bytes]
        add     [dir_tbytes],eax
        mov     eax,[dir_byteshi]
        adc     [dir_tbyteshi],eax
do1_out:
        ret
do1_none:                               ; nothing here; or a find that
        call    dir_ferrmsg             ; failed, said under this
        jc      do1_out                 ; directory's heading - under /S
        call    dir_heading             ; it would be stepped over as if
        call    eprint                  ; empty
        inc     dword ptr [dir_errs]
        jmp     short do1_out

;---------------------------------------------------------------------
; dir_descend - append the 8.3 name at ESI to dir_dirpath, walk what
;               is now named, and cut the path back to what it was.
;
; A directory whose path would not fit in dir_dirpath is not walked.
; DIR_MAXDEPTH is 32 and each level adds up to thirteen characters, so
; the depth cap alone let the path grow to over 400 bytes - and the
; bytes after dir_dirpath are the pattern and the walk's own pointers.
;---------------------------------------------------------------------
dir_descend:
        push    ebx
        push    esi
        push    edi
        mov     ebx,OFFSET dir_dirpath
        mov     edi,ebx
        xor     ecx,ecx
dd_len:
        cmp     byte ptr [edi+ecx],0
        je      dd_got
        inc     ecx
        jmp     short dd_len
dd_got:
        push    ecx                     ; where to cut back to
        add     edi,ecx
        mov     edx,OFFSET dir_dirpath + SPATH_MAX
        call    path_sep
        jc      dd_back
        call    path_cat
        jc      dd_back                 ; too deep to name: not walked

        inc     dword ptr [dir_depth]
        call    tree_walk
        dec     dword ptr [dir_depth]
dd_back:
        pop     ecx
        mov     byte ptr [dir_dirpath+ecx],0
        pop     edi
        pop     esi
        pop     ebx
        ret

;---------------------------------------------------------------------
; dir_subcount / dir_subfill - the subdirectories of dir_dirpath, in
;                              two passes over the same enumeration:
;                              how many there are, then what they are
;                              called.  Two passes rather than a guess
;                              at how many a directory might hold.
;---------------------------------------------------------------------
dir_subcount:
        push    eax
        push    ebx
        push    edx
        push    esi
        push    edi
        mov     dword ptr [dir_nfill],0
        call    dir_subpat
        jc      dsc_out
        mov     edx,OFFSET dir_scratch
        mov     ecx,ATTR_DIR
        call    xfind_first
        jc      dsc_out
        mov     word ptr [dir_hdl],ax
dsc_lp:
        call    dir_issub
        jc      dsc_next
        inc     dword ptr [dir_nfill]
dsc_next:
        mov     bx,word ptr [dir_hdl]
        call    xfind_next
        jnc     dsc_lp
        mov     bx,word ptr [dir_hdl]
        call    xfind_close
dsc_out:
        mov     ecx,[dir_nfill]
        pop     edi
        pop     esi
        pop     edx
        pop     ebx
        pop     eax
        ret

dir_subfill:                            ; EDI -> the block, ECX = how many
        pushad
        mov     [dir_nrec],ecx
        mov     [dir_subblk],edi        ; KEPT, not carried in EDI: the find
                                        ; points EDI at find_data every time
                                        ; it fetches an entry, so a block
                                        ; pointer left in it is a block
                                        ; pointer that becomes find_data and
                                        ; every name comes back empty
        mov     dword ptr [dir_nfill],0
        call    dir_subpat
        jc      dsf_out
        mov     edx,OFFSET dir_scratch
        mov     ecx,ATTR_DIR
        call    xfind_first
        jc      dsf_out
        mov     word ptr [dir_hdl],ax
dsf_lp:
        call    dir_issub
        jc      dsf_next
        mov     eax,[dir_nfill]
        cmp     eax,[dir_nrec]
        jae     dsf_close               ; more than the first pass saw
        imul    eax,DIR_SUBNAME
        add     eax,[dir_subblk]
        mov     edi,eax
        mov     esi,OFFSET find_data + 130h
        mov     ecx,DIR_SUBNAME
dsf_cp:
        lodsb
        stosb
        dec     ecx
        jz      dsf_cpend
        or      al,al
        jnz     dsf_cp
dsf_cpend:
        inc     dword ptr [dir_nfill]
dsf_next:
        mov     bx,word ptr [dir_hdl]
        call    xfind_next
        jnc     dsf_lp
dsf_close:
        mov     bx,word ptr [dir_hdl]
        call    xfind_close
dsf_out:
        popad
        ret

; dir_subpat - dir_scratch = dir_dirpath + "\*.*", CF as dir_join's
dir_subpat:
        pushad
        mov     eax,dword ptr [dir_fpat]        ; the listing's own pattern,
        push    eax                             ; four bytes of which is all
                                                ; "*.*" needs to borrow
        mov     dword ptr [dir_fpat],002A2E2Ah  ; '*' '.' '*' 0
        call    dir_join
        pop     eax
        mov     dword ptr [dir_fpat],eax
        popad
        ret

; dir_issub - CF clear if find_data is a real subdirectory and not
;             one of the two that lead back up.
dir_issub:
        test    byte ptr [find_data],ATTR_DIR
        jz      dis_no
        cmp     byte ptr [find_data+130h],'.'
        jne     dis_yes
dis_no:
        stc
        ret
dis_yes:
        clc
        ret

;---------------------------------------------------------------------
; dir_showpath - dir_showbuf = dir_dirpath in its long form, for the
;                heading and for /B /S.
;
; The walk goes by 8.3 names - DIR_SUBNAME is sixteen bytes a
; subdirectory, so a big tree fits in the shell's memory - which is
; right for finding things and wrong for showing them: /B /S printed
; "C:\XT\LONGDI~1\DEEPER\Deep File.dat", the top of the path long and
; the rest short, where DOS 7 shows the long name all the way down.
; So the path is walked as it was and shown as 7160h renders it, once
; per directory.  A path 7160h cannot render is shown as walked.
;---------------------------------------------------------------------
dir_showpath:
        pushad
        mov     dword ptr [dir_where],OFFSET dir_showbuf
        mov     esi,OFFSET dir_dirpath
        mov     edi,OFFSET dir_showbuf
        mov     ecx,2                   ; CL = 2, the long form
        mov     ax,7160h
        int     21h
        jnc     dsp_out
        mov     esi,OFFSET dir_dirpath
        mov     edi,OFFSET dir_showbuf
dsp_cp:
        lodsb
        stosb
        or      al,al
        jnz     dsp_cp
dsp_out:
        popad
        ret

;---------------------------------------------------------------------
; dir_heading - "Directory of X:\WHEREVER", once per directory.
;---------------------------------------------------------------------
dir_heading:
        cmp     dword ptr [dir_hdrdone],0
        jne     dh_out
        test    dword ptr [dir_sw],SW_B ; no headings in a bare listing
        jnz     dh_out
        mov     dword ptr [dir_hdrdone],1
        push    esi
        mov     esi,OFFSET dir_showbuf
        call    dir_dirof
        pop     esi
dh_out:
        ret

;=====================================================================
; /O - the same listing, in an order.
;
; Two passes and a block: count the directory, take memory for that
; many records, fill it, sort an index over it, then draw the rows.
; A sort cannot start until the last entry has been seen, which is the
; only reason the plain listing and this one are different code at all
; - and why the plain one is kept: it streams, and streaming a large
; directory needs no memory and shows the first line at once.
;
; NO MEMORY MEANS NO ORDER, NOT NO LISTING.  A directory too big to
; collect is listed unsorted rather than refused, because what the
; user asked for was to see it.
;=====================================================================
dir_sorted:
        push    edx
        mov     dword ptr [dir_nrec],0
        mov     ecx,[dir_allow]
        call    xfind_first
        jnc     ds_counting
        pop     edx
        jmp     dir_listerr
ds_counting:
        mov     word ptr [dir_hdl],ax
ds_count:
        inc     dword ptr [dir_nrec]
        mov     bx,word ptr [dir_hdl]
        call    xfind_next
        jnc     ds_count
        mov     bx,word ptr [dir_hdl]
        call    xfind_close
        pop     edx

        mov     eax,[dir_nrec]
        imul    eax,DR_LEN + 4
        mov     ebx,eax
        mov     ah,48h
        int     21h
        jc      ds_plain
        mov     [dir_recs],eax
        mov     cl,OWN_BLOCK            ; for a ^C: see own_add
        call    own_add
        mov     ecx,[dir_nrec]
        imul    ecx,DR_LEN
        add     ecx,eax
        mov     [dir_idx],ecx

        push    edx
        mov     ecx,[dir_allow]
        call    xfind_first
        pop     edx
        jc      ds_freeerr
        mov     word ptr [dir_hdl],ax
        mov     dword ptr [dir_nfill],0
ds_fill:
        mov     eax,[dir_nfill]
        cmp     eax,[dir_nrec]
        jae     ds_filled
        call    dir_want                ; /A and /B leave some out
        jc      ds_fnext
        imul    eax,DR_LEN              ; WORKED OUT AFRESH EVERY TIME, not
        add     eax,[dir_recs]          ; carried in EDI: xfind_next points
        mov     edi,eax                 ; EDI at find_data on its way past
        call    dir_record
        mov     eax,[dir_nfill]
        mov     ecx,[dir_idx]
        mov     [ecx+eax*4],edi
        inc     dword ptr [dir_nfill]
ds_fnext:
        mov     bx,word ptr [dir_hdl]
        call    xfind_next
        jnc     ds_fill
ds_filled:
        mov     bx,word ptr [dir_hdl]
        call    xfind_close
        cmp     dword ptr [dir_nfill],0 ; all of it turned away by /A
        je      ds_freeplain

        call    dir_sortidx
        mov     dword ptr [dir_nrec],0
ds_show:
        mov     eax,[dir_nrec]
        cmp     eax,[dir_nfill]
        jae     ds_shown
        mov     ecx,[dir_idx]
        mov     esi,[ecx+eax*4]
        call    dir_unrecord            ; the record back into find_data
        call    dir_drawrow
        inc     dword ptr [dir_nrec]
        jmp     short ds_show
ds_shown:
        call    ds_free
        clc
        ret

; the records were taken and the second pass found nothing after all
ds_freeplain:
        call    ds_free
        jmp     dir_listnone
ds_freeerr:                             ; the second pass's find failed:
        call    ds_free                 ; AX = why (ds_free keeps it)
        jmp     dir_listerr

; ds_free - the records' block back, and off the ^C list.  All
;           registers preserved.
ds_free:
        push    eax
        push    ecx
        push    edx
        mov     edx,[dir_recs]
        mov     eax,edx
        mov     cl,OWN_BLOCK
        call    own_del
        mov     ah,49h
        int     21h
        pop     edx
        pop     ecx
        pop     eax
        ret

; there was no room to collect the directory.  List it unsorted rather
; than not at all: what was asked for was to see it.
ds_plain:
        mov     dword ptr [dir_nkey],0  ; and do not ask again this run
        jmp     dir_list

;---------------------------------------------------------------------
; dir_record / dir_unrecord - the six fields that get printed, out of
;                             a find record and back into one.
;---------------------------------------------------------------------
dir_record:                             ; EDI -> the record
        pushad
        push    edi
        xor     eax,eax
        mov     ecx,DR_LEN / 4
        rep     stosd
        pop     edi
        mov     al,[find_data]
        mov     [edi+DR_ATTR],al
        mov     ax,word ptr [find_data+14h]
        mov     [edi+DR_TIME],ax
        mov     ax,word ptr [find_data+16h]
        mov     [edi+DR_DATE],ax
        mov     eax,dword ptr [find_data+20h]
        mov     [edi+DR_SIZE],eax

        mov     esi,OFFSET find_data + 130h
        lea     edx,[edi+DR_NAME]
        mov     ecx,13
        call    dir_cpn
        mov     esi,OFFSET find_data + 2Ch
        lea     edx,[edi+DR_LONG]
        mov     ecx,132
        call    dir_cpn
        popad
        ret

; dir_cpn - at most ECX bytes of the ASCIIZ at ESI to EDX, always
;           terminated.  A long name past the record's room is cut
;           rather than allowed to run into the next one.
dir_cpn:
        push    edi
        mov     edi,edx
        dec     ecx
dcn_lp:
        or      ecx,ecx
        jz      dcn_end
        lodsb
        or      al,al
        jz      dcn_end
        stosb
        dec     ecx
        jmp     short dcn_lp
dcn_end:
        mov     byte ptr [edi],0
        pop     edi
        ret

; path_cat - the ASCIIZ at ESI onto the end of the text at EDI, in a
;            buffer that ends at EDX (one past its last byte).  EDI is
;            left on the new NUL.  CF if the whole of it would not fit:
;            the text is still terminated inside the buffer, but it is
;            a cut name and must not be used as one.
;
; Every path the shell glues together goes through here.  The loops it
; replaced copied until the NUL and trusted the buffer to be big enough
; - which it was for 8.3 names and stopped being the day a found name
; could be 259 characters long.
path_cat:
        push    eax
        push    edx
        dec     edx                     ; the last byte is the NUL's
pc_lp:
        lodsb
        or      al,al
        jz      pc_fit
        cmp     edi,edx
        jae     pc_full
        stosb
        jmp     short pc_lp
pc_fit:
        mov     byte ptr [edi],0
        pop     edx
        pop     eax
        clc
        ret
pc_full:
        mov     byte ptr [edi],0
        pop     edx
        pop     eax
        stc
        ret

; path_sep - a '\' onto the end of the text that starts at EBX and
;            ends at EDI, unless it is empty or already ends in '\' or
;            ':'.  EDX as for path_cat; CF if there was no room.
path_sep:
        cmp     edi,ebx
        je      ps_none
        cmp     byte ptr [edi-1],'\'
        je      ps_none
        cmp     byte ptr [edi-1],':'
        je      ps_none
        push    edx
        sub     edx,2                   ; the '\' and a NUL after it
        cmp     edi,edx
        pop     edx
        jae     ps_full
        mov     word ptr [edi],005Ch    ; '\',0
        inc     edi
ps_none:
        clc
        ret
ps_full:
        stc
        ret

; say_toolong - "Path too long: " and the name at ESI, for a file that
;               is skipped because its path would not fit
; say_named   - the '$' message at EDX, the name at ESI and a line end:
;               "File not found - NAME" (msg_nfdash).  Every register kept.
; Both on standard error (eprint).
say_toolong:
        push    edx
        mov     edx,OFFSET msg_toolong
        call    say_named
        pop     edx
        ret
say_named:
        call    err_on
        call    print
        call    print_asciiz
        call    put_crlf
        jmp     err_off

;---------------------------------------------------------------------
; say_nf - "File not found - " and the name at ESI as MS-DOS 6.22's COPY
;          and TYPE show it (measured 2026-12-08): in capitals, with a
;          '*' in the last part written out as the places it stands for -
;          "sub\no*.txt" is SUB\NO??????.TXT, "OUT\*.*" is
;          OUT\????????.???.  A name with any part that is no 8.3 name (a
;          long name; 6.22 has none) is shown as typed.  On standard
;          error (eprint).  Every register kept.
;---------------------------------------------------------------------
say_nf:
        pushad
        call    err_on
        mov     edx,OFFSET msg_nfdash
        call    print
        mov     edi,esi                 ; EDI = the whole name
        call    cp_basename
        mov     ebx,esi                 ; EBX = its last part
        mov     esi,edi
        call    nf_is83
        mov     esi,edi
        jc      snf_typed
snf_dir:                                ; the directories, in capitals
        cmp     esi,ebx
        jae     snf_last
        lodsb
        call    upcase
        mov     dl,al
        call    out_dl
        jmp     short snf_dir
snf_last:
        mov     ecx,8                   ; the name's eight places...
        call    nf_field
        cmp     byte ptr [esi],'.'
        jne     snf_end
        mov     dl,'.'
        call    out_dl
        inc     esi
        mov     ecx,3                   ; ...and the extension's three
        call    nf_field
        jmp     short snf_end
snf_typed:
        call    print_asciiz
snf_end:
        call    put_crlf
        call    err_off
        popad
        ret

; nf_field - one part of an 8.3 name from ESI, up to a '.' or the end, in
;            capitals; a '*' fills what is left of its ECX places with '?'
;            and ends it.  ESI is left on the '.' or the NUL.
nf_field:
        mov     al,[esi]
        or      al,al
        jz      nff_out
        cmp     al,'.'
        je      nff_out
        inc     esi
        cmp     al,'*'
        je      nff_star
        call    upcase
        mov     dl,al
        call    out_dl
        dec     ecx                     ; (nf_is83: never past its places)
        jmp     short nf_field
nff_star:
        jecxz   nff_skip
        mov     dl,'?'
        call    out_dl
        dec     ecx
        jmp     short nff_star
nff_skip:                               ; what follows a '*' in its part
        mov     al,[esi]                ; is not shown, as 6.22 drops it
        or      al,al
        jz      nff_out
        cmp     al,'.'
        je      nff_out
        inc     esi
        jmp     short nff_skip
nff_out:
        ret

; nf_is83 - CF clear when every part of the path at ESI is an 8.3 name
;           or pattern: a name of 1 to 8 characters and, after one '.',
;           at most 3 - a '*' standing for none of them, and anything
;           after a '*' in its field not counted (6.22 does not show it);
;           "." and ".." and the empty parts of "C:\" pass.  EAX, ECX,
;           EDX, ESI used.
nf_is83:
        mov     al,[esi]
        or      al,al
        jz      n83_yes
        call    is_pathend
        jne     n83_part1
        inc     esi                     ; an empty part: nothing to look at
        jmp     short nf_is83
n83_part1:
        cmp     al,'.'                  ; "." or ".." standing alone
        jne     n83_name
        mov     edx,esi
        inc     edx
        cmp     byte ptr [edx],'.'
        jne     n83_dots
        inc     edx
n83_dots:
        mov     al,[edx]
        or      al,al
        jz      n83_dotok
        call    is_pathend
        jne     n83_no                  ; ".TXT": no name before the dot
n83_dotok:
        mov     esi,edx
        jmp     short nf_is83
n83_name:
        mov     edx,esi                 ; EDX = where the name starts
        mov     ecx,8
        call    n83_part
        jc      n83_no
        cmp     esi,edx
        je      n83_no                  ; no name before the dot
        cmp     byte ptr [esi],'.'
        jne     nf_is83                 ; at a separator or the end
        inc     esi                     ; past the '.'
        mov     ecx,3
        call    n83_part
        jc      n83_no
        cmp     byte ptr [esi],'.'      ; a second '.'
        jne     nf_is83
n83_no:
        stc
        ret
n83_yes:
        clc
        ret
; n83_part - ESI over one field (to a '.', a separator or the end); CF if
;            more than ECX characters stand before a '*' in it, or one of
;            them is a blank or + , ; = [ ], which no 8.3 name holds.
n83_part:
        mov     ah,0                    ; AH = 1 after a '*'
n83_lp:
        mov     al,[esi]
        or      al,al
        jz      n83_ok
        cmp     al,'.'
        je      n83_ok
        call    is_pathend
        je      n83_ok
        push    edi
        mov     edi,OFFSET n83_bad
n83_badlp:
        cmp     byte ptr [edi],0
        je      n83_good
        cmp     al,[edi]
        je      n83_badch
        inc     edi
        jmp     short n83_badlp
n83_badch:
        pop     edi
        jmp     short n83_long
n83_good:
        pop     edi
        inc     esi
        cmp     al,'*'
        jne     n83_char
        mov     ah,1
n83_char:
        or      ah,ah
        jnz     n83_lp
        jecxz   n83_long
        dec     ecx
        jmp     short n83_lp
n83_ok:
        clc
        ret
n83_long:
        stc
        ret

dir_unrecord:                           ; ESI -> the record
        pushad
        push    esi
        mov     edi,OFFSET find_data
        xor     eax,eax
        mov     ecx,318 / 2
        rep     stosw
        pop     esi
        mov     al,[esi+DR_ATTR]
        mov     [find_data],al
        mov     ax,[esi+DR_TIME]
        mov     word ptr [find_data+14h],ax
        mov     ax,[esi+DR_DATE]
        mov     word ptr [find_data+16h],ax
        mov     eax,[esi+DR_SIZE]
        mov     dword ptr [find_data+20h],eax
        push    esi
        lea     esi,[esi+DR_NAME]
        mov     edx,OFFSET find_data + 130h
        mov     ecx,13
        call    dir_cpn
        pop     esi
        lea     esi,[esi+DR_LONG]
        mov     edx,OFFSET find_data + 2Ch
        mov     ecx,132
        call    dir_cpn
        popad
        ret

;---------------------------------------------------------------------
; dir_sortidx - a Shell sort over the index, which moves four bytes a
;               step rather than a hundred and sixty.
;
; IT WAS AN INSERTION SORT, with a note that a directory is a few
; hundred entries.  Nothing holds one to that: 4,000 entries were four
; million comparisons, and DIRCMD=/O sends every listing this way.  The
; same loop with a step of GAP - half the count, then half that, down
; to one - does it in tens of thousands.  A Shell sort does not keep
; equal entries in the order they came, so dir_cmprec never calls two
; equal: its last word is which was read first.
;---------------------------------------------------------------------
dir_sortidx:
        pushad
        mov     eax,[dir_nfill]
        shr     eax,1
        mov     [dsi_gap],eax
dsi_gaplp:
        mov     ebx,[dsi_gap]           ; EBX = the entry being placed
        or      ebx,ebx
        jz      dsi_done
dsi_out:
        cmp     ebx,[dir_nfill]
        jae     dsi_nextgap
        mov     edi,[dir_idx]
        mov     ebp,[edi+ebx*4]         ; the record it points at
        mov     ecx,ebx
dsi_in:
        cmp     ecx,[dsi_gap]
        jb      dsi_put
        mov     eax,ecx
        sub     eax,[dsi_gap]
        mov     esi,[edi+eax*4]         ; the one a gap before it
        push    ecx
        push    eax
        mov     edx,ebp
        call    dir_cmprec              ; ESI against EDX
        pop     eax                     ; (the flags are dir_cmprec's)
        pop     ecx
        jle     dsi_put                 ; in place already
        mov     [edi+ecx*4],esi
        mov     ecx,eax
        jmp     short dsi_in
dsi_put:
        mov     [edi+ecx*4],ebp
        inc     ebx
        jmp     short dsi_out
dsi_nextgap:
        shr     dword ptr [dsi_gap],1
        jmp     short dsi_gaplp
dsi_done:
        popad
        ret

;---------------------------------------------------------------------
; dir_cmprec - compare the records at ESI and EDX by every key in
;              dir_keys until one of them says something.  Sets the
;              flags for a signed test: positive if ESI sorts after.
;---------------------------------------------------------------------
dir_cmprec:
        push    ebx
        push    ecx
        push    esi
        push    edi
        xor     ecx,ecx
dcr_key:
        cmp     ecx,[dir_nkey]
        jae     dcr_same
        push    ecx
        mov     ebx,ecx
        shl     ebx,1
        mov     al,[dir_keys+ebx]
        mov     ah,[dir_keys+ebx+1]     ; 1 = reversed
        call    dir_key1                ; -> EAX = -1, 0 or 1
        pop     ecx
        or      eax,eax
        jnz     dcr_out
        inc     ecx
        jmp     short dcr_key

; EVERY KEY AGREED, SO THE NAME DECIDES.  Without this the order of
; equal entries is whatever the directory happened to hold - /O:E puts
; three directories in front, all with no extension, and they come out
; in no order at all.  DOS breaks the same tie the same way, and it is
; also what makes a listing REPRODUCIBLE, which a sorted listing had
; better be.  The tie-break is never reversed: "-E" means backwards by
; extension, not backwards by everything.
dcr_same:
        mov     al,'N'
        xor     ah,ah
        call    dir_key1
        or      eax,eax
        jnz     dcr_out
        ; THE SAME NAME AS WELL: the one that was read first is first.
        ; The records are filled in the order they were read, at rising
        ; addresses, so the address says which.
        cmp     esi,edx
        je      dcr_out
        mov     eax,1
        ja      dcr_out
        mov     eax,-1
dcr_out:
        pop     edi
        pop     esi
        pop     ecx
        pop     ebx
        or      eax,eax                 ; the flags the caller tests
        ret

;---------------------------------------------------------------------
; dir_key1 - one key.  AL = its letter, AH = 1 if reversed.
;            ESI and EDX are the two records; EAX comes back -1, 0
;            or 1 for "ESI first", "no opinion", "EDX first".
;---------------------------------------------------------------------
dir_key1:
        push    ebx
        push    ecx
        push    esi
        push    edi
        mov     bl,ah                   ; the direction, kept
        cmp     al,'C'                  ; /OC: DOS 6 sorts by DoubleSpace's
        je      dk_equal                ; ratio, and nothing is compressed
        cmp     al,'G'
        je      dk_group
        cmp     al,'S'
        je      dk_size
        cmp     al,'D'
        je      dk_date
        cmp     al,'E'
        je      dk_ext
                                        ; 'N' and anything unknown
dk_name:
        lea     esi,[esi+DR_LONG]
        lea     edi,[edx+DR_LONG]
        call    dir_stricmp
        jmp     short dk_signed

dk_ext:
        lea     esi,[esi+DR_NAME]
        call    dir_extof
        push    esi
        lea     esi,[edx+DR_NAME]
        call    dir_extof
        mov     edi,esi
        pop     esi
        call    dir_stricmp
        jmp     short dk_signed

dk_size:
        mov     eax,[esi+DR_SIZE]
        cmp     eax,[edx+DR_SIZE]
        jb      dk_less
        ja      dk_more
        jmp     short dk_equal

dk_date:
        movzx   eax,word ptr [esi+DR_DATE]
        shl     eax,16
        mov     ax,word ptr [esi+DR_TIME]
        movzx   ecx,word ptr [edx+DR_DATE]
        shl     ecx,16
        mov     cx,word ptr [edx+DR_TIME]
        cmp     eax,ecx
        jb      dk_less
        ja      dk_more
        jmp     short dk_equal

; GROUPING IS NOT A SORT KEY LIKE THE OTHERS: it has two values and
; directories come first, which is the one order anybody wants.  A
; '-' in front of it puts the files first, because a key that cannot
; be reversed would be the only one in the list that could not.
dk_group:
        mov     al,[esi+DR_ATTR]
        and     al,ATTR_DIR
        mov     ah,[edx+DR_ATTR]
        and     ah,ATTR_DIR
        cmp     al,ah
        je      dk_equal
        or      al,al
        jnz     dk_less                 ; ESI is a directory: it goes first
        jmp     short dk_more

dk_signed:
        or      eax,eax
        js      dk_less
        jnz     dk_more
dk_equal:
        xor     eax,eax
        jmp     short dk_out
dk_less:
        mov     eax,-1
        jmp     short dk_rev
dk_more:
        mov     eax,1
dk_rev:
        or      bl,bl
        jz      dk_out
        neg     eax
dk_out:
        pop     edi
        pop     esi
        pop     ecx
        pop     ebx
        ret

; dir_extof - ESI -> an 8.3 name; leaves ESI on its extension, or on
;             the terminator when it has none.
dir_extof:
        push    eax
        cmp     byte ptr [esi],0
        je      de_out
        inc     esi                     ; A LEADING DOT IS NOT A SEPARATOR.
                                        ; "." and ".." are directory entries
                                        ; and DOS stores them with a blank
                                        ; extension; reading the second dot
                                        ; of ".." as one gave them an
                                        ; extension nothing else had and put
                                        ; them in the middle of a /O:E
                                        ; listing
de_lp:
        mov     al,[esi]
        or      al,al
        jz      de_out
        cmp     al,'.'
        je      de_dot
        inc     esi
        jmp     short de_lp
de_dot:
        inc     esi
de_out:
        pop     eax
        ret

; dir_stricmp - ESI against EDI, case-insensitively.  EAX comes back
;               negative, zero or positive the way strcmp does.
dir_stricmp:
        push    ebx
        push    ecx
dsc_lp2:
        movzx   eax,byte ptr [esi]
        movzx   ecx,byte ptr [edi]
        cmp     al,'a'
        jb      dsc_a
        cmp     al,'z'
        ja      dsc_a
        sub     al,32
dsc_a:
        cmp     cl,'a'
        jb      dsc_b
        cmp     cl,'z'
        ja      dsc_b
        sub     cl,32
dsc_b:
        cmp     al,cl
        jne     dsc_diff
        or      al,al
        jz      dsc_eq
        inc     esi
        inc     edi
        jmp     short dsc_lp2
dsc_diff:
        sub     eax,ecx
        pop     ecx
        pop     ebx
        ret
dsc_eq:
        xor     eax,eax
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; TYPE file
;=====================================================================
cmd_type:
        call    need_arg
        jc      ct_out
        push    esi
        mov     edx,esi
        mov     ax,3D00h
        int     21h
        pop     esi
        jc      ct_cant
        movzx   ebx,ax
        movzx   eax,ax                  ; for a ^C: see own_add
        call    own_open
        ; TO THE FIRST CTRL-Z AND NO FURTHER: the end of a text file.
        ; MS-DOS 6.22's TYPE stops there, on the screen and into a file
        ; alike - a ^Z in the middle, at the end, a file of nothing else,
        ; a line typed at TYPE CON (measured 2026-12-09) - and the ^Z
        ; itself is not written.
ct_lp:
        mov     ecx,COPYBUF_SIZE
        mov     edx,OFFSET copy_buf
        mov     ah,3Fh
        int     21h
        jc      ct_close
        or      eax,eax
        jz      ct_close
        mov     ecx,eax
        call    buf_zcut                ; CF: a Ctrl-Z, and the end
        pushfd
        jecxz   ct_wrote
        push    ebx
        mov     ebx,1                   ; stdout
        mov     edx,OFFSET copy_buf
        mov     ah,40h
        int     21h
        pop     ebx
ct_wrote:
        popfd
        jnc     ct_lp
ct_close:
        call    own_shut
ct_out:
        ret
ct_cant:
        call    fail_note               ; a network server that is gone
        jc      ct_out                  ; (59h 54): said, and that is all
        call    drv_bad                 ; "TYPE Q:X.TXT" on no drive Q:
        jnc     ct_nf
        mov     edx,OFFSET msg_baddrv
        call    eprint
        ret
ct_nf:
        call    say_nf                  ; "File not found - NAME", as
        ret                             ; MS-DOS 6.22's TYPE names it

;---------------------------------------------------------------------
; buf_zcut - ECX = bytes read into copy_buf.  A Ctrl-Z among them: ECX =
;            the bytes before the first one, and CF set (a text file ends
;            there).  None: ECX as it was, CF clear.  For TYPE and for
;            COPY /A.  Every other register kept.
;---------------------------------------------------------------------
buf_zcut:
        or      ecx,ecx                 ; (CF clear)
        jz      bz_out
        push    eax
        push    edi
        push    ecx
        mov     edi,OFFSET copy_buf
        mov     al,1Ah
        repne   scasb
        pop     ecx                     ; POP leaves scasb's flags alone
        jne     bz_none
        mov     ecx,edi
        sub     ecx,OFFSET copy_buf
        dec     ecx                     ; up to, not with, the Ctrl-Z
        pop     edi
        pop     eax
        stc
        ret
bz_none:
        pop     edi
        pop     eax
        clc
bz_out:
        ret

;---------------------------------------------------------------------
; drv_bad - CF set when the name at ESI starts with a drive letter and a
;           ':' and this machine has no such drive (4409h answers 0Fh, as
;           it does without touching a disk).  MS-DOS 6.22's COPY and
;           TYPE say "Invalid drive specification" then (measured
;           2026-12-08), where the open's own answer is only "path not
;           found".  Every register kept.
;---------------------------------------------------------------------
drv_bad:
        push    eax
        push    ebx
        push    edx
        cmp     byte ptr [esi+1],':'
        jne     dvb_ok
        mov     al,[esi]
        call    upcase
        sub     al,'A'
        cmp     al,26
        jae     dvb_ok                  ; no letter: not a drive
        inc     al
        mov     bl,al                   ; BL = the drive, 1 = A:
        mov     ax,4409h
        int     21h
        jnc     dvb_ok
        cmp     ax,ERR_BADDRIVE
        jne     dvb_ok
        stc
        jmp     short dvb_out
dvb_ok:
        clc
dvb_out:
        pop     edx
        pop     ebx
        pop     eax
        ret

;=====================================================================
; COPY source [+ source ...] [destination]
;
; The tail is cut into ITEMS at whitespace, and a '+' glues an item to
; the one before it - so "A + B", "A+ B", "A +B" and "A+B" are all the
; same request, which is how DOS read them.  What is left is a list of
; sources and, unless a '+' claimed it, a destination.
;
; The destination decides the shape of the whole operation.  If it is
; a PLACE - a directory, a bare drive, a root, or absent altogether (a
; '\' after any other directory is refused, as 6.22 refuses it) - then
; every source keeps its own name and lands there,
; which is the commonest COPY form there is and the one PM-DOS could
; not do before v0.21.  If it is a FILE, then there is one output and
; everything is concatenated into it, which is why "COPY *.TXT ALL"
; joins rather than overwrites: same rule, not a special case.
;
; "COPY A+B" with no destination appends B onto A.  The destination is
; the first source opened for APPEND and the copying starts at the
; second - doing it that way, rather than reading and writing one file
; at two positions, is what keeps it safe.
;
; A source that would be read into its own destination is skipped with
; a warning rather than growing forever.
;
; AS MS-DOS 6.22'S COPY DOES IT (measured 2026-12-08, CPA.BAT and CPB.BAT
; on the real thing; Windows 98's agrees where it was asked):
;
;   A DESTINATION WITH A WILDCARD IN IT IS A TEMPLATE: each source's own
;   name goes through it as REN's does (rw_newname), so "COPY SUB\*.TXT
;   X*.TXT" makes X1.TXT from S1.TXT and "COPY A.TXT *.BAK" makes A.BAK.
;   It is never a join unless a '+' asks for one, and then the one output
;   is named from the first source.  Until then the template was handed
;   to the create as a name: "Unable to create destination".
;
;   THE NAMES ARE LISTED as they are copied when the command has a
;   wildcard, a directory or a '+' among its sources, and THE COUNT IS OF
;   FILES MADE: a join is one, however many went into it.
;
;   A SOURCE THAT IS A DIRECTORY is every file in it.
;
;   A FILE THAT IS ITS OWN DESTINATION ends the COPY there, with the
;   count - unless it is the first of a join, when the rest are appended
;   to it ("COPY A+B A", "COPY ?.TXT A.TXT").  A later one of a join is
;   passed over with the message.
;
;   "COPY A B+C": the last name is the destination and the ones a '+'
;   joins to it in between are not read - A goes to C.
;
;   "COPY A+,," gives A today's date and time.
;
;   NOTHING WRITTEN IS NOTHING MADE: an empty source, NUL, or a join of
;   empty files makes no destination and is not counted (cp_shutdst).
;
;   A missing source is named ("File not found - X"), and the count line
;   comes after it, and after every other ending but a path or a drive
;   that is not there.
;=====================================================================
CP_MAXITEM      EQU     16

cmd_copy:
        mov     dword ptr [cp_count],0
        mov     dword ptr [cp_first],0
        mov     dword ptr [cp_dstptr],0
        mov     byte ptr [cp_append],0
        mov     byte ptr [cp_glued],0
        mov     byte ptr [cp_opened],0
        mov     byte ptr [cp_verify],0
        mov     byte ptr [cp_curmode],CPM_UNSET
        mov     byte ptr [cp_ztail],0
        mov     byte ptr [cp_list],0
        mov     byte ptr [cp_dwild],0
        mov     byte ptr [cp_comma],0
        mov     byte ptr [cp_touch],0
        mov     byte ptr [cp_nocount],0
        mov     byte ptr [cp_dopen],0
        mov     byte ptr [fn_net],0
        mov     dword ptr [copy_src],-1
        mov     dword ptr [copy_dst],-1

;--- whether to ask before overwriting --------------------------------
; MS-DOS 6.2's rule, three layers deep.  At the prompt COPY asks before
; it replaces a file; in a batch file it does not, because nobody may
; be there to answer and a batch file was written by someone who meant
; it.  COPYCMD=/Y or /-Y overrides that default everywhere, and /Y or
; /-Y on the command line overrides COPYCMD.  The command line is read
; last, in cp_parse, so it simply writes over what is decided here.
; "In a batch file" is as 6.22 has it, bat_like: a batch file or a /C
; command (measured 2026-12-24, SH61 m622OW2 PB0-PC4, m622OWKc PKC0,
; PKB0; AFTER-REVIEW item 61 SQ26).  "CMD /C COPY" asked until then.
        mov     byte ptr [cp_ovw],0     ; at the prompt: ask
        call    bat_like
        jnc     cyo_env
        mov     byte ptr [cp_ovw],1     ; in a batch file: do not
cyo_env:
        mov     esi,OFFSET env_copycmd
        call    env_find
        jc      cyo_done
cyo_scan:
        mov     al,[esi]
        or      al,al
        jz      cyo_done
        cmp     al,'/'
        jne     cyo_next
        mov     al,[esi+1]
        cmp     al,'-'
        jne     cyo_plus
        mov     al,[esi+2]
        call    upcase
        cmp     al,'Y'
        jne     cyo_next
        mov     byte ptr [cp_ovw],0     ; /-Y: ask, even in a batch file
        jmp     short cyo_next
cyo_plus:
        call    upcase
        cmp     al,'Y'
        jne     cyo_next
        mov     byte ptr [cp_ovw],1     ; /Y: never ask
cyo_next:
        inc     esi
        jmp     short cyo_scan
cyo_done:

        mov     esi,[arg_ptr]
        call    skip_blanks
        cmp     byte ptr [esi],0
        je      cp_usage
        call    cp_parse
        jc      cp_usage

;--- one item after the sources, and no more -------------------------
; After the first item and whatever '+' joins to it, ONE item may stand
; on its own: the destination.  A second is refused before anything is
; read or made, as MS-DOS 6.22 refuses it - "COPY A B C" and "COPY A+B
; C D" are both "Too many parameters" there, where taking the extra
; items as sources would write over the last one.  It is also what a
; quoted long name in a .BAT file comes to, where a quote is an
; ordinary character: COPY X "A B" is the three items X, "A and B".
        xor     ecx,ecx                 ; items no '+' joins, after the first
        mov     ebx,1
cp_unj:
        cmp     ebx,[cp_nitem]
        jae     cp_unjdone
        cmp     byte ptr [cp_glue+ebx],0
        jne     cp_unjnext
        inc     ecx
cp_unjnext:
        inc     ebx
        jmp     short cp_unj
cp_unjdone:
        cmp     ecx,1
        jbe     cp_destq
        mov     edx,OFFSET msg_manyparm
        call    eprint
        ret
cp_destq:

;--- a '+' with nothing after it --------------------------------------
; "COPY A+,," is the form that gives A the date and time of now (the
; commas stand for the sources and the destination that are not there);
; "COPY A+" alone is A onto itself, and refused as that.
        cmp     dword ptr [cp_nitem],1
        jne     cp_lastq
        cmp     byte ptr [cp_glued],0
        je      cp_lastq
        mov     al,[cp_comma]
        mov     [cp_touch],al
        mov     [cp_glued],al           ; no commas: no join either
cp_lastq:

;--- "COPY A B+C": the destination is the LAST name --------------------
; The item no '+' joins is where MS-DOS 6.22 and Windows 98 start the
; destination, and each name a '+' joins on after it takes its place:
; "COPY A B+C" copies A to C and reads neither B nor C, "COPY A+B C+D"
; joins A and B into D.  (This appended B and C onto A.)
        mov     ebx,1
cp_lastlp:
        cmp     ebx,[cp_nitem]
        jae     cp_lastdone
        cmp     byte ptr [cp_glue+ebx],0
        je      cp_lasthit
        inc     ebx
        jmp     short cp_lastlp
cp_lasthit:
        mov     eax,[cp_nitem]
        dec     eax
        cmp     ebx,eax
        jae     cp_lastdone             ; it is the last already
        mov     ecx,[cp_items+eax*4]
        mov     [cp_items+ebx*4],ecx
        mov     cl,[cp_mode+eax]
        mov     [cp_mode+ebx],cl
        inc     ebx
        mov     [cp_nitem],ebx
cp_lastdone:
        mov     al,[cp_glued]           ; a '+' anywhere: the names are
        mov     [cp_list],al            ; listed (cp_sayname)

;--- who is the destination? -----------------------------------------
        mov     ebx,[cp_nitem]
        cmp     ebx,1
        jbe     cp_nodest
        dec     ebx
        cmp     byte ptr [cp_glue+ebx],0
        jne     cp_nodest               ; a '+' claimed the last item
        mov     eax,[cp_items+ebx*4]
        mov     [cp_dstptr],eax
        mov     [cp_nitem],ebx
        mov     al,[cp_mode+ebx]        ; the destination's own /A or /B
        mov     [cp_dmode],al
        ; A '\' AFTER A DIRECTORY THAT IS NOT A ROOT is refused, as MS-DOS
        ; 6.22 and Windows 98 refuse "COPY A.TXT OUT\" (measured 2026-12-08,
        ; OUT there or not, \X\OUT\, C:OUT\, ..\, SUB\\, a pattern or a '+'
        ; before it, "Long Dir\" quoted): "Invalid directory", and no count.
        ; "\", "X:\" and "OUT\." are places.  Until then OUT\ was OUT.
        mov     esi,[cp_dstptr]
        call    cp_tailsep
        jnc     cp_havedest
        mov     edi,esi                 ; ('/' at the end is not this case:
cp_dsend:                               ; Windows 98 copies into OUT/, and
        cmp     byte ptr [edi+1],0      ; 6.22 calls it a switch)
        je      cp_dslast
        inc     edi
        jmp     short cp_dsend
cp_dslast:
        cmp     byte ptr [edi],'/'
        je      cp_havedest
        mov     edx,OFFSET msg_cdfail   ; "Invalid directory"
        call    eprint
        ret
cp_nodest:
        ; No destination is written, so no /A or /B stands after one: the
        ; output takes the one in force at the end of the line.  It was
        ; left unset, and a join's default - text - then ended "COPY /B
        ; A+B" and "COPY /B A+,," with a Ctrl-Z the /B had ruled out.
        mov     al,[cp_curmode]
        mov     [cp_dmode],al
        cmp     dword ptr [cp_nitem],1
        jbe     cp_havedest             ; one source, no destination:
                                        ; the current directory
        mov     eax,[cp_items]          ; "COPY A+B" - append onto A
        mov     [cp_dstptr],eax
        mov     byte ptr [cp_append],1
        mov     dword ptr [cp_first],1
cp_havedest:

;--- a place to put files, a template, or one file to make? -----------
        mov     byte ptr [cp_todir],0
        mov     esi,[cp_dstptr]
        or      esi,esi
        jz      cp_askplace
        call    drv_bad                 ; "COPY A.TXT Q:" on no drive Q:,
        jnc     cp_dstdrv               ; before anything is read (6.22)
        mov     edx,OFFSET msg_baddrv
        call    eprint
        ret
cp_dstdrv:
        call    has_wild                ; a template names no place, and a
        jnc     cp_askplace             ; find of it would answer with
        mov     byte ptr [cp_dwild],1   ; whatever it matched first
        jmp     short cp_notdir
cp_askplace:
        call    cp_isplace
        jc      cp_notdir
        mov     byte ptr [cp_todir],1
cp_notdir:
        ; One output file unless every source keeps its own name: in a
        ; place, or through a template.  A '+' asks for a join even
        ; then, and DOS named the result after the first source.
        mov     al,[cp_glued]
        cmp     byte ptr [cp_todir],0
        jne     cp_setcat
        cmp     byte ptr [cp_dwild],0
        jne     cp_setcat
        mov     al,1
cp_setcat:
        mov     [cp_concat],al

;--- what /A and /B mean when nobody said ----------------------------
; DOS's defaults, and they are not arbitrary.  A plain copy is BINARY:
; the point of it is that the file at the far end is the same file, and
; a byte that happens to be 1Ah is a byte.  A CONCATENATION is ASCII,
; because joining files is a text operation - it exists so that three
; text files become one, and a text file of that era ended at its
; first Ctrl-Z whatever came after.
;
; A PATTERN COPIED INTO ONE FILE IS A JOIN TOO, and text like any other:
; MS-DOS 6.22's "COPY ?.TXT J8" reads each file to its Ctrl-Z and ends
; J8 with one (measured 2026-12-08).  Only a '+' made it text here.
        cmp     byte ptr [cp_glued],0
        jne     cp_dtext
        cmp     byte ptr [cp_concat],0
        je      cp_dbin
        mov     esi,[cp_items]          ; (no '+': the one source item)
        call    has_wild
        jc      cp_dtext
cp_dbin:
        mov     al,CPM_BINARY
        jmp     short cp_dflt
cp_dtext:
        mov     al,CPM_ASCII
cp_dflt:
        mov     ah,al
        xor     ecx,ecx
cp_dlp:
        cmp     ecx,[cp_nitem]
        jae     cp_dend
        cmp     byte ptr [cp_mode+ecx],CPM_BINARY       ; /B typed for it
        sete    byte ptr [cp_xbin+ecx]                  ; (cp_file: a device)
        cmp     byte ptr [cp_mode+ecx],CPM_UNSET
        jne     cp_dnext
        mov     [cp_mode+ecx],al
cp_dnext:
        inc     ecx
        jmp     short cp_dlp
cp_dend:
        cmp     byte ptr [cp_dmode],CPM_UNSET
        jne     cp_dhave
        mov     [cp_dmode],ah
cp_dhave:

; /V turns VERIFY on for the length of the copy and puts it back
; afterwards, which is exactly what it has always meant - and which
; means something now that the kernel reads the flag.
        mov     ah,54h
        int     21h
        mov     [cp_oldvfy],al
        cmp     byte ptr [cp_verify],0
        je      cp_novfy
        mov     ax,2E01h
        int     21h
        mov     byte ptr [cp_vfyset],1  ; a ^C puts it back too (cmd_gohome)
cp_novfy:

;--- walk the sources ------------------------------------------------
        mov     ebx,[cp_first]
        or      ebx,ebx
        jz      cp_item
        mov     esi,[cp_items]          ; "COPY A+B": A is listed too,
        mov     edx,esi                 ; though it is only added to - when
        mov     ax,4300h                ; it is there (6.22 lists only B
        int     21h                     ; for "COPY NOA+B")
        jc      cp_item
        call    cp_sayname
cp_item:
        cmp     ebx,[cp_nitem]
        jae     cp_finish
        mov     esi,[cp_items+ebx*4]
        mov     al,[cp_mode+ebx]        ; this source's own reading of
        mov     [cp_srcmode],al         ; where its end is
        mov     al,[cp_xbin+ebx]
        mov     [cp_srcxb],al
        push    ebx
        call    cp_source
        pop     ebx
        jc      cp_stop
        inc     ebx
        jmp     short cp_item

; However the COPY ended, the count comes last - "0 file(s) copied" after
; a source that is not there (which cp_file or cp_source has named), an
; answer of No, a file that is its own destination or a destination
; that could not be made - as MS-DOS 6.22 ends each of them.  Only a path
; or a drive that is not there ends without it (cp_nocount), as there.
cp_stop:
cp_finish:
        call    cp_appq                 ; "COPY E+NOSUCH": E is still to judge
        call    cp_shut
        call    cp_vfyback
        cmp     byte ptr [cp_nocount],0
        jne     cp_reported
        mov     eax,[cp_count]
        call    pdec9
        mov     edx,OFFSET msg_copied
        call    print
cp_reported:
        ret

; VERIFY goes back to whatever it was, however the copy ended.  A /V
; that left the flag standing would make every write in the machine
; twice as slow until the next reboot, which is a thing nobody would
; connect to a COPY they typed an hour ago.
cp_vfyback:
        push    eax
        mov     byte ptr [cp_vfyset],0
        mov     al,[cp_oldvfy]
        and     al,1
        mov     ah,2Eh
        int     21h
        pop     eax
        ret

cp_usage:
        mov     edx,OFFSET msg_needarg
        call    eprint
        ret

;---------------------------------------------------------------------
; cp_parse - cut [arg_ptr] into cp_items / cp_glue / cp_nitem.
;            CF set if there is nothing to do.  Quoted items survive
;            whole in advanced mode, spaces and all.
;
; AN ITEM ENDS WHERE MS-DOS 6.22's COPY ENDS ONE (measured 2026-12-07):
; at a blank, a tab, ',', ';' or '=' ("COPY A.TXT,K8" copies A.TXT to
; K8), at a '+' or a switch, and at a ':' past its second character,
; which goes with it: "NUL:" is NUL and "FOO:" makes or reads FOO;
; "COPY S1:S2" copies S1 to S2; "FOO:BAR", "NUL:.TXT" and "K5::" are two
; items each, so "COPY A.TXT FOO:BAR" is "Too many parameters".  A ':'
; first is kept (":K6" is refused as a name), and the second
; character's is a drive's.  Until then an item ran to a blank or a '+',
; and a name ending in ':' was a place to copy into: NUL:A.TXT.
;---------------------------------------------------------------------
cp_parse:
        xor     ebx,ebx
        mov     byte ptr [cp_pend],0
cpp_next:
        mov     al,[esi]                ; past the delimiters
        call    is_dosdl
        jne     cpp_atitem
        inc     esi
        cmp     al,','                  ; a comma after a '+': "A+,,"
        jne     cpp_next                ; (cmd_copy)
        mov     al,[cp_pend]
        or      [cp_comma],al
        jmp     short cpp_next
cpp_atitem:
        mov     al,[esi]
        or      al,al
        jz      cpp_done
        cmp     al,'/'
        je      cpp_sw
        cmp     al,'+'
        jne     cpp_item
        mov     byte ptr [cp_pend],1    ; a '+' standing on its own
        mov     byte ptr [cp_glued],1
        inc     esi
        jmp     short cpp_next

; COPY'S SWITCHES ARE PARSED HERE AND NOT BY sw_scan, because two of
; the three are POSITIONAL and sw_scan's answer is a set.  "/A applies
; to the file it follows and to every file after it until another /A
; or /B" is a rule about WHERE the switch was written, and a bit in a
; mask has forgotten that by the time anybody reads it.
cpp_sw:
        cmp     byte ptr [esi+1],'-'    ; "/-Y", the one switch here with
        jne     cpp_swplain             ; a negative
        mov     al,[esi+2]
        call    upcase
        cmp     al,'Y'
        jne     cpp_item
        mov     byte ptr [cp_ovw],0
        add     esi,3
        jmp     short cpp_next
cpp_swplain:
        mov     al,[esi+1]
        call    upcase
        call    cpp_isswl
        jnc     cpp_item                ; not one of ours: a path, then
        call    cpp_apply
        add     esi,2
        jmp     short cpp_next

cpp_item:
        cmp     ebx,CP_MAXITEM
        jae     cpp_done
        cmp     byte ptr [adv_parse],AP_NT
        jne     cpp_bare
        cmp     al,'"'
        jne     cpp_bare
        inc     esi
        call    cpp_record
        inc     ebx
cpp_q:
        mov     al,[esi]
        or      al,al
        jz      cpp_done
        cmp     al,'"'
        je      cpp_qend
        inc     esi
        jmp     short cpp_q
cpp_qend:
        mov     byte ptr [esi],0
        inc     esi
        jmp     cpp_next
cpp_bare:
        call    cpp_record
        inc     ebx
        mov     byte ptr [cp_inq],0
cpp_scan:
        mov     al,[esi]
        or      al,al
        jz      cpp_done
        cmp     byte ptr [adv_parse],AP_W95
        jne     cpp_unq
        cmp     al,'"'                  ; a .BAT file: nothing inside a
        jne     cpp_qin                 ; quoted span ends the item, the
        xor     byte ptr [cp_inq],1     ; span may be anywhere in it, and
        jmp     short cpp_step          ; the quotes go at cpp_done
cpp_qin:
        cmp     byte ptr [cp_inq],0
        jne     cpp_step
cpp_unq:
        call    is_dosdl
        je      cpp_cut
        cmp     al,':'                  ; past the item's second character:
        jne     cpp_notcolon            ; the end of it (see above)
        mov     edx,esi
        sub     edx,[cp_items+ebx*4-4]
        cmp     edx,2
        jae     cpp_cut
cpp_notcolon:
        cmp     al,'+'
        je      cpp_plus
        cmp     al,'/'                  ; "FILE.TXT/B" is a real form, and
        jne     cpp_step                ; the only way to say which of two
        call    cpp_issw                ; joined files is which
        jc      cpp_swcut
cpp_step:
        inc     esi
        jmp     short cpp_scan
cpp_swcut:
        mov     byte ptr [esi],0        ; the name ends where the switch
        inc     esi                     ; begins, and the '/' is what ends
        mov     al,[esi]                ; it - so the letter is read from
        call    upcase                  ; where the '/' used to be plus one
        call    cpp_apply
        inc     esi
        jmp     cpp_next
cpp_plus:
        mov     byte ptr [esi],0        ; "A+B" - cut here and glue on
        inc     esi
        mov     byte ptr [cp_pend],1
        mov     byte ptr [cp_glued],1
        jmp     cpp_next
cpp_cut:
        mov     byte ptr [esi],0
        inc     esi
        jmp     cpp_next
cpp_done:
        mov     [cp_nitem],ebx
        cmp     byte ptr [adv_parse],AP_W95
        jne     cpp_bare_all
        push    ebx                     ; a .BAT file's items lose their
        push    esi                     ; quotes, now that they are cut
cpp_unquote:
        or      ebx,ebx
        jz      cpp_unquoted
        dec     ebx
        mov     esi,[cp_items+ebx*4]
        xor     al,al
        call    q_word
        jmp     short cpp_unquote
cpp_unquoted:
        pop     esi
        pop     ebx
cpp_bare_all:
        or      ebx,ebx
        jz      cpp_fail
        clc
        ret
cpp_fail:
        stc
        ret

cpp_record:
        mov     [cp_items+ebx*4],esi
        mov     al,[cp_pend]
        mov     [cp_glue+ebx],al
        mov     al,[cp_curmode]         ; whichever of /A and /B is in
        mov     [cp_mode+ebx],al        ; force where this item was written
        mov     byte ptr [cp_pend],0
        ret

;---------------------------------------------------------------------
; cpp_isswl - AL is an uppercased letter; CF set if it is one of
;             COPY's three.
;---------------------------------------------------------------------
cpp_isswl:
        cmp     al,'V'
        je      cis_yes
        cmp     al,'Y'
        je      cis_yes
        cmp     al,'A'
        je      cis_yes
        cmp     al,'B'
        je      cis_yes
        clc
        ret
cis_yes:
        stc
        ret

;---------------------------------------------------------------------
; cpp_issw - ESI -> a '/' inside a name.  CF set if what follows is
;            one of COPY's switches AND nothing but a delimiter comes
;            after it, which is what tells "FILE/B" from a path with
;            a forward slash in it.
;---------------------------------------------------------------------
cpp_issw:
        push    eax
        mov     al,[esi+1]
        call    upcase
        call    cpp_isswl
        jnc     cis_no
        mov     al,[esi+2]
        or      al,al
        jz      cis_ok
        cmp     al,' '
        je      cis_ok
        cmp     al,9
        je      cis_ok
        cmp     al,'+'
        je      cis_ok
        cmp     al,'/'
        je      cis_ok
cis_no:
        pop     eax
        clc
        ret
cis_ok:
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; cpp_apply - AL = V, A or B.  /V is about the whole copy; /A and /B
;             are about this point in the line and everything after
;             it - AND about the file just before it, which is the
;             half that makes them positional.
;---------------------------------------------------------------------
cpp_apply:
        cmp     al,'V'
        jne     cpa_y
        mov     byte ptr [cp_verify],1
        ret
cpa_y:
        cmp     al,'Y'                  ; /Y: replace without asking
        jne     cpa_ab
        mov     byte ptr [cp_ovw],1
        ret
cpa_ab:
        mov     ah,CPM_BINARY
        cmp     al,'B'
        je      cpa_set
        mov     ah,CPM_ASCII
cpa_set:
        mov     [cp_curmode],ah
        or      ebx,ebx
        jz      cpa_out
        mov     [cp_mode+ebx-1],ah
cpa_out:
        ret

;---------------------------------------------------------------------
; is_dotdir - CF clear if the last component of the path at ESI is
;             "." or "..", which are directories by name.  A find
;             cannot be asked about them: when one of them is the root
;             there is no entry to find, and the answer is "not found".
;---------------------------------------------------------------------
is_dotdir:
        push    eax
        push    edi
        mov     edi,esi
idd_end:
        cmp     byte ptr [edi],0
        je      idd_back
        inc     edi
        jmp     short idd_end
idd_back:                               ; EDI -> the NUL; back up to
        cmp     edi,esi                 ; the start of the last part
        je      idd_have
        mov     al,[edi-1]
        cmp     al,'\'
        je      idd_have
        cmp     al,':'
        je      idd_have
        dec     edi
        jmp     short idd_back
idd_have:
        cmp     byte ptr [edi],'.'
        jne     idd_no
        cmp     byte ptr [edi+1],0
        je      idd_yes                 ; "."
        cmp     byte ptr [edi+1],'.'
        jne     idd_no
        cmp     byte ptr [edi+2],0
        je      idd_yes                 ; ".."
idd_no:
        stc
        jmp     short idd_out
idd_yes:
        clc
idd_out:
        pop     edi
        pop     eax
        ret

;---------------------------------------------------------------------
; cp_isplace - CF clear if the destination names somewhere to put
;              files rather than a file to make: absent, a bare drive,
;              a trailing backslash, or an existing directory.
;---------------------------------------------------------------------
cp_isplace:
        push    esi
        push    edi
        mov     esi,[cp_dstptr]
        or      esi,esi
        jz      cpi_yes                 ; absent = the current directory
        mov     edi,esi
cpi_end:
        cmp     byte ptr [edi],0
        je      cpi_last
        inc     edi
        jmp     short cpi_end
cpi_last:
        cmp     edi,esi
        je      cpi_yes                 ; empty text, same thing
        dec     edi
        cmp     byte ptr [edi],'\'
        je      cpi_yes
        cmp     byte ptr [edi],':'      ; "X:" is a drive; a ':' further on
        jne     cpi_notdrv              ; ended the item (cp_parse)
        mov     eax,edi
        sub     eax,esi
        cmp     eax,1
        je      cpi_yes
cpi_notdrv:
        call    is_dotdir               ; "." and ".." need no asking,
        jnc     cpi_yes                 ; and the find cannot answer
                                        ; when one of them is the root

        mov     edx,esi                 ; ask the filesystem
        mov     ecx,ATTR_DIR
        call    xfind_first
        jc      cpi_no
        mov     bx,ax
        call    xfind_close
        test    byte ptr [find_data],ATTR_DIR
        jz      cpi_no
cpi_yes:
        pop     edi
        pop     esi
        clc
        ret
cpi_no:
        pop     edi
        pop     esi
        stc
        ret

;---------------------------------------------------------------------
; cp_source - ESI -> one source item.  A wildcard is walked; anything
;             else is copied as it stands.  CF set = give up entirely
;             (out of space, or the destination will not open).
;---------------------------------------------------------------------
cp_source:
        mov     byte ptr [cp_iswild],0
        call    drv_bad                 ; no such drive, or a '\' on the end
        jc      cps_baddrv              ; of a directory ("COPY SUB\ OUT"):
        call    cp_tailsep              ; MS-DOS 6.22 ends the COPY there,
        jc      cps_nopath              ; with no count (measured 12-08)
        call    has_wild
        jc      cps_wild

        ; A DIRECTORY NAMED AS A SOURCE IS EVERY FILE IN IT: "COPY SUB
        ; OUT" is "COPY SUB\*.* OUT", as MS-DOS 6.22 reads it, and so are
        ; ".", ".." and a bare "X:".  (This said "File not found".)
        call    cp_isdirsrc
        jc      cp_plain
        push    esi
        mov     ebx,OFFSET cp_srcbuf
        mov     edi,ebx
        mov     edx,OFFSET cp_srcbuf + SPATH_MAX
        call    path_cat
        jc      cps_dirpop
        call    path_sep
        jc      cps_dirpop
        mov     esi,OFFSET lit_allfiles
        call    path_cat
cps_dirpop:
        pop     esi
        jc      cps_dirlong
        mov     esi,OFFSET cp_srcbuf

cps_wild:
        mov     byte ptr [cp_iswild],1
        mov     byte ptr [cp_list],1    ; each file is named as it is copied
        push    esi                     ; remember the pattern's own
        call    cp_srcdir               ; directory - the find only
        pop     esi                     ; ever answers with bare names
        jc      cps_dirlong
        push    esi
        mov     edx,esi
        xor     ecx,ecx                 ; ordinary files, no directories
        call    xfind_first
        pop     esi
        jc      cps_nomatch
        mov     [cp_hdl],ax
cps_lp:
        mov     esi,OFFSET find_data + 2Ch
        call    cp_fullsrc              ; cp_srcbuf = directory + name
        jc      cps_long
        mov     esi,OFFSET cp_srcbuf
        call    cp_file
        jc      cps_stop
cps_more:
        mov     bx,[cp_hdl]
        call    xfind_next
        jnc     cps_lp
        mov     bx,[cp_hdl]
        call    xfind_close
        clc
        ret
cps_nomatch:
        call    fail_note               ; a network server that is gone
        jc      cps_noted               ; (59h 54): said, not "not found"
        cmp     ax,ERR_NOPATH           ; "COPY NODIR\*.TXT X"
        je      cps_nopath
        cmp     byte ptr [cp_glued],0   ; one of a '+' join is passed over
        jne     cps_quiet               ; without a word, as in 6.22
        call    say_nf                  ; "File not found - ????????.NON"
cps_quiet:
        clc
        ret
cps_noted:                              ; fail_note had its say: after a Fail
        cmp     byte ptr [fn_net],0     ; the COPY goes on, as 6.22's does;
        je      cps_quiet               ; a server that is gone ends it with
        mov     byte ptr [cp_nocount],1 ; no count, as 6.22's "Extended Error
        stc                             ; 54" does (measured 2026-12-08)
        ret
cps_nopath:
        mov     edx,OFFSET msg_pathnf
        jmp     short cps_noplace
cps_baddrv:
        mov     edx,OFFSET msg_baddrv
cps_noplace:
        call    eprint
        mov     byte ptr [cp_nocount],1
        stc
        ret
cps_long:
        mov     esi,OFFSET find_data + 2Ch      ; this one is skipped
        call    say_toolong
        jmp     short cps_more
cps_dirlong:
        call    say_toolong             ; the whole item is
        clc
        ret
cps_stop:
        mov     bx,[cp_hdl]
        call    xfind_close
        stc
        ret

cp_plain:
        call    cp_file
        ret

;---------------------------------------------------------------------
; cp_tailsep - CF set when the source item at ESI ends in a '\' (or '/')
;              that is not a root's own: "SUB\" or "..\SUB\", which
;              MS-DOS 6.22's COPY answers "Path not found" (measured
;              2026-12-08) - but not "\" or "X:\".  Every register kept.
;---------------------------------------------------------------------
cp_tailsep:
        push    eax
        push    edi
        mov     edi,esi
cts_end:
        cmp     byte ptr [edi],0
        je      cts_at
        inc     edi
        jmp     short cts_end
cts_at:
        mov     eax,edi
        sub     eax,esi                 ; EAX = the length
        jz      cts_no
        mov     al,[edi-1]
        cmp     al,'\'
        je      cts_sep
        cmp     al,'/'
        jne     cts_no
cts_sep:
        mov     eax,edi
        sub     eax,esi
        cmp     eax,1
        je      cts_no                  ; "\"
        cmp     eax,3
        jne     cts_yes
        cmp     byte ptr [esi+1],':'
        je      cts_no                  ; "X:\"
cts_yes:
        stc
        jmp     short cts_out
cts_no:
        clc
cts_out:
        pop     edi
        pop     eax
        ret

;---------------------------------------------------------------------
; cp_isdirsrc - CF clear if the source item at ESI (no wildcards in it)
;               names a directory: ".", "..", a bare "X:", or what 4300h
;               says is one.  ESI kept.
;---------------------------------------------------------------------
cp_isdirsrc:
        push    eax
        push    ecx
        push    edx
        call    is_dotdir
        jnc     cid_out
        cmp     byte ptr [esi+1],':'    ; (an item is never empty)
        jne     cid_ask
        cmp     byte ptr [esi+2],0
        je      cid_out                 ; CF is clear
cid_ask:
        push    esi
        mov     edx,esi
        mov     ax,4300h
        int     21h
        pop     esi
        jc      cid_out
        test    cl,ATTR_DIR
        jnz     cid_out                 ; TEST clears CF
        stc
cid_out:
        pop     edx
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; cp_sayname - the name at ESI on a line of its own, when this COPY lists
;              what it copies (cp_list): a wildcard, a directory or a '+'
;              among its sources.  Every register kept.
;---------------------------------------------------------------------
cp_sayname:
        cmp     byte ptr [cp_list],0
        je      csn_out
        call    print_asciiz
        call    put_crlf
csn_out:
        ret

;---------------------------------------------------------------------
; cp_stampnow - the file on handle EBX is given the date and time of
;               now (5701h): "COPY A+,,".  Every register kept.
;---------------------------------------------------------------------
cp_stampnow:
        pushad
        mov     ah,2Ah                  ; CX = year, DH = month, DL = day
        int     21h
        movzx   esi,cx
        sub     esi,1980
        shl     esi,9
        movzx   eax,dh
        shl     eax,5
        or      esi,eax
        movzx   eax,dl
        or      esi,eax                 ; SI = the date
        mov     ah,2Ch                  ; CH = hour, CL = minute, DH = second
        int     21h
        movzx   eax,ch
        shl     eax,11
        movzx   edi,cl
        shl     edi,5
        or      eax,edi
        movzx   edi,dh
        shr     edi,1
        or      eax,edi
        mov     ecx,eax                 ; CX = the time
        mov     edx,esi
        mov     ebx,[esp+16]            ; (pushad's EBX)
        mov     ax,5701h
        int     21h
        popad
        ret

;---------------------------------------------------------------------
; cp_srcdir - ESI -> a path; cp_dirbuf gets everything up to and
;             including its last '\', '/' or ':' (empty if it has none).
;             CF, and cp_dirbuf empty, if that part is too long for it.
;             ('/' is the kernel's separator as much as '\' is: REN
;             SUB/A.TXT B.TXT renames inside SUB, and FOR's SUB/*.TXT
;             hands over SUB/S1.TXT.)
;---------------------------------------------------------------------
cp_srcdir:
        push    eax
        push    ecx
        push    edx
        push    esi
        push    edi
        mov     edi,OFFSET cp_dirbuf
        mov     byte ptr [edi],0
        xor     edx,edx                 ; EDX = length to keep
        xor     ecx,ecx
csd_scan:
        mov     al,[esi+ecx]
        or      al,al
        jz      csd_have
        inc     ecx
        call    is_pathend
        jne     csd_scan
csd_mark:
        mov     edx,ecx
        jmp     short csd_scan
csd_have:
        cmp     edx,SPATH_MAX           ; the NUL needs a byte too
        jae     csd_long
        xor     ecx,ecx
csd_cp:
        cmp     ecx,edx
        jae     csd_end
        mov     al,[esi+ecx]
        mov     [edi+ecx],al
        inc     ecx
        jmp     short csd_cp
csd_end:
        mov     byte ptr [edi+ecx],0
        clc
csd_out:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     eax
        ret
csd_long:
        stc
        jmp     short csd_out

;---------------------------------------------------------------------
; cp_fullsrc - cp_srcbuf = cp_dirbuf + the name at ESI.  CF if the two
;              together are too long to be a path.
;---------------------------------------------------------------------
cp_fullsrc:
        push    edx
        push    esi
        push    edi
        mov     edi,OFFSET cp_srcbuf
        mov     edx,OFFSET cp_srcbuf + SPATH_MAX
        push    esi
        mov     esi,OFFSET cp_dirbuf
        call    path_cat
        pop     esi
        jc      cpf_out
        call    path_cat
cpf_out:
        pop     edi
        pop     esi
        pop     edx
        ret

;---------------------------------------------------------------------
; cp_basename - ESI -> a path; returns ESI -> the part after its last
;               '\', '/' or ':'.
; is_pathend  - ZF set when AL is '\', '/' or ':', the characters a
;               directory or a drive ends at.  Every register kept.
;---------------------------------------------------------------------
is_pathend:
        cmp     al,'\'
        je      ipe_out
        cmp     al,'/'
        je      ipe_out
        cmp     al,':'
ipe_out:
        ret

cp_basename:
        push    eax
        push    ecx
        mov     ecx,esi
cpb_lp:
        mov     al,[esi]
        or      al,al
        jz      cpb_done
        inc     esi
        call    is_pathend
        jne     cpb_lp
cpb_mark:
        mov     ecx,esi
        jmp     short cpb_lp
cpb_done:
        mov     esi,ecx
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; cp_makedst - cp_dest = where the file at ESI is to go.  The
;              destination as typed; or the destination directory with
;              the source's own name on the end; or, when the destination
;              is a template (cp_dwild), its directory part with the
;              source's name put through it (rw_newname, REN's).  CF if
;              that is too long to be a path.
;---------------------------------------------------------------------
cp_makedst:
        push    ebx
        push    edx
        push    esi
        push    edi
        mov     ebx,OFFSET cp_dest
        mov     edi,ebx
        mov     edx,OFFSET cp_dest + SPATH_MAX
        cmp     byte ptr [cp_todir],0
        jne     cpm_dir
        cmp     byte ptr [cp_dwild],0
        jne     cpm_tpl

        mov     esi,[cp_dstptr]         ; a file, named outright
        call    path_cat
        jmp     short cpm_out

cpm_tpl:
        push    ecx
        push    esi
        mov     esi,[cp_dstptr]
        call    cp_basename             ; ESI -> the template itself
        mov     [rw_tpl],esi
        mov     ecx,esi
        mov     esi,[cp_dstptr]
        sub     ecx,esi                 ; what stands before it
        cmp     ecx,SPATH_MAX - 1
        cmc                             ; CF when that alone is too long
        jc      cpm_tplpop
        rep     movsb
        mov     byte ptr [edi],0
        mov     esi,[esp]               ; the source...
        call    cp_basename             ; ...its own name...
        call    rw_newname              ; ...through the template
        mov     esi,OFFSET rw_nbuf
        call    path_cat
cpm_tplpop:
        pop     esi
        pop     ecx
        jmp     short cpm_out

cpm_dir:
        push    esi
        mov     esi,[cp_dstptr]
        or      esi,esi
        jz      cpm_nodir               ; the current directory
        call    path_cat
        jc      cpm_popout
        call    path_sep                ; one separator, never two
        jc      cpm_popout
cpm_nodir:
        pop     esi
        call    cp_basename
        call    path_cat
cpm_out:
        pop     edi
        pop     esi
        pop     edx
        pop     ebx
        ret
cpm_popout:
        pop     esi
        jmp     short cpm_out

;---------------------------------------------------------------------
; cp_samefile - CF clear if the path at ESI and cp_dest name the same
;               file: their full names (true_name, the 8.3 form) are
;               the same, ignoring case.  So ".\A.TXT", "C:A.TXT",
;               "C:\DIR\..\A.TXT" and A.TXT's long name all count as
;               A.TXT, and so does a wildcard that has just matched the
;               file it is being concatenated into.  When the kernel will
;               name neither, the two are compared as typed.
;
; THE COMPARE WAS ONLY EVER AS TYPED, letter for letter, which caught
; COPY A A and nothing else: "COPY A.TXT .\A.TXT" made the destination
; - truncating A.TXT - while A.TXT was open as the source.  The content
; survived the test only because the clusters the create had just freed
; were read back before anything took them.  MS-DOS 6.22 refuses every
; one of these forms (measured 2026-12-07): "File cannot be copied onto
; itself", and "0 file(s) copied".
;---------------------------------------------------------------------
cp_samefile:
        push    eax
        push    ecx
        push    esi
        push    edi
        mov     edi,OFFSET cp_tsrc
        mov     cl,1                    ; the 8.3 form: one spelling a file
        call    true_name
        jc      cps_typed
        mov     esi,OFFSET cp_dest
        mov     edi,OFFSET cp_tdst
        mov     cl,1
        call    true_name
        jc      cps_typed
        mov     esi,OFFSET cp_tsrc      ; EDI = cp_tdst
        jmp     short cps_cmp
cps_typed:
        mov     esi,[esp+4]             ; the source as it came in...
        mov     edi,OFFSET cp_dest      ; ...and the destination as typed
cps_cmp:
        mov     al,[esi]
        mov     ah,[edi]
        call    upcase
        xchg    al,ah
        call    upcase
        cmp     al,ah
        jne     cps_differ
        or      al,al
        jz      cps_same
        inc     esi
        inc     edi
        jmp     short cps_cmp
cps_same:
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        clc
        ret
cps_differ:
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; true_name - the path at ESI, fully qualified, into the SPATH_MAX bytes
;             at EDI: 21h/7160h in the form CL asks for (0 canonical, 1
;             the 8.3 form, 2 the long form), or, when the long-name
;             calls are not there (7100h: LFN=OFF), the classic 60h,
;             which answers in 8.3 names anyway.  CF when neither will
;             say.  EAX and ECX are used; ESI and EDI are kept.
;             COPY's same-file test and DIR's split of a pattern ask it.
;---------------------------------------------------------------------
true_name:
        push    esi
        push    edi
        movzx   ecx,cl                  ; CH = 0
        mov     ax,7160h
        int     21h
        jnc     tn_out
        cmp     ax,7100h
        jne     tn_fail
        mov     esi,[esp+4]             ; (the kernel may have moved them)
        mov     edi,[esp]
        mov     ah,60h
        int     21h
tn_out:
        pop     edi                     ; POP keeps the flags
        pop     esi
        ret
tn_fail:
        stc
        jmp     short tn_out

;---------------------------------------------------------------------
; true_pat - true_name for a path whose last component may be a pattern
;            or a name that is not there yet.  7160h's CL = 1 and 2 name
;            only what is there - 2 for a wildcard, 3 for a name that is
;            not, as Windows 98's do (measured 2026-12-07) - so when the
;            whole will not be named, the directory part is ("." on the
;            end of it), and the last component goes back on as typed:
;            what 7160h itself answered until then.  ESI, EDI and CL as
;            true_name; CF when even the directory will not be named.
;            DIR's split of a pattern and its "Directory of" ask it.
;---------------------------------------------------------------------
true_pat:
        mov     [tp_form],cl
        push    ecx
        call    true_name
        pop     ecx
        jnc     tpa_ret
        pushad
        xor     ebx,ebx                 ; EBX = just past the last \ / :
        xor     edx,edx
tpa_scan:
        mov     al,[esi+edx]
        or      al,al
        jz      tpa_split
        inc     edx
        cmp     al,'\'
        je      tpa_mark
        cmp     al,'/'
        je      tpa_mark
        cmp     al,':'
        jne     tpa_scan
tpa_mark:
        mov     ebx,edx
        jmp     short tpa_scan
tpa_split:
        cmp     ebx,SPATH_MAX - 2       ; the directory part and a "."
        jae     tpa_fail
        push    esi
        push    edi
        mov     ecx,ebx
        mov     edi,OFFSET tp_dir
        rep     movsb
        mov     word ptr [edi],'.'      ; "." and the NUL
        pop     edi
        pop     esi
        push    esi
        mov     esi,OFFSET tp_dir
        mov     cl,[tp_form]
        call    true_name               ; into the caller's EDI
        pop     esi
        jc      tpa_fail
        xor     ecx,ecx                 ; ECX = its length
tpa_end:
        cmp     byte ptr [edi+ecx],0
        je      tpa_atend
        inc     ecx
        jmp     short tpa_end
tpa_atend:
        add     edi,ecx
        cmp     byte ptr [edi-1],'\'    ; "C:\" has its separator
        je      tpa_tail
        mov     byte ptr [edi],'\'
        inc     edi
        inc     ecx
tpa_tail:
        add     esi,ebx                 ; the last component, as typed
tpa_cp:
        cmp     ecx,SPATH_MAX - 1
        jae     tpa_fail
        lodsb
        stosb
        inc     ecx
        or      al,al
        jnz     tpa_cp
        popad
        clc
tpa_ret:
        ret
tpa_fail:
        popad
        stc
        ret

;---------------------------------------------------------------------
; colon_cut - the ASCIIZ name at ESI as MS-DOS 6.22's DEL and REN read a
;             name (measured 2026-12-07): ':'s in front of it are dropped
;             (":D7" is D7), and it ends at a ':' past the drive's own,
;             whatever follows ("DEL FOO:" is FOO, "D1::" D1, "D3:X" D3,
;             "D5:.TXT" D5; "REN R3:X R4" renames R3).  A bare "X:" is
;             still a drive.  In place; every register kept.  (COPY's
;             items end at such a ':' in cp_parse, and a redirection's
;             name loses one in rdp_name, REDIR.INC.)
;---------------------------------------------------------------------
colon_cut:
        push    eax
        push    esi
        push    edi
        mov     edi,esi
cct_lead:
        cmp     byte ptr [esi],':'
        jne     cct_move
        inc     esi
        jmp     short cct_lead
cct_move:
        mov     al,[esi]                ; the text back over them, and cut
        or      al,al                   ; at a ':' past its second byte
        jz      cct_end
        cmp     al,':'
        jne     cct_keep
        mov     eax,edi
        sub     eax,[esp+4]             ; (the start: ESI as pushed)
        cmp     eax,2
        jae     cct_end
        mov     al,':'
cct_keep:
        mov     [edi],al
        inc     esi
        inc     edi
        jmp     short cct_move
cct_end:
        mov     byte ptr [edi],0
        pop     edi
        pop     esi
        pop     eax
        ret

;---------------------------------------------------------------------
; cp_file - copy the one file named at ESI.  CF set = abandon the
;           whole command; a source that simply will not open is
;           reported and stepped over.
;---------------------------------------------------------------------
cp_file:
        cmp     byte ptr [cp_opened],0
        jne     cpx_chosen              ; the output is open, and named
        call    cp_makedst
        jc      cpx_dstlong
cpx_chosen:
        mov     [cp_srcp],esi           ; for cpx_rerr
        push    esi
        mov     edx,esi
        mov     ax,3D00h                ; the source
        int     21h
        pop     esi
        jc      cpx_nosrc
        movzx   eax,ax
        mov     [copy_src],eax
        mov     cl,OWN_FILE             ; for a ^C: see own_add
        call    own_add
        call    cp_sayname              ; it is there: listed (cp_list)

        ; A DEVICE AS THE SOURCE IS READ AS TEXT, to its Ctrl-Z, and /B
        ; typed for one is refused, as MS-DOS 6.22 and Windows 98 refuse
        ; "COPY /B NUL X" (measured 2026-12-08) - a binary read of CON
        ; would never end.  Until then a device was read as the switches
        ; said, binary when nothing did.
        push    edx
        mov     ebx,eax
        mov     ax,4400h
        int     21h
        jc      cpx_notdev
        test    dl,80h
        jz      cpx_notdev
        cmp     byte ptr [cp_srcxb],0
        jne     cpx_binread
        mov     byte ptr [cp_srcmode],CPM_ASCII
cpx_notdev:
        pop     edx

        call    cp_samefile
        jc      cpx_go
        ; READING INTO OUR OWN OUTPUT.  Four cases, MS-DOS 6.22's:
        call    cp_shutsrc
        mov     edx,OFFSET msg_self
        cmp     byte ptr [cp_concat],0
        je      cpx_selfend             ; file by file: the COPY ends here
        cmp     byte ptr [cp_opened],0
        mov     edx,OFFSET msg_lost     ; a later one of a join: what was in
        jne     cpx_selfsay             ; it is gone, and it is passed over
        mov     edx,OFFSET msg_self
        mov     al,[cp_glued]
        or      al,[cp_iswild]
        jz      cpx_selfsay             ; "COPY A A": refused, "0 file(s)"
        ; the first of a join: the others are appended to it, as "COPY
        ; A+B" appends ("COPY A+B A", "COPY ?.TXT A.TXT" - which made A
        ; anew and lost what was in it)
        mov     byte ptr [cp_append],1
        call    cp_opendst
        jc      cpx_nodst
        mov     byte ptr [cp_opened],1
        cmp     byte ptr [cp_touch],0
        je      cpx_keep
        cmp     dword ptr [cp_wrote],0  ; an empty A: nothing copied, and A
        je      cpx_keep                ; deleted at the close (below)
        mov     ebx,[copy_dst]          ; "COPY A+,,": dated now, and that
        call    cp_stampnow             ; is one file copied
        inc     dword ptr [cp_count]
        clc
        ret
        ; ("COPY E+,," on an EMPTY E: 6.22 and Windows 98 list E, say "0
        ; file(s) copied" and DELETE E (measured 2026-12-08); the owner's
        ; word was to match them, and cp_shutdst does.)
cpx_selfend:
        call    eprint
        stc
        ret
cpx_selfsay:
        call    eprint
        clc
        ret

cpx_go:
        ; THE SOURCE'S DATE, which the copy is given at its close
        ; (cp_shutdst) unless the copy is not the same file: joined, or
        ; read or written as text - MS-DOS's rule (DOS4SRC cmd\command\
        ; copy.asm, Inexact).  Until 2026-11-26 every copy was dated when
        ; it was made.  A device has no date, and 5700h says so.
        mov     ebx,[copy_src]
        mov     ax,5700h
        int     21h
        setnc   byte ptr [cp_sdated]
        mov     [cp_stime],cx
        mov     [cp_sdate],dx
        cmp     byte ptr [cp_opened],0  ; one output, opened once
        je      cpx_first
        mov     byte ptr [cp_inexact],1 ; a second source joins it
        jmp     short cpx_srcmode
cpx_first:
        call    cp_mayover              ; "Overwrite ... (Yes/No/All)?"
        jc      cpx_declined
        call    cp_opendst              ; (which starts cp_inexact over)
        jc      cpx_nodst
        mov     byte ptr [cp_opened],1
cpx_srcmode:
        cmp     byte ptr [cp_srcmode],CPM_ASCII
        jne     cpx_pump
        mov     byte ptr [cp_inexact],1 ; read up to its Ctrl-Z

cpx_pump:
        mov     ebx,[copy_src]
        mov     ecx,COPYBUF_SIZE
        mov     edx,OFFSET copy_buf
        mov     ah,3Fh
        int     21h
        jc      cpx_rerr
        or      eax,eax
        jz      cpx_done
        mov     ecx,eax

        ; /A: A CTRL-Z ENDS THE FILE, and does not travel.  This is
        ; what "ASCII" meant when it was written on a switch: a text
        ; file of the CP/M line ends at the first 1Ah because its
        ; length was only ever known to the nearest 128 bytes, and
        ; COPY has honoured that ever since.  A binary copy sees the
        ; same byte as a byte, which is why the two modes exist.
        cmp     byte ptr [cp_srcmode],CPM_ASCII
        jne     cpx_write
        call    buf_zcut
        jnc     cpx_write
        mov     byte ptr [cp_ztail],1   ; ...and the Ctrl-Z itself stays
                                        ; behind
cpx_write:
        or      ecx,ecx
        jz      cpx_chkz
        mov     ebx,[copy_dst]
        mov     ah,40h
        int     21h
        jc      cpx_werr
        add     [cp_wrote],eax          ; (cp_shutdst: something was written)
        cmp     eax,ecx
        jb      cpx_full
cpx_chkz:
        cmp     byte ptr [cp_ztail],0
        jne     cpx_done
        jmp     short cpx_pump

cpx_done:
        mov     byte ptr [cp_ztail],0
        call    cp_shutsrc
        cmp     byte ptr [cp_concat],0
        jne     cpx_joined
        cmp     dword ptr [cp_wrote],0  ; an empty file is not a copy: not
        je      cpx_nocopy              ; counted, and not kept (cp_shutdst)
        inc     dword ptr [cp_count]
cpx_nocopy:
        call    cp_shutdst
        clc
        ret
cpx_joined:
        cmp     dword ptr [cp_wrote],0  ; a join is one file, whatever went
        je      cpx_keep                ; into it - once something has; the
        mov     dword ptr [cp_count],1  ; output stays open for the next
cpx_keep:                               ; source
        clc
        ret

cpx_nosrc:
        call    fail_note               ; a network server that is gone
        jc      cps_noted               ; (59h 54): said, not "not found"
        cmp     ax,ERR_NOPATH           ; "COPY NODIR\X.TXT Y": "Path not
        je      cps_nopath              ; found", the end, no count (6.22)
        cmp     byte ptr [cp_glued],0   ; one of a '+' join: passed over
        jne     cpx_quiet               ; without a word, as in 6.22
        call    say_nf                  ; "File not found - NAME"
cpx_quiet:
        clc                             ; one bad name is not the end
        ret
cpx_dstlong:
        call    say_toolong             ; no name it could be written
        clc                             ; under: skipped, like a bad one
        ret
cpx_binread:
        pop     edx
        call    cp_shutsrc              ; the COPY ends there, with its
        mov     edx,OFFSET msg_binread  ; count, as 6.22's does
        call    eprint
        stc
        ret
cpx_declined:
        ; NO.  File by file, this one is skipped and the rest go on.  A
        ; JOIN has one output, and No is about that output: the COPY ends
        ; here, before anything is written, and the count is the one any
        ; other declined overwrite gives ("0 file(s) copied").  Until
        ; 2026-12-13 a join went on to its next source: "COPY A+B B"
        ; answered N then met B as the first file of the join, appended
        ; to it, put a Ctrl-Z on its end and counted one file copied, and
        ; "COPY *.TXT ALL.TXT" asked again for each file.
        call    cp_shutsrc
        cmp     byte ptr [cp_concat],0
        jne     cpx_decljoin
        clc
        ret
cpx_decljoin:
        stc
        ret

;---------------------------------------------------------------------
; cp_mayover - is it all right to replace cp_dest?  CF if the answer
;              was No.
;
; Asked only when there is something to replace - an existing FILE -
; and only once per destination, which for a concatenation is before
; its first source.  "COPY A+B" is exempt: writing onto A is the whole
; of what it was asked to do.  All answers "yes" for the rest of this
; COPY, as it does in DOS.
;
; The keys are read through 08h, from standard input, so an answer can
; be redirected in like any other.  THE ANSWER IS TAKEN AS MS-DOS
; 6.22'S COPY TAKES IT (measured 2026-12-13 and 2026-12-24, SH61
; m622OWKc; AFTER-REVIEW item 61 SQ26), and as COMMAND.COM's cp_mayover
; takes it: Y, N or A is shown as it was typed with a backspace after
; it, so the next one shows in its place; other keys are not taken, an
; extended key's two bytes neither (m622F7 PF7, QF7: F7, 0 then 41h, is
; passed over); Enter ends it, and the last one shown counts; Enter
; before any is not taken.  A ^Z - an input file that has run out -
; ends it as Enter would, and with nothing shown it is No rather than
; read for ever.  The first Y, N or A was the answer, with no Enter,
; until then, and F7's 41h was an A (b9F7 PF7).
;---------------------------------------------------------------------
cp_mayover:
        cmp     byte ptr [cp_ovw],0
        jne     cmo_yes
        cmp     byte ptr [cp_append],0
        jne     cmo_yes
        mov     edx,OFFSET cp_dest
        mov     ax,4300h
        int     21h
        jc      cmo_yes                 ; nothing there to overwrite
        test    cl,ATTR_DIR
        jnz     cmo_yes                 ; a directory: the create says so
        call    err_on                  ; the question, the answer and its
        mov     edx,OFFSET msg_ovw1     ; line end on standard error, as
        call    print                   ; 6.22's COPY asks it (eprint)
        mov     esi,OFFSET cp_dest
        call    print_asciiz
        mov     edx,OFFSET msg_ovw2
        call    print
        mov     byte ptr [cp_answer],0
cmo_key:
        mov     ah,08h
        int     21h
        cmp     al,3
        je      cmo_break
        cmp     al,1Ah
        je      cmo_done                ; the input has run out
        cmp     al,13
        je      cmo_enter
        or      al,al
        jnz     cmo_char
        mov     ah,08h                  ; an extended key: its second
        int     21h                     ; byte is no answer either
        jmp     short cmo_key
cmo_char:
        mov     dl,al                   ; as it was typed
        call    upcase
        cmp     al,'Y'
        je      cmo_take
        cmp     al,'N'
        je      cmo_take
        cmp     al,'A'
        jne     cmo_key                 ; anything else: not taken
cmo_take:
        mov     [cp_answer],al
        call    out_dl
        mov     dl,8
        call    out_dl
        jmp     short cmo_key
cmo_enter:
        cmp     byte ptr [cp_answer],0
        je      cmo_key
cmo_done:
        call    put_crlf
        call    err_off
        mov     al,[cp_answer]
        cmp     al,'Y'
        je      cmo_yes
        cmp     al,'A'
        jne     cmo_no                  ; N, or nothing
        mov     byte ptr [cp_ovw],1
cmo_yes:
        clc
        ret
cmo_no:
        stc
        ret
cmo_break:
        ; ^C ends the COPY here as it would anywhere else: what is open
        ; is closed, VERIFY goes back, and the prompt comes round.
        call    err_off
        call    cp_shut
        call    cp_vfyback
        mov     edx,OFFSET msg_kybrk
        call    print
        jmp     cmd_gohome
cpx_nodst:
        ; (AX is the create's or the open's.)  A directory or a drive
        ; that is not there is said as that, and ends the COPY without
        ; the count, as MS-DOS 6.22's "Path not found" and "Invalid drive
        ; specification" do.
        mov     edx,OFFSET msg_nodest
        cmp     ax,ERR_NOPATH
        je      cpx_nopath
        cmp     ax,ERR_BADDRIVE
        jne     cpx_dsay
        mov     edx,OFFSET msg_baddrv
        jmp     short cpx_noplace
cpx_nopath:
        mov     edx,OFFSET msg_pathnf
cpx_noplace:
        mov     byte ptr [cp_nocount],1
        jmp     short cpx_dsay
cpx_full:
        call    cp_shutsrc
        mov     edx,OFFSET msg_full
        call    eprint
        stc
        ret
cpx_werr:
        mov     edx,OFFSET msg_wrerr
cpx_dsay:
        push    esi
        mov     esi,OFFSET cp_dest
        call    cpx_say
        pop     esi
        stc
        ret
cpx_rerr:
        mov     edx,OFFSET msg_wrerr    ; what a failed read always said
        mov     esi,[cp_srcp]           ; the source
        call    cpx_say
        stc
        ret

; cpx_say - the source is closed and the message at EDX printed - unless
;           INT 24h was answered Fail, when the file at ESI is named
;           instead, as MS-DOS 6.22's COPY names it: "Fail on INT 24 -
;           A:\CONFIG.SYS" (fail_note, asked first, while 59h still has
;           the answer).
cpx_say:
        call    fail_note
        pushfd
        push    edx
        call    cp_shutsrc
        pop     edx
        popfd
        jc      cpx_said
        call    eprint
cpx_said:
        cmp     byte ptr [fn_net],0     ; a server that is gone: no count
        je      cpx_saidout             ; after it (cps_noted)
        mov     byte ptr [cp_nocount],1
cpx_saidout:
        ret

;---------------------------------------------------------------------
; cp_opendst - open or make cp_dest.  Appending seeks to the end
;              first, which is what makes "COPY A+B" safe.
;---------------------------------------------------------------------
cp_opendst:
        ; a new output: exact unless the command joins with '+' or makes
        ; text of it (/A on the destination); the sources add their own
        ; reasons (cp_file)
        mov     byte ptr [cp_inexact],0
        cmp     byte ptr [cp_glued],0
        jne     cpo_inexact
        cmp     byte ptr [cp_dmode],CPM_ASCII
        jne     cpo_exact
cpo_inexact:
        mov     byte ptr [cp_inexact],1
cpo_exact:
        mov     dword ptr [cp_wrote],0  ; nothing in it yet (cp_shutdst)
        mov     byte ptr [cp_dopen],1   ; (cp_appq)
        cmp     byte ptr [cp_append],0
        jne     cpo_append
        mov     edx,OFFSET cp_dest
        xor     ecx,ecx
        mov     ah,3Ch
        int     21h
        jc      cpo_fail
        movzx   eax,ax
        mov     [copy_dst],eax
        mov     cl,OWN_FILE
        call    own_add
        jmp     short cpo_isdev
cpo_append:
        mov     edx,OFFSET cp_dest
        mov     ax,3D02h                ; what is there, read and written
        int     21h
        jc      cpo_fail
        movzx   eax,ax
        mov     [copy_dst],eax
        mov     cl,OWN_FILE
        call    own_add
        mov     ebx,eax
        xor     ecx,ecx
        mov     ax,4202h                ; ...positioned at its end - and
        int     21h                     ; what is there counts as written:
        jc      cpo_isdev               ; "COPY A+E" keeps A, one file
        mov     [cp_wrote],eax          ; (6.22), and an empty A is not one
        ; ADDED TO AS TEXT, A IS WRITTEN OVER ITS OWN ^Z: the one at its
        ; end goes, and the copy's own comes at the new end (cp_shutdst).
        ; MS-DOS 6.22 leaves one ^Z, at the end (measured: CPA.BAT case 34,
        ; COPY C.DAT+A.TXT), and COMMAND.COM does the same (cpj_open);
        ; this left the old one in the middle, where TYPE stops.
        or      eax,eax
        jz      cpo_isdev
        cmp     byte ptr [cp_dmode],CPM_ASCII
        jne     cpo_isdev
        lea     ecx,[eax-1]
        mov     ax,4200h                ; its last byte
        int     21h
        jc      cpo_atend
        mov     ecx,1
        mov     edx,OFFSET cp_zbyte     ; (the ^Z's own byte, free here)
        mov     ah,3Fh
        int     21h
        jc      cpo_atend
        cmp     eax,1
        jne     cpo_atend
        cmp     byte ptr [cp_zbyte],1Ah
        jne     cpo_atend
        mov     ecx,[cp_wrote]          ; a ^Z: the writing starts on it
        dec     ecx
        mov     ax,4200h
        int     21h
        jmp     short cpo_isdev
cpo_atend:
        xor     ecx,ecx                 ; anything else: after it
        mov     ax,4202h
        int     21h
cpo_isdev:
        mov     byte ptr [cp_dstdev],0  ; a device is written to, never
        mov     ebx,[copy_dst]          ; deleted (cp_shutdst)
        mov     ax,4400h
        int     21h
        jc      cpo_ok
        test    dl,80h
        jz      cpo_ok
        mov     byte ptr [cp_dstdev],1
cpo_ok:
        clc
        ret
cpo_fail:
        stc
        ret

;---------------------------------------------------------------------
; cp_shutsrc / cp_shutdst / cp_shut - close what is open, once.
;---------------------------------------------------------------------
cp_shutsrc:
        push    eax
        push    ebx
        push    ecx
        mov     ebx,[copy_src]
        cmp     ebx,-1
        je      cpss_out
        mov     eax,ebx
        mov     cl,OWN_FILE
        call    own_del
        mov     ah,3Eh
        int     21h
        mov     dword ptr [copy_src],-1
cpss_out:
        pop     ecx
        pop     ebx
        pop     eax
        ret

cp_shutdst:
        push    eax
        push    ebx
        mov     ebx,[copy_dst]
        cmp     ebx,-1
        je      cpsd_out

        ; NOTHING WRITTEN, NOTHING MADE: a copy of an empty file, of NUL,
        ; or a join of empty files leaves no destination at all - the one
        ; that was there before goes too - and no Ctrl-Z is put in it, as
        ; MS-DOS 6.22 and Windows 98 leave it (measured 2026-12-08: COPY
        ; E.TXT X.TXT, COPY NUL X.TXT, COPY E.TXT+F.TXT J, COPY E.TXT X /A:
        ; "0 file(s) copied" and no X; an X that was there is gone).
        ; Until then the empty file was made and counted.  An EMPTY file
        ; appended to goes the same way - COPY E+F, E+,, and E+NOSUCH with
        ; E empty delete E in 6.22 and Windows 98 alike (measured 2026-12-
        ; 09; the owner: "match 6.22 and 98") - and one that held something
        ; counts as written (cp_opendst).  A device is left alone.
        cmp     dword ptr [cp_wrote],0
        jne     cpsd_zq
        push    ecx
        mov     eax,ebx
        mov     cl,OWN_FILE
        call    own_del
        pop     ecx
        mov     ah,3Eh
        int     21h
        mov     dword ptr [copy_dst],-1
        mov     byte ptr [cp_opened],0
        cmp     byte ptr [cp_dstdev],0
        jne     cpsd_out
        mov     edx,OFFSET cp_dest
        call    cp_unmake
        jmp     short cpsd_out
cpsd_zq:
        cmp     byte ptr [cp_concat],0  ; a join that holds something is one
        je      cpsd_zq2                ; file copied, even when only what
        mov     dword ptr [cp_count],1  ; was there to append to: "COPY A+
cpsd_zq2:                               ; J2" with no J2 (6.22)
        ; /A on the DESTINATION puts the Ctrl-Z back on, which is the
        ; other half of the same convention: a text file made by
        ; joining text files should end the way one does.
        cmp     byte ptr [cp_dmode],CPM_ASCII
        jne     cpsd_close
        push    ecx
        push    edx
        mov     byte ptr [cp_zbyte],1Ah
        mov     edx,OFFSET cp_zbyte
        mov     ecx,1
        mov     ah,40h
        int     21h
        pop     edx
        pop     ecx
        mov     ebx,[copy_dst]
cpsd_close:
        ; an exact copy keeps its source's date (cp_file); anything else
        ; is dated now, by the close
        cmp     byte ptr [cp_inexact],0
        jne     cpsd_shut
        cmp     byte ptr [cp_sdated],0
        je      cpsd_shut
        push    ecx
        push    edx
        mov     cx,[cp_stime]
        mov     dx,[cp_sdate]
        mov     ax,5701h
        int     21h                     ; a device refuses it, and that is all
        pop     edx
        pop     ecx
cpsd_shut:
        push    ecx
        mov     eax,ebx
        mov     cl,OWN_FILE
        call    own_del
        pop     ecx
        mov     ah,3Eh
        int     21h
        mov     dword ptr [copy_dst],-1
        mov     byte ptr [cp_opened],0
cpsd_out:
        pop     ebx
        pop     eax
        ret

cp_shut:
        call    cp_shutsrc
        call    cp_shutdst
        ret

; cp_unmake - the file at EDX deleted, as one that was never made: not
;             kept for UNDELETE (21h/F1h AL=19h, COMMAND.COM's del_nokeep
;             too); 41h on a kernel without that call.  Every register
;             kept.
cp_unmake:
        pushad
        mov     ax,0F119h
        int     21h
        jnc     cpun_out
        cmp     ax,1                    ; "invalid function": an older kernel
        jne     cpun_out
        mov     edx,[esp+20]            ; (pushad's EDX)
        mov     ah,41h
        int     21h
cpun_out:
        popad
        ret

;---------------------------------------------------------------------
; cp_appq - the append form ("COPY E+NOSUCH": cp_first) whose output was
;           never opened, because no source after the first was there.
;           6.22 and Windows 98 take the first file as the output all the
;           same: an empty one is deleted, "0 file(s) copied", and one that
;           holds something is one file copied ("COPY A.TXT+ J2.TXT")
;           (measured 2026-12-08 and -09).  Registers are not kept.
;---------------------------------------------------------------------
cp_appq:
        cmp     dword ptr [cp_first],0
        je      cpaq_out
        cmp     byte ptr [cp_nocount],0 ; ended on a path or a drive: as it
        jne     cpaq_out                ; is
        cmp     byte ptr [cp_dopen],0
        jne     cpaq_out                ; opened: cp_shutdst decided
        mov     edx,[cp_dstptr]
        mov     ax,3D00h
        int     21h
        jc      cpaq_out                ; not there: nothing to say
        movzx   ebx,ax
        xor     ecx,ecx
        mov     ax,4202h                ; EAX = its size (a device: CF)
        int     21h
        pushfd
        push    eax
        mov     ah,3Eh
        int     21h
        pop     eax
        popfd
        jc      cpaq_out
        or      eax,eax
        jz      cpaq_del
        mov     dword ptr [cp_count],1
        ret
cpaq_del:
        mov     edx,[cp_dstptr]
        call    cp_unmake
cpaq_out:
        ret

;=====================================================================
; DEL / ERASE pattern
;=====================================================================
cmd_del:
        call    need_arg
        jc      cd_out

        call    sw_scan                 ; /P before the name is read
        mov     [del_sw],eax
        cmp     byte ptr [esi],0        ; "DEL /P" and nothing else
        je      cd_usage
        call    colon_cut               ; "DEL FOO:" is FOO, as MS-DOS 6.22
                                        ; reads it ("DEL NUL:" is NUL)

        ; deleting everything wants a nod first - unless /P is going
        ; to ask about every one of them anyway
        test    dword ptr [del_sw],SW_P
        jnz     cd_go
        mov     edi,esi
        call    is_star
        jnc     cd_go
        mov     edx,OFFSET msg_sure
        call    ask_yn
        jne     cd_out

cd_go:
        mov     word ptr [del_err],0    ; no reason yet: not one left over
                                        ; from the DEL before (cd_none)
        ; /S: THE SAME DELETION IN EVERY DIRECTORY UNDERNEATH, over the
        ; walker DIR /S is built on.  It is not an MS-DOS 6 switch -
        ; DELTREE is what that DOS offered and it deletes DIRECTORIES,
        ; which is a different and much more dangerous verb.  This is
        ; the one everybody means: the same pattern, everywhere below
        ; here.  It goes through dir_resolve, so "DEL /S *.BAK" starts
        ; at the current directory and "DEL /S C:\*.BAK" at a root.
        test    dword ptr [del_sw],SW_S
        jz      cd_flat
        mov     esi,[arg_ptr]
        call    dir_resolve
        jc      cd_flat                 ; not truenameable: one directory
        mov     dword ptr [del_count],0
        mov     dword ptr [dir_depth],0
        mov     dword ptr [walk_act],OFFSET del_one
        mov     dword ptr [walk_rec],1
        call    tree_walk
        cmp     dword ptr [del_count],0
        je      cd_none
        ret

cd_flat:
        ; the find gives back bare names - keep the directory part of
        ; the argument to glue in front of each one
        mov     esi,[arg_ptr]
        xor     ecx,ecx                 ; ECX = chars looked at
        xor     ebx,ebx                 ; EBX = prefix length so far
cdp_scan:
        mov     al,[esi+ecx]
        or      al,al
        jz      cdp_done
        inc     ecx
        cmp     al,'\'
        je      cdp_mark
        cmp     al,'/'
        je      cdp_mark
        cmp     al,':'
        jne     cdp_scan
cdp_mark:
        mov     ebx,ecx                 ; prefix now includes this char
        jmp     short cdp_scan
cdp_done:
        cmp     ebx,SPATH_MAX           ; a name has to fit after it
        jae     cd_long
        mov     [del_pfx],ebx
        mov     edi,OFFSET del_path
        mov     ecx,ebx
        rep     movsb

        ; enumerate through the long-name find, so DEL sees what was
        ; typed - the classic find is pure 8.3 by design
        mov     edx,[arg_ptr]
        xor     ecx,ecx                 ; plain files only
        call    xfind_first
        jnc     cd_found
        mov     word ptr [del_err],ax   ; a directory on the way not there
        jmp     cd_none                 ; is "path not found", as DOS says
cd_found:
        mov     [del_hdl],ax
        xor     ebp,ebp                 ; deleted, or kept at /P's word
cd_each:
        ; del_path = prefix + the hit's 8.3 alias (unambiguous, and
        ; 41h tombstones the chain along with the file)
        mov     edi,OFFSET del_path
        add     edi,[del_pfx]
        mov     esi,OFFSET find_data + 130h
        mov     edx,OFFSET del_path + SPATH_MAX
        call    path_cat
        jc      cd_namelong

        test    dword ptr [del_sw],SW_P ; /P asks about each one
        jz      cd_kill
        call    del_askp
        jne     cd_kept

cd_kill:
        mov     edx,OFFSET del_path
        mov     ah,41h
        int     21h
        jnc     cd_killed
        mov     word ptr [del_err],ax   ; WHY it would not go: see cd_none
        jmp     short cd_skip
cd_namelong:
        mov     esi,OFFSET find_data + 2Ch      ; no room for its name
        call    say_toolong                     ; after the directory
        jmp     short cd_skip
cd_killed:
cd_kept:
        ; A FILE /P'S QUESTION WAS ANSWERED N FOR was found, and kept on
        ; the user's word: no "File not found" for it at the end (cd_none).
        ; Until 2026-12-12 "DEL /P A.TXT" answered N said "File not found"
        ; of a file it had just named; MS-DOS 6.22 says nothing (KBIG).
        inc     ebp
cd_skip:
        mov     bx,word ptr [del_hdl]
        call    xfind_next
        jnc     cd_each
        mov     bx,word ptr [del_hdl]
        call    xfind_close

        or      ebp,ebp
        jz      cd_none
cd_out:
        ret
cd_none:
        ; "FILE NOT FOUND" ABOUT A FILE THAT IS PLAINLY THERE was what
        ; this said for every DEL that failed, because it counted
        ; successes and said nothing about why there were none.  The
        ; find had already matched the name - that is how the loop got
        ; here at all - so "not found" was a statement the program had
        ; itself disproved a moment earlier.
        ;
        ; Real DOS says "Access denied" for a read-only file and this
        ; now says it for the same reason, plus the two v0.60 added:
        ; a file that is currently a mounted drive letter, and one
        ; open by somebody.  The old message is kept for the case it
        ; was always right about - nothing matched the pattern.
        ;
        ; A network drive whose server is gone (59h 54) is said as that
        ; (fail_note), after a call of this DEL's own that failed.
        cmp     word ptr [del_err],0
        je      cd_nonote
        xor     esi,esi
        call    fail_note
        jc      cd_out
cd_nonote:
        cmp     word ptr [del_err],ERR_ACCESS
        jne     cd_nopath
        mov     edx,OFFSET msg_denied
        call    eprint
        ret
cd_nopath:
        cmp     word ptr [del_err],ERR_NOPATH
        jne     cd_nofile
        mov     edx,OFFSET msg_pathnf
        call    eprint
        ret
cd_nofile:
        mov     edx,OFFSET msg_notfound
        call    eprint
        ret
cd_usage:
        mov     edx,OFFSET msg_needarg
        call    eprint
        ret
cd_long:
        call    say_toolong             ; ESI is still the argument
        ret

;---------------------------------------------------------------------
; del_one -what DEL /S does at one stop of the walk: the pattern in
;           dir_fpat, in the directory dir_dirpath, and each name it
;           deletes is printed IN FULL.
;
; The name is printed because a recursive delete that says nothing is
; a recursive delete nobody can check afterwards, and the bare 8.3
; names a flat DEL would print do not say which directory they were
; in - which is the only interesting thing about them here.
;---------------------------------------------------------------------
del_one:
        call    dir_join                ; dir_scratch = this directory's
        jc      d1_out                  ; worth of the pattern
        mov     edx,OFFSET dir_scratch
        xor     ecx,ecx                 ; plain files only
        call    xfind_first
        jc      d1_out
        mov     [del_hdl],ax
d1_each:
        ; del_path = the directory + the hit's 8.3 alias, which is
        ; unambiguous where a long name may not be
        mov     ebx,OFFSET del_path
        mov     edi,ebx
        mov     edx,OFFSET del_path + SPATH_MAX
        mov     esi,OFFSET dir_dirpath
        call    path_cat
        jc      d1_long
        call    path_sep
        jc      d1_long
        mov     esi,OFFSET find_data + 130h
        call    path_cat
        jc      d1_long

        test    dword ptr [del_sw],SW_P ; /P asks about each one
        jz      d1_kill
        call    del_askp
        jne     d1_kept                 ; N: kept, and counted (cd_kept)

d1_kill:
        mov     edx,OFFSET del_path
        mov     ah,41h
        int     21h
        jc      d1_next
        inc     dword ptr [del_count]
        test    dword ptr [del_sw],SW_P ; /P has already shown the name
        jnz     d1_next
        mov     esi,OFFSET del_path
        call    print_asciiz
        call    put_crlf
        jmp     short d1_next
d1_kept:
        inc     dword ptr [del_count]
d1_next:
        mov     bx,word ptr [del_hdl]
        call    xfind_next
        jnc     d1_each
        mov     bx,word ptr [del_hdl]
        call    xfind_close
d1_out:
        ret
d1_long:
        mov     esi,OFFSET find_data + 2Ch      ; left where it is
        call    say_toolong
        jmp     short d1_next

; is_star - CF set if the argument at EDI names every file of a
;           directory: its last part - what follows the last '\', '/'
;           or ':' - is "*" or "*.*".  All registers kept.
;
; IT LOOKED AT THE WHOLE ARGUMENT until 2026-11-29, so "DEL *.*" was
; asked about and "DEL C:\WORK\*.*", "DEL ..\*.*" and "DEL A:*.*" were
; not: every file in another directory went without the question the
; same command gets in this one.  MS-DOS asks wherever the directory
; is.
is_star:
        push    eax
        push    esi
        push    edi
        mov     esi,edi
iss_scan:
        mov     al,[edi]
        inc     edi
        or      al,al
        jz      iss_end
        cmp     al,'\'
        je      iss_part
        cmp     al,'/'
        je      iss_part
        cmp     al,':'
        jne     iss_scan
iss_part:
        mov     esi,edi                 ; the part that follows it
        jmp     short iss_scan
iss_end:
        cmp     word ptr [esi],002Ah    ; "*",0
        je      iss_yes
        cmp     dword ptr [esi],2A2E2Ah ; "*.*",0
        je      iss_yes
        clc
        jmp     short iss_out
iss_yes:
        stc
iss_out:
        pop     edi
        pop     esi
        pop     eax
        ret

;=====================================================================
; REN / RENAME [drive:][path]oldname newname
;
; DOS'S RULES, which this did not keep until v0.60:
;
;   THE NEW NAME IS A NAME AND NOTHING MORE.  It goes in the directory
;   the old one is in: "REN \SUB\A.TXT B.TXT" makes \SUB\B.TXT.  It
;   used to be handed to 56h as it stood, which put B.TXT in the
;   CURRENT directory - a move that nobody asked for - and a drive or a
;   path in it is refused, as DOS refuses it ("Invalid parameter").
;   MOVE is the command that moves.
;
;   WILDCARDS WORK, in both names.  "REN *.TXT *.BAK": each file the
;   old pattern matches is renamed through the new one, a '?' keeping
;   the character in its place and a '*' the rest of the part it is in,
;   the name and the extension being two separate parts.
;
;   A DIRECTORY IS RENAMED BY NAME, like a file - 56h has always done
;   that in place.  A wildcard matches files only, as it does in DEL
;   and MOVE, so "REN * X*" cannot rename every directory by accident.
;
; The matches are COLLECTED FIRST and renamed afterwards, for MOVE's
; reason: a rename writes a new entry into the very directory the find
; is walking, and "REN *.TXT X*.TXT" would otherwise meet XA.TXT later
; in the same walk and rename it to XXA.TXT.
;=====================================================================
RW_ENT          EQU     276             ; 13 for the alias, 260 for the name,
RW_LONG         EQU     13              ; which starts here

cmd_ren:
        call    two_args
        jc      rn_usage
        mov     esi,[arg1_ptr]          ; "REN R1: R2:" is R1 to R2, and
        call    colon_cut               ; "REN R3:X R4" R3 to R4, as MS-DOS
        mov     esi,[arg2_ptr]          ; 6.22's REN reads them
        call    colon_cut
        mov     esi,[arg2_ptr]          ; the new name: no drive, no path
rw_chk:
        mov     al,[esi]
        or      al,al
        jz      rw_chkok
        cmp     al,':'
        je      rw_badparm
        cmp     al,'\'
        je      rw_badparm
        cmp     al,'/'
        je      rw_badparm
        inc     esi
        jmp     short rw_chk
rw_badparm:
        mov     edx,OFFSET msg_badparam
        call    eprint
        ret
rw_chkok:
        mov     eax,[arg2_ptr]          ; the template rw_newname applies
        mov     [rw_tpl],eax
        mov     esi,[arg1_ptr]
        call    cp_srcdir               ; cp_dirbuf = the old name's directory
        jc      rw_toolong
        mov     esi,[arg1_ptr]
        call    has_wild
        jc      rw_wild

;--- one name, which may be a directory -------------------------------
        mov     esi,[arg1_ptr]
        call    cp_basename             ; ESI -> the name itself
        call    rw_newname              ; rw_nbuf = it, through the template
        mov     esi,OFFSET rw_nbuf
        call    rw_joinnew              ; rw_new = its directory + rw_nbuf
        jc      rw_toolong
        mov     edx,[arg1_ptr]
        mov     edi,OFFSET rw_new
        mov     ah,56h
        int     21h
        jc      rn_fail
        ret

;--- a pattern: every matching file, found first and renamed after -----
rw_wild:
        mov     dword ptr [rw_n],0
        mov     dword ptr [rw_blk],0
        mov     edx,[arg1_ptr]
        xor     ecx,ecx                 ; files only
        call    xfind_first
        jc      rw_none
        mov     [rw_hdl],ax
rw_count:
        inc     dword ptr [rw_n]
        mov     bx,[rw_hdl]
        call    xfind_next
        jnc     rw_count
        mov     bx,[rw_hdl]
        call    xfind_close

        mov     ebx,[rw_n]
        imul    ebx,RW_ENT
        mov     ah,48h
        int     21h
        jc      rw_nomem
        mov     [rw_blk],eax
        mov     cl,OWN_BLOCK            ; for a ^C: see own_add
        call    own_add

        mov     dword ptr [rw_fill],0
        mov     edx,[arg1_ptr]
        xor     ecx,ecx
        call    xfind_first
        jc      rw_free
        mov     [rw_hdl],ax
rw_take:
        mov     eax,[rw_fill]
        cmp     eax,[rw_n]
        jae     rw_taken                ; more than the count saw: enough
        imul    eax,RW_ENT
        add     eax,[rw_blk]
        mov     ebx,eax                         ; in EBX: dir_cpn uses AL
        mov     edx,ebx
        mov     esi,OFFSET find_data + 130h     ; the alias, which names it
        mov     ecx,13                          ; unambiguously for 56h
        call    dir_cpn
        lea     edx,[ebx+RW_LONG]
        mov     esi,OFFSET find_data + 2Ch      ; and the name the template
        mov     ecx,260                         ; is applied to
        call    dir_cpn
        inc     dword ptr [rw_fill]
        mov     bx,[rw_hdl]
        call    xfind_next
        jnc     rw_take
rw_taken:
        mov     bx,[rw_hdl]
        call    xfind_close

        xor     ebx,ebx
rw_each:
        cmp     ebx,[rw_fill]
        jae     rw_free
        push    ebx
        imul    ebx,RW_ENT
        add     ebx,[rw_blk]
        lea     esi,[ebx+RW_LONG]
        call    rw_newname              ; the new name for this one
        mov     esi,OFFSET rw_nbuf
        call    rw_joinnew
        jc      rw_eachlong
        mov     esi,ebx                 ; and the old one, in the same place
        call    rw_joinold
        jc      rw_eachlong
        mov     edx,OFFSET rw_old
        mov     edi,OFFSET rw_new
        mov     ah,56h
        int     21h
        jnc     rw_next
        call    rn_say                  ; say why, and go on with the rest
        jmp     short rw_next
rw_eachlong:
        lea     esi,[ebx+RW_LONG]       ; skipped, and said so by its name
        call    say_toolong
rw_next:
        pop     ebx
        inc     ebx
        jmp     short rw_each
rw_free:
        mov     edx,[rw_blk]
        or      edx,edx
        jz      rw_out
        mov     eax,edx
        mov     cl,OWN_BLOCK
        call    own_del
        mov     ah,49h
        int     21h
rw_out:
        ret
rw_none:
        xor     esi,esi
        call    fail_note               ; a network server that is gone
        jc      rw_out
        mov     edx,OFFSET msg_notfound
        cmp     ax,ERR_NOPATH
        jne     rwn_say
        mov     edx,OFFSET msg_pathnf
rwn_say:
        call    eprint
        ret
rw_nomem:
        mov     edx,OFFSET msg_rwmem
        call    eprint
        ret

rn_fail:
        call    rn_say
        ret
rw_toolong:
        mov     esi,[arg1_ptr]
        call    say_toolong
        ret

; rn_say - the message for 56h's AX, the new name in rw_new.  5 is DOS's
;          answer both for a new name that is taken and for a rename
;          that may not be done (a device, a directory moved); which of
;          the two it was is told by looking for the new name.  80 is
;          what PM-DOS said for a taken name before it said 5, and a
;          redirector may still say it.
rn_say:
        push    esi
        xor     esi,esi
        call    fail_note               ; a network server that is gone
        pop     esi
        jc      rs_ret
        push    eax
        push    ecx
        push    edx
        mov     edx,OFFSET msg_dup
        cmp     ax,ERR_EXISTS
        je      rs_out
        mov     edx,OFFSET msg_pathnf
        cmp     ax,ERR_NOPATH
        je      rs_out
        mov     edx,OFFSET msg_rencur
        cmp     ax,ERR_CURDIR
        je      rs_out
        mov     edx,OFFSET msg_notfound
        cmp     ax,ERR_ACCESS
        jne     rs_out
        mov     edx,OFFSET rw_new
        mov     eax,4300h
        int     21h
        mov     edx,OFFSET msg_dup
        jnc     rs_out
        mov     edx,OFFSET msg_denied
rs_out:
        call    eprint
        pop     edx
        pop     ecx
        pop     eax
rs_ret:
        ret
rn_usage:
        mov     edx,OFFSET msg_needarg
        call    eprint
        ret

;---------------------------------------------------------------------
; rw_newname - ESI -> an old name (no path).  rw_nbuf = the new name
;              it gets: the text at [rw_tpl] as it stands, or, when that
;              has wildcards in it, the old name through it as a
;              template.  REN's second argument, and the name part of
;              COPY's destination (cp_makedst).
;---------------------------------------------------------------------
rw_newname:
        pushad
        mov     [rw_src],esi
        mov     esi,[rw_tpl]
        call    has_wild
        jc      rwn_tpl
        mov     edi,OFFSET rw_nbuf      ; no wildcards: it is the name
        mov     edx,edi
        mov     esi,[rw_tpl]
        mov     ecx,260
        call    dir_cpn
        popad
        ret
rwn_tpl:
        mov     esi,[rw_src]
        call    rw_lastdot              ; ECX = its length, EAX = its dot
        mov     [rw_slen],ecx
        mov     [rw_sdot],eax
        mov     esi,[rw_tpl]
        call    rw_lastdot
        mov     [rw_tlen],ecx
        mov     [rw_tdot],eax

        mov     edi,OFFSET rw_nbuf      ; the part before the dot...
        mov     esi,[rw_src]
        mov     ecx,[rw_sdot]
        mov     ebx,[rw_tpl]
        mov     edx,[rw_tdot]
        call    rw_field

        mov     eax,[rw_tdot]           ; ...and after it, when the
        cmp     eax,[rw_tlen]           ; template has one at all
        jae     rwn_end
        mov     byte ptr [edi],'.'
        inc     edi
        push    edi
        mov     esi,[rw_src]
        mov     eax,[rw_sdot]
        mov     ecx,[rw_slen]
        cmp     eax,ecx
        jae     rwn_noext               ; the old name has no extension
        lea     esi,[esi+eax+1]
        sub     ecx,eax
        dec     ecx
        jmp     short rwn_ext
rwn_noext:
        xor     ecx,ecx
rwn_ext:
        mov     ebx,[rw_tpl]
        mov     eax,[rw_tdot]
        lea     ebx,[ebx+eax+1]
        mov     edx,[rw_tlen]
        sub     edx,eax
        dec     edx
        call    rw_field
        pop     eax
        cmp     edi,eax                 ; "NAME." with nothing after it:
        jne     rwn_end                 ; no dot either
        dec     edi
rwn_end:
        mov     byte ptr [edi],0
        popad
        ret

; rw_lastdot - ESI -> ASCIIZ.  ECX = its length, EAX = the index of its
;              last '.', or its length when there is none.
rw_lastdot:
        xor     ecx,ecx
        mov     eax,-1
rld_lp:
        cmp     byte ptr [esi+ecx],0
        je      rld_end
        cmp     byte ptr [esi+ecx],'.'
        jne     rld_next
        mov     eax,ecx
rld_next:
        inc     ecx
        jmp     short rld_lp
rld_end:
        cmp     eax,-1
        jne     rld_out
        mov     eax,ecx
rld_out:
        ret

; rw_field - one part of a name through one part of a template.
;            ESI/ECX = the old part and its length, EBX/EDX = the
;            template's; the new part goes to EDI, which is advanced.
;            '?' takes the old character in that place, '*' the rest of
;            the part (and ends it), anything else is itself and uses a
;            place up.
rw_field:
        push    eax
        push    ebx
        push    ecx
        push    edx
        push    esi
rwf_lp:
        or      edx,edx
        jz      rwf_out
        cmp     edi,OFFSET rw_nbuf + 258        ; room for a dot and a NUL
        jae     rwf_out
        mov     al,[ebx]
        inc     ebx
        dec     edx
        cmp     al,'*'
        je      rwf_star
        cmp     al,'?'
        je      rwf_q
        mov     [edi],al
        inc     edi
        or      ecx,ecx
        jz      rwf_lp
        inc     esi
        dec     ecx
        jmp     short rwf_lp
rwf_q:
        or      ecx,ecx
        jz      rwf_lp
        mov     al,[esi]
        mov     [edi],al
        inc     edi
        inc     esi
        dec     ecx
        jmp     short rwf_lp
rwf_star:
        or      ecx,ecx
        jz      rwf_out
        cmp     edi,OFFSET rw_nbuf + 258
        jae     rwf_out
        mov     al,[esi]
        mov     [edi],al
        inc     edi
        inc     esi
        dec     ecx
        jmp     short rwf_star
rwf_out:
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        ret

; rw_joinnew / rw_joinold - rw_new or rw_old = cp_dirbuf + the name at
;                           ESI: whichever directory the old name was
;                           in.  CF if that is too long to be a path.
rw_joinnew:
        push    edx
        push    edi
        mov     edi,OFFSET rw_new
        mov     edx,OFFSET rw_new + SPATH_MAX
        call    rw_join
        pop     edi
        pop     edx
        ret
rw_joinold:
        push    edx
        push    edi
        mov     edi,OFFSET rw_old
        mov     edx,OFFSET rw_old + SPATH_MAX
        call    rw_join
        pop     edi
        pop     edx
        ret
rw_join:
        push    esi
        push    esi
        mov     esi,OFFSET cp_dirbuf
        call    path_cat
        pop     esi
        jc      rwj_out
        call    path_cat
rwj_out:
        pop     esi
        ret

;=====================================================================
; CLS
;=====================================================================
cmd_cls:
        mov     ax,0F000h               ; PM-DOS console extension
        int     21h
        ret

;=====================================================================
; VER - the SYSTEM's version, which is the kernel's.
;
; COMMAND.COM and PMDOS.SYS are separate binaries with separate
; version numbers, so the interpreter asks (21h/F1h) rather than
; reporting itself.  On the rare occasion the two disagree it says so,
; which beats quietly answering the wrong question.
;=====================================================================
cmd_ver:
        call    put_crlf
        mov     edx,OFFSET msg_ver1
        call    print
        mov     ax,0F100h
        int     21h
        jc      ver_nokern
        movzx   eax,bh
        call    pdec1
        mov     dl,'.'
        call    out_dl
        movzx   eax,bl
        call    pdec1
        call    put_crlf

        ; ONE LINE, DELIBERATELY.  VER reports the SYSTEM's version and
        ; the system is PM-DOS.  What 21h/30h answers when a program
        ; asks what DOS this is - the same number, unless SETVER is
        ; lying to that program - is a different question, and
        ; printing both here invited the reader to take them as two
        ; halves of one answer.  Anything that wants the 30h number
        ; asks 30h.
        cmp     bh,PMDOS_MAJOR
        jne     ver_differ
        cmp     bl,PMDOS_MINOR
        jne     ver_differ
        call    put_crlf
        ret
ver_differ:
        mov     edx,OFFSET msg_ver2
        call    print
        call    put_crlf
        ret
ver_nokern:
        mov     edx,OFFSET msg_verunk
        call    print
        call    put_crlf
        ret

;=====================================================================
; VOL
;=====================================================================
cmd_vol:
        mov     edx,OFFSET dta
        mov     ah,1Ah
        int     21h
        call    arg_drive               ; "VOL C:" asks about C:
        call    drv_blank
        mov     ecx,ATTR_VOLUME
        mov     ah,4Eh
        int     21h                     ; asked before anything is
        jnc     vol_have                ; printed, as in DIR
        call    lbl_gone                ; no such drive: said as that
        jc      vol_baddrv
        cmp     ax,ERR_FAIL24           ; its read answered Fail: no serial
        mov     al,0                    ; number either, and no second
        jne     vol_say                 ; question (6900h), as 6.22's VOL
        call    vol_line                ; asks once (SH61 m622V7; KD34)
        jmp     put_crlf
vol_baddrv:
        mov     edx,OFFSET msg_baddrv
        call    eprint
        ret
vol_have:
        mov     al,1
vol_say:
        call    vol_line
        call    put_crlf
        jmp     vol_serial

;---------------------------------------------------------------------
; drv_blank - the blank line VOL and DIR begin with, as MS-DOS 6.22's
;             do, written before the disk is read: 6.22's DIR A: with
;             no diskette has it above the critical error's question
;             (measured 2026-12-23, SH61 m622S6, m622MV; AFTER-REVIEW
;             items 61 S6 and 64 M10).  None for a drive that is not
;             there - 4409h asks the drive table, not the disk - which
;             the label's find then names.  [dir_drv] the drive, from
;             arg_drive.  Every register kept.  Neither had the line
;             until 2026-12-23.
;---------------------------------------------------------------------
drv_blank:
        pushad
        mov     bl,[dir_drv]
        mov     ax,4409h
        int     21h
        jc      dbl_out
        call    put_crlf
dbl_out:
        popad
        ret

;---------------------------------------------------------------------
; lbl_gone - VOL's and DIR's label find (4Eh) failed with AX: CF when
;            the drive is not there - 15, or 3 for "X:\*.*", whose root
;            is always there (the kernel's answer since 2026-12-01, as
;            MS-DOS's; it was 15) - and AX = what 59h holds.
;
; A FIND ANSWERED FAIL IS ON A DRIVE THAT IS THERE: A: with no diskette
; answers 3 and a partition FORMAT never ran on 18, each with 59h 83, and
; MS-DOS 6.22's VOL says "Volume in drive A has no label" (measured
; 2026-12-24, SH61 m622V7; AFTER-REVIEW item 61 KD34).  VOL and DIR said
; "Invalid drive specification" on A: until then.  Every other register
; kept.
;---------------------------------------------------------------------
lbl_gone:
        push    ebx
        mov     ebx,eax                 ; the find's answer
        call    ask59
        cmp     ax,ERR_FAIL24
        je      lgo_there
        cmp     bx,ERR_BADDRIVE
        je      lgo_gone
        cmp     bx,ERR_NOPATH
        je      lgo_gone
lgo_there:
        pop     ebx
        clc
        ret
lgo_gone:
        pop     ebx
        stc
        ret

;---------------------------------------------------------------------
; vol_serial - " Volume Serial Number is 1A2B-3C4D" and its line end,
;              out of 6900h, for the drive [dir_drv] names; nothing for
;              a disk with none (a CD, one formatted before DOS 4).
;              VOL's second line, as MS-DOS 6.22's VOL and COMMAND.COM's
;              print it (measured 2026-12-23, SH61 m622MV; AFTER-REVIEW
;              item 64 M10); VOL had no such line until 2026-12-23.
;              Every register kept.
; dir_serial - the same line in DIR's heading, under the volume line and
;              over "Directory of", as 6.22's DIR and COMMAND.COM's have
;              it (SH61 m622MV, m622LB; AFTER-REVIEW item 61 SN2): the
;              volume line is ended first (dir_endline, which /P counts)
;              and this one is left for dir_dirof to end.  DIR had no
;              such line until 2026-12-23.  Every register kept.
;---------------------------------------------------------------------
vol_serial:
        pushad
        call    vs_get
        jc      vs_out
        call    vs_put
        call    put_crlf
vs_out:
        popad
        ret

dir_serial:
        pushad
        call    vs_get
        jc      vs_out
        call    dir_endline
        call    vs_put
        jmp     short vs_out

; vs_get - 6900h for the drive [dir_drv] names, into vs_buf; CF: none
vs_get:
        mov     bl,[dir_drv]
        mov     edx,OFFSET vs_buf
        mov     ax,6900h
        int     21h
        ret

; vs_put - " Volume Serial Number is 1A2B-3C4D" out of vs_buf, no line end
vs_put:
        mov     edx,OFFSET msg_serial
        call    print
        mov     esi,dword ptr [vs_buf+2]
        mov     ecx,8
vs_digit:
        rol     esi,4
        mov     edx,esi
        and     dl,0Fh
        add     dl,'0'
        cmp     dl,'9'
        jbe     vs_hex
        add     dl,'A' - '9' - 1
vs_hex:
        call    out_dl
        cmp     ecx,5                   ; four digits, a hyphen, four
        jne     vs_next
        mov     dl,'-'
        call    out_dl
vs_next:
        loop    vs_digit
        ret

;---------------------------------------------------------------------
; vol_line - " Volume in drive C is LABEL", or "... has no label", with
;            no line end: DIR's first line and VOL's first.  AL = 1
;            when the label is in the DTA; [dir_drv] from arg_drive
;            names the drive, 0 meaning the current one.
;
; The letter used to be missing - " Volume in drive is LABEL" - which
; read as a sentence with a word left out, because it was one.
;
; THE LABEL IS SHOWN AS ITS DIRECTORY ENTRY HOLDS IT, eleven characters
; with the blanks that pad it, as MS-DOS 6.22's VOL and DIR show it ("Q"
; and ten blanks, "AB CD" and six; measured 2026-12-23, SH61 m622LB;
; AFTER-REVIEW item 61 SN4): lbl_pad.  It was shown as the search gave
; it until 2026-12-23.
;---------------------------------------------------------------------
vol_line:
        pushad
        mov     bl,al
        mov     edx,OFFSET msg_vol1
        call    print
        mov     al,[dir_drv]
        or      al,al
        jnz     vl_named
        mov     ah,19h
        int     21h
        inc     al
vl_named:
        add     al,'A' - 1
        mov     dl,al
        call    out_dl
        or      bl,bl
        jz      vl_none
        mov     edx,OFFSET msg_volis
        call    print
        call    lbl_pad
        mov     esi,OFFSET lbl_buf
        call    print_asciiz
        popad
        ret
vl_none:
        mov     edx,OFFSET msg_nolabel
        call    print
        popad
        ret

;---------------------------------------------------------------------
; lbl_pad - the label a search left at DTA+1Eh into lbl_buf as the
;           entry holds it: eleven blanks, the name over them, and the
;           part after a '.' - which the search puts after the eighth
;           character when more follow - from the ninth.  Twelve
;           characters at most go in, and a NUL is after them: a name
;           of twelve with no '.', which no FAT label is, still ends.
;           Every register kept.
;---------------------------------------------------------------------
lbl_pad:
        pushad
        mov     edi,OFFSET lbl_buf
        mov     ecx,11
        mov     al,' '
        rep     stosb
        xor     eax,eax
        stosw
        mov     esi,OFFSET dta + 1Eh
        mov     edi,OFFSET lbl_buf
lp_next:
        lodsb
        or      al,al
        jz      lp_out
        cmp     al,'.'
        jne     lp_char
        mov     edi,OFFSET lbl_buf + 8
        jmp     short lp_next
lp_char:
        cmp     edi,OFFSET lbl_buf + 12 ; lbl_buf+12 stays the NUL
        jae     lp_out
        stosb
        jmp     short lp_next
lp_out:
        popad
        ret

;=====================================================================
; DATE [/T | date] - in the country's order: mm-dd-yyyy, dd-mm-yyyy or
;                    yyyy-mm-dd (date_ord, from 38h at start-up)
;
; ASKED AS NT'S CMD.EXE ASKS (NT 3.51's and NT 4.0's, measured
; 2026-12-13): DATE alone shows the date and asks for a new one, and
; Enter alone keeps the date.  A date that will not do - typed in
; answer, or given on the line - is answered and asked for again,
; without the date shown again.  A BLANK LINE COMES BEFORE "Invalid
; date", as in COMMAND.COM and MS-DOS 6.22 (measured 2026-12-23, S61
; m622DT1, m622DT2; AFTER-REVIEW item 61 N19): there was none until
; 2026-12-23.  /T (NT 4.0's) shows the date and asks
; nothing.  Until 2026-12-13 DATE alone only showed the date.  The
; words are this shell's and COMMAND.COM's, as "Current date is" and
; "Invalid date" were already: "Enter new date (mm-dd-yy): " in the
; country's order and separator, where NT says "Enter the new date:
; (mm-dd-yy) " in its order with hyphens.  An answer that cannot come
; - standard input at its end, or NUL - is Enter (ask_line).
;=====================================================================
cmd_date:
        mov     esi,[arg_ptr]
        cmp     byte ptr [esi],0
        je      date_show
        call    is_slash_t
        jnc     date_t
        call    date_set
        jnc     date_out
date_again:
        mov     edx,OFFSET msg_baddate
        call    print
        jmp     short date_ask
date_t:
        call    pdate_now               ; NT 4.0's "Sun 12/13/2026 ",
        jmp     put_crlf                ; without the blank at its end
date_show:
        mov     edx,OFFSET msg_curdate
        call    print
        call    pdate_now
        call    put_crlf
date_ask:
        mov     edx,OFFSET msg_newdate
        call    print
        call    pdate_fmt
        mov     edx,OFFSET msg_askend
        call    print
        call    ask_line
        jc      date_out                ; Enter: the date stays
        call    date_set
        jc      date_again
date_out:
        ret

;---------------------------------------------------------------------
; date_set - the date at ESI, set with 2Bh.  CF if it is not a date.
;            NOTHING BUT BLANKS MAY FOLLOW IT: "DATE 12-14-2026 more
;            words" set 12-14-2026 until 2026-12-13.  COMMAND.COM refuses
;            it, as MS-DOS 6.22's does "DATE 1 2" (measured, SHW), and so
;            does this now, with "Invalid date" and the question again.
;---------------------------------------------------------------------
date_set:
        ; three numbers, with -, /, . or : between them
        call    parse_num               ; -> EAX, ESI past digits
        jc      date_bad
        mov     [tmp_a],eax
        call    skip_sep
        call    parse_num
        jc      date_bad
        mov     [tmp_b],eax
        call    skip_sep
        call    parse_num
        jc      date_bad
        call    skip_blanks             ; and the end of the line
        cmp     byte ptr [esi],0
        jne     date_bad

        ; which of them is which: EAX = the year, EBX = the month,
        ; EDX = the day
        mov     ebx,[tmp_b]             ; the month is in the middle, but
        cmp     byte ptr [date_ord],0   ; for a month-first country
        jne     date_notus
        mov     edx,ebx                 ; mm-dd-yyyy
        mov     ebx,[tmp_a]
        jmp     short date_have
date_notus:
        cmp     byte ptr [date_ord],1
        jne     date_ymd
        mov     edx,[tmp_a]             ; dd-mm-yyyy
        jmp     short date_have
date_ymd:
        mov     edx,eax                 ; yyyy-mm-dd
        mov     eax,[tmp_a]
date_have:
        cmp     eax,100                 ; two-digit years live in 19xx/20xx
        jae     date_year
        cmp     eax,80
        jb      date_20xx
        add     eax,1900
        jmp     short date_year
date_20xx:
        add     eax,2000
date_year:
        cmp     ebx,255                 ; a number that does not fit its
        ja      date_bad                ; byte is not a month or a day,
        cmp     edx,255                 ; nor one past CX a year: 67562
        ja      date_bad                ; was 2026 once cut to 16 bits
        cmp     eax,0FFFFh
        ja      date_bad
        mov     ecx,eax                 ; CX = year
        mov     dh,bl                   ; month
                                        ; DL = day already
        mov     ah,2Bh
        int     21h
        or      al,al
        jnz     date_bad
        clc
        ret
date_bad:
        stc
        ret

;=====================================================================
; CHCP [nnn] - the active code page: 6601h says which, 6602h changes
;              it to another the country has tables for in COUNTRY.SYS.
;              The 16-bit COMMAND.COM has had the command since 0.60;
;              there was one code page then and nothing to change to.
;              6602h's 41h is a page DOS took and the screen has not
;              got (DISPLAY.SYS, nothing prepared for it): MS-DOS 6.22's
;              CHCP says so, on standard error, and the page is in use.
;=====================================================================
cmd_chcp:
        mov     esi,[arg_ptr]
        cmp     byte ptr [esi],0
        jne     chcp_set
        mov     ax,6601h
        int     21h
        jc      chcp_bad
        push    ebx
        mov     edx,OFFSET msg_codepage
        call    print
        pop     ebx
        movzx   eax,bx
        call    pdec1
        call    put_crlf
        ret
chcp_set:
        call    parse_num
        jc      chcp_bad
        cmp     byte ptr [esi],0        ; a number and nothing after it
        jne     chcp_bad
        cmp     eax,0FFFFh
        ja      chcp_bad
        mov     ebx,eax
        mov     ax,6602h
        int     21h
        jnc     chcp_out
        cmp     ax,41h
        jne     chcp_bad
        call    err_on
        mov     edx,OFFSET msg_cpnot
        call    print
        movzx   eax,bx
        call    pdec1
        mov     edx,OFFSET msg_cpnotall
        call    print
        call    err_off
chcp_out:
        ret
chcp_bad:
        mov     edx,OFFSET msg_badcp
        call    eprint
        ret

;=====================================================================
; TIME [/T | hh:mm[:ss[.hh]]] - shown, asked and answered as DATE is
; (NT 3.51's and NT 4.0's CMD.EXE, measured 2026-12-13).  THE TIME IS
; SHOWN IN THE COUNTRY'S FORM, by ptime_12, as COMMAND.COM's TIME and
; MS-DOS 6.22's show it (measured 2026-12-23, S61 m622DT1, m622DT2;
; AFTER-REVIEW item 61 N19): "Current time is  4:39:05.77p", or
; " 16:39:05.77" where the country keeps a 24-hour clock.  It was NT's
; 24-hour form whatever the country (ptime_now, PROMPT's $T), and
; "16:39:05" before 2026-12-13.  TIME /T is NT 4.0's short form,
; ptime_short: " 4:39p".
;=====================================================================
cmd_time:
        mov     esi,[arg_ptr]
        cmp     byte ptr [esi],0
        je      time_show
        call    is_slash_t
        jnc     time_t
        call    time_set
        jnc     time_out
time_again:
        mov     edx,OFFSET msg_badtime
        call    print
        jmp     short time_ask
time_t:
        call    ptime_short
        jmp     put_crlf
time_show:
        mov     edx,OFFSET msg_curtime
        call    print
        call    ptime_12
        call    put_crlf
time_ask:
        mov     edx,OFFSET msg_newtime
        call    print
        call    ask_line
        jc      time_out                ; Enter: the time stays
        call    time_set
        jc      time_again
time_out:
        ret

;---------------------------------------------------------------------
; time_set - hh:mm[:ss[.hh]] at ESI, set with 2Dh.  CF if it is not a
;            time.  The seconds and hundredths were dropped ("TIME
;            23:59:59.99" set 23:59:00.00), and a number was cut to its
;            low byte ("TIME 12:300" set 12:44); both are taken whole
;            now, and 2Dh says whether they make a time.  Seconds follow
;            ':', '.' or the country's separator, hundredths '.', ',' or
;            the country's decimal point - one digit is tenths.  '.'
;            BEFORE THE SECONDS IN EVERY COUNTRY: MS-DOS 6.22 takes
;            "13.06.00", "16.09.10.50" and "17:10.20" under 001, 044 and
;            049 as under 039 (measured 2026-12-24, SH61 m622T001-T358;
;            AFTER-REVIEW item 61 SD21); only a '.' country took them
;            here until then.  An a or p may follow, with an m or not,
;            as in COMMAND.COM (ptm_ap): p adds 12 to an hour below 12,
;            a makes 12 into 0.  Nothing but blanks may follow that, as
;            after a date (date_set): "TIME 4:39p" set 04:39 until
;            2026-12-13, was "Invalid time" until 2026-12-20, and is
;            16:39 now.
;
; THE MINUTES FOLLOW THE SAME SEPARATORS AS THE SECONDS (tsep_at), and
; '-', '/' and the rest are "Invalid time": MS-DOS 6.22 refuses "13-06",
; "14/07", "15,08", "16;09" and "17 10" in each of the 40 countries of
; COUNTRY.DEF (measured 2026-12-24, SH61 m622T6001-T6421; AFTER-REVIEW
; item 61 SD38).  The hours and minutes took DATE's separators (skip_sep)
; until then, '-' and '/' among them.
;
; AN HOUR ALONE, OR A SEPARATOR WITH NOTHING AFTER IT, IS A TIME: what is
; missing is 0.  MS-DOS 6.22 sets 10:00:00.00 for "TIME 10", 9:00 for
; "9:" and "6.", 8:19:00 for "8:19:", 7:20:30.00 for "7:20:30." and
; "7:20:30," in each of the 40 countries (measured 2026-12-24, SH61
; m622T6001-T6421, m622T7001-T7421; AFTER-REVIEW item 61 SD40).  Each was
; "Invalid time" until then.  What follows must still be an a or p and
; blanks (tms_go), so "17 10" and "13-06" stay "Invalid time".  An a or
; p goes straight after an hour alone: 6.22 sets 22:00 for "10p" under
; 001 and says "Invalid time" for "9 p" (SH61 m622T7B001), so tms_apat
; looks for one there with no blanks skipped.
;---------------------------------------------------------------------
time_set:
        call    parse_num
        jc      tms_bad
        mov     ecx,eax                 ; ECX = the hour
        xor     ebx,ebx                 ; EBX = the minute: none yet
        xor     edx,edx                 ; no seconds, no hundredths
        call    tsep_at
        jne     tms_apat                ; the hour alone
        inc     esi
        call    parse_num               ; (keeps EBX, ECX and EDX)
        jc      tms_go                  ; nothing after the separator
        mov     ebx,eax
        call    tsep_at
        jne     tms_go
        inc     esi
        call    parse_num
        jc      tms_go
        cmp     eax,255
        ja      tms_bad
        mov     dh,al                   ; DH = the seconds
        mov     al,[esi]
        cmp     al,'.'
        je      tms_hun
        cmp     al,','
        je      tms_hun
        cmp     al,[dec_pt]
        jne     tms_go
tms_hun:
        inc     esi                     ; past the point
        movzx   eax,byte ptr [esi]      ; tenths, if they are there
        sub     eax,'0'
        cmp     eax,9
        ja      tms_go
        imul    eax,10
        inc     esi
        mov     dl,al
        movzx   eax,byte ptr [esi]      ; and hundredths, if they are there
        sub     eax,'0'
        cmp     eax,9
        ja      tms_go
        add     dl,al
        inc     esi
        movzx   eax,byte ptr [esi]      ; a third digit is not a time
        sub     eax,'0'
        cmp     eax,9
        jbe     tms_bad
tms_go:
        call    skip_blanks             ; an a or p
tms_apat:
        mov     al,[esi]
        call    upcase
        cmp     al,'A'
        je      tms_ap
        cmp     al,'P'
        jne     tms_end
tms_ap:
        ; A 24-HOUR COUNTRY HAS NO a OR p: "TIME 1:02p" is "Invalid time"
        ; there, as MS-DOS 6.22 answers it (S61 m622DTG, SH61 m622N044-
        ; N049; AFTER-REVIEW item 61 S5).  It set 13:02 until 2026-12-23.
        cmp     byte ptr [clock24],0
        jne     tms_bad
        cmp     al,'A'
        je      tms_am
        cmp     ecx,12
        jae     tms_m
        add     ecx,12                  ; p: 1 to 11 are 13 to 23
        jmp     short tms_m
tms_am:
        cmp     ecx,12
        jne     tms_m
        xor     ecx,ecx                 ; a: 12 is 0
tms_m:
        inc     esi
        mov     al,[esi]
        call    upcase
        cmp     al,'M'
        jne     tms_end
        inc     esi
tms_end:
        call    skip_blanks             ; and the end of the line
        cmp     byte ptr [esi],0
        jne     tms_bad
        cmp     ecx,255
        ja      tms_bad
        cmp     ebx,255
        ja      tms_bad
        mov     ch,cl                   ; CH = hour
        mov     cl,bl                   ; CL = minute
        mov     ah,2Dh
        int     21h
        or      al,al
        jnz     tms_bad
        clc
        ret
tms_bad:
        stc
        ret

;---------------------------------------------------------------------
; tsep_at - ZF set when the character at ESI goes between hours, minutes
;           and seconds: ':' or '.' in every country, as MS-DOS 6.22's
;           TIME takes them (SH61 m622T001-T358, m622T6001-T6421), or
;           the country's own (never 0: cmd_entry keeps ':' for a 0).
;           AL = the character; every other register kept.
;---------------------------------------------------------------------
tsep_at:
        mov     al,[esi]
        cmp     al,':'
        je      tsa_out
        cmp     al,'.'
        je      tsa_out
        cmp     al,[time_sep]
tsa_out:
        ret

;---------------------------------------------------------------------
; is_slash_t - CF clear when the argument at ESI is /T or /t and
;              nothing but blanks after it.  Keeps every register.
;---------------------------------------------------------------------
is_slash_t:
        push    eax
        push    esi
        cmp     byte ptr [esi],'/'
        jne     ist_no
        mov     al,[esi+1]
        call    upcase
        cmp     al,'T'
        jne     ist_no
        add     esi,2
        call    skip_blanks
        cmp     byte ptr [esi],0
        jne     ist_no
        pop     esi
        pop     eax
        clc
        ret
ist_no:
        pop     esi
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; ask_line - the answer to DATE's or TIME's question: a line read with
;            0Ah into ask_buf, then the cursor to the next line, which
;            0Ah does not move it to.  ESI -> the line, ASCIIZ, past
;            blanks and a line feed left from the line before (0Ah
;            stops at a file's CR).  CF set when the line is empty.
;            STANDARD INPUT AT ITS END, OR NUL, IS ENTER: 0Ah would
;            wait there for a key that cannot come and the machine
;            would hang.  NT's CMD.EXE ends the question there too,
;            keeping the value (measured 2026-12-13).
;---------------------------------------------------------------------
ask_line:
        call    in_eof
        jc      akl_none
        mov     edx,OFFSET ask_buf
        mov     byte ptr [edx],ASK_MAX
        mov     byte ptr [edx+1],0
        mov     ah,0Ah
        int     21h
        call    put_crlf
        movzx   ecx,byte ptr [ask_buf+1]
        mov     byte ptr [ask_buf+2+ecx],0      ; CR -> NUL
        mov     esi,OFFSET ask_buf+2
akl_skip:
        mov     al,[esi]
        cmp     al,' '
        je      akl_step
        cmp     al,9
        je      akl_step
        cmp     al,10
        jne     akl_have
akl_step:
        inc     esi
        jmp     short akl_skip
akl_have:
        or      al,al
        jz      akl_empty
        clc
        ret
akl_none:
        call    put_crlf                ; where Enter's echo would be
akl_empty:
        stc
        ret

;---------------------------------------------------------------------
; in_eof - CF set when standard input can give nothing more: NUL, or a
;          file at its end (4406h answers 0 there).  Another device -
;          the console, a serial line - may still give a key: CF clear.
;          COMMAND.COM's in_eof, the same test.  Keeps every register.
;          One copy, shared with MEM (INC\CQPUT.INC).
;---------------------------------------------------------------------
        CQ_INEOF in_eof

;---------------------------------------------------------------------
; ptime_now   - the time as PROMPT's $T shows it, NT's way
;               ("%2d:%02d:%02d.%02d" in NT 4.0's CMD.EXE; "11:34:46.58"
;               measured in NT 3.51 and NT 4.0, 2026-12-13): 24-hour,
;               the hour in two columns - " 9:05:00.00" - with the
;               country's time separator and decimal point.
; ptime_12    - the time as TIME shows it: the same, but twelve-hour
;               with a or p - " 9:05:00.00a", "12:36:41.46p" - unless
;               the country keeps a 24-hour clock (pt_ampm).  COMMAND.COM's
;               put_time_12, and MS-DOS 6.22's TIME (S61 m622DT1).  THE
;               24-HOUR HOUR HAS THREE COLUMNS, "  9:04:59,94" and
;               " 13:04:59,98", where an a or p would have stood after
;               it, as 6.22 shows it (measured 2026-12-23, SH61 m622N044-
;               N049; AFTER-REVIEW item 61 S4); two until 2026-12-23.
; ptime_short - TIME /T, NT 4.0's "%2d:%02d%c" ("11:34a" measured):
;               hours and minutes only, as ptime_12 shows them.
; All three keep every register.
;---------------------------------------------------------------------
ptime_now:
        pushad
        mov     ah,2Ch
        int     21h                     ; CH hour, CL minute, DH second,
        xor     ebx,ebx                 ; DL hundredths; no a or p
        jmp     short ptl_show
ptime_12:
        pushad
        mov     ah,2Ch
        int     21h
        call    pt_ampm
        or      bl,bl                   ; a 24-hour clock: a blank first,
        jnz     ptl_show                ; the hour in three columns
        push    edx
        mov     dl,' '
        call    out_dl
        pop     edx
ptl_show:
        movzx   eax,ch
        call    pdec2b
        call    pt_tsep
        movzx   eax,cl
        call    pdec2
        call    pt_tsep
        movzx   eax,dh
        call    pdec2
        push    edx
        mov     dl,[dec_pt]
        call    out_dl
        pop     edx
        movzx   eax,dl
        call    pdec2
        jmp     short pt_ap

ptime_short:
        pushad
        mov     ah,2Ch
        int     21h
        call    pt_ampm
        movzx   eax,ch
        call    pdec2b
        call    pt_tsep
        movzx   eax,cl
        call    pdec2
pt_ap:
        or      bl,bl                   ; (ptime_now and ptime_12 end here
        jz      pts_out                 ; too, inside their own PUSHAD)
        mov     dl,bl
        call    out_dl
pts_out:
        popad
        ret

; pt_ampm - CH, the hour from 2Ch, made twelve-hour, with BL = 'a' or
;           'p'; or CH as it is and BL = 0 where the country keeps a
;           24-hour clock (38h, clock24).  Midnight and noon are 12.
pt_ampm:
        xor     ebx,ebx
        cmp     byte ptr [clock24],0
        jne     pta_out
        mov     bl,'a'
        cmp     ch,12
        jb      pta_am
        mov     bl,'p'
        sub     ch,12
pta_am:
        or      ch,ch
        jnz     pta_out
        mov     ch,12
pta_out:
        ret

pt_tsep:
        push    edx
        mov     dl,[time_sep]
        call    out_dl
        pop     edx
        ret

;=====================================================================
; PAUSE
;=====================================================================
; The words end their line before the key is waited for, and one more
; line end follows the key, as MS-DOS 6.22's PAUSE does and COMMAND.COM's
; (BUILTIN.INC cmd_pause): a ^C then shows at the start of the line, not
; after the words (AFTER-REVIEW item 59 N1).  The words had a blank after
; them, the cursor waited there, and one line end followed.
cmd_pause:
        mov     edx,OFFSET msg_pause
        call    print
        mov     ah,08h
        int     21h
        call    put_crlf
        ret

;=====================================================================
; REM
;=====================================================================
cmd_rem:
        ret

;=====================================================================
; EXIT - terminate; the kernel reloads a fresh interpreter.
;
; The permanent shell (the one started with /P) has nowhere to go
; back to, so it ignores EXIT entirely, exactly as MS-DOS does.
;=====================================================================
cmd_exit:
        cmp     byte ptr [perm_flag],0
        jne     exit_no
        mov     ax,4C00h
        int     21h                     ; no return
exit_no:
        ret

;=====================================================================
; ECHO [ON | OFF | text]
;=====================================================================
cmd_echo:
        mov     esi,[arg_ptr]
        cmp     byte ptr [esi],0
        je      echo_state

        mov     edi,esi
        call    word_is_on
        jnc     echo_on
        call    word_is_off
        jnc     echo_off

        ; ECHO text - measured from one delimiter past the verb, not
        ; from the first non-blank, so that the leading spaces batch
        ; files indent their output with actually come out
        mov     esi,[arg_raw]
        cmp     byte ptr [esi],0
        je      echo_text
        inc     esi
echo_text:
        call    print_asciiz
        call    put_crlf
        ret
echo_on:
        mov     byte ptr [echo_flag],1
        ret
echo_off:
        mov     byte ptr [echo_flag],0
        ret
;---------------------------------------------------------------------
; ECHO. - the one form that prints an empty line rather than the
;         state, and the reason batch files can produce blank output
;         at all.  Text may follow the dot with no space.
;---------------------------------------------------------------------
cmd_echodot:
        mov     esi,[arg_ptr]
        call    print_asciiz
        call    put_crlf
        ret

;---------------------------------------------------------------------
; od_dev - CF clear when standard output is a file or a device that is
;          not the console: PRN, AUX, NUL.  Asked once for each place
;          handle 1 points: [od_state] goes back to 0 at each command
;          line (exec_line) and whenever handle 1 changes (redir_apply,
;          redir_restore).  Every register kept.
;
; od_write - ECX bytes at EDX to such a file or device, with 40h: out_dl
;            and print send there with it rather than with 02h and 09h,
;            whose failures nobody can see.  Every register kept.
;
; A TAB GOES INTO A FILE AS A TAB.  02h and 09h turn it into blanks up to
; the next eighth column on the way to a file as well as to the screen
; (MS-DOS 6.22's kernel does too, SH61 m622T02); 6.22's COMMAND.COM
; writes with 40h, and ECHO a<tab>b > X.TXT leaves the tab in X.TXT
; (measured 2026-12-23, SH61 m622ET: ECHO, ECHO in IF and FOR, >>;
; AFTER-REVIEW item 61 SQ6).  Until then a file had blanks.  The
; console still gets 02h, which expands the tab on the screen.
;
; A WRITE THAT INT 24h'S FAIL ENDED ENDS THE COMMAND'S OUTPUT at the end
; of that line, as MS-DOS 6.22's COMMAND.COM stops (measured 2026-12-08,
; a printer that is off): after it only the line's end is tried - "ECHO
; X > PRN" asks twice, for "X" and for the line end, VER once, for its
; opening blank line - and then nothing more is written, and fail_note
; says "Fail on INT 24".  Until then a printer that was off was asked
; about once a character: ECHO X > PRN asked three times, VER > PRN
; twenty.  The console goes as it always did; a file goes this way too
; since the tab change above.
;---------------------------------------------------------------------
od_dev:
        cmp     byte ptr [od_state],0
        jne     odd_known
        pushad
        mov     byte ptr [od_state],1
        mov     ax,4400h
        mov     ebx,1
        int     21h
        jc      odd_set
        test    dl,80h
        jz      odd_40h                 ; a file
        test    dl,02h
        jnz     odd_set                 ; the console
odd_40h:
        mov     byte ptr [od_state],2
odd_set:
        popad
odd_known:
        cmp     byte ptr [od_state],2
        je      odd_yes
        stc
        ret
odd_yes:
        clc
        ret

od_write:
        cmp     byte ptr [err_out],0
        jne     odw_err
        cmp     byte ptr [od_stop],0
        jne     odw_out
        jecxz   odw_out
        pushad
        lea     esi,[edx+ecx]           ; ESI -> past the last byte
        cmp     byte ptr [od_fail],0
        je      odw_go
        cmp     byte ptr [esi-1],10     ; after a Fail only the line end
        jne     odw_done                ; is tried
odw_go:
        mov     ebx,1
        mov     ah,40h
        int     21h
        jnc     odw_wrote
        mov     byte ptr [od_fail],1
odw_wrote:
        cmp     byte ptr [od_fail],0
        je      odw_done
        cmp     byte ptr [esi-1],10     ; the line is finished
        jne     odw_done
        xor     esi,esi
        call    fail_note
        jc      odw_stop
        mov     byte ptr [od_fail],0    ; not a Fail: output goes on
        jmp     short odw_done
odw_stop:
        mov     byte ptr [od_stop],1
odw_done:
        popad
odw_out:
        ret
odw_err:                                ; standard error (eprint): as it
        jecxz   odw_out                 ; goes, a Fail stopping nothing -
        pushad                          ; it is where a Fail is said
        mov     ebx,2
        mov     ah,40h
        int     21h
        popad
        ret

; od_reset - standard output may point somewhere else now (od_dev), and
;            its output is on again; and what is written goes there, not
;            to standard error (err_on).  Every register kept.
od_reset:
        mov     byte ptr [od_state],0
        mov     byte ptr [od_fail],0
        mov     byte ptr [od_stop],0
        mov     byte ptr [err_out],0
        ret

;---------------------------------------------------------------------
; eprint  - the '$' message at EDX on standard error.
; err_on  - what print, print_asciiz, out_dl and put_crlf write from
;           now goes to standard error, until err_off.
;
; THE COMMANDS' ERRORS GO TO STANDARD ERROR, message by message where
; MS-DOS 6.22's COMMAND.COM does (measured 2026-12-12, KBIG's ERR2 runs
; with handle 1 and handle 2 in two files): "Bad command or file name",
; "File not found", "Access denied", "Invalid drive specification",
; "Syntax error", COPY's "Overwrite X (Yes/No/All)?" and the answer to
; it, and the rest of the command errors.  "Invalid date", "Invalid
; time" and CTTY's "Invalid device" stay on standard output, where 6.22
; writes them, and so do the questions DEL and PAUSE ask, and DOSKEY's
; messages (6.22's DOSKEY.COM writes them there).  An error 6.22 does
; not have goes to standard error.  Until then every message went to
; standard output, and "DIR X > LIST.TXT" left "File not found" in the
; file instead of on the screen.  Every register kept.
;---------------------------------------------------------------------
eprint:
        call    err_on
        call    print
err_off:
        mov     byte ptr [err_out],0
        ret
err_on:
        mov     byte ptr [err_out],1
        ret

;---------------------------------------------------------------------
; ask59 - AX = the extended error 59h holds (the last call that failed);
;         every other register kept.
;---------------------------------------------------------------------
ask59:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        push    ebp
        mov     ah,59h
        xor     ebx,ebx
        int     21h
        pop     ebp
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; fail_note - after a call that failed: when it failed because INT 24h
;             was answered Fail (59h: ERR_FAIL24), "Fail on INT 24" on
;             STDERR - with " - " and the name at ESI after it when ESI
;             is not 0 - and CF set.  CF clear: some other error, and
;             nothing said.  MS-DOS 6.22's COMMAND.COM reports a Fail the
;             same way after ECHO, COPY and MD (measured 2026-12-08), in
;             those words: "Fail on INT 24 - A:\X" (NAMES.TXT part 2).  It
;             said "Stopped by Fail" until 2026-12-23 (AFTER-REVIEW item
;             61 SQ1).  Every register kept.
;
;             A NETWORK DRIVE WHOSE SERVER IS GONE (A10, 2026-12-08): the
;             kernel answers each call with one of its own codes (5, 3,
;             18) and keeps the redirector's 54 for 59h, as MS-DOS does
;             under Windows for Workgroups (KERN3\A10-INTERFACE.TXT).  The
;             command's own message would say "Access denied" or "File
;             not found" of a file that may well be there; 59h's 54 is
;             said instead (msg_netgone, no name), on standard error
;             where that message would have gone, and [fn_net] is set.
;---------------------------------------------------------------------
fail_note:
        pushad
        call    ask59
        cmp     ax,ERR_NETBUSY          ; 54: the network drive's server is
        je      fno_net                 ; gone (A10, above)
        cmp     ax,ERR_FAIL24
        jne     fno_not
        mov     esi,OFFSET msg_failed
        call    ce_puts
        mov     esi,[esp+4]             ; the saved ESI (pushad's slot)
        or      esi,esi
        jz      fno_end
        push    esi
        mov     esi,OFFSET msg_faildash
        call    ce_puts
        pop     esi
        call    ce_puts
fno_end:
        mov     esi,OFFSET ce_crlf
        call    ce_puts
        popad
        stc
        ret
fno_net:
        ; where the command's own message would have gone: standard
        ; error, as this shell's errors go (eprint) - and with no name
        ; and no more from the command: MS-DOS 6.22's COMMAND.COM says
        ; its "Extended Error 54" alone after DIR's volume line, TYPE,
        ; COPY (no count), DEL, REN, MD, RD and CD (measured under
        ; Windows for Workgroups, 2026-12-08)
        call    err_on
        mov     esi,OFFSET msg_netgone
        call    print_asciiz
        call    put_crlf
        call    err_off
        mov     byte ptr [fn_net],1     ; (COPY: no count after it)
        popad
        stc
        ret
fno_not:
        popad
        clc
        ret

echo_state:
        mov     edx,OFFSET msg_echois
        call    print
        cmp     byte ptr [echo_flag],0
        je      echo_soff
        mov     edx,OFFSET msg_on
        jmp     short echo_sprint
echo_soff:
        mov     edx,OFFSET msg_off
echo_sprint:
        call    print
        call    put_crlf
        ret

;=====================================================================
; BREAK [ON | OFF] - the kernel's extended Ctrl-C checking, through
;                    21h/33h.  It used to be a byte in here that
;                    nothing read, so BREAK ON said it was on and was
;                    not.  The answer is shown as the kernel gives it.
;=====================================================================
cmd_break:
        mov     ax,3300h
        int     21h
        mov     [break_flag],dl
        mov     ecx,OFFSET break_flag
        mov     edx,OFFSET msg_breakis
        call    onoff_common
        mov     dl,[break_flag]
        mov     ax,3301h
        int     21h
        ret

;=====================================================================
; VERIFY [ON | OFF] - the kernel's verify flag, through 54h and 2Eh, as
;                     BREAK goes through 33h.  It was a byte in here
;                     that nothing read, while COPY /V and every program
;                     asking 54h saw the kernel's.
;=====================================================================
cmd_verify:
        mov     ah,54h
        int     21h
        mov     [verify_flag],al
        mov     ecx,OFFSET verify_flag
        mov     edx,OFFSET msg_verifyis
        call    onoff_common
        mov     al,[verify_flag]
        mov     ah,2Eh
        int     21h
        ret

onoff_common:
        mov     esi,[arg_ptr]
        cmp     byte ptr [esi],0
        je      onoff_show
        mov     edi,esi
        call    word_is_on
        jnc     onoff_on
        call    word_is_off
        jnc     onoff_off
        mov     edx,OFFSET msg_badparm
        call    eprint
        ret
onoff_on:
        mov     byte ptr [ecx],1
        ret
onoff_off:
        mov     byte ptr [ecx],0
        ret
onoff_show:
        call    print
        cmp     byte ptr [ecx],0
        je      onoff_soff
        mov     edx,OFFSET msg_on
        jmp     short onoff_sprint
onoff_soff:
        mov     edx,OFFSET msg_off
onoff_sprint:
        call    print
        call    put_crlf
        ret

;=====================================================================
; SET [NAME=value] - and PATH / PROMPT, which are env vars in disguise
;=====================================================================
cmd_path:
        mov     esi,[arg_ptr]
        cmp     byte ptr [esi],0
        je      path_show

        ; "PATH;" (or "PATH ;") clears the search path, as DOS has
        ; always had it - the verb scanner ends a verb at ';' without
        ; eating it, so both spellings arrive here the same way.
        cmp     byte ptr [esi],';'
        jne     path_set
        cmp     byte ptr [esi+1],0
        jne     path_set
        mov     esi,OFFSET lit_pathdel   ; "PATH=" - env_set deletes
        call    env_set
        ret

path_set:
        mov     edi,OFFSET set_scratch
        mov     byte ptr [edi],'P'
        mov     byte ptr [edi+1],'A'
        mov     byte ptr [edi+2],'T'
        mov     byte ptr [edi+3],'H'
        mov     byte ptr [edi+4],'='
        add     edi,5
        jmp     set_build
path_show:
        mov     esi,OFFSET name_path
        call    env_find
        jc      path_none
        push    esi                     ; DOS echoes it back in the
        mov     edx,OFFSET msg_pathis   ; form you would type
        call    print
        pop     esi
        call    print_asciiz
        call    put_crlf
        ret
path_none:
        mov     edx,OFFSET msg_nopath
        call    print
        ret

cmd_prompt:
        mov     esi,[arg_ptr]
        mov     edi,OFFSET set_scratch
        mov     byte ptr [edi],'P'
        mov     byte ptr [edi+1],'R'
        mov     byte ptr [edi+2],'O'
        mov     byte ptr [edi+3],'M'
        mov     byte ptr [edi+4],'P'
        mov     byte ptr [edi+5],'T'
        mov     byte ptr [edi+6],'='
        add     edi,7
        ; PAST THE '=' ALREADY, so the text goes in as typed.  It went
        ; in folded, and the $ codes did not care, but ANSI.SYS does:
        ; $E[1;33M is no colour at all and prints an M.  MS-DOS keeps
        ; PROMPT text exactly, and so does SET PROMPT=.
        mov     bl,1
        jmp     sb_lp                   ; empty arg deletes = default

cmd_set:
        mov     esi,[arg_ptr]
        cmp     byte ptr [esi],0
        jne     set_assign

        ; no argument: list the environment
        mov     esi,OFFSET env_blk
set_list:
        cmp     byte ptr [esi],0
        je      set_done
        call    print_asciiz
        call    put_crlf
set_skip:
        lodsb
        or      al,al
        jnz     set_skip
        jmp     short set_list
set_done:
        ret

set_assign:
        mov     edi,OFFSET set_scratch
set_build:
        ; copy "NAME=value" (name uppercased) into set_scratch at EDI
        ;
        ; AS FAR AS set_scratch GOES, and the longest line a batch file
        ; can hold (BAT_LINE) fits.  It stopped at 120 bytes after the
        ; '=' or PATH= or PROMPT= was in, so the longest SET 6.22 takes,
        ; 127 characters with blanks at the end, lost them (SH61 m622S5;
        ; AFTER-REVIEW item 61 SD23).
        mov     bl,0                    ; before the '='
sb_lp:
        mov     al,[esi]
        or      al,al
        jz      sb_end
        or      bl,bl
        jnz     sb_store               ; past '=': verbatim
        cmp     al,'='
        jne     sb_up
        mov     bl,1
        jmp     short sb_store
sb_up:
        call    upcase
sb_store:
        mov     ecx,edi                 ; ECX = how far in, the NUL's room
        sub     ecx,OFFSET set_scratch  ; kept
        cmp     ecx,SCRATCH_MAX - 1
        jae     sb_end
        mov     [edi],al
        inc     edi
        inc     esi
        jmp     short sb_lp
sb_end:
        mov     byte ptr [edi],0
        mov     esi,OFFSET set_scratch
        call    env_set
        jc      sb_full
        ret
sb_full:
        mov     edx,OFFSET msg_envfull
        call    eprint
        ret

;=====================================================================
; MD / MKDIR
;=====================================================================
cmd_md:
        call    need_arg
        jc      md_out
        mov     edx,esi
        mov     ah,39h
        int     21h
        jc      md_fail
md_out:
        ret
md_fail:
        call    fail_note               ; answered Fail: "Fail on INT 24 -
        jc      md_out                  ; A:\X", as 6.22 names it
        mov     edx,OFFSET msg_mdfail
        call    eprint
        ret

;=====================================================================
; CD / CHDIR - change, or show the current directory
;=====================================================================
cmd_cd:
        mov     esi,[arg_ptr]
        cmp     byte ptr [esi],0
        je      cd_show
        call    unquote_arg

        ; "X:" AND NOTHING ELSE ASKS FOR X:'S DIRECTORY.  MS-DOS 6.22's
        ; CD D: answers "D:\KBTEST\SUB", and CD of a drive that is not
        ; there "Invalid drive specification" (measured 2026-12-12), as
        ; Windows NT's shell and COMMAND.COM do.  Until 2026-12-12 this
        ; gave "D:" to 3Bh, which changed nothing and printed nothing.
        ; Quoted, "D:" is the same here (unquote_arg), as it is to NT's.
        mov     al,[esi]
        call    upcase
        sub     al,'A'
        cmp     al,LASTDRIVE
        jae     cd_set
        cmp     byte ptr [esi+1],':'
        jne     cd_set
        lea     edx,[esi+2]
cd_tail:
        mov     ah,[edx]                ; blanks may follow, nothing else
        inc     edx
        cmp     ah,' '
        je      cd_tail
        cmp     ah,9
        je      cd_tail
        or      ah,ah
        jnz     cd_set
        inc     al                      ; 1 = A:
        call    put_drvcwd
        jc      cd_nodrive
        call    put_crlf
        ret
cd_nodrive:
        mov     edx,OFFSET msg_baddrv
        call    eprint
        ret
cd_set:
        mov     edx,esi
        mov     ah,3Bh
        int     21h
        jc      cd_fail
        ret
cd_fail:
        call    fail_note               ; a network server that is gone
        jc      cd_failed
        mov     edx,OFFSET msg_cdfail
        call    eprint
cd_failed:
        ret
cd_show:
        call    put_cwd
        call    put_crlf
        ret

;=====================================================================
; RD / RMDIR
;=====================================================================
cmd_rd:
        call    need_arg
        jc      rd_out
        mov     edx,esi
        mov     ah,3Ah
        int     21h
        jc      rd_fail
rd_out:
        ret
rd_fail:
        call    fail_note               ; a network server that is gone
        jc      rd_out
        mov     edx,OFFSET msg_rdfail
        call    eprint
        ret

;---------------------------------------------------------------------
; put_cwd - print "X:\PATH"
;---------------------------------------------------------------------
;---------------------------------------------------------------------
; arg_drive - look for a leading "X:" on the first argument.
;             [dir_drv] = 1-based drive for INT 21h/36h (0 = default),
;             EDX -> the "\*.*" root pattern on that drive, for the
;             volume-label search.  The argument's quotes come off
;             first (unquote_arg) and [arg_ptr] is left on the bare
;             text, for DIR's listing after it.
;
; THE QUOTES COME OFF HERE.  "X:" is read from the first two characters,
; and DIR "D:\Long Name" and VOL "D:" start with a quote: the label, and
; DIR's free space, were the current drive's until 2026-12-12.
;---------------------------------------------------------------------
arg_drive:
        push    eax
        push    esi
        mov     byte ptr [dir_drv],0
        mov     edx,OFFSET pat_root
        mov     esi,[arg_ptr]
        call    unquote_arg
        mov     [arg_ptr],esi
        cmp     byte ptr [esi+1],':'
        jne     ad_out
        mov     al,[esi]
        call    upcase
        sub     al,'A'
        cmp     al,LASTDRIVE            ; and NOT a number of its own
        jae     ad_out
        mov     ah,al
        add     ah,'A'
        mov     [dir_lbl],ah            ; patch the pattern's drive letter
        inc     al
        mov     [dir_drv],al
        mov     edx,OFFSET dir_lbl
ad_out:
        pop     esi
        pop     eax
        ret

;---------------------------------------------------------------------
; put_dcwd - like put_cwd, but for the drive found by arg_drive: the
;            DIR header should name the drive being listed, not the
;            one we happen to stand on.
;---------------------------------------------------------------------
put_dcwd:
        push    eax
        mov     al,[dir_drv]
        call    put_drvcwd
        pop     eax
        ret

put_cwd:
        push    eax
        xor     al,al                   ; the current drive
        call    put_drvcwd
        pop     eax
        ret

;---------------------------------------------------------------------
; put_drvcwd - print "X:\PATH" for the drive in AL (1 = A:, 0 = the
;              current drive).  CF: 47h knows no such drive, and
;              nothing is printed.  AL is lost.
;
; 47h IS ASKED FIRST.  put_cwd and put_dcwd printed "X:\" and then
; whatever 47h left in cwd_buf - on a drive 47h refused, the path of
; the last drive that had one.  CD X: (cmd_cd) needs to know before a
; character goes out.
;---------------------------------------------------------------------
put_drvcwd:
        push    edx
        push    esi
        or      al,al
        jnz     pdc_have
        mov     ah,19h
        int     21h
        inc     al                      ; 1 = A:
pdc_have:
        mov     dl,al
        mov     dh,al                   ; DH = the drive, for the letter
        mov     esi,OFFSET cwd_buf
        mov     ah,47h
        int     21h
        jc      pdc_out
        mov     dl,dh
        add     dl,'A'-1
        call    out_dl
        mov     dl,':'
        call    out_dl
        mov     dl,'\'
        call    out_dl
        mov     esi,OFFSET cwd_buf
        call    print_asciiz
        clc
pdc_out:
        pop     esi
        pop     edx
        ret

;=====================================================================
; Environment block routines
;
; env_blk: back-to-back ASCIIZ "NAME=value" strings, empty string ends.
;=====================================================================

;---------------------------------------------------------------------
; env_find - ESI -> variable name (ASCIIZ, caller-uppercased).
;            CF clear: ESI -> its value text.  CF set: not defined.
;---------------------------------------------------------------------
env_find:
        push    ebx
        push    edi
        mov     ebx,OFFSET env_blk
ef_entry:
        cmp     byte ptr [ebx],0
        je      ef_miss
        push    esi
        mov     edi,ebx
ef_cmp:
        mov     al,[esi]
        or      al,al
        jz      ef_nameend
        cmp     al,[edi]
        jne     ef_next
        inc     esi
        inc     edi
        jmp     short ef_cmp
ef_nameend:
        cmp     byte ptr [edi],'='
        jne     ef_next
        pop     esi
        lea     esi,[edi+1]
        pop     edi
        pop     ebx
        clc
        ret
ef_next:
        pop     esi
ef_skip:
        mov     al,[ebx]
        inc     ebx
        or      al,al
        jnz     ef_skip
        jmp     short ef_entry
ef_miss:
        pop     edi
        pop     ebx
        stc
        ret

;---------------------------------------------------------------------
; env_set - ESI -> "NAME=value" (or "NAME=" to delete).  Replaces any
;           existing entry.  CF set if the block is full.
;---------------------------------------------------------------------
env_set:
        pushad

        ; find and remove an existing entry with this name
        mov     ebx,OFFSET env_blk
es_scan:
        cmp     byte ptr [ebx],0
        je      es_removed
        push    esi
        mov     edi,ebx
es_cmp:
        mov     al,[esi]
        cmp     al,'='
        je      es_nameend
        cmp     al,[edi]
        jne     es_next
        inc     esi
        inc     edi
        jmp     short es_cmp
es_nameend:
        cmp     byte ptr [edi],'='
        je      es_kill
es_next:
        pop     esi
es_walk:                                ; step EBX past the current entry
        mov     al,[ebx]
        inc     ebx
        or      al,al
        jnz     es_walk
        jmp     short es_scan

es_kill:
        pop     esi
        ; slide the rest of the block down over the doomed entry
        push    esi
        mov     edi,ebx                 ; EDI = hole start
        mov     esi,ebx
es_measure:
        lodsb                           ; ESI ends up past the entry
        or      al,al
        jnz     es_measure
        ; THE LAST ENTRY'S REMOVAL READ PAST THE END: the empty string
        ; that ends the block was moved down, and then the bytes after
        ; it were read as entries until two NULs came - old ones from a
        ; longer block, up to past env_blk (2026-12-24, SH61 round 8;
        ; bm_off takes the last entry out after each XCOPY or MOVE a
        ; batch file runs).  The end is looked for before each entry now.
es_slnext:
        cmp     byte ptr [esi],0        ; the empty string: the end
        je      es_slend
es_slide:
        mov     al,[esi]
        mov     [edi],al
        inc     edi
        inc     esi
        or      al,al
        jnz     es_slide                ; keep going inside a string
        jmp     short es_slnext
es_slend:
        mov     word ptr [edi],0        ; two, for a block left empty:
        pop     esi                     ; 4Bh copies up to two NULs

es_removed:
        ; nothing to add if the value part is empty
        push    esi
es_vfind:
        lodsb
        or      al,al
        jz      es_vnone                ; malformed - treat as delete
        cmp     al,'='
        jne     es_vfind
        cmp     byte ptr [esi],0
        je      es_vnone                ; "NAME=" - delete only
        pop     esi

        ; find the end of the block and append
        mov     edi,OFFSET env_blk
es_end:
        cmp     byte ptr [edi],0
        je      es_have_end
es_end2:
        mov     al,[edi]
        inc     edi
        or      al,al
        jnz     es_end2
        jmp     short es_end
es_have_end:
        ; room?  need strlen(new)+1 plus the terminator
        push    esi
        mov     ecx,0
es_len:
        lodsb
        inc     ecx
        or      al,al
        jnz     es_len
        pop     esi
        mov     eax,edi
        add     eax,ecx
        inc     eax
        cmp     eax,[env_lim]
        jae     es_full
es_copy:
        lodsb
        stosb
        or      al,al
        jnz     es_copy
        mov     byte ptr [edi],0        ; new end-of-block
        popad
        clc
        ret
es_vnone:
        pop     esi
        popad
        clc
        ret
es_full:
        popad
        stc
        ret

;---------------------------------------------------------------------
; pr_linestart - the line end that comes before a prompt.
;
; MS-DOS 6.22's COMMAND.COM writes one before the prompt after every line
; that ran, and none after an empty line (measured 2026-12-09, SHELL3
; q\m6p1).  It does not look at the cursor: output that ended its own
; line gets a blank line under it (VER, ECHO, DIR > file, CLS - whose
; prompt is on the screen's second line), and output that did not - a
; program's, a TYPE's, even one written through the BIOS - gets its
; prompt on the next line.  pr_owed is that debt (main_loop).
;
; To that, the owner's rule (2026-12-09): a prompt on the console also
; starts on a new line when the cursor is not at the start of one.  It
; matters where 6.22 owed nothing: a batch file that ran with ECHO OFF
; and left its last line open, where 6.22 put the prompt right after
; it.  Only on the console, because the cursor says nothing about a
; file that standard output was sent to.  Every register kept.
;---------------------------------------------------------------------
pr_linestart:
        push    eax
        push    ebx
        push    edx
        cmp     byte ptr [pr_owed],0
        je      pls_col
        mov     byte ptr [pr_owed],0
        jmp     short pls_crlf
pls_col:
        mov     ax,4400h                ; standard output: the console?
        mov     ebx,1
        int     21h
        jc      pls_out
        and     dl,82h                  ; a device, and the console output
        cmp     dl,82h
        jne     pls_out
        mov     ax,0F001h               ; where is the cursor?
        int     21h
        or      dl,dl
        jz      pls_out                 ; at the start of a line
pls_crlf:
        call    put_crlf
pls_out:
        pop     edx
        pop     ebx
        pop     eax
        ret

;=====================================================================
; The prompt.  PROMPT codes: $P path, $N drive, $G > $L < $B | $Q =
; $D date, $T time, $V version, $H backspace, $_ newline, $E escape,
; $$ dollar.  That is the whole MS-DOS 6.22 set.  Default $P$G.
;=====================================================================
put_prompt:
        call    ob_end                  ; (nothing is ever left collecting
                                        ; by the time a prompt is due)
        call    err_off                 ; (nor left on standard error by a
                                        ; ^C in the middle of a message)
        call    pr_linestart
        mov     esi,OFFSET name_prompt
        call    env_find
        jnc     pp_have
        mov     esi,OFFSET dflt_prompt
pp_have:
pp_lp:
        lodsb
        or      al,al
        jz      pp_done
        cmp     al,'$'
        je      pp_code
        mov     dl,al
        call    out_dl
        jmp     short pp_lp
pp_code:
        lodsb
        or      al,al
        jz      pp_done
        call    upcase
        cmp     al,'P'
        je      pp_path
        cmp     al,'N'
        je      pp_drive
        cmp     al,'G'
        je      pp_gt
        cmp     al,'L'
        je      pp_lt
        cmp     al,'B'
        je      pp_bar
        cmp     al,'Q'
        je      pp_eq
        cmp     al,'D'
        je      pp_date
        cmp     al,'T'
        je      pp_time
        cmp     al,'_'
        je      pp_nl
        cmp     al,'E'
        je      pp_esc
        cmp     al,'H'
        je      pp_bs
        cmp     al,'V'
        je      pp_ver
        cmp     al,'$'
        je      pp_dollar
        jmp     short pp_lp             ; unknown code: swallowed

pp_path:
        push    esi
        call    put_cwd
        pop     esi
        jmp     short pp_lp
pp_drive:
        call    pp_put_drive
        jmp     short pp_lp
pp_gt:
        mov     dl,'>'
        jmp     short pp_ch
pp_lt:
        mov     dl,'<'
        jmp     short pp_ch
pp_bar:
        mov     dl,'|'
        jmp     short pp_ch
pp_eq:
        mov     dl,'='
        jmp     short pp_ch
pp_esc:
        mov     dl,27
        jmp     short pp_ch
pp_bs:
        ; BACKSPACE, SPACE, BACKSPACE, as MS-DOS's $H prints it: a
        ; backspace alone only moves the cursor, on the kernel's console
        ; (since 2026-12-09, as on 6.22) and on ANSI.SYS alike
        mov     dl,8
        call    out_dl
        mov     dl,' '
        call    out_dl
        mov     dl,8
        jmp     short pp_ch
pp_dollar:
        mov     dl,'$'
pp_ch:
        call    out_dl
        jmp     pp_lp
pp_nl:
        call    put_crlf
        jmp     pp_lp
pp_date:
        push    esi
        call    pdate_now
        pop     esi
        jmp     pp_lp
pp_time:
        ; NT's $T is TIME's time, hundredths and all (NT 3.51 and NT
        ; 4.0, measured 2026-12-13: "11:34:46.58"); it was "11:34"
        call    ptime_now
        jmp     pp_lp
pp_ver:
        ; the same question VER asks, and the same answer: the KERNEL's
        ; version, not the interpreter's idea of it
        push    esi
        mov     edx,OFFSET msg_ver1
        call    print
        mov     ax,0F100h
        int     21h
        jc      ppv_out                 ; no answer, nothing to show
        movzx   eax,bh
        call    pdec1
        mov     dl,'.'
        call    out_dl
        movzx   eax,bl
        call    pdec1
ppv_out:
        pop     esi
        jmp     pp_lp

pp_done:
        ret

pp_put_drive:
        push    esi
        mov     ah,19h
        int     21h
        add     al,'A'
        mov     dl,al
        call    out_dl
        pop     esi
        ret

;=====================================================================
; Helpers
;=====================================================================

; print - 21h/09h on the '$' string at EDX; with [err_out] set, 40h to
;         standard error (eprint)
print:
        cmp     byte ptr [err_out],0
        jne     pr_dev                  ; standard error: od_write sends it
        cmp     byte ptr [ob_on],0
        jne     pr_buf
        call    od_dev
        jnc     pr_dev
        push    eax
        mov     ah,09h
        int     21h
        pop     eax
        ret
pr_dev:
        push    ecx
        xor     ecx,ecx
pr_len:
        cmp     byte ptr [edx+ecx],'$'
        je      pr_write
        inc     ecx
        jmp     short pr_len
pr_write:
        call    od_write                ; the string in one write
        pop     ecx
        ret
pr_buf:
        push    edx
        push    esi
        mov     esi,edx
pr_lp:
        mov     dl,[esi]
        cmp     dl,'$'
        je      pr_done
        call    out_dl
        inc     esi
        jmp     short pr_lp
pr_done:
        pop     esi
        pop     edx
        ret

;---------------------------------------------------------------------
; out_dl - the character in DL to standard output, as 21h/02h sends it.
;
; DIR'S OUTPUT TO A FILE OR A PIPE IS WRITTEN A BUFFER AT A TIME.  A
; row was forty to sixty calls of 02h and 09h, a character or a few
; each, and when standard output is a file every one of them is a
; write through the handle layer: DIR /S > LIST.TXT of ten thousand
; files was half a million writes.  While ob_on is set this routine
; and print put the characters in ob_buf, and ob_flush writes it with
; one 40h when it is full and when DIR is done.  The bytes in the file
; are the same bytes.  ON THE CONSOLE NOTHING CHANGES: ob_begin leaves
; ob_on clear for a device, so that ^C, ^S and tabs are the kernel's
; character by character, as they were.
;
; Every 02h in this file comes through here, so that nothing DIR calls
; can write past the buffer and land in front of what is waiting in
; it.  With ob_on clear the registers are left exactly as 02h left
; them; with it set, EAX is kept.
;---------------------------------------------------------------------
OB_SIZE         EQU     512

out_dl:
        cmp     byte ptr [err_out],0
        jne     odl_dev                 ; standard error: od_write sends it
        cmp     byte ptr [ob_on],0
        jne     odl_buf
        call    od_dev
        jnc     odl_dev
        mov     ah,02h
        int     21h
        ret
odl_dev:
        push    ecx
        push    edx
        mov     [od_byte],dl
        mov     edx,OFFSET od_byte
        mov     ecx,1
        call    od_write
        pop     edx
        pop     ecx
        mov     al,dl                   ; as 02h leaves it
        ret
odl_buf:
IFDEF CMD_BRKTEST
IF CMD_BRKTEST EQ 2
        inc     dword ptr [tst_n]       ; test build: ^C after 3,000
        cmp     dword ptr [tst_n],3000  ; characters of a DIR to a file
        jne     odl_notst
        call    tst_break
odl_notst:
ENDIF
ENDIF
        push    ebx
        mov     ebx,[ob_n]
        mov     [ob_buf+ebx],dl
        inc     ebx
        mov     [ob_n],ebx
        cmp     ebx,OB_SIZE
        pop     ebx
        jb      odl_out
        call    ob_flush
odl_out:
        ret

IFDEF CMD_BRKTEST
;---------------------------------------------------------------------
; A TEST BUILD ONLY (wasm -dCMD_BRKTEST=1 or =2; BUILD.CMD defines
; neither, and then none of this is assembled).  tst_break presses
; Ctrl+C from inside the shell, as the keyboard would (21h/F1h AL=23h
; takes scan codes), and then types CHK and Enter for the prompt the
; break ends at - so that a ^C can land in the middle of a GOTO's
; search (=1, at its 200th line) or of a DIR to a file (=2, at its
; 3,000th character) with nobody at the keyboard, and CHK.BAT can then
; look at what was left behind.
;---------------------------------------------------------------------
tst_break:
        pushad
        mov     esi,OFFSET tst_keys
tsb_lp:
        mov     dl,[esi]
        inc     esi
        or      dl,dl
        jz      tsb_out
        mov     ax,0F123h
        int     21h
        jmp     short tsb_lp
tsb_out:
        popad
        ret
tst_keys    db  1Dh,2Eh,0AEh,9Dh                        ; Ctrl+C
            db  2Eh,0AEh,23h,0A3h,25h,0A5h,1Ch,9Ch,0    ; C H K Enter
tst_n       dd  0
ENDIF

;--- ob_begin - DIR is starting: its output is collected if standard
;--- output is not a device.  ob_end - DIR is done, however it ended:
;--- what is waiting is written and the collecting stops.  ob_flush -
;--- what is waiting is written.  All registers preserved.
ob_begin:
        pushad
        mov     byte ptr [ob_on],0
        mov     byte ptr [ob_dead],0
        mov     dword ptr [ob_n],0
        mov     ax,4400h
        mov     ebx,1
        int     21h
        jc      obb_out
        test    dl,80h
        jnz     obb_out                 ; the console, or another device
        mov     byte ptr [ob_on],1
obb_out:
        popad
        ret

ob_end:
        call    ob_flush
        mov     byte ptr [ob_on],0
        ret

;
; A WRITE THAT INT 24h'S FAIL ENDED ENDS DIR'S OUTPUT, as it ends a
; command's output to a device (od_write): fail_note says "Stopped by
; Fail" and nothing more is written - DIR goes to its end without a
; word.  MS-DOS 6.22's DIR to a write-protected diskette stops after
; its first failed write too (measured 2026-12-22, S61 m622WF:
; "Fail on INT 24"; AFTER-REVIEW item 61 S7).  Until 2026-12-23 every
; 512-byte piece was asked about again and DIR went on.
ob_flush:
        pushad
        mov     ecx,[ob_n]
        jecxz   obf_out
        mov     dword ptr [ob_n],0
        cmp     byte ptr [ob_dead],0
        jne     obf_out                 ; dropped: a Fail stopped DIR
        mov     edx,OFFSET ob_buf
        mov     ebx,1
        mov     ah,40h
        int     21h
        jnc     obf_out
        xor     esi,esi
        call    fail_note               ; CF: a Fail, and said
        jnc     obf_out
        mov     byte ptr [ob_dead],1
obf_out:
        popad
        ret

;--- del_askp - DEL /P's question about the file in del_path.  ask_yn -
;--- the '$' question at EDX, a key, a new line.  ZF set when the
;--- answer was Y or y; AL = the key in upper case.  DEL asked the
;--- same way in three places.
del_askp:
        mov     esi,OFFSET del_path
        call    print_asciiz
        mov     edx,OFFSET msg_delq
ask_yn:
        call    print
        mov     ah,01h
        int     21h
        call    put_crlf
        call    upcase
        cmp     al,'Y'
        ret

; print_asciiz - the NUL-terminated string at ESI
print_asciiz:
        push    eax
        push    edx
        push    esi
pa_lp:
        mov     dl,[esi]
        or      dl,dl
        jz      pa_done
        call    out_dl
        inc     esi
        jmp     short pa_lp
pa_done:
        pop     esi
        pop     edx
        pop     eax
        ret

put_crlf:
        push    edx
        mov     edx,OFFSET msg_crlf
        call    print
        pop     edx
        ret

; upcase - AL lower -> upper
upcase:
        cmp     al,'a'
        jb      uc_out
        cmp     al,'z'
        ja      uc_out
        sub     al,20h
uc_out:
        ret

; skip_blanks - ESI past spaces and tabs
skip_blanks:
        cmp     byte ptr [esi],' '
        je      sk_step
        cmp     byte ptr [esi],9
        jne     sk_out
sk_step:
        inc     esi
        jmp     short skip_blanks
sk_out:
        ret

; is_dosdl - ZF set when AL is one of MS-DOS's delimiters: a blank, a
;            tab, ',', ';' or '='.  6.22's COMMAND.COM ends a COPY item
;            and a redirection's name at each of them.  Every register
;            kept.
is_dosdl:
        cmp     al,' '
        je      idd2_out
        cmp     al,9
        je      idd2_out
        cmp     al,','
        je      idd2_out
        cmp     al,';'
        je      idd2_out
        cmp     al,'='
idd2_out:
        ret

; need_arg - ESI = [arg_ptr], surrounding quotes stripped in advanced
;            mode; CF + message if there is none.  [arg_ptr] is
;            updated too, so a handler re-reading it sees the same
;            unquoted text.
need_arg:
        mov     esi,[arg_ptr]
        cmp     byte ptr [esi],0
        je      na_none
        call    unquote_arg
        mov     [arg_ptr],esi
        cmp     byte ptr [adv_parse],AP_W95     ; a .BAT file's TYPE "" has
        jne     na_have                         ; no argument either, as
        cmp     byte ptr [esi],0                ; Windows 98 answers it
        je      na_none
na_have:
        clc
        ret
na_none:
        mov     edx,OFFSET msg_needarg
        call    eprint
        stc
        ret

;---------------------------------------------------------------------
; unquote_arg - NT's way (AP_NT), a leading '"' at ESI is stripped and
;               its closing partner (or the end of the text) becomes
;               the terminator, IN PLACE.  In a .BAT file (AP_W95) every
;               quote in the text is taken out, and nothing else moves
;               (q_word): text with no quote in it is left exactly as a
;               strict line left it.  ESI comes back pointing at the
;               bare text.
;---------------------------------------------------------------------
unquote_arg:
        cmp     byte ptr [adv_parse],AP_W95
        jne     uq_nt
        push    eax
        push    edx
        xor     al,al                   ; the whole text is the argument
        call    q_word
        pop     edx
        pop     eax
        ret
uq_nt:
        cmp     byte ptr [adv_parse],0
        je      uq_out
        cmp     byte ptr [esi],'"'
        jne     uq_out
        inc     esi
        push    esi
uq_find:
        mov     al,[esi]
        or      al,al
        jz      uq_done                 ; unterminated: to the end
        cmp     al,'"'
        je      uq_close
        inc     esi
        jmp     short uq_find
uq_close:
        mov     byte ptr [esi],0
uq_done:
        pop     esi
uq_out:
        ret

;---------------------------------------------------------------------
; q_word - one word of a .BAT file's line as Windows 95's COMMAND.COM
;          reads a name (Windows 98 SE measured, 2026-12-07): a '"'
;          ANYWHERE opens or closes a quoted span, a blank inside one
;          belongs to the word, a span nobody closes runs to the end of
;          the line, and every quote is dropped - "A".TXT is A.TXT,
;          MD Q"D makes QD, and MD "Q Dir"X the directory Q DirX.
;
;          ESI -> the word.  It is compacted IN PLACE and ended with a
;          NUL; ESI is kept.  AL = 1: the word ends at a blank or a tab
;          outside quotes.  AL = 0: it runs to the end of the text, as
;          a strict line's argument always did - with no quote in it,
;          nothing moves.  EDX comes back where reading goes on: past
;          the blank that ended the word, or on the NUL that ended the
;          text.  EAX is lost.
;---------------------------------------------------------------------
q_word:
        push    ebx
        push    edi
        mov     bl,al                   ; BL = a blank ends the word
        xor     bh,bh                   ; BH = inside a quoted span
        mov     edi,esi                 ; the copy trails the reading
        mov     edx,esi
qw_lp:
        mov     al,[edx]
        or      al,al
        jz      qw_end
        inc     edx
        cmp     al,'"'
        jne     qw_char
        xor     bh,1
        jmp     short qw_lp
qw_char:
        or      bh,bh
        jnz     qw_keep
        or      bl,bl
        jz      qw_keep
        cmp     al,' '
        je      qw_end
        cmp     al,9
        je      qw_end
qw_keep:
        mov     [edi],al
        inc     edi
        jmp     short qw_lp
qw_end:
        mov     byte ptr [edi],0        ; never past EDX's character: the
        pop     edi                     ; copy has only ever trailed it
        pop     ebx
        ret

;---------------------------------------------------------------------
; q_toggle - ESI -> a '"' met while a line is searched for < > and |,
;            AH = 1 while a quoted span is open.  AH comes back as it
;            stands after this quote: a quoted < > or | is text.  At the
;            prompt and in a .CMD file every quote opens or closes one,
;            and a span nobody closes runs to the end of the line.  In a
;            .BAT file a quote with no partner after it opens nothing,
;            as MS-DOS 6.22's COMMAND.COM and Windows 98's read a line
;            (measured 2026-12-07): ECHO Don"t > F and ECHO "a" b" > F
;            both write F, and ECHO a"b | FIND "a" pipes nothing.
;---------------------------------------------------------------------
q_toggle:
        or      ah,ah
        jnz     qtg_close
        cmp     byte ptr [adv_parse],AP_W95
        jne     qtg_open
        push    esi
qtg_look:
        inc     esi
        cmp     byte ptr [esi],0
        je      qtg_alone
        cmp     byte ptr [esi],'"'
        jne     qtg_look
        pop     esi
qtg_open:
        mov     ah,1
        ret
qtg_alone:
        pop     esi                     ; AH stays 0
        ret
qtg_close:
        xor     ah,ah
        ret

; two_args - split [arg_ptr] into [arg1_ptr] / [arg2_ptr].  CF if
;            either is missing.  At the prompt and in a .CMD file a
;            "quoted argument" is one argument, spaces and all, and the
;            quotes are stripped; in a .BAT file the first is a word as
;            q_word reads one and the second loses its quotes.  With no
;            quote, the split is at the first blank, exactly as it
;            always was.
two_args:
        mov     esi,[arg_ptr]
        cmp     byte ptr [esi],0
        je      ta_fail

        cmp     byte ptr [adv_parse],AP_W95
        jne     ta_nt
        mov     [arg1_ptr],esi
        mov     al,1
        call    q_word
        mov     esi,edx
        jmp     short ta_gap
ta_nt:
        cmp     byte ptr [adv_parse],0
        je      ta_bare1
        cmp     byte ptr [esi],'"'
        jne     ta_bare1
        inc     esi                     ; first argument, quoted
        mov     [arg1_ptr],esi
ta_q1:
        mov     al,[esi]
        or      al,al
        jz      ta_fail                 ; unterminated, nothing follows
        cmp     al,'"'
        je      ta_q1end
        inc     esi
        jmp     short ta_q1
ta_q1end:
        mov     byte ptr [esi],0
        inc     esi
        jmp     short ta_gap
ta_bare1:
        mov     [arg1_ptr],esi
ta_find:
        mov     al,[esi]
        or      al,al
        jz      ta_fail                 ; no second argument
        cmp     al,' '
        je      ta_split
        cmp     al,9
        je      ta_split
        inc     esi
        jmp     short ta_find
ta_split:
        mov     byte ptr [esi],0
        inc     esi
ta_gap:
        call    skip_blanks
        cmp     byte ptr [esi],0
        je      ta_fail
        call    unquote_arg             ; the second may be quoted too
        mov     [arg2_ptr],esi
        clc
        ret
ta_fail:
        stc
        ret

;---------------------------------------------------------------------
; sw_scan - lift every "/x" switch out of the ASCIIZ text at ESI.
;
; The text is compacted in place and returned trimmed of the blanks
; the removal left behind, so what is left is purely the argument the
; command wanted; EAX comes back with a bit per letter, bit 0 for /A
; up to bit 25 for /Z, which is what the SW_* equates index.  A '/'
; that is not followed by a letter is left alone - it is a path
; separator often enough to matter.
;
; TWO THINGS A BIT PER LETTER CANNOT SAY, and DIR needs both.
;
; A SWITCH CAN CARRY AN ARGUMENT - /O:GN, /A:-D, /ON - so whatever is
; stuck to the letter is lifted with it and left in sw_args, SW_ARGMAX
; bytes a letter, indexed the same way the bits are.  It runs to the
; next blank or the next '/', which is what makes "DIR /O *.TXT" the
; pattern it looks like and not a sort order called "*.TXT".
;
; AND A SWITCH CAN BE TURNED OFF.  "/-W" clears a bit instead of
; setting one, and it exists for DIRCMD: a variable that puts /W on
; every listing is no use without a way to say "not this one".  The
; negatives come back in sw_negm rather than in EAX, because a caller
; that merges two sources has to be able to tell "asked for off" from
; "did not ask" - which is the whole difference between DIRCMD and the
; command line.
;---------------------------------------------------------------------
sw_scan:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        mov     [sw_start],esi
        mov     dword ptr [sw_negm],0
        push    esi
        mov     edi,OFFSET sw_args      ; last call's arguments are not
        xor     eax,eax                 ; this call's
        mov     ecx,(26 * SW_ARGMAX) / 4
        rep     stosd
        pop     esi
        mov     edi,esi
        xor     ebx,ebx
sws_lp:
        mov     al,[esi]
        or      al,al
        jz      sws_done
        cmp     al,'/'
        jne     sws_keep
        mov     edx,1                   ; how far past the '/' the letter
        mov     al,[esi+1]              ; is: one, or two for "/-x"
        cmp     al,'-'
        jne     sws_letter
        mov     edx,2
        mov     al,[esi+2]
sws_letter:
        call    upcase
        sub     al,'A'
        cmp     al,26
        jae     sws_keep                ; not a letter: ordinary text
        movzx   ecx,al
        mov     eax,1
        shl     eax,cl
        cmp     edx,1
        je      sws_on
        or      [sw_negm],eax           ; "/-x": asked for OFF
        jmp     short sws_after
sws_on:
        or      ebx,eax
sws_after:
        lea     esi,[esi+edx+1]         ; past the '/', the '-' and the letter

        ; ...and whatever is stuck to the letter, which belongs to it
        push    edi
        mov     edi,OFFSET sw_args
        shl     ecx,SW_ARGSH            ; SW_ARGMAX bytes a letter
        add     edi,ecx
        xor     ecx,ecx
sws_arg:
        mov     al,[esi]
        or      al,al
        jz      sws_argend
        cmp     al,' '
        je      sws_argend
        cmp     al,9
        je      sws_argend
        cmp     al,'/'
        je      sws_argend
        cmp     ecx,SW_ARGMAX - 1
        jae     sws_argskip
        mov     [edi+ecx],al
        inc     ecx
sws_argskip:
        inc     esi
        jmp     short sws_arg
sws_argend:
        mov     byte ptr [edi+ecx],0
        pop     edi
        jmp     sws_lp
sws_keep:
        mov     al,[esi]
        mov     [edi],al
        inc     edi
        inc     esi
        jmp     short sws_lp
sws_done:
        mov     esi,[sw_start]          ; trim what the removal left
sws_trim:
        cmp     edi,esi
        jbe     sws_end
        mov     al,[edi-1]
        cmp     al,' '
        je      sws_cut
        cmp     al,9
        jne     sws_end
sws_cut:
        dec     edi
        jmp     short sws_trim
sws_end:
        mov     byte ptr [edi],0

        ; ...AND AT THE FRONT, which the trim above never looked at.
        ; "DIR /W *.TXT" left " *.TXT", and a pattern that begins with
        ; a blank matches nothing: a switch in FRONT of the name - where
        ; most people type it - found no files, and one after it
        ; worked.  The text moves down, because the caller's pointer
        ; is to where it starts.
        mov     edi,[sw_start]
        mov     esi,edi
sws_lead:
        mov     al,[esi]
        cmp     al,' '
        je      sws_lskip
        cmp     al,9
        jne     sws_shift
sws_lskip:
        inc     esi
        jmp     short sws_lead
sws_shift:
        cmp     esi,edi
        je      sws_out
sws_mv:
        mov     al,[esi]
        mov     [edi],al
        inc     esi
        inc     edi
        or      al,al
        jnz     sws_mv
sws_out:
        mov     eax,ebx
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; sw_arg - ESI -> the argument text of switch AL ('A'..'Z'), which is
;          an empty string when the switch was given without one.
;---------------------------------------------------------------------
sw_arg:
        push    eax
        call    upcase
        sub     al,'A'
        movzx   esi,al
        shl     esi,SW_ARGSH
        add     esi,OFFSET sw_args
        pop     eax
        ret

; has_wild - CF set if the ASCIIZ at ESI contains * or ?
has_wild:
        push    esi
hw_lp:
        mov     al,[esi]
        or      al,al
        jz      hw_no
        cmp     al,'*'
        je      hw_yes
        cmp     al,'?'
        je      hw_yes
        inc     esi
        jmp     short hw_lp
hw_no:
        pop     esi
        clc
        ret
hw_yes:
        pop     esi
        stc
        ret

; word_is_on / word_is_off - CF clear if the word at EDI is ON / OFF,
;                             with nothing after it but blanks and tabs:
;                             ECHO's text keeps the blanks in front of a
;                             redirection (rdp_isecho), and "ECHO OFF >
;                             NUL" is still OFF.  EDI kept, AL lost.
word_is_on:
        mov     al,[edi]
        call    upcase
        cmp     al,'O'
        jne     wo_no
        mov     al,[edi+1]
        call    upcase
        cmp     al,'N'
        jne     wo_no
        push    edi
        add     edi,2
        jmp     short wo_tail
wo_no:
        stc
        ret

word_is_off:
        mov     al,[edi]
        call    upcase
        cmp     al,'O'
        jne     wo_no
        mov     al,[edi+1]
        call    upcase
        cmp     al,'F'
        jne     wo_no
        mov     al,[edi+2]
        call    upcase
        cmp     al,'F'
        jne     wo_no
        push    edi
        add     edi,3
wo_tail:
        mov     al,[edi]
        inc     edi
        cmp     al,' '
        je      wo_tail
        cmp     al,9
        je      wo_tail
        pop     edi
        neg     al                      ; CF clear for the end alone
        ret

; parse_num - unsigned decimal at ESI -> EAX; ESI past it.  CF if none.
;             A NUMBER PAST 999999999 IS FFFFFFFFh, which every caller
;             refuses (none takes more than FFFFh): the number wrapped
;             round 32 bits, so "TIME 4294967309:00" set 13:00 and
;             "DATE 12-24-4294969323" the year 2027 until 2026-12-24.
parse_num:
        push    ebx
        push    ecx
        xor     eax,eax
        xor     ebx,ebx                 ; digits consumed
pn_lp:
        movzx   ecx,byte ptr [esi]
        sub     ecx,'0'
        cmp     ecx,9
        ja      pn_end
        cmp     eax,100000000           ; nine digits in already
        jae     pn_big
        imul    eax,10
        add     eax,ecx
pn_step:
        inc     ebx
        inc     esi
        jmp     short pn_lp
pn_big:
        or      eax,-1                  ; and it stays so
        jmp     short pn_step
pn_end:
        or      ebx,ebx                 ; ZF = no digits at all
        pop     ecx
        pop     ebx
        jz      pn_none
        clc
        ret
pn_none:
        stc
        ret

; skip_sep - one -, /, :, or . separator
skip_sep:
        mov     al,[esi]
        cmp     al,'-'
        je      ss_eat
        cmp     al,'/'
        je      ss_eat
        cmp     al,':'
        je      ss_eat
        cmp     al,'.'
        je      ss_eat
        ret
ss_eat:
        inc     esi
        ret

;---------------------------------------------------------------------
; pdate - EAX = a year, EBX = a month, ECX = a day: the date as the
;         country writes one - its order, its separator - and with all
;         four digits of the year in any of them.  mm-dd-yyyy where
;         CONFIG.SYS names no country.  Everything preserved.
; pdate_now - today's, after the day of the week: "Sun 12-13-2026",
;             for DATE and PROMPT's $D.  Both left the day out, which
;             NT 3.51's CMD.EXE and MS-DOS 6.22's COMMAND.COM put in
;             front of the date, three letters and a blank, in DATE
;             and in $D alike (measured 2026-12-13: NT "The current
;             date is: Sun 12/13/2026", $D "Sun 12/13/2026"; 6.22
;             "Current date is Wed 12-16-2026", $D "Wed 12-16-2026").
;             The words stay this shell's own; the day names are
;             COMMAND.COM's.
;---------------------------------------------------------------------
pdate_now:
        push    eax
        push    ebx
        push    ecx
        push    edx
        mov     ah,2Ah
        int     21h                     ; CX = year, DH = month, DL = day,
                                        ; AL = the day of the week, 0 Sunday
        cmp     al,6                    ; past Saturday is no day to name
        ja      pdn_date
        pushad
        movzx   eax,al
        lea     edx,[eax+eax*4]         ; five bytes a day
        add     edx,OFFSET day_names
        call    print
        popad
pdn_date:
        movzx   eax,cx
        movzx   ebx,dh
        movzx   ecx,dl
        call    pdate
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        ret

; pdate_fmt - DATE's hint, "mm-dd-yy", in the country's order (date_ord,
;             0 to 2 from start-up), as COMMAND.COM shows it.  Keeps
;             every register.  THE HINT HAS HYPHENS WHATEVER THE
;             COUNTRY'S SEPARATOR, as MS-DOS 6.22's: 049 "23.12.2026"
;             asks "(dd-mm-yy)", 046 "2026-12-23" "(yy-mm-dd)" (measured
;             2026-12-23, SH61 m622N001-N049; AFTER-REVIEW item 61 S3).
;             It had the country's separator until 2026-12-23.
pdate_fmt:
        pushad
        movzx   esi,byte ptr [date_ord]
        imul    esi,6
        add     esi,OFFSET date_fmts
        mov     ecx,3
pdf_lp:
        mov     dl,[esi]
        call    out_dl
        mov     dl,[esi+1]
        call    out_dl
        add     esi,2
        dec     ecx
        jz      pdf_out
        mov     dl,'-'
        call    out_dl
        jmp     short pdf_lp
pdf_out:
        popad
        ret

pdate:
        pushad
        mov     esi,eax                 ; ESI = the year
        cmp     byte ptr [date_ord],1
        je      pdt_dmy
        ja      pdt_ymd
        mov     eax,ebx                 ; month, day, year
        call    pdec2
        call    pdt_sep
        mov     eax,ecx
        call    pdec2
        call    pdt_sep
        mov     eax,esi
        call    pdec4
        jmp     short pdt_out
pdt_dmy:
        mov     eax,ecx                 ; day, month, year
        call    pdec2
        call    pdt_sep
        mov     eax,ebx
        call    pdec2
        call    pdt_sep
        mov     eax,esi
        call    pdec4
        jmp     short pdt_out
pdt_ymd:
        mov     eax,esi                 ; year, month, day
        call    pdec4
        call    pdt_sep
        mov     eax,ebx
        call    pdec2
        call    pdt_sep
        mov     eax,ecx
        call    pdec2
pdt_out:
        popad
        ret
pdt_sep:
        push    eax
        push    edx
        mov     dl,[date_sep]
        call    out_dl
        pop     edx
        pop     eax
        ret

;---------------------------------------------------------------------
; pdec10 / pdec4 / pdec2 - decimal output of EAX
;---------------------------------------------------------------------
pdec1:
        push    ecx
        mov     ecx,1                   ; no padding at all
        jmp     short pdecN
pdec10:
        push    ecx
        mov     ecx,10
        jmp     short pdecN
pdec9:                                  ; COPY's count, as wide as MS-DOS's
        push    ecx
        mov     ecx,9
        jmp     short pdecN
pdec4:
        push    ecx
        mov     ecx,-4
        jmp     short pdecN
pdec2b:                                 ; " 9": NT's hour, in two columns
        push    ecx
        mov     ecx,2
        jmp     short pdecN
pdec2:
        push    ecx
        mov     ecx,-2
pdecN:
        pushad
        mov     edi,OFFSET dec_buf + 11
        mov     byte ptr [edi],'$'
        mov     ebx,10
        mov     esi,ecx
        or      esi,esi
        jns     pd_w
        neg     esi
pd_w:
        xor     ecx,ecx
pd_div:
        xor     edx,edx
        div     ebx
        dec     edi
        add     dl,'0'
        mov     [edi],dl
        inc     ecx
        or      eax,eax
        jnz     pd_div
pd_pad:
        cmp     ecx,esi
        jae     pd_out
        dec     edi
        mov     byte ptr [edi],' '
        cmp     dword ptr [esp+24],0
        jns     pd_sp
        mov     byte ptr [edi],'0'
pd_sp:
        inc     ecx
        jmp     short pd_pad
pd_out:
        mov     edx,edi
        call    print
        popad
        pop     ecx
        ret

;---------------------------------------------------------------------
; pgrp14 / pgrp10 - EAX in decimal with the thousands separator every
; three digits - the country's (dec_sep, asked of 38h at start-up) or
; the comma - right-justified in 14 or 10 columns.  DIR's sizes and
; totals: a 32-bit size is 13 characters with its separators, which
; is why the size column is 14 wide, as MS-DOS 6.22's is.  pgrp14w is
; pgrp14 for EDX:EAX, the free-space figure: 26 characters at the most,
; so it runs past the 14 columns rather than being cut.
;---------------------------------------------------------------------
pgrp14w:
        push    ecx
        mov     ecx,14
        mov     [pg_hi],edx
        jmp     short pgrpW
pgrp11w:                                ; DIR's megabytes, before ".NN"
        push    ecx
        mov     ecx,11
        mov     [pg_hi],edx
        jmp     short pgrpW
pgrp14:
        push    ecx
        mov     ecx,14
        jmp     short pgrpN
pgrp10:
        push    ecx
        mov     ecx,10
pgrpN:
        mov     dword ptr [pg_hi],0
pgrpW:
        pushad
        mov     edi,OFFSET dec_bufend - 1
        mov     byte ptr [edi],'$'
        mov     ebx,10
        mov     esi,ecx                 ; the width
        xor     ecx,ecx                 ; characters so far
        xor     ebp,ebp                 ; digits since a separator
pg_div:
        push    eax                     ; EDX:EAX / 10 as two 32-bit
        mov     eax,[pg_hi]             ; divisions: the high half,
        xor     edx,edx
        div     ebx
        mov     [pg_hi],eax
        pop     eax                     ; then its remainder and the low
        div     ebx
        dec     edi
        add     dl,'0'
        mov     [edi],dl
        inc     ecx
        inc     ebp
        or      eax,eax
        jnz     pg_more
        cmp     dword ptr [pg_hi],0
        je      pg_pad
pg_more:
        cmp     ebp,3
        jb      pg_div
        xor     ebp,ebp
        dec     edi
        mov     dl,[dec_sep]
        mov     [edi],dl
        inc     ecx
        jmp     short pg_div
pg_pad:
        cmp     ecx,esi
        jae     pg_out
        dec     edi
        mov     byte ptr [edi],' '
        inc     ecx
        jmp     short pg_pad
pg_out:
        mov     edx,edi
        call    print
        popad
        pop     ecx
        ret

;=====================================================================
; Command table
;=====================================================================
;=====================================================================
; LOADHIGH cmd / LH cmd - run a command with its memory taken from
;                         upper memory if any will fit it.
;
; THE WHOLE COMMAND IS FOUR CALLS TO 58h AND A RE-ENTRY.  Set the
; allocation strategy to "upper first", join the upper chain onto the
; conventional one so that there is anything up there to find, run the
; command exactly as it would have been run anyway, and put both back.
; The kernel does the rest in lm_alloc, which is where the decision
; belongs - a shell that tried to place a program itself would have to
; know how big the program was before loading it.
;
; UPPER FIRST AND NOT UPPER ONLY, so that a program too big for what
; is free up there loads low and runs.  That is what LOADHIGH has
; always done and it is why the command is not usually worth an error
; message: the user asked for a preference and got the best available
; answer to it.  MEM is where to find out what actually happened.
;
; PUT BACK IN THE OPPOSITE ORDER AND UNCONDITIONALLY.  The strategy
; and the link state are system-wide settings that a program can read,
; and a shell that leaves its own values in them has changed the
; machine on behalf of a command that has already finished.
;=====================================================================
cmd_loadhigh:
        mov     esi,[arg_ptr]
        call    skip_blanks
        cmp     byte ptr [esi],0
        je      lh_bare

        mov     ax,5800h                ; what the strategy is now
        int     21h
        movzx   ebx,ax
        push    ebx
        mov     ax,5802h                ; and whether they are linked
        int     21h
        movzx   ebx,al
        push    ebx

        mov     ax,5803h                ; link them.  A machine with no
        mov     bx,1                    ; upper memory refuses, and the
        int     21h                     ; strategy below then finds none
                                        ; and comes back low - which is
                                        ; the right answer, so the error
                                        ; is not one
        mov     ax,5801h
        mov     bx,40h                  ; upper first, first fit
        int     21h

        mov     esi,[arg_ptr]
        call    skip_blanks
        call    exec_core

        pop     ebx                     ; the link state, then the strategy
        mov     ax,5803h
        int     21h
        pop     ebx
        mov     ax,5801h
        int     21h
        ret

lh_bare:
        mov     edx,OFFSET msg_lhbare
        call    eprint
        ret

; Verb, handler, the help /? prints, and the flags that say how /? is
; recognised.  FOUR COLUMNS AND THE THIRD IS NOT OPTIONAL: the help
; lives in the row rather than inside the handler so that adding a
; command means writing its help, in the same edit, in front of the
; reader who is choosing its name.
cmd_table:
        dd      OFFSET cn_dir,    OFFSET cmd_dir,      OFFSET hlp_dir,    CF_PREFIX
        dd      OFFSET cn_type,   OFFSET cmd_type,     OFFSET hlp_type,   0
        dd      OFFSET cn_copy,   OFFSET cmd_copy,     OFFSET hlp_copy,   0
        dd      OFFSET cn_del,    OFFSET cmd_del,      OFFSET hlp_del,    0
        dd      OFFSET cn_erase,  OFFSET cmd_del,      OFFSET hlp_del,    0
        dd      OFFSET cn_ren,    OFFSET cmd_ren,      OFFSET hlp_ren,    0
        dd      OFFSET cn_rename, OFFSET cmd_ren,      OFFSET hlp_ren,    0
        dd      OFFSET cn_cls,    OFFSET cmd_cls,      OFFSET hlp_cls,    0
        dd      OFFSET cn_chcp,   OFFSET cmd_chcp,     OFFSET hlp_chcp,   0
        dd      OFFSET cn_ver,    OFFSET cmd_ver,      OFFSET hlp_ver,    0
        dd      OFFSET cn_vol,    OFFSET cmd_vol,      OFFSET hlp_vol,    0
        dd      OFFSET cn_date,   OFFSET cmd_date,     OFFSET hlp_date,   0
        dd      OFFSET cn_time,   OFFSET cmd_time,     OFFSET hlp_time,   0
        dd      OFFSET cn_pause,  OFFSET cmd_pause,    OFFSET hlp_pause,  CF_HELPALONE
        dd      OFFSET cn_rem,    OFFSET cmd_rem,      OFFSET hlp_rem,    CF_HELPALONE
        dd      OFFSET cn_exit,   OFFSET cmd_exit,     OFFSET hlp_exit,   0
        dd      OFFSET cn_echo,   OFFSET cmd_echo,     OFFSET hlp_echo,   CF_HELPALONE
        dd      OFFSET cn_break,  OFFSET cmd_break,    OFFSET hlp_break,  0
        dd      OFFSET cn_verify, OFFSET cmd_verify,   OFFSET hlp_verify, 0
        dd      OFFSET cn_set,    OFFSET cmd_set,      OFFSET hlp_set,    CF_HELPALONE
        dd      OFFSET cn_path,   OFFSET cmd_path,     OFFSET hlp_path,   0
        dd      OFFSET cn_prompt, OFFSET cmd_prompt,   OFFSET hlp_prompt, CF_HELPALONE
        dd      OFFSET cn_md,     OFFSET cmd_md,       OFFSET hlp_md,     CF_PREFIX
        dd      OFFSET cn_mkdir,  OFFSET cmd_md,       OFFSET hlp_md,     CF_PREFIX
        dd      OFFSET cn_cd,     OFFSET cmd_cd,       OFFSET hlp_cd,     CF_PREFIX
        dd      OFFSET cn_chdir,  OFFSET cmd_cd,       OFFSET hlp_cd,     CF_PREFIX
        dd      OFFSET cn_rd,     OFFSET cmd_rd,       OFFSET hlp_rd,     CF_PREFIX
        dd      OFFSET cn_rmdir,  OFFSET cmd_rd,       OFFSET hlp_rd,     CF_PREFIX
        dd      OFFSET cn_goto,   OFFSET cmd_goto,     OFFSET hlp_goto,   CF_HELPALONE
        dd      OFFSET cn_if,     OFFSET cmd_if,       OFFSET hlp_if,     CF_HELPALONE
        dd      OFFSET cn_for,    OFFSET cmd_for,      OFFSET hlp_for,    CF_HELPALONE
        dd      OFFSET cn_shift,  OFFSET cmd_shift,    OFFSET hlp_shift,  0
        dd      OFFSET cn_call,   OFFSET cmd_call,     OFFSET hlp_call,   CF_HELPALONE
        dd      OFFSET cn_ctty,   OFFSET cmd_ctty,     OFFSET hlp_ctty,   0
        dd      OFFSET cn_doskey, OFFSET cmd_doskey,   OFFSET hlp_doskey, CF_HELPALONE
        dd      OFFSET cn_lh,     OFFSET cmd_loadhigh, OFFSET hlp_lh,     CF_HELPALONE
        dd      OFFSET cn_loadhigh, OFFSET cmd_loadhigh, OFFSET hlp_lh,   CF_HELPALONE
        dd      0, 0, 0, 0

cn_dir      db  'DIR',0
cn_type     db  'TYPE',0
cn_copy     db  'COPY',0
cn_del      db  'DEL',0
cn_erase    db  'ERASE',0
cn_ren      db  'REN',0
cn_rename   db  'RENAME',0
cn_cls      db  'CLS',0
cn_chcp     db  'CHCP',0
cn_ver      db  'VER',0
cn_vol      db  'VOL',0
cn_date     db  'DATE',0
cn_time     db  'TIME',0
cn_pause    db  'PAUSE',0
cn_rem      db  'REM',0
cn_exit     db  'EXIT',0
cn_echo     db  'ECHO',0
cn_break    db  'BREAK',0
cn_verify   db  'VERIFY',0
cn_set      db  'SET',0
cn_path     db  'PATH',0
cn_prompt   db  'PROMPT',0
cn_md       db  'MD',0
cn_mkdir    db  'MKDIR',0
cn_cd       db  'CD',0
cn_chdir    db  'CHDIR',0
cn_rd       db  'RD',0
cn_rmdir    db  'RMDIR',0
cn_goto     db  'GOTO',0
cn_if       db  'IF',0
cn_for      db  'FOR',0
cn_shift    db  'SHIFT',0
cn_call     db  'CALL',0
cn_ctty     db  'CTTY',0
cn_doskey   db  'DOSKEY',0
cn_lh       db  'LH',0
cn_loadhigh db  'LOADHIGH',0

;=====================================================================
; The help /? prints, one string per command.
;
; EACH ONE DESCRIBES THIS SHELL AND NOT MS-DOS.  It was tempting to
; copy DOS 6's wording, which is better written than anything here -
; and it would have documented switches PM-DOS did not have.  Until
; v0.60 DIR had no /A or /B, COPY no /Y and FOR no /F, and their help
; said so; they have all of those now, and the help says that instead.
; The rule stays: a help screen that lists a switch the command will
; ignore is worse than no help screen, because the reader stops
; looking for the real reason it did nothing.  Where a switch is taken
; and CANNOT do anything here - DIR /C with nothing compressed - the
; help says that too.
;=====================================================================
; CMD is not in cmd_table - a shell cannot be an internal command of
; itself - so cmd_startup prints this one from its own tail scan.
hlp_command db  'Starts a new copy of the PM-DOS command interpreter, CMD.EXE.',13,10,13,10
            db  '  CMD [/P [/D]] [/Y] [/C string]',13,10,13,10
            db  '  /P   permanent: run AUTOEXEC.BAT at startup and refuse to',13,10
            db  '       EXIT.  This is how the kernel starts the first shell,',13,10
            db  '       and how a SHELL= line in CONFIG.SYS asks for one.',13,10
            db  '  /D   with /P, skip AUTOEXEC.BAT.  The kernel adds it when',13,10
            db  '       Shift or F5 at startup bypasses the startup files.',13,10
            db  '  /Y   step through the batch file - AUTOEXEC.BAT, or the',13,10
            db  '       one /C runs - asking before each line.  The kernel',13,10
            db  '       adds it when F8 at startup confirms each line.',13,10
            db  '  /C   run string as a command line - a batch file runs to',13,10
            db  '       its end - and then exit with its errorlevel.  Anything',13,10
            db  '       after /C is the command, switches and all.',13,10,13,10
            db  '  Without /P you get a nested interpreter with its own',13,10
            db  '  environment; EXIT ends it and returns here.',13,10,13,10
            db  '  COMMAND.COM is the 16-bit interpreter DOS programs get, the one',13,10
            db  '  COMSPEC names; COMMAND /? says what it takes.',13,10,0

hlp_dir     db  'Displays a list of files and subdirectories in a directory.',13,10,13,10
            db  'DIR [drive:][path][filename] [/P] [/W] [/A[[:]attribs]] [/O[[:]sortord]]',13,10
            db  '    [/S] [/B] [/L] [/C[H]] [/4]',13,10,13,10
            db  '  [drive:][path][filename]   Specifies drive, directory, and/or files to list.',13,10
            db  '  /P       Pauses after each screenful of information.',13,10
            db  '  /W       Uses wide list format.',13,10
            db  '  /A       Displays files with specified attributes.',13,10
            db  '  attribs    D  Directory     R  Read-only files         H  Hidden files',13,10
            db  '             S  System files  A  Files ready to archive  -  Prefix meaning "not"',13,10
            db  '  /O       List by files in sorted order.',13,10
            db  '  sortord    N  By name (alphabetic)       S  By size (smallest first)',13,10
            db  '             E  By extension (alphabetic)  D  By date & time (earliest first)',13,10
            db  '             G  Group directories first    -  Prefix to reverse order',13,10
            db  '  /S       Displays files in specified directory and all subdirectories.',13,10
            db  '  /B       Uses bare format (no heading information or summary).',13,10
            db  '  /L       Uses lowercase.',13,10
            db  '  /C[H]    Displays file compression ratio; /CH uses host allocation unit size.',13,10
            db  '  /4       Displays four-digit years.',13,10,13,10
            db  'Switches may be preset in the DIRCMD environment variable.  Override',13,10
            db  'preset switches by prefixing any switch with - (hyphen)--for example, /-W.',13,10,13,10,0

hlp_type    db  'Displays the contents of a text file.',13,10,13,10
            db  'TYPE [drive:][path]filename',13,10,13,10,0

hlp_copy    db  'Copies one or more files to another location.',13,10,13,10

            db  'COPY [/A|/B] source [/A|/B] [+ source [/A|/B] [+ ...]] [destination',13,10
            db  '       [/A|/B]] [/V] [/Y|/-Y]',13,10,13,10
            db  '  source       Specifies the file or files to be copied.',13,10
            db  '  /A           Indicates an ASCII text file.',13,10
            db  '  /B           Indicates a binary file.',13,10
            db  '  destination  Specifies the directory and/or filename for the new file(s).',13,10
            db  '  /V           Verifies that new files are written correctly.',13,10
            db  '  /Y           Suppresses prompting to confirm you want to overwrite an',13,10
            db  '               existing destination file.',13,10
            db  '  /-Y          Causes prompting to confirm you want to overwrite an',13,10
            db  '               existing destination file.',13,10,13,10
            db  'The switch /Y may be preset in the COPYCMD environment variable.',13,10
            db  'To append files, specify a single file for destination, but multiple files',13,10
            db  'for source (using wildcards or file1+file2+file3 format).',13,10,13,10,0

hlp_del     db  'Deletes one or more files.',13,10,13,10
            db  'DEL [drive:][path]filename [/P] [/S]',13,10
            db  'ERASE [drive:][path]filename [/P] [/S]',13,10,13,10
            db  '  [drive:][path]filename   Specifies the file(s) to delete.  Specify multiple',13,10
            db  '                           files by using wildcards.',13,10
            db  '  /P                       Prompts for confirmation before deleting each file.',13,10
            db  '  /S                       Deletes the specified file(s) in this directory',13,10
            db  '                           and every one below it.',13,10,13,10,0

hlp_ren     db  'Renames a file or a directory.',13,10,13,10
            db  'RENAME [drive:][path]filename1 filename2',13,10
            db  'REN [drive:][path]filename1 filename2',13,10,13,10
            db  'Note that you cannot specify a new drive or path for your destination file.',13,10,13,10,0

hlp_cls     db  'Clears the screen.',13,10,13,10
            db  'CLS',13,10,0

hlp_chcp    db  'Displays or sets the active code page number.',13,10,13,10
            db  'CHCP [nnn]',13,10,13,10
            db  '  nnn   A code page the country has in COUNTRY.SYS.',13,10,13,10
            db  'Type CHCP without a parameter to display the active code page number.',13,10
            db  'Run KEYB again after changing the code page, if a keyboard layout',13,10
            db  'is loaded.',13,10,0

hlp_ver     db  'Displays the PM-DOS version.',13,10,13,10
            db  'VER',13,10,13,10,0

hlp_vol     db  'Displays the disk volume label and serial number, if they exist.',13,10,13,10
            db  'VOL [drive:]',13,10,13,10,0

hlp_date    db  'Displays or sets the date.',13,10,13,10
            db  'DATE [/T | mm-dd-yyyy]',13,10,13,10
            db  '  /T            Shows the date without asking for a new one.',13,10
            db  '  mm-dd-yyyy    Sets the date you specify.  With COUNTRY= in CONFIG.SYS,',13,10
            db  '                the numbers are in that country''s order: dd-mm-yyyy',13,10
            db  '                or yyyy-mm-dd.',13,10,13,10
            db  'Type DATE without parameters to display the current date setting and',13,10
            db  'a prompt for a new one.  Press ENTER to keep the same date.',13,10,13,10,0

hlp_time    db  'Displays or sets the time.',13,10,13,10
            db  'TIME [/T | hh:mm[:ss[.hh]]]',13,10,13,10
            db  '  /T               Shows the time without asking for a new one.',13,10
            db  '  hh:mm[:ss[.hh]]  Sets the time, on a 24-hour clock.',13,10,13,10
            db  'Type TIME without parameters to display the current time setting and',13,10
            db  'a prompt for a new one.  Press ENTER to keep the same time.',13,10,13,10,0

hlp_pause   db  'Suspends processing of a batch program and displays the message "Press any',13,10
            db  'key to continue...."',13,10,13,10
            db  'PAUSE',13,10,13,10,0

hlp_rem     db  'Records comments (remarks) in a batch file or CONFIG.SYS.',13,10,13,10
            db  'REM [comment]',13,10,13,10,0

hlp_exit    db  'Quits the command interpreter.',13,10,13,10
            db  'EXIT',13,10,13,10,0

hlp_echo    db  'Displays messages, or turns command-echoing on or off.',13,10,13,10
            db  'ECHO [ON | OFF]',13,10
            db  'ECHO [message]',13,10,13,10
            db  'Type ECHO without parameters to display the current echo setting.',13,10,13,10,0

hlp_break   db  'Sets or clears extended Ctrl+C checking.',13,10,13,10
            db  'BREAK [ON | OFF]',13,10,13,10
            db  'Type BREAK without a parameter to display the current BREAK setting.',13,10,13,10,0

hlp_verify  db  'Tells PM-DOS whether to verify that your files are written correctly to a',13,10
            db  'disk.',13,10,13,10
            db  'VERIFY [ON | OFF]',13,10,13,10
            db  'Type VERIFY without a parameter to display the current VERIFY setting.',13,10,13,10,0

hlp_set     db  'Displays, sets, or removes PM-DOS environment variables.',13,10,13,10
            db  'SET [variable=[string]]',13,10,13,10
            db  '  variable  Specifies the environment-variable name.',13,10
            db  '  string    Specifies a series of characters to assign to the variable.',13,10,13,10
            db  'Type SET without parameters to display the current environment variables.',13,10,13,10,0

hlp_path    db  'Displays or sets a search path for executable files.',13,10,13,10
            db  'PATH [[drive:]path[;...]]',13,10
            db  'PATH ;',13,10,13,10
            db  'Type PATH ; to clear all search-path settings and direct PM-DOS to search',13,10
            db  'only in the current directory.',13,10
            db  'Type PATH without parameters to display the current path.',13,10,13,10,0

hlp_prompt  db  'Changes the PM-DOS command prompt.',13,10,13,10
            db  'PROMPT [text]',13,10,13,10
            db  '  text    Specifies a new command prompt.',13,10,13,10
            db  'Prompt can be made up of normal characters and the following special codes:',13,10,13,10
            db  '  $Q   = (equal sign)',13,10
            db  '  $$   $ (dollar sign)',13,10
            db  '  $T   Current time',13,10
            db  '  $D   Current date',13,10
            db  '  $P   Current drive and path',13,10
            db  '  $V   PM-DOS version number',13,10
            db  '  $N   Current drive',13,10
            db  '  $G   > (greater-than sign)',13,10
            db  '  $L   < (less-than sign)',13,10
            db  '  $B   | (pipe)',13,10
            db  '  $H   Backspace (erases previous character)',13,10
            db  '  $E   Escape code (ASCII code 27)',13,10
            db  '  $_   Carriage return and linefeed',13,10,13,10
            db  'Type PROMPT without parameters to reset the prompt to the default setting.',13,10,13,10,0

hlp_md      db  'Creates a directory.',13,10,13,10
            db  'MKDIR [drive:]path',13,10
            db  'MD [drive:]path',13,10,13,10,0

hlp_cd      db  'Displays the name of or changes the current directory.',13,10,13,10
            db  'CHDIR [drive:][path]',13,10
            db  'CHDIR[..]',13,10 
            db  'CD [drive:][path]',13,10
            db  'CD[..]',13,10,13,10
            db  '  ..   Specifies that you want to change to the parent directory.',13,10,13,10
            db  'Type CD drive: to display the current directory in the specified drive.',13,10
            db  'Type CD without parameters to display the current drive and directory.',13,10,13,10,0

hlp_rd      db  'Removes (deletes) a directory.',13,10,13,10
            db  'RMDIR [drive:]path',13,10
            db  'RD [drive:]path',13,10,13,10,0

hlp_goto    db  'Directs PM-DOS to a labelled line in a batch program.',13,10,13,10
            db  'GOTO label',13,10,13,10
            db  '  label   Specifies a text string used in the batch program as a label.',13,10,13,10
            db  'You type a label on a line by itself, beginning with a colon.',13,10,13,10,0

hlp_if      db  'Performs conditional processing in batch programs.',13,10,13,10
            db  'IF [NOT] ERRORLEVEL number command',13,10
            db  'IF [NOT] string1==string2 command',13,10
            db  'IF [NOT] EXIST filename command',13,10,13,10
            db  '  NOT               Specifies that PM-DOS should carry out the command only',13,10
            db  '                    if the condition is false.',13,10
            db  '  ERRORLEVEL number Specifies a true condition if the last program run returned',13,10
            db  '                    an exit code equal to or greater than the number specified.',13,10
            db  '  command           Specifies the command to carry out if the condition is',13,10
            db  '                    met.',13,10
            db  '  string1==string2  Specifies a true condition if the specified text strings',13,10
            db  '                    match.',13,10
            db  '  EXIST filename    Specifies a true condition if the specified filename',13,10
            db  '                    exists.',13,10,13,10,0

hlp_for     db  'Runs a specified command for each file in a set of files.',13,10,13,10
            db  'FOR %variable IN (set) DO command [command-parameters]',13,10
            db  'FOR /F ["options"] %variable IN (source) DO command',13,10,13,10
            db  '  %variable       Specifies a replaceable parameter.',13,10
            db  '  (set)           Specifies a set of one or more files.  Wildcards may be used.',13,10
            db  '  /F ["options"]  Specifies that the command should read the lines of files.',13,10
            db  '                  Options, together inside one pair of quotes:',13,10
            db  '                  eol=c         a line starting with c is skipped (;)',13,10
            db  '                  skip=n        skip the first n lines',13,10
            db  '                  delims=xxx    what separates tokens (space and tab)',13,10
            db  '                  tokens=x,y,m-n[*]   which tokens (1); * the rest of the line',13,10
            db  "                  usebackq      then (`command`), ('text'), and (",'"file"',")",13,10,13,10
            db  '  command         Specifies the command to carry out for each file.',13,10
            db  '  command-parameters',13,10
            db  '                  Specifies parameters or switches for the specified command.',13,10,13,10
            db  'To use the FOR command in a batch program, specify %%variable instead of',13,10
            db  '%variable.',13,10,13,10,0

hlp_shift   db  'Changes the position of replaceable parameters in a batch file.',13,10,13,10
            db  'SHIFT',13,10,13,10,0

hlp_call    db  'Calls one batch program from another.',13,10,13,10
            db  'CALL [drive:][path]filename [batch-parameters]',13,10,13,10
            db  '  batch-parameters   Specifies any command-line information required by the',13,10
            db  '                     batch program.',13,10,13,10,0

hlp_ctty    db  'Changes the terminal device used to control your system.',13,10,13,10
            db  'CTTY device',13,10,13,10
            db  '  device   The terminal device you want to use, such as COM1.',13,10,13,10,0

hlp_lh      db  'Loads a program into the upper memory area.',13,10,13,10
            db  'LOADHIGH [drive:][path]filename [parameters]',13,10
            db  'LH [drive:][path]filename [parameters]',13,10,13,10
            db  '[drive:][path]filename',13,10
            db  '            Specifies the location and name of the program.',13,10,13,10
            db  'parameters  Specifies any command-line information required by',13,10
            db  '            the program.',13,10,13,10,0

hlp_doskey  db  'Edits command lines, recalls PM-DOS commands, and creates macros.',13,10,13,10
            db  'DOSKEY [/REINSTALL] [/BUFSIZE=size] [/MACROS] [/HISTORY]',13,10
            db  '  [/INSERT | /OVERSTRIKE] [macroname=[text]]',13,10,13,10
            db  '  /REINSTALL    Installs a new copy of the DosKey.',13,10
            db  '  /BUFSIZE=size Sets the size of command history buffer.',13,10
            db  '  /MACROS       Displays all DosKey macros.',13,10
            db  '  /HISTORY      Displays all commands stored in memory.',13,10
            db  '  /INSERT       Specifies that new text you type is inserted in old text.',13,10
            db  '  /OVERSTRIKE   Specifies that new text overwrites old text.',13,10
            db  '  macroname     Specifies a name for a macro you create.',13,10
            db  '  text          Specifies the commands you want to record.',13,10,13,10

            db  'DOSKEY is part of CMD and is always on at the prompt.',13,10
            db  'UP and DOWN ARROWS recall commands; ESC clears command line; F7 displays',13,10
            db  'command history; ALT+F7 clears command history; F8 search command',13,10
            db  'history; F9 selects a command by number; ALT+F10 clears macro definitions.',13,10,13,10
            db  'The following are some special codes in DosKey macro definitions:',13,10
            db  '$T     Command separator.  Allows multiple commands in a macro.',13,10
            db  '$1=$9  Batch parameters.  Equivalent to %1-%9 in batch programs.',13,10
            db  '$*     Symbol replaced by everything following macro name on command line.',13,10,13,10,0

;=====================================================================
; Messages
;=====================================================================
msg_crlf    db  13,10,'$'
msg_2sp     db  '  ','$'
msg_bad     db  'Bad command or file name',13,10,'$'
msg_lhbare  db  'Required parameter missing',13,10,'$'
msg_needarg db  'Required parameter missing',13,10,'$'
msg_notfound db 'File not found',13,10,'$'
msg_nfdash  db  'File not found - ','$' ; ...and the name (say_named)
n83_bad     db  ' +,;=[]',0             ; no 8.3 name holds one (n83_part)
msg_pathnf  db  'Path not found',13,10,'$'
msg_rencur  db  'A current directory cannot be renamed',13,10,'$'
msg_toolong db  'Path too long: ','$'
msg_denied  db  'Access denied',13,10,'$'
msg_files   db  ' file(s)  ','$'
msg_bytes   db  ' bytes','$'       ; dir_putbytes ends the line
msg_mb      db  ' MB','$'
msg_free    db  ' bytes free','$'  ; then dir_endline
; Ten columns for the file count and ten for " file(s)  ": what the
; byte total on the line above is indented by.
msg_freepad db  '                    ','$'
msg_vol1    db  ' Volume in drive ','$'
msg_volis   db  ' is ','$'
msg_nolabel db  ' has no label','$'
msg_serial  db  ' Volume Serial Number is ','$'
msg_dirof   db  ' Directory of ','$' ; dir_dirof ends the lines
msg_isdir   db  '         <DIR>','$'  ; as wide as a size, 14
msg_totlist db  'Total files listed:','$'
msg_badattr db  'Invalid switch - /A accepts H, S, D, A and R',13,10,'$'
env_dircmd  db  'DIRCMD',0
msg_mdfail  db  'Unable to create directory',13,10,'$'
msg_failed  db  'Fail on INT 24',0      ; fail_note: STDERR, ASCIIZ; 6.22's
                                        ; words (SQ1)
msg_netgone db  'Network server not answering',0        ; fail_note: 59h 54
msg_netdir  db  'Network server not answering',13,10,'$' ; DIR (dir_ferrmsg)
fn_net      db  0                       ; fail_note said msg_netgone
dir_netgone db  0                       ; DIR: the label's find said 59h 54
                                        ; (1), or 83 (2: dir_hdrfail)
dir_lblpat  dd  0                       ; ...and what it looked for
msg_faildir db  'Fail on INT 24',13,10,'$'              ; ...the same
msg_faildash db ' - ',0
od_state    db  0                       ; od_dev: 0 not asked, 1 the console,
                                        ; 2 a file or another device
od_fail     db  0                       ; od_write: a write was answered Fail
od_stop     db  0                       ; ...and the command's output ended
od_byte     db  0                       ; out_dl's one byte for od_write
err_out     db  0                       ; output goes to standard error (err_on)
msg_cdfail  db  'Invalid directory',13,10,'$'
msg_rdfail  db  'Invalid path, not directory,',13,10
            db  'or directory not empty.',13,10,'$'
msg_copied  db  ' file(s) copied',13,10,'$'
msg_ovw1    db  'Overwrite ','$'
msg_ovw2    db  ' (Yes/No/All)?','$'
env_copycmd db  'COPYCMD',0
bm_name     db  'PMDOS_BATCH',0         ; the shell is running a batch
bm_entry    db  'PMDOS_BATCH=1',0       ; file or a /C command (bm_on)
bm_clear    db  'PMDOS_BATCH=',0
bm_progs    db  'XCOPY.EXE',0,'MOVE.EXE',0,0    ; the ones told (bm_on)
bm_set      db  0                       ; bm_on put bm_entry in
env_lim     dd  OFFSET env_blk + ENV_SIZE   ; env_set's room: bm_on's
                                        ; entry may use BM_ROOM more
msg_self    db  'File cannot be copied onto itself',13,10,'$'
msg_lost    db  'Content of destination lost before copy',13,10,'$'
msg_binread db  'Cannot read a device in binary mode',13,10,'$'
msg_nodest  db  'Unable to create destination',13,10,'$'
msg_wrerr   db  'Write error',13,10,'$'
msg_full    db  'Insufficient disk space',13,10,'$'
msg_dup     db  'Duplicate file name',13,10,'$'
msg_badparam db 'Invalid parameter',13,10,'$'
msg_rwmem   db  'Insufficient memory',13,10,'$'
msg_toomany db  'Too many open files',13,10,'$'
msg_manyparm db 'Too many parameters',13,10,'$'
msg_genfail db  'General failure',13,10,'$'
msg_sure    db  'All files in the directory will be deleted!',13,10
            db  'Are you sure (Y/N)? ','$'
msg_curdate db  'Current date is ','$'
day_names   db  'Sun $Mon $Tue $Wed $Thu $Fri $Sat $' ; pdate_now's, 2Ah's
                                        ; AL (0 = Sunday) times five
msg_codepage db 'Active code page: ','$'
msg_badcp   db  'Invalid code page',13,10,'$'
msg_cpnot   db  'Code page ','$'
msg_cpnotall db ' not prepared for all devices',13,10,'$'
msg_baddate db  13,10,'Invalid date',13,10,'$'  ; a blank line before,
                                        ; as COMMAND.COM's and 6.22's (S61)
msg_newdate db  'Enter new date (','$'     ; COMMAND.COM's words, as the
msg_askend  db  '): ','$'                  ; lines around them are
msg_curtime db  'Current time is ','$'
msg_newtime db  'Enter new time: ','$'
date_fmts   db  'mmddyyddmmyyyymmdd'      ; pdate_fmt's, by date_ord
msg_badtime db  13,10,'Invalid time',13,10,'$'  ; (msg_baddate)
msg_pause   db  'Press any key to continue . . .',13,10,'$'
msg_contin  db  '(continuing ','$'      ; DIR /P, after the key
msg_contend db  ')',13,10,'$'
msg_delq    db  ', Delete (Y/N)? ','$'
msg_stepq   db  ' [Y/N]?','$'
msg_echois  db  'ECHO is ','$'
msg_breakis db  'BREAK is ','$'
msg_verifyis db 'VERIFY is ','$'
msg_on      db  'on','$'
msg_off     db  'off','$'
msg_badparm db  'Parameter must be ON or OFF',13,10,'$'
msg_envfull db  'Out of environment space',13,10,'$'
msg_nopath  db  'No Path',13,10,'$'
msg_pathis  db  'PATH=','$'
msg_baddrv  db  'Invalid drive specification',13,10,'$'
msg_pathdrv db  'Invalid drive in search path',13,10,'$'  ; ext_pnosl
msg_ver1    db  'PM-DOS version ','$'
; No number in this one.  It said "version 0.29" for two releases after
; 0.29, which is the exact failure IORM's banner was cured of: a
; version written as text cannot be checked by the assembler and so is
; only ever as current as the last person to remember it.  The message
; is about a MISMATCH, and saying that is the whole job.
msg_ver2    db  'CMD.EXE was built against a different kernel',13,10,'$'
msg_verunk  db  'unknown (this kernel does not answer 21h/F1h)',13,10,'$'

pat_all     db  '*.*',0
pat_root    db  '\*.*',0
dir_lbl     db  'A:\*.*',0              ; drive letter patched by arg_drive
dir_drv     db  0                       ; 1-based drive of the listing
vs_buf      db  26 dup(0)               ; 6900h's answer (vol_serial)
lbl_buf     db  16 dup(0)               ; the label, eleven wide (lbl_pad:
                                        ; 13 used, 16 to keep what follows
                                        ; where it was in its dword)
dir_hdl     dw  0                       ; the 714Eh find handle
            dw  0
_CMD    ENDS
_CMDB   SEGMENT
find_data   db  318 dup(?)              ; one 714Eh/714Fh result record
_CMDB   ENDS
_CMD    SEGMENT
name_path   db  'PATH',0
name_prompt db  'PROMPT',0
name_comspec db 'COMSPEC',0
dflt_prompt db  '$P$G',0
lit_pathdel db  'PATH=',0               ; a value-less entry = delete
lit_allfiles db '*.*',0                 ; COPY: a directory as a source
lit_comspec db  'COMSPEC='              ; 8 bytes, then the path
COMSPEC_PFX     EQU     8
lit_dosshell db 'COMMAND.COM',0         ; what COMSPEC names: see set_comspec

;=====================================================================
; Data
;=====================================================================
echo_flag   db  1
pr_owed     db  0                       ; a line end before the next prompt
break_flag  db  0
verify_flag db  0
adv_parse   db  AP_NT                   ; how quotes are read: AP_NT at
                                        ; the console and in .CMD files,
                                        ; AP_W95 in .BAT files

break_esp   dd  0                       ; int23_hand's longjmp target
cb_hdl      dd  0
ab_esp      dd  0                       ; a FOR's command's way back from an
                                        ; Abort (xl_core); 0: none
own_val     dd  OWN_MAX dup(0)          ; what a command has open - see
own_kind    db  OWN_MAX dup(0)          ; own_add.  Kind 0: a free row
own_lvl     db  OWN_MAX dup(0)          ; [own_depth] when it was taken
in_child    db  0                       ; a 4Bh child is running
child_brk   db  0                       ; ...and our ^C or Abort ended it
brk_asking  db  0                       ; "Terminate batch job" is up
brk_abort   db  0                       ; an Abort, not a ^C (brk_batch)
own_depth   db  0                       ; FOR commands one inside another
            db  0                       ; (xl_core)

arg_ptr     dd  0
arg_raw     dd  0                       ; args before leading blanks are cut
arg1_ptr    dd  0
arg2_ptr    dd  0
copy_src    dd  -1                      ; -1: not open (cp_shutsrc)
copy_dst    dd  -1

; COPY's working set.  cp_items points into the command line itself,
; which cp_parse has cut into ASCIIZ pieces in place.
cp_items    dd  CP_MAXITEM dup(0)
cp_glue     db  CP_MAXITEM dup(0)
cp_mode     db  CP_MAXITEM dup(0)       ; each item's /A or /B
cp_curmode  db  CPM_UNSET               ; the one in force while parsing
cp_srcmode  db  CPM_UNSET               ; ...the source being read now
cp_dmode    db  CPM_UNSET               ; ...and the destination's
cp_verify   db  0                       ; /V was given
cp_oldvfy   db  0                       ; and what VERIFY was before it
cp_vfyset   db  0                       ; ...which has not been put back
cp_ztail    db  0                       ; a Ctrl-Z ended this source
cp_sdate    dw  0                       ; the source's date and time (5700h),
cp_stime    dw  0                       ; for the copy
cp_sdated   db  0                       ; ...which it has (a device has none)
cp_inexact  db  0                       ; the output is not one source as it was:
                                        ; dated now, not with the source's
cp_zbyte    db  0                       ; and the one written to end the
            db  0                       ; destination
cp_nitem    dd  0
cp_first    dd  0                       ; first source item to copy
cp_count    dd  0                       ; files copied, for the report
cp_list     db  0                       ; the sources are named as they are
                                        ; copied: a wildcard, a directory, a '+'
cp_dwild    db  0                       ; the destination is a template
cp_comma    db  0                       ; a ',' came after a '+' (cp_parse)
cp_touch    db  0                       ; "COPY A+,,": A is dated now
cp_dstptr   dd  0                       ; 0 = no destination named
cp_srcp     dd  0                       ; the source cp_file is reading
cp_hdl      dw  0
cp_pend     db  0                       ; a '+' is waiting for its item
cp_glued    db  0                       ; a '+' appeared anywhere
cp_inq      db  0                       ; cp_parse is inside a quoted span
cp_append   db  0                       ; "COPY A+B": open A, seek end
cp_todir    db  0                       ; the destination is a place
cp_concat   db  0                       ; ...so there is one output
cp_opened   db  0                       ; and it is already open
cp_ovw      db  0                       ; replace without asking: /Y
cp_answer   db  0                       ; cp_mayover's Y, N or A so far
cp_iswild   db  0                       ; the source item is a pattern
cp_xbin     db  CP_MAXITEM dup(0)       ; /B was typed for the item
cp_srcxb    db  0                       ; ...for the source being read now
cp_dstdev   db  0                       ; the output is a device
cp_dopen    db  0                       ; an output was opened (cp_appq)
cp_wrote    dd  0                       ; bytes in the output (cp_shutdst)
cp_nocount  db  0                       ; ended on a path or a drive that is
                                        ; not there: no "file(s) copied"
_CMD    ENDS
_CMDB   SEGMENT
cp_dest     db  SPATH_MAX dup(?)
cp_srcbuf   db  SPATH_MAX dup(?)
cp_dirbuf   db  SPATH_MAX dup(?)
cp_tsrc     db  SPATH_MAX dup(?)        ; cp_samefile: the source's full name
cp_tdst     db  SPATH_MAX dup(?)        ; ...and the destination's
tp_dir      db  SPATH_MAX dup(?)        ; true_pat: the directory part + "."
tp_form     db  ?                       ; ...and the CL it was asked with
_CMDB   ENDS
_CMD    SEGMENT
dir_sw      dd  0                       ; the /switches DIR was given
dir_neg     dd  0                       ; ...and the ones it was refused
dir_all     dd  0                       ; the attributes "DIR," adds
dir_allow   dd  0                       ; CL for the find: what may be there
dir_kept    dd  0                       ; rows dir_want let through
dir_ause    db  0                       ; /A was given
dir_areq    db  0                       ; ...the attributes it requires
dir_aexc    db  0                       ; ...and the ones it refuses
dir_abad    db  0                       ; ...or a letter it did not know
dir_total   dd  0                       ; /S: every directory's files
dir_tbytes  dd  0                       ; ...and every directory's bytes
dir_tbyteshi dd 0                       ; ...past 32 bits (dir_putbytes)
dir_depth   dd  0                       ; how far down the walk is
dir_found   dd  0                       ; directories that had a match
dir_hdrdone dd  0                       ; this one's heading is printed
dir_ferr    dd  0                       ; why a listing found nothing: the
                                        ; find's error, 0 if it answered
dir_errs    dd  0                       ; such errors, said where they were
dir_nrec    dd  0                       ; /O: entries in this directory
dir_nfill   dd  0                       ; ...and how many are stored
dsi_gap     dd  0                       ; dir_sortidx: the step in hand
ob_n        dd  0                       ; out_dl: characters waiting in ob_buf
ob_on       db  0                       ; ...and DIR's output is being collected
ob_dead     db  0                       ; ...and a Fail ended it (ob_flush)
            db  0,0
_CMD    ENDS
_CMDB   SEGMENT
ob_buf      db  OB_SIZE dup(?)
_CMDB   ENDS
_CMD    SEGMENT
dir_recs    dd  0                       ; the block holding them
dir_idx     dd  0                       ; and the index that gets sorted
dir_nkey    dd  0                       ; /O: how many sort keys
dir_keys    db  (DIR_MAXKEY * 2) dup(0) ; each a letter and a direction
_CMD    ENDS
_CMDB   SEGMENT
dir_dirpath db  SPATH_MAX dup(?)        ; the directory being listed
dir_fpat    db  SPATH_MAX dup(?)        ; and the pattern within it
_CMDB   ENDS
_CMD    SEGMENT
dir_subblk  dd  0                       ; where dir_subfill is putting names
walk_act    dd  0                       ; what tree_walk does at each stop
walk_rec    dd  0                       ; ...and whether it goes deeper
_CMD    ENDS
_CMDB   SEGMENT
dir_ecmd    db  144 dup(?)              ; DIRCMD's value, scanned apart
dir_eargs   db  (26 * SW_ARGMAX) dup(?) ; the line's arguments, then DIRCMD's merged in
_CMDB   ENDS
_CMD    SEGMENT
dir_lines   dd  0                       ; lines since the last /P pause
dir_where   dd  0                       ; -> the directory /P's "(continuing"
                                        ; names; 0: the drive's current one
dir_col     dd  0                       ; /W column, 0 = start of a row
sw_start    dd  0                       ; sw_scan's text, for the trim
sw_negm     dd  0                       ; the "/-x" switches of that scan
_CMD    ENDS
_CMDB   SEGMENT
sw_args     db  (26 * SW_ARGMAX) dup(?) ; and what was stuck to each letter
_CMDB   ENDS
_CMD    SEGMENT
del_sw      dd  0
del_count   dd  0                       ; what DEL /S has deleted so far,
                                        ; or kept at /P's word
dir_count   dd  0
dir_bytes   dd  0
dir_byteshi dd  0                       ; the bytes past 32 bits
tmp_a       dd  0
tmp_b       dd  0

parm_blk    dd  0                       ; environment, filled per EXEC
            dd  0                       ; tail pointer, filled per EXEC

cmd_buf     db  CMDLINE_MAX + 3 dup(0)
cwd_buf     db  68 dup(0)
_CMD    ENDS
_CMDB   SEGMENT
del_path    db  SPATH_MAX dup(?)
_CMDB   ENDS
_CMD    SEGMENT
del_pfx     dd  0
rw_n        dd  0                       ; REN: files the pattern matched
rw_fill     dd  0                       ; ...and how many were collected
rw_blk      dd  0                       ; the block they were collected in
rw_tpl      dd  0                       ; the template (rw_newname)
rw_src      dd  0                       ; the old name being renamed
rw_slen     dd  0                       ; ...its length and its last dot
rw_sdot     dd  0
rw_tlen     dd  0                       ; the template's
rw_tdot     dd  0
rw_hdl      dw  0
            dw  0
_CMD    ENDS
_CMDB   SEGMENT
rw_nbuf     db  260 dup(?)              ; the new name
rw_new      db  SPATH_MAX dup(?)        ; ...with the directory in front
rw_old      db  SPATH_MAX dup(?)        ; and the old one, the same way
_CMDB   ENDS
_CMD    SEGMENT
del_hdl     dw  0                       ; DEL's 714Eh find handle
del_err     dw  0                       ; ...and why the last one refused
_CMD    ENDS
_CMDB   SEGMENT
dir_scratch db  SPATH_MAX dup(?)
dir_hdrbuf  db  SPATH_MAX dup(?)        ; the truenamed "Directory of",
                                        ; which 7160h may make LFN_MAX long
dir_showbuf db  262 dup(?)              ; dir_dirpath as it is shown
_CMDB   ENDS
_CMD    SEGMENT
dir_fsbuf   db  8 dup(0)                ; "X:\" for 7303h
dir_fsrec   db  F73_SIZE dup(0)
verb_buf    db  QVERB_MAX + 2 dup(0)    ; a verb is a PATH, not a name:
                                        ; see the cap in vb_lp
qverb_buf   db  QVERB_MAX + 2 dup(0)    ; a quoted verb, as typed
verb_quoted db  0                       ; this command's verb was quoted
tail_glued  db  0                       ; the arguments began at a '/' with
                                        ; no blank before it: see ext_fail
            db  0,0
verb_start  dd  0                       ; where the verb began in the line
verb_slash  dd  0                       ; -> its first '/', 0 if it has none
verb_src    dd  0                       ; -> verb_buf or qverb_buf
ext_at      dd  0                       ; where try_exts writes ".XXX"
ext_lit     db  0                       ; 1: the verb has its own extension
            db  0,0,0
_CMD    ENDS
_CMDB   SEGMENT
path_buf    db  PATHDIR_MAX + QVERB_MAX + 8 dup(?)      ; dir + verb + ext
_CMDB   ENDS
_CMD    SEGMENT
tail_buf    db  130 dup(0)
dec_buf     db  28 dup(0)               ; 26 characters of a 64-bit figure, '$'
dec_bufend  label byte
pg_hi       dd  0                       ; pgrp14w: the figure's high half
date_sep    db  '-'                     ; what goes between a date's numbers,
time_sep    db  ':'                     ; and between hours and minutes
date_ord    db  0                       ; 0 mm-dd-yyyy, 1 dd-mm-yyyy, 2
                                        ; yyyy-mm-dd
dec_sep     db  ','                     ; the thousands separator
dec_pt      db  '.'                     ; the decimal point
clock24     db  0                       ; 1: the country keeps a 24-hour
                                        ; clock (38h, bit 0 at 11h)
ask_buf     db  ASK_MAX + 2 dup(0)      ; DATE's and TIME's answer (0Ah)
ctry_buf    db  34 dup(0)               ; 38h's answer
dta         db  43 dup(0)
SCRATCH_MAX     EQU     176             ; wider than a CONFIG.SYS line, so
                                        ; that inherit_env never has to trim
; These three start out empty and are addressed by their own names
; only, so they are behind the file and not in it (_CMDB, at the top).
_CMD    ENDS
_CMDB   SEGMENT
set_scratch db  SCRATCH_MAX dup(?)
env_blk     db  ENV_SIZE + BM_ROOM dup(?)
copy_buf    db  COPYBUF_SIZE dup(?)
_CMDB   ENDS
_CMD    SEGMENT

        INCLUDE BATCH.INC
        INCLUDE REDIR.INC
        INCLUDE DOSKEY.INC

_CMD    ENDS

_CMDB   SEGMENT
cmdb_end    LABEL BYTE
_CMDB   ENDS
        END
