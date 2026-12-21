;=====================================================================
; IORM.ASM - PMIO.SYS real-mode stub
;
; This is the first half of PMIO.SYS.  It is linked as a standalone
; raw binary at segment-relative offset 0 - a resident part of exactly
; RMSTUB_SIZE (4K) bytes, then the cold start - and is concatenated
; with IOPM.BIN to form PMIO.SYS.
;
; The boot sector loads the whole thing at IO_LOAD_SEG:0000, which is
; NOT where any of it ends up.  Moving it is this file's job: the cold
; start, running where it was loaded, blits the protected-mode half
; above 1MB to IO_PM_BASE and then copies the resident 4K down to
; IO_SEG.  The cold start is not copied; see "THE COLD START" below.
; That is what buys the DOS box its 624K, and it keeps the knowledge
; here rather than in 512 bytes of boot sector that cannot afford it.
;
; It has two entry points:
;
;   offset 0000h  rm_main   - cold start, called by the boot sector
;                             in real mode with DL = BIOS drive, at
;                             IO_LOAD_SEG and only there.
;   offset 0010h  pm2rm     - the protected-mode -> real-mode thunk,
;                             entered by a far JMP to SEL_CODE16:0010.
;
; It also owns the GDT (at offset GDT_OFF) and the global variables
; block (at offset GV_OFF), both of which stay resident forever.
;
; Linked with:  wlink form raw bin option offset=0
;=====================================================================
        .386P

        INCLUDE PMDOS.INC

; The BPB the boot sector left at 0000:7C00, and the buffers the file
; loader works through, are all described by FATLOAD.INC / PMDOS.INC.

_RM     SEGMENT USE16 PUBLIC 'CODE'
        ASSUME  CS:_RM, DS:_RM, ES:NOTHING, SS:NOTHING
        ORG     0
rm_base:

;=====================================================================
; Fixed entry vectors
;=====================================================================
        jmp     rm_main                 ; offset 0000h

        ORG     0010h
;---------------------------------------------------------------------
; pm2rm - 32-bit protected mode to real mode and back.
;
; Entered by a far JMP SEL_CODE16:0010h with interrupts already
; disabled.  Expects:
;   RMFRAME       filled in with the register values to hand the BIOS
;   RMR_INTNO     the interrupt number to invoke
;   RMRET         a 16:32 far pointer to resume at
;   RMSAVE_ESP    the caller's 32-bit ESP (restored by the caller)
; On return RMFRAME holds the registers the BIOS gave back.
;---------------------------------------------------------------------
pm2rm:
        mov     ax,SEL_DATA16
        mov     ds,ax
        mov     es,ax
        mov     fs,ax
        mov     gs,ax
        mov     ss,ax
        mov     sp,RM_STACK_TOP         ; a stack that is legal in 64K

        ; PAGING OFF FIRST, AND IT IS ITS OWN WRITE TO CR0.  Protected
        ; mode cannot be left with paging on, and the manual asks for
        ; PG to be cleared before PE rather than both at once.  The
        ; code doing it has to be identity-mapped, which everything
        ; here is - the map is the identity everywhere except the
        ; sixteen pages of the A20 alias, and those are 1MB up.
        ; Unconditional: clearing a bit that is already clear costs a
        ; write to CR0 on a machine that is about to do two more.
        mov     eax,cr0
        and     eax,7FFFFFFFh
        mov     cr0,eax

        mov     eax,cr0                 ; leave protected mode
        and     al,0FEh
        mov     cr0,eax

        db      0EAh                    ; JMP FAR IO_SEG:rm_land
        dw      OFFSET rm_land
        dw      IO_SEG

;---------------------------------------------------------------------
rm_land:
        xor     ax,ax                   ; genuine real mode again
        mov     ds,ax
        mov     es,ax
        mov     fs,ax
        mov     gs,ax
        mov     ss,ax
        mov     sp,RM_STACK_TOP
        lidt    fword ptr cs:[GVO_BIDTR] ; the vector table a BIOS call
                                        ; runs with (rm_freeze, RMCALL.INC)
        call    pic_down                ; and the 8259s, for the BIOS

        ; Patch the INT opcode from the frame (DS = 0 addresses RMFRAME)
        push    es
        mov     bx,IO_SEG
        mov     es,bx
        mov     al,byte ptr ds:[RMR_INTNO]
        mov     byte ptr es:[rm_intop + 1],al
        mov     ax,word ptr ds:[RMR_ES]
        mov     word ptr es:[t_es],ax
        mov     ax,word ptr ds:[RMR_DS]
        mov     word ptr es:[t_ds],ax
        pop     es

        mov     edi,dword ptr ds:[RMR_EDI]
        mov     esi,dword ptr ds:[RMR_ESI]
        mov     ebp,dword ptr ds:[RMR_EBP]
        mov     ebx,dword ptr ds:[RMR_EBX]
        mov     edx,dword ptr ds:[RMR_EDX]
        mov     ecx,dword ptr ds:[RMR_ECX]
        mov     eax,dword ptr ds:[RMR_EAX]
        mov     ds,word ptr cs:[t_ds]
        mov     es,word ptr cs:[t_es]
        sti
rm_intop:
        int     0                       ; <-- opcode patched above
        cli

        ; Capture the results using CS overrides, since DS/ES now hold
        ; whatever the BIOS left behind.
        mov     dword ptr cs:[t_eax],eax
        mov     word ptr cs:[t_es],es
        mov     word ptr cs:[t_ds],ds
        pushf
        pop     ax
        mov     word ptr cs:[t_flg],ax

        xor     ax,ax
        mov     ds,ax
        mov     dword ptr ds:[RMR_EDI],edi
        mov     dword ptr ds:[RMR_ESI],esi
        mov     dword ptr ds:[RMR_EBP],ebp
        mov     dword ptr ds:[RMR_EBX],ebx
        mov     dword ptr ds:[RMR_EDX],edx
        mov     dword ptr ds:[RMR_ECX],ecx
        mov     eax,dword ptr cs:[t_eax]
        mov     dword ptr ds:[RMR_EAX],eax
        mov     ax,word ptr cs:[t_flg]
        movzx   eax,ax
        mov     dword ptr ds:[RMR_FLAGS],eax
        mov     ax,word ptr cs:[t_es]
        mov     word ptr ds:[RMR_ES],ax
        mov     ax,word ptr cs:[t_ds]
        mov     word ptr ds:[RMR_DS],ax

        ; Back into protected mode.  Labelled because UNPARKING ends
        ; here too - see rm_unpark - and the two paths differ only in
        ; how long they spent down here.
rm_toprot:
        cli
        call    pic_up                  ; IRQs back out of the exception range
        lgdt    fword ptr cs:[gdtr]
        mov     eax,cr0
        or      al,1
        mov     cr0,eax

        db      0EAh                    ; JMP FAR SEL_CODE16:back16
        dw      OFFSET back16
        dw      SEL_CODE16

back16:
        mov     ax,SEL_DATA16           ; base = IO_BASE, reaches our vars
        mov     ds,ax

        ; And paging back on, if it was on when we came down here.  The
        ; reload of CR3 is not redundant - it flushes a TLB that has
        ; been living in real mode - and the jump after it is the
        ; prefetch flush the manual asks for.
        mov     eax,dword ptr ds:[GVO_PGDIR]
        or      eax,eax
        jz      no_paging
        mov     cr3,eax
        mov     eax,cr0
        or      eax,80000000h
        mov     cr0,eax
        jmp     pg_flush
pg_flush:
no_paging:
        lidt    fword ptr [idtr_pm]

        mov     ax,SEL_DATA32
        mov     es,ax
        mov     fs,ax
        mov     gs,ax
        mov     ss,ax
        mov     ds,ax

        ; JMP FAR DWORD PTR ES:[RMRET]  -- 16:32 indirect, hand encoded
        ; 26      ES: segment override
        ; 66      operand size 32 (m16:32)
        ; FF /5   far jump indirect
        ; 2E      mod=00 reg=101 rm=110 -> disp16 follows
        db      26h,66h,0FFh,2Eh
        dw      RMRET

;=====================================================================
; pic_to_rm / pic_to_pm - shuffle the 8259 vector bases between the
; BIOS layout (08h/70h) and the protected-mode layout (20h/28h).
;
; A real-mode BIOS call made before CONFIG.SYS is finished, and a park,
; run with the BIOS layout so the floppy driver sees its timer tick and
; IRQ 6 completion interrupt; protected mode needs the IRQs clear of
; the CPU exception vectors.  After CONFIG.SYS a BIOS call leaves the
; bases alone - pic_down says why.
;
; pic_to_rm unmasks timer, keyboard, cascade, floppy, the RTC and the
; two IDE channels for the BIOS; pic_to_pm restores the kernel's own
; mask set.
;
; IRQ 14 IS IN THAT LIST NOW, AND THE REASON IT WAS NOT IS THAT THIS
; ROUTINE OUTGREW ITS PURPOSE.  It was written for rm_call - a short
; excursion into the BIOS and straight back - and on those trips the
; kernel drives the disk itself, with polled port I/O, and has no use
; for the controller's interrupt.  Masking it was correct.
;
; Then v0.45 made rm_park share it, and a park is not an excursion:
; the machine STAYS there, with a whole DOS on it whose only way to a
; disk is the BIOS's INT 13h - and this BIOS waits on IRQ 14 for the
; drive.  So the first call or two would get through on a drive that
; was already idle and the rest would time out with AH=80h, which is
; indistinguishable from a disk that is not there.  It cost three
; releases of theory about a trace channel that was never the problem,
; and it is a fault in the machine RMDOS is handed, not in the
; instrument pointed at it: Windows runs on that BIOS too.
;
; A routine that two callers share is a routine written for the first
; of them.
;=====================================================================
pic_to_rm:
        mov     bh,08h                  ; master base
        mov     bl,70h                  ; slave base
        mov     ch,0B8h                 ; master mask: IRQ 0,1,2,6 live
        mov     cl,3Eh                  ; slave mask:  IRQ 8, 14, 15 live
        ; ...AND EVERY LINE THE BIOS ITSELF LEFT OPEN.  A SCSI card's ROM
        ; serves its hard disk through INT 13h and waits on the card's
        ; interrupt - IRQ 11 on a 1542 out of the box - which the two
        ; constants above mask.  With them alone the first INT 13h to
        ; such a disk never came back and PM-DOS stopped at boot, on
        ; the partition table, before it had printed anything.
        and     ch,byte ptr cs:[GVO_BIOSIMR]
        and     cl,byte ptr cs:[GVO_BIOSIMR+1]
        jmp     short pic_prog
pic_to_pm:
        mov     bh,IRQ_BASE
        mov     bl,IRQ_BASE2
        mov     ch,byte ptr cs:[GVO_PICMASK]    ; timer and keyboard, and the
        mov     cl,byte ptr cs:[GVO_PICMASK+1]  ; mouse when ms_init found one
pic_prog:
        mov     al,11h                  ; ICW1
        out     PIC1_CMD,al
        jmp     short $+2
        out     PIC2_CMD,al
        jmp     short $+2
        mov     al,bh                   ; ICW2 - vector bases
        out     PIC1_DATA,al
        jmp     short $+2
        mov     al,bl
        out     PIC2_DATA,al
        jmp     short $+2
        mov     al,4                    ; ICW3
        out     PIC1_DATA,al
        jmp     short $+2
        mov     al,2
        out     PIC2_DATA,al
        jmp     short $+2
        mov     al,1                    ; ICW4
        out     PIC1_DATA,al
        jmp     short $+2
        out     PIC2_DATA,al
        jmp     short $+2
        mov     al,ch                   ; masks
        out     PIC1_DATA,al
        jmp     short $+2
        mov     al,cl
        out     PIC2_DATA,al
        ret

;=====================================================================
; ata_toRM / ata_toPM - the OTHER half of pic_to_rm, and the half that
; was missing.
;
; ATA.INC drives the disk itself, polled, and at IDENTIFY time it
; tells every drive it finds to keep its interrupt to itself: nIEN in
; the device control register.  That is right for a polled driver and
; it is set ONCE, at start-up, and never cleared.
;
; It lives IN THE DRIVE.  Masking IRQ 14 at the PIC is a decision this
; kernel can take back in six instructions; nIEN is a decision it
; leaves inside the hardware, and it survives the mode switch, the
; park, and everything RMDOS or Windows does afterwards - because
; nothing down there knows it was ever made.  This BIOS's INT 13h
; waits for the drive's interrupt, so on the far side of a park the
; first call would return, the second would time out with AH=80h and
; the third would hang the machine, which is what PROBE13.COM measures
; and what three releases of a silent trace channel were really
; reporting.
;
; Both channels unconditionally: a control port with nothing behind it
; swallows the write, and a channel this kernel never detected is
; exactly the one whose drive the BIOS may still be using.
;=====================================================================
;=====================================================================
; disk_reset - INT 13h AH=00h on both fixed disks, on the way out.
;
; THE FIRST BIOS DISK CALL AFTER A PARK FAILS.  It comes back AH=80h,
; "the drive did not become ready", and the drive is idle and ready:
; alternate status 50h, no error, IRQ 14 unmasked, the tick advancing,
; INT 13h/76h still pointing at ROM.  What the BIOS has lost is the
; drive's own parameters - this kernel's ATA driver addresses the disk
; by LBA and has reprogrammed it since POST - and AH=00h is how a BIOS
; is asked to establish them again.  One call per drive, here, where
; the IVT is already the BIOS's and nothing has used the disk yet.
;
; IT HAS ALWAYS FAILED, AND IT HAS NEVER SHOWN.  RMDISK.INC retries
; once through a reset on any error, with a comment about floppies
; needing a second seek - which is true, and is why the retry was
; written, and is why a hard disk that fails its first call and works
; ever afterwards has been invisible since v0.45.  Every read RMDOS
; has ever done has been the second attempt.  It cost three releases
; of theory about a trace channel whose writes went through the same
; door and had no retry behind them.
;
; A workaround written for one cause will hide a second one for as
; long as the symptom is the same.
;=====================================================================
disk_reset:
        push    ax
        push    dx
        mov     dl,80h
        xor     ah,ah
        int     13h
        mov     dl,81h
        xor     ah,ah
        int     13h
        pop     dx
        pop     ax
        ret

ata_toRM:
        mov     al,0                    ; interrupts on at the drive
        jmp     short ata_dcr
ata_toPM:
        mov     al,02h                  ; and off again for the polled path
;
; SPELT OUT AND NOT ATA_DC_NIEN, which is what it said first and which
; cost more than the constant is worth.  ATA.INC is included by
; IOPM.ASM; this file is assembled on its own, so the symbol does not
; exist here - and the build printed "E551: Symbol ATA_DC_NIEN is not
; defined", carried on, EXITED ZERO, and left the previous PMIO.SYS
; sitting in BIN for four experiments to be run against.  Two fixes
; were tested that were never in the machine.
;
; The number is nIEN, bit 1 of the device control register.
ata_dcr:
        mov     dx,3F6h
        out     dx,al
        mov     dx,376h
        out     dx,al
        ret

;=====================================================================
; enable_a20 - try the fast gate first, then the keyboard controller.
;              CF set if A20 could not be enabled.
;=====================================================================
enable_a20:
        call    test_a20
        jnc     a20_done

        in      al,92h                  ; PS/2 fast A20
        or      al,2
        and     al,0FEh                 ; never touch the reset bit
        out     92h,al
        call    test_a20
        jc      a20_kbc
        mov     byte ptr cs:[a20_fast],1 ; ours to shut again: rm_reboot
        ret                             ; (MOV leaves CF clear)

a20_kbc:
        call    kbc_wait                ; 8042 route
        mov     al,0D1h
        out     64h,al
        call    kbc_wait
        mov     al,0DFh
        out     60h,al
        call    kbc_wait
        call    test_a20
a20_done:
        ret

kbc_wait:
        push    cx
        mov     cx,0FFFFh
kbcw1:
        in      al,64h
        test    al,2
        jz      kbcw2
        loop    kbcw1
kbcw2:
        pop     cx
        ret

;---------------------------------------------------------------------
; test_a20 - CF clear if the 1M wrap is gone.  Compares 0000:0500
;            against FFFF:0510 (which alias when A20 is off).
;---------------------------------------------------------------------
test_a20:
        push    ds
        push    es
        push    ax
        push    bx
        push    di

        xor     ax,ax
        mov     ds,ax
        mov     bx,0500h                ; 0000:0500
        mov     ax,0FFFFh
        mov     es,ax
        mov     di,0510h                ; FFFF:0510 - the same byte if
                                        ; the 1M wrap is still in effect
        mov     ax,[bx]                 ; stash both words
        push    ax
        mov     ax,es:[di]
        push    ax

        mov     word ptr [bx],1234h
        mov     word ptr es:[di],4321h
        mov     ax,[bx]                 ; AX = probe result

        pop     bx                      ; put the originals back
        mov     es:[di],bx
        pop     bx
        push    ax
        mov     ax,bx
        mov     bx,0500h
        mov     [bx],ax
        pop     ax

        cmp     ax,4321h                ; did the high write alias down?
        pop     di
        pop     bx
        pop     ax                      ; POP leaves the flags alone
        pop     es
        pop     ds
        je      ta20_off
        clc
        ret
ta20_off:
        stc
        ret

t_es        dw  0                       ; thunk register staging
t_ds        dw  0
t_flg       dw  0
t_eax       dd  0

;=====================================================================
; GDT.  Lives inside the resident stub so it stays valid forever.
;=====================================================================

;=====================================================================
; PARKING.  Two entries, at fixed offsets, because the code on each
; side of them is assembled separately: PMDOS.SYS reaches rm_park by a
; far JMP to SEL_CODE16:RMT_PARK, and RMDOS.SYS reaches rm_unpark by a
; far JMP to a real-mode address it is HANDED rather than compiled
; with - see RMH_UNPARKSEG in RMDOS.INC.
;
; WHAT MAKES THIS CHEAP is that pm2rm above already does every hard
; part: paging off before PE off, an identity-mapped instruction doing
; the switch, the BIOS IVT back, the PICs back where the BIOS put
; them.  Parking is that routine with its ending removed - it goes
; down and does not come up - and unparking is the ending on its own.
;
; THE MACHINE IT LEAVES BEHIND IS A COHERENT REAL-MODE MACHINE, and
; that is not luck.  Below 1MB the page map is the identity, so every
; segment:offset in the arena still addresses the byte it addressed a
; moment ago; the arena is already a real MCB chain because a 16-bit
; program has to be able to walk it; and the programs in it are at
; real segment addresses because there was never anywhere else to put
; them.  Nothing is moved, copied or relocated by parking.  The state
; that does NOT survive is the state that lived above 1MB, and
; supplying that again is RMDOS's whole job.
;=====================================================================
park_mark:
.ERRE   (park_mark - rm_base) LE RMT_PARK, <the stub's code has grown into the park entry at RMT_PARK>
        ORG     RMT_PARK

;---------------------------------------------------------------------
; rm_park - protected mode to real mode, and stay there.
;
; Entered by a far JMP SEL_CODE16:RMT_PARK with interrupts already off
; and GV_PARK filled in.  RMRET and RMSAVE_ESP are the caller's, exactly
; as for pm2rm, and are what rm_unpark eventually returns through - so
; from PMDOS.SYS's point of view this is one very slow subroutine call.
;---------------------------------------------------------------------
rm_park:
        mov     ax,SEL_DATA16
        mov     ds,ax
        mov     es,ax
        mov     fs,ax
        mov     gs,ax
        mov     ss,ax
        mov     sp,RM_STACK_TOP

        mov     byte ptr ds:[GVO_PARK + GVP_ACTIVE],1

        mov     eax,cr0                 ; paging first, on its own
        and     eax,7FFFFFFFh
        mov     cr0,eax

        mov     eax,cr0                 ; then protected mode
        and     al,0FEh
        mov     cr0,eax

        db      0EAh                    ; JMP FAR IO_SEG:park_land
        dw      OFFSET park_land
        dw      IO_SEG

park_land:
        xor     ax,ax
        mov     ds,ax
        mov     es,ax
        mov     fs,ax
        mov     gs,ax
        mov     ss,ax
        mov     sp,RM_STACK_TOP
        lidt    fword ptr cs:[rm_idtr]  ; the BIOS IVT is the IVT again
        call    pic_to_rm               ; and IRQs where a BIOS expects them
        call    ata_toRM                ; ...and the drives allowed to raise
                                        ; them - see below, and v0.52
        sti                             ; the BIOS's disk code wants these
        call    disk_reset              ; and the drives put back the way it
        cli                             ; left them

        ; Hand over.  DS is about to stop addressing the globals, so
        ; everything the target needs is loaded first, and the jump is
        ; through a pointer in the stub, reached through CS.  It was a
        ; far jump patched into the code 30 bytes ahead of the patch,
        ; which a 486 can have fetched already - see rd_backvec in
        ; RMDOS.ASM for the one that did.  GVP_CS comes first in GV_PARK,
        ; so the pointer is copied the right way round for the jump.
        mov     ax,word ptr cs:[GVO_PARK + GVP_IP]
        mov     word ptr cs:[park_vec],ax
        mov     ax,word ptr cs:[GVO_PARK + GVP_CS]
        mov     word ptr cs:[park_vec + 2],ax

        mov     ax,word ptr cs:[GVO_PARK + GVP_SS]
        mov     bx,word ptr cs:[GVO_PARK + GVP_SP]
        cli
        mov     ss,ax
        mov     sp,bx
        mov     ax,word ptr cs:[GVO_PARK + GVP_ES]
        mov     es,ax
        mov     ax,word ptr cs:[GVO_PARK + GVP_AX]
        mov     ds,word ptr cs:[GVO_PARK + GVP_DS]
        sti
park_go:
        jmp     dword ptr cs:[park_vec]

park_vec    dw  0, 0                    ; GVP_IP, GVP_CS

;---------------------------------------------------------------------
; rm_unpark - and back again.  FAR JMPed to from real mode by RMDOS,
;             so CS is IO_SEG and nothing else can be relied on.
;
; A20 IS FORCED ON HERE AND NOT ASSUMED.  Whatever ran while we were
; parked owned the gate - Windows drives it constantly, and a DOS
; program that used HMA may have left it shut - and the kernel this
; returns to lives above 1MB.  enable_a20 is the same routine cold
; start uses.
;---------------------------------------------------------------------
; AND THE SECOND BOUNDARY IS CHECKED TOO, which it was not: the
; guard above only covered the code BEFORE RMT_PARK.  park_land
; grew to end one byte past RMT_UNPARK, the ORG below silently
; overwrote it, and the handover far-jumped into an instruction
; stream that was half of one routine and half of another - which
; wandered into rm_unpark and came straight back to protected
; mode, so the machine SURVIVED and reported success.  A fixed
; offset with code in front of it needs a check at both ends.
unpark_mark:
.ERRE   (unpark_mark - rm_base) LE RMT_UNPARK, <the park code has grown into the unpark entry>
        ORG     RMT_UNPARK
rm_unpark:
        cli
        xor     ax,ax
        mov     ss,ax
        mov     sp,RM_STACK_TOP
        mov     ax,cs
        mov     ds,ax
        mov     es,ax
        mov     byte ptr cs:[GVO_PARK + GVP_ACTIVE],0
IFDEF EXIT_TRACE
        XTMARK16 54,061h                ; 'a'
        mov     byte ptr cs:[GVO_PARK + GVP_XT],1
ENDIF
        call    ata_toPM                ; the drives go quiet again: the
                                        ; driver waiting for them upstairs
                                        ; is polled and has no handler
IFDEF EXIT_TRACE
        XTMARK16 55,062h                ; 'b'
ENDIF
        call    enable_a20
IFDEF EXIT_TRACE
        jc      xt_noa20
        XTMARK16 56,063h                ; 'c'
        jmp     short xt_a20ok
xt_noa20:
        XTMARK16 56,021h                ; '!'
xt_a20ok:
ENDIF
        cli
        jmp     rm_toprot

;=====================================================================
; RESTARTING.  The third entry at a fixed offset, for the same reason
; as the other two, and the one nothing comes back from.
;
; THIS IS WHAT THE ROM'S OWN CTRL-ALT-DEL DOES, done from where the
; ROM would have been doing it.  Its keyboard handler puts 1234h at
; 40:72 and jumps to F000:FFF0, in real mode, in a machine the BIOS
; set up; and every BIOS has to take that, because it is how the keys
; restart MS-DOS.  So the machine is taken back to real mode as a park
; takes it, what protected mode moved is put back where the BIOS left
; it, and the jump is the ROM's own.
;
; NOTHING HERE RESETS THE PROCESSOR, which is what this used to do and
; what a real machine did not come back from (kb_reboot, KEYBD.INC).
; A reset by the 8042 or by a triple fault reaches the processor and
; nothing else, and how the board is to be restarted is the BIOS's own
; business: it knows what it is running on, and it does whatever that
; takes when it is entered here.
;
;   the processor   paging off, then protected mode, and with it every
;                   bit of CR0 a BIOS does not expect - the coprocessor
;                   bits go back to what it left (EDX).  CR4 too (EBX,
;                   if CL says the processor has one), and the flags.
;   the IVT         the table at 0:0, as for a park.
;   the 8259s       08h and 70h.  Programming them is also what lets go
;                   of the keyboard's line, which is still in service
;                   when the keys brought us here.
;   the drives      allowed their interrupts again (ata_toRM).
;   A20             shut again if it was opened through port 92h
;                   (enable_a20).  A BIOS that works the gate through
;                   the 8042 tests it there, and cannot shut it while
;                   that port holds it open.  Opened through the 8042
;                   it is left: a BIOS finds it there, as it does
;                   after HIMEM.  Nothing below needs it - the stub,
;                   its stack and the ROM are all under the megabyte.
;
; Interrupts stay off from the keys to the ROM.  The table at 0:0 is
; every program's, and nothing a program hooked is to run in a machine
; whose DOS has just gone.
;
; Entered by a far JMP SEL_CODE16:RMT_REBOOT with interrupts off:
;   EDX = CR0 as the BIOS left it
;   EBX = CR4 as the BIOS left it, if CL is not 0
;=====================================================================
reboot_mark:
.ERRE   (reboot_mark - rm_base) LE RMT_REBOOT, <the unpark code has grown into the restart entry at RMT_REBOOT>
        ORG     RMT_REBOOT
rm_reboot:
        mov     ax,SEL_DATA16
        mov     ds,ax
        mov     es,ax
        mov     fs,ax
        mov     gs,ax
        mov     ss,ax
        mov     sp,RM_STACK_TOP

        mov     eax,cr0                 ; paging first, on its own
        and     eax,7FFFFFFFh
        mov     cr0,eax

        and     eax,60000010h           ; then protected mode: the cache
        and     edx,0000002Eh           ; bits stay, MP, EM, TS and NE are
        or      eax,edx                 ; the BIOS's, and the rest are clear
        mov     cr0,eax

        db      0EAh                    ; JMP FAR IO_SEG:rb_land
        dw      OFFSET rb_land
        dw      IO_SEG

rb_land:
        xor     ax,ax
        mov     ds,ax
        mov     es,ax
        mov     fs,ax
        mov     gs,ax
        mov     ss,ax
        mov     sp,RM_STACK_TOP
        lidt    fword ptr cs:[rm_idtr]
        or      cl,cl
        jz      rb_flags
        db      0Fh,22h,0E3h            ; MOV CR4,EBX
rb_flags:
        xor     eax,eax
        push    eax
        popfd
        call    pic_to_rm
        call    ata_toRM
        cmp     byte ptr cs:[a20_fast],0
        je      rb_gate
        in      al,92h
        and     al,0FCh                 ; the gate, and never the reset bit
        out     92h,al
rb_gate:
        mov     word ptr ds:[BDA_WARMBOOT],1234h
        db      0EAh                    ; JMP FAR 0FFFFh:0000h
        dw      0000h
        dw      0FFFFh

a20_fast    db  0                       ; 1: enable_a20 opened the gate
                                        ; through port 92h

gdt_mark:
.ERRE   (gdt_mark - rm_base) LE GDT_OFF, <the restart code has grown into the GDT>
        ORG     GDT_OFF
gdt_start:
        ; 0000 - null
        dq      0

        ; 0008 - SEL_CODE32: base 0, limit 4G, 32-bit, execute/read
        dw      0FFFFh, 0000h
        db      00h, 9Ah, 0CFh, 00h

        ; 0010 - SEL_DATA32: base 0, limit 4G, 32-bit, read/write
        dw      0FFFFh, 0000h
        db      00h, 92h, 0CFh, 00h

        ; 0018 - SEL_CODE16: base IO_BASE, limit 64K, 16-bit, exec/read
        dw      0FFFFh, (IO_BASE AND 0FFFFh)
        db      ((IO_BASE SHR 16) AND 0FFh), 9Ah, 00h, ((IO_BASE SHR 24) AND 0FFh)

        ; 0020 - SEL_DATA16: base IO_BASE, limit 64K, 16-bit, read/write
        dw      0FFFFh, (IO_BASE AND 0FFFFh)
        db      ((IO_BASE SHR 16) AND 0FFh), 92h, 00h, ((IO_BASE SHR 24) AND 0FFh)

        ; 0028 - SEL_TSS: available 386 TSS.  Byte granular, because the
        ; I/O permission bitmap makes it 8300 bytes and a 4K-granular
        ; limit could not describe that.  IOPM fills it in and LTRs it.
        dw      (TSS_LIMIT AND 0FFFFh), (TSS_BASE AND 0FFFFh)
        db      ((TSS_BASE SHR 16) AND 0FFh), 89h, ((TSS_LIMIT SHR 16) AND 0Fh), ((TSS_BASE SHR 24) AND 0FFh)

        ; 0030 - SEL_LDT: the DPMI client's local descriptor table.
        ; Present here rather than built at run time because the GDT
        ; is in the stub and the stub is read-only once PM starts -
        ; the TABLE it points at is what gets filled in, per client.
        dw      (DPMI_LDT_LIMIT AND 0FFFFh), (DPMI_LDT AND 0FFFFh)
        db      ((DPMI_LDT SHR 16) AND 0FFh), 82h, ((DPMI_LDT_LIMIT SHR 16) AND 0Fh), ((DPMI_LDT SHR 24) AND 0FFh)

        ; 0038 - SEL_PROG_CS and 0040 - SEL_PROG_DS: the running native
        ; program's code and data, DPL 3, based at its slot with a limit
        ; of its size.  They start EMPTY and not present, because until
        ; a program has been loaded there is no slot to describe and a
        ; plausible-looking descriptor over somebody else's memory is
        ; the wrong kind of default.  r3_setdesc fills them in.
        dq      0
        dq      0

        ; 0048 - SEL_VBE: a native program's frame buffer, DPL 3, which
        ; DOS\VBE.INC describes when the program sets a mode.  It starts
        ; EMPTY and not absent: expand-down data with the highest limit,
        ; so it can be loaded and nothing can be reached through it.
        dw      0FFFFh, 0000h
        db      00h, 0F6h, 0CFh, 00h
gdt_end:
.ERRNZ  (gdt_end - gdt_start) - GDT_ENTRIES * 8, <the GDT is not GDT_ENTRIES descriptors>

;=====================================================================
; THE INTERRUPT LINES DURING A BIOS CALL.
;
; Until CONFIG.SYS is finished a BIOS call runs with the vector table
; at 0:0, and after that with the copy of it rm_freeze took then
; (RMCALL.INC says why), in which the sixteen lines point here - at
; IRQ_BASE and up, where they arrive during a call (pic_down).  An
; interrupt that arrives in the middle of a call is noted in GV_RMOWED
; - rq_up hands it to a DOS box afterwards, if one is listening - and
; goes on to wherever its line went when the copy was taken: the
; BIOS's own handler, or a CONFIG.SYS driver's.  Nothing a DOS program
; has hooked since is run down here.
;
; An entry is RQ_LEN bytes: the note, and the far jump on.  Line 0's is
; a jump to rq_timer, which passes on whole ticks only, and line 8's to
; rq_rtc, which passes on only the clock's interrupts the BIOS is
; waiting for.
;=====================================================================
RQS     MACRO   n
        bts     word ptr cs:[GVO_RMOWED],n
        jmp     dword ptr cs:[RMT_IRQORIG + n * 4]
        ENDM

rq_mark:
.ERRE   (rq_mark - rm_base) LE RMT_IRQORIG, <the GDT and its pointers have grown into RMT_IRQORIG>
        ORG     RMT_IRQORIG
rq_orig     dd  16 dup(0)               ; where each line went: rm_freeze

        ORG     RMT_IRQS
        jmp     rq_timer                ; line 0
        ORG     RMT_IRQS + RQ_LEN
        IRP     v,<1,2,3,4,5,6,7>
        RQS     %v
        ENDM
rq_eight:
.ERRNZ  (rq_eight - rm_base) - (RMT_IRQS + 8 * RQ_LEN), <an RMT_IRQS entry is not RQ_LEN bytes>
        jmp     rq_rtc                  ; line 8
        ORG     RMT_IRQS + 9 * RQ_LEN
        IRP     v,<9,10,11,12,13,14,15>
        RQS     %v
        ENDM
rq_end:
.ERRNZ  (rq_end - rm_base) - (RMT_IRQS + 16 * RQ_LEN), <an RMT_IRQS entry is not RQ_LEN bytes>

;---------------------------------------------------------------------
; The three descriptor-table pointers.  They followed the GDT until the
; GDT grew a tenth entry (SEL_VBE) and pushed them into RMT_IRQORIG;
; out here, behind the last entry's jump, nothing falls into them.
;---------------------------------------------------------------------
gdtr:
        dw      GDT_ENTRIES * 8 - 1
        dd      GDT_BASE

idtr_pm:                                ; the 32-bit IDT built by IOPM
        dw      IDT_LIMIT
        dd      IDT_BASE

rm_idtr:                                ; the BIOS interrupt vector table,
        dw      03FFh                   ; for a park
        dd      0

;---------------------------------------------------------------------
; rq_timer - line 0 during a BIOS call.
;
; THE ROM'S HANDLER COUNTS 40:6C ONCE AN INTERRUPT, so while a game in a
; DOS box has the timer running four times as fast it counted four
; times as fast for as long as each call lasted - which upstairs
; irq_timer does not, because it counts a tick only every 65536 counts
; of the timer's input (vt_tick).  The same count is kept here, in
; GV_VTDIV and GV_VTACC, which rq_down and rq_up carry between this and
; vt_div and vt_acc.  A whole tick goes on to the ROM's handler; the
; rest are ended here, as a game ends the ones it keeps to itself.
;---------------------------------------------------------------------
rq_timer:
        bts     word ptr cs:[GVO_RMOWED],0
        push    eax
        mov     eax,dword ptr cs:[GVO_VTACC]
        add     eax,dword ptr cs:[GVO_VTDIV]
        sub     eax,PIT_FULL
        jb      rqt_part
        mov     dword ptr cs:[GVO_VTACC],eax
        pop     eax
        jmp     dword ptr cs:[RMT_IRQORIG]
rqt_part:
        add     eax,PIT_FULL
        mov     dword ptr cs:[GVO_VTACC],eax
        mov     al,20h
        out     PIC1_CMD,al
        pop     eax
        iret

;---------------------------------------------------------------------
; rq_rtc - line 8, the real-time clock, during a BIOS call.
;
; THE BIOS'S HANDLER IS NOT HANDED A PROGRAM'S CLOCK INTERRUPT.  A
; program that runs the clock's periodic interrupt for itself reads
; register C in its own handler, which is how it knows why the clock
; interrupted and what lets the clock go.  The ROM's handler reads it
; too, and finding a periodic interrupt with no wait of its own to time
; it does what IBM's does: switches the periodic interrupt OFF, for
; good, and the program never hears from the clock again.  That
; happened at the first of a program's interrupts to land in a BIOS
; call, and a program in a box asking the time on every turn of a loop
; lost its clock within a second.
;
; So it is the BIOS's only while the BIOS is timing a wait with it
; (BDA_RTCWAIT), or when no DOS box is listening on the line
; (GV_RMBOX).  Otherwise the line is masked for what is left of the
; call, register C is left unread for the box's handler, and rq_up
; owes the box the interrupt; the masks protected mode wants are put
; back on the way up.  A BIOS that started a wait of its own after that,
; in the same call, would wait for an interrupt that cannot come.  The
; calls the kernel makes - the time, the disks, the printer and the
; serial ports - are not the waits that use the clock (INT 15h AH=83h
; and 86h), though nothing stops a BIOS calling one from inside another.
;---------------------------------------------------------------------
rq_rtc:
        bts     word ptr cs:[GVO_RMOWED],8
        push    ax
        push    ds
        xor     ax,ax
        mov     ds,ax
        test    byte ptr ds:[BDA_RTCWAIT],1
        pop     ds
        jnz     rqr_bios                ; the BIOS's wait
        test    byte ptr cs:[GVO_RMBOX + 1],1
        jz      rqr_bios                ; nobody else's
        in      al,PIC2_DATA
        or      al,1
        out     PIC2_DATA,al
        mov     al,20h
        out     PIC2_CMD,al
        out     PIC1_CMD,al
        pop     ax
        iret
rqr_bios:
        pop     ax
        jmp     dword ptr cs:[RMT_IRQORIG + 8 * 4]

;---------------------------------------------------------------------
; pic_down / pic_up - the 8259s either side of a BIOS call (rm_land and
; rm_toprot).
;
; RE-INITIALISING AN 8259 THROWS AWAY WHAT IS WAITING IN IT.  Moving the
; vector bases takes a fresh ICW1, and ICW1 resets the request latches,
; so an interrupt that came in while the switch had interrupts off was
; never delivered on either side.  With nothing but BIOS calls going
; on, that was a tenth of the clock's ticks on 86Box's Pentium II and
; up to half of them on its 486 - every one of them found waiting at a
; re-initialisation - and a keystroke or a mouse byte arriving there
; went the same way.
;
; Once rm_freeze has given BIOS calls a vector table of their own, the
; lines can arrive where protected mode keeps them, at IRQ_BASE and up,
; and that table sends each to the RMT_IRQS entry for its line: only
; the masks change, and an interrupt the BIOS's masks shut out waits in
; the controller for protected mode instead of being lost.  Before
; that, and for a park, which hands the machine to code that expects
; the BIOS's bases, they move as they always did.
;
; THE KEYBOARD'S LINE IS SHUT FOR THE CALL, and its byte waits in the
; keyboard controller for irq_keyboard, as a mouse byte already did.
; Open, it went to the BIOS's own INT 09h, which put the key in the ring
; by the BIOS's own US table and changed its own shift flags - and the
; kernel's KEYBD.INC never heard of it.  Alt let go during a diskette
; call (QBasic's Alt+R on an empty drive) stayed down for every program
; after: Esc came as Alt+Esc (KERN4.TXT, KBT; MS-DOS 6.22 gives Esc).
; Nothing the kernel calls after CONFIG.SYS waits on the keyboard.  The
; keyboard holds what is typed meanwhile in its own buffer, 16 bytes,
; which fills only when one call lasts most of a second with keys typed
; or held all through it (a diskette's motor starting is half of one;
; past 16 the keyboard drops bytes, a key let go among them).  Before
; CONFIG.SYS is finished the line stays the BIOS's: a DEVICE= driver may
; wait on INT 16h (pic_to_rm).
;---------------------------------------------------------------------
pic_down:
        cmp     byte ptr cs:[GVO_PICKEEP],0
        jne     pd_keep
        jmp     pic_to_rm
pd_keep:
        mov     byte ptr cs:[GVO_PICKEPT],1
        mov     al,0B8h                 ; the lines pic_to_rm opens
        and     al,byte ptr cs:[GVO_BIOSIMR]
        or      al,02h                  ; but the keyboard's (see above)
        out     PIC1_DATA,al
        mov     al,3Eh
        and     al,byte ptr cs:[GVO_BIOSIMR+1]
        out     PIC2_DATA,al
        ret

pic_up:
        cmp     byte ptr cs:[GVO_PICKEPT],0
        jne     pu_kept
        jmp     pic_to_pm
pu_kept:
        mov     byte ptr cs:[GVO_PICKEPT],0
        mov     al,byte ptr cs:[GVO_PICMASK]
        out     PIC1_DATA,al
        mov     al,byte ptr cs:[GVO_PICMASK+1]
        out     PIC2_DATA,al
        ret
rqt_end:
.ERRE   (rqt_end - rm_base) LE GV_OFF, <the BIOS call's interrupt code has grown into the globals>

;=====================================================================
; Globals, at a fixed offset so protected-mode code can find them.
;=====================================================================
        ORG     GV_OFF
v_bootdrv  db  0
            db  0,0,0
v_dossize  dd  0
v_memkb    dd  0
v_e820cnt  dd  0
v_memtop   dd  0

; The EDD packets the protected-mode block layer fills in and points
; INT 13h at.  Declared here so the space is accounted for rather than
; simply being part of the pad below.
        ORG     GV_OFF + 20h
v_dap      db  16 dup(0)                ; AH=42h/43h disk address packet
        ORG     GV_OFF + 40h
v_edp      db  32 dup(0)                ; AH=48h drive parameters

        ORG     GV_OFF + 70h
v_picmask  db  0FCh, 0FFh              ; GV_PICMASK: the timer and the
                                        ; keyboard until a mouse is found
v_biosimr  db  0B8h, 3Eh               ; GV_BIOSIMR: what the BIOS left,
                                        ; read by rm_main; this until then

        ORG     GV_OFF + 80h
v_fdpt     db  16 dup(0)                ; GV_FDPT: a diskette parameter
                                        ; table for a format
IFDEF HANG_E9
        ORG     GV_OFF + 90h
v_hang     db  20 dup(0)                ; GV_HANGT..GV_HANGN: the hang
                                        ; reporter's mailbox
ENDIF

        ORG     GV_OFF + 0B0h
v_rwdpt    db  16 dup(0)                ; GV_RWDPT: the table for reading
                                        ; a disk with longer tracks

        ORG     GV_OFF + 0C0h
v_bidtr    dw  03FFh                    ; GV_BIDTR: a BIOS call's vector
           dd  0                        ; table, 0:0 until rm_freeze
v_rmowed   dw  0                        ; GV_RMOWED: the lines that
                                        ; interrupted one
v_vtdiv    dd  PIT_FULL                 ; GV_VTDIV and GV_VTACC: the
v_vtacc    dd  0                        ; timer's count, for rq_timer
v_rmbox    dw  0                        ; GV_RMBOX: a box's lines, for
                                        ; rq_rtc
v_pickeep  db  0                        ; GV_PICKEEP: the 8259s keep their
v_pickept  db  0                        ; bases for a BIOS call; and do now

        ORG     GV_OFF + 0D4h
v_boottick dd  0                        ; GV_BOOTTICK and GV_BOOTKEY: the
v_bootkey  db  0                        ; startup keys, for PMDOS

        ORG     GV_OFF + 0DCh
v_halthook dd  0                        ; GV_HALTHOOK: what sys_reboot calls
                                        ; first - the 32-bit drivers' halts,
                                        ; once PMDOS has put it here

        ORG     GV_OFF + 0E0h
v_brgsig   dd  0                        ; GV_BRGSIG: PMDOS.386 bridge present
v_brgentry dd  0                        ; GV_BRGENTRY: brg_entry, for the VxD
                                        ; to call through a CR3 switch while
                                        ; the kernel is parked

        ORG     GV_OFF + 0E8h
v_box1b    db  GVB_NONE                 ; GV_BOX1B: a DOS box, and a Break
                                        ; owed to its INT 1Bh (KEYBD.INC)

        ORG     GVO_CDBOOT
v_cdboot   db  0                        ; GV_CDBOOT: BOOTCD.ASM loaded
v_cdstamp  db  CDSTAMP_LEN dup(0)       ; PMDOS.SYS, and GV_CDSTAMP is the
                                        ; disc it came from - both written
                                        ; into this image by the CD loader
        ORG     GVO_HDEMU
v_hdemu    db  0                        ; GV_HDEMU: BIOS 80h is a disk image
                                        ; on the CD the machine started from

;=====================================================================
; Pad the resident part to exactly RMSTUB_SIZE: rm_main copies that
; much down to IO_SEG, and the fixed offsets above are counted from it.
;=====================================================================
res_mark:
.ERRE   (res_mark - rm_base) LE RMSTUB_SIZE - 1, <the globals have grown past the resident 4K>
        ORG     RMSTUB_SIZE - 1
        db      0

;=====================================================================
; THE COLD START, WHICH IS NEVER COPIED DOWN.
;
; Everything from here to cold_end runs once, at IO_LOAD_SEG where the
; boot sector put the file, and is then left behind: rm_main copies
; only the resident 4K above to IO_SEG, as its last act before
; protected mode, and the memory this part sat in becomes the DOS
; box's.  It used to be in the resident 4K, where it was more than
; half of the code in front of RMT_PARK and left that part of the stub
; 78 bytes, or 10 in a PMDOS_DEBUG build.
;
; IT RUNS WITH CS = DS = IO_LOAD_SEG, the whole file one image, so
; every variable it sets - the boot drive, the memory size, v_hdemu,
; a20_fast, and what BOOTCD.ASM wrote into the globals before jumping
; here - is set in the load image's copy of the resident part, and the
; copy-down at the end carries all of it to IO_SEG at once.  The
; resident routines it calls (enable_a20 and what that calls) run from
; the load image too, which is the same code.  Nothing in the resident
; part may JMP FAR IO_SEG:x before the copy-down; none of these do.
;
; Offset 0's JMP comes here, and after the copy-down offset 0 of the
; resident copy jumps into nothing.  Nothing enters the stub at
; IO_SEG:0000 - the boot sectors and BOOTCD.ASM jump to IO_LOAD_SEG.
;
; The protected-mode half follows cold_end in the file directly, with
; no padding, so its address in the load image is worked out from
; cold_end below (rm_pmload) and not from RMSTUB_SIZE.
;=====================================================================

;=====================================================================
; rm_main - cold start.  CS = IO_LOAD_SEG, DL = BIOS boot drive.
;=====================================================================
rm_main:
        cli
        mov     ax,cs
        mov     ds,ax
        xor     ax,ax
        mov     ss,ax
        mov     sp,RM_STACK_TOP
        sti

        mov     [v_bootdrv],dl          ; into the load image's globals,
                                        ; which the copy-down carries

        ; THE INTERRUPT MASK THE BIOS LEFT, before anything here touches
        ; the controllers: the lines it opened at POST are the ones its
        ; own code - and a SCSI card's ROM - will wait on.  pic_to_rm
        ; keeps them open on every trip back into the BIOS.
        in      al,PIC1_DATA
        mov     [v_biosimr],al
        in      al,PIC2_DATA
        mov     [v_biosimr+1],al

        ; A release build says NOTHING in real mode.  The stub's whole
        ; job is to get to protected mode, and the message that matters
        ; is the one printed on the other side, on a screen con_init
        ; has just cleared - so anything said here is a line the user
        ; watches scroll away.  The fatal paths below still speak: a
        ; machine that never reaches protected mode has no other voice.
IFDEF PMDOS_DEBUG
        mov     si,OFFSET msgBanner
        call    rputs
ENDIF

;--- refuse to run on anything below a 386 ---------------------------
        call    check386
        jnc     cpu_ok
        mov     si,OFFSET msg386
        jmp     rm_fatal
cpu_ok:

;--- A20 --------------------------------------------------------------
        call    enable_a20
        jnc     a20_ok
        mov     si,OFFSET msgA20
        jmp     rm_fatal
a20_ok:

;--- memory sizing ----------------------------------------------------
        call    get_e820
        call    get_extmem

;--- a hard disk image on a CD?  (GV_HDEMU, PMDOS.INC) ---------------
        cmp     byte ptr [v_bootdrv],80h
        jne     no_hdemu
        mov     ax,4B01h                ; El Torito: what are you emulating?
        mov     dl,80h
        mov     si,OFFSET v_edp         ; DS = CS; nothing uses it yet
        mov     byte ptr [v_edp],13h    ; the packet's size, which some
                                        ; BIOSes look at before filling it
        int     13h
        jc      no_hdemu
        mov     al,[v_edp+ET_MEDIA]
        and     al,0Fh
        cmp     al,ET_MEDIA_HD
        jne     no_hdemu
        cmp     byte ptr [v_edp+ET_DRIVE],80h
        jne     no_hdemu
        mov     byte ptr [v_hdemu],1
no_hdemu:

;--- unreal mode, so we can write above 1M while still in real mode ---
        call    go_unreal

;--- and move our own protected-mode half up there --------------------
; It arrived directly behind cold_end because that is how the boot
; sector reads a file.  From here on it lives at IO_PM_BASE, and the
; far JMP at the end of this routine goes there.
;
; Source and destination both go through FS: unreal mode widened that
; one descriptor and no other, so DS still cannot reach past 64K and
; a plain "mov eax,[esi]" with ESI = 22000h would read the wrong
; sixteen bytes rather than fault - the worst possible failure.
;
; Blitting a fixed IO_PM_MAX rather than the real length copies some
; trailing rubbish, which costs nothing; the alternative is teaching
; two boot sectors to pass a file size down.
        mov     esi,rm_pmload
        mov     edi,IO_PM_BASE
        mov     cx,IO_PM_MAX / 4
.ERRE   (IO_PM_MAX / 4) LE 0FFFFh, <the blit's count no longer fits in CX>
rm_pmblit:
        mov     eax,fs:[esi]
        mov     fs:[edi],eax
        add     esi,4
        add     edi,4
        loop    rm_pmblit

;--- load PMDOS.SYS to DOS_BASE --------------------------------------
IFDEF PMDOS_DEBUG
        mov     si,OFFSET msgLoadDos
        call    rputs
ENDIF
        call    load_dos
IFDEF PMDOS_DEBUG
        mov     si,OFFSET msgOK
        call    rputs
ENDIF

;--- get out of the transient program area ----------------------------
; The resident 4K goes down to IO_SEG, globals and all, and this part
; stays behind.  A hundred kilobytes of conventional memory rides on
; it: staying at 20000h would put the stub squarely in the middle of
; what a DOS program wants to be one contiguous block.
        cli
        mov     ax,IO_SEG
        mov     es,ax
        xor     si,si
        xor     di,di
        mov     cx,RMSTUB_SIZE / 2
        cld
        rep     movsw

;--- into protected mode for good -------------------------------------
; gdtr names the GDT at IO_BASE + GDT_OFF, which is there now; the far
; JMP is to a flat selector, so it does not matter that CS is still
; IO_LOAD_SEG and not IO_SEG when it is taken.
        lgdt    fword ptr [gdtr]
        mov     eax,cr0
        or      eax,1
        mov     cr0,eax

        db      66h,0EAh                ; JMP FAR SEL_CODE32:IO_PM_BASE
        dd      IO_PM_BASE
        dw      SEL_CODE32

;=====================================================================
; check386 - CF set if this is a 286 or older.
;
; On an 8086 bits 12-15 of FLAGS are always set; on a 286 in real mode
; they are always clear.  Only a 386+ lets us change them.
;=====================================================================
check386:
        pushf
        pop     ax
        mov     cx,ax
        and     ax,0FFFh
        push    ax
        popf
        pushf
        pop     ax
        and     ax,0F000h
        cmp     ax,0F000h
        je      c386_no                 ; stuck set -> 8086/8088
        or      cx,0F000h
        push    cx
        popf
        pushf
        pop     ax
        and     ax,0F000h
        jz      c386_no                 ; stuck clear -> 286
        clc
        ret
c386_no:
        stc
        ret

;=====================================================================
; get_e820 - collect the INT 15h/E820 memory map at linear MEMMAP.
;=====================================================================
get_e820:
        push    es
        xor     ax,ax
        mov     es,ax
        mov     di,MEMMAP
        xor     ebx,ebx
        mov     dword ptr [v_e820cnt],0
e820lp:
        mov     eax,0E820h
        mov     edx,534D4150h           ; 'SMAP'
        mov     ecx,24
        int     15h
        jc      e820end
        cmp     eax,534D4150h
        jne     e820end
        or      ecx,ecx
        jz      e820nxt
        inc     dword ptr [v_e820cnt]
        add     di,24
e820nxt:
        cmp     dword ptr [v_e820cnt],MEMMAP_MAX
        jae     e820end
        or      ebx,ebx
        jnz     e820lp
e820end:
        pop     es
        ret

;=====================================================================
; get_extmem - extended memory size in KB into v_memkb, and the
;              usable top of memory into v_memtop.
;
; THREE WAYS OF ASKING, NEWEST FIRST, and the carry flag is cleared
; before each because a BIOS is entitled to leave it alone.  A 486's
; Award BIOS answers AH=88h with the right count and the caller's own
; CF handed back untouched; this routine used to arrive there with CF
; still set from the E801h call that BIOS refuses, took the answer for
; a failure, and sized an 18MB machine at 0K extended - the arena was
; then the slack under the kernel and MEM showed 763K free.
;
; E820 is asked first when the BIOS gave a map, and the answer is the
; end of the USABLE region that 1MB is in.  That is the only one of
; the three that knows about a hole at 15MB: E801h reports the memory
; either side of it as two numbers this routine would have to add,
; and the arena is one block that cannot skip a megabyte.
;=====================================================================
get_extmem:
        push    es
        cmp     dword ptr [v_e820cnt],0
        je      ext_e801
        xor     ax,ax
        mov     es,ax
        mov     di,MEMMAP
        mov     ecx,[v_e820cnt]
ext_maplp:
        cmp     dword ptr es:[di+16],1          ; usable RAM?
        jne     ext_mapnext
        cmp     dword ptr es:[di+4],0           ; below 4GB, whole entry
        jne     ext_mapnext
        cmp     dword ptr es:[di+12],0
        jne     ext_mapnext
        mov     eax,es:[di]                     ; base
        cmp     eax,HMA_BASE
        ja      ext_mapnext                     ; starts above 1MB
        add     eax,es:[di+8]                   ; end
        jc      ext_mapnext                     ; wraps past 4GB
        cmp     eax,HMA_BASE
        jbe     ext_mapnext                     ; ends at or below 1MB
        sub     eax,HMA_BASE
        shr     eax,10                          ; -> KB above 1MB
        jmp     short ext_store
ext_mapnext:
        add     di,24
        loop    ext_maplp
        ; a map with no usable region at 1MB is no map at all

ext_e801:
        xor     ecx,ecx
        xor     edx,edx
        clc
        mov     ax,0E801h
        int     15h
        jc      ext_88
        ; some BIOSes answer in CX/DX rather than AX/BX
        jcxz    ext_ax
        mov     ax,cx
        mov     bx,dx
ext_ax:
        movzx   eax,ax                  ; KB between 1M and 16M
        movzx   ebx,bx                  ; 64K blocks above 16M
        shl     ebx,6                   ; -> KB
        add     eax,ebx
        jnz     ext_store               ; CF clear and nothing counted is
                                        ; a BIOS that never heard of it

ext_88:
        xor     ax,ax
        clc
        mov     ah,88h                  ; ancient fallback, caps at 64M
        int     15h
        jc      ext_88cf
        movzx   eax,ax
        jmp     short ext_store
ext_88cf:
        ; CF set: an error only if AH says so (80h invalid, 86h not
        ; supported) - otherwise it is the caller's own flag coming back
        cmp     ah,80h
        je      ext_none
        cmp     ah,86h
        je      ext_none
        movzx   eax,ax
        jmp     short ext_store
ext_none:
        xor     eax,eax

ext_store:
        mov     [v_memkb],eax
        shl     eax,10                  ; KB -> bytes
        ; HMA_BASE, NOT DOS_BASE.  Extended memory starts at 1MB, and
        ; this said DOS_BASE only because the kernel used to be loaded
        ; there - the two constants had the same value and one of them
        ; was standing in for the other.  Moving the kernel up 64K to
        ; free the HMA made v_memtop 64K too high, which put the top of
        ; the arena past the end of RAM: the end-of-arena header was
        ; written into nothing, read back as rubbish, and every walk of
        ; the chain ran off the end.  Harmless-looking until paging
        ; arrived, at which point running off the end is a page fault.
        add     eax,HMA_BASE
        mov     [v_memtop],eax
        pop     es
        ret

;=====================================================================
; go_unreal - give FS a 4G limit so real-mode code can store above 1M.
;=====================================================================
go_unreal:
        push    eax
        cli
        lgdt    fword ptr [cold_gdtr]   ; the load image's GDT: the
                                        ; resident one is not down yet
        mov     eax,cr0
        or      al,1
        mov     cr0,eax
        jmp     short gu1               ; flush the prefetch queue
gu1:
        mov     ax,SEL_DATA32
        mov     fs,ax                   ; descriptor cache keeps limit 4G
        mov     eax,cr0
        and     al,0FEh
        mov     cr0,eax
        jmp     short gu2
gu2:
        sti
        pop     eax
        ret

;=====================================================================
; load_dos - find PMDOS.SYS in the boot volume's root directory and
;            copy it to DOS_BASE, following its cluster chain.
;
; The chain walking, the FAT12/16/32 arithmetic and the BIOS reads all
; come from FATLOAD.INC, the same code the hard-disk stage 2 uses to
; load us.  Nothing on any volume has to be contiguous.
;
; Clusters are staged through LD_BUF (below 1M, where the BIOS can
; reach) and then blitted above 1M through the unreal-mode FS
; descriptor, which has to be re-armed after every INT 13h because
; some BIOSes restore FS from the real-mode value on the way out.
;=====================================================================
load_dos:
        cmp     byte ptr [v_cdboot],0   ; a CD start: BOOTCD.ASM read
        jne     ld_cdboot               ; PMDOS.SYS and set v_dossize, as
                                        ; there is no FAT here to walk
        push    es

        mov     al,[v_bootdrv]
        mov     [fl_drive],al
        call    fl_init

        mov     si,OFFSET dosname
        call    fl_find
        jc      ld_missing

        mov     eax,[fl_size]
        mov     [v_dossize],eax

        mov     edi,DOS_BASE            ; FS-relative destination
        mov     eax,[fl_clus]
ld_loop:
        cmp     eax,2
        jb      ld_done
        cmp     eax,[fl_eoc]
        jae     ld_done

        ; A RUN OF CLUSTERS AT A TIME: the ones that follow one another
        ; on the disk, as a file copied onto an empty disk's do, are read
        ; as one piece, so fl_read can ask the BIOS for a track at once
        push    eax                     ; the run's first cluster
        mov     ecx,eax                 ; ECX = its last, so far
ld_run:
        mov     eax,ecx
        call    fl_next                 ; EAX = the cluster after it
        inc     ecx
        cmp     eax,ecx
        je      ld_run
        mov     [ld_next],eax           ; where the chain goes after it
        pop     eax
        sub     ecx,eax                 ; ECX = the clusters in the run
        call    fl_c2l                  ; EAX = the run's first sector
        mov     [ld_lba],eax
        mov     eax,[fl_spc]
        mul     ecx
        mov     [ld_left],eax

;--- a cluster AT A TIME WAS THE BUG ---------------------------------
; This read fl_spc sectors into XFER_BUF, which is XFER_SIZE - 8K -
; and said nothing about what happens when a cluster is bigger than
; that.  Nothing did, for eight releases, because MKDISK could only
; build 1K-cluster images and every test disk had one.  A volume with
; 16K clusters (which is what FORMAT lays down on anything over about
; 512MB) overran the staging buffer by 8K into the memory just above
; it, and PM-DOS booted off a kernel image that had been written over
; while it was being loaded: exception 0E at DOS_BASE+15, every time.
;
; The cluster is now moved in pieces the size of the buffer, so the
; buffer bounds the transfer rather than the cluster size doing it -
; the same rule bio_loop in BLOCK.INC already followed.
;
; The buffer is LD_BUF now, not XFER_BUF: 64K, where XFER_BUF's 8K
; split every 18-sector track of a diskette into two BIOS calls, and
; the copy above 1M after each piece cost the disk a turn.
;---------------------------------------------------------------------
.ERRE   (IO_LOAD_SEG * 16 + 2000h + IO_PM_MAX) LE LD_BUF, <PMIO.SYS can now reach LD_BUF as it loads>
.ERRE   (LD_BUF AND 0FFFFh) EQ 0, <LD_BUF has to start a 64K block>
ld_chunk:
        mov     ecx,[ld_left]
        cmp     ecx,LD_BUFSIZE / 512
        jbe     ld_cap
        mov     ecx,LD_BUFSIZE / 512
ld_cap:
        mov     [ld_this],ecx
        mov     eax,[ld_lba]
        push    es
        mov     bx,LD_BUFSEG            ; stage it below 1M
        mov     es,bx
        xor     bx,bx
        call    fl_read
        pop     es
        jc      ld_diskerr

        call    go_unreal               ; INT 13h may have cost us FS

        mov     ecx,[ld_this]           ; blit the piece past 1M
        shl     ecx,7                   ; sectors * 512 / 4 = dwords
        push    ds
        mov     ax,LD_BUFSEG
        mov     ds,ax
        xor     si,si
ld_blit:
        lodsd
        mov     fs:[edi],eax
        add     edi,4
        loop    ld_blit
        pop     ds

        mov     eax,[ld_this]
        add     [ld_lba],eax
        sub     [ld_left],eax
        jnz     ld_chunk

IFDEF PMDOS_DEBUG
        mov     al,'.'                  ; crude progress indicator
        call    rputc
ENDIF
        mov     eax,[ld_next]
        jmp     ld_loop

ld_done:
        ; LD_BUF IS CLEARED ON THE WAY OUT.  It is conventional memory a
        ; DOS box is given later, and the last piece of PMDOS.SYS left in
        ; it was found there: SFTSCAN took a file name in it for one of
        ; DOS's.  XFER_BUF never showed this, being written over later.
        mov     ax,LD_BUFSEG
        mov     es,ax
        xor     di,di
        xor     eax,eax
        mov     cx,LD_BUFSIZE / 4
        cld
        rep     stosd
        pop     es
ld_cdboot:
        ret

ld_diskerr:
        mov     si,OFFSET msgDisk
        jmp     rm_fatal
ld_missing:
        mov     si,OFFSET msgNoDos
        jmp     rm_fatal

;=====================================================================
        INCLUDE FATLOAD.INC

;=====================================================================
; Console helpers (BIOS teletype - real mode only)
;=====================================================================
rputs:
        push    ax
        push    si
rputs1:
        lodsb
        or      al,al
        jz      rputs2
        call    rputc
        jmp     short rputs1
rputs2:
        pop     si
        pop     ax
        ret

rputc:
        push    ax
        push    bx
        mov     ah,0Eh
        mov     bx,0007h
        int     10h
        pop     bx
        pop     ax
        ret

rm_fatal:
        call    rputs
        mov     si,OFFSET msgHalt
        call    rputs
rmf1:
        hlt
        jmp     short rmf1

;=====================================================================
; Messages and scratch
;=====================================================================
IFDEF PMDOS_DEBUG
; No version number here: this file cannot see PMDOS_MINOR as text, so
; a literal one only ever goes stale (it sat at v0.11 through four
; releases).  The kernel banner carries the version; this says who is
; speaking.
msgBanner   db  13,10,'PM-DOS PMIO.SYS',13,10,0
ENDIF
msg386      db  'A 386 or better is required',0
msgA20      db  'Cannot enable A20',0
msgNoDos    db  'PMDOS.SYS not found',0
msgDisk     db  'Disk error',0
IFDEF PMDOS_DEBUG
msgLoadDos  db  'Loading PMDOS.SYS',0
msgOK       db  ' ok',13,10,0
ENDIF
msgHalt     db  13,10,'System halted.',13,10,0

dosname     db  'PMDOS   SYS'   ; 8.3 padded to exactly 11 bytes

ld_lba      dd  0                       ; load_dos: the piece being moved
ld_left     dd  0                       ; sectors of this run to go
ld_next     dd  0                       ; the cluster after the run
ld_this     dd  0                       ; sectors in the piece in hand

; (the loader's own state lives in FATLOAD.INC)

; The GDT go_unreal loads: the same table, where the load image has it.
; Only SEL_DATA32 is used through it, whose base is 0, so the
; descriptors mean the same thing from either copy.
cold_gdtr   dw  GDT_ENTRIES * 8 - 1
            dd  IO_LOAD_BASE + GDT_OFF

;=====================================================================
; THE END OF IORM.BIN.  IOPM.BIN is concatenated straight onto it, so
; this is where the protected-mode half starts in the load image.
;=====================================================================
cold_end:
rm_pmload   EQU     IO_LOAD_BASE + (cold_end - rm_base)

_RM     ENDS
        END
