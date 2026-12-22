;=====================================================================
; RMIOCTL.INC - 44h, IOCTL, behind the stack slots
;
; Included from RMDOS.ASM after RMDEV3.INC.  It was RMFILE2.INC's, in
; front of the slots, until 2026-12-09, when that room was down to
; nothing and 440Ch for PRN, 440Fh, 4410h and 4411h were still to come
; (KERN3.TXT, the seventh pass).  Nothing else reaches into it: the
; dispatch table names fn44.  Each call answers as the kernel's does
; (INT21.INC, fn44), which is MS-DOS 6.22's, measured (KERN3\src\
; K3D.ASM, K3G.ASM, K3M.ASM).
;=====================================================================

;--- 44h IOCTL --------------------------------------------------------
; Windows asks 4400h about every handle it opens to find out whether
; it is talking to a file or to the console, and behaves differently
; for the answer.  The rest of the family is device control: the
; drivers CONFIG.SYS loaded are reached by 01h, 02h, 03h, 06h, 07h and
; 0Ch (f44_drv*), the printers by 0Ch and 10h, the drives by 08h, 09h,
; 0Dh, 0Eh, 0Fh and 11h.
fn44:
        mov     al,byte ptr [bp+F_AX]
        or      al,al
        jz      f44_get
        cmp     al,1
        je      f44_set
        cmp     al,2
        je      f44_ioin
        cmp     al,3
        je      f44_ioout
        cmp     al,0Ch
        je      f44_genchar
        cmp     al,6
        je      f44_instat
        cmp     al,7
        je      f44_outstat
        cmp     al,8
        je      f44_changeable
        cmp     al,9
        je      f44_remote
        cmp     al,0Ah
        je      f44_hremote
        cmp     al,0Bh
        je      f44_retry
        cmp     al,0Dh
        je      f44_generic
        cmp     al,0Eh
        je      f44_drvmap
        cmp     al,0Fh
        je      f44_drvset
        cmp     al,10h
        je      f44_qchar
        cmp     al,11h
        je      f44_qblk
        jmp     i21_unsup
f44_get:
        call    i21_hsft
        ; A FILE IS AT LOCUS 2 AND A DEVICE AT 4 for 59h (fn59), as the
        ; kernel's f44_get has them.
        mov     byte ptr [rd_callloc],2
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jz      f44_gloc
        mov     byte ptr [rd_callloc],4
f44_gloc:
        ; THE FLAGS WORD'S LOW BYTE, AND A DEVICE'S HEADER'S HIGH BYTE, as
        ; DOS builds the answer (DOS4SRC dos\ioctl.asm, ioctl_read): a
        ; file's high byte - no-inherit, 5701h's no-date, a redirector's
        ; 80h - is not shown.  6.22: a file opened 3D80h, 1042h, answers
        ; 0042h, PRN (00C0h) A0C0h; WfW's redirector's file 004Ah
        ; (measured, SFT36.TXT T1, T2).  Until 2026-12-21 the entry kept
        ; the answer itself, and this gave it back less no-inherit.
        movzx   dx,byte ptr [si+SFT_DEVINFO]    ; sft_setdev, drv_setsft
        test    dl,80h                          ; and sub_fromdir wrote it
        jz      f44_gfile
        call    drv_attr                        ; -> AX, the header's word
        mov     dh,ah
f44_gfile:
        mov     [bp+F_DX],dx
        mov     [bp+F_AX],dx
        jmp     i21_ok
f44_set:
        ; THE DEVICE'S FLAGS BYTE, AS MS-DOS 6.22 SETS IT: DL replaces the
        ; low byte of the entry's flags word, with 80h - a device - kept,
        ; and AL answers the byte it had: AX = 44h:old (DOS4SRC
        ; dos\ioctl.asm; measured, CLK54.TXT 2.1: CON answers 44D3h, and
        ; DX = 0000h leaves it 0080h).  So a program can take away what
        ; the header gave - the console's input and output, the NUL bit,
        ; the clock bit - as well as set raw mode, and 3Fh and 40h read
        ; and write this DOS's own devices as 6.22's READDEV and WRTDEV
        ; do with the bits given (dev_rbits, dev_wbits, RMDEV3.INC; a
        ; loaded driver's: drv_read, drv_write).  Refused as 6.22 refuses
        ; (CLK54.TXT 2.2, 2.3): a handle not open 6; a redirector's file
        ; 1 whatever DX is, at the network's locus, as Windows for
        ; Workgroups' redirector's file; DH not 0, 13; a file 1.  Until
        ; 2026-12-21 this set the raw bit alone, a file was answered
        ; with nothing done, and AX stayed 4401h (AFTER-REVIEW item 54
        ; Q2); the kernel's f44_set.
        call    i21_hsft
        call    sft_isnet
        je      f44_snet
        cmp     byte ptr [bp+F_DX+1],0
        jne     f44_sdata
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jz      f44_unsup               ; a file has no device byte to set
        mov     byte ptr [rd_callloc],4 ; a device: 59h's locus (fn59)
        mov     al,byte ptr [si+SFT_DEVINFO]
        mov     byte ptr [bp+F_AX],al   ; AX = 44h:the byte it had
        mov     al,byte ptr [bp+F_DX]
        or      al,80h                  ; still a device
        mov     byte ptr [si+SFT_DEVINFO],al
        jmp     i21_ok
f44_sdata:
        mov     ax,ERR_BADDATA
        jmp     i21_fail
f44_snet:
        mov     ax,ERR_FUNC
        call    i21_fail
        mov     byte ptr [rd_callloc],3 ; the network's: rs_end writes it
        mov     byte ptr [rd_callerr],2
        ret
f44_instat:
        call    i21_hsft
        call    f44_isclk
        je      f44_clkin
        mov     al,DVC_INSTAT
        call    f44_drvstat
        jmp     i21_okal                  ; it is busy
f44_clkin:                                ; CLOCK$: AX = 0000h, as MS-DOS
        jmp     i21_okw0                  ; 6.22's answers (DEV47.TXT 2.4)
f44_outstat:
        call    i21_hsft
        call    f44_isclk
        je      f44_clkout
        mov     al,DVC_OUTSTAT
        call    f44_drvstat
        jmp     i21_okal

;--- 07h ON CLOCK$ IS A CRITICAL ERROR, as MS-DOS 6.22's clock driver
;--- answers the output status: "unknown command" (DI = 3), writing to
;--- a character device, CLOCK$'s own header shown (rd_clkhdr) and all
;--- four answers offered - Abort and Retry while ^P echoes, as rd_ccrit
;--- asks.  Retry asks again; Ignore is AX = 01FFh and Fail FFFFh, and
;--- neither fails the call; Abort ends the program (measured, DEV47.TXT
;--- 2.4).  The kernel's f44_clkout.  Until 2026-12-21 CLOCK$ was 2.
f44_clkout:
        mov     bl,[rd_cerr]            ; the call's, before the question
f44k_ask:
        mov     byte ptr [rd_xcode],3   ; unknown command
        mov     word ptr [rcr_hdp],OFFSET rd_clkhdr
        mov     ax,0BF00h               ; ^P's echo off: all four
        cmp     byte ptr [rd_pflag],0
        je      f44k_go
        mov     ah,97h                  ; on: Abort and Retry
f44k_go:
        push    bx
        call    rcr_given               ; -> AL (RMNET3.INC)
        pop     bx
        mov     word ptr [rd_f59],010Dh         ; unknown, unknown, and
        mov     byte ptr [rd_f59+2],04h         ; abort, as rd_ccrit
        cmp     al,CRA_RETRY
        je      f44k_ask
        mov     word ptr [bp+F_AX],01FFh        ; Ignore
        cmp     al,CRA_FAIL
        jne     f44k_said
        mov     word ptr [bp+F_AX],0FFFFh       ; Fail
f44k_said:
        test    byte ptr [rd_cerr],RCE_ABORT
        jnz     f44k_out
        mov     [rd_cerr],bl            ; a Fail here is not the call's
f44k_out:
        jmp     i21_ok

;--- f44_isclk - SI = an SFT -> ZF if it is CLOCK$, and not a
;--- redirector's file.  Every register is kept.
f44_isclk:
        call    sft_isnet
        je      f44c_no
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jz      f44c_no
        cmp     byte ptr [si+SFT_DRIVE],DEV_CLOCK
        ret
f44c_no:
        or      sp,sp                   ; NZ
        ret

;--- f44_isdrv - SI = an SFT -> CF clear if it is a loaded driver ----
;--- A redirector's file is not, whatever it keeps where SFF_* would be.
f44_isdrv:
        call    sft_isnet
        je      f44i_no
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jz      f44i_no
        cmp     byte ptr [si+SFT_DRIVE],DEV_DRV
        jne     f44i_no
        clc
        ret
f44i_no:
        stc
        ret

;--- f44_drvstat - SI = an SFT, AL = the status request -> AL = 00h if
;--- a loaded driver answers busy, FFh otherwise.  A driver that fails
;--- the request is not busy for the asking.
f44_drvstat:
        call    f44_isdrv
        jc      f44s_ready
        call    drv_short
        jc      f44s_ready
        test    ax,DVS_BUSY
        jz      f44s_ready
        mov     al,00h
        ret
f44s_ready:
        mov     al,0FFh
        ret

;--- 02h and 03h: IOCTL read and write, DS:DX the buffer, CX the count,
;--- AX what moved.  Only a loaded driver whose header says it takes
;--- IOCTL requests; anything else is "invalid function", as DOS says
;--- of a device without the bit.  This is the call IFSMGR.386 makes
;--- of IFSHLP.SYS (RMDEV.INC).
f44_ioin:
        mov     al,DVC_IOCTLIN
        jmp     short f44_io
f44_ioout:
        mov     al,DVC_IOCTLOUT
f44_io:
        call    i21_hsft
        call    f44_isdrv
        jc      f44_unsup
        push    ax
        call    drv_attr                ; the header's (the entry's flags
        test    ax,DVA_IOCTL            ; word has only the low byte)
        pop     ax
        jz      f44_unsup
        mov     cx,[bp+F_CX]
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
        call    drv_xfer
        jc      f44_drverr
        jmp     i21_okcx
f44_drverr:
        call    drv_err
        jmp     i21_fail

;--- 0Ch: the generic IOCTL for a character device.  CH the category,
;--- CL the function, DS:DX the parameter block, SI and DI passed on.
;--- A loaded driver whose header has the generic IOCTL bit; PRN and
;--- LPTn (f44_prnioc); anything else 1.
f44_genchar:
        call    i21_hsft
        call    f44_isdrv
        jc      f44_prnioc
        call    drv_attr
        test    ax,DVA_GENIOCTL
        jz      f44_unsup
        push    fs
        push    bp
        mov     bx,bp                   ; BX = the frame, BP = the packet
        sub     sp,RQ_ROOM
        mov     bp,sp
        call    rq_zero
        mov     byte ptr [bp+RQ_LEN],RQ_GLEN
        mov     byte ptr [bp+RQ_CMD],DVC_GENIOCTL
        mov     ax,[bx+F_CX]
        mov     byte ptr [bp+RQ_GMINOR],al
        mov     byte ptr [bp+RQ_GCAT],ah
        mov     ax,[bx+F_SI]
        mov     word ptr [bp+RQ_GSI],ax
        mov     ax,[bx+F_DI]
        mov     word ptr [bp+RQ_GDI],ax
        mov     ax,[bx+F_DX]
        mov     word ptr [bp+RQ_GPKT],ax
        mov     ax,[bx+F_DS]
        mov     word ptr [bp+RQ_GPKT+2],ax
        lfs     di,dword ptr [si+SFT_DEVPTR]
        mov     ax,ss
        mov     es,ax
        push    bx
        mov     bx,bp
        call    drv_call
        pop     bx
        lea     sp,[bp+RQ_ROOM]
        pop     bp
        pop     fs
        jc      f44_drverr
        jmp     i21_ok

;--- 0Ch on PRN or LPTn: category 05h, the printer's iteration count -
;--- 45h sets it from the word at DS:DX, 65h puts it there; any other
;--- function "bad command" (f44_badcmd).  MS-DOS 6.22's PRN starts at
;--- 80 (measured, K3G.ASM).  The count is kept and given back, as the
;--- kernel's f44_prnioc keeps it; how long a printer is waited for is
;--- still the BIOS's time-out (rd_chrout).  Until 2026-12-09 this was
;--- 1 for PRN, and PRN's header said it had no generic IOCTL.
f44_prnioc:
        call    f44_lpt                 ; -> BX = the printer, times two
        mov     ax,[bp+F_CX]
        cmp     ah,05h
        jne     f44_badcmd
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
        cmp     al,45h
        je      fpi_set
        cmp     al,65h
        jne     f44_badcmd
        mov     ax,[rd_prniter+bx]
        mov     es:[di],ax
        jmp     i21_ok
fpi_set:
        mov     ax,es:[di]
        mov     [rd_prniter+bx],ax
        jmp     i21_ok

;--- 10h: would 0Ch do CX for the handle BX?  PRN and LPTn: 0545h and
;--- 0565h yes, any other "bad command".  Any other handle - the
;--- console, AUX, NUL, a loaded driver's, a file - 1, as MS-DOS 6.22
;--- answers for CON and COM1 and the kernel's f44_qchar for all of them.
f44_qchar:
        call    i21_hsft
        call    f44_lpt
        cmp     word ptr [bp+F_CX],0545h
        je      f44q_yes
        cmp     word ptr [bp+F_CX],0565h
        jne     f44_badcmd
f44q_yes:
        jmp     i21_ok

;--- f44_lpt - SI = an open handle's SFT -> BX = its printer's number
;--- times two (PRN and LPT1 0), or no return: a handle that is not PRN
;--- or LPTn ends the call with 1.  LPTn keeps its own name in the entry
;--- (sdo_unit, RMDEV3.INC), PRN its own.
f44_lpt:
        call    sft_isnet
        je      f44l_no
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jz      f44l_no
        cmp     byte ptr [si+SFT_DRIVE],DEV_PRN
        jne     f44l_no
        movzx   bx,byte ptr [si+SFT_NAME+3]     ; "LPT2": its digit
        sub     bl,'1'
        cmp     bl,3
        jb      f44l_unit
        xor     bl,bl                   ; PRN: the first
f44l_unit:
        add     bx,bx
        ret
f44l_no:
        pop     ax                      ; our caller's return
        jmp     f44_unsup

;--- f44_badcmd - a generic IOCTL function the device has not got: CF,
;--- AX = 5 and 59h 22, "bad command", as MS-DOS 6.22 answers (K3G) and
;--- the kernel's f44_badcmd.
f44_badcmd:
        mov     word ptr [bp+F_AX],ERR_ACCESS
        mov     word ptr [rd_lasterr],ERR_BADFUNC
        or      word ptr [bp+F_FL],FL_CF
        ret

;--- 08h: can the media be changed?  AX = 0 removable, 1 fixed.  Out of
;--- the volume table, with no mount: a floppy drive with no disk in it
;--- must answer, not read.
f44_changeable:
        call    f44_notnet
        call    f44_vol
        jc      f44_baddrv
        mov     word ptr [bp+F_AX],1
        test    byte ptr [si+VOL_FLAGS],VF_FLOPPY
        jz      f44_fixed
        mov     word ptr [bp+F_AX],0
f44_fixed:
        jmp     i21_ok

;--- 09h: is the drive somebody else's?  DX = the device attributes of
;--- the driver behind the drive, bit 12 remote: 1000h and nothing else
;--- for a redirector's drive (a share, the CD-ROM), as MS-DOS 6.22
;--- answers it (measured, 2026-12-04); for a drive of this DOS's own,
;--- which is still checked, its driver's word (f44_word, 2026-12-09:
;--- K3D.ASM).  It said 0 until then, and 08C2h for a RAM disk.
f44_remote:
        mov     al,byte ptr [bp+F_BX]
        call    drv_arg
        call    net_drive
        jz      f44r_ours
        mov     word ptr [bp+F_DX],1000h
        jmp     i21_ok
f44r_ours:
        call    vol_row                 ; (RMDISK.INC)
        jc      f44_baddrv
        call    f44_word
        mov     [bp+F_DX],dx
        jmp     i21_ok

;--- f44_word - SI = a drive's row in the volume table -> DX = the word
;--- 4409h answers for it, the kernel's f44_word: IO.SYS's disk driver's,
;--- 08C2h, for a disk the BIOS reaches, a USB disk and a MOUNTed image;
;--- 0800h, RAMDRIVE.SYS's, for a 32-bit driver's memory unit (RAMDISK.SYS);
;--- a loaded driver's unit its own header's word.  Everything else kept.
f44_word:
        mov     dx,08C2h                ; PMDOS.INC's DEV_ATTR_DISK
        test    byte ptr [si+VOL_FLAGS],VF_DRIVER
        jz      f44w_out
        cmp     byte ptr [si+VOL_UNIT],VU_MEM
        je      f44w_mem
        cmp     byte ptr [si+VOL_UNIT],VU_IMG
        jae     f44w_out                ; an image, a USB disk
        cmp     dword ptr [si+VOL_DRVHDR],0
        je      f44w_out
        push    es
        push    di
        les     di,dword ptr [si+VOL_DRVHDR]
        mov     dx,es:[di+4]            ; the header's attribute word
        pop     di
        pop     es
        ret
f44w_mem:
        mov     dx,0800h                ; PMDOS.INC's DEV_ATTR_D32
f44w_out:
        ret

;--- f44_gendrv - the drive for the block IOCTLs, 0Dh, 0Eh, 0Fh and 11h:
;--- SI = its row and AL = the drive (0 = A:), or no return - the call
;--- ends 1 for a redirector's drive (a share, the CD-ROM) and for one
;--- whose word (f44_word) has not the generic IOCTL bit (a RAM disk),
;--- and 15 for no such drive.  The kernel's f44_gendrv, as MS-DOS 6.22
;--- answers all four for MSCDEX's letter and RAMDRIVE.SYS's (K3M.ASM).
f44_gendrv:
        mov     al,byte ptr [bp+F_BX]
        call    drv_arg
        call    net_drive
        jnz     f44g_unsup
        call    vol_row
        jc      f44g_bad
        push    dx
        call    f44_word
        test    dl,40h                  ; PMDOS.INC's DEV_ATTR_GENIOCTL
        pop     dx
        jz      f44g_unsup
        ret
f44g_bad:
        pop     ax                      ; our caller's return
        jmp     f44_baddrv
f44g_unsup:
        pop     ax
        jmp     f44_unsup

;--- 0Ah: is the HANDLE somebody else's?  DX = DOS's flags word for it,
;--- whose bit 15 says a redirector's file: the word itself, which 00h
;--- gives only the low byte of, with a device's header's high byte
;--- (6.22: CON 00D3h, opened 3D80h 10D3h, a file 5701h dated 4002h;
;--- measured, SFT36.TXT T2).
f44_hremote:
        call    i21_hsft
        mov     dx,[si+SFT_DEVINFO]
        mov     [bp+F_DX],dx
        jmp     i21_ok

;--- 0Bh: how hard to retry a locked region.  Accepted and forgotten.
f44_retry:
        jmp     i21_ok

;--- 0Eh: does the drive answer to another letter?  AL = 0 if it is the
;--- only one; otherwise the letter that has the drive now, 1 = A.
;--- 0Fh: make the letter asked about the one that has it, AL = that
;--- letter, or 0 for a drive with one letter.
;--- A MACHINE WITH ONE DISKETTE DRIVE HAS IT AS A: AND B:, and MS-DOS
;--- says so here: 1 for both, A: having it, until 0Fh gives it to B:
;--- (measured, K3M.ASM: 0Fh B: 2, then 0Eh A: and B: 2).  Windows 3.1
;--- asks, and takes a B: whose answer is not its own letter for no
;--- drive at all - the kernel gives B: a slot of its own whatever the
;--- machine has (FAT.INC, disk_scan), so RMDOS answered 0 and File
;--- Manager showed a second diskette drive.  How many there are is the
;--- BIOS's equipment word, which is where MS-DOS learns it too.  Which
;--- letter has the drive is kept for these two calls only (rd_fdown):
;--- no diskette swap is asked for, as the kernel asks for none.
f44_drvmap:
        call    f44_gendrv              ; -> SI, AL = the drive (0 = A)
        call    f44_onefd
        mov     al,0
        jc      f44m_set
        mov     al,[rd_fdown]
f44m_set:
        mov     byte ptr [bp+F_AX],al
        jmp     i21_ok
f44_drvset:
        call    f44_gendrv
        call    f44_onefd
        mov     ah,al
        mov     al,0
        jc      f44m_set
        inc     ah                      ; the letter asked about, 1 = A:
        mov     [rd_fdown],ah
        mov     al,ah
        jmp     short f44m_set

;--- f44_onefd - SI = a drive's row, AL = the drive (0 = A:): CF clear
;--- if it is A: or B: of a machine with one diskette drive (the BIOS's
;--- equipment word: drives present, and the count less one 0).  Every
;--- register kept.
f44_onefd:
        cmp     al,1
        ja      f44o_no
        test    byte ptr [si+VOL_FLAGS],VF_FLOPPY
        jz      f44o_no
        push    ax
        int     11h                     ; AX = the equipment word
        and     al,0C1h
        cmp     al,01h
        pop     ax
        jne     f44o_no
        ret                             ; (equal: CF clear)
f44o_no:
        stc
        ret

;--- 0Dh: the generic block device request.  CH = 08h is the disk
;--- category, and CL = 60h, get device parameters, is the one that
;--- is asked: DS:DX -> the block, special byte, device type, the
;--- attributes, the cylinders, the media type and then the BPB as
;--- the volume has it.  The volume is mounted for it, as DOS reads the
;--- disk for it too.  Everything else in the category is refused, and
;--- all of it for a drive without the generic IOCTL bit (f44_gendrv).
;---
;--- CALMIRA ASKS ALL OF THESE, 08h, 09h, 0Eh and 0Dh/60h, for every
;--- letter while it starts, and put up an "Error" form for each of
;--- the thirty-odd refusals (2026-10-05, the enhanced-mode sweep).  On
;--- MS-DOS 5 it starts clean.
f44_generic:
        call    f44_gendrv              ; -> SI, AL = the drive; no mount
        cmp     word ptr [bp+F_CX],0860h
        jne     f44_unsup
        ; A FLOPPY DRIVE IS NOT READ FOR THIS.  DOS answers 60h out of
        ; the driver's default table for a diskette drive, and so does
        ; this: a 1.44M diskette's BPB, whether or not there is a disk
        ; in the drive.  Mounting it here would read it, and an empty
        ; drive under Windows is a critical error nobody can answer -
        ; Calmira asks about A: while it starts, and did stop there.
        ; A hard disk is mounted (once, at the first use) and answers
        ; with its own BPB.
        test    byte ptr [si+VOL_FLAGS],VF_FLOPPY
        jnz     f44g_floppy
        call    rd_getvol               ; a hard disk: mounted, the BPB real
        jc      f44_baddrv
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
        mov     byte ptr es:[di+1],5    ; a fixed disk...
        mov     word ptr es:[di+2],1    ; ...which cannot be changed
        jmp     short f44g_type
f44g_floppy:
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
        mov     byte ptr es:[di+1],7    ; a 1.44M diskette drive
        mov     word ptr es:[di+2],0    ; changeable
        mov     word ptr es:[di+4],80   ; cylinders
        mov     byte ptr es:[di+6],0    ; media type: 1.44M
        mov     word ptr es:[di+7],SECSIZE
        mov     byte ptr es:[di+9],1    ; sectors per cluster
        mov     word ptr es:[di+0Ah],1  ; reserved
        mov     byte ptr es:[di+0Ch],2  ; FATs
        mov     word ptr es:[di+0Dh],224
        mov     word ptr es:[di+0Fh],2880
        mov     byte ptr es:[di+11h],0F0h
        mov     word ptr es:[di+12h],9  ; sectors per FAT
        mov     word ptr es:[di+14h],18 ; per track
        mov     word ptr es:[di+16h],2  ; heads
        mov     dword ptr es:[di+18h],0 ; hidden
        mov     dword ptr es:[di+1Ch],0 ; the 32-bit total: none
        jmp     i21_ok
f44g_type:
        movzx   eax,word ptr [si+VOL_SPT]
        movzx   ebx,word ptr [si+VOL_HEADS]
        mul     ebx                     ; EAX = sectors per cylinder
        mov     ebx,eax
        xor     ecx,ecx                 ; cylinders, 0 if there is no geometry
        or      ebx,ebx
        jz      f44g_cyl
        mov     eax,dword ptr [si+VOL_TOTSEC]
        xor     edx,edx
        div     ebx
        mov     ecx,eax
        cmp     ecx,0FFFFh
        jbe     f44g_cyl
        mov     ecx,0FFFFh
f44g_cyl:
        mov     es:[di+4],cx            ; cylinders
        mov     byte ptr es:[di+6],0    ; media type: other
        mov     word ptr es:[di+7],SECSIZE
        mov     al,[si+VOL_SPC]
        mov     es:[di+9],al
        mov     ax,[si+VOL_RSVD]
        mov     es:[di+0Ah],ax
        mov     al,[si+VOL_NFATS]
        mov     es:[di+0Ch],al
        mov     ax,[si+VOL_ROOTENT]
        mov     es:[di+0Dh],ax
        mov     eax,dword ptr [si+VOL_TOTSEC]
        xor     cx,cx                   ; the 16-bit count, when it fits
        cmp     eax,10000h
        jae     f44g_big
        mov     cx,ax
        xor     eax,eax                 ; ...and then the 32-bit one is 0
f44g_big:
        mov     es:[di+0Fh],cx
        mov     dword ptr es:[di+1Ch],eax
        mov     al,[si+VOL_MEDIA]
        mov     es:[di+11h],al
        mov     eax,dword ptr [si+VOL_SPF]
        cmp     byte ptr [si+VOL_FATTYPE],32
        jne     f44g_spf
        xor     eax,eax                 ; FAT32 says 0 here
f44g_spf:
        mov     es:[di+12h],ax
        mov     ax,[si+VOL_SPT]
        mov     es:[di+14h],ax
        mov     ax,[si+VOL_HEADS]
        mov     es:[di+16h],ax
        mov     eax,dword ptr [si+VOL_START]
        mov     dword ptr es:[di+18h],eax       ; hidden: the sectors before it
        jmp     i21_ok

;--- 11h: would 0Dh do CX for the drive BL?  Category 08h, function 60h
;--- - get device parameters, the one 0Dh has - yes; any other function
;--- of the category "bad command", any other category 1, as MS-DOS 6.22
;--- answers (K3G) and the kernel's f44_qblk.  A drive without the
;--- generic IOCTL bit: 1 (f44_gendrv).
f44_qblk:
        call    f44_gendrv
        cmp     byte ptr [bp+F_CX+1],08h
        jne     f44_unsup
        cmp     byte ptr [bp+F_CX],60h
        jne     f44_badcmd
        jmp     i21_ok

;--- f44_notnet - BL = the drive (0 = default, 1 = A:).  Returns if it is
;--- not a redirector's; if it is, the call ends "invalid function", as
;--- MS-DOS ends 08h for one (MS-DOS 6.22, measured 2026-12-04): the
;--- media is not this DOS's to describe.  Called, so the return address
;--- is thrown away on that way out.
f44_notnet:
        mov     al,byte ptr [bp+F_BX]
        call    drv_arg
        call    net_drive
        jnz     f44n_net
        ret
f44n_net:
        pop     ax                      ; our return address
        jmp     f44_unsup

;--- f44_vol - BL = the drive (0 = default, 1 = A:) -> SI = its row in
;--- the volume table, CF if there is no such drive.  The table only:
;--- no mount, no read.
f44_vol:
        mov     al,byte ptr [bp+F_BX]
        call    drv_arg
        jmp     vol_row                 ; (RMDISK.INC)

f44_baddrv:
        jmp     i21_ebaddrv
f44_unsup:
        jmp     i21_unsup

rd_prniter  dw  80, 80, 80              ; LPT1-3's iteration counts (0Ch)
rd_fdown    db  1                       ; the letter that has the one
                                        ; diskette drive, 1 = A: (0Eh, 0Fh)
