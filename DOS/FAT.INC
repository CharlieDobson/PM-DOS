;=====================================================================
; FAT.INC - FAT12 / FAT16 / FAT32 filesystem driver with subdirectories
;
; v0.4.  One volume is LOADED at a time (the vol_state block), but
; every drive keeps its own copy of that block in vol_slots and
; vol_select swaps them, so all four drives are live at once - FAT
; caches, geometry and current directory survive a switch.  Cluster
; numbers are 32-bit everywhere.  The FAT itself is accessed two ways:
;   FAT12  - cached whole in fat_buf (max 16 sectors), because FAT12
;            entries straddle sector boundaries.
;   FAT16/32 - through a one-sector cache (fatsec_buf) with lazy
;            write-back to every FAT copy.
;
; Directories are enumerated through a context (dc_isroot/dc_start):
; either the fixed root area of FAT12/16 or a cluster chain (all
; subdirectories, and the FAT32 root).  dir_seek hides the difference.
;
; Hard-disk drives (BIOS 80h+) are expected to carry an MBR; the first
; used partition is the volume.
;
; Included by DOSMAIN.ASM.
;=====================================================================

FATBUF_SIZE     EQU     8192            ; whole-FAT cache (FAT12 only)
XV_UPN          EQU     500h            ; how much of an exFAT volume's
                                        ; up-case table is kept: 0000h to
                                        ; 04FFh, which is every letter a
                                        ; code page has - Latin, Greek and
                                        ; Cyrillic (xv_upcase)

; A diskette's media check (flp_chkmedia), until PMDOS.INC has these
; beside the other FDF_* numbers.  IO\FLOPPY.INC carries the same
; lines, and the guard keeps both right once PMDOS.INC does.
IFNDEF FDF_CHANGED
FDF_CHANGED     EQU     6       ; EDI -> the FAT's first sector or 0 ->
                                ; AH = 0 the same disk, 1 another one,
                                ; 2 none that reads (AL = the status)
FDF_MOUNTED     EQU     7       ; ESI -> the boot sector just mounted
ENDIF

; What the entry an exFAT volume's dir_seek last made was made from
; (EXFAT.INC).  Here because de_getclus, below, asks.
XVK_END         EQU     0               ; the end of the directory
XVK_FREE        EQU     1               ; a deleted entry
XVK_SET         EQU     2               ; a file or directory
XVK_LABEL       EQU     3               ; the volume label
XVK_DOT         EQU     4               ; "." or "..", made up
XVK_OTHER       EQU     5               ; anything else, not to be touched
XVK_NEW         EQU     6               ; entries reserved for a set not
                                        ; written yet

; ONE CLUSTER.  32K, because that is the largest cluster MS-DOS itself
; can produce and this buffer is the ONLY thing deciding which volumes
; will mount: fat_mount refuses a volume whose cluster does not fit,
; and it refuses it as "invalid media type", which reads as a damaged
; disk rather than as a limit of ours.
;
; It was 8192 until v0.32, i.e. 16 sectors, i.e. 8K clusters - and
; every test image in BIN is between 32M and 84M, where FORMAT picks
; 2K and 4K clusters and the ceiling is nowhere in sight.  The first
; real hard disk it ever met was an 850M one, where MS-DOS 6.22 lays
; down 16K clusters because 850M over the 65524-cluster FAT16 limit
; leaves no smaller choice, and PM-DOS called a perfectly good C:
; drive unformatted.  The rule this got wrong: a limit that no test
; disk can reach is not tested by having tests.
CLUSBUF_SIZE    EQU     32768           ; one cluster, up to 64 sectors

; HOW DEEP A PATH MAY BE, and it was 8 until v0.60 for no better
; reason than that eight is a lot of directories to type.  It is not,
; once a PROGRAM is the one assembling the path - and the thing that
; found it was not a deep tree at all:
;
;   DIR \A\B\C\D\E\F\G\H  failed, because DIR appends its own "*.*"
;   and the wildcard IS a component.  Eight directories deep is the
;   last place a user can stand and the first place they cannot look.
;
; It is also exactly where ISO9660 puts a relocated directory - the
; standard allows eight levels and Rock Ridge's CL/RE move the rest -
; so the one filesystem guaranteed to produce a path this long was the
; one this kernel had just learnt to read.
;
; 32 IS A COUNT AND NOT A LENGTH, which is the other half of the fix.
; The real limits on a path here are the sizes of the buffers the API
; promises to fill - 64 bytes for 47h's current directory, 128 for
; 60h's canonical name - and those are now checked where they apply,
; by measuring the rendering rather than by assuming twelve characters
; a component.  A file thirty levels down can be OPENED whatever its
; name renders to; it is only naming it back to a caller that has a
; ceiling, and that ceiling is the caller's own.
MAX_DEPTH       EQU     32              ; nested directories supported
; what rp_lflag (PATH.INC) says of a component, one bit each: its 8.3
; rendering lost something, so only a long name may match it; and it
; holds one of + , ; = [ ], which an 8.3 entry may not, so a long name
; may match it beside the 8.3 one, and a new one needs a long name
RPL_LOSSY       EQU     1
RPL_NO83        EQU     2
MAX_DRIVES      EQU     LASTDRIVE       ; shared with COMMAND.COM
                                        ; (MAX_PHYS, the hard disks the
                                        ; block layer has numbers for, is
                                        ; in PMDOS.INC beside USB_DRV0)
PARK_ROWS       EQU     MAX_DRIVES - LD_DEFAULT ; the letters past P: the
                                        ; scan finds before LASTDRIVE=

; Size of the swappable per-volume state block.  wasm cannot divide by
; a forward-referenced label difference, so this is stated by hand and
; asserted against the real vol_state..vol_state_end span below.
; (MAX_DEPTH 8 -> 32 moved cwd_names from 88 bytes to 352, so this
;  went 8884 -> 9148.  The assert below is what says so out loud.
;  7302h's FSInfo and backup-boot fields took it to 9152, and the free
;  cluster count, fat_nfree and fat_nfgen, to 9160.)
VOL_STATE_SIZE  EQU     9160

; 32-byte directory entry field offsets
DE_NAME         EQU     0
DE_ATTR         EQU     11
DE_CLUSHI       EQU     20              ; high word of cluster (FAT32)
DE_TIME         EQU     22
DE_DATE         EQU     24
DE_CLUSTER      EQU     26
DE_SIZE         EQU     28

; (ATTR_* attribute bits live in PMDOS.INC - shared with programs)

;=====================================================================
; fat_init - the parked per-drive state, out of the arena.
;            Called from dos_entry before anything mounts anything.
;=====================================================================
fat_init:
        pushad
        mov     ebx,LD_DEFAULT * VOL_STATE_SIZE ; more if LASTDRIVE= asks
        call    arena_alloc                     ; (vol_grow)
        jc      fi_none
        mov     [vol_slotp],eax
        mov     dword ptr [vol_slotn],LD_DEFAULT
        mov     edi,eax
        xor     eax,eax
        mov     ecx,(LD_DEFAULT * VOL_STATE_SIZE) / 4
        rep     stosd
        popad
        clc
        ret
fi_none:
        ; Nothing else can run without it - every drive switch copies
        ; through here - so this is fatal rather than degraded.
        mov     esi,OFFSET msgNoVolMem
        call    dword ptr ds:[IOS_PANIC]

;=====================================================================
; vol_grow - EAX = letters the parked states should hold, at most
;            MAX_DRIVES.  CF if the arena has no room, and the table
;            is as it was.  Everything else preserved.
;
; LD_DEFAULT OF THEM AT START, AND MORE ONLY WHEN LASTDRIVE= ASKS
; (2026-11-01) OR THE DISKS HAVE VOLUMES PAST P: (ds_grow, 2026-12-23).
; A state is VOL_STATE_SIZE, nine kilobytes, so Z: for everybody would
; have been ninety more of the arena on every machine for letters most
; never use.  cfg_lastdrv and ds_grow call this, while CONFIG.SYS is
; read and nothing is mounted part-way.
;
; THE FIRST SIXTEEN STAY WHERE THEY ARE and the letters past them get a
; block of their own (vol_slotp2), which is why every slot is found
; through vol_slot.  The first version moved all of them to one bigger
; block and gave the old one back, and that left a 146K hole at the
; bottom of the arena: XMSTEST's block landed in it under LASTDRIVE=Z
; and could not grow there.  A second LASTDRIVE= asking for still more
; moves only the second block, which nothing else is beside yet.
;
; A LETTER PAST vol_slotn HAS NO SLOT, and vol_swap knows it: drv_ceil
; keeps every volume below it, so such a letter never has a drive, and
; the API only ever selects one to find that out.
;=====================================================================
vol_grow:
        pushad
        cmp     eax,MAX_DRIVES
        jbe     vg_capped
        mov     eax,MAX_DRIVES
vg_capped:
        cmp     eax,[vol_slotn]
        jbe     vg_ok
        mov     ebp,eax                         ; EBP = how many in all
        lea     ebx,[eax-LD_DEFAULT]
        imul    ebx,VOL_STATE_SIZE
        call    arena_sysalloc                  ; the kernel's, whoever runs:
        jc      vg_none                         ; -> EAX
        mov     edi,eax
        mov     esi,[vol_slotp2]
        mov     ecx,[vol_slotn]
        sub     ecx,LD_DEFAULT
        imul    ecx,VOL_STATE_SIZE / 4
        rep     movsd                           ; the states there are...
        mov     ecx,ebp
        sub     ecx,[vol_slotn]
        imul    ecx,VOL_STATE_SIZE / 4
        xor     edx,edx
        xchg    eax,edx                         ; EDX = the new block
        rep     stosd                           ; ...and new ones, never mounted
        xchg    edx,[vol_slotp2]                ; EDX = the old one, or 0
        mov     [vol_slotn],ebp
        or      edx,edx
        jz      vg_ok
        call    arena_free
vg_ok:
        popad
        clc
        ret
vg_none:
        popad
        stc
        ret

;---------------------------------------------------------------------
; vol_slot - EAX = a letter below vol_slotn -> EAX = its parked state.
;            Everything else preserved.  The first LD_DEFAULT are in
;            fat_init's block and the rest in vol_grow's.
;---------------------------------------------------------------------
vol_slot:
        cmp     eax,LD_DEFAULT
        jae     vsl_past
        imul    eax,VOL_STATE_SIZE
        add     eax,[vol_slotp]
        ret
vsl_past:
        sub     eax,LD_DEFAULT
        imul    eax,VOL_STATE_SIZE
        add     eax,[vol_slotp2]
        ret

;=====================================================================
; drv_fixletters - how many letters there are, settled once the
;                  machine has started: LASTDRIVE=, or LD_DEFAULT with
;                  no line, never fewer than the drives, and never more
;                  than the current directory array a DOS program reads
;                  has (vdm_cdsn).  From here on a new letter - NET USE,
;                  MOUNT - has to be below it (drv_ceil), as under
;                  MS-DOS a letter past LASTDRIVE is no letter at all.
;                  Everything preserved.
;=====================================================================
drv_fixletters:
        push    eax
        call    ld_count
        cmp     eax,[vdm_cdsn]
        jbe     dfl_fits
        mov     eax,[vdm_cdsn]
dfl_fits:
        mov     [lastdrive_n],eax
        mov     [drv_ceil],eax
        pop     eax
        ret

;=====================================================================
; THE PARTITION SCAN
;
; A drive letter is a VOLUME.  Until 0.26 it was a DISK: logical drive
; 2 meant "BIOS 80h, and whatever the first non-empty partition table
; entry points at".  That was wrong in four ways at once - a second
; primary partition was unreachable, an extended partition was
; invisible, a non-FAT partition was mounted anyway and then failed as
; "invalid media", and a disk whose first entry was the extended
; container mounted the container.
;
; So the table below is built once at boot and every letter after that
; is an index into it.
;
; THE ORDER LETTERS ARE HANDED OUT IS NOT ARBITRARY and it is not the
; order the partitions appear in.  DOS assigned the first primary of
; every disk first, THEN all the logical drives, THEN the remaining
; primaries.  A disk built on a real DOS machine has its volumes
; labelled and its AUTOEXEC written on that assumption, so getting the
; order right is the difference between reading somebody's disk and
; reading somebody's disk with the letters shuffled.
;
; ONE PARTITION GOES FIRST ON ITS DISK: the one the machine started
; from (ds_bootpart).  Started from a second primary, that primary is
; C: and the first one waits with the remaining primaries, after the
; logical drives - MS-DOS 6.22 does the same with the active primary
; (measured 2026-12-23, F51B).  A start from the first primary letters
; that disk as before.  A GPT disk started from its second volume or a
; later one is lettered the same way (ds_gptfirst).
;
; AND ON EVERY OTHER DISK, THE ACTIVE PRIMARY, as MS-DOS 6.22 gives it
; (measured 2026-12-23, LT65): a second disk whose active entry is in
; slot 1 has that partition as its first letter, D: beside a C:.  With
; no entry active, or an active one DOS has no letter for, it is the
; first primary.  A GPT disk has no active entry, and its first volume
; stays first.
;=====================================================================

;---------------------------------------------------------------------
; part_isfat - AL = a partition type byte.  CF clear if it is a FAT
;              volume that should get a letter.
;
; The hidden spellings (11h, 14h, 16h, 1Bh, 1Ch, 1Eh) are deliberately
; absent.  A boot manager sets those to make a volume invisible to the
; DOS that is running, and honouring that is a one-line decision that
; keeps dual-boot disks working the way their owner set them up.
;---------------------------------------------------------------------
part_isfat:
        cmp     al,PT_FAT12
        je      pif_yes
        cmp     al,PT_FAT16S
        je      pif_yes
        cmp     al,PT_FAT16B
        je      pif_yes
        cmp     al,PT_FAT16L
        je      pif_yes
        cmp     al,PT_FAT32
        je      pif_yes
        cmp     al,PT_FAT32L
        je      pif_yes
        stc
        ret
pif_yes:
        clc
        ret

;---------------------------------------------------------------------
; part_isext - AL = type.  CF clear if it is an extended container.
;---------------------------------------------------------------------
part_isext:
        cmp     al,PT_EXTENDED
        je      pie_yes
        cmp     al,PT_EXTENDEDL
        je      pie_yes
        stc
        ret
pie_yes:
        clc
        ret

;---------------------------------------------------------------------
; drv_slot - EBX = the table entry for logical drive AL.  No bounds
;            check; every caller has already made one.
;---------------------------------------------------------------------
drv_slot:
        movzx   ebx,al
        imul    ebx,DRV_LEN
        add     ebx,OFFSET drv_tbl
        ret

;---------------------------------------------------------------------
; drv_add - claim the next free letter.  AL = BIOS drive, AH = type,
;           EDX = start LBA, ECX = sectors, BL = primary index or FFh.
;           CF set if there are no letters left, and drv_lost with it
;           (disk_scan's "past Z:").
;---------------------------------------------------------------------
drv_add:
        push    ebx
        push    edi
        movzx   edi,byte ptr [drv_count]
        cmp     edi,[drv_ceil]                  ; LASTDRIVE=, or the tables
        jae     da_full
        imul    edi,DRV_LEN
        add     edi,OFFSET drv_tbl
        mov     [edi+DRV_BIOS],al
        mov     [edi+DRV_TYPE],ah
        mov     byte ptr [edi+DRV_FLAGS],DRVF_PRESENT
        mov     [edi+DRV_PIDX],bl
        mov     [edi+DRV_START],edx
        mov     [edi+DRV_SECS],ecx
        inc     byte ptr [drv_count]
        pop     edi
        pop     ebx
        clc
        ret
da_full:
        mov     byte ptr [drv_lost],1
        pop     edi
        pop     ebx
        stc
        ret

;=====================================================================
; disk_scan - build drv_tbl.  Called once, from dos_entry, before
;             anything tries to mount anything.
;=====================================================================
disk_scan:
        pushad
        mov     edi,OFFSET drv_tbl              ; a clean table
        xor     eax,eax
        mov     ecx,(MAX_DRIVES * DRV_LEN) / 4
        rep     stosd
        mov     byte ptr [drv_count],0

;--- A: and B: are slots whether or not a drive is behind them -------
; DOS did this too: a machine with one floppy still had a B:, and
; asking for it prompted for a disk rather than saying "invalid drive".
; The mount is deferred, so an empty drive costs nothing until it is
; touched.
        xor     eax,eax
        xor     edx,edx
        xor     ecx,ecx
        mov     bl,0FFh
        call    drv_add
        mov     edi,OFFSET drv_tbl
        or      byte ptr [edi+DRV_FLAGS],DRVF_FLOPPY

        mov     ax,0001h
        xor     edx,edx
        xor     ecx,ecx
        mov     bl,0FFh
        call    drv_add
        mov     edi,OFFSET drv_tbl + DRV_LEN
        or      byte ptr [edi+DRV_FLAGS],DRVF_FLOPPY

        call    ds_bootpart

        ; THE DISKS' LETTERS GO TO Z:, AS MS-DOS 6.22 GIVES THEM, and a
        ; volume past Z: is said once, in 6.22's words, where 6.22 says
        ; it: after "Starting MS-DOS...", before CONFIG.SYS (measured
        ; 2026-12-23, eight disks).  The tables hold P: until they grow
        ; (vol_grow), so the letters past [drv_ceil] wait in ds_parked
        ; and come back once CONFIG.SYS's first walk is done: the tables
        ; grow to the last of them (ds_grow), then they get their
        ; letters (ds_unpark).  A machine with nothing parked grows
        ; nothing.
        push    dword ptr [drv_ceil]
        mov     dword ptr [drv_ceil],MAX_DRIVES
        mov     byte ptr [drv_lost],0
        call    ds_disks
        pop     dword ptr [drv_ceil]
        call    ds_park
        cmp     byte ptr [drv_lost],0
        je      dsk_cds
        mov     esi,OFFSET msgPastZ
        call    dword ptr ds:[IOS_CONSTR]
dsk_cds:
        call    drv_addcds              ; pass 4, as ds_passes ends

        popad
        ret

msgPastZ    db  'WARNING! Logical drives past Z: exist and will be ignored'
            db  13,10,0

;---------------------------------------------------------------------
; ds_park - the letters the scan gave at and past [drv_ceil] taken out
;           of drv_tbl, in order, into ds_parked; drv_count back to the
;           ceiling.  Everything preserved.
; ds_unpark - after CONFIG.SYS's first walk, which reads LASTDRIVE=,
;           and ds_grow (CONFIG.INC config_run): as many of them back
;           as [drv_ceil] now allows, after the letters there are,
;           and the CD-ROMs placed again behind them - the disks'
;           letters first, as 6.22's MSCDEX letters come after them.
;           Once.  Everything preserved.
;
; NOTHING STANDS ON A PARKED LETTER: it is past every letter the boot
; uses (the started volume is C:, F9), the CD-ROMs found the table full
; to the ceiling and took none, and nothing else gives a letter before
; CONFIG.SYS's first walk is done.
;---------------------------------------------------------------------
ds_park:
        pushad
        movzx   ecx,byte ptr [drv_count]
        mov     eax,[drv_ceil]
        sub     ecx,eax                 ; ECX = the rows past it
        jbe     dpk_out                 ; none
        mov     [drv_count],al
        imul    esi,eax,DRV_LEN
        add     esi,OFFSET drv_tbl      ; ESI -> the first of them
        mov     edx,ecx
        cmp     edx,PARK_ROWS           ; at most what ds_parked holds,
        jbe     dpk_fits                ; which is every letter past P:
        mov     edx,PARK_ROWS
dpk_fits:
        mov     [ds_parkn],edx
        imul    ecx,ecx,DRV_LEN         ; ECX = the bytes of all of them
        imul    edx,edx,DRV_LEN         ; EDX = the bytes kept
        push    ecx
        push    esi
        mov     edi,OFFSET ds_parked
        mov     ecx,edx
        rep     movsb
        pop     edi
        pop     ecx
        xor     eax,eax
        rep     stosb                   ; and the table clean past it
dpk_out:
        popad
        ret

ds_unpark:
        pushad
        mov     ecx,[ds_parkn]
        jecxz   dup_out
        mov     dword ptr [ds_parkn],0
        mov     esi,OFFSET ds_parked
        xor     edx,edx                 ; EDX = rows given back
dup_lp:
        movzx   eax,byte ptr [drv_count]
        cmp     eax,[drv_ceil]
        jae     dup_done                ; LASTDRIVE= ends them here
        call    drv_slot                ; EBX = the row at drv_count
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        jnz     dup_done                ; not free after all: stop
        push    ecx
        mov     edi,ebx
        mov     ecx,DRV_LEN
        rep     movsb
        pop     ecx
        inc     byte ptr [drv_count]
        inc     edx
        loop    dup_lp
dup_done:
        or      edx,edx
        jz      dup_out
        call    drv_addcds              ; the CD-ROMs behind them
dup_out:
        popad
        ret

;---------------------------------------------------------------------
; ds_grow - after CONFIG.SYS's first walk and before vdm_cdsgrow sizes
;           the current directory array (CONFIG.INC config_run): the
;           volume states grown to the last letter ds_park holds, and
;           drv_ceil with them, so that ds_unpark gives every parked
;           volume a letter, LASTDRIVE= or not.  Everything preserved.
;
; AS MS-DOS 6.22 LETTERS THEM: every volume to Z: with no LASTDRIVE=,
; and a LASTDRIVE= below the last volume raised to it (LASTDRIVE=S and
; 25 volumes: C: to Z:, measured 2026-12-23).  The letters past the
; last volume still come only from LASTDRIVE=, which has grown the
; tables already when it asks for more.
;
; NOTHING PARKED, NOTHING GROWN: volumes that end at P: or before cost
; nothing more.  No room above 1MB leaves the tables and the ceiling as
; they were, and ds_unpark gives back what fits.
;---------------------------------------------------------------------
ds_grow:
        pushad
        mov     eax,[ds_parkn]
        or      eax,eax
        jz      dsgr_out                ; none parked
        movzx   edx,byte ptr [drv_count]
        add     eax,edx                 ; EAX = the letters with them back
        call    vol_grow                ; (no more than MAX_DRIVES)
        jc      dsgr_out
        mov     eax,[vol_slotn]
        cmp     eax,[drv_ceil]
        jbe     dsgr_out                ; LASTDRIVE= went further
        mov     [drv_ceil],eax
dsgr_out:
        popad
        ret

;---------------------------------------------------------------------
; ds_passes - the hard disks' letters and then the CD-ROMs', in the
;             order DOS gives them out.  Registers are the caller's to
;             have saved.
; ds_disks  - the hard disks' only: passes 1 to 3.
;
; ONE COPY, for disk_scan at boot and disk_rescan after CONFIG.SYS: each
; had the four passes written out, and a pass added to one and not the
; other would letter a machine differently after IDE32=OFF than at boot.
;---------------------------------------------------------------------
ds_passes:
        call    ds_disks
        jmp     drv_addcds

ds_disks:
;--- pass 1: one primary FAT partition on each disk ------------------
; the one the machine started from, on the disk it started from; the
; active one on the others; else the first (ds_primary)
        mov     byte ptr [ds_disk],80h
ds_p1:
        call    ds_primary
        inc     byte ptr [ds_disk]
        cmp     byte ptr [ds_disk],80h + MAX_PHYS
        jb      ds_p1

;--- pass 2: every logical drive, disk by disk -----------------------
        mov     byte ptr [ds_disk],80h
ds_p2:
        call    ds_logicals
        inc     byte ptr [ds_disk]
        cmp     byte ptr [ds_disk],80h + MAX_PHYS
        jb      ds_p2

;--- pass 3: the primaries that pass 1 did not take ------------------
        mov     byte ptr [ds_disk],80h
ds_p3:
        call    ds_restprim
        inc     byte ptr [ds_disk]
        cmp     byte ptr [ds_disk],80h + MAX_PHYS
        jb      ds_p3
        ret

;--- pass 4 (ds_passes, disk_scan): the CD-ROMs, AFTER every hard disk
; has its letter.  Order matters and this is the only place it can be
; got right.  A CD taking a letter in the middle would push every
; partition after it along, so the same machine would name its volumes
; differently depending on whether a drive was plugged in.  Real DOS
; put MSCDEX's letters after the disks for the same reason, and CDROM=
; in CONFIG.SYS moves them further out when the user wants a fixed one.

;=====================================================================
; disk_rescan - the hard disks again, if the scan found no volume on
;               any of them.  Called when CONFIG.SYS has changed how a
;               disk is read.
;
; IDE32=OFF AND IDEDMA=OFF ARE THE ESCAPE HATCHES, AND THEY OPENED ONTO
; NOTHING.  They are for the machine that reads a disk wrongly, and on
; that machine the scan above has already read the partition table
; wrongly, found no volume in it and given out no letter - before
; CONFIG.SYS was opened.  The line then changed how the disk is read
; and nothing looked at the disk again, so the one statement meant for
; that machine could not give it a C:.
;
; ONLY WHEN THERE IS NOTHING TO DISTURB.  A table with a partition in
; it is left exactly as it is: letters that exist are letters something
; may already be standing on.  With none, the passes run as they did at
; boot - and the CD-ROMs step aside first and are placed again after,
; because they were given the letters the disks should have had.
;=====================================================================
disk_rescan:
        pushad
        xor     ebp,ebp
drs_look:
        cmp     ebp,MAX_DRIVES
        jae     drs_go
        mov     eax,ebp
        call    drv_slot
        mov     al,[ebx+DRV_FLAGS]
        test    al,DRVF_PRESENT
        jz      drs_next
        test    al,DRVF_FLOPPY OR DRVF_CDROM OR DRVF_DRIVER OR DRVF_IMAGE OR DRVF_USB
        jz      drs_out                 ; a partition: leave it all alone
drs_next:
        inc     ebp
        jmp     short drs_look

drs_go:
        call    drv_dropcds
        call    ds_bootpart             ; if the first read could not tell
        call    ds_passes
        mov     dword ptr [sec_lba],-1  ; the passes read into sec_buf, and
                                        ; this time a volume is mounted:
                                        ; what it had cached there is gone
drs_out:
        popad
        ret

;---------------------------------------------------------------------
; cd_announce - a line for each CD-ROM drive, saying its letter.  All
;               registers kept.
;
; Called once, AFTER CONFIG.SYS: CDROM= moves the letters and so can
; an IDE statement that finds the hard disks the first scan missed,
; and a letter announced before either would be the wrong one.  It is
; the drive that is announced and not a disc - the letter is there
; with the tray empty.  A machine with no CD-ROM drive says nothing.
;---------------------------------------------------------------------
cd_announce:
        pushad
        xor     ebp,ebp
cda_lp:
        cmp     ebp,MAX_DRIVES
        jae     cda_out
        mov     eax,ebp
        call    drv_slot
        mov     al,[ebx+DRV_FLAGS]
        test    al,DRVF_PRESENT
        jz      cda_next
        test    al,DRVF_CDROM
        jz      cda_next
        test    al,DRVF_IMAGE           ; an .ISO somebody mounted is a
        jnz     cda_next                ; file, not a drive
        mov     eax,ebp
        add     al,'A'
        mov     [msgCdLetter],al
        mov     esi,OFFSET msgCdDrive
        call    dword ptr ds:[IOS_CONSTR]
cda_next:
        inc     ebp
        jmp     short cda_lp
cda_out:
        popad
        ret

msgCdDrive  db  'CD-ROM drive detected as '
msgCdLetter db  'D:',13,10,0
msgBootCd   db  'Cannot find the CD-ROM drive PM-DOS started from',13,10,0

;---------------------------------------------------------------------
; drv_dropcds - take the letters back from the CD-ROMs, and drv_count
;               down to the highest letter still in use.
;
; AND WHATEVER WAS MOUNTED UNDER THEM.  A letter's mount is parked in
; its vol_slots row, keyed by the letter and not by the drive, so a CD
; that had been read before CDROM= moved the drives left its mount
; behind for whichever drive took the letter next - and that drive was
; then read with the first disc's directory and extents.  A start from
; a CD makes this certain rather than possible: the disc is read for
; CONFIG.SYS before CDROM= is.  fat_ok is the first byte of a row.
;---------------------------------------------------------------------
drv_dropcds:
        pushad
        xor     ebp,ebp
ddc_clear:
        cmp     ebp,MAX_DRIVES
        jae     ddc_cleared
        mov     eax,ebp
        call    drv_slot
        test    byte ptr [ebx+DRV_FLAGS],DRVF_CDROM
        jz      ddc_clnext
        mov     byte ptr [ebx+DRV_FLAGS],0
        mov     byte ptr [ebx+DRV_BIOS],0
        cmp     al,[cur_vol]
        jne     ddc_parked
        mov     byte ptr [fat_ok],0     ; the loaded one
        jmp     short ddc_clnext
ddc_parked:
        call    vol_slot
        mov     byte ptr [eax],0        ; a parked one
ddc_clnext:
        inc     ebp
        jmp     short ddc_clear
ddc_cleared:
        ; ...and drv_count with them, or the second pass would start
        ; counting from a high-water mark the cleared slots had set
        xor     ebp,ebp
        xor     edx,edx                 ; EDX = highest present slot + 1
ddc_recount:
        cmp     ebp,MAX_DRIVES
        jae     ddc_recounted
        mov     eax,ebp
        call    drv_slot
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        jz      ddc_rcnext
        lea     edx,[ebp+1]
ddc_rcnext:
        inc     ebp
        jmp     short ddc_recount
ddc_recounted:
        mov     [drv_count],dl
        popad
        ret

;---------------------------------------------------------------------
; drv_addcds - give every ATAPI unit a drive letter.
;
; DRV_BIOS holds the ATAPI UNIT NUMBER rather than a BIOS drive, which
; is what DRVF_CDROM means when fat_mount reads it.  The disc is not
; touched here: a letter exists whether or not there is anything in
; the drive, exactly as A: does, and the mount is deferred until
; somebody looks.
;---------------------------------------------------------------------
; IT IS IDEMPOTENT ON PURPOSE.  disk_scan runs long before CONFIG.SYS
; is read, so CDROM= cannot influence the first pass - it sets
; cd_letter and calls this again.  Clearing the CD slots first is what
; makes the second call place them rather than duplicate them.
drv_addcds:
        pushad
        call    drv_dropcds

        xor     al,al
        xor     ecx,ecx
        call    dword ptr ds:[IOS_CDINFO]       ; ECX = units, valid on CF
        or      ecx,ecx
        jz      dac_none
        mov     [cd_units],cl

        xor     ebp,ebp                         ; EBP = which CD letter, in order
dac_loop:
        cmp     ebp,ecx
        jae     dac_none

        ; CDROM= names the letter the FIRST unit should get; the rest
        ; follow it.  Zero means "wherever the scan reaches".
        movzx   eax,byte ptr [cd_letter]
        or      eax,eax
        jz      dac_next_free
        dec     eax                     ; cd_letter is 1 = A; slots are 0 = A
        add     eax,ebp
        cmp     eax,[drv_ceil]                  ; past LASTDRIVE=: as if
        jae     dac_next_free                   ; taken, not left out
        call    drv_slot                        ; EBX = that slot
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        jnz     dac_next_free                   ; taken: fall back
        mov     byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT OR DRVF_CDROM
        call    dac_unit                        ; EDX = the unit for this letter
        mov     [ebx+DRV_BIOS],dl
        mov     byte ptr [ebx+DRV_TYPE],0
        mov     byte ptr [ebx+DRV_PIDX],0FFh
        mov     dword ptr [ebx+DRV_START],0
        mov     dword ptr [ebx+DRV_SECS],0
        ; drv_count is the high-water mark of letters in use, and a
        ; CDROM= letter can be past it
        movzx   eax,byte ptr [cd_letter]        ; 1 = A, so this is already
        add     eax,ebp                         ; the slot index plus one
        cmp     al,[drv_count]
        jbe     dac_counted
        mov     [drv_count],al
dac_counted:
        jmp     short dac_step

dac_next_free:
        movzx   eax,byte ptr [drv_count]
        cmp     eax,[drv_ceil]
        jae     dac_none
        call    drv_slot
        mov     byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT OR DRVF_CDROM
        call    dac_unit                        ; EDX = the unit for this letter
        mov     [ebx+DRV_BIOS],dl
        mov     byte ptr [ebx+DRV_TYPE],0
        mov     byte ptr [ebx+DRV_PIDX],0FFh
        mov     dword ptr [ebx+DRV_START],0
        mov     dword ptr [ebx+DRV_SECS],0
        inc     byte ptr [drv_count]

dac_step:
        inc     ebp
        jmp     dac_loop
dac_none:
        call    boot_follow                     ; a start from a CD: its letter
        popad
        ret

;---------------------------------------------------------------------
; dac_unit - EBP = which CD-ROM letter, counting from the first ->
;            EDX = the ATAPI unit that gets it.
;
; The drive the machine started from comes first (boot_cd, set by
; boot_find), so that CDROM= in CONFIG.SYS names the start-up disc
; whichever cable it is on, and the rest keep their order behind it.
; With no such drive the units are taken as they were found.
;---------------------------------------------------------------------
dac_unit:
        mov     edx,ebp
        cmp     byte ptr [boot_cd],0FFh
        je      dcu_out
        or      edx,edx
        jnz     dcu_later
        mov     dl,[boot_cd]            ; the first letter: the start-up drive
        ret
dcu_later:
        cmp     dl,[boot_cd]
        ja      dcu_out                 ; behind it: in place
        dec     edx                     ; before it: one along
dcu_out:
        ret

;---------------------------------------------------------------------
; ds_mbr - read sector EBX of [ds_disk] into sec_buf.  CF set if it
;          could not be read or does not end in AA55h.
;
; NOT through disk_read: this runs before any volume is mounted and a
; disk that is not there must be a quiet "no", not a critical-error
; prompt about a drive the user never mentioned.
;---------------------------------------------------------------------
ds_mbr:
        push    eax
        push    ecx
        push    edi
        mov     al,[ds_disk]
        mov     cx,1
        mov     edi,OFFSET sec_buf
        call    dword ptr ds:[IOS_RDBLK]
        jc      dm_out
        cmp     word ptr [sec_buf+1FEh],MBR_SIG
        je      dm_ok
        stc
        jmp     short dm_out
dm_ok:
        clc
dm_out:
        pop     edi
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; ds_primary - give a letter to the primary FAT partition that goes
;              first on [ds_disk], and remember which entry it was:
;
;   on the disk the machine started from, the partition it started
;   from, wherever it is in the table (F9);
;   on every other hard disk, the ACTIVE one (80h, MBRBOOT's test);
;   and with neither, the first in the table.
;
; THE ACTIVE ONE ON THE OTHER DISKS is MS-DOS 6.22's rule, measured
; (2026-12-23, F51B and LT65): a second, third and fourth disk with
; the active entry in slot 0, 1, 2 or 3 each gave that partition the
; disk's first letter, and the first primary waited with the rest.  An
; active entry DOS has no letter for (07h, say) counts as none.  A
; start from a diskette or a CD has no disk it started from, so there
; every hard disk goes by its active entry, 6.22's start from a
; diskette included.
;
; A disk with no partition table at all is not an error: plenty of
; removable media and a few hard disks were formatted as one big
; volume with a BPB in sector 0 and nothing else.  If sector 0 looks
; like a boot sector, the whole disk is the volume.
;---------------------------------------------------------------------
DPR_FIRST       EQU     1               ; ds_primary's ranks: the first
DPR_ACTIVE      EQU     2               ; volume, the active one, and the
DPR_STARTED     EQU     3               ; one the machine started from

ds_primary:
        pushad
        movzx   ebp,byte ptr [ds_disk]
        sub     ebp,80h                         ; the disk's index, kept
        mov     byte ptr [ds_taken+ebp],0FFh    ; in EBP throughout
        mov     dword ptr [ds_extlba+ebp*4],0
        mov     byte ptr [ds_isgpt+ebp],0
        mov     dword ptr [gpt_rdfn],OFFSET gpt_bios

        xor     ebx,ebx
        call    ds_mbr
        jc      dp_super                        ; no table - superfloppy?

        ; A GUID PARTITION TABLE TAKES THE DISK OVER, protective MBR,
        ; hybrid entries and all, when a copy of it checks (GPT.INC)
        call    ds_gptfirst
        jnc     dp_none

        ; THE ACTIVE FLAG COUNTS on every disk but the one started from
        mov     byte ptr [dp_actrank],DPR_ACTIVE
        call    ds_isboot
        jc      dp_act
        mov     byte ptr [dp_actrank],DPR_FIRST ; there it is just a volume
dp_act:
        mov     esi,OFFSET sec_buf + PART_OFF
        xor     ecx,ecx                         ; entry index
        xor     edi,edi                         ; the entry we will take
        mov     bx,00FFh                        ; BL: its number, BH: its
dp_scan:                                        ; rank (DPR_*), 0 = none yet
        mov     al,[esi+PE_TYPE]
        call    part_isext
        jc      dp_notext
        ; A container, not a volume.  Note where it starts - pass 2
        ; walks it - and the first one wins, because DOS only ever
        ; followed one chain per disk.
        cmp     dword ptr [ds_extlba+ebp*4],0
        jne     dp_step
        mov     eax,dword ptr [esi+PE_START]
        mov     [ds_extlba+ebp*4],eax
        jmp     short dp_step
dp_notext:
        call    ds_isstart                      ; the one the machine
        jnc     dp_started                      ; started from, over all
        cmp     bh,DPR_ACTIVE
        jae     dp_step                         ; as good as it gets here
        mov     ah,DPR_FIRST
        cmp     byte ptr [esi+PE_BOOT],80h
        jne     dp_rank
        mov     ah,[dp_actrank]
dp_rank:
        cmp     ah,bh                           ; no better than the one in
        jbe     dp_step                         ; hand: not even looked at
        mov     al,[esi+PE_TYPE]
        call    part_isfat
        jnc     dp_better
        mov     edx,dword ptr [esi+PE_START]    ; 07h, and exFAT inside?
        call    ds_isexfat                      ; (AH kept)
        jc      dp_step
dp_better:
        mov     bh,ah
        jmp     short dp_take
dp_started:
        mov     bh,DPR_STARTED
dp_take:
        mov     bl,cl
        mov     edi,esi
dp_step:
        add     esi,PE_LEN
        inc     ecx
        cmp     ecx,PART_MAX
        jb      dp_scan

        or      edi,edi
        jz      dp_bpbonly                      ; a table with nothing
        mov     [ds_taken+ebp],bl               ; DOS would mount in it
        mov     ah,[edi+PE_TYPE]
        mov     al,[ds_disk]
        mov     edx,dword ptr [edi+PE_START]
        mov     ecx,dword ptr [edi+PE_SECS]
        call    drv_add
        popad
        ret

;--- a signature and a table, but nothing in the table ---------------
; Some media carry both: a boot sector with a real BPB in it AND the
; AA55h that makes a partition table look plausible.  If nothing in
; the table is a volume, sector 0 itself might be one.
dp_bpbonly:
        cmp     dword ptr [ds_extlba+ebp*4],0   ; unless it is all chain
        jne     dp_none
        jmp     short dp_try0

;--- no signature at all: is sector 0 a boot sector? -----------------
; A hard disk formatted as one big volume with no partition table.
; Uncommon on a PC and universal on removable media, and sector 0 has
; already been read by ds_mbr - it just did not end in AA55h, which
; is not a requirement for a boot sector, only for a partition table.
dp_super:
        mov     al,[ds_disk]                    ; ds_mbr may have failed on
        xor     ebx,ebx                         ; the READ rather than the
        mov     cx,1                            ; signature, so ask again
        mov     edi,OFFSET sec_buf
        call    dword ptr ds:[IOS_RDBLK]
        jc      dp_none
dp_try0:
        call    bpb_looks
        jc      dp_none
        mov     al,[ds_disk]
        mov     ah,PT_FAT16B                    ; a plausible label for
        xor     edx,edx                         ; something that has no
        xor     ecx,ecx                         ; type byte anywhere
        mov     bl,0FFh
        call    drv_add
dp_none:
        popad
        ret

;---------------------------------------------------------------------
; ds_bootpart - ds_started = the first sector of the partition the
;               machine started from, or 0 when that is not known.
;               Registers are the caller's to have saved.
;
; NOTHING NEW IS HANDED OVER FOR THIS.  The boot sector the BIOS read is
; still at 0000:7C00 - stage 2 and PMIO.SYS read the BPB there - and its
; hidden-sectors field says where on disk GV_BOOTDRV the volume starts.
;
; THE FIELD IS BELIEVED ONLY WHEN THE DISK AGREES: the sector it names,
; read now, must carry the same BPB.  Memory written over, a start from
; a diskette or a CD, or a BIOS drive number that names another disk in
; this kernel leave ds_started at 0, and every disk is lettered as it
; was before.  Found once, it stays for disk_rescan.
;---------------------------------------------------------------------
ds_bootpart:
        cmp     dword ptr [ds_started],0
        jne     dbp_out
        cmp     byte ptr ds:[GV_CDBOOT],0
        jne     dbp_out
        mov     al,byte ptr ds:[GV_BOOTDRV]
        cmp     al,80h
        jb      dbp_out
        mov     ebx,dword ptr ds:[FL_BPBSEG*16 + BPB_HIDDSEC]
        or      ebx,ebx
        jz      dbp_out
        mov     cx,1
        mov     edi,OFFSET sec_buf
        call    dword ptr ds:[IOS_RDBLK]
        jc      dbp_out
        mov     esi,FL_BPBSEG*16 + BPB_BPS
        mov     edi,OFFSET sec_buf + BPB_BPS
        mov     ecx,BPB_TOTSEC32 + 4 - BPB_BPS  ; through the hidden count
        repe    cmpsb                           ; and the total
        jne     dbp_out
        mov     eax,dword ptr ds:[FL_BPBSEG*16 + BPB_HIDDSEC]
        mov     [ds_started],eax
dbp_out:
        ret

;---------------------------------------------------------------------
; ds_isstart - ESI = an entry of [ds_disk]'s partition table.  CF clear
;              if it is the FAT partition the machine started from.
;---------------------------------------------------------------------
ds_isstart:
        push    eax
        mov     eax,[ds_started]
        or      eax,eax
        jz      dis_no
        cmp     eax,dword ptr [esi+PE_START]
        jne     dis_no
        call    ds_isboot
        jc      dis_no
        mov     al,[esi+PE_TYPE]
        call    part_isfat                      ; CF as the type says
        pop     eax
        ret
dis_no:
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; ds_isboot - CF clear if [ds_disk] is the disk the machine started
;             from: the BIOS's boot drive, unless that was a CD with no
;             emulation, whose drive number the BIOS made up.  A start
;             from a diskette names no hard disk either.  Everything
;             preserved but the flags.
;---------------------------------------------------------------------
ds_isboot:
        cmp     byte ptr ds:[GV_CDBOOT],0
        jne     dib_no
        push    eax
        mov     al,[ds_disk]
        cmp     al,byte ptr ds:[GV_BOOTDRV]
        pop     eax
        jne     dib_no
        clc
        ret
dib_no:
        stc
        ret

;---------------------------------------------------------------------
; ds_logicals - walk [ds_disk]'s extended partition chain.
;
; The chain is a linked list of one-entry partition tables.  Entry 0 of
; each extended boot record describes a logical volume, and entry 1, if
; it is another container, points at the next EBR.
;
; THE TWO START FIELDS ARE RELATIVE TO DIFFERENT THINGS, which is the
; classic way to get this wrong: entry 0's is relative to the EBR that
; holds it, and entry 1's is relative to the FIRST container in the
; chain.  Using one base for both walks off the disk on the second
; logical drive.
;---------------------------------------------------------------------
ds_logicals:
        pushad
        movzx   eax,byte ptr [ds_disk]
        sub     eax,80h
        mov     esi,[ds_extlba+eax*4]           ; the container's base
        or      esi,esi
        jz      dl_done
        mov     edi,esi                         ; EDI = base, ESI = this EBR
        xor     ebp,ebp                         ; a guard against a chain
                                                ; that points at itself
dl_next:
        inc     ebp
        cmp     ebp,MAX_DRIVES + 4              ; more links than we could
        ja      dl_done                         ; ever hand out letters for
        mov     ebx,esi
        call    ds_mbr
        jc      dl_done

        mov     al,[sec_buf+PART_OFF+PE_TYPE]
        call    part_isfat
        jnc     dl_take
        mov     edx,dword ptr [sec_buf+PART_OFF+PE_START]
        add     edx,esi                         ; relative to THIS record
        call    ds_isexfat
        jc      dl_nextlink
dl_take:
        mov     ah,[sec_buf+PART_OFF+PE_TYPE]
        mov     al,[ds_disk]
        mov     edx,dword ptr [sec_buf+PART_OFF+PE_START]
        add     edx,esi                         ; relative to THIS record
        mov     ecx,dword ptr [sec_buf+PART_OFF+PE_SECS]
        mov     bl,0FFh                         ; not a primary
        call    drv_add
        jc      dl_done                         ; out of letters

dl_nextlink:
        mov     al,[sec_buf+PART_OFF+PE_LEN+PE_TYPE]
        call    part_isext
        jc      dl_done
        mov     eax,dword ptr [sec_buf+PART_OFF+PE_LEN+PE_START]
        or      eax,eax
        jz      dl_done
        mov     esi,edi                         ; relative to the FIRST
        add     esi,eax                         ; container, not to this one
        jmp     dl_next
dl_done:
        popad
        ret

;---------------------------------------------------------------------
; ds_restprim - the primary FAT partitions pass 1 left behind.
;---------------------------------------------------------------------
ds_restprim:
        pushad
        xor     ebx,ebx
        call    ds_mbr
        jc      dr_done

        movzx   ebp,byte ptr [ds_disk]
        sub     ebp,80h
        cmp     byte ptr [ds_isgpt+ebp],0
        je      dr_mbr
        call    ds_gptrest
        jmp     short dr_done
dr_mbr:
        mov     bh,[ds_taken+ebp]               ; the one pass 1 claimed
        mov     esi,OFFSET sec_buf + PART_OFF
        xor     ecx,ecx
dr_scan:
        cmp     cl,bh
        je      dr_skip
        mov     al,[esi+PE_TYPE]
        call    part_isfat
        jnc     dr_take
        mov     edx,dword ptr [esi+PE_START]
        call    ds_isexfat
        jc      dr_skip
dr_take:
        mov     ah,[esi+PE_TYPE]
        mov     al,[ds_disk]
        mov     bl,cl
        push    ecx
        mov     edx,dword ptr [esi+PE_START]
        mov     ecx,dword ptr [esi+PE_SECS]
        call    drv_add
        pop     ecx
        jc      dr_done
dr_skip:
        add     esi,PE_LEN
        inc     ecx
        cmp     ecx,PART_MAX
        jb      dr_scan
dr_done:
        popad
        ret

;---------------------------------------------------------------------
; ds_isexfat - AL = an MBR entry's type, EDX = the partition's first
;              sector on [ds_disk].  CF clear if the type is PT_EXFAT
;              and the volume really is exFAT.  Everything preserved.
;---------------------------------------------------------------------
ds_isexfat:
        cmp     al,PT_EXFAT
        jne     dix_no
        push    eax
        mov     dword ptr [gpt_rdfn],OFFSET gpt_bios
        mov     al,[ds_disk]
        call    part_exfat
        pop     eax
        ret
dix_no:
        stc
        ret

;---------------------------------------------------------------------
; ds_gptopen - the GUID partition table of [ds_disk], if it has one
;              that checks (gpt_open).  Everything preserved but flags.
;---------------------------------------------------------------------
ds_gptopen:
        push    eax
        push    ebx
        push    ecx
        mov     dword ptr [gpt_rdfn],OFFSET gpt_bios
        mov     al,[ds_disk]
        push    eax
        call    dword ptr ds:[IOS_DRVPARM]      ; EBX = the disk's sectors
        pop     eax
        mov     ecx,ebx
        jnc     dgo_sized
        xor     ecx,ecx                         ; nobody knows: no backup
dgo_sized:
        call    gpt_open
        pop     ecx
        pop     ebx
        pop     eax
        ret

;---------------------------------------------------------------------
; ds_gptfirst - pass 1 on a GPT disk.  sec_buf holds [ds_disk]'s MBR and
;               EBP is the disk's index.  CF set if it is not a GPT disk
;               after all - no PT_GPT entry, or no copy of the table
;               checks - and the MBR is to be read as it stands.  Clear
;               when it is one: the first volume has its letter, and the
;               rest have to wait for pass 3, like any disk's.
;
; OR THE VOLUME THE MACHINE STARTED FROM, on the disk it started from,
; as ds_primary takes a started primary on an MBR disk (F9): MBRBOOT
; starts the first entry with the legacy BIOS bootable bit, which need
; not be the first volume, and ds_started (ds_bootpart, believed only
; when the disk agrees) says where it begins.  The first volume then
; waits with the rest.  There is no MS-DOS to measure this against:
; 6.22 reads no GPT.
;
; NO LOGICAL DRIVES, so pass 2 has nothing here: ds_extlba stays zero.
;---------------------------------------------------------------------
ds_gptfirst:
        call    mbr_hasgpt
        jc      dgf_out
        pushad
        call    ds_gptopen
        jc      dgf_no
        mov     byte ptr [ds_isgpt+ebp],1
        mov     dword ptr [ds_gtaken+ebp*4],-1
        push    ebp
        call    ds_gptstart             ; -> EBP = the slot to look from
        call    gpt_next                ; -> EBP = the slot, AH EDX ECX
        mov     ebx,ebp
        pop     ebp
        jc      dgf_yes                 ; a GPT disk with nothing for us
        mov     [ds_gtaken+ebp*4],ebx
        mov     al,[ds_disk]
        cmp     ebx,0FEh                ; DRV_PIDX: the slot, as far as a
        jbe     dgf_pidx                ; byte goes
        mov     bl,0FEh
dgf_pidx:
        call    drv_add
dgf_yes:
        popad
        clc
        ret
dgf_no:
        popad
        stc
dgf_out:
        ret

;---------------------------------------------------------------------
; ds_gptstart - EBP = the slot of the lettered volume that begins at
;               ds_started, on the disk the machine started from; 0
;               anywhere else, or when no volume there does.  The table
;               is the one ds_gptopen just opened.  Everything else
;               preserved.
;---------------------------------------------------------------------
ds_gptstart:
        push    eax
        push    ecx
        push    edx
        xor     ebp,ebp
        cmp     dword ptr [ds_started],0
        je      dgs_out
        call    ds_isboot
        jc      dgs_out
dgs_lp:
        call    gpt_next                ; -> EBP, and EDX = where it begins
        jc      dgs_none
        cmp     edx,[ds_started]
        je      dgs_out
        inc     ebp
        jmp     short dgs_lp
dgs_none:
        xor     ebp,ebp                 ; not here after all: the first
dgs_out:
        pop     edx
        pop     ecx
        pop     eax
        ret

;---------------------------------------------------------------------
; ds_gptrest - pass 3 on a GPT disk: every lettered volume but the one
;              pass 1 took.  EBP = the disk's index.
;
; THE TABLE IS OPENED AGAIN, and has to be: pass 1 went on to the other
; disks, and gpt_* now describe the last one it read.
;---------------------------------------------------------------------
ds_gptrest:
        pushad
        mov     eax,[ds_gtaken+ebp*4]
        mov     [dgr_taken],eax
        call    ds_gptopen
        jc      dgr_out
        xor     ebp,ebp
dgr_lp:
        call    gpt_next
        jc      dgr_out
        cmp     ebp,[dgr_taken]
        je      dgr_step
        mov     al,[ds_disk]
        mov     ebx,ebp
        cmp     ebx,0FEh
        jbe     dgr_pidx
        mov     bl,0FEh
dgr_pidx:
        call    drv_add
        jc      dgr_out                 ; out of letters
dgr_step:
        inc     ebp
        jmp     short dgr_lp
dgr_out:
        popad
        ret

dgr_taken   dd  0

;---------------------------------------------------------------------
; fm_scale - EAX = a count of the volume's LOGICAL sectors -> EAX = the
;            same count in 512-byte units.  CF if it no longer fits in
;            32 bits, which a BPB can ask for and no disk here can hold.
;            Everything else preserved.
;---------------------------------------------------------------------
fm_scale:
        push    ecx
        push    edx
        mov     edx,eax
        movzx   ecx,byte ptr [fat_lshift]
        shl     eax,cl
        push    eax
        shr     eax,cl                  ; shifted back, it must be what
        cmp     eax,edx                 ; went in or bits fell off the top
        pop     eax
        pop     edx
        pop     ecx
        je      fsc_ok
        stc
        ret
fsc_ok:
        clc
        ret

;---------------------------------------------------------------------
; vol_lgeom - the loaded volume in a PROGRAM's units.
;             -> EAX = sectors per cluster, ECX = bytes per sector,
;                     EDX = the logical-sector shift (0 for 512).
;
; The one place the conversion back out of 512-byte units is written
; down, so that 36h, 1Bh, 7302h and 7303h cannot disagree about what
; a sector on this volume is.  Their product is the cluster size in
; bytes either way; what changes is which of the two a program sees
; as the sector, and it should see the one the BPB says.
;---------------------------------------------------------------------
vol_lgeom:
        movzx   edx,byte ptr [fat_lshift]
        push    edx
        mov     ecx,edx
        mov     eax,[fat_spc]
        shr     eax,cl
        mov     edx,512
        shl     edx,cl
        mov     ecx,edx
        pop     edx
        ret

;---------------------------------------------------------------------
; bpb_looks - does sec_buf hold something that could be a boot sector?
;             CF clear if so.
;
; Three tests, and they are the ones DOS itself used.  A jump
; instruction at the front, because that is what makes it bootable and
; nothing else starts EBh or E9h by accident; a sector size that is a
; power of two in the legal range; and a non-zero cluster size.  The
; AA55h signature is NOT one of them - plenty of perfectly good
; non-bootable DOS floppies do not have it.
;---------------------------------------------------------------------
bpb_looks:
        push    eax
        mov     al,[sec_buf+BPB_JMP]
        cmp     al,0EBh
        je      bl_jmp
        cmp     al,0E9h
        jne     bl_no
bl_jmp:
        movzx   eax,word ptr [sec_buf+BPB_BPS]
        cmp     eax,128
        jb      bl_no
        cmp     eax,4096
        ja      bl_no
        push    edx                             ; a power of two, so that
        mov     edx,eax                         ; "512" is not the only
        dec     edx                             ; thing this accepts and a
        and     edx,eax                         ; corrupt field is still
        pop     edx                             ; rejected
        jnz     bl_no
        cmp     byte ptr [sec_buf+BPB_SPC],0
        je      bl_no
        pop     eax
        clc
        ret
bl_no:
        pop     eax
        stc
        ret

;=====================================================================
; fat_mount - mount logical drive [cur_vol] into the loaded state
;             block, using the volume table entry for it.  CF on
;             failure.
;=====================================================================
fat_mount:
        pushad
fm_start:
        call    xv_release              ; an exFAT volume's table, if it was one
        mov     byte ptr [fat_ok],0
        mov     byte ptr [vol_vf],0             ; until vfl_mounted says so
        mov     dword ptr [sec_lba],-1          ; sec_buf is about to hold
                                                ; the boot sector, and a
                                                ; mount that fails leaves it
        mov     dword ptr [clusbuf_clus],-1
        mov     dword ptr [fatsec_lba],-1
        mov     byte ptr [fatsec_dirty],0
        mov     byte ptr [fat12_dirty],0
        mov     dword ptr [fat_hint],2
        mov     dword ptr [fat_nfree],-1        ; a new FAT, not yet counted
        inc     dword ptr [rcy_wgen]            ; ...and a disk delete
                                                ; protection knows nothing of
        mov     dword ptr [fat_active],0
        mov     byte ptr [fat_lshift],0         ; a DOS 1 floppy has no BPB
        mov     word ptr [fat_fsinfo],0FFFFh    ; to say otherwise, and
        mov     word ptr [fat_bkboot],0FFFFh    ; neither has a CD

;--- where this letter lives -----------------------------------------
        mov     al,[cur_vol]
        cmp     al,MAX_DRIVES
        jae     fm_nodrive
        movzx   ecx,al                  ; a new try: fm_fail's note goes
        btr     dword ptr [fm_badvol],ecx
        call    drv_slot
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        jz      fm_nodrive

        ; A NETWORK DRIVE is not a disk at all.  NET USE (21h/F1h AL=27h)
        ; marked its row with NET_DRV_TYPE and the redirector driver holds
        ; the live SMB session; there is no boot record to read and no FAT
        ; to lay out, so "mounting" it is just saying which filesystem it
        ; is.  vol_fs = FS_NET sends every file branch to NETFS.INC.
        cmp     byte ptr [ebx+DRV_TYPE],NET_DRV_TYPE
        jne     fm_notnet
        mov     byte ptr [vol_fs],FS_NET
        mov     byte ptr [fat_drive],NET_DRV_TYPE
        mov     dword ptr [cwd_cnt],0           ; the root: the share's own
        mov     dword ptr [cwd_clus],0          ; is the driver's (REDIR_CHDIR)
        mov     byte ptr [fat_ok],1
        popad
        clc
        ret
fm_notnet:

        ; A CD-ROM is not a partition on a disk and there is no boot
        ; record to read.  DRV_BIOS names the ATAPI unit; ISO9660.INC
        ; does the rest and sets fat_ok itself.
        test    byte ptr [ebx+DRV_FLAGS],DRVF_CDROM
        jnz     fm_optical

        ; A MOUNTED IMAGE FILE MAY BE EITHER, and only the file knows
        ; which: an .ISO holds a filesystem of 2048-byte blocks and
        ; goes down the same path a disc does, an .IMG holds a FAT
        ; volume and goes down the ordinary one.  img_mount decided
        ; this by looking at the contents when it mounted the file;
        ; all that is left here is to ask which answer it got.
        test    byte ptr [ebx+DRV_FLAGS],DRVF_IMAGE
        jz      fm_notcd
        mov     al,[ebx+DRV_BIOS]
        call    img_isiso
        jc      fm_notcd
fm_optical:
        mov     al,[ebx+DRV_BIOS]
        mov     [fat_drive],al
        mov     byte ptr [vol_fs],FS_ISO
        call    iso_mount
        jc      fm_nodrive
        call    iso_volstate            ; the figures 36h and 1Ah want
        mov     byte ptr [fat_ok],1
        popad
        clc
        ret
fm_notcd:
        mov     byte ptr [vol_fs],FS_FAT
        mov     al,[ebx+DRV_BIOS]
        mov     [fat_drive],al

        ; A DISKETTE IS MOUNTED FROM NOTHING: the geometry FDF_SETGEO
        ; gave the block layer for the last disk is the BIOS's to say
        ; again, until this disk's boot sector says otherwise.  Without
        ; it a disk whose BPB fails the checks below was read with the
        ; previous disk's tracks.  Any other drive number is refused by
        ; IOS_FLOPPY, harmlessly, which is cheaper than asking first.
        push    eax
        mov     ah,FDF_FORGET
        call    dword ptr ds:[IOS_FLOPPY]
        pop     eax

        ; A USB LETTER HAS NO FIXED PLACE ON ITS DISK: the disk in the
        ; slot now says where the volume is (usb_locate, USBDRV.INC),
        ; and reading its sector 0 is the first access, so an empty
        ; slot raises its critical error here and nowhere else.
        test    byte ptr [ebx+DRV_FLAGS],DRVF_USB
        jz      fm_placed
        call    usb_locate
        jc      fm_iofail
fm_placed:
        mov     eax,[ebx+DRV_START]
        mov     [fat_partlba],eax
        mov     eax,[ebx+DRV_SECS]
        mov     [fat_partsecs],eax

;--- volume boot record ----------------------------------------------
        mov     ebx,[fat_partlba]
        mov     edi,OFFSET sec_buf
        call    vol_rd1
        jc      fm_iofail

        ; and a diskette's is kept, for flp_chkmedia to know it by -
        ; and a 06h this read met is the change being mounted for, and
        ; spent.  AL is still the drive; IOS_FLOPPY refuses any other.
        mov     ah,FDF_MOUNTED
        mov     esi,OFFSET sec_buf
        call    dword ptr ds:[IOS_FLOPPY]

;--- or no BPB at all, because it is exFAT ---------------------------
; Its boot sector is zero where a BPB would be, and says so in the
; name field.  EXFAT.INC lays it out in FAT32's shape.
        cmp     dword ptr [sec_buf+XFB_NAME],'AFXE'
        jne     fm_notex
        cmp     dword ptr [sec_buf+XFB_NAME+4],'   T'
        jne     fm_notex
        call    xv_mount
        jnc     fm_exok
        cmp     byte ptr [xv_why],0
        jne     fm_iofail
        jmp     fm_fail
fm_exok:
        mov     dword ptr [sec_lba],-1
        call    ctx_root
        mov     dword ptr [cwd_cnt],0
        mov     dword ptr [cwd_clus],0
        mov     byte ptr [fat_ok],1
        popad
        clc
        ret
fm_notex:

;--- pull the BPB apart ----------------------------------------------
; Sector size first.  1024, 2048 and 4096 are LOGICAL sector sizes as
; far as this kernel is concerned, and that is what they are on every
; disk it can reach: the block layer, the cache, INT 13h and the ATA
; driver all move 512-byte sectors, and a FAT volume formatted with
; 2048-byte ones on such a disk is simply a volume whose every count
; is in fours.  So the BPB is converted ONCE, here - cluster size,
; reserved area, FAT length, total and root directory all multiplied
; out into 512-byte units - and nothing after this line learns that
; the volume was ever different.  The few calls that speak sectors to
; a PROGRAM (36h, 1Bh/1Ch, 25h/26h, 7302h, 7303h, 7305h) divide back
; out through fat_lshift, because a program reading this volume's
; sector 5 means the fifth 2048-byte sector and not the fifth 512.
;
; Until v0.60 anything but 512 was refused.  What that left was the
; honest case of a PHYSICAL sector that is not 512 bytes - an optical
; or magneto-optical drive whose unit of transfer is 2048 - and that
; still is not reachable here: nothing in the block layer asks a
; device its sector size, because nothing on a PC-standard bus
; answers with anything else.
        mov     byte ptr [fat_lshift],0
        mov     byte ptr [fm_hasbpb],1
        movzx   eax,word ptr [sec_buf+BPB_BPS]
        xor     ecx,ecx
fm_bpslp:
        cmp     eax,512
        je      fm_bpsok
        test    eax,1                   ; a power of two, halved down to
        jnz     fm_nobpb                ; 512 in at most three steps
        shr     eax,1
        inc     ecx
        cmp     ecx,3
        jbe     fm_bpslp
        jmp     fm_nobpb                ; bigger than 4096, or not a power
fm_bpsok:                               ; of two at all
        mov     [fat_lshift],cl

        movzx   eax,byte ptr [sec_buf+BPB_SPC]  ; sectors per cluster
        or      eax,eax
        jz      fm_nobpb
        call    fm_scale
        jc      fm_fail
        cmp     eax,CLUSBUF_SIZE / 512
        ja      fm_fail
        mov     [fat_spc],eax

        movzx   eax,word ptr [sec_buf+BPB_RSVD] ; reserved sectors
        or      eax,eax                         ; at least the boot sector
        jz      fm_nobpb
        call    fm_scale
        jc      fm_fail
        mov     [fat_rsvd],eax

        movzx   ecx,byte ptr [sec_buf+BPB_NFATS]
        or      ecx,ecx
        jz      fm_nobpb
        cmp     ecx,4                           ; nobody ever shipped more
        ja      fm_nobpb
        mov     [fat_nfats],ecx

        movzx   eax,word ptr [sec_buf+BPB_ROOTENT]
        mov     [fat_rootent],eax

        mov     al,[sec_buf+BPB_MEDIA]
        mov     [fat_media],al

        movzx   eax,word ptr [sec_buf+BPB_SPF16]
        or      eax,eax
        jnz     fm_havespf
        mov     eax,dword ptr [sec_buf+BPB_SPF32]
        or      eax,eax
        jz      fm_nobpb
fm_havespf:
        call    fm_scale
        jc      fm_fail
        mov     [fat_spf],eax

        movzx   ecx,word ptr [sec_buf+BPB_TOTSEC16]
        or      ecx,ecx
        jnz     fm_havetot
        mov     ecx,dword ptr [sec_buf+BPB_TOTSEC32]
        or      ecx,ecx
        jz      fm_nobpb
fm_havetot:
        mov     eax,ecx
        call    fm_scale
        jc      fm_fail
        mov     ecx,eax
        ; A BPB may describe MORE sectors than the partition entry says
        ; it has, and one of the two is lying.  Believe the smaller: a
        ; volume that reads past its own partition reads the next one.
        mov     eax,[fat_partsecs]
        or      eax,eax
        jz      fm_havetot2
        cmp     ecx,eax
        jbe     fm_havetot2
        mov     ecx,eax
fm_havetot2:
        mov     [fat_totsec],ecx

fm_layout:
;--- a diskette's geometry is the DISK's, not the drive's ------------
; The block layer turns a sector number into a cylinder, a head and a
; sector with figures it had from the BIOS, and a real BIOS describes
; the drive: eighteen sectors a track for a 1.44M drive with a 720K
; disk in it.  The boot sector says what the disk is.  It is only
; taken at its word when the three figures agree with each other - so
; many sectors a track, on so many sides, making a whole number of
; tracks - and a disk that reached here through fm_nobpb has no such
; figures and is left to the BIOS.
        cmp     byte ptr [fat_drive],2
        jae     fm_geodone
        cmp     dword ptr [fat_partlba],0
        jne     fm_geodone
        mov     al,[cur_vol]
        call    drv_slot
        test    byte ptr [ebx+DRV_FLAGS],DRVF_DRIVER OR DRVF_IMAGE OR DRVF_CDROM
        jnz     fm_geodone
        cmp     byte ptr [fm_hasbpb],0
        je      fm_geodone
        cmp     byte ptr [fat_lshift],0
        jne     fm_geodone
        movzx   ecx,word ptr [sec_buf+BPB_SECPERTRK]
        movzx   ebx,word ptr [sec_buf+BPB_NUMHEADS]
        mov     eax,ecx
        imul    eax,ebx
        or      eax,eax
        jz      fm_geodone
        push    ecx
        mov     ecx,eax
        mov     eax,[fat_totsec]
        xor     edx,edx
        div     ecx
        pop     ecx
        or      edx,edx
        jnz     fm_geodone              ; not a whole number of tracks
        cmp     eax,40
        jb      fm_geodone
        cmp     eax,84
        ja      fm_geodone
        mov     edx,ebx
        mov     ebx,[fat_totsec]
        mov     al,[fat_drive]
        mov     ah,FDF_SETGEO
        call    dword ptr ds:[IOS_FLOPPY]
fm_geodone:

;--- derived layout (all LBAs absolute, partition folded in) ---------
        mov     eax,[fat_rsvd]
        add     eax,[fat_partlba]
        mov     [fat_fatlba],eax

        mov     eax,[fat_nfats]
        imul    eax,[fat_spf]
        add     eax,[fat_fatlba]
        mov     [fat_rootlba],eax       ; root area (FAT12/16)

        ; Root DIRECTORY SECTORS, rounded up, which is the specified
        ; arithmetic and not the same as rootent/16 when the count is
        ; not a multiple of sixteen.  A 1.2M floppy has 224 entries and
        ; divides exactly; a hand-formatted volume need not.
        ;
        ; Rounded up to a LOGICAL sector, which is the unit the root
        ; area is allocated in: 20 entries on a 2048-byte-sector volume
        ; are one sector of 64 slots, not two 512-byte ones, and the
        ; data area starts after all of it.
        mov     eax,[fat_rootent]
        shl     eax,5                   ; bytes
        movzx   ecx,byte ptr [fat_lshift]
        mov     edx,512
        shl     edx,cl                  ; bytes in a logical sector
        dec     edx
        add     eax,edx
        add     cl,9
        shr     eax,cl                  ; logical sectors, rounded up
        sub     cl,9
        shl     eax,cl                  ; ...as 512-byte units
        add     eax,[fat_rootlba]
        mov     [fat_datalba],eax

        ; total clusters = (volume sectors - overhead) / spc
        mov     eax,[fat_totsec]
        add     eax,[fat_partlba]
        sub     eax,[fat_datalba]
        jbe     fm_fail
        xor     edx,edx
        div     dword ptr [fat_spc]
        mov     [fat_totclus],eax

;--- pick the FAT flavour by cluster count (the MS rule) --------------
; BY COUNT, never by the type string at 36h or 52h.  Those are a
; comment: FORMAT wrote "FAT16   " into volumes that are FAT12 by this
; rule, and every implementation that trusted them has misread a disk
; sooner or later.  The partition type byte is no better - a 32MB
; FAT12 volume in an 06h partition is legal and exists.
        cmp     eax,4085
        jb      fm_is12
        cmp     eax,65525
        jb      fm_is16

        mov     byte ptr [fat_type],32
        mov     dword ptr [fat_eoc],0FFFFFF8h
        mov     dword ptr [fat_eocv],0FFFFFFFh
        mov     eax,dword ptr [sec_buf+BPB_ROOTCLUS]
        cmp     eax,2                   ; a root below cluster 2 is not a
        jb      fm_fail                 ; root, it is a corrupt field
        mov     [fat_rootclus],eax
        mov     ax,word ptr [sec_buf+BPB_FSINFO]        ; for 7302h, as
        mov     [fat_fsinfo],ax                         ; the BPB has them
        mov     ax,word ptr [sec_buf+BPB_BKBOOT]
        mov     [fat_bkboot],ax

        ; MIRRORING.  With bit 7 of ExtFlags set, only one FAT is live
        ; and the others are stale by the volume's own instruction -
        ; writing all of them would overwrite copies something else is
        ; keeping deliberately.
        movzx   eax,word ptr [sec_buf+BPB_EXTFLAGS]
        test    eax,EXTF_NOMIRROR
        jz      fm_typed
        and     eax,EXTF_ACTIVE
        cmp     eax,[fat_nfats]
        jae     fm_fail                 ; "the live one is number 5 of 2"
        inc     eax                     ; stored +1: see fat_rdcopy
        mov     [fat_active],eax
        jmp     short fm_typed

fm_is16:
        mov     byte ptr [fat_type],16
        mov     dword ptr [fat_eoc],0FFF8h
        mov     dword ptr [fat_eocv],0FFFFh
        jmp     short fm_typed

fm_is12:
        mov     byte ptr [fat_type],12
        mov     dword ptr [fat_eoc],0FF8h
        mov     dword ptr [fat_eocv],0FFFh
        mov     eax,[fat_spf]
        cmp     eax,FATBUF_SIZE / 512   ; whole-FAT cache must fit
        ja      fm_fail

        ; cache the first FAT copy whole
        call    fat12_load
        jc      fm_iofail
fm_typed:
        ; NO MORE CLUSTERS THAN THE FAT HAS ENTRIES FOR.  MS-DOS 6.22's
        ; FORMAT makes FAT16 volumes, at 0.41% of sizes, whose FAT is a
        ; sector short of the data area: at 32,865 sectors 8,192
        ; clusters of data and 8,190 the FAT can number, which is what
        ; 6.22 and its CHKDSK count (measured, FAT44.TXT).  The type
        ; stays the data area's, as MS-DOS takes it; the clusters used
        ; are the ones with entries.  Until 2026-12-21 the last two
        ; counted here, 21h/36h said 8,192, and their entries were the
        ; first ones of the sector past the FAT - the second FAT's, or
        ; the root's.
        mov     eax,[fat_spf]           ; 512-byte sectors (fm_scale)
        mov     ecx,512 * 8
        mul     ecx                     ; EDX:EAX = the FAT's bits
        movzx   ecx,byte ptr [fat_type] ; 12, 16 or 32 to an entry
        cmp     edx,ecx
        jae     fm_capped               ; more entries than 32 bits number
        div     ecx                     ; EAX = the FAT's entries
        sub     eax,2                   ; 0 and 1 are not clusters
        jbe     fm_fail
        cmp     eax,[fat_totclus]
        jae     fm_capped
        mov     [fat_totclus],eax
fm_capped:
        call    fat_checkmedia
        jc      fm_fail
        call    vfl_mounted                     ; and the clean-shutdown bit,
                                                ; out of the same sector

        mov     dword ptr [sec_lba],-1          ; dir cache is empty
        call    ctx_root
        mov     dword ptr [cwd_cnt],0           ; back to the root
        mov     dword ptr [cwd_clus],0
        mov     byte ptr [fat_ok],1
        popad
        clc
        ret
;=====================================================================
; No usable BPB.
;
; A DOS 1.x floppy has none at all - the boot sector is code and an OEM
; string and nothing else - and the media descriptor byte in FAT[0] is
; the ENTIRE description of the format.  Four formats were ever made
; that way and all four are in the table below.
;
; Only floppies get this treatment.  A hard disk with no readable BPB
; is not a 1982 diskette, it is a disk that should not be guessed at.
;=====================================================================
fm_nobpb:
        cmp     byte ptr [fat_drive],80h
        jae     fm_fail
        mov     byte ptr [fm_hasbpb],0

        mov     ebx,[fat_partlba]               ; FAT[0] - every one of
        inc     ebx                             ; these formats puts the
        mov     edi,OFFSET sec_buf              ; first FAT at sector 1
        call    vol_rd1
        jc      fm_iofail

        mov     al,[sec_buf]
        mov     esi,OFFSET fm_media_tbl
        mov     ecx,FM_MEDIA_N
fm_mlook:
        cmp     al,[esi]
        je      fm_mfound
        add     esi,8
        loop    fm_mlook
        jmp     fm_fail

fm_mfound:
        mov     [fat_media],al
        movzx   eax,byte ptr [esi+1]
        mov     [fat_spc],eax
        movzx   eax,word ptr [esi+2]
        mov     [fat_rootent],eax
        movzx   eax,word ptr [esi+4]
        mov     [fat_spf],eax
        movzx   eax,word ptr [esi+6]
        mov     [fat_totsec],eax
        mov     dword ptr [fat_rsvd],1
        mov     dword ptr [fat_nfats],2
        jmp     fm_layout

;--- media byte, sectors/cluster, root entries, sectors/FAT, total ---
; The 8-sector formats are DOS 1.0 and 1.1; the 9-sector ones are DOS
; 2.0, which also introduced the BPB - so a 9-sector disk reaching
; here was formatted by something that wrote the media byte and not
; the block, which happened.
FM_MEDIA_N      EQU     4
fm_media_tbl:
        db  MEDIA_FE, 1
        dw  64, 1, 320                  ; 160K, one side, 8 sectors
        db  MEDIA_FF, 2
        dw  112, 1, 640                 ; 320K, two sides, 8 sectors
        db  MEDIA_FC, 1
        dw  64, 2, 360                  ; 180K, one side, 9 sectors
        db  MEDIA_FD, 2
        dw  112, 2, 720                 ; 360K, two sides, 9 sectors

fm_hasbpb   db  0                       ; sec_buf holds a boot sector with
                                        ; a BPB in it, for fm_layout
fm_badvol   dd  0                       ; a bit a letter: its last mount
                                        ; found no file system, and the
                                        ; question was answered Fail
                                        ; (fm_fail); a new try clears it

;=====================================================================
; fat_checkmedia - is FAT[0] the shape a FAT[0] has to be?
;
; The low byte of the first FAT entry repeats the media descriptor and
; the rest of the entry is all ones.  This is the oldest integrity
; check in the system, and the point of doing it here is that the
; partition scan can hand us a volume whose TYPE BYTE says FAT and
; whose contents are anything at all.
;
; DELIBERATELY LOOSE: it checks the byte is in F0h-FFh, not that it
; equals the BPB's.  A strict comparison rejects real disks - media
; bytes get out of step when a volume is imaged, resized or copied
; sector-by-sector onto different geometry, and DOS itself read those
; disks quite happily.  The loose form still catches the case that
; matters, which is a partition that is not a FAT volume at all.
;=====================================================================
fat_checkmedia:
        push    eax
        push    ebx
        push    ecx
        push    edi
        cmp     byte ptr [fat_type],12
        jne     fcm_read
        mov     al,[fat_buf]                    ; FAT12 is cached whole
        jmp     short fcm_test
fcm_read:
        mov     ebx,[fat_fatlba]
        call    fat_rdcopy                      ; the live copy, which is the
                                                ; one vfl_mounted wants next
        mov     edi,OFFSET clus_buf             ; scratch: the cluster
        call    vol_rd1                         ; cache is invalid anyway
        jc      fcm_bad
        mov     al,[clus_buf]
fcm_test:
        cmp     al,0F0h
        jb      fcm_bad
        pop     edi
        pop     ecx
        pop     ebx
        pop     eax
        clc
        ret
fcm_bad:
        pop     edi
        pop     ecx
        pop     ebx
        pop     eax
        stc
        ret

;--- a letter with no volume behind it.  Not a media error and not
;--- worth a prompt: "invalid drive specification" is the answer, and
;--- it comes from the caller seeing CF.
fm_nodrive:
        popad
        stc
        ret

;--- the sectors read perfectly and none of it is a filesystem.  DOS
;--- called that a critical error of its own - "Invalid media type
;--- reading drive A" - and it is the honest answer for a disk that
;--- has never been formatted, which until now was indistinguishable
;--- from one with nothing on it.  Retry means the user has changed
;--- disks, so the whole mount starts again.
fm_fail:
        mov     al,[fat_drive]
        call    crit_media
        cmp     al,CERR_RETRY
        je      fm_start
        ; FAIL IS NOTED, for the letter (fm_badvol): the drive is there
        ; and FORMAT never made a volume on it, which MS-DOS 6.22 answers
        ; in words of its own - 4Eh 18, not "invalid drive" (PATH.INC,
        ; rc_mntfail), and 6900h 5 with no second question (fn69).  A
        ; fixed disk's partition only (vol_fixed): a diskette is 3 as
        ; before, and its next try may find no diskette at all.
        mov     al,[cur_vol]
        call    vol_fixed
        jc      fm_iofail
        movzx   eax,al
        bts     dword ptr [fm_badvol],eax

;--- ...whereas a transfer that FAILED has already been through
;--- INT 24h on its own account; asking twice about one disk is how
;--- you teach people to stop reading the screen.
fm_iofail:
        popad
        stc
        ret

;=====================================================================
; fat_freecount - EAX = the loaded volume's free clusters, all 32 bits
;                 of the answer.  36h then squeezes that into a 16-bit
;                 register and saturates; 7303h does not have to, and
;                 that is the whole reason this came out of fn36.
;
; THE COUNT IS KEPT, the way MS-DOS keeps one in the DPB (2026-11-28).
; It used to be a walk of the whole FAT every time, and delete
; protection asks for it on every file it keeps: DELTREE of 476 files
; read the FAT 476 times, which on a 486 was most of fifteen minutes.
; Now the walk is made once per mount and fat_setnext moves the number
; whenever an entry goes from free to used or back.  What a walk can
; not see coming makes it count again:
;   - a mount (fat_mount) and vol_forget, which is what INT 26h, INT
;     13h from a DOS box and 440Dh writes end in, and what every volume
;     goes through when Windows hands the disks back (park_remount)
;   - a raw write through F1h, which drops cached sectors but does not
;     forget a volume: it moves fat_nfepoch, and a count made before
;     that is not believed
; A walk that met a read error is not kept: fat_next calls such an
; entry the end of a chain, so the count would be short.
;=====================================================================
fat_freecount:
        ; A CD HAS NO FREE SPACE AND NO FAT TO COUNT IT IN, and this is
        ; where saying so matters rather than being pedantry: the walk
        ; below reads the FAT through disk_read, which addresses
        ; fat_drive - and on an ISO volume fat_drive is an ATAPI unit
        ; number, so unit 0 went out as BIOS drive 0 and DIR ended with
        ; "Not ready reading drive A" on a machine with an empty floppy
        ; drive.  The listing above it was correct; only the free-space
        ; line at the bottom was reaching for the wrong device.
        cmp     byte ptr [vol_fs],FS_ISO
        jne     fct_fat
        xor     eax,eax
        ret
fct_fat:
        cmp     byte ptr [vol_fs],FS_EXFAT
        je      xv_freecount            ; a bitmap, not a FAT, says

        mov     eax,[fat_nfepoch]       ; kept, and since the last raw
        cmp     eax,[fat_nfgen]         ; write?
        jne     fct_count
        mov     eax,[fat_nfree]
        cmp     eax,-1
        je      fct_count
        ret

fct_count:
        push    ebx
        push    ecx
        push    edx
        mov     byte ptr [fat_nxerr],0
        cmp     byte ptr [fat_type],12
        je      fct_12

        ; FAT16 AND FAT32: a sector of the FAT at a time (fat_scan), and
        ; not a call of fat_next for every cluster - thirty instructions
        ; an entry, a million entries on a 4GB volume.
        push    esi
        push    edi
        mov     ecx,2
        mov     ebx,[fat_totclus]
        add     ebx,2
        xor     al,al
        call    fat_scan                ; -> EDX = the free ones
        mov     ebx,edx
        pop     edi
        pop     esi
        jmp     short fct_done

fct_12:
        xor     ebx,ebx
        mov     ecx,2                   ; the first real cluster number
fct_lp:
        mov     eax,ecx
        call    fat_next
        or      eax,eax
        jnz     fct_used
        inc     ebx
fct_used:
        inc     ecx
        mov     eax,[fat_totclus]
        add     eax,2
        cmp     ecx,eax
        jb      fct_lp
fct_done:
        mov     eax,-1                  ; a read failed: not kept
        cmp     byte ptr [fat_nxerr],0
        jne     fct_keep
        mov     eax,ebx
fct_keep:
        mov     [fat_nfree],eax
        mov     eax,[fat_nfepoch]
        mov     [fat_nfgen],eax
        mov     eax,ebx
        pop     edx
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; bios2log - AL = BIOS drive number -> AL = the first logical drive
;            that lives on it.
;
; It exists for one thing: a critical error arrives naming the BIOS
; drive the transfer failed on, and the message has to say a letter.
; With several volumes per disk that letter is no longer unique, and
; the first one is the honest approximation - the alternative is
; telling the user a number they have never seen.
;=====================================================================
; AH IS THE CALLER'S AND THIS USED TO EAT IT.  The scan counts in EAX
; and started with `xor eax,eax`, which is the whole register - and the
; caller that matters most is crit_disk, whose AH at that moment is the
; set of answers the critical-error handler is allowed to give.  It
; builds "Abort, Retry, Fail", calls this to turn a BIOS drive number
; into a letter, and hands the handler a clean zero: NO RETRY AND NO
; FAIL, on every disk error there has ever been.  Which makes Abort the
; only answer to "Not ready reading drive A" - so a program that merely
; LOOKS at an empty floppy, as every system-information program does,
; cannot be told to carry on.  It is killed, and there is no other
; option to press.
;
; Retry is the oldest reason INT 24h exists.  crit_disk's own comment
; says so, four lines above the call that was throwing it away.
bios2log:
IFDEF HANG_E9
        push    eax
        push    eax
        mov     al,'B'
        out     0E9h,al
        pop     eax
        call    uhx_hex8
        mov     al,byte ptr [drv_count]
        call    uhx_hex8
        pop     eax
ENDIF
        push    ebx
        push    ecx
        push    edx
        push    eax
        mov     dl,al
        movzx   ecx,byte ptr [drv_count]
        or      ecx,ecx
        jz      b2l_keep                ; no table yet: the number stands
        mov     ebx,OFFSET drv_tbl
        xor     eax,eax
b2l_scan:
        cmp     [ebx+DRV_BIOS],dl
        je      b2l_found
        inc     eax
        add     ebx,DRV_LEN
        loop    b2l_scan
        xor     eax,eax                 ; nothing on that disk: say A:
b2l_found:
        mov     dh,al                   ; park it while EAX goes back
        pop     eax
        mov     al,dh
        jmp     short b2l_out
b2l_keep:
        pop     eax                     ; AL was never touched
b2l_out:
IFDEF HANG_E9
        call    uhx_hex8
        push    eax
        mov     al,13
        out     0E9h,al
        mov     al,10
        out     0E9h,al
        pop     eax
ENDIF
        pop     edx
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; THE LETTER THE MACHINE STARTED FROM.
;
; boot_find - once, from dos_entry, after disk_scan: -> AL = the boot
;             letter (0 = A:), also kept in boot_vol.
;
; A START FROM A DISKETTE OR A HARD DISK is the BIOS's drive number
; turned into a letter, as it always was (bios2log): the disk's first
; letter, which disk_scan gave the partition it started from.  That
; includes a CD that emulates one: the BIOS calls its image 00h or 80h
; and reads it for us.
;
; A START FROM A CD WITH NO EMULATION (BOOT\BOOTCD.ASM, GV_CDBOOT) has
; a drive number the BIOS made up - E0h on most - and nothing in this
; kernel knows which drive that is.  The IDE driver numbers its CD-ROMs
; in the order it found them, and the BIOS's El Torito status call
; describes the drive as a controller and a device in terms each BIOS
; chooses for itself.  So the disc says instead: the loader copied the
; volume's creation stamp out of its primary descriptor, and the drive
; whose disc carries the same stamp is the one.  Two drives holding
; copies of one disc would both do; the first is taken.
;
; That drive is then given the first CD-ROM letter (dac_unit), and the
; letter follows it whenever the CD-ROMs are placed again: CDROM= in
; CONFIG.SYS, a rescan, a SCSI card's drives (boot_follow).
;=====================================================================
boot_find:
        cmp     byte ptr ds:[GV_CDBOOT],0
        je      bf_bios
        pushad
        xor     ebp,ebp                 ; EBP = the unit
bf_unit:
        movzx   eax,byte ptr [cd_units]
        cmp     ebp,eax
        jae     bf_none
        mov     eax,ebp
        call    dword ptr ds:[IOS_CDINFO]       ; ready, with retries
        jc      bf_next
        mov     ebx,ISO_PVDBLK          ; the descriptors, as the loader
bf_desc:                                ; read them: the first of type 1
        push    ebx
        mov     eax,ebp
        mov     ecx,1
        mov     edi,OFFSET iso_buf
        call    dword ptr ds:[IOS_CDREAD]
        pop     ebx
        jc      bf_next
        cmp     dword ptr [iso_buf+1],30304443h ; "CD00"
        jne     bf_next
        cmp     byte ptr [iso_buf+5],'1'
        jne     bf_next
        cmp     byte ptr [iso_buf],1
        je      bf_pvd
        cmp     byte ptr [iso_buf],0FFh ; the set ends with no primary
        je      bf_next
        inc     ebx
        cmp     ebx,ISO_PVDBLK + 32
        jb      bf_desc
        jmp     short bf_next
bf_pvd:
        mov     esi,OFFSET iso_buf + CDSTAMP_PVD
        mov     edi,GV_CDSTAMP
        mov     ecx,CDSTAMP_LEN
        repe    cmpsb
        je      bf_found
bf_next:
        inc     ebp
        jmp     bf_unit

bf_found:
        call    iso_forget              ; iso_buf was read behind its back
        mov     edx,ebp
        mov     [boot_cd],dl
        call    drv_addcds              ; that drive first, and boot_follow
        popad                           ; gives boot_vol its letter
        cmp     byte ptr [boot_cd],0FFh
        je      bf_bios                 ; it got none: out of letters
        mov     al,[boot_vol]
        ret

bf_none:
        call    iso_forget
        mov     esi,OFFSET msgBootCd
        call    dword ptr ds:[IOS_CONSTR]
        popad
bf_bios:
        mov     al,byte ptr ds:[GV_BOOTDRV]
        call    bios2log
        call    boot_setletter
        ret

;---------------------------------------------------------------------
; boot_follow - the CD-ROMs have just been given letters (drv_addcds).
;               After a start from one, the boot letter goes with it.
;
; A CD drive left without a letter (more drives than letters) keeps
; boot_vol where it was and gives up being the boot drive, so nothing
; after this goes looking for a letter that is not there.
;---------------------------------------------------------------------
boot_follow:
        cmp     byte ptr [boot_cd],0FFh
        je      bfl_out
        push    eax
        mov     al,[boot_cd]
        call    cd_unitslot
        jc      bfl_lost
        call    boot_setletter
        pop     eax
bfl_out:
        ret
bfl_lost:
        mov     byte ptr [boot_cd],0FFh
        pop     eax
        ret

;---------------------------------------------------------------------
; cd_unitslot - AL = an ATAPI unit -> AL = the letter it has (0 = A:).
;               CF if it has none.  A mounted .ISO is not a drive and
;               is passed over.
;---------------------------------------------------------------------
cd_unitslot:
        push    ebx
        push    ecx
        push    edx
        mov     cl,al
        xor     eax,eax
cus_lp:
        cmp     eax,MAX_DRIVES
        jae     cus_none
        call    drv_slot
        mov     dl,[ebx+DRV_FLAGS]
        and     dl,DRVF_PRESENT OR DRVF_CDROM OR DRVF_IMAGE
        cmp     dl,DRVF_PRESENT OR DRVF_CDROM
        jne     cus_next
        cmp     [ebx+DRV_BIOS],cl
        je      cus_found
cus_next:
        inc     eax
        jmp     short cus_lp
cus_none:
        stc
cus_found:                              ; CF clear from the CMP that matched
        pop     edx
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; boot_setletter - AL = the boot letter from now on (0 = A:).
;
; Everything that holds the boot letter as a letter, moved together:
; boot_vol, which 21h/3305h and the Windows hand-over read; the list of
; lists' byte, which DOS programs read; the interpreter's names, which
; the shell is reloaded from; and the default drive, if it was standing
; on the old letter.  Only what still says the OLD letter is changed -
; SHELL=E:\X.EXE that somebody typed is theirs.
;
; The mount is not touched: drv_dropcds already took it back from the
; old letter, and the new one mounts the disc the first time it is read.
;---------------------------------------------------------------------
boot_setletter:
        push    eax
        push    edx
        mov     dl,[boot_vol]           ; DL = the old letter
        mov     [boot_vol],al
        mov     dh,al
        inc     dh
        mov     byte ptr ds:[DOSDATA + GLOL_BOOTDRV],dh ; 1 = A:
        cmp     [cur_drive],dl
        jne     bsl_names
        mov     [cur_drive],al
bsl_names:
        add     al,'A'
        add     dl,'A'
        cmp     [shell_name],dl
        jne     bsl_dflt
        mov     [shell_name],al
bsl_dflt:
        cmp     [shell_dflt],dl
        jne     bsl_old
        mov     [shell_dflt],al
bsl_old:
        cmp     [shell_old],dl
        jne     bsl_out
        mov     [shell_old],al
bsl_out:
        pop     edx
        pop     eax
        ret

;=====================================================================
; vol_select - make logical drive AL (0..3) the loaded volume,
; mounting it if it never was (or if the last attempt failed, so a
; freshly inserted floppy gets another chance).  The outgoing volume's
; state - dirty FAT caches included - is parked in its slot, not
; flushed, exactly as it would have stayed in memory before.
;
; Preserves all registers.  CF set if the drive has no mountable
; volume; the swap has still happened, so callers can simply fail.
;=====================================================================
; vol_swap - the mechanical half on its own: park the loaded volume,
;            pull in drive AL, and drop the caches that were keyed to
;            the one going out.  No mount, no questions.
;
; Separate from vol_select because vol_syncdrv needs exactly this and
; must NOT have the other half: it is called around raw sector I/O,
; and the volume it puts back may be one it has just unmounted on
; purpose.  Mounting it again there - off a disk that is in the middle
; of being rewritten - would undo the very thing that unmounted it.
vol_swap:
        pushad
        cmp     al,[cur_vol]
        je      vsw_same

        ; park the loaded volume in its slot...
        movzx   edi,byte ptr [cur_vol]
        cmp     edi,[vol_slotn]
        jae     vsw_noslot                      ; a letter with none (below)
        push    eax
        mov     eax,edi
        call    vol_slot
        mov     edi,eax
        pop     eax
        mov     esi,OFFSET vol_state
        mov     ecx,VOL_STATE_SIZE / 4
        rep     movsd
vsw_noslot:

        ; ...and pull the requested one in
        mov     [cur_vol],al
        movzx   esi,al
        cmp     esi,[vol_slotn]
        jae     vsw_blank
        push    eax
        mov     eax,esi
        call    vol_slot
        mov     esi,eax
        pop     eax
        mov     edi,OFFSET vol_state
        mov     ecx,VOL_STATE_SIZE / 4
        rep     movsd
        jmp     short vsw_in
vsw_blank:
        ; A LETTER PAST THE PARKED STATES (vol_grow), which has no drive
        ; behind it: the API selects one only to find that out, after a
        ; bounds check against MAX_DRIVES.  It gets the state of a
        ; volume never mounted, which is what a slot starts as, and
        ; parks nowhere when it goes out.
        mov     edi,OFFSET vol_state
        mov     ecx,VOL_STATE_SIZE / 4
        xor     eax,eax
        rep     stosd
vsw_in:

        ; caches keyed by LBA / cluster now describe the wrong disk
        mov     dword ptr [sec_lba],-1
        mov     dword ptr [clusbuf_clus],-1
        mov     dword ptr [dc_curord],-1
        call    xv_tclear               ; and so does exFAT's run in hand
vsw_same:
        popad
        ret

;---------------------------------------------------------------------
; iso_chkmedia - a mounted CD-ROM is asked whether it is still the
;                same disc, and forgotten if it is not.  All registers
;                preserved.
;
; WHY THIS HAS TO BE HERE AND NOT IN THE READ PATH, which is where the
; first version of it was.  The theory then was that a read of the
; changed disc would fail and the failure would be the notification -
; and it never fired, because AFTER A SWAP NOTHING READS.  A CD's root
; directory is one block and it sits in iso_buf; fat_ok still says
; mounted; so DIR answers out of the cache and the drive is never
; spoken to at all.  A cache is exactly the thing that stops a change
; being noticed, and the check therefore belongs where a volume is
; ENTERED rather than where it is read.
;
; The cost is one TEST UNIT READY per DOS call that names a CD letter,
; which is what MSCDEX paid for the same guarantee: the redirector
; asked it to check the media on every request.  Reads within one open
; file do not come through here.
;---------------------------------------------------------------------
iso_chkmedia:
        cmp     byte ptr [vol_fs],FS_ISO
        jne     icm_out
        cmp     byte ptr [fat_ok],0     ; nothing mounted, nothing to lose -
        je      icm_out                 ; and the mount that follows will ask
        pushad

        ; ONE READER, MANY LETTERS, and this is the first check because
        ; it costs nothing.  fat_ok and the rest of vol_state are kept
        ; per letter and swapped; ISO9660.INC's own state - the root
        ; extent, the volume name, the session base, which of the two
        ; directory formats the disc carries - is ONE SET OF GLOBALS.
        ; It therefore describes whichever CD letter was touched last,
        ; so coming back to a different one has to mount it again.
        ;
        ; Nothing showed this until there were two CD-ROM drives in the
        ; machine to show it with: DIR H:, DIR I:, DIR H: listed the
        ; SECOND disc under the first letter, with its volume label,
        ; because fat_ok said H: was mounted and it was - just not by
        ; the reader that was still loaded.  The cost of the fix is a
        ; re-mount whenever a program alternates between two discs,
        ; which is a few block reads.
        mov     al,[fat_drive]          ; the ATAPI unit this letter is
        cmp     al,[iso_unit]           ; ...and the one the reader holds
        jne     icm_moved

        ; A MOUNTED .ISO CANNOT BE SWAPPED FOR ANOTHER ONE - there is
        ; no tray - so there is nothing to ask and nothing to ask
        ; WITH: IOS_CDCHG indexes ATAPI units and this drive number is
        ; not one.  The check above is still made, and has to be: the
        ; reader's globals are shared between discs and files alike,
        ; so an image and a disc alternating is the same bug two CD
        ; drives found.
        cmp     al,IMG_UNIT_BASE
        jae     icm_same

        mov     al,[fat_drive]
        mov     ah,CDL_VOL              ; WHICH LISTENER is asking: the
                                        ; drive reports a change once and
                                        ; the asking clears it, so PMIO keeps
                                        ; a bit per listener; this is the
                                        ; volume layer's.
        call    dword ptr ds:[IOS_CDCHG]
        jnc     icm_same

        ; THE DISC HAS CHANGED, SO THE SECTOR CACHE IS ABOUT A DISC
        ; THAT HAS LEFT THE BUILDING.  This is the other half of the
        ; lesson iso_bufok taught in v0.36 and it is the same lesson:
        ; a cache is exactly the thing that stops a change being
        ; noticed, and the more blocks it holds the longer the old
        ; disc goes on answering.  Dropping them here rather than at
        ; icm_moved below is deliberate - icm_moved is also reached
        ; when the READER has simply moved to another unit, where
        ; nothing has changed and throwing away the first drive's
        ; blocks would make alternating between two discs cost the
        ; whole cache each time.
        mov     al,[fat_drive]
        call    cache_cddrop
icm_moved:
        call    iso_forget              ; the cached block is another disc's
        mov     byte ptr [fat_ok],0
        mov     dword ptr [sec_lba],-1
        mov     dword ptr [clusbuf_clus],-1
        mov     dword ptr [dc_curord],-1
icm_same:
        popad
icm_out:
        ret

;---------------------------------------------------------------------
; flp_chkmedia - a mounted diskette is asked whether it is still the
;                same disk, and forgotten if it is not.  CF if it does
;                not read and the question was answered Fail.  All
;                registers preserved.
;
; A DISKETTE WAS MOUNTED ONCE AND NEVER AGAIN, and that was the 720K
; disk and the Norton disk on a real 5x86: DIR of the first was right,
; and DIR of the second, every time, was the second disk read with the
; first one's layout - its root where the 720K root was, its FAT the
; 720K FAT still in fat_buf, its tracks nine sectors long because
; FDF_SETGEO had said so for the first.  Nothing ever asked.  Setup
; was right only because it remounts through 21h/F1h AL=2 after every
; disk it asks for, and emulators never showed it because a test swaps
; images between boots, not between commands.
;
; THIS IS MS-DOS'S MEDIA CHECK, and the block layer does most of it,
; because PMIO has the room and PMDOS.SYS has not (FDF_CHANGED, in
; IO\FLOPPY.INC).  Where the disk cannot have changed - a transfer
; within two seconds and no 06h from the BIOS since, or a change line
; that says no - the cost is one call into PMIO and no BIOS call at
; all.  Where it can, the boot sector is read, round the cache and with
; no critical error, and compared with the one the letter was mounted
; from (FDF_MOUNTED, in fat_mount): the BPB, and the serial and label
; where the extended BPB has them.  A FAT12 volume with nothing owed to
; its FAT has its first FAT sector compared with fat_buf as well, out
; of the same transfer, because two disks formatted alike before
; serial numbers existed have the same boot sector and different files
; - and fat_buf is the copy that would be written back onto the wrong
; one.
;
; A DIFFERENT DISK IS FORGOTTEN, writing nothing: what the volume layer
; owes the old one must not be written onto the new one.  Its cache
; blocks go here; its FAT state and its geometry go in fat_mount
; (fm_start, fm_notcd), which vol_select reaches next because fat_ok is
; 0, before anything can be flushed; and the mount puts the current
; directory back at the root.  The files open on it are closed
; from under their programs as a USB disk's are (sft_dropdrv), which
; is what DOS's "Invalid disk change" came down to.
;
; A DISK THAT DOES NOT READ IS ASKED ABOUT, AND NOTHING IS FORGOTTEN:
; Retry looks again, and the same disk back in keeps its files, its FAT
; and what is owed to it.  It was forgotten as a different disk until
; 2026-12-22, before the question the mount then asked, so Retry with
; the disk back wrote nothing of an open file (H57.TXT section 14, B2).
; The question is the one the mount asked: reading, the FAT area, as
; MS-DOS 6.22 asks at its media check (crit_area).  Fail is CF, as a
; failed mount is.
;
; AN ABORT FORGETS THE DISK, as before (crit_forget): the call never
; comes back, and the files it leaves open on that disk are closed by
; whatever ends it - CMD.EXE going home, a 4Ch's sweep.  Kept, each of
; those closes asked again, and CMD.EXE's went on asking until Fail.
; MS-DOS has let go of the file before it asks (DOS4SRC dos\close.asm,
; Free_SFT before CloseEntry's I/O).
;---------------------------------------------------------------------
flp_chkmedia:
        pushad
        mov     ebx,OFFSET vol_state
        cmp     byte ptr [ebx+(fat_ok-vol_state)],0
        je      fkm_same                ; nothing mounted, nothing to lose
        cmp     byte ptr [ebx+(vol_fs-vol_state)],FS_ISO
        je      fkm_same                ; a CD's unit 0 is not drive 0
        xor     edi,edi
        cmp     byte ptr [ebx+(fat_type-vol_state)],12
        jne     fkm_ask
        cmp     byte ptr [ebx+(fat12_dirty-vol_state)],0
        jne     fkm_ask
        cmp     byte ptr [ebx+(fat12_stale-vol_state)],0
        jne     fkm_ask                 ; nor one a refused write left
        cmp     dword ptr [ebx+(fat_fatlba-vol_state)],1
        jne     fkm_ask
        mov     edi,OFFSET fat_buf      ; what the FAT's first sector says
fkm_ask:
        mov     al,[ebx+(fat_drive-vol_state)]
        mov     ah,FDF_CHANGED          ; CF for every drive but 0 and 1
        call    dword ptr ds:[IOS_FLOPPY]
        jc      fkm_same
        or      ah,ah
        jz      fkm_same
        cmp     ah,2
        je      fkm_gone
        call    flp_forget              ; another disk
fkm_same:
        popad
        clc
        ret
fkm_gone:
        mov     ah,al                   ; the status, for crit_disk
        mov     al,[ebx+(fat_drive-vol_state)]
        mov     [dio_drv],al
        mov     byte ptr [dio_wr],0
        mov     ecx,[ebx+(fat_fatlba-vol_state)]
        mov     [dio_lba],ecx           ; the FAT area (crit_area)
        mov     word ptr [dio_cnt],1
        movzx   ecx,byte ptr [crit_gonevol]
        push    ecx                     ; (a question inside the question's)
        mov     cl,[cur_vol]
        inc     cl
        mov     [crit_gonevol],cl       ; an Abort forgets it (crit_forget)
        call    crit_disk               ; EBX and EDI kept
        pop     ecx
        mov     [crit_gonevol],cl
        cmp     al,CERR_RETRY
        je      fkm_ask
        popad                           ; Fail
        stc
        ret

;---------------------------------------------------------------------
; flp_forget - the loaded volume's diskette is not the one it was
;              mounted from, or an Abort left it unread (crit_forget):
;              its sectors in the cache, its open files and its mount
;              are forgotten, and nothing is written.  All registers
;              preserved.
;---------------------------------------------------------------------
flp_forget:
        push    eax
        mov     al,[fat_drive]
        call    cache_dropdrv           ; its sectors are the last disk's
        mov     al,[cur_vol]
        call    sft_dropdrv             ; and so are its open files
        mov     byte ptr [fat_ok],0
        pop     eax
        ret

;---------------------------------------------------------------------
; vol_cdsonly - AL = a logical drive below MAX_DRIVES.  CF clear when it
;               is a partition of a fixed disk whose volume is not
;               mounted: it is the loaded one then (vol_swap), nothing
;               read, and its directory is the root - where its next
;               mount puts it (fat_mount).  CF set for anything else,
;               which vol_select is for.  All registers kept.
;
; FOR 47h, WHICH IS ANSWERED FROM THE CDS, NOT THE DISK, on MS-DOS 6.22
; once the disk has been looked at: a partition FORMAT never made is
; asked about at the first 47h after boot and no more (measured,
; KC61.TXT round 6), and COMMAND.COM's VOL and DIR ask 47h whether a
; drive is there (drive_gone) before they read it.  A diskette, a CD, a
; stick, an image or a driver's disk is looked at each time, as 6.22
; looks at a diskette.
;---------------------------------------------------------------------
vol_cdsonly:
        pushad
        call    vol_fixed
        jc      vco_no
        call    vol_swap
        cmp     byte ptr [fat_ok],0
        jne     vco_no
        mov     dword ptr [cwd_cnt],0   ; (fat_mount's root)
        popad
        clc
        ret
vco_no:
        popad
        stc
        ret

;--- vol_fixed - AL = a logical drive below MAX_DRIVES.  CF clear when
;--- it is there and is a partition of a fixed disk: not a diskette, a
;--- CD, a stick, an image, a driver's disk or a network drive.  EBX =
;--- its table entry (drv_slot); nothing else is touched.  vol_cdsonly
;--- and fm_fail's note (fm_badvol) are for these alone.
VFX_LOOK1       EQU     DRVF_FLOPPY OR DRVF_CDROM OR DRVF_DRIVER
VFX_LOOKED      EQU     VFX_LOOK1 OR DRVF_IMAGE OR DRVF_USB
vol_fixed:
        call    drv_slot
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        jz      vfx_no
        test    byte ptr [ebx+DRV_FLAGS],VFX_LOOKED
        jnz     vfx_no
        cmp     byte ptr [ebx+DRV_TYPE],NET_DRV_TYPE
        je      vfx_no
        clc
        ret
vfx_no:
        stc
        ret

vol_select:
        pushad
        call    vol_swap
        call    iso_chkmedia            ; the disc may not be the one this
                                        ; letter was mounted from
        call    usb_chkmedia            ; nor the stick (USBDRV.INC)
        call    flp_chkmedia            ; nor the diskette
        jc      vs_fail                 ; one that does not read: Fail
        cmp     byte ptr [fat_ok],0
        jne     vs_ok
        call    fat_mount               ; not mounted - try it now.  Which
        jc      vs_fail                 ; disk and which partition is the
                                        ; volume table's business now, not
                                        ; a sum on the drive number
vs_ok:
        cmp     byte ptr [fat12_stale],0
        jne     vs_reload
vs_done:
        popad
        clc
        ret
vs_reload:
        call    fat12_load              ; the FAT12 table a refused write
        jnc     vs_done                 ; left (vol_letgo), read again
vs_fail:
        popad
        stc
        ret

;=====================================================================
; The FAT itself
;=====================================================================

;---------------------------------------------------------------------
; vol_rd1 - one sector of the loaded volume's disk.  EBX = its LBA,
;           EDI = the buffer.  Carry and AH are disk_read's; AL comes
;           back as the drive and CX as 1, which is what each caller
;           used to load for itself before calling disk_read.
;---------------------------------------------------------------------
vol_rd1:
        mov     al,[fat_drive]
        mov     cx,1
        jmp     disk_read

;---------------------------------------------------------------------
; fat_secload - make sure the FAT sector holding byte offset EAX (from
;               the start of the FAT) is in fatsec_buf.  Preserves all.
;               CF on I/O error.
;---------------------------------------------------------------------
fat_secload:
        ; THE SECTOR IS NEARLY ALWAYS THE ONE ALREADY LOADED - a chain
        ; walk asks once per cluster - so that is answered before
        ; anything is saved.  An equal compare leaves carry clear.
        push    eax
        shr     eax,9                   ; byte offset -> sector index
        add     eax,[fat_fatlba]        ; -> absolute LBA in copy 0
        cmp     eax,[fatsec_lba]
        pop     eax
        jne     fsl_miss
        ret
fsl_miss:
        pushad
        shr     eax,9
        add     eax,[fat_fatlba]

        call    fat_secflush            ; retire the old sector first
        jc      fsl_fail

        mov     ebx,eax
        push    ebx                     ; fatsec_lba stays a COPY-0 LBA:
        call    fat_rdcopy              ; it is the cache key and every
        mov     edi,OFFSET fatsec_buf   ; caller computes it that way.
        call    vol_rd1                 ; Only the transfer moves.
        pop     ebx
        jc      fsl_fail
        mov     [fatsec_lba],ebx
        popad
        clc
        ret
fsl_fail:
        mov     dword ptr [fatsec_lba],-1
        popad
        stc
        ret

;---------------------------------------------------------------------
; Which copy of the FAT to read, and which ones to write.
;
; Normally there are two and they are mirrors: a read comes off the
; first and a write goes to all of them, because a FAT that is only
; right in one copy is a FAT that the next CHKDSK will "repair" from
; the wrong one.
;
; A FAT32 volume can say otherwise.  Bit 7 of BPB_EXTFLAGS means one
; copy is live and the rest are being kept deliberately stale by
; whoever set it - reading copy 0 then gets an out-of-date FAT, and
; writing all of them destroys what the volume asked to preserve.
;
; fat_active holds the live copy number PLUS ONE, so that zero can
; mean "mirror" without colliding with "copy 0 is the live one".
;---------------------------------------------------------------------
fat_rdcopy:                             ; EBX = a copy-0 LBA -> the live one
        push    eax
        mov     eax,[fat_active]
        or      eax,eax
        jz      frc_out
        dec     eax
        imul    eax,[fat_spf]
        add     ebx,eax
frc_out:
        pop     eax
        ret

fat_wrcopies:                           ; -> EBX first, ESI how many
        mov     esi,[fat_nfats]
        cmp     dword ptr [fat_active],0
        je      fwc_out
        call    fat_rdcopy
        mov     esi,1
fwc_out:
        ret

;---------------------------------------------------------------------
; fat_secflush - write the cached FAT sector to every FAT copy if it
;                is dirty.  CF on I/O error.
;---------------------------------------------------------------------
fat_secflush:
        pushad
        cmp     byte ptr [fatsec_dirty],0
        je      fsf_ok
        mov     ebx,[fatsec_lba]
        cmp     ebx,-1
        je      fsf_ok

        call    fat_wrcopies
fsf_copy:
        mov     al,[fat_drive]
        mov     cx,1
        mov     edi,OFFSET fatsec_buf
        call    disk_write
        jc      fsf_fail
        add     ebx,[fat_spf]
        dec     esi
        jnz     fsf_copy
        mov     byte ptr [fatsec_dirty],0
fsf_ok:
        popad
        clc
        ret
fsf_fail:
        popad
        stc
        ret

;---------------------------------------------------------------------
; fat_scan - FAT16 and FAT32: the entries of clusters ECX up to EBX
;            (EBX itself is not one) looked at a sector of the FAT at
;            a time.  The range is inside 2 .. fat_totclus+1.
;              AL = 0  count the free ones: -> EDX = how many
;              AL = 1  find the first free one: -> CF clear and ECX =
;                      the cluster, or CF set when the range has none
;            EAX, EDX, ESI and EDI are used; EBX is kept.
;
; An entry is free when it is zero - all of a FAT16 word, the low 28
; bits of a FAT32 dword - which is what fat_next's answer is tested
; for.  A FAT SECTOR THAT WILL NOT READ sets fat_nxerr and its entries
; are passed over as used, which is what fat_next's "the chain appears
; to end" came to; the read is tried once for the sector and not once
; for each entry in it.
;---------------------------------------------------------------------
fat_scan:
        push    ebp
        movzx   ebp,al                  ; EBP = 1 to find, 0 to count
        xor     edx,edx
fsc_sec:
        cmp     ecx,ebx
        jae     fsc_end
        mov     eax,ecx                 ; the entry's byte in the FAT
        shl     eax,1
        cmp     byte ptr [fat_type],16
        je      fsc_load
        shl     eax,1
fsc_load:
        mov     esi,eax
        and     esi,511                 ; ...and in its sector
        mov     edi,512
        sub     edi,esi                 ; EDI = bytes to the sector's end
        call    fat_secload
        jc      fsc_unread
        add     esi,OFFSET fatsec_buf
        cmp     byte ptr [fat_type],16
        jne     fsc_32lp
fsc_16lp:
        cmp     word ptr [esi],0
        jne     fsc_16used
        or      ebp,ebp
        jnz     fsc_found
        inc     edx
fsc_16used:
        inc     ecx
        cmp     ecx,ebx
        jae     fsc_end
        add     esi,2
        sub     edi,2
        jnz     fsc_16lp
        jmp     short fsc_sec
fsc_32lp:
        test    dword ptr [esi],0FFFFFFFh       ; the top nibble is reserved
        jnz     fsc_32used
        or      ebp,ebp
        jnz     fsc_found
        inc     edx
fsc_32used:
        inc     ecx
        cmp     ecx,ebx
        jae     fsc_end
        add     esi,4
        sub     edi,4
        jnz     fsc_32lp
        jmp     short fsc_sec
fsc_unread:
        mov     byte ptr [fat_nxerr],1
        shr     edi,1                   ; the entries that sector held:
        cmp     byte ptr [fat_type],16  ; all used, as far as this goes
        je      fsc_skip
        shr     edi,1
fsc_skip:
        add     ecx,edi
        jmp     short fsc_sec
fsc_end:
        or      ebp,ebp                 ; (clears carry)
        jz      fsc_out
        stc                             ; looked for one, and found none
fsc_out:
        pop     ebp
        ret
fsc_found:
        pop     ebp
        clc
        ret

;---------------------------------------------------------------------
; fat_next - EAX = cluster in, EAX = successor out (masked).
;            End of chain when EAX >= [fat_eoc].  On I/O trouble the
;            chain simply appears to end.
;---------------------------------------------------------------------
fat_next:
        ; AN ISO9660 FILE IS ONE CONTIGUOUS EXTENT, so "the next
        ; cluster" is the next block and there is no table to consult.
        ; That is the whole allocation model of the filesystem: a file
        ; has a start block and a length and occupies everything
        ; between, which is why a CD needs no FAT and why fat_eoc is
        ; set to something a walk can never reach.
        cmp     byte ptr [vol_fs],FS_ISO
        jne     fn_notiso
        inc     eax
        ret
fn_notiso:
        cmp     byte ptr [vol_fs],FS_EXFAT
        je      xv_next                 ; a run first, then the FAT
fn_fat:
        push    ebx
        push    ecx

        ; A CLUSTER THE VOLUME HAS NOT GOT ENDS THE CHAIN.  The number
        ; came off the disk - a directory entry's start, or the entry
        ; before this one - and a damaged one would index the FAT12
        ; cache past its end, or read a FAT16 or FAT32 sector past the
        ; table, and hand back whatever was there as the next cluster.
        mov     ebx,[fat_totclus]
        add     ebx,2                   ; the first number that is not one
        cmp     eax,ebx
        jae     fn_ioerr
        cmp     eax,2
        jb      fn_ioerr

        cmp     byte ptr [fat_type],12
        jne     fn_16or32

        mov     ebx,eax                 ; FAT12: whole-FAT cache
        mov     ecx,ebx
        shr     ebx,1
        add     ebx,ecx                 ; EBX = cluster * 3 / 2
        movzx   ebx,word ptr [fat_buf+ebx]
        test    al,1
        jz      fn12_even
        shr     ebx,4
        jmp     short fn12_have
fn12_even:
        and     ebx,0FFFh
fn12_have:
        mov     eax,ebx
        jmp     short fn_out

fn_16or32:
        cmp     byte ptr [fat_type],16
        jne     fn_32

        mov     ebx,eax                 ; FAT16: word entries
        shl     ebx,1                   ; byte offset in the FAT
        mov     eax,ebx
        call    fat_secload
        jc      fn_ioerr
        and     ebx,511
        movzx   eax,word ptr [fatsec_buf+ebx]
        jmp     short fn_out

fn_32:
        mov     ebx,eax                 ; FAT32: dword entries
        shl     ebx,2
        mov     eax,ebx
        call    fat_secload
        jc      fn_ioerr
        and     ebx,511
        mov     eax,dword ptr [fatsec_buf+ebx]
        and     eax,0FFFFFFFh           ; top nibble is reserved
        jmp     short fn_out

fn_ioerr:
        mov     byte ptr [fat_nxerr],1  ; for fat_freecount's walk
        mov     eax,[fat_eocv]          ; pretend the chain ended
fn_out:
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; fat_setnext - point cluster EAX's entry at EDX.  Cache-level only;
;               fat_flush makes it durable.
;---------------------------------------------------------------------
fat_setnext:
        cmp     byte ptr [vol_fs],FS_EXFAT
        je      xv_setnext
        pushad

        mov     ebx,[fat_totclus]       ; the same measure fat_next takes,
        add     ebx,2                   ; for the same reason: an entry the
        cmp     eax,ebx                 ; table has not got is nowhere to
        jae     fs_out                  ; write
        cmp     eax,2
        jb      fs_out

        cmp     byte ptr [fat_type],12
        jne     fs_16or32

        mov     ebx,eax
        mov     ecx,ebx
        shr     ebx,1
        add     ebx,ecx
        and     edx,0FFFh
        movzx   ecx,word ptr [fat_buf+ebx]      ; the entry as it was, for
        test    al,1                            ; the free count
        jz      fs12_oldeven
        shr     ecx,4
        jmp     short fs12_old
fs12_oldeven:
        and     ecx,0FFFh
fs12_old:
        call    fat_nfadj
        test    al,1
        jz      fs12_even
        shl     dx,4
        mov     cl,[fat_buf+ebx]
        and     cl,0Fh
        or      dl,cl
        mov     word ptr [fat_buf+ebx],dx
        jmp     short fs12_done
fs12_even:
        mov     cx,word ptr [fat_buf+ebx]
        and     cx,0F000h
        or      dx,cx
        mov     word ptr [fat_buf+ebx],dx
fs12_done:
        mov     byte ptr [fat12_dirty],1
        jmp     short fs_out

fs_16or32:
        cmp     byte ptr [fat_type],16
        jne     fs_32

        mov     ebx,eax
        shl     ebx,1
        mov     eax,ebx
        call    fat_secload
        jc      fs_out                  ; flush will complain later
        and     ebx,511
        movzx   ecx,word ptr [fatsec_buf+ebx]
        movzx   edx,dx
        call    fat_nfadj
        mov     word ptr [fatsec_buf+ebx],dx
        mov     byte ptr [fatsec_dirty],1
        jmp     short fs_out

fs_32:
        mov     ebx,eax
        shl     ebx,2
        mov     eax,ebx
        call    fat_secload
        jc      fs_out
        and     ebx,511
        mov     eax,dword ptr [fatsec_buf+ebx]
        and     edx,0FFFFFFFh
        mov     ecx,eax
        and     ecx,0FFFFFFFh
        call    fat_nfadj
        and     eax,0F0000000h          ; keep the reserved nibble
        or      eax,edx
        mov     dword ptr [fatsec_buf+ebx],eax
        mov     byte ptr [fatsec_dirty],1
fs_out:
        popad
        ret

;---------------------------------------------------------------------
; fat_nfadj - an entry is about to go from ECX to EDX, both masked to
;             the FAT's width: a cluster that goes from free to used,
;             or back, moves the kept free count (fat_freecount).
;             Everything preserved but the flags; CF comes back clear.
;---------------------------------------------------------------------
fat_nfadj:
        cmp     dword ptr [fat_nfree],-1
        je      fna_out                 ; not counted: nothing to keep
        or      ecx,ecx
        jnz     fna_wasused
        or      edx,edx
        jz      fna_out                 ; free, and stays free
        dec     dword ptr [fat_nfree]   ; (0 -> -1 if it was wrong, and
        ret                             ; then it is counted again)
fna_wasused:
        or      edx,edx
        jnz     fna_out                 ; used, and stays used
        inc     dword ptr [fat_nfree]
fna_out:
        ret

;---------------------------------------------------------------------
; fat_alloc - claim a free cluster.  EAX = cluster, CF if full.
;             Starts at the rotating hint so growth stays mostly
;             sequential.
;---------------------------------------------------------------------
fat_alloc:
        cmp     byte ptr [vol_fs],FS_EXFAT
        je      xv_alloc                ; out of the bitmap
        push    ebx
        push    ecx
        push    edx

        mov     ebx,[fat_totclus]
        add     ebx,2                   ; EBX = first invalid cluster
        mov     ecx,[fat_hint]
        cmp     ecx,2
        jb      fa_clamp
        cmp     ecx,ebx                 ; a hint past the end would make
        jb      fa_go                   ; the wrap test unreachable
fa_clamp:
        mov     ecx,2
fa_go:
        mov     edx,ecx                 ; EDX = where we started
        cmp     byte ptr [fat_type],12
        je      fa_scan

        ; FAT16 AND FAT32: from the hint to the end, then from the bottom
        ; up to the hint, a sector of the FAT at a time (fat_scan)
        push    esi
        push    edi
        push    edx
        mov     al,1
        call    fat_scan                ; ECX up to EBX -> ECX
        pop     edx
        jnc     fa_found
        push    ebx
        mov     ecx,2
        mov     ebx,edx
        push    edx
        mov     al,1
        call    fat_scan                ; 2 up to where we started
        pop     edx
        pop     ebx
fa_found:
        pop     edi                     ; (carry is fat_scan's)
        pop     esi
        jnc     fa_have
        jmp     short fa_full

fa_scan:
        mov     eax,ecx
        call    fat_next
        or      eax,eax
        jz      fa_have
        inc     ecx
        cmp     ecx,ebx
        jb      fa_wrapped
        mov     ecx,2                   ; wrap to the bottom
fa_wrapped:
        cmp     ecx,edx                 ; back at the start = disk full
        jne     fa_scan

fa_full:
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret
fa_have:
        mov     eax,ecx
        mov     edx,[fat_eocv]
        call    fat_setnext             ; mark it end-of-chain
        lea     edx,[ecx+1]
        mov     [fat_hint],edx
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret

;---------------------------------------------------------------------
; fat_room - CF when the loaded volume has fewer than EAX free clusters
;            (fat_freecount, which is kept, so this costs little).
;            Everything kept.
;
; A FILE GROWN TO A FAR POSITION GETS ALL THE CLUSTERS IT NEEDS OR NONE,
; as MS-DOS 6.22 grows one (measured 2026-12-12: on a disk with 42MB
; free, 4 bytes written at 7FFFFFF0h, or a write of 0 bytes there that
; would make the file that long, are 0 bytes written, the size and the
; free space as they were).  Until then file_wchunk and
; f40_extend (INT21.INC) took clusters one at a time until the volume
; was full, zeroed each, and left them on the file behind its old size:
; 0 bytes written, and no free space until the file was deleted.
;---------------------------------------------------------------------
fat_room:
        push    ebx
        mov     ebx,eax
        call    fat_freecount           ; -> EAX
        cmp     eax,ebx                 ; CF: fewer than wanted
        mov     eax,ebx
        pop     ebx
        ret

;---------------------------------------------------------------------
; fat_freechain - free the chain starting at cluster EAX (0 = no-op).
;---------------------------------------------------------------------
fat_freechain:
        cmp     byte ptr [vol_fs],FS_EXFAT
        je      xv_freechain            ; back into the bitmap
        pushad
ffc_lp:
        cmp     eax,2
        jb      ffc_done
        cmp     eax,[fat_eoc]
        jae     ffc_done
        mov     ebx,eax
        call    fat_next                ; EAX = successor
        push    eax
        mov     eax,ebx
        xor     edx,edx
        call    fat_setnext             ; current -> free
        pop     eax
        jmp     short ffc_lp
ffc_done:
        popad
        ret

;---------------------------------------------------------------------
; fat_flush - make every cached FAT change durable.  CF on I/O error.
;---------------------------------------------------------------------
fat_flush:
        pushad
        cmp     byte ptr [fat_type],12
        jne     ffl_sector

        cmp     byte ptr [fat12_dirty],0
        je      ffl_ok
        cmp     byte ptr [fat12_stale],0
        jne     ffl_stale
        mov     ebx,[fat_fatlba]
        call    fat_wrcopies
        mov     edx,ebx
ffl_copy:
        mov     al,[fat_drive]
        mov     ebx,edx
        mov     ecx,[fat_spf]
        mov     edi,OFFSET fat_buf
        call    disk_write
        jc      ffl_fail
        add     edx,[fat_spf]
        dec     esi
        jnz     ffl_copy
        mov     byte ptr [fat12_dirty],0
        jmp     short ffl_ok

ffl_stale:
        ; A TABLE THAT IS NOT THE DISK'S is never written: a write was
        ; refused, and what was changed in the table after that, by the
        ; same call going on, goes with the rest (vol_letgo).
        mov     byte ptr [fat12_dirty],0
        jmp     short ffl_ok

ffl_sector:
        call    fat_secflush
        jc      ffl_fail
        cmp     byte ptr [vol_fs],FS_EXFAT
        jne     ffl_ok
        call    xv_bmflush              ; and exFAT's bitmap with it
        jc      ffl_fail
ffl_ok:
        popad
        clc
        ret
ffl_fail:
        popad
        stc
        ret

;=====================================================================
; vol_syncdrv - the filesystem and somebody else's raw sector transfer,
;               made to agree about BIOS disk AL.
;
;   AL = BIOS drive        EBX = first absolute LBA
;   AH = mode              ECX = sector count
;
;   AH = 0  BEFORE the transfer.  Everything this kernel is holding
;           dirty goes out to the medium, so that whoever is about to
;           read those sectors reads what the filesystem believes is
;           in them rather than the version before the last write.
;
;   AH = 1  AFTER a transfer that WROTE.  Every cache keyed by an LBA
;           or a cluster is now describing something that is gone, so
;           they are dropped - and if the volume's own boot sector was
;           in the range, the volume is unmounted outright, because
;           the BPB this kernel is working from may no longer be the
;           one on the disk.  A volume still mounted has its
;           clean-shutdown bit read back if the range covered it
;           (vfl_after, VOLFLAG.INC).
;
;   AH = 2  BEFORE a transfer that WILL WRITE.  Mode 0, and every
;           volume in the range has its clean-shutdown bit turned off
;           first, the way the filesystem's own first write would turn
;           it off (vfl_touch).  For the callers that know it is a
;           write: INT 26h, 21h/7305h and a DOS box's INT 13h.
;
;   AH = 3  A MEDIUM THAT REFUSED A WRITE (crit_letgo).  What each
;           volume in the range owes it is let go, unwritten, and
;           nothing is read and nothing remounted (vol_letgo): the
;           sectors underneath are what they were.  The cache is the
;           caller's to drop.
;
; Mode 1 DISCARDS rather than flushes, and that is the whole point:
; the sectors underneath have just been overwritten by somebody else,
; and writing our copy back over the top would undo their work with
; data we know to be stale.  A caller that writes must therefore call
; mode 0 first - both of the ones in this kernel do.
;
; It runs over EVERY volume on that disk, not just the current one.  A
; disk carries several letters now, and a program writing sectors
; through INT 26h or a DOS box's INT 13h is addressing the DISK: it
; has no idea which of our letters its sectors landed in, and neither
; do we until we look.  Volumes that were never mounted are skipped -
; they hold no cache to be wrong, and mounting one here would mean
; reading a disk somebody is in the middle of rewriting.
;
; Preserves all registers.  Failures are swallowed on purpose: this is
; housekeeping around somebody else's I/O, and the error that matters
; to the caller is the one their own transfer returns.
;=====================================================================
vol_syncdrv:
        pushad
        mov     [vsd_bios],al
        mov     [vsd_mode],ah
        mov     [vsd_lba],ebx
        add     ecx,ebx                         ; the range, as [first,last)
        mov     [vsd_end],ecx
        mov     al,[cur_vol]
        mov     [vsd_back],al

        ; THE SECTOR CACHE IS PART OF THIS AND ITS TWO HALVES SIT AT
        ; OPPOSITE ENDS OF THE ROUTINE, which is not symmetry for its
        ; own sake:
        ;
        ;   mode 1, forgetting, goes FIRST.  The volume walk below can
        ;   re-read - vol_forget pulls a whole FAT12 FAT back in - and
        ;   a read that came out of blocks describing what was there
        ;   before somebody else's write is the exact staleness this
        ;   call exists to remove.
        ;
        ;   mode 0, flushing, goes LAST.  fat_flush writes the FAT and
        ;   the directory, and those writes land IN the cache; letting
        ;   them out before they have been made would leave the very
        ;   sectors this call is about still held.
        ;
        ; Mode 2 is mode 0 with one more step, and goes where it does.
        cmp     byte ptr [vsd_mode],1
        jne     vsd_walk
        mov     al,[vsd_bios]
        mov     ebx,[vsd_lba]
        mov     ecx,[vsd_end]
        sub     ecx,ebx
        call    cache_droprange
vsd_walk:
        movzx   ecx,byte ptr [drv_count]
        or      ecx,ecx
        jz      vsd_done
        xor     ebx,ebx                         ; EBX = drive letter
vsd_one:
        push    ecx
        push    ebx

        mov     eax,ebx
        imul    eax,DRV_LEN
        add     eax,OFFSET drv_tbl
        mov     dl,[vsd_bios]
        cmp     [eax+DRV_BIOS],dl               ; a different disk entirely
        jne     vsd_next
        test    byte ptr [eax+DRV_FLAGS],DRVF_PRESENT
        jz      vsd_next

        ; Mounted?  fat_ok is the first byte of vol_state, so it is
        ; also the first byte of a parked slot - which is how a volume
        ; can be asked without being swapped in.
        cmp     bl,[cur_vol]
        je      vsd_islive
        mov     eax,ebx
        call    vol_slot
        cmp     byte ptr [eax],0
        je      vsd_next
        jmp     short vsd_take
vsd_islive:
        cmp     byte ptr [fat_ok],0
        je      vsd_next
vsd_take:
        mov     eax,ebx
        call    vol_swap                        ; swap, never mount

        ; does the transfer touch this volume at all?
        mov     eax,[fat_partlba]
        cmp     eax,[vsd_end]
        jae     vsd_next                        ; volume starts after it ends
        add     eax,[fat_totsec]
        cmp     eax,[vsd_lba]
        jbe     vsd_next                        ; volume ends before it starts

        cmp     byte ptr [vsd_mode],1
        je      vsd_forget
        cmp     byte ptr [vsd_mode],3
        je      vsd_letgo
        call    fat_flush
        cmp     byte ptr [vsd_mode],2           ; a write is coming: the bit
        jne     vsd_next                        ; goes off ahead of it
        call    vfl_touch
        jmp     vsd_next

vsd_letgo:                                      ; mode 3: refused, let go
        call    vol_letgo
        jmp     short vsd_next

;--- mode 1: the sectors are somebody else's now ---------------------
vsd_forget:
        ; The boot sector in the range means the BPB may have changed
        ; under us - a guest running FORMAT is exactly this case - and
        ; nothing short of a fresh mount can be trusted afterwards.
        mov     eax,[fat_partlba]
        cmp     eax,[vsd_lba]
        jb      vsd_caches
        cmp     eax,[vsd_end]
        jae     vsd_caches
        mov     byte ptr [fat_ok],0             ; remount on next use
        mov     byte ptr [fat12_dirty],0
        mov     byte ptr [fatsec_dirty],0
        jmp     short vsd_next

vsd_caches:
        call    vol_forget
        call    vfl_after                       ; was the flag in the range?

vsd_next:
        pop     ebx
        pop     ecx
        inc     ebx
        dec     ecx
        jnz     vsd_one

vsd_done:
        mov     al,[vsd_back]                   ; back to the caller's volume,
        call    vol_swap                        ; as it stands and not remounted

        test    byte ptr [vsd_mode],1           ; see the note at the top:
        jnz     vsd_out                         ; the flush half goes here,
        mov     al,[vsd_bios]                   ; after every fat_flush the
        mov     ebx,[vsd_lba]                   ; walk above performed
        mov     ecx,[vsd_end]
        sub     ecx,ebx
        call    cache_flushrange
vsd_out:
        popad
        ret

;---------------------------------------------------------------------
; vol_discard - the loaded volume's FAT sector, FAT12 table, directory
;               sector, file cluster and walk cursor are no longer what
;               the disk holds: nothing of them is written and nothing
;               is believed.  Registers and flags as they were.
;
; What a format, a new image, a changed USB disk and the way back from
; Windows each do before the volume is mounted again.  It was the same
; six stores at each of them; a buffer added to a volume is dropped
; here once.  NOT for vol_swap or a changed CD, which keep the dirty
; flags: those travel with the volume.
;---------------------------------------------------------------------
vol_discard:
        mov     byte ptr [fatsec_dirty],0
        mov     byte ptr [fat12_dirty],0
        mov     dword ptr [fatsec_lba],-1
        mov     dword ptr [sec_lba],-1
        mov     dword ptr [clusbuf_clus],-1
        mov     dword ptr [dc_curord],-1
        ret

;---------------------------------------------------------------------
; vol_forget - drop every cache the loaded volume keeps, WITHOUT
;              writing any of it back.  The mount itself survives.
;
; FAT12 is the awkward one: the whole FAT lives in memory and nothing
; else would ever reload it, so it is re-read here and now.  If that
; read fails the volume is marked unmounted rather than left with half
; a FAT, which would be a far quieter kind of wrong.
;---------------------------------------------------------------------
vol_forget:
        pushad
        call    vol_letgo
        cmp     byte ptr [vol_fs],FS_FAT
        jne     vfg_done
        cmp     byte ptr [fat_type],12
        jne     vfg_done
        call    fat12_load                      ; now: the disk has changed
        jnc     vfg_done                        ; under it, owed or not
        mov     byte ptr [fat_ok],0
vfg_done:
        popad
        ret

;---------------------------------------------------------------------
; vol_letgo - what the loaded volume holds and has not written is let
;             go, and nothing is read: the FAT sector, the directory
;             sector, the file cluster, the walk cursor, the free-space
;             hint and count, exFAT's bitmap - and a FAT12 table with
;             changes in it, which is read again at the next vol_select
;             (fat12_stale) rather than here.  Registers and flags kept.
;
; vol_forget's first half, for a write that was refused (crit_wrfail)
; and what is owed after it (crit_letgo): no read, because the drive
; that refused may be empty, and a read here would ask about it again
; from inside the question just answered.
;---------------------------------------------------------------------
vol_letgo:
        pushfd
        mov     dword ptr [fatsec_lba],-1
        mov     byte ptr [fatsec_dirty],0
        mov     dword ptr [sec_lba],-1
        mov     dword ptr [clusbuf_clus],-1
        mov     dword ptr [dc_curord],-1
        mov     dword ptr [fat_hint],2          ; the free-space hint was a
                                                ; guess about a FAT that is
                                                ; not the disk's
        mov     dword ptr [fat_nfree],-1        ; ...and so was the count,
        inc     dword ptr [rcy_wgen]            ; and what delete protection
                                                ; knew of UNDELETE.DAT
        cmp     byte ptr [vol_fs],FS_EXFAT
        jne     vlg_fat
        call    xv_forget                       ; the bitmap and the runs too
        jmp     short vlg_out
vlg_fat:
        cmp     byte ptr [fat12_dirty],0        ; a FAT12 table with nothing
        je      vlg_out                         ; owed in it is the disk's
        mov     byte ptr [fat12_dirty],0
        mov     byte ptr [fat12_stale],1
vlg_out:
        popfd
        ret

;---------------------------------------------------------------------
; fat12_load - the loaded FAT12 volume's table read whole into fat_buf,
;              from its first copy.  CF on a failed read, and the table
;              is then still what it was.  Registers kept.
;
; The mount, vol_forget, and vol_select after vol_letgo: the one read.
;---------------------------------------------------------------------
fat12_load:
        pushad
        mov     al,[fat_drive]
        mov     ebx,[fat_fatlba]
        mov     ecx,[fat_spf]
        mov     edi,OFFSET fat_buf
        call    disk_read
        jc      f12l_out
        mov     byte ptr [fat12_stale],0
        mov     byte ptr [fat12_dirty],0
        mov     dword ptr [fat_nfree],-1        ; counted on another table
f12l_out:
        popad
        ret

;=====================================================================
; Clusters as data
;=====================================================================

;---------------------------------------------------------------------
; clus2lba - EAX = cluster -> EAX = absolute LBA of its first sector.
;---------------------------------------------------------------------
clus2lba:
        push    edx
        sub     eax,2
        imul    eax,[fat_spc]
        add     eax,[fat_datalba]
        pop     edx
        ret

;---------------------------------------------------------------------
; fat_readclus / fat_writeclus - cluster EAX from/to the buffer at EDI.
;                                CF on I/O error.
;---------------------------------------------------------------------
fat_readclus:
        pushad
        ; ON A CD A "CLUSTER" IS AN ISO BLOCK, and the two happen to be
        ; the same size: fat_spc is 4, so a cluster is 4 * 512 = 2048,
        ; which is exactly what IOS_CDREAD moves.  That equality is why
        ; file_chunk above needs no changes at all - it computes an
        ; offset within a cluster, and the cluster is the block.
        cmp     byte ptr [vol_fs],FS_ISO
        jne     frc_fat
        push    eax
        mov     ecx,1
        mov     ebx,eax
        mov     al,byte ptr [fat_drive] ; the ATAPI unit, or a mounted
        call    cd_read                 ; image's: cd_read knows which
        pop     eax
        jc      frc_fail
        popad
        clc
        ret
frc_fat:
        call    clus2lba
        mov     ebx,eax
        mov     ecx,[fat_spc]
        mov     al,[fat_drive]
        call    disk_read
        jc      frc_fail
        popad
        clc
        ret
frc_fail:
        popad
        stc
        ret

fat_writeclus:
        pushad
        call    clus2lba
        mov     ebx,eax
        mov     ecx,[fat_spc]
        mov     al,[fat_drive]
        call    disk_write
        jc      fwc_fail
        popad
        clc
        ret
fwc_fail:
        popad
        stc
        ret

;---------------------------------------------------------------------
; fat_zeroclus - write zeros over cluster EAX (fresh directory or
;                file hole).  Trashes clus_buf.  CF on I/O error.
;---------------------------------------------------------------------
fat_zeroclus:
        pushad
        mov     dword ptr [clusbuf_clus],-1
        push    eax
        mov     edi,OFFSET clus_buf
        xor     eax,eax
        mov     ecx,CLUSBUF_SIZE / 4
        rep     stosd
        pop     eax
        mov     edi,OFFSET clus_buf
        call    fat_writeclus
        jc      fzc_fail
        popad
        clc
        ret
fzc_fail:
        popad
        stc
        ret

;=====================================================================
; Directory entries: the cluster field, in one piece
;=====================================================================
de_getclus:                             ; ESI -> entry, EAX = cluster
        movzx   eax,word ptr [esi+DE_CLUSTER]
        ; A DISC'S "CLUSTER" IS THE BLOCK ITS FILE STARTS AT, all 32 bits
        ; of it (ien_ and UDF.INC fill both halves), and a disc is no
        ; width of FAT: taken as 16 bits, a file or a directory past
        ; block 65,535 - 128MB into the disc - was read from 128MB, or
        ; 256MB, in front of where it is
        cmp     byte ptr [vol_fs],FS_ISO
        je      dgc_high
        cmp     byte ptr [fat_type],32
        jne     dgc_out
dgc_high:
        push    ebx
        movzx   ebx,word ptr [esi+DE_CLUSHI]
        shl     ebx,16
        or      eax,ebx
        pop     ebx
        ; AN exFAT FILE'S CLUSTERS MAY BE A RUN THE FAT KNOWS NOTHING OF,
        ; and whoever takes its first cluster is about to follow it: the
        ; run goes in hand with it (EXFAT.INC)
        cmp     byte ptr [vol_fs],FS_EXFAT
        jne     dgc_out
        cmp     esi,OFFSET xv_ent
        jne     dgc_out
        cmp     byte ptr [xv_ekind],XVK_SET
        jne     dgc_out
        push    eax
        mov     eax,[xv_efirst]
        mov     [xv_tfirst],eax
        mov     eax,[xv_erun]
        mov     [xv_trun],eax
        pop     eax
dgc_out:
        ret

de_setclus:                             ; EAX = cluster -> entry at ESI
        mov     [esi+DE_CLUSTER],ax
        push    eax
        shr     eax,16
        mov     [esi+DE_CLUSHI],ax
        pop     eax
        ret

;=====================================================================
; Directory contexts and enumeration
;
; [dc_isroot] = 1: the FAT12/16 fixed root area starting at [dc_start]
;               (an LBA); indexes run to fat_rootent.
; [dc_isroot] = 0: a cluster chain starting at cluster [dc_start].
;=====================================================================

;---------------------------------------------------------------------
; ctx_root - point the context at the volume root directory.
;---------------------------------------------------------------------
ctx_root:
        push    eax
        cmp     byte ptr [vol_fs],FS_ISO
        jne     cr_fat
        ; An ISO directory is an extent and a byte length, both of
        ; which the mount already has for the root.
        mov     byte ptr [dc_isroot],1
        mov     eax,[iso_rootext]
        mov     [dc_isoext],eax
        mov     eax,[iso_rootlen]
        mov     [dc_isolen],eax
        mov     dword ptr [dc_curord],-1
        pop     eax
        ret
cr_fat:
        cmp     byte ptr [fat_type],32
        je      cr_32
        mov     byte ptr [dc_isroot],1
        mov     eax,[fat_rootlba]
        mov     [dc_start],eax
        jmp     short cr_done
cr_32:
        mov     byte ptr [dc_isroot],0
        mov     eax,[fat_rootclus]
        mov     [dc_start],eax
cr_done:
        mov     dword ptr [dc_curord],-1        ; walk cache invalid
        pop     eax
        ret

;---------------------------------------------------------------------
; ctx_chain - point the context at the chain starting at cluster EAX.
;---------------------------------------------------------------------
ctx_chain:
        cmp     byte ptr [vol_fs],FS_ISO
        jne     cc_fat
        ; ON A CD, EAX IS AN EXTENT RATHER THAN A CLUSTER - it came out
        ; of a synthesised entry's cluster field, which is where
        ; iso_entry puts one.  Its LENGTH is not in the entry the
        ; caller had, so it is read back off the record: a directory's
        ; own "." record is always the first one in it and carries the
        ; directory's size.
        mov     byte ptr [dc_isroot],0
        mov     [dc_isoext],eax
        mov     dword ptr [dc_isolen],ISO_BLKSIZE   ; enough for the "."
        mov     dword ptr [dc_curord],-1
        call    iso_dirlen                          ; ...then the real one
        ret
cc_fat:
        mov     byte ptr [dc_isroot],0
        mov     [dc_start],eax
        mov     dword ptr [dc_curord],-1
        ret

;---------------------------------------------------------------------
; ctx_save / ctx_restore - stash the context in EAX/EDX form so a
; caller can wander off and come back.
;   ctx_save    -> AL = isroot, EDX = start
;   ctx_restore <- AL = isroot, EDX = start
;---------------------------------------------------------------------
ctx_save:
        mov     al,[dc_isroot]
        mov     edx,[dc_start]
        ret
ctx_restore:
        mov     [dc_isroot],al
        mov     [dc_start],edx
        mov     dword ptr [dc_curord],-1
        ret

;---------------------------------------------------------------------
; dir_seek - EBX = entry index within the context directory.
;            Returns ESI -> the 32-byte entry inside sec_buf.
;            CF set past the end (or on I/O error).
;---------------------------------------------------------------------
dir_seek:
        ; exFAT ANSWERS IN FAT'S SHAPE TOO, out of the entry sets it
        ; reads through dir_rawseek below (EXFAT.INC)
        cmp     byte ptr [vol_fs],FS_EXFAT
        je      xv_seek
        push    eax
        push    ebx
        push    ecx
        push    edx

        cmp     byte ptr [vol_fs],FS_ISO
        jne     dsk_fat
        ; ISO9660 answers in FAT's shape - see iso_entry.  Nothing
        ; above this line finds out which filesystem it is reading.
        call    iso_entry
        jc      dsk_fail
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        clc
        ret

;---------------------------------------------------------------------
; dir_rawseek - dir_seek's FAT half on any volume that has clusters:
;               EBX = a 32-byte slot of the context directory, ESI -> it
;               as it is on the disk, in sec_buf.  exFAT reads its entries
;               through this.
;---------------------------------------------------------------------
dir_rawseek:
        push    eax
        push    ebx
        push    ecx
        push    edx
dsk_fat:
        cmp     byte ptr [dc_isroot],0
        je      dsk_chain

        ; fixed root area
        cmp     ebx,[fat_rootent]
        jae     dsk_fail
        mov     eax,ebx
        shr     eax,4                   ; 16 entries per sector
        add     eax,[dc_start]
        jmp     short dsk_load

dsk_chain:
        ; entries per cluster = spc * 16
        mov     ecx,[fat_spc]
        shl     ecx,4
        mov     eax,ebx
        xor     edx,edx
        div     ecx                     ; EAX = cluster ordinal, EDX = entry
        mov     ecx,edx                 ;   within the cluster

        ; walk to that ordinal, using the cached position when it helps
        cmp     eax,[dc_curord]
        jb      dsk_restart
        mov     edx,[dc_curclus]
        push    eax
        sub     eax,[dc_curord]
        xchg    eax,edx                 ; EAX = cluster, EDX = steps left
        jmp     short dsk_walk
dsk_restart:
        mov     edx,eax                 ; steps from the front
        push    eax
        mov     eax,[dc_start]
dsk_walk:
        or      edx,edx
        jz      dsk_arrived
        call    fat_next
        cmp     eax,[fat_eoc]
        jae     dsk_offend
        dec     edx
        jmp     short dsk_walk
dsk_arrived:
        pop     edx                     ; the ordinal we walked to
        mov     [dc_curord],edx
        mov     [dc_curclus],eax

        ; LBA = cluster base + (entry / 16)
        call    clus2lba
        mov     edx,ecx
        shr     edx,4
        add     eax,edx
        and     ecx,15                  ; entry within the sector

dsk_load:
        ; get that sector into sec_buf.  EDI is the caller's (it holds
        ; fat_search's pattern!) - it must survive the read.
        cmp     eax,[sec_lba]
        je      dsk_cached
        push    eax
        push    ecx
        push    edi
        mov     ebx,eax
        mov     edi,OFFSET sec_buf
        call    vol_rd1
        pop     edi
        pop     ecx
        pop     eax
        jc      dsk_ioerr
        mov     [sec_lba],eax
dsk_cached:
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax

        ; ESI = sec_buf + (index & 15) * 32, for the root and for a
        ; chain alike: a cluster holds spc * 16 entries, a multiple of
        ; 16, so the entry's place in its sector is the index's low four
        ; bits whichever cluster it fell in.  (A chain used to divide
        ; by spc * 16 a second time here, for every entry looked at.)
        mov     esi,ebx
        and     esi,15
        shl     esi,5
        lea     esi,[sec_buf+esi]
        clc
        ret

dsk_offend:
        pop     eax                     ; the pushed ordinal
dsk_fail:
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        stc
        ret
dsk_ioerr:
        mov     dword ptr [sec_lba],-1
        jmp     short dsk_fail

;---------------------------------------------------------------------
; fat_dirupdate - write the directory sector in sec_buf back to disk.
;---------------------------------------------------------------------
fat_dirupdate:
        cmp     byte ptr [vol_fs],FS_EXFAT
        je      xv_update               ; the set the entry was made from
;---------------------------------------------------------------------
; dir_rawupdate - fat_dirupdate's FAT half, for exFAT's own entries
;---------------------------------------------------------------------
dir_rawupdate:
        pushad
        mov     ebx,[sec_lba]
        cmp     ebx,-1
        je      fdu_fail
        mov     al,[fat_drive]
        mov     cx,1
        mov     edi,OFFSET sec_buf
        call    disk_write
        jc      fdu_fail
        popad
        clc
        ret
fdu_fail:
        popad
        stc
        ret

;---------------------------------------------------------------------
; dir_extend - hang one zeroed cluster on the end of a chain directory
;              so it gains fresh entries.  CF if this is the fixed
;              root, the disk is full, or I/O fails.
;---------------------------------------------------------------------
dir_extend:
        cmp     byte ptr [vol_fs],FS_EXFAT
        je      xv_dirext
        pushad
        cmp     byte ptr [dc_isroot],0
        jne     dx_fail                 ; the fixed root cannot grow

        call    fat_alloc
        jc      dx_fail
        mov     ebx,eax                 ; EBX = the new cluster
        call    fat_zeroclus
        jc      dx_fail

        ; find the current tail and link it on
        mov     eax,[dc_start]
dx_tail:
        mov     ecx,eax
        call    fat_next
        cmp     eax,[fat_eoc]
        jb      dx_tail
        mov     eax,ecx
        mov     edx,ebx
        call    fat_setnext
        popad
        clc
        ret
dx_fail:
        popad
        stc
        ret

;=====================================================================
; Long-file-name collection (VFAT).
;
; An LFN is a chain of attribute-0Fh entries DIRECTLY BEFORE the 8.3
; entry it names, stored last part first: sequence N OR 40h, then N-1
; down to 1, then the real entry.  Each fragment carries 13 UCS-2
; characters and the checksum of the 8.3 name it belongs to.  The
; helpers below accumulate fragments during a directory walk;
; lfnw_seal, called at every REGULAR entry, decides whether a
; complete, checksum-matched chain landed on it - [lfn_ok] = 1 with
; the ASCIIZ name in lfn_buf and the chain's first index in
; [lfn_first].  Anything out of order - deleted entries, orphaned
; fragments left behind by a plain-DOS delete - just invalidates the
; accumulation, which is how Windows treats it too.
;=====================================================================
lfnw_reset:
        mov     byte ptr [lfn_expect],0
        ret

;---------------------------------------------------------------------
; lfnw_frag - feed one attr-0Fh entry (ESI, index EBX) to the
;             accumulator.  All registers preserved.
;---------------------------------------------------------------------
lfnw_frag:
        cmp     byte ptr [vol_fs],FS_EXFAT      ; an exFAT set's own entries
        je      lw_ret                          ; look like fragments, and are
        push    eax                             ; not FAT's
        push    ecx
        push    esi
        push    edi
        mov     al,[esi]                ; sequence byte
        test    al,40h
        jz      lw_cont
        and     al,3Fh                  ; chain starts: highest sequence
        jz      lw_bad
        cmp     al,20                   ; 20 fragments = 260 chars = max
        ja      lw_bad
        mov     [lfn_expect],al
        mov     ah,[esi+0Dh]
        mov     [lfn_ck],ah
        mov     [lfn_first],ebx
        movzx   edi,al                  ; terminate where the name ends
        imul    edi,13
        mov     byte ptr [lfn_buf+edi],0
        jmp     short lw_copy
lw_cont:
        and     al,3Fh
        jz      lw_bad
        mov     ah,[lfn_expect]
        sub     ah,1                    ; exactly the next one down,
        jz      lw_bad                  ; and never below 1
        cmp     al,ah
        jne     lw_bad
        mov     ah,[esi+0Dh]            ; same checksum all the way
        cmp     ah,[lfn_ck]
        jne     lw_bad
        mov     [lfn_expect],al
lw_copy:
        movzx   edi,byte ptr [lfn_expect]
        dec     edi
        imul    edi,13
        add     edi,OFFSET lfn_buf
        push    esi
        inc     esi                     ; chars 1-5 live at +1
        mov     ecx,5
        call    lw_ucs
        pop     esi
        push    esi
        add     esi,0Eh                 ; chars 6-11
        mov     ecx,6
        call    lw_ucs
        pop     esi
        push    esi
        add     esi,1Ch                 ; chars 12-13
        mov     ecx,2
        call    lw_ucs
        pop     esi
        jmp     short lw_out
lw_bad:
        mov     byte ptr [lfn_expect],0
lw_out:
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
lw_ret:
        ret

; lw_ucs - ECX UCS-2 characters at ESI -> bytes at EDI.  A character
;          from 0080h up is the byte the code page in use spells it
;          with (nls_fromuni, NLS.INC), and '_' when the page has no
;          such character; the 0000 terminator crosses as 0 and the
;          FFFF padding as '_', both landing past the real end.
;
; UNTIL 2026-11-29 THE LOW BYTE CROSSED AS IT WAS whenever the high one
; was zero, so an e with an acute accent written by Windows (00E9h)
; listed as E9h - a Greek theta on the screen - and could not be asked
; for by typing the letter, which is 82h.  lsx_cells is the other way.
lw_ucs:
        mov     ax,[esi]
        cmp     ax,80h
        jb      lw_u1                   ; ASCII, and the terminator
        cmp     ax,0FFFFh
        je      lw_ubad
        call    nls_fromuni             ; ECX and EDI are kept
        jnc     lw_u1
lw_ubad:
        mov     al,'_'
lw_u1:
        mov     [edi],al
        add     esi,2
        inc     edi
        loop    lw_ucs
        ret

;---------------------------------------------------------------------
; lfnw_seal - ESI -> the regular entry that follows the fragments.
;             Sets [lfn_ok] when a complete chain with the right
;             checksum precedes it; the accumulator is consumed
;             either way.  All registers preserved.
;---------------------------------------------------------------------
lfnw_seal:
        push    eax
        mov     byte ptr [lfn_ok],0

        ; A CD HAS NO FRAGMENTS TO SEAL, and it does not need any: a
        ; directory record carries its whole name, so iso_dosname has
        ; already put it in lfn_buf and said in [iso_lname] whether it
        ; differs from the 8.3 field.  THE QUESTION THE REST OF THE
        ; KERNEL ASKS IS THE SAME ONE - "has this entry a long name?" -
        ; so it is answered in the same place, and everything that
        ; consumes lfn_ok and lfn_buf works on a disc unchanged.
        cmp     byte ptr [vol_fs],FS_ISO        ; and exFAT the same: its set
        je      ls_whole                        ; has the name, xv_alias put
        cmp     byte ptr [vol_fs],FS_EXFAT      ; it in lfn_buf
        jne     ls_fat
ls_whole:
        mov     al,byte ptr [iso_lname]
        mov     byte ptr [lfn_ok],al
        jmp     short ls_out
ls_fat:
        cmp     byte ptr [lfn_expect],1 ; did the chain run down to 1?
        jne     ls_out
        call    lfn_cksum
        cmp     al,[lfn_ck]
        jne     ls_out
        mov     byte ptr [lfn_ok],1
ls_out:
        mov     byte ptr [lfn_expect],0
        pop     eax
        ret

;---------------------------------------------------------------------
; lfn_cksum - AL = the VFAT checksum of the 11-byte 8.3 name at ESI:
;             sum = ror8(sum) + byte over all eleven characters.
;             Everything else preserved.
;---------------------------------------------------------------------
lfn_cksum:
        push    ecx
        push    esi
        xor     al,al
        mov     ecx,11
lck_lp:
        ror     al,1
        add     al,[esi]
        inc     esi
        loop    lck_lp
        pop     esi
        pop     ecx
        ret

;---------------------------------------------------------------------
; lfn_tomb - tombstone the LFN chain preceding the entry fat_search
;            just found (EBX = its index).  Call BEFORE editing the
;            entry, and dir_seek again AFTER - the walk here may page
;            a different sector into the cache.  No-op when the hit
;            carried no chain.  This is what keeps our deletes and
;            renames from strewing orphaned fragments around.
;---------------------------------------------------------------------
lfn_tomb:
        cmp     byte ptr [lfn_ok],0
        je      lt_out
        cmp     byte ptr [vol_fs],FS_EXFAT      ; the name is in the set, and
        je      lt_out                          ; goes when the set does
        pushad
        mov     edx,[lfn_first]
lt_lp:
        cmp     edx,ebx
        jae     lt_done
        push    ebx
        push    edx
        mov     ebx,edx
        call    dir_seek
        jc      lt_pop
        mov     byte ptr [esi],0E5h
        call    fat_dirupdate
lt_pop:
        pop     edx
        pop     ebx
        inc     edx
        jmp     short lt_lp
lt_done:
        popad
        mov     byte ptr [lfn_ok],0
lt_out:
        ret

;=====================================================================
; The write side (v0.12): alias generation and chain creation.
;=====================================================================

;---------------------------------------------------------------------
; lfn_alias - make a unique ~N 8.3 alias for the long name at ESI
;             (ECX characters) in the CONTEXT directory, Win95 style:
;             an up-cased basis from the name part (spaces and dots
;             dropped, characters 8.3 cannot hold turned into '_'),
;             '~N' spliced in so the whole stays within 8, and the
;             extension taken from after the LAST dot.  N counts up
;             until the candidate is unclaimed; the winner lands in
;             name_buf.  Trashes [srch_attr].  CF when 9999
;             candidates are somehow all taken.
;---------------------------------------------------------------------
lfn_alias:
        pushad

        ; leading dots carry no basis material (".profile")
la_skipdot:
        or      ecx,ecx
        jz      la_split
        cmp     byte ptr [esi],'.'
        jne     la_split
        inc     esi
        dec     ecx
        jmp     short la_skipdot

la_split:
        ; EDX = offset of the LAST dot, or -1 when there is none
        mov     edx,-1
        xor     ebx,ebx
la_dot:
        cmp     ebx,ecx
        jae     la_basis
        cmp     byte ptr [esi+ebx],'.'
        jne     la_d1
        mov     edx,ebx
la_d1:
        inc     ebx
        jmp     short la_dot

la_basis:
        ; collect up to 8 basis characters from before that dot
        push    esi
        push    ecx
        cmp     edx,-1
        je      la_blim
        mov     ecx,edx                 ; only the name part
la_blim:
        mov     edi,OFFSET la_base
        xor     ebx,ebx
la_b1:
        or      ecx,ecx
        jz      la_bdone
        cmp     ebx,8
        jae     la_bdone
        mov     al,[esi]
        inc     esi
        dec     ecx
        cmp     al,' '
        jbe     la_b1                   ; spaces and control vanish
        cmp     al,'.'
        je      la_b1                   ; embedded dots vanish
        call    la_map
        mov     [edi+ebx],al
        inc     ebx
        jmp     short la_b1
la_bdone:
        mov     [la_blen],ebx
        pop     ecx
        pop     esi

        ; and up to 3 extension characters from after it
        xor     ebx,ebx
        cmp     edx,-1
        je      la_edone
        push    esi
        push    ecx
        lea     esi,[esi+edx+1]
        sub     ecx,edx
        dec     ecx                     ; chars after the dot
        mov     edi,OFFSET la_ext
la_e1:
        or      ecx,ecx
        jz      la_epop
        cmp     ebx,3
        jae     la_epop
        mov     al,[esi]
        inc     esi
        dec     ecx
        cmp     al,' '
        jbe     la_e1
        call    la_map
        mov     [edi+ebx],al
        inc     ebx
        jmp     short la_e1
la_epop:
        pop     ecx
        pop     esi
la_edone:
        mov     [la_elen],ebx

        mov     dword ptr [la_num],1
la_try:
        ; render N's digits (most significant first)
        mov     eax,[la_num]
        xor     ecx,ecx
        mov     ebx,10
la_div:
        xor     edx,edx
        div     ebx
        push    edx
        inc     ecx
        or      eax,eax
        jnz     la_div
        mov     [la_ndig],ecx
        mov     edi,OFFSET la_dig
la_dpop:
        pop     eax
        add     al,'0'
        mov     [edi],al
        inc     edi
        loop    la_dpop

        ; the candidate: basis chars, '~', digits, extension
        mov     edi,OFFSET name_buf
        mov     ecx,11
        mov     al,' '
la_blank:
        mov     [edi],al
        inc     edi
        loop    la_blank

        mov     edx,7                   ; 8 minus the '~' minus digits
        sub     edx,[la_ndig]
        cmp     edx,[la_blen]
        jbe     la_keep
        mov     edx,[la_blen]
la_keep:
        push    esi
        mov     edi,OFFSET name_buf
        mov     esi,OFFSET la_base
        mov     ecx,edx
        rep     movsb
        mov     byte ptr [edi],'~'
        inc     edi
        mov     esi,OFFSET la_dig
        mov     ecx,[la_ndig]
        rep     movsb
        mov     edi,OFFSET name_buf+8
        mov     esi,OFFSET la_ext
        mov     ecx,[la_elen]
        rep     movsb
        pop     esi

        ; unclaimed?  A lookup by name sees files, directories, the
        ; hidden and the system alike - anything wearing it counts.
        call    fat_srchname
        jc      la_free
        inc     dword ptr [la_num]
        cmp     dword ptr [la_num],10000
        jb      la_try
        popad
        stc
        ret
la_free:
        popad
        clc
        ret

; la_map - AL to its 8.3 self: letters up-cased, characters that
;          cannot live in an 8.3 name turned into '_'.
la_map:
        cmp     al,80h
        jae     nls_upname              ; the country's capital (its carry
                                        ; is nobody's here)
        cmp     al,'a'
        jb      la_m1
        cmp     al,'z'
        ja      la_m1
        sub     al,20h
        ret
la_m1:
        call    ch_no83
        je      la_mbad
        cmp     al,'"'
        je      la_mbad
        ret
la_mbad:
        mov     al,'_'
        ret

; ch_no83 - ZF set when AL is one of + , ; = [ ]: the characters a long
;           name may hold and an 8.3 name may not.  Windows 98 gives a
;           new name holding one a long name and a ~N alias (A_B~1.TXT
;           for "A+B.TXT"); MS-DOS 6.22 refuses it.  Every register kept.
;           The alias maker, the 8.3 converter and rp_newname ask it.
ch_no83:
        cmp     al,'+'
        je      cn8_out
        cmp     al,','
        je      cn8_out
        cmp     al,';'
        je      cn8_out
        cmp     al,'='
        je      cn8_out
        cmp     al,'['
        je      cn8_out
        cmp     al,']'
cn8_out:
        ret

; ch_bad - ZF set when AL is a character no name may hold, long or 8.3:
;          a control character, or " : < > |.  ('*' and '?' are a
;          pattern's, and each caller says what they are to it.)  Every
;          register kept.  rp_newname asks it of a new name, and 60h and
;          7160h of a path (rp_chktext, PATH.INC).
ch_bad:
        cmp     al,20h
        jae     cbd_print
        cmp     al,al                   ; ZF: a control character
        ret
cbd_print:
        cmp     al,'"'
        je      cbd_out
        cmp     al,':'
        je      cbd_out
        cmp     al,'<'
        je      cbd_out
        cmp     al,'>'
        je      cbd_out
        cmp     al,'|'
cbd_out:
        ret

;---------------------------------------------------------------------
; lfn_store - write the LFN chain for the name at ESI (ECX chars, the
;             alias already in name_buf) into the context directory.
;             Claims ceil(len/13)+1 CONTIGUOUS free slots - VFAT
;             fragments must directly precede their 8.3 entry in
;             enumeration order - growing a chain directory as needed.
;             The fragments are written through; the LAST slot is left
;             for the caller's 8.3 entry: EBX = its index, ESI -> its
;             32 bytes, freshly dir_seek'd.  CF when the directory can
;             neither offer nor grow the run.
;
; lfn_storeat - the same, into a run the caller has already chosen:
;               EBX = its first index.  56h uses it to put a new long
;               name where the old one was, so a rename in place stays
;               in place.  The caller answers for the run being free
;               (or its own) and long enough.
;---------------------------------------------------------------------
lfn_storeat:
        push    ecx
        push    edx
        push    edi
        call    lst_size
        mov     [lst_start],ebx
        jmp     lst_have

lfn_store:
        cmp     byte ptr [vol_fs],FS_EXFAT
        je      xv_lfnstore             ; a set reserved, the name kept
        push    ecx
        push    edx
        push    edi
        call    lst_size

        ; hunt for a contiguous run of free entries
        xor     ebx,ebx
        xor     edx,edx                 ; EDX = run length so far
lst_scan:
        call    dir_seek
        jnc     lst_look
        call    dir_extend              ; chain directories can grow
        jc      lst_fail
        call    dir_seek                ; same index - now a fresh,
        jc      lst_fail                ; zeroed cluster
lst_look:
        mov     al,[esi]
        or      al,al
        jz      lst_free
        cmp     al,0E5h
        je      lst_free
        xor     edx,edx                 ; occupied: run broken
        jmp     short lst_next
lst_free:
        or      edx,edx
        jnz     lst_run
        mov     [lst_start],ebx
lst_run:
        inc     edx
        cmp     edx,[lst_need]
        je      lst_have
lst_next:
        inc     ebx
        jmp     short lst_scan

lst_have:
        push    esi                     ; checksum of the alias
        mov     esi,OFFSET name_buf
        call    lfn_cksum
        pop     esi
        mov     [lst_ck],al

        ; write the fragments, last part first: the highest sequence
        ; (wearing 40h) at the run start, down to 1 just before the
        ; 8.3 slot
        mov     edx,[lst_frag]          ; EDX = sequence this entry
        mov     ebx,[lst_start]
lst_wr:
        or      edx,edx
        jz      lst_done
        call    dir_seek
        jc      lst_fail
        push    ecx                     ; blank the 32 bytes
        push    edi
        mov     edi,esi
        xor     eax,eax
        mov     ecx,8
        rep     stosd
        pop     edi
        pop     ecx
        mov     eax,edx                 ; sequence byte, attr, checksum
        cmp     ebx,[lst_start]
        jne     lst_seq
        or      al,40h
lst_seq:
        mov     [esi],al
        mov     byte ptr [esi+11],ATTR_LFN
        mov     al,[lst_ck]
        mov     [esi+13],al

        push    edx                     ; the 13 character cells
        mov     eax,edx
        dec     eax
        imul    eax,13
        mov     [lst_pos],eax           ; first character this one holds
        push    edi
        lea     edi,[esi+1]             ; cells 1-5
        mov     ecx,5
        call    lsx_cells
        lea     edi,[esi+0Eh]           ; cells 6-11
        mov     ecx,6
        call    lsx_cells
        lea     edi,[esi+1Ch]           ; cells 12-13
        mov     ecx,2
        call    lsx_cells
        pop     edi
        pop     edx
        call    fat_dirupdate
        jc      lst_fail
        inc     ebx
        dec     edx
        jmp     short lst_wr

lst_done:
        call    dir_seek                ; EBX = the 8.3 slot, handed
        jc      lst_fail                ; back seek'd for the caller
        pop     edi
        pop     edx
        pop     ecx
        clc
        ret
lst_fail:
        pop     edi
        pop     edx
        pop     ecx
        stc
        ret

; lst_size - the name at ESI (ECX chars) -> [lst_txt]/[lst_len], and
;            how many slots it takes: [lst_frag] fragments, [lst_need]
;            with the 8.3 entry.  Trashes EAX, ECX and EDX.
lst_size:
        mov     [lst_txt],esi
        mov     [lst_len],ecx
        mov     eax,ecx                 ; fragments = ceil(len / 13)
        add     eax,12
        xor     edx,edx
        mov     ecx,13
        div     ecx
        mov     [lst_frag],eax
        inc     eax
        mov     [lst_need],eax          ; plus the 8.3 slot itself
        ret

; lsx_cells - fill ECX UCS-2 cells at EDI: [lst_pos] indexes the name
;             ([lst_txt]/[lst_len]); a character crosses as what it is
;             in the code page in use (nls_touni: itself below 80h),
;             the terminator as 0000, everything past it as FFFF.
;             Advances EDI and [lst_pos].
lsx_cells:
        push    eax
        push    ebx
lsx_lp:
        mov     eax,[lst_pos]
        cmp     eax,[lst_len]
        ja      lsx_pad
        je      lsx_term
        mov     ebx,[lst_txt]
        mov     al,[ebx+eax]
        call    nls_touni               ; -> AX
        mov     [edi],ax
        jmp     short lsx_adv
lsx_term:
        mov     word ptr [edi],0
        jmp     short lsx_adv
lsx_pad:
        mov     word ptr [edi],0FFFFh
lsx_adv:
        inc     dword ptr [lst_pos]
        add     edi,2
        loop    lsx_lp
        pop     ebx
        pop     eax
        ret

;---------------------------------------------------------------------
; rp_plain - what resolve_parent left is one plain name: not a
;            directory ("\", ".."), and no wildcard in it.  CF set when
;            it is not.  EDI = OFFSET name_buf; nothing else changed.
;            Create, open, delete, MD, RD, rename, the attribute call
;            and EXEC each asked this in five lines.
; rp_newname - rp_plain for a name about to be MADE: a new file, a new
;            directory, the new name of a rename.  CF as well when the
;            name holds a character no name may: a control character, or
;            " * ? < > | (and ':', below).  Windows 98 refuses each of
;            them in a long name and in an 8.3 one, and MS-DOS 6.22 in
;            any name, with the
;            answers a wildcard gets - so a caller gives this CF its
;            wildcard answer (rp_noname is 0).  The wildcard test alone
;            missed them all, and '*' and '?' past the eighth character
;            as well: it reads the 8.3 rendering, which has dropped
;            them.  The text tested is the final component as typed
;            (rp_fptr, rp_flen).  A name already on the disk is not
;            tested, so a file made before this can still be opened,
;            renamed and deleted.
;            ':' TOO, past a drive's own: both of them refuse it in every
;            name, with the same answers, and MS-DOS 6.22 refuses "NUL:"
;            and "CON:" themselves - the device without its colon is the
;            shells' business, which take one ':' off a redirection's
;            name and COPY's as 6.22's COMMAND.COM does.  Until 2026-12-07
;            "ECHO x > NUL:" made a file called NUL: here.
;            + , ; = [ ] MAKE A LONG NAME.  No 8.3 entry may hold one,
;            and until 2026-12-07 one in a name shaped like 8.3 went
;            straight into the entry (A+B.TXT).  Windows 98 makes such a
;            name a long name with a ~N alias (A_B~1.TXT) through 716Ch,
;            7139h and 7156h, and MS-DOS 6.22 refuses it - 3Ch 2, 39h 3,
;            56h 3, as a wildcard; so does Windows 98 through 3Ch and 39h,
;            whatever the name's shape.  So here: the 71h calls, and the
;            classic ones from PM-DOS's own programs and the kernel, whose
;            classic calls make long names (CMD.EXE's COPY and REN and MD
;            make theirs that way), make the long name and its alias
;            (rp_flong is set for them); a DOS program's classic call, and
;            any call under LFN=OFF, is refused (nm_dosplain, INT21.INC).
; dir_newslot - a slot for the new name resolve_parent left: a name
;            only a long name can spell gets its ~N alias (into
;            name_buf) and its chain, any other the first free entry.
;            -> EBX = the slot, ESI -> the entry.  CF when there is no
;            alias left or no room.  ECX is used.
; fat_srchname - fat_search for name_buf from the directory's first
;            entry, a directory counting as a match: it sets
;            srch_attr, EBX and EDI and falls into fat_search.
;---------------------------------------------------------------------
rp_plain:
        mov     edi,OFFSET name_buf
        cmp     byte ptr [rp_noname],0
        je      chk_wild                ; (its carry: a wildcard)
        stc
        ret

rp_newname:
        call    rp_plain
        jc      rpn_out
        push    eax
        push    ecx
        push    esi
        xor     ah,ah                   ; AH = 1: one of + , ; = [ ] seen
        mov     esi,[rp_fptr]
        mov     ecx,[rp_flen]
        jecxz   rpn_ok
rpn_lp:
        mov     al,[esi]
        call    ch_bad                  ; a control character, " : < > |
        je      rpn_bad
        cmp     al,'*'
        je      rpn_bad
        cmp     al,'?'
        je      rpn_bad
        call    ch_no83
        jne     rpn_next
        mov     ah,1
rpn_next:
        inc     esi
        loop    rpn_lp
        or      ah,ah
        jz      rpn_ok
        cmp     byte ptr [lfn_on],0     ; no long names: as MS-DOS 6.22
        je      rpn_bad
        call    nm_dosplain             ; a DOS program's classic call:
        jc      rpn_bad                 ; as MS-DOS 6.22 too
        mov     byte ptr [rp_flong],1   ; anything else: a long name
rpn_ok:
        pop     esi
        pop     ecx
        pop     eax
        clc
rpn_out:
        ret
rpn_bad:
        pop     esi
        pop     ecx
        pop     eax
        stc
        ret

dir_newslot:
        cmp     byte ptr [rp_flong],0
        je      fat_findfree
        mov     esi,[rp_fptr]
        mov     ecx,[rp_flen]
        call    lfn_alias               ; -> name_buf = the unique alias
        jc      dns_out
        mov     esi,[rp_fptr]
        mov     ecx,[rp_flen]
        jmp     lfn_store               ; fragments in; EBX/ESI = the slot
dns_out:
        ret

;---------------------------------------------------------------------
; srch_labelonly - AL = a search attribute.  ZF set when it asks for the
;                  volume label alone: 08h, read-only, archive and
;                  SRCH_FILTER not counted (DOS4SRC dos\dir.asm,
;                  attr_ignore; MS-DOS 6.22 answers 09h and 28h as 08h,
;                  measured, FCB2.TXT).  Registers kept.
; srch_labelroot - the same question; when the answer is yes the
;                  context is put on the volume's root, where the label
;                  is, whatever directory the search named - as DOS puts
;                  it (FindEntry's SETROOTSRCH): 11h and 4Eh with 08h
;                  from a subdirectory found nothing until 2026-12-20.
;---------------------------------------------------------------------
srch_labelonly:
        push    eax
        and     al,0FFh AND NOT (ATTR_READONLY OR ATTR_ARCHIVE OR SRCH_FILTER)
        cmp     al,ATTR_VOLUME
        pop     eax
        ret
srch_labelroot:
        call    srch_labelonly
        jne     slbr_out
        call    ctx_root
slbr_out:
        ret

;=====================================================================
; fat_search - find a directory entry in the context directory.
;
;   EBX = index to start at, EDI = 11-character pattern ('?' wild)
;   [srch_attr] = 08h alone (srch_labelonly): volume labels only
;                 else: files, plus directories when bit 4 is set,
;                 plus the volume label when bit 3 is
;   [srch_long] = ASCIIZ-fragment pointer ([srch_llen] chars): a long
;                 name to ALSO accept, case-insensitively, when the
;                 8.3 pattern says no.  CONSUMED - cleared on every
;                 exit, so each search must be armed afresh.
;                 resolve_parent arms it for the final component.
;
; CF clear: EBX = hit index, ESI -> the live entry (sec_buf).  When
; the hit carried a long name, [lfn_ok] = 1 with the name in lfn_buf
; and the chain's first index in [lfn_first] - lfn_tomb consumes them.
;=====================================================================
fat_srchname:
        mov     byte ptr [srch_attr],ATTR_DIR
        xor     ebx,ebx
        mov     edi,OFFSET name_buf
fat_search:
        call    lfnw_reset              ; no leftovers from last time
        mov     byte ptr [lfn_ok],0
        cmp     byte ptr [fat_ok],0
        je      fsr_fail
fsr_loop:
        call    dir_seek
        jc      fsr_fail

        mov     al,[esi]
        or      al,al                   ; 00 = nothing further
        jz      fsr_fail
        cmp     al,0E5h                 ; deleted: breaks any chain
        je      fsr_del

        mov     al,[esi+DE_ATTR]
        and     al,ATTR_LFN
        cmp     al,ATTR_LFN             ; a long-name fragment: collect
        jne     fsr_real                ; it and move along
        call    lfnw_frag
        jmp     fsr_next
fsr_del:
        call    lfnw_reset
        jmp     fsr_next

fsr_real:
        call    lfnw_seal               ; publish any finished chain

        ; THE VOLUME LABEL IS FOUND BY ANY SEARCH WITH 08h IN IT, and a
        ; search for 08h alone finds nothing else (srch_labelonly), as
        ; DOS finds it (DOS4SRC dos\dir.asm, FindEntry; MS-DOS 6.22,
        ; measured, FCB2.TXT).  Any 08h made a label search until
        ; 2026-12-20: 4Eh and 11h with 0Ah, 18h or 3Fh found no file.
        mov     al,[esi+DE_ATTR]        ; the 0Fh LFN case was peeled off
        and     al,ATTR_VOLUME OR ATTR_DIR      ; above, so a fragment
        cmp     al,ATTR_VOLUME                  ; cannot pass as the label
        jne     fsr_notvol
        test    byte ptr [srch_attr],ATTR_VOLUME
        jz      fsr_next                ; not asked for
        jmp     short fsr_match
fsr_notvol:
        test    byte ptr [esi+DE_ATTR],ATTR_VOLUME
        jnz     fsr_next                ; 08h with 10h: no kind of entry
        mov     al,[srch_attr]
        call    srch_labelonly
        je      fsr_next                ; the label alone was asked for

        test    byte ptr [srch_attr],SRCH_FILTER
        jz      fsr_notdir              ; a lookup by name sees everything
        mov     al,[esi+DE_ATTR]        ; hidden/system stay out of a
        and     al,ATTR_HIDDEN OR ATTR_SYSTEM   ; directory search unless
        jz      fsr_notdir                      ; the caller asked
        mov     ah,[srch_attr]
        not     ah
        and     al,ah                   ; attributes not asked for
        jnz     fsr_next
fsr_notdir:
        test    byte ptr [esi+DE_ATTR],ATTR_DIR
        jz      fsr_match
        test    byte ptr [srch_attr],ATTR_DIR
        jz      fsr_next                ; directories only when asked for
fsr_match:
        push    ecx
        push    esi
        push    edi
        mov     ecx,11
fsr_cmp:
        mov     al,[edi]
        cmp     al,'?'
        je      fsr_wild
        cmp     al,[esi]
        je      fsr_wild
        ; NOT THE SAME BYTE - BUT IS IT THE SAME LETTER?  The pattern is
        ; in capitals by the country's table.  A name an earlier kernel
        ; stored has its letters from 80h up as they were typed, so the
        ; entry's byte is put in capitals too before the answer is no.
        mov     ah,al
        mov     al,[esi]
        cmp     al,80h
        jb      fsr_miss
        call    nls_upname
        cmp     al,ah
        jne     fsr_miss
fsr_wild:
        inc     esi
        inc     edi
        loop    fsr_cmp
        pop     edi
        pop     esi
        pop     ecx

        ; THE 8.3 PATTERN MATCHED - AND THAT IS NOT ALWAYS ENOUGH.
        ;
        ; When the name the caller typed could not BE written in 8.3,
        ; the pattern in EDI is not that name: it is what fn_conv made
        ; of it by throwing characters away.  Asking for
        ; "SUBQ.CMDCMDTEST.CMD" produces the pattern "SUBQ    CMD",
        ; which matches a real file called SUBQ.CMD - so the open
        ; succeeded and handed back a DIFFERENT FILE with no error
        ; anywhere.  v0.11 fixed the half of this where the truncated
        ; name was silently CREATED; this is the half where it is
        ; silently FOUND, and it is the worse half, because creating
        ; the wrong name leaves evidence and opening the wrong file
        ; does not.
        ;
        ; So when the resolver armed a long match BECAUSE the
        ; conversion was lossy, only the long name may answer.  The
        ; 8.3 hit falls through to the same comparison a miss does.
        ;
        ; UNDER LFN=OFF IT STANDS, and that is deliberate rather than
        ; a gap: LFN=OFF means "behave like a DOS that has never heard
        ; of long names", and such a DOS parses the name to SUBQ.CMD
        ; and opens SUBQ.CMD.  Refusing there would be neither the old
        ; behaviour nor the new one.
        cmp     byte ptr [srch_lonly],0
        je      fsr_hit
        cmp     byte ptr [lfn_on],0
        je      fsr_hit
        jmp     short fsr_long

fsr_hit:
        mov     dword ptr [srch_long],0 ; consumed
        mov     byte ptr [srch_lonly],0
        clc
        ret

fsr_miss:
        pop     edi
        pop     esi
        pop     ecx
        ; the 8.3 side said no - does the long name say yes?
fsr_long:
        cmp     byte ptr [lfn_on],0     ; not under LFN=OFF: strict
        je      fsr_next                ; 8.3, exactly as real DOS
        cmp     dword ptr [srch_long],0
        je      fsr_next
        cmp     byte ptr [lfn_ok],0
        je      fsr_next
        push    ecx
        push    esi
        push    edi
        mov     esi,[srch_long]
        mov     ecx,[srch_llen]
        mov     edi,OFFSET lfn_buf
fsr_lcmp:
        or      ecx,ecx
        jz      fsr_lend
        mov     al,[esi]
        call    nls_uplong              ; small and capital are one letter,
        mov     ah,al                   ; by the country's table as well
        mov     al,[edi]
        call    nls_uplong
        cmp     al,ah
        jne     fsr_lmiss
        inc     esi
        inc     edi
        dec     ecx
        jmp     short fsr_lcmp
fsr_lend:
        cmp     byte ptr [edi],0        ; the whole name, not a prefix
        jne     fsr_lmiss
        pop     edi
        pop     esi
        pop     ecx
        jmp     short fsr_hit
fsr_lmiss:
        pop     edi
        pop     esi
        pop     ecx
fsr_next:
        inc     ebx
        jmp     fsr_loop
fsr_fail:
        mov     dword ptr [srch_long],0 ; consumed either way
        mov     byte ptr [srch_lonly],0
        stc
        ret

; fsr_fold - AL to upper case; letters only, so '@' stays clear of '`'.
;            THE KERNEL'S ONE CASE FOLD for a to z: CONFIG.SYS, the FCB
;            parser, CD names and the DOS box's program names each had
;            these same six instructions under a name of their own.
fsr_fold:
        cmp     al,'a'
        jb      fsr_fret
        cmp     al,'z'
        ja      fsr_fret
        sub     al,20h
fsr_fret:
        ret

;=====================================================================
; fat_findfree - find (or make) a free slot in the context directory.
;                EBX = index, ESI -> entry.  CF if the directory can
;                neither offer nor grow one.
;=====================================================================
fat_findfree:
        cmp     byte ptr [vol_fs],FS_EXFAT
        je      xv_findfree             ; three entries, for an 8.3 name
        xor     ebx,ebx
        jmp     short fff_lp

; fat_findfrom - fat_findfree from index EBX on, for a caller that knows
;                every entry below it is in use (RECYCLE.INC).  FAT only.
fat_findfrom:
fff_lp:
        call    dir_seek
        jc      fff_grow
        mov     al,[esi]
        or      al,al
        jz      fff_have
        cmp     al,0E5h
        je      fff_have
        inc     ebx
        jmp     short fff_lp
fff_have:
        clc
        ret
fff_grow:
        call    dir_extend              ; chain dirs can gain a cluster
        jc      fff_full
        call    dir_seek                ; same index again - now valid
        jc      fff_full
        clc
        ret
fff_full:
        stc
        ret

;=====================================================================
; fn_conv - convert one path component to a padded 8.3 pattern.
;
;   ESI = text (stops at '\', '/' or NUL - left pointing AT the stop)
;   EDI = receives 11 bytes, uppercased, '*' expanded to '?'
;
; CF set if the component is empty.  [fc_long] is set when the 8.3
; rendering LOST something - a truncated part, a space, an extra dot,
; a leading dot - i.e. when only a long name could spell what was
; typed.  The resolver then matches the raw text against LFNs instead
; of trusting the mangled pattern, which used to open the WRONG file:
; "LONGFILENAME.TXT" truncated to LONGFILE.TXT and matched it.
; [fc_x83] is set to RPL_NO83 when the component holds one of + , ; = [ ]
; (ch_no83): the pattern keeps them and still matches an 8.3 entry an
; older kernel wrote with one, but such a name made now is a long name
; with a ~N alias (rp_newname) that the pattern does not match, so the
; resolver lets its long text match too (rp_armlong, PATH.INC).  The
; caller clears both flags.
;=====================================================================
fn_conv:
        push    ebx
        push    ecx
        push    edx
        push    edi

        push    edi                     ; blank the output to spaces
        mov     ecx,11
        mov     ah,' '
fc_blank:
        mov     [edi],ah
        inc     edi
        loop    fc_blank
        pop     edi

        xor     ecx,ecx                 ; chars taken this part
        mov     edx,8                   ; chars allowed
        xor     ebx,ebx                 ; total chars consumed
fc_ch:
        mov     ah,[esi]
        or      ah,ah
        jz      fc_end
        cmp     ah,'\'
        je      fc_end
        cmp     ah,'/'
        je      fc_end
        inc     ebx
        cmp     ah,'.'
        je      fc_dot
        cmp     ah,'*'
        je      fc_star
        cmp     ah,' '                  ; a space cannot live in 8.3
        jne     fc_case
        ; ...EXCEPT AT THE END, where it is what 8.3 is padded with.
        ; MS-DOS packs a component into its eleven blank-filled bytes
        ; and a blank after the last character is indistinguishable
        ; from the padding, so "DOSX.EXE " opens DOSX.EXE (DOS4SRC
        ; fcb.asm, NameTrans).  WfW 3.11's Setup depends on it: SETUP.INF
        ; spells the program it starts Windows with "dosx.exe ", and an
        ; EXEC of that came back "file not found" here, so Setup copied
        ; its files and then quietly gave up (2026-10-07).  A blank in
        ; the MIDDLE of a name is still long-name territory.
        push    esi
fc_trail:
        inc     esi
        mov     al,[esi]
        cmp     al,' '
        je      fc_trail
        or      al,al
        jz      fc_trailend
        cmp     al,'\'
        je      fc_trailend
        cmp     al,'/'
        je      fc_trailend
        pop     esi                     ; more name follows: long
        mov     byte ptr [fc_long],1
        jmp     short fc_case
fc_trailend:
        add     esp,4                   ; trailing blanks: skip them all
        jmp     fc_ch
fc_case:
        ; in capitals, by the country's table from 80h up (nls_upname).
        ; A LOST ACCENT IS A LOSS like a part cut short: the 8.3 pattern
        ; no longer spells what was typed, so only a long name may
        ; answer for it.
        push    eax
        mov     al,ah
        call    ch_no83                 ; + , ; = [ ]: kept, but a long
        jne     fc_ok83                 ; name may answer for it too
        mov     byte ptr [fc_x83],RPL_NO83
fc_ok83:
        call    nls_upname
        jnc     fc_folded
        mov     byte ptr [fc_long],1
fc_folded:
        mov     [esp+1],al              ; AH of the EAX that comes back
        pop     eax
fc_store:
        cmp     ecx,edx
        jae     fc_trunc                ; truncation = long territory
        mov     [edi],ah
        inc     edi
        inc     ecx
fc_skip:
        inc     esi
        jmp     short fc_ch
fc_trunc:
        mov     byte ptr [fc_long],1
        jmp     short fc_skip

fc_star:
fc_star1:
        cmp     ecx,edx
        jae     fc_starx
        mov     byte ptr [edi],'?'
        inc     edi
        inc     ecx
        jmp     short fc_star1
fc_starx:
        inc     esi
        jmp     short fc_ch

fc_dot:
        ; "." and ".." are literal names, not name.ext splits
        cmp     ebx,1                   ; first char of the component?
        jne     fc_dotsplit
        mov     byte ptr [edi],'.'
        inc     edi
        inc     ecx
        inc     esi
        cmp     byte ptr [esi],'.'      ; ".." ?
        jne     fc_dot1
        mov     byte ptr [edi],'.'
        inc     edi
        inc     ecx
        inc     esi
        inc     ebx
fc_dot1:
        ; a name that merely STARTS with a dot (".profile") is not a
        ; legal 8.3 name at all - only an LFN can spell it
        mov     ah,[esi]
        or      ah,ah
        jz      fc_ch
        cmp     ah,'\'
        je      fc_ch
        cmp     ah,'/'
        je      fc_ch
        mov     byte ptr [fc_long],1
        jmp     fc_ch
fc_dotsplit:
        cmp     edx,3                   ; a SECOND dot: "a.b.c" is
        jne     fc_dosplit2             ; long-name territory too
        ; AND THE REST OF THE NAME IS LOST, as a part cut short is: no
        ; field is left to hold it.  Until 2026-12-27 a second dot moved
        ; EDI to the end of the extension and gave it three more
        ; characters, so "A.B.CDE" wrote 3 bytes past the 11 and every
        ; further dot 3 more - past the last of rp_names into rp_lptr,
        ; and past names_83's stack buffer into its return address.  The
        ; 11 bytes come out as they did; only the writes beyond them go.
        mov     byte ptr [fc_long],1
        mov     ecx,edx                 ; the field is full: fc_trunc
        inc     esi
        jmp     fc_ch
fc_dosplit2:
        mov     eax,edx                 ; jump to the extension field
        sub     eax,ecx
        add     edi,eax
        xor     ecx,ecx
        mov     edx,3
        inc     esi
        jmp     fc_ch

fc_end:
        pop     edi
        or      ebx,ebx                 ; empty component?
        jz      fc_fail
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret
fc_fail:
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret

;=====================================================================
; chk_wild - CF set if the 11-byte pattern at EDI contains '?'.
;=====================================================================
chk_wild:
        push    ecx
        push    edi
        mov     ecx,11
cw_lp:
        cmp     byte ptr [edi],'?'
        je      cw_wild
        inc     edi
        loop    cw_lp
        pop     edi
        pop     ecx
        clc
        ret
cw_wild:
        pop     edi
        pop     ecx
        stc
        ret
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; Filesystem state
;
; vol_state..vol_state_end is ONE volume: geometry, FAT caches (dirty
; flags included) and the current directory.  vol_select swaps it with
; the per-drive copies in vol_slots.  The directory context (dc_*) and
; the plain sector/cluster caches stay outside: they are per-operation
; scratch, invalidated on a swap rather than preserved.
;=====================================================================
srch_attr   db  0                       ; attribute filter for fat_search
cur_vol     db  0                       ; logical drive held in vol_state
fc_long     db  0                       ; fn_conv: 8.3 rendering was lossy
fc_x83      db  0                       ; fn_conv: RPL_NO83, + , ; = [ ] in it

; long-name search and collection state (per-operation scratch)
srch_long   dd  0                       ; ASCIIZ fragment to also match
srch_llen   dd  0                       ; its length in characters

; ...and whether it is the ONLY thing allowed to match.  Set beside
; srch_long by whoever armed it, when the 8.3 rendering of the name
; lost information and therefore describes some other file.  Cleared
; wherever srch_long is, because a leftover here would refuse a
; perfectly ordinary lookup and the symptom - "file not found" for a
; file that is plainly there - would point nowhere near this byte.
srch_lonly  db  0
            db  0,0,0
lfn_expect  db  0                       ; next sequence number due, 0 = idle
lfn_ok      db  0                       ; a chain sealed onto the last entry
lfn_ck      db  0                       ; the chain's 8.3 checksum
            db  0
lfn_first   dd  0                       ; index of the chain's first entry
lfn_buf     db  LFN_MAX + 4 dup(0)      ; the collected name, ASCIIZ

; write-side scratch: alias generation (la_*) and chain storing (lst_*)
la_base     db  8 dup(0)                ; the alias basis characters
la_ext      db  3 dup(0)                ; and extension
la_dig      db  5 dup(0)                ; N rendered as digits
la_blen     dd  0
la_elen     dd  0
la_num      dd  0                       ; the ~N being tried
la_ndig     dd  0
lst_txt     dd  0                       ; the long name being written
lst_len     dd  0
lst_frag    dd  0                       ; fragments it needs
lst_need    dd  0                       ; fragments + the 8.3 slot
lst_start   dd  0                       ; first index of the free run
lst_pos     dd  0                       ; character cursor for lsx_cells
lst_ck      db  0                       ; the alias checksum
            db  0,0,0

; A SYSTEM setting, not a volume's - deliberately outside vol_state,
; where a volume swap could never overwrite it.  LFN=OFF in
; CONFIG.SYS clears it: 71xxh answers 7100h and the classic calls
; match strict 8.3 only.  Deletes and renames still tombstone LFN
; fragments - invisible to an 8.3 world, and it keeps the volume
; clean for the next LFN=ON boot.
lfn_on      db  1
            db  0,0,0

; The kept free counts' common clock, also outside vol_state: a raw
; write through F1h moves it, and every volume's count made before
; that is counted again (fat_freecount).  fat_nxerr is fat_next saying
; that it could not read an entry.
fat_nfepoch dd  0
fat_nxerr   db  0
            db  0,0,0

vol_state:
fat_ok      db  0
fat_drive   db  0                       ; BIOS drive of this volume
fat_type    db  0                       ; 12, 16 or 32
fat12_dirty db  0
fatsec_dirty db 0
vol_fs      db  0                       ; FS_FAT or FS_ISO - out of the pad
                                        ; that was already here, so
                                        ; VOL_STATE_SIZE does not move
vol_vf      db  0                       ; the volume has a clean-shutdown
                                        ; flag (VOLFLAG.INC) - out of the
                                        ; same pad, for the same reason
fat12_stale db  0                       ; fat_buf is not the disk's FAT12:
                                        ; a refused write's changes, let go
                                        ; (vol_letgo) - read again before
                                        ; use (vol_select), never written
                                        ; (fat_flush).  The pad's last byte

fat_media   db  0                       ; the BPB's media descriptor
fat_lshift  db  0                       ; log2(BPB sector size / 512): the
                                        ; volume's LOGICAL sector is 512 << it.
                                        ; Everything below counts in 512-byte
                                        ; units whatever this says - see
                                        ; fm_bpsok - and only the calls that
                                        ; speak sectors TO A PROGRAM convert
            db  0,0

fat_spc     dd  0
fat_rsvd    dd  0
fat_nfats   dd  0
fat_rootent dd  0
fat_spf     dd  0
fat_totsec  dd  0
fat_partlba dd  0
fat_partsecs dd 0                       ; from the partition entry, 0 if
                                        ; the whole medium is the volume
fat_active  dd  0                       ; FAT32: the live FAT when the
                                        ; volume says not to mirror
fat_fatlba  dd  0
fat_rootlba dd  0
fat_rootclus dd 0
fat_datalba dd  0
fat_totclus dd  0
fat_eoc     dd  0                       ; values >= this end a chain
fat_eocv    dd  0                       ; the value we write for EOC
fat_hint    dd  2
fat_nfree   dd  -1                      ; free clusters, -1 = not counted
fat_nfgen   dd  0                       ; fat_nfepoch when they were (see
                                        ; fat_freecount)
fat_fsinfo  dw  0FFFFh                  ; FAT32: the FSInfo and backup boot
fat_bkboot  dw  0FFFFh                  ; sectors as the BPB names them, in
                                        ; LOGICAL sectors - kept for 7302h
                                        ; and nothing else; FFFFh = none

fatsec_lba  dd  -1                      ; LBA held in fatsec_buf (copy 0)

cwd_cnt     dd  0                       ; current directory (per volume)
cwd_clus    dd  0                       ; its start cluster (0 = root)
cwd_names   db  MAX_DEPTH * 11 dup(0)   ; 352 bytes, a dword multiple

fatsec_buf  db  512 dup(0)

; FAT12'S WHOLE-FAT CACHE IS exFAT'S STATE, in a volume that is the one
; and never both: a FAT12 volume reads fat_buf as bytes of its FAT, an
; exFAT one the named fields below (DOS\EXFAT.INC).  So the block every
; drive switch copies stays the size it was.
fat_buf     LABEL BYTE
xv_nclus    dd  0                       ; the heap's clusters, as the disk
                                        ; counts them
xv_bmfirst  dd  0                       ; the allocation bitmap: its first
xv_bmlen    dd  0                       ; cluster and its bytes
xv_bmlba    dd  -1                      ; the 512 bytes of it in xv_bmbuf
xv_bmci     dd  0                       ; a walk of a bitmap that is not one
xv_bmcp     dd  0                       ; run: how far, and where it got to
xv_free     dd  -1                      ; free clusters, -1 = not counted
xv_serial   dd  0
xv_regp     dd  0                       ; the directories seen (EXFAT.INC):
xv_regn     dd  0                       ; where, how many,
xv_regcap   dd  0                       ; and room for how many
xv_ahint    dd  2                       ; the next cluster to try
xv_pshift   db  0                       ; log2 of a cluster in 512-byte units
xv_kshift   db  0                       ; ...less log2 of the kernel's cluster
xv_ro       db  0                       ; not to be written to at all
xv_bmdirty  db  0
xv_bmcont   db  0                       ; the bitmap is one run
xv_lcount   db  0                       ; the label's characters, 0 = none
            db  0,0
xv_label    dw  11 dup(0)
            dw  0
xv_upcase   dw  XV_UPN dup(0)           ; the volume's up-case table, as far
                                        ; as the code pages' letters go
xv_bmbuf    db  512 dup(0)
xv_state_end LABEL BYTE
            db  FATBUF_SIZE - (xv_state_end - fat_buf) dup(0)
vol_state_end:

IF (vol_state_end - vol_state) - VOL_STATE_SIZE
.ERR    ; VOL_STATE_SIZE no longer matches the block - update the EQU
ENDIF

;---------------------------------------------------------------------
; The parked per-drive state, and it is a POINTER rather than a block.
;
; Eight drives at 8.7K each is seventy kilobytes, and as a "dup(0)" in
; a raw binary that is seventy kilobytes of zeros in PMDOS.SYS - read
; off the disk at every boot to arrive at the value they already had.
; It comes out of the 32-bit arena at startup instead, which costs one
; allocation and makes the drive count free to grow.
;---------------------------------------------------------------------
vol_slotp   dd  0
vol_slotp2  dd  0                       ; ...the letters past LD_DEFAULT, in
                                        ; a block of their own (vol_grow)
vol_slotn   dd  0                       ; ...and how many letters there are
                                        ; slots for: LD_DEFAULT, or
                                        ; LASTDRIVE= if more.  vol_slot
                                        ; finds one

;---------------------------------------------------------------------
; The volume table: one entry per drive letter, built once by
; disk_scan.  Outside vol_state on purpose - it describes where every
; volume IS, so a volume swap must never be able to overwrite it.
;---------------------------------------------------------------------
drv_count   db  0
cd_units    db  0                       ; ATAPI units the scan found
cd_letter   db  0                       ; CDROM= in CONFIG.SYS: the letter the
                                        ; first one takes, 1 = A.  Zero means
                                        ; "after the disks, wherever that is"
boot_vol    db  0                       ; the letter the machine started
                                        ; from, 0 = A: (boot_find)
boot_cd     db  0FFh                    ; and the ATAPI unit, when that was
                                        ; a CD with no emulation; FFh if not
ds_disk     db  0                       ; the disk disk_scan is walking
ds_taken    db  MAX_PHYS dup(0)         ; which primary pass 1 claimed
            db  0,0,0,0
ds_extlba   dd  MAX_PHYS dup(0)         ; and where its extended chain
                                        ; starts, 0 = it has none
ds_gtaken   dd  MAX_PHYS dup(0)         ; a GPT disk's: the slot pass 1
                                        ; lettered, -1 for none
ds_started  dd  0                       ; where the started partition
                                        ; begins, 0 = unknown (ds_bootpart)
ds_isgpt    db  MAX_PHYS dup(0)         ; its letters come from a GPT
dp_actrank  db  0                       ; ds_primary: what the active entry
                                        ; ranks as on the disk it is on
            db  0
drv_tbl     db  (MAX_DRIVES * DRV_LEN) dup(0)
ds_parked   db  (PARK_ROWS * DRV_LEN) dup(0)    ; the scan's letters past
ds_parkn    dd  0                       ; P:, and how many (ds_park)
drv_lost    db  0                       ; drv_add found no letter left
            db  0,0,0

; vol_syncdrv's working copies.  Outside vol_state on purpose: the
; routine swaps volumes underneath itself, so anything it needs to
; remember has to live somewhere a swap cannot park.
vsd_bios    db  0
vsd_mode    db  0
vsd_back    db  0
            db  0
vsd_lba     dd  0
vsd_end     dd  0

dc_isoext   dd  0                       ; ISO9660: the directory's extent
dc_isolen   dd  0                       ; ...and its length in bytes.  Outside
                                        ; vol_state with the rest of dc_*,
                                        ; and invalidated by a volume swap
                                        ; the same way
dc_isroot   db  0
iso_lname   db  0                       ; the entry dir_seek last produced
                                        ; has a name that its 8.3 field
                                        ; cannot spell, and lfn_buf holds it.
                                        ; DECLARED HERE rather than with the
                                        ; rest of ISO9660.INC's state because
                                        ; lfnw_seal, which reads it, is in
                                        ; this file and this file is included
                                        ; first
            db  0,0
dc_start    dd  0
dc_curord   dd  -1                      ; chain walk cache
dc_curclus  dd  0

sec_lba     dd  -1                      ; LBA held in sec_buf, -1 = none

; Below the arena and not in the file - see KBSS_BASE in PMDOS.INC.
; clus_buf is in _KBSS2, which DOSMAIN.ASM explains.
_DDATA    ENDS
_KBSS   SEGMENT
sec_buf     db  512 dup(?)
IF ($ - kbss_start) AND 3
        .ERR    what follows sec_buf in _KBSS is not on a dword
ENDIF
_KBSS   ENDS
_KBSS2  SEGMENT
clus_buf    db  CLUSBUF_SIZE dup(?)
IF ($ - kbss2_start) AND 3
        .ERR    what follows clus_buf in _KBSS2 is not on a dword
ENDIF
_KBSS2  ENDS
_DDATA    SEGMENT
_DDATA  ENDS
_DOS    SEGMENT
