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
        xor     dx,dx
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
        call    sy_space
        jc      sy_noroom

;--- stage 2, before the boot sector that finds it -------------------
        cmp     byte ptr [boot_kind],12
        je      sy_boot
        cmp     byte ptr [s2_file],0
        jne     sy_s2file
        mov     dx,word ptr [s2_lba]    ; S2_START16 or S2_START32
        mov     bx,OFFSET img_s2        ; written straight out of our
        mov     cx,S2_SECTORS           ; own data, padding and all
        call    ab_write
        jc      sy_ioerr
        jmp     short sy_s2done
sy_s2file:
        call    sy_pmboot               ; -> s2_lba
        jc      sy_noroom
sy_s2done:
        mov     di,[work_sec]           ; where stage 1 finds it
        mov     eax,[s2_lba]
        mov     [di+S2_FIELD],eax

;--- the boot sector, and on FAT32 its backup ------------------------
sy_boot:
        mov     bx,[work_sec]
        xor     dx,dx
        mov     cx,1
        call    ab_write
        jc      sy_ioerr

        cmp     byte ptr [boot_kind],32 ; FAT32 keeps a backup copy,
        jne     sy_files                ; where its BPB says, if that is
        mov     si,[tgt_sec]            ; in the reserved sectors
        mov     dx,[si+32h]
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
;             or eight tries gave no run of clusters long enough.  FAT12
;             and FAT16 only.  Registers kept.
;
; SYS.COM's sy_pmboot (CMD\SYS\SYS.ASM), step for step, in 16 bits: the
; file written and DOS's buffers put on the disk (0Dh), its first
; cluster read out of the root and its chain out of the first FAT.
; Clusters that are not one run are kept by renaming the file
; PMBOOT.00n, so that the next try is given others, and those files are
; deleted at the end.  The deletes are 41h's: the 21h/F1h AL=19h SYS.COM
; asks first is PM-DOS's own.
;=====================================================================
sy_pmboot:
        pushad
        mov     si,OFFSET msg_file      ; "  PMBOOT.SYS", as the files say
        call    sy_puts                 ; theirs
        mov     si,OFFSET pb_path + 3
        call    sy_puts
        mov     si,OFFSET msg_crlf
        call    sy_puts
        mov     si,[tgt_sec]            ; the layout, from the target's BPB
        movzx   ecx,byte ptr [si+0Dh]   ; (sy_fattype has checked it)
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
        cmp     eax,10000h              ; every sector read below is in
        jae     pb_fail                 ; front of it: ab_read's 16 bits
        movzx   ebx,word ptr [si+13h]   ; the volume's sectors
        or      ebx,ebx
        jnz     pb_tot
        mov     ebx,[si+20h]
pb_tot:
        sub     ebx,eax
        jbe     pb_fail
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
        mov     byte ptr [pb_temps],0
        mov     byte ptr [pb_tries],8

pb_try:
        mov     dx,OFFSET pb_path       ; one from before goes first
        xor     cx,cx
        mov     ax,4301h
        int     21h
        mov     dx,OFFSET pb_path       ; (not there is no error)
        mov     ah,41h
        int     21h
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
        cmp     eax,2
        jb      pb_fail1
        mov     edx,eax
        sub     edx,2
        cmp     edx,[pb_clus]
        jae     pb_fail1
        mov     ecx,[pb_clus]
        sub     ecx,edx                 ; clusters from there to the end
        cmp     [pb_need],ecx
        ja      pb_fail1
        mov     [pb_start],eax
        mov     ecx,[pb_need]           ; in one piece?
pb_chain:
        dec     ecx
        jz      pb_whole
        mov     edx,eax
        call    pb_next                 ; -> EAX = the next cluster
        jc      pb_fail1
        inc     edx
        cmp     eax,edx
        je      pb_chain

        ; NOT IN ONE PIECE: those clusters kept under another name, so
        ; that the next try is given others
        dec     byte ptr [pb_tries]
        jz      pb_fail1
        mov     al,[pb_temps]
        call    pb_tempname
        mov     dx,OFFSET pb_path
        mov     di,OFFSET pb_temp
        mov     ah,56h
        int     21h
        jc      pb_fail1                ; a PMBOOT.00n of somebody else's
        inc     byte ptr [pb_temps]     ; is not ours to delete at the end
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
        je      pb_ret
        dec     byte ptr [pb_temps]
        mov     al,[pb_temps]
        call    pb_tempname
        mov     dx,OFFSET pb_temp
        mov     ah,41h
        int     21h
        jmp     short pb_tmplp
pb_ret:
        popf
        popad
        ret

;--- pb_tempname - AL = 0 to 7 -> pb_temp = X:\PMBOOT.00n
pb_tempname:
        add     al,'0'
        mov     [pb_temp+12],al
        ret

;--- pb_first - EAX = the first cluster of PMBOOT.SYS, from the root
;--- read sector by sector.  CF if the root has no such file.  The other
;--- registers kept, but for what ab_read takes.
pb_first:
        push    si
        push    di
        mov     eax,[pb_rootlba]
        mov     [pb_lba],eax
pf_sec:
        mov     eax,[pb_lba]
        cmp     eax,[pb_datalba]
        jae     pf_no
        mov     dx,ax
        mov     bx,[copy_buf]
        mov     cx,1
        call    ab_read
        jc      pf_no
        mov     bx,[copy_buf]
        mov     cx,16                   ; entries in the sector
pf_ent:
        cmp     byte ptr [bx],0         ; the end of the directory
        je      pf_no
        test    byte ptr [bx+0Bh],ATTR_VOLUME
        jnz     pf_next                 ; a label, or a long name's part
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
; ab_read / ab_write - DX = first logical sector, CX = sectors,
;                      BX -> buffer, [tgt_log] = drive.  CF on error.
;
; INT 25h and 26h come in two shapes.  The original addresses sectors
; with a 16-bit DX and cannot speak to a volume of more than 65535 of
; them; DOS 4.0 added a packet whose sector number is 32 bits wide.
; Which one a given DOS will accept for a given volume is not worth
; predicting, so the first call tries the old form and, if it is
; refused, switches to the packet and stays there.  Every sector this
; program touches is in front of the data area - the reserved sectors,
; and for PMBOOT.SYS the first FAT and the root - so the choice is about
; what DOS will allow, never about what it can reach.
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
        mov     [ab_lba],dx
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

        mov     al,[tgt_log]            ; the original form
        mov     bx,[ab_buf]
        mov     cx,[ab_cnt]
        mov     dx,[ab_lba]
        cmp     byte ptr [ab_wr],0
        je      ab_c25
        int     26h
        jmp     short ab_done
ab_c25:
        int     25h
        jmp     short ab_done

ab_packet:
        mov     ax,[ab_lba]             ; the DOS 4.0 packet
        mov     word ptr [ab_pkt],ax
        mov     word ptr [ab_pkt+2],0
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
        mov     ax,[ab_lba]             ; sector -> byte offset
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
; sy_space - CF if the target has not the free clusters the whole
;            system takes.  Called before a byte is written, so that a
;            disk that cannot take all of it is refused as it was.
;
; EVERY FILE sy_copy will copy, in whole clusters of the target, and
; PMBOOT.SYS when [s2_file] says it is made, less what the target's own
; copy of each gives back when it is replaced.  The files go across
; one at a time and an old copy is only freed when its file's turn
; comes, so what has to be free is the most the running count ever
; reaches, not the sum at the end.  A source file that is not there
; counts nothing: an optional one is skipped by sy_copy as well, and a
; missing PMIO.SYS fails there with its own message.
;
; 36h's free count is 16 bits.  A volume with more free clusters than
; that answers 65535, which is still more than the system takes.
; sy_agree has already checked that 36h counts in the BPB's clusters.
;=====================================================================
sy_space:
        pushad
        mov     si,[tgt_sec]
        movzx   eax,byte ptr [si+0Dh]
        shl     eax,9
        mov     [rm_bpc],eax            ; bytes a cluster
        xor     eax,eax
        mov     [rm_run],eax            ; clusters taken so far
        mov     [rm_peak],eax           ; ...and the most at any point
        cmp     byte ptr [s2_file],0
        je      rs_files
        mov     eax,S2_BYTES            ; PMBOOT.SYS first; an old one is
        mov     dx,OFFSET pb_path       ; deleted before it is written
        call    rm_add
rs_files:
        mov     bx,OFFSET rm_list
rs_next:
        mov     si,[bx]
        or      si,si
        jz      rs_free
        push    bx
        mov     [cp_name],si
        call    sy_opensrc              ; -> AX = handle
        jc      rs_skip                 ; not there: nothing to count
        mov     bx,ax
        call    rm_hsize                ; -> EAX = its bytes, closed
        mov     si,[cp_name]
        mov     di,OFFSET tgt_path + 3
        call    sy_strcpy
        mov     dx,OFFSET tgt_path
        call    rm_add
rs_skip:
        pop     bx
        add     bx,2
        jmp     short rs_next
rs_free:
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
;          target: the running count and its peak brought up to date
rm_add:
        call    rm_clus
        push    eax                     ; the new copy's clusters
        mov     ax,3D00h                ; less the old copy's, if there
        int     21h                     ; is one
        mov     ecx,0
        jc      ra_new
        mov     bx,ax
        call    rm_hsize
        call    rm_clus
        mov     ecx,eax
ra_new:
        pop     eax
        sub     eax,ecx                 ; below 0 when the old was bigger
        add     eax,[rm_run]
        mov     [rm_run],eax
        cmp     eax,[rm_peak]
        jle     ra_out
        mov     [rm_peak],eax
ra_out:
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
        jc      sc_iofail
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
ab_lba      dw  0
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
            dw  OFFSET name_dos         ; its order
            dw  OFFSET name_rm
            dw  OFFSET name_cmd
            dw  OFFSET name_c16
            dw  0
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
