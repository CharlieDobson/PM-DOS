;=====================================================================
; SYS16.ASM - SYS16.COM, make a PM-DOS boot disk from ordinary DOS
;
;   SYS16 d:        transfer the PM-DOS system to drive d:
;
; The same three jobs as the native CMD\SYS\SYS.ASM - boot sector, stage 2
; and the system files - done by a real-mode 16-bit .COM, so a
; PM-DOS disk can be built on any DOS machine instead of only on a
; machine that already has one.
;
; As in SYS.COM, all three boot sectors and stage 2 are BUILT INTO the
; file, turned into DB statements by TOOLS\BIN2INC at build time:
; there is no PM-DOS disk here to read them from - that a PM-DOS disk
; does not exist yet is the entire reason this program exists.
; SYS16.COM is therefore only as current as the build that produced
; it; rebuild it when the boot code moves.
;
; The FAT type decides which of the three gets used, and it is worked
; out here from the TARGET's own BPB by the usual cluster-count rule,
; because there is no PM-DOS kernel around to answer 21h/F1h AL=1.
; A FAT12 volume with the fixed-disk media byte is a hard disk's, and
; gets the FAT16 sector and stage 2.
; The target keeps that BPB and its OEM name, but for the names older
; PM-DOS boot sectors and FORMAT wrote: only the code around them is
; replaced.
; Anything the target's own FORMAT put on the disk - FATs, root,
; FSInfo - is left alone, exactly as SYS.COM leaves it.
;
; It takes any drive letter, as SYS.COM does: the disk being built
; does not care which letter the machine building it happened to use.
; Stage 2 goes where SYS.COM puts it: in the reserved sectors when the
; volume has enough of them, and on a FAT12 or FAT16 volume of fewer -
; one, as MS-DOS's FORMAT and FDISK make it - in the file PMBOOT.SYS,
; in one piece (sy_pmboot), with the boot sector pointing at it.  A FAT32
; volume of fewer than 17 is refused, as SYS.COM refuses it.
; As SYS.COM does, it writes nothing until it has counted the room for
; all of it (sy_space), and a disk that cannot take the whole system is
; refused as it was.
;
; Needs DOS 3.0+ and a 386.  Neither is a restriction: PM-DOS needs a
; 386 to run at all, and the 32-bit registers are what make the
; cluster arithmetic below short enough to read.
;
; Run it from real DOS.  Writing sector 0 from inside Windows needs a
; volume lock this program does not take, and Windows will refuse the
; write rather than corrupt anything - it fails safely, but it fails.
;
; Linked with:  wlink form raw bin order clname CODE offset=0x100
;
; ORDER, not the "option offset=" the rest of this project uses: wlink
; rounds THAT up to the next 4K, so a .COM asking for 100h is built
; for 1000h, DOS loads it at 100h anyway, and every absolute address
; in it points 3840 bytes too high.  It assembles, it links, and it
; runs into nothing.  Every other offset here is already 4K-aligned,
; which is why the rounding has never shown itself before.
;=====================================================================
        .386
        INCLUDE PMDOS.INC

COPYBUF_SIZE    EQU     4000h           ; 16K file-copy buffer
S2_BYTES        EQU     S2_SECTORS * 512

SPW_NOROOM      EQU     0               ; sy_space's reasons: no room,
SPW_IOERR       EQU     1               ; a root that would not read

_SYS16  SEGMENT USE16 PUBLIC 'CODE'
        ASSUME  CS:_SYS16, DS:_SYS16, ES:_SYS16, SS:_SYS16
        ORG     0                       ; the linker puts us at 100h

;=====================================================================
sy_entry:
        cld
        mov     ax,OFFSET img_end       ; scratch above the image - a
        mov     [tgt_sec],ax            ; .COM owns the whole segment,
        add     ax,512                  ; and the top of it is still
        mov     [work_sec],ax           ; a long way below SP
        add     ax,512
        mov     [copy_buf],ax
        add     ax,COPYBUF_SIZE
        mov     [tn_buf],ax             ; 2 x 128: sy_self's true names

;--- the target drive from the tail ----------------------------------
        mov     si,PSP_TAIL
        mov     cl,[si]
        xor     ch,ch
        inc     si
sy_skip:
        or      cx,cx                   ; not JCXZ: the error messages
        jz      sy_usage                ; are too far away to reach
        mov     al,[si]
        cmp     al,' '
        je      sy_step
        cmp     al,9
        jne     sy_arg
sy_step:
        inc     si
        dec     cx
        jmp     short sy_skip
sy_arg:
        cmp     al,'/'
        jne     sy_notsw
        cmp     byte ptr [si+1],'?'     ; /? is a question and gets an
        je      sy_help                 ; answer and an exit code of 0;
        jmp     sy_usage                ; any other switch is a mistake
sy_notsw:
        cmp     cx,2
        jb      sy_usage
        cmp     byte ptr [si+1],':'
        jne     sy_usage
        cmp     al,'a'
        jb      sy_up
        cmp     al,'z'
        ja      sy_up
        sub     al,20h
sy_up:
        cmp     al,'A'
        jb      sy_baddrv
        cmp     al,'Z'
        ja      sy_baddrv
        mov     [tgt_letter],al
        mov     [tgt_path],al           ; patch the path templates
        mov     [pb_path],al
        mov     [pb_temp],al
        mov     [mt_drv],al             ; and the message
        sub     al,'A'
        mov     [tgt_log],al

        mov     si,OFFSET msg_banner
        call    sy_puts
        call    sy_srcdir               ; where our own files live

;--- say WHERE the system files are being looked for -----------------
; The commonest way for this program to fail is for it to be run from
; the very floppy it is transferring to, at which point it hunts for
; PMIO.SYS on the target and finds the target does not have one yet.
; That is invisible unless the deduced directory is printed, so it is
; printed - before anything is written, while the answer is still
; useful.
        mov     si,OFFSET msg_source
        call    sy_puts
        cmp     word ptr [src_len],0
        je      sy_srccur
        mov     si,OFFSET src_dir
        mov     di,OFFSET src_path
        mov     cx,[src_len]
        rep     movsb
        mov     byte ptr [di],0
        mov     si,OFFSET src_path
        jmp     short sy_srcshow
sy_srccur:
        mov     si,OFFSET msg_curdir
sy_srcshow:
        call    sy_puts
        mov     si,OFFSET msg_crlf
        call    sy_puts

;--- the target's boot sector, and what its BPB says it is -----------
        mov     bx,[tgt_sec]
        xor     edx,edx
        mov     cx,1
        call    ab_read
        jc      sy_ioerr
IFDEF SYS16_DEBUG
        call    sy_dump
ENDIF
        call    sy_fattype              ; sets [fat_type], [type_name]
        jc      sy_badbpb
        call    sy_agree                ; ...and the host DOS must read
        jc      sy_disagree             ; the disk the same way we do

        mov     si,OFFSET msg_target
        call    sy_puts
        mov     si,[type_name]
        call    sy_puts

        ; HOW THE TARGET BOOTS: as its FAT type has it, but a FAT12
        ; volume with the fixed-disk media byte is a hard disk's - FORMAT,
        ; FDISK and Setup make one of 32,680 sectors or less - and boots
        ; through stage 2 as FAT16 does
        mov     al,[fat_type]
        cmp     al,12
        jne     sy_kind
        mov     si,[tgt_sec]
        cmp     byte ptr [si+15h],MEDIA_F8
        jne     sy_kind
        mov     al,16
sy_kind:
        mov     [boot_kind],al

;--- pick the matching boot code and give it the target's BPB --------
        mov     si,OFFSET img_fat12
        mov     cx,3Eh - 03h            ; OEM name and BPB: through the
        cmp     byte ptr [boot_kind],12 ; FAT16 EBPB, or the longer
        je      sy_haveimg              ; FAT32 one
        mov     si,OFFSET img_fat16
        cmp     byte ptr [boot_kind],16
        je      sy_haveimg
        mov     si,OFFSET img_fat32
        mov     cx,5Ah - 03h
sy_haveimg:
        push    cx
        mov     di,[work_sec]
        mov     cx,512
        rep     movsb
        pop     cx

        mov     si,[tgt_sec]            ; the target's own name and
        add     si,03h                  ; numbers back over the boot code
        mov     di,[work_sec]
        add     di,03h
        rep     movsb

        ; ...but not a name PM-DOS once wrote, under which MS-DOS does
        ; not trust the BPB (BOOTHD.ASM): FORMAT's MSDOS5.0 in its place
        mov     bx,OFFSET oem_old
        mov     dx,OEM_OLDN
sy_oemchk:
        mov     si,[work_sec]
        add     si,03h
        mov     di,bx
        mov     cx,8
        repe    cmpsb
        je      sy_oemnew
        add     bx,8
        dec     dx
        jnz     sy_oemchk
        jmp     short sy_oemok
sy_oemnew:
        mov     di,[work_sec]
        add     di,03h
        mov     si,OFFSET oem_new
        mov     cx,8
        rep     movsb
sy_oemok:

;--- where stage 2 goes, hard disks only -----------------------------
; IN THE RESERVED SECTORS when there are enough of them.  Writing it
; there anyway on a volume of one reserved sector would land on the
; first FAT, so such a FAT12 or FAT16 volume gets the file PMBOOT.SYS
; instead, and a FAT32 one - every FORMAT there is gives 32 - is
; refused with the classic "No room for system on destination disk".
;---------------------------------------------------------------------
        mov     byte ptr [s2_file],0
        cmp     byte ptr [boot_kind],12
        je      sy_s2where              ; diskettes boot in one sector
        mov     si,[tgt_sec]
        movzx   eax,word ptr [si+0Eh]   ; the target's reserved count
        mov     edx,S2_START16
        cmp     byte ptr [boot_kind],32
        jne     sy_room
        mov     edx,S2_START32
sy_room:
        mov     [s2_lba],edx
        add     edx,S2_SECTORS
        cmp     eax,edx
        jae     sy_s2where
        cmp     byte ptr [boot_kind],32
        je      sy_noroom
        mov     byte ptr [s2_file],1
sy_s2where:

;--- room for all of it, counted while nothing has been written ------
; A source without PMIO.SYS, PMDOS.SYS or CMD.EXE, or one whose file
; would be its own target, is stopped in there with its own message.
        call    sy_space
        jnc     sy_spaceok
        cmp     byte ptr [sp_why],SPW_IOERR
        je      sy_ioerr
        jmp     sy_noroom
sy_spaceok:

;--- stage 2, before the boot sector that finds it -------------------
        cmp     byte ptr [boot_kind],12
        je      sy_boot
        cmp     byte ptr [s2_file],0
        jne     sy_s2file
        mov     edx,[s2_lba]            ; S2_START16 or S2_START32
        mov     bx,OFFSET img_s2        ; written straight out of our
        mov     cx,S2_SECTORS           ; own data, padding and all
        call    ab_write
        jc      sy_ioerr
        jmp     short sy_s2done
sy_s2file:
        call    sy_pmboot               ; -> s2_lba
        jnc     sy_s2done
        cmp     byte ptr [pb_ioerr],0
        jne     sy_ioerr
        jmp     sy_noroom
sy_s2done:
        mov     di,[work_sec]           ; where stage 1 finds it
        mov     eax,[s2_lba]
        mov     [di+S2_FIELD],eax

;--- the boot sector, and on FAT32 its backup ------------------------
sy_boot:
        mov     bx,[work_sec]
        xor     edx,edx
        mov     cx,1
        call    ab_write
        jc      sy_ioerr
        call    pb_dropold              ; the old PMBOOT.SYS, if put aside

        cmp     byte ptr [boot_kind],32 ; FAT32 keeps a backup copy,
        jne     sy_files                ; where its BPB says, if that is
        mov     si,[tgt_sec]            ; in the reserved sectors
        movzx   edx,word ptr [si+32h]
        or      dx,dx
        jz      sy_files
        cmp     dx,[si+0Eh]
        jae     sy_files
        mov     bx,[work_sec]
        mov     cx,1
        call    ab_write
        jc      sy_ioerr

sy_files:
        mov     si,OFFSET msg_boot
        call    sy_puts

;--- the system files ------------------------------------------------
        mov     si,OFFSET name_io
        mov     byte ptr [sys_attr],ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM
        call    sy_copy
        mov     si,OFFSET name_dos
        call    sy_copy
        ; RMDOS.SYS - the DOS the kernel leaves in charge under Windows -
        ; is a system file too and wears the same attributes, but only
        ; if it is there: without it the disk still boots and runs
        ; everything but Windows.  SYS.COM treats it the same.
        mov     byte ptr [cp_optional],1
        mov     si,OFFSET name_rm
        call    sy_copy
        mov     byte ptr [cp_optional],0
        mov     si,OFFSET name_cmd
        mov     byte ptr [sys_attr],ATTR_ARCHIVE
        call    sy_copy
        ; COMMAND.COM, the 16-bit interpreter DOS programs get, only if it
        ; is there: without it the disk still boots and runs everything
        ; but a DOS program that shells out.  SYS.COM treats it the same.
        mov     byte ptr [cp_optional],1
        mov     si,OFFSET name_c16
        call    sy_copy
        mov     byte ptr [cp_optional],0

        ; RMCD.SYS, the CD-ROM's letter under Windows, is an ordinary
        ; file now and COPY carries it.  One an earlier SYS left on the
        ; target as a system file is made ordinary, so that COPY can
        ; replace it.  SYS.COM does the same.
        mov     si,OFFSET name_cd
        mov     di,OFFSET tgt_path + 3
        call    sy_strcpy
        mov     dx,OFFSET tgt_path
        mov     ax,4300h
        int     21h
        jc      sy_cddone               ; the target has none
        test    cl,ATTR_SYSTEM
        jz      sy_cddone
        mov     dx,OFFSET tgt_path
        mov     cx,ATTR_ARCHIVE
        mov     ax,4301h
        int     21h
sy_cddone:

        mov     si,OFFSET msg_done
        call    sy_puts
        mov     ax,4C00h
        int     21h

;--- help, which is not an error -------------------------------------
sy_help:
        mov     si,OFFSET msg_usage
        call    sy_puts
        mov     ax,4C00h
        int     21h

;--- errors ----------------------------------------------------------
sy_usage:
        mov     si,OFFSET msg_usage
        jmp     short sy_die
sy_baddrv:
        mov     si,OFFSET msg_baddrv
        jmp     short sy_die
sy_badbpb:
        mov     si,OFFSET msg_badbpb
        jmp     short sy_die
sy_noroom:
        mov     si,OFFSET msg_noroom
        jmp     short sy_die
sy_ioerr:
        mov     si,OFFSET msg_ioerr
        jmp     short sy_die
sy_disagree:
        mov     si,OFFSET msg_disagree
sy_die:
        call    sy_perr
        mov     ax,4C01h
        int     21h

;=====================================================================
; sy_fattype - the target's boot sector is in [tgt_sec]; work out
;              which FAT it holds and set [fat_type] and [type_name].
;              CF if the BPB is not one this program can use.
;
; The cluster count is the only thing that decides a FAT type - not
; the media byte, not the size of the disk, and not whatever string
; is sitting in the EBPB, which is a comment.  Same rule the kernel
; uses in FAT.INC, and the same one FORMAT used to build the disk.
;=====================================================================
sy_fattype:
        mov     si,[tgt_sec]
        cmp     word ptr [si+0Bh],512   ; the kernel assumes 512 too
        jne     sf_bad
        movzx   ecx,byte ptr [si+0Dh]   ; sectors per cluster
        or      ecx,ecx
        jz      sf_bad
        cmp     byte ptr [si+10h],0     ; number of FATs
        je      sf_bad
        cmp     word ptr [si+0Eh],0     ; reserved sectors
        je      sf_bad

        movzx   eax,word ptr [si+11h]   ; root entries -> sectors
        shl     eax,5
        add     eax,511
        shr     eax,9
        mov     ebx,eax

        movzx   eax,word ptr [si+16h]   ; sectors per FAT, 16 or 32 bit
        or      eax,eax
        jnz     sf_fatsz
        mov     eax,[si+24h]
sf_fatsz:
        movzx   edx,byte ptr [si+10h]
        imul    eax,edx
        add     ebx,eax                 ; FATs + root
        movzx   eax,word ptr [si+0Eh]
        add     ebx,eax                 ; + reserved = the system area

        movzx   eax,word ptr [si+13h]   ; total sectors, 16 or 32 bit
        or      eax,eax
        jnz     sf_total
        mov     eax,[si+20h]
sf_total:
        cmp     eax,ebx
        jbe     sf_bad
        sub     eax,ebx                 ; data sectors
        xor     edx,edx
        div     ecx                     ; -> clusters

        mov     byte ptr [fat_type],12
        mov     word ptr [type_name],OFFSET msg_fat12
        cmp     eax,4085
        jb      sf_ok
        mov     byte ptr [fat_type],16
        mov     word ptr [type_name],OFFSET msg_fat16
        cmp     eax,65525
        jb      sf_ok
        mov     byte ptr [fat_type],32
        mov     word ptr [type_name],OFFSET msg_fat32
sf_ok:
        clc
        ret
sf_bad:
        stc
        ret

;=====================================================================
; sy_agree - does the host DOS read this volume the way its BPB says?
;            CF if it does not.
;
; It is not a silly question.  MS-DOS 6.0 refused a FAT16 BPB on a
; PM-DOS hard disk, called the volume a "probable non-DOS disk", and
; quietly invented a geometry of its own: CHKDSK reports half the
; clusters at twice the size.  This blamed the nine reserved sectors
; stage 2 lives in, but on 6.22 it is the OEM name, 'PM-DOS  ' then:
; the same disk named MSDOS5.0 is read as its BPB says (BOOTHD.ASM).
; A disk still named so is refused here.  Sectors still go
; where they are asked to, because INT 25h/26h count from the start
; of the volume, so the boot sector and stage 2 would land correctly
; - and then the three files would be written into a directory PM-DOS
; will never look at, on a disk that boots as far as "missing command
; interpreter".  Better to refuse than to hand back that disk.
;
; INT 21h/36h is the cheapest way to ask, because the answer comes
; back in the DOS driver's own terms rather than the BPB's.
;=====================================================================
sy_agree:
        push    bx
        push    dx
        mov     ah,36h
        mov     dl,[tgt_log]
        inc     dl                      ; 36h counts drives from 1
        int     21h
        cmp     ax,0FFFFh               ; not a drive DOS will discuss
        je      sa_bad
        mov     si,[tgt_sec]
        cmp     cx,word ptr [si+0Bh]    ; bytes per sector
        jne     sa_bad
        movzx   bx,byte ptr [si+0Dh]    ; sectors per cluster
        cmp     ax,bx
        jne     sa_bad
        pop     dx
        pop     bx
        clc
        ret
sa_bad:
        pop     dx
        pop     bx
        stc
        ret

;=====================================================================
; sy_pmboot - stage 2 (img_s2, padded to its four kilobytes) as the
;             file PMBOOT.SYS in the target's root, in one piece ->
;             s2_lba = the sector it starts at, counted from the start
;             of the volume.  CF if it cannot be made: the disk is full,
;             or eight tries gave no run of clusters long enough;
;             [pb_ioerr] set if a write failed.  FAT12 and FAT16 only,
;             after pb_plan.  Registers kept.
;
; SYS.COM's sy_pmboot (CMD\SYS\SYS.ASM), step for step, in 16 bits: the
; file written and DOS's buffers put on the disk (0Dh), its first
; cluster read out of the root and its chain out of the first FAT.
; Clusters that are not one run are kept by renaming the file
; PMBOOT.nnn, so that the next try is given others, and those files are
; deleted at the end.  A PMBOOT.nnn that is on the disk already is
; somebody else's: it is passed over without using up a try, and never
; deleted.  The deletes are 41h's: the 21h/F1h AL=19h SYS.COM asks
; first is PM-DOS's own.  sy_space has played the tries out on the FAT
; first (pb_sim) and counted their room.
;
; THE OLD ONE STAYS WHERE THE OLD BOOT SECTOR POINTS until the new boot
; sector points somewhere else, as in SYS.COM: one of stage 2's size in
; one piece is written over where it is, any other is renamed aside,
; put back if no try works, and deleted by pb_dropold once the new boot
; sector is on the disk.  A run that ends in "No room" leaves the old
; system as it was.
;=====================================================================
sy_pmboot:
        pushad
        mov     si,OFFSET msg_file      ; "  PMBOOT.SYS", as the files say
        call    sy_puts                 ; theirs
        mov     si,OFFSET pb_path + 3
        call    sy_puts
        mov     si,OFFSET msg_crlf
        call    sy_puts
        mov     byte ptr [pb_ioerr],0
        mov     word ptr [pb_aside],0FFFFh
        mov     byte ptr [pb_temps],0
        mov     word ptr [pb_nextn],0
        mov     byte ptr [pb_tries],8
        cmp     byte ptr [pb_reuse],0
        je      pb_new

        mov     dx,OFFSET pb_path       ; written over where it is
        xor     cx,cx
        mov     ax,4301h
        int     21h
        mov     dx,OFFSET pb_path
        mov     ax,3D01h
        int     21h
        jc      pb_rfail
        mov     bx,ax
        mov     dx,OFFSET img_s2        ; all four kilobytes
        mov     cx,S2_BYTES
        mov     ah,40h
        int     21h
        jc      pb_rclose
        cmp     ax,cx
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
        mov     dx,OFFSET pb_path       ; the old one aside, clusters and all
        xor     cx,cx
        mov     ax,4301h
        int     21h
        call    pb_freename             ; -> pb_temp, [pb_cand]
        jc      pb_oldback
        mov     dx,OFFSET pb_path
        mov     di,OFFSET pb_temp
        mov     ah,56h
        int     21h
        jc      pb_oldback
        mov     ax,[pb_cand]
        mov     [pb_aside],ax
        jmp     short pb_try
pb_oldback:
        movzx   cx,byte ptr [pb_oattr]  ; its attributes back
        mov     dx,OFFSET pb_path
        mov     ax,4301h
        int     21h
        jmp     pb_fail

pb_try:
        mov     dx,OFFSET pb_path
        xor     cx,cx
        mov     ah,3Ch
        int     21h
        jc      pb_fail
        mov     bx,ax
        mov     dx,OFFSET img_s2        ; all four kilobytes
        mov     cx,S2_BYTES
        mov     ah,40h
        int     21h
        jc      pb_wfail
        cmp     ax,cx
        jb      pb_wfail                ; the disk is full
        mov     ah,3Eh
        int     21h
        jc      pb_fail1
        mov     ah,0Dh                  ; DOS's buffers on the disk, for
        int     21h                     ; the reads below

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
        mov     dx,OFFSET pb_path
        mov     di,OFFSET pb_temp
        mov     ah,56h
        int     21h
        jc      pb_fail1
        movzx   bx,byte ptr [pb_temps]  ; ours, to delete at the end
        add     bx,bx
        mov     ax,[pb_cand]
        mov     [pb_mine+bx],ax
        inc     byte ptr [pb_temps]
        jmp     pb_try

pb_whole:
        mov     eax,[pb_start]
        sub     eax,2
        imul    eax,[pb_spc]
        add     eax,[pb_datalba]
        mov     [s2_lba],eax
        mov     dx,OFFSET pb_path
        mov     cx,ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM
        mov     ax,4301h
        int     21h
        clc
        jmp     short pb_out
pb_wfail:
        mov     ah,3Eh                  ; BX is still the handle
        int     21h
pb_fail1:
        mov     dx,OFFSET pb_path
        mov     ah,41h
        int     21h
pb_fail:
        stc
pb_out:
        pushf
pb_tmplp:
        cmp     byte ptr [pb_temps],0   ; the files that held clusters go
        je      pb_tmpok
        dec     byte ptr [pb_temps]
        movzx   bx,byte ptr [pb_temps]
        add     bx,bx
        mov     ax,[pb_mine+bx]
        call    pb_tempname
        mov     dx,OFFSET pb_temp
        mov     ah,41h
        int     21h
        jmp     short pb_tmplp
pb_tmpok:
        popf
        jnc     pb_ret
        call    pb_putback              ; no try worked: the old one back
        stc
pb_ret:
        popad
        ret

;--- pb_layout - the target's FAT12 or FAT16 layout from its BPB (which
;--- sy_fattype has checked): pb_spc, pb_fatlba, pb_rootlba, pb_datalba,
;--- pb_clus and pb_need.  CF if the root does not end below sector
;--- 10000h, where everything pb_first and pb_next read lies.
;--- Registers kept.
pb_layout:
        pushad
        mov     si,[tgt_sec]
        movzx   ecx,byte ptr [si+0Dh]
        mov     [pb_spc],ecx
        movzx   eax,word ptr [si+0Eh]
        mov     [pb_fatlba],eax
        movzx   ebx,word ptr [si+16h]   ; sectors a FAT
        movzx   edx,byte ptr [si+10h]   ; FATs
        imul    ebx,edx
        add     eax,ebx
        mov     [pb_rootlba],eax
        movzx   ebx,word ptr [si+11h]   ; root entries, 16 a sector
        add     ebx,15
        shr     ebx,4
        add     eax,ebx
        mov     [pb_datalba],eax
        cmp     eax,10000h
        jae     pl_bad
        movzx   ebx,word ptr [si+13h]   ; the volume's sectors
        or      ebx,ebx
        jnz     pl_tot
        mov     ebx,[si+20h]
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
;--- layout will not do.  Registers kept.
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
        cmp     ecx,S2_BYTES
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
        mov     edx,eax
        sub     edx,2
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
; SYS.COM's pb_sim in 16 bits.  A try takes the next pb_need free
; clusters lowest first, as MS-DOS gives them out on a disk it has not
; written to since it started, and the PM-DOS kernel on a volume it has
; just read in.  A DOS that has written to the disk can start further on
; and need more tries than this counts: a try that then finds no room
; ends in "No room" with the disk as it was.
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
        pushad
        mov     [pb_cur],eax            ; the cluster in, its entry out
        mov     edx,eax
        cmp     byte ptr [fat_type],12
        jne     pe_16
        shr     edx,1
        add     edx,eax                 ; a byte and a half an entry
        jmp     short pe_off
pe_16:
        add     edx,edx                 ; two bytes an entry
pe_off:
        mov     [pb_eoff],edx           ; EDX = the entry's offset in the
        mov     ecx,edx                 ; FAT, ECX = its sector
        shr     ecx,9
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
        mov     si,[tgt_sec]
        movzx   eax,word ptr [si+16h]   ; the FAT's sectors from there on,
        sub     eax,ecx                 ; at most 32
        jle     pe_32
        cmp     eax,32
        jbe     pe_cnt
pe_32:
        mov     eax,32
pe_cnt:
        mov     [pb_ccnt],eax
        mov     edx,ecx
        add     edx,[pb_fatlba]         ; below 10000h, as pb_layout has it
        mov     cx,ax
        mov     bx,[copy_buf]
        call    ab_read
        jc      pe_bad
pe_have:
        mov     edx,[pb_eoff]
        mov     eax,[pb_csec]
        shl     eax,9
        sub     edx,eax                 ; the offset in what is held
        mov     bx,[copy_buf]
        add     bx,dx
        movzx   eax,word ptr [bx]
        cmp     byte ptr [fat_type],12
        jne     pe_ok
        test    byte ptr [pb_cur],1
        jz      pe_even
        shr     eax,4
        jmp     short pe_ok
pe_even:
        and     eax,0FFFh
pe_ok:
        mov     [pb_cur],eax
        popad
        mov     eax,[pb_cur]
        clc
        ret
pe_bad:
        mov     dword ptr [pb_csec],-1
        popad
        stc
        ret

;--- pb_freename - the next PMBOOT.nnn the target has not got ->
;--- pb_temp and [pb_cand].  One that is there is somebody else's and
;--- is passed over.  CF past PMBOOT.999.  AX lost.
pb_freename:
        push    cx
        push    dx
pfn_next:
        mov     ax,[pb_nextn]
        cmp     ax,1000
        jae     pfn_no
        inc     word ptr [pb_nextn]
        mov     [pb_cand],ax
        call    pb_tempname
        mov     dx,OFFSET pb_temp
        mov     ax,4300h
        int     21h
        jnc     pfn_next                ; there already
        pop     dx
        pop     cx
        clc
        ret
pfn_no:
        pop     dx
        pop     cx
        stc
        ret

;--- pb_tempname - AX = 0 to 999 -> pb_temp = X:\PMBOOT.nnn.  Registers
;--- kept.
pb_tempname:
        push    ax
        push    cx
        push    dx
        mov     cx,10
        xor     dx,dx
        div     cx
        add     dl,'0'
        mov     [pb_temp+12],dl
        xor     dx,dx
        div     cx
        add     dl,'0'
        mov     [pb_temp+11],dl
        add     al,'0'
        mov     [pb_temp+10],al
        pop     dx
        pop     cx
        pop     ax
        ret

;--- pb_putback - the old PMBOOT.SYS sy_pmboot put aside back under its
;--- own name and attributes.  Its clusters never moved.  AX, CX, DX and
;--- DI lost.
pb_putback:
        cmp     word ptr [pb_aside],0FFFFh
        je      pk_out
        mov     ax,[pb_aside]
        call    pb_tempname
        mov     dx,OFFSET pb_temp
        mov     di,OFFSET pb_path
        mov     ah,56h
        int     21h
        movzx   cx,byte ptr [pb_oattr]
        mov     dx,OFFSET pb_path
        mov     ax,4301h
        int     21h
        mov     word ptr [pb_aside],0FFFFh
pk_out:
        ret

;--- pb_dropold - the old PMBOOT.SYS sy_pmboot put aside, deleted now
;--- that the new boot sector points at the new one.  AX and DX lost.
pb_dropold:
        cmp     word ptr [pb_aside],0FFFFh
        je      pd_out
        mov     ax,[pb_aside]
        call    pb_tempname
        mov     dx,OFFSET pb_temp
        mov     ah,41h
        int     21h
        mov     word ptr [pb_aside],0FFFFh
pd_out:
        ret

;--- pb_first - EAX = the first cluster of PMBOOT.SYS, from the root
;--- read sector by sector, and [pb_fattr] and [pb_fsize] its attributes
;--- and size.  CF if the root has no such file.  A directory of that
;--- name is not one: it is passed over, so that sy_pmboot never renames
;--- it aside, and 3Ch then refuses the name before anything is
;--- written.  The other registers kept, but for what ab_read takes.
pb_first:
        push    si
        push    di
        mov     eax,[pb_rootlba]
        mov     [pb_lba],eax
pf_sec:
        mov     edx,[pb_lba]
        cmp     edx,[pb_datalba]
        jae     pf_no
        mov     bx,[copy_buf]
        mov     cx,1
        call    ab_read
        jc      pf_no
        mov     bx,[copy_buf]
        mov     cx,16                   ; entries in the sector
pf_ent:
        cmp     byte ptr [bx],0         ; the end of the directory
        je      pf_no
        test    byte ptr [bx+0Bh],ATTR_VOLUME OR ATTR_DIR
        jnz     pf_next                 ; a label, a long name's part, or a
                                        ; directory
        mov     si,bx
        mov     di,OFFSET pb_name
        push    cx
        mov     cx,11
        repe    cmpsb
        pop     cx
        je      pf_hit
pf_next:
        add     bx,32
        loop    pf_ent
        inc     dword ptr [pb_lba]
        jmp     short pf_sec
pf_hit:
        mov     al,[bx+0Bh]
        mov     [pb_fattr],al
        mov     eax,[bx+1Ch]
        mov     [pb_fsize],eax
        movzx   eax,word ptr [bx+1Ah]
        clc
        jmp     short pf_out
pf_no:
        stc
pf_out:
        pop     di
        pop     si
        ret

;--- pb_next - EAX = a cluster -> EAX = its FAT entry, through the first
;--- FAT.  Two sectors are read: a FAT12 entry can straddle them.  CF on
;--- a read error.  The other registers kept.
pb_next:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        mov     [pb_cur],eax
        mov     edx,eax
        cmp     byte ptr [fat_type],12
        jne     pn_16
        shr     edx,1
        add     edx,eax                 ; a byte and a half an entry
        jmp     short pn_at
pn_16:
        add     edx,edx                 ; two bytes an entry
pn_at:
        mov     ecx,edx
        and     cx,1FFh
        mov     [pb_ofs],cx             ; the entry's offset in the sector
        shr     edx,9
        add     edx,[pb_fatlba]         ; DX = its sector (pb_datalba is
        mov     bx,[copy_buf]           ; below 10000h, and the FAT in front)
        mov     cx,2
        call    ab_read
        jc      pn_out
        mov     bx,[copy_buf]
        add     bx,[pb_ofs]
        movzx   eax,word ptr [bx]
        cmp     byte ptr [fat_type],12
        jne     pn_ok
        test    byte ptr [pb_cur],1
        jz      pn_even
        shr     eax,4
        jmp     short pn_ok
pn_even:
        and     eax,0FFFh
pn_ok:
        clc
pn_out:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; ab_read / ab_write - EDX = first logical sector, CX = sectors,
;                      BX -> buffer, [tgt_log] = drive.  CF on error.
;
; INT 25h and 26h come in two shapes.  The original addresses sectors
; with a 16-bit DX and cannot speak to a volume of more than 65535 of
; them; DOS 4.0 added a packet whose sector number is 32 bits wide.
; Which one a given DOS will accept for a given volume is not worth
; predicting, so the first call tries the old form and, if it is
; refused, switches to the packet and stays there.  Nearly every sector
; this program touches is in front of the data area - the reserved
; sectors, and for PMBOOT.SYS the first FAT and the root - so the
; choice is about what DOS will allow.  A sector past 65535, a FAT32
; root's or its FAT's (rt_count), goes in the packet, the only form
; that can name it.
;
; Every register but the segments may come back changed, as DOS
; documents for both calls, and the direction flag is put back clear.
;
; Both forms leave the CALLER'S flags on the stack - a 1983 calling
; convention that outlived its reason.  Rather than pop the word and
; trust every DOS and every emulator to have left exactly one, SP is
; saved across the call and put back: the carry is carried over the
; top of that in AX, because MOV SP does not touch the flags and SBB
; AX,AX / ADD AX,1 turns a carry into a register and back again.
;=====================================================================
ab_read:
        mov     byte ptr [ab_wr],0
        jmp     short ab_go
ab_write:
        mov     byte ptr [ab_wr],1
ab_go:
        mov     [ab_lba],edx
        mov     [ab_cnt],cx
        mov     [ab_buf],bx
        mov     byte ptr [ab_again],0
IFDEF SYS16_FAKEIO
        jmp     ab_fake                 ; see the note at ab_fake
ENDIF
ab_try:
        mov     [ab_sp],sp
        cmp     byte ptr [ab_ext],0
        jne     ab_packet
        cmp     word ptr [ab_lba+2],0   ; past what 16 bits can name
        jne     ab_packet

        mov     al,[tgt_log]            ; the original form
        mov     bx,[ab_buf]
        mov     cx,[ab_cnt]
        mov     dx,word ptr [ab_lba]
        cmp     byte ptr [ab_wr],0
        je      ab_c25
        int     26h
        jmp     short ab_done
ab_c25:
        int     25h
        jmp     short ab_done

ab_packet:
        mov     eax,[ab_lba]            ; the DOS 4.0 packet
        mov     [ab_pkt],eax
        mov     ax,[ab_cnt]
        mov     word ptr [ab_pkt+4],ax
        mov     ax,[ab_buf]
        mov     word ptr [ab_pkt+6],ax
        mov     word ptr [ab_pkt+8],ds
        mov     al,[tgt_log]
        mov     cx,0FFFFh
        mov     bx,OFFSET ab_pkt
        cmp     byte ptr [ab_wr],0
        je      ab_p25
        int     26h
        jmp     short ab_done
ab_p25:
        int     25h

ab_done:
        sbb     ax,ax                   ; the carry into a register,
        mov     sp,[ab_sp]              ; the stack back to our own,
        cld
        add     ax,1                    ; and the carry out again
        jnc     ab_ok
        cmp     byte ptr [ab_again],0
        jne     ab_bad
        cmp     byte ptr [ab_ext],0
        jne     ab_bad
        cmp     word ptr [ab_lba+2],0   ; the packet was all there was
        jne     ab_bad
        mov     byte ptr [ab_ext],1     ; refused - try the packet once
        mov     byte ptr [ab_again],1
        jmp     short ab_try
ab_ok:
        clc
        ret
ab_bad:
        stc
        ret

IFDEF SYS16_FAKEIO
;---------------------------------------------------------------------
; ab_fake - the volume's first sectors in an ordinary file, SECTORS.BIN
;
; Built only with -dSYS16_FAKEIO, and only because DOSBox 0.74's INT
; 25h is a stub: it clears carry and leaves the buffer exactly as it
; found it, so under DOSBox this program can never get past reading
; the target's BPB.  Swapping the two INT calls for file I/O runs
; every other line - the FAT-type rule, the splice, the room check,
; the stage-2 placement, the copies - against a sector image that can
; then be checked byte for byte on the host.  The two INT calls
; themselves are the one part of this program a real DOS has to test.
;---------------------------------------------------------------------
ab_fake:
        mov     dx,OFFSET fake_name
        mov     ax,3D02h
        int     21h
        jc      ab_bad
        mov     bx,ax
        mov     ax,word ptr [ab_lba]    ; sector -> byte offset
        mov     dx,512
        mul     dx
        mov     cx,dx
        mov     dx,ax
        mov     ax,4200h
        int     21h
        jc      af_shut
        mov     ax,[ab_cnt]
        mov     dx,512
        mul     dx
        mov     cx,ax
        mov     dx,[ab_buf]
        mov     ah,3Fh
        cmp     byte ptr [ab_wr],0
        je      af_go
        mov     ah,40h
af_go:
        int     21h
af_shut:
        pushf
        mov     ah,3Eh                  ; BX is still the handle: DOS
        int     21h                     ; hands back everything but AX
        popf
        jc      ab_bad
        clc
        ret
fake_name   db  'SECTORS.BIN',0
ENDIF

;=====================================================================
; sy_srcdir - the directory SYS16.COM itself was loaded from, which is
;             where PMIO.SYS and friends are expected to be sitting.
;
; DOS 3.0 put the program's own path at the end of its environment,
; and it is the only way a .COM can find out where it came from - the
; command tail does not carry it.  On anything older, or if the
; environment looks wrong, the prefix stays empty and the files are
; looked for in the current directory, which is where sy_copy falls
; back to in any case.
;=====================================================================
sy_srcdir:
        push    es
        mov     word ptr [src_len],0
        mov     ah,30h
        int     21h
        cmp     al,3
        jae     sd_env
        push    dx                      ; or PM-DOS, whose own version is
        mov     bx,0FFFFh               ; 0.x.  A DOS that answers 3306h
        mov     ax,3306h                ; is DOS 5 or later whatever 30h
        int     21h                     ; says; DOS 1 to 4 leave BX alone
        pop     dx
        cmp     bx,0FFFFh
        je      sd_out
sd_env:
        mov     bx,2Ch                  ; PSP: environment segment
        mov     es,[bx]
        mov     ax,es
        or      ax,ax
        jz      sd_out
        xor     di,di
sd_scan:
        cmp     byte ptr es:[di],0      ; the double zero that ends it
        jne     sd_next
        cmp     byte ptr es:[di+1],0
        je      sd_found
sd_next:
        inc     di
        cmp     di,7FF0h                ; a runaway environment is not
        jb      sd_scan                 ; worth chasing off the end
        jmp     short sd_out
sd_found:
        add     di,4                    ; past both zeros and the count

        xor     bx,bx                   ; BX = length kept so far
        xor     cx,cx                   ; CX = length up to the last \
sd_copy:
        mov     al,es:[di]
        or      al,al
        jz      sd_cut
        mov     [src_dir+bx],al
        inc     di
        inc     bx
        cmp     al,'\'
        je      sd_mark
        cmp     al,':'
        jne     sd_more
sd_mark:
        mov     cx,bx                   ; keep the separator itself
sd_more:
        cmp     bx,80
        jb      sd_copy
        xor     cx,cx                   ; too long to be a real path
sd_cut:
        mov     [src_len],cx
sd_out:
        pop     es
        ret

;=====================================================================
; sy_space - CF if the target cannot take the whole system, with
;            [sp_why] = SPW_NOROOM, or SPW_IOERR when the target's root
;            would not read.  Called before a byte is written, so that
;            a disk refused is left as it was.  A source without
;            PMIO.SYS, PMDOS.SYS or CMD.EXE, a source file that is its
;            own target (sy_self), or a directory in the target's root
;            under the name of a file to be copied (rm_add), ends the
;            program here, with the message sy_copy would give.
;
; EVERY FILE sy_copy will copy, in whole clusters of the target, and
; PMBOOT.SYS when [s2_file] says it is made, less what the target's own
; copy of each gives back when it is replaced.  The files go across
; one at a time and an old copy is only freed when its file's turn
; comes, so what has to be free is the most the running count ever
; reaches, not the sum at the end.  An old PMBOOT.SYS that sy_pmboot
; writes over takes nothing; one it puts aside is held while the new
; one is made, and given back before the files go.
;
; AND THE ROOT'S ENTRIES (rt_count, rt_add), as SYS.COM counts them:
; one for every name new to the root, a fixed root's free ones the
; limit, a FAT32 root growing by a cluster when its own run out.  The
; PMBOOT.nnn files sy_pmboot keeps while it tries take one each, as many
; as pb_sim finds on the FAT, and give them back before the files go.
; Their clusters are given back then too, so they cannot make a file
; come up short; pb_sim has found them free.
;
; 36h's free count is 16 bits.  A volume with more free clusters than
; that answers 65535, which is still more than the system takes.
; sy_agree has already checked that 36h counts in the BPB's clusters.
;=====================================================================
sy_space:
        pushad
        mov     byte ptr [sp_why],SPW_NOROOM
        mov     si,[tgt_sec]
        movzx   eax,byte ptr [si+0Dh]
        shl     eax,9
        mov     [rm_bpc],eax            ; bytes a cluster
        xor     eax,eax
        mov     [rm_run],eax            ; clusters taken so far
        mov     [rm_peak],eax           ; ...and the most at any point
        mov     [rt_run],eax            ; root entries taken so far
        mov     ah,0Dh                  ; DOS's buffers on the disk, for
        int     21h                     ; the root and FAT reads below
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
        mov     cx,word ptr [pb_holds]  ; the PMBOOT.nnn files' while it is
        jcxz    rs_held                 ; made, gone again before the files
rs_hold:
        call    rt_add
        loop    rs_hold
        mov     eax,[pb_holds]
        sub     [rt_run],eax
rs_held:
        mov     eax,S2_BYTES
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
        mov     bx,OFFSET rm_list
rs_next:
        mov     si,[bx]
        or      si,si
        jz      rs_free
        push    bx
        mov     [cp_name],si
        mov     di,OFFSET tgt_path + 3  ; the target's root + the name
        call    sy_strcpy
        call    sy_opensrc              ; -> AX = handle
        pop     bx
        jc      rs_none
        push    bx
        mov     bx,ax
        call    rm_hsize                ; -> EAX = its bytes, closed
        call    sy_self                 ; a file onto itself stops here
        mov     dx,OFFSET tgt_path
        call    rm_add
        pop     bx
rs_skip:
        add     bx,4
        jmp     short rs_next
rs_none:
        cmp     byte ptr [bx+2],0       ; optional: sy_copy skips it
        je      rs_skip
        jmp     sc_fatal                ; "Cannot find NAME", AX its code
rs_free:
        cmp     byte ptr [rt_over],0    ; a fixed root out of entries
        jne     rs_short
        mov     ah,36h
        mov     dl,[tgt_log]
        inc     dl                      ; 36h counts drives from 1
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

; rm_add - EAX = the bytes a file will have, DX -> its path on the
;          target: the running counts and their peaks brought up to date
rm_add:
        push    eax
        mov     ax,3D00h                ; the old copy, if there is one,
        int     21h                     ; is given back first: 3Ch cuts it
        jc      ra_new                  ; to nothing before a byte goes in
        mov     bx,ax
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
        mov     word ptr [err_ax],ERR_ACCESS ; what 3Ch would have said,
        mov     si,OFFSET msg_crfail    ; before a byte is written
        jmp     sc_die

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
        cmp     byte ptr [fat_type],32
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
;            [rt_over] cleared, as SYS.COM's rt_count: a fixed root read
;            sector by sector, a FAT32 one cluster by cluster down its
;            chain; a deleted entry is free, and so are one that starts
;            with 0 and every one after it.  CF on a read error, with
;            [sp_why] = SPW_IOERR, or on a layout that will not do.
;---------------------------------------------------------------------
rt_count:
        pushad
        xor     eax,eax
        mov     [rt_cap],eax
        mov     byte ptr [rt_over],0
        mov     byte ptr [rt_end],0
        cmp     byte ptr [fat_type],32
        je      rc_fat32
        call    pb_layout
        jc      rc_bad
        mov     eax,[pb_rootlba]
        mov     [rt_lba],eax
rc_fsec:
        mov     eax,[rt_lba]
        cmp     eax,[pb_datalba]
        jae     rc_ok
        call    rt_sector               ; [rt_lba]'s entries counted
        jc      rc_rderr
        inc     dword ptr [rt_lba]
        jmp     short rc_fsec

rc_fat32:
        mov     si,[tgt_sec]
        movzx   ecx,byte ptr [si+0Dh]
        mov     [pb_spc],ecx
        movzx   eax,word ptr [si+0Eh]
        mov     [pb_fatlba],eax
        movzx   edx,byte ptr [si+10h]   ; FATs
        mov     ebx,[si+24h]            ; sectors a FAT
        imul    ebx,edx
        add     eax,ebx
        mov     [pb_datalba],eax
        mov     ebx,[si+20h]            ; the volume's sectors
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
        mov     eax,[si+2Ch]            ; the root's first cluster
rc_clus:
        and     eax,0FFFFFFFh
        cmp     eax,2
        jb      rc_ok
        mov     ecx,[pb_clus]
        add     ecx,2
        cmp     eax,ecx
        jae     rc_ok                   ; the end of the chain
        mov     [rt_clus],eax
        sub     eax,2
        mul     dword ptr [pb_spc]
        add     eax,[pb_datalba]
        mov     [rt_lba],eax
        mov     eax,[pb_spc]
        mov     [rt_k],eax
rc_csec:
        call    rt_sector
        jc      rc_rderr
        inc     dword ptr [rt_lba]
        dec     dword ptr [rt_k]
        jnz     rc_csec
        mov     eax,[rt_clus]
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

; rt_sector - the root sector [rt_lba]: its free entries added to
;             [rt_cap].  Past the end of the directory it is not read.
;             CF on a read error.  Registers kept.
rt_sector:
        pushad
        cmp     byte ptr [rt_end],0
        jne     rs2_all
        mov     edx,[rt_lba]
        mov     bx,[copy_buf]
        mov     cx,1
        call    ab_read
        jc      rs2_bad
        mov     bx,[copy_buf]
        mov     cx,16                   ; entries in the sector
rs2_ent:
        mov     al,[bx]
        or      al,al
        jz      rs2_end
        cmp     al,0E5h
        jne     rs2_used
        inc     dword ptr [rt_cap]
rs2_used:
        add     bx,32
        loop    rs2_ent
        jmp     short rs2_ok
rs2_end:
        mov     byte ptr [rt_end],1     ; this one and the rest
        movzx   ecx,cx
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
        push    esi
        push    edi
        mov     edx,eax
        shl     edx,2                   ; four bytes an entry
        mov     cx,dx
        and     cx,1FFh
        mov     [pb_ofs],cx
        shr     edx,9
        add     edx,[pb_fatlba]
        mov     bx,[copy_buf]
        mov     cx,1
        call    ab_read
        jc      rn_out
        mov     bx,[copy_buf]
        add     bx,[pb_ofs]
        mov     eax,[bx]
        and     eax,0FFFFFFFh
        clc
rn_out:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; sy_self - stop, before anything is written, when the source file just
;           opened (src_path) is the very file tgt_path names: 3Ch on
;           the target would cut the source to nothing before a byte
;           of it was read.  60h's true names are compared, so the
;           target's own drive is still a source from another directory,
;           and a second letter for the same disk (SUBST, ASSIGN) is
;           caught as well.  A path 60h will not resolve is taken as a
;           different file.  Registers kept.
;---------------------------------------------------------------------
sy_self:
        pushad
        mov     si,OFFSET src_path
        mov     di,[tn_buf]
        mov     ah,60h
        int     21h
        jc      ss_out
        mov     si,OFFSET tgt_path
        mov     di,[tn_buf]
        add     di,128
        mov     ah,60h
        int     21h
        jc      ss_out
        mov     si,[tn_buf]
        mov     di,si
        add     di,128
ss_cmp:
        mov     al,[si]
        cmp     al,[di]
        jne     ss_out
        inc     si
        inc     di
        or      al,al
        jnz     ss_cmp
        mov     si,OFFSET msg_self      ; the same file
        call    sy_perr
        mov     si,OFFSET tgt_path
        call    sy_perr
        mov     si,OFFSET msg_crlf
        call    sy_perr
        mov     ax,4C01h
        int     21h
ss_out:
        popad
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

; rm_hsize - BX = an open handle -> EAX = its file's size; the handle
;            closed.  0 if the size cannot be had.
rm_hsize:
        push    ecx
        push    edx
        mov     ax,4202h                ; to the end: DX:AX = the size
        xor     cx,cx
        xor     dx,dx
        int     21h
        jnc     rh_got
        xor     ax,ax
        xor     dx,dx
rh_got:
        shl     edx,16
        mov     dx,ax
        push    edx
        mov     ah,3Eh
        int     21h
        pop     eax
        pop     edx
        pop     ecx
        ret

;=====================================================================
; sy_opensrc - [cp_name] -> a bare 8.3 name.  Open it read-only from
;              our own directory, or else from the current one.  AX =
;              the handle, or CF and AX = DOS's error code.
;
; The prefix lives in src_dir and the candidate path is built fresh in
; src_path every time.  It used to be built ONCE, in place, and the
; current-directory fallback below overwrote the whole of src_path
; with the bare name - so the file after the first one to fall back was
; looked for at "<prefix bytes of the PREVIOUS name><this name>", a
; path that cannot exist.  It then fell back itself and worked, which
; is exactly why it survived: the bug repaired its own symptom one file
; late.
;=====================================================================
sy_opensrc:
        mov     si,OFFSET src_dir       ; our directory...
        mov     di,OFFSET src_path
        mov     cx,[src_len]
        rep     movsb
        mov     si,[cp_name]            ; ...+ the name
        call    sy_strcpy
        mov     dx,OFFSET src_path
        mov     ax,3D00h
        int     21h
        jnc     so_out
        cmp     word ptr [src_len],0
        je      so_fail
        mov     si,[cp_name]            ; not beside us - try the
        mov     di,OFFSET src_path      ; current directory
        call    sy_strcpy
        mov     dx,OFFSET src_path
        mov     ax,3D00h
        int     21h
        jnc     so_out
so_fail:
        stc
so_out:
        ret

;=====================================================================
; sy_copy - SI -> a bare 8.3 name.  Copy it from our own directory to
;           the root of the target and give it [sys_attr].  Any
;           failure ends the program: a half-transferred system is
;           worse than none, and there is nothing useful to carry on
;           with once a system file is missing.  sy_space has made
;           sure the disk has the room.
;=====================================================================
sy_copy:
        mov     [cp_name],si
        mov     di,OFFSET tgt_path + 3  ; the target's root + the name
        call    sy_strcpy

        mov     si,OFFSET msg_file      ; "  PMIO.SYS"
        call    sy_puts
        mov     si,[cp_name]
        call    sy_puts
        mov     si,OFFSET msg_crlf
        call    sy_puts

        call    sy_opensrc
        jc      sc_nosrc
        mov     [src_hdl],ax

        mov     dx,OFFSET tgt_path      ; a previous system's file may
        xor     cx,cx                   ; be sitting there read-only
        mov     ax,4301h
        int     21h                     ; failure just means "new"

        mov     dx,OFFSET tgt_path
        xor     cx,cx
        mov     ah,3Ch
        int     21h
        jc      sc_nodst
        mov     [tgt_hdl],ax

sc_pump:
        mov     bx,[src_hdl]
        mov     cx,COPYBUF_SIZE
        mov     dx,[copy_buf]
        mov     ah,3Fh
        int     21h
        jc      sc_rdfail
        or      ax,ax
        jz      sc_done
        mov     cx,ax
        mov     bx,[tgt_hdl]
        mov     dx,[copy_buf]
        mov     ah,40h
        int     21h
        jc      sc_iofail
        cmp     ax,cx
        jb      sc_full
        jmp     short sc_pump

sc_done:
        mov     bx,[tgt_hdl]
        mov     ah,3Eh
        int     21h
        mov     bx,[src_hdl]
        mov     ah,3Eh
        int     21h
        mov     dx,OFFSET tgt_path      ; the promised attributes
        movzx   cx,byte ptr [sys_attr]
        mov     ax,4301h
        int     21h
        ret

;---------------------------------------------------------------------
; The failure paths.  AX is captured FIRST at every one of them: after
; a failed INT 21h it holds the DOS error code, and the very next
; thing each of these does is close handles, which destroys it.  Three
; different failures used to print two nearly identical messages and
; no code at all, so "it would not copy PMIO.SYS" could mean the
; source was not found, the target could not be created, or the disk
; filled up - and there was no way to tell them apart from the output.
;
; A WRITE THAT COMES UP SHORT is a full disk - sy_space counted the
; room, so only another program can have taken it since - and 40h then
; hands back the bytes it wrote, not an error code: the line says "Disk
; full" and gives no code.  A file cut short, by that or by an error,
; is deleted rather than left looking whole, as MS-DOS 6.22's SYS
; deletes a COMMAND.COM it could not finish.
;---------------------------------------------------------------------
sc_full:
        mov     byte ptr [err_none],1   ; AX is a byte count, not a code
        mov     si,OFFSET msg_full
        jmp     short sc_shut
sc_rdfail:
        mov     [err_ax],ax             ; the source would not read
        mov     si,OFFSET msg_rdfail
        jmp     short sc_shut
sc_iofail:
        mov     [err_ax],ax
        mov     si,OFFSET msg_wrfail
sc_shut:
        push    si
        mov     bx,[tgt_hdl]
        mov     ah,3Eh
        int     21h
        mov     dx,OFFSET tgt_path      ; the part written goes
        mov     ah,41h
        int     21h
        mov     bx,[src_hdl]
        mov     ah,3Eh
        int     21h
        pop     si
        jmp     short sc_die
sc_nodst:
        mov     [err_ax],ax
        mov     si,OFFSET msg_crfail
        mov     bx,[src_hdl]
        mov     ah,3Eh
        int     21h
        jmp     short sc_die
sc_nosrc:
        cmp     byte ptr [cp_optional],0
        je      sc_fatal
        mov     si,OFFSET msg_skipped   ; an optional file: say so, go on
        call    sy_puts
        ret
sc_fatal:
        mov     [err_ax],ax
        mov     si,OFFSET msg_nosrc
sc_die:
        call    sy_perr
        mov     si,[cp_name]
        call    sy_perr
        cmp     byte ptr [err_none],0
        jne     sx_nocode
        mov     si,OFFSET msg_errcode
        call    sy_perr
        mov     al,byte ptr [err_ax+1]
        call    sy_hexe
        mov     al,byte ptr [err_ax]
        call    sy_hexe
sx_nocode:
        mov     si,OFFSET msg_crlf
        call    sy_perr
        mov     si,OFFSET msg_lastpath
        call    sy_perr
        mov     si,OFFSET src_path
        call    sy_perr
        mov     si,OFFSET msg_crlf
        call    sy_perr
        mov     si,OFFSET msg_tgtpath
        call    sy_perr
        mov     si,OFFSET tgt_path
        call    sy_perr
        mov     si,OFFSET msg_crlf
        call    sy_perr
        mov     ax,4C01h
        int     21h

;---------------------------------------------------------------------
; sy_puts / sy_perr - the ASCIIZ string at SI to stdout / stderr
;---------------------------------------------------------------------
sy_perr:
        mov     word ptr [ps_hdl],2
        jmp     short sy_puts0
sy_puts:
        mov     word ptr [ps_hdl],1
sy_puts0:
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        mov     dx,si
        xor     cx,cx
sp_len:
        cmp     byte ptr [si],0
        je      sp_go
        inc     si
        inc     cx
        jmp     short sp_len
sp_go:
        jcxz    sp_out
        mov     bx,[ps_hdl]
        mov     ah,40h
        int     21h
sp_out:
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

IFDEF SYS16_DEBUG
;---------------------------------------------------------------------
; sy_dump - the first 24 bytes of the sector buffer, in hex.  Built
;           only with -dSYS16_DEBUG, because when a boot sector will
;           not parse the first question is always whether it was ever
;           read - and INT 25h is perfectly capable of saying yes and
;           leaving the buffer exactly as it found it.
;---------------------------------------------------------------------
sy_dump:
        push    cx
        push    si
        mov     si,[tgt_sec]
        mov     cx,24
sd_lp:
        mov     al,[si]
        inc     si
        push    si
        call    sy_hex
        pop     si
        loop    sd_lp
        mov     si,OFFSET msg_crlf
        call    sy_puts
        pop     si
        pop     cx
        ret

sy_hex:
        push    ax
        mov     ah,al
        shr     al,4
        call    sy_nyb
        mov     [hexbuf],al
        mov     al,ah
        and     al,0Fh
        call    sy_nyb
        mov     [hexbuf+1],al
        mov     si,OFFSET hexbuf
        call    sy_puts
        pop     ax
        ret
sy_nyb:
        add     al,'0'
        cmp     al,'9'
        jbe     sy_n1
        add     al,7
sy_n1:
        ret
hexbuf      db  '00 ',0
ENDIF

;---------------------------------------------------------------------
; sy_hexe - AL as two hex digits on STDERR.  A separate routine from
;           the SYS16_DEBUG sy_hex above on purpose: this one is
;           always built, goes to the same handle as the error text it
;           is embedded in, and has no trailing space.
;---------------------------------------------------------------------
sy_hexe:
        push    ax
        push    si
        mov     ah,al
        shr     al,4
        call    sy_nybe
        mov     [ehexbuf],al
        mov     al,ah
        call    sy_nybe
        mov     [ehexbuf+1],al
        mov     si,OFFSET ehexbuf
        call    sy_perr
        pop     si
        pop     ax
        ret
sy_nybe:
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     sy_ne1
        add     al,7
sy_ne1:
        ret
ehexbuf     db  '00',0

;---------------------------------------------------------------------
; sy_strcpy - the ASCIIZ string at SI to DI, terminator included
;---------------------------------------------------------------------
sy_strcpy:
        push    ax
sy_sc1:
        mov     al,[si]
        mov     [di],al
        inc     si
        inc     di
        or      al,al
        jnz     sy_sc1
        pop     ax
        ret

;=====================================================================
; Data
;=====================================================================
tgt_sec     dw  0                       ; scratch carve-outs
work_sec    dw  0
copy_buf    dw  0
src_hdl     dw  0
tgt_hdl     dw  0
cp_name     dw  0
src_len     dw  0
type_name   dw  0
ps_hdl      dw  1
tn_buf      dw  0                       ; sy_self's two true names
ab_lba      dd  0
ab_cnt      dw  0
ab_buf      dw  0
ab_sp       dw  0
ab_wr       db  0
ab_ext      db  0                       ; 0 = the DOS 3 form still works
ab_again    db  0
ab_pkt      dd  0                       ; DOS 4 packet: sector,
            dw  0                       ; count,
            dd  0                       ; buffer
err_ax      dw  0                       ; the failing call's AX, kept
err_none    db  0                       ; ...or 1: it is no error code
s2_file     db  0                       ; 1 = stage 2 goes in PMBOOT.SYS
s2_lba      dd  0                       ; where stage 2 went: S2_FIELD
rm_bpc      dd  0                       ; sy_space: bytes a cluster,
rm_run      dd  0                       ; clusters taken so far,
rm_peak     dd  0                       ; ...and the most at any point
rm_list     dw  OFFSET name_io          ; the files sy_copy copies, in
            db  1, 0                    ; its order, and 1 if the source
            dw  OFFSET name_dos         ; must have it
            db  1, 0
            dw  OFFSET name_rm
            db  0, 0
            dw  OFFSET name_cmd
            db  1, 0
            dw  OFFSET name_c16
            db  0, 0
            dw  0
rt_cap      dd  0                       ; sy_space: free root entries,
rt_run      dd  0                       ; the ones taken so far,
rt_left     dd  0                       ; FAT32 root clusters to read,
rt_lba      dd  0                       ; the root sector rt_sector reads,
rt_clus     dd  0                       ; ...the FAT32 cluster it is in,
rt_k        dd  0                       ; ...and the sectors left there
pb_osize    dd  0                       ; an old PMBOOT.SYS's size,
pb_fsize    dd  0                       ; and pb_first's find's
pb_mine     dw  8 dup(0)                ; the PMBOOT.nnn sy_pmboot made,
pb_aside    dw  0FFFFh                  ; the one the old one went to,
pb_nextn    dw  0                       ; the next nnn to look at,
pb_cand     dw  0                       ; and pb_freename's answer
sp_why      db  0                       ; sy_space: SPW_*
rt_over     db  0                       ; 1 = a fixed root out of entries
rt_end      db  0                       ; 1 = rt_count past the last entry
pb_old      db  0                       ; pb_plan: 1 = there is a PMBOOT.SYS,
pb_reuse    db  0                       ; 1 = written over where it is
pb_oattr    db  0                       ; its attributes,
pb_fattr    db  0                       ; and pb_first's find's
pb_ioerr    db  0                       ; sy_pmboot: 1 = a write failed
pb_spc      dd  0                       ; sy_pmboot: the target's layout,
pb_fatlba   dd  0
pb_rootlba  dd  0
pb_datalba  dd  0
pb_clus     dd  0                       ; its clusters,
pb_need     dd  0                       ; the ones stage 2 takes,
pb_start    dd  0                       ; and PMBOOT.SYS's first;
pb_lba      dd  0                       ; the root sector pb_first reads,
pb_cur      dd  0                       ; the cluster pb_next looks up
pb_ofs      dw  0                       ; ...and its entry's offset
pb_holds    dd  0                       ; pb_sim: the tries not in one piece
pb_csec     dd  0                       ; pb_ent: the FAT sectors held,
pb_ccnt     dd  0                       ; from here, this many;
pb_eoff     dd  0                       ; its entry's offset in the FAT
pb_split    db  0                       ; pb_sim: 1 = this try is not one run
pb_temps    db  0                       ; PMBOOT.00n files made
pb_tries    db  0                       ; ...and tries left
tgt_log     db  0
tgt_letter  db  0
fat_type    db  0
boot_kind   db  0                       ; 12 a diskette, 16 a hard disk's
                                        ; FAT12 or FAT16, 32 FAT32
sys_attr    db  0
oem_old     db  'PM-DOS  '                ; OEM names PM-DOS once wrote:
            db  'PMDOS0.6'                ; boot sectors, and FORMAT 0.61
OEM_OLDN    EQU ($ - oem_old) / 8
oem_new     db  'MSDOS5.0'                ; FORMAT's now

name_io     db  'PMIO.SYS',0
name_dos    db  'PMDOS.SYS',0
name_rm     db  'RMDOS.SYS',0
name_cd     db  'RMCD.SYS',0
name_cmd    db  'CMD.EXE',0
name_c16    db  'COMMAND.COM',0
cp_optional db  0
msg_skipped db  '    (not there - skipped)',13,10,0
tgt_path    db  'A:\'
            db  16 dup(0)
pb_path     db  'A:\PMBOOT.SYS',0           ; sy_pmboot's file
pb_temp     db  'A:\PMBOOT.000',0           ; ...and the ones it keeps
pb_name     db  'PMBOOT  SYS'               ; ...as the root has it
src_dir     db  100 dup(0)              ; the directory SYS16 came from
src_path    db  100 dup(0)              ; that, then the name, rebuilt
                                        ; for every file

msg_banner  db  'SYS16 - PM-DOS system transfer',13,10,0
msg_target  db  'Target '
mt_drv      db  'A: is ',0
msg_fat12   db  'FAT12',13,10,0
msg_fat16   db  'FAT16',13,10,0
msg_fat32   db  'FAT32',13,10,0
msg_boot    db  '  boot sector',13,10,0
msg_file    db  '  ',0
msg_crlf    db  13,10,0
msg_done    db  'System transferred',13,10,0
msg_usage   db  'Makes a PM-DOS boot disk from ordinary DOS.',13,10,13,10
            db  '  SYS16 d:',13,10,13,10
            db  '  d:   the drive to make bootable - any letter, not just '
            db  'A: to D:',13,10,13,10
            db  'PMIO.SYS, PMDOS.SYS, RMDOS.SYS, CMD.EXE and COMMAND.COM are '
            db  'taken from',13,10
            db  'the directory SYS16.COM was run from.  The boot code is built'
            db  13,10
            db  'INTO this program, so it is only as current as the build that '
            db  'produced it.',13,10
            db  'The target keeps its own BPB and its own FATs: format it first.'
            db  13,10,13,10
            db  'Run it from real DOS.  Writing sector 0 from inside Windows '
            db  'needs a',13,10
            db  'volume lock this program does not take, and Windows will '
            db  'refuse it.',13,10,0
msg_baddrv  db  'Invalid drive specification',13,10,0
msg_badbpb  db  'Not a disk this can write to - format it first',13,10,0
msg_noroom  db  'No room for system on destination disk',13,10,0
msg_disagree db 'This DOS does not read the disk the way its own BPB '
            db  'describes it,',13,10
            db  'and would write the system files where PM-DOS could '
            db  'not find them.',13,10,0
msg_ioerr   db  'Disk error writing the system areas',13,10,0
msg_source  db  'System files taken from ',0
msg_curdir  db  'the current directory',0
msg_nosrc   db  'Cannot find ',0
msg_crfail  db  'Cannot create on the target: ',0
msg_wrfail  db  'Cannot write ',0
msg_rdfail  db  'Cannot read ',0
msg_self    db  'Source and target are the same file: ',0
msg_full    db  'Disk full writing ',0
msg_errcode db  ' - DOS error ',0
msg_lastpath db '  source tried: ',0
msg_tgtpath db  '  target tried: ',0

;=====================================================================
; The boot code, generated from the linked binaries by BIN2INC.  Stage
; 2 is padded out to the whole reserved area it will be written into:
; the loader is under a sector and a half of real code, but it is
; copied a sector at a time and the rest of the sectors have to be
; something.  Zeros is what MKDISK leaves there.
;=====================================================================
        INCLUDE BOOTIMG.INC
            db  S2_BYTES - img_s2_len dup(0)

img_end:                                ; scratch begins here

_SYS16  ENDS
        END
