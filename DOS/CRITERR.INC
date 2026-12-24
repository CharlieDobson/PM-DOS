;=====================================================================
; CRITERR.INC - INT 24h, critical errors, and the sector I/O that
;               raises them
;
; Every sector the filesystem moves goes through disk_read or
; disk_write, and a failure there is no longer just CF on the way back
; up: the kernel builds the classic INT 24h register set, calls the
; vector, and does what the answer says - transfer again, pretend it
; worked, fail the DOS call that asked for it, or end the program.
; Before this a dead floppy came back as "File not found", which is
; a true statement about a disk nobody could read and a useless one.
;
; The register set is described in PMDOS.INC, next to the CE_* and
; CERR_* equates the kernel and the handler both use.
;
; A handler may call INT 21h - COMMAND's writes the message and reads
; the key that way - but it must keep off the DISK, because what
; disk_read remembers about the transfer it is retrying is a handful
; of variables and not a stack.  Real DOS drew the same line and drew
; it tighter (nothing above function 0Ch).
;
; INT 25h and 26h are deliberately NOT routed through here.  Absolute
; disk I/O has always reported its own errors to its caller - SYS and
; FORMAT would rather hear "that sector would not write" than have
; the shell ask the user about it - and DOS never raised a critical
; error out of them either.
;
; Included by DOSMAIN.ASM, after FAT.INC.
;=====================================================================

;=====================================================================
; disk_read / disk_write - the filesystem's only route to a sector.
;
;   AL = BIOS drive   EBX = LBA   CX = sector count   EDI = buffer
;
; CF set means the transfer did not happen AND the handler was content
; to let the call fail.  All registers are preserved: the callers all
; sit inside a pushad, and a retry needs the four inputs back anyway.
;=====================================================================
; A MOUNTED CD NEVER COMES DOWN HERE, and the guard is at the top
; rather than at each caller because the consequence of getting it
; wrong is not an error but a WRONG DEVICE: fat_drive on an ISO volume
; holds an ATAPI unit number, and unit 0 is indistinguishable from BIOS
; drive 0 by the time it reaches the block layer.  It goes to the
; floppy, which is usually empty, and raises a critical error about a
; drive the user never mentioned.  Failing quietly here turns a whole
; class of "this path forgot which filesystem it was on" into a
; refused call instead of a prompt about drive A.
disk_read:
        cmp     byte ptr [vol_fs],FS_ISO
        je      dio_nocd
        push    eax
        mov     eax,IOS_RDBLK
        mov     byte ptr [dio_wr],0
        jmp     short disk_io
disk_write:
        inc     dword ptr [rcy_wgen]    ; delete protection's clock: what it
                                        ; knows of UNDELETE.DAT stands only
                                        ; while nothing writes (RECYCLE.INC)
        cmp     byte ptr [vol_fs],FS_ISO
        je      dio_nocd
        cmp     byte ptr [vol_vf],0     ; THE FIRST WRITE TURNS THE VOLUME'S
        je      disk_wrsure             ; CLEAN-SHUTDOWN BIT OFF, ahead of
        call    vfl_touch               ; itself (VOLFLAG.INC).  Before the
                                        ; dio_ statics are set, because it
                                        ; does I/O of its own

; disk_wrsure - disk_write for a caller that already knows the drive
;               number in AL is a block drive and not an ATAPI unit.
;
; The guard above is a statement about the volume the FILESYSTEM is
; standing on, which is the right question for everything that comes
; down through fat_*, and the wrong one for the disk cache: a commit
; can perfectly well happen while the current drive is the CD-ROM, and
; dirty blocks on the hard disk must not stop being written because of
; where the user last typed a CD command.  See cache_wbloud.
disk_wrsure:
        push    eax
        mov     eax,IOS_WRBLK
        mov     byte ptr [dio_wr],CE_WRITE
disk_io:
        mov     [dio_svc],eax
        pop     eax
        push    ebx
        push    ecx
        push    edx
        push    edi
        mov     [dio_drv],al
        mov     [dio_lba],ebx
        mov     [dio_cnt],cx
        mov     [dio_buf],edi

dio_try:
        mov     al,[dio_drv]            ; the driver is free to clobber
        mov     ebx,[dio_lba]           ; every one of these, and a
        mov     cx,[dio_cnt]            ; retry has to start clean
        mov     edi,[dio_buf]
        mov     edx,[dio_svc]
        call    img_io                  ; ...which is cache_io with a
                                        ; TRANSLATION in front of it for
                                        ; the drives whose sectors live
                                        ; inside a file, and is cache_io
                                        ; itself for every other drive -
                                        ; see IMAGE.INC.  cache_io in turn
                                        ; is dio_raw with a cache in front
                                        ; of it, and is dio_raw exactly
                                        ; when there is not one.
                                        ;
                                        ; THE TRANSLATION IS ABOVE THE
                                        ; CACHE ON PURPOSE: an image's
                                        ; sectors are real sectors on a
                                        ; real disk, so handing the cache
                                        ; the host's numbers makes the
                                        ; image and the file the same
                                        ; blocks, and the two views cannot
                                        ; disagree because there is only
                                        ; one of them
dio_done:
        jc      dio_bad

        ; AND IF VERIFY IS ON, THE WRITE IS NOT OVER YET.  A read-back
        ; that disagrees is a failed write and is reported as one -
        ; same status byte, same critical error, same retry - because
        ; the whole point of the flag is that the caller finds out.
        cmp     byte ptr [dio_wr],0
        je      dio_ok
        cmp     byte ptr [verify_on],0
        je      dio_ok

        ; ESI IS SAVED HERE AND THE ABSENCE OF THIS PUSH COST AN HOUR.
        ; disk_write preserves every register its callers use, and it
        ; preserves ESI by NEVER TOUCHING IT - there is no push for it
        ; below, because until this release nothing in here needed a
        ; fifth register.  Handing the buffer to dio_verify in ESI is
        ; four instructions that read like argument setup and are
        ; really a promise being broken: fat_flush walks the FAT copies
        ; with ESI as its counter, so a verified write turned its
        ; two-copy loop into one that never stopped and wrote the FAT
        ; across the whole disk.  POP does not touch the flags, so the
        ; answer still arrives in CF.
        push    esi
        mov     al,[dio_drv]
        mov     ebx,[dio_lba]
        movzx   ecx,word ptr [dio_cnt]
        mov     esi,[dio_buf]
        call    dio_verify
        pop     esi
        jnc     dio_ok
        mov     ah,10h                  ; "CRC error", which is what a
                                        ; sector that reads back different
                                        ; is, whatever made it one
dio_bad:
IFDEF HANG_E9
        push    eax
        mov     al,'X'
        out     0E9h,al
        mov     al,[dio_drv]
        call    uhx_hex8
        mov     al,ah
        call    uhx_hex8
        mov     al,' '
        out     0E9h,al
        mov     al,byte ptr [dio_lba+3]
        call    uhx_hex8
        mov     al,byte ptr [dio_lba+2]
        call    uhx_hex8
        mov     al,byte ptr [dio_lba+1]
        call    uhx_hex8
        mov     al,byte ptr [dio_lba]
        call    uhx_hex8
        mov     al,' '
        out     0E9h,al
        mov     al,byte ptr [dio_cnt+1]
        call    uhx_hex8
        mov     al,byte ptr [dio_cnt]
        call    uhx_hex8
        mov     al,' '
        out     0E9h,al
        mov     al,[dio_wr]
        call    uhx_hex8
        mov     al,13
        out     0E9h,al
        mov     al,10
        out     0E9h,al
        pop     eax
ENDIF
        call    crit_disk               ; -> AL = the answer
        cmp     al,CERR_RETRY
        je      dio_try
        cmp     al,CERR_IGNORE          ; "it worked" - and the buffer
        je      dio_ok                  ; holds whatever it holds
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret
dio_ok:
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret

; AFTER A RET, NOT BEFORE dio_done, and the difference was a boot loop
; of stack faults.  This label was first put between "call dio_raw" and
; dio_done, where nothing jumps to it and everything FALLS INTO it: the
; transfer returned straight into "stc / ret" with five registers still
; pushed.  A label is not a barrier, and the only safe place to add one
; is somewhere control cannot arrive by walking forwards.
dio_nocd:
        stc                             ; see the note above disk_read
        ret

;=====================================================================
; dio_raw - one sector transfer, to whichever kind of drive AL names.
;
;   AL = BIOS drive   EBX = LBA   CX = count   EDI = buffer
;   EDX = IOS_RDBLK or IOS_WRBLK
;
; A LOADED BLOCK DRIVER IS A DRIVE HERE TOO, and this is the only
; place that has to know it.  Units get pseudo BIOS drive numbers from
; DL_UNIT_BASE up - a range no BIOS uses - so the number flows through
; fat_mount and bios2log and the volume table untouched, and one
; comparison sends the transfer to a request packet instead of to the
; block layer.
;
; IT IS A ROUTINE RATHER THAN FOUR LINES INSIDE dio_try because three
; callers need it now and only one of them knew: disk_read and
; disk_write, VERIFY's read-back, and INT 25h/26h - and the third was
; missing it.  Absolute disk I/O on a driver's drive went to the block
; layer with a drive number no BIOS has ever heard of and failed, and
; nothing noticed because nothing has called 25h or 26h since v0.17.
;=====================================================================
; ...AND A MOUNTED IMAGE FILE IS A DRIVE HERE TOO, for the same
; reason and by the same trick, with one difference worth stating:
; the image branch is HERE rather than only in dio_try because the
; callers that come straight to dio_raw are the ones that asked to go
; round the cache - VERIFY's read-back, which learns nothing from
; being shown the cached copy of the sector it just wrote, and INT
; 25h/26h.  Both of those must still reach the right sectors.
;
; It cannot recurse: img_raw translates to the HOST's drive number and
; calls back in with it, and a host is never itself an image (see
; img_mount, which refuses to stack them - the working variables in
; IMAGE.INC are single, not a stack).
dio_raw:
        cmp     al,DL_UNIT_BASE
        jb      dir_notdl
        jmp     dl_blkio                ; its CF and AH are the answer
dir_notdl:
        cmp     al,IMG_UNIT_BASE
        jb      dir_hw
        cmp     al,IMG_UNIT_TOP
        jae     dir_hw
        jmp     img_raw
dir_hw:
        jmp     dword ptr ds:[edx]

;=====================================================================
; dio_verify - a write came back clean.  Read it again and compare.
;
;   AL = BIOS drive   EBX = LBA   ECX = sector count   ESI = the data
;
;              CF set if any sector differs, or will not read at all.
;              Every register is preserved; the answer is the flag.
;
; THIS IS THE OTHER HALF OF 2Eh, and where it belongs.  The flag has
; been remembered honestly since v0.31 and acted on by nobody, which
; is the difference between "writes are not verified" and "VERIFY is
; broken" - a program that turns it on and copies a file has been
; asking a question nothing answered.
;
; ONE SECTOR AT A TIME, THROUGH A BUFFER OF ITS OWN.  The caller's
; buffer cannot be scratch - it is the data being checked - and the
; transfer may be a whole cluster, which is larger than anything the
; kernel would spend statically on a feature that is off by default.
; So a verified write costs one extra transfer per sector, and that
; is exactly the price the roadmap said it would be: it is why the
; flag exists at all instead of the behaviour being permanent.
;
; A read that FAILS counts as a mismatch rather than reporting its own
; status, because the answer the caller needs is about the write.  The
; sector cannot be shown to hold what it was given, and that is one
; fact however the reading went.
;=====================================================================
dio_verify:
        pushad
        mov     [dv_drv],al
        mov     [dv_left],ecx
dv_sec:
        cmp     dword ptr [dv_left],0
        je      dv_same
        mov     al,[dv_drv]
        mov     cx,1
        mov     edi,OFFSET vfy_buf
        mov     edx,IOS_RDBLK
        call    dio_raw
        jc      dv_diff
        mov     edi,OFFSET vfy_buf      ; the driver may have moved it
        mov     ecx,512 / 4
        repe    cmpsd                   ; ESI walks the caller's copy and
        jne     dv_diff                 ; is left on the next sector
        inc     ebx
        dec     dword ptr [dv_left]
        jmp     short dv_sec
dv_same:
        popad
        clc
        ret
dv_diff:
IFDEF VFY_DEBUG
        push    esi
        mov     esi,OFFSET msgVfy
        call    dword ptr ds:[IOS_CONSTR]
        pop     esi
        mov     eax,ebx                 ; the sector that disagreed
        call    vdm_hex32
        mov     al,' '
        call    dword ptr ds:[IOS_CONOUT]
        mov     eax,[dv_left]
        call    vdm_hex32
        mov     al,' '
        call    dword ptr ds:[IOS_CONOUT]
        movzx   eax,byte ptr [esi-4]    ; what was sent...
        call    vdm_hex32
        mov     al,'/'
        call    dword ptr ds:[IOS_CONOUT]
        movzx   eax,byte ptr [edi-4]    ; ...and what came back
        call    vdm_hex32
        mov     al,']'
        call    dword ptr ds:[IOS_CONOUT]
ENDIF
        popad
        stc
        ret

;=====================================================================
; crit_media - the volume on BIOS drive AL read perfectly well and is
;              still not a filesystem.  DOS called that a critical
;              error too ("Invalid media type reading drive A") and it
;              is the honest answer for an unformatted disk, which
;              until now looked exactly like an empty one.
;
;              Returns AL = the handler's answer; the mount fails
;              either way, so only retry is acted on.
;=====================================================================
crit_media:
        mov     [dio_drv],al
        mov     byte ptr [dio_wr],0
        mov     dword ptr [dio_lba],0
        push    edi
        mov     edi,CERR_MEDIA
        mov     ah,CE_FAIL_OK OR CE_RETRY_OK
        call    bios2log
        call    crit_raise
        pop     edi
        ret

;=====================================================================
; crit_disk - a sector transfer failed.  AH = the driver's status
;             byte; the dio_* variables say which transfer it was.
;             Returns AL = the answer, one of CERR_IGNORE, CERR_RETRY
;             or CERR_FAIL (abort never comes back).
;=====================================================================
crit_disk:
        ; A READ THE CALLER WANTS NO QUESTION ABOUT (crit_mute): 6900h,
        ; which 6.22 answers through the driver's generic IOCTL, and a
        ; diskette that does not read fails there with nothing asked
        ; (measured, KC61.TXT round 6).  A write is asked about always:
        ; a cache block of another disk may be the one going out.
        cmp     byte ptr [crit_mute],0
        je      cd_hard
        cmp     byte ptr [dio_wr],0
        jne     cd_hard
        mov     byte ptr [crit_mute],2
        mov     al,CERR_FAIL
        ret
cd_hard:
        ; A hard disk that will not answer INT 13h/08h is not a drive
        ; that is not ready - it is not a drive, and the caller should
        ; go on failing with "invalid drive" as it always has.  A
        ; FLOPPY unit is the opposite case: A: and B: exist on a PC
        ; whether or not anything is in them, and "Not ready reading
        ; drive A" with a chance to put a disk in and press R is the
        ; oldest reason INT 24h exists.
        cmp     ah,0FFh
        jne     cd_raise
        cmp     byte ptr [dio_drv],80h
        jb      cd_raise
        mov     al,CERR_FAIL
        ret

cd_raise:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi

        movzx   edi,ah
        call    crit_map                ; status byte -> EDI = DOS code

        call    crit_area               ; -> AH = the area bits
        or      ah,CE_FAIL_OK OR CE_RETRY_OK
        or      ah,[dio_wr]
        ; A DISKETTE GONE AT A WRITE'S MEDIA CHECK IS "WRITING": the
        ; check (flp_chkmedia) reads, and asks before the write is
        ; tried, but the call that met it writes, and MS-DOS 6.22 asks
        ; about that write (AH 3Fh; measured, K61.TXT 6).  It said
        ; "reading" until 2026-12-23 (AFTER-REVIEW item 61 N6).
        cmp     byte ptr [crit_gonevol],0
        je      cd_wrsel
        or      ah,[crit_wrsel]
cd_wrsel:

        mov     al,[dio_drv]
        call    bios2log                ; the handler speaks A: = 0
        cmp     byte ptr [dio_wr],0     ; a write: an Abort lets go of what
        je      cd_ask                  ; it carried too (cr_abort)
        mov     [crit_dwr],edi
cd_ask:
        call    crit_raise
        mov     dword ptr [crit_dwr],-1

        ; A WRITE ANSWERED FAIL: what it carried is let go (crit_wrfail).
        cmp     al,CERR_FAIL
        jne     cd_asked
        cmp     byte ptr [dio_wr],0
        je      cd_asked
        call    crit_wrfail
cd_asked:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; crit_wrfail - a disk write was answered Fail, or Abort (cd_raise,
;               cr_abort).  EDI = the code the handler was shown; the
;               dio_* variables say which write it was.  Registers kept.
;
; WHAT THE WRITE CARRIED NEVER REACHED THE DISK, AND NOTHING GOES ON
; SAYING IT DID.  MS-DOS lets go of a buffer before writing it (DOS4SRC
; dos\buf.asm, BufWrite: "Free, in case write barfs"), so a buffer whose
; write failed is read from the disk again at its next use; and an
; error in the FAT makes the free count unknown (HardErr).  Measured on
; MS-DOS 6.22 (KERN4.TXT, K4): after a rename, delete, create, MD, RD,
; attribute or close refused on a write-protected diskette, 4Eh, 3Dh,
; 36h and FCB 11h answer as if the call had never been made, and none
; of it is written later, when the tab is moved and a file is made.
; This kernel kept the directory sector, the file cluster, the FAT and
; its count as the call had left them: the next search found the new
; name, 36h was a cluster short, and once the tab moved the next write
; to the disk wrote all of it.
;
; A MEDIUM THAT TAKES NO WRITE - write-protected, or not ready - takes
; nothing that is owed to it either.  What the loaded volume holds
; unwritten goes now (vol_letgo); the rest of the disk's, and whatever
; the refused call goes on to change, at the next INT 21h or commit
; (crit_letgo).  A disk that refused one sector and may take the rest
; loses what that write carried and no more: the directory sector or
; the file cluster, or with a FAT sector the FAT and its count.  The
; other changes owed are written, as MS-DOS writes its other buffers.
;---------------------------------------------------------------------
crit_wrfail:
        pushad
        mov     al,[dio_drv]
        cmp     edi,CERR_WRPROT
        je      cwf_unit
        cmp     edi,CERR_NOTREADY
        jne     cwf_one
cwf_unit:
        inc     al
        mov     [crit_dropwr],al        ; the BIOS unit, plus 1
        dec     al
        cmp     byte ptr [fat_ok],0
        je      cwf_out
        cmp     al,[fat_drive]
        jne     cwf_out
        call    vol_letgo
        jmp     short cwf_out
cwf_one:
        cmp     byte ptr [fat_ok],0
        je      cwf_out
        cmp     al,[fat_drive]
        jne     cwf_out
        call    crit_area
        cmp     ah,CE_AREA_FAT
        jne     cwf_buf
        call    vol_letgo               ; the FAT's sector: the FAT goes
        jmp     short cwf_out
cwf_buf:
        mov     ebx,[sec_lba]           ; the directory sector, if the
        sub     ebx,[dio_lba]           ; write was it
        movzx   ecx,word ptr [dio_cnt]
        cmp     ebx,ecx
        jae     cwf_clus
        mov     dword ptr [sec_lba],-1
cwf_clus:
        mov     dword ptr [clusbuf_clus],-1     ; the file's cluster: read
        mov     dword ptr [dc_curord],-1        ; again, as is the walk
cwf_out:
        popad
        ret

;---------------------------------------------------------------------
; crit_map - EDI = the driver's status byte -> EDI = the code the
;            handler is shown.  Status bytes are INT 13h's, which the
;            IDE path speaks too: BLOCK.INC hands back 0Ch for an ATA
;            failure - which is "general failure" on both sides of the
;            table, a coincidence worth keeping - and FFh for a unit
;            that is not there.
;---------------------------------------------------------------------
crit_map:
        push    eax
        push    ecx
        push    esi
        mov     eax,edi
        mov     esi,OFFSET crit_tbl
        mov     ecx,CRIT_TBL_LEN
cm_lp:
        cmp     al,[esi]
        je      cm_hit
        add     esi,2
        loop    cm_lp
        mov     edi,CERR_GENERAL        ; nothing recognised it
        jmp     short cm_out
cm_hit:
        movzx   edi,byte ptr [esi+1]
cm_out:
        pop     esi
        pop     ecx
        pop     eax
        ret

crit_tbl:
        db      03h, CERR_WRPROT        ; write protected
        db      80h, CERR_NOTREADY      ; timeout - nothing answered
        db      0FFh,CERR_NOTREADY      ; no such unit (a floppy: empty)
        db      31h, CERR_NOTREADY      ; no media in the drive
        db      06h, CERR_NOTREADY      ; media changed
        db      10h, CERR_DATA          ; CRC error
        db      40h, CERR_SEEK          ; seek failed
        db      02h, CERR_SECTOR        ; address mark missing
        db      04h, CERR_SECTOR        ; sector not found
        db      01h, CERR_CMD           ; the controller refused it
CRIT_TBL_LEN    EQU     10

IF ($ - crit_tbl) - CRIT_TBL_LEN * 2
.ERR    ; CRIT_TBL_LEN no longer matches the table - update the EQU
ENDIF

;---------------------------------------------------------------------
; crit_area - AH = the area bits for the transfer in dio_lba.
;
; A failure during the mount, before the BPB is known, is reported as
; the FAT area, as MS-DOS reports its media check: AH = 1Ah for an
; empty drive, measured on MS-DOS 6.22 (KERN4.TXT, K4 N).  It was the
; DOS area here (18h) until 2026-12-12, for the boot sector the mount
; reads.  On FAT32 the root is a cluster chain in the data area and
; gets reported as data, which is what it is; the directory area means
; the FIXED root, and only FAT12 and FAT16 have one.
;---------------------------------------------------------------------
crit_area:
        push    ebx
        mov     ah,CE_AREA_FAT
        cmp     byte ptr [fat_ok],0
        je      ca_out
        xor     ah,ah
        mov     bl,[dio_drv]            ; the layout in vol_state is
        cmp     bl,[fat_drive]          ; the LOADED volume's only
        jne     ca_out
        mov     ebx,[dio_lba]
        cmp     ebx,[fat_datalba]
        jb      ca_notdata
        mov     ah,CE_AREA_DATA
        jmp     short ca_out
ca_notdata:
        cmp     ebx,[fat_rootlba]
        jb      ca_notdir
        mov     ah,CE_AREA_DIR
        jmp     short ca_out
ca_notdir:
        cmp     ebx,[fat_fatlba]
        jb      ca_out
        mov     ah,CE_AREA_FAT
ca_out:
        pop     ebx
        ret

;=====================================================================
; crit_dev - A CHARACTER DEVICE DRIVER SAID NO.  AL = the low byte of
;            the status word it put in the request packet, AH =
;            CE_WRITE for a write and 0 for a read, ESI = the flat
;            address of its device header, EBX = the same header as a
;            real-mode far pointer.  Returns AL = the handler's answer.
;
; TWO POINTERS TO ONE HEADER because there are two kinds of handler
; and they cannot hold the same thing.  A native one is shown the flat
; address; a DOS box's is shown BP:SI, which has to be a segment and
; an offset.  A loaded driver lives below 1MB, which is where drivers
; live, and so do the PRN and AUX headers in the low DOS data.
;
; NO TRANSLATION TABLE, unlike crit_disk.  A block driver's status
; byte is INT 13h's and has to be mapped; a character driver's IS a
; DOS error code, because the request packet was designed to carry one
; - the numbering in the packet and the numbering INT 24h publishes
; are the same numbering, and have been since DOS 2.0.
;
; ALL FOUR ANSWERS, as MS-DOS 6.22 offers them for a character device
; (measured, SVC\src\P24B.ASM, 2026-12-07: AH = BFh for a write - the
; device bit, all three answers, the data area and the write bit) -
; while ^P's echo is off; with it on, Abort and Retry (crit_chrok).
; Until then Fail was not offered here, because dev_out has no error
; return; but 40h has one, and on MS-DOS a Fail ends the write with CF
; set and AX = 5 - fn40 now sees it (crit_nfail moves) and says so.
; The calls with nowhere to say it (02h, 05h, 09h and the rest) lose
; the byte, as Ignore does, and the next byte is asked about afresh.
;=====================================================================
crit_dev:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        movzx   edi,al
        cmp     edi,CERR_MAXCODE
        jbe     cdv_code
        mov     edi,CERR_GENERAL        ; a driver inventing its own
cdv_code:
        and     ah,CE_WRITE
        call    crit_chrok
        call    crit_chr
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; crit_chrok - AH = CE_WRITE for a write, 0 for a read -> AH = INT 24h's
;              AH for a character device: the device bit, the data area,
;              Retry - and Ignore and Fail only while ^P's echo is off.
;              Everything else kept.
;
; THE PRINTER ECHO AS IT IS WHEN THE REQUEST FAILS, as MS-DOS 6.22
; chooses (measured, KERN3\src\K3QC.ASM and K3Q.ASM, 2026-12-09): with
; the echo on, every character device's question - the echo's own, a 40h
; to COM2 or LPT2, a loaded driver's - offers Abort and Retry (AH 97h for
; a write); with it off, all four (BFh).  Ctrl+P typed at the question
; turns the echo over, so the Retry after it is asked about the other
; way: the echo's question goes two, four, two, four answers.  Until
; 2026-12-09 the echo's question was Abort and Retry for its whole retry
; chain, and every other device's all four.  Inside a handler no question
; is asked at all (crit_raise), so MS-DOS's "all four in an INT 24h" has
; nothing to change here.
;---------------------------------------------------------------------
crit_chrok:
        or      ah,CE_CHARDEV OR CE_RETRY_OK OR CE_AREA_DATA
        cmp     byte ptr [prn_echo],0
        jne     cck_out
        or      ah,CE_IGNORE_OK OR CE_FAIL_OK
cck_out:
        ret

;---------------------------------------------------------------------
; crit_chr - the critical error for a character device.  AH = the
;            flags, EDI = the code, ESI and EBX = its header, flat and
;            as a real-mode far pointer.  -> AL = the answer.  EDX used.
;
; The handler is shown the device, whichever kind of handler it is,
; and the block stand-in goes back afterwards (crit_hdrback; an Abort
; puts it back on its way out).  AL is 0: there is no drive, DOS says
; AL is undefined when bit 7 is set, and zero is a better undefined
; than whatever was in the register.
;---------------------------------------------------------------------
crit_chr:
        mov     [crit_hdr],esi
        mov     [crit_rmhdr],ebx
        xor     al,al
        call    crit_raise
crit_hdrback:
        mov     dword ptr [crit_hdr],OFFSET crit_devhdr
        mov     edx,[crit_rmdef]
        mov     [crit_rmhdr],edx
        ret

;=====================================================================
; crit_prn - AL to the printer DH names (0 = LPT1): dev_out's PRN.
; crit_aux - AL to the serial port DH names (0 = COM1): dev_out's AUX.
;            All registers preserved.
;
; A PRINTER OR SERIAL PORT THAT REFUSES THE BYTE IS A CRITICAL ERROR, as
; MS-DOS 6.22 has it (measured, SVC\src\P24B.ASM, with LPT1 and COM1
; pointed where nothing answers): AH = BFh, DI = 0Ah "write fault", the
; header is PRN's or AUX's, and COMMAND says "Write fault error writing
; device PRN" and "Abort, Retry, Ignore, Fail?".  What a program gets:
;
;   Retry   the byte is sent again
;   Ignore  the byte counts as sent; the next one is tried (40h with
;           three bytes asks three times and answers CF clear, AX = 3)
;   Fail    the byte is not sent; 40h stops there with CF set and AX =
;           5 (fn40), and 05h, 04h and the rest go on as if Ignored
;   Abort   the program ends
;
; Until now the byte went nowhere and nothing was asked: a printer that
; was off took each byte's time-out and printed nothing, and the program
; was told all was well.
;
; THE PRINTER IS ASKED FOR ITS STATUS BEFORE EACH BYTE, and the byte is
; sent only if that is not an error, as MS-DOS's PRN does it: a printer
; that is off or out of paper is reported at once instead of after the
; BIOS has waited out a time-out.  Two goes at it before it is an error.
; Out of a status (lpt_err): out of paper alone is 09h, "printer out of
; paper"; an I/O error is 0Ah; "selected" with "out of paper", which is
; what a port with no printer on it answers, is an I/O error too; a
; time-out with neither is 02h, "not ready".  After the byte only a
; time-out is a refusal - the other bits are the printer's business
; once it has taken the byte - and MODE's retrying ended by Break (AH =
; FFh, md_lpt) is 0Ch, "general failure", at once.
;
; THE SERIAL PORT IS ONLY SENT THE BYTE, and a time-out is 0Ah.
;
; ONE CHARACTER ON ITS OWN - ^P's echo (pe_char) and 05h, which pass DL
; = CPN_CHAR - IS TWO REQUESTS, as MS-DOS 6.22's RAWOUT2 makes it (an
; output status, then the write), and each is asked about: a status that
; is an error asks, Retry asks the printer again, Fail sends nothing, and
; Ignore sends the byte anyway; a byte that is then refused asks again,
; and Retry sends that byte again.  Measured (KERN3\src\K3QC.ASM, K3Q.ASM,
; 2026-12-09): one 05h to a printer that is not there, answered Ignore,
; is asked about twice, and answered Fail once.  A WRITE TO PRN (40h; DL
; = DEV_PRN) is one request on MS-DOS - its driver looks at the status
; itself - and one question each time the byte is refused, Retry starting
; from the status again.  Until 2026-12-09 the echo and 05h were the same.
; (CPN_CHAR is in PMDOS.INC.)
;=====================================================================
crit_prn:
        pushad
        movzx   esi,dh                  ; the port, which md_lpt does not keep
        movzx   edi,al                  ; the byte
cpn_stat:
        mov     ebp,2                   ; two goes
cpn_go:
        mov     ah,02h                  ; the status
        mov     edx,esi
        call    md_lpt
        call    lpt_err
        jnc     cpn_send
        dec     ebp
        jnz     cpn_go
        movzx   ecx,al
        mov     eax,GLOL_HPRN
        call    crit_bios               ; the status is an error
        cmp     al,CERR_RETRY
        je      cpn_stat
        cmp     byte ptr [esp+20],DEV_PRN       ; the DL pushed
        je      cpn_out                 ; a write to PRN: the byte is done with
        cmp     al,CERR_IGNORE
        jne     cpn_out                 ; one character, Failed: not sent
cpn_send:
        mov     eax,edi
        mov     ah,00h                  ; the byte
        mov     edx,esi
        call    md_lpt
        mov     ecx,CERR_GENERAL
        cmp     ah,0FFh
        je      cpn_refused             ; MODE's retrying, ended by Break
        call    lpt_err
        jnc     cpn_out
        test    ah,01h
        jz      cpn_out                 ; taken: no time-out
        movzx   ecx,al
cpn_refused:
        mov     eax,GLOL_HPRN
        call    crit_bios
        cmp     al,CERR_RETRY
        jne     cpn_out
        cmp     byte ptr [esp+20],DEV_PRN
        je      cpn_stat                ; a write to PRN: from the status again
        jmp     short cpn_send          ; one character: the byte again
cpn_out:                                ; sent, Ignored or Failed
        popad
        ret

crit_aux:
        pushad
        movzx   esi,dh
        movzx   edi,al
cau_byte:
        mov     eax,edi
        mov     ah,01h                  ; INT 14h AH=01h: send AL
        mov     edx,esi
        call    md_com
        test    ah,80h                  ; timed out
        jz      cau_out
        mov     ecx,CERR_WRFAULT
        mov     eax,GLOL_HAUX
        call    crit_bios
        cmp     al,CERR_RETRY
        je      cau_byte
cau_out:
        popad
        ret

;--- lpt_err - AH = an INT 17h status.  CF and AL = the error code if it
;--- is an error (see crit_prn); AH with "no printer" made an I/O error.
lpt_err:
        mov     al,ah
        and     al,30h
        cmp     al,30h                  ; selected and out of paper at once:
        jne     lpe_bits                ; no printer there
        and     ah,NOT 20h
        or      ah,08h
lpe_bits:
        test    ah,28h                  ; out of paper, I/O error
        jz      lpe_time
        mov     al,CERR_PAPER
        test    ah,20h
        jnz     lpe_err
        mov     al,CERR_WRFAULT
lpe_err:
        stc
        ret
lpe_time:
        mov     al,CERR_NOTREADY
        test    ah,01h                  ; timed out
        jnz     lpe_err
        clc
        ret

;--- crit_bios - the critical error for PRN or AUX, a write: ECX = the
;--- code, EAX = the header's offset in the low DOS data (GLOL_HPRN,
;--- GLOL_HAUX; GLOL_HCLOCK for crit_clock, with ESI = 0).  -> AL = the
;--- answer.  Everything else preserved: a Retry
;--- starts again from the port and the byte in ESI and EDI.  The answers
;--- offered are crit_chrok's.
;---
;--- LPT2, LPT3 AND COM2-COM4 ARE NAMED, as MS-DOS's own headers name
;--- them ("Write fault error writing device LPT2"): the low DOS data has
;--- PRN's and AUX's alone, so their header is copied to crit_init's
;--- second one, below 1MB, and given the port's name.  Until 2026-12-08
;--- a refusal on LPT2 showed PRN.  ESI = the port (0 = LPT1 or COM1).
crit_bios:
        push    ebx
        push    edx
        push    esi
        push    edi
        push    eax
        mov     ah,CE_WRITE
        call    crit_chrok              ; AH = the flags
        mov     dl,ah
        pop     eax
        push    edx                             ; DL = the flags
        mov     edx,esi                         ; the port
        lea     esi,[eax+DOSDATA]
        lea     ebx,[eax+DOSDATA_SEG*65536]
        or      edx,edx
        jz      cbi_hdr                         ; PRN or AUX itself
        mov     edi,[crit_chrflat]
        or      edi,edi
        jz      cbi_hdr                         ; no copy: PRN's or AUX's
        push    ecx
        push    edi
        mov     ecx,DEVH_LEN
        cld
        rep     movsb
        pop     edi
        pop     ecx
        mov     dword ptr [edi+DEVH_NAME+4],'    '
        cmp     eax,GLOL_HPRN
        mov     dword ptr [edi+DEVH_NAME],'1TPL'        ; "LPT1" (MOVs keep
        je      cbi_num                                 ; the flags)
        mov     dword ptr [edi+DEVH_NAME],'1MOC'        ; "COM1"
cbi_num:
        add     byte ptr [edi+DEVH_NAME+3],dl           ; the port's digit
        mov     esi,edi
        mov     ebx,[crit_rmchr]
cbi_hdr:
        mov     edi,ecx
        pop     eax                             ; AL = the flags
        mov     ah,al
        call    crit_chr
        pop     edi
        pop     esi
        pop     edx
        pop     ebx
        ret

;---------------------------------------------------------------------
; crit_clock - the critical error 4407h on CLOCK$ is (INT21.INC,
;              f44_clkout): "unknown command" writing the device, the
;              answers crit_chrok offers, and CLOCK$'s header shown, as
;              MS-DOS 6.22's driver is shown ("Invalid device request
;              writing device CLOCK$", measured, DEV47.TXT 2.4) - the
;              header in the chain, GLOL_HCLOCK (VDM.INC), as crit_bios
;              shows PRN's and AUX's.  A copy was built for it in
;              crit_bios's room below 1MB until 2026-12-21, when the
;              chain had none (AFTER-REVIEW item 54 Q3).  -> AL = the
;              answer.  Every other register kept.
;---------------------------------------------------------------------
crit_clock:
        push    ecx
        push    esi
        mov     eax,GLOL_HCLOCK
        mov     ecx,CERR_CMD
        xor     esi,esi                 ; the device itself, no port
        call    crit_bios
        pop     esi
        pop     ecx
        ret

;=====================================================================
; crit_init - a copy of crit_devhdr somewhere a 16-bit program can
;             point at.  Once, at boot.
;
; The header the handler is shown travels in BP:SI, and for a DOS box
; that has to be a REAL-MODE far pointer.  A loaded character driver
; has one already - it lives below 1MB because that is where drivers
; live - but crit_devhdr is inside PMDOS.SYS at 110000h and no
; segment:offset can name it.  So eighteen bytes are copied into
; conventional memory and marked owner 8, the way the XMS callback
; paragraph and the DPMI landing pads are: it belongs to the machine
; and no exit sweep takes it.
;
; If there is no low memory for it the pointer stays zero, and
; crit_guest hands the handler a null BP:SI rather than a wrong one.
;=====================================================================
crit_init:
        pushad
        mov     ebx,(DEVH_LEN * 2 + 15) / 16    ; and a character device's,
        call    lm_sysalloc                     ; for crit_bios
        jc      ci_none
        movzx   edi,ax
        shl     edi,16
        mov     [crit_rmhdr],edi                ; offset zero within it
        mov     [crit_rmdef],edi                ; (and what crit_chr puts back)
        add     edi,DEVH_LEN
        mov     [crit_rmchr],edi                ; the second, DEVH_LEN in
        shr     edi,16
        shl     edi,4
        lea     eax,[edi+DEVH_LEN]
        mov     [crit_chrflat],eax
        mov     esi,OFFSET crit_devhdr
        mov     ecx,DEVH_LEN
        cld
        rep     movsb
ci_none:
        popad
        ret

;=====================================================================
; crit_guest - hand the critical error to a DOS BOX'S OWN INT 24h
;              handler, if there is a box and it has one.
;
;   AH = flags, AL = drive, DI = code, exactly as crit_raise has them.
;   CF clear: the guest answered, and AL is the answer.
;   CF set:   not delivered; the caller falls back to the IDT.
;
; THIS IS THE HALF THAT WAS MISSING, and it was missing invisibly.  A
; guest's 21h/25h writes the REAL-MODE IVT at 0:0, which is where the
; monitor reflects an untrapped interrupt; crit_raise executes INT 24h
; from 32-bit kernel code, which goes through the IDT.  Two tables, and
; only the second was ever consulted - so a DOS program that hooked
; 24h to handle its own disk errors quietly got COMMAND's "Abort,
; Retry, Fail?" prompt instead, and a program that meant to fail
; silently asked the user a question.  R3TEST's fourteenth check has
; covered the ring-3 half since the ring-3 release, which is exactly
; why this went unnoticed: the mechanism works perfectly for the
; caller it was written for.
;
; NOTHING NEW HAD TO BE BUILT.  dpmi_simint parks the current V86
; context, points the guest at an INT instruction with the vector byte
; patched, and borrows the box's own loop; the monitor reflects 24h
; through the guest's table; the handler's IRET lands on a HLT the
; host planted, and dpmi_rmdone hands the registers back.  That is the
; whole delivery, and dos_int28 has been using it for INT 28h since
; v0.30.  EXECUTING the instruction rather than reading the vector is
; also what makes this correct rather than nearly correct - see the
; note in dpmi_simint.
;
; THE FOUR REFUSALS, and each of them is a different way of there
; being nobody to ask:
;
;   No box.  A native program's handler is an IDT gate and the caller
;   already knows how to reach it.
;
;   A simulated interrupt already in flight, or a DEVICE= driver's
;   INIT excursion running.  There is one vdm_ctx and both of those
;   have borrowed it; a third borrower would return the wrong context
;   to the wrong owner.  dl_depth is the driver half and it matters:
;   a driver's INIT makes DOS calls, and one of those can hit a disk.
;
;   No callback paragraph.  Without one there is no INT instruction to
;   execute and no landing pad to come back to.
;
;   AND THE GUEST HAS NOT HOOKED 24h AT ALL, which is the one that
;   cannot be skipped.  The vector always points at SOMETHING - v0.41
;   plants an IRET there for every DOS vector a box reflects - so a
;   box that never hooked it would run that IRET and come back with
;   whatever was in AL, which is the DRIVE NUMBER, which reads as
;   Ignore.  Comparing the vector against the stub we planted is what
;   tells "nobody is listening" from "somebody is".
;=====================================================================
CG_FRAME        EQU 24                  ; nine registers and an IRET frame

crit_guest:
        mov     [cg_ax],ax                      ; the register set, before
        mov     [cg_di],di                      ; anything below needs them

        cmp     dword ptr ds:[vdm_busy],0
        je      cg_no
        cmp     dword ptr ds:[dpmi_rmact],0
        jne     cg_no
        cmp     dword ptr [dl_depth],0
        jne     cg_no
        cmp     word ptr ds:[xms_cbseg],0
        je      cg_no
        call    crit_hooked
        jc      cg_no

        mov     byte ptr [cg_ok],0
        pushad

        ; The register set, from the GUEST'S OWN parked context, for
        ; the reason dos_int28 gives about INT 28h: a critical error is
        ; taken at a moment when the program was in the middle of
        ; something, so the handler sees whatever was live - and in
        ; particular a plausible DS.  Zeroes would be a machine state
        ; no real DOS ever produces.
        mov     edi,OFFSET crit_rmcs
        xor     eax,eax
        mov     ecx,(RMCS_LEN + 3) / 4
        rep     stosd

        mov     esi,OFFSET vdm_ctx
        mov     edi,OFFSET crit_rmcs
        mov     eax,[esi+V86C_EBX]
        mov     [edi+RMCS_EBX],eax
        mov     eax,[esi+V86C_EDX]
        mov     [edi+RMCS_EDX],eax
        mov     eax,[esi+V86C_ECX]
        mov     [edi+RMCS_ECX],eax
        mov     eax,[esi+V86C_ES]
        mov     [edi+RMCS_ES],ax
        mov     eax,[esi+V86C_DS]
        mov     [edi+RMCS_DS],ax
        mov     eax,[esi+V86C_FS]
        mov     [edi+RMCS_FS],ax
        mov     eax,[esi+V86C_GS]
        mov     [edi+RMCS_GS],ax

        ; THE GUEST'S OWN STACK, and not the scratch one dpmi_simint
        ; would otherwise lend.  A handler is the program's code and
        ; the program sized its own stack; the 256 bytes the DPMI host
        ; keeps for clients is tight for one that prints a message and
        ; reads a key, and this is a place where running out would be
        ; very hard to recognise afterwards.  It is also what a real
        ; INT 24h looks like from inside: an interrupt taken on the
        ; stack that was current.
        mov     eax,[esi+V86C_SS]
        mov     [edi+RMCS_SS],ax
        mov     eax,[esi+V86C_ESP]
        mov     [edi+RMCS_SP],ax

        ; THE STACK AS DOS LEAVES IT FOR THE HANDLER.  MS-DOS raises
        ; INT 24h on the caller's own stack with the caller's INT 21h
        ; return frame on top and, under it, the caller's registers as
        ; the dispatcher pushed them - AX, BX, CX, DX, SI, DI, BP, DS,
        ; ES, AX lowest - and handlers RELY ON THE SHAPE: the C
        ; library's _hardretn drops its own frame and those nine words
        ; and IRETs through the caller's frame, straight back into the
        ; program with the error in AX and carry set.  MSD does exactly
        ; that for every drive it probes.  This monitor had popped the
        ; caller's frame before the call was served (vdm_ciret) and
        ; kept the registers in vdm_ctx, so a handler doing the
        ; arithmetic landed thirty bytes above where it meant to and
        ; popped a local variable as its return address: 0111:0000, the
        ; real-mode stub, "VDM: the guest faulted, vector 0D at
        ; 0111:001D" (2026-10-09).  So the frame is built below the
        ; caller's SP - its return first, the nine words under it - and
        ; the interrupt is raised beneath those.  A handler that comes
        ; home the ordinary way IRETs onto the landing pad and the
        ; frame is so much dead stack; one that goes straight back to
        ; the program leaves SP at the caller's, which vdm_loop watches
        ; for (vdm_cgchk) and takes as the answer.
        mov     byte ptr [cg_inflight],0
        mov     ecx,[esi+V86C_SS]
        mov     [cg_ss],ecx
        mov     eax,ecx
        shl     eax,4
        movzx   edx,word ptr [esi+V86C_ESP]
        mov     [cg_sp],edx
        sub     edx,CG_FRAME
        add     eax,edx
        push    edx
        mov     ecx,CG_FRAME
        call    dword ptr ds:[IOS_USRWOK]       ; the caller's stack, writable?
        pop     edx
        jc      cg_noframe                      ; then no frame, as before
        mov     ecx,[esi+V86C_EAX]
        mov     [eax+0],cx
        mov     ecx,[esi+V86C_EBX]
        mov     [eax+2],cx
        mov     ecx,[esi+V86C_ECX]
        mov     [eax+4],cx
        mov     ecx,[esi+V86C_EDX]
        mov     [eax+6],cx
        mov     ecx,[esi+V86C_ESI]
        mov     [eax+8],cx
        mov     ecx,[esi+V86C_EDI]
        mov     [eax+10],cx
        mov     ecx,[esi+V86C_EBP]
        mov     [eax+12],cx
        mov     ecx,[esi+V86C_DS]
        mov     [eax+14],cx
        mov     ecx,[esi+V86C_ES]
        mov     [eax+16],cx
        mov     ecx,[esi+V86C_EIP]              ; and the caller's return,
        mov     [eax+18],cx                     ; IP, CS, FLAGS, as the INT
        mov     ecx,[esi+V86C_CS]               ; pushed it
        mov     [eax+20],cx
        mov     ecx,[esi+V86C_FLAGS]
        mov     [eax+22],cx
        mov     [edi+RMCS_SP],dx
        mov     byte ptr [cg_inflight],1
cg_noframe:

        ; ...and the four registers that ARE the critical error.
        movzx   eax,word ptr [cg_ax]
        mov     [edi+RMCS_EAX],eax
        movzx   eax,word ptr [cg_di]
        mov     [edi+RMCS_EDI],eax
        mov     eax,[crit_rmhdr]                ; BP:SI, the device header
        movzx   edx,ax                          ; as a guest can hold it
        mov     [edi+RMCS_ESI],edx
        shr     eax,16
        mov     [edi+RMCS_EBP],eax

        mov     dword ptr ds:[dpmi_rmcs],OFFSET crit_rmcs
        mov     byte ptr ds:[dpmi_rmint],24h
        mov     word ptr ds:[dpmi_rmwords],0
        call    dpmi_simint
        jc      cg_done
        mov     byte ptr [cg_ok],1
cg_done:
        mov     byte ptr [cg_inflight],0        ; it came home the usual way
        popad
        cmp     byte ptr [cg_ok],0
        je      cg_no
        mov     al,byte ptr [crit_rmcs+RMCS_EAX]
        clc
        ret
cg_no:
        stc
        ret

;---------------------------------------------------------------------
; crit_hooked - CF clear if the guest's INT 24h vector points anywhere
;               other than the IRET vdm_stubs planted for it.
;---------------------------------------------------------------------
crit_hooked:
        push    eax
        push    edx
        movzx   edx,word ptr ds:[dvs_seg]
        or      edx,edx
        jz      ch_no                           ; no stubs: nobody put one there
        shl     edx,16
        mov     dx,(24h - 20h) * DVS_LEN
        mov     eax,dword ptr ds:[24h * 4]
        cmp     eax,edx
        je      ch_no                           ; still our stub
        or      eax,eax
        jz      ch_no                           ; 0000:0000 is nobody's
        pop     edx
        pop     eax
        clc
        ret
ch_no:
        pop     edx
        pop     eax
        stc
        ret

;=====================================================================
; crit_allowed - [crit_resp], the handler's answer, made one the error
;                allows ([crit_allow], AH as the handler was given it).
;                Everything preserved.
;
; MS-DOS'S RULE: an Ignore or a Retry the flags do not allow is taken as
; Fail - and that Fail stands, offered or not - while a Fail the handler
; gave itself where the flags do not allow one is taken as Abort.  The
; answer was used as it came: a handler answering Ignore to a disk error
; - which offers Retry and Fail only - had the failed sectors forgotten
; as if written (WRT.TXT, B).  Measured on MS-DOS 6.22 (SVC\src\WP.ASM):
; Ignore to a write-protected diskette's error came back exactly as Fail
; did; and (KERN3\src\K3P6.ASM, 2026-12-08) to ^P's echo, which offers
; Abort and Retry alone, Ignore went on to the next character and Fail
; ended the program.  Until 2026-12-08 an Ignore not offered went on to
; the Fail test and became Abort.
;
; A character device's error offers all four (crit_dev), so it is never
; changed here; until 2026-12-07 it offered no Fail, and a Fail to one
; was taken as Ignore.
;=====================================================================
crit_allowed:
        push    eax
        mov     al,[crit_resp]
        mov     ah,[crit_allow]
        cmp     al,CERR_IGNORE
        jne     cal_retry
        test    ah,CE_IGNORE_OK
        jnz     cal_out
        mov     al,CERR_FAIL
        jmp     short cal_out
cal_retry:
        cmp     al,CERR_RETRY
        jne     cal_fail
        test    ah,CE_RETRY_OK
        jnz     cal_out
        mov     al,CERR_FAIL
        jmp     short cal_out
cal_fail:
        cmp     al,CERR_FAIL
        jne     cal_out
        test    ah,CE_FAIL_OK
        jnz     cal_out
        mov     al,CERR_ABORT
cal_out:
        mov     [crit_resp],al
        pop     eax
        ret

;=====================================================================
; crit_raise - AH = flags, AL = drive, DI = error code.  Calls the
;              INT 24h vector and returns its answer in AL.
;
; A critical error raised while a handler is already running is not
; asked about - it is failed on the spot, which is exactly what DOS's
; error-mode flag in the SDA has always done.  The lock comes off
; here on the way out, in 4Ch when an abort unwinds through it, and
; through 21h/F1h AL=5 when a handler leaves by a route of its own:
; COMMAND longjmps home to its prompt rather than IRETing back, the
; same escape it takes for ^C, and it says so before it goes.
;
; Registers are saved and restored around the call because a handler
; is a program's code and only AL is promised back.  If it never
; returns, the saved copies go the way of the rest of the stack.
;=====================================================================
crit_raise:
        cmp     byte ptr [crit_busy],0
        je      cr_go
        mov     word ptr [crit_say],0       ; asked of nobody, said nowhere
        mov     byte ptr [crit_sayn],0
        inc     dword ptr [crit_nfail]
        mov     byte ptr [crit_failed],1        ; 59h: 83 (i21_fail)
        mov     al,CERR_FAIL
        ret
cr_go:
        mov     byte ptr [crit_busy],1
        mov     [crit_allow],ah         ; what the answer may be
        push    dword ptr [crit_dwr]    ; a disk write's code, this question's
        pop     dword ptr [crit_dwq]    ; alone (cr_abort)
        mov     dword ptr [crit_dwr],-1

        ; 59h SAYS THE QUESTION from the moment it is asked - inside the
        ; handler, and after the call when the answer was Ignore or a
        ; Retry that worked: the code is INT 24h's plus 19 (0 write
        ; protect is 19, 0Ah write fault 29, 0Ch general failure 31),
        ; with the class and action of its row in err_xlat, and the
        ; locus a disk's (2) or a character device's (4) where the row
        ; leaves it to the device.  MS-DOS 6.22, measured (KERN3\src\
        ; K3E.ASM, 2026-12-09): 19 0Bh/07h/2 for a write-protected
        ; diskette, 31 0Dh/04h/2 for a drive with no diskette, 29
        ; 05h/04h/4 for a printer or a serial port that refuses - and
        ; after the Ignore, still.  A Fail makes it 83 as before
        ; (i21_fail).  59h kept what came before until 2026-12-09.
        ;
        ; UNLESS THE ASKER SAYS WHICH (crit_say, crit_sayn - one question's
        ; worth, cleared here): a sharing or lock violation is asked as
        ; 0Ch, general failure, with 59h saying 32 or 33 at a disk's locus
        ; (SHARE.INC), and on a share as 20h, with 59h saying 32 at the
        ; network's (NETFS.INC, net_share) - MS-DOS 6.22 and Windows for
        ; Workgroups 3.11 measured (SHR.TXT, 2026-12-13).
        push    eax
        movzx   eax,di
        add     eax,ERR_WRPROT
        cmp     word ptr [crit_say],0
        je      cr_code
        mov     ax,word ptr [crit_say]
        mov     word ptr [crit_say],0
cr_code:
        mov     word ptr [last_err],ax
        mov     al,[crit_sayn]
        mov     byte ptr [err_onnet],al
        mov     byte ptr [crit_sayn],0
        pop     eax
        mov     byte ptr [crit_loc],2
        test    ah,CE_CHARDEV
        jz      cr_loc
        mov     byte ptr [crit_loc],4
cr_loc:
        mov     word ptr [crit_f59],010Dh       ; 59h after a Fail: class
                                        ; unknown, locus unknown - a disk's
                                        ; and a device's (err_classify); the
                                        ; network's says its own (net_crit)
        mov     byte ptr [crit_f59+2],04h       ; and action 4, abort
        call    err_live                ; the question's locus, from now on
        ; The DOS-visible half of the same fact.  It sits one byte
        ; below the InDOS flag because that is where a great deal of
        ; TSR code looks for it - having asked 34h for InDOS and then
        ; subtracted one, rather than calling 5D06h for it.
        mov     byte ptr ds:[DOS_ERRFLG],1
        mov     byte ptr [crit_resp],CERR_FAIL

        ; A DOS BOX'S OWN HANDLER FIRST, when there is one.  The error
        ; belongs to the program that caused it, and a program that
        ; hooked 24h did so to be asked.  crit_guest refuses unless
        ; there is genuinely somebody in there listening, and the IDT
        ; below is what answers for everyone else - including a box
        ; that never hooked the vector, whose errors go to COMMAND's
        ; prompt exactly as they always have.
        call    crit_guest
        jc      cr_ourown
        and     eax,3
        mov     [crit_resp],al
        jmp     short cr_answered

cr_ourown:
        pushad
        movzx   edi,di                  ; the code, and nothing above it
        mov     esi,[crit_hdr]          ; whose driver it was - the block
        xor     ebp,ebp                 ; stand-in unless crit_chr said
        int     24h
        and     eax,3                   ; an answer of 4 is an answer
        mov     [crit_resp],al          ; of 3
        popad
cr_answered:
        mov     byte ptr [crit_busy],0
        mov     byte ptr ds:[DOS_ERRFLG],0
        call    crit_allowed            ; an answer the error does not allow
        mov     al,[crit_resp]
        cmp     al,CERR_ABORT
        jne     cr_notabort
        ; AN ABORT WHILE A PROGRAM'S FILES ARE BEING CLOSED AT ITS END IS
        ; A FAIL, allowed or not: the program is ending already, and a
        ; second 4Ch from inside its sweep ends whoever is running next -
        ; its parent in a box, and at the prompt CMD.EXE itself, once
        ; vdm_done has said the box is over (vdm_busy 0).  The sweep was
        ; left half done each time: an entry of the box's first program
        ; was never let go, and its AUX and PRN slots stayed in use
        ; (H57.TXT section 14, B4).  DOS 4 turns such an Abort into a
        ; Fail (DOS4SRC dos\ctrlc.asm, HardErr: fAborting, set in
        ; reset_environment for every way out).
        cmp     byte ptr [crit_exiting],0
        je      cr_abort
        mov     al,CERR_FAIL
        mov     [crit_resp],al
cr_notabort:
        cmp     al,CERR_FAIL
        jne     crr_out
        inc     dword ptr [crit_nfail]  ; for RECYCLE.INC: see crit_nfail
        mov     byte ptr [crit_failed],1        ; and for 59h (i21_fail)
crr_out:
        ret

cr_abort:
        ; The program goes, exactly as it does on INT 23h: 4Ch owns
        ; every unwind here, and the frames this call left behind on
        ; the kernel stack go with everything else it abandons.  The
        ; lock goes back ON first - closing the dying program's files
        ; means flushing them, on the disk that just failed, and the
        ; answer to any error there is "fail quietly", not another
        ; question.  4Ch clears it as it leaves.
        ;
        ; And the block stand-in goes back as the header the next error
        ; shows: a character device's stayed there after an Abort, and
        ; the next disk error handed its handler the printer.
        ;
        ; A DISK WRITE ABORTED is let go as a failed one is (crit_wrfail):
        ; the files the dying program leaves are closed onto the same
        ; disk, and the next program would see what the write carried.
        mov     edi,[crit_dwq]
        cmp     edi,-1
        je      cra_go
        mov     dword ptr [crit_dwq],-1
        call    crit_wrfail
cra_go:
        call    crit_hdrback
        call    crit_forget             ; a diskette that did not read
        mov     byte ptr [crit_busy],1
        mov     byte ptr ds:[DOS_ERRFLG],1
        ; AND 4Dh SAYS IT WAS AN ABORT, AH 2, for a 32-bit program too,
        ; as DOS4SRC dos\ctrlc.asm's DoAbort sets exit_type before its
        ; exit (measured on 6.22: FIND after an Abort, 4Dh 0200h).  A
        ; box's program had it already (f4C_vdm); a 32-bit one's said
        ; 0000h until 2026-12-24 (AFTER-REVIEW item 61 SD31, SQ23).
        mov     byte ptr [crit_abend],VDX_CRITERR
        mov     ax,4C00h
        int     21h

;---------------------------------------------------------------------
; crit_unwound - a call abandoned by an unwind (an Abort or ^C's 4Ch, a
;                handler that went home): no handler is running, and no
;                program's end is being swept any more.  Everything
;                preserved.
;---------------------------------------------------------------------
crit_unwound:
        call    crit_forget             ; (a handler that went home)
        mov     byte ptr [crit_busy],0
        mov     byte ptr ds:[DOS_ERRFLG],0
        mov     byte ptr [crit_exiting],0
        ret

;---------------------------------------------------------------------
; crit_forget - an Abort, or a handler that went home, at the question
;               a diskette that does not read was asked about
;               (flp_chkmedia): the disk is forgotten, as a changed one
;               is (flp_forget), and the files the call leaves open on
;               it are closed with nothing written and nothing asked.
;               Everything preserved.
;---------------------------------------------------------------------
crit_forget:
        mov     byte ptr [crit_wrsel],0 ; a write abandoned with it never
                                        ; gets back to sft_selwr to say so
        cmp     byte ptr [crit_gonevol],0
        je      cfo_out
        pushad
        mov     al,[crit_gonevol]
        mov     byte ptr [crit_gonevol],0
        dec     al
        call    vol_swap                ; its volume, mounted or not; the
        call    flp_forget              ; handler may have loaded another
        popad
cfo_out:
        ret

;=====================================================================
; int24_default - what a program with no handler of its own gets.
;
; It answers FAIL, which is the pre-v0.20 behaviour of the whole
; kernel preserved as a default: the DOS call returns CF and an error
; code and nothing appears on the screen.  The vector is saved into
; the PSP and restored by 4Ch so that a program which hooks it and
; then forgets cannot leave its handler pointing into a slot that no
; longer holds it.
;=====================================================================
int24_default:
        mov     al,CERR_FAIL
        iretd
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; The device header the handler is handed in ESI.  DOS pointed at the
; driver that failed; PM-DOS has one block driver, so this is it - a
; real header shape with nothing behind it, because the one field a
; program ever reads out of it is the attribute word saying "block".
;=====================================================================
crit_devhdr dd  -1                      ; no next driver
            dw  0000h                   ; attributes: a block device
            dw  0, 0                    ; strategy, interrupt: none
            db  MAX_DRIVES              ; units, where a name would be
            db  7 dup(0)

; ...and which header the handler is actually shown.  A character
; device error points this at the REAL driver's header, because there
; is one and because the attribute word is the field a handler reads:
; showing it the block stand-in would be telling it the printer was a
; disk.  crit_chr puts it back on the way out.
crit_hdr    dd  OFFSET crit_devhdr

; ...and the same thing again as a REAL-MODE far pointer, for a guest's
; handler, which cannot hold the one above.  crit_init fills in the low
; copy of the block stand-in; crit_chr points it at the real device and
; puts crit_rmdef, the low copy, back.
crit_rmhdr  dd  0
crit_rmdef  dd  0
crit_rmchr  dd  0                       ; crit_init's second header, for an
crit_chrflat dd 0                       ; LPTn or COMn: seg:off, and flat

crit_rmcs   db  ((RMCS_LEN + 3) / 4) * 4 dup (0)
cg_ax       dw  0                       ; the register set crit_raise was
cg_di       dw  0                       ; called with, parked across the
cg_ok       db  0                       ; pushad that builds the guest's
cg_inflight db  0                       ; a box's handler is running on the
                                        ; DOS-shaped frame (see crit_guest)
cg_ss       dd  0                       ; the caller's SS:SP, where a handler
cg_sp       dd  0                       ; that goes straight home ends up

crit_busy   db  0                       ; a handler is running
crit_resp   db  CERR_FAIL
crit_allow  db  0                       ; AH, the answers it may have (in
                                        ; what was a byte of padding)
crit_failed db  0                       ; Fail answered in this INT 21h
crit_f59    db  0Dh, 01h, 04h           ; 59h's class, locus and action for
                                        ; 83, "fail on INT 24h": the failed
                                        ; error's (the action since SHR)
crit_sayn   db  0                       ; the next question is a share's: 59h
                                        ; at the network's locus (crit_raise)
crit_say    dw  0                       ; the code 59h says during the next
                                        ; question, 0 for INT 24h's plus 19
crit_dropwr db  0                       ; a medium that took no write, Fail
                                        ; answered: its BIOS unit + 1, for
                                        ; crit_letgo (crit_wrfail)
crit_loc    db  2                       ; 59h's locus for the question's
                                        ; code where err_xlat leaves it to
                                        ; the device: 2 a disk, 4 a
                                        ; character device (crit_raise).
                                        ; (The dword below stays aligned.)
crit_nfail  dd  0                       ; critical errors answered Fail,
                                        ; ever.  The recycler compares it
                                        ; before and after trying to keep
                                        ; a file: if the disk has refused
                                        ; a write and the user has said
                                        ; Fail, the plain delete is not
                                        ; tried as well - one question
                                        ; for one DEL on a write-protected
                                        ; floppy, not two
crit_exiting db 0                       ; a program's end is closing its
                                        ; files: an Abort is a Fail
                                        ; (cr_answered; fn4C, vdm_cleanup)
crit_gonevol db 0                       ; a diskette that does not read is
                                        ; being asked about: its letter + 1
                                        ; (flp_chkmedia, crit_forget)
crit_wrsel  db  0                       ; CE_WRITE while a write selects
                                        ; its volume (sft_selwr): that
                                        ; media check asks "writing"
crit_abend  db  0                       ; cr_abort's 4Ch is under way: fn4C
                                        ; takes it as the exit type, 2

crit_dwr    dd  -1                      ; a disk write being asked about:
                                        ; its code (cd_raise), -1 if not -
crit_dwq    dd  -1                      ; and the question's own copy, for
                                        ; cr_abort (crit_raise takes it)

dio_drv     db  0                       ; the transfer in progress, kept
dio_wr      db  0                       ; whole so a retry can repeat it
dio_cnt     dw  0
dio_lba     dd  0
dio_buf     dd  0
dio_svc     dd  0

IFDEF VFY_DEBUG
msgVfy      db  13,10,'[verify: lba/left/sent/got ',0
ENDIF

dv_drv      db  0                       ; dio_verify's own arguments, out of
                                        ; the registers it has to preserve
crit_mute   db  0                       ; 1: a read that fails is not asked
                                        ; about, and 2 says one did
                                        ; (crit_disk, fn69)
            db  0,0
dv_left     dd  0                       ; sectors still unverified
vfy_buf     db  512 dup(0)              ; ...and the one being read back
_DDATA  ENDS
_DOS    SEGMENT
