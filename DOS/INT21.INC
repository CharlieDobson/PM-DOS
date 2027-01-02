;=====================================================================
; INT21.INC - the DOS API dispatcher and function handlers
;
; Register conventions are classic INT 21h with the obvious flat-mode
; readings: pointers that DOS took in DS:DX arrive in EDX as flat
; addresses, counts widen to ECX, and 21h/42h takes the whole seek
; offset in ECX and returns it in EAX.  Errors come back as CF set
; with the error code in AX, exactly as always.
;
; Functions with real-mode-segment semantics are a DOS program's: 26h,
; which makes a real-mode PSP, is answered in VDM.INC (vdm_newpsp) and
; refused here.
;
; Included by DOSMAIN.ASM.
;=====================================================================

; Offsets into the saved register frame built by int21_entry.
F_EDI           EQU     0
F_ESI           EQU     4
F_EBP           EQU     8
F_ESP           EQU     12
F_EBX           EQU     16
F_EDX           EQU     20
F_ECX           EQU     24
F_EAX           EQU     28
F_ES            EQU     36
F_DS            EQU     40
F_EIP           EQU     44
F_CS            EQU     48
F_FLAGS         EQU     52

; A DPMI client's FS and GS, in the high words of the DS and ES slots:
; a PUSH of a segment register fills a dword and POP DS reads the low
; word, and nothing else reads either slot but a word at a time.  The
; gates put them there (int21_entry, dpmi_int31, dpmi_reflect) and
; dpmi_fsgs loads them back before the IRETD - see it for why.
F_FS            EQU     F_DS + 2
F_GS            EQU     F_ES + 2

; And two more that only exist when the caller was at ring 3 - a
; DPMI client.  The CPU pushes its stack pointer and stack selector
; on the way in, because it had to change stacks to get here at all.
F_ESP3          EQU     56
F_SS3           EQU     60

FL_CF           EQU     1
FL_ZF           EQU     40h

; TWO TABLES ARE KEYED ON THIS, NOT ONE.  i21_table below and
; vdm_ptrtab in VDM.INC are both indexed by the function number and
; both bounded by this constant, so raising it without lengthening
; BOTH makes the shorter one read past its end and use whatever
; follows as a handler address or as pointer flags.  That is the bug
; the comment above vdm_ptrtab describes, from the other direction.
I21_MAXFN       EQU     6Dh             ; both tables cover 00h..6Ch

;---------------------------------------------------------------------
; EXEC nesting.  A D32 image is linked for one slot OFFSET, and the
; segment base decides which slot that is - so every level gets a slot
; of its own out of the arena (RING3.INC, slot_new) and nobody moves.
; Until v0.62 every level shared one slot and nesting was done by
; PARKING the occupant: its whole slot copied into the arena, the
; newcomer loaded over the top, and the occupant copied back when the
; newcomer exited.  One record per level describes the program that is
; waiting.
;---------------------------------------------------------------------
EXEC_MAX        EQU     8               ; nesting levels
EXEC_PATH_MAX   EQU     144

XN_EBP          EQU     0               ; dd - the waiting program's frame
XN_PSP          EQU     4               ; dd - and its PSP
XN_OWN          EQU     8               ; dd - and its owner id
XN_DTA          EQU     12              ; dd - and its DTA
XN_INDOS        EQU     16              ; dd - and the InDOS depth it was at
XN_ESP0         EQU     20              ; dd - and the ring-0 stack it makes
                                        ;      its DOS calls on
XN_HLO          EQU     24              ; dd - and where its 48h heap is:
XN_HHI          EQU     28              ; dd   r3h_lo and r3h_hi, see 4Bh
XN_LDTR         EQU     32              ; dd - and the LDT it ran with: a
                                        ;      DPMI client's, or none
XN_LEN          EQU     36

; Where a waiting program's floating-point state is kept: a slot a
; nesting level, these levels first and a DOS box's after them.  Here
; and not in FPSTATE.INC because VDM.INC is assembled before that and
; an equate cannot be used ahead of itself.
FPS_NATIVE      EQU     0                       ; slots 0 to EXEC_MAX-1
FPS_BOX         EQU     EXEC_MAX                ; ...and a DOS box's
FPS_SLOTS       EQU     EXEC_MAX + VDM_MAXNEST

;=====================================================================
; int21_entry - every DOS call lands here through the IDT gate.
;=====================================================================
int21_entry:
        ; DS AND ES ARE THE CALLER'S, whoever the caller is: an
        ; interrupt gate does not reload them.  From ring 0 they are
        ; already flat and this costs two pushes; from a DPMI client
        ; they are the client's own selectors, and without this the
        ; first ds:[...] below would read the client's memory instead
        ; of the kernel's.
        ;
        ; THEY GO ON BEFORE THE FRAME POINTER, not after it, and that
        ; is not a matter of taste.  EXEC and the critical-error abort
        ; both come back to a waiting caller by restoring ESP from the
        ; frame it saved and leaving through i21_return - so anything
        ; pushed BELOW the frame is gone by then, and the pops at the
        ; other end would take the general registers instead.  Above
        ; the frame they survive every one of those paths.
        push    ds
        push    es
        push    ebp
        pushad
        mov     ebp,esp
        mov     word ptr [ebp+F_FS],fs          ; a client's, for dpmi_fsgs
        mov     word ptr [ebp+F_GS],gs
        mov     ax,SEL_DATA32
        mov     ds,ax
        mov     es,ax
        cld

        ; A DPMI CLIENT MAY HAVE A HANDLER OF ITS OWN ON THIS VECTOR,
        ; and then the call is the handler's before it is ours - what
        ; it passes on comes back through this gate from the host's
        ; table of defaults.  Only a client's selectors are in a
        ; descriptor table of their own.  Before the count below,
        ; because no call has been made yet.
        test    byte ptr [ebp+F_CS],4
        jz      i21_ours
        call    dpmi_hook21
        jnc     i21_hooked
i21_ours:

        ; DOS IS NOW BUSY, and 34h hands out the address of the byte
        ; that says so.  It counts rather than flags, because these
        ; calls genuinely nest: a critical-error handler and an INT 23h
        ; handler both run with their caller's INT 21h still open.
        inc     byte ptr ds:[DOS_INDOS]
IFDEF HANG_E9
        ; Somebody is still asking: the silence starts again, and the
        ; call is kept so that a report can say what the last one was.
        push    eax
        mov     dword ptr ds:[GV_HANGT],0
        mov     eax,[ebp+F_EAX]
        mov     dword ptr ds:[GV_HANGAX],eax
        mov     eax,[ebp+F_CS]
        mov     dword ptr ds:[GV_HANGCS],eax
        mov     eax,[ebp+F_EIP]
        mov     dword ptr ds:[GV_HANGIP],eax
        pop     eax
ENDIF

        ; WHOSE CALL IS THIS?  Three kinds of caller reach this label
        ; and the CS says which.  The kernel's own is already flat and
        ; needs nothing.  A native program is ring-3 code in a segment
        ; based at its slot, so its pointers are offsets from that
        ; base.  Anything else at ring 3 is a DPMI client, whose
        ; pointers are selector:offset.
        cmp     word ptr [ebp+F_CS],SEL_CODE32
        je      i21_flat
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        je      i21_native

        cmp     byte ptr [ebp+F_EAX+1],4Ch      ; a client ending IS the DOS
        je      i21_dpmiexit                    ; box ending, and it unwinds
        call    dpmi_pre21                      ; rather than returns; 25h and
        jc      i21_r0                          ; 35h are the host's, answered
        call    dpmi_xlat
        jc      i21_badsel
        ; A DPMI client is a DOS program in protected mode, and its
        ; handles are its PSP's table's exactly as they were in V86 -
        ; the child it EXECs inherits that table, so a redirection it
        ; set up here must be in it.  See JFT.INC.
        call    jft_pre
        jc      i21_return              ; done there, answer and all
        jmp     short i21_flat

;--- a native program -------------------------------------------------
; Its stack pointer is remembered because it is the only place the
; kernel can learn it: a handler this program has hooked runs on that
; stack, below whatever it was using when it called in, exactly as DOS
; has always run one.  The CPU pushed it on the way here.  INT 20h, 25h
; and 26h note it through r3_noteesp.
i21_native:
        mov     eax,[ebp+F_ESP3]
        mov     [r3_lastesp],eax

        ; The trampoline at PSP+54h, which is how a handler that has
        ; finished gets back.  Recognised by the address it calls from,
        ; because the registers are the handler's answer by now and a
        ; function number in AX would have destroyed it.
        cmp     dword ptr [ebp+F_EIP],R3RET_EIP
        je      r3_ret

        call    r3_xlat
        jc      i21_badptr
i21_flat:
        cmp     byte ptr ds:[DOS_INDOS],1       ; an outermost call: what the
        jne     i21_nested                      ; last one left of exFAT's
        call    xv_newop                        ; pending work is not this one's
i21_nested:
        cmp     word ptr [ebp+F_CS],SEL_CODE32  ; a program's call, with
        je      i21_nobrk                       ; BREAK ON: a ^C first
        call    brk_call
i21_nobrk:
        call    i21_dispatch

i21_return:
        cmp     word ptr [ebp+F_CS],SEL_CODE32
        je      i21_r0
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        je      i21_r3native
        call    jft_post                ; handles back to the client's
        call    dpmi_unxlat             ; the client's own registers back
        call    dpmi_post21             ; ...and an address it can follow
        jmp     short i21_r0

;--- back into a native program.  The offsets it passed are put back,
;--- and the ring-0 stack pointer is restored to whatever depth the
;--- program is at: the top of the native stack normally, and the
;--- interrupted level's frame while one of its handlers is running.
i21_r3native:
        ; AN INTERRUPT A RESIDENT DRIVER IS OWED, which nothing has been
        ; in a position to give it while this program ran (IRQX.INC).
        ; The call is over and still open, which is the moment.  And the
        ; same moment for the 32-bit drivers that asked (nd_idlecall, OP56).
        call    irx_try
        call    nd_idlecall
        call    r3_unxlat
        mov     eax,[r3_esp0]
        mov     dword ptr ds:[TSS_BASE + TSS_ESP0],eax
        ; A mouse event handler the program is owed runs now, on its way
        ; back, rather than at the next interrupt that happens to catch
        ; it at ring 3 - see ms_r3chk.  The registers it will resume with
        ; are the ones this call is returning, which is what it gets back.
        push    ebp
        mov     ebx,ebp
        add     ebp,F_EIP
        call    dword ptr ds:[IOS_MSR3]
        pop     ebp
i21_r0:
        ; The swappable data area is refreshed HERE, before the count
        ; goes back down, because zero is the moment a TSR is allowed
        ; to look at it - see win_sdasync for why this is the only
        ; site rather than one per setter.  Registers are dead at this
        ; label: what the caller gets back comes out of the frame -
        ; so it is wss_raw, win_sdasync without the eight saved and
        ; restored around it.
        call    wss_raw

        ; The matching decrement goes HERE rather than at i21_return,
        ; because the bad-selector path skips straight to this label
        ; and would otherwise leave the count one too high for good.
        dec     byte ptr ds:[DOS_INDOS]
i21_hooked:
        ; A CLIENT'S FS AND GS, which a call that went to real mode has
        ; left the kernel's in - and which the IRETD would null.
        test    byte ptr [ebp+F_CS],4
        jz      i21_pop
        call    dpmi_fsgs
i21_pop:
        popad
        pop     ebp
        pop     es
        pop     ds
        iretd

i21_badsel:
        mov     word ptr [ebp+F_EAX],ERR_BADDRIVE
        or      dword ptr [ebp+F_FLAGS],FL_CF
        jmp     short i21_r0

;--- a native program passed an offset that is not inside its own slot.
;--- The call has not happened and nothing is half done, so it is
;--- refused rather than being made a fault: a program that gets an
;--- error back can say which call failed, where a dead program cannot.
i21_badptr:
        mov     word ptr [ebp+F_EAX],ERR_ACCESS
        or      dword ptr [ebp+F_FLAGS],FL_CF
        jmp     short i21_r3native

i21_dpmiexit:
        mov     al,byte ptr [ebp+F_EAX]
        jmp     dpmi_exit

;---------------------------------------------------------------------
; i21_dispatch - EBP = the frame.  Runs the handler for the frame's AH
;                and returns when the handler does.
;
; THE ONE PLACE A FUNCTION NUMBER BECOMES A HANDLER.  int21_entry and
; k21 (VDM.INC), the door every DOS box and the kernel itself come in
; through, each had this switch written out, and 73h, F0h and F1h were
; once missing from k21's copy: three calls that answered "invalid
; function" to a guest and worked from 32-bit code.  A family added
; here is added for both.
;
; Every exit is a jump, so the handler's RET goes to this routine's
; caller and the handler finds one return address above the frame, as
; it did when each door made the call itself.  EAX = the function, and
; a table handler is entered with the flags of the range test, as
; before.  The four families are above I21_MAXFN, so the range test
; comes before theirs and an ordinary call is in its handler after it.
;---------------------------------------------------------------------
i21_dispatch:
        cmp     byte ptr ds:[DOS_INDOS],1       ; the outermost call: no
        jne     i21_dnested                     ; Fail answered in it yet
        mov     byte ptr [crit_failed],0
        mov     byte ptr [fq_tab],0             ; nor an FCB's open an Abort
                                                ; left (FCB.INC, fcb_openx)
        cmp     byte ptr [crit_dropwr],0        ; ...and what an earlier one
        je      i21_dnested                     ; owed to a disk that refused
        call    crit_letgo                      ; it is let go (CACHE.INC)
i21_dnested:
        movzx   eax,byte ptr [ebp+F_EAX+1]      ; AH = function
        call    i21_none                        ; no such function: before
        jc      i21_nofn                        ; the locus moves (i21_nofn)
        cmp     word ptr [ebp+F_CS],SEL_CODE32  ; a program's or a client's
        je      i21_dkern                       ; call: SDA+1Ah and 1Ch
        push    eax                             ; (sda_callin; a DOS box's
        mov     eax,[ebp+F_EAX]                 ; in VDM.INC, vdm_dos_go)
        call    sda_callin
        pop     eax
i21_dkern:
        call    loc_begin
        cmp     eax,I21_MAXFN
        jae     i21_dhigh
        jmp     dword ptr [i21_table+eax*4]
i21_dhigh:
        cmp     eax,71h                         ; long-file-name API
        je      fn71
        cmp     eax,73h                         ; FAT32 extended calls
        je      fn73
        cmp     eax,0F0h                        ; PM-DOS console extension
        je      fnF0
        jmp     fnF1                            ; PM-DOS kernel information
                                                ; (i21_none let no other by)
IF I21_MAXFN GT 71h
        .ERR    <i21_dispatch tests the range first: 71h must be above I21_MAXFN>
ENDIF

;--- i21_nofn - i21_dispatch's for a function there is none of.  A DPMI
;--- client's call is answered as MS-DOS 6.22 answers a DOS program's:
;--- AL = 0, and AH, the flags and 59h as they were (DOS4SRC dos\disp.asm,
;--- BADCALL; measured, LOC6.TXT A4).  A DOS box's never comes here
;--- (VDM.INC, vdm_dos_go).  The kernel's own call and a native
;--- program's are answered 1 with the carry, as before.
i21_nofn:
        test    byte ptr [ebp+F_CS],4
        jz      i21_nofnk
        mov     byte ptr [ebp+F_EAX],0
        ret
i21_nofnk:
        call    loc_begin
        jmp     i21_unsup

;---------------------------------------------------------------------
; i21_none - EAX = an INT 21h function.  CF if there is no such
;            function here: one past the table (I21_MAXFN) that is not
;            71h, 73h, F0h or F1h, the four i21_dhigh knows.
;            i21_dispatch's and a DOS box's (vdm_dos_go).  All kept but
;            the flags.
;
; NOT 1 AND THE CARRY FOR A DOS PROGRAM, which a box and a DPMI client
; were answered until 2026-12-20: MS-DOS 6.22 gives back AL = 0 and the
; caller's own carry, and leaves 59h alone (DOS4SRC dos\disp.asm: BADCALL
; is reached before the dispatcher touches anything).  RMDOS answers so
; already (RMDOS.ASM, i21_bad).
;---------------------------------------------------------------------
i21_none:
        cmp     eax,I21_MAXFN
        jb      inn_known
        cmp     eax,71h
        je      inn_known
        cmp     eax,73h
        je      inn_known
        cmp     eax,0F0h
        je      inn_known
        cmp     eax,0F1h
        je      inn_known
        stc
        ret
inn_known:
        clc
        ret

;---------------------------------------------------------------------
; loc_begin - AL = the function of an INT 21h that is starting.  The
;             locus goes back to 1 for every call but 0-0Ch, 59h and the
;             five MS-DOS answers on the caller's own stack (33h, 50h,
;             51h, 62h, 64h: sda_callin's five, WINDOWS.INC), as
;             MS-DOS's dispatcher puts it back (DOS4SRC dos\disp.asm,
;             SAVREGS and DSKROUT; err_classify; 33h, 51h, 62h and 64h
;             measured on 6.22, KC61 QX, item 61 Q1).  i21_dispatch's,
;             and a DOS box's for the calls it answers itself (VDM.INC,
;             vdm_dos).  All registers kept.
;---------------------------------------------------------------------
loc_begin:
        cmp     al,0Ch
        jbe     lb_out
        cmp     al,33h
        je      lb_out
        cmp     al,50h
        jb      lb_set
        cmp     al,51h
        jbe     lb_out                          ; 50h and 51h
        cmp     al,59h
        je      lb_out
        cmp     al,62h
        je      lb_out
        cmp     al,64h
        je      lb_out
lb_set:
        mov     byte ptr [call_loc],1
lb_out:
        ret

;---------------------------------------------------------------------
; loc_noshare - a file's open, create, delete (41h) or 4301h has worked
;               on a disk of this machine.  Without SHARE its locus is 1,
;               with it 2 (the path walk's, resolve_core).  All but the
;               flags kept.
;
; MS-DOS 6.22 ASKS SHARE ABOUT THESE FOUR, and without SHARE the answer
; leaves 59h's locus at 1: measured after each that worked, 1 without
; SHARE (and in a box of Windows for Workgroups without VSHARE), 2 with
; it, where 4300h, 56h, 39h, 3Ah, 3Bh and 4Eh say 2 either way (LOC6.TXT
; C1).  Both said 2 here, SHARE or not.  fn41 and attr_core call it, and
; fn3D and 3Ch's f3C_go2 (6Ch, 716Ch too) through loc_nsopen.  Not
; open_core and create_core: an FCB's 0Fh that works is 2 in 6.22 either
; way (LOC6.TXT G7), and DEVLOAD.INC and NDLOAD.INC open with them.
;
; loc_nsopen - the same for 3Dh's or 3Ch's file: ESI = its entry.  A
;              device keeps the locus it had.
;---------------------------------------------------------------------
loc_nsopen:
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jnz     lns_out
loc_noshare:
        cmp     byte ptr [share_on],0
        jne     lns_out
        mov     byte ptr [call_loc],1
lns_out:
        ret

;---------------------------------------------------------------------
; loc_wrote - a write of bytes to a file on a disk of this machine has
;             worked: ESI = its entry, EAX = its size before the write.
;             Without SHARE the locus is 2, the disk's, unless the write
;             made the file longer, which leaves the 1 the call started
;             at (loc_begin).  With SHARE, share_iochk or share_rwchk set
;             2 already.  All but the flags kept.
;
; MS-DOS 6.22 WITHOUT SHARE, measured: an FCB's 15h, 22h and 28h over
; records already there leave 59h's locus at 2, past the end of the file
; at 1; with SHARE 2 either way (KC61.TXT round 8, R8-5; item 63 D7).
; They said 1 without SHARE.  fcb_io calls it, and f40_file for 40h,
; which 6.22 answers the same way: it said 1 without SHARE until
; 2026-12-24 (KC61.TXT round 9, R9-2; item 61 KD54).
;---------------------------------------------------------------------
loc_wrote:
        cmp     byte ptr [share_on],0
        jne     lwr_out
        cmp     eax,[esi+SFT_SIZE]
        jb      lwr_out                 ; longer now
        mov     byte ptr [call_loc],2
lwr_out:
        ret

;=====================================================================
; INT 20h - classic terminate.  The PSP starts with this opcode so a
; plain RET out of a program still ends it.
;=====================================================================
int20_entry:
        push    ds                      ; the same frame int21_entry builds:
        push    es                      ; it leaves through i21_return
        push    ebp
        pushad
        mov     ebp,esp
        mov     ax,SEL_DATA32
        mov     ds,ax
        mov     es,ax
        cld
        call    r3_noteesp              ; 4Ch's sweep can ask its INT 24h
        inc     byte ptr ds:[DOS_INDOS] ; it leaves through i21_r0 too
        mov     byte ptr [ebp+F_EAX],0  ; exit code 0
        jmp     fn4C

;=====================================================================
; INT 25h / 26h - absolute disk read / write, the DOS raw-sector API.
;
;   AL = logical drive (0 = A:), EDX = first LOGICAL sector of the
;   volume (the partition offset is the kernel's business), ECX =
;   sector count, EBX -> buffer.  CF with AX = error.
;
; Flat deviations, both deliberate: the buffer rides in EBX (the
; flat reading of DS:BX), and the infamous flags-word-left-on-the-
; stack quirk is NOT reproduced - these return by plain IRET like
; every other interrupt here.  SYS and FORMAT are what these exist
; for; a program that can rewrite a boot sector has no need of a
; 45-year-old stack wart on top.
;=====================================================================
; AND THESE TWO ENTRIES DID NOT DO WHAT int21_entry DOES, which was a
; bug and a large one.  An interrupt gate does not reload DS and ES,
; and a program's pointers are offsets in its own slot - int21_entry
; says both of those things at length twenty lines up and then does
; something about them.  These did neither: the kernel ran with the
; CALLER'S data segment, so every variable it touched was read through
; a descriptor based at the program's slot, and the caller's buffer
; address was used as though a slot offset were a flat address.
;
; It has been that way since v0.33 moved programs to ring 3, and it
; went unnoticed for eight releases because these two calls have
; exactly two users - SYS and FORMAT - and the last time either was
; run was v0.17, before there was a ring 3 to get wrong.  Everything
; else that reads a sector does it through INT 21h.  Found in v0.42 by
; a test that had no interest in the subject: VFYTEST calls 26h to
; write a sector it can then prove was verified, and the machine took
; a page fault inside the kernel.
;=====================================================================
int25_entry:
        push    ds                      ; the frame shape is shared, so the
        push    es                      ; F_ pass offsets are too
        push    ebp
        pushad
        mov     ebp,esp
        mov     word ptr [ebp+F_FS],fs  ; a client's (disk_absback)
        mov     word ptr [ebp+F_GS],gs
        mov     ax,SEL_DATA32           ; ...and so is the reason these are
        mov     ds,ax                   ; reloaded, which is that the gate
        mov     es,ax                   ; leaves them holding the caller's
        cld
        call    r3_noteesp              ; where its INT 24h handler runs
        call    disk_absptr
        jc      i25_fail
        call    disk_absio
        jc      i25_fail
        mov     eax,IOS_RDBLK
        call    disk_absgo
        jc      i25_fail
        and     dword ptr [ebp+F_FLAGS],NOT FL_CF
        jmp     short i25_out
i25_fail:
        mov     word ptr [ebp+F_EAX],ax
        or      dword ptr [ebp+F_FLAGS],FL_CF
i25_out:
        call    disk_absback            ; the caller's own EBX back
        popad
        pop     ebp
        pop     es
        pop     ds
        iretd

int26_entry:
        push    ds
        push    es
        push    ebp
        pushad
        mov     ebp,esp
        mov     word ptr [ebp+F_FS],fs  ; a client's (disk_absback)
        mov     word ptr [ebp+F_GS],gs
        mov     ax,SEL_DATA32
        mov     ds,ax
        mov     es,ax
        cld
        call    r3_noteesp
        call    disk_absptr
        jc      i26_fail
        call    disk_absio
        jc      i26_fail
        mov     eax,IOS_WRBLK
        call    disk_absgo
        jc      i26_fail
        and     dword ptr [ebp+F_FLAGS],NOT FL_CF
        jmp     short i26_out
i26_fail:
        mov     word ptr [ebp+F_EAX],ax
        or      dword ptr [ebp+F_FLAGS],FL_CF
i26_out:
        call    disk_absback
        popad
        pop     ebp
        pop     es
        pop     ds
        iretd

;---------------------------------------------------------------------
; r3_noteesp - EBP -> an INT frame int21_entry's shape.  A native
;              program's ESP at the INT, out of the frame (F_ESP3, which
;              the CPU pushed), into r3_lastesp; a DPMI client's or the
;              kernel's own call leaves it.  Registers kept, not flags.
;
; WHERE THE PROGRAM'S INT 24h HANDLER RUNS: r3_thunk puts its frame
; below r3_lastesp (RING3.INC).  i21_native noted it for INT 21h and
; nothing else did, so a critical error inside a native program's
; INT 25h or 26h ran the handler below the ESP of its last INT 21h - on
; top of whatever the program had pushed since.  FORMAT /Q with the
; diskette taken out at the label question lost its return addresses
; that way: "exception 0E at 00000000" (FM64.TXT F1; KC61.TXT F1).
; INT 20h too, whose 4Ch closes the program's files and can ask the
; handler it still has hooked.
;---------------------------------------------------------------------
r3_noteesp:
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     rne_out
        push    eax
        mov     eax,[ebp+F_ESP3]
        mov     [r3_lastesp],eax
        pop     eax
rne_out:
        ret

;---------------------------------------------------------------------
; disk_absptr - the caller's buffer, in the kernel's terms.
;
; The same three kinds of caller int21_entry sorts out, and the same
; answers: the kernel's own address is already flat, a native
; program's is an offset in its slot, and anything else at ring 3 is a
; DPMI client whose EBX is an offset in a selector.  A pointer that
; will not translate is answered with an error rather than a fault -
; the transfer has not started and nothing is half-done.
;
; The original goes in absbx so that the caller gets its own register
; back: popad hands EBX out of the frame, and a program that found the
; kernel's flat address in it afterwards would be entitled to be
; surprised.
;---------------------------------------------------------------------
disk_absptr:
        mov     eax,[ebp+F_EBX]
        mov     [absbx],eax
        cmp     word ptr [ebp+F_CS],SEL_CODE32
        je      dap_ok                  ; the kernel's own: already flat
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     dap_client
        call    r3_flat
        jc      dap_deny
        mov     [ebp+F_EBX],eax
dap_ok:
        clc
        ret
dap_client:
        push    ebx
        mov     ax,word ptr [ebp+F_DS]
        call    dpmi_base
        jc      dap_popdeny
        mov     eax,[ebp+F_EBX]
        call    dpmi_off
        add     eax,ebx
        mov     [ebp+F_EBX],eax
        pop     ebx
        clc
        ret
dap_popdeny:
        pop     ebx
dap_deny:
        mov     ax,ERR_ACCESS
        stc
        ret

disk_absback:
        push    eax
        mov     eax,[absbx]
        mov     [ebp+F_EBX],eax
        pop     eax
        ; A client's FS and GS, which a BIOS call for the sectors has
        ; left the kernel's in (dpmi_fsgs).
        test    byte ptr [ebp+F_CS],4
        jz      dab_r0
        call    dpmi_fsgs
dab_r0:
        ret

;---------------------------------------------------------------------
; disk_absio - common validation: AL = logical drive is selected and
;              mounted, EDX + ECX stays inside the volume.  CF with
;              AX = error code.
;---------------------------------------------------------------------
disk_absio:
        mov     al,[ebp+F_EAX]
        cmp     al,MAX_DRIVES
        jae     dab_bad
        call    vol_select
        jc      dab_bad

        ; IN THE VOLUME'S OWN SECTORS, which are 512 << fat_lshift bytes
        ; - the BPB's, as DOS always counted them for these two calls.
        ; A count that big is a mistake, and refusing it here keeps
        ; the byte arithmetic below inside 32 bits.
        cmp     dword ptr [ebp+F_ECX],100000h
        jae     dab_range
        push    ecx
        movzx   ecx,byte ptr [fat_lshift]
        mov     eax,[fat_totsec]
        shr     eax,cl                  ; the volume in logical sectors
        pop     ecx
        push    ebx
        mov     ebx,[ebp+F_EDX]         ; start + count within bounds
        add     ebx,[ebp+F_ECX]
        jc      dab_poprange
        cmp     ebx,eax
        pop     ebx
        ja      dab_range

        ; AND THE BUFFER, which nothing measured: a 25h read of a whole
        ; FAT into a buffer at the top of a DOS box's memory is as
        ; good a way into PMDOS.SYS as 3Fh's was before buf_ok.
        push    ecx
        movzx   ecx,byte ptr [fat_lshift]
        add     ecx,9
        mov     eax,[ebp+F_ECX]
        shl     eax,cl                  ; bytes
        mov     ecx,eax
        mov     eax,[ebp+F_EBX]         ; flat by now - disk_absptr ran
        call    cbuf_ok
        pop     ecx
        jc      dab_deny
        clc
        ret
dab_poprange:
        pop     ebx
        jmp     short dab_range
dab_deny:
        mov     ax,ERR_ACCESS
        stc
        ret
dab_bad:
        mov     ax,ERR_BADDRIVE
        stc
        ret
dab_range:
        mov     ax,8                    ; classic "sector not found"
        stc
        ret

; disk_absgo - EAX = IOS_RDBLK or IOS_WRBLK; the frame supplies the
;              rest.  CF on I/O failure.
;
; 25h and 26h go round the filesystem by definition - that is what
; they are for - so the filesystem has to be told.  Everything held
; dirty goes out before the transfer, so that a 25h read sees what the
; kernel believes is on the disk; and after a 26h write the caches
; that described those sectors are dropped, because the sectors have
; just become the caller's version and not ours.  Without the second
; half, a program rewriting a directory sector through 26h could watch
; the kernel put the old one back the next time it flushed.
disk_absgo:
        push    eax
        movzx   ecx,byte ptr [fat_lshift]
        mov     ebx,[ebp+F_EDX]         ; logical -> absolute LBA, in the
        shl     ebx,cl                  ; 512-byte units the block layer
        add     ebx,[fat_partlba]       ; counts in
        mov     eax,[ebp+F_ECX]
        shl     eax,cl
        mov     ecx,eax
        mov     edi,[ebp+F_EBX]         ; the caller's buffer
        mov     al,[fat_drive]
        pop     edx                     ; the service to call

        push    edx                     ; vol_syncdrv swaps volumes about
        push    edi                     ; and restores them; the transfer's
        push    ecx                     ; own arguments are already latched
        push    ebx
        push    eax
        mov     ah,0
        cmp     edx,IOS_WRBLK           ; mode 2 for a write: the clean-
        jne     dag_sync                ; shutdown bit goes off first
        mov     ah,2
dag_sync:
        call    vol_syncdrv
        pop     eax
        pop     ebx
        pop     ecx
        pop     edi
        pop     edx

        push    edx
        push    ecx
        push    ebx
        push    eax
        call    dio_raw                 ; a loaded block driver's unit is a
                                        ; drive here too - see dio_raw, which
                                        ; this path did not consult until
                                        ; v0.42 and should always have
        pop     edx                     ; EDX = the drive, EAX = the status
        pop     ebx
        pop     ecx
        jc      dag_popfail
        pop     eax                     ; the service, again
        cmp     eax,IOS_WRBLK
        jne     dag_ok

        ; VERIFY reaches 26h too.  It is a flag about writing sectors
        ; and these are sectors; that this path reports its own errors
        ; rather than raising a critical error changes who hears the
        ; answer, not whether the question is asked.
        cmp     byte ptr [verify_on],0
        je      dag_wrok
        mov     al,dl                   ; EBX and ECX are still the LBA and
        mov     esi,[ebp+F_EBX]         ; the count the transfer used
        call    dio_verify
        jc      dag_fail
dag_wrok:
        mov     al,dl
        mov     ah,1
        call    vol_syncdrv             ; those sectors are theirs now
dag_ok:
        clc
        ret
dag_popfail:
        mov     [abs_stat],ah           ; the driver's status, before the
        pop     eax                     ; service comes off the stack on
        mov     ah,[abs_stat]           ; top of it
        call    abs_err
        stc
        ret
dag_fail:
        mov     ah,10h                  ; a read-back that disagreed: what
        call    abs_err                 ; dio_try calls it too, a CRC error
        stc
        ret

;---------------------------------------------------------------------
; abs_err - AH = a driver status byte (INT 13h's numbering, which the
;           ATA path, loaded block drivers and image files all speak)
;           -> AX = INT 25h/26h's error word: AH the status as the BIOS
;           gave it, AL the INT 24h code it means.  That is DOS's
;           layout, and it is why a program can say "write protected"
;           where this used to hand every failure back as 0Bh.
;
; abs_xerr - the same status -> AX = the EXTENDED error for it, 13h up
;            to 1Fh, which is what 7305h returns: the critical-error
;            code plus 13h, the numbering DOS has used since 3.0.
;---------------------------------------------------------------------
abs_err:
        push    edi
        mov     [abs_stat],ah
        movzx   edi,ah
        call    crit_map                ; -> EDI = the INT 24h code
        mov     eax,edi                 ; AL = that code...
        mov     ah,[abs_stat]           ; ...AH = the status it came from
        pop     edi
        ret
abs_xerr:
        push    edi
        movzx   edi,ah
        call    crit_map
        lea     eax,[edi+13h]
        pop     edi
        ret

abs_stat    db  0
            db  0,0,0

;=====================================================================
; CTRL-C and INT 23h.
;
; A ^C arriving from the KEYBOARD during console input echoes "^C"
; and raises INT 23h.  The default handler below terminates the
; running program through 4Ch - which unwinds every nested frame by
; construction, exactly like any other exit.  A program (COMMAND.COM
; foremost) hooks vector 23h through the ordinary 25h call; a
; handler that IRETs back simply resumes the interrupted read, the
; ^C swallowed.  Input arriving from a FILE is never checked: a
; redirected stdin cannot press anything.
;
; A ^C NOBODY IS READING is looked for too, by brk_check below, at the
; times MS-DOS looks: every 64th character to the screen, at 0Bh, and
; with BREAK ON at the start of every call that is not a character
; call.  That is what BREAK is.  ^S (hold the screen) and ^P (echo it
; to the printer) are DOS's at the first two of those, BREAK ON or
; OFF, and while a console read waits (stat_check).
;=====================================================================
ctrl_break:
        push    eax
        mov     al,'^'                  ; on paper too, with ^P on: MS-DOS
        call    con_echo                ; prints it through OUTT
        mov     al,'C'
        call    con_echo
        mov     al,13
        call    con_echo
        mov     al,10
        call    con_echo

        ; A DOS BOX'S ^C IS THE BOX'S, through its own INT 23h vector -
        ; vdm_ctrlc hands it over and does not come back.  When it
        ; cannot, it returns, and the INT 23h below ends the program:
        ; CMD.EXE's handler or the default one call 4Ch, and a 4Ch with
        ; a box running ends the guest (vdm_killprog).
        cmp     dword ptr ds:[vdm_busy],0
        je      cb_ours
        call    vdm_ctrlc
cb_ours:
        int     23h
        pop     eax
        ret

; A PROGRAM THIS ENDS ENDED BY ^C: 4Dh's AH is 1, as DOS's own end after
; a handler gives (DOS4SRC dos\proc.asm, $EXIT and DidCTRLC; measured,
; KC61.TXT round 7).  It was 0 until 2026-12-24 (AFTER-REVIEW item 61
; KD32).  A shell's handler that ends its child with 4Ch is fn4C's.
int23_default:
        mov     byte ptr [crit_abend],VDX_CTRLC
        mov     ax,4C00h                ; terminate the program; never
        int     21h                     ; returns - 4Ch owns the unwind

;---------------------------------------------------------------------
; brk_check - a ^C waiting at the keyboard is taken and acted on
;             (ctrl_break).  Anything else waiting stays where it is.
;             All registers preserved.
;
; MS-DOS's DSKSTATCHK, under MS-DOS's rules:
;
;   ONLY AT THE OUTERMOST LEVEL, InDOS 1.  A critical-error handler or
;   an INT 23h handler making calls of its own is not broken into, by
;   the key that may have started it least of all.
;
;   ONLY THE KEY AT THE FRONT.  A ^C typed behind other keys waits its
;   turn, because taking it out of the middle would change what the
;   others were typed into.  The Break key is not in the ring at all:
;   it is the mark DOS's INT 1Bh handler makes (kb_break), which the
;   console reads before the ring, so it is taken at once, and even
;   with half an extended key still owed - MS-DOS's CON drops that byte
;   for a Break too.  No mark, no ^C: a box's program whose own INT 1Bh
;   kept the key has had it.
;
;   THE KEYBOARD, NOT STANDARD INPUT.  A program reading a file
;   through handle 0 can still be stopped from the keyboard, and that
;   is the point of looking.
;
;   NOT WHILE A DEVICE DRIVER IS AT WORK (dl_depth).  Its DOS calls are
;   nobody's program's, so there is no INT 23h to give the ^C to: what
;   would answer is the kernel's default one, ending whatever program
;   is running, and at boot nothing is.  The key stays in the ring for
;   whoever reads it next.
;
; The ring is read here rather than through PMIO, as CONFIG.INC reads
; it for the start-up keys, and the key is taken with IOS_CONIN.  Only
; Ctrl-Break can move the front of the ring in between, and what it
; leaves is the mark, which IOS_CONIN reads as a ^C too.
;---------------------------------------------------------------------
brk_check:
        cmp     byte ptr ds:[DOS_INDOS],1
        jne     bk_out
        cmp     dword ptr [dl_depth],0
        jne     bk_out
        push    eax
        push    ebx
        cmp     byte ptr ds:[DOSDATA + GNLS_BRKFLAG],0
        jne     bk_take                 ; the Break key
        cmp     byte ptr [con_pending],0
        jne     bk_none                 ; a scan code is owed first
        movzx   ebx,word ptr ds:[BDA_KBHEAD]
        cmp     bx,word ptr ds:[BDA_KBTAIL]
        je      bk_none                 ; nothing typed
        cmp     byte ptr ds:[ebx+BDA_BASE],3
        jne     bk_none
bk_take:
        mov     byte ptr [con_pending],0
        call    dword ptr ds:[IOS_CONIN]
        pop     ebx
        pop     eax
        jmp     ctrl_break              ; its RET is ours
bk_none:
        pop     ebx
        pop     eax
bk_out:
        ret

;---------------------------------------------------------------------
; brk_file - standard input is a FILE: a ^C waiting at the keyboard is
;            taken (brk_check) before 01h, 08h and 0Ah read the file -
;            and so 0Ch with those.  All registers preserved.
;
; AS MS-DOS 6.22 TAKES IT (measured, KC61.TXT round 6: a ^C put in the
; keyboard buffer, input from a file - INT 23h for 01h, 08h, 0Ah, 0Bh
; and 0Ch, the key left for 06h, 07h and 3Fh).  Until 2026-12-24 the
; file was read and the ^C waited for whoever read the keyboard next -
; COMMAND.COM's "Terminate batch job" (AFTER-REVIEW item 61 KD22).
;---------------------------------------------------------------------
brk_file:
        push    edx
        mov     edx,[std_inp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        pop     edx
        jz      brk_check
        ret

;---------------------------------------------------------------------
; brk_call - BREAK ON: a program's DOS call looks for a ^C before it
;            starts.  EBP = the call's frame.  All registers preserved.
;
; Every call but these, as in MS-DOS's dispatcher: 01h-0Ch look for
; themselves; 33h is the setting itself, and 50h, 51h, 59h and 62h are
; answered there before DOS counts itself busy.  00h and 4Ch are left
; out here as well.  The program is ending, and a ^C now would only
; end it again, with the wrong exit code.  F0h and up are PM-DOS's own
; calls, not DOS's.
;
; The caller says whether the call is a program's (int21_entry, k21):
; the kernel's own calls are never broken into, which is MS-DOS's rule
; by construction, since its own work never comes through INT 21h.
;---------------------------------------------------------------------
brk_call:
        cmp     byte ptr [break_flag],0
        je      bkc_out
        push    eax
        mov     al,byte ptr [ebp+F_EAX+1]
        cmp     al,0Ch
        jbe     bkc_skip
        cmp     al,33h
        je      bkc_skip
        cmp     al,4Ch
        je      bkc_skip
        cmp     al,50h
        je      bkc_skip
        cmp     al,51h
        je      bkc_skip
        cmp     al,59h
        je      bkc_skip
        cmp     al,62h
        je      bkc_skip
        cmp     al,0F0h
        jae     bkc_skip
        pop     eax
        jmp     brk_check
bkc_skip:
        pop     eax
bkc_out:
        ret

;---------------------------------------------------------------------
; brk_out  - ECX characters are about to go to the screen through 02h,
;            09h or a write to CON.  Each 64th looks at the keyboard
;            (stat_check), BREAK ON or OFF.  All registers preserved.
; brk_out1 - the same for one character.
;
; MS-DOS's OUTT counts the same way (CHARCO), and it is why ^C stops
; DIR and TYPE with BREAK OFF, and ^S holds them.  A count that crosses
; a multiple of 64 is a 64th character, however many it crossed.
;---------------------------------------------------------------------
brk_out1:
        push    ecx
        mov     ecx,1
        call    brk_out
        pop     ecx
        ret

brk_out:
        push    eax
        mov     eax,[brk_chars]
        add     [brk_chars],ecx
        xor     eax,[brk_chars]
        test    eax,NOT 63
        pop     eax
        jz      bo_out
        jmp     stat_check
bo_out:
        ret

_DOS    ENDS
_DDATA  SEGMENT                         ; written for every character out
brk_chars   dd  0                       ; characters out, for brk_out
prn_echo    db  0                       ; ^P: FFh while the printer echoes
            db  0,0,0                   ; the screen (pe_char)
_DDATA  ENDS
_DOS    SEGMENT

; MODE's settings (fF1_mode).  A dword each, so that MDF_GET hands each
; table over in one register; LPT4 does not exist and its byte stays 0.
md_route    db  0,0,0,0                 ; LPT1-3: 0, or the COM port 1-4
md_lretry   db  0,0,0,0                 ; LPT1-3: RETRY_*
md_cretry   db  0,0,0,0                 ; COM1-4: RETRY_*

;---------------------------------------------------------------------
; stat_check - MS-DOS's STATCHK: brk_check, and then the key at the
;              front of standard input, if that is the keyboard.  ^S
;              holds everything until another key is pressed, and ^P
;              turns the printer echo on or off (pe_char); either is
;              taken.  Anything else is left.  CF set if a key was taken
;              here.  All registers preserved.
;
; WHERE MS-DOS LOOKS (ctrlc.asm, cpmio.asm, cpmio2.asm): every 64th
; character to the screen (brk_out), 0Bh, 03h to 05h, and while 01h,
; 08h, 0Ah or a read of CON in cooked mode waits for a key
; (dos_conchk).  Not in 06h or 07h, which are how a program reads ^S
; and ^P as keys, nor in raw mode.
;
; THE KEY THAT ENDS THE WAIT IS TAKEN TOO, whatever it is, as MS-DOS
; takes it - unless it is ^P, which turns the echo over as ever, or ^C,
; which breaks by brk_check's rules.  An extended key there is taken
; whole, where MS-DOS's CON would leave its scan code to be read as a
; character afterwards.
;
; STANDARD INPUT, NOT THE KEYBOARD AS SUCH: to a program reading a file
; through handle 0, ^S and ^P are its data.  stat_key is for a read of
; the keyboard itself (dos_conchk), whatever handle it came through -
; MS-DOS makes that CON standard input for the length of the read
; (ConSwap).  And not with a scan code owed (con_pending): the key at
; the front is not the one read next, and the scan codes of Alt+Q and
; Alt+R are ^P's and ^S's - which is why MS-DOS keeps Scan_Flag.
;
; ONLY CTRL-BREAK CAN CHANGE THE FRONT between the look and the take:
; it empties the buffer and makes its mark (kb_break), and IOS_CONIN
; then gives 03h for the key that was taken.  That is a ^C.
;---------------------------------------------------------------------
stat_check:
        call    brk_check               ; a ^C at the keyboard, first
        push    eax
        push    edx
        mov     edx,[std_inp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        jz      sc_none
        cmp     dword ptr [edx+SFT_DEVID],DEV_CON
        jne     sc_none
        jmp     short sc_look
stat_key:
        call    brk_check
        push    eax
        push    edx
sc_look:
        cmp     byte ptr [con_pending],0
        jne     sc_none
        call    con_peek
        jz      sc_none
        cmp     al,'S' - '@'
        je      sc_stop
        cmp     al,'P' - '@'
        jne     sc_none
        call    con_krd                         ; the ^P
        cmp     al,3
        je      sc_go                           ; ...or the Break key
        not     byte ptr [prn_echo]
        jmp     short sc_took
sc_stop:
        call    con_krd                         ; the ^S
        cmp     al,3
        je      sc_go                           ; ...or the Break key
        call    dos_conin                       ; and the key that ends
        cmp     al,'P' - '@'                    ; the wait
        jne     sc_go
        not     byte ptr [prn_echo]
        jmp     short sc_took
sc_go:
        cmp     al,3
        jne     sc_took
        cmp     byte ptr ds:[DOS_INDOS],1       ; brk_check's rules
        jne     sc_took
        cmp     dword ptr [dl_depth],0
        jne     sc_took
        pop     edx
        pop     eax
        call    ctrl_break
        stc
        ret
sc_took:
        pop     edx
        pop     eax
        stc
        ret
sc_none:
        pop     edx
        pop     eax
        clc
        ret

;---------------------------------------------------------------------
; con_peek - the key the console will read next, left where it is:
;            ZF set if there is none, else AL = its character as
;            IOS_CONIN will give it - 03h for the Break key, 10h for
;            Ctrl+PrtSc.  EAX only.
;---------------------------------------------------------------------
con_peek:
        cmp     byte ptr [dl_conin],0           ; a console driver has the
        je      cpk_kbd                         ; keys, but the Break key's
        cmp     byte ptr ds:[DOSDATA + GNLS_BRKFLAG],0  ; mark is the
        jne     cpk_kbd                         ; kernel's (con_kst)
        jmp     con_kst                         ; its RET is ours
cpk_kbd:
        call    dword ptr ds:[IOS_CONSTAT]      ; which also puts a Break's
        jz      cpk_out                         ; leftover out of the way
        mov     al,3
        cmp     byte ptr ds:[DOSDATA + GNLS_BRKFLAG],0
        jne     cpk_have
        movzx   eax,word ptr ds:[BDA_KBHEAD]
        mov     ax,word ptr ds:[eax+BDA_BASE]
        cmp     ax,7200h
        jne     cpk_have
        mov     al,'P' - '@'
cpk_have:
        or      esp,esp                         ; ZF clear
cpk_out:
        ret

;---------------------------------------------------------------------
; dos_conchk - dos_conin for 01h, 08h, 0Ah and a read of CON in cooked
;              mode: the next key, with stat_check's ^S, ^P and ^C
;              taken out of the way first, as MS-DOS's 08h has them
;              (INTEST, cpmio.asm).  AX = the key.
;---------------------------------------------------------------------
dos_conchk:
        call    con_kst
        jnz     dck_key
        call    dos_idle
        jmp     short dos_conchk
dck_key:
        call    stat_key
        jc      dos_conchk              ; that one was DOS's
        call    con_kst
        jz      dos_conchk              ; ...and so was the ^C brk_check took
        jmp     dos_conin

;---------------------------------------------------------------------
; con_echo - AL to the screen (IOS_CONOUT), and to the printer as well
;            while ^P has the echo on.  All registers preserved.
; pe_char  - the printer half alone, for AL just written to the screen
;            through 01h, 02h, 09h, 0Ah, or a write to CON in cooked
;            mode.
;
; MS-DOS's OUTT and PFLAG (cpmio2.asm): only while standard output is a
; device, so "DIR > LIST.TXT" is not printed - and "DIR > NUL" is, as
; MS-DOS has it.  To LPT1, where 05h prints.
;
; A PRINTER THAT DOES NOT TAKE THE BYTE IS ASKED ABOUT, as PRN is
; (crit_prn): MS-DOS's echo goes through PRN, so each character the
; printer refuses is its INT 24h - "Write fault error writing device
; PRN" - and the echo stays on until ^P turns it off.  Until 2026-12-08
; the echo went to INT 17h itself and turned itself off at the first
; refusal, saying nothing.  While a handler is printing its own question
; (crit_busy) the echo is left out: a printer question inside it would
; be failed, and a write to CON stops at a Fail (fn40), which cut the
; handler's own text to pieces.
;
; THE ECHO'S QUESTION IS NOT THE CALL'S, as on MS-DOS 6.22 (measured,
; KERN3\src\K3P6.ASM, 2026-12-08): with the echo on it offers Abort and
; Retry alone (crit_chrok), and an Ignore - taken as Fail, the one not
; offered - loses that character only: 40h of four bytes to CON answers
; CF clear, AX = 4, with each byte asked about, and 59h does not say 83.
; So the Fail count and the call's Fail flag are put back as they were.
; A Fail the handler gives itself ends the program (crit_allowed).  A
; Ctrl+P typed at the question turns the echo off, and the Retry after
; it is asked about with all four answers; the character is one on its
; own, a status and then the byte, each asked about (crit_prn, CPN_CHAR).
;---------------------------------------------------------------------
con_echo:
        cmp     al,9
        je      ce_tab
        call    con_put
pe_char:
        cmp     byte ptr [prn_echo],0
        jne     pe_on
pe_skip:
        ret
pe_on:
        cmp     byte ptr [crit_busy],0
        jne     pe_skip
        push    edx
        mov     edx,[std_outp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        jz      pe_out
        push    dword ptr [crit_nfail]
        movzx   edx,byte ptr [crit_failed]
        push    edx
        mov     edx,CPN_CHAR            ; DH = 0: LPT1, where 05h prints;
        call    crit_prn                ; DL: one character on its own
        pop     edx
        mov     [crit_failed],dl
        pop     dword ptr [crit_nfail]
pe_out:
        pop     edx
        ret
ce_tab:                                 ; a TAB: spaces, on paper too
        push    eax
        push    ecx
        call    con_tabn
        mov     al,' '
ce_tlp:
        call    con_echo
        loop    ce_tlp
        pop     ecx
        pop     eax
        ret

;--- con_tabn - ECX = the spaces a TAB is now: to the next eighth column
;--- of DOS's count (con_col), 1 to 8
con_tabn:
        movzx   ecx,byte ptr [con_col]
        and     ecx,7
        neg     ecx
        add     ecx,8
        ret

;---------------------------------------------------------------------
; dos_outt - AL through handle 1 as DOS's cooked character output puts
;            it - 02h, 09h, the echo of 01h and 0Ah: DOS's column
;            counted (con_count) wherever handle 1 goes, a TAB as spaces
;            to that count's next eighth column, and each character on
;            paper too while ^P has the echo on.  All registers
;            preserved.
;
; MS-DOS 6.22 does all of that whatever handle 1 is (measured, KERN3\src\
; K3TB2.ASM, 2026-12-10): 02h and 09h make a TAB spaces in a file, down a
; serial port and on the printer's echo as on the screen, and the count
; goes on through them - "XYZ" to a file after "A" TAB "B" "C" TAB "D",
; then a 02h TAB on the screen, is four spaces.  06h and a 40h to a file
; write a TAB as it is and do not count.  Until 2026-12-10 only the
; screen made spaces, from where the cursor was, and the printer and a
; file got the TAB.
;---------------------------------------------------------------------
dos_outt:
        cmp     al,9
        je      dot_tab
        push    edx
        mov     edx,[std_outp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        jz      dot_count
        cmp     dword ptr [edx+SFT_DEVID],DEV_CON
        je      dot_put                 ; con_put counts it
dot_count:
        call    con_count
dot_put:
        pop     edx
        call    std_out
        jmp     pe_char
dot_tab:
        push    eax
        push    ecx
        push    edx
        call    con_tabn
        mov     edx,[std_outp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        jnz     dot_tdev
        add     [con_col],cl            ; to a file: the spaces in one write
        push    esi
        mov     esi,OFFSET dlc_spaces
        call    std_write
        pop     esi
        jmp     short dot_tout
dot_tdev:
        mov     al,' '
dot_tlp:
        call    dos_outt
        loop    dot_tlp
dot_tout:
        pop     edx
        pop     ecx
        pop     eax
        ret

; INT 24h and everything that raises one live in CRITERR.INC, next to
; the sector I/O that finds the trouble.

;---------------------------------------------------------------------
; Outcome helpers.  Handlers end with one of these.
;---------------------------------------------------------------------
i21_okw0:                               ; the caller's AX = 0 (4Eh, 4Fh)
        mov     word ptr [ebp+F_EAX],0
i21_ok:
        and     dword ptr [ebp+F_FLAGS],NOT FL_CF
        ret

; i21_failn - AX = the code, for a call on a network drive that the
;             redirector refused: 59h's locus is then 2, as MS-DOS says
;             it for every error on a share of Microsoft's redirector
;             (err_classify).
; i21_failx - the same, AX = the code the call answers and DX = the
;             code 59h is to keep: a redirector's own (54 for a server
;             that is gone) behind the one the call may answer
;             (err_narrow, NETFS.INC net_fail).
i21_failn:
        mov     edx,eax
i21_failx:
        mov     word ptr [ebp+F_EAX],ax
        mov     eax,edx
        mov     byte ptr [err_onnet],1
        jmp     short i21_fnote
; i21_failc - AX = the code, for a failure 59h is to say at the locus the
;             call has reached (call_loc) rather than at its code's row,
;             as MS-DOS keeps one locus as it goes: 4402h and 4403h on a
;             device, at 4 (f44_io).
i21_failc:
        mov     word ptr [ebp+F_EAX],ax
        mov     byte ptr [err_onnet],ERRAT_CALL
        jmp     short i21_fnote
i21_fail:                               ; AX = error code
        cmp     ax,ERR_SHARING
        je      i21_fshare
        cmp     ax,ERR_LOCKVIOL
        je      i21_fshare
        mov     word ptr [ebp+F_EAX],ax
        cmp     ax,ERR_CANTMAKE         ; no room for the entry: the call
        jne     i21_fmine               ; answers 5 and 59h keeps 82, as
        mov     word ptr [ebp+F_EAX],ERR_ACCESS ; MS-DOS 6.22 (LOC6.TXT 16 A3)
i21_fmine:
        mov     byte ptr [err_onnet],0
i21_fnote:
        mov     word ptr [last_err],ax  ; and 59h can ask about it later
        cmp     byte ptr [crit_failed],0
        je      i21_failed
        ; A CALL THAT INT 24h WAS ANSWERED FAIL IN, as MS-DOS keeps it:
        ; the call answers in its own words (an open, 3) and 59h says
        ; 83, "fail on INT 24h" (F24, NOTES 2026-12-01; it said the
        ; call's own code).  crit_raise sets the flag, the outermost
        ; INT 21h clears it as it comes in (i21_dispatch).
        mov     word ptr [last_err],ERR_FAIL24
i21_failed:
        call    err_live                ; and the locus it is at
        or      dword ptr [ebp+F_FLAGS],FL_CF
        ret

;--- i21_gone - a close or a commit of a file whose directory entry was
;--- no longer its own: 6, with the 2 sc_body noted for 59h.
i21_gone:
        mov     word ptr [ebp+F_EAX],ERR_BADHANDLE
        jmp     short i21_failed

;--- i21_fshare - i21_fail's for a sharing or a lock violation on this
;--- machine's own disks (SHARE.INC): the call answers in its own words
;--- and 59h keeps 32 or 33 (err_narrow) - 5 from an open, a create, a
;--- read and a write, 33 still from 5Ch - as MS-DOS 6.22 answers
;--- (SHR.TXT, measured 2026-12-13).  Each went to the caller as it
;--- came until then.  A long-name call answers as its classic twin.
i21_fshare:
        mov     edx,eax                         ; 59h's
        mov     bl,byte ptr [ebp+F_EAX+1]       ; the call
        cmp     bl,71h
        jne     ifs_call
        mov     bl,byte ptr [ebp+F_EAX]         ; a long-name call: its twin
ifs_call:
        call    err_narrow
        mov     word ptr [ebp+F_EAX],ax
        mov     eax,edx
        mov     byte ptr [err_onnet],0
        jmp     short i21_fnote

;---------------------------------------------------------------------
; err_note - AX = an error a call answers that does not end through
;            i21_fail: an FCB call's (AL = FFh), and a DOS box's own
;            answers (VDM.INC, JFT.INC).  59h is to say it, at its
;            table's locus (err_live).  Registers and flags kept.
;
; 59h SAID THE ERROR BEFORE until 2026-12-08: a DOS program's 3Eh of a
; handle it never had, 48h of more than there is, 49h of no block were
; answered in the box, and 59h after them told of whatever had failed
; earlier (KERN3.TXT; MS-DOS 6.22: 6, 8 and 9).
;---------------------------------------------------------------------
err_note:
        mov     word ptr [last_err],ax
        mov     byte ptr [err_onnet],0
        jmp     short err_live

;---------------------------------------------------------------------
; err_live - last_err and err_onnet are a failure's: call_loc becomes
;            the locus err_classify gives them, which fn59 says until a
;            later call moves it.  Every register and flag kept.
;
; AS MS-DOS WRITES EXTERR_LOCUS AT THE FAILURE (DOS4SRC dos\ms_code.asm,
; CAL_LK, from the call's row of ERR_TABLE_21 unless the row leaves it)
; and each later call moves it: a 59h right after a 3Dh of a file not
; there says 2, after a 30h between them 1, after a write to NUL 4
; (MS-DOS 6.22, measured, LOC5.TXT 2.11).  59h read the code's row as it
; was asked until 2026-12-20, so the row's locus outlived every call
; after it; the rows said 1 for that reason (AFTER-REVIEW.TXT 8 R1, R2
; and 9 R14).  A share's locus (err_onnet), the critical error's (FFh,
; crit_loc), 83's (crit_f59) and a LOC_CALL row's are written the same
; way.  i21_failed, err_note, err_notecr, fcb_fail, crit_raise and
; ni_why (NETFS.INC) call it.
;---------------------------------------------------------------------
err_live:
        pushfd
        pushad
        movzx   eax,word ptr [last_err]
        call    err_classify
        mov     byte ptr [call_loc],ch
        popad
        popfd
        ret

;---------------------------------------------------------------------
; err_notecr - err_note for a call INT 24h may have been answered Fail
;              in (crit_failed): 59h then says 83, as i21_fail has it.
;              36h's AX = FFFF and an FCB call's AL = FFh, after a Fail
;              on an empty drive: 83, class 0Dh, locus 1 on MS-DOS 6.22
;              (KERN4.TXT, K4 N; this said 15 and 2).  Not for a DOS
;              box's own answers (VDM.INC), which no INT 21h here came
;              in for to clear the flag.  Registers kept.
;---------------------------------------------------------------------
err_notecr:
        call    err_note
        cmp     byte ptr [crit_failed],0
        je      enc_out
        mov     word ptr [last_err],ERR_FAIL24
        call    err_live                ; 83's locus (crit_f59)
enc_out:
        ret

;---------------------------------------------------------------------
; i21_failcr - AX = the call's own error, DX = the one MS-DOS 6.22
;              answers instead when INT 24h was answered Fail in the
;              call (crit_failed).  59h says 83 either way (i21_fail).
;
; A REFUSED WRITE IS ANSWERED IN EACH CALL'S OWN WORDS on MS-DOS 6.22,
; not "access denied" (measured, KERN4.TXT, K4 W, S and R): 41h and
; 4301h 2, 56h 3, 3Eh and 68h 6 - the creates, 39h and 3Ah 5, as here.
;---------------------------------------------------------------------
i21_failcr:
        cmp     byte ptr [crit_failed],0
        je      i21_fail
        mov     ax,dx
        jmp     short i21_fail

; THE ERRORS A HANDLER ENDS WITH MOST, each loaded here once and reached
; by one jump: a handler's refusal used to be "mov ax,ERR_x / jmp
; i21_fail" at a hundred labels.  buf_deny is the access one's older
; name, kept for the callers that say what was wrong with a buffer.
i21_ebaddrv:
        mov     ax,ERR_BADDRIVE
        jmp     short i21_fail
i21_ebadh:
        mov     ax,ERR_BADHANDLE
        jmp     short i21_fail
i21_enofile:
        mov     ax,ERR_NOFILE
        jmp     short i21_fail
i21_enopath:
        mov     ax,ERR_NOPATH
        jmp     short i21_fail
i21_ebaddata:
        mov     ax,ERR_BADDATA
        jmp     short i21_fail
i21_egeneral:
        mov     ax,ERR_GENERAL
        jmp     short i21_fail
i21_enomem:
        mov     ax,ERR_NOMEM
        jmp     short i21_fail
i21_enohandles:
        mov     ax,ERR_NOHANDLES
        jmp     short i21_fail
buf_deny:
i21_eaccess:
        mov     ax,ERR_ACCESS
        jmp     short i21_fail
i21_unsup:
        mov     ax,ERR_FUNC
        jmp     short i21_fail

;=====================================================================
; buf_ok - EAX = a caller's buffer, ECX = how many bytes of it.
;          CF set if any part of it is the kernel's own memory.
;          All registers preserved.
;
; THE LENGTH IS THE HOLE, NOT THE POINTER.  Each of the three bridges
; already refuses a pointer its own caller could not have meant, and
; for a DOS box that check is free: a segment:offset stops at 10FFEFh
; and PMDOS.SYS starts at 110000h, so the guest cannot POINT at the
; kernel however hard it tries.  It can ask for FFFFh bytes to be read
; into FFFF:FF00, though, and then the kernel writes the first sixteen
; bytes into the guest's HMA and the next sixty-four kilobytes into
; itself - with the read reporting success, because from inside the
; copy loop nothing about the second half looks different from the
; first.  The machine dies later, somewhere unrelated, and the only
; evidence is that a file was read.
;
; A native program cannot do it (r3_xlat bounds its pointers and the
; slot's neighbour above is PMIO, which is range three), but it is the
; same mistake and the same guard catches it, which is the argument
; for making the rule about the KERNEL rather than about the caller:
; one rule, no caller identity to establish, and it stays true for
; whatever bridge is built next.
;
; Empty is allowed and is not a special case - ECX = 0 makes the end
; equal the start and the overlap test false for all three ranges.
;
; AND THE PAGES ARE ASKED FIRST (IOS_USRWOK), because they know what
; the three ranges cannot.  With the A20 gate shut FFFF:1010 IS 1010h -
; the stub and the GDT - and its linear number, 101000h, is in no range
; at all.  A slot's guard page and an address nothing is mapped at are
; a ring-0 page fault halfway through the copy.  And the page tables at
; the top of a big machine are somewhere only boot knows.  Every page
; the kernel lives in is read-only to ring 3, so "ring 3 could write
; this itself" is the rule above at page granularity; the ranges stay
; for the scratch on page 0, which the guest's IVT shares.
;=====================================================================
buf_ok:
        push    eax
        push    ebx
        push    ecx
        push    edx
        call    dword ptr ds:[IOS_USRWOK]       ; EAX, ECX as they came
        jc      bo_bad
        add     ecx,eax                 ; ECX = one past the end
        jc      bo_bad                  ; a length that wraps 4GB is not one

        mov     edx,KBUF_LO1            ; the low scaffolding
        mov     ebx,KBUF_HI1
        call    bo_range
        jc      bo_bad
        mov     edx,KBUF_LO2            ; PMDOS.SYS
        mov     ebx,KBUF_HI2
        call    bo_range
        jc      bo_bad
        mov     edx,KBUF_LO3            ; PMIO, IDT, stacks, TSS, page tables
        mov     ebx,KBUF_HI3
        call    bo_range
        jc      bo_bad

        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        clc
        ret
bo_bad:
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        stc
        ret

;--- one range.  EAX = start, ECX = end (both flat), EDX = the range's
;--- low bound, EBX = its high.  CF set means they overlap, which is
;--- the two comparisons and nothing else: the buffer is clear of the
;--- range if it starts at or after the top of it, or ends at or
;--- before the bottom.
bo_range:
        cmp     eax,ebx
        jae     bo_clear
        cmp     ecx,edx
        jbe     bo_clear
        stc
        ret
bo_clear:
        clc
        ret

;--- buf_deny - the answer when it is not.  "Access denied" and not a
;--- fault: the call has not happened, nothing is half done, and a
;--- program that gets an error back can say so.  Real DOS has no
;--- error for this because on a real machine there is nothing to
;--- protect, so any answer here is an invention; this is the one the
;--- ring-3 bridge already invented for the pointer half of it.
;=====================================================================
; cbuf_ok - buf_ok, but only for a buffer the CALLER chose.
;
; THE KERNEL CALLS ITS OWN INT 21h.  CONFIG.SYS is opened with 3Dh and
; read with 3Fh exactly like any other file, into a buffer that is
; inside PMDOS.SYS - which is the very address this guard exists to
; refuse.  Guarded without this test, the machine boots with no
; CONFIG.SYS, says nothing about it, and the first thing that looks
; wrong is something else entirely.
;
; AND THE CS ALONE DOES NOT SAY SO, which is the trap this routine
; exists to document.  A DOS box's calls arrive through k21, and k21
; manufactures a frame with SEL_CODE32 in it ON PURPOSE - so that
; anything asking "was this a DPMI client?" gets the right answer.
; Believing the CS therefore exempts every guest in the machine and
; leaves the guard testing nothing, which is precisely what it did:
; the check ran, passed everything, and the test program walked into
; PMDOS.SYS on the next line.
;
; The DS beside it is not enough either, and for the opposite reason.
; An interrupt gate does not reload DS, so a real INT 21h carries
; whatever the caller was using - SEL_DATA32 from kernel code, a
; client's own selector from a DPMI program, SEL_PROG_DS from a native
; one - while a manufactured frame has none and k21 pushes zero.  That
; identifies the kernel's own INT 21h correctly; it says nothing about
; the k21 frames, because THE KERNEL USES k21 TOO.  exec_kind reads
; the front of a program's file into a buffer in PMDOS.SYS through
; exactly that door, which is why every EXEC in the machine started
; failing the first time this was got wrong.
;
; So the third test is the one the caller had to be asked for: k21u
; marks the frame as a guest's and k21 does not.  Three tests, three
; kinds of caller, and each of the first two is a correct answer to a
; question that turns out not to be the whole question.
;=====================================================================
; cbuf_di, cbuf_si, cbuf_dx - cbuf_ok for the address the caller has in
; EDI, ESI or EDX, which is what a handler nearly always asks about:
; fifty-two of them loaded the register out of the frame themselves.
cbuf_di:
        mov     eax,[ebp+F_EDI]
        jmp     short cbuf_ok
cbuf_si:
        mov     eax,[ebp+F_ESI]
        jmp     short cbuf_ok
cbuf_dx:
        mov     eax,[ebp+F_EDX]
cbuf_ok:
        cmp     word ptr [ebp+F_CS],SEL_CODE32
        jne     cbo_theirs              ; native or a DPMI client
        cmp     word ptr [ebp+F_DS],SEL_DATA32
        je      cbo_fine                ; kernel code's own INT 21h
        cmp     dword ptr [ebp+F_EIP],0
        jne     cbo_theirs              ; k21u: a DOS box's
cbo_fine:
        clc
        ret
cbo_theirs:
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     cbo_kern
        call    r3_inslot               ; a native program's buffer ends
        jc      cbo_out                 ; where its segment does
cbo_kern:
        jmp     buf_ok                  ; its RET goes to our caller
cbo_out:
        ret

;---------------------------------------------------------------------
; r3_inslot - EAX = a flat buffer, ECX = its length.  CF unless the
;             whole of it lies in the running program's slot, above
;             the guard page.  Everything preserved.
;
; r3_flat checks where a pointer STARTS; the length is this routine's.
; A native program can name no byte outside its own segment - the
; limit sees to that - and the kernel must not name one on its behalf
; either: a 64-byte answer written at the last byte of the slot lands
; in whatever the arena put above it, and the call reports success.
;---------------------------------------------------------------------
r3_inslot:
        push    eax
        push    ecx
        push    edx
        add     ecx,eax                 ; one past the end
        jc      ris_bad                 ; a length that wraps is not one
        mov     edx,[r3_base]
        add     edx,SLOT_PSP
        cmp     eax,edx
        jb      ris_bad                 ; in the guard page, or below it
        mov     edx,[r3_base]
        add     edx,[r3_size]
        cmp     ecx,edx
        ja      ris_bad                 ; runs off the top of the slot
        pop     edx
        pop     ecx
        pop     eax
        clc
        ret
ris_bad:
        pop     edx
        pop     ecx
        pop     eax
        stc
        ret


;--- dta_ok - the DTA, measured for a search record.  Its own routine
;--- because 4Eh and 4Fh both need it and neither is given a size: 43
;--- bytes is what a find record IS, and where the DTA points was
;--- settled by a 1Ah that happened at some other time and possibly in
;--- some other program.
dta_ok:
        push    eax
        push    ecx
        mov     eax,[dta_ptr]
        mov     ecx,43
        call    cbuf_ok
        pop     ecx                     ; neither pop touches the carry
        pop     eax
        ret

;=====================================================================
; 00h - terminate (treated as 4Ch with code 0)
;=====================================================================
fn00:
        mov     byte ptr [ebp+F_EAX],0
        jmp     fn4C

;=====================================================================
; 01h - console input with echo -> AL.
;
; This and the other CP/M-era console functions go through HANDLES 0
; and 1 rather than straight to the screen and keyboard - that is
; what real DOS does, and it is the whole mechanism of redirection:
; COMMAND points handle 1 at a file and every 02h/09h in every
; program lands there without the program knowing.  A redirected
; stdin that runs out reads as ^Z forever, which is what programs
; historically test for.
;
; AH COMES BACK AS IT WENT IN, here and in 06h, 07h, 08h and 0Ch: only
; AL is the answer, as 6.22 gives it (measured: 0161h, 0662h, 0763h,
; 0864h, 0C0Ah, KC61.TXT round 6).  Until 2026-12-24 AH was std_in's,
; 0 or a scan code (AFTER-REVIEW item 61 KD31).
;=====================================================================
fn01:
        call    con_extin
        jc      f01_eof
        mov     [ebp+F_EAX],al
        call    dos_outt                ; echo follows stdout, so a
        jmp     i21_ok                  ; redirected stdout captures it
f01_eof:
        mov     byte ptr [ebp+F_EAX],1Ah
        jmp     i21_ok

;=====================================================================
; 02h - console output, DL = char -> AL = char
;=====================================================================
fn02:
        call    brk_out1                ; every 64th looks at the keyboard
        mov     al,[ebp+F_EDX]
        call    dos_outt                ; and ^P prints it as well
        mov     [ebp+F_EAX],al
        jmp     i21_ok

;=====================================================================
; 03h / 04h / 05h - the serial port and the printer, a byte at a time.
;
; The three CP/M-era calls that do not go through a handle, and they
; are here because since v0.30 they cost nothing: dev_in and dev_out
; already talk to AUX and PRN, and these are the same two routines with
; the device decided by the function number instead of by a name.
;
; They deliberately do NOT go through the standard handles.  02h writes
; to handle 1 and can be redirected; 05h writes to the printer and
; cannot, which is exactly why a program that means the printer uses
; 05h.
;
; 03h WAITS, as DOS does, and on a machine with no serial port it waits
; for ever - which is authentic and is also why it idles rather than
; spins while it does it.  All three look at the keyboard once before
; they start (stat_check), as MS-DOS's do, so a ^C there breaks; 03h
; does not look again while it waits, and nor does MS-DOS's.
;=====================================================================
fn03:
        call    stat_check
f03_wait:
        mov     edx,DEV_AUX
        call    dev_in
        jnc     f03_have
        call    dos_idle
        jmp     short f03_wait
f03_have:
        mov     [ebp+F_EAX],al
        jmp     i21_ok

fn04:
        call    stat_check
        mov     al,[ebp+F_EDX]
        mov     edx,DEV_AUX
        call    dev_out
        jmp     i21_ok

fn05:
        call    stat_check
        mov     al,[ebp+F_EDX]
        mov     edx,CPN_CHAR            ; LPT1, one character on its own: a
        call    crit_prn                ; status, then the byte (CRITERR.INC)
        jmp     i21_ok

;=====================================================================
; 2Eh / 54h - the verify flag: read every sector back after writing it.
;
; AND IT NOW DOES.  For eleven releases this flag was set, reported and
; acted on by nobody - which was said plainly here rather than hidden,
; but "VERIFY is remembered" and "VERIFY works" are different claims and
; only one of them is what a program setting it is asking for.
;
; The work is dio_verify, in CRITERR.INC, one level below every write in
; the system: the filesystem's sectors go through disk_write and the raw
; ones through 26h, and both consult the flag at the point where the
; sector has just been handed to a driver.  A read-back that disagrees
; is reported as a FAILED WRITE - same status byte, same INT 24h, same
; retry - because that is what it is, and because a caller that hears
; "the write worked" about a sector holding something else has been told
; the one thing verification exists to prevent.
;
; It costs an extra transfer per sector, which is why it is a flag and
; not the behaviour.  DOS made the same trade and so does this.
;=====================================================================
fn2E:
        mov     al,[ebp+F_EAX]
        and     al,1
        mov     [verify_on],al
        jmp     i21_ok

fn54:
        movzx   eax,byte ptr [verify_on]
        mov     [ebp+F_EAX],al
        jmp     i21_ok

;=====================================================================
; 37h - the switch character.  AL = 0 reads it into DL, AL = 2 reads
;       "device availability"; anything else is ignored.
;
; DOS 5 switched this off.  MS-DOS 6.22 answers '/' for 0, FFh for 2
; and nothing for the rest, and AL and the flags come back as they went
; in (measured, 2026-12-04).  It was missing here, and "missing"
; answered AX = 1 with carry - leaving DL as whatever the caller had in
; DX.  The C libraries ask
; this to choose a path separator, so PKZIP 2.04g read the junk as a
; Xenix switch character and wrote "C:/T1.ZIP", and PKUNZIP stopped
; recognising its own -v and showed its usage screen instead.
;=====================================================================
fn37:
        mov     al,[ebp+F_EAX]
        mov     dl,'/'
        or      al,al
        jz      f37_dl
        mov     dl,0FFh
        cmp     al,2
        jne     f37_out
f37_dl:
        mov     [ebp+F_EDX],dl
f37_out:
        ret

;=====================================================================
; 06h - direct console I/O.  DL = FFh reads (ZF set if nothing there),
;       anything else writes DL.  A file as stdin never blocks: there
;       is either a byte or the end, which reads as "nothing there".
;=====================================================================
fn06:
        mov     al,[ebp+F_EDX]
        cmp     al,0FFh
        je      f06_in
        mov     edx,[std_outp]          ; the console takes it as it is,
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE   ; as MS-DOS's RAWOUT
        jz      f06_out                 ; gives it: a TAB to ANSI.SYS is
        cmp     dword ptr [edx+SFT_DEVID],DEV_CON       ; its shape
        jne     f06_out
        call    con_putraw
        jmp     short f06_said
f06_out:
        call    std_out
f06_said:
        mov     [ebp+F_EAX],al
        jmp     i21_ok
f06_in:
        mov     ebx,[std_inp]
        test    dword ptr [ebx+SFT_FLAGS],SFTF_DEVICE
        jz      f06_file
        cmp     dword ptr [ebx+SFT_DEVID],DEV_CON
        jne     f06_other
        cmp     byte ptr [con_pending],0        ; the half of an extended
        jne     f06_pend                        ; key that is still owed
        call    con_kst
        jz      f06_none
        call    con_krd
        or      al,al
        jnz     f06_got
        mov     [con_pending],ah
        jmp     short f06_got
f06_pend:
        movzx   eax,byte ptr [con_pending]
        mov     byte ptr [con_pending],0
f06_got:
        mov     [ebp+F_EAX],al          ; AH the caller's (fn01)
        and     dword ptr [ebp+F_FLAGS],NOT FL_ZF
        jmp     i21_ok
f06_other:                              ; NUL or a serial port: whatever it
        mov     edx,dword ptr [ebx+SFT_DEVID]   ; has, without a wait
        call    dev_in
        jnc     f06_got2
        call    std_isnul               ; NUL: a 00h, ZF clear, as MS-DOS
        jnz     f06_none                ; 6.22's (K3RD.ASM)
        xor     eax,eax
f06_got2:
        mov     [ebp+F_EAX],al
        and     dword ptr [ebp+F_FLAGS],NOT FL_ZF
        jmp     i21_ok
f06_file:
        call    std_in
        jc      f06_none                ; end of file = nothing there
        mov     [ebp+F_EAX],al
        and     dword ptr [ebp+F_FLAGS],NOT FL_ZF
        jmp     i21_ok
f06_none:
        mov     byte ptr [ebp+F_EAX],0
        or      dword ptr [ebp+F_FLAGS],FL_ZF
        jmp     i21_ok

;=====================================================================
; 07h / 08h - console input without echo -> AL
;
; 07h DOES NOT LOOK FOR ^C, and 08h does: that is the whole difference
; between them, and it is how a program reads Ctrl+C as a key rather
; than having DOS act on it.  Both came through here and both broke.
;=====================================================================
fn07:
        mov     byte ptr [sin_raw],1
        call    con_extin
        mov     byte ptr [sin_raw],0
        jmp     short f07_res
fn08:
        call    con_extin
f07_res:
        jnc     f07_have
        mov     al,1Ah                  ; end of file reads as ^Z
f07_have:
        mov     [ebp+F_EAX],al          ; AH the caller's (fn01)
        jmp     i21_ok

;=====================================================================
; con_extin - a character for 01h, 06h, 07h and 08h, with the extended
;             key convention on top of std_in.
;
; A FUNCTION KEY IS TWO CALLS, and until this release it was one.  DOS
; reports a key with no ASCII of its own as a ZERO, and the program
; asks again to be told WHICH - so F1 through 08h is 00h, then 3Bh.
; std_in has always handed back the scan code in AH alongside the zero,
; which is more information than DOS gives and no use at all, because
; the program that wants it is looking in AL on its second call: what
; it got instead was the NEXT KEY, and the one it asked about was gone.
; Every menu that offers a function key was reading a keystroke behind.
;
; So the scan code is parked, in the same one-byte pending slot the raw
; 3Fh path has used since the console got a raw mode - there is exactly
; one console and one program reading it, and DOS held one byte too.
; The pending byte is what 0Bh reports and what 0Ch flushes, because it
; is a keystroke that has been typed and not yet collected.
;=====================================================================
con_extin:
        cmp     byte ptr [con_pending],0
        je      cei_read
        movzx   eax,byte ptr [con_pending]
        mov     byte ptr [con_pending],0
        clc
        ret
cei_read:
        cmp     byte ptr [sin_raw],0    ; 01h and 08h, not 07h: a ^C at
        jne     cei_get                 ; the keyboard, input or not
        call    brk_file                ; from a file
cei_get:
        call    std_in
        jc      cei_end                 ; end of input: nothing to park
        or      al,al
        jnz     cei_out
        mov     [con_pending],ah        ; extended: the scan code follows
        clc
cei_out:
        ret
cei_end:                                ; NUL GIVES A 00h, as MS-DOS 6.22's
        call    std_isnul               ; (KERN3\src\K3RD.ASM): a program
        jnz     cei_eof                 ; reading it is not at an end
        xor     eax,eax
        ret                             ; (CF clear)
cei_eof:
        stc
        ret

;--- std_isnul - ZF set if handle 0 is the NUL device.  Every register
;--- kept.
std_isnul:
        push    edx
        mov     edx,[std_inp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        jz      sisn_no
        cmp     dword ptr [edx+SFT_DEVID],DEV_NUL
        jmp     short sisn_out
sisn_no:
        or      esp,esp                 ; ZF clear
sisn_out:
        pop     edx
        ret

;=====================================================================
; 09h - print the '$'-terminated string at EDX.
;       To the screen a character at a time as always; to a
;       redirected stdout a block write for each run between TABs
;       (a TAB is spaces there too - dos_outt), because file_wchunk
;       writes its cluster through on every call and DIR's output at
;       a cluster write per character would be felt on real iron.
;=====================================================================
fn09:
        mov     esi,[ebp+F_EDX]
        mov     edx,[std_outp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        jz      f09_file
        mov     edx,dword ptr [edx+SFT_DEVID]
        cmp     dl,DEV_CON              ; to a console driver, the string
        jne     f09_lp                  ; as one run (con_wrun)
        cmp     dword ptr [dl_conrow],-1
        je      f09_lp
        mov     edi,esi
f09_dlen:
        cmp     byte ptr [edi],'$'
        je      f09_drun
        inc     edi
        jmp     short f09_dlen
f09_drun:
        mov     ecx,edi
        sub     ecx,esi
        call    con_wrun
        jmp     short f09_done
f09_lp:
        mov     al,[esi]
        cmp     al,'$'
        je      f09_done
        call    brk_out1                ; the keyboard every 64th, as 02h
        call    dos_outt
        inc     esi
        jmp     short f09_lp
f09_file:
        mov     edi,esi
f09_len:
        cmp     byte ptr [edi],'$'
        je      f09_wr
        inc     edi
        jmp     short f09_len
f09_wr:
        mov     ecx,edi
        sub     ecx,esi
        call    brk_out                 ; redirected, and still looked for:
                                        ; the keyboard is not the file
        ; TO A FILE AS TO THE SCREEN: a TAB as spaces and DOS's column
        ; counted (dos_outt), the runs between TABs a write each
f09_frun:
        jecxz   f09_done
        xor     edx,edx
f09_fscan:
        cmp     edx,ecx
        jae     f09_fwr
        cmp     byte ptr [esi+edx],9
        je      f09_fwr
        inc     edx
        jmp     short f09_fscan
f09_fwr:
        or      edx,edx
        jz      f09_ftab
        push    ecx
        mov     ecx,edx
        call    std_write
        call    cwr_count
        pop     ecx
        add     esi,edx
        sub     ecx,edx
        jmp     short f09_frun
f09_ftab:
        mov     al,9
        call    dos_outt
        inc     esi
        dec     ecx
        jmp     short f09_frun
f09_done:
        mov     byte ptr [ebp+F_EAX],'$'
        jmp     i21_ok

;=====================================================================
; 0Ah - buffered line input.  EDX -> max byte, then count byte, then
;       the characters.  CR terminates and is stored but not counted.
;       From a redirected stdin: one line of the file, echoed as MS-DOS
;       6.22 echoes it but not edited (f0A_file) - the CR LF convention
;       is honoured and a bare LF terminates too, so LF-only files still
;       read line by line.
;
; FROM ANOTHER DEVICE - CTTY COM1's terminal, above all - the line is
; typed, and it is edited and echoed as the keyboard's is, the echo
; going to standard output, back down the same line.  That is MS-DOS's
; rule (strin.asm, $STD_CON_STRING_INPUT): one editor, whatever handle
; 0 is.  This used to read every device as a file, and a serial port
; with no byte waiting read as the end of one, so after CTTY COM1 every
; pause in the typing ended the line: each character ran as a command
; of its own, nothing was echoed, and an empty line came back - with a
; prompt sent down the wire for it - as often as the port was asked.
; ^C breaks, and says so on the terminal.
;
; THE TEMPLATE, AS ON MS-DOS 6.22 (measured key by key, KERN3\src\
; K30A.ASM, 2026-12-10).  The buffer as it comes is the template, if its
; count is less than its room and a CR follows the text; the new line is
; built here (f0A_line) and the buffer gets it at Enter, so the caller
; that leaves the buffer alone between calls has the last line back:
;   F1, Right  one character of the template    F2 x  up to the next x
;   F3         the rest of the template          F4 x  skip up to x
;   Del        skip one                          Ins   insert on or off
;   F5         "@", and the line so far is the template; a new line
;   Esc        "\", the line given up, the template kept; a new line
;   F6         a ^Z, shown "^Z"                  F7    a 00h, "^@"
;   BS, DEL, Left  rub out the last one          ^J    a new line, kept
;                                                      out of the buffer
; The new line begins under where the first began, the column DOS
; counted (con_col).  Copies turn insert off; a typed character takes
; the template's place unless inserting.  F2 and F4 look from the
; character after the next one, and do nothing if x is not there.  A
; control code is shown "^A" (14h and 15h as their glyphs); a TAB is
; spaces, and rubbing one out takes back as many as 6.22 does (f0A_tabw).
; A full line rings the bell.  Enter echoes the CR alone.  A LF first on
; a line is dropped (a terminal's CR LF), ^F always, and an extended key
; that is not one of these.  The echo goes through handle 1, cooked, as
; MS-DOS's does (dos_outt) - "DATE > X" has the typing in X.  Until
; 2026-12-10 there was no template, control keys were dropped, and from
; the keyboard the echo went to the screen whatever handle 1 was.
;
; 3Fh FROM CON types its line with the same editor (f0A_edit), into
; DOS's own buffer, from the keyboard and echoed on the screen (f3F_con,
; 2026-12-21).
;=====================================================================
fn0A:
        mov     edi,[ebp+F_EDX]
        mov     eax,edi                 ; 255 characters, a count byte and a
        mov     ecx,257                 ; capacity byte is the most this call
        call    cbuf_ok                 ; can ever touch, so the worst case is
        jc      buf_deny                ; the only one worth measuring
        movzx   ecx,byte ptr [edi]      ; capacity
        or      ecx,ecx
        jz      f0A_done
        dec     ecx                     ; room for the CR
        xor     ebx,ebx                 ; EBX = count so far
        mov     byte ptr [f0A_scr],0    ; the echo through handle 1
        mov     edx,[std_inp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        jz      f0A_file
        ; TYPED: the keyboard, or another device (CTTY COM1's terminal)
        mov     byte ptr [f0A_dev],0
        cmp     dword ptr [edx+SFT_DEVID],DEV_CON
        je      f0A_typed
        mov     byte ptr [f0A_dev],1
f0A_typed:
        call    f0A_edit
f0A_done:
        jmp     i21_ok

;--- f0A_edit - a line typed (at [f0A_dev]) into the buffer at EDI, CL
;--- characters and the CR, the buffer as it comes the template; echoed
;--- through handle 1, or on the screen for 3Fh's line (f0A_scr).
;--- EAX, EBX, ECX, EDX and ESI lost.
f0A_edit:
        mov     [f0A_room],cl
        ; THE TEMPLATE is the buffer as it came: its count and its text,
        ; if the count is less than the room and a CR is where the count
        ; says - else there is none
        movzx   eax,byte ptr [edi+1]
        cmp     al,[edi]
        jae     f0A_notmpl
        cmp     byte ptr [edi+eax+2],13
        je      f0A_tmpl
f0A_notmpl:
        xor     eax,eax
f0A_tmpl:
        mov     [f0A_tlen],al
f0A_new:                                ; a line begins, or begins again
        mov     al,[con_col]
        mov     [f0A_col],al
        mov     byte ptr [f0A_n],0
        mov     byte ptr [f0A_tp],0
        mov     byte ptr [f0A_ins],0
        call    f0A_get
        jc      f0A_eof
        cmp     al,10                   ; a LF first is not part of a line
        jne     f0A_have                ; (a terminal's CR LF, "<")
f0A_key:
        call    f0A_get                 ; -> AX
        jc      f0A_eof
f0A_have:
        or      al,al
        jz      f0A_ext
        cmp     al,6                    ; ^F: nothing, as on MS-DOS
        je      f0A_key
        cmp     al,8
        je      f0A_bs
        cmp     al,7Fh
        je      f0A_bs
        cmp     al,13
        je      f0A_cr
        cmp     al,10
        je      f0A_lf
        cmp     al,1Bh
        je      f0A_kill
f0A_save:                               ; AL into the line, shown
        movzx   edx,byte ptr [f0A_n]
        cmp     dl,[f0A_room]
        jae     f0A_full
        mov     [f0A_line+edx],al
        inc     byte ptr [f0A_n]
        call    f0A_show
        cmp     byte ptr [f0A_ins],0
        jne     f0A_key                 ; inserting: the template stays put
        mov     dl,[f0A_tp]
        cmp     dl,[f0A_tlen]
        jae     f0A_key
        inc     byte ptr [f0A_tp]       ; typing over the template
        jmp     f0A_key
f0A_full:
        mov     al,7                    ; the bell, and the key is lost
        call    f0A_out
        jmp     f0A_key
f0A_ext:                                ; AH = the key's scan code
        mov     esi,OFFSET f0A_keys
f0A_xlp:
        cmp     byte ptr [esi],0
        je      f0A_key                 ; not an editing key: nothing
        cmp     ah,[esi]
        je      f0A_xgo
        add     esi,5
        jmp     short f0A_xlp
f0A_xgo:
        jmp     dword ptr [esi+1]

f0A_f6:
        mov     al,1Ah                  ; F6: a ^Z, typed
        jmp     f0A_save
f0A_f7:
        xor     al,al                   ; F7: a 00h, typed
        jmp     f0A_save
f0A_inskey:
        not     byte ptr [f0A_ins]
        jmp     f0A_key
f0A_skip1:                              ; Del: one of the template passed over
        mov     al,[f0A_tp]
        cmp     al,[f0A_tlen]
        jae     f0A_key
        inc     byte ptr [f0A_tp]
        jmp     f0A_key
f0A_skipto:                             ; F4 x: the template passed over up
        call    f0A_find                ; to the next x
        jc      f0A_key
        add     [f0A_tp],cl
        jmp     f0A_key
f0A_copy1:                              ; F1, Right: one of the template
        mov     ecx,1
        jmp     short f0A_copyn
f0A_copyall:                            ; F3: the rest of the template
        movzx   ecx,byte ptr [f0A_tlen]
        movzx   eax,byte ptr [f0A_tp]
        sub     ecx,eax
        jmp     short f0A_copyn
f0A_copyto:                             ; F2 x: the template up to the next x
        call    f0A_find
        jc      f0A_key
f0A_copyn:                              ; ECX of the template into the line
        mov     byte ptr [f0A_ins],0    ; (any copy ends inserting)
f0A_cplp:
        jecxz   f0A_cpdone
        movzx   edx,byte ptr [f0A_n]
        cmp     dl,[f0A_room]
        jae     f0A_cpdone              ; the line is full
        movzx   eax,byte ptr [f0A_tp]
        cmp     al,[f0A_tlen]
        jae     f0A_cpdone              ; the template is used up
        mov     al,[edi+eax+2]
        mov     [f0A_line+edx],al
        inc     byte ptr [f0A_n]
        inc     byte ptr [f0A_tp]
        call    f0A_show
        dec     ecx
        jmp     short f0A_cplp
f0A_cpdone:
        jmp     f0A_key

f0A_bs:                                 ; BS, DEL, Left: the last one off
        movzx   edx,byte ptr [f0A_n]
        or      edx,edx
        jz      f0A_bsback
        dec     edx
        mov     [f0A_n],dl
        movzx   eax,byte ptr [f0A_line+edx]
        mov     ecx,1                   ; the cells it took: one...
        cmp     al,20h
        jae     f0A_rub
        cmp     al,14h
        je      f0A_rub
        cmp     al,15h
        je      f0A_rub
        inc     ecx                     ; ...two for "^X"...
        cmp     al,9
        jne     f0A_rub
        call    f0A_tabw                ; ...a TAB's spaces
f0A_rub:
        jecxz   f0A_bsback
        mov     al,8
        call    f0A_out
        mov     al,' '
        call    f0A_out
        mov     al,8
        call    f0A_out
        loop    f0A_rub
f0A_bsback:
        cmp     byte ptr [f0A_ins],0    ; and the template one back
        jne     f0A_key
        cmp     byte ptr [f0A_tp],0
        je      f0A_key
        dec     byte ptr [f0A_tp]
        jmp     f0A_key

f0A_lf:                                 ; ^J: a new line on the screen, and
        mov     al,13                   ; nothing in the buffer
        call    f0A_out
        mov     al,10
        call    f0A_out
        jmp     f0A_key

f0A_reedit:                             ; F5: "@", and what is typed is the
        mov     al,'@'                  ; template from here on
        call    f0A_out
        movzx   ecx,byte ptr [f0A_n]
        mov     [f0A_tlen],cl
        jecxz   f0A_putnew
        mov     esi,OFFSET f0A_line
        push    edi
        add     edi,2
        cld
        rep     movsb
        pop     edi
        jmp     short f0A_putnew
f0A_kill:                               ; Esc: "\", and the line given up
        mov     al,'\'
        call    f0A_out
f0A_putnew:                             ; a new line, under where this one
        mov     al,13                   ; began, and the typing again
        call    f0A_out
        mov     al,10
        call    f0A_out
        movzx   ecx,byte ptr [f0A_col]
        jecxz   fpn_go
        mov     al,' '
fpn_lp:
        call    f0A_out
        loop    fpn_lp
fpn_go:
        jmp     f0A_new

f0A_cr:                                 ; Enter: the CR echoed, and the line
        mov     al,13                   ; and its CR the caller's
        call    f0A_out
f0A_eof:                                ; (a device that ended: as typed)
        movzx   ecx,byte ptr [f0A_n]
        mov     [edi+1],cl
        mov     byte ptr [f0A_line+ecx],13
        inc     ecx
        mov     esi,OFFSET f0A_line
        push    edi
        add     edi,2
        cld
        rep     movsb
        pop     edi
        ret

;--- stdin is a file: one line of it, echoed through handle 1 as MS-DOS
;--- 6.22 echoes it - each character as its editor shows it (f0A_show),
;--- a bell for each one past the room, and the CR - but not edited.
;--- The file's end ends the line with no echo.  (6.22 runs its editor
;--- over the file's bytes and waits at the file's end, H57.TXT 17.)
;--- Until 2026-12-23 there was no echo (AFTER-REVIEW item 61 N11).
;--- THE LF AFTER THE CR IS LEFT FOR THE NEXT READ: the CR ends the line
;--- and nothing past it is read, and a LF first on a line is passed
;--- over unshown, as the editor passes over a terminal's.  So a 3Fh or
;--- an 08h after 0Ah reads that LF, as on 6.22 (measured, KC61 P0A).
;--- A BARE LF INSIDE A LINE ENDS IT, which is PM-DOS's own: 6.22 shows
;--- CR LF there and goes on with the same line, and a file of LF-only
;--- lines read with 0Ah would be one line.  That LF is left for the
;--- next read too, so an empty line in such a file is still one line.
;--- Until 2026-12-23 the LF after a CR was read here (AFTER-REVIEW item
;--- 61 Q4).
f0A_file:
        call    brk_check               ; a ^C at the keyboard (brk_file)
        call    std_in
        jc      f0A_feol                ; end of file ends the line
        cmp     al,10
        jne     f0A_fhave               ; a LF first: passed over
f0A_fnext:
        call    std_in
        jc      f0A_feol
f0A_fhave:
        cmp     al,13
        je      f0A_flf
        cmp     al,10
        je      f0A_fbare
        cmp     ebx,ecx
        jae     f0A_ffull
        mov     [edi+ebx+2],al
        inc     ebx
        call    f0A_show
        jmp     short f0A_fnext
f0A_ffull:
        mov     al,7                    ; line full: the bell, and the
        call    f0A_out                 ; character is passed over
        jmp     short f0A_fnext
f0A_fbare:
        mov     edx,[std_inp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        jnz     f0A_flf                 ; a device has no position to rewind
        dec     dword ptr [edx+SFT_POS] ; the LF un-read, for the next read
f0A_flf:
        mov     al,13                   ; the CR, as Enter echoes it
        call    f0A_out
f0A_feol:
        mov     byte ptr [edi+ebx+2],13
        mov     [edi+1],bl
        jmp     i21_ok

;--- f0A_get - the next key typed -> AX: AL the character, or AL = 0 and
;--- AH the scan code of a key that has none.  CF set if the device the
;--- line is typed at has ended (NUL, a printer, a Break key not acted
;--- on: std_in), which ends the line as it stands.
;--- FROM ANOTHER DEVICE A 00h IS LOST, and the byte after it is a key of
;--- its own, as on MS-DOS 6.22 at CTTY COM1's terminal (measured,
;--- KERN3\src\K3CT.ASM, 2026-12-10: "X" 00h 3Dh is "X=") - its AUX
;--- driver keeps a byte looked at ahead in a one-byte buffer where 00h
;--- means empty.  So a terminal has no F-keys, there as here.
f0A_get:
        cmp     byte ptr [f0A_dev],0
        jne     fgt_dev
fgt_con:
        call    dos_conchk              ; ^S and ^P are DOS's here, as ever
        cmp     al,3                    ; ^C breaks line input too
        jne     fgt_ok
        call    ctrl_break
        jmp     short fgt_con
fgt_ok:
        clc
        ret
fgt_dev:
        call    std_in                  ; a ^C at CTTY's terminal is std_in's
        jc      fgt_out                 ; (dev_brk)
        cmp     al,3
        je      fgt_brk
        or      al,al
        jz      fgt_dev                 ; lost, as on 6.22
        clc
fgt_out:
        ret
fgt_brk:
        mov     al,'^'                  ; ctrl_break says it on the screen;
        call    std_out                 ; the one typing it is here
        mov     al,'C'
        call    std_out
        mov     al,13
        call    std_out
        mov     al,10
        call    std_out
        call    ctrl_break
        jmp     short fgt_dev

;--- f0A_show - AL, a character put in the line, shown as MS-DOS 6.22
;--- shows it (measured, KERN3\src\K30A.ASM): from a space up as it is,
;--- a TAB as spaces, 14h and 15h as their glyphs, any other control code
;--- as "^" and its letter - ^A is "^A", F7's 00h "^@".  Through handle
;--- 1, cooked (dos_outt), as all of 0Ah's echo goes, or on the screen
;--- for 3Fh's line (f0A_out).  All registers preserved.
f0A_show:
        cmp     al,20h
        jae     f0A_out
        cmp     al,9
        je      f0A_out
        cmp     al,14h
        je      f0A_out
        cmp     al,15h
        je      f0A_out
        push    eax
        mov     al,'^'
        call    f0A_out
        mov     al,[esp]
        or      al,40h
        call    f0A_out
        pop     eax
        ret

;--- f0A_out - AL, the editor's echo: through handle 1 (dos_outt), or for
;--- 3Fh's line on the screen, whatever handle 1 is (con_echo), as
;--- MS-DOS 6.22's READCON echoes to the console it reads (measured,
;--- CON55.TXT: "C55 o > OUT.TXT" shows the typing, the file is empty).
;--- All registers preserved.
f0A_out:
        cmp     byte ptr [f0A_scr],0
        je      dos_outt
        jmp     con_echo

;--- f0A_tabw - ECX = the cells to rub out for the TAB at f0A_line+EDX
;--- (MS-DOS 6.22, measured: KERN3\src\K30A.ASM, tests 16 and 28-36):
;--- count the characters back to the TAB before it - or back to the
;--- line's start, adding the column the line began in - and one more for
;--- each control code among them (14h and 15h too, which take one cell);
;--- the TAB took 8 less that count modulo 8, 1 to 8.  6.22 counts from
;--- the line, not from where the TAB was drawn.
f0A_tabw:
        push    eax
        push    edx
        xor     ecx,ecx
ftw_lp:
        or      edx,edx
        jz      ftw_start
        dec     edx
        mov     al,[f0A_line+edx]
        cmp     al,9
        je      ftw_have
        inc     ecx
        cmp     al,20h
        jae     ftw_lp
        inc     ecx                     ; a control code: one more
        jmp     short ftw_lp
ftw_start:
        movzx   eax,byte ptr [f0A_col]
        add     ecx,eax
ftw_have:
        and     ecx,7
        neg     ecx
        add     ecx,8
        pop     edx
        pop     eax
        ret

;--- f0A_find - the key typed after F2 or F4, looked for in the template
;--- from the character after the next one on -> ECX = how far ahead of
;--- the template's position it is; CF set if it is not there, or the
;--- key was one with no character (dropped), as on MS-DOS.  EAX, EDX.
f0A_find:
        call    f0A_get
        jc      ffd_no
        or      al,al
        jz      ffd_no
        movzx   edx,byte ptr [f0A_tp]
        movzx   ecx,byte ptr [f0A_tlen]
        sub     ecx,edx                 ; what is left of the template
        cmp     ecx,1
        jbe     ffd_no                  ; nothing after the next one
        dec     ecx
ffd_lp:
        inc     edx
        cmp     [edi+edx+2],al
        je      ffd_yes
        loop    ffd_lp
ffd_no:
        stc
        ret
ffd_yes:
        movzx   ecx,byte ptr [f0A_tp]
        neg     ecx
        add     ecx,edx
        clc
        ret

;=====================================================================
; 0Bh - console status -> AL = FFh if a key is waiting.  A file as
;       stdin always has one waiting - until it does not.
;
; A ^C at the keyboard is acted on first, BREAK ON or OFF, and ^S and
; ^P too, as MS-DOS does (STATCHK): calling 0Bh now and then is the way
; a program that never reads the keyboard lets ^C stop it.  DOSKEY
; asks 0Bh before every key it reads, which is how ^P works at the
; prompt.
;=====================================================================
fn0B:
        call    stat_check
        mov     edx,[std_inp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        jz      f0B_file
        cmp     dword ptr [edx+SFT_DEVID],DEV_CON
        jne     f0B_dev                 ; a port, NUL, a printer: see f0B_dev
        cmp     byte ptr [con_pending],0
        jne     f0B_yes                 ; a scan code owed IS a key waiting
        call    con_kst
        mov     al,0
        jz      f0B_none
f0B_yes:
        mov     al,0FFh
f0B_none:
        mov     [ebp+F_EAX],al
        jmp     i21_ok
        ; A SERIAL PORT IS ASKED, as MS-DOS asks its AUX driver (a read
        ; that leaves the byte where it is): after CTTY COM1 a key at
        ; the terminal is the key waiting, and a program that looks
        ; before it reads - as most that wait for "any key" do - would
        ; otherwise look for ever.  A printer and a loaded driver have
        ; nothing, and never will.  NUL HAS ONE, ALWAYS - a 00h, which
        ; 01h, 06h, 07h and 08h give at once - as MS-DOS 6.22's NUL
        ; (KERN3\src\K3RD.ASM); a program waiting for "any key" after
        ; CTTY NUL went on there, and waited here for ever.
f0B_dev:
        call    std_isnul
        je      f0B_yes
        mov     edx,dword ptr [edx+SFT_DEVID]
        call    aux_stat
        jmp     short f0B_none
f0B_file:
        mov     al,0FFh
        mov     ecx,dword ptr [edx+SFT_POS]
        cmp     ecx,dword ptr [edx+SFT_SIZE]
        jb      f0B_none
        mov     al,0
        jmp     short f0B_none

;=====================================================================
; 0Ch - flush keyboard then invoke AL (01,06,07,08).  A file needs no
;       flushing - and draining it would eat the input.
;=====================================================================
fn0C:
        mov     edx,[std_inp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        jz      f0C_empty
        cmp     dword ptr [edx+SFT_DEVID],DEV_CON
        jne     f0C_empty               ; only the keyboard has a buffer
        mov     byte ptr [con_pending],0        ; including a half-collected
                                                ; extended key
        call    con_kflush              ; and what a console driver owes
f0C_empty:
        mov     al,[ebp+F_EAX]          ; the sub-function
        cmp     al,01h
        je      fn01
        cmp     al,06h
        je      fn06
        cmp     al,07h
        je      fn07
        cmp     al,08h
        je      fn08
        cmp     al,0Ah                  ; and buffered input, which DOS
        je      fn0A                    ; allows here too
        mov     byte ptr [ebp+F_EAX],0
        jmp     i21_ok

;=====================================================================
; 0Dh - DISK RESET, and it is the function that makes lazy writing
;       safe rather than a dead entry in the table.
;
; It used to do nothing and the comment said "nothing cached that
; needs it yet", which stopped being true the moment CACHE.INC
; existed.  DOS has always defined this call as "write out everything
; the system is holding", it is what makes MS-DOS 6.22's SMARTDRV write
; out what it holds (TOOLS\CACHETST's check 4, run against it,
; 2026-12-04), and it is what COMMAND.COM now calls before printing
; every prompt.
; That last part is the whole guarantee: the window in which a write
; exists only in memory is one command long.
;
; dos_commit does both layers in order, the filesystem's caches first
; and the sector cache second, because the first one's flush turns
; into writes that land in the second.
;=====================================================================
fn0D:
        call    dos_commit
        jmp     i21_ok

;=====================================================================
; 0Eh - select drive DL (0 = A:) -> AL = number of logical drives
;=====================================================================
fn0E:
        mov     al,[ebp+F_EDX]
        cmp     al,MAX_DRIVES
        jae     f0E_out                 ; past LASTDRIVE there is nothing to
                                        ; select.  This comment used to read
                                        ; "A: B: C: D:", from when that was
                                        ; what MAX_DRIVES meant - and
                                        ; COMMAND.COM had the four written
                                        ; into it as a number, which is how
                                        ; a CD-ROM at H: became unreachable
                                        ; by typing its own letter
        call    vol_select              ; mounts it if needed
        jc      f0E_out                 ; no volume - default unchanged
        mov     [cur_drive],al          ; a LETTER; it used to be turned
                                        ; back into a BIOS drive here and
                                        ; converted again at every use
f0E_out:
        call    ld_count                ; LASTDRIVE=, as MS-DOS answers it
        mov     [ebp+F_EAX],al
        jmp     i21_ok

;---------------------------------------------------------------------
; ld_count - EAX = how many letters there are now: LASTDRIVE=, and
;            never fewer than the drives (drv_count).  The second
;            matters only while CONFIG.SYS is still being read, when a
;            DEVICE= line can add a drive past a LASTDRIVE= line above
;            it; drv_fixletters makes the two agree once it is done.
;---------------------------------------------------------------------
ld_count:
        push    edx
        mov     eax,[lastdrive_n]
        movzx   edx,byte ptr ds:[drv_count]
        cmp     eax,edx
        jae     ldc_out
        mov     eax,edx
ldc_out:
        pop     edx
        ret

;---------------------------------------------------------------------
; ld_past - AL = a drive counted from 1, as an FCB counts them -> CF
;           set if it is past the letters there are (ld_count).  The
;           FCB calls' test: Q: is no drive at all on a machine
;           without LASTDRIVE=Q or more.  Everything preserved.
;---------------------------------------------------------------------
ld_past:
        push    edx
        push    eax
        movzx   edx,al
        call    ld_count
        cmp     eax,edx                 ; fewer letters than the drive: CF
        pop     eax
        pop     edx
        ret

;=====================================================================
; 19h - get current drive -> AL (0 = A:)
;=====================================================================
fn19:
        mov     al,[cur_drive]
        mov     [ebp+F_EAX],al
        jmp     i21_ok

;=====================================================================
; 1Ah - set DTA from EDX
;=====================================================================
fn1A:
        mov     eax,[ebp+F_EDX]
        mov     [dta_ptr],eax
        jmp     i21_ok

;=====================================================================
; 25h - set interrupt vector AL to the handler at EDX
;=====================================================================
fn25:
        mov     al,[ebp+F_EAX]
        mov     edi,[ebp+F_EDX]
        mov     edx,-1                  ; a kernel address...
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     f25_set
        mov     edx,[r3_depth]          ; ...unless a program is asking, in
f25_set:                                ; whose slot EDX is an offset
        call    set_vec
        jmp     i21_ok

;---------------------------------------------------------------------
; get_vec / set_vec - one place that knows how a vector is stored.
;
;   get_vec:  AL = vector -> EAX = handler address
;   get_vtag: AL = vector -> EDX = whose it is: an EXEC depth, or -1
;   set_vec:  AL = vector,   EDI = handler address, EDX = whose: the
;             EXEC depth whose slot EDI is an offset in, or -1 for a
;             kernel address
;
; 25h and 35h are the API face of these; the PSP save and restore in
; build_psp and 4Ch are the other caller, and it matters that both go
; through the same routines - a PSP that saved a vector read a
; different way from the way 25h writes it would restore rubbish.
;
; THERE ARE TWO KINDS OF HANDLER ADDRESS, and until v0.62 no tag was
; kept to tell them apart: a program's handler was an offset in its
; slot, so below 512K, and every kernel address was above 1MB, so a
; value that could be an offset was one.  A slot that grows past 1MB
; (RING3.INC, slot_grow) ends that - an offset can be any number - so
; the caller says.  25h knows from the caller's CS; the PSP save
; records whose each vector was, and 4Ch hands that back with it.
;
; THE TAG ALSO SAYS WHICH PROGRAM, which the old rule got wrong: 4Ch
; put a restored handler down as the PARENT'S, whoever had hooked it,
; so a shell's INT 23h handler inherited two levels down came back
; tagged as the middle program's - an offset in the wrong slot, run
; there on the next ^C.  The depth recorded at the save is the true one.
;---------------------------------------------------------------------
get_vec:
        push    ecx
        movzx   ecx,al
        mov     eax,[r3vec+ecx*4]       ; the program's own, if it has one
        or      eax,eax
        jnz     gv_out
        mov     eax,ecx
        shl     eax,3
        add     eax,IDT_BASE
        movzx   ecx,word ptr [eax+6]    ; offset 31:16
        shl     ecx,16
        movzx   eax,word ptr [eax]      ; offset 15:0
        or      eax,ecx
gv_out:
        pop     ecx
        ret

get_vtag:
        movzx   edx,al
        cmp     dword ptr [r3vec+edx*4],0
        je      gvt_kernel
        mov     edx,[r3vdep+edx*4]
        ret
gvt_kernel:
        mov     edx,-1
        ret

set_vec:
        push    eax
        or      edx,edx
        jns     sv_r3                   ; a depth: a program's own handler
        call    r3_unhook               ; a kernel address: whatever the
        call    dword ptr ds:[IOS_SETVEC]       ; program had is gone
        pop     eax
        ret
sv_r3:
        call    r3_hook                 ; EDX says whose
        pop     eax
        ret

;=====================================================================
; 2Ah - get date -> CX = year, DH = month, DL = day, AL = weekday
;
; THE WEEKDAY IS COUNTED FROM THE DATE, 0 Sunday, as DOS4SRC dos\time.asm
; counts it: the days since 1980-01-01, a Tuesday, plus 2, mod 7.  Until
; 2026-12-13 AL was always 0, and COMMAND.COM's DATE said every day was a
; Sunday.  MS-DOS 6.22 measured (KDT's WDY probe): every day of 1980 to
; 2099 set with 2Bh comes back from 2Ah with the calendar's weekday;
; 2099-12-31 is a 4, Thursday.  A date the chip holds that is no date at
; all gets 0, as everything did before.
;=====================================================================
fn2A:
        call    clk_date                ; CF: no answer, and 1980-01-01
        mov     [ebp+F_ECX],cx
        mov     [ebp+F_EDX],dx
        mov     bl,2                    ; 1980-01-01 was a Tuesday
        jc      f2A_wday
        call    date_days               ; EAX = days since 1980-01-01
        mov     bl,0
        jc      f2A_wday                ; not a date
        add     eax,2
        xor     edx,edx
        mov     ecx,7
        div     ecx                     ; DL = the weekday
        mov     bl,dl
f2A_wday:
        mov     [ebp+F_EAX],bl
        jmp     i21_ok

;---------------------------------------------------------------------
; clk_date - the date the chip holds -> CX = year, DH = month, DL =
;            day, CF clear; CF set and 1980-01-01 when the BIOS has no
;            answer.  2Ah's, and CLOCK$'s (clk_rec).  EAX is lost; EBX,
;            ESI and EDI are kept.
;---------------------------------------------------------------------
clk_date:
        mov     ah,04h                  ; RTC read date, BCD answers
        call    rtc_call
        jc      cdt_dflt
        movzx   eax,byte ptr ds:[RMR_ECX+1]     ; century
        call    bcd2bin
        imul    ecx,eax,100
        movzx   eax,byte ptr ds:[RMR_ECX]       ; year in century
        call    bcd2bin
        add     ecx,eax                         ; ECX = the year
        movzx   eax,byte ptr ds:[RMR_EDX+1]     ; month
        call    bcd2bin
        mov     dh,al
        movzx   eax,byte ptr ds:[RMR_EDX]       ; day
        call    bcd2bin
        mov     dl,al
        clc
        ret
cdt_dflt:
        mov     cx,1980
        mov     dx,0101h
        stc
        ret

;=====================================================================
; 2Ch - get time -> CH = hour, CL = min, DH = sec, DL = hundredths
;
; THE CLOCK CHIP SAYS WHAT TIME IT IS, AND THE TIMER TICK COUNTS ON
; FROM THERE.  This used to ask the BIOS for the chip's time on every
; call.  The chip has no hundredths, so DL was always 0, and every call
; was a trip to real mode.  A program that asks in a loop - EDIT's held
; scroll arrow, DOSSHELL's, a DOS program waiting for the hundredths to
; change - kept the machine in the BIOS: the arrow moved a line a
; second, a double click counted only when both presses fell in one
; second of the clock, and with a PS/2 mouse the button was not seen
; let go.
;
; So the chip is read once and the tick count at that moment kept
; beside its answer.  The time after that is the answer plus what the
; ticks have counted since: 1,573,040 of them to a day's 8,640,000
; hundredths, which is 108000/19663 hundredths a tick.
;
; THE CHIP IS ASKED AGAIN ONCE A MINUTE, and the count starts over from
; its answer only when the two are more than two seconds apart.  The
; chip's second has no fraction, so the two differ by up to a second at
; the best of times, and a clock put back that much every minute would
; be worse than one left half a second out.  The tick count is the
; BDA's: a program in a box may write anything there, the BIOS's SET
; TIME is one way to, and midnight takes the count back to nothing.
; All of them are a count that stopped making sense, and each is met by
; asking the chip.
;
; A machine whose chip does not answer gets the time the ticks alone
; give, which is the time MS-DOS gives on any machine.
;
; The date (2Ah) and the stamp a file is given (get_dostime) are still
; the chip's own.
;=====================================================================
CLK_AGAIN       EQU     1092            ; ticks between questions: a minute
CLK_SLACK       EQU     200             ; hundredths the two may be apart
CLK_DAY         EQU     8640000         ; hundredths in a day
CLKS_NEW        EQU     0               ; the chip has not been asked yet
CLKS_CHIP       EQU     1               ; counting on from its answer
CLKS_BARE       EQU     2               ; it had none: the ticks alone

fn2C:
        call    clk_time
        mov     [ebp+F_ECX],cx
        mov     [ebp+F_EDX],dx
        jmp     i21_ok

;---------------------------------------------------------------------
; clk_time - the time of day 2Ch answers -> CH = hour, CL = minute,
;            DH = second, DL = hundredths.  2Ch's, and CLOCK$'s
;            (clk_rec).  EAX and EBX are lost; ESI and EDI are kept.
;---------------------------------------------------------------------
clk_time:
        call    clk_now                 ; EAX = hundredths since midnight
        xor     edx,edx
        mov     ecx,100
        div     ecx
        mov     ebx,edx                 ; BL = the hundredths
        xor     edx,edx
        mov     ecx,60
        div     ecx
        mov     bh,dl                   ; BH = the second
        xor     edx,edx
        div     ecx                     ; EAX = the hour, EDX = the minute
        mov     ch,al
        mov     cl,dl
        mov     dx,bx
        ret

;---------------------------------------------------------------------
; clk_now - EAX = hundredths of a second since midnight.
;           EBX, ECX and EDX are destroyed.
;---------------------------------------------------------------------
clk_now:
        call    dword ptr ds:[IOS_TICKS]
        mov     ebx,eax                 ; EBX = the tick count now
        cmp     byte ptr [clk_state],CLKS_NEW
        je      cn_ask
        sub     eax,[clk_asked]         ; ticks since the chip was asked
        jae     cn_since
        add     eax,TICKS_PER_DAY       ; midnight came in between
cn_since:
        cmp     eax,CLK_AGAIN
        jae     cn_ask
        cmp     byte ptr [clk_state],CLKS_BARE
        je      cn_bare
        call    clk_count
        jc      cn_ask
        ret

cn_ask:
        mov     [clk_asked],ebx
        call    clk_chip
        jc      cn_nochip
        add     eax,50                  ; the middle of the chip's second:
        mov     ecx,eax                 ; out by half of one at the most
        cmp     byte ptr [clk_state],CLKS_CHIP
        jne     cn_start
        call    clk_count               ; ECX is kept
        jc      cn_start
        mov     edx,eax                 ; how far apart, either way round
        sub     edx,ecx                 ; and either side of midnight
        jns     cn_apart
        neg     edx
cn_apart:
        cmp     edx,CLK_DAY / 2
        jbe     cn_near
        neg     edx
        add     edx,CLK_DAY
cn_near:
        cmp     edx,CLK_SLACK
        ja      cn_start
        ret                             ; the count stands
cn_start:
        mov     [clk_ticks],ebx
        mov     [clk_hunds],ecx
        mov     byte ptr [clk_state],CLKS_CHIP
        mov     eax,ecx
        ret

cn_nochip:
        mov     byte ptr [clk_state],CLKS_BARE
cn_bare:
        mov     eax,ebx
        cmp     eax,TICKS_PER_DAY
        jb      cn_scale
        xor     eax,eax
cn_scale:
        mov     edx,108000
        mul     edx
        mov     ecx,19663
        div     ecx
        ret

;---------------------------------------------------------------------
; clk_count - EAX = hundredths since midnight, counted on from the
;             chip's last answer.  EBX = the tick count now.
;             CF set if the tick count is not one that follows from the
;             count the answer was taken at: more than a day on, or
;             nowhere.  ECX and EBX are kept, EDX is destroyed.
;---------------------------------------------------------------------
clk_count:
        mov     eax,ebx
        sub     eax,[clk_ticks]
        jae     cc_on
        add     eax,TICKS_PER_DAY       ; midnight came in between
cc_on:
        cmp     eax,TICKS_PER_DAY       ; and the quotient below fits
        jae     cc_lost
        push    ecx
        mov     edx,108000
        mul     edx
        mov     ecx,19663
        div     ecx
        pop     ecx
        add     eax,[clk_hunds]
        cmp     eax,CLK_DAY
        jb      cc_out
        sub     eax,CLK_DAY
cc_out:
        clc
        ret
cc_lost:
        stc
        ret

;---------------------------------------------------------------------
; clk_chip - EAX = the clock chip's time in hundredths since midnight,
;            a whole second.  CF set if the BIOS has no answer, or one
;            that is not a time of day.  EBX is kept.
;---------------------------------------------------------------------
clk_chip:
        mov     ah,02h                  ; RTC read time, BCD answers
        call    rtc_call
        jc      cch_out
        movzx   eax,byte ptr ds:[RMR_ECX+1]     ; hour
        call    bcd2bin
        imul    ecx,eax,60
        movzx   eax,byte ptr ds:[RMR_ECX]       ; minute
        call    bcd2bin
        add     ecx,eax
        imul    ecx,ecx,60
        movzx   eax,byte ptr ds:[RMR_EDX+1]     ; second
        call    bcd2bin
        add     eax,ecx
        imul    eax,eax,100
        cmp     eax,CLK_DAY - 100
        ja      cch_none
        clc
cch_out:
        ret
cch_none:
        stc
        ret

;---------------------------------------------------------------------
; clk_setbios - EAX = hundredths since midnight: 40:6C set to that many
;               ticks and its midnight flag cleared (IOS_CLOCK
;               CKF_SETBIOS), which is what MS-DOS's clock driver does
;               with INT 1Ah/01h whenever the time or the date is set.
;               The count the drivers time by does not move.  2Ch
;               starts from the chip again.  Everything preserved.
;---------------------------------------------------------------------
clk_setbios:
        pushad
        mov     edx,19663               ; 1,573,040 ticks to 8,640,000
        mul     edx                     ; hundredths
        mov     ecx,108000
        div     ecx                     ; EAX = the tick, below a day's
        mov     edx,eax
        mov     al,CKF_SETBIOS
        call    dword ptr ds:[IOS_CLOCK]
        mov     byte ptr [clk_state],CLKS_NEW
        popad
        ret

clk_state   db  CLKS_NEW
clk_asked   dd  0                       ; the tick count when it was asked
clk_ticks   dd  0                       ; ...and when the count started
clk_hunds   dd  0                       ; the hundredths the count started at

;=====================================================================
; 2Bh - set date.  CX = year, DH = month, DL = day.
;       -> AL = 0 accepted, FFh rejected.
;
; The chip is given the date, and 40:6C the time of day 2Ch has: MS-DOS
; writes its clock driver the date and the time together, and the
; driver sets the BIOS's count, midnight flag and all (clk_setbios).
;
; ONLY A DAY THE MONTH HAS IS TAKEN, as DOS4SRC dos\time.asm's DODATE
; takes it: February 29 in a leap year, no April 31.  Until 2026-12-13
; any day 1-31 went to the chip, and February 30 was a date the clock
; then held.  MS-DOS 6.22 measured
; (WDY): the 810 days 1980-2099 that do not exist are refused, AL = FFh,
; and the date stays as it was.
;
; THE DATE GOES TO THE CHIP TWICE.  QEMU's BIOS writes the year, the
; month and the day one at a time (INT 1Ah/05h; traced 2026-12-13: CMOS
; 09h, 08h, 07h, then 0Bh, and never the century), and QEMU's chip makes
; a date of each step: from April 30, February 29 2028 came out as March
; 29 - "February 30" became March 1 when the month was written - and
; from January 31, April 15 as May 15.  MS-DOS 6.22's DATE in the same
; QEMU does the same (measured, 2026-12-13).  At the second write the year
; and the day are already the new ones, so the month and the day make a
; real date at every step.  A chip that holds what it is given (86Box's,
; a real one) holds the same date after either write.  And it is read
; first (rtc_fresh).
;=====================================================================
fn2B:
        mov     cx,[ebp+F_ECX]
        mov     dx,[ebp+F_EDX]
        call    clk_setdate             ; CF: not a date 2Bh takes
f2B_said:                               ; (2Dh's too)
        mov     al,0
        jnc     f2B_al
        mov     al,0FFh
f2B_al:
        mov     [ebp+F_EAX],al
        jmp     i21_ok

;---------------------------------------------------------------------
; clk_setdate - CX = year, DH = month, DL = day: the chip given that
;               date, and 40:6C the time of day 2Ch has (clk_setbios).
;               CF set, and nothing written, if it is not a date 2Bh
;               takes: 1980-2099, a day the month has.  2Bh's, and
;               CLOCK$'s (clk_put).  All registers kept.
;---------------------------------------------------------------------
clk_setdate:
        pushad
        movzx   eax,cx
        cmp     eax,2099
        ja      csd_bad
        call    date_days               ; 1980 on, a day of the month
        jc      csd_bad
        mov     esi,edx                 ; ESI = the month and the day

        ; RMFRAME: INT 1Ah/05h, CH=century CL=year DH=month DL=day, BCD
        movzx   eax,cx
        mov     ecx,100
        xor     edx,edx
        div     ecx                     ; EAX=century, EDX=year-in-century
        call    bin2bcd
        mov     bh,al                   ; century BCD
        mov     eax,edx
        call    bin2bcd
        mov     bl,al                   ; year BCD
        mov     edx,esi
        movzx   eax,dh
        call    bin2bcd
        mov     ch,al                   ; month BCD
        movzx   eax,dl
        call    bin2bcd
        mov     cl,al                   ; day BCD

        call    rtc_fresh
        mov     ah,05h
        call    rtc_put
        mov     ah,05h                  ; twice (above)
        call    rtc_put
        call    clk_now                 ; and the time of day, as 2Ch has it,
        call    clk_setbios             ; written to 40:6C with the date
        popad
        clc
        ret
csd_bad:
        popad
        stc
        ret

;=====================================================================
; 2Dh - set time.  CH = hour, CL = minute, DH = second, DL = hundredths.
;       -> AL = 0 accepted, FFh rejected.
;
; THE CHIP AND THE BIOS'S COUNT BOTH, as MS-DOS sets both.  This used to
; set the chip alone, and 40:6C - which INT 1Ah/00h, a DOS program
; timing itself and every driver's timeouts read - kept the old time
; until the machine restarted.  The count the drivers time by (NDS_TICKS)
; does not move: a wait running across a TIME is not cut short or made
; longer.  A DL over 99 is taken as 0, as it always was here.
;
; Once is enough here: QEMU's BIOS writes the second, the minute and the
; hour (CMOS 00h, 02h, 04h), each one a time of day, and every write
; starts QEMU's second over, so no minute or hour goes by between them
; (measured: 10:59:58 and 11:59:59 set, and 11:00:00 and 12:00:00 three
; and two seconds on).  The chip is read first (rtc_fresh).
;=====================================================================
fn2D:
        mov     cx,[ebp+F_ECX]
        mov     dx,[ebp+F_EDX]
        call    clk_settime             ; CF: not a time of day
        jmp     f2B_said

;---------------------------------------------------------------------
; clk_settime - CH = hour, CL = minute, DH = second, DL = hundredths:
;               the chip given that time, and 40:6C too.  CF set, and
;               nothing written, if it is not a time of day.  2Dh's, and
;               CLOCK$'s (clk_put).  All registers kept.
;---------------------------------------------------------------------
clk_settime:
        pushad
        cmp     ch,23
        ja      cst_bad
        cmp     cl,59
        ja      cst_bad
        cmp     dh,59
        ja      cst_bad
        mov     esi,ecx                 ; ESI = the hour and the minute
        mov     edi,edx                 ; EDI = the second and the hundredths

        movzx   eax,ch
        call    bin2bcd
        mov     bh,al                   ; hours BCD
        movzx   eax,cl
        call    bin2bcd
        mov     bl,al                   ; minutes BCD
        movzx   eax,dh
        call    bin2bcd
        mov     ch,al                   ; seconds BCD
        xor     cl,cl                   ; no DST

        call    rtc_fresh
        mov     ah,03h                  ; INT 1Ah/03h - set RTC time
        call    rtc_put

        ; AND THE BIOS'S COUNT, which is what a DOS program, INT 1Ah/00h
        ; and every driver's timeouts read: the time given, DL's
        ; hundredths with it (MS-DOS's 2Dh takes them too)
        mov     ecx,esi
        mov     edx,edi
        movzx   eax,ch                  ; hours
        imul    eax,eax,60
        movzx   ebx,cl                  ; minutes
        add     eax,ebx
        imul    eax,eax,60
        movzx   ebx,dh                  ; seconds
        add     eax,ebx
        imul    eax,eax,100
        movzx   ebx,dl                  ; hundredths
        cmp     ebx,99
        ja      cst_nohund
        add     eax,ebx
cst_nohund:
        call    clk_setbios             ; and 2Ch starts from the chip again
        popad
        clc
        ret
cst_bad:
        popad
        stc
        ret

;---------------------------------------------------------------------
; rtc_call - INT 1Ah function AH through the real-mode thunk.
;            CF reflects the BIOS carry.
;---------------------------------------------------------------------
rtc_call:
        call    rtc_prep
        mov     al,1Ah
        call    dword ptr ds:[IOS_REALINT]
        test    dword ptr ds:[RMR_FLAGS],FL_CF
        jz      rtc_ok
        stc
        ret
rtc_ok:
        clc
        ret

;---------------------------------------------------------------------
; rtc_put - INT 1Ah function AH with CX = BX and DX = CX at the BIOS:
;           05h's century, year, month and day, 03h's hour, minute,
;           second and daylight flag.  EBX and ECX are kept.
;---------------------------------------------------------------------
rtc_put:
        push    ecx
        push    ebx
        call    rtc_prep
        mov     word ptr ds:[RMR_ECX],bx
        mov     word ptr ds:[RMR_EDX],cx
        mov     al,1Ah
        call    dword ptr ds:[IOS_REALINT]
        pop     ebx
        pop     ecx
        ret

;---------------------------------------------------------------------
; rtc_fresh - the chip read (INT 1Ah/02h) just before 2Bh or 2Dh writes
;             it.  QEMU's chip (11.1) holds each of its fields as it was
;             last READ, and builds its clock again from all of them
;             whenever one is written: a DATE seventy seconds after the
;             chip was last read put the time back seventy seconds
;             (measured 2026-12-13), and a TIME after a midnight the chip
;             was not read across would put the date back a day.  A
;             reading makes every field the present one.  A real chip
;             counts on in every field, and reading it changes nothing.
;             EBX and ECX are kept.
;---------------------------------------------------------------------
rtc_fresh:
        push    ecx
        push    ebx
        mov     ah,02h
        call    rtc_call
        pop     ebx
        pop     ecx
        ret

rtc_prep:                               ; zero RMFRAME, stage caller's AH
        push    eax
        push    ecx
        push    edi
        mov     edi,RMFRAME
        push    eax
        xor     eax,eax
        mov     ecx,RMFRAME_LEN / 4
        rep     stosd
        pop     eax
        mov     byte ptr ds:[RMR_EAX+1],ah
        pop     edi
        pop     ecx
        pop     eax
        ret

bcd2bin:                                ; AL BCD -> EAX binary
        push    ecx
        movzx   ecx,al
        shr     ecx,4
        imul    ecx,10
        and     eax,0Fh
        add     eax,ecx
        pop     ecx
        ret

bin2bcd:                                ; EAX binary (0..99) -> AL BCD
        push    ecx
        push    edx
        xor     edx,edx
        mov     ecx,10
        div     ecx                     ; EAX = tens, EDX = units
        shl     al,4
        or      al,dl
        pop     edx
        pop     ecx
        ret

;---------------------------------------------------------------------
; date_days - CX = year, DH = month, DL = day -> EAX = the days from
;             1980-01-01 to that date, CF clear.  CF set if the year is
;             before 1980 or the month has no such day: February has 29
;             in a leap year - every fourth, but a hundredth only when it
;             is a four-hundredth too - and 28 in any other.  Every other
;             register is kept.
;---------------------------------------------------------------------
date_days:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        movzx   esi,dl                  ; ESI = the day
        movzx   ebx,dh                  ; EBX = the month
        movzx   ecx,cx                  ; ECX = the year
        cmp     ecx,1980
        jb      dd_bad
        dec     ebx                     ; 0-11
        cmp     ebx,12-1
        ja      dd_bad

        call    yr_leap                 ; EDI = 1 in a leap year
        movzx   eax,byte ptr [dd_mlen+ebx]
        cmp     ebx,1
        jne     dd_len
        add     eax,edi                 ; February
dd_len:
        dec     esi                     ; day 1 is 0; day 0 is past the end
        cmp     esi,eax
        jae     dd_bad

        ; the years before this one, from year 1: 365 days each and a
        ; leap day every fourth, less the hundredths that are not
        ; four-hundredths; less the same for 1979
        dec     ecx                     ; ECX = the years before
        mov     eax,ecx
        xor     edx,edx
        div     dword ptr [dd_hundred]  ; EAX = their hundredths
        mov     edx,eax
        shr     edx,2                   ; their four-hundredths
        sub     edx,eax
        mov     eax,ecx
        shr     eax,2                   ; their fourths
        add     edx,eax                 ; EDX = their leap days
        imul    eax,ecx,365
        add     eax,edx
        sub     eax,1979*365 + 1979/4 - 1979/100 + 1979/400
        movzx   edx,word ptr [dd_mbefore+ebx*2]
        add     eax,edx                 ; + the months before
        cmp     ebx,2
        jb      dd_days
        add     eax,edi                 ; + February 29, past February
dd_days:
        add     eax,esi                 ; + the days before in the month
        clc
        jmp     short dd_out
dd_bad:
        stc
dd_out:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;--- yr_leap - ECX = a year -> EDI = 1 if it is a leap year (every
;--- fourth, but a hundredth only when it is a four-hundredth too), 0 if
;--- not.  Every other register is kept.
yr_leap:
        push    eax
        push    edx
        xor     edi,edi
        test    cl,3
        jnz     yl_out                  ; not a fourth year
        mov     eax,ecx
        xor     edx,edx
        div     dword ptr [dd_hundred]  ; EAX = the century, EDX = the rest
        or      edx,edx
        jnz     yl_leap                 ; a fourth year, not a hundredth
        test    al,3
        jnz     yl_out                  ; a hundredth, not a four-hundredth
yl_leap:
        inc     edi
yl_out:
        pop     edx
        pop     eax
        ret

;--- days_date - EAX = days from 1980-01-01 -> CX = year, DH = month,
;--- DL = day: date_days the other way, for CLOCK$ (clk_put).  Every
;--- other register is kept.
days_date:
        push    eax
        push    ebx
        push    esi
        push    edi
        mov     ecx,1980
ddt_year:
        call    yr_leap                 ; EDI = 1 in a leap year
        lea     esi,[edi+365]           ; ESI = the year's days
        cmp     eax,esi
        jb      ddt_inyear
        sub     eax,esi
        inc     ecx
        jmp     short ddt_year
ddt_inyear:
        xor     ebx,ebx                 ; EBX = the month, 0-11
ddt_month:
        movzx   esi,byte ptr [dd_mlen+ebx]
        cmp     ebx,1
        jne     ddt_mlen
        add     esi,edi                 ; February
ddt_mlen:
        cmp     eax,esi
        jb      ddt_inmonth             ; (a year's days end in December)
        sub     eax,esi
        inc     ebx
        jmp     short ddt_month
ddt_inmonth:
        mov     dh,bl
        inc     dh                      ; the month, 1-12
        mov     dl,al
        inc     dl                      ; the day, 1-31
        pop     edi
        pop     esi
        pop     ebx
        pop     eax
        ret

;---------------------------------------------------------------------
; clk_rec - what a read of CLOCK$ gives, at clk_buf: the days since
;           1980-01-01 (a word), the minute, the hour, the hundredths
;           and the second, a byte each - MS-DOS's CLOCK$ record
;           (measured on 6.22: DEV47.TXT 2.4) - out of the date and the
;           time 2Ah and 2Ch answer.  A date the chip holds that is no
;           date is day 0.  All registers kept.
;
; clk_put - ESI -> six bytes in that form: the clock set to them, the
;           date as 2Bh sets it and then the time as 2Dh does.  CF set,
;           and nothing set, if they are not a date 2Bh takes (to
;           2099-12-31) and a time of day 2Dh takes.  All registers
;           kept.
;
; CLOCK$ WAS NOT HERE UNTIL 2026-12-21 (AFTER-REVIEW item 49 D4): its
; name was a file's, 3Dh said 2, and a program that reads or sets the
; clock through it could not.  MS-DOS 6.22 opens it, and its 4400h says
; 80C8h.  Read and set through the same chip and the same tick count as
; 2Ah-2Dh, the two ways agree.
;---------------------------------------------------------------------
clk_rec:
        pushad
        call    clk_date                ; CX, DH, DL; 1980-01-01 if none
        call    date_days               ; -> EAX
        jnc     crc_day
        xor     eax,eax                 ; not a date: day 0
crc_day:
        mov     word ptr [clk_buf],ax
        call    clk_time                ; CH, CL, DH, DL
        mov     byte ptr [clk_buf+2],cl         ; the minute
        mov     byte ptr [clk_buf+3],ch         ; the hour
        mov     byte ptr [clk_buf+4],dl         ; the hundredths
        mov     byte ptr [clk_buf+5],dh         ; the second
        popad
        ret

clk_put:
        pushad
        cmp     byte ptr [esi+3],23     ; the time is looked at before the
        ja      cpt_bad                 ; date is set: all of it or none
        cmp     byte ptr [esi+2],59
        ja      cpt_bad
        cmp     byte ptr [esi+5],59
        ja      cpt_bad
        movzx   eax,word ptr [esi]
        call    days_date               ; -> CX, DH, DL
        call    clk_setdate             ; CF: past 2099
        jc      cpt_bad
        mov     ch,[esi+3]              ; the hour
        mov     cl,[esi+2]              ; the minute
        mov     dh,[esi+5]              ; the second
        mov     dl,[esi+4]              ; the hundredths (past 99: 0, as 2Dh)
        call    clk_settime
        popad
        clc
        ret
cpt_bad:
        popad
        stc
        ret

clk_buf     db  6 dup (0)               ; clk_rec's record

dd_hundred  dd  100
dd_mlen     db  31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
dd_mbefore  dw  0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334

;---------------------------------------------------------------------
; get_dosdate / get_dostime - current RTC reading, DOS-packed.
;   get_dosdate -> AX = (year-1980)<<9 | month<<5 | day
;   get_dostime -> AX = hour<<11 | minute<<5 | second/2
; Fall back to fixed values if the RTC is unreadable.
;---------------------------------------------------------------------
get_dosdate:
        push    ebx
        push    ecx
        push    edx
        mov     ah,04h
        call    rtc_call
        jc      gdd_dflt
        movzx   eax,byte ptr ds:[RMR_ECX+1]     ; century
        call    bcd2bin
        imul    eax,100
        mov     ebx,eax
        movzx   eax,byte ptr ds:[RMR_ECX]       ; year
        call    bcd2bin
        add     ebx,eax                         ; EBX = full year
        sub     ebx,1980
        jb      gdd_dflt
        shl     ebx,9
        movzx   eax,byte ptr ds:[RMR_EDX+1]     ; month
        call    bcd2bin
        shl     eax,5
        or      ebx,eax
        movzx   eax,byte ptr ds:[RMR_EDX]       ; day
        call    bcd2bin
        or      eax,ebx
        jmp     short gdd_out
gdd_dflt:
        mov     eax,((2026-1980) SHL 9) OR (1 SHL 5) OR 1
gdd_out:
        pop     edx
        pop     ecx
        pop     ebx
        ret

get_dostime:
        push    ebx
        push    ecx
        push    edx
        mov     ah,02h
        call    rtc_call
        jc      gdt_dflt
        movzx   eax,byte ptr ds:[RMR_ECX+1]     ; hours
        call    bcd2bin
        shl     eax,11
        mov     ebx,eax
        movzx   eax,byte ptr ds:[RMR_ECX]       ; minutes
        call    bcd2bin
        shl     eax,5
        or      ebx,eax
        movzx   eax,byte ptr ds:[RMR_EDX+1]     ; seconds
        call    bcd2bin
        shr     eax,1
        or      eax,ebx
        jmp     short gdt_out
gdt_dflt:
        xor     eax,eax
gdt_out:
        pop     edx
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; 2Fh - get DTA -> EBX
;=====================================================================
fn2F:
        mov     eax,[dta_ptr]
        call    i21_toprog              ; back into the caller's own terms
        mov     [ebp+F_EBX],eax
        jmp     i21_ok

;---------------------------------------------------------------------
; i21_toprog - EAX = a flat address the kernel holds.  If the caller is
;              a native ring-3 program, hand back the offset it knows
;              that address by instead.
;
; The three calls that ANSWER with an address rather than being given
; one all need this: 2Fh the DTA, 51h and 62h the PSP.  The pointer
; translation on the way in is a table, because which register holds a
; pointer differs per function; on the way out there is no table to
; consult, because a function that answers with an address says so in
; its own definition.
;
; NOT everything that answers with an address goes through here, and
; the two that do not are deliberate.  34h hands out the address of the
; InDOS flag, which lives in the BIOS data area for the benefit of
; real-mode TSRs and is not in any program's slot; 52h hands out the
; list of lists.  Both are honest about being unreachable, in the one
; way that matters - a program that follows either lands in its own
; guard page and is told so - and the alternative is inventing a copy
; inside the slot for a caller that has no business with either.
;---------------------------------------------------------------------
i21_toprog:
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     itp_out
        push    eax
        call    r3_off
        jnc     itp_ok
        pop     eax
        ret
itp_ok:
        add     esp,4
itp_out:
        ret

;=====================================================================
; 30h - get version -> AL = major, AH = minor: PM-DOS's own, 0.x
;                      BH = 03h, the OEM number: PM-DOS
;                      BL:CX = 24-bit user serial number, zero
;
; THE REAL VERSION AFTER v0.68.  It was 5.00 until v0.31 and 6.22 up to
; v0.68, a target rather than a fact; PMDOS.INC has why it changed, and
; why a DOS program is lied to by default anyway.
;
; EXCEPT TO A DOS PROGRAM THAT SETVER NAMES, or that its "*" entry
; covers, which is told the version SETVER's table gives - read out of
; its PSP, where vdm_psp put it at load (sv_caller, VDM.INC).  3306h is
; not lied to.
;
; The OEM byte is the only place identity is asserted at all: this is
; how software asks who made the DOS it is running on, which is
; precisely why the kernel files did not need IBM's names.
;
; 03h because the numbers in circulation (Ralf Brown's list) leave it
; open - 00h IBM, 01h Compaq, 02h MS packaged, 04h AT&T, 05h Zenith,
; 06h HP - and picking one's own is what every clone did: DR-DOS took
; EEh, FreeDOS FDh, PTS-DOS 66h, RxDOS 5Eh.  These were never
; centrally administered, so "unassigned" means "unclaimed in the
; published list" rather than guaranteed unique.
;
; There is no OEM *string* in this call, or anywhere else in the DOS
; API - just this byte and the serial.  The one OEM string a DOS
; system carries is the 8-byte OEM name in a FAT boot sector, and
; ours said 'PM-DOS  ' until MS-DOS 6.22 was found not to trust the
; BPB under it; it says MSDOS5.0 now, as FORMAT's does (BOOTHD.ASM).
;=====================================================================
PMDOS_OEM       EQU     03h

fn30:
        mov     al,byte ptr [ebp+F_EAX]
        call    sv_caller                       ; DX = the version, or SETVER's
        mov     word ptr [ebp+F_EAX],dx
        mov     dword ptr [ebp+F_EBX],PMDOS_OEM * 256   ; BH = OEM, BL = serial hi
        cmp     al,1
        jne     f30_oem
        ; AL=1 asks for the version FLAG in BH instead of the OEM: 08h
        ; for a DOS in ROM, 10h for one in the HMA.  Neither is true of
        ; a kernel in extended memory, and DOSMGR reads the OEM byte
        ; here as "in ROM" if it is given one.
        mov     dword ptr [ebp+F_EBX],0
f30_oem:
        mov     dword ptr [ebp+F_ECX],0                 ; serial lo
        jmp     i21_ok

;=====================================================================
; 33h - the odds and ends DOS filed under one function.
;
;   AL=00h  get Ctrl-Break checking -> DL (0 off, 1 on)
;   AL=01h  set it from DL
;   AL=02h  set it from DL, and DL = what it was (MS-DOS's scct_3)
;   AL=05h  get the boot drive      -> DL (1 = A:)
;   AL=06h  get the TRUE version    -> BL = major, BH = minor,
;                                      DL = revision, DH = flags
;
; 06h IS NOT LIED TO: PM-DOS's own version to every caller, the one VER
; shows, while 30h tells a DOS program 6.22 (sv_caller, VDM.INC).  That
; is how a program tells PM-DOS from MS-DOS 6.22 (PMDOS.INC; SETVER's
; help says so too).  F100h gives the same to everybody.  MS-DOS 6.22
; answers 1606h (measured, KC61 QX); telling DOS programs 6.22 here is
; held for Charlie (AFTER-REVIEW item 61 KQ10).  Before v0.68 it was
; 6.22 for everybody (PMDOS.INC).
;
; DH's flags say DOS is neither in ROM (08h) nor in the HMA (10h), both
; of which are true: it is in extended memory, which the flags have no
; way of saying.
;
; 00h AND 05h ANSWER IN DL ALONE, and DH is the caller's, as MS-DOS 6.22
; leaves it (measured, KC61 QX: DX 3333h in, 3300h and 3303h out).
; Both set the whole of DX until 2026-12-23 (item 61 KQ10).
;=====================================================================
fn33:
        mov     al,[ebp+F_EAX]
        or      al,al
        jz      f33_getbrk
        cmp     al,1
        je      f33_setbrk
        cmp     al,2
        je      f33_xchgbrk
        cmp     al,5
        je      f33_boot
        cmp     al,6
        je      f33_ver
        jmp     i21_unsup

f33_getbrk:
        mov     al,byte ptr [break_flag]
        mov     byte ptr [ebp+F_EDX],al ; DL; DH as it came
        jmp     i21_ok
f33_setbrk:
        mov     al,[ebp+F_EDX]
        and     al,1
        mov     byte ptr [break_flag],al
        jmp     i21_ok
f33_xchgbrk:
        mov     al,[ebp+F_EDX]
        and     al,1
        xchg    al,byte ptr [break_flag]
        mov     [ebp+F_EDX],al
        jmp     i21_ok
f33_boot:
        mov     al,[boot_vol]           ; boot_find's, which knows a CD
        inc     al                      ; 1 = A:, as this call reports it
        mov     byte ptr [ebp+F_EDX],al ; DL; DH as it came
        jmp     i21_ok
f33_ver:
        mov     dword ptr [ebp+F_EBX],DOSVER_MINOR * 256 + DOSVER_MAJOR
        mov     dword ptr [ebp+F_EDX],0 ; revision 0, and no ROM/HMA flags
        jmp     i21_ok

;=====================================================================
; 35h - get interrupt vector AL -> EBX (flat handler address)
;=====================================================================
fn35:
        mov     al,[ebp+F_EAX]
        call    get_vec
        mov     [ebp+F_EBX],eax
        jmp     i21_ok

;=====================================================================
; 36h - get free disk space.  DL = drive (0 = default, 1 = A:).
;       -> AX = sectors/cluster, BX = free clusters,
;          CX = bytes/sector,    DX = total clusters
;=====================================================================
fn36:
        call    f73_dldrv               ; the caller's DL: 0 = default, 1 = A:
        jc      f36_bad
        cmp     byte ptr [vol_fs],FS_NET
        je      net_info                ; a share has no BPB to read
        call    vol_lgeom               ; the BPB's sector, not ours
        mov     [ebp+F_EAX],ax
        mov     [ebp+F_ECX],cx

        ; DOS returns these in 16-bit registers; huge volumes saturate
        mov     eax,[fat_totclus]
        cmp     eax,0FFFFh
        jbe     f36_tot_ok
        mov     eax,0FFFFh
f36_tot_ok:
        mov     [ebp+F_EDX],ax

        call    fat_freecount
        mov     ebx,eax
        cmp     ebx,0FFFFh
        jbe     f36_free_ok
        mov     ebx,0FFFFh
f36_free_ok:
        mov     [ebp+F_EBX],bx
        jmp     i21_ok
f36_bad:
        mov     word ptr [ebp+F_EAX],0FFFFh     ; DOS: AX=FFFF = bad drive,
        mov     ax,ERR_BADDRIVE                 ; and 59h says 15, as MS-DOS
        call    err_notecr                      ; 6.22's does (KERN3.TXT, it
        jmp     i21_ok                          ; said the error before)

;=====================================================================
; 3Ch - create/truncate file.  EDX -> path, CX = attributes.
;       -> AX = handle (open for write)
;
; 5Bh - create NEW file, same arguments, but fail with "file exists"
;       rather than truncating one that is already there.
;
; The two are one routine and one flag, which is how they differ in
; real DOS too.  5Bh matters far more than its size suggests: it is
; the only way to ask the file system "make this file, but not if it
; would destroy something", and without it a program that wants that
; guarantee has to test with 3Dh and then create - which is a race on
; a real DOS and, more to the point, is what an archiver's "do not
; overwrite" option is built on.  A 5Bh that answers "invalid
; function" sends every one of those programs down a fallback path
; that calls 3Ch, and the file is gone.
;=====================================================================
fn3C:
        mov     byte ptr [create_new],0
        jmp     short f3C_go

fn5B:
        mov     byte ptr [create_new],1
f3C_go:
        mov     dword ptr [open_share],OM_COMPAT OR OM_RDWR
f3C_go2:                                ; 716C, which set open_share itself
        call    sft_room                ; a table entry first, on a share
        jc      i21_fail                ; too: 4 (sft_room)
        mov     esi,[ebp+F_EDX]
        cmp     byte ptr [esi],0        ; "" is 2 on a share too
        je      f3D_noname
        call    net_drive_file          ; a net create goes to the redirector
        jnc     net_create              ; (AL = the net drive)
        mov     esi,[ebp+F_EDX]
        mov     ecx,[ebp+F_ECX]         ; requested attributes
        call    create_core
        jc      f3C_err
        mov     [ebp+F_EAX],ax
        call    loc_nsopen              ; 59h's locus without SHARE
        jmp     i21_ok
f3C_err:
        jmp     i21_fail

;---------------------------------------------------------------------
; create_core - make a file (or open a device for writing).
;
;   ESI -> ASCIIZ path, ECX = attributes, [create_new] = must not exist
;   -> AX = handle and ESI -> its table entry, or CF with AX = error.
;
; The other half of the open_core split, and for the same reason: the
; FCB API's 16h is this call with the path spelled differently.
;
; A FULL TABLE IS 4 BEFORE ANYTHING ELSE, the file as it was (sft_room):
; fcb_createx makes room and asks again.
;---------------------------------------------------------------------
create_core:
        call    sft_room
        jnc     cc_room
        ret                             ; AX = 4
cc_room:
        mov     [cr_attr],ecx
        push    esi
        call    dev_find                ; a device is a fine create target -
        jc      f3C_file                ; "> NUL" is a create, and so is
        call    dev_where               ; "> PRN" - in a directory that is
        jc      oc_devnodir             ; there (dev_where)
        pop     ecx
        mov     edx,eax
        call    sft_new
        jc      f3C_full
        mov     ecx,2                   ; reading and writing, as the
        call    sft_devopen             ; file's below
        clc
        ret

f3C_file:
        pop     esi
        cmp     byte ptr [esi],0        ; "" names nothing: 2
        je      f3C_noname
        call    oc_lastwild             ; and so does a wildcard, wherever
        jc      f3C_noname              ; it is (oc_lastwild)
        call    resolve_parent
        jc      oc_nopath               ; a directory on the way, the drive
        call    rp_newname              ; one name, no wildcard, and none of
        jc      oc_notplain             ; " : < > | or a control character,
                                        ; nor + , ; = [ ] from a DOS program
                                        ; (2, as a wildcard) - or the root,
                                        ; or it ends in "\"

        call    fat_srchname
        jc      f3C_new
        test    byte ptr [esi+DE_ATTR],ATTR_DIR
        jnz     f3C_deny                ; a directory wears that name
        cmp     byte ptr [create_new],0
        jne     f3C_exists              ; 5Bh: that is the whole point
        test    byte ptr [esi+DE_ATTR],ATTR_READONLY
        jnz     f3C_deny                ; DOS will not truncate a read-only
                                        ; file either (mknode.asm)

        ; SHARE, before the file is truncated: a create is an open in
        ; compatibility mode for reading and writing, and somebody
        ; holding the file in a deny mode is about to lose it.
        mov     al,byte ptr [open_share]
        mov     dl,[esi+DE_ATTR]
        call    share_check
        jc      f3C_share

        ; exists: truncate in place - unless it is a drive letter.
        ; See the note at 41h: freeing the chain of a mounted image
        ; gives its clusters away while the volume goes on using them.
        push    eax
        push    ebx
        call    de_getclus
        mov     ebx,eax
        mov     al,[cur_vol]
        call    img_locked
        pop     ebx
        pop     eax
        jc      f3C_deny

        call    de_getclus
        call    fat_freechain
        xor     eax,eax
        call    de_setclus
        mov     dword ptr [esi+DE_SIZE],0
        jmp     short f3C_stamp

f3C_new:
        call    dir_newslot             ; a long name gets its ~N alias and a chain
        jc      f3C_cant
f3C_fill:
        push    ebx
        push    esi
        mov     edi,esi                 ; blank the whole 32-byte entry
        xor     eax,eax
        mov     ecx,8
        rep     stosd
        pop     esi
        mov     edi,esi                 ; write the name in
        push    esi
        mov     ecx,11
        push    edi
        mov     esi,OFFSET name_buf
        rep     movsb
        pop     edi
        pop     esi
        pop     ebx

f3C_stamp:
        mov     al,byte ptr [cr_attr]   ; requested attributes
        and     al,27h                  ; RHS + archive only
        or      al,ATTR_ARCHIVE
        mov     [esi+DE_ATTR],al
        call    get_dostime
        mov     [esi+DE_TIME],ax
        call    get_dosdate
        mov     [esi+DE_DATE],ax
        mov     eax,[esi+DE_TIME]       ; the same stamp into the handle,
        mov     [open_stamp],eax        ; so a 57h get straight after a
                                        ; create answers with it
        call    fat_dirupdate
        jc      f3C_deny
        call    fat_flush
        jc      f3C_deny

        mov     edi,ebx                 ; directory index
        call    sft_new                 ; ESI = fresh SFT entry
        jc      f3C_full
        mov     dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        ; READING AND WRITING, as MS-DOS's $CREAT opens what it makes
        ; (DOS4SRC dos\create.asm, open_for_both): 3Fh through 3Ch's
        ; handle reads, as on 6.22, now that 3Fh refuses a handle opened
        ; for writing only (fn3F).  6Ch sets the mode it was asked for.
        mov     dword ptr [esi+SFT_MODE],2
        mov     dword ptr [esi+SFT_CLUSTER],0
        mov     dword ptr [esi+SFT_CURCLUS],0
        mov     dword ptr [esi+SFT_SIZE],0
        mov     dword ptr [esi+SFT_POS],0
        ; ECX, NOT EAX.  AX is the handle sft_new just returned and it
        ; is not stored into the frame until four lines below this one;
        ; loading the stamp through EAX made every 3Ch hand back the
        ; file's packed time and date as its handle, with the carry
        ; flag clear to say it had worked.
        mov     ecx,[open_stamp]
        mov     [esi+SFT_TIME],ecx
        mov     [esi+SFT_DIRENT],edi
        mov     dword ptr [esi+SFT_HANDLE],0
        call    sft_setdir              ; remember which directory
        call    sft_setname             ; ...and the name the entry has
        clc
        ret

;---------------------------------------------------------------------
; sft_setname - ESI = an SFT entry just opened on a file, the file's
;               directory still the context: the 8.3 name in its entry,
;               as dir_seek answers it, into SFT_NAME - what sc_body
;               compares before it writes the entry back.  Asked of
;               dir_seek and not copied out of the entry the open had,
;               so that the name is the one the close will be shown: an
;               exFAT file's is made up afresh from its set at each look
;               (xv_synth), and a new one's is not made until the set is
;               written.  Not known (0) if the entry will not read.
;               Preserves all.
;---------------------------------------------------------------------
sft_setname:
        pushad
        mov     edi,esi
        mov     ebx,[edi+SFT_DIRENT]
        call    dir_seek                ; -> ESI, the entry
        jc      ssn_out
        add     edi,SFT_NAME
        mov     ecx,11
        cld
        rep     movsb
ssn_out:
        popad
        ret

;---------------------------------------------------------------------
; sft_setdir - record the current directory context AND the loaded
;              volume in the SFT entry at ESI, so later reads, writes
;              and the close can find their way back to both.
;---------------------------------------------------------------------
sft_setdir:
        push    eax
        mov     eax,[dc_start]
        mov     [esi+SFT_DIRSTART],eax
        and     dword ptr [esi+SFT_FLAGS],NOT SFTF_DIRROOT
        cmp     byte ptr [dc_isroot],0
        je      ssd_out
        or      dword ptr [esi+SFT_FLAGS],SFTF_DIRROOT
ssd_out:
        mov     al,[cur_vol]            ; which VOLUME this handle is on;
        movzx   eax,al                  ; two of them can share a disk
        mov     [esi+SFT_DRIVE],eax
        pop     eax
        ret

;---------------------------------------------------------------------
; sft_seldrv - load the volume the SFT entry at ESI lives on.
;              CF if that volume is gone.  Preserves registers.
;
; OR IF THE ENTRY WENT WITH IT.  vol_select's media check closes every
; file on a disk that has been swapped (sft_dropdrv) and then mounts
; the new one, so the call can succeed with this very entry closed
; underneath its caller - and the caller would go on to read or write
; the new disk along the old file's clusters.
;---------------------------------------------------------------------
sft_seldrv:
        push    eax
        mov     eax,[esi+SFT_DRIVE]
        call    vol_select
        jc      ssv_out
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jnz     ssv_out                 ; CF clear from the TEST
        stc
ssv_out:
        pop     eax                     ; flags survive the pop
        ret

f3C_deny:
        mov     ax,ERR_ACCESS
        stc
        ret
; NO ROOM IN THE DIRECTORY - a full root, a directory that cannot grow
; on a full disk: 82, which the call answers as 5 (i21_fail) and an
; FCB's 16h as FFh (fcb_fail), as MS-DOS's MakeNode says it (DOS4SRC
; dos\create.asm, CRTERRTAB "error 2", error_cannot_make; MS-DOS 6.22
; measured, 82 at 01/04/02: LOC6.TXT 16 A3).  This said 5 at 03/03.
f3C_cant:
        mov     ax,ERR_CANTMAKE
        stc
        ret
f3C_full:
        mov     ax,ERR_NOHANDLES
        stc
        ret
f3C_exists:
        mov     ax,ERR_EXISTS
        stc
        ret
f3C_share:                              ; AX = ERR_SHARING, INT 24h done
        stc
        ret
f3C_noname:
        mov     ax,ERR_NOFILE
        stc
        ret

;---------------------------------------------------------------------
; oc_nopath, oc_notplain - CF, and AX as MS-DOS 6.22 answers an open or
; a create (3Dh, 3Ch, 5Bh, 5Ah, 6Ch) whose path is not one name in a
; directory that is there: a directory on the way that is not there or
; is a file, or a drive that is not, 3 (oc_nopath, after resolve_parent);
; after rp_plain, a wildcard 2, the root 5, a name that ends in "\" 3
; (oc_notplain).  A directory of the name is 5, where each finds it.
; DOS4SRC dos\open.asm and TransPath, and the real thing run beside
; this (OPENCR, NOTES 2026-12-01).  These said 2 for an open and 5 for
; a create whatever was wrong, and 6Ch 15 for a drive.
;---------------------------------------------------------------------
oc_nopath:
        mov     ax,ERR_NOPATH
        stc
        ret

;---------------------------------------------------------------------
; oc_lastwild - ESI -> an ASCIIZ path: CF if its last name holds a '*' or
;               a '?'.  Registers kept.
;
; AN OPEN OR A CREATE OF A WILDCARD IS 2 WHATEVER THE PATH BEFORE IT:
; MS-DOS 6.22 answers 3Dh, 3Ch and 6Ch of C:\DEV\*.*, C:\NOSUCH\*.* and
; C:\K3D\DEV\*.* with 2 as it does C:\K3D\*.* (measured, KERN3\src\
; K3W.ASM -dWILD, 2026-12-09; Windows 98 too, for C:\DEV\*.*), where
; this said 3 for a directory that is not there.  A device's name with
; a wildcard extension - C:\DEV\NUL.* - is still the device (dev_find
; comes first), as on 6.22.
;---------------------------------------------------------------------
oc_lastwild:
        push    eax
        push    esi
        xor     ah,ah                   ; AH = 1: a wildcard in this name
olw_lp:
        lodsb
        or      al,al
        jz      olw_end
        cmp     al,'\'
        je      olw_name
        cmp     al,'/'
        je      olw_name
        cmp     al,':'
        je      olw_name
        cmp     al,'*'
        je      olw_wild
        cmp     al,'?'
        jne     olw_lp
olw_wild:
        mov     ah,1
        jmp     short olw_lp
olw_name:
        xor     ah,ah
        jmp     short olw_lp
olw_end:
        shr     ah,1                    ; CF = the last name's
        pop     esi
        pop     eax
        ret
oc_notplain:
        mov     ax,ERR_NOFILE           ; a wildcard
        cmp     byte ptr [rp_noname],0
        je      ocn_out
        mov     ax,ERR_ACCESS           ; the root itself
        cmp     dword ptr [rp_cnt],0
        je      ocn_out
        mov     ax,ERR_NOPATH           ; a name that ends in "\"
ocn_out:
        stc
        ret

;---------------------------------------------------------------------
; nm_dosplain - CF set when the call in the frame at EBP is a classic
;               one (not the 71h family) made by a DOS program: from a
;               DOS box (k21u's frame: the kernel's CS and F_EIP 1) or
;               from a DPMI client (a selector in a table of its own).
;               Clear for a native program and for the kernel itself.
;               Every register kept.  rp_newname asks it of a new name
;               holding + , ; = [ ]: a DOS program asking through 3Ch,
;               39h or 56h is answered as MS-DOS 6.22 answers it (and
;               Windows 98, through 3Ch and 39h), with a refusal; PM-DOS's
;               own programs make long names through the classic calls.
;               The frame is read only then, so the recycler's mkdir_core,
;               which runs inside some other call, is never asked.
;---------------------------------------------------------------------
nm_dosplain:
        cmp     byte ptr [ebp+F_EAX+1],71h
        je      ndpl_no                 ; the long-name calls make them
        test    byte ptr [ebp+F_CS],4
        jnz     ndpl_yes                ; a DPMI client
        cmp     word ptr [ebp+F_CS],SEL_CODE32
        jne     ndpl_no                 ; a native program
        cmp     dword ptr [ebp+F_EIP],1
        jne     ndpl_no                 ; the kernel's own
ndpl_yes:
        stc
        ret
ndpl_no:
        clc
        ret

;=====================================================================
; 5Ah - create a UNIQUE file.  EDX -> a directory path ending in a
;       backslash, CX = attributes.  The name is appended to that
;       buffer and the handle comes back in AX.
;
; The caller supplies the directory and DOS supplies the name, and the
; name it gets back is as much the result as the handle is - this is
; how a compiler makes its intermediates and how anything that writes
; a file and renames it into place gets somewhere safe to write.
;
; THE BUFFER IS WRITTEN EVEN THOUGH THE CALLER OWNS IT, which is the
; part that trips people: EDX must point at a buffer with 13 bytes
; spare after the path, and DOS says so, and there is nothing here that
; can check it.  The name is eight characters and no extension, as real
; DOS makes them.
;
; THE NAME IS THE TIME OF DAY, as MS-DOS 6.22 makes it: hours, minutes,
; seconds and hundredths, a byte each, written a nibble at a time as A
; to P - "ABAKCBEM" at 01:10:33.76 (measured, 2026-12-04).
; It was the tick count until 2026-12-01.  A name that is taken is tried
; again a hundredth later, where MS-DOS waits for its clock to move on.
; Uniqueness is by TESTING: each candidate is looked for before it is
; created.  Sixty-four tries is a great deal more than a system that
; creates one temporary file at a time will ever need, and a bounded
; loop cannot become a hang.
;=====================================================================
F5A_TRIES       EQU     64

fn5A:
        ; AN ATTRIBUTE A FILE CANNOT BE GIVEN - a directory's, a volume
        ; label's - is 5, as MS-DOS's $CreateTempFile refuses it before
        ; anything else (DOS4SRC dos\file.asm).  This made a plain file.
        test    word ptr [ebp+F_ECX],NOT (ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_ARCHIVE)
        jnz     f5A_badattr
        call    sft_room                ; then a table entry: 4, and the
        jc      i21_fail                ; caller's buffer as it was
        ; where the generated name goes, and the caller's terminator
        mov     esi,[ebp+F_EDX]
        mov     edi,esi
f5A_end:
        cmp     byte ptr [edi],0
        je      f5A_haveend
        inc     edi
        jmp     short f5A_end
f5A_haveend:
        mov     [f5a_tail],edi
        mov     eax,edi                 ; a "\", eight letters and a NUL
        mov     ecx,10                  ; are about to go on the end of the
        call    cbuf_ok                 ; caller's path, into memory nobody
        jc      buf_deny                ; measured
        ; A "\" AFTER THE DIRECTORY IF IT HAS NONE, as MS-DOS puts one
        ; there: 5Ah on "C:\TEMP" makes C:\TEMP\xxxxxxxx.  This put the
        ; name straight on, C:\TEMPxxxxxxxx - in the root, or nowhere.
        cmp     edi,esi
        je      f5A_sep
        cmp     byte ptr [edi-1],'\'
        je      f5A_sepok
        cmp     byte ptr [edi-1],'/'
        je      f5A_sepok
f5A_sep:
        mov     byte ptr [edi],'\'
        inc     edi
        mov     [f5a_tail],edi
f5A_sepok:

        call    clk_now                 ; hundredths since midnight, 2Ch's
        mov     [f5a_seed],eax
        mov     dword ptr [f5a_try],F5A_TRIES

f5A_next:
        mov     eax,[f5a_seed]
        call    hms_pack                ; -> hours:minutes:seconds:hundredths
        mov     edi,[f5a_tail]          ; eight letters, A to P - a nibble
        mov     ecx,8                   ; each, as MS-DOS's BinToAscii
f5A_dig:                                ; writes them (it was hex digits)
        rol     eax,4
        push    eax
        and     al,0Fh
        add     al,'A'
        mov     [edi],al
        inc     edi
        pop     eax
        loop    f5A_dig
        mov     byte ptr [edi],0

        ; Is it taken?  Anything that resolves at all - a file OR a
        ; directory - counts as taken, which is why srch_attr lets
        ; directories match.
        mov     esi,[ebp+F_EDX]
        call    dev_deny                ; "C:\NUL" is not somewhere to put
        jnc     f5A_undo                ; a temporary file
        mov     esi,[ebp+F_EDX]
        call    net_drive_num           ; a share's names are the server's
        jnc     f5A_net
        call    resolve_parent
        jc      f5A_nopath              ; no such directory: 3, as DOS says
        call    rp_plain                ; one name, and no wildcard in it
        jc      f5A_notplain
        call    fat_srchname
        jc      f5A_free

f5A_taken:
        mov     eax,[f5a_seed]          ; taken: a hundredth on
        inc     eax
        cmp     eax,CLK_DAY
        jb      f5A_seeded
        xor     eax,eax                 ; midnight
f5A_seeded:
        mov     [f5a_seed],eax
        dec     dword ptr [f5a_try]
        jnz     f5A_next
f5A_undo:
        mov     edi,[f5a_tail]          ; leave the caller's buffer as it
        mov     byte ptr [edi],0        ; was found
        jmp     i21_eaccess
f5A_badattr:
        jmp     i21_eaccess
f5A_nopath:
        call    oc_nopath               ; AX as open and create answer it
        jmp     short f5A_fail
f5A_notplain:
        call    oc_notplain
f5A_fail:
        mov     edi,[f5a_tail]
        mov     byte ptr [edi],0
        jmp     i21_fail

        ; ON A SHARE THE SERVER SAYS whether the name is taken (REDIR_
        ; GETATTR): there, the next; not there (2), free; anything else is
        ; the answer - 3 for a directory that is not there.  Until
        ; 2026-12-01 the disk's resolver was asked about a share's path,
        ; and 5Ah anywhere on one but its root was 3.
f5A_net:
        mov     ebx,REDIR_GETATTR
        call    net_req_begin           ; AL = the drive
        mov     esi,[ebp+F_EDX]
        call    net_setpath
        call    net_send                ; CF: AX = why
        jnc     f5A_taken
        cmp     ax,ERR_NOFILE
        je      f5A_free
        mov     edi,[f5a_tail]          ; the server's refusal: in 5Ah's own
        mov     byte ptr [edi],0        ; words, 59h the server's (net_fail)
        jmp     net_fail
f5A_free:
        ; The name is free and the frame's EDX already points at the
        ; whole path, so the ordinary create does the rest.  It will
        ; resolve a second time, which is a few hundred cycles to keep
        ; one copy of the code that makes a file.
        mov     byte ptr [create_new],1
        jmp     f3C_go

;---------------------------------------------------------------------
; hms_pack - EAX = hundredths since midnight -> EAX = the time as 2Ch
;            gives it, packed: hours, minutes, seconds, hundredths, a
;            byte each from the top (CX:DX of 2Ch, CH first).  EBX, ECX
;            and EDX are kept.
;---------------------------------------------------------------------
hms_pack:
        push    ebx
        push    ecx
        push    edx
        xor     edx,edx
        mov     ecx,100
        div     ecx                     ; EAX = seconds, EDX = hundredths
        mov     ebx,edx
        xor     edx,edx
        mov     ecx,60
        div     ecx                     ; EAX = minutes, EDX = seconds
        mov     bh,dl                   ; BX = seconds:hundredths
        xor     edx,edx
        div     ecx                     ; EAX = hours, EDX = minutes
        shl     eax,8
        mov     al,dl                   ; AX = hours:minutes
        shl     eax,16
        mov     ax,bx
        pop     edx
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; 60h - TRUENAME.  ESI -> the path to canonicalise, EDI -> a 128-byte
;       buffer for "D:\DIR\NAME".
;
; The kernel has always been able to do this - it is what the resolver
; does on the way to every open - and 60h is that answer handed back
; instead of used.  resolve_core leaves the whole path in rp_names as
; 8.3 components with '.' and '..' already collapsed and a relative
; path already seeded from the current directory, so the work here is
; the drive letter, a backslash, and the rendering PATH.INC does for
; 47h.
;
; It matters more than a "convenience" call sounds: it is how a program
; turns what a user typed into something it can compare, and every tool
; that decides whether two names are the same file starts here.  A
; batch-file editor or an archiver that cannot ask has to build its own
; and get the same corner cases wrong.
;
; The name does NOT have to exist.  A caller asking where a file it is
; about to create would land is asking a fair question, so a resolve
; failure on the FINAL component is not an error - only a bad drive or
; a missing directory is.
;=====================================================================
fn60:
        ; A DEVICE IS SPELLED "D:/NAME", as MS-DOS spells it - the
        ; forward slash is TransPath's way of saying "not a file in any
        ; directory" (DOS4SRC dos\macro2.asm), and a program comparing
        ; two answers relies on CON coming back as CON wherever it was
        ; typed.  Until v0.60 this rendered "CON" as a file in the
        ; current directory.  dev_find applies DOS's rule: the last
        ; component, any directory, any extension.
        mov     esi,[ebp+F_ESI]
        call    dev_find
        jc      f60_file
        mov     ecx,3 + 8 + 1
        call    cbuf_di
        jc      buf_deny
        mov     esi,[ebp+F_ESI]
        mov     edi,[ebp+F_EDI]
        call    dev_trname
        jmp     i21_ok

f60_file:
        mov     esi,[ebp+F_ESI]
        cmp     byte ptr [esi],0        ; "" is 2, as MS-DOS 6.22 says - on
        je      f60_noname              ; a share too (it was the share's
        call    net_drive_num           ; current directory); a share's
        jnc     f60_net                 ; names are the server's (NETFS.INC)
        call    resolve_core
        jc      f60_bad
        ; A CHARACTER NO 8.3 NAME MAY HOLD is 2 in the last component and
        ; 3 before it, as Windows 98's 60h and MS-DOS 6.22's answer it
        ; ("C:\TN\A+B.TXT" 2, "C:\TN\X+Y\Z.TXT" 3, '[' ',' '"' '|' ':'
        ; likewise; measured 2026-12-07).  This rendered them.
        mov     ah,1
        call    rp_chkall
        jc      f60_fail

        mov     ecx,128                 ; on the answer, so it is also the
        call    cbuf_di                 ; measure of what may be written
        jc      buf_deny

        ; ...AND THE ANSWER HAS TO FIT IN IT.  Until v0.60 it always
        ; did by accident: paths were eight components deep at most and
        ; eight times thirteen plus "D:\" is 107.  Raising the depth to
        ; 32 took that guarantee away, so it is now checked instead of
        ; inherited - "D:\" is three characters and the NUL is one, so
        ; 124 is what the rendering may be.  A path too long to NAME is
        ; refused here and can still be opened, which is the honest
        ; split: the limit belongs to this call's buffer, not to the
        ; filesystem.
        ;
        ; A BLANK INSIDE A COMPONENT IS KEPT: "Long Directory Name" is
        ; LONG DIR here, as 60h on Windows 98 and MS-DOS 6.22 renders it
        ; (2026-12-07) - this said LONG (n83_inner, PATH.INC).
        mov     esi,OFFSET rp_names
        mov     ecx,[rp_cnt]
        mov     byte ptr [n83_inner],1
        call    names_len               ; -> EAX
        mov     byte ptr [n83_inner],0
        xor     ebx,ebx                 ; A NAME THAT ENDS IN "\" KEEPS IT,
        cmp     byte ptr [rp_noname],0  ; as MS-DOS spells it: "C:\DOS\"
        je      f60_nosl                ; (OPENCR2, 2026-12-01) - this
        or      ecx,ecx                 ; dropped it.  "C:\" is the root.
        jz      f60_nosl
        inc     ebx
f60_nosl:
        add     eax,ebx
        cmp     eax,124
        ja      f60_nopath
        mov     edx,eax                 ; the length, that "\" counted

        mov     edi,[ebp+F_EDI]
        mov     al,[cur_vol]            ; whichever volume it resolved on,
        add     al,'A'                  ; which is not always the default
        mov     [edi],al
        mov     byte ptr [edi+1],':'
        mov     byte ptr [edi+2],'\'
        add     edi,3
        mov     esi,OFFSET rp_names
        mov     ecx,[rp_cnt]
        mov     byte ptr [n83_inner],1
        call    names_string            ; (every register kept)
        mov     byte ptr [n83_inner],0
        or      ebx,ebx
        jz      f60_done
        mov     byte ptr [edi+edx-1],'\'
        mov     byte ptr [edi+edx],0
f60_done:
        jmp     i21_ok
f60_fail:
        jmp     i21_fail
f60_net:
        push    eax
        mov     ecx,128                 ; the API's ceiling, as below
        call    cbuf_di
        pop     eax
        jc      buf_deny
        xor     edx,edx                 ; the 8.3 form
        jmp     net_canon               ; ESI -> the path still
f60_bad:                                ; a drive that is not there is 3
f60_nopath:                             ; too, as MS-DOS says (it was 15)
        jmp     i21_enopath
f60_noname:
        jmp     i21_enofile

;---------------------------------------------------------------------
; dev_trname - a device's full name, "D:/NAME", at EDI: ESI = the path
;              that named it, dev_name as dev_find left it.  60h and
;              7160h answer every spelling of a device so - Windows 98's
;              60h and 7160h CL=0, 1 and 2 all said C:/NUL to "NUL" and
;              to "C:\TN\NUL" (measured 2026-12-07).  EAX, ECX, ESI and
;              EDI are used.
;---------------------------------------------------------------------
dev_trname:
        mov     al,[cur_drive]
        cmp     byte ptr [esi+1],':'
        jne     dtn_drv
        mov     al,[esi]
        and     al,NOT 20h              ; the letter, upper case
        sub     al,'A'
dtn_drv:
        add     al,'A'
        mov     [edi],al
        mov     byte ptr [edi+1],':'
        mov     byte ptr [edi+2],'/'
        add     edi,3
        mov     esi,OFFSET dev_name     ; dev_find left it there, padded
        mov     ecx,8
dtn_name:
        mov     al,[esi]
        cmp     al,' '
        je      dtn_end
        mov     [edi],al
        inc     esi
        inc     edi
        loop    dtn_name
dtn_end:
        mov     byte ptr [edi],0
        ret

;=====================================================================
; 66h - the global code page, which CHCP asks and sets.  6601h answers
;       the page in use in BX and the one the system started in in DX:
;       437, or what COUNTRY= said.  6602h changes the page in use to
;       another the country has tables for in COUNTRY.SYS - its
;       capitals and its collating weights - and refuses one it has
;       none for with 2, which is what DOS says then.
;
; AND THE SCREEN IS TOLD.  MS-DOS, through NLSFUNC, went on to tell
; every device with code pages to switch to it, and so does this: the
; code page driver, DISPLAY.SYS, gets 440Ch 034Ah (dl_cpsel).  One
; that has not got the page leaves the tables changed and makes the
; answer CF and 41h, which CHCP shows as "not prepared for all
; devices" - MS-DOS 6.22's answer, measured.  The driver is told even
; when the page is already DOS's: MODE may have put another on the
; screen since.
;=====================================================================
fn66:
        mov     al,[ebp+F_EAX]
        cmp     al,1
        je      f66_get
        cmp     al,2
        jne     f66_fn
        movzx   edx,word ptr [ebp+F_EBX]
        cmp     dx,word ptr [ctry_page]
        je      f66_same
        movzx   eax,word ptr [ctry_code]
        mov     cl,1
        call    nls_load
        jc      f66_bad
f66_same:
        mov     ax,[ebp+F_EBX]          ; and the screen, the page in use
        call    dl_cpsel                ; or not: MS-DOS told it either way
        jc      f66_notall
        jmp     i21_ok
f66_notall:
        mov     ax,ERR_NOTALL           ; the page is DOS's, not the screen's
        jmp     i21_fail
f66_get:
        mov     ax,word ptr [ctry_page]
        mov     word ptr [ebp+F_EBX],ax
        mov     ax,word ptr [ctry_syspage]
        mov     word ptr [ebp+F_EDX],ax
        jmp     i21_ok
        ; NO TABLES FOR THAT PAGE: 2 to the caller, and 13, "invalid
        ; data", kept for 59h - MS-DOS 6.22 with NLSFUNC, measured.
f66_bad:
        mov     byte ptr [err_onnet],0
        mov     word ptr [ebp+F_EAX],ERR_NOFILE
        mov     ax,ERR_BADDATA
        jmp     i21_fnote
f66_fn:
        jmp     i21_unsup

;=====================================================================
; 69h - the volume serial number.  AL = 0 gets it: BL = the drive
;       (0 = current), EDX -> an info-level word, the serial dword,
;       the eleven-byte label and the eight-byte file system name, all
;       four out of the extended BPB every boot sector has carried
;       since DOS 4.  AL = 1 would rewrite that boot sector and is
;       refused.
;
; Until v0.60 there was no 69h, and so no "Volume Serial Number is"
; under VOL or DIR in the 16-bit COMMAND.COM, which asks this first -
; MS-DOS 6.22 prints one for every disk it formatted.
;=====================================================================
fn69:
        cmp     byte ptr [ebp+F_EAX],0
        jne     f66_fn
        mov     al,[ebp+F_EBX]
        call    drv_arg                 ; BL: 0 = the default drive
        jc      f69_drive
        ; A FIXED DISK FORMAT NEVER MADE A VOLUME ON, asked about already
        ; (fm_fail, fm_badvol): 5, and 59h 26, with no second question,
        ; as MS-DOS 6.22 answers (KC61.TXT round 6) - VOL then says "has
        ; no label" after one question, not two.
        call    vol_cdsonly
        jc      f69_sel
        movzx   ecx,al
        bt      dword ptr [fm_badvol],ecx
        jc      f69_notfs
f69_sel:
        ; A DISK THAT DOES NOT READ IS NOT ASKED ABOUT: 6.22's 6900h is
        ; the driver's generic IOCTL, and A: with no diskette answers 5,
        ; and 59h 31 (general failure), with no question (measured,
        ; KC61.TXT round 6).  It asked here, 15 and 83, until 2026-12-24
        ; (AFTER-REVIEW item 61 KD33).  crit_disk notes the read.
        mov     byte ptr [crit_mute],1
        call    vol_select
        mov     cl,[crit_mute]          ; (MOV leaves CF alone)
        mov     byte ptr [crit_mute],0
        jnc     f69_have
        cmp     cl,2
        jne     f69_drive
        mov     ax,31                   ; general failure
        jmp     f69_note
f69_have:
        cmp     byte ptr [vol_fs],FS_EXFAT
        je      f69_exfat
        cmp     byte ptr [vol_fs],FS_FAT
        jne     f66_fn                  ; a CD has no boot sector to ask
        mov     ecx,2 + 4 + 11 + 8
        call    cbuf_dx
        jc      buf_deny
        ; sec_buf is the DIRECTORY cache, and sec_lba says which sector
        ; it holds.  Borrowed without saying so, the next entry update
        ; (fat_dirupdate writes sec_buf to sec_lba) put this boot sector
        ; over a root directory sector: RMFSTEST's 69h, then the size of
        ; the file its output was redirected to.  Forget it BEFORE the
        ; read, so a failed one is covered too.
        mov     dword ptr [sec_lba],-1
        mov     ebx,[fat_partlba]
        mov     edi,OFFSET sec_buf
        call    vol_rd1
        jc      f69_io
        mov     esi,OFFSET sec_buf + 26h        ; FAT12/16's extended BPB
        cmp     byte ptr [fat_type],32
        jne     f69_bpb
        mov     esi,OFFSET sec_buf + 42h        ; FAT32's
f69_bpb:
        cmp     byte ptr [esi],29h
        jne     f66_fn                  ; formatted before DOS 4: no serial
        inc     esi
        mov     edi,[ebp+F_EDX]
        mov     word ptr [edi],0        ; info level 0
        add     edi,2
        mov     ecx,4 + 11 + 8
        cld
        rep     movsb
        jmp     i21_ok
; exFAT HAS THE SAME THREE THINGS, though not in an extended BPB: the
; serial in its boot sector, the label in the root, and a name of its
; own for the eight bytes - which is what VOL and DIR print from
f69_exfat:
        mov     ecx,2 + 4 + 11 + 8
        call    cbuf_dx
        jc      buf_deny
        mov     edi,[ebp+F_EDX]
        call    xv_info69
        jmp     i21_ok
f69_drive:
        jmp     i21_ebaddrv
f69_io:
        jmp     i21_eaccess
f69_notfs:
        mov     ax,ERR_NOTDOS
f69_note:                               ; AX = 59h's code
        mov     byte ptr [err_onnet],0
        mov     word ptr [ebp+F_EAX],ERR_ACCESS
        jmp     i21_fnote

;=====================================================================
; 68h / 6Ah - commit file.  BX = handle.  Everything written through
;             that handle is on the disk when this returns.
;
; 68h and 6Ah are the same call under two numbers, the way 51h and 62h
; are: 68h came with DOS 3.3 and 6Ah is the DOS 4 name for it.
;
; A program that calls this is one that has decided its data matters
; more than its speed - a database between transactions, an editor
; after a save - and the alternative it falls back on when the call
; fails is CLOSING AND REOPENING THE FILE, which costs a directory
; search and loses the file position.  Cheap to provide and unpleasant
; to be without.
;
; The flush is sft_close's, minus the closing: the same directory entry
; write and the same FAT flush, with the handle left open and usable
; and the size and cluster chain on disk agreeing with what has been
; written.
;=====================================================================
fn68:
        ; A STANDARD HANDLE THAT IS A FILE ("> FILE") IS COMMITTED TOO, as
        ; MS-DOS 6.22 commits it, and as jft_release asks at its close
        ; (measured, LOC6.TXT F2).  0-2 were never looked at, so the file
        ; stayed 0 bytes long on the disk until its last close.  A device
        ; has nothing to write (sc_body); a closed 0-2 is still no error.
        call    sft_getbx
        jnc     f68_flush
        cmp     word ptr [ebp+F_EBX],3
        jb      i21_ok
        jmp     short f68_bad
f68_flush:
        call    sft_flush
        jc      f68_bad                 ; refused: 6, still owed (sc_body)
        cmp     byte ptr [sc_gone],0    ; the entry not the file's: 6 too
        jne     f68_gone
        jmp     i21_ok
f68_bad:
        jmp     i21_ebadh
f68_gone:
        jmp     i21_gone

;=====================================================================
; 41h - delete file.  EDX -> path (no wildcards at this level).
;
; With UNDELETE=ON the file is kept rather than freed - see
; RECYCLE.INC, which does the deleting either way.  F1h AL=19h comes
; in at f41_go with [rcy_perm] set, for a delete that must not be kept.
;
; THE ANSWERS ARE MS-DOS 6.22'S, case by case (DOS4SRC dos\delete.asm
; and $UNLINK, and the real thing run beside this): a directory on the
; way that is not there, or is a file, 3; a wildcard or a name ending in
; "\", 3; the root, 5; a name that is a directory, 2 - $UNLINK looks
; for files only, so a directory is not found; a read-only file, 5.
; This said 2 for the first two and 5 for the next and the last.
;=====================================================================
fn41:
        mov     byte ptr [rcy_perm],0
f41_go:
        mov     esi,[ebp+F_EDX]
        cmp     byte ptr [esi],0        ; "" is 3, as $UNLINK answers it
        je      f41_nopath              ; (TransPath refuses it)
        call    net_drive_num           ; DEL on a net drive -> the redirector,
        jnc     f41_net                 ; but not a wildcard (net_wild)
        mov     esi,[ebp+F_EDX]
        call    dev_deny                ; "DEL NUL" deletes nothing, ever
        jnc     i21_fail
        mov     esi,[ebp+F_EDX]
        call    resolve_parent
        jc      f41_nopath
        call    rp_plain                ; one name, and no wildcard in it
        jc      f41_notplain

        call    fat_srchname
        jc      f41_nofile

        ; THE REFUSALS COME FIRST.  They used to come after lfn_tomb,
        ; which meant that "DEL <a read-only file with a long name>"
        ; printed "access denied", left the file exactly where it was,
        ; and had already thrown its long name away - the entry stayed,
        ; the chain in front of it was tombstoned, and the file was
        ; afterwards reachable only by its 8.3 alias.  Found while
        ; writing the FCB delete, which has the same two tests and
        ; therefore had to decide which order they went in.
        test    byte ptr [esi+DE_ATTR],ATTR_DIR
        jnz     f41_nofile              ; not a file: 3Ah is for these
        test    byte ptr [esi+DE_ATTR],ATTR_READONLY
        jnz     f41_deny

        ; ...NOR ONE A PROGRAM HAS OPEN, with SHARE on: its holder would
        ; go on writing into clusters given to the next file made.  The
        ; caller's own compatibility-mode opens are closed instead, and
        ; the name is looked for again (share_busy).
        call    share_busy
        jc      f41_share
        or      al,al
        jnz     f41_go

        ; ...AND NOT A FILE THAT IS CURRENTLY A DRIVE LETTER.  A
        ; mounted image is served from a map of where its clusters
        ; ARE, built once; freeing that chain hands those clusters to
        ; the next file created, and the image goes on writing to them.
        ; The damage is silent and it is to the HOST volume, which is
        ; the one holding everything else.
        push    eax
        push    ebx
        call    de_getclus
        mov     ebx,eax
        mov     al,[cur_vol]
        call    img_locked
        pop     ebx
        pop     eax
        jc      f41_deny

        ; The directory's path is the resolver's components bar the
        ; last, which walk_to has already turned into the entries' own
        ; 8.3 names - so they are what the recycler records.
        mov     dword ptr [rcy_pnames],OFFSET rp_names
        mov     eax,[rp_cnt]
        dec     eax
        mov     [rcy_pcnt],eax
        call    dir_seek                ; ESI -> the entry again: img_locked
        jc      f41_nofile              ; may have moved the cache
        call    rcy_delete              ; the long name, the chain, the
        jc      f41_failed              ; entry - or all of it kept
        call    loc_noshare             ; 59h's locus without SHARE
        jmp     i21_ok
f41_share:                              ; open elsewhere, and INT 24h said
        mov     dx,ERR_NOFILE           ; Fail: 2 and 59h 83, as 6.22 with
        jmp     i21_failcr              ; SHARE answers (AX = 32)
f41_failed:
        mov     dx,ERR_NOFILE           ; a refused write: 2, as MS-DOS
        jmp     i21_failcr              ; 6.22 answers it (DOS4SRC DOS_DELETE)

f41_notplain:
        cmp     byte ptr [rp_noname],0  ; a wildcard: 3
        je      f41_nopath
        cmp     dword ptr [rp_cnt],0    ; the root itself: 5, a name that
        je      f41_deny                ; ends in "\": 3
f41_nopath:
        jmp     i21_enopath
f41_nofile:
        jmp     i21_enofile
f41_deny:
        jmp     i21_eaccess
f41_net:
        call    net_wild                ; ESI, AL kept
        jc      f41_nopath
        jmp     net_delete

;=====================================================================
; 39h - MKDIR.  EDX -> path.
;=====================================================================
fn39:
        mov     esi,[ebp+F_EDX]
        cmp     byte ptr [esi],0        ; "": 3, on a share too
        je      f39_enopath
        call    net_drive_num           ; MD on a net drive -> the redirector
        jnc     net_mkdir               ; (AL = the net drive)
        mov     esi,[ebp+F_EDX]
        mov     byte ptr [mk_attr],ATTR_DIR
        call    mkdir_core
        jc      i21_fail
        jmp     i21_ok
f39_enopath:
        jmp     i21_enopath

;---------------------------------------------------------------------
; mkdir_core - make the directory the path at ESI names.  [mk_attr] =
;              the attribute byte its entry gets, which is ATTR_DIR for
;              39h and ATTR_DIR plus hidden and system for \RECYCLED.
;              CF with AX = the error.
;
; Lifted out of 39h for the recycler (RECYCLE.INC), which makes its
; directory on the first delete a volume sees and has no INT 21h
; frame to make it through.
;---------------------------------------------------------------------
mkdir_core:
        push    esi
        call    dev_deny                ; no directory may be called NUL
        pop     esi
        jnc     f39_ret                 ; AX = the error already
        cmp     byte ptr [esi],0        ; "": 3, as MS-DOS 6.22 says
        je      f39_nopath
        call    resolve_parent
        jc      f39_nopath
        call    rp_newname              ; one name, no wildcard, and none of
        jc      f39_notplain            ; " : < > | or a control character,
                                        ; nor + , ; = [ ] from a DOS program
                                        ; (3, as a wildcard)

        ; name must be entirely unclaimed, file or directory
        call    fat_srchname
        jnc     f39_deny

        ; remember the parent for the ".." entry and for the slot
        call    ctx_save
        mov     [mk_par_isroot],al
        mov     [mk_par_start],edx

        call    dir_newslot             ; a long name gets its ~N alias and a chain
        jc      f39_cant                ; no room: 82 (f3C_cant)
f39_slotok:
        mov     [mk_slot],ebx

        call    fat_alloc               ; the directory's first cluster
        jc      f39_full
        mov     [mk_clus],eax

        ; AN exFAT DIRECTORY HAS NO "." AND "..": its cluster is empty,
        ; all of it, and its entry says how long it is (EXFAT.INC)
        cmp     byte ptr [vol_fs],FS_EXFAT
        jne     f39_dots
        call    xv_mkclus
        jc      f39_deny
        jmp     f39_entry
f39_dots:
        ; build "." and ".." in a zeroed cluster image
        push    eax
        mov     edi,OFFSET clus_buf
        xor     eax,eax
        mov     ecx,CLUSBUF_SIZE / 4
        rep     stosd
        pop     eax
        mov     dword ptr [clusbuf_clus],-1

        mov     edi,OFFSET clus_buf     ; "."  -> itself
        mov     ecx,11
        mov     al,' '
f39_dot1:
        mov     [edi],al
        inc     edi
        loop    f39_dot1
        mov     byte ptr [clus_buf+0],'.'
        mov     byte ptr [clus_buf+DE_ATTR],ATTR_DIR
        mov     esi,OFFSET clus_buf
        mov     eax,[mk_clus]
        call    de_setclus
        call    get_dostime
        mov     [esi+DE_TIME],ax
        call    get_dosdate
        mov     [esi+DE_DATE],ax

        mov     edi,OFFSET clus_buf+32  ; ".." -> the parent
        mov     ecx,11
        mov     al,' '
f39_dot2:
        mov     [edi],al
        inc     edi
        loop    f39_dot2
        mov     byte ptr [clus_buf+32],'.'
        mov     byte ptr [clus_buf+33],'.'
        mov     byte ptr [clus_buf+32+DE_ATTR],ATTR_DIR
        mov     esi,OFFSET clus_buf+32
        xor     eax,eax                 ; parent = root records 0
        cmp     byte ptr [mk_par_isroot],0
        jne     f39_ddclus
        mov     eax,[mk_par_start]
        cmp     byte ptr [fat_type],32  ; FAT32: the root chain IS a
        jne     f39_ddclus              ; cluster, but ".." still says 0
        cmp     eax,[fat_rootclus]
        jne     f39_ddclus
        xor     eax,eax
f39_ddclus:
        call    de_setclus
        push    eax
        mov     ax,word ptr [clus_buf+DE_TIME]
        mov     [esi+DE_TIME],ax
        mov     ax,word ptr [clus_buf+DE_DATE]
        mov     [esi+DE_DATE],ax
        pop     eax

        mov     eax,[mk_clus]
        mov     edi,OFFSET clus_buf
        call    fat_writeclus
        jc      f39_deny

        ; now the entry in the parent
f39_entry:
        mov     al,[mk_par_isroot]
        mov     edx,[mk_par_start]
        call    ctx_restore
        mov     ebx,[mk_slot]
        call    dir_seek
        jc      f39_deny

        push    esi
        mov     edi,esi                 ; blank it
        xor     eax,eax
        mov     ecx,8
        rep     stosd
        pop     esi
        push    esi
        mov     edi,esi                 ; name
        mov     ecx,11
        push    esi
        mov     esi,OFFSET name_buf
        rep     movsb
        pop     esi
        pop     esi
        mov     al,[mk_attr]
        mov     [esi+DE_ATTR],al
        mov     eax,[mk_clus]
        call    de_setclus
        call    get_dostime
        mov     [esi+DE_TIME],ax
        call    get_dosdate
        mov     [esi+DE_DATE],ax

        call    fat_dirupdate
        jc      f39_deny
        call    fat_flush
        jc      f39_deny
        clc
        ret

f39_notplain:                           ; MS-DOS 6.22 (OPENCR2, 2026-12-01):
        cmp     byte ptr [rp_noname],0  ; a wildcard 3, a name that ends in
        je      f39_nopath              ; "\" 3, the root 5 - this said 5
        cmp     dword ptr [rp_cnt],0    ; to all three
        je      f39_deny
f39_nopath:
        mov     ax,ERR_NOPATH
        stc
        ret
f39_full:
        mov     ax,ERR_DISKFULL
        stc
        ret
f39_cant:
        mov     ax,ERR_CANTMAKE
        stc
        ret
f39_deny:
        mov     ax,ERR_ACCESS
f39_ret:
        stc
        ret

mk_attr     db  ATTR_DIR                ; what mkdir_core's entry wears
            db  0,0,0

;=====================================================================
; 3Ah - RMDIR.  EDX -> path.  The directory must be empty and must
;       not be the current one.
;=====================================================================
fn3A:
        mov     esi,[ebp+F_EDX]
        cmp     byte ptr [esi],0        ; "": 3, on a share too
        je      f3A_nopath
        call    net_drive_num           ; RD on a net drive -> the redirector
        jnc     net_rmdir
        mov     esi,[ebp+F_EDX]
        call    dev_deny
        jnc     i21_fail
        mov     esi,[ebp+F_EDX]
        call    resolve_parent
        jc      f3A_nopath
        call    rp_plain                ; one name, and no wildcard in it
        jc      f3A_notplain

        call    fat_srchname
        jc      f3A_nopath

        ; THE REFUSALS COME FIRST, as in 41h.  lfn_tomb used to run
        ; here, so RD of a directory that was not empty, or was the
        ; current one, was refused with its long name already erased,
        ; and RD aimed at a file took that file's long name.  The
        ; chain now goes at f3A_empty, when the directory does.
        test    byte ptr [esi+DE_ATTR],ATTR_DIR
        jz      f3A_deny                ; a file: 5, as MS-DOS says (was 3)

        call    ctx_save                ; parent context + slot
        mov     [mk_par_isroot],al
        mov     [mk_par_start],edx
        mov     [mk_slot],ebx
        call    de_getclus
        mov     [mk_clus],eax

        cmp     eax,[cwd_clus]          ; not while we stand in it - and
        je      f3A_curdir              ; DOS says so with its own code
        or      eax,eax
        jz      f3A_deny                ; the root itself

        ; must hold nothing but "." and ".."
        call    ctx_chain
        xor     ebx,ebx
f3A_scan:
        call    dir_seek
        jc      f3A_empty               ; ran off the end - empty
        mov     al,[esi]
        or      al,al
        jz      f3A_empty
        cmp     al,0E5h
        je      f3A_skip
        cmp     al,'.'                  ; "." and ".." live here
        je      f3A_skip
        jmp     short f3A_notempty
f3A_skip:
        inc     ebx
        jmp     short f3A_scan

f3A_empty:
        mov     al,[mk_par_isroot]      ; back to the parent
        mov     edx,[mk_par_start]
        call    ctx_restore
        mov     ebx,[mk_slot]
        call    lfn_tomb                ; the chain goes with the dir: what
        call    dir_seek                ; fat_search left is still its own,
        jc      f3A_deny                ; the scan above ran no search
        mov     byte ptr [esi],0E5h
        call    fat_dirupdate
        jc      f3A_deny
        mov     eax,[mk_clus]
        call    fat_freechain
        call    fat_flush
        jc      f3A_deny
        jmp     i21_ok

f3A_notempty:
        jmp     i21_eaccess
; MS-DOS 6.22's answers when the path is not one name (OPENCR2,
; 2026-12-01): a name that ends in "\" is 3; a wildcard, the root and
; "C:\DOS\.." are 16, "the current directory", odd as that is for a
; wildcard - it is what the real thing says.  This said 5.  BUT THE
; ROOT IS 16 ONLY AS THE DRIVE'S CURRENT DIRECTORY, which OPENCR2's was:
; $RMDIR answers 16 for a path that is a drive's current one, and the
; root otherwise falls to DOS_RMDIR's 5 (DOS4SRC dos\path.asm; MS-DOS
; 6.22, "RD C:\" from C:\L6, 5 at 2: LOC6.TXT A2).  It said 16 always.
f3A_notplain:
        cmp     byte ptr [rp_noname],0
        je      f3A_curdir              ; a wildcard
        cmp     dword ptr [rp_cnt],0
        jne     f3A_nopath
        cmp     dword ptr [cwd_cnt],0   ; the root: the volume's current
        je      f3A_curdir              ; directory, or not
        jmp     short f3A_deny
f3A_nopath:
        jmp     i21_enopath
f3A_deny:
        jmp     i21_eaccess
f3A_curdir:
        mov     ax,ERR_CURDIR           ; 16, as DOS4SRC dos\path.asm answers
        jmp     i21_fail

;=====================================================================
; 3Bh - CHDIR.  EDX -> path.
;=====================================================================
; A NAME THAT ENDS IN "\", "" AND A DRIVE THAT IS NOT THERE ARE ALL 3,
; as MS-DOS 6.22 answers them (OPENCR2, 2026-12-01): "C:\DOS\" is not a
; directory to it, though "C:\" and "\" are, and its COMMAND says
; "Invalid directory" to "CD C:\DOS\".  This took the first two as
; their directory and the current one, and said 15 for the third.
fn3B:
        mov     esi,[ebp+F_EDX]
        cmp     byte ptr [esi],0        ; "" is 3 on a share as well (it
        je      f3B_nopath              ; went to the share's current one)
        call    net_drive_num           ; a share's directories are the
        jnc     net_chdir               ; server's (NETFS.INC)
        call    resolve_core
        jc      f3B_nopath              ; the drive too: 3
        cmp     byte ptr [rp_noname],0  ; "C:\DOS\"
        jne     f3B_nopath
        mov     ecx,[rp_cnt]
        call    walk_to                 ; verifies every step is a dir
        jc      f3B_fail
        call    cwd_here
        jc      f3B_fail
        jmp     i21_okw0                ; AX = 0, as MS-DOS 6.22 answers a
                                        ; 3Bh that worked, on a disk and on
                                        ; a share (KERN3.TXT, measured)

;---------------------------------------------------------------------
; cwd_here - the directory walk_to has just reached becomes the current
;            volume's current directory.  CF with AX = the error if its
;            path is too long to be one.  Shared by 3Bh and by the
;            unpark's remount (PARK.INC), which walks back into the
;            directory each drive was in.
;---------------------------------------------------------------------
cwd_here:
        xor     eax,eax                 ; EAX = the dir's start cluster
        cmp     byte ptr [dc_isroot],0
        jne     f3B_install
        mov     eax,[dc_start]
        cmp     byte ptr [fat_type],32
        jne     f3B_install
        cmp     eax,[fat_rootclus]      ; FAT32 root normalizes to 0
        jne     f3B_install
        xor     eax,eax
f3B_install:
        jmp     cwd_install

f3B_nopath:
        mov     ax,ERR_NOPATH
f3B_fail:
        jmp     i21_fail

mk_par_isroot db 0
              db 0,0,0
mk_par_start  dd 0
mk_slot       dd 0
mk_clus       dd 0

;=====================================================================
; 3Dh - open file.  EDX -> path, AL = mode (writes refused).
;       -> AX = handle
;=====================================================================
fn3D:
        call    sft_room                ; a table entry first, before the
        jc      i21_fail                ; mode and the name: 4 (sft_room)
        movzx   eax,byte ptr [ebp+F_EAX]
        mov     [open_share],eax        ; the sharing bits, for SHARE.INC
        ; THE ACCESS IS AL'S LOW FOUR BITS, and 3 to 15 are 12, as MS-DOS
        ; 6.22 answers on a disk (DOS4SRC dos\open.asm, Check_Access_AX:
        ; access_mask; measured, KC61.TXT round 9, R9-5) - but 3 on a
        ; share, which Windows for Workgroups' redirector opens: the
        ; handle reads and does not write (SMBFS, do_write).  This took
        ; bits 0 and 1 alone until 2026-12-24: 3D04h-3D0Fh opened, and on
        ; a share 3D03h was 12 (AFTER-REVIEW item 65 RN25).
        and     al,0Fh
        cmp     al,3
        ja      f3D_deny                ; 4-15: never
        jb      f3D_access
        mov     esi,[ebp+F_EDX]         ; 3: a share's server is asked,
        cmp     byte ptr [esi],0        ; but "" stays 12, as it was
        je      f3D_deny
        call    net_drive_file
        jc      f3D_deny
f3D_access:
        mov     al,[ebp+F_EAX]
        call    om_badshare             ; nor 5, 6 or 7 a sharing mode
        jc      f3D_deny
        mov     esi,[ebp+F_EDX]         ; a file on a network drive is opened
        cmp     byte ptr [esi],0        ; by the redirector, not fat_search
        je      f3D_noname              ; (AL = the net drive); "" is 2 on
        call    net_drive_file          ; a share too, as on a disk
        jnc     net_open
        movzx   eax,byte ptr [ebp+F_EAX]
        and     al,3
        movzx   eax,al
        mov     esi,[ebp+F_EDX]
        call    open_core
        jc      f3D_err
        mov     [ebp+F_EAX],ax
        call    loc_nsopen              ; 59h's locus without SHARE
        jmp     i21_ok
f3D_err:
        jmp     i21_fail
f3D_noname:
        jmp     i21_enofile

;---------------------------------------------------------------------
; open_core - open an existing file or device.
;
;   ESI -> ASCIIZ path, EAX = access mode (0 read, 1 write, 2 both)
;   -> AX = handle and ESI -> its table entry, or CF with AX = error.
;
; SEPARATED FROM 3Ch's HANDLER FOR THE FCB API, which opens files
; nobody ever gave a handle to.  The alternative was a second copy of
; the sequence below, and the memory of what an inline unnamed
; correction costs is recent enough (v0.35's lm_setown) to make one
; routine with a name the obvious answer.
;
; A full table is 4 before the name is looked up (sft_room), as for
; create_core: fcb_openx makes room and asks again.
;---------------------------------------------------------------------
open_core:
        call    sft_room
        jnc     oc_room
        ret                             ; AX = 4
oc_room:
        mov     [open_mode],eax

        ; device name?
        push    esi
        call    dev_find
        jc      f3D_file
        call    dev_where               ; in a directory that is there
        jc      oc_devnodir             ; (or none, or \DEV\): 3 if not
        pop     ecx                     ; the path, not needed further
        mov     edx,eax
        call    sft_new
        jc      f3D_full
        mov     ecx,[open_mode]
        call    sft_devopen
        mov     ecx,[open_share]
        mov     [esi+SFT_SHARE],ecx
        call    dl_devopen              ; a loaded driver may want to know,
        jc      oc_devno                ; and may say no
        clc
        ret
oc_devno:
        mov     dword ptr [esi+SFT_FLAGS],0     ; the slot back, unused
        stc
        ret
oc_devnodir:                            ; (create_core's too)
        pop     esi
        mov     ax,ERR_NOPATH
        stc
        ret

f3D_file:
        pop     esi
        cmp     byte ptr [esi],0        ; "" names nothing: 2
        je      f3D_nofile
        call    oc_lastwild             ; and so does a wildcard, wherever
        jc      f3D_nofile              ; it is (oc_lastwild)
        call    resolve_parent
        jc      oc_nopath               ; a directory on the way, the drive
        call    rp_plain                ; one name, and no wildcard in it
        jc      oc_notplain             ; or the root, or ends in "\"

        mov     eax,[srch_long]         ; the long name resolve_parent
        mov     [oc_long],eax           ; armed, kept for a second look:
        mov     eax,[srch_llen]         ; the search uses it up
        mov     [oc_llen],eax
        mov     byte ptr [srch_attr],0
        xor     ebx,ebx
        mov     edi,OFFSET name_buf
        call    fat_search
        jc      f3D_isdir

        ; A READ-ONLY FILE OPENS FOR READING OR NOT AT ALL, as DOS's
        ; open.asm has it: write or read/write on one is "access
        ; denied".  Until 2026-11-04 the attribute was never looked at
        ; here, so 3Dh, 6Ch and 716Ch all handed out a handle that could
        ; write a read-only file, and a program that asked the open
        ; whether it may write was told yes.  An FCB open is the one
        ; exception DOS makes - it cannot know at the open whether the
        ; program will write - so fcb_openx sets oc_fcb and is let by.
        test    byte ptr [esi+DE_ATTR],ATTR_READONLY
        jz      f3D_rwok
        cmp     dword ptr [open_mode],0
        je      f3D_rwok
        cmp     byte ptr [oc_fcb],0
        je      f3D_ro
        ; ...AND IS AN OPEN FOR READING: DOS gives an FCB's open of a
        ; read-only file read access (DOS4SRC dos\open.asm), so that
        ; its writes fail, AL = 1 (fio_write; measured, FCB.TXT).  It
        ; was read and write until 2026-12-13, and 15h, 22h and 28h
        ; wrote a read-only file - 28h CX = 0 emptied one.
        mov     dword ptr [open_mode],0
        and     dword ptr [open_share],NOT 3
f3D_rwok:

        ; SHARE, before anything is committed: the entry is known and
        ; so is every open of it.  A refusal has been through INT 24h
        ; by the time it comes back here.
        mov     al,byte ptr [open_share]
        mov     dl,[esi+DE_ATTR]
        call    share_check
        jc      f3D_share

        ; ESI -> live directory entry; grab what we need before the
        ; sector cache gets recycled
        ; A MOUNTED IMAGE MAY BE READ AND MAY NOT BE WRITTEN.  Reading
        ; is safe and is worth allowing - the image's sectors and the
        ; file's bytes are the same blocks in the same cache, so a
        ; TYPE or a COPY of the file sees exactly what the volume
        ; sees.  Writing is not: the file's own length and cluster
        ; chain are what the map was built from, and a program that
        ; opens the image and writes to it is editing the volume's
        ; geography while the volume is standing on it.
        ;
        ; Refused HERE, at the open, rather than at each of the four
        ; places that could then shorten it.  One check, and file_trunc
        ; becomes unreachable for a mounted image instead of needing a
        ; check of its own.
        cmp     dword ptr [open_mode],0
        je      f3D_notimg
        push    eax
        push    ebx
        call    de_getclus
        mov     ebx,eax
        mov     al,[cur_vol]
        call    img_locked
        pop     ebx
        pop     eax
        jc      f3D_locked
f3D_notimg:

        mov     eax,[esi+DE_TIME]       ; time and date are adjacent words,
        mov     [open_stamp],eax        ; and 57h will want both
        call    de_getclus
        mov     ecx,eax
        mov     edx,[esi+DE_SIZE]
        mov     edi,ebx                 ; directory index

        call    sft_new
        jc      f3D_full
        mov     dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        mov     [esi+SFT_CLUSTER],ecx
        mov     [esi+SFT_CURCLUS],ecx
        mov     [esi+SFT_SIZE],edx
        mov     dword ptr [esi+SFT_POS],0
        mov     ecx,[open_mode]
        mov     [esi+SFT_MODE],ecx
        mov     ecx,[open_share]
        mov     [esi+SFT_SHARE],ecx
        mov     ecx,[open_stamp]
        mov     [esi+SFT_TIME],ecx      ; ...both, in the one dword
        mov     [esi+SFT_DIRENT],edi
        mov     dword ptr [esi+SFT_HANDLE],0    ; cur cluster index
        call    sft_setdir
        call    xv_sftbind              ; an exFAT file's run and valid
        jc      f3D_big                 ; length; 4G and up is read-only
        call    sft_setname             ; the name the entry has (after
                                        ; xv_sftbind: it reads what the
                                        ; open's search left)
        clc
        ret
f3D_big:
        mov     dword ptr [esi+SFT_FLAGS],0     ; the slot back, unused
        mov     ax,ERR_ACCESS
        stc
        ret

; A DIRECTORY OF THAT NAME IS NOT "FILE NOT FOUND".  DOS found the
; entry and refused to open it, so a program trying a directory heard
; "access denied" - FIND says "Access denied - C:\DOS" and FC "cannot
; open C:\DOS - Permission denied", and both said "not found" here.
; The search above leaves directories out, so a miss looks again for
; one; nothing else changes.
f3D_isdir:
        mov     eax,[oc_long]
        mov     [srch_long],eax
        mov     eax,[oc_llen]
        mov     [srch_llen],eax
        call    fat_srchname              ; no file matched: a hit now is
        jc      f3D_nofile              ; a directory
        mov     ax,ERR_ACCESS
        stc
        ret
f3D_nofile:
        mov     ax,ERR_NOFILE
        stc
        ret
f3D_full:
        mov     ax,ERR_NOHANDLES
        stc
        ret
f3D_locked:
        mov     ax,ERR_ACCESS           ; it is mounted as a drive letter
        stc
        ret
f3D_ro:
        mov     ax,ERR_ACCESS           ; read-only, and asked to write
        stc
        ret
f3D_share:                              ; AX = ERR_SHARING already, and
        stc                             ; INT 24h has had its say
        ret

f3D_deny:                               ; a bad access: "invalid access code",
        mov     ax,ERR_BADACCESS        ; 12, as MS-DOS 6.22 answers 3D7Fh
        jmp     i21_fail                ; (KERN3.TXT, measured; it was 5)

;---------------------------------------------------------------------
; om_badshare - AL = an open mode byte -> CF when its sharing is 5, 6 or
;               7, which a program may not ask for.  0-4 are
;               compatibility and the deny modes.  Every register kept.
;
; REFUSED WITH 12, "invalid access code", as DOS4SRC dos\open.asm
; (Check_Access_AX) refuses a sharing past deny none - 7, an FCB's
; (OM_NETFCB), only a server's own call may give.  MS-DOS 6.22 refuses
; 3D50h, 3D60h, 3D70h to 3D72h, and 6Ch with BL = 50h, 60h and 70h to
; 72h, with 12 and no INT 24h, on a disk and under Windows for
; Workgroups' redirector on a share (SHR.TXT, measured 2026-12-13).
; Until 2026-12-13 3Dh and 6Ch/716Ch let 5 and 6 through, and SHARE.INC's
; share_csi then read share_cuca, a table of 15 words, at 15 to 20 - past
; its end, into share_on and the bytes after it - so whether such an open
; was taken beside another depended on what those bytes held (KDT.TXT
; Q3); 7 went through until SHR, as compatibility mode.
;---------------------------------------------------------------------
om_badshare:
        push    eax
        and     al,OM_SHARE
        cmp     al,OM_DENYNONE + 1      ; CF: 0-4
        pop     eax                     ; POP leaves the flags alone
        cmc                             ; 0-4: CF clear, 5-7: CF set
        ret

oc_long     dd  0                       ; srch_long and srch_llen, as
oc_llen     dd  0                       ; open_core's search found them
oc_fcb      db  0                       ; 1 while fcb_openx calls: a
            db  0,0,0                   ; read-only file may open to write

;=====================================================================
; WAITING FOR A KEY, AND INT 28h
;
; DOS issues INT 28h while it has nothing to do but wait for the
; keyboard, and it is the only moment at which a resident program is
; allowed to call DOS back: a TSR that wants to do file work does it
; from this hook, because everywhere else the DOS it would be calling
; is already inside a call of its own.  PRINT's background spooling is
; the canonical use and the reason the hook exists.
;
; SO THE WAIT HAS TO BE OURS, not PMIO's.  IOS_CONIN blocks on a HLT
; inside the keyboard driver, which is the right thing for a driver to
; do and leaves no room for anything to happen in between.  Every DOS
; path that waits for a key now goes through dos_conin, which polls
; IOS_CONSTAT and idles.
;
; WHOSE INT 28h?  This is where PM-DOS differs from a real DOS and the
; difference is worth stating plainly.  The handler a TSR installs is
; REAL-MODE code, reachable only in V86, so INT 28h can only be issued
; while a DOS box is running - and only then is it issued.  A native
; 32-bit program waiting at the prompt (COMMAND.COM, most of the time)
; idles without it, because there is nothing on the other end: a
; 32-bit program cannot go resident here, so a 32-bit INT 28h would be
; a call to an empty room.
;
; A TSR loaded in one DOS box and popped up from ANOTHER is the real
; goal and this is a step towards it, not the whole of it - the rest is
; INT 9 and belongs with the ring-3 work.
;=====================================================================

;---------------------------------------------------------------------
; dos_conin - wait for a key, letting the idle hook run.  AX = the key,
;             exactly as IOS_CONIN would have returned it - through a
;             console driver when there is one (con_krd, DEVLOAD.INC).
; kbd_conin - the same from the keyboard itself, with its scan codes,
;             for 21h/F007h: a full-screen program reads the BIOS's
;             keys, under MS-DOS as here, and never ANSI.SYS's meanings
;---------------------------------------------------------------------
dos_conin:
IFDEF EXIT_TRACE
        cmp     byte ptr ds:[GV_PARK + GVP_XT],0
        je      dci_noxt
        mov     byte ptr ds:[GV_PARK + GVP_XT],0
        XTMARK32 69,051h                ; 'Q': back from Windows, and a
dci_noxt:                               ; key is waited for - the prompt
ENDIF
        call    con_kst
        jnz     dci_have
        call    dos_idle
        jmp     short dos_conin
dci_have:
        jmp     con_krd

kbd_conin:
        call    dword ptr ds:[IOS_CONSTAT]
        jnz     kci_have
        call    dos_idle
        jmp     short kbd_conin
kci_have:
        call    dword ptr ds:[IOS_CONIN]
        ret

;---------------------------------------------------------------------
; dos_idle - one pass of doing nothing, as usefully as possible.  The
;            32-bit drivers that asked are told, at most once a tick
;            (nd_idlecall: SMBFS answers its servers' oplock breaks; OP56).
;            An interrupt a resident driver is owed goes next (IRQX.INC):
;            a key that the wait is for may be the next thing it does.
;---------------------------------------------------------------------
dos_idle:
        call    nd_idlecall
        call    irx_try
        jnc     di_ran
        call    dos_int28
        jc      di_hlt                  ; nothing was called: sleep instead
di_ran:
        ret                             ; something ran; go round again at
                                        ; once rather than at 18.2Hz
di_hlt:
        sti
        hlt                             ; the timer will do
        ret

;---------------------------------------------------------------------
; dos_int28 - issue INT 28h into the DOS box, if there is one and if
;             this is a safe moment.  CF set = not issued.
;
; The safety rules are DOS's own, and they are why InDOS is a counter:
;
;   InDOS must be exactly 1.  It is 1 because of the very call that is
;   waiting - the 21h/01h or 3Fh we are inside - and anything higher
;   means a critical-error handler or an INT 23h is stacked on top of
;   that, which is not an idle system by any reading.
;
;   The critical-error flag must be clear.  A pop-up during "Abort,
;   Retry, Fail?" would be talking to a DOS that is halfway through
;   failing.
;
;   And no excursion may already be running, because vdm_ctx is a
;   single context and this borrows it.
;---------------------------------------------------------------------
dos_int28:
        cmp     dword ptr ds:[vdm_busy],0
        je      d28_no                  ; no box, no real-mode handler
        cmp     dword ptr ds:[dpmi_rmact],0
        jne     d28_no
        cmp     word ptr ds:[xms_cbseg],0
        je      d28_no
        cmp     byte ptr ds:[DOS_INDOS],1
        jne     d28_no
        cmp     byte ptr ds:[DOS_ERRFLG],0
        jne     d28_no

        pushad
        ; A register structure of our own, filled from the GUEST'S OWN
        ; parked context - every register, not just the stack.
        ;
        ; The temptation is to zero it, on the reasoning that an idle
        ; hook has no arguments.  But INT 28h on a real DOS is an
        ; interrupt taken at a moment when the program was in the
        ; middle of something, so the handler sees whatever was live -
        ; and in particular it sees a plausible DS.  Handing it zeroes
        ; would be handing it a machine state no real DOS ever
        ; produces, and the first TSR to assume something about DS
        ; would fail here and nowhere else.
        mov     edi,OFFSET idle_rmcs
        call    rmcs_fromctx            ; (IRQX.INC)

        mov     dword ptr ds:[dpmi_rmcs],OFFSET idle_rmcs
        mov     byte ptr ds:[dpmi_rmint],28h
        mov     word ptr ds:[dpmi_rmwords],0
        call    dpmi_simint             ; borrows the box's own V86 loop
        popad
        jc      d28_no
        clc
        ret
d28_no:
        stc
        ret

;=====================================================================
; CHARACTER DEVICES
;
; Until v0.30 there was exactly one, CON, recognised by comparing four
; bytes.  Everything else - NUL, PRN, LPT1, AUX - fell through to the
; file path, so "VER > NUL" CREATED A FILE CALLED NUL and every batch
; file in the world quietly littered the disk it ran from.
;
; A device is now a name looked up in one table, and that lookup has
; to happen at every call that takes a path, not just at open: DEL,
; REN, MD, RD and the attribute calls all have to refuse, or the file
; system gets a chance to invent an entry with a reserved name that
; nothing can afterwards open.
;=====================================================================

;---------------------------------------------------------------------
; dev_find - is the ASCIIZ path at ESI a character device?
;            CF clear: EAX = device id, kind + unit * DEV_UNIT.
;            CF set:   it names a file.  Every register but EAX kept.
;
; DOS matches a device in ANY directory and under ANY extension:
; "NUL", "C:\TEMP\NUL" and "NUL.TXT" are all the bit bucket.  So this
; takes the last path component, stops at the dot, and looks up what
; is left of it.  That rule is the reason no file may be called NUL,
; and it is why the check belongs on the whole path rather than on the
; first three characters of it.
;---------------------------------------------------------------------
dev_find:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi

        mov     edx,esi                 ; EDX = start of the last component
df_scan:
        mov     al,[esi]
        or      al,al
        jz      df_last
        cmp     al,'\'
        je      df_sep
        cmp     al,'/'
        je      df_sep
        cmp     al,':'
        jne     df_next
df_sep:
        lea     edx,[esi+1]             ; ...moved on by every separator
df_next:
        inc     esi
        jmp     short df_scan

df_last:
        mov     edi,OFFSET dev_name     ; blank-padded to eight, as the
        mov     eax,20202020h           ; table entries are
        mov     [edi],eax
        mov     [edi+4],eax
        xor     ecx,ecx
df_copy:
        mov     al,[edx]
        or      al,al
        jz      df_look
        cmp     al,'.'
        je      df_look                 ; the extension is not part of it
        cmp     ecx,8
        jae     df_no                   ; longer than eight: not a device
        cmp     al,'a'
        jb      df_up
        cmp     al,'z'
        ja      df_up
        sub     al,20h
df_up:
        mov     [edi+ecx],al
        inc     ecx
        inc     edx
        jmp     short df_copy

df_look:
        or      ecx,ecx
        jz      df_no                   ; an empty component names nothing

        ; THE LOADED DRIVERS FIRST, and the order is the whole point
        ; of loading one: ANSI.SYS is a CON driver, and a CON that
        ; loses to the built-in console is a CON that does nothing.
        ; DOS puts a loaded driver at the FRONT of the chain for the
        ; same reason and gets the same answer.
        call    dl_lookup
        jnc     df_hit2
        mov     esi,OFFSET dev_tab
df_try:
        cmp     dword ptr [esi],0       ; a zero name ends the table
        je      df_no
        push    esi
        mov     edi,OFFSET dev_name
        mov     ecx,8
        repe    cmpsb
        pop     esi
        je      df_hit
        add     esi,DEVT_LEN
        jmp     short df_try
df_hit:
        mov     eax,[esi+8]
df_hit2:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret
df_no:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret

;---------------------------------------------------------------------
; dev_path - the guard every path-taking call wears.  CF set (and the
;            path is an ordinary file) means carry on; CF clear means
;            the caller should fail with the code in AX.
;
; ERR_ACCESS for the calls that would MODIFY the name (delete, rename,
; make and remove directory) and ERR_NOFILE for the ones that merely
; look it up, which is what MS-DOS answers: "ATTRIB NUL" there says
; file not found, and "DEL NUL" says access denied.
;---------------------------------------------------------------------
;
; A DEVICE IN A DIRECTORY THAT IS NOT THERE IS 3, as MS-DOS 6.22 answers
; every call about one (dev_where): its path is walked before the last
; name is looked at.
dev_deny:                               ; -> ERR_ACCESS
        call    dev_find
        jc      dp_file
        mov     ax,ERR_ACCESS
        jmp     short dp_where
dev_hide:                               ; -> ERR_NOFILE
        call    dev_find
        jc      dp_file
        mov     ax,ERR_NOFILE
dp_where:
        push    eax
        call    dev_where
        pop     eax
        jnc     dp_dev
        mov     ax,ERR_NOPATH
        clc
        ret
dp_dev:
        ; A DEVICE IS AT LOCUS 1, if its directory was walked on a disk
        ; (dev_where): MS-DOS's GetPath, DOS4SRC dos\dir2.asm (err_classify)
        mov     byte ptr [call_loc],1
        clc
        ret
dp_file:
        stc
        ret

;---------------------------------------------------------------------
; dev_where - ESI -> a path whose last name dev_find has just called a
;             device.  CF when the directory in front of it is not
;             there; CF clear when it is, when there is none ("NUL",
;             "C:NUL"), on a share, and for MS-DOS's \DEV\ at the root
;             of a drive ("C:\DEV\NUL" and "\DEV\NUL" with no DEV
;             directory).  Every register kept.
;
; MS-DOS 6.22 (KERN3.TXT, measured, K3W.COM): C:\NOSUCH\NUL is 3 to 4Eh,
; 3Dh, 4300h, 3Ch and 6Ch; C:\DEV\NUL and \DEV\NUL are NUL wherever there
; is no DEV directory; C:\DEV\K3D\NUL and C:\K3D\DEV\NUL are 3.  Until
; 2026-12-08 the device opened whatever its directory was.  On a share
; Microsoft's redirector opens it in any directory, there or not.
;---------------------------------------------------------------------
dev_where:
        pushad
        mov     edx,esi
        cmp     byte ptr [esi+1],':'
        jne     dwh_from
        add     edx,2                   ; EDX = past the drive
dwh_from:
        xor     ecx,ecx                 ; ECX -> the last separator
        mov     edi,edx
dwh_scan:
        mov     al,[edi]
        or      al,al
        jz      dwh_scanned
        cmp     al,'\'
        je      dwh_sep
        cmp     al,'/'
        jne     dwh_next
dwh_sep:
        mov     ecx,edi
dwh_next:
        inc     edi
        jmp     short dwh_scan
dwh_scanned:
        or      ecx,ecx
        jz      dwh_ok                  ; no directory in front of it
        mov     eax,ecx                 ; "\DEV\": the last separator four
        sub     eax,edx                 ; on from a first one
        cmp     eax,4
        jne     dwh_look
        mov     al,[edx]
        cmp     al,'\'
        je      dwh_dev
        cmp     al,'/'
        jne     dwh_look
dwh_dev:
        mov     eax,[edx+1]             ; "DEV" and the separator
        or      eax,00202020h           ; the letters in lower case
        and     eax,00FFFFFFh
        cmp     eax,'ved'               ; "dev" (wasm stores it reversed)
        je      dwh_ok
dwh_look:
        call    net_drive_num           ; ESI: a share's is the server's
        jnc     dwh_ok
        call    resolve_parent
        jc      dwh_out                 ; CF: not there
dwh_ok:
        clc
dwh_out:
        popad
        ret

;---------------------------------------------------------------------
; dev_out - write AL to the device whose id is in EDX.  All registers
;           preserved.  There is no error return, and there is nowhere
;           for one to go: the DOS character-output calls this serves
;           have never had one.  A printer, serial port or loaded driver
;           that refuses the byte raises INT 24h (crit_prn, crit_aux,
;           crit_dev in CRITERR.INC), and a Fail moves crit_nfail (fn40).
;---------------------------------------------------------------------
dev_out:
        cmp     dl,DEV_CON
        je      do_con
        cmp     dl,DEV_PRN
        je      do_prn
        cmp     dl,DEV_AUX
        je      do_aux
        cmp     dl,DEV_LOADED
        je      do_loaded
do_nul:
        ret                             ; DEV_NUL, and anything unknown
do_loaded:
        jmp     dl_out                  ; DH is its row; its RET is ours
do_con:
        jmp     con_put                 ; the screen, or ANSI.SYS's

do_prn:                                 ; INT 17h through md_lpt, and INT 24h
        jmp     crit_prn                ; if the printer refuses (CRITERR.INC)
do_aux:                                 ; INT 14h through md_com, the same
        jmp     crit_aux

;---------------------------------------------------------------------
; md_lpt - INT 17h, under MODE's settings (fF1_mode).  AX = the call's
;          AX (AH the function, AL the byte), EDX = the port, 0 for
;          LPT1.  -> AX as the call answers it.  EBX, ECX and EDX are
;          used; the rest preserved.
; md_com - INT 14h the same way.  EAX, EBX, ECX = the call's registers,
;          EDX = the port -> EAX, EBX, ECX as it answers.
;
; MS-DOS'S MODE LEFT A RESIDENT PART ON INT 17h AND INT 14h, AND THESE
; ARE ITS RULES (DOS4SRC cmd\mode\rescode.asm; the status answers as
; MS-DOS 6.22's MODE gave them, with COM1 in loopback, 2026-12-04):
; the kernel's PRN and AUX devices come
; here, and so does a DOS box's own INT 17h and INT 14h (vdm_i17,
; vdm_i14), so a printer goes where MODE said whoever is printing.
;
; A PRINTER SENT TO A SERIAL PORT (MODE LPTn=COMm): 01h, initialise,
; is "not busy" at once.  00h sends the byte through md_com, the serial
; port's own RETRY= and all, and is 90h ("not busy, selected") or 09h
; (time-out, I/O error) after it.  Anything else asks the serial port
; for its status: CTS or DSR is 90h, neither is 10h ("busy").
;
; RETRY= ON A PRINTER: every call but the status is tried again for as
; long as it times out - for E, B, R and P alike, which is why MODE
; says "Infinite retry" for each of them - and the letter only changes
; what 02h answers for a printer that is busy: 29h for E, 90h for R,
; the BIOS's own answer for B and P.  ON A SERIAL PORT the same, with
; 03h the status call: 8E00h for E, 6030h for R.
;
; THE BREAK KEY ends the trying, where MS-DOS's ended it with the
; BIOS's break flag: a printer that is never switched on must not take
; the machine with it.  The mark is only read here, and the console
; still finds it and makes a ^C of it.  The answer is then AH = FFh
; for a printer, which is what MS-DOS's gives, and the time-out itself
; for a serial port.
;---------------------------------------------------------------------
md_lpt:
        cmp     edx,3
        jae     md_int17
        cmp     byte ptr [md_route+edx],0
        jne     mdl_route
        movzx   ebx,byte ptr [md_lretry+edx]
        or      ebx,ebx
        jz      md_int17
        mov     ecx,eax                 ; the call, for every try
mdl_try:
        mov     eax,ecx
        call    md_int17
        cmp     ch,02h
        je      mdl_status
        test    ah,01h                  ; timed out?
        jz      mdl_out
        cmp     byte ptr ds:[DOSDATA + GNLS_BRKFLAG],0
        je      mdl_try
        mov     ah,0FFh
mdl_out:
        ret
mdl_status:
        test    ah,80h                  ; not busy: as it is
        jnz     mdl_out
        cmp     bl,RETRY_E
        je      mdl_ste
        cmp     bl,RETRY_R
        jne     mdl_out
        mov     ah,90h
        ret
mdl_ste:
        mov     ah,29h
        ret

mdl_route:
        movzx   edx,byte ptr [md_route+edx]
        dec     edx                     ; COM1 is port 0
        cmp     ah,01h
        je      mdr_init
        push    eax
        cmp     ah,00h
        jne     mdr_status
        mov     ah,01h                  ; the byte, by the serial port
        call    md_com
        test    ah,80h
        pop     eax
        mov     ah,90h
        jz      mdl_out
        mov     ah,09h
        ret
mdr_status:
        mov     ah,03h
        call    md_com
        test    al,30h                  ; DSR or CTS
        pop     eax
        mov     ah,90h
        jnz     mdl_out
        mov     ah,10h
        ret
mdr_init:
        mov     ah,80h
        ret

md_com:
        cmp     edx,4
        jae     md_int14
        cmp     byte ptr [md_cretry+edx],0
        je      md_int14
        push    ecx
        push    ebx
        push    eax                     ; the call, for every try
mdc_try:
        mov     eax,[esp]
        mov     ebx,[esp+4]
        mov     ecx,[esp+8]
        call    md_int14
        cmp     byte ptr [esp+1],03h    ; the call's AH: the status?
        je      mdc_status
        test    ah,80h                  ; timed out?
        jz      mdc_out
        cmp     byte ptr ds:[DOSDATA + GNLS_BRKFLAG],0
        je      mdc_try
mdc_out:
        add     esp,12
        ret
mdc_status:
        cmp     byte ptr [md_cretry+edx],RETRY_E
        je      mdc_ste
        cmp     byte ptr [md_cretry+edx],RETRY_R
        jne     mdc_out
        mov     ax,6030h                ; both registers empty, DSR, CTS
        jmp     short mdc_out
mdc_ste:
        mov     ax,8E00h                ; time-out, framing, parity, overrun
        jmp     short mdc_out

;--- the BIOS calls themselves: AX (and BX, CX) and the port in DX ----
md_int17:
        call    dev_prep
        mov     word ptr ds:[RMR_EAX],ax
        mov     word ptr ds:[RMR_EDX],dx
        mov     al,17h
        call    dword ptr ds:[IOS_REALINT]
        mov     ax,word ptr ds:[RMR_EAX]
        ret
md_int14:
        call    dev_prep
        mov     word ptr ds:[RMR_EAX],ax
        mov     word ptr ds:[RMR_EBX],bx
        mov     word ptr ds:[RMR_ECX],cx
        mov     word ptr ds:[RMR_EDX],dx
        mov     al,14h
        call    dword ptr ds:[IOS_REALINT]
        mov     ax,word ptr ds:[RMR_EAX]
        mov     bx,word ptr ds:[RMR_EBX]
        mov     cx,word ptr ds:[RMR_ECX]
        ret

;---------------------------------------------------------------------
; prn_init - INT 17h AH=01h on every printer port the BIOS listed at
;            40:08, once, at boot.  All registers preserved.
;
; IO.SYS DOES THIS AND IT TURNS OUT TO MATTER.  The BIOS's own POST
; leaves a parallel port's control register as it pleases - on 86Box's
; p3bf it reads F0h: interrupt enable on, SELECT and INIT low - and
; MS-DOS's printer device initialises every port as it loads, which
; puts the register at 0Ch (SELECT and INIT high, no interrupt), the
; state everything written since 1981 assumes.  PM-DOS never touched
; the ports, so a machine booted by it kept the POST state, and
; Windows for Workgroups 3.11's VPD - its virtual printer device, which
; is new in 3.11 - never came back from its initialisation on that
; port: Windows stayed on its logo for good, with no DOS call to
; trace.  With the port in IO.SYS's state VPD is content (2026-10-06,
; the WfW runs wfw_a4/a5/x1 in NOTES).  A port with no printer on it
; answers the init with a status byte and nothing else happens.
;---------------------------------------------------------------------
prn_init:
        push    eax
        push    ecx
        push    edx
        xor     ecx,ecx
pi_one:
        movzx   eax,word ptr ds:[BDA_LPT1 + ecx*2]
        or      eax,eax
        jz      pi_next
        call    dev_prep
        mov     byte ptr ds:[RMR_EAX+1],01h     ; AH=01h: initialise
        mov     byte ptr ds:[RMR_EDX],cl        ; DX = the port's number
        mov     al,17h
        call    dword ptr ds:[IOS_REALINT]
pi_next:
        inc     ecx
        cmp     ecx,3
        jb      pi_one
        pop     edx
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; dev_in - read one byte from the device whose id is in EDX.
;          -> AL, AH = 0.  CF set at end of input.
;          Every register but EAX preserved.
;
; NUL and the printer are write-only, so a read of either is an
; immediate end of file - which is exactly the answer that makes
; "PROG < NUL" behave, and the reason DOS programs test for it.
;
; The serial port does NOT block HERE: a port with no byte ready reads
; as end of file too.  That is what 06h needs, which must never wait,
; and what 03h's own wait is built on.  The reads that wait for a byte
; as DOS's do - 01h, 07h, 08h, 0Ah and 3Fh - come through dev_get,
; below, whose wait the keyboard can end.
;---------------------------------------------------------------------
dev_in:
        cmp     dl,DEV_CON
        je      di_con
        cmp     dl,DEV_AUX
        je      di_aux
        cmp     dl,DEV_LOADED
        je      di_loaded
        cmp     dl,DEV_CLOCK
        je      di_clock
di_eof:
        stc                             ; DEV_NUL, DEV_PRN, anything unknown
        ret
di_loaded:
        jmp     dl_in                   ; DH is its row; its RET is ours
di_clock:                               ; CLOCK$ a byte at a time: its
        call    clk_rec                 ; record's first, as MS-DOS 6.22's
        movzx   eax,byte ptr [clk_buf]  ; gives a cooked read (f3F_dev)
        clc
        ret
di_con:
        call    dos_conin
        clc
        ret
di_aux:
        push    edx
        call    dev_prep                ; INT 14h AH=03h - line status
        mov     byte ptr ds:[RMR_EAX+1],03h
        mov     byte ptr ds:[RMR_EDX],dh
        mov     al,14h
        call    dword ptr ds:[IOS_REALINT]
        test    byte ptr ds:[RMR_EAX+1],1       ; data ready?
        jz      di_none
        call    dev_prep                ; INT 14h AH=02h - receive
        mov     byte ptr ds:[RMR_EAX+1],02h
        mov     byte ptr ds:[RMR_EDX],dh
        mov     al,14h
        call    dword ptr ds:[IOS_REALINT]
        test    byte ptr ds:[RMR_EAX+1],80h     ; AH bit 7 = the read failed
        jnz     di_none
        movzx   eax,byte ptr ds:[RMR_EAX]
        pop     edx
        clc
        ret
di_none:
        pop     edx
        stc
        ret

;---------------------------------------------------------------------
; dev_get - dev_in for a read that waits: 01h, 07h, 08h, 0Ah and 3Fh.
;           Every device but the serial port is dev_in as it is.
;           -> AL, AH = 0.  CF set at end of input.  Every register
;           but EAX preserved.
;
; A SERIAL PORT IS WAITED ON, as MS-DOS's AUX driver waits (msaux.asm,
; AUX$READ).  CTTY COM1 depends on it: the shell's line comes from the
; port, and a read that called a pause in the typing the end of input
; ended the line at every pause.
;
; THE KEYBOARD CAN END THE WAIT, which is why dev_in never waited: a
; program reading a port with nothing on it could not be got out of.
; Each round looks at the machine's own keyboard as MS-DOS's input
; loop does (STATCHK, DSKSTATCHK) - a ^C or the Break key there is
; acted on by brk_check's rules - except for 07h, which takes ^C as a
; key.  A Break mark that is not acted on here ends the read as end of
; input instead, and stays for the console to find, as md_com leaves
; it.
;
; A PORT THE BIOS DID NOT FIND (its word at 40:00 is 0) has nothing to
; wait for, and reads as end of input at once, as before.
;
; THE WAIT DOES NOT SLEEP.  Nothing raises an interrupt for the port,
; and its receiver holds one byte, so a HLT until the next timer tick
; would drop most of a line pasted into the terminal.  Each round gives
; the 32-bit drivers' idle moment (nd_idlecall, once a tick), a resident
; driver's owed interrupt and INT 28h their turn instead, as MS-DOS's
; input loop gives INT 28h its turn.
;
; A RECEIVE THAT FAILS - a time-out, a framing or a parity error - gives
; no byte, and the wait goes on.  An overrun's byte is good: the one
; lost was the one before it.  A BIOS that waits for DSR first (IBM's
; does) times out on every byte from a cable without that wire, and
; reads nothing at all through it; Ctrl+Break still ends the wait.
;---------------------------------------------------------------------
dev_get:
        cmp     dl,DEV_AUX
        jne     dev_in                  ; its RET is ours
        push    ecx
        movzx   ecx,dh                  ; the port's number
        cmp     ecx,4
        jae     dg_none
        cmp     word ptr ds:[BDA_COM1 + ecx*2],0
        je      dg_none                 ; no such port: nothing will come
dg_poll:
        call    dev_prep                ; INT 14h AH=03h - line status
        mov     byte ptr ds:[RMR_EAX+1],03h
        mov     byte ptr ds:[RMR_EDX],dh
        mov     al,14h
        call    dword ptr ds:[IOS_REALINT]
        test    byte ptr ds:[RMR_EAX+1],1       ; data ready?
        jz      dg_idle
        call    dev_prep                ; INT 14h AH=02h - receive
        mov     byte ptr ds:[RMR_EAX+1],02h
        mov     byte ptr ds:[RMR_EDX],dh
        mov     al,14h
        call    dword ptr ds:[IOS_REALINT]
        test    byte ptr ds:[RMR_EAX+1],8Ch     ; time-out, framing, parity
        jnz     dg_idle
        movzx   eax,byte ptr ds:[RMR_EAX]
        pop     ecx
        clc
        ret
dg_idle:
        cmp     byte ptr [sin_raw],0    ; 07h: ^C is a key, not a break
        jne     dg_mark
        call    brk_check
dg_mark:
        cmp     byte ptr ds:[DOSDATA + GNLS_BRKFLAG],0
        jne     dg_none                 ; a Break that was not acted on
        call    nd_idlecall             ; the drivers' idle moment (NDLOAD)
        call    irx_try
        jnc     dg_poll                 ; something ran: look again at once
        call    dos_int28
        jmp     dg_poll
dg_none:
        pop     ecx
        stc
        ret

;---------------------------------------------------------------------
; dev_brk - a ^C typed at the device in EDX, which is the console (CTTY):
;           "^C" and a new line back to it, where the person typing is,
;           then ctrl_break - which says it on the screen too, and
;           returns only if the INT 23h handler lets the read go on.
;           All registers preserved.
;---------------------------------------------------------------------
dev_brk:
        push    eax
        mov     al,'^'
        call    dev_out
        mov     al,'C'
        call    dev_out
        mov     al,13
        call    dev_out
        mov     al,10
        call    dev_out
        pop     eax
        jmp     ctrl_break              ; its RET is ours

;---------------------------------------------------------------------
; aux_stat - AL = FFh if EDX is a serial port with a byte waiting, 0
;            if not, and 0 for every other device.  INT 14h AH=03h,
;            which reads the line status and leaves the byte.  Every
;            register but EAX preserved.
;---------------------------------------------------------------------
aux_stat:
        xor     eax,eax
        cmp     dl,DEV_AUX
        jne     ast_out
        push    ecx
        movzx   ecx,dh                  ; the port's number
        cmp     ecx,4
        jae     ast_none
        cmp     word ptr ds:[BDA_COM1 + ecx*2],0
        je      ast_none                ; no such port
        call    dev_prep
        mov     byte ptr ds:[RMR_EAX+1],03h
        mov     byte ptr ds:[RMR_EDX],dh
        mov     al,14h
        call    dword ptr ds:[IOS_REALINT]
        xor     eax,eax
        test    byte ptr ds:[RMR_EAX+1],1       ; data ready?
        jz      ast_none
        mov     al,0FFh
ast_none:
        pop     ecx
ast_out:
        ret

;---------------------------------------------------------------------
; dev_prep - zero the thunk's register frame.  EAX and the frame are
;            the only things it touches.
;---------------------------------------------------------------------
dev_prep:
        push    ecx
        push    edi
        push    eax
        mov     edi,RMFRAME
        xor     eax,eax
        mov     ecx,RMFRAME_LEN / 4
        rep     stosd
        pop     eax
        pop     edi
        pop     ecx
        ret

;---------------------------------------------------------------------
; sft_dev - EDX = the device id of the SFT entry at ESI.  Only
;             meaningful when SFTF_DEVICE is set; the standard handles
;             start as DEV_CON, which is id zero, so a slot that has
;             never been told otherwise IS the console.
;---------------------------------------------------------------------
sft_dev:
        mov     edx,[esi+SFT_DEVID]
        ret

;---------------------------------------------------------------------
; sft_devopen - ESI -> a free entry, EDX = a device id, ECX = the access
;               (0 read, 1 write, 2 both): the entry is that device's,
;               open, and stamped with the time and date of the open
;               (sft_devstamp).  open_core's and create_core's, and
;               sft_init's and 4Ch's for the standard handles.  All
;               registers kept.
;
; sft_devstamp - ESI -> a device's entry: the time and date now in it.
;               All registers kept.
;
; A DEVICE'S ENTRY HAS THE TIME AND DATE OF ITS OPEN, as MS-DOS gives it:
; DEVNAME puts DATE16's in the directory entry it makes up for the device
; and DOOPEN copies them into the SFT (DOS4SRC dos\dir2.asm,
; dos\mknode.asm).  5700h answers them, and the standard handles have the
; boot's (measured, MS-DOS 6.22: DEV47.TXT 2.3).  Until 2026-12-21 the
; entry had none and 57h called a device a bad handle (AFTER-REVIEW item
; 49 D3).
;---------------------------------------------------------------------
sft_devopen:
        mov     dword ptr [esi+SFT_FLAGS],SFTF_INUSE OR SFTF_DEVICE
        mov     [esi+SFT_MODE],ecx
        mov     [esi+SFT_DEVID],edx
sft_devstamp:
        push    eax
        call    get_dostime
        mov     [esi+SFT_TIME],ax
        call    get_dosdate
        mov     [esi+SFT_DATE],ax
        pop     eax
        ret

;--- the table.  Eight blank-padded characters, then the id ----------
DEVT_LEN        EQU     12
dev_tab:
        db  'CON     '
        dd  DEV_CON
        db  'NUL     '
        dd  DEV_NUL
        db  'PRN     '
        dd  DEV_PRN
        db  'LPT1    '
        dd  DEV_PRN
        db  'LPT2    '
        dd  DEV_PRN + 1 * DEV_UNIT
        db  'LPT3    '
        dd  DEV_PRN + 2 * DEV_UNIT
        db  'AUX     '
        dd  DEV_AUX
        db  'COM1    '
        dd  DEV_AUX
        db  'COM2    '
        dd  DEV_AUX + 1 * DEV_UNIT
        db  'COM3    '
        dd  DEV_AUX + 2 * DEV_UNIT
        db  'COM4    '
        dd  DEV_AUX + 3 * DEV_UNIT
        db  'CLOCK$  '                  ; the clock, as 2Ah-2Dh have it
        dd  DEV_CLOCK                   ; (clk_rec, clk_put)

        ; EMMXXXX0, and ONLY WHEN THERE IS EXPANDED MEMORY.  The name
        ; is written here by ems_hdr and is eight FFh bytes until then
        ; - a name no path component can be, so the row is unreachable
        ; on a machine with no manager.  A table entry that appeared
        ; only when a feature existed had to be either built at run
        ; time or hidden behind a flag tested on every lookup, and
        ; overwriting eight bytes once is the cheaper half of that.
        ;
        ; This is the SECOND way a program detects EMS.  The first and
        ; recommended one is reading the INT 67h vector, which EMS.INC
        ; also serves; the LIM specification warns against this one
        ; because opening a device can have side effects on some
        ; managers.  It has none here.
ems_devname:
        db  0FFh,0FFh,0FFh,0FFh,0FFh,0FFh,0FFh,0FFh
        dd  DEV_EMM

        ; THE END OF THE TABLE.  CLOCK$ was left out of it until
        ; 2026-12-21, on the grounds that a clock device beside 2Ah-2Dh
        ; would be half a clock; MS-DOS 6.22 opens CLOCK$, reads and sets
        ; the date and time through it, and calls the name a device in
        ; every directory, and so does this now (AFTER-REVIEW item 49 D4)
        ; - through the same clock as 2Ah-2Dh, so the two agree.  Its
        ; header ends the chain, after PRN's, and the list of lists
        ; points at it (GLOL_HCLOCK, VDM.INC; item 54 Q3), as 6.22's.
        db  0,0,0,0,0,0,0,0
        dd  0
dev_name    db  '        '

;=====================================================================
; 3Eh - close handle BX
;=====================================================================
fn3E:
        movzx   ebx,word ptr [ebp+F_EBX]
        cmp     ebx,3                   ; the standard handles stay open
        jb      f3E_ok
        call    sft_get
        jc      f3E_bad
        call    sft_close               ; flushes size/cluster/FAT if dirty
        jc      f3E_bad                 ; refused: 6, the handle closed
        cmp     byte ptr [sc_gone],0    ; all the same (sc_body); and 6
        jne     f3E_gone                ; if the entry was not the file's
f3E_ok:
        jmp     i21_ok
f3E_bad:
        jmp     i21_ebadh
f3E_gone:
        jmp     i21_gone

;---------------------------------------------------------------------
; sft_flush - put the SFT entry at ESI on the disk: the size, the first
;             cluster, the stamp and the FAT.  The handle stays open
;             and stays usable, and the DIRTY bit is cleared because it
;             is no longer true.  CF if a write was refused (Fail): the
;             entry is still owed then, and DIRTY stays.
;
; This is the whole of what a close does apart from freeing the slot,
; which is why 68h and 3Eh are one routine with a flag: two copies of
; "write the directory entry back" would be two places for the stamp
; rule to be got wrong.
;---------------------------------------------------------------------
sft_flush:
        pushad
        mov     byte ptr [sc_keepopen],1
        jmp     short sc_body

;---------------------------------------------------------------------
; sft_close - close the SFT entry at ESI, writing back the directory
;             entry and the FAT if the file was written to.  CF if a
;             write was refused (Fail); the slot is freed either way.
;             sc_gone: the entry was no longer the file's (below).
;
; AS MS-DOS 6.22 CLOSES ON A DISK THAT REFUSES: 3Eh and 68h answer 6,
; the close frees the handle all the same, and a 68h's entry is owed
; still - the close after it asks again (measured, KERN4.TXT, K4 S).
; Both said "done" here.  A Fail answered while this runs is what says
; so (crit_nfail), whichever write or read it was.
;---------------------------------------------------------------------
sft_close:
        pushad
        mov     byte ptr [sc_keepopen],0
sc_body:
        mov     eax,[crit_nfail]
        mov     [sc_nfail],eax
        mov     byte ptr [sc_gone],0
        test    dword ptr [esi+SFT_FLAGS],SFTF_NET
        jz      sc_notnet
        cmp     byte ptr [sc_keepopen],0
        jne     sc_netcommit            ; 68h commit: the driver's (OP56)
        call    net_close               ; a close ends the SMB handle (and
        popad                           ; frees the slot): CF, a driver
        ret                             ; that refused (POPAD keeps it)
sc_netcommit:
        ; WHAT THE REDIRECTOR KEEPS GOES TO THE SERVER, and the server's
        ; disk is asked for it (net_commit).  The entry stays owed when
        ; the driver says a kept write was lost, as for a disk that
        ; refuses: 68h answers 6.
        call    net_commit
        jc      scn_lost
        and     dword ptr [esi+SFT_FLAGS],NOT SFTF_DIRTY
        popad
        clc
        ret
scn_lost:
        popad
        stc
        ret
sc_notnet:
        test    dword ptr [esi+SFT_FLAGS],SFTF_DIRTY OR SFTF_RESTAMP
        jz      sc_clear
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jnz     sc_clear
        call    sft_seldrv              ; back onto the file's volume
        jc      sc_clear                ; volume gone - drop the entry

        mov     edi,esi                 ; EDI = the SFT entry
        mov     byte ptr [call_loc],2   ; at the disk, as DirFromSFT puts
                                        ; it (DOS4SRC dos\close.asm)

        ; restore the directory the entry lives in
        xor     al,al
        test    dword ptr [edi+SFT_FLAGS],SFTF_DIRROOT
        jz      sc_ctx
        mov     al,1
sc_ctx:
        mov     edx,[edi+SFT_DIRSTART]
        call    ctx_restore

        mov     ebx,[edi+SFT_DIRENT]
        call    dir_seek                ; ESI -> directory entry
        jc      sc_clear

        ; ONLY IF THE ENTRY IS STILL THE FILE'S: deleted or renamed while
        ; this stayed open, it is free now, or another file's, or this
        ; one's under a new name, and MS-DOS writes nothing then (DOS4SRC
        ; dos\close.asm, CloseEntry).  This wrote the size, the first
        ; cluster and the stamp into whatever was there, and a file made
        ; in the freed entry was given the deleted one's size and clusters
        ; and lost its own (VSH.TXT, V1).  The FAT still goes out.
        ;
        ; AND THE CLOSE SAYS SO, as MS-DOS 6.22's does: 3Eh and 68h answer
        ; 6, an FCB's 10h FFh, and 59h then says 2 at the close's locus,
        ; 2 (08h/03h/02h); 3Eh frees the handle all the same, and a 68h's
        ; entry stays owed, so a second 68h and the close answer 6 again
        ; (measured, LOC5.TXT item 4, GONE.C).  59h's code is noted here,
        ; whoever closes: 46h's close of CX and the sweep at a program's
        ; end answer nothing for it but leave it, as 6.22's do.  Until
        ; 2026-12-20 every one of them said "done".
        cmp     byte ptr [edi+SFT_NAME],0
        je      sc_named                ; not known (SFT_NAME)
        push    esi
        push    edi
        add     edi,SFT_NAME
        mov     ecx,11
        cld
        repe    cmpsb
        pop     edi
        pop     esi
        jne     sc_notfile              ; not the file's any more
sc_named:
        mov     eax,[edi+SFT_SIZE]
        mov     [esi+DE_SIZE],eax
        mov     eax,[edi+SFT_CLUSTER]
        call    de_setclus

        ; The stamp is "now" unless 57h said otherwise, and that
        ; exception is the whole point of 57h: an archiver restoring a
        ; file sets the original date on the handle and closing it must
        ; not throw that away in favour of the wall clock.  A write
        ; after the 57h takes the exception back (sft_wrote).
        ;
        ; THE HANDLE IS GIVEN THE STAMP TOO, as MS-DOS's SetSFTTimes puts
        ; it in the SFT before CloseEntry copies it out (DOS4SRC
        ; dos\close.asm): 5700h after a 68h, or after a copy's close,
        ; answers that time, as 6.22's does (measured, SFT36.TXT N3).  It
        ; answered the open's until 2026-12-21.
        test    dword ptr [edi+SFT_FLAGS],SFTF_SETDT
        jnz     sc_keepdt
        call    get_dostime
        mov     [esi+DE_TIME],ax
        mov     [edi+SFT_TIME],ax
        call    get_dosdate
        mov     [esi+DE_DATE],ax
        mov     [edi+SFT_DATE],ax
        jmp     short sc_stamped
sc_keepdt:
        mov     eax,[edi+SFT_TIME]      ; time and date in one dword
        mov     [esi+DE_TIME],eax
sc_stamped:
        push    esi                     ; exFAT: the run and the valid length,
        mov     esi,edi                 ; which the entry has no room for
        call    xv_sftclose
        pop     esi
        call    fat_dirupdate
sc_flush:
        call    fat_flush
        mov     esi,edi
sc_clear:
        cmp     byte ptr [sc_keepopen],0
        je      sc_free
        ; A commit, not a close.  The entry keeps everything it had
        ; except the claim that it has unwritten data in it - unless a
        ; write was refused, and then that claim is still true, or the
        ; entry was not the file's, and then it is owed for good.
        ;
        ; BUT THE FILE STAYS A WRITTEN ONE (SFTF_RESTAMP): the next commit
        ; or close writes the entry again and stamps it with its own
        ; time, as MS-DOS 6.22 dates a file at its close after a 68h and
        ; at the last close after a copy's (measured, LOC6.TXT E1, F1 and
        ; C6: its 59h locus is then the close's 2).  Clearing DIRTY alone
        ; left the 68h's stamp on the file for good.  DIRTY itself goes:
        ; a volume with nothing unwritten is clean (VOLFLAG.INC).
        call    sc_refused
        jc      sc_owed
        cmp     byte ptr [sc_gone],0
        jne     sc_owed                 ; (CF clear)
        test    dword ptr [esi+SFT_FLAGS],SFTF_DIRTY OR SFTF_RESTAMP
        jz      sc_owed                 ; nothing was owed (CF clear)
        and     dword ptr [esi+SFT_FLAGS],NOT SFTF_DIRTY
        or      dword ptr [esi+SFT_FLAGS],SFTF_RESTAMP
sc_owed:
        popad
        ret                             ; CF: sc_refused's
sc_free:
        call    dl_devclose             ; a loaded driver that asked to know
        call    share_release           ; its locks go with it
        mov     dword ptr [esi+SFT_FLAGS],0
        call    sc_refused
        popad
        ret                             ; CF: sc_refused's

;--- sc_notfile - sc_body's: the entry is not the file's.  Noted for
;--- the call (sc_gone) and for 59h, then on to the FAT.
sc_notfile:
        mov     byte ptr [sc_gone],1
        mov     word ptr [last_err],ERR_NOFILE
        mov     byte ptr [err_onnet],ERRAT_CALL
        jmp     sc_flush

; sc_refused - CF if INT 24h was answered Fail since sc_body began
sc_refused:
        push    eax
        mov     eax,[crit_nfail]
        cmp     eax,[sc_nfail]
        pop     eax
        je      scr_none
        stc
        ret
scr_none:
        clc
        ret

sc_keepopen db  0                       ; sft_flush, rather than sft_close
sc_gone     db  0                       ; the entry was not the file's
            db  0,0
sc_nfail    dd  0                       ; crit_nfail as sc_body began

;=====================================================================
; 3Fh - read.  BX = handle, ECX = count, EDX -> buffer.
;       -> EAX = bytes actually read
;=====================================================================
fn3F:
        mov     ecx,[ebp+F_ECX]         ; many of them - see buf_ok, which is
        call    cbuf_dx                 ; here because THIS is the call that
        jc      buf_deny                ; can name a length longer than the
                                        ; distance from the guest's last
                                        ; addressable byte to the kernel
        call    sft_getbx
        jc      f3F_bad

        ; OPENED FOR WRITING ONLY: 5 at 1, with nothing read - a file's, a
        ; device's, a share's, and a count of 0 too - as MS-DOS's DOS_READ
        ; asks before anything else (DOS4SRC dos\disk.asm; MS-DOS 6.22
        ; measured, LOC6.TXT A1).  This read through it.  40h's half is
        ; fn40's.
        cmp     dword ptr [esi+SFT_MODE],1
        je      i21_eaccess

        test    dword ptr [esi+SFT_FLAGS],SFTF_NET
        jnz     net_read                ; the bytes are on an SMB server
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jnz     f3F_dev

;--- plain file -------------------------------------------------------
        ; A LOCK IN THE WAY is 21h, which the call answers as 5
        ; (i21_fshare).  Asked about only as far as the end of the file,
        ; as MS-DOS 6.22 asks (share_rwchk): a lock past the end stopped a
        ; read of the bytes in front of it until 2026-12-23 (FS63.TXT D2).
        mov     ecx,[ebp+F_ECX]         ; bytes wanted
        mov     al,CE_AREA_DATA         ; reading
        call    share_rwchk
        jc      f3F_lock
        mov     edi,[ebp+F_EDX]         ; destination
        call    file_read
        jc      f3F_ioerr
        mov     [ebp+F_EAX],edx
        jmp     i21_ok

;---------------------------------------------------------------------
; file_read - ESI -> table entry, EDI -> where the bytes go, ECX = how
;             many.  -> EDX = bytes actually delivered (short at end of
;             file), CF on an I/O error.
;
; Lifted out of 3Fh whole so that the FCB API's four read functions
; can have it too.  A record read is a byte read with the position
; worked out beforehand - which is the entire difference between the
; two file APIs, and the reason it would be silly to have two copies
; of the loop that gets the bytes.
;---------------------------------------------------------------------
file_read:
        call    sft_seldrv              ; the file's volume, not the cwd's
        jc      f3F_rioerr
        xor     edx,edx                 ; EDX = bytes delivered

f3F_more:
        or      ecx,ecx
        jz      f3F_eof
        mov     byte ptr [call_loc],2   ; LOCAL_READ's (err_classify)
        mov     eax,[esi+SFT_SIZE]
        sub     eax,[esi+SFT_POS]
        jbe     f3F_eof                 ; at or past end of file

        push    ecx
        push    edx
        push    edi
        call    file_chunk              ; -> EAX = chunk copied (<= ECX)
        pop     edi
        pop     edx
        pop     ecx
        jc      f3F_rioerr
        or      eax,eax
        jz      f3F_eof
        add     edi,eax
        add     edx,eax
        sub     ecx,eax
        jmp     short f3F_more

f3F_eof:
        clc
        ret
f3F_rioerr:
        stc
        ret

f3F_ioerr:
        jmp     i21_eaccess
f3F_lock:
        jmp     i21_fail                ; AX = ERR_LOCKVIOL
f3F_bad:
        jmp     i21_ebadh

;--- a device ---------------------------------------------------------
f3F_dev:
        mov     byte ptr [call_loc],4   ; READDEV's (err_classify)
        call    sft_dev
        ; THE BYTE 4401h GAVE, where a program gave one (f44_set), read
        ; by as MS-DOS's READDEV reads (DOS4SRC dos\disk.asm; MS-DOS 6.22
        ; measured, CLK54.TXT 2.4, 2.5): the NUL bit reads nothing,
        ; whatever the device, CON too; NUL without it is asked for
        ; bytes and gives none (f3F_nulbuf); CON without the console's
        ; input is read a byte at a time (f3F_conbyte).  Its 40h is not
        ; looked at: a read goes on after 5701h or a ^Z as before
        ; (AFTER-REVIEW item 54 Q1, "leave it").
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVSET
        jz      f3F_bydev
        test    byte ptr [esi+SFT_DEVBITS],DEVB_NUL
        jnz     f3F_none
        cmp     dl,DEV_NUL
        jne     f3F_bydev
        mov     al,[esi+SFT_DEVBITS]
        and     al,DEVB_RAW OR DEVB_CIN
        cmp     al,DEVB_CIN             ; cooked and the console's input:
        jne     f3F_nulbuf              ; a line, read as before (f3F_ccon)
f3F_bydev:
        cmp     dl,DEV_CON
        je      f3F_con
        test    dword ptr [esi+SFT_FLAGS],SFTF_RAW
        jz      f3F_cooked
        cmp     dl,DEV_CLOCK
        je      f3F_clock
        cmp     dl,DEV_LOADED
        jne     f3F_other
        ; A LOADED DRIVER IN RAW MODE is asked once, for the whole count
        ; (dl_rawio), as MS-DOS's READDEV asks it (DVRDRAW): what it
        ; gives back is AX, and a Fail to INT 24h is CF and AX = 5.  It
        ; was asked for a byte at a time until 2026-12-24 (item 61 KQ16).
        movzx   eax,dh                  ; its row
        mov     ecx,DEVC_READ
        mov     edi,[ebp+F_EDX]
        mov     edx,[ebp+F_ECX]
        call    dl_rawio
        jc      i21_fail
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
f3F_cooked:
        test    dword ptr [esi+SFT_FLAGS],SFTF_CONIN
        jnz     f3F_ccon                ; CTTY's terminal: a line, typed
f3F_other:
        mov     ecx,[ebp+F_ECX]
        mov     edi,[ebp+F_EDX]
        xor     ebx,ebx                 ; bytes delivered
f3Fo_lp:
        cmp     ebx,ecx
        jae     f3Fo_done
        call    dev_get                 ; which waits for the serial port
        jc      f3Fo_done               ; end of input, and NUL is always
        mov     [edi+ebx],al            ; at the end of its input
        inc     ebx
        ; A LOADED DRIVER IN COOKED MODE gives a line at a time, as DOS
        ; reads one (DOS4SRC disk.asm, READDEV): up to a CR or a ^Z, and
        ; the one that ends it is kept.  RMDOS reads it the same way, so
        ; a driver answers alike on both sides of the handover.
        ;
        ; SO DOES THE SERIAL PORT, now that a read of it waits: DOS
        ; reads every cooked device that way, AUX among them.  Without
        ; it a program reading a line from a CTTY terminal - through C's
        ; stdin, which asks for a whole buffer - would wait for the
        ; buffer to fill rather than for the Enter key.
        ;
        ; AND CLOCK$, whose bytes in a cooked read are its record's first
        ; again and again (di_clock): MS-DOS 6.22's stops after one when
        ; that is a CR or a ^Z, as every cooked device's read stops
        ; (measured, DEV47.TXT 2.4).
        cmp     dl,DEV_LOADED
        je      f3Fo_cooked
        cmp     dl,DEV_CLOCK
        je      f3Fo_cooked
        cmp     dl,DEV_AUX
        jne     f3Fo_lp
f3Fo_cooked:
        test    dword ptr [esi+SFT_FLAGS],SFTF_RAW
        jnz     f3Fo_lp
        cmp     al,13
        je      f3Fo_done
        cmp     al,1Ah
        jne     f3Fo_lp
f3Fo_done:
        mov     [ebp+F_EAX],ebx
        jmp     i21_ok
f3F_none:
        xor     ebx,ebx
        jmp     short f3Fo_done

;--- NUL WITHOUT ITS NUL BIT (4401h took it away) reads as MS-DOS 6.22's:
;--- DOS asks the NUL driver, which moves nothing and says it moved all,
;--- so the count comes back with the buffer as it was - raw, the whole
;--- count; cooked, a byte at a time up to a CR or a ^Z the buffer held
;--- already (DOS4SRC dos\disk.asm, READDEV and NOTRDCON; measured,
;--- CLK54.TXT 2.5).
f3F_nulbuf:
        mov     ecx,[ebp+F_ECX]
        test    dword ptr [esi+SFT_FLAGS],SFTF_RAW
        jnz     f3Fn_out
        mov     edi,[ebp+F_EDX]
        xor     ebx,ebx
f3Fn_lp:
        cmp     ebx,ecx
        jae     f3Fn_out
        mov     al,[edi+ebx]
        inc     ebx
        cmp     al,13
        je      f3Fn_cut
        cmp     al,1Ah
        jne     f3Fn_lp
f3Fn_cut:
        mov     ecx,ebx
f3Fn_out:
        mov     [ebp+F_EAX],ecx
        jmp     i21_ok

;--- CLOCK$ in raw mode: its record (clk_rec), as much of it as was
;--- asked for, and AX = what was asked, as MS-DOS 6.22's answers -
;--- which writes all six bytes for a count of one to five (measured,
;--- DEV47.TXT 2.4); this writes no byte past the count.  A count of 0
;--- reads nothing.
f3F_clock:
        mov     ecx,[ebp+F_ECX]
        jecxz   f3Fk_done
        call    clk_rec
        push    ecx
        cmp     ecx,6
        jbe     f3Fk_part
        mov     ecx,6                   ; the record, and the rest left
f3Fk_part:
        mov     esi,OFFSET clk_buf
        mov     edi,[ebp+F_EDX]         ; checked by cbuf_dx above
        cld
        rep     movsb
        pop     ecx
f3Fk_done:
        mov     [ebp+F_EAX],ecx
        jmp     i21_ok

;--- the console: 0Ah's line, given out as it is asked for -------------
; COOKED, AS MS-DOS 6.22's READCON reads it (DOS4SRC dos\disk.asm;
; measured, CON55.TXT): a line is typed into DOS's own buffer (con_buf:
; 127 characters and the CR) with 0Ah's editor (f0A_edit) - from the
; keyboard whatever handle 0 is, echoed on the screen whatever handle 1
; is, the line before it the template (F1, F3...) - and each read takes
; the next bytes of it up to its count, an LF after the CR; the LF is
; echoed as a read takes it.  What a read leaves is the next read's
; (con_tpos), through any handle on CON, in any program; 0Ah, 01h and
; 08h read the keyboard and leave it.  So a program reading a byte at a
; time gets the whole line, LF and all.  A LINE THAT STARTS WITH ^Z IS
; THE END OF THE INPUT: nothing is given (the ^Z is put in the buffer,
; not counted), and an LF goes to the screen - it is how SORT, or
; anything that reads to the end, is told the typing is over.  Until
; 2026-12-21 each read had an editor of its own, BS alone, that ended
; with the read: a read of one byte took a new key each time, a CR came
; back without its LF, and a program reading a byte at a time to the LF
; waited for ever (FTP did, 2026-10-31).
; Unless 44h/01h put the handle in RAW mode, in which case none of
; that: the caller gets exactly the bytes it asked for, as typed, with
; no echo, no backspace handling, no ^C and no line to wait for.  That
; is what raw mode IS, and it is why an editor asks for it.
f3F_con:
        mov     ecx,[ebp+F_ECX]
        mov     edi,[ebp+F_EDX]
        xor     edx,edx
        test    dword ptr [esi+SFT_FLAGS],SFTF_RAW
        jnz     f3F_conraw
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVSET
        jz      f3Fd_line
        test    byte ptr [esi+SFT_DEVBITS],DEVB_CIN
        jz      f3F_conbyte             ; 4401h took the console's input away
f3Fd_line:
        jecxz   f3Fd_done
        cld
        mov     esi,[con_tpos]
        or      esi,esi
        jnz     f3Fd_give               ; the rest of the last line
        push    ecx
        push    edi
        cmp     byte ptr [con_buf],128
        je      f3Fd_tmpl
        mov     word ptr [con_buf],0FF80h       ; 128 bytes, no template
f3Fd_tmpl:
        mov     edi,OFFSET con_buf
        mov     cl,127
        mov     byte ptr [f0A_dev],0    ; the keyboard
        mov     byte ptr [f0A_scr],1    ; the echo on the screen
        call    f0A_edit                ; a ^C in a DOS box starts the call
        pop     edi                     ; again (ctrl_break)
        pop     ecx
        xor     edx,edx                 ; (the editor's)
        mov     esi,OFFSET con_buf + 2
        cmp     byte ptr [esi],1Ah
        jne     f3Fd_give
        mov     byte ptr [edi],1Ah      ; ^Z first: the end of the input,
        jmp     short f3Fd_lf           ; nothing counted
f3Fd_give:
        lodsb
        mov     [edi+edx],al
        inc     edx
        cmp     al,13
        jne     f3Fd_ncr
        mov     byte ptr [esi],10       ; an LF follows the CR
f3Fd_ncr:
        cmp     al,10
        je      f3Fd_lf
        cmp     edx,ecx
        jb      f3Fd_give
        jmp     short f3Fd_part         ; the count came first: the rest kept
f3Fd_lf:
        xor     esi,esi                 ; the line is all given out, and its
        mov     al,10                   ; LF shown
        call    con_echo
f3Fd_part:
        mov     [con_tpos],esi
f3Fd_done:
        mov     [ebp+F_EAX],edx
        jmp     i21_ok

;--- another device that is the console: CTTY COM1's terminal ---------
; What f3F_con does for the keyboard, done for the device the handle
; is on: a line typed there, edited, and echoed back to it, the CR
; followed by an LF.  MS-DOS reads a device with the console bit the
; same way, making it the console for the length of the read
; (ConSwap), so the echo goes where the typing comes from.  A program
; reading a line from standard input under CTTY - FIND, SORT, a C
; program's stdin - sees the person's typing and gets CR LF lines.
;
; Backspace and DEL rub out (DEL is most terminals' Backspace key); the
; LF of a terminal's CR LF and a NUL are dropped; everything else is
; kept as the keyboard's is, and a line that starts with ^Z is the end
; of the input, as there.  ^C says so on the terminal and breaks.  End
; of input - a port
; the BIOS does not know, or a Break at the machine's own keyboard
; that could not be acted on - ends the read with what there is.
; ESI = the SFT, DL/DH = the device (sft_dev).
f3F_ccon:
        mov     ecx,[ebp+F_ECX]
        mov     edi,[ebp+F_EDX]
        mov     edx,[esi+SFT_DEVID]
        xor     ebx,ebx                 ; bytes delivered
f3Fc_key:
        cmp     ebx,ecx
        jae     f3Fc_done
        call    dev_get                 ; waits for the serial port
        jc      f3Fc_done
        cmp     al,3
        jne     f3Fc_nobrk
        call    dev_brk
        jmp     f3Fc_key
f3Fc_nobrk:
        cmp     al,13
        je      f3Fc_cr
        cmp     al,8
        je      f3Fc_bs
        cmp     al,7Fh
        je      f3Fc_bs
        cmp     al,10
        je      f3Fc_key                ; a terminal's CR LF is one Enter
        or      al,al
        jz      f3Fc_key
        mov     [edi+ebx],al
        inc     ebx
        call    dev_out
        jmp     f3Fc_key
f3Fc_bs:
        or      ebx,ebx
        jz      f3Fc_key
        dec     ebx
        mov     al,8
        call    dev_out
        mov     al,' '
        call    dev_out
        mov     al,8
        call    dev_out
        jmp     f3Fc_key
f3Fc_cr:
        call    dev_out                 ; AL = 13
        or      ebx,ebx                 ; a line that starts with ^Z is
        jz      f3Fc_crst               ; the end of the input, as at
        cmp     byte ptr [edi],1Ah      ; the keyboard (f3Fd_cr)
        jne     f3Fc_crst
        mov     al,10
        call    dev_out
        xor     ebx,ebx
        jmp     f3Fc_done
f3Fc_crst:
        mov     byte ptr [edi+ebx],13
        inc     ebx
        cmp     ebx,ecx
        jae     f3Fc_done
        mov     byte ptr [edi+ebx],10
        inc     ebx
        mov     al,10
        call    dev_out
f3Fc_done:
        mov     [ebp+F_EAX],ebx
        jmp     i21_ok

;--- and the same console with the cooking turned off -----------------
; A zero ASCII code is an extended key - a function or cursor key -
; and raw mode is the mode in which a program wants those.  DOS
; reports one as two bytes, a zero followed by the scan code, and the
; second byte is delivered on the NEXT read if this one has no room
; left, which is why the pending byte is a variable and not a jump.
f3F_conraw:
        or      ecx,ecx
        jz      f3Fd_done
f3Fr_key:
        cmp     edx,ecx
        jae     f3Fd_done
        call    con_rawbyte
        mov     [edi+edx],al
        inc     edx
        jmp     short f3Fr_key

;--- and the console without its console-in bit (4401h took it away),
;--- read as MS-DOS reads any cooked device that is not the console's
;--- input (NOTRDCON, DOS4SRC dos\disk.asm): a byte at a time as raw
;--- mode has them, with no echo and no line editing; a ^C at the front
;--- breaks first (DSKSTATCHK: brk_check); a CR or a ^Z ends the read,
;--- and is kept.  MS-DOS 6.22: "xk" CR is AX = 3, nothing shown; a ^C
;--- typed first is INT 23h, and the read again (measured, CLK54.TXT
;--- 2.4).
f3F_conbyte:
        or      ecx,ecx
        jz      f3Fd_done
f3Fb_key:
        cmp     edx,ecx
        jae     f3Fd_done
        call    brk_check
        call    con_rawbyte
        mov     [edi+edx],al
        inc     edx
        cmp     al,13
        je      f3Fd_done
        cmp     al,1Ah
        jne     f3Fb_key
        jmp     f3Fd_done

;--- con_rawbyte - AL = the console's next byte as raw mode reads it: a
;--- key's character, or an extended key's 00h and then, at the next
;--- call, its scan code (con_pending).  Waits for a key, idling a DOS
;--- box.  AH lost; every other register kept.
con_rawbyte:
        cmp     byte ptr [con_pending],0
        je      crb_read
        mov     al,[con_pending]
        mov     byte ptr [con_pending],0
        ret
crb_read:
        call    dos_conin               ; idles for the DOS box while it waits
        or      al,al
        jnz     crb_out
        mov     [con_pending],ah        ; extended: the scan code follows
crb_out:
        ret

;---------------------------------------------------------------------
; file_chunk - move bytes out of the cluster under SFT_POS.
;
;   ESI = SFT entry, EDI = destination, ECX = bytes still wanted
;   -> EAX = bytes copied (bounded by cluster edge and EOF), CF on I/O
;      error.  Advances SFT_POS.
;---------------------------------------------------------------------
file_chunk:
        push    ebx
        push    ecx
        push    edx
        push    edi
        call    xv_sftrun               ; exFAT: the file's run is the one walked

        ; which cluster of the chain does POS sit in?
        mov     eax,[esi+SFT_POS]
        xor     edx,edx
        mov     ebx,[fat_spc]
        shl     ebx,9                   ; cluster size in bytes
        div     ebx                     ; EAX = cluster index, EDX = offset

        ; walk there, restarting if we are already past it
        cmp     eax,[esi+SFT_HANDLE]    ; SFT_HANDLE = cached chain index
        jae     fc_forward
        push    ecx
        mov     ecx,[esi+SFT_CLUSTER]
        mov     [esi+SFT_CURCLUS],ecx
        pop     ecx
        mov     dword ptr [esi+SFT_HANDLE],0
fc_forward:
        push    eax
fc_walk:
        mov     ebx,[esi+SFT_HANDLE]
        cmp     ebx,[esp]
        jae     fc_there
        push    eax
        mov     eax,[esi+SFT_CURCLUS]
        call    fat_next
        mov     [esi+SFT_CURCLUS],eax
        cmp     eax,[fat_eoc]
        jae     fc_chain_end
        pop     eax
        inc     dword ptr [esi+SFT_HANDLE]
        jmp     short fc_walk
fc_chain_end:
        pop     eax
        pop     eax
        xor     eax,eax                 ; chain shorter than SIZE claims
        jmp     short fc_out
fc_there:
        pop     eax

        ; make sure that cluster is in clus_buf
        mov     eax,[esi+SFT_CURCLUS]
        cmp     eax,[clusbuf_clus]
        je      fc_cached
        mov     edi,OFFSET clus_buf
        call    fat_readclus
        jc      fc_ioerr
        mov     [clusbuf_clus],eax
fc_cached:

        ; how much can this one cluster give us?
        mov     ebx,[fat_spc]
        shl     ebx,9
        sub     ebx,edx                 ; room left in the cluster
        mov     eax,[esi+SFT_SIZE]
        sub     eax,[esi+SFT_POS]       ; room left in the file
        cmp     ebx,eax
        jbe     fc_lim1
        mov     ebx,eax
fc_lim1:
        cmp     ebx,ecx                 ; and what the caller wanted
        jbe     fc_lim2
        mov     ebx,ecx
fc_lim2:

        ; copy it out
        pop     edi                     ; the caller's destination
        push    edi
        push    esi
        mov     ecx,ebx
        lea     esi,[clus_buf+edx]
        shr     ecx,2                   ; four bytes at a time, then
        rep     movsd                   ; the one to three left over
        mov     ecx,ebx
        and     ecx,3
        rep     movsb
        pop     esi

        ; exFAT: what lies past the file's valid length reads as zeroes,
        ; whatever the disk holds there
        push    eax
        push    ecx
        mov     edi,[esp+8]
        mov     eax,ebx
        mov     ecx,[esi+SFT_POS]
        call    xv_vdlclip
        pop     ecx
        pop     eax

        add     [esi+SFT_POS],ebx
        mov     eax,ebx
fc_out:
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret
fc_ioerr:
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret

;=====================================================================
; 40h - write.  BX = handle, ECX = count, EDX -> data.
;       ECX = 0 truncates the file at the current position (DOS rule).
;       -> EAX = bytes written (less than ECX means the disk filled).
;=====================================================================
fn40:
        mov     ecx,[ebp+F_ECX]         ; buffer, so this one guards against
        call    cbuf_dx                 ; the kernel being put in a FILE
        jc      buf_deny                ; rather than overwritten - which is
                                        ; worth refusing for its own reasons
        call    sft_getbx
        jc      f40_bad

        ; OPENED FOR READING ONLY: 5 at 1, with nothing written - a
        ; file's, a device's, a share's, and a count of 0 too - as
        ; MS-DOS's DOS_WRITE asks before anything else (DOS4SRC
        ; dos\disk.asm; MS-DOS 6.22 measured, KC61.TXT round 9, R9-6:
        ; NUL opened 3D00h).  Only a file was asked until 2026-12-24, and
        ; NUL and a share took the bytes (AFTER-REVIEW item 65 RN26).
        cmp     dword ptr [esi+SFT_MODE],0
        je      f40_deny

        test    dword ptr [esi+SFT_FLAGS],SFTF_NET
        jnz     net_write               ; the bytes go to an SMB server
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jz      f40_file

;--- a device ---------------------------------------------------------
; Every byte is reported written whatever the device did with it,
; which is the right answer for all four: the screen and the bit
; bucket cannot refuse, and a printer or a serial line that is not
; listening has no way to say so through this call.
;
; EXCEPT THAT A LOADED DRIVER IN COOKED MODE IS NOT GIVEN A ^Z, as DOS
; gives it none (WRTDEV): the write ends there and says so in AX.  NOR
; IS THE SCREEN: MS-DOS 6.22's cooked write to CON of "X" ^Z "YZ" shows
; "X" and answers AX = 1 (measured, KERN3\src\K3Z.ASM, 2026-12-09); in
; raw mode it shows all four.  The screen went on past the ^Z until then
; - and showed nothing for it, the console dropping control codes.
;
; AND THE SCREEN IN COOKED MODE LOOKS AT THE KEYBOARD every 64th
; character, and goes to the printer too while ^P is on, as 02h does -
; MS-DOS's WRITECON sends a write to CON through the same OUTT - and in
; raw mode it does neither, which is what raw mode is for.
        mov     byte ptr [call_loc],4   ; WRTDEV's (err_classify)
        ; A WRITE SETS 40h AGAIN, "not at the end of input", whatever its
        ; length - WRTDEV's first act (DOS4SRC dos\disk.asm) - after a
        ; 5701h cleared it (fn57; measured, DEV47.TXT 2.3).
        and     dword ptr [esi+SFT_FLAGS],NOT SFTF_DEVEOF
        call    sft_dev
        ; THE BYTE 4401h GAVE, where a program gave one (f44_set), written
        ; by as MS-DOS's WRTDEV writes (DOS4SRC dos\disk.asm; MS-DOS 6.22
        ; measured, CLK54.TXT 2.4, 2.5): raw, or the console's output, as
        ; the device has it below; if not, the NUL bit takes the whole
        ; write and puts nothing anywhere, CLOCK$ too; if not, the device
        ; is given a byte at a time up to a ^Z - the screen as raw mode
        ; has it, a TAB its glyph (f40_cbyte), and NUL taking each byte
        ; (f40_nulz).
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVSET
        jz      f40_bydev
        test    byte ptr [esi+SFT_DEVBITS],DEVB_RAW OR DEVB_COUT
        jnz     f40_bydev
        xor     ecx,ecx                 ; all of it taken (f40_devdone)
        test    byte ptr [esi+SFT_DEVBITS],DEVB_NUL
        jnz     f40_devdone
        cmp     dl,DEV_NUL
        je      f40_nulz
        cmp     dl,DEV_CON
        je      f40_cbyte
f40_bydev:
        cmp     dl,DEV_CLOCK
        je      f40_clock
        xor     ebx,ebx                 ; EBX = 1: stop at a ^Z
        xor     edi,edi                 ; EDI = 1: the screen, cooked
        test    dword ptr [esi+SFT_FLAGS],SFTF_RAW
        jnz     f40_raw
        cmp     dl,DEV_CON
        jne     f40_notcon
        inc     edi
        inc     ebx                     ; ...which a ^Z ends, as a driver's
f40_notcon:
        cmp     dl,DEV_LOADED
        jne     f40_noz
        inc     ebx
        call    dl_iscon                ; ANSI.SYS is the screen too
        jz      f40_noz
        inc     edi
f40_noz:
        mov     esi,[ebp+F_EDX]
        mov     ecx,[ebp+F_ECX]
        or      ecx,ecx
        jz      f40_devdone
        ; A CONSOLE DRIVER GETS THE WRITE AS RUNS, and in raw mode as it
        ; is - TABs and all, as MS-DOS hands a raw write to the driver
        ; whole.  One request a run instead of one a byte (dl_write).
        cmp     dl,DEV_CON
        jne     f40_lp
        cmp     dword ptr [dl_conrow],-1
        je      f40_lp
        push    dword ptr [crit_nfail]  ; see f40_put
        call    f40_zlen                ; cooked, or a byte at a time
        or      edi,edi                 ; (f40_cbyte): up to a ^Z
        jz      f40_rawrun
        call    con_wrun
        jmp     short f40_ranrun
f40_rawrun:
        mov     eax,[dl_conrow]
        call    dl_write
f40_ranrun:
        neg     ecx
        add     ecx,[ebp+F_ECX]         ; what a ^Z kept back
f40_conran:
        pop     eax
        cmp     eax,[crit_nfail]
        jne     f40_fail24
        jmp     short f40_devdone
f40_lp:
        mov     al,[esi]
        or      ebx,ebx
        jz      f40_put
        cmp     al,1Ah
        je      f40_devdone
f40_put:
        ; A FAIL TO INT 24h ENDS THE WRITE: CF and AX = 5, as MS-DOS
        ; 6.22's 40h has it (SVC\src\P24B.ASM).  crit_nfail moves when
        ; one is answered (crit_raise) - dev_out itself has no error
        ; return.  Retry and Ignore were dev_out's to carry out.
        push    dword ptr [crit_nfail]
        or      edi,edi
        jz      f40_out
        call    brk_out1
        cmp     dl,DEV_CON
        jne     f40_cdev
        call    con_echo                ; the screen goes on paper with ^P,
        jmp     short f40_next          ; a TAB as spaces on both (K3TB2)
f40_cdev:
        call    dev_out
        call    pe_char
        jmp     short f40_next
f40_out:
        cmp     dl,DEV_CON              ; the screen in raw mode: as it is,
        jne     f40_dout                ; a TAB its glyph (con_putraw)
        call    con_putraw
        jmp     short f40_next
f40_dout:
        call    dev_out
f40_next:
        pop     eax
        cmp     eax,[crit_nfail]
        jne     f40_fail24
        inc     esi
        dec     ecx
        jnz     f40_lp
f40_devdone:
        mov     eax,[ebp+F_ECX]
        sub     eax,ecx                 ; what was not reached by a ^Z
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
f40_fail24:
        mov     ax,ERR_ACCESS
        jmp     i21_fail

;--- a loaded driver in raw mode: one request with the whole count, as
;--- MS-DOS's WRTDEV gives it (DVWRTRAW; dl_rawio, f3F_bydev), and AX the
;--- count it gives back.  Every other device in raw mode a byte at a
;--- time, as before (f40_noz).
f40_raw:
        cmp     dl,DEV_LOADED
        jne     f40_noz
        movzx   eax,dh                  ; its row
        mov     ecx,DEVC_WRITE
        mov     edi,[ebp+F_EDX]
        mov     edx,[ebp+F_ECX]
        call    dl_rawio
        jc      i21_fail                ; AX = 5: a Fail to INT 24h
        mov     [ebp+F_EAX],eax
        jmp     i21_ok

;--- CON without the console's output, 4401h's (f40_dev): the screen a
;--- byte at a time as raw mode puts it, a TAB its glyph, up to a ^Z -
;--- MS-DOS 6.22 answers 4 for "Tf" TAB "U" ^Z "V" and shows the TAB's
;--- glyph (measured, CLK54.TXT 2.4).
f40_cbyte:
        xor     edi,edi                 ; not the cooked screen,
        mov     ebx,1                   ; but ended by a ^Z
        jmp     f40_noz

;--- NUL without its NUL bit, 4401h's (f40_dev): each byte to a driver
;--- that takes it, up to a ^Z - MS-DOS 6.22 answers 2 for "ab" ^Z "c"
;--- (measured, CLK54.TXT 2.5).
f40_nulz:
        mov     esi,[ebp+F_EDX]
        mov     ecx,[ebp+F_ECX]
        mov     ebx,1
        call    f40_zlen                ; ECX = the bytes before a ^Z
        mov     [ebp+F_EAX],ecx
        jmp     i21_ok

;--- CLOCK$: the date and the time set from the first six bytes, in
;--- clk_rec's form (clk_put), and AX = the count, as MS-DOS 6.22's
;--- raw write sets them (measured, DEV47.TXT 2.4).  Its write of one to
;--- five bytes reads six all the same, and its cooked write sets the
;--- clock again from each byte on; here a write of less than six sets
;--- nothing, and a cooked one is the raw one.  Six that are not a date
;--- and a time set nothing either.  A count of 0 sets nothing.
f40_clock:
        mov     ecx,[ebp+F_ECX]
        cmp     ecx,6
        jb      f40_clkcnt
        mov     esi,[ebp+F_EDX]         ; checked by cbuf_dx above
        call    clk_put                 ; (CF: not a date and a time)
f40_clkcnt:
        xor     ecx,ecx                 ; all of it taken
        jmp     f40_devdone

;--- f40_zlen - ESI, ECX = a write: ECX cut to the bytes before its first
;--- ^Z when EBX says a ^Z ends it (the cooked console's run, above).
;--- Everything else kept.
f40_zlen:
        or      ebx,ebx
        jz      fzl_out
        push    eax
        push    edi
        push    ecx
        mov     edi,esi
        mov     al,1Ah
        cld
        repne   scasb
        pop     eax                     ; the length asked for
        jne     fzl_none                ; no ^Z in it
        lea     ecx,[edi-1]             ; EDI is past the ^Z
        sub     ecx,esi
        jmp     short fzl_pop
fzl_none:
        mov     ecx,eax
fzl_pop:
        pop     edi
        pop     eax
fzl_out:
        ret

;--- plain file -------------------------------------------------------
f40_file:
        mov     ecx,[ebp+F_ECX]
        or      ecx,ecx
        jz      f40_trunc0
        mov     al,CE_AREA_DATA OR CE_WRITE
        call    share_iochk             ; a lock in the way: see 3Fh
        jc      f40_lock

        mov     edi,[ebp+F_EDX]         ; source data
        push    dword ptr [esi+SFT_SIZE]
        call    file_write
        pop     eax                     ; the size before (POP keeps CF)
        jc      f40_ioerr
        mov     [ebp+F_EAX],edx
        call    loc_wrote               ; 59h's locus without SHARE
        jmp     i21_ok

f40_trunc0:
        ; THE CUT IS ASKED ABOUT as MS-DOS 6.22 asks: over FFFFh bytes
        ; from the position (share_rwchk).  Until 2026-12-23 nothing was
        ; asked, and the cut went through another program's lock
        ; (FS63.TXT D1).
        mov     al,CE_AREA_DATA OR CE_WRITE
        call    share_rwchk             ; ECX = 0
        jc      f40_lock
        call    sft_selwr
        jc      f40_ioerr
        call    file_trunc
        mov     dword ptr [ebp+F_EAX],0
        jmp     i21_ok

;---------------------------------------------------------------------
; file_write - ESI -> table entry, EDI -> the data, ECX = how many
;              bytes.  -> EDX = bytes actually written (short means the
;              disk filled up), CF on an I/O error.  ECX = 0 is NOT the
;              truncate case here: that is 40h's own meaning for it and
;              stays in 40h.
;
; The other half of the split file_read describes.
;---------------------------------------------------------------------
file_write:
        call    sft_selwr               ; the file's volume, not the cwd's
        jc      f40_wioerr
        call    sft_wrote
        xor     edx,edx                 ; bytes done
f40_more:
        or      ecx,ecx
        jz      f40_fin
        push    ecx
        push    edx
        push    edi
        call    file_wchunk             ; -> EAX = chunk written
        pop     edi
        pop     edx
        pop     ecx
        jc      f40_wioerr
        or      eax,eax
        jz      f40_fin                 ; disk full - report the shortfall
        add     edi,eax
        add     edx,eax
        sub     ecx,eax
        jmp     short f40_more
f40_fin:
        clc
        ret
f40_wioerr:
        stc
        ret

;---------------------------------------------------------------------
; sft_selwr - sft_seldrv for a call that writes the file (40h, the FCB
;             writes, a 40h of nothing that cuts it): a diskette its
;             media check finds gone is asked about as "writing"
;             (crit_wrsel, cd_raise), as 6.22 asks about the write.
;             Until 2026-12-23 "reading" (AFTER-REVIEW item 61 N6).
;---------------------------------------------------------------------
sft_selwr:
        mov     byte ptr [crit_wrsel],CE_WRITE
        call    sft_seldrv
        mov     byte ptr [crit_wrsel],0         ; CF stays sft_seldrv's
        ret

;---------------------------------------------------------------------
; sft_wrote - ESI -> the entry of a file a write has reached: it is
;             owed to the disk (SFTF_DIRTY), and its close stamps it
;             with the clock.  All registers kept.
;
; A 5701h BEFORE THE WRITE IS FORGOTTEN (SFTF_SETDT), as MS-DOS 6.22
; forgets it: DISKWRITE clears sf_close_nodate for every write that
; gets past the lock check, none too short - a zero-length one that
; cuts or does nothing included (DOS4SRC dos\disk3.asm, WRITE_OK;
; measured, LOC5.TXT item 5).  A write refused before it gets here
; (a read-only handle, a lock) leaves the 5701h's stamp.  Until
; 2026-12-20 the close kept the 5701h's stamp whatever came after.
; A file on a share is the redirector's to stamp (NETFS.INC).
;---------------------------------------------------------------------
sft_wrote:
        and     dword ptr [esi+SFT_FLAGS],NOT SFTF_SETDT
        or      dword ptr [esi+SFT_FLAGS],SFTF_DIRTY
        ret

;---------------------------------------------------------------------
; file_trunc - the file the entry at ESI describes becomes exactly as
;              long as SFT_POS says, and the clusters past that point
;              go back to the FAT.  The volume must already be
;              selected.
;
; This is 40h's ECX = 0 case, which is how the handle API truncates,
; and it is also 28h's CX = 0 case, which is how the FCB API does -
; the same operation reached through two APIs a decade apart.
;
; FORWARD, THE CHAIN IS MADE TO REACH IT, as MS-DOS's WRTEOF does.
; This used to set the length alone, and the clusters behind it came
; only when something was written there - so the free count did not
; drop when a file was made 3MB long this way, and a disk with less
; than that free said yes (SEEKWR).  Grown as file_wchunk grows a
; chain, the new clusters zeroed; if the volume fills first, the
; length stays as it was.
;---------------------------------------------------------------------
file_trunc:
        call    sft_wrote
        call    xv_wprep                ; exFAT: past ValidDataLength, zeroes
        jc      f40_tret
        call    xv_sftrun               ; ...and the file's run in hand
        call    f40_trunc
        pushfd                          ; the volume filling is f40_extend's
        call    xv_sftback              ; to say
        call    xv_wpost
        popfd
f40_tret:
        ret
f40_trunc:
        mov     eax,[esi+SFT_POS]
        cmp     eax,[esi+SFT_SIZE]
        je      f40_setsz
        jb      f40_shorter
        call    f40_extend
        jnc     f40_setsz
        ret
f40_shorter:

        or      eax,eax
        jnz     f40_partial
        mov     eax,[esi+SFT_CLUSTER]   ; cut to nothing
        call    fat_freechain
        mov     dword ptr [esi+SFT_CLUSTER],0
        mov     dword ptr [esi+SFT_CURCLUS],0
        mov     dword ptr [esi+SFT_HANDLE],0
        jmp     short f40_setsz

f40_partial:
        ; keep ceil(POS / clustersize) clusters, free the rest
        mov     ebx,[fat_spc]
        shl     ebx,9
        dec     eax
        xor     edx,edx
        div     ebx                     ; EAX = index of the last kept cluster
        mov     ecx,eax
        mov     eax,[esi+SFT_CLUSTER]
f40_walk:
        or      ecx,ecx
        jz      f40_cut
        call    fat_next
        dec     ecx
        jmp     short f40_walk
f40_cut:
        mov     ebx,eax                 ; EBX = last kept cluster
        call    fat_next                ; EAX = first cluster to free
        call    fat_freechain
        mov     eax,ebx
        mov     edx,[fat_eocv]
        call    fat_setnext             ; terminate the kept chain
        mov     eax,[esi+SFT_CLUSTER]
        mov     [esi+SFT_CURCLUS],eax   ; cluster cache is now suspect
        mov     dword ptr [esi+SFT_HANDLE],0
f40_setsz:
        mov     eax,[esi+SFT_POS]
        mov     [esi+SFT_SIZE],eax
        mov     dword ptr [clusbuf_clus],-1
        ret

;--- f40_extend - the chain of the file at ESI made to reach its byte
;--- SFT_POS - 1.  CF if the volume filled first.  EAX, EBX, EDX
;--- changed.
f40_extend:
        mov     eax,[esi+SFT_POS]
        dec     eax
        xor     edx,edx
        mov     ebx,[fat_spc]
        shl     ebx,9
        div     ebx                     ; EAX = the last index needed
        push    eax
        cmp     dword ptr [esi+SFT_CLUSTER],0
        jne     fe_have
        inc     eax                     ; all the clusters, or none
        call    fw_room                 ; (FAT.INC, fat_room)
        jc      fe_full
        call    fat_alloc               ; a file with no clusters yet
        jc      fe_full
        call    fat_zeroclus
        mov     [esi+SFT_CLUSTER],eax
fe_have:
        mov     eax,[esi+SFT_CLUSTER]   ; from the front
        mov     [esi+SFT_CURCLUS],eax
        mov     dword ptr [esi+SFT_HANDLE],0
fe_walk:
        mov     ebx,[esi+SFT_HANDLE]
        cmp     ebx,[esp]
        jae     fe_done
        mov     eax,[esi+SFT_CURCLUS]
        call    fat_next
        cmp     eax,[fat_eoc]
        jb      fe_link
        mov     eax,[esp]
        sub     eax,[esi+SFT_HANDLE]    ; EAX = the clusters short
        call    fw_room
        jc      fe_full
        call    fat_alloc
        jc      fe_full
        push    edx
        push    eax
        mov     edx,eax
        mov     eax,[esi+SFT_CURCLUS]
        call    fat_setnext             ; old tail -> new cluster
        pop     eax
        pop     edx
        call    fat_zeroclus
fe_link:
        mov     [esi+SFT_CURCLUS],eax
        inc     dword ptr [esi+SFT_HANDLE]
        jmp     short fe_walk
fe_done:
        pop     eax
        clc
        ret
fe_full:
        pop     eax
        stc
        ret

;--- fw_room - EAX = the clusters a file is short of a position: CF when
;--- that is more than one and the volume has fewer free (fat_room).
;--- One is fat_alloc's to answer, and an append asks no more.
fw_room:
        cmp     eax,1
        jbe     fwr_ok
        jmp     fat_room
fwr_ok:
        clc
        ret

f40_ioerr:
        jmp     i21_eaccess
f40_lock:
        jmp     i21_fail                ; AX = ERR_LOCKVIOL
f40_bad:
        jmp     i21_ebadh
f40_deny:
        jmp     i21_eaccess

;---------------------------------------------------------------------
; file_wchunk - write bytes into the cluster under SFT_POS.
;
;   ESI = SFT entry, EDI = source, ECX = bytes still wanted
;   -> EAX = bytes written this chunk (0 = disk full), CF = I/O error.
;      Advances SFT_POS, grows SFT_SIZE, extends the chain as needed.
;---------------------------------------------------------------------
file_wchunk:
        push    ebx
        push    ecx
        push    edx
        push    edi
        ; NO BYTE AT FFFFFFFFh OR PAST IT.  A file here is at most that
        ; long and its position 32 bits, and 42h takes a position up
        ; there (fn42): a write that reached 4GB would go on at 0, over
        ; the file's first bytes.  The count is cut to what lies below
        ; FFFFFFFFh; at FFFFFFFFh nothing does, and the answer is 0, a
        ; full disk - as a share's file stops (NETFS.INC, net_rw).
        mov     eax,[esi+SFT_POS]
        not     eax                     ; EAX = the bytes below FFFFFFFFh
        cmp     ecx,eax
        jbe     fw_below
        mov     ecx,eax
        or      ecx,ecx
        jz      fw_edge
fw_below:
        call    xv_sftrun               ; exFAT: the run the walk may grow,
        call    xv_wprep                ; and past ValidDataLength zeroes -
        jc      fw_ioerr                ; here and not in file_write, because
                                        ; std_write comes straight here

        ; which cluster index does POS live in?
        mov     eax,[esi+SFT_POS]
        xor     edx,edx
        mov     ebx,[fat_spc]
        shl     ebx,9
        div     ebx                     ; EAX = target index, EDX = offset

        ; first cluster of a brand-new file?  All it needs must be free
        ; (FAT.INC, fat_room), and one written past is a hole, zeroed as
        ; fw_walk's are - it was left as the disk had it until 2026-12-12.
        cmp     dword ptr [esi+SFT_CLUSTER],0
        jne     fw_havechain
        push    eax
        inc     eax                     ; EAX = the clusters it needs
        call    fw_room
        jc      fw_full_pop
        call    fat_alloc
        jc      fw_full_pop
        cmp     dword ptr [esp],0
        je      fw_first                ; the bytes go in this one
        call    fat_zeroclus
fw_first:
        mov     [esi+SFT_CLUSTER],eax
        mov     [esi+SFT_CURCLUS],eax
        mov     dword ptr [esi+SFT_HANDLE],0
        pop     eax
fw_havechain:
        cmp     eax,[esi+SFT_HANDLE]
        jae     fw_forward
        push    ecx
        mov     ecx,[esi+SFT_CLUSTER]   ; restart from the front
        mov     [esi+SFT_CURCLUS],ecx
        pop     ecx
        mov     dword ptr [esi+SFT_HANDLE],0
fw_forward:
        push    eax                     ; [esp] = target index
fw_walk:
        mov     ebx,[esi+SFT_HANDLE]
        cmp     ebx,[esp]
        jae     fw_there
        mov     eax,[esi+SFT_CURCLUS]
        call    fat_next
        cmp     eax,[fat_eoc]
        jb      fw_link
        ; chain ends before the target: extend it - when it is more than
        ; one cluster short, only if all of them are free (fat_room)
        mov     eax,[esp]
        sub     eax,[esi+SFT_HANDLE]    ; EAX = the clusters short
        call    fw_room
        jc      fw_full_pop
        call    fat_alloc
        jc      fw_full_pop
        push    edx
        push    eax
        mov     edx,eax
        mov     eax,[esi+SFT_CURCLUS]
        call    fat_setnext             ; old tail -> new cluster
        pop     eax
        pop     edx
        ; a hole cluster the caller will skip past must read as zeros
        call    fat_zeroclus
fw_link:
        mov     [esi+SFT_CURCLUS],eax
        inc     dword ptr [esi+SFT_HANDLE]
        jmp     short fw_walk
fw_there:
        pop     eax

        ; decide whether this cluster needs a read-modify-write
        mov     ebx,[fat_spc]
        shl     ebx,9
        mov     eax,ebx
        sub     eax,edx                 ; room left in the cluster
        cmp     eax,ecx
        jbe     fw_len_ok
        mov     eax,ecx
fw_len_ok:                              ; EAX = bytes this chunk
        cmp     eax,ebx
        je      fw_overwrite            ; full cluster - no preload needed

        push    eax
        mov     eax,[esi+SFT_CURCLUS]
        cmp     eax,[clusbuf_clus]
        je      fw_preloaded
        push    edi
        mov     edi,OFFSET clus_buf
        call    fat_readclus
        pop     edi
        jc      fw_ioerr_pop
        mov     [clusbuf_clus],eax
fw_preloaded:
        pop     eax
        jmp     short fw_copy

fw_overwrite:
        push    eax
        mov     eax,[esi+SFT_CURCLUS]
        mov     [clusbuf_clus],eax      ; buffer will hold this cluster
        pop     eax

fw_copy:
        ; splice the caller's bytes into clus_buf at EDX, write it out
        push    esi
        push    ecx
        push    eax
        mov     esi,edi                 ; source = caller
        lea     edi,[clus_buf+edx]
        mov     ecx,eax
        shr     ecx,2                   ; four bytes at a time, then
        rep     movsd                   ; the one to three left over
        mov     ecx,eax
        and     ecx,3
        rep     movsb
        pop     eax
        pop     ecx
        pop     esi

        ; ONLY THE SECTORS THE BYTES LANDED IN go to the disk, not the
        ; whole cluster: clus_buf holds all of it, but the rest is what
        ; the disk has already.  Writing the cluster cost a 16K cluster's
        ; 32 sectors for a two-byte write, and DOSSHELL's 700 small writes
        ; of DOSSHELL.INI took over two minutes on the 5x86 (2026-11-01).
        push    eax
        pushad
        lea     ecx,[edx+eax-1]
        shr     ecx,9                   ; the last sector touched
        shr     edx,9                   ; the first
        sub     ecx,edx
        inc     ecx                     ; ECX = how many
        mov     eax,[esi+SFT_CURCLUS]
        call    clus2lba
        lea     ebx,[eax+edx]           ; EBX = the first one's LBA
        shl     edx,9
        lea     edi,[clus_buf+edx]
        mov     al,[fat_drive]
        call    disk_write
        popad                           ; CF stays the disk's
        pop     eax
        jc      fw_ioerr

        add     [esi+SFT_POS],eax
        mov     ebx,[esi+SFT_POS]
        cmp     ebx,[esi+SFT_SIZE]
        jbe     fw_out
        mov     [esi+SFT_SIZE],ebx
fw_out:
        call    xv_sftback              ; what the walk made of the run
        call    xv_wpost                ; ...and all of it valid
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret

fw_full_pop:
        pop     eax
fw_full:
        xor     eax,eax                 ; 0 bytes = disk full
        jmp     short fw_out
fw_edge:                                ; at FFFFFFFFh: 0 bytes, and the
        xor     eax,eax                 ; exFAT run was never taken
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        ret                             ; (XOR: CF clear)
fw_ioerr_pop:
        pop     eax
fw_ioerr:
        call    xv_sftback
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret

;=====================================================================
; 42h - lseek.  BX = handle, AL = origin, ECX = offset (signed for
;       origins 1 and 2).  -> EAX = new position.
;=====================================================================
fn42:
        call    sft_getbx
        jc      f42_bad
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jnz     f42_bad

        mov     eax,[ebp+F_ECX]
        mov     cl,[ebp+F_EAX]          ; origin
        or      cl,cl
        jz      f42_set
        cmp     cl,1
        je      f42_cur
        cmp     cl,2
        je      f42_end
        jmp     i21_unsup
f42_cur:
        add     eax,[esi+SFT_POS]
        jmp     short f42_set
f42_end:
        add     eax,[esi+SFT_SIZE]
f42_set:
        ; EVERY 32-BIT POSITION IS TAKEN, as MS-DOS 6.22 and Windows 98
        ; take one (measured 2026-12-12): 0 to 80000000h or FFFFFFFFh, 1
        ; and 2 by any amount, the sum wrapping at 4GB - 2 by -200 on a
        ; file of 100 bytes is FFFFFF9Ch - and a read there answers 0.
        ; RMDOS's 42h always took them.  Until 2026-12-12 a position of
        ; 2GB or more was 1 here: an append to a file of 2GB to 4GB found
        ; its end refused, and a program that wrote anyway wrote at 0.  A
        ; write stops at FFFFFFFFh (file_wchunk, net_rw).
        mov     [esi+SFT_POS],eax
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
f42_bad:
        jmp     i21_ebadh

;=====================================================================
; 44h - IOCTL.
;
; Until v0.31 this answered AL=0 and returned "invalid function" for
; every other subfunction, and that was the worst-behaved gap left in
; the API - not because the calls are important individually, but
; because of HOW they fail.  A program that asks 4401h to put the
; console in raw mode and is refused does not stop; it carries on with
; a console that is still cooked, and every key it reads afterwards has
; been line-edited and echoed behind its back.  The bug shows up as a
; keyboard that behaves strangely in one program, which is about as far
; from "IOCTL subfunction 01h is missing" as a symptom can get.
;
; Implemented here:
;   00h  get device information             (BX = handle -> DX)
;   01h  set it                             (BX = handle, DX)
;   02h  IOCTL read from a loaded driver    (BX, CX, DS:DX -> AX moved),
;        and EMMXXXX0's function 1, for WIN.COM (f44_emmrd)
;   03h  IOCTL write to one                 (BX, CX, DS:DX -> AX moved)
;   06h  get input status                   (BX -> AL = FFh ready)
;   07h  get output status                  (BX -> AL = FFh ready)
;   08h  is the drive removable             (BL = drive -> AX)
;   09h  is the drive remote                (BL = drive -> DX)
;   0Bh  set sharing retry count            (accepted, no-op)
;   0Ch  generic IOCTL to a loaded driver   (BX, CX, DS:DX, SI, DI)
;   0Dh  generic IOCTL to a block device:   (BL = drive, CX = 0860h,
;        get device parameters only          DS:DX -> the block)
;   0Eh  get logical drive map              (BL = drive -> AL = 0, or
;                                            for A:/B: of one diskette
;                                            drive the letter that has it)
;   0Fh  set it                             (BL = drive -> AL as 0Eh)
;   10h  can 0Ch do this for the handle?    (BX, CX -> CF clear or not)
;   11h  can 0Dh do this for the drive?     (BL, CX -> CF clear or not)
;   0Ch also for PRN and LPTn: the printer's iteration count, 0545h set
;        and 0565h get, as MS-DOS 6.22's PRN answers them
;
; 0Fh, 10h, 11h AND PRN'S 0Ch CAME WITH THE ATTRIBUTE WORDS (2026-12-09):
; 4409h now answers a drive's as MS-DOS 6.22 does (08C2h for a disk of
; the kernel's own), and PRN's header says it takes the generic IOCTL
; and its query (A0C0h now, 6.22's word) - bits that promise exactly
; these calls, which MS-DOS 6.22 answers (measured, KERN3\src\K3G.ASM).
; A function the device does not have is CF, AX = 5 and 59h 22 "bad
; command", a call of the wrong category for it 1, as 6.22 answers.
;
; Still refused: 04h, 05h and the rest of 0Dh, the block-device IOCTLs
; - a driver drive's requests would have to reach it through the unit
; it was given, which nothing has asked for yet.  02h, 03h and 0Ch said the
; same until 2026-10-06, on the grounds that there were no installable
; drivers to send a packet to; there had been since v0.37, and Windows
; for Workgroups' IFSHLP.SYS is one that is only ever spoken to this
; way.  They go to a loaded character driver whose header says it
; takes them (DEVLOAD.INC, dl_ioctl and dl_genioctl), and to nothing
; else - "invalid function", as DOS answers for a device without the
; bit.
;=====================================================================
fn44:
        mov     al,[ebp+F_EAX]
        or      al,al
        jz      f44_get
        cmp     al,01h
        je      f44_set
        cmp     al,02h
        je      f44_ioin
        cmp     al,03h
        je      f44_ioout
        cmp     al,0Ch
        je      f44_genchar
        cmp     al,0Dh
        je      f44_genblk
        cmp     al,06h
        je      f44_instat
        cmp     al,07h
        je      f44_outstat
        cmp     al,08h
        je      f44_removbl
        cmp     al,09h
        je      f44_remote
        cmp     al,0Ah
        je      f44_hremote
        cmp     al,0Bh
        je      f44_retry
        cmp     al,0Eh
        je      f44_drvmap
        cmp     al,0Fh
        je      f44_drvset
        cmp     al,10h
        je      f44_qchar
        cmp     al,11h
        je      f44_qblk
        jmp     f44_unsup

;--- 00h: what kind of handle is this? --------------------------------
f44_get:
        call    sft_getbx
        jc      f44_bad
        ; A FILE IS AT LOCUS 2 AND A DEVICE AT 4, as MS-DOS's ioctl_read
        ; puts them (DOS4SRC dos\ioctl.asm; err_classify).
        mov     byte ptr [call_loc],2
        ; A FILE: THE LOW BYTE OF DOS'S FLAGS WORD, its drive and 40h
        ; while it is not written, as ioctl_read answers (sft_dosword).
        ; This said 0000h, drive A: and written, for every file until
        ; 2026-12-21 (LDR18.TXT 13, SFT36.TXT T5).
        ;
        ; AND AX = DX, as ioctl_read leaves it: it builds the word in AX,
        ; copies it to DX, and SYS_RET_OK hands AX back as it is (DOS4SRC
        ; dos\ioctl.asm, dos\ms_code.asm) - a file's and a device's;
        ; MS-DOS 6.22 answers AX = DX (measured, DEV47.TXT 2.3).  A
        ; share's file keeps AX = 4400h, as Windows for Workgroups'
        ; redirector answers (DEV47.TXT 2.5).  AX stayed 4400h for all of
        ; them until 2026-12-21 (AFTER-REVIEW item 49 D2).
        call    sft_dosword
        jc      f44_isdev
        movzx   edx,dl
        test    dword ptr [esi+SFT_FLAGS],SFTF_NET
        jnz     f44_have
        jmp     short f44_axdx
f44_isdev:
        mov     byte ptr [call_loc],4
        call    f44_devword
f44_axdx:
        mov     [ebp+F_EAX],dx
f44_have:
        mov     [ebp+F_EDX],dx
        jmp     i21_ok

;--- 0Ah: DOS'S FLAGS WORD for the handle - whose bit 15 says a share's
;--- file - as MS-DOS 6.22 answers it: a file's whole (sft_dosword), a
;--- device's the low byte of 00h's answer with no-inherit (1000h).
;--- 6.22: CON 00D3h, opened 3D80h 10D3h, a file opened 3D80h 1042h, a
;--- file 5701h dated 4002h; WfW's redirector's file 804Ah (measured,
;--- SFT36.TXT T5).  It was "invalid function" until 2026-12-21.
;--- A device 5701h dated has 4000h too, as a file has, and its 40h is
;--- clear (f44_devword): 6.22's CON says 4093h then (measured,
;--- DEV47.TXT 2.3).
f44_hremote:
        call    sft_getbx
        jc      f44_bad
        call    sft_dosword
        jnc     f44_have
        call    f44_devword
        movzx   edx,dl
        test    byte ptr [esi+SFT_SHARE],80h
        jz      f44_hrinh
        or      dh,10h
f44_hrinh:
        test    dword ptr [esi+SFT_FLAGS],SFTF_SETDT
        jz      f44_have
        or      dh,40h
        jmp     short f44_have

;---------------------------------------------------------------------
; f44_devword - ESI -> a device's SFT entry -> DX = what 4400h answers
;               for it: the header's attribute word as DOS builds it,
;               with the handle's own bits.  EAX lost.
;
; AS IOCTL_READ BUILDS IT: the header's high byte, and the entry's low
; byte - 80h a device, 40h not at the end of input, and the header's
; low five bits (DOS4SRC dos\ioctl.asm; dos\dir2.asm DEVNAME and
; dos\mknode.asm DOOPEN make the entry's).  Bit 1 is "this is the
; console output", bit 2 NUL, bit 3 the clock; MORE-like filters read
; bit 1 to decide whether they are talking to a screen.  So each of
; this kernel's devices is its attribute word (PMDOS.INC, DEV_ATTR_*),
; the one its chain header shows: CON 80D3h, NUL 80C4h, AUX 80C0h, PRN
; A0C0h, CLOCK$ 80C8h, as MS-DOS 6.22 answers (measured, SFT36.TXT T2,
; DEV47.TXT 2.3).  PRN said 80C0h until 2026-12-21 (AFTER-REVIEW item
; 49 D1).
;---------------------------------------------------------------------
f44_devword:
        mov     eax,[esi+SFT_DEVID]
        mov     dx,DEV_ATTR_AUX
        cmp     al,DEV_AUX
        je      f44_attr
        mov     dx,DEV_ATTR_PRN
        cmp     al,DEV_PRN
        je      f44_attr
        mov     dx,DEV_ATTR_NUL
        cmp     al,DEV_NUL
        je      f44_attr
        mov     dx,DEV_ATTR_CLOCK
        cmp     al,DEV_CLOCK
        je      f44_attr
        mov     dx,DEV_ATTR_CHAR OR DEV_ATTR_IOCTL      ; EMMXXXX0 takes IOCTL
        cmp     al,DEV_EMM                              ; reads, as EMM386's
        je      f44_attr                                ; does (f44_emmrd)
        mov     dx,DEV_ATTR_CON
        cmp     al,DEV_CON
        je      f44_con
        mov     dx,80C0h                ; a character device, and no more
        cmp     al,DEV_LOADED
        jne     f44_raw
        push    edx                     ; a loaded driver: what its header
        mov     edx,eax                 ; says, as DOS reports it
        call    dl_devinfo
        mov     eax,edx
        pop     edx
        jc      f44_raw
        mov     dx,ax
        jmp     short f44_raw
f44_con:
        cmp     dword ptr [dl_conrow],-1
        je      f44_attr                ; CON, in and out
        push    edx                     ; ...or as ANSI.SYS's header has it
        mov     edx,eax                 ; when that is the console
        call    con_devid
        call    dl_devinfo
        mov     eax,edx
        pop     edx                     ; (DX = DEV_ATTR_CON again)
        jc      f44_attr
        mov     dx,ax
        jmp     short f44_raw
f44_attr:
        and     dl,1Fh                  ; the header's low five bits, a
        or      dl,0C0h                 ; device, not at the end of input
f44_raw:
        ; OR THE BYTE 4401h GAVE, which replaces the header's bits as
        ; MS-DOS's ioctl_set puts DL in the flags' low byte (f44_set).
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVSET
        jz      f44_eof
        mov     dl,[esi+SFT_DEVBITS]
        or      dl,40h                  ; (SFTF_DEVEOF says, below)
f44_eof:
        ; ...WHICH 5701h CLEARS, as MS-DOS's $File_Times does for a device
        ; as for a file, until the next write sets it again (SFTF_DEVEOF;
        ; measured, DEV47.TXT 2.3: CON 8093h).
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVEOF
        jz      f44_rawbit
        and     dl,NOT 40h AND 0FFh
f44_rawbit:
        ; Bit 5 is the one 01h can change, so it has to be REPORTED from
        ; the handle rather than from the device's fixed description -
        ; a program that sets raw mode and reads it back to check is
        ; doing the ordinary thing.
        test    dword ptr [esi+SFT_FLAGS],SFTF_RAW
        jz      f44_cin
        or      dx,0020h
        ; ...and so are bits 0 and 1 when 01h set them: CTTY makes the
        ; device it moves to the console's input and output, and a
        ; program that asks whether a person is typing at it is told so
        ; of the terminal as it would be of the keyboard.
f44_cin:
        test    dword ptr [esi+SFT_FLAGS],SFTF_CONIN
        jz      f44_cout
        or      dx,0001h
f44_cout:
        test    dword ptr [esi+SFT_FLAGS],SFTF_CONOUT
        jz      f44_dwout
        or      dx,0002h
f44_dwout:
        ret

;---------------------------------------------------------------------
; sft_dosword - ESI -> an SFT entry.  A device: CF.  A file: CF clear and
;               DX = MS-DOS's flags word for it (sf_flags), which this
;               kernel's entry does not keep: the drive in bits 0-5, 40h
;               while not written (DOS4SRC dos\mknode.asm DOOPEN sets it,
;               dos\disk3.asm DISKWRITE and dos\handle.asm $File_Times
;               clear it, a commit leaves it off), 4000h once 5701h dated
;               it and no write since, 1000h opened no-inherit.  A share's
;               file as WfW's redirector answers: 8000h, the drive, and
;               40h while nothing was written since the open or the last
;               68h - no 1000h or 4000h (measured, SFT36.TXT T5).  EAX
;               kept.
;---------------------------------------------------------------------
sft_dosword:
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jnz     sdw_dev
        mov     edx,[esi+SFT_DRIVE]
        and     edx,3Fh
        test    dword ptr [esi+SFT_FLAGS],SFTF_NET
        jnz     sdw_net
        test    dword ptr [esi+SFT_FLAGS],SFTF_DIRTY OR SFTF_RESTAMP OR SFTF_SETDT
        jnz     sdw_written
        or      dl,40h
sdw_written:
        test    dword ptr [esi+SFT_FLAGS],SFTF_SETDT
        jz      sdw_dated
        or      dh,40h
sdw_dated:
        test    byte ptr [esi+SFT_SHARE],80h
        jz      sdw_out
        or      dh,10h
sdw_out:
        clc
        ret
sdw_net:
        or      dh,80h
        test    dword ptr [esi+SFT_FLAGS],SFTF_DIRTY
        jnz     sdw_out
        or      dl,40h
        jmp     short sdw_out
sdw_dev:
        stc
        ret

;--- 01h: the device's flags byte, as MS-DOS 6.22 sets it ------------
; DL REPLACES THE LOW BYTE of the device's flags word, with 80h - "a
; device" - kept, and AL answers the byte it had: AX = 44h:old (DOS4SRC
; dos\ioctl.asm, ioctl_check_device; MS-DOS 6.22 measured, CLK54.TXT
; 2.1: CON answers 44D3h, and DX = 0000h leaves it 8080h, DX = 0020h
; 80A0h).  So a program can take away what the device's header gave -
; console input and output, the NUL bit, the clock bit - as well as
; set raw mode, and 3Fh and 40h then read and write as 6.22's do with
; the bits given (f3F_dev, f40_dev; CLK54.TXT 2.4, 2.5).  The byte is
; the handle's (SFT_DEVBITS, SFTF_DEVSET); its 40h is SFTF_DEVEOF's,
; which a write sets again, and SFTF_RAW, _CONIN and _CONOUT copy bits
; 5, 0 and 1 for the paths that read those.  Until 2026-12-21 this set
; bits 0, 1 and 5 alone, on top of the device's own, and AX stayed
; 4401h (AFTER-REVIEW item 54 Q2).
;
; Raw - "binary" - mode means the driver stops interpreting: no line
; editing, no echo, no ^C, and no ^Z ending the input.  For CON that is
; a real behavioural change and 3Fh honours it below; for the other
; devices the cooking is a line at a time, and raw mode turns that off.
;
; Bits 0 and 1 say the device is the console's input and output.  CTTY
; sets both on the device it moves the console to, as MS-DOS's does
; (tcmd2b.asm, "Make sure has CON attributes"), on the byte 4400h gave
; it, and a cooked 3Fh then reads a line from it as it would from the
; keyboard - edited, echoed, with an LF after the CR (f3F_ccon).
;
; REFUSED AS 6.22 REFUSES (measured, CLK54.TXT 2.2, 2.3): a handle not
; open 6; a share's file 1 whatever DX is, at the network's locus, as
; Windows for Workgroups' redirector answers; DH not 0, 13 "invalid
; data" (DOS 4 took DH = 1, 6.22 does not); a file 1.  Until then DH
; was looked at before the handle, and a file was 1 for any DX.
f44_set:
        call    sft_getbx
        jc      f44_bad
        test    dword ptr [esi+SFT_FLAGS],SFTF_NET
        jnz     f44_snet
        cmp     byte ptr [ebp+F_EDX+1],0
        jne     f44_sdata
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jz      f44_unsup               ; a file has no device byte to set
        mov     byte ptr [call_loc],4   ; ioctl_check_device's
        call    f44_devword             ; DL = the byte it has
        mov     byte ptr [ebp+F_EAX],dl ; AX = 44h:that
        mov     al,byte ptr [ebp+F_EDX]
        or      al,80h                  ; still a device
        mov     [esi+SFT_DEVBITS],al
        and     dword ptr [esi+SFT_FLAGS],NOT (SFTF_RAW OR SFTF_CONIN OR SFTF_CONOUT OR SFTF_DEVEOF)
        or      dword ptr [esi+SFT_FLAGS],SFTF_DEVSET
        test    al,40h
        jnz     f44_seof
        or      dword ptr [esi+SFT_FLAGS],SFTF_DEVEOF
f44_seof:
        test    al,DEVB_CIN
        jz      f44_snoin
        or      dword ptr [esi+SFT_FLAGS],SFTF_CONIN
f44_snoin:
        test    al,DEVB_COUT
        jz      f44_snoout
        or      dword ptr [esi+SFT_FLAGS],SFTF_CONOUT
f44_snoout:
        test    al,DEVB_RAW
        jz      i21_ok
        or      dword ptr [esi+SFT_FLAGS],SFTF_RAW
        jmp     i21_ok
f44_sdata:
        jmp     i21_ebaddata
f44_snet:
        mov     word ptr [ebp+F_EAX],ERR_FUNC
        mov     word ptr [last_err],ERR_FUNC
        mov     byte ptr [err_onnet],2  ; at 3, the network's (err_classify)
        jmp     i21_failed

;--- 06h: is there anything to read? ----------------------------------
; FFh means ready, 00h means not.  For a FILE the answer is "not at the
; end yet", and that is the reading that makes this call useful: it is
; how a filter asks whether its input has run out without consuming a
; byte to find out.
f44_instat:
        call    sft_getbx
        jc      f44_bad
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jz      f44_infile
        call    sft_dev
        cmp     dl,DEV_LOADED
        jne     f44_inown
        mov     ecx,DEVC_INSTAT         ; a loaded driver is asked, and
        jmp     short f44_drvstat       ; busy means nothing to read
f44_inown:
        cmp     dl,DEV_CLOCK
        je      f44_clkin
        cmp     dl,DEV_AUX
        je      f44_auxin
        cmp     dl,DEV_CON
        jne     f44_ready               ; NUL is always ready to say "end",
                                        ; and a printer is never read
        call    con_kst
        jz      f44_notready
        jmp     short f44_ready
; A SERIAL PORT IS READY WHEN A BYTE HAS COME IN, as MS-DOS 6.22 answers:
; 00h on AUX with nothing at COM1 (DEV47.TXT N8).  It said FFh always.
f44_auxin:
        call    aux_stat                ; -> AL = FFh or 00h
        mov     byte ptr [ebp+F_EAX],al
        jmp     i21_ok
f44_clkin:                              ; CLOCK$: AX = 0000h, as MS-DOS 6.22
        mov     word ptr [ebp+F_EAX],0  ; answers (DEV47.TXT 2.4)
        jmp     i21_ok
f44_infile:
        mov     eax,[esi+SFT_POS]
        cmp     eax,[esi+SFT_SIZE]
        jb      f44_ready
f44_notready:
        mov     byte ptr [ebp+F_EAX],00h
        jmp     i21_ok
f44_ready:
        mov     byte ptr [ebp+F_EAX],0FFh
        jmp     i21_ok

;--- 07h: can it be written to? ---------------------------------------
; Always, for everything here.  There is no spooler and no driver queue
; to be full, and a disk that is full fails the write rather than
; refusing it in advance.  The handle is still checked, because a
; program is entitled to find out that its handle is bad.
f44_outstat:
        call    sft_getbx
        jc      f44_bad
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jz      f44_ready
        call    sft_dev
        cmp     dl,DEV_CLOCK
        je      f44_clkout
        cmp     dl,DEV_LOADED
        jne     f44_ready
        mov     ecx,DEVC_OUTSTAT        ; ...and busy here means full
f44_drvstat:
        call    dl_short
        jc      f44_ready               ; a driver that fails the question
        test    eax,DEVS_BUSY           ; is not busy for the asking
        jz      f44_ready
        jmp     f44_notready

;--- 07h ON CLOCK$ IS A CRITICAL ERROR, as MS-DOS 6.22's clock driver
;--- makes it: "unknown command" writing the device (AH = BFh, DI = 3),
;--- and then AX = 01FFh for Ignore and FFFFh for Fail, with the carry
;--- clear either way; Retry asks again (measured, DEV47.TXT 2.4).
f44_clkout:
        call    crit_clock              ; -> AL, the answer
        cmp     al,CERR_RETRY
        je      f44_clkout
        mov     word ptr [ebp+F_EAX],01FFh      ; Ignore
        cmp     al,CERR_FAIL
        jne     f44_clkign
        mov     word ptr [ebp+F_EAX],0FFFFh     ; Fail
f44_clkign:
        jmp     i21_ok

;--- 02h and 03h: IOCTL read and write.  DS:DX the buffer, CX the
;--- count, AX what moved.  See dl_ioctl for which drivers and why a
;--- native program's buffer goes through a bounce.
f44_ioin:
        mov     ecx,DEVC_IOCTLIN
        jmp     short f44_io
f44_ioout:
        mov     ecx,DEVC_IOCTLOUT
f44_io:
        push    ecx                     ; the request, for dl_ioctl
        mov     eax,[ebp+F_EDX]
        movzx   ecx,word ptr [ebp+F_ECX]
        call    cbuf_ok
        jc      f44_iodeny
        call    sft_getbx
        jc      f44_iobad
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jz      f44_iofunc
        ; A DEVICE'S IS AT LOCUS 4, "serial device", as DOS4SRC's localrw
        ; (dos\ioctl.asm) sets it for every character device before it
        ; tests the header's IOCTL bit: 59h after a 4402h or a 4403h that
        ; a device without IOCTL refused says 1, 7, 4, 4 on MS-DOS 6.22
        ; (DEV47.TXT N6).  It said locus 1.
        mov     byte ptr [call_loc],4
        call    sft_dev
        call    con_cpdev               ; the console: DISPLAY.SYS's, or
        cmp     dl,DEV_EMM              ; its driver's, if any
        je      f44_emmrd
        cmp     dl,DEV_LOADED
        jne     f44_iodev
        pop     ecx
        mov     edi,[ebp+F_EDX]
        movzx   eax,word ptr [ebp+F_ECX]
        call    dl_ioctl                ; -> EAX moved, or CF and the error
        jc      f44_drverr
        mov     [ebp+F_EAX],ax
        jmp     i21_ok
f44_drverr:
        cmp     ax,ERR_FUNC             ; the header takes no IOCTL
        je      f44_devfunc
        jmp     i21_fail
f44_iodeny:
        pop     ecx
        jmp     buf_deny
f44_iobad:
        pop     ecx
        jmp     f44_bad
f44_iofunc:
        pop     ecx
        jmp     f44_unsup
f44_iodev:                              ; PM-DOS's own devices take none
        pop     ecx
f44_devfunc:
        mov     ax,ERR_FUNC
        jmp     i21_failc

;--- 02h to EMMXXXX0: function 1 of EMM386's IOCTL read, and only that.
; The first byte of the buffer is the function.  1 asks for Windows'
; EMM import interface: six bytes, the physical address of the import
; data and its version, major then minor (MS-DOS 6.22's EMM386 answers
; 00119000h and 1.00, measured 2026-12-04).  WIN.COM asks it before it
; picks a mode for a plain
; WIN: an expanded-memory manager that does not answer 1.00 to 1.0B is
; one 386 enhanced mode cannot take over from, and WIN.COM starts
; standard mode instead (WIN.COM 2C1Bh).  With EMS= on - Setup's
; CONFIG.SYS has EMS=AUTO - Windows 3.1 started in standard mode every
; time until this answered (2026-11-28).
;
; THE ANSWER IS 1.00 WITH NOTHING TO IMPORT, AND BOTH HALVES ARE TRUE.
; Windows does not take expanded memory over from PM-DOS: PM-DOS parks
; before WIN386 looks, and the park takes the manager's name off the
; machine (park_savevecs), so there is no manager left to import from
; and WIN386 brings its own.  Address 0 says there is no data.  The
; other functions (0, 2-4: CEMM.EXE's link, EMM386's version, pool
; sizes, its UMB segment) are EMM386's own and are refused.
f44_emmrd:
        pop     ecx
        cmp     ecx,DEVC_IOCTLIN
        jne     f44_unsup               ; nothing to write to
        cmp     word ptr [ebp+F_ECX],6
        jne     f44_unsup               ; EMM386 wants exactly six
        mov     edi,[ebp+F_EDX]         ; checked by cbuf_ok above
        cmp     byte ptr [edi],1
        jne     f44_unsup
        mov     dword ptr [edi],0       ; no import data
        mov     word ptr [edi+4],0001h  ; version 1.00: major, then minor
        mov     word ptr [ebp+F_EAX],6
        jmp     i21_ok

;--- 0Ch: the generic IOCTL for a character device.  CH the category,
;--- CL the function, DS:DX its block, SI and DI passed on.  A native
;--- program's block is copied for the driver (dl_genioctl), as far as
;--- its own length words say, and those have to be the program's.
f44_genchar:
        call    sft_getbx
        jc      f44_bad
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jz      f44_unsup
        call    sft_dev
        movzx   ecx,word ptr [ebp+F_ECX]
        call    con_gendev              ; MODE CON LINES= is ANSI.SYS's,
        cmp     dl,DEV_PRN              ; MODE CON CP DISPLAY.SYS's
        je      f44_prnioc
        cmp     dl,DEV_LOADED
        jne     f44_unsup
        mov     eax,[ebp+F_EDX]
        cmp     eax,100000h
        jb      fgc_call
        push    ecx
        mov     ecx,4                   ; the length words
        call    cbuf_ok
        jc      fgc_deny
        mov     ecx,[esp]
        call    gen_size                ; -> ECX = the whole block
        jc      fgc_size                ; dl_genioctl refuses it
        call    cbuf_ok
        jc      fgc_deny
fgc_size:
        pop     ecx
fgc_call:
        movzx   ecx,word ptr [ebp+F_ECX]
        movzx   esi,word ptr [ebp+F_ESI]
        movzx   edi,word ptr [ebp+F_EDI]
        call    dl_genioctl
        jc      f44_drverr
        jmp     i21_ok
fgc_deny:
        pop     ecx
        jmp     buf_deny

;--- 0Ch on PRN or LPTn (DH = the port, 0 = LPT1): category 05h, the
;--- printer's iteration count - 45h sets it from the word at DS:DX, 65h
;--- puts it there.  MS-DOS 6.22's PRN starts at 80 (measured).  PM-DOS
;--- keeps the count and gives it back; how long a printer is waited for
;--- is still the BIOS's time-out and MODE's retry (crit_prn).
f44_prnioc:
        movzx   edx,dh
        cmp     edx,2
        ja      f44_badcmd
        mov     ax,[ebp+F_ECX]
        cmp     ah,05h
        jne     f44_badcmd
        cmp     al,45h
        je      fpi_ok
        cmp     al,65h
        jne     f44_badcmd
fpi_ok:
        push    eax
        mov     ecx,2
        call    cbuf_dx
        pop     eax
        jc      buf_deny
        mov     edi,[ebp+F_EDX]
        cmp     al,45h
        jne     fpi_get
        mov     cx,[edi]
        mov     [prn_iter+edx*2],cx
        jmp     i21_ok
fpi_get:
        mov     cx,[prn_iter+edx*2]
        mov     [edi],cx
        jmp     i21_ok

;--- 10h: would 0Ch do CX for the handle BX?  PRN and LPTn: 0545h and
;--- 0565h (f44_prnioc).  A device whose header does not say it takes
;--- the query - the console, AUX, NUL, a loaded driver's - is 1, as
;--- MS-DOS 6.22 answers for CON and COM1; a file 1 too.
f44_qchar:
        call    sft_getbx
        jc      f44_bad
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jz      f44_unsup
        call    sft_dev
        cmp     dl,DEV_PRN
        jne     f44_unsup
        cmp     word ptr [ebp+F_ECX],0545h
        je      i21_ok
        cmp     word ptr [ebp+F_ECX],0565h
        je      i21_ok
        ; (fall through)
;--- f44_badcmd - a generic IOCTL function the device has not got: CF,
;--- AX = 5 and 59h 22, "bad command", as MS-DOS 6.22 answers (K3G).
f44_badcmd:
        mov     word ptr [ebp+F_EAX],ERR_ACCESS
        mov     word ptr [last_err],ERR_BADFUNC
        mov     byte ptr [err_onnet],0
        jmp     i21_failed

;--- 11h: would 0Dh do CX for the drive BL?  Category 08h, function 60h
;--- - get device parameters, the one 0Dh has (f44_genblk); any other
;--- function of the category is "bad command", any other category 1,
;--- as MS-DOS 6.22 answers (it has more of them).  A CD-ROM's, a
;--- share's and a RAM disk's letter take no 0Dh at all: 1 (f44_gendrv).
f44_qblk:
        call    f44_gendrv
        cmp     byte ptr [ebp+F_ECX+1],08h
        jne     f44_unsup
        cmp     byte ptr [ebp+F_ECX],60h
        jne     f44_badcmd
        jmp     i21_ok

;--- 08h: can the media be changed? -----------------------------------
; AX = 0 removable, 1 fixed.  Decided by the BIOS drive number of the
; volume, which is what 80h has meant since the first hard disk, and
; not by the partition or the file system - two volumes on one disk
; give the same answer because they are on the same physical thing.
;
; This is what an installer asks before it says "insert disk 2", and
; what a program that caches a directory asks before it decides it may.
;
; A CD-ROM's letter is "invalid function" here and REMOTE to 09h, as a
; letter MSCDEX serves is: MSCDEX is a redirector, and DOS answers 08h
; for a redirector's drive with error 1 and 09h with bit 12.  MSD tells
; a CD-ROM drive by exactly that, and with "removable" and "local" it
; listed D: as a 1.44M diskette drive of 265 cylinders (2026-10-09).
; RMDOS gives the same two answers under Windows (f44_notnet).
f44_removbl:
        call    f44_drive
        jc      f44_baddrv
        test    byte ptr [ebx+DRV_FLAGS],DRVF_CDROM
        jnz     f44_unsup
        test    byte ptr [ebx+DRV_FLAGS],DRVF_USB   ; a USB disk comes and goes,
        jnz     f44_remov                           ; whatever its number says
        cmp     byte ptr [ebx+DRV_BIOS],80h     ; the table, not the mounted volume
        jae     f44_fixed
f44_remov:
        mov     word ptr [ebp+F_EAX],0
        jmp     i21_ok
f44_fixed:
        mov     word ptr [ebp+F_EAX],1
        jmp     i21_ok

;--- 09h: is the drive somebody else's? -------------------------------
; DX is the attribute word of the driver behind the drive, and bit 12 is
; "remote" - MS-DOS 6.22's rule, measured (KERN3\src\K3D.ASM, 2026-12-09):
;
;   a diskette, a hard disk                 08C2h  IO.SYS's disk driver
;   a RAM disk (RAMDRIVE.SYS)               0800h  its header's word
;   a CD-ROM (MSCDEX), a share (WfW)        1000h  remote, and nothing else
;   a SUBST letter                          8000h  with the host's word
;   no such drive                           CF, 15
;
; and so here: the kernel's own disks, USB disks and mounted images are
; DEV_ATTR_DISK, a real-mode block driver's unit its header's word, a
; 32-bit driver's (RAMDISK.SYS's) DEV_ATTR_D32, a CD-ROM (see 08h) and a
; NET USE letter 1000h.  PM-DOS has no SUBST.  The call still VALIDATES
; the drive, because "no" and "there is no such drive" are different
; answers.  It said 0 for every local drive until 2026-12-09, and 0 for
; a NET USE letter until 2026-12-08.  AX is left as it came; 6.22 leaves
; something of its own there.
f44_remote:
        call    f44_drive
        jc      f44_baddrv
        call    f44_word
        mov     [ebp+F_EDX],edx
        jmp     i21_ok

;--- f44_word - EBX = a drive's drv_tbl row -> EDX = the word 4409h
;--- answers for it (f44_remote).  Everything else kept.
f44_word:
        mov     edx,1000h                       ; remote
        cmp     byte ptr [ebx+DRV_TYPE],NET_DRV_TYPE
        je      f44w_out
        test    byte ptr [ebx+DRV_FLAGS],DRVF_CDROM
        jnz     f44w_out
        mov     edx,DEV_ATTR_DISK
        test    byte ptr [ebx+DRV_FLAGS],DRVF_DRIVER
        jz      f44w_out
        push    eax
        push    ecx
        mov     edx,DEV_ATTR_D32
        mov     al,[ebx+DRV_BIOS]
        call    dl_unitfar                      ; a real-mode driver's: EAX =
        jc      f44w_d32                        ; its header, segment:offset
        movzx   edx,ax
        shr     eax,16
        shl     eax,4
        movzx   edx,word ptr [eax+edx+DEVH_ATTR]
f44w_d32:
        pop     ecx
        pop     eax
f44w_out:
        ret

;--- f44_gendrv - f44_drive for the block IOCTLs, 0Dh, 0Eh, 0Fh and 11h:
;--- EBX = the row and AL = the drive (0 = A:), or no return - the call
;--- ends 15 for no such drive, and 1 for one whose word (f44_word) does
;--- not have the generic IOCTL bit: a CD-ROM, a share, a RAM disk.  As
;--- MS-DOS 6.22 answers all four for MSCDEX's letter and RAMDRIVE.SYS's
;--- (measured, KERN3\src\K3M.ASM, 2026-12-09), where this answered 0Eh
;--- for every letter and 0Dh and 11h for a RAM disk.
f44_gendrv:
        call    f44_drive
        jc      f44g_bad
        push    edx
        call    f44_word
        test    edx,DEV_ATTR_GENIOCTL
        pop     edx
        jz      f44g_unsup
        ret
f44g_bad:
        pop     eax                             ; our caller's return
        jmp     f44_baddrv
f44g_unsup:
        pop     eax
        jmp     f44_unsup

;--- 0Bh: how hard to try when a file is locked -----------------------
; Accepted and discarded.  PM-DOS is single-tasking and has no record
; locking, so a retry count describes a wait that can never happen -
; but refusing it would fail programs that set one defensively at
; startup and never lock anything.
f44_retry:
        jmp     i21_ok

;--- 0Eh: does this drive answer to another letter? -------------------
;--- 0Fh: make this letter the one it answers to ----------------------
; AL = 0 means "it has only this one", and since v0.26 a letter IS a
; volume - but for A: and B: ON A MACHINE WITH ONE DISKETTE DRIVE, which
; are the one drive: there AL is the letter that has it now, 1 = A:,
; and 0Fh gives it to the letter asked about and answers that letter.
; MS-DOS 6.22, measured (KERN3\src\K3M.ASM, 2026-12-09): one drive,
; 0Eh A: and B: 1; 0Fh B: 2, after which 0Eh A: and B: say 2; 0Fh A: 1.
; Two drives, a hard disk: 0 for both calls.  A CD-ROM's and a RAM
; disk's letter: 1, invalid function (f44_gendrv).  RMDOS answers 0Eh
; the same way (its f44_drvmap).  This answered 0 for A: and B:, and
; refused 0Fh, until 2026-12-09.  Which letter has the drive is only
; kept for these two calls: the kernel does not ask for the diskette
; to be swapped when the other letter is used, as MS-DOS does.
f44_drvmap:
        call    f44_gendrv
        call    f44_onefd               ; -> CF and DL = the letter that
        jnc     f44m_set                ; has it, for A: or B: of one drive
        xor     dl,dl
f44m_set:
        mov     byte ptr [ebp+F_EAX],dl
        jmp     i21_ok
f44_drvset:
        call    f44_gendrv
        call    f44_onefd
        jc      f44m_none
        inc     al                      ; the letter asked about, 1 = A:
        mov     [fd_owner],al
        mov     dl,al
        jmp     short f44m_set
f44m_none:
        xor     dl,dl
        jmp     short f44m_set

;--- f44_onefd - EBX = a drive's row, AL = the drive (0 = A:): CF clear
;--- if it is A: or B: and the machine has one diskette drive (the BIOS's
;--- count, i13_fdcount), with DL = the letter that has the drive now.
f44_onefd:
        cmp     al,1
        ja      f44o_no
        test    byte ptr [ebx+DRV_FLAGS],DRVF_FLOPPY
        jz      f44o_no
        cmp     byte ptr [i13_fdcount],1
        jne     f44o_no
        mov     dl,[fd_owner]
        clc
        ret
f44o_no:
        stc
        ret

;---------------------------------------------------------------------
; f44_drive - the drive in BL (0 = default, 1 = A:), looked up.
;             CF set if there is no such drive; EBX = its drv_tbl row.
;
; LOOKED UP, NOT MOUNTED, and the difference is the whole point.  This
; served the three INFORMATIONAL subfunctions - 08h removable, 09h
; remote, 0Eh drive map - by calling vol_select, which mounts the
; volume, which READS THE DISK.  For a floppy drive with no disk in it
; that read fails, and a failed read on a DOS call is a critical error:
; "Not ready reading drive A - Abort, Retry, Fail?" and a wait for a
; keystroke.
;
; A real DOS answers all three out of the drive parameter block
; without touching the medium, which is exactly WHY a program uses
; them.  Windows 3.1 asks 4408 about drive A: while it is starting,
; gets no answer back, and stops - and because it has already switched
; the screen to 640x480 by then, the prompt waiting for a key is
; drawn where nothing can be seen.  Twenty-one releases of tests never
; found it because every one of them boots with a disk in the drive,
; and a machine with an empty floppy drive is the ordinary case.
;
; Everything these three need is in drv_tbl, which the boot-time scan
; filled in: the BIOS drive number says removable or fixed, and
; DRVF_PRESENT says whether the letter means anything.  No I/O.
;---------------------------------------------------------------------
f44_drive:
        mov     al,[ebp+F_EBX]
        call    drv_arg
        jc      f44d_no
        call    drv_slot                ; AL -> EBX, and nothing else
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        jz      f44d_no
        clc
        ret
f44d_no:
        stc
        ret

f44_baddrv:
        jmp     i21_ebaddrv
f44_bad:
        jmp     i21_ebadh
f44_unsup:
        jmp     i21_unsup

;--- 0Dh: the generic IOCTL for a block device.  BL the drive (0 the
;--- default, 1 = A:), CH the category, CL the function, DS:DX the
;--- block.  ONE FUNCTION, CX = 0860h, GET DEVICE PARAMETERS: the
;--- drive's type and cylinders and a BPB (DVP_ in PMDOS.INC).
;
; MSD asks it of every fixed disk for its Disk Drives report, and took
; "invalid function" for an error worth ending the report over: its
; int86x maps the error to errno, and at the end of the section MSD
; prints "Error Writing" and strerror's "Invalid argument" and stops -
; on the rig as on the 486 (2026-10-09).  MS-DOS has answered this
; since 3.2 for every block drive.  The rest of 0Dh - setting the
; parameters, tracks, the media ID - is still refused, and a CD-ROM's
; letter refuses all of it, as MSCDEX's do.
;
; DVP_SPECIAL bit 0 asks for the medium in the drive rather than the
; drive's own format.  A fixed disk's own format is its volume, read
; off the disk if nothing has yet.  A diskette drive's is what the BIOS
; says the drive is, and the disk is read only when bit 0 asks for it,
; so that the question about an empty drive is not a critical error.
f44_genblk:
        call    f44_gendrv              ; -> EBX = the row, AL = the drive
        cmp     word ptr [ebp+F_ECX],0860h
        jne     f44_unsup
        mov     [f4d_drive],al
        mov     al,[ebx+DRV_BIOS]
        mov     [f4d_bios],al
        mov     ecx,DVP_LEN
        call    cbuf_dx
        jc      buf_deny
        mov     edi,[ebp+F_EDX]
        push    edi                     ; all of it after the byte that
        inc     edi                     ; asked
        xor     eax,eax
        mov     ecx,DVP_LEN - 1
        rep     stosb
        pop     edi
        cmp     byte ptr [f4d_bios],80h
        jb      f4d_floppy

        ; A fixed disk: the BIOS's view of its geometry, as a DOS
        ; program's INT 13h has it, and the volume's own BPB
        mov     byte ptr [edi+DVP_TYPE],DVT_FIXED
        mov     word ptr [edi+DVP_ATTR],DVA_FIXED
        mov     al,[f4d_bios]
        call    dword ptr ds:[IOS_DRVGEO]       ; CX = spt, DX = heads,
        jc      f4d_nogeo                       ; EBX = C*H*S
        mov     [edi+DVP_SPT],cx
        mov     [edi+DVP_HEADS],dx
        movzx   ecx,cx
        movzx   edx,dx
        imul    ecx,edx
        jecxz   f4d_nogeo
        mov     eax,ebx
        xor     edx,edx
        div     ecx
        cmp     eax,0FFFFh
        jbe     f4d_cyls
        mov     eax,0FFFFh
f4d_cyls:
        mov     [edi+DVP_CYLS],ax
f4d_nogeo:
        mov     al,[f4d_drive]
        call    vol_select
        jc      f4d_fail
        cmp     byte ptr [vol_fs],FS_FAT
        jne     f4d_fail
        call    f4d_bpb
        jmp     i21_ok

        ; A diskette drive: its type from the BIOS, and the BPB of the
        ; format it was made for unless the disk in it was asked about
f4d_floppy:
        mov     byte ptr [f4d_fdt],FDT_1440     ; until the drive says
        mov     al,[f4d_bios]
        mov     ah,FDF_TYPE
        call    dword ptr ds:[IOS_FLOPPY]       ; BL = FDT_*, CH = cylinders
        jc      f4d_fdtype
        movzx   eax,ch
        mov     [edi+DVP_CYLS],ax
        cmp     bl,FDT_2880
        ja      f4d_fdtype
        cmp     bl,FDT_NONE
        je      f4d_fdtype
        mov     [f4d_fdt],bl
f4d_fdtype:
        movzx   ebx,byte ptr [f4d_fdt]
        mov     al,[f4d_dvt + ebx]
        mov     [edi+DVP_TYPE],al
        cmp     word ptr [edi+DVP_CYLS],0
        jne     f4d_fdcyl
        mov     word ptr [edi+DVP_CYLS],80
        cmp     bl,FDT_360
        jne     f4d_fdcyl
        mov     word ptr [edi+DVP_CYLS],40
f4d_fdcyl:
        test    byte ptr [edi+DVP_SPECIAL],1
        jnz     f4d_medium
        imul    esi,ebx,DVP_BPBLEN              ; the drive's own format
        add     esi,OFFSET f4d_fdbpb - DVP_BPBLEN
        push    edi
        add     edi,DVP_BPS
        mov     ecx,DVP_BPBLEN
        rep     movsb
        pop     edi
        jmp     i21_ok
f4d_medium:
        mov     al,[f4d_drive]                  ; the disk in it, read now
        call    vol_select
        jc      f4d_fail
        cmp     byte ptr [vol_fs],FS_FAT
        jne     f4d_fail
        call    f4d_bpb
        ; a diskette's BPB carries its tracks and sides and the volume
        ; layer does not keep them: two sides, forty or eighty tracks,
        ; and what that leaves is the sectors a track - 9, 15, 18, 21
        ; for DMF, 36
        movzx   eax,word ptr [edi+DVP_TOTSEC16]
        mov     ecx,40 * 2
        cmp     eax,720
        jbe     f4d_tracks
        mov     ecx,80 * 2
f4d_tracks:
        xor     edx,edx
        div     ecx
        mov     [edi+DVP_SPT],ax
        mov     word ptr [edi+DVP_HEADS],2
        jmp     i21_ok
f4d_fail:
        jmp     i21_egeneral

;--- f4d_bpb - EDI = the block: its BPB from the volume in vol_state,
;--- in the volume's LOGICAL sectors as 7302h's numbers are.  The
;--- hidden sectors are where the volume starts on the disk.  SPT and
;--- HEADS are the caller's.
f4d_bpb:
        push    ecx
        movzx   ecx,byte ptr [fat_lshift]
        mov     eax,512
        shl     eax,cl
        mov     [edi+DVP_BPS],ax
        mov     eax,[fat_spc]
        shr     eax,cl
        mov     [edi+DVP_SPC],al
        mov     eax,[fat_rsvd]
        shr     eax,cl
        mov     [edi+DVP_RSVD],ax
        mov     eax,[fat_nfats]
        mov     [edi+DVP_NFATS],al
        mov     eax,[fat_rootent]
        mov     [edi+DVP_ROOT],ax
        mov     eax,[fat_totsec]
        shr     eax,cl
        cmp     byte ptr [fat_type],32
        je      f4b_big
        cmp     eax,0FFFFh
        ja      f4b_big
        mov     [edi+DVP_TOTSEC16],ax
        jmp     short f4b_media
f4b_big:
        mov     [edi+DVP_TOTSEC32],eax
f4b_media:
        mov     al,[fat_media]
        mov     [edi+DVP_MEDIA],al
        cmp     byte ptr [fat_type],32          ; FAT32's is in the 32-bit
        je      f4b_hidden                      ; BPB, which this is not
        mov     eax,[fat_spf]
        shr     eax,cl
        mov     [edi+DVP_SPF],ax
f4b_hidden:
        mov     eax,[fat_partlba]
        shr     eax,cl
        mov     [edi+DVP_HIDDEN],eax
        pop     ecx
        ret

prn_iter        dw      80, 80, 80              ; LPT1-3's iteration counts
                                                ; (f44_prnioc)
fd_owner        db      1                       ; one diskette drive: the letter
                                                ; that has it, 1 = A: (f44_drvmap)
; 0Ah's line editor (fn0A): where the line began (DOS's column), the
; line's room, the template's length and the place in it, the count
; typed, insert on, and the line typed at another device than CON
f0A_col         db      0
f0A_room        db      0
f0A_tlen        db      0
f0A_tp          db      0
f0A_n           db      0
f0A_ins         db      0
f0A_dev         db      0
f0A_scr         db      0                       ; 1: 3Fh's line (f0A_out)
f0A_keys        db      3Bh                     ; the keys with no character:
                dd      f0A_copy1               ; F1
                db      4Dh
                dd      f0A_copy1               ; Right
                db      3Ch
                dd      f0A_copyto              ; F2
                db      3Dh
                dd      f0A_copyall             ; F3
                db      3Eh
                dd      f0A_skipto              ; F4
                db      3Fh
                dd      f0A_reedit              ; F5
                db      40h
                dd      f0A_f6                  ; F6
                db      41h
                dd      f0A_f7                  ; F7
                db      4Bh
                dd      f0A_bs                  ; Left
                db      52h
                dd      f0A_inskey              ; Ins
                db      53h
                dd      f0A_skip1               ; Del
                db      0
f0A_line        db      256 dup (0)             ; the line as it is typed
; 3Fh's line from CON (f3F_con): the rest of it still to be read (0 if
; none), and the line - 0Ah's buffer of 128 bytes, and the LF after its CR
con_tpos        dd      0
con_buf         db      131 dup (0)
f4d_drive       db      0
f4d_bios        db      0
f4d_fdt         db      0
f4d_dvt         db      DVT_OTHER, DVT_360, DVT_1200, DVT_720, DVT_OTHER, DVT_2880
                                        ; by FDT_*, none counted as 1.44M
; Each drive's own format, by FDT_* from FDT_360: bytes a sector,
; sectors a cluster, reserved, FATs, root entries, sectors, media,
; sectors a FAT, sectors a track, heads, hidden, sectors (32-bit).
f4d_fdbpb       dw      512
                db      2
                dw      1
                db      2
                dw      112, 720
                db      0FDh
                dw      2, 9, 2
                dd      0, 0                    ; 360K
                dw      512
                db      1
                dw      1
                db      2
                dw      224, 2400
                db      0F9h
                dw      7, 15, 2
                dd      0, 0                    ; 1.2M
                dw      512
                db      2
                dw      1
                db      2
                dw      112, 1440
                db      0F9h
                dw      3, 9, 2
                dd      0, 0                    ; 720K
                dw      512
                db      1
                dw      1
                db      2
                dw      224, 2880
                db      0F0h
                dw      9, 18, 2
                dd      0, 0                    ; 1.44M
                dw      512
                db      2
                dw      1
                db      2
                dw      240, 5760
                db      0F0h
                dw      9, 36, 2
                dd      0, 0                    ; 2.88M
f4d_fdend:
IF (f4d_fdend - f4d_fdbpb) NE 5 * DVP_BPBLEN
        .ERR    <f4d_fdbpb: a row is not DVP_BPBLEN bytes>
ENDIF

;=====================================================================
; 45h - DUP.  BX = handle -> AX = a second handle to the same open
;       file.
;
; A NATIVE PROGRAM'S handles ARE global-table slots, so there is
; nothing to refcount: its new handle is a full COPY of the slot,
; position and all, and the pair track the file independently from
; then on.  That is less than DOS promises (its dups share one SFT
; entry and move together) but enough for what DUP is for: a shell
; parking a standard handle while a redirection borrows the slot.
; The owner rides along in the copy, so the duplicate belongs to
; whoever opened the original.
;
; A DOS PROGRAM'S 45h DOES NOT COME HERE: JFT.INC (jp_dup) gives it a
; second entry in its own handle table naming the same slot, counted
; in jft_ref, so its dups share one entry and one position, as DOS's
; do (VSH.TXT, DUPP d).  Each close of one writes the directory entry
; of a written file, and the last frees the slot (jft_release).
;=====================================================================
fn45:
        call    sft_getbx
        jc      f45_bad
        push    esi                     ; the source slot
        call    sft_new                 ; -> AX = handle, ESI = new slot
        pop     edx
        jc      f45_full
        mov     edi,esi
        mov     esi,edx
        call    sft_dupent              ; a second slot, a second open
        mov     [ebp+F_EAX],ax
        jmp     i21_ok
f45_bad:
        jmp     i21_ebadh
f45_full:
        jmp     i21_enohandles

;=====================================================================
; 46h - FORCEDUP.  Make handle CX refer to what handle BX refers to,
;       properly closing (and flushing) whatever CX held.  This is
;       the other half of redirection: COMMAND points 0 or 1 at a
;       file, runs the command, and points it back - the close of
;       the file it displaces is what writes the directory entry.
;=====================================================================
fn46:
        call    sft_getbx
        jc      f46_bad
        movzx   ecx,word ptr [ebp+F_ECX]
        cmp     ecx,MAX_HANDLES
        jae     f46_bad
        cmp     ecx,3
        jae     f46_slot
        cmp     byte ptr [d32_live],0   ; a 32-bit program's 0-2 under a
        je      f46_slot                ; DOS program are that program's
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        je      d32_dup2                ; (VDM.INC)
f46_slot:
        cmp     ecx,ebx
        je      f46_same
        mov     edx,esi                 ; EDX = the source slot
        mov     esi,ecx
        imul    esi,SFT_LEN
        add     esi,OFFSET sft_tbl      ; ESI = the target slot
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jz      f46_copy
        call    sft_close               ; flush + free what it held
f46_copy:
        mov     edi,esi
        mov     esi,edx
        call    sft_dupent              ; as 45h: a slot, an open
f46_same:
        jmp     i21_ok
f46_bad:
        jmp     i21_ebadh

;=====================================================================
; 47h - get current directory of drive DL (0 = default, 1 = A:) into
;       the 64-byte buffer at ESI (DOS style: no drive, no leading
;       backslash, root = "")
;=====================================================================
fn47:
        mov     al,[ebp+F_EDX]          ; the caller's DL: 0 = default, 1 = A:
        call    drv_arg
        jc      f47_bad
        call    vol_cdsonly             ; a fixed disk's volume not mounted:
        jnc     f47_cds                 ; the root, nothing read (FAT.INC)
        call    vol_select
        jc      f47_bad
f47_cds:
        xor     edx,edx                 ; a share's is the driver's, in
        cmp     byte ptr [vol_fs],FS_NET        ; 8.3 (NETFS.INC)
        je      net_getcwd
        mov     ecx,64                  ; is what is measured - see buf_ok
        call    cbuf_si
        jc      buf_deny
        mov     edi,[ebp+F_ESI]
        call    cwd_string
        jmp     i21_ok
f47_bad:
        jmp     i21_ebaddrv

;=====================================================================
; 48h - allocate EBX bytes -> EAX = address
;       (flat deviation: bytes, not paragraphs)
;
; WHICH HEAP DEPENDS ON WHO IS ASKING, and it has to.  The kernel
; allocates out of the arena above 2MB, which is where the arena has
; always been; a native program cannot see that memory at all now, so
; an address out of it would be a pointer that faults the first time it
; is used - worse than a refusal, because the program would carry it
; around until the damage was somewhere else.  A program's memory comes
; out of its own slot: between the end of its BSS and its stack, and
; above the stack once the slot has grown - which it does, here, when
; that is not enough (RING3.INC, slot_grow).
;
; That is what DOS did with a .COM, which owned its segment and
; allocated from inside it.  It also ends correctly: the heap is inside
; the slot, and the slot goes back to the arena whole when the program
; ends, so a program's heap needs neither an owner nor a sweep.
;=====================================================================
fn48:
        mov     ebx,[ebp+F_EBX]
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        je      f48_slot
        call    arena_alloc
        jc      f48_nomem
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
f48_slot:
        call    r3h_alloc
        jnc     f48_got
        ; THE HEAP IS SHORT, SO THE SLOT GROWS (RING3.INC, slot_grow),
        ; and the same request is made again.  This is the whole of how
        ; a native program gets more than 512K: it asks.
        call    slot_grow
        jc      f48_room
        call    r3h_alloc
        jc      f48_room
f48_got:
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
f48_room:
        ; "Largest available" is the bigger of the heap's best block and
        ; what the slot could still grow to give - see slot_room.
        push    eax
        call    slot_room
        pop     edx
        cmp     eax,edx
        jae     f48_nomem
        mov     eax,edx
f48_nomem:
        mov     [ebp+F_EBX],eax         ; largest possible
        jmp     i21_enomem

;=====================================================================
; 49h - free the block at EDX
;=====================================================================
fn49:
        mov     edx,[ebp+F_EDX]
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        je      f49_slot
        call    arena_free
        jc      f49_bad
        jmp     i21_ok
f49_slot:
        call    r3h_free
        jc      f49_bad
        jmp     i21_ok
f49_bad:
        mov     ax,ERR_BADMCB
        jmp     i21_fail

;=====================================================================
; 4Ah - resize the block at EDX to EBX bytes
;
; A DOS program's first act is traditionally to shrink its OWN block -
; "4Ah on your PSP" - so that the memory it was handed but does not
; want is available to a child.  There is nothing to shrink here: a
; PM-DOS program owns a slot of its own, and a child gets another one
; rather than the leftovers of this.  So the call is answered rather
; than refused, because a program that gets an error from it will
; usually give up on the spot.
;=====================================================================
fn4A:
        mov     edx,[ebp+F_EDX]
        mov     ebx,[ebp+F_EBX]
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        je      f4A_prog
        cmp     edx,[cur_psp]
        je      f4A_slot
        call    arena_resize
        jc      f4A_no
        jmp     i21_ok

;--- from a program, in its own terms: its PSP is at a known offset and
;--- everything else is a block out of its slot heap.
f4A_prog:
        cmp     edx,SLOT_PSP
        je      f4A_whole
        call    r3h_resize
        jc      f4A_no
        jmp     i21_ok
f4A_whole:
        mov     eax,[r3_size]
        cmp     ebx,eax
        ja      f4A_no
        jmp     i21_ok

f4A_slot:
        mov     eax,[edx+PSP_MEMTOP]    ; what the slot actually holds
        sub     eax,edx
        cmp     ebx,eax
        ja      f4A_no                  ; asking for MORE than the slot
        jmp     i21_ok

f4A_no:
        mov     [ebp+F_EBX],eax
        jmp     i21_enomem

;=====================================================================
; 50h / 51h / 62h - set and get the current PSP.
;
; 51h and 62h are the same call; 51h came first and was undocumented
; for years, 62h is the documented one, and programs use both.  50h
; exists for the debugger-and-TSR pattern of borrowing another
; program's identity for a few calls.
;
; It moves [cur_psp] only.  Ownership of handles and memory is by
; OWNER ID here, so a program cannot acquire another's files by
; pointing 50h at its PSP - which is a happy accident of the design
; rather than a check, but worth knowing.
;=====================================================================
fn50:
        mov     eax,[ebp+F_EBX]
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     f50_flat
        call    r3_flat                 ; the caller means an offset
        jc      f50_bad
f50_flat:
        mov     [cur_psp],eax
        jmp     i21_ok
f50_bad:
        jmp     i21_eaccess

fn51:
fn62:
        mov     eax,[cur_psp]
        call    i21_toprog
        mov     [ebp+F_EBX],eax
        jmp     i21_ok

;=====================================================================
; 52h - "list of lists" -> EBX = kernel information block.
;
; DOS's most-used undocumented call: the internal pointers a tool like
; MEM or DEBUG needs and no documented call provides.  Its one field
; with a fixed meaning across DOS versions is the pointer to the FIRST
; MEMORY BLOCK, which real DOS put in the word just BELOW the returned
; address - so PM-DOS puts the flat equivalent in the dword just below
; it, and MEM.EXE walks the arena from there.  The rest is PM-DOS's
; own shape; matching real DOS's DPB and SFT layout would be a
; fiction, since neither structure exists here.
;=====================================================================
fn52:
        mov     dword ptr [ebp+F_EBX],OFFSET dos_lol
        jmp     i21_ok

;=====================================================================
; 34h - get the address of the InDOS flag -> EBX.
;
; THE CALL A TSR CANNOT DO WITHOUT.  A pop-up wakes on a keystroke or
; a timer tick, which is to say from inside an interrupt, which may
; have arrived while the interrupted program was already somewhere
; inside INT 21h.  DOS is not re-entrant, so the TSR reads this flag
; to find out whether making a DOS call right now would corrupt the
; call already in progress, and waits for a quiet moment if it would.
;
; PM-DOS has been able to make a program resident since v0.25, so
; claiming TSR support without this was claiming half a thing.
;
; A 16-bit guest is answered by the VDM with the same address split
; into a far pointer - see vdm_indos - which is the reason the flag
; lives below 1MB at all.
;=====================================================================
fn34:
        mov     dword ptr [ebp+F_EBX],DOS_INDOS
        jmp     i21_ok

;=====================================================================
; 57h - get or set a file's date and time.  BX = handle.
;
;   AL=00h  get -> CX = time, DX = date
;   AL=01h  set from CX = time, DX = date
;
; Every archiver, every compiler and every MAKE in existence uses
; this: an extractor restores the timestamp it stored, and a build
; tool compares one against another to decide what is out of date.
; Without it PKUNZIP stamps everything with the wall clock and MAKE
; rebuilds the world.
;
; The stamp rides in the handle rather than being read back out of the
; directory on demand, because the directory entry does not yet hold
; what the program just set - the write-back happens at close.
;
; A DEVICE HAS ONE TOO: the time and date of its open (sft_devopen),
; which 5701h sets as a file's.  And 5701h says so in DOS's flags word
; as for a file - 4000h, and 40h, "not at the end of input", cleared
; until the next write (f44_devword, f44_hremote) - as $File_Times does
; whatever the handle is (DOS4SRC dos\handle.asm; measured, MS-DOS
; 6.22, DEV47.TXT 2.3: CON 4093h, PRN 4080h, CLOCK$ 4088h).  Nothing is
; written back for a device.  57h called a device a bad handle, 6,
; until 2026-12-21 (AFTER-REVIEW item 49 D3).
;=====================================================================
fn57:
        mov     al,[ebp+F_EAX]
        cmp     al,1
        ja      f57_badfn
        push    eax
        call    sft_getbx
        pop     eax
        jc      f57_bad
        or      al,al
        jnz     f57_set
        movzx   eax,word ptr [esi+SFT_TIME]
        mov     [ebp+F_ECX],ax
        movzx   eax,word ptr [esi+SFT_DATE]
        mov     [ebp+F_EDX],ax
        jmp     i21_ok
f57_set:
        mov     ax,[ebp+F_ECX]
        mov     [esi+SFT_TIME],ax
        mov     ax,[ebp+F_EDX]
        mov     [esi+SFT_DATE],ax
        ; DIRTY as well as SETDT: a handle opened only for reading has
        ; nothing else to write back, and without this the close would
        ; decide there was nothing to do and drop the new stamp.  A
        ; share's file takes SETDT alone: its close sends the date
        ; whatever else (net_close), and 4400h still says "not written",
        ; as WfW's redirector answers after a 5701h (measured, SFT36.TXT
        ; T5).
        or      dword ptr [esi+SFT_FLAGS],SFTF_SETDT
        test    dword ptr [esi+SFT_FLAGS],SFTF_NET
        jnz     f57_ok
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jnz     f57_dev
        or      dword ptr [esi+SFT_FLAGS],SFTF_DIRTY
        jmp     short f57_ok
f57_dev:
        or      dword ptr [esi+SFT_FLAGS],SFTF_DEVEOF
f57_ok:
        jmp     i21_ok
f57_bad:
        jmp     i21_ebadh
f57_badfn:
        jmp     i21_unsup

;=====================================================================
; 59h - get extended error information.
;
;   -> AX = the extended error code
;      BH = class, BL = suggested action, CH = locus
;
; What a program calls the moment something fails, to find out what
; actually went wrong and what to do about it - and until now PM-DOS
; answered "invalid function", so every caller learned nothing from a
; failure except that there had been one.
;
; The code is simply the last one i21_fail recorded, which is the one
; place in the kernel every failure passes through.  It is NOT cleared
; by a successful call, exactly as in real DOS: 59h is only ever asked
; immediately after a failure, and clearing on success would mean
; every intervening housekeeping call wiped the answer.
;
; The class, action and locus are a translation of that code rather
; than a second thing to keep in step, so they can never disagree with
; it.  Anything not in the table is class 0Dh (unknown), which is the
; honest answer and is also what DOS returns for its own oddities.
;
; THE LOCUS IS NOT TRANSLATED HERE: it is the one the failure wrote and
; the calls since have moved (err_live, call_loc), as MS-DOS's is.
;=====================================================================
fn59:
        movzx   eax,word ptr [last_err]
        mov     [ebp+F_EAX],ax
        call    err_classify
        mov     [ebp+F_EBX],bx
        mov     al,byte ptr [call_loc]
        mov     byte ptr [ebp+F_ECX+1],al
        jmp     i21_ok

;=====================================================================
; err_classify - AX = an extended error code -> BH class, BL action,
;                CH locus.  Clobbers ECX.
;
; Split out of 59h because there is a second caller now: the swappable
; data area publishes these same three bytes at fixed offsets, and had
; nowhere to get them.  PM-DOS DERIVES class, action and locus from the
; code rather than storing them alongside it, which is why there is a
; table here at all and why win_sdasync has to call into it rather than
; copy three variables.  CH is the locus as the failure writes it
; (err_live); 59h and the SDA say call_loc, which later calls move.
;=====================================================================
err_classify:
        push    esi
        mov     esi,OFFSET err_xlat
ec_scan:
        movzx   ecx,byte ptr [esi]
        or      ecx,ecx
        jz      ec_unknown              ; end of table
        cmp     cx,ax
        je      ec_have
        add     esi,4
        jmp     short ec_scan
ec_unknown:
        mov     esi,OFFSET err_unknown
        or      ax,ax                   ; 0, no error: class and action 0,
        jnz     ec_have                 ; at the call's locus, as Windows
        mov     esi,OFFSET err_none     ; for Workgroups' redirector leaves
ec_have:                                ; it (NETFS.INC net_rw)
        mov     bh,[esi+1]              ; class
        mov     bl,[esi+2]              ; action
        mov     ch,[esi+3]              ; locus
        cmp     ch,0FFh                 ; the device's: the critical error's
        jne     ec_call                 ; (crit_raise)
        mov     ch,byte ptr [crit_loc]
ec_call:
        ; 5 IS AT THE CALL'S LOCUS, as MS-DOS 6.22 says it (LOC5.TXT,
        ; measured 2026-12-20): 2 from a call that walked a path on a
        ; disk - an open, a create, a delete, a rename, MD, RD, an FCB's
        ; file, EXEC - and 1 from a device's name, a handle refused a
        ; read or a write, and 4301h's bits.  It is the locus MS-DOS
        ; keeps as it goes: each call but 0-0Ch and 59h starts it at 1
        ; (loc_begin), resolve_core makes it 2, a device's name 1 again
        ; (dp_dev), a file's read 2 (file_read), a device's read or write
        ; 4 (fn3F, fn40) and 4400h 2 or 4 (f44_get), each where DOS4SRC
        ; sets it, and dos\ms_table.asm leaves 5's to the call.  So a 59h
        ; asked after another call says that call's: 1 after a 30h, 2
        ; after a 4300h, 4 after a write to NUL, as 6.22 does.  A FILE'S
        ; WRITE, which DOS4SRC's LOCAL_WRITE makes 2, 6.22 leaves 1
        ; without SHARE and makes 2 with it (share_iochk).  It said 1
        ; until then.
        cmp     ch,LOC_CALL
        jne     ec_loc
        mov     ch,byte ptr [call_loc]
ec_loc:
        ; THE 2 OF A CLOSE WHOSE ENTRY WAS GONE IS AT THE CALL'S LOCUS
        ; TOO (err_onnet ERRAT_CALL, sc_body): 2 right after it, as the
        ; close leaves it, and a later call's after that, as 6.22 (LOC5.TXT
        ; item 4).
        cmp     byte ptr [err_onnet],ERRAT_CALL
        jne     ec_net
        mov     ch,byte ptr [call_loc]
        jmp     short ec_f24
ec_net:
        ; AN ERROR ON A SHARE IS AT LOCUS 2, "block device", whatever its
        ; code: what MS-DOS 6.22 says under Windows for Workgroups 3.11's
        ; redirector for 1, 2, 3, 5, 18, 54 and 80 (measured, KERN3.TXT,
        ; whose write in front of 59h may have moved these too: LOC5.TXT
        ; measured no share).  i21_failn and i21_failx
        ; set the flag, i21_fail and fcb_fail clear it; every caller asks
        ; about last_err.  BUT A SHARING VIOLATION ON A SHARE IS AT 3, the
        ; network's, refused or asked about: that redirector, measured
        ; (SHR.TXT, 2026-12-13).  And err_onnet 2 is at 3 whatever the
        ; code: an FCB's 11h, 12h, 13h, 16h or 17h on a share, measured
        ; under that redirector (FCB.INC fcb_fail, FCB.TXT).
        cmp     byte ptr [err_onnet],0
        je      ec_f24
        mov     ch,3
        cmp     byte ptr [err_onnet],2
        je      ec_f24
        cmp     ax,ERR_SHARING
        je      ec_f24
        cmp     ax,ERR_LOCKVIOL         ; LCK: and a lock's, refused or asked
        je      ec_f24                  ; about (LCK.TXT)
        mov     ch,2
ec_f24:
        ; 83, "FAIL ON INT 24h", HAS THE CLASS, ACTION AND LOCUS OF THE
        ; CRITICAL ERROR THAT WAS FAILED: unknown, abort and unknown for a
        ; disk's or a printer's, hardware, abort and block device for the
        ; network's "not ready" (MS-DOS 6.22, measured: 13/4/1 after a
        ; write-protected diskette and a dead printer, 5/4/2 after a
        ; listing that broke off under Microsoft's redirector), and the
        ; sharing violation's own, 0Ah/2/3, for a share's sharing question
        ; (SHR.TXT).  crit_raise, net_crit and net_share say which.
        cmp     ax,ERR_FAIL24
        jne     ec_out
        mov     bh,byte ptr [crit_f59]
        mov     ch,byte ptr [crit_f59+1]
        mov     bl,byte ptr [crit_f59+2]
ec_out:
        pop     esi
        ret

;--- code, class, action, locus.  A zero code ends it -----------------
; Classes:  01 out of resource  02 temporary  03 authorization
;           04 internal  05 hardware  06 system  07 application
;           08 not found  09 bad format  0A locked  0B media
;           0C already exists  0D unknown
; Actions:  01 retry  02 delayed retry  03 re-enter input
;           04 abort after cleanup  05 immediate abort  06 ignore
;           07 retry after user intervention
; Locus:    01 unknown  02 block device  03 network  04 serial  05 memory
;
; THE ROWS MARKED "m" ARE MS-DOS 6.22'S ANSWERS, MEASURED (2026-12-08,
; KERN3\src\K3P.C, each code made to happen and 59h asked): its classes
; and actions are DOS4SRC dos\ms_table.asm's.  Until then 5 and 80 said
; action 4, 1 and 9 action 5, 17 class 7, and 12 and 18 were not in the
; table at all (13/5/1).  54 is what Microsoft's redirector leaves for a
; server that is gone (Windows for Workgroups 3.11, NET3.TXT).  The rows
; not marked were not measured and are as they were.
;
; THE LOCI ARE NOT ALL 6.22'S.  KERN3 read 1 for every code and they
; were all made 1 (2, 3, 15 and 80 had said 2, 8 and 9 said 5), but its
; program wrote a line between the call and 59h, and on 6.22 with no
; SHARE that write leaves the locus 1.  Asked with nothing between them
; (LOC5.TXT, 2026-12-20), 6.22 says the table's: 2 for 2, 3, 15, 16, 18
; and 80, 1 for 4, 6 and 12, 5 for 8 and 9, and the call's for 5
; (LOC_CALL, err_classify).  5's row was moved first (LOC5.TXT item 2),
; then 2, 3, 15, 16, 18 and 80 (item 8), then 8 and 9 at 5 and 17 at 2,
; DOS4SRC's too, with 82's row (LOC6.TXT A6 and 16 A3: 48h of FFFFh,
; 49h of no block, 56h from C: to D:, 3Ch in a full root).
;
; THE LOCUS A ROW GIVES IS WRITTEN AT THE FAILURE, NOT READ AT 59h:
; MS-DOS writes it into EXTERR_LOCUS as the call fails (DOS4SRC
; dos\ms_code.asm, CAL_LK, for a handle call and an FCB call alike) and
; each later call moves that byte as it goes - 2 at 1 after a 30h, at 4
; after a write to NUL (LOC5.TXT 2.11).  err_live writes the locus into
; call_loc, and fn59 reads call_loc.
err_xlat:
        db  ERR_FUNC,      07h, 04h, 01h   ; m
        db  ERR_NOFILE,    08h, 03h, 02h   ; m
        db  ERR_NOPATH,    08h, 03h, 02h   ; m
        db  ERR_NOHANDLES, 01h, 04h, 01h   ; m
        db  ERR_ACCESS,    03h, 03h, LOC_CALL ; m
        db  ERR_BADHANDLE, 07h, 04h, 01h   ; m
        db  ERR_BADMCB,    04h, 05h, 05h
        db  ERR_NOMEM,     01h, 04h, 05h   ; m
        db  ERR_BADBLOCK,  07h, 04h, 05h   ; m
        db  ERR_EXEFMT,    09h, 04h, 01h
        db  ERR_BADACCESS, 07h, 04h, 01h   ; m
        db  ERR_BADDRIVE,  08h, 03h, 02h   ; m
        db  ERR_CURDIR,    03h, 03h, 02h   ; m
        db  ERR_NOTSAME,   0Dh, 03h, 02h   ; m
        db  ERR_NOMORE,    08h, 03h, 02h   ; m
        ; 13, "invalid data": bad format, abort, unknown, as DOS4SRC
        ; dos\ms_table.asm has it and 6.22's 4401h with DH not 0 says
        ; (CLK54.TXT 2.2).  The unknown row's 0Dh/05h until 2026-12-21.
        db  ERR_BADDATA,   09h, 04h, 01h   ; m
        ; THE CRITICAL ERRORS' CODES, 19 and up (INT 24h's code plus 19,
        ; crit_raise): DOS4SRC dos\mstable.asm's ERR_TABLE_24, which is
        ; what MS-DOS 6.22 answers where measured (KERN3\src\K3E.ASM and
        ; K3G.ASM, 2026-12-09, marked m).  A locus of FFh is the table's
        ; "the device's": 2 for a disk, 4 for a character device
        ; (crit_loc) - 6.22 says 2 and 4 there.  The rows from the table's
        ; "disk" are FFh too: they are raised on disks only, and 6.22's
        ; 19 said 2.  22's row was 07h/05h until 2026-12-09.
        db  ERR_WRPROT,    0Bh, 07h, 0FFh  ; m
        db  20,            04h, 05h, 01h
        db  ERR_NOTRDY,    05h, 07h, 0FFh
        db  ERR_BADFUNC,   04h, 05h, 01h   ; m (class and action)
        db  23,            0Bh, 04h, 0FFh
        db  ERR_BADLEN,    04h, 05h, 01h
        db  25,            05h, 01h, 0FFh
        db  ERR_NOTDOS,    0Bh, 07h, 0FFh
        db  27,            0Bh, 04h, 0FFh
        db  28,            02h, 07h, 04h
        db  ERR_WRFAULT,   05h, 04h, 0FFh  ; m
        db  30,            05h, 04h, 0FFh
        db  ERR_GENERAL,   0Dh, 04h, 0FFh  ; m
        db  ERR_SHARING,   0Ah, 02h, 02h   ; m (SHR.TXT: a disk's, and
        db  ERR_LOCKVIOL,  0Ah, 02h, 02h   ; m  refused with no question)
        db  34,            0Bh, 07h, 0FFh
        db  35,            07h, 04h, 01h
        db  ERR_SHAREBUF,  01h, 04h, 05h
        db  ERR_NETBUSY,   02h, 02h, 02h   ; m (the redirector's)
        db  ERR_EXISTS,    0Ch, 03h, 02h   ; m
        db  ERR_CANTMAKE,  01h, 04h, 02h   ; m (f3C_cant)
        db  ERR_FAIL24,    0Dh, 04h, 01h   ; m (and see ec_have)
        db  ERR_DISKFULL,  01h, 04h, 02h
        db  0
err_unknown:
        db  0,             0Dh, 05h, 01h
err_none:
        db  0,             00h, 00h, LOC_CALL

;=====================================================================
; err_narrow - AX = an error code, BL = the INT 21h function it is the
;              answer to.  -> AX = the code that call may give: itself
;              when it is one of the call's own, the call's last one
;              when it is not, and itself for a call with no list.
;              Everything else preserved.
;
; MS-DOS ANSWERS EVERY CALL WITH ONE OF THAT CALL'S OWN CODES and keeps
; the real one for 59h: its table of the codes each call may give, and
; the rule that the last one stands in for any other, are DOS4SRC
; dos\ms_table.asm's (I21_MAP_E_TAB).  Measured on MS-DOS 6.22 under
; Windows for Workgroups 3.11's redirector with the server gone
; (NET3.TXT, and KERN3\wfw\PROBE2.C for the calls NET3 did not ask):
; the redirector says 54, and 3Dh and 4300h answer 5, 4Eh 18, with 59h
; saying 54 after each.  PM-DOS's own file code answers each call in
; MS-DOS's codes already, call by call; this is for a redirector's
; answers (NETFS.INC, net_fail), which went to the caller as they came.
;=====================================================================
err_narrow:
        push    ecx
        push    esi
        mov     esi,OFFSET err_calls
ern_call:
        movzx   ecx,byte ptr [esi+1]    ; how many codes this call has
        cmp     byte ptr [esi],0FFh
        je      ern_out                 ; no list: as it came
        cmp     [esi],bl
        je      ern_codes
        lea     esi,[esi+ecx+2]
        jmp     short ern_call
ern_codes:
        add     esi,2
        or      ah,ah
        jz      ern_code
        add     esi,ecx                 ; a code over 255 is nobody's own
        jmp     short ern_last
ern_code:
        cmp     al,[esi]
        je      ern_out                 ; one of the call's own
        inc     esi
        loop    ern_code
ern_last:
        movzx   eax,byte ptr [esi-1]    ; the last stands in
ern_out:
        pop     esi
        pop     ecx
        ret

;--- the function, how many codes, the codes; the last is the stand-in.
;--- 0FFh ends it.
err_calls:
        db  39h, 3, ERR_NOPATH, ERR_NOFILE, ERR_ACCESS
        db  3Ah, 4, ERR_CURDIR, ERR_NOPATH, ERR_NOFILE, ERR_ACCESS
        db  3Bh, 2, ERR_NOFILE, ERR_NOPATH
        db  3Ch, 4, ERR_NOPATH, ERR_NOFILE, ERR_NOHANDLES, ERR_ACCESS
        db  3Dh, 6, ERR_NOPATH, ERR_NOFILE, ERR_BADACCESS, ERR_NOHANDLES
        db          ERR_NOTDOS, ERR_ACCESS
        db  3Eh, 1, ERR_BADHANDLE
        db  3Fh, 2, ERR_BADHANDLE, ERR_ACCESS
        db  40h, 2, ERR_BADHANDLE, ERR_ACCESS
        db  41h, 3, ERR_NOPATH, ERR_NOFILE, ERR_ACCESS
        db  43h, 4, ERR_NOPATH, ERR_NOFILE, ERR_FUNC, ERR_ACCESS
        db  4Eh, 3, ERR_NOPATH, ERR_NOFILE, ERR_NOMORE
        db  4Fh, 1, ERR_NOMORE
        db  56h, 5, ERR_NOTSAME, ERR_NOPATH, ERR_NOFILE, ERR_CURDIR
        db          ERR_ACCESS
        db  5Ah, 4, ERR_NOPATH, ERR_NOFILE, ERR_NOHANDLES, ERR_ACCESS
        db  5Bh, 5, ERR_EXISTS, ERR_NOPATH, ERR_NOFILE, ERR_NOHANDLES
        db          ERR_ACCESS
        db  6Ch, 10, ERR_NOPATH, ERR_NOFILE, ERR_BADACCESS, ERR_NOHANDLES
        db          ERR_EXISTS, ERR_NOMEM, ERR_NOTDOS, ERR_BADDATA
        db          ERR_FUNC, ERR_ACCESS
        db  0FFh, 0

;=====================================================================
; 58h - memory allocation strategy and the UMB link state.
;
;   AL=00h  get strategy      -> AX
;   AL=01h  set strategy from BL
;   AL=02h  get UMB link state -> AL
;   AL=03h  set UMB link state from BL
;
; ALL FOUR OF THESE ARE REAL NOW, and until v0.38 two of them were
; polite fictions.  The high-memory bits of the strategy were accepted
; and dropped on the floor, and the link state was always 0 and
; refused to become 1 - which was the honest answer on a machine with
; no upper memory blocks and stops being one the moment DOS=UMB builds
; some.  LOADHIGH and DEVICEHIGH are these four calls and nothing
; else, so a kernel that lies here has no way to be asked properly.
;
; The strategy byte is kept whole rather than masked down to the fit,
; because lm_alloc wants the region bits and arena_alloc wants the fit
; bits and they are the same byte.  40h is "upper first", 80h is
; "upper only", and 0 through 2 select first, best and last fit within
; whichever region is being looked at.
;=====================================================================
fn58:
        mov     al,[ebp+F_EAX]
        or      al,al
        jz      f58_getstrat
        cmp     al,1
        je      f58_setstrat
        cmp     al,2
        je      f58_getumb
        cmp     al,3
        je      f58_setumb
        jmp     i21_unsup

f58_getstrat:
        mov     eax,[alloc_strat]
        mov     [ebp+F_EAX],ax
        jmp     i21_ok
f58_setstrat:
        movzx   eax,byte ptr [ebp+F_EBX]
        mov     edx,eax
        and     edx,3                   ; the fit has to be one of three
        cmp     edx,3
        je      f58_bad
        mov     edx,eax
        and     edx,NOT 0C3h            ; and nothing else may be set
        jnz     f58_bad
        mov     [alloc_strat],eax
        jmp     i21_ok
f58_getumb:
        mov     eax,[umb_linked]
        mov     word ptr [ebp+F_EAX],ax
        jmp     i21_ok
f58_setumb:
        mov     al,[ebp+F_EBX]
        or      al,al
        jnz     f58_dolink
        call    umb_unlink
        jc      f58_bad
        jmp     i21_ok
f58_dolink:
        cmp     al,1
        jne     f58_bad
        call    umb_link
        jc      f58_bad                 ; there are none, or the chain does
        jmp     i21_ok                  ; not lead to where they would be
f58_bad:
        jmp     i21_unsup

;---------------------------------------------------------------------
; The 52h information block.  The dword BELOW the label is the one
; field whose position is a contract - see fn52.
;---------------------------------------------------------------------
            dd  ARENA_BASE              ; [dos_lol-4] = first arena header
dos_lol:
            dd  OFFSET sft_tbl          ; +00  the handle table
            dd  FILES_TOP               ; +04  FILES= (it has STD_EXTRA more)
            dd  OFFSET arena_top        ; +08  -> top of the arena
            dd  OFFSET cur_psp          ; +0C  -> the current PSP
            dd  PMDOS_MINOR * 256 + PMDOS_MAJOR    ; +10  the TRUE version

;=====================================================================
; 56h - rename / move.  EDX -> old path, EDI -> new path.  The entry
;       moves between directories when the paths call for it.
;
; THE ANSWERS ARE MS-DOS 6.22'S (DOS4SRC dos\rename.asm and $RENAME, and
; the real thing run beside this): a directory on the way to EITHER name
; that is not there, or is a file, 3; a wildcard or a trailing "\" in
; either, 3; the old name not there, 2; the new name taken - by a file,
; a directory or the very same entry - 5; a directory that is where its
; drive stands, 16.  This said 2 for a bad path in front of the OLD
; name, 5 for wildcards, 80 for a name that was taken, and renamed a
; directory out from under the current directory, which left that a
; path to nowhere.
;
; A DIRECTORY ON THE WAY TO THE CURRENT ONE may be renamed, as in DOS,
; and the current directory is then named again with the new name in
; it (f56_cwdnew).  MS-DOS leaves the old text in its CDS and goes on
; finding relative names from the cluster beside it; this keeps the
; current directory as names and walks them from the root, so the old
; name made every relative name "path not found" until the next CD.
;=====================================================================
fn56:
        ; "" AT EITHER END IS 3, as $RENAME answers it (TransPath refuses
        ; it); and on a share a wildcard in either is 3 before the server
        ; is asked, $RENAME's cMeta test - the driver cannot refuse one,
        ; an FCB rename sends it them (DOS4SRC dos\file.asm).
        mov     esi,[ebp+F_EDI]
        cmp     byte ptr [esi],0
        je      f56_nopath
        mov     esi,[ebp+F_EDX]
        cmp     byte ptr [esi],0
        je      f56_nopath

        ; Neither end may be a device.  The source because there is
        ; nothing there to move, and the destination because a rename
        ; is the other way to get a reserved name onto a disk.  On a
        ; share as well (5): "REN K:\X.TXT NUL" was 17 until 2026-12-01.
        mov     esi,[ebp+F_EDX]
        call    dev_deny
        jnc     i21_fail
        mov     esi,[ebp+F_EDI]
        call    dev_deny
        jnc     i21_fail
        mov     esi,[ebp+F_EDX]
        call    net_drive_num           ; a rename on a net drive -> the redirector
        jnc     f56_net
        mov     dword ptr [ren_cwdup],0

        ; resolve the old path and copy its whole entry aside
        mov     esi,[ebp+F_EDX]
        call    resolve_parent
        jc      f56_nopath
        call    rp_plain                ; one name, and no wildcard in it
        jc      f56_nopath

        call    fat_srchname
        jc      f56_nofile
        test    byte ptr [esi+DE_ATTR],ATTR_DIR
        jz      f56_notcwd
        push    eax                     ; a directory the drive stands in
        call    de_getclus              ; keeps its name, as RD keeps it
        cmp     eax,[cwd_clus]
        pop     eax
        je      f56_curdir
        call    f56_above               ; or one on the way to it?
f56_notcwd:
        ; NOT A FILE A PROGRAM HAS OPEN, with SHARE on - before the new
        ; name is looked at, as REN_DEL_Check comes in $RENAME (DOS4SRC
        ; dos\rename.asm).  The caller's own compatibility-mode opens
        ; are closed instead, and the whole call starts again.
        call    share_busy
        jc      f56_share
        or      al,al
        jnz     fn56
        call    xv_hold                 ; exFAT: what the 32 bytes cannot carry

        ; THE SLOTS THE OLD NAME HOLDS: its long-name chain when it has
        ; one, and the entry after it.  REMEMBERED, NOT ERASED.  This
        ; used to lfn_tomb the chain right here, before the new name
        ; had even been looked at - so a rename that then failed,
        ; because the new name was taken or its directory did not exist
        ; or it was on another drive, had already stripped the file of
        ; its long name.  Nothing is written now until everything that
        ; can refuse has refused or not.
        mov     byte ptr [ren_keep],0
        mov     [ren_first],ebx
        mov     al,[lfn_ok]
        mov     [ren_haslfn],al
        or      al,al
        jz      f56_nochain
        mov     eax,[lfn_first]
        mov     [ren_first],eax
f56_nochain:
        push    esi
        mov     edi,OFFSET ren_entry    ; the 32 bytes, verbatim
        mov     ecx,32
        rep     movsb
        pop     esi
        call    ctx_save                ; where the old entry lives
        mov     [mk_par_isroot],al
        mov     [mk_par_start],edx
        mov     [mk_slot],ebx
        ; WHICH VOLUME, AND cur_vol IS THE ONE THAT MEANS THAT.  This
        ; read fat_drive, and fat_drive is the PHYSICAL drive - so two
        ; partitions on ONE DISK compared EQUAL and a rename between
        ; them was allowed.  What it then did is worse
        ; than refusing: the entry was copied into the target volume's
        ; directory carrying the source's START CLUSTER, which is a
        ; cluster number in the SOURCE's FAT and means something else
        ; entirely in the target's, and the tombstone below went to
        ; whichever volume happened to be loaded by then - the target -
        ; so the original was left in place and a slot in the target
        ; was erased instead.  A file that read as zeroes, a source
        ; that would not go away, and a deleted entry on a volume
        ; nobody had touched.  Nothing reached it before MOVE.COM: COPY
        ; does not call 56h and REN takes no drive on its second
        ; argument, so the only way to ask was a program that builds
        ; both paths itself.
        mov     al,[cur_vol]
        mov     [ren_drv],al

        ; resolve the new path; its parent may be a different dir
        ; (but must be the same volume - a rename never copies data)
        mov     esi,[ebp+F_EDI]
        call    resolve_parent
        jc      f56_nopath
        mov     al,[cur_vol]
        cmp     al,[ren_drv]
        jne     f56_notsame
        call    rp_newname              ; one name, no wildcard, and none of
        jc      f56_badnew              ; " : < > | or a control character,
                                        ; nor + , ; = [ ] from a DOS program

        call    fat_srchname
        jnc     f56_taken

        ; SAME DIRECTORY: RENAME IN PLACE, the way DOS does it.  DOS's
        ; own rename (SIMPLE_RENAME in rename.asm) writes the eleven
        ; new bytes over the old ones when source and destination
        ; share a directory; this wrote a new entry in the first free
        ; slot and erased the old one, so a renamed file jumped to
        ; wherever the hole was and DIR listed it somewhere else.
        call    ctx_save
        cmp     al,[mk_par_isroot]
        jne     f56_other
        cmp     edx,[mk_par_start]
        je      f56_here
f56_other:
        ; moving a directory would orphan its ".." - rename in place only
        test    byte ptr [ren_entry+DE_ATTR],ATTR_DIR
        jnz     f56_deny
        jmp     f56_move

f56_taken:
        ; THE NEW NAME IS TAKEN - BY THIS FILE?  A long name matches
        ; without regard to case, so "Read Me.txt" to "READ ME.TXT"
        ; finds the very entry being renamed.  That is a change of
        ; case, which a long-name DOS allows; the 8.3 alias stays what
        ; it was and only the long name is written again.  Every other
        ; hit is another file, and so is an 8.3 name renamed to itself,
        ; which DOS refuses.
        cmp     byte ptr [rp_flong],0
        je      f56_exists
        cmp     ebx,[mk_slot]
        jne     f56_exists
        call    ctx_save
        cmp     al,[mk_par_isroot]
        jne     f56_exists
        cmp     edx,[mk_par_start]
        jne     f56_exists
        mov     esi,OFFSET ren_entry
        mov     edi,OFFSET name_buf
        mov     ecx,11
        rep     movsb
        mov     byte ptr [ren_keep],1

f56_here:
        ; exFAT: THE SET IS REWRITTEN WITH ITS NEW NAME, where it is if it
        ; fits and elsewhere in the directory if not - xv_modset decides,
        ; and there is no chain of fragments to count slots in
        cmp     byte ptr [vol_fs],FS_EXFAT
        jne     f56_fathere
        mov     ebx,[mk_slot]
        call    dir_seek
        jc      f56_deny
        cmp     byte ptr [rp_flong],0
        je      f56_setname             ; an 8.3 name: the entry carries it
        push    esi
        mov     esi,[rp_fptr]
        mov     ecx,[rp_flen]
        call    xv_pendname
        pop     esi
        jc      f56_deny
        jmp     f56_setname
f56_fathere:
        cmp     byte ptr [rp_flong],0
        jne     f56_hlong
        ; a short new name: the eleven bytes, in the slot it already has
        call    f56_tomb
        mov     ebx,[mk_slot]
        call    dir_seek
        jc      f56_deny
        jmp     f56_setname

f56_hlong:
        ; a long one stays put only if its chain fits in the slots the
        ; old name held.  Longer than that, it moves like any other.
        mov     eax,[rp_flen]           ; slots = ceil(len / 13) + 1
        add     eax,12
        xor     edx,edx
        mov     ecx,13
        div     ecx
        inc     eax
        mov     [ren_need],eax
        mov     ecx,[mk_slot]
        sub     ecx,[ren_first]
        inc     ecx
        cmp     eax,ecx
        ja      f56_move
        cmp     byte ptr [ren_keep],0
        jne     f56_hl2
        mov     esi,[rp_fptr]
        mov     ecx,[rp_flen]
        call    lfn_alias               ; -> name_buf
        jc      f56_deny
f56_hl2:
        call    f56_tomb
        mov     ebx,[mk_slot]           ; the run ENDS at the entry
        sub     ebx,[ren_need]
        inc     ebx
        mov     esi,[rp_fptr]
        mov     ecx,[rp_flen]
        call    lfn_storeat             ; -> EBX = mk_slot, ESI -> it
        jc      f56_deny
f56_setname:
        mov     edi,esi
        mov     esi,OFFSET name_buf
        mov     ecx,11
        rep     movsb
        call    fat_dirupdate
        jc      f56_deny
        jmp     f56_done

f56_move:
        call    dir_newslot             ; a long name gets its ~N alias and a chain
        jc      f56_deny
f56_fill:
        push    esi
        mov     edi,esi
        mov     esi,OFFSET ren_entry    ; entry data, then the new name
        mov     ecx,32
        rep     movsb
        pop     esi
        push    esi
        mov     edi,esi
        mov     esi,OFFSET name_buf
        mov     ecx,11
        rep     movsb
        pop     esi
        call    fat_dirupdate
        jc      f56_deny

        ; tombstone the original, its long name first
        mov     al,[mk_par_isroot]
        mov     edx,[mk_par_start]
        call    ctx_restore
        call    f56_tomb
        mov     ebx,[mk_slot]
        call    dir_seek
        jc      f56_deny
        mov     byte ptr [esi],0E5h
        call    fat_dirupdate
        jc      f56_deny
f56_done:
        call    fat_flush               ; a dir may have grown a cluster
        jc      f56_deny
        cmp     dword ptr [ren_cwdup],0
        je      f56_ok
        call    f56_cwdnew
f56_ok:
        jmp     i21_ok

; f56_tomb - erase the old name's long-name chain, if it had one.  The
;            context must be the old name's directory.  lfn_tomb works
;            from what the last fat_search left, and lfn_alias has run
;            searches since, so the chain is put back from ren_first.
f56_tomb:
        cmp     byte ptr [ren_haslfn],0
        je      f56_tret
        push    ebx
        mov     eax,[ren_first]
        mov     [lfn_first],eax
        mov     byte ptr [lfn_ok],1
        mov     ebx,[mk_slot]
        call    lfn_tomb
        pop     ebx
f56_tret:
        ret

; f56_above - ESI -> the old entry, a directory, just found by
;             fat_srchname: is it one of the directories on the way to
;             the current directory?  The first rp_cnt - 1 components of
;             rp_names lead to its parent - walked, so each is the
;             entry's own 8.3 name, which is what cwd_names holds - and
;             its own name is the next.  [ren_cwdup] = which component
;             of cwd_names it is, plus 1; left 0 if none.  Registers
;             kept.
f56_above:
        pushad
        mov     edx,[rp_cnt]
        or      edx,edx
        jz      fab_out
        cmp     edx,[cwd_cnt]           ; as deep as the current directory
        jae     fab_out                 ; or deeper: not above it
        dec     edx                     ; EDX = the directory's component
        mov     ebx,esi
        mov     ecx,edx
        imul    ecx,11
        jecxz   fab_own                 ; in the root: no parents to match
        mov     esi,OFFSET rp_names
        mov     edi,OFFSET cwd_names
        repe    cmpsb
        jne     fab_out
fab_own:
        mov     esi,ebx                 ; DE_NAME is the entry's first 11
        mov     edi,edx
        imul    edi,11
        add     edi,OFFSET cwd_names
        mov     ecx,11
        repe    cmpsb
        jne     fab_out
        inc     edx
        mov     [ren_cwdup],edx
fab_out:
        popad
        ret

; f56_cwdnew - the directory renamed was component [ren_cwdup] - 1 of
;             the current directory: the current directory is walked
;             again from the root with the name the entry has now in its
;             place - name_buf, and the new name's own text when its 8.3
;             spelling lost something, as resolve_parent left them - and
;             installed if the walk ends where the current directory is
;             and its text still fits the 64 bytes 47h promises
;             (cwd_install).  If not, the current directory is left
;             naming the old name, as it did before.  The walk makes
;             every component the entry's own 8.3 name, an exFAT one's
;             included.  Called after the rename is on the disk; the
;             directory context is not kept.  Registers kept.
f56_cwdnew:
        pushad
        mov     ecx,[cwd_cnt]
        cmp     ecx,MAX_DEPTH
        ja      fcn_out
        mov     [rp_cnt],ecx
        imul    ecx,11
        mov     esi,OFFSET cwd_names
        mov     edi,OFFSET rp_names
        rep     movsb
        mov     edx,[ren_cwdup]
        dec     edx
        cmp     edx,[rp_cnt]
        jae     fcn_out
        mov     edi,edx
        imul    edi,11
        add     edi,OFFSET rp_names
        mov     esi,OFFSET name_buf
        mov     ecx,11
        rep     movsb
        xor     eax,eax                 ; no long text but the new name's
        mov     edi,OFFSET rp_lflag
        mov     ecx,MAX_DEPTH
        rep     stosb
        mov     al,[rp_flong]
        mov     [rp_lflag+edx],al
        mov     eax,[rp_fptr]
        mov     [rp_lptr+edx*4],eax
        mov     eax,[rp_flen]
        mov     [rp_llen+edx*4],eax
        mov     ecx,[rp_cnt]
        call    walk_to
        jc      fcn_out
        call    ctx_save                ; the very directory?
        or      al,al
        jnz     fcn_out                 ; (the root cannot be the end)
        cmp     edx,[cwd_clus]
        jne     fcn_out
        mov     eax,edx
        call    cwd_install             ; CF: too long - left as it was
fcn_out:
        popad
        ret

f56_nofile:
        jmp     i21_enofile
; A NEW NAME THAT CANNOT BE MADE: a wildcard in it, or one of " : < > |
; or a control character, or + , ; = [ ] from a DOS program (rp_newname).
; 3 to 56h, as MS-DOS 6.22 answers it; 2 to 7156h, as Windows 98 answers
; it - each measured 2026-12-06 for every one of those characters, in a
; long name and an 8.3 one.  A new name that ends in "\" is 3 to both.
f56_badnew:
        cmp     byte ptr [rp_noname],0
        jne     f56_nopath
        cmp     byte ptr [ebp+F_EAX+1],71h
        je      f56_nofile
f56_nopath:
        jmp     i21_enopath
f56_exists:
        jmp     i21_eaccess
f56_share:                              ; open elsewhere, and INT 24h said
        mov     dx,ERR_ACCESS           ; Fail: 5 and 59h 83, as 6.22 with
        jmp     i21_failcr              ; SHARE answers (AX = 32)
f56_net:                                ; AL = the old name's net drive
        call    net_wild
        jc      f56_nopath
        mov     esi,[ebp+F_EDI]
        call    net_wild
        jc      f56_nopath
        jmp     net_rename
f56_curdir:
        mov     ax,ERR_CURDIR
        jmp     i21_fail
f56_notsame:
        mov     ax,ERR_NOTSAME
        jmp     i21_fail
f56_deny:
        mov     ax,ERR_ACCESS
        mov     dx,ERR_NOPATH           ; a refused write: 3, as MS-DOS 6.22
        jmp     i21_failcr              ; answers it (i21_failcr)

ren_entry   db  32 dup(0)
ren_first   dd  0                       ; first slot the old name holds
ren_need    dd  0                       ; slots the new name takes
ren_drv     db  0                       ; the LOGICAL drive - cur_vol,
                                        ; not fat_drive; see fn56
ren_haslfn  db  0                       ; the old name had a chain
ren_keep    db  0                       ; a change of case: keep the alias
            db  0
ren_cwdup   dd  0                       ; on the way to the current
                                        ; directory: its component + 1

;=====================================================================
; 4Bh - EXEC.  AL = 0, EDX -> path of a program, EBX -> a parameter
;       block: dd environment (a FLAT pointer to back-to-back ASCIIZ
;       "NAME=value" strings ended by an empty one, 0 for none),
;       dd command tail (DOS format: length byte, text, 0Dh; 0 = none).
;
; TWO KINDS OF PROGRAM COME THROUGH HERE, AND THE FILE DECIDES WHICH.
; A D32 image is loaded into the transient slot and run flat, 32-bit,
; the way everything in PM-DOS has been run so far.  Anything else is
; a 16-bit DOS program, and goes to the VDM: conventional memory, a
; real-mode PSP, and V86 mode, with its INT 21h calls served by the
; very handlers this file is made of.  The caller does not know or
; care which - COMMAND.COM asks for HELLO.COM the same way either way,
; which is the whole point of putting the fork here rather than in the
; shell.  The extension decides nothing; the signature does.
;
; When the program terminates, control returns here and this call
; comes back with its exit code available through 4Dh.
;
; A D32 program may EXEC a program, EXEC_MAX deep.  Each one gets a
; slot of its own out of the arena, freed by its 4Ch - see the nesting
; note at the top.  A 16-bit program needs none of that: its DOS box
; is below 1MB, so nothing above it is disturbed.
;=====================================================================
fn4B:
        cmp     byte ptr [ebp+F_EAX],0
        jne     f4B_badfn
        mov     byte ptr [dbx_loading],0        ; an EXEC, not a DBF_LOAD
        call    dbx_mayexec                     ; ...and not from a debugger
        jc      f4B_held                        ; holding a program a level
                                                ; down (DBGAPI.INC)
f4B_body:                                       ; DBF_LOAD comes in here

        ; EVERYTHING WRITTEN SO FAR GOES OUT BEFORE A PROGRAM STARTS.
        ; The lazy write cache commits when a program ends, and a batch
        ; file's own lines - ECHO into a file, MD, COPY - are not
        ; programs: what they wrote waits for the next program to end.
        ; If that program hangs, or waits for a key while the machine
        ; is switched off, it takes them with it.  Committing here
        ; closes that: whatever the caller wrote is on the disk before
        ; anything else gets to run.  For the caller it is the 0Dh it
        ; would have issued itself; COMMAND issues one before every
        ; prompt, and this is the same promise kept between the lines
        ; of a batch file.
        call    dos_commit

        ; Copy the path and the tail out of the caller NOW.  Both are
        ; pointers into the caller's own memory, and for a nested EXEC
        ; that memory is the slot this call is about to load over.
        mov     esi,[ebp+F_EDX]
        mov     edi,OFFSET exec_path
        mov     ecx,EXEC_PATH_MAX - 1
        call    exec_cpz

        mov     edi,OFFSET exec_tail
        mov     byte ptr [edi],0
        mov     byte ptr [edi+1],0Dh
        mov     ebx,[ebp+F_EBX]
        or      ebx,ebx
        jz      f4B_notail
        mov     esi,[ebx+4]
        call    f4B_inner               ; the block is the caller's, and so
        or      esi,esi                 ; is everything it points at
        jz      f4B_notail
        ; A LINE LONGER THAN THE PSP HOLDS keeps its first 126
        ; characters and says 7Fh for its length, which is how Windows
        ; 95 tells a program to read the whole line from CMDLINE in its
        ; environment.  The caller puts CMDLINE there; up to v0.69 the
        ; 7Fh became 7Eh here and the child never knew to look.
        movzx   ecx,byte ptr [esi]
        mov     al,cl
        cmp     ecx,7Eh
        jbe     f4B_tlen
        mov     ecx,7Eh
        mov     al,7Fh
f4B_tlen:
        mov     [edi],al
        inc     edi
        inc     esi
        rep     movsb
        mov     byte ptr [edi],0Dh
f4B_notail:

        ; AND THE ENVIRONMENT, INTO A KERNEL BUFFER, for the same
        ; reason and with a second one on top: a child cannot reach the
        ; block its parent points at even while that parent is intact,
        ; because it is in another slot.  So the environment is COPIED
        ; into the child rather than pointed at - which is exactly what
        ; the VDM already does for a 16-bit guest, and exactly why.
        mov     dword ptr [exec_envlen],0
        mov     ebx,[ebp+F_EBX]
        or      ebx,ebx
        jz      f4B_noenv
        mov     esi,[ebx]               ; parameter block +0
        call    f4B_inner
        or      esi,esi
        jz      f4B_noenv
        call    exec_cpenv
f4B_noenv:

        ; AND THE PROGRAM'S OWN PATH, which DOS 3 and later put after
        ; the environment and every C runtime takes argv[0] from.  Fully
        ; qualified, as the DOS box's (vdm_env): "PROG" typed at the
        ; prompt arrives as C:\SOMEWHERE\PROG.EXE.  See exec_qualify.
        mov     esi,OFFSET exec_path
        mov     edi,OFFSET exec_qpath
        call    exec_qualify

        ; AND WHAT THE CALLER GREW AND HAS SINCE FREED GOES BACK TO THE
        ; ARENA, for the child to have - a DOS program's 4Ah before an
        ; EXEC, done for it.  See slot_trim.
        call    slot_trim

        ; Which kind of program is it?  Ask the file.  A FILE THAT WILL
        ; NOT OPEN IS REFUSED WITH THE OPEN'S OWN ANSWER, as MS-DOS's
        ; EXEC refuses it (OPENCR2, 2026-12-01: a directory on the way
        ; that is not there 3, a directory or the root 5, a name that
        ; ends in "\" 3, no such file 2).  Until then it went down the
        ; D32 path, whose loader said 2 for every one of them.
        mov     edx,OFFSET exec_path
        call    exec_kind
        cmp     eax,EK_NOFILE
        jne     f4B_found
        ; ON A SHARE AS WELL: a server that is gone is the open's 5, and
        ; 59h says that 5, at locus 2 - what MS-DOS 6.22 answers a 4B00h
        ; under Microsoft's redirector (KERN3.TXT, measured).  err_onnet is
        ; the open's (i21_failn / i21_fail set it either way).
        mov     ax,[exec_operr]
        cmp     byte ptr [err_onnet],0
        jne     i21_failn
        jmp     i21_fail
f4B_found:
        cmp     byte ptr [dbx_loading],0        ; a debugger can hold only a
        je      f4B_kindok                      ; D32 program: a DOS box's
        cmp     eax,EK_16BIT                    ; would run to its end in
        je      f4B_notd32                      ; vdm_exec
f4B_kindok:
        cmp     eax,EK_16BIT
        je      f4B_vdm

        cmp     dword ptr [exec_depth],EXEC_MAX
        jae     f4B_deep

        ; a record for the program that is about to start waiting, and
        ; the ring-0 stack moved down past it - see xn_save
        call    xn_save

        ; A SLOT FOR THE CHILD, OF ITS OWN.  The caller stays exactly
        ; where it is - which until v0.62 was not true: every level
        ; below the shell shared one slot, and the caller was copied
        ; out of it into the arena here and back in 4Ch.  See slot_new.
        mov     eax,[exec_depth]
        inc     eax
        call    slot_new
        jc      f4B_noroom              ; no room for one: no EXEC

        ; AND ITS FLOATING-POINT STATE, which the child is about to be
        ; running in.  The child starts with a fresh one (FPSTATE.INC).
        mov     eax,[exec_depth]
        add     eax,FPS_NATIVE
        call    fps_keep

        ; Onto the kernel stack before the slot is written: at depth 1
        ; and beyond the caller's own stack is INSIDE it, and loading
        ; the child would saw through the branch we are sitting on.
        ; Everything needed from here on is in kernel memory.
        mov     esp,KSTACK_TOP
        ; The transient slot, whatever the depth - nesting parks, it
        ; does not relocate - but named by the CHILD'S DEPTH and not by
        ; the constant 1.  r3_useslot keeps the number as r3_depth, and
        ; r3_thunk runs a hooked handler only when the depth it was
        ; hooked at (r3vdep, from exec_depth) is r3_depth.  With a 1
        ; here, every program two or more levels down - anything a
        ; batch file ran under CMD /C - had its INT 23h and INT 24h
        ; handlers ignored: XCOPY's ^C was echoed and then lost, and a
        ; critical error was answered Fail without the program asked.
        mov     eax,[exec_depth]
        inc     eax
        mov     dl,byte ptr [r3_lent]   ; a DPMI client starting it has
        mov     byte ptr [r3_lentx+eax],dl      ; entry 8 as its 0040h,
        call    r3_useslot              ; and has it back at 4Ch (r3_lend40)
        mov     edx,OFFSET exec_path
        call    exec_load
        jc      f4B_loadfail            ; AX holds the code
        mov     esi,OFFSET exec_tail
        call    build_psp
        call    exec_setenv

        inc     dword ptr [exec_depth]
        mov     eax,[next_own]          ; a fresh identity: handles and
        mov     [cur_own],eax           ; memory taken from here on are
        inc     dword ptr [next_own]    ; the child's, not the parent's
        mov     eax,[exec_psp]          ; and its PSP, wherever its slot is
        mov     [cur_psp],eax

        ; THE CHILD RUNS WITH DOS IDLE, and getting this wrong would
        ; make every TSR useless.  This 4Bh never returns - it jumps
        ; into the child - so its own increment is still standing, and
        ; without this the whole of the child's run would look to a
        ; pop-up like a DOS call in progress.  4Ch puts the parent's
        ; depth back before leaving through the front door.
        mov     byte ptr ds:[DOS_INDOS],0

        ; AND NO LDT.  A native program's two selectors are in the GDT
        ; and it has no use for one - but a DPMI client that EXECs it
        ; leaves its own loaded, and every descriptor in that is DPL 3:
        ; the client's flat data segment among them, which the child
        ; could load and write the whole of memory through.  4Ch puts
        ; back whatever was there.
        xor     eax,eax
        lldt    ax

        mov     eax,[exec_entry]
        cmp     byte ptr [dbx_loading],0
        jne     dbx_loaded              ; DBF_LOAD: held, not started
        jmp     r3_start                ; and away, at ring 3

;--- xn_save - EBP = the frame of a call about to wait for another
;--- program to run (4Bh, or a debugger's DBF_GO): the record at
;--- [exec_depth] filled in for it, and r3_esp0 moved down to EBP.
;--- -> EDI = the record.  EAX lost.  4Bh and DBGAPI.INC's dbx_resume;
;--- xn_restore puts it back.  A field added to the record is added
;--- here and there, and nowhere else.
xn_save:
        mov     edi,[exec_depth]
        imul    edi,XN_LEN
        add     edi,OFFSET exec_stk
        mov     [edi+XN_EBP],ebp
        mov     eax,[cur_psp]
        mov     [edi+XN_PSP],eax
        mov     eax,[cur_own]
        mov     [edi+XN_OWN],eax
        mov     eax,[dta_ptr]           ; the child gets its own; this is
        mov     [edi+XN_DTA],eax        ; how the parent gets its back
        movzx   eax,byte ptr ds:[DOS_INDOS]
        mov     [edi+XN_INDOS],eax      ; and its InDOS depth - see 4Bh

        ; THE RING-0 STACK HAS TO DESCEND WITH THE NESTING, and until it
        ; did, every child overwrote the frame its parent was waiting
        ; in.  Programs used to run at ring 0 and the kernel ran their
        ; DOS calls on their own stacks, so a parent's frame lived in
        ; the parent's slot and a child could not reach it.  At ring 3
        ; every program's DOS calls run on ONE kernel stack, and a child
        ; starting at the top of it writes its first INT 21h frame
        ; exactly where its parent's 4Bh frame is sitting.
        ;
        ; The parent's frame base is EBP and the frame is above it, so
        ; the child gets EBP and works downwards.  The parent's own
        ; level goes in the record for 4Ch to put back.
        mov     eax,[r3_esp0]
        mov     [edi+XN_ESP0],eax
        mov     [r3_esp0],ebp

        ; AND WHERE ITS HEAP IS, which the child's load is about to
        ; describe over the top of.  r3h_lo and r3h_hi are one pair of
        ; globals and exec_load sets them for every child, so a parent
        ; came back from its first child with the CHILD'S heap bounds -
        ; offsets from the end of ATTRIB's image, say, applied to the
        ; shell's slot, where 48h walked the shell's own code looking
        ; for block headers, found none, and answered "no memory".
        ; DIR /O then quietly listed unsorted, which is what it does
        ; when it cannot get memory, and nothing looked broken.  Found
        ; when DOSKEY's pool made the shell's FIRST allocation a
        ; permanent one and every one after it failed.
        mov     eax,[r3h_lo]
        mov     [edi+XN_HLO],eax
        mov     eax,[r3h_hi]
        mov     [edi+XN_HHI],eax
        sldt    ax                      ; and whose descriptor table is
        movzx   eax,ax                  ; loaded - see 4Bh's NO LDT
        mov     [edi+XN_LDTR],eax
        ret

;--- xn_restore - EDI = a waiting program's record -> its heap bounds,
;--- PSP, owner, DTA, InDOS depth, ring-0 stack level and LDT back as
;--- xn_save found them.  EAX lost.  4Ch, after its slot and the
;--- ending one's are seen to, and DBGAPI.INC's pause.
xn_restore:
        mov     eax,[edi+XN_HLO]        ; its heap - see 4Bh
        mov     [r3h_lo],eax
        mov     eax,[edi+XN_HHI]
        mov     [r3h_hi],eax
        mov     eax,[edi+XN_PSP]
        mov     [cur_psp],eax
        mov     eax,[edi+XN_OWN]        ; its identity comes back with it
        mov     [cur_own],eax
        mov     eax,[edi+XN_DTA]        ; and its DTA, which the child was
        mov     [dta_ptr],eax           ; free to move
        mov     eax,[edi+XN_INDOS]      ; the depth its own 4Bh was at, so
        mov     byte ptr ds:[DOS_INDOS],al      ; that i21_r0's decrement
                                        ; lands where it should
        mov     eax,[edi+XN_ESP0]       ; and the ring-0 stack level it was
        mov     [r3_esp0],eax           ; making its DOS calls on
        mov     eax,[edi+XN_LDTR]       ; and its LDT, if it had one and
        cmp     dword ptr ds:[dpmi_active],0    ; the client it belongs to
        jne     xnr_ldt                 ; is still there to use it
        xor     eax,eax
xnr_ldt:
        lldt    ax
        ret

;--- the load failed with the child's slot already half written -------
; Put the caller's world back before answering, or a failed EXEC would
; take its caller down with it - and give the child's slot back, since
; there is no child to give it back later.
f4B_loadfail:
        movzx   eax,ax
        mov     [exec_err],eax
        mov     eax,[exec_depth]        ; the caller's slot back under its
        call    r3_useslot              ; feet before it is resumed
        call    r3_lendback             ; (or a DPMI client's 0040h)
        mov     eax,[exec_depth]        ; and its floating-point state in
        call    fps_back                ; the registers
        mov     edi,[exec_depth]
        imul    edi,XN_LEN
        add     edi,OFFSET exec_stk
        mov     eax,[edi+XN_HLO]        ; and its heap, which a load that
        mov     [r3h_lo],eax            ; got as far as r3h_init has laid
        mov     eax,[edi+XN_HHI]        ; out for a child that will not run
        mov     [r3h_hi],eax
        mov     eax,[exec_depth]
        inc     eax
        call    slot_free
f4B_lf_done:
        ; AND ITS RING-0 STACK LEVEL.  r3_esp0 was moved down to this
        ; call's frame so that the child would start below it, and a
        ; child that ran gives it back in 4Ch.  A child that never ran
        ; gives nothing back, so the caller went on with its kernel
        ; stack one INT 21h frame - 64 bytes - lower than before, and
        ; every failed EXEC after that took another 64.  A shell
        ; looking a command up along PATH fails two or three EXECs for
        ; every one it finds, so the stack walked down over the DPMI
        ; client's LDT and into the DPMI ring-0 stack beneath it, and
        ; the machine triple-faulted on whichever exception arrived
        ; there first: RUNTESTS.PS1, at around the hundred-and-fiftieth
        ; program, every time.
        mov     eax,[edi+XN_ESP0]
        mov     [r3_esp0],eax
        mov     esp,[edi+XN_EBP]        ; back onto the caller's stack,
        mov     ebp,esp                 ; whose frame is intact again
        mov     eax,[exec_err]
        ; CALL, not JMP: resetting ESP to the frame threw away the
        ; return address int21_entry's dispatch pushed below it, so
        ; i21_fail's RET has nothing to go back to.  Give it one, then
        ; leave through the front door - the same reason 4Ch does this.
        call    i21_fail
        jmp     i21_return

; AL=1 AND AL=3 ARE A DOS BOX'S, AND ARE REFUSED HERE ON PURPOSE.
; Both went in with v0.42, in vdm_child, where they belong: an overlay
; is loaded into memory the caller already owns at an address the
; caller picks, and "load without executing" hands back a CS:IP for the
; caller to jump to.  Neither sentence can be finished about a D32
; program.  Every image is linked for one absolute offset in its own
; slot, and a slot is the whole of a program's address space - so
; there is no other program's memory to load into, and no way to jump
; to an entry point in a slot that is not yours.  A sixteen-bit guest
; has neither restriction, which is why the same two functions are
; ordinary work over there and impossible here.  A debugger's "load
; and do not start" is 21h/F1h AL=29h, where the kernel does the
; jumping for it (DBGAPI.INC).
f4B_badfn:
        jmp     i21_unsup
f4B_held:
        jmp     i21_eaccess
f4B_notd32:
        mov     ax,ERR_EXEFMT
        jmp     i21_fail
f4B_noroom:
        ; No room for the child's slot - and r3_esp0 has already been
        ; moved for a child that will not exist.  See f4B_lf_done.
        mov     eax,[edi+XN_ESP0]
        mov     [r3_esp0],eax
f4B_deep:
        jmp     i21_enomem

;---------------------------------------------------------------------
; A 16-bit program.  This path RETURNS - which is what makes it so
; much shorter than the one above: the guest runs in conventional
; memory, the caller is untouched in its slot the whole time, and
; when the DOS box is gone there is nothing to put back.
;
; The environment is passed through as the flat pointer it is; the VDM
; makes the guest's own copy below 1MB, because a 16-bit program
; cannot reach the shell's.
;---------------------------------------------------------------------
f4B_vdm:
        xor     edi,edi
        mov     ebx,[ebp+F_EBX]
        or      ebx,ebx
        jz      f4B_vgo
        mov     esi,[ebx]                       ; parameter block +0
        call    f4B_inner                       ; in the caller's terms, and
        mov     edi,esi                         ; the caller may be at ring 3
f4B_vgo:
        mov     edx,OFFSET exec_path
        mov     esi,OFFSET exec_tail
        call    vdm_exec
        call    dl_cppay                ; a font a box's end left owed
        jc      f4B_vfail               ; (vdm_scrtext); flags kept
        mov     al,byte ptr ds:[vdm_exit]       ; 4Dh answers with it
        mov     [exit_code],al
        ; ...and with how it ended, in AH: ^C, an Abort, or resident.
        ; The box keeps it for a DOS parent (vdm_getcode); a 32-bit one
        ; was told only the code, so CMD.EXE could not know that a DOS
        ; program in a batch file was stopped by ^C, and ask whether
        ; the batch job should end.
        mov     al,byte ptr ds:[vdm_extype]
        mov     [exit_type],al
        jmp     i21_ok
f4B_vfail:
        mov     ax,word ptr ds:[vdm_err]
        jmp     i21_fail

;---------------------------------------------------------------------
; exec_kind - EDX -> ASCIIZ path.  EAX = EK_*: whose kind of executable
;             this is, or that there is no file there at all.
;
; A file that will not open is EK_NOFILE, with the open's error in
; exec_operr, and 4Bh gives that back as MS-DOS's EXEC does (until
; 2026-12-01 it went down the D32 path, whose loader said 2 for every
; refusal).  Either way COMMAND trying four extensions in turn does
; not set a DOS box up and tear it down again three times before it
; finds the right one.
;
; The answer is a value and not a flag because the natural test - CMP
; against the signature - sets the carry flag on its own account, and
; a "could not open" answer riding in CF would be forged by any 16-bit
; program whose first four bytes happen to sort low.
;
; It costs one open per EXEC, and it is worth it: trusting the
; extension is how a loader ends up executing an .EXE header.  An MZ
; file costs a seek and a second read on top, to look behind the DOS
; program for an image - see d32_find.
;---------------------------------------------------------------------
; The labels below are ek_none/ek_out, NOT ek_nofile: wasm symbols are
; case-insensitive, so a label spelled like one of these equates is the
; equate, and what it reports is "unexpected colon" on the label.
EK_NOFILE       EQU     0
EK_D32          EQU     1
EK_16BIT        EQU     2
EXEC_SIGLEN     EQU     40h                     ; an MZ header as far as its 3Ch

exec_kind:
        push    ebx
        push    ecx
        push    edx
        mov     eax,3D00h
        call    k21
        mov     [exec_operr],ax         ; its refusal, for 4Bh to give back
        jc      ek_none
        mov     ebx,eax
        call    d32_find
        sbb     edx,edx                         ; -1: no image in this file
        mov     eax,3E00h                       ; EBX is still the handle
        call    k21
        mov     eax,EK_16BIT
        or      edx,edx
        jnz     ek_out
        mov     eax,EK_D32
        jmp     short ek_out
ek_none:
        mov     eax,EK_NOFILE
ek_out:
        pop     edx
        pop     ecx
        pop     ebx
        ret

exec_operr  dw  0                       ; why exec_kind's open failed
            dw  0

;---------------------------------------------------------------------
; d32_find - EBX = an open handle.  Is there a D32 image in the file?
;
;   CF clear: EAX = where it starts - 0 when the file IS the image, or
;             the offset the MS-DOS program in front of it keeps at 3Ch.
;   CF set:   there is none, or the file would not read.
;
; Every register but EAX is kept, and the file is left positioned
; wherever the last read ended: a caller that goes on reading seeks
; first.
;
; AN MZ HEADER IS BELIEVED ABOUT 3Ch ONLY WHEN ITS FIXUP TABLE STARTS AT
; 40h OR LATER, which is the rule NE and PE files are found by.  A DOS
; program linked before anything was put behind one keeps its fixups,
; or its code, where that dword would be.  D32BIND moves the table of a
; stub that has it lower.
;
; This says where the signature is and nothing about what follows it.
; exec_load reads the header, and is the one that refuses a bad one.
;---------------------------------------------------------------------
d32_find:
        push    ebx
        push    ecx
        push    edx
        push    edi
        mov     edi,OFFSET exec_sig             ; a short file reads short,
        mov     ecx,EXEC_SIGLEN / 4             ; and what was not read must
        xor     eax,eax                         ; not be the last file's
        rep     stosd
        xor     ecx,ecx
        mov     eax,4200h
        call    k21
        jc      d32f_none
        mov     edx,OFFSET exec_sig
        mov     ecx,EXEC_SIGLEN
        mov     eax,3F00h
        call    k21
        jc      d32f_none
        xor     eax,eax
        cmp     word ptr [exec_sig+D32H_SIG],D32_SIG
        je      d32f_out                        ; CF clear: the file is the image
        cmp     word ptr [exec_sig+EXE_SIG],EXE_MZ
        je      d32f_stub
        cmp     word ptr [exec_sig+EXE_SIG],EXE_ZM
        jne     d32f_none
d32f_stub:
        cmp     word ptr [exec_sig+EXE_LFARLC],D32_STUBMIN
        jb      d32f_none
        mov     ecx,dword ptr [exec_sig+EXE_LFANEW]
        cmp     ecx,D32_STUBMIN
        jb      d32f_none
        mov     edi,ecx                         ; 42h refuses a negative one
        mov     eax,4200h
        call    k21
        jc      d32f_none
        mov     word ptr [exec_sig],0
        mov     edx,OFFSET exec_sig
        mov     ecx,2
        mov     eax,3F00h
        call    k21
        jc      d32f_none
        cmp     word ptr [exec_sig],D32_SIG
        jne     d32f_none
        mov     eax,edi
        clc
        jmp     short d32f_out
d32f_none:
        stc
d32f_out:
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; f4B_inner - ESI = a pointer read OUT OF the EXEC parameter block.
;             Make it flat if the caller was a native program.
;
; The block itself was translated on the way in, by the same table as
; every other pointer argument; what is inside it was not, because a
; table keyed on a register cannot say anything about memory.  So the
; two pointers the block holds - the environment and the command tail -
; are converted here, one call each, at the point they are read.
;
; ESI comes back zero if it was zero or if it is not an address the
; caller could have meant, which both callers already treat as "not
; supplied".
;---------------------------------------------------------------------
f4B_inner:
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     fbi_out
        or      esi,esi
        jz      fbi_out
        push    eax
        mov     eax,esi
        call    r3_flat
        jc      fbi_none
        mov     esi,eax
        pop     eax
        ret
fbi_none:
        xor     esi,esi
        pop     eax
fbi_out:
        ret

;---------------------------------------------------------------------
; exec_cpenv - ESI -> an environment, flat.  Take a copy into kernel
;              memory now, while the caller is still there to have one.
;
; The block is a run of ASCIIZ strings ended by an empty one.  A
; truncated copy would be worse than none, so a run that will not fit
; is refused whole: a program with half an environment finds a PATH
; that names three directories out of four and fails somewhere else.
;---------------------------------------------------------------------
exec_cpenv:
        pushad
        mov     edi,OFFSET exec_env
        xor     ecx,ecx                 ; bytes copied
ece_str:
        cmp     ecx,SLOT_ENVMAX - 2
        jae     ece_toobig
        mov     al,[esi]
        mov     [edi],al
        inc     esi
        inc     edi
        inc     ecx
        or      al,al
        jnz     ece_str
        cmp     byte ptr [esi],0        ; an empty string ends the block
        jne     ece_str
        mov     byte ptr [edi],0
        inc     ecx
        mov     [exec_envlen],ecx
        popad
        ret
ece_toobig:
        mov     dword ptr [exec_envlen],0
        popad
        ret

;---------------------------------------------------------------------
; exec_setenv - put the copy into the child's slot, behind its PSP, and
;               point PSP_ENV at it.  Called after build_psp, which has
;               just zeroed the field.
;
; Behind the strings goes what DOS 3 and later put there: a word that
; says how many strings follow, 1, and the program's path from
; exec_qpath.  A program given no environment still gets a block, an
; empty one, so that it can find itself.  A block too full for the
; path gets a count of 0 instead, and one too full even for that gets
; nothing - the strings are what it was asked for.  With no
; environment and no path (exec_qpath empty) the field stays 0, as it
; always did.
;---------------------------------------------------------------------
exec_setenv:
        pushad
        mov     ecx,[exec_envlen]
        cmp     byte ptr [exec_qpath],0
        jne     ese_go
        jecxz   ese_out
ese_go:
        mov     edi,[r3_base]
        add     edi,SLOT_ENV
        mov     ebx,edi                 ; EBX = the block's start
        mov     esi,OFFSET exec_env
        jecxz   ese_empty
        rep     movsb                   ; the strings and the empty one
        jmp     short ese_tail
ese_empty:
        mov     byte ptr [edi],0        ; no strings: the empty one alone
        inc     edi
ese_tail:
        mov     esi,OFFSET exec_qpath
        xor     eax,eax
ese_len:
        cmp     byte ptr [esi+eax],0
        je      ese_measured
        inc     eax
        jmp     short ese_len
ese_measured:
        mov     edx,edi
        sub     edx,ebx                 ; EDX = bytes used so far
        mov     ecx,SLOT_ENVMAX
        sub     ecx,edx                 ; ECX = bytes left
        lea     edx,[eax+3]             ; the count, the path, its NUL
        cmp     ecx,edx
        jb      ese_nopath
        mov     word ptr [edi],1
        add     edi,2
        lea     ecx,[eax+1]
        rep     movsb
        jmp     short ese_point
ese_nopath:
        cmp     ecx,2
        jb      ese_point
        mov     word ptr [edi],0
ese_point:
        mov     edi,[exec_psp]
        mov     dword ptr [edi+PSP_ENV],SLOT_ENV
ese_out:
        popad
        ret

;---------------------------------------------------------------------
; exec_qualify - the program's own path, fully qualified, for the end
;   of its environment.  ESI -> the path as the caller gave it, EDI ->
;   a buffer of LFN_MAX bytes.  Every register is kept.
;
; "SETUP" typed in C:\WIN31SE has to arrive as C:\WIN31SE\SETUP.EXE.
; Programs take the folder they were started from out of it, and
; Windows 3.1 Setup passes that folder to its Windows half as /q:.
; When the folder was missing there, the Windows half asked for
; "Disk #3 into Drive :" and never found it, from C:, O: or A: alike.
;
; 7160h CL=0 first, which spells a long-named folder by its alias.
; Under LFN=OFF the whole 71h family answers 7100h, and the name used
; to go on exactly as typed.  60h is in every DOS, gives
; the same 8.3 form, and is tried next.  When both refuse, the path
; goes as given: the load is about to refuse it too, and the load's
; error is the one that matters.
;---------------------------------------------------------------------
exec_qualify:
        pushad
        mov     byte ptr [edi],0
        xor     ecx,ecx                 ; CL = 0: the canonical form
        mov     eax,7160h
        call    k21                     ; k21 keeps ESI and EDI
        jnc     eq_out
        mov     eax,6000h
        call    k21
        jnc     eq_out
        mov     ecx,EXEC_PATH_MAX - 1
        call    exec_cpz
eq_out:
        popad
        ret

;---------------------------------------------------------------------
; exec_cpz - copy the ASCIIZ at ESI to EDI, at most ECX characters,
;            always terminated.
;---------------------------------------------------------------------
exec_cpz:
        or      ecx,ecx
        jz      ecz_end
        mov     al,[esi]
        or      al,al
        jz      ecz_end
        mov     [edi],al
        inc     esi
        inc     edi
        dec     ecx
        jmp     short exec_cpz
ecz_end:
        mov     byte ptr [edi],0
        ret

;---------------------------------------------------------------------
; exec_load - load a D32 executable.
;
;   EDX -> ASCIIZ path;  the slot is whichever r3_useslot last chose.
;   On success: image + zeroed BSS in place, the slot heap laid out
;   behind them, [exec_entry] set to the entry OFFSET, CF clear.
;   On failure: CF set, AX = ERR_NOFILE / ERR_EXEFMT / ERR_NOMEM.
;
; Also used directly by DOSMAIN to start the shell.
;
; THE IMAGE IS THE FILE, OR THE FILE FROM SOMEWHERE IN IT ON.  A file
; that begins 'CD' is the image.  One that begins with an MS-DOS
; program says at 3Ch where the image is, and everything in front of
; that is stepped over: whole clusters by following the chain without
; reading them, and the part of a cluster through exec_skip, which
; the first pass of xl_blit uses up.  This reads the file its own way
; and not through d32_find because it is how the shell is loaded,
; with nobody's handle table to open a file in.
;---------------------------------------------------------------------
exec_load:
        mov     dword ptr [exec_nh],-1
        mov     esi,edx
        call    net_drive_num           ; a program on a share has no
        jnc     xl_net                  ; clusters: it is read by handle
        call    resolve_parent
        jc      xl_nofile
        call    rp_plain                ; one name, and no wildcard in it
        jc      xl_nofile

        mov     byte ptr [srch_attr],0
        xor     ebx,ebx
        mov     edi,OFFSET name_buf
        call    fat_search
        jc      xl_nofile

        call    de_getclus
        mov     ecx,eax
        mov     eax,[esi+DE_SIZE]
        mov     [exec_left],eax
        cmp     eax,D32H_SIZE
        jb      xl_badfmt
        or      ecx,ecx
        jz      xl_badfmt
        mov     [exec_clus],ecx

        ; header check: read the first cluster into clus_buf
        mov     eax,ecx
        mov     edi,OFFSET clus_buf
        call    fat_readclus
        jc      xl_nofile
        mov     dword ptr [clusbuf_clus],-1     ; buffer no longer file cache

        ; where the image starts.  The first cluster is 512 bytes at
        ; the least, so an MZ header's 3Ch is in the buffer; whether
        ; it is in the FILE is the first test.
        xor     edx,edx
        cmp     word ptr [clus_buf+D32H_SIG],D32_SIG
        je      xl_image
        cmp     word ptr [clus_buf+EXE_SIG],EXE_MZ
        je      xl_stub
        cmp     word ptr [clus_buf+EXE_SIG],EXE_ZM
        jne     xl_badfmt
xl_stub:
        cmp     dword ptr [exec_left],D32_STUBMIN + D32H_SIZE
        jb      xl_badfmt
        cmp     word ptr [clus_buf+EXE_LFARLC],D32_STUBMIN
        jb      xl_badfmt
        mov     edx,dword ptr [clus_buf+EXE_LFANEW]
        cmp     edx,D32_STUBMIN
        jb      xl_badfmt
        mov     eax,[exec_left]
        sub     eax,D32H_SIZE
        cmp     edx,eax
        ja      xl_badfmt               ; no room for a header there
        test    dl,0Fh
        jnz     xl_badfmt               ; an image starts on a paragraph,
        mov     eax,edx                 ; and its header is whole in one
        and     eax,511                 ; sector - so in one cluster, on
        cmp     eax,512 - D32H_SIZE     ; any disk.  D32BIND writes no
        ja      xl_badfmt               ; other kind
        sub     [exec_left],edx         ; from here on, the image's length

        mov     ebx,[fat_spc]
        shl     ebx,9                   ; EBX = cluster size
        cmp     edx,ebx
        jb      xl_image                ; it starts in the cluster we have
xl_step:
        sub     edx,ebx
        mov     eax,[exec_clus]
        call    fat_next
        cmp     eax,[fat_eoc]
        jae     xl_badfmt               ; chain shorter than the size field
        mov     [exec_clus],eax
        cmp     edx,ebx
        jae     xl_step
        mov     edi,OFFSET clus_buf
        call    fat_readclus
        jc      xl_nofile
xl_image:
        mov     [exec_skip],edx
        lea     esi,[clus_buf+edx]      ; ESI -> the header
        cmp     word ptr [esi+D32H_SIG],D32_SIG
        jne     xl_badfmt
        cmp     byte ptr [esi+D32H_VER],D32_VER
        jne     xl_badfmt
        cmp     byte ptr [esi+D32H_TYPE],D32T_PROG
        jne     xl_badfmt               ; an image, but not a program

        ; EVERY FIELD IN THE HEADER IS A SLOT OFFSET NOW, and the base
        ; is checked against the one offset every D32 program is linked
        ; for rather than against "the slot this is going into".  It is
        ; the same test it always was and it now means something
        ; better: a file either has this kernel's idea of a program's
        ; layout or it is not one of this kernel's programs.  Which
        ; slot it lands in stopped being the file's business when the
        ; segment base became the thing that decides.
        cmp     dword ptr [esi+D32H_BASE],SLOT_IMAGE
        jne     xl_badfmt
        mov     eax,[r3_base]
        add     eax,SLOT_IMAGE
        mov     [exec_cursor],eax       ; flat: the kernel does the blit

        mov     ebx,dword ptr [esi+D32H_ENTRY]
        cmp     ebx,SLOT_IMAGE
        jb      xl_badfmt
        mov     ecx,SLOT_IMAGE
        add     ecx,[exec_left]         ; the offset just past the image
        cmp     ebx,ecx
        jae     xl_badfmt
        mov     [exec_entry],ebx        ; stays an offset: it is a ring-3 EIP

        ; image + bss + the stack the header asks for must fit in the
        ; slot.  D32H_STACK was informational for eight releases and is
        ; load-bearing now: it is what divides the space above the BSS
        ; between the heap 48h allocates from and the stack.
        mov     ebx,ecx
        add     ebx,dword ptr [esi+D32H_BSS]
        mov     [exec_bssend],ebx
        mov     eax,dword ptr [esi+D32H_STACK]
        cmp     eax,1000h               ; never less than 4K, whatever it says
        jae     xl_stkok
        mov     eax,1000h
xl_stkok:
        mov     [exec_stack],eax
        add     ebx,eax
        jc      xl_nomem
        ; A SLOT STARTS AT PROG_SIZE AND A PROGRAM MAY BE BIGGER.  Its
        ; heap could always grow past that (slot_grow); its image could
        ; not, and a program of more than about 500K was refused here
        ; with ERR_NOMEM on a machine with megabytes free - which the
        ; shell reports as a command it cannot find.  PMWRITE was the
        ; first to be that big.  slot_fit stretches the slot in place
        ; before anything is read into it.
        cmp     ebx,[r3_size]
        jbe     xl_fits
        call    slot_fit
        jc      xl_nomem
xl_fits:
        cmp     dword ptr [exec_nh],-1
        jne     xl_netblit

;--- stream the file, cluster by cluster ------------------------------
xl_blit:
        mov     eax,[fat_spc]
        shl     eax,9                   ; EAX = cluster size
        sub     eax,[exec_skip]         ; less what is in front of the image,
        cmp     eax,[exec_left]         ; in the cluster it starts in
        jbe     xl_n_ok
        mov     eax,[exec_left]
xl_n_ok:
        push    eax
        mov     esi,OFFSET clus_buf
        add     esi,[exec_skip]
        mov     dword ptr [exec_skip],0
        mov     edi,[exec_cursor]
        mov     ecx,eax
        shr     ecx,2                   ; four bytes at a time, then
        rep     movsd                   ; the one to three left over
        mov     ecx,eax
        and     ecx,3
        rep     movsb
        pop     eax
        add     [exec_cursor],eax
        sub     [exec_left],eax
        jz      xl_loaded

        mov     eax,[exec_clus]         ; next cluster of the chain
        call    fat_next
        cmp     eax,[fat_eoc]
        jae     xl_badfmt               ; chain shorter than the size field
        mov     [exec_clus],eax
        mov     edi,OFFSET clus_buf
        call    fat_readclus
        jc      xl_nofile
        jmp     short xl_blit

xl_loaded:
        ; zero the BSS.  The cursor is flat and the end is an offset,
        ; so one of them has to move; the offset does, because the
        ; kernel is the only thing here that can hold both.
        mov     edi,[exec_cursor]
        mov     ecx,[r3_base]
        add     ecx,[exec_bssend]
        sub     ecx,edi
        jbe     xl_heap
        xor     eax,eax
        rep     stosb
xl_heap:
        ; and lay out what is left: the heap 48h hands out, between the
        ; BSS and the stack reservation at the top of the slot.
        mov     eax,[exec_bssend]
        mov     ebx,[exec_stack]
        call    r3h_init
xl_done:
        call    xl_netclose
        clc
        ret

xl_nofile:
        mov     ax,ERR_NOFILE
        jmp     short xl_fail
xl_badfmt:
        mov     ax,ERR_EXEFMT
        jmp     short xl_fail
xl_nomem:
        mov     ax,ERR_NOMEM
xl_fail:
        call    xl_netclose
        stc
        ret

;--- a program on a network drive -------------------------------------
; THE SAME FILE, READ BY HANDLE.  A share has no clusters to follow, so
; the file is opened like any other (3Dh, which NETFS.INC takes to the
; redirector), d32_find says where the image starts, its header goes
; into clus_buf where the checks above look for it, and once they have
; passed the whole image is read into the slot in one 3Fh.  The handle
; is the caller's for the length of the load and closed on every way
; out (xl_netclose).
xl_net:
        mov     eax,3D00h               ; EDX -> the path still
        call    k21
        jc      xl_nofile
        movzx   ebx,ax
        mov     [exec_nh],ebx
        call    d32_find                ; EAX = where the image starts
        jc      xl_badfmt
        mov     [exec_noff],eax
        xor     ecx,ecx
        mov     eax,4202h               ; EAX = the file's size
        call    k21
        jc      xl_nofile
        sub     eax,[exec_noff]
        jb      xl_badfmt
        cmp     eax,D32H_SIZE
        jb      xl_badfmt
        mov     [exec_left],eax         ; the image's length
        mov     ecx,[exec_noff]
        mov     eax,4200h
        call    k21
        jc      xl_nofile
        mov     edx,OFFSET clus_buf
        mov     ecx,D32H_SIZE
        mov     eax,3F00h
        call    k21
        jc      xl_nofile
        cmp     eax,D32H_SIZE
        jb      xl_badfmt
        mov     dword ptr [clusbuf_clus],-1     ; buffer no longer file cache
        xor     edx,edx
        jmp     xl_image
xl_netblit:
        mov     ebx,[exec_nh]
        mov     ecx,[exec_noff]
        mov     eax,4200h
        call    k21
        jc      xl_nofile
        mov     edx,[exec_cursor]
        mov     ecx,[exec_left]
        mov     eax,3F00h
        call    k21
        jc      xl_nofile
        cmp     eax,[exec_left]
        jne     xl_badfmt               ; shorter than it was a moment ago
        add     [exec_cursor],eax
        mov     dword ptr [exec_left],0
        jmp     xl_loaded

; close the share's handle, if a load opened one.  Preserves everything
; but the flags.
xl_netclose:
        cmp     dword ptr [exec_nh],-1
        je      xnc_out
        pushad
        mov     ebx,[exec_nh]
        mov     dword ptr [exec_nh],-1
        mov     eax,3E00h
        call    k21
        popad
xnc_out:
        ret

;---------------------------------------------------------------------
; build_psp - construct the PSP at [exec_psp].  ESI -> command tail in
;             DOS format (len, text, 0Dh), or 0 for an empty tail.
;
; The three saved vectors are taken LIVE, here, at the moment the child
; is about to start - so what goes into its PSP is whatever the parent
; had installed, and 4Ch putting them back restores the parent's world
; whether or not the child was well behaved about it.
;
; The DTA is set to the DOS default of PSP+80h, which is the command
; tail: a program that does a directory search before it has finished
; reading its own arguments loses them.  That is authentic, it is the
; oldest trap in the DOS book, and programs are written around it -
; every PM-DOS external reads its tail at entry for exactly this
; reason.
;---------------------------------------------------------------------
build_psp:
        pushad
        mov     edi,[r3_base]
        add     edi,SLOT_PSP
        mov     [exec_psp],edi
        push    edi
        xor     eax,eax
        mov     ecx,PSP_SIZE / 4
        rep     stosd
        pop     edi

        mov     word ptr [edi+PSP_INT20],20CDh
        mov     eax,[r3_size]           ; the first byte past the slot, in
        mov     [edi+PSP_MEMTOP],eax    ; the terms the program uses

        ; INT 21h / RET at PSP+50h: the flat reading of DOS's far-call
        ; thunk, for a program that calls the API through its PSP.
        mov     word ptr [edi+PSP_DOSCALL],21CDh
        mov     byte ptr [edi+PSP_DOSCALL+2],0C3h

        ; ...and the bare INT 21h at PSP+54h that a handler's IRET
        ; comes back through.  Two bytes and no function number: see
        ; the note beside PSP_R3RET, and r3_thunk.
        mov     word ptr [edi+PSP_R3RET],21CDh

        mov     al,22h                  ; the vectors, as they stand now
        call    get_vec
        mov     [edi+PSP_TERM],eax
        mov     al,23h
        call    get_vec
        mov     [edi+PSP_CTRLC],eax
        mov     al,24h
        call    get_vec
        mov     [edi+PSP_CRITERR],eax
        call    psp_vtags               ; and whose each of them was

        ; Who started us.  DOS's idiom is that a program whose parent
        ; field names its own PSP has no parent, and the shell is that
        ; program; a child's parent lives in another slot and there is
        ; no address in this one that names it, so the honest answer is
        ; zero rather than a number pointing at nothing.  Either way
        ; the test everybody makes - "is my parent me?" - still works.
        ; The depth of the slot being built in decides - r3_useslot set
        ; it, and it is one more than [exec_depth] for a child, since
        ; 4Bh counts the child in only after this.  Depth zero is the
        ; interpreter, or the CHKDSK that runs in its place at boot.
        ; Until 2026-10-31 the test was the shell's fixed PSP address;
        ; its slot is out of the arena now and has no fixed address.
        mov     eax,SLOT_PSP
        cmp     dword ptr [r3_depth],0
        je      bp_noparent
        xor     eax,eax
bp_noparent:
        mov     [edi+PSP_PARENT],eax

        lea     eax,[edi+PSP_TAIL]      ; the default DTA
        mov     [dta_ptr],eax

        add     edi,PSP_TAIL
        or      esi,esi
        jz      bp_empty
        movzx   ecx,byte ptr [esi]      ; 7Fh is fn4B's "longer than
        mov     al,cl                   ; this": it stays 7Fh over 126
        cmp     ecx,7Eh                 ; characters and the CR, which
        jbe     bp_len_ok               ; fill 80h-FFh exactly
        mov     ecx,7Eh
        mov     al,7Fh
bp_len_ok:
        mov     [edi],al
        inc     edi
        inc     esi
        rep     movsb
        mov     byte ptr [edi],0Dh
        popad
        ret
bp_empty:
        mov     byte ptr [edi],0
        mov     byte ptr [edi+1],0Dh
        popad
        ret

;=====================================================================
; 4Ch - terminate with return code AL.
;
; From a transient program: unwind into the EXEC call that started it -
; its parent's, which is the shell only at depth 1.
; From the shell itself: hand back to the kernel, which reloads it.
;
; Either way the program's HANDLES are closed and its MEMORY is
; reclaimed first.  Both are found by owner id, never by PSP address:
; a nested program is loaded into its parent's slot and shares its PSP
; address, so an address comparison would close the parent's files and
; free the parent's memory while the parent is still waiting to run.
;=====================================================================
fn4C:
        ; WITH A VM RUNNING, THE PROGRAM THIS ENDS IS THE GUEST.  The
        ; guest's own 4Ch never reaches here - the bridge answers that
        ; one - so a 4Ch arriving now came from 32-bit code acting on
        ; the guest's behalf: the INT 23h handler after a ^C, or an
        ; Abort at the critical-error prompt.  Terminating "the current
        ; program" by the ordinary route would end the SHELL, which is
        ; merely waiting in its EXEC call, and take AUTOEXEC.BAT round
        ; again.  vdm_abort ends the DOS box instead and hands the
        ; shell back its EXEC.
        ;
        ; AN ABORT'S 4Ch (cr_abort) is taken first, on both ways: 4Dh's
        ; AH 2 for a 32-bit program, and nothing left over for the next.
        mov     al,0
        xchg    al,byte ptr [crit_abend]
        cmp     dword ptr ds:[vdm_busy],0
        jne     f4C_vdm

        ; A program under a debugger, or a debugger with a program held
        ; - which ends first, and without running again (DBGAPI.INC).
        call    dbx_onexit              ; (EAX kept)

        ; A SHELL'S ^C HANDLER ENDING ITS CHILD - CMD.EXE's, which ends
        ; it with 4Ch where COMMAND.COM's returns the carry - ends it as
        ; DOS ends it after a handler: AH 1 at 4Dh (r3_brkend).  A
        ; program's own handler that calls 4Ch gets 0, as on 6.22.
        call    r3_brkend               ; AL 1 if so, else kept

        mov     [exit_type],al          ; 0, a ^C's 1, an Abort's 2
        mov     al,[ebp+F_EAX]
        mov     [exit_code],al

        ; Lift the saved vectors out of the PSP NOW, while the PSP is
        ; still ours: the slot it is in goes back to the arena below.
        ; They are re-installed at the very end, once nothing else can
        ; disturb them - each with whose it was (term_vtags).
        mov     esi,[cur_psp]
        mov     eax,[esi+PSP_TERM]
        mov     [term_vec22],eax
        mov     eax,[esi+PSP_CTRLC]
        mov     [term_vec23],eax
        mov     eax,[esi+PSP_CRITERR]
        mov     [term_vec24],eax
        call    term_vtags

        ; Close what THIS program left open, and only that.  With one
        ; global handle table and no owner, a child's exit would take
        ; the shell's open batch file down with it - which is exactly
        ; what happened the first time CHOICE became an external.
        ; An Abort asked in the sweep is a Fail (cr_answered), until the
        ; files are on the disk.
        mov     byte ptr [crit_exiting],1
        mov     esi,OFFSET sft_tbl + 3 * SFT_LEN
        mov     ecx,MAX_HANDLES - 3
        mov     edx,[cur_own]
f4C_sweep:
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jz      f4C_next
        cmp     [esi+SFT_OWNER],edx
        jne     f4C_next
        push    edx
        call    sft_close
        pop     edx
f4C_next:
        add     esi,SFT_LEN
        loop    f4C_sweep
        call    share_relown            ; ...and its locks, wherever they
                                        ; were taken: EDX = the owner
        call    find_freeown            ; ...and its searches: EDX = owner

        ; ...and reclaim what it allocated and never freed.  DOS always
        ; did this; PM-DOS used to leak every 48h block until reboot.
        ; The XMS table after the memory, as vdm_cleanup has it: a
        ; native program's F1h/1Ah blocks are handles (XMS.INC).
        mov     eax,[cur_own]
        call    arena_freeown
        call    xms_relown
        mov     eax,[cur_own]           ; ...and the drivers that keep
        call    nd_progend              ; things for it: its sockets
                                        ; (NDLOAD.INC, ND_ENDED)

        ; AND EVERYTHING THE PROGRAM WROTE IS ON THE DISK BEFORE IT IS
        ; CALLED ENDED.  After the handle sweep, because closing a
        ; file is what gives it its length and its directory entry,
        ; and those writes have to be in the cache before the cache is
        ; told to empty itself.  A program that wrote a file and
        ; exited has therefore written a file, whatever happens next -
        ; which is the promise the write cache is only allowed to
        ; exist on.
        call    dos_commit
        mov     byte ptr [crit_exiting],0

        ; A HANDLER OF THIS PROGRAM'S MAY BE WHAT CALLED 4Ch, and if so
        ; it is not going back.  COMMAND's INT 23h handler does exactly
        ; this when a ^C arrives with a child running: it terminates the
        ; child from inside the handler rather than returning from it.
        ; The frame r3_thunk parked for the IRET that will now never
        ; happen goes with everything else this unwind discards.
        call    r3_abandon

        ; Its mouse handlers go with it, and its cursor if it reset the
        ; driver and left it showing (MOUSE.INC, ms_exit).
        mov     eax,[exec_depth]
        inc     eax
        call    dword ptr ds:[IOS_MSEXIT]

        ; ...and the screen goes back to what it found, if it set a
        ; graphics mode and left it set (VBE.INC).
        mov     eax,[exec_depth]
        call    vbe_exit

        ; ...and the keyboard makes keys again, if the program was
        ; reading the scan codes itself (F0h AL=0Fh).
        mov     eax,[exec_depth]
        call    key_exit

        cmp     dword ptr [exec_depth],0
        je      f4C_shell

        ; Pop one nesting level: the record at the new depth describes
        ; the program that has been waiting for us.
        dec     dword ptr [exec_depth]
        mov     edi,[exec_depth]
        imul    edi,XN_LEN
        add     edi,OFFSET exec_stk

        ; Onto the kernel stack first.  The dying program's slot goes
        ; back to the arena below, and nothing inside it may be
        ; depended on across that.  Its own stack is in there - which
        ; is the half that used to matter, when the kernel ran a
        ; program's DOS calls on the program's stack.  It does not any
        ; more, and this stays anyway: a routine that frees half a
        ; megabyte should not be standing on any of it.
        mov     esp,KSTACK_TOP
        mov     eax,[exec_depth]        ; the waiting program's slot, and
        call    r3_useslot              ; its descriptors, back
        call    r3_lendback             ; (or a DPMI client's 0040h)
        mov     eax,[exec_depth]        ; and the slot that is ending
        inc     eax                     ; goes back to the arena
        call    slot_free
        call    xn_restore              ; and the rest of its world
        mov     eax,[exec_depth]        ; and the floating-point state it
        call    fps_back                ; had, whatever the child left
        call    term_vectors
        call    crit_unwound            ; an abort has finished unwinding
        mov     esp,[edi+XN_EBP]        ; its frame is intact again
        mov     ebp,esp
        ; THE FONT A CODE PAGE DRIVER IN UPPER MEMORY IS OWED, if
        ; vbe_exit put a mode back above (DEVLOAD.INC, dl_cppay).  Not
        ; up there: a driver is called through an excursion, which
        ; wants an INT 21h call in progress, and the one that was is
        ; the program that just ended.  Here it is the waiting
        ; program's 4Bh, as it was when it went to the child, with its
        ; slot, its InDOS depth and its frame back.
        call    dl_cppay
        mov     word ptr [ebp+F_EAX],0
        call    i21_ok
        jmp     i21_return

f4C_vdm:
        ; THE GUEST THAT IS RUNNING ends, and not the box around it -
        ; see vdm_killprog, which also clears the critical-error lock
        ; for cmd_gohome's reason: a longjmp out of a handler would
        ; carry the kernel's "a handler is running" flag away with it,
        ; after which every critical error quietly answers itself.
        ; crit_raise sets that lock before its Abort calls 4Ch, and it
        ; is the one way to tell an Abort from a ^C here - which 4Dh
        ; has to, in AH.
        mov     eax,VDX_CTRLC
        cmp     byte ptr [crit_busy],0
        je      f4C_vkill
        mov     eax,VDX_CRITERR
f4C_vkill:
        jmp     vdm_killprog

f4C_shell:
        ; The shell is going away, and with it any redirection it
        ; never unwound (EXIT > FILE ends the shell INSIDE the
        ; redirected run).  The parked console copies were owned by
        ; the shell and just went in the sweep above; here whatever
        ; is sitting in the standard slots is closed - flushing the
        ; file EXIT redirected into - and the fresh shell starts on
        ; CON, the same state sft_init hands the first one.
        mov     esi,OFFSET sft_tbl
        mov     ecx,3
f4C_std:
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jnz     f4C_stdisdev
        call    sft_close
f4C_stdisdev:
        mov     dword ptr [esi+SFT_FLAGS],SFTF_INUSE OR SFTF_DEVICE
        mov     dword ptr [esi+SFT_DEVID],DEV_CON       ; and back on CON,
                                        ; not on whatever "EXIT > NUL" left
        mov     dword ptr [esi+SFT_MODE],OM_RDWR        ; (sft_init)
        call    sft_devstamp            ; (opened again now)
        add     esi,SFT_LEN
        loop    f4C_std
        call    term_vectors            ; the kernel's own handlers back
        call    crit_unwound            ; an abort has finished unwinding
        jmp     shell_restart           ; in DOSMAIN.ASM

;---------------------------------------------------------------------
; psp_vtags - for build_psp: the three vectors it just saved in the PSP
;             of the slot at r3_depth, and whose each was, kept here by
;             that depth for 4Ch.  Everything preserved.
;
; term_vtags - for 4Ch: the tags for what it lifted out of the PSP of
;              the program at exec_depth.  A vector the program has
;              written into its own PSP since is not the one that was
;              saved, and gets -2: term_vectors then decides it by size,
;              which is the old rule and right for any slot under 1MB.
;---------------------------------------------------------------------
psp_vtags:
        pushad
        mov     ebx,[r3_depth]
        imul    ebx,12
        mov     al,22h
        call    get_vec
        mov     [sv_val+ebx],eax
        mov     al,22h
        call    get_vtag
        mov     [sv_tag+ebx],edx
        mov     al,23h
        call    get_vec
        mov     [sv_val+ebx+4],eax
        mov     al,23h
        call    get_vtag
        mov     [sv_tag+ebx+4],edx
        mov     al,24h
        call    get_vec
        mov     [sv_val+ebx+8],eax
        mov     al,24h
        call    get_vtag
        mov     [sv_tag+ebx+8],edx
        popad
        ret

term_vtags:
        pushad
        mov     ebx,[exec_depth]
        imul    ebx,12
        xor     ecx,ecx
tvt_one:
        mov     edx,-2
        mov     eax,[term_vec22+ecx*4]
        cmp     eax,[sv_val+ebx+ecx*4]
        jne     tvt_put
        mov     edx,[sv_tag+ebx+ecx*4]
tvt_put:
        mov     [term_tag22+ecx*4],edx
        inc     ecx
        cmp     ecx,3
        jb      tvt_one
        popad
        ret

;---------------------------------------------------------------------
; term_vectors - re-install the 22h/23h/24h handlers 4Ch lifted out of
;                the terminating program's PSP.
;
; This is what stops a child that hooked Ctrl-C from leaving its own
; handler pointing into a slot that no longer holds it - the first
; thing the parent's next ^C would jump into.  Preserves everything,
; because both callers are mid-unwind with live pointers in registers.
;---------------------------------------------------------------------
term_vectors:
        pushad
        mov     al,22h
        xor     ecx,ecx
tv_one:
        mov     edi,[term_vec22+ecx*4]
        mov     edx,[term_tag22+ecx*4]
        cmp     edx,-2
        jne     tv_set
        mov     edx,-1                  ; not the one saved: by size, as
        cmp     edi,[r3_size]           ; it always was - an offset in the
        jae     tv_set                  ; slot now in use, or the kernel's
        mov     edx,[r3_depth]
tv_set:
        call    set_vec
        inc     al
        inc     ecx
        cmp     ecx,3
        jb      tv_one
        popad
        ret

;=====================================================================
; 4Dh - get return code of the last 4Ch: AL the code, AH how the
;       program ended - 0 normally, 1 ^C, 2 an Abort at the critical-
;       error prompt, 3 resident - as MS-DOS has it, and 2 as well for
;       a DOS program the kernel ended for a fault (VDX_CRITERR).
;       A 32-bit program's end is 0, or 2 after an Abort (cr_abort,
;       fn4C).  Answered once, and then forgotten.
;=====================================================================
fn4D:
        mov     al,[exit_code]
        mov     ah,[exit_type]
        mov     [ebp+F_EAX],ax
        mov     byte ptr [exit_code],0
        mov     byte ptr [exit_type],0
        jmp     i21_ok

;=====================================================================
; 4Eh - find first.  EDX -> pattern, CX = attributes (ignored).
;       Fills the DTA; CF/ERR_NOMORE when nothing matches, as MS-DOS
;       answers it (SEARCH.ASM) - and 4Fh the same at the end.  Both
;       said ERR_NOFILE up to v0.69.  714Eh keeps 2 for "nothing",
;       which is Windows 95's answer to that call.
;=====================================================================
fn4E:
        call    dta_ok                  ; the search record is 43 bytes and
        jc      buf_deny                ; the DTA is wherever 1Ah left it
        mov     esi,[ebp+F_EDX]
        cmp     byte ptr [esi],0        ; "" names nothing to look in: 3,
        je      f4E_nopath              ; on a share too
        call    net_drive_num           ; a net drive is listed by the
        jnc     net_find                ; redirector (AL = the net drive)
        mov     esi,[ebp+F_EDX]
        call    resolve_parent          ; sets the context, fills name_buf
        jc      f4E_rpfail              ; ([rp_noname] leaves it all-'?')
        ; A PATH WITH NO NAME AT ITS END IS NOT "EVERYTHING IN IT", as
        ; MS-DOS 6.22 answers it (OPENCR2, 2026-12-01): "C:\" and "\"
        ; find nothing (18), and "C:\DOS\" is not a path at all (3).
        ; Until then both listed the directory, as if "*.*" followed.
        cmp     byte ptr [rp_noname],0
        je      f4E_named
        cmp     dword ptr [rp_cnt],0
        jne     f4E_nopath
        mov     ax,ERR_NOMORE
        jmp     i21_fail
f4E_named:
        mov     dword ptr [srch_long],0 ; classic find stays pure 8.3 -
        mov     byte ptr [srch_lonly],0 ; the DTA can only carry 8.3
                                        ; state between 4Eh and 4Fh

        mov     edi,[dta_ptr]
        mov     al,[cur_vol]            ; the LETTER, not the disk: with
        mov     [edi],al                ; several volumes per disk a BIOS
                                        ; number no longer names one
        push    esi
        push    edi
        mov     esi,OFFSET name_buf     ; DTA+1 = the pattern
        inc     edi
        mov     ecx,11
        rep     movsb
        pop     edi
        pop     esi
        mov     al,[ebp+F_ECX]          ; search attributes
        or      al,SRCH_FILTER          ; a directory search, so hidden
        mov     [edi+0Ch],al            ; and system files stay hidden
        mov     [srch_attr],al
        call    srch_labelroot          ; the label alone: in the root
        call    ctx_save                ; the directory being searched
        mov     [edi+13h],al
        mov     [edi+0Fh],edx
        mov     esi,[ebp+F_EDX]
        call    find_dev                ; a device's name, in a directory
        jnc     f4E_dev                 ; that is there
        xor     ebx,ebx                 ; start of the directory
        jmp     short find_common
f4E_dev:
        mov     edi,[dta_ptr]
        call    find_devfill
        jmp     i21_okw0

;=====================================================================
; 4Fh - find next, from the state left in the DTA
;=====================================================================
fn4F:
        call    dta_ok
        jc      buf_deny
        mov     edi,[dta_ptr]
        mov     al,[edi]                ; DTA+0 = the logical drive 4Eh was on
        call    net_drive_present       ; a net find continues through the
        jnc     net_findnext            ; redirector (AL = the net drive)
        mov     al,[edi]
        call    vol_select
        jc      f4E_none
        mov     al,[edi+0Ch]
        mov     [srch_attr],al
        mov     al,[edi+13h]            ; the directory context
        mov     edx,[edi+0Fh]
        call    ctx_restore
        movzx   ebx,word ptr [edi+0Dh]  ; resume index

find_common:
        mov     edi,[dta_ptr]
        add     edi,1                   ; the stored pattern
        call    fat_search
        jc      f4E_none

        ; EBX = hit index, ESI -> live entry: fill the caller's half
        mov     edi,[dta_ptr]
        inc     ebx
        mov     [edi+0Dh],bx            ; where find-next resumes

        mov     al,[esi+DE_ATTR]
        mov     [edi+15h],al
        mov     ax,[esi+DE_TIME]
        mov     [edi+16h],ax
        mov     ax,[esi+DE_DATE]
        mov     [edi+18h],ax
        mov     eax,[esi+DE_SIZE]
        mov     [edi+1Ah],eax

        ; 11-byte padded name -> ASCIIZ 8.3 at DTA+1Eh
        add     edi,1Eh
        push    ebx
        xor     ebx,ebx

        ; A VOLUME LABEL is not a filename.  It is eleven free-form
        ; bytes with no name/extension split, so it is copied whole and
        ; only right-trimmed - splicing a dot in after the eighth byte
        ; is what turned the label "RENAMED16" into "RENAMED1.6" for
        ; DIR's header line and for VOL.  The test is the same one
        ; fat_search uses to recognise a label, so an LFN fragment
        ; (attribute 0Fh, VOLUME set but DIR too) cannot come in here.
        mov     al,[esi+DE_ATTR]
        and     al,ATTR_VOLUME OR ATTR_DIR
        cmp     al,ATTR_VOLUME
        jne     f4E_n1
f4E_v1:
        cmp     ebx,11
        jae     f4E_vtrim
        mov     al,[esi+ebx]
        mov     [edi],al
        inc     edi
        inc     ebx
        jmp     short f4E_v1
f4E_vtrim:
        or      ebx,ebx
        jz      f4E_z
        cmp     byte ptr [edi-1],' '
        jne     f4E_z
        dec     edi
        dec     ebx
        jmp     short f4E_vtrim

f4E_n1:                                 ; the name, a dot if there is an
        call    name83_put              ; extension, and the extension
f4E_z:
        mov     byte ptr [edi],0
        pop     ebx
f4E_found:
        ; AX = 0 AFTER A FIND THAT FOUND, 4Eh and 4Fh, as MS-DOS 6.22
        ; answers both on a disk and on a share of Microsoft's redirector
        ; (measured 2026-12-08, KERN3\src\K3P.C; NET3.TXT).  The caller's
        ; 4E00h was left there.
        jmp     i21_okw0

f4E_none:
        mov     ax,ERR_NOMORE
        cmp     byte ptr [rp_baddrv],0  ; ...unless the DRIVE is what
        je      f4E_nf                  ; could not be reached, which
        mov     ax,ERR_BADDRIVE         ; is a different sentence
f4E_nf:
        jmp     i21_fail

; THE RESOLVER'S OWN ANSWER, KEPT.  A pattern whose DIRECTORY does not
; exist is "path not found" (3), and "nothing matched in a directory
; that does" is "no more files" (12h) - two sentences DOS has always
; had and this call used to collapse into one, because every failure
; came through f4E_none and it wrote ERR_NOFILE over whatever
; resolve_parent had said.  ATTRIB had to work round it by asking
; about the directory separately.  resolve_parent answers ERR_NOPATH
; for a missing or non-directory component on the way and
; ERR_BADDRIVE for a drive that is not there, which is exactly the
; distinction the caller wanted.  MS-DOS says 3 for the drive as well
; (OPENCR2, 2026-12-01), and so does this now.
f4E_rpfail:
        call    find_devroot            ; \DEV\NUL with no DEV directory
        jnc     f4E_devroot
        cmp     ax,ERR_BADDRIVE
        je      f4E_rpdrv
        jmp     i21_fail
f4E_rpdrv:
        cmp     byte ptr [rp_baddrv],2  ; a volume FORMAT never made, Fail
        jne     f4E_nopath              ; answered: 18, and 59h 83, as
        mov     ax,ERR_NOMORE           ; MS-DOS 6.22 (rc_mntfail)
        jmp     i21_fail
f4E_nopath:
        jmp     i21_enopath
f4E_devroot:
        mov     edi,[dta_ptr]           ; no drive to search on: the 4Fh
        mov     byte ptr [edi],0FFh     ; after it is 18
        call    find_devfill
        jmp     i21_okw0

;---------------------------------------------------------------------
; find_devroot - the find's path at F_EDX did not resolve: CF clear if
;                it is a device under MS-DOS's \DEV\ at a drive's root,
;                which is found whether or not there is a DEV directory
;                (MS-DOS 6.22 and Windows 98, measured: K3W.COM); CF set,
;                and AX as it came, if not.  EAX kept on CF; ESI lost.
;---------------------------------------------------------------------
find_devroot:
        push    eax
        mov     esi,[ebp+F_EDX]
        call    find_dev
        jc      fdr_no
        call    dev_where               ; with the directory not there,
        jc      fdr_no                  ; only \DEV\ passes
        pop     eax
        ret
fdr_no:
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; find_dev - ESI -> a find's path, whose directory is there (or is a
;            share's).  CF clear when its last name is a character
;            device's and the search is not for the volume label alone
;            (CL = 08h); dev_name is then the device's name.  EAX lost,
;            the rest kept.
;
; A DEVICE IS FOUND IN ANY DIRECTORY THAT IS THERE, as MS-DOS 6.22
; finds it (KERN3.TXT, measured): 4Eh of C:\DIR\NUL, NUL., NUL.TXT, CON,
; PRN, AUX, LPT1, COM1 or CLOCK$ with CX = 0 or 16h answers CF clear and
; AX = 0, attribute 40h, the time and date now and the device's name
; without the extension, and the 4Fh after it 18; a label-only search,
; a wildcard (NU?, N*.*) and a directory that is not there (3) find
; none.  On a share Microsoft's redirector finds one in any directory,
; there or not.  IF EXIST DIR\NUL - the batch file's test for a
; directory - is that 4Eh, or 714Eh.  Until 2026-12-08 all said 18.
;---------------------------------------------------------------------
find_dev:
        cmp     byte ptr [ebp+F_ECX],ATTR_VOLUME
        je      fdv_no
        jmp     dev_find                ; CF clear: a device (dev_name)
fdv_no:
        stc
        ret

;---------------------------------------------------------------------
; find_devfill - EDI -> a 4Eh record (the DTA): the found half of it for
;                the device find_dev found - attribute 40h, the time and
;                date now, size 0 (MS-DOS leaves a number there that is
;                no size), and the name at +1Eh.  Registers kept.
;---------------------------------------------------------------------
find_devfill:
        pushad
        mov     byte ptr [edi+15h],40h  ; a device
        call    get_dostime
        mov     [edi+16h],ax
        call    get_dosdate
        mov     [edi+18h],ax
        mov     dword ptr [edi+1Ah],0
        add     edi,1Eh
        call    dev_nameout
        popad
        ret

;--- dev_nameout - dev_name, its blanks dropped, to EDI as ASCIIZ.  EDI
;--- past the NUL; EAX, ECX and ESI lost.
dev_nameout:
        mov     esi,OFFSET dev_name
        mov     ecx,8
dno_lp:
        mov     al,[esi]
        cmp     al,' '
        je      dno_end
        mov     [edi],al
        inc     esi
        inc     edi
        loop    dno_lp
dno_end:
        mov     byte ptr [edi],0
        inc     edi
        ret

;=====================================================================
; 43h - file attributes.  EDX -> path; AL = 0 reads them into CX,
;       AL = 1 sets them from CX (read-only, hidden, system, archive -
;       a directory keeps being one, and 4301h refuses any other bit
;       with 5).  7143h is the same call with the subfunction in BL, so
;       both land on attr_core.  LFN-transparent like every other path
;       taker.
;=====================================================================
fn43:
        mov     byte ptr [f43_ax],1     ; 4300h answers in AX as well
        mov     al,[ebp+F_EAX]
        jmp     short attr_core
fn7143:
        mov     byte ptr [f43_ax],0
        mov     al,[ebp+F_EBX]
attr_core:
        cmp     al,1
        ja      f43_badfn
        mov     [f43_sub],al
        mov     esi,[ebp+F_EDX]
        ; ONLY READ-ONLY, HIDDEN, SYSTEM AND ARCHIVE MAY BE SET.  MS-DOS
        ; 6.22's Set_File_Attribute refuses any other bit in CX - CH, the
        ; directory and volume bits, 40h, 80h - with 5 before it looks
        ; for the name, so a file, a directory or a share's file that is
        ; not there is 5 as well (DOS4SRC dos\finfo.asm).  An empty name,
        ; a wildcard and a drive that is not there are 3 first: $CHMOD's
        ; TransPathSet and cMeta test (dos\file.asm).  This took the four
        ; bits, dropped the rest and said it was done (ATTRBITS,
        ; 2026-12-01).  Not 7143h's: Windows 95's answer is not known,
        ; and it takes the four bits as before.
        cmp     byte ptr [f43_ax],0
        je      f43_look
        cmp     al,1
        jne     f43_look
        test    word ptr [ebp+F_ECX],0FFFFh XOR (ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_ARCHIVE)
        jz      f43_setdev
        cmp     byte ptr [esi],0
        je      f43_nopath
        call    net_wild                ; (NETFS.INC)
        jc      f43_nopath
        call    f43_drive
        jc      f43_nopath
        jmp     f43_deny
f43_setdev:
        ; A DEVICE IS 5 TO 4301h: Set_File_Attribute's set_check_device.
        ; 4300h's "not found" is Get_File_Info's.  This said 2 for both.
        call    dev_deny
        jnc     i21_fail
        jmp     short f43_named
f43_look:
        call    dev_hide                ; a device has no attributes, and
        jnc     i21_fail                ; MS-DOS says so with "not found"
f43_named:
        ; MS-DOS 6.22's answers (OPENCR2, 2026-12-01): "" a wildcard, a
        ; name that ends in "\" and a drive that is not there are 3, and
        ; the root itself - "C:\", "\", "C:\DOS\.." - is a directory,
        ; 10h.  This said 2 for all but the drive (15), the root too.  On
        ; a share the driver answers the rest the same way (SMBFS.C).
        mov     esi,[ebp+F_EDX]
        cmp     byte ptr [esi],0
        je      f43_nopath
        call    net_drive_num           ; a share's are the server's
        jnc     net_attr                ; (NETFS.INC)
        call    resolve_parent
        jc      f43_nopath
        call    rp_plain                ; one name, and no wildcard in it
        jc      f43_notplain
        call    fat_srchname
        jc      f43_nofile
        cmp     byte ptr [f43_sub],0
        jne     f43_set
        movzx   eax,byte ptr [esi+DE_ATTR]
f43_got:
        mov     word ptr [ebp+F_ECX],ax
        ; AND IN AX: MS-DOS 6.22's 4300h leaves the attributes there too
        ; (F24B, NOTES 2026-12-01), and a program may have read them
        ; from there.  Not 7143h's: Windows 95's answer is not known.
        cmp     byte ptr [f43_ax],0
        je      f43_axdone
        mov     word ptr [ebp+F_EAX],ax
f43_axdone:
        jmp     i21_ok
f43_set:
        ; WHAT 43h CANNOT TOUCH STAYS: the directory and volume bits, and
        ; 40h and 80h, which DOS does not use and a disk may carry anyway.
        ; MS-DOS 6.22 clears the four bits and ORs the new ones in (DOS4SRC
        ; dos\finfo.asm).  This kept only the directory and volume bits,
        ; so any 4301h wiped the other two.  (7143h's CX can still have
        ; more than the four in it - attr_core lets it - hence the AND.)
        mov     al,[ebp+F_ECX]
        and     al,ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_ARCHIVE
        mov     ah,[esi+DE_ATTR]
        and     ah,NOT (ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_ARCHIVE)
        or      al,ah
        mov     [esi+DE_ATTR],al
        call    fat_dirupdate
        jc      f43_wrfail
        ; AND THE DRIVE IN AL AND AH, which is what MS-DOS 6.22 leaves in
        ; AX - 0202h on C:, measured on MS-DOS 6.22 (F24B, 2026-12-01).
        ; 4301h left the caller's AX.  Not 7143h's: Windows 95's is not
        ; known.
        cmp     byte ptr [f43_ax],0
        je      f43_setdone
        mov     al,[cur_vol]
        mov     ah,al
        mov     word ptr [ebp+F_EAX],ax
f43_setdone:
        call    loc_noshare             ; 59h's locus without SHARE
        jmp     i21_ok
f43_badfn:
        jmp     i21_unsup
f43_nofile:
        jmp     i21_enofile
f43_deny:
        jmp     i21_eaccess
f43_wrfail:
        mov     ax,ERR_ACCESS
        mov     dx,ERR_NOFILE           ; a refused write: 2, as MS-DOS 6.22
        jmp     i21_failcr              ; answers it (i21_failcr)
f43_nopath:
        jmp     i21_enopath
f43_notplain:
        cmp     byte ptr [rp_noname],0  ; a wildcard
        je      f43_nopath
        cmp     dword ptr [rp_cnt],0    ; a name that ends in "\"
        jne     f43_nopath
        cmp     byte ptr [f43_sub],0    ; the root: a directory to read,
        jne     f43_deny                ; and nothing to set (5)
        mov     eax,ATTR_DIR
        jmp     f43_got

;--- f43_drive - ESI -> a path.  CF if its "X:" is a letter with no drive
;--- behind it, which MS-DOS's TransPathSet finds without reading the
;--- disk (GetVisDrv, as 29h asks: FCB.INC).  No "X:" is the current
;--- drive, which is there.  Registers kept.
f43_drive:
        cmp     byte ptr [esi+1],':'
        jne     f43d_yes
        push    eax
        push    ebx
        mov     al,[esi]
        or      al,20h
        sub     al,'a'
        cmp     al,MAX_DRIVES
        jae     f43d_no
        call    drv_slot
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        jz      f43d_no
        pop     ebx
        pop     eax
f43d_yes:
        clc
        ret
f43d_no:
        pop     ebx
        pop     eax
        stc
        ret

f43_sub     db  0
f43_ax      db  0                       ; 1 for 43h, which answers in AX too
            db  0,0

;=====================================================================
; 71h - the Win95 long-file-name API.
;
;   7139h/3Ah/3Bh/41h/56h  MKDIR, RMDIR, CHDIR, delete, rename: the
;                      register layouts match the classic calls, and
;                      the classic handlers are LFN-transparent, so
;                      these dispatch straight onto them
;   7143h attributes   BL = 0 get -> CX / 1 set from CX, EDX -> path
;   7147h get cwd      DL = drive, ESI -> buffer (long names)
;   714Eh find first   EDX -> pattern path, EDI -> 318-byte record,
;                      CL = allowable attrs, CH = required attrs
;                      -> AX = find handle, CX = 0
;   714Fh find next    BX = handle, EDI -> record
;   7160h truename     CL = 0/1 the 8.3 form, 2 the long form
;   716Ch open/create  BX = mode, CX = attrs, DX = action, ESI -> path
;   71A0h volume info  EDI -> fs-name buffer, ECX = its size
;   71A1h find close   BX = handle
;
; Anything else answers AX = 7100h with CF - the documented "not
; supported" signature LFN-aware programs test.  Unlike 4Eh/4Fh,
; which parks its whole state in the caller's DTA, this find is
; HANDLE-based: the pattern lives in a kernel copy because the
; caller's buffer is long gone by the time find-next runs.  Matching
; is dual-namespace, Win95's way: the 8.3 pattern against the 8.3
; name, and the long pattern against the file's PRIMARY name - its
; LFN when it has one, its 8.3 rendered as text when it does not.
; Times are always returned in DOS date/time form (the SI format
; selector is ignored; our directory entries know nothing else).
;=====================================================================
FH_INUSE        EQU     0               ; db
FH_DRIVE        EQU     1               ; db - logical drive
FH_ISROOT       EQU     2               ; db
FH_ALLOW        EQU     3               ; db - CL of the 714Eh
FH_REQ          EQU     4               ; db - CH of the 714Eh
FH_P83          EQU     5               ; 11 bytes - the 8.3 pattern
FH_NEXT         EQU     16              ; dd - resume index
FH_DIR          EQU     20              ; dd - directory start
FH_PLEN         EQU     24              ; dd - long pattern length
FH_OWNER        EQU     28              ; dd - cur_own of the program that
                                        ; opened it, for the 4Ch sweep
FH_PLONG        EQU     32              ; the long pattern text
FH_SIZE         EQU     292             ; = 32 + LFN_MAX

fn71:
        cmp     byte ptr [lfn_on],0     ; LFN=OFF in CONFIG.SYS: the
        je      f71_unsup               ; whole family is absent - the
                                        ; authentic no-LFN answer
        mov     al,[ebp+F_EAX]
        cmp     al,39h                  ; the classic handlers are
        je      f71_j39                 ; LFN-transparent by design, so
        cmp     al,3Ah                  ; the 71h forms with identical
        je      f71_j3A                 ; register layouts just ARE
        cmp     al,3Bh                  ; them
        je      f71_j3B
        cmp     al,41h
        je      f71_j41
        cmp     al,43h
        je      f71_j43
        cmp     al,47h
        je      f71_j47
        cmp     al,4Eh
        je      fn714E
        cmp     al,4Fh
        je      fn714F
        cmp     al,56h
        je      f71_j56
        cmp     al,60h
        je      f71_j60
        cmp     al,6Ch
        je      f71_j6C
        cmp     al,0A0h
        je      fn71A0
        cmp     al,0A1h
        je      fn71A1
f71_unsup:
        mov     ax,7100h                ; "no such subfunction", the
        jmp     i21_fail                ; signature probes look for

f71_j39:
        jmp     fn39
f71_j3A:
        jmp     fn3A
f71_j3B:
        jmp     fn3B
f71_j41:
        jmp     fn41
f71_j43:
        jmp     fn7143
f71_j47:
        jmp     fn7147
f71_j56:
        jmp     fn56
f71_j60:
        jmp     fn7160
f71_j6C:
        jmp     fn716C

;--- 714Eh find first -------------------------------------------------
fn714E:
        mov     ecx,318                 ; every step, so it is measured
        call    cbuf_di                 ; once here, before a handle is
        jc      buf_deny                ; spent on it
        mov     esi,[ebp+F_EDX]         ; a net drive lists through the
        call    net_drive_num           ; redirector (AL = the net drive)
        jnc     net_lfn_find
        mov     ebx,[find_tblp]         ; a free handle first
        xor     ecx,ecx
        or      ebx,ebx
        jz      f7e_none                ; the table was never bought
f7e_slot:
        cmp     byte ptr [ebx+FH_INUSE],0
        je      f7e_have
        add     ebx,FH_SIZE
        inc     ecx
        cmp     ecx,FIND_MAX
        jb      f7e_slot
f7e_none:
        jmp     i21_enohandles
f7e_have:
        mov     [f71_hdl],ebx
        mov     [f71_hidx],ecx
        mov     eax,[cur_own]           ; whose it is, so 4Ch can take it
        mov     [ebx+FH_OWNER],eax      ; back from a program that never
                                        ; closed it

        mov     esi,[ebp+F_EDX]
        call    resolve_parent          ; the walk is LFN-transparent
        jc      f71_rpfail              ; its AX: path vs drive, as 4Eh
        mov     dword ptr [srch_long],0 ; find matches its own way
        mov     byte ptr [srch_lonly],0
        cmp     byte ptr [rp_noname],0
        jne     f71_nofile

        mov     ebx,[f71_hdl]
        mov     al,[cur_vol]
        mov     [ebx+FH_DRIVE],al
        mov     al,[ebp+F_ECX+1]        ; CH = required attributes
        mov     [ebx+FH_REQ],al
        mov     al,[ebp+F_ECX]          ; CL = allowable attributes
        mov     [ebx+FH_ALLOW],al
        ; CL 08H ALONE IS THE LABEL'S SEARCH, as 4Eh takes it: the label
        ; only, from the root (srch_labelonly).  It listed the files of
        ; the directory named until 2026-12-20 (FCB3.TXT A5).
        call    srch_labelonly
        jne     f7e_ctx
        or      byte ptr [ebx+FH_REQ],ATTR_VOLUME
        call    ctx_root
f7e_ctx:
        call    ctx_save                ; AL = isroot, EDX = start
        mov     [ebx+FH_ISROOT],al
        mov     [ebx+FH_DIR],edx
        mov     dword ptr [ebx+FH_NEXT],0

        push    esi                     ; the 8.3 half of the pattern
        push    edi
        mov     esi,OFFSET name_buf
        lea     edi,[ebx+FH_P83]
        mov     ecx,11
        rep     movsb
        pop     edi
        pop     esi

        ; the long half: the final component's raw text.  "*.*" is
        ; spelt "*" - Win95's own rewrite, or nothing dotless would
        ; ever match it.
        xor     ecx,ecx
        mov     esi,[rp_fptr]
        or      esi,esi
        jz      f7e_plset
        mov     ecx,[rp_flen]
        cmp     ecx,3
        jne     f7e_plcopy
        cmp     word ptr [esi],'.*'     ; "*." little-endian
        jne     f7e_plcopy
        cmp     byte ptr [esi+2],'*'
        jne     f7e_plcopy
        mov     ecx,1                   ; "*.*" -> "*"
f7e_plcopy:
        push    ecx
        push    esi
        push    edi
        lea     edi,[ebx+FH_PLONG]
        rep     movsb
        pop     edi
        pop     esi
        pop     ecx
f7e_plset:
        mov     [ebx+FH_PLEN],ecx

        test    byte ptr [ebp+F_ECX+1],NOT 40h ; CH: bits a device has not
        jnz     f7e_walk
        mov     esi,[ebp+F_EDX]
        call    find_dev                ; a device's name, in a directory
        jnc     f7e_dev                 ; that is there: as 4Eh finds it
f7e_walk:
        mov     byte ptr [f71_first],1
        jmp     f71_step
        ; THE DEVICE AS 4Eh ANSWERS IT (find_dev), in the long record, and a
        ; handle whose find-next walks the directory for the name and finds
        ; no file: 18.  Windows 98 SE answers so (KERN3.TXT, K3W.COM): CF
        ; clear, a handle, attribute 40h, the name as the long name and no
        ; short one, and 714Fh 18; a directory that is not there 3, and
        ; \DEV\ as 4Eh has it.
f7e_dev:
        call    lfn_devrec
        mov     edx,[f71_hdl]
        mov     byte ptr [edx+FH_INUSE],1
        mov     eax,[f71_hidx]
        mov     word ptr [ebp+F_EAX],ax
        mov     word ptr [ebp+F_ECX],0
        jmp     i21_ok

;--- lfn_devrec - the 318-byte record at F_EDI for the device find_dev
;--- found: attribute 40h, the three times now (DOS's date and time, as
;--- f7s_hit writes them), size 0, the name as the long name and the short
;--- one empty, as Windows 98 leaves it.  Registers kept.
lfn_devrec:
        pushad
        mov     edi,[ebp+F_EDI]
        push    edi
        xor     eax,eax
        mov     ecx,79
        rep     stosd
        stosw                           ; 79 * 4 + 2 = 318, zeroed
        pop     edi
        mov     byte ptr [edi],40h      ; a device
        call    get_dosdate
        shl     eax,16
        push    eax
        call    get_dostime
        pop     edx
        mov     dx,ax                   ; date high, time low
        mov     [edi+4],edx
        mov     [edi+0Ch],edx
        mov     [edi+14h],edx
        add     edi,2Ch                 ; the long name; the 8.3 one at
        call    dev_nameout             ; +130h stays empty
        popad
        ret

;--- 714Fh find next --------------------------------------------------
fn714F:
        mov     ecx,318
        call    cbuf_di
        jc      buf_deny
        movzx   ebx,word ptr [ebp+F_EBX]
        call    find_hptr
        jc      f71_badh
        cmp     byte ptr [ebx+FH_INUSE],0
        je      f71_badh
        mov     al,[ebx+FH_DRIVE]
        call    net_drive_present       ; a net find continues through the
        jnc     net_lfn_next            ; redirector (EBX = handle, AL = drive)
        mov     [f71_hdl],ebx
        mov     byte ptr [f71_first],0
        mov     al,[ebx+FH_DRIVE]
        call    vol_select
        jc      f71_nomore
        mov     al,[ebx+FH_ISROOT]
        mov     edx,[ebx+FH_DIR]
        call    ctx_restore

;--- the common walk --------------------------------------------------
f71_step:
        call    lfnw_reset
        mov     byte ptr [lfn_ok],0
        mov     edx,[f71_hdl]
        mov     ebx,[edx+FH_NEXT]
f7s_lp:
        call    dir_seek
        jc      f71_nomore
        mov     al,[esi]
        or      al,al
        jz      f71_nomore
        cmp     al,0E5h
        je      f7s_del
        mov     al,[esi+DE_ATTR]
        and     al,ATTR_LFN
        cmp     al,ATTR_LFN
        jne     f7s_real
        call    lfnw_frag
        jmp     f7s_next
f7s_del:
        call    lfnw_reset
        jmp     f7s_next
f7s_real:
        call    lfnw_seal
        ; attribute gate: bits outside allowable (read-only and
        ; archive always are) exclude it; required bits must be on
        mov     edx,[f71_hdl]
        mov     al,[esi+DE_ATTR]
        mov     ah,[edx+FH_ALLOW]
        or      ah,ATTR_READONLY OR ATTR_ARCHIVE
        not     ah
        and     al,ah
        and     al,3Fh
        jnz     f7s_next
        mov     al,[esi+DE_ATTR]
        mov     ah,[edx+FH_REQ]
        and     al,ah
        cmp     al,ah
        jne     f7s_next

        push    edi                     ; the 8.3 pattern first
        lea     edi,[edx+FH_P83]
        call    f71_m83
        pop     edi
        jnc     f7s_hit
        cmp     dword ptr [edx+FH_PLEN],0
        je      f7s_next
        ; the long pattern against the primary name
        push    esi
        push    edi
        cmp     byte ptr [lfn_ok],0
        jne     f7s_lname
        push    edi
        mov     edi,OFFSET f71_name     ; no LFN: its 8.3, as text
        call    name83_str
        pop     edi
        mov     edi,OFFSET f71_name
        jmp     short f7s_lmt
f7s_lname:
        mov     edi,OFFSET lfn_buf
f7s_lmt:
        lea     esi,[edx+FH_PLONG]
        mov     ecx,[edx+FH_PLEN]
        call    lfn_match
        pop     edi
        pop     esi
        jnc     f7s_hit
f7s_next:
        inc     ebx
        jmp     f7s_lp

;--- a hit: marshal the 318-byte record -------------------------------
f7s_hit:
        mov     edi,[ebp+F_EDI]
        push    edi                     ; zero it first
        xor     eax,eax
        mov     ecx,79
        rep     stosd
        stosw
        pop     edi

        movzx   eax,byte ptr [esi+DE_ATTR]
        mov     [edi],eax
        movzx   eax,word ptr [esi+DE_DATE]
        shl     eax,16
        mov     ax,[esi+DE_TIME]        ; date high, time low
        mov     [edi+4],eax             ; created = accessed = written:
        mov     [edi+0Ch],eax           ; FAT keeps only the one stamp
        mov     [edi+14h],eax
        mov     eax,[esi+DE_SIZE]
        mov     [edi+20h],eax

        push    edi                     ; the 8.3 name at +130h
        add     edi,130h
        call    name83_str
        pop     edi

        push    edi                     ; the long name at +2Ch - the
        add     edi,2Ch                 ; 8.3 again when there is none
        cmp     byte ptr [lfn_ok],0
        je      f7s_noln
        push    esi
        mov     esi,OFFSET lfn_buf
f7s_lcp:
        mov     al,[esi]
        mov     [edi],al
        inc     esi
        inc     edi
        or      al,al
        jnz     f7s_lcp
        pop     esi
        jmp     short f7s_named
f7s_noln:
        call    name83_str
f7s_named:
        pop     edi

        mov     edx,[f71_hdl]
        inc     ebx
        mov     [edx+FH_NEXT],ebx
        mov     byte ptr [edx+FH_INUSE],1
        cmp     byte ptr [f71_first],0
        je      f7s_done
        mov     eax,[f71_hidx]          ; find-first: hand out the
        mov     word ptr [ebp+F_EAX],ax ; handle
        mov     word ptr [ebp+F_ECX],0  ; no unicode conversions
f7s_done:
        jmp     i21_ok

f71_nofile:
        jmp     i21_enofile
f71_rpfail:
        test    byte ptr [ebp+F_ECX+1],NOT 40h  ; \DEV\NUL with no DEV
        jnz     f71_rperr                       ; directory: the device,
        call    find_devroot                    ; as 4Eh finds it
        jnc     f71_devroot
f71_rperr:
        jmp     i21_fail                ; AX = resolve_parent's - see f4E_rpfail
f71_devroot:
        mov     ebx,[f71_hdl]
        mov     byte ptr [ebx+FH_DRIVE],0FFh    ; no drive: 714Fh is 18
        jmp     f7e_dev
f71_nomore:
        cmp     byte ptr [f71_first],0
        je      f71_nm2
        jmp     i21_enofile           ; find-first: nothing at all
f71_nm2:
        mov     ax,12h                  ; find-next: no more files
        jmp     i21_fail
f71_badh:
        jmp     i21_ebadh

;--- 71A0h volume information -----------------------------------------
fn71A0:
        ; AN exFAT VOLUME SAYS SO, as Windows has it say: the root named
        ; at EDX ("D:\") picks the drive, and a program that asked about
        ; one gets "exFAT" for its filesystem's name.  Every other answer
        ; is the "FAT" it always was.
        call    f7a0_isex               ; CF clear: an exFAT drive
        jc      f7a0_fat
        mov     edi,[ebp+F_EDI]
        cmp     dword ptr [ebp+F_ECX],6
        jb      f7a0_nofs
        mov     eax,edi
        mov     ecx,6
        call    cbuf_ok
        jc      buf_deny
        mov     dword ptr [edi],'AFxe'          ; "exFAT",0
        mov     word ptr [edi+4],0054h
        jmp     short f7a0_nofs
f7a0_fat:
        mov     edi,[ebp+F_EDI]
        cmp     dword ptr [ebp+F_ECX],4
        jb      f7a0_nofs
        mov     eax,edi
        mov     ecx,4
        call    cbuf_ok
        jc      buf_deny
        mov     dword ptr [edi],00544146h       ; "FAT",0
f7a0_nofs:
        mov     word ptr [ebp+F_EBX],4002h      ; LFNs live here, and
        mov     word ptr [ebp+F_ECX],255        ; case is preserved
        mov     word ptr [ebp+F_EDX],260
        mov     word ptr [ebp+F_EAX],0
        jmp     i21_ok

; f7a0_isex - is the root at [EDX] on an exFAT volume?  CF clear if so.
;             Only "X:" at the front is looked at; anything else, or a
;             drive that will not mount, is not.
f7a0_isex:
        mov     esi,[ebp+F_EDX]
        mov     eax,esi
        mov     ecx,2
        call    cbuf_ok
        jc      f7ax_no
        mov     al,[cur_drive]          ; "\" alone is the default drive's
        cmp     byte ptr [esi+1],':'
        jne     f7ax_drv
        mov     al,[esi]
        or      al,20h
        sub     al,'a'
        cmp     al,MAX_DRIVES
        jae     f7ax_no
f7ax_drv:
        call    net_drive_present
        jnc     f7ax_no                 ; a share is not a volume here
        call    vol_select
        jc      f7ax_no
        cmp     byte ptr [vol_fs],FS_EXFAT
        jne     f7ax_no
        clc
        ret
f7ax_no:
        stc
        ret

;--- 71A1h find close -------------------------------------------------
fn71A1:
        movzx   ebx,word ptr [ebp+F_EBX]
        call    find_hptr
        jc      f71_badh
        mov     byte ptr [ebx+FH_INUSE],0
        jmp     i21_ok

;---------------------------------------------------------------------
; find_hptr - EBX = a find handle -> EBX = its entry.  CF if there is
;             no such handle.  Nothing else touched.
;---------------------------------------------------------------------
find_hptr:
        cmp     ebx,FIND_MAX
        jae     fhp_bad
        cmp     dword ptr [find_tblp],0
        je      fhp_bad
        imul    ebx,FH_SIZE
        add     ebx,[find_tblp]
        clc
        ret
fhp_bad:
        stc
        ret

;---------------------------------------------------------------------
; find_init - the handle table, out of the arena at boot.
;
; OUT OF THE ARENA AND NOT THE IMAGE, because the image has a ceiling:
; PMDOS.SYS must end below DOS_LIMIT and a table of 32 entries is 9K,
; most of what is left under it.  Four entries in the image was the
; old answer, and four is the depth of a tree ATTRIB /S can walk.
;
; Bought with cur_own ZEROED, for cache_addchunk's reason: arena_alloc
; stamps every block with [cur_own], 4Ch frees by owner, and owner 0 is
; the kernel's and is never swept.  No table means every 714Eh says
; "no handles", which is degraded and honest, not fatal.
;---------------------------------------------------------------------
find_init:
        pushad
        mov     ebx,FIND_MAX * FH_SIZE
        call    arena_sysalloc
        jc      fin_out
        mov     [find_tblp],eax
        mov     edi,eax
        xor     eax,eax
        mov     ecx,(FIND_MAX * FH_SIZE) / 4
        rep     stosd
fin_out:
        popad
        ret

;---------------------------------------------------------------------
; find_freeown - EDX = an owner id.  Every find handle it left open is
;                closed.  Everything preserved.
;
; A handle is a kernel-side record of a search in progress, and a
; program that ends without 71A1h - killed by ^C in the middle of a
; walk, say - would otherwise hold it until the next boot.  With four
; handles that was four programs; the sweep is what makes the table a
; resource and not a countdown.
;---------------------------------------------------------------------
find_freeown:
        pushad
        mov     ebx,[find_tblp]
        or      ebx,ebx
        jz      ffo_out
        mov     ecx,FIND_MAX
ffo_lp:
        cmp     byte ptr [ebx+FH_INUSE],0
        je      ffo_next
        cmp     [ebx+FH_OWNER],edx
        jne     ffo_next
        mov     byte ptr [ebx+FH_INUSE],0
ffo_next:
        add     ebx,FH_SIZE
        loop    ffo_lp
ffo_out:
        popad
        ret

;--- 7147h get current directory, the long form -----------------------
; DL = drive (0 = default, 1 = A:), ESI -> buffer.  47h style: no
; drive, no leading backslash, root = "".  The stored cwd is pure 8.3
; aliases (walk_to canonicalizes, deliberately), so the long rendering
; is DERIVED: walk the path from the root and collect each
; component's primary name.
fn7147:
        call    f73_dldrv               ; the caller's DL: 0 = default, 1 = A:
        jc      f747_bad
        mov     edx,1                   ; a share's is the driver's, in
        cmp     byte ptr [vol_fs],FS_NET        ; long names (NETFS.INC)
        je      net_getcwd

        ; seed the resolver arrays from the cwd: all 8.3, no long
        ; text, nothing stale left pointing anywhere
        mov     ecx,[cwd_cnt]
        mov     [rp_cnt],ecx
        push    esi
        push    edi
        mov     esi,OFFSET cwd_names
        mov     edi,OFFSET rp_names
        imul    ecx,11
        rep     movsb
        mov     edi,OFFSET rp_lptr
        xor     eax,eax
        mov     ecx,MAX_DEPTH
f747_zp:
        mov     dword ptr [edi],eax
        add     edi,4
        loop    f747_zp
        mov     edi,OFFSET rp_lflag
        mov     ecx,MAX_DEPTH
f747_zf:
        mov     [edi],al
        inc     edi
        loop    f747_zf
        pop     edi
        pop     esi

        mov     ecx,LFN_MAX
        call    cbuf_si
        jc      buf_deny
        mov     [prd_out],eax
        add     eax,LFN_MAX-1           ; 260 bytes is what the LFN API
        mov     [prd_lim],eax           ; promises here, NUL included
        mov     byte ptr [prd_mode],1
        mov     byte ptr [prd_strict],0
        call    path_render
        jc      f747_np
        jmp     i21_ok
f747_bad:
        jmp     i21_ebaddrv
f747_np:
        jmp     i21_fail                ; AX from path_render

;--- 7160h truename ---------------------------------------------------
; CL = 0 canonical, 1 the 8.3 form (the same thing here - canonical
; IS 8.3), 2 the long form.  ESI -> path, EDI -> the caller's buffer.
;
; WINDOWS 98'S ANSWERS, measured 2026-12-07 (NAMES.TXT): CL = 1 and 2
; name only what is there - a last component that is not is 3, and one
; holding a wildcard 2 (this rendered both as typed); a device is
; "D:/NAME" in any directory (this said C:\TN\NUL); a "\" on the end is
; kept, after a file's name too (this dropped it); " : < > | and the
; control characters are 2 in the last component, 3 before it.  CL = 0
; does not walk at all (path_canon): every typed component but the last
; in capitals, in full, the last as typed, whether or not any of it is
; there - "C:\TN\LONG DIRECTORY NAME\long file name.txt".  Until then CL
; = 0 walked as CL = 1 does.  A program that asks whether two spellings
; name one file has to ask CL = 1, which walks (DOSSHELL's same_file
; does; NAMES.TXT, Q6).
fn7160:
        mov     al,[ebp+F_ECX]
        cmp     al,2
        ja      f760_bad
        xor     ah,ah
        cmp     al,2
        jne     f760_m
        mov     ah,1
f760_m:
        mov     [prd_mode],ah
        or      al,al                   ; CL = 1 and 2: the last component
        setnz   byte ptr [prd_strict]   ; must be there (path_render)
        mov     ecx,LFN_MAX             ; 260 bytes; this keeps the 260
        call    cbuf_di                 ; bytes out of the kernel
        jc      buf_deny
        mov     esi,[ebp+F_ESI]
        call    net_drive_num           ; a share's names are the server's:
        jnc     f760_net                ; the driver says (NETFS.INC)
        mov     esi,[ebp+F_ESI]
        call    dev_find
        jc      f760_file
        mov     esi,[ebp+F_ESI]
        mov     edi,[ebp+F_EDI]
        call    dev_trname
        jmp     i21_ok
f760_file:
        mov     esi,[ebp+F_ESI]
        call    resolve_core
        jc      f760_err
        xor     ah,ah                   ; a long name's characters
        call    rp_chkall
        jc      f760_err
        mov     edi,[ebp+F_EDI]
        mov     al,[cur_vol]
        add     al,'A'
        mov     [edi],al
        mov     byte ptr [edi+1],':'
        mov     byte ptr [edi+2],'\'
        add     edi,3
        mov     [prd_out],edi
        mov     eax,[ebp+F_EDI]         ; the drive and backslash came
        add     eax,LFN_MAX-1           ; out of the same 260 bytes
        mov     [prd_lim],eax
        cmp     byte ptr [prd_strict],0 ; CL = 0: the text, not the disk
        jne     f760_walk
        call    path_canon
        jmp     short f760_rendered
f760_walk:
        call    path_render
f760_rendered:
        jc      f760_err
        cmp     byte ptr [rp_noname],0  ; a "\" on the end stays on
        je      f760_ok
        cmp     dword ptr [rp_cnt],0    ; (the root has its own)
        je      f760_ok
        mov     edi,[prd_out]
        cmp     edi,[prd_lim]
        jae     f760_long
        mov     word ptr [edi],'\'      ; '\' and the NUL
f760_ok:
        jmp     i21_ok
f760_long:
        mov     ax,ERR_NOPATH           ; as path_render says it
        jmp     i21_fail
f760_bad:
        jmp     i21_unsup
f760_err:
        jmp     i21_fail
f760_net:
        mov     ecx,LFN_MAX             ; checked above
        movzx   edx,byte ptr [prd_mode] ; 1: CL=2, the long form
        jmp     net_canon

;---------------------------------------------------------------------
; path_canon - 7160h CL = 0 as Windows 98 answers it (measured 2026-12-
; 07): rp_names[0..rp_cnt-1] written at [prd_out] from the TEXT, with
; nothing looked up - each typed component in capitals (nls_uplong) and
; in full, but the last, which stays as typed unless a "\" follows it;
; a component the current directory seeded, which has no text, as its
; 8.3 name.  Separated by '\' and ended by a NUL, [prd_out] left on the
; NUL; CF with AX = ERR_NOPATH when it will not fit before [prd_lim].
;---------------------------------------------------------------------
path_canon:
        pushad
        mov     edi,[prd_out]
        xor     edx,edx
pcn_lp:
        cmp     edx,[rp_cnt]
        jae     pcn_done
        or      edx,edx                 ; a separator before every
        jz      pcn_nosep               ; component but the first
        cmp     edi,[prd_lim]
        jae     pcn_long
        mov     byte ptr [edi],'\'
        inc     edi
pcn_nosep:
        mov     esi,[rp_lptr+edx*4]
        or      esi,esi
        jnz     pcn_text
        mov     eax,[prd_lim]           ; seeded: its 8.3 name, up to
        sub     eax,edi                 ; twelve characters
        cmp     eax,12
        jb      pcn_long
        mov     esi,edx
        imul    esi,11
        add     esi,OFFSET rp_names
        call    name83_put
        jmp     short pcn_next
pcn_text:
        mov     ecx,[rp_llen+edx*4]
        mov     bl,1                    ; BL = 1: in capitals
        mov     eax,[rp_cnt]
        dec     eax
        cmp     edx,eax
        jne     pcn_copy
        cmp     byte ptr [rp_noname],0
        jne     pcn_copy
        xor     bl,bl                   ; the last name: as typed
pcn_copy:
        jecxz   pcn_next
pcn_ch:
        cmp     edi,[prd_lim]
        jae     pcn_long
        mov     al,[esi]
        or      bl,bl
        jz      pcn_put
        call    nls_uplong
pcn_put:
        mov     [edi],al
        inc     esi
        inc     edi
        loop    pcn_ch
pcn_next:
        inc     edx
        jmp     pcn_lp
pcn_done:
        mov     byte ptr [edi],0
        mov     [prd_out],edi
        popad
        clc
        ret
pcn_long:
        popad
        mov     ax,ERR_NOPATH
        stc
        ret

;---------------------------------------------------------------------
; path_render - walk rp_names[0..rp_cnt-1] from the volume root and
; write each component at [prd_out] (advanced as it goes), separated
; by '\', NUL-terminated.  [prd_mode] = 0 renders every component as
; its 8.3 alias, 1 as its primary name (the LFN when it wears one).
; A final component that does not exist, or holds wildcards, renders
; from what was typed instead - or, with [prd_strict] set (7160h CL = 1
; and 2), is CF with AX = ERR_NOPATH or ERR_NOFILE.  Intermediates must
; exist as directories: CF with AX = ERR_NOPATH otherwise.
;---------------------------------------------------------------------
; [prd_lim] IS ONE PAST THE LAST BYTE THE TEXT MAY OCCUPY, and the
; terminating NUL is allowed to land exactly on it.  Every caller sets
; it, and the reason it exists is not the raised MAX_DEPTH - it is that
; NOTHING HERE HAS EVER CHECKED.  7160h and 7147h render LONG names,
; up to 259 characters each, into a buffer the LFN API says is 260 for
; the whole path: eight of those was already four times the buffer, and
; the only thing that stopped it being found is that nobody nests long
; names deeply.  Raising the depth to 32 would have made a latent
; overrun of somebody else's memory into a likely one, so it is closed
; here rather than made larger.
;
; The failure path restores ESP from [prd_sp] because the checks sit at
; three different stack depths - inside the pushad, inside a "push edi",
; and inside "push edi / push esi" - and a bound that has to be
; unwound three different ways is a bound that will be got wrong the
; next time a branch is added.  path_render already keeps its whole
; working state in globals and is already not re-entrant, so one saved
; stack pointer costs nothing it had not already spent.
path_render:
        pushad
        mov     [prd_sp],esp
        call    ctx_root
        xor     edx,edx
prd_lp:
        cmp     edx,[rp_cnt]
        jae     prd_done
        or      edx,edx                 ; a separator before every
        jz      prd_nosep               ; component but the first
        mov     edi,[prd_out]
        cmp     edi,[prd_lim]
        jae     prd_toolong
        mov     byte ptr [edi],'\'
        inc     edi
        mov     [prd_out],edi
prd_nosep:
        mov     edi,edx
        imul    edi,11
        add     edi,OFFSET rp_names

        mov     eax,[rp_cnt]            ; a wildcarded FINAL component
        dec     eax                     ; is never looked up - truename
        cmp     edx,eax                 ; keeps the wildcards
        jne     prd_mid
        call    chk_wild
        jc      prd_wild
prd_mid:
        call    rp_armlong              ; the long text, alone when the
                                        ; 8.3 rendering lost something
                                        ; (PATH.INC)
        mov     byte ptr [srch_attr],ATTR_DIR
        xor     ebx,ebx
        call    fat_search
        jc      prd_miss

        ; append the primary name in long mode, the alias otherwise
        push    edi
        mov     edi,[prd_out]
        cmp     byte ptr [prd_mode],0
        je      prd_as83
        cmp     byte ptr [lfn_ok],0
        je      prd_as83
        push    esi
        mov     esi,OFFSET lfn_buf
prd_lcp:
        mov     al,[esi]
        or      al,al
        jz      prd_lcpd
        cmp     edi,[prd_lim]
        jae     prd_toolong
        mov     [edi],al
        inc     esi
        inc     edi
        jmp     short prd_lcp
prd_lcpd:
        pop     esi
        jmp     short prd_app
prd_as83:
        call    prd_room13              ; name83_str writes up to 12
        call    name83_str              ; characters and a NUL
prd_a83:
        cmp     byte ptr [edi],0        ; advance over what it wrote
        je      prd_app
        inc     edi
        jmp     short prd_a83
prd_app:
        mov     [prd_out],edi
        pop     edi

        mov     eax,[rp_cnt]            ; done when that was the last
        dec     eax
        cmp     edx,eax
        je      prd_done
        test    byte ptr [esi+DE_ATTR],ATTR_DIR
        jz      prd_np                  ; a file mid-path
        call    de_getclus
        or      eax,eax
        jz      prd_root
        call    ctx_chain
        jmp     short prd_step
prd_root:
        call    ctx_root
prd_step:
        inc     edx
        jmp     prd_lp

prd_miss:
        mov     eax,[rp_cnt]            ; only the FINAL component may
        dec     eax                     ; be missing - and not even that
        cmp     edx,eax                 ; when [prd_strict] says (7160h
        jne     prd_np                  ; CL = 1 and 2, as Windows 98: 3)
        cmp     byte ptr [prd_strict],0
        jne     prd_np
        jmp     short prd_astyped
prd_wild:
        cmp     byte ptr [prd_strict],0 ; a wildcarded final component:
        je      prd_astyped             ; as typed, or 2 when strict
        mov     esp,[prd_sp]
        popad
        mov     ax,ERR_NOFILE
        stc
        ret
prd_astyped:
        ; render the typed text when we still have it, else the pattern
        push    edi                     ; EDI -> the 11-byte pattern
        mov     eax,[rp_lptr+edx*4]
        or      eax,eax
        jnz     prd_typed
        mov     esi,edi
        mov     edi,[prd_out]
        call    prd_room13
        call    name83_str
prd_pad:
        cmp     byte ptr [edi],0
        je      prd_tfin
        inc     edi
        jmp     short prd_pad
prd_typed:
        mov     esi,eax
        mov     ecx,[rp_llen+edx*4]
        mov     edi,[prd_out]
        mov     eax,[prd_lim]           ; the typed text is copied
        sub     eax,edi                 ; wholesale, so its length is
        cmp     eax,ecx                 ; checked wholesale too
        jb      prd_toolong
prd_tcp:
        or      ecx,ecx
        jz      prd_tfin
        mov     al,[esi]
        mov     [edi],al
        inc     esi
        inc     edi
        dec     ecx
        jmp     short prd_tcp
prd_tfin:
        mov     [prd_out],edi
        pop     edi

prd_done:
        mov     edi,[prd_out]
        mov     byte ptr [edi],0
        popad
        clc
        ret
prd_np:
        popad
        mov     ax,ERR_NOPATH
        stc
        ret

;--- the answer will not fit in the buffer the caller promised.  The
;--- path is not wrong, so this is not ERR_NOPATH in spirit - but it
;--- is the only error 60h/7160h have ever been able to return, and a
;--- caller that gets it back and shortens its question is doing the
;--- right thing.  The alternative is a truncated path, which LOOKS
;--- like an answer and names a different file.
prd_toolong:
        mov     esp,[prd_sp]
        popad
        mov     ax,ERR_NOPATH
        stc
        ret

;--- prd_room13 - EDI is about to have name83_str written at it, which
;--- is up to twelve characters and a NUL.  Take the whole thirteen or
;--- do not start: a check per byte would leave half a name behind.
prd_room13:
        push    eax
        mov     eax,[prd_lim]
        sub     eax,edi
        cmp     eax,12
        pop     eax
        jb      prd_toolong
        ret

;--- 716Ch open or create, long-name aware ----------------------------
; BX = mode (the low 3 bits honoured), CX = attributes for a creation,
; DX = action: bit 0 open-if-exists, bit 1 truncate-if-exists, bit 4
; create-if-missing.  ESI -> path.  DI (the alias hint) is ignored -
; aliases are the kernel's business here.
; -> AX = handle, CX = 1 opened / 2 created / 3 truncated - MS-DOS's
; ACTION_* (DOS4SRC inc/filemode.inc).  Until 2026-11-26 2 and 3 were
; the other way round.
;
; Composed out of 3Dh and 3Ch: the classic handlers are CALLED on the
; current frame - their i21_ok/i21_fail tails just RET back here -
; with the path staged in F_EDX, which is restored afterwards so the
; caller's DX comes home intact.
fn716C:
        call    sft_room                ; a table entry first, before the
        jc      i21_fail                ; mode and the name: 4 (sft_room)
        ; ACCESS 3 TO 15 AND SHARING 5-7 ARE AN OPEN'S TO REFUSE, with 12
        ; as 3Dh: an open action (DL bit 0), found or not, and a device,
        ; which is always opened.  A create or a replace makes the file
        ; with them, as 6.22's (DOS4SRC dos\file.asm, $Extended_Open:
        ; only $Open2 asks; measured, RM66.TXT round 4 R4.2).  Every
        ; action was 12 until 2026-12-24 (AFTER-REVIEW item 65 RN13).
        ; ON A SHARE f6c_net judges BL, and access 3 goes to the server,
        ; as Windows for Workgroups' redirector sends it (RN25); it was
        ; 12 here until 2026-12-24.
        test    byte ptr [ebp+F_EDX],1
        jz      f6c_any
        call    f6c_okmode
        jnc     f6c_any
        mov     esi,[ebp+F_ESI]         ; a share's: f6c_net judges, but
        cmp     byte ptr [esi],0        ; "" stays 12, as it was
        je      f3D_deny
        call    net_drive_file
        jc      f3D_deny
f6c_any:
        mov     eax,[ebp+F_EDX]
        mov     [f6c_dx],eax

        mov     esi,[ebp+F_ESI]         ; a net drive opens through the
        cmp     byte ptr [esi],0        ; redirector, by the action code
        je      f3D_noname              ; (AL = the net drive); "" is 2
        call    net_drive_file
        jnc     f6c_net

        ; A device short-circuits the whole exists/create/truncate
        ; question: it is always there, it is never truncated, and
        ; 3Dh already knows how to open one.
        mov     esi,[ebp+F_ESI]
        call    dev_find
        jc      f6c_look
        mov     byte ptr [f6c_act],1    ; (fn3D refuses the modes it must)
        mov     al,[ebp+F_EBX]          ; the whole byte: 3Dh keeps the
        mov     [ebp+F_EAX],al          ; sharing bits for SHARE.INC
        mov     eax,[ebp+F_ESI]
        mov     [ebp+F_EDX],eax
        call    fn3D
        jmp     f6c_fin

f6c_look:
        mov     esi,[ebp+F_ESI]         ; does it exist?
        cmp     byte ptr [esi],0        ; "" names nothing: 2
        je      f6c_nofile
        call    oc_lastwild             ; a wildcard: 2, wherever it is
        jc      f6c_nofile
        call    resolve_parent
        jc      f6c_path                ; 3, as open_core answers it
        call    rp_plain                ; one name, and no wildcard in it
        jc      f6c_plain
        call    fat_srchname
        jc      f6c_miss
        test    byte ptr [esi+DE_ATTR],ATTR_DIR
        jnz     f6c_deny                ; a directory wears that name

        test    byte ptr [ebp+F_EDX],2  ; truncate wins over open
        jnz     f6c_trunc
        test    byte ptr [ebp+F_EDX],1
        jz      f6c_exists
        mov     byte ptr [f6c_act],1    ; open in place: 3Dh wants the
        mov     al,[ebp+F_EBX]          ; mode in AL, the path in EDX -
        mov     [ebp+F_EAX],al          ; sharing bits included
        mov     eax,[ebp+F_ESI]
        mov     [ebp+F_EDX],eax
        call    fn3D
        jmp     short f6c_fin
f6c_trunc:
        mov     byte ptr [f6c_act],3            ; replaced
        jmp     short f6c_creat
f6c_miss:
        test    byte ptr [ebp+F_EDX],10h
        jz      f6c_nofile
        mov     byte ptr [f6c_act],2            ; created
f6c_creat:
        movzx   eax,byte ptr [ebp+F_EBX]
        mov     cl,al                   ; sharing 5 and 6 are judged as
        and     cl,OM_SHARE             ; compatibility, as the box judges
        cmp     cl,OM_NETFCB            ; them: SHARE.INC's table has no
        je      f6c_smode               ; row for either (7 is share_gom's)
        call    om_badshare
        jnc     f6c_smode
        and     al,NOT OM_SHARE
f6c_smode:
        mov     [open_share],eax        ; a create in the mode asked for
        mov     byte ptr [create_new],0
        mov     eax,[ebp+F_ESI]         ; 3Ch takes the path from EDX;
        mov     [ebp+F_EDX],eax         ; F_ECX already holds our CX,
        call    f3C_go2                 ; which IS the attributes
f6c_fin:
        mov     eax,[f6c_dx]            ; the caller's DX, back in place
        mov     [ebp+F_EDX],eax
        test    dword ptr [ebp+F_FLAGS],FL_CF
        jnz     f6c_out                 ; failed: AX is the error
        movzx   eax,byte ptr [f6c_act]
        mov     word ptr [ebp+F_ECX],ax
        cmp     byte ptr [f6c_act],1    ; a created or truncated handle
        je      f6c_out                 ; honours the asked-for mode
        movzx   ebx,word ptr [ebp+F_EAX]
        call    sft_get
        jc      f6c_out
        mov     eax,[open_share]        ; BL, as f6c_creat judged it
        mov     [esi+SFT_SHARE],eax
        ; THE ACCESS IS BL'S LOW FOUR BITS, and a read is refused only to
        ; 1 and a write only to 0 (fn3F, fn40), as MS-DOS 6.22's
        ; DOS_Read and DOS_Write ask (DOS4SRC dos\disk.asm: access_mask;
        ; measured, KC61.TXT round 9, R9-6).  Bits 0 and 1 alone until
        ; 2026-12-24: BL 04h or 08h made a handle that could not write,
        ; 05h or 09h one that could not read (AFTER-REVIEW item 65 RN26).
        and     eax,0Fh
        mov     [esi+SFT_MODE],eax
f6c_out:
        ret
f6c_exists:
        mov     ax,ERR_EXISTS
        jmp     i21_fail
f6c_nofile:
        jmp     i21_enofile
f6c_deny:
        jmp     i21_eaccess
f6c_path:
        call    oc_nopath
        jmp     i21_fail
f6c_plain:
        call    oc_notplain
        jmp     i21_fail

; A SHARE'S 6Ch SENDS AN ACCESS OF 3 TO THE SERVER, as Windows for
; Workgroups' redirector sends BL (BL6C, measured 2026-12-24): the file
; is made or emptied, and the handle reads but does not write (5, SMBFS's
; do_write).  An access of 4 to 15 (bit 2 or 3) is 12, as that
; redirector or its server answers it, and so is a sharing of 5 to 7,
; the redirector's own answer.  net_lopen sends access bits 0 and 1
; alone.  Until 2026-12-24 access 3 was 12 here too (f6c_okmode), and
; BL 04h or 08h made a file for reading.
f6c_net:
        test    byte ptr [ebp+F_EBX],0Ch ; access 4-15
        jnz     f3D_deny
        push    eax
        mov     al,[ebp+F_EBX]
        call    om_badshare             ; CF: sharing 5-7
        pop     eax                     ; (POP keeps the flags)
        jc      f3D_deny
        jmp     net_lopen               ; (AL, the drive, kept)

;--- f6c_okmode - CF if BL holds no mode an open can be made in: access
;--- 3 to 15 (the low four bits, RN25), or sharing 5, 6 or 7 (3Dh's
;--- 12).  Everything kept.
f6c_okmode:
        push    eax
        mov     al,[ebp+F_EBX]
        call    om_badshare             ; CF: sharing 5-7
        jc      fom_out
        and     al,0Fh
        cmp     al,3                    ; CF for 0-2, so...
        cmc                             ; ...CF for 3 to 15
fom_out:
        pop     eax
        ret

;---------------------------------------------------------------------
; f71_m83 - the classic 11-byte compare: EDI = pattern ('?' wild),
;           ESI = name.  CF clear on a match.  Preserves everything.
;---------------------------------------------------------------------
f71_m83:
        push    eax
        push    ecx
        push    esi
        push    edi
        mov     ecx,11
f7m_lp:
        mov     al,[edi]
        cmp     al,'?'
        je      f7m_w
        cmp     al,[esi]
        jne     f7m_no
f7m_w:
        inc     esi
        inc     edi
        loop    f7m_lp
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        clc
        ret
f7m_no:
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; name83_str - render the 11-byte name at ESI as "NAME.EXT", ASCIIZ,
;              at EDI.  Preserves everything.
;---------------------------------------------------------------------
name83_str:
        push    eax
        push    edi
        call    name83_put
        mov     byte ptr [edi],0
        pop     edi
        pop     eax
        ret

;---------------------------------------------------------------------
; name83_put - the same name with no NUL: EDI comes back just past its
;              last character, for a caller that goes on writing.  AL
;              is used; ESI and everything else are kept.
;
; THE ONE PLACE AN 8.3 FIELD BECOMES "NAME.EXT".  4Eh's answer, each
; component of a current directory, an FCB's name and exFAT's alias
; each had this loop written out, because name83_str could not say
; where the text ended.
;---------------------------------------------------------------------
name83_put:
        push    ebx
        push    ecx
        mov     ecx,8                   ; how much of each part shows is
        call    n83_part                ; n83_part's to say (PATH.INC),
        xor     ebx,ebx                 ; which names_len asks as well
n83_n:
        cmp     ebx,ecx
        jae     n83_dot
        mov     al,[esi+ebx]
        mov     [edi],al
        inc     edi
        inc     ebx
        jmp     short n83_n
n83_dot:
        push    esi
        add     esi,8
        mov     ecx,3
        call    n83_part
        pop     esi
        jecxz   n83_z
        mov     byte ptr [edi],'.'
        inc     edi
        xor     ebx,ebx
n83_e:
        cmp     ebx,ecx
        jae     n83_z
        mov     al,[esi+ebx+8]
        mov     [edi],al
        inc     edi
        inc     ebx
        jmp     short n83_e
n83_z:
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; lfn_match - does the long pattern match the name?
;   ESI = pattern text, ECX = its length, EDI = ASCIIZ name
;   '*' = any run; '?' = one character, or none at a dot or the end
;   (and never the dot itself); letters fold case.  CF clear = match.
;   Recursive on '*'.
;---------------------------------------------------------------------
lfn_match:
        or      ecx,ecx
        jz      lm_pend
        mov     al,[esi]
        cmp     al,'*'
        je      lm_star
        cmp     al,'?'
        je      lm_q
        mov     ah,[edi]
        or      ah,ah
        jz      lm_no                   ; name over, pattern is not
        call    nls_uplong
        xchg    al,ah
        call    nls_uplong
        cmp     al,ah
        jne     lm_no
lm_step:
        inc     esi
        inc     edi
        dec     ecx
        jmp     lfn_match
lm_q:
        mov     ah,[edi]
        or      ah,ah
        jz      lm_qnone                ; at the end: matches nothing
        cmp     ah,'.'
        jne     lm_step                 ; ordinary: eat one character
lm_qnone:
        inc     esi                     ; parked at a dot: the '?' just
        dec     ecx                     ; evaporates
        jmp     lfn_match
lm_star:
        inc     esi                     ; past the '*' itself
        dec     ecx
lm_star1:
        push    esi
        push    edi
        push    ecx
        call    lfn_match               ; try every suffix, shortest
        pop     ecx                     ; first
        pop     edi
        pop     esi
        jnc     lm_yes
        cmp     byte ptr [edi],0
        je      lm_no
        inc     edi
        jmp     short lm_star1
lm_pend:
        cmp     byte ptr [edi],0        ; both ended = match
        jne     lm_no
lm_yes:
        clc
        ret
lm_no:
        stc
        ret

; 71h find state
f71_hdl     dd  0                       ; current handle, while working
f71_hidx    dd  0                       ; its index (the AX we hand out)
f71_first   db  0                       ; this walk is a find-FIRST
            db  0,0,0
f71_name    db  16 dup(0)               ; short name rendered as text
find_tblp   dd  0                       ; FIND_MAX entries, in the arena -
                                        ; see find_init

; 71h write-side state
f6c_dx      dd  0                       ; 716Ch: the caller's DX parked
f6c_act     db  0                       ; ...and the action taken
prd_mode    db  0                       ; path_render: 1 = long names
prd_strict  db  0                       ; ...and 1 = the last must be there
            db  0
prd_out     dd  0                       ; path_render's output cursor
prd_lim     dd  0                       ; ...and one past its last byte
prd_sp      dd  0                       ; ...and the stack to come back to

;=====================================================================
; SFT management
;=====================================================================
sft_init:
        push    eax
        push    ecx
        push    edi
        mov     edi,OFFSET sft_tbl
        xor     eax,eax
        mov     ecx,(MAX_HANDLES * SFT_LEN) / 4
        rep     stosd

        ; handles 0,1,2 = CON, stamped with the boot's time and date
        ; (sft_devstamp), for reading and writing: 3Fh and 40h ask
        ; (2026-12-24, AFTER-REVIEW item 65 RN26)
        push    esi
        mov     esi,OFFSET sft_tbl
        mov     ecx,3
si_std:
        mov     dword ptr [esi+SFT_FLAGS],SFTF_INUSE OR SFTF_DEVICE
        mov     dword ptr [esi+SFT_MODE],OM_RDWR
        call    sft_devstamp
        add     esi,SFT_LEN
        loop    si_std
        pop     esi
        pop     edi
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; sft_get - EBX = handle -> ESI = table entry.  CF if bad or unused.
; sft_getbx - the same for the handle in the caller's BX.  EBX = the
;             slot.
;
; A 32-bit program's 0-2 are the slots d32_map names: themselves,
; except while a DOS program has started it, when they are the DOS
; program's own (VDM.INC, vdm_d32).  Only the 32-bit program's own
; call is turned: a DOS program's BX is a slot already by now
; (jft_pre), and so is the kernel's.
;---------------------------------------------------------------------
sft_getbx:
        movzx   ebx,word ptr [ebp+F_EBX]
        cmp     ebx,3
        jae     sft_get
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     sft_get
        movzx   ebx,byte ptr [d32_map+ebx]
sft_get:
        cmp     ebx,MAX_HANDLES
        jae     sg_bad
        mov     esi,ebx
        imul    esi,SFT_LEN
        add     esi,OFFSET sft_tbl
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jz      sg_bad
        clc
        ret
sg_bad:
        stc
        ret

;---------------------------------------------------------------------
; sft_find - the entry sft_new would claim.  -> EBX = its slot, ESI =
;            the entry; CF if the table is full.  Nothing is changed.
; sft_room - CF and AX = ERR_NOHANDLES if the table is full; the rest
;            kept.
;
; AN OPEN OR A CREATE ASKS sft_room FIRST, before the name is looked up
; and before the directory is touched, as MS-DOS takes its table entry
; before it reads the path (DOS4SRC dos\file.asm, AccessFile: SFNFree,
; then JFNFree, then TransPath; 6Ch and 5Ah go the same way).  With the
; table full, MS-DOS 6.22 answers 3Ch, 5Bh, 3Dh, 5Ah and every 6Ch
; action with 4 and leaves the disk as it was, a missing name included
; (measured, KC61.TXT round 3).  create_core asked only after it had
; emptied the file or made the new entry, and 3Dh of a missing name
; said 2: 3Ch, 6Ch, 716Ch and an FCB's 16h emptied a file and failed,
; and 5Bh, 5Ah, 6Ch and 16h left a new one behind (AFTER-REVIEW item 65
; LN12).
;
; AN FCB'S FILE (fq_tab) TAKES ONE PAST THEM, in the FCB table's slots
; (FCB.INC, fcb_tabroom): an FCB takes no handle and a handle no FCB's
; entry, as on MS-DOS.
;---------------------------------------------------------------------
sft_find:
        push    eax
        mov     ebx,3                   ; never hand out the std handles
        mov     eax,[files_max]         ; ...and only as many as FILES= said,
        add     eax,STD_EXTRA           ; with the STD_EXTRA (PMDOS.INC)
        cmp     byte ptr [fq_tab],0
        je      sff_lp
        call    fcb_tabroom             ; -> EBX, EAX: the FCB table's
        jc      sff_full
sff_lp:
        cmp     ebx,eax
        jae     sff_full
        mov     esi,ebx
        imul    esi,SFT_LEN
        add     esi,OFFSET sft_tbl
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jnz     sff_next
        ; NOR ONE A DOS PROGRAM'S TABLE STILL NAMES: a slot taken away by
        ; a disk change (sft_dropdrv) keeps its table entries and their
        ; count until they are closed.  Handed out again, the new file
        ; had the old entries' count on it, and its last close only took
        ; that count down: the file stayed open, and a delete of it was
        ; a sharing violation (H57.TXT section 14, B3).
        cmp     byte ptr [jft_ref+ebx],0
        je      sff_have
sff_next:
        inc     ebx
        jmp     short sff_lp
sff_have:
        pop     eax
        clc
        ret
sff_full:
        pop     eax
        stc
        ret

sft_room:
        push    ebx
        push    esi
        call    sft_find
        pop     esi
        pop     ebx
        jnc     srm_out
        mov     ax,ERR_NOHANDLES
srm_out:
        ret

;---------------------------------------------------------------------
; sft_new - claim a free entry.  -> AX = handle, ESI = entry.  CF if
;           the table is full.
;---------------------------------------------------------------------
sft_new:
        push    ebx
        call    sft_find
        jc      sn_full
        call    share_release           ; nothing may still name this slot
        ; stamp the owner NOW, at the one place a handle is ever
        ; claimed, so that termination can tell whose it was
        mov     eax,[cur_own]
        mov     [esi+SFT_OWNER],eax

        ; and a claim id, for the same reason one line up: this is the
        ; only moment at which an entry becomes a different file, so it
        ; is the only place that can say so.  An FCB holds the id of
        ; the entry it was opened on and compares it before believing
        ; its own cached index - see fcb_bind, which is the only reader.
        ; Zero is never handed out, so a zeroed FCB cannot match.
        mov     eax,[sft_nextstamp]
        mov     [esi+SFT_STAMP],eax
        inc     eax
        and     eax,0FFFFh              ; the FCB has sixteen bits for it
        jnz     sn_stamped
        inc     eax                     ; and zero stays reserved
sn_stamped:
        mov     [sft_nextstamp],eax
        mov     dword ptr [esi+SFT_FCBLRU],0    ; a handle, until an FCB
                                                ; says otherwise
        mov     dword ptr [esi+SFT_XRUN],0      ; a FAT chain and all of it
        mov     dword ptr [esi+SFT_XVDL],0      ; valid, until exFAT says not
        mov     byte ptr [esi+SFT_NAME],0       ; no name, until the open
                                                ; says one (sft_setname)
        mov     ax,bx
        pop     ebx
        clc
        ret
sn_full:
        pop     ebx
        stc
        ret

;---------------------------------------------------------------------
; sft_count - AL = a logical drive (0 = A:).  -> ECX = the entries of
;             the table open on a file there, any program's, handles
;             and FCBs alike; a device is no drive's.  Everything else
;             kept.  F1h AL=2Eh answers with it, and a mount is not let
;             go while it is not 0 (img_anyopen).
;---------------------------------------------------------------------
sft_count:
        push    eax
        push    edx
        push    esi
        movzx   edx,al                  ; SFT_DRIVE is a DWORD
        mov     esi,OFFSET sft_tbl
        mov     eax,MAX_HANDLES
        xor     ecx,ecx
scnt_lp:
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jz      scnt_next
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jnz     scnt_next
        cmp     edx,[esi+SFT_DRIVE]
        jne     scnt_next
        inc     ecx
scnt_next:
        add     esi,SFT_LEN
        dec     eax
        jnz     scnt_lp
        pop     esi
        pop     edx
        pop     eax
        ret

;---------------------------------------------------------------------
; sft_dupent - ESI -> an entry, EDI -> a free one (sft_new's).  The
;              entry is copied over the free one, position, owner and
;              claim id and all, and a driver that asks to hear about
;              opens is told of the copy, so that each of the two
;              closes it will get has an open.  ESI -> the copy; the
;              rest kept but the flags.  45h and 46h for a 32-bit
;              program, and d32_dup2.
;
; THE DRIVER'S ANSWER IS NOT LOOKED AT, as DOS4SRC dos\dup.asm's
; DOS_DUP does not look at DEV_OPEN_SFT's: the handle is made either
; way.  fn45 used to take the error dl_devopen hands back in EAX for
; the new handle, and answer with it and CF clear.
;---------------------------------------------------------------------
sft_dupent:
        push    eax
        push    ecx
        push    edi
        mov     ecx,SFT_LEN / 4
        rep     movsd
        pop     edi
        mov     esi,edi
        call    dl_devopen
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; std_set - AL = the slot standard input is, AH = standard output.
;
; THE CHARACTER FUNCTIONS - 01h to 0Ch - READ AND WRITE THROUGH THESE
; TWO POINTERS and not through slots 0 and 1 by name, because in DOS
; they go through the CALLER'S handles 0 and 1, and a DOS program's
; handles are its own table's (JFT.INC).  MS-DOS 6.22's COMMAND.COM
; redirects DIR /B into a pipe by pointing its handle 1 at the pipe
; file, and then prints each name with 40h and each line break with
; 02h: the names went into the pipe and the line breaks went to
; CMD.EXE's standard output.  jft_pre aims these at the guest's 0 and
; 1 for the length of a character call and jft_post puts them back;
; for everybody else they are slots 0 and 1, which is what they were.
;---------------------------------------------------------------------
std_set:
        push    edx
        mov     [std_islot],al
        mov     [std_oslot],ah
        movzx   edx,al
        imul    edx,SFT_LEN
        add     edx,OFFSET sft_tbl
        mov     [std_inp],edx
        movzx   edx,ah
        imul    edx,SFT_LEN
        add     edx,OFFSET sft_tbl
        mov     [std_outp],edx
        pop     edx
        ret

std_inp         dd      OFFSET sft_tbl
std_outp        dd      OFFSET sft_tbl + SFT_LEN
std_islot       db      0
std_oslot       db      1
sin_raw         db      0               ; 07h: a ^C is a key - see fn07
                db      0

;---------------------------------------------------------------------
; std_in - read one byte through handle 0, wherever it points.
;          A device slot is the keyboard (blocks; AX comes back as
;          IOS_CONIN delivers it).  A file slot - stdin redirected -
;          yields the next byte with AH = 0.  CF set at end of file;
;          the keyboard never sets it.  All other registers preserved.
;---------------------------------------------------------------------
std_in:
        push    edx
        mov     edx,[std_inp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        jz      sin_file0
        cmp     dword ptr [edx+SFT_DEVID],DEV_CON
        jne     sin_dev
        pop     edx
sin_key:
        cmp     byte ptr [sin_raw],0
        jne     sin_rawkey
        call    dos_conchk              ; the wait that lets INT 28h out,
        jmp     short sin_got           ; with ^S and ^P DOS's for 01h and
sin_rawkey:                             ; 08h, and not for 07h
        call    dos_conin
sin_got:
        cmp     al,3                    ; ^C from the keyboard breaks,
        jne     sin_ok                  ; unless it is 07h asking
        cmp     byte ptr [sin_raw],0
        je      sin_break
sin_ok:
        clc
        ret
sin_break:
        call    ctrl_break              ; returning means carry on
        jmp     short sin_key
sin_dev:                                ; stdin redirected to NUL or a port
        push    esi
        mov     esi,edx                 ; the SFT
        mov     edx,dword ptr [esi+SFT_DEVID]
sid_key:
        call    dev_get                 ; which waits for the port
        jc      sid_out
        ; A 00h FROM A SERIAL PORT IS LOST, as MS-DOS 6.22's AUX driver
        ; loses it: it keeps a byte it looked at ahead where 00h means
        ; "none", and DOS looks ahead before every read (KERN3\src\
        ; K3CT.ASM: "X" 00h 3Dh is "X=").  0Ah dropped it already
        ; (f0A_get); 01h, 07h and 08h took it for a key's lead.
        cmp     dl,DEV_AUX
        jne     sid_brk
        or      al,al
        jz      sid_key
sid_brk:
        ; ^C TYPED AT CTTY'S TERMINAL BREAKS, as at the keyboard (sin_got)
        ; and as MS-DOS's STATCHK finds it at the front of standard input
        ; - so a PAUSE in a batch file asks "Terminate batch job?" there.
        ; Not for 07h, and not from a device that is not the console:
        ; "PROG < COM1" reads a 03h as the byte it is.
        cmp     al,3
        jne     sid_ok
        cmp     byte ptr [sin_raw],0
        jne     sid_ok
        test    dword ptr [esi+SFT_FLAGS],SFTF_CONIN
        jz      sid_ok
        call    dev_brk
        jmp     short sid_key
sid_ok:
        clc
sid_out:
        pop     esi                     ; the pops leave CF alone
        pop     edx
        ret
sin_file0:
        pop     edx
sin_file:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        mov     esi,[std_inp]
        mov     edi,OFFSET std_ch
        mov     ecx,1
        test    dword ptr [esi+SFT_FLAGS],SFTF_NET
        jnz     sin_net
        call    sft_seldrv
        jc      sin_eof
        mov     eax,[esi+SFT_POS]
        cmp     eax,[esi+SFT_SIZE]
        jae     sin_eof
        call    file_chunk
        jc      sin_eof
        or      eax,eax
        jz      sin_eof
sin_got1:
        movzx   eax,byte ptr [std_ch]
        clc
        jmp     short sin_out
        ; A FILE ON A SHARE: the byte through the driver, as 3Fh reads one
        ; (NETFS.INC, net_rw).  Until 2026-12-12 the FAT code read it, with
        ; the server's handle for a first cluster (std_write says more).
sin_net:
        mov     ebx,REDIR_READ
        call    net_rw                  ; -> EAX = 0 or 1
        jc      sin_eof
        or      eax,eax
        jz      sin_eof
        add     [esi+SFT_POS],eax
        jmp     short sin_got1
sin_eof:
        stc
sin_out:
        pop     edi                     ; pops leave CF alone
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; std_out - write AL through handle 1, wherever it points.  A device
;           slot is the screen; a file slot appends at the file
;           position.  All registers preserved.  A full disk simply
;           drops the byte - the console functions this serves have
;           no error path to report one, and never did.
;---------------------------------------------------------------------
std_out:
        push    edx
        mov     edx,[std_outp]
        test    dword ptr [edx+SFT_FLAGS],SFTF_DEVICE
        jz      sout_file0
        mov     edx,dword ptr [edx+SFT_DEVID]
        call    dev_out
        pop     edx
        ret
sout_file0:
        pop     edx
sout_file:
        push    ecx
        push    esi
        mov     [std_ch],al
        mov     esi,OFFSET std_ch
        mov     ecx,1
        call    std_write
        pop     esi
        pop     ecx
        ret

;---------------------------------------------------------------------
; std_write - write ECX bytes at ESI to the FILE in handle 1 (the
;             caller has already checked it is not a device).  Short
;             writes and I/O errors are absorbed, as above.
;             All registers preserved.
;---------------------------------------------------------------------
std_write:
        push    eax
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        or      ecx,ecx
        jz      sw_done
        mov     edi,esi                 ; EDI = the caller's bytes
        mov     esi,[std_outp]
        test    dword ptr [esi+SFT_FLAGS],SFTF_NET
        jnz     sw_net
        call    sft_seldrv
        jc      sw_done
        call    sft_wrote               ; as 40h's: dirty, 5701h forgotten
sw_more:
        push    ecx
        call    file_wchunk             ; -> EAX = bytes taken
        pop     ecx
        jc      sw_done
        or      eax,eax
        jz      sw_done                 ; disk full - keep what landed
        add     edi,eax
        sub     ecx,eax
        jnz     sw_more
        jmp     short sw_done
        ; A FILE ON A SHARE IS THE DRIVER'S TO WRITE, as 40h's is (NETFS.INC,
        ; net_rw).  Until 2026-12-12 it went on into file_wchunk, the FAT
        ; code, with the server's handle for its first cluster: ECHO X >
        ; K:\X.TXT in CMD.EXE, which writes to a file with 09h, ended in a
        ; divide error and the shell's end.  A refusal is absorbed, as a
        ; disk's I/O error is above.
sw_net:
        mov     ebx,REDIR_WRITE
        call    net_rw                  ; ECX bytes at EDI -> EAX written
        jc      sw_done
        call    net_wrote               ; the position and the size
sw_done:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        ret

;=====================================================================
; F0h - PM-DOS console extension.
;       AL = 0: clear screen    AL = 1: get cursor -> DH,DL
;       AL = 2: set cursor from DH,DL
;       AL = 3: screen size -> DH rows, DL columns, CL character height
;       AL = 4 to 9: cells, cursor shape, keys and the shift state for a
;       full-screen native program - see fF0_put
;       AL = 0Ah: 25 or 43/50 text lines - see fF0_lines
;       AL = 0Ch: a text mode, MODE's way - see fF0_mode
;       AL = 0Dh: the keyboard's repeat rate - see fF0_kbrate
;       AL = 0Eh: a text screen for a shell's prompt - see fF0_text
;=====================================================================
;=====================================================================
; 73h - the FAT32 extended calls.  Only 7303h, get extended free
;       space, is here: EDX -> any path naming the drive ("C:\" will
;       do), EDI -> the structure, ECX = its size in bytes.
;
; This answers 36h's oldest limitation.  36h hands its cluster counts
; back in 16-bit registers, so it saturates at 65535 and calls a 40MB
; volume 32MB - which is exactly why FORMAT reports numbers it worked
; out itself rather than asking.  Every field here is 32 bits wide.
;
; PM-DOS compresses nothing, so the "without adjustment for
; compression" fields carry the same values as the plain ones, which
; is what a system with no compression is supposed to say.  The record
; is built in full here and then copied out under the caller's own
; length, so a program that offers a short buffer gets a short answer
; instead of a stack full of holes.
;
; Any other 73h subfunction fails with "invalid function", the
; documented way of saying a FAT32 call is not implemented.
;=====================================================================
; (the F73_* record offsets live in PMDOS.INC - programs need them)

fn73:
        mov     al,[ebp+F_EAX]
        cmp     al,02h
        je      f7302
        cmp     al,04h
        je      f7304
        cmp     al,05h
        je      f7305
        cmp     al,03h
        jne     f73_bad

;--- which drive?  The path names it, or the default one does -------
        call    f73_seldrv
        jc      f73_bad

;--- build the whole record, then hand over as much as was asked ----
        mov     edi,OFFSET f73_rec
        xor     eax,eax
        mov     ecx,F73_SIZE / 4
        rep     stosd
        mov     word ptr [f73_rec+F73_RETSIZE],F73_SIZE

        ; A SHARE HAS NO BPB, so its figures are the server's (net_f73,
        ; NETFS.INC).  A server that will not say gets 64 sectors of
        ; 512 bytes a cluster and 65,535 clusters, all free, as 36h
        ; gives it - 0 here was DIR's "0 bytes free".
        cmp     byte ptr [vol_fs],FS_NET
        jne     f73_local
        mov     al,[cur_vol]
        call    net_f73
        jnc     f73_give
        mov     dword ptr [f73_rec+F73_SPC],64
        mov     dword ptr [f73_rec+F73_BPS],512
        mov     eax,0FFFFh
        mov     dword ptr [f73_rec+F73_TOTCL],eax
        mov     dword ptr [f73_rec+F73_TOTAU],eax
        mov     dword ptr [f73_rec+F73_FREECL],eax
        mov     dword ptr [f73_rec+F73_FREEAU],eax
        shl     eax,6
        mov     dword ptr [f73_rec+F73_TOTSEC],eax
        mov     dword ptr [f73_rec+F73_FREESEC],eax
        jmp     short f73_give
f73_local:
        call    vol_lgeom               ; the volume's own sector size
        mov     dword ptr [f73_rec+F73_SPC],eax
        mov     dword ptr [f73_rec+F73_BPS],ecx
        mov     ebx,eax                 ; EBX = sectors per cluster

        mov     eax,[fat_totclus]
        mov     dword ptr [f73_rec+F73_TOTCL],eax
        mov     dword ptr [f73_rec+F73_TOTAU],eax
        imul    eax,ebx
        mov     dword ptr [f73_rec+F73_TOTSEC],eax

        call    fat_freecount
        mov     dword ptr [f73_rec+F73_FREECL],eax
        mov     dword ptr [f73_rec+F73_FREEAU],eax
        imul    eax,ebx
        mov     dword ptr [f73_rec+F73_FREESEC],eax

f73_give:
        mov     ecx,[ebp+F_ECX]         ; never more than was offered
        cmp     ecx,F73_SIZE
        jbe     f73_len
        mov     ecx,F73_SIZE
f73_len:
        jecxz   f73_short
        call    cbuf_di                 ; is about to be written - which
        jc      buf_deny                ; nothing measured before
        mov     esi,OFFSET f73_rec
        mov     edi,[ebp+F_EDI]
        rep     movsb
        jmp     i21_ok
f73_short:
        jmp     i21_unsup             ; no room for even the size word
f73_bad:
        jmp     i21_unsup

;---------------------------------------------------------------------
; f73_seldrv - the drive named by the ASCIIZ path at EDX, or the
;              current one if there is no path and no colon in it.
;              vol_select is called; CF set if there is no such drive.
;
; 7303h's alone now.  It was lifted out when 7302h and 7304h were
; believed to name their drive the same way, and they do not: DOS 7
; gives those two a drive number in DL - see f73_dldrv.
;---------------------------------------------------------------------
f73_seldrv:
        mov     esi,[ebp+F_EDX]
        or      esi,esi
        jz      f73s_dflt
        cmp     byte ptr [esi+1],':'
        jne     f73s_dflt
        mov     al,[esi]
        or      al,20h
        sub     al,'a'
        cmp     al,MAX_DRIVES
        jae     f73s_bad
        jmp     short f73s_sel
f73s_dflt:
        mov     al,[cur_drive]
f73s_sel:
        jmp     vol_select              ; its CF is the answer
f73s_bad:
        stc
        ret

;=====================================================================
; 7302h - DOS 7.1's extended drive parameter block, into the caller's
;         own buffer: DL = the drive (0 = default, 1 = A:), EDI -> the
;         buffer, ECX = its size.  The layout is EDPB_* in PMDOS.INC.
;
; What a program is after here is the SHAPE of the volume - cluster
; size, where the data starts, how many clusters there are - which is
; what it needs to work in sectors and clusters rather than in files.
; 7303h answers the free-space half of the same question; this is the
; layout half.
;
; A DRIVE NUMBER IN DL, AND DOS'S OWN BLOCK, as of v0.60.  The first
; version named the drive with a path at EDX and returned a layout of
; PM-DOS's own, and CHKDSK - written for Windows 95's FAT32 calls -
; passed DL = 3 for C: straight through the ring-3 bridge as a POINTER
; to slot offset 3, the guard page, where the kernel faulted.  A program
; written against DOS 7.1 now gets exactly what DOS 7.1 gives it.
;
; A SHORT BUFFER IS REFUSED, not half-filled.  DOS 7.1 checks CX
; against the block's size and answers 18h, bad request length, and a
; caller that got a partial block would read zeroes as geometry.
;=====================================================================
f7302:
        cmp     dword ptr [ebp+F_ECX],F72_SIZE
        jb      f72_badlen
        call    f73_dldrv               ; -> AL = the volume, selected
        jc      f73_nodrv
        cmp     byte ptr [vol_fs],FS_FAT
        jne     f73_bad                 ; a CD has no DPB to describe
        mov     [f73_drv],al

        ; EXACTLY F72_SIZE BYTES, not the dwords that cover it.  The
        ; block is 63 bytes and f73_drv is the byte after it, so a
        ; rounded-up STOSD zeroed the drive number just stored - and
        ; every block said drive A:.  The old 47-byte block had the same
        ; overrun; nothing checked the drive field until F32TEST did it
        ; on a mounted M:.
        mov     edi,OFFSET f73_dpb
        xor     eax,eax
        mov     ecx,F72_SIZE
        rep     stosb
        mov     word ptr [f73_dpb+F72_LEN],EDPB_LEN
        mov     edi,OFFSET f73_dpb + F72_DPB

        mov     al,[f73_drv]            ; ...whichever one was selected
        mov     [edi+EDPB_DRIVE],al
        mov     byte ptr [edi+EDPB_UNIT],0
        call    vol_lgeom               ; EAX = spc, ECX = bps, in the
        mov     [edi+EDPB_BPS],cx       ; volume's LOGICAL sectors
        mov     ecx,eax
        dec     eax
        mov     [edi+EDPB_SPCM1],al
        xor     edx,edx                 ; and the same number as a SHIFT,
f72_shift:                              ; which is the field beside it and
        cmp     ecx,1                   ; is why a cluster is always a
        jbe     f72_gotshift            ; power of two sectors
        shr     ecx,1
        inc     edx
        jmp     short f72_shift
f72_gotshift:
        mov     [edi+EDPB_SHIFT],dl

        mov     eax,[fat_rsvd]
        call    f72_lsec
        mov     [edi+EDPB_RSVD],ax
        mov     eax,[fat_nfats]
        mov     [edi+EDPB_NFATS],al
        mov     eax,[fat_rootent]
        mov     [edi+EDPB_ROOTENT],ax

        ; The sector numbers are the VOLUME'S, not the disk's.  Every
        ; LBA the kernel holds has the partition folded into it - see
        ; fm_layout - and a DPB has always counted from the start of
        ; the drive it describes.
        mov     eax,[fat_datalba]
        sub     eax,[fat_partlba]
        call    f72_lsec
        mov     [edi+EDPB_DATA],eax
        mov     [edi+EDPB_DATA16],ax
        mov     eax,[fat_totclus]
        inc     eax                     ; the HIGHEST number, and cluster
        mov     [edi+EDPB_MAXCLUS],eax  ; numbering starts at two
        mov     [edi+EDPB_MAXCL16],ax
        mov     eax,[fat_spf]
        call    f72_lsec
        mov     [edi+EDPB_SPF],eax

        ; THE WORD SECTORS-PER-FAT IS WHAT TELLS THE TWO KINDS APART:
        ; filled in on FAT12 and FAT16, zero on FAT32, and a reader of
        ; this block decides which half to believe by looking at it.
        cmp     byte ptr [fat_type],32
        je      f72_fat32
        mov     [edi+EDPB_SPF16],ax
        mov     eax,[fat_rootlba]
        sub     eax,[fat_partlba]
        call    f72_lsec
        mov     [edi+EDPB_ROOT16],ax
        mov     word ptr [edi+EDPB_FSINFO],0FFFFh
        mov     word ptr [edi+EDPB_BKBOOT],0FFFFh
        jmp     short f72_common
f72_fat32:
        mov     eax,[fat_rootclus]
        mov     [edi+EDPB_ROOTCLUS],eax
        mov     ax,[fat_fsinfo]
        mov     [edi+EDPB_FSINFO],ax
        mov     ax,[fat_bkboot]
        mov     [edi+EDPB_BKBOOT],ax
        mov     eax,[fat_active]        ; stored +1, 0 = mirrored: see
        or      eax,eax                 ; fm_typed
        jz      f72_ext
        dec     eax
        or      eax,EXTF_NOMIRROR
f72_ext:
        mov     [edi+EDPB_EXTFLAGS],ax

f72_common:
        mov     dword ptr [edi+EDPB_DRIVER],0FFFFFFFFh
        mov     al,[fat_media]
        mov     [edi+EDPB_MEDIA],al
        mov     byte ptr [edi+EDPB_ACCESS],0    ; it has been read: we read it
        mov     dword ptr [edi+EDPB_NEXT],0FFFFFFFFh
        mov     eax,[fat_hint]
        mov     [edi+EDPB_HINT],eax
        mov     [edi+EDPB_HINT16],ax
        call    fat_freecount
        mov     [edi+EDPB_FREE16],ax
        shr     eax,16
        mov     [edi+EDPB_FREEHI],ax

        mov     ecx,F72_SIZE            ; the whole block and not a byte
        call    cbuf_di                 ; more: the size was checked above
        jc      buf_deny
        mov     esi,OFFSET f73_dpb
        mov     edi,[ebp+F_EDI]
        rep     movsb
        jmp     i21_ok

f72_badlen:
        mov     ax,ERR_BADLEN
        jmp     i21_fail
f73_nodrv:
        jmp     i21_ebaddrv

;--- f72_lsec - EAX in 512-byte units -> the volume's logical sectors
f72_lsec:
        push    ecx
        movzx   ecx,byte ptr [fat_lshift]
        shr     eax,cl
        pop     ecx
        ret

;---------------------------------------------------------------------
; f73_dldrv - the drive in the caller's DL (0 = default, 1 = A:),
;             selected with vol_select.  AL = the logical drive; CF if
;             there is no such drive or it will not mount.
;---------------------------------------------------------------------
f73_dldrv:
        mov     al,[ebp+F_EDX]
f73_aldrv:                              ; ...or AL as the caller loaded it
        call    drv_arg
        jc      f73d_bad
        jmp     vol_select              ; its CF is the answer, AL kept
f73d_bad:
        ret

;--- drv_arg - AL = a drive as a call names one, 0 the default and 1 A:
;--- -> AL = the logical drive.  CF set when there is no such letter.
;--- Nothing else is touched, and nothing is mounted: 44h's drive calls
;--- and F1h/02 want the number and no more.
drv_arg:
        or      al,al
        jnz     dra_named
        mov     al,[cur_drive]
        inc     al
dra_named:
        dec     al
        cmp     al,MAX_DRIVES
        cmc                             ; carry when it is past the last
        ret

;=====================================================================
; 7304h - SET DPB TO USE FOR FORMATTING.  DL = the drive, EDI -> an
;         SDP_* record (PMDOS.INC), ECX = its size.
;
; PM-DOS'S NOTION OF A VOLUME'S SHAPE COMES FROM ITS BPB AND CANNOT BE
; OVERRULED, and that is a decision rather than an omission: the kernel
; re-reads the BPB on every mount, FORMAT works from it too, and 21h/F1h
; AL=2 exists precisely to say "read it again".  So the five requests
; are answered in those terms:
;
;   1 allocation info   the free-space HINT is taken; the free count is
;                       not a field this kernel keeps, since it is
;                       counted off the FAT when asked
;   2 rebuild from BPB  a remount, which IS re-reading the BPB - the one
;   3 media changed     thing the formatter needs to have happened after
;                       it has written a new one
;   4 active FAT        the old flags come back in VAL2; a set is taken
;   5 root cluster      only when it asks for what is already there,
;                       because saying yes to anything else would mean
;                       the kernel had adopted a layout it has not
;
; The record's layout is from memory of the FAT32 API document rather
; than from a source, which the header in PMDOS.INC says as well.
;=====================================================================
f7304:
        cmp     dword ptr [ebp+F_ECX],SDP_LEN
        jb      f72_badlen
        mov     ecx,SDP_LEN
        call    cbuf_di
        jc      buf_deny
        call    f73_dldrv
        jc      f73_nodrv
        cmp     byte ptr [vol_fs],FS_FAT
        jne     f73_bad
        mov     [f73_drv],al
        mov     esi,[ebp+F_EDI]
        mov     eax,[esi+SDP_FUNC]
        cmp     eax,SDPF_ALLOCINFO
        je      f74_alloc
        cmp     eax,SDPF_FROMBPB
        je      f74_remount
        cmp     eax,SDPF_MEDIACHG
        je      f74_remount
        cmp     eax,SDPF_ACTFAT
        je      f74_actfat
        cmp     eax,SDPF_ROOTCLUS
        je      f74_root
        jmp     f73_bad

f74_alloc:
        mov     eax,[esi+SDP_VAL2]      ; the next-free hint, if one is
        cmp     eax,0FFFFFFFFh          ; given and names a real cluster
        je      f74_ok
        cmp     eax,2
        jb      f74_baddata
        mov     edx,[fat_totclus]
        inc     edx
        cmp     eax,edx
        ja      f74_baddata
        mov     [fat_hint],eax
f74_ok:
        jmp     i21_ok

f74_remount:
        ; What F1h AL=2 does, line for line: whatever was held about the
        ; OLD filesystem is dropped rather than written - a formatter
        ; asking this has just laid a new one down, and flushing a stale
        ; FAT sector over it would undo the format - and then the boot
        ; sector is read afresh.  f73_dldrv already swapped it in.
        call    vol_discard
        mov     byte ptr [fat_ok],0
        mov     al,[f73_drv]
        call    vol_select
        jc      f73_nodrv
        jmp     i21_ok

f74_actfat:
        xor     eax,eax                 ; FAT12 and FAT16 have no flags
        cmp     byte ptr [fat_type],32
        jne     f74_haveflags
        mov     eax,[fat_active]
        or      eax,eax
        jz      f74_haveflags
        dec     eax
        or      eax,EXTF_NOMIRROR
f74_haveflags:
        mov     edx,[esi+SDP_VAL1]
        mov     [esi+SDP_VAL2],eax      ; the old value goes back either way
        cmp     edx,0FFFFFFFFh
        je      f74_ok                  ; only asked
        cmp     edx,eax
        je      f74_ok                  ; asked for what is there
        jmp     short f74_baddata

f74_root:
        xor     eax,eax
        cmp     byte ptr [fat_type],32
        jne     f74_haveroot
        mov     eax,[fat_rootclus]
f74_haveroot:
        mov     edx,[esi+SDP_VAL1]
        mov     [esi+SDP_VAL2],eax
        cmp     edx,0FFFFFFFFh
        je      f74_ok
        cmp     edx,eax
        je      f74_ok

f74_baddata:
        jmp     i21_ebaddata

;=====================================================================
; 7305h - extended absolute disk read and write.  The FAT32 API's
;         answer to INT 25h and 26h, and the reason it needs one is
;         that those two take a sixteen-bit sector number in the form
;         every program knows how to call.
;
;         EBX -> a DISKIO packet, DX = drive (0 = default, 1 = A:),
;         CX = FFFFh, SI = the mode: bit 0 write, bits 2-1 what is
;         being written.
;
; CX = FFFFh IS CHECKED, and it is not a formality.  It is there
; because INT 25h's own escape hatch for a volume too large to address
; the old way was ALSO a count of FFFFh, so the value is what tells
; this call from a mistake; a program that gets it wrong is a program
; that has confused two APIs, and answering it would be worse than
; refusing.
;
; The area bits in SI are read and ignored.  They tell a compressing
; filesystem whether it is being handed a FAT, a directory or file
; data so that it can treat them differently; PM-DOS compresses
; nothing, so every sector is a sector.
;=====================================================================
f7305:
        cmp     word ptr [ebp+F_ECX],0FFFFh
        jne     f73_bad

        call    f73_dldrv               ; the caller's DL: 0 = default, 1 = A:
        jc      f75_baddrv

        mov     ebx,[ebp+F_EBX]         ; the packet, in the caller's terms
        mov     eax,ebx
        mov     ecx,DSKIO_LEN
        call    cbuf_ok
        jc      buf_deny

        ; The packet counts in the volume's LOGICAL sectors, and both
        ; numbers are turned into 512-byte units here, once - after
        ; which the bounds check, the byte count and the transfer below
        ; are the arithmetic they always were.
        mov     eax,dword ptr [ebx+DSKIO_START]
        call    fm_scale
        jc      f75_range
        mov     [f75_lba],eax
        movzx   eax,word ptr [ebx+DSKIO_COUNT]
        call    fm_scale                ; a word, shifted at most three:
        mov     [f75_cnt],eax           ; it cannot overflow
        mov     eax,dword ptr [ebx+DSKIO_BUF]

        ; THE POINTER INSIDE THE PACKET IS THE ONE NOTHING ELSE CAN
        ; CONVERT, and it is why this call has to know what kind of
        ; program made it.  Everywhere else in the kernel the bridge
        ; has already flattened the pointers on the way in, because
        ; everywhere else they arrive in REGISTERS; one inside a
        ; structure is past the last point at which anything could
        ; have looked at it.  So all three callers are sorted out
        ; here, exactly as int25_entry now sorts out its EBX:
        ;
        ;   a 16-bit guest    a real-mode segment and offset
        ;   a native program  an offset in its own slot
        ;   the kernel        a flat address already
        call    f73_isguest
        jnc     f75_notguest
        movzx   ecx,ax                  ; offset
        shr     eax,16                  ; segment
        shl     eax,4
        add     eax,ecx
        jmp     short f75_flat
f75_notguest:
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     f75_flat
        call    r3_flat
        jc      f75_badptr
f75_flat:
        mov     [f75_buf],eax

        ; and the transfer itself is 25h's and 26h's, bounds and all
        mov     eax,[f75_lba]
        add     eax,[f75_cnt]
        jc      f75_range
        cmp     eax,[fat_totsec]
        ja      f75_range

        mov     ecx,[f75_cnt]
        or      ecx,ecx
        jz      f75_done                ; a transfer of nothing is done
        shl     ecx,9                   ; sectors -> bytes, which is what
        mov     eax,[f75_buf]           ; the bounds check speaks
        call    cbuf_ok
        jc      buf_deny

        mov     ebx,[f75_lba]
        add     ebx,[fat_partlba]
        mov     ecx,[f75_cnt]
        mov     edi,[f75_buf]
        mov     al,[fat_drive]
        test    word ptr [ebp+F_ESI],DSKIO_WRITE
        jnz     f75_write

        push    eax
        mov     ah,0
        call    vol_syncdrv             ; see disk_absgo: the filesystem is
        pop     eax                     ; being gone round, and has to know
        mov     ebx,[f75_lba]
        add     ebx,[fat_partlba]
        mov     ecx,[f75_cnt]
        mov     edi,[f75_buf]
        mov     al,[fat_drive]
        mov     edx,IOS_RDBLK
        call    dio_raw
        jc      f75_ioerr
        jmp     short f75_done

f75_write:
        push    eax
        mov     ah,2                    ; mode 2: flushed, and the clean-
        call    vol_syncdrv             ; shutdown bit off ahead of it
        pop     eax
        mov     ebx,[f75_lba]
        add     ebx,[fat_partlba]
        mov     ecx,[f75_cnt]
        mov     edi,[f75_buf]
        mov     al,[fat_drive]
        mov     edx,IOS_WRBLK
        call    dio_raw
        jc      f75_ioerr

        cmp     byte ptr [verify_on],0
        je      f75_wrsync
        mov     al,[fat_drive]
        mov     ebx,[f75_lba]
        add     ebx,[fat_partlba]
        mov     ecx,[f75_cnt]
        mov     esi,[f75_buf]
        call    dio_verify
        jc      f75_vfyerr
f75_wrsync:
        mov     al,[fat_drive]
        mov     ah,1
        call    vol_syncdrv             ; those sectors are the caller's now
f75_done:
        jmp     i21_ok

f75_baddrv:
        jmp     i21_ebaddrv
f75_badptr:
        jmp     i21_eaccess                ; does not have
; THE EXTENDED ERRORS, 13h TO 1Fh, and not the two classic codes that
; used to stand for every failure.  A write-protected floppy answered
; 0Bh, "read/write fault", so LABEL on one said "General failure"
; where DOS says "Write protect".  AH out of dio_raw is the driver's
; own status and abs_xerr turns it into the number DOS gives for it.
f75_range:
        mov     ah,04h                  ; INT 13h's "sector not found",
        call    abs_xerr                ; which is what it is -> 1Bh
        jmp     i21_fail
f75_vfyerr:
        mov     ah,10h                  ; read back different: a CRC error
f75_ioerr:
        call    abs_xerr
        jmp     i21_fail

;---------------------------------------------------------------------
; f73_isguest - CF set if the frame belongs to a 16-bit DOS box.
;               The three tests are cbuf_ok's, and the long comment
;               above that routine is why they are the three.
;---------------------------------------------------------------------
f73_isguest:
        cmp     word ptr [ebp+F_CS],SEL_CODE32
        jne     f73g_no                 ; native, or a DPMI client
        cmp     word ptr [ebp+F_DS],SEL_DATA32
        je      f73g_no                 ; the kernel's own INT 21h
        cmp     dword ptr [ebp+F_EIP],0
        je      f73g_no
        stc
        ret
f73g_no:
        clc
        ret

fF0_NSUB        EQU     17              ; subfunctions 00h up to this, less one
fnF0:
        movzx   eax,byte ptr [ebp+F_EAX]        ; AL = the subfunction
        cmp     eax,fF0_NSUB
        jae     i21_unsup
        jmp     dword ptr [fF0_table+eax*4]

; A TABLE, as i21_table is: the subfunctions run from 0 with no gaps,
; and this was a compare and a jump for each of them, the last one
; reached after every other had been asked.  A handler is entered as
; before - by a jump, with EAX the subfunction and nothing else of
; the dispatcher's in a register.  A new subfunction is a new entry
; at the end and a higher count above.
fF0_table:
        dd      fF0_cls, fF0_get, fF0_set, fF0_size             ; 00h
        dd      fF0_put, fF0_getc, fF0_shape, fF0_key           ; 04h
        dd      fF0_wait, fF0_shift, fF0_lines, fF0_mouse       ; 08h
        dd      fF0_mode, fF0_kbrate, fF0_text, fF0_raw         ; 0Ch
        dd      fF0_rawrd                                       ; 10h
IF ($ - fF0_table) NE fF0_NSUB * 4
        .ERR    <fF0_table does not hold fF0_NSUB subfunctions>
ENDIF

;---------------------------------------------------------------------
; AL = 0Fh  BL = 1: the keyboard's scan codes for this program, from
;           now on; BL = 0: keys again, as before.
; AL = 10h  EDI -> ECX bytes of room -> EAX = the scan codes moved
;           there, in the order the keyboard sent them; 0 for none.
;
; FOR A PROGRAM THAT HAS TO KNOW WHEN A KEY COMES UP AGAIN - a game.
; Every other key call gives characters, and a character is made when
; a key goes down and says nothing after.  While this is on the
; keyboard driver keeps each byte the keyboard sends, E0h prefixes and
; the codes with bit 7 set for a key let go included, and makes no key
; of any of them (KLS_RAW, IO\KEYBD.INC): AL = 7 and 8 see nothing
; typed meanwhile.  Ctrl-Alt-Del still restarts the machine and the
; shift state is still counted.
;
; Native programs only: a DOS box hooks INT 09h for the same thing.
; IT GOES OFF WHEN THE PROGRAM ENDS, however it ends (key_exit, from
; 4Ch), so the shell behind it gets its keys.  A program that starts
; another one while it is on leaves that one with no keyboard, and so
; turns it off first.
;---------------------------------------------------------------------
fF0_raw:
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     i21_unsup
        mov     dl,[ebp+F_EBX]
        and     dl,1
        mov     dword ptr [key_rawdepth],-1
        or      dl,dl
        jz      fF0_rawset
        mov     eax,[exec_depth]
        mov     [key_rawdepth],eax
fF0_rawset:
        mov     al,KLS_RAW
        call    dword ptr ds:[IOS_KBLAYOUT]
        jmp     i21_ok
fF0_rawrd:
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     i21_unsup
        mov     ecx,[ebp+F_ECX]
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        mov     ecx,[ebp+F_ECX]
        mov     al,KLS_RAWREAD
        call    dword ptr ds:[IOS_KBLAYOUT]
        mov     [ebp+F_EAX],ecx
        jmp     i21_ok

;--- key_exit - EAX = an EXEC depth.  If the program there had the
;--- scan codes to itself, the keyboard makes keys again.  For 4Ch and
;--- a debugger's kill.  Everything preserved.
key_exit:
        cmp     eax,[key_rawdepth]
        jne     kxt_out
        push    eax
        push    edx
        mov     dword ptr [key_rawdepth],-1
        xor     dl,dl
        mov     al,KLS_RAW
        call    dword ptr ds:[IOS_KBLAYOUT]
        pop     edx
        pop     eax
kxt_out:
        ret

key_rawdepth    dd      -1              ; the EXEC depth of the program
                                        ; that has the scan codes, or -1

fF0_cls:
        call    con_cls                 ; ESC[2J, to an ANSI.SYS
        jmp     i21_ok
fF0_get:
        call    dword ptr ds:[IOS_GETCUR]
        mov     [ebp+F_EDX],dx
        jmp     i21_ok
fF0_set:
        mov     dx,[ebp+F_EDX]
        call    dword ptr ds:[IOS_SETCUR]
        jmp     i21_ok

; AL = 3: how big is the screen NOW - DH = rows, DL = columns.  It has
; to be asked rather than assumed, because a DOS box can change it:
; the answer comes out of the BIOS data area every time.
fF0_size:
        call    dword ptr ds:[IOS_SCRSIZE]
        mov     [ebp+F_EDX],dx
        ; CL = scan lines per character as well, which is what a cursor
        ; shape (AL = 6) is counted in: 16 on a 25-line VGA screen, 8
        ; on a 50-line one.  Anything implausible is taken as 16.
        mov     al,byte ptr ds:[BDA_POINTS]
        cmp     al,4
        jb      fsz_def
        cmp     al,32
        jbe     fsz_pts
fsz_def:
        mov     al,16
fsz_pts:
        mov     [ebp+F_ECX],al
        jmp     i21_ok

;---------------------------------------------------------------------
; AL = 4 to 9: A FULL-SCREEN PROGRAM AT RING 3.
;
; A native program cannot reach video memory, the BIOS data area or the
; BIOS, which is exactly what a full-screen program is made of - EDIT
; draws with the first, reads the shift state out of the second and its
; keys through the third.  So the kernel does those three things for it:
;
;   AL = 4  ESI -> ECX character/attribute words, EBX = first cell
;           (row * columns + column): onto the screen as they are
;   AL = 5  EDI <- ECX cells from EBX: the screen as it is
;   AL = 6  CH = first cursor scan line (bit 5: no cursor), CL = last,
;           as the controller counts them - AL = 3 gives the height
;   AL = 7  wait for a key -> AX (AL = ASCII, AH = scan code, the
;           classic form: a grey key's E0h is folded to 0), BX = the
;           shift state (40:17 low, 40:18 high) as it was read
;   AL = 8  DL = the shift state last seen (40:17's four shift bits),
;           DH bit 0 set not to wait -> AL = 1 when a key is waiting
;           (it stays waiting), 0 when there is none, BX = the shift
;           state.  Waiting ends on a key OR on a change in the shift
;           keys, which is how a program sees Alt pressed and let go on
;           its own - EDIT's way into its menus.  DH bit 1 set: the
;           mouse moving or a button changing ends it too, AL = 2, and
;           INT 33h says what happened
;   AL = 9  -> BX = the shift state
;   AL = 0Bh  the mouse, as if it had moved: BH = 0, BL = buttons, CX
;           and DX = mickeys across and down (signed); BH = 1, CL, CH
;           and DL = a PS/2 packet; BH = 2, CL, CH, DL, DH = BL serial
;           bytes.  BH = 3, a PS/2 packet through the 8042 and
;           IRQ 12, as the mouse would send it.  BH = 4, CL = notches
;           of the wheel, signed.  For the tests, which run where
;           nobody can move a mouse (IOS_MSINJECT)
;
; Buffers are measured like every other one a native program passes.
;---------------------------------------------------------------------
fF0_put:
        mov     eax,[ebp+F_ESI]
        mov     ecx,[ebp+F_ECX]
        shl     ecx,1
        call    cbuf_ok
        jc      buf_deny
        mov     esi,[ebp+F_ESI]
        mov     ecx,[ebp+F_ECX]
        mov     ebx,[ebp+F_EBX]
        call    dword ptr ds:[IOS_PUTCELLS]
        jmp     i21_ok
fF0_getc:
        mov     eax,[ebp+F_EDI]
        mov     ecx,[ebp+F_ECX]
        shl     ecx,1
        call    cbuf_ok
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        mov     ecx,[ebp+F_ECX]
        mov     ebx,[ebp+F_EBX]
        call    dword ptr ds:[IOS_GETCELLS]
        jmp     i21_ok
fF0_shape:
        mov     ecx,[ebp+F_ECX]
        call    dword ptr ds:[IOS_CURSHAPE]
        jmp     i21_ok
fF0_key:
        call    kbd_conin
        mov     [ebp+F_EAX],ax
        mov     ax,word ptr ds:[BDA_KBFLAG]
        mov     [ebp+F_EBX],ax
        jmp     i21_ok
fF0_wait:
        ; THE KEYBOARD FIRST, AND THEN A CONSOLE DRIVER'S OWN: the rest
        ; of a key ANSI.SYS has given a meaning to is a key waiting for
        ; DOSKEY's 07h, and is nowhere in the BIOS's buffer.  Asked in
        ; that order because a driver asked about a key it has a meaning
        ; for takes the key, which F007h after this would then wait for.
        call    dword ptr ds:[IOS_CONSTAT]
        jnz     fw_key
        call    con_kst
        jnz     fw_key
        mov     al,byte ptr ds:[BDA_KBFLAG]
        xor     al,[ebp+F_EDX]
        test    al,0Fh                  ; Right Shift, Left Shift, Ctrl, Alt
        jnz     fw_none
        test    byte ptr [ebp+F_EDX+1],2
        jz      fw_nomouse
        call    dword ptr ds:[IOS_MSWAKE]
        or      al,al
        jnz     fw_mouse
fw_nomouse:
        test    byte ptr [ebp+F_EDX+1],1
        jnz     fw_none                 ; asked not to wait
        call    dos_idle
        jmp     short fF0_wait
fw_mouse:
        mov     byte ptr [ebp+F_EAX],2
        jmp     short fw_flags
fw_key:
        mov     byte ptr [ebp+F_EAX],1
        jmp     short fw_flags
fw_none:
        mov     byte ptr [ebp+F_EAX],0
fw_flags:
fF0_shift:
        mov     ax,word ptr ds:[BDA_KBFLAG]
        mov     [ebp+F_EBX],ax
        jmp     i21_ok

;---------------------------------------------------------------------
; AL = 0Ah  BL = the text lines wanted: 25, or more for as many as the
;           adapter gives with its 8x8 font (43 on EGA, 50 on VGA).
;           -> DH = rows, DL = columns, as the screen now is.
;
; EDIT's /H.  A mode set is the BIOS's business and a native program
; has no BIOS, so this is INT 10h through the real-mode thunk: mode 3,
; which is also what 25 lines is, and then 1112h for the small font.
; The screen is cleared by it, as it is by the BIOS call it stands for.
;---------------------------------------------------------------------
fF0_lines:
        mov     ah,00h                  ; INT 10h/0003h
        call    rtc_prep
        mov     byte ptr ds:[RMR_EAX],03h
        mov     al,10h
        call    dword ptr ds:[IOS_REALINT]
        cmp     byte ptr [ebp+F_EBX],25
        jbe     fl_size
        mov     ah,11h                  ; INT 10h/1112h, BL = 0: the 8x8
        call    rtc_prep                ; font into block 0 and the screen
        mov     byte ptr ds:[RMR_EAX],12h       ; resized to fit it
        mov     al,10h
        call    dword ptr ds:[IOS_REALINT]
fl_size:
        call    dl_cpshow               ; DISPLAY.SYS's font, if it was
        call    dword ptr ds:[IOS_SCRSIZE]      ; left out (DEVLOAD.INC)
        mov     [ebp+F_EDX],dx
        jmp     i21_ok

fF0_mouse:
        mov     ebx,[ebp+F_EBX]
        mov     ecx,[ebp+F_ECX]
        mov     edx,[ebp+F_EDX]
        call    dword ptr ds:[IOS_MSINJECT]
        jmp     i21_ok

;---------------------------------------------------------------------
; AL = 0Ch  BL = a BIOS text mode: 0, 1, 2, 3 or 7
;           BH = the scan lines to choose first: 0 leaves them, 1 to 3
;                are 200, 350 and 400 (INT 10h AH=12h BL=30h)
;           CL = 1 for the 8x8 font after the mode (43 or 50 lines)
;           CH bit 7 set: bits 4-5 of the equipment word from CH's
;           BL = FFh: the equipment bits and nothing else
;           -> DH = rows, DL = columns, as the screen now is.
;
; MODE's call.  MODE CO80, MODE MONO and MODE CON LINES= are a mode set
; and a font, in the order ANSI.SYS does them (gen_set, CMD\ANSI); the
; equipment bits are how a machine with a colour and a monochrome card
; is told which one to use, and MODE CON COLS= sets them even when
; ANSI.SYS changes the mode.  MODE decides what the adapter can do;
; this does it.  Text modes only, because the console writes characters.
;---------------------------------------------------------------------
fF0_mode:
        mov     ebx,[ebp+F_EBX]
        cmp     bl,0FFh
        je      fmo_mode
        cmp     bl,3
        jbe     fmo_mode
        cmp     bl,7
        jne     fmo_bad
fmo_mode:
        cmp     bh,3
        ja      fmo_bad
        mov     ecx,[ebp+F_ECX]
        test    ch,80h
        jz      fmo_scan
        and     ch,30h
        and     byte ptr ds:[BDA_EQUIP],0CFh
        or      byte ptr ds:[BDA_EQUIP],ch
fmo_scan:
        cmp     bl,0FFh
        je      fmo_size
        or      bh,bh
        jz      fmo_set
        mov     ah,12h                  ; INT 10h/12h, BL = 30h: the scan
        call    rtc_prep                ; lines the next mode set uses
        dec     bh
        mov     byte ptr ds:[RMR_EAX],bh
        mov     byte ptr ds:[RMR_EBX],30h
        mov     al,10h
        call    dword ptr ds:[IOS_REALINT]
fmo_set:
        mov     ah,00h
        call    rtc_prep
        mov     al,[ebp+F_EBX]
        mov     byte ptr ds:[RMR_EAX],al
        mov     al,10h
        call    dword ptr ds:[IOS_REALINT]
        cmp     byte ptr [ebp+F_ECX],1
        jne     fmo_size
        mov     ah,11h                  ; INT 10h/1112h, BL = 0
        call    rtc_prep
        mov     byte ptr ds:[RMR_EAX],12h
        mov     al,10h
        call    dword ptr ds:[IOS_REALINT]
fmo_size:
        call    dl_cpshow               ; DISPLAY.SYS's font, if it was
        call    dword ptr ds:[IOS_SCRSIZE]      ; left out (DEVLOAD.INC)
        mov     [ebp+F_EDX],dx
        jmp     i21_ok
fmo_bad:
        jmp     i21_ebaddata

;---------------------------------------------------------------------
; AL = 0Dh  BL = the keyboard's repeat as the 8042 takes it: bits 0-4
;           the rate (0 fastest), bits 5-6 the delay.  MODE CON RATE=
;           DELAY=, converted by MODE as KEYRATE= is by CONFIG.INC.
;---------------------------------------------------------------------
fF0_kbrate:
        mov     al,[ebp+F_EBX]
        test    al,80h
        jnz     fmo_bad
        call    dword ptr ds:[IOS_KBRATE]
        jmp     i21_ok

;---------------------------------------------------------------------
; AL = 0Eh  a screen a prompt can be read on.  If the screen is in a
;           graphics mode, the text mode the last DOS program started
;           on is set again, with its rows (vdm_scrtext).
;           -> AL = 1 if a mode was set, 0 if the screen was already
;              text; DH = rows, DL = columns, as the screen now is.
;
; For the shells, before an interactive prompt (CMD.EXE's gl_console,
; COMMAND.COM's gc_prompt).  A DOS program that ends in a graphics mode
; leaves it on, as it does under MS-DOS, and the next line of a batch
; file finds it there.  But this console writes characters into the
; text page, which no graphics mode shows, so a prompt would be
; invisible and so would everything typed at it.  Any program may ask;
; one that is drawing in a graphics mode of its own should not.
;---------------------------------------------------------------------
fF0_text:
        call    vdm_scrtext
        setc    al
        mov     [ebp+F_EAX],al
        call    dl_cppay                ; DISPLAY.SYS's font, if that or
                                        ; another BIOS mode set left it out
        call    dword ptr ds:[IOS_SCRSIZE]
        mov     [ebp+F_EDX],dx
        jmp     i21_ok

;=====================================================================
; F1h - PM-DOS kernel information.
;
;       AL = 0: -> BH = major version, BL = minor version
;       AL = 1: DL = drive (0 = default, 1 = A:)
;               -> AL = the volume's FAT type: 12, 16 or 32
;       AL = 2: DL = drive - remount it, discarding cached state
;       AL = 3: EDX -> buffer for the interpreter's own path
;       AL = 4: -> EAX = extended memory in KB as the BIOS reported it,
;                  EBX = the highest usable linear address
;       AL = 9: -> EAX = 1 if there is an EMS manager, EBX = the page
;                  frame segment, ECX = pages in the system, EDX = free
;       AL = 0Ah: DL = an ATA device index, or FFh for the controller
;                 -> how that disk's data is being moved.  Documented
;                    where it is answered, at fF1_ide below
;       AL = 0Ch: DL = a BIOS drive number, EDI -> a DSK_LEN record
;                 -> that PHYSICAL DISK, and ECX = how many there can
;                    be.  A disk, not a letter: see fF1_disk
;       AL = 0Dh: DL = drive, EBX = LBA, ECX = sectors, EDI -> buffer
;                 -> raw sectors off that disk, LBA 0 included
;       AL = 0Eh: the same registers, written back
;       AL = 0Fh: EDX -> path, BL = letter (FFh = next free), BH = 1
;                 for read-only -> mount that FILE as a drive letter,
;                 AL = the letter it took.  See IMAGE.INC.  A file on
;                 a network drive is read and written where it is,
;                 through the redirector.  Error 50: the file's volume
;                 has no clusters to map and is not a share, and the
;                 file has to be loaded with AL = 2Bh instead
;       AL = 10h: BL = letter - unmount it again.  For an image held
;                 in memory BH says what happens to its changes: 0
;                 refuse if there are any, 1 discard them, 2 they were
;                 saved from the copy AL=2Bh IMEM_COPY took at count EDX
;       AL = 11h: BL = 0..7, EDI -> 100 bytes - describe mount BL
;       AL = 12h: bits 16-23 of EAX = a BUS_* function - the PCI bus,
;                 the interrupt lines and where memory physically
;                 is.  The registers are that function's, listed
;                 with the equates in PMDOS.INC; PMIO answers
;                 (IO\BUS.INC)
;       AL = 13h: -> EAX = FPUF_* flags: the coprocessor, MMX and SSE
;                 as the kernel has set them up (IO\FPU.INC)
;       AL = 14h: bits 16-23 of EAX = an FDF_* function, DL = a
;                 diskette drive - what it is, what is in it, and
;                 formatting a track (IO\FLOPPY.INC)
;       AL = 15h: EDI -> PLOG_LEN bytes - what the mouse and IDE
;                 probes read at boot (IO\PROBELOG.INC)
;       AL = 16h: bits 16-23 of EAX = a CCF_* function - the disk
;                 cache: its status into a CST_LEN record at EDI, a
;                 commit, a reset, and one letter's caching (DL, DH).
;                 INT 2Fh 4A10h for a native program (CACHE.INC)
;       AL = 17h: DL = a CD-ROM unit, EDI -> a CDU_LEN record - that
;                 DRIVE, disc or no disc, IDE or SCSI, and ECX = how
;                 many there are.  The letter is in the volume table
;       AL = 18h: -> EAX = UNDF_* (UNDELETE=ON|OFF), ECX = UNDEL_PCT
;       AL = 19h: EDX -> a path - delete it and do not keep it
;                 (RECYCLE.INC)
;       AL = 1Ah: bits 16-23 of EAX = an XMF_* function - blocks of
;                 extended memory a native program owns and copies
;                 into and out of (XMS.INC, xmn_call)
;       AL = 1Bh: restart the machine, every cache written first.
;                 Does not return - unless something would not
;                 write, and then CF, AX = ERR_WRFAULT, and the
;                 machine is still up (fF1_reboot)
;       AL = 1Ch: bits 16-23 of EAX = an SCF_* function, DL = which,
;                 EDI -> the record - the SCSI adapters, and every
;                 device on their buses (IO\SCSI.INC).  ECX = how many
;       AL = 1Dh: bits 16-23 of EAX = VLF_QUERY or VLF_CHECKED, DL =
;                 drive (0 = default, 1 = A:) -> EAX = VLS_* bits: the
;                 volume's clean-shutdown flag, and CHKDSK saying the
;                 volume is sound (VOLFLAG.INC)
;       AL = 1Eh: bits 16-23 of EAX = PWF_OFF: switch the machine off
;                 through ACPI, every file and every cache written
;                 first.  Does not return - unless it cannot be done,
;                 and then CF and AX = ERR_NOACPI, ERR_NOSOFTOFF,
;                 ERR_WRFAULT or ERR_STAYEDON, and the machine is still
;                 up.  PWF_QUERY: switch nothing, and report what ACPI
;                 gave, in ACPF_REPORT's registers (fF1_power)
;       AL = 1Fh: bits 16-23 of EAX = a VBF_* function - VBE: the
;                 modes there are, a graphics mode set, and SEL_VBE
;                 over its linear frame buffer.  Native programs only
;                 (VBE.INC)
;       AL = 20h: bits 16-23 of EAX = LMF_READ or LMF_RAM - the first
;                 megabyte read into a buffer at EDI, and whether an
;                 address above 640K holds what is written to it.
;                 Native programs only (fF1_lowmem)
;       AL = 21h: DL = an interrupt, ESI -> a BQ_LEN record of
;                 registers - a BIOS call that only asks, out of the
;                 list in bq_table.  Native programs only (fF1_biosq)
;       AL = 22h: bits 16-23 of EAX = a KYF_* function - the keyboard
;                 layout: set one, ask which, switch between it and
;                 the US keyboard.  Native programs only (fF1_keyb)
;       AL = 23h: DL = a scan code - a key press, for the tests
;                 (fF1_kbinj)
;       AL = 24h: bits 16-23 of EAX = a USBF_* function - the USB
;                 controllers, the devices on them and the disk units,
;                 for USB.EXE.  Native programs only (fF1_usb)
;       AL = 25h: bits 16-23 of EAX = an NDF_* function - the 32-bit
;                 drivers DEVICE= loaded: how many, one's row (DL,
;                 EDI -> ND_LEN bytes), and a call into one (DL, EBX
;                 the driver's function, EDI -> ECX bytes).  Native
;                 programs only (INC\NDRV.INC, DOS\NDLOAD.INC)
;       AL = 26h: bits 16-23 of EAX = a socket function (INC\SOCKET.H),
;                 EDI -> a request buffer of ECX bytes (0: none) - the
;                 TCP/IP stack: the interface and its address, opening
;                 and closing sockets, connecting, sending, receiving,
;                 a name looked up, an echo sent.  CF and AX =
;                 ERR_GENERAL if no stack is loaded.  Native programs
;                 only (DRV\TCPIP, DOS\NDLOAD.INC fF1_sock)
;       AL = 27h: NET USE (DOS\NETFS.INC fF1_netuse)
;       AL = 28h: bits 16-23 of EAX = an MDF_* function - MODE's
;                 printer routes and RETRY= settings, and a byte to a
;                 printer for MODE LPTn COLS= (fF1_mode)
;       AL = 29h: bits 16-23 of EAX = a DBF_* function - a D32 program
;                 held one level down for a debugger: loaded, run until
;                 it stops, read and written, ended.  Native programs
;                 only (DOS\DBGAPI.INC)
;       AL = 2Bh: bits 16-23 of EAX = an IMEM_* function - an image
;                 held in memory (IMAGE.INC), for a file AL=0Fh cannot
;                 map.  Native programs only: every pointer is flat.
;                   IMEM_LOAD  ESI -> the image, ECX = its length (a
;                              2.88M diskette at most), EDX -> the
;                              file it came from, BL = letter (FFh =
;                              next free), BH = 1 read-only -> AL = the
;                              letter it took
;                   IMEM_COPY  BL = letter, EDI -> ECX bytes of room ->
;                              ECX = the image's length, copied there,
;                              EDX = its write count then
;       AL = 2Ch: EDI -> 256 bytes: what bytes 80h-FFh of the code page
;                 in use are in Unicode, 128 UCS-2 words, 80h's first -
;                 the table long names go through (COUNTRY.SYS's table
;                 80h, or code page 437's built in).  -> EAX = the code
;                 page, EBX = the country (fF1_cpuni, NLS.INC)
;       AL = 2Dh: -> EAX = the tick count that goes on past midnight,
;                 ECX = counts of the timer's 1,193,182 Hz input into
;                 that tick, EDX = 40:6C: read together, EAX * 65536 +
;                 ECX never goes back.  BX = the count's high word, for
;                 a DOS program, which reads BX:AX (fF1_clock, NDLOAD.INC)
;       AL = 2Eh: DL = drive (0 = default, 1 = A:) -> EAX = the files
;                 open on it, any program's: handles and FCBs, a handle
;                 a native program duplicated counted twice, and no
;                 device.  CF and AX = ERR_BADDRIVE for a drive past
;                 the last.  For FSCONV and DEFRAG, which move clusters
;                 from under anything that has them open (fF1_nopen)
;       AL = 2Fh: the clipboard, which the kernel holds so that what
;                 one program copies the next can paste.  Bits 16-23
;                 of EAX say what (CLF_*), BX is a format (CLIP_TEXT
;                 is 1): ask what is held, put ECX bytes at ESI -
;                 beside the other formats, or in place of all that
;                 is held - get up to ECX bytes into EDI, or empty it
;                 (fF1_clip, CLIP.INC)
;
; 30h has to keep lying about being DOS 5 so that ordinary programs
; recognise us, which leaves nothing there to report what the kernel
; itself is.  VER asks here instead: COMMAND.COM and PMDOS.SYS are
; separate binaries and can perfectly well be different versions, so
; the interpreter has no business reporting its own number as the
; system's.  AL = 1 is what lets SYS refuse to marry a FAT12 boot
; sector to a FAT32 volume without reimplementing the cluster-count
; rule the kernel already knows.
;=====================================================================
fF1_NSUB        EQU     48              ; subfunctions 00h up to this, less one
fnF1:
        movzx   eax,byte ptr [ebp+F_EAX]        ; AL = the subfunction
        cmp     eax,fF1_NSUB
        jae     i21_unsup
        jmp     dword ptr [fF1_table+eax*4]

; A TABLE, as i21_table is: the subfunctions run from 0 with no gaps,
; and this was a compare and a jump for each of them, the last one
; reached after every other had been asked.  A handler is entered as
; before - by a jump, with EAX the subfunction and nothing else of
; the dispatcher's in a register.  A new subfunction is a new entry
; at the end and a higher count above.
fF1_table:
        dd      fF1_ver, fF1_vol, fF1_rem, fF1_shell            ; 00h
        dd      fF1_mem, fF1_crit, fF1_drv, fF1_null            ; 04h
        dd      fF1_mcb, fF1_ems, fF1_ide, fF1_park             ; 08h
        dd      fF1_disk, fF1_absrd, fF1_abswr, fF1_imount      ; 0Ch
        dd      fF1_iumount, fF1_ireport, fF1_bus, fF1_fpu      ; 10h
        dd      fF1_floppy, fF1_plog, fF1_cache, fF1_cdunit     ; 14h
        dd      fF1_undel, fF1_delperm, xmn_call, fF1_reboot    ; 18h
        dd      fF1_scsi, fF1_vflag, fF1_power, fF1_vbe         ; 1Ch
        dd      fF1_lowmem, fF1_biosq, fF1_keyb, fF1_kbinj      ; 20h
        dd      fF1_usb, fF1_ndrv, fF1_sock, fF1_netuse         ; 24h
        dd      fF1_mode, fF1_dbg, fF1_ahci, fF1_imem           ; 28h
        dd      fF1_cpuni, fF1_clock, fF1_nopen, fF1_clip       ; 2Ch
IF ($ - fF1_table) NE fF1_NSUB * 4
        .ERR    <fF1_table does not hold fF1_NSUB subfunctions>
ENDIF

;--- AL=2Ah: the SATA ports, and how far each got.  EDI -> AHR_LEN
;--- bytes, laid out by the AHR_ and AHP_ equates.  \TESTS\AHCITEST
;--- prints them.
fF1_ahci:
        mov     ecx,AHR_LEN
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        mov     al,AHF_REPORT
        call    dword ptr ds:[IOS_AHCI]
        jmp     i21_ok

;--- AL=24h: THE USB BUS, for USB.EXE.  Bits 16-23 of EAX say which:
;---   USBF_DEVICE  DL = a slot, EDI -> USBD_LEN bytes; ECX = USB_MAXDEV
;---   USBF_HC      DL = a controller, EDI -> USBH_LEN bytes; ECX = count
;---   USBF_UNIT    DL = a disk unit, EDI -> 24 bytes for its model ->
;---                AL = USBUF_*, AH = generation, EBX = sectors, ECX =
;---                the device slot
;---   USBF_PROBE   DL = a disk unit -> the medium asked: AL, EBX
;--- CF and AX = ERR_BADDRIVE for a slot, controller or unit there is
;--- not.  Native programs only: EDI is a flat pointer.
fF1_usb:
        mov     eax,[ebp+F_EAX]
        shr     eax,16
        mov     dl,[ebp+F_EDX]
        cmp     al,USBF_DEVICE
        je      fF1_usbdev
        cmp     al,USBF_HC
        je      fF1_usbhc
        cmp     al,USBF_UNIT
        je      fF1_usbunit
        cmp     al,USBF_PROBE
        je      fF1_usbprobe
        jmp     i21_unsup
fF1_usbdev:
        mov     ecx,USBD_LEN
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        mov     al,USF_DEVICE
        jmp     short fF1_usbcall
fF1_usbhc:
        mov     ecx,USBH_LEN
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        mov     al,USF_HC
        jmp     short fF1_usbcall
fF1_usbunit:
        mov     ecx,24
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        mov     al,USF_UNIT
        call    dword ptr ds:[IOS_USB]
        jc      fF1_usbbad
        mov     [ebp+F_EBX],ebx
        mov     [ebp+F_ECX],ecx
        mov     word ptr [ebp+F_EAX],ax
        jmp     i21_ok
fF1_usbprobe:
        mov     al,USF_PROBE
        call    dword ptr ds:[IOS_USB]
        jc      fF1_usbbad
        mov     [ebp+F_EBX],ebx
        mov     byte ptr [ebp+F_EAX],al
        jmp     i21_ok
fF1_usbcall:
        call    dword ptr ds:[IOS_USB]
        mov     [ebp+F_ECX],ecx
        jc      fF1_usbbad
        jmp     i21_ok
fF1_usbbad:
        jmp     i21_ebaddrv

;--- AL=23h: A KEY, AS IF THE KEYBOARD HAD SENT IT.  DL = a scan code.
;--- For the tests, which have nobody to press one: KBLTEST types a
;--- line through every layout with it, and through a DOS box's own
;--- INT 09h handler.  From any kind of program - it does nothing a
;--- hand on the keyboard cannot.
fF1_kbinj:
        mov     dl,[ebp+F_EDX]
        xor     dh,dh
        cmp     word ptr [ebp+F_CS],SEL_CODE32  ; a DOS box's call, as
        jne     fki_go                          ; cbuf_ok tells one: the
        cmp     word ptr [ebp+F_DS],SEL_DATA32  ; key is for its program,
        je      fki_go                          ; not for this call
        cmp     dword ptr [ebp+F_EIP],1
        jne     fki_go
        inc     dh
fki_go:
        mov     al,KLS_INJECT
        call    dword ptr ds:[IOS_KBLAYOUT]
        jmp     i21_ok

;--- AL=22h: THE KEYBOARD'S LAYOUT, which is KEYB.COM's to set.  The
;--- function is in bits 16-23 of EAX; PMDOS.INC has the registers and
;--- what a layout record is (KBL_).
;---
;--- MS-DOS's KEYB stayed resident on INT 09h with its tables.  The
;--- keyboard here is the kernel's, so KEYB is a program that runs and
;--- ends: it finds the layout in KEYBOARD.SYS and leaves it with the
;--- kernel, which keeps the one copy (kl_buf) for the keyboard driver
;--- to decode from.  The record is checked on the way in and never
;--- again - the driver follows it from an interrupt.
;---
;--- THE OLD LAYOUT IS TAKEN OUT BEFORE THE NEW ONE IS COPIED IN, so
;--- that a key pressed in between is a US key and not half of each.
fF1_keyb:
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     i21_unsup
        movzx   eax,byte ptr [ebp+F_EAX+2]
        cmp     eax,KYF_SET
        je      fkb_set
        cmp     eax,KYF_GET
        je      fkb_get
        cmp     eax,KYF_MODE
        je      fkb_mode
        cmp     eax,KYF_OFF
        je      fkb_off
        jmp     i21_unsup

fkb_set:
        mov     ecx,[ebp+F_ECX]
        cmp     ecx,KBL_KEYS
        jb      fkb_bad
        cmp     ecx,KBL_MAX
        ja      fkb_bad
        call    cbuf_dx
        jc      buf_deny
        xor     esi,esi
        xor     edx,edx
        mov     al,KLS_SET
        call    dword ptr ds:[IOS_KBLAYOUT]
        mov     esi,[ebp+F_EDX]
        mov     edi,OFFSET kl_buf
        mov     ecx,[ebp+F_ECX]
        cld
        rep     movsb
        mov     ecx,[ebp+F_ECX]
        call    kl_check
        jc      fkb_bad
        mov     esi,OFFSET kl_buf
        mov     dl,1                    ; INT 09h's stub is in the DOS
        mov     al,KLS_SET              ; data segment (vdm_lolinit)
        call    dword ptr ds:[IOS_KBLAYOUT]
        jmp     i21_ok
fkb_bad:
        jmp     i21_ebaddata

fkb_get:
        mov     ecx,KBL_KEYS
        call    cbuf_di
        jc      buf_deny
        mov     al,KLS_GET
        call    dword ptr ds:[IOS_KBLAYOUT]
        xor     edx,edx
        or      esi,esi
        jz      fkb_state
        movzx   edx,al
        inc     edx                     ; 1 loaded, 2 loaded and in use
        mov     edi,[ebp+F_EDI]
        mov     ecx,KBL_KEYS
        cld
        rep     movsb
fkb_state:
        mov     [ebp+F_EAX],edx
        jmp     i21_ok

fkb_mode:
        mov     dl,[ebp+F_EDX]
        and     dl,1
        mov     al,KLS_MODE
        call    dword ptr ds:[IOS_KBLAYOUT]
        jmp     i21_ok

fkb_off:
        xor     esi,esi
        xor     edx,edx
        mov     al,KLS_SET
        call    dword ptr ds:[IOS_KBLAYOUT]
        jmp     i21_ok

;--- AL=20h: THE FIRST MEGABYTE, FOR A PROGRAM THAT CANNOT REACH IT.
;--- The function is in bits 16-23 of EAX; PMDOS.INC has the registers.
;---
;--- A native program's segment ends where its slot does, so the
;--- interrupt vectors, the BIOS data area, the memory control blocks
;--- and driver headers of the conventional arena and every ROM are
;--- somewhere it cannot point.  That is the design, and nothing a
;--- program does for a living needs them - but PMD.EXE's whole job is
;--- to report what is there, exactly as MSD's is under DOS, and each
;--- of its pages would otherwise have needed a kernel call of its own
;--- that handed over one more table.  One call that copies bytes out
;--- is smaller than thirteen that describe them.
;---
;--- IT READS, AND NOTHING ELSE.  Every byte below 1MB is one a DOS box
;--- can already read, so this shows a native program nothing a 16-bit
;--- one could not see; what a box can also do is WRITE there, and that
;--- is what a slot is for keeping a native program from.
;---
;--- LMF_RAM is the one store, and it is the kernel's own: a byte's
;--- complement written and read back, the byte put back, interrupts
;--- off for the three instructions.  It is how "RAM" is told from
;--- "ROM" and from "nothing at all" in the adapter area - none of
;--- which reading can decide, because shadowed ROM reads the same as
;--- ROM and unused RAM can read as anything.  Kept to A0000h and up:
;--- below that everything is RAM and some of it is this kernel's.
fF1_lowmem:
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     i21_unsup
        movzx   eax,byte ptr [ebp+F_EAX+2]
        cmp     eax,LMF_READ
        je      flm_read
        cmp     eax,LMF_RAM
        je      flm_ram
        jmp     i21_unsup

flm_read:
        mov     esi,[ebp+F_EBX]
        mov     ecx,[ebp+F_ECX]
        cmp     ecx,LMF_MAXREAD
        ja      flm_bad
        cmp     esi,LMF_TOP
        jae     flm_bad
        mov     eax,esi
        add     eax,ecx
        cmp     eax,LMF_TOP
        ja      flm_bad
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        cld
        rep     movsb
        jmp     i21_ok

flm_ram:
        mov     esi,[ebp+F_EBX]
        cmp     esi,LMF_RAMLO
        jb      flm_bad
        cmp     esi,LMF_TOP
        jae     flm_bad
        xor     edx,edx
        pushfd
        cli
        mov     ah,[esi]                ; what is there now
        mov     al,ah
        not     al
        mov     [esi],al
        jmp     short flm_settle        ; a bus with nothing on it can
flm_settle:                             ; hold a value for an instruction
        cmp     [esi],al
        jne     flm_notram
        inc     edx
flm_notram:
        mov     [esi],ah
        popfd
        mov     [ebp+F_EAX],edx
        jmp     i21_ok

flm_bad:
        jmp     i21_ebaddata

;--- AL=21h: A BIOS CALL THAT ONLY ASKS.  DL = the interrupt, ESI -> a
;--- BQ_LEN record (PMDOS.INC): the registers in, and the registers,
;--- ES, DS and the flags out.
;---
;--- THE LIST IS THE POINT.  The thunk underneath will run any
;--- interrupt with any registers, and INT 15h alone has a function
;--- that moves extended memory and one that leaves real mode by
;--- itself - neither of which may be reached from ring 3 by a program
;--- that only wanted to know what model of machine it is on.  So a
;--- call goes through if its interrupt and AH (and for two of them
;--- its AL or BL) are in bq_table, and is refused if they are not.
;--- Every row is a question: none of them changes anything.
fF1_biosq:
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        jne     i21_unsup
        mov     ecx,BQ_LEN
        call    cbuf_si
        jc      buf_deny
        mov     esi,[ebp+F_ESI]
        mov     dl,[ebp+F_EDX]          ; the interrupt
        mov     dh,[esi+BQ_EAX+1]       ; and the AH it is to be given
        mov     ebx,OFFSET bq_table
fbq_scan:
        mov     al,[ebx]
        or      al,al
        jz      fbq_deny
        cmp     al,dl
        jne     fbq_next
        mov     al,[ebx+2]              ; BQK_*
        cmp     al,BQK_ANYAH
        je      fbq_go
        cmp     dh,[ebx+1]
        jne     fbq_next
        cmp     al,BQK_ANY
        je      fbq_go
        mov     ah,[esi+BQ_EAX]
        cmp     al,BQK_AL
        je      fbq_which
        mov     ah,[esi+BQ_EBX]
fbq_which:
        cmp     ah,[ebx+3]
        je      fbq_go
fbq_next:
        add     ebx,4
        jmp     short fbq_scan
fbq_deny:
        jmp     i21_eaccess

fbq_go:
        xor     ah,ah
        call    rtc_prep                ; the frame, zeroed
        mov     eax,[esi+BQ_EAX]
        mov     dword ptr ds:[RMR_EAX],eax
        mov     eax,[esi+BQ_EBX]
        mov     dword ptr ds:[RMR_EBX],eax
        mov     eax,[esi+BQ_ECX]
        mov     dword ptr ds:[RMR_ECX],eax
        mov     eax,[esi+BQ_EDX]
        mov     dword ptr ds:[RMR_EDX],eax
        mov     eax,[esi+BQ_ESI]
        mov     dword ptr ds:[RMR_ESI],eax
        mov     eax,[esi+BQ_EDI]
        mov     dword ptr ds:[RMR_EDI],eax
        mov     al,dl
        call    dword ptr ds:[IOS_REALINT]
        mov     edi,[ebp+F_ESI]
        mov     eax,dword ptr ds:[RMR_EAX]
        mov     [edi+BQ_EAX],eax
        mov     eax,dword ptr ds:[RMR_EBX]
        mov     [edi+BQ_EBX],eax
        mov     eax,dword ptr ds:[RMR_ECX]
        mov     [edi+BQ_ECX],eax
        mov     eax,dword ptr ds:[RMR_EDX]
        mov     [edi+BQ_EDX],eax
        mov     eax,dword ptr ds:[RMR_ESI]
        mov     [edi+BQ_ESI],eax
        mov     eax,dword ptr ds:[RMR_EDI]
        mov     [edi+BQ_EDI],eax
        mov     ax,word ptr ds:[RMR_ES]
        mov     [edi+BQ_ES],ax
        mov     ax,word ptr ds:[RMR_DS]
        mov     [edi+BQ_DS],ax
        mov     eax,dword ptr ds:[RMR_FLAGS]
        mov     [edi+BQ_FLAGS],eax
        jmp     i21_ok

;--- the interrupt, its AH, BQK_*, and the AL or BL that goes with it
bq_table:
        db      10h, 0Fh, BQK_ANY,   0  ; the video mode, columns and page
        db      10h, 12h, BQK_BL,  10h  ; EGA: memory, colour or mono, switches
        db      10h, 1Ah, BQK_AL,  00h  ; VGA: the display combination
        db      11h, 00h, BQK_ANYAH, 0  ; the equipment word
        db      12h, 00h, BQK_ANYAH, 0  ; conventional memory, in K
        db      14h, 03h, BQK_ANY,   0  ; a serial port's line and modem status
        db      15h, 84h, BQK_ANY,   0  ; the game port: switches and sticks
        db      15h, 88h, BQK_ANY,   0  ; extended memory, in K
        db      15h, 0C0h, BQK_ANY,  0  ; ES:BX -> the configuration table
        db      15h, 0C1h, BQK_ANY,  0  ; ES = the extended BIOS data area
        db      15h, 0D8h, BQK_AL, 00h  ; EISA: what is in a slot
        db      17h, 02h, BQK_ANY,   0  ; a printer's status
        db      0

;--- AL=28h: MODE'S PRINTERS AND SERIAL PORTS - the MDF_* functions in
;--- PMDOS.INC.  The table is md_route/md_lretry/md_cretry, which do_prn,
;--- do_aux and a box's INT 17h and INT 14h read (vdm_i17, vdm_i14).
fF1_mode:
        movzx   eax,byte ptr [ebp+F_EAX+2]
        mov     ebx,[ebp+F_EBX]
        cmp     eax,MDF_GET
        je      fmd_get
        cmp     eax,MDF_ROUTE
        je      fmd_route
        cmp     eax,MDF_RETRY
        je      fmd_retry
        cmp     eax,MDF_LPTOUT
        je      fmd_out
        jmp     i21_unsup
fmd_get:
        mov     eax,dword ptr [md_route]        ; the fourth byte is always 0
        mov     [ebp+F_EBX],eax
        mov     eax,dword ptr [md_lretry]
        mov     [ebp+F_ECX],eax
        mov     eax,dword ptr [md_cretry]
        mov     [ebp+F_EDX],eax
        jmp     i21_ok
fmd_route:
        cmp     bl,2
        ja      fmd_bad
        cmp     bh,4
        ja      fmd_bad
        movzx   eax,bl
        mov     [md_route+eax],bh
        jmp     i21_ok
fmd_retry:
        cmp     bh,RETRY_P
        ja      fmd_bad
        movzx   eax,bl
        cmp     eax,2
        jbe     fmr_lpt
        sub     eax,4
        jb      fmd_bad
        cmp     eax,3
        ja      fmd_bad
        mov     [md_cretry+eax],bh
        jmp     i21_ok
fmr_lpt:
        mov     [md_lretry+eax],bh
        jmp     i21_ok
        ; THE PRINTER'S TIME-OUT IS CUT TO 3 FOR THE BYTE, as MS-DOS's
        ; MODE cut it, so that one with nothing attached says so in a
        ; moment and not after the BIOS's whole wait for each byte.
fmd_out:
        cmp     bl,2
        ja      fmd_bad
        movzx   edx,bl
        mov     cl,byte ptr ds:[BDA_LPTTIME+edx]
        cmp     cl,3
        jbe     fmt_send
        mov     byte ptr ds:[BDA_LPTTIME+edx],3
fmt_send:
        mov     al,bh                   ; INT 17h AH=00h, BH on port BL
        mov     ah,00h
        call    md_int17
        mov     byte ptr ds:[BDA_LPTTIME+edx],cl
        movzx   eax,ah
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
fmd_bad:
        jmp     i21_ebaddata

;--- AL=18h: DELETE PROTECTION'S STATE.  EAX = UNDF_* bits, ECX = the
;--- share of the free space kept files may hold.  UNDELETE.EXE asks,
;--- so that it can say why nothing is being kept.
fF1_undel:
        movzx   eax,byte ptr [undel_on] ; 1 = UNDF_ON
        mov     [ebp+F_EAX],eax
        mov     dword ptr [ebp+F_ECX],UNDEL_PCT
        jmp     i21_ok

;--- AL=19h: EDX -> a path.  41h, except that the file is not kept.
;--- For a program deleting a copy it has just made safe elsewhere.
fF1_delperm:
        mov     byte ptr [rcy_perm],1
        jmp     f41_go

;--- AL=17h: ONE CD-ROM DRIVE.  DL = the unit, EDI -> CDU_LEN bytes,
;--- ECX = the units there are.  PMIO fills the record from its own
;--- tables and asks the drive nothing, so it is the same with the
;--- tray open - for a unit on an IDE channel or on a SCSI adapter.
;--- The record is cleared first for fF1_disk's reason: a caller that
;--- ignores the carry reads an absent unit as absent.
fF1_cdunit:
        mov     ecx,CDU_LEN
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        push    edi
        xor     eax,eax
        mov     ecx,CDU_LEN / 4
        rep     stosd
        pop     edi
        mov     al,[ebp+F_EDX]
        mov     [edi+CDU_UNIT],al
        mov     ah,SSF_CDDESC
        call    dword ptr ds:[IOS_SCSI]         ; -> ECX = units
        mov     [ebp+F_ECX],ecx
        jc      fF1_nodisk
        jmp     i21_ok

;--- AL=1Ch: THE SCSI BUSES.  Bits 16-23 of EAX = SCF_ADAPTER or
;--- SCF_DEVICE, DL = which, EDI -> the record; ECX = how many there
;--- are, valid on CF too.  PMIO's own rows, copied out: an adapter,
;--- or a device of any type that answered on one of their buses.
fF1_scsi:
        mov     ecx,HBA_LEN
        cmp     byte ptr [ebp+F_EAX+2],SCF_ADAPTER
        je      fF1_scsilen
        mov     ecx,SDV_LEN
        cmp     byte ptr [ebp+F_EAX+2],SCF_DEVICE
        jne     i21_unsup
fF1_scsilen:
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        mov     al,[ebp+F_EDX]
        mov     ah,SSF_ADAPTER
        cmp     byte ptr [ebp+F_EAX+2],SCF_ADAPTER
        je      fF1_scsiask
        mov     ah,SSF_DEVICE
fF1_scsiask:
        call    dword ptr ds:[IOS_SCSI]         ; -> ECX = how many
        mov     [ebp+F_ECX],ecx
        jc      fF1_nodisk
        jmp     i21_ok

;--- AL=16h: THE DISK CACHE.  Bits 16-23 of EAX = a CCF_* function,
;--- documented with the equates in PMDOS.INC.  The status record is
;--- filled by CACHE.INC, which is where the names of the counters
;--- stay; the drive call is the same routine INT 2Fh 4A10h/3 runs.
;---
;--- A COMMIT WITH NO CACHE IS NOT AN ERROR.  dos_commit flushes the
;--- filesystem's own buffers whether or not there is a sector cache
;--- under them, which is what AH=0Dh has always done, so the call
;--- means the same thing on a CACHE=OFF machine; CCF_DRIVE on one
;--- answers "nothing is cached" for every real letter, and the
;--- program reads CSTF_ON first in any case.
fF1_cache:
        mov     ah,[ebp+F_EAX+2]
        cmp     ah,CCF_STATUS
        je      fF1_cstat
        cmp     ah,CCF_COMMIT
        je      fF1_ccommit
        cmp     ah,CCF_RESET
        je      fF1_creset
        cmp     ah,CCF_DRIVE
        je      fF1_cdrive
        jmp     i21_unsup
fF1_cstat:
        mov     ecx,CST_LEN
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        call    cache_status
        jmp     i21_ok
fF1_creset:
        call    cache_reset
        jmp     i21_ok
fF1_ccommit:
        call    dos_commit
        jmp     i21_ok
fF1_cdrive:
        mov     al,[ebp+F_EDX]
        mov     dl,[ebp+F_EDX+1]
        call    cache_drvctl                    ; -> AL = the CCM_* bits
        jc      fF1_baddrv
        movzx   eax,al
        mov     [ebp+F_EAX],eax
        jmp     i21_ok

;--- AL=14h: THE DISKETTE DRIVE.  Bits 16-23 of EAX = an FDF_* function
;--- (PMDOS.INC), DL = the drive, 0 or 1, and the rest as that function
;--- says - except that DL is taken, so where PMIO's call wants a count
;--- of heads in DX this one wants it in DH.  CF and AL = the BIOS's
;--- status if it could not be done.
;---
;--- FORMAT is what it is for.  Laying down a track is INT 13h AH=05h,
;--- a native program has no INT 13h, and a volume with no boot sector
;--- has no letter that INT 26h could be pointed at either.
;---
;--- WHATEVER THE KERNEL HOLDS ABOUT THAT DISK GOES FIRST, flushed and
;--- then forgotten, for the reason INT13.INC gives at i13_reflect: the
;--- medium is about to become a different disk.
fF1_floppy:
        mov     al,[ebp+F_EDX]
        cmp     al,2
        jae     fF1_nodisk
        mov     ah,[ebp+F_EAX+2]
        cmp     ah,FDF_TYPE
        je      fF1_fdgo
        cmp     ah,FDF_END
        je      fF1_fdgo
        push    eax
        mov     ah,0
        xor     ebx,ebx
        mov     ecx,0FFFFFFFFh
        call    vol_syncdrv
        mov     ah,1
        xor     ebx,ebx
        mov     ecx,0FFFFFFFFh
        call    vol_syncdrv
        pop     eax
fF1_fdgo:
        mov     ebx,[ebp+F_EBX]
        mov     ecx,[ebp+F_ECX]
        mov     edx,[ebp+F_EDX]
        cmp     ah,FDF_SETGEO
        jne     fF1_fdcall
        movzx   edx,dh                  ; PMIO takes the heads in DX, and
        movzx   ecx,cl                  ; a program's DL was the drive
fF1_fdcall:
        call    dword ptr ds:[IOS_FLOPPY]
        jc      fF1_fdbad
        cmp     byte ptr [ebp+F_EAX+2],FDF_TYPE
        jne     fF1_fddone              ; the one that answers in registers
        mov     [ebp+F_EBX],ebx
        mov     [ebp+F_ECX],ecx
        mov     [ebp+F_EDX],edx
fF1_fddone:
        jmp     i21_ok
fF1_fdbad:
        movzx   eax,ah
        jmp     i21_fail

;--- AL=15h: what the boot-time probes saw.  EDI -> PLOG_LEN bytes, laid
;--- out by the PLM_ and PLI_ equates.  \TESTS\HWPROBE prints them.
fF1_plog:
        mov     ecx,PLOG_LEN
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        call    dword ptr ds:[IOS_PROBELOG]
        jmp     i21_ok

;--- AL=13h: the coprocessor.  -> EAX = FPUF_* flags (PMDOS.INC): is
;--- there one, may SSE be used, and how its errors arrive.  CR0 and
;--- CR4 say all of it and ring 3 can read neither.
fF1_fpu:
        mov     eax,[fps_flags]
        mov     [ebp+F_EAX],eax
        jmp     i21_ok

;--- AL=0Fh: MOUNT AN IMAGE FILE AS A DRIVE LETTER.
;---   EDX -> the ASCIIZ path of the file
;---   BL  = the letter to give it, 0 = A:, or FFh for the next free
;---   BH  = 1 to mount it read-only
;---   -> AL = the letter it took, or CF with AX = a DOS error.
;---
;--- AL=10h: UNMOUNT ONE.  BL = the letter.
;---
;--- AL=11h: DESCRIBE ONE.  BL = 0..7, EDI -> 100 bytes.  CF if that
;--- slot holds nothing.  The layout is at img_report.
;---
;--- THE THREE OF THEM ARE A KERNEL CALL RATHER THAN A DEVICE OR A
;--- CONFIG.SYS LINE because a mount has to happen while the machine
;--- is running - that is the entire point of it - and because MOUNT
;--- is a native ring-3 program that cannot reach drv_tbl to do any of
;--- this for itself.  Same argument as AL=9 and AL=0Ah, one more
;--- time.
; The PATH is not measured, and that is deliberate rather than an
; omission: no other call in this kernel measures one.  3Dh, 3Ch, 41h
; and 56h all take a pointer and read until the NUL, because the
; length of a path is not known until it has been read and a caller
; cannot be asked for one it has not got.  cbuf_ok guards what the
; kernel WRITES - AL=11h's buffer below is measured for exactly that
; reason - and being stricter here than everywhere else would only
; refuse a legal path that happens to sit near the top of a program.
fF1_imount:
        mov     esi,[ebp+F_EDX]
        mov     eax,[ebp+F_EBX]
        xor     ah,ah                   ; BH is a boolean at the API and
        cmp     byte ptr [ebp+F_EBX+1],0
        je      fF1_imro
        mov     ah,IMF_RO               ; ...IMF_RO inside
fF1_imro:
        call    img_mount
        jc      fF1_imbad
        movzx   eax,al
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
fF1_imbad:
        jmp     i21_fail

fF1_iumount:
        mov     al,[ebp+F_EBX]
        mov     ah,[ebp+F_EBX+1]        ; BH: a memory image's changes
        mov     edx,[ebp+F_EDX]
        call    img_umount
        jc      fF1_imbad
        jmp     i21_ok

;--- AL=2Bh: an image held in memory.  Both buffers are the caller's
;--- and both are checked whole before IMAGE.INC sees them: IMEM_LOAD
;--- reads ECX bytes at ESI, IMEM_COPY writes up to ECX at EDI.
fF1_imem:
        mov     eax,[ebp+F_EAX]
        shr     eax,16
        cmp     al,IMEM_LOAD
        je      fF1_imload
        cmp     al,IMEM_COPY
        je      fF1_imcopy
        jmp     i21_unsup
fF1_imload:
        mov     ecx,[ebp+F_ECX]
        call    cbuf_si
        jc      buf_deny
        mov     esi,[ebp+F_ESI]
        mov     ecx,[ebp+F_ECX]
        mov     edx,[ebp+F_EDX]
        mov     al,[ebp+F_EBX]
        xor     ah,ah
        cmp     byte ptr [ebp+F_EBX+1],0
        je      fF1_imlro
        mov     ah,IMF_RO
fF1_imlro:
        call    img_memload
        jc      fF1_imbad
        movzx   eax,al
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
fF1_imcopy:
        mov     ecx,[ebp+F_ECX]
        call    cbuf_di
        jc      buf_deny
        mov     al,[ebp+F_EBX]
        mov     edi,[ebp+F_EDI]
        mov     ecx,[ebp+F_ECX]
        call    img_memcopy
        mov     [ebp+F_ECX],ecx         ; the length, or the room needed
        jc      fF1_imbad
        mov     [ebp+F_EDX],edx
        jmp     i21_ok

fF1_ireport:
        mov     ecx,100
        call    cbuf_di
        jc      buf_deny
        movzx   ecx,byte ptr [ebp+F_EBX]
        mov     edi,[ebp+F_EDI]
        call    img_report
        jc      fF1_irno
        jmp     i21_ok
fF1_irno:
        jmp     i21_enofile

;--- AL=0Ah: the IDE controller and how its disks are being talked to.
;--- DL = a device index 0-7, or FFh for the controller itself.
;---
;---   a device:    AL = flags - 01h present, 02h LBA48, 04h LBA,
;---                08h bus-master DMA, 10h 32-bit PIO, 20h ATAPI
;---                AH = what chose its mode, ATI_* in PMDOS.INC
;---                EAX bits 16-23 = its channel's cable, ATC_*: bit 0
;---                set for 80 conductors, bits 4-6 who said so
;---                EAX bits 24-31 = the Ultra DMA modes the drive
;---                offers, a bit each
;---                EBX = its channel's bus-master base port
;---                CL = the transfer mode in force, as SET FEATURES
;---                spells it (40h+n UDMA, 20h+n multiword, 0 = PIO)
;---                CH = the mode the BIOS left it in
;---                EDX = total sectors
;---   controller:  EAX = disks found, EBX = PCI vendor:device,
;---                ECX = the bus-master register block,
;---                EDX = the prog-if byte, bits 8-11 the host family
;---                if it is one whose timing PM-DOS writes (1 Intel
;---                PIIX, 2 Intel ICH, 3 VIA, 0 none of them), bits
;---                12-15 that host's fastest Ultra DMA mode or 0Fh,
;---                bit 16 set if PCI answered at all, bit 17 if an
;---                engine was found, bits 18-19 the IDECABLE= policy,
;---                24-27 the IDEDMA= one and 28-31 the IDE32= one
;---
;--- SAME ARGUMENT AS AL=9 MAKES FOR EXPANDED MEMORY, and it is worth
;--- restating because it is the reason this family keeps growing: a
;--- native program runs at ring 3 with no I/O privilege, so it cannot
;--- read a controller's registers even to describe them, and the DOS
;--- box that could is a different machine's worth of state.  A report
;--- about the hardware has to be asked for from inside the kernel.

;--- AL=0Bh: PARK.  EDX -> an ASCIIZ path of a 16-bit program, or 0.
;
; Leaves protected mode for good, hands the machine to RMDOS.SYS, and
; comes back when the program RMDOS ran has ended.  EAX is its exit
; code.  See DOSPARK.INC for what survives the trip and what does not.
;
; THIS IS THE CALL WINDOWS WILL EVENTUALLY COME IN THROUGH, from the
; 1605h handler rather than from a program - which is why it takes a
; program to run at all: it is the same machinery with something
; smaller than Windows on the other end of it, so that the mode switch
; can be tested before there is a Windows in the picture to blame.
fF1_park:
        mov     esi,[ebp+F_EDX]
        call    park_run
        jc      fF1_parkbad
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
fF1_parkbad:
        jmp     i21_fail

;--- AL=1Bh: RESTART THE MACHINE, for a program that has changed what
;--- the drive letters are - FDISK, at the end of a session that wrote
;--- a partition table.  Ctrl-Alt-Del restarts it too, but from inside
;--- the keyboard's interrupt and with nothing written, which is safe
;--- at a prompt (the prompt has just committed) and not in the middle
;--- of a program.  So this commits first, as the prompt does, and
;--- restarts only when nothing is left owing: a block still dirty
;--- afterwards is a write that failed, and restarting would throw
;--- away the only copy of it.
fF1_reboot:
        call    dos_commit
        cmp     dword ptr [cache_dirty],0
        jne     fF1_rbfail
        call    nd_halt                         ; the 32-bit drivers' DMA
                                                ; stopped first (NDLOAD.INC)
        call    dword ptr ds:[IOS_REBOOT]       ; and nothing after it runs
fF1_rbfail:
        mov     ax,ERR_WRFAULT
        jmp     i21_fail

;--- AL=1Eh: SWITCH THE MACHINE OFF, for SHUTDOWN.EXE.  AL=1Bh's
;--- argument, with a step in front of it and one behind.  In front:
;--- ACPI is looked for before anything is written, so a machine that
;--- cannot be switched off is left exactly as it was.  Then every file
;--- a program has written to and not closed gets its directory entry
;--- written, as 68h would - a restart is followed by a boot that finds
;--- the file as far as it got, and so is a power-off, but nothing will
;--- ever close this one.  Then the caches, which also put back each
;--- volume's clean-shutdown bit (VOLFLAG.INC), and only when nothing
;--- is left owing, the power.
fF1_power:
        cmp     byte ptr [ebp+F_EAX+2],PWF_QUERY
        je      fF1_pwquery
        mov     al,ACPF_FIND
        call    dword ptr ds:[IOS_ACPI]
        jc      fF1_pwnone
        mov     esi,OFFSET sft_tbl
        mov     ecx,MAX_HANDLES
fF1_pwsft:
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jz      fF1_pwnext
        call    sft_flush                       ; nothing unless it was written
fF1_pwnext:
        add     esi,SFT_LEN
        loop    fF1_pwsft
        call    dos_commit
        cmp     dword ptr [cache_dirty],0
        jne     fF1_rbfail
        call    nd_halt                         ; the 32-bit drivers' DMA
                                                ; stopped first (NDLOAD.INC)
        mov     al,ACPF_OFF
        call    dword ptr ds:[IOS_ACPI]         ; and nothing after it runs,
        mov     ax,ERR_STAYEDON                 ; unless the power stayed on
        jmp     i21_fail
fF1_pwnone:
        cmp     al,ACPE_NONE
        mov     ax,ERR_NOACPI                   ; MOV: the flags are the CMP's
        je      fF1_pwfail
        mov     ax,ERR_NOSOFTOFF
fF1_pwfail:
        jmp     i21_fail

;--- PWF_QUERY: what was found, for HWPROBE.  The registers go back on
;--- a failure too, as far as the search got: a machine that has ACPI
;--- and cannot be switched off is the one that needs explaining.
fF1_pwquery:
        mov     al,ACPF_REPORT
        call    dword ptr ds:[IOS_ACPI]
        mov     [ebp+F_EBX],ebx
        mov     [ebp+F_ECX],ecx
        mov     [ebp+F_EDX],edx
        mov     [ebp+F_ESI],esi
        mov     [ebp+F_EDI],edi
        jc      fF1_pwnone
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
;--- AL=12h: THE BUSES.  Handed to PMIO as it came and handed back as
;--- it returns, for the reason AL=0Ah gives: a program at ring 3
;--- cannot look at the hardware even to describe it.
fF1_bus:
        mov     eax,[ebp+F_EAX]
        shr     eax,8                   ; AH = the function: it arrives
                                        ; above AX, which is F112h
        ; THE PLUG AND PLAY CALLS TAKE A BUFFER, and PMIO fills one as
        ; ring 0, so it is asked about first, as every buffer is.
        mov     ecx,[ebp+F_ECX]
        mov     edx,[ebp+F_EDI]
        cmp     ah,BUS_PNPRES
        je      fbs_buf
        mov     ecx,256
        cmp     ah,BUS_PNPREGS
        je      fbs_buf
        mov     ecx,[ebp+F_ECX]
        shl     ecx,1
        mov     edx,[ebp+F_ESI]
        cmp     ah,BUS_PNPSET
        jne     fbs_go
        cmp     dword ptr [ebp+F_ECX],256
        ja      buf_deny                ; more pairs than a card has registers
fbs_buf:
        push    eax
        mov     eax,edx
        call    cbuf_ok
        pop     eax
        jc      buf_deny
fbs_go:
        mov     ebx,[ebp+F_EBX]
        mov     ecx,[ebp+F_ECX]
        mov     edx,[ebp+F_EDX]
        mov     esi,[ebp+F_ESI]
        mov     edi,[ebp+F_EDI]
        call    dword ptr ds:[IOS_BUS]
        jc      fF1_busbad
        mov     [ebp+F_EAX],eax
        mov     [ebp+F_EBX],ebx
        mov     [ebp+F_ECX],ecx
        mov     [ebp+F_EDX],edx
        mov     [ebp+F_ESI],esi
        mov     [ebp+F_EDI],edi
        jmp     i21_ok
fF1_busbad:
        jmp     i21_fail

fF1_ide:
        mov     al,[ebp+F_EDX]
        call    dword ptr ds:[IOS_ATAINFO]
        mov     [ebp+F_EAX],eax
        mov     [ebp+F_EBX],ebx
        mov     [ebp+F_ECX],ecx
        mov     [ebp+F_EDX],edx
        jmp     i21_ok

;--- AL=9: expanded memory.  EAX = 1 if there is a manager, EBX = the
;--- page frame segment, ECX = pages in the system, EDX = pages free.
;---
;--- IT HAS TO BE ASKED FOR HERE because INT 67h is served to V86
;--- guests and MEM.EXE is a native program at ring 3: it cannot make
;--- the call it would be reporting.  That is the same argument this
;--- whole family exists to make - a report that has to reach inside
;--- the kernel is a report proving the kernel has no way to ask.
fF1_ems:
        xor     eax,eax
        mov     [ebp+F_EBX],eax
        mov     [ebp+F_ECX],eax
        mov     [ebp+F_EDX],eax
        cmp     dword ptr [ems_have],0
        je      fF1_emsno
        mov     eax,[ems_frame]
        mov     [ebp+F_EBX],eax
        mov     eax,[ems_total]
        mov     [ebp+F_ECX],eax
        call    ems_avail
        mov     [ebp+F_EDX],eax
        mov     eax,1
fF1_emsno:
        mov     [ebp+F_EAX],eax
        jmp     i21_ok
fF1_ver:
        mov     word ptr [ebp+F_EBX],PMDOS_MAJOR * 256 + PMDOS_MINOR
        jmp     i21_ok

;--- AL=7: is the null-pointer guard armed? -> AL = 1 if it is.
;--- Worth a call of its own because the guard is four debug registers
;--- and an emulator is entitled not to implement those.  Without this,
;--- a test program that writes through a null pointer and survives
;--- cannot tell "PM-DOS did not arm it" from "the CPU underneath us
;--- ignored it" - and those are a bug and a footnote respectively.
fF1_null:
        call    dword ptr ds:[IOS_NULLGET]
        mov     [ebp+F_EBX],ebx         ; DR7, straight out of the CPU
        mov     [ebp+F_EAX],al
        jmp     i21_ok

;--- AL=2Eh: the files open on a drive.  DL = the drive (0 = default,
;--- 1 = A:) -> EAX = sft_count's answer.  Nothing is mounted: the
;--- table says which drive each file is on.  A kernel older than
;--- 2026-12-26 answers CF and AX = ERR_FUNC, which a program can only
;--- take as "not known".
fF1_nopen:
        mov     al,[ebp+F_EDX]
        call    drv_arg
        jc      fF1_baddrv
        call    sft_count               ; -> ECX
        mov     [ebp+F_EAX],ecx
        jmp     i21_ok
fF1_vol:
        call    f73_dldrv               ; the caller's DL: 0 = default, 1 = A:
        jc      fF1_baddrv
        mov     al,[fat_type]
        cmp     byte ptr [vol_fs],FS_EXFAT
        jne     fF1_width
        mov     al,F1T_EXFAT            ; not a FAT width: see PMDOS.INC
fF1_width:
        mov     [ebp+F_EAX],al
        jmp     i21_ok
;--- AL=2: remount drive DL (0 = default, 1 = A:).  For FORMAT: the
;--- volume has been rewritten UNDERNEATH the kernel, so every cached
;--- notion of it is discarded - never flushed, because the dirt
;--- describes a dead filesystem - and the BPB is read afresh.  The
;--- drive's current directory comes back at the root, fat_mount's
;--- own doing.
fF1_rem:
        mov     al,[ebp+F_EDX]
        call    drv_arg
        jc      fF1_baddrv
        call    vol_select              ; swap its state in (a failed
                                        ; mount still swaps - fine)
        call    vol_discard
        mov     byte ptr [fat_ok],0
        call    vol_select              ; and mount it afresh
        jc      fF1_baddrv
        jmp     i21_ok

;--- AL=3: the interpreter's own path, ASCIIZ into the buffer at EDX
;--- (SHELLNAME_MAX bytes is always enough).  COMSPEC has to name the
;--- interpreter that is actually running, and after a CONFIG.SYS
;--- SHELL= line the KERNEL is the only thing that knows which one it
;--- loaded - the shell cannot see its own command line's name.
fF1_shell:
        mov     ecx,SHELLNAME_MAX
        call    cbuf_dx
        jc      buf_deny
        mov     edi,[ebp+F_EDX]
        mov     esi,OFFSET shell_name
        mov     ecx,SHELLNAME_MAX       ; with the NUL, which is written
        call    net_copyz               ; even if the name is cut short
        jmp     i21_ok

;--- AL=4: what the machine has, as opposed to what the arena has left.
;--- 36h reports disks and there was never an equivalent for memory:
;--- real DOS's answer was "walk the MCB chain and add it up", which
;--- tells you about the arena and nothing about the machine.  MEM.EXE
;--- prints both and they should agree to within a rounding error.
fF1_mem:
        mov     eax,dword ptr ds:[GV_MEMKB]
        mov     [ebp+F_EAX],eax
        mov     eax,[arena_top]
        mov     [ebp+F_EBX],eax
        jmp     i21_ok

;--- AL=8: a memory arena, one block at a time.  DL = which arena
;--- (0 = the kernel's, above 2MB; 1 = the conventional one a DOS box
;--- lives in; 2 = upper memory), EBX = which block counting from zero,
;--- EDI -> a 16-byte
;--- record.  CF when EBX is past the end, so a caller walks until it
;--- is told to stop and cannot loop for ever on a damaged chain.
;---
;--- THIS EXISTS BECAUSE MEM CAN NO LONGER READ EITHER ARENA.  It
;--- walked the headers itself - the kernel's from the pointer 52h
;--- hands out, and the conventional chain where it lies below 1MB -
;--- which is exactly what MEM did under real DOS, and worked here for
;--- the same reason: the program and the kernel shared an address
;--- space.  They do not now.  The fix is the one v0.19 arrived at when
;--- MEM stopped being an internal command: a report that has to reach
;--- inside the kernel is a report proving the kernel has no way to
;--- ask.  It had no way to ask.  Now it has.
;---
;--- THE RECORD IS NOT EITHER HEADER, and that is deliberate.  The two
;--- chains have different shapes - sixteen flat bytes with an owner id
;--- up here, a byte signature and a paragraph count down there - and
;--- handing out both raw would put that difference in every caller.
;--- One shape, and the kernel does the translating.
fF1_mcb:
        mov     ecx,[ebp+F_EBX]         ; which block
        cmp     byte ptr [ebp+F_EDX],0
        jne     fF1_mlow

;--- the kernel's arena ----------------------------------------------
        mov     ebx,ARENA_BASE
fF1_mwalk:
        cmp     ebx,[arena_top]
        jae     fF1_mend
        jecxz   fF1_mgot
        cmp     dword ptr [ebx+MCB_SIG],SIG_END
        je      fF1_mend                ; the terminator ends the walk, and
        dec     ecx                     ; is itself the last block reported
        mov     eax,[ebx+MCB_SIZE]
        add     eax,MCB_LEN
        add     ebx,eax
        jmp     short fF1_mwalk
fF1_mgot:
        mov     eax,[ebx+MCB_SIG]
        mov     dword ptr [f8_rec+F8_SIG],eax
        mov     eax,[ebx+MCB_SIZE]
        mov     dword ptr [f8_rec+F8_SIZE],eax
        mov     eax,[ebx+MCB_OWNER]
        mov     dword ptr [f8_rec+F8_OWNER],eax
        mov     dword ptr [f8_rec+F8_ADDR],ebx
        jmp     fF1_mout

;--- and the one below 1MB, in the same terms -------------------------
;--- ONE CHAIN, TWO REGIONS, AND THE CALLER ASKS FOR ONE OF THEM.
;--- Conventional and upper memory are the same chain when they are
;--- linked, and a walk that handed back all of it would leave every
;--- caller to work out where the boundary was - which means every
;--- caller reading umb_head, which is a word in a segment a ring-3
;--- program cannot reach.  So the region is the selector, the kernel
;--- does the classifying, and the index counts only blocks in the
;--- region asked for.
fF1_mlow:
        movzx   edx,byte ptr [ebp+F_EDX]
        mov     ebx,V86_TPA
fF1_lwalk:
        cmp     ebx,[lm_chtop]
        jae     fF1_mend
        cmp     byte ptr [ebx+RMCB_SIG],'M'
        je      fF1_lone
        cmp     byte ptr [ebx+RMCB_SIG],'Z'
        jne     fF1_mend                ; not a header: the chain is over
fF1_lone:
        mov     eax,ebx
        call    umb_isupper
        jz      fF1_lislow
        cmp     edx,F8_UPPER
        je      fF1_lmine
        jmp     short fF1_lskip
fF1_lislow:
        cmp     edx,F8_CONV
        jne     fF1_lskip
fF1_lmine:
        jecxz   fF1_lgot
        dec     ecx
fF1_lskip:
        cmp     byte ptr [ebx+RMCB_SIG],'Z'
        je      fF1_mend                ; 'Z' is the last one there is
        movzx   eax,word ptr [ebx+RMCB_LEN]
        shl     eax,4
        add     ebx,eax
        add     ebx,RMCB_SIZE
        jmp     short fF1_lwalk
fF1_lgot:
        ; DOWN THERE THE SIGNATURE SAYS WHERE THE CHAIN ENDS AND THE
        ; OWNER SAYS WHETHER THE BLOCK IS FREE; up here the signature
        ; says both.  So the record is filled from the owner, and 'Z'
        ; has already done its other job by stopping the walk.
        mov     edx,SIG_USED
        cmp     word ptr [ebx+RMCB_OWN],0
        jne     fF1_lsig
        mov     edx,SIG_FREE
fF1_lsig:
        mov     dword ptr [f8_rec+F8_SIG],edx
        movzx   eax,word ptr [ebx+RMCB_LEN]
        shl     eax,4
        mov     dword ptr [f8_rec+F8_SIZE],eax
        movzx   eax,word ptr [ebx+RMCB_OWN]
        mov     dword ptr [f8_rec+F8_OWNER],eax
        mov     dword ptr [f8_rec+F8_ADDR],ebx

fF1_mout:
        mov     ecx,F8_LEN
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        mov     esi,OFFSET f8_rec
        mov     ecx,F8_LEN / 4
        rep     movsd
        jmp     i21_ok
fF1_mend:
        jmp     i21_enofile           ; "there is no such one"

;--- AL=5: an INT 24h handler is leaving without returning.
;---
;--- The kernel locks INT 24h against itself while a handler runs, so
;--- that an error raised inside one is failed rather than asked
;--- about, and it unlocks when the handler IRETs.  A handler that
;--- goes home instead - COMMAND longjmps back to its prompt for both
;--- ^C and Abort, because the alternative is reloading the shell off
;--- the floppy that just failed - would leave the lock on for good
;--- and every critical error after it would answer itself.  So it
;--- says so first.  Real DOS's error-mode flag lives in the SDA and
;--- gets put back by hand for exactly the same reason.
fF1_crit:
        call    crit_unwound            ; and no program's end is swept

        ; AND THE HANDLER ITSELF IS NOT COMING BACK.  This call already
        ; meant "I am leaving by a route of my own" - it exists because
        ; COMMAND longjmps home from its critical-error handler and its
        ; ^C handler rather than IRETing, and the kernel's error-mode
        ; lock would otherwise be carried away with it.  A ring-3
        ; handler leaving that way strands one more thing: the frame
        ; r3_thunk parked for the IRET that is never going to happen,
        ; and the ring-0 stack pointer aimed just below it.  Both go
        ; back to the top here.
        call    r3_abandon

        ; The InDOS count is set to ONE and not to zero, and the one is
        ; this very call: i21_r0 is about to decrement it on the way
        ; out, so zero here would leave it at 0FFh - a kernel that
        ; believes it is 255 calls deep, which every TSR in the world
        ; would then refuse to pop up over.  Everything the abandoned
        ; handler was inside of is gone; this call is all that is left.
        mov     byte ptr ds:[DOS_INDOS],1
        jmp     i21_ok

;--- AL=6: describe logical drive DL (0 = A:) into the 12-byte record
;--- at EDI - the volume table entry, verbatim.  CX comes back as the
;--- number of letters that exist at all.
;---
;--- It is a diagnostic, and it is here because a partition scan that
;--- cannot be looked at is a partition scan nobody can debug: "DIR E:
;--- says invalid drive" does not distinguish a scan that missed the
;--- partition from a mount that failed on it.
fF1_drv:
        movzx   eax,byte ptr [drv_count]
        mov     [ebp+F_ECX],eax
        mov     al,[ebp+F_EDX]
        cmp     al,MAX_DRIVES
        jae     fF1_baddrv
        call    drv_slot                ; -> EBX
        mov     ecx,DRV_LEN
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        mov     esi,ebx
        mov     ecx,DRV_LEN / 4
        rep     movsd
        jmp     i21_ok

fF1_baddrv:
        jmp     i21_ebaddrv

;=====================================================================
; AL=0Ch - one PHYSICAL DISK.  DL = a BIOS drive number, EDI -> a
;          DSK_LEN record.  ECX comes back = how many disk numbers the
;          block layer has room for from 80h, whether or not they are
;          there: 12 since 2026-11-17, the eight hard disks 80h-87h and
;          the four USB units 88h-8Bh (6 before, 80h-81h and 82h-85h).
;          DSK_FLAGS says what the disk is as well: DSKF_SOLID or
;          DSKF_SPINS when the disk has said.  A RAM disk's unit number
;          (a letter's DRV_BIOS) fails, with DSK_FLAGS = DSKF_MEMORY.
;
; AL=0Dh - read raw sectors off one.  DL = the BIOS drive, EBX = the
;          first LBA, ECX = how many, EDI -> the buffer.
; AL=0Eh - write them back, same registers.
;
; THIS IS THE CALL FDISK IS FOR, and it is deliberately not INT 25h.
; 25h and 26h address a DRIVE LETTER, which is to say a volume, and a
; program editing a partition table is asking about the disk the
; volumes live on: the sector it most needs - LBA 0, the table itself
; - is outside every letter on the machine and unreachable through an
; API that starts by naming one.  There is no letter for a disk on
; purpose, so the disk has to be named directly.
;
; A LETTER'S CACHED STATE IS NOT INVALIDATED HERE and must not be.
; F1h AL=2 already exists for that and takes a letter, which is the
; right granularity: this call cannot know which volumes a written
; sector belonged to, and guessing would either throw away every
; mounted volume on the machine for a write to unallocated space or
; miss the one that mattered.  FDISK re-mounts what it changed, and
; tells the user to reboot when it has changed what a letter IS.
;
; The count is capped at ABS_MAXSEC because the buffer is a caller's
; and the length is the hole - see buf_ok, whose whole entry is about
; a call that pointed somewhere legal and asked for too much of it.
; cbuf_ok measures the WHOLE transfer rather than its first byte.
;=====================================================================
ABS_MAXSEC      EQU     128             ; 64K a call, which is both the
                                        ; largest useful chunk and small
                                        ; enough that the multiply below
                                        ; cannot overflow

fF1_disk:
        mov     eax,MAX_PHYS + USB_MAXUNITS     ; the hard disks, 80h to 87h,
        mov     [ebp+F_ECX],eax                 ; and then the USB units, 88h up

        mov     al,[ebp+F_EDX]
        mov     [f1d_drive],al          ; EAX is scratch from here on

        mov     edi,[ebp+F_EDI]
        mov     eax,edi
        mov     ecx,DSK_LEN
        call    cbuf_ok
        jc      buf_deny

        ; Cleared FIRST, so that a caller which ignores the carry reads
        ; a disk that is not there as absent rather than as whatever
        ; its own buffer held a moment ago.
        push    edi
        xor     eax,eax
        mov     ecx,DSK_LEN / 4
        rep     stosd
        pop     edi

        mov     al,[f1d_drive]
        mov     [edi+DSK_BIOS],al

        ; A RAM DISK IS NOT A PHYSICAL DISK, so the call fails for one
        ; as it always has, and FORMAT and FDISK see no change.  The flag
        ; is for a program asking what a letter is stored on
        call    dl_unitmem
        jc      fF1_dskreal
        mov     byte ptr [edi+DSK_FLAGS],DSKF_MEMORY
        jmp     fF1_nodisk
fF1_dskreal:
        mov     al,[f1d_drive]
        cmp     al,80h
        jb      fF1_nodisk
        cmp     al,USB_DRV0 + USB_MAXUNITS
        jae     fF1_nodisk

        ; A USB UNIT STANDING IN FOR A BIOS DRIVE IS THAT DRIVE'S DISK
        ; (usb_adopt), and is reported under the BIOS number alone, so
        ; that FDISK does not list one stick twice
        cmp     al,USB_DRV0
        jb      fF1_dsknotusb
        push    edx
        push    edi
        movzx   edx,al
        sub     dl,USB_DRV0
        mov     edi,OFFSET usb_model
        mov     al,USF_UNIT
        call    dword ptr ds:[IOS_USB]  ; -> CH = the BIOS drive, or 0
        pop     edi
        pop     edx
        jc      fF1_dsknotusb
        test    ch,ch
        jnz     fF1_nodisk
fF1_dsknotusb:
        mov     al,[f1d_drive]

        call    dword ptr ds:[IOS_DRVGEO]       ; CX = spt, DX = heads,
        jc      fF1_nodisk                      ; EBX = C*H*S
        mov     [edi+DSK_SPT],cx
        mov     [edi+DSK_HEADS],dx
        mov     [edi+DSK_CHS],ebx

        ; Cylinders are derived rather than asked for, because 08h does
        ; not report them as a count: it reports the highest number,
        ; packed into two registers, and every caller that unpacks that
        ; by hand gets the off-by-one wrong once.  C*H*S divided by
        ; H*S is the same answer with nothing to get wrong.
        push    eax
        mov     eax,ebx
        movzx   ebx,cx
        movzx   ecx,dx
        imul    ebx,ecx
        xor     edx,edx
        or      ebx,ebx
        jz      fF1_nocyl
        div     ebx
        cmp     eax,0FFFFh
        jbe     fF1_cylok
        mov     eax,0FFFFh              ; a disk past CHS's reach: say so
fF1_cylok:                              ; in the field's own units
        mov     [edi+DSK_CYLS],ax
fF1_nocyl:
        pop     eax

        mov     al,[f1d_drive]
        call    dword ptr ds:[IOS_DRVPARM]      ; EBX = the true capacity
        jc      fF1_nototal
        mov     [edi+DSK_TOTAL],ebx
fF1_nototal:
        mov     byte ptr [edi+DSK_FLAGS],DSKF_PRESENT
        mov     al,[f1d_drive]
        call    dword ptr ds:[IOS_DRVMEDIUM]    ; DSKF_SOLID, DSKF_SPINS or 0
        or      [edi+DSK_FLAGS],al
        cmp     byte ptr [f1d_drive],USB_DRV0
        jae     fF1_diskremov
        ; a BIOS drive a USB unit stands in for (usb_adopt) is the same
        ; stick, and FDISK need not restart the machine for it either
        mov     al,[f1d_drive]
        push    edx
        call    usb_aliasunit
        pop     edx
        jc      fF1_diskdone
fF1_diskremov:
        or      byte ptr [edi+DSK_FLAGS],DSKF_REMOVABLE  ; a USB disk: FDISK
                                        ; need not restart the machine
fF1_diskdone:
        jmp     i21_ok

fF1_nodisk:
        jmp     i21_ebaddrv

;--- the raw sectors -------------------------------------------------
; One routine with a flag, because the two differ in exactly one call
; and every check before it has to be the same check: a write that is
; validated differently from a read is a write that gets through a
; hole the read closed.
fF1_absrd:
        xor     ah,ah
        jmp     short fF1_abs
fF1_abswr:
        mov     ah,1
fF1_abs:
        mov     [f1d_write],ah
        mov     al,[ebp+F_EDX]
        mov     [f1d_drive],al
        cmp     al,2                    ; a diskette: FORMAT, on a disk
        jb      fF1_absdrv              ; with no boot sector to mount
        cmp     al,80h
        jb      fF1_nodisk
        cmp     al,USB_DRV0 + USB_MAXUNITS      ; the IDE slots and the USB units
        jae     fF1_nodisk
fF1_absdrv:

        mov     ecx,[ebp+F_ECX]
        or      ecx,ecx
        jz      fF1_absnone             ; nothing asked for, nothing done
        cmp     ecx,ABS_MAXSEC
        ja      fF1_absmany

        mov     eax,[ebp+F_EDI]
        push    ecx
        shl     ecx,9                   ; sectors -> bytes, the WHOLE
        call    cbuf_ok                 ; transfer and not its first byte
        pop     ecx
        jc      buf_deny

        mov     edi,[ebp+F_EDI]
        mov     ebx,[ebp+F_EBX]         ; the LBA - and NOT a pointer, which
                                        ; is why 0Dh and 0Eh carry P_DI alone
                                        ; in vdm_subptr
        mov     al,[f1d_drive]
        cmp     byte ptr [f1d_write],0
        jne     fF1_abswrgo
        ; THE CACHE SITS BETWEEN THE VOLUME AND THE DISK, AND THIS CALL
        ; GOES ROUND IT: so what is owed to those sectors goes out first,
        ; and a raw read sees the disk as the filesystem believes it is
        call    cache_flushrange        ; AL drive, EBX LBA, ECX count
        call    dword ptr ds:[IOS_RDBLK]
        jc      fF1_absbad
        jmp     i21_ok
fF1_abswrgo:
        inc     dword ptr [fat_nfepoch] ; the free counts may be wrong now,
        inc     dword ptr [rcy_wgen]    ; and so may RECYCLE.INC's summary
        call    dword ptr ds:[IOS_WRBLK]
        jc      fF1_absbad
        ; ...and a raw write makes every cached copy of those sectors
        ; stale: FORMAT's new boot sector was read back from the cache
        ; as the blank one it replaced, and the remount said "invalid
        ; media" over a volume that was perfectly good (2026-10-13)
        mov     al,[f1d_drive]
        mov     ebx,[ebp+F_EBX]
        mov     ecx,[ebp+F_ECX]
        call    cache_droprange
        ; sector 0 of a USB disk rewritten - FDISK making or deleting a
        ; partition - places the letter on it afresh at its next use,
        ; where a fixed disk waits for a restart (usb_relayout)
        cmp     dword ptr [ebp+F_EBX],0
        jne     i21_ok
        mov     al,[f1d_drive]
        call    usb_relayout
        jmp     i21_ok

fF1_absnone:
        jmp     i21_ok
fF1_absmany:
        jmp     i21_ebaddata

; WHICH failure, as DOS numbers it: the BIOS's status goes through the
; table INT 24h is shown codes from, and a critical-error code plus 19
; is DOS's own extended error for it - 13h write protected, 15h not
; ready, 17h CRC, 1Bh sector not found, 1Fh anything else.  It was
; always 1Fh, which was enough for FORMAT and FDISK (they test the
; carry), and not enough for DISKCOPY, which has to tell a disk that
; wants a format from one that wants its tab moved or its door shut.
fF1_absbad:
        movzx   edi,ah
        call    crit_map                ; -> EDI = CERR_*
        lea     eax,[edi+13h]
        jmp     i21_fail

f1d_drive       db      0
f1d_write       db      0


;=====================================================================
; 1Bh - allocation information for the default drive
; 1Ch - the same for the drive in DL
;
;   AL = sectors per cluster        CX = bytes per sector
;   DX = total clusters             DS:BX -> the media descriptor byte
;   AL = FFh means the drive is not there
;
; THE POINTER IS THE INTERESTING PART and it is the 52h lesson again:
; a call that answers an ADDRESS has to answer one its caller can hold,
; and half this kernel's callers are real-mode programs that cannot
; hold anything above 1MB.  So the byte lives in the guest-visible
; block with the list of lists, the flat address of it is what goes
; back in EBX, and vdm_dsptr turns that into DS:BX for a guest without
; needing to know which call it came from.
;
; DS:BX, not ES:BX.  DOS really did move the caller's DS here, which is
; why every program that calls 1Bh pushes DS first.
;=====================================================================
fn1B:
        mov     al,[cur_drive]
        jmp     short f1B_sel
fn1C:
        call    f73_dldrv               ; DL: 0 = the default drive
        jc      f1B_bad
        jmp     short f1B_have
f1B_sel:
        call    vol_select
        jc      f1B_bad
f1B_have:

        ; No low block, no answer.  It is allocated at boot out of
        ; conventional memory and four paragraphs have never failed,
        ; but returning a kernel pointer here would be handing back
        ; exactly the address a 16-bit caller cannot use - which is
        ; the bug this call was written to avoid.
        movzx   edx,word ptr ds:[vdm_lolseg]
        or      edx,edx
        jz      f1B_bad
        shl     edx,4
        mov     al,[fat_media]
        mov     [edx+GLOL_MEDIA],al
        add     edx,GLOL_MEDIA
        mov     [ebp+F_EBX],edx

        call    vol_lgeom
        mov     byte ptr [ebp+F_EAX],al
        mov     [ebp+F_ECX],cx

        mov     eax,[fat_totclus]       ; 16-bit register, so it saturates
        cmp     eax,0FFFFh              ; exactly as fn36 saturates
        jbe     f1B_tot
        mov     eax,0FFFFh
f1B_tot:
        mov     [ebp+F_EDX],ax
        jmp     i21_ok
f1B_bad:
        mov     byte ptr [ebp+F_EAX],0FFh
        jmp     i21_ok

;=====================================================================
; 1Fh - the default drive's drive parameter block
; 32h - the same for the drive in DL, 0 = the default and 1 = A:
;
;   AL = 0, DS:BX -> the block
;   AL = FFh: no such drive, or a CD-ROM, which has no block under
;   MSCDEX either
;
; THE BLOCK IS THE DRIVE'S SLOT IN THE CHAIN the list of lists points
; at (GDPB_ in PMDOS.INC, VDM.INC's vdm_dpbfresh), written afresh here
; from the volume just selected - which MOUNTS it, as DOS's 32h reads
; the disk to build its block - so a program that asks this and a
; program that walks the chain find the same block at the same
; address.  The flat address goes back in EBX and vdm_dsptr turns it
; into DS:BX, as 1Bh's media byte goes back.
;
; Both were refused until 2026-10-09, with the carry and error 1, which
; no DOS answers here: a caller that tests AL for FFh, as these two have
; always been tested, took AL = 1 for success and its own DS:BX for a
; drive parameter block.
;=====================================================================
fn1F:
        mov     al,[cur_drive]
        jmp     short f32_sel
fn32:
        call    f73_dldrv               ; DL: 0 = the default drive
        jc      f32_bad
        jmp     short f32_have
f32_sel:
        call    vol_select
        jc      f32_bad
f32_have:
        cmp     byte ptr [vol_fs],FS_FAT
        jne     f32_bad
        cmp     word ptr ds:[vdm_lolseg],0
        je      f32_bad                 ; nowhere a 16-bit caller can reach
        movzx   ebx,al
        push    esi
        call    vdm_dpbstate            ; it gets one?
        pop     esi
        jc      f32_bad
        call    vdm_dpbfresh            ; the chain, this one included
        push    edi
        call    vdm_dpbaddr             ; -> EDI, flat
        mov     [ebp+F_EBX],edi
        pop     edi
        mov     byte ptr [ebp+F_EAX],0
        jmp     i21_ok
f32_bad:
        mov     byte ptr [ebp+F_EAX],0FFh
        jmp     i21_ok

;=====================================================================
; 38h - country information.  DS:DX -> a 34-byte buffer, BX = country.
;
; THE COUNTRY IN USE IS THE ONE COUNTRY= NAMED, and the United States
; where CONFIG.SYS named none.  Another country asked for is read out
; of COUNTRY.SYS there and then (NLS.INC, nls_load) - MS-DOS needed
; NLSFUNC resident for that - and one the file does not have is
; refused rather than answered with somebody else's punctuation,
; because a program that formats a date from a wrong answer produces a
; wrong date and never finds out.
;
; The case-map field is a FAR CALL a program may make to uppercase a
; character.  It points at twelve bytes in the DOS data segment that
; look AL up in the table 6502h hands out (GNLS_CASEMAP).  It was a
; bare RETF while the only table was the identity.
;
; TWENTY-FOUR BYTES ARE WRITTEN, up to the list separator, and the ten
; reserved ones after it are the caller's as they were: MS-DOS copies
; the table its own comment lays out, which ends there (DOS4SRC
; dos\getset.asm, $INTERNATIONAL), and MS-DOS 6.22 leaves bytes 18h-21h
; of a buffer filled with a pattern alone (measured, KC61.TXT round 3).
; This zeroed them until 2026-12-23 (AFTER-REVIEW item 61 SQ10).  A DOS
; program's 38h comes here through vdm_country, a native's directly.
;=====================================================================
CTRY_OUT        EQU     CTRY_RESERVED   ; what 38h writes of the 34 bytes

fn38:
        ; AL = 0 asks about the country in use, AL = 1 to FEh names
        ; one, and AL = FFh means the code is in BX.  Setting a country
        ; is the same call with DX = FFFFh.
        movzx   ebx,byte ptr [ebp+F_EAX]
        cmp     bl,0FFh
        jne     f38_which
        movzx   ebx,word ptr [ebp+F_EBX]
f38_which:
        cmp     word ptr [ebp+F_EDX],0FFFFh
        je      f38_set
        cmp     bx,word ptr [ctry_code]
        jne     f38_named
        xor     ebx,ebx                 ; EBX = 0: the one in use
f38_named:
        mov     ecx,CTRY_OUT
        call    cbuf_dx
        jc      buf_deny
        mov     esi,OFFSET ctry_block
        or      ebx,ebx
        jz      f38_copy
        mov     eax,ebx                 ; another country's, in the code
        movzx   edx,word ptr [ctry_page]        ; page in use
        xor     ecx,ecx
        call    nls_load
        jc      f38_wrong
        mov     esi,OFFSET nls_sinfo
f38_copy:
        mov     edi,[ebp+F_EDX]
        mov     ecx,CTRY_OUT
        rep     movsb

        ; The case-map far call, patched in rather than stored: the
        ; segment is not known until vdm_lolinit has run.
        mov     edi,[ebp+F_EDX]
        call    nls_mapptr
        mov     [edi+CTRY_CASEMAP],eax

        ; BX is where the country code is documented to come back, and
        ; AX is where MS-DOS 6.22 ALSO puts it - the reference books
        ; say "AX destroyed", and what real DOS actually destroys it
        ; with is the answer.  Checked against 6.22 by dumping every
        ; register after the call on both; see TOOLS\CTRYDMP.ASM.
        or      ebx,ebx
        jnz     f38_code
        movzx   ebx,word ptr [ctry_code]
f38_code:
        mov     word ptr [ebp+F_EAX],bx
        mov     word ptr [ebp+F_EBX],bx
        jmp     i21_ok

        ; A SET answers as MS-DOS 6.22 without NLSFUNC (measured, KC61.TXT
        ; round 4): AX the code now in use, BX as it came, and code 0 -
        ; AL = 0, or FFh with BX = 0 - refused with AX = 1, as a country
        ; with no table is.  A country COUNTRY.SYS has is still switched
        ; to, which there needed NLSFUNC, and answers AX = 0, as 6.22
        ; with NLSFUNC does (measured, KC61.TXT round 5).  Until
        ; 2026-12-23 a set wrote the code into BX as well, took code 0
        ; for the one in use, and a country with no table was AX = 2
        ; (AFTER-REVIEW item 61 KQ15); until 2026-12-24 a switch answered
        ; AX = the new code (KQ19).
f38_set:
        or      ebx,ebx
        jz      f38_wrong
        cmp     bx,word ptr [ctry_code]
        je      f38_setok               ; the one in use already
        mov     eax,ebx
        movzx   edx,word ptr [ctry_page]
        mov     cl,1
        call    nls_load
        jc      f38_wrong
        mov     word ptr [ebp+F_EAX],0  ; switched
        jmp     i21_ok
f38_setok:
        mov     ax,word ptr [ctry_code]
        mov     word ptr [ebp+F_EAX],ax
        jmp     i21_ok
f38_wrong:
        jmp     i21_unsup               ; 1, as 6.22 answers a country it
                                        ; has no table for

;=====================================================================
; 5Ch - lock and unlock a region of a file.  AL = 0 lock, 1 unlock,
;       BX = the handle, CX:DX = the first byte, SI:DI = how many.
;
; SHARE.INC KEEPS THE LOCKS, since v0.60, and refuses one that
; overlaps another on the same file - which is what SHARE.EXE did
; and what a database that locks a record is relying on when it
; then writes it.  This used to be a stub that succeeded, on the
; argument that a single-tasking machine has no second party to
; exclude; it does have a second HANDLE, and a program that opens a
; file twice and locks through one is told about the other now.  A
; device has no records: done.
;
; WITH SHARE=OFF IT IS 1, "invalid function", for a file on this
; machine and for a device, as MS-DOS 6.22 answers every 5Ch without
; SHARE.EXE (measured, FCB2.TXT, item 9; share_lock).  It granted
; everything until 2026-12-20, on the belief that a DOS without SHARE
; did; none did.  A file on a share is the redirector's, SHARE or not,
; as DOS gives it over (net_lock, NETFS.INC; LCK, 2026-12-21).
;
; The handle is checked either way, first.  Succeeding on a handle the
; program never opened would hide a real bug in it.
;=====================================================================
fn5C:
        mov     al,[ebp+F_EAX]
        cmp     al,1
        ja      f5C_func
        call    sft_getbx                 ; CF set = not an open handle
        jc      f5C_handle
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jz      f5C_file
        cmp     byte ptr [share_on],0
        jne     f5C_ok                  ; a device has no records
f5C_file:                               ; (SHARE=OFF: share_lock says 1)
        movzx   ebx,word ptr [ebp+F_ECX]
        shl     ebx,16
        mov     bx,word ptr [ebp+F_EDX] ; EBX = the first byte
        movzx   ecx,word ptr [ebp+F_ESI]
        shl     ecx,16
        mov     cx,word ptr [ebp+F_EDI] ; ECX = how many
        mov     al,[ebp+F_EAX]          ; lock or unlock
        test    dword ptr [esi+SFT_FLAGS],SFTF_NET      ; LCK: a share's is
        jnz     net_lock                                ; the server's (NETFS.INC)
        call    share_lock
        jc      f5C_refused
f5C_ok:
        jmp     i21_ok
f5C_refused:
        jmp     i21_fail                ; AX = 21h or 24h, as SHARE said
f5C_handle:
        jmp     i21_ebadh
f5C_func:
        jmp     i21_unsup

;=====================================================================
; 63h - the DBCS lead-byte table.  DS:SI -> it, and the table is a
;       list of start/end byte pairs ending in a zero word.
;
; An empty table is a complete answer, not a refusal: it says every
; byte is a single character, which is true of every codepage this
; kernel has.  Programs call this to find out whether they must walk
; strings two bytes at a time, and "no" is a useful answer.
;
; AL = 1 and AL = 2 are the DOS 4 interim console flag, which nothing
; outside the Far East ever set.
;=====================================================================
fn63:
        mov     al,[ebp+F_EAX]
        or      al,al
        jnz     f63_interim
        movzx   eax,word ptr ds:[vdm_lolseg]
        or      eax,eax
        jz      f63_none
        shl     eax,4
        add     eax,GLOL_DBCS
        mov     [ebp+F_ESI],eax
        mov     byte ptr [ebp+F_EAX],0
        jmp     i21_ok
f63_none:
        jmp     i21_unsup
f63_interim:
        cmp     al,2
        ja      f63_none
        mov     byte ptr [ebp+F_EDX],0  ; the flag, always off
        jmp     i21_ok

;=====================================================================
; 67h - set the maximum handle count.  BX = how many.
;
; SUCCEEDS, ALWAYS, and the reason is a difference in shape rather
; than a shortcut.  In DOS this call grows the per-process handle
; table, whose default 20 is what programs are trying to escape.
; PM-DOS has no per-process table to grow - sft_tbl is global and
; MAX_HANDLES deep - so there is nothing for the call to do and no
; state for it to change.
;
; Refusing would be worse than useless: a program asks for a hundred
; handles at startup as insurance and then opens five.  Failing it
; stops a program that was never going to run out.  One that really
; does open more than MAX_HANDLES is told so at the open, which is
; the same answer DOS gives when the table it just grew fills up.
;=====================================================================
fn67:
        jmp     i21_ok

;=====================================================================
; 6Ch - extended open.  BX = mode, CX = attributes, DX = action,
;       DS:SI -> path.  AL must be 0.
;
; THE SAME CALL AS 716Ch WITH A SHORTER NAME.  The long-filename form
; was written first because that is what the LFN API needed, and it
; takes its arguments in exactly the registers the classic call uses -
; so this is an entry point rather than an implementation.  What 6Ch
; buys is software that predates the LFN API and still wants the one
; thing 3Dh and 3Ch cannot express between them: open-or-create as a
; single decision, with the answer to "which did you do" in CX.
;=====================================================================
fn6C:
        cmp     byte ptr [ebp+F_EAX],0
        jne     f6C_bad                 ; 6C00h is the only form defined
        jmp     fn716C
f6C_bad:
        jmp     i21_unsup

;=====================================================================
; 65h - extended country information.
;
; WHAT IS ANSWERED AND WHAT IS REFUSED, on purpose.  The subfunctions
; divide into two kinds.  The ones that DO something - capitalise a
; character, a string, decide whether a keystroke means yes - are
; answered, because they are small, they are exactly right for a
; single-codepage system, and a program that has to write its own is
; a program that will get a different answer from DOS.
;
; The ones that hand back a TABLE - 02h uppercase, 04h filename
; uppercase, 05h filename terminators, 06h collating sequence, 07h
; DBCS - answer a far pointer into the DOS data segment, where
; vdm_lolinit built them (GNLS_ in PMDOS.INC).  THEY WERE REFUSED
; UNTIL v0.60, on the belief that a program refused one falls back to
; its own.  Something real asked, and did not: MS-DOS's FIND follows
; 6507h's pointer without looking at the carry flag and SORT copies
; however many bytes 6506h's garbage length said, so FIND matched
; nothing and SORT hung the box.  The answer is five bytes at ES:DI -
; the subfunction, and the pointer - and CX = 5.
;=====================================================================
fn65:
        mov     al,[ebp+F_EAX]
        cmp     al,01h
        je      f65_info
        mov     edx,GNLS_UPCASE
        cmp     al,02h
        je      f65_table
        cmp     al,04h                  ; file names: the same table
        je      f65_table
        mov     edx,GNLS_TERM
        cmp     al,05h
        je      f65_table
        mov     edx,GNLS_COLLATE
        cmp     al,06h
        je      f65_table
        mov     edx,GNLS_DBCS           ; NOT GLOL_DBCS - see GNLS_
        cmp     al,07h
        je      f65_table
        cmp     al,20h
        je      f65_capchar
        cmp     al,21h
        je      f65_capstr
        cmp     al,22h
        je      f65_capasciz
        cmp     al,23h
        je      f65_yesno
        cmp     al,0A0h                 ; DOS 7's three for file names: the
        je      f65_capchar             ; same table, so the same answers
        cmp     al,0A1h
        je      f65_capstr
        cmp     al,0A2h
        je      f65_capasciz
        jmp     i21_unsup             ; anything not invented yet

;--- 01h: the country block, with the extended header on the front ---
; ES:DI -> buffer, CX = how big it is, BX = a code page and DX = a
; country, each FFFFh for the one in use.  DOS truncates to the buffer
; rather than failing, which is what lets a DOS 4 program call a DOS 6
; kernel and get the part it understands - and says in CX how much it
; wrote.
;
; A pair that is not the one in use is read out of COUNTRY.SYS, as 38h
; reads another country.  The answer is built whole and then cut to
; the buffer as MS-DOS cuts it (DOS4SRC dos/getset.asm): the length
; word is what follows it - country, code page and the block, 38 - or
; as much of that as CX left room for; CX comes back as what was
; written, and AX as the code page the system started in.  Five bytes
; is the least it will write into.
f65_info:
        movzx   ecx,word ptr [ebp+F_ECX]
        cmp     ecx,5
        jb      f65_small
        movzx   eax,word ptr [ebp+F_EDX]
        cmp     eax,0FFFFh
        jne     f65_ctry
        movzx   eax,word ptr [ctry_code]
f65_ctry:
        movzx   edx,word ptr [ebp+F_EBX]
        cmp     edx,0FFFFh
        jne     f65_page
        movzx   edx,word ptr [ctry_page]
f65_page:
        mov     esi,OFFSET ctry_block
        cmp     ax,word ptr [ctry_code]
        jne     f65_other
        cmp     dx,word ptr [ctry_page]
        je      f65_build
f65_other:
        xor     ecx,ecx
        call    nls_load
        jc      i21_enofile             ; 2 (38h's answer is 1)
        mov     esi,OFFSET nls_sinfo
f65_build:
        mov     edi,OFFSET f65_ans
        mov     byte ptr [edi],1        ; info id
        mov     word ptr [edi+1],CTRY_SIZE + 4
        mov     word ptr [edi+3],ax
        mov     word ptr [edi+5],dx
        add     edi,7
        mov     ecx,CTRY_SIZE
        rep     movsb
        call    nls_mapptr              ; the case-map call - same patch as
        mov     dword ptr [f65_ans+7+CTRY_CASEMAP],eax  ; fn38, same reason

        movzx   ecx,word ptr [ebp+F_ECX]
        sub     ecx,3                   ; the room after the length word
        cmp     ecx,CTRY_SIZE + 4
        jbe     f65_fit
        mov     ecx,CTRY_SIZE + 4
f65_fit:
        mov     word ptr [f65_ans+1],cx
        add     ecx,3
        call    cbuf_di
        jc      buf_deny
        mov     word ptr [ebp+F_ECX],cx
        mov     ax,word ptr [ctry_syspage]
        mov     word ptr [ebp+F_EAX],ax
        mov     edi,[ebp+F_EDI]
        mov     esi,OFFSET f65_ans
        rep     movsb
        jmp     i21_ok
f65_small:
        jmp     i21_unsup

;--- 02h/04h/05h/06h/07h: a table - EDX is its offset in the segment --
; The tables are the country's in use and there is one set of them, so
; a call that names another country or code page in DX and BX is
; refused, as MS-DOS refuses it with no NLSFUNC loaded.  FFFFh in
; either is "the one in use", and is what a program passes.
f65_table:
        cmp     word ptr [ebp+F_ECX],5
        jb      f65_small
        movzx   eax,word ptr [ebp+F_EDX]
        cmp     eax,0FFFFh
        je      f65_tctry
        cmp     ax,word ptr [ctry_code]
        jne     f65_small
f65_tctry:
        movzx   eax,word ptr [ebp+F_EBX]
        cmp     eax,0FFFFh
        je      f65_tpage
        cmp     ax,word ptr [ctry_page]
        jne     f65_small
f65_tpage:
        mov     ecx,5
        call    cbuf_di
        jc      buf_deny
        mov     edi,[ebp+F_EDI]
        mov     al,[ebp+F_EAX]
        mov     [edi],al                ; which table this is
        movzx   eax,word ptr ds:[vdm_lolseg]
        shl     eax,16
        mov     ax,dx
        mov     [edi+1],eax             ; and where
        mov     word ptr [ebp+F_ECX],5
        mov     ax,word ptr [ctry_syspage]
        mov     word ptr [ebp+F_EAX],ax
        jmp     i21_ok

;--- 20h: capitalise the character in DL ------------------------------
; ASCII's letters, and for 80h and up the table 6502h hands out - one
; table and one answer, whichever way a program asks.  With no
; COUNTRY= line it is code page 437's built-in table (VDM.INC
; vdm_nlsup437), which gives 82h the plain E as MS-DOS 6.22 does.
f65_capchar:
        mov     al,[ebp+F_EDX]
        call    nls_upchar
        mov     byte ptr [ebp+F_EDX],al
        jmp     i21_ok

;--- 21h: capitalise CX bytes at DS:DX --------------------------------
f65_capstr:
        movzx   ecx,word ptr [ebp+F_ECX]
        jecxz   f65_strdone
        call    cbuf_dx                 ; of them are measured, not just
        jc      buf_deny                ; the first (r3_flat's share)
        mov     esi,[ebp+F_EDX]
f65_strloop:
        mov     al,[esi]
        call    nls_upchar
        mov     [esi],al
        inc     esi
        dec     ecx
        jnz     f65_strloop
f65_strdone:
        jmp     i21_ok

;--- 22h: the same, to the terminating zero ---------------------------
f65_capasciz:
        mov     esi,[ebp+F_EDX]
f65_azloop:
        mov     al,[esi]
        or      al,al
        jz      f65_azdone
        call    nls_upchar
        mov     [esi],al
        inc     esi
        jmp     short f65_azloop
f65_azdone:
        jmp     i21_ok

;--- 23h: is DL a yes or a no? ----------------------------------------
; -> AX = 0 no, 1 yes, 2 neither.  The one place a country's answer
; really does change the behaviour of ordinary software, which is why
; DOS gave it a call of its own instead of leaving programs to compare
; against 'Y'.  The letters are the country's - J and N in Germany, O
; and N in France - and Y and N where COUNTRY.SYS gives none.
f65_yesno:
        mov     al,[ebp+F_EDX]
        call    nls_upchar
        mov     ah,al
        mov     al,[ctry_yes]
        call    nls_upchar
        cmp     al,ah
        je      f65_yes
        mov     al,[ctry_no]
        call    nls_upchar
        cmp     al,ah
        je      f65_no
        mov     word ptr [ebp+F_EAX],2
        jmp     i21_ok
f65_yes:
        mov     word ptr [ebp+F_EAX],1
        jmp     i21_ok
f65_no:
        mov     word ptr [ebp+F_EAX],0
        jmp     i21_ok
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; Dispatch table 00h..6Ch
;=====================================================================
i21_table:
        dd      fn00,      fn01,      fn02,      fn03       ; 00-03
        dd      fn04,      fn05,      fn06,      fn07       ; 04-07
        dd      fn08,      fn09,      fn0A,      fn0B       ; 08-0B
        dd      fn0C,      fn0D,      fn0E,      fn0F       ; 0C-0F
        dd      fn10,      fn11,      fn12,      fn13       ; 10-13
        dd      fn14,      fn15,      fn16,      fn17       ; 14-17
        dd      i21_unsup, fn19,      fn1A,      fn1B       ; 18-1B
        dd      fn1C,      i21_unsup, i21_unsup, fn1F       ; 1C-1F
        dd      i21_unsup, fn21,      fn22,      fn23       ; 20-23
        dd      fn24,      fn25,      i21_unsup, fn27       ; 24-27
        dd      fn28,      fn29,      fn2A,      fn2B       ; 28-2B
        dd      fn2C,      fn2D,      fn2E,      fn2F       ; 2C-2F
        dd      fn30,      i21_unsup, fn32,      fn33       ; 30-33
        dd      fn34,      fn35,      fn36,      fn37       ; 34-37
        dd      fn38,      fn39,      fn3A,      fn3B       ; 38-3B
        dd      fn3C,      fn3D,      fn3E,      fn3F       ; 3C-3F
        dd      fn40,      fn41,      fn42,      fn43       ; 40-43
        dd      fn44,      fn45,      fn46,      fn47       ; 44-47
        dd      fn48,      fn49,      fn4A,      fn4B       ; 48-4B
        dd      fn4C,      fn4D,      fn4E,      fn4F       ; 4C-4F
        dd      fn50,      fn51,      fn52,      i21_unsup  ; 50-53
        dd      fn54,      i21_unsup, fn56,      fn57       ; 54-57
        dd      fn58,      fn59,      fn5A,      fn5B       ; 58-5B
        dd      fn5C,      fn5D,      i21_unsup, i21_unsup  ; 5C-5F
        dd      fn60,      i21_unsup, fn62,      fn63       ; 60-63
        dd      i21_unsup, fn65,      fn66,      fn67       ; 64-67
        dd      fn68,      fn69,      fn68,      i21_unsup  ; 68-6B
                                                            ; 6Ah is 68h under
                                                            ; its DOS 4 name;
                                                            ; 6Bh is the one DOS
                                                            ; documented as doing
                                                            ; nothing at all
        dd      fn6C                                        ; 6C

; AND THE TABLE REALLY IS THAT LONG.  i21_entry indexes this with any
; AH below I21_MAXFN, so a table one entry short does not fail at
; assembly or produce a wrong answer - it CALLS whatever dword follows
; it, which here would be the DOS state below.  Counted rather than
; trusted, because the comment on I21_MAXFN is only as good as the two
; tables agreeing with it.
IF ($ - i21_table) NE I21_MAXFN * 4
        .ERR    <i21_table does not cover 00h..I21_MAXFN-1>
ENDIF

;=====================================================================
; DOS state
;=====================================================================
dta_ptr     dd  OFFSET default_dta
default_dta db  43 dup(0)
cur_psp     dd  0                       ; whose handles are being opened -
                                        ; none until shell_restart makes
                                        ; the interpreter's slot

; OWNER IDS.  Handles and memory blocks are tagged with one of these
; rather than with a PSP address, because a nested program is loaded
; into the same slot as its parent and therefore has the SAME PSP
; ADDRESS - so the address cannot tell a child from the parent it
; would otherwise be closing files and freeing memory out from under.
; Monotonic: an id is never reused, so a stale tag can never match a
; live program.
cur_own     dd  1                       ; who is running now
next_own    dd  2                       ; the next id to hand out

; The 22h/23h/24h handlers lifted out of a terminating program's PSP,
; held here for the few instructions between "the PSP is still ours"
; and "the unwind is finished" - see term_vectors.
term_vec22  dd  0
term_vec23  dd  0
term_vec24  dd  0
term_tag22  dd  -1, -1, -1              ; ...and whose each was: get_vtag
sv_val      dd  (EXEC_MAX + 1) * 3 dup(0)       ; the three a PSP saved,
sv_tag      dd  (EXEC_MAX + 1) * 3 dup(-1)      ; and whose, by EXEC depth
exit_code   db  0
exit_type   db  0                       ; ...and how it ended, 4Dh's AH:
                                        ; a DOS program's VDX_*, else 0
name_buf    db  11 dup(0)
name2_buf   db  11 dup(0)
open_mode   dd  0
open_share  dd  OM_COMPAT OR OM_RDWR    ; the whole mode byte of the open
                                        ; in progress, sharing bits and
                                        ; all: 3Dh and 6Ch set it from the
                                        ; caller, a create or an FCB open
                                        ; is compat read/write, as SHARE
                                        ; judged those.  SHARE.INC reads it
open_stamp  dd  0                       ; the opened file's time and date
sft_nextstamp dd 1                      ; the next SFT claim id.  Never 0.

; HOW FAR 21h/29h GOT, as a distance rather than an address.  It lives
; out here rather than in FCB.INC because the two bridges that need it
; - the DOS box's and the DPMI host's - are assembled before that file
; is, and because what it is for belongs with the frame it describes:
; 29h is the only DOS function whose answer is a pointer register, and
; every caller reaches it through a different kind of pointer.  A
; distance is the one form all three can use.
p29_adv     dd  0
last_err    dw  0                       ; what 59h reports; set by i21_fail
err_onnet   db  0                       ; 1: last_err came from a share
                                        ; (2: an FCB call's there, locus 3;
                                        ; ERRAT_CALL: at call_loc, PMDOS.INC)
call_loc    db  1                       ; the locus the call is at: what
                                        ; 59h says (err_live, err_classify)
con_pending db  0                      ; second byte of an extended key,
                                        ; waiting for the next raw-mode read
create_new  db  0                       ; 3Ch may truncate; 5Bh and 5Ah may not
            db  0,0,0
cr_attr     dd  0                       ; create_core's attribute argument
verify_on   db  0                       ; 2Eh/54h.  See fn2E for why it is a
                                        ; setting and not a behaviour
            dw  0

f5a_tail    dd  0                       ; where 5Ah appends its name
f5a_seed    dd  0
f5a_try     dd  0

; The 38h answer, copied out whole.  The case-map far call is patched
; over on the way out - see fn38 - because the segment it points into
; is not known until the guest block has been allocated.
;
; THE UNITED STATES, UNTIL COUNTRY= SAYS OTHERWISE: nls_use (NLS.INC)
; writes another country's block over this one, and the code, the code
; page and the rest of what goes with it are beside nls_load there.
ctry_block:
            dw  0                       ; mm/dd/yy
            db  '$',0,0,0,0             ; currency symbol
            db  ',',0                   ; thousands
            db  '.',0                   ; decimal
            db  '-',0                   ; date separator
            db  ':',0                   ; time separator
            db  0                       ; symbol leads, no space
            db  2                       ; cents
            db  0                       ; 12-hour
            dd  0                       ; case map - patched per call
            db  ',',0                   ; data list separator
            db  10 dup(0)               ; reserved
            db  0,0                     ; and 6501h's answer, built whole
f65_ans     db  CTRY_SIZE + 7 dup(0)    ; before it is cut to the buffer
            db  0,0,0

; The register structure INT 28h is issued through.  Padded to a
; multiple of four because it is zeroed with STOSD and RMCS_LEN is 32h,
; which is not one - the last two bytes would otherwise be somebody
; else's.
idle_rmcs   db  ((RMCS_LEN + 3) / 4) * 4 dup(0)
clusbuf_clus dd -1
std_ch      db  0                       ; one-byte bounce for std_in/out

; EXEC state
exec_psp    dd  0                       ; the child's PSP, flat
exec_stack  dd  0                       ; the stack its header asked for
exec_entry  dd  0                       ; its entry point, as a slot offset
exec_nh     dd  -1                      ; exec_load: the share's handle, or -1
exec_noff   dd  0                       ; ...and where in the file the image is
exec_cursor dd  0
exec_left   dd  0
exec_clus   dd  0
exec_bssend dd  0
exec_bsssz  dd  0                       ; the header's BSS field, for the save
exec_depth  dd  0                       ; how many programs deep we are
exec_err    dd  0                       ; error code across a stack switch

; The path and the command tail are COPIED here before a program is
; loaded.  Both arrive as pointers into the CALLER's memory, and for a
; nested EXEC the caller's memory is the very slot about to be
; overwritten - so reading them later would read the new program.
exec_path   db  EXEC_PATH_MAX dup(0)
exec_qpath  db  LFN_MAX dup(0)          ; exec_path through 7160h, which
                                        ; writes up to LFN_MAX: the tail
                                        ; of the child's environment
exec_tail   db  132 dup(0)
exec_envlen dd  0                       ; and the environment, which has the
                                        ; same problem twice over - see
                                        ; exec_cpenv.  exec_env itself is
                                        ; in _KBSS2, below.
exec_sig   db  EXEC_SIGLEN dup(0)      ; the front of a file, where it says
                                        ; whose kind of executable it is -
                                        ; see d32_find
exec_skip   dd  0                       ; exec_load: how far into the cluster
                                        ; in clus_buf the image starts

; THE ENVIRONMENT'S COPY IS NOT IN THE FILE: nearly 4K of nothing until
; exec_cpenv fills it, so it is in _KBSS2 after clus_buf, where adding to
; it moves nothing a bus master is pointed at (DOSMAIN.ASM).  It is
; written before it is read on every EXEC, and dos_entry zeroes it.
_DDATA    ENDS
_KBSS2  SEGMENT
exec_env    db  SLOT_ENVMAX dup(?)
IF SLOT_ENVMAX AND 3
        .ERR    what follows exec_env in _KBSS2 is not on a dword
ENDIF
_KBSS2  ENDS
_DDATA    SEGMENT

; One record per nesting level, describing the program that is WAITING
; - not the one running.
exec_stk    db  EXEC_MAX * XN_LEN dup(0)

f73_rec     db  F73_SIZE dup(0)         ; 7303h's answer, built whole
f73_dpb     db  F72_SIZE dup(0)         ; ...and 7302h's, the same way
f73_drv     db  0                       ; the drive DL named (7302h, 7304h)
            db  0,0,0
absbx       dd  0                       ; 25h/26h: the caller's own EBX, to
                                        ; hand back where the flattened one
                                        ; would otherwise go
f75_lba     dd  0                       ; 7305h's packet, taken apart before
f75_cnt     dd  0                       ; anything is done with it - it is
f75_buf     dd  0                       ; the caller's memory and a transfer
                                        ; into the caller's memory could be
                                        ; a transfer over the packet
f8_rec      db  F8_LEN dup(0)           ; and F1h/08's, likewise

sft_tbl     db  MAX_HANDLES * SFT_LEN dup(0)
files_max   dd  FILES_TOP               ; FILES=: sft_new hands out that
                                        ; and STD_EXTRA more of it
lastdrive_n dd  LD_DEFAULT              ; the letters there are: LASTDRIVE=,
                                        ; never fewer than the drives, and
                                        ; P: with no line.  Final once
                                        ; drv_fixletters has run
drv_ceil    dd  LD_DEFAULT              ; how far a NEW letter may go: what
                                        ; the kernel's tables hold while the
                                        ; machine starts (vol_slotn), and
                                        ; lastdrive_n from then on - NET USE,
                                        ; MOUNT and the rest stop there
lastdrive_cfg db 0                      ; ...and what it said, uncapped: 26
                                        ; for Z:, 0 for no line.  RMDOS's
                                        ; count (PARK.INC, RMH_LASTDRV)
_DDATA  ENDS
_DOS    SEGMENT
