;=====================================================================
; IOPM.ASM - PMIO.SYS protected-mode body
;
; The second half of PMIO.SYS.  Linked as a raw binary based at
; IO_PM_BASE and concatenated onto IORM.BIN.  The stub's cold start
; blits it from wherever IORM.BIN ends (rm_pmload) to IO_PM_BASE, so
; everything here lands where the linker was told it would.
;
; The image starts with a JMP to the entry point and a table of service
; routine addresses at IO_PM_BASE+10h.  PMDOS.SYS calls into PMIO
; only through that table, so the two files never need to be linked
; against each other.
;
; Linked with:  wlink form raw bin option offset=0x200000
;=====================================================================
        .386P

        INCLUDE PMDOS.INC

_PM     SEGMENT USE32 PUBLIC 'CODE'
        ASSUME  CS:_PM, DS:_PM, ES:_PM, SS:_PM
        ORG     0

;=====================================================================
; Image header
;=====================================================================
        jmp     pm_entry                ; IO_PM_BASE + 00h

        ORG     10h
;---------------------------------------------------------------------
; Service table - must match the IOS_* equates in PMDOS.INC
;---------------------------------------------------------------------
svc_table:
        dd      con_out                 ; IOS_CONOUT
        dd      con_str                 ; IOS_CONSTR
        dd      kb_getchar              ; IOS_CONIN
        dd      kb_status               ; IOS_CONSTAT
        dd      con_cls                 ; IOS_CLS
        dd      con_setcur              ; IOS_SETCUR
        dd      con_getcur              ; IOS_GETCUR
        dd      blk_read                ; IOS_RDBLK
        dd      blk_write               ; IOS_WRBLK
        dd      rm_int                  ; IOS_REALINT
        dd      get_ticks               ; IOS_TICKS
        dd      blk_params              ; IOS_DRVPARM
        dd      set_vector              ; IOS_SETVEC
        dd      panic                   ; IOS_PANIC
        dd      v86_run                 ; IOS_V86RUN
        dd      v86_intctx              ; IOS_V86INT
        dd      pg_a20                  ; IOS_A20
        dd      pg_a20get               ; IOS_A20GET
        dd      blk_geo                 ; IOS_DRVGEO
        dd      con_getsize             ; IOS_SCRSIZE
        dd      pm3_sethook             ; IOS_PM3HOOK
        dd      exc_sethook             ; IOS_EXCHOOK
        dd      exc_clearnest           ; IOS_EXCCLEAR
        dd      nt_arm                  ; IOS_NULLTRAP
        dd      nt_get                  ; IOS_NULLGET
        dd      kb_boxreset             ; IOS_KBBOX
        dd      pg_map                  ; IOS_PGMAP
        dd      pg_umbprobe             ; IOS_UMBPROBE
        dd      kb_typematic            ; IOS_KBRATE
        dd      ata_config              ; IOS_ATACFG
        dd      ata_info                ; IOS_ATAINFO
        dd      rm_park         ; IOS_PARK
        dd      rm_unparkaddr   ; IOS_UNPARKADDR
        dd      cun_svcread     ; IOS_CDREAD
        dd      cun_svcinfo     ; IOS_CDINFO
        dd      cun_svcchg      ; IOS_CDCHG
        dd      cun_svcpkt      ; IOS_CDPKT
        dd      con_putcells    ; IOS_PUTCELLS
        dd      con_getcells    ; IOS_GETCELLS
        dd      con_curshape    ; IOS_CURSHAPE
        dd      ms_setup        ; IOS_MSINIT
        dd      box_hlt         ; IOS_MSHLT
        dd      ms_exit         ; IOS_MSEXIT
        dd      ms_r3chk        ; IOS_MSR3
        dd      ms_wakeq        ; IOS_MSWAKE
        dd      ms_inject       ; IOS_MSINJECT
        dd      ms_i15          ; IOS_MSI15
        dd      box_park        ; IOS_MSPARK
        dd      bsv_call        ; IOS_BUS
        dd      irq_hook        ; IOS_IRQHOOK
        dd      irq_unhook      ; IOS_IRQUNHOOK
        dd      pg_mapphys      ; IOS_MAPPHYS
        dd      bsv_init        ; IOS_BUSINIT
        dd      fpu_svc         ; IOS_FPU
        dd      fpy_svc         ; IOS_FLOPPY
        dd      plog_get        ; IOS_PROBELOG
        dd      cun_svcunit     ; IOS_CDUNIT
        dd      ata_model       ; IOS_ATAMODEL
        dd      pg_guard        ; IOS_PGPRES
        dd      usr_wok         ; IOS_USRWOK
        dd      sys_reboot      ; IOS_REBOOT
        dd      scs_svc         ; IOS_SCSI
        dd      vpc_boxirq      ; IOS_BOXIRQ
        dd      rm_freeze       ; IOS_RMFREEZE
        dd      acpi_svc        ; IOS_ACPI
        dd      kb_laysvc       ; IOS_KBLAYOUT
        dd      usb_svc         ; IOS_USB
        dd      tk_hook         ; IOS_TICKHOOK
        dd      tk_unhook       ; IOS_TICKUNHOOK
        dd      blk_bridge      ; IOS_BRGBLK
        dd      ahci_svc        ; IOS_AHCI
        dd      exc_report      ; IOS_EXCREP
        dd      v86_vmesvc      ; IOS_VME
        dd      blk_medium      ; IOS_DRVMEDIUM
        dd      ck_svc          ; IOS_CLOCK

;=====================================================================
; pm_entry - first instruction executed in 32-bit protected mode.
;
; Reached by a far JMP from the real-mode stub.  CS is SEL_CODE32,
; every other segment register is still holding real-mode garbage and
; interrupts are off.
;=====================================================================
pm_entry:
        mov     ax,SEL_DATA32
        mov     ds,ax
        mov     es,ax
        mov     fs,ax
        mov     gs,ax
        mov     ss,ax
        mov     esp,KSTACK_TOP
        cld

        call    con_init                ; clears the screen, so say it
IFDEF PMDOS_DEBUG                       ; again on the fresh one
        mov     esi,OFFSET msgPM
        call    con_str
ELSE
        mov     esi,OFFSET msgStart2
        call    con_str
ENDIF
        ; ...and when, for the startup keys: PMDOS waits until two
        ; seconds after this for a Shift or an F5 (cfg_keys in
        ; CONFIG.INC).  The clock is stopped until the STI below, so
        ; the two seconds are two seconds of the clock running.
        mov     eax,dword ptr ds:[BDA_TICKS]
        mov     dword ptr ds:[GV_BOOTTICK],eax
        mov     dword ptr [ck_bios],eax         ; and the count that goes on
        mov     dword ptr [ck_mono],eax         ; past midnight starts there

        call    idt_init
        lidt    fword ptr [pm_idtr]
        ; Paging before the TSS, and well before any DOS box: the
        ; identity map changes nothing anyone can see, but the sixteen
        ; entries it puts under the A20 gate are the only thing that
        ; stops a guest reading the 1MB wrap and finding kernel memory.
        call    pg_init
        call    nt_init                 ; and the null guard, which is four
                                        ; debug registers rather than the page
                                        ; the roadmap wanted - NULLTRAP.INC
                                        ; says why page zero cannot go
        call    v86_init                ; the TSS, before anything can fault
IFDEF DBG_LPT
        call    dbg_init                ; ...and the channel that is not the screen
ENDIF

        call    pic_init
        call    kb_init
        call    pci_init                ; before blk_init, which probes the
                                        ; disks and asks each one how it
                                        ; would rather be talked to
        call    irq_init                ; after pci_init: only a machine
                                        ; with a PCI bus has a register
                                        ; that says which lines are level
        call    usb_init                ; after pci_init: the controllers
                                        ; are on its table.  Nothing is
                                        ; driven until PMDOS says so
        call    fpu_init                ; after irq_init: on a 386 the
                                        ; coprocessor's errors are a line
        call    v86_vmeinit             ; after fpu_init, which asked CPUID:
                                        ; VME, if the processor has it and
                                        ; passes a box's worth of checks
        call    pnp_init                ; before blk_init: a sound card's
                                        ; IDE port is not there to be probed
                                        ; until it has been given an address
        call    blk_init
IFDEF PMDOS_DEBUG
        mov     esi,OFFSET msgATA
        call    con_str
        mov     eax,[ata_count]
        add     al,'0'
        call    con_out
        mov     esi,OFFSET msgATA2
        call    con_str
ENDIF

        sti
        mov     byte ptr [io_iwin],1    ; and the disk waits let it run
                                        ; (VTIMER.INC, IO_WINDOW)
        call    ms_init                 ; the mouse, with the clock running:
                                        ; a PS/2 one can take a second to
                                        ; answer a reset, and a serial one
                                        ; is found by waiting for it to talk
        call    ms_announce             ; and what it is on, if it is there

;--- sanity check PMDOS.SYS before handing over ----------------------
        mov     eax,dword ptr ds:[GV_DOSSIZE]
        or      eax,eax
        jnz     dos_ok
        mov     esi,OFFSET msgNoDos
        jmp     panic
dos_ok:
IFDEF PMDOS_DEBUG
        mov     esi,OFFSET msgStart
        call    con_str
ENDIF
        mov     eax,DOS_BASE
        jmp     eax

;=====================================================================
; set_vector - install a software interrupt handler.
;              AL = vector, EDI = handler.  Gate is DPL 3 so that
;              unprivileged code can INT it once we grow a ring 3.
;=====================================================================
set_vector:
        cmp     al,16                   ; the one vector that is also an
        je      fpu_setsoft             ; exception somebody can take
        push    edx
        mov     edx,edi
        mov     ah,0EEh
        call    set_gate
        pop     edx
        ret

;=====================================================================
; get_ticks - EAX = the 18.2 Hz tick counter maintained by IRQ 0.
;
; Straight out of the BIOS data area, which as of v0.32 is where that
; counter lives.  The kernel used to keep a private one that started
; at zero on boot while 40:6C stood still; there is now one clock, and
; this reads it.  It goes back to nothing at midnight: what times a wait
; by difference wants IOS_CLOCK, which follows it and goes on.
;=====================================================================
get_ticks:
        mov     eax,dword ptr ds:[BDA_TICKS]
        ret

;=====================================================================
; pic_init - remap the 8259s clear of the CPU exception vectors and
;            unmask only the timer and the keyboard.
;=====================================================================
pic_init:
        mov     al,11h                  ; ICW1: cascade, edge, ICW4 follows
        out     PIC1_CMD,al
        call    io_delay
        out     PIC2_CMD,al
        call    io_delay

        mov     al,IRQ_BASE             ; ICW2: vector bases
        out     PIC1_DATA,al
        call    io_delay
        mov     al,IRQ_BASE2
        out     PIC2_DATA,al
        call    io_delay

        mov     al,4                    ; ICW3: slave is wired to IR2
        out     PIC1_DATA,al
        call    io_delay
        mov     al,2
        out     PIC2_DATA,al
        call    io_delay

        mov     al,1                    ; ICW4: 8086 mode
        out     PIC1_DATA,al
        call    io_delay
        out     PIC2_DATA,al
        call    io_delay

        mov     al,byte ptr ds:[GV_PICMASK]     ; IRQ 0 and 1: ms_init adds
        out     PIC1_DATA,al                    ; the mouse to these later
        call    io_delay
        mov     al,byte ptr ds:[GV_PICMASK+1]
        out     PIC2_DATA,al
        ret

;---------------------------------------------------------------------
; io_delay - a short pause for 8259s and other slow ISA parts.
;---------------------------------------------------------------------
io_delay:
        push    eax
        in      al,80h
        in      al,80h
        pop     eax
        ret

;=====================================================================
; panic - print ESI and stop the machine for good.
;=====================================================================
panic:
        cli
        push    esi
        mov     esi,OFFSET msgPanic
        call    con_str
        pop     esi
        call    con_str
        mov     al,13
        call    con_out
        mov     al,10
        call    con_out
panic_hlt:
        hlt
        jmp     panic_hlt

;=====================================================================
; THE MONITOR'S FAST PATH (VM86.INC, v86_gpfast) is in every build but
; the ones that watch a box's traps one at a time: those want every trap
; to reach v86_fault, where they look.
IFNDEF V86_TRACE
IFNDEF V86_CALLS
IFNDEF V86_WATCH
IFNDEF V86_WATCHQ
IFNDEF DBG_LPT
IFNDEF HANG_E9
V86_FAST        EQU     1
ENDIF
ENDIF
ENDIF
ENDIF
ENDIF
ENDIF

        INCLUDE EXCEPT.INC
        INCLUDE IRQ.INC          ; after EXCEPT.INC: whose interrupt it is
        INCLUDE VPIC.INC         ; ...and the box, which is last in line
        INCLUDE VTIMER.INC       ; ...and its timer
        INCLUDE FPU.INC          ; the coprocessor, whose errors are one
        INCLUDE PAGING.INC
        INCLUDE NULLTRAP.INC
        INCLUDE VM86.INC
IFDEF DBG_LPT
        INCLUDE DBGSINK.INC      ; after VM86.INC: it reads the fault frame
ENDIF
        INCLUDE CONSOLE.INC
        INCLUDE KEYBD.INC
        INCLUDE PROBELOG.INC     ; before the probes that write it
        INCLUDE ISAPNP.INC       ; a Plug and Play card's IDE port
        INCLUDE MOUSE.INC
        INCLUDE RMCALL.INC
        INCLUDE PCI.INC
        INCLUDE IDEHOST.INC      ; after PCI.INC: a host's timing is in its
                                 ; configuration space
        INCLUDE ATA.INC
        INCLUDE ATAPI.INC        ; after ATA.INC: it is built on its transport
        INCLUDE CDUNIT.INC       ; the CD-ROM units, ATAPI and SCSI alike
        INCLUDE SCSI.INC         ; SCSI host adapters, and their buses
        INCLUDE AHA154X.INC      ; ...Adaptec and BusLogic
        INCLUDE NCR5380.INC      ; ...and a Pro Audio Spectrum's port
        INCLUDE BLOCK.INC
        INCLUDE FLOPPY.INC       ; after BLOCK.INC: they are the same drives
        INCLUDE AHCI.INC         ; ...and SATA disks, by the BIOS path until
                                 ; they are taken from it
        INCLUDE USB.INC          ; the USB controllers and their devices...
        INCLUDE UHCI.INC         ; ...Intel's controller
        INCLUDE OHCI.INC         ; ...everybody else's
        INCLUDE USBHID.INC       ; ...keyboards and mice, into KEYBD and MOUSE
        INCLUDE USBMSC.INC       ; ...and disks, into BLOCK
        INCLUDE VDS.INC          ; where a buffer physically is
        INCLUDE VDMA.INC         ; ...and the 8237, which needs to know
        INCLUDE BUS.INC          ; and the way in to all of it
        INCLUDE ACPI.INC         ; switching the power off

;=====================================================================
; Data
;=====================================================================
pm_idtr:
        dw      IDT_LIMIT
        dd      IDT_BASE


IFDEF PMDOS_DEBUG
msgPM       db  'PMIO: 32-bit protected mode entered',13,10,0
msgStart    db  'PMIO: starting PMDOS.SYS',13,10,0
msgATA      db  'PMIO: IDE disks found: ',0
msgATA2     db  ' (0 = BIOS INT 13h fallback)',13,10,0
ELSE
msgStart2   db  'Starting PM-DOS...',13,10,13,10,0
ENDIF
msgNoDos    db  'PMDOS.SYS was never loaded',0
msgPanic    db  13,10,'PMIO PANIC: ',0

; THE END OF THE IMAGE.  The stub blits IO_PM_MAX bytes whatever the
; file's length, and AHCI.INC keeps its tables in what is past here -
; so the image, 1K to align them and AHM_NEED must fit in IO_PM_MAX.
; (The x87 emulator was linked in between here and an IOPMEND.ASM for a
; day; it is X87EMU.SYS now, and the end is this file's again.)
; BUILD.CMD checks the same ceiling on the file, IOPMEND_MAX.
pm_end      LABEL BYTE
.ERRE   ((pm_end - svc_table) + 10h + 400h + AHM_NEED) LE IO_PM_MAX, <PMIO leaves no room for the AHCI tables>
IOPMEND_MAX     EQU     IO_PM_MAX - 400h - AHM_NEED
.ERRE   IOPMEND_MAX EQ 174080, <BUILD.CMD's ceiling on IOPM.BIN is out of date>

_PM     ENDS
        END
