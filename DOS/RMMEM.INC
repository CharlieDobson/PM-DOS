;=====================================================================
; RMMEM.INC - the arena, the process, EXEC and terminate
;
; THE ARENA IS NOT BUILT HERE.  It is already in conventional memory,
; in DOS's own format, with the running program in it - PM-DOS's
; lm_* layer put it there because a 16-bit program has to be able to
; walk an MCB chain, and below 1MB the page map is the identity so
; every one of those segment numbers still means what it meant before
; the mode switch.  RMDOS adopts the chain and carries on allocating
; out of it.
;
; That is the single largest reason this file is short.  A DOS that
; had to build an arena would also have to decide where the running
; program went, and there is no answer to that which does not involve
; moving it.
;=====================================================================

;--- MCB fields are RMCB_* in PMDOS.INC, because PM-DOS's own low
;--- memory layer writes exactly this shape.

MCB_FIRST       EQU 8                   ; the "owner" of a block DOS keeps

;=====================================================================
; mcb_walk - visit every block.  Entry: nothing.  Each iteration
;            leaves BX = the header's segment and AX = its length.
;            CF set when the chain is broken.
;
; It is a macro-shaped loop rather than a routine because every caller
; wants to do something different in the middle, and a callback in
; 16-bit assembly costs more than the four lines it saves.
;=====================================================================

;=====================================================================
; 48h - allocate BX paragraphs -> AX = the segment after the header.
;       On failure BX comes back with the largest block there is.
;=====================================================================
fn48:
        mov     bx,[bp+F_BX]
        call    mem_alloc
        jc      f48_bad
        mov     [bp+F_AX],ax
        jmp     i21_ok
f48_bad:
        mov     [bp+F_BX],bx            ; the biggest on offer
        jmp     i21_enomem

;--- mem_alloc - BX = paragraphs -> AX = segment, CF set if it will not
;--- fit and BX = the largest free run.
mem_alloc:
        push    cx
        push    dx
        push    si
        push    di
        push    es
        mov     cx,bx                   ; what was asked for
        xor     di,di                   ; the best so far, 0 = none
        xor     dx,dx                   ; the largest seen
        mov     bx,[h_mcbhead]
ma_walk:
        mov     es,bx
        mov     al,es:[RMCB_SIG]
        cmp     al,'M'
        je      ma_look
        cmp     al,'Z'
        jne     ma_broken
ma_look:
        cmp     word ptr es:[RMCB_OWN],0
        jne     ma_next
        call    mem_coalesce            ; free, so see if the next is too
        mov     ax,es:[RMCB_LEN]
        cmp     ax,dx
        jbe     ma_nobest
        mov     dx,ax
ma_nobest:
        cmp     ax,cx
        jb      ma_next
        ; Big enough.  First fit, which is what DOS's default strategy
        ; is and what nothing in Windows changes.
        mov     di,bx
        jmp     short ma_found
ma_next:
        cmp     byte ptr es:[RMCB_SIG],'Z'
        je      ma_end
        mov     ax,es:[RMCB_LEN]
        add     bx,ax
        inc     bx
        jmp     short ma_walk
ma_end:
        xor     di,di
ma_found:
        or      di,di
        jz      ma_none

        mov     es,di
        mov     ax,es:[RMCB_LEN]
        cmp     ax,cx
        je      ma_exact

        ; Split it: the block cx paragraphs long, and after it a free
        ; one with what is left and the marker this one had
        mov     bx,cx
        call    mcb_split
ma_exact:
        mov     es,di
        mov     ax,[rd_psp]
        mov     es:[RMCB_OWN],ax
        mov     ax,di
        inc     ax
        pop     es
        pop     di
        pop     si
        pop     dx
        pop     cx
        clc
        ret
ma_none:
        mov     bx,dx
        pop     es
        pop     di
        pop     si
        pop     dx
        pop     cx
        stc
        ret
ma_broken:
        xor     bx,bx
        pop     es
        pop     di
        pop     si
        pop     dx
        pop     cx
        stc
        ret

;--- mcb_split - ES = a block's header, BX = the paragraphs it keeps,
;--- fewer than it has -> the block BX long and marked M, and after it
;--- a free block with the rest and the marker the block had.  ES and
;--- BX kept; AX = the rest, CX = its header, DL = the marker.  48h's
;--- split, 4Ah's shrink and 31h's cut.
mcb_split:
        mov     ax,es:[RMCB_LEN]
        mov     cx,es
        add     cx,bx
        inc     cx                      ; the new header's own paragraph
        mov     dl,es:[RMCB_SIG]
        mov     byte ptr es:[RMCB_SIG],'M'
        mov     es:[RMCB_LEN],bx
        sub     ax,bx
        dec     ax
        push    es
        mov     es,cx
        mov     es:[RMCB_SIG],dl        ; the tail inherits M or Z
        mov     word ptr es:[RMCB_OWN],0
        mov     es:[RMCB_LEN],ax
        pop     es
        ret

;--- mem_coalesce - ES = a free block's header.  Absorb the free blocks
;--- after it, so that a chain of small frees becomes one big one.
;
; WITHOUT THIS, FREEING BACKWARDS FRAGMENTS THE ARENA FOR GOOD.  DOS
; joins adjacent free blocks when it looks for space rather than when
; it frees, because a free does not know what is next to it and a
; search is walking past it anyway.
mem_coalesce:
        push    ax
        push    bx
        push    cx
        push    es
        push    ds
mc_more:
        cmp     byte ptr es:[RMCB_SIG],'Z'
        je      mc_done
        mov     bx,es
        mov     ax,es:[RMCB_LEN]
        add     bx,ax
        inc     bx
        push    es
        mov     es,bx
        cmp     word ptr es:[RMCB_OWN],0
        jne     mc_stop
        mov     cx,es:[RMCB_LEN]
        mov     bl,es:[RMCB_SIG]
        pop     es
        add     ax,cx
        inc     ax                      ; the absorbed header counts too
        mov     es:[RMCB_LEN],ax
        mov     es:[RMCB_SIG],bl        ; and its marker comes with it
        jmp     short mc_more
mc_stop:
        pop     es
mc_done:
        pop     ds
        pop     es
        pop     cx
        pop     bx
        pop     ax
        ret

;--- mcb_arg - ES = the header of the block whose data the caller's ES
;--- is.  A header that is neither M nor Z ENDS THE CALL with error 7
;--- (mcb_argdx: DX) and carry, and the handler is not come back to: for
;--- a handler's first lines only, as i21_hsft is.  AX and DX lost.
mcb_arg:
        mov     dx,ERR_BADMCB
mcb_argdx:
        mov     ax,[bp+F_ES]
        dec     ax
        mov     es,ax
        mov     al,es:[RMCB_SIG]
        cmp     al,'M'
        je      mga_ok
        cmp     al,'Z'
        je      mga_ok
        pop     ax                      ; the return into the handler
        mov     ax,dx
        jmp     i21_fail
mga_ok:
        ret

;=====================================================================
; 49h - free the block whose data segment is ES
;
; NO BLOCK THERE IS 9, as MS-DOS 6.22 answers 49h (4Ah's is 7) and the
; kernel's vdm_dealloc: measured, LOC6.TXT A6.  7 until 2026-12-20.
;=====================================================================
fn49:
        mov     dx,ERR_BADBLOCK
        call    mcb_argdx
        mov     word ptr es:[RMCB_OWN],0
        jmp     i21_ok

;=====================================================================
; 4Ah - resize the block at ES to BX paragraphs
;
; AND THE BLOCK BECOMES THE CURRENT PROCESS'S, as every successful 4Ah
; makes it in MS-DOS: $SETBLOCK finishes in $ALLOC's alloc_set_owner,
; which writes CurrentPDB into the owner (DOS4SRC dos/alloc.asm).  A
; program built to load high counts on that.  WfW's NET.EXE moves its
; PSP up under its image, makes that one current with 50h, shrinks the
; block it was loaded in to end there, and copies that block's owner
; into the block that is left - its own image.  Under MS-DOS the owner
; it copies is the new PSP, and 4Ch frees the image.  Here it was the
; old one, so every NET command left 140K behind it, and in a DOS box
; under Windows the NET USEs of Charlie's logon script soon had no room:
; "Program too big to fit in memory".
;=====================================================================
fn4A:
        call    mcb_arg
        mov     bx,[bp+F_BX]
        call    mem_coalesce            ; grow into what is free after it
        mov     ax,es:[RMCB_LEN]
        cmp     bx,ax
        je      f4A_done
        ja      f4A_toobig

        ; Shrinking: a new free header where the block now ends
        call    mcb_split
f4A_done:
        mov     ax,[rd_psp]
        mov     es:[RMCB_OWN],ax
        jmp     i21_ok
f4A_toobig:
        mov     [bp+F_BX],ax            ; the most it can be
        jmp     i21_enomem

;=====================================================================
; 58h - the allocation strategy.  Answered, and then ignored.
;
; PM-DOS acts on this because it has upper memory to put things in.
; RMDOS has one chain and no UMBs - the pages PM-DOS mapped up there
; were PAGES, and paging stopped when we parked - so first fit is the
; only strategy there is.  Remembering what was asked for and reporting
; it back is not a pretence: a program that sets a strategy and reads
; it back to check gets a consistent answer, and one that sets it in
; order to place a block somewhere specific has nowhere to place it
; either way.
;=====================================================================
fn58:
        mov     al,byte ptr [bp+F_AX]
        or      al,al
        jz      f58_getstrat
        cmp     al,1
        je      f58_setstrat
        cmp     al,2
        je      f58_getlink
        cmp     al,3
        je      f58_setlink
        jmp     i21_unsup
f58_getstrat:
        movzx   ax,byte ptr [rd_strat]
        mov     [bp+F_AX],ax
        jmp     i21_ok
f58_setstrat:
        mov     al,byte ptr [bp+F_BX]
        mov     [rd_strat],al
        jmp     i21_ok
f58_getlink:
        jmp     i21_okw0    ; no upper memory to link
f58_setlink:
        jmp     i21_ok

;=====================================================================
; 26h - build a PSP at DX, copied from ours
; 55h - build a CHILD PSP at DX, with SI as the top of its memory
;
; 55h IS UNDOCUMENTED AND IT IS NOT OPTIONAL.  Windows creates a PSP
; for every task it runs and it creates them with 55h, not with 4Bh:
; Program Manager lives in one, and so does every program it starts.
; RMDOS answered "unsupported", so the PSP Windows got back was never
; initialised - PSP:32h, the number of handles the process is allowed,
; came back as whatever happened to be in that memory, which was zero
; - and every file the shell tried to open was refused with "too many
; open files".  Twenty-four refusals of PROGMAN.INI in a row, and a
; Program Manager with no groups in it.  That is the whole of v0.54's
; "what is still wrong".
;
; 26h is the same routine without the process: the copy, the INT 20h,
; the handle table, and no parent, no inheritance and no change of
; current process.  Both follow $Dup_PDB and
; $CREATE_PROCESS_DATA_BLOCK in the DOS 4 source, DOS/misc.asm.
;
; AND THE COPY IS 256 BYTES.  It was 128, which stops four bytes short
; of PSP:34h - the pointer that says where the handle table is.  DOS
; copies 80h WORDS; this copied 80h BYTES.
;=====================================================================
fn55:
        mov     byte ptr [rd_pspchild],1
        jmp     short f26_common
fn26:
        mov     byte ptr [rd_pspchild],0
f26_common:
        push    es
        push    ds
        push    si
        push    di
        mov     ax,[bp+F_DX]
        mov     [rd_pspnew],ax

;--- the whole of it
        mov     es,ax
        mov     ds,[rd_psp]
        xor     si,si
        xor     di,di
        mov     cx,100h
        cld
        rep     movsb
        push    cs
        pop     ds

;--- the handles the parent has, from wherever the parent keeps them
        mov     es,[rd_psp]
        call    jft_ptr                 ; -> ES:DI the parent's, CX of them
        mov     si,di
        mov     ax,es
        mov     ds,ax
        mov     es,word ptr cs:[rd_pspnew]
        mov     di,18h
        cmp     cx,JFT_COUNT
        jbe     f26_fits
        mov     cx,JFT_COUNT            ; only the first twenty travel
f26_fits:
        cld
        rep     movsb
        push    cs
        pop     ds

;--- ...and the table the child will use is its OWN, which is the
;--- whole point: a child that inherits its parent's POINTER shares
;--- its parent's table and closes its parent's files.
        mov     es,[rd_pspnew]
        mov     word ptr es:[0],20CDh   ; INT 20h, as DOS has always left it
        mov     word ptr es:[32h],JFT_COUNT
        mov     word ptr es:[34h],18h
        mov     ax,[rd_pspnew]
        mov     word ptr es:[36h],ax
        ; THE VERSION AT PSP:40h STAYS THE ONE THE COPY BROUGHT: the
        ; maker's.  MS-DOS's SETMEM stamps the real one, which there was
        ; 6.22; here it is 0.x, which a program reads as DOS 1.  Windows
        ; builds every task's PSP with 55h out of KRNL386.EXE's (or
        ; KRNL286.EXE's), so its tasks are told what SETVER tells the
        ; kernel, and SETVER need not name every Windows program.

;--- ...and where it will go when it ends.  SETMEM, at the bottom of
;--- $CREATE_PROCESS_DATA_BLOCK, copies vectors 22h, 23h and 24h out
;--- of the interrupt table and into the new PSP - so a process built
;--- by 55h has a terminate address of its own from the moment it
;--- exists, and it is the one its maker had installed, not the one
;--- the PSP it was copied from was carrying.
        call    psp_stamp


        cmp     byte ptr [rd_pspchild],0
        je      f26_done

;--- a CHILD: the top of its memory comes from SI, it names its
;--- parent, it holds a reference to every handle it inherited, and it
;--- becomes the current process.
        mov     ax,[bp+F_SI]
        mov     word ptr es:[2],ax
        mov     ax,[rd_psp]
        mov     word ptr es:[16h],ax
        call    jft_inherit             ; what DOS hands on, held
        mov     ax,[rd_pspnew]
        mov     [rd_psp],ax
f26_done:
        pop     di
        pop     si
        pop     ds
        pop     es
        jmp     i21_ok

;---------------------------------------------------------------------
; jft_inherit - ES = a new process's PSP, whose table at ES:18h holds a
;               copy of its parent's first twenty: each entry DOS would
;               not hand on becomes FFh, and each other one takes a
;               reference.  55h's and EXEC's.  All kept.
;
; AND DOS ASKS ABOUT EVERY ONE OF THEM BEFORE IT KEEPS IT.
;
; CreateCopy's dup loop calls SFFromHandle for each entry it has just
; copied and stores -1 - not the handle - for anything that is closed,
; marked sf_no_inherit, or a network FCB; only what is left is
; DOS_DUPed into the child.  This copied all twenty wholesale and took
; a reference on every one that was not FFh.
;
; That is not a detail on this workload.  WINDOWS OPENS EVERY FILE IT
; LOADS WITH MODE 80h - the no-inherit bit - so on real DOS a task's
; PSP inherits the standard handles and nothing else, and when the
; task ends DOS closes nothing of the shell's.  Measured here at
; TASKMAN's exit: eighteen handles closed, every one of them Windows'.
; See misc.asm, $CREATE_PROCESS_DATA_BLOCK, and NOTES.TXT v0.57.
;---------------------------------------------------------------------
jft_inherit:
        pusha
        xor     bx,bx
jin_lp:
        mov     al,es:[bx+18h]
        cmp     al,0FFh
        je      jin_next
        call    sft_ofsfn               ; AL -> SI (RMSHARE.INC)
        jc      jin_drop
        cmp     word ptr [si+SFT_REF],0
        je      jin_drop                ; not open any more
        test    byte ptr [si+SFT_DEVINFO+1],NF_NOINH    ; opened no-inherit,
        jnz     jin_drop                ; which DOS marks in its flags word
                                        ; (sft_askmode, RMFILE2.INC; net_open)
        call    sft_addref              ; AL = the index
        jmp     short jin_next
jin_drop:
        mov     byte ptr es:[bx+18h],0FFh
jin_next:
        inc     bx
        cmp     bx,JFT_COUNT
        jb      jin_lp
        popa
        ret

rd_pspnew   dw  0                       ; 26h/55h: the PSP being built
rd_pspdie   dw  0                       ; ...and the one that is ending
rd_pspfrm   dw  0                       ; ...and whose frame it goes back on
rd_pspchild db  0                       ; ...and whether it is a process

;=====================================================================
; 50h - set the current PSP; 51h and 62h read it back
;=====================================================================
fn50:
        mov     ax,[bp+F_BX]
        mov     [rd_psp],ax
        jmp     i21_ok

fn51:
        mov     ax,[rd_psp]
        mov     [bp+F_BX],ax
        jmp     i21_ok

;=====================================================================
; 4Ch - terminate with the code in AL
; 31h - terminate and stay resident, DX paragraphs
;
; AND THIS IS WHERE THE EXCURSION ENDS.  There is no shell here to
; return to: RMDOS was loaded to run one thing, and when that thing is
; over the machine goes back to PM-DOS.  A program EXECed by another
; program is different - see fn4B, which puts a return address in
; rd_parent and gets control back at the label below.
;=====================================================================
fn4C:
        mov     al,byte ptr [bp+F_AX]
        movzx   ax,al
        mov     [rd_exitcode],ax
        mov     byte ptr [rd_exitway],0
        jmp     term_common

fn31:
        mov     al,byte ptr [bp+F_AX]
        movzx   ax,al
        mov     ah,3                    ; DOS records the WAY it ended, and
        mov     [rd_exitcode],ax        ; 4Dh reports both halves
        mov     byte ptr [rd_exitway],3

        ; Keep DX paragraphs of the current PSP's block, then fall
        ; through: staying resident still ends this program.
        mov     bx,[bp+F_DX]
        cmp     bx,11h                  ; nothing smaller than a PSP
        jae     f31_size
        mov     bx,11h
f31_size:
        push    es
        mov     ax,[rd_psp]
        dec     ax
        mov     es,ax
        cmp     byte ptr es:[RMCB_SIG],'M'
        je      f31_cut
        cmp     byte ptr es:[RMCB_SIG],'Z'
        jne     f31_nocut
f31_cut:
        mov     ax,es:[RMCB_LEN]
        cmp     bx,ax
        jae     f31_nocut
        call    mcb_split
f31_nocut:
        pop     es
        mov     ax,1122h                ; a redirector hears of it as well -
        call    net_call                ; see term_common
        jmp     short term_resident

term_common:
        ; Everything this program had open, closed; everything it
        ; allocated, freed.  A program that leaves a file open and
        ; exits has always had DOS clean up after it.
        ;
        ; AND A REDIRECTOR IS TOLD, as MS-DOS tells it (DOS4SRC
        ; dos/ctrlc.asm, reset_environment, and dos/abort.asm): 1122h
        ; for every process that ends, resident or not, before anything
        ; is closed; and for one that is truly going, 111Dh once its
        ; handles are - each redirector file among them closed through
        ; 1106h by proc_close - so that whatever the redirector still
        ; holds for the process goes too.  The SDA names the process
        ; (net_call), which is still the current one here.
        ;
        ; NOT A PROCESS THAT IS ITS OWN PARENT: DOS closes and frees
        ; nothing of it, and sends it to its terminate address on its
        ; own stack (DOS4SRC dos\ctrlc.asm, reset_environment: parent =
        ; current goes to reset_return, past arena_free_process and
        ; DOS_ABORT).  COMMAND.COM makes itself its own parent so that
        ; an Abort in one of its own commands puts its prompt back
        ; (PSP:0Ah).  Until 2026-12-22 its handles and memory went here,
        ; and then the whole machine went home (term_home): the shell of
        ; a Windows box answering Abort to its own DIR A: reset the PC
        ; (H57.TXT section 14, B5).  The PSP RMDOS was handed still ends.
        mov     ax,1122h
        call    net_call
        push    es
        mov     ax,[rd_psp]
        mov     es,ax
        cmp     ax,es:[16h]
        pop     es
        jne     tc_going
        cmp     ax,[h_psp]
        jne     term_resident           ; its own parent: nothing goes
tc_going:
        call    fb_endproc              ; its FCBs (RMFCB.INC), then
        call    proc_close              ; its handles
        mov     ax,111Dh
        call    net_call
        call    proc_free
term_resident:
        call    rd_flush

;---------------------------------------------------------------------
; WHERE A PROCESS GOES WHEN IT ENDS IS WRITTEN IN ITS OWN PSP.
;
; DOS keeps the terminate address at PSP+0Ah, the Ctrl-C and critical
; error addresses in the eight bytes after it, and the parent's PSP at
; PSP+16h.  $Abort in DOS4SRC\DOS\proc.asm copies all twelve of
; those bytes back into the interrupt table, makes the parent current,
; takes the parent's stack out of the PARENT's PSP, and leaves through
; the address it has just restored into vector 22h.  Every one of them
; is a property of the process that is ending.
;
; RMDOS kept them in five words of its own, written by 4Bh.  That is
; indistinguishable from the real thing as long as every process is
; started by an EXEC - which was true of everything that had ever run
; on it, and is not true of Windows.  Windows builds a PSP for each
; task with 55h and starts the task itself, so the first task to call
; 4Ch was answered with WIN.COM's EXEC return address: the Task List
; closing unwound the whole session, and the release build reset the
; machine on the way out.  See NOTES.TXT, v0.56.
;---------------------------------------------------------------------
        mov     ax,[rd_psp]
        mov     es,ax
        mov     [rd_pspdie],ax
IFDEF DBG_LPT
        call    rdbg_term               ; who is ending, and where it says
ENDIF                                   ; it wants to go
        cmp     ax,[h_psp]              ; the PSP RMDOS was handed - there
        je      term_home               ; is nothing above it that is ours
        mov     bx,es:[16h]             ; the parent
        or      bx,bx
        jz      term_home
        ; ITS OWN PARENT goes on with the rest: its terminate address, on
        ; the frame its own PSP's stamp names (tc_ownfrm), which is the
        ; stack DOS's reset_return takes it from (PDB_user_stack).
        mov     ax,word ptr es:[0Ah]    ; the terminate address
        mov     dx,word ptr es:[0Ch]
        mov     cx,ax
        or      cx,dx
        jz      term_home
        call    term_kexec              ; the kernel's EXEC: its return, or
        jc      term_home               ; nowhere to go but home

        cli
        call    psp_unstamp             ; 22h, 23h and 24h, back out of
                                        ; the PSP that is going away
        mov     [rd_psp],bx

;--- AND THE PARENT IS PUT BACK EXACTLY WHERE IT STOOD.
;
; reset_environment does not simply jump to the terminate address.  It
; loads the parent's stack, restores the parent's registers off it,
; throws away the three words the parent's own INT 21h pushed, pushes
; flags and the terminate address in their place, and IRETs.  The
; parent comes back with its registers as they were when it called,
; carry clear, interrupts on, and no trace of the call it made - which
; is why DOS documents EXEC as destroying every register a program
; owns.
;
; So the frame is edited where it lies: the terminate address goes
; into the frame's own IP and CS and the flags word becomes 0202h,
; and then the ordinary exit sequence runs.  Arriving at a FOREIGN
; terminate address with RMDOS's frame still under it is what made
; DOSX print "Standard Mode: Fault in MS-DOS Extender." the first time
; a Windows task's 4Ch reached Windows instead of WIN.COM.
;--- AND WHICH FRAME, WHICH IS THE WHOLE OF v0.57.
;
; DOS resumes the parent on the stack out of the PARENT's PSP -
; ctrlc.asm reset_environment, MOV SS,DS:[PDB_user_stack+2] with
; CurrentPDB already popped to the parent - and PDB_user_stack is
; stamped on every INT 21h with the caller's SS:SP.  For a child that
; was EXECed that is exactly right: the parent is standing inside a
; 4Bh that has never returned, and its stamp IS that call's frame.
;
; WINDOWS DOES NOT EXEC ITS TASKS.  It builds a PSP with 55h, sets it
; current with 50h and calls 4Ch itself, on its own stack, and the
; parent it names has no outstanding call at all: its stamp is
; whatever DOS call it last made on its own account, two bytes and one
; word away from the frame the 4Ch actually pushed.  Measured, v0.57:
; the parent's stamp was 097A:2320 and the 4Ch's own frame 097A:231E,
; so every register the task came back with was one slot out of step -
; SI=0FEC, BP=2332, CX=4C00 are in the extender's fault dump because
; they are what came off that frame - and DOSX faulted eight DOS calls
; later at EC=200C, always the same.
;
; So the question is not "parent or child", it is WHETHER THE PARENT
; IS WAITING IN A CALL, and RMDOS is the only thing that knows: it
; records the PSP of every INT 21h it is still inside, one per nesting
; level.  If the call enclosing this one was made by the parent, the
; parent is waiting in it and DOS's rule is right.  If it was not -
; which for a Windows task means WIN.COM's EXEC of the extender, four
; levels away and nothing to do with this - then there is nothing to
; resume and the terminate is a plain return: the process's own frame,
; its own registers, its own SP, and the terminate address in place of
; the return address.  With that, Escape on the Task List closes the
; Task List, and Clipboard Viewer starts and exits.
;
;--- AND A PARENT WAITING IN AN EXEC IS SEEN BY ITS FRAME (2026-10-07).
;
; The nesting record above never shows one.  fn4B puts the depth back to
; nought before it jumps to the child - the call is over as far as the
; stacks are concerned - so a child's 4Ch arrives at depth one, below
; "this call and one below it", and every EXECed child was given a
; plain return: the parent resumed on the CHILD's stack, in the
; child's freed memory.  COMMAND.COM reloads its own stack after an
; EXEC, as DOS 2 made everyone do, and never showed it; NETTEST's EXEC
; of a program on a redirector's drive returned through that stack into
; nothing, and PARKEXEC had only been passing on the child's leftovers.
;
; What does show it costs nothing to keep: exec_psp copied this
; process's terminate address OUT OF the parent's frame, the 4Bh's own
; return address, and the parent's PSP stamp still names that frame,
; since the parent has made no call since.  So a parent whose stamped
; frame returns to exactly this process's terminate address is waiting
; in the EXEC that started it, and DOS's rule applies.  A Windows task's
; parent has a stamp from whatever call it last made, which returns
; somewhere else.  No table, and so nothing for two virtual machines'
; processes to be confused in: the same segment can be a PSP in both.
        push    ax
        push    bx
        push    si
        mov     [rd_pspfrm],bx          ; the parent, as DOS has it
        push    ds
        push    es
        mov     es,bx
        lds     si,dword ptr es:[2Eh]   ; the frame the parent stands in...
        cmp     ax,word ptr [si+F_IP]   ; ...returns where this one ends?
        jne     tc_notexec
        cmp     dx,word ptr [si+F_CS]
tc_notexec:
        pop     es
        pop     ds
        je      tc_frmdone              ; yes: waiting in its EXEC
        movzx   si,byte ptr [rd_stkdep]
        cmp     si,2                    ; this call, and one below it
        jb      tc_ownfrm
        sub     si,2
        cmp     si,RD_STKLVL
        jae     tc_ownfrm
        shl     si,1
        mov     ax,[rd_stkpsp + si]
        cmp     ax,bx
        je      tc_frmdone              ; the parent is waiting in it
tc_ownfrm:
        mov     ax,[rd_pspdie]
        mov     [rd_pspfrm],ax
tc_frmdone:
        pop     si
        pop     bx
        pop     ax

        push    ds
        mov     es,[rd_pspfrm]
        mov     cx,word ptr es:[2Eh]    ; the stack the frame is on, out of
        mov     si,word ptr es:[30h]    ; whichever PSP is answering
        mov     ds,si
        mov     di,cx
        mov     word ptr [di+F_IP],ax
        mov     word ptr [di+F_CS],dx
        mov     word ptr [di+F_FL],0F202h   ; IF on, carry clear - and the
                                    ; high bits DOS itself pushes
        pop     ds
        mov     byte ptr [rd_indos],0   ; the two counters this call
        mov     byte ptr [rd_stkdep],0  ; raised and will never lower
        call    sft_pub                 ; the pool, as i21_out (RMSHARE.INC)
        call    sda_sync                ; the parent is the process now,
                                        ; and the published SDA says so
        call    crit_out                ; and this call is over, as far as
        call    stk_free                ; DOSMGR and the stacks are concerned
        mov     ss,si
        mov     sp,cx
        pop     es
        pop     ds
        popa
        iret

term_home:
        ; Nothing above this one is RMDOS's to return to.  The
        ; excursion is over; the machine goes back to PM-DOS.
IFDEF EXIT_TRACE
        XTMARK16 51,058h                ; 'X'
ENDIF
        jmp     rd_goback

;--- term_kexec - is the parent waiting in the KERNEL's EXEC? ---------
; ES = the PSP that is ending, BX its parent, DX:AX its terminate
; address (the segment in DX).
;
; A PSP the kernel built before the park holds PM-DOS's INT 22h stub
; there, because the kernel takes a child home from its own nesting
; stack and not from the PSP (vdm_psp, vdm_toparent).  Under RMDOS the
; stub is a bare IRET, and the first such child to end here - Windows'
; standard-mode swapper, which WIN.COM had EXECed and which ends so that
; WIN.COM can run a DOS program - IRETed from three words past its own
; frame, into the vector table, and the screen stayed black.  The park
; writes the parent's registers below the parent's SP as the frame
; RMDOS's INT 21h would have left, and stamps the parent's PSP+2Eh with
; it (park_frames).  So for the stub, DX:AX becomes the return address
; in that frame, and term_common's own test then finds the parent
; waiting in its EXEC and resumes it there, as DOS would.
;
; CF if the stub is all there is: no frame at the parent's PSP, or one
; that returns to 0:0.  Home is the only way out of that which does not
; run into the vector table.  Any other terminate address: CF clear,
; DX:AX as they were.
term_kexec:
        push    cx
        push    si
        push    ds
        mov     cx,word ptr [h_stubs+2]
        jcxz    tk_theirs               ; no stubs: nothing to tell apart
        cmp     dx,cx
        jne     tk_theirs
        mov     cx,word ptr [h_stubs]
        add     cx,(22h - 20h) * RMS_STUBLEN
        cmp     ax,cx
        jne     tk_theirs
        mov     ds,bx
        lds     si,dword ptr ds:[2Eh]   ; the parent's frame, or 0:0
        mov     cx,ds
        or      cx,si
        jz      tk_none
        mov     cx,word ptr [si+F_IP]
        or      cx,word ptr [si+F_CS]
        jz      tk_none
        mov     ax,word ptr [si+F_IP]
        mov     dx,word ptr [si+F_CS]
tk_theirs:
        clc
        jmp     short tk_out
tk_none:
        stc
tk_out:
        pop     ds
        pop     si
        pop     cx
        ret

;--- proc_close - close every handle the current process holds -------
;
; THE LAST FIRST, AND 59h TOLD OF IT, as MS-DOS's DOS_ABORT closes each
; entry through $close (DOS4SRC dos\abort.asm): an entry that names
; nothing is a close that fails with 6, a file whose entry has gone says
; 2 (file_commit), and after a failure the locus is 1.  So 59h in the
; parent after any program says 6 at 07/04/01, or the code of the
; lowest-numbered handle that failed: MS-DOS 6.22, measured (LOC6.TXT
; C5).  This went first to last and noted no 6 until 2026-12-20, and
; 59h said the child's own last failure.
proc_close:
        pusha
        push    es
        mov     es,[rd_psp]
        call    jft_ptr                 ; -> ES:DI the table, CX its size
        xor     dx,dx                   ; DX = 1: a close failed
pc_loop:
        jcxz    pc_done
        dec     cx
        mov     bx,cx
        mov     al,es:[bx+di]
        cmp     al,0FFh
        je      pc_none
        push    bx
        push    cx
        push    di
        call    sft_release             ; CF: 2 noted (file_commit)
        pop     di
        pop     cx
        pop     bx
        jnc     pc_shut
        mov     dl,1
pc_shut:
IFDEF DBG_LPT
        ; Counted only until the first terminate has been recorded, so
        ; that the number belongs to the same process as the rest of
        ; the report.  On real DOS this is ZERO for a Windows task:
        ; Windows opens every file with mode 80h and DOS does not give
        ; a 55h child a no-inherit handle.
        cmp     word ptr [rdbg_tpsp],0
        jne     pc_nocount
        inc     word ptr [rdbg_tnclo]
pc_nocount:
ENDIF
        mov     byte ptr es:[bx+di],0FFh
        jmp     short pc_loop
pc_none:
        mov     word ptr [rd_lasterr],ERR_BADHANDLE
        mov     dl,1
        jmp     short pc_loop
pc_done:
        or      dl,dl
        jz      pc_out
        mov     byte ptr [rd_callerr],0 ; the locus is written: 1
        mov     es,[rd_lowseg]
        mov     byte ptr es:[RL_SDA + SD_LOCUS],1
pc_out:
        pop     es
        popa
        ret

;--- proc_free - free every arena block this process owns ------------
proc_free:
        pusha
        push    es
        mov     dx,[rd_psp]
        mov     bx,[h_mcbhead]
pf_walk:
        mov     es,bx
        mov     al,es:[RMCB_SIG]
        cmp     al,'M'
        je      pf_look
        cmp     al,'Z'
        jne     pf_done
pf_look:
        cmp     es:[RMCB_OWN],dx
        jne     pf_next
        mov     word ptr es:[RMCB_OWN],0
IFDEF DBG_LPT
        cmp     word ptr [rdbg_tpsp],0
        jne     pf_nocount
        inc     word ptr [rdbg_tnfre]
        cmp     word ptr [rdbg_tfseg],0
        jne     pf_nocount
        mov     word ptr [rdbg_tfseg],bx
        mov     ax,es:[RMCB_LEN]
        mov     word ptr [rdbg_tflen],ax
pf_nocount:
ENDIF

pf_next:
        cmp     byte ptr es:[RMCB_SIG],'Z'
        je      pf_done
        mov     ax,es:[RMCB_LEN]
        add     bx,ax
        inc     bx
        jmp     short pf_walk
pf_done:
        pop     es
        popa
        ret

;=====================================================================
; 4Dh - the code the last program ended with.
;
; AL = the code, AH = HOW it ended: 0 normal, 1 Ctrl-C, 2 critical
; error, 3 resident.  And it answers ONCE - a second call reports
; nothing, because DOS clears it, and a program that asks twice is
; asking about a program that has not run.
;=====================================================================
fn4D:
        mov     ax,[rd_exitcode]
        mov     [bp+F_AX],ax
        mov     word ptr [rd_exitcode],0
        jmp     i21_ok

IFDEF RMDOS_EDBG
;=====================================================================
; The EXEC trace.  Straight to the BIOS teletype, because on THIS side
; of the handover there is a screen again.
;
; Windows takes the display into 640x480 before it EXECs anything, and
; the only instrument that survives that is a bar painted into the
; framebuffer and read off a screenshot - one boot per reading, and
; four releases of evidence that reading it costs more than building
; it.  PARKEXEC.COM parks from a TEXT MODE prompt and then makes the
; same call Windows makes, so the same code can simply PRINT.  That is
; the whole reason PARKEXEC exists, and this is what it buys.
;
; rd_say is used rather than the console: the console is a thing this
; DOS provides to programs, and a program is exactly what is being
; loaded here.
;=====================================================================
ed_say:                                 ; SI -> ASCIZ in this segment
        push    ds
        push    cs
        pop     ds
        call    rd_say
        pop     ds
        ret

ed_hex:                                 ; AX in hex, four digits
        push    ax
        push    bx
        push    cx
        mov     cx,4
eh_one:
        rol     ax,4
        push    ax
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     eh_dig
        add     al,7
eh_dig:
        mov     ah,0Eh
        mov     bx,0007h
        int     10h
        pop     ax
        loop    eh_one
        pop     cx
        pop     bx
        pop     ax
        ret

;--- SI -> a key, AX = its value, and a space after it.  rd_say keeps
;--- both registers, so a run of these needs no reloading between them.
ed_kv:
        call    ed_say
        call    ed_hex
        push    si
        mov     si,OFFSET ed_msp
        call    ed_say
        pop     si
        ret

ed_nl:
        push    si
        mov     si,OFFSET ed_mnl
        call    ed_say
        pop     si
        ret

;--- ed_peek AND ed_v21 ARE KEPT WITH NO CALLERS, deliberately.  Each
;--- of them found one of this release's two hardest bugs and was then
;--- taken back out, because a probe left in every path is noise and a
;--- probe deleted is a probe that has to be rewritten from memory next
;--- time.  Drop a call to one wherever the next question is.
;
;--- AL = a label, then two words out of the loaded image: the first,
;--- and the one at the entry point.  "The loader ran to completion" is
;--- not "the program is in memory".
ed_peek:
        pusha
        push    ds
        push    es
        push    cs
        pop     ds
        mov     ah,0Eh
        mov     bx,0007h
        int     10h
        mov     es,[rd_execimg]
        mov     si,OFFSET ed_kim0
        xor     bx,bx
        mov     ax,es:[bx]
        call    ed_kv
        mov     si,OFFSET ed_kim1
        mov     bx,0390h
        mov     ax,es:[bx]
        call    ed_kv
        pop     es
        pop     ds
        popa
        ret

;--- AL = a label character, then the INT 21h vector out of the table.
;--- Sprinkled through fn4B because the vector is RIGHT when the
;--- parent calls and WRONG by the time the child does, and the only
;--- useful question left is which instruction between the two did it.
ed_v21:
        pusha
        push    ds
        push    es
        push    cs
        pop     ds
        mov     ah,0Eh
        mov     bx,0007h
        int     10h
        xor     ax,ax
        mov     es,ax
        mov     si,OFFSET ed_kv21
        mov     ax,es:[21h*4 + 2]
        call    ed_kv
        mov     si,OFFSET ed_kv21b
        mov     ax,es:[21h*4]
        call    ed_kv
        pop     es
        pop     ds
        popa
        ret

;--- what was asked for, including the NAME, which is the one thing a
;--- bar cannot say and the first thing worth knowing when a loader is
;--- entered more than once.
ed_entry:
        pusha
        push    ds
        mov     si,OFFSET ed_m4b
        call    ed_say
        movzx   ax,byte ptr [rd_execmode]
        call    ed_hex
        mov     si,OFFSET ed_msp
        call    ed_say
        mov     ds,[bp+F_DS]
        mov     si,[bp+F_DX]
        mov     cx,16
ee_ch:
        lodsb
        or      al,al
        jz      ee_end
        mov     ah,0Eh
        mov     bx,0007h
        int     10h
        loop    ee_ch
ee_end:
        push    cs
        pop     ds
        call    ed_nl
        pop     ds
        popa
        ret

;--- where it is about to jump, and the first four bytes that are
;--- there.  A loader that has finished and a loader that has finished
;--- CORRECTLY are different claims: v0.50 read 4D 5A at this address,
;--- which is 'MZ', and meant the jump was into the header it had just
;--- parsed.
ed_target:
        pusha
        push    es
        mov     si,OFFSET ed_kcs
        mov     ax,[rd_execcs]
        call    ed_kv
        mov     si,OFFSET ed_kip
        mov     ax,[rd_execip]
        call    ed_kv
        mov     si,OFFSET ed_kss
        mov     ax,[rd_execss]
        call    ed_kv
        mov     si,OFFSET ed_ksp
        mov     ax,[rd_execsp]
        call    ed_kv
        mov     es,[rd_execcs]
        mov     bx,[rd_execip]
        mov     si,OFFSET ed_kent
        mov     ax,es:[bx]
        call    ed_kv
        mov     si,OFFSET ed_kent2
        mov     ax,es:[bx+2]
        call    ed_kv
        ; ...and the vector the child's first DOS call will follow,
        ; read out of the table rather than out of what we believe.
        xor     ax,ax
        mov     es,ax
        mov     si,OFFSET ed_kv21
        mov     ax,es:[21h*4 + 2]
        call    ed_kv
        mov     si,OFFSET ed_kv21b
        mov     ax,es:[21h*4]
        call    ed_kv
        call    ed_nl
        pop     es
        popa
        ret

;--- every INT 21h once EXEC has jumped, which is the question a bar
;--- in a framebuffer could never answer: did the CHILD ever run?  A
;--- call arriving with the child's CS says yes and moves the fault
;--- into RMDOS; no call at all says the jump went nowhere.
ed_i21:
        cmp     byte ptr [ed_post],0
        je      ei_no
        cmp     byte ptr [ed_left],0
        je      ei_no
        dec     byte ptr [ed_left]
        pusha
        mov     si,OFFSET ed_kin
        movzx   ax,byte ptr [bp+F_AX+1]
        call    ed_kv
        mov     si,OFFSET ed_kcs
        mov     ax,[bp+F_CS]
        call    ed_kv
        mov     si,OFFSET ed_kip
        mov     ax,[bp+F_IP]
        call    ed_kv
        call    ed_nl
        popa
ei_no:
        ret

; ed_post and ed_left are declared in RMDOS.ASM, ahead of i21 -
; see the note there.  They are read from BOTH files and one of the
; two reads has to be a forward reference unless they live first.
ed_kin      db  'IN=',0
ed_m4b      db  '4B:',0
ed_msp      db  ' ',0
ed_mnl      db  13,10,0
ed_kopen    db  'OPEN=',0
ed_khdr     db  'HDR=',0
ed_mexe     db  'EXE ',0
ed_mcom     db  'COM ',0
ed_kpsp     db  'PSP=',0
ed_kimg     db  'IMG=',0
ed_kmax     db  'MAX=',0
ed_kcs      db  'CS=',0
ed_kip      db  'IP=',0
ed_kss      db  'SS=',0
ed_ksp      db  'SP=',0
ed_kent     db  'ENT=',0
ed_kent2    db  '/',0
ed_kim0     db  'IM0=',0
ed_kim1     db  'IM390=',0
ed_ksz     db  'SZ=',0
ed_kpos    db  'POS=',0
ed_kgot    db  'GOT=',0
ed_kv21     db  'V21=',0
ed_kv21b    db  ':',0
ed_kjmp     db  'JMP=',0
ed_kjmp2    db  ':',0
ed_mgo      db  'GO',13,10,0
ed_mback    db  'BACK',13,10,0
ed_mnomem   db  'NOMEM',13,10,0
ed_mbad     db  'BAD',13,10,0
ed_mnof     db  'NOFILE',13,10,0
ENDIF

;=====================================================================
; 4Bh - EXEC.  DS:DX -> the name, ES:BX -> the parameter block.
;
;   AL=00h  load and run it
;   AL=01h  load it and hand back the frame, without running it
;   AL=03h  load it as an overlay: at the segment the parameter block
;           names, the fixups given its factor; no block, no PSP
;
; WHY WINDOWS NEEDS THIS AT ALL: every DOS box it opens is
; COMMAND.COM, started through here, and every DOS application in one
; is started by that.  A DOS underneath Windows with no EXEC is a DOS
; that can run Windows and nothing else.
;=====================================================================
fn4B:
        mov     al,byte ptr [bp+F_AX]
        cmp     al,0
        je      f4B_go
        cmp     al,1
        je      f4B_go
        cmp     al,3
        je      f4B_go
        jmp     i21_unsup
f4B_go:
        mov     [rd_execmode],al
        mov     word ptr [ep_envnew],0          ; none made yet - see below
        mov     word ptr [rd_execpsp],0         ; nor a block for the program
IFDEF RMDOS_EDBG
        call    ed_entry
ENDIF
IFDEF RMDOS_MARK
        mov     al,1
        call    rd_vstage
        mov     al,[bp+F_AX]
        mov     [rd_execmode],al
ENDIF

        ; Open it first: a name that is not there costs nothing to
        ; discover and everything below assumes a handle.
        mov     ax,[bp+F_DS]
        mov     es,ax
        mov     si,[bp+F_DX]
        mov     ax,3D00h
        call    sub_open                ; -> BX = handle, CF on failure
        jc      f4B_nofile
        mov     [rd_exechnd],bx
IFDEF RMDOS_EDBG
        push    si
        mov     si,OFFSET ed_kopen
        mov     ax,bx
        call    ed_kv
        pop     si
ENDIF

        ; The header decides what kind of program it is.
        mov     ecx,1Ch                 ; ECX, NOT CX: file_io reads all
        mov     dx,OFFSET rd_exehdr     ; thirty-two bits of it
        push    cs
        pop     es
        call    sub_read
        jc      f4B_bad

IFDEF RMDOS_EDBG
        push    si
        mov     si,OFFSET ed_khdr
        mov     ax,word ptr [rd_exehdr]
        call    ed_kv
        pop     si
ENDIF
        ; THE ENVIRONMENT BEFORE THE PROGRAM'S BLOCK, which is the order
        ; MS-DOS makes them in (exec.asm: Exec_Check_Environ, then the
        ; allocation) and the order that matters.  A program whose
        ; header says MAXALLOC zero - KRNL386.EXE - is given the largest
        ; block there is, entire, with its image at the top; an
        ; environment made AFTER that has nowhere to go, and the kernel
        ; was handed none, found no path after the strings, and said
        ; "KERNEL: Unable to open KERNEL executable" - under WIN386,
        ; where the System VM's free memory was one block.  Standard
        ; mode had the memory in two pieces and never showed it.
        ; exec_psp gives the block to the child once there is one; the
        ; failures below give it back.  An overlay has neither.
        cmp     byte ptr [rd_execmode],3
        je      f4B_noenv
        call    ep_envmake
f4B_noenv:
        cmp     word ptr [rd_exehdr],5A4Dh      ; 'MZ'
        je      f4B_exe
        cmp     word ptr [rd_exehdr],4D5Ah      ; and the other spelling,
        je      f4B_exe                         ; which DOS also accepted
        jmp     f4B_com

;--- an .EXE -----------------------------------------------------------
f4B_exe:
IFDEF RMDOS_MARK
        push    ax
        mov     al,02h                  ; the .EXE branch
        call    rd_vstage
        pop     ax
ENDIF
        ; How big is the image?  WHOLE 512-BYTE PAGES, less the header,
        ; as MS-DOS counts it: the bytes-in-the-last-page word is not
        ; looked at (DOS4SRC EXEC.ASM, exec_res_len_para).  Measured
        ; under 6.22 (2026-12-20): a header counting 1,032 bytes in 3
        ; pages gets 1,504 bytes of image - in the block it needs, where
        ; a load-high image starts, and in what is read, the file's
        ; bytes past the count included.  Counting the last page's bytes
        ; let a MINALLOC up to 1Eh paragraphs too big load, and put a
        ; load-high image up to 1Eh paragraphs higher.  An overlay's .EXE
        ; is counted the same way (f4B_ovlexe).
        movzx   eax,word ptr [rd_exehdr+4]      ; pages
        shl     eax,9
        movzx   ecx,word ptr [rd_exehdr+8]      ; the header's own size
        shl     ecx,4
        sub     eax,ecx
        mov     dword ptr [rd_execsize],eax     ; the load image, in bytes
        mov     dword ptr [rd_exechdrsz],ecx

        add     eax,15
        shr     eax,4
        mov     dword ptr [rd_execparas],eax
        cmp     byte ptr [rd_execmode],3
        je      f4B_ovlexe              ; an overlay takes no block

        ; The PSP, the image, and what the header asks for beyond it.
        ;
        ; THERE ARE TWO NUMBERS IN AN .EXE HEADER AND THIS USED TO READ
        ; ONLY ONE.  MINALLOC is what the program cannot run without;
        ; MAXALLOC is what it would like, and a linker writes FFFF
        ; there to mean "all of it", which is what almost every .EXE
        ; says.  Asking for MINALLOC and stopping gave HELLOX.EXE 1.3K
        ; on a machine with half a megabyte free, and gave any program
        ; that sizes its heap from the block a heap of nothing.
        ;
        ; So: ask for MAXALLOC, and if that will not fit take the
        ; largest run there is - which mem_alloc has already measured
        ; and left in BX - provided it covers MINALLOC.  Only then is
        ; it out of memory.
        mov     ecx,eax
        add     ecx,10h                         ; the PSP itself
        mov     eax,ecx

        ; MAXALLOC ZERO MEANS LOAD HIGH, and it is not a corner case:
        ; KRNL386.EXE says 0/0 and so does every .EXE built to sit at
        ; the top of memory with its free space BELOW it.  DOS gives
        ; such a program the largest block there is, puts the PSP at
        ; the bottom of it and THE IMAGE AT THE TOP (exec.asm,
        ; Exec_Load_High) - so the program is handed a run of free
        ; paragraphs between its PSP and itself.  Loading it low
        ; instead leaves that run empty, and a program that sizes
        ; anything from it gets nothing.  Asking for FFFFh here takes
        ; the "largest run" path below, which is the block DOS would
        ; have chosen; f4B_got does the placing.
        movzx   ebx,word ptr [rd_exehdr+0Ch]    ; MAXALLOC - what it wants
        mov     byte ptr [rd_exechigh],0
        or      bx,bx
        jnz     f4B_maxed
        inc     byte ptr [rd_exechigh]
        mov     ebx,0FFFFh
f4B_maxed:
        add     eax,ebx
        cmp     eax,0FFFFh
        jbe     f4B_want
        mov     eax,0FFFFh                      ; a segment is all there is
f4B_want:
        movzx   ebx,word ptr [rd_exehdr+0Ah]    ; MINALLOC - what it needs
        add     ecx,ebx
        cmp     ecx,0FFFFh
        ja      f4B_nomem
        mov     bx,ax
        call    mem_alloc
        jnc     f4B_got
        cmp     bx,cx                           ; BX = the largest run
        jb      f4B_nomem
        call    mem_alloc
        jc      f4B_nomem
f4B_got:
        mov     [rd_execpsp],ax
        mov     bx,ax
        add     bx,10h
        mov     [rd_execimg],bx
        cmp     byte ptr [rd_exechigh],0
        je      f4B_placed
        push    es                              ; the top of the block, less
        mov     bx,ax                           ; the image, is where a
        dec     bx                              ; load-high image begins
        mov     es,bx
        mov     cx,es:[RMCB_LEN]
        pop     es
        add     cx,ax
        sub     cx,word ptr [rd_execparas]
        mov     [rd_execimg],cx
f4B_placed:
IFDEF RMDOS_EDBG
        push    si
        mov     si,OFFSET ed_mexe
        call    ed_say
        mov     si,OFFSET ed_kpsp
        mov     ax,[rd_execpsp]
        call    ed_kv
        mov     si,OFFSET ed_kimg
        mov     ax,[rd_execimg]
        call    ed_kv
        call    ed_nl
        pop     si
ENDIF
        mov     ax,[rd_execimg]         ; a program's fixups are given
        mov     [rd_execfix],ax         ; where it was put

f4B_read:
        ; Read the image in, in chunks that fit under 64K
        mov     eax,dword ptr [rd_exechdrsz]
        mov     bx,[rd_exechnd]
        call    sub_seek
        jc      f4B_bad
        mov     eax,dword ptr [rd_execsize]
        mov     dword ptr [rd_execleft],eax
        mov     ax,[rd_execimg]
        mov     [rd_execseg],ax
f4B_rdloop:
        cmp     dword ptr [rd_execleft],0
        je      f4B_loaded
        mov     ecx,dword ptr [rd_execleft]
        cmp     ecx,8000h
        jbe     f4B_chunk
        mov     ecx,8000h
f4B_chunk:
        mov     es,[rd_execseg]
        xor     dx,dx
        mov     bx,[rd_exechnd]
        call    sub_read
        jc      f4B_bad
IFDEF RMDOS_EDBG
        push    ecx
        push    si
        mov     si,OFFSET ed_ksz
        mov     ax,word ptr [ed_sz]
        call    ed_kv
        mov     si,OFFSET ed_kpos
        mov     ax,word ptr [ed_pos]
        call    ed_kv
        mov     si,OFFSET ed_kgot
        mov     ax,cx
        call    ed_kv
        pop     si
        pop     ecx
ENDIF
        ; WHAT CAME BACK, not what was asked for.  This used to push
        ; the request across the call and subtract that - so a short
        ; read counted as a whole one and the loop finished early with
        ; nothing to say about it.  A read that moves nothing at all
        ; ends the load rather than going round again for ever.
        or      ecx,ecx
        jz      f4B_loaded
        sub     dword ptr [rd_execleft],ecx
        shr     ecx,4
        mov     ax,[rd_execseg]
        add     ax,cx
        mov     [rd_execseg],ax
        jmp     short f4B_rdloop
f4B_loaded:

        ; Relocations.  Each is a far pointer into the image whose
        ; segment word gets the load address added to it - which is the
        ; whole of what makes an .EXE different from a .COM.  An
        ; overlay's are found where it was loaded and given the factor
        ; its caller named, which need not be the same number (measured
        ; under MS-DOS 6.22: loaded at 0730h with factor 2000h, a word
        ; of 1111h became 3111h).
        movzx   ecx,word ptr [rd_exehdr+6]      ; how many
        or      ecx,ecx
        jz      f4B_noreloc
        movzx   eax,word ptr [rd_exehdr+18h]    ; where the table is
        mov     bx,[rd_exechnd]
        call    sub_seek
        jc      f4B_bad
f4B_relloop:
        or      ecx,ecx
        jz      f4B_noreloc
        push    ecx
        mov     bx,[rd_exechnd]
        mov     ecx,4                   ; ECX - see the header read above
        mov     dx,OFFSET rd_relbuf
        push    cs
        pop     es
        call    sub_read
        pop     ecx
        jc      f4B_bad
        push    ecx
        mov     ax,word ptr [rd_relbuf+2]        ; the segment part
        add     ax,[rd_execimg]
        mov     es,ax
        mov     bx,word ptr [rd_relbuf]
        mov     ax,es:[bx]
        add     ax,[rd_execfix]
        mov     es:[bx],ax
        pop     ecx
        dec     ecx
        jmp     short f4B_relloop
f4B_noreloc:

        mov     ax,word ptr [rd_exehdr+0Eh]      ; the initial SS, relocated
        add     ax,[rd_execimg]
        mov     [rd_execss],ax
        mov     ax,word ptr [rd_exehdr+10h]
        mov     [rd_execsp],ax
        mov     ax,word ptr [rd_exehdr+16h]      ; and CS:IP
        add     ax,[rd_execimg]
        mov     [rd_execcs],ax
        mov     ax,word ptr [rd_exehdr+14h]
        mov     [rd_execip],ax
        jmp     f4B_start

;--- an overlay: no block, no PSP, no environment - the caller's memory,
;--- at the segment its parameter block names.  This used to take the
;--- program's way: the largest block allocated and kept, the image read
;--- into that, its fixups given that block's segment, and the caller's
;--- memory never touched (2026-12-20).  An .EXE's is read and fixed up
;--- as a program's is; a .COM's is the whole file, and MS-DOS 6.22
;--- answers 8 for one of 65,535 bytes or more (measured: 65,520 and
;--- 65,534 load; 65,535, 65,536 and 70,000 are 8) - AFTER it has read
;--- the first 65,535 bytes in, and so does this (f4B_cread).
f4B_ovlexe:
        call    ep_ovlblk               ; -> rd_execimg, rd_execfix
        jc      f4B_deny
        jmp     f4B_read
f4B_ovlcom:
        mov     bx,[rd_exechnd]
        call    sft_get                 ; -> SI, the file's entry
        jc      f4B_bad
        mov     ecx,dword ptr [si+SFT_SIZE]
        cmp     ecx,0FFFFh
        jb      f4B_ovlfit
        mov     ecx,0FFFFh              ; 65,535 read, then 8
f4B_ovlfit:
        mov     dword ptr [rd_execsize],ecx
        call    ep_ovlblk
        jc      f4B_deny
        jmp     f4B_cread

;--- a .COM, which is everything that is not an .EXE -----------------
f4B_com:
IFDEF RMDOS_MARK
        push    ax
        mov     al,4
        call    rd_vstage
        pop     ax
ENDIF
        cmp     byte ptr [rd_execmode],3
        je      f4B_ovlcom

        ; THE FILE HAS TO FIT THE BLOCK, AND THE STACK HAS TO BE IN IT.
        ; This took the largest block whatever its size, read up to
        ; FF00h bytes into it and started the program at SP = FFFEh: with
        ; less than 64K free in one piece the stack was outside the
        ; block, and a file bigger than the block was read over the
        ; header after it (2026-12-20).  MS-DOS 6.22, measured the same
        ; day, gives a .COM the largest block if the file is smaller
        ; than FF00h and smaller than the block less the PSP and 256
        ; bytes of stack - a block of 64K or more takes any file under
        ; FF00h - and otherwise answers 8 and loads nothing.  So the
        ; paragraphs needed are the file's whole ones and 21h, 1000h at
        ; most.
        mov     bx,0FFFFh
        call    mem_alloc               ; ask for the impossible to learn
        mov     ax,bx                   ; how much there is
        mov     bx,[rd_exechnd]
        call    sft_get                 ; -> SI, the file's entry
        jc      f4B_bad
        mov     ecx,dword ptr [si+SFT_SIZE]
        cmp     ecx,0FF00h
        jae     f4B_nomem
        mov     dword ptr [rd_execsize],ecx     ; what is read, below
        shr     ecx,4
        add     cx,21h
        cmp     cx,1000h
        jbe     f4B_cneed
        mov     cx,1000h
f4B_cneed:
        cmp     ax,cx
        jb      f4B_nomem
        mov     bx,ax
        call    mem_alloc
        jc      f4B_nomem
        mov     [rd_execpsp],ax
        mov     bx,ax
        add     bx,10h
        mov     [rd_execimg],bx
IFDEF RMDOS_EDBG
        push    si
        mov     si,OFFSET ed_mcom
        call    ed_say
        mov     si,OFFSET ed_kpsp
        mov     ax,[rd_execpsp]
        call    ed_kv
        mov     si,OFFSET ed_kimg
        mov     ax,[rd_execimg]
        call    ed_kv
        call    ed_nl
        pop     si
ENDIF

f4B_cread:
        xor     eax,eax
        mov     bx,[rd_exechnd]
        call    sub_seek
        jc      f4B_bad
        ; AND THE SECOND HALF OF THE SAME ACCIDENT.  A .COM is loaded
        ; at PSP:0100, which is execimg:0000 - execimg IS the PSP plus
        ; ten paragraphs, so the two spellings are the same address.
        ; This said execimg:0100, which is 256 bytes too high, and it
        ; worked for five releases because sft_get was zeroing the
        ; offset before the read ever saw it.  Two bugs that cancelled,
        ; on the only branch anything ever took: fixing sft_get on its
        ; own would have broken every .COM in the machine.
        mov     es,[rd_execimg]
        xor     dx,dx
        mov     ecx,dword ptr [rd_execsize]     ; ECX - see the header read
        call    sub_read                        ; above
        jc      f4B_bad
        cmp     byte ptr [rd_execmode],3
        jne     f4B_cstack                      ; an overlay has no stack,
        cmp     word ptr [rd_execsize],0FFFFh   ; and a longer file than
        je      f4B_nomem                       ; was read is 8 (f4B_ovlcom)
        jmp     f4B_start
f4B_cstack:

        mov     ax,[rd_execpsp]
        mov     [rd_execcs],ax
        mov     [rd_execss],ax
        mov     word ptr [rd_execip],100h
        ; SP at the top of the block, or of the segment when the block is
        ; bigger, and a zero word there, so that a RET at the end lands
        ; on the PSP's INT 20h - as 6.22 starts a .COM.
        dec     ax
        mov     es,ax
        movzx   eax,word ptr es:[RMCB_LEN]
        shl     eax,4
        cmp     eax,10000h
        jbe     f4B_ctop
        mov     eax,10000h
f4B_ctop:
        sub     eax,2
        mov     [rd_execsp],ax
        mov     es,[rd_execpsp]
        mov     bx,ax
        mov     word ptr es:[bx],0

f4B_start:
IFDEF RMDOS_MARK
        push    ax
        mov     al,5
        call    rd_vstage
        pop     ax
ENDIF
        mov     bx,[rd_exechnd]
        call    sub_close

        cmp     byte ptr [rd_execmode],3
        je      f4B_overlay

        call    exec_psp                ; build it and copy the tail over
        jc      f4B_nomem

        ; The child is the current process now, and its PSP:80h is the
        ; DTA - for AL=1 as well, which hands the child to a debugger
        ; that asks 62h for it (DOS4SRC dos\exec.asm, exec_set_return,
        ; before the exec_func_no_execute test; 6.22 measured, RM66.TXT
        ; R5.1).  This was f4B_run's until 2026-12-24, and AL=1 left the
        ; caller's current: 6.22's DEBUG in a box printed nothing.
        mov     ax,[rd_execpsp]
        mov     [rd_psp],ax
        mov     [rd_dtaseg],ax
        mov     word ptr [rd_dtaoff],80h

        cmp     byte ptr [rd_execmode],1
        jne     f4B_run

        ; AL=1: hand the frame back and run nothing.  The caller wanted
        ; to load a program and start it itself, which is what a
        ; debugger does.  The block is the environment (0), the tail
        ; (2), FCB 1 (6) and FCB 2 (0Ah), then SP 0Eh, SS 10h, IP 12h
        ; and CS 14h (DOS4SRC dos\exec.asm, exec1_SP to exec1_CS; MS-DOS
        ; 6.22 measured, RM66.TXT R5.1).  The SP given is one word
        ; lower, and that word is the AX the child starts with, which
        ; the debugger pops (DOS4SRC "'push' default AX"; this DOS
        ; starts every child with AX 0, f4B_run).  Until 2026-12-24 the
        ; four were written two bytes low, from 0Ch, and without the
        ; word: FCB 2's segment was lost, 6.22's DEBUG in a box started
        ; its program at 0000:xxxx (KC61.TXT, round 7), and with the
        ; offsets right SP was two bytes high: a .COM's closing RET,
        ; run with DEBUG's G, hung the box.
        mov     es,[bp+F_ES]
        mov     di,[bp+F_BX]
        sub     word ptr [rd_execsp],2
        add     di,0Eh
        mov     si,OFFSET rd_execsp     ; SP, SS, IP, CS: RMMEM's order too
        movsw
        movsw
        movsw
        movsw
        les     di,dword ptr es:[di-8]  ; the SS:SP just given
        xor     ax,ax
        stosw
        jmp     i21_ok

f4B_overlay:
        ; No PSP, no new process: the image was read straight into the
        ; segment the caller named, and that is the whole call.  AX
        ; comes back 0, as MS-DOS 6.22 gives it (measured).
        mov     word ptr [bp+F_AX],0
        jmp     i21_ok

;---------------------------------------------------------------------
; And run it.  THE PARENT'S WHOLE WORLD IS SAVED HERE, because the
; child will change all of it and DOS promises to put it back: the
; PSP, the stack, and vectors 22h, 23h and 24h.
;---------------------------------------------------------------------
f4B_run:
        cli
IFDEF RMDOS_MARK
        push    ax
        mov     al,6
        call    rd_vstage
        pop     ax
ENDIF
        ; NOTHING IS SAVED HERE ANY MORE.  This used to copy the
        ; parent's PSP, stack and return address into five words of
        ; RMDOS, and vec_save took vectors 22h, 23h and 24h into three
        ; more.  All eight are in the child's PSP now - put there by
        ; exec_psp, which is where DOS puts them - so a process that
        ; nobody EXECed still knows where to go, and two children that
        ; end out of order do not overwrite each other's way home.
        ; The child's PSP and DTA were made current before the AL=1 test.

        ; DOS IS NOT BUSY ANY MORE, AND HAS TO SAY SO.
        ;
        ; This 4Bh will never reach i21_out - the whole point of it is
        ; that control leaves through the far jump below and comes
        ; back, if it ever does, through the terminate address in the
        ; child's PSP, on a different stack.  So
        ; the two counters i21 raised on the way in are raised for
        ; ever unless they are put down here, and one of them is the
        ; InDOS flag: the byte every well-behaved program in the world
        ; watches to find out whether it may talk to DOS.
        ;
        ; A child started with InDOS stuck at 1 sees a DOS that is
        ; permanently mid-call.  Windows is exactly such a program -
        ; v0.44 built the swappable data area so that it could FIND
        ; this byte - and what it does about it is wait, quietly,
        ; making no DOS calls at all, which is indistinguishable from
        ; a crash from outside and is not one.
        ;
        ; The stack depth goes with it: the internal stack this call
        ; borrowed is about to be abandoned along with everything else.
        mov     byte ptr [rd_indos],0
        mov     byte ptr [rd_stkdep],0
        call    sft_pub                 ; the pool, as i21_out (RMSHARE.INC)
        call    sda_sync                ; the child is the process now -
                                        ; this leaves without i21_out
        call    crit_out                ; ...so what i21_out would have
        call    stk_free                ; done is done here
IFDEF RMDOS_EDBG
        call    ed_target
        push    si
        mov     si,OFFSET ed_mgo
        call    ed_say
        pop     si
        mov     byte ptr [ed_post],1    ; from here on, log what arrives
        mov     byte ptr [ed_left],8    ; ...with a fresh allowance
ENDIF
        mov     ax,[rd_execss]
        mov     bx,[rd_execsp]
        mov     ss,ax
        mov     sp,bx
        ; AN INDIRECT JUMP, NOT A PATCHED ONE.  This used to build the
        ; far jump below by writing its operands into the instruction
        ; itself, eight instructions before executing it - and this is
        ; a DOS living in the HMA, being run by a recompiling emulator
        ; on a processor with a prefetch queue.  Code that modifies the
        ; instruction about to be fetched is the one case where all
        ; three of those get to disagree, and it costs nothing to not
        ; ask: the address goes in a variable and the jump reads it.
        mov     ax,[rd_execip]
        mov     word ptr [rd_execjmp],ax
        mov     ax,[rd_execcs]
        mov     word ptr [rd_execjmp + 2],ax
        mov     ax,[rd_execpsp]
        mov     ds,ax
        mov     es,ax
IFDEF RMDOS_MARK
        push    ax
        mov     al,7                    ; loaded, relocated, PSP built,
        call    rd_vstage               ; segments set: the next instruction
        pop     ax                      ; is the child's own
ENDIF
IFDEF RMDOS_EDBG
        ; THE LAST THING BEFORE THE JUMP, AND IT READS THE JUMP BACK.
        ; Everything above is a report about what was intended; this is
        ; the instruction itself, out of the code that is about to run
        ; it - and RMDOS is in the HMA, so the patch that put it there
        ; was a write above the megabyte and is worth confirming.
        push    ds
        push    cs
        pop     ds
        push    si
        mov     si,OFFSET ed_kjmp
        mov     ax,word ptr [rd_execjmp]
        call    ed_kv
        mov     si,OFFSET ed_kjmp2
        mov     ax,word ptr [rd_execjmp + 2]
        call    ed_kv
        call    ed_nl
        pop     si
        pop     ds
        mov     ax,[rd_execpsp]         ; and put back what the trace used
        mov     ds,ax
        mov     es,ax
ENDIF
        xor     ax,ax
        sti
        jmp     dword ptr cs:[rd_execjmp]

; The child ends through term_common, which reads the terminate
; address out of the child's own PSP - and exec_psp put the parent's
; own CS:IP there, so the parent resumes at the instruction after its
; INT 21h with no help from RMDOS at all.  f4B_back, the trampoline
; that used to stand here and fix up the frame, is gone with the five
; global words it depended on.

; THE OPEN'S OWN ANSWER, as MS-DOS's EXEC gives it (OPENCR2, NOTES
; 2026-12-01): a directory on the way that is not there 3, a directory
; or the root 5, a name that ends in "\" 3, no such file 2.  This said
; 2 for all of them.  sub_open's AX is still the reason here.
f4B_nofile:
IFDEF RMDOS_EDBG
        push    ax
        mov     si,OFFSET ed_mnof
        call    ed_say
        pop     ax
ENDIF
        jmp     i21_fail
f4B_nomem:
IFDEF RMDOS_EDBG
        mov     si,OFFSET ed_mnomem
        call    ed_say
ENDIF
        call    ep_failfree
        mov     bx,[rd_exechnd]
        call    sub_close
        jmp     i21_enomem
f4B_bad:
IFDEF RMDOS_EDBG
        mov     si,OFFSET ed_mbad
        call    ed_say
ENDIF
        call    ep_failfree
        mov     bx,[rd_exechnd]
        call    sub_close
        mov     ax,ERR_EXEFMT
        jmp     i21_fail
f4B_deny:                               ; an overlay under the arena:
        mov     bx,[rd_exechnd]         ; nothing allocated, nothing read
        call    sub_close
        jmp     i21_eaccess

;---------------------------------------------------------------------
; exec_psp - build the child's PSP from the parameter block at ES:BX
;            as the caller gave it.  CF on failure.
;---------------------------------------------------------------------
exec_psp:
        pusha
        push    es
        push    ds

        mov     es,[rd_execpsp]
        xor     di,di
        cld
        mov     ax,20CDh                        ; INT 20h, and zeros
        stosw                                   ; to 7Fh
        mov     cx,7Eh
        xor     al,al
        rep     stosb

        mov     ax,[rd_execpsp]
        mov     bx,ax
        dec     bx
        push    es
        mov     es,bx

        ; THE BLOCK CHANGES HANDS HERE, and this is the line that makes
        ; a child's memory the CHILD's.  fn4B allocates it before there
        ; is a PSP to own it, so mem_alloc stamped it with the parent's
        ; - and a block owned by the parent is a block the child's own
        ; termination will not free.  One EXEC and the arena was empty
        ; for good; the second EXEC in the same program failed for want
        ; of memory the first one had already finished with.
        mov     cx,[rd_execpsp]
        mov     es:[RMCB_OWN],cx

        mov     cx,es:[RMCB_LEN]
        pop     es
        add     ax,cx                           ; the paragraph after it,
        mov     es:[2],ax                       ; and NOT one more: the data
IFDEF DBG_LPT
        mov     word ptr cs:[rdbg_ctop],ax      ; what the child is told it owns
        push    ax
        mov     ax,[rd_execpsp]
        mov     word ptr cs:[rdbg_cpsp],ax
        pop     ax
ENDIF
                                                ; runs from the header's own
                                                ; paragraph plus one, so the
                                                ; end is base + length
        mov     byte ptr es:[5],9Ah             ; a far call to the
        mov     word ptr es:[6],0FEF0h          ; dispatcher, as DOS left it
        mov     word ptr es:[8],0F01Dh

        mov     ax,[rd_psp]                     ; the parent
        mov     es:[16h],ax

        ; Every handle is closed to start with, then the parent's are
        ; inherited - which is what makes redirection work across an
        ; EXEC and is the whole reason a JFT is a table of indexes
        ; rather than of open files.
        mov     cx,JFT_COUNT
        mov     di,18h
        mov     al,0FFh
        rep     stosb
        ; 32h the table's length, 34h its address, and FFFF:FFFF at 38h
        ; and INT 21h and RETF at 50h, as 6.22's EXEC has them (SETMEM;
        ; measured in 6.22's WfW box, K61.TXT 4).  38h and 50h were
        ; zeros until 2026-12-23 (AFTER-REVIEW item 61 N22).
        mov     di,32h
        mov     ax,JFT_COUNT
        stosw
        mov     al,18h                          ; AH is 0
.ERRNZ  JFT_COUNT GT 0FFh, <exec_psp: JFT_COUNT leaves AH nonzero for 34h>
        stosw
        mov     ax,[rd_execpsp]
        stosw
        mov     ax,0FFFFh
        stosw
        stosw
        mov     dword ptr es:[50h],0CB21CDh

        ; THE VERSION 30h WILL TELL IT: SETVER's entry for the file the
        ; caller's DS:DX names, its "*" entry, or 6.22 - see
        ; sv_ver below.
        push    ds
        mov     si,[bp+F_DX]
        mov     ds,[bp+F_DS]
        call    sv_ver
        pop     ds
        mov     word ptr es:[40h],ax

        ; AND WHERE THE CHILD GOES WHEN IT ENDS.  SETMEM puts the three
        ; vectors into the PSP; EXEC then overwrites the first of them
        ; with the address the parent is to be resumed at, and puts the
        ; same address in vector 22h.  DOS does both - exec.asm pops
        ; the caller's CS:IP into PDB_Exit and into ADDR_INT_TERMINATE
        ; four instructions apart - and it is what makes a nested EXEC
        ; return to the right place instead of to the outermost one.
        call    psp_stamp
        mov     ax,[bp+F_IP]            ; the instruction after the
        mov     word ptr es:[0Ah],ax    ; parent's own INT 21h
        mov     ax,[bp+F_CS]
        mov     word ptr es:[0Ch],ax
        push    ds
        xor     ax,ax
        mov     ds,ax
        mov     ax,[bp+F_IP]
        mov     word ptr ds:[22h*4],ax
        mov     ax,[bp+F_CS]
        mov     word ptr ds:[22h*4 + 2],ax
        pop     ds

        ; THE PARENT THROUGH FS, NOT THROUGH DS.  This walked the
        ; parent's table with DS pointing at the parent's PSP - and
        ; then called sft_addref, which reaches RMDOS's own handle
        ; table through DS.  So the reference count it incremented was
        ; a word in the PARENT's memory, and the count that should
        ; have gone up did not: five inherited handles, none of them
        ; actually held.  The 386 has two more segment registers than
        ; the code that has to be compatible with them; this is what
        ; they are for.
        ; ...and the parent's table is wherever 67h left it, which is
        ; not necessarily its PSP.  The child's always starts in its
        ; own PSP: a fresh process gets the twenty DOS builds, and asks
        ; for more itself if it wants them.
        push    es
        push    di
        mov     es,[rd_psp]
        call    jft_ptr                 ; -> ES:DI the parent's table
        mov     si,di
        mov     ax,es
        pop     di
        pop     es
        mov     fs,ax
        ; ALL TWENTY, NOT THE FIRST FIVE (2026-12-13).  Only the
        ; standard handles used to travel, so a child handed a file its
        ; parent had opened - handle 5 and up - was told 6, invalid
        ; handle, where DOS's EXEC gives it the file: CreateCopy, in
        ; $CREATE_PROCESS_DATA_BLOCK, dups every one of the twenty that
        ; is open and not marked no-inherit (DOS4SRC dos\misc.asm).
        ; jft_inherit is that check, the one 55h makes.
        cmp     cx,JFT_COUNT
        jbe     ep_few
        mov     cx,JFT_COUNT            ; only the first twenty travel
ep_few:
        mov     di,18h
        jcxz    ep_copied
ep_inherit:
        mov     al,fs:[si]
        mov     es:[di],al
        inc     si
        inc     di
        loop    ep_inherit
ep_copied:
        call    jft_inherit

        ; The environment and the command tail, out of the parameter
        ; block the caller passed.
        mov     es,[bp+F_ES]
        mov     bx,[bp+F_BX]

        ; The environment was made before the program's block - see
        ; ep_envmake, from fn4B - under the parent's name; it is the
        ; child's from here.
        mov     ax,[ep_envnew]
        or      ax,ax
        jz      ep_envowned
        push    es
        push    ax
        dec     ax
        mov     es,ax
        mov     ax,[rd_execpsp]
        mov     es:[RMCB_OWN],ax
        pop     ax
        pop     es
ep_envowned:
IFDEF DBG_LPT
        call    rdbg_env                ; what the child is handed, verbatim
ENDIF
IFDEF RMDOS_E9
        call    e9_env                  ; ...and on port E9h: the block, and
ENDIF                                   ; the path after its strings
        push    ax
        mov     ax,es:[bx+4]
        mov     dx,es:[bx+2]
        mov     word ptr [ep_tail],dx
        mov     word ptr [ep_tail+2],ax
        mov     dx,es:[bx+6]            ; and the two FCBs the caller
        mov     word ptr [ep_fcb1],dx   ; parsed for it
        mov     dx,es:[bx+8]
        mov     word ptr [ep_fcb1+2],dx
        mov     dx,es:[bx+0Ah]
        mov     word ptr [ep_fcb2],dx
        mov     dx,es:[bx+0Ch]
        mov     word ptr [ep_fcb2+2],dx
        pop     ax

        push    es
        mov     es,[rd_execpsp]
        mov     es:[2Ch],ax                     ; the environment
        pop     es

        ; The command tail, all 128 bytes of it, to PSP:80h.
        ;
        ; EVERY ARGUMENT IS FETCHED BEFORE THE LDS, and that is the
        ; whole of this routine's history.  It used to load DS:SI from
        ; ep_tail and THEN read [rd_execpsp] for the destination - but
        ; rd_execpsp is a variable in RMDOS's segment and DS was no
        ; longer RMDOS's segment, so the destination was whatever
        ; happened to lie at that offset in the CALLER's.  It lay at
        ; zero, so a hundred and twenty-eight bytes of command tail
        ; went to 0000:0080, which is the INTERRUPT VECTOR TABLE from
        ; INT 20h to INT 3Fh.  INT 21h's vector became bytes 4 to 7 of
        ; the tail, and the child - already loaded, already jumped to,
        ; already running - died on its first DOS call, with the
        ; loader having reported success.
        ;
        ; LDS IS AN ASSIGNMENT TO DS.  Nothing after it may name a
        ; variable of ours until DS is ours again.
        push    ds
        mov     ax,[rd_execpsp]         ; while DS is still this segment
        mov     es,ax
        mov     di,80h
        mov     cx,80h
        lds     si,dword ptr [ep_tail]  ; ...and only now let go of it
        cld
        rep     movsb
        pop     ds

        ; THE TWO FCBs, to 5Ch and 6Ch, as MS-DOS's EXEC copies them
        ; (DOS4SRC dos/exec.asm): the drive, the name and the
        ; extension, twelve bytes of each, and four zeros behind each
        ; for the extent and record size.  COMMAND.COM parses the first
        ; two arguments into them with 29h, and programs from DOS 1 on
        ; read their arguments there.  Until 2026-11-19 neither was
        ; copied, and every program a DOS box started under Windows
        ; found two blank FCBs.  The same rule as the tail: both
        ; pointers are ours, read before each LDS.
        push    ds
        mov     di,5Ch
        lds     si,dword ptr cs:[ep_fcb1]
        mov     cx,12
        rep     movsb
        xor     ax,ax
        stosw
        stosw
        lds     si,dword ptr cs:[ep_fcb2]
        mov     cx,12
        rep     movsb
        stosw
        stosw
        pop     ds

        pop     ds
        pop     es
        popa
        clc
        ret


;=====================================================================
; ep_envcopy - the child's environment, which is a COPY with the
;              child's own path on the end of it.
;
; AX = the block to copy from, 0 for none.  AX = the child's block, or
; 0.  Everything else preserved.
;
; THIS IS WHAT STOPPED WINDOWS, and it is worth saying exactly how.  A
; DOS environment is the strings back to back, an empty string to end
; them, and then - since DOS 3.0 - the word 0001h and the FULL PATH OF
; THE PROGRAM ITSELF.  That tail is not decoration and it is not for
; the C runtime's benefit alone: KRNL386 walks past the strings, reads
; the count and OPENS THE PATH IT FINDS THERE, because that is how the
; Windows kernel finds its own file to load its own segments from.
;
; RMDOS used to hand the child whatever segment the caller put in the
; parameter block and nothing at all when that was zero - and zero is
; what the extender passes, because zero is how a program says "give
; it a copy of mine".  So the kernel was handed no environment, found
; no path, printed "KERNEL: Unable to open KERNEL executable" and
; exited, and NO OPEN EVER REACHED THIS DOS to say what it had wanted.
; A trace of DOS calls cannot show a call that was never made; what
; showed it was recording the environment itself, at the moment the
; child was handed it.
;
; MSDOS 6's EXEC is the specification here and it is followed to the
; letter (exec.asm, Exec_Check_Environ): the parameter block first,
; the caller's PDB_environ if that is zero, nothing if that is zero
; too - and then always a fresh block of
;
;       (length + 0Fh + 2 + name length) >> 4
;
; paragraphs, the strings copied, the word 0001h, the name.  DOS makes
; a copy even when it was given a block outright, which is why SET in
; a child never reaches its parent.
;
; The block is stamped with the parent's PSP here - there is no child
; yet, since v0.63 makes the environment before the program's block -
; and exec_psp gives it to the child, for the same reason the image is
; given: a block owned by the parent is a block the child's termination
; will not free.
;
; ep_envmake is fn4B's way in: the segment out of the parameter block,
; or the caller's own when that is zero.  ep_failfree is for the EXEC
; that fails after the environment exists.
;=====================================================================
ep_envmake:
        push    ax
        push    bx
        push    es
        mov     es,[bp+F_ES]
        mov     bx,[bp+F_BX]
        mov     ax,es:[bx]                      ; the environment segment
        or      ax,ax
        jnz     epm_have
        mov     es,[rd_psp]                     ; 0 means the CALLER'S OWN,
        mov     ax,es:[2Ch]                     ; which is what DOS uses
epm_have:
        call    ep_envcopy                      ; -> AX and [ep_envnew]
        pop     es
        pop     bx
        pop     ax
        ret

;--- ep_failfree - for the ways out of fn4B that fail: the program's
;--- block and the environment made for it, whichever fn4B took, given
;--- back.  The block used to be left to the parent until the parent
;--- ended.
ep_failfree:
        push    si
        mov     si,OFFSET rd_execpsp
        call    epf_one
        mov     si,OFFSET ep_envnew
        call    epf_one
        pop     si
        ret

;--- ep_ovlblk - AL=3's parameter block, ES:BX in the frame: the segment
;--- to load at into rd_execimg, the factor for the fixups into
;--- rd_execfix.  CF if the segment is under the arena's first header -
;--- the vectors, DOS's data and what the kernel left there, nobody's to
;--- load into; VDM.INC's vov_where refuses the same in a DOS box.  6.22
;--- loads there (measured 2026-12-20); this is 5 (vov_where's note).
;--- AX is used.
EP_OVLSEG       EQU     00h             ; OVL_SEG (INC\PMDOS.INC)
EP_OVLRELOC     EQU     02h             ; OVL_RELOC
ep_ovlblk:
        push    es
        push    bx
        mov     es,[bp+F_ES]
        mov     bx,[bp+F_BX]
        mov     ax,es:[bx+EP_OVLRELOC]
        mov     [rd_execfix],ax
        mov     ax,es:[bx+EP_OVLSEG]
        mov     [rd_execimg],ax
        pop     bx
        pop     es
        cmp     ax,[h_mcbhead]          ; CF: below it
        ret

;--- epf_one - SI -> a word that holds a block's segment, 0 for none:
;--- the block freed and the word cleared.
epf_one:
        push    ax
        push    es
        mov     ax,[si]
        or      ax,ax
        jz      epf_none
        dec     ax
        mov     es,ax
        mov     word ptr es:[RMCB_OWN],0        ; free again
        mov     word ptr [si],0
epf_none:
        pop     es
        pop     ax
        ret

ep_envcopy:
        or      ax,ax
        jz      ec_out
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    ds
        push    es
        mov     [ep_envsrc],ax

;--- how long are the strings, the empty one that ends them included?
;--- Up to the first two zeros in a row, and those two, as exec.asm
;--- (Exec_Check_Environ) counts: a block with no strings is 00 00, and
;--- a C start-up looks for that pair before the word.  Measured in
;--- 6.22's WfW box (K61.TXT 8).  Until 2026-12-23 one zero there, the
;--- first, and a program looking for its name read past the block.
        mov     es,ax
        xor     di,di
        xor     cx,cx
ec_scan:
        cmp     word ptr es:[di],0
        je      ec_sized
        inc     di
        inc     cx
        cmp     cx,8000h                        ; a runaway block is not a
        jb      ec_scan                         ; block
        jmp     short ec_fail
ec_sized:
        inc     cx                              ; the pair
        inc     cx
        mov     [ep_envlen],cx

;--- and how long is the name the child is being started by?
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
        xor     dx,dx
ec_nlen:
        cmp     byte ptr es:[di],0
        je      ec_named
        inc     di
        inc     dx
        cmp     dx,80h
        jb      ec_nlen
        jmp     short ec_fail
ec_named:
        inc     dx                              ; its own terminator
        mov     [ep_envnam],dx

;--- room for the two of them and the word between
        mov     bx,cx
        add     bx,dx
        add     bx,2
        add     bx,15
        shr     bx,4
        call    mem_alloc
        jc      ec_fail
        mov     [ep_envnew],ax

        mov     bx,ax                           ; the parent's, until
        dec     bx                              ; exec_psp hands it on
        mov     es,bx
        mov     bx,[rd_psp]
        mov     es:[RMCB_OWN],bx

;--- the strings, the count, the path
        mov     es,ax
        xor     di,di
        mov     ds,[ep_envsrc]                  ; read while DS is still ours
        xor     si,si
        mov     cx,word ptr cs:[ep_envlen]
        cld
        rep     movsb
        mov     ax,1                            ; how many things follow
        stosw
        mov     ds,[bp+F_DS]                    ; the frame is on SS
        mov     si,[bp+F_DX]
        mov     cx,word ptr cs:[ep_envnam]
        rep     movsb
        push    cs
        pop     ds
        mov     ax,[ep_envnew]
        jmp     short ec_done
ec_fail:
        push    cs
        pop     ds
        xor     ax,ax
ec_done:
        pop     es
        pop     ds
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
ec_out:
        ret

;--- psp_stamp / psp_unstamp - 22h, 23h and 24h, kept in the PSP -----
;
; DOS's SETMEM copies the twelve bytes at 0000:0088 into PSP+0Ah when
; it builds a process, and $Abort copies them back out when the
; process ends.  Three vectors, saved by the process that is about to
; lose them and restored by the process that is going away - and not,
; as RMDOS had it until v0.56, one global copy taken at EXEC time,
; which is only ever right if processes end in the order they started.
;
; ES = the PSP.  Everything else is preserved.
psp_stamp:
        pusha
        push    ds
        xor     ax,ax
        mov     ds,ax
        mov     si,22h*4
        mov     di,0Ah
        mov     cx,6
        cld
        rep     movsw
        pop     ds
        popa
        ret

psp_unstamp:
        pusha
        push    es
        push    ds
        mov     ax,es
        mov     ds,ax
        xor     ax,ax
        mov     es,ax
        mov     si,0Ah
        mov     di,22h*4
        mov     cx,6
        cld
        rep     movsw
        pop     ds
        pop     es
        popa
        ret

;--- sv_ver - DS:SI -> a program's path.  AX = the version SETVER's ---
;--- table gives its file name (major in AL), or what its "*" entry
;--- gives every name it does not list, or 6.22 (COMPAT_*).  An empty
;--- path gets the "*" entry or 6.22.  Everything else is
;--- preserved.
;
; The kernel's sv_find (VDM.INC) in 16 bits, over the same table:
; SETVER.EXE's, in conventional memory, found through the far pointer
; at RL_SETVER in the block below 64K - the list of lists' tail, which
; this DOS leaves as the kernel wrote it, so a SETVER loaded at boot is
; still in force under Windows.  An entry is a length, the name, then
; major and minor; a zero length ends the table.  A name entry wins
; over "*" wherever the two are in the table.
;
; BYTES, NEVER A WORD, OUT OF THE TABLE, and the walk stops where the
; next entry would wrap the segment: a word read at offset FFFFh is a
; fault in real mode and in V86, and the table is somebody else's data.
sv_ver:
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        push    es
        mov     bp,COMPAT_MINOR * 256 + COMPAT_MAJOR   ; until a "*"
        mov     bx,si                   ; the name starts after the last
svv_scan:                               ; \, / or :
        lodsb
        cmp     al,'\'
        je      svv_mark
        cmp     al,'/'
        je      svv_mark
        cmp     al,':'
        je      svv_mark
        or      al,al
        jnz     svv_scan
        mov     dx,si
        sub     dx,bx
        dec     dx                      ; DX = the name's length, 0 if none
        mov     es,word ptr cs:[rd_lowseg]
        les     di,es:[RL_SETVER]
        mov     ax,es
        or      ax,di
        jz      svv_none                ; 0:0 - no SETVER loaded
svv_entry:
        mov     cl,es:[di]
        xor     ch,ch
        jcxz    svv_none                ; the end of the table
        cmp     cx,1
        jne     svv_named
        cmp     byte ptr es:[di+1],'*'
        jne     svv_named
        mov     al,es:[di+2]            ; the default, kept until the
        mov     ah,es:[di+3]            ; walk ends without a name
        mov     bp,ax
        jmp     short svv_next
svv_named:
        cmp     cx,dx                   ; never equal for no name: CX > 0
        jne     svv_next
        push    di
        mov     si,bx
svv_cmp:
        inc     di
        lodsb
        cmp     al,'a'
        jb      svv_cased
        cmp     al,'z'
        ja      svv_cased
        sub     al,'a' - 'A'
svv_cased:
        cmp     al,es:[di]
        jne     svv_differ
        loop    svv_cmp
        mov     al,es:[di+1]
        mov     ah,es:[di+2]
        pop     di
        jmp     short svv_out
svv_mark:
        mov     bx,si
        jmp     short svv_scan
svv_differ:
        pop     di
svv_next:
        mov     cl,es:[di]
        xor     ch,ch
        add     di,cx
        jc      svv_none
        add     di,3
        jnc     svv_entry
svv_none:
        mov     ax,bp
svv_out:
        pop     es
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        ret

;=====================================================================
; Data
;=====================================================================
rd_strat    db  0
rd_env      dw  0

rd_execmode db  0
rd_exechnd  dw  0
rd_execpsp  dw  0
rd_execimg  dw  0
rd_execfix  dw  0                   ; what each fixup gets added: execimg,
                                    ; or an overlay's factor
rd_exechigh db  0
rd_execseg  dw  0
rd_execsp   dw  0                   ; these four in the order of the
rd_execss   dw  0                   ; ...4Bh AL=1 block's 0Eh-14h: the
rd_execip   dw  0                   ; ...hand-back copies them as one
rd_execcs   dw  0
rd_execjmp  dd  0                   ; the child's CS:IP, jumped through
rd_execsize dd  0
rd_exechdrsz dd 0
rd_execparas dd 0
rd_execleft dd  0
rd_exehdr   db  32 dup(0)
rd_relbuf   db  4 dup(0)
ep_tail     dd  0
ep_fcb1     dd  0                       ; the parameter block's FCBs
ep_fcb2     dd  0
ep_envsrc   dw  0
ep_envnew   dw  0
ep_envlen   dw  0
ep_envnam   dw  0
