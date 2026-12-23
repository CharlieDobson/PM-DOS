;=====================================================================
; WINDOWS.INC - the surface Microsoft Windows expects to find, and the
;               swappable data area that a great deal of other software
;               expects to find for the same reasons.
;
; TWO THINGS LIVE HERE AND THEY ARE THE SAME THING SEEN FROM TWO SIDES.
;
; The first is INT 21h AX=5D06h, the swappable data area: the block of
; DOS's own per-process state that a multitasker has to save and
; restore around a task switch, because DOS keeps one copy of it and
; there is more than one process.  Windows in 386 enhanced mode is the
; famous consumer - its DOSMGR virtual device asks for this the moment
; it starts, and instances it per virtual machine - but it is by no
; means the only one: DESQview asks, network redirectors ask, and any
; TSR that wants DOS's current drive or DTA without disturbing them
; asks.  PM-DOS has had the two flags at the head of this structure
; since it had an INT 24h, and has been unable to publish them as a
; structure because of where they were.  Now it can.
;
; The second is the INT 2Fh multiplex family in the 16xx range, which
; is how Windows and the machine underneath it introduce themselves.
; PM-DOS answers the questions ("is Windows running?" - no) and, for
; the one call that is not a question, DECIDES: AX=1605h is Windows
; announcing that it is about to start, and every resident on the chain
; gets a veto.  PM-DOS used its veto on one of the two Windowses that
; send it, and now uses it on neither.
;
; THE BROADCAST IS SENT BY BOTH MODES AND THEY WANT TWO DIFFERENT
; THINGS, and the same answer serves both:
;
;   standard   DOSX.EXE is a DOS EXTENDER.  It wants a real-mode
;              machine it can switch into protected mode itself, and
;              refuses one that is already switched (SMSW says so).
;
;   enhanced   WIN386.EXE is a V86 MONITOR.  It wants CR0, CR3, the
;              GDT, the IDT and ring 0 - the seat PM-DOS is sitting in.
;
; Neither can be served from inside protected mode, and both are served
; the same way: PM-DOS parks.  It leaves protected mode altogether,
; hands the machine to RMDOS.SYS - a real-mode DOS in conventional
; memory - and resumes the guest's INT 2Fh in real mode (DOS\PARK.INC,
; vdm_winpark in VDM.INC).  DOSX finds PE clear and switches; WIN386
; finds an empty seat and takes it.  Until v0.63 enhanced mode was
; vetoed here, with a message about the seat being taken, and the
; message was true as far as it went: what was missing was not a
; reason to let WIN386 in but everything it then asks of the DOS
; underneath it - a list of lists below 64K, an XMS driver it can hook,
; a DOS below its own PSP, a system file table it can walk, critical
; sections, and a stack for each virtual machine that is inside DOS at
; once.  All of that is RMDOS's side (RMDOS.ASM, RMINFO.INC, RMXMS.INC)
; and the EXEC that puts RMDOS under WIN386 (vl_winres, VDM.INC).
;
; WHY ANSWERING AT ALL IS WORTH CODE.  Before this file, 1605h reached
; the IRET stub the VDM installs on INT 2Fh for a guest and came back
; with every register exactly as Windows had set it, so the verdict
; Windows read out of CX was whatever Windows had happened to leave
; there.  Nobody had made that decision.  Now somebody has.
;=====================================================================

;=====================================================================
; win_sdainit - lay out the swappable data area.  Called from DOSMAIN
;               at boot, AFTER vdm_lolinit, which zeroes the whole DOS
;               data segment including this.
;
; The order matters and the assembler cannot check it: vdm_lolinit's
; rep stosd covers DOSDATA_SIZE bytes, and the InDOS flag is now one of
; them.  It is safe only because both run from the init path at ring 0
; with no DOS call in flight - the count it zeroes is already zero.
;=====================================================================
win_sdainit:
        pushad
        mov     edi,SDA_BASE
        xor     eax,eax
        mov     ecx,SDA_LEN
        rep     stosb

        ; MS-DOS initialises exactly one field here to something other
        ; than zero - see CONST2.ASM, where WPErr is declared <-1> -
        ; because drive zero is a real drive and "no write-protect
        ; error yet" therefore cannot be spelled with it.
        mov     byte ptr ds:[SDA_BASE + SDA_WPERR],0FFh

        call    win_sdasync
        popad
        ret

;=====================================================================
; win_sdasync - refresh the fields of the SDA that the kernel keeps its
;               master copy of somewhere else.
;
; Called on the way out of every INT 21h, from i21_r0.
;
; WHY THERE, AND WHY NOT IN THE SETTERS.  The current DTA, PSP and
; drive are changed by 1Ah, 50h and 0Eh, and also by EXEC, by
; termination, by a critical error unwinding a box and by the VDM
; entering and leaving one - seven or eight sites, of which forgetting
; one would produce a structure that is right nearly always.  A
; consumer reads this when InDOS is zero, which is to say just after a
; DOS call returned, so refreshing it as the call leaves gives the
; right answer at the only moment anyone is entitled to look.
;
; The cost is a dozen instructions on the exit path of a call that has
; just done real work, and it buys one site that cannot be missed.
;=====================================================================
win_sdasync:
        pushad
        call    wss_raw
        popad
        ret

; wss_raw - the same, for the one caller whose registers are dead:
; i21_r0, on the way out of every INT 21h, where POPAD follows at once
; and saving eight registers to restore them was a cost per call.  EAX,
; EBX, ECX and EDX are changed.
wss_raw:

        ; THE CURRENT PROCESS, AS A REAL-MODE PSP SEGMENT, WHICH A
        ; NATIVE PROGRAM DOES NOT HAVE.  A DOS box's PSP is in
        ; conventional memory and converts; a 32-bit program's is in
        ; the arena above 2MB and there is no segment:offset that names
        ; it.  So it reads 0000 rather than the bottom sixteen bits of
        ; an address above the megabyte, which is a number that means
        ; something else and would be followed.
        xor     eax,eax
        cmp     dword ptr ds:[vdm_depth],0
        je      wss_psp
        movzx   eax,word ptr ds:[vdm_curpsp]
wss_psp:
        mov     word ptr ds:[SDA_BASE + SDA_PSP],ax

        ; The disk transfer address, under the same rule and stored the
        ; way DOS stores it: offset in the low word, segment in the
        ; high one.
        mov     eax,dword ptr ds:[dta_ptr]
        cmp     eax,00100000h
        jb      wss_dta
        xor     eax,eax
wss_dta:
        mov     edx,eax
        shr     edx,4
        and     eax,0Fh
        shl     edx,16
        or      eax,edx
        mov     dword ptr ds:[SDA_BASE + SDA_DTA],eax

        mov     al,byte ptr ds:[cur_drive]
        mov     byte ptr ds:[SDA_BASE + SDA_DRIVE],al
        mov     al,byte ptr ds:[break_flag]     ; and BREAK, where MS-DOS
        mov     byte ptr ds:[SDA_BASE + SDA_BREAK],al   ; keeps it

        ; The extended error, and its class, action and locus - which
        ; PM-DOS DERIVES from the code rather than storing, so getting
        ; them is a table scan and not a load.  Only when the code has
        ; actually changed: otherwise this would be a scan on the way
        ; out of every DOS call, nearly always arriving at the answer it
        ; arrived at last time.  BUT THE LOCUS EVERY TIME: it is not the
        ; code's but the one each call leaves (call_loc, err_live), as
        ; MS-DOS's EXTERR_LOCUS is.  It was written with the code until
        ; 2026-12-20.
        mov     al,byte ptr ds:[call_loc]
        mov     byte ptr ds:[SDA_BASE + SDA_LOCUS],al
        movzx   eax,word ptr ds:[last_err]
        cmp     ax,word ptr ds:[SDA_BASE + SDA_EXTERR]
        je      wss_done
        mov     word ptr ds:[SDA_BASE + SDA_EXTERR],ax
        call    err_classify
        mov     byte ptr ds:[SDA_BASE + SDA_CLASS],bh
        mov     byte ptr ds:[SDA_BASE + SDA_ACTION],bl
wss_done:
        ret

;---------------------------------------------------------------------
; sda_callin - AX = the AX of a DOS program's or a DPMI client's INT
;              21h, a function there is (i21_none), as it starts: the
;              caller's AX (SDA+1Ah) and PSP (SDA+1Ch) are written as
;              MS-DOS writes them.  VDM.INC's vdm_dos_go and
;              i21_dispatch call it.  All kept but the flags.
;
; MS-DOS WRITES THESE TWO AS A CALL COMES IN (DOS4SRC dos\disp.asm: the
; PSP before the call is dispatched, the AX at DSKROUT, which is 0 and
; the calls above 0Ch but 59h).  33h, 50h, 51h, 62h and 64h are
; answered before either, and a function there is none of earlier
; still: MS-DOS 6.22, measured (LOC6.TXT B1, B2).  PM-DOS wrote
; neither, so both read 0.  The PSP is 0 for a native program, as
; wss_raw has it.
;---------------------------------------------------------------------
sda_callin:
        push    edx
        cmp     ah,33h
        je      sci_out
        cmp     ah,50h
        je      sci_out
        cmp     ah,51h
        je      sci_out
        cmp     ah,62h
        je      sci_out
        cmp     ah,64h
        je      sci_out
        xor     edx,edx
        cmp     dword ptr ds:[vdm_depth],0
        je      sci_psp
        mov     dx,word ptr ds:[vdm_curpsp]
sci_psp:
        mov     word ptr ds:[SDA_BASE + SDA_PROCID],dx
        or      ah,ah
        jz      sci_ax
        cmp     ah,0Ch
        jbe     sci_out
        cmp     ah,59h
        je      sci_out
sci_ax:
        mov     word ptr ds:[SDA_BASE + SDA_USERAX],ax
sci_out:
        pop     edx
        ret

;=====================================================================
; 5Dh - the server-call family.  PM-DOS answers one of it.
;
;   AL=06h  get the swappable data area -> DS:SI, CX = its length,
;           DX = how much of it must always be swapped
;
; AND THE ANSWER IS SHORT ON PURPOSE.  MS-DOS 5 publishes about 1440
; bytes here and PM-DOS publishes 26.  The 26 are the ones MS-DOS
; itself calls SWAP_START through Swap_Always - the error flags, the
; DTA, the PSP, the drive - which is per-process state and genuinely
; needs instancing.  Everything past that point in MS-DOS is its own
; working storage: device request packets half built, directory-search
; state, the arena walk in progress.  PM-DOS's equivalents are 32-bit
; structures above 1MB, so there is nothing there to publish, and
; publishing 1414 zeroes at the offsets where a consumer expects
; MS-DOS's would be an invitation to read them.
;
; CX AND DX ARE THE SAME NUMBER, which is what "all of it must always
; be swapped" looks like from the caller's side.  MS-DOS computes DX as
; the distance from SWAP_START to Swap_Always; ours has no second half
; for the distance to stop short of.
;
; The rest of the family is NOT here and each absence is deliberate.
; 5D00h-5D05h and 5D07h-5D09h are the network server calls - executing
; a DOS call on behalf of another machine, closing files by user ID,
; printer spooling - and PM-DOS has no redirector for them to be part
; of.  5D0Ah, set extended error information, is the one that could go
; in and has not: it presets the class, action and locus that the NEXT
; 59h will report, and PM-DOS does not store those three - it derives
; them from the error code through err_xlat.  Honouring 5D0Ah therefore
; means giving 59h an override that outranks its own table, which is a
; change to the error model rather than an addition to this file, and
; it can wait for something that actually calls it.
;=====================================================================
fn5D:
        mov     al,byte ptr [ebp+F_EAX]
        cmp     al,06h
        je      f5D_sda
        jmp     i21_unsup

f5D_sda:
        call    win_sdasync             ; it is about to be read by someone
        mov     dword ptr [ebp+F_ESI],SDA_BASE
        mov     dword ptr [ebp+F_ECX],SDA_LEN
        mov     dword ptr [ebp+F_EDX],SDA_LEN
        jmp     i21_ok

;=====================================================================
; win_int2F - the Windows half of the INT 2Fh multiplex, out of a DOS
;             box.  CF clear = answered, CF set = not ours.
;
; Called from vdm_i2F after XMS and DPMI have had their look.
;
; THREE OF THESE FOUR ANSWERS WERE ALREADY RIGHT AND THAT IS NOT A
; REASON TO LEAVE THEM ALONE.  1600h, 160Ah, 4680h and 1680h are all
; specified so that the "no" answer is the registers coming back
; unchanged - AL still 00h, AX still non-zero, AL still 80h - and the
; IRET stub the VDM puts on INT 2Fh for a guest changes nothing, so
; every one of them has been answering correctly by accident since the
; VDM existed.  What claiming them buys is that the answer stops
; depending on the stub still being an IRET, and that a guest TSR which
; hooked 2Fh cannot answer them on PM-DOS's behalf and get it wrong.
;=====================================================================
win_int2F:
        mov     ax,word ptr [vdm_ctx+V86C_EAX]
        cmp     ax,1605h
        je      w2f_start
        cmp     ax,1600h
        je      w2f_none
        cmp     ax,160Ah
        je      w2f_held
        cmp     ax,4680h
        je      w2f_held
        cmp     ax,1680h
        je      w2f_idle

        ; 1606h, 1607h, 1608h and 1609h - Windows exiting, calling out
        ; to a named virtual device, finishing its initialisation,
        ; beginning to shut down.  All four are sent while Windows is
        ; running, and Windows runs on RMDOS, not here: by the time
        ; they are broadcast PM-DOS is parked, and RMDOS answers the
        ; ones that are DOS's to answer (RMINFO.INC, i2F_devcall).  A
        ; guest in a box here can only be sending them itself, so they
        ; reflect to the box's own chain like any other multiplex call.
        stc
        ret

;--- 1600h: is 386 enhanced mode running?  AL=00h is "no".  It is worth
;--- saying rather than leaving to the stub, because "no" here is what
;--- sends a program that can run either way down its DOS path.
w2f_none:
        mov     byte ptr [vdm_ctx+V86C_EAX],0
        clc
        ret

;--- 160Ah (get version and instance data), 4680h (is Windows 3.0 real
;--- or standard mode running?) and 1680h (release the current time
;--- slice).  All three mean "no" or "nobody is listening" by coming
;--- back exactly as they went in, so the handler is a deliberate
;--- nothing.  Writing the registers would be writing what is there.
w2f_held:
        clc
        ret

;--- 1680h is the same nothing, and a program that gives its time away
;--- is idle by its own word: the 32-bit drivers that asked are told
;--- (NDLOAD.INC nd_idlecall; OP56: SMBFS answers its servers' oplock
;--- breaks, where a program that waits this way made no DOS call to do
;--- it at).
w2f_idle:
        call    nd_idlecall
        clc
        ret

;=====================================================================
; 1605h - Windows is starting, and it is asking permission.
;
; This is the one call in the family with teeth.  Windows broadcasts it
; before it takes the machine; every resident on the chain gets a look,
; may add instance-data records through the structure at ES:BX, and may
; VETO the whole startup by returning CX non-zero.
;
; PM-DOS consents, in either mode, and asks for the park - see the head
; of this file for why consenting is not enough and what the park is.
; DX bit 0 (set for standard mode, clear for enhanced) is not read:
; both modes need the same thing from here, and what differs between
; them is RMDOS's business once it has the machine.
;
; SAYING YES IS SPELLED BY DOING NOTHING, which is worth being explicit
; about because it reads as an omission.  The caller sets CX to zero
; itself and a resident that consents leaves it there; there is no
; "accept" to write.  Writing a zero would be worse than useless - it
; would erase a veto set by someone else, and this handler runs before
; the guest's own chain does.
;
; The consent cannot be acted on from here: vdm_winpark does it, on the
; way out of the monitor, where there is no interrupt half-handled and
; no DOS call in flight.  CX is left exactly as Windows set it.
;
; CF CLEAR, so this one does NOT chain.  The other 16xx answers reflect
; because a broadcast should reach every resident; this one is not
; going to return to the guest in the ordinary way at all, and
; reflecting it would rewrite the CS:IP that park_fromv86 is about to
; copy into the frame Windows gets resumed on.  What vdm_winpark does
; when the park cannot happen - veto after all, and say why - is there.
;=====================================================================
w2f_start:
        mov     byte ptr ds:[win_parkreq],1
        clc
        ret

;=====================================================================
; win_refused - EAX = park_run's error, when vdm_winpark could not
;               hand the machine over: why Windows will not start, kept
;               for win_latesay.  Registers preserved.
;
; NOT SAID HERE.  WIN.COM has its logo on the screen, in a graphics
; mode, when the refusal comes, and leaves it there when Windows gives
; up (WfW 3.11's, measured).  This console writes into the text page,
; which no graphics mode shows: said at once, the words were never
; seen, and the shell's next prompt set a text mode, which cleared
; them (OP56 F2; OPF56).
;=====================================================================
win_refused:
        push    esi
        mov     esi,OFFSET msgWinPMem
        cmp     eax,ERR_ACCESS
        jne     wrf_why2
        mov     esi,OFFSET msgWinPFile
        jmp     short wrf_keep
wrf_why2:
        cmp     eax,ERR_NOFILE
        jne     wrf_why3
        mov     esi,OFFSET msgWinPNoRM
        jmp     short wrf_keep
wrf_why3:
        cmp     eax,ERR_BADDATA
        jne     wrf_keep
        mov     esi,OFFSET msgWinPBad
wrf_keep:
        mov     dword ptr ds:[win_saywhy],esi
        pop     esi
        ret

;---------------------------------------------------------------------
; win_latesay - a DOS program ends (VDM.INC, vdm_cleanup), or the
;               kernel has made the screen one a prompt can be read on
;               (vdm_scrtext, before the shell's prompt).  The refusal
;               win_refused kept is said if the screen is in a text
;               mode, and is then forgotten; in a graphics mode it waits.
;               Registers preserved.
;---------------------------------------------------------------------
win_latesay:
        cmp     dword ptr ds:[win_saywhy],0
        je      wls_ret
        pushad
        cmp     byte ptr ds:[irx_busy],0
        jne     wls_out                 ; an excursion's: not the prompt's
        call    vbe_isgfx               ; CF: a graphics mode
        jc      wls_out
        mov     esi,OFFSET msgWinPark
        call    dword ptr ds:[IOS_CONSTR]
        mov     esi,dword ptr ds:[win_saywhy]
        call    dword ptr ds:[IOS_CONSTR]
        mov     dword ptr ds:[win_saywhy],0
wls_out:
        popad
wls_ret:
        ret
_DOS    ENDS
_DDATA  SEGMENT

win_saywhy  dd  0                   ; win_refused's reason, until
                                    ; win_latesay says it or the next
                                    ; start is asked (vdm_winpark); 0 none

win_parkreq db  0                   ; set here, acted on and cleared in
                                    ; vdm_winpark - the two are in
                                    ; different files because the answer
                                    ; and the consequence belong to
                                    ; different layers

msgWinPark  db  13,10
            db  'PM-DOS: cannot hand the machine over - Windows will not '
            db  'start.',13,10,0
msgWinPNoRM db  'RMDOS.SYS was not found in the root of the boot drive, '
            db  'in the',13,10
            db  'directory CMD.EXE is in, or in the root of the current '
            db  'drive.',13,10,0
msgWinPMem  db  'There is not enough conventional memory left for RMDOS.SYS.'
            db  13,10,0
msgWinPBad  db  'RMDOS.SYS is there and could not be read: it is empty, or '
            db  'bigger',13,10
            db  'than the 64K it has to fit in, or the read failed.',13,10,0
msgWinPFile db  'A program has a file open.  RMDOS.SYS keeps a table of open '
            db  'files of its',13,10
            db  'own, so Windows cannot start while a file is open here.  '
            db  'Close the file',13,10
            db  'and run WIN again.',13,10,0
_DDATA  ENDS
_DOS    SEGMENT

