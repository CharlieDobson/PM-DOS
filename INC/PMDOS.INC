;=====================================================================
; PMDOS.INC - Global constants for the PM-DOS 32-bit kernel
;
; Shared by BOOT.ASM, IORM.ASM, IOPM.ASM and PMDOS.ASM.
; Assembles with Open Watcom WASM 1.9 and MASM 6.1x.
;=====================================================================

IFDEF EXIT_TRACE
        INCLUDE XTRACE.INC              ; BUILD exittrace's markers
ENDIF

;---------------------------------------------------------------------
; Physical / linear memory map
;
;   00000000-000004FF   Real-mode IVT and BIOS data area
;   00000500-000005FF   DOS's communication area - the guest's
;   00000600-00000603   RMSAVE_ESP - the caller's 32-bit ESP
;   00000608-0000060D   RMRET    - 16:32 far pointer, thunk return address
;   00000610-0000063B   RMFRAME  - register frame for the PM->RM thunk
;   00000640-00000FFF   Real-mode stack (SS=0000, SP=1000) - 2.4K
;   00001000-00001FFF   PMIO.SYS real-mode stub (4K, fixed size)
;   00002000-00003FFF   XFER     - transfer buffer for BIOS disk I/O
;   00004000-000059CF   DOS data segment - the list of lists, the device
;                       headers, the swappable data area (SDA_OFF), the
;                       guest file table (GSFT_), the country tables
;                       (GNLS_) and the drive parameter blocks (GDPB_),
;                       BELOW the arena as in real DOS, and in MS-DOS
;                       5's layout (see DOSDATA)
;   000059D0-0009FFFF   the DOS box's transient program area, ending
;                       where the BIOS says conventional memory does
;   000A0000-000FFFFF   Video RAM and ROM
;   00100000-0010FFEF   the HMA, left empty for the A20 wrap
;   00110000-0017FFFF   PMDOS.SYS (448K reserved)
;   00180000-001C8FFF   page directory, 64 page tables, 8 device tables
;   001C9000-001E0FFF   the kernel's buffers (_KBSS), and a trace's after
;   00200000-0022FFFF   PMIO.SYS protected-mode body (192K reserved)
;   00230000-002307FF   IDT (256 gates)
;   00232000-00233FFF   Kernel stack (top = 00234000)
;   00234000-0023606B   TSS and its I/O permission bitmap
;   00238000-0023BFFF   a DPMI client's LDT, and the native ring-0 stack
;   00240000-....       DOS arena: every program's slot, the shell's
;                       included, 48h for the kernel, XMS, DPMI, EMS,
;                       the disk cache
;   top of memory       page tables for memory above 256MB, if any
;
; WHY THE FIRST MEGABYTE LOOKS LIKE THIS.  Everything that does not
; have to be below 1MB has been moved above it, because every byte
; down here is a byte a DOS program cannot have.  What is left is what
; genuinely cannot move: the IVT and BIOS data, a real-mode stack, the
; buffer the BIOS transfers disk sectors through (INT 13h cannot write
; above 1MB), and the real-mode half of PMIO that owns the switch into
; protected mode and the thunk back out of it.
;
; That is SIXTEEN KILOBYTES, and a 624K transient program area.  For
; comparison, DOS 6.22 with DOS=HIGH,UMB and everything loaded high
; reached about 620K and a plain one about 560K.
;
; The four items are each at their floor and it is worth writing down
; why, because the obvious next question is where the last 16K went:
;
;   1.25K  IVT and BIOS data area.  Fixed by the hardware.
;   0.25K  DOS's communication area at 500h.  Not ours: see RMFRAME.
;   0.06K  the thunk's register frame, at 600h.
;   2.4K   the real-mode stack.  Every BIOS call the kernel makes runs
;          on it, with IRQs enabled, so the timer and keyboard ISRs
;          nest on it too.  It could be cut to 1K; the 1.4K saved is
;          not worth being the reason a BIOS with deep INT 13h
;          extensions scribbles on the IVT.
;   4K     the stub.  Was 8K, which was a round number and not a
;          measurement: the code is 2076 bytes, the GDT is at 0C00h
;          and the globals at 0F00h, so 4K holds all of it with a
;          kilobyte to grow into.
;   8K     XFER.  16 sectors, which is one full track of a 1.44M
;          floppy less two.  Halving it would buy 4K and cost an extra
;          INT 13h per track on every floppy read; hard disks go
;          through the kernel's own ATA driver and never touch it.
;
; BOOT-ONLY SCRATCH LIVES INSIDE THE TPA, at 4000h-48FFh: the FAT
; window, the directory sector and the E820 table are used while the
; kernel is being loaded and are dead before the first DOS program
; exists.  Putting them below the TPA would have cost 2.25K of real
; memory forever to hold something nothing ever reads again.
;---------------------------------------------------------------------

;---------------------------------------------------------------------
; Where PMIO is loaded, and where it ends up - two different places.
;
; A 512-byte boot sector can do one simple thing: read the file into
; one segment.  So it drops all of PMIO.SYS at IO_LOAD_SEG and jumps
; there, and the stub then puts itself where it actually wants to be -
; its cold start runs where it was loaded, blits the protected-mode
; half to IO_PM_BASE above 1MB, and last of all copies the resident 4K
; down to IO_SEG; the cold start itself is left behind.  The boot
; sector never needs to know any of that.
;---------------------------------------------------------------------
IO_LOAD_SEG     EQU     2000h                   ; where the boot loader puts it
IO_LOAD_BASE    EQU     00020000h
RMSTUB_SIZE     EQU     00001000h               ; the stub's resident part is
                                                ; exactly 4K; IORM.BIN is that
                                                ; and the cold start after it

IO_SEG          EQU     0100h                   ; where the stub lives for good
IO_BASE         EQU     00001000h               ; PMDOS.386 has it too: see
                                                ; the note above BRG_SIGVAL
IO_PM_BASE      EQU     00200000h               ; and its 32-bit half, above 1M
IO_PM_MAX       EQU     00030000h               ; how much of it is blitted up:
                                                ; 192K since the x87 emulator
                                                ; and the AHCI tables left it
                                                ; 10K (128K since USB)
IO_LIMIT        EQU     IO_PM_BASE + IO_PM_MAX  ; PMIO must not grow past here
                                                ; - and the IDT, the TSS, the
                                                ; kernel stacks and the arena
                                                ; are placed from it, so this
                                                ; is the one number to change

;---------------------------------------------------------------------
; THE FIRST 64K ABOVE 1MB IS LEFT EMPTY ON PURPOSE.  It is the HMA -
; the only part of extended memory a 16-bit segment:offset can reach,
; since FFFF:FFFF comes out at 10FFEFh and no further - and the whole
; A20 story is about what a program finds there.  The kernel used to
; live at exactly this address, which meant a DOS box writing to
; FFFF:0010 scribbled on PMDOS.SYS, and it meant the A20 wrap could
; never be emulated: aliasing these pages back down to zero would have
; unmapped the kernel from under itself.  So the kernel starts one
; 64K block higher and this range belongs to the guest.
;---------------------------------------------------------------------
HMA_BASE        EQU     00100000h               ; where extended memory starts
HMA_PAGES       EQU     16                      ; 64K: all a 16-bit far
                                                ; pointer can reach past 1MB
DOS_BASE        EQU     00110000h               ; PMDOS.SYS load address
DOS_LIMIT       EQU     00180000h               ; and it must end below this -
                                                ; PG_DIR, spelled out because
                                                ; a forward EQU is not a value
                                                ; to wasm, it is an error
                                                ; (checked below PG_DIR)
; 448K, AND NOT 192K, SINCE THE SHELL LEFT.  The interpreter had a
; fixed 256K slot at 140000h until 2026-10-31, right above this, and
; could never grow past it: DIR /O sorted 960 names and no more.  It
; takes a slot out of the arena now, as every other program does, and
; the kernel has the range up to the page tables.

;---------------------------------------------------------------------
; Paging, and it is here for ONE reason: to make the A20 gate honest.
;
; The map is the identity everywhere - linear IS physical, as it has
; been since the beginning, and every address in this file still means
; what it says.  The only entries that ever change are the sixteen
; covering the HMA: with A20 on they point at themselves, and with A20
; off they point at 0-FFFFh, which is the 1MB wrap an 8086 had for
; free and every DOS program written before 1985 relied on.  Sixteen
; page table entries is the entire emulation.
;
; PG_MAXTAB tables of 4MB each live here, at a fixed address, and map
; the first 256MB.  Memory above that is mapped by tables pg_hiram
; puts at the top of memory, below which GV_MEMTOP is lowered, so the
; arena reaches the whole machine (below 4GB) and never a table.
;
; THEY ARE WHERE THE TRANSIENT SLOT USED TO BE.  Until v0.62 a native
; program ran in a fixed 512K slot at 180000h and these sat above PMIO
; at 220000h, with the arena after them; every program has a slot out
; of the arena now, so that half megabyte was nobody's.  The directory,
; the tables and the kernel's buffers below are 388K of it, and the
; arena starts at 220000h - which is 388K more arena, and on a 4MB
; machine the difference between one nested program and two.
;---------------------------------------------------------------------
PG_DIR          EQU     00180000h               ; page directory, 4K
IF DOS_LIMIT NE PG_DIR
        .ERR    <DOS_LIMIT is the page directory: PMDOS.SYS runs up to it>
ENDIF
PG_TABS         EQU     00181000h               ; the page tables follow it
PG_MAXTAB       EQU     64                      ; 64 * 4MB = 256MB in fixed tables
PG_MAXLIN       EQU     PG_MAXTAB * 00400000h
; DEVICE MEMORY is the one thing above that ceiling anybody needs: a PCI
; card's registers and a frame buffer sit wherever the BIOS put them,
; which is nearly always in the last gigabyte.  It is mapped where it
; IS - the identity again, so a linear address is still a physical one
; up there - four megabytes at a time and only when asked (pg_mapphys).
; A processor with 4MB pages needs a directory entry and nothing else;
; one without takes a table from this pool, and when the pool is empty
; the answer is no.
PG_DEVTAB       EQU     8                       ; 8 * 4MB of device memory
PG_DEVTABS      EQU     PG_TABS + PG_MAXTAB * 1000h
PG_TOP          EQU     PG_DEVTABS + PG_DEVTAB * 1000h
; THE FIRST MEGABYTE AS THE BUS HAS IT, at the top of the 4GB.  Upper
; memory that a UMB or the EMS frame has been put over is RAM at its own
; address from then on, and a card's memory decoded there - a shared-
; memory network card's window, switched on by its driver long after
; the UMB probe found the address empty - can no longer be reached
; there.  pg_mapphys hands such a driver PG_LOWALIAS + the address
; instead: the last directory entry, made once from the pool, maps the
; first megabyte uncached and nothing else.  It costs the top 4MB, which
; is the BIOS flash's and nothing PM-DOS maps.
PG_ALIASDIR     EQU     1023                    ; the directory entry
PG_LOWALIAS     EQU     PG_ALIASDIR * 00400000h ; FFC00000h
PG_ALIASPDE     EQU     PG_DIR + PG_ALIASDIR * 4 ; where its entry is
PG_NOCACHE      EQU     18h                     ; PCD and PWT: the 486 on
; Present, writable, and USER.  The user bit is not optional and its
; absence is not a security setting: V86 code runs at CPL 3, so a
; supervisor-only page is a page a DOS box cannot execute from, and
; the first guest instruction after paging went in took a page fault
; on its own entry point.
PG_PRESENT      EQU     7                       ; present + writable + user

; BUT THE KERNEL'S OWN PAGES ARE NOT WRITABLE FROM RING 3.  The guest's
; arithmetic stops at 10FFEFh and a native program's segment stops at
; its slot, but a DPMI client builds its own descriptors - base 0 and
; a 4GB limit is how every flat-model extender runs - and nothing about
; a descriptor can be refused without refusing those.  So the page
; says it instead: pg_protect clears this bit on every page the kernel
; lives in (KPROT_* below), and a ring-3 write to one is a page fault
; in the program that made it.  Ring 0 is not affected - CR0.WP is
; clear, so a supervisor write ignores the bit - and neither are the
; processor's own accesses to the GDT, the IDT, the TSS and the ring-0
; stacks, which are supervisor accesses whatever CPL is running.
;
; READ-ONLY AND NOT SUPERVISOR-ONLY, because reading the kernel harms
; nothing and some things must: the floppy table vector 1Eh points at
; (GV_FDPT) is read by the BIOS, a DPMI client executes the host's
; default vector stubs in PMDOS.SYS, and a DOS memory scanner reads
; every byte of the first megabyte.
;
; THE KERNEL WRITING ON A PROGRAM'S BEHALF IS NOT STOPPED BY THIS, for
; the same reason ring 0 is not: an interrupt frame the monitor pushes
; onto a guest's stack is a supervisor write.  usr_wok (PAGING.INC) is
; the question every such write has to ask first.
PG_WRITABLE     EQU     2

; THE KERNEL'S BIG BUFFERS ARE HERE AND NOT IN PMDOS.SYS.  A sector, a
; cluster, CONFIG.SYS and the CD readers' blocks hold nothing until
; something is read into them, and as "dup(0)" in a raw binary they
; were 62K of the 192K there was between DOS_BASE and the shell's slot.
; They are a segment of their own, _KBSS, which the link puts at
; KBSS_BASE and leaves out of the file; dos_entry clears it, because
; nothing loads it.  The labels are still labels and the code that
; uses them is what it was.
;
; KBSS_BASE IS ON BUILD.CMD'S WLINK LINE AS WELL, as a number.
; dos_entry compares the two and stops the boot if they differ.
;
; WHAT MAY NOT GO THERE is anything with a value, which would make the
; link write a megabyte of file to reach it, and anything that is part
; of a block copied whole - fat_buf and fatsec_buf are inside vol_state
; and stay in the image for that reason.
KBSS_BASE       EQU     PG_TOP
KBSS_LEN        EQU     00018000h       ; 96K: 31K of buffers, the 32K
                                        ; cluster buffer, SHARE's 16K of
                                        ; locks, and room

; THE ISA DMA BOUNCE BUFFER (IO\VDMA.INC).  A DOS box that programs the
; 8237 with a buffer the controller cannot reach as it stands - upper
; memory, the page frame, anything above 16MB or across a 64K line - is
; given this instead and the data is copied.  Below 16MB, identity
; mapped, and inside one 128K block, so that neither a byte channel's
; 64K nor a word channel's 128K line runs through it.
DMA_BUF         EQU     KBSS_BASE + KBSS_LEN

; THE TRACE'S BUFFERS FOLLOW, in a kernel built to trace, and are not
; in PMIO: they are 40K of nothing, and assembled into the image they
; put it over the 64K the stub blits.  The bounce buffer is halved in
; such a kernel to leave them room.
IFDEF DBG_LPT
DMA_BUFLEN      EQU     00004000h
DBG_MEM         EQU     DMA_BUF + DMA_BUFLEN    ; IO\DBGSINK.INC divides it up
DBG_MEMLEN      EQU     0000A000h
ELSE
DMA_BUFLEN      EQU     00008000h
ENDIF
.ERRNZ  (DMA_BUF XOR (DMA_BUF + DMA_BUFLEN - 1)) AND 0FFFE0000h, <the DMA bounce buffer crosses a 128K line>
.ERRE   (DMA_BUF + DMA_BUFLEN) LE 01000000h, <the DMA bounce buffer is not below 16MB>

; ALL OF THAT HAS TO END BELOW SCSI_BUF, the 64K under IO_PM_BASE - or
; below BIOS_IVT, the 1K under that - and does: at 1E9000h, or 1EF000h
; with the trace's buffers.  The arena
; starts above PMIO, the IDT, the TSS and the two ring-0 stacks, which
; take the 64K at IO_LIMIT - the same for every build, so nothing has to
; be assembled to agree.  (The arena was at 220000h until the USB
; drivers took PMIO past 64K, and at 230000h until the x87 emulator took
; IO_PM_MAX to 192K.  Each time everything above PMIO moved up by 64K,
; and now it follows IO_LIMIT by itself.)
ARENA_BASE      EQU     IO_LIMIT + 10000h       ; start of the DOS memory arena:
                                                ; 240000h

;---------------------------------------------------------------------
; WHERE A CALLER'S BUFFER MAY NOT BE.
;
; Every pointer that arrives at INT 21h came from somebody else - a
; DOS box's segment:offset, a DPMI client's selector:offset, a native
; program's slot offset - and each of the three bridges checks that a
; pointer is one its own caller could have meant.  What none of them
; can check is the LENGTH, because a length is not a pointer: a read
; of FFFFh bytes into FFFF:FF00 begins inside the guest's own
; megabyte and ends sixty kilobytes inside PMDOS.SYS.
;
; So the length-carrying calls ask buf_ok, and the rule it enforces is
; deliberately NOT "this belongs to the caller" - it is "this is not
; OURS".  Which program's memory a DOS program corrupts is DOS
; behaving normally and always was; what cannot be allowed is the
; kernel being overwritten while it is running the very call doing the
; overwriting, because the transfer then reports success and the
; machine dies somewhere else entirely with nothing to point at.  That
; is the same argument i13_bufok was written for in v0.27, one API
; further up.
;
; Three ranges, and the gaps between them are deliberate.  The IVT, the
; BIOS data area and DOS's area at 500h are the guest's to ruin, as they are
; on a real machine; so is the DOS data segment at 4000h, which holds
; the list of lists and which a program is invited to read.  The slots
; out of the arena - the shell's among them - are a PROGRAM's memory
; and not the kernel's, and their owners pass pointers into them all
; day - r3_xlat bounds those, and it is the only thing that can, since
; one slot's pointer is another slot's trespass.
;
; buf_ok asks the page tables as well (IOS_USRWOK), which is what
; covers the A20 alias of these, guard pages, and the page tables
; pg_hiram puts at the top of a machine with more than 256MB.
;---------------------------------------------------------------------
KBUF_LO1        EQU     00000600h       ; the thunk's register frame, the
KBUF_HI1        EQU     00004000h       ; real-mode stack, the stub, XFER
KBUF_LO2        EQU     DOS_BASE        ; PMDOS.SYS itself
KBUF_HI2        EQU     DOS_LIMIT
KBUF_LO3        EQU     PG_DIR          ; the page tables, the kernel's
KBUF_HI3        EQU     ARENA_BASE      ; buffers at KBSS_BASE, PMIO, the
                                        ; IDT, the TSS and the kernel stacks

; THE PAGES RING 3 MAY NOT WRITE (see PG_WRITABLE) are the same ranges
; at page granularity, which costs the first one its first page: the
; IVT and the BIOS data area share page 0 with the thunk's frame and
; the real-mode stack, and a DOS program has to be able to write the
; IVT.  What is left on page 0 is scratch the kernel fills before each
; use, and buf_ok still refuses it to a length.  The hiram tables are
; the fourth range here too.
KPROT_LO1       EQU     IO_BASE         ; the stub, the GDT, the globals,
KPROT_HI1       EQU     KBUF_HI1        ; XFER
KPROT_LO2       EQU     KBUF_LO2
KPROT_HI2       EQU     KBUF_HI2
KPROT_LO3       EQU     KBUF_LO3
KPROT_HI3       EQU     KBUF_HI3

;---------------------------------------------------------------------
; UPPER MEMORY.  The region between the top of conventional memory and
; the system BIOS, and the only part of the first megabyte that was
; never anybody's to begin with.
;
; A0000h-BFFFFh is the display and is left alone: writing a test
; pattern into the frame buffer to find out whether it is there is a
; test that succeeds and is still wrong.  F0000h-FFFFFh is the system
; BIOS, which the V86 monitor reflects every unclaimed interrupt to.
; What is left is C0000h-EFFFFh, and on most machines most of it is
; not decoded by anything at all.
;
; THE PAGE TABLES ARE WHY THIS IS WORTH DOING HERE.  A real-mode DOS
; can only hand out upper memory that some chipset has already been
; persuaded to put RAM behind, which is what made EMM386 and the
; imitators of it necessary; PM-DOS is already paging, so a linear
; address nothing decodes can simply be pointed at a physical page out
; of the arena.  Upper memory stops being a scarce accident of the
; hardware and becomes ordinary memory that happens to live at an
; address a real-mode program can reach.
;
; The scan is in 4K pages because that is the granularity a page table
; entry has.  UMB_MAXRUN caps how many separate runs the chain will
; describe: every run costs a system-owned filler block in front of it
; to keep the chain contiguous, and a machine whose upper memory comes
; in nine pieces has nothing useful in any of them.
;---------------------------------------------------------------------
UMB_SCAN_LO     EQU     000C0000h       ; first page that may be offered
UMB_SCAN_HI     EQU     000F0000h       ; one past the last
UMB_SCAN_PAGES  EQU     (UMB_SCAN_HI - UMB_SCAN_LO) / 1000h
UMB_MAXRUN      EQU     8               ; separate runs the chain describes

; What pg_umbprobe writes in the byte belonging to each page.
UMBP_TAKEN      EQU     0               ; something is there: a ROM, adapter
                                        ; RAM, or a device that answered
UMBP_RAM        EQU     1               ; writable memory already at that
                                        ; address - usable as it stands
UMBP_EMPTY      EQU     2               ; nothing decodes it: usable once a
                                        ; page has been mapped underneath

;---------------------------------------------------------------------
; The callback block - one paragraph of guest-visible memory that the
; monitor watches the address of.
;
; Offset 0 is XMS; the rest were free for whatever else needed a way
; into the kernel from real mode without claiming an interrupt vector.
; Each entry is HLT followed by RETF, and the VM loop tells a service
; call from a program that really halted by the address the HLT was
; executed at.
;
; THE XMS ENTRY STARTS WITH HIMEM'S FIVE BYTES, a short jump over three
; NOPs, and its HLT is where that jump lands (2026-11-28).  A program
; that hooks XMS writes a far jump over those five bytes and chains to
; the jump's target; when it lets go it writes back "EB xx 90 90 90".
; Windows 3.1's standard-mode swapper, WSWAP.EXE, writes that back even
; when it never hooked - it saves the address before it looks - so the
; entry used to come back from a WIN /S as EB 00 90 90 90, every XMS
; call after it returned AX=0, and the next WIN said "Invalid HIMEM.SYS"
; until the machine was restarted.  With the five bytes here, what it
; writes back is what was there.  RMDOS's rx_entry starts the same way.
;
; It lives here rather than in XMS.INC, where it was written, because
; three files now read it and one of them - CRITERR.INC - is
; assembled first.
;---------------------------------------------------------------------
XMSCB_ENTRY     EQU     0               ; EB 03 90 90 90 - what 4310h hands out
XMSCB_HLT       EQU     5               ; F4 CB - where the short jump lands
VDMCB_IRET      EQU     7               ; an IRET, for INT 67h on a machine
                                        ; with no expanded memory - see
                                        ; vdm_stubs.  The DOS vectors have
                                        ; stubs of their own now: DVS_, below
DPMICB_SIM      EQU     8               ; "INT xx", the vector byte patched
                                        ; per call - this is how a simulated
                                        ; real-mode interrupt is DELIVERED,
                                        ; rather than by reading the vector
                                        ; out of the table at 0:0.  The
                                        ; monitor traps INT 21h, so the
                                        ; table has no entry for it to read;
                                        ; executing the instruction instead
                                        ; means every vector goes wherever
                                        ; it would have gone for a DOS
                                        ; program, trapped or reflected
DPMICB_RET      EQU     10              ; and a bare HLT, which the handler's
                                        ; IRET lands on.  Never called: the
                                        ; monitor recognises the address.
                                        ; It must follow DPMICB_SIM directly
DPMICB_ENTRY    EQU     11              ; DPMI: the real-to-protected switch
.ERRE   (XMSCB_ENTRY + 5) LE XMSCB_HLT, <the XMS header runs into its HLT>
.ERRE   (XMSCB_HLT + 2) LE VDMCB_IRET, <the XMS RETF runs into the IRET>
.ERRE   (VDMCB_IRET + 1) LE DPMICB_SIM, <the IRET runs into the INT xx>
.ERRE   (DPMICB_RET EQ DPMICB_SIM + 2), <the INT xx must fall through to its HLT>
.ERRE   (DPMICB_RET + 1) LE DPMICB_ENTRY, <the HLT runs into the DPMI entry>
.ERRE   (DPMICB_ENTRY + 2) LE 16, <the callback block outgrew its paragraph>

;---------------------------------------------------------------------
; The DOS vector stubs - where the real-mode IVT points for 20h-2Fh.
;
; A DOS BOX'S INT 21h GOES THROUGH ITS OWN VECTOR TABLE, as it did on
; DOS.  The monitor used to trap 20h-2Fh before they reached the table,
; so a program that hooked INT 21h or 2Fh - a TSR, SETVER, a DOSKEY
; loaded in the box - was never called: its hook sat in the table and
; nothing went through it.  Now the table's entry for a vector the
; kernel serves points at a HLT here, the hooks in front of it run and
; chain to it as they would to DOS, and the monitor recognises the HLT
; by its address.  What reaches it is the end of the chain.
;
; DVS_LEN BYTES A VECTOR, vector v at (v - 20h) * DVS_LEN, because
; five is what RMDOS needs: while the machine is parked it writes a
; JMP FAR to its own handler over the stub of any vector a TSR has
; hooked, and so goes in UNDER the TSR instead of in place of it.
; A vector the kernel does not serve is an IRET, as before.
;
; DVS_CCPAD is one more HLT, after the sixteen: the return address a
; guest's INT 23h handler is called with, so that the kernel can see
; how it came back - IRET to carry on, RETF with the carry set to end
; the program.  See vdm_ctrlc.
;---------------------------------------------------------------------
DVS_LEN         EQU     5
DVS_COUNT       EQU     16              ; 20h-2Fh
DVS_CCPAD       EQU     DVS_LEN * DVS_COUNT
DVS_PARAS       EQU     (DVS_CCPAD + 1 + 15) / 16

;---------------------------------------------------------------------
; Expanded memory - INT 67h, LIM EMS 4.0.  See DOS\EMS.INC.
;
; EMS is a 64K PAGE FRAME somewhere in the same C0000h-EFFFFh that the
; UMB probe measures, divided into four 16K windows, each of which can
; be pointed at any 16K page of a much larger pool.  The frame and the
; UMBs are therefore competing for one resource and are found by one
; measurement, which is why the frame is reserved out of umb_state
; before umb_init ever sees it.
;
; A WINDOW IS FOUR PAGE TABLE ENTRIES.  That is the whole of the
; mechanism on this kernel, where on a real DOS it was EMM386, V86
; mode, and a monitor built to run the machine underneath itself.
; PM-DOS has been paging since v0.29 and has had the monitor since
; v0.30, so what is left to write is the API and the bookkeeping.
;---------------------------------------------------------------------
EMS_MAXH        EQU     64              ; handles, counting the system's
                                        ; handle 0 - EMM386's default
EMS_PGSIZE      EQU     4000h           ; 16K, and the specification says so
EMS_PGPAGES     EQU     EMS_PGSIZE / 1000h      ; ...in CPU pages
EMS_WINDOWS     EQU     4               ; physical pages in the frame
EMS_FRAMESZ     EQU     EMS_WINDOWS * EMS_PGSIZE
EMS_FRAMEPG     EQU     EMS_FRAMESZ / 1000h
EMS_MAXPAGES    EQU     2048            ; 32MB, which is the LIM 4.0 ceiling
                                        ; and not an opinion about this
                                        ; machine's memory
EMS_VERSION     EQU     40h             ; 4.0 in BCD
EMS_MAPLEN      EQU     EMS_WINDOWS * 4 ; the 4Eh page-map array, whose shape
                                        ; is the manager's own business
EMS_PMAPENT     EQU     6               ; one window of a 4Fh partial map: its
                                        ; segment and the 4Eh dword for it
EMS_PMAPLEN     EQU     2 + EMS_WINDOWS * EMS_PMAPENT   ; ...after a count
EMS_UNMAPPED    EQU     0FFFFFFFFh      ; a window pointing at nothing: a
                                        ; handle of FFFFh, which is not one
EMS_KEEP        EQU     0FFFFFFFEh      ; 56h's "leave this window alone" -
                                        ; never in the live map
EMS_CALLSTK     EQU     26              ; bytes of guest stack 56h uses

; The status codes, from the LIM specification.  AH carries them; there
; is no carry flag in this API.
EMSE_OK         EQU     00h
EMSE_SOFT       EQU     80h             ; the manager itself has broken
EMSE_HARD       EQU     81h             ; ...or the hardware under it
EMSE_BADHANDLE  EQU     83h
EMSE_BADFUNC    EQU     84h
EMSE_NOHANDLES  EQU     85h
EMSE_MAPCTX     EQU     86h             ; a save/restore sequence went wrong
EMSE_TOOMANY    EQU     87h             ; more pages than the system has
EMSE_NOTAVAIL   EQU     88h             ; ...than are free right now
EMSE_ZERO       EQU     89h             ; a request for no pages at all
EMSE_BADLOG     EQU     8Ah             ; that handle has no such page
EMSE_BADPHYS    EQU     8Bh             ; a window that is not 0-3
EMSE_SAVEFULL   EQU     8Ch
EMSE_SAVED      EQU     8Dh             ; already saved under this handle
EMSE_NOTSAVED   EQU     8Eh             ; ...and never saved under it
EMSE_BADSUB     EQU     8Fh             ; subfunction out of range
EMSE_BADATTR    EQU     90h             ; 52h: no such attribute
EMSE_NOFEAT     EQU     91h             ; 52h: non-volatile, which is not kept
EMSE_MOVEOVL    EQU     92h             ; 57h: done, but the source was
                                        ; overwritten - a warning
EMSE_PASTEND    EQU     93h             ; 57h: runs off the end of the handle
EMSE_CONVEXP    EQU     94h             ; 57h: the conventional side is a
                                        ; window onto the expanded side
EMSE_BADOFF     EQU     95h             ; 57h: offset past the end of a page
EMSE_TOOBIG     EQU     96h             ; 57h: more than a megabyte
EMSE_XCHGOVL    EQU     97h             ; 57h: an exchange that overlaps
EMSE_BADTYPE    EQU     98h             ; 57h: neither conventional nor
                                        ; expanded
EMSE_NOALT      EQU     9Ch             ; 5Bh: there are no alternate sets
                                        ; and the one asked for is not 0
EMSE_NONAME     EQU     0A0h            ; 54h: no handle has that name
EMSE_WRAP       EQU     0A2h            ; 57h: the conventional side runs
                                        ; past the megabyte
EMSE_DUPNAME    EQU     0A1h            ; 53h: the name is taken; 54h: the
                                        ; name searched for is empty
EMSE_CORRUPT    EQU     0A3h            ; a map handed back is not one ours
EMSE_DENIED     EQU     0A4h            ; the OS/E functions are switched off

;---------------------------------------------------------------------
; Program slots.  One shell, one transient program - DOS with the
; serial numbers filed off.
;
; A SLOT IS A SEGMENT NOW.  Native programs run at ring 3 out of a code
; and a data descriptor based at the slot they were loaded into, with a
; limit of its size, so a program can address its own slot and nothing
; else in the machine - not the kernel, not the interrupt vector table,
; not the arena, not the other slot.  Every address a program uses is
; therefore an OFFSET from the base of its slot, and the offsets below
; are the same for both slots, which is what lets one linked image run
; in either.  See RING3.INC.
;
; THE FIRST PAGE OF EVERY SLOT IS NOT PRESENT.  That is the null-
; pointer guard the roadmap wanted and v0.31 could not build: page zero
; of the machine is load-bearing (the IVT, the BIOS data area, InDOS,
; the real-mode frame) and cannot be unmapped, but page zero OF A
; PROGRAM is nothing at all, and a slot is arranged so that offset zero
; lands on it.  A store through a null pointer is now a page fault at a
; known address rather than four debug registers hoping to catch the
; first sixteen bytes of it - and unlike DR7, an emulator implements it.
;
; The environment lives behind the PSP because a program can no longer
; reach the one its parent holds: EXEC copies it in, exactly as the VDM
; already copies one below 1MB for a 16-bit guest, and for the same
; reason.
;
; Image bases are 4K-aligned because wlink silently rounds
; "option offset=" up to a 4K multiple.
;---------------------------------------------------------------------
SLOT_GUARD      EQU     00000000h               ; 4K, deliberately absent
SLOT_PSP        EQU     00001000h               ; the PSP, 100h bytes
SLOT_ENV        EQU     00001100h               ; and the environment behind it
SLOT_ENVMAX     EQU     00000F00h               ; up to the image
SLOT_IMAGE      EQU     00002000h               ; D32 header lands here - and
                                                ; every D32 program is linked
                                                ; for this one offset now

; How big a slot starts; every one of them grows (RING3.INC, slot_grow).
; Each is a block out of the arena, made by slot_new - the shell's too,
; since 2026-10-31.  It had a fixed one at 140000h until then, and the
; transient programs one at 180000h until v0.62.
;
; THE SHELL STARTS WITH WHAT ITS FIXED SLOT HAD.  A slot grows above
; its stack, and slot_trim gives back only what is above the stack, so
; the heap below it is never less than this leaves: 158K behind
; CMD.EXE's image and its 32K stack.  That is all the shell's heap
; used to be, and it is still there when something in use sits right
; above the slot and nothing can grow.
SHELL_SIZE      EQU     00040000h               ; 256K, depth zero
PROG_SIZE       EQU     00080000h               ; 512K, each deeper level

;---------------------------------------------------------------------
; D32 executable header - 32 bytes at the front of the IMAGE.  The
; image is the memory image: it is loaded whole at D32H_BASE (header
; included), so a program's code starts at its base + 32.
;
; THE SIGNATURE IS 'CD', and it is to a D32 image what 'MZ' is to a
; DOS .EXE and 'NE' to a Windows one.  It is found in one of two
; places:
;
;   AT BYTE ZERO OF THE FILE - the file is the image and nothing else,
;   which is what the linker writes and what every test program is.
;
;   WHERE AN MZ HEADER'S 3Ch POINTS - the file is an MS-DOS program
;   with the image behind it, which is what TOOLS\D32BIND makes of
;   every command that ships.  Real MS-DOS decides what a program is
;   by its first two bytes and not by its extension, so there it runs
;   the program in front: TOOLS\D32STUB.ASM, which says what the file
;   needs and ends with errorlevel 1 - or a whole 16-bit program, for
;   an application that is to run on both systems.  PM-DOS looks
;   behind it (d32_find, exec_load) and never runs it.
;
; An MZ header only has a 3Ch when its fixup table starts at 40h or
; later (EXE_LFARLC), which is the test NE and PE files are found by
; too.  The image starts on a paragraph, and its header never crosses
; a 512-byte boundary - so it is whole in one cluster, whatever size
; the disk's clusters are.  D32BIND pads the stub to make both true
; and exec_load refuses a file where they are not.
;
; AN IMAGE WITH NOTHING IN FRONT OF IT is loaded by real MS-DOS as a
; .COM, at 100h, and executed from byte zero.  'C' and 'D' are INC BX
; and INC SP there, and the two bytes after them are INT 20h: such a
; file ends at once and quietly, which is the most a header can do.
; Until this layout the first field was a JMP SHORT to a stub D32_HEAD
; planted behind the header, and that stopped working at 65,280 bytes
; - real DOS will not load a .COM that large at all, and MS-DOS 5
; said "Cannot execute" of every D32 program that was.
;
; D32H_TYPE says what kind of image it is.  Programs are the only kind
; there is; the field is there so that the next kind (a driver) can
; say so in a header 4Bh will then refuse to run.
;
; The signature has changed twice (0.29 moved it; this layout replaced
; it), and both times a binary from before stopped being one.  That
; is the intended answer: the kernel and its executables are one
; build, and a stale program that would have been loaded and run is
; better refused.
;---------------------------------------------------------------------
; THE BASE AND THE ENTRY POINT ARE SLOT OFFSETS as of the ring-3
; release, not absolute addresses: a program is linked for offset
; SLOT_IMAGE and the segment base decides which slot that turns out to
; be, so the same image runs as the shell or as a transient program.
; The base field is kept, and checked, because a file whose idea of the
; layout differs from the kernel's is not one of ours.
D32_SIG         EQU     4443h                   ; 'C','D' as a little-endian word
D32_VER         EQU     1                       ; this layout of the header
D32T_PROG       EQU     0                       ; D32H_TYPE: a program
D32T_DRV        EQU     1                       ; D32H_TYPE: a 32-bit driver for
                                                ; DEVICE= (INC\NDRV.INC); 4Bh
                                                ; refuses it, DEVICE= loads it
D32_STUBMIN     EQU     40h                     ; an MZ header that has a 3Ch
D32_DRVSTUB     EQU     80h                     ; where a DRIVER's image starts
                                                ; in its file: behind the
                                                ; 128-byte real-mode driver
                                                ; TOOLS\DRVSTUB.ASM puts there
D32H_SIG        EQU     0                       ; dw - must be D32_SIG
D32H_EXIT       EQU     2                       ; db 0CDh,20h - real DOS ends here
D32H_VER        EQU     4                       ; db - must be D32_VER
D32H_TYPE       EQU     5                       ; db - D32T_*; then a spare word
D32H_BASE       EQU     8                       ; dd - load offset: SLOT_IMAGE
                                                ; for a program; for a driver,
                                                ; where it was LINKED, and
                                                ; where it IS once relocated
D32H_ENTRY      EQU     12                      ; dd - entry point (absolute);
                                                ; a driver's TABLE (NDT_*)
D32H_BSS        EQU     16                      ; dd - bytes to zero after image
D32H_STACK      EQU     20                      ; dd - stack wanted (informational)
D32H_RELOC      EQU     24                      ; dd - a driver: its relocation
                                                ; table's offset from the
                                                ; image's start, after the image
D32H_NRELOC     EQU     28                      ; dd - a driver: entries in it,
                                                ; each a dword offset of a dword
                                                ; that holds an address.  Both
                                                ; are 0 in a program's header
D32H_SIZE       EQU     32

;---------------------------------------------------------------------
; BE32A, BE32B - the four bytes of EAX, or of EBX, turned end for end:
; a big-endian dword made little-endian, or back.  A 386 has no BSWAP.
; The carry and overflow flags are not kept.
;---------------------------------------------------------------------
BE32A   MACRO
        xchg    al,ah
        rol     eax,16
        xchg    al,ah
        ENDM
BE32B   MACRO
        xchg    bl,bh
        rol     ebx,16
        xchg    bl,bh
        ENDM

;---------------------------------------------------------------------
; D32_HEAD - the header, in one place, so that every D32 image gets
; the same one.  It is the first thing in the image and so the first
; thing in the first module on the link line.
;
; The 16-bit code that used to follow it here - hand-encoded, because
; an assembler in a USE32 segment puts a 66h prefix on every 16-bit
; form - is a program of its own now, TOOLS\D32STUB.ASM, and is put in
; front of the image after the link.  Code still starts at base + 32.
;---------------------------------------------------------------------
D32_HEAD MACRO   d32base, d32entry, d32bss, d32stack
        db      'C', 'D'                ; D32_SIG - INC BX, INC SP to real DOS
        db      0CDh, 20h               ; INT 20h - and there it ends
        db      D32_VER, D32T_PROG
        dw      0                       ; spare
        dd      d32base
        dd      d32entry
        dd      d32bss
        dd      d32stack
        dd      0, 0                    ; pad the header to D32H_SIZE
ENDM

;---------------------------------------------------------------------
; D32_DRVHEAD - the same header for a 32-BIT DRIVER (INC\NDRV.INC):
; type D32T_DRV, the base the address of the header itself as the
; linker wrote it - which is what the relocation applies to and what
; the kernel checks afterwards - and the entry its driver table.  The
; last two dwords are the relocation table's place and length, which
; TOOLS\D32DRV writes into the file; the source leaves them 0.
;---------------------------------------------------------------------
D32_DRVHEAD MACRO d32table, d32bss
        db      'C', 'D'                ; D32_SIG
        db      0CDh, 20h               ; INT 20h, for a .COM that never is
        db      D32_VER, D32T_DRV
        dw      0                       ; spare
        dd      $ - 8                   ; D32H_BASE: this header, as linked
        dd      d32table                ; D32H_ENTRY: the NDT_* table
        dd      d32bss                  ; D32H_BSS
        dd      0                       ; D32H_STACK: a driver has no stack
                                        ; of its own
        dd      0, 0                    ; D32H_RELOC, D32H_NRELOC: D32DRV's
ENDM

;---------------------------------------------------------------------
; PSP - built by EXEC at the slot's PSP address.
;
; The offsets are the real DOS ones wherever the field survives the
; move to flat mode, which is most of them: DOS kept far pointers at
; 0Ah/0Eh/12h, and a flat pointer is the same four bytes.  The three
; SAVED VECTORS are the point of the layout - EXEC stashes the live
; 22h/23h/24h here and termination puts them back, which is how a
; child that hooks Ctrl-C or the critical-error handler is prevented
; from leaving them hooked over its parent.
;
; What is deliberately absent: the JFT at 18h-2Bh (PM-DOS handles are
; kernel-side, found by owner id) and the two FCBs at 5Ch/6Ch (there
; is no FCB API here).  Those ranges stay zero.
;---------------------------------------------------------------------
PSP_INT20       EQU     00h                     ; dw 20CDh - INT 20h opcode
PSP_MEMTOP      EQU     04h                     ; dd - first byte past the slot
PSP_TERM        EQU     0Ah                     ; dd - saved INT 22h
PSP_CTRLC       EQU     0Eh                     ; dd - saved INT 23h
PSP_CRITERR     EQU     12h                     ; dd - saved INT 24h
PSP_PARENT      EQU     16h                     ; dd - the PSP that EXEC'd us
PSP_ENV         EQU     2Ch                     ; dd - environment, 0 = none
PSP_DOSCALL     EQU     50h                     ; INT 21h / RET thunk
PSP_R3RET       EQU     54h                     ; where a ring-3 handler's IRET
                                                ; comes back to - see below
PSP_MSRET       EQU     56h                     ; and where a mouse event
                                                ; handler's RETF does: an
                                                ; INT 33h the driver writes
                                                ; there and knows by its EIP
                                                ; (IO\MOUSE.INC, ms_r3chk)
PSP_TAIL        EQU     80h                     ; command tail: len, text, 0Dh
PSP_SIZE        EQU     100h

;---------------------------------------------------------------------
; The five bytes at PSP+54h, and why a program's PSP has to hold them.
;
; A program's INT 23h and INT 24h handlers now live at ring 3, and an
; interrupt gate cannot reach them: control never goes OUTWARD through
; one, so the kernel cannot `int 24h` its way into a program the way it
; could when programs ran in its own segment.  It has to arrive the
; only way ring 3 is ever reached - by building a frame and IRETDing -
; and then it needs a way BACK, because the specification for every one
; of these handlers is that it ends in an IRET and nothing else.
;
; So the return address pushed for that IRET points here, at an INT 21h
; the kernel recognises by the vector it arrives on.  Trap out, trap
; back, exactly as a DPMI real-mode callback does it, and for the same
; reason: an interrupt is the one instruction that means "the kernel is
; wanted" from any privilege level.
;
; It is in the PSP because the PSP is the one piece of a program's
; address space the KERNEL lays out, and because CS and DS have the
; same base here - so bytes written as data are reachable as code.
;
; THE TWO BYTES ARE A BARE INT 21h AND CARRY NO FUNCTION NUMBER, and
; that is the whole trick.  An INT 24h handler answers in AL and an
; INT 23h handler may answer in nothing at all: by the time control
; reaches here the registers belong to the HANDLER, and a trampoline
; that loaded a function number into AX would destroy the answer it
; exists to bring back.  So the kernel recognises this call by the EIP
; it arrives from, which is a constant it laid out itself.  DPMI's
; real-mode callback return is the same idiom, arrived at the same way.
;---------------------------------------------------------------------
R3RET_LEN       EQU     2                       ; db 0CDh,21h
R3RET_EIP       EQU     SLOT_PSP + PSP_R3RET + R3RET_LEN


; THE 64K AT IO_LIMIT, below the arena: the IDT, the kernel stack below
; the TSS, the TSS, the DPMI stack and LDT, and the native program's
; ring-0 stack.  All of it is placed from IO_LIMIT (230000h with the
; 192K PMIO window).
IDT_BASE        EQU     IO_LIMIT
IDT_LIMIT       EQU     07FFh                   ; 256 * 8 - 1

KSTACK_TOP      EQU     IO_LIMIT + 4000h        ; kernel ESP after PM switch

;---------------------------------------------------------------------
; The TSS.  Virtual-8086 mode runs at CPL 3, so every fault out of a
; V86 task switches stacks through a TSS - without one the first INT a
; DOS program executes is a triple fault.  We never task-switch; the
; TSS exists for SS0:ESP0 and for the I/O permission bitmap.
;
; That bitmap is 8K of zeros with THREE BITS SET, which grants the V86
; task every port but those three.  In V86 mode IOPL does NOT govern
; IN and OUT - only the bitmap does - so this is what lets a DOS
; program talk to hardware without the monitor having to emulate every
; I/O instruction.  A port whose bit is set raises #GP instead, and
; the monitor emulates that one instruction.
;
; The three are 60h, 64h and 92h, and they are all the same device:
; the A20 gate.  Emulating A20 in the page tables is worth nothing if
; the guest can walk round the back and move the real line, and it has
; two ways to try - the keyboard controller's output port and the PS/2
; system control port.  Left open, a DOS box could put the machine
; into a state where the kernel's own view of memory and the guest's
; disagree, and clearing the real line would unmap PMDOS.SYS from
; underneath itself.  See vio_in / vio_out in VM86.INC.
;
; THE 32 BYTES BELOW THE BITMAP ARE THE INTERRUPT REDIRECTION BITMAP,
; which is where a processor with VME looks to decide whether a box's
; INT n goes straight to the box's own vector table (bit clear) or
; faults to the monitor (bit set).  The processor finds it by counting
; back from TSS_IOMAP's offset, so it cannot share those bytes with the
; TSS's own fields - and at offset 104 it did: 72-103 are the segment
; registers, the LDT and TSS_IOMAP itself.  So the I/O bitmap starts 32
; bytes later, at 136, and v86_run copies the caller's trap bitmap into
; TSS_REDIR.  A processor without VME never reads those 32 bytes.
;---------------------------------------------------------------------
TSS_BASE        EQU     IO_LIMIT + 4000h
TSS_REDIR       EQU     104                     ; the redirection bitmap...
TSS_IOBASE      EQU     TSS_REDIR + 32          ; ...and the I/O bitmap above it
TSS_TOTAL       EQU     8332                    ; 136 + 8192 + FFh, rounded
TSS_LIMIT       EQU     TSS_TOTAL - 1
TSS_ESP0        EQU     04h
TSS_SS0         EQU     08h
TSS_IOMAP       EQU     66h                     ; word: offset of the bitmap

;---------------------------------------------------------------------
; DPMI.  A protected-mode client runs at ring 3 out of an LDT of its
; own, and both of the things it needs live in the gap between the end
; of the TSS (TSS_BASE + 208Ch) and the arena 64K past IO_LIMIT.
;
; THE RING-0 STACK IS NOT OPTIONAL AND IT IS NOT THE KERNEL'S.  Any
; interrupt taken while ring-3 code is running switches stacks through
; TSS_ESP0 - a DPMI call, a DOS call, and the timer and keyboard IRQs,
; which arrive whether the client asked for them or not.  v86_run
; points ESP0 at its own frame for the duration of a DOS box; a PM
; client needs somewhere that is valid whenever it is running and is
; not somebody else's live stack.
;---------------------------------------------------------------------
DPMI_KSTACK     EQU     IO_LIMIT + 8000h        ; ring-0 ESP for ring-3 entries
DPMI_LDT        EQU     IO_LIMIT + 8000h        ; the client's descriptor table

; And the same thing for a NATIVE ring-3 program, which needs its own
; rather than sharing: the shell is a ring-3 program that stays running
; while a DOS box and a DPMI client inside it come and go, so the two
; stacks are live at the same time.  It sits above the LDT (2K of the
; 32K between DPMI_LDT and the arena) and grows down.
R3_KSTACK       EQU     IO_LIMIT + 0C000h       ; ring-0 ESP while a native
                                                ; program is running
DPMI_LDT_ENT    EQU     256                     ; descriptors in it
DPMI_LDT_LIMIT  EQU     DPMI_LDT_ENT * 8 - 1

; Selectors are built with RPL 3 and TI 1 - a client's selector always
; points into its own table and always runs unprivileged.
DPMI_SELBITS    EQU     7                       ; TI + RPL 3
DPMI_SELINC     EQU     8                       ; 21h/0003h answers this

; The first four descriptors are handed to the client by the mode
; switch and are the same four every DPMI host gives: its code, its
; data, its stack and its PSP.
DPMI_IDX_CS     EQU     1
DPMI_IDX_DS     EQU     2
DPMI_IDX_SS     EQU     3
DPMI_IDX_PSP    EQU     4

; Three more the host keeps for itself.  They are what a real-mode
; callback is made of: the code segment a callback procedure's IRET
; returns into, a window on the real-mode stack the call was made from,
; and the protected-mode stack the procedure runs on.  A client never
; asks for these and 0000h never hands them out.
DPMI_IDX_CBRET  EQU     5
DPMI_IDX_RMS    EQU     6
DPMI_IDX_CBSS   EQU     7

; And one that is where every vector goes until the client says
; otherwise.  0204h has to answer with an address - a client that hooks
; a vector asks first where it went, and jumps there for whatever it
; does not want - so there is one for each of the 256, two bytes apart
; and each of them an INT 31h, in a code segment of the host's.  The
; host knows which vector was meant from where it was called.
;
; INT 21h and INT 31h are the host's own, and their defaults cannot be
; a call to the host that the host would take for the default again.
; They are sent on to the two pairs behind the table: the interrupt
; itself, executed from here, and an INT 31h after it that gives the
; answer to whoever was waiting for the handler to return.
DPMI_IDX_DEFVEC EQU     8
; And the stack a processor exception handler (0203h) is called on,
; which the specification wants locked and separate: the fault may be
; the client's own stack being wrong.
DPMI_IDX_EXCSS  EQU     9

; And the one the PSP's environment word holds while the client runs.
; The specification has the host put a selector at PSP:2Ch at the mode
; switch, and every extender reads its environment through it: a
; segment there is loaded as a selector and faults.
DPMI_IDX_ENV    EQU     10

; And a window on the table itself, which the "MS-DOS" extension's one
; function (AX=0100h) hands out.  Read-only: a client that could write
; its own descriptors could write a call gate, and 000Ch and 0009h
; refuse those for a reason.
DPMI_IDX_LDTA   EQU     11
DPMI_IDX_FIRST  EQU     12                      ; the first one 0000h can give
DPMI_SEL_DEFVEC EQU     (DPMI_IDX_DEFVEC SHL 3) + DPMI_SELBITS

DST_LEN         EQU     2                       ; bytes to a vector
DST_DO21        EQU     256 * DST_LEN           ; INT 21h, INT 31h
DST_DO31        EQU     DST_DO21 + 4            ; INT 31h, INT 31h
DST_END         EQU     DST_DO31 + 4
DST_VECMAX      EQU     DST_DO21                ; the last return address that
                                                ; is a vector's
DST_TAIL21      EQU     DST_DO21 + 4            ; ...and the three that are not:
DST_PASS31      EQU     DST_DO31 + 2            ; "that was the call itself",
DST_TAIL31      EQU     DST_END                 ; twice, and "this is the call"

; The flags a service answers in, which are the ones that go back
; through a chain of handlers: CF PF AF ZF SF OF.
DPMI_ARITH      EQU     000008D5h
DPMI_DF         EQU     00000400h

; What PMIO's hook for a ring-3 fault is called with (IOS_PM3HOOK):
; EBP -> the vector, the error code and the frame the processor pushed,
; and the PUSHAD block is the 32 bytes below that.
HK_REGS         EQU     -32                     ; EDI first, as F_EDI is
HK_ERR          EQU     4
HK_IRET         EQU     8                       ; EIP, CS, EFLAGS, ESP, SS

; Descriptor access bytes.  DPL 3 throughout: there is nothing a
; client is allowed to do at ring 0.
DACC_CODE       EQU     0FAh                    ; present, DPL 3, code, readable
DACC_DATA       EQU     0F2h                    ; present, DPL 3, data, writable
DACC_RODATA     EQU     0F0h                    ; ...and read only
DGRAN_16        EQU     000h                    ; byte granular, 16-bit
DGRAN_32        EQU     040h                    ; byte granular, 32-bit
DGRAN_G         EQU     080h                    ; 4K granular, added to either

; INT 2Fh AX=1687h - what a client asks to find out we are here
DPMI_VER_MAJOR  EQU     0
DPMI_VER_MINOR  EQU     90                      ; DPMI 0.9
DPMI_PRIVATE    EQU     0                       ; paragraphs of DOS memory the
                                                ; host wants for itself: none,
                                                ; because the LDT is above 1MB

;---------------------------------------------------------------------
; The real-mode call structure - 50 bytes at ES:DI on 21h/0300h and
; the family below it.  Unchanged since DPMI 0.9 and worth spelling
; out because the reserved dword at 0Ch is easy to leave out and
; everything after it then lands one field early.
;---------------------------------------------------------------------
RMCS_EDI        EQU     00h
RMCS_ESI        EQU     04h
RMCS_EBP        EQU     08h
RMCS_RSVD       EQU     0Ch
RMCS_EBX        EQU     10h
RMCS_EDX        EQU     14h
RMCS_ECX        EQU     18h
RMCS_EAX        EQU     1Ch
RMCS_FLAGS      EQU     20h                     ; word from here down
RMCS_ES         EQU     22h
RMCS_DS         EQU     24h
RMCS_FS         EQU     26h
RMCS_GS         EQU     28h
RMCS_IP         EQU     2Ah
RMCS_CS         EQU     2Ch
RMCS_SP         EQU     2Eh
RMCS_SS         EQU     30h
RMCS_LEN        EQU     32h

; The scratch real-mode stack a 0300h gets when the caller leaves
; SS:SP zero, which is what the specification says to do and what
; every client actually does.
DPMI_RMSTK      EQU     256                     ; bytes, out of the DOS arena

;---------------------------------------------------------------------
; Real-mode callbacks - 21h/0303h.
;
; A callback is an address real-mode code can FAR CALL that arrives in
; the client as a protected-mode procedure.  It is how a client hooks
; a real-mode interrupt, and how a driver written for real mode calls
; back into a program that no longer lives there.
;
; The addresses come out of a paragraph of low memory that is nothing
; but landing pads: two bytes per callback, a HLT for the monitor to
; stop on and a RETF behind it for the case where nobody claims the
; call.  That is the same idiom as the XMS and DPMI entry points, and
; for the same reason - a HLT is the only instruction a V86 guest can
; execute that means "the kernel is wanted" and nothing else.
;
; Behind the slots are two more bytes that are NOT real-mode code at
; all.  The specification says a callback procedure ends with an IRET,
; so the host has to push a return address that takes control back,
; and DPMICB_R3RET is it: an INT 31h, executed at ring 3 through a
; code descriptor over this same paragraph.  The way back is a trap
; whichever mode you are in.
;---------------------------------------------------------------------
DPMI_MAXCB      EQU     8                       ; live callbacks, at once
DPMICB_SLOT     EQU     2                       ; F4 CB - the HLT and its RETF
DPMICB_R3RET    EQU     DPMI_MAXCB * DPMICB_SLOT        ; CD 31
DPMICB_RETF     EQU     DPMICB_R3RET + 2        ; CB - 0305h's do-nothing
DPMICB_RAWRM    EQU     DPMICB_RETF + 1         ; F4 - 0306h, protected to real:
                                                ; a HLT at ring 3 is a #GP, and
                                                ; dpmi_fault knows the address
DPMICB_RAWPM    EQU     DPMICB_RAWRM + 1        ; F4 - 0306h, real to protected:
                                                ; a HLT in V86, which vdm_halt
                                                ; hands to dpmi_rawpm
DPMICB_EXCRET   EQU     DPMICB_RAWPM + 1        ; CD 31 - where an exception handler's
                                                ; RETF goes (dpmi_excret)
DPMICB_EXCDEF   EQU     DPMICB_EXCRET + 2       ; CD 31 - 0202h's default handler, for
                                                ; a client that chains to it
DPMICB_MSDOS    EQU     DPMICB_EXCDEF + 2       ; CD 31 CB - the "MS-DOS" extension's
                                                ; entry point (dpmi_msapi)
DPMICB_PARAS    EQU     2                       ; paragraphs of all that
.ERRE   (DPMICB_MSDOS + 3) LE (DPMICB_PARAS * 16), <the DPMI landing pads outgrew their paragraphs>


; One of these per callback the client holds.
DCB_FLAGS       EQU     0                       ; dd - 0 free, 1 allocated
DCB_PROC        EQU     4                       ; dd - the client's procedure
DCB_PSEL        EQU     8                       ; dd - and the selector it is in
DCB_RMCS        EQU     12                      ; dd - its register structure,
                                                ;      flat, for us to fill in
DCB_RSEL        EQU     16                      ; dd - and as the client named
DCB_ROFF        EQU     20                      ; dd - it, to hand back in ES:DI
DCB_LEN         EQU     24

; The protected-mode stack a callback procedure runs on.  DPMI calls
; it "a locked API stack"; here nothing is pageable, so locking it is
; a matter of never freeing it.
DPMI_CBSTK      EQU     4096
DPMI_EXCSTK     EQU     4096                    ; the exception handlers' locked stack
DPMI_MAXEXC     EQU     32                      ; 0202h/0203h: exceptions 00h-1Fh

; How dpmi_simint enters real mode (dpmi_rmcall): through an INT xx for
; 0300h and the reflector, or at the structure's CS:IP with a frame to
; come back through - a far call's for 0301h, an interrupt's for 0302h.
DRC_INT         EQU     0
DRC_RETF        EQU     1
DRC_IRET        EQU     2

;---------------------------------------------------------------------
; INT 31h error codes.  DPMI 0.9 returns them in AX with CF set.
;---------------------------------------------------------------------
DPE_UNSUPPORTED EQU     8001h
DPE_NOMEM       EQU     8012h                   ; linear memory unavailable
DPE_NODESC      EQU     8011h                   ; descriptor unavailable
DPE_BADVALUE    EQU     8021h
DPE_BADSEL      EQU     8022h
DPE_BADHANDLE   EQU     8023h
DPE_BADADDR     EQU     8025h
DPE_NOCB        EQU     8015h                   ; callback unavailable

DPMI_NESTMAX    EQU     3                       ; clients a client's program may
                                                ; start, one inside the other
                                                ; (dpmi_nest)
DPMI_SEGMAX     EQU     32                      ; 0002h remembers this many
                                                ; segment-to-selector answers

; Memory blocks handed out by 31h/0501h are arena blocks, and the
; handle IS the block's address.  This mark, in the arena header's tag
; (ARENA.INC MCB_TAG), says 0501h made the block; DPMI.INC's
; dpmi_memfind checks it, and the owner, before 0502h or 0503h touch it.
DPMI_MEMTAG     EQU     424D5044h               ; "DPMB"

;---------------------------------------------------------------------
; The VDM's conventional memory: everything from the end of the XFER
; buffer to the video RAM, 624K of it.
;
; The 16K below it is not recoverable by moving anything else up - see
; the itemised list at the top of this file.  The IVT and BIOS data
; area are fixed by the hardware; the real-mode stack has to be
; somewhere the 8086 can address; XFER has to be below 1MB because
; that is the only place INT 13h can transfer to; and the stub itself
; is the code that gets into and out of protected mode, so it cannot
; be anywhere a real-mode far jump cannot reach.
;---------------------------------------------------------------------
; THE DOS DATA SEGMENT, AND IT HAS TO BE BELOW THE ARENA.
;
; The list of lists used to be allocated OUT OF the arena it
; describes, five paragraphs above the first MCB, and that is a place
; no real DOS has ever kept it: MS-DOS's data segment sits below the
; transient program area, and the arena begins above it.  The
; difference is not cosmetic.  MS-DOS 6's MEM.EXE sizes the DOS data
; area by SUBTRACTING - "(first MCB) - (the segment 52h answered)" -
; and with the list of lists above the first MCB that subtraction goes
; NEGATIVE.  MEM took the result as an unsigned length, entered a four
; gigabyte block in its table, flooded the screen padding a field to a
; nonsense width, and then took a BOUND fault in its own bounds check.
;
; So the block is a fixed 256 bytes below the arena now, exactly where
; DOS keeps it, and the arena starts one page further up.  What it
; costs is a quarter of a kilobyte of a DOS box's memory; what it buys
; is that every tool computing a size by subtraction gets a positive
; one.
;
; AND IT IS LAID OUT AS MS-DOS 5 LAYS ITS OWN OUT (2026-10-06), at
; every offset anybody reads without being told it.  Three kinds of
; program read this segment at FIXED offsets rather than through the
; pointers 52h and 34h hand out: SHARE and Windows for Workgroups'
; VSHARE (the version word at 4, SHARE's jump table at 90h, its flag
; at 303h), MEM (UMB_HEAD at 8Ch), and - the one that decided it - any
; driver loaded by a DEVICE= line, which asks 34h and 52h once, at its
; INIT, and keeps the answers for ever.  IFSHLP.SYS keeps the InDOS
; address and reads the SDA's PSP and drive through it every time a
; program makes a file call.
;
; THAT LAST ONE CROSSES THE HANDOVER.  A driver loaded here is still
; resident when the kernel parks and RMDOS.SYS becomes the DOS under
; Windows (RMDOS.INC), and RMDOS builds ITS published structures in
; this same segment - in DOS 5's layout, because VSHARE will not load
; on anything else.  Until now the two layouts differed: the kernel's
; InDOS was at 91h, which on RMDOS's side of the handover is the
; middle of SHARE's jump table, so every driver loaded at boot would
; have read a byte of a far pointer as InDOS for as long as Windows
; ran.  So both sides use one layout and RMDOS.INC's RL_ names are
; checked against these in PARK.INC:
;
;   0004  DataVersion, 1          0303  SHARE's flag
;   0024  first MCB, then the     0320  the swappable data area, so
;         list of lists at 26h          InDOS is at 321h, as in DOS 5
;   0048  the NUL header          0340  the guest file table, block 1
;   008C  UMB_HEAD                0600  the current directory array
;   0090  SHARE's jump table      0B80  the guest file table, block 2
;   00D0  ours: the RETF, the     17C0  the drive parameter blocks
;         media byte, the DBCS word, CON, AUX and PRN's headers,
;         RMDOS's DOSMGR table, the country tables, the kernel's
;         CLOCK$ header (2F0h)
;
; THE PRICE IS 5C0h BYTES OF CONVENTIONAL MEMORY, and it is the price
; of the current directory array, which DOS 5 has and this segment did
; not: sixteen of DOS's 58h-byte entries is 580h.  Everything else
; fitted in the same 4.5K by splitting the file table in two, which
; is how MS-DOS keeps its own (five entries in the data segment and the
; rest elsewhere), and moving the country tables into what DOS 5 left
; between SHARE's table and SHARE's flag.
DOSDATA         EQU     00004000h
DOSDATA_SEG     EQU     0400h
DOSDATA_SIZE    EQU     000019D0h       ; 256 bytes until the system file
                                        ; table below needed somewhere real
                                        ; to be, 4K until the country tables
                                        ; (GNLS_), 4.5K until the current
                                        ; directory array, 17C0h until the
                                        ; drive parameter blocks (GDPB_)

;---------------------------------------------------------------------
; THE SYSTEM FILE TABLE A GUEST CAN WALK, and it exists because of what
; happened without it.
;
; The list of lists points at a CHAIN of file table blocks - a next
; pointer, a count, and that many entries - and DOS ends the chain by
; putting FFFFh in the OFFSET of the next pointer.  PM-DOS used to
; publish FFFF:FFFF as the HEAD, meaning "there is no such structure
; here", which reads as an honest answer and is not one: a walker
; loads ES:BX from it, tests the word at ES:BX, finds whatever is at
; the top of the first megabyte, and follows it.
;
; WIN.COM does exactly that.  It walks the chain adding up the counts
; to see whether the machine has the thirty file handles Windows
; needs, and on PM-DOS it went round that loop for ever - four
; instructions, no DOS call, nothing on the screen.  That was the
; "WIN.COM hangs" of v0.44, and the answer was not in WIN.COM.
;
; So there is one block, with a real terminator and a real count, and
; GSFT_ENTRIES entries after it that are all zero - which in this
; structure means "not open", and is true.  What is NOT here is a live
; mirror of the kernel's own table: PM-DOS's real SFT is 32-bit and
; above the megabyte, and copying it down on every call is work for a
; reader that has not turned up yet.  A guest that walks the entries
; sees a table with nothing open in it, which is a lie only if it is
; looking for a file somebody else has open.
;---------------------------------------------------------------------
;
; TWO BLOCKS, AS MS-DOS HAS TWO (2026-10-06).  The first is in the part
; of the segment DOS 5 gives the rest of its SDA, past the 26 bytes of
; it this kernel publishes, and the second follows the current
; directory array.  vdm_lolfresh shares FILES= out between them: the
; first takes up to GSFT_N1, and the second is in the chain only when
; there is more than that to hold.
GSFT_OFF        EQU     00000340h       ; block 1, within the DOS data segment
GSFT_BASE       EQU     DOSDATA + GSFT_OFF
GSFT_NEXT       EQU     00h             ; dd - the next block, FFFFh = last
GSFT_COUNT      EQU     04h             ; dw - entries in this block
GSFT_ENTRY      EQU     06h             ; and here they start
GSFT_ENTSIZE    EQU     3Bh             ; as DOS 4 and later lay one out
GSFT_ENTRIES    EQU     64              ; = FILES_TOP, guarded where that
                                        ; is defined
GSFT_N1         EQU     11              ; of them in block 1
GSFT_SIZE       EQU     GSFT_ENTRY + GSFT_N1 * GSFT_ENTSIZE
GSFT2_OFF       EQU     00000B80h       ; block 2
GSFT2_BASE      EQU     DOSDATA + GSFT2_OFF
GSFT_N2         EQU     GSFT_ENTRIES - GSFT_N1
GSFT2_SIZE      EQU     GSFT_ENTRY + GSFT_N2 * GSFT_ENTSIZE

;---------------------------------------------------------------------
; THE DRIVE PARAMETER BLOCKS, one for each letter, after the second
; file table block (2026-10-09).
;
; The list of lists said FFFF:FFFF for the chain until now, as "there
; are none here", and MSD crashed the box on Charlie's 486 for it: the
; check Microsoft hid in MSD (the AARD code, run from its own stack at
; start-up) loads the first DPB pointer and adds up the first twenty
; words there without testing it.  A word read at offset FFFFh is a
; general protection fault on a real processor, in V86 mode as in real
; mode - "VDM: the guest faulted, vector 0D", ES:DI = FFFF:FFFF.
; QEMU does not check a real-mode segment's limit and read on, so the
; rig never saw it.  MS-DOS always has the chain, so it is here now:
; MS-DOS 4's 21h bytes (DOS4SRC inc/dpb.inc, and the first 21h bytes
; of EDPB_ below), in drive order, the last one's next pointer
; FFFF:FFFF.  A CD-ROM has none, as under MSCDEX.
;
; A SLOT FOR EVERY LETTER, and only the drives that have a volume in
; the chain, so that a drive's DPB is always at the same address and a
; current directory structure can point at it (GCDS_DPB).  vdm_dpbfresh
; writes them when a guest asks 52h, 1Fh or 32h, out of what each
; volume's state says; a drive not read yet says so with FFh in
; EDPB_ACCESS, as DOS's does.  The cost is 210h bytes of the arena.
;---------------------------------------------------------------------
GDPB_OFF        EQU     000017C0h       ; within the DOS data segment
GDPB_BASE       EQU     DOSDATA + GDPB_OFF
GDPB_LEN        EQU     21h             ; MS-DOS 4's size, fields EDPB_*

;---------------------------------------------------------------------
; THE CURRENT DIRECTORY ARRAY - where it goes, LASTDRIVE entries of
; MS-DOS 4's 58h bytes.  Reserved here; what goes in it is VDM.INC's.
;---------------------------------------------------------------------
GCDS_OFF        EQU     00000600h       ; within the DOS data segment
GCDS_BASE       EQU     DOSDATA + GCDS_OFF
GCDS_LEN        EQU     58h
GCDS_PATH       EQU     00h             ; 67 bytes: "C:\DIR\SUB", ASCIIZ
GCDS_FLAGS      EQU     43h             ; dw - GCDSF_*
GCDS_DPB        EQU     45h             ; dd - the drive's GDPB_ slot, or
                                        ; FFFF:FFFF for a drive with none
GCDS_CLUS       EQU     49h             ; dd - the directory's first cluster,
                                        ; 0 for the root
GCDS_BACK       EQU     4Fh             ; dw - where the path's root
                                        ; backslash is: 2
GCDSF_PHYS      EQU     4000h           ; a drive with a volume behind it
GCDSF_CDROM     EQU     0C080h          ; a CD-ROM's, as MSCDEX marks its
                                        ; letters: in use, a redirector's,
                                        ; and not in 5F02h's list - as
                                        ; RMDOS marks it under Windows

;---------------------------------------------------------------------
; THE COUNTRY TABLES 65h HANDS OUT - uppercase (02h, and 04h for file
; names, which is the same table here), filename terminators (05h), the
; collating sequence (06h) and the DBCS table (07h).  07h IS NOT
; GLOL_DBCS, which is 63h's answer and looks like the same thing: 6507h's
; table is a LENGTH and then the ranges, ended by a zero word, and FIND
; reads past the length whatever it says.  Pointed at GLOL_DBCS it read
; the CON device header behind it as ranges, took 13h-80h - every letter
; - for lead bytes, and matched nothing.  Four zero bytes is the table.
;
; THEY WERE REFUSED UNTIL v0.60, on the stated belief that a program
; refused one falls back to its own.  MS-DOS's own utilities do not.
; FIND asks 6507h and follows the pointer without looking at the carry
; flag, so it matched nothing in any file; SORT asks 6506h, takes a
; length out of whatever its buffer held and copies that many bytes,
; which hung the box.  Four hundred bytes of the DOS data segment is
; the price of the two commands every pipe in a batch file ends in.
;
; Each is a word saying how long it is, then the table - the format
; 65h's callers read.  Built once, at boot, by vdm_lolinit.
;---------------------------------------------------------------------
GNLS_OFF        EQU     00000130h       ; within the DOS data segment
GNLS_UPCASE     EQU     GNLS_OFF        ; dw 128, then 80h-FFh upper-cased
GNLS_TERM       EQU     GNLS_OFF + 82h  ; dw 22, then the terminator table
GNLS_TERMLEN    EQU     24
GNLS_COLLATE    EQU     GNLS_OFF + 9Ah  ; dw 256, then a weight per character
GNLS_DBCS       EQU     GNLS_OFF + 19Ch ; dw 0, dw 0: no ranges, and the end
GNLS_CASEMAP    EQU     GNLS_OFF + 1A0h ; twelve bytes of real-mode code: the
GNLS_MAPLEN     EQU     12              ; FAR CALL in the country block, which
                                        ; upper-cases AL out of GNLS_UPCASE
GNLS_KBSTUB     EQU     GNLS_OFF + 1ACh ; five bytes: where INT 09h ends in a
GNLS_STUBLEN    EQU     5               ; DOS box once KEYB has loaded a layout
                                        ; (IO\KEYBD.INC, kb_hlt)
GNLS_BRKSTUB    EQU     GNLS_OFF + 1B1h ; seven bytes: DOS's INT 1Bh handler,
GNLS_BRKLEN     EQU     7               ; "mov cs:[GNLS_BRKFLAG],3 / iret"
GNLS_BRKFLAG    EQU     GNLS_OFF + 1B8h ; db - 3 when the Break key has been
                                        ; pressed and the console has not
                                        ; read it yet: MS-DOS's ALTAH.  See
                                        ; kb_break in IO\KEYBD.INC
GNLS_END        EQU     GNLS_OFF + 1B9h
GNLS_ACCENTS    EQU     26h             ; 80h-A5h, which vdm_nlsacc weighs

V86_TPA         EQU     000059D0h
V86_TPA_SEG     EQU     059Dh
V86_TPA_TOP     EQU     000A0000h       ; THE CEILING, NOT THE TOP.  Where the
                                        ; arena really ends is what the BIOS
                                        ; says at 40:13 and is decided at run
                                        ; time - see lm_init and lm_top.  640K
                                        ; is the most there can ever be, which
                                        ; is what this is for.

;---------------------------------------------------------------------
; Memory control blocks, the DOS memory arena, unchanged since 1983.
; One 16-byte header in front of every block, chained by size, the
; last one marked 'Z'.  Programs walk this chain - MEM does, and so do
; a surprising number of games - so it is the real thing and not a
; convenient approximation.
;---------------------------------------------------------------------
; RMCB_, not MCB_: ARENA.INC already owns MCB_* for the kernel's own
; 32-bit block header, which is a different thing at a different size.
; These are the real-mode ones a DOS program can see.
RMCB_SIG        EQU     00h                     ; byte 'M', or 'Z' if last
RMCB_OWN        EQU     01h                     ; word PSP segment, 0 = free
RMCB_LEN        EQU     03h                     ; word paragraphs, excl. header
RMCB_NAME       EQU     08h                     ; 8 bytes
RMCB_SIZE       EQU     10h

;---------------------------------------------------------------------
; The "list of lists" a 16-BIT guest gets back from INT 21h AH=52h.
;
; The kernel's own 52h (fn52) answers a flat 32-bit pointer to dos_lol,
; which is right for a D32 program and useless to a DOS box: a guest
; can only hold an address as a segment and an offset, and dos_lol
; lives above 1MB where no real-mode pointer reaches.  So the VDM
; answers this structure instead - the same call, a shape a real-mode
; program can actually follow.
;
; ONE FIELD HERE IS A CONTRACT AND THE REST ARE COURTESY.  The word
; BELOW the returned pointer is the first memory control block, it has
; meant that in every DOS since 2.0, and it is what a memory-mapping
; tool is really after when it makes this call.  Everything else moved
; between versions, so a tool that reads it hedges - which is what
; makes the rest safe to answer honestly rather than convincingly.
;
; WHAT THE POINTERS SAY.  PM-DOS had no DPBs, no SFT chain in DOS's
; shape, no CDS array and no FCB table, so those four answered
; FFFF:FFFF - the sentinel DOS itself uses for "the chain ends here",
; on the belief that a walker tests for it before it dereferences
; anything.  Two programs did not: WIN.COM walked the file tables and
; MSD added up the first DPB, and three of the four are real chains
; now (GSFT_, GCDS_, GDPB_).  The FCB table still says FFFF:FFFF.  The
; device chain was always different, because PM-DOS genuinely has
; devices, so it gets one real terminated entry.
;
; Offsets here are from the SEGMENT BASE, not from the returned
; pointer, which sits GLOL_PTR bytes in.  Subtract 26h to read them
; against a DOS reference - the list starts where DOS 5's SysInitVars
; does (DOSDATA, above), with the first MCB's word in front of it.
;---------------------------------------------------------------------
GLOL_DOSVER     EQU     04h             ; dw - DOS 5's DataVersion, 1: what
                                        ; SHARE checks before it believes
                                        ; anything else in the segment
GLOL_MCBSEG     EQU     24h             ; dw - first MCB.  [ES:BX-2]
GLOL_PTR        EQU     26h             ; ES:BX is handed out pointing here
GLOL_DPB        EQU     26h             ; dd - +00 first drive parameter block
GLOL_SFT        EQU     2Ah             ; dd - +04 first system file table
GLOL_CLOCK      EQU     2Eh             ; dd - +08 the CLOCK$ device
GLOL_CON        EQU     32h             ; dd - +0C the console device
GLOL_MAXSEC     EQU     36h             ; dw - +10 largest sector of any block
GLOL_BUFFERS    EQU     38h             ; dd - +12 the disk buffer chain
GLOL_CDS        EQU     3Ch             ; dd - +16 the current directory array
GLOL_FCB        EQU     40h             ; dd - +1A the system FCB table
GLOL_PROTFCB    EQU     44h             ; dw - +1E FCBs kept from recycling
GLOL_NBLOCK     EQU     46h             ; db - +20 block devices, filled per call
GLOL_LASTDRV    EQU     47h             ; db - +21 LASTDRIVE
GLOL_NUL        EQU     48h             ; +22 the NUL driver header, and with
                                        ; it the head of the device chain
GLOL_NJOIN      EQU     5Ah             ; db - +34 JOIN'ed drives, none

; THE TAIL OF THE STRUCTURE, AND WHY IT IS HERE AT ALL.
;
; The list of lists did not stop at the JOIN count in DOS 5, and this
; one did: the device headers began immediately afterwards, on top of
; eight documented fields.  A program reading the boot drive out of
; LoL+43h got the high byte of the CON header's interrupt entry; one
; reading the extended memory size out of LoL+45h got the letters "ON"
; out of the word 'CON     ' - twenty thousand and forty-seven
; kilobytes, from a machine with a hundred and twenty-eight megabytes.
;
; Nothing here was invented for a program to find.  These are fields
; MS-DOS 5.0 and 6.x publish at fixed offsets, which means a memory
; reporter written against them reads SOMETHING whatever we do; the
; only choice is whether it reads an answer or a device name.  That is
; the same argument the FFFF:FFFF pointers above are made of, one step
; further along: say nothing, but say it in the right place.
GLOL_SPECIAL    EQU     5Bh             ; dw - +35 "special code segment",
                                        ; unused from DOS 5 onwards
GLOL_SETVER     EQU     5Dh             ; dd - +37 the SETVER table
GLOL_CPFIX      EQU     61h             ; dw - +3B Microsoft's copy-protection
                                        ; .COM fixup entry
GLOL_A20PSP     EQU     63h             ; dw - +3D PSP of the last program
                                        ; loaded, for disabling A20
GLOL_NBUF       EQU     65h             ; dw - +3F disk buffers
GLOL_NLOOK      EQU     67h             ; dw - +41 lookahead buffers
GLOL_BOOTDRV    EQU     69h             ; db - +43 boot drive, 1 = A
GLOL_DWMOVE     EQU     6Ah             ; db - +44 386 dword moves available
GLOL_EXTMEM     EQU     6Bh             ; dw - +45 extended memory, KB
GLOL_TAIL       EQU     6Dh             ; +47 - and there the structure ends

; Past the list of lists proper, and in the same block for the same
; reason: THESE ARE THE OTHER THINGS A GUEST IS HANDED A POINTER TO.
; 52h was not a special case, it was the first case - every INT 21h
; call that answers an ADDRESS has to answer one a real-mode program
; can hold, and a kernel pointer above 1MB is not one.  Keeping them
; here means the handlers return a flat address inside this block and
; the bridge converts it the same way for all of them.
;
; They live past SHARE's jump table now, in the bytes DOS 5 keeps its
; own variables in and nothing outside DOS reads, which is where
; anything of ours belongs: an offset somebody else reads is not ours
; to spend.
GLOL_JSHARE     EQU     90h             ; 15 far pointers - SHARE's jump table,
                                        ; where SHARE and VSHARE look for it.
                                        ; RMDOS fills it; this kernel leaves
                                        ; it zero, calling none of it
GLOL_RETF       EQU     0D0h            ; db - a far return, which is what both
                                        ; driver entries below point at: they
                                        ; are FAR CALL targets, and a program
                                        ; that calls one must come back
GLOL_MEDIA      EQU     0D1h            ; db - 1Bh/1Ch hand back DS:BX
                                        ; pointing at the media descriptor
                                        ; byte of the drive just asked about
GLOL_DBCS       EQU     0D2h            ; dw - 63h hands back DS:SI pointing
                                        ; at the DBCS lead-byte table, and a
                                        ; single zero word IS the table: no
                                        ; ranges, which is the truth for
                                        ; every codepage PM-DOS has

;---------------------------------------------------------------------
; THE DEVICE CHAIN, and it is a real one now.
;
; It shipped as a single synthetic NUL header - enough for a walker to
; start and stop, and a fiction about what the machine has.  PM-DOS
; has had four kinds of character device since v0.30 (dev_tab), so it
; can afford the truth: one header each, chained in the order DOS
; chained them, ending where DOS ends it.
;
; NUL IS THE HEAD AND THAT IS NOT ARBITRARY.  The list of lists points
; at it, every device walker starts from it, and DOS itself put NUL
; first so that a loaded driver could be inserted immediately after
; without moving the anchor.  That is the hook DEVICE= will need.
;
; The units are NOT separate headers.  LPT1-3 are one PRN driver with
; three of them and COM1-4 one AUX driver with four, exactly as
; dev_tab already says, because that is what a unit number is for.
;
; CLOCK$ ENDS THE CHAIN, after PRN, and the list of lists' pointer
; (LoL+08h) is its header, as MS-DOS 6.22 has both: NUL, the loaded
; drivers, CON, AUX, PRN, CLOCK$ 8008h, then its disks and ports
; (measured, CLK54.TXT 2.6).  The kernel serves CLOCK$ (dev_tab), so
; its header is one more RETF pair, here at GLOL_HCLOCK.  The chain
; ended at PRN and LoL+08h was FFFF:FFFF until 2026-12-21
; (AFTER-REVIEW item 54 Q3).
;---------------------------------------------------------------------
DEVH_NEXT       EQU     00h             ; dd - FFFF:FFFF ends the chain
DEVH_ATTR       EQU     04h             ; dw
DEVH_STRAT      EQU     06h             ; dw - offset of the strategy entry
DEVH_INTR       EQU     08h             ; dw - offset of the interrupt entry
DEVH_NAME       EQU     0Ah             ; 8 bytes, blank padded
DEVH_LEN        EQU     12h

; GLOL_H* are the HEADERS.  GLOL_CON above is the list of lists' own
; pointer AT the console header and is a different thing at a
; different offset - hence the H, which is not decoration.
GLOL_HNUL       EQU     GLOL_NUL        ; the head, already inside the LoL
GLOL_HCON       EQU     0DAh            ; and RMDOS's are at the same three
GLOL_HAUX       EQU     0ECh            ; addresses (RL_DEVS), so that a
GLOL_HPRN       EQU     0FEh            ; loaded driver's link to the kernel's
                                        ; CON is a link to RMDOS's after the
                                        ; handover - see PARK.INC
GLOL_HCLOCK     EQU     2F0h            ; CLOCK$, past the country tables:
                                        ; the kernel's alone.  RMDOS's is
                                        ; in its own code (RMDEV3.INC
                                        ; rd_clkhdr), and RMDOS clears
                                        ; this while it runs (RMSTK.INC)
GLOL_FSHARE     EQU     303h            ; db - SHARE's "installed" flag: 0

; UMB_HEAD, AND IT IS NOT PART OF THE LIST OF LISTS AT ALL.
;
; It is a word in the DOS DATA SEGMENT at a fixed offset - the segment
; 52h answers in ES, not the pointer it answers in BX - and it is
; where UPPER MEMORY BEGINS.  MS-DOS 6's own MEM.EXE reads it as
; literally as this: take ES from 52h, force the offset to 008Ch,
; read the word, and then for every block in the chain ask "is this
; segment below it?"  Below is conventional; at or above is upper.
;
; PM-DOS left those two bytes as whatever was in the paragraph, and
; the consequences were the whole of the report being wrong: the
; ENTIRE arena classified as upper memory, conventional showing not
; one free byte in it, and therefore a largest-executable-program
; size of nothing on a machine with 600K free.  Every absurd figure
; came from that one uninitialised word.
;
; FFFFh is the value DOS itself uses for "no upper memory": MS-DOS
; 6.22's word at 8Ch is FFFFh without DOS=UMB (measured, 2026-12-04).
; No segment can be at or above FFFFh, so every block
; is conventional - which was the whole truth until v0.38 and is still
; the answer whenever DOS=UMB is absent.
;
; WHEN THERE ARE UMBs THIS DOES NOT POINT AT ONE.  It points at the
; LAST PARAGRAPH OF CONVENTIONAL MEMORY, which holds the header of a
; system-owned block spanning the display and the ROMs; the first real
; upper block is the one after that.  It reads like an off-by-one and
; it is the only arrangement that works, because a block's header has
; to live at an address something is willing to store sixteen bytes
; at, and the first paragraph above conventional memory is the frame
; buffer.  MS-DOS 6.22 puts it in exactly the same place: 9FFFh with
; 640K (measured, 2026-12-04).  See UMB.INC.
GLOL_UMBHEAD    EQU     8Ch             ; dw - where upper memory starts
GLOL_SIZE       EQU     GLOL_HPRN + DEVH_LEN
                                        ; and it lives at DOSDATA, below the
                                        ; arena - not in it

; Attribute words.  Bit 15 says character device and the rest say what
; kind of one.
;
; THE WORDS ARE MS-DOS 6.22'S WHERE PM-DOS ANSWERS WHAT EACH BIT PROMISES
; (measured, KERN3\src\K3D.ASM, 2026-12-09: NUL 8004h, CON 8013h, AUX and
; COM1-4 8000h, PRN and LPT1-3 A0C0h, CLOCK$ 8008h, its disks 08C2h).
;
; CON SETS BIT 4, "this console takes INT 29h", the fast write: a DOS
; box's INT 29h writes the character (VDM.INC vdm_s29) - it was an IRET
; that lost it, and the bit was left clear until 2026-12-09 so that no
; program would choose that path.
;
; PRN IS A0C0h, AS 6.22's IS.  Bits 6 and 7 - the generic IOCTL and its
; query - are 44h's 0Ch and 10h, which PRN answers (INT21.INC
; f44_prnioc, f44_qchar).  Bit 13, "output until busy", tells a program
; that sends requests to the driver itself that PRN takes a write of
; many bytes and may take only some; nothing here calls through these
; headers (their entries are a RETF), and 4400h, the chain and a
; critical error's header show the word 6.22 shows.  It was 8000h until
; 2026-12-09 and 80C0h until 2026-12-21 (AFTER-REVIEW item 49 D1; RMDOS
; has said A0C0h since item 36, RMINFO.INC rsi_devtab).  COM1-4 and
; LPT1-3 have no headers of their own in the chain here (dev_tab); a
; critical error on LPTn or COMn shows a copy of PRN's or AUX's with the
; port's name, and one on CLOCK$ its header in the chain (CRITERR.INC).
DEV_ATTR_NUL    EQU     8004h           ; character, and the bit bucket
DEV_ATTR_CON    EQU     8013h           ; character, INT 29h, stdout, stdin
DEV_ATTR_AUX    EQU     8000h           ; character, and nothing special
DEV_ATTR_PRN    EQU     0A0C0h          ; character, output until busy,
                                        ; generic IOCTL, query
DEV_ATTR_CLOCK  EQU     8008h           ; character, and the clock
DEV_ATTR_CHAR   EQU     8000h           ; the bit that says which kind
DEV_ATTR_IOCTL  EQU     4000h           ; takes IOCTL read and write (02h-05h)
DEV_ATTR_OCRM   EQU     0800h           ; wants to hear about opens and closes
DEV_ATTR_GENIOCTL EQU   0040h           ; takes the generic IOCTL (0Ch/0Dh)
DEV_ATTR_BIG    EQU     0002h           ; block only: understands a 32-bit
                                        ; sector number in a request packet
DEV_ATTR_QUERY  EQU     0080h           ; takes the generic IOCTL's query
                                        ; (44h 10h/11h)
; What 4409h answers for a drive (INT21.INC f44_remote), as MS-DOS 6.22
; answers with its drivers' words: the kernel's own disks as IO.SYS's
; disk driver - open, close and removable media (4408h), the query
; (4411h), the generic IOCTL (440Dh-440Fh), 32-bit sectors - and a
; 32-bit driver's unit (RAMDISK.SYS) as RAMDRIVE.SYS's header says.
DEV_ATTR_DISK   EQU     DEV_ATTR_OCRM OR DEV_ATTR_QUERY OR DEV_ATTR_GENIOCTL OR DEV_ATTR_BIG
DEV_ATTR_D32    EQU     DEV_ATTR_OCRM

;---------------------------------------------------------------------
; THE REQUEST PACKET - how a loaded driver is spoken to.
;
; The four devices above are 32-bit code inside the kernel and are
; called as subroutines; a DEVICE= driver is 16-bit real-mode code
; that has never heard of any of that, and the only thing it
; understands is this structure.  DOS builds one, points ES:BX at it,
; far-calls the driver's STRATEGY entry to hand it over, and then
; far-calls the INTERRUPT entry to make it happen.  Two entries for
; one operation is an artefact of a 1981 plan for asynchronous
; drivers that never arrived; every driver ever shipped saves the
; pointer in the first and does the work in the second, and a DOS
; that called only the second would break all of them.
;
; The packet is the caller's memory and the driver writes its answer
; back into it - REQ_STATUS, and for INIT the address where the
; resident part ends.
;---------------------------------------------------------------------
REQ_LEN         EQU     00h             ; db - size of this packet
REQ_UNIT        EQU     01h             ; db - which unit, block drivers only
REQ_CMD         EQU     02h             ; db - DEVC_*
REQ_STATUS      EQU     03h             ; dw - DEVS_*, written by the driver
REQ_RESERVED    EQU     05h             ; 8 bytes DOS keeps its queue in
REQ_HDRLEN      EQU     0Dh

; INIT (command 0).  What goes in is a pointer to the rest of the
; CONFIG.SYS line; what comes back is where the driver's resident part
; ends, and everything above that address is handed straight back.
REQI_UNITS      EQU     0Dh             ; db - units, block drivers only
REQI_ENDOFF     EQU     0Eh             ; dw } the first byte NOT kept
REQI_ENDSEG     EQU     10h             ; dw
REQI_ARGOFF     EQU     12h             ; dw } in: the command line
REQI_ARGSEG     EQU     14h             ; dw   out: the BPB array, block only
REQI_DRIVE      EQU     16h             ; db - first drive letter, block only
REQI_LEN        EQU     17h

; Character read and write (commands 4, 8 and 9).
REQC_MEDIA      EQU     0Dh             ; db - media descriptor, block only
REQC_BUFOFF     EQU     0Eh             ; dw } where the bytes go or come from
REQC_BUFSEG     EQU     10h             ; dw
REQC_COUNT      EQU     12h             ; dw - in: wanted; out: transferred
REQC_SECTOR     EQU     14h             ; dw - block drivers only
REQC_LEN        EQU     16h

; ...and the DOS 4 form of that sector number, for a volume past the
; 65535 sectors a word can name.  FFFFh in the word above says "look
; here instead", and only a driver with DEV_ATTR_BIG set understands
; it - one written earlier reads the word and transfers to sector
; 65535, successfully, which is the worst way to be wrong.
REQC_HUGE       EQU     16h             ; dd - the real sector number
REQC_HUGELEN    EQU     1Ah

; A BLOCK DRIVER'S BPB is not a boot sector and does not have a boot
; sector's offsets: it begins at what a boot sector calls BPB_BPS, so
; every field is 0Bh lower.  Spelled out rather than biased, because a
; bias applied once too often is a number that still looks plausible.
DBPB_BPS        EQU     00h             ; dw - bytes per sector
DBPB_SPC        EQU     02h             ; db - sectors per cluster
DBPB_TOTSEC16   EQU     08h             ; dw - 0 if it needs 32 bits
DBPB_MEDIA      EQU     0Ah             ; db
DBPB_TOTSEC32   EQU     15h             ; dd

; Non-destructive read (command 5) puts the byte it peeked here.
REQP_CHAR       EQU     0Dh             ; db
REQP_LEN        EQU     0Eh

DEVC_INIT       EQU     0
DEVC_MEDIACHK   EQU     1
DEVC_BUILDBPB   EQU     2
DEVC_IOCTLIN    EQU     3
DEVC_READ       EQU     4
DEVC_PEEK       EQU     5               ; non-destructive read
DEVC_INSTAT     EQU     6
DEVC_INFLUSH    EQU     7
DEVC_WRITE      EQU     8
DEVC_WRITEVFY   EQU     9
DEVC_OUTSTAT    EQU     10
DEVC_OUTFLUSH   EQU     11
DEVC_IOCTLOUT   EQU     12
DEVC_OPEN       EQU     13
DEVC_CLOSE      EQU     14
DEVC_REMOVABLE  EQU     15
DEVC_OUTBUSY    EQU     16
DEVC_GENIOCTL   EQU     19

; The generic IOCTL (command 19, 13h): what 440Ch hands the driver.
REQG_CAT        EQU     0Dh             ; db - the category, from CH
REQG_MINOR      EQU     0Eh             ; db - the function, from CL
REQG_SI         EQU     0Fh             ; dw - the caller's SI and DI,
REQG_DI         EQU     11h             ; dw   passed through
REQG_PKTOFF     EQU     13h             ; dw } the caller's block
REQG_PKTSEG     EQU     15h             ; dw }
REQG_LEN        EQU     17h

DEVS_DONE       EQU     0100h           ; the driver is finished
DEVS_BUSY       EQU     0200h
DEVS_ERROR      EQU     8000h           ; and the low byte says which

; These offsets are a published layout, not an internal one - they are
; what a DOS program compiled in 1989 expects to find - so a later edit
; that inserts a field is a bug the assembler should catch rather than
; something a guest discovers by walking off the end of a chain.  A
; device header is 18 bytes and the JOIN count follows it; the RETF the
; two driver entries point at follows that; and the whole thing has to
; fit in the block vdm_lolinit asks lm_alloc for.
IF GLOL_NJOIN NE GLOL_NUL + DEVH_LEN
        .ERR    <GLOL: the NUL device header is not 18 bytes>
ENDIF
IF GLOL_SPECIAL NE GLOL_NJOIN + 1
        .ERR    <GLOL: the DOS 5 tail does not follow the JOIN count>
ENDIF
IF GLOL_SETVER NE GLOL_SPECIAL + 2
        .ERR    <GLOL: the SETVER pointer is not at LoL+37h>
ENDIF
IF GLOL_NBUF NE GLOL_A20PSP + 2
        .ERR    <GLOL: the buffer count is not at LoL+3Fh>
ENDIF
IF GLOL_BOOTDRV NE GLOL_NLOOK + 2
        .ERR    <GLOL: the boot drive is not at LoL+43h>
ENDIF
IF GLOL_EXTMEM NE GLOL_DWMOVE + 1
        .ERR    <GLOL: the extended memory size is not at LoL+45h>
ENDIF
IF GLOL_TAIL NE GLOL_EXTMEM + 2
        .ERR    <GLOL: the documented structure does not end at LoL+47h>
ENDIF
IF GLOL_UMBHEAD LT GLOL_TAIL
        .ERR    <GLOL: UMB_HEAD is inside the list of lists>
ENDIF
IF GLOL_JSHARE LT GLOL_UMBHEAD + 4
        .ERR    <GLOL: SHARE's jump table is not past UMB_HEAD and START_ARENA>
ENDIF
IF GLOL_RETF LT GLOL_JSHARE + 15 * 4
        .ERR    <GLOL: ours has been put inside SHARE's jump table>
ENDIF
IF GLOL_MEDIA NE GLOL_RETF + 1
        .ERR    <GLOL: the media byte does not follow the driver return>
ENDIF
IF GLOL_HCON LT GLOL_DBCS + 8
        .ERR    <GLOL: the device chain overlaps the DBCS table or the FCB table after it>
ENDIF
IF GLOL_HAUX NE GLOL_HCON + DEVH_LEN
        .ERR    <GLOL: the CON header is not 18 bytes>
ENDIF
IF GLOL_HPRN NE GLOL_HAUX + DEVH_LEN
        .ERR    <GLOL: the AUX header is not 18 bytes>
ENDIF
IF GNLS_OFF LT GLOL_SIZE + 1Ch
        .ERR    <GNLS: the country tables are on top of the device headers or RMDOS's DOSMGR table>
ENDIF
IF GNLS_END GT GLOL_HCLOCK
        .ERR    <GNLS: the country tables run into the CLOCK$ header>
ENDIF
IF GLOL_HCLOCK + DEVH_LEN GT GLOL_FSHARE
        .ERR    <GLOL: the CLOCK$ header runs into SHARE's flag>
ENDIF
IF DOSDATA + DOSDATA_SIZE NE V86_TPA
        .ERR    <GLOL: the DOS data segment does not end where the arena begins>
ENDIF
IF GSFT_OFF + GSFT_SIZE GT GCDS_OFF
        .ERR    <GSFT: block 1 of the file table runs into the current directories>
ENDIF
IF GSFT2_OFF + GSFT2_SIZE GT GDPB_OFF
        .ERR    <GSFT: block 2 of the file table runs into the drive parameter blocks>
ENDIF

;---------------------------------------------------------------------
; 38h country information, as DOS 3.0 and later lay it out.  34 bytes,
; and PM-DOS answers exactly one country - see fn38.
;---------------------------------------------------------------------
CTRY_DATEFMT    EQU     00h             ; dw  0 = mm/dd/yy, 1 = dd/mm/yy
CTRY_CURRENCY   EQU     02h             ; 5 bytes ASCIZ
CTRY_THOUSANDS  EQU     07h             ; 2 bytes ASCIZ
CTRY_DECIMAL    EQU     09h             ; 2 bytes ASCIZ
CTRY_DATESEP    EQU     0Bh             ; 2 bytes ASCIZ
CTRY_TIMESEP    EQU     0Dh             ; 2 bytes ASCIZ
CTRY_CURRFMT    EQU     0Fh             ; db  bit 0 clear = symbol leads
CTRY_CURRDIGITS EQU     10h             ; db  digits after the point
CTRY_TIMEFMT    EQU     11h             ; db  bit 0 clear = 12-hour
CTRY_CASEMAP    EQU     12h             ; dd  FAR CALL, AL = char to map
CTRY_LISTSEP    EQU     16h             ; 2 bytes ASCIZ
CTRY_RESERVED   EQU     18h             ; 10 bytes
CTRY_SIZE       EQU     22h

CTRY_USA        EQU     1               ; the country the kernel has built in
CTRY_CP437      EQU     437             ; ...and its code page

;---------------------------------------------------------------------
; COUNTRY.SYS, as MS-DOS lays it out and COUNTRY= reads it (DOS\NLS.INC;
; TOOLS\MKNLS.PS1 writes PM-DOS's own).  A header, a list of country
; and code page pairs, and for each pair a list of tables by number.
;---------------------------------------------------------------------
CSYS_TYPE       EQU     12h             ; db - 1, the only kind there is
CSYS_LIST       EQU     13h             ; dd - where the list of pairs is
CSYS_HDRLEN     EQU     17h
CSE_LEN         EQU     00h             ; dw - bytes in the entry after this
CSE_COUNTRY     EQU     02h             ; dw
CSE_PAGE        EQU     04h             ; dw
CSE_TABLES      EQU     0Ah             ; dd - where its list of tables is
CSE_SIZE        EQU     0Eh
CSB_LEN         EQU     00h             ; dw - bytes in the entry after this
CSB_ID          EQU     02h             ; dw - CSI_*
CSB_DATA        EQU     04h             ; dd - where the table is
CSB_SIZE        EQU     08h
CSD_LEN         EQU     08h             ; dw - after FFh and a seven-letter name
CSD_DATA        EQU     0Ah             ; and the bytes
CSI_INFO        EQU     1               ; country, code page, 38h's 34 bytes
CSI_UCASE       EQU     2               ; 128 bytes: 80h-FFh in upper case
CSI_COLLATE     EQU     6               ; 256 bytes: a weight a character
CSI_YESNO       EQU     35              ; the letter for yes, 0, for no, 0
CSI_UNICODE     EQU     80h             ; 128 words: what 80h-FFh are in
                                        ; UCS-2.  PM-DOS's own table:
                                        ; MS-DOS's file has none, and
                                        ; MS-DOS passes one over
CSYS_MAXLIST    EQU     512             ; pairs in a file, at most
CSYS_MAXTAB     EQU     16              ; tables a pair, at most

;---------------------------------------------------------------------
; A KEYBOARD LAYOUT, as KEYB hands it to the kernel (21h/F1h AL=22h) and
; as it lies in KEYBOARD.SYS (TOOLS\MKNLS.PS1): a header, six bytes for
; each key the layout names, and the dead keys.
;
; A KEY is its scan code, a flag byte and four characters: alone, with
; Shift, with AltGr, with AltGr and Shift.  Zero is no character.  A
; flag from KBLK_DEAD up says that level's byte is not a character but
; the number of a dead key.  KBLK_CAPS says Caps Lock shifts the key.
;
; A DEAD KEY is the character it types by itself, a count, and that
; many pairs: a letter, and what the accent makes of the letter.
;
; The kernel keeps the record as it was handed over and reads it at
; every key press, so everything in it is checked once, on the way in
; (kl_check in INT21.INC).
;---------------------------------------------------------------------
KBL_SIG         EQU     00h             ; dw - KBL_MAGIC
KBL_CODE        EQU     02h             ; two letters: 'GR'
KBL_ID          EQU     04h             ; dw - the keyboard ID, KEYB's /ID
KBL_PAGE        EQU     06h             ; dw - the code page its bytes are in
KBL_NKEYS       EQU     08h             ; db
KBL_NDEAD       EQU     09h             ; db
KBL_DECIMAL     EQU     0Ah             ; db - what the keypad's '.' key types
KBL_FLAGS       EQU     0Bh             ; db - KBLF_*
KBL_KEYS        EQU     0Ch             ; and the keys start here
KBL_MAGIC       EQU     4C4Bh           ; 'K','L'
KBLF_ALTGR      EQU     01h             ; the right Alt key is AltGr
KBLK_SCAN       EQU     0               ; a key: its scan code,
KBLK_FLAGS      EQU     1               ; KBLK_CAPS and the four KBLK_DEAD bits,
KBLK_CHARS      EQU     2               ; and four bytes
KBLK_LEN        EQU     6
KBLK_CAPS       EQU     01h
KBLK_DEAD       EQU     10h             ; ...shifted left by the level
KBL_MAXKEYS     EQU     64
KBL_MAXDEAD     EQU     16
KBL_MAX         EQU     768             ; the longest record taken

; 21h/F1h AL=22h, the function in bits 16-23 of EAX.  Native programs
; only - KEYB.COM is one.
;   KYF_SET    EDX -> a record, ECX = its length: make it the layout,
;              and the keyboard national
;   KYF_GET    EDI -> KBL_KEYS bytes for the header of the layout in
;              use -> EAX = 0 none loaded, 1 loaded and the keyboard
;              is the US one for now (Ctrl+Alt+F1), 2 loaded and in use
;   KYF_MODE   DL = 0 the US keyboard, 1 the layout: what Ctrl+Alt+F1
;              and Ctrl+Alt+F2 do
;   KYF_OFF    forget the layout
KYF_SET         EQU     0
KYF_GET         EQU     1
KYF_MODE        EQU     2
KYF_OFF         EQU     3

;---------------------------------------------------------------------
; The real-mode PSP a DOS program is entitled to.  Same 100h bytes
; DOS built; the fields it actually reads are the memory top, the
; saved vectors, the parent, the environment and the command tail.
;---------------------------------------------------------------------
RSP_INT20       EQU     00h                     ; dw 20CDh
RSP_MEMTOP      EQU     02h                     ; dw - first paragraph past us
RSP_DISP        EQU     05h                     ; far call to the DOS dispatcher
RSP_TERM        EQU     0Ah                     ; dd - saved INT 22h
RSP_CTRLC       EQU     0Eh                     ; dd - saved INT 23h
RSP_CRITERR     EQU     12h                     ; dd - saved INT 24h
RSP_PARENT      EQU     16h                     ; dw - parent PSP segment
RSP_JFT         EQU     18h                     ; 20 bytes, FFh = closed
RSP_ENV         EQU     2Ch                     ; dw - environment segment
RSP_STACK       EQU     2Eh                     ; dd - SS:SP of the last INT 21h:
                                                ; DOS's stamp, which the kernel
                                                ; never reads and only the park
                                                ; writes (park_frames)
RSP_JFTLEN      EQU     32h                     ; dw - 20
RSP_JFTPTR      EQU     34h                     ; dd - far pointer to the JFT
RSP_NEXT        EQU     38h                     ; dd - FFFF:FFFF from 26h: DOS's
                                                ; chain of a server's PSPs
RSP_VERSION     EQU     40h                     ; dw - what 30h tells it (SETVER)
RSP_DOSCALL     EQU     50h                     ; INT 21h / RETF
RSP_FCB1        EQU     5Ch
RSP_FCB2        EQU     6Ch
RSP_TAIL        EQU     80h                     ; len, text, 0Dh
RSP_SIZE        EQU     100h

;---------------------------------------------------------------------
; The MZ header, at the front of every DOS .EXE.
;
; Two fields are easy to get wrong.  CBLP is the number of valid bytes
; in the LAST page, and zero means the last page is FULL, not empty.
; MAXALLOC is what the program would LIKE and is 0FFFFh in almost every
; file ever linked, which is why "allocate maxalloc" always fails and
; the loader is really driven by MINALLOC.
;---------------------------------------------------------------------
EXE_SIG         EQU     00h                     ; 'MZ', or 'ZM' from some
EXE_CBLP        EQU     02h                     ; bytes used in the last page
EXE_CP          EQU     04h                     ; pages of 512, last included
EXE_CRLC        EQU     06h                     ; relocation entries
EXE_CPARHDR     EQU     08h                     ; header size in paragraphs
EXE_MINALLOC    EQU     0Ah                     ; paragraphs needed past the image
EXE_MAXALLOC    EQU     0Ch                     ; paragraphs wanted past the image
EXE_SS          EQU     0Eh                     ; stack segment, to be relocated
EXE_SP          EQU     10h
EXE_CSUM        EQU     12h                     ; nobody has ever checked this
EXE_IP          EQU     14h
EXE_CS          EQU     16h                     ; code segment, to be relocated
EXE_LFARLC      EQU     18h                     ; file offset of the fixup table
EXE_OVNO        EQU     1Ah                     ; overlay number, 0 = the program
EXE_HDRLEN      EQU     1Ch                     ; what we read to decide
EXE_LFANEW      EQU     3Ch                     ; dd - where the newer header is,
                                                ; in a file whose EXE_LFARLC is
                                                ; 40h or more: 'NE', 'PE' - or
                                                ; a D32 image's 'CD'

EXE_MZ          EQU     5A4Dh                   ; 'M','Z' as a little-endian word
EXE_ZM          EQU     4D5Ah

;---------------------------------------------------------------------
; 21h/F1h AL=8 - one block of one memory arena, in a shape that does
; not depend on which arena it came out of.
;
; Both chains are walked by index rather than by following pointers,
; because the caller can no longer follow one: a program's whole view
; of memory is its own slot now.  A walker asks for block 0, then 1,
; and stops when it is told there is no such block.
;---------------------------------------------------------------------
F8_SIG          EQU     0               ; dd - 'M' used, 'Z' free, 'E' end
F8_SIZE         EQU     4               ; dd - payload bytes
F8_OWNER        EQU     8               ; dd - owner id, or PSP segment in
                                        ;      the conventional arena
F8_ADDR         EQU     12              ; dd - where the block is, flat
F8_LEN          EQU     16

F8_ARENA        EQU     0               ; DL: the kernel's, above 2MB
F8_CONV         EQU     1               ; DL: the one a DOS box lives in
F8_UPPER        EQU     2               ; DL: the upper half of that same
                                        ; chain, when DOS=UMB built one

;---------------------------------------------------------------------
; How a V86 DOS call's pointer arguments have to be translated.  The
; guest says DS:DX; the kernel's own handlers want one flat address.
;---------------------------------------------------------------------
P_DX            EQU     01h                     ; DS:DX
P_SI            EQU     02h                     ; DS:SI
P_DI            EQU     04h                     ; ES:DI
P_BX            EQU     08h                     ; ES:BX
P_BXD           EQU     10h                     ; ...but DS:BX, with P_BX.
                                                ; 7305h is the one call that
                                                ; wants BX against DS, and
                                                ; only a segmented caller can
                                                ; tell the difference - a flat
                                                ; one has a pointer either way,
                                                ; which is why this is a
                                                ; modifier and not a bit of
                                                ; its own

;---------------------------------------------------------------------
; EFLAGS bits the monitor cares about
;---------------------------------------------------------------------
EFL_IF          EQU     00000200h
EFL_TF          EQU     00000100h
EFL_DF          EQU     00000400h
EFL_OF          EQU     00000800h
EFL_IOPL        EQU     00003000h
EFL_NT          EQU     00004000h
EFL_VM          EQU     00020000h
EFL_VIF         EQU     00080000h               ; a box's interrupt flag, under
EFL_VIP         EQU     00100000h               ; VME, and "one is owed to it"

; The flags a V86 guest may own: CF PF AF ZF SF TF DF OF.  IF is
; virtualised and IOPL and VM are the monitor's.  TF is the guest's
; since 2026-12-24, because DEBUG's T and P need it: each instruction
; with TF set ends in INT 1 through the box's own vector table, as on
; the 8086, and an interrupt the monitor delivers clears TF in the
; flags the handler runs under (v86_deliverto), as the 8086 does.  A
; guest that sets it by accident runs slowly through the BIOS's INT 1,
; as it would on the real machine.  NT is left out, and for a sharper
; reason: NT turns IRET into a task switch, and a guest is never
; allowed to arrange one of those.
V86_UFLAGS      EQU     00000DD5h

; ...but NOT OWNING A FLAG AND NOT SEEING IT ARE DIFFERENT THINGS, and
; the monitor used to confuse them.  IOPL and NT must never reach the
; real EFLAGS a guest runs under - that part above is right - yet a
; program is entitled to read back what it wrote, because that is how
; every 286-versus-386 test ever written works: set bits 12 to 14 with
; POPF, read them back with PUSHF, and conclude 286 if they would not
; stick.  Masking them out of the ANSWER as well made a 486 report
; itself as a 286, which is what Windows for Workgroups 3.11 was
; complaining about when it said it required an 80386.
;
; So they are virtualised exactly as IF already was: kept in a shadow
; the monitor owns, folded back into every flags image the guest is
; shown, and never once written to the flags the CPU runs on.
V86_VFLAGS      EQU     EFL_IOPL OR EFL_NT

;---------------------------------------------------------------------
; V86 register context, passed to IOS_V86RUN in ESI.
;
; The first eight dwords are in PUSHAD order on purpose: the monitor
; saves the guest's registers with one PUSHAD and copies the block
; straight out.  ESP there is the ring-0 ESP and is overwritten with
; the guest's own SP, which lives in the interrupt frame.
;---------------------------------------------------------------------
V86C_EDI        EQU     00h
V86C_ESI        EQU     04h
V86C_EBP        EQU     08h
V86C_ESP        EQU     0Ch
V86C_EBX        EQU     10h
V86C_EDX        EQU     14h
V86C_ECX        EQU     18h
V86C_EAX        EQU     1Ch
V86C_EIP        EQU     20h
V86C_CS         EQU     24h
V86C_FLAGS      EQU     28h
V86C_SS         EQU     2Ch
V86C_ES         EQU     30h
V86C_DS         EQU     34h
V86C_FS         EQU     38h
V86C_GS         EQU     3Ch
V86C_TRAP       EQU     40h                     ; 32-byte bitmap, one bit
                                                ; per vector: set = stop and
                                                ; hand it to the caller,
                                                ; clear = reflect to the IVT
V86C_SIZE       EQU     60h

; Why IOS_V86RUN stopped
V86R_INT        EQU     1                       ; EBX = vector
V86R_HLT        EQU     2
V86R_FAULT      EQU     3                       ; EBX = exception vector
V86R_FLTLOOP    EQU     4                       ; EBX = a vector the guest's own
                                                ; handler keeps taking at one
                                                ; address without getting past
                                                ; it - see vf_exc

;---------------------------------------------------------------------
; The VDM's nesting stack.  A DOS box used to be one program: one
; context, one PSP, one owner id, all of them single variables.  A
; guest that EXECs a child needs two of each and a way back, so the
; live values stay where they were - vdm_ctx, vdm_pspseg and the rest,
; which every other routine still names directly - and this is where
; the PARENT's copies wait while the child runs.
;
; Pushed on the way in and popped on the way out, so the singletons
; always describe the program actually executing.  Nothing else in the
; VDM had to learn about nesting.
;---------------------------------------------------------------------
VDM_MAXNEST     EQU     8                       ; the same depth as EXEC_MAX

VF_CTX          EQU     000h                    ; V86C_SIZE bytes
VF_OWN          EQU     060h                    ; dd - owner id to restore
VF_DTA          EQU     064h                    ; dd - and the DTA
VF_PSPSEG       EQU     068h                    ; dw
VF_ENVSEG       EQU     06Ah                    ; dw
VF_PARAS        EQU     06Ch                    ; dw
VF_CURPSP       EQU     06Eh                    ; dw
VF_PARPSP       EQU     070h                    ; dw
VF_DTAOFF       EQU     074h                    ; dd - the DTA's offset as given
VF_DTAFLAT      EQU     078h                    ; dd - and where it was then
VF_LEN          EQU     080h

;---------------------------------------------------------------------
; 21h/4Bh - the EXEC parameter block, at ES:BX.  Unchanged since 1983,
; and the two FCB pointers are still in it even though almost nothing
; passes anything but a pair of empty ones.
;---------------------------------------------------------------------
EP_ENV          EQU     00h                     ; dw - environment segment,
                                                ; 0 = inherit the parent's
EP_TAIL         EQU     02h                     ; dd - far ptr, command tail
EP_FCB1         EQU     06h                     ; dd - far ptr
EP_FCB2         EQU     0Ah                     ; dd - far ptr
EP_SSSP         EQU     0Eh                     ; dd - AL=1 writes these two:
EP_CSIP         EQU     12h                     ; dd - the loaded program's
                                                ; stack and entry point, which
                                                ; is what "load without
                                                ; executing" is FOR

; ...and AL=3's, which is a different block entirely: an overlay is
; loaded into memory the caller already owns, so there is nothing to
; say about environments or tails and only two things to say at all.
OVL_SEG         EQU     00h                     ; dw - load it here
OVL_RELOC       EQU     02h                     ; dw - and fix it up by this

; 21h/4Dh - how the last program ended, in AH
VDX_NORMAL      EQU     0
VDX_CTRLC       EQU     1
VDX_CRITERR     EQU     2
VDX_RESIDENT    EQU     3                       ; it went TSR

XFER_BUF        EQU     00002000h               ; below 1M, for BIOS transfers
XFER_SEG        EQU     0200h                   ; ...as a real-mode segment
XFER_SIZE       EQU     00002000h               ; 8K = 16 sectors
; RMDOS parked in the HMA bounces its disk transfers through it too
; (DOS\RMIMG.INC, RD_XFERSEG and RD_XFERSECS): move it, and move those.

; SP, not a buffer: the stack runs DOWN from here to 0640h, which is
; where the thunk's register frame ends.  It used to be 7C00h, which
; put twenty-five kilobytes of untouched stack in the middle of what a
; DOS program wanted, purely because 7C00h is the number a boot sector
; starts life with and nobody had asked since.
RM_STACK_TOP    EQU     1000h                   ; real-mode SP (SS=0)

;---------------------------------------------------------------------
; Boot-time loader (BOOT\FATLOAD.INC, shared by BOOT2 and PMIO).
;
; A FAT32 volume boot record cannot hold a FAT-walking loader in 512
; bytes, so the hard-disk VBR is only stage 1: it reads S2_SECTORS
; sectors out of the partition's RESERVED area - not a file, so no
; chicken-and-egg - and jumps to them.  Microsoft's own FAT32 boot
; record does the same thing with its sector 2.
;---------------------------------------------------------------------
S2_BASE         EQU     00008000h               ; stage 2 runs at 0000:8000
S2_SECTORS      EQU     8                       ; 4K of it
S2_START16      EQU     1                       ; FAT16: reserved sector 1
S2_START32      EQU     9                       ; FAT32: after FSInfo/backup

; WHERE STAGE 1 FINDS STAGE 2 is the dword at this offset of the volume
; boot record: stage 2's first sector, counted from the start of the
; volume.  BOOTHD.ASM assembles it as S2_START16 or S2_START32, and SYS,
; MKDISK and FORMAT leave it so.  SETUP sets it to a file instead on a
; drive another DOS formatted with one reserved sector, where stage 2
; cannot go in the reserved area: PMBOOT.SYS, eight sectors in one
; piece, read-only, hidden and system (DEFRAG never moves such a file).
S2_FIELD        EQU     1F8h

; ALL THREE OF THESE LIVE INSIDE THE TRANSIENT PROGRAM AREA, and that
; is deliberate.  They are boot-only: the FAT window and the directory
; sector are how PMIO finds PMDOS.SYS, and the E820 table is collected
; before the switch to protected mode.  Every one of them is finished
; with by the time lm_init lays the first memory control block over
; the top of them, and long before any DOS program is loaded.
;
; The cost of the tidier-looking alternative - a reserved area below
; the TPA - is 2.25K of conventional memory held for the life of the
; machine to store something nothing ever reads again.
;
; They have moved before, and it went badly: at B000h and D000h the
; FAT window ended up exactly where the relocated stub had just been
; put, and overwrote the code reading it on the first cluster of the
; first file.  So: anything here must be checked against the stub, the
; XFER buffer and the boot sector at 7C00h, not just against the TPA.
FL_FATBUF       EQU     00004000h               ; 2-sector FAT window
FL_DIRBUF       EQU     00004400h               ; one directory sector
FL_BPBSEG       EQU     07C0h                   ; the VBR, still resident

MEMMAP          EQU     00004600h               ; E820 entries land here
MEMMAP_MAX      EQU     32                      ; 32 * 24 = 768 bytes

; PMDOS.SYS COMES THROUGH HERE on its way above 1M (IORM.ASM, load_dos),
; boot-only like the three above.  64K, on a 64K boundary, so that a
; BIOS can fill all of it by DMA a track at a time.  It is clear of
; PMIO.SYS's own load image at IO_LOAD_SEG while the file stays inside
; BUILD.CMD's limits on it, 8K and IO_PM_MAX, which end at 52000h
; (IORM.ASM checks that).  load_dos clears it when it is done.
LD_BUF          EQU     00060000h
LD_BUFSEG       EQU     6000h
LD_BUFSIZE      EQU     00010000h

;---------------------------------------------------------------------
; Thunk interface (see RMCALL.INC / IORM.ASM)
;---------------------------------------------------------------------
;
; NOT AT 500h, WHERE THEY WERE UNTIL 0.62.  500h-5FFh is the area DOS
; and BASIC have kept things in since the PC: the print-screen status
; byte at 500h, and from 510h BASIC's data segment and the INT 1Ch,
; 23h and 24h vectors it hooks and must put back.  QuickBASIC 4.5 keeps
; the timer vector there; every BIOS call the kernel made overwrote it,
; QB put the result back on the way out, and the next timer tick jumped
; into whatever program had been loaded there.  Nothing below 600h is
; the kernel's now.
RMSAVE_ESP      EQU     00000600h               ; caller's 32-bit ESP
RMRET           EQU     00000608h               ; dd offset32, dw selector
RMFRAME         EQU     00000610h               ; RMR_* offsets below
.ERRE KBUF_LO1 EQ RMSAVE_ESP, <KBUF_LO1 must start at the thunk's frame>
.ERRE (RMFRAME + 2Ch) LE 640h, <the stack's floor is 640h>

;---------------------------------------------------------------------
; THE SWAPPABLE DATA AREA, and with it the two DOS status flags.
;
; 21h/34h hands a program the ADDRESS of the InDOS flag, and the
; program that asks is nearly always a TSR that will read it from
; inside an interrupt to decide whether calling DOS right now would
; re-enter it.  A 16-bit guest can only hold that address as a real-
; mode far pointer, so the flag has to be somewhere a real-mode far
; pointer can reach - and the kernel's data segment is above 1MB.
;
; The critical-error flag is at InDOS-1 ON PURPOSE.  That adjacency is
; not a coincidence in real DOS either, and a great deal of TSR code
; finds the error flag by subtracting one from what 34h returned
; rather than by calling 5D06h.
;
; AND NOW 5D06h ANSWERS TOO, WHICH IS WHY THE FLAGS MOVED.  They used
; to sit at 4F6h and 4F7h, in the tail of the BIOS data area's user
; region next to the thunk's return address.  That was a fine place
; for two loose bytes and an impossible one for a STRUCTURE: 5D06h
; hands out the address of a contiguous block whose first two bytes
; are exactly these flags, and at 4F6h the block would have run into
; RMFRAME at 500h after six bytes.
;
; So they live in the DOS data segment now - the same 256 bytes the
; list of lists is built in, above it and inside the same paragraph a
; guest already addresses as DOSDATA_SEG - which is precisely where
; MS-DOS keeps its own: SWAP_START in the DOS data segment, with
; ErrorMode first and INDOS second.  The layout below is MS-DOS 6's,
; field for field, taken from SWAP_START in INC\CONST2.ASM rather than
; from a reference book, and it stops where MS-DOS's Swap_Always label
; does because everything past that point is working storage for a DOS
; whose work happens somewhere else entirely.
;
; WHAT A CONSUMER GETS IS THE TRUTH AND IT IS SHORT.  MS-DOS 5 publishes
; about 1440 bytes here; PM-DOS publishes 26.  The difference is not
; modesty - it is that the other 1414 bytes are MS-DOS's internal
; scratch (device request packets, directory-search state, arena
; walking) and PM-DOS's equivalents are 32-bit structures above 1MB
; that no real-mode pointer can name.  A block of plausible-looking
; zeroes at those offsets would be worse than a short answer, for the
; same reason the list of lists says FFFF:FFFF where it has nothing.
;---------------------------------------------------------------------
SDA_OFF         EQU     00000320h               ; within the DOS data segment,
                                                ; where DOS 5 has it - see
                                                ; DOSDATA for why that matters
SDA_BASE        EQU     DOSDATA + SDA_OFF
SDA_SEG         EQU     DOSDATA_SEG             ; what 5D06h answers in DS...
SDA_PTR         EQU     SDA_OFF                 ; ...and in SI

SDA_ERRMODE     EQU     00h     ; db - INT 24h in progress
SDA_INDOS       EQU     01h     ; db - INT 21h nesting depth
SDA_WPERR       EQU     02h     ; db - write-protect error drive, FFh = none
SDA_LOCUS       EQU     03h     ; db - extended error locus
SDA_EXTERR      EQU     04h     ; dw - extended error code
SDA_ACTION      EQU     06h     ; db - suggested action
SDA_CLASS       EQU     07h     ; db - error class
SDA_ERRPTR      EQU     08h     ; dd - seg:off of the item in error
SDA_DTA         EQU     0Ch     ; dd - the current disk transfer address
SDA_PSP         EQU     10h     ; dw - the current process
SDA_CONCSP      EQU     12h     ; dw - SP saved across an INT 23h
SDA_EXITCODE    EQU     14h     ; dw - the last program's return code
SDA_DRIVE       EQU     16h     ; db - current drive, 0 = A
SDA_BREAK       EQU     17h     ; db - extended break checking
SDA_CPSW        EQU     18h     ; db - code page switching in progress
SDA_CPSWSAVE    EQU     19h     ; db - and a copy of it kept across an abort
SDA_LEN         EQU     1Ah     ; MS-DOS's Swap_Always is here, and so is our
                                ; end: every byte of ours must always be
                                ; swapped, so 5D06h answers CX = DX = this
; PAST THE END, TWO WORDS MS-DOS 6.22 WRITES AS A CALL STARTS (DOS4SRC
; dos\disp.asm and dos\const2.asm, USER_IN_AX and PROC_ID; measured,
; LOC6.TXT): the call's AX and the process it is for.  A redirector and
; a TSR read them where they are; the length 5D06h answers stays.
SDA_USERAX      EQU     1Ah     ; dw - the call's AX (sda_callin)
SDA_PROCID      EQU     1Ch     ; dw - the caller's PSP (sda_callin)

DOS_ERRFLG      EQU     SDA_BASE + SDA_ERRMODE  ; byte - in a critical error
DOS_INDOS       EQU     SDA_BASE + SDA_INDOS    ; byte - INT 21h nesting depth

; The list of lists is built at DOSDATA and the SDA sits above it in
; the same 256 bytes.  Both are published addresses, so an edit that
; grows either one into the other is a bug the assembler should catch
; rather than something a DOS box discovers by reading its own InDOS
; flag out of the middle of a device header.
IF SDA_OFF LT GLOL_FSHARE + 1
        .ERR    <SDA: the swappable data area overlaps SHARE's flag>
ENDIF
IF SDA_OFF + SDA_LEN GT DOSDATA_SIZE
        .ERR    <SDA: the swappable data area runs past the DOS data segment>
ENDIF
IF SDA_OFF + SDA_LEN GT GSFT_OFF
        .ERR    <SDA: the swappable data area runs into the file table>
ENDIF
IF SDA_OFF + SDA_PROCID + 2 GT GSFT_OFF
        .ERR    <SDA: PROC_ID runs into the file table>
ENDIF

RMT_PM2RM       EQU     0010h                   ; entry in the RM stub

;---------------------------------------------------------------------
; PARKING - the second entry into the real-mode stub, and the one that
; does not come back on its own.
;
; RMT_PM2RM above goes to real mode, runs one interrupt, and returns.
; RMT_PARK goes to real mode and STAYS, handing the machine to a
; 16-bit program that has no idea a protected-mode kernel was ever
; here.  What brings it back is that program FAR JMPing to the unpark
; entry - an address it is given rather than one it is compiled with,
; because RMDOS.SYS is built separately and PMIO may move.
;
; The offset is where it is because the stub's code and data end at
; 093Ch since the boot reads by LBA, and at about 0980h with
; PMDOS_DEBUG; the park code is 85h bytes and has to end before
; RMT_UNPARK.  Only PMIO.SYS jumps here (rm_park in RMCALL.INC), so
; moving it moves nothing outside this file's two halves.  Assembler
; checks in IORM.ASM keep both ends true rather than trusting this
; comment.
;---------------------------------------------------------------------
RMT_PARK        EQU     09C0h                   ; PM -> real, for good
RMT_UNPARK      EQU     0A80h                   ; real -> PM, from RMDOS

;---------------------------------------------------------------------
; RESTARTING - the third entry, and the one nothing comes back from.
; RMT_REBOOT goes to real mode the way RMT_PARK does and hands the
; machine to the ROM at F000:FFF0, which is where the ROM's own
; Ctrl-Alt-Del goes (rm_reboot, IORM.ASM).  It sits between the unpark
; code and the GDT, and the same assembler checks keep it there.  The
; unpark code ends at 0A9Eh, and at 0AF8h in BUILD exittrace.
;---------------------------------------------------------------------
RMT_REBOOT      EQU     0B40h                   ; PM -> real -> the ROM

;---------------------------------------------------------------------
; THE SIXTEEN INTERRUPT LINES DURING A BIOS CALL.  Once CONFIG.SYS is
; finished a BIOS call runs with a vector table of the kernel's own
; (BIOS_IVT, and rm_freeze in RMCALL.INC says why), in which every line
; points at an entry here: the line is noted in GV_RMOWED and goes on
; to where it went when the copy was taken, which is kept at
; RMT_IRQORIG.  The entries are RQ_LEN bytes apart, line 0 first.  After
; the GDT and its pointers, which end at 0C5Ah; IORM.ASM checks both
; ends.
;---------------------------------------------------------------------
RMT_IRQORIG     EQU     0C60h                   ; dd x 16: where each line went
RMT_IRQS        EQU     0CA0h                   ; the entries
RQ_LEN          EQU     12

; What to hand the real-mode program.  In the globals block rather than
; in RMFRAME because RMFRAME is 44 bytes with four to spare before the
; real-mode stack, and this needs fourteen.
GV_PARK         EQU     GV_BASE + 60h
GVO_PARK        EQU     GV_OFF  + 60h
GVP_CS          EQU     00h                     ; dw - where to go
GVP_IP          EQU     02h                     ; dw
GVP_DS          EQU     04h                     ; dw
GVP_ES          EQU     06h                     ; dw
GVP_SS          EQU     08h                     ; dw
GVP_SP          EQU     0Ah                     ; dw
GVP_ACTIVE      EQU     0Ch                     ; db - 1 while parked
GVP_XT          EQU     0Dh                     ; db - BUILD exittrace: 1 from
                                                ; rm_unpark to the first key
                                                ; asked for (XTRACE.INC)
GVP_AX          EQU     0Eh                     ; dw - handed over in AX
GVP_LEN         EQU     10h

; Register frame layout. Deliberately in PUSHAD order so the thunk can
; POPAD straight out of it.
RMR_EDI         EQU     RMFRAME + 00h
RMR_ESI         EQU     RMFRAME + 04h
RMR_EBP         EQU     RMFRAME + 08h
RMR_ESP         EQU     RMFRAME + 0Ch           ; ignored
RMR_EBX         EQU     RMFRAME + 10h
RMR_EDX         EQU     RMFRAME + 14h
RMR_ECX         EQU     RMFRAME + 18h
RMR_EAX         EQU     RMFRAME + 1Ch
RMR_FLAGS       EQU     RMFRAME + 20h
RMR_ES          EQU     RMFRAME + 24h
RMR_DS          EQU     RMFRAME + 26h
RMR_INTNO       EQU     RMFRAME + 28h           ; byte
RMFRAME_LEN     EQU     2Ch

;---------------------------------------------------------------------
; GDT selectors.  The GDT lives inside the real-mode stub at IO_BASE+0C00h
; so it is valid in real mode, 16-bit protected mode and 32-bit flat mode.
;---------------------------------------------------------------------
SEL_NULL        EQU     0000h
SEL_CODE32      EQU     0008h                   ; base 0, limit 4G, 32-bit
SEL_DATA32      EQU     0010h                   ; base 0, limit 4G, 32-bit
SEL_CODE16      EQU     0018h                   ; base IO_BASE, limit 64K
SEL_DATA16      EQU     0020h                   ; base 0, limit 64K
SEL_TSS         EQU     0028h                   ; the one task, for V86
SEL_LDT         EQU     0030h                   ; the DPMI client's own table

; The running program's own two, and the RPL is part of the number: a
; native program is ring-3 code and these selectors are never loaded by
; anything else.  Their base and limit describe whichever slot is
; running and are rewritten by EXEC - one pair, because one program
; runs at a time.  Index 7 and 8, so SEL_PROG_CS is 0038h + RPL 3.
SEL_PROG_CS     EQU     003Bh
SEL_PROG_DS     EQU     0043h
GDT_IDX_PROGCS  EQU     7
GDT_IDX_PROGDS  EQU     8

; A native program's screen: the frame buffer of the mode it set with
; 21h/F1h AL=1Fh, DPL 3 (DOS\VBE.INC).  Its slot cannot reach video
; memory, so this is the one descriptor it has that reaches past it.
; With no mode set it is EMPTY rather than absent - expand-down with
; the highest limit there is, so every offset is outside it - because
; a program may still hold it in ES, and the kernel reloads ES on the
; way out of every call: a descriptor that was not there would fault
; the kernel, where an empty one faults the program, and only if it
; uses it.
SEL_VBE         EQU     004Bh
GDT_IDX_VBE     EQU     9
GDT_ENTRIES     EQU     10

GDT_OFF         EQU     0C00h                   ; offset within the RM stub
GDT_BASE        EQU     IO_BASE + GDT_OFF

;---------------------------------------------------------------------
; Globals published by the real-mode stub, read by everything later.
; PMDOS.386 reads GV_DOSSIZE, GV_PGDIR, GV_BRGSIG and GV_BRGENTRY at
; these fixed places: moving one means updating PMDOS.386 too (the note
; above BRG_SIGVAL).
;---------------------------------------------------------------------
GV_OFF          EQU     0F00h
GV_BASE         EQU     IO_BASE + GV_OFF

GV_BOOTDRV      EQU     GV_BASE + 00h           ; byte  - BIOS drive number
GV_DOSSIZE      EQU     GV_BASE + 04h           ; dword - bytes of PMDOS.SYS
GV_MEMKB        EQU     GV_BASE + 08h           ; dword - KB of extended memory
GV_E820CNT      EQU     GV_BASE + 0Ch           ; dword - E820 entry count
GV_MEMTOP       EQU     GV_BASE + 10h           ; dword - highest usable linear

; Where pg_hiram put the page tables for memory above 256MB, at the top
; of memory and above GV_MEMTOP; both zero when there are none, and
; read by pg_protect.
GV_PGHILO       EQU     GV_BASE + 18h           ; dword - the first table
GV_PGHIHI       EQU     GV_BASE + 1Ch           ; dword - one past the last

; CR3, or zero while paging is off.  It lives out here rather than in
; IOPM because the pm2rm thunk is the one piece of code that has to
; know: paging MUST be off before protected mode is left, and back on
; before the caller is resumed.  GVO_* is the same slot addressed as
; an offset in SEL_DATA16, which is what the thunk runs with.
GV_PGDIR        EQU     GV_BASE + 14h           ; dword - CR3, 0 = not paging
GVO_PGDIR       EQU     GV_OFF  + 14h

; THE TWO EDD STRUCTURES THE KERNEL HANDS THE BIOS, and they are up
; here for the one reason anything is: an INT 13h AH=42h takes its
; disk address packet at DS:SI, so the packet has to be somewhere a
; real-mode segment and offset can name.  Everything else the block
; layer owns is above 1MB.
;
; The globals block is where they belong rather than a corner of the
; transfer buffer or a hole below the real-mode stack, because it is
; already low memory that belongs to the kernel for good, is already
; addressed both ways, and had two hundred spare bytes in it.
GV_DAP          EQU     GV_BASE + 20h           ; 16 bytes - DAP_* below
GVO_DAP         EQU     GV_OFF  + 20h
GV_EDP          EQU     GV_BASE + 40h           ; 32 bytes - AH=48h's answer
GVO_EDP         EQU     GV_OFF  + 40h

; THE PIC MASKS PROTECTED MODE RUNS WITH.  They used to be a constant in
; pic_to_pm - timer and keyboard - and every trip into the BIOS put them
; back to it on the way home.  A mouse is one more interrupt: IRQ 12
; behind the cascade for a PS/2 one, IRQ 3 or 4 for a serial one, and
; with the constant it would have been masked again by the first INT 13h
; the kernel made.  ms_init writes what the machine needs here and
; pic_to_pm reads it every time.
GV_PICMASK      EQU     GV_BASE + 70h           ; db master mask, db slave
GVO_PICMASK     EQU     GV_OFF  + 70h

; ...and the masks the BIOS left at power-on, read before anything in
; PM-DOS touched the controllers.  Every trip back into the BIOS keeps
; those lines open (pic_to_rm): a SCSI card's ROM waits on its card's
; interrupt to finish an INT 13h, and masking it hung the machine.
GV_BIOSIMR      EQU     GV_BASE + 72h           ; db master mask, db slave
GVO_BIOSIMR     EQU     GV_OFF  + 72h

; A DISKETTE PARAMETER TABLE OF OUR OWN, for a BIOS that cannot be asked
; for one (INT 13h AH=18h).  The BIOS formats a track with the gap and
; the sector count it finds through vector 1Eh, so the table has to be
; where a real-mode far pointer can name it - the same reason the two
; packets above are here.  Sixteen bytes; the table is eleven.
GV_FDPT         EQU     GV_BASE + 80h
GVO_FDPT        EQU     GV_OFF  + 80h

; AND ONE FOR READING AND WRITING A DISK WITH LONGER TRACKS THAN THE
; BIOS'S TABLE SAYS - a DMF disk's 21 sectors through a 1.44M drive's
; 18.  Vector 1Eh points here only for the length of one block-layer
; call (fpy_rwup and fpy_rwdown in FLOPPY.INC).  Separate from GV_FDPT
; so that neither can be in the middle of using the other's.
GV_RWDPT        EQU     GV_BASE + 0B0h
GVO_RWDPT       EQU     GV_OFF  + 0B0h

; THE VECTOR TABLE A BIOS CALL RUNS WITH, as LIDT takes it: the one at
; 0:0 until CONFIG.SYS is finished, and BIOS_IVT from then on (rm_freeze
; in RMCALL.INC).  A park does not use it - it hands the machine over,
; and the table at 0:0 goes with it.
GV_BIDTR        EQU     GV_BASE + 0C0h          ; dw limit, dd base
GVO_BIDTR       EQU     GV_OFF  + 0C0h
; ...the lines that interrupted during the last BIOS call, a bit a line,
; set by the RMT_IRQS entries and handed on by rq_up (RMCALL.INC)...
GV_RMOWED       EQU     GV_BASE + 0C6h          ; dw
GVO_RMOWED      EQU     GV_OFF  + 0C6h
; ...and channel 0's count, so that the clock is counted in whole ticks
; down there too: vt_div and vt_acc (VTIMER.INC), taken down by rq_down
; and the second brought back by rq_up, for IORM.ASM's rq_timer
GV_VTDIV        EQU     GV_BASE + 0C8h          ; dd - the divisor
GVO_VTDIV       EQU     GV_OFF  + 0C8h
GV_VTACC        EQU     GV_BASE + 0CCh          ; dd - counts towards a tick
GVO_VTACC       EQU     GV_OFF  + 0CCh
; ...and the lines a DOS box is listening on, a bit a line, set by
; rq_down for IORM.ASM's rq_rtc, which looks at line 8's
GV_RMBOX        EQU     GV_BASE + 0D0h          ; dw
GVO_RMBOX       EQU     GV_OFF  + 0D0h
; ...and whether the 8259s keep protected mode's vector bases during a
; BIOS call (pic_down and pic_up in IORM.ASM): set by rm_freeze, which
; is what makes that possible, and by pic_down for pic_up
GV_PICKEEP      EQU     GV_BASE + 0D2h          ; db - 1 once BIOS_IVT is in use
GVO_PICKEEP     EQU     GV_OFF  + 0D2h
GVO_PICKEPT     EQU     GV_OFF  + 0D3h          ; db - 1 while a call has them

; THE STARTUP KEYS.  Shift held down or F5 pressed while "Starting
; PM-DOS..." is on the screen bypasses CONFIG.SYS and AUTOEXEC.BAT.
; PMIO writes both of these and PMDOS acts on them (cfg_keys in
; CONFIG.INC): when the message went up, so that the wait for a key
; can run to two seconds after it, and what kb_init found the BIOS
; holding before it cleared the keyboard - a key pressed while the
; files were loading counts, as it did under DOS 6.
GV_BOOTTICK     EQU     GV_BASE + 0D4h          ; dd - 40:6C at the message
GV_BOOTKEY      EQU     GV_BASE + 0D8h          ; db - BOOTK_* bits
BOOTK_SHIFT     EQU     01h                     ; a Shift key was down
BOOTK_F5        EQU     02h                     ; an F5 was in the ring
BOOTK_F8        EQU     04h                     ; an F8 was: confirm each
                                                ; line (MULTICFG.INC)

; WHAT A RESTART CALLS FIRST.  PMDOS puts the address of its nd_halt
; here (DOS\NDLOAD.INC) before CONFIG.SYS can load a 32-bit driver, and
; sys_reboot calls it before the ROM gets the machine, so that a
; driver's DMA engine is stopped by whichever road the restart came:
; 21h/F1h or Ctrl-Alt-Del.  Zero until PMDOS fills it.
GV_HALTHOOK     EQU     GV_BASE + 0DCh          ; dd - a routine, or 0

; The Windows-for-Workgroups bridge (PMDOS.386, step 7).  PMDOS writes
; these at start-up.  The bridge VxD reads the globals block 1:1 while
; the kernel is parked (PMIO's low stub survives, and WfW maps the low
; megabyte 1:1), finds brg_entry here, and reaches it through a CR3
; switch into the kernel's own page directory to call a 32-bit driver.
; GV_BRGSIG is written last, so a non-zero signature means the entry is
; valid.
;
; PMDOS.386 DEPENDS ON THIS KERNEL AT FIXED PLACES, AND IS BUILT APART
; FROM IT (2027-01-01, Charlie: when the kernel changes what PMDOS.386
; uses, update PMDOS.386).  What it uses: the globals it reads 1:1
; (IO_BASE and GV_OFF, GV_DOSSIZE, GV_PGDIR, GV_BRGSIG, GV_BRGENTRY,
; BRG_SIGVAL), brg_entry's registers (DOS\NDLOAD.INC), the NDTF_* flags
; and the driver functions it sends through brg_entry (INC\NDRV.INC,
; NIC.INC, INC\SOCKET.H, INC\REDIR.H and REDIR.INC, nd_call in
; DRV\NETCORE.C), block_req (BR_*, below), and the V86 API that RMDOS
; calls (PDAPI_*: DOS\RMNET2.INC, DOS\RMSHARE.INC).  Each of those
; places points back here.
;   CHANGE ANY OF THEM AND UPDATE CMD\PMDOS386\pmdos386.asm IN THE SAME
; CHANGE.  A PMDOS.386 already out there loads on any PM-DOS from its
; PD_NEEDS on (0.73), so it cannot tell that anything moved: keep the
; old form working beside the new one, or give BRG_SIGVAL a new value,
; which an older driver does not know and so stays idle on, and raise
; PD_NEEDS in the new driver.
BRG_SIGVAL      EQU     42475250h               ; 'PRGB' - the bridge is present
GV_BRGSIG       EQU     GV_BASE + 0E0h          ; dd - BRG_SIGVAL, or 0
GV_BRGENTRY     EQU     GV_BASE + 0E4h          ; dd - brg_entry (NDLOAD.INC), or 0

; THE BREAK KEY AND A DOS BOX.  PMDOS says here whether a box's program
; is running (vdm_busy, VDM.INC), because only PMIO's keyboard driver
; sees the key and only PMDOS knows about the box: GVB_NONE when none
; is, GVB_BOX when one is, and kb_break makes it GVB_OWED when the
; box's program has hooked INT 1Bh and is owed a call through it.
; v86_run and v86_ckkbd make that call and put it back to GVB_BOX.
GV_BOX1B        EQU     GV_BASE + 0E8h          ; db - GVB_*
GVB_NONE        EQU     0
GVB_BOX         EQU     1
GVB_OWED        EQU     2

; UNDELETE= FOR THE DRIVER THAT DOES ITS WORK UNDER WINDOWS.  The kernel
; is parked while Windows runs, so UNDELETE.386 (CMD\UNDELETE\UNDEL386.ASM)
; reads the setting here, in the low page that survives the park.  1 =
; ON.  An older kernel leaves this byte 0, which the driver takes as OFF.
GV_UNDEL        EQU     GV_BASE + 0E9h          ; db - undel_on

; STARTED FROM A CD-ROM WITH NO EMULATION (BOOT\BOOTCD.ASM).  The CD
; loader reads both system files itself, because the loader PMIO
; carries for PMDOS.SYS walks a FAT, and writes these into PMIO's
; image before jumping to it: GV_CDBOOT = 1 tells IORM's load_dos that
; PMDOS.SYS is already at DOS_BASE and GV_DOSSIZE already says how big
; it is.  GV_CDSTAMP is the volume's creation stamp, out of its primary
; volume descriptor, and it is how PMDOS knows which CD drive the
; machine started from (boot_find, FAT.INC): the BIOS's number for the
; drive is nothing the kernel's own ATAPI driver can be asked about.
; Both are zero after a start from any other kind of disk.
GV_CDBOOT       EQU     GV_BASE + 0EAh          ; db - 1 = BOOTCD loaded us
GVO_CDBOOT      EQU     GV_OFF  + 0EAh
GV_CDSTAMP      EQU     GV_BASE + 0EBh          ; 17 bytes, to 0FBh
GVO_CDSTAMP     EQU     GV_OFF  + 0EBh
CDSTAMP_LEN     EQU     17
CDSTAMP_PVD     EQU     813                     ; where it is in the PVD
.ERRE   (GVO_CDSTAMP + CDSTAMP_LEN) LE (GV_OFF + 0FCh), <the CD stamp runs into GV_HDEMU>

; STARTED FROM A CD-ROM THAT EMULATES A HARD DISK.  The BIOS then calls
; the disc's disk image 80h and the machine's own hard disks 81h and
; up, and the kernel's IDE driver - which numbers the disks it finds
; from 80h - would read the first IDE disk where the image should be.
; IORM asks the BIOS (INT 13h AX=4B01h, the El Torito status call)
; whenever the machine started from 80h, and sets this when the answer
; is "a hard disk image, as 80h"; ata_slot (ATA.INC) then starts its
; numbering at 81h, and 80h goes to the BIOS, which reads the image.
GV_HDEMU        EQU     GV_BASE + 0FCh          ; db - 1 = BIOS 80h is a CD image
GVO_HDEMU       EQU     GV_OFF  + 0FCh
ET_MEDIA        EQU     1                       ; 4B01h packet: the media type,
ET_MEDIA_HD     EQU     4                       ; low nibble; 4 = a hard disk
ET_DRIVE        EQU     2                       ; and the number it was given

; THE HANG REPORTER'S MAILBOX, in a kernel built with HANG_E9 (BUILD
; hang) and in no other.  PMDOS writes it at every INT 21h and PMIO's
; v86_fault at every trap a DOS box takes; PMIO's timer tick counts
; the silence, and once nothing has written it for five seconds says
; where the processor is, on port E9h - see irq_timer.  It is here
; because this is the one block both files address.
IFDEF HANG_E9
GV_HANGT        EQU     GV_BASE + 90h           ; dd - ticks since the last call or trap
GV_HANGAX       EQU     GV_BASE + 94h           ; dd - EAX of the last INT 21h
GV_HANGCS       EQU     GV_BASE + 98h           ; dd - ...its caller's CS
GV_HANGIP       EQU     GV_BASE + 9Ch           ; dd - ...and EIP
GV_HANGN        EQU     GV_BASE + 0A0h          ; dd - reports made so far
ENDIF

;---------------------------------------------------------------------
; PMIO service table.  IOPM.BIN begins with a JMP to its entry point,
; then a table of near function pointers at IO_PM_BASE+10h.  PMDOS
; reaches PMIO only through this table, so the two files stay
; independently linkable.
;
; Call them as:  call dword ptr [IOS_xxx]
;---------------------------------------------------------------------
IOSVC           EQU     IO_PM_BASE + 10h

IOS_CONOUT      EQU     IOSVC + 00h             ; AL = char
IOS_CONSTR      EQU     IOSVC + 04h             ; ESI -> ASCIIZ
IOS_CONIN       EQU     IOSVC + 08h             ; -> AL (blocks), AH = scan
IOS_CONSTAT     EQU     IOSVC + 0Ch             ; -> ZF set if no key waiting
IOS_CLS         EQU     IOSVC + 10h
IOS_SETCUR      EQU     IOSVC + 14h             ; DH = row, DL = col
IOS_GETCUR      EQU     IOSVC + 18h             ; -> DH = row, DL = col
IOS_RDBLK       EQU     IOSVC + 1Ch             ; AL=drv EBX=lba CX=cnt EDI=buf
IOS_WRBLK       EQU     IOSVC + 20h             ; ditto
IOS_REALINT     EQU     IOSVC + 24h             ; AL = int number, RMFRAME set
IOS_TICKS       EQU     IOSVC + 28h             ; -> EAX = 18.2Hz tick count
IOS_DRVPARM     EQU     IOSVC + 2Ch             ; AL=drv -> EBX=sectors, CX=bps
IOS_SETVEC      EQU     IOSVC + 30h             ; AL=vec EDI=handler
IOS_PANIC       EQU     IOSVC + 34h             ; ESI -> ASCIIZ, never returns
IOS_V86RUN      EQU     IOSVC + 38h             ; ESI -> V86 context
                                                ; -> EAX = V86R_*, EBX = vector
IOS_V86INT      EQU     IOSVC + 3Ch             ; ESI -> context, AL = vector:
                                                ; reflect it into the guest's
                                                ; own handler, on the CONTEXT
IOS_A20         EQU     IOSVC + 40h             ; AL = 0 wrap / 1 flat
IOS_A20GET      EQU     IOSVC + 44h             ; -> AL = the gate as it is
IOS_DRVGEO      EQU     IOSVC + 48h             ; AL=drv -> CX=sectors/track,
                                                ; DX=heads, EBX=total sectors.
                                                ; The BIOS's CHS view of the
                                                ; disk, which is the one a DOS
                                                ; program's INT 13h expects -
                                                ; IOS_DRVPARM answers with the
                                                ; true capacity instead.
IOS_SCRSIZE     EQU     IOSVC + 4Ch             ; -> DH = rows, DL = columns,
                                                ; as the screen is now and not
                                                ; as it was when we booted
IOS_PM3HOOK     EQU     IOSVC + 50h             ; EDI = what to call when a
                                                ; ring-3 DPMI client faults on
                                                ; something the monitor cannot
                                                ; emulate.  PMIO knows how to
                                                ; catch it; only PMDOS knows
                                                ; there is a DOS box to end.
                                                ; IF IT COMES BACK it was not
                                                ; a fault - a client's INT n
                                                ; arrives as one - and the
                                                ; code is resumed through the
                                                ; frame it was given (HK_*)
IOS_EXCHOOK    EQU     IOSVC + 54h             ; EDI = what to call after a
                                                ; RING-0 fault has been
                                                ; reported.  Same division of
                                                ; labour as PM3HOOK: PMIO
                                                ; catches the fault and says
                                                ; what it was, and only PMDOS
                                                ; knows there is a shell to
                                                ; go back to.  Called with
                                                ; interrupts off and a dead
                                                ; stack; it must not return
IOS_EXCCLEAR    EQU     IOSVC + 58h             ; the DOS side is back at a
                                                ; prompt: arm the recovery
                                                ; again for the next fault
IOS_NULLTRAP    EQU     IOSVC + 5Ch             ; AL = 1 arm the null-pointer
                                                ; guard, 0 disarm it.  See
                                                ; NULLTRAP.INC: it is four debug
                                                ; registers, not a page, and the
                                                ; comment there says why it had
                                                ; to be
IOS_NULLGET     EQU     IOSVC + 60h             ; -> AL = armed as it stands
IOS_KBBOX       EQU     IOSVC + 64h             ; a fresh DOS box: throw away
                                                ; any scan codes queued for the
                                                ; last one.  See kb_boxreset -
                                                ; a key typed at a program that
                                                ; never read it must not be
                                                ; delivered to the next one
IOS_PGMAP       EQU     IOSVC + 68h             ; EAX = linear, EDX = physical,
                                                ; ECX = pages.  Repoints that
                                                ; many page table entries and
                                                ; flushes.  The ONLY departure
                                                ; from the identity map apart
                                                ; from the A20 alias, and the
                                                ; reason UMB.INC can exist
IOS_UMBPROBE    EQU     IOSVC + 6Ch             ; EDI -> UMB_SCAN_PAGES bytes.
                                                ; Fills in one UMBP_* for each
                                                ; 4K page of C0000h-EFFFFh
IOS_KBRATE      EQU     IOSVC + 70h             ; AL = the 8042 typematic byte:
                                                ; rate in bits 4-0, delay in
                                                ; bits 6-5.  CONFIG.SYS's
                                                ; KEYRATE= and MODE CON
                                                ; (21h/F0h AL=0Dh) call it
IOS_ATACFG      EQU     IOSVC + 74h             ; AL = 0: DMA policy in AH -
                                                ; 0 off, 1 auto, 2 the best
                                                ; mode the drive offers, 3 the
                                                ; mode in BL.  AL = 1: 32-bit
                                                ; PIO policy in AH - 0 off,
                                                ; 1 auto, 2 on.  AL = 2: the
                                                ; cables, in AH - 0 find out,
                                                ; 1 forty conductors, 2 eighty.
                                                ; IDEDMA=, IDE32= and IDECABLE=
                                                ; are the only callers, and
                                                ; setting any of them re-probes
;---------------------------------------------------------------------
; What an ATA device is, in one byte.  ATA.INC keeps them in its own
; table and 21h/F1h AL=0Ah hands them to a program unchanged, which is
; why they are declared here rather than there: the moment a report
; leaves the kernel the bits in it are an interface.
;---------------------------------------------------------------------
ATDF_PRESENT    EQU     01h                     ; a disk answered IDENTIFY
ATDF_LBA48      EQU     02h                     ; addressed 48 bits at a time
ATDF_LBA        EQU     04h                     ; addressed at all, rather
                                                ; than by cylinder and head
ATDF_DMA        EQU     08h                     ; the controller moves the
                                                ; data, not the processor
ATDF_PIO32      EQU     10h                     ; the data port is read a
                                                ; doubleword at a time
ATDF_ATAPI      EQU     20h                     ; a PACKET device - a CD-ROM,
                                                ; not a disk.  Deliberately
                                                ; NOT also ATDF_PRESENT: that
                                                ; flag is what ata_slot counts
                                                ; to hand out 80h, 81h..., and a
                                                ; CD-ROM taking a number would
                                                ; renumber the disks behind it

; What went into choosing its transfer mode.  The second byte of the
; same report.
ATI_DMA         EQU     01h                     ; the drive does DMA at all
ATI_CBL80       EQU     02h                     ; the drive saw 80 conductors
                                                ; (IDENTIFY word 93)
ATI_OURS        EQU     04h                     ; the mode in force is one
                                                ; PM-DOS selected, not the BIOS
ATI_NO32        EQU     08h                     ; 32-bit PIO was on offer, was
                                                ; tried on the IDENTIFY block,
                                                ; and did not bring back the
                                                ; same block: see ata_prove32
ATI_AGREES      EQU     10h                     ; the host's timing registers
                                                ; say the same mode the drive
                                                ; is in.  Only ever set on a
                                                ; host whose registers PM-DOS
                                                ; can read

; The cable on its channel, which is the third: what it is, and who
; was believed.  A source of zero is nobody, and forty conductors.
ATC_80          EQU     01h                     ; eighty conductors
ATC_BY          EQU     70h                     ; who said so
ATC_BY_USER     EQU     10h                     ; IDECABLE= in CONFIG.SYS
ATC_BY_BIOS     EQU     20h                     ; the BIOS left a drive on it
                                                ; in a mode past Ultra DMA 2
ATC_BY_HOST     EQU     30h                     ; the host's own register
ATC_BY_DRIVE    EQU     40h                     ; a drive on it, in word 93

IOS_ATAINFO     EQU     IOSVC + 78h             ; AL = an ATA device index, or
                                                ; FFh for the controller.  See
                                                ; ata_info: it is what F1h
                                                ; AL=0Ah reports, and it has to
                                                ; be asked here because a ring
                                                ; 3 program cannot read a port

IOS_PARK        EQU     IOSVC + 7Ch             ; ESI -> a GVP_ block: leave
                                                ; protected mode for good and
                                                ; hand the machine to the
                                                ; real-mode address in it.
                                                ; Returns when that code jumps
                                                ; to the unpark entry.
IOS_UNPARKADDR  EQU     IOSVC + 80h             ; -> EAX = seg:off of the
                                                ; unpark entry, to hand to the
                                                ; real-mode side

; THE CD-ROM PAIR, and why they are not IOS_RDBLK.  A packet device is
; not in the drive numbering that IOS_RDBLK's AL indexes - it has no
; BIOS drive number by design, see ATAPI.INC - and its block is 2048
; bytes rather than 512, so a caller that got one down the block path
; would read a quarter of what it asked for and be told it worked.
; Two calls of their own, indexed by ATAPI unit, keep the two block
; sizes from ever meeting.
IOS_CDREAD      EQU     IOSVC + 84h             ; AL = ATAPI unit, EBX = first
                                                ; 2048-byte block, ECX = how
                                                ; many, EDI = buffer.  CF on
                                                ; a refusal or a short read
IOS_CDINFO      EQU     IOSVC + 88h             ; AL = unit -> EAX = last block,
                                                ; EBX = block size, ECX = how
                                                ; many units exist at all.
                                                ; CF if AL names no unit, and
                                                ; ECX is still valid then, so
                                                ; "how many CD drives" is one
                                                ; call with AL = 0
IOS_CDCHG       EQU     IOSVC + 8Ch             ; AL = unit, AH = which
                                                ; LISTENER is asking - a CDL_
                                                ; bit.  CF set if the volume
                                                ; on it must be mounted again:
                                                ; a disc changed, a tray
                                                ; opened, a drive gone.
                                                ; ASKING IS NOT FREE AND IS
                                                ; NOT IDEMPOTENT: the drive
                                                ; reports the change once and
                                                ; the asking clears it.  This
                                                ; used to say that exactly
                                                ; one caller may ask and that
                                                ; it is vol_select, which was
                                                ; true while the volume layer
                                                ; was the only thing that
                                                ; spoke to the drive.  CD
                                                ; audio ended that: a program
                                                ; polling the Q channel can
                                                ; be the command the drive
                                                ; reports the change on, and
                                                ; the volume layer would then
                                                ; never learn that the disc
                                                ; it has mounted has gone.
                                                ; So PMIO catches the report
                                                ; wherever it lands and keeps
                                                ; ONE BIT PER LISTENER until
                                                ; that listener asks
IOS_CDPKT       EQU     IOSVC + 90h             ; AL = unit, AH = 1 if the
                                                ; data phase SENDS rather
                                                ; than receives, ESI -> a
                                                ; twelve-byte SCSI command
                                                ; block, EDI = the buffer,
                                                ; ECX = its size.  -> EAX =
                                                ; bytes moved, EBX = the
                                                ; sense as key OR ASC shl 8
                                                ; OR ASCQ shl 16, CF on
                                                ; failure.  Always PIO, and a
                                                ; UNIT ATTENTION is retried
                                                ; once - atapi_svcpkt says
                                                ; why for both
IOS_PUTCELLS    EQU     IOSVC + 94h             ; ESI -> ECX character and
                                                ; attribute words, EBX = the
                                                ; first cell (row * columns
                                                ; + column): straight into
                                                ; the live page, cut off at
                                                ; the end of the screen
IOS_GETCELLS    EQU     IOSVC + 98h             ; the same, out of the screen
                                                ; into EDI
IOS_CURSHAPE    EQU     IOSVC + 9Ch             ; CH = first scan line (bit 5
                                                ; hides the cursor), CL = last

; THE MOUSE (IO\MOUSE.INC).  One driver answering INT 33h the way
; Microsoft's does, reached two ways: a DOS box's INT 33h goes through
; a stub below 1MB and stops at a HLT the box's loop hands to IOS_MSHLT,
; and a native program's is an interrupt gate PMIO owns outright.  The
; rest are the few things only the DOS side knows - who is running, who
; has ended, and when the machine is about to be handed away.
IOS_MSINIT      EQU     IOSVC + 0A0h            ; AX = the stub's segment
                                                ; (MS_PARAS paragraphs, 0 =
                                                ; none), EDI = where a DPMI
                                                ; client's INT 33h goes, ESI
                                                ; -> r3_depth, EDX ->
                                                ; r3_calldep
IOS_MSHLT       EQU     IOSVC + 0A4h            ; ESI -> a box's context
                                                ; stopped at a HLT, EAX = the
                                                ; running program's owner
                                                ; token.  CF clear if the HLT
                                                ; was the driver's, and served
IOS_MSEXIT      EQU     IOSVC + 0A8h            ; EAX = the owner token of a
                                                ; program that has ended: its
                                                ; handlers go, and its cursor
IOS_MSR3        EQU     IOSVC + 0ACh            ; EBX -> a native program's
                                                ; PUSHAD block, EBP -> the
                                                ; IRETD frame it is going
                                                ; back through: its event
                                                ; handler, if one is owed
IOS_MSWAKE      EQU     IOSVC + 0B0h            ; -> AL = 1 if the mouse has
                                                ; moved or a button changed
                                                ; since this was last asked
IOS_MSINJECT    EQU     IOSVC + 0B4h            ; as if the mouse had sent it:
                                                ; BH = 0: BL = buttons, CX =
                                                ; across, DX = down, mickeys;
                                                ; BH = 1: CL, CH, DL = a PS/2
                                                ; packet; BH = 2: CL, CH, DL,
                                                ; DH = BL serial bytes
                                                ; BH = 3: a PS/2 packet through
                                                ; the 8042 (D3h) and IRQ 12;
                                                ; BH = 4: CL = notches of the
                                                ; wheel, toward the hand positive
IOS_MSI15       EQU     IOSVC + 0B8h            ; ESI -> a box's context at an
                                                ; INT 15h.  CF clear if the
                                                ; driver answered it
IOS_MSPARK      EQU     IOSVC + 0BCh            ; AL = 0 before a park, 1 after

; THE BUSES (IO\IRQ.INC, VPIC.INC, PCI.INC, VDS.INC, BUS.INC).  What an
; add-in card needs of a system: its interrupt, its registers found and
; mapped, and the truth about where a buffer physically is.
IOS_BUS         EQU     IOSVC + 0C0h            ; AH = a BUS_* function, the
                                                ; rest as that function says.
                                                ; CF and AX = a DOS error if
                                                ; it could not be done.  This
                                                ; is what 21h/F1h AL=12h calls
IOS_IRQHOOK     EQU     IOSVC + 0C4h            ; AL = an IRQ, EDI = a handler
                                                ; to call when it arrives.  A
                                                ; line can have IRQ_CHAIN of
                                                ; them; each is called with
                                                ; EBX = the IRQ, interrupts
                                                ; off, and answers CF CLEAR if
                                                ; the interrupt was its own
                                                ; device's.  CF if the line is
                                                ; the kernel's own or is full
IOS_IRQUNHOOK   EQU     IOSVC + 0C8h            ; the same two registers: take
                                                ; it off again
IOS_MAPPHYS     EQU     IOSVC + 0CCh            ; EBX = a physical address,
                                                ; ECX = bytes -> EAX = where
                                                ; it can be reached, which is
                                                ; the same number.  CF if it
                                                ; cannot be mapped
IOS_BUSINIT     EQU     IOSVC + 0D0h            ; AX = BUS_PARAS paragraphs
                                                ; below 1MB (0 = none), EBX
                                                ; -> the DPMI host's table of
                                                ; protected-mode vectors, ECX
                                                ; -> its "a client is running",
                                                ; EDX -> its "and a 32-bit one".
                                                ; Answers EAX -> the byte that
                                                ; is a client's interrupt flag

; THE COPROCESSOR, MMX AND SSE (IO\FPU.INC).  A program's floating-
; point state is its own, and EXEC is the only thing here that puts one
; program in front of another - so that is where it is kept and put
; back, a level at a time.
IOS_FPU         EQU     IOSVC + 0D4h            ; AL = an FPU_* function

; THE DISKETTE DRIVE (IO\FLOPPY.INC).  Sectors go through IOS_RDBLK
; like any others; this is what a sector count cannot say - which
; drive it is, what is in it, and laying down a track.  21h/F1h AL=14h
; hands a program the same functions.
IOS_FLOPPY      EQU     IOSVC + 0D8h            ; AL = drive 0 or 1, AH = an
                                                ; FDF_* function.  CF and AH =
                                                ; the BIOS's status if it
                                                ; could not be done

FDF_TYPE        EQU     0       ; -> BL = the drive, FDT_*; CL = its sectors
                                ;    a track, CH = cylinders, DH = heads
FDF_SETGEO      EQU     1       ; CX = sectors a track, DX = heads, EBX =
                                ;    sectors in all: what is in the drive now
FDF_BEGIN       EQU     2       ; CL = sectors a track, CH = cylinders, BL =
                                ;    the medium, FDM_*: a format starts.
                                ;    FDM_1440 with CL > 18 is DMF (21)
FDF_TRACK       EQU     3       ; CH = cylinder, DH = head, CL = sectors a
                                ;    track: format it, and read it back
FDF_END         EQU     4       ; the format is over
FDF_FORGET      EQU     5       ; ask the BIOS again what the drive holds
FDF_CHANGED     EQU     6       ; disk change functions: see IO\FLOPPY.INC
FDF_MOUNTED     EQU     7

FDT_NONE        EQU     0       ; what CMOS calls them
FDT_360         EQU     1
FDT_1200        EQU     2
FDT_720         EQU     3
FDT_1440        EQU     4
FDT_2880        EQU     5

FDM_360         EQU     1       ; 160K to 360K: forty tracks, double density
FDM_1200        EQU     2
FDM_720         EQU     3
FDM_1440        EQU     4
FDM_2880        EQU     5

; WHAT THE BOOT-TIME PROBES SAW (IO\PROBELOG.INC), which is a report
; and has to come from inside the kernel for the reason F1h AL=0Ah
; gives.  A mouse or a CD-ROM that was not found has left nothing to
; ask about, so how far each probe got is written down as it goes.
; 21h/F1h AL=15h is the same call.
IOS_PROBELOG    EQU     IOSVC + 0DCh            ; EDI -> PLOG_LEN bytes

PLOG_LEN        EQU     128

IOS_CDUNIT      EQU     IOSVC + 0E0h            ; AL = ATAPI unit -> EDX = its
                                                ; ATA device index (the one
                                                ; IOS_ATAINFO takes), EBX = its
                                                ; channel's base port and, in
                                                ; the high word, its control
                                                ; port, ECX = units there
                                                ; are.  CF if AL
                                                ; names none, ECX still valid.
                                                ; Asks the drive nothing, so
                                                ; it answers with the tray
                                                ; open - IOS_CDINFO does not
IOS_ATAMODEL    EQU     IOSVC + 0E4h            ; AL = ATA device index, EDI ->
                                                ; ATA_MODEL_LEN bytes: what
                                                ; IDENTIFY called it, space
                                                ; padded, blank for an empty
                                                ; slot.  CF if AL is no index

ATA_MODEL_LEN   EQU     40                      ; IDENTIFY words 27-46

IOS_PGPRES      EQU     IOSVC + 0E8h            ; EAX = linear, DL = 0: take
                                                ; its page out of the map,
                                                ; else put it back as itself.
                                                ; CF if no 4K table covers it.
                                                ; A slot's guard page, which
                                                ; moves with the slot
IOS_USRWOK      EQU     IOSVC + 0ECh            ; EAX = linear, ECX = bytes:
                                                ; CF unless ring 3 could
                                                ; write all of it itself.
                                                ; Ask before writing for a
                                                ; program (PAGING.INC)
IOS_REBOOT      EQU     IOSVC + 0F0h            ; never returns: a warm start
                                                ; through the ROM's own entry,
                                                ; from real mode, as
                                                ; Ctrl-Alt-Del takes it.
                                                ; The caches are the caller's
                                                ; to write first - 21h/F1h
                                                ; AL=1Bh does (KEYBD.INC)
IOS_SCSI        EQU     IOSVC + 0F4h            ; AH = an SSF_* function, the
                                                ; rest as it says (SCSI.INC)
IOS_BOXIRQ      EQU     IOSVC + 0F8h            ; AL = a BXI_* function: an
                                                ; interrupt owed to real-mode
                                                ; code while none is running
                                                ; (VPIC.INC, DOS\IRQX.INC)

BXI_TAKE        EQU     0       ; -> CF clear and EAX = the vector of the
                                ;    most urgent line that is owed and can
                                ;    be given to real-mode code now; it is
                                ;    in service from here, and an excursion
                                ;    has begun: the keyboard and the mouse
                                ;    stay the kernel's until BXI_END.  CF if
                                ;    nothing is owed
BXI_END         EQU     1       ; the excursion is over; DL = 1 if it was
                                ;    abandoned, and whatever it put in
                                ;    service is ended

IOS_RMFREEZE    EQU     IOSVC + 0FCh            ; CONFIG.SYS is finished: from
                                                ; here a BIOS call runs with a
                                                ; copy of the vector table as
                                                ; it is now (RMCALL.INC)
IOS_ACPI        EQU     IOSVC + 100h            ; AL = an ACPF_* function:
                                                ; switching the machine off
                                                ; (IO\ACPI.INC)
IOS_KBLAYOUT    EQU     IOSVC + 104h            ; AL = a KLS_* function: the
                                                ; layout the keyboard driver
                                                ; decodes with (IO\KEYBD.INC)
IOS_USB         EQU     IOSVC + 108h            ; AL = a USF_* function: the
                                                ; USB controllers, the devices
                                                ; on them and the disks among
                                                ; those (IO\USB.INC)
IOS_TICKHOOK    EQU     IOSVC + 10Ch            ; EDI = a handler: called on
                                                ; every whole tick of the clock
                                                ; with interrupts off, free to
                                                ; use any register.  CF if the
                                                ; table is full (IO\VTIMER.INC)
IOS_TICKUNHOOK  EQU     IOSVC + 110h            ; EDI = the handler again: off
                                                ; the table.  CF if it was not
                                                ; there
IOS_BRGBLK      EQU     IOSVC + 114h            ; EDI -> a block_req (BR_*) in the
                                                ; low 1:1 page: the WfW bridge's
                                                ; USB-disk sector read/write while
                                                ; parked.  EAX=0, CF clear = the
                                                ; call was made; BR_STATUS carries
                                                ; the result (IO\BLOCK.INC)
IOS_AHCI        EQU     IOSVC + 118h            ; AL = an AHF_* function: SATA
                                                ; disks on an AHCI adapter
                                                ; (IO\AHCI.INC)
IOS_EXCREP      EQU     IOSVC + 11Ch            ; AL = EXR_ASK: CF clear if a
                                                ; ring-0 fault's report is kept
                                                ; and the BIOS may be called;
                                                ; EXR_SAY: print it again.  For
                                                ; dos_fault (IO\EXCEPT.INC)
EXR_ASK         EQU     0
EXR_SAY         EQU     1
IOS_VME         EQU     IOSVC + 120h            ; AL = VMF_ASK: AL = a VMES_*
                                                ; for how a box's CLI, STI, INT
                                                ; and the rest are answered;
                                                ; VMF_OFF: by the monitor from
                                                ; now on (VME=OFF, CONFIG.INC).
                                                ; See v86_vmeinit (VM86.INC)
VMF_ASK         EQU     0
VMF_OFF         EQU     1
VMES_NONE       EQU     0                       ; no VME on this processor (or
                                                ; a build that watches traps)
VMES_ON         EQU     1                       ; the processor answers them
VMES_OFF        EQU     2                       ; VME=OFF
VMES_NOINT      EQU     3                       ; ...all but INT n, which the
                                                ; monitor still answers: this
                                                ; processor's INT pushes the
                                                ; real IF, not the box's
VMES_FAIL       EQU     10h                     ; ...+ n: it has VME, and the
                                                ; check at boot found it wrong
IOS_DRVMEDIUM   EQU     IOSVC + 124h            ; AL = a BIOS drive -> AL =
                                                ; DSKF_SOLID, DSKF_SPINS or 0:
                                                ; what the disk says it is
                                                ; (blk_medium, IO\BLOCK.INC)
IOS_CLOCK       EQU     IOSVC + 128h            ; AL = a CKF_* function: the
                                                ; tick count that goes on past
                                                ; midnight, the fine time, and
                                                ; 40:6C set (IO\VTIMER.INC)

; IOS_CLOCK's functions.  CF for a function there is not.
;   CKF_COUNT    -> EAX = the 18.2 Hz tick count that goes on past
;                   midnight: one for every tick irq_timer counts, and
;                   nothing for what is written to 40:6C.  While the
;                   ROM counts (a BIOS call) or the machine is parked it
;                   follows 40:6C: a step back by less than an hour
;                   (CKF_HOUR) is midnight, by more a clock being set
;                   (no time); parked, a move of more than an hour
;                   either way is what the clock chip says has passed
;                   since the park, a step forward of more than a
;                   second goes no further than the chip, and days the
;                   chip saw go by in a park are added at its end
;                   (VTIMER.INC ck_cap, ck_days).  Starts at 40:6C at boot, wraps at 2^32
;                   (seven years).  Compare two by difference.
;                   Everything else preserved
;   CKF_FINE     -> EAX = that count, ECX = how far into the tick, in
;                   counts of the timer's 1,193,182 Hz input (0-65535),
;                   EDX = 40:6C at the same moment.  EAX * 65536 + ECX
;                   never goes back; EAX can be one ahead of CKF_COUNT
;                   while the tick's interrupt waits.  EBX, ESI, EDI,
;                   EBP preserved.  May be called with interrupts off
;   CKF_SETBIOS  EDX = ticks since midnight (below TICKS_PER_DAY): into
;                   40:6C, the midnight flag at 40:70 cleared - INT 1Ah
;                   /01h's job - and CKF_COUNT does not move.  CF for a
;                   count that is not a time of day.  Everything
;                   preserved
;   CKF_PARKSET  EDX = the flat address of a byte the parked DOS sets
;                   CK_CLKSET in when a DOS box sets DATE or TIME (the
;                   handoff block's RMH_FLAGS, DOS\PARK.INC), or 0: at
;                   the end of that park the days the clock chip says
;                   went by are not counted when it is set.  For the
;                   next park only.  Everything preserved (since
;                   2026-12-08; an older PMIO.SYS answers CF)
CKF_COUNT       EQU     0
CKF_FINE        EQU     1
CKF_SETBIOS     EQU     2
CKF_PARKSET     EQU     3
CK_CLKSET       EQU     80h                     ; RMDOS.INC's RMHF_CLKSET
CKF_HOUR        EQU     65543                   ; TICKS_PER_DAY / 24, rounded up

; Two 21h/F1h calls for any program, a DOS box's too (DOS\INT21.INC):
;   F1_CPUNI  AL = 2Ch, EDI (a box's ES:DI) -> 256 bytes -> the 128 UCS-2
;             words of bytes 80h-FFh in the code page in use, 80h's
;             first - the table long names go through (COUNTRY.SYS's
;             table 80h, or 437's built in); EAX = the code page, EBX =
;             the country.  CF, AX = ERR_ACCESS for a buffer that is not
;             the program's
;   F1_CLOCK  AL = 2Dh -> CKF_FINE's answer: EAX = the tick count that
;             goes on past midnight, ECX = counts of the timer's input
;             into that tick, EDX = 40:6C; and BX = the count's high
;             word, since a DOS program is handed 16 bits of each
;             register: it reads BX:AX, CX, and DX the low word of 40:6C
; A kernel older than 2026-12-06 answers both CF, AX = ERR_FUNC.
F1_CPUNI        EQU     2Ch
F1_CLOCK        EQU     2Dh

;---------------------------------------------------------------------
; AHCI.  The adapter is found and its ports looked at during boot, and
; nothing on it is changed until PMDOS asks (AHF_START, after CONFIG.SYS
; - AHCI=OFF and a safe-mode start never do).  Then each SATA disk the
; BIOS knows as 80h to 87h, and the IDE driver does not, is taken over
; under that number, found by its sector 0, and each CD-ROM drive is
; taken as a CD-ROM unit (CUK_AHCI) - unless the BIOS is reading a
; disk image from a CD, which it does through one of those ports.
; After a start from a CD with no emulation the CD-ROM drives are taken
; first, before the boot drive is looked for (AHF_CDSTART).  21h/F1h
; AL=2Ah hands the report to \TESTS\AHCITEST.
;---------------------------------------------------------------------
AHF_REPORT      EQU     0       ; EDI -> AHR_LEN bytes: the report below
AHF_START       EQU     1       ; the disks taken from the BIOS, and the
                                ;    CD-ROM drives if they were not yet
AHF_OWNS        EQU     2       ; DL = a BIOS drive -> CF clear if it is
                                ;    an AHCI disk of the kernel's, or -
                                ;    while an AHCI CD-ROM drive is the
                                ;    kernel's - any number past the BIOS's
                                ;    hard disks, where its CD-ROMs are
AHF_CDSTART     EQU     3       ; the CD-ROM drives only, after a start
                                ;    from a CD (DOSMAIN, before disk_scan)

AHS_NONE        EQU     0       ; AHR_STATE: no AHCI adapter
AHS_FOUND       EQU     1       ; found, not started (yet, or AHCI=OFF)
AHS_STARTED     EQU     2       ; started: AHR_UNITS disks are ours, and
                                ;    the ports with AHPF_CD
AHS_NOREGS      EQU     3       ; its registers could not be reached
AHS_NOHAND      EQU     4       ; the BIOS would not hand it over
AHS_NOAE        EQU     5       ; not in AHCI mode, so left alone

AHR_STATE       EQU     0       ; db - AHS_*
AHR_NREC        EQU     1       ; db - port records filled
AHR_UNITS       EQU     2       ; db - disks in use
AHR_BIOSOK      EQU     3       ; db - bit 0: the BIOS read 80h's sector
                                ;      0, bit 1: 81h's, on to bit 7: 87h's
AHR_PCI         EQU     4       ; dd - bus, device, function, as PCI.INC
AHR_ID          EQU     8       ; dd - device:vendor
AHR_ABAR        EQU     12      ; dd - where its registers are
AHR_CAP         EQU     16      ; dd - CAP, GHC, PI, VS, CAP2 and BOHC,
AHR_GHC         EQU     20      ;      as found
AHR_PI          EQU     24
AHR_VS          EQU     28
AHR_CAP2        EQU     32
AHR_BOHC        EQU     36
AHR_BTOT0       EQU     40      ; dd - sectors by INT 13h/48h, 80h and
AHR_BTOT1       EQU     44      ;      81h, 0 if it did not say.  82h to
                                ;      87h's are the kernel's alone: the
                                ;      report kept its length, so an older
                                ;      AHCITEST's buffer still holds it
AHR_PORTS       EQU     48      ; the ports, AHP_LEN each
AHR_MAXPORT     EQU     8

AHP_NUM         EQU     0       ; db - the port's number
AHP_STAGE       EQU     1       ; db - how far it got, a letter (AHCITEST)
AHP_DRIVE       EQU     2       ; db - its BIOS drive, if AHPF_OWNED
AHP_FLAGS       EQU     3       ; db - AHPF_*
AHP_SSTS        EQU     4       ; dd - the link, at boot
AHP_SIG         EQU     8       ; dd - the device's signature, at boot
AHP_TFD         EQU     12      ; dd - its status and error, last seen
AHP_IS          EQU     16      ; dd - PxIS and PxSERR when a command
AHP_SERR        EQU     20      ;      last failed
AHP_BCLB        EQU     24      ; dd - the BIOS's command list and PxCMD,
AHP_BCMD        EQU     28      ;      as last found
AHP_TOTAL       EQU     32      ; dd - sectors, from IDENTIFY
AHP_MATCH       EQU     36      ; db - bit 0: its sector 0 is 80h's,
                                ;      bit 1: 81h's, on to bit 7: 87h's
AHP_ERRS        EQU     37      ; db - commands that failed
AHP_MEDIUM      EQU     38      ; db - DSKF_SOLID, DSKF_SPINS or 0 (ata_medium)
AHP_MODEL       EQU     40      ; ATA_MODEL_LEN bytes, space padded
AHP_LEN         EQU     80
AHR_LEN         EQU     AHR_PORTS + AHR_MAXPORT * AHP_LEN

AHPF_DISK       EQU     01h     ; a disk's signature
AHPF_ATAPI      EQU     02h     ; a packet device's
AHPF_TAKEN      EQU     04h     ; the port is on the kernel's lists now
AHPF_OWNED      EQU     08h     ; ...and its disk is AHP_DRIVE
AHPF_LBA48      EQU     10h
AHPF_NOT512     EQU     20h     ; sectors that are not 512 bytes
AHPF_CD         EQU     40h     ; ...or it is a CD-ROM unit of the kernel's
AHPF_PDMA       EQU     80h     ; the CD-ROM drive takes its data by DMA

;---------------------------------------------------------------------
; block_req - the WfW bridge's sector-I/O request, in the VxD's low 1:1
; page (so BR_DATA's linear == physical for the USB controller's DMA).
; Shared with CMD\PMDOS386\pmdos386.asm; a change here is a change there
; (the note above BRG_SIGVAL says what an older PMDOS.386 does then).
;---------------------------------------------------------------------
BR_OP           EQU     0                       ; 0 = read, 1 = write
BR_DRIVE        EQU     4                       ; the block drive number (USB_DRV0 up)
BR_LBA          EQU     8                       ; starting sector
BR_COUNT        EQU     12                      ; sector count (1 per bridge call for now)
BR_STATUS       EQU     16                      ; out: 0, or an INT 13h status byte
BR_RESULT       EQU     20                      ; out: sectors moved
BR_DATA         EQU     32                      ; the sector payload
BR_SIZE         EQU     32 + 512                ; one sector's worth

;---------------------------------------------------------------------
; USB.  The controllers are found on the PCI bus at boot and DRIVEN
; only once PMDOS asks (USF_START, after CONFIG.SYS has had its say):
; taking a controller from the BIOS ends the BIOS's own keyboard and
; disk emulation, so it is a decision CONFIG.SYS gets a vote on.  The
; memory the controllers' schedules live in is PMDOS's to find, out of
; the arena, and PMIO's to use.
;---------------------------------------------------------------------
USF_COUNT       EQU     0       ; -> ECX = UHCI and OHCI controllers found,
                                ;    EDX = EHCI ones.  Nothing is touched
USF_START       EQU     1       ; EBX = a 4K-aligned block of USB_MEMNEED
                                ;    bytes -> the controllers taken over,
                                ;    the devices present enumerated, and
                                ;    the keyboards, mice and disks among
                                ;    them in service.  CF if there was
                                ;    nothing to start
USF_UNIT        EQU     2       ; DL = a disk unit, 0 to USB_MAXUNITS-1,
                                ;    EDI -> 24 bytes for INQUIRY's vendor
                                ;    and product -> AL = USBUF_* flags, AH
                                ;    = its attach generation, EBX = sectors
                                ;    (0 until it has been asked), CL =
                                ;    device slot, CH = the BIOS drive the
                                ;    unit took the place of (80h-87h), or
                                ;    0.  A unit with one answers AL = 0:
                                ;    the disk has the BIOS drive's letters
                                ;    and the USB letter stays empty.  CF if
                                ;    there is no such unit.  Reads nothing
                                ;    from the device: the tables as they
                                ;    stand
USF_DEVICE      EQU     3       ; DL = a device slot, EDI -> USBD_LEN bytes
                                ;    -> that slot copied out, ECX =
                                ;    USB_MAXDEV.  CF if the slot is empty
USF_HC          EQU     4       ; DL = a controller, EDI -> USBH_LEN bytes
                                ;    -> that controller, ECX = how many.
                                ;    CF if there is no such one
USF_RESCAN      EQU     5       ; every port looked at again, now
USF_PROBE       EQU     6       ; DL = a disk unit -> the medium asked what
                                ;    it is (INQUIRY, READ CAPACITY): AL =
                                ;    USBUF_*, EBX = sectors.  CF if it is
                                ;    not there or would not say
USF_KEEPALIVE   EQU     7       ; keep USB owned across the park (the WfW
                                ;    bridge needs it), from CONFIG.SYS
                                ;    USB=ON,KEEPALIVE.  No args; always NC

; what 21h/F1h AL=24h asks, in bits 16-23 of EAX (fF1_usb, INT21.INC)
USBF_DEVICE     EQU     0       ; DL = slot, EDI -> USBD_LEN bytes; ECX = slots
USBF_HC         EQU     1       ; DL = controller, EDI -> USBH_LEN; ECX = count
USBF_UNIT       EQU     2       ; DL = unit, EDI -> 24 bytes: USF_UNIT's answer
USBF_PROBE      EQU     3       ; DL = unit: USF_PROBE's answer

USBUF_ATTACHED  EQU     01h     ; a device is on the unit
USBUF_READY     EQU     02h     ; ...and has said what it is
USBUF_WRPROT    EQU     04h     ; ...and refused a write for being protected
USBUF_NOTDISK   EQU     08h     ; ...and is not a 512-byte-sector disk (a
                                ;    CD-ROM, or a block size this kernel
                                ;    does not move)

USB_MAXHC       EQU     4       ; controllers driven
USB_MAXDEV      EQU     8       ; devices on all of them together
USB_MAXUNITS    EQU     4       ; disk units: BIOS-style drives USB_DRV0 up
MAX_PHYS        EQU     8       ; hard disks the block layer has numbers
                                ; for: BIOS 80h to 87h, as many as MS-DOS's
                                ; FDISK showed.  The BIOS's own count (40:75)
                                ; decides how many of them it is asked about
USB_DRV0        EQU     80h + MAX_PHYS  ; the block layer's number for unit
                                ; 0, 88h: past every hard disk, because a
                                ; BIOS calls its third disk 82h whatever this
                                ; kernel would like it to be called
USB_MEMNEED     EQU     0A000h  ; 40K: a 4K frame list a UHCI controller,
                                ; the descriptor pool and the buffers.  4K
                                ; aligned, and PMDOS allocates the slack

; one device slot, as USF_DEVICE copies it out
USBD_STATE      EQU     00h     ; db - USBS_*
USBD_HC         EQU     01h     ; db - which controller
USBD_PORT       EQU     02h     ; db - its port there, from 1
USBD_PARENT     EQU     03h     ; db - FFh on a root port, else the hub's slot
USBD_ADDR       EQU     04h     ; db - its USB address
USBD_SPEED      EQU     05h     ; db - 0 full speed, 1 low
USBD_MAXP0      EQU     06h     ; db - endpoint 0's packet size
USBD_CLASS      EQU     07h     ; db - USBC_*: what this kernel took it for
USBD_IFACE      EQU     08h     ; db - the interface that class is on
USBD_EPIN       EQU     09h     ; db - its IN endpoint (interrupt or bulk)
USBD_EPOUT      EQU     0Ah     ; db - its bulk OUT endpoint
USBD_TOGIN      EQU     0Bh     ; db - the bulk data toggles
USBD_TOGOUT     EQU     0Ch     ; db
USBD_FLAGS      EQU     0Dh     ; db - USBDF_*
USBD_UNIT       EQU     0Eh     ; db - a disk's unit; a hub's port count
USBD_LEDS       EQU     0Fh     ; db - a keyboard's lights as last told
USBD_MAXPIN     EQU     10h     ; dw - the IN endpoint's packet size
USBD_MAXPOUT    EQU     12h     ; dw - ...and the OUT's
USBD_VID        EQU     14h     ; dw - vendor
USBD_PID        EQU     16h     ; dw - product
USBD_QH         EQU     18h     ; dd - the interrupt queue (PMIO's own)
USBD_RING       EQU     1Ch     ; dd - its first descriptor
USBD_RINGI      EQU     20h     ; db - the next one to look at
USBD_RINGN      EQU     21h     ; db - how many
USBD_SUB        EQU     22h     ; db - where enumeration has got to
USBD_TRIES      EQU     23h     ; db - how often the step has failed
USBD_TIME       EQU     24h     ; dd - the tick the step began at
USBD_REPORT     EQU     28h     ; 8 bytes - the last HID report
USBD_REPKEY     EQU     30h     ; db - the key that is repeating, 0 for none
USBD_CFGVAL     EQU     31h     ; db - bConfigurationValue
USBD_HPORT      EQU     32h     ; db - a hub: the port being asked about
USBD_HGOOD      EQU     33h     ; db - a hub: power-good time, 2ms units
USBD_REPMS      EQU     34h     ; dw - milliseconds towards the next repeat
USBD_IPROD      EQU     36h     ; db - the product string's index
USBD_RSVD       EQU     37h     ; db
USBD_NAME       EQU     38h     ; 32 bytes - the product string, ASCIIZ
USBD_LEN        EQU     58h

USBS_FREE       EQU     0       ; nothing in the slot
USBS_ENUM       EQU     1       ; being enumerated: USBD_SUB says how far
USBS_READY      EQU     2       ; configured and in service
USBS_DEAD       EQU     3       ; gave up on it; it still holds its port
USBS_GONE       EQU     4       ; unplugged, and its queues not yet taken down

USBC_OTHER      EQU     0       ; a device this kernel has no use for
USBC_KBD        EQU     1       ; boot-protocol keyboard
USBC_MOUSE      EQU     2       ; boot-protocol mouse
USBC_DISK       EQU     3       ; mass storage, bulk-only
USBC_HUB        EQU     4

USBDF_LOWSPEED  EQU     01h
USBDF_ANNOUNCED EQU     02h     ; PMDOS has said it is there
USBDF_SWEPT     EQU     80h     ; a hub: every port has been asked about once

; one controller, as USF_HC copies it out
USBH_KIND       EQU     00h     ; db - USBK_*
USBH_NPORTS     EQU     01h     ; db
USBH_FLAGS      EQU     02h     ; db - USBHF_*
USBH_IRQ        EQU     03h     ; db - the line the BIOS gave it (unused)
USBH_PCI        EQU     04h     ; dd - bus:device:function, PCI.INC's form
USBH_BASE       EQU     08h     ; dd - I/O base (UHCI) or registers (OHCI)
USBH_LEN        EQU     0Ch

USBK_UHCI       EQU     1
USBK_OHCI       EQU     2
USBK_EHCI       EQU     3       ; found, told to hand its ports down, not driven

USBHF_LEGACY    EQU     01h     ; the BIOS had its legacy emulation on it
USBHF_OWNED     EQU     02h     ; this kernel is driving it
USBHF_OUT32     EQU     04h     ; at most 32 packets go out in one transfer
                                ; (QEMU's OHCI: OHCI.INC, oh_init)

KLS_SET         EQU     0       ; ESI -> a KBL_ record that stays where it is
                                ;    and has been checked, or 0 for none; DL =
                                ;    1 if the DOS data segment has the INT 09h
                                ;    stub (GNLS_KBSTUB)
KLS_GET         EQU     1       ; -> ESI = the record or 0, AL = 1 if the
                                ;    keyboard is using it
KLS_MODE        EQU     2       ; DL = 0 the US keyboard, 1 the layout
KLS_INJECT      EQU     3       ; DL = a scan code, as if the keyboard had
                                ;    sent it: what 21h/F1h AL=23h is, for the
                                ;    tests (TOOLS\KBLTEST.ASM)
KLS_RAW         EQU     4       ; DL = 1: every byte the keyboard sends from
                                ;    now on is kept for a native program, in
                                ;    the order it came, and makes no key in
                                ;    the ring; DL = 0: as before.  Either way
                                ;    what was kept is thrown away
KLS_RAWREAD     EQU     5       ; EDI -> room, ECX = its bytes -> ECX = the
                                ;    kept bytes moved there, oldest first

ACPF_FIND       EQU     0       ; -> CF clear if ACPI can switch this machine
                                ;    off.  CF and AL = ACPE_NONE if there are
                                ;    no ACPI tables, ACPE_NOOFF if there are
                                ;    and they give no way to do it
ACPF_OFF        EQU     1       ; switch it off.  The caches are the caller's
                                ;    to write first - 21h/F1h AL=1Eh does.
                                ;    Returns, with CF, only if the machine is
                                ;    still running some seconds later
ACPF_REPORT     EQU     2       ; ACPF_FIND, and what it found, as far as it
                                ;    got - on CF too:
                                ;    EAX = the RSDP's physical address
                                ;    EBX = PM1b control port:PM1a control port
                                ;    ECX = PM1a control as it reads now (high
                                ;          word), SLP_TYPb (CH), SLP_TYPa (CL)
                                ;    EDX = ACPI_DISABLE, ACPI_ENABLE (bits
                                ;          31-24, 23-16), SMI_CMD port (DX)
                                ;    ESI = PM timer port:PM1a event port
                                ;    EDI = where \_S5_ is, 0 if not found
                                ;    A port of 0 is one the FADT has not got

ACPE_NONE       EQU     1
ACPE_NOOFF      EQU     2

; 21h/F1h AL=1Eh, bits 16-23 of EAX.  A DOS box passes AX alone, so it
; always means PWF_OFF from there.
PWF_OFF         EQU     0       ; switch the machine off
PWF_QUERY       EQU     1       ; switch nothing: ACPF_REPORT's registers

;---------------------------------------------------------------------
; CD-ROM UNITS, AND THE SCSI ONES AMONG THEM.
;
; A unit number - what IOS_CDREAD and the rest take in AL, what
; DRV_BIOS holds on a DRVF_CDROM row, what MSCD001 counts in - is a
; place in PMIO's unit table (IO\CDUNIT.INC), and a unit is served by
; one of two transports: ATAPI, the packet interface on an IDE
; channel, or SCSI, through a host adapter.  Both carry the same
; command blocks, so nothing above the table knows which it has.
; The ATAPI units come first, in probe order, so a machine with no
; SCSI numbers its drives exactly as it always did.
;
; SCSI units arrive after CONFIG.SYS: PMDOS asks for the probe
; (SSF_PROBE) once the DEVICE= lines have run, because a loaded ASPI
; manager owns its adapter and the probe has to know that before it
; resets anything.  ASPI.INC registers what the manager can see as
; adapters of a kind of their own (SSF_ADDHBA, SSF_ADDDEV).
;---------------------------------------------------------------------
CDU_MAX         EQU     8               ; units of every kind together:
                                        ; F0h..F7h in CACHE.INC

; PMIO's own: one row of the unit table, cun_tab
CUE_KIND        EQU     0               ; db - CUK_*
CUE_DEVIDX      EQU     1               ; db - its ATA slot, or its row
                                        ;      in the SCSI device table
CUE_DEV         EQU     4               ; dd - the ATA device entry, or
                                        ;      the SDV_LEN row
CUE_PENDP       EQU     8               ; dd - the byte its listener bits
                                        ;      are kept in
CUE_LEN         EQU     12

CUK_ATAPI       EQU     1               ; ATAPI.INC's atapi_exec
CUK_SCSI        EQU     2               ; SCSI.INC's scs_cdexec
CUK_AHCI        EQU     3               ; AHCI.INC's ahci_cdexec; CUE_DEVIDX
                                        ; is the port's record, CUE_DEV it

SCSI_MAXHBA     EQU     4               ; host adapters, every kind
SCSI_MAXDEV     EQU     16              ; devices of any type, every bus

; SSF_* - IOS_SCSI's functions, in AH
SSF_PROBE       EQU     0       ; AL = SPF_* -> ECX = adapters PMIO drives
                                ;    itself.  Looks for them, scans each
                                ;    bus, and rebuilds the unit table
SSF_ADDHBA      EQU     1       ; EDI -> an HBA_LEN record, filled in by
                                ;    an outside transport -> EAX = its
                                ;    adapter number.  CF if full
SSF_ADDDEV      EQU     2       ; AL = adapter, DL = target, DH = LUN,
                                ;    ESI -> 36 bytes of INQUIRY data.
                                ;    CF if full.  A device PMIO already
                                ;    drives itself, seen again through
                                ;    an ASPI manager, is kept with
                                ;    SDF_DUP set and is not a unit
SSF_BUILD       EQU     3       ; -> ECX = CD units: the table rebuilt
SSF_ADAPTER     EQU     4       ; AL = adapter, EDI -> HBA_LEN bytes
                                ;    -> ECX = adapters.  CF if no such
SSF_DEVICE      EQU     5       ; AL = device, EDI -> SDV_LEN bytes
                                ;    -> ECX = devices.  CF if no such
SSF_CDDESC      EQU     6       ; AL = CD unit, EDI -> a CDU_LEN record,
                                ;    every field (see CDU_* below) ->
                                ;    ECX = units.  CF if no such unit

SPF_NATIVE      EQU     01h     ; look for the cards PMIO has drivers for
SPF_ASPI        EQU     02h     ; an ASPI manager is loaded: an adapter
                                ; whose mailboxes are already set up is
                                ; the manager's, and is left alone

; HBA_* - a host adapter.  SSF_ADDHBA takes one of these.
HBA_EXEC        EQU     00h     ; dd - the routine that runs a request:
                                ;      EBX -> this record, EDI -> SRQ_SIZE.
                                ;      CF on failure, every register kept
HBA_KIND        EQU     04h     ; db - SHK_*
HBA_ID          EQU     05h     ; db - its own SCSI ID
HBA_FLAGS       EQU     06h     ; db - SHF_*
HBA_NUM         EQU     07h     ; db - ASPI's number for it, or 0
HBA_BASE        EQU     08h     ; dw - I/O base, 0 if it has none here
HBA_IRQ         EQU     0Ah     ; db - FFh if unknown or unused
HBA_DMA         EQU     0Bh     ; db - FFh if none
HBA_MAXX        EQU     0Ch     ; dd - most bytes one request may move
HBA_NAME        EQU     10h     ; 16 bytes, space padded
HBA_PRIV        EQU     20h     ; dd - the driver's own
HBA_LEN         EQU     24h

SHK_AHA         EQU     1       ; Adaptec AHA-154x
SHK_BUSLOGIC    EQU     2       ; BusLogic, which speaks the same
SHK_PAS16       EQU     3       ; the SCSI port on a Pro Audio Spectrum
SHK_ASPI        EQU     4       ; whatever an ASPI manager drives

SHF_BOUNCE      EQU     01h     ; data goes through SCSI_BUF: the card
                                ; masters the bus with 24-bit addresses
SHF_GONE        EQU     02h     ; taken over: its devices are not used
SHF_PCI         EQU     04h     ; found on the PCI bus

; SDV_* - a device on one of those buses, of any type
SDV_HBA         EQU     00h     ; db - adapter number
SDV_TARGET      EQU     01h     ; db
SDV_LUN         EQU     02h     ; db
SDV_TYPE        EQU     03h     ; db - INQUIRY byte 0: qualifier and type
SDV_FLAGS       EQU     04h     ; db - SDF_*
SDV_PEND        EQU     05h     ; db - per-listener "the medium moved",
                                ;      as ATAPI.INC keeps it per slot
SDV_ANSI        EQU     06h     ; db - INQUIRY byte 2: SCSI-1, -2...
SDV_RMB         EQU     07h     ; db - INQUIRY byte 1: removable in bit 7
SDV_INQ         EQU     08h     ; 28 bytes: vendor 8, product 16,
                                ;           revision 4, as sent
SDV_LEN         EQU     24h

SDF_MODE6       EQU     01h     ; refused MODE SENSE(10): use the 6-byte
                                ; forms and turn the answers round
SDF_DUP         EQU     02h     ; also seen another way; this row unused

SCSI_TYPE_CD    EQU     05h     ; INQUIRY peripheral type: CD-ROM
SCSI_TYPE_WORM  EQU     04h     ; ...and write-once, which reads CDs

; SRQ_* - one request to a host adapter
SRQ_TARGET      EQU     00h     ; db
SRQ_LUN         EQU     01h     ; db
SRQ_CDBLEN      EQU     02h     ; db - 6, 10 or 12
SRQ_DIR         EQU     03h     ; db - SRD_*
SRQ_BUF         EQU     04h     ; dd - flat address of the data
SRQ_COUNT       EQU     08h     ; dd - bytes, 0 for no data phase
SRQ_GOT         EQU     0Ch     ; dd - out: bytes moved.  A card that
                                ;      cannot say returns SRQ_COUNT, with
                                ;      what it did not send left zero
SRQ_HSTAT       EQU     10h     ; db - out: SRH_*
SRQ_TSTAT       EQU     11h     ; db - out: the target's status byte
SRQ_SLEN        EQU     12h     ; db - out: sense bytes in SRQ_SENSE
SRQ_CDB         EQU     14h     ; 12 bytes
SRQ_SENSE       EQU     20h     ; 18 bytes
SRQ_SIZE        EQU     34h

SRD_IN          EQU     0       ; the target sends
SRD_OUT         EQU     1       ; the target receives
SRD_NONE        EQU     2       ; no data phase

SRH_OK          EQU     0
SRH_NODEV       EQU     1       ; nothing answered selection
SRH_TIMEOUT     EQU     2       ; it answered and then never finished
SRH_ERROR       EQU     3       ; the adapter or the bus failed it

SCSI_ST_GOOD    EQU     00h     ; target status bytes
SCSI_ST_CHECK   EQU     02h
SCSI_ST_BUSY    EQU     08h

; THE BOUNCE BUFFER.  An ISA card that masters the bus puts 24 bits of
; address on it, so whatever it reads or writes has to be below 16MB -
; and the caller's buffer may be a cache block at 2GB, a native
; program's slot, or a box's upper memory that only appears to be at
; C8000h.  Every transfer to or from such a card goes through here,
; which is below 16MB, identity mapped and the kernel's, and the copy
; costs nothing next to the SCSI bus.  It is the 64K under PMIO, which
; KBSS and the trace's buffers stop short of (the .ERRE below).
SCSI_BUF        EQU     IO_PM_BASE - 10000h
SCSI_BUFLEN     EQU     10000h

; THE VECTOR TABLE BIOS CALLS RUN WITH once CONFIG.SYS is finished
; (rm_freeze, RMCALL.INC): 1K, the last of the space under SCSI_BUF
; that the DMA bounce buffer and the trace's buffers leave.  Above 1MB,
; where a DOS box cannot reach, on a page ring 3 cannot write, and
; below 16MB, where a LIDT made in 16-bit code can put a table.
BIOS_IVT        EQU     SCSI_BUF - 400h
.ERRE   (KBSS_BASE + KBSS_LEN) LE BIOS_IVT, <KBSS has grown into BIOS_IVT>
.ERRE   (DMA_BUF + DMA_BUFLEN) LE BIOS_IVT, <the DMA bounce buffer has grown into BIOS_IVT>
IFDEF DBG_LPT
.ERRE   (DBG_MEM + DBG_MEMLEN) LE BIOS_IVT, <the trace buffers have grown into BIOS_IVT>
ENDIF
.ERRE   (BIOS_IVT + 400h) LE 01000000h, <BIOS_IVT is out of a 16-bit LIDT's reach>

PLM_STAGE       EQU     0       ; db - the PS/2 probe: the last step it
                                ;      began, a letter (MOUSE.INC)
PLM_SEEN        EQU     1       ; db - which of the bytes below were read,
                                ;      bit 0 for PLM_CMD0 upwards
PLM_CMD0        EQU     2       ; db - the 8042's command byte as found
PLM_CMDOFF      EQU     3       ; db - ...after A7h
PLM_CMDON       EQU     4       ; db - ...after A8h
PLM_TEST        EQU     5       ; db - what A9h answered
PLM_ACK         EQU     6       ; db - what the reset was answered with
PLM_BAT         EQU     7       ; db - the self-test byte
PLM_ID          EQU     8       ; db - the device's ID
PLM_ENABLE      EQU     9       ; db - what F4h was answered with
PLM_EQUIP       EQU     10      ; db - the BIOS's equipment byte: bit 2 is
                                ;      its own opinion about a mouse
PLM_HW          EQU     11      ; db - what was found, MS_*
PLM_TRIES       EQU     12      ; db - resets sent
PLM_WHEEL       EQU     13      ; db - the ID after it was asked for its
                                ;      wheel: 03h a wheel, 00h none, FFh
                                ;      no answer (ms_ps2wheel)

PLI_FIRST       EQU     16      ; eight devices from here, PLI_LEN each:
PLI_LEN         EQU     12      ; two to a channel, master first
PLI_BASE        EQU     0       ; dw - the channel's port
PLI_STAGE       EQU     2       ; db - how far ata_identify got, a letter
PLI_FLAGS       EQU     3       ; db - ATDF_* as it ended
PLI_ST0         EQU     4       ; db - status before anything was written
PLI_ST1         EQU     5       ; db - after the select
PLI_ST2         EQU     6       ; db - after IDENTIFY DEVICE
PLI_ST3         EQU     7       ; db - after IDENTIFY PACKET DEVICE
PLI_SIG         EQU     8       ; dw - LBA1 above LBA2, after IDENTIFY
PLI_ERR         EQU     10      ; db - the error register, after it
PLI_SEEN        EQU     11      ; db - which were read, bit 0 for PLI_ST0

PLP_FIRST       EQU     112     ; ISA Plug and Play (ISAPNP.INC):
PLP_STAGE       EQU     0       ; db - how it ended, a letter
PLP_CARDS       EQU     1       ; db - cards that answered
PLP_RDP         EQU     2       ; dw - the port they were read at
PLP_VENDOR      EQU     4       ; dd - the ID of the card with the IDE
                                ;      controller, as its four bytes
PLP_CSN         EQU     8       ; db - that card's number
PLP_LD          EQU     9       ; db - and the controller's device number
PLP_OLD         EQU     10      ; dw - where it was found switched on,
                                ;      0 = it was off
PLP_BASE        EQU     12      ; dw - its command block now
PLP_CTL         EQU     14      ; dw - its control port now

FPU_INFO        EQU     0       ; -> EAX = FPUF_* flags, EBX = FPU_AREA
FPU_KEEP        EQU     1       ; EDI -> FPU_AREA bytes, on a 16-byte
                                ;    boundary: the state as it stands goes
                                ;    there, and what is left is a fresh one
FPU_BACK        EQU     2       ; ESI -> what FPU_KEEP filled in
FPU_FRESH       EQU     3       ; as the processor's reset leaves it, with
                                ;    every exception masked
FPU_NATIVE      EQU     4       ; a native program is about to run: with
                                ;    the emulator, CR0 is made to send its
                                ;    coprocessor instructions there again
                                ;    (FPU.INC, fpu_reclaim)
FPU_SETEMU      EQU     5       ; X87EMU.SYS is in: EDX = its x87_trap,
                                ;    ECX = its x87_init, EBX -> its dword
                                ;    for fpu_uok's address; CF if refused,
                                ;    EAX = FSE_* (FPU.INC, fpv_setemu;
                                ;    NDS_FPUEMU)
FSE_X87         EQU     1       ; FPU_SETEMU refused: a coprocessor
FSE_HAVE        EQU     2       ;    ...an emulator is in already
FSE_BAD         EQU     3       ;    ...an entry or EBX was 0

FPU_AREA       EQU     512                     ; what FXSAVE writes; FNSAVE
                                                ; uses the first 108 of it

; FPU_INFO's answer, which is also 21h/F1h AL=13h's.
FPUF_X87        EQU     01h                     ; there is a coprocessor
FPUF_FXSR       EQU     02h                     ; states are kept with FXSAVE
FPUF_SSE        EQU     04h                     ; SSE instructions may be used
FPUF_SSE2       EQU     08h                     ; ...and the processor has SSE2
FPUF_MMX        EQU     10h                     ; ...and MMX
FPUF_NE         EQU     20h                     ; a coprocessor error arrives as
                                                ; exception 16
FPUF_IRQ13      EQU     40h                     ; ...or on interrupt line 13
FPUF_EMU        EQU     80h                     ; no coprocessor, and a native
                                                ; program's instructions are
                                                ; emulated (X87EMU.SYS, from
                                                ; CONFIG.SYS time)

FPU_IRQ         EQU     13                      ; the line, and the vector a DOS
FPU_VEC         EQU     75h                     ; program knows it by
FPU_STUCK       EQU     36                      ; ticks: two seconds of the same
                                                ; error at the same address and
                                                ; nothing else is a program that
                                                ; has stopped
DPMI_FPTICKS    EQU     FPU_STUCK

BUS_PARAS       EQU     4                       ; the INT 4Bh stub below 1MB,
                                                ; and the INT 08h one after it
VT_STUB         EQU     10h                     ; ...at this offset (VTIMER.INC)

; IOS_BUS and 21h/F1h AL=12h: the function is in AH.
BUS_PCIHERE     EQU     00h     ; -> EAX bit 0 set if there is a PCI bus,
                                ;    bit 1 if it is reached through
                                ;    configuration mechanism 2 (devices
                                ;    0-15 only); EBX = the last bus
                                ;    number, ECX = functions found, EDX =
                                ;    the edge/level register (a bit a
                                ;    line, set = level)
BUS_PCIENUM     EQU     01h     ; SI = n -> EBX = the nth function's
                                ;    address, EAX = device:vendor, ECX =
                                ;    class, subclass, prog-if, revision
BUS_PCICLASS    EQU     02h     ; ECX = class:subclass:prog-if in the low
                                ;    24 bits, SI = n -> EBX = the nth one
BUS_PCIID       EQU     03h     ; CX = vendor, DX = device, SI = n -> EBX
BUS_PCIREAD     EQU     04h     ; EBX = address, DL = register, DH = 1, 2
                                ;    or 4 bytes -> EAX
BUS_PCIWRITE    EQU     05h     ; the same, and ECX = what to write
BUS_PCIBAR      EQU     06h     ; EBX = address, DL = 0..5 -> EAX = base,
                                ;    EDI = its high half, ECX = size, EDX
                                ;    = BARF_* flags
BUS_PCIIRQ      EQU     07h     ; EBX = address -> AL = the line, AH = the
                                ;    pin (0 = none), EDX = 1 if that line
                                ;    is level-triggered
BUS_MAPPHYS     EQU     10h     ; EBX = physical, ECX = bytes -> EAX
BUS_PHYSOF      EQU     11h     ; EBX = linear, ECX = bytes -> EAX = the
                                ;    physical address, ECX = how far it
                                ;    runs on from there unbroken
BUS_IRQSTAT     EQU     20h     ; DL = an IRQ -> EAX = IRQF_* flags, EBX =
                                ;    interrupts taken on it, ECX = how
                                ;    many went to a DOS box, EDX = how
                                ;    many nobody claimed
BUS_DMASTAT     EQU     21h     ; -> EAX = 8237 transfers refused, EBX = a
                                ;    bit for each channel the kernel keeps,
                                ;    ECX = the bounce buffer's size, EDX =
                                ;    the channel that has it plus one, or 0
                                ;    (IO\VDMA.INC)
BUS_PNPHERE     EQU     30h     ; ISA Plug and Play (IO\ISAPNP.INC): -> EAX
                                ;    = the cards numbered at boot, EBX =
                                ;    the port they are read at
BUS_PNPRES      EQU     31h     ; DL = a card, EDI -> ECX bytes -> ECX =
                                ;    bytes there: its 9-byte identifier
                                ;    and its resource data, end tag and all
BUS_PNPREGS     EQU     32h     ; DL = a card, DH = a logical device, EDI
                                ;    -> 256 bytes: its registers 30h-0AFh
                                ;    at their own offsets
BUS_PNPSET      EQU     33h     ; DL = a card, DH = a logical device, ESI
                                ;    -> ECX (register, value) byte pairs,
                                ;    written in order; none below 30h
BUS_SELFTEST    EQU     2Fh     ; only in a kernel built -dIRQ_SELFTEST:
                                ;    see iqx_report in IO\IRQ.INC

BARF_IO         EQU     01h                     ; ports, not memory
BARF_64         EQU     02h                     ; a 64-bit one: two registers
BARF_PREF       EQU     04h                     ; prefetchable
BARF_LOW        EQU     08h                     ; must be below 1MB
BARF_NONE       EQU     80h                     ; nothing is decoded there

IRQF_KERNEL     EQU     01h                     ; the kernel's own, never shared
IRQF_HOOKED     EQU     02h                     ; a driver has a handler on it
IRQF_BOXWANT    EQU     04h                     ; a DOS box has it unmasked
IRQF_PENDING    EQU     08h                     ; ...and is owed one
IRQF_INSERV     EQU     10h                     ; ...and is in its handler
IRQF_LEVEL      EQU     20h                     ; level-triggered
IRQF_OPEN       EQU     40h                     ; unmasked at the 8259 now
IRQF_DEAD       EQU     80h                     ; masked for good: it kept
                                                ; arriving and nobody took it

IRQ_CHAIN       EQU     4                       ; handlers a line
; The lines a DOS box may have.  Not the timer, the keyboard or the
; cascade, which are the kernel's; not the floppy, which the BIOS
; drives from real mode; not the two ATA channels; not the coprocessor;
; and not 12, because a mouse byte nobody reads blocks the keyboard
; behind it (see irq_timer) and the kernel has a driver for it.
VP_GUEST        EQU     0FB8h                   ; 3, 4, 5, 7, and 8 to 11
; ...and the lines that can be DELIVERED to one, which is those and the
; timer.  The timer's line is never the box's to open or shut - the
; kernel's clock is on it - but every tick is owed to a box that has
; hooked INT 08h or INT 1Ch (VTIMER.INC), and goes in through the same
; registers as a card's interrupt.
VP_DELIVER      EQU     VP_GUEST OR 1

MS_PARAS        EQU     8                       ; the INT 33h stub below 1MB
MS_NONE         EQU     0                       ; what PMIO found: nothing,
MS_PS2          EQU     1                       ; a PS/2 mouse on IRQ 12,
MS_SERIAL       EQU     2                       ; a serial one on IRQ 3 or 4
MS_USB          EQU     3                       ; or a USB one (IO\USBHID.INC),
                                                ; which is the kernel's from
                                                ; the moment it is plugged in
MSW_PS2         EQU     01h                     ; ms_haswheel: the PS/2 mouse
MSW_USB         EQU     02h                     ; has a wheel, a USB one has,
MSW_TEST        EQU     04h                     ; or a test turned one
                                                ; (IOS_MSINJECT)
MSTOK_BOX       EQU     10000h                  ; an owner token: a DOS box's
                                                ; program is this plus its PSP
                                                ; segment, a native one its
                                                ; EXEC depth plus one

; WHICH PIECE OF THE KERNEL IS ASKING whether the disc moved.  One bit
; each, because the drive's answer is destroyed by the asking and two
; listeners now need it.
CDL_VOL         EQU     01h                     ; the volume layer, asking
                                                ; from vol_select
CDL_CDX         EQU     02h                     ; the MSCD001 device, asking
                                                ; for the MSCDEX "has the
                                                ; media changed" call

;---------------------------------------------------------------------
; The three ports the V86 monitor takes away from the guest.  Two of
; them are the 8042 keyboard controller, whose "output port" carries
; the A20 line on bit 1 along with the CPU reset line on bit 0, and
; the third is the PS/2 system control port, which carries the same
; two signals in the same order and was invented to make the 8042
; route unnecessary.  Every A20 routine ever written uses one or both.
;---------------------------------------------------------------------
PORT_KBDATA     EQU     60h                     ; 8042 data
PORT_KBCMD      EQU     64h                     ; 8042 command / status
PORT_SYSCTL     EQU     92h                     ; PS/2 system control port A

KBC_RDOUT       EQU     0D0h                    ; read output port
KBC_WROUT       EQU     0D1h                    ; write output port
KBC_A20OFF      EQU     0DDh                    ; and the two shortcuts some
KBC_A20ON       EQU     0DFh                    ; chipsets answer directly

; The 8042 commands a DOS box may NOT have, and the two whose data
; byte has to be followed to know whose the next write to port 60h is.
; See vio_o64: the keyboard belongs to the kernel and the rest of the
; controller does not, so the line is drawn command by command.
KBC_WRCMD       EQU     060h                    ; write the command byte -
                                                ; one more byte to 60h follows
KBC_WRAUX       EQU     0D4h                    ; write to the AUXILIARY
                                                ; device: likewise, and that
                                                ; byte is the mouse's
KBC_KBDOFF      EQU     0ADh                    ; disable the keyboard...
KBC_KBDON       EQU     0AEh                    ; ...and enable it again
KBC_PULSE       EQU     0F0h                    ; F0h-FFh pulse the output
                                                ; lines, and FEh is the one
                                                ; that resets the CPU
KBS_OBF         EQU     001h                    ; status: a byte is waiting
KBS_IBF         EQU     002h                    ; ...the controller is busy
KBS_AUXB        EQU     020h                    ; ...and it came from the mouse
KBCB_KBDINT     EQU     001h                    ; command byte: IRQ 1 enabled
KBCB_AUXINT     EQU     002h                    ; ...IRQ 12 enabled
KBCB_KBDOFF     EQU     010h                    ; ...and the keyboard disabled
KBCB_AUXOFF     EQU     020h                    ; ...the mouse's clock stopped

; The auxiliary device's side of the controller, which is the kernel's
; too once it drives a PS/2 mouse - see vio_o64.
KBC_RDCMD       EQU     020h                    ; read the command byte
KBC_AUXOFF      EQU     0A7h                    ; disable the aux interface
KBC_AUXON       EQU     0A8h                    ; ...and enable it
KBC_AUXTEST     EQU     0A9h                    ; test it: 00h is working
KBC_WRAUXOB     EQU     0D3h                    ; put a byte in the output
                                                ; buffer AS IF the mouse sent
                                                ; it

;---------------------------------------------------------------------
; 8259A PIC.  Remapped away from the CPU exception range.
;---------------------------------------------------------------------
PIC1_CMD        EQU     20h
PIC1_DATA       EQU     21h
PIC2_CMD        EQU     0A0h
PIC2_DATA       EQU     0A1h
; Keep hardware IRQs clear of both the CPU exceptions (00h-1Fh) AND the
; DOS software interrupts (20h-2Fh) - an IRQ base of 20h would put the
; keyboard IRQ on vector 21h, right where the DOS API gate goes.
IRQ_BASE        EQU     50h                     ; IRQ0..7  -> INT 50h..57h
IRQ_BASE2       EQU     58h                     ; IRQ8..15 -> INT 58h..5Fh

;---------------------------------------------------------------------
; 8254 timer.  Channel 0 is IRQ 0.  A DOS box may reprogram it - a game
; that wants its own INT 08h seventy times a second does - and the two
; ports it does that through are watched (IO\VTIMER.INC), so that the
; kernel's clock at 40:6C goes on counting at 18.2 Hz whatever the
; interrupt rate is.
;---------------------------------------------------------------------
PIT_CH0         EQU     40h                     ; channel 0's count
PIT_CTRL        EQU     43h                     ; the control word
PIT_FULL        EQU     10000h                  ; the BIOS's divisor: 18.2 Hz

; A DPMI client's interrupt flag, when a POPF put it back unseen
; (pm3_ifwatch, IO\VM86.INC).
PM3_OFFMAX      EQU     2 * PIT_FULL            ; off this long: on again
PM3_OFFLONG     EQU     18 * PIT_FULL           ; ...whatever the stack says
PM3_SITES       EQU     16                      ; CLIs a POPF is known to undo

;---------------------------------------------------------------------
; Console
;
; SCR_COLS and SCR_ROWS are the DEFAULTS, not the truth: the console
; takes its geometry from the BIOS data area at boot and again whenever
; it is asked to draw, so a guest that sets 40 columns or 50 lines is
; followed rather than scribbled over.  They are what the driver falls
; back to when the BDA holds something impossible.
;---------------------------------------------------------------------
VGA_TEXT        EQU     000B8000h               ; colour text page 0
VGA_MONO        EQU     000B0000h               ; ...and the MDA's
SCR_COLS        EQU     80
SCR_ROWS        EQU     25
SCR_MAXCOLS     EQU     132                     ; sanity bounds on the BDA
SCR_MAXROWS     EQU     60
SCR_ATTR        EQU     07h                     ; light grey on black
CRTC_IDX        EQU     3D4h
CRTC_DAT        EQU     3D5h

;---------------------------------------------------------------------
; Floppy controller.  The kernel does not drive the FDC - the BIOS
; does - but it must be able to turn the MOTOR off, because the code
; that normally does that is the BIOS timer tick and PM-DOS owns the
; timer.  DOR_OFF is the idle value: controller out of reset, DMA and
; IRQ enabled, drive 0 selected, all four motor bits clear.
;---------------------------------------------------------------------
FDC_DOR         EQU     3F2h                    ; digital output register
FDC_DOR_OFF     EQU     0Ch
TICKS_PER_DAY   EQU     001800B0h               ; 18.2 Hz x 24 hours

;---------------------------------------------------------------------
; BIOS data area.  The console used to keep its cursor to itself, which
; was fine while the kernel was the only thing writing to the screen -
; and stopped being fine the moment a DOS box could call INT 10h, since
; that goes to the real BIOS, which moves the cursor HERE.  These are
; the fields both halves have to agree about.
;---------------------------------------------------------------------
; The three below are maintained by the BIOS's own INT 8, which in
; PM-DOS NEVER RUNS: the kernel owns IRQ 0 in protected mode and the
; real-mode handler is only reached during an excursion.  Everything
; the BIOS timer tick was responsible for is therefore ours, and
; irq_timer does it - see EXCEPT.INC.
BDA_BASE        EQU     00000400h
BDA_MOTORST     EQU     BDA_BASE + 3Fh          ; db - floppy motors running
BDA_MOTORCNT    EQU     BDA_BASE + 40h          ; db - ticks until motor off
BDA_COM1        EQU     BDA_BASE + 00h          ; 4 dw - COM1-COM4 base ports
BDA_LPT1        EQU     BDA_BASE + 08h          ; dw - LPT1 base port, 0 if none
BDA_EBDA        EQU     BDA_BASE + 0Eh          ; dw - the extended BIOS data
                                                ; area's segment
BDA_EQUIP       EQU     BDA_BASE + 10h          ; dw - equipment word
BDA_DSKSTAT     EQU     BDA_BASE + 41h          ; db - last INT 13h status
BDA_TICKS       EQU     BDA_BASE + 6Ch          ; dd - 18.2 Hz since midnight
BDA_TICKROLL    EQU     BDA_BASE + 70h          ; db - and its 24-hour flag
BDA_BREAK       EQU     BDA_BASE + 71h          ; db - bit 7: Ctrl-Break has
                                                ; been pressed.  Set by the
                                                ; keyboard, cleared by nobody
                                                ; but a program that asks
BDA_WARMBOOT    EQU     BDA_BASE + 72h          ; dw - 1234h makes the next
                                                ; start a warm one: the BIOS
                                                ; skips its memory test
BDA_RTCWAIT     EQU     BDA_BASE + 0A0h         ; db - bit 0: the BIOS is
                                                ; timing a wait with the
                                                ; clock's interrupt (INT 15h
                                                ; AH=83h or 86h)
BDA_VMODE       EQU     BDA_BASE + 49h          ; db - current video mode
BDA_VCOLS       EQU     BDA_BASE + 4Ah          ; dw - columns on screen
BDA_VPGSZ       EQU     BDA_BASE + 4Ch          ; dw - bytes per video page
BDA_VPGOFF      EQU     BDA_BASE + 4Eh          ; dw - offset of the live page
BDA_CURPOS      EQU     BDA_BASE + 50h          ; 8 words - col,row per page
BDA_CURSHAPE    EQU     BDA_BASE + 60h          ; dw - end,start scan lines
BDA_VPAGE       EQU     BDA_BASE + 62h          ; db - the displayed page
BDA_HDCOUNT     EQU     BDA_BASE + 75h          ; db - hard disks the BIOS found
BDA_LPTTIME     EQU     BDA_BASE + 78h          ; 3 db - LPT1-3's time-outs, in
                                                ; the BIOS's own loop counts
BDA_VROWS       EQU     BDA_BASE + 84h          ; db - rows on screen, LESS ONE
BDA_POINTS      EQU     BDA_BASE + 85h          ; dw - scan lines per character
BDA_VINFO       EQU     BDA_BASE + 87h          ; db - bit 7: the last mode set
                                                ; kept video memory

; THE KEYBOARD BUFFER, and it belongs to the machine for the same
; reason the tick count does.  Owning IRQ 1 means the BIOS's own
; keyboard interrupt never runs, so everything that handler was
; responsible for stops happening - and a 16-bit program asking INT 16h
; for a key is asking the BIOS to look at exactly these bytes.  See
; kb_put.
;
; The two pointers are OFFSETS FROM SEGMENT 40h, not addresses, which
; is why they hold 1Eh and not 41Eh: that is the form every program
; that reads them expects, and the form the ROM writes.  Head is where
; the next key is taken FROM and tail is where the next one is put, so
; equal means empty - the opposite way round from the ring this driver
; used to keep, which is a good enough reason to have deleted that one.
BDA_MEMSIZE     EQU     BDA_BASE + 13h          ; dw - KB of conventional
                                                ; memory, which is NOT always
                                                ; 640: a BIOS with an extended
                                                ; data area takes the top of it
                                                ; and says so here.  lm_init
BDA_KBFLAG      EQU     BDA_BASE + 17h          ; db - shift state
BDA_KBFLAG2     EQU     BDA_BASE + 18h          ; db - ...and the rest of it
BDA_KBHEAD      EQU     BDA_BASE + 1Ah          ; dw - next key to read
BDA_KBTAIL      EQU     BDA_BASE + 1Ch          ; dw - next free slot
BDA_KBBUF       EQU     BDA_BASE + 1Eh          ; 16 words of (ASCII, scan)
BDA_KBSTART     EQU     BDA_BASE + 80h          ; dw - where the ring begins
BDA_KBEND       EQU     BDA_BASE + 82h          ; dw - and one past its end
KB_RINGLO       EQU     1Eh                     ; the two values those hold
KB_RINGHI       EQU     3Eh

; Where a 16-bit program's keyboard handler is found: the slot for
; vector 9 in the real-mode IVT at 0:0, which is a linear address and
; not a segment:offset because the kernel is flat.  Both halves of the
; IRQ 1 story read it - the driver to ask whether a DOS box has hooked
; it, the monitor to find the handler to deliver into.
IVT_INT09       EQU     9 * 4

; The bits of BDA_KBFLAG a program reads.  The low four are keys held
; down, and the driver writes them from its own state.  The three locks
; are different: the byte is where they are KEPT - the driver reads
; them from it like anybody else, a program may write them, and the
; keyboard's lights are made to say what they say (kb_tick in
; IO\KEYBD.INC).  Insert, bit 7, is nobody's.
BDAK_RSHIFT     EQU     01h
BDAK_LSHIFT     EQU     02h
BDAK_CTRL       EQU     04h
BDAK_ALT        EQU     08h
BDAK_SCROLL     EQU     10h
BDAK_NUM        EQU     20h
BDAK_CAPS       EQU     40h
BDAK_LOCKS      EQU     BDAK_SCROLL OR BDAK_NUM OR BDAK_CAPS

; ...and the BIOS's note of what the lights are showing: Scroll, Num
; and Caps in bits 0 to 2, the order the keyboard takes them in.  A
; ROM's INT 16h compares it with the locks above and sends the keyboard
; a command of its own when they differ, so it is kept true.
BDA_KBLED       EQU     BDA_BASE + 97h          ; db
BDAL_LEDS       EQU     07h

;---------------------------------------------------------------------
; INT 13h.  Status codes are the BIOS's own, in AH, and the ones below
; are the only ones this kernel ever raises.
;---------------------------------------------------------------------
D13_OK          EQU     00h
D13_BADCMD      EQU     01h                     ; invalid function
D13_BADSEC      EQU     04h                     ; sector not found
D13_BADBUF      EQU     09h                     ; the classic "data boundary
                                                ; error" - here, a buffer
                                                ; outside the DOS box
D13_WRPROT      EQU     03h                     ; write protected
D13_BADDRV      EQU     0Ch                     ; unsupported track/drive
D13_GENERAL     EQU     20h                     ; controller failure
D13_NOTREADY    EQU     0AAh                    ; drive not ready

; AH=15h - what kind of drive DL is
D13_T_NONE      EQU     00h
D13_T_FLOPPY    EQU     01h                     ; no change-line support
D13_T_CHGLINE   EQU     02h                     ; floppy with a change line
D13_T_FIXED     EQU     03h                     ; and a hard disk

; AH=41h-48h - the EDD extensions.  A disk address packet at DS:SI.
DAP_SIZE        EQU     00h                     ; db - packet length, 10h/18h
DAP_COUNT       EQU     02h                     ; dw - sectors to move
DAP_BUF         EQU     04h                     ; dd - far ptr, the buffer
DAP_LBA         EQU     08h                     ; dq - the starting sector
DAP_LEN         EQU     10h

EDD_MAGIC       EQU     55AAh                   ; BX going in ...
EDD_REPLY       EQU     0AA55h                  ; ... and coming back
EDD_VER11       EQU     21h                     ; EDD 1.1
EDD_CAP_EXT     EQU     0001h                   ; extended disk access

; AH=48h - the drive parameter block the caller supplies at DS:SI
DP_SIZE         EQU     00h                     ; dw - buffer length in
DP_FLAGS        EQU     02h                     ; dw - information flags
DP_CYLS         EQU     04h                     ; dd - cylinders
DP_HEADS        EQU     08h                     ; dd - heads
DP_SPT          EQU     0Ch                     ; dd - sectors per track
DP_TOTAL        EQU     10h                     ; dq - total sectors
DP_BPS          EQU     18h                     ; dw - bytes per sector
DP_MINLEN       EQU     1Ah                     ; the v1.x block, all of it

;---------------------------------------------------------------------
; INT 21h error codes (subset of the real DOS list)
;---------------------------------------------------------------------
ERR_FUNC        EQU     1                       ; invalid function
ERR_NOFILE      EQU     2                       ; file not found
ERR_NOPATH      EQU     3                       ; path not found
ERR_NOMORE      EQU     12h                     ; no more files (4Eh/4Fh)
ERR_NOHANDLES   EQU     4                       ; too many open files
ERR_ACCESS      EQU     5                       ; access denied
ERR_BADHANDLE   EQU     6                       ; invalid handle
ERR_NOMEM       EQU     8                       ; insufficient memory
ERR_BADBLOCK    EQU     9                       ; memory block address invalid
ERR_BADDATA     EQU     13                      ; invalid data (7304h)
ERR_BADMCB      EQU     7                       ; memory control block destroyed
ERR_EXEFMT      EQU     11                      ; invalid executable format
ERR_BADDRIVE    EQU     15                      ; invalid drive
ERR_BADFUNC     EQU     16h                     ; unknown command
ERR_CURDIR      EQU     10h                     ; the current directory (3Ah)
ERR_NOTSAME     EQU     11h                     ; not same device (56h)
ERR_EXISTS      EQU     80                      ; file already exists
ERR_FAIL24      EQU     83                      ; 59h's code after INT 24h
                                                ; was answered Fail
ERR_CANTMAKE    EQU     82                      ; 59h's code for a directory
                                                ; with no room for the entry
                                                ; (the call answers 5)
ERR_BADACCESS   EQU     12                      ; invalid access code (3Dh)
ERR_WRPROT      EQU     19                      ; write protect: INT 24h's
                                                ; code 0, and 59h's code for
                                                ; any question is INT 24h's
                                                ; plus this (crit_raise)
ERR_NOTRDY      EQU     21                      ; not ready - a redirector's
                                                ; answer for a listing that
                                                ; broke off, which the kernel
                                                ; makes the critical error
                                                ; (NETFS.INC, net_crit)
ERR_NOTDOS      EQU     26                      ; not a DOS disk
ERR_NETBUSY     EQU     54                      ; network busy - a redirector's
                                                ; answer for a server that is
                                                ; gone; 59h's code, behind the
                                                ; call's own (err_narrow)
ERR_NOTSUP      EQU     50                      ; request not supported - DOS's
                                                ; "network request not supported",
                                                ; and F1h AL=0Fh's answer for a
                                                ; file on a volume with no
                                                ; clusters to map and no
                                                ; redirector to read through:
                                                ; a CD, exFAT, an image, a
                                                ; driver's unit
ERR_NOTALL      EQU     41h                     ; 6602h: the page is DOS's, but
                                                ; a device has not got it -
                                                ; NLSFUNC's answer, measured
                                                ; under MS-DOS 6.22 (fn66)
ERR_DISKFULL    EQU     70h                     ; (PM-DOS: no free clusters)
ERR_SHARING     EQU     20h                     ; sharing violation (SHARE)
ERR_LOCKVIOL    EQU     21h                     ; lock violation
ERR_SHAREBUF    EQU     24h                     ; sharing buffer exceeded:
                                                ; SHARE= has no lock left
ERR_WRFAULT     EQU     1Dh                     ; write fault: F1h AL=1Bh, when
                                                ; the cache would not all write
                                                ; and the machine was left up
ERR_NOACPI      EQU     71h                     ; (PM-DOS: F1h AL=1Eh) no ACPI
ERR_NOSOFTOFF   EQU     72h                     ; ACPI, but no soft-off state
ERR_STAYEDON    EQU     73h                     ; told to switch off, and still
                                                ; running
ERR_NOVBE       EQU     74h                     ; (PM-DOS: F1h AL=1Fh) the video
                                                ; BIOS has no VBE
ERR_VBEFAIL     EQU     75h                     ; it has, and refused what was
                                                ; asked: a mode it has not got,
                                                ; or not with a linear frame
                                                ; buffer
ERR_GENERAL     EQU     1Fh                     ; general failure - what DOS
                                                ; has always called a disk that
                                                ; would not read or write, and
                                                ; the only honest answer to a
                                                ; raw sector call that failed:
                                                ; the block layer reports a
                                                ; BIOS status, and a BIOS
                                                ; status is not a DOS error

; 59h's locus in an error table (err_xlat, INT21.INC; rd_errtab in
; RMDEV3.INC) for a code that is at the call's locus and not its own:
; 1, 2 once the call has walked a path on a disk, and so on, as
; err_classify (INT21.INC) says.
; DOS4SRC dos\ms_table.asm writes such a row 0FFh, which in these
; tables is a critical error's device.
LOC_CALL        EQU     0FEh

; err_onnet (INT21.INC) says where last_err came from, for the locus
; err_classify gives it: 0 the code's row, 1 a share (2; a sharing
; violation 3), 2 an FCB call or a 4401h on a share (3), and ERRAT_CALL
; the call's locus as it stands, as for a LOC_CALL row - the 2 a close
; leaves when the file's directory entry is gone (sc_body).
ERRAT_CALL      EQU     3

;---------------------------------------------------------------------
; INT 24h - the critical-error interface, shared by the kernel that
; raises one and the handler that answers it.
;
; AH carries the flags below, AL the failing drive (0 = A:), DI the
; error code, and ESI the device header - DOS passed BP:SI; EBP is left
; zero.  The handler answers in AL with one of the CERR_* values.
;
; ESI FOR A NATIVE PROGRAM'S HANDLER is an offset in its own slot: the
; kernel copies the header (DEVH_LEN bytes: the attribute word at
; DEVH_ATTR, bit 15 set for a character device; the eight-character
; name at DEVH_NAME) onto the handler's stack just above its IRETD
; frame, so ESI = ESP + 12 at entry and the copy lasts until the IRETD
; (RING3.INC, rt_here).  The kernel's own flat address of the header
; would be one the program cannot read.  A disk's header is the block
; stand-in: attributes 0, the number of drives where a name would be.
;---------------------------------------------------------------------
CE_WRITE        EQU     01h             ; clear = read, set = write
CE_AREA_FAT     EQU     02h             ; bits 2-1: 0 DOS, 1 FAT,
CE_AREA_DIR     EQU     04h             ;   2 root directory, 3 data
CE_AREA_DATA    EQU     06h
CE_AREA         EQU     06h             ; the mask over both bits
CE_FAIL_OK      EQU     08h             ; the handler may answer fail
CE_RETRY_OK     EQU     10h             ; ...retry
CE_IGNORE_OK    EQU     20h             ; ...ignore
CE_CHARDEV      EQU     80h             ; a character device, not a disk

CERR_IGNORE     EQU     0
CERR_RETRY      EQU     1
CERR_ABORT      EQU     2
CERR_FAIL       EQU     3

; Error codes as the handler sees them in DI.
CERR_WRPROT     EQU     00h             ; write protect violation
CERR_UNIT       EQU     01h             ; unknown unit
CERR_NOTREADY   EQU     02h             ; drive not ready
CERR_CMD        EQU     03h             ; unknown command
CERR_DATA       EQU     04h             ; data error (CRC)
CERR_LENGTH     EQU     05h             ; bad request structure length
CERR_SEEK       EQU     06h             ; seek error
CERR_MEDIA      EQU     07h             ; unknown media type
CERR_SECTOR     EQU     08h             ; sector not found
CERR_PAPER      EQU     09h             ; printer out of paper
CERR_WRFAULT    EQU     0Ah             ; write fault
CERR_RDFAULT    EQU     0Bh             ; read fault
CERR_GENERAL    EQU     0Ch             ; general failure
CERR_SHARING    EQU     0Dh             ; sharing violation (DOS 3+)
CERR_LOCK       EQU     0Eh             ; lock violation
CERR_MAXCODE    EQU     0Eh

;---------------------------------------------------------------------
; The open mode byte, as 3Dh and 6Ch take it: bits 0-2 the access,
; bits 4-6 the sharing mode, bit 7 no-inherit.  SHARE.INC judges the
; sharing bits; the rest of the kernel reads only the access.
;---------------------------------------------------------------------
OM_ACCESS       EQU     07h
OM_READ         EQU     00h
OM_WRITE        EQU     01h
OM_RDWR         EQU     02h
OM_SHARE        EQU     70h
OM_COMPAT       EQU     00h             ; compatibility mode
OM_DENYRW       EQU     10h
OM_DENYWR       EQU     20h
OM_DENYRD       EQU     30h
OM_DENYNONE     EQU     40h
OM_NETFCB       EQU     70h             ; a network FCB, which is compat
OM_NOINHERIT    EQU     80h

SHARE_MAXLK     EQU     1024            ; locks the table holds (SHARE.INC)
SHARE_DFLTLK    EQU     20              ; SHARE.EXE's /L: default, and the
                                        ; kernel's with no SHARE= line

;---------------------------------------------------------------------
; 21h/7303h - extended free space.  The caller passes EDX -> a path
; naming the drive, EDI -> a record of this shape and ECX = its size.
;
; It exists because 36h answers in 16-bit registers and therefore
; saturates at 65535 clusters, which had a 40MB volume reporting 32MB
; and is why FORMAT works its own numbers out.  Every field here is
; 32 bits.  With no compression anywhere in PM-DOS the "physical" and
; "allocation unit" fields repeat the cluster ones, which is what a
; system that compresses nothing is supposed to say.
;
; THE LAYOUT IS DOS 7.1'S, size word first.  Up to v0.69 the record
; began with the version word and every field sat two bytes early, so
; a program written for Windows 95 read the sector size as its cluster
; count.  A program that has to tell the two apart can: the first word
; is now 2Ch, where it used to be 0.
;---------------------------------------------------------------------
F73_RETSIZE     EQU     00h             ; dw - bytes returned, 2Ch
F73_LEVEL       EQU     02h             ; dw - structure version, 0
F73_SPC         EQU     04h             ; dd - sectors per cluster
F73_BPS         EQU     08h             ; dd - bytes per sector
F73_FREECL      EQU     0Ch             ; dd - available clusters
F73_TOTCL       EQU     10h             ; dd - total clusters
F73_FREESEC     EQU     14h             ; dd - available physical sectors
F73_TOTSEC      EQU     18h             ; dd - total physical sectors
F73_FREEAU      EQU     1Ch             ; dd - available allocation units
F73_TOTAU       EQU     20h             ; dd - total allocation units
F73_SIZE        EQU     2Ch             ; ...and eight reserved bytes

;---------------------------------------------------------------------
; 21h/7302h - the EXTENDED DRIVE PARAMETER BLOCK, exactly as DOS 7.1
; lays it out, into the caller's buffer.  DL names the drive (0 = the
; default, 1 = A:), EDI is the buffer and ECX its size, which must be
; at least F72_SIZE (3Fh) - a short one is refused with error 18h, "bad
; request length", and nothing is written.
;
; IT IS DOS 7.1'S LAYOUT AND NOT A PM-DOS ONE, as of v0.60.  The first
; version here named its drive with a PATH, as 7303h does, and returned
; a block of its own design with every count a dword - a better block,
; and one no program written for Windows 95 could read.  CHKDSK and
; LABEL, the first two such programs, had to be taught PM-DOS's
; dialect; they now speak DOS's, as their DOS/32A builds always did.
;
; The DOS 4 DPB is the first 33 bytes and its word fields are still
; filled in, because on FAT12 and FAT16 they hold every value; FAT32's
; answers are in the dword fields from 21h on, and the WORD sectors-
; per-FAT at 0Fh is ZERO on a FAT32 volume, which is how a reader tells
; the two apart.  Every number is in the volume's own LOGICAL sectors.
;
; This call COPIES a description into the caller's own memory, so
; there is nothing to follow and nothing that outlives it.  The two
; pointer fields - the driver and the next DPB - say FFFF:FFFF.  A DOS
; box's list of lists has a chain of the first 21h bytes of the same
; block now (GDPB_, vdm_dpbfresh), which 1Fh and 32h point into.
;---------------------------------------------------------------------
EDPB_DRIVE      EQU     00h             ; db - 0 = A:
EDPB_UNIT       EQU     01h             ; db - unit within its driver
EDPB_BPS        EQU     02h             ; dw - bytes per sector
EDPB_SPCM1      EQU     04h             ; db - sectors per cluster, less one
EDPB_SHIFT      EQU     05h             ; db - and the same as a shift
EDPB_RSVD       EQU     06h             ; dw - reserved sectors
EDPB_NFATS      EQU     08h             ; db - FAT copies
EDPB_ROOTENT    EQU     09h             ; dw - root entries (0 on FAT32)
EDPB_DATA16     EQU     0Bh             ; dw - first data sector
EDPB_MAXCL16    EQU     0Dh             ; dw - highest cluster number
EDPB_SPF16      EQU     0Fh             ; dw - sectors per FAT; 0 = FAT32
EDPB_ROOT16     EQU     11h             ; dw - first root directory sector
EDPB_DRIVER     EQU     13h             ; dd - the block driver's header
EDPB_MEDIA      EQU     17h             ; db - media descriptor
EDPB_ACCESS     EQU     18h             ; db - 0 once the drive has been read
EDPB_NEXT       EQU     19h             ; dd - the next DPB, or no such thing
EDPB_HINT16     EQU     1Dh             ; dw - where to start looking
EDPB_FREE16     EQU     1Fh             ; dw - free clusters, FFFFh = unknown
EDPB_FREEHI     EQU     21h             ; dw - ...and the high word of it
EDPB_EXTFLAGS   EQU     23h             ; dw - FAT32 mirroring and active FAT
EDPB_FSINFO     EQU     25h             ; dw - FSInfo sector, FFFFh = none
EDPB_BKBOOT     EQU     27h             ; dw - backup boot sector, FFFFh = none
EDPB_DATA       EQU     29h             ; dd - first data sector
EDPB_MAXCLUS    EQU     2Dh             ; dd - highest cluster number
EDPB_SPF        EQU     31h             ; dd - sectors per FAT
EDPB_ROOTCLUS   EQU     35h             ; dd - FAT32 root cluster
EDPB_HINT       EQU     39h             ; dd - where to start looking
EDPB_LEN        EQU     3Dh

; ...and the word in front of it, which DOS fills with the size of what
; follows.  The whole buffer is F72_SIZE.
F72_LEN         EQU     00h             ; dw - EDPB_LEN
F72_DPB         EQU     02h
F72_SIZE        EQU     F72_DPB + EDPB_LEN      ; 3Fh
ERR_BADLEN      EQU     18h             ; "bad request structure length"

;---------------------------------------------------------------------
; 21h/440Dh CX=0860h - GET DEVICE PARAMETERS: MS-DOS 3.2's block with
; DOS 4's BPB in it, DS:DX -> DVP_LEN bytes.  See f44_genblk.
;---------------------------------------------------------------------
DVP_SPECIAL     EQU     00h             ; db - bit 0: the medium in the
                                        ; drive now, not the drive's own
DVP_TYPE        EQU     01h             ; db - DVT_*
DVP_ATTR        EQU     02h             ; dw - DVA_*
DVP_CYLS        EQU     04h             ; dw - the drive's cylinders
DVP_MEDIATYPE   EQU     06h             ; db - 0: the drive's own density
DVP_BPS         EQU     07h             ; dw - and the BPB from here on
DVP_SPC         EQU     09h             ; db
DVP_RSVD        EQU     0Ah             ; dw
DVP_NFATS       EQU     0Ch             ; db
DVP_ROOT        EQU     0Dh             ; dw
DVP_TOTSEC16    EQU     0Fh             ; dw - 0 when it takes 32 bits
DVP_MEDIA       EQU     11h             ; db
DVP_SPF         EQU     12h             ; dw - 0 on FAT32
DVP_SPT         EQU     14h             ; dw
DVP_HEADS       EQU     16h             ; dw
DVP_HIDDEN      EQU     18h             ; dd
DVP_TOTSEC32    EQU     1Ch             ; dd
DVP_LEN         EQU     26h             ; and six reserved bytes end it
DVP_BPBLEN      EQU     DVP_HIDDEN + 8 - DVP_BPS        ; 19h, BPS to TOTSEC32

DVT_360         EQU     0               ; DVP_TYPE: what DOS calls the drive
DVT_1200        EQU     1
DVT_720         EQU     2
DVT_FIXED       EQU     5
DVT_OTHER       EQU     7               ; a 1.44M drive, to DOS 3.3's list
DVT_2880        EQU     9
DVA_FIXED       EQU     0001h           ; DVP_ATTR: not removable

;---------------------------------------------------------------------
; 21h/7304h - SET DPB TO USE FOR FORMATTING, which DOS 7.1 gives a
; formatter so that it can tell the kernel what it has just done to a
; volume.  DL = drive (1 = A:), EDI -> this record, ECX = its size.
;
; THE LAYOUT IS FROM MEMORY OF THE WIN95 OSR2 FAT32 API DOCUMENT, not
; from a source: nothing on this machine carries it.  Seven dwords,
; the third saying which of five things is asked.  PM-DOS reads every
; volume's shape from its BPB at mount and cannot be told a different
; one, so the answers are: allocation hints are taken, "rebuild from
; the BPB" and "the medium changed" both REMOUNT (which is precisely
; re-reading the BPB), and the two get/set pairs answer the get half
; and accept a set only when it asks for what is already there.
;---------------------------------------------------------------------
SDP_SIZE        EQU     00h             ; dd - size of the record
SDP_LEVEL       EQU     04h             ; dd - structure level, 0
SDP_FUNC        EQU     08h             ; dd - what is asked, SDPF_*
SDP_VAL1        EQU     0Ch             ; dd - its arguments...
SDP_VAL2        EQU     10h             ; dd
SDP_VAL3        EQU     14h             ; dd
SDP_VAL4        EQU     18h             ; dd
SDP_LEN         EQU     1Ch

SDPF_ALLOCINFO  EQU     1               ; VAL1 free clusters, VAL2 next-free
                                        ; hint; FFFFFFFFh = leave it
SDPF_FROMBPB    EQU     2               ; re-read the BPB: a remount
SDPF_MEDIACHG   EQU     3               ; forget the volume: a remount
SDPF_ACTFAT     EQU     4               ; VAL1 new ExtFlags or FFFFFFFFh to
                                        ; ask; VAL2 <- the old ExtFlags
SDPF_ROOTCLUS   EQU     5               ; VAL1 new root cluster or FFFFFFFFh;
                                        ; VAL2 <- the old one

;---------------------------------------------------------------------
; 21h/7305h - extended absolute disk read and write, the FAT32 form of
; INT 25h and 26h.  The packet is DOS's DISKIO structure.
;
; THE TRANSFER ADDRESS IS THE ONE FIELD THAT CANNOT BE UNIVERSAL, and
; it is the reason this call has to know what kind of program made it.
; Every other pointer in the DOS API arrives in a register, and the
; VDM's bridge flattens those on the way in; this one is INSIDE a
; structure, where no bridge can reach it.  So a 16-bit guest's packet
; carries a real-mode segment and offset - which is the only thing it
; can carry - and a native program's carries a flat address, the same
; deviation INT 25h and 26h already make with EBX and for the same
; reason.  See f7305 for how the two are told apart.
;---------------------------------------------------------------------
DSKIO_START     EQU     00h             ; dd - first sector of the volume
DSKIO_COUNT     EQU     04h             ; dw - how many
DSKIO_BUF       EQU     06h             ; dd - far ptr, or flat address
DSKIO_LEN       EQU     0Ah

DSKIO_WRITE     EQU     0001h           ; SI bit 0: this is a write
DSKIO_AREA      EQU     0006h           ; SI bits 2-1: what is being written

;---------------------------------------------------------------------
; The MBR partition table: four entries of sixteen bytes at 1BEh, and
; the same layout again inside every extended boot record.
;
; PE_START and PE_SECS are what anything should actually use.  The CHS
; fields are there because the table has always had them and because a
; 1983 disk fills them in; they cannot describe anything past 8GB and
; on a modern disk they are frozen at their maximum, so a driver that
; believes them is a driver that stops working at 504MB.
;---------------------------------------------------------------------
PE_BOOT         EQU     00h                     ; byte - 80h = active
PE_CHSBEG       EQU     01h                     ; 3 bytes - head, sec, cyl
PE_TYPE         EQU     04h                     ; byte - see PT_* below
PE_CHSEND       EQU     05h                     ; 3 bytes
PE_START        EQU     08h                     ; dd - LBA, relative to the
                                                ; disk for a primary and to
                                                ; the EXTENDED CONTAINER for
                                                ; a logical
PE_SECS         EQU     0Ch                     ; dd - length in sectors
PE_LEN          EQU     10h
PART_OFF        EQU     1BEh                    ; where the table starts
PART_MAX        EQU     4
MBR_SIG         EQU     0AA55h

;---------------------------------------------------------------------
; Partition types.  The ones DOS gave a drive letter to, the two that
; hold a chain of more partitions, and the "hidden" spellings that a
; multi-boot manager sets to make a volume disappear - which is a
; request, and is honoured by not assigning a letter.
;---------------------------------------------------------------------
PT_EMPTY        EQU     00h
PT_FAT12        EQU     01h
PT_FAT16S       EQU     04h                     ; FAT16, under 32MB
PT_EXTENDED     EQU     05h                     ; container, CHS
PT_FAT16B       EQU     06h                     ; FAT16, 32MB and over
PT_FAT32        EQU     0Bh
PT_FAT32L       EQU     0Ch                     ; ...addressed by LBA
PT_FAT16L       EQU     0Eh                     ; FAT16B addressed by LBA
PT_EXTENDEDL    EQU     0Fh                     ; container, LBA
PT_HID_FAT12    EQU     11h
PT_HID_FAT16S   EQU     14h
PT_HID_FAT16B   EQU     16h
PT_HID_FAT32    EQU     1Bh
PT_HID_FAT32L   EQU     1Ch
PT_HID_FAT16L   EQU     1Eh

; FAT32 IS NOT MADE BELOW 512MB.  FDISK, FORMAT and Setup give a smaller
; partition FAT16, or FAT12 when it is small, whatever its type byte or
; /FS: asks for.  A FAT32 volume of that size that something else made
; is read, checked and reformatted in place like any other.
FAT32_MINSECS   EQU     1048576                 ; sectors: 512MB

; 07h IS THREE FILESYSTEMS - HPFS, NTFS and exFAT all carry it - so the
; byte alone gives no letter: the volume's own first sector has to say
; "EXFAT   " at offset 3 as well.  0EEh is the protective entry in front
; of a GUID partition table, which names no volume at all.
PT_EXFAT        EQU     07h
PT_GPT          EQU     0EEh

;---------------------------------------------------------------------
; THE GUID PARTITION TABLE.  A disk that has one carries a protective
; MBR whose only entry is PT_GPT, so that a program which knows only
; the old table sees one partition it does not recognise and leaves
; the disk alone.  The real table is a header in sector 1 and an array
; of entries after it, and both are kept twice: the second copy is at
; the END of the disk, header in the last sector and the array in front
; of it.  Every LBA in either is 64 bits; this system addresses 32, so a
; partition past 2TB is one it does not see.  Each copy carries CRC-32s
; of itself and of its array, which is what says which copy to believe.
;---------------------------------------------------------------------
GH_SIG          EQU     00h                     ; 8 bytes - "EFI PART"
GH_REV          EQU     08h                     ; dd - 00010000h
GH_HSIZE        EQU     0Ch                     ; dd - 92, the header's length
GH_HCRC         EQU     10h                     ; dd - CRC-32 of the header,
                                                ; this field taken as zero
GH_MYLBA        EQU     18h                     ; dq - where this copy is
GH_ALTLBA       EQU     20h                     ; dq - where the other one is
GH_FIRST        EQU     28h                     ; dq - first usable sector
GH_LAST         EQU     30h                     ; dq - last usable sector
GH_GUID         EQU     38h                     ; 16 bytes - the disk's own
GH_ALBA         EQU     48h                     ; dq - where the array starts
GH_NENT         EQU     50h                     ; dd - entries in the array
GH_ESIZE        EQU     54h                     ; dd - bytes an entry, 128 << n
GH_ACRC         EQU     58h                     ; dd - CRC-32 of the array
GH_LEN          EQU     5Ch                     ; 92
GPT_SIG1        EQU     20494645h               ; "EFI "
GPT_SIG2        EQU     54524150h               ; "PART"
GPT_REV         EQU     00010000h

GE_TYPE         EQU     00h                     ; 16 bytes - what it is; all
                                                ; zero = an unused slot
GE_UNIQ         EQU     10h                     ; 16 bytes - which one it is
GE_START        EQU     20h                     ; dq - first sector
GE_END          EQU     28h                     ; dq - LAST sector, inclusive
GE_ATTR         EQU     30h                     ; dq - GEA_* below
GE_NAME         EQU     38h                     ; 36 UTF-16 characters
GE_LEN          EQU     80h

; ATTRIBUTES, as bits of the high dword (bit 60 of the 64 is bit 28
; here) for the ones a Basic Data partition gives meaning to, and of the
; low dword for the one every partition can carry
GEA_LEGACY      EQU     00000004h               ; low: BIOS-bootable - the
                                                ; GPT's "active"
GEA_READONLY    EQU     10000000h               ; high: bit 60
GEA_HIDDEN      EQU     40000000h               ; high: bit 62
GEA_NOLETTER    EQU     80000000h               ; high: bit 63

; The four dwords of the types this system cares about, in the byte
; order they have on the disk (the first three fields little-endian)
GPT_BDP0        EQU     0EBD0A0A2h              ; EBD0A0A2-B9E5-4433-87C0-
GPT_BDP1        EQU     4433B9E5h               ; 68B6B72699C7: Basic Data,
GPT_BDP2        EQU     0B668C087h              ; which is what FAT and exFAT
GPT_BDP3        EQU     0C79926B7h              ; volumes are on a GPT disk
GPT_ESP0        EQU     0C12A7328h              ; C12A7328-F81F-11D2-BA4B-
GPT_ESP1        EQU     11D2F81Fh               ; 00A0C93EC93B: the EFI system
GPT_ESP2        EQU     0A0004BBAh              ; partition - FAT, and given
GPT_ESP3        EQU     3BC93EC9h               ; no letter, as Windows gives none
GPT_MAXENT      EQU     1024                    ; more slots than this, and the
                                                ; table is not believed

;---------------------------------------------------------------------
; exFAT, AS IT IS ON THE DISK.  The boot sector carries no BPB at all -
; bytes 0Bh to 3Fh are zero, which is what keeps a DOS that knows only
; FAT from believing it - and its own fields start at 40h.  Every size
; in it is a power of two given as a shift, every length in sectors of
; the volume's own size, every cluster number 32 bits.  The boot sector
; and the eleven after it are a region with a checksum in its twelfth,
; and the region is there twice.
;---------------------------------------------------------------------
XFB_NAME        EQU     03h                     ; 8 bytes - "EXFAT   "
XFB_PARTOFF     EQU     40h                     ; dq - where the volume starts
                                                ; on its disk
XFB_VOLLEN      EQU     48h                     ; dq - sectors in the volume
XFB_FATOFF      EQU     50h                     ; dd - the FAT, from the start
XFB_FATLEN      EQU     54h                     ; dd - ...and its sectors
XFB_HEAP        EQU     58h                     ; dd - where cluster 2 is
XFB_NCLUS       EQU     5Ch                     ; dd - clusters in the heap
XFB_ROOT        EQU     60h                     ; dd - the root's first cluster
XFB_SERIAL      EQU     64h                     ; dd
XFB_REV         EQU     68h                     ; dw - 0100h
XFB_FLAGS       EQU     6Ah                     ; dw - XFBF_*, and outside
                                                ; the checksum, so it can change
XFB_BPSSH       EQU     6Ch                     ; db - log2 bytes a sector
XFB_SPCSH       EQU     6Dh                     ; db - log2 sectors a cluster
XFB_NFATS       EQU     6Eh                     ; db - 1, or 2 for TexFAT
XFB_DRIVE       EQU     6Fh                     ; db - 80h
XFB_PCT         EQU     70h                     ; db - percent in use, FFh =
                                                ; unknown; outside the checksum
XFBF_ACTIVEFAT  EQU     0001h                   ; TexFAT: the second FAT is live
XFBF_DIRTY      EQU     0002h                   ; VolumeDirty
XFB_REGION      EQU     12                      ; sectors in a boot region

; A DIRECTORY ENTRY IS 32 BYTES AND A FILE IS A SET OF THEM: a file
; entry, then a stream extension that says where the data is and how
; long, then one name entry for every fifteen characters of the name.
; The first byte is the type, and its top bit says the entry is in
; use - which is what a delete clears.
XFT_END         EQU     00h                     ; the end of the directory
XFT_INUSE       EQU     80h
XFT_BITMAP      EQU     81h
XFT_UPCASE      EQU     82h
XFT_LABEL       EQU     83h
XFT_FILE        EQU     85h
XFT_GUID        EQU     0A0h
XFT_STREAM      EQU     0C0h
XFT_NAME        EQU     0C1h
XFT_SECONDARY   EQU     40h                     ; the category bit
XFT_BENIGN      EQU     20h                     ; the importance bit

XFE_SECCNT      EQU     01h                     ; db - file: entries after it
XFE_SETSUM      EQU     02h                     ; dw - file: the set's checksum
XFE_ATTR        EQU     04h                     ; dw - file: FAT's bits, low byte
XFE_CRT         EQU     08h                     ; dd - file: created, as FAT's
                                                ; time and date in one dword
XFE_MOD         EQU     0Ch                     ; dd - file: last written
XFE_ACC         EQU     10h                     ; dd - file: last read
XFE_CRT10       EQU     14h                     ; db - file: tens of ms, 0-199
XFE_MOD10       EQU     15h
XFE_CRTUTC      EQU     16h                     ; db - file: the time zone,
XFE_MODUTC      EQU     17h                     ; bit 7 = it is given
XFE_ACCUTC      EQU     18h
XFE_SFLAGS      EQU     01h                     ; db - stream: XFS_*
XFE_NLEN        EQU     03h                     ; db - stream: name's characters
XFE_HASH        EQU     04h                     ; dw - stream: the name's hash
XFE_VDL         EQU     08h                     ; dq - stream: ValidDataLength
XFE_FIRST       EQU     14h                     ; dd - stream, bitmap, up-case:
                                                ; the first cluster
XFE_DLEN        EQU     18h                     ; dq - ...and the length
XFE_CHARS       EQU     02h                     ; name: 15 UTF-16 characters;
                                                ; label: 11
XFE_LCOUNT      EQU     01h                     ; db - label: its characters
XFE_UPSUM       EQU     04h                     ; dd - up-case: its checksum
XFS_ALLOC       EQU     01h                     ; AllocationPossible
XFS_NOFAT       EQU     02h                     ; NoFatChain: the clusters are
                                                ; one run and the FAT says
                                                ; nothing about them
XF_EOC          EQU     0FFFFFFFFh              ; a FAT entry: the chain ends
XF_BAD          EQU     0FFFFFFF7h              ; ...or the cluster is bad
XF_NAMEMAX      EQU     255                     ; characters a name may have

;---------------------------------------------------------------------
; BPB field offsets, counted from the start of the boot sector.
;
; The first three (JMP, OEM name) are not data but they are how you
; tell a boot sector from a random sector: DOS itself checked for a
; jump instruction before it believed anything else in here.
;
; DOS 2.0 stopped at BPB_MEDIA+2.  DOS 3.0 added SECPERTRK/NUMHEADS
; and a 16-bit HIDDSEC.  DOS 3.31 widened HIDDSEC to 32 bits and added
; TOTSEC32, which is where FAT16B partitions over 32MB came from.
; FAT32 replaced everything from SPF16 onwards.  All four layouts are
; still on disks in the world.
;---------------------------------------------------------------------
BPB_JMP         EQU     00h                     ; EBh xx 90h, or E9h xx xx
BPB_OEM         EQU     03h                     ; 8 bytes
BPB_BPS         EQU     0Bh                     ; dw - bytes per sector
BPB_SPC         EQU     0Dh                     ; db - sectors per cluster
BPB_RSVD        EQU     0Eh                     ; dw - reserved sectors
BPB_NFATS       EQU     10h                     ; db
BPB_ROOTENT     EQU     11h                     ; dw - 0 on FAT32
BPB_TOTSEC16    EQU     13h                     ; dw - 0 if it needs 32 bits
BPB_MEDIA       EQU     15h                     ; db - and it must match FAT[0]
BPB_SPF16       EQU     16h                     ; dw - 0 on FAT32
BPB_SECPERTRK   EQU     18h                     ; dw - DOS 3.0 and later
BPB_NUMHEADS    EQU     1Ah                     ; dw
BPB_HIDDSEC     EQU     1Ch                     ; dd - DOS 3.31 and later
BPB_TOTSEC32    EQU     20h                     ; dd
BPB_SPF32       EQU     24h                     ; dd - FAT32 only
BPB_EXTFLAGS    EQU     28h                     ; dw - FAT32 only
BPB_FSVER       EQU     2Ah                     ; dw
BPB_ROOTCLUS    EQU     2Ch                     ; dd
BPB_FSINFO      EQU     30h                     ; dw
BPB_BKBOOT      EQU     32h                     ; dw

; FAT32 BPB_EXTFLAGS.  Bit 7 clear means every FAT is a mirror of the
; others and a write goes to all of them; set means only ONE is live
; and the low nibble says which.  Writing all of them in that state
; corrupts the copies the volume was told to leave alone.
EXTF_NOMIRROR   EQU     0080h
EXTF_ACTIVE     EQU     000Fh

; Media descriptor bytes.  The one in the BPB has to match FAT[0]'s low
; byte, which is the oldest integrity check in the system and the only
; one a DOS 1.x disk has - those have no BPB at all, and the media byte
; is the entire description of the format.
MEDIA_F8        EQU     0F8h                    ; fixed disk
MEDIA_F0        EQU     0F0h                    ; 1.44M / 2.88M 3.5"
MEDIA_F9        EQU     0F9h                    ; 720K 3.5", 1.2M 5.25"
MEDIA_FC        EQU     0FCh                    ; 180K 5.25", 9 sec 1 side
MEDIA_FD        EQU     0FDh                    ; 360K 5.25", 9 sec 2 side
MEDIA_FE        EQU     0FEh                    ; 160K 5.25", 8 sec 1 side
MEDIA_FF        EQU     0FFh                    ; 320K 5.25", 8 sec 2 side

;---------------------------------------------------------------------
; One drive letter.  A LETTER IS A VOLUME, NOT A DISK - which sounds
; obvious and was not how this kernel worked until 0.26: logical drive
; 2 meant BIOS drive 80h and the first partition on it, so a second
; partition was unreachable and an extended one was invisible.
;---------------------------------------------------------------------
DRV_BIOS        EQU     00h                     ; db - BIOS drive number
DRV_TYPE        EQU     01h                     ; db - PT_*, 0 = whole medium
DRV_FLAGS       EQU     02h                     ; db - DRVF_*
DRV_PIDX        EQU     03h                     ; db - which primary slot it
                                                ; came from, FFh if logical
DRV_START       EQU     04h                     ; dd - absolute first LBA
DRV_SECS        EQU     08h                     ; dd - length, 0 = ask the BPB
DRV_LEN         EQU     0Ch

DRVF_PRESENT    EQU     01h                     ; the slot names something
DRVF_FLOPPY     EQU     02h                     ; removable: re-mount on access
DRVF_CDROM      EQU     08h                     ; an ATAPI unit reached through
                                                ; IOS_CDREAD, holding ISO9660.
                                                ; DRV_BIOS then names the ATAPI
                                                ; unit, not a BIOS drive
DRVF_DRIVER     EQU     04h                     ; served by a loaded block driver
                                        ; rather than by the block layer -
                                        ; DRV_BIOS then names a dl_units row
                                        ; rather than a BIOS drive.  See
                                        ; DL_UNIT_BASE
DRVF_IMAGE      EQU     10h                     ; the volume's sectors live
                                        ; inside a FILE on another volume.
                                        ; DRV_BIOS then names a mount in
                                        ; IMAGE.INC - IMG_UNIT_BASE upwards
                                        ; - and DRV_START is where the
                                        ; volume begins INSIDE the file,
                                        ; which is how a partitioned image
                                        ; costs no new machinery at all.
                                        ; The filesystem inside may be FAT
                                        ; or may be ISO9660/UDF; img_isiso
                                        ; is what fat_mount asks
DRVF_DIRTY      EQU     20h                     ; the volume's clean-shutdown
                                        ; bit says NOT clean on the disk,
                                        ; as far as the kernel knows: it
                                        ; wrote that, or found it so.  See
                                        ; VOLFLAG.INC
DRVF_HOLD       EQU     40h                     ; ...and it was found that way
                                        ; at a mount, so it stays that way
                                        ; until a CHKDSK says the volume
                                        ; is sound (21h/F1h AL=1Dh)
DRVF_USB        EQU     80h                     ; a USB disk's letter.  DRV_BIOS
                                        ; is the block layer's number for
                                        ; the unit, USB_DRV0 up, and the
                                        ; letter is there whether or not a
                                        ; disk is plugged in - like A:.
                                        ; DRV_START and DRV_SECS are worked
                                        ; out from the disk that IS there
                                        ; each time one arrives (usb_locate,
                                        ; FAT.INC), so a stick with a
                                        ; partition table and one formatted
                                        ; as a single volume both mount

;---------------------------------------------------------------------
; PSEUDO BIOS DRIVE NUMBERS - every range in use, in one place, which
; is the only way a scheme like this stays honest.  A number no BIOS
; ever issues flows through fat_mount, the volume table and the block
; layer untouched, and exactly one comparison sends the transfer
; somewhere that is not a disk controller.
;
;   00h..01h   floppies
;   80h..87h   hard disks                   MAX_PHYS
;   88h..8Bh   USB disk units               USB_DRV0, USB_MAXUNITS
;   C0h..C7h   mounted image files          IMG_UNIT_BASE  (IMAGE.INC)
;   E0h..EFh   loaded block driver units    DL_UNIT_BASE   (DEVLOAD.INC)
;   F0h..F7h   ATAPI units                  CC_CDBASE      (CACHE.INC)
;
; The image range is here rather than in IMAGE.INC because three files
; assembled BEFORE it test a drive number against it, and wasm cannot
; use an equate it has not read yet.
;---------------------------------------------------------------------
IMG_MAX         EQU     8               ; images mounted at once
IMG_UNIT_BASE   EQU     0C0h
IMG_UNIT_TOP    EQU     IMG_UNIT_BASE + IMG_MAX

; A NETWORK DRIVE is not a disk at all: it has no BIOS number and never
; reaches the block layer.  NET USE (21h/F1h AL=27h) marks its drv_tbl
; row with this in DRV_TYPE - a byte no partition type and no floppy,
; CD, image, driver or USB row ever carries - and fat_mount reads it to
; set vol_fs = FS_NET and let the file branches route the letter to the
; NDTF_REDIR driver.  DRV_BIOS then holds the letter's own index, which
; is the share index the redirector keeps its session under.
NET_DRV_TYPE    EQU     0FEh

; What a mount is, as 21h/F1h AL=11h reports it.  Here rather than in
; IMAGE.INC because MOUNT.EXE reads them and MOUNT.EXE is a program:
; a flag a caller is shown is part of the API, not an internal.
IMF_USED        EQU     01h             ; the slot names something
IMF_RO          EQU     02h             ; /R, or an optical filesystem
IMF_ISO         EQU     04h             ; 2048-byte blocks inside, read by
                                        ; ISO9660.INC rather than by FAT.INC
IMF_MEM         EQU     08h             ; held in memory (F1h AL=2Bh), not
                                        ; mapped onto the file's clusters
IMF_CHANGED     EQU     10h             ; reported only: a memory image has
                                        ; been written since it was loaded
IMF_NET         EQU     20h             ; a file on a network drive, read and
                                        ; written where it is, through the
                                        ; redirector

; A MEMORY IMAGE IS A DISKETTE.  F1h AL=2Bh copies a whole image into a
; block of the kernel's, for a file whose clusters cannot be mapped and
; that is not on a network drive - one on a CD or an exFAT volume, or one
; MOUNT had to unpack - and a 2.88M diskette is the most it takes
; (Charlie, 2026-11-25).
IMG_MEM_MAX     EQU     2949120         ; 5,760 sectors

; F1h AL=2Bh's functions, in bits 16-23 of EAX
IMEM_LOAD       EQU     0               ; ESI/ECX the bytes, EDX the file
IMEM_COPY       EQU     1               ; the image back out, to EDI

; F1h AL=2Fh's functions, in bits 16-23 of EAX: the clipboard
; (CLIP.INC).  BX is the format in all of them.
CLF_ASK         EQU     0               ; -> EAX bytes held, EDX changes
CLF_PUT         EQU     1               ; ESI/ECX the bytes to hold
CLF_GET         EQU     2               ; EDI/ECX the room -> EAX copied,
                                        ; EDX held
CLF_EMPTY       EQU     3               ; nothing held any more
CLF_SET         EQU     4               ; as CLF_PUT, and the other formats go
CLIP_TEXT       EQU     1               ; the format everybody reads: text
                                        ; in the code page, CR LF, no zero

;---------------------------------------------------------------------
; One PHYSICAL DISK, which is the other half of the sentence above: a
; letter is a volume, and this is the thing volumes live ON.  Nothing
; else in the kernel needs the distinction - drv_tbl carries a BIOS
; drive number and that is enough to read a sector - but FDISK does,
; because a program that edits a partition table is asking about the
; DISK, and there is deliberately no drive letter for that answer.
;
; DSK_SPT/DSK_HEADS/DSK_CYLS are the BIOS's CHS description, which is
; what the partition table's own CHS fields have to be rebuilt from
; and what the 1024-cylinder boot ceiling is measured in.  DSK_TOTAL
; is the TRUE capacity, and the two disagree on any disk the CHS
; fields cannot express - that disagreement is the whole reason both
; are reported rather than one.
;---------------------------------------------------------------------
DSK_BIOS        EQU     00h                     ; db - 80h, 81h, ...
DSK_FLAGS       EQU     01h                     ; db - DSKF_*
DSK_SPT         EQU     02h                     ; dw - sectors per track
DSK_HEADS       EQU     04h                     ; dw - heads
DSK_CYLS        EQU     06h                     ; dw - cylinders, derived
DSK_TOTAL       EQU     08h                     ; dd - true capacity, sectors
DSK_CHS         EQU     0Ch                     ; dd - C*H*S: as far as CHS
                                                ; addressing can reach
DSK_LEN         EQU     10h

DSKF_PRESENT    EQU     01h                     ; the BIOS or the IDE driver
                                                ; answered for this drive
DSKF_REMOVABLE  EQU     02h                     ; a USB disk: it can be pulled
                                                ; out, and a partition table
                                                ; written on it is read again
                                                ; the next time a letter on it
                                                ; is used - no restart
DSKF_SOLID      EQU     04h                     ; the disk says it is solid
                                                ; state (ata_medium)
DSKF_SPINS      EQU     08h                     ; the disk gives a rotation
                                                ; rate.  Neither bit means it
                                                ; did not say: any disk from
                                                ; before ATA-7, and any disk
                                                ; only the BIOS drives
DSKF_MEMORY     EQU     10h                     ; not a disk: a RAM disk's unit.
                                                ; The call fails for one, and
                                                ; this is the only bit set

;---------------------------------------------------------------------
; THE DISK CACHE, as 21h/F1h AL=16h shows it to a program.  Bits 16-23
; of EAX say which of these is wanted:
;
;   CCF_STATUS   EDI -> CST_LEN bytes, the cache as it stands
;   CCF_COMMIT   everything owed goes to the disks now (the same
;                thing as AH=0Dh, named here so the set is complete)
;   CCF_RESET    ...and then every block is forgotten
;   CCF_DRIVE    DL = a drive letter (0 = A:), DH = a CCD_* request
;                -> AL = the CCM_* bits that letter actually gets.
;                CF and ERR_BADDRIVE if the letter names nothing the
;                cache keys on
;
; They are the INT 2Fh AX=4A10h calls a SMARTDRV-aware program makes
; from a DOS box, in registers a native program can reach - the 2Fh
; chain is the V86 monitor's and a ring 3 program has no INT 2Fh.
; CACHE.EXE is the caller.  The CCD_* values are SMARTDRV's own
; for its subfunction 3, so a program that knows one knows the other.
;---------------------------------------------------------------------
CCF_STATUS      EQU     0
CCF_COMMIT      EQU     1
CCF_RESET       EQU     2
CCF_DRIVE       EQU     3

CCD_GET         EQU     0                       ; ask, change nothing
CCD_RDON        EQU     1                       ; read caching on
CCD_RDOFF       EQU     2                       ; no caching at all
CCD_WRON        EQU     3                       ; write caching on
CCD_WROFF       EQU     4                       ; write caching off

CCM_READ        EQU     01h                     ; the answer: reads are cached
CCM_WRITE       EQU     02h                     ; ...and writes are held

CST_FLAGS       EQU     00h                     ; dd - CSTF_*
CST_ELSIZE      EQU     04h                     ; dd - bytes in one element
CST_NBLK        EQU     08h                     ; dd - elements there is room for
CST_USED        EQU     0Ch                     ; dd - ...of which hold sectors
CST_DIRTY       EQU     10h                     ; dd - ...of which owe a write
CST_SIZE        EQU     14h                     ; dd - payload bytes right now
CST_MIN         EQU     18h                     ; dd - the floor it will not
                                                ; shrink below
CST_MAX         EQU     1Ch                     ; dd - the ceiling it may grow to
CST_HITS        EQU     20h                     ; dq - reads answered from memory
CST_MISSES      EQU     28h                     ; dq - reads that went to a disk
CST_LEN         EQU     30h

CSTF_ON         EQU     01h                     ; there is a cache
CSTF_LAZY       EQU     02h                     ; writes to fixed disks are held
CSTF_ERROR      EQU     04h                     ; a write-back failed and the
                                                ; block is still owed

;---------------------------------------------------------------------
; ONE CD-ROM DRIVE, as 21h/F1h AL=17h describes it: DL = an ATAPI unit
; (0 = the first found, which is the unit number MSCD001 and INT 2Fh
; AH=15h count in), EDI -> CDU_LEN bytes, and ECX = how many units
; there are, valid even when DL names none (CF, ERR_BADDRIVE).  The
; DRIVE and not the disc: it answers with the tray open.  CDEX.EXE is
; the caller; the letter comes from the volume table (AL=6), where a
; DRVF_CDROM entry's DRV_BIOS is this unit number.
;---------------------------------------------------------------------
CDU_UNIT        EQU     00h                     ; db - the unit asked about
CDU_DEV         EQU     01h                     ; db - its ATA device index:
                                                ; channel * 2 + 1 for a slave.
                                                ; SCSI: the adapter number.
                                                ; AHCI: the port number
CDU_FLAGS       EQU     02h                     ; db - ATDF_*, as AL=0Ah has them.
                                                ; SCSI: the adapter's SHK_*.
                                                ; AHCI: the port's AHPF_*
CDU_MODE        EQU     03h                     ; db - the transfer mode in force.
                                                ; SCSI: the adapter's own ID.
                                                ; AHCI: 0
CDU_BASE        EQU     04h                     ; dw - the channel's base port.
                                                ; SCSI: the adapter's, or 0.
                                                ; AHCI: 0
CDU_KIND        EQU     06h                     ; db - CDK_*: how it is reached
CDU_TARGET      EQU     07h                     ; db - SCSI: the target ID in
                                                ; bits 0-3, the LUN in 4-6
CDU_MODEL       EQU     08h                     ; ATA_MODEL_LEN bytes, space
                                                ; padded: what IDENTIFY said.
                                                ; SCSI: INQUIRY's vendor,
                                                ; product and revision
CDU_LEN         EQU     CDU_MODEL + ATA_MODEL_LEN

CDK_ATAPI       EQU     0                       ; an IDE channel (zero, so a
                                                ; record from before SCSI
                                                ; reads as what it was)
CDK_SCSI        EQU     1                       ; a SCSI host adapter
CDK_AHCI        EQU     2                       ; a SATA port on an AHCI adapter

;---------------------------------------------------------------------
; THE SCSI BUSES, as 21h/F1h AL=1Ch shows them: bits 16-23 of EAX = an
; SCF_* function, DL = which, EDI -> the record.  ECX = how many there
; are, valid on CF (ERR_BADDRIVE) as well.  The records are PMIO's own
; (HBA_*, SDV_*), copied out; a device of any type is listed, not just
; the CD-ROMs, because a disk on the bus is part of the answer to "why
; is my drive not there".
;---------------------------------------------------------------------
SCF_ADAPTER     EQU     0                       ; EDI -> HBA_LEN bytes
SCF_DEVICE      EQU     1                       ; EDI -> SDV_LEN bytes

;---------------------------------------------------------------------
; DELETE PROTECTION - UNDELETE=ON|OFF in CONFIG.SYS, DOS\RECYCLE.INC in
; the kernel, UNDELETE.EXE to get files back.
;
; A protected delete does not free the file's clusters.  It MOVES the
; directory entry into X:\RECYCLED (hidden and system, made on the
; first delete a volume sees) under a name of its own, and writes a
; record into X:\RECYCLED\UNDELETE.DAT saying where the file was and
; what it was called.  Getting it back is a rename; nothing is copied
; either way.
;
; UNDELETE.DAT is an array of UDR_LEN-byte records.  Record 0 is the
; header; the rest are files, used or free, in no particular order -
; UDR_SEQ is the order they were deleted in.
;
; The kept files may hold UNDEL_PCT percent of the space that would be
; free if there were none: the oldest go for good to make room, and a
; file bigger than the whole allowance is not kept at all.  So are
; *.TMP and *.$$$ (the shells' pipe files are %PIPEn.$$$), anything
; deleted from inside \RECYCLED, and anything on a CD.
;
;   21h/F1h AL=18h   -> EAX = UNDF_* bits, ECX = UNDEL_PCT
;   21h/F1h AL=19h   EDX -> a path: delete it and do NOT keep it.  For
;                    the programs that delete what they have just
;                    copied somewhere else (MOVE, XCOPY's half-written
;                    file), where keeping a copy only wastes the space
;---------------------------------------------------------------------
UNDF_ON         EQU     01h                     ; UNDELETE=ON

        INCLUDE UNDELDAT.INC            ; UNDEL_PCT, and UNDELETE.DAT's
                                        ; layout (UDH_, UDR_), which
                                        ; UNDELETE.386 reads too

;---------------------------------------------------------------------
; EXTENDED MEMORY FOR A NATIVE PROGRAM - 21h/F1h AL=1Ah, the function
; in bits 16-23 of EAX.  A native program's segment is its slot and
; nothing else, 512K of it, which is less than one diskette: DISKCOPY
; and DISKCOMP hold a whole disk to do it in one pass.  So a program
; may own blocks of the arena it cannot address, and have the kernel
; copy in and out of them - XMS's function 0Bh, which is what a DOS
; box gets for the same reason, and the blocks are XMS handles: one
; table, one pool, and MEM counts them.  4Ch frees what a program
; left, as it does its 48h blocks.  Native programs only; a DOS box
; has XMS itself and a DPMI client has 0501h.
;
;   XMF_ALLOC   ECX = bytes -> EDX = a handle.  CF: AX = ERR_NOMEM
;               (ECX = the most there is in one piece) or ERR_NOHANDLES
;   XMF_FREE    EDX = the handle
;   XMF_GET     EDX = handle, EBX = offset in the block, ECX = bytes,
;               EDI -> where in the program they go
;   XMF_PUT     the same, ESI -> where in the program they come from
;   XMF_AVAIL   -> ECX = the most there is in one piece
;
; A range that runs past either end - the block's or the slot's - is
; refused with ERR_ACCESS and nothing moves.
;---------------------------------------------------------------------
XMF_ALLOC       EQU     0
XMF_FREE        EQU     1
XMF_GET         EQU     2
XMF_PUT         EQU     3
XMF_AVAIL       EQU     4

;---------------------------------------------------------------------
; THE CLEAN-SHUTDOWN FLAG - one bit in FAT entry 1, where Windows 95
; keeps it, so that each system reads the other's.  Set means clean.
; FAT12 has no room for it, so a diskette never has one.  VOLFLAG.INC
; has the rules; the short form is that the bit goes off before the
; first write after a commit and back on at the first commit with no
; written file still open on the drive.
;
;   21h/F1h AL=1Dh, DL = drive (0 = default, 1 = A:), the function in
;   bits 16-23 of EAX:
;     VLF_QUERY     -> EAX = VLS_* bits
;     VLF_CHECKED   a CHKDSK has found the volume sound or repaired
;                   it: the bit may go back on.  -> EAX = VLS_* bits
;
; AUTOCHECK=ON|ASK|OFF in CONFIG.SYS: what happens at boot to a drive
; found with the bit off.  ON runs CHKDSK X: /F before the shell, ASK
; asks first, OFF says so and leaves it.  A safe-mode start turns ON
; into ASK.
;---------------------------------------------------------------------
FAT16_CLEAN     EQU     8000h                   ; in FAT[1], bit 15
FAT32_CLEAN     EQU     08000000h               ; in FAT[1], bit 27

VLF_QUERY       EQU     0
VLF_CHECKED     EQU     1

VLS_KEPT        EQU     01h                     ; the volume has the bit
VLS_DIRTY       EQU     02h                     ; and it is off now
VLS_HOLD        EQU     04h                     ; and was found off: only
                                                ; VLF_CHECKED turns it on

AUTOC_OFF       EQU     0
AUTOC_ASK       EQU     1
AUTOC_ON        EQU     2

;---------------------------------------------------------------------
; VBE FOR A NATIVE PROGRAM - 21h/F1h AL=1Fh, the function in bits
; 16-23 of EAX.  A native program has no BIOS and its segment is its
; slot, so it can neither set a graphics mode nor reach the frame
; buffer of one.  The kernel does the first and hands out SEL_VBE for
; the second.  Native programs only: a DOS box has INT 10h itself and
; a DPMI client has 0300h and 0800h.  DOS\VBE.INC has the rest.
;
;   VBF_INFO     EDI -> 512 bytes: 4F00h's block, asked for as VBE 2.0.
;                Its far pointers come back as the program's own
;                pointers into this same buffer: the mode list copied
;                to VBI_RESERVED (at most VBE_MAXMODES), the four
;                strings to VBI_OEMDATA (VBE_STRLEN each).  -> EAX =
;                the VBE version, ECX = the modes in the list, EDX =
;                the version the BIOS itself gave.  The two differ on
;                a card whose BIOS is older than 2.0 and whose memory
;                the kernel found on the PCI bus (DOS\VCHIP.INC): the
;                block says 2.0 then, because linear modes can be had.
;                A BIOS with no VBE at all, on a card whose maker's own
;                256-color modes the kernel knows (DOS\VTABLE.INC), is
;                answered for as VBE 1.2, with those modes under
;                VESA's numbers, and EDX = 0.  The first VBE call of a
;                boot proves them there, which sets each and puts the
;                screen back as it was
;   VBF_MODE     CX = a mode, EDI -> 256 bytes: 4F01h's block for it.
;                A mode the BIOS has only banked says VMA_LFB, and
;                VMI_PHYS where, when the kernel can give it the
;                card's own memory as its frame buffer.  The first
;                such question of a boot proves that memory, which
;                sets the mode and puts the screen back as it was.
;                VMI_KERNEL is the kernel's own account of the mode,
;                the VMK_* bits, whatever the BIOS left there
;   VBF_SET      EBX = a mode as 4F02h takes it: VBM_LFB for the linear
;                frame buffer, which every VBE mode (100h and up) must
;                ask for here, and VBM_KEEP not to clear the screen.  A
;                VGA mode (below 100h) is set by INT 10h AH=00h and must
;                not ask.  -> EAX = SEL_VBE, ECX = the bytes it covers
;                (all of video memory, so a second page can be drawn
;                and shown with 4F07h), EDX = bytes per scan line.  A
;                VGA graphics mode gets the 64K window at A0000h (B8000h
;                and 32K for the CGA modes) and EDX = 0; a text mode
;                gets EAX = ECX = EDX = 0.  Load the selector after
;                every VBF_SET: a segment register keeps the old one.
;                A VBE mode set WITHOUT VBM_LFB is set as the BIOS has
;                it, with its window (DOS\VBANK.INC; VMK_BANKED says a
;                mode can be): -> EAX = 0, ECX = the bytes of one
;                screen, EDX = bytes per scan line, SEL_VBE is empty
;                and VBF_PUT is how the mode is drawn in
;   VBF_RESTORE  the screen back as it was before this program's first
;                VBF_SET, and SEL_VBE with it.  4Ch does the same for a
;                program that did not
;   VBF_PALETTE  BL = 00h to set (80h: during the retrace), 01h to read,
;                ECX = entries, EDX = the first, EDI -> 4 bytes each:
;                blue, green, red, 0, in the DAC's width.  4F09h, or the
;                DAC's ports when the BIOS has not got 4F09h
;   VBF_BIOS     bits 24-31 of EAX = 03h, 06h, 07h or 08h: that VBE
;                function, which takes and gives back numbers only, with
;                EBX, ECX and EDX as it has them and as it leaves them.
;                07h is the one that flips pages
;   VBF_CHIP     EDI -> VCI_LEN bytes: the card the kernel found on the
;                PCI bus, its memory, and what the proof of it said
;                (the VCI_* block below).  It sets no mode
;   VBF_PUT      ESI -> ECX runs (VBK_MAXRUNS at most) of VBR_LEN bytes
;                each: where in video memory, how many bytes, and where
;                they are in the program's memory.  Copied into the
;                mode VBF_SET set without VBM_LFB, through the BIOS's
;                window; every run is checked before any is drawn, and
;                must lie in one screen of the mode.  Many runs to a
;                call, because the window is moved by the BIOS
;
; CF and AX = ERR_NOVBE, ERR_VBEFAIL (the BIOS said no), ERR_BADDATA
; (a mode or a palette range that cannot be asked for), ERR_NOMEM (the
; frame buffer could not be mapped), ERR_ACCESS (a buffer outside the
; slot) or ERR_FUNC.
;---------------------------------------------------------------------
VBF_INFO        EQU     0
VBF_MODE        EQU     1
VBF_SET         EQU     2
VBF_RESTORE     EQU     3
VBF_PALETTE     EQU     4
VBF_BIOS        EQU     5
VBF_CHIP        EQU     6
VBF_PUT         EQU     7

VBM_MODE        EQU     07FFh                   ; the mode number in a 4F02h BX.
                                                ; VBE gives it nine bits and
                                                ; reserves 9 and 10, but a
                                                ; program sets what the BIOS
                                                ; lists, and DOSBox-X lists
                                                ; 200h to 213h
VBM_LFB         EQU     4000h
VBM_KEEP        EQU     8000h
VBE_NONE        EQU     0FFFFh                  ; no mode set through VBF_SET

; 4F00h's block
VBI_SIG         EQU     00h                     ; 'VESA' out, 'VBE2' in
VBI_VERSION     EQU     04h                     ; dw - 0200h is 2.0
VBI_OEMSTR      EQU     06h                     ; dd - far pointer
VBI_CAPS        EQU     0Ah                     ; dd
VBI_MODES       EQU     0Eh                     ; dd - far pointer, FFFFh ends
VBI_MEMORY      EQU     12h                     ; dw - in 64K
VBI_OEMREV      EQU     14h                     ; dw - VBE 2.0 from here on
VBI_VENDOR      EQU     16h                     ; dd - far pointer
VBI_PRODUCT     EQU     1Ah                     ; dd - far pointer
VBI_PRODREV     EQU     1Eh                     ; dd - far pointer
VBI_RESERVED    EQU     22h                     ; 222 bytes
VBI_OEMDATA     EQU     100h                    ; 256 bytes
VBI_LEN         EQU     200h
VBE_MAXMODES    EQU     (VBI_OEMDATA - VBI_RESERVED) / 2 - 1
VBE_STRLEN      EQU     (VBI_LEN - VBI_OEMDATA) / 4

; 4F01h's block
VMI_ATTR        EQU     00h                     ; dw - VMA_* bits
VMI_WINA        EQU     02h                     ; db - window A: bit 0 there,
                                                ; 1 readable, 2 writable
VMI_GRAN        EQU     04h                     ; dw - a window's steps, in K
VMI_WINSIZE     EQU     06h                     ; dw - a window's size, in K
VMI_WINASEG     EQU     08h                     ; dw - window A's segment
VMI_PITCH       EQU     10h                     ; dw - bytes per scan line
VMI_XRES        EQU     12h                     ; dw
VMI_YRES        EQU     14h                     ; dw
VMI_CELLW       EQU     16h                     ; db - a character's width
VMI_CELLH       EQU     17h                     ; db - ...and height
VMI_PLANES      EQU     18h                     ; db
VMI_BPP         EQU     19h                     ; db - bits per pixel
VMI_BANKS       EQU     1Ah                     ; db
VMI_MODEL       EQU     1Bh                     ; db - 4 packed, 6 direct
VMI_ONE         EQU     1Eh                     ; db - reserved: 1
VMI_PAGES       EQU     1Dh                     ; db - image pages, less one
VMI_PHYS        EQU     28h                     ; dd - the linear frame buffer
VMI_LINPITCH    EQU     32h                     ; dw - VBE 3.0: its scan line
VMI_KERNEL      EQU     0FCh                    ; dd - VMK_* bits: the kernel's,
                                                ; in the last of what the BIOS
                                                ; has reserved
VMI_LEN         EQU     100h

VMA_HW          EQU     0001h                   ; the hardware can show it
VMA_INFO        EQU     0002h                   ; the block says its size
VMA_COLOR       EQU     0008h
VMA_GRAPHICS    EQU     0010h
VMA_NOWIN       EQU     0040h                   ; VBE 2.0: it has no window
VMA_LFB         EQU     0080h                   ; ...through a linear buffer

VMK_BANKED      EQU     0001h                   ; VBF_SET sets it without
                                                ; VBM_LFB, and VBF_PUT draws
VMK_CHIP        EQU     0002h                   ; its linear frame buffer is
                                                ; the card's own memory
                                                ; (DOS\VCHIP.INC)

; One of VBF_PUT's runs
VBR_AT          EQU     00h                     ; dd - where in video memory
VBR_BYTES       EQU     04h                     ; dd - how many bytes
VBR_FROM        EQU     08h                     ; dd - the program's pointer
VBR_LEN         EQU     0Ch
VBK_MAXRUNS     EQU     64                      ; the runs in one call

; VBF_CHIP's block (DOS\VCHIP.INC)
VCI_STATE       EQU     00h                     ; dd - VCS_*
VCI_KIND        EQU     04h                     ; dd - VCK_*
VCI_PCI         EQU     08h                     ; dd - the card's PCI address
VCI_ID          EQU     0Ch                     ; dd - device:vendor
VCI_BASE        EQU     10h                     ; dd - its memory, and
VCI_SIZE        EQU     14h                     ; dd - how much is decoded
VCI_HOW         EQU     18h                     ; dd - VCA_*
VCI_WHY         EQU     1Ch                     ; dd - VCW_*
VCI_SEEN        EQU     20h                     ; 9 dd - what the proof read
                                                ; at its three places (the
                                                ; start of video memory, 64K
                                                ; in, the last four bytes):
                                                ; the memory as the BIOS left
                                                ; the chip, the same with its
                                                ; switch on, the window
                                                ; afterwards.  When VCI_WHY
                                                ; is VCW_NOWIN the first two
                                                ; are the mode's block at
                                                ; VMI_WINA and at VMI_WINASEG
                                                ; instead
VCI_SEENS       EQU     9
VCI_REG         EQU     44h                     ; db - the switch's register
                                                ; as found; +1 with it on
VCI_MODE        EQU     48h                     ; dd - the proof's mode
VCI_LEN         EQU     4Ch

VCS_UNKNOWN     EQU     0                       ; not looked for yet
VCS_NONE        EQU     1                       ; no PCI display card with
                                                ; memory that could be it
VCS_MAYBE       EQU     2                       ; found, not yet proved
VCS_GOOD        EQU     3                       ; proved: modes are offered
VCS_BAD         EQU     4                       ; failed: none are

VCK_PLAIN       EQU     0                       ; no switch known
VCK_TRIDENT     EQU     1                       ; CRTC 21h bit 5
VCK_CIRRUS      EQU     2                       ; sequencer 07h bits 4-7
VCK_S3          EQU     3                       ; CRTC 58h bit 4

VCA_ASIS        EQU     0                       ; reached as the BIOS left it
VCA_SWITCH      EQU     1                       ; ...with the chip's switch on

VCW_NONE        EQU     0
VCW_NOWIN       EQU     1                       ; the mode's window cannot be
                                                ; read and written, or 64K is
                                                ; no whole number of its steps
VCW_NOSET       EQU     2                       ; the BIOS refused the mode
VCW_NOBANK      EQU     3                       ; the window would not move,
                                                ; or kept nothing
VCW_NOMAP       EQU     4                       ; the memory cannot be mapped
VCW_DEAF        EQU     5                       ; it did not show what the
                                                ; window wrote
VCW_MUTE        EQU     6                       ; the window did not show
                                                ; what was written to it

;---------------------------------------------------------------------
; THE FIRST MEGABYTE FOR A NATIVE PROGRAM - 21h/F1h AL=20h, the
; function in bits 16-23 of EAX.  A native program's segment is its
; slot: the interrupt vectors, the BIOS data area, the memory a DOS
; box's drivers and resident programs sit in and the ROMs are all
; outside it.  A program that reports on the machine (PMD.EXE) has to
; read them, and this is how.  Nothing here writes for the program.
;
;   LMF_READ   EBX = an address, ECX = bytes (LMF_MAXREAD at most),
;              EDI -> where to put them.  All of it below 1MB
;   LMF_RAM    EBX = an address from A0000h to FFFFFh -> EAX = 1 if a
;              byte stored there is read back, 0 if not.  What was
;              there is put back, with interrupts off round the three
;              of them - the test MSD makes of the adapter area, which
;              reading alone cannot make
;
; CF and AX = ERR_BADDATA (an address or a length outside those),
; ERR_ACCESS (a buffer outside the slot) or ERR_FUNC.  Native programs
; only: a DOS box has the first megabyte itself.
;---------------------------------------------------------------------
LMF_READ        EQU     0
LMF_RAM         EQU     1
LMF_MAXREAD     EQU     00010000h
LMF_TOP         EQU     00100000h
LMF_RAMLO       EQU     000A0000h

;---------------------------------------------------------------------
; A BIOS CALL THAT ONLY ASKS - 21h/F1h AL=21h.  DL = the interrupt,
; ESI -> a BQ_LEN record: the registers the BIOS is given, and, when
; the call comes back, the ones it left.  A native program has no
; BIOS; the kernel calls it through the real-mode thunk, as it does
; for itself.
;
; ONLY WHAT IS IN bq_table (INT21.INC) IS CALLED: the functions that
; report - the video mode and adapter, the equipment and memory words,
; the configuration table, the game port, a printer's and a serial
; port's status.  Anything else is ERR_ACCESS, because INT 15h is
; also where a BIOS switches to protected mode and moves extended
; memory, and a program must not be able to ask for those from here.
;
; A pointer the BIOS answers with (ES:BX from 15h/C0h) is followed
; with LMF_READ.  No function that needs a buffer below 1MB is on the
; list; VBE's has its own call, AL=1Fh.
;---------------------------------------------------------------------
BQ_EAX          EQU     00h
BQ_EBX          EQU     04h
BQ_ECX          EQU     08h
BQ_EDX          EQU     0Ch
BQ_ESI          EQU     10h
BQ_EDI          EQU     14h
BQ_ES           EQU     18h                     ; dw - out only
BQ_DS           EQU     1Ah                     ; dw - out only
BQ_FLAGS        EQU     1Ch                     ; dd - out only: bit 0 is CF
BQ_LEN          EQU     20h

BQK_ANY         EQU     0                       ; a bq_table row: this AH
BQK_AL          EQU     1                       ; ...with this AL only
BQK_BL          EQU     2                       ; ...with this BL only
BQK_ANYAH       EQU     3                       ; the interrupt has no functions

;---------------------------------------------------------------------
; MODE'S PRINTERS AND SERIAL PORTS - 21h/F1h AL=28h, the function in
; bits 16-23 of EAX.  What MS-DOS's MODE left resident is the kernel's
; here: LPTn=COMm sends a printer's output to a serial port, and RETRY=
; says what happens when a printer or a serial port times out.  The
; kernel's PRN and AUX devices follow the table, and so does a DOS
; box's own INT 17h and INT 14h (vdm_i17, vdm_i14 in VDM.INC).
;
;   MDF_GET     -> EBX = LPT1-3's routes in bytes 0-2 (0, or the COM
;               port 1-4), ECX = LPT1-3's RETRY_* in bytes 0-2, EDX =
;               COM1-4's in bytes 0-3
;   MDF_ROUTE   BL = 0-2 for LPT1-3, BH = the COM port 1-4, or 0
;   MDF_RETRY   BL = 0-2 for LPT1-3 or 4-7 for COM1-4, BH = RETRY_*
;   MDF_LPTOUT  BL = 0-2, BH = a byte for that printer, as it is: no
;               route, no retry -> AL = the status INT 17h answered
;
; CF and AX = ERR_BADDATA for a number out of range.
;---------------------------------------------------------------------
MDF_GET         EQU     0
MDF_ROUTE       EQU     1
MDF_RETRY       EQU     2
MDF_LPTOUT      EQU     3

RETRY_NONE      EQU     0                       ; the BIOS's answer, as it is
RETRY_E         EQU     1                       ; a busy port says so: an error
RETRY_B         EQU     2                       ; ...says "busy"
RETRY_R         EQU     3                       ; ...says "ready"
RETRY_P         EQU     4                       ; output is tried until it goes

;---------------------------------------------------------------------
; A PROGRAM UNDER A DEBUGGER - 21h/F1h AL=29h, the function in bits
; 16-23 of EAX (DOS\DBGAPI.INC).  DEBUG.EXE loads a D32 program one
; level below itself and holds it there: the program has its slot, its
; PSP and its handles, and does not run until it is told to.
;
;   DBF_LOAD   EDX -> path, EBX -> 4Bh's parameter block (or 0), ESI ->
;              a DRX_LEN record for the registers it will start with
;   DBF_GO     ESI -> a DRX_LEN record: run with these registers until
;              the program stops or ends.  AX = DBF_ENDED (4Dh has the
;              code) or DBF_STOPPED (the record says where and why)
;   DBF_READ   EBX = an offset in its slot, ECX = bytes, EDI -> where to
;   DBF_WRITE  EBX = an offset in its slot, ECX = bytes, ESI -> from
;   DBF_KILL   end it, as 4Ch would, without running it again
;
; IT STOPS ON WHAT WOULD HAVE ENDED IT: a fault, INT 3 (a #GP with the
; vector's error code, 1Ah), a single step (exception 1), and Ctrl-Break
; while it runs, which sets TF in its frame so that it stops after the
; instruction it is at.  Only at the top of its own level: a handler
; the kernel called for it that faults ends it as before.
;
; CF and AX = ERR_ACCESS (nothing held, one held already, the shell
; asking, a buffer outside the caller's slot), ERR_EXEFMT (not a D32
; program), ERR_NOMEM (too deep), ERR_BADDATA (an offset outside the
; program's slot or its guard page, registers it could not run with).
; Native programs only.
;---------------------------------------------------------------------
DBF_LOAD        EQU     0
DBF_GO          EQU     1
DBF_READ        EQU     2
DBF_WRITE       EQU     3
DBF_KILL        EQU     4

DBF_ENDED       EQU     0                       ; DBF_GO's answers: 4Ch's AX=0
DBF_STOPPED     EQU     1

DBST_NONE       EQU     0               ; the kernel's dbx_state: nothing held
DBST_HELD       EQU     1               ; ...a program held, its debugger running
DBST_RUN        EQU     2               ; ...and the program running, for DBF_GO

DRX_EAX         EQU     00h
DRX_EBX         EQU     04h
DRX_ECX         EQU     08h
DRX_EDX         EQU     0Ch
DRX_ESI         EQU     10h
DRX_EDI         EQU     14h
DRX_EBP         EQU     18h
DRX_ESP         EQU     1Ch
DRX_EIP         EQU     20h
DRX_EFL         EQU     24h
DRX_CS          EQU     28h                     ; dw each, from here
DRX_DS          EQU     2Ah
DRX_ES          EQU     2Ch
DRX_SS          EQU     2Eh
DRX_FS          EQU     30h
DRX_GS          EQU     32h
DRX_VEC         EQU     34h                     ; dd - out: the exception
DRX_ERR         EQU     38h                     ; dd - out: its error code
DRX_ADDR        EQU     3Ch                     ; dd - out: 0Eh's address, as
                                                ;      an offset in the slot
DRX_DR6         EQU     40h                     ; dd - out: 01h's DR6
DRX_LIMIT       EQU     44h                     ; dd - out: the slot's size now
DRX_LEN         EQU     48h

DRX_NOVEC       EQU     0FFFFFFFFh              ; LOAD's: it has not run

;---------------------------------------------------------------------
; How many drive letters exist.  SHARED, and it has to be: COMMAND.COM
; had its own copy of this as a "cmp al,4" with the comment "A: B: C:
; D:", so raising the kernel's limit gave the shell four volumes it
; could reach through the API and would not parse on the command line
; - DIR E: listed E: and headed it with the label and free space of
; the default drive, which is a wrong answer that looks like a right
; one.  21h/0Eh reports how many there are; nothing should assume it.
;
; Z: SINCE 2026-11-01, AND LASTDRIVE= DECIDES, as in MS-DOS.  This is
; the most there can ever be, which is what a program parsing "X:"
; checks against; how many THIS machine has is LASTDRIVE= (lastdrive_n,
; INT21.INC), P: without the line, and a letter past it is refused as
; a drive with nothing behind it.  Charlie's 5x86 asked for NET USE S:
; and was told there was no such letter.
;
; WHAT A LETTER PAST P: COSTS is why it is not simply always there.
; The current directory array a DOS program reads is conventional
; memory, and sixteen entries are all the DOS data segment has room
; for; past that the array moves into a block of its own below 640K,
; 58h bytes a letter, set aside at boot when LASTDRIVE= asks for it
; (vdm_cdsgrow) - which is the price MS-DOS charges for the same line.
; The kernel's own per-letter state grows with it, in the arena above
; 1MB (vol_grow).  A machine without the line pays for neither.
;---------------------------------------------------------------------
LASTDRIVE       EQU     26              ; A: to Z:, the most there can be
LD_DEFAULT      EQU     16              ; ...and without LASTDRIVE=, A: to P:
GCDS_NLOW       EQU     16              ; current directories the DOS data
                                        ; segment holds at GCDS_OFF
GDPB_NLOW       EQU     16              ; ...and drive parameter blocks at
                                        ; GDPB_OFF.  Letters past these keep
                                        ; theirs where the array was, once
                                        ; it has moved (vdm_dpbaddr)
IF GCDS_OFF + GCDS_NLOW * GCDS_LEN GT GSFT2_OFF
        .ERR    <GCDS: the current directories run into block 2 of the file table>
ENDIF
IF GDPB_OFF + GDPB_NLOW * GDPB_LEN GT DOSDATA_SIZE
        .ERR    <GDPB: the drive parameter blocks do not fit in the DOS data segment>
ENDIF
IF (LASTDRIVE - GDPB_NLOW) * GDPB_LEN GT GCDS_NLOW * GCDS_LEN
        .ERR    <GDPB: the letters past GDPB_NLOW have no room where the current directories were>
ENDIF
IF LD_DEFAULT GT GCDS_NLOW
        .ERR    <LD_DEFAULT: more letters by default than the DOS data segment has current directories for>
ENDIF
                                        ;
                                        ; RAISED FROM 8 WHEN CD-ROMs GOT
                                        ; LETTERS.  Two disks with a handful of
                                        ; partitions between them already used
                                        ; A: to H: exactly, so there was no
                                        ; letter left for a CD and drv_addcds
                                        ; silently placed nothing - which is
                                        ; the correct behaviour for a full
                                        ; table and a useless one for a machine
                                        ; with a drive in it.
                                        ;
                                        ; What it costs: drv_tbl grows by
                                        ; 8 * DRV_LEN, the parked volume states
                                        ; are arena-allocated so they cost
                                        ; nothing in the image, and RMDOS grows
                                        ; by 8 * (VOL_LEN + CDS_LEN) - 944
                                        ; bytes of a 64K HMA, which is the only
                                        ; one of the three with a hard ceiling.

;---------------------------------------------------------------------
; WHICH FILESYSTEM A MOUNTED VOLUME IS.  Lives in vol_state, so it
; swaps with the volume, and is the discriminator every path that used
; to assume FAT now branches on.  FAT and ISO are read by the kernel
; itself; NET is a letter whose files live on an SMB server, reached
; through the NDTF_REDIR driver - it has no FAT, no cluster chain and
; no disk, so the file branches intercept it above fat_search and the
; cluster layer never sees it.
;---------------------------------------------------------------------
FS_FAT          EQU     0
FS_ISO          EQU     1
FS_NET          EQU     2
FS_EXFAT        EQU     3               ; read in FAT32's shape, DOS\EXFAT.INC

; 21h/F1h AL=1 answers a FAT volume's width, 12, 16 or 32, and 0 for
; ISO9660 or UDF.  exFAT is none of those - its FAT is 32 bits wide and
; its allocation is not in it - and a program that took it for FAT32
; would read a boot sector with no BPB in it as if it had one.
F1T_EXFAT       EQU     0EFh

; A CD-ROM logical block.  HERE rather than in ISO9660.INC because
; FAT.INC needs it and is included first, and an EQU cannot be used
; before it is defined - unlike a label, which can.
ISO_BLKSIZE     EQU     2048

;---------------------------------------------------------------------
; FAT directory attribute bits (also the CX values for 21h/4Eh)
;---------------------------------------------------------------------
ATTR_READONLY   EQU     01h
ATTR_HIDDEN     EQU     02h
ATTR_SYSTEM     EQU     04h
ATTR_VOLUME     EQU     08h
ATTR_DIR        EQU     10h
ATTR_ARCHIVE    EQU     20h
ATTR_LFN        EQU     0Fh             ; RO+HID+SYS+VOL = an LFN fragment

; Long file names (VFAT).  An LFN rides in 32-byte directory entries
; of attribute 0Fh placed directly before the 8.3 entry it names.
LFN_MAX         EQU     260             ; ASCIIZ long name, NUL included
FIND_MAX        EQU     32              ; concurrent 71h find handles - out
                                        ; of the arena, not the image, and
                                        ; swept by owner at 4Ch: see find_init
; Internal flag OR'd into [srch_attr] by 4Eh/4Fh only: apply the DOS
; rule that hidden and system files stay out of a directory search
; unless asked for.  Lookups by name (open, exec, path walking) leave
; it clear and see everything.
SRCH_FILTER     EQU     80h

;---------------------------------------------------------------------
; File handle table
;
; FILES= COUNTS AS MS-DOS 6.22 COUNTS IT (2026-12-20).  6.22's table
; has FILES= entries, and three of them are AUX, CON and PRN, opened
; once and shared: handles 0, 1 and 2 all name the one CON entry.
; Here the standard handles are three slots (a native program's handle
; IS its slot), so a DOS program, which gets AUX and PRN as well, held
; five where 6.22 holds three, and opened two files fewer: 58 at
; FILES=64 where 6.22 opens 60.  So the table is STD_EXTRA slots longer
; than FILES= says and sft_new hands them out (LOC5.TXT item 7).  What
; a guest is shown (GSFT) and what RMDOS is given is FILES= itself.
;
; AND FCB_TOP SLOTS PAST THOSE, for the files FCBs open (2026-12-24).
; MS-DOS 6.22 opens an FCB's file in a table of its own (FCBS=), so an
; FCB takes no handle; here the FCB table is the slots past FILES= and
; its STD_EXTRA (FCB.INC, fcb_tabroom).  With FILES=64 or no FILES=
; line there were none past them, and an FCB took a handle as before
; (AFTER-REVIEW item 61 KD59).  16 more make 80 minus FILES= for FCBs,
; 16 at the least: 1,392 bytes of the kernel's data (sft_tbl, jft_ref,
; fq_psp), above the megabyte.  The GSFT and RMDOS stay at FILES=.
;---------------------------------------------------------------------
FILES_TOP       EQU     64              ; the most FILES= says; see cfg_files
STD_EXTRA       EQU     2               ; standard slots past DOS's one CON
FCB_TOP         EQU     16              ; FCB slots past both, at the least
MAX_HANDLES     EQU     FILES_TOP + STD_EXTRA + FCB_TOP   ; the table
IF GSFT_ENTRIES NE FILES_TOP
        .ERR    <GSFT: the published file table is not as long as FILES= can say>
ENDIF
SFT_HANDLE      EQU     0                       ; per-entry field offsets
SFT_MODE        EQU     4
SFT_DIRSTART    EQU     8                       ; owning directory (LBA or cluster)
SFT_CLUSTER     EQU     12
SFT_SIZE        EQU     16
SFT_POS         EQU     20
SFT_CURCLUS     EQU     24
SFT_DIRENT      EQU     28
SFT_FLAGS       EQU     32
SFT_DRIVE       EQU     36                      ; dd - logical drive (0=A..3=D)
SFT_OWNER       EQU     40                      ; dd - owner id that opened it
SFT_DEVID       EQU     44                      ; dd - DEV_* + unit, if a device
SFT_TIME        EQU     48                      ; dw - the file's stamp, as
SFT_DATE        EQU     50                      ; dw - opened or as 57h set it

; THE LAST TWO FIELDS EXIST FOR THE FCB API AND NOTHING ELSE.  An FCB
; is the CALLER's memory and holds its own file position, so the eight
; reserved bytes in it can only cache which table entry the file is
; open on - and a cache needs a way to know it has gone stale.
;
;   SFT_STAMP is a number never handed out twice.  An FCB carries the
;   stamp of the entry it was opened on, so an entry that has since
;   been closed and reused answers "not yours" to the old FCB instead
;   of handing it somebody else's file.  A bare index cannot: index 7
;   is index 7 whoever is in it.
;
;   SFT_FCBLRU is zero for a handle and counts up for an FCB, so that
;   when the table is full the FCB that has waited longest can be
;   closed to make room.  Real DOS does exactly this (LRUFcb, and the
;   FCBS= statement that sizes it) because a CP/M-era program opens
;   FCBs and never closes them - it is not a leak there, it is the
;   documented way the API is used, and a kernel that refuses the
;   thirty-third one is a kernel those programs do not run on.  What
;   makes eviction safe is that an FCB can always be re-opened from
;   the name it is still carrying; see fcb_bind.
SFT_STAMP       EQU     52                      ; dd - unique claim id
SFT_FCBLRU      EQU     56                      ; dd - 0 = not an FCB's
SFT_SHARE       EQU     60                      ; dd - the open mode byte as
                                                ; the program gave it, sharing
                                                ; bits and all; SFT_MODE keeps
                                                ; only the access.  SHARE.INC
                                                ; reads it and nothing else

; AN exFAT FILE CARRIES TWO THINGS ITS DIRECTORY ENTRY'S FAT SHAPE HAS
; NO ROOM FOR (DOS\EXFAT.INC).  Its clusters may be one run with nothing
; in the FAT about them, and the FAT then must not be followed; and its
; bytes past ValidDataLength are whatever the disk held, which must
; read as zeroes.  Both are zero for every other file - sft_new clears
; them - so a walk on FAT is the walk it always was.
SFT_XRUN        EQU     64                      ; dd - the run, in clusters as
                                                ; the kernel counts them; 0 =
                                                ; the FAT says
SFT_XVDL        EQU     68                      ; dd - ValidDataLength

; THE NAME THE FILE'S DIRECTORY ENTRY HAD AT THE OPEN, the 8.3 form as
; dir_seek answers it (sft_setname).  SFT_DIRENT says where the entry
; WAS, and the file may since have been deleted or renamed while it
; stayed open; sft_close writes the entry back only while this name is
; still in it, as MS-DOS's close does (DOS4SRC dos\close.asm,
; CloseEntry).  A zero first byte is "not known", for an entry the
; kernel fills in by itself (RECYCLE.INC): written as before.
SFT_NAME        EQU     72                      ; 11 bytes
SFT_DEVBITS     EQU     83                      ; db - a device's flags byte
                                                ; as 4401h gave it, while
                                                ; SFTF_DEVSET says so: MS-DOS's
                                                ; sf_flags low byte, DEVB_*
SFT_LEN         EQU     84

; SFT_DEVBITS's bits, MS-DOS's for a device (DOS4SRC dos\ioctl.asm,
; dos\disk.asm READDEV and WRTDEV); 80h is always set, and 40h is
; SFTF_DEVEOF's to say
DEVB_CIN        EQU     01h                     ; the console's input
DEVB_COUT       EQU     02h                     ; the console's output
DEVB_NUL        EQU     04h                     ; the bit bucket
DEVB_RAW        EQU     20h                     ; binary

SFTF_INUSE      EQU     0001h
SFTF_DEVICE     EQU     0002h                   ; a character device, not a file
SFTF_DIRTY      EQU     0004h
SFTF_DIRROOT    EQU     0008h                   ; SFT_DIRSTART is the fixed root
SFTF_SETDT      EQU     0010h                   ; 57h set the stamp: keep it
SFTF_RAW        EQU     0020h                   ; 44h/01h put it in binary mode
SFTF_CONIN      EQU     0080h                   ; 44h/01h bit 0: the console's
                                                ; input - CTTY says so of the
                                                ; device it moves to; 3Fh then
                                                ; reads a line from it as from
                                                ; the keyboard (f3F_ccon)
SFTF_CONOUT     EQU     0100h                   ; 44h/01h bit 1: its output
SFTF_FCBRO      EQU     0200h                   ; 16h made the file read-only:
                                                ; no FCB call may write it
                                                ; (FCB.INC fio_write)
SFTF_RESTAMP    EQU     0400h                   ; written, then committed: the
                                                ; next commit or close still
                                                ; writes the entry and stamps
                                                ; it (sc_body), as 6.22 does
SFTF_NETWR      EQU     0800h                   ; a net file written since its
                                                ; open: each close dates it by
                                                ; the clock unless 5701h's
                                                ; date stands, and the last
                                                ; sends that date (net_close),
                                                ; as WfW's redirector does.
                                                ; SFTF_DIRTY on a net file:
                                                ; written since the open or
                                                ; the last 68h (4400h's 40h)
SFTF_DEVEOF     EQU     1000h                   ; a device 5701h dated, or that
                                                ; 4401h gave no 40h, and no
                                                ; write to it since: 4400h's
                                                ; 40h is clear, as MS-DOS
                                                ; clears it (f44_devword).
                                                ; Reads go on as before
SFTF_DEVSET     EQU     2000h                   ; 4401h gave the device's flags
                                                ; byte: SFT_DEVBITS is it, and
                                                ; SFTF_RAW, _CONIN and _CONOUT
                                                ; copy its bits (f44_set)
SFTF_NET        EQU     0040h                   ; a file on a network drive: its
                                                ; bytes are on an SMB server, read
                                                ; and written through the NDTF_REDIR
                                                ; driver.  SFT_CLUSTER holds the
                                                ; redirector's open-file handle,
                                                ; SFT_POS the byte position, SFT_SIZE
                                                ; the size; no cluster, no directory
                                                ; entry on any local disk

;---------------------------------------------------------------------
; FILE CONTROL BLOCKS - the pre-1983 file API, and the layout is the
; caller's, not ours.  Every field below is a byte a program written
; for DOS 1.0 fills in by hand and reads back, so this is a
; description of somebody else's structure rather than a definition
; of one of ours.
;
;   +00h  drive (0 = default, 1 = A:)
;   +01h  8 bytes of name, blank padded
;   +09h  3 bytes of extension, blank padded
;   +0Ch  current block (a block is 128 records)
;   +0Eh  record size; an open sets it to 128 and the program may
;         change it afterwards, which is the whole trick of the API
;   +10h  file size in bytes
;   +14h  date, +16h time - of the last write, in FAT form
;   +18h  EIGHT BYTES RESERVED TO DOS.  See below.
;   +20h  record within the current block
;   +21h  random record number (four bytes; the fourth is only read
;         when the record size is under 64, which is a rule from the
;         days when the field was three bytes and nobody wanted to
;         break the programs that knew it)
;
; An EXTENDED FCB is the same thing with a seven-byte hat: FFh, five
; unused bytes, and an attribute byte that lets a search see hidden,
; system, directory and volume-label entries.  Everything here takes
; either kind and works on the plain FCB inside.
;---------------------------------------------------------------------
FCB_DRIVE       EQU     00h
FCB_NAME        EQU     01h
FCB_EXT         EQU     09h
FCB_EXTENT      EQU     0Ch                     ; dw - current block
FCB_RECSIZ      EQU     0Eh                     ; dw
FCB_FILSIZ      EQU     10h                     ; dd
FCB_FDATE       EQU     14h                     ; dw
FCB_FTIME       EQU     16h                     ; dw
FCB_RSV         EQU     18h                     ; 8 bytes, ours
FCB_NR          EQU     20h                     ; db - record in block
FCB_RR          EQU     21h                     ; dd - random record
FCB_LEN         EQU     25h

FCBX_SIG        EQU     0FFh                    ; first byte of an extended FCB
FCBX_ATTR       EQU     06h                     ; its attribute byte
FCBX_LEN        EQU     07h                     ; and how much longer it is

; WHAT WE KEEP IN THE EIGHT RESERVED BYTES, and why it is this and not
; what real DOS keeps there.  MS-DOS stores the file's first cluster
; and the sector and position of its directory entry, so that it can
; rebuild a table entry without touching the disk.  Those fields are
; sixteen bits wide, which is a FAT16 answer to a FAT16 question, and
; PM-DOS mounts FAT32 volumes where none of the three fit.  So we keep
; the one thing that is always enough - which entry it was open on,
; and proof that the entry is still the same one - and rebuild by
; RE-OPENING THE NAME, which the FCB is still carrying and which no
; program is allowed to change while a file is open on it.  That is
; what real DOS's own regeneration path does when its cached fields
; are unusable, so it is the same answer arrived at from a wider disk.
FCBR_SFN        EQU     18h                     ; db - table index, or FCBR_NONE
FCBR_DRV        EQU     19h                     ; db - drive it resolved to, 1-based
FCBR_STAMP      EQU     1Ah                     ; dw - the entry's claim id
FCBR_OWN        EQU     1Ch                     ; dd - the program that opened it
FCBR_NONE       EQU     0FFh                    ; SFN value meaning "not bound"
FCBR_WROTE      EQU     80h                     ; in FCBR_DRV: written since its
                                                ; open or create (fn10)

; The four things an FCB read or write can be, in the two bits that
; distinguish them, plus the block flag that says CX holds a count.
FIOP_READ       EQU     01h
FIOP_RANDOM     EQU     02h
FIOP_BLOCK      EQU     04h

; And the four answers, which are the FCB API's entire error
; vocabulary - there is no error CODE, only these, and a program that
; wants to know why asks 59h afterwards.
FIOR_OK         EQU     0
FIOR_EOF        EQU     1                       ; nothing there / disk full
FIOR_TRIM       EQU     2                       ; would not fit at the DTA
FIOR_PART       EQU     3                       ; partial record, zero filled

;---------------------------------------------------------------------
; Character devices.
;
; Before this there was exactly one, CON, matched by comparing four
; bytes - so NUL, PRN and the rest were ordinary file names, and
; "VER > NUL" wrote a 25-byte file called NUL into the current
; directory.  That is the single most common idiom in DOS batch files
; and it silently littered the disk.
;
; The id is a byte of KIND plus a byte of UNIT, so LPT2 and COM3 are
; the same driver as LPT1 and COM1 with a different port number, which
; is what they are.
;---------------------------------------------------------------------
DEV_CON         EQU     0                       ; keyboard and screen
DEV_NUL         EQU     1                       ; the bit bucket
DEV_PRN         EQU     2                       ; LPT1-3, via INT 17h
DEV_AUX         EQU     3                       ; COM1-4, via INT 14h
DEV_LOADED      EQU     4                       ; anything a DEVICE= line put
                                                ; there; the unit is its row
                                                ; in dl_tab, which is why the
                                                ; unit byte is a byte and not
                                                ; a port number here
CPN_CHAR        EQU     DEV_CON                 ; crit_prn's DL for one
                                                ; character on its own (^P's
                                                ; echo, 05h): CRITERR.INC
DEV_EMM         EQU     5                       ; EMMXXXX0, and only when there
                                                ; is expanded memory to find.
                                                ; It needs no code in dev_out
                                                ; or dev_in: writes to an
                                                ; unknown device are discarded
                                                ; and reads of one are end of
                                                ; file, which is exactly how a
                                                ; memory manager's device
                                                ; behaves.  See ems_devname.
                                                ; 4402h function 1 is answered
                                                ; for WIN.COM: f44_emmrd
DEV_CLOCK       EQU     6                       ; CLOCK$: six bytes, the days
                                                ; since 1980 and the time, read
                                                ; and set as 2Ah-2Dh read and
                                                ; set them (INT21.INC clk_rec,
                                                ; clk_put)
DEV_UNIT        EQU     256                     ; multiply the unit by this
DEV_KIND        EQU     0FFh                    ; and mask by this to undo it

;---------------------------------------------------------------------
; The command interpreter, as the kernel holds it.  Buffers rather
; than constants because CONFIG.SYS's SHELL= gets to replace both.
;---------------------------------------------------------------------
SHELLNAME_MAX   EQU     80              ; "X:\PATH\COMMAND.COM",0
SHELLTAIL_MAX   EQU     130             ; length byte + 126 + CR + slack

;---------------------------------------------------------------------
; Boot / kernel version
;
; TWO VERSIONS, and they answer different questions.
;
; PMDOS_* is what PM-DOS is: the build number of this kernel, reported
; by 21h/F100h.  It goes up every release.
;
; DOSVER_* is what PM-DOS ANSWERS WHEN ASKED WHAT DOS IT IS, at 21h/30h
; and 21h/3306h, and after v0.68 it is the same number.  From v0.31 to
; v0.68 it was 6.22, a compatibility target: the last MS-DOS that was
; only DOS, and a number every "DOS 3.3 or later" check is satisfied by.
; Charlie, 2026-10-29: report the real version, and let SETVER lie to
; the programs that want 6.22 or earlier.
;
; THE REAL VERSION IS 0.x, WHICH SOFTWARE READS AS DOS 1 - DOS 1 had no
; 30h and left AL zero - so nearly every DOS program refuses it: the C
; runtimes want 2.0, COMMAND.COMs 3.0, Windows 3.1.  For two releases
; the answer was SETVER's "*" entry, and then a table naming Windows'
; files.  Neither was enough: CauseWay (the Open Watcom installer) said
; "DOS 3.1 or better required", and the PKSFX inside Wolfenstein 3-D's
; installer quit without a word.  Charlie, 2026-11-10: 6.22 by default.
;
; So COMPAT_* below is what 30h tells a DOS program - in a box, or a
; DPMI client - that SETVER says nothing about, with no table loaded
; or with one (sv_find, sv_caller; RMDOS's fn30 and sv_ver).  SETVER's
; entries, "*" among them, still win.  PM-DOS's own native programs and
; the kernel get DOSVER_*, and so does every caller of 3306h, which is
; never lied to: that is how a program tells PM-DOS from MS-DOS 6.22.
;
; AND IT WENT STALE FOR TWO RELEASES, which is worth a line because it
; is the failure mode of a version number that only one call reports.
; v0.58 and v0.59 were written, built, tested and committed while this
; equate still said 57: NOTES.TXT said 0.59, the banner said 0.59, and
; VER - the one thing a user can ask - said 0.57.  Nothing broke,
; nothing tested it, and a bug report from either of those builds would
; have named the wrong kernel.  THE NUMBER THAT MATTERS IS THE ONE THE
; MACHINE SAYS, not the one the notes say, and the two are only equal
; if somebody makes them so.  BUILD.CMD now PRINTS THIS LINE at the
; top of every build, so the number is in front of whoever is building
; before anything is assembled.  That is the cheapest guard there is
; and the only kind that could have caught this: nothing was broken,
; so no test could have failed.
;
; The two numbers live in PMVER.INC, which the 16-bit COMMAND.COM reads
; as well - it cannot include this file.
;---------------------------------------------------------------------
        INCLUDE PMVER.INC

DOSVER_MAJOR    EQU     PMDOS_MAJOR
DOSVER_MINOR    EQU     PMDOS_MINOR
COMPAT_MAJOR    EQU     6                       ; 30h to a DOS program SETVER
COMPAT_MINOR    EQU     22                      ; does not name: 6.22
