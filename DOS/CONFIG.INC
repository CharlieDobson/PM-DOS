;=====================================================================
; CONFIG.INC - CONFIG.SYS processing
;
; Read and acted on by the KERNEL, once, before the command
; interpreter is loaded - which is the only place it can go.  A
; SHELL= line decides which interpreter to load in the first place,
; so nothing that runs after the shell could honour it.  MS-DOS put
; this in IO.SYS for the same reason, and AUTOEXEC.BAT then follows
; naturally: CONFIG.SYS configures the system, the shell starts, and
; the shell runs AUTOEXEC.BAT.
;
; The file is read through our own INT 21h.  Everything in PM-DOS runs
; at ring 0 through one flat code selector, so an INT from kernel code
; builds exactly the same frame a program's would - no stack switch,
; no special case, and no second copy of the file logic.
;
; Every statement a real DOS understands is RECOGNISED, so that a
; CONFIG.SYS carried over from a real install boots without a word of
; complaint; almost all of them then do nothing, because they describe
; machinery PM-DOS does not have.  Only an unrecognised statement is an
; error - which is what makes a typo in a PM-DOS statement visible.
;
; ADDING A STATEMENT:  add a row to cfg_table and write the handler.
; A handler is called with ESI -> the value text (everything after the
; '=', blanks trimmed off both ends, NUL terminated) and may destroy
; EAX/EBX/ECX/EDX/ESI/EDI.  Statements specific to PM-DOS go in the
; same table as the inherited ones - there is no second mechanism.
;
; Included by DOSMAIN.ASM.
;=====================================================================

; A CONFIG.SYS bigger than this is not a configuration file - but the
; SIZE IS THE SMALL HALF OF THIS AND SAYING SO IS THE LARGE ONE.  It
; was 4096 from the first day and nothing checked whether the file
; fitted: a longer one was read as far as the buffer went and the rest
; was DROPPED IN SILENCE, with no message and no clue.  PM-DOS's own
; sample CONFIG.SYS grew to 5,543 bytes over eleven releases, so its
; last third - NULLTRAP=, the whole KEYRATE block, and any statement
; anyone added at the bottom - had not been read for some time.  The
; three statements it lost all happened to be documenting defaults,
; which is exactly why nobody noticed.
;
; Found in v0.43 by adding IDEDMA= to the end of that file and
; watching it do nothing, which is the third release running where a
; test written for one thing has found something else.
;
; 16K RATHER THAN 8K, AND THE ARITHMETIC IS THE ARGUMENT.  The sample
; file gains roughly a kilobyte of its own documentation per release;
; 8192 would have been a wall again within two of them, and the wall
; is the thing being removed.  16K is a tenth of the kernel and buys
; a decade of releases.
CFG_BUF_SIZE    EQU     16384
CFG_LINE_MAX    EQU     160
CFG_KEY_MAX     EQU     16

; The walks over the file, in order.  See cfg_phaseof for which
; statement belongs to which, and why any of them has to.
CFG_PASS_KEYS   EQU     0               ; SWITCHES=, before the startup keys
CFG_PASS_DOS    EQU     1               ; DOS=, so upper memory exists, and
                                        ; SHELL=, which says where the
                                        ; system's files are
CFG_PASS_MAIN   EQU     2               ; everything else, in file order
CFG_PASS_INST   EQU     3               ; INSTALL=, after every driver

; How long the startup keys are waited for: two seconds from the time
; "Starting PM-DOS..." went up, which is DOS 6's 37 ticks.
BOOTKEY_WAIT    EQU     37

; mcf_asks (MULTICFG.INC) - which lines are asked about before they are
; acted on, and what has been answered for good.  Here and not there
; because cfg_keys, above it in the build, sets them.
CFGA_EVERY      EQU     01h             ; F8: every line, and AUTOEXEC.BAT
CFGA_YES        EQU     02h             ; nothing more: Esc, or the menu
                                        ; timed out with nobody there
CFGA_NO         EQU     04h             ; nothing more, and none of it
                                        ; runs: F5 at a question

;=====================================================================
; config_run - find CONFIG.SYS on the boot drive and act on it.
;              Its absence is not an error and never was.
;
; Unless the startup keys say otherwise (cfg_keys): with Shift held
; down or F5 pressed, none of the file is acted on, and the shell is
; told to skip AUTOEXEC.BAT too.
;=====================================================================
config_run:
        mov     al,[cur_drive]
        add     al,'A'
        mov     [cfg_name],al           ; the drive we booted from

        mov     edx,OFFSET cfg_name
        mov     ax,3D00h
        int     21h
        jc      cfg_none
        movzx   ebx,ax

        mov     ecx,CFG_BUF_SIZE
        mov     edx,OFFSET cfg_buf
        mov     ah,3Fh
        int     21h
        mov     byte ptr [cfg_bad],0
        jnc     cfg_readok
        mov     byte ptr [cfg_bad],1
        xor     eax,eax
cfg_readok:
        mov     [cfg_got],eax

        ; DID IT ALL FIT?  A read that filled the buffer exactly may
        ; have been the whole file or may have been the first part of
        ; a longer one, and those are very different: the second means
        ; statements the user wrote are about to be ignored.  One more
        ; byte settles it, and costs a call on the boot path once.
        ;
        ; THE ANSWER IS CARRIED IN MEMORY AND NOT IN THE CARRY FLAG,
        ; and that is not fussiness.  This routine used to close the
        ; file with the read's own CF held across the call in PUSHFD,
        ; which was right while nothing stood between the read and the
        ; close.  Putting a COMPARISON in between quietly changed what
        ; PUSHFD was saving - "the file is shorter than the buffer" is
        ; JB, which is CF SET - so the close preserved a carry that
        ; meant success, the test below read it as failure, and every
        ; CONFIG.SYS in the machine was abandoned in silence.  Nothing
        ; announced it because an absent CONFIG.SYS is not an error.
        mov     byte ptr [cfg_over],0
        cmp     byte ptr [cfg_bad],0
        jne     cfg_shut
        cmp     eax,CFG_BUF_SIZE
        jb      cfg_shut
        mov     ecx,1
        mov     edx,OFFSET cfg_extra
        mov     ah,3Fh
        int     21h
        jc      cfg_shut
        or      eax,eax
        jz      cfg_shut
        mov     byte ptr [cfg_over],1
cfg_shut:
        mov     ah,3Eh                  ; the handle goes back whatever
        int     21h                     ; happened, and nothing below
                                        ; needs a flag to survive it

        cmp     byte ptr [cfg_bad],0
        jne     cfg_none
        mov     eax,[cfg_got]
        or      eax,eax
        jz      cfg_none

        mov     esi,OFFSET cfg_buf      ; NUL-terminate what we read
        add     esi,eax
        mov     byte ptr [esi],0

        ; SWITCHES= BEFORE ANYTHING ELSE IS READ, because /N and /F are
        ; about whether the file is read at all: they turn the startup
        ; keys off and skip the wait for them.  DOS 6 scans for them
        ; ahead of everything else for the same reason.
        mov     dword ptr [cfg_pass],CFG_PASS_KEYS
        call    cfg_walk
        call    cfg_keys
        jc      cfg_letters             ; bypassed: none of it is acted on,
                                        ; and the volumes get their letters

        cmp     byte ptr [cfg_over],0
        je      cfg_fitted
        mov     esi,OFFSET msgCfgLong
        call    dword ptr ds:[IOS_CONSTR]
        mov     byte ptr [mcf_said],1   ; read before a menu clears it
cfg_fitted:

        ; WHICH BLOCKS: the [MENU] block, if there is one, is shown and
        ; a configuration chosen, and from here on the walks use only
        ; the lines that configuration has (MULTICFG.INC).  F5 on the
        ; menu is a safe-mode start like F5 before it.
        call    mcf_choose
        jc      cfg_letters

IFDEF PMDOS_DEBUG
        mov     esi,OFFSET msgCfgFound
        call    dword ptr ds:[IOS_CONSTR]
ENDIF

;--- walk it TWICE, and the first walk reads one statement -----------
; DOS=UMB decides whether there is any upper memory for a DEVICEHIGH
; on an earlier line to be loaded into, and a CONFIG.SYS is a
; DESCRIPTION OF A SYSTEM rather than a program: nothing in it is
; written expecting to be read top to bottom, and a user who puts
; DOS=UMB at the bottom has not made a mistake.  So the file is read
; through once for DOS=, upper memory is built, and then it is read
; again for everything else.  MS-DOS makes several passes over it for
; exactly this reason.
        mov     dword ptr [cfg_pass],CFG_PASS_DOS
        call    cfg_walk
        call    cfg_upper
        call    cfg_letters             ; and the letters it has settled
        mov     dword ptr [cfg_pass],CFG_PASS_MAIN
        call    cfg_walk
        mov     dword ptr [cfg_pass],CFG_PASS_INST
        call    cfg_walk
        ret

        ; No CONFIG.SYS, and the keys still count: they are how
        ; AUTOEXEC.BAT is skipped too.
cfg_none:
        call    cfg_letters
        jmp     cfg_keys

;---------------------------------------------------------------------
; cfg_letters - the letters CONFIG.SYS's first walk settles, walk or
;               no walk: the tables grown to the disks' last volume
;               past P: (ds_grow; LASTDRIVE= has grown them already if
;               it asks for more), the current directory array sized
;               for them while no driver has used the arena yet
;               (vdm_cdsgrow), and the volumes past P: given their
;               letters before a DEVICE= line takes one (ds_unpark).
;               Once.  Registers are the caller's to have saved.
;
; ALSO WITH NO CONFIG.SYS AND WITH ITS LINES BYPASSED, as 6.22 gives the
; disks their letters before it reads the file.
;---------------------------------------------------------------------
cfg_letters:
        call    ds_grow                 ; FAT.INC
        call    vdm_cdsgrow             ; VDM.INC
        jmp     ds_unpark               ; FAT.INC

;=====================================================================
; cfg_keys - the startup keys.  CF set if they bypassed CONFIG.SYS and
;            AUTOEXEC.BAT, which is done here: the message, and /D on
;            the shell's tail, which is DOS 6's way of telling the
;            interpreter to skip AUTOEXEC.BAT.
;
; Shift held down, or F5, while "Starting PM-DOS..." is on the screen.
; PMIO noted when that went up (GV_BOOTTICK) and whether the BIOS had
; seen either key before the kernel took the keyboard (GV_BOOTKEY).
; The wait runs until two seconds after the message and ends early at
; any key or a Shift; then the first key in the queue decides.  A key
; that is not F5 is left where it is - it was typed for whatever runs
; next.  Every F5 at the front of the queue is taken off it, because
; people press it more than once and the rest would reach the prompt.
;
; F8 IS THE THIRD KEY, and it does not bypass anything: every line of
; CONFIG.SYS is then asked about before it is acted on, and so is
; AUTOEXEC.BAT (mcf_ask and mcf_autoexec, MULTICFG.INC).  It is taken
; off the queue like F5.  Shift or F5 with it still means safe mode,
; which is DOS 6's order.
;
; SWITCHES=/N turns the keys off.  SWITCHES=/F skips the wait, so only
; a key already pressed counts.
;=====================================================================
cfg_keys:
        cmp     byte ptr [cfg_nokeys],0
        jne     ck_normal
        cmp     byte ptr [cfg_nowait],0
        jne     ck_look
ck_wait:
        call    ck_any
        jnz     ck_look
        call    dword ptr ds:[IOS_TICKS]
        sub     eax,dword ptr ds:[GV_BOOTTICK]
        jae     ck_since
        add     eax,TICKS_PER_DAY       ; past midnight since the message
ck_since:
        cmp     eax,BOOTKEY_WAIT
        jae     ck_look
        sti
        hlt                             ; until the next tick or key
        jmp     short ck_wait

ck_look:
        mov     dl,byte ptr ds:[GV_BOOTKEY]
        test    byte ptr ds:[BDA_KBFLAG],BDAK_LSHIFT OR BDAK_RSHIFT
        jz      ck_f5
        or      dl,BOOTK_SHIFT
ck_f5:
        movzx   ebx,word ptr ds:[BDA_KBHEAD]
        cmp     bx,word ptr ds:[BDA_KBTAIL]
        je      ck_decide               ; nothing waiting
        mov     dh,BOOTK_F5
        cmp     word ptr ds:[ebx+BDA_BASE],3F00h        ; F5
        je      ck_eat
        mov     dh,BOOTK_F8
        cmp     word ptr ds:[ebx+BDA_BASE],4200h        ; F8
        jne     ck_decide
ck_eat:
        push    edx
        call    dword ptr ds:[IOS_CONIN]        ; take it off the queue
        pop     edx
        or      dl,dh
        jmp     short ck_f5
ck_decide:
        test    dl,BOOTK_SHIFT OR BOOTK_F5
        jnz     ck_bypass
        test    dl,BOOTK_F8
        jz      ck_normal

        ; F8: every line asked about, and no countdown on the menu -
        ; the person who pressed it is there
        mov     esi,OFFSET msgCfgStep
        call    dword ptr ds:[IOS_CONSTR]
        or      byte ptr [mcf_asks],CFGA_EVERY
        mov     byte ptr [mcf_typed],1
ck_normal:
        clc
        ret
ck_bypass:
        call    cfg_bypass
        stc
        ret

;---------------------------------------------------------------------
; cfg_bypass - a safe-mode start: Shift or F5 at "Starting PM-DOS...",
;              or F5 on the startup menu.  Says so, and puts /D on the
;              shell's tail, which is DOS 6's way of telling the
;              interpreter to skip AUTOEXEC.BAT.
;---------------------------------------------------------------------
cfg_bypass:
        mov     esi,OFFSET msgCfgSafe
        call    dword ptr ds:[IOS_CONSTR]

        ; The USB controllers stay the BIOS's: a keyboard the kernel's
        ; driver could not take is still a keyboard through the BIOS's
        ; emulation, which is what a safe mode is for.
        mov     byte ptr [usb_on],0
        mov     byte ptr [ahci_on],0    ; and the SATA disks the BIOS's

        ; A drive not shut down properly is asked about rather than
        ; checked: CHKDSK at boot may be the very thing that needed a
        ; safe-mode start to get past (VOLFLAG.INC).
        cmp     byte ptr [autoc_mode],AUTOC_ON
        jne     cbp_tail
        mov     byte ptr [autoc_mode],AUTOC_ASK
cbp_tail:
        mov     byte ptr [mcf_asks],CFGA_YES    ; and nothing more is asked
        mov     al,'D'
        ; fall into cfg_tailsw

;---------------------------------------------------------------------
; cfg_tailsw - AL = a letter: " /letter" onto the end of the shell's
;              tail - /D to skip AUTOEXEC.BAT, /Y to step through it.
;              With no room left it is not added, as DOS 6 did.
;---------------------------------------------------------------------
cfg_tailsw:
        movzx   ecx,byte ptr [shell_tail]
        cmp     ecx,7Eh - 3             ; no room: DOS 6 gave up here too
        ja      cts_out
        lea     edi,[shell_tail+ecx+1]
        mov     byte ptr [edi],' '
        mov     byte ptr [edi+1],'/'
        mov     byte ptr [edi+2],al
        mov     byte ptr [edi+3],0Dh
        add     byte ptr [shell_tail],3
cts_out:
        ret

;---------------------------------------------------------------------
; ck_any - ZF clear if a startup key may have been pressed: one the
;          BIOS saw, a Shift down now, or any key waiting.
;---------------------------------------------------------------------
ck_any:
        cmp     byte ptr ds:[GV_BOOTKEY],0
        jne     cka_out
        test    byte ptr ds:[BDA_KBFLAG],BDAK_LSHIFT OR BDAK_RSHIFT
        jnz     cka_out
        mov     ax,word ptr ds:[BDA_KBHEAD]
        cmp     ax,word ptr ds:[BDA_KBTAIL]
cka_out:
        ret

;=====================================================================
; cfg_upper - act on EMS= and DOS=UMB, in between the two walks.
;
; EMS FIRST, AND THAT ORDER IS THE WHOLE OF THE ARRANGEMENT BETWEEN
; THEM.  Both want 16K pages of C0000h-EFFFFh that nothing decodes and
; both find them with the same probe, so the page frame is reserved
; out of umb_state before umb_init has laid a chain over anything.
; Reversing these two lines would leave the frame inside a UMB, which
; is a page a program may have been given and which this kernel would
; then remap underneath it.
;
; Silent when it works, because a real DOS says nothing here and the
; shipped CONFIG.SYS is meant to boot without a word.  NOT silent when
; it fails: the user asked for it in writing and did not get it, and a
; machine that quietly loads everything low looks exactly like a
; machine where the statement was never read.
;=====================================================================
cfg_upper:
        cmp     dword ptr [ems_wanted],0
        je      cup_umb
        call    ems_init
        jnc     cup_umb
        mov     esi,OFFSET msgNoEms
        call    dword ptr ds:[IOS_CONSTR]
cup_umb:
        cmp     dword ptr [umb_wanted],0
        je      cup_out
        call    umb_init
        jnc     cup_out
        mov     esi,OFFSET msgNoUmb
        call    dword ptr ds:[IOS_CONSTR]
cup_out:
        ret

;=====================================================================
; cfg_walk - one pass over cfg_buf, a line at a time.
;
; WHICH LINES COUNT is MULTICFG.INC's business: the lines above the
; first [block] always do, and after that mcf_header decides at each
; [block] line.  The first walk, for SWITCHES=, reads them all.
;=====================================================================
cfg_walk:
        mov     byte ptr [mcf_on],1
        mov     byte ptr [mcf_seen],0
        mov     byte ptr [mcf_stop],0
        mov     dword ptr [mcf_depth],0
        mov     esi,OFFSET cfg_buf
        ; fall into cfg_lines

;---------------------------------------------------------------------
; cfg_lines - act on the lines from ESI to the end of the file - or,
;             inside an INCLUDE, to the end of the included block,
;             which mcf_header marks with mcf_stop.  mcf_include calls
;             it for that, so a block can be walked from inside a walk.
;---------------------------------------------------------------------
cfg_lines:
        call    cfg_getline
        jc      cfg_done
        push    esi
        call    cfg_do_line
        pop     esi
        cmp     byte ptr [mcf_stop],0
        je      cfg_lines
cfg_done:
        ret

;---------------------------------------------------------------------
; cfg_getline - ESI -> a line in cfg_buf.  The line into cfg_line_buf,
;               NUL-terminated and cut at CFG_LINE_MAX, [cfg_lstart] ->
;               where it began, ESI -> the line after it.  CF set at
;               the end of the file, with nothing to act on.
;
; A COPY, NOT A TRANSLATION: the first CFG_LINE_MAX - 1 characters are
; the file's as they are, so a place in cfg_line_buf is the same
; distance from [cfg_lstart] in cfg_buf.  The menu keeps its names
; and texts by that (MULTICFG.INC).  CR, CRLF and bare LF all end a
; line.  A Ctrl-Z ends the file, even part-way along a line, which is
; then not acted on - as it was before this was a routine of its own.
;---------------------------------------------------------------------
cfg_getline:
        mov     [cfg_lstart],esi
        mov     edi,OFFSET cfg_line_buf
        xor     ecx,ecx
        cmp     byte ptr [esi],0
        je      cgl_eof
cgl_cp:
        mov     al,[esi]
        or      al,al
        jz      cgl_end
        cmp     al,1Ah
        je      cgl_eof
        cmp     al,13
        je      cgl_term
        cmp     al,10
        je      cgl_term
        cmp     ecx,CFG_LINE_MAX - 1
        jae     cgl_skip
        mov     [edi],al
        inc     edi
        inc     ecx
cgl_skip:
        inc     esi
        jmp     short cgl_cp
cgl_term:
        inc     esi
        cmp     al,13
        jne     cgl_end
        cmp     byte ptr [esi],10
        jne     cgl_end
        inc     esi
cgl_end:
        mov     byte ptr [edi],0
        clc
        ret
cgl_eof:
        mov     byte ptr [edi],0
        stc
        ret

;=====================================================================
; cfg_do_line - act on the one line in cfg_line_buf.
;=====================================================================
cfg_do_line:
        mov     esi,OFFSET cfg_line_buf
        call    cfg_blanks
        cmp     byte ptr [esi],0
        je      cdl_out
        cmp     byte ptr [esi],';'      ; a comment, by convention
        je      cdl_out
        cmp     byte ptr [esi],'['      ; [menu] / [common] / [block]:
        je      mcf_header              ; which of them count, MULTICFG.INC
        cmp     byte ptr [mcf_on],0     ; in a block this start does not
        je      cdl_out                 ; use
        call    cfg_keyword
        jz      cdl_out

;--- dispatch --------------------------------------------------------
        mov     ebx,OFFSET cfg_table
cdl_lp:
        mov     edi,[ebx]
        or      edi,edi
        jz      cdl_unknown
        mov     esi,OFFSET cfg_key
cdl_cmp:
        mov     al,[esi]
        cmp     al,[edi]
        jne     cdl_miss
        or      al,al
        jz      cdl_hit
        inc     esi
        inc     edi
        jmp     short cdl_cmp
cdl_miss:
        add     ebx,8
        jmp     short cdl_lp
cdl_hit:
        ; INCLUDE= IS ON EVERY WALK BUT THE FIRST: the block it names
        ; has statements of every phase in it, and each walk wants its
        ; own of them from there.
        mov     eax,[ebx+4]
        cmp     eax,OFFSET mcf_include
        je      cdl_include
        ; NUMLOCK= above the first block is acted on by the first walk,
        ; so that it is set before the menu (MULTICFG.INC)
        cmp     dword ptr [cfg_pass],CFG_PASS_KEYS
        jne     cdl_phase
        cmp     eax,OFFSET cfg_numlock
        je      mcf_numfirst
cdl_phase:
        ; ONE WALK PER PHASE, AND THE HANDLER SAYS WHICH PHASE IT IS
        ; IN.  A statement acted on out of order is a statement acted
        ; on before the thing it needs exists - DOS=UMB before a
        ; DEVICEHIGH could load into it, every DEVICE= before an
        ; INSTALL= is entitled to the drivers.
        call    cfg_phaseof
        cmp     eax,[cfg_pass]
        jne     cdl_out
        ; F8 at startup, or DEVICE?= - asked first, and an N skips it
        call    mcf_ask
        jc      cdl_out
cdl_go:
IFDEF PMDOS_DEBUG
        mov     esi,OFFSET msgCfgLine
        call    dword ptr ds:[IOS_CONSTR]
        mov     esi,OFFSET cfg_line_buf
        call    dword ptr ds:[IOS_CONSTR]
        mov     esi,OFFSET msgCrLf
        call    dword ptr ds:[IOS_CONSTR]
ENDIF
        mov     esi,[cfg_val]
        call    dword ptr [ebx+4]
cdl_out:
        ret

cdl_unknown:
        cmp     dword ptr [cfg_pass],CFG_PASS_MAIN
        jne     cdl_out                 ; complain once, on the main walk
        call    cfg_show_line
        mov     esi,OFFSET msgCfgBadCmd
        call    dword ptr ds:[IOS_CONSTR]
        ret

cdl_include:
        cmp     dword ptr [cfg_pass],CFG_PASS_KEYS
        je      cdl_out                 ; the first walk reads every line
        mov     esi,[cfg_val]           ; anyway
        jmp     mcf_include

;---------------------------------------------------------------------
; cfg_keyword - ESI -> the first non-blank of a line in cfg_line_buf.
;               The statement's name, in capitals, into cfg_key; its
;               value - past the blanks, one '=' and the blanks again,
;               with trailing blanks cut off - at [cfg_val].  ZF set if
;               there is no name.
;
; A '?' STRAIGHT AFTER THE NAME - DEVICE?=C:\X.SYS - asks about the
; line before it is acted on (mcf_ask), as in DOS 6, and sets
; cfg_qline.  Straight after: "DEVICE ?=" is not that, in DOS either.
;---------------------------------------------------------------------
cfg_keyword:
        mov     byte ptr [cfg_qline],0
        mov     edi,OFFSET cfg_key
        xor     ecx,ecx
ckw_lp:
        mov     al,[esi]
        or      al,al
        jz      ckw_end
        cmp     al,'='
        je      ckw_end
        cmp     al,'?'
        je      ckw_end
        cmp     al,' '
        je      ckw_end
        cmp     al,9
        je      ckw_end
        call    fsr_fold
        cmp     ecx,CFG_KEY_MAX - 1
        jae     ckw_skip
        mov     [edi],al
        inc     edi
        inc     ecx
ckw_skip:
        inc     esi
        jmp     short ckw_lp
ckw_end:
        mov     byte ptr [edi],0
        cmp     byte ptr [esi],'?'
        jne     ckw_value
        mov     byte ptr [cfg_qline],1
        inc     esi
ckw_value:
        call    cfg_blanks
        cmp     byte ptr [esi],'='
        jne     ckw_noeq
        inc     esi
        call    cfg_blanks
ckw_noeq:
        mov     [cfg_val],esi
        call    cfg_trim
        or      ecx,ecx
        ret

;---------------------------------------------------------------------
; cfg_phaseof - EBX -> a cfg_table row.  EAX = the walk that row's
;               statement belongs to.
;
; Kept here as a list of exceptions rather than a column in the table,
; because it IS a list of exceptions: SWITCHES= has to be first, two
; statements have to be early, two have to be late, and the other
; twenty-odd genuinely do not care.  A fifth phase goes in as two more
; lines.
;---------------------------------------------------------------------
cfg_phaseof:
        mov     eax,[ebx+4]
        cmp     eax,OFFSET cfg_switches ; before the startup keys, which
        je      cph_keys                ; it can turn off
        cmp     eax,OFFSET cfg_dos
        je      cph_first
        cmp     eax,OFFSET cfg_ems      ; for the same reason as DOS=: the
        je      cph_first               ; frame is reserved out of upper
                                        ; memory before the chain is laid
                                        ; over what is left, and both of
                                        ; those happen between the walks
        cmp     eax,OFFSET cfg_shell    ; where the interpreter is, is where
        je      cph_first               ; the system's other files are looked
                                        ; for (sys_open, DOSMAIN.ASM), and a
                                        ; COUNTRY= line above the SHELL= one
                                        ; has to find COUNTRY.SYS there too
        cmp     eax,OFFSET cfg_vme      ; before any DEVICE= line runs a
        je      cph_first               ; driver in a box
        cmp     eax,OFFSET cfg_lastdrv  ; how many letters, before any
        je      cph_first               ; DEVICE= line takes one, and
                                        ; before vdm_cdsgrow sizes the
                                        ; current directories for them
        cmp     eax,OFFSET cfg_install
        je      cph_last
        cmp     eax,OFFSET cfg_insthigh
        je      cph_last
        mov     eax,CFG_PASS_MAIN
        ret
cph_keys:
        mov     eax,CFG_PASS_KEYS
        ret
cph_first:
        mov     eax,CFG_PASS_DOS
        ret
cph_last:
        mov     eax,CFG_PASS_INST
        ret

;=====================================================================
; Statement handlers.  ESI -> the value text.
;=====================================================================

;---------------------------------------------------------------------
; SHELL=path [arguments]
;
; The one statement with teeth: it decides which interpreter the
; kernel loads and what tail it gets.  Leaving "/P" off is meaningful
; rather than a mistake - it is how you get an interpreter that does
; not run AUTOEXEC.BAT and that EXIT can terminate.
;
; A PROGRAM THAT DOES NOT LOAD AS THE INTERPRETER is said once, when
; CMD.EXE is started in its place (shell_restart, DOSMAIN.ASM): a line
; acted on sets shell_cfg, a line not acted on (F5, F8's N, a block not
; chosen) leaves it clear.  The line is kept as typed: CMD.EXE is a
; 32-bit program.
;---------------------------------------------------------------------
cfg_shell:
        mov     byte ptr [shell_cfg],1  ; for shell_restart's word, should
                                        ; the program named not load
        mov     edi,OFFSET shell_name
        mov     ecx,SHELLNAME_MAX
        mov     edx,OFFSET shell_tail
        mov     ah,0                    ; no blank in front of the tail
        call    cfg_pathtail
        jc      cfg_badparm
        ret

;---------------------------------------------------------------------
; BREAK=ON|OFF - extended Ctrl-C checking at startup: with it on, a
;                program's every DOS call looks for a ^C (brk_call in
;                INT21.INC), not only its screen and keyboard calls.
;                33h reads and sets the same byte, and a Windows
;                handover passes it on to RMDOS (RMHF_BREAK).
;---------------------------------------------------------------------
cfg_break:
        call    cfg_onoff
        jc      cfg_badparm
        mov     byte ptr [break_flag],al
        ret

;---------------------------------------------------------------------
; NUMLOCK=ON|OFF - which way the numeric keypad starts.  Saying nothing
;                  leaves it as the BIOS did.
;
; The lock is a bit at 40:17 and the keyboard driver lights the light
; from it on the next tick of the clock (kb_tick in IO\KEYBD.INC), so
; the bit is the whole of it.
;---------------------------------------------------------------------
cfg_numlock:
        call    cfg_onoff
        jc      cfg_badparm
        jnz     cnl_on
        and     byte ptr ds:[BDA_KBFLAG],NOT BDAK_NUM
        ret
cnl_on:
        or      byte ptr ds:[BDA_KBFLAG],BDAK_NUM
        ret

;---------------------------------------------------------------------
; SWITCHES=/F /N /K /W /E - read in a walk of its own, ahead of the
;               rest of the file, for the startup keys (cfg_keys):
;
;   /N  Shift and F5 do nothing at startup
;   /F  no wait for them: only a key already pressed counts
;
; /K, /W and /E are DOS 6's too and are accepted without doing
; anything - see the note on the inert statements below.  No switch at
; all is not an error, and neither is one this does not know.
;---------------------------------------------------------------------
cfg_switches:
        lodsb
        or      al,al
        jz      csw_out
        cmp     al,'/'
        jne     cfg_switches
        mov     al,[esi]
        call    fsr_fold
        cmp     al,'N'
        jne     csw_notn
        mov     byte ptr [cfg_nokeys],1
csw_notn:
        cmp     al,'F'
        jne     cfg_switches
        mov     byte ptr [cfg_nowait],1
        jmp     short cfg_switches
csw_out:
        ret

;---------------------------------------------------------------------
; Accepted, and deliberately inert.
;
; Every statement a real DOS understands is recognised here and does
; nothing, so that a CONFIG.SYS carried over from a real install
; loads without a word of complaint.  They describe machinery PM-DOS
; does not have and mostly does not want: it caches per volume rather
; than in BUFFERS and has no FCB table to size.  They are advisory in
; a real CONFIG.SYS too.
;
; NINE STATEMENTS HAVE LEFT THIS LIST and the way they left it is
; worth keeping in view.  NUMLOCK= is the ninth: it waited for the lock
; keys to be tracked and their lights driven, and went the day they
; were (cfg_numlock).  COUNTRY= was the eighth: it waited here for
; country tables, and they are a file now (cfg_country in NLS.INC).  DEVICE= and DEVICEHIGH= sat here "for now"
; with a note saying they would not stay; they went in v0.37 and
; v0.38.  DOS= sat here with a note saying that HIGH,UMB described a
; memory model that did not exist - which was true of a flat unpaged
; kernel and stopped being true when the A20 gate needed page tables.
; SET=, INSTALL=, INSTALLHIGH=, FILES= and LASTDRIVE= went in v0.39.
; A statement parked here is a statement waiting for its machinery,
; and the note beside it is what says which.
;
; FCBS= HAS LEFT TOO (2026-12-24): the files FCBs open have a table of
; their own now, the slots past FILES=, and FCBS= sizes it (cfg_fcbs).
;
; WHAT IS LEFT, AND WHY EACH ONE STAYS - because "inert" without a
; reason is indistinguishable from "not done yet", and BUFFERS= and
; STACKS= will never be done:
;
;   BUFFERS=    PM-DOS caches per volume, not in a global pool.  There
;               is no number here to set.
;   STACKS=     interrupt stack switching, which this kernel does in
;               hardware through the TSS.
;   DRIVPARM=   overrides a block driver's BPB.  There is something
;               to override as of v0.40, so this is now real work
;               rather than a statement with no subject.
;   SWITCHES=   HALF OF IT HAS LEFT: /F and /N are real since the
;               startup keys arrived (cfg_switches, which keeps this
;               list's other half accepted and inert).  /K HAS
;               ACQUIRED A SUBJECT since this note was written.  It
;               means "treat the keyboard as an 84-key one", and until
;               v0.42 that was the only kind here; now KEYBD.INC
;               reports the E0 cursor pad, F11 and F12 and the Alt
;               rows, so there is something for /K to take away.  It
;               is the one statement in this list that has moved from
;               "never" to "real work", and the work is small: fold
;               the extended codes to their conventional equivalents
;               and refuse the two keys an 84-key board does not have.
;
; THE [MENU] FAMILY HAS LEFT TOO, and it is the tenth.  MENUITEM=,
; SUBMENU=, MENUDEFAULT= and MENUCOLOR= sat here while every block was
; read and none chosen from; they are read in their [MENU] block now
; (MULTICFG.INC), and INCLUDE= with them.  Outside a menu block the
; four still mean nothing, so cfg_menuonly accepts them there without
; a word - and without asking about them, which is the one thing that
; tells it from cfg_ignore.
;---------------------------------------------------------------------
cfg_ignore:
IFDEF PMDOS_DEBUG
        mov     esi,OFFSET msgCfgInert
        call    dword ptr ds:[IOS_CONSTR]
ENDIF
        ret

cfg_menuonly:
        ret

;---------------------------------------------------------------------
; REM - a comment
;---------------------------------------------------------------------
cfg_rem:
        ret

;---------------------------------------------------------------------
; SET name=value - a variable in the MASTER ENVIRONMENT.
;
; THE MASTER ENVIRONMENT IS THE KERNEL'S, and until now there was no
; such thing: COMMAND.COM started with an empty block and put COMSPEC
; in it, and nothing the machine had been configured with could reach
; the shell at all.  That is what SET= in CONFIG.SYS is for - PATH and
; TEMP and PROMPT set before AUTOEXEC.BAT runs, and set for every
; program in the machine rather than for one interpreter.
;
; It goes to the shell the way an environment goes to any program:
; copied into its slot behind its PSP with PSP_ENV pointing at it,
; which is exactly what exec_setenv already does for a child of 4Bh.
; The interpreter reads it there and seeds its own block from it.  A
; second mechanism would have been a second thing to get wrong.
;
; "SET NAME=" with nothing after the equals DELETES the variable, here
; as everywhere else, which is why this is not simply an append.
;---------------------------------------------------------------------
cfg_set:
        call    menv_set
        jc      cfg_badparm
        ret

;---------------------------------------------------------------------
; menv_set - ESI -> "NAME=value", ASCIIZ.  Replaces any entry with the
;            same name; an empty value deletes it.  CF if the name is
;            malformed or the block is full.
;
; The name is UPPERCASED on the way in.  DOS stores them that way and
; every lookup in the machine - COMMAND's env_find, a program's own
; walk of the block - compares them raw, so a lower-case name stored
; here would be a variable nobody could find and nobody could unset.
;---------------------------------------------------------------------
menv_set:
        pushad

;--- copy it to the scratch, uppercasing as far as the '=' -----------
        mov     edi,OFFSET menv_tmp
        xor     ecx,ecx                 ; name length, up to and incl '='
        xor     edx,edx                 ; 0 = still in the name
        xor     ebx,ebx                 ; total length
ms_copy:
        mov     al,[esi]
        or      al,al
        jz      ms_copied
        cmp     ebx,MENV_LINE - 2
        jae     ms_bad
        or      edx,edx
        jnz     ms_store
        cmp     al,'='
        je      ms_iseq
        call    fsr_fold
        jmp     short ms_store
ms_iseq:
        mov     edx,1                   ; past the equals: value text, as
        lea     ecx,[ebx+1]             ; typed
ms_store:
        mov     [edi],al
        inc     edi
        inc     esi
        inc     ebx
        jmp     short ms_copy
ms_copied:
        mov     byte ptr [edi],0
        or      ecx,ecx
        jz      ms_bad                  ; no '=' at all: not a SET
        cmp     ecx,1
        je      ms_bad                  ; "=value": no name either

;--- take out any entry that already has this name -------------------
        mov     esi,OFFSET master_env
        xor     edx,edx                 ; offset of the entry
ms_find:
        cmp     edx,[master_envlen]
        jae     ms_notthere
        cmp     byte ptr [esi+edx],0
        je      ms_notthere             ; the empty string ends the block
        push    ecx
        push    edx
        mov     edi,OFFSET menv_tmp
        lea     ebx,[esi+edx]
ms_cmp:
        mov     al,[edi]
        cmp     al,[ebx]
        jne     ms_nomatch
        inc     edi
        inc     ebx
        dec     ecx
        jnz     ms_cmp
        pop     edx                     ; matched name and '=' both
        pop     ecx
        jmp     short ms_remove
ms_nomatch:
        pop     edx
        pop     ecx
ms_skip:
        cmp     edx,[master_envlen]
        jae     ms_notthere
        mov     al,[esi+edx]
        inc     edx
        or      al,al
        jnz     ms_skip
        jmp     short ms_find

;--- shift the rest of the block down over it ------------------------
ms_remove:
        push    ecx
        mov     ebx,edx                 ; EBX = where it starts
        mov     edi,edx                 ; EDI = one past its NUL
ms_rlen:
        mov     al,[esi+edi]
        inc     edi
        or      al,al
        jnz     ms_rlen
        mov     ecx,[master_envlen]
        sub     ecx,edi                 ; bytes that follow it
        push    esi
        push    edi
        lea     edx,[esi+ebx]
        add     esi,edi
        mov     edi,edx
        rep     movsb
        pop     edi
        pop     esi
        mov     eax,edi
        sub     eax,ebx                 ; how long the entry was
        sub     [master_envlen],eax
        pop     ecx
        cmp     dword ptr [master_envlen],1
        ja      ms_notthere
        mov     dword ptr [master_envlen],0     ; nothing left: no block
ms_notthere:

;--- "NAME=" with no value has done its whole job by deleting --------
        mov     edi,OFFSET menv_tmp
        cmp     byte ptr [edi+ecx],0
        je      ms_done

;--- append, over the terminator if there is one ---------------------
        mov     edx,[master_envlen]
        or      edx,edx
        jz      ms_at
        dec     edx                     ; write over the empty string
ms_at:
        mov     esi,OFFSET menv_tmp
        mov     edi,esi
        xor     eax,eax
        or      ecx,-1
        cld
        repne   scasb
        not     ecx                     ; ECX = its length with the NUL
        lea     eax,[edx+ecx]
        cmp     eax,MENV_MAX - 2        ; room for it and the empty string,
        ja      ms_bad                  ; or nothing is written
        mov     edi,OFFSET master_env
        add     edi,edx
ms_app:
        mov     al,[esi]
        mov     [edi],al
        inc     esi
        inc     edi
        inc     edx
        or      al,al
        jnz     ms_app
        mov     byte ptr [edi],0        ; and the empty string after it
        inc     edx
        mov     [master_envlen],edx
ms_done:
        popad
        clc
        ret
ms_bad:
        popad
        stc
        ret

;=====================================================================
; cfg_shellenv - hand the master environment to the interpreter.
;                Called from shell_restart, after build_psp.
;
; It goes through exec_env / exec_setenv rather than being copied
; straight into the slot, because that is the one routine that knows
; where a program's environment lives and how PSP_ENV is filled in,
; and there is nothing else running at this point to want the buffer.
; An empty master environment leaves exec_envlen at zero, which is
; exactly the "no environment" case exec_setenv already handles - so a
; CONFIG.SYS with no SET= line leaves the shell exactly as it was.
;=====================================================================
cfg_shellenv:
        pushad
        mov     byte ptr [exec_qpath],0 ; no block, no path: see below
        mov     ecx,[master_envlen]
        mov     [exec_envlen],ecx
        jecxz   cse_out
        mov     esi,OFFSET master_env
        mov     edi,OFFSET exec_env
        rep     movsb
        ; With a block, the interpreter's own path goes behind it as any
        ; program's does (exec_setenv).  shell_name is the one that
        ; loaded - DOSMAIN keeps it true for F1h AL=3.
        mov     esi,OFFSET shell_name
        mov     edi,OFFSET exec_qpath
        mov     ecx,EXEC_PATH_MAX - 1
        call    exec_cpz
cse_out:
        call    exec_setenv
        popad
        ret

;---------------------------------------------------------------------
; DOS=HIGH|LOW[,UMB|NOUMB] - answered a word at a time.
;
; UMB is the half with teeth.  It builds upper memory - probes what is
; out there, backs the empty pages from the arena, lays an MCB chain
; over the result, and joins that chain onto the conventional one - and
; without it DEVICEHIGH and LOADHIGH mean what they have always meant
; here, which is "load it low and say nothing".  See UMB.INC.
;
; THIS STATEMENT IS READ BEFORE ANY OTHER, whatever line it is on.  A
; CONFIG.SYS that says DEVICEHIGH on line one and DOS=UMB on line ten
; is not unusual and is not wrong - the statements describe a system
; and not a sequence - so config_run walks the file twice and this
; handler is the whole of the first walk.  MS-DOS makes several passes
; for the same reason.
;
; HIGH is accepted and does nothing, and that is not the same kind of
; nothing.  It asks for the kernel to be moved into the HMA, and this
; kernel is 32-bit and lives at 110000h; the 64K at 100000h is the
; guest's, deliberately, and giving it away is what DOS=HIGH would
; mean here.  The answer is no and the statement is not an error.
;---------------------------------------------------------------------
cfg_dos:
cdo_word:
        call    cfg_blanks
        cmp     byte ptr [esi],0
        je      cdo_out
        mov     edi,OFFSET cfgw_umb
        call    cfg_iskw_part
        jnc     cdo_umb
        mov     edi,OFFSET cfgw_noumb
        call    cfg_iskw_part
        jnc     cdo_noumb
        mov     edi,OFFSET cfgw_high
        call    cfg_iskw_part
        jnc     cdo_next
        mov     edi,OFFSET cfgw_low
        call    cfg_iskw_part
        jnc     cdo_next
        jmp     cfg_badparm
cdo_umb:
        mov     dword ptr [umb_wanted],1
        jmp     short cdo_next
cdo_noumb:
        mov     dword ptr [umb_wanted],0
cdo_next:
        call    cfg_blanks
        cmp     byte ptr [esi],','
        jne     cdo_out
        inc     esi
        jmp     short cdo_word
cdo_out:
        ret

;---------------------------------------------------------------------
; cfg_iskw_part - ESI -> text, EDI -> a keyword.  Like cfg_iskw, but
;                 for a word inside a list: it matches a PREFIX and
;                 leaves ESI past it, where cfg_iskw wants the whole
;                 of the value and nothing after it.
;
; "DOS=HIGH,UMB" has to be read a word at a time, and the separator is
; not a terminator to the routine that reads the word.
;---------------------------------------------------------------------
cfg_iskw_part:
        push    eax
        push    ebx
        mov     ebx,esi
ckp_cmp:
        mov     al,[edi]
        or      al,al
        jz      ckp_end
        mov     al,[ebx]
        call    fsr_fold
        cmp     al,[edi]
        jne     ckp_no
        inc     ebx
        inc     edi
        jmp     short ckp_cmp
ckp_end:
        mov     al,[ebx]                ; and it must end there: UMBFOO is
        or      al,al                   ; not UMB
        jz      ckp_yes
        cmp     al,','
        je      ckp_yes
        cmp     al,' '
        je      ckp_yes
        cmp     al,9
        jne     ckp_no
ckp_yes:
        mov     esi,ebx
        pop     ebx
        pop     eax
        clc
        ret
ckp_no:
        pop     ebx
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; FILES=n - how many files the system will have open at once.
;
; IT IS THE SYSTEM FILE TABLE AND NOT A PER-PROGRAM LIMIT, here as in
; real DOS: one table, shared, and a handle is an index into it.  Real
; DOS defaults to eight and everybody writes FILES=30 or FILES=40 to
; get past it; on PM-DOS the statement can say up to sixty-four
; (FILES_TOP) and chooses how much of the table to hand out - plus the
; two standard slots MS-DOS does not have (STD_EXTRA, PMDOS.INC), so a
; DOS program opens as many files as on 6.22.
;
; A LINE ASKING FOR MORE THAN THERE IS GETS WHAT THERE IS, silently.
; Real DOS refuses a line over its own ceiling of 255 instead: on 6.22
; FILES=256 is "Bad command or parameters" and FILES stays at eight.
; Here a FILES=100 line still gets the most there is, which is why
; raising the table to sixty-four mattered more than making the
; statement adjustable.  At thirty-two a FILES=40 line was a promise
; the kernel could not keep and did not say so.  Now the only lines it
; cannot keep are ones no CONFIG.SYS in the world contains.
;
; The low bound is eight, because that is DOS's own floor and three of
; the entries are the standard handles before any program starts.
;---------------------------------------------------------------------
cfg_files:
        call    cfg_num
        jc      cfg_badparm
        cmp     eax,8
        jae     cfi_low
        mov     eax,8
cfi_low:
        cmp     eax,FILES_TOP
        jbe     cfi_high
        mov     eax,FILES_TOP
cfi_high:
        mov     [files_max],eax
        mov     dword ptr [dos_lol+4],eax       ; and 52h says the same number
        ret

;---------------------------------------------------------------------
; FCBS=n[,m] - how many files FCBs may have open at once: the FCB
; table's size (fcb_tabmax, FCB.INC fcb_tabroom).  One more is opened
; in the entry used longest ago, and its FCB opens the file again at
; its next call.
;
; AS MS-DOS 6.22 READS IT (measured, KC61.TXT round 9, R9-1): n is 1
; to 255; m is 0 to 255, or left out with or without its comma, and is
; not used (52h's protected count stays 0, and the first m entries are
; recycled as the rest).  0, 256 or more, or no number, for either is
; "bad", and the line changes nothing: 4 entries, or 16 with SHARE, as
; with no FCBS= line.  No more are opened than there are slots past
; FILES= (80 minus FILES=).
;---------------------------------------------------------------------
cfg_fcbs:
        call    cfg_num                 ; n
        jc      cfg_badparm
        mov     edx,eax
        dec     eax                     ; 0 comes round to FFFFFFFFh
        cmp     eax,255
        jae     cfg_badparm             ; 0, or 256 and more
        cmp     byte ptr [esi],','
        jne     cfb_set
        inc     esi
        call    cfg_blanks
        cmp     byte ptr [esi],0        ; "n," - m left out
        je      cfb_set
        call    cfg_num                 ; m, read and not used
        jc      cfg_badparm
        cmp     eax,255
        ja      cfg_badparm
cfb_set:
        mov     [fcb_tabmax],dl
        ret

;---------------------------------------------------------------------
; KEYRATE=rate[,delay] - how fast a held-down key repeats.
;
; THE NUMBERS ARE MODE CON'S, not the hardware's.  RATE runs from 1 to
; 32 and counts UPWARDS to faster (32 is thirty characters a second);
; DELAY is 1 to 4 quarter-seconds before the repeating starts.  The
; 8042 wants the rate the other way up in five bits and the delay in
; two, which is a conversion and not a decision, so it happens here
; and the kernel's side of IOS_KBRATE speaks the hardware's units.
;
; It is a CONFIG.SYS statement because MODE CON, the other way to set
; it (21h/F0h AL=0Dh), runs only once the system is up; it goes with
; LFN=, DPMI= and NULLTRAP= as a machine-wide setting the kernel owns.
; Saying nothing leaves the rate the BIOS set, which is the right
; default: a statement that is absent should change nothing.
;
; RATE=32 DELAY=1 IS THE BYTE ZERO, and it is legal - it is what "as
; fast as the keyboard goes, after the shortest pause" comes to.  It
; is also the one value DOSBox 0.74 cannot take: that emulator does
; not implement F3h's argument state, reads the zero as a COMMAND
; instead, and stops delivering keystrokes altogether.  Nothing is
; done about it here, because the byte is correct and the emulator is
; not - see the note in DISK\CONFIG.SYS, which says which value to use
; instead when a DOSBox is in the mix.
;---------------------------------------------------------------------
cfg_keyrate:
        call    cfg_num
        jc      cfg_badparm
        or      eax,eax
        jz      cfg_badparm
        cmp     eax,32
        ja      cfg_badparm
        mov     edx,32
        sub     edx,eax                 ; 32 fastest -> 0 fastest

        mov     eax,1                   ; a delay of 250ms unless told
        cmp     byte ptr [esi],','
        jne     ckr_have
        inc     esi
        call    cfg_num
        jc      cfg_badparm
ckr_have:
        or      eax,eax
        jz      cfg_badparm
        cmp     eax,4
        ja      cfg_badparm
        dec     eax
        shl     eax,5
        or      eax,edx
        call    dword ptr ds:[IOS_KBRATE]
        ret

;---------------------------------------------------------------------
; IDEDMA=OFF|AUTO|ON|<mode> - how the IDE disks move their data.
;
;   IDEDMA=OFF      programmed I/O, always.  The kernel did nothing
;                   else before v0.43 and this is how to get that back
;                   on a machine where the bus master misbehaves.
;   IDEDMA=AUTO     on a host whose timing the kernel writes (Intel
;                   and VIA), the same as ON.  On any other, bus-master
;                   DMA if, and only if, the drive already has a
;                   transfer mode selected.  The default, and what an
;                   absent statement means.
;   IDEDMA=ON       bus-master DMA in the best mode the drive, the
;                   host and the cable will all carry, selecting it if
;                   the BIOS did not.
;   IDEDMA=UDMA5    that mode, or the nearest one under it that the
;                   drive, the host and the cable all carry.  UDMA0 to
;                   UDMA6.
;   IDEDMA=MWDMA2   that mode exactly, if the drive claims it.  Also
;                   MWDMA0 and MWDMA1.
;
; WHY THE DEFAULT IS THE CAUTIOUS ONE, when this kernel's habit is to
; do the work rather than ask: a transfer mode is two settings that
; must agree, and only one of them is standardised.  SET FEATURES
; tells the DRIVE how fast to talk; how fast the CONTROLLER listens is
; a timing register that every chipset spells differently, and PM-DOS
; can write Intel's and VIA's and nobody else's (IO\IDEHOST.INC).  The
; BIOS programmed both at POST and made them match.  AUTO means "use
; what they agreed on" - except where the kernel writes both halves
; itself, which since v0.68 includes the multiword timing, and there
; AUTO is ON.  ON means "do better if you can", and on a
; host whose timing the kernel cannot write that is never faster than
; the BIOS was seen to go, or Ultra DMA 2.  A named mode on such a
; host means "I know my machine", which is a thing a user may well
; know and the kernel cannot.  See ata_pickdma and ata_limit.
;
; PAST UDMA2 THE CABLE DECIDES, whatever this line says: 66, 100 and
; 133 need eighty conductors, and on forty the mode is UDMA2.  See
; IDECABLE= below.
;
; A failed bus-master transfer takes that disk off DMA for the rest of
; the session and does the transfer again by PIO, so getting this
; wrong costs speed rather than data - see ata_dmarun.
;---------------------------------------------------------------------
cfg_idedma:
        mov     edi,OFFSET cfgw_off
        call    cfg_iskw
        jnc     cid_off
        mov     edi,OFFSET cfgw_no
        call    cfg_iskw
        jnc     cid_off

        cmp     byte ptr [esi],0        ; a bare "IDEDMA=" is AUTO
        je      cid_auto
        mov     edi,OFFSET cfgw_auto
        call    cfg_iskw
        jnc     cid_auto

        mov     edi,OFFSET cfgw_on
        call    cfg_iskw
        jnc     cid_best
        mov     edi,OFFSET cfgw_yes
        call    cfg_iskw
        jnc     cid_best

        mov     ebx,OFFSET cfg_idemodes
cid_scan:
        mov     edi,[ebx]
        or      edi,edi
        jz      cfg_badparm
        call    cfg_iskw
        jnc     cid_named
        add     ebx,8
        jmp     short cid_scan
cid_named:
        mov     ebx,[ebx+4]             ; BL = the mode byte itself
        mov     ax,0300h                ; policy 3: this mode and no other
        call    cfg_atacfg
        ret

cid_off:
        mov     ax,0000h
        jmp     short cid_go
cid_auto:
        mov     ax,0100h
        jmp     short cid_go
cid_best:
        mov     ax,0200h
cid_go:
        xor     ebx,ebx
        call    cfg_atacfg
        ret

;---------------------------------------------------------------------
; cfg_atacfg - IOS_ATACFG, and then the partition tables again if the
;              scan at boot found no volume in any of them.  AX and EBX
;              are IOS_ATACFG's.
;
; The three statements around this change how a disk is READ, and two
; of them exist for the machine that reads one wrongly.  See
; disk_rescan for why that machine needs the second look.
;---------------------------------------------------------------------
cfg_atacfg:
        call    dword ptr ds:[IOS_ATACFG]
        call    disk_rescan
        ret

;---------------------------------------------------------------------
; IDECABLE=AUTO|40|80 - what the IDE channels are wired with.
;
; Ultra DMA past mode 2 needs the 80-conductor cable, and AUTO - the
; default - finds out which is fitted: from what the BIOS did, from
; the host adapter, and from the drives.  See ata_cables for who is
; believed over whom.
;
; THE OTHER TWO ARE FOR WHEN IT FINDS OUT WRONG, and it can in either
; direction.  A board with no capacitor on the detect pin has drives
; that say 80 to a 40-conductor cable; a BIOS that never filled in
; the host's register has a host that says 40 to an 80.  IDECABLE=40
; holds every drive to UDMA2; IDECABLE=80 says the cable is there.
; It is both channels at once, because a machine with one kind of
; cable on each is rarer than a line of CONFIG.SYS is worth.
;
; Saying 80 to a cable that is not costs speed and not data: a burst
; that arrives damaged fails its CRC, the drive throws it away, and
; ata_slower brings the mode down and does the transfer again.
;---------------------------------------------------------------------
cfg_idecable:
        cmp     byte ptr [esi],0        ; a bare "IDECABLE=" is AUTO
        je      cic_auto
        mov     edi,OFFSET cfgw_auto
        call    cfg_iskw
        jnc     cic_auto
        mov     edi,OFFSET cfgw_40
        call    cfg_iskw
        jnc     cic_40
        mov     edi,OFFSET cfgw_80
        call    cfg_iskw
        jc      cfg_badparm
        mov     ax,0202h
        jmp     short cic_go
cic_40:
        mov     ax,0102h
        jmp     short cic_go
cic_auto:
        mov     ax,0002h
cic_go:
        xor     ebx,ebx
        call    cfg_atacfg
        ret

;---------------------------------------------------------------------
; IDE32=OFF|AUTO|ON - whether the data port is read a doubleword at a
;                     time.
;
; AUTO, the default, says yes when the drive reports doubleword I/O
; (which is an ATA-1 and ATA-2 thing, and those are the drives on the
; VLB machines where it matters most) or when the controller is on the
; PCI bus (which is the machines where the drive stopped reporting
; it) - and then only if the drive's IDENTIFY block comes back the
; same read that way as it did a word at a time (ata_prove32).
; OFF is the escape hatch, and it is a real one: an adapter that
; cannot latch two words does not report an error, it returns half the
; data - so if a machine reads rubbish off a disk that a real DOS
; reads perfectly, this is the line to try first.
;---------------------------------------------------------------------
cfg_ide32:
        mov     edi,OFFSET cfgw_off
        call    cfg_iskw
        jnc     ci32_off
        mov     edi,OFFSET cfgw_no
        call    cfg_iskw
        jnc     ci32_off

        cmp     byte ptr [esi],0
        je      ci32_auto
        mov     edi,OFFSET cfgw_auto
        call    cfg_iskw
        jnc     ci32_auto

        mov     edi,OFFSET cfgw_on
        call    cfg_iskw
        jnc     ci32_on
        mov     edi,OFFSET cfgw_yes
        call    cfg_iskw
        jc      cfg_badparm
ci32_on:
        mov     ax,0201h
        jmp     short ci32_go
ci32_off:
        mov     ax,0001h
        jmp     short ci32_go
ci32_auto:
        mov     ax,0101h
ci32_go:
        xor     ebx,ebx
        call    cfg_atacfg
        ret

;---------------------------------------------------------------------
; LASTDRIVE=letter - the highest drive letter that can exist.
;
; What a program does with it is size a loop, so the number has to be
; at least the number of drives there really are: a LASTDRIVE below
; the last mounted volume would be a machine hiding one of its own
; disks from anything that asked politely.  Real DOS raises it for the
; same reason.  The ceiling is Z:, MAX_DRIVES.
;
; PM-DOS's letters come from scanning partitions rather than from this
; statement, so raising it does not create drives - it says how far a
; program should bother looking, and since 2026-11-01 how far a letter
; can be GIVEN once the machine has started: NET USE, MOUNT and a USB
; stick stop at it, as under MS-DOS (drv_fixletters).  Without the line
; that is P:, or the disks' last volume past P: (ds_grow).  Past P:
; costs 58h bytes of conventional memory a letter for the current
; directory array (vdm_cdsgrow), which is why it is asked for rather
; than always there.  Read on the first walk, with DOS=, so that it is
; in force before any DEVICE= line takes a letter.
;---------------------------------------------------------------------
;---------------------------------------------------------------------
; CDROM=<letter> - which drive letter the first CD-ROM takes.
;
; disk_scan has already run and already given the CD-ROMs letters after
; the hard disks, so this MOVES them: it records the letter and calls
; drv_addcds again, which clears the old CD slots and places them
; afresh.  That is why drv_addcds is idempotent.
;
; A letter that is already a hard disk is not stolen - the drive falls
; back to where the scan would have put it - because a CONFIG.SYS line
; should not be able to make a partition unreachable.  A letter past
; LASTDRIVE= falls back the same way.
;
; AFTER A START FROM A CD, the drive started from takes this letter and
; the others follow it (dac_unit), and the boot letter moves with it
; (boot_follow): CONFIG.SYS has been read whole by now, so nothing is
; left open on the old letter.
;---------------------------------------------------------------------
cfg_cdrom:
        mov     al,[esi]
        or      al,al
        jz      cfg_badparm
        call    fsr_fold
        sub     al,'A' - 1              ; 1 = A, matching cd_letter
        jbe     cfg_badparm
        cmp     al,MAX_DRIVES
        ja      cfg_badparm
        mov     byte ptr ds:[cd_letter],al
        call    drv_addcds
        ret

;---------------------------------------------------------------------
; SCSI=ON|OFF - whether the kernel looks for SCSI cards itself.
;
;   SCSI=ON     the default: an Adaptec AHA-154x or a BusLogic card,
;               and the SCSI port on a Pro Audio Spectrum, are found
;               and their CD-ROMs given letters
;   SCSI=OFF    they are not looked for.  A CD-ROM on a card whose
;               ASPI manager is loaded with DEVICE= is still used
;
; WHERE THE LINE IS MAKES NO DIFFERENCE: the probe runs once CONFIG.SYS
; is finished (scsi_start, ASPI.INC), because it has to know first
; whether a DEVICE= line loaded a manager that owns one of the cards.
;---------------------------------------------------------------------
cfg_scsi:
        call    cfg_onoff
        jc      cfg_badparm
        mov     byte ptr [scsi_on],al
        ret

;---------------------------------------------------------------------
; AHCI=ON|OFF - whether the kernel drives the SATA disks and CD-ROM
;               drives on an AHCI adapter or leaves them to the BIOS.
;               ON is the default; they are taken once CONFIG.SYS is
;               finished (cfg_ahcigo), so until then, and with OFF, the
;               disks are read by INT 13h as they always were and the
;               CD-ROM drives have no letter.  Safe mode is OFF.  After
;               a start from a CD the CD-ROM drives are the kernel's
;               before CONFIG.SYS is read (AHF_CDSTART), whatever it says.
;---------------------------------------------------------------------
cfg_ahci:
        call    cfg_onoff
        jc      cfg_badparm
        mov     [ahci_on],al
        ret

;--- cfg_ahcigo - after CONFIG.SYS, from DOSMAIN: take them -----------
; ...and letters for the CD-ROM drives among them, as scsi_start gives
; a SCSI card's.  IOS_CDUNIT counts the units without asking a drive.
cfg_ahcigo:
        pushad
        cmp     byte ptr [ahci_on],0
        je      cfah_out
        mov     al,AHF_START
        call    dword ptr ds:[IOS_AHCI]
        xor     al,al
        call    dword ptr ds:[IOS_CDUNIT]       ; ECX = units, valid on CF
        cmp     cl,[cd_units]
        je      cfah_out                        ; nothing new to name
        call    drv_addcds
        cmp     dword ptr [cdd_seg],0
        jne     cfah_out
        call    cdd_init                        ; the first CD-ROM there is
cfah_out:
        popad
        ret

ahci_on     db  1                       ; AHCI=ON|OFF

;---------------------------------------------------------------------
; USB=ON|OFF[,n] - whether the kernel drives the USB controllers, and
;                  how many drive letters it keeps for USB disks.
;
;   USB=ON      the default: the controllers are taken from the BIOS
;               once CONFIG.SYS is finished, USB keyboards and mice
;               are the kernel's, and one letter is kept for a USB
;               disk, after every other letter
;   USB=ON,2    ...two letters
;   USB=OFF     the controllers are left to the BIOS, whose own USB
;               keyboard and disk emulation then goes on serving the
;               machine as it did before PM-DOS started
;
; Safe mode is USB=OFF whatever the line says (cfg_keys).
;---------------------------------------------------------------------
cfg_usb:
        mov     edi,OFFSET cfgw_off
        call    cfg_iskw
        jnc     cfu_off
        mov     edi,OFFSET cfgw_on
        call    cfg_iskw
        jc      cfg_badparm
        mov     byte ptr [usb_on],1
        add     esi,2                   ; past "ON"
        ; comma-separated arguments, each a letter count or KEEPALIVE:
        ; USB=ON  USB=ON,2  USB=ON,KEEPALIVE  USB=ON,2,KEEPALIVE
cfu_arg:
        cmp     byte ptr [esi],','
        jne     cfu_done
        inc     esi                     ; past the comma, to the argument
        mov     edi,OFFSET cfgw_keepalive
        call    cfg_iskw
        jc      cfu_num
        mov     byte ptr [usb_kacfg],1  ; keep USB owned across the park (bridge)
        add     esi,9                   ; past "KEEPALIVE"
        jmp     short cfu_arg
cfu_num:
        call    cfg_num                 ; a letter count (advances ESI)
        jc      cfg_badparm
        or      eax,eax
        jz      cfg_badparm
        cmp     eax,USB_MAXUNITS
        jbe     cfu_letters
        mov     eax,USB_MAXUNITS
cfu_letters:
        mov     [usb_letters],al
        jmp     short cfu_arg
cfu_done:
        ret
cfu_off:
        mov     byte ptr [usb_on],0
        ret

cfg_lastdrv:
        mov     al,[esi]
        or      al,al
        jz      cfg_badparm
        call    fsr_fold
        sub     al,'A' - 1              ; A: is one drive, not none
        jbe     cfg_badparm
        cmp     al,26
        ja      cfg_badparm             ; past Z: is not a letter
        mov     [lastdrive_cfg],al      ; as written, for RMDOS
        movzx   eax,al
        ; PAST P:, THE KERNEL'S TABLES GROW TO IT (vol_grow), and the
        ; current directory array a DOS program reads follows when
        ; this walk is done (vdm_cdsgrow).  No room leaves them where
        ; they are, and the letters at what they hold.
        call    vol_grow
        cmp     eax,[vol_slotn]
        jbe     cld_ceil
        mov     eax,[vol_slotn]
cld_ceil:
        mov     edx,[vol_slotn]         ; and a drive a DEVICE= line adds
        mov     [drv_ceil],edx          ; can have any of them
        movzx   edx,byte ptr ds:[drv_count]
        cmp     eax,edx
        jae     cld_floor
        mov     eax,edx                 ; never fewer than really exist
cld_floor:
        mov     [lastdrive_n],eax
        ret

;---------------------------------------------------------------------
; cfg_num - ESI -> decimal digits.  EAX = the value, CF if there are
;           none or it runs away.  Anything after the digits is
;           ignored, because FILES=30,8 and BUFFERS=30,8 both exist
;           and only the first number was ever ours.
;---------------------------------------------------------------------
cfg_num:
        push    ecx
        push    edx
        xor     eax,eax
        xor     ecx,ecx                 ; digits seen
cn_lp:
        mov     dl,[esi]
        cmp     dl,'0'
        jb      cn_end
        cmp     dl,'9'
        ja      cn_end
        sub     dl,'0'
        imul    eax,10
        cmp     eax,10000
        ja      cn_bad
        movzx   edx,dl
        add     eax,edx
        inc     esi
        inc     ecx
        jmp     short cn_lp
cn_end:
        or      ecx,ecx
        jz      cn_bad
        pop     edx
        pop     ecx
        clc
        ret
cn_bad:
        pop     edx
        pop     ecx
        stc
        ret

;---------------------------------------------------------------------
; INSTALL=path [arguments] - run a program before the shell exists.
;
; What it is FOR is TSRs.  SHARE, FASTOPEN, KEYB, NLSFUNC: programs
; that install themselves and stay, and that a real DOS runs here
; rather than from AUTOEXEC.BAT because they cost less memory when
; nothing else has been loaded yet.  A program that simply runs and
; exits works too and achieves nothing that AUTOEXEC could not.
;
; IT RUNS ON THE THIRD WALK, AFTER EVERY DEVICE= LINE, wherever it
; sits in the file.  That is not tidiness: an INSTALL= program is
; entitled to the drivers, and a real DOS makes the same guarantee by
; running all of these after all of those.  See config_run.
;
; SIXTEEN-BIT PROGRAMS ONLY, and the refusal is not a limitation so
; much as an admission of what a native program is here.  vdm_exec
; sets up a DOS box, runs the guest, and RETURNS - which is what lets
; CONFIG.SYS carry on to the next line - while the native path jumps
; into the program at ring 3 and never comes back to its caller.  A
; native program installed here could not return to finish reading the
; file it was named in, and there is no such thing as a native TSR to
; make it worth solving.
;
; A FAILURE IS A MESSAGE AND NOT A HALT, for the same reason DEVICE=
; gives: a CONFIG.SYS naming a program that has been uninstalled is
; the commonest CONFIG.SYS there is.
;---------------------------------------------------------------------
cfg_insthigh:
        mov     eax,[alloc_strat]
        push    eax
        mov     dword ptr [alloc_strat],40h     ; upper first, then low
        call    cfg_install
        pop     eax
        mov     [alloc_strat],eax
        ret

cfg_install:
        call    cfg_split
        jc      cin_nopath

        mov     edx,OFFSET inst_path            ; whose kind of program?
        call    exec_kind
        cmp     eax,EK_NOFILE                   ; none: missing, and not
        je      cin_failed                      ; "a 32-bit program"
        cmp     eax,EK_16BIT
        jne     cin_native

        ; ITS NAME AND ITS TAIL IN CAPITALS, as 6.22 gives an INSTALL=
        ; program both - the name is the one behind its environment
        ; (cfg_caps).  The file is the same one: a DOS name has no case.
        mov     esi,OFFSET inst_path
        mov     ecx,EXEC_PATH_MAX
        call    cfg_caps
        mov     esi,OFFSET inst_tail + 1
        movzx   ecx,byte ptr [inst_tail]
        call    cfg_caps

        mov     edi,OFFSET master_env           ; the environment it gets is
        cmp     dword ptr [master_envlen],0     ; the one SET= built, and it
        jne     cin_env                         ; is the same block the shell
        xor     edi,edi                         ; will get
cin_env:
        mov     edx,OFFSET inst_path
        mov     esi,OFFSET inst_tail
        call    vdm_exec
        jc      cin_failed
        ret

; NO PATH, OR ONE TOO LONG TO TAKE: cfg_split refuses both, and a line
; that does name something is told its program is missing.
cin_nopath:
        mov     al,[esi]
        call    cfg_pathend
        jne     cin_failed
        call    cfg_show_line
        mov     esi,OFFSET msgInstName
        jmp     short cin_say
cin_native:
        call    cfg_show_line
        mov     esi,OFFSET msgInstNative
        jmp     short cin_say
cin_failed:
        call    cfg_show_line
        mov     esi,OFFSET msgInstFail
cin_say:
        call    dword ptr ds:[IOS_CONSTR]
        ret

;---------------------------------------------------------------------
; cfg_split - ESI -> "path arguments".  Fills inst_path with the path
;             and inst_tail with the rest in DOS command-tail form.
;             CF if there is no path, or one too long to take.  All
;             registers kept.
;---------------------------------------------------------------------
cfg_split:
        push    eax
        push    ecx
        push    edx
        push    edi
        mov     edi,OFFSET inst_path
        mov     ecx,EXEC_PATH_MAX
        mov     edx,OFFSET inst_tail
        mov     ah,' '                  ; a blank in front of the tail
        call    cfg_pathtail
        pop     edi
        pop     edx
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; cfg_pathtail - ESI -> "path arguments", EDI -> room for the path,
;                ECX = how many bytes of room (one at least), EDX ->
;                128 bytes for the tail, AH = the character the tail
;                starts with, or 0 for none.  The path goes to EDI with
;                a NUL; the rest goes to EDX in DOS command-tail form -
;                a length byte, the text, and a carriage return.  CF if
;                there is no path, or one too long for the room, which
;                then holds an empty name: a name cut to fit could be
;                some other file's.  All registers kept.  SHELL= and
;                INSTALL= both come here.
;
; THE PATH ENDS WHERE DOS'S DOES (cfg_pathend), so that
; INSTALL=C:\DOS\SHARE.EXE/L:20 runs SHARE.EXE with /L:20.
;
; THE TAIL IS WHAT FOLLOWS THE CHARACTER THAT ENDED THE PATH, as it was
; written.  A '/' that ended the path stays, as the first switch.
; INSTALL= puts one blank in front of it and SHELL= none, which is what
; MS-DOS 6.22 hands each (measured 2026-12-23, a probe that writes its
; own PSP:80h out):
;
;   INSTALL=C:\P.COM /X    " /X"       SHELL=C:\P.COM /X    "/X"
;   INSTALL=C:\P.COM/X     " /X"       SHELL=C:\P.COM/X     "/X"
;   INSTALL=C:\P.COM,X     " X"        SHELL=C:\P.COM,X     "X"
;   INSTALL=C:\P.COM  /X   "  /X"      SHELL=C:\P.COM  /X   " /X"
;   INSTALL=C:\P.COM       ""          SHELL=C:\P.COM       ""
;
; 6.22 also turns the tail to capitals and keeps the blanks at the end
; of the line.  Here the tail is as it was written - cfg_install puts a
; 16-bit program's in capitals (cfg_caps), SHELL= keeps CMD.EXE's as
; typed - and cfg_keyword has cut those blanks off.  At most 126
; characters are kept.
;---------------------------------------------------------------------
cfg_pathtail:
        push    eax
        push    ebx
        push    ecx
        push    esi
        lea     ebx,[ecx-1]             ; EBX = the most characters of path
        xor     ecx,ecx
cpt_path:
        mov     al,[esi]
        call    cfg_pathend
        je      cpt_pend
        cmp     ecx,ebx
        jae     cpt_long
        mov     [edi+ecx],al
        inc     ecx
        inc     esi
        jmp     short cpt_path
cpt_long:
        xor     ecx,ecx                 ; too long: no name at all
cpt_pend:
        mov     byte ptr [edi+ecx],0
        jecxz   cpt_none

        ; past the character that ended the path, unless it is a '/'
        xor     ecx,ecx
        mov     al,[esi]
        or      al,al
        jz      cpt_tend                ; nothing after the path
        cmp     al,'/'
        je      cpt_lead
        inc     esi
cpt_lead:
        or      ah,ah
        jz      cpt_tail
        mov     [edx+1],ah
        inc     ecx
cpt_tail:
        mov     al,[esi]
        or      al,al
        jz      cpt_tend
        cmp     ecx,7Eh
        jae     cpt_tend
        mov     [edx+ecx+1],al
        inc     ecx
        inc     esi
        jmp     short cpt_tail
cpt_tend:
        mov     [edx],cl
        mov     byte ptr [edx+ecx+1],0Dh
        clc
        jmp     short cpt_out
cpt_none:
        stc
cpt_out:
        pop     esi
        pop     ecx
        pop     ebx
        pop     eax
        ret

;---------------------------------------------------------------------
; DEVICE=path [options] - load a character device driver.
;
; DEVICEHIGH= is the same statement with the allocation strategy set
; to "upper first" around it, which is the whole of what loading high
; is - see lm_alloc.  If DOS=UMB never built any upper memory the
; strategy finds none, lm_alloc falls back to conventional, and the
; driver loads low WITHOUT A WORD: the statement asks for a preference
; and not a guarantee, and a real DOS with no upper-memory provider
; gives the same answer for the same reason.
;
; The strategy is put back afterwards whatever happened.  It is a
; setting a program can read and change through 58h, and CONFIG.SYS
; leaving its own value behind in it would be a system that starts up
; differently depending on what was in a file.
;
; A FAILURE IS A MESSAGE AND NOT A HALT.  A CONFIG.SYS naming a driver
; that is not there is the commonest CONFIG.SYS there is - the line
; survives the uninstall of what it loaded - and a DOS that refuses to
; boot over it would be a DOS nobody could get back into.
;---------------------------------------------------------------------
cfg_devhigh:
        mov     eax,[alloc_strat]
        push    eax
        mov     dword ptr [alloc_strat],40h     ; upper first, then low
        call    cfg_device
        pop     eax
        mov     [alloc_strat],eax
        ret

cfg_device:
        ; A 32-BIT DRIVER FIRST (NDLOAD.INC): nd_load knows one by its
        ; file and loads it above the megabyte; anything else - a
        ; real-mode driver, a file that is not there - it hands on to
        ; dl_load with EAX = 0, and the message is dl_load's.  An
        ; error of its own comes back as the same DLERR_* codes.
        call    nd_load
        jnc     cdv_out
        or      eax,eax
        jnz     cdv_said
        call    dl_load
        jnc     cdv_out
        cmp     eax,DLERR_QUIET         ; it said why itself (dll_none)
        je      cdv_out
cdv_said:
        ; A BLOCK DRIVER WITH NO LETTER LEFT (DLERR_BLOCK) is said as
        ; MS-DOS 6.22 says it: a blank line, "Too many block devices",
        ; and not the line itself (measured 2026-12-23).
        cmp     eax,DLERR_BLOCK
        je      cdv_noletter
        push    eax
        call    cfg_show_line
        pop     eax
        cmp     eax,DLERR_NOUNITS
        je      cdv_block
        cmp     eax,DLERR_NOMEM
        je      cdv_nomem
        cmp     eax,DLERR_FULL
        je      cdv_full
        cmp     eax,DLERR_INIT
        je      cdv_init
        cmp     eax,DLERR_HIFULL
        je      cdv_hifull
        mov     esi,OFFSET msgDevNoFile
        jmp     short cdv_say
cdv_block:
        mov     esi,OFFSET msgDevUnits
        jmp     short cdv_say
cdv_nomem:
        mov     esi,OFFSET msgDevNoMem
        jmp     short cdv_say
cdv_full:
        mov     esi,OFFSET msgDevFull
        jmp     short cdv_say
cdv_init:
        mov     esi,OFFSET msgDevInit
        jmp     short cdv_say
cdv_hifull:
        mov     esi,OFFSET msgDevHiFull
        jmp     short cdv_say
cdv_noletter:
        mov     esi,OFFSET msgDevNoLetter
cdv_say:
        call    dword ptr ds:[IOS_CONSTR]
cdv_out:
        ret

;=====================================================================
; PM-DOS's own statements
;=====================================================================

;---------------------------------------------------------------------
; LFN=ON|OFF - long file names.  ON is the default and the statement
; is only needed to turn them off: the 71xxh API then answers
; "unsupported" (AX=7100h, the very answer tools probe for) and the
; classic calls stop matching long names - strict 8.3, as real DOS.
; The escape hatch for a program that cannot cope with names longer
; than the directory entry it expects.
;---------------------------------------------------------------------
cfg_lfn:
        call    cfg_onoff
        jc      cfg_badparm
        mov     byte ptr [lfn_on],al
        ret

;---------------------------------------------------------------------
; UNDELETE=ON|OFF - delete protection.  ON is the default: a deleted
; file is moved into a hidden \RECYCLED on its drive instead of being
; freed, and UNDELETE.EXE brings it back.  OFF deletes as DOS always
; has.  See RECYCLE.INC.
;---------------------------------------------------------------------
cfg_undelete:
        call    cfg_onoff
        jc      cfg_badparm
        mov     byte ptr [undel_on],al
        ret

;---------------------------------------------------------------------
; AUTOCHECK=ON|ASK|OFF - what happens at boot to a hard disk volume
; whose clean-shutdown bit is off.  ON is the default: CHKDSK X: /F
; runs before the shell.  ASK asks first, Y or N.  OFF only says
; which drives need it.  The bit itself is kept whatever this says.
; See VOLFLAG.INC.
;---------------------------------------------------------------------
cfg_autocheck:
        mov     edi,OFFSET cfgw_on
        call    cfg_iskw
        jnc     cak_on
        mov     edi,OFFSET cfgw_ask
        call    cfg_iskw
        jnc     cak_ask
        mov     edi,OFFSET cfgw_off
        call    cfg_iskw
        jc      cfg_badparm
        mov     byte ptr [autoc_mode],AUTOC_OFF
        ret
cak_ask:
        mov     byte ptr [autoc_mode],AUTOC_ASK
        ret
cak_on:
        mov     byte ptr [autoc_mode],AUTOC_ON
        ret

;---------------------------------------------------------------------
; EMS=segment | AUTO | NO - expanded memory, and where its page frame
;                           goes.
;
;   EMS=NO      no expanded memory.  Also what an absent statement
;               means, so the line only ever documents the default.
;   EMS=AUTO    on, and the kernel picks the frame.  A bare "EMS="
;               with nothing after it means this too.
;   EMS=D000    on, with the frame at that segment.
;
; A STATEMENT OF ITS OWN RATHER THAN A WORD IN DOS=, and the address
; is why.  DOS= is a list of yes-or-no words about how the machine
; uses memory; "where the page frame goes" is not one of those, and
; hanging a four-digit number off one of the words would have been the
; wrong shape.  Real DOS asks the same question as a parameter on
; DEVICE=EMM386.EXE (FRAME=D000), which is that DOS's way of saying
; the same thing: the manager is a driver there, so its statement is
; DEVICE=.  Here the manager is the kernel, so its statement is EMS=.
;
; AN EXPLICIT SEGMENT OVERRULES THE PROBE, ON PURPOSE.  Choosing the
; frame automatically means writing to an address and seeing whether
; anything stores it, and that measurement can be wrong on hardware
; nobody here has: an adapter with a window and no option ROM in front
; of it looks exactly like shadow RAM, and shadow RAM that is switched
; on over a ROM looks exactly like memory somebody owns.  A user who
; knows their machine can say so, and being overruled is the whole
; point of being able to name an address.  What is NOT overruled is
; the format: the frame is 64K and 16K-aligned because the
; specification says so, and a segment that cannot hold one is a
; mistake rather than an opinion.
;
; The automatic search insists on 64K alignment as well, which is
; convention rather than rule - every EMM ever shipped put its frame
; at C000h, D000h or E000h and there is software that quietly assumes
; it.  An explicit request is held only to the 16K the specification
; asks for, because a user naming C400h has said something deliberate.
;---------------------------------------------------------------------
cfg_ems:
        mov     edi,OFFSET cfgw_no
        call    cfg_iskw
        jnc     cem_off
        mov     edi,OFFSET cfgw_off
        call    cfg_iskw
        jnc     cem_off

        cmp     byte ptr [esi],0        ; "EMS=" and nothing else
        je      cem_auto
        mov     edi,OFFSET cfgw_auto
        call    cfg_iskw
        jnc     cem_auto
        mov     edi,OFFSET cfgw_on
        call    cfg_iskw
        jnc     cem_auto
        mov     edi,OFFSET cfgw_yes
        call    cfg_iskw
        jnc     cem_auto

        call    cfg_hex
        jc      cfg_badparm
        cmp     eax,0C000h              ; it has to be upper memory...
        jb      cem_badseg
        cmp     eax,0E000h              ; ...and 64K of it has to fit
        ja      cem_badseg              ; below the system BIOS
        test    eax,03FFh               ; ...on a 16K boundary
        jnz     cem_badseg
        mov     [ems_wantseg],eax
        mov     dword ptr [ems_wanted],1
        ret

cem_auto:
        mov     dword ptr [ems_wantseg],0
        mov     dword ptr [ems_wanted],1
        ret
cem_off:
        mov     dword ptr [ems_wanted],0
        ret
cem_badseg:
        call    cfg_show_line
        mov     esi,OFFSET msgEmsSeg
        call    dword ptr ds:[IOS_CONSTR]
        ret

;---------------------------------------------------------------------
; cfg_hex - ESI -> text.  EAX = the value, CF if it is not a hex
;           number of one to four digits.
;
; A trailing 'h' is allowed and ignored, because that is how anyone
; who has written assembler spells a segment and "EMS=D000h" should
; not be a syntax error over one character.  Four digits is the limit
; rather than an overflow check: what this reads is a SEGMENT, and a
; fifth digit means the line says something the reader did not mean.
;---------------------------------------------------------------------
cfg_hex:
        push    ebx
        push    ecx
        push    edx
        push    esi
        xor     ebx,ebx                 ; the value so far
        xor     ecx,ecx                 ; digits seen
chx_lp:
        movzx   edx,byte ptr [esi]
        or      dl,dl
        jz      chx_end
        cmp     dl,' '
        je      chx_end
        cmp     dl,9
        je      chx_end
        cmp     dl,'a'
        jb      chx_nolc
        cmp     dl,'z'
        ja      chx_nolc
        sub     dl,20h
chx_nolc:
        cmp     dl,'H'
        jne     chx_digit
        inc     esi                     ; and it has to be the LAST thing
        cmp     byte ptr [esi],0        ; on the line: "D0H00" is not a
        je      chx_end                 ; number with an h in it
        cmp     byte ptr [esi],' '
        je      chx_end
        cmp     byte ptr [esi],9
        je      chx_end
        jmp     short chx_bad
chx_digit:
        cmp     dl,'0'
        jb      chx_bad
        cmp     dl,'9'
        jbe     chx_num
        cmp     dl,'A'
        jb      chx_bad
        cmp     dl,'F'
        ja      chx_bad
        sub     dl,'A' - 10
        jmp     short chx_add
chx_num:
        sub     dl,'0'
chx_add:
        cmp     ecx,4
        jae     chx_bad
        shl     ebx,4
        or      ebx,edx
        inc     ecx
        inc     esi
        jmp     short chx_lp
chx_end:
        or      ecx,ecx
        jz      chx_bad                 ; nothing but an 'h', or nothing
        mov     eax,ebx
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret
chx_bad:
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret

;---------------------------------------------------------------------
; DPMI=ON|OFF - the protected-mode interface.
;
; ON is the default.  OFF makes INT 2Fh AX=1687h answer "no host",
; which is the one thing a client checks before it tries anything, so
; a program that can run either way falls back to real mode instead of
; failing - and one that cannot says so itself, which is more use than
; a host that half works.
;
; Worth having as a switch because a DPMI host is a large thing to
; have in the way when the question is whether something else is at
; fault: turning it off puts the machine back to how v0.27 behaved.
;---------------------------------------------------------------------
cfg_dpmi:
        call    cfg_onoff
        jc      cfg_badparm
        mov     byte ptr [dpmi_on],al
        ret

;---------------------------------------------------------------------
; NULLTRAP=ON|OFF - the null-pointer guard.
;
; ON is the default and means the four debug registers watch linear 0
; to 15 for writes, so that the commonest bug in C-shaped code stops
; the program instead of quietly rewriting the first four interrupt
; vectors.  See IO\NULLTRAP.INC, which explains at length why this is
; debug registers and not the guard page it ought to be.
;
; OFF exists for the program that writes low memory on purpose.  There
; is not much such software, but there is some - anything that plants
; its own real-mode vector by hand rather than through 25h - and a
; guard that cannot be turned off is a guard that eventually stops
; somebody using the machine.
;---------------------------------------------------------------------
cfg_nulltrap:
        call    cfg_onoff               ; AL = 1 for ON
        jc      cfg_badparm
        jnz     cnt_tell
        mov     al,0FFh                 ; off, and not to be armed again
cnt_tell:
        call    dword ptr ds:[IOS_NULLTRAP]
        ret

;---------------------------------------------------------------------
; VME=ON|OFF - whether the processor answers a DOS box's CLI, STI,
; PUSHF, POPF, IRET and INT itself, or the monitor does, as it does on
; a processor without virtual-8086 mode extensions.
;
; ON is the default and changes nothing: PMIO turns VME on at boot on a
; processor that has it and passes the check v86_vmeinit makes (IO\
; VM86.INC).  OFF is for finding out whether a problem in a DOS program
; is VME's - an emulator or a virtual machine whose VME is wrong in a
; way that check does not look at.  It is read in the first walk over
; the file, with DOS= and SHELL=, so that no DEVICE= line has run a
; driver in a box under VME before it.
;---------------------------------------------------------------------
cfg_vme:
        mov     edi,OFFSET cfgw_on
        call    cfg_iskw
        jnc     cvm_on
        mov     edi,OFFSET cfgw_off
        call    cfg_iskw
        jc      cfg_badparm
        mov     al,VMF_OFF
        call    dword ptr ds:[IOS_VME]
cvm_on:
        ret

cfg_badparm:
        call    cfg_show_line
        mov     esi,OFFSET msgCfgBadVal
        call    dword ptr ds:[IOS_CONSTR]
        ret

;---------------------------------------------------------------------
; CACHE=max[,min[,ON|OFF]] - the disk cache.
;
;   CACHE=2048              a ceiling of two megabytes, a floor of a
;                           quarter of that, lazy writing as it was
;   CACHE=4096,512          both bounds named
;   CACHE=4096,512,OFF      ...and no lazy writing: every write goes
;                           to the disk as it is made, and the cache
;                           keeps only the read copy
;   CACHE=ON                on, with whatever bounds it already has
;   CACHE=OFF               no cache at all
;
; SIZES ARE IN KILOBYTES, which is what SMARTDRV's command line took
; and what anyone typing this line will mean; a K or an M suffix says
; so explicitly, so CACHE=4M and CACHE=4096 are the same line.
;
; THE TWO NUMBERS ARE A RANGE AND NOT A SIZE, and that is the whole
; design: the cache lives between them and moves, growing on a miss
; while the arena has memory to spare and handing chunks back when
; arena_alloc would otherwise fail.  Naming one number - CACHE=2048 -
; still gives a range, because a cache that cannot shrink is memory a
; program can never have.  To pin it, name the same number twice.
;
; Absent, both bounds come from the size of the arena: an eighth of it
; for the ceiling, a quarter of that for the floor, and nothing at all
; on a machine with less than two megabytes of arena to spend.  See
; cache_init, which makes the argument.
;---------------------------------------------------------------------
cfg_cache:
        mov     edi,OFFSET cfgw_off
        call    cfg_iskw
        jnc     cfc_off
        mov     edi,OFFSET cfgw_no
        call    cfg_iskw
        jnc     cfc_off
        mov     edi,OFFSET cfgw_disable
        call    cfg_iskw
        jnc     cfc_off

        ; "CACHE=" and "CACHE=ON" both mean "on, as it stands" - the
        ; bounds cache_init worked out, which are usually the right
        ; ones, plus lazy writing.
        cmp     byte ptr [esi],0
        je      cfc_plain
        mov     edi,OFFSET cfgw_on
        call    cfg_iskw
        jnc     cfc_plain
        mov     edi,OFFSET cfgw_enable
        call    cfg_iskw
        jnc     cfc_plain
        mov     edi,OFFSET cfgw_yes
        call    cfg_iskw
        jnc     cfc_plain

        call    cfg_size
        jc      cfg_badparm
        mov     [cfgc_max],eax
        shr     eax,2                   ; a floor of a quarter, unless the
        mov     [cfgc_min],eax          ; line goes on to say otherwise
        mov     al,[cache_lazy]
        mov     [cfgc_lazy],al

        call    cfg_blanks
        cmp     byte ptr [esi],','
        jne     cfc_done
        inc     esi
        call    cfg_blanks
        cmp     byte ptr [esi],','      ; CACHE=2048,,OFF - the floor left
        je      cfc_lazy                ; out but the switch still given
        cmp     byte ptr [esi],0
        je      cfc_done
        call    cfg_size
        jc      cfg_badparm
        mov     [cfgc_min],eax
        call    cfg_blanks
        cmp     byte ptr [esi],','
        jne     cfc_done
cfc_lazy:
        inc     esi
        call    cfg_blanks
        mov     edi,OFFSET cfgw_on
        call    cfg_iskw
        jnc     cfc_lz1
        mov     edi,OFFSET cfgw_enable
        call    cfg_iskw
        jnc     cfc_lz1
        mov     edi,OFFSET cfgw_yes
        call    cfg_iskw
        jnc     cfc_lz1
        mov     edi,OFFSET cfgw_off
        call    cfg_iskw
        jnc     cfc_lz0
        mov     edi,OFFSET cfgw_disable
        call    cfg_iskw
        jnc     cfc_lz0
        mov     edi,OFFSET cfgw_no
        call    cfg_iskw
        jc      cfg_badparm
cfc_lz0:
        mov     byte ptr [cfgc_lazy],0
        jmp     short cfc_done
cfc_lz1:
        mov     byte ptr [cfgc_lazy],1

cfc_done:
        mov     eax,[cfgc_max]
        cmp     eax,CC_USERMIN
        jae     cfc_maxlo
        mov     eax,CC_USERMIN
cfc_maxlo:
        cmp     eax,CC_USERMAX
        jbe     cfc_maxhi
        mov     eax,CC_USERMAX
cfc_maxhi:
        mov     [cfgc_max],eax
        mov     edx,[cfgc_min]
        cmp     edx,CC_USERMIN
        jae     cfc_minlo
        mov     edx,CC_USERMIN
cfc_minlo:
        cmp     edx,eax                 ; a floor above the ceiling is a
        jbe     cfc_set                 ; typo, not a request
        mov     edx,eax
cfc_set:
        mov     cl,[cfgc_lazy]
        mov     ch,0
        call    cache_setsize
        ret

cfc_plain:
        mov     eax,[cache_maxb]
        mov     [cfgc_max],eax
        mov     eax,[cache_minb]
        mov     [cfgc_min],eax
        mov     byte ptr [cfgc_lazy],1
        jmp     short cfc_done

cfc_off:
        xor     eax,eax
        xor     edx,edx
        mov     cl,0
        mov     ch,1                    ; and this one is not a size at all
        call    cache_setsize
        ret

;---------------------------------------------------------------------
; SHARE=locks[,space] | ON | OFF - file sharing and record locking,
; which SHARE.EXE was and SHARE.INC is.
;
;   SHARE=10        ten locks may be held at once: SHARE.EXE's /L:
;   SHARE=10,2048   ...and its /F:, the space for file names, which
;                   is accepted so that a line carried over from a
;                   real DOS is not an error and means nothing here:
;                   no names are stored
;   SHARE=ON        on, with SHARE_DFLTLK locks - the default, so the
;                   line only documents it
;   SHARE=OFF       as a DOS with no SHARE.EXE: every open succeeds,
;                   every lock is granted, 2Fh/1000h is unanswered
;---------------------------------------------------------------------
cfg_share:
        mov     edi,OFFSET cfgw_off
        call    cfg_iskw
        jnc     cfs_off
        mov     edi,OFFSET cfgw_no
        call    cfg_iskw
        jnc     cfs_off
        mov     edi,OFFSET cfgw_disable
        call    cfg_iskw
        jnc     cfs_off

        cmp     byte ptr [esi],0
        je      cfs_on
        mov     edi,OFFSET cfgw_on
        call    cfg_iskw
        jnc     cfs_on
        mov     edi,OFFSET cfgw_enable
        call    cfg_iskw
        jnc     cfs_on
        mov     edi,OFFSET cfgw_yes
        call    cfg_iskw
        jnc     cfs_on

        call    cfg_num                 ; the lock count; the comma and
        jc      cfg_badparm             ; whatever follows it are ignored
        or      eax,eax
        jz      cfg_badparm             ; no locks is SHARE=OFF, and says so
        cmp     eax,SHARE_MAXLK
        jbe     cfs_count
        mov     eax,SHARE_MAXLK
cfs_count:
        mov     [share_nlk],eax
cfs_on:
        mov     byte ptr [share_on],1
        ret
cfs_off:
        mov     byte ptr [share_on],0
        ret

;---------------------------------------------------------------------
; cfg_size - ESI -> a size in kilobytes, with an optional K or M
;            suffix.  EAX = the value IN BYTES, CF if there is no
;            number there.  ESI is left on the terminator.
;
; Separate from cfg_num because cfg_num stops at ten thousand - which
; is right for FILES= and wrong by three orders of magnitude for a
; cache measured in kilobytes.
;---------------------------------------------------------------------
cfg_size:
        push    ebx
        push    ecx
        push    edx
        xor     ebx,ebx                 ; the value so far, in kilobytes
        xor     ecx,ecx                 ; digits seen
cz_lp:
        movzx   edx,byte ptr [esi]
        cmp     dl,'0'
        jb      cz_end
        cmp     dl,'9'
        ja      cz_end
        sub     dl,'0'
        cmp     ebx,00400000h           ; four gigabytes of kilobytes, past
        ja      cz_bad                  ; which the arithmetic below wraps
        imul    ebx,10
        add     ebx,edx
        inc     esi
        inc     ecx
        jmp     short cz_lp
cz_end:
        or      ecx,ecx
        jz      cz_bad

        mov     dl,[esi]                ; K, M, or neither
        cmp     dl,'a'
        jb      cz_nolc
        cmp     dl,'z'
        ja      cz_nolc
        sub     dl,20h
cz_nolc:
        cmp     dl,'K'
        jne     cz_notk
        inc     esi
        jmp     short cz_kb
cz_notk:
        cmp     dl,'M'
        jne     cz_kb
        inc     esi
        cmp     ebx,4096                ; a four-gigabyte cache is a typo
        ja      cz_bad
        shl     ebx,10                  ; megabytes -> kilobytes
cz_kb:
        cmp     ebx,00400000h
        ja      cz_bad
        mov     eax,ebx
        shl     eax,10                  ; kilobytes -> bytes
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret
cz_bad:
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret

;---------------------------------------------------------------------
; WINCACHE=size[,LOG] / WINCACHE=OFF - the cache RMDOS keeps while
; Windows runs (DOS\RMCACHE.INC).  One size, because RMDOS only exists
; while Windows does: in KB, or with K or M as CACHE= takes them, and
; at most RMC_MAXKB (22,116K) - a larger size is cut to it, silently.
; The cache is RMCACHE.SYS, which the park loads with its tables into a
; block of conventional memory after RMDOS's 64K (park_cmparas); without
; that file this line does nothing, and says nothing (Charlie's call).
; Without the line it is SMARTDRV's default for Windows by the free XMS
; at the park - 2048K from 6145K free, less below - whatever CACHE= says
; (park_wckb, park_sdtab).
; LOG writes RMCACHE.LOG on the boot drive when
; Windows exits: the hit count and every SMARTDRV call that was made,
; which is how a file system's use of the interface is read without a
; debugger.
;---------------------------------------------------------------------
cfg_wincache:
        mov     edi,OFFSET cfgw_off
        call    cfg_iskw
        jnc     cfw_off
        mov     edi,OFFSET cfgw_no
        call    cfg_iskw
        jnc     cfw_off
        mov     edi,OFFSET cfgw_disable
        call    cfg_iskw
        jnc     cfw_off
        cmp     byte ptr [esi],0
        je      cfw_ok                  ; "WINCACHE=": as it stands
        mov     edi,OFFSET cfgw_log
        call    cfg_iskw
        jnc     cfw_log                 ; LOG alone: the size as it stands
        mov     edi,OFFSET cfgw_on
        call    cfg_iskw
        jnc     cfw_skipword
        call    cfg_size                ; -> EAX bytes
        jc      cfg_badparm
        shr     eax,10
        cmp     eax,RMC_MAXKB
        jbe     cfw_size
        mov     eax,RMC_MAXKB
cfw_size:
        mov     [cfgc_winkb],eax
        jmp     short cfw_more
cfw_skipword:
        mov     al,[esi]                ; past ON, to whatever follows
        cmp     al,','
        je      cfw_more
        cmp     al,' '
        jbe     cfw_more
        inc     esi
        jmp     short cfw_skipword
cfw_more:
        call    cfg_blanks
        cmp     byte ptr [esi],','
        jne     cfw_ok
        inc     esi
        call    cfg_blanks
        mov     edi,OFFSET cfgw_log
        call    cfg_iskw
        jc      cfg_badparm
cfw_log:
        or      word ptr [cfgc_winflg],RMWC_LOG
cfw_ok:
        ret
cfw_off:
        mov     dword ptr [cfgc_winkb],0
        ret

;=====================================================================
; Helpers
;=====================================================================

; cfg_show_line - echo the offending line before complaining about it,
;                 and note that something was said, for a menu that
;                 would clear it off the screen (mcf_pause)
cfg_show_line:
        mov     byte ptr [mcf_said],1
        push    esi
        mov     esi,OFFSET cfg_line_buf
        call    dword ptr ds:[IOS_CONSTR]
        mov     esi,OFFSET msgCrLf
        call    dword ptr ds:[IOS_CONSTR]
        pop     esi
        ret

;---------------------------------------------------------------------
; cfg_iskw - CF clear if the word at ESI is the ASCIIZ uppercase
;            keyword at EDI.  Whole word: it must end at a blank, a
;            comma or the end of the value, so PERM does not match
;            PERMANENT.  ESI and EDI come back untouched either way.
;---------------------------------------------------------------------
cfg_iskw:
        push    esi
        push    edi
        push    eax
ck_lp:
        mov     ah,[edi]
        or      ah,ah
        jz      ck_end
        mov     al,[esi]
        call    fsr_fold
        cmp     al,ah
        jne     ck_no
        inc     esi
        inc     edi
        jmp     short ck_lp
ck_end:
        mov     al,[esi]
        or      al,al
        jz      ck_yes
        cmp     al,' '
        je      ck_yes
        cmp     al,9
        je      ck_yes
        cmp     al,','
        je      ck_yes
ck_no:
        pop     eax
        pop     edi
        pop     esi
        stc
        ret
ck_yes:
        pop     eax
        pop     edi
        pop     esi
        clc
        ret

; cfg_onoff - ESI -> a value that is ON or OFF and nothing else.
;             -> AL = 1 for ON, 0 for OFF, and the flags of that (JNZ
;             is ON).  CF set when it is neither.  ESI and EDI are
;             kept.  BREAK=, NUMLOCK=, SCSI=, AHCI=, LFN=, UNDELETE=,
;             DPMI= and NULLTRAP= each had the two tests written out.
cfg_onoff:
        push    edi
        mov     edi,OFFSET cfgw_on
        call    cfg_iskw
        mov     al,1
        jnc     cof_have
        mov     edi,OFFSET cfgw_off
        call    cfg_iskw
        jc      cof_out
        xor     al,al
cof_have:
        or      al,al                   ; (and no carry)
cof_out:
        pop     edi
        ret

; cfg_blanks - ESI past spaces and tabs
cfg_blanks:
        cmp     byte ptr [esi],' '
        je      cb_step
        cmp     byte ptr [esi],9
        jne     cb_out
cb_step:
        inc     esi
        jmp     short cfg_blanks
cb_out:
        ret

; cfg_trim - cut trailing blanks off the value at [cfg_val]
cfg_trim:
        push    esi
        push    eax
        mov     esi,[cfg_val]
        mov     eax,esi
ct_end:
        cmp     byte ptr [eax],0
        je      ct_back
        inc     eax
        jmp     short ct_end
ct_back:
        cmp     eax,esi
        jbe     ct_out
        cmp     byte ptr [eax-1],' '
        je      ct_cut
        cmp     byte ptr [eax-1],9
        jne     ct_out
ct_cut:
        dec     eax
        mov     byte ptr [eax],0
        jmp     short ct_back
ct_out:
        pop     eax
        pop     esi
        ret

;---------------------------------------------------------------------
; cfg_pathend - ZF set if AL ends the path at the front of a DEVICE=,
;               DEVICEHIGH=, INSTALL= or SHELL= value: a NUL, a blank,
;               a tab or any other control character, or one of the
;               four / , ; and =.  That is MS-DOS 6.22's set (DOS4SRC
;               BIOS\SYSINIT2.ASM, DELIM; measured 2026-12-23), so
;               DEVICE=C:\DOS\ANSI.SYS/K loads ANSI.SYS.  A '+' does
;               not end a path, and a '/' always does: on 6.22
;               DEVICE=C:/ARG.SYS is a missing driver.  dl_split and
;               cfg_pathtail ask it.
;---------------------------------------------------------------------
cfg_pathend:
        cmp     al,' '
        jbe     cpe_yes
        cmp     al,'/'
        je      cpe_out
        cmp     al,','
        je      cpe_out
        cmp     al,';'
        je      cpe_out
        cmp     al,'='
cpe_out:
        ret
cpe_yes:
        cmp     al,al                   ; ZF
        ret

;---------------------------------------------------------------------
; cfg_caps - ESI -> text, ECX = the most bytes of it: a to z in it made
;            capitals in place, up to ECX bytes or a NUL.  Nothing else
;            changes.  All registers kept.
;
; WHAT MS-DOS 6.22 DOES TO A DEVICE=, DEVICEHIGH=, INSTALL= OR SHELL=
; LINE before it hands the line over (measured 2026-12-23, a driver
; that keeps the line its INIT got and a program that writes out its
; PSP:80h and its environment): the whole line, path and switches, and
; a to z only - bytes 80h-FFh go as written, with or without a COUNTRY=
; line, so the country's case table has no part in it.  PM-DOS gives
; the capitals to a 16-bit driver (dl_setargs) and a 16-bit INSTALL=
; program (cfg_install).  Its own 32-bit drivers and CMD.EXE get the
; line as typed: a 32-bit driver may take a value whose case matters.
;---------------------------------------------------------------------
cfg_caps:
        push    eax
        push    ecx
        push    esi
        jecxz   cap_out
cap_lp:
        mov     al,[esi]
        or      al,al
        jz      cap_out
        call    fsr_fold
        mov     [esi],al
        inc     esi
        loop    cap_lp
cap_out:
        pop     esi
        pop     ecx
        pop     eax
        ret
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; The statement table.  Add PM-DOS's own statements here.
;=====================================================================
cfg_table:
;--- statements PM-DOS acts on ----------------------------------------
        dd      OFFSET cfgn_shell,   OFFSET cfg_shell
        dd      OFFSET cfgn_break,   OFFSET cfg_break
        dd      OFFSET cfgn_switches,OFFSET cfg_switches

;--- PM-DOS's own -----------------------------------------------------
        dd      OFFSET cfgn_device,  OFFSET cfg_device
        dd      OFFSET cfgn_devhigh, OFFSET cfg_devhigh
        dd      OFFSET cfgn_lfn,     OFFSET cfg_lfn
        dd      OFFSET cfgn_dpmi,    OFFSET cfg_dpmi
        dd      OFFSET cfgn_nulltrp, OFFSET cfg_nulltrap
        dd      OFFSET cfgn_vme,     OFFSET cfg_vme
        dd      OFFSET cfgn_ems,     OFFSET cfg_ems
        dd      OFFSET cfgn_keyrate, OFFSET cfg_keyrate
        dd      OFFSET cfgn_idedma,  OFFSET cfg_idedma
        dd      OFFSET cfgn_ide32,   OFFSET cfg_ide32
        dd      OFFSET cfgn_idecbl,  OFFSET cfg_idecable
        dd      OFFSET cfgn_cdrom,   OFFSET cfg_cdrom
        dd      OFFSET cfgn_scsi,    OFFSET cfg_scsi
        dd      OFFSET cfgn_usb,     OFFSET cfg_usb
        dd      OFFSET cfgn_ahci,    OFFSET cfg_ahci
        dd      OFFSET cfgn_cache,   OFFSET cfg_cache
        dd      OFFSET cfgn_wincache,OFFSET cfg_wincache
        dd      OFFSET cfgn_share,   OFFSET cfg_share
        dd      OFFSET cfgn_undel,   OFFSET cfg_undelete
        dd      OFFSET cfgn_autochk, OFFSET cfg_autocheck

;--- the inherited set: recognised, and doing nothing ----------------
        dd      OFFSET cfgn_rem,     OFFSET cfg_rem
        dd      OFFSET cfgn_buffers, OFFSET cfg_ignore
        dd      OFFSET cfgn_files,   OFFSET cfg_files
        dd      OFFSET cfgn_lastdrv, OFFSET cfg_lastdrv
        dd      OFFSET cfgn_fcbs,    OFFSET cfg_fcbs
        dd      OFFSET cfgn_stacks,  OFFSET cfg_ignore
        dd      OFFSET cfgn_country, OFFSET cfg_country
        dd      OFFSET cfgn_numlock, OFFSET cfg_numlock
        dd      OFFSET cfgn_dos,     OFFSET cfg_dos
        dd      OFFSET cfgn_drivparm,OFFSET cfg_ignore
        dd      OFFSET cfgn_install, OFFSET cfg_install
        dd      OFFSET cfgn_insthigh,OFFSET cfg_insthigh
        dd      OFFSET cfgn_set,     OFFSET cfg_set
        dd      OFFSET cfgn_include, OFFSET mcf_include
        dd      OFFSET cfgn_menuitem,OFFSET cfg_menuonly
        dd      OFFSET cfgn_menudflt,OFFSET cfg_menuonly
        dd      OFFSET cfgn_menucolr,OFFSET cfg_menuonly
        dd      OFFSET cfgn_submenu, OFFSET cfg_menuonly
        dd      OFFSET cfgn_comment, OFFSET cfg_ignore
        dd      OFFSET cfgn_multitrk,OFFSET cfg_ignore
        dd      0, 0

cfgn_shell    db  'SHELL',0
cfgn_break    db  'BREAK',0
cfgn_lfn      db  'LFN',0
cfgn_dpmi     db  'DPMI',0
cfgn_ems      db  'EMS',0
cfgn_keyrate  db  'KEYRATE',0
cfgn_idedma   db  'IDEDMA',0
cfgn_ide32    db  'IDE32',0
cfgn_idecbl   db  'IDECABLE',0
cfgn_cdrom    db  'CDROM',0
cfgn_scsi     db  'SCSI',0
cfgn_usb      db  'USB',0
cfgn_ahci     db  'AHCI',0
cfgn_cache    db  'CACHE',0
cfgn_wincache db  'WINCACHE',0
cfgn_share    db  'SHARE',0
cfgn_undel    db  'UNDELETE',0
cfgn_autochk  db  'AUTOCHECK',0
cfgn_nulltrp  db  'NULLTRAP',0
cfgn_vme      db  'VME',0
cfgn_rem      db  'REM',0
cfgn_buffers  db  'BUFFERS',0
cfgn_files    db  'FILES',0
cfgn_lastdrv  db  'LASTDRIVE',0
cfgn_fcbs     db  'FCBS',0
cfgn_stacks   db  'STACKS',0
cfgn_country  db  'COUNTRY',0
cfgn_switches db  'SWITCHES',0
cfgn_numlock  db  'NUMLOCK',0
cfgn_dos      db  'DOS',0
cfgn_drivparm db  'DRIVPARM',0
cfgn_device   db  'DEVICE',0
cfgn_devhigh  db  'DEVICEHIGH',0
cfgn_install  db  'INSTALL',0
cfgn_insthigh db  'INSTALLHIGH',0
cfgn_set      db  'SET',0
cfgn_include  db  'INCLUDE',0
cfgn_menuitem db  'MENUITEM',0
cfgn_menudflt db  'MENUDEFAULT',0
cfgn_menucolr db  'MENUCOLOR',0
cfgn_submenu  db  'SUBMENU',0
cfgn_comment  db  'COMMENT',0
cfgn_multitrk db  'MULTITRACK',0

cfgw_on       db  'ON',0
cfgw_off      db  'OFF',0
cfgw_keepalive db 'KEEPALIVE',0
cfgw_ask      db  'ASK',0
cfgw_no       db  'NO',0
cfgw_yes      db  'YES',0
cfgw_enable   db  'ENABLE',0
cfgw_disable  db  'DISABLE',0
cfgw_auto     db  'AUTO',0
cfgw_umb      db  'UMB',0
cfgw_noumb    db  'NOUMB',0
cfgw_high     db  'HIGH',0
cfgw_low      db  'LOW',0
cfgw_log      db  'LOG',0

;--- the transfer modes IDEDMA= will name, and the byte SET FEATURES
;--- takes for each.  UDMA3 and up are 44, 66, 100 and 133 megabytes a
;--- second and need an 80-conductor cable; naming one does not excuse
;--- the machine from having it.
cfgw_udma0    db  'UDMA0',0
cfgw_udma1    db  'UDMA1',0
cfgw_udma2    db  'UDMA2',0
cfgw_udma3    db  'UDMA3',0
cfgw_udma4    db  'UDMA4',0
cfgw_udma5    db  'UDMA5',0
cfgw_udma6    db  'UDMA6',0
cfgw_mwdma0   db  'MWDMA0',0
cfgw_mwdma1   db  'MWDMA1',0
cfgw_mwdma2   db  'MWDMA2',0
cfgw_40       db  '40',0
cfgw_80       db  '80',0

cfg_idemodes:
        dd      OFFSET cfgw_udma0,  040h
        dd      OFFSET cfgw_udma1,  041h
        dd      OFFSET cfgw_udma2,  042h
        dd      OFFSET cfgw_udma3,  043h
        dd      OFFSET cfgw_udma4,  044h
        dd      OFFSET cfgw_udma5,  045h
        dd      OFFSET cfgw_udma6,  046h
        dd      OFFSET cfgw_mwdma0, 020h
        dd      OFFSET cfgw_mwdma1, 021h
        dd      OFFSET cfgw_mwdma2, 022h
        dd      0, 0

;=====================================================================
; Data
;=====================================================================
cfg_name    db  'A:\CONFIG.SYS',0       ; drive letter patched at boot
cfg_val     dd  0
cfg_lstart  dd  0                       ; -> the line in cfg_buf being read
cfg_qline   db  0                       ; its statement's name ended in '?'
            db  0,0,0

; CACHE='s three fields, collected before any of them is acted on -
; the line can name the ceiling and leave the floor to be derived, and
; the derivation has to happen after both are known.
cfgc_max    dd  0
cfgc_min    dd  0
cfgc_lazy   db  0
            db  0,0,0
cfgc_winkb  dd -1                      ; WINCACHE= in KB; -1 = no line, and
                                        ; then SMARTDRV's default (PARK.INC,
                                        ; park_wckb).  PARK.INC reads both
cfgc_winflg dw  0                       ; RMWC_*
            dw  0
cfg_pass    dd  0                       ; which walk over the file this is

MENV_MAX    EQU 1024                    ; the master environment, which is the
MENV_LINE   EQU 160                     ; shell's to start with
master_env  db  MENV_MAX dup(0)
master_envlen dd 0
menv_tmp    db  MENV_LINE dup(0)

inst_path   db  EXEC_PATH_MAX dup(0)    ; what INSTALL= names, and the tail
inst_tail   db  132 dup(0)              ; it is given, in DOS's own form
cfg_tmp     dd  0
break_flag  db  0
cfg_nokeys  db  0                       ; SWITCHES=/N: no startup keys
cfg_nowait  db  0                       ; SWITCHES=/F: no wait for them

msgCrLf         db  13,10,0
msgCfgBadCmd    db  'Unrecognized command in CONFIG.SYS',13,10,0
msgCfgLong      db  'CONFIG.SYS is too long: only the first 16K was read',13,10,0
msgCfgSafe      db  'Safe mode: skipping CONFIG.SYS and AUTOEXEC.BAT.',13,10,13,10,0
msgCfgStep      db  'Step mode: confirm each line of CONFIG.SYS and AUTOEXEC.BAT.',13,10,13,10,0
msgDevNoFile    db  'Bad or missing device driver',13,10,0
msgDevNoMem     db  'Not enough memory for device driver',13,10,0
msgDevUnits     db  'Device driver has no units',13,10,0
msgDevInit      db  'Device driver failed to initialize',13,10,0
msgDevFull      db  'Too many device drivers',13,10,0
msgDevNoLetter  db  13,10,'Too many block devices',13,10,0
msgDevHiFull    db  'Too many vectors hooked from upper memory: '
                db  'load this driver with DEVICE=',13,10,0
msgNoUmb        db  'DOS=UMB: no upper memory is available on this machine',13,10,0
msgNoEms        db  'EMS: no 64K page frame is available on this machine',13,10,0
msgEmsSeg       db  'EMS: the page frame wants a 16K-aligned segment from '
                db  'C000 to E000',13,10,0
msgInstName     db  'INSTALL= names no program',13,10,0
msgInstNative   db  'INSTALL= cannot run a 32-bit program',13,10,0
msgInstFail     db  'Bad or missing INSTALL= program',13,10,0
msgCfgBadVal    db  'Invalid parameter in CONFIG.SYS',13,10,0
IFDEF PMDOS_DEBUG
msgCfgFound     db  'Processing CONFIG.SYS',13,10,0
msgCfgLine      db  'CONFIG: ',0
msgCfgInert     db  '        (recognised, no effect)',13,10,0
ENDIF

cfg_key     db  CFG_KEY_MAX dup(0)
cfg_got     dd  0                       ; how much of the file was read
cfg_bad     db  0                       ; whether the read failed at all
cfg_over    db  0                       ; and whether there was more of it
cfg_extra   db  0                       ; the one byte that answers that
cfg_line_buf db CFG_LINE_MAX dup(0)
; Below the arena and not in the file - see KBSS_BASE in PMDOS.INC.
_DDATA    ENDS
_KBSS   SEGMENT
cfg_buf     db  CFG_BUF_SIZE + 1 dup(?)
            db  3 dup(?)                ; what follows starts on a dword
IF ($ - kbss_start) AND 3
        .ERR    what follows cfg_buf in _KBSS is not on a dword
ENDIF
_KBSS   ENDS
_DDATA    SEGMENT
_DDATA  ENDS
_DOS    SEGMENT
