;=====================================================================
; RMFILE2.INC - handles, and the file calls a program actually makes
;
; A HANDLE IS AN INDEX INTO A TABLE IN THE PSP, which is an index into
; a table here.  That double indirection is not decoration: it is what
; makes redirection survive an EXEC, because a child inherits its
; parent's first five JFT entries and they point at the same open
; files rather than at copies of them.
;=====================================================================

;=====================================================================
; rd_sftinit - the handle table, and the five handles every process
;              starts with.
;=====================================================================
rd_sftinit:
        pusha
        push    es
        mov     ax,cs
        mov     es,ax
        mov     di,[rd_sftp]
        imul    cx,word ptr [rd_nsft],SFT_LEN
        xor     al,al
        cld
        rep     stosb

        ; The three devices, opened once and shared, as MS-DOS opens
        ; them: AUX, CON, PRN, and handles 0, 1 and 2 all name the one
        ; CON entry, which the reference count keeps open until the
        ; last of them closes.  Until 2026-12-20 CON had three entries
        ; of its own, so a box opened two files fewer than 6.22's
        ; (LOC5.TXT item 7).
        ;
        ; THE PARK WRITES THESE NUMBERS INTO THE TABLES OF THE PROGRAMS
        ; ABOVE THIS ONE (RMSFT_*, INC\RMDOS.INC; park_jfts), so the
        ; order is the contract's, not this routine's to change alone.
IF (RMSFT_AUX NE 0) OR (RMSFT_CON NE 1) OR (RMSFT_PRN NE 2)
        .ERR    <rd_sftinit: AUX, CON and PRN are entries 0, 1 and 2 (RMSFT_*)>
ENDIF
        mov     si,[rd_sftp]
        mov     al,DEV_AUX
        call    sfti_dev                ; 0 - AUX
        add     si,SFT_LEN
        call    sfti_con                ; 1 - CON
        mov     word ptr [si+SFT_REF],3 ; handles 0, 1 and 2
        add     si,SFT_LEN
        mov     al,DEV_PRN
        call    sfti_dev                ; 2 - PRN
        mov     word ptr [si+SFT_MODE],1        ; for writing only, as 6.22's
                                        ; PRN entry has it (measured
                                        ; 2026-12-21, SFT36.TXT T3)

        ; And the process's own table, which points at them
        mov     es,[h_psp]
        mov     di,18h
        mov     cx,JFT_COUNT
        mov     al,0FFh
        rep     stosb
        mov     dword ptr es:[18h],00010101h    ; 01 01 01 00: CON x3, AUX
        mov     byte ptr es:[1Ch],2             ; and PRN
        mov     word ptr es:[32h],JFT_COUNT
        mov     word ptr es:[34h],18h
        mov     ax,[h_psp]
        mov     word ptr es:[36h],ax

        pop     es
        popa
        ret

sfti_con:
        mov     al,DEV_CON
sfti_dev:
        mov     word ptr [si+SFT_REF],1
        mov     byte ptr [si+SFT_FLAGS],SFF_DEVICE
        mov     [si+SFT_DRIVE],al
        call    sft_devname
        call    sft_setdev
        call    sft_devstamp
        mov     word ptr [si+SFT_MODE],2
        ret

;--- sft_devstamp - SI = a device's entry, being opened: dated now, as
;--- MS-DOS dates every device it opens (DOS4SRC dos\dir2.asm, DEVNAME,
;--- puts the date and time in the entry it makes, and dos\mknode.asm,
;--- DOOPEN, copies them in): 5700h answers the open's, and the three
;--- standard handles' the start's (measured, DEV47.TXT 2.3).  Until
;--- 2026-12-21 they were 0000h (AFTER-REVIEW item 49 D3).  Every
;--- register is kept.
sft_devstamp:
        push    ax
        push    dx
        call    rd_stamp                ; AX = the time, DX = the date
        mov     [si+SFT_TIME],ax
        mov     [si+SFT_DATE],dx
        pop     dx
        pop     ax
        ret

;--- sft_setdev - AL = a device index, SI = its entry: the device
;--- (not sft_devinfo: wasm folds case, and that is the equate above)
;--- flags word DOS keeps for it, and the far pointer to the device's
;--- header in the block below 64K (RMINFO.INC, rd_sysinit).
;---
;--- THE FLAGS WORD ALONE, NOT 4400h'S ANSWER: a device's high byte is
;--- 0 and its low byte is the header's low five bits with 80h and 40h,
;--- as DOS4SRC dos\dir2.asm (DEVNAME) and dos\mknode.asm (DOOPEN) build
;--- it; 4400h ORs the header's high byte in when asked (f44_get,
;--- DOS4SRC dos\ioctl.asm).  6.22 shows 00C0h, 00D3h, 00C4h here
;--- (measured, SFT36.TXT T2); this kept 80C0h, 80D3h and 80C4h, so
;--- 440Ah and a program reading the chain saw the header's high byte.
;--- CLOCK$ is 00C8h, the clock's bit, with a header of its own in this
;--- segment (rd_clkhdr, RMDEV3.INC), the chain's last (rsi_dev).
sft_setdev:
        push    ax
        push    bx
        mov     word ptr [si+SFT_DEVINFO],00C0h  ; a character device, not
                                                ; at its end: PRN, AUX, LPTn
                                                ; and COMn
        movzx   bx,al
        imul    bx,bx,RL_DEVLEN
        add     bx,RL_DEVS                      ; CON, AUX, PRN in that order
        cmp     al,DEV_CON
        jne     sdi_notcon
        mov     word ptr [si+SFT_DEVINFO],00D3h  ; ...the console, with
sdi_notcon:                                     ; standard in and out
        cmp     al,DEV_NUL
        jne     sdi_notnul
        mov     word ptr [si+SFT_DEVINFO],00C4h  ; ...the bit bucket
        mov     bx,RL_NULDEV
sdi_notnul:
        cmp     al,DEV_CLOCK
        mov     ax,[rd_lowseg]                  ; (MOV keeps the flags)
        jne     sdi_ptr
        mov     word ptr [si+SFT_DEVINFO],00C8h  ; ...the clock
        mov     bx,OFFSET rd_clkhdr
        mov     ax,cs
sdi_ptr:
        mov     [si+SFT_DEVPTR],bx
        mov     [si+SFT_DEVPTR+2],ax
        pop     bx
        pop     ax
        ret

;---------------------------------------------------------------------
; sft_devname - SI = an SFT entry, AL = DEV_*.  Writes the eleven byte
;               blank padded 8.3 name into SFT_NAME.
;
; NOTHING INSIDE THIS DOS READS THAT FIELD, which is exactly why it
; sat declared and unwritten from v0.45 to v0.52 without anything
; noticing.  The Windows KERNEL reads it, and not by asking:
;
;   it opens CON five times to plant handles, then allocates an LDT
;   descriptor with base 0 and SCANS memory, 64K window by 64K window,
;   for the literal four characters "CON " - and when it finds two
;   copies within 100h bytes of each other it takes the distance
;   between them as the size of an SFT entry.
;
; DOS 3.x is never scanned because the size is a constant there - 35h,
; or 38h for 3.0 - and KRNL386 has both spelt out.  Anything reporting
; 4.0 or later gets measured, and RMDOS reports 6.22.  A DOS whose SFT
; carries no names is a DOS that cannot be measured, the measurement
; returns FFFFh, and the kernel prints "Incorrect MS-DOS version.
; MS-DOS 3.1 or greater required." and exits - which is what it says
; when the DOS is unusable, and has nothing to do with the version.
;
; THE NAME IS COPIED OUT OF rd_devtab AND NOT OUT OF A TABLE OF ITS
; OWN, and that is not a saving - it is the whole point.  The first
; version of this routine kept its own eleven byte copies next to
; rd_devtab, and the two literals landed 99 bytes apart in the image:
; two copies of "CON " inside the 100h window, in a DOS whose SFT is
; measured by the distance between two copies of "CON ".  A scanner
; reaching them first measures an entry as 99 bytes and then walks the
; file table at a stride that is not a stride.  ANY second copy of
; this string in this segment is a decoy for that scan, so there is
; one, and the eight bytes it needs are the eight bytes rd_devtab
; already holds.  LPTn and COMn share DEV_PRN and DEV_AUX with the
; first four entries, and the search stops at the first match, so the
; name that reaches the SFT is always the canonical one.
;
; AX, CX, SI, DI and ES are all preserved: every caller is part way
; through building an entry and still needs them.
;---------------------------------------------------------------------
sft_devname:
        push    ax
        push    cx
        push    si
        push    di
        push    es
        push    cs                      ; DS is already this segment - every
        pop     es                      ; caller has just written the entry
        lea     di,[si+SFT_NAME]        ; through it - so DS:SI and ES:DI
        mov     si,OFFSET rd_devtab     ; below are both this kernel
sdn_find:
        cmp     byte ptr [si],0FFh
        je      sdn_done                ; not in the table: leave it blank
        cmp     byte ptr [si],al
        je      sdn_got
        add     si,9                    ; code byte + eight characters
        jmp     short sdn_find
sdn_got:
        inc     si
        mov     cx,8
        cld
        rep     movsb
        mov     al,' '                  ; and the extension, which an SFT
        mov     cx,3                    ; carries blank and without a dot
        rep     stosb
sdn_done:
        pop     es
        pop     di
        pop     si
        pop     cx
        pop     ax
        ret


;=====================================================================
; dev_name - ES:SI an ASCIIZ path -> CF clear and AL = DEV_* if it
;            names a character device.
;
; DOS's rule, and it is a strange one worth stating: a device name is
; recognised ANYWHERE a filename is, in ANY directory, with ANY
; extension and with any path in front of it.  C:\DOES\NOT\EXIST\CON
; is the console.  So this takes the last component, stops at the dot,
; and compares eight-and-a-bit characters against a table - it does
; not look at the path at all, because DOS does not either.
;=====================================================================
dev_name:
        push    cx
        push    dx
        push    di
        push    si

        ; the last component: after the final \ / or :
        mov     di,si
dvn_scan:
        mov     al,es:[di]
        or      al,al
        jz      dvn_end
        cmp     al,'\'
        je      dvn_cut
        cmp     al,'/'
        je      dvn_cut
        cmp     al,':'
        jne     dvn_next
dvn_cut:
        inc     di
        mov     si,di
        dec     di
dvn_next:
        inc     di
        jmp     short dvn_scan
dvn_end:

        ; copy up to eight characters, upper cased, stopping at the dot
        mov     di,OFFSET rd_devname
        mov     cx,8
        push    cx
dvn_blank:
        mov     byte ptr cs:[di],' '
        inc     di
        loop    dvn_blank
        pop     cx
        mov     di,OFFSET rd_devname
dvn_copy:
        mov     al,es:[si]
        or      al,al
        jz      dvn_cmp
        cmp     al,'.'
        je      dvn_cmp
        cmp     al,'a'
        jb      dvn_store
        cmp     al,'z'
        ja      dvn_store
        sub     al,20h
dvn_store:
        mov     cs:[di],al
        inc     si
        inc     di
        loop    dvn_copy

        ; ...and a name longer than eight characters is not a device
        mov     al,es:[si]
        or      al,al
        jz      dvn_cmp
        cmp     al,'.'
        jne     dvn_no

dvn_cmp:
        ; A DRIVER CONFIG.SYS LOADED, FIRST - see drv_find in RMDEV.INC,
        ; which leaves its header in rd_drvhdr for sub_devopen.
        call    drv_find
        jc      dvn_table
        mov     al,DEV_DRV
        pop     si
        pop     di
        pop     dx
        pop     cx
        clc
        ret
dvn_table:
        mov     si,OFFSET rd_devtab
dvn_try:
        mov     al,cs:[si]
        cmp     al,0FFh
        je      dvn_no
        mov     di,OFFSET rd_devname
        mov     cx,8
        push    si
        inc     si
dvn_char:
        mov     al,cs:[si]
        cmp     al,cs:[di]
        jne     dvn_nextent
        inc     si
        inc     di
        loop    dvn_char
        pop     si
        mov     al,cs:[si]              ; the device number
        pop     si
        pop     di
        pop     dx
        pop     cx
        clc
        ret
dvn_nextent:
        pop     si
        add     si,9                    ; number + eight characters
        jmp     short dvn_try
dvn_no:
        pop     si
        pop     di
        pop     dx
        pop     cx
        stc
        ret

;---------------------------------------------------------------------
; rd_devdir - (here, in front of the stack slots, for the room; used
;             by RMDEV3.INC too) ES:SI = a path whose last name dev_name has just called a
;             device.  CF when the directory in front of it
;             is not there; CF clear when it is, when there is none
;             ("NUL"), for MS-DOS's \DEV\ at a root ("C:\DEV\NUL" with
;             no DEV directory), and on a redirector's drive, where it
;             is the redirector's business.  Every other register kept.
;
; MS-DOS walks the path before it looks at the last name: C:\NOSUCH\NUL
; is 3 to 4Eh, 3Dh, 3Ch, 6Ch and 4300h, and C:\DEV\K3D\NUL as well.
; Until 2026-12-08 the device opened whatever its directory was.
;---------------------------------------------------------------------
rd_devdir:
        pushad
        call    net_canon               ; -> rd_canbuf "D:\...", NZ a
        jc      rdv_out                 ; redirector's
        jnz     rdv_ok
        cmp     dword ptr [rd_canbuf+2],'VED\'  ; "\DEV" (stored reversed)
        jne     rdv_walk
        mov     di,OFFSET rd_canbuf+6
        cmp     byte ptr [di],'\'
        jne     rdv_walk
rdv_one:                                ; and nothing after it but the name
        inc     di
        cmp     byte ptr [di],0
        je      rdv_ok
        cmp     byte ptr [di],'\'
        jne     rdv_one
rdv_walk:
        call    rd_path                 ; the directories in front of it:
        jc      rdv_out                 ; CF if not there
rdv_ok:
        mov     byte ptr [rd_callloc],1 ; a device: 59h's locus 1 (fn59)
        clc
rdv_out:
        popad                           ; (POPAD keeps the flags)
        ret

;=====================================================================
; sub_devopen - AL = DEV_*, and it becomes an open handle.  The entry
;               is built exactly as sfti_dev builds the inherited
;               ones, because a device opened by name and a device
;               inherited from a parent have to behave identically -
;               everything downstream reads SFF_DEVICE and SFT_DRIVE
;               and nothing else.
;=====================================================================
sub_devopen:
        push    ax
        push    si
        push    di
        mov     [rd_opdev],al
        call    jft_alloc               ; -> BX
        jc      sdo_bad
        mov     [rd_ophnd],bx
        call    sft_alloc               ; -> SI, AL = index
        jc      sdo_bad
        mov     [rd_opidx],al
        mov     word ptr [si+SFT_REF],1
        mov     byte ptr [si+SFT_FLAGS],SFF_DEVICE
        mov     al,[rd_opdev]
        mov     [si+SFT_DRIVE],al
        mov     dword ptr [si+SFT_SIZE],0
        mov     dword ptr [si+SFT_POS],0
        call    sft_devstamp            ; the open's time, a driver's too
        cmp     al,DEV_DRV
        je      sdo_driver
        call    sft_devname
        call    sft_setdev
        call    sdo_unit                ; LPTn, COMn: its own name (RMDEV3)
        jmp     short sdo_jft
sdo_driver:
        ; A LOADED DRIVER: its header, its name, its attributes - and an
        ; OPEN request if the header asks for one, which it may refuse.
        ; Refused, the entry goes back unused and so does the handle,
        ; which has not been written into the table yet.
        call    drv_setsft
        call    drv_open
        jnc     sdo_jft
        mov     word ptr [si+SFT_REF],0
        mov     [rd_opfail],ax
        pop     di
        pop     si
        pop     ax
        mov     ax,[rd_opfail]
        stc
        ret
sdo_jft:
        call    sft_askmode             ; the mode asked for; it was 2
        push    es                      ; the handle points at the entry -
        push    cx                      ; written the same way sub_fromdir
        push    di                      ; writes it, because there is no
        mov     es,[rd_psp]             ; routine for it and inventing one
        call    jft_ptr                 ; for a second caller is how two
        mov     bx,[rd_ophnd]           ; versions of a rule start
        mov     al,[rd_opidx]
        mov     es:[bx+di],al
        pop     di
        pop     cx
        pop     es
        mov     bx,[rd_ophnd]
        pop     di
        pop     si
        pop     ax
        clc
        ret
sdo_bad:
        pop     di
        pop     si
        pop     ax
        stc
        ret

rd_opfail   dw  0
rd_devname  db  8 dup (' ')
rd_devtab   db  DEV_CON,'CON     '
            db  DEV_AUX,'AUX     '
            db  DEV_PRN,'PRN     '
            db  DEV_NUL,'NUL     '
            db  DEV_PRN,'LPT1    '
            db  DEV_PRN,'LPT2    '
            db  DEV_PRN,'LPT3    '
            db  DEV_AUX,'COM1    '
            db  DEV_AUX,'COM2    '
            db  DEV_AUX,'COM3    '
            db  DEV_AUX,'COM4    '
            db  DEV_CLOCK,'CLOCK$  '    ; (2026-12-21, RMDEV3.INC)
            db  0FFh
rd_opdev    db  0

;=====================================================================
; i21_hsft - the handle a call names in its BX, as an open file: BX =
;            the handle and SI = its table entry, everything else as
;            sft_get leaves it.  A handle that is not open ENDS THE CALL
;            here with error 6 and carry, and the handler is not come
;            back to.
;
; FOR A HANDLER'S FIRST LINES ONLY, with nothing pushed since it was
; entered: the word under this routine's return is then the handler's
; own way out, which is what the refusal leaves by (f44_notnet and
; i21_cfail end a call the same way).  Fifteen handle calls each began
; with these three instructions and kept a bad-handle exit apiece.
;=====================================================================
i21_hsft:
        mov     bx,[bp+F_BX]
        call    sft_get
        jc      ihs_bad
        ret
ihs_bad:
        pop     ax                      ; the return into the handler
        jmp     i21_ebadh

;=====================================================================
; sft_get - BX = a handle -> SI = its table entry.  CF if the handle
;           is not open.
;=====================================================================
sft_get:
        push    es
        push    ax
        push    cx
        push    di
        mov     es,[rd_psp]
        call    jft_ptr                 ; -> ES:DI the table, CX its size
        cmp     bx,cx
        jae     sg_bad
        mov     al,es:[bx+di]
        cmp     al,0FFh
        je      sg_bad
        ; IMUL, AND THAT IS THE WHOLE POINT OF IT.  This was MUL SI,
        ; which is a 16-bit multiply and therefore writes DX:AX - so
        ; sft_get, whose contract is "BX in, SI out, CF on error",
        ; quietly destroyed DX as well.  The product never fills DX,
        ; so what every caller actually saw was DX = 0.
        ;
        ; sub_read takes its buffer offset in DX and read it AFTER
        ; calling this, which is how EXEC came to read every file it
        ; loads into offset zero of the destination segment.  See
        ; sub_read below and f4B_com in RMMEM.INC, where the second
        ; half of that accident is written down.  The IMUL is in
        ; sft_ofsfn now (RMSHARE.INC), which keeps DX too.
        call    sft_ofsfn               ; AL -> SI, the first block's or
        jc      sg_bad                  ; the pool's
        cmp     word ptr [si+SFT_REF],0
        je      sg_bad
        pop     di
        pop     cx
        pop     ax
        pop     es
        clc
        ret
sg_bad:
        pop     di
        pop     cx
        pop     ax
        pop     es
        stc
        ret

;=====================================================================
; sft_isnet - SI = a table entry.  ZF if it is a redirector's file:
;             bit 15 of DOS's flags word set and bit 7, a device, clear.
;             Every register is kept.
;
; BIT 7 IS TESTED TOO, though MS-DOS tests bit 15 alone.  Until
; 2026-12-21 this DOS's own devices kept in that word what 4400h answers
; - 80D3h for CON, 80C0h for AUX and PRN, the header's high byte with
; its bit 15, "a character device" - and the first child to end with CON
; inherited closed it through the redirector (NETTEST, 2026-10-07).  The
; entry keeps DOS's flags alone now, a device's high byte 0, as MS-DOS
; keeps them (sft_setdev); a redirector's entry is a file, so bit 7
; still tells them apart if a driver's ever has bit 15.
;=====================================================================
sft_isnet:
        push    ax
        mov     ax,word ptr [si+SFT_DEVINFO]
        and     ax,8080h
        cmp     ax,8000h
        pop     ax
        ret

;--- sft_alloc - a free table entry -> SI, AL = its index.  CF if full.
;--- The first block's, and when they are all taken one of DOSMGR's in
;--- 386 enhanced mode, through the pool (sft_borrow, RMSHARE.INC).
sft_alloc:
        push    cx
        mov     si,[rd_sftp]
        xor     al,al
        mov     cx,[rd_nsft]
sa_loop:
        cmp     word ptr [si+SFT_REF],0
        je      sa_got
        add     si,SFT_LEN
        inc     al
        loop    sa_loop
        call    sft_borrow              ; -> SI, AL; CF
        jnc     sa_got
        pop     cx
        ret
sa_got:
        push    di
        push    ax
        mov     di,si
        push    es
        push    cs
        pop     es
        mov     cx,SFT_LEN
        push    di
        xor     al,al
        cld
        rep     stosb
        pop     di
        pop     es
        pop     ax
        mov     si,di
        pop     di
        mov     word ptr [si+SFT_REF],1
        mov     cx,[rd_psp]             ; whose it is, as DOS stamps it
        mov     [si+SFT_PID],cx         ; (SFT_PID, RMFILE.INC)
        mov     word ptr [rd_growsft],0 ; whose end sft_grow knew: maybe this
        pop     cx                      ; entry's, when it was another file's
        clc
        ret

;--- sft_askmode - SI = an entry being opened, its flags word written: the
;--- mode asked for ([rd_opmode]'s low byte) into SFT_MODE, and its
;--- no-inherit bit (80h) into the flags word, as DOS keeps them ($Open,
;--- DOS4SRC FILE.ASM): 6.22 holds the open's AL only, less that bit.  The
;--- word had the call's whole AX in it - 3D80h for each of Windows' files,
;--- the high byte DOS 4's "no INT 24h" bit to a redirector - and a device
;--- opened by name had 2, so CON or NUL opened no-inherit was inherited
;--- (measured 2026-12-20).  Every register kept.  (Not sft_mode: wasm
;--- folds case, and that is SFT_MODE, RMFILE.INC.)
sft_askmode:
        push    ax
        movzx   ax,byte ptr [rd_opmode]
        test    al,80h
        jz      sfm_inh
        and     al,7Fh
        or      byte ptr [si+SFT_DEVINFO+1],NF_NOINH
sfm_inh:
        mov     [si+SFT_MODE],ax
        pop     ax
        ret

;--- sft_addref / sft_release - AL = a table index -------------------
sft_addref:
        push    si
        push    ax
        call    sft_ofsfn               ; AL -> SI (RMSHARE.INC)
        jc      sar_done
        inc     word ptr [si+SFT_REF]
sar_done:
        pop     ax
        pop     si
        ret

; BX = a handle.  Drops one reference, and frees the entry if it was the
; last.  CF if the file's directory entry was not its own any more
; (file_commit): the reference is dropped all the same.
;
; EVERY CLOSE COMMITS THE FILE (2026-11-21), as MS-DOS's DOS_CLOSE does
; whatever the count ("All closes decrement the ref count", DOS4SRC
; dos/close.asm, and all of them write the entry and flush).  The
; directory entry and the FAT used to go out with the LAST handle only,
; so the way a program commits a file on any DOS - duplicate the handle,
; close the duplicate - did nothing here.  Windows' pager does exactly
; that after each megabyte it adds to its swap file: the megabyte was
; in this DOS's FAT window and nowhere else, and the directory still
; gave the old length, for as long as the file stayed open.
;
; THE HANDLE'S SLOT IS EMPTIED FIRST, before the file is closed, as
; $close frees the JFN before DOS_CLOSE (DOS4SRC dos\handle.asm).  A
; redirector looks: IFSMGR, under Windows for Workgroups' 32-bit file
; access, keeps a process's locks on a file at 1106h while the process's
; table still names the file, so a lock a child took through an inherited
; handle outlived the child until 2026-12-21.  MS-DOS 6.22 lets it go
; with the child (measured, FCB35.TXT).  The callers' own FFh after this
; is for a slot whose entry was already gone.
sft_release:
        push    si
        push    ax
        call    sft_get
        jc      srl_done
        call    jfn_free
        call    sft_isnet
        je      srl_net
        cmp     word ptr [si+SFT_REF],0
        je      srl_done
        dec     word ptr [si+SFT_REF]
        call    file_commit             ; every close, not the last alone
        pushf                           ; (CF: the entry was not the file's)
        cmp     word ptr [si+SFT_REF],0
        jne     srl_kept
        call    rs_close                ; the last: its locks go (RMSHARE)
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jz      srl_kept
        cmp     byte ptr [si+SFT_DRIVE],DEV_DRV
        jne     srl_kept
        call    drv_close               ; the last handle on a loaded driver
srl_kept:
        popf
        pop     ax
        pop     si
        ret
srl_done:
        pop     ax
        pop     si
        clc
        ret
srl_net:
        ; A REDIRECTOR'S FILE: THE REDIRECTOR DROPS THE COUNT, not this DOS.
        ; MS-DOS's DOS_CLOSE hands a network file's close over whole
        ; (DOS4SRC dos/close.asm) and the redirector frees the entry when
        ; the count reaches nought.  What it answers is not this caller's
        ; business: the handle is gone either way, as it is in DOS.
        pusha
        push    es
        mov     ax,1106h
        call    net_sft
        pop     es
        popa
        jmp     short srl_done

;--- jfn_free - BX = an open handle of rd_psp's (sft_get said so): its
;--- slot FFh.  Every register kept.
jfn_free:
        push    es
        push    cx
        push    di
        mov     es,[rd_psp]
        call    jft_ptr
        mov     byte ptr es:[bx+di],0FFh
        pop     di
        pop     cx
        pop     es
        ret

;--- jft_alloc - a free slot in the process's table -> BX ------------
;=====================================================================
; jft_ptr - ES = a PSP -> ES:DI is its handle table and CX is how many
;           entries it has.  ES comes back pointing at the TABLE.
;
; EVERY HANDLE ACCESS GOES THROUGH HERE.  Twelve places used to index
; es:[bx+18h] against a fixed limit of twenty, which is the table DOS
; BUILDS and not the table a program is entitled to.  67h exists so
; that a program can ask for more, DOS answers by moving the table
; into a block of its own, and the two words at PSP:32h and PSP:34h
; are how everything afterwards finds it.  This DOS filled those two
; words in correctly from the first release and then never read them.
;
; AND A PROGRAM THAT ASKS FOR MORE IS NOT EXOTIC.  Windows' KERNEL
; asks at start-up.  Refused, it ran on twenty; the eighteenth file
; was the last it could open, and Program Manager's own PROGMAN.INI
; was the nineteenth - refused, twenty-four times in a row, with "too
; many open files".  That is the whole of the empty Program Manager:
; the shell could not read the file that names its groups.
;=====================================================================
jft_ptr:
        mov     cx,es:[32h]
        les     di,dword ptr es:[34h]
        ret

jft_alloc:
        push    es
        push    ax
        push    cx
        push    di
        mov     es,[rd_psp]
        call    jft_ptr                 ; -> ES:DI the table, CX its size
        xor     bx,bx
ja_loop:
        cmp     bx,cx
        jae     ja_full
        cmp     byte ptr es:[bx+di],0FFh
        je      ja_got
        inc     bx
        jmp     short ja_loop
ja_got:
        pop     di
        pop     cx
        pop     ax
        pop     es
        clc
        ret
ja_full:
        pop     di
        pop     cx
        pop     ax
        pop     es
        stc
        ret

;=====================================================================
; file_commit - SI = an SFT that is being closed or committed.  Write
;               its directory entry back if anything about it changed,
;               and the FAT and directory windows with it.
;
; ONLY IF THE ENTRY IS STILL THE FILE'S.  The SFT knows where the entry
; was, and a file open in one program can be deleted or renamed by
; another, or by the same one, while it stays open: the entry is then
; free, or another file's, or this one's under a new name.  MS-DOS
; compares the entry's name with the SFT's and writes nothing if they
; differ (DOS4SRC dos\close.asm, CloseEntry); this wrote the size, the
; first cluster and the date into whatever was there, and a file made
; in the freed entry was given the deleted one's size and clusters, and
; lost its own (VSH.TXT, V1).  The FAT still goes out.
;
; AND CF SAYS SO, for the call to answer as MS-DOS 6.22 does: 3Eh and
; 68h 6, an FCB's 10h FFh, with 59h's 2 at the close's locus, 2 - noted
; here, whoever closes, as the kernel's sc_body notes it (LOC5.TXT item
; 4).  The entry stays owed: SFF_WRITTEN is left, so a second 68h and
; the close after it say 6 again, as 6.22's do.  Until 2026-12-20 all
; of them said "done".
;=====================================================================
file_commit:
        pusha
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jnz     fcm_done
        test    byte ptr [si+SFT_FLAGS],SFF_WRITTEN
        jz      fcm_done
        mov     byte ptr [rd_callloc],2 ; at the disk, as DirFromSFT puts it
                                        ; (DOS4SRC dos\close.asm)

        mov     al,[si+SFT_DRIVE]
        push    si
        call    rd_getvol
        mov     di,si
        pop     si
        jc      fcm_done                ; DI = volume, SI = the SFT

        mov     eax,dword ptr [si+SFT_DIRLBA]
        push    si
        mov     si,di
        call    dir_win
        pop     si
        jc      fcm_done

        mov     bx,[si+SFT_DIROFF]
        push    si
        push    es
        push    ds
        pop     es
        lea     di,[rd_dirbuf + bx + DE_NAME]
        add     si,SFT_NAME
        mov     cx,11
        cld
        repe    cmpsb
        pop     es
        pop     si
        jne     fcm_gone                ; not the file's any more

        test    byte ptr [si+SFT_FLAGS],SFF_DATENOW
        jz      fcm_dated               ; the open's stamp, or 5701h's
        call    rd_stamp                ; written: now (sft_touch)
        mov     [si+SFT_TIME],ax
        mov     [si+SFT_DATE],dx
fcm_dated:
        mov     eax,dword ptr [si+SFT_SIZE]
        mov     dword ptr [rd_dirbuf + bx + DE_SIZE],eax
        mov     eax,dword ptr [si+SFT_START]
        mov     word ptr [rd_dirbuf + bx + DE_CLUSLO],ax
        shr     eax,16
        mov     word ptr [rd_dirbuf + bx + DE_CLUSHI],ax
        mov     ax,[si+SFT_TIME]
        mov     word ptr [rd_dirbuf + bx + DE_TIME],ax
        mov     ax,[si+SFT_DATE]
        mov     word ptr [rd_dirbuf + bx + DE_DATE],ax
        or      byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_ARCHIVE
        call    dir_commit
        call    rs_stamp                ; its other opens take the time
        call    rd_flush
fcm_done:
        popa
        clc
        ret
fcm_gone:
        mov     word ptr [rd_lasterr],ERR_NOFILE
        mov     byte ptr [rd_callerr],2 ; at the call's locus (rs_end)
        call    rd_flush
        popa
        stc
        ret

;=====================================================================
; sft_clus - SI = an SFT, EAX = a byte position -> EBX = the cluster
;            it is in.  CF if the chain ends before it.
;
; The walk starts from where the file already is when the position
; asked for is ahead of it, which is what makes reading a file
; straight through cost one step per cluster instead of one walk per
; read.
;=====================================================================
sft_clus:
        push    ecx
        push    edx
        push    edi
        push    si

        mov     al,[si+SFT_DRIVE]
        mov     di,si
        call    rd_getvol               ; -> SI = volume
        jc      sc_bad
        movzx   ecx,byte ptr [si+VOL_SPC]
        shl     ecx,9                   ; bytes per cluster
        mov     edx,eax
        xor     eax,eax
        xchg    eax,edx
        xor     edx,edx
        div     ecx                     ; EAX = which cluster of the file

        ; From the end of the chain, when sft_grow knows it and the
        ; position is at it or past it.
        cmp     di,[rd_growsft]
        jne     sc_nogrow
        cmp     eax,dword ptr [rd_growidx]
        jb      sc_nogrow
        mov     ebx,dword ptr [rd_growclus]
        mov     edx,dword ptr [rd_growidx]
        jmp     short sc_walk
sc_nogrow:
        mov     ebx,dword ptr [di+SFT_CURCLUS]
        mov     edx,dword ptr [di+SFT_CURIDX]
        cmp     ebx,2
        jb      sc_fromstart
        cmp     eax,edx
        jae     sc_walk
sc_fromstart:
        mov     ebx,dword ptr [di+SFT_START]
        xor     edx,edx
        cmp     ebx,2
        jb      sc_bad
sc_walk:
        cmp     edx,eax
        je      sc_got
        push    eax
        mov     eax,ebx
        call    fat_get
        call    fat_eoc
        jc      sc_endpop
        cmp     eax,2
        jb      sc_endpop
        mov     ebx,eax
        pop     eax
        inc     edx
        jmp     short sc_walk
sc_endpop:
        pop     eax
        jmp     short sc_bad
sc_got:
        mov     dword ptr [di+SFT_CURCLUS],ebx
        mov     dword ptr [di+SFT_CURIDX],edx
        pop     si
        pop     edi
        pop     edx
        pop     ecx
        clc
        ret
sc_bad:
        pop     si
        pop     edi
        pop     edx
        pop     ecx
        stc
        ret

;--- sft_grow - SI = an SFT.  Add one cluster to the end of its chain
;--- and answer it in EBX.  CF if the volume is full.
;
; THE END OF THE CHAIN IS REMEMBERED FROM ONE CLUSTER TO THE NEXT
; (2026-11-21).  Every cluster added used to walk the chain from the
; file's first cluster to find the end, and the sft_clus before it
; walked it as well - so a length set a megabyte further on, which is
; how Windows makes its swap file (file_trunc), walked the whole chain
; two thousand times.  The walk goes through the FAT window, written
; back and read again whenever the chain crosses a FAT sector: the
; third megabyte was some ten thousand window loads, and under an
; emulator that makes writes into a page of code slow (RMSTK.INC, NEXT
; TO THE SLOTS - the window is in such a page) it took minutes, which
; was the DOS box that "stayed inactive" of 2026-11-20.  Now each
; cluster is hooked onto the one added before it: rd_growsft says whose
; end rd_growclus and rd_growidx are, and sft_clus starts from there as
; well.
;
; IN RMDOS'S OWN WORDS, NOT IN THE FILE TABLE ENTRY - the bytes of an
; entry that RMDOS keeps its own fields in are SHARE's, which VSHARE
; and IFSMGR may write into - and for one file, the one that grew last.
; It is kept from call to call, so that a program writing a file a
; little at a time walks its chain once and not once a call, and it is
; FORGOTTEN WHEREVER THE CHAIN IT NAMES MAY HAVE CHANGED WITHOUT IT:
; when any chain is freed (fat_freechain - a file cut short or deleted,
; by this handle or another), when an entry is given out (sft_alloc -
; the entry may be this one again, for another file), when a volume is
; mounted or let go of (rd_mount, vol_forget - a diskette changed, or
; Windows' own file system at the disk).  A second handle that makes
; the same file LONGER is no harm: the walk goes on from the remembered
; cluster to wherever the end now is.
sft_grow:
        push    eax
        push    ecx
        push    edx
        push    di
        mov     di,si
        mov     al,[si+SFT_DRIVE]
        call    rd_getvol
        jc      sg2_bad
        call    fat_alloc
        or      eax,eax
        jz      sg2_bad
        mov     ebx,eax

        xor     edx,edx                 ; EDX = the index of the cluster in ECX
        mov     eax,dword ptr [di+SFT_START]
        cmp     eax,2
        jae     sg2_chain
        mov     dword ptr [di+SFT_START],ebx    ; the file had none at all:
        or      byte ptr [di+SFT_FLAGS],SFF_WRITTEN     ; this is cluster 0
        jmp     short sg2_here
sg2_chain:
        ; Walk to the end and hook it on
        mov     ecx,eax
        cmp     di,[rd_growsft]
        jne     sg2_walk                ; nothing known: from the front
        mov     ecx,dword ptr [rd_growclus]
        mov     edx,dword ptr [rd_growidx]
sg2_walk:
        mov     eax,ecx
        call    fat_get
        call    fat_eoc
        jc      sg2_tail
        cmp     eax,2
        jb      sg2_tail
        mov     ecx,eax
        inc     edx
        jmp     short sg2_walk
sg2_tail:
        mov     eax,ecx
        push    edx
        mov     edx,ebx
        call    fat_put
        pop     edx
        inc     edx                     ; the new one is the next after it
sg2_here:
        mov     [rd_growsft],di
        mov     dword ptr [rd_growclus],ebx
        mov     dword ptr [rd_growidx],edx
        mov     si,di
        pop     di
        pop     edx
        pop     ecx
        pop     eax
        clc
        ret
sg2_bad:
        mov     si,di
        pop     di
        pop     edx
        pop     ecx
        pop     eax
        stc
        ret

rd_growsft  dw  0                       ; the SFT sft_grow last added a cluster
                                        ; to, or 0 for none it can vouch for
rd_growclus dd  0                       ; ...that cluster, the end of its chain
rd_growidx  dd  0                       ; ...and which cluster of the file it is

;=====================================================================
; file_io - SI = SFT, ES:DI = buffer, ECX = bytes, [rd_iowr] = 0 read
;           / 1 write.  Answers ECX = bytes actually moved.
;
; ONE SECTOR AT A TIME THROUGH A BUFFER, always, even for a whole
; sector.  It is slower than reading straight into the caller's memory
; and it is a third of the code, with no case where the caller's
; buffer straddles a segment and no case where a partial sector needs
; a different path from a whole one.  On a machine doing one BIOS call
; per sector anyway, the copy is not what costs.
;
; A LOCK IN THE WAY STOPS IT FIRST, and a write's new length goes to
; the file's other opens after: rs_io (RMSHARE.INC) runs this body.
;=====================================================================
file_io:
        jmp     rs_io
fio_body:
        push    eax
        push    ebx
        push    edx
        push    bp
        mov     dword ptr [rd_iodone],0
        mov     byte ptr [rd_iogrew],0
fio_loop:
        or      ecx,ecx
        jz      fio_done

        cmp     byte ptr [rd_iowr],0
        jne     fio_wcap
        mov     byte ptr [rd_callloc],2 ; a disk's read: 59h's locus (fn59)
        ; Reading stops at the end of the file, and that is not an
        ; error - it is how a program knows where the end was.
        mov     eax,dword ptr [si+SFT_SIZE]
        sub     eax,dword ptr [si+SFT_POS]
        jbe     fio_done
        cmp     ecx,eax
        jbe     fio_wr
        mov     ecx,eax
        jmp     short fio_wr
        ; Writing stops at FFFFFFFFh, a file's most, as the kernel's does
        ; (INT21.INC, file_wchunk): 42h takes a position up there, and a
        ; write that reached 4GB went on at 0, over the file's first bytes
        ; (until 2026-12-12).  What is cut off is short, a full disk.
fio_wcap:
        mov     eax,dword ptr [si+SFT_POS]
        not     eax                     ; the bytes below FFFFFFFFh
        cmp     ecx,eax
        jbe     fio_wr
        mov     ecx,eax
        or      ecx,ecx
        jz      fio_done
fio_wr:
        mov     eax,dword ptr [si+SFT_POS]
        call    sft_clus                ; -> EBX
        jnc     fio_have
        cmp     byte ptr [rd_iowr],0
        je      fio_done                ; reading past the chain: stop
        ; Writing past it: extend - until the chain REACHES the
        ; position, a cluster at a time.  One cluster used to be added
        ; and the data written into it wherever the position was, so a
        ; write two clusters past the end went into the first cluster
        ; past it, and a read of that position found no cluster at all.
        ; Windows' swap file is written that way: 3MB long from its
        ; first moment, one cluster of chain (file_trunc, below).
        call    sft_grow
        jc      fio_full
        mov     byte ptr [rd_iogrew],1
        jmp     fio_wr
fio_have:
        ; Which sector of that cluster, and how far into it?
        push    si
        mov     al,[si+SFT_DRIVE]
        mov     bp,si
        call    rd_getvol
        jc      fio_poperr
        mov     eax,dword ptr [bp+SFT_POS]
        movzx   edx,byte ptr [si+VOL_SPC]
        shl     edx,9
        dec     edx
        and     eax,edx                 ; the offset within the cluster
        shr     eax,9                   ; which sector of it
        push    eax
        mov     eax,ebx
        call    clus2lba
        pop     edx
        add     eax,edx
        mov     dword ptr [rd_iolba],eax

        mov     eax,dword ptr [bp+SFT_POS]
        and     eax,1FFh                ; where in the sector
        mov     dword ptr [rd_iooff],eax

        ; WHOLE SECTORS GO STRAIGHT BETWEEN THE DISK AND THE CALLER.
        ; The note at the head of this routine was written when one
        ; BIOS call per sector was the price of everything and a copy
        ; through rd_datbuf cost nothing beside it.  With the cache
        ; (RMCACHE.SYS) underneath, a run of sectors is one lookup and one move, and
        ; KRNL386 loading a 40K segment is ten of those instead of
        ; eighty copies.  So a request that starts on a sector boundary
        ; with at least a sector to go takes as many whole sectors as
        ; the cluster has left, straight to or from ES:DI; what is left
        ; over - a partial sector at either end - still goes through
        ; the buffer below, as it always did.
        or      eax,eax
        jnz     fio_part
        cmp     ecx,SECSIZE
        jb      fio_part
        movzx   eax,byte ptr [si+VOL_SPC]
        sub     eax,edx                 ; sectors left in the cluster
        mov     ebx,ecx
        shr     ebx,9                   ; whole sectors asked for
        cmp     eax,ebx
        jbe     fio_run
        mov     eax,ebx
fio_run:
        cmp     eax,127
        jbe     fio_run2
        mov     eax,127
fio_run2:
        shl     eax,9
        mov     dword ptr [rd_iolen],eax
        push    ecx
        shr     eax,9
        mov     cx,ax
        mov     eax,dword ptr [rd_iolba]
        mov     bx,di                   ; ES:BX = the caller's buffer
        cmp     byte ptr [rd_iowr],0
        jne     fio_runw
        call    rd_rdsec
        jmp     short fio_rund
fio_runw:
        call    rd_wrsec
fio_rund:
        pop     ecx
        jc      fio_poperr
        pop     si                      ; the SFT again
        cmp     byte ptr [rd_iowr],0
        je      fio_written
        or      byte ptr [si+SFT_FLAGS],SFF_WRITTEN
        jmp     fio_written
fio_part:
        mov     eax,dword ptr [rd_iooff]
        ; THE CHUNK IS CLAMPED TO THE SECTOR.  THE REQUEST IS NOT.
        ;
        ; This used to clamp ECX itself - and ECX is not the size of
        ; this chunk, it is what is left of the whole call.  So the
        ; first pass round the loop cut the request down to the tail of
        ; the first sector, moved exactly that, subtracted it from
        ; itself, reached zero and reported success.
        ;
        ; file_io has therefore never moved more than one sector in its
        ; life, and nothing noticed for five releases because nothing
        ; ever asked it for more: the boot-time reads are single
        ; sectors, and the first program EXEC loaded was 178 bytes.
        ; The first caller that wanted a second sector was the .EXE
        ; loader, which got 448 bytes of a 1184-byte program, jumped
        ; into the part that had not arrived, and took the machine with
        ; it.
        mov     edx,SECSIZE
        sub     edx,eax                 ; what is left of THIS sector
        mov     dword ptr [rd_iolen],ecx
        cmp     ecx,edx
        jbe     fio_chunk
        mov     dword ptr [rd_iolen],edx
fio_chunk:

        ; Read the sector unless the write covers all of it
        cmp     byte ptr [rd_iowr],0
        je      fio_needsec
        cmp     dword ptr [rd_iolen],SECSIZE
        je      fio_nosec
fio_needsec:
        push    es
        push    bx
        mov     eax,dword ptr [rd_iolba]
        mov     bx,cs
        mov     es,bx
        mov     bx,OFFSET rd_datbuf
        push    cx
        mov     cx,1
        call    rd_rdsec
        pop     cx
        pop     bx
        pop     es
        jc      fio_poperr
fio_nosec:
        pop     si

        ; Move the bytes
        push    ds
        push    es
        push    si
        push    di
        push    cx
        mov     ecx,dword ptr [rd_iolen]
        mov     bx,word ptr [rd_iooff]
        cmp     byte ptr [rd_iowr],0
        jne     fio_tobuf
        push    cs
        pop     ds
        mov     si,OFFSET rd_datbuf
        add     si,bx
        cld
        rep     movsb                   ; DS:SI -> ES:DI, the caller's
        jmp     short fio_moved
fio_tobuf:
        push    es
        pop     ds
        mov     si,di                   ; the caller's buffer is the source
        push    cs
        pop     es
        mov     di,OFFSET rd_datbuf
        add     di,bx
        cld
        rep     movsb
fio_moved:
        pop     cx
        pop     di
        pop     si
        pop     es
        pop     ds

        ; Write it back if we changed it
        cmp     byte ptr [rd_iowr],0
        je      fio_written
        push    es
        push    bx
        push    si
        mov     al,[si+SFT_DRIVE]
        call    rd_getvol
        jc      fio_poperr2
        mov     eax,dword ptr [rd_iolba]
        mov     bx,cs
        mov     es,bx
        mov     bx,OFFSET rd_datbuf
        push    cx
        mov     cx,1
        call    rd_wrsec
        pop     cx
        pop     si
        pop     bx
        pop     es
        jc      fio_err
        or      byte ptr [si+SFT_FLAGS],SFF_WRITTEN
fio_written:
        mov     eax,dword ptr [rd_iolen]
        add     dword ptr [si+SFT_POS],eax
        add     dword ptr [rd_iodone],eax
        add     di,ax
        sub     ecx,eax

        ; A write past the old end makes the file longer
        cmp     byte ptr [rd_iowr],0
        je      fio_loop
        mov     eax,dword ptr [si+SFT_POS]
        cmp     eax,dword ptr [si+SFT_SIZE]
        jbe     fio_loop
        mov     dword ptr [si+SFT_SIZE],eax
        or      byte ptr [si+SFT_FLAGS],SFF_WRITTEN
        jmp     fio_loop

fio_done:
        mov     ecx,dword ptr [rd_iodone]
        pop     bp
        pop     edx
        pop     ebx
        pop     eax
        clc
        ret
fio_poperr2:
        pop     si
fio_poperr:
        pop     si
fio_err:
        mov     ecx,dword ptr [rd_iodone]
        pop     bp
        pop     edx
        pop     ebx
        pop     eax
        stc
        ret
fio_full:
        ; THE CLUSTERS THIS WRITE TOOK GO BACK when it could not reach its
        ; position: the chain is cut to fit the file's length again, as
        ; file_trunc gives back what it could not finish, and as MS-DOS
        ; 6.22 has it - 4 bytes at 7FFFFFF0h on a small disk are 0
        ; written, and the free space is the same (measured 2026-12-12).
        ; Until then they stayed on the file behind its length, and the
        ; disk stayed full until the file was deleted.
        cmp     byte ptr [rd_iogrew],0
        je      fio_short
        push    dword ptr [si+SFT_POS]
        mov     eax,dword ptr [si+SFT_SIZE]
        mov     dword ptr [si+SFT_POS],eax
        call    file_trunc
        pop     dword ptr [si+SFT_POS]
fio_short:
        mov     ecx,dword ptr [rd_iodone]
        pop     bp
        pop     edx
        pop     ebx
        pop     eax
        clc
        ret                             ; a short write, which is how DOS
                                        ; reports a full disk

;=====================================================================
; The calls
;=====================================================================

;--- 3Ch create / truncate; 5Bh create only if it is not there -------
fn3C:
        mov     byte ptr [rd_crnew],0
        jmp     short f3C_common
fn5B:
        mov     byte ptr [rd_crnew],1
f3C_common:
        call    rd_esdx                 ; ES:SI = the caller's DS:DX
        mov     cx,[bp+F_CX]
        mov     [rd_crattr],cl
        call    sub_create
        jc      f3C_bad
        mov     [bp+F_AX],bx
        jmp     i21_ok
f3C_bad:
        jmp     i21_failmk              ; 82 is 5 (RMDOS.ASM)

;--- 5Ah create a uniquely named temporary file: RMXOPEN.INC, behind the
;--- stack slots, where the room is.

;--- 3Dh open --------------------------------------------------------
fn3D:
        call    rd_esdx                 ; ES:SI = the caller's DS:DX
        mov     ax,[bp+F_AX]
        call    rd_okmode               ; access 3, sharing 5-7: 12
        jc      f3D_bad
        call    sub_open
        jc      f3D_bad
        mov     [bp+F_AX],bx
        jmp     i21_ok
f3D_bad:
        jmp     i21_fail

;--- 3Eh close -------------------------------------------------------
fn3E:
        call    i21_hsft
        call    sft_release
        pushf                           ; CF: the entry was gone (6)
        push    es
        push    cx
        push    di
        mov     es,[rd_psp]
        call    jft_ptr
        mov     bx,[bp+F_BX]
        mov     byte ptr es:[bx+di],0FFh
        pop     di
        pop     cx
        pop     es
        popf
        jc      f3E_gone                ; the handle closed all the same
        jmp     i21_ok
f3E_gone:
        jmp     i21_gone

;--- 3Fh read --------------------------------------------------------
fn3F:
        call    i21_hsft
        ; OPENED FOR WRITING ONLY: 5, with nothing read, as MS-DOS's
        ; DOS_READ refuses before anything else (DOS4SRC dos\disk.asm)
        ; and the kernel's fn3F.  Until 2026-12-20 this read through
        ; such a handle (LOC6.TXT A1).  The access is the mode's low 4
        ; bits there: a handle 6Ch made with BL 05h or 09h reads, as on
        ; MS-DOS 6.22 (BL6C, measured); here it was 5 until 2026-12-24.
        mov     al,byte ptr [si+SFT_MODE]
        and     al,0Fh
        cmp     al,1
        je      f3F_ioerr
        call    sft_isnet
        jne     f3F_ours
        mov     ax,1108h                ; a redirector's file - RMNET.INC
        jmp     net_rwfn
f3F_ours:
        movzx   ecx,word ptr [bp+F_CX]
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jnz     f3F_dev
        mov     byte ptr [rd_iowr],0
        call    file_io
        jc      f3F_ioerr
        jmp     i21_okcx
f3F_dev:
        mov     byte ptr [rd_callloc],4 ; a device: 59h's locus (fn59)
        call    dev_rbits               ; 4401h's bits (RMDEV3.INC)
        jnc     f3F_devok
        call    dev_read
        jc      f3F_deverr              ; only a loaded driver can fail
f3F_devok:
        jmp     i21_okcx
f3F_deverr:
        jmp     i21_fail
f3F_ioerr:
        mov     ax,ERR_ACCESS           ; as MS-DOS (DOS4SRC disk2.asm, SET_ACC_ERR)
        jmp     i21_fail

;--- 40h write.  A count of zero TRUNCATES, which is the one thing
;--- this call does that its name does not suggest.
fn40:
        call    i21_hsft
        call    sft_isnet
        jne     f40_ours
        mov     ax,1109h                ; a redirector's file - RMNET.INC
        jmp     net_rwfn
f40_ours:
        movzx   ecx,word ptr [bp+F_CX]
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
        test    byte ptr [si+SFT_FLAGS],SFF_DEVICE
        jnz     f40_dev
        ; OPENED FOR READING ONLY: 5, with nothing written or cut, as
        ; MS-DOS's DOS_WRITE (DOS4SRC dos\disk.asm) and the kernel's
        ; f40_file.  Until 2026-12-20 this wrote through such a handle,
        ; into a read-only file's data too (LOC5.TXT).  The access is the
        ; mode's low 4 bits, as there: a handle 6Ch made with BL 04h or
        ; 08h writes, as on MS-DOS 6.22 (BL6C, measured); here it was 5
        ; until 2026-12-24.
        test    byte ptr [si+SFT_MODE],0Fh
        jz      f40_deny
        mov     byte ptr [rd_iowr],1
        or      ecx,ecx
        jz      f40_trunc
        call    file_io                 ; (dated there: rs_io)
        jc      f40_ioerr
        jmp     i21_okcx
f40_trunc:
        call    rs_trunc                ; unless a lock is in the way,
        jc      f40_ioerr               ; and dated (RMSHARE.INC)
        jmp     i21_okw0

;--- sft_touch - SI = an SFT that is about to be written: from now on
;--- each commit and close dates the file by the clock (file_commit).
;--- All but the flags kept.
;---
;--- A 5701h BEFORE THE WRITE IS TAKEN BACK, as MS-DOS 6.22's DISKWRITE
;--- takes it back for every write past the lock check, none too short
;--- (DOS4SRC dos\disk3.asm, WRITE_OK; measured, LOC5.TXT item 5): the
;--- file is dated by the clock again.  So file_io's writes come here
;--- after the lock check (rs_io), and a write refused there, or by a
;--- read-only handle, leaves the 5701h's stamp.  Until 2026-12-20 a
;--- 5701h's stamp stood whatever was written after it (SFF_STAMPED).
;---
;--- AND THE CLOCK IS READ AT THE CLOSE, NOT AT THE WRITE, as MS-DOS's
;--- CloseEntry dates a written file (DOS4SRC dos\close.asm), at every
;--- commit and close after a write: 5700h after a write still gives
;--- the open's stamp.  This took the write's time until 2026-12-20, and
;--- 5700h gave it back (LOC6.TXT E2).
;---
;--- THE FLAGS WORD SAYS IT TOO, as DISKWRITE's WRITE_OK clears it:
;--- not clean (NF_CLEAN), and no 5701h date to keep (NF_NODATE).  6.22
;--- shows 0002h after a write of any length (measured, SFT36.TXT T1).
sft_touch:
        or      byte ptr [si+SFT_FLAGS],SFF_DATENOW
        and     word ptr [si+SFT_DEVINFO],NOT (NF_NODATE * 256 OR NF_CLEAN) AND 0FFFFh
        ret
f40_dev:
        mov     byte ptr [rd_callloc],4 ; a device: 59h's locus (fn59)
        ; A WRITE SAYS THE DEVICE'S INPUT MAY GO ON: the flags word's 40h,
        ; which 5701h clears (fn57), is set again, as MS-DOS's WRTDEV
        ; sets it before anything else (DOS4SRC dos\disk.asm; measured,
        ; DEV47.TXT 2.3).  A loaded driver's drv_write sets it too.
        or      byte ptr [si+SFT_DEVINFO],DIF_EOF
        call    dev_wbits               ; 4401h's bits (RMDEV3.INC)
        jnc     f40_devok
        cmp     byte ptr [si+SFT_DRIVE],DEV_CLOCK
        je      f40_clock               ; RMDEV3.INC
        cmp     byte ptr [si+SFT_DRIVE],DEV_CON
        jne     f40_devgo
        test    byte ptr [si+SFT_DEVINFO],DIF_RAW
        jnz     f40_devgo               ; raw: not looked through
        ; COOKED, A ^Z ENDS IT: MS-DOS 6.22 writes "X" of "X" ^Z "YZ" and
        ; answers 1; raw, all four (the kernel's f40_zlen, KERN3\src\
        ; K3Z.ASM).  02h, 06h and 09h draw a ^Z, as 6.22's do.  This wrote
        ; all four either way until 2026-12-09.
        call    dev_zlen                ; RMDEV3.INC
        call    con_outchk              ; the screen: the keyboard every
        call    con_cooks               ; 64th, as 02h has it (RMCON.INC),
        jmp     short f40_devok         ; and on paper too with ^P, a TAB
                                        ; as spaces on both (RMCON2.INC)
f40_devgo:
        call    dev_write
        jc      f40_deverr              ; only a loaded driver can fail
f40_devok:
        jmp     i21_okcx
f40_deverr:
        jmp     i21_fail
f40_deny:                               ; (opened for reading only)
f40_ioerr:
        mov     ax,ERR_ACCESS           ; 6.22 measured (KERN4.TXT, K4 S); was 9
        jmp     i21_fail

;--- file_trunc - SI = SFT.  The file ends at the current position -----
;
; AS MS-DOS's WRTEOF HAS IT: the chain is made to cover exactly the new
; length - clusters added up to it, those past it given back - and only
; then is the length set.  Until v0.63 only the length was set: a file
; made longer this way had no clusters behind its new end (Windows makes
; its swap file 3MB long so, and had one cluster of it), and a file made
; shorter kept every cluster it had, lost to everything once closed.  If
; the volume fills first the length stays as it was, AND THE CLUSTERS IT
; TOOK ON THE WAY GO BACK (2026-11-21) - as MS-DOS's ALLOCATE gives
; back what it could not finish.  They used to stay on the file's chain
; behind a length that did not cover them: CHKDSK said "allocation
; error, size adjusted", and a volume filled that way stayed full until
; the file was deleted.  The write of nothing reports nothing written
; either way.
file_trunc:
        pushad
        mov     eax,dword ptr [si+SFT_POS]
ft_to:
        mov     dword ptr [ft_want],eax ; the length the chain is cut to fit
        or      eax,eax
        jz      ft_none

        dec     eax                     ; the cluster of the last byte
ft_reach:
        push    eax
        call    sft_clus                ; -> EBX
        pop     eax
        jnc     ft_have
        call    sft_grow                ; not there yet: one more
        jnc     ft_reach
        ; The volume is full.  Back to the length the file has - once: a
        ; chain that does not reach even that is left as it is.
        mov     eax,dword ptr [si+SFT_SIZE]
        cmp     eax,dword ptr [ft_want]
        je      ft_done
        jmp     ft_to
ft_have:
        ; ...and nothing after it
        push    si
        mov     al,[si+SFT_DRIVE]
        call    rd_getvol               ; SI = the volume
        jc      ft_popset
        mov     eax,ebx
        call    fat_get                 ; what follows it
        call    fat_eoc
        jc      ft_popset               ; nothing: it was the last
        cmp     eax,2
        jb      ft_popset
        push    eax
        mov     eax,ebx
        mov     edx,0FFFFFFFh
        call    fat_put                 ; it is the last now
        pop     eax
        call    fat_freechain           ; and the rest go back
ft_popset:
        pop     si
        jmp     short ft_set

ft_none:
        ; Cut to nothing: the whole chain goes back
        mov     ebx,dword ptr [si+SFT_START]
        cmp     ebx,2
        jb      ft_set
        push    si
        mov     al,[si+SFT_DRIVE]
        call    rd_getvol
        jc      ft_pop
        mov     eax,ebx
        call    fat_freechain
ft_pop:
        pop     si
        mov     dword ptr [si+SFT_START],0
ft_set:
        mov     eax,dword ptr [ft_want]
        mov     dword ptr [si+SFT_SIZE],eax
        or      byte ptr [si+SFT_FLAGS],SFF_WRITTEN
        mov     dword ptr [si+SFT_CURCLUS],0    ; walks start again from
        mov     dword ptr [si+SFT_CURIDX],0     ; the front: the one it was
        call    rs_cut                          ; at may be gone - and the
ft_done:                                        ; file's other opens' too
        popad
        ret

ft_want     dd  0                       ; the length file_trunc is making

;--- 42h seek --------------------------------------------------------
fn42:
        call    i21_hsft
        movzx   eax,word ptr [bp+F_CX]
        shl     eax,16
        mov     ax,[bp+F_DX]
        mov     cl,byte ptr [bp+F_AX]   ; 0 from the start, 1 from here,
        or      cl,cl                   ; 2 from the end (OR and DEC are
        je      f42_set                 ; a byte shorter than CMP each,
        dec     cl                      ; 2026-12-24)
        je      f42_cur
        dec     cl
        je      f42_end
        jmp     i21_unsup
f42_cur:
        add     eax,dword ptr [si+SFT_POS]
        jmp     short f42_set
f42_end:
        ; A REDIRECTOR'S FILE opened deny-none or deny-read is the one case
        ; where somebody else may have moved its end since it was opened,
        ; so DOS asks the redirector where the end is (1121h; DOS4SRC
        ; dos/handle.asm, $LSEEK).  Anything else is measured against the
        ; size in the entry, which is DOS's field in either kind.
        call    sft_isnet
        jne     f42_size
        mov     dl,byte ptr [si+SFT_MODE]
        and     dl,70h
        cmp     dl,40h                  ; deny none
        je      f42_net
        cmp     dl,30h                  ; deny read
        jne     f42_size
f42_net:
        mov     cx,[bp+F_CX]
        mov     dx,[bp+F_DX]
        mov     ax,1121h
        call    net_sft                 ; -> DX:AX, the new position
        jc      f42_fail
        shl     edx,16
        mov     dx,ax
        mov     eax,edx
        jmp     short f42_set
f42_size:
        add     eax,dword ptr [si+SFT_SIZE]
f42_set:
        mov     dword ptr [si+SFT_POS],eax
        mov     [bp+F_AX],ax
        shr     eax,16
        mov     [bp+F_DX],ax
        jmp     i21_ok
f42_fail:
        jmp     i21_fail

;--- 45h duplicate a handle ------------------------------------------
fn45:
        call    i21_hsft
        push    bx
        call    jft_alloc               ; -> BX
        jc      f45_full
        mov     cx,bx
        pop     bx
        push    es
        push    di
        mov     es,[rd_psp]
        push    cx
        call    jft_ptr                 ; -> ES:DI the table
        pop     cx
        mov     al,es:[bx+di]
        mov     bx,cx
        mov     es:[bx+di],al
        pop     di
        pop     es
        call    sft_addref
        mov     [bp+F_AX],bx
        jmp     i21_ok
f45_full:
        pop     bx
        mov     ax,ERR_NOHANDLES
        jmp     i21_fail

;--- 46h force one handle to be another ------------------------------
fn46:
        call    i21_hsft
        mov     cx,[bp+F_CX]
        push    es
        push    di
        mov     es,[rd_psp]
        push    cx
        call    jft_ptr                 ; CX = how many there really are
        mov     di,cx
        pop     cx
        cmp     cx,di
        pop     di
        pop     es
        jae     f46_bad

        ; If the target is open, close it first - which is exactly what
        ; makes "> file" work: handle 1 is forced onto the file, and
        ; the console it used to be goes away.
        push    bx
        mov     bx,cx
        call    sft_get
        jc      f46_free
        call    sft_release
f46_free:
        pop     bx
        push    es
        push    di
        mov     es,[rd_psp]
        push    cx
        call    jft_ptr
        pop     cx
        mov     al,es:[bx+di]
        mov     bx,cx
        mov     es:[bx+di],al
        pop     di
        pop     es
        call    sft_addref
        jmp     i21_ok
f46_bad:
        jmp     i21_ebadh

;--- 41h delete ------------------------------------------------------
; The answers are MS-DOS 6.22's (DOS4SRC dos\delete.asm and $UNLINK):
; a device, 5; a bad path, a trailing "\" or a wildcard, 3; the root,
; 5; a directory or nothing there, 2; read-only, 5.  A wildcard and NUL
; were "not found" (dir_findfcb compares names byte for byte, so "?"
; matched nothing), and the root and a trailing "\" were too.
fn41:
        call    net_canon_dx
        jc      f41_bad
        pushf                           ; NZ: a redirector's drive
        ; A DEVICE ON ANY DRIVE IS 5, a redirector's too: MS-DOS finds
        ; the device before it asks the redirector (DOS4SRC dos\delete.asm,
        ; $UNLINK).  NUL on a drive 32-bit file access had was the
        ; redirector's 2 until 2026-12-20 (LOC6.TXT A3, AFTER-REVIEW 16).
        call    rd_esdx                 ; ES:SI = the caller's DS:DX
        call    dev_name
        jnc     f41_dev
        popf
        jnz     f41_net
        call    rd_path                 ; (a "\" at the end: net_canon's 3)
        jc      f41_bad
        call    rn_badname              ; the root, or a wildcard
        jc      f41_notplain
        call    dir_findfcb
        jc      f41_nofile
        mov     bx,[rd_deoff]
        test    byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_DIR
        jnz     f41_nofile
        test    byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_READONLY
        jnz     f41_ro
        call    rs_del                  ; nor one that is open (RMSHARE)

        call    rd_declus               ; -> EBX
        ; The entry at rd_deoff and no other.  Until v0.60 a line above
        ; this one also wrote E5h at rd_dirbuf + DE_NAME - the FIRST
        ; entry of the sector - so every delete took a second file with
        ; it: CONFIG.SYS, the first time anything was deleted on RMDOS
        ; and looked at afterwards.
        push    bx
        mov     bx,[rd_deoff]
        call    rn_droplfn              ; its long name goes with it
        mov     byte ptr [rd_dirbuf + bx + DE_NAME],0E5h
        pop     bx
        call    dir_commit
        cmp     ebx,2
        jb      f41_nochain
        mov     eax,ebx
        call    fat_freechain
f41_nochain:
        call    rd_noshare              ; this DOS's disk (RMDEV3.INC)
        jmp     i21_okflush
f41_notplain:
        cmp     byte ptr [rd_fcb],' '   ; blank: the root itself
        je      f41_ro
f41_nopath:
        jmp     i21_enopath
f41_dev:
        popf
f41_ro:
        jmp     i21_eaccess
f41_nofile:
        jmp     i21_enofile
f41_bad:
        jmp     i21_fail
f41_net:
        ; A redirector's: $UNLINK's search attribute, hidden and system
        ; files may go, and no wildcards (RMNET.INC) - 3, its NotFound
        ; label's answer, which was 2 here until 2026-12-01
        call    net_nometa
        jc      f41_nopath
        mov     al,ATTR_HIDDEN OR ATTR_SYSTEM
        call    net_sattr
        mov     ax,1113h
        jmp     net_simple

;=====================================================================
; 13h - delete every file the FCB matches, in the current directory of
;       its drive.  DS:DX -> the FCB, extended or not.
;
; MS-DOS's $FCB_Delete is TransFCB then DOS_Delete (DOS4SRC dos/fcbio.asm,
; dos/delete.asm), and this is the same two steps: the FCB becomes a
; name, "D:NAME????.EXT" with the drive's current directory understood,
; and every entry that name matches goes.  An extended FCB's attribute
; lets hidden and system files be matched; directories and the volume
; label never are, and a read-only file is passed over, as DOS_Delete
; passes it over.  AL = 0 if anything went, FFh if nothing did - with
; 59h's error "access denied" if something matched and was read-only,
; "file not found" if nothing matched at all.  A redirector's drive has
; each match deleted by its name (fb13_net, RMFCB.INC): its server takes
; no question marks and no search attribute.
;
; There is no carry: FCB calls answer in AL.
;=====================================================================
fn13:
        call    fb_get                  ; ES:SI = the FCB, fb_attr - and
        mov     di,OFFSET f13_path      ; THE NAME, as TransFCB makes it
        call    fb_mkname               ; (both RMFCB.INC, the other FCB
                                        ; calls', since 2026-12-13)
        push    cs
        pop     es
        mov     si,OFFSET f13_path
        call    net_canon
        jc      f13_err
        jnz     f13_net
        call    rd_path                 ; -> EBX the directory, rd_fcb, SI
        jc      f13_err
        mov     [f13_vol],si
        push    cs
        pop     es
        push    si
        mov     si,OFFSET rd_fcb
        mov     di,OFFSET f13_name
        mov     cx,11
        cld
        rep     movsb
        pop     si
        mov     byte ptr [f13_hit],0
        mov     byte ptr [f13_found],0
        mov     eax,ebx
        call    dir_first
        jc      f13_done
f13_sector:
        mov     si,[f13_vol]
        mov     eax,dword ptr [rd_dfsec]
        call    dir_win
        jc      f13_done
        xor     bx,bx
f13_entry:
        mov     al,byte ptr [rd_dirbuf + bx]
        or      al,al
        jz      f13_done                ; the end of the directory
        cmp     al,0E5h
        je      f13_next
        mov     al,byte ptr [rd_dirbuf + bx + DE_ATTR]
        test    al,ATTR_DIR OR ATTR_VOLUME
        jnz     f13_next                ; and a long-name piece is both
        mov     ah,[fb_attr]
        not     ah
        and     ah,al
        test    ah,ATTR_HIDDEN OR ATTR_SYSTEM
        jnz     f13_next                ; not asked for
        mov     di,OFFSET f13_name
        lea     si,[rd_dirbuf + bx]
        mov     cx,11
f13_cmp:
        mov     ah,[di]
        cmp     ah,'?'
        je      f13_cmpnext
        cmp     ah,[si]
        jne     f13_next
f13_cmpnext:
        inc     si
        inc     di
        loop    f13_cmp
        mov     byte ptr [f13_found],1
        test    al,ATTR_READONLY        ; read-only: kept unless the FCB's
        jz      f13_rw                  ; attribute asks for read-only, as
        test    byte ptr [fb_attr],ATTR_READONLY        ; DOS_DELETE (DOS4SRC
        jz      f13_next                ; dos\delete.asm; FCB3.TXT A1)
f13_rw:
        call    rs_f13                  ; nor one that is open (RMSHARE)

        ; one of them: its long name, the entry, then the chain
        mov     [rd_deoff],bx
        push    bx
        call    rd_declus               ; -> EBX
        mov     dword ptr [f13_clus],ebx
        pop     bx
        call    rn_droplfn
        mov     byte ptr [rd_dirbuf + bx + DE_NAME],0E5h
        call    dir_commit
        mov     eax,dword ptr [f13_clus]
        cmp     eax,2
        jb      f13_nochain
        mov     si,[f13_vol]
        call    fat_freechain
f13_nochain:
        mov     byte ptr [f13_hit],1
        call    rd_nsfcb                ; 59h's locus 1 without sharing,
f13_next:                               ; as 6.22 (RMDEV3.INC)
        add     bx,DE_LEN
        cmp     bx,SECSIZE
        jb      f13_entry
        mov     si,[f13_vol]
        call    dir_next
        jnc     f13_sector
f13_done:
        call    rd_flush
        cmp     byte ptr [f13_hit],0
        je      f13_none
        jmp     i21_ok0
f13_none:
        mov     ax,ERR_NOFILE
        cmp     byte ptr [f13_found],0
        je      f13_err
        mov     ax,ERR_ACCESS
f13_err:
        mov     [rd_lasterr],ax
        jmp     i21_okff
f13_net:
        jmp     fb13_net                ; each match by name (RMFCB.INC)

f13_hit     db  0                       ; something was deleted
f13_found   db  0                       ; something matched
f13_vol     dw  0
f13_clus    dd  0
f13_name    db  11 dup(0)
f13_path    db  16 dup(0)               ; "D:NAME????.EXT"

;--- 43h get or set attributes ---------------------------------------
; MS-DOS 6.22's answers (OPENCR2, 2026-12-01): a name that ends in "\"
; and a wildcard are 3, and the root - "C:\", "\", "C:\DOS\.." - is a
; directory, CX = 10h.  This answered the first as the directory it
; named, the second 2, and the root 2.
;
; ONLY READ-ONLY, HIDDEN, SYSTEM AND ARCHIVE MAY BE SET.  MS-DOS 6.22's
; Set_File_Attribute refuses any other bit in CX - CH, the directory and
; volume bits, 40h, 80h - with 5 before it looks for the name or asks a
; redirector, so a name that is not there, or ends in "\", is 5 as well
; (DOS4SRC dos\finfo.asm).  An empty name, a letter with no drive and a
; wildcard are 3 first: $CHMOD's TransPathSet and cMeta test (dos\
; file.asm).  This wrote 40h and 80h to the disk (ATTRBITS, 2026-12-01).
fn43:
        cmp     byte ptr [bp+F_AX],1
        jne     f43_canon
        test    word ptr [bp+F_CX],0FFFFh XOR (ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_ARCHIVE)
        jz      f43_canon
        call    rd_esdx                 ; ES:SI = the caller's DS:DX
        call    rd_canon                ; -> AL = the drive
        jc      f43_nopath
        call    cds_inuse               ; (RMNET.INC)
        jz      f43_nopath
        call    net_nometa
        jc      f43_nopath
        jmp     f43_deny
f43_canon:
        call    net_canon_dx            ; (a "\" at the end: its 3)
        jc      f43_bad
        jnz     f43_net
        ; A DEVICE IS 5 TO 4301h: Set_File_Attribute's set_check_device.
        ; 4300h's "not found" is Get_File_Info's - 2, or 3 where the
        ; directory in front of it is not there (f43_dev, RMDEV3.INC).
        call    rd_esdx                 ; ES:SI = the caller's DS:DX
        call    dev_name
        jc      f43_path
        cmp     byte ptr [bp+F_AX],1
        je      f43_deny
        jb      f43_dev                 ; (AL past 1: f43_set's refusal)
f43_path:
        call    rd_path
        jc      f43_bad
        cmp     byte ptr [rd_fcb],' '
        je      f43_root
        call    rn_wild                 ; (RMNAME.INC)
        jc      f43_nopath
        call    dir_findfcb
        jc      f43_nofile
        mov     bx,[rd_deoff]
        mov     al,byte ptr [bp+F_AX]
        or      al,al
        jnz     f43_set
        movzx   cx,byte ptr [rd_dirbuf + bx + DE_ATTR]
f43_got:
        mov     [bp+F_CX],cx            ; and in AX, as MS-DOS 6.22 leaves
        mov     [bp+F_AX],cx            ; them (F24B, NOTES 2026-12-01)
        jmp     i21_ok
f43_set:
        cmp     al,1
        jne     f43_fn
        ; The entry's own bits but the four stay as they are: a directory
        ; given new attributes is still a directory, and 40h and 80h,
        ; which DOS does not use and a disk may carry, are kept, as MS-DOS
        ; keeps them.  CL can hold only the four (fn43 refused the rest).
        mov     cl,byte ptr [bp+F_CX]
        mov     al,byte ptr [rd_dirbuf + bx + DE_ATTR]
        and     al,NOT (ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_ARCHIVE)
        or      cl,al
        mov     byte ptr [rd_dirbuf + bx + DE_ATTR],cl
        call    dir_commit
        ; AND THE DRIVE IN AL AND AH, which is what MS-DOS 6.22 leaves in
        ; AX - 0202h on C:, measured on MS-DOS 6.22 (F24B, 2026-12-01).
        ; This left the caller's 4301h.
        mov     al,[rp_drv]
        mov     ah,al
        mov     [bp+F_AX],ax
        call    rd_noshare              ; this DOS's disk (RMDEV3.INC)
        jmp     i21_okflush
f43_fn:
        jmp     i21_unsup
f43_nofile:
        jmp     i21_enofile
f43_bad:
        jmp     i21_fail
f43_nopath:
        jmp     i21_enopath
f43_root:
        cmp     byte ptr [bp+F_AX],0    ; read: a directory; set: nothing
        jne     f43_deny                ; to set (5)
        mov     cx,ATTR_DIR
        jmp     short f43_got
f43_deny:
        jmp     i21_eaccess

        ; A REDIRECTOR'S: 110Fh answers the attributes in AX, and 110Eh
        ; is pushed the new ones, which DOS lets be only read-only,
        ; hidden, system and archive (DOS4SRC dos/finfo.asm and $CHMOD;
        ; fn43 has refused any other bit before it got here)
f43_net:
        call    net_nometa
        jc      f43_netpath
        mov     al,ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_DIR
        call    net_sattr
        mov     al,byte ptr [bp+F_AX]
        or      al,al
        jnz     f43_netset
        mov     ax,110Fh
        call    net_pcall               ; -> AX = the attributes
        jc      f43_bad
        mov     cx,ax                   ; in CX and AX, as on a disk ($CHMOD
        jmp     f43_got                 ; leaves Get_File_Info's AX there)
f43_netset:
        cmp     al,1
        jne     f43_fn
        mov     ax,[bp+F_CX]
        mov     word ptr [net_parm],ax
        mov     ax,110Eh
        call    net_pcall
        jc      f43_bad
        ; AX AS THE REDIRECTOR LEFT IT: MS-DOS's Set_File_Attribute
        ; returns from the INT 2Fh with it, and $CHMOD hands it to the
        ; caller (DOS4SRC dos\finfo.asm, dos\file.asm).  This left the
        ; caller's 4301h.
        mov     [bp+F_AX],ax
        jmp     i21_ok
f43_netpath:
        jmp     i21_enopath

;--- 57h a file's time and date --------------------------------------
;--- AL BEFORE THE HANDLE: 02h and up are 1 whatever BX is, as MS-DOS
;--- 6.22 answers (DOS4SRC dos\handle.asm, $File_Times, tests AL first;
;--- measured, DEV47.TXT 2.1).  Until 2026-12-21 a bad handle was 6
;--- there (AFTER-REVIEW item 47).
fn57:
        mov     al,byte ptr [bp+F_AX]
        cmp     al,1
        ja      f57_fn
        call    i21_hsft
        mov     al,byte ptr [bp+F_AX]
        or      al,al
        jnz     f57_set
        mov     ax,[si+SFT_TIME]
        mov     [bp+F_CX],ax
        mov     ax,[si+SFT_DATE]
        mov     [bp+F_DX],ax
        jmp     i21_ok
f57_set:
        mov     ax,[bp+F_CX]
        mov     [si+SFT_TIME],ax
        mov     ax,[bp+F_DX]
        mov     [si+SFT_DATE],ax
        call    sft_isnet
        je      f57_netset
        or      byte ptr [si+SFT_FLAGS],SFF_WRITTEN
        and     byte ptr [si+SFT_FLAGS],NOT SFF_DATENOW AND 0FFh
f57_dos:
        ; DOS's flags word says it, a file's and a device's, as a
        ; redirector's (which looks at it at its close): not clean, and
        ; do not stamp it (DOS4SRC dos/handle.asm, $File_Times).  6.22
        ; shows 4002h for C:, and for a device 4400h's 40h cleared - CON
        ; 8093h, CLOCK$ 8088h - until a write sets it again (f40_dev;
        ; measured, SFT36.TXT T1, DEV47.TXT 2.3).  A disk file's 4400h
        ; leaves the high byte out (f44_get).  A device's word was left
        ; alone until 2026-12-21 (AFTER-REVIEW item 49 D3).
        and     byte ptr [si+SFT_DEVINFO],NOT NF_CLEAN AND 0FFh
        or      byte ptr [si+SFT_DEVINFO+1],NF_NODATE
f57_done:
        jmp     i21_ok
f57_netset:
        ; THIS DOS'S OWN REDIRECTOR'S FILE (RMNET2.INC) LEAVES THE WORD
        ; ALONE, as Windows for Workgroups' answers 5701h on a share
        ; without DOS: 4400h 004Ah or 000Ah before and after, 440Ah
        ; 804Ah or 800Ah (measured, DEV47.TXT 2.5).  Its own SFF_N2DATE
        ; says it instead, and the last close sends the date (n2_close,
        ; AFTER-REVIEW item 38).  This cleared 40h and set 4000h until
        ; 2026-12-21 (AFTER-REVIEW item 50 S2).  Another redirector's
        ; file has DOS's word, as $File_Times writes it.
        call    n2_simine
        jne     f57_dos
        or      byte ptr [si+SFT_FLAGS],SFF_N2DATE
        jmp     short f57_done
f57_fn:
        jmp     i21_unsup

;--- 44h IOCTL: RMIOCTL.INC, behind the stack slots, where the room is.

;--- 39h, 3Ah, 3Bh - directories -------------------------------------
fn3B:
        call    net_canon_dx            ; "C:\DOS\" is 3 there, as MS-DOS 6.22
        jc      f3B_bad                 ; says (OPENCR2, 2026-12-01; it went
        jnz     f3B_net                 ; there)
        call    rd_path
        jc      f3B_bad
        ; rd_path stopped at the last component, so look it up and
        ; stand there.  An empty last component is the root ("C:\",
        ; "\", "C:\DOS\.."), where the walk already is.
        cmp     byte ptr [rd_fcb],' '
        je      f3B_here
        call    dir_findfcb
        jc      f3B_nopath
        push    bx
        mov     bx,[rd_deoff]
        test    byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_DIR
        pop     bx
        jz      f3B_nopath
        call    rd_declus               ; -> EBX
f3B_here:
        ; THE PATH TEXT GOES IN WITH THE CLUSTER.  Until v0.60 only the
        ; cluster did, so 47h answered the root after every CD and a
        ; prompt of $P never moved; and since relative paths now start
        ; from this text (rd_canon), it is the directory, not a label.
        ; rd_canbuf still holds what rd_path walked: "D:\" and the rest.
        cmp     word ptr [rc_nul],OFFSET rd_canbuf + RC_DIRMAX
        ja      f3B_nopath              ; longer than a DOS path may be
        mov     al,byte ptr [rp_drv]
        movzx   di,al
        mov     ax,CDS_LEN
        mul     di
        mov     di,ax
        add     di,RL_CDS
        push    es
        mov     es,[rd_lowseg]          ; the CDS is in the block below 64K
        mov     dword ptr es:[di+CDS_CLUS],ebx
        add     di,CDS_PATH
        mov     si,OFFSET rd_canbuf + 3
        cld
f3B_copy:
        lodsb
        stosb
        or      al,al
        jnz     f3B_copy
        pop     es
        jmp     i21_ok
f3B_nopath:
        jmp     i21_enopath
f3B_bad:
        jmp     i21_fail

f3B_net:
        jmp     net_chdir               ; a redirector's drive - RMNET.INC

;--- 47h where am I?  DL = drive, DS:SI -> 64 bytes ------------------
; The text path is kept alongside the cluster because there is no way
; to reconstruct it: a directory knows its parent through "..", but
; not its own name, so walking up gives the shape of the path and none
; of the words in it.
fn47:
        mov     al,byte ptr [bp+F_DX]
        call    drv_arg
        call    cds_inuse               ; a letter in use, ours or a
        jz      f47_bad                 ; redirector's
        push    es
        movzx   si,al
        mov     ax,CDS_LEN
        mul     si
        mov     si,ax
        add     si,RL_CDS
        mov     es,[bp+F_DS]
        mov     di,[bp+F_SI]
        mov     cx,64
        push    ds
        mov     ds,word ptr cs:[rd_lowseg]      ; the CDS is in the block
        ; FROM THE END OF THE DRIVE'S OWN ROOT, as $CURRENT_DIR takes it
        ; (curdir_end): "C:\" ends at 2, and a redirector's root can be
        ; longer - "\\SERVER\SHARE" - and is not part of the answer
        mov     ax,word ptr [si+CDS_BACK]
        cmp     ax,64
        jbe     f47_root
        mov     ax,2
f47_root:
        add     si,ax
        cmp     byte ptr [si],'\'
        jne     f47_copy
        inc     si
f47_copy:
        cld                                     ; below 64K
f47_byte:
        lodsb                                   ; up to its NUL, and no
        stosb                                   ; further into the
        or      al,al                           ; structure
        loopnz  f47_byte
        mov     byte ptr es:[di-1],0            ; 64 without one: ended
        pop     ds
        pop     es
        mov     word ptr [bp+F_AX],0100h
        jmp     i21_ok
f47_bad:
        jmp     i21_ebaddrv

;--- 4Eh find first, 4Fh find next -----------------------------------
fn4E:                                   ; (r4_dev, RMDEV3.INC, first)
        call    net_canon_dx            ; "C:\DOS\" is 3 there, as MS-DOS 6.22
        jc      f4E_bad                 ; says; rd_canon drops the "\", and
        jnz     f4E_net                 ; this looked for DOS in C:\ instead
        call    rd_path
        jc      f4E_bad
        mov     [rd_ffdrv],al           ; which drive - the DTA records it,
                                        ; and 4Fh finds the volume by it
        mov     [rd_ffvol],si
        mov     dword ptr [rd_ffdir],ebx
        mov     al,byte ptr [bp+F_CX]
        mov     [rd_ffattr],al
        call    ff_labelonly
        jne     f4E_dir
        mov     dword ptr [rd_ffdir],0  ; the label is the root's (ff_match)
f4E_dir:

        push    cs
        pop     es
        mov     si,OFFSET rd_fcb
        mov     di,OFFSET rd_ffname
        mov     cx,11
        push    ds
        push    cs
        pop     ds
        cld
        rep     movsb
        pop     ds

        mov     si,[rd_ffvol]
        mov     eax,dword ptr [rd_ffdir]
        call    dir_first
        jc      f4E_none
        mov     eax,dword ptr [rd_dfsec]
        mov     dword ptr [rd_ffsec],eax
        mov     eax,dword ptr [rd_dfclus]
        mov     dword ptr [rd_ffclus],eax
        mov     eax,dword ptr [rd_dfleft]
        mov     dword ptr [rd_ffleft],eax
        mov     al,[rd_dfroot]
        mov     [rd_ffroot],al
        mov     word ptr [rd_ffent],0
        jmp     short f4F_scan
f4E_none:
IFDEF RMDOS_USBDBG
        push    ax
        mov     al,'g'
        call    udbg1
        pop     ax
ENDIF
        mov     ax,12h                  ; no more files, DOS's answer to
        jmp     i21_fail                ; a search that finds nothing
f4E_nopath:
        jmp     i21_enopath
f4E_bad:
IFDEF RMDOS_USBDBG
        push    ax
        mov     al,'b'
        call    udbg1
        pop     ax
ENDIF
        jmp     i21_fail
f4E_net:
IFDEF RMDOS_USBDBG
        push    ax
        mov     al,'n'
        call    udbg1
        pop     ax
ENDIF
        mov     al,byte ptr [bp+F_CX]   ; a redirector's drive: the search
        call    net_sattr               ; attribute is the caller's CL
        mov     ax,111Bh
        jmp     net_find

fn4F:
        ; A SEARCH A REDIRECTOR STARTED says so in the first of its
        ; twenty-one bytes, bit 7, which no drive number of this DOS's
        ; own has; DOS gives the twenty-one back to it in SEARCHBUF.
        push    es
        mov     es,[rd_dtaseg]
        mov     di,[rd_dtaoff]
        test    byte ptr es:[di],80h
        pop     es
        jz      f4F_ours
        jmp     net_findnext            ; RMNET.INC
f4F_ours:
        ; THE SEARCH IS IN THE CALLER'S DTA, not in these globals - see
        ; ff_seek for why that distinction is the whole of this bug.
        call    ff_seek
        jc      f4F_none
f4F_scan:
        mov     si,[rd_ffvol]
        mov     eax,dword ptr [rd_ffsec]
        mov     dword ptr [rd_dfsec],eax
        mov     eax,dword ptr [rd_ffclus]
        mov     dword ptr [rd_dfclus],eax
        mov     eax,dword ptr [rd_ffleft]
        mov     dword ptr [rd_dfleft],eax
        mov     al,[rd_ffroot]
        mov     [rd_dfroot],al
f4F_sector:
IFDEF RMDOS_USBDBG
        push    ax
        mov     al,'S'
        call    udbg1
        pop     ax
ENDIF
        mov     eax,dword ptr [rd_dfsec]
        call    dir_win
        jc      f4F_none
        mov     bx,[rd_ffent]
f4F_entry:
        cmp     bx,SECSIZE
        jae     f4F_nextsec
        mov     al,byte ptr [rd_dirbuf + bx]
        or      al,al
        jz      f4F_none
        cmp     al,0E5h
        je      f4F_next
        mov     al,byte ptr [rd_dirbuf + bx + DE_ATTR]
        and     al,0Fh
        cmp     al,0Fh
        je      f4F_next
        push    bx
        call    ff_match
        pop     bx
        jc      f4F_next
        jmp     short f4F_found
f4F_next:
        add     bx,DE_LEN
        jmp     short f4F_entry
f4F_nextsec:
        mov     word ptr [rd_ffent],0
        call    dir_next
        jc      f4F_none
        mov     eax,dword ptr [rd_dfsec]
        mov     dword ptr [rd_ffsec],eax
        mov     eax,dword ptr [rd_dfclus]
        mov     dword ptr [rd_ffclus],eax
        mov     eax,dword ptr [rd_dfleft]
        mov     dword ptr [rd_ffleft],eax
        jmp     short f4F_sector
f4F_found:
        add     bx,DE_LEN
        mov     [rd_ffent],bx
        sub     bx,DE_LEN
        call    ff_fill
        jmp     i21_okw0                ; AX = 0 after a find that found, 4Eh
                                        ; and 4Fh, as MS-DOS 6.22 answers both
                                        ; (KERN3.TXT, measured); the caller's
                                        ; AX was left
f4F_none:
        mov     word ptr [rd_ffvol],0
        mov     ax,12h                  ; no more files (was 2 up to v0.69)
        jmp     i21_fail

;--- ff_match - BX = an entry.  CF set if it does not match the search
ff_match:
        push    si
        push    di
        push    cx
        ; A SEARCH FOR THE LABEL ALONE - 08h, and the read-only and
        ; archive bits do not count - finds the volume label and nothing
        ; else, in the root (fn4E), as DOS's FindEntry (DOS4SRC dos\dir.asm)
        ; and MS-DOS 6.22 (measured, FCB2.TXT, R10) answer it.  It found
        ; every ordinary file as well, and 11h's 09h and 28h did too.
        mov     al,[rd_ffattr]
        call    ff_labelonly
        jne     ffm_rule
        mov     al,byte ptr [rd_dirbuf + bx + DE_ATTR]
        and     al,ATTR_VOLUME OR ATTR_DIR
        cmp     al,ATTR_VOLUME
        jne     ffm_no
        jmp     short ffm_name
ffm_rule:
        ; the attribute rule: a plain search never returns a directory,
        ; a hidden file or a system file, but a search that asks for
        ; any of those gets ordinary files as well
        mov     al,byte ptr [rd_dirbuf + bx + DE_ATTR]
        mov     ah,[rd_ffattr]
        not     ah
        and     al,ATTR_DIR OR ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_VOLUME
        and     al,ah
        jnz     ffm_no
ffm_name:
        lea     si,[rd_dirbuf + bx]
        mov     di,OFFSET rd_ffname
        mov     cx,11
ffm_cmp:
        mov     al,[di]
        cmp     al,'?'
        je      ffm_next
        cmp     al,[si]
        jne     ffm_no
ffm_next:
        inc     si
        inc     di
        loop    ffm_cmp
        pop     cx
        pop     di
        pop     si
        clc
        ret
ffm_no:
        pop     cx
        pop     di
        pop     si
        stc
        ret

;--- ff_labelonly - AL = a search attribute.  ZF if it asks for the
;--- volume label alone: 08h, with the read-only and archive bits not
;--- counted (MS-DOS 6.22 answers 09h and 28h as 08h, measured, R6).
;--- Registers kept.
ff_labelonly:
        push    ax
        and     al,NOT (ATTR_READONLY OR ATTR_ARCHIVE)
        cmp     al,ATTR_VOLUME
        pop     ax
        ret

;=====================================================================
; ff_seek - pick a search up again out of the caller's DTA.
;
; DOS keeps a search going in the twenty-one bytes in front of the
; result, and that is not an implementation detail programs are
; unaware of: it is the ONLY reason a program can have two searches
; open at once.  Windows' File Manager reads a directory tree with
; exactly that - ReadDirLevel enumerates a directory, recurses into
; each subdirectory it finds, and then carries on with the outer
; FindNext - and a DOS that keeps the search in one set of globals
; loses the outer walk the moment the inner one starts.
;
; RMDOS did.  ff_fill had written those bytes since the day it was
; written, and its comment promised 4Fh would carry on from them; 4Fh
; read the globals instead, so the promise was never kept and the
; bytes were decoration.  RMFIND.COM's fourth check is that promise
; made into a test.
;
; The layout is DOS's where DOS's is fixed - the drive at 00h, the
; eleven-byte template at 01h, the search attribute at 0Ch - and this
; kernel's where it has to be, because RMDOS walks a directory by
; absolute sector and wants a 32-bit cluster for FAT32:
;
;   0Dh word   the entry's offset in its sector
;   0Fh dword  the cluster the walk is standing in (0 = a fixed root)
;   13h word   which sector of that cluster
;
; Everything else - the absolute LBA, the sectors left in the cluster,
; whether this is a fixed root - is DERIVED by walking dir_first
; again, so there is no second copy of it that can go stale.  That
; also keeps the state inside DOS's twenty-one bytes, which the byte
; at 15h is the end of: the old code wrote a dword to 12h and put its
; top byte where the found file's attribute goes, and got away with it
; only because the attribute was written afterwards.
;
; CF set if the DTA does not hold a search this DOS can resume.
;=====================================================================
ff_seek:
        push    es
        push    ds
        pusha

        mov     es,[rd_dtaseg]
        mov     di,[rd_dtaoff]

        mov     al,es:[di]
        mov     [rd_ffdrv],al
        call    rd_getvol               ; -> SI, and CF for a drive that
        jc      ffs_bad                 ; has gone away since 4Eh
        mov     [rd_ffvol],si

        mov     al,es:[di+0Ch]
        mov     [rd_ffattr],al
        mov     ax,es:[di+0Dh]
        mov     [rd_ffent],ax

        ; the template, out of the caller's segment and into ours
        mov     bx,es
        mov     si,di
        inc     si
        push    cs
        pop     es
        mov     di,OFFSET rd_ffname
        mov     ds,bx                   ; DS:SI theirs, ES:DI ours
        mov     cx,11
        cld
        rep     movsb
        push    cs
        pop     ds

        ; and where the walk had got to
        mov     es,bx
        mov     di,[rd_dtaoff]
        mov     eax,es:[di+0Fh]
        mov     cx,es:[di+13h]

        mov     si,[rd_ffvol]
        push    cx
        call    dir_first               ; the first sector of that cluster
        pop     cx
        jc      ffs_bad
        movzx   eax,cx                  ; ...and CX sectors along it
        add     dword ptr [rd_dfsec],eax
        sub     dword ptr [rd_dfleft],eax
        jbe     ffs_bad                 ; an index past the end of the unit

        mov     eax,dword ptr [rd_dfsec]
        mov     dword ptr [rd_ffsec],eax
        mov     eax,dword ptr [rd_dfclus]
        mov     dword ptr [rd_ffclus],eax
        mov     eax,dword ptr [rd_dfleft]
        mov     dword ptr [rd_ffleft],eax
        mov     al,[rd_dfroot]
        mov     [rd_ffroot],al
        popa
        pop     ds
        pop     es
        clc
        ret
ffs_bad:
        popa
        pop     ds
        pop     es
        stc
        ret

;--- ff_secidx - AX = which sector of the current cluster, or of the
;--- fixed root, the walk is standing on.  Derived rather than tracked:
;--- dir_first sets the count for the whole unit and dir_next counts it
;--- down, so what is left says how far in we are.
ff_secidx:
        push    esi
        push    ebx
        mov     si,[rd_ffvol]
        cmp     byte ptr [rd_ffroot],0
        je      ffx_cluster
        movzx   eax,word ptr [si+VOL_ROOTENT]
        shl     eax,5
        add     eax,SECSIZE - 1
        shr     eax,9
        jmp     short ffx_left
ffx_cluster:
        movzx   eax,byte ptr [si+VOL_SPC]
ffx_left:
        sub     eax,dword ptr [rd_ffleft]
        pop     ebx
        pop     esi
        ret

;--- ff_fill - BX = the entry.  Write the caller's DTA ---------------
ff_fill:
        pusha
        push    es
        mov     es,[rd_dtaseg]
        mov     di,[rd_dtaoff]

        ; The first 21 bytes are DOS's own place to keep the search
        ; going, and ff_seek above is the code that carries on from
        ; them.  They end AT 15h, where the found file starts.
        push    bx
        push    di
        mov     al,[rd_ffdrv]
        mov     es:[di],al
        inc     di
        mov     si,OFFSET rd_ffname
        mov     cx,11
        push    ds
        push    cs
        pop     ds
        cld
        rep     movsb
        pop     ds
        mov     al,[rd_ffattr]
        mov     es:[di],al              ; 0Ch
        inc     di
        mov     ax,[rd_ffent]
        mov     es:[di],ax              ; 0Dh
        add     di,2
        mov     eax,dword ptr [rd_ffclus]
        mov     es:[di],eax             ; 0Fh
        add     di,4
        call    ff_secidx
        mov     es:[di],ax              ; 13h, and 15h is the next byte
        pop     di
        pop     bx

        add     di,15h
        mov     al,byte ptr [rd_dirbuf + bx + DE_ATTR]
        mov     es:[di],al
        mov     ax,word ptr [rd_dirbuf + bx + DE_TIME]
        mov     es:[di+1],ax
        mov     ax,word ptr [rd_dirbuf + bx + DE_DATE]
        mov     es:[di+3],ax
        mov     eax,dword ptr [rd_dirbuf + bx + DE_SIZE]
        mov     es:[di+5],eax

        ; and the name, as text with a dot in it again
        add     di,9
        lea     si,[rd_dirbuf + bx]
        mov     cx,8
ffl_base:
        mov     al,[si]
        cmp     al,' '
        je      ffl_baseend
        mov     es:[di],al
        inc     di
        inc     si
        loop    ffl_base
ffl_baseend:
        lea     si,[rd_dirbuf + bx]
        add     si,8
        cmp     byte ptr [si],' '
        je      ffl_noext
        mov     byte ptr es:[di],'.'
        inc     di
        mov     cx,3
ffl_ext:
        mov     al,[si]
        cmp     al,' '
        je      ffl_noext
        mov     es:[di],al
        inc     di
        inc     si
        loop    ffl_ext
ffl_noext:
        mov     byte ptr es:[di],0
        pop     es
        popa
        ret

;--- 56h rename ------------------------------------------------------
;--- 5Ch lock a region: RMSHARE.INC.  Every lock and unlock "succeeded"
;--- here until 2026-12-13, and locked nothing; MS-DOS 6.22 without
;--- SHARE answers 1, and with VSHARE under Windows it locks.
fn5C:
        jmp     rs_lock

;--- 67h how many handles --------------------------------------------
;
; DOS keeps the first twenty in the PSP and MOVES THE TABLE into a
; block of its own when a program wants more, leaving PSP:32h saying
; how many and PSP:34h saying where.  This used to answer "no" to
; anything past twenty, on the grounds that the table cannot grow past
; the PSP - which is true and is not the point: it is not supposed to
; grow there.
;
; Windows' KERNEL asks at start-up.  Refused, it ran on twenty
; handles, and Program Manager's own PROGMAN.INI was the nineteenth
; file it wanted open: twenty-four opens in a row, every one refused
; with "too many open files", and a Program Manager with no groups in
; it.  See jft_ptr above, and NOTES.TXT v0.55.
;
; The new table is stamped as the PROCESS's, so terminating frees it;
; the old one goes back unless it was the PSP itself, which is never
; freed on its own.
fn67:
        mov     ax,[bp+F_BX]
IFDEF DBG_LPT
        push    bx
        mov     bx,ax
        call    rdbg_h67                ; somebody asked - which is the
        pop     bx                      ; thing nobody could see
ENDIF
        or      ax,ax
        jz      f67_ok                  ; nothing asked for is nothing to do
        cmp     ax,JFT_COUNT
        jbe     f67_ok                  ; what is already there is enough
        push    es
        push    ds
        push    si
        push    di
        push    cx
        push    dx
        push    bx
        mov     [rd_jftwant],ax

;--- where the table is now, and how much of it is in use
        mov     es,[rd_psp]
        call    jft_ptr                 ; -> ES:DI, CX
        mov     [rd_jftold],cx
        mov     [rd_jftoff],di
        mov     ax,es
        mov     [rd_jftseg],ax

;--- a block big enough for the new one
        mov     bx,[rd_jftwant]
        add     bx,15
        shr     bx,4
        call    mem_alloc               ; -> AX = segment
        jc      f67_fail
        mov     [rd_jftnew],ax
        mov     bx,ax                   ; and it belongs to the process,
        dec     bx                      ; so that terminating frees it
        mov     es,bx
        mov     bx,[rd_psp]
        mov     word ptr es:[RMCB_OWN],bx

;--- every entry closed...
        mov     es,[rd_jftnew]
        xor     di,di
        mov     cx,[rd_jftwant]
        mov     al,0FFh
        cld
        rep     stosb

;--- ...and then what was already open, copied in
        mov     si,[rd_jftoff]
        mov     cx,[rd_jftold]
        mov     es,[rd_jftnew]
        xor     di,di
        mov     ds,[rd_jftseg]          ; last, because everything above
        cld                             ; reads through DS
        rep     movsb
        push    cs
        pop     ds

;--- the PSP names the new one
        mov     es,[rd_psp]
        mov     ax,[rd_jftwant]
        mov     word ptr es:[32h],ax
        mov     word ptr es:[34h],0
        mov     ax,[rd_jftnew]
        mov     word ptr es:[36h],ax

;--- and the old one goes back, unless it was the PSP itself
        mov     ax,[rd_jftseg]
        cmp     ax,[rd_psp]
        je      f67_done
        dec     ax
        mov     es,ax
        mov     word ptr es:[RMCB_OWN],0
f67_done:
        pop     bx
        pop     dx
        pop     cx
        pop     di
        pop     si
        pop     ds
        pop     es
f67_ok:
        jmp     i21_ok
f67_fail:
        push    cs
        pop     ds
        pop     bx
        pop     dx
        pop     cx
        pop     di
        pop     si
        pop     ds
        pop     es
        jmp     i21_enomem

rd_jftwant  dw  0                       ; 67h: how many were asked for
rd_jftold   dw  0                       ; ...how many there are now
rd_jftoff   dw  0                       ; ...and where they are
rd_jftseg   dw  0
rd_jftnew   dw  0                       ; ...and where they are going

;--- 68h / 6Ah commit a file: its directory entry and everything of ours
;--- go out, as a close would put them (2026-11-21 - it was the windows
;--- alone, and a file's new length waited for its last close).
;---
;--- A REDIRECTOR'S FILE THAT IS NOT CLEAN IS ITS REDIRECTOR'S TO COMMIT:
;--- INT 2Fh 1107h, as MS-DOS's DOS_COMMIT sends it (DOS4SRC dos\close.asm)
;--- - this DOS's own redirector marks the file clean (n2_commit,
;--- RMNET3.INC), and 4400h says 004Ah after it, as Windows for
;--- Workgroups' does (measured, DEV47.TXT 2.5).  Until 2026-12-21 a
;--- redirector's file was not asked, and said 000Ah (AFTER-REVIEW item
;--- 50 S2).  A redirector's refusal is the call's.
fn68:
        call    i21_hsft
        call    sft_isnet
        je      f68_net
        call    file_commit
        jc      f68_gone                ; the entry not the file's: 6
f68_done:
        jmp     i21_okflush
f68_gone:
        jmp     i21_gone
f68_net:
        test    byte ptr [si+SFT_DEVINFO],NF_CLEAN
        jnz     f68_done
        mov     ax,1107h
        call    net_sft
        jnc     f68_done
        jmp     i21_fail

;--- 6Ch the extended open is in RMXOPEN.INC, behind the stack slots.

;=====================================================================
; The subroutine forms, for EXEC and anything else inside RMDOS
;=====================================================================

;--- sub_open - ES:SI -> name, AX = mode -> BX = handle.  CF, AX = why
;=====================================================================
; sub_open - ES:SI a name, AX the mode -> BX a handle.
;
; A DEVICE IS A NAME BEFORE IT IS A FILE, and this went straight to
; the disk.  rd_sftinit hands every process five handles that already
; point at CON, AUX and PRN, and every one of the device paths below -
; dev_read, dev_write, the 44h that reports a character device - has
; worked since v0.45, so the machine looked like it had devices.  It
; could not OPEN one: "CON" is not in any directory, dir_find said so,
; and 3Dh returned "file not found".
;
; That is what stopped Windows.  KRNL286 opens CON five times as it
; starts, gets ERROR_FILE_NOT_FOUND five times, tries again with a
; different access mode, gets it five more times, and gives up with
; "Incorrect MS-DOS version.  MS-DOS 3.1 or greater required." - which
; is a message about the DOS being unusable and not about its version,
; and which sent this release looking at AH=30h, where the answer had
; been 6.22 all along.
;
; Nothing had asked before.  A program that inherits its handles never
; opens CON by name, and every test here inherits them.
;=====================================================================
sub_open:
        push    cx
        push    dx
        push    di
        push    si
        push    es
        mov     [rd_opmode],ax
        call    dev_name                ; CON, AUX, PRN, NUL, LPTn, COMn,
        jc      so_notdev               ; or a driver CONFIG.SYS loaded?
        call    rd_devdir               ; in a directory that is there, or
        jc      so_bad                  ; none, or \DEV\: 3 if not (RMDEV3)
        mov     word ptr [rd_opfail],0
        call    sub_devopen             ; AL = which one
        jnc     so_good
        cmp     word ptr [rd_opfail],0  ; the driver said no, and why
        je      so_nohandles
        mov     ax,[rd_opfail]
        jmp     short so_out
so_notdev:
        call    so_room                 ; no free entry: 4 before the name
        jc      so_out                  ; is looked at (RMXOPEN.INC)
        cmp     byte ptr es:[si],0      ; "" names nothing: 2, as DOS says
        je      so_nofile
        call    net_canon               ; "C:\DIR\": 3 (its rn_trail)
        jc      so_bad
        jnz     so_net
        call    rd_lastwild             ; "C:\NOSUCH\*.*": 2, not 3 (RMDEV3)
        jc      so_nofile
        call    rd_path
        jc      so_bad
        call    so_name                 ; the root 5, a wildcard 2
        jc      so_out
        mov     [rd_opvol],si
        call    dir_findfcb
        jc      so_nofile
        mov     bx,[rd_deoff]
        test    byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_DIR
        jnz     so_ro                   ; a directory: 5, as DOS says
        ; a read-only file opens for reading or not at all (DOS's
        ; open.asm); until 2026-11-04 the attribute was not looked at
        test    byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_READONLY
        jz      so_rwok
        test    byte ptr [rd_opmode],3  ; AL's access bits
        jnz     so_ro
so_rwok:
        call    rs_open                 ; the file's other opens: may it?
        jc      so_out                  ; (RMSHARE.INC)
        call    sub_fromdir
        jc      so_nohandles
        call    rd_noshare              ; this DOS's disk (RMDEV3.INC)
so_good:
        pop     es
        pop     si
        pop     di
        pop     dx
        pop     cx
        clc
        ret
so_nofile:
        mov     ax,ERR_NOFILE
        jmp     short so_out
so_nohandles:
IFDEF DBG_LPT
        call    rdbg_jfail              ; whose table was it, and how full
ENDIF
        mov     ax,ERR_NOHANDLES
        jmp     short so_out
so_ro:
        mov     ax,ERR_ACCESS
        jmp     short so_out
so_bad:
        mov     ax,ERR_NOPATH
so_out:
        pop     es
        pop     si
        pop     di
        pop     dx
        pop     cx
        stc
        ret

;--- so_name - rd_fcb, after rd_path, as an open or a create takes it:
;--- CF and AX = 5 for the root (a blank name), 2 for a wildcard, as
;--- MS-DOS 6.22 answers both (OPENCR, NOTES 2026-12-01).  Until then a
;--- create made the entry it was given: "????????.DAT" for "*.DAT", and
;--- one with a blank name in the root for "C:\" - entries nothing could
;--- name again to delete.  Every register but AX kept, AX too if not.
so_name:
        cmp     byte ptr [rd_fcb],' '
        je      son_root
        call    rn_wild                 ; (RMNAME.INC)
        jc      son_wild
        ret
son_root:
        mov     ax,ERR_ACCESS
        stc
        ret
son_wild:
        mov     ax,ERR_NOFILE
        stc
        ret
so_net:
        ; A REDIRECTOR'S DRIVE: DOS_Open's 1116h, pushed the mode without
        ; its no-inherit bit, with $Open's search attribute - and no
        ; wildcard in the name (RMNET.INC, net_open)
        call    net_nometa
        jc      so_nofile
        mov     al,ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_DIR
        call    net_sattr
        mov     ax,[rd_opmode]
        and     ax,007Fh
        mov     word ptr [net_parm],ax
        mov     ax,1116h
        call    net_open                ; -> BX = the handle
        jc      so_out
        jmp     so_good

;--- sub_fromdir - the entry found in rd_dirbuf at rd_deoff becomes an
;--- open file.  -> BX = the handle, SI = its SFT.  CF: SI unchanged.
;
; SI COMES BACK AS THE SFT, and until v0.60 it came back as whatever the
; caller had in it - the VOLUME RECORD, in sub_create, which then went on
; to use it as the SFT it had just made.  A create set SFF_WRITTEN in
; [volume + 5], the top byte of VOL_START, so the next thing to add
; VOL_START to a sector number (69h, INT 25h/26h, a floppy's re-mount)
; read 32MB past it.  A create that TRUNCATED zeroed VOL_FATLBA through
; SFT_POS, then had file_trunc free a chain named by VOL_SPF on the
; drive named by VOL_SPC - and never truncated the file.
sub_fromdir:
        push    si
        push    di
        push    ax
        call    jft_alloc               ; -> BX
        jc      sfd_bad
        mov     [rd_ophnd],bx
        call    sft_alloc               ; -> SI, AL = index
        jc      sfd_bad
        mov     [rd_opidx],al
        mov     di,[rd_deoff]

        mov     al,[rp_drv]
        mov     [si+SFT_DRIVE],al
        ; A FILE: ITS DRIVE, AND NOT WRITTEN (NF_CLEAN), as every open and
        ; create starts it (DOS4SRC dos\mknode.asm, DOOPEN): 6.22 shows
        ; 0042h for C: until a write or 5701h (sft_touch, fn57) takes the
        ; bit off; a 68h does not put it back.  This never set it, so
        ; Windows' files were 1002h where 6.22's are 1042h (measured,
        ; LDR18.TXT 13 and SFT36.TXT T1).
        or      al,NF_CLEAN
        mov     byte ptr [si+SFT_DEVINFO],al
        mov     byte ptr [si+SFT_DEVINFO+1],0   ; no device bit
        ; THE DRIVE'S PARAMETER BLOCK, WHERE DOS PUTS IT (2026-11-21) - it
        ; was FFFF:FFFF, "there is none", from before rd_sysinit built
        ; the blocks.  IFSMGR.386 counts the files a DOS has open on a
        ; drive before it takes the drive for 32-bit file access - every
        ; entry in use whose pointer here is the block the drive's CDS
        ; names, neither a device nor a redirector's (its Device_Init,
        ; WfW 3.11) - and LEAVES THE DRIVE TO DOS IF THERE IS ONE.  With
        ; nothing here it counted none, took C: with Windows' swap file
        ; open on it by this DOS, and two file systems gave out the same
        ; clusters.  On MS-DOS a temporary swap file on a drive is enough
        ; to keep 32-bit file access off that drive, and now it is here.
        movzx   ax,byte ptr [rp_drv]
        imul    ax,ax,RL_DPBLEN
        add     ax,OFFSET rd_dpbs
        mov     word ptr [si+SFT_DEVPTR],ax
        mov     word ptr [si+SFT_DEVPTR+2],cs
        call    sft_askmode             ; and the flags word's no-inherit
        mov     al,byte ptr [rd_dirbuf + di + DE_ATTR]
        mov     [si+SFT_ATTR],al
        mov     byte ptr [si+SFT_FLAGS],0
        mov     eax,dword ptr [rd_dirbuf + di + DE_SIZE]
        mov     dword ptr [si+SFT_SIZE],eax
        mov     dword ptr [si+SFT_POS],0
        movzx   eax,word ptr [rd_dirbuf + di + DE_CLUSHI]
        shl     eax,16
        mov     ax,word ptr [rd_dirbuf + di + DE_CLUSLO]
        mov     dword ptr [si+SFT_START],eax
        mov     [si+SFT_CLUSLO],ax
        mov     dword ptr [si+SFT_CURCLUS],0
        mov     dword ptr [si+SFT_CURIDX],0
        mov     ax,word ptr [rd_dirbuf + di + DE_TIME]
        mov     [si+SFT_TIME],ax
        mov     ax,word ptr [rd_dirbuf + di + DE_DATE]
        mov     [si+SFT_DATE],ax
        mov     eax,dword ptr [rd_delba]
        mov     dword ptr [si+SFT_DIRLBA],eax
        mov     ax,[rd_deoff]
        mov     [si+SFT_DIROFF],ax
        ; ...AND THE NAME THE ENTRY HAS, as MS-DOS's SFT carries it: the
        ; place above is where the file WAS, and file_commit writes there
        ; only while this name is still there (see there)
        push    cx
        push    si
        push    di
        push    es
        push    ds
        pop     es
        lea     ax,[si+SFT_NAME]
        lea     si,[rd_dirbuf + di + DE_NAME]
        mov     di,ax
        mov     cx,11
        cld
        rep     movsb
        pop     es
        pop     di
        pop     si
        pop     cx
        call    rs_own                  ; whose, and what its other opens
                                        ; know of it (RMSHARE.INC)
        push    es
        push    cx
        push    di
        mov     es,[rd_psp]
        call    jft_ptr
        mov     bx,[rd_ophnd]
        mov     al,[rd_opidx]
        mov     es:[bx+di],al
        pop     di
        pop     cx
        pop     es
        pop     ax
        pop     di
        add     sp,2                    ; not SI: it is the answer now
        clc
        ret
sfd_bad:
        pop     ax
        pop     di
        pop     si
        stc
        ret

;--- sub_create - ES:SI -> name, [rd_crattr] = attributes ------------
;--- A DEVICE'S NAME IS OPENED, as MS-DOS's create does: until 2026-11-26
;--- 3Ch or 5Bh on NUL from Windows made a disk file called NUL.
sub_create:
        call    dev_name
        jnc     sc2_dev
        push    cx
        push    dx
        push    di
        push    si
        push    es
        call    so_room                 ; no free entry: 4, and nothing
        jc      sc2_out                 ; made or emptied (RMXOPEN.INC)
        cmp     byte ptr es:[si],0      ; "" names nothing: 2, as DOS says
        je      sc2_nofile
        call    net_canon               ; "C:\DIR\": 3 (its rn_trail)
        jc      sc2_bad
        jnz     sc2_net
        call    rd_lastwild             ; "C:\NOSUCH\*.*": 2, not 3 (RMDEV3)
        jc      sc2_nofile
        call    rd_path
        jc      sc2_bad
        call    so_name                 ; the root 5, a wildcard 2
        jc      sc2_out
        mov     [rd_opvol],si
        mov     dword ptr [rd_crdir],ebx

        ; Is it already there?  Then this is a truncate, unless the
        ; caller asked for 5Bh, in which case it is a refusal - and a
        ; directory is 5 either way, as DOS answers (it was 80).
        call    dir_findfcb
        jc      sc2_new
        mov     bx,[rd_deoff]
        test    byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_DIR
        jnz     sc2_ro
        cmp     byte ptr [rd_crnew],0
        jne     sc2_exists
        test    byte ptr [rd_dirbuf + bx + DE_ATTR],ATTR_READONLY
        jnz     sc2_ro                  ; nor is one truncated (mknode.asm)
        mov     ax,[rd_crmode]          ; 2, or 6Ch's BL (RMSHARE.INC);
        mov     [rd_opmode],ax          ; and the file's other opens may
        call    rs_open                 ; refuse it
        jc      sc2_out
        call    sub_fromdir
        jc      sc2_nohandles
        mov     dword ptr [si+SFT_POS],0
        call    file_trunc
        call    sft_touch               ; truncated is written
        call    file_commit             ; ...now, as MS-DOS writes it: a disk
                                        ; that refuses it refuses the create
                                        ; (i21_cfail; KERN4.TXT, K4 W)
        ; AND THEN IT IS A CLEAN FILE AGAIN: 6.22 dates the file at the
        ; create, shows 0042h for it, and its close writes nothing if
        ; nothing more was written (measured, SFT36.TXT T1: 3Ch over a
        ; file, closed 3 s later, keeps the create's time).  This dated it
        ; again at the close.
        and     byte ptr [si+SFT_FLAGS],NOT (SFF_WRITTEN OR SFF_DATENOW) AND 0FFh
        or      byte ptr [si+SFT_DEVINFO],NF_CLEAN
        jmp     sc2_local

sc2_new:
        mov     si,[rd_opvol]
        mov     eax,dword ptr [rd_crdir]
        call    dir_alloc
        jc      sc2_full

        ; Fill the new entry in: the name, the attribute, the time, and
        ; nothing else - which is rn_fill's entry (RMNAME.INC), the one
        ; MKDIR makes.  EDX is kept whole round it: the caller's frame
        ; holds only DX, and this code never touched the high half.
        mov     bx,[rd_deoff]
        mov     si,OFFSET rd_fcb
        mov     al,[rd_crattr]
        and     al,NOT (ATTR_DIR OR ATTR_VOLUME)
        or      al,ATTR_ARCHIVE
        push    edx
        xor     edx,edx                 ; no cluster yet
        call    rn_fill
        pop     edx
        call    dir_commit
        call    rd_flush

        mov     ax,[rd_crmode]
        mov     [rd_opmode],ax
        mov     si,[rd_opvol]
        call    sub_fromdir
        jc      sc2_nohandles
        or      byte ptr [si+SFT_FLAGS],SFF_WRITTEN
sc2_local:
        call    rd_noshare              ; this DOS's disk (RMDEV3.INC)
sc2_ok:
        mov     bx,[rd_ophnd]
        pop     es
        pop     si
        pop     di
        pop     dx
        pop     cx
        clc
        ret
sc2_dev:
        mov     ax,2                    ; read and write, as 3Ch opens
        jmp     sub_open
sc2_exists:
        mov     ax,ERR_EXISTS
        jmp     short sc2_out
sc2_ro:
        mov     ax,ERR_ACCESS
        jmp     short sc2_out
sc2_full:                               ; no room in the directory: 82,
        mov     ax,ERR_CANTMAKE         ; which i21_failmk answers 5 (R11)
        jmp     short sc2_out
sc2_nohandles:
        mov     ax,ERR_NOHANDLES
        jmp     short sc2_out
sc2_bad:
        mov     ax,ERR_NOPATH
sc2_out:
        pop     es
        pop     si
        pop     di
        pop     dx
        pop     cx
        stc
        ret

        ; A REDIRECTOR'S DRIVE: DOS_Create's 1117h, pushed the attribute
        ; in AL - a volume label alone, or the file bits, and archive
        ; either way - and in AH whether an existing file is refused (5Bh)
        ; rather than truncated.  The entry's mode is rd_crmode: read and
        ; write, compatibility, as DOS gives 3Ch's create, or 6Ch's BL,
        ; which DOS4SRC dos\create.asm (Set_EXT_mode) ORs into the entry
        ; and Windows for Workgroups' redirector sends the server as it is
        ; (BL6C, measured 2026-12-24).  Until then every create here was
        ; read and write, compatibility: BL 00h made a handle that wrote,
        ; and BL 42h one that refused a second open's deny none.  The
        ; search attribute is $Creat's, and no wildcards.
sc2_net:
        call    net_nometa
        jc      sc2_nofile
        mov     al,ATTR_HIDDEN OR ATTR_SYSTEM
        call    net_sattr
        mov     al,[rd_crattr]
        test    al,ATTR_VOLUME
        jz      sc2_nvol
        mov     al,ATTR_VOLUME
sc2_nvol:
        and     al,ATTR_READONLY OR ATTR_HIDDEN OR ATTR_SYSTEM OR ATTR_VOLUME
        or      al,ATTR_ARCHIVE
        mov     ah,[rd_crnew]
        mov     word ptr [net_parm],ax
        mov     ax,[rd_crmode]          ; 2, or 6Ch's BL
        mov     [rd_opmode],ax
        mov     ax,1117h
        call    net_open                ; -> BX = the handle
        jc      sc2_out
        jmp     sc2_ok
sc2_nofile:
        mov     ax,ERR_NOFILE
        jmp     short sc2_out

;--- rd_stamp - now, in directory-entry form -> AX = time, DX = date.
;--- Every other register is preserved.  Out of rd_date and rd_time, as
;--- 2Ah and 2Ch read the chip (RMINFO.INC), since 2026-12-21; with no
;--- clock, 00:00:00 on 1-Jan-1980, as before.
;
; UNTIL v0.60 IT PRESERVED ONLY CX, and both of the others it lost
; mattered.  The century was multiplied with a sixteen-bit MUL, which
; writes DX - where INT 1Ah had just put the month and the day - so
; every date came out as month 0, day 0.  And BX came back holding the
; year, while its one caller, sub_create, had the new directory entry's
; offset in BX and went on to write the time and date through it: into
; rd_dirbuf + 26 + 16h, and ten zeroes into rd_dirbuf + 26 + 0Ch.  That
; is the middle of the SECOND entry in the sector.  A file RMDOS
; created cut that entry's name to six characters and wiped its
; attribute - AUTOEXEC.BAT, in the run that found it.
rd_stamp:
        push    bx
        push    cx
        call    rd_date                 ; CX year, DH month, DL day; AX BX
        sub     cx,1980                 ; lost (1-Jan-1980 with no chip)
        shl     cx,9
        movzx   bx,dh
        shl     bx,5
        or      bl,dl
        or      bx,cx                   ; BX = the date
        call    rd_time                 ; CH hour, CL minute, DH second;
        jnc     rst_time                ; CF and all 0 with no clock
        mov     bx,(1 SHL 5) OR 1       ; ...and then 1-Jan-1980
rst_time:
        movzx   ax,ch
        shl     ax,6
        or      al,cl
        shl     ax,5
        shr     dh,1
        or      al,dh                   ; AX = the time
        mov     dx,bx                   ; DX = the date
        pop     cx
        pop     bx
        ret

;--- sub_read / sub_write / sub_seek / sub_close ---------------------
; BX = handle, ECX = bytes, ES:DX = buffer.  For EXEC's use.
sub_read:
        push    si
        push    di
        mov     di,dx                   ; BEFORE sft_get, not after: the
        call    sft_get                 ; argument is taken out of the
        jc      sr_bad                  ; register while it is still ours
        call    sft_isnet
        je      sr_net                  ; a program on a redirector's drive
IFDEF RMDOS_EDBG
        push    eax
        mov     eax,dword ptr [si+SFT_SIZE]
        mov     dword ptr [ed_sz],eax
        mov     eax,dword ptr [si+SFT_POS]
        mov     dword ptr [ed_pos],eax
        pop     eax
ENDIF
        mov     byte ptr [rd_iowr],0
        call    file_io
        pop     di
        pop     si
        ret                             ; file_io's carry, NOT a clc: this
                                        ; said "success" over every error it
                                        ; was ever handed, and a loader that
                                        ; is told a broken read worked will
                                        ; run whatever is in the buffer
sr_bad:
        pop     di
        pop     si
        stc
        ret
sr_net:
        call    net_readall             ; -> ECX, CF; ES:DI the buffer
        pop     di
        pop     si
        ret

sub_seek:
        push    si
        call    sft_get
        jc      ss_bad
        mov     dword ptr [si+SFT_POS],eax
        pop     si
        clc
        ret
ss_bad:
        pop     si
        stc
        ret

sub_close:
        push    es
        push    cx
        push    di
        call    sft_release
        pushf                           ; its CF (fb_close)
        mov     es,[rd_psp]
        call    jft_ptr
        cmp     bx,cx
        jae     sc3_done
        mov     byte ptr es:[bx+di],0FFh
sc3_done:
        popf
        pop     di
        pop     cx
        pop     es
        ret

;=====================================================================
; The devices
;=====================================================================
; dev_read and dev_write: SI = the SFT, ES:DI = the buffer, ECX = the
; count -> ECX = what moved.  CF and AX = an error only from a driver
; CONFIG.SYS loaded (RMDEV.INC); the devices of this DOS's own do not
; fail.
dev_read:
        cmp     byte ptr [si+SFT_DRIVE],DEV_DRV
        jne     dr_own
        jmp     drv_read
dr_own:
        push    di
        push    es
        mov     al,[si+SFT_DRIVE]
        cmp     al,DEV_CLOCK
        je      dr_clock                ; RMDEV3.INC
        cmp     al,DEV_CON
        jne     dr_none
        or      ecx,ecx
        jz      dr_done
        ; COOKED, 0Ah's line, echoed and edited, given out as it is asked
        ; for (rd_conln, RMCON.INC).  RAW, the count's bytes as typed, a
        ; CR or a ^C among them, nothing echoed: MS-DOS 6.22's
        ; (CON55.TXT).  Until 2026-12-21 both read a key at a time up to
        ; a CR, and put an LF after it if there was room.
        test    byte ptr [si+SFT_DEVINFO],DIF_RAW
        jnz     dr_raw
        call    rd_conln
        jmp     short dr_fin
dr_raw:
        mov     dx,cx
dr_rawlp:
        call    con_in
        stosb
        loop    dr_rawlp
        mov     cx,dx
dr_fin:
        movzx   ecx,cx
dr_done:
        pop     es
        pop     di
        clc
        ret
dr_none:
        xor     ecx,ecx
        pop     es
        pop     di
        clc
        ret

dev_write:
        cmp     byte ptr [si+SFT_DRIVE],DEV_DRV
        jne     dw_own
        jmp     drv_write
dw_own:
        push    si
        push    ds
        mov     al,[si+SFT_DRIVE]
        cmp     al,DEV_NUL
        je      dw_sink
        cmp     al,DEV_CLOCK            ; CLOCK$ is set by 40h alone
        je      dw_sink                 ; (f40_clock)
        cmp     al,DEV_CON
        jne     dw_prn                  ; PRN and AUX: RMDEV3.INC
        or      ecx,ecx
        jz      dw_done
        push    bx
        mov     bx,OFFSET con_raw       ; raw, or without the console's
        test    byte ptr [si+SFT_DEVINFO],DIF_RAW
        jnz     dw_cooked               ; output (4401h's, dev_wbits): as
        test    byte ptr [si+SFT_DEVINFO],DIF_COUT
        jz      dw_cooked               ; it is (RMCON.INC)
        mov     bx,OFFSET con_out       ; cooked: a TAB as spaces
dw_cooked:
        push    ecx
        mov     si,di
        push    es
        pop     ds
dw_loop:
        lodsb
        mov     dl,al
        push    ecx
        push    si
        push    ds
        push    cs
        pop     ds
        call    bx
        pop     ds
        pop     si
        pop     ecx
        dec     ecx
        jnz     dw_loop
        pop     ecx
        pop     bx
dw_done:
        pop     ds
        pop     si
        clc
        ret
dw_sink:
        pop     ds
        pop     si
        clc
        ret

;=====================================================================
; Data
;=====================================================================
rd_iowr     db  0
rd_iogrew   db  0                       ; file_io added a cluster (fio_full)
rd_iolba    dd  0
rd_iooff    dd  0
rd_iolen    dd  0
rd_iodone   dd  0

rd_opmode   dw  0
rd_opvol    dw  0
rd_ophnd    dw  0
rd_opidx    db  0
rd_crattr   db  0
rd_crnew    db  0
rd_crdir    dd  0
rd_tmp      dw  0

rd_ffvol    dw  0
rd_ffdrv    db  0                       ; the drive the search is on
rd_ffdir    dd  0
rd_ffname   db  11 dup(0)
rd_ffattr   db  0
rd_ffsec    dd  0
rd_ffclus   dd  0
rd_ffleft   dd  0
rd_ffroot   db  0
rd_ffent    dw  0
