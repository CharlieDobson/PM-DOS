;=====================================================================
; PARK.INC - PM-DOS's side of the handover
;
; Loads RMDOS.SYS into the DOS box's arena, fills in its handoff block,
; leaves protected mode for good, and picks the machine back up when
; the real-mode side gives it back.
;
;---------------------------------------------------------------------
; WHAT IS AND IS NOT SAVED.
;
; Almost nothing, and that is the design rather than an omission.
; PM-DOS's own state lives above 1MB and is not touched by anything
; that runs while we are parked: RMDOS is in conventional memory, the
; program it runs is in conventional memory, and the arena they share
; is the DOS box's arena, which no 32-bit structure points into.
;
; The machine state that DOES change is all machine state:
;
;   the IVT       RMDOS installs a DOS on 20h-2Fh.  PM-DOS's guest
;                 stubs go back afterwards - see vdm_stubs.
;   the PICs      rm_park moves them to the BIOS layout on the way
;                 down and rm_unpark moves them back on the way up.
;   A20           forced on by rm_unpark, because whatever ran while
;                 we were away owned the gate and the kernel this
;                 returns to lives above the megabyte.
;   the disks     RMDOS writes to them, so every cached cluster and
;                 FAT window up here is now a guess.  Every volume is
;                 remounted on the way back.
;
; THE ONE RULE FOR THE CALLER: no file may be open when this is
; called.  RMDOS has its own handle table and its own idea of where
; each file is; two DOSes with a file open between them is a
; coherency problem with no owner.  It is checked below rather than
; documented and hoped for.
;=====================================================================

PARK_SLACK      EQU     16              ; paragraphs of working room past
                                        ; the image - RMDOS's buffers and
                                        ; stacks are inside the image, so
                                        ; this is only a margin.  256 BYTES,
                                        ; as plr_hma has always allowed: it
                                        ; was 256 paragraphs, from when the
                                        ; block was the image plus this, and
                                        ; since the block became a fixed 64K
                                        ; it only refused an image 4K short
                                        ; of filling it - which the COM1
                                        ; trace build reached with the
                                        ; redirector interface (2026-10-07)

;=====================================================================
; park_run - ESI -> a flat ASCIIZ path of a 16-bit program to run
;                   under RMDOS, or 0 to resume the frame in
;                   [park_iret] instead, which is the Windows case.
;
; Returns EAX = the exit code, CF set if the excursion never happened.
;
; THE TWO WAYS IN ARE NOT SYMMETRIC AND IT IS WORTH SAYING WHY.  With a
; path, PM-DOS creates the process: it allocates the memory, builds the
; PSP, loads the image and tells RMDOS where to start it.  With a
; frame, THE PROCESS ALREADY EXISTS AND IS MID-INSTRUCTION - it is a
; guest that executed INT 2Fh AX=1605h and is owed a return from it -
; so there is nothing to create and the only thing to carry across is
; the register state.  park_fromv86 fills [park_iret] from the guest
; context and [park_psp] from the guest's current process; RMDOS's
; rd_resume turns that back into an IRET.
;
; What the guest cannot be told, and does not need to be, is that the
; IRET happens in a different processor mode from the INT.
;=====================================================================
park_run:
        push    ebx
        push    ecx
        push    edx
        push    edi
        push    ebp
        mov     dword ptr [park_prog],esi
        or      esi,esi
        jz      pk_keeppsp
        mov     word ptr [park_psp],0   ; a path means PM-DOS makes the
                                        ; process; anything park_fromv86
                                        ; left behind is last time's
pk_keeppsp:

        ; THE ONE HOLE IN THE IDENTITY MAP IS THE ONE WE ARE MOVING
        ; INTO.  PM-DOS emulates the A20 gate in the page tables -
        ; sixteen entries covering 100000h, pointing at themselves
        ; when the gate is open and at 00000h when it is shut - and
        ; the kernel is not exempt from its own page tables.  A DOS
        ; box starts with the gate SHUT, because that is what a real
        ; machine does, so a kernel write to linear 100000h lands on
        ; physical zero: on the interrupt vector table.  Loading RMDOS
        ; into the HMA that way overwrites the bottom of memory and
        ; then hands control to a segment FFFFh that has nothing in
        ; it, which is a triple fault two instructions later.
        ;
        ; So the alias goes to the identity for the length of the
        ; excursion and the guest's own idea of the gate is put back
        ; afterwards by park_release.  The REAL gate is already open
        ; and has been since boot - the kernel lives above the
        ; megabyte - and rm_unpark forces it open again on the way up.
        call    dword ptr ds:[IOS_A20GET]
        mov     byte ptr [park_a20],al
        mov     al,1
        call    dword ptr ds:[IOS_A20]

        ; No file may be open, any program's (park_filesopen).
        call    park_filesopen
        jc      pk_busy

        call    park_loadrm             ; -> [park_seg]
        jc      pk_noimage
        call    park_loadcd             ; -> [park_cdseg], 0 for no CD
        call    park_loadcc             ; -> [park_ccseg], 0 for no cache

        cmp     dword ptr [park_prog],0
        je      pk_nofill
        call    park_loadprog           ; -> [park_pspseg]
        jc      pk_nomem
pk_nofill:

        ; WHAT A REDIRECTOR KEEPS GOES TO ITS SERVER FIRST (OP56): a
        ; share's gathered writes and locks, and the closes it holds,
        ; while the network can still carry them - a driver call has
        ; interrupts on (net_fire), and the arena has all it had.
        ; nd_park below comes after the extended memory is measured out
        ; for Windows, and SMBFS sends nothing there.
        call    net_parkall

        ; THE CACHE'S MEMORY GOES BACK BEFORE THE POOL IS SIZED, and
        ; the order is the whole of it: park_xmsgrab below measures the
        ; largest free block in the arena and hands that over, so a
        ; cache still holding chunks is extended memory Windows never
        ; sees.  See cache_park, which commits everything first.
        call    cache_park
        call    park_xmsreclaim         ; what the parking program is holding
        call    park_xmsgrab            ; the extended memory to hand over
        call    park_chaincut           ; ...and the memory that is about to
                                        ; stop existing
        call    park_fillhdr
        call    park_frames             ; the EXECs the kernel has open, as
                                        ; DOS would have left them
        call    park_jfts               ; ...their handle tables in RMDOS's
                                        ; numbers (park_jftback after)
        call    park_savevecs           ; the IVT as the boxes left it
        xor     al,al
        call    nd_park                 ; the 32-bit drivers: the machine
                                        ; is about to be real mode's
                                        ; (NDLOAD.INC)
        call    park_go

        ; And we are back.
        call    park_recover
        call    park_jftback            ; the handle tables in PM-DOS's numbers
        ; RMDOS's 2Bh and 2Dh write the clock chip, and a program under
        ; Windows may have set the clock that way: 2Ch starts from the
        ; chip again, not from the count it kept before the park.
        mov     byte ptr [clk_state],CLKS_NEW
        movzx   eax,word ptr [park_exit]
        clc
        jmp     short pk_out

pk_busy:
        mov     eax,ERR_ACCESS
        stc
        jmp     short pk_out
pk_noimage:
        mov     eax,dword ptr [park_lderr]
        stc
        jmp     short pk_out
pk_nomem:
        mov     eax,ERR_NOMEM
        stc
pk_out:
        pushfd
        call    park_release
IFDEF EXIT_TRACE
        XTMARK32 64,045h                ; 'E'
ENDIF
        ; ...and the cache buys its floor back, AFTER park_release has
        ; handed the XMS pool to the arena and not before: inside
        ; park_recover the pool is still allocated, so the arena would
        ; look full and cache_addchunk would politely refuse.  It is on
        ; the shared exit so that a park which FAILED gets its cache
        ; back too.  Inside the pushfd because cache_tomin has flags of
        ; its own and CF here is the answer this call is about.
        call    cache_unpark
IFDEF EXIT_TRACE
        XTMARK32 65,055h                ; 'U'
ENDIF
        popfd
        pop     ebp
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; park_fromv86 - fill [park_iret] and [park_psp] from the DOS box that
;                is currently trapped in the monitor.
;
; Called before park_run(0).  The context is vdm_ctx, which the V86
; fault handler has already unpacked, and whose EIP has already been
; stepped past the two bytes of the INT that got us here - so this
; frame resumes the guest AT THE INSTRUCTION AFTER THE BROADCAST,
; which is exactly what a returning INT would have done.
;
; SS:SP IS COPIED UNCHANGED AND NOTHING IS PUSHED HERE.  In V86 mode
; with IOPL 0 the INT never reached the CPU's own interrupt path: it
; faulted first, and the three words an INT would have pushed were
; never pushed.  The guest's stack pointer is therefore still exactly
; where the guest left it, and rd_resume is free to build its IRET
; frame in the six dead bytes below it.
;=====================================================================
park_fromv86:
        pushad
        mov     edi,OFFSET park_iret

        ; NOT ZEROED FIRST, and not because it does not need to be:
        ; every one of the 48 bytes below is written, with no gaps -
        ; eight dwords of general registers and eight words of segments
        ; and flags is exactly RMI_LEN.  The clear that used to be here
        ; was a REP STOSD, which writes through ES, and see the loop in
        ; park_fillhdr for what that turned out to be worth.
        mov     eax,dword ptr [vdm_ctx+V86C_EAX]
        mov     dword ptr [edi + RMI_EAX - RMH_IRET],eax
        mov     eax,dword ptr [vdm_ctx+V86C_EBX]
        mov     dword ptr [edi + RMI_EBX - RMH_IRET],eax
        mov     eax,dword ptr [vdm_ctx+V86C_ECX]
        mov     dword ptr [edi + RMI_ECX - RMH_IRET],eax
        mov     eax,dword ptr [vdm_ctx+V86C_EDX]
        mov     dword ptr [edi + RMI_EDX - RMH_IRET],eax
        mov     eax,dword ptr [vdm_ctx+V86C_ESI]
        mov     dword ptr [edi + RMI_ESI - RMH_IRET],eax
        mov     eax,dword ptr [vdm_ctx+V86C_EDI]
        mov     dword ptr [edi + RMI_EDI - RMH_IRET],eax
        mov     eax,dword ptr [vdm_ctx+V86C_EBP]
        mov     dword ptr [edi + RMI_EBP - RMH_IRET],eax
        mov     eax,dword ptr [vdm_ctx+V86C_ESP]
        mov     dword ptr [edi + RMI_ESP - RMH_IRET],eax

        mov     eax,dword ptr [vdm_ctx+V86C_CS]
        mov     word ptr [edi + RMI_CS - RMH_IRET],ax
        mov     eax,dword ptr [vdm_ctx+V86C_EIP]
        mov     word ptr [edi + RMI_IP - RMH_IRET],ax
        mov     eax,dword ptr [vdm_ctx+V86C_SS]
        mov     word ptr [edi + RMI_SS - RMH_IRET],ax
        mov     eax,dword ptr [vdm_ctx+V86C_DS]
        mov     word ptr [edi + RMI_DS - RMH_IRET],ax
        mov     eax,dword ptr [vdm_ctx+V86C_ES]
        mov     word ptr [edi + RMI_ES - RMH_IRET],ax
        mov     eax,dword ptr [vdm_ctx+V86C_FS]
        mov     word ptr [edi + RMI_FS - RMH_IRET],ax
        mov     eax,dword ptr [vdm_ctx+V86C_GS]
        mov     word ptr [edi + RMI_GS - RMH_IRET],ax

        ; THE FLAGS ARE THE GUEST'S, WITH THE MONITOR'S OWN BITS TAKEN
        ; OUT.  V86C_FLAGS carries VM and IOPL because that is how the
        ; guest was being run; on the other side there is no monitor,
        ; no V86 mode and no privilege level, and an IRET that put
        ; those bits back into a real-mode FLAGS register would be
        ; setting NT and IOPL in a machine that has no use for either.
        mov     eax,dword ptr [vdm_ctx+V86C_FLAGS]
        and     eax,0FFFh
        or      eax,EFL_IF                      ; it is about to run: let it
        mov     word ptr [edi + RMI_FLAGS - RMH_IRET],ax

        mov     word ptr [edi + RMI_GS - RMH_IRET],1605h ; a signature: this ran
        movzx   eax,word ptr ds:[vdm_curpsp]
        mov     word ptr [park_psp],ax
        popad
        ret

;=====================================================================
; park_frames - give every EXEC still open in the box the frame DOS
;               would have left on the caller's stack, and stamp the
;               caller's PSP with it.
;
; RMDOS RESUMES A PARENT THE WAY DOS DOES: on the frame its PSP+2Eh
; names, which DOS stamps on every INT 21h, so that for a parent
; waiting in 4Bh it is the EXEC's own frame (RMMEM.INC, term_common).
; The kernel's EXEC keeps the parent's registers on its nesting stack
; instead (vdm_push) and leaves +2Eh at zero, and that was enough for
; as long as the only program that ended under RMDOS was the one that
; had parked: it goes home, and the kernel unwinds the rest.
;
; Windows' standard-mode swapper ends under RMDOS.  WIN.COM EXECs
; WSWAP.EXE, WSWAP EXECs DOSX.EXE, and DOSX parks.  To run a DOS
; program from Windows, WSWAP writes Windows' memory to a swap file
; and ends with 4Ch; WIN.COM, which owns the loop, EXECs DSWAP.EXE to
; run the program and then WSWAP again to read Windows back.  WSWAP's
; 4Ch had no
; frame to return to and its terminate address was PM-DOS's INT 22h
; stub, which under RMDOS is a bare IRET - so the IRET took three words
; from past the end of WSWAP's own frame and the machine ran into the
; vector table: a black screen, and the DOS program never ran.
;
; So each level the kernel has open gets what DOS would have written
; at its 4Bh: the parent's registers below its SP, in RMDOS's frame
; layout (RMF_*), and that frame's SS:SP at +2Eh of the PSP that was
; current at the call.  The stub then says "resume the parent there"
; (term_kexec).  The memory below a waiting parent's SP is where DOS
; itself puts the frame, and nothing else may use it while the parent
; waits.  The kernel never reads +2Eh, so nothing is put back.
;
; Level 0 is the 32-bit side's empty context and has no frame.  A
; level is skipped when its PSP is not a PSP, when SP leaves no room
; under it, or when the frame or the PSP is not in conventional memory.
;=====================================================================
park_frames:
        pushad
        mov     ecx,dword ptr ds:[vdm_depth]
        cmp     ecx,VDM_MAXNEST
        jbe     pfr_depth
        mov     ecx,VDM_MAXNEST
pfr_depth:
        mov     ebx,1
pfr_level:
        cmp     ebx,ecx
        jae     pfr_done
        mov     esi,ebx
        imul    esi,VF_LEN
        add     esi,OFFSET vdm_stack    ; the parent, as its 4Bh left it

        ; the PSP that call stamped: the one current when it was made
        movzx   edx,word ptr [esi+VF_CURPSP]
        or      edx,edx
        jz      pfr_next
        shl     edx,4
        lea     eax,[edx+RSP_SIZE]
        cmp     eax,dword ptr [lm_top]
        ja      pfr_next
        cmp     word ptr [edx+RSP_INT20],20CDh
        jne     pfr_next

        ; the frame, RMF_LEN bytes under the SP of the call
        movzx   ebp,word ptr [esi+VF_CTX+V86C_ESP]
        cmp     ebp,RMF_LEN
        jb      pfr_next
        sub     ebp,RMF_LEN
        movzx   edi,word ptr [esi+VF_CTX+V86C_SS]
        shl     edi,4
        add     edi,ebp
        lea     eax,[edi+RMF_LEN]
        cmp     eax,dword ptr [lm_top]
        ja      pfr_next

        mov     ax,word ptr [esi+VF_CTX+V86C_ES]
        mov     word ptr [edi+RMF_ES],ax
        mov     ax,word ptr [esi+VF_CTX+V86C_DS]
        mov     word ptr [edi+RMF_DS],ax
        mov     ax,word ptr [esi+VF_CTX+V86C_EDI]
        mov     word ptr [edi+RMF_DI],ax
        mov     ax,word ptr [esi+VF_CTX+V86C_ESI]
        mov     word ptr [edi+RMF_SI],ax
        mov     ax,word ptr [esi+VF_CTX+V86C_EBP]
        mov     word ptr [edi+RMF_BP],ax
        mov     ax,word ptr [esi+VF_CTX+V86C_ESP]
        mov     word ptr [edi+RMF_SP],ax
        mov     ax,word ptr [esi+VF_CTX+V86C_EBX]
        mov     word ptr [edi+RMF_BX],ax
        mov     ax,word ptr [esi+VF_CTX+V86C_EDX]
        mov     word ptr [edi+RMF_DX],ax
        mov     ax,word ptr [esi+VF_CTX+V86C_ECX]
        mov     word ptr [edi+RMF_CX],ax
        mov     ax,word ptr [esi+VF_CTX+V86C_EAX]
        mov     word ptr [edi+RMF_AX],ax
        mov     ax,word ptr [esi+VF_CTX+V86C_EIP]       ; already past the
        mov     word ptr [edi+RMF_IP],ax                ; INT 21h
        mov     ax,word ptr [esi+VF_CTX+V86C_CS]
        mov     word ptr [edi+RMF_CS],ax
        mov     ax,word ptr [esi+VF_CTX+V86C_FLAGS]     ; the monitor's bits
        and     ax,0FFFh                                ; out, as park_fromv86
        or      ax,EFL_IF                               ; has it
        mov     word ptr [edi+RMF_FL],ax

        mov     word ptr [edx+RSP_STACK],bp
        mov     ax,word ptr [esi+VF_CTX+V86C_SS]
        mov     word ptr [edx+RSP_STACK+2],ax
pfr_next:
        inc     ebx
        jmp     short pfr_level
pfr_done:
        popad
        ret

;=====================================================================
; park_jfts    - the handle tables of the programs the box is running,
;                written in RMDOS's file table numbers, PM-DOS's kept.
; park_jftback - and PM-DOS's put back, on the way home.
;
; A HANDLE IS AN ENTRY OF ITS PSP'S TABLE, AND THE ENTRY IS A NUMBER IN
; THE FILE TABLE - THE KERNEL'S, until the park.  RMDOS builds a table
; of its own, AUX, CON and PRN first (RMSFT_*, INC\RMDOS.INC), and gives
; the process it is handed 01 01 01 00 02 (rd_sftinit); every other
; table kept the kernel's slots, which RMDOS read as its own.  WIN.COM's
; is 00 01 02 and then the two slots the kernel opened AUX and PRN in
; (jft_inherit), and RMDOS read those five as AUX, CON, PRN and two of
; its own entries, free ones or files Windows had opened.  In standard
; mode WIN.COM runs its loop on RMDOS and starts DSWAP.EXE, which starts
; the DOS program, so every DOS program run from Windows had AUX for its
; standard input, PRN for its standard error, and handles 3 and 4
; closed; 01h, 08h and 0Ah read the serial port, and a write to the
; printer through handle 4 failed with 6.  MS-DOS 6.22 gives the program
; 01 01 01 00 02 there (measured, 86Box, RM66.TXT ROUND 7).
;
; AND THE KERNEL LOST TWO SLOTS EACH TIME WINDOWS RAN, in either mode.
; Back home, the kernel ended the program that had parked - WIN386.EXE,
; or DOSX.EXE in standard mode - on the table RMDOS had written into its
; PSP, so the slots of its AUX and PRN were never let go: a program at
; the prompt had AUX and PRN in slots 5 and 6 before Windows, 7 and 8
; after it, and 9 and 10 after a second time.  So the tables go back as
; they were before anything else up here reads them.
;
; WHICH TABLES: the PSP of each program the kernel has open in an EXEC
; (vdm_stack, as park_frames walks it) and the one current at its 4Bh,
; and the running guest's two.  The first twenty entries: no more go to
; a child, on RMDOS as here, and no file is open past slot 2 (park_
; filesopen), so an entry past twenty can only name a device or one of
; slots 0-2, and is kept as it was.  A PSP or a table outside
; conventional memory is left alone.  Each entry: CON, AUX (COM1) and
; PRN (LPT1) become RMDOS's; a standard handle, 0-2, that is anything
; else (a file, NUL, COM2) becomes CON, as for the process RMDOS is
; handed; anything else is closed.  Kept and put back whole; a table
; met twice - one PSP met twice, or two PSPs that share one table - is
; written once (pj_one).  Every register kept.
;=====================================================================
PJ_SEG          EQU     0               ; dw  the PSP
PJ_COUNT        EQU     2               ; dw  the entries written
PJ_TBL          EQU     4               ; dd  the table, flat
PJ_ENT          EQU     8               ; JFT_KIDLEN bytes, PM-DOS's
PJ_LEN          EQU     PJ_ENT + JFT_KIDLEN
PJ_MAX          EQU     2 * VDM_MAXNEST + 2     ; two for each level, two
                                        ; for the guest
park_jfts:
        pushad
        mov     dword ptr [park_njft],0
        mov     ecx,dword ptr ds:[vdm_depth]
        cmp     ecx,VDM_MAXNEST
        jbe     pj_depth
        mov     ecx,VDM_MAXNEST
pj_depth:
        mov     ebx,1                   ; level 0 has no PSP (park_frames)
pj_level:
        cmp     ebx,ecx
        jae     pj_guest
        mov     esi,ebx
        imul    esi,VF_LEN
        add     esi,OFFSET vdm_stack
        movzx   eax,word ptr [esi+VF_PSPSEG]
        call    pj_one
        movzx   eax,word ptr [esi+VF_CURPSP]
        call    pj_one
        inc     ebx
        jmp     short pj_level
pj_guest:
        cmp     dword ptr ds:[vdm_busy],0
        je      pj_done                 ; no program running: no guest
        movzx   eax,word ptr ds:[vdm_pspseg]
        call    pj_one
        movzx   eax,word ptr ds:[vdm_curpsp]
        call    pj_one
pj_done:
        popad
        ret

;--- pj_one - EAX = a PSP's segment, or 0: its table kept and written in
;--- RMDOS's numbers, once.  Everything kept.
;---
;--- ONCE A TABLE, NOT ONCE A PSP: a program may point another PSP's 34h
;--- at its own table, and a second pass over a table already written
;--- would keep RMDOS's numbers as PM-DOS's and write them again - and
;--- park_jftback, putting the copies back in order, would leave that
;--- one last.  The same PSP met twice has the same table, so the table
;--- is the one test.
pj_one:
        pushad
        or      eax,eax
        jz      pjo_out
        mov     esi,eax
        shl     esi,4                   ; the PSP, flat
        lea     edx,[esi+RSP_SIZE]
        cmp     edx,dword ptr [lm_top]
        ja      pjo_out
        cmp     word ptr [esi+RSP_INT20],20CDh
        jne     pjo_out
        movzx   ecx,word ptr [esi+RSP_JFTLEN]
        cmp     ecx,JFT_KIDLEN
        jbe     pjo_len
        mov     ecx,JFT_KIDLEN
pjo_len:
        jecxz   pjo_out
        movzx   edx,word ptr [esi+RSP_JFTPTR+2]
        shl     edx,4
        movzx   esi,word ptr [esi+RSP_JFTPTR]
        add     edx,esi                 ; the table, flat
        lea     esi,[edx+ecx]
        cmp     esi,dword ptr [lm_top]
        ja      pjo_out
        mov     edi,OFFSET park_jftkeep
        mov     esi,dword ptr [park_njft]
pjo_seen:
        or      esi,esi
        jz      pjo_new
        cmp     dword ptr [edi+PJ_TBL],edx
        je      pjo_out                 ; written already
        add     edi,PJ_LEN
        dec     esi
        jmp     short pjo_seen
pjo_new:
        cmp     dword ptr [park_njft],PJ_MAX
        jae     pjo_out
        mov     word ptr [edi+PJ_SEG],ax
        mov     word ptr [edi+PJ_COUNT],cx
        mov     dword ptr [edi+PJ_TBL],edx
        inc     dword ptr [park_njft]
        xor     ebx,ebx
pjo_ent:
        movzx   eax,byte ptr [edx+ebx]
        mov     byte ptr [edi+PJ_ENT+ebx],al
        call    pj_rmnum
        mov     byte ptr [edx+ebx],al
        inc     ebx
        cmp     ebx,ecx
        jb      pjo_ent
pjo_out:
        popad
        ret

;--- pj_rmnum - EAX = a table entry, a kernel slot, EBX = which entry ->
;--- AL = RMDOS's number for it (FFh closed).  Every other register kept.
pj_rmnum:
        cmp     eax,MAX_HANDLES
        jae     pjr_closed              ; FFh lands here too
        push    edx
        imul    edx,eax,SFT_LEN
        test    dword ptr [sft_tbl+edx+SFT_FLAGS],SFTF_INUSE
        jz      pjr_none
        test    dword ptr [sft_tbl+edx+SFT_FLAGS],SFTF_DEVICE
        jz      pjr_std                 ; a file
        mov     edx,dword ptr [sft_tbl+edx+SFT_DEVID]
        mov     al,RMSFT_AUX
        cmp     edx,DEV_AUX
        je      pjr_out
        mov     al,RMSFT_PRN
        cmp     edx,DEV_PRN
        je      pjr_out
        mov     al,RMSFT_CON
        cmp     edx,DEV_CON
        je      pjr_out
pjr_std:
        mov     al,RMSFT_CON            ; a standard handle that is something
        cmp     ebx,JFT_STD             ; RMDOS has not got: CON, as for the
        jb      pjr_out                 ; process RMDOS is handed
pjr_none:
        pop     edx
pjr_closed:
        mov     al,0FFh
        ret
pjr_out:
        pop     edx
        ret

park_jftback:
        pushad
        mov     ecx,dword ptr [park_njft]
        mov     ebx,OFFSET park_jftkeep
pjb_one:
        jecxz   pjb_done
        movzx   esi,word ptr [ebx+PJ_SEG]
        shl     esi,4
        cmp     word ptr [esi+RSP_INT20],20CDh
        jne     pjb_next                ; not a PSP any more
        movzx   edi,word ptr [esi+RSP_JFTPTR+2]
        shl     edi,4
        movzx   eax,word ptr [esi+RSP_JFTPTR]
        add     edi,eax
        cmp     edi,dword ptr [ebx+PJ_TBL]
        jne     pjb_next                ; its table is somewhere else now
        push    ecx
        movzx   ecx,word ptr [ebx+PJ_COUNT]
        xor     edx,edx
pjb_ent:                                ; through DS, not a string move:
        mov     al,byte ptr [ebx+PJ_ENT+edx]    ; a string move writes
        mov     byte ptr [edi+edx],al           ; through ES (pfh_noprog)
        inc     edx
        cmp     edx,ecx
        jb      pjb_ent
        pop     ecx
pjb_next:
        add     ebx,PJ_LEN
        dec     ecx
        jmp     short pjb_one
pjb_done:
        mov     dword ptr [park_njft],0
        popad
        ret

;---------------------------------------------------------------------
; park_filesopen - CF set if any program has a file open.
;
; A FILE LEFT OPEN HERE GOES STALE WHILE WINDOWS HAS THE DISKS: RMDOS
; keeps a handle table of its own and its own idea of where each file
; is, and what it writes is not what the open file here says.  That
; is as true of a parent's file - a shell's, or a program that runs
; WIN.COM - as of the program's own, so every slot of the machine's
; one table is looked at, up to MAX_HANDLES: a program's own handle
; table may be any size 67h made it, and once slots 3 to 19 are taken
; the next file goes in slot 20 or past it.  OPF56: slots 20 and up
; were not looked at.
;
; From 3, and devices do not count.  The standard handles are slots
; 0-2, and a DOS box holds AUX and PRN open in whichever slots they
; got (JFT.INC) - a device has nothing on a disk to go stale.  A MOUNT
; image is read by its driver, through no slot, and a batch file is
; closed between its lines (CMD, COMMAND.COM): neither is seen here.
;---------------------------------------------------------------------
park_filesopen:
        push    eax
        push    ebx
        push    esi
        mov     ebx,3
pfo_loop:
        cmp     ebx,MAX_HANDLES
        jae     pfo_clear
        push    ebx
        call    sft_get                 ; -> ESI, CF if not open
        pop     ebx
        jc      pfo_next
        test    dword ptr [esi+SFT_FLAGS],SFTF_DEVICE
        jz      pfo_busy
pfo_next:
        inc     ebx
        jmp     short pfo_loop
pfo_clear:
        pop     esi
        pop     ebx
        pop     eax
        clc
        ret
pfo_busy:
        pop     esi
        pop     ebx
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; park_loadrm - find RMDOS.SYS, allocate low memory for it, read it in.
;---------------------------------------------------------------------
park_loadrm:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi

        mov     word ptr [park_seg],0
        mov     word ptr [park_pspseg],0
        mov     byte ptr [park_cdroom],0
        mov     byte ptr [park_cmroom],0

        ; Open it.  It lives in the root of the boot volume, next to
        ; PMIO.SYS and PMDOS.SYS, where SYS puts it - and that is not
        ; the current drive: Windows is started from wherever it is
        ; installed, and the machine may have been booted from a floppy
        ; with Windows on the hard disk.  A name with no drive letter
        ; went to the current drive, and a floppy boot could not start
        ; Windows at all (the real-hardware test, 2026-10-08).  So the
        ; boot drive's root is where it is looked for first, by name
        ; and letter; then beside the interpreter, where an installed
        ; system keeps its files (sys_open, DOSMAIN.ASM); and then in
        ; the current drive's root, for a set of files copied there.
        ;
        ; THE ROOT FIRST, though the interpreter's directory comes first
        ; for everything else, because this file is the kernel's other
        ; half and has to be the one that came with it: SYS replaces the
        ; copy in the root and no other.
        mov     dword ptr [park_lderr],ERR_NOFILE
        mov     esi,OFFSET park_name + 3
        mov     al,1
        call    sys_open
        jnc     plr_opened
        mov     eax,1900h                       ; the current drive
        call    k21
        add     al,'A'
        cmp     al,[shell_dflt]
        je      plr_nofile                      ; that was the boot drive
        mov     [park_name],al
        mov     edx,OFFSET park_name
        mov     eax,3D00h
        call    k21
        jc      plr_nofile
plr_opened:
        mov     word ptr [park_hnd],ax
        mov     dword ptr [park_lderr],ERR_BADDATA

        ; How big?  Seek to the end and back.
        call    park_fsize
        jc      plr_bad
        mov     dword ptr [park_size],eax
        cmp     eax,RM_ORG + 100h
        jbe     plr_bad                 ; nothing this short is an image
        cmp     eax,64 * 1024
        jae     plr_bad                 ; it has to fit in one segment, and
                                        ; everything in it assumes so

        ; BACK TO RM_ORG, NOT TO ZERO.  The file is a picture of the
        ; whole segment and its first RM_ORG bytes are the pad wlink
        ; put in front of the ORG - they are not part of the image,
        ; and in the HMA the address they belong to is in the ROM.
        ;
        ; THE OFFSET GOES IN ECX.  k21's 42h is not the 16-bit call's
        ; CX:DX - it takes one flat 32-bit offset in ECX and does not
        ; look at EDX at all.  Every 42h in this routine until now
        ; asked for zero and zeroed both registers, so which one
        ; carried the number had never once mattered; the first call
        ; that wanted a non-zero position put it in the wrong one and
        ; got a silent, successful seek to the beginning.
        movzx   ebx,word ptr [park_hnd]
        mov     eax,4200h
        mov     ecx,RM_ORG
        xor     edx,edx
        call    k21
        jc      plr_bad

        ; WHERE IT GOES, AND THE HMA FIRST.
        ;
        ; The arena is the obvious place and it is the wrong one.  A
        ; .COM owns the whole transient program area until it shrinks
        ; itself, and the caller that matters here - DOSX.EXE - does
        ; its 4Ah AFTER broadcasting 1605h rather than before, so at
        ; the instant it asks for the handover there is nothing free
        ; to put a DOS in.  v0.49 failed here with "not enough memory"
        ; on a machine with 620K of it.
        ;
        ; 100000h-10FFEFh is real memory with paging off, it is the
        ; only extended memory a 16-bit segment can reach, PM-DOS has
        ; kept it empty since v0.38, and it costs the DOS box nothing.
        ; It is where a real DOS puts itself.  Segment FFFFh, offset
        ; RM_ORG; see the note above RM_ORG in RMDOS.INC.
        ;
        ; AND YET IT GOES LOW FIRST NOW, from v0.53, because of what
        ; the Windows kernel does with the file table.  KRNL386 never
        ; asks where the SFT is.  It opens CON five times to plant
        ; handles, then scans memory for the name "CON " and takes the
        ; distance between two of them as the size of an entry - and
        ; the scan does not reach the megabyte.  Parked up here this
        ; DOS is invisible to it and the answer is "Incorrect MS-DOS
        ; version"; parked low the same build walks straight past.
        ;
        ; A real DOS with DOS=HIGH puts its CODE in the HMA and leaves
        ; the SFT below, which is the right shape and is eighty-one
        ; access sites away from here.  Until then the whole image
        ; goes where the table has to be, and the HMA becomes the
        ; fallback for when there is no room low - everything except
        ; Windows works from up there, and the reasoning above is
        ; still why it is worth keeping.
        mov     byte ptr [park_high],0
IFDEF RMDOS_HIGH
        jmp     plr_hma                 ; BUILD rmhigh - what the default
                                        ; was up to v0.52, kept reachable
                                        ; so the two can be compared one
                                        ; build apart instead of one
                                        ; release apart
ENDIF

        ; park_size is the file's size and the file is a picture of the
        ; segment from offset 0, so it already counts the RM_ORG bytes
        ; the image does not use - the arithmetic is unchanged.
plr_low:
        ; ONE WHOLE SEGMENT, ALWAYS, WHATEVER THE IMAGE WEIGHS.
        ;
        ; This used to ask for the image rounded up plus PARK_SLACK,
        ; which is the honest arithmetic and is the wrong answer.  It
        ; makes the address of everything ABOVE RMDOS a function of how
        ; big RMDOS happens to be, and Windows is sensitive to that to
        ; a degree this project has now been bitten by twice: the trace
        ; build stalls at the splash where the release build reaches
        ; the desktop, and the only difference between a run that
        ; reached Program Manager and one that did not was FORTY-EIGHT
        ; MORE BYTES of RMDOS.  An instrument that moves the machine it
        ; is measuring is not an instrument.
        ;
        ; So the block is a fixed 64K.  RMDOS already has to fit in one
        ; segment - everything in it assumes so, and park_loadrm
        ; refuses an image that does not - and owning the whole segment
        ; costs about forty kilobytes of a machine that has six hundred.
        ; What it buys is that park_seg, and therefore every address
        ; Windows will ever see, is the SAME in the release build and
        ; in the build with eight kilobytes of trace buffer in it.  A
        ; debug build and a release build can now be compared.
        mov     eax,dword ptr [park_size]
        add     eax,15
        shr     eax,4
        add     eax,PARK_SLACK
        cmp     eax,PARK_RMPARAS
        ja      plr_bad                 ; too big to sit in one segment,
                                        ; which everything here assumes
        mov     eax,PARK_RMPARAS
        mov     ebx,eax
        mov     dword ptr [park_lderr],ERR_NOMEM
        mov     word ptr [park_paras],ax        ; BEFORE the call: lm_alloc
                                        ; does not preserve EBX, and on
                                        ; failure it deliberately puts
                                        ; the largest free run there

        ; A SEGMENT RESERVED WHEN WIN386.EXE OR STANDARD MODE'S SWAPPER
        ; WAS LOADED - vl_winres in VDM.INC - is taken if it is still the
        ; block that was reserved:
        ; the right size, wearing RMDOS's name, and still allocated.  A
        ; reservation is made once and forgotten here whatever becomes
        ; of it, so a Windows that never parked cannot leave a stale
        ; segment for the next park to load into.
        movzx   eax,word ptr [park_resseg]
        mov     word ptr [park_resseg],0
        or      eax,eax
        jz      plr_fresh
        lea     esi,[eax-1]
        shl     esi,4
        ; Which of what vl_winres asks for it holds: RMDOS's 64K, and
        ; RMCD's room and RMCACHE.SYS's block, either or both.  The
        ; cache's block is always more than RMCD's room (its tables'
        ; heads alone are 6K, and the file is more than 2K), so the
        ; length says.
        movzx   ecx,word ptr [esi+RMCB_LEN]
        sub     ecx,PARK_RMPARAS
        jb      plr_fresh
        call    park_cmparas            ; EBX = RMCACHE.SYS's block, or 0
        or      ebx,ebx
        jz      plr_rescd
        cmp     ecx,ebx
        jb      plr_rescd
        sub     ecx,ebx
        mov     dword ptr [park_ccparas],ebx    ; (park_loadcc holds it to this)
        mov     byte ptr [park_cmroom],1        ; reserved with RMCACHE.SYS's
plr_rescd:
        or      ecx,ecx
        jz      plr_ressize
        cmp     ecx,PARK_CDPARAS
        jne     plr_fresh
        mov     byte ptr [park_cdroom],1        ; reserved with RMCD's room
plr_ressize:
        cmp     word ptr [esi+RMCB_OWN],0
        je      plr_fresh
        cmp     byte ptr [esi+RMCB_NAME],'R'
        jne     plr_fresh
        cmp     byte ptr [esi+RMCB_NAME+1],'M'
        jne     plr_fresh
        cmp     byte ptr [esi+RMCB_NAME+2],'D'
        jne     plr_fresh
        cmp     byte ptr [esi+RMCB_NAME+3],'O'
        jne     plr_fresh
        cmp     byte ptr [esi+RMCB_NAME+4],'S'
        jne     plr_fresh
        mov     word ptr [park_seg],ax
        jmp     plr_placed
plr_fresh:
        ; FIRST FIT, and deliberately.  Parking at the TOP of conventional
        ; memory was tried and is wrong: the Windows kernel scans for the
        ; SFT only as far as 80000h, and RMDOS at 96C2 - 626K - is past
        ; it, so the measurement fails exactly as it does from the HMA.
        ; And the reason it was tried does not hold either.  The kernel is
        ; not short of memory: KRNL386.EXE asks for MAXALLOC 0000, so 73K
        ; is image-plus-nothing and is the RIGHT answer.  Low it stays.
        ;
        ; With RMCD.SYS's room after it when there is a CD-ROM for it,
        ; and RMCACHE.SYS's block after that when there is a cache -
        ; the same block vl_winres reserves, the same size.  What does
        ; not fit is left out, the cache first (there is then none under
        ; Windows), RMCD's room next.
        mov     byte ptr [park_cdroom],0
        mov     byte ptr [park_cmroom],0
        call    park_rmalloc            ; -> AX = the segment, ESI = RMDOS's
        jc      plr_nolow               ; paragraphs and RMCD's room if it got
                                        ; it, EDI = RMCACHE.SYS's, or 0
plr_fits:
        cmp     esi,PARK_RMPARAS
        je      plr_fitcm
        mov     byte ptr [park_cdroom],1
plr_fitcm:
        or      edi,edi
        jz      plr_got
        mov     dword ptr [park_ccparas],edi
        mov     byte ptr [park_cmroom],1
        jmp     short plr_got
plr_nolow:
IFDEF RMDOS_LOW
        jmp     plr_bad                 ; BUILD rmlow - low or nothing, so
                                        ; that a failure here is loud
ELSE
        jmp     plr_hma
ENDIF
plr_got:
        mov     word ptr [park_seg],ax
        jmp     short plr_placed

plr_hma:
        mov     byte ptr [park_cdroom],0        ; nowhere for RMCD up there,
        mov     byte ptr [park_cmroom],0        ; nor for RMCACHE.SYS: no cache
        mov     eax,dword ptr [park_size]
        add     eax,256                 ; and a little room to grow into
        cmp     eax,10000h
        ja      plr_bad
        mov     word ptr [park_seg],RM_HMA_SEG
        mov     word ptr [park_paras],1000h     ; the whole 64K, which is
                                        ; only read to work out SP
        mov     byte ptr [park_high],1

plr_placed:

        ; Read it straight into memory.  The address is flat here
        ; because the kernel is flat; it is the same bytes the
        ; real-mode side will address as [park_seg]:RM_ORG, and for the
        ; HMA that arithmetic - FFFF0h + 10h - is exactly the
        ; megabyte.
        movzx   edx,word ptr [park_seg]
        shl     edx,4
        add     edx,RM_ORG
        movzx   ebx,word ptr [park_hnd]
        mov     ecx,dword ptr [park_size]
        sub     ecx,RM_ORG
        push    ecx
        mov     eax,3F00h
        call    k21
        pop     ecx
        jc      plr_bad
        cmp     eax,ecx
        jne     plr_bad
IFDEF RMDOS_BISECT
        push    eax
        mov     eax,edx                         ; where we told it to go
        mov     edi,0B8000h + 160 + 100
        call    park_mhex
        mov     eax,dword ptr ds:[edx]          ; and what is there NOW -
        mov     edi,0B8000h + 160 + 120         ; before anything else has
        call    park_mhex                       ; had a chance to touch it
        pop     eax
ENDIF

        call    park_close
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret
plr_bad:
        call    park_close
plr_nofile:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret

;---------------------------------------------------------------------
; park_close - the file in park_hnd is closed, and park_hnd says there
;              is none.  EAX and EBX are used; the flags are the
;              close's.  It was four lines at each of the places a
;              load ends, well or badly.
;---------------------------------------------------------------------
park_close:
        movzx   ebx,word ptr [park_hnd]
        mov     eax,3E00h
        call    k21
        mov     word ptr [park_hnd],0
        ret

;--- park_fsize - [park_hnd]'s file seeked to its end -> EAX = its
;--- size, CF from the seek.  EBX, ECX and EDX lost.
park_fsize:
        movzx   ebx,word ptr [park_hnd]
        mov     eax,4202h
        xor     ecx,ecx
        xor     edx,edx
        jmp     k21
;---------------------------------------------------------------------
; park_rmalloc - the low block RMDOS goes in: its 64K, RMCD.SYS's room
;               after it when there is a CD-ROM for it to serve, and
;               RMCACHE.SYS's block after that when there is a cache
;               (park_cmparas).  What does not fit is left out, the
;               cache first and RMCD's room next.
;               -> AX = the segment, ESI = RMDOS's paragraphs with
;               RMCD's if it got them, EDI = the cache's paragraphs or
;               0.  CF if not even RMDOS's 64K fits.  EBX is lm_alloc's.
;
; ONE ROUTINE, BECAUSE TWO CALLERS HAVE TO AGREE.  vl_winres (VDM.INC)
; reserves the block when WIN386, WSWAP or DSWAP is loaded, and
; park_loadrm takes a fresh one when none was reserved; plr_rescd then
; tells what a reserved block holds from its length alone.  Each had
; this fit written out, and a size or an order changed in one of them
; would have made that reading wrong.
;---------------------------------------------------------------------
park_rmalloc:
        call    park_cmparas
        mov     edi,ebx                 ; EDI = RMCACHE.SYS's paragraphs, or 0
        mov     esi,PARK_RMPARAS        ; ESI = RMDOS's, and RMCD's room
        call    park_cdneed             ; a CD-ROM, or an .ISO image
        jc      pra_try
        add     esi,PARK_CDPARAS
pra_try:
        lea     ebx,[esi+edi]
        call    lm_alloc                ; -> AX = segment
        jnc     pra_out
        or      edi,edi
        jz      pra_lesscd
        xor     edi,edi
        jmp     short pra_try
pra_lesscd:
        cmp     esi,PARK_RMPARAS
        je      pra_none
        mov     esi,PARK_RMPARAS
        jmp     short pra_try
pra_none:
        stc
pra_out:
        ret

;---------------------------------------------------------------------
; park_wckb - EAX = the kilobytes of cache RMDOS is to keep under
;             Windows, 0 for none: WINCACHE='s size when the line gives
;             one (0 for WINCACHE=OFF); without it SMARTDRV's own default
;             for Windows by the XMS there is to hand over (park_sdtab,
;             park_wcfree), whatever CACHE= says; never more than
;             RMC_MAXKB, silently.  Every other register kept.
;
; RECKONED ONCE FOR EACH START OF WINDOWS, and kept (park_wcdef) until
; the park is over: park_cmparas sizes RMCACHE.SYS's block by this when
; WIN386.EXE's reservation is made (VDM.INC, vl_winres, which forgets
; the last reckoning first) and again when the park takes it, and the
; two must agree to the paragraph or the reservation is not taken; and
; park_fillhdr hands over the same size, which the block was made for.
;
; SMARTDRV'S RULE (Charlie, 2026-12-09: "the real mode cache should
; default to 2048K and not the size specified by CACHE=", and "on low
; memory machines, the real mode cache should follow SMARTDRV's rules").
; Until then it was an eighth of the pool, at most 1920K.
;---------------------------------------------------------------------
park_wckb:
        mov     eax,dword ptr [cfgc_winkb]
        cmp     eax,-1
        jne     pwk_cap
        mov     eax,dword ptr [park_wcdef]
        cmp     eax,-1
        jne     pwk_cap                 ; reckoned already, this time
        push    esi
        call    park_wcfree             ; -> EAX bytes
        shr     eax,10                  ; free, in KB
        mov     esi,OFFSET park_sdtab
pwk_row:
        cmp     eax,dword ptr [esi]
        jbe     pwk_hit                 ; up to this much free...
        add     esi,8
        jmp     short pwk_row
pwk_hit:
        mov     eax,dword ptr [esi+4]   ; ...this much cache
        mov     dword ptr [park_wcdef],eax
        pop     esi
pwk_cap:
        cmp     eax,RMC_MAXKB
        jbe     pwk_out
        mov     eax,RMC_MAXKB
pwk_out:
        ret

;---------------------------------------------------------------------
; park_wcfree - EAX = the XMS the park will hand Windows, in bytes, as
;               near as it can be told before the park: the arena's
;               largest free block, and what PM-DOS's own cache holds,
;               which it gives back first (cache_park), less what the
;               park keeps for the kernel (PARK_XMSKEEP) - park_xmsgrab's
;               sum, ahead of time.  It is what XMS reports free to a
;               DOS program at the park, before the cache takes its
;               part: SMARTDRV's measure, which is the XMS free as it
;               loads (KERN3.TXT, the seventh pass).  Every other
;               register kept.
;---------------------------------------------------------------------
park_wcfree:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        call    arena_avail             ; -> EAX, the largest free block
        add     eax,dword ptr [cache_curb]
        sub     eax,PARK_XMSKEEP
        jnc     pwf_out
        xor     eax,eax
pwf_out:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; park_cmparas - EBX = the paragraphs of RMCACHE.SYS's block, after
;               RMDOS's 64K and RMCD's room: the file, and the cache's
;               tables after it, for the cache the park will ask for
;               (park_wckb).  One segment at most.  0 - no block, and no
;               cache under Windows - for WINCACHE=OFF, and for no
;               RMCACHE.SYS or one that is not
;               this RMDOS's (park_ccprobe), without a word: WINCACHE= is
;               then ignored (Charlie's call) - unless the file needs a
;               newer PM-DOS, which park_ccprobe says.  See RMDOS.INC,
;               RMC_* and RCC_*.  Everything else kept.
;
; THE CACHE WAS RMDOS'S OWN UNTIL 2026-12-09, its tables in RMDOS's
; segment, and this block was only for a WINCACHE= over 1920K.  Now the
; cache's code and its tables are out of RMDOS's 64K, and a DOS box
; under Windows has this block's paragraphs less while a cache is there.
;---------------------------------------------------------------------
park_cmparas:
        push    eax
        push    ecx
        xor     ebx,ebx
        mov     byte ptr [park_ccnewer],0
        call    park_wckb
        or      eax,eax
        jz      pcm_out                 ; no cache
        call    park_ccprobe            ; -> ECX = RMCACHE.SYS's bytes
        jc      pcm_out                 ; none, or not this RMDOS's
        shr     eax,2                   ; KB -> 4K elements
        imul    eax,eax,RMC_ENTLEN
        add     eax,RMC_HEAD + 15
        shr     eax,4                   ; the tables' paragraphs
        add     ecx,15
        shr     ecx,4
        add     eax,ecx                 ; ...after the file's: one segment at
        mov     ebx,eax                 ; most, as RCC_IMGMAX and RMC_MAXKB
                                        ; are set (RMDOS.INC)
pcm_out:
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; park_ccprobe - RMCACHE.SYS, found as RMCD.SYS is (sys_open: beside the
;               interpreter, then the boot drive's root), and its header
;               read: CF clear and ECX = its size if it is RMCACHE.SYS of
;               this RMDOS's version (RCC_SIGV, RCC_VERV) and no longer
;               than RCC_IMGMAX, so that the largest cache's tables fit
;               after it in one segment; CF otherwise.  Opened and
;               closed here, on its own handle: park_loadrm calls this
;               (park_rmalloc) while RMDOS.SYS is open.  Everything else
;               kept.
;
; ONE THAT NEEDS A NEWER PM-DOS (2026-12-13) has no block set aside for
; it, and park_ccnewer says why: park_loadcc then says "RMCACHE:
; Incorrect PM-DOS version.".  RMCACHE.SYS runs no code until RMDOS
; calls it under Windows, too late to refuse, so the oldest release it
; runs on is in its header (RCC_NEEDS, RMCACHE.ASM) and this asks.  A
; file of another version says nothing, as before, but one that needs
; more is told so whatever its version: RCC_NEEDS is in the same place
; in every version from RCC_NEEDSV on.
;---------------------------------------------------------------------
park_ccprobe:
        push    eax
        push    ebx
        push    edx
        push    esi
        mov     esi,OFFSET park_ccname
        xor     al,al
        call    sys_open
        jc      pcp_none
        mov     word ptr [park_cchnd],ax
        movzx   ebx,ax
        mov     eax,4202h               ; its size: seek to the end
        xor     ecx,ecx
        xor     edx,edx
        call    k21
        jc      pcp_close
        cmp     eax,RCC_LEN
        jb      pcp_close
        cmp     eax,RCC_IMGMAX
        ja      pcp_close               ; RMC_MAXKB's tables would not fit
        mov     dword ptr [park_ccsize],eax
        movzx   ebx,word ptr [park_cchnd]
        mov     eax,4200h
        xor     ecx,ecx
        xor     edx,edx
        call    k21
        jc      pcp_close
        movzx   ebx,word ptr [park_cchnd]
        mov     edx,OFFSET park_cchdr
        mov     ecx,RCC_LEN
        mov     eax,3F00h
        call    k21
        jc      pcp_close
        cmp     eax,RCC_LEN
        jne     pcp_close
        cmp     dword ptr [park_cchdr+RCC_SIG],RCC_SIGV
        jne     pcp_close
        cmp     word ptr [park_cchdr+RCC_VER],RCC_NEEDSV
        jb      pcp_close               ; too old to say what it needs
        cmp     word ptr [park_cchdr+RCC_NEEDS],(PMDOS_MAJOR SHL 8) OR PMDOS_MINOR
        ja      pcp_newer               ; it needs a newer PM-DOS
        cmp     word ptr [park_cchdr+RCC_VER],RCC_VERV
        jne     pcp_close               ; another release's: not loaded
        movzx   ebx,word ptr [park_cchnd]
        mov     eax,3E00h
        call    k21
        mov     ecx,dword ptr [park_ccsize]
        pop     esi
        pop     edx
        pop     ebx
        pop     eax
        clc
        ret
pcp_newer:
        mov     byte ptr [park_ccnewer],1
pcp_close:
        movzx   ebx,word ptr [park_cchnd]
        mov     eax,3E00h
        call    k21
pcp_none:
        pop     esi
        pop     edx
        pop     ebx
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; park_loadcc - RMCACHE.SYS into its block after RMDOS's 64K and RMCD's
;               room, when the block has it (park_cmroom), and the
;               block's length written into its header (RCC_PARAS).
;               -> park_ccseg, or 0 for no cache under Windows this time:
;               no file, another version, a file that has grown past the
;               block set aside for it (park_ccparas, from park_loadrm).
;               Not an error, and nothing is said - but for a file that
;               needs a newer PM-DOS (park_ccprobe), once for each park.
;               All registers kept.
;
; THE LINE GOES THROUGH THE BIOS (park_ttystr), once for each park and
; not when WIN386.EXE is loaded (vl_winres), which asks first.  WIN.COM's
; logo is on the screen by then, in graphics, and a line written to the
; text screen, as IOS_CONSTR writes one, is never seen.  One line in the
; logo's black band is the whole of what is drawn.
;---------------------------------------------------------------------
park_loadcc:
        pushad
        cmp     byte ptr [park_ccnewer],0       ; park_loadrm's look at it
        je      plcc_go
        mov     esi,OFFSET park_ccmsg
        call    park_ttystr
plcc_go:
        mov     word ptr [park_ccseg],0
        cmp     byte ptr [park_cmroom],0
        je      plcc_out
        call    park_cmparas            ; EBX = the block, park_ccsize the file
        or      ebx,ebx
        jz      plcc_out
        cmp     ebx,dword ptr [park_ccparas]    ; more than was set aside for it
        ja      plcc_out                ; (the file has grown since): none
        mov     dword ptr [park_ccparas],ebx
        mov     esi,OFFSET park_ccname
        xor     al,al
        call    sys_open
        jc      plcc_out
        mov     word ptr [park_cchnd],ax
        movzx   edx,word ptr [park_seg]
        add     edx,PARK_RMPARAS
        cmp     byte ptr [park_cdroom],0
        je      plcc_seg
        add     edx,PARK_CDPARAS
plcc_seg:
        mov     word ptr [park_ccsegt],dx
        shl     edx,4                   ; flat
        movzx   ebx,word ptr [park_cchnd]
        mov     ecx,dword ptr [park_ccsize]
        mov     eax,3F00h
        call    k21
        jc      plcc_close
        cmp     eax,dword ptr [park_ccsize]
        jne     plcc_close
        cmp     dword ptr [edx+RCC_SIG],RCC_SIGV
        jne     plcc_close
        cmp     word ptr [edx+RCC_VER],RCC_VERV
        jne     plcc_close
        mov     eax,dword ptr [park_ccparas]
        mov     word ptr [edx+RCC_PARAS],ax
        mov     ax,word ptr [park_ccsegt]
        mov     word ptr [park_ccseg],ax
plcc_close:
        movzx   ebx,word ptr [park_cchnd]
        mov     eax,3E00h
        call    k21
plcc_out:
        popad
        ret

;---------------------------------------------------------------------
; park_ttystr - ESI -> ASCIIZ, written by the BIOS's teletype, INT 10h
;               0Eh through the vector table, and not straight to the
;               text screen as IOS_CONSTR writes.  For a line said while
;               Windows starts: the BIOS draws it on WIN.COM's logo, in
;               the black band above the picture, and it stays there
;               until Windows' own screen comes up - four seconds in QEMU
;               with WfW 3.11 (measured, 2026-12-13).  The text screen
;               under the logo is never seen.  All registers kept.
;---------------------------------------------------------------------
park_ttystr:
        pushad
ptt_next:
        mov     bl,byte ptr [esi]
        or      bl,bl
        jz      ptt_out
        mov     ah,0Eh
        call    rtc_prep                ; the frame cleared, AH in it
        mov     byte ptr ds:[RMR_EAX],bl
        mov     byte ptr ds:[RMR_EBX],07h
        mov     al,10h
        call    dword ptr ds:[IOS_REALINT]
        inc     esi
        jmp     short ptt_next
ptt_out:
        popad
        ret

;---------------------------------------------------------------------
; park_cdfind - the CD-ROM letter Windows gets, if any: the first one
;               whose unit is ATAPI.  -> park_cdlet, park_cdbase,
;               park_cdctrl, park_cdsel.  CF if there is none.  All
;               registers kept.
;
; A CD-ROM UNDER WINDOWS IS RMCD.SYS (DOS\RMCD.ASM), a real-mode
; redirector loaded after RMDOS's 64K: the kernel's own reader is
; 32-bit and does not run while it is parked.  RMCD talks to the drive
; on its IDE channel, so this finds an ATAPI unit and the ports it is
; on.  A SCSI CD-ROM would need an ASPI manager under Windows and is
; not given one; only the first letter is served, as one is what this
; machine's users have.
;---------------------------------------------------------------------
park_cdfind:
        pushad
        mov     esi,OFFSET drv_tbl
        xor     ecx,ecx
pcf_row:
        cmp     cl,[drv_count]
        jae     pcf_none
        test    byte ptr [esi+DRV_FLAGS],DRVF_CDROM
        jz      pcf_next
        mov     al,[esi+DRV_BIOS]               ; the unit
        push    ecx
        call    dword ptr ds:[IOS_CDUNIT]       ; EDX index, EBX ctrl:base
        pop     ecx
        jc      pcf_next
        cmp     edx,-1
        je      pcf_next                        ; SCSI
        mov     [park_cdlet],cl
        mov     [park_cdbase],bx
        shr     ebx,16
        mov     [park_cdctrl],bx
        mov     byte ptr [park_cdsel],0
        test    dl,1                            ; channel * 2 + 1: the slave
        jz      pcf_master
        mov     byte ptr [park_cdsel],10h
pcf_master:
        cmp     word ptr [park_cdctrl],0
        je      pcf_next                        ; no control port: not usable
        popad
        clc
        ret
pcf_next:
        add     esi,DRV_LEN
        inc     ecx
        jmp     short pcf_row
pcf_none:
        popad
        stc
        ret

;---------------------------------------------------------------------
; park_isoimgs - the MOUNTed .ISO images RMCD serves under Windows (RMCD
;               2, 2026-11-26): each one's letter and unit into park_isos,
;               RCH_IMGMAX at most, how many in park_nisos.  CF if none.
;               All registers kept.
; park_cdneed - CF clear if RMCD has anything to serve: a CD-ROM
;               (park_cdfind) or an .ISO image.  All registers kept.
;---------------------------------------------------------------------
park_isoimgs:
        pushad
        mov     byte ptr [park_nisos],0
        mov     esi,OFFSET img_tbl
        mov     edi,OFFSET park_isos
        xor     ecx,ecx
pii_slot:
        mov     al,[esi+IM_FLAGS]
        and     al,IMF_USED OR IMF_ISO
        cmp     al,IMF_USED OR IMF_ISO
        jne     pii_next
        movzx   eax,byte ptr [esi+IM_LETTER]
        cmp     al,[drv_count]
        jae     pii_next
        imul    edx,eax,DRV_LEN
        test    byte ptr [drv_tbl + edx + DRV_FLAGS],DRVF_PRESENT
        jz      pii_next
        cmp     byte ptr [park_nisos],RCH_IMGMAX
        jae     pii_next
        mov     [edi],al                        ; the letter
        lea     eax,[ecx + IMG_UNIT_BASE]
        mov     [edi+1],al                      ; and the unit
        add     edi,2
        inc     byte ptr [park_nisos]
pii_next:
        add     esi,IM_LEN
        inc     ecx
        cmp     ecx,IMG_MAX
        jb      pii_slot
        popad
        cmp     byte ptr [park_nisos],1         ; CF if none
        ret

park_cdneed:
        call    park_cdfind
        jnc     pcn_out
        call    park_isoimgs
pcn_out:
        ret

;---------------------------------------------------------------------
; park_loadcd - RMCD.SYS into the room after RMDOS's 64K, when the block
;               has that room (park_cdroom) and there is a CD-ROM letter
;               or an .ISO image for it.  -> park_cdseg, or 0 if there
;               is no CD under Windows this time, which is not an error:
;               the letter is then simply not there, as it would not be
;               on a DOS with no CD-ROM driver loaded.  All registers
;               kept.
;---------------------------------------------------------------------
park_loadcd:
        pushad
        mov     word ptr [park_cdseg],0
        cmp     byte ptr [park_cdroom],0
        je      plc_out
        call    park_isoimgs                    ; the images, if any
        call    park_cdfind                     ; ...and the drive
        jnc     plc_have
        mov     byte ptr [park_cdlet],0FFh      ; no drive: the images only,
        mov     byte ptr [park_cdsel],0         ; if there are any
        mov     word ptr [park_cdbase],0
        mov     word ptr [park_cdctrl],0
        cmp     byte ptr [park_nisos],0
        je      plc_out
plc_have:
        ; An ordinary file, with the system's others: beside the
        ; interpreter, or in the boot drive's root.  SYS does not carry
        ; it and nothing has to have it - so the copy found is whichever
        ; one was put there, and its version word is what says whether
        ; it is this RMDOS's (below).
        mov     esi,OFFSET park_cdname
        xor     al,al
        call    sys_open
        jc      plc_out
        mov     word ptr [park_hnd],ax
        call    park_fsize
        jc      plc_close
        cmp     eax,PARK_CDPARAS * 16
        ja      plc_close                       ; it would not fit its room
        cmp     eax,RCH_LEN
        jb      plc_close
        mov     dword ptr [park_cdsize],eax
        movzx   ebx,word ptr [park_hnd]
        mov     eax,4200h
        xor     ecx,ecx
        xor     edx,edx
        call    k21
        jc      plc_close
        movzx   edx,word ptr [park_seg]
        add     edx,PARK_RMPARAS
        mov     word ptr [park_cdseg],dx        ; tentatively
        shl     edx,4                           ; flat
        movzx   ebx,word ptr [park_hnd]
        mov     ecx,dword ptr [park_cdsize]
        mov     eax,3F00h
        call    k21
        jc      plc_bad
        cmp     eax,dword ptr [park_cdsize]
        jne     plc_bad
        cmp     dword ptr [edx+RCH_SIG],RC_SIG
        jne     plc_bad
        cmp     word ptr [edx+RCH_VER],RC_VER   ; one from another release:
        jne     plc_bad                         ; no CD-ROM, and not a crash
        mov     al,[park_cdlet]
        mov     [edx+RCH_LETTER],al
        mov     al,[park_cdsel]
        mov     [edx+RCH_SEL],al
        mov     ax,[park_cdbase]
        mov     [edx+RCH_BASE],ax
        mov     ax,[park_cdctrl]
        mov     [edx+RCH_CTRL],ax
        mov     dword ptr [edx+RCH_IMGIO],0     ; RMDOS's to fill in
        mov     al,[park_nisos]
        mov     [edx+RCH_IMGN],al
        mov     eax,dword ptr [park_isos]       ; RCH_IMGMAX * 2 = 8 bytes
        mov     dword ptr [edx+RCH_IMGS],eax
        mov     eax,dword ptr [park_isos+4]
        mov     dword ptr [edx+RCH_IMGS+4],eax
        jmp     short plc_close
plc_bad:
        mov     word ptr [park_cdseg],0
plc_close:
        call    park_close
plc_out:
        popad
        ret

;---------------------------------------------------------------------
; park_loadprog - load the 16-bit .COM named at [park_prog] into the
;                 arena, with a PSP in front of it.
;
; Only .COM, and deliberately: this path exists to TEST RMDOS, and the
; program it runs is one of ours.  Loading an .EXE is RMDOS's own job
; through its 4Bh, which is where the relocation code belongs.
;---------------------------------------------------------------------
park_loadprog:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi

        mov     esi,dword ptr [park_prog]
        mov     edx,esi
        mov     eax,3D00h
        call    k21
        jc      plp_bad2
        mov     word ptr [park_hnd],ax

        call    park_fsize
        jc      plp_bad
        mov     dword ptr [park_psize],eax
        cmp     eax,0FE00h
        jae     plp_bad

        movzx   ebx,word ptr [park_hnd]
        mov     eax,4200h
        xor     ecx,ecx
        xor     edx,edx
        call    k21
        jc      plp_bad

        ; THE 64K A .COM'S SEGMENT SPANS, PSP:0000 TO PSP:FFFF, because
        ; that is where RMDOS starts it: SS = CS = the PSP, SP = FFFEh
        ; (park_fillhdr).  The block was the PSP, the image and 8K, and
        ; the stack 64K up from the PSP was in whatever lay there - in
        ; RMDOS's own block when a resident program left a hole under it
        ; that the block fitted in - and RMTEST's 4Ah to 64K, which DOS
        ; gives a .COM, failed against the program above the hole
        ; (2026-12-20).  With no free block that big, the largest there
        ; is, if the PSP, the image and 8K fit in it; park_fillhdr then
        ; puts SP at its top.  Conventional memory only, and first fit,
        ; whatever a box asked 58h for: upper memory is not there parked.
        mov     eax,dword ptr [park_psize]
        add     eax,15
        shr     eax,4
        add     eax,10h + 100h + 100h
        push    eax                             ; the least it can run in
        push    dword ptr [alloc_strat]
        mov     dword ptr [alloc_strat],AF_FIRST
        mov     ebx,1000h
        call    lm_alloc                        ; (EBX = the largest if not)
        jnc     plp_got
        cmp     ebx,[esp+4]
        jb      plp_got                         ; too small: CF still set
        call    lm_alloc
plp_got:
        pop     dword ptr [alloc_strat]         ; (POP keeps the carry)
        pop     ecx
        jc      plp_bad
        mov     word ptr [park_pspseg],ax

        ; The PSP: an INT 20h at the front, the block's end at 2 - the
        ; paragraph past it, PSP plus length, which was one more - and
        ; the rest zero.  RMDOS fills the handle table in for itself.
        movzx   edi,ax
        shl     edi,4
        push    edi
        mov     ecx,80h / 4
        xor     eax,eax
        rep     stosd
        pop     edi
        mov     word ptr [edi],20CDh
        movzx   eax,word ptr [park_pspseg]
        dec     eax
        shl     eax,4
        mov     ax,word ptr [eax + RMCB_LEN]
        movzx   ecx,word ptr [park_pspseg]
        add     ax,cx
        mov     word ptr [edi+2],ax
        mov     byte ptr [edi+80h],0            ; an empty command tail
        mov     byte ptr [edi+81h],13
        ; The version 30h tells it, as vdm_psp stamps a DOS box's: left
        ; at zero it would be the real one, which a program takes for
        ; DOS 1 (PMDOS.INC), however SETVER's table reads.
        mov     esi,dword ptr [park_prog]
        call    sv_find
        mov     word ptr [edi+RSP_VERSION],ax

        ; ...and the image at PSP:0100
        movzx   edx,word ptr [park_pspseg]
        shl     edx,4
        add     edx,100h
        movzx   ebx,word ptr [park_hnd]
        mov     ecx,dword ptr [park_psize]
        mov     eax,3F00h
        call    k21
        jc      plp_bad

        call    park_close
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret
plp_bad:
        call    park_close
plp_bad2:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret

;---------------------------------------------------------------------
; park_xmswho - who is holding the arena.
;
; PARKWIN parks the same DOS on the same machine and hands over 13600K.
; WIN.COM hands over nothing, and not because the arena is in pieces:
; largest and total are both 512 bytes, so it is FULL.  Something
; between COMMAND.COM starting WIN.COM and WIN.COM asking to park takes
; all thirteen megabytes, and freeing the parking program's XMS handles
; does not get any of it back - so it was not taken through the XMS
; host, or not under an owner that matches.
;
; So look.  The largest ALLOCATED block, its owner, and the owner the
; park is running as, which together say whether this is the parking
; program's own memory under a name the reclaim did not recognise, or
; somebody else's entirely.
;---------------------------------------------------------------------
park_xmswho:
        pushad
        xor     ebx,ebx                         ; biggest so far
        xor     edi,edi                         ; and its owner
        mov     esi,ARENA_BASE
pxw_walk:
        cmp     dword ptr [esi+MCB_SIG],SIG_END
        je      pxw_done
        cmp     dword ptr [esi+MCB_SIG],SIG_FREE
        je      pxw_next
        cmp     dword ptr [esi+MCB_SIZE],ebx
        jbe     pxw_next
        mov     ebx,dword ptr [esi+MCB_SIZE]
        mov     edi,dword ptr [esi+MCB_OWNER]
pxw_next:
        mov     eax,dword ptr [esi+MCB_SIZE]
        add     eax,MCB_LEN
        add     esi,eax
        cmp     esi,dword ptr [arena_top]
        jb      pxw_walk
pxw_done:
        mov     dword ptr [park_xmsbig],ebx
        mov     dword ptr [park_xmsbigown],edi
        mov     eax,dword ptr [cur_own]
        mov     dword ptr [park_xmscur],eax
        popad
        ret

;---------------------------------------------------------------------
; park_xmsreclaim - take back the extended memory the parking program
;                   is holding through PM-DOS's OWN XMS host.
;
; This is what stopped Windows 3.1 standard mode on a 16MB machine, and
; it took an XMS log to see because none of it goes through INT 21h.
; The trace reads:
;
;       POOL base 00000000  0 KB
;       arena_avail said 00000200 - 512 bytes
;       AH=08 free?  -> AX=0000  FAILED BL=A0
;       AH=09 alloc  DX=0024 -> FAILED BL=A0
;
; WIN.COM asks RMDOS for 36K, is told there is none, prints
; "Insufficient extended memory to run Windows in standard mode" and
; leaves.  And RMDOS is telling the truth: park_xmsgrab found 512 bytes
; in the arena.  PARKTEST parking the same DOS on the same machine
; hands over 13600K, so the arena is not small - it is EMPTY, and
; WIN.COM emptied it before it parked, by allocating extended memory
; from the host it found at the time, which was PM-DOS's.
;
; Those blocks cannot survive the park in any case.  The park replaces
; the XMS host: PM-DOS's goes out of reach the moment the excursion
; starts and RMDOS's takes over, so a handle issued by one is not a
; handle the other has ever heard of.  Holding the memory for them
; keeps it away from BOTH.  And Windows does not want it kept: the log
; shows it asking the new host how much there is and allocating again
; from scratch, which is exactly what a program does when it has just
; been handed a different DOS.
;
; NOT BY OWNER, which is where the first attempt at this went wrong.
; It followed xms_relown and compared each handle against cur_own, and
; freed nothing at all: the probe above says the arena is held in ONE
; block of 13734K by owner 3, while the park is running as owner 4.
; The memory belongs to the program that STARTED the handover, not to
; the one making it, and in standard mode those are two different
; programs.
;
; So every live handle goes.  That is not a liberty: the excursion
; replaces the XMS host wholesale, and a handle issued by PM-DOS is
; not a handle RMDOS has ever heard of, so between 1605h and 1606h
; there is nobody who can use one.  Real DOS never faces this because
; HIMEM is a TSR and simply stays put across the park; PM-DOS s host
; is part of a kernel that steps out of the room.
;---------------------------------------------------------------------
park_xmsreclaim:
        pushad
        mov     esi,OFFSET xms_handles
        mov     ecx,XMS_MAXH
pxr_one:
        cmp     dword ptr [esi+XH_FLAGS],0
        je      pxr_next
        push    ecx
        push    esi
        mov     edx,dword ptr [esi+XH_ADDR]
        call    arena_free
        pop     esi
        pop     ecx
        mov     dword ptr [esi+XH_FLAGS],0
        mov     dword ptr [esi+XH_LOCK],0
pxr_next:
        add     esi,XH_LEN
        loop    pxr_one
        popad
        ret

;---------------------------------------------------------------------
; park_xmsgrab - take the arena's free memory, to hand over as XMS.
;
; RMDOS cannot work extended memory out for itself the way a real
; HIMEM does, by asking the BIOS how much there is: most of what the
; BIOS would report is the kernel this excursion has to come back to,
; or arena blocks with live data in them.  So PM-DOS decides.  It
; allocates the free memory TO ITSELF - one ordinary arena block, in
; the ordinary way - and hands the block over.  Everything RMDOS gives
; away then comes out of memory the kernel has already agreed to lose,
; and the kernel's own is not reachable through any XMS handle.
;
; It is given back in park_release, which is the same call that gives
; back RMDOS's own image, so an excursion that fails anywhere still
; returns the memory.
;---------------------------------------------------------------------
PARK_XMSKEEP    EQU     128 * 1024      ; left behind for the kernel
PARK_XMSMIN     EQU     64 * 1024       ; below this it is not worth having

park_xmsgrab:
        pushad
        mov     dword ptr [park_xmsblk],0
        mov     dword ptr [park_xmsbase],0
        mov     dword ptr [park_xmslen],0

IFDEF DBG_LPT
        call    park_xmswho                     ; and who is holding the rest
        call    xms_total                       ; ...and every free byte added
        mov     dword ptr [park_xmstotal],eax   ; up, because largest-versus-total
                                                ; is the difference between an
                                                ; arena that is FULL and one that
                                                ; is merely in pieces
ENDIF
        call    arena_avail
        mov     dword ptr [park_xmsavail],eax   ; recorded whatever happens: a
                                                ; pool of zero is the same header
                                                ; whether the arena was empty or
                                                ; arena_alloc lost the race
        cmp     eax,PARK_XMSKEEP + PARK_XMSMIN + 4096
        jb      pxg_none
        sub     eax,PARK_XMSKEEP
        mov     ebx,eax
        call    arena_alloc
        jc      pxg_none                ; someone else got there first
        mov     dword ptr [park_xmsblk],eax

        ; BOTH ENDS ON A PAGE.  XMS counts in kilobytes, so a pool
        ; measured to the kilobyte looks right - and is not, because
        ; the driver hands out page-aligned blocks and would round the
        ; last request up past the end of a pool whose length is an odd
        ; number of kilobytes.  Asking for exactly as much as the
        ; manager says is free is the FIRST thing Windows does.
        lea     edx,[eax+ebx]           ; one past the end
        add     eax,0FFFh
        and     eax,NOT 0FFFh
        cmp     eax,edx
        jae     pxg_none                ; rounded the whole thing away
        mov     dword ptr [park_xmsbase],eax
        sub     edx,eax
        and     edx,NOT 0FFFh
        mov     dword ptr [park_xmslen],edx
        popad
        ret
pxg_none:
        popad
        ret

;---------------------------------------------------------------------
; park_fillhdr - write the handoff block into the loaded image.
;---------------------------------------------------------------------
park_fillhdr:
        pushad
        movzx   edi,word ptr [park_seg]
        shl     edi,4                   ; the image, flat

        mov     dword ptr [edi + RMH_SIG],RMDOS_SIG
        mov     word ptr [edi + RMH_VER],RMDOS_VER

        call    dword ptr ds:[IOS_UNPARKADDR]
        mov     word ptr [edi + RMH_UNPARKOFF],ax
        shr     eax,16
        mov     word ptr [edi + RMH_UNPARKSEG],ax

        mov     word ptr [edi + RMH_MCBHEAD],V86_TPA_SEG
        mov     ax,word ptr [park_pspseg]
        or      ax,ax
        jnz     pfh_psp
        mov     ax,word ptr [park_psp]  ; a guest we are resuming: its own
        or      ax,ax
        jnz     pfh_psp
        mov     ax,V86_TPA_SEG          ; nothing of ours is running: the
                                        ; arena's own first block will do
pfh_psp:
        mov     word ptr [edi + RMH_PSP],ax

        mov     eax,[lm_top]                    ; RMH_MEMTOP: declared by both
        shr     eax,4                           ; sides since v0.45 and written
        mov     word ptr [edi + RMH_MEMTOP],ax  ; by neither until now

        mov     al,[boot_vol]                   ; boot_find's letter, 0 = A:
        mov     byte ptr [edi + RMH_BOOTDRV],al
        mov     al,[cur_drive]
        mov     byte ptr [edi + RMH_CURDRV],al
        mov     al,[drv_count]
        cmp     al,RMH_DRVROWS          ; the rows RMDOS's header has; the
        jbe     pfh_ndrv                ; kernel can have more since
        mov     al,RMH_DRVROWS          ; LASTDRIVE= went to Z:, and RMDOS
pfh_ndrv:                               ; reads fewer still (RL_NDRV)
        mov     byte ptr [edi + RMH_NDRV],al
        ; LASTDRIVE= AS IT WAS WRITTEN, past this kernel's sixteen if it
        ; said so: RMDOS keeps current directory structures to Z: for
        ; the letters Windows for Workgroups maps network drives to.
        mov     al,[lastdrive_cfg]
        mov     byte ptr [edi + RMH_LASTDRV],al
        ; ...and the CD-ROM's redirector, if park_loadcd put one after
        ; RMDOS's 64K: RMDOS marks the letter and calls it to start.
        mov     ax,[park_cdseg]
        mov     word ptr [edi + RMH_CDSEG],ax
        ; THE COUNTRY GOES ACROSS TOO.  RMDOS answers 38h, 65h and 66h
        ; under Windows, and it answers for the country this kernel was
        ; given by COUNTRY=: the block, its code and code page, and yes
        ; and no.  The tables are in the DOS data segment, which RMDOS
        ; leaves as it finds (RL_NLS).
        mov     ax,word ptr [ctry_code]
        mov     word ptr [edi + RMH_CTRYCODE],ax
        mov     ax,word ptr [ctry_page]
        mov     word ptr [edi + RMH_CTRYPAGE],ax
        mov     ax,word ptr [ctry_syspage]
        mov     word ptr [edi + RMH_CTRYSYS],ax
        mov     al,[ctry_yes]
        mov     byte ptr [edi + RMH_CTRYYES],al
        mov     al,[ctry_no]
        mov     byte ptr [edi + RMH_CTRYNO],al
        push    esi
        push    edi
        push    ecx
        mov     esi,OFFSET ctry_block
        lea     edi,[edi + RMH_CTRY]
        mov     ecx,RMH_CTRYLEN
        cld
        rep     movsb
        pop     ecx
        pop     edi
        pop     esi
IF RMH_CTRYLEN NE CTRY_SIZE
        .ERR    <PARK.INC: RMDOS's country block is not 38h's 34 bytes>
ENDIF

        ; VERBOSE ONLY WHEN PM-DOS STARTED THE PROGRAM.  Announcing
        ; itself is what makes RMDOS testable - PARKWIN.COM's screen is
        ; the whole of that test - but on the frame path the program
        ; being resumed is Windows, which has already taken the screen
        ; and put a 640x480 logo on it.  A banner there is not a
        ; message, it is a band of corruption across somebody's
        ; graphics, printed by a DOS the user did not know had started.
        mov     al,RMHF_VERBOSE
        cmp     dword ptr [park_prog],0
        jne     pfh_verb
        xor     al,al
pfh_verb:
        ; AND WHERE IT IS, WHICH IT CANNOT WORK OUT SAFELY FOR ITSELF.
        ; RMDOS could read its own CS and compare it to FFFFh, but the
        ; thing this flag guards is the A20 gate, and a driver that
        ; got that test wrong would find out by executing the
        ; interrupt vector table.  Being told is better.
        cmp     byte ptr [park_high],0
        je      pfh_flaglo
        or      al,RMHF_HIGH
pfh_flaglo:
        ; And BREAK, so that a DOS box under Windows checks for ^C the
        ; way the prompt it was started from did.  The setting is not
        ; brought back: one changed inside Windows was that session's.
        cmp     byte ptr [break_flag],0
        je      pfh_flagout
        or      al,RMHF_BREAK
pfh_flagout:
        mov     byte ptr [edi + RMH_FLAGS],al
        ; ...and RMDOS's answer in the same byte: RMHF_CLKSET when a DOS
        ; box sets DATE or TIME while parked.  The tick count drivers time
        ; by is told where to look (CKF_PARKSET), so that the days the
        ; clock chip then says went by are not counted (VTIMER.INC
        ; ck_days).  A PMIO.SYS without the function says CF: no matter.
        push    edx
        lea     edx,[edi + RMH_FLAGS]
        mov     al,CKF_PARKSET
        call    dword ptr ds:[IOS_CLOCK]
        pop     edx

        mov     ax,word ptr [park_pspseg]
        or      ax,ax
        jz      pfh_noprog
        mov     word ptr [edi + RMH_RUNSEG],ax
        mov     word ptr [edi + RMH_RUNOFF],100h
        mov     word ptr [edi + RMH_RUNSS],ax
        movzx   eax,ax                          ; SP: FFFEh, or the top of a
        dec     eax                             ; block under 64K that
        shl     eax,4                           ; park_loadprog had to take
        movzx   eax,word ptr [eax+RMCB_LEN]
        cmp     eax,1000h
        jb      pfh_sp
        mov     eax,1000h
pfh_sp:
        shl     eax,4
        sub     eax,2
        mov     word ptr [edi + RMH_RUNSP],ax
        jmp     short pfh_drives

;--- No program to start, so RMDOS takes the other branch and IRETs to
;--- the frame instead.  It reads the frame OUT OF ITS OWN IMAGE, so
;--- the staging copy has to be moved in here with everything else -
;--- after the mode switch there is no protected-mode code left to do
;--- it, and memory is the only thing that survives the switch.
;
;--- A LOOP, WHERE A REP MOVSB WOULD BE ONE INSTRUCTION.  A string move
;--- writes through ES, and every other write in this routine goes
;--- through DS - which is why the REP MOVSB that used to be here was
;--- the only line that did not arrive.  It failed silently and it
;--- failed convincingly: RMDOS started, checked a signature this
;--- routine HAD written, found it, ran its whole initialisation and
;--- IRETed onto a frame of zeroes, which sent the guest to 0000:0000
;--- to execute the interrupt vector table.  Nothing about that looks
;--- like a segment register.
pfh_noprog:
        mov     word ptr [edi + RMH_RUNSEG],0
        push    ecx
        push    esi
        mov     esi,OFFSET park_iret
        xor     ecx,ecx
pfh_frame:
        mov     eax,dword ptr [esi + ecx*4]
        mov     dword ptr [edi + RMH_IRET + ecx*4],eax
        inc     ecx
        cmp     ecx,RMI_LEN / 4
        jb      pfh_frame
        pop     esi
        pop     ecx
pfh_drives:
        mov     word ptr [edi + RMH_EXITCODE],0
        mov     word ptr [edi + RMH_WHY],RMW_NOTOURS

        mov     eax,dword ptr [park_xmsbase]
        mov     dword ptr [edi + RMH_XMSBASE],eax
        mov     eax,dword ptr [park_xmslen]
        mov     dword ptr [edi + RMH_XMSLEN],eax

        ; Where the DOS vector stubs are, so that RMDOS can go in under
        ; a program that hooked one rather than over it - see rd_vecs.
        movzx   eax,word ptr ds:[dvs_seg]
        shl     eax,16                  ; offset 0
        mov     dword ptr [edi + RMH_STUBS],eax

        ; The cache RMDOS keeps under Windows: WINCACHE= in CONFIG.SYS,
        ; or without it SMARTDRV's default by the XMS handed over, up to
        ; RMC_MAXKB (park_wckb) - the size RMCACHE.SYS's block was made
        ; for (park_cmparas).  It comes out of this pool; RMCACHE.SYS
        ; takes what it asks for or, if the pool has not got it, none
        ; (cm_init).  Until 2026-12-09, with no line, an eighth of the
        ; pool.  See RMDOS.INC, RMH_WINCACHE.
        call    park_wckb
        mov     word ptr [edi + RMH_WINCACHE],ax
        mov     ax,word ptr [cfgc_winflg]
        mov     word ptr [edi + RMH_WCFLAGS],ax

        ; ...and RMCACHE.SYS, which is the cache: its block after
        ; RMDOS's segment and RMCD's room, as park_loadcc loaded it, or 0
        ; for none - and then RMDOS has no cache, whatever the size says
        movzx   eax,word ptr [park_ccseg]
        xor     ebx,ebx
        or      eax,eax
        jz      pfh_cmset
        mov     ebx,dword ptr [park_ccparas]
pfh_cmset:
        mov     word ptr [edi + RMH_CMSEG],ax
        mov     word ptr [edi + RMH_CMPARAS],bx

        ; FILES=: RMDOS's file table has as many entries as it says,
        ; and the ten a DOS hands out of Windows' blocks (rd_layout,
        ; SFT_VMFILES).  Not the kernel's STD_EXTRA: they are standard
        ; slots, and RMDOS's handles 0-2 share one CON entry, as DOS's do
        mov     eax,dword ptr [files_max]
        mov     word ptr [edi + RMH_FILES],ax

        ; The block below 64K that RMDOS builds its published DOS data
        ; in - the kernel's own DOS data segment, which RMDOS saves and
        ; restores around the excursion.  See RMDOS.INC, RMH_LOWSEG.
        ; The length is the part RMDOS builds in, not the whole segment:
        ; the two lay it out alike now, and the second half of the file
        ; table is the kernel's on both sides of the handover.
        mov     word ptr [edi + RMH_LOWSEG],DOSDATA_SEG
        mov     word ptr [edi + RMH_LOWLEN],RL_SAVEMAX
        ; ...with the current directories in it as they are NOW, which
        ; is where RMDOS starts each drive (rd_sysinit).  The array is
        ; otherwise rewritten only when a program asks 52h.
        call    vdm_cdsfresh

        ; AND THE KERNEL KEEPS ITS OWN BYTES (2026-10-09).  RMDOS builds
        ; its DOS data over the first RL_SAVEMAX of this segment and
        ; used to keep a copy of what was there to put back, in its own
        ; 64K - where the copy grew with the twenty-six letters Windows'
        ; network needs, and pushed the traced build past the segment.
        ; Up here it costs nothing: park_recover puts it back before
        ; anything of the kernel's reads the segment again.
        push    esi
        push    edi
        push    ecx
        mov     esi,DOSDATA
        mov     edi,OFFSET park_lowkeep
        mov     ecx,RL_SAVEMAX / 4
        cld
        rep     movsd
        mov     byte ptr [park_lowsaved],1
        ; ...AND THE CURRENT DIRECTORIES WHERE RMDOS LOOKS FOR THEM.
        ; Past sixteen letters the array is in a block of its own
        ; (vdm_cdsgrow), and RMDOS reads its drives' starting
        ; directories at RL_CDS, which then holds parameter blocks.
        ; The copy is over bytes just kept, and they come back with
        ; the rest (park_recover).
        mov     esi,[vdm_cdsbase]
        cmp     esi,GCDS_BASE
        je      pfh_cdshere
        mov     edi,GCDS_BASE
        mov     ecx,(RL_NDRV * GCDS_LEN) / 4
        rep     movsd
pfh_cdshere:
        pop     ecx
        pop     edi
        pop     esi
IFDEF DBG_LPT
        ; The spare header dword, carrying the ownership probe: the
        ; largest allocated block's size in KB, and who the park ran
        ; as.  (Its owner went when RMH_LOWSEG took the dword before
        ; this one.)
        mov     eax,dword ptr [park_xmsbig]
        shr     eax,10                          ; KB - it fits in sixteen bits
        mov     edx,dword ptr [park_xmscur]
        shl     edx,16
        or      eax,edx
        mov     dword ptr [edi + RMH_RSVD],eax
ENDIF

        ; The drive table.  PM-DOS scanned the partitions; this is the
        ; answer, in the two fields RMDOS needs to find each volume's
        ; boot sector and read the rest for itself.  First the header's
        ; sixteen rows, as they always were...
        mov     byte ptr [pfh_ximg],0
        movzx   ecx,byte ptr [edi + RMH_NDRV]
        mov     esi,OFFSET drv_tbl
        lea     ebx,[edi + RMH_DRIVES]
        call    pfh_rows

        ; ...THEN EVERY LETTER'S (1.07, 2026-11-26), in the table RMDOS's
        ; image says it has (RMH_XROWS), which is all a 1.07 RMDOS reads:
        ; Q: to Z: as well, and a MOUNTed image with a FAT volume in it as
        ; a drive RMDOS reads for itself (RMDF_IMG), with where the
        ; kernel's image slots are.  An image without the word is older,
        ; and the version check stops it before it reads anything.
        movzx   eax,word ptr [edi + RMH_XROWS]
        cmp     eax,RM_ORG + 100h               ; past the header...
        jb      pfh_done
        cmp     eax,10000h - RMX_LEN            ; ...and inside the segment
        ja      pfh_done
        lea     ebx,[edi + eax]
        mov     dword ptr [ebx + RMX_IMGTAB],OFFSET img_tbl
        movzx   ecx,byte ptr [drv_count]
        cmp     ecx,RMX_NROWS
        jbe     pfh_xcount
        mov     ecx,RMX_NROWS
pfh_xcount:
        mov     [ebx + RMX_NDRV],cl
        ; AND SHARE=: how many locks, 0 for off (2026-12-13).  RMDOS
        ; shares files under Windows by VSHARE's rules when it is on, and
        ; is MS-DOS with neither SHARE nor VSHARE when it is off
        ; (DOS\RMSHARE.INC); it takes as many locks as it has room for.
        xor     eax,eax
        cmp     byte ptr [share_on],0
        je      pfh_noshare
        mov     eax,[share_nlk]
        cmp     eax,0FFFFh
        jbe     pfh_noshare
        mov     eax,0FFFFh
pfh_noshare:
        mov     word ptr [ebx + RMX_SHARE],ax
        add     ebx,RMX_ROWS
        mov     esi,OFFSET drv_tbl
        mov     byte ptr [pfh_ximg],1
        call    pfh_rows
pfh_done:
        popad
        ret

;---------------------------------------------------------------------
; pfh_rows - ECX letters of drv_tbl from ESI, as handover rows at EBX
;            (RMD_*).  [pfh_ximg] 1: a FAT image goes as RMDF_IMG, which
;            only the RMX_ table carries.  ESI, EBX and ECX are used up.
;---------------------------------------------------------------------
pfh_rows:
        or      ecx,ecx
        jz      pfr_out
pfh_one:
        mov     al,[esi+DRV_BIOS]
        mov     [ebx+RMD_BIOS],al
        xor     al,al
        test    byte ptr [esi+DRV_FLAGS],DRVF_PRESENT
        jz      pfh_flags
        or      al,RMDF_PRESENT
        test    byte ptr [esi+DRV_FLAGS],DRVF_FLOPPY
        jz      pfh_flags
        or      al,RMDF_FLOPPY
pfh_flags:
        ; A DRIVER-served unit has no BIOS drive number and no boot
        ; sector RMDOS could find, so it is simply not there on the
        ; other side.  Saying so is better than handing over a number
        ; that names a real disk by accident.
        ;
        ; AND THAT IS TRUE OF A CD-ROM AND OF A MOUNTED IMAGE TOO, and
        ; for the CD it has been true since the day CDs arrived and
        ; was not said.  DRV_BIOS on a DRVF_CDROM row holds an ATAPI
        ; UNIT NUMBER - unit 0 is the first drive in the machine - and
        ; handing that over as a BIOS drive told RMDOS that the CD's
        ; letter was drive 00h, which is the FIRST FLOPPY.  Exactly the
        ; accident this comment was written about, one flag short of
        ; being caught by it.  A mounted image would have been the
        ; same: its DRV_BIOS is C0h and means nothing to a real BIOS.
        ;
        ; The general form, since this is the second time: A FLAG THAT
        ; CHANGES WHAT DRV_BIOS MEANS HAS TO BE NAMED EVERYWHERE THAT
        ; READS DRV_BIOS.  There are four of them now, and three of
        ; them are exceptions.
        ;
        ; A DRIVER'S UNIT GOES OVER NOW (2026-10-06), whole: its pseudo
        ; number, which names no real disk, its driver's header in
        ; RMD_START and the driver's number for it in the flags, and
        ; RMDOS sends the driver the packets this kernel sends it
        ; (RMDEV.INC, rd_drvraw).  A CD-ROM is still the kernel's own
        ; and still is not there.
        ;
        ; A MOUNTED IMAGE WITH A FAT VOLUME IN IT GOES OVER (1.07,
        ; 2026-11-26), in the RMX_ table: RMDOS reads its sectors itself -
        ; out of the file through the host's own disk, out of the kernel's
        ; memory, or through the bridge from a share (RMIMG.INC) - and the
        ; slot, whose address the table carries, says which.  RMD_BIOS is
        ; the image's unit and RMD_START the volume's first sector in the
        ; image, as the drive table has them.  An optical image and an
        ; exFAT one are not there: RMDOS reads FAT and only FAT.
        test    byte ptr [esi+DRV_FLAGS],DRVF_IMAGE
        jz      pfh_notimg
        cmp     byte ptr [pfh_ximg],0
        je      pfh_absent
        test    al,RMDF_PRESENT
        jz      pfh_absent
        call    pfh_isexfat
        jnc     pfh_absent
        push    eax
        push    esi
        mov     al,[esi+DRV_BIOS]
        call    img_slot                        ; -> ESI = the slot
        jc      pfh_imgno
        test    byte ptr [esi+IM_FLAGS],IMF_ISO
        jnz     pfh_imgno
        pop     esi
        pop     eax
        mov     al,RMDF_PRESENT OR RMDF_IMG     ; not a diskette's rule: the
        jmp     pfh_notdrv                      ; image is not swapped under it
pfh_imgno:
        pop     esi
        pop     eax
        jmp     pfh_absent
pfh_notimg:
        test    byte ptr [esi+DRV_FLAGS],DRVF_CDROM OR DRVF_IMAGE OR DRVF_USB
        jnz     pfh_absent              ; (and a USB disk: the controller
                                        ; is the BIOS's again down there,
                                        ; and its emulation knows nothing
                                        ; of our letters)
        ; AN exFAT VOLUME IS NOT THERE EITHER: RMDOS reads FAT and only
        ; FAT, and would find no BPB in its boot sector.  Better "invalid
        ; drive" under Windows than a disk that answers every question
        ; with a critical error.
        call    pfh_isexfat
        jnc     pfh_absent
        ; A NET USE LETTER goes over as present-but-net (BA2b): the SMB
        ; redirector still holds the share up above, and RMDOS answers the
        ; letter's INT 2Fh 11xx through the bridge (RMNET2.INC).  It is not
        ; a volume down there - no BIOS drive, no boot sector - so RMD_START
        ; is zero and only RMDF_NET marks it, on top of RMDF_PRESENT.
        cmp     byte ptr [esi+DRV_TYPE],NET_DRV_TYPE
        jne     pfh_notnet
        or      al,RMDF_NET
        mov     [ebx+RMD_FLAGS],al
        mov     dword ptr [ebx+RMD_START],0
        jmp     pfh_nextrow
pfh_notnet:
        test    byte ptr [esi+DRV_FLAGS],DRVF_DRIVER
        jnz     pfh_isdrv
        ; A HARD DISK THE BIOS DID NOT COUNT is not there either.  The IDE
        ; driver numbered it after the BIOS's disks (ATA.INC, ata_number),
        ; and down there the BIOS is what RMDOS asks, which has no such
        ; disk - nor has LRGDISK.386, which finds its disks by watching
        ; the BIOS read them.  A BIOS that refuses the number leaves
        ; RMDOS no boot sector, and RMDOS drops the letter itself (QEMU:
        ; so it does); one that keeps only the low bit of the number
        ; answers with 80h's sector, and RMDOS would mount C:'s volume a
        ; second time under this letter.  So the BIOS is not asked, as
        ; the block layer does not ask it (blk_getgeo): from 82h on, and
        ; 80h and 81h go over as they always did.
        push    eax
        mov     al,[esi+DRV_BIOS]
        cmp     al,82h
        jb      pfh_counted                     ; CF set: not this case
        sub     al,80h
        cmp     al,byte ptr ds:[BDA_HDCOUNT]    ; CF set: one the BIOS has
pfh_counted:
        pop     eax                             ; (POP leaves the flags)
        jae     pfh_absent
        ; NOT a loaded driver.  But is this BIOS drive actually a USB stick
        ; the kernel adopted and is keeping alive across the park (usb_park
        ; skipped its teardown)?  Then its sectors reach RMDOS only through
        ; the bridge, never the real BIOS - hand the letter over bridge-
        ; served (RMDF_USB, RMD_BIOS the kernel's block number, RMD_START
        ; the volume LBA).  usb_aliasunit fails when USB is down, so a
        ; non-keepalive park falls through to the ordinary BIOS handover.
        push    eax
        mov     al,[esi+DRV_BIOS]
        call    usb_aliasunit           ; CF clear if AL is a live USB unit
        pop     eax
        jc      pfh_notdrv
        or      al,RMDF_USB
        mov     [ebx+RMD_FLAGS],al
        mov     eax,dword ptr [esi+DRV_START]
        mov     dword ptr [ebx+RMD_START],eax
        jmp     pfh_nextrow
pfh_isdrv:
        ; A 32-BIT DRIVER'S MEMORY UNIT - a RAM disk - goes over as
        ; memory (RMDF_MEM).  No driver can be called down there, but
        ; its sectors are a block the kernel keeps through the park, so
        ; RMDOS moves them itself (RMDISK.INC, rd_memraw).  RMD_START is
        ; where this kernel keeps the unit's size and address, which
        ; RMDOS reads; a 32-bit unit that is not memory is not there.
        push    eax
        mov     al,[esi+DRV_BIOS]
        call    dl_unitmem              ; -> EAX, CF if not one
        jc      pfh_notmem
        mov     dword ptr [ebx+RMD_START],eax
        pop     eax
        or      al,RMDF_MEM
        mov     [ebx+RMD_FLAGS],al
        jmp     pfh_nextrow
pfh_notmem:
        pop     eax
        push    ecx                     ; the loop's count
        mov     dl,al
        mov     al,[esi+DRV_BIOS]
        call    dl_unitfar              ; -> EAX, CL
        jc      pfh_drvgone
        mov     dword ptr [ebx+RMD_START],eax
        shl     cl,RMDF_UNITSHIFT
        or      dl,cl
        or      dl,RMDF_DRIVER
        mov     [ebx+RMD_FLAGS],dl
        pop     ecx
        jmp     pfh_nextrow
pfh_drvgone:
        pop     ecx
pfh_absent:
        xor     al,al
pfh_notdrv:
        mov     [ebx+RMD_FLAGS],al
        mov     eax,dword ptr [esi+DRV_START]
        mov     dword ptr [ebx+RMD_START],eax
pfh_nextrow:
        add     esi,DRV_LEN
        add     ebx,RMD_LEN
        dec     ecx                     ; not LOOP: the body is past its reach
        jnz     pfh_one
pfr_out:
        ret

;---------------------------------------------------------------------
; pfh_isexfat - ESI -> a drv_tbl row.  CF clear if its volume is exFAT:
;               mounted as one now, or - not mounted - typed as one by
;               the scan.  Preserves all.
;---------------------------------------------------------------------
pfh_isexfat:
        push    eax
        push    edx
        mov     eax,esi
        sub     eax,OFFSET drv_tbl
        xor     edx,edx
        push    ecx
        mov     ecx,DRV_LEN
        div     ecx                     ; EAX = the letter
        pop     ecx
        cmp     al,[cur_vol]
        jne     pxe_parked
        cmp     byte ptr [fat_ok],0
        je      pxe_type
        cmp     byte ptr [vol_fs],FS_EXFAT
        jmp     short pxe_ask
pxe_parked:
        call    vol_slot                ; a row RMDOS has: below sixteen
        cmp     byte ptr [eax],0        ; fat_ok, the first byte of a slot
        je      pxe_type
        cmp     byte ptr [eax + (vol_fs - vol_state)],FS_EXFAT
        jmp     short pxe_ask
pxe_type:
        cmp     byte ptr [esi+DRV_TYPE],PT_EXFAT
pxe_ask:
        pop     edx
        pop     eax
        je      pxe_yes
        stc
        ret
pxe_yes:
        clc
        ret

;---------------------------------------------------------------------
; park_go - flush everything, then leave.
;---------------------------------------------------------------------
park_go:
        pushad

        ; EVERYTHING DIRTY GOES OUT FIRST.  RMDOS is about to write to
        ; the same disks through the same BIOS, and a cached cluster up
        ; here that has not reached the platter is a write that RMDOS
        ; cannot see and that will land on top of its work afterwards.
        ;
        ; dos_commit AND NOT fat_flush, which is what this was until
        ; v0.59 and was already half a call: fat_flush empties the
        ; LOADED volume's FAT cache and says nothing about the other
        ; letters on the same disk, and since v0.59 there is a sector
        ; cache underneath all of them holding writes of its own.  A
        ; park is the one moment in this kernel when another DOS takes
        ; the disks over, so it is the one place where "everything"
        ; has to mean everything.
        call    dos_commit

        ; ...and RMDOS writes without turning any volume's clean-
        ; shutdown bit off, so it is turned off here, on every volume
        ; that has one, and stays off until park_recover (VOLFLAG.INC).
        call    vfl_parkmark

        movzx   eax,word ptr [park_seg]
        mov     word ptr [park_blk + GVP_CS],ax
        mov     word ptr [park_blk + GVP_IP],RM_ORG     ; not 0: the image
                                        ; starts sixteen bytes into its own
                                        ; segment, and RMH_JMP is its first
                                        ; instruction
        mov     word ptr [park_blk + GVP_DS],ax
        mov     word ptr [park_blk + GVP_ES],ax
        mov     word ptr [park_blk + GVP_SS],ax
        movzx   eax,word ptr [park_paras]
        shl     eax,4
        sub     eax,2
        cmp     eax,0FFFEh
        jbe     pg_sp
        mov     eax,0FFFEh
pg_sp:
        mov     word ptr [park_blk + GVP_SP],ax
        mov     byte ptr [park_blk + GVP_ACTIVE],0
        mov     word ptr [park_blk + GVP_AX],0

IFDEF RMDOS_BISECT
        ; WHAT IS ACTUALLY AT THE TWO ADDRESSES THAT MATTER.  Reading
        ; linear 100000h proves nothing on its own - if the A20 alias
        ; is still pointing at zero, that read follows the image to
        ; wherever it really went and reports success either way.  So
        ; read linear 0 as well.  The image begins E9 xx xx 'R' 'M'
        ; 'D': see it at 100000h and it is where it was meant to go,
        ; see it at 0 and it landed on the interrupt vector table.
        movzx   eax,word ptr [park_seg]
        mov     edi,0B8000h + 60
        call    park_mhex
        mov     eax,dword ptr ds:[00100000h]    ; should be the E9 of the jmp
        mov     edi,0B8000h + 100
        call    park_mhex
        mov     eax,dword ptr ds:[00100010h]    ; and if the E9 is HERE, the
        mov     edi,0B8000h + 120               ; whole image is 16 too high
        call    park_mhex
        mov     word ptr ds:[0B8000h + 140],1F31h       ; '1' - about to go
ENDIF
        mov     esi,OFFSET park_blk
        call    dword ptr ds:[IOS_PARK]
IFDEF RMDOS_BISECT
        mov     word ptr ds:[0B8000h + 150],1F35h       ; '5' - and back
ENDIF
IFDEF EXIT_TRACE
        XTMARK32 57,04Bh                ; 'K'
ENDIF

        ; ...and we are back in protected mode, with paging on, at the
        ; instruction after the call.
        movzx   edi,word ptr [park_seg]
        shl     edi,4
        mov     ax,word ptr [edi + RMH_EXITCODE]
        mov     word ptr [park_exit],ax
        mov     ax,word ptr [edi + RMH_WHY]
        mov     word ptr [park_why],ax
        popad
        ret

IFDEF RMDOS_BISECT
;--- EAX in hex at EDI, straight into the text page.  Eight digits,
;--- high nibble first, and no service call anywhere in it: this runs
;--- with the machine half-way out of protected mode's usefulness and
;--- the console is one of the things the excursion is about to take.
park_mhex:
        pushad
        mov     ecx,8
pmh_one:
        rol     eax,4
        mov     bl,al
        and     bl,0Fh
        add     bl,'0'
        cmp     bl,'9'
        jbe     pmh_dig
        add     bl,'A' - '0' - 10
pmh_dig:
        mov     byte ptr ds:[edi],bl
        mov     byte ptr ds:[edi+1],1Fh
        add     edi,2
        loop    pmh_one
        popad
        ret
ENDIF

;=====================================================================
; park_chaincut - end the MCB chain at the top of conventional memory,
;                 and park_chainjoin puts it back.
;
; UPPER MEMORY EXISTS BECAUSE OF PAGING, AND THE PARK TURNS PAGING OFF.
; PM-DOS's UMBs are ordinary RAM mapped into the holes between A0000h
; and 100000h, and the MCB chain covers the whole span - a chain is
; contiguous, so it has to, which is what v0.38 found out.  The moment
; the kernel drops paging, every one of those addresses goes back to
; meaning what the hardware says it means: video memory and ROM.  The
; blocks are still described by a chain that says they are memory.
;
; So a walk from the head runs off the end of conventional memory into
; the frame buffer, reads whatever the VGA answers with as a block
; header, and stops - or does not stop.  RMTEST could not walk it.
; Windows walks it too, to find out how much conventional memory there
; is, and the answer it got was small enough that it said so and quit.
;
; For the length of the excursion the machine genuinely HAS no upper
; memory, so this is not a trick to get past a check: it is the chain
; telling the truth for once.  The last block below the ceiling becomes
; the last block, and gets its 'M' back on the way home.
;
; AND THE BLOCK THAT LEADS UP THERE ENDS IT TOO.  The first filler of
; the upper chain, umb_head, has its header in the top paragraph of
; conventional memory (UMB.INC), so it is still there to be linked to,
; and a program that puts back a header it saved can do exactly that:
; Windows' standard-mode swapper keeps its own block's signature from
; when it started, 'M' with the upper chain joined on, and writes it
; back when it ends so that WIN.COM can run a DOS program.  The chain
; then ran through the filler into upper memory that was not there, and
; every allocation after it - WIN.COM's EXEC of DSWAP.EXE first - came
; back "not enough memory".  With the filler a 'Z' for the trip, a chain
; joined on there still ends where the memory does.
;=====================================================================
park_chaincut:
        pushad
        mov     word ptr [park_cutseg],0
        mov     word ptr [park_linkseg],0
        mov     esi,[umb_head]
        or      esi,esi
        jz      pcc_nolink
        cmp     esi,UMB_NONE
        je      pcc_nolink
        mov     edi,esi
        shl     edi,4
        cmp     byte ptr [edi+RMCB_SIG],'M'
        jne     pcc_nolink
        mov     word ptr [park_linkseg],si
        mov     byte ptr [edi+RMCB_SIG],'Z'
pcc_nolink:
        mov     eax,[lm_top]
        shr     eax,4                   ; first paragraph above conventional
        mov     ebx,V86_TPA_SEG
        xor     edx,edx                 ; the last block seen below it
pcc_walk:
        cmp     ebx,eax
        jae     pcc_found
        mov     esi,ebx
        shl     esi,4
        cmp     byte ptr [esi+RMCB_SIG],'M'
        jne     pcc_done                ; a 'Z' below the ceiling already
                                        ; ends it, and anything else is not
                                        ; a chain we should be editing
        mov     edx,ebx
        movzx   ecx,word ptr [esi+RMCB_LEN]
        add     ebx,ecx
        inc     ebx
        jmp     short pcc_walk
pcc_found:
        or      edx,edx
        jz      pcc_done
        mov     esi,edx
        shl     esi,4
        mov     word ptr [park_cutseg],dx
        mov     byte ptr [esi+RMCB_SIG],'Z'
pcc_done:
        popad
        ret

;---------------------------------------------------------------------
; park_chainjoin - and give upper memory back.
;
; NOT BY REMEMBERING WHICH BLOCK WAS CUT.  RMDOS allocates out of this
; arena the whole time it is parked, and a split gives the TAIL block
; the marker the original carried - so the block that ends the chain
; when we come back is very often not the block that was ended, and
; putting the 'M' back where it was leaves the real 'Z' in the middle
; with upper memory orphaned behind it.  That is exactly what the
; first version of this did, and UMBTEST said so in three checks.
;
; So find the end of the chain as it is NOW, and only mend it if it
; ends exactly where conventional memory does - which is the one
; place this routine put a 'Z'.  A chain ending anywhere else is
; something else's problem and is left alone.
;---------------------------------------------------------------------
park_chainjoin:
        pushad
        cmp     word ptr [park_cutseg],0
        je      pcj_done
        mov     word ptr [park_cutseg],0
        mov     eax,[lm_top]
        shr     eax,4                   ; the paragraph the chain must reach
        mov     ebx,V86_TPA_SEG
pcj_walk:
        mov     esi,ebx
        shl     esi,4
        movzx   ecx,word ptr [esi+RMCB_LEN]
        cmp     byte ptr [esi+RMCB_SIG],'Z'
        je      pcj_last
        cmp     byte ptr [esi+RMCB_SIG],'M'
        jne     pcj_done                ; not a chain we should be editing
        add     ebx,ecx
        inc     ebx
        cmp     ebx,eax
        jb      pcj_walk
        jmp     short pcj_done          ; already runs past the ceiling
pcj_last:
        add     ebx,ecx
        inc     ebx
        cmp     ebx,eax
        jne     pcj_done                ; ends somewhere we did not end it
        mov     byte ptr [esi+RMCB_SIG],'M'
pcj_done:
        ; ...and the filler that leads up there leads up there again.
        ; It is the kernel's own block, owned and never split, so it is
        ; where park_chaincut left it - unless it was not a 'Z' by now,
        ; which nothing down there has any reason to make it.
        movzx   esi,word ptr [park_linkseg]
        or      esi,esi
        jz      pcj_out
        mov     word ptr [park_linkseg],0
        shl     esi,4
        cmp     byte ptr [esi+RMCB_SIG],'Z'
        jne     pcj_out
        mov     byte ptr [esi+RMCB_SIG],'M'
pcj_out:
        popad
        ret

;---------------------------------------------------------------------
; park_recover - put back what the excursion changed.
;---------------------------------------------------------------------
park_recover:
        pushad
        ; THE DOS DATA SEGMENT FIRST, as it was when park_fillhdr kept
        ; it: RMDOS has been building its own list of lists, SDA and
        ; current directories over it, and every box's view of DOS is
        ; read out of it.
        cmp     byte ptr [park_lowsaved],0
        je      prc_nolow
        mov     esi,OFFSET park_lowkeep
        mov     edi,DOSDATA
        mov     ecx,RL_SAVEMAX / 4
        cld
        rep     movsd
        mov     byte ptr [park_lowsaved],0
prc_nolow:
IFDEF EXIT_TRACE
        XTMARK32 58,04Ch                ; 'L'
ENDIF
        call    park_chainjoin          ; upper memory exists again
IFDEF EXIT_TRACE
        XTMARK32 59,04Dh                ; 'M'
ENDIF

        ; The DOS vectors: RMDOS took the ones still pointing at
        ; PM-DOS's stubs and wrote a jump into the stub of every one a
        ; program had hooked (rd_vecs).  The ones it took go back from
        ; the copy taken before the park, the stubs are planted again,
        ; and a TSR loaded in a box before Windows is still hooked after
        ; it.  This used to plant fresh stubs in the table, which
        ; unhooked it - and then to put the whole copy back, which
        ; re-hooked it; see park_restvecs.
        call    park_restvecs
IFDEF EXIT_TRACE
        XTMARK32 60,056h                ; 'V'
ENDIF
        mov     al,1
        call    nd_park                 ; the 32-bit drivers: it is back
                                        ; (NDLOAD.INC)

        ; Every volume, again.  RMDOS has been writing to these disks
        ; and every FAT window and cluster cached up here describes the
        ; disk as it was before it started.
        ;
        ; THE SECTOR CACHE HOLDS NOTHING HERE, because cache_park gave
        ; its chunks away on the way down and cache_unpark does not buy
        ; them back until park_release has run.  This call is therefore
        ; a no-op today and is kept anyway: what it asserts is that
        ; park_remount MOUNTS, mounting READS, and a read served out of
        ; blocks describing the disk as RMDOS found it would mount the
        ; volume that used to be there - the same trap iso_chkmedia has
        ; with a swapped disc, arrived at from the other direction.
        ; Nothing is written back either way: what RMDOS put on those
        ; sectors is the truth now.
        call    cache_dropall
IFDEF EXIT_TRACE
        XTMARK32 61,043h                ; 'C'
ENDIF
        call    park_remount
IFDEF EXIT_TRACE
        XTMARK32 63,052h                ; 'R'
ENDIF
        mov     byte ptr [vfl_parked],0         ; the next commit may mark
                                                ; them clean again

        ; DISPLAY.SYS LOADED HIGH WAS OUT OF INT 10h for the trip (see
        ; park_savevecs), so the mode Windows set on its way out came
        ; with the card's own font.  Its code page goes back on the
        ; screen here; loaded low, the driver saw that mode set itself.
        call    dl_cpshow
        popad
        ret

;---------------------------------------------------------------------
; park_savevecs / park_restvecs - the sixteen DOS vectors, 20h-2Fh,
; copied aside before the park and put back after it, with the stubs
; they may point at planted again.
;
; ONLY THE ONES RMDOS TOOK GO BACK FROM THE COPY.  The copy is the
; table as it stood at 1605h, and at 1605h the program that is parking
; may itself have vectors hooked - WIN386.EXE's real-mode half does -
; which it unhooks on its way out, before RMDOS hands back.  Putting
; the whole copy back re-hooked them, into a block park_release was
; about to free, and the first DOS box after an enhanced-mode session
; sent its INT 21h into whatever was there by then: HELLO ran, printed
; nothing and came back with errorlevel 0.  Standard mode never showed
; it because DOSX hooks nothing in this range before it asks.
;
; So each vector is looked at as RMDOS left it.  Pointing into RMDOS's
; image, it is one RMDOS took (rd_vecs takes only a vector that was
; pointing at its stub), and the copy - the stub - goes back.  Pointing
; anywhere else, it is a TSR's hook that chains to the stub, or the
; address the parking program restored, and it stays.  park_release
; has not run yet, so [park_seg] and [park_paras] still say where RMDOS
; was.
;---------------------------------------------------------------------
IF RMS_STUBLEN NE DVS_LEN
        .ERR    <RMDOS.INC's RMS_STUBLEN and PMDOS.INC's DVS_LEN disagree>
ENDIF
IF RL_SAVEMAX GT DOSDATA_SIZE
        .ERR    <RMDOS would save and restore more than the DOS data segment>
ENDIF
IF RL_LEN GT DOSDATA_SIZE
        .ERR    <RMDOS's published DOS data does not fit in the DOS data segment>
ENDIF

; ONE LAYOUT ON BOTH SIDES OF THE HANDOVER (RMDOS.INC, and DOSDATA in
; PMDOS.INC).  A driver CONFIG.SYS loaded asked the kernel where InDOS,
; the SDA and the list of lists are, and asks nobody again; a loaded
; driver's header links to the kernel's CON.  Every one of those
; addresses has to mean the same thing to RMDOS.
IF GLOL_DOSVER NE RL_DATAVER
        .ERR    <the kernel and RMDOS keep DataVersion in different places>
ENDIF
IF GLOL_MCBSEG NE RL_LOL
        .ERR    <the kernel and RMDOS start the list of lists in different places>
ENDIF
IF GLOL_HNUL NE RL_NULDEV
        .ERR    <the kernel and RMDOS keep NUL in different places>
ENDIF
IF GLOL_TAIL NE RL_LOLEND
        .ERR    <the list of lists ends in different places on the two sides>
ENDIF
IF GLOL_UMBHEAD NE RL_UMBWORD
        .ERR    <the kernel and RMDOS keep UMB_HEAD in different places>
ENDIF
IF GLOL_JSHARE NE RL_JSHARE
        .ERR    <the kernel and RMDOS keep SHARE's jump table in different places>
ENDIF
IF GLOL_RETF NE RL_DEVRET
        .ERR    <the kernel and RMDOS keep the device RETF in different places>
ENDIF
IF GLOL_HCON NE RL_DEVS
        .ERR    <the kernel's CON is not where RMDOS's is>
ENDIF
IF GLOL_HPRN NE RL_DEVS + 2 * RL_DEVLEN
        .ERR    <the kernel's PRN is not where RMDOS's is>
ENDIF
IF GNLS_OFF NE RL_NLS
        .ERR    <the country tables are not where RMDOS leaves them alone>
ENDIF
IF GNLS_END GT RL_NLSEND
        .ERR    <the country tables run past what RMDOS leaves alone>
ENDIF
IF GNLS_UPCASE NE RL_NLSUP
        .ERR    <RMDOS's 6502h would not find the kernel's upper-case table>
ENDIF
IF GNLS_TERM NE RL_NLSTERM
        .ERR    <RMDOS's 6505h would not find the kernel's terminator table>
ENDIF
IF GNLS_COLLATE NE RL_NLSCOLL
        .ERR    <RMDOS's 6506h would not find the kernel's collating table>
ENDIF
IF GNLS_DBCS NE RL_NLSDBCS
        .ERR    <RMDOS's 6507h would not find the kernel's DBCS table>
ENDIF
IF GNLS_CASEMAP NE RL_NLSMAP
        .ERR    <RMDOS's case-map call would not find the kernel's code>
ENDIF
IF GNLS_BRKFLAG NE RL_BRKFLAG
        .ERR    <RMDOS would not find the Break key where the INT 1Bh handler marks it>
ENDIF
IF GLOL_FSHARE NE RL_FSHARE
        .ERR    <the kernel and RMDOS keep SHARE's flag in different places>
ENDIF
IF SDA_OFF NE RL_SDA
        .ERR    <the kernel and RMDOS keep the SDA in different places>
ENDIF
IF GCDS_OFF NE RL_CDS
        .ERR    <the kernel and RMDOS keep the current directories in different places>
ENDIF
IF GCDS_LEN NE RL_CDSLEN
        .ERR    <the kernel's and RMDOS's current directory entries differ in size>
ENDIF

park_savevecs:
        pushad
        xor     al,al                   ; the mouse quiet, and INT 33h an
        call    dword ptr ds:[IOS_MSPARK]       ; IRET, for the trip down
        mov     esi,20h * 4
        mov     edi,OFFSET park_ivt
        mov     ecx,DVS_COUNT
        rep     movsd

        ; THE EXPANDED-MEMORY HEADER GOES NAMELESS FOR THE TRIP.  With
        ; EMS on, INT 67h points at an IRET in a paragraph that carries
        ; EMMXXXX0 at offset 0Ah - the detection the LIM specification
        ; recommends - and the calls themselves are answered by the
        ; monitor, which traps INT 67h before the IRET is ever reached.
        ; Parked there is no monitor: WIN386's loader reads the vector,
        ; finds the name, calls a manager that is nothing but an IRET,
        ; and stops with "Unsupported expanded-memory driver already
        ; installed" (the real-hardware test of 2026-10-08, booted with
        ; EMS=AUTO; every rig had run Windows with no EMS line).  So the
        ; eight bytes are blanked while RMDOS has the machine and put
        ; back by park_restvecs.  A program under Windows then finds no
        ; manager of ours, which is right: Windows brings its own.
        mov     edi,[ems_hdrseg]
        or      edi,edi
        jz      psv_out
        shl     edi,4
        mov     dword ptr [edi+DEVH_NAME],'    '
        mov     dword ptr [edi+DEVH_NAME+4],'    '
psv_out:
        call    dl_hipark               ; and every stub of a driver in
        popad                           ; upper memory past the driver,
        ret                             ; which is not there while parked
                                        ; (DEVLOAD.INC)

park_restvecs:
        pushad
        mov     al,1                    ; the mouse started again
        call    dword ptr ds:[IOS_MSPARK]
        movzx   edx,word ptr [park_seg]
        shl     edx,4                   ; EDX = RMDOS's image, first byte
        movzx   ebx,word ptr [park_paras]
        cmp     word ptr [park_cdseg],0 ; RMCD.SYS after it took INT 2Fh,
        je      prv_rmonly              ; and its room goes when the block
        add     ebx,PARK_CDPARAS        ; does: a vector into it is one to
prv_rmonly:                             ; put back as well
        shl     ebx,4
        add     ebx,edx                 ; EBX = the byte after it
        mov     esi,OFFSET park_ivt
        mov     edi,20h * 4
        mov     ecx,DVS_COUNT
prv_one:
        movzx   eax,word ptr [edi+2]    ; the vector as RMDOS left it,
        shl     eax,4                   ; as a linear address
        movzx   ebp,word ptr [edi]
        add     eax,ebp
        cmp     eax,edx
        jb      prv_keep
        cmp     eax,ebx
        jae     prv_keep
        mov     eax,dword ptr [esi]     ; into RMDOS: it took this one, and
        mov     dword ptr [edi],eax     ; the stub goes back
prv_keep:
        add     esi,4
        add     edi,4
        loop    prv_one
        call    dvs_plant
        mov     edi,[ems_hdrseg]        ; the manager's name back (see
        or      edi,edi                 ; park_savevecs)
        jz      prv_out
        shl     edi,4
        mov     dword ptr [edi+DEVH_NAME],'XMME'        ; 'EMMX'
        mov     dword ptr [edi+DEVH_NAME+4],'0XXX'      ; 'XXX0'
prv_out:
        call    dl_hiunpark             ; the upper-memory drivers' vectors
        popad                           ; (DEVLOAD.INC)
        ret

; The same sequence 21h/F1h AL=2 uses on one drive, on all of them:
; swap the volume's state in, throw away every cached thing about it,
; and mount it again.  A failed mount is not an error here - a floppy
; that is not in the drive was not readable before we parked either.
;
; AND "NOT AN ERROR" HAS TO BE SAID TO THE CRITICAL-ERROR MACHINERY,
; not just meant.  This walks EVERY drive letter, empty ones included,
; and a mount reads the medium; on an empty floppy that read fails and
; raises a critical error, which prompts - "Not ready reading drive A,
; Abort, Retry, Fail?" - on behalf of a program that asked for none of
; this, at a moment when the screen may belong to Windows and there
; may be nobody to read it.  crit_busy is the flag that makes
; crit_raise answer FAIL and return, and this is exactly the case it
; is for: housekeeping with no caller to ask.
;
; It went unnoticed for four releases because the unpark path had
; never run on a machine with an empty drive in it - the same reason,
; and very nearly the same bug, as the 4408 critical error v0.48 found
; on the way IN to Windows.  Both ends of the excursion now know that
; a drive which is not there is an answer and not a question.
;
; AND ONLY WHAT WAS MOUNTED IS MOUNTED AGAIN.  The walk used vol_select
; to reach each letter, and vol_select MOUNTS one that is not mounted -
; so an empty floppy drive was read twice on every unpark, every read
; with the BIOS's retries behind it: ten failed reads in DOSBox-X's
; log after each PARKTEST, and on a real machine the drive grinding
; through its recalibrations every time Windows exits.  vol_swap
; reaches the letter without mounting it.  A volume that was not
; mounted has nothing cached to be wrong about, and vol_select mounts
; it the first time anything asks, off whatever disk is there then.
;
; AND EACH DRIVE GOES BACK TO ITS OWN CURRENT DIRECTORY (2026-10-06).
; A mount starts a volume at its root (FAT.INC, fat_mount), so every
; excursion used to bring the machine home at the root of every drive:
; leave Windows from C:\WINDOWS and the prompt said C:\.  The directory
; each drive was in is kept across the mount and walked into again,
; the way CHDIR walks into one; if Windows took it away meanwhile, the
; root is where the drive stays.  RUNTESTS found it: a test that parks
; sent every test after it to run in C:\ instead of C:\WORK, and
; FCBTEST's wildcard delete there took its own output file.
park_remount:
        push    eax
        push    ecx
        movzx   eax,byte ptr [crit_busy]
        push    eax
        mov     byte ptr [crit_busy],1
        xor     ecx,ecx
pr_loop:
        cmp     cl,MAX_DRIVES
        jae     pr_done
        mov     al,cl
        call    vol_swap                ; this letter's state, no mount
        call    vol_discard
        cmp     byte ptr [fat_ok],0
        je      pr_next                 ; never mounted: nothing to redo
        push    ecx
        push    esi
        push    edi
        mov     eax,[cwd_cnt]           ; where it was, before the mount
        mov     [pr_cnt],eax            ; puts it at the root
        mov     esi,OFFSET cwd_names
        mov     edi,OFFSET pr_names
        mov     ecx,MAX_DEPTH * 11 / 4
        cld
        rep     movsd
        pop     edi
        pop     esi
        pop     ecx
        mov     byte ptr [fat_ok],0
        mov     al,cl
IFDEF EXIT_TRACE
        push    eax                     ; which drive is being mounted
        add     al,'A'
        mov     ah,4Fh
        mov     word ptr ds:[0B8000h + XT_COLDRV * 2],ax
        pop     eax
ENDIF
        call    vol_select              ; and mount it afresh
        jc      pr_next
        mov     eax,[pr_cnt]
        or      eax,eax
        jz      pr_next                 ; it was at the root anyway
        cmp     eax,MAX_DEPTH
        ja      pr_next
        push    ecx
        push    esi
        push    edi
        mov     [rp_cnt],eax            ; the names as a resolved path -
        mov     esi,OFFSET pr_names     ; 8.3 and canonical, as cwd_install
        mov     edi,OFFSET rp_names     ; kept them - and no long halves
        mov     ecx,MAX_DEPTH * 11 / 4
        rep     movsd
        mov     edi,OFFSET rp_lflag
        mov     ecx,MAX_DEPTH
        xor     al,al
        rep     stosb
        mov     ecx,[rp_cnt]
        call    walk_to
        jc      pr_gone                 ; not there now: the root it is
        call    cwd_here
pr_gone:
        pop     edi
        pop     esi
        pop     ecx
pr_next:
        inc     cl
        jmp     pr_loop                 ; near: MASM will not stretch a short one
pr_done:
IFDEF EXIT_TRACE
        XTMARK32 XT_COLDRV,02Dh         ; '-'
ENDIF
        pop     eax
        mov     byte ptr [crit_busy],al ; back to whatever it was, which is
                                        ; zero unless a handler is running
        pop     ecx
        pop     eax
        ret

pr_cnt      dd  0                       ; park_remount: one drive's current
pr_names    db  MAX_DEPTH * 11 dup (0)  ; directory, across its mount

;---------------------------------------------------------------------
; park_release - give the low memory back
;---------------------------------------------------------------------
park_release:
        pushad
        ; The guest's A20 back the way the guest left it - see park_run.
        ; Unconditional, and saved at the top of park_run rather than
        ; where it is changed, so that the paths which fail before the
        ; change restore the value they saved rather than last time's.
        mov     al,byte ptr [park_a20]
        call    dword ptr ds:[IOS_A20]

        mov     edx,dword ptr [park_xmsblk]
        or      edx,edx
        jz      prl_noxms
        call    arena_free
        mov     dword ptr [park_xmsblk],0
        mov     dword ptr [park_xmsbase],0
        mov     dword ptr [park_xmslen],0
prl_noxms:
        mov     ax,word ptr [park_pspseg]
        or      ax,ax
        jz      prl_nop
        call    lm_free
        mov     word ptr [park_pspseg],0
prl_nop:
        ; THE HMA WAS NEVER ALLOCATED, SO IT IS NOT FREED.  It is not
        ; in the arena and lm_free has no block to find; handing it a
        ; segment of FFFFh would be asking it to walk an MCB chain
        ; from the ROM.
        cmp     byte ptr [park_high],0
        jne     prl_wasHMA
        mov     ax,word ptr [park_seg]
        or      ax,ax
        jz      prl_none
        call    lm_free
prl_wasHMA:
        mov     byte ptr [park_high],0
        mov     word ptr [park_seg],0
        mov     word ptr [park_cdseg],0         ; RMCD went with the block
        mov     byte ptr [park_cdroom],0
        mov     byte ptr [park_cmroom],0        ; and so did RMCACHE.SYS
        mov     word ptr [park_ccseg],0
prl_none:
        mov     dword ptr [park_wcdef],-1       ; the next Windows reckons again
        popad
        ret
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; Data
;=====================================================================
park_name   db  'A:\RMDOS.SYS',0      ; park_loadrm: the name from +3, and
                                        ; the whole of it with the current
                                        ; drive's letter
park_cdname db  'RMCD.SYS',0
park_ccname db  'RMCACHE.SYS',0
park_cdroom db  0                       ; the block has RMCD's room after
                                        ; RMDOS's 64K
park_cmroom db  0                       ; ...and RMCACHE.SYS's block after
                                        ; that (park_cmparas)
park_ccseg  dw  0                       ; RMCACHE.SYS is loaded there, or 0
park_ccsegt dw  0                       ; (park_loadcc's, until it is)
park_cchnd  dw  0                       ; park_ccprobe's and park_loadcc's file
park_ccsize dd  0                       ; ...its size
park_ccparas dd 0                       ; ...and its block's paragraphs: as
                                        ; set aside (park_loadrm), then as used
park_cchdr  db  RCC_LEN dup(0)          ; its header, as park_ccprobe read it
park_ccnewer db 0                       ; park_ccprobe: the file needs a newer
                                        ; PM-DOS (park_cmparas clears it)
park_ccmsg  db  'RMCACHE: Incorrect PM-DOS version.',13,10,0
park_cdseg  dw  0                       ; RMCD.SYS is loaded there, or 0
park_cdsize dd  0
park_nisos  db  0                       ; park_isoimgs: the .ISO images,
park_isos   db  RCH_IMGMAX * 2 dup(0)   ; a letter and a unit each
IF RCH_IMGMAX * 2 NE 8
        .ERR    <PARK.INC: park_loadcd copies RCH_IMGS as two dwords>
ENDIF
park_cdlet  db  0                       ; park_cdfind's answer: the letter,
park_cdsel  db  0                       ; master or slave, the command
park_cdbase dw  0                       ; block, and the control port
park_cdctrl dw  0
pfh_ximg    db  0                       ; pfh_rows: images go over (RMX_ rows)
park_lowsaved db 0                      ; park_lowkeep holds the DOS data
                                        ; segment, until park_recover puts
                                        ; it back
;--- park_wckb's: MS-DOS 6.22's SMARTDRV.EXE with no sizes, its "cache
;--- size while running Windows" by the XMS it finds free as it loads,
;--- in KB - measured (KERN3\run\sd*, r*, t*: QEMU at 2-16MB, and
;--- RAMDRIVE.SYS /E taking XMS before it, 2026-12-09): free up to 1024K,
;--- no cache; to 2048K, 256K; to 4096K, 512K; to 6144K, 1024K; more,
;--- 2048K.  Each bound is the last kilobyte of its row (1024K free:
;--- none; 1025K: 256K).  RMC_DEFKB is the last row's.
        ALIGN   4
park_wcdef  dd  -1                      ; park_wckb's reckoning, KB; -1 none
park_sdtab  dd  1024, 0
            dd  2048, 256
            dd  4096, 512
            dd  6144, 1024
            dd  0FFFFFFFFh, RMC_DEFKB
; park_lowkeep is 4K of nothing until a park fills it, so it is not in
; the file: it is in _KBSS2 after clus_buf (DOSMAIN.ASM).  That is the
; kernel's memory as much as this is - a park hands RMDOS the arena's
; free memory and nothing else (RMH_XMSBASE), so what is kept there is
; there when park_recover comes for it.
_DDATA    ENDS
_KBSS2  SEGMENT
IF ($ - kbss2_start) AND 3
        .ERR    <PARK.INC: park_lowkeep in _KBSS2 is not on a dword>
ENDIF
park_lowkeep db RL_SAVEMAX dup(?)
IF RL_SAVEMAX MOD 4
        .ERR    <PARK.INC: RL_SAVEMAX is copied a dword at a time>
ENDIF
park_jftkeep db PJ_MAX * PJ_LEN dup(?)  ; park_jfts: the tables as PM-DOS
                                        ; had them, park_njft of them
_KBSS2  ENDS
_DDATA    SEGMENT
        ALIGN   4                       ; for park_prog, as it was
IF RL_SAVEMAX GT DOSDATA_SIZE
        .ERR    <PARK.INC: RMDOS builds past the DOS data segment>
ENDIF
park_prog   dd  0
park_seg    dw  0
park_pspseg dw  0
park_hnd    dw  0
park_size   dd  0
park_paras  dw  0
park_psize  dd  0
park_exit   dw  0
park_why    dw  0
park_blk    db  GVP_LEN dup(0)
park_xmsblk  dd  0                      ; the arena block, for giving back
park_xmsbig    dd 0                   ; the largest allocated block,
park_xmsbigown dd 0                   ; whose it is,
park_xmscur    dd 0                   ; and who the park is running as
park_xmstotal dd 0                     ; every free byte in the arena
park_xmsavail dd 0                     ; and what arena_avail said, which
                                                ; is the only way to tell an empty
                                                ; arena from a failed allocate
park_xmsbase dd  0                      ; and the aligned range inside it
park_xmslen  dd  0
park_lderr   dd  ERR_NOFILE             ; WHERE in park_loadrm it went
                                        ; wrong - every one of its six
                                        ; failures used to say "no file"
park_high    db  0                      ; the image went in the HMA, so it
                                        ; is not the arena's to give back
park_cutseg  dw  0                     ; the block whose 'M' became a 'Z'
park_linkseg dw  0                     ; ...and umb_head, when its 'M' did
park_resseg  dw  0                     ; the segment vl_winres reserved
                                        ; under WIN386.EXE, until the park
                                        ; takes it
park_a20     db  0                      ; the guest's emulated gate, which
                                        ; the excursion has to force open
                                        ; and then hand back
park_njft    dd  0                      ; park_jfts: the tables it wrote
park_psp     dw  0                      ; the guest process to resume, and
park_iret    db  RMI_LEN dup(0)         ; the registers to resume it with
             db  0,0
park_ivt     dd  DVS_COUNT dup(0)       ; 20h-2Fh as the boxes left them
_DDATA  ENDS
_DOS    SEGMENT
