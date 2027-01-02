;=====================================================================
; DOSMAIN.ASM - PMDOS.SYS, the 32-bit DOS kernel
;
; Loaded whole at DOS_BASE by PMIO's real-mode stub and entered flat
; at its first byte with interrupts running and the PMIO service
; table live.  Provides:
;
;   - a first-fit memory arena above ARENA_BASE
;   - a read-only FAT12 filesystem on the boot drive
;   - an INT 21h API (see INT21.INC for the register conventions)
;   - a built-in command shell, pending a real COMMAND.COM
;
; Everything PMDOS knows about the hardware comes through the PMIO
; service table at IOSVC - it never touches ports or the BIOS itself.
;
; Linked with:  wlink form raw bin ... order clname CODE offset=0x110000
;               clname DDATA clname KBSS offset=0x1C9000
;
; FOUR SEGMENTS, ONE GROUP.  _DOS and _DDATA are the file, the code and
; then the variables (see _DDATA below).  _KBSS is buffers with
; nothing in them, which the link puts below the arena and does not
; write - see KBSS_BASE in PMDOS.INC.  A file that has one closes _DOS,
; declares it in _KBSS with dup(?), and opens _DOS again.
;
; _KBSS2 comes straight after _KBSS and holds clus_buf FIRST.  The
; cluster buffer is where a bus master is pointed most, a transfer
; that crosses a 64K line is one the driver has to cut in two, and
; where the buffer was in the file it crossed none.  It must not cross
; one here either, and the end of this file will not assemble if it
; does.  What follows it in _KBSS2 (exec_env, park_lowkeep - the files
; that hold them are included after FAT.INC) moves it nowhere, which
; is why buffers are added there and not to _KBSS, where 4K more would
; push clus_buf over the line at 1E0000h.
;=====================================================================
        .386P

        INCLUDE PMDOS.INC
        INCLUDE RMDOS.INC               ; the handover contract, for
                                        ; PARK.INC further down
        INCLUDE NDRV.INC                ; what a 32-bit driver and the
                                        ; kernel agree on, for NDLOAD.INC
        INCLUDE REDIR.INC               ; and what the net-drive file
                                        ; branches and the redirector agree
                                        ; on, for NETFS.INC

KGRP    GROUP   _DOS, _DDATA, _KBSS, _KBSS2

_KBSS   SEGMENT USE32 DWORD PUBLIC 'KBSS'
kbss_start  LABEL BYTE
_KBSS   ENDS

_KBSS2  SEGMENT USE32 DWORD PUBLIC 'KBSS'
kbss2_start LABEL BYTE
_KBSS2  ENDS

; _DDATA IS THE VARIABLES, in the file straight after the code (the link
; puts class DDATA after class CODE).  A write to a page that holds code
; an emulator has translated takes its slow path - about a hundred times
; slower in QEMU, and the recompilers of others pay the same way - and a
; Pentium's pipeline pays a little for a write that close to running
; code.  With each file's variables after its own routines, most of the
; kernel's pages were both: a COPY in QEMU did 528,000 such writes and
; took 1.7 s of work against 0.9 s with them apart (DOSSYS-14, measured
; 2026-11-30).  A file with variables closes _DOS, opens _DDATA, and opens
; _DOS again after them, as for _KBSS.
_DDATA  SEGMENT USE32 DWORD PUBLIC 'DDATA'
ddata_start LABEL BYTE
_DDATA  ENDS

_DOS    SEGMENT USE32 PUBLIC 'CODE'
        ASSUME  CS:KGRP, DS:KGRP, ES:KGRP, SS:KGRP
        ORG     0

;=====================================================================
; Entry - first instruction of PMDOS.SYS
;=====================================================================
dos_entry:
        ; The buffers the link left out of the file, before anything
        ; can read one.  Where they are is the link's to say and what
        ; is below the arena is PMDOS.INC's, so the two are compared
        ; and not assumed.
        mov     edi,OFFSET kbss_start
        cmp     edi,KBSS_BASE
        jne     kbss_lost
        mov     ecx,OFFSET kbss_end
        sub     ecx,edi
        cmp     ecx,KBSS_LEN
        ja      kbss_lost
        shr     ecx,2
        xor     eax,eax
        cld
        rep     stosd

IFDEF PMDOS_DEBUG
        mov     esi,OFFSET msgBanner
        call    dword ptr ds:[IOS_CONSTR]
ENDIF

        ; The two DOS status flags, before anything can raise either.
        ; They are the first two bytes of the swappable data area
        ; now, which is in the DOS data segment - memory the BIOS
        ; left holding whatever it liked - and CONFIG.SYS makes DOS
        ; calls long before the shell exists.  win_sdainit lays out
        ; the rest of that structure further down; these two cannot
        ; wait for it, because arena_init is a DOS call away and it
        ; comes first.
        mov     byte ptr ds:[DOS_INDOS],0
        mov     byte ptr ds:[DOS_ERRFLG],0
        mov     ax,0100h                ; the standard handles are slots
        call    std_set                 ; 0 and 1 - see std_set

        call    arena_init
        call    fat_init                ; per-drive state, out of the arena
        call    find_init               ; and the 71h find handles, likewise
        call    fps_boot                ; and somewhere to keep a waiting
                                        ; program's floating-point state
        call    vdm_ivtinit             ; ...and the vector table each DOS
                                        ; program started with
        call    vdm_txtkeep             ; ...and the text screen the machine
                                        ; started on, until a DOS program
                                        ; starts on another (vdm_scrtext)
        call    cache_init             ; ...and the disk cache, before the
                                        ; first sector is read: CONFIG.SYS
                                        ; is itself a file on the disk, and
                                        ; there is no reason for the one
                                        ; file every boot reads to be the
                                        ; one file that goes uncached
        call    lm_init                 ; the DOS arena below 1MB
        call    xms_init                ; and the XMS callback in it
        call    vdm_stubs               ; and an IRET for the DOS vectors
                                        ; a DOS box reflects through
        call    mouse_boot              ; and the INT 33h stub, for the
                                        ; mouse driver PMIO already found
        call    bus_boot                ; and the INT 4Bh one, for the
                                        ; driver of a card that moves its
                                        ; own data
        call    vdm_lolinit             ; and a 52h list of lists a 16-bit
                                        ; program can actually follow
        call    win_sdainit             ; and the swappable data area, in
                                        ; the same 256 bytes and ABOVE it -
                                        ; the call above zeroes this one
        call    i13_count_drives        ; what the BIOS counted at power-on
        call    crit_init               ; a device header a GUEST'S INT 24h
                                        ; handler can address - see the note
                                        ; on crit_guest
        call    dpmi_init               ; and the protected-mode interface
        call    sft_init
        call    prn_init                ; the printer ports as IO.SYS leaves
                                        ; them - see prn_init in INT21.INC

        ; Tell PMIO where to go when a ring-0 fault has been reported.
        ; THAT NOW MEANS THE KERNEL'S OWN BUG AND NOTHING ELSE: native
        ; programs moved to ring 3 in this release, so their faults
        ; arrive at pm3_fault with the machine still intact, and this
        ; hook is left for the case it was always really about - a
        ; fault in PM-DOS itself.  It still unwinds rather than halting,
        ; because a development machine that comes back to a prompt is
        ; worth more than one that does not.
        mov     edi,OFFSET dos_fault
        call    dword ptr ds:[IOS_EXCHOOK]

        ; And where to go when RING-3 code faults: a DPMI client or a
        ; native program, which pm3_dispatch tells apart.
        mov     edi,OFFSET pm3_dispatch
        call    dword ptr ds:[IOS_PM3HOOK]

;=====================================================================
; The DOS vectors, BEFORE the first sector is read.  Mounting the boot
; volume can fail, and failing at a disk is now a call to INT 24h -
; which before this point is PMIO's do-nothing gate, an IRETD that
; returns whatever happened to be in AL.  Nought is "ignore", so the
; kernel would have carried on with an unread sector.  Anything that
; touches a disk belongs after this block.
;=====================================================================
        mov     al,20h                  ; classic terminate vector
        mov     edi,OFFSET int20_entry
        call    dword ptr ds:[IOS_SETVEC]
        mov     al,21h                  ; and the API itself
        mov     edi,OFFSET int21_entry
        call    dword ptr ds:[IOS_SETVEC]
        mov     al,22h                  ; terminate address: ending up here
        mov     edi,OFFSET int20_entry   ; ends the program, which is what
        call    dword ptr ds:[IOS_SETVEC]       ; 22h has always meant
        mov     al,23h                  ; CTRL-C: terminate by default
        mov     edi,OFFSET int23_default
        call    dword ptr ds:[IOS_SETVEC]
        mov     al,24h                  ; critical error: fail, until
                                        ; something installs a prompt
        mov     edi,OFFSET int24_default
        call    dword ptr ds:[IOS_SETVEC]
        mov     al,25h                  ; absolute disk read...
        mov     edi,OFFSET int25_entry
        call    dword ptr ds:[IOS_SETVEC]
        mov     al,26h                  ; ...and write
        mov     edi,OFFSET int26_entry
        call    dword ptr ds:[IOS_SETVEC]

        ; After a start from a CD, the CD-ROM drives on SATA ports first:
        ; the disc the machine started from may be in one, and boot_find
        ; has to be able to read it (IO\AHCI.INC, AHF_CDSTART).
        cmp     byte ptr ds:[GV_CDBOOT],0
        je      no_sata_cd
        mov     al,AHF_CDSTART
        call    dword ptr ds:[IOS_AHCI]
no_sata_cd:

        ; Every volume on every disk, before any of them is mounted:
        ; a drive letter is an index into that table now and not a sum
        ; on a BIOS drive number.
        call    disk_scan

        ; ...and the CD-ROM device, if this machine has a drive to put
        ; behind it.  After disk_scan, because it asks how many packet
        ; devices there are; after vdm_lolinit, because it links itself
        ; into the chain NUL anchors.
        call    cdd_init

        ; No images are mounted, and saying so costs one call.  The
        ; table is statically zero in PMDOS.SYS and would be right
        ; without this - but "right because nobody wrote to it yet" is
        ; the kind of correctness that stops being true the first time
        ; a warm restart is added.
        call    img_init

        call    boot_find               ; the letter the boot disk got -
                                        ; or the CD it was (FAT.INC)
        mov     [cur_vol],al            ; the boot volume owns vol_state
        mov     [cur_drive],al
        add     al,'A'                  ; the shell reloads off the boot
        mov     [shell_name],al         ; drive no matter where cwd sits
        mov     [shell_dflt],al
        mov     [shell_old],al
        call    fat_mount
        jnc     mount_ok
        mov     esi,OFFSET msgNoMount
        call    dword ptr ds:[IOS_CONSTR]
        jmp     short no_fs
mount_ok:
IFDEF PMDOS_DEBUG
        mov     esi,OFFSET msgMounted
        call    dword ptr ds:[IOS_CONSTR]
        mov     esi,OFFSET msgFat12
        cmp     byte ptr [fat_type],12
        je      mount_say
        mov     esi,OFFSET msgFat16
        cmp     byte ptr [fat_type],16
        je      mount_say
        mov     esi,OFFSET msgFat32
mount_say:
        call    dword ptr ds:[IOS_CONSTR]
ENDIF
no_fs:
IFDEF ISO_DEBUG
        call    iso_selftest
ENDIF

;=====================================================================
; CONFIG.SYS, once, before the interpreter exists - a SHELL= line
; chooses which interpreter that is, so nothing later could act on it.
; AUTOEXEC.BAT then follows from the shell itself, in that order.
;
; Deliberately ABOVE the shell_restart label: reloading the shell must
; not re-run the system configuration.
;=====================================================================
IFDEF VDM_TEST
        call    vdm_selftest
ENDIF
        ; A restart stops the 32-bit drivers first, whichever road it
        ; comes by: PMIO's sys_reboot calls what is here (NDLOAD.INC,
        ; nd_halt), and it has to be here before CONFIG.SYS can load
        ; one.
        mov     dword ptr ds:[GV_HALTHOOK],OFFSET nd_halt
        ; The WfW bridge's entry (PMDOS.386, step 7): published so the
        ; VxD can find brg_entry while the kernel is parked.  The
        ; signature is written last, so a VxD that sees it knows the
        ; entry pointer beside it is already valid.
        mov     dword ptr ds:[GV_BRGENTRY],OFFSET brg_entry
        mov     dword ptr ds:[GV_BRGSIG],BRG_SIGVAL
        call    config_run
        mov     al,[undel_on]           ; for UNDELETE.386, under Windows
        mov     byte ptr ds:[GV_UNDEL],al
        call    scsi_start              ; the SCSI cards, now that a DEVICE=
                                        ; line may have loaded a manager
                                        ; that owns one (ASPI.INC)
        call    cfg_ahcigo              ; the SATA disks, now that AHCI=
                                        ; has had its say - and before USB,
                                        ; which asks the BIOS for sector 0
                                        ; of each disk not yet the kernel's
                                        ; (CONFIG.INC)
        call    usb_start               ; the USB controllers, now that
                                        ; USB= has said whether to take
                                        ; them from the BIOS (USBDRV.INC)
        call    cd_announce             ; the CD-ROM drives and their
                                        ; letters, now that CONFIG.SYS
                                        ; has had its say about both
        call    drv_fixletters          ; and how many letters there are,
                                        ; now that every drive has one:
                                        ; LASTDRIVE= from here on (FAT.INC)
        call    dword ptr ds:[IOS_RMFREEZE]     ; and the vector table BIOS
                                        ; calls run with: the machine as
                                        ; CONFIG.SYS left it, and nothing
                                        ; a program hooks from here on
                                        ; (RMCALL.INC)
        call    vfl_bootscan            ; and every hard disk volume, for
                                        ; the ones not shut down properly:
                                        ; shell_restart runs CHKDSK on those
                                        ; before the shell (VOLFLAG.INC)
        call    mcf_autoexec            ; and after F8, AUTOEXEC.BAT asked
                                        ; about: /D or /Y on the shell's
                                        ; tail (MULTICFG.INC)

;=====================================================================
; shell_restart - (re)load the command interpreter into a slot of its
; own and run it.  fn4C jumps back here whenever the shell terminates.
;=====================================================================
shell_restart:
        mov     esp,KSTACK_TOP          ; fresh kernel stack
        sti

        ; Nothing is in progress here by definition - this is the top
        ; of the machine - and every unwind that reaches this label
        ; threw away INT 21h frames whose decrements will now never
        ; run.  So the depth is not adjusted, it is ASSERTED.
        mov     byte ptr ds:[DOS_INDOS],0
        mov     byte ptr ds:[DOS_ERRFLG],0
        mov     ax,0100h                ; the standard handles are slots
        call    std_set                 ; 0 and 1 - see std_set
        call    fps_reset               ; and no program's floating-point
                                        ; state is waiting for it back
        call    slot_sweep              ; nor any program's slot: each one
                                        ; is an arena block 4Ch would have
                                        ; freed, and owner 0 is never swept
        mov     dword ptr ds:[dbx_state],DBST_NONE      ; so no program is
                                        ; held for a debugger (DBGAPI.INC)

        ; THE INTERPRETER'S SLOT IS OUT OF THE ARENA, as every other
        ; program's is, and grows the same way (RING3.INC, slot_grow).
        ; Until 2026-10-31 it was a fixed 256K at 140000h that never
        ; grew, and the shell's 48h heap was whatever its image and
        ; stack left of that.  The last round's slot goes back first -
        ; slot_sweep stops at depth 1 - and a new one is made, at the
        ; foot of the biggest free block, where there is most room above
        ; it to grow into.
        xor     eax,eax
        call    slot_free
        xor     eax,eax
        call    slot_new
        jc      no_shellmem
        xor     eax,eax
        call    r3_useslot              ; the slot, and its two descriptors
        mov     eax,dword ptr ds:[r3_base]      ; and the PSP that is to be
        add     eax,SLOT_PSP                    ; built there, for anything
        mov     dword ptr ds:[cur_psp],eax      ; asked before it is

        ; A DRIVE NOT SHUT DOWN PROPERLY IS CHECKED BEFORE THE SHELL
        ; STARTS, by CHKDSK run in the shell's place: same start, same
        ; slot, and its 4Ch at depth zero comes back to this label like
        ; the shell's would - so the next drive comes round, and then
        ; the shell (vfl_bootscan and ack_next, VOLFLAG.INC).  CHKDSK
        ; keeps a byte a cluster and reads each directory whole, and on
        ; a FAT32 volume of any size that needs the slot to grow, which
        ; a fixed shell slot could not do (the real-hardware test,
        ; 2026-10-08).
        call    ack_next                ; -> CF clear, ESI = CHKDSK's tail
        jnc     shell_go
        mov     edx,OFFSET shell_name
        call    exec_load
        jnc     shell_loaded

        ; NOT THERE, OR NOT OURS.  Two more names are tried before the
        ; machine asks for a system diskette.  CMD.EXE, in case a SHELL=
        ; line named something this kernel cannot run as its interpreter
        ; - exec_load takes nothing but a D32 image, and SHELL=COMMAND.COM
        ; is the line every real CONFIG.SYS has, which here names the
        ; 16-bit shell the DOS boxes use.  Then COMMAND.COM, which is what
        ; the interpreter was called until v0.60: a disk SYSed by an older
        ; release has no CMD.EXE, and its COMMAND.COM is the D32 one.
        ; Whichever loads becomes shell_name, so that F1h AL=3 - which is
        ; where the interpreter learns its own path - tells the truth.
        ;
        ; A SHELL= LINE'S PROGRAM THAT DID NOT LOAD IS SAID, ONCE A START
        ; (Charlie's words), before CMD.EXE is tried.  shell_cfg is set
        ; by cfg_shell and cleared here, so no reload of the shell says
        ; it again - after the fallback shell_name is CMD.EXE's anyway,
        ; and if CMD.EXE does not load either, no_shell's message and
        ; key go round as before.  Every way in: the start (after the
        ; CHKDSK runs ack_next puts in the shell's place), the shell's
        ; end (f4C_shell: EXIT, a fault in the shell, CHKDSK's end),
        ; and the key after no_shell or no_shellmem.
        cmp     byte ptr [shell_cfg],0
        je      shell_dfltgo
        mov     byte ptr [shell_cfg],0
        mov     esi,OFFSET msgBadShell
        call    dword ptr ds:[IOS_CONSTR]
shell_dfltgo:
        mov     esi,OFFSET shell_dflt
        call    shell_try
        jnc     shell_loaded
        mov     esi,OFFSET shell_old
        call    shell_try
        jc      no_shell
shell_loaded:

        ; "/P" marks the permanent shell, exactly as SHELL= does in a
        ; real CONFIG.SYS: it is what tells COMMAND.COM to run
        ; AUTOEXEC.BAT and to ignore EXIT.  A safe-mode start has added
        ; "/D", which skips AUTOEXEC.BAT (cfg_keys in CONFIG.INC), and
        ; it stays for every reload of the shell after that.
        mov     esi,OFFSET shell_tail
shell_go:
        call    build_psp
        mov     eax,dword ptr ds:[exec_psp]     ; whose handles: the PSP just
        mov     dword ptr ds:[cur_psp],eax      ; built, wherever the slot is

        ; AND THE MASTER ENVIRONMENT, which CONFIG.SYS's SET= lines
        ; filled in.  The interpreter is a program like any other and
        ; gets its environment the way any other one does - behind its
        ; PSP, with PSP_ENV pointing at it.  With no SET= line there is
        ; nothing to hand over and the field stays zero, which is what
        ; it always was.
        call    cfg_shellenv
        mov     dword ptr ds:[exec_depth],0

        ; A fresh shell gets a fresh identity.  Nothing else can own
        ; anything here - every program is gone, and 4Ch swept its
        ; handles and memory on the way out - so the counter restarts.
        mov     dword ptr ds:[cur_own],1
        mov     dword ptr ds:[next_own],2
        mov     dword ptr ds:[alloc_strat],0    ; and a fresh 58h strategy

        ; The interpreter is a program like any other and starts the
        ; way any other one does: at ring 3, in its own slot, with the
        ; PSP offset on its stack so that a RET lands on the INT 20h
        ; there and brings us back to this label.
        ;
        ; It is the one program that starts with the whole of the
        ; ring-0 stack in front of it, because nothing is waiting
        ; underneath it - that is what makes it the shell.  Every other
        ; program inherits a level from the 4Bh that started it.
        mov     dword ptr ds:[r3_esp0],R3_KSTACK
        mov     eax,dword ptr ds:[exec_entry]
        jmp     r3_start

no_shell:
        mov     esi,OFFSET msgNoShell
        call    dword ptr ds:[IOS_CONSTR]
        call    dword ptr ds:[IOS_CONIN]        ; any key ...
        jmp     shell_restart                   ; ... and try again

; NO ROOM FOR THE INTERPRETER'S SLOT.  Everything else is gone by now -
; slot_sweep took every program's slot and arena_alloc asked the cache
; for its chunks back - so what is left is held by the kernel and by
; the drivers CONFIG.SYS loaded, and trying again will not change that.
; The key goes round anyway, as no_shell's does, rather than leave the
; machine stopped with nothing on the screen to say why.
no_shellmem:
        mov     esi,OFFSET msgNoShellMem
        call    dword ptr ds:[IOS_CONSTR]
        call    dword ptr ds:[IOS_CONIN]
        jmp     shell_restart

;---------------------------------------------------------------------
; shell_try - ESI -> another name for the interpreter.  exec_load it;
;             if it loads, it is shell_name from now on.  CF if not.
;---------------------------------------------------------------------
shell_try:
        mov     edx,esi
        push    esi
        call    exec_load
        pop     esi
        jc      st_out
        mov     edi,OFFSET shell_name
st_cp:
        lodsb
        stosb
        or      al,al
        jnz     st_cp
        clc
st_out:
        ret

;=====================================================================
; WHERE THE SYSTEM'S OWN FILES ARE.  Two of them have to be in the root
; of the drive the system starts from, because the boot code reads
; nothing else: PMIO.SYS and PMDOS.SYS.  Everything after those is
; opened by name through the file system, and the directory it is
; looked for in is the one the interpreter was loaded from - shell_name
; up to its last '\' or ':'.  With no SHELL= line that is the root as
; well, and a diskette with everything in the root works as it always
; did; SHELL=C:\DOS\CMD.EXE /P makes it C:\DOS, which is how an
; installed system says where it was put.  The same rule finds CHKDSK
; for the check at startup (VOLFLAG.INC), and CMD.EXE and FORMAT find
; COMMAND.COM and SYS by it from outside.
;
; The root of the boot drive is tried as well, so a file that is in
; neither place is the only one that is missing.
;=====================================================================

;---------------------------------------------------------------------
; sys_beside - ESI -> a file's name, EDI -> SYSPATH_MAX bytes: the name
;              in the interpreter's directory.  Everything preserved.
;---------------------------------------------------------------------
sys_beside:
        push    eax
        push    edx
        push    esi
        push    edi
        push    esi
        mov     esi,OFFSET shell_name
        mov     edx,edi
syb_cp:
        lodsb
        or      al,al
        jz      syb_name
        stosb
        cmp     al,'\'
        je      syb_sep
        cmp     al,':'
        jne     syb_cp
syb_sep:
        mov     edx,edi                 ; just past it
        jmp     syb_cp
syb_name:
        mov     edi,edx
        pop     esi
        jmp     syn_cp

;---------------------------------------------------------------------
; sys_inroot - the same, in the root of the drive the system started
;              from.
;---------------------------------------------------------------------
sys_inroot:
        push    eax
        push    edx
        push    esi
        push    edi
        mov     al,[shell_dflt]         ; the boot letter
        stosb
        mov     ax,'\:'
        stosw
syn_cp:
        lodsb
        stosb
        or      al,al
        jnz     syn_cp
        pop     edi
        pop     esi
        pop     edx
        pop     eax
        ret

;---------------------------------------------------------------------
; sys_open - open one of the system's files for reading.  ESI -> its
;            name, with no drive and no directory.  AL = 0: beside the
;            interpreter, then the boot drive's root.  AL = 1: the root
;            first, for a file SYS puts there with the kernel.
;
; -> CF clear, EAX = the handle, and sys_path is the name that opened.
;    CF set: it is in neither.  Nothing else is changed.
;---------------------------------------------------------------------
sys_open:
        push    ebx
        push    ecx
        push    edx
        push    edi
        movzx   ebx,al
        mov     ecx,2
        mov     edi,OFFSET sys_path
syo_try:
        test    bl,1
        jnz     syo_root
        call    sys_beside
        jmp     syo_open
syo_root:
        call    sys_inroot
syo_open:
        mov     edx,edi
        mov     eax,3D00h
        call    k21
        jnc     syo_have
        xor     bl,1
        dec     ecx
        jnz     syo_try
        stc
        jmp     syo_out
syo_have:
        movzx   eax,ax
syo_out:
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; dos_fault - IOS_EXCHOOK.  A ring-0 fault has happened and PMIO has
;             already said what it was.  Get back to a prompt.
;
; This is the recovery a native 32-bit program never had.  It cannot
; be gentle: the faulting code was in the kernel's own segment, we are
; on whatever stack it faulted on, and the fault frame is still up
; there.  So the machine state that says "a program is running" is
; asserted rather than unwound, and then the program is ENDED THROUGH
; THE ORDINARY EXIT.
;
; That last part is what makes it worth doing properly.  Jumping
; straight to shell_restart also gets a prompt back, but it reloads
; the interpreter - which re-runs AUTOEXEC.BAT and loses whatever
; batch file was in progress, so a crash in one utility restarts the
; session.  4Ch already knows how to hand a slot back to the program
; that is waiting in its EXEC, and that program is the shell.  So a
; faulting program terminates the way any other program terminates,
; with errorlevel 255, and the batch file it was called from carries
; on to the next line.
;
; A fault in the SHELL ITSELF has no waiting parent, and 4Ch already
; does the right thing with that: exec_depth is zero, so it takes the
; f4C_shell path and reloads the interpreter after all.
;
; What this does NOT do is pretend the file system is unharmed.  A
; fault in the middle of a directory update leaves what it leaves.
; The dying program's handles are left for 4Ch to close, because that
; is where a half-written file gets its length and its directory entry
; - but a fault inside the FAT code can perfectly well make that close
; fail or write nonsense, and there is no way from here to tell.
;=====================================================================
dos_fault:
        cli
        mov     ax,SEL_DATA32           ; the fault may have come from
        mov     ds,ax                   ; anywhere at all
        mov     es,ax
        mov     fs,ax
        mov     gs,ax
        mov     ss,ax
        mov     esp,KSTACK_TOP
        cld

        ; No DPMI client, no critical error, no call in progress.
        ; Every one of these is a flag that some unwind would normally
        ; have cleared on its way out, and any of them left set would
        ; make the exit below take a different path.  exec_depth is
        ; deliberately NOT touched: it is the count 4Ch needs to find
        ; the waiting program; neither is vdm_busy, for the reason at
        ; the bottom of this routine.
        mov     dword ptr ds:[dpmi_active],0
        mov     dword ptr ds:[dpmi_rmact],0
        mov     byte ptr ds:[crit_busy],0
        mov     byte ptr ds:[DOS_ERRFLG],0
        mov     byte ptr ds:[DOS_INDOS],0
        xor     eax,eax
        lldt    ax                      ; a client's LDT is not a thing now

        ; ...and no handler of the program's is running either, which
        ; is the same kind of fact one level up: r3_thunk parks a frame
        ; for the IRET that ends a ring-3 handler, and a fault takes
        ; that IRET away.  The ring-0 stack pointer goes back to the
        ; top with it.
        call    r3_abandon

        ; THE GUARD MAY HAVE BEEN STOOD DOWN WHEN THE FAULT ARRIVED.
        ; v86_run, the real-mode thunk and ivt_set all disarm it and
        ; re-arm on the way out, and a fault takes the way out away -
        ; so without this, one recovered crash inside a DOS box turns
        ; the null guard off for the rest of the session, silently.
        mov     al,1
        call    dword ptr ds:[IOS_NULLTRAP]

        ; A RAW CONSOLE OUTLIVES THE PROGRAM THAT ASKED FOR IT.  4401h
        ; sets bit 5 on the SFT, and the SFT for handle 0 belongs to
        ; the shell, not to the program that borrowed it - so a
        ; full-screen program killed between "raw on" and "raw off"
        ; leaves COMMAND.COM reading unedited single characters
        ; forever.  The whole point of this recovery is to buy back a
        ; usable prompt, and a console nobody can type at is not one.
        ; Every device handle goes back to cooked, and to its device's
        ; own bits if 4401h gave it others (SFTF_DEVSET: a CON without
        ; its console-in bit reads keys without showing them); a file
        ; has neither flag to clear, so testing SFTF_DEVICE would only
        ; cost time.
        mov     ebx,OFFSET sft_tbl
        mov     ecx,MAX_HANDLES
df_cook:
        and     dword ptr [ebx+SFT_FLAGS],NOT (SFTF_RAW OR SFTF_DEVSET)
        add     ebx,SFT_LEN
        loop    df_cook

        ; A SCREEN THE REPORT CAN BE READ ON.  PMIO printed it from inside
        ; the exception handler, which cannot call the BIOS, so on a
        ; graphics screen it went into the text page under the picture.
        ; Here the BIOS can be called - 4Ch and the box's unwind call it
        ; next anyway - unless the fault came in the middle of a call to
        ; it, which EXR_ASK says.  If the screen had to be put back, the
        ; report is printed again on it.  A ring-3 fault comes here too,
        ; already reported on a screen put back first (r3_fault): PMIO
        ; keeps no report for it, and EXR_ASK says so.
        ;
        ; Before IOS_EXCCLEAR, on purpose: a fault in this is a fault in
        ; the recovery, and stops the machine rather than going round.
        mov     al,EXR_ASK
        call    dword ptr ds:[IOS_EXCREP]
        jc      df_shown
        call    df_screen
        jnc     df_shown
        mov     al,EXR_SAY
        call    dword ptr ds:[IOS_EXCREP]
df_shown:

        call    dword ptr ds:[IOS_EXCCLEAR]     ; the next one is catchable

        ; WITH A DOS BOX RUNNING, THE THING THAT DIED IS THE BOX.  A
        ; 16-bit EXEC does not nest: the guest lives below 1MB, nothing
        ; above it is disturbed, and vdm_exec RETURNS to the 4Bh that
        ; called it - so that path pushes no nesting record and leaves
        ; exec_depth alone.  4Ch would therefore find a depth of zero,
        ; conclude that the INTERPRETER was what faulted, and reload it
        ; - AUTOEXEC.BAT round again, and whatever batch file was
        ; running gone, because one 16-bit utility crashed.  That is
        ; the complaint v0.30 fixed for a 32-bit program without
        ; noticing that a DOS box is the other half of it.
        ;
        ; vdm_abort is the unwind built for exactly this shape: it is
        ; what a ^C and an Abort at the critical-error prompt already
        ; use, and it does not care what stack it is standing on - it
        ; longjmps to the one vdm_run started with, sweeps the guest's
        ; handles and memory, and lets the shell's 4Bh return with the
        ; failure.  4Dh will say the box ended on a system error, which
        ; is the nearest true thing DOS has a code for: there is no
        ; "the program faulted", because under real DOS the machine
        ; simply stopped.
        cmp     dword ptr ds:[vdm_busy],0
        je      df_notbox
        mov     eax,VDX_CRITERR
        jmp     vdm_abortc

df_notbox:
        ; 4Ch reads the exit code out of a frame, and the frame this
        ; fault came in on is not one - so it gets a manufactured one
        ; with 255 in it.  Nothing else in 4Ch looks at the frame until
        ; it has replaced ESP with the waiting program's own.
        mov     ebp,OFFSET fault_frame
        mov     dword ptr [ebp+F_EAX],255
        jmp     fn4C

;---------------------------------------------------------------------
; df_screen - for dos_fault: CF if the screen was in a graphics mode
;             and has been put back to text, so that PMIO's report has
;             to be printed again.  Everything else preserved.
;
; A box running is the box ending: the text mode its program started
; on (vdm_scrtext, which leaves alone a handler an excursion ran).
; Otherwise a native program is ending, and the screen goes back to
; what it found if it set a mode (vbe_exit) - as r3_fault does for a
; ring-3 fault, and as 4Ch would a moment later, which then finds
; nothing left to do.
;---------------------------------------------------------------------
df_screen:
        cmp     dword ptr ds:[vdm_busy],0
        je      dfs_native
        jmp     vdm_scrtext
dfs_native:
        push    eax
        mov     eax,dword ptr ds:[exec_depth]
        call    vbe_exit
        pop     eax                     ; (POP leaves the carry alone)
        ret

;---------------------------------------------------------------------
; kbss_lost - the link and PMDOS.INC disagree about where _KBSS is.
;             Nothing can be trusted to run; say so and stop.
;---------------------------------------------------------------------
kbss_lost:
        mov     esi,OFFSET msgKbss
        call    dword ptr ds:[IOS_CONSTR]
kbss_stop:
        hlt
        jmp     short kbss_stop

;=====================================================================
        INCLUDE ARENA.INC
        INCLUDE FAT.INC
        INCLUDE GPT.INC                 ; and its partition tables, which the
                                        ; USB letters and image mounts read too
        INCLUDE EXFAT.INC               ; and exFAT, in FAT32's shape, which
                                        ; FAT.INC's routines branch to
        INCLUDE ISO9660.INC             ; after FAT.INC: the second filesystem,
                                        ; and the first one that is not FAT
        INCLUDE UDF.INC                 ; and after it: the THIRD, which is
                                        ; reached only by a disc the second
                                        ; one refuses, and which answers in
                                        ; the second one's buffers
        INCLUDE CRITERR.INC
        INCLUDE CACHE.INC               ; and immediately after it: the disk
                                        ; cache sits between disk_read and
                                        ; the drive, and writes back through
                                        ; CRITERR's own disk_wrsure
        INCLUDE USBDRV.INC              ; after CACHE.INC: the USB disks'
                                        ; letters, and the cache they drop
        INCLUDE PATH.INC
        INCLUDE INT21.INC
        INCLUDE RECYCLE.INC             ; after INT21.INC: every delete goes
                                        ; through it, and it opens its index
                                        ; with INT21.INC's own file routines
        INCLUDE VOLFLAG.INC             ; and after it: the clean-shutdown
                                        ; flag reads the SFT, and the boot
                                        ; check loads CHKDSK with exec_load.
                                        ; FAT.INC, CRITERR.INC and CACHE.INC
                                        ; call forwards into it
        INCLUDE IMAGE.INC               ; after PATH.INC because it resolves
                                        ; a path, and after INT21.INC
                                        ; because it reads the SFT to find
                                        ; out whether anything still has the
                                        ; volume open.  Everything that
                                        ; calls INTO it - dio_try, dio_raw,
                                        ; fat_mount, F1h - calls forwards,
                                        ; which is what the whole file does
                                        ; anyway: it sits UNDER the
                                        ; filesystem and is reached from
                                        ; above
        INCLUDE CONFIG.INC
        INCLUDE MULTICFG.INC            ; and after it: the [blocks] and the
                                        ; startup menu, which decide which
                                        ; of its lines are read
        INCLUDE NLS.INC                 ; and after it: COUNTRY=, which is a
                                        ; CONFIG.SYS statement with a file
                                        ; of tables behind it
        INCLUDE LOWMEM.INC
        INCLUDE UMB.INC                 ; and immediately after it: upper
                                        ; memory is the same chain, so the
                                        ; two files are one arena in two
                                        ; halves and read in that order
        INCLUDE XMS.INC
        INCLUDE VDM.INC
        INCLUDE JFT.INC                 ; after VDM.INC: a DOS program's
                                        ; own handle table, which the
                                        ; bridges there and in INT21.INC ask
        INCLUDE SHARE.INC               ; after JFT.INC and VDM.INC: SHARE,
                                        ; which walks sft_tbl, raises
                                        ; INT 24h and answers 2Fh/1000h
        INCLUDE FPSTATE.INC             ; after INT21.INC and VDM.INC: its
                                        ; slots are their nesting levels
        INCLUDE MSCDEX.INC             ; after VDM.INC: it answers part
                                        ; of INT 2Fh out of a DOS box and
                                        ; works on vdm_ctx, and after
                                        ; INT21.INC because it reports
                                        ; failure in the guest's carry and
                                        ; FL_CF is an EQU, which wasm will
                                        ; not take forward-referenced
        INCLUDE MSCD001.INC             ; and after it: the DEVICE those
                                        ; calls hand out.  It is where CD
                                        ; audio lives, because the audio
                                        ; API is the device interface and
                                        ; there was never another route to
                                        ; it
        INCLUDE CLIP.INC                ; after VDM.INC: the clipboard,
                                        ; whose INT 2Fh half answers a
                                        ; guest
        INCLUDE WINDOWS.INC             ; after VDM.INC: the 2Fh half of
        INCLUDE PARK.INC                ; and after it: leaving
                                        ; protected mode for good,
                                        ; which is what WINDOWS.INC
                                        ; currently refuses to do
                                        ; it works on vdm_ctx, and the SDA
                                        ; half reads vdm_curpsp
        INCLUDE INT13.INC               ; after VDM.INC: it works on vdm_ctx
                                        ; and ends its calls at vdm_loop
        INCLUDE EMS.INC                 ; and so does this one.  It also
                                        ; wants UMB.INC above it: the page
                                        ; frame is reserved out of the same
                                        ; probe upper memory is found with
        INCLUDE DPMI.INC                ; and after both: the DPMI host
                                        ; borrows the DOS box's own V86 loop
        INCLUDE IRQX.INC                ; and after it: an interrupt for a
                                        ; resident driver, with no box running
        INCLUDE RING3.INC               ; last: it sorts ring-3 faults into
                                        ; the DPMI host's and its own, and
                                        ; borrows the bridge's pointer table
        INCLUDE DBGAPI.INC              ; and a debugger's program, which
                                        ; r3_fault hands to it and 4Bh loads
        INCLUDE FCB.INC                 ; ...and then this one, which asks
                                        ; RING3.INC how big the running
                                        ; program's memory is before it will
                                        ; move bytes into it
        INCLUDE DEVLOAD.INC             ; and last of all, DEVICE=: it runs a
                                        ; real-mode driver through the V86
                                        ; monitor and hands the driver's own
                                        ; INT 21h calls to vdm_do21
        INCLUDE ASPI.INC                ; after it: an ASPI manager is a
                                        ; driver, called the same way, and
                                        ; the SCSI probe that has to know
                                        ; about it first
        INCLUDE VBE.INC                 ; and VBE for a native program,
                                        ; which describes SEL_VBE the way
                                        ; RING3.INC describes a slot
        INCLUDE VCHIP.INC               ; and the video card's own memory
                                        ; as a frame buffer, for VBE.INC
        INCLUDE VBANK.INC               ; ...and the BIOS's window, for a
                                        ; mode with no frame buffer at all
        INCLUDE VTABLE.INC              ; ...and the makers' own modes,
                                        ; for a BIOS with no VBE at all
        INCLUDE NDLOAD.INC              ; and DEVICE= for a 32-BIT driver,
                                        ; after DEVLOAD.INC because the two
                                        ; share dl_split and its buffers
        INCLUDE NETFS.INC               ; and the network-drive file branches,
                                        ; after NDLOAD.INC (nd_find_flag) and
                                        ; INT21.INC (i21_ok, the frame)

; THE LAST PAGE OF CODE HAS NO VARIABLES ON IT.  _DOS is padded to the
; next 4K line, so that _DDATA, which the link puts straight after it,
; starts on a page of its own (this file is loaded at 110000h, on one) -
; otherwise the first variables in _DDATA share a page with the code's
; last routines, and they were FAT.INC's lfn_expect and lfn_ok, written
; for every directory entry read.  The padding costs the file up to 4K
; and the machine nothing: the kernel's room runs to KBSS_BASE whatever
; the file's length.
ddata_pad   =   ( 1000h - ( ( $ - dos_entry ) AND 0FFFh ) ) AND 0FFFh
IF ddata_pad
        db      ddata_pad dup (0)
ENDIF

_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; Data
;=====================================================================
cur_drive   db  0                       ; logical drive (0 = A:) - a LETTER, not a disk

; The frame dos_fault hands 4Ch.  A whole one, not just the dword 4Ch
; reads out of it, because the alternative is a routine that works
; until somebody adds a second field to the top of 4Ch.
fault_frame db  F_ESP3 + 8 dup(0)

; Both are buffers, not constants: a CONFIG.SYS SHELL= line replaces
; the interpreter AND its tail, and "/P" being absent is a meaningful
; choice rather than an oversight - it is how you ask for a shell that
; skips AUTOEXEC.BAT and that EXIT can terminate.
shell_name  db  'A:\CMD.EXE',0          ; drive letter patched at boot
            db  SHELLNAME_MAX - 11 dup(0)
; The two names shell_restart falls back on - see the comment there.
shell_dflt  db  'A:\CMD.EXE',0
shell_old   db  'A:\COMMAND.COM',0
shell_tail  db  3,' /P',0Dh             ; DOS tail: length, text, CR
            db  SHELLTAIL_MAX - 5 dup(0)
shell_cfg   db  0                       ; 1: a SHELL= line was acted on and
                                        ; nothing has been said of it yet
SYSPATH_MAX     EQU     SHELLNAME_MAX + 16      ; sys_path, at the end of
                                                ; this file

IFDEF PMDOS_DEBUG
msgBanner   db  13,10
            db  'PMDOS.SYS - PM-DOS kernel version 0.29',13,10
            db  'Copyright (c) 2026',13,10,0
msgMounted  db  'Boot volume mounted: ',0
msgFat12    db  'FAT12',13,10,0
msgFat16    db  'FAT16',13,10,0
msgFat32    db  'FAT32',13,10,0
ENDIF
msgNoMount  db  'WARNING: cannot mount the boot volume - no filesystem',13,10,0
msgNoVolMem db  'no arena for the per-drive volume state',0
msgBadShell db  'Missing or invalid command interpreter on SHELL statement.',13,10
            db  'Loading CMD.EXE . . .',13,10,0
msgNoShell  db  13,10,'Bad or missing command interpreter'
            db  13,10,'Insert a system diskette and press any key',13,10,0
msgNoShellMem db 13,10,'Not enough memory to start the command interpreter'
            db  13,10,'Press any key to try again',13,10,0
msgKbss     db  'PMDOS.SYS: linked for the wrong KBSS address',13,10,0

; Which release this file is, for Setup to read off the disk without
; running it (CMD\SETUP\DISK.C installed_version): the eight letters,
; then the major and minor numbers.  A PMDOS.SYS without the tag is
; older than 0.70, the first to carry it.
ver_tag     db  'PMDOSVER',PMDOS_MAJOR,PMDOS_MINOR

_DDATA  ENDS

_KBSS   SEGMENT
IF ($ - kbss_start) AND 3
        .ERR    sys_path in _KBSS is not on a dword
ENDIF
sys_path    db  SYSPATH_MAX dup(?)      ; sys_open: the name that opened
IF SYSPATH_MAX AND 3
        .ERR    what follows sys_path in _KBSS is not on a dword
ENDIF
kbss_mid    LABEL BYTE
_KBSS   ENDS

_KBSS2  SEGMENT
kbss_end    LABEL BYTE
_KBSS2  ENDS

KBSS_USED   EQU (kbss_mid - kbss_start) + (kbss_end - kbss2_start)
KBSS_CLUS   EQU KBSS_BASE + (kbss_mid - kbss_start) + (clus_buf - kbss2_start)
IF KBSS_USED GT KBSS_LEN
        .ERR    KBSS_LEN in PMDOS.INC is too small for what is in _KBSS
ENDIF
IF (KBSS_CLUS SHR 16) NE ((KBSS_CLUS + CLUSBUF_SIZE - 1) SHR 16)
        .ERR    clus_buf crosses a 64K line
ENDIF
        END
