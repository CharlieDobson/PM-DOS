;=====================================================================
; RMINFO.INC - the calls that only answer, and the structures they
;              answer with
;
; Nothing here touches a disk.  What it does do is publish the shapes
; a DOS is expected to have: the swappable data area, the list of
; lists, the country block.  Windows reads all three within a second
; of starting, and a DOS that has them wrong is a DOS Windows declines
; to run on rather than one it runs on badly.
;=====================================================================

        INCLUDE RMSDA.INC               ; the SDA's offsets, shared with RMCD

;--- error codes past RMDOS.INC's few, for 59h's table and rd_netout's
;--- (ERR_CURDIR and ERR_NOTSAME are RMNAME.INC's)
ERR_BADACCESS   EQU 12                  ; invalid access code
ERR_BADDATA     EQU 13                  ; invalid data
ERR_NOMORE      EQU 18                  ; no more files
ERR_WRPROT      EQU 19                  ; write protect: INT 24h's code 0,
                                        ; and every INT 24h code plus 19 is
                                        ; 59h's while the question is asked
                                        ; (rcr_note, RMDEV3.INC)
ERR_NOTRDY      EQU 21                  ; not ready: a redirector's listing
                                        ; that broke off (RMNET2.INC)
ERR_BADFUNC     EQU 22                  ; bad command: a generic IOCTL
                                        ; function the device has not got
ERR_NOTDOS      EQU 26                  ; not a DOS disk
ERR_NETBUSY     EQU 54                  ; network busy: a server that is gone

;--- the list of lists, in the shape a real-mode program walks -------
LL_MCBSEG       EQU 00h                 ; dw, and it is at [ES:BX-2]
LL_PTR          EQU 02h                 ; where ES:BX points
LL_DPB          EQU 02h                 ; dd
LL_SFT          EQU 06h                 ; dd
LL_CLOCK        EQU 0Ah                 ; dd
LL_CON          EQU 0Eh                 ; dd
LL_MAXSEC       EQU 12h                 ; dw
LL_BUFFERS      EQU 14h                 ; dd
LL_CDS          EQU 18h                 ; dd
LL_FCB          EQU 1Ch                 ; dd
LL_PROTFCB      EQU 20h                 ; dw
LL_NBLOCK       EQU 22h                 ; db
LL_LASTDRV      EQU 23h                 ; db
LL_NUL          EQU 24h                 ; the NUL header, and the chain head
LL_SIZE         EQU 24h + 18 + 1

;--- rd_sysinit AND rd_cdletter ARE NOT HERE ANY MORE (2026-11-21).  They
;--- run once, from rd_entry, and are assembled in the stack slots, above
;--- rd_lowkeep: RMSTK.INC, which says why and what that forbids.  The
;--- equates above and rsi_devtab below are theirs still.

rd_cdinit   dd  0                       ; RMCD's cd_init, far

;=====================================================================
; rd_chain - NUL's next pointer, and with it every driver CONFIG.SYS
;            loaded.  ES = the block below 64K.  Registers preserved.
;
; THE KERNEL'S CHAIN BECOMES THIS DOS'S CHAIN.  A DEVICE= line on the
; kernel reads the driver into conventional memory, calls its INIT
; and links its header in behind NUL (DEVLOAD.INC), and all of that
; is still true after the handover: the driver is real-mode code at a
; real address, its header is a header, and its last link is the
; kernel's CON - which is RMDOS's CON now, at the same address
; (RMDOS.INC).  So NUL's next pointer is the kernel's, out of the copy
; rd_lowsave kept, and the drivers are this DOS's too.
;
; EXCEPT A DEVICE WHOSE ENTRY IS A HLT.  The kernel serves some
; devices of its own from 32-bit code (MSCD001, the CD-ROM driver
; MSCDEX would have talked to): their entries are a HLT the kernel's
; V86 monitor catches, and there is no monitor here to catch it.  They
; are taken out of the chain by linking around them, and a link made
; in somebody else's header is undone by rd_unchain on the way home.
;
; The walk stops at RMDOS's CON, at the end of a chain, or after
; RD_CHAINMAX headers, whichever comes first, and links what it has
; to CON: a chain that does not come back to CON is not one the kernel
; built, and a loop would hang every name lookup in the machine.
; RD_CHAINMAX and RD_UNLINKMAX are in RMDEV.INC, which drv_find shares
; the first with and which is included ahead of this file.
;=====================================================================
rd_chain:
        pusha
        push    ds
        push    fs
        mov     word ptr [rd_unlinkn],0
        mov     word ptr [rd_ndrv],0
        mov     ax,es
        mov     fs,ax                           ; FS:BX = the link to write,
        mov     bx,RL_NULDEV                    ; NUL's to start with
        mov     si,word ptr [rd_lowkeep + RD_KEEPNUL]     ; (rd_lowsave)
        mov     dx,word ptr [rd_lowkeep + RD_KEEPNUL + 2]
        mov     cx,RD_CHAINMAX
rch_one:
        cmp     si,0FFFFh
        je      rch_con                         ; the chain ended early
        cmp     si,RL_DEVS
        jne     rch_driver
        cmp     dx,[rd_lowseg]
        je      rch_con                         ; home: the kernel's CON
rch_driver:
        push    ds
        mov     ds,dx
        mov     di,word ptr [si+6]              ; its strategy entry
        cmp     byte ptr [di],0F4h              ; a HLT?
        mov     ax,word ptr [si]                ; and where it goes next
        mov     di,word ptr [si+2]
        pop     ds
        je      rch_skip
        ; a driver: linked from FS:BX, and its own link is the next
        ; one to write
        mov     word ptr fs:[bx],si
        mov     word ptr fs:[bx+2],dx
        inc     word ptr [rd_ndrv]
        mov     bx,si
        mov     fs,dx
        mov     si,ax
        mov     dx,di
        loop    rch_one
        jmp     short rch_con
rch_skip:
        ; LEFT OUT: FS:BX keeps pointing at the link before it.  If that
        ; link is in a driver's header rather than in this block, what
        ; it held is noted so that rd_unchain can put it back.
        call    rch_note
        mov     si,ax
        mov     dx,di
        loop    rch_one
rch_con:
        call    rch_note
        mov     word ptr fs:[bx],RL_DEVS
        mov     ax,[rd_lowseg]
        mov     word ptr fs:[bx+2],ax
        pop     fs
        pop     ds
        popa
        ret

;--- rch_note - FS:BX is a link about to be written.  If it is outside
;--- the block below 64K, keep its address and what it holds now.
rch_note:
        push    ax
        push    si
        mov     ax,fs
        cmp     ax,[rd_lowseg]
        je      rcn_out                         ; the kernel puts that back
        mov     si,[rd_unlinkn]
        cmp     si,RD_UNLINKMAX
        jae     rcn_out
        imul    si,si,8
        add     si,OFFSET rd_unlinks
        ; already noted?  The end link is written after the last skip
        ; and may be the same field.
        push    di
        mov     di,OFFSET rd_unlinks
rcn_seen:
        cmp     di,si
        jae     rcn_new
        cmp     word ptr [di],bx
        jne     rcn_next
        cmp     word ptr [di+2],ax
        je      rcn_had
rcn_next:
        add     di,8
        jmp     short rcn_seen
rcn_had:
        pop     di
        jmp     short rcn_out
rcn_new:
        pop     di
        mov     word ptr [si],bx
        mov     word ptr [si+2],ax
        mov     ax,word ptr fs:[bx]
        mov     word ptr [si+4],ax
        mov     ax,word ptr fs:[bx+2]
        mov     word ptr [si+6],ax
        inc     word ptr [rd_unlinkn]
rcn_out:
        pop     si
        pop     ax
        ret

;=====================================================================
; rd_unchain - put back every link rd_chain wrote in a driver's own
;              header.  Called on the way home, before rd_lowrest puts
;              the block itself back.
;=====================================================================
rd_unchain:
        pusha
        push    es
        mov     cx,[rd_unlinkn]
        mov     si,OFFSET rd_unlinks
ruc_one:
        jcxz    ruc_out
        les     di,dword ptr [si]
        mov     ax,word ptr [si+4]
        mov     word ptr es:[di],ax
        mov     ax,word ptr [si+6]
        mov     word ptr es:[di+2],ax
        add     si,8
        dec     cx
        jmp     short ruc_one
ruc_out:
        mov     word ptr [rd_unlinkn],0
        pop     es
        popa
        ret

rd_ndrv     dw  0                       ; drivers in the chain, for the trace
rd_unlinkn  dw  0
rd_unlinks  dw  RD_UNLINKMAX * 4 dup (0)        ; far link, then what it held

rsi_devtab:
        dw  8013h                       ; CON: character, stdin, stdout, and
        db  'CON     '                  ; INT 29h is served here (i29)
        dw  8000h
        db  'AUX     '
        dw  0A0C0h                      ; PRN: character, output until busy,
        db  'PRN     '                  ; and the generic IOCTL and its query
                                        ; (440Ch, 4410h: RMIOCTL.INC): 6.22's
                                        ; PRN header, which its 4400h shows
                                        ; (A0C0h, measured: LDR18.TXT 13,
                                        ; SFT36.TXT T2).  The kernel's
                                        ; DEV_ATTR_PRN says the same since
                                        ; 2026-12-21 (AFTER-REVIEW item 49
                                        ; D1); it said 80C0h before

;=====================================================================
; 2Ah - the date -> CX = year, DH = month, DL = day, AL = weekday
; 2Ch - the time -> CH:CL = hours:minutes, DH:DL = seconds:hundredths
;
; Both out of the CMOS through the BIOS (rd_date, rd_time), because
; the chip is the only clock here: a clock driver of this DOS's own
; would mean keeping a tick count that nothing increments.  2Bh and 2Dh
; below write the same chip, and so does CLOCK$, whose reads and writes
; (RMDEV3.INC, since 2026-12-21) go through rd_clkrec and rd_clkput.
;=====================================================================
fn2A:
        call    rd_date                 ; CX DH DL
        mov     [bp+F_CX],cx
        mov     [bp+F_DX],dx
        mov     al,2                    ; 1980-01-01 was a Tuesday
        jc      f2A_al
        call    rd_weekday              ; CX year, DH month, DL day -> AL
f2A_al:
        jmp     i21_okal

;--- rd_date - the date out of the chip: CX = year, DH = month, DL =
;--- day, binary.  CF and 1980-01-01 when the BIOS has no clock.  AX and
;--- BX are lost.  2Ah's, rd_stamp's, and CLOCK$'s (rd_clkrec).
rd_date:
        mov     ah,04h
        int     1Ah                     ; CH=century CL=year DH=month DL=day
        jc      rda_none
        mov     al,ch
        call    bcd2bin
        mov     bl,al
        mov     al,cl
        call    bcd2bin
        mov     bh,al
        movzx   ax,bl
        ; THE MONTH AND THE DAY ARE IN DX, AND MUL WRITES DX.  Until
        ; 2026-10-05 the year was made with "mul cx", which left DX as
        ; the high word of the product - zero - and every program under
        ; Windows was told the date was 2026-00-00.  Monopoly Deluxe's C
        ; runtime turned that into a day of the year of -1 and searched
        ; its months table for a month that holds it, for ever; that
        ; was "WinExec never returns" in the enhanced-mode sweep.  The
        ; kernel's own 2Ah never had this; this file's did.
        imul    ax,ax,100               ; no DX
        movzx   cx,bh
        add     cx,ax                   ; CX = year
        mov     al,dh
        call    bcd2bin
        mov     dh,al                   ; DH = month, binary
        mov     al,dl
        call    bcd2bin
        mov     dl,al                   ; DL = day, binary
        clc
        ret
rda_none:
        mov     cx,1980
        mov     dx,0101h
        stc
        ret

;--- rd_weekday - CX = year, DH = month (1-12), DL = day -> AL = the day
;--- of the week, 0 Sunday, as 2Ah answers it.  Sakamoto's method: the
;--- year is stepped back one for January and February, and the month
;--- gets its offset from a twelve-byte table.  Only AL comes back
;--- changed.
rd_weekday:
        push    bx
        push    cx
        push    dx
        cmp     dh,3
        jae     rwd_year
        dec     cx                      ; January and February belong to
rwd_year:                               ; the year before, for this
        movzx   bx,dh
        dec     bx
        and     bx,0Fh                  ; a month out of range reads a
        cmp     bx,12                   ; harmless 0
        jb      rwd_mon
        xor     bx,bx
rwd_mon:
        mov     bl,[rwd_tab + bx]
        movzx   ax,dl                   ; day
        add     ax,bx                   ; + month offset
        add     ax,cx                   ; + y
        mov     bx,cx
        shr     bx,2
        add     ax,bx                   ; + y/4
        push    ax
        mov     ax,cx
        xor     dx,dx
        mov     bx,100
        div     bx                      ; AX = y/100
        mov     bx,ax
        pop     ax
        sub     ax,bx                   ; - y/100
        shr     bx,2
        add     ax,bx                   ; + y/400
        xor     dx,dx
        mov     bx,7
        div     bx                      ; DX = the remainder
        mov     al,dl
        pop     dx
        pop     cx
        pop     bx
        ret
rwd_tab     db  0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4
rd_mlen     db  31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31

fn2C:
        call    rd_time
        mov     [bp+F_CX],cx
        mov     [bp+F_DX],dx
        jmp     i21_ok

;--- rd_time - the time out of the chip: CH = hour, CL = minute, DH =
;--- second, binary, and DL = 0 hundredths, which the chip does not
;--- keep; CF and all four 0 when the BIOS has no clock.  AX is lost.
;--- 2Ch's, rd_stamp's, and CLOCK$'s (rd_clkrec).
rd_time:
        mov     ah,02h
        int     1Ah                     ; CH=hours CL=minutes DH=seconds
        jc      rti_none
        mov     al,ch
        call    bcd2bin
        mov     ch,al
        mov     al,cl
        call    bcd2bin
        mov     cl,al
        mov     al,dh
        call    bcd2bin
        mov     dh,al
        mov     dl,0
        clc
        ret
rti_none:
        xor     cx,cx
        xor     dx,dx
        stc
        ret

;--- rd_hund - EAX = the time of day in hundredths of a second, as
;--- MS-DOS's clock gives it: the BIOS's tick count, a tick 108000/19663
;--- of a hundredth.  A count past a day's (1800B0h) - one some program
;--- wrote - is midnight, so the DIV cannot overflow.  5Ah's names (RMNAME
;--- .INC).  Every other register is kept.
RD_DAYTICKS EQU     1573040
rd_hund:
        push    ecx
        push    edx
        call    rd_ticks                ; (RMDISK.INC)
        cmp     eax,RD_DAYTICKS
        jb      rh_inday
        xor     eax,eax
rh_inday:
        mov     edx,108000
        mul     edx
        mov     ecx,19663
        div     ecx
        pop     edx
        pop     ecx
        ret

;--- f5a_pack - EAX = hundredths since midnight -> EAX = that time packed
;--- as 2Ch gives it: hours, minutes, seconds, hundredths, a byte each
;--- from the top - which 5Ah writes a nibble at a time as A to P, as
;--- MS-DOS's $CreateTempFile does.  Every other register is kept.
f5a_pack:
        push    ebx
        push    ecx
        push    edx
        xor     edx,edx
        mov     ecx,100
        div     ecx                     ; EAX = seconds, EDX = hundredths
        mov     ebx,edx
        xor     edx,edx
        mov     ecx,60
        div     ecx                     ; EAX = minutes, EDX = seconds
        mov     bh,dl                   ; BX = seconds:hundredths
        xor     edx,edx
        div     ecx                     ; EAX = hours, EDX = minutes
        shl     eax,8
        mov     al,dl                   ; AX = hours:minutes
        shl     eax,16
        mov     ax,bx
        pop     edx
        pop     ecx
        pop     ebx
        ret

;--- 2Bh set date (CX year, DH month, DL day), 2Dh set time (CH hour,
;--- CL minute, DH second) -> AL = 0 set, FFh refused.  Into the CMOS
;--- through the BIOS, as the kernel's own 2Bh and 2Dh do, so 2Ah and
;--- 2Ch above answer with the new values at once and the kernel reads
;--- the chip again when it comes back.  Until 0.72 both were refused:
;--- they were written for a stay here of minutes, but Windows runs on
;--- this DOS for hours, and Control Panel and time programs set the
;--- clock through it.  The ranges are the kernel's: a day the month has,
;--- February 29 every fourth year (2000 among them, and no other
;--- hundredth comes before 2099), as MS-DOS 6.22 refuses the rest
;--- (measured, 2026-12-13).  As the kernel's again: the chip is read
;--- before it is written, and a date is written twice (INT21.INC, fn2B
;--- and rtc_fresh, say why: QEMU's chip).
fn2B:
        mov     cx,[bp+F_CX]
        mov     dx,[bp+F_DX]
        call    rd_setdate
f2T_said:
        jc      f2T_bad
        jmp     i21_ok0
f2T_bad:
        jmp     i21_okff
fn2D:
        mov     cx,[bp+F_CX]
        mov     dx,[bp+F_DX]
        call    rd_settime
        jmp     short f2T_said
        ; (rd_setdate, rd_settime and the rest of the clock's setting
        ; are behind the stack slots, for the room: RMDEV3.INC)

;--- bin2bcd - AL (0-99) -> AL in BCD.  AH is destroyed.
bin2bcd:
        aam                             ; AH = tens, AL = units
        shl     ah,4
        or      al,ah
        ret

bcd2bin:
        push    cx
        mov     ah,al
        and     al,0Fh
        shr     ah,4
        mov     cl,10
        push    ax
        mov     al,ah
        mul     cl
        pop     cx
        and     cx,0Fh
        add     al,cl
        pop     cx
        ret


;=====================================================================
; 2Eh - set the verify flag.  AL = 0 off, 1 on.
;
; Remembered and reported and NOT acted on, which is what it amounts
; to here: verifying a write means reading the sector back, and every
; write in this DOS already goes through one BIOS call per sector on a
; path that runs for minutes.  A program that turns it on and reads it
; back through 54h gets a consistent answer.
;=====================================================================
fn2E:
        mov     al,byte ptr [bp+F_AX]
        mov     [rd_verify],al
        jmp     i21_ok
;=====================================================================
; 25h - set the vector in AL to DS:DX
; 35h - and read it back into ES:BX
;=====================================================================
fn25:
        push    es
        movzx   di,byte ptr [bp+F_AX]
        shl     di,2
        xor     ax,ax
        mov     es,ax
        mov     ax,[bp+F_DX]
        cli
        mov     es:[di],ax
        mov     ax,[bp+F_DS]
        mov     es:[di+2],ax
        sti
        pop     es
        jmp     i21_ok

fn35:
        push    es
        movzx   di,byte ptr [bp+F_AX]
        shl     di,2
        xor     ax,ax
        mov     es,ax
        mov     ax,es:[di]
        mov     [bp+F_BX],ax
        mov     ax,es:[di+2]
        mov     [bp+F_ES],ax
        pop     es
        jmp     i21_ok

;=====================================================================
; 30h - the version a DOS program is told: what its PSP says at 40h,
;       which EXEC stamped from SETVER's table (sv_ver, RMMEM.INC) or
;       PM-DOS did before the handover - 6.22 for a program the table
;       does not name.  Zero there is a PSP nobody stamped, and gets
;       6.22 too (COMPAT_*, PMDOS.INC has the why); 3306h says what
;       PM-DOS really is.  BH is the OEM; FFh is "not one of the ones
;       with a name", which is the truthful answer.
;=====================================================================
fn30:
        mov     al,byte ptr [bp+F_AX]
        mov     dx,COMPAT_MINOR * 256 + COMPAT_MAJOR
        mov     cx,[rd_psp]
        jcxz    f30_ver
        push    es
        mov     es,cx
        mov     cx,es:[40h]
        pop     es
        jcxz    f30_ver
        mov     dx,cx
f30_ver:
        mov     word ptr [bp+F_AX],dx
        mov     word ptr [bp+F_BX],0FF00h
        cmp     al,1
        jne     f30_oem
        ; AL=1 asks for the version FLAG in BH rather than the OEM:
        ; 08h for a DOS in ROM, 10h for one in the HMA, and this one is
        ; neither.  DOSMGR asks, and read the OEM byte as "in ROM".
        mov     word ptr [bp+F_BX],0
f30_oem:
        mov     word ptr [bp+F_CX],0
        jmp     i21_ok

;=====================================================================
; 33h - the odds and ends DOS filed under one number
;=====================================================================
fn33:
        mov     al,byte ptr [bp+F_AX]
        or      al,al
        jz      f33_get
        cmp     al,1
        je      f33_set
        cmp     al,2
        je      f33_xchg
        cmp     al,5
        je      f33_boot
        cmp     al,6
        je      f33_true
        ; 3 AND 4 DO NOTHING, AND 7 AND UP ANSWER AL FFh, as MS-DOS
        ; 6.22's: AH, DX and the caller's carry as they came (measured,
        ; KC61.TXT R8 and RM66.TXT R2.4; DOS4SRC dos\disp.asm, CPSWchk
        ; and BadVal).  All were AX 1 with the carry until 2026-12-23.
        cmp     al,4
        jbe     f33_ok
        jmp     i21_okff
f33_get:
        mov     al,[rd_brkchk]
        mov     byte ptr [bp+F_DX],al
f33_ok:
        jmp     i21_ok
f33_set:
        mov     al,byte ptr [bp+F_DX]
        and     al,1                    ; on or off, as the kernel keeps it
        mov     [rd_brkchk],al
        jmp     i21_ok
f33_xchg:                               ; set, and say what it was
        mov     al,byte ptr [bp+F_DX]
        and     al,1
        xchg    al,[rd_brkchk]
        mov     byte ptr [bp+F_DX],al
        jmp     i21_ok
f33_boot:
        mov     al,[h_bootdrv]
        inc     al                      ; 33h/05h counts A as one
        mov     byte ptr [bp+F_DX],al
        jmp     i21_ok
f33_true:
        mov     word ptr [bp+F_BX],DOSVER_MINOR * 256 + DOSVER_MAJOR
        mov     word ptr [bp+F_DX],0
        jmp     i21_ok

;=====================================================================
; 34h - the address of the InDOS flag.
;
; And it is the SECOND BYTE OF THE SWAPPABLE DATA AREA, exactly as it
; is in the kernel this is standing in for, so a TSR that finds the
; critical-error flag by subtracting one gets the right byte.
;=====================================================================
fn34:
        mov     ax,[rd_lowseg]
        mov     [bp+F_ES],ax
        mov     word ptr [bp+F_BX],RL_SDA + SD_INDOS
        jmp     i21_ok

;=====================================================================
; 37h - the switch character.  A slash, and it cannot be set.
;=====================================================================
fn37:
        mov     al,byte ptr [bp+F_AX]
        or      al,al
        jnz     f37_other
        mov     byte ptr [bp+F_DX],'/'
        jmp     i21_ok0
f37_other:
        cmp     al,1
        je      f37_ok
        jmp     i21_unsup
f37_ok:
        jmp     i21_ok0

;=====================================================================
; 38h - country information.  One country: the one the kernel was
;       using when it parked, which COUNTRY= chose (RMH_CTRY).  Another
;       is refused - there is no COUNTRY.SYS read down here.
;       A GET WRITES BYTES 00h-17h AND NO MORE, and gives the code in
;       AX as well as BX, as MS-DOS 6.22 does in a box (measured,
;       KC61.TXT S5; DOS4SRC dos\getset.asm, $INTERNATIONAL: "Return
;       country code in AX too") and the kernel's fn38 (CTRY_OUT).  It
;       wrote all 34 bytes of the block and left AX until 2026-12-23.
;=====================================================================
F38_OUT         EQU     18h             ; the bytes a get writes
fn38:
        mov     al,byte ptr [bp+F_AX]   ; 0 the country in use, FFh the one
        xor     ah,ah                   ; in BX, anything else a code
        cmp     al,0FFh
        jne     f38_which
        mov     ax,[bp+F_BX]
f38_which:
        cmp     ax,[h_ctrycode]
        je      f38_ours                ; the one there is: a get or a set
        or      ax,ax
        jnz     f38_none
        cmp     word ptr [bp+F_DX],0FFFFh
        jne     f38_ours                ; 0: a get of the one in use...
f38_none:
        ; ...BUT A SET OF 0 IS 1, AND SO IS ANOTHER COUNTRY, which has no
        ; data here: MS-DOS 6.22 without NLSFUNC answers both CF and AX
        ; 1 (measured, KC61.TXT S5; DOS4SRC dos\getset.asm,
        ; international_get).  A set of 0 was taken, and another country
        ; was 2, until 2026-12-23.
        jmp     i21_unsup
f38_ours:
        mov     [bp+F_AX],ax            ; a set answers AX = the code
        mov     ax,[bp+F_DX]
        cmp     ax,0FFFFh
        je      f38_set
        push    es
        mov     es,[bp+F_DS]
        mov     di,ax
        mov     si,OFFSET rd_country
        mov     cx,F38_OUT
        push    ds
        push    cs
        pop     ds
        cld
        rep     movsb
        pop     ds
        pop     es
        mov     ax,[h_ctrycode]
        mov     [bp+F_BX],ax            ; the country code
        mov     [bp+F_AX],ax            ; ...in AX too (a get of 0 had 0)
f38_set:
        ; A set: there is only one to set it to.  AX is the code and BX
        ; is left, as MS-DOS 6.22 answers a set of the country in use
        ; (measured, RM66.TXT R2.3 and R3.2); AX was left too until
        ; 2026-12-24.
        jmp     i21_ok

;=====================================================================
; 52h - the list of lists.  ES:BX, and the word BELOW it is the first
;       memory control block, which is the one field here that has
;       meant the same thing in every DOS since 2.0 and the one a
;       memory tool is really after.
;=====================================================================
fn52:
        mov     ax,[rd_lowseg]
        mov     [bp+F_ES],ax
        mov     word ptr [bp+F_BX],RL_LOL + LL_PTR
        jmp     i21_ok

;=====================================================================
; 54h - the verify flag
;=====================================================================
fn54:
        mov     al,[rd_verify]
        jmp     i21_okal

;--- 59h, the last error: RMDEV3.INC, behind the stack slots, with the
;--- rows for the critical errors' codes (2026-12-09).

;---------------------------------------------------------------------
; rd_netout - from i21_out, every call: if a redirector refused in this
;             call (net_call set rd_netcf) and the call failed, AX
;             becomes the call's own code and 59h keeps the redirector's
;             (rd_lasterr, as i21_fail left it).  BP = the frame.
;             Registers kept.
;
; MS-DOS ANSWERS EVERY CALL WITH ONE OF THAT CALL'S OWN CODES, the last
; of its list standing in for any other (DOS4SRC dos\ms_table.asm,
; I21_MAP_E_TAB; the kernel's err_narrow has the lists whole).  This DOS
; has no room for the lists: the codes a redirector gives that are in
; them - 1 to 18, and 80 for a file that is there - go to the caller as
; they come, and any other is the call's stand-in, rd_stand: 54, a
; server that is gone, is 5 to an open, 3 to 3Bh, 18 to a find.
;
; THIS DOS'S OWN SHARING REFUSES THE SAME WAY (rd_netcf 2, RMSHARE.INC):
; an open's 20h is 5, and 59h says 20h - rs_end puts it there first.
;---------------------------------------------------------------------
rd_netout:
        call    rs_end
        push    ax
        xor     al,al
        xchg    al,[rd_netcf]           ; taken, and cleared for the next
        or      al,al
        jz      rno_out
        test    byte ptr [bp+F_FL],FL_CF
        jz      rno_out
        push    si
        push    es
        mov     ax,[bp+F_AX]            ; the redirector's code
        cmp     ax,18
        jbe     rno_kept
        cmp     ax,ERR_EXISTS
        je      rno_kept
        les     si,dword ptr [bp+F_OWNOFF]
        mov     al,es:[si+F_AX+1]       ; the function, as it was asked
        mov     si,OFFSET rd_stand
rno_look:
        cmp     byte ptr [si],0
        je      rno_kept                ; a call with no list: as it came
        cmp     [si],al
        je      rno_put
        add     si,2
        jmp     short rno_look
rno_put:
        movzx   ax,byte ptr [si+1]
        mov     [bp+F_AX],ax
rno_kept:
        pop     es
        pop     si
rno_out:
        pop     ax
        ret

;--- the call, and its stand-in: the last of its list (4Bh: what an EXEC
;--- on a share whose server is gone answers, measured).  0 ends it.
rd_stand    db  39h, ERR_ACCESS,  3Ah, ERR_ACCESS,  3Bh, ERR_NOPATH
            db  3Ch, ERR_ACCESS,  3Dh, ERR_ACCESS,  3Eh, ERR_BADHANDLE
            db  3Fh, ERR_ACCESS,  40h, ERR_ACCESS,  41h, ERR_ACCESS
            db  43h, ERR_ACCESS,  4Bh, ERR_ACCESS,  4Eh, ERR_NOMORE
            db  4Fh, ERR_NOMORE,  56h, ERR_ACCESS,  5Ah, ERR_ACCESS
            db  5Bh, ERR_ACCESS,  6Ch, ERR_ACCESS,  0


;=====================================================================
; 5Dh - and the one subfunction of it that matters here.
;
;   AL=06h  the swappable data area -> DS:SI, CX its length, DX how
;           much of it must always be swapped
;
; The consumer this exists for is Windows' own DOSMGR, which asks for
; this within moments of starting so it can give every virtual machine
; its own copy of DOS's per-process state.  A DOS that cannot answer
; is a DOS Windows will not instance, and one DOS box's current
; directory becomes every DOS box's current directory.
;
; CX REACHES USER_ID, 20h, and DX stays 1Ah: MS-DOS 6.22 answers CX =
; 078Ch and DX = 001Ah (measured, LOC5.TXT), and DOSMGR swaps the CX
; bytes, so its USER_ID at 1Eh is each box's own (2, 3, as INT 2Fh
; 1683h says).  Past it is only what RMDOS fills in for a redirector
; before each call (RMNET.INC), so CX ends there.  It was 1Ah until
; 2026-12-20, and 1Ah-1Fh (the caller's AX, the process, the machine)
; were one for all boxes.
;=====================================================================
fn5D:
        mov     al,byte ptr [bp+F_AX]
        cmp     al,06h
        je      f5D_sda
        jmp     i21_unsup
f5D_sda:
        call    sda_sync
        mov     ax,[rd_lowseg]
        mov     [bp+F_DS],ax
        mov     word ptr [bp+F_SI],RL_SDA
        mov     word ptr [bp+F_CX],SD_SWAPLEN
        mov     word ptr [bp+F_DX],SD_LEN
        jmp     i21_ok

;=====================================================================
; 5Eh - the machine name.  AL=0: copy the sixteen bytes to DS:DX, CH =
; 1 once a name has been set (0 before: there is no name), CL = the
; NetBIOS name number.  AL=1: take the sixteen bytes at DS:DX and the
; number in CX.  MS-DOS keeps these itself ($UserOper, DOS4SRC
; dos/macro.asm: "MSDOS will only maintain this string and do no
; verifications"), and WfW's VNETSUP.386 SETS the name as the network
; starts - 5E01h, which this DOS refused with error 1 until 2026-10-09
; (the floppy boot on real hardware: Windows up to its start-up sound
; with the network, fine without it).  Fifteen bytes and a NUL, and CX
; back as 5E01h left it - CH nonzero for a name that is set is the
; setter's convention, not DOS's (UserGet, UserSet).  AL=2-5 are the
; redirected printer's set-up string and flags, which MS-DOS passes to
; the redirector as INT 2Fh 111Fh, and so does this (net_user).
;=====================================================================
fn5E:
        mov     al,byte ptr [bp+F_AX]
        or      al,al
        jz      f5E_get
        cmp     al,1
        je      f5E_set
        cmp     al,5
        ja      f5E_bad
        mov     ax,111Fh                ; 02h-05h: the redirector's
        jmp     net_user
f5E_bad:
        jmp     i21_unsup
f5E_get:
        push    ds
        push    es
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
        mov     si,OFFSET rd_myname
        mov     cx,15
        cld
        rep     movsb
        xor     al,al
        stosb
        pop     es
        pop     ds
        mov     cx,[rd_mynum]
        mov     [bp+F_CX],cx
f5E_okw0:
        jmp     i21_okw0                ; AX 0, as 6.22's 5E00h and 5E01h
                                        ; (KC61.TXT R8, RM66.TXT R2.4); it
                                        ; was kept until 2026-12-23
f5E_set:
        push    ds
        push    es
        push    ds
        pop     es
        mov     ds,[bp+F_DS]
        mov     si,[bp+F_DX]
        mov     di,OFFSET rd_myname
        mov     cx,15
        cld
        rep     movsb
        pop     es
        pop     ds
        mov     ax,[bp+F_CX]
        mov     [rd_mynum],ax
        mov     byte ptr [rd_difnam],1
        jmp     short f5E_okw0

rd_myname   db  15 dup(' '), 0          ; the machine name, as 5E01h set it
rd_mynum    dw  0                       ; its NetBIOS name number
rd_difnam   db  0                       ; 1 once 5E01h has been called

;=====================================================================
; 5Fh - the redirection list.  07h and 08h are DOS's own: DL = a drive
; (0 = A), whose current directory structure is marked in use or not
; - a drive with no parameter block behind it is refused, as DOS
; refuses one with no device pointer.  Everything else - the assign
; mode, the list, redirect, cancel - is the redirector's, and goes to
; it as INT 2Fh 111Eh with the caller's own registers, as MS-DOS's
; $AssignOper sends it (DOS4SRC dos/macro.asm).  A NET USE in a box is
; 5F03h.  It was refused here until 2026-10-09, whoever was listening.
;=====================================================================
fn5F:
        mov     al,byte ptr [bp+F_AX]
        cmp     al,07h
        je      f5F_inuse
        cmp     al,08h
        je      f5F_inuse
        mov     ax,111Eh
        jmp     net_user
f5F_inuse:
        mov     al,byte ptr [bp+F_DX]
        cmp     al,[rd_ncds]
        jae     f5F_bad
        push    es
        mov     es,[rd_lowseg]
        movzx   di,al
        imul    di,di,CDS_LEN
        add     di,RL_CDS
        mov     ax,word ptr es:[di+CDS_DPB]
        or      ax,ax
        jz      f5F_nodpb
        cmp     ax,0FFFFh
        je      f5F_nodpb
        cmp     byte ptr [bp+F_AX],07h
        jne     f5F_reset
        or      byte ptr es:[di+CDS_FLAGS+1],40h
        pop     es
        jmp     i21_ok
f5F_reset:
        and     byte ptr es:[di+CDS_FLAGS+1],NOT 40h
        pop     es
        jmp     i21_ok
f5F_nodpb:
        pop     es
f5F_bad:
        jmp     i21_ebaddrv

;=====================================================================
; sda_sync - this file's variables into the published SDA.
; sda_pull - and the published SDA back into them.
;
; THE PUBLISHED COPY IS THE ONE THAT IS INSTANCED, and that is the
; whole reason there are two.  DOSMGR gives every virtual machine its
; own copy of the bytes 5D06h names and swaps them as it switches, so
; the current process, DTA, drive, error and InDOS count that belong
; to a call are the ones it swapped in before the call was made.  Every
; INT 21h therefore starts by pulling them (RMDOS.ASM, i21) and ends by
; putting them back (i21_out), and the two paths that leave DOS without
; passing i21_out - a process ending, EXEC starting one - put them
; back themselves.  Between the two the variables are the truth and
; the published copy is stale, which is what MS-DOS's own "swap only
; when InDOS is zero" rule means.
;
; The one place DOS gives the machine away while still inside a call
; is the console's wait for a key, which calls INT 28h so that Windows
; can run another machine meanwhile; RMCON.INC syncs before and pulls
; after, for the same reason.  Both preserve every register: they are
; called from the INT 21h prologue with the caller's frame address in
; CX and DX, and from code that has no registers to spare.
;=====================================================================
sda_sync:
        push    ax
        push    es
        mov     es,word ptr cs:[rd_lowseg]
        mov     ax,word ptr cs:[rd_psp]
        mov     word ptr es:[RL_SDA + SD_PSP],ax
        mov     ax,word ptr cs:[rd_dtaoff]
        mov     word ptr es:[RL_SDA + SD_DTA],ax
        mov     ax,word ptr cs:[rd_dtaseg]
        mov     word ptr es:[RL_SDA + SD_DTA + 2],ax
        mov     al,byte ptr cs:[rd_drive]
        mov     byte ptr es:[RL_SDA + SD_DRIVE],al
        call    sda_err                 ; 59h's code, class and action
        mov     ax,word ptr cs:[rd_exitcode]
        mov     word ptr es:[RL_SDA + SD_EXITCODE],ax
        mov     al,byte ptr cs:[rd_indos]
        mov     byte ptr es:[RL_SDA + SD_INDOS],al
        mov     al,byte ptr cs:[rd_errmode]
        mov     byte ptr es:[RL_SDA + SD_ERRMODE],al
        ; BREAK TOO, which MS-DOS keeps at 17h, so that DOSMGR swaps it
        ; with the rest: BREAK OFF in one DOS box under Windows is that
        ; box's, as it is on MS-DOS, and not every box's.
        mov     al,byte ptr cs:[rd_brkchk]
        mov     byte ptr es:[RL_SDA + SD_BREAK],al
        pop     es
        pop     ax
        ret

;--- sda_userax is RMDEV3.INC's, behind the stack slots (2026-12-20).

sda_pull:
        push    ax
        push    es
        mov     es,word ptr cs:[rd_lowseg]
        mov     ax,word ptr es:[RL_SDA + SD_PSP]
        mov     word ptr cs:[rd_psp],ax
        mov     ax,word ptr es:[RL_SDA + SD_DTA]
        mov     word ptr cs:[rd_dtaoff],ax
        mov     ax,word ptr es:[RL_SDA + SD_DTA + 2]
        mov     word ptr cs:[rd_dtaseg],ax
        mov     al,byte ptr es:[RL_SDA + SD_DRIVE]
        mov     byte ptr cs:[rd_drive],al
        mov     ax,word ptr es:[RL_SDA + SD_EXTERR]
        cmp     ax,word ptr cs:[rd_lasterr]
        je      sdp_err
        ; ANOTHER HAS PUT AN ERROR THERE - IFSMGR, for a call it answered
        ; itself - or another box's is in rd_lasterr: what rd_callerr
        ; says of RMDOS's last one (rs_end) is not said of this one.
        mov     byte ptr cs:[rd_callerr],0
sdp_err:
        mov     word ptr cs:[rd_lasterr],ax
        mov     ax,word ptr es:[RL_SDA + SD_EXITCODE]
        mov     word ptr cs:[rd_exitcode],ax
        mov     al,byte ptr es:[RL_SDA + SD_INDOS]
        mov     byte ptr cs:[rd_indos],al
        mov     al,byte ptr es:[RL_SDA + SD_ERRMODE]
        mov     byte ptr cs:[rd_errmode],al
        mov     al,byte ptr es:[RL_SDA + SD_BREAK]
        mov     byte ptr cs:[rd_brkchk],al
        pop     es
        pop     ax
        ret

;=====================================================================
; 63h - the double-byte character set table.  There is none, and a
;       pointer to a zero word is how DOS says so.
;=====================================================================
fn63:
        mov     ax,cs
        mov     [bp+F_DS],ax
        mov     word ptr [bp+F_SI],OFFSET rd_dbcs
        jmp     i21_ok0

;=====================================================================
; 65h - extended country information: the block, the subfunctions that
;       do something, and the ones that hand back a table.
;
; THE TABLES ARE THE KERNEL'S, where it built them in the DOS data
; segment (GNLS_ in PMDOS.INC), which this DOS leaves alone (RL_NLS).
; They were refused here until 2026-10-06, and Windows for Workgroups
; 3.11's IFSMGR.386 asks for 6504h - the file name upper-case table -
; as it starts.  The answer is the kernel's: five bytes at ES:DI, the
; subfunction and a far pointer, and CX = 5.
;=====================================================================
F65_INFOLEN     EQU     7 + 34          ; 6501h: header, then 38h's block

fn65:
        mov     al,byte ptr [bp+F_AX]
        mov     dx,RL_NLSUP
        cmp     al,02h
        je      f65_table
        cmp     al,04h                  ; file names: the same table
        je      f65_table
        mov     dx,RL_NLSTERM
        cmp     al,05h
        je      f65_table
        mov     dx,RL_NLSCOLL
        cmp     al,06h
        je      f65_table
        mov     dx,RL_NLSDBCS
        cmp     al,07h
        je      f65_table
        cmp     al,20h
        je      f65_upchar
        cmp     al,21h
        je      f65_upmem
        cmp     al,22h
        je      f65_upasciz
        cmp     al,23h
        je      f65_yesno
        cmp     al,01h
        je      f65_info
        jmp     i21_unsup

;--- 6501h: the extended country block - ID 1, its length, country,
;--- code page, then the same 34 bytes 38h hands back.  ES:DI -> the
;--- caller's buffer, CX its size; as much as fits, and CX says how
;--- much that was.
f65_info:
        mov     cx,[bp+F_CX]
        cmp     cx,5
        jb      f65_short
        cmp     cx,F65_INFOLEN
        jbe     f65_fits
        mov     cx,F65_INFOLEN
f65_fits:
        mov     [bp+F_CX],cx
        mov     ax,[h_ctrycode]         ; the kernel's country and page
        mov     word ptr [f65_hdr+3],ax
        mov     ax,[h_ctrypage]
        mov     word ptr [f65_hdr+5],ax
        push    es
        mov     es,[bp+F_ES]
        mov     di,[bp+F_DI]
        mov     si,OFFSET f65_hdr
        cld
        push    cx
        mov     cx,7
        rep     movsb                   ; ID, length, country, code page
        pop     cx
        sub     cx,7
        jbe     f65_infodone
        mov     si,OFFSET rd_country
        rep     movsb
f65_infodone:
        pop     es
        jmp     i21_ok
f65_short:
        jmp     i21_unsup

;--- 6502h, 6504h-6507h: AL = which, DX = the table's offset ---------
f65_table:
        cmp     word ptr [bp+F_CX],5
        jb      f65_short
        push    es
        mov     es,[bp+F_ES]
        mov     di,[bp+F_DI]
        mov     es:[di],al
        mov     es:[di+1],dx
        mov     ax,[rd_lowseg]
        mov     es:[di+3],ax
        pop     es
        mov     word ptr [bp+F_CX],5
        jmp     i21_ok

;--- 6523h: is the character in DL a yes or a no?  AX = 1 yes, 0 no,
;--- 2 neither.  The country's two letters, in either case.
f65_yesno:
        mov     al,byte ptr [bp+F_DX]
        call    rd_nlsup
        mov     ah,al
        mov     word ptr [bp+F_AX],1
        mov     al,[h_ctryyes]
        call    rd_nlsup
        cmp     al,ah
        je      f65_ynout
        mov     word ptr [bp+F_AX],0
        mov     al,[h_ctryno]
        call    rd_nlsup
        cmp     al,ah
        je      f65_ynout
        mov     word ptr [bp+F_AX],2
f65_ynout:
        jmp     i21_ok

;--- rd_nlsup - AL in upper case, as 65h means it: ASCII's letters, and
;--- from 80h up the country's table in the low block (RL_NLSUP), which
;--- is the one 6502h hands out.  File names go through it too, here as
;--- in the kernel (rd_ncmp in RMFILE.INC is the other half).
rd_nlsup:
        cmp     al,80h
        jae     rnu_high
        jmp     rd_upcase
rnu_high:
        cmp     word ptr [rd_lowseg],0
        je      rnu_out
        push    bx
        push    es
        mov     es,[rd_lowseg]
        mov     bl,al
        xor     bh,bh
        mov     al,es:[bx + RL_NLSUP + 2 - 80h]
        pop     es
        pop     bx
rnu_out:
        ret
f65_upchar:
        mov     al,byte ptr [bp+F_DX]
        call    rd_nlsup
        mov     byte ptr [bp+F_DX],al
        jmp     i21_ok
f65_upmem:
        push    es
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
        mov     cx,[bp+F_CX]
        jcxz    f65_memdone
f65_memloop:
        mov     al,es:[di]
        call    rd_nlsup
        mov     es:[di],al
        inc     di
        loop    f65_memloop
f65_memdone:
        pop     es
        jmp     i21_ok
f65_upasciz:
        push    es
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
f65_azloop:
        mov     al,es:[di]
        or      al,al
        jz      f65_azdone
        call    rd_nlsup
        mov     es:[di],al
        inc     di
        jmp     short f65_azloop
f65_azdone:
        pop     es
        jmp     i21_ok

f65_hdr     db  1                       ; info ID
            dw  F65_INFOLEN - 3         ; the length after this word
            dw  1                       ; country: the United States
            dw  437                     ; code page

;=====================================================================
; 66h - the global code page.  The kernel's, as it was at the park:
; 6601h answers the page in use and the one the system started in, and
; 6602h accepts the page in use and refuses anything else, as DOS does
; for a page it has no tables for - changing it is the kernel's to do,
; out of COUNTRY.SYS.
;=====================================================================
fn66:
        mov     al,byte ptr [bp+F_AX]
        cmp     al,1
        je      f66_get
        cmp     al,2
        jne     f66_fn
        mov     ax,[h_ctrypage]
        cmp     [bp+F_BX],ax
        jne     f66_bad
        jmp     i21_ok
f66_get:
        mov     ax,[h_ctrypage]
        mov     [bp+F_BX],ax
        mov     ax,[h_ctrysys]
        mov     [bp+F_DX],ax
        jmp     i21_ok
f66_bad:
        jmp     i21_enofile           ; what DOS says when it cannot load it
f66_fn:
        jmp     i21_unsup

;=====================================================================
; INT 24h - the default critical error handler.
;
; It FAILS the call rather than asking.  A handler that prompted would
; be writing "Abort, Retry, Fail?" onto a screen that belongs to
; Windows, in a video mode that may not have text in it, and waiting
; for a keystroke from a keyboard Windows has taken over.  A program
; with its own handler installs one and never reaches this.
;=====================================================================
i24:
        mov     al,3                    ; fail
        iret

;=====================================================================
; INT 2Fh - the multiplex.
;
; AH=43h IS THE ONE THAT MATTERS.  Windows in 386 enhanced mode does
; not ask whether there is extended memory - it requires a driver, and
; AL=00h answering anything but 80h ends the conversation.  It answers
; 80h now, and AL=10h hands back the far pointer every XMS client
; calls from then on.  The driver behind it is RMXMS.INC.
;=====================================================================
;--- PMNET.DRV's question (0.72, RMNET3.INC n2_uncapi): which share a NET
;--- USE letter is.  AH=F1h is from the applications' range; BX has to
;--- be PMN_SIG as well, and anything else passes through untouched.
PMN_API         EQU     0F150h
PMN_SIG         EQU     504Dh           ; 'PM'
PMN_ANS         EQU     6D70h           ; 'pm': this DOS answered
PMN_NAMELEN     EQU     150             ; the caller's buffer: "\\server\share"

i2F:
IFDEF DBG_LPT
        call    rdbg_i2frec
ENDIF
IFDEF RMDOS_E9
        call    e9_i2f
ENDIF
        cmp     ax,PMN_API
        je      i2F_pmnet
        cmp     ah,11h
        je      i2F_net                 ; the network redirector: none
        cmp     ah,13h
        je      i2F_disk13              ; IO.SYS's Orig13 and Old13
        cmp     ah,43h
        je      i2F_xms
        cmp     ax,1600h
        je      i2F_nowin
        cmp     ax,1000h
        je      i2F_share
        cmp     ax,4A10h
        je      i2F_bambi
        cmp     ax,1606h
        je      i2F_winexit
        cmp     ax,1608h
        je      rs_winup                ; (RMSHARE.INC)
        cmp     ax,1607h
        je      i2F_devcall
        cmp     ax,160Ah
        je      i2F_iret
        cmp     ax,4680h
        je      i2F_iret
        cmp     ah,12h
        je      i2F_dos12               ; DOS's own services (RMDEV3.INC)
        iret

;---------------------------------------------------------------------
; i2F_d12sft, i2F_d12jft - INT 2Fh 1216h and 1220h, from i2F_dos12
; (RMDEV3.INC: BP the frame, DS = CS, both to be popped).  As 6.22
; answers them (DOS4SRC dos\util.asm, SFFromSFN and pJFNFromHandle;
; measured, H57.TXT 16), with AX the pushed word:
;   1216h  ES:DI = the file table entry of system file number BX, CF
;          clear; one this table has no entry for (BX past the first
;          block and not this machine's in the pool, sft_ofsfn): CF
;          (6.22 also takes its tables' count off BX; not here)
;   1220h  ES:DI = handle BX's byte in the current PSP's table, CF
;          clear; BX not under the table's length: CF, AL = 6, ES the
;          PSP and DI as it came
; Until 2026-12-23 both said AL = 0 with the caller's flags and ES:DI
; (AFTER-REVIEW item 61 N10).
;---------------------------------------------------------------------
i2F_d12sft:
        push    si
        mov     al,bl
        or      bh,bh
        stc
        jnz     i2F_d12sfx              ; 100h and up: none
        call    sft_ofsfn               ; -> SI, CF if none
        mov     di,si
        push    cs
        pop     es
i2F_d12sfx:
        pop     si
        mov     ax,[bp+8]
        jmp     short i2F_d12cf
i2F_d12jft:
        mov     ax,[bp+8]
        mov     es,[rd_psp]
        cmp     bx,es:[32h]
        jae     i2F_d12h6
        les     di,es:[34h]
        add     di,bx                   ; (CF clear)
        jmp     short i2F_d12cf
i2F_d12h6:
        mov     al,6
        stc
i2F_d12cf:                              ; CF into the FLAGS IRET takes
        rcr     byte ptr [bp+6],1
        rol     byte ptr [bp+6],1
        pop     ds
        pop     bp
        iret

;---------------------------------------------------------------------
; 1607h - a virtual device calling out to the DOS.  BX names the
; device, and the only one a DOS answers is DOSMGR (0015h); CX is
; the question.  The answers are MS-DOS 6.22's, all six measured
; (2026-12-04) - including the two magic numbers
; AX=B97Ch and DX=A2ABh that mean "done" - because DOSMGR reads
; them as "this DOS knows about Windows" and does less guessing.
;
;   CX=0  is this DOS Windows-aware?  CX=1, ES:BX -> the variable
;         table (RL_DOSVARS)
;   CX=1  apply the patches in DX: all of them "done", as DOS 5 says,
;         since a version 5 table means DOSMGR does no patching
;   CX=2  remove them: nothing to do
;   CX=3  the size of a structure: DX bit 0 is the CDS, and the
;         answer is why the CDS can be our own shape
;   CX=4  which structures DOS instanced itself: none, DX=0
;   CX=5  the size of a device driver: not known, AX=DX=0
;---------------------------------------------------------------------
i2F_devcall:
        cmp     bx,0015h
        jne     i2F_iret
        or      cx,cx
        jnz     i2F_dmfn
        inc     cx
        mov     es,word ptr cs:[rd_lowseg]
        mov     bx,RL_DOSVARS
        iret
i2F_dmfn:
        cmp     cx,1
        jne     i2F_dm3
        mov     bx,dx
        jmp     i2F_dmdone              ; (near: CLOCK$'s lines, below)
i2F_dm3:
        cmp     cx,3
        jne     i2F_dm4
        test    dx,1
        jz      i2F_iret
        mov     cx,CDS_LEN
        jmp     i2F_dmdone
i2F_dm4:
        cmp     cx,4
        jne     i2F_dm5
        xor     dx,dx
        iret
i2F_dm5:
        cmp     cx,5
        jne     i2F_iret
        ; ES:DI is the device header DOSMGR is about to instance.  MS-DOS
        ; sizes a driver from the 'D' arena in front of it and answers
        ; 0 - "use your own methods" - when there is none.  RMDOS's own
        ; four headers (NUL, CON, AUX, PRN) live in the borrowed DOS data
        ; block, with no arena and no driver behind them, and DOSMGR's
        ; own method got PRN wrong: Windows for Workgroups 3.11's VPD
        ; instances PRN as it starts (DOSMGR_Instance_Device on LPT1-3
        ; and PRN), and Windows then never came back from its 1608h
        ; broadcast (2026-10-06).  So for those four the answer is
        ; exact: the header is the whole driver, RL_DEVLEN bytes, in
        ; BX:CX, with the "done" codes.
        ;
        ; A DRIVER CONFIG.SYS LOADED is sized from its memory block.
        ; MS-DOS reads the arena header in the paragraph in front of
        ; the device header and takes its size if it is a 'D' arena
        ; owned by the driver's segment; the kernel's loader gives every
        ; driver a block of its own instead, owned by DOS (8), with the
        ; driver at its start (DEVLOAD.INC).  So an 'M' or 'Z' header
        ; owned by 8 in front of the driver's segment is the size, from
        ; the device header to the block's end.  Anything else still
        ; gets the 0 MS-DOS gives when it cannot tell.
        ;
        ; AND CLOCK$, whose header is in this DOS's own code (rd_clkhdr,
        ; RMDEV3.INC), the chain's last since 2026-12-21: the same exact
        ; answer, its header the whole of it.
        push    ax
        mov     ax,es
        cmp     ax,word ptr cs:[rd_lowseg]
        je      i2F_dm5low
        push    bx
        mov     bx,cs
        cmp     ax,bx
        pop     bx
        pop     ax
        jne     i2F_dm5drv
        cmp     di,OFFSET rd_clkhdr
        je      i2F_dm5ours
        jmp     short i2F_dm5drv
i2F_dm5low:
        pop     ax
        cmp     di,RL_NULDEV
        je      i2F_dm5ours
        cmp     di,RL_DEVS
        jb      i2F_dm5no
        cmp     di,RL_DEVEND
        jae     i2F_dm5no
i2F_dm5ours:
        xor     bx,bx
        mov     cx,RL_DEVLEN
        jmp     short i2F_dmdone
i2F_dm5drv:
        push    ds
        push    ax
        mov     ax,es
        dec     ax
        mov     ds,ax                   ; DS:0 = the header in front
        cmp     byte ptr ds:[0],'M'
        je      i2F_dm5mcb
        cmp     byte ptr ds:[0],'Z'
        jne     i2F_dm5nod
i2F_dm5mcb:
        cmp     word ptr ds:[1],8       ; owned by DOS: the loader's
        jne     i2F_dm5nod
        mov     ax,word ptr ds:[3]      ; paragraphs
        mov     cx,16
        mul     cx                      ; DX:AX = the block in bytes
        sub     ax,di
        sbb     dx,0                    ; ...from the header to its end
        jc      i2F_dm5nod
        mov     cx,ax
        mov     bx,dx
        pop     ax
        pop     ds
        jmp     short i2F_dmdone
i2F_dm5nod:
        pop     ax
        pop     ds
i2F_dm5no:
        xor     ax,ax
        xor     dx,dx
        iret
i2F_dmdone:
        mov     ax,0B97Ch
        mov     dx,0A2ABh
        iret

;--- 11h: the network redirector - none, if the call has got this far.
;--- AL=00h, "is one installed?", is AL=0: no.  Anything else is a
;--- request this DOS made for a drive or a file that somebody marked
;--- as a redirector's and then did not answer for (RMNET.INC), and
;--- MS-DOS's own handler fails it: AX = 1 and the carry, with the flags
;--- the INT pushed thrown away (DOS4SRC dos/ms_code.asm, INT2F's
;--- BadFunc).  Answered AL=0 and no carry, as it was until the
;--- redirector interface, a request would read as done.
i2F_net:
        or      al,al
        jz      i2F_iret
        jmp     n2_serve                ; the net-drive server (RMNET2.INC):
                                        ; the kernel's NET USE letters are
                                        ; answered through the bridge, and a
                                        ; redirector call for any other drive
                                        ; is still failed ERR_FUNC in there,
                                        ; as this did before (BadFunc)

;--- 13h: DOS 3.2's "set disk interrupt handler".  DS:DX is a new
;--- Orig13, the handler this DOS's INT 13h hook goes on to (i13 in
;--- RMDOS.ASM), and ES:BX a new Old13, the vector a reboot would put
;--- back; each is swapped for what was there, which comes back in the
;--- same registers - IO.SYS's own INT_2F_13, in DOS4SRC
;--- bios/msdisk.asm.
;---
;--- WINDOWS ASKS IT TWICE AS IT STARTS.  WDCTRL, 32-bit disk access,
;--- reads a DS that comes back unchanged as a DOS older than 3.2 and
;--- will not run ("requires MS-DOS version 3.10 or later"); Windows for
;--- Workgroups' BLOCKDEV.386 puts a handler of its own in as Orig13
;--- and tells INT13.386 that DOS's disk calls now come through it.
;--- They do: every INT 13h this DOS makes goes through i13.  Answered
;--- on 2026-10-07 without that hook, BLOCKDEV's word was not true, and
;--- a DOS box under Windows for Workgroups died with "invalid
;--- instruction"; the answer waited for the hook (NOTES.TXT).
i2F_disk13:
        push    ax
        mov     ax,ds
        xchg    dx,word ptr cs:[rd_orig13]
        xchg    ax,word ptr cs:[rd_orig13+2]
        mov     ds,ax
        xchg    bx,word ptr cs:[rd_old13]
        mov     ax,es
        xchg    ax,word ptr cs:[rd_old13+2]
        mov     es,ax
        pop     ax
        iret
i2F_xms:
        cmp     al,00h
        je      i2F_xmshere
        cmp     al,10h
        je      i2F_xmsaddr
        iret
i2F_xmshere:
        mov     al,80h                  ; an extended memory manager IS
        iret                            ; installed - see RMXMS.INC
i2F_xmsaddr:
        push    cs
        pop     es
        mov     bx,OFFSET rx_entry
        iret
i2F_nowin:
        mov     al,0                    ; 386 enhanced mode is not running -
        iret                            ; not yet, which is the point

;--- 1000h: is SHARE loaded?  AL=FFh, yes.  What SHARE means to the
;--- programs that ask is "5Ch works and sharing modes are honoured",
;--- and 5Ch has always succeeded here; the kernel underneath this DOS
;--- has SHARE on by default.  Win32s Setup stops to say "SHARE.EXE is
;--- not loaded" without this (the enhanced-mode sweep, 2026-10-05),
;--- and Office's installers refuse outright.  What is NOT here is the
;--- refusal of a conflicting open or lock - one program, one DOS,
;--- nothing to conflict with it.
;---
;--- NOT WHAT KEPT VSHARE.386 OUT.  Windows for Workgroups 3.11's
;--- VSHARE refused to load on this DOS ("Cannot load a device file
;--- that is specified in SYSTEM.INI ... vshare.386"), and the first
;--- guess was this answer, since on a real DOS a loaded SHARE.EXE
;--- keeps VSHARE out the same way.  It was not: VSHARE has no 1000h in
;--- it anywhere.  Its real-mode start-up reads the byte at offset 4 of
;--- the segment 52h names - DOS 5's DataVersion - and stops unless it
;--- is 0 or 1, and this DOS had its list of lists there.  The block is
;--- laid out as DOS 5's now (RMDOS.INC), and VSHARE loads; once loaded
;--- it answers 1000h itself, in V86, before this sees it.
;---
;--- BUT NOT WHILE WINDOWS STARTS (2026-12-20): DOSMGR asks then, and
;--- links its PerVMFiles= block only for a DOS with no SHARE, as for
;--- 6.22 with no SHARE.EXE.  See rs_share, RMSHARE.INC.
i2F_share:
        jmp     rs_share

;--- 4A10h: SMARTDRV's own interface, answered by RMCACHE.SYS - a
;--- program asking "is SMARTDRV there?" gets BABEh and the figures, and
;--- a program telling it to stop caching a drive is obeyed; with no
;--- RMCACHE.SYS, an IRET, as MS-DOS with no SMARTDRV (RMCLINK.INC).
;--- 1606h: Windows is leaving; the cache writes its log if it was asked
;--- to.  Both leave the caller's DS and ES alone.
i2F_bambi:
        jmp     dword ptr cs:[rc_api]
i2F_pmnet:
        jmp     n2_uncapi
i2F_winexit:
IFDEF EXIT_TRACE
        XTMARK16 50,057h                ; 'W'
ENDIF
        mov     byte ptr cs:[rd_winit],0        ; (rs_share's, if Windows
        call    dword ptr cs:[rc_winex]         ; ends before its 1608h)
        iret
i2F_iret:
        iret

;=====================================================================
; Data
;=====================================================================
rd_dbcs     dw  0
rd_netmap   dd  0                       ; bit N set = letter N is a net drive
                                        ; (rd_sysinit's net pass; RMNET2.INC
                                        ; reads it to own a redirector call)
                                        ; rd_country, 38h's block, is in the
                                        ; handoff header now: the kernel
                                        ; fills it in (RMDOS.ASM, RMH_CTRY)
