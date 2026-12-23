;=====================================================================
; SYS.ASM - SYS.COM, transfer the system to another disk
;
;   SYS d:          make drive d: bootable from the current drive
;
; Three jobs, all of them plain I/O now that nothing on a PM-DOS
; disk has to be contiguous but stage 2:
;
;   1. Stage 2, on hard disks: the FAT-walking loader lives in the
;      volume's reserved sectors (1..8 on FAT12 and FAT16, 9..16 on
;      FAT32 - the S2_* constants) when there are enough of them.  A
;      FAT12 or FAT16 volume with one reserved sector, as MS-DOS 6.22's
;      FORMAT and FDISK and PM-DOS's FORMAT make one, gets it in the
;      file PMBOOT.SYS instead, in one piece, as Setup does
;      (sy_pmboot): the volume keeps its layout.
;   2. The boot sector: the boot code the TARGET's kind of volume
;      needs, round the target's own BPB, and where stage 2 is
;      (S2_FIELD); on FAT32 the backup copy as well.
;   3. PMIO.SYS, PMDOS.SYS, RMDOS.SYS, CMD.EXE and COMMAND.COM,
;      copied as ordinary files into the target's root, the three
;      .SYS files re-marked read-only+hidden+system.  RMDOS.SYS and
;      COMMAND.COM are only copied if the source has them: a disk
;      without RMDOS.SYS boots and runs everything except Windows,
;      and without COMMAND.COM - the 16-bit interpreter DOS programs
;      get - a DOS program cannot shell out.
;
; NOTHING IS WRITTEN UNTIL THE ROOM IS COUNTED (sy_space): a target
; whose free clusters cannot take all of it - PMBOOT.SYS where it is
; needed and every file, less what the files replaced give back - or
; whose root has not the entries for the names new to it, or that has
; no run of free clusters PMBOOT.SYS can have, is refused with "No room
; for system on destination disk" and left as it was.  A source without
; PMIO.SYS, PMDOS.SYS or CMD.EXE is refused there too.
; MS-DOS 6.22's SYS counts only its system files first, and on a disk
; that has no room left for COMMAND.COM it writes the rest and then
; says it could not copy COMMAND.COM (measured, F51B).
;
; WHERE THE SOURCE HAS THEM.  PMIO.SYS and PMDOS.SYS are in its root,
; because the boot code reads nothing else.  The other three are
; looked for there first, and then in the directory the interpreter
; was loaded from when that is on the source drive: an installed
; system keeps its files in a directory of their own, with
; SHELL=C:\DOS\CMD.EXE /P to say which, and the kernel looks for its
; files by the same rule (sys_open in DOS\DOSMAIN.ASM).  On the target
; everything goes in the root, where a disk with no CONFIG.SYS boots.
;
; RMCD.SYS, the CD-ROM's letter under Windows, went across with these
; until it stopped being a system file.  It is an ordinary one now and
; COPY carries it.  A copy an earlier SYS left on the target, read-only
; hidden and system, is made ordinary here so that COPY can replace it.
;
; THE BOOT CODE IS CARRIED, all three kinds of it and stage 2, as
; SYS16.COM carries it (BOOTIMG.INC, made by TOOLS\BIN2INC from the
; build's BIN\BOOT*.BIN), so the source need not boot the way the
; target does: SYS C: from a diskette, as MS-DOS 6.22 allows.  How the
; target boots (sy_kind) picks the code: a diskette in one sector, a
; hard disk's FAT12 or FAT16 volume through stage 2, or FAT32.  21h/F1h
; AL=1 asks the kernel for the FAT type, which it already knows by the
; cluster-count rule, and a FAT12 volume with the fixed-disk media byte
; is a hard disk's.  Any letter the kernel has a FAT volume on can be
; the target.  The sectors move through INT 25h/26h, the DOS absolute
; disk API.
;
; Linked with:  wlink form raw bin option offset=0x181000
;=====================================================================
        .386
        INCLUDE PMDOS.INC

COPYBUF_SIZE    EQU     4000h           ; 16K file-copy buffer (BSS)

SPW_NOROOM      EQU     0               ; sy_space's reasons: no room,
SPW_NOFILE      EQU     1               ; a system file the source lacks,
SPW_IOERR       EQU     2               ; a root that would not read

_SYS    SEGMENT USE32 PUBLIC 'CODE'
        ASSUME  CS:_SYS, DS:_SYS, ES:_SYS, SS:_SYS
        ORG     0

;=====================================================================
; D32 header - the sector and copy buffers live in the BSS
;=====================================================================
        D32_HEAD SLOT_IMAGE,<OFFSET sy_entry>,<1024 + (S2_SECTORS * 512) + COPYBUF_SIZE>,4096

;=====================================================================
sy_entry:
        mov     eax,OFFSET img_end      ; carve up the BSS
        mov     [new_sec],eax           ; 512: the boot sector made
        add     eax,512
        mov     [tgt_sec],eax           ; 512: target boot sector
        add     eax,512
        mov     [s2_buf],eax            ; 4K: stage 2
        add     eax,S2_SECTORS * 512
        mov     [copy_buf],eax          ; 16K: file copies, and the root
                                        ; and FAT sectors sy_pmboot reads

;--- the target drive from the tail ----------------------------------
        mov     esi,SLOT_PSP + PSP_TAIL
        movzx   ecx,byte ptr [esi]
        inc     esi
sy_skipb:
        or      ecx,ecx
        jz      sy_usage
        cmp     byte ptr [esi],' '
        je      sy_bstep
        cmp     byte ptr [esi],9
        jne     sy_havearg
sy_bstep:
        inc     esi
        dec     ecx
        jmp     short sy_skipb
sy_havearg:
        ; /? BEFORE THE DRIVE IS PARSED, because it stands where the
        ; drive would and there is nothing else it could mean.
        cmp     byte ptr [esi],'/'
        jne     sy_notq
        cmp     byte ptr [esi+1],'?'
        je      sy_help
sy_notq:
        cmp     ecx,2
        jb      sy_usage
        mov     al,[esi]
        cmp     byte ptr [esi+1],':'
        jne     sy_usage
        cmp     al,'a'
        jb      sy_up
        cmp     al,'z'
        ja      sy_up
        sub     al,20h
sy_up:
        sub     al,'A'
        cmp     al,26                   ; any letter: the kernel says
        jae     sy_baddrv               ; below whether it has a volume
        mov     [tgt_log],al
        add     al,'A'
        mov     [tgt_letter],al         ; patch the path templates
        mov     [tgt_path],al
        mov     [pb_path],al
        mov     [pb_temp],al

;--- the source is the current drive ---------------------------------
        mov     ah,19h
        int     21h
        mov     [src_log],al
        add     al,'A'
        mov     [src_path],al

        mov     al,[src_log]
        cmp     al,[tgt_log]
        je      sy_same

;--- what the target is ----------------------------------------------
        mov     dl,[tgt_log]
        inc     dl                      ; F1h speaks 1-based drives
        mov     ax,0F101h
        int     21h
        jc      sy_baddrv               ; no volume there
        cmp     al,F1T_EXFAT            ; no boot code here reads exFAT
        je      sy_exfat
        cmp     al,12
        je      sy_isfat
        cmp     al,16
        je      sy_isfat
        cmp     al,32
        jne     sy_baddrv               ; a CD's, or nothing the boot reads
sy_isfat:
        mov     [tgt_fat],al
        mov     [tgt_kind],al

        ; 512-byte sectors, which is all the boot code and stage 2 know -
        ; and the size of a sector buffer below
        mov     dl,[tgt_log]
        call    sy_sec512

        mov     al,[tgt_log]            ; the target's boot sector: its
        mov     ebx,[tgt_sec]           ; BPB, and how it boots
        mov     ecx,1
        xor     edx,edx
        int     25h
        jc      sy_ioerr
        mov     al,[tgt_kind]
        mov     edx,[tgt_sec]
        call    sy_kind
        mov     [tgt_kind],al

;--- the boot code for that kind, round the target's BPB -------------
        mov     esi,OFFSET img_fat12
        mov     ecx,3Eh - 03h           ; the span to keep: the OEM name
        cmp     al,12                   ; and the BPB through the FAT16
        je      sy_haveimg              ; EBPB, or the longer FAT32 one
        mov     esi,OFFSET img_fat16
        cmp     al,16
        je      sy_haveimg
        mov     esi,OFFSET img_fat32
        mov     ecx,5Ah - 03h
sy_haveimg:
        mov     edi,[new_sec]
        push    ecx
        mov     ecx,512 / 4
        rep     movsd
        pop     ecx
        mov     esi,[tgt_sec]           ; target's own name and numbers
        add     esi,03h                 ; over the carried boot code
        mov     edi,[new_sec]
        add     edi,03h
        rep     movsb

        ; ...but not a name PM-DOS once wrote, under which MS-DOS does
        ; not trust the BPB (BOOTHD.ASM): FORMAT's MSDOS5.0 in its place
        mov     ebx,OFFSET oem_old
        mov     edx,OEM_OLDN
sy_oemchk:
        mov     esi,[new_sec]
        add     esi,03h
        mov     edi,ebx
        mov     ecx,8
        repe    cmpsb
        je      sy_oemnew
        add     ebx,8
        dec     edx
        jnz     sy_oemchk
        jmp     short sy_oemok
sy_oemnew:
        mov     edi,[new_sec]
        add     edi,03h
        mov     esi,OFFSET oem_new
        mov     ecx,8
        rep     movsb
sy_oemok:

;--- stage 2, hard disks only, before the boot sector that finds it --
        mov     byte ptr [s2_file],0
        cmp     byte ptr [tgt_kind],12
        je      sy_s2where              ; diskettes boot in one sector
        mov     edi,[s2_buf]            ; 4K of it: zeros, and the code
        mov     ecx,S2_SECTORS * 512 / 4 ; over the front
        xor     eax,eax
        rep     stosd
        mov     esi,OFFSET img_s2
        mov     edi,[s2_buf]
        mov     ecx,[s2_len]
        rep     movsb

        ; IN THE RESERVED SECTORS when there are enough of them, AND IN
        ; PMBOOT.SYS WHEN THERE ARE NOT, on FAT12 and FAT16.  A FAT32
        ; volume has 32 reserved sectors from every FORMAT there is, and
        ; one with fewer than 17 is not given the system (as Setup does
        ; not).
        mov     edx,[tgt_sec]
        movzx   eax,word ptr [edx+0Eh]  ; the target's reserved count
        mov     edx,S2_START16
        cmp     byte ptr [tgt_kind],32
        jne     sy_room
        mov     edx,S2_START32
sy_room:
        mov     [s2_lba],edx
        add     edx,S2_SECTORS
        cmp     eax,edx
        jae     sy_s2where
        cmp     byte ptr [tgt_kind],32
        je      sy_noroom
        mov     byte ptr [s2_file],1
sy_s2where:

        ; ROOM FOR ALL OF IT, counted while nothing has been written
        call    sy_space
        jnc     sy_spaceok
        cmp     byte ptr [sp_why],SPW_NOFILE
        je      sy_nofile
        cmp     byte ptr [sp_why],SPW_IOERR
        je      sy_ioerr
        jmp     sy_noroom
sy_spaceok:

        cmp     byte ptr [tgt_kind],12
        je      sy_boot
        cmp     byte ptr [s2_file],0
        jne     sy_s2file
        mov     al,[tgt_log]
        mov     ebx,[s2_buf]
        mov     ecx,S2_SECTORS
        mov     edx,[s2_lba]
        int     26h
        jc      sy_ioerr
        jmp     short sy_s2done
sy_s2file:
        call    sy_pmboot               ; -> s2_lba
        jnc     sy_s2done
        cmp     byte ptr [pb_ioerr],0
        jne     sy_ioerr
        jmp     sy_noroom
sy_s2done:
        mov     edx,[new_sec]
        mov     eax,[s2_lba]
        mov     [edx+S2_FIELD],eax

;--- the boot sector, and on FAT32 its backup ------------------------
sy_boot:
        mov     al,[tgt_log]
        mov     ebx,[new_sec]
        mov     ecx,1
        xor     edx,edx
        int     26h
        jc      sy_ioerr
        call    pb_dropold              ; the old PMBOOT.SYS, if put aside
        cmp     byte ptr [tgt_kind],32  ; where the BPB says, if it is in
        jne     sy_files                ; the reserved sectors
        mov     edx,[tgt_sec]
        movzx   eax,word ptr [edx+0Eh]
        movzx   edx,word ptr [edx+32h]
        or      edx,edx
        jz      sy_files
        cmp     edx,eax
        jae     sy_files
        mov     al,[tgt_log]
        mov     ebx,[new_sec]
        mov     ecx,1
        int     26h
        jc      sy_ioerr

;--- the system files ------------------------------------------------
sy_files:
        mov     esi,OFFSET name_io
        mov     byte ptr [sys_attr],ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM
        mov     byte ptr [src_beside],0 ; the root, and nowhere else
        call    sy_copy
        jc      sy_nofile
        mov     esi,OFFSET name_dos
        call    sy_copy
        jc      sy_nofile
        ; RMDOS.SYS is the kernel's as well - the DOS it leaves in
        ; charge under Windows - and the kernel looks for it in the
        ; root of the boot drive before anywhere else, so it goes
        ; across with the kernel and wears the same attributes.  Hidden
        ; files are also the ones a COPY *.* leaves behind, which makes
        ; this the only thing that carries it.
        mov     byte ptr [src_beside],1 ; from here on: see the header
        mov     esi,OFFSET name_rm      ; optional - see the header
        call    sy_copyopt
        jc      sy_nofile
        mov     esi,OFFSET name_cmd
        mov     byte ptr [sys_attr],ATTR_ARCHIVE
        call    sy_copy
        jc      sy_nofile
        mov     esi,OFFSET name_c16     ; optional
        call    sy_copyopt
        jc      sy_nofile

        ; an RMCD.SYS from when SYS carried it: ordinary again
        mov     esi,OFFSET name_cd
        mov     edi,OFFSET tgt_path + 3
        call    sy_strcpy
        mov     edx,OFFSET tgt_path
        mov     ax,4300h
        int     21h
        jc      sy_cddone               ; the target has none
        test    cl,ATTR_SYSTEM
        jz      sy_cddone
        mov     edx,OFFSET tgt_path
        mov     ecx,ATTR_ARCHIVE
        mov     ax,4301h
        int     21h
sy_cddone:

        mov     edx,OFFSET msg_done
        mov     ah,09h
        int     21h
        mov     ax,4C00h
        int     21h

;--- help, which is not an error -------------------------------------
; Same text as the usage line an argument mistake prints, and NOT the
; same exit code: a batch file that asked for help got what it asked
; for, and 1 would tell it otherwise.
sy_help:
        mov     edx,OFFSET msg_usage
        mov     ah,09h
        int     21h
        mov     ax,4C00h
        int     21h

;--- errors ----------------------------------------------------------
sy_usage:
        mov     edx,OFFSET msg_usage
        jmp     short sy_die
sy_baddrv:
        mov     edx,OFFSET msg_baddrv
        jmp     short sy_die
sy_same:
        mov     edx,OFFSET msg_same
        jmp     short sy_die
sy_exfat:
        mov     edx,OFFSET msg_exfat
        jmp     short sy_die
sy_noroom:
        mov     edx,OFFSET msg_noroom
        jmp     short sy_die
sy_ioerr:
        mov     edx,OFFSET msg_ioerr
        jmp     short sy_die
sy_nofile:
        mov     edx,OFFSET msg_nofile
        cmp     byte ptr [cp_full],0
        jne     sy_full
sy_die:
        mov     ah,09h
        int     21h
        mov     ax,4C01h
        int     21h
sy_secsize:
        mov     edx,OFFSET msg_secsize
        jmp     short sy_die
sy_full:
        mov     edx,OFFSET msg_full     ; "Disk full writing " and the
        mov     ah,09h                  ; file's name
        int     21h
        mov     esi,OFFSET tgt_path + 3
        call    sy_puts
        mov     edx,OFFSET msg_crlf
        jmp     short sy_die

;---------------------------------------------------------------------
; sy_sec512 - DL = a 0-based drive.  Returns if its sectors are 512
;             bytes; if they are not, SYS stops here with the message.
;             Behind the errors, so that its jumps to them go back.
;---------------------------------------------------------------------
sy_sec512:
        inc     dl                      ; 1Ch speaks 1-based drives
        mov     ah,1Ch                  ; CX = bytes per sector
        int     21h
        cmp     al,0FFh
        je      sy_baddrv
        cmp     cx,512
        jne     sy_secsize
        ret

;---------------------------------------------------------------------
; sy_kind - AL = a drive's FAT type (12, 16 or 32), EDX -> its boot
;           sector -> AL = how the drive boots: 12 for a diskette, in
;           one sector; 16 for a hard disk's FAT12 or FAT16 volume,
;           through stage 2; 32 for FAT32.  A FAT12 volume with the
;           fixed-disk media byte is a hard disk's, as FORMAT, FDISK
;           and Setup make one of 32,680 sectors or less.
;---------------------------------------------------------------------
sy_kind:
        cmp     al,12
        jne     sk_out
        cmp     byte ptr [edx+15h],MEDIA_F8
        jne     sk_out
        mov     al,16
sk_out:
        ret

;---------------------------------------------------------------------
; sy_pmboot - stage 2 (s2_buf) as the file PMBOOT.SYS in the target's
;             root, in one piece -> s2_lba = the sector it starts at,
;             counted from the start of the volume.  CF if it cannot be
;             made: the disk is full, or eight tries gave no run of
;             clusters long enough; [pb_ioerr] set if a write failed.
;             FAT12 and FAT16 only, after pb_plan.  Registers kept.
;
; AS SETUP DOES IT (stage2_file, CMD\SETUP\DISK.C): the file written,
; the kernel's buffers committed, and its first cluster read out of the
; root and its chain out of the FAT.  Clusters that are not one run are
; kept by renaming the file PMBOOT.nnn, so that the next try is given
; others, and those files are deleted at the end.  A PMBOOT.nnn that is
; on the disk already is somebody else's: it is passed over without
; using up a try, and never deleted.  The deletes are 21h/F1h AL=19h's,
; which UNDELETE=ON does not keep.  sy_space has played the tries out
; on the FAT first (pb_sim) and counted their room.
;
; THE OLD ONE STAYS WHERE THE OLD BOOT SECTOR POINTS until the new boot
; sector points somewhere else.  One of stage 2's size in one piece
; (pb_plan says) is written over where it is, so nothing is allocated.
; Any other is renamed aside to a PMBOOT.nnn of its own, put back under
; its own name and attributes if no try works, and deleted by
; pb_dropold once the new boot sector is on the disk.  A run that ends
; in "No room" leaves the old system as it was.
;---------------------------------------------------------------------
sy_pmboot:
        pushad
        mov     byte ptr [pb_ioerr],0
        mov     word ptr [pb_aside],0FFFFh
        mov     byte ptr [pb_temps],0
        mov     word ptr [pb_nextn],0
        mov     byte ptr [pb_tries],8
        cmp     byte ptr [pb_reuse],0
        je      pb_new

        mov     edx,OFFSET pb_path      ; written over where it is
        xor     ecx,ecx
        mov     ax,4301h
        int     21h
        mov     edx,OFFSET pb_path
        mov     ax,3D01h
        int     21h
        jc      pb_rfail
        movzx   ebx,ax
        mov     edx,[s2_buf]
        mov     ecx,S2_SECTORS * 512
        mov     ah,40h
        int     21h
        jc      pb_rclose
        cmp     eax,ecx
        jb      pb_rclose
        mov     ah,3Eh
        int     21h
        jmp     pb_whole                ; [pb_start] is pb_plan's
pb_rclose:
        mov     ah,3Eh
        int     21h
pb_rfail:
        mov     byte ptr [pb_ioerr],1
        jmp     short pb_oldback

pb_new:
        cmp     byte ptr [pb_old],0
        je      pb_try
        mov     edx,OFFSET pb_path      ; the old one aside, clusters and all
        xor     ecx,ecx
        mov     ax,4301h
        int     21h
        call    pb_freename             ; -> pb_temp, [pb_cand]
        jc      pb_oldback
        mov     edx,OFFSET pb_path
        mov     edi,OFFSET pb_temp
        mov     ah,56h
        int     21h
        jc      pb_oldback
        mov     ax,[pb_cand]
        mov     [pb_aside],ax
        jmp     short pb_try
pb_oldback:
        movzx   ecx,byte ptr [pb_oattr] ; its attributes back
        mov     edx,OFFSET pb_path
        mov     ax,4301h
        int     21h
        jmp     pb_fail

pb_try:
        mov     edx,OFFSET pb_path
        xor     ecx,ecx
        mov     ah,3Ch
        int     21h
        jc      pb_fail
        movzx   ebx,ax
        mov     edx,[s2_buf]
        mov     ecx,S2_SECTORS * 512
        mov     ah,40h
        int     21h
        jc      pb_wfail
        cmp     eax,ecx
        jb      pb_wfail                ; the disk is full
        mov     ah,3Eh
        int     21h
        mov     ah,0Dh                  ; the kernel's buffers on the disk,
        int     21h                     ; for the reads below

        call    pb_first                ; -> EAX = its first cluster
        jc      pb_fail1
        mov     [pb_start],eax
        call    pb_inone
        jnc     pb_whole

        ; NOT IN ONE PIECE: those clusters kept under another name, so
        ; that the next try is given others
        dec     byte ptr [pb_tries]
        jz      pb_fail1
        call    pb_freename             ; -> pb_temp, [pb_cand]
        jc      pb_fail1
        mov     edx,OFFSET pb_path
        mov     edi,OFFSET pb_temp
        mov     ah,56h
        int     21h
        jc      pb_fail1
        movzx   eax,byte ptr [pb_temps] ; ours, to delete at the end
        mov     cx,[pb_cand]
        mov     [pb_mine+eax*2],cx
        inc     byte ptr [pb_temps]
        jmp     pb_try

pb_whole:
        mov     eax,[pb_start]
        sub     eax,2
        imul    eax,[pb_spc]
        add     eax,[pb_datalba]
        mov     [s2_lba],eax
        mov     edx,OFFSET pb_path
        mov     ecx,ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM
        mov     ax,4301h
        int     21h
        clc
        jmp     short pb_out
pb_wfail:
        mov     ah,3Eh
        int     21h
pb_fail1:
        mov     edx,OFFSET pb_path
        call    sy_kill
pb_fail:
        stc
pb_out:
        pushfd
pb_tmplp:
        cmp     byte ptr [pb_temps],0   ; the files that held clusters go
        je      pb_tmpok
        dec     byte ptr [pb_temps]
        movzx   eax,byte ptr [pb_temps]
        mov     ax,[pb_mine+eax*2]
        call    pb_tempname
        mov     edx,OFFSET pb_temp
        call    sy_kill
        jmp     short pb_tmplp
pb_tmpok:
        popfd
        jnc     pb_ret
        call    pb_putback              ; no try worked: the old one back
        stc
pb_ret:
        popad
        ret

;--- pb_layout - the target's FAT12 or FAT16 layout from its BPB:
;--- pb_spc, pb_fatlba, pb_rootlba, pb_datalba, pb_clus and pb_need.  CF
;--- if the BPB makes no sense.  Registers kept.
pb_layout:
        pushad
        mov     esi,[tgt_sec]
        movzx   ecx,byte ptr [esi+0Dh]
        or      ecx,ecx
        jz      pl_bad
        mov     [pb_spc],ecx
        movzx   eax,word ptr [esi+0Eh]
        mov     [pb_fatlba],eax
        movzx   ebx,word ptr [esi+16h]  ; sectors a FAT
        movzx   edx,byte ptr [esi+10h]  ; FATs
        imul    ebx,edx
        add     eax,ebx
        mov     [pb_rootlba],eax
        movzx   ebx,word ptr [esi+11h]  ; root entries, 16 a sector
        add     ebx,15
        shr     ebx,4
        add     eax,ebx
        mov     [pb_datalba],eax
        movzx   ebx,word ptr [esi+13h]  ; the volume's sectors
        or      ebx,ebx
        jnz     pl_tot
        mov     ebx,[esi+20h]
pl_tot:
        sub     ebx,eax
        jbe     pl_bad
        mov     eax,ebx
        xor     edx,edx
        div     ecx
        mov     [pb_clus],eax           ; clusters in the data area
        mov     eax,S2_SECTORS
        add     eax,ecx
        dec     eax
        xor     edx,edx
        div     ecx
        mov     [pb_need],eax           ; ...and how many stage 2 takes
        popad
        clc
        ret
pl_bad:
        popad
        stc
        ret

;--- pb_plan - what sy_pmboot will do, found out while nothing has been
;--- written: [pb_old] = 1 if the target's root has a PMBOOT.SYS, and
;--- [pb_reuse] = 1 if that one is stage 2's size in one piece, to be
;--- written over where it is ([pb_start] its first cluster).  CF if the
;--- layout makes no sense.  Registers kept.
pb_plan:
        pushad
        mov     byte ptr [pb_old],0
        mov     byte ptr [pb_reuse],0
        call    pb_layout
        jc      pp_bad
        call    pb_first                ; -> EAX, [pb_fattr], [pb_fsize]
        jc      pp_out
        mov     byte ptr [pb_old],1
        mov     cl,[pb_fattr]
        mov     [pb_oattr],cl
        mov     ecx,[pb_fsize]
        mov     [pb_osize],ecx
        cmp     ecx,S2_SECTORS * 512
        jne     pp_out
        call    pb_inone
        jc      pp_out
        mov     [pb_start],eax
        mov     byte ptr [pb_reuse],1
pp_out:
        popad
        clc
        ret
pp_bad:
        popad
        stc
        ret

;--- pb_inone - EAX = a first cluster: CF if the pb_need clusters from
;--- there are not one run inside the volume, read down the FAT.
;--- Registers kept.
pb_inone:
        push    eax
        push    ecx
        push    edx
        cmp     eax,2
        jb      pi_no
        lea     edx,[eax-2]
        cmp     edx,[pb_clus]
        jae     pi_no
        mov     ecx,[pb_clus]
        sub     ecx,edx                 ; clusters from there to the end
        cmp     [pb_need],ecx
        ja      pi_no
        mov     ecx,[pb_need]
pi_chain:
        dec     ecx
        jz      pi_yes
        mov     edx,eax
        call    pb_next                 ; -> EAX = the next cluster
        jc      pi_no
        inc     edx
        cmp     eax,edx
        je      pi_chain
pi_no:
        pop     edx
        pop     ecx
        pop     eax
        stc
        ret
pi_yes:
        pop     edx
        pop     ecx
        pop     eax
        clc
        ret

;---------------------------------------------------------------------
; pb_sim - sy_pmboot's tries played out on the FAT while nothing has
;          been written: [pb_holds] = the tries that will not be in one
;          piece, each kept as a PMBOOT.nnn while the next is made.  CF
;          if the eighth try is not one run either, or the free clusters
;          run out first: the disk has no room for PMBOOT.SYS.  CF and
;          [sp_why] = SPW_IOERR on a read error.  After pb_layout.
;
; A try takes the next pb_need free clusters lowest first, as the kernel
; gives them out on a volume it has just read in.  One written to since
; can start further on and need more tries than this counts: a try that
; then finds no room ends in "No room" with the disk as it was.
;---------------------------------------------------------------------
pb_sim:
        pushad
        mov     dword ptr [pb_csec],-1  ; no FAT sectors held yet
        xor     ebp,ebp                 ; EBP = tries not in one piece
        xor     edi,edi                 ; EDI = clusters in this try
        mov     esi,2                   ; ESI = the cluster looked at
ps_look:
        mov     eax,[pb_clus]
        add     eax,2
        cmp     esi,eax
        jae     ps_none                 ; the free clusters ran out
        mov     eax,esi
        call    pb_ent
        jc      ps_rderr
        or      eax,eax
        jnz     ps_step                 ; not free
        or      edi,edi
        jz      ps_first
        inc     ebx                     ; EBX = the last one taken
        cmp     esi,ebx
        je      ps_take
        mov     byte ptr [pb_split],1
        jmp     short ps_take
ps_first:
        mov     byte ptr [pb_split],0
ps_take:
        mov     ebx,esi
        inc     edi
        cmp     edi,[pb_need]
        jb      ps_step
        cmp     byte ptr [pb_split],0
        je      ps_found
        xor     edi,edi                 ; kept aside; the next try
        inc     ebp
        cmp     ebp,8
        jae     ps_none
ps_step:
        inc     esi
        jmp     short ps_look
ps_found:
        mov     [pb_holds],ebp
        popad
        clc
        ret
ps_rderr:
        mov     byte ptr [sp_why],SPW_IOERR
ps_none:
        popad
        stc
        ret

;--- pb_ent - EAX = a cluster -> EAX = its entry in the first FAT, read
;--- up to 32 sectors at a time into copy_buf: [pb_csec] the first held,
;--- counted from the FAT's start (-1: none), [pb_ccnt] how many.  CF on
;--- a read error.  The other registers kept.
pb_ent:
        pushad                          ; [esp+28] = EAX: the cluster in,
        mov     edx,eax                 ; its entry out
        cmp     byte ptr [tgt_fat],12
        jne     pe_16
        shr     edx,1
        add     edx,eax                 ; a byte and a half an entry
        jmp     short pe_off
pe_16:
        add     edx,edx                 ; two bytes an entry
pe_off:
        mov     ecx,edx                 ; EDX = the entry's offset in the
        shr     ecx,9                   ; FAT, ECX = its sector
        mov     eax,[pb_csec]
        cmp     ecx,eax
        jb      pe_load                 ; in front, or nothing held
        lea     ebx,[edx+1]             ; a FAT12 entry's second byte too
        shr     ebx,9
        sub     ebx,eax
        cmp     ebx,[pb_ccnt]
        jb      pe_have
pe_load:
        mov     [pb_csec],ecx
        mov     ebx,[tgt_sec]
        movzx   eax,word ptr [ebx+16h]  ; the FAT's sectors from there on,
        sub     eax,ecx                 ; at most 32
        jle     pe_32
        cmp     eax,32
        jbe     pe_cnt
pe_32:
        mov     eax,32
pe_cnt:
        mov     [pb_ccnt],eax
        push    edx
        mov     edx,ecx
        add     edx,[pb_fatlba]
        mov     ecx,eax
        mov     al,[tgt_log]
        mov     ebx,[copy_buf]
        int     25h
        pop     edx
        jc      pe_bad
pe_have:
        mov     eax,[pb_csec]
        shl     eax,9
        sub     edx,eax                 ; the offset in what is held
        mov     ebx,[copy_buf]
        movzx   eax,word ptr [ebx+edx]
        cmp     byte ptr [tgt_fat],12
        jne     pe_ok
        test    byte ptr [esp+28],1
        jz      pe_even
        shr     eax,4
        jmp     short pe_ok
pe_even:
        and     eax,0FFFh
pe_ok:
        mov     [esp+28],eax
        popad
        clc
        ret
pe_bad:
        mov     dword ptr [pb_csec],-1
        popad
        stc
        ret

;--- pb_freename - the next PMBOOT.nnn the target has not got ->
;--- pb_temp and [pb_cand].  One that is there is somebody else's and
;--- is passed over.  CF past PMBOOT.999.  EAX lost.
pb_freename:
        push    ecx
        push    edx
pfn_next:
        mov     ax,[pb_nextn]
        cmp     ax,1000
        jae     pfn_no
        inc     word ptr [pb_nextn]
        mov     [pb_cand],ax
        call    pb_tempname
        mov     edx,OFFSET pb_temp
        mov     ax,4300h
        int     21h
        jnc     pfn_next                ; there already
        pop     edx
        pop     ecx
        clc
        ret
pfn_no:
        pop     edx
        pop     ecx
        stc
        ret

;--- pb_tempname - AX = 0 to 999 -> pb_temp = X:\PMBOOT.nnn.  Registers
;--- kept.
pb_tempname:
        push    eax
        push    ecx
        push    edx
        movzx   eax,ax
        mov     ecx,10
        xor     edx,edx
        div     ecx
        add     dl,'0'
        mov     [pb_temp+12],dl
        xor     edx,edx
        div     ecx
        add     dl,'0'
        mov     [pb_temp+11],dl
        add     al,'0'
        mov     [pb_temp+10],al
        pop     edx
        pop     ecx
        pop     eax
        ret

;--- pb_putback - the old PMBOOT.SYS sy_pmboot put aside back under its
;--- own name and attributes.  Its clusters never moved.  EAX, ECX, EDX
;--- and EDI lost.
pb_putback:
        cmp     word ptr [pb_aside],0FFFFh
        je      pk_out
        mov     ax,[pb_aside]
        call    pb_tempname
        mov     edx,OFFSET pb_temp
        mov     edi,OFFSET pb_path
        mov     ah,56h
        int     21h
        movzx   ecx,byte ptr [pb_oattr]
        mov     edx,OFFSET pb_path
        mov     ax,4301h
        int     21h
        mov     word ptr [pb_aside],0FFFFh
pk_out:
        ret

;--- pb_dropold - the old PMBOOT.SYS sy_pmboot put aside, deleted now
;--- that the new boot sector points at the new one.  EAX and EDX lost.
pb_dropold:
        cmp     word ptr [pb_aside],0FFFFh
        je      pd_out
        mov     ax,[pb_aside]
        call    pb_tempname
        mov     edx,OFFSET pb_temp
        call    sy_kill
        mov     word ptr [pb_aside],0FFFFh
pd_out:
        ret

;--- pb_first - EAX = the first cluster of PMBOOT.SYS, from the root
;--- read sector by sector, and [pb_fattr] and [pb_fsize] its attributes
;--- and size.  CF if the root has no such file.  A directory of that
;--- name is not one: it is passed over, so that sy_pmboot never renames
;--- it aside, and 3Ch then refuses the name before anything is
;--- written.  The other registers kept.
pb_first:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        mov     edx,[pb_rootlba]
pf_sec:
        cmp     edx,[pb_datalba]
        jae     pf_no
        mov     al,[tgt_log]
        mov     ebx,[copy_buf]
        mov     ecx,1
        int     25h
        jc      pf_no
        mov     ecx,16                  ; entries in the sector
pf_ent:
        cmp     byte ptr [ebx],0        ; the end of the directory
        je      pf_no
        test    byte ptr [ebx+0Bh],ATTR_VOLUME OR ATTR_DIR
        jnz     pf_next                 ; a label, a long name's part, or a
                                        ; directory
        mov     esi,ebx
        mov     edi,OFFSET pb_name
        push    ecx
        mov     ecx,11
        repe    cmpsb
        pop     ecx
        je      pf_hit
pf_next:
        add     ebx,32
        loop    pf_ent
        inc     edx
        jmp     short pf_sec
pf_hit:
        mov     al,[ebx+0Bh]
        mov     [pb_fattr],al
        mov     eax,[ebx+1Ch]
        mov     [pb_fsize],eax
        movzx   eax,word ptr [ebx+1Ah]
        clc
        jmp     short pf_out
pf_no:
        stc
pf_out:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;--- pb_next - EAX = a cluster -> EAX = its FAT entry, through the first
;--- FAT.  Two sectors are read: a FAT12 entry can straddle them.  CF on
;--- a read error.  The other registers kept.
pb_next:
        push    ebx
        push    ecx
        push    edx
        push    esi
        mov     esi,eax                 ; ESI = the cluster
        mov     edx,eax
        cmp     byte ptr [tgt_fat],12
        jne     pn_16
        shr     edx,1
        add     edx,eax                 ; a byte and a half an entry
        jmp     short pn_off
pn_16:
        add     edx,edx                 ; two bytes an entry
pn_off:
        mov     ecx,edx
        and     ecx,1FFh                ; ECX = the entry's offset
        shr     edx,9
        add     edx,[pb_fatlba]
        push    ecx
        mov     al,[tgt_log]
        mov     ebx,[copy_buf]
        mov     ecx,2
        int     25h
        pop     ecx
        jc      pn_out
        movzx   eax,word ptr [ebx+ecx]
        cmp     byte ptr [tgt_fat],12
        jne     pn_ok
        test    esi,1
        jz      pn_even
        shr     eax,4
        jmp     short pn_ok
pn_even:
        and     eax,0FFFh
pn_ok:
        clc
pn_out:
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;--- sy_kill - EDX -> a path: deleted with 21h/F1h AL=19h, so that
;--- UNDELETE=ON keeps no copy, or with 41h where the kernel has no
;--- AL=19h.  A file that is not there is no error.  EAX lost.
sy_kill:
        push    edx
        mov     eax,0F119h
        int     21h
        pop     edx
        jnc     sk_done
        mov     ah,41h
        int     21h
sk_done:
        ret

;---------------------------------------------------------------------
; sy_copyopt - sy_copy for a file the source disk may not have.  A file
;              that is not there is not a failure, and the target's own
;              copy, if it has one, is left alone; a file that is there
;              and will not copy is a failure like any other.  It used
;              to be sy_copy with the carry ignored, and SYS then said
;              "System transferred" over a COMMAND.COM cut short by a
;              full disk.
;---------------------------------------------------------------------
sy_copyopt:
        call    sy_copy
        jnc     so_out
        cmp     byte ptr [src_absent],0
        je      so_bad                  ; it was there: CF stays set
        clc
        ret
so_bad:
        stc
so_out:
        ret

;---------------------------------------------------------------------
; sy_space - CF if the target cannot take the whole system, with
;            [sp_why] saying why: SPW_NOROOM, SPW_NOFILE (the source
;            has no PMIO.SYS, PMDOS.SYS or CMD.EXE, or the target's root
;            has a directory under the name of a file to be copied) or
;            SPW_IOERR (the target's root would not read).  Called
;            before a byte is written, so that a disk refused is left as
;            it was.
;
; EVERY FILE sy_files will copy, in whole clusters of the target, and
; PMBOOT.SYS when [s2_file] says it is made, less what the target's own
; copy of each gives back when it is replaced.  The files go across
; one at a time and an old copy is only freed when its file's turn
; comes, so what has to be free is the most the running count ever
; reaches, not the sum at the end.  An old PMBOOT.SYS that sy_pmboot
; writes over takes nothing; one it puts aside is held while the new
; one is made, and given back before the files go.
;
; AND THE ROOT'S ENTRIES (rt_count, rt_add): one for every name new to
; the root.  A fixed root (FAT12, FAT16) has the free entries it has;
; a FAT32 one grows by a cluster, counted with the files, when its own
; run out.  The PMBOOT.nnn files sy_pmboot keeps while it tries take one
; each, as many as pb_sim finds on the FAT, and give them back before
; the files go.  Their clusters are given back then too, so they cannot
; make a file come up short; pb_sim has found them free.
;
; An optional source file that is not there counts nothing, as
; sy_copyopt skips it.
;
; 36h's free count is 16 bits.  A volume with more free clusters than
; that answers 65535, which is still more than the system takes.
;---------------------------------------------------------------------
sy_space:
        pushad
        mov     byte ptr [sp_why],SPW_NOROOM
        mov     esi,[tgt_sec]
        movzx   eax,byte ptr [esi+0Dh]
        shl     eax,9
        mov     [rm_bpc],eax            ; bytes a cluster
        xor     eax,eax
        mov     [rm_run],eax            ; clusters taken so far
        mov     [rm_peak],eax           ; ...and the most at any point
        mov     [rt_run],eax            ; root entries taken so far
        mov     ah,0Dh                  ; the kernel's buffers on the disk,
        int     21h                     ; for the root and FAT reads below
        call    rt_count                ; -> [rt_cap], the free ones
        jc      rs_short
        cmp     byte ptr [s2_file],0
        je      rs_files
        call    pb_plan                 ; what sy_pmboot will do with an
        jc      rs_short                ; old PMBOOT.SYS
        cmp     byte ptr [pb_reuse],0
        jne     rs_files                ; written over: nothing taken
        call    pb_sim                  ; -> [pb_holds], or no run at all
        jc      rs_short
        call    rt_add                  ; the new one's entry,
        mov     ecx,[pb_holds]          ; the PMBOOT.nnn files' while it is
        jecxz   rs_held                 ; made, gone again before the files
rs_hold:
        call    rt_add
        loop    rs_hold
        mov     eax,[pb_holds]
        sub     [rt_run],eax
rs_held:
        mov     eax,S2_SECTORS * 512
        call    rm_clus
        call    rm_take                 ; its clusters,
        cmp     byte ptr [pb_old],0
        je      rs_files
        mov     eax,[pb_osize]          ; and the old one, held until then,
        call    rm_clus                 ; given back before the files
        neg     eax
        call    rm_take
        dec     dword ptr [rt_run]
rs_files:
        mov     ebx,OFFSET rm_list
rs_next:
        mov     esi,[ebx]
        or      esi,esi
        jz      rs_free
        mov     al,[ebx+4]              ; where sy_files looks for it
        mov     [src_beside],al
        push    ebx
        push    esi
        call    sy_opensrc              ; -> EAX = handle
        pop     esi
        pop     ebx
        jc      rs_none
        push    ebx
        mov     ebx,eax
        call    rm_hsize                ; -> EAX = its bytes, closed
        push    eax
        mov     edi,OFFSET tgt_path + 3
        call    sy_strcpy
        pop     eax
        mov     edx,OFFSET tgt_path
        call    rm_add
        pop     ebx
rs_skip:
        add     ebx,8
        jmp     short rs_next
rs_none:
        cmp     byte ptr [ebx+5],0      ; optional: sy_copyopt skips it
        je      rs_skip
        mov     byte ptr [sp_why],SPW_NOFILE
        jmp     short rs_short
rs_free:
        cmp     byte ptr [sp_why],SPW_NOFILE
        je      rs_short                ; a name in the way (rm_add)
        cmp     byte ptr [rt_over],0    ; a fixed root out of entries
        jne     rs_short
        mov     dl,[tgt_log]
        inc     dl                      ; 36h speaks 1-based drives
        mov     ah,36h
        int     21h
        cmp     ax,0FFFFh
        je      rs_short
        movzx   ebx,bx                  ; free clusters
        cmp     [rm_peak],ebx
        jg      rs_short
        popad
        clc
        ret
rs_short:
        popad
        stc
        ret

; rm_add - EAX = the bytes a file will have, EDX -> its path on the
;          target: the running counts and their peaks brought up to date
rm_add:
        push    eax
        mov     ax,3D00h                ; the old copy, if there is one,
        int     21h                     ; is given back first: 3Ch cuts it
        jc      ra_new                  ; to nothing before a byte goes in
        movzx   ebx,ax
        call    rm_hsize
        call    rm_clus
        neg     eax
        call    rm_take
        jmp     short ra_data
ra_new:
        mov     ax,4300h                ; there all the same, and not a file
        int     21h                     ; it can open - a directory: 3Ch will
        jnc     ra_inway                ; refuse the name, so refuse it now
        call    rt_add                  ; a name new to the root
ra_data:
        pop     eax
        call    rm_clus
        call    rm_take
        ret
ra_inway:
        mov     byte ptr [sp_why],SPW_NOFILE
        jmp     short ra_data

; rm_take - EAX = clusters taken (below 0: given back): the running
;           count and its peak brought up to date
rm_take:
        add     eax,[rm_run]
        mov     [rm_run],eax
        cmp     eax,[rm_peak]
        jle     rk_out
        mov     [rm_peak],eax
rk_out:
        ret

; rt_add - one more name in the target's root.  Past its free entries a
;          fixed root sets [rt_over]; a FAT32 one grows by a cluster.
rt_add:
        push    eax
        mov     eax,[rt_run]
        inc     eax
        mov     [rt_run],eax
        cmp     eax,[rt_cap]
        jbe     rd_out
        cmp     byte ptr [tgt_fat],32
        je      rd_grow
        mov     byte ptr [rt_over],1
        jmp     short rd_out
rd_grow:
        mov     eax,[rm_bpc]
        shr     eax,5                   ; entries a cluster
        add     [rt_cap],eax
        mov     eax,1
        call    rm_take
rd_out:
        pop     eax
        ret

;---------------------------------------------------------------------
; rt_count - [rt_cap] = the free entries the target's root has now, and
;            [rt_over] cleared.  A fixed root (FAT12, FAT16) is read
;            sector by sector, a FAT32 one cluster by cluster down its
;            chain.  A deleted entry (E5h) is free, and so are one that
;            starts with 0 and every one after it: the directory ends
;            there.  CF on a read error, with [sp_why] = SPW_IOERR, or
;            on a layout that makes no sense.
;---------------------------------------------------------------------
rt_count:
        pushad
        xor     eax,eax
        mov     [rt_cap],eax
        mov     byte ptr [rt_over],0
        mov     byte ptr [rt_end],0
        cmp     byte ptr [tgt_fat],32
        je      rc_fat32
        call    pb_layout
        jc      rc_bad
        mov     edx,[pb_rootlba]
rc_fsec:
        cmp     edx,[pb_datalba]
        jae     rc_ok
        call    rt_sector
        jc      rc_rderr
        inc     edx
        jmp     short rc_fsec

rc_fat32:
        mov     esi,[tgt_sec]
        movzx   ecx,byte ptr [esi+0Dh]
        or      ecx,ecx
        jz      rc_bad
        mov     [pb_spc],ecx
        movzx   eax,word ptr [esi+0Eh]
        mov     [pb_fatlba],eax
        movzx   edx,byte ptr [esi+10h]  ; FATs
        mov     ebx,[esi+24h]           ; sectors a FAT
        imul    ebx,edx
        add     eax,ebx
        mov     [pb_datalba],eax
        mov     ebx,[esi+20h]           ; the volume's sectors
        sub     ebx,eax
        jbe     rc_bad
        mov     eax,ebx
        xor     edx,edx
        div     ecx
        mov     [pb_clus],eax           ; clusters in the data area
        mov     eax,65536 * 32          ; the most entries a directory
        xor     edx,edx                 ; can have, in clusters: a chain
        div     dword ptr [rm_bpc]      ; longer than that is not
        inc     eax                     ; followed round
        mov     [rt_left],eax
        mov     eax,[esi+2Ch]           ; the root's first cluster
rc_clus:
        and     eax,0FFFFFFFh
        cmp     eax,2
        jb      rc_ok
        mov     ecx,[pb_clus]
        add     ecx,2
        cmp     eax,ecx
        jae     rc_ok                   ; the end of the chain
        mov     ebx,eax
        lea     edx,[eax-2]
        imul    edx,[pb_spc]
        add     edx,[pb_datalba]
        mov     ecx,[pb_spc]
rc_csec:
        call    rt_sector
        jc      rc_rderr
        inc     edx
        loop    rc_csec
        mov     eax,ebx
        call    rt_next32               ; -> EAX = the next cluster
        jc      rc_rderr
        dec     dword ptr [rt_left]
        jnz     rc_clus
rc_ok:
        popad
        clc
        ret
rc_rderr:
        mov     byte ptr [sp_why],SPW_IOERR
rc_bad:
        popad
        stc
        ret

; rt_sector - EDX = a root sector: its free entries added to [rt_cap].
;             Past the end of the directory it is not read.  CF on a
;             read error.  Registers kept.
rt_sector:
        pushad
        cmp     byte ptr [rt_end],0
        jne     rs2_all
        mov     al,[tgt_log]
        mov     ebx,[copy_buf]
        mov     ecx,1
        int     25h
        jc      rs2_bad
        mov     ecx,16                  ; entries in the sector
rs2_ent:
        mov     al,[ebx]
        or      al,al
        jz      rs2_end
        cmp     al,0E5h
        jne     rs2_used
        inc     dword ptr [rt_cap]
rs2_used:
        add     ebx,32
        loop    rs2_ent
        jmp     short rs2_ok
rs2_end:
        mov     byte ptr [rt_end],1     ; this one and the rest
        add     [rt_cap],ecx
        jmp     short rs2_ok
rs2_all:
        add     dword ptr [rt_cap],16
rs2_ok:
        popad
        clc
        ret
rs2_bad:
        popad
        stc
        ret

; rt_next32 - EAX = a FAT32 cluster -> EAX = its FAT entry, from the
;             first FAT.  CF on a read error.  The other registers kept.
rt_next32:
        push    ebx
        push    ecx
        push    edx
        mov     edx,eax
        shl     edx,2                   ; four bytes an entry
        mov     ecx,edx
        and     ecx,1FFh
        shr     edx,9
        add     edx,[pb_fatlba]
        push    ecx
        mov     al,[tgt_log]
        mov     ebx,[copy_buf]
        mov     ecx,1
        int     25h
        pop     ecx
        jc      rn_out
        mov     eax,[ebx+ecx]
        and     eax,0FFFFFFFh
        clc
rn_out:
        pop     edx
        pop     ecx
        pop     ebx
        ret

; rm_clus - EAX = bytes -> EAX = the clusters of [rm_bpc] they fill
rm_clus:
        push    edx
        xor     edx,edx
        div     dword ptr [rm_bpc]
        or      edx,edx
        jz      rc_out
        inc     eax
rc_out:
        pop     edx
        ret

; rm_hsize - EBX = an open handle -> EAX = its file's size; the handle
;            closed.  0 if the size cannot be had.
rm_hsize:
        push    ecx
        push    edx
        mov     ax,4202h                ; to the end: EAX = the size
        xor     ecx,ecx
        int     21h
        jnc     rh_got
        xor     eax,eax
rh_got:
        push    eax
        mov     ah,3Eh
        int     21h
        pop     eax
        pop     edx
        pop     ecx
        ret

;---------------------------------------------------------------------
; sy_opensrc - ESI -> a bare 8.3 name: open it read-only in the
;              source's root, or with [src_beside] set, beside the
;              interpreter (sy_beside) when the root has not got it.
;              EAX = the handle.  CF if neither opens, with
;              [src_absent] set; clear when a file opened.
;---------------------------------------------------------------------
sy_opensrc:
        push    esi                     ; the name into the template
        mov     edi,OFFSET src_path + 3
        call    sy_strcpy
        pop     esi
        mov     byte ptr [src_absent],1
        mov     edx,OFFSET src_path
        mov     ax,3D00h
        int     21h
        jnc     sos_ok
        cmp     byte ptr [src_beside],0
        je      sos_no
        call    sy_beside
        jc      sos_no
        mov     edx,OFFSET alt_path
        mov     ax,3D00h
        int     21h
        jc      sos_no
sos_ok:
        mov     byte ptr [src_absent],0
        movzx   eax,ax
        clc
        ret
sos_no:
        stc
        ret

;---------------------------------------------------------------------
; sy_copy - ESI -> the bare 8.3 name; copy X:\name to Y:\name and
;           set [sys_attr] on the result.  With [src_beside] set, a
;           name the source's root has not got is looked for beside
;           the interpreter as well (sy_beside).  CF on any failure,
;           with [src_absent] saying whether the failure was only that
;           the source has no such file, and [cp_full] whether a write
;           came up short.  sy_space has made sure of the room.
;---------------------------------------------------------------------
sy_copy:
        push    esi                     ; the name into the template
        mov     edi,OFFSET tgt_path + 3
        call    sy_strcpy
        pop     esi
        call    sy_opensrc
        jc      sc_fail
        mov     [src_hdl],eax

        ; a previous system's file may sit there read-only
        mov     edx,OFFSET tgt_path
        mov     ecx,ATTR_ARCHIVE
        mov     ax,4301h
        int     21h                     ; failure just means "new"

        mov     edx,OFFSET tgt_path
        xor     ecx,ecx
        mov     ah,3Ch
        int     21h
        jc      sc_fail1
        movzx   eax,ax
        mov     [tgt_hdl],eax

sc_pump:
        mov     ebx,[src_hdl]
        mov     ecx,COPYBUF_SIZE
        mov     edx,[copy_buf]
        mov     ah,3Fh
        int     21h
        jc      sc_fail2
        or      eax,eax
        jz      sc_done
        mov     ecx,eax
        mov     ebx,[tgt_hdl]
        mov     edx,[copy_buf]
        mov     ah,40h
        int     21h
        jc      sc_fail2
        cmp     eax,ecx
        jae     sc_pump
        mov     byte ptr [cp_full],1    ; the target filled up
        jmp     short sc_fail2

sc_done:
        mov     ebx,[tgt_hdl]
        mov     ah,3Eh
        int     21h
        mov     ebx,[src_hdl]
        mov     ah,3Eh
        int     21h
        mov     edx,OFFSET tgt_path     ; the promised attributes
        movzx   ecx,byte ptr [sys_attr]
        mov     ax,4301h
        int     21h
        clc
        ret

        ; A FILE CUT SHORT, by a full disk or an error, is deleted rather
        ; than left looking whole, as MS-DOS 6.22's SYS deletes a
        ; COMMAND.COM it could not finish.  sy_space counted the room, so
        ; only another program can have filled the disk since.
sc_fail2:
        mov     ebx,[tgt_hdl]
        mov     ah,3Eh
        int     21h
        mov     edx,OFFSET tgt_path
        call    sy_kill
sc_fail1:
        mov     ebx,[src_hdl]
        mov     ah,3Eh
        int     21h
sc_fail:
        stc
        ret

;---------------------------------------------------------------------
; sy_beside - ESI -> a name: alt_path = that name in the directory the
;             interpreter was loaded from.  CF if the kernel will not
;             say where that is, or it is not on the source drive.
;
; ONLY ON THE SOURCE DRIVE.  The source is the disk whose system is
; being copied, and an interpreter loaded from another disk says
; nothing about where this one keeps its files.  It also means the
; file found can never be the one about to be written: the target is
; a different drive, which sy_entry has checked.
;---------------------------------------------------------------------
sy_beside:
        push    esi
        mov     edx,OFFSET alt_path
        mov     ax,0F103h               ; the interpreter's own path
        int     21h
        pop     esi
        jc      sb_no
        cmp     byte ptr [alt_path+1],':'
        jne     sb_no
        mov     al,[alt_path]
        cmp     al,'a'
        jb      sb_up
        cmp     al,'z'
        ja      sb_up
        sub     al,20h
sb_up:
        cmp     al,[src_path]
        jne     sb_no
        mov     edi,OFFSET alt_path     ; the name goes after the last '\'
        mov     edx,edi                 ; or ':'
sb_dir:
        mov     al,[edi]
        or      al,al
        jz      sb_name
        inc     edi
        cmp     al,'\'
        je      sb_mark
        cmp     al,':'
        jne     sb_dir
sb_mark:
        mov     edx,edi
        jmp     short sb_dir
sb_name:
        mov     edi,edx
        call    sy_strcpy
        clc
        ret
sb_no:
        stc
        ret

; sy_puts - the ASCIIZ string at ESI to standard output
sy_puts:
        mov     edx,esi
        xor     ecx,ecx
sp_len:
        cmp     byte ptr [esi+ecx],0
        je      sp_go
        inc     ecx
        jmp     short sp_len
sp_go:
        mov     ebx,1
        mov     ah,40h
        int     21h
        ret

; sy_strcpy - ASCIIZ at ESI to EDI
sy_strcpy:
        push    eax
sy_sc1:
        mov     al,[esi]
        mov     [edi],al
        inc     esi
        inc     edi
        or      al,al
        jnz     sy_sc1
        pop     eax
        ret

;=====================================================================
; Data
;=====================================================================
new_sec     dd  0                       ; BSS carve-outs
tgt_sec     dd  0
s2_buf      dd  0
copy_buf    dd  0
s2_lba      dd  0                       ; where stage 2 went: S2_FIELD
rm_bpc      dd  0                       ; sy_space: bytes a cluster,
rm_run      dd  0                       ; clusters taken so far,
rm_peak     dd  0                       ; ...and the most at any point
rm_list     dd  OFFSET name_io          ; the files sy_files copies, in
            db  0, 1, 0, 0              ; its order: its src_beside for
            dd  OFFSET name_dos         ; each, and 1 if the source must
            db  0, 1, 0, 0              ; have it
            dd  OFFSET name_rm
            db  1, 0, 0, 0
            dd  OFFSET name_cmd
            db  1, 1, 0, 0
            dd  OFFSET name_c16
            db  1, 0, 0, 0
            dd  0
rt_cap      dd  0                       ; sy_space: free root entries,
rt_run      dd  0                       ; the ones taken so far,
rt_left     dd  0                       ; and FAT32 root clusters to read
pb_osize    dd  0                       ; an old PMBOOT.SYS's size,
pb_fsize    dd  0                       ; and pb_first's find's
pb_mine     dw  8 dup(0)                ; the PMBOOT.nnn sy_pmboot made,
pb_aside    dw  0FFFFh                  ; the one the old one went to,
pb_nextn    dw  0                       ; the next nnn to look at,
pb_cand     dw  0                       ; and pb_freename's answer
src_hdl     dd  0
tgt_hdl     dd  0
pb_spc      dd  0                       ; sy_pmboot: the target's layout,
pb_fatlba   dd  0
pb_rootlba  dd  0
pb_datalba  dd  0
pb_clus     dd  0                       ; its clusters,
pb_need     dd  0                       ; the ones stage 2 takes,
pb_start    dd  0                       ; and PMBOOT.SYS's first
pb_holds    dd  0                       ; pb_sim: the tries not in one piece,
pb_csec     dd  0                       ; pb_ent: the FAT sectors held,
pb_ccnt     dd  0                       ; from here, this many
src_log     db  0                       ; 0-based logical drives
tgt_log     db  0
tgt_letter  db  0
tgt_fat     db  0                       ; the target's FAT type: 12, 16, 32
tgt_kind    db  0                       ; how the target boots: sy_kind
pb_temps    db  0                       ; sy_pmboot: PMBOOT.n files made
pb_tries    db  0                       ; ...and tries left
sys_attr    db  0
src_absent  db  0                       ; sy_copy: the source had no such file
src_beside  db  0                       ; sy_copy: look beside the interpreter
                                        ; too
cp_full     db  0                       ; sy_copy: a write came up short
s2_file     db  0                       ; 1 = stage 2 goes in PMBOOT.SYS
sp_why      db  0                       ; sy_space: SPW_*
rt_over     db  0                       ; 1 = a fixed root out of entries
rt_end      db  0                       ; 1 = rt_count past the last entry
pb_old      db  0                       ; pb_plan: 1 = there is a PMBOOT.SYS,
pb_reuse    db  0                       ; 1 = written over where it is
pb_oattr    db  0                       ; its attributes,
pb_fattr    db  0                       ; and pb_first's find's
pb_ioerr    db  0                       ; sy_pmboot: 1 = a write failed
pb_split    db  0                       ; pb_sim: 1 = this try is not one run

name_io     db  'PMIO.SYS',0
name_dos    db  'PMDOS.SYS',0
name_rm     db  'RMDOS.SYS',0
name_cd     db  'RMCD.SYS',0
name_cmd    db  'CMD.EXE',0
name_c16    db  'COMMAND.COM',0
oem_old     db  'PM-DOS  '                ; OEM names PM-DOS once wrote:
            db  'PMDOS0.6'                ; boot sectors, and FORMAT 0.61
OEM_OLDN    EQU ($ - oem_old) / 8
oem_new     db  'MSDOS5.0'                ; FORMAT's now
src_path    db  'A:\'
            db  16 dup(0)
tgt_path    db  'A:\'
            db  16 dup(0)
alt_path    db  SHELLNAME_MAX + 16 dup(0)       ; sy_beside's answer
pb_path     db  'A:\PMBOOT.SYS',0           ; sy_pmboot's file
pb_temp     db  'A:\PMBOOT.000',0           ; ...and the ones it keeps
pb_name     db  'PMBOOT  SYS'               ; ...as the root has it

; ONE ARGUMENT, and it is the target: the source is the current drive,
; which has to be a system disk itself.  A help screen that showed
; MS-DOS's "SYS [drive1:][path] drive2:" would have a user typing
; SYS C: A: and making C: the target.
msg_usage   db  'Copies PM-DOS system files and command interpreter to a disk you specify.',13,10,13,10
            db  'SYS drive:',13,10,13,10
            db  '  drive:  Specifies the drive the files are to be copied to.',13,10
            db  '          The current drive is the source, and must be a system disk.',13,10,'$'
msg_baddrv  db  'Invalid drive specification',13,10,'$'
msg_same    db  'Source and target are the same drive',13,10,'$'
msg_exfat   db  'An exFAT drive cannot hold the system',13,10,'$'
msg_secsize db  'The system needs 512-byte sectors on the drive',13,10,'$'
msg_noroom  db  'No room for system on destination disk',13,10,'$'
msg_ioerr   db  'Disk error writing the system areas',13,10,'$'
msg_nofile  db  'Cannot copy the system files',13,10,'$'
msg_full    db  'Disk full writing $'
msg_crlf    db  13,10,'$'
msg_done    db  'System transferred',13,10,'$'

; The boot code: img_fat12 (BIN\BOOT.BIN, a diskette's), img_fat16
; (BOOT16.BIN), img_fat32 (BOOT32.BIN), 512 bytes each, and img_s2
; (BOOT2.BIN, img_s2_len bytes), made into DB lines by BUILD.CMD with
; TOOLS\BIN2INC just before this file is assembled
        INCLUDE BOOTIMG.INC
.ERRE   img_s2_len LE S2_SECTORS * 512, <stage 2 has outgrown its sectors>
s2_len      dd  img_s2_len              ; for the code above, which wasm
                                        ; cannot give a constant from below

img_end:                                ; the BSS begins here

_SYS    ENDS
        END
