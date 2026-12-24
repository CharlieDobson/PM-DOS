;=====================================================================
; FORMAT.ASM - FORMAT.COM, initialise a FAT volume afresh
;
;   FORMAT d:           fresh FATs and root directory, then every data
;                       sector read back and the bad ones' clusters
;                       marked
;   FORMAT d: /Q        quick: the structures only
;   FORMAT d: /U        unconditional: nothing of the old format is
;                       trusted, and a diskette has every track laid
;                       down again
;   FORMAT d: /C        clusters the old FAT had marked bad are tested
;                       again instead of staying marked
;   FORMAT d: /F:size   a diskette of that capacity.  /F:1.68 and
;                       /F:DMF are Microsoft's DMF on a 1.44M disk.
;                       /F:160 and /F:320 give no label and no serial
;                       number, and refuse /V (fm_diskette)
;   FORMAT d: /S        ...and the system copied to it afterwards
;   FORMAT d: /V:label  the label given rather than asked for, in quotes
;                       if it has a blank; /V alone asks, as FORMAT
;                       does without it
;   FORMAT d: /B        accepted, and does nothing: see fm_sw.  With /S
;                       it is refused, as 6.22 refuses it (fm_bscheck)
;
; TWO JOBS UNDER ONE NAME, and which one is done depends on what is in
; the drive.
;
; REFORMATTING A VOLUME THAT HAS A FORMAT.  The BPB that is already
; there supplies the geometry and the layout is kept: the FATs are
; written afresh (entry 0 carries the media byte, entry 1 the end
; marker, and on FAT32 the root cluster its EOC), the root directory
; is emptied, and on FAT32 the FSInfo sector and its backup are
; rebuilt.  The boot sector is NOT touched: a SYS'd disk comes out
; still bootable.  This is all a hard disk ever gets - there are no
; tracks to lay down on an IDE disk - and it is what a diskette gets
; when its format is the one wanted and /U did not ask for more.
; Everything goes through INT 25h and 26h.
;
; MAKING A DISKETTE FROM NOTHING.  A disk that has never been
; formatted, or has the wrong capacity, or /U: every track is
; formatted and read back through 21h/F1h AL=14h (the BIOS's INT 13h
; AH=05h, which a native program cannot call), and then a boot
; sector, two FATs and a root directory are written for the capacity
; in fd_sizes.  Such a disk has no letter INT 26h could be pointed
; at until it is finished, so its sectors go by 21h/F1h AL=0Dh and
; 0Eh, which name the DRIVE.  sec_read and sec_write are where the
; two jobs meet, and nothing above them knows which it is doing.
;
; A BAD CLUSTER MARK IS KEPT unless /C or /U says otherwise.  A mark
; is the result of a surface test somebody waited for, and a quick
; format that threw them away would hand the bad sectors back to the
; next file written.
;
; The kernel is told afterwards through 21h/F1h AL=2 (remount): every
; cached notion of the old filesystem is discarded unflushed and the
; BPB is read back fresh, with the drive's directory back at the root.
;
; A USB DISK WITH NO FORMAT is the third job (fm_freshhd).  A stick
; straight from the shop, or a partition FDISK has just made on one,
; has a letter and no BPB behind it, which for an IDE partition is
; FDISK's to put right and for a diskette is the track-by-track job
; above.  Here the layout is chosen for the size - FAT12, FAT16 or
; FAT32 and Microsoft's cluster size for it - a boot sector and the
; first sector of each FAT are written by drive and sector (21h/F1h
; AL=0Eh, from the start of the volume the kernel found on the disk),
; the kernel is asked to mount what is now there, and the ordinary
; job takes it from there: it is a volume with a format now.
;
; Linked with:  wlink form raw bin option offset=0x181000
;=====================================================================
        .386
        INCLUDE PMDOS.INC

CHUNK_SECS      EQU     32              ; 16K of sectors at a time
SYSPATH_MAX     EQU     144             ; sys_path: COMSPEC's directory + SYS.COM
DEC_LEN         EQU     32              ; dec_buf: 20 digits, 6 separators, '$'
FN_WIDTH        EQU     13              ; fm_num's columns, as 6.22's
HDL_KMAX        EQU     10000           ; fm_hdline: kilobytes up to which a
                                        ; size is in thousands of them (6.22)
LBL_BADLEN      EQU     20              ; lbl_bad's characters
ANS_ROOM        EQU     80              ; line_in's room for an answer and for
LBL_ROOM        EQU     128             ; a label, CR and all, as 6.22's
BAD_TRACKS_DW   EQU     5               ; bad_tracks: a bit for each of 160

; a row of fd_sizes
FS_KB           EQU     0               ; dw - what /F: calls it
FS_TOTAL        EQU     2               ; dw - sectors
FS_SPT          EQU     4               ; db - sectors a track
FS_HEADS        EQU     5               ; db
FS_CYLS         EQU     6               ; db
FS_SPC          EQU     7               ; db - sectors a cluster
FS_ROOTENT      EQU     8               ; dw
FS_SPF          EQU     10              ; db - sectors a FAT
FS_MEDIA        EQU     11              ; db
FS_MEDIUM       EQU     12              ; db - FDM_*
FS_NAME         EQU     13              ; 7 bytes, '$' and all
FS_LEN          EQU     20
FS_COUNT        EQU     9

NO_SIZE         EQU     0FFh
ROWS_525        EQU     02Fh            ; the 5.25" rows of fd_sizes, a bit
ROWS_35         EQU     1D0h            ; each, and the 3.5" ones
NO_DRIVE        EQU     0FFh            ; tgt_log: no drive on the line yet
NO_CRIT         EQU     0FFh            ; io_crit: no failure has given one

; what /FS: asked for; 0 = nothing, which keeps what is there
FSW_FAT         EQU     1               ; FAT12 or FAT16, as the size has it
FSW_FAT32       EQU     2
FSW_EXFAT       EQU     3

_FMT    SEGMENT USE32 PUBLIC 'CODE'
        ASSUME  CS:_FMT, DS:_FMT, ES:_FMT, SS:_FMT
        ORG     0

;=====================================================================
; D32 header - the sector and chunk buffers live in the BSS
;=====================================================================
        D32_HEAD SLOT_IMAGE,<OFFSET fm_entry>,<512 + 16384 + 16384 + 512>,4096

;=====================================================================
fm_entry:
        mov     eax,OFFSET img_end      ; carve up the BSS
        mov     [boot_sec],eax          ; 512: the boot sector
        add     eax,512
        mov     [fat_work],eax          ; 16K: a FAT, or a run of one
        add     eax,16384
        mov     [chunk_buf],eax         ; 16K: zeroes out, verify in
        add     eax,16384
        mov     [scratch],eax           ; 512: one sector, looked at

;--- critical errors are OURS ----------------------------------------
; A disk being formatted is a disk that may well be unreadable - that
; is frequently the reason - and the shell's Abort, Retry, Fail?
; prompt in the middle of it would be asking the user to arbitrate a
; failure FORMAT already knows how to report, with an Abort that
; would take FORMAT down mid-write.  So: fail everything, quietly, and
; let the checks below do the talking.  Every disk utility of the era
; hooked 24h for the same reason.  4Ch puts the shell's handler back
; from the PSP on the way out.
        mov     edx,OFFSET fm_crit
        mov     ax,2524h
        int     21h

;--- the command tail: FORMAT d: [switches] --------------------------
; AS MS-DOS 6.22 READS IT (measured, F51A and FM64): the whole line,
; left to right, and the first thing wrong is the one named
; (fm_errword), on standard error.  The drive is the one word that is
; not a switch, and it may come before the switches or after them
; ("/Q D:"); a word that is not a letter and a colon is "Parameter
; format not correct" ("XYZ", "D:XYZ", "D:\", "1:"), a second word "Too
; many parameters" ("/V:AB CD EF" names CD), and no drive at all
; "Required parameter missing".  A switch FORMAT does not have, a
; switch given a second time, and a switch with more on the end than
; it takes ("/QX", "/?X") are "Invalid switch" and the switch as
; typed, value and all ("/V:XYZ", "/F:720"); a value that is missing
; or is not one the switch takes is fm_needval's and fm_badval's.  A
; word or a switch runs to the next blank, tab or switch character.
; /? is the help where it comes in that order: "XYZ /?" is the word.
        mov     esi,SLOT_PSP + PSP_TAIL
        movzx   ecx,byte ptr [esi]
        inc     esi
fm_sw:
        or      ecx,ecx
        jz      fm_argsdone
        cmp     byte ptr [esi],' '
        je      fm_swstep
        cmp     byte ptr [esi],9
        je      fm_swstep
        cmp     byte ptr [esi],0Dh
        je      fm_argsdone
        cmp     byte ptr [esi],'/'
        jne     fm_word
        mov     [sw_at],esi             ; where the switch began, to name it
        mov     [sw_left],ecx
        mov     dword ptr [sw_list],0   ; 6.22's words for a bad value
        cmp     ecx,2
        jb      fm_badsw
        mov     al,[esi+1]
        call    fm_upcase
        add     esi,2
        sub     ecx,2
        cmp     al,'?'                  ; "FORMAT C: /?" - a question
        jne     fm_swnhelp              ; about FORMAT, not an order
        call    fm_wordend
        jne     fm_badsw
        jmp     fm_help
fm_swnhelp:
        mov     edi,OFFSET quick
        cmp     al,'Q'
        je      fm_swflag
        mov     edi,OFFSET sysit
        cmp     al,'S'
        je      fm_swflag
        mov     edi,OFFSET uncond
        cmp     al,'U'
        je      fm_swflag
        mov     edi,OFFSET retest
        cmp     al,'C'
        je      fm_swflag
        ; /B KEPT ROOM FOR TWO SYSTEM FILES that had to be the first
        ; things on the disk and in one piece, so that a later SYS
        ; could put them there.  PM-DOS's loader follows the FAT, SYS
        ; copies its files wherever there is room, and so there is
        ; nothing to keep.  The switch is taken so that a batch file
        ; written for another DOS runs
        mov     edi,OFFSET bflag
        cmp     al,'B'
        je      fm_swflag
        cmp     al,'A'
        jne     fm_swna
        cmp     dword ptr [want_clus],0
        jne     fm_badsw                ; a second /A:
        mov     dword ptr [sw_list],OFFSET msg_badclus
        call    fm_needcolon
        call    fm_cluster              ; /A:size - the cluster
        jmp     short fm_swvalend
fm_swna:
        cmp     al,'V'
        je      fm_swv
        cmp     al,'F'
        jne     fm_badsw
        ; /FS: names a filesystem, /F: a diskette's size
        or      ecx,ecx
        jz      fm_swf
        mov     al,[esi]
        call    fm_upcase
        cmp     al,'S'
        jne     fm_swf
        inc     esi
        dec     ecx
        cmp     byte ptr [want_fs],0
        jne     fm_badsw                ; a second /FS:
        mov     dword ptr [sw_list],OFFSET msg_badfs
        call    fm_needcolon
        call    fm_fstype
        jmp     short fm_swvalend
fm_swf:
        cmp     byte ptr [fsize],NO_SIZE
        jne     fm_badsw                ; a second /F:
        call    fm_needval
        call    fm_size
        ; THE VALUE IS THE REST OF THE WORD, as 6.22 reads /F: (measured,
        ; FM64): one the switch does not take, and one with more on the
        ; end ("/F:720X"), is "Parameter value not allowed" and the
        ; switch with it
fm_swvalend:
        jc      fm_badval
        call    fm_wordend
        jne     fm_badval
        jmp     fm_sw

        ; A SWITCH THAT IS ON OR OFF, its byte at EDI: given once
fm_swflag:
        cmp     byte ptr [edi],0
        jne     fm_badsw
        mov     byte ptr [edi],1
        ; ...and every switch ends where its word does
fm_swend:
        call    fm_wordend
        jne     fm_badsw
        jmp     fm_sw

        ; /V ASKS FOR THE LABEL, which FORMAT does anyway, and /V:label
        ; gives it.  As MS-DOS 6.22 has it, measured (F51A, FM64): the
        ; label runs to the next blank or switch, or is in quotes; it is
        ; cut to 11 characters; one character a label cannot have is
        ; "Invalid Volume ID." there and then, before anything to the
        ; right of it is read, and on standard output; "/V:" alone is
        ; "Parameter format not correct", and a second /V is an invalid
        ; switch
fm_swv:
        cmp     byte ptr [vflag],0
        jne     fm_badsw
        mov     byte ptr [vflag],1
        call    fm_wordend
        je      fm_sw                   ; /V alone: the label is asked for
        cmp     byte ptr [esi],':'
        jne     fm_badsw                ; and /VX is not /V
        inc     esi
        dec     ecx
        call    fm_wordend
        je      fm_badfmt               ; "/V:" and nothing
        cmp     byte ptr [esi],'"'
        jne     fsv_word
        ; A LABEL IN QUOTES is what is between them, blanks and switch
        ; characters too, and the word ends at the closing quote
        ; ('/V:"AB CD"XY' is too many parameters, XY).  On a line with no
        ; closing quote the quote is dropped and the label runs to the
        ; end of the word, as 6.22 reads it: '/V:"AB CD' is the label AB
        ; and too many parameters, CD.  '/V:""' is no label, and none is
        ; asked for.
        inc     esi
        dec     ecx
        xor     eax,eax
fsv_find:
        cmp     eax,ecx
        jae     fsv_word
        cmp     byte ptr [esi+eax],0Dh
        je      fsv_word
        cmp     byte ptr [esi+eax],'"'
        je      fsv_closed
        inc     eax
        jmp     short fsv_find
fsv_closed:
        call    fsv_take                ; EAX characters at ESI
        inc     esi                     ; and the closing quote
        dec     ecx
        jmp     fm_sw
fsv_word:
        xor     eax,eax
        call    fm_wordlen              ; EAX = the label's length
        call    fsv_take
        jmp     fm_sw
fm_swstep:
        inc     esi
        dec     ecx
        jmp     fm_sw

;--- fsv_take - the EAX characters at ESI (ECX of the tail left) are
;--- /V:'s label: fm_chklabel's, and ESI and ECX past them.  A label
;--- with a character it cannot have does not come back (fm_badlbl).
fsv_take:
        push    ecx
        push    esi
        mov     ecx,eax
        call    fm_chklabel             ; -> lbl_name, lbl_len
        pop     esi
        pop     ecx
        jc      fm_badlbl
        add     esi,eax
        sub     ecx,eax
        mov     byte ptr [lbl_given],1
        ret

;--- fm_word - a word that is not a switch, at ESI (ECX left): the
;--- drive, if there is none yet - a letter and a colon, and nothing
;--- else in the word - and "Too many parameters" if there is.
fm_word:
        cmp     byte ptr [tgt_log],NO_DRIVE
        jne     fm_toomany
        xor     eax,eax
        call    fm_wordlen
        cmp     eax,2
        jne     fm_badword
        cmp     byte ptr [esi+1],':'
        jne     fm_badword
        mov     al,[esi]
        call    fm_upcase
        cmp     al,'A'
        jb      fm_badword
        cmp     al,'Z'
        ja      fm_badword
        mov     [warn_drv],al           ; the prompts name the drive
        mov     [ins_drv],al
        sub     al,'A'
        mov     [tgt_log],al
        add     esi,2
        sub     ecx,2
        jmp     fm_sw

;--- fm_needval - ESI at what follows a switch's letters (ECX left): the
;--- ':' and a value after it, as 6.22 wants them (measured, FM64).
;--- Nothing at all is "Required parameter missing" and the switch
;--- ("/F"), and a ':' with nothing after it "Parameter format not
;--- correct" ("/F:"); neither comes back.  /F: may leave the ':' out,
;--- as it always could here ("/F720"); /A: and /FS: may not
;--- (fm_needcolon: "/AX" is an invalid switch).  ESI and ECX past the
;--- ':'.  EAX lost.
fm_needcolon:
        call    fm_wordend
        je      fm_noval
        cmp     byte ptr [esi],':'
        jne     fm_badsw
        jmp     short fnv_colon
fm_needval:
        call    fm_wordend
        je      fm_noval
        cmp     byte ptr [esi],':'
        jne     fnv_out
fnv_colon:
        inc     esi
        dec     ecx
        call    fm_wordend
        je      fm_badfmt
fnv_out:
        ret

;--- fm_wordlen - ESI -> the tail, ECX bytes of it left, EAX = where in
;--- it to start looking -> EAX = where the word ends there: at the next
;--- blank, tab, CR or switch character, or the end of the tail.  Every
;--- other register kept.
fm_wordlen:
        push    ebx
fwl_lp:
        cmp     eax,ecx
        jae     fwl_out
        mov     bl,[esi+eax]
        cmp     bl,' '
        je      fwl_out
        cmp     bl,9
        je      fwl_out
        cmp     bl,0Dh
        je      fwl_out
        cmp     bl,'/'
        je      fwl_out
        inc     eax
        jmp     short fwl_lp
fwl_out:
        pop     ebx
        ret

;--- fm_wordend - ZF if ESI (ECX left) is where a word ends: a switch
;--- that has been read must end there.  EAX lost.
fm_wordend:
        xor     eax,eax
        call    fm_wordlen
        or      eax,eax
        ret

fm_argsdone:
        cmp     byte ptr [tgt_log],NO_DRIVE
        je      fm_nodrive
        mov     al,[quick]              ; /Q as asked, for every diskette:
        mov     [quick_sw],al           ; fmd_tracks may take it back
        ; /B WITH /S is taken here, as 6.22 takes it, and refused after
        ; the warning or the insert prompt (fm_bscheck)

;--- what is this letter? --------------------------------------------
; The line is all read before the drive is looked at, as on 6.22: "Q:
; /X" is the switch, "Q:" alone "Invalid drive specification" on
; standard error.
        movzx   edx,byte ptr [tgt_log]
        mov     edi,OFFSET drv_rec
        mov     eax,0F106h
        int     21h
        jc      fm_ebaddrv
        test    byte ptr [drv_rec+DRV_FLAGS],DRVF_PRESENT
        jz      fm_ebaddrv
        cmp     byte ptr [want_fs],FSW_EXFAT    ; a system on exFAT is one
        jne     fm_notexsys                     ; nothing here can boot
        cmp     byte ptr [sysit],0
        jne     fm_exsys
fm_notexsys:
        mov     al,[drv_rec+DRV_FLAGS]
        test    al,DRVF_FLOPPY
        jz      fm_fixed
        test    al,DRVF_DRIVER OR DRVF_IMAGE OR DRVF_CDROM
        jnz     fm_fixed
        mov     al,[drv_rec+DRV_BIOS]
        cmp     al,2
        jae     fm_fixed
        mov     [fd_bios],al
        mov     byte ptr [floppy],1
        jmp     fm_diskette

;=====================================================================
; Anything that is not a diskette drive
;=====================================================================
fm_fixed:
        ; /F: IS A DISKETTE's, and is refused after the warning
        ; (fm_proceed), as MS-DOS 6.22 refuses it

;--- the current drive cannot be pulled out from under itself --------
        mov     ah,19h
        int     21h
        cmp     al,[tgt_log]
        je      fm_iscur

;--- FAT type - which also proves the volume mounts ------------------
        mov     dl,[tgt_log]
        inc     dl                      ; F1h speaks 1-based drives
        mov     ax,0F101h
        int     21h
        jc      fm_freshhd              ; no BPB: nothing made on it yet?
        mov     [fat_kind],al

;--- the filesystem it is, and the one it is to be -------------------
; KEPT, the layout and the bad cluster marks with it, when nothing is
; asked for or what is asked for is what is there.  Anything else is a
; new volume laid over the partition from nothing, as one with no
; format at all gets: exFAT for /FS:EXFAT, FAT the right width for
; /FS:FAT or /FS:FAT32, and either for a cluster /A: asks for.
        cmp     al,F1T_EXFAT
        je      fm_isex
        mov     al,[want_fs]
        cmp     al,FSW_EXFAT
        je      fm_newex
        cmp     dword ptr [want_clus],0
        jne     fm_newfat
        or      al,al
        jz      fm_keep
        cmp     al,FSW_FAT32
        je      fm_want32
        cmp     byte ptr [fat_kind],32  ; FAT asked for: 12 or 16 is that
        jne     fm_keep
        jmp     fm_newfat
fm_want32:
        cmp     byte ptr [fat_kind],32
        je      fm_keep
        jmp     fm_newfat
fm_isex:
        mov     al,[want_fs]
        or      al,al
        jz      fm_reex
        cmp     al,FSW_EXFAT
        je      fm_reex
        jmp     fm_newfat

;--- the warning -----------------------------------------------------
fm_keep:
        call    fm_proceed
        mov     edx,OFFSET msg_chkhd
        call    fm_chkline

        call    fm_readbpb
        jc      fm_ioerr
        mov     ah,1                    ; "Verifying 20.14M", or what /Q
        mov     ecx,[g_totsec]          ; or /U makes of the word
        call    fm_hdline
        jmp     fm_reformat

;=====================================================================
; A USB disk with no format on it
;=====================================================================
fm_freshhd:
        ; A PARTITION WITH NOTHING ON IT IS MADE FROM NOTHING HERE, a
        ; hard disk's as well as a USB disk's.  It used to be the USB
        ; disk's alone, a hard disk's partition being FDISK's to lay out
        ; - but a GPT disk gets letters for partitions that are blank,
        ; whoever made them, and FORMAT is what a letter is given to.
        ; /Q has no format to reuse on one, and asks first (fh_clusok)
        mov     byte ptr [hd_blank],1
        test    byte ptr [drv_rec+DRV_FLAGS],DRVF_USB
        jz      fh_fixed

        ; is there a disk in the slot at all?
        movzx   edx,byte ptr [drv_rec+DRV_BIOS]
        sub     dl,USB_DRV0
        mov     edi,OFFSET fh_model
        mov     eax,(USBF_UNIT SHL 16) OR 0F124h
        int     21h
        jc      fm_notmnt
        test    al,USBUF_ATTACHED
        jz      fm_notready
        test    al,USBUF_NOTDISK
        jnz     fm_notmnt

        ; a disk the BIOS brought up, with a volume the boot gave a
        ; letter: that letter is the one to format, not this one
        mov     [fh_alias],ch
        or      ch,ch
        jz      fh_notalias
        mov     al,ch
        call    fh_letterof             ; -> AL = its first letter, or CF
        jc      fh_notalias
        add     al,'A'
        mov     [msg_isdrv_l],al
        mov     edx,OFFSET msg_isdrv
        jmp     fm_die
fh_notalias:
        jmp     short fh_where

;--- a volume with a filesystem, given a new one ---------------------
; (fm_fixed's decision).  The partition is all of it that is kept.
fm_reex:
        ; exFAT AGAIN: the cluster it had, unless /A: says otherwise
        cmp     dword ptr [want_clus],0
        jne     fm_newex
        mov     al,[drv_rec+DRV_BIOS]   ; by the disk's number, and into a
        mov     [fd_bios],al            ; buffer bigger than a sector: by the
        mov     ebx,dword ptr [drv_rec+DRV_START] ; a sector may be 4K
        mov     edi,[fat_work]
        call    fm_absrd
        jc      fm_newex
        mov     esi,[fat_work]
        mov     cl,[esi+XFB_BPSSH]
        add     cl,[esi+XFB_SPCSH]
        cmp     cl,25
        ja      fm_newex
        mov     eax,1
        shl     eax,cl
        mov     [want_clus],eax
fm_newex:
        mov     byte ptr [want_fs],FSW_EXFAT
        cmp     byte ptr [sysit],0      ; nothing boots from exFAT here
        jne     fm_exsys
fm_newfat:
fh_fixed:
        ; a disk the kernel reaches by number, and a partition of known
        ; size: not a file, not a driver's, not a CD
        test    byte ptr [drv_rec+DRV_FLAGS],DRVF_DRIVER OR DRVF_IMAGE OR DRVF_CDROM
        jnz     fm_nochange
        mov     byte ptr [fh_alias],0

        ; where the volume is: the failed mount placed the letter on the
        ; disk that is there (usb_locate), and the row says where
fh_where:
        movzx   edx,byte ptr [tgt_log]
        mov     edi,OFFSET drv_rec
        mov     eax,0F106h
        int     21h
        jc      fm_notmnt
        mov     eax,dword ptr [drv_rec+DRV_SECS]
        or      eax,eax
        jz      fm_notmnt
        mov     [fh_len],eax
        mov     eax,dword ptr [drv_rec+DRV_START]
        mov     [fh_start],eax
        mov     [raw_base],eax
        mov     al,[drv_rec+DRV_BIOS]
        mov     [fd_bios],al

        ; the disk's geometry, for the BPB - asked under the number the
        ; kernel reports the disk by, which for one the BIOS brought up
        ; is the BIOS's number (21h/F1h AL=0Ch hides the USB one)
        movzx   edx,al
        cmp     byte ptr [fh_alias],0
        je      fh_geoown
        movzx   edx,byte ptr [fh_alias]
fh_geoown:
        mov     edi,OFFSET fh_dsk
        mov     eax,0F10Ch
        int     21h
        jc      fm_notmnt

;--- the warning, as for any volume with data on it ------------------
        ; /A: PAST 32K IS FOR exFAT ALONE (fm_cluster takes up to 32M for
        ; it): a FAT volume is refused with /A:'s own message, before the
        ; warning, and not with "No FAT layout fits" after it
        cmp     byte ptr [want_fs],FSW_EXFAT
        je      fh_clusok
        cmp     dword ptr [want_clus],32 * 1024
        ja      fm_badclus
fh_clusok:
        call    fm_proceed

        ; /Q, AND /Q /U, ON A PARTITION WITH NO FORMAT: MS-DOS 6.22's
        ; question under the warning, a blank line between, as a
        ; diskette with none gets it (fmd_tracks).  N ends FORMAT with
        ; errorlevel 5; Y puts /Q aside, and the volume is made and
        ; every sector read back, as 6.22 does, measured (FM64:
        ; run\h2-622 F0, F1, G0, G1, H1; fr1-622, fr3-622)
        cmp     byte ptr [hd_blank],0
        je      fh_asked
        cmp     byte ptr [quick],0
        je      fh_asked
        call    fm_crlf
        call    fm_askuncond
fh_asked:

;--- the layout, and the sectors that make it a volume ---------------
        cmp     byte ptr [want_fs],FSW_EXFAT
        je      fm_exfat
        call    fh_layout
        jc      fm_nofit
        xor     ah,ah                   ; "Formatting 5.51M", or
        mov     ecx,[g_totsec]          ; "QuickFormatting 5.51M"
        call    fm_hdline
        mov     byte ptr [raw_io],1
        call    fh_boot
        xor     edx,edx
        mov     ecx,1
        mov     ebx,[boot_sec]
        call    sec_write
        jc      fm_ioerr
        cmp     byte ptr [fat_kind],32
        jne     fh_nobackup
        mov     edx,[g_bkboot]          ; FAT32 keeps a spare boot sector
        mov     ecx,1
        mov     ebx,[boot_sec]
        call    sec_write
        jc      fm_ioerr
fh_nobackup:
        call    fh_fats
        jc      fm_ioerr
        call    fm_fattype              ; and the partition table says so

;--- a volume now: the kernel mounts it and the ordinary job goes on -
        mov     dl,[tgt_log]
        inc     dl
        mov     ax,0F102h
        int     21h
        jc      fm_ioerr
        mov     byte ptr [raw_io],0
        mov     byte ptr [fresh_hd],1
        jmp     fm_reformat

fm_notready:
        mov     edx,OFFSET msg_notrdy
        jmp     fm_die
fm_nofit:
        mov     edx,OFFSET msg_nofit
        cmp     byte ptr [fh_under32],0
        je      fm_die
        mov     edx,OFFSET msg_under32
        jmp     fm_die

;---------------------------------------------------------------------
; fh_layout - g_* for a volume of [fh_len] sectors, from nothing:
;             the width /FS: names, or else the one the partition's
;             type byte names; FAT12 where FAT16 would have too few
;             clusters, which without /A: is every volume of 32,680
;             sectors or less; and the cluster size Microsoft's FORMAT would
;             have chosen for that size and width, with a FAT12 FAT as
;             long as MS-DOS 6.22 makes it (fnw_spf12) and a FAT16 or
;             FAT32 FAT the least that holds every cluster (fnw_spf),
;             the same as 6.22's FAT16 FAT except where 6.22's is
;             short.  CF if no layout fits.
;
; THE TYPE BYTE IS FDISK'S ANSWER TO "FAT16 OR FAT32?", and FORMAT
; keeps to it: 0Bh or 0Ch is FAT32, and every other type - 01h, 04h,
; 06h, 0Eh, a GPT entry, a disk with no table - is FAT16 up to the 2GB
; FAT16 can hold and FAT32 past that.  FAT32 IS NOT MADE BELOW 512MB
; (FAT32_MINSECS): a FAT32 type on a smaller partition gets FAT16
; rather than no format at all, and the type is put right after
; (fm_fattype); /FS:FAT32 on one is refused with the reason.
;---------------------------------------------------------------------
FH_FAT16MIN     EQU     4085            ; clusters: fewer is FAT12
FH_FAT16MAX     EQU     4193536         ; sectors: 65524 clusters of 32K,
                                        ; where FAT16 stops

fh_layout:
        pushad
        mov     byte ptr [fh_bytype],0
        mov     byte ptr [fh_under32],0
        cmp     byte ptr [want_fs],0
        jne     fhl_start
        mov     byte ptr [fh_bytype],FSW_FAT    ; the type byte decides
        call    fm_gettype              ; -> AL
        cmp     al,PT_FAT32
        je      fhl_type32
        cmp     al,PT_FAT32L
        je      fhl_type32
        cmp     dword ptr [fh_len],FH_FAT16MAX
        jbe     fhl_start
fhl_type32:
        mov     byte ptr [fh_bytype],FSW_FAT32
fhl_start:
        mov     dword ptr [g_nfats],2
        mov     byte ptr [g_media],0F8h
        mov     dword ptr [g_rootclus],0
        mov     dword ptr [g_fsinfo],0
        mov     dword ptr [g_bkboot],0
        movzx   eax,word ptr [fh_dsk+DSK_SPT]
        or      eax,eax
        jnz     fhl_spt
        mov     eax,63
fhl_spt:
        mov     [g_spt],eax
        movzx   eax,word ptr [fh_dsk+DSK_HEADS]
        or      eax,eax
        jnz     fhl_heads
        mov     eax,255
fhl_heads:
        mov     [g_heads],eax
        mov     eax,[fh_len]
        mov     [g_totsec],eax
        cmp     byte ptr [want_fs],FSW_FAT32    ; /FS: decides, if it was
        je      fhl_32                          ; given; the type byte if
        cmp     byte ptr [fh_bytype],FSW_FAT32  ; not
        je      fhl_32
fhl_16:

        ; FAT16, unless the clusters come out too few
        mov     dword ptr [g_rsvd],1
        mov     dword ptr [g_rootent],512
        mov     esi,OFFSET fnw_tab16
        call    fh_spcfor               ; -> ECX = sectors a cluster
        mov     [g_spc],ecx
        mov     eax,[fh_len]
        sub     eax,1 + 32              ; the boot sector and the root
        jbe     fhl_12
        mov     ebx,eax
        xor     edx,edx
        div     ecx                     ; EAX = clusters, near enough
        cmp     eax,FH_FAT16MIN
        jb      fhl_12
        mov     byte ptr [fat_kind],16
        mov     eax,ebx
        mov     ebx,4                   ; four half-bytes to an entry
        call    fnw_spf                 ; the least FAT that holds them
        mov     [g_spf],eax
        jmp     fhl_derive
fhl_12:
        mov     byte ptr [fat_kind],12
        mov     eax,[fh_len]
        call    fnw_spf12               ; the FAT as long as 6.22 makes it
        mov     [g_spf],eax
        jmp     fhl_derive

fhl_32:
        mov     byte ptr [fat_kind],32
        cmp     dword ptr [fh_len],FAT32_MINSECS ; FAT32 is not made below
        jb      fhl_no32                         ; 512MB
        mov     dword ptr [g_rsvd],32
        mov     dword ptr [g_rootent],0
        mov     dword ptr [g_rootclus],2
        mov     dword ptr [g_fsinfo],1
        mov     dword ptr [g_bkboot],6
        mov     esi,OFFSET fnw_tab32
        call    fh_spcfor
        mov     [g_spc],ecx
        mov     eax,[fh_len]
        sub     eax,32
        mov     ebx,8                   ; eight half-bytes to an entry
        call    fnw_spf                 ; the least FAT that holds them
        mov     [g_spf],eax

fhl_derive:
        cmp     dword ptr [g_spc],64    ; 32K is the most FAT clusters are
        ja      fhl_no                  ; here (fh_clusok has refused more)
        call    fm_derive               ; rootstart, datastart, totclus
        mov     eax,[g_totclus]
        cmp     byte ptr [fat_kind],12
        je      fhl_ck12
        cmp     byte ptr [fat_kind],16
        je      fhl_ck16
        cmp     eax,65525               ; FAT32: at least this many
        jb      fhl_no
        cmp     eax,0FFFFFF5h           ; and no more than 28 bits number
        ja      fhl_no
        jmp     short fhl_ok
fhl_ck16:
        cmp     eax,FH_FAT16MIN
        jb      fhl_no
        cmp     eax,65524
        ja      fhl_no
        jmp     short fhl_ok
fhl_ck12:
        cmp     eax,4084
        ja      fhl_no
        or      eax,eax                 ; one cluster is a volume: 6.22
        jz      fhl_no                  ; makes one of five
fhl_ok:
        popad
        clc
        ret
fhl_no32:
        mov     byte ptr [fh_under32],1 ; /FS:FAT32 is told why
fhl_no:
        ; FAT32 BY THE TYPE BYTE and too small for FAT32: FAT16 instead,
        ; from the top, so that nothing FAT32 set up is left behind
        cmp     byte ptr [fh_bytype],FSW_FAT32
        jne     fhl_none
        cmp     byte ptr [fat_kind],32
        jne     fhl_none
        cmp     dword ptr [fh_len],FH_FAT16MAX
        ja      fhl_none
        mov     byte ptr [fh_bytype],FSW_FAT
        mov     byte ptr [fh_under32],0
        jmp     fhl_start
fhl_none:
        popad
        stc
        ret

;--- fh_spcfor - ESI -> fnw_tab16 or fnw_tab32 -> ECX = sectors a
;--- cluster for [fh_len] - or what /A: asked for
fh_spcfor:
        push    eax
        mov     ecx,[want_clus]
        shr     ecx,9
        jnz     fhs_out
        mov     eax,[fh_len]
        call    fnw_spcfor
fhs_out:
        pop     eax
        ret

; the tables and their lookup: FDISK's Format takes the same file
        INCLUDE FATNEW.INC

;--- fm_bootbase - the boot sector at [boot_sec] begun: zeroed, the
;--- FAT12 stub copied in, and the BPB fields every kind of volume
;--- shares (bytes a sector, sectors a cluster, reserved sectors, FATs,
;--- root entries, media, sectors a track, heads).  -> EDI = [boot_sec];
;--- EAX, ECX and ESI lost.  fh_boot and fd_newboot.
fm_bootbase:
        mov     edi,[boot_sec]
        push    edi
        xor     eax,eax
        mov     ecx,128
        rep     stosd
        pop     edi
        mov     esi,OFFSET boot_stub
        mov     ecx,BOOT_STUBLEN
        rep     movsb
        mov     edi,[boot_sec]
        mov     word ptr [edi+0Bh],512
        mov     eax,[g_spc]
        mov     [edi+0Dh],al
        mov     eax,[g_rsvd]
        mov     [edi+0Eh],ax
        mov     eax,[g_nfats]
        mov     [edi+10h],al
        mov     eax,[g_rootent]
        mov     [edi+11h],ax
        mov     al,[g_media]
        mov     [edi+15h],al
        mov     eax,[g_spt]
        mov     [edi+18h],ax
        mov     eax,[g_heads]
        mov     [edi+1Ah],ax
        ret

;--- fm_getlabel - the label /V: gave, or else one asked for and typed,
;--- in lbl_name and lbl_len.  ZF if there is none.  A typed label with
;--- a character a label cannot have is refused and asked for again,
;--- as MS-DOS 6.22 does.  NO QUESTION - the label given by /V:label,
;--- or none at all for 160K or 320K by /F: (fd_eight) - leaves the
;--- blank line that is above the question, so that two stand between
;--- "Format complete." (or the system's line) and the numbers, as 6.22
;--- has them on every size and on a hard disk (measured, FM64:
;--- run\w6v622, w6h622, w5a622 A01).  EAX, ECX, EDX, ESI and EDI lost.
;--- The FAT path and the exFAT path.
fm_getlabel:
        cmp     byte ptr [fd_eight],0
        je      fgl_given
        mov     byte ptr [lbl_len],0
        jmp     short fgl_skip
fgl_given:
        cmp     byte ptr [lbl_given],0
        je      fgl_ask
fgl_skip:
        call    fm_crlf
        jmp     short fgl_have
fgl_ask:
        mov     edx,OFFSET msg_label
        call    puts
        mov     al,LBL_ROOM             ; as long a line as 6.22 takes, so
        call    fm_readline             ; that all of it is seen typed
        mov     esi,OFFSET line_in + 2
        movzx   ecx,byte ptr [line_in+1]
        call    fm_chklabel
        jnc     fgl_have
        mov     edx,OFFSET msg_badlbl
        call    puts
        jmp     short fgl_ask
fgl_have:
        cmp     byte ptr [lbl_len],0
        ret

;--- fm_chklabel - ECX characters at ESI as a label: leading blanks
;--- skipped, every character checked, the first 11 kept in lbl_name,
;--- blank-padded, and lbl_len the length without trailing blanks.  The
;--- case is kept: the FAT path makes it upper case as it writes it.
;--- CF, and nothing changed, if a character is one a label cannot have
;--- (lbl_bad, as LABEL.EXE's).  Registers kept.
fm_chklabel:
        pushad
fkl_lead:
        or      ecx,ecx
        jz      fkl_scan
        cmp     byte ptr [esi],' '
        jne     fkl_scan
        inc     esi
        dec     ecx
        jmp     short fkl_lead
fkl_scan:
        mov     ebx,esi
        mov     edx,ecx
        mov     ebp,ecx                 ; EBP = the length past the blanks
fkl_ch:
        or      edx,edx
        jz      fkl_good
        mov     al,[ebx]
        cmp     al,' '
        jb      fkl_bad
        mov     edi,OFFSET lbl_bad
        mov     ecx,LBL_BADLEN
        repne   scasb
        je      fkl_bad
        inc     ebx
        dec     edx
        jmp     short fkl_ch
fkl_bad:
        popad
        stc
        ret
fkl_good:
        mov     ecx,ebp
        cmp     ecx,11
        jbe     fkl_cnt
        mov     ecx,11
fkl_cnt:
        mov     edi,OFFSET lbl_name
        push    ecx
        mov     ecx,11
        mov     al,' '
        rep     stosb
        pop     ecx
        mov     edi,OFFSET lbl_name
        rep     movsb
        mov     ecx,11
fkl_trim:
        cmp     byte ptr [lbl_name+ecx-1],' '
        jne     fkl_len
        loop    fkl_trim
fkl_len:
        mov     [lbl_len],cl
        popad
        clc
        ret

;---------------------------------------------------------------------
; fh_boot - a boot sector for the volume in g_*, in boot_sec, out of
;           boot_stub: the same code and message as a diskette's, which
;           boots nothing and says so until SYS puts a system on.
;
; FAT32's BPB runs on to 52h where FAT12's and FAT16's stop at 24h,
; so for FAT32 the extended fields and the code move 1Ch further on,
; the jump at the front says where, and the one address the code
; holds - its message's - moves with it.
;---------------------------------------------------------------------
FH_EXT12        EQU     24h             ; the extended fields: drive, 29h,
FH_EXT32        EQU     40h             ; serial, label, the width's name
FH_SIOFF        EQU     1Ah + 0Ch       ; the message address in the code,
                                        ; past the extended fields: see
                                        ; boot_stub's mov si

fh_boot:
        pushad
        call    fm_bootbase             ; the FAT12 sector, to begin with
        mov     eax,[fh_start]
        mov     [edi+1Ch],eax           ; hidden sectors: the start
        mov     eax,[g_totsec]
        cmp     byte ptr [fat_kind],32
        je      fhb_tot32
        cmp     eax,10000h
        jae     fhb_tot32
        mov     [edi+13h],ax
        jmp     short fhb_spf
fhb_tot32:
        mov     [edi+20h],eax
fhb_spf:
        mov     ebx,FH_EXT12
        mov     eax,[g_spf]
        cmp     byte ptr [fat_kind],32
        je      fhb_32
        mov     [edi+16h],ax
        cmp     byte ptr [fat_kind],16
        jne     fhb_ext
        mov     dword ptr [edi+36h],'1TAF'     ; 'FAT16   ' (a dword holds
        mov     dword ptr [edi+3Ah],'   6'     ; four: five made 'FAT616')
        jmp     short fhb_ext
fhb_32:
        ; the fields past 24h, and everything from there moved up
        push    esi
        mov     esi,OFFSET boot_stub + FH_EXT12
        lea     edi,[edi+FH_EXT32]
        mov     ecx,BOOT_STUBLEN - FH_EXT12
        rep     movsb
        pop     esi
        mov     edi,[boot_sec]
        mov     byte ptr [edi+1],FH_EXT32 + 1Ah - 2     ; the jump
        add     word ptr [edi+FH_EXT32+FH_SIOFF],FH_EXT32 - FH_EXT12
        mov     [edi+24h],eax           ; sectors a FAT
        mov     word ptr [edi+28h],0    ; flags
        mov     word ptr [edi+2Ah],0    ; version
        mov     dword ptr [edi+34h],0   ; 34h-3Fh are reserved, and still
        mov     dword ptr [edi+38h],0   ; held the stub's 'FAT12' and code
        mov     dword ptr [edi+3Ch],0
        mov     eax,[g_rootclus]
        mov     [edi+2Ch],eax
        mov     eax,[g_fsinfo]
        mov     [edi+30h],ax
        mov     eax,[g_bkboot]
        mov     [edi+32h],ax
        mov     ebx,FH_EXT32
        mov     dword ptr [edi+ebx+12h],'3TAF'   ; 'FAT32   '
        mov     dword ptr [edi+ebx+16h],'   2'
fhb_ext:
        mov     byte ptr [edi+ebx],80h  ; a hard disk
        ; the serial number: the clock, as fd_newboot takes it
        call    fm_serial               ; -> EAX; EBX is kept
        mov     edi,[boot_sec]
        mov     [edi+ebx+3],eax
        mov     word ptr [edi+1FEh],0AA55h
        popad
        ret

;---------------------------------------------------------------------
; fh_fats - the first sector of each FAT: the media byte and the end
;           marks, and nothing else.  The rest of each FAT is whatever
;           the disk held, and fm_build writes every entry afresh once
;           the kernel has mounted the volume.  CF on I/O error.
;---------------------------------------------------------------------
fh_fats:
        pushad
        mov     edi,[fat_work]
        push    edi
        xor     eax,eax
        mov     ecx,128
        rep     stosd
        pop     edi
        mov     al,[g_media]
        mov     [edi],al
        mov     byte ptr [edi+1],0FFh
        mov     byte ptr [edi+2],0FFh
        cmp     byte ptr [fat_kind],12
        je      fhf_marked
        mov     byte ptr [edi+3],0FFh
        cmp     byte ptr [fat_kind],16
        je      fhf_marked
        mov     byte ptr [edi+3],0Fh
        mov     dword ptr [edi+4],0FFFFFFFh
fhf_marked:
        xor     ebp,ebp                 ; EBP = the copy
fhf_copy:
        mov     edx,[g_spf]
        imul    edx,ebp
        add     edx,[g_rsvd]
        mov     ebx,[fat_work]
        mov     ecx,1
        call    sec_write
        jc      fhf_fail
        inc     ebp
        cmp     ebp,[g_nfats]
        jb      fhf_copy
        popad
        clc
        ret
fhf_fail:
        popad
        stc
        ret

;=====================================================================
; A diskette
;=====================================================================
fm_diskette:
        cmp     byte ptr [want_fs],FSW_FAT32    ; a diskette is FAT12, and
        jae     fm_fsdisk                       ; /A: has nothing to say
        cmp     dword ptr [want_clus],0         ; about one
        jne     fm_fsdisk
        mov     edx,OFFSET msg_insert
        call    puts
        call    fm_answer               ; ENTER, or a line ended by it
        ; A BLANK LINE UNDER THE ANSWER, whatever comes next, as MS-DOS
        ; 6.22 leaves one (measured, FM64: run\rd622, 622-T2, 622-E4)
        call    fm_crlf
        mov     edx,OFFSET msg_compatd
        call    fm_bscheck              ; /B with /S stops here

        ; 160K AND 320K, ASKED FOR ON THE COMMAND LINE (/F:160, /F:320:
        ; eight sectors a track, the first DOS's diskettes), GET NO LABEL
        ; AND NO SERIAL NUMBER, as MS-DOS 6.22 makes them: no label
        ; question, no "Volume Serial Number" line, and a boot sector
        ; with no extended BPB unless /S is to make the disk boot
        ; (fd_newboot, fm_newserial).  /V, with a label or without, ends
        ; FORMAT once the drive is known to make the size (fmd_can),
        ; errorlevel 4, no other diskette offered.  A diskette of that
        ; size formatted with no /F: is not one of them: it is asked for
        ; a label like any other.  Measured, FM64: run\w5a622, w5b622,
        ; w5d622, w5e622, w5n622
        mov     byte ptr [fd_eight],0
        movzx   eax,byte ptr [fsize]
        cmp     al,NO_SIZE
        je      fmd_sized
        imul    eax,eax,FS_LEN
        cmp     byte ptr [fd_sizes+eax+FS_SPT],8
        jne     fmd_sized
        mov     byte ptr [fd_eight],1
fmd_sized:
        mov     byte ptr [io_crit],NO_CRIT      ; this diskette's failures

        ; what the drive is
        movzx   edx,byte ptr [fd_bios]
        mov     eax,(FDF_TYPE SHL 16) OR 0F114h
        int     21h
        jc      fm_baddrv
        mov     [fd_type],bl

        ; what is in it.  The remount is for the disk that was just
        ; put in: the kernel has not been told that it is a different
        ; one, and the answer wanted is about this one
        mov     dl,[tgt_log]
        inc     dl
        mov     ax,0F102h
        int     21h
        jc      fmd_blank
        mov     dl,[tgt_log]
        inc     dl
        mov     ax,0F101h
        int     21h
        jc      fmd_blank
        mov     [fat_kind],al
        call    fm_readbpb
        jc      fmd_blank
        call    fd_which                ; AL = its row in fd_sizes
        jc      fmd_blank
        mov     [fd_have],al
        mov     byte ptr [has_fs],1
fmd_blank:

        ; what is wanted: /F:, or what is there, or what the drive is
        mov     al,[fsize]
        cmp     al,NO_SIZE
        jne     fmd_want
        mov     al,[fd_have]
        cmp     byte ptr [has_fs],0
        jne     fmd_want
        movzx   eax,byte ptr [fd_type]
        mov     al,[fd_default+eax]
fmd_want:
        mov     [fd_want],al

        movzx   esi,byte ptr [fd_want]
        imul    esi,FS_LEN
        add     esi,OFFSET fd_sizes
        mov     [fd_row],esi

        ; ...and whether this drive can make one.  NOT, AS MS-DOS 6.22
        ; REFUSES IT (measured, FM64: run\622-N2, T1-T5): a diskette of
        ; the other kind, 5.25" on a 3.5" drive or the other way about,
        ; is "Parameters not compatible." and "Format terminated."; one
        ; of the drive's own kind that is more than the drive can lay
        ; down (2.88M on a 1.44M drive) is "Parameters not supported."
        ; under the line that names it.  Errorlevel 4, and no other
        ; diskette offered, both ways.  The same rule for the drives
        ; QEMU cannot make, 360K and 720K: a size of the drive's kind
        ; larger than the drive's own is not supported (1.2M in a 360K
        ; drive; 1.44M, 1.68M and 2.88M in a 720K one), the other kind
        ; is not compatible
        movzx   ecx,byte ptr [fd_want]
        movzx   eax,byte ptr [fd_type]
        movzx   eax,word ptr [fd_can+eax*2]
        bt      eax,ecx
        jc      fmd_can
        mov     eax,ROWS_525
        cmp     byte ptr [fd_type],FDT_720
        jb      fmd_family
        mov     eax,ROWS_35
fmd_family:
        bt      eax,ecx
        jnc     fm_compat               ; the other kind of diskette
        mov     edx,OFFSET msg_chkfmt
        call    fm_chkline
        mov     edx,OFFSET msg_formatting
        call    puts
        call    fd_sayname
        jmp     fm_nosupp
fmd_can:
        ; /V WITH /F:160 OR /F:320, refused here: after the drive's own
        ; refusal, which 6.22 gives first (measured, FM64: run\w5n622,
        ; a 1.44M drive), and before "Checking existing disk format.",
        ; which 6.22 does not print then (run\w5a622 A05)
        mov     al,[fd_eight]
        and     al,[vflag]
        mov     edx,OFFSET msg_lbl8
        jnz     fm_terminate
        mov     edx,OFFSET msg_chkfmt
        call    fm_chkline

        ; every track, if the format that is there will not do
        cmp     byte ptr [has_fs],0
        je      fmd_tracks
        mov     al,[fd_want]
        cmp     al,[fd_have]
        jne     fmd_tracks
        cmp     byte ptr [uncond],0
        je      fmd_reuse
        cmp     byte ptr [quick],0
        je      fmd_tracks
fmd_reuse:
        mov     ah,1                    ; "Verifying 1.44M", or under /Q
        call    fm_sayword              ; "QuickFormatting 1.44M"
        call    fd_sayname
        jmp     fm_reformat

fmd_tracks:
        cmp     byte ptr [quick],0
        je      fmd_notq
        cmp     byte ptr [has_fs],0
        jne     fmd_resize
        ; /Q AND NO FORMAT THAT READS: MS-DOS 6.22's question, and any
        ; answer but Y ends FORMAT with errorlevel 5, no other diskette
        ; offered (measured, FM64: run\622-Q1, Q1n, E1)
        call    fm_askuncond
        jmp     short fmd_notq
fmd_resize:                             ; /Q, and a format of another size
        mov     edx,OFFSET msg_noquick
        call    puts
fmd_full:
        mov     byte ptr [quick],0
fmd_notq:
        mov     edx,OFFSET msg_formatting
        call    puts
        call    fd_sayname
        jmp     fd_lowlevel

;=====================================================================
; fd_lowlevel - every track of the diskette, and then a filesystem
;               from fd_row.
;=====================================================================
fd_lowlevel:
        mov     byte ptr [raw_io],1
        mov     byte ptr [fresh],1
        mov     esi,[fd_row]

        movzx   edx,byte ptr [fd_bios]
        mov     cl,[esi+FS_SPT]
        mov     ch,[esi+FS_CYLS]
        movzx   ebx,byte ptr [esi+FS_MEDIUM]
        mov     eax,(FDF_BEGIN SHL 16) OR 0F114h
        int     21h
        mov     bl,al                   ; the BIOS's status, if it failed
        jc      fdl_failed

        movzx   eax,byte ptr [esi+FS_CYLS]
        movzx   ebx,byte ptr [esi+FS_HEADS]
        imul    eax,ebx
        mov     [v_total],eax           ; in tracks, this time
        mov     dword ptr [v_done],0
        mov     byte ptr [v_pct],0FFh

        xor     ebp,ebp                 ; EBP = the track, counting both
fdl_track:                              ; sides
        cmp     ebp,[v_total]
        jae     fdl_done
        mov     esi,[fd_row]
        mov     eax,ebp
        xor     edx,edx
        movzx   ebx,byte ptr [esi+FS_HEADS]
        div     ebx                     ; EAX = cylinder, EDX = head
        mov     ch,al
        mov     dh,dl
        mov     dl,[fd_bios]
        mov     cl,[esi+FS_SPT]
        push    eax
        mov     eax,(FDF_TRACK SHL 16) OR 0F114h
        int     21h
        mov     ebx,eax                 ; BL = the BIOS's status
        pop     eax
        jnc     fdl_next

        cmp     bl,03h                  ; write protected
        je      fdl_stop
        cmp     bl,80h                  ; the drive is empty
        je      fdl_stop
        or      eax,eax
        jz      fdl_track0              ; the system area is on cylinder 0
        bts     dword ptr [bad_tracks],ebp
fdl_next:
        inc     ebp
        mov     [v_done],ebp
        call    fm_percent
        jmp     fdl_track

fdl_done:
        call    fm_wipepct
        call    fdl_end

        ; the block layer is told what the disk now is, because the
        ; sectors that follow are addressed by number
        mov     esi,[fd_row]
        movzx   edx,byte ptr [esi+FS_HEADS]
        shl     edx,8
        mov     dl,[fd_bios]            ; DL = drive.  The heads go in
        movzx   ecx,byte ptr [esi+FS_SPT]
        movzx   ebx,word ptr [esi+FS_TOTAL]
        call    fd_setgeo
        jc      fm_ioerr

        call    fd_newbpb
        call    fd_newboot
        xor     edx,edx
        mov     ecx,1
        mov     ebx,[boot_sec]
        call    sec_write
        jc      fm_track0
        jmp     fm_build

fdl_stop:
        push    ebx
        call    fm_wipepct
        call    fdl_end
        pop     ebx
fdl_failed:
        mov     edx,OFFSET msg_wprot
        cmp     bl,03h
        je      fm_fdfail
        mov     edx,OFFSET msg_notrdy
        cmp     bl,80h
        je      fm_fdfail
        cmp     bl,0Ch                  ; the BIOS has no such medium for
        je      fm_nosupp               ; the drive
        jmp     fm_ioerr
fdl_track0:
        call    fm_wipepct
        call    fdl_end
fm_track0:
        mov     edx,OFFSET msg_track0   ; ...or the boot sector would not
        call    fm_iomsg                ; go on: write protected, perhaps
        jmp     fm_fdfail

fdl_end:
        movzx   edx,byte ptr [fd_bios]
        mov     eax,(FDF_END SHL 16) OR 0F114h
        int     21h
        ret

;---------------------------------------------------------------------
; fd_setgeo - DL = drive, DH = heads, CL = sectors a track, EBX =
;             sectors in all.  The call wants the heads in DX and the
;             drive in DL, and cannot have both: the kernel takes the
;             drive from DL and the heads from the byte above it.
;---------------------------------------------------------------------
fd_setgeo:
        mov     eax,(FDF_SETGEO SHL 16) OR 0F114h
        int     21h
        ret

;=====================================================================
; fm_reformat - the volume has a format and keeps it.  g_* are set.
;=====================================================================
fm_reformat:
        mov     byte ptr [raw_io],0
        mov     byte ptr [fresh],0
        ; fall into

;=====================================================================
; fm_build - FATs, root directory, surface check, label.  The geometry
;            is in g_*, and sec_read and sec_write know the way.
;=====================================================================
fm_build:
        ; WHOSE MARKS ARE KEPT.  /C says test them, /U says trust
        ; nothing - except that a quick format tests nothing either,
        ; so under /Q the marks are all there is, and /U alone does
        ; not throw them away
        mov     byte ptr [keepmarks],1
        cmp     byte ptr [retest],0
        jne     fmb_nokeep
        cmp     byte ptr [uncond],0
        je      fmb_keepset
        cmp     byte ptr [quick],0
        jne     fmb_keepset
fmb_nokeep:
        mov     byte ptr [keepmarks],0
fmb_keepset:
        cmp     byte ptr [fresh_hd],0   ; a volume made from nothing has
        je      fmb_marksdone           ; no marks, whatever its sectors
        mov     byte ptr [keepmarks],0  ; happen to hold
fmb_marksdone:

        cmp     byte ptr [fresh],0
        jne     fmb_fresh
        call    fat_carry
        jc      fm_ioerr
        jmp     short fmb_fatsdone
fmb_fresh:
        call    fat_fresh
        jc      fm_ioerr
fmb_fatsdone:

        cmp     byte ptr [fat_kind],32  ; FAT32: the root cluster is a
        jne     fmf_done                ; one-cluster chain
        mov     eax,[g_rootclus]
        mov     ebx,0FFFFFFFh
        call    mark_fat
        jc      fm_ioerr
fmf_done:

;=====================================================================
; Fresh root directory
;=====================================================================
        cmp     byte ptr [fat_kind],32
        je      fmr_32
        mov     eax,[g_rootstart]
        mov     ecx,[g_rootsecs]
        call    zero_range
        jc      fm_ioerr
        jmp     fmr_done
fmr_32:
        call    root32_lba
        mov     ecx,[g_spc]
        call    zero_range
        jc      fm_ioerr

        ; and a fresh FSInfo, plus the backup copy the layout keeps
        mov     edi,[fat_work]
        push    edi
        mov     ecx,128
        xor     eax,eax
        rep     stosd
        pop     edi
        mov     dword ptr [edi],41615252h       ; "RRaA"
        mov     dword ptr [edi+1E4h],61417272h  ; "rrAa"
        mov     eax,[g_totclus]
        dec     eax                             ; the root took one
        sub     eax,[v_bad]                     ; and the marks the rest
        mov     [edi+1E8h],eax                  ; free clusters
        mov     eax,[g_rootclus]
        inc     eax
        mov     [edi+1ECh],eax                  ; next-free hint
        mov     dword ptr [edi+1FCh],0AA550000h
        mov     edx,[g_fsinfo]
        mov     ebx,[fat_work]
        mov     ecx,1
        call    sec_write
        jc      fm_ioerr
        mov     edx,[g_bkboot]
        or      edx,edx
        jz      fmr_done
        add     edx,[g_fsinfo]                  ; the mirrored copy
        mov     ebx,[fat_work]
        mov     ecx,1
        call    sec_write
        jc      fm_ioerr
fmr_done:

;=====================================================================
; The verify pass - every data sector is read and the bad ones'
; clusters marked in the fresh FAT.  /Q skips it, and so does a
; diskette whose tracks were each read back as they were formatted.
;=====================================================================
        cmp     byte ptr [quick],0
        jne     fm_label
        cmp     byte ptr [fresh],0
        jne     fm_label

        mov     eax,[g_totsec]
        sub     eax,[g_datastart]
        mov     [v_total],eax
        mov     dword ptr [v_done],0
        mov     byte ptr [v_pct],0FFh
        mov     edx,[g_datastart]
fmv_lp:
        mov     eax,[v_total]
        sub     eax,[v_done]
        jz      fmv_end
        mov     ecx,CHUNK_SECS
        cmp     eax,ecx
        jae     fmv_have
        mov     ecx,eax
fmv_have:
        mov     ebx,[chunk_buf]
        call    sec_read
        jnc     fmv_good
        call    verify_hard             ; sector by sector, marking
        jc      fm_ioerr
fmv_good:
        add     edx,ecx
        add     [v_done],ecx
        call    fm_percent
        jmp     fmv_lp
fmv_end:
        call    fm_wipepct

;=====================================================================
; Tell the kernel; then the system, the label and the report, in
; MS-DOS 6.22's order, measured: "Format complete", what /S puts on,
; the label asked for, and the numbers.
;=====================================================================
fm_label:
fm_finish:
        call    fm_newserial            ; a kept boot sector's new number
        jc      fm_ioerr
        call    fm_remount              ; fresh BPB, caches discarded,
        jc      fm_ioerr                ; cwd at the root
        mov     edx,OFFSET msg_done
        call    puts

        ; FORMAT's OWN numbers, not 21h/36h's: that call reports
        ; clusters in a 16-bit register, so it saturates at 65535 and
        ; would call this 40MB volume a 32MB one.  The program that
        ; just laid the volume out knows the truth exactly.
        mov     eax,[g_spc]
        shl     eax,9                   ; * 512 bytes per sector
        mov     [v_cbytes],eax
        mov     eax,[g_totclus]
        sub     eax,[v_bad]
        cmp     byte ptr [fat_kind],32
        jne     fmx_used
        dec     eax                     ; FAT32's root took a cluster
fmx_used:
        mov     [v_free],eax
        mov     [v_left],eax

        cmp     byte ptr [sysit],0
        je      fmx_nosys
        call    fm_sys
fmx_nosys:
        call    fm_getlabel             ; no question for 160K or 320K by
        jz      fmx_report              ; /F:, nor with /V:label
fmx_putlbl:
        call    fm_putlabel
        jnc     fmx_lblon
        cmp     byte ptr [io_crit],CERR_WRPROT
        jne     fm_ioerr
        call    fm_arf                  ; Abort, Retry, Fail? - Abort does
        jnc     fmx_putlbl              ; not come back; Retry; and Fail
        jmp     short fmx_report        ; goes on without the label
fmx_lblon:
        call    fm_remount
        jc      fm_ioerr
fmx_report:
        cmp     byte ptr [sysit],0
        je      fmx_lines
        call    fm_freenow              ; what SYS left free
fmx_lines:
        call    fm_getsep
        call    fm_crlf
        mov     eax,[g_totclus]
        mul     dword ptr [v_cbytes]    ; 64 bits: a volume past 4G
        mov     ebx,OFFSET msg_total
        call    fm_num
        mov     eax,[v_bad]
        mov     ebx,OFFSET msg_bad
        call    fm_bytesln
        mov     eax,[v_free]
        sub     eax,[v_left]
        mov     ebx,OFFSET msg_used
        call    fm_bytesln
        mov     eax,[v_left]
        mul     dword ptr [v_cbytes]
        mov     ebx,OFFSET msg_avail
        call    fm_num
        call    fm_crlf
        mov     eax,[v_cbytes]
        xor     edx,edx
        mov     ebx,OFFSET msg_unit
        call    fm_num
        mov     eax,[v_left]
        xor     edx,edx
        mov     ebx,OFFSET msg_units
        call    fm_num

        ; the serial number in the boot sector, a new one (fm_newserial)
        ; unless the boot sector has no extended BPB to hold one.  Never
        ; for 160K or 320K by /F:, even when /S left one there
        ; (measured, FM64: run\w5a622 A12, w5d622 D03)
        cmp     byte ptr [fd_eight],0
        jne     fm_exit
        call    fm_extbpb               ; -> EBX = where its 29h is
        jc      fm_exit
        mov     esi,[boot_sec]
        mov     eax,[esi+ebx+1]
        call    fm_pserial
fm_exit:
        ; ANOTHER DISKETTE, as MS-DOS 6.22 offers one after each,
        ; measured (F51A): Y formats the next one with the same switches
        ; and the same /V: label, N ends FORMAT, and anything else, ENTER
        ; alone too, is asked again on the next line.  A hard disk is
        ; never asked.  Under /Q the question is 6.22's "QuickFormat
        ; another", as the command line had it, whatever the disk got.
        ; N ends with a blank line under the answer, as 6.22 does
        ; (measured, FM64: run\w144-622 M1, M2 from a file, 622-A3 typed)
        cmp     byte ptr [floppy],0
        je      fmx_rc
        call    fm_crlf                 ; a blank line before it, here
fm_askagain:                            ; (fm_fdfail's comes without)
        mov     edx,OFFSET msg_another
        cmp     byte ptr [quick_sw],0
        je      fmx_ask
        mov     edx,OFFSET msg_qanother
fmx_ask:
        call    puts
        call    fm_answer
        cmp     al,'Y'
        je      fm_again
        cmp     al,'N'
        je      fmx_no
        call    fm_ineof                ; a file or NUL with nothing left
        jnc     fm_askagain             ; would be asked for ever
        jmp     short fmx_rc
fmx_no:
        call    fm_crlf
fmx_rc:
        ; 4 IF THE LAST DISKETTE FAILED (fm_fdfail).  One that failed and
        ; then another that did not is 0 on 6.22, measured (FM64); SYS's
        ; 1 is kept from any diskette, as it was
        mov     al,[fd_rc]
        or      al,al
        jnz     fmx_quit
        mov     al,[exit_rc]
fmx_quit:
        mov     ah,4Ch
        int     21h

;--- fm_again - the next diskette.  What the last one left behind is
;--- put back as the command line had it, and the diskette's job runs
;--- again from its prompt, two blank lines under the answer, as MS-DOS
;--- 6.22 leaves them (measured, FM64: run\w144-622 M1, M2, 622-A3).
fm_again:
        mov     al,[quick_sw]
        mov     [quick],al
        mov     byte ptr [has_fs],0
        mov     byte ptr [fd_have],0
        mov     byte ptr [fd_rc],0
        mov     dword ptr [v_bad],0
        mov     edi,OFFSET bad_tracks
        mov     ecx,BAD_TRACKS_DW
        xor     eax,eax
        rep     stosd
        call    fm_crlf
        call    fm_crlf
        jmp     fm_diskette

;--- fm_remount - the kernel reads the volume afresh (21h/F1h AL=2):
;--- every cached notion of it discarded, the BPB read back.  CF as the
;--- call's.  EAX and EDX lost.
fm_remount:
        mov     dl,[tgt_log]
        inc     dl
        mov     ax,0F102h
        int     21h
        ret

;--- fm_bytesln - EAX clusters as bytes, on a line with the '$' text at
;--- EBX, if there are any.  EAX and EDX lost.
fm_bytesln:
        or      eax,eax
        jz      fbl_out
        mul     dword ptr [v_cbytes]
        call    fm_num
fbl_out:
        ret

;--- fm_pserial - EAX printed as a serial number, XXXX-XXXX, on its line
;--- after a blank one.  EAX and EDX lost.
fm_pserial:
        push    eax
        call    fm_crlf
        mov     edx,OFFSET msg_serial
        call    puts
        pop     eax
        push    eax
        shr     eax,16
        call    phex4
        mov     dl,'-'
        mov     ah,02h
        int     21h
        pop     eax
        call    phex4
        jmp     fm_crlf

;--- fm_freenow - v_left = the clusters free now, through 7303h, which
;--- counts in 32 bits: what SYS took is v_free less that.  v_left is
;--- left alone if the call fails.  EAX, ECX, EDX and EDI lost.
fm_freenow:
        mov     al,[tgt_log]
        add     al,'A'
        mov     [fs_path],al
        mov     edx,OFFSET fs_path
        mov     edi,OFFSET fs_rec
        mov     ecx,F73_SIZE
        mov     ax,7303h
        int     21h
        jc      ffn_out
        mov     eax,dword ptr [fs_rec+F73_FREECL]
        cmp     eax,[v_free]            ; never more than the format left
        ja      ffn_out
        mov     [v_left],eax
ffn_out:
        ret

;---------------------------------------------------------------------
; fm_putlabel - lbl_name into the root's first free entry: the root is
;               empty, or holds what SYS has just put there.  The first
;               sector has room for 16 entries and SYS makes seven at
;               most.  CF if the sector cannot be read or written.
;---------------------------------------------------------------------
fm_putlabel:
        mov     ah,0Dh                  ; SYS's writes out of the kernel's
        int     21h                     ; buffers first
        cmp     byte ptr [fat_kind],32
        jne     fml_16
        call    root32_lba
        jmp     short fml_have
fml_16:
        mov     eax,[g_rootstart]
fml_have:
        mov     [lbl_lba],eax
        mov     edx,eax
        mov     ebx,[fat_work]
        mov     ecx,1
        call    sec_read
        jc      fml_out

        mov     edi,[fat_work]
        mov     ecx,16
fml_find:
        mov     al,[edi]
        or      al,al
        jz      fml_free
        cmp     al,0E5h
        je      fml_free
        add     edi,32
        loop    fml_find
        clc                             ; no room: no label (not reached)
        ret
fml_free:
        push    edi
        mov     ecx,32 / 4
        xor     eax,eax
        rep     stosd
        pop     edi
        mov     esi,OFFSET lbl_name     ; the name, upper case
        mov     ecx,11
fml_name:
        lodsb
        call    fm_upcase
        mov     [edi],al
        inc     edi
        loop    fml_name
        sub     edi,11
        ; LABEL AND ARCHIVE, 28h, as MS-DOS 6.22's FORMAT writes the
        ; entry (measured: its own install's MS-DOS_6, and every label
        ; FORMAT /V: made in F51A's and FM64's runs)
        mov     byte ptr [edi+0Bh],ATTR_VOLUME OR ATTR_ARCHIVE

        mov     ah,2Ch                  ; stamp it with now
        int     21h
        movzx   eax,ch                  ; hours
        shl     eax,6
        movzx   ebx,cl                  ; minutes
        or      eax,ebx
        shl     eax,5
        movzx   ebx,dh                  ; seconds
        shr     ebx,1
        or      eax,ebx
        mov     [edi+16h],ax
        mov     ah,2Ah
        int     21h
        movzx   eax,cx                  ; the year
        sub     eax,1980
        shl     eax,4
        movzx   ebx,dh                  ; month
        or      eax,ebx
        shl     eax,5
        movzx   ebx,dl                  ; day
        or      eax,ebx
        mov     [edi+18h],ax

        mov     edx,[lbl_lba]
        mov     ebx,[fat_work]
        mov     ecx,1
        call    sec_write
        jc      fml_out

        ; THE BOOT SECTOR carries the label as well, as 6.22's does
        ; after every format, the one FORMAT wrote and the one it kept
        ; (fm_newserial put "NO NAME" there) - read back first, because
        ; /S has had SYS write its own boot code round the BPB since,
        ; and FORMAT's copy would undo it
        push    edi
        xor     edx,edx
        mov     ebx,[boot_sec]
        mov     ecx,1
        call    sec_read
        pop     esi
        jc      fml_out
        call    fm_extbpb               ; -> EBX = where its 29h is
        jc      fml_none                ; no label field in this one
        mov     edi,[boot_sec]
        lea     edi,[edi+ebx+5]
        mov     ecx,11
        rep     movsb
        call    fm_bootput
fml_out:
        ret
fml_none:
        clc
        ret

;--- fm_extbpb - EBX = where the extended BPB's 29h is in boot_sec, for
;--- fat_kind (26h, or 42h on FAT32), the serial number 1 past it and
;--- the label 5.  CF if the sector has no 29h there: an old format,
;--- whose bytes there are boot code.  Every other register kept.
fm_extbpb:
        mov     ebx,26h
        cmp     byte ptr [fat_kind],32
        jne     feb_look
        mov     ebx,42h
feb_look:
        push    eax
        mov     eax,[boot_sec]
        cmp     byte ptr [eax+ebx],29h
        pop     eax
        je      feb_out                 ; (CF clear)
        stc
feb_out:
        ret

;--- fm_bootput - boot_sec written back as sector 0, and on FAT32 as the
;--- backup boot sector too (g_bkboot), so that the two agree.  CF on
;--- I/O error.  Registers kept.
fm_bootput:
        pushad
        xor     edx,edx
        mov     ebx,[boot_sec]
        mov     ecx,1
        call    sec_write
        jc      fbp_out
        cmp     byte ptr [fat_kind],32  ; (which can borrow: CF is set
        jne     fbp_ok                  ; for 12 and 16)
        mov     edx,[g_bkboot]
        or      edx,edx                 ; (CF clear)
        jz      fbp_out
        call    sec_write
        jmp     short fbp_out
fbp_ok:
        clc
fbp_out:
        popad
        ret

;--- fm_newserial - a boot sector FORMAT kept is given a new serial
;--- number, and "NO NAME" in its label field for fm_putlabel to fill,
;--- as MS-DOS 6.22 gives every disk it formats a new number (measured,
;--- FM64: /Q, /U and neither, on diskettes and on hard disks).  A boot
;--- sector FORMAT wrote has its number already, and a hard disk's with
;--- no extended BPB has nowhere to put one: both are left as they are.
;--- A diskette's with none is written afresh (fd_newboot).  160K or
;--- 320K by /F: with no /S has no extended BPB at all (fd_oldboot).
;--- CF on I/O error.  EAX, EBX, ECX, ESI and EDI lost.
fm_newserial:
        cmp     byte ptr [fresh],0
        jne     fns_none
        cmp     byte ptr [fresh_hd],0
        jne     fns_none
        call    fm_extbpb               ; -> EBX
        jc      fns_noext
        call    fd_oldboot              ; 160K or 320K by /F: loses the
        jc      fm_bootput              ; extended BPB instead
        call    fm_serial               ; -> EAX
        mov     edi,[boot_sec]
        cmp     eax,[edi+ebx+1]         ; NEW: a format of the same disk in
        jne     fns_put                 ; the same tick of the clock - a
        inc     eax                     ; batch file in an emulator - would
        mov     [last_serial],eax       ; have kept the number it had
fns_put:
        mov     [edi+ebx+1],eax
        lea     edi,[edi+ebx+5]
        mov     esi,OFFSET boot_stub + 2Bh      ; 'NO NAME    '
        mov     ecx,11
        rep     movsb
        jmp     fm_bootput
fns_noext:
        ; A DISKETTE WHOSE BOOT SECTOR HAS NO EXTENDED BPB - 160K or
        ; 320K made by /F:, here or by 6.22, or a diskette of an older
        ; DOS - kept by this format is given a new boot sector, its BPB
        ; as it was: 6.22 writes its own over the old one every time.
        ; The new one has a serial number, which 6.22 prints, unless
        ; this format is 160K or 320K by /F: with no /S (fd_oldboot)
        ; (measured, FM64: run\w5a622 A04, A10, w5e622 E04-E07,
        ; w5m622, f5622-F1, F2).  The root has been emptied, so the old
        ; boot sector had no system left to start
        cmp     byte ptr [floppy],0
        je      fns_none
        call    fd_newboot
        jmp     fm_bootput
fns_none:
        clc
        ret

;=====================================================================
; /S - and it is SYS.COM that does it, run as a child.
;
; NOT A COPY OF SYS INSIDE FORMAT.  Making a disk bootable is three
; jobs - a boot sector with the target's own BPB spliced into it, the
; stage-2 loader in the reserved sectors, and three files copied and
; re-attributed - and SYS.ASM does all three already, correctly, on
; every FAT type.  A second implementation here would be a second
; thing to keep right, and the one that got it wrong would be the one
; nobody ran.  Real FORMAT carried the code because real DOS had no
; nested EXEC worth the name; this one has had one since v0.18.
;
; WHERE SYS.COM IS is the only question, and COMSPEC answers it: the
; interpreter is on the system disk by definition, so the directory it
; came from is the directory the system came from.  If the environment
; will not say, "SYS.COM" on its own is tried, which finds it in the
; current directory - and a plain "not found" from EXEC is a good
; enough message for a disk that has been formatted correctly and
; simply cannot be made bootable from here.
;
; SYS says "System transferred" itself, which is where MS-DOS 6.22's
; FORMAT says it too: after "Format complete" and before the label.
; If SYS.COM will not run, FORMAT says so, finishes, and ends with
; errorlevel 1.
;=====================================================================
fm_sys:
        call    fm_syspath              ; sys_path = where SYS.COM is
        mov     edi,OFFSET sys_tail     ; " d:" as a DOS command tail
        mov     byte ptr [edi],3
        mov     byte ptr [edi+1],' '
        mov     al,[tgt_log]
        add     al,'A'
        mov     [edi+2],al
        mov     byte ptr [edi+3],':'
        mov     byte ptr [edi+4],0Dh

        ; THE NATIVE PARAMETER BLOCK, WHICH IS NOT THE EP_* ONE.  A
        ; 16-bit program's block is a WORD environment segment and
        ; three far pointers; a D32 program's is two flat dwords, an
        ; environment and a tail, and nothing else - there are no FCBs
        ; to parse for a program that has no PSP fields to put them in.
        ; Building the sixteen-bit shape put the tail two bytes from
        ; where fn4B reads it, and SYS came up with no arguments and
        ; printed its usage.
        mov     dword ptr [sys_blk],0           ; no environment: SYS wants
                                                ; nothing out of one
        mov     dword ptr [sys_blk+4],OFFSET sys_tail
        mov     edx,OFFSET sys_path
        mov     ebx,OFFSET sys_blk
        mov     ax,4B00h
        int     21h
        jc      fsy_fail
        mov     ah,4Dh                  ; SYS ran: did it finish?
        int     21h
        or      al,al
        jz      fsy_out
        mov     byte ptr [exit_rc],1    ; it has said why
        ret
fsy_fail:
        mov     edx,OFFSET msg_nosys
        call    puts
        mov     byte ptr [exit_rc],1
fsy_out:
        ret

;---------------------------------------------------------------------
; fm_syspath - sys_path = COMSPEC's directory + "SYS.COM", or just
;              "SYS.COM" when there is no COMSPEC to read.
;---------------------------------------------------------------------
fm_syspath:
        push    eax
        push    ecx
        push    esi
        push    edi
        mov     edi,OFFSET sys_path
        xor     edx,edx                 ; EDX = length of the directory part

        ; ds: IS LOAD-BEARING here for the reason it is everywhere else
        ; a PSP field is read - without the override wasm biases the
        ; address by the link offset and the environment silently is
        ; not there.  See inherit_env in COMMAND.ASM.
        mov     esi,ds:[SLOT_PSP + PSP_ENV]
        or      esi,esi
        jz      fsp_bare
fsp_var:
        cmp     byte ptr [esi],0
        je      fsp_bare                ; the end of the block
        push    esi
        mov     ecx,OFFSET fm_comspec
fsp_cmp:
        mov     al,[ecx]
        or      al,al
        jz      fsp_hit
        cmp     al,[esi]
        jne     fsp_next
        inc     esi
        inc     ecx
        jmp     short fsp_cmp
fsp_next:
        pop     esi
fsp_skip:
        mov     al,[esi]
        inc     esi
        or      al,al
        jnz     fsp_skip
        jmp     short fsp_var
fsp_hit:
        add     esp,4                   ; the pushed ESI is finished with
                                        ; ...and ESI is ALREADY past the '=':
                                        ; fm_comspec carries it, so the
                                        ; comparison consumed it.  Stepping
                                        ; over it again ate the drive letter
                                        ; and left ":\SYS.COM"
        xor     ecx,ecx
fsp_scan:
        mov     al,[esi+ecx]
        or      al,al
        jz      fsp_cut
        inc     ecx
        cmp     al,'\'
        je      fsp_mark
        cmp     al,':'
        jne     fsp_scan
fsp_mark:
        mov     edx,ecx                 ; keep everything up to here
        jmp     short fsp_scan
fsp_cut:
        ; Only the directory is copied, and only when it leaves room
        ; for "SYS.COM" after it.  The whole value used to be copied in
        ; while it was scanned, so a COMSPEC longer than sys_path ran on
        ; into the EXEC block that runs SYS.COM.  A directory too long
        ; to use is treated as no COMSPEC at all.
        cmp     edx,SYSPATH_MAX - 8
        jbe     fsp_dir
        xor     edx,edx
fsp_dir:
        mov     ecx,edx
        rep     movsb
fsp_bare:
        mov     esi,OFFSET fm_sysname
fsp_name:
        lodsb
        stosb
        or      al,al
        jnz     fsp_name
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        ret

;--- fm_proceed - the warning, and FORMAT ends unless the answer is Y
;--- (errorlevel 5, as MS-DOS 6.22 ends on N, measured: FM64); then
;--- /F:, which a disk that is not a diskette does not take, "Parameters
;--- not compatible with fixed disk." and errorlevel 4, as 6.22 has it
;--- after the warning (measured, FM64: run\lb622 F1, F2); then
;--- fm_bscheck.  EAX and EDX lost.
fm_proceed:
        call    fm_yesno
        jne     fm_quit
        mov     edx,OFFSET msg_fixcompat
        cmp     byte ptr [fsize],NO_SIZE
        jne     fm_terminate
        mov     edx,OFFSET msg_compat   ; a blank line, then the words
        ; fall into
;--- fm_bscheck - /B with /S ends FORMAT, "Parameters not compatible."
;--- (EDX: msg_compat after a hard disk's warning, msg_compatd after a
;--- diskette's insert prompt, which has left its blank line already)
;--- and errorlevel 4, before anything is written.  MS-DOS 6.22 takes
;--- the two together on the line and refuses them here, measured
;--- (FM64): after a hard disk's warning, and after a diskette's insert
;--- prompt, with no other diskette offered.  AL lost.
fm_bscheck:
        mov     al,[bflag]
        and     al,[sysit]
        jnz     fm_terminate
        ret
fm_compat:                              ; a diskette of the other kind
        mov     edx,OFFSET msg_compatd
        ; fm_terminate - the message at EDX, "Format terminated.", and
        ; errorlevel 4
fm_terminate:
        call    puts
        mov     edx,OFFSET msg_term
        call    puts
        mov     ax,4C04h
        int     21h
fm_quit:
        mov     ax,4C05h
        int     21h

;--- fm_chkline - MS-DOS 6.22's "Checking existing disk format." (EDX:
;--- msg_chkfmt under a diskette's insert prompt, msg_chkhd under a hard
;--- disk's warning), where 6.22 says it: before anything is done to a
;--- disk that has a format or may have one, under /Q, /Q /U or neither,
;--- and not under /U alone, which does not look (measured, FM64:
;--- run\rd622, lb622 R_SL1, R_SR1-R_SR4, 622-E1, E3, E4, Q1u, T6).  Not
;--- for a diskette of the other kind or /B with /S, refused first;
;--- not for a partition with no format (run\fr1-622..fr3-622), nor for
;--- an exFAT volume or one given a filesystem of another kind, which
;--- are laid out from nothing (6.22 has neither).  EDX kept.
fm_chkline:
        cmp     byte ptr [uncond],0
        je      fch_say
        cmp     byte ptr [quick],0
        je      fch_out
fch_say:
        call    puts
fch_out:
        ret

;--- fm_askuncond - /Q and no format to reuse, on a diskette or a hard
;--- disk partition: MS-DOS 6.22's "Invalid existing format." and its
;--- question.  Any answer but Y ends FORMAT, errorlevel 5; Y comes back
;--- with /Q put aside, so that every track or sector is formatted and
;--- read back.  EAX and EDX lost.
fm_askuncond:
        mov     edx,OFFSET msg_noqfmt
        call    puts
        call    fm_answer
        cmp     al,'Y'
        jne     fm_quit
        mov     byte ptr [quick],0
        ret

;--- fm_sayword - MS-DOS 6.22's word for the work about to be done, the
;--- start of the line that names the size: "QuickFormatting" under /Q
;--- (with /U too), "Verifying" for a format that is kept and read back
;--- (AH not 0, and no /U), and "Formatting" for one made afresh (AH 0,
;--- or /U alone).  Measured, FM64: run\w12-622, w144-622, w288-622,
;--- h2-622, lb622 R_SR1-R_SR4.  Registers kept.
fm_sayword:
        push    edx
        mov     edx,OFFSET msg_quicking
        cmp     byte ptr [quick],0
        jne     fwd_put
        mov     edx,OFFSET msg_formatting
        or      ah,ah
        jz      fwd_put
        cmp     byte ptr [uncond],0
        jne     fwd_put
        mov     edx,OFFSET msg_verifying
fwd_put:
        call    puts
        pop     edx
        ret

;--- fm_hdline - a hard disk's line before its work: fm_sayword's word
;--- (AH as there) and the volume's size, ECX sectors of 512 bytes, as
;--- MS-DOS 6.22 prints it, by the size and whatever the FAT (measured,
;--- FM64: run\h2-622, h3-622, h6-622, h8-622 to h12-622).  The
;--- kilobytes, cut: under 1,000 as they are, "472K"; up to HDL_KMAX in
;--- thousands, "5.51M", "   10M"; past it in megabytes of 1,048,576
;--- bytes, "9.76M" (10,001K), "16.21M", "1051.28M".  Two decimals, cut
;--- and not rounded, a 0 at the end dropped, "54.1M", and none at all
;--- with the whole part in five columns, "   61M".  Always '.', and no
;--- thousands separator, whatever the country.  Registers kept.
fm_hdline:
        pushad
        call    fm_sayword
        mov     eax,ecx
        shr     eax,1                   ; EAX = the kilobytes, cut
        cmp     eax,1000
        jae     fhd_meg
        call    pdec
        mov     edx,OFFSET msg_kline
        jmp     fhd_end
fhd_meg:
        cmp     eax,HDL_KMAX
        ja      fhd_mib
        xor     edx,edx                 ; thousands of kilobytes
        mov     ecx,1000
        div     ecx
        mov     ecx,eax                 ; ECX = the whole part
        mov     eax,edx
        xor     edx,edx
        mov     ebx,10
        div     ebx                     ; EAX = the hundredths, cut
        jmp     short fhd_put
fhd_mib:
        mov     ecx,eax                 ; megabytes
        shr     ecx,10                  ; ECX = the whole part
        and     eax,1023
        imul    eax,eax,100
        shr     eax,10                  ; EAX = the hundredths, cut
fhd_put:
        xchg    eax,ecx                 ; EAX = the whole part
        or      ecx,ecx
        jnz     fhd_frac
        mov     ebx,10                  ; no decimals: five columns
fhd_pad:
        cmp     eax,ebx
        jae     fhd_wide
        mov     dl,' '
        call    fm_putc
fhd_wide:
        imul    ebx,ebx,10
        cmp     ebx,10000
        jbe     fhd_pad
        call    pdec
        jmp     short fhd_unit
fhd_frac:
        call    pdec
        mov     dl,'.'
        call    fm_putc
        mov     eax,ecx
        xor     edx,edx
        mov     ebx,10
        div     ebx                     ; EAX = tenths, EDX = hundredths
        mov     ecx,edx
        add     al,'0'
        mov     dl,al
        call    fm_putc
        jecxz   fhd_unit                ; a 0 at the end is dropped
        add     cl,'0'
        mov     dl,cl
        call    fm_putc
fhd_unit:
        mov     edx,OFFSET msg_mline
fhd_end:
        call    puts
        popad
        ret

;--- help, which is not an error -------------------------------------
fm_help:
        mov     edx,OFFSET msg_usage
        call    puts
        mov     ax,4C00h
        int     21h

;--- errors ----------------------------------------------------------
; THE COMMAND LINE'S, as MS-DOS 6.22's parser words them (measured,
; F51A and FM64), on standard error and errorlevel 1: the message and
; the switch or word it is about.
fm_nodrive:                             ; no drive on the line at all
        mov     edx,OFFSET msg_noparm
        jmp     short fm_edie
fm_ebaddrv:                             ; a letter that is no drive
        mov     edx,OFFSET msg_baddrv
fm_edie:
        call    fm_eputs
        mov     ax,4C01h
        int     21h
fm_badclus:                             ; /A: past 32K for a FAT volume
        mov     edx,OFFSET msg_badclus
        jmp     short fm_edie
fm_fsdisk:                              ; /FS: or /A: for a diskette, the
        mov     edx,OFFSET msg_fsdisk   ; one cause it has, so here
        jmp     short fm_edie
fm_noval:                               ; "/F" - a switch's value missing
        mov     edx,OFFSET msg_noval
        jmp     short fm_swerr
fm_badfmt:                              ; "/F:" - the ':' and nothing
        mov     edx,OFFSET msg_badfmt
        jmp     short fm_swval
fm_badval:                              ; "/F:999" - a value not taken
        mov     edx,OFFSET msg_badval
        ; /A: AND /FS: ARE PM-DOS's OWN, and a value missing or wrong is
        ; told with what they take (sw_list), as before FM64's first
        ; round; 6.22 has neither switch to measure
fm_swval:
        cmp     dword ptr [sw_list],0
        je      fm_swerr
        mov     edx,[sw_list]
        jmp     short fm_edie
fm_badsw:
        mov     edx,OFFSET msg_badsw    ; the switch, from its "/"
fm_swerr:
        mov     esi,[sw_at]
        mov     ecx,[sw_left]
        jmp     short fm_errword
fm_badword:                             ; "XYZ" where the drive was wanted
        mov     edx,OFFSET msg_badfmt
        jmp     short fm_errword
fm_toomany:
        mov     edx,OFFSET msg_toomany  ; the word, at ESI already
        ; THE MESSAGE AT EDX AND THE WORD AT ESI (ECX of the tail left,
        ; never 0 here) on standard error, where 6.22's FORMAT and the
        ; other commands put a mistake in the command line.  The word
        ; is its first character and what follows up to a blank, a tab,
        ; a CR or a switch character, as the parse read it.
fm_errword:
        call    fm_eputs
        mov     eax,1
        call    fm_wordlen
        mov     edx,esi
        mov     ecx,eax
        call    fm_ewrite
        mov     edx,OFFSET msg_crlf
        call    fm_eputs
        mov     ax,4C01h
        int     21h

; THE REST on standard output
fm_baddrv:
        mov     edx,OFFSET msg_baddrv
        jmp     fm_die
fm_badlbl:                              ; /V:'s label, on standard output
        mov     edx,OFFSET msg_badlbl   ; as 6.22 puts it
        jmp     fm_die
fm_nosupp:                              ; a size the drive cannot lay down
        mov     edx,OFFSET msg_nosupp   ; (fm_diskette), errorlevel 4
        call    puts
        mov     ax,4C04h
        int     21h
fm_iscur:
        mov     edx,OFFSET msg_iscur
        jmp     fm_die
fm_notmnt:
        mov     edx,OFFSET msg_notmnt
        jmp     fm_die

;--- fh_letterof - AL = a BIOS drive number -> AL = the first letter on
;--- it (0 = A), through 21h/F1h AL=6 row by row, or CF
fh_letterof:
        push    ebx
        push    ecx
        push    edx
        push    edi
        mov     [fh_want],al
        xor     ebx,ebx
fho_lp:
        cmp     ebx,26
        jae     fho_no
        mov     edx,ebx
        mov     edi,OFFSET drv_rec
        mov     eax,0F106h
        int     21h
        jc      fho_no
        test    byte ptr [drv_rec+DRV_FLAGS],DRVF_PRESENT
        jz      fho_next
        mov     al,[fh_want]
        cmp     [drv_rec+DRV_BIOS],al
        je      fho_hit
fho_next:
        inc     ebx
        jmp     short fho_lp
fho_hit:
        mov     al,bl
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret
fho_no:
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret
;--- fm_ioerr - a read or a write has failed.  A diskette's job ends
;--- as fm_fdfail ends one, the failure named if fm_iomsg knows it; any
;--- other disk's ends FORMAT, errorlevel 1.
fm_ioerr:
        mov     edx,OFFSET msg_ioerr
        cmp     byte ptr [floppy],0
        je      fm_die
        call    fm_iomsg
        jmp     short fm_fdfail
fm_die:
        call    puts
        mov     ax,4C01h
        int     21h

;--- fm_iomsg - EDX = the message for the failure io_crit holds, if it
;--- has one of its own: write protection, or no disk in the drive.
;--- Otherwise EDX is left as it came.
fm_iomsg:
        cmp     byte ptr [io_crit],CERR_WRPROT
        jne     fim_ready
        mov     edx,OFFSET msg_wprot
fim_ready:
        cmp     byte ptr [io_crit],CERR_NOTREADY
        jne     fim_out
        mov     edx,OFFSET msg_notrdy
fim_out:
        ret

;--- fm_fdfail - this diskette's format has failed, for the reason at
;--- EDX: that, "Format terminated.", and another diskette offered, as
;--- MS-DOS 6.22 ends one (measured, FM64: write protected, and no disk
;--- in the drive).  Errorlevel 4 unless a later diskette is made.
fm_fdfail:
        call    fm_wipepct              ; a percent line goes first
        call    puts
        mov     edx,OFFSET msg_term
        call    puts
        mov     byte ptr [fd_rc],4
        jmp     fm_askagain

;--- fm_arf - the label would not go on a write-protected disk.  MS-DOS
;--- 6.22 asks Abort, Retry, Fail there: its FORMAT makes the label
;--- through DOS, and the shell's INT 24h handler asks (measured, FM64:
;--- run\622-W5f, W5a, W5r).  The label goes on here by INT 26h, which
;--- raises no critical error (DOS\CRITERR.INC), so FORMAT asks, in the
;--- words and the way of the shell's handler (CMD\CMD.ASM int24_hand):
;--- a line end, "Write protect error writing drive A", "Abort, Retry,
;--- Fail?" on standard error, one key from the console (standard error
;--- put on handle 0 for the read, so that a file of answers on standard
;--- input does not answer it), the key shown, and the question again
;--- under a key that is not an answer.  Abort ends FORMAT, errorlevel
;--- 0, as the kernel ends a program on Abort (CRITERR.INC cr_abort) and
;--- as 6.22 ended (W5a).  -> CF clear for Retry, CF set for Fail; no
;--- console to ask is Fail.  Registers kept.
fm_arf:
        pushad
        mov     al,[tgt_log]
        add     al,'A'
        mov     [arf_drv],al
        mov     edx,OFFSET msg_arfwp
        call    fm_eputs
        mov     eax,4400h               ; standard error a device, and
        mov     ebx,2                   ; not NUL
        int     21h
        jc      farf_fail
        test    dl,80h
        jz      farf_fail
        test    dl,04h
        jnz     farf_fail
        xor     ebx,ebx                 ; handle 0 kept aside...
        mov     ah,45h
        int     21h
        jc      farf_fail
        movzx   eax,ax
        mov     [arf_in0],eax
        mov     ebx,2                   ; ...and made the console
        xor     ecx,ecx
        mov     ah,46h
        int     21h
        jc      farf_close
farf_ask:
        mov     edx,OFFSET msg_arfq
        call    fm_eputs
        mov     ah,08h
        int     21h
        or      al,al
        jnz     farf_key
        mov     ah,08h                  ; an arrow or function key: its
        int     21h                     ; scan code read too, a blank shown
        mov     al,' '
        jmp     short farf_wrong
farf_key:
        mov     ah,al                   ; shown as typed
        call    fm_upcase
        mov     ebx,CERR_ABORT
        cmp     al,'A'
        je      farf_answer
        mov     ebx,CERR_RETRY
        cmp     al,'R'
        je      farf_answer
        mov     ebx,CERR_FAIL
        cmp     al,'F'
        je      farf_answer
        mov     al,ah
farf_wrong:
        call    farf_show
        jmp     short farf_ask
farf_answer:
        mov     al,ah
        call    farf_show
        push    ebx
        mov     ebx,[arf_in0]           ; handle 0 as it was
        xor     ecx,ecx
        mov     ah,46h
        int     21h
        mov     ebx,[arf_in0]
        mov     ah,3Eh
        int     21h
        pop     ebx
        cmp     ebx,CERR_ABORT
        je      farf_abort
        cmp     ebx,CERR_RETRY
        jne     farf_fail
        popad
        clc
        ret
farf_close:
        mov     ebx,[arf_in0]
        mov     ah,3Eh
        int     21h
farf_fail:
        popad
        stc
        ret
farf_abort:
        mov     ax,4C00h
        int     21h

; farf_show - AL to standard error, and a line end.  Not Backspace, as
; the shell's handler does not show it (ce_showkey): it would rub the
; '?' out, where 6.22's stays
farf_show:
        pushad
        cmp     al,08h
        je      farf_eol
        mov     [arf_key],al
        mov     edx,OFFSET arf_key
        mov     ecx,1
        call    fm_ewrite
farf_eol:
        mov     edx,OFFSET msg_crlf
        call    fm_eputs
        popad
        ret

;=====================================================================
; fm_size - /F:'s value at ESI (fm_needval has read the ':'), ECX bytes
;           of the tail left.  fsize = its row in fd_sizes, and ESI and
;           ECX past what was read.  CF if it names no capacity there is.
;
; 1440, 1440K, 1440KB, 1.44, 1.44M and 1.44MB are one size, so the
; number is read as thousandths when it has a point in it and the
; letters after it are stepped over without being read.  DMF is the
; one size with a name, and the name is 1680.
;=====================================================================
fm_size:
        push    ebx
        push    edx
        push    edi
        cmp     ecx,3
        jb      fsz_notdmf
        mov     al,[esi]
        call    fm_upcase
        cmp     al,'D'
        jne     fsz_notdmf
        mov     al,[esi+1]
        call    fm_upcase
        cmp     al,'M'
        jne     fsz_notdmf
        mov     al,[esi+2]
        call    fm_upcase
        cmp     al,'F'
        jne     fsz_notdmf
        add     esi,3
        sub     ecx,3
        mov     ebx,1680
        jmp     fsz_look
fsz_notdmf:
        xor     ebx,ebx                 ; EBX = the number
        xor     edi,edi                 ; EDI = digits read
fsz_int:
        call    fsz_digit
        jc      fsz_intdone
        imul    ebx,10
        add     ebx,eax
        inc     edi
        cmp     ebx,9999
        ja      fsz_bad
        jmp     short fsz_int
fsz_intdone:
        or      edi,edi
        jz      fsz_bad
        or      ecx,ecx
        jz      fsz_look
        cmp     byte ptr [esi],'.'
        jne     fsz_unit
        inc     esi
        dec     ecx
        imul    ebx,1000
        mov     edx,100                 ; what the next digit is worth
fsz_frac:
        call    fsz_digit
        jc      fsz_unit
        imul    eax,edx
        add     ebx,eax
        mov     eax,edx
        xor     edx,edx
        push    ecx
        mov     ecx,10
        div     ecx
        pop     ecx
        mov     edx,eax
        jmp     short fsz_frac
fsz_unit:
        or      ecx,ecx
        jz      fsz_look
        mov     al,[esi]
        call    fm_upcase
        cmp     al,'K'
        je      fsz_letter
        cmp     al,'M'
        je      fsz_letter
        cmp     al,'B'
        jne     fsz_look
fsz_letter:
        inc     esi
        dec     ecx
        jmp     short fsz_unit
fsz_look:
        xor     edx,edx
        mov     edi,OFFSET fd_sizes
fsz_row:
        movzx   eax,word ptr [edi+FS_KB]
        cmp     eax,ebx
        je      fsz_found
        add     edi,FS_LEN
        inc     edx
        cmp     edx,FS_COUNT
        jb      fsz_row
fsz_bad:
        pop     edi
        pop     edx
        pop     ebx
        stc
        ret
fsz_found:
        mov     [fsize],dl
        pop     edi
        pop     edx
        pop     ebx
        clc
        ret

;---------------------------------------------------------------------
; fm_fstype - /FS:'s value at ESI (fm_needcolon has read the ':'), ECX
;             bytes of the tail left: a name, FAT, FAT32 or EXFAT, into
;             [want_fs].  ESI/ECX past it; CF if it is none of those.
;---------------------------------------------------------------------
fm_fstype:
        mov     edi,OFFSET fs_names
fft_try:
        movzx   edx,byte ptr [edi]      ; the name's length, 0 = no more
        or      edx,edx
        jz      fft_bad
        cmp     ecx,edx
        jb      fft_next
        push    ecx
        push    esi
        push    edi
        inc     edi
        mov     ecx,edx
fft_cmp:
        mov     al,[esi]
        call    fm_upcase
        cmp     al,[edi]
        jne     fft_miss
        inc     esi
        inc     edi
        loop    fft_cmp
        pop     edi
        pop     ebx                     ; the name matched: is it all of the
        pop     ecx                     ; word, and not the front of one?
        sub     ecx,edx
        cmp     ecx,0
        je      fft_have
        mov     al,[esi]
        cmp     al,' '
        je      fft_have
        cmp     al,9
        je      fft_have
        cmp     al,'/'
        je      fft_have
        cmp     al,0Dh
        je      fft_have
        mov     esi,ebx                 ; FAT of FAT32: try the next name
        add     ecx,edx
        jmp     short fft_next
fft_miss:
        pop     edi
        pop     esi
        pop     ecx
fft_next:
        lea     edi,[edi+edx+2]
        jmp     fft_try
fft_have:
        mov     al,[edi+edx+1]          ; the FSW_* after the name
        mov     [want_fs],al
        clc
        ret
fft_bad:
        stc
        ret

; the names /FS: takes: length, letters, what it means
fs_names    db  3, 'FAT', FSW_FAT
            db  5, 'FAT32', FSW_FAT32
            db  5, 'EXFAT', FSW_EXFAT
            db  0

;---------------------------------------------------------------------
; fm_cluster - /A:'s value at ESI (fm_needcolon has read the ':'), ECX
;              bytes of the tail left: a size in bytes, or with K or M
;              after it, into [want_clus].  A power of two from 512
;              bytes to 32M.  CF if not.
;---------------------------------------------------------------------
fm_cluster:
        xor     ebx,ebx
        xor     edi,edi
fcl_dig:
        call    fsz_digit
        jc      fcl_num
        ; NOTHING PAST 32M IS A CLUSTER, and stopping there keeps the
        ; number in 32 bits: 1,000,000,000 was the limit, and ten times
        ; it went round, so that "/A:4294967808" was 512 bytes - and a
        ; K or an M is checked before it is multiplied, for the same
        ; reason ("/A:4194305K" was 1K)
        imul    ebx,10
        add     ebx,eax
        inc     edi
        cmp     ebx,32 * 1024 * 1024
        ja      fcl_bad
        jmp     short fcl_dig
fcl_num:
        or      edi,edi
        jz      fcl_bad
        or      ecx,ecx
        jz      fcl_check
        mov     al,[esi]
        call    fm_upcase
        cmp     al,'K'
        jne     fcl_notk
        cmp     ebx,32 * 1024
        ja      fcl_bad
        shl     ebx,10
        jmp     short fcl_unit
fcl_notk:
        cmp     al,'M'
        jne     fcl_check
        cmp     ebx,32
        ja      fcl_bad
        shl     ebx,20
fcl_unit:
        inc     esi
        dec     ecx
fcl_check:
        cmp     ebx,512
        jb      fcl_bad
        cmp     ebx,32 * 1024 * 1024
        ja      fcl_bad
        lea     eax,[ebx-1]
        test    eax,ebx
        jnz     fcl_bad
        mov     [want_clus],ebx
        clc
        ret
fcl_bad:
        stc
        ret

; the digit at ESI -> EAX and stepped over, or CF and nothing moved
fsz_digit:
        or      ecx,ecx
        jz      fsd_no
        movzx   eax,byte ptr [esi]
        sub     eax,'0'
        cmp     eax,9
        ja      fsd_no
        inc     esi
        dec     ecx
        clc
        ret
fsd_no:
        stc
        ret

;=====================================================================
; fm_readbpb - sector 0 of the volume into boot_sec, and its BPB into
;              g_*.  CF if it could not be read.
;=====================================================================
fm_readbpb:
        xor     edx,edx
        mov     ecx,1
        mov     ebx,[boot_sec]
        call    sec_read
        jc      frb_out
        mov     esi,[boot_sec]

        movzx   eax,word ptr [esi+0Eh]  ; reserved sectors
        mov     [g_rsvd],eax
        movzx   eax,byte ptr [esi+10h]  ; FAT copies
        mov     [g_nfats],eax
        movzx   eax,word ptr [esi+11h]  ; root entries (0 on FAT32)
        mov     [g_rootent],eax
        movzx   eax,byte ptr [esi+0Dh]  ; sectors per cluster
        mov     [g_spc],eax
        mov     al,[esi+15h]            ; media descriptor
        mov     [g_media],al
        movzx   eax,word ptr [esi+16h]  ; sectors per FAT...
        or      eax,eax
        jnz     frb_havespf
        mov     eax,dword ptr [esi+24h] ; ...FAT32 keeps it here
frb_havespf:
        mov     [g_spf],eax
        movzx   eax,word ptr [esi+13h]  ; total sectors...
        or      eax,eax
        jnz     frb_havetot
        mov     eax,dword ptr [esi+20h] ; ...or the 32-bit count
frb_havetot:
        mov     [g_totsec],eax
        mov     eax,dword ptr [esi+2Ch] ; FAT32 root cluster
        mov     [g_rootclus],eax
        movzx   eax,word ptr [esi+30h]  ; FAT32 FSInfo sector
        mov     [g_fsinfo],eax
        movzx   eax,word ptr [esi+32h]  ; FAT32 backup boot sector
        mov     [g_bkboot],eax
        movzx   eax,word ptr [esi+18h]
        mov     [g_spt],eax
        movzx   eax,word ptr [esi+1Ah]
        mov     [g_heads],eax

        cmp     dword ptr [g_spc],0     ; a block nothing can be divided
        je      frb_bad                 ; by is not a BPB
        cmp     dword ptr [g_nfats],0
        je      frb_bad
        call    fm_derive
        clc
frb_out:
        ret
frb_bad:
        stc
        ret

;---------------------------------------------------------------------
; fm_derive - the layout that follows from g_*, volume-relative like
;             INT 25h/26h
;---------------------------------------------------------------------
fm_derive:
        mov     eax,[g_nfats]
        imul    eax,[g_spf]
        add     eax,[g_rsvd]
        mov     [g_rootstart],eax       ; root area (FAT12/16)
        mov     ebx,[g_rootent]
        add     ebx,15
        shr     ebx,4                   ; * 32 / 512, rounded up
        mov     [g_rootsecs],ebx
        add     eax,ebx
        mov     [g_datastart],eax
        mov     ebx,[g_totsec]
        sub     ebx,eax
        mov     eax,ebx
        xor     edx,edx
        div     dword ptr [g_spc]
        mov     ecx,eax                 ; ECX = the clusters the data holds

        ; NO MORE CLUSTERS THAN THE FAT HAS ENTRIES FOR.  MS-DOS 6.22's
        ; FORMAT makes FAT16 volumes, at 0.41% of sizes, whose FAT is a
        ; sector short of the data area, and uses only the clusters the
        ; FAT can number (measured: 8,190 at 32,861 sectors).  Kept to
        ; that, a reformat of such a volume marks nothing past the FAT.
        movzx   ebx,byte ptr [fat_kind]
        cmp     bl,12
        je      fdz_kind
        cmp     bl,16
        je      fdz_kind
        cmp     bl,32
        jne     fdz_out                 ; exFAT's 0EFh, ISO's 0: not here
fdz_kind:
        shr     ebx,2                   ; half-bytes an entry: 3, 4 or 8
        mov     eax,[g_spf]
        mov     edx,eax
        shr     edx,22
        shl     eax,10                  ; EDX:EAX = half-bytes in a FAT
        cmp     edx,ebx
        jae     fdz_out                 ; more entries than any volume has
        div     ebx
        sub     eax,2                   ; the two that are not clusters
        jae     fdz_cap
        xor     eax,eax
fdz_cap:
        cmp     ecx,eax
        jbe     fdz_out
        mov     ecx,eax
fdz_out:
        mov     [g_totclus],ecx
        ret

;=====================================================================
; fd_which - which row of fd_sizes is the BPB in g_*?  -> AL, or CF if
;            it is not a format FORMAT makes.
;=====================================================================
fd_which:
        push    ecx
        push    edi
        xor     ecx,ecx
        mov     edi,OFFSET fd_sizes
fdw_row:
        movzx   eax,word ptr [edi+FS_TOTAL]
        cmp     eax,[g_totsec]
        jne     fdw_next
        movzx   eax,byte ptr [edi+FS_SPT]
        cmp     eax,[g_spt]
        jne     fdw_next
        movzx   eax,byte ptr [edi+FS_HEADS]
        cmp     eax,[g_heads]
        je      fdw_found
fdw_next:
        add     edi,FS_LEN
        inc     ecx
        cmp     ecx,FS_COUNT
        jb      fdw_row
        pop     edi
        pop     ecx
        stc
        ret
fdw_found:
        mov     al,cl
        pop     edi
        pop     ecx
        clc
        ret

;---------------------------------------------------------------------
; fd_sayname - the capacity in fd_row, and the end of its line
;---------------------------------------------------------------------
fd_sayname:
        push    edx
        mov     edx,[fd_row]
        add     edx,FS_NAME
        call    puts
        call    fm_crlf
        pop     edx
        ret

;=====================================================================
; fd_newbpb - g_* from fd_row.  A diskette is FAT12 whatever its size.
;=====================================================================
fd_newbpb:
        mov     esi,[fd_row]
        mov     byte ptr [fat_kind],12
        mov     dword ptr [g_rsvd],1
        mov     dword ptr [g_nfats],2
        movzx   eax,word ptr [esi+FS_ROOTENT]
        mov     [g_rootent],eax
        movzx   eax,byte ptr [esi+FS_SPC]
        mov     [g_spc],eax
        mov     al,[esi+FS_MEDIA]
        mov     [g_media],al
        movzx   eax,byte ptr [esi+FS_SPF]
        mov     [g_spf],eax
        movzx   eax,word ptr [esi+FS_TOTAL]
        mov     [g_totsec],eax
        movzx   eax,byte ptr [esi+FS_SPT]
        mov     [g_spt],eax
        movzx   eax,byte ptr [esi+FS_HEADS]
        mov     [g_heads],eax
        call    fm_derive
        ret

;=====================================================================
; fd_newboot - a boot sector in boot_sec for the volume in g_*.
;
; It boots nothing: what it runs is a message and a wait for a key.
; SYS replaces it with one that loads the system, and takes the BPB
; across when it does.
;=====================================================================
fd_newboot:
        pushad
        call    fm_bootbase
        mov     eax,[g_totsec]
        mov     [edi+13h],ax
        mov     eax,[g_spf]
        mov     [edi+16h],ax

        ; the serial number: the clock, which is what makes two disks
        ; formatted a minute apart different disks
        call    fm_serial               ; -> EAX
        mov     edi,[boot_sec]
        mov     [edi+27h],eax
        mov     word ptr [edi+1FEh],0AA55h
        call    fd_oldboot              ; none of it on 160K or 320K by /F:
        popad
        ret

;---------------------------------------------------------------------
; fd_oldboot - 160K or 320K asked for by /F: (fd_eight), and no /S:
;              boot_sec's extended BPB, 26h to 3Dh (its 29h, the serial
;              number, the label and "FAT12"), cleared, and CF set.
;              Otherwise nothing changes, and CF is clear.  MS-DOS 6.22
;              writes these diskettes' boot sector with no extended BPB,
;              over a format it keeps too, and with /S one that has it
;              (measured, FM64: run\w5a622 A01-A03, A07, A12, w5d622
;              D03, w5e622 E05, E07, w5m622).  Registers kept.
;---------------------------------------------------------------------
fd_oldboot:
        cmp     byte ptr [fd_eight],0
        je      fob_keep
        cmp     byte ptr [sysit],0
        jne     fob_keep
        pushad
        mov     edi,[boot_sec]
        add     edi,26h
        mov     ecx,3Eh - 26h
        xor     eax,eax
        rep     stosb
        popad
        stc
        ret
fob_keep:
        clc
        ret

;=====================================================================
; fat_fresh - FATs for a volume nothing is carried over from.  The
;             tracks in bad_tracks are marked.  CF on I/O error.
;
; Only a diskette comes this way, so the FAT is FAT12 and all of it
; fits the work buffer.
;=====================================================================
fat_fresh:
        pushad
        mov     edi,[fat_work]
        mov     ecx,[g_spf]
        shl     ecx,7
        xor     eax,eax
        rep     stosd
        mov     esi,[fat_work]
        mov     al,[g_media]
        mov     [esi],al
        mov     word ptr [esi+1],0FFFFh

        xor     ebp,ebp                 ; EBP = track
ffr_track:
        cmp     ebp,160
        jae     ffr_write
        bt      dword ptr [bad_tracks],ebp
        jnc     ffr_next
        mov     eax,ebp
        imul    eax,[g_spt]             ; its first sector
        mov     ecx,[g_spt]
ffr_sec:
        cmp     eax,[g_datastart]
        jb      ffr_secnext
        push    eax
        sub     eax,[g_datastart]
        xor     edx,edx
        div     dword ptr [g_spc]
        add     eax,2
        mov     edi,eax
        call    get12
        cmp     eax,0FF7h
        je      ffr_marked
        mov     eax,edi
        mov     ebx,0FF7h
        call    set12
        inc     dword ptr [v_bad]
ffr_marked:
        pop     eax
ffr_secnext:
        inc     eax
        dec     ecx
        jnz     ffr_sec
ffr_next:
        inc     ebp
        jmp     short ffr_track

ffr_write:
        mov     esi,[fat_work]
        call    fat_putall
        jc      ffr_fail
        popad
        clc
        ret
ffr_fail:
        popad
        stc
        ret

;---------------------------------------------------------------------
; fat_putall - the whole FAT at ESI, to every copy.  CF on I/O error.
;---------------------------------------------------------------------
fat_putall:
        pushad
        xor     ebp,ebp
fpa_copy:
        mov     eax,ebp
        imul    eax,[g_spf]
        add     eax,[g_rsvd]
        mov     edx,eax
        mov     ebx,esi
        mov     ecx,[g_spf]
        call    sec_write
        jc      fpa_fail
        inc     ebp
        cmp     ebp,[g_nfats]
        jb      fpa_copy
        popad
        clc
        ret
fpa_fail:
        popad
        stc
        ret

;=====================================================================
; fat_carry - FATs for a volume that had a format: every entry freed
;             but the ones marked bad, which stay marked, or under /C
;             and /Q together are tested here and now.  CF on I/O
;             error.
;
; A FAT THAT CANNOT BE READ CARRIES NOTHING.  Its marks are lost with
; it, and the surface check that follows a full format finds them
; again; after a quick one they are simply gone, which is the price
; of quick.
;=====================================================================
fat_carry:
        pushad
        cmp     byte ptr [fat_kind],12
        je      fcy_12

        ; FAT16 and FAT32: a run of sectors at a time
        mov     dword ptr [fc_esize],2
        mov     dword ptr [fc_bad],0FFF7h
        mov     dword ptr [fc_mask],0FFFFh
        cmp     byte ptr [fat_kind],32
        jne     fcy_sized
        mov     dword ptr [fc_esize],4
        mov     dword ptr [fc_bad],0FFFFFF7h
        mov     dword ptr [fc_mask],0FFFFFFFh
fcy_sized:
        xor     ebp,ebp                 ; EBP = sector within the FAT
fcy_run:
        mov     ecx,[g_spf]
        sub     ecx,ebp
        jz      fcy_done
        cmp     ecx,CHUNK_SECS
        jbe     fcy_n
        mov     ecx,CHUNK_SECS
fcy_n:
        mov     [fc_n],ecx
        mov     edx,[g_rsvd]
        add     edx,ebp
        mov     ebx,[fat_work]
        call    sec_read
        jnc     fcy_got
        mov     edi,[fat_work]
        mov     ecx,[fc_n]
        shl     ecx,7
        xor     eax,eax
        rep     stosd
fcy_got:
        ; the entries in this run, and the cluster the first one is
        mov     eax,ebp
        shl     eax,9
        xor     edx,edx
        div     dword ptr [fc_esize]
        mov     edi,eax                 ; EDI = cluster
        mov     eax,[fc_n]
        shl     eax,9
        xor     edx,edx
        div     dword ptr [fc_esize]
        mov     ecx,eax                 ; ECX = entries
        mov     esi,[fat_work]
fcy_entry:
        mov     eax,[esi]
        and     eax,[fc_mask]
        xor     ebx,ebx                 ; EBX = what it becomes
        cmp     eax,[fc_bad]
        jne     fcy_put
        call    fc_keep
        jc      fcy_put
        mov     ebx,[fc_bad]
fcy_put:
        cmp     dword ptr [fc_esize],4
        je      fcy_put32
        mov     [esi],bx
        jmp     short fcy_step
fcy_put32:
        mov     [esi],ebx
fcy_step:
        add     esi,[fc_esize]
        inc     edi
        dec     ecx
        jnz     fcy_entry

        or      ebp,ebp                 ; the two entries that are not
        jnz     fcy_out                 ; clusters
        mov     esi,[fat_work]
        movzx   eax,byte ptr [g_media]
        cmp     dword ptr [fc_esize],4
        je      fcy_res32
        or      eax,0FF00h
        mov     [esi],ax
        mov     word ptr [esi+2],0FFFFh
        jmp     short fcy_out
fcy_res32:
        or      eax,0FFFFF00h
        mov     [esi],eax
        mov     dword ptr [esi+4],0FFFFFFFFh
fcy_out:
        xor     esi,esi                 ; ESI = copy
fcy_copy:
        mov     eax,esi
        imul    eax,[g_spf]
        add     eax,[g_rsvd]
        add     eax,ebp
        mov     edx,eax
        mov     ebx,[fat_work]
        mov     ecx,[fc_n]
        call    sec_write
        jc      fcy_fail
        inc     esi
        cmp     esi,[g_nfats]
        jb      fcy_copy
        add     ebp,[fc_n]
        jmp     fcy_run

        ; FAT12: all of it at once, and the new one built beside it
fcy_12:
        cmp     dword ptr [g_spf],CHUNK_SECS
        ja      fcy_fail
        mov     edx,[g_rsvd]
        mov     ebx,[fat_work]
        mov     ecx,[g_spf]
        call    sec_read
        jnc     fcy_12got
        mov     edi,[fat_work]
        mov     ecx,[g_spf]
        shl     ecx,7
        xor     eax,eax
        rep     stosd
fcy_12got:
        mov     edi,[chunk_buf]
        mov     ecx,[g_spf]
        shl     ecx,7
        xor     eax,eax
        rep     stosd
        mov     dword ptr [fc_bad],0FF7h
        mov     edi,2                   ; EDI = cluster
fcy_12lp:
        mov     eax,[g_totclus]
        add     eax,2
        cmp     edi,eax
        jae     fcy_12done
        mov     esi,[fat_work]
        mov     eax,edi
        call    get12
        cmp     eax,0FF7h
        jne     fcy_12next
        call    fc_keep
        jc      fcy_12next
        mov     esi,[chunk_buf]
        mov     eax,edi
        mov     ebx,0FF7h
        call    set12
fcy_12next:
        inc     edi
        jmp     short fcy_12lp
fcy_12done:
        mov     esi,[chunk_buf]
        mov     al,[g_media]
        mov     [esi],al
        mov     word ptr [esi+1],0FFFFh
        call    fat_putall
        jc      fcy_fail
fcy_done:
        popad
        clc
        ret
fcy_fail:
        popad
        stc
        ret

;---------------------------------------------------------------------
; fc_keep - cluster EDI was marked bad.  CF clear if the mark stays,
;           and it has been counted.  Everything kept.
;---------------------------------------------------------------------
fc_keep:
        push    eax
        cmp     edi,2
        jb      fck_no
        mov     eax,[g_totclus]
        add     eax,2
        cmp     edi,eax
        jae     fck_no                  ; past the end: not a cluster
        cmp     byte ptr [keepmarks],0
        jne     fck_yes
        cmp     byte ptr [quick],0
        je      fck_no                  ; the surface check will say
        call    fc_test
        jnc     fck_no                  ; it reads: the mark was wrong
fck_yes:
        inc     dword ptr [v_bad]
        pop     eax
        clc
        ret
fck_no:
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; fc_test - read every sector of cluster EDI.  CF if one will not.
;---------------------------------------------------------------------
fc_test:
        pushad
        mov     eax,edi
        sub     eax,2
        imul    eax,[g_spc]
        add     eax,[g_datastart]
        mov     edx,eax
        mov     esi,[g_spc]
fct_lp:
        mov     ebx,[scratch]
        mov     ecx,1
        call    sec_read
        jc      fct_bad
        inc     edx
        dec     esi
        jnz     fct_lp
        popad
        clc
        ret
fct_bad:
        popad
        stc
        ret

;---------------------------------------------------------------------
; get12 - ESI = a FAT12 FAT, EAX = cluster -> EAX = its entry
; set12 - ...and EBX = what to make it
;---------------------------------------------------------------------
get12:
        push    ebx
        mov     ebx,eax
        shr     ebx,1
        add     ebx,eax                 ; cluster * 3 / 2
        movzx   ebx,word ptr [esi+ebx]
        test    al,1
        jz      g12_even
        shr     ebx,4
g12_even:
        and     ebx,0FFFh
        mov     eax,ebx
        pop     ebx
        ret

set12:
        push    eax
        push    ebx
        push    ecx
        push    edx
        mov     edx,eax
        shr     edx,1
        add     edx,eax
        mov     cx,[esi+edx]
        and     ebx,0FFFh
        test    al,1
        jnz     s12_odd
        and     cx,0F000h
        or      cx,bx
        jmp     short s12_put
s12_odd:
        and     cx,000Fh
        shl     ebx,4
        or      cx,bx
s12_put:
        mov     [esi+edx],cx
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        ret

;=====================================================================
; sec_read / sec_write - ECX sectors at volume sector EDX, to or from
;                        EBX.  CF on error, and io_crit the CERR_* code
;                        of it (NO_CRIT after a call that worked), for
;                        fm_iomsg to name.  All registers kept.
;
; A volume with a letter goes by INT 25h and 26h, which are the
; kernel's own path and keep its caches honest.  A diskette that is
; being made has no letter to go by, and is the one volume whose
; sectors and whose drive's sectors are the same numbers.  INT 25h and
; 26h fail with the CERR_* code in AL, and 21h/F1h with the extended
; error in AX, which is 13h more.
;=====================================================================
sec_read:
        pushad
        cmp     byte ptr [raw_io],0
        jne     srd_raw
        call    sec_here
        int     25h
        jmp     short sec_out
srd_raw:
        mov     eax,0F10Dh
        jmp     short sec_raw
sec_write:
        pushad
        cmp     byte ptr [raw_io],0
        jne     swr_raw
        call    sec_here
        int     26h
        jmp     short sec_out
swr_raw:
        mov     eax,0F10Eh
sec_raw:
        mov     edi,ebx
        mov     ebx,edx
        add     ebx,[raw_base]          ; where the volume starts on the
        movzx   edx,byte ptr [fd_bios]  ; disk: 0 for a diskette
        int     21h
        jnc     sec_out
        sub     al,13h                  ; extended error -> CERR_*
        stc
sec_out:
        mov     byte ptr [io_crit],NO_CRIT
        jnc     sec_done
        mov     [io_crit],al
sec_done:
        popad
        ret

;--- sec_here - AL = tgt_log for INT 25h or 26h, after a call to INT 21h
;--- from below the caller's stack pointer.  THE KERNEL RUNS fm_crit
;--- BELOW THE STACK POINTER OF THE LAST INT 21h, and INT 25h and 26h
;--- do not move that mark (DOS\INT21.INC sets r3_lastesp in i21_native
;--- only).  A diskette taken out at the label question had the INT 25h
;--- of fm_putlabel raise a critical error, and fm_crit's frame went in
;--- over sec_read's return address, left there by the 0Dh before it:
;--- "Program fault: exception 0E at 00000000" (FM64, run\oldpm-E2 and
;--- run\newpm-E2).  21h/19h does nothing but move the mark.  AH lost.
sec_here:
        mov     ah,19h
        int     21h
        mov     al,[tgt_log]
        ret

;---------------------------------------------------------------------
; zero_range - ECX sectors of zeroes starting at volume sector EAX.
;              CF on I/O error.
;---------------------------------------------------------------------
zero_range:
        pushad
        push    eax
        push    ecx
        mov     edi,[chunk_buf]         ; which has been read into since
        mov     ecx,CHUNK_SECS * 128
        xor     eax,eax
        rep     stosd
        pop     ecx
        pop     eax
        mov     edx,eax
zr_lp:
        or      ecx,ecx
        jz      zr_ok
        mov     ebp,CHUNK_SECS
        cmp     ecx,ebp
        jae     zr_have
        mov     ebp,ecx
zr_have:
        push    ecx
        mov     ebx,[chunk_buf]
        mov     ecx,ebp
        call    sec_write
        pop     ecx
        jc      zr_fail
        add     edx,ebp
        sub     ecx,ebp
        jmp     short zr_lp
zr_ok:
        popad
        clc
        ret
zr_fail:
        popad
        stc
        ret

;---------------------------------------------------------------------
; mark_fat - write EBX into cluster EAX's FAT entry, in every copy.
;            CF on I/O error.  mf_same says the entry held that value
;            already.  FAT12 rewrites the whole (small) FAT; FAT16/32
;            read-modify-write one sector.
;---------------------------------------------------------------------
mark_fat:
        pushad
        mov     byte ptr [mf_same],0
        cmp     byte ptr [fat_kind],12
        je      mf_12
        mov     esi,eax                 ; ESI = cluster
        mov     edi,ebx                 ; EDI = value
        shl     eax,1                   ; byte offset: *2 or *4
        cmp     byte ptr [fat_kind],32
        jne     mf_ofs
        shl     eax,1
mf_ofs:
        mov     ebp,eax
        shr     ebp,9                   ; EBP = sector within a copy
        mov     edx,ebp
        add     edx,[g_rsvd]
        mov     ebx,[fat_work]          ; copy 0 supplies the sector
        mov     ecx,1
        call    sec_read
        jc      mf_fail
        shl     esi,1                   ; the offset again (EAX gone)
        cmp     byte ptr [fat_kind],32
        jne     mf_ofs2
        shl     esi,1
mf_ofs2:
        and     esi,1FFh
        add     esi,[fat_work]
        cmp     byte ptr [fat_kind],32
        je      mf_32
        mov     eax,edi
        cmp     [esi],ax
        je      mf_held
        mov     [esi],ax
        jmp     short mf_wr
mf_32:
        mov     eax,[esi]
        and     eax,0FFFFFFFh
        cmp     eax,edi
        je      mf_held
        mov     [esi],edi
mf_wr:
        xor     esi,esi                 ; ESI = copy number now
mf_wlp:
        mov     eax,esi
        imul    eax,[g_spf]
        add     eax,[g_rsvd]
        add     eax,ebp
        mov     edx,eax
        mov     ebx,[fat_work]
        mov     ecx,1
        call    sec_write
        jc      mf_fail
        inc     esi
        cmp     esi,[g_nfats]
        jb      mf_wlp
        popad
        clc
        ret

mf_12:
        ; the whole FAT12 FAT fits the work buffer with room to spare
        mov     edi,eax
        mov     edx,[g_rsvd]
        mov     ebx,[fat_work]
        mov     ecx,[g_spf]
        call    sec_read
        jc      mf_fail
        mov     esi,[fat_work]
        mov     eax,edi
        call    get12
        mov     ebx,[esp+16]            ; PUSHAD's EBX: the value
        and     ebx,0FFFh
        cmp     eax,ebx
        je      mf_held
        mov     eax,edi
        call    set12
        call    fat_putall
        jc      mf_fail
        popad
        clc
        ret
mf_held:
        mov     byte ptr [mf_same],1
        popad
        clc
        ret
mf_fail:
        popad
        stc
        ret

;---------------------------------------------------------------------
; verify_hard - a chunk read failed: take its ECX sectors at EDX one
;               at a time and mark each failing sector's cluster bad.
;               CF only if the FAT itself cannot be written.
;---------------------------------------------------------------------
verify_hard:
        pushad
        mov     esi,edx                 ; ESI = sector, EDI = count
        mov     edi,ecx
        mov     dword ptr [v_lastbad],-1
vh_lp:
        or      edi,edi
        jz      vh_ok
        mov     edx,esi
        mov     ebx,[chunk_buf]
        mov     ecx,1
        call    sec_read
        jnc     vh_step
        mov     eax,esi                 ; the cluster it lives in
        sub     eax,[g_datastart]
        xor     edx,edx
        div     dword ptr [g_spc]
        add     eax,2
        mov     ecx,[g_totclus]         ; the sectors past the last
        inc     ecx                     ; cluster are in none: no entry
        cmp     eax,ecx                 ; to mark, and one past the FAT's
        ja      vh_step                 ; end must not be written
        cmp     eax,[v_lastbad]         ; one mark per cluster
        je      vh_step
        mov     [v_lastbad],eax
        mov     ebx,0FFF7h              ; BAD, sized per FAT below
        cmp     byte ptr [fat_kind],32
        jne     vh_val
        mov     ebx,0FFFFFF7h
vh_val:
        cmp     byte ptr [fat_kind],12
        jne     vh_mark
        mov     ebx,0FF7h
vh_mark:
        call    mark_fat
        jc      vh_fail
        cmp     byte ptr [mf_same],0    ; a mark that was carried over
        jne     vh_step                 ; has been counted
        inc     dword ptr [v_bad]
vh_step:
        inc     esi
        dec     edi
        jmp     short vh_lp
vh_ok:
        popad
        clc
        ret
vh_fail:
        popad
        stc
        ret

;---------------------------------------------------------------------
; root32_lba - EAX = first sector of the FAT32 root cluster
;---------------------------------------------------------------------
root32_lba:
        mov     eax,[g_rootclus]
        sub     eax,2
        imul    eax,[g_spc]
        add     eax,[g_datastart]
        ret

;---------------------------------------------------------------------
; fm_percent - v_done of v_total, printed when the number moves
; fm_wipepct - and the line it was on, blank again, if there is one
;              (v_pct is 0FFh when there is not)
;---------------------------------------------------------------------
fm_percent:
        pushad
        mov     eax,[v_done]
        mov     ecx,100
        mul     ecx
        div     dword ptr [v_total]
        cmp     al,[v_pct]
        je      fpc_out
        mov     [v_pct],al
        mov     dl,13
        mov     ah,02h
        int     21h
        movzx   eax,byte ptr [v_pct]
        call    pdec
        mov     edx,OFFSET msg_pct
        call    puts
fpc_out:
        popad
        ret

fm_wipepct:
        cmp     byte ptr [v_pct],0FFh
        je      fwp_none
        mov     byte ptr [v_pct],0FFh
        pushad
        mov     dl,13
        mov     ah,02h
        int     21h
        mov     edx,OFFSET msg_wipe
        call    puts
        mov     dl,13
        mov     ah,02h
        int     21h
        popad
fwp_none:
        ret

;=====================================================================
; fm_exfat - an exFAT volume across the partition fh_start / fh_len of
;            disk fd_bios, from nothing.  The warning has been answered.
;
; EVERYTHING GOES BY THE DISK'S NUMBER (raw_io), not by the letter:
; until the boot sector is down there is no exFAT volume for the letter
; to be, and what was there a moment ago - FAT, or nothing - is not what
; is being written.  The kernel is told at the end (F1h AL=2), when
; there is something to mount.
;=====================================================================
fm_exfat:
        mov     eax,[fh_len]
        mov     [exf_len],eax
        mov     eax,[fh_start]
        mov     [exf_start],eax
        mov     eax,[want_clus]
        mov     [exf_cbytes],eax
        call    exf_layout
        jc      fm_exnofit
        xor     ah,ah                   ; the line a FAT volume gets
        mov     ecx,[exf_len]
        call    fm_hdline
        call    fm_serial
        mov     [exf_serial],eax
        mov     eax,[fat_work]
        mov     [exf_buf],eax
        mov     byte ptr [exf_lcount],0
        mov     byte ptr [raw_io],1
        mov     dword ptr [v_bad],0
        call    exf_write
        jc      fm_ioerr

;--- every cluster past the system files read, the bad ones marked ---
        cmp     byte ptr [quick],0
        jne     fmx_label
        mov     eax,[exf_used]
        add     eax,2
        call    exf_clus2sec
        mov     edx,eax                 ; EDX = the first sector to read
        mov     eax,[exf_nclus]
        sub     eax,[exf_used]
        imul    eax,[exf_spc]
        mov     [v_total],eax
        mov     dword ptr [v_done],0
        mov     byte ptr [v_pct],0FFh
        mov     dword ptr [v_lastbad],-1
fmx_vlp:
        mov     eax,[v_total]
        sub     eax,[v_done]
        jz      fmx_vend
        mov     ecx,CHUNK_SECS
        cmp     eax,ecx
        jae     fmx_vhave
        mov     ecx,eax
fmx_vhave:
        mov     ebx,[chunk_buf]
        call    sec_read
        jnc     fmx_vgood
        call    fm_exbadrun             ; sector by sector, marking
        jc      fm_ioerr
fmx_vgood:
        add     edx,ecx
        add     [v_done],ecx
        call    fm_percent
        jmp     fmx_vlp
fmx_vend:
        call    fm_wipepct

;--- the label: as typed, case and all, as exFAT keeps it ------------
fmx_label:
        mov     edx,OFFSET msg_done
        call    puts
        call    fm_getlabel
        jz      fmx_type
        movzx   ecx,byte ptr [lbl_len]
        mov     [exf_lcount],cl
        mov     esi,OFFSET lbl_name
        mov     edi,OFFSET exf_lchars
        rep     movsb
        call    exf_setlabel
        jc      fm_ioerr

;--- the partition table says exFAT, and the kernel is told ----------
fmx_type:
        mov     al,PT_EXFAT
        call    fm_settype
        call    fm_remount
        jc      fm_ioerr

        ; the numbers FAT's report has, in its order (fm_finish)
        call    fm_getsep
        call    fm_crlf
        mov     eax,[exf_cbytes]
        mov     [v_cbytes],eax
        mov     eax,[exf_nclus]
        mul     dword ptr [v_cbytes]
        mov     ebx,OFFSET msg_total
        call    fm_num
        mov     eax,[v_bad]
        mov     ebx,OFFSET msg_bad
        call    fm_bytesln
        mov     eax,[exf_nclus]
        sub     eax,[exf_used]
        sub     eax,[v_bad]
        mov     [v_left],eax
        mul     dword ptr [v_cbytes]
        mov     ebx,OFFSET msg_avail
        call    fm_num
        call    fm_crlf
        mov     eax,[v_cbytes]
        xor     edx,edx
        mov     ebx,OFFSET msg_unit
        call    fm_num
        mov     eax,[v_left]
        xor     edx,edx
        mov     ebx,OFFSET msg_units
        call    fm_num
        mov     eax,[exf_serial]
        call    fm_pserial
        jmp     fm_exit

fm_exnofit:
        mov     edx,OFFSET msg_exnofit
        jmp     fm_die
fm_exsys:
        mov     edx,OFFSET msg_exsys
        jmp     fm_die
fm_nochange:
        mov     edx,OFFSET msg_nochange
        jmp     fm_die

;---------------------------------------------------------------------
; fm_exbadrun - a chunk of ECX sectors at EDX would not read: each sector
;               on its own, and the cluster of each one that will not
;               marked bad.  CF if a mark cannot be written.
;---------------------------------------------------------------------
fm_exbadrun:
        pushad
        mov     esi,edx
        mov     edi,ecx
fxb_lp:
        or      edi,edi
        jz      fxb_ok
        mov     edx,esi
        mov     ebx,[chunk_buf]
        mov     ecx,1
        call    sec_read
        jnc     fxb_step
        mov     eax,esi
        sub     eax,[exf_heap]
        xor     edx,edx
        div     dword ptr [exf_spc]
        add     eax,2                   ; the cluster
        cmp     eax,[v_lastbad]
        je      fxb_step
        mov     [v_lastbad],eax
        call    exf_markbad
        jc      fxb_fail
        inc     dword ptr [v_bad]
fxb_step:
        inc     esi
        dec     edi
        jmp     fxb_lp
fxb_ok:
        popad
        clc
        ret
fxb_fail:
        popad
        stc
        ret

; what EXFMT.INC reads and writes through: the volume's own sectors, the
; way everything else in this program reaches them
exf_wr:
        jmp     sec_write
exf_rd:
        jmp     sec_read

;---------------------------------------------------------------------
; fm_fattype - the partition table, made to say the FAT fh_layout made
;              (fat_kind), spelled as FDISK spells it: past the disk's
;              CHS reach (fh_dsk's DSK_CHS) 0Ch for FAT32 and 0Eh for
;              the others; inside it 0Bh, 01h for FAT12, and for FAT16
;              DOS's own rule - 06h when a primary ends past sector
;              65535 or a logical drive is 65536 sectors or more, 04h
;              otherwise.  fm_gettype says which kind the entry is.
;---------------------------------------------------------------------
fm_fattype:
        push    eax
        push    edx
        call    fm_gettype              ; -> st_log
        mov     edx,[fh_start]
        add     edx,[fh_len]            ; EDX = one past its end
        jc      fft2_lba
        cmp     edx,dword ptr [fh_dsk+DSK_CHS]
        ja      fft2_lba
        mov     al,PT_FAT32
        cmp     byte ptr [fat_kind],32
        je      fft2_set
        mov     al,PT_FAT12
        cmp     byte ptr [fat_kind],12
        je      fft2_set
        cmp     byte ptr [st_log],0     ; a logical drive by its size, a
        je      fft2_dos                ; primary by where it ends
        mov     edx,[fh_len]
fft2_dos:
        mov     al,PT_FAT16S
        cmp     edx,10000h
        jb      fft2_set
        mov     al,PT_FAT16B
        jmp     short fft2_set
fft2_lba:
        mov     al,PT_FAT32L
        cmp     byte ptr [fat_kind],32
        je      fft2_set
        mov     al,PT_FAT16L
fft2_set:
        call    fm_settype
        pop     edx
        pop     eax
        ret

;--- fm_gettype - AL = the type byte the table gives the volume at
;--- fh_start, 0 when nothing says (a GPT entry, a disk with no table,
;--- a read that failed); st_log = 1 when the entry is a logical
;--- drive's.  fm_settype's walk, writing nothing.
fm_gettype:
        mov     byte ptr [st_get],1
        xor     al,al
        call    fm_settype
        mov     byte ptr [st_get],0
        mov     al,[st_type]
        ret

;---------------------------------------------------------------------
; fm_settype - AL = a partition type: the entry that describes the
;              volume at fh_start on fd_bios is made that type.  A
;              primary's is in sector 0, a logical drive's in its own
;              link of the extended chain.  A GPT disk keeps Basic Data,
;              which is FAT and exFAT both, and a disk with no table -
;              the volume at sector 0 - has nothing to say it in.
;              Failures are quiet: the volume is made, and the type is a
;              label on it.  Preserves all.
;---------------------------------------------------------------------
fm_settype:
        pushad
        mov     [st_type],al
        mov     byte ptr [st_log],0
        cmp     dword ptr [fh_start],0
        je      fst_out
        xor     ebx,ebx
        mov     edi,[scratch]
        call    fm_absrd
        jc      fst_out
        mov     esi,[scratch]
        cmp     word ptr [esi+1FEh],0AA55h
        jne     fst_out
        ; the primaries, and the GPT's protective entry among them
        lea     edx,[esi+PART_OFF]
        mov     ecx,PART_MAX
        xor     ebp,ebp                 ; EBP = the extended container
fst_prim:
        mov     al,[edx+PE_TYPE]
        cmp     al,PT_GPT
        je      fst_out
        cmp     al,PT_EXTENDED
        je      fst_ext
        cmp     al,PT_EXTENDEDL
        jne     fst_notext
fst_ext:
        mov     ebp,[edx+PE_START]
        jmp     short fst_pnext
fst_notext:
        or      al,al
        jz      fst_pnext
        mov     eax,[edx+PE_START]
        cmp     eax,[fh_start]
        jne     fst_pnext
        cmp     byte ptr [st_get],0     ; this one, only asked about
        je      fst_pset
        mov     al,[edx+PE_TYPE]
        mov     [st_type],al
        jmp     fst_out
fst_pset:
        mov     al,[st_type]            ; this one: sector 0 is rewritten
        mov     [edx+PE_TYPE],al
        xor     ebx,ebx
        mov     edi,[scratch]
        call    fm_abswr
        jmp     fst_out
fst_pnext:
        add     edx,PE_LEN
        loop    fst_prim
        ; the logical drives, link by link: entry 0 counts from the link,
        ; entry 1 from the container
        or      ebp,ebp
        jz      fst_out
        mov     ebx,ebp
        mov     ecx,64                  ; a chain no longer than this, or a
fst_link:                               ; chain that loops ends here
        mov     edi,[scratch]
        call    fm_absrd
        jc      fst_out
        mov     esi,[scratch]
        cmp     word ptr [esi+1FEh],0AA55h
        jne     fst_out
        mov     eax,[esi+PART_OFF+PE_START]
        add     eax,ebx
        cmp     eax,[fh_start]
        jne     fst_lnext
        cmp     byte ptr [esi+PART_OFF+PE_TYPE],0
        je      fst_lnext
        mov     byte ptr [st_log],1
        cmp     byte ptr [st_get],0
        je      fst_lset
        mov     al,[esi+PART_OFF+PE_TYPE]
        mov     [st_type],al
        jmp     short fst_out
fst_lset:
        mov     al,[st_type]
        mov     [esi+PART_OFF+PE_TYPE],al
        call    fm_abswr
        jmp     short fst_out
fst_lnext:
        mov     eax,[esi+PART_OFF+PE_LEN+PE_START]
        or      eax,eax
        jz      fst_out
        lea     ebx,[ebp+eax]
        loop    fst_link
fst_out:
        popad
        ret

;---------------------------------------------------------------------
; fm_absrd / fm_abswr - one sector of disk fd_bios: EBX = its LBA from
;                       the start of the DISK, EDI -> 512 bytes.  CF on
;                       failure.  Preserves all.
;---------------------------------------------------------------------
fm_absrd:
        pushad
        mov     eax,0F10Dh
        jmp     short fab_go
fm_abswr:
        pushad
        mov     eax,0F10Eh
fab_go:
        movzx   edx,byte ptr [fd_bios]
        mov     ecx,1
        int     21h
        popad
        ret

;---------------------------------------------------------------------
; fm_serial - EAX = a serial number out of the clock, for fh_boot,
;             fd_newboot and fm_newserial: the time and the date, each as
;             CX:DX, added - and never the one this run gave the last
;             disk, which a clock that has not moved would give again
;             (two quick formats from a file, in an emulator: FM64).
;             Every other register is kept.
;---------------------------------------------------------------------
fm_serial:
        push    ecx
        push    edx
        mov     ah,2Ch
        int     21h
        push    ecx
        shl     ecx,16
        mov     cx,dx
        push    ecx
        mov     ah,2Ah
        int     21h
        shl     ecx,16
        mov     cx,dx
        pop     eax
        add     eax,ecx
        cmp     eax,[last_serial]
        jne     fse_new
        inc     eax
fse_new:
        mov     [last_serial],eax
        pop     ecx
        pop     edx
        pop     ecx
        ret

; fm_num - EDX:EAX in decimal, the thousands grouped with num_sep and
; the whole right-aligned in FN_WIDTH columns, as MS-DOS 6.22's FORMAT
; prints its numbers; then the '$' text at EBX.  Registers kept.
fm_num:
        pushad
        mov     edi,OFFSET dec_buf + DEC_LEN - 1
        mov     byte ptr [edi],'$'
        mov     ecx,edx                 ; ECX:EAX = the number
        mov     esi,10
        mov     ebp,3                   ; digits to go before a separator
fn_div:
        push    eax                     ; the high half divided first, its
        mov     eax,ecx                 ; remainder carried into the low
        xor     edx,edx
        div     esi
        mov     ecx,eax
        pop     eax
        div     esi
        dec     edi
        add     dl,'0'
        mov     [edi],dl
        mov     edx,eax
        or      edx,ecx
        jz      fn_pad
        dec     ebp
        jnz     fn_div
        mov     ebp,3
        dec     edi
        mov     dl,[num_sep]
        mov     [edi],dl
        jmp     short fn_div
fn_pad:
        cmp     edi,OFFSET dec_buf + DEC_LEN - 1 - FN_WIDTH
        jbe     fn_put
        dec     edi
        mov     byte ptr [edi],' '
        jmp     short fn_pad
fn_put:
        mov     edx,edi
        call    puts
        mov     edx,[esp+16]            ; PUSHAD's EBX: the text
        call    puts
        popad
        ret

; fm_getsep - num_sep = the country's thousands separator (21h/38h,
; offset 7), as MEM and CHKDSK take it; a comma if there is none, or if
; it is the '$' that would end the line.  Registers kept.
fm_getsep:
        pushad
        mov     edx,OFFSET ctry_buf
        mov     ax,3800h
        int     21h
        jc      fgs_out
        mov     al,[ctry_buf+7]
        or      al,al
        jz      fgs_out
        cmp     al,'$'
        je      fgs_out
        mov     [num_sep],al
fgs_out:
        popad
        ret

        INCLUDE EXFMT.INC

; puts - the '$' string at EDX
puts:
        push    eax
        mov     ah,09h
        int     21h
        pop     eax
        ret

; fm_putc - the character in DL.  Registers kept.
fm_putc:
        push    eax
        mov     ah,02h
        int     21h
        pop     eax
        ret

; pdec - EAX printed in unsigned decimal
pdec:
        pushad
        mov     edi,OFFSET dec_buf + 11
        mov     byte ptr [edi],'$'
        mov     ebx,10
pd_div:
        xor     edx,edx
        div     ebx
        dec     edi
        add     dl,'0'
        mov     [edi],dl
        or      eax,eax
        jnz     pd_div
        mov     edx,edi
        call    puts
        popad
        ret

; phex4 - AX printed as four hex digits
phex4:
        pushad
        mov     ecx,4
        shl     eax,16
ph4_lp:
        rol     eax,4
        mov     dl,al
        and     dl,0Fh
        add     dl,'0'
        cmp     dl,'9'
        jbe     ph4_put
        add     dl,7
ph4_put:
        call    fm_putc
        dec     ecx
        jnz     ph4_lp
        popad
        ret

; fm_crit - our INT 24h handler: everything fails, nothing is asked
fm_crit:
        mov     al,CERR_FAIL
        iretd

; fm_upcase - AL lower -> upper
fm_upcase:
        cmp     al,'a'
        jb      fu_out
        cmp     al,'z'
        ja      fu_out
        sub     al,20h
fu_out:
        ret

; fm_crlf
fm_crlf:
        push    edx
        mov     edx,OFFSET msg_crlf
        call    puts
        pop     edx
        ret

; fm_eputs - the '$'-ended string at EDX to standard error.  Registers
; kept.
fm_eputs:
        pushad
        xor     ecx,ecx
fep_len:
        cmp     byte ptr [edx+ecx],'$'
        je      fep_put
        inc     ecx
        jmp     short fep_len
fep_put:
        call    fm_ewrite
        popad
        ret

; fm_ewrite - ECX bytes at EDX to standard error.  Registers kept.
fm_ewrite:
        pushad
        mov     ebx,2
        mov     ah,40h
        int     21h
        popad
        ret

;--- fm_yesno - msg_warn and the answer -> AL its first character in
;--- upper case, ZF if Y.  EDX lost.
fm_yesno:
        mov     edx,OFFSET msg_warn
        call    puts
        call    fm_answer
        cmp     al,'Y'
        ret

;--- fm_answer - an answer read as MS-DOS 6.22's FORMAT reads one,
;--- measured (F51A): a line, through 21h/0Ch and 0Ah, so that keys
;--- pressed before the question are not the answer, the answer is
;--- edited and seen until ENTER, and from a file it is the next line,
;--- the rest of it read and thrown away.  Y, "y" and "yes" are yes;
;--- anything else, ENTER alone too, is not.  -> AL = the line's first
;--- character in upper case, 0 if the line is empty; the line in
;--- line_in.  EDX lost.
fm_answer:
        mov     al,ANS_ROOM
        ; fm_readline - the same with AL = line_in's room, the CR in it
fm_readline:
        mov     edx,OFFSET line_in
        mov     [line_in],al
        mov     byte ptr [line_in+1],0  ; nothing left from the last line
        mov     ax,0C0Ah                ; to be offered again by 0Ah
        int     21h
        call    fm_crlf
        xor     eax,eax
        cmp     byte ptr [line_in+1],0
        je      fan_out
        mov     al,[line_in+2]
        call    fm_upcase
fan_out:
        ret

;--- fm_ineof - CF if standard input has nothing more to give: a file
;--- read to its end (21h/4406h), the NUL device, or no handle 0 at all
;--- (21h/4400h).  The keyboard, and any other device, can still be
;--- typed at.  Registers kept.
fm_ineof:
        pushad
        mov     eax,4400h
        xor     ebx,ebx                 ; handle 0
        int     21h
        jc      fie_end
        test    dl,80h
        jz      fie_file
        test    dl,04h                  ; the NUL device
        jnz     fie_end
        jmp     short fie_more
fie_file:
        mov     eax,4406h
        xor     ebx,ebx
        int     21h
        jc      fie_end
        or      al,al
        jz      fie_end                 ; 00h: all of it read
fie_more:
        popad
        clc
        ret
fie_end:
        popad
        stc
        ret

;=====================================================================
; Data
;=====================================================================
boot_sec    dd  0                       ; BSS carve-outs
fat_work    dd  0
chunk_buf   dd  0
scratch     dd  0
exf_buf     dd  0                       ; EXFMT.INC's work buffer: fat_work

tgt_log     db  NO_DRIVE                ; 0-based logical drive
fat_kind    db  0                       ; 12, 16 or 32
g_media     db  0
quick       db  0                       ; /Q
quick_sw    db  0                       ; ...as the command line had it
sysit       db  0                       ; /S
uncond      db  0                       ; /U
retest      db  0                       ; /C
bflag       db  0                       ; /B
fsize       db  NO_SIZE                 ; /F: - a row of fd_sizes
want_fs     db  0                       ; /FS: - FSW_*
fh_under32  db  0                       ; fh_layout: FAT32 was refused for
                                        ; a partition under 512MB
st_type     db  0                       ; fm_settype's type
st_get      db  0                       ; ...1: fm_gettype's, read not set
st_log      db  0                       ; ...the entry was a logical drive's
fh_bytype   db  0                       ; fh_layout: FSW_* by the type byte
            db  0,0,0
want_clus   dd  0                       ; /A: - bytes a cluster, 0 = the size's

floppy      db  0                       ; the target is a diskette drive
fd_bios     db  0                       ; ...this one, 0 or 1
fd_type     db  0                       ; FDT_*
has_fs      db  0                       ; the disk in it has a format
fd_have     db  0                       ; ...this row of fd_sizes
fd_want     db  0                       ; the row being made
raw_io      db  0                       ; sectors go by drive, not letter
fresh_hd    db  0                       ; a partition given a volume from
                                        ; nothing: no mark in its FAT is one
fh_want     db  0                       ; fh_letterof's drive number
fh_alias    db  0                       ; the BIOS drive the disk came up as
hd_blank    db  0                       ; a partition with no format
fd_eight    db  0                       ; /F:160 or /F:320 (fm_diskette)
raw_base    dd  0                       ; ...and where the volume starts on
                                        ; the drive, for the raw path
fh_len      dd  0                       ; the fresh volume's sectors
fh_start    dd  0                       ; ...and its first
fh_model    db  24 dup(0)               ; 21h/F1h AL=24h's answer, unused
fh_dsk      db  DSK_LEN dup(0)          ; the disk it is on
fresh       db  0                       ; nothing is carried over
keepmarks   db  0                       ; bad cluster marks stay
mf_same     db  0                       ; mark_fat changed nothing
            db  0,0
fd_row      dd  0                       ; -> the row being made

g_rsvd      dd  0                       ; the BPB, pulled apart
g_nfats     dd  0
g_rootent   dd  0
g_spc       dd  0
g_spf       dd  0
g_totsec    dd  0
g_rootclus  dd  0
g_fsinfo    dd  0
g_bkboot    dd  0
g_spt       dd  0
g_heads     dd  0
g_rootstart dd  0
g_rootsecs  dd  0
g_datastart dd  0
g_totclus   dd  0

fc_esize    dd  0                       ; fat_carry: bytes an entry,
fc_bad      dd  0                       ; the bad mark at that width,
fc_mask     dd  0                       ; the bits that are the entry,
fc_n        dd  0                       ; and sectors in this run

v_total     dd  0                       ; the verify pass
v_done      dd  0
v_bad       dd  0                       ; bad CLUSTERS found
v_lastbad   dd  0
v_cbytes    dd  0                       ; bytes per cluster (report)
v_free      dd  0                       ; usable clusters (report)
v_pct       db  0FFh                    ; the percent shown, 0FFh = none
            db  0,0,0
lbl_lba     dd  0
last_serial dd  0                       ; fm_serial's last number

bad_tracks  dd  BAD_TRACKS_DW dup(0)    ; a bit a track, 160 of them

v_left      dd  0                       ; usable clusters left after /S
vflag       db  0                       ; /V was given
lbl_given   db  0                       ; ...with a label, in lbl_name
lbl_len     db  0                       ; the label's length, 0 = none
exit_rc     db  0                       ; FORMAT's errorlevel at the end
fd_rc       db  0                       ; ...4 if this diskette failed
io_crit     db  NO_CRIT                 ; the last I/O failure's CERR_*
lbl_name    db  11 dup(' ')             ; the label, blank-padded
num_sep     db  ','                     ; the thousands separator, 38h's
lbl_bad     db  '*?/\|.,;:+=[]()&^<>"'  ; what a label cannot have: LABEL's
.ERRE   ($ - lbl_bad) EQ LBL_BADLEN, <LBL_BADLEN is not lbl_bad's length>
line_in     db  LBL_ROOM, 0             ; fm_readline's 0Ah buffer: an
            db  LBL_ROOM dup(0)         ; answer, or a label
sw_at       dd  0                       ; the switch being read, for
sw_left     dd  0                       ; fm_badsw: where, and the tail left
sw_list     dd  0                       ; its own bad-value message, or 0
arf_in0     dd  0                       ; fm_arf: handle 0 kept aside
arf_key     db  0                       ; ...and the key, to show
dec_buf     db  DEC_LEN dup(0)
drv_rec     db  DRV_LEN dup(0)
fs_path     db  'A:\',0                 ; fm_freenow's 7303h
fs_rec      db  F73_SIZE dup(0)
ctry_buf    db  34 dup(0)               ; 21h/38h's country block

; What a diskette can be.  The order is /F:'s and fd_can's.
fd_sizes:
        dw      160, 320
        db      8, 1, 40, 1
        dw      64
        db      1, 0FEh, FDM_360
        db      '160K$  '
        dw      180, 360
        db      9, 1, 40, 1
        dw      64
        db      2, 0FCh, FDM_360
        db      '180K$  '
        dw      320, 640
        db      8, 2, 40, 2
        dw      112
        db      1, 0FFh, FDM_360
        db      '320K$  '
        dw      360, 720
        db      9, 2, 40, 2
        dw      112
        db      2, 0FDh, FDM_360
        db      '360K$  '
        dw      720, 1440
        db      9, 2, 80, 2
        dw      112
        db      3, 0F9h, FDM_720
        db      '720K$  '
        dw      1200, 2400
        db      15, 2, 80, 1
        dw      224
        db      7, 0F9h, FDM_1200
        db      '1.2M$  '
        dw      1440, 2880
        db      18, 2, 80, 1
        dw      224
        db      9, 0F0h, FDM_1440
        db      '1.44M$ '
        dw      2880, 5760
        db      36, 2, 80, 2
        dw      240
        db      9, 0F0h, FDM_2880
        db      '2.88M$ '
        ; DMF: a 1.44M disk with 21 sectors a track, and Microsoft's
        ; layout to the byte - 2K clusters, 16 root entries, three
        ; sectors a FAT - so that what is made here is what every DMF
        ; reader expects.  FDF_BEGIN knows it by the 21 sectors on an
        ; FDM_1440 medium.  It is never a drive's default: a disk only
        ; becomes DMF when /F: says so or when it was DMF already.
        dw      1680, 3360
        db      21, 2, 80, 4
        dw      16
        db      3, 0F0h, FDM_1440
        db      '1.68M$ '

; by FDT_*: the rows a drive can make, a bit each, and the one it
; makes when nothing says otherwise.  Words, for DMF's bit 8
fd_can      dw  0, 0Fh, 2Fh, 10h, 150h, 1D0h
fd_default  db  0, 3, 5, 4, 6, 7

; The boot sector of a disk with no system on it.  Sixteen-bit code,
; so it is bytes: EB 3C 90 jumps over the BPB to 3Eh, which sets up a
; stack, prints the message through INT 10h, waits for a key and asks
; the BIOS to boot again.
boot_stub:
        db      0EBh, 3Ch, 90h
        ; THE OEM NAME IS ONE MS-DOS TRUSTS, as Setup's is.  MS-DOS 6.22,
        ; run in QEMU, refused a hard disk volume named PMDOS0.6
        ; ("Invalid media type") and reads one named MSDOS5.0.
        db      'MSDOS5.0'
        db      25 dup(0)               ; 0Bh-23h: the BPB, filled in
        db      0, 0, 29h               ; 24h drive, 25h, 26h signature
        dd      0                       ; 27h serial number
        db      'NO NAME    '           ; 2Bh label
        db      'FAT12   '              ; 36h
        db      0FAh                    ; 3Eh cli
        db      31h, 0C0h               ;     xor ax,ax
        db      8Eh, 0D0h               ;     mov ss,ax
        db      0BCh, 00h, 7Ch          ;     mov sp,7C00h
        db      0FBh                    ;     sti
        db      8Eh, 0D8h               ;     mov ds,ax
        db      0BEh, 61h, 7Ch          ;     mov si,7C61h
        db      0FCh                    ;     cld
        db      0ACh                    ; 4Dh lodsb
        db      08h, 0C0h               ;     or al,al
        db      74h, 09h                ;     jz 5Bh
        db      0B4h, 0Eh               ;     mov ah,0Eh
        db      0BBh, 07h, 00h          ;     mov bx,7
        db      0CDh, 10h               ;     int 10h
        db      0EBh, 0F2h              ;     jmp 4Dh
        db      30h, 0E4h               ; 5Bh xor ah,ah
        db      0CDh, 16h               ;     int 16h
        db      0CDh, 19h               ;     int 19h
        db      'This is not a system disk.',13,10
        db      'Change it and press a key.',13,10,0
BOOT_STUBLEN    EQU     $ - boot_stub

msg_isdrv   db  13,10,'That disk is drive '
msg_isdrv_l db  'A:',13,10,'$'
msg_warn    db  13,10
            db  'WARNING: ALL DATA ON DRIVE '
warn_drv    db  'A'
            db  ': WILL BE LOST!',13,10
            db  'Proceed with Format (Y/N)? ','$'
msg_insert  db  'Insert the diskette to format in drive '
ins_drv     db  'A'
            db  ':',13,10
            db  'and press ENTER when ready...','$'
msg_formatting db 'Formatting ','$'     ; fm_sayword's, 6.22's words
msg_verifying db 'Verifying ','$'
msg_quicking db 'QuickFormatting ','$'
msg_kline   db  'K',13,10,'$'           ; ...and fm_hdline's size units
msg_mline   db  'M',13,10,'$'
msg_chkhd   db  13,10                   ; a hard disk's: a blank line first
msg_chkfmt  db  'Checking existing disk format.',13,10,'$' ; a diskette's
msg_noquick db  'No format to reuse: formatting every track.',13,10,'$'
msg_noqfmt  db  'Invalid existing format.',13,10
            db  'This disk cannot be QuickFormatted.',13,10
            db  'Proceed with Unconditional Format (Y/N)? ','$'
msg_pct     db  ' percent completed','$'
msg_wipe    db  '                     ','$'
msg_label   db  13,10,'Label for this volume (up to 11 characters, ENTER for none)? ','$'
msg_done    db  13,10,'Format complete.',13,10,'$'
msg_another db  'Format another (Y/N)? ','$'     ; 6.22's words
msg_qanother db 'QuickFormat another (Y/N)? ','$' ; ...under /Q, 6.22's
msg_total   db  ' bytes of disk space',13,10,'$'
msg_bad     db  ' bytes lost to bad sectors',13,10,'$'
msg_used    db  ' bytes taken by the system',13,10,'$'
msg_avail   db  ' bytes free',13,10,'$'
msg_unit    db  ' bytes to a cluster',13,10,'$'
msg_units   db  ' clusters free',13,10,'$'
msg_serial  db  'Volume serial number: ','$'
msg_usage   db  'Formats a disk for use with PM-DOS.',13,10,13,10
            db  'FORMAT drive: [/V[:label]] [/Q] [/U] [/F:size] [/B | /S] [/C]',13,10
            db  '              [/FS:type] [/A:size]',13,10,13,10
            db  '  /V[:label]  Specifies the volume label.',13,10
            db  '  /Q          Performs a quick format.',13,10
            db  '  /U          Performs an unconditional format.',13,10
            db  '  /F:size     Specifies the size of the floppy disk to format (such',13,10
            db  '              as 160, 180, 320, 360, 720, 1.2, 1.44, 1.68, 2.88).',13,10
            db  '  /B          Accepted for older batch files, and does nothing.',13,10
            db  '  /S          Copies system files to the formatted disk.',13,10
            db  '  /C          Tests clusters that are currently marked "bad."',13,10
            db  '  /FS:type    Makes the volume FAT, FAT32 or EXFAT.',13,10
            db  '  /A:size     Sets the cluster size, from 512 to 32M (4K, 32K...).',13,10,13,10,'$'
msg_nosys   db  'System not transferred (SYS.COM would not run)',13,10,'$'
fm_comspec  db  'COMSPEC=',0
fm_sysname  db  'SYS.COM',0
sys_path    db  SYSPATH_MAX dup(0)      ; where SYS.COM turned out to be
sys_tail    db  16 dup(0)               ; " d:" as EXEC wants it
sys_blk     db  16 dup(0)               ; and the parameter block
msg_baddrv  db  'Invalid drive specification',13,10,'$'
msg_noparm  db  'Required parameter missing',13,10,'$'
; fm_errword's, and the switch or the word after them
msg_badsw   db  'Invalid switch - ','$'
msg_toomany db  'Too many parameters - ','$'
msg_badfmt  db  'Parameter format not correct - ','$'
msg_badval  db  'Parameter value not allowed - ','$'
msg_noval   db  'Required parameter missing - ','$'
msg_badfs   db  'Invalid file system for /FS (FAT, FAT32 or EXFAT)',13,10,'$'
msg_badclus db  'Invalid cluster size for /A (512, 1K, 2K ... 32K;'
            db  ' up to 32M for EXFAT)',13,10,'$'
msg_nosupp  db  'Parameters not supported.',13,10,'$'
msg_compat  db  13,10                   ; a hard disk's: a blank line first
msg_compatd db  'Parameters not compatible.',13,10,'$' ; a diskette's
msg_fixcompat db 13,10,'Parameters not compatible',13,10
            db  'with fixed disk.',13,10,'$'
msg_term    db  'Format terminated.',13,10,'$'
msg_lbl8    db  'A 160K or 320K diskette cannot have a volume label.',13,10,'$'
msg_iscur   db  'Cannot format the current drive',13,10,'$'
msg_nofit   db  'No FAT layout fits a volume of this size',13,10,'$'
msg_under32 db  'FAT32 needs a partition of 512MB or more',13,10,'$'
msg_exnofit db  'No exFAT layout fits a volume of this size',13,10,'$'
msg_exsys   db  'An exFAT volume cannot be made bootable',13,10,'$'
msg_nochange db 'The filesystem on this drive cannot be changed',13,10,'$'
msg_fsdisk  db  'A diskette can only be FAT',13,10,'$'
msg_badlbl  db  'Invalid Volume ID.',13,10,'$'
msg_notmnt  db  'Invalid media or Track 0 bad - disk unusable.',13,10
            db  '(No readable BPB on this volume)',13,10,'$'
msg_track0  db  13,10,'Invalid media or Track 0 bad - disk unusable.',13,10,'$'
msg_wprot   db  13,10,'Write protect error',13,10,'$'
msg_arfwp   db  13,10,'Write protect error writing drive '
arf_drv     db  'A'
            db  13,10,'$'
msg_arfq    db  'Abort, Retry, Fail?','$'
msg_notrdy  db  13,10,'Drive not ready',13,10,'$'
msg_ioerr   db  13,10,'Format failure',13,10,'$'
msg_crlf    db  13,10,'$'

img_end:                                ; the BSS begins here

_FMT    ENDS
        END
