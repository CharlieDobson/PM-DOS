;=====================================================================
; VTABLE.INC - a card whose BIOS has no VBE at all: the maker's own
;              256-color modes, found by name and proved before use
;
; THE SUPER VGA CARDS OF 1988 TO 1991 came before VBE, or before their
; makers put it in the ROM.  Each has 256-color modes above 13h - under
; numbers of the maker's own, set by INT 10h AH=00h like any other -
; and a register of its own that says which 64K of video memory is at
; A0000h.  With the two known, such a mode is the same thing to the
; kernel as a VBE mode with a window (VBANK.INC), and that is how a
; program is shown it:
;
;   VBF_INFO answers as a VBE 1.2 BIOS would, with the modes under the
;   numbers VESA gave those sizes (100h, 101h, 103h, 105h), and EDX = 0
;   because the BIOS gave no version.  The OEM string says whose chip
;   and that the table is the kernel's.
;
;   VBF_MODE describes one: a packed mode of eight bits, one 64K window
;   at A0000h, VMK_BANKED.
;
;   VBF_SET without VBM_LFB sets it, and VBF_PUT draws in it.
;
; WHOSE CARD IT IS, is read from the ROM: the maker's name in its
; first kilobyte.  No port is touched before that is known - a
; register written on the wrong card is the harm this stays clear of -
; and a ROM that does not say is a plain VGA's here, as it was before.
; Where one maker's name is on two chips, the chip's own registers
; are then asked which it is (vtp_tseng).
;
; THE TABLE IS NOT TRUSTED EITHER.  The numbers below were measured
; (TOOLS\MODESCAN.ASM: every mode from 13h to 7Fh set on each BIOS and
; asked what it was), but a maker's next ROM may differ, and how much
; memory a card has decides which modes its BIOS will set.  So when
; the card is found - the first time a boot that a program asks
; anything of VBE - every mode of the family is PROVED (vtb_prove,
; vtb_try), and only what passed is ever listed, described or set:
;
;   the BIOS sets it, and says so: its mode byte, its columns, and its
;   rows times its character height within a character of the height;
;
;   a different mark written at the start of every 64K the screen
;   spans, through the bank register, is read back from each - which
;   a register that does nothing fails, and so does memory that wraps;
;
;   and the BIOS, asked for the pixel at each of those places (INT 10h
;   AH=0Dh), gives that mark - so a byte is a pixel, a line is as long
;   as the table says, and the kernel's banks are the BIOS's.
;
; The modes are set with bit 7, which keeps video memory, and what the
; marks stood on is put back; then the screen is put back (VCHIP.INC's
; vch_keepscr and vch_backscr; a font is owed, dl_cppay).  A card none
; of whose modes pass has no VBE, as before.
;
; THE BANK REGISTER IS LEFT AT 0 after every VBF_PUT: the BIOS's own
; drawing, and a DOS program's, start from where the BIOS left it.
;
; NOT HERE: the Tseng ET3000, Video Seven and Headland (their banks
; take more than one register, and none was proved); the ATI 18800,
; whose 256-color modes passed the proof but could not be SEEN to be
; right - on the emulator they were measured on, what its own BIOS
; draws in them comes out scrambled; and anything with a VBE BIOS,
; which needs none of this.
;
; Included by DOSMAIN.ASM after VBANK.INC.
;=====================================================================

VTB_ROM         EQU     000C0000h       ; the video BIOS,
VTB_ROMSIG      EQU     0AA55h          ; ...what a ROM begins with,
VTB_ROMLOOK     EQU     1024            ; and how much of it is read for
                                        ; the maker's name
VTB_VERSION     EQU     0102h           ; the VBE this answers as
VTB_BANKLEN        EQU     10000h          ; a bank, and the window
VTB_MAXBANKS    EQU     16              ; the banks of the largest mode,
                                        ; and more
VTB_MAXMODES    EQU     4               ; a family's modes: vtb_state's
                                        ; size, and no list is read
                                        ; further than that
VTB_LISTAT      EQU     VBI_LEN         ; in XFER_BUF, past 4F00h's block:
VTB_NAMEAT      EQU     VBI_LEN + 40h   ; the mode list and the OEM string
VTB_MARK        EQU     5Ah             ; bank 0's mark (vtb_sign)

; A family
VTC_TEXT        EQU     00h             ; dd -> its name in the ROM, counted
VTC_SETBANK     EQU     04h             ; dd - its bank routine
VTC_MODES       EQU     08h             ; dd -> its modes, VTM_LEN each
VTC_NAME        EQU     0Ch             ; dd -> the OEM string
VTC_PROBE       EQU     10h             ; dd - CF if it is not this
                                        ; family's chip after all; 0
                                        ; for a name that is enough
VTC_LEN         EQU     14h

; A mode
VTM_VESA        EQU     00h             ; dw - VESA's number; 0 ends
VTM_WIDTH       EQU     02h             ; dw
VTM_HEIGHT      EQU     04h             ; dw
VTM_BIOS        EQU     06h             ; db - the BIOS's number
VTM_FLAGS       EQU     07h             ; db - VTMF_*
VTM_LEN         EQU     08h
VTMF_NOPIXEL    EQU     01h             ; its BIOS reads no pixels there

VTS_BAD         EQU     0               ; a mode's state (vtb_state)
VTS_GOOD        EQU     1

GC_MODE         EQU     5               ; Graphics Controller: bit 6, a
GC_256          EQU     40h             ; byte is a pixel
TSENG_BANK      EQU     3CDh            ; ET4000: bits 0-3 written through,
                                        ; 4-7 read through
TSENG_KEY1      EQU     3BFh            ; 03h here and A0h at the CRTC's
TSENG_KEY1ON    EQU     03h             ; port + 4 open the ET4000's own
TSENG_KEY2ON    EQU     0A0h            ; CRTC registers
TSENG_START     EQU     33h             ; CRTC: bits 0-3, an ET4000's only
TSENG_CONFIG    EQU     37h             ; CRTC: bits 0-1, its memory's bus
TRI_BANK        EQU     0Eh             ; sequencer, new mode: bits 0-3,
TRI_BANKFLIP    EQU     02h             ; and bit 1 is written inverted
PVGA_LOCK       EQU     0Fh             ; Graphics Controller: 05h opens
PVGA_OPEN       EQU     05h             ; 09h to 0Eh
PVGA_BANK       EQU     09h             ; ...in steps of 4K
OAK_IDX         EQU     3DEh            ; the index; the data is at 3DFh
OAK_BANK        EQU     11h             ; bits 0-3 read, 4-7 written
ATIV_PORT       EQU     01CEh           ; the index; the data is at 01CFh
ATIV_PORTAT     EQU     10h             ; in the ROM: dw - that port,
ATIV_CHIPAT     EQU     43h             ; db - '1' and '2' the 18800,
ATIV_28800      EQU     '3'             ; this and up the 28800
ATIV_BANK       EQU     0B2h            ; bits 1-4; with two banks, bits
                                        ; 5-7 are the one read through
ATIV_MISC       EQU     0BEh            ; bit 3: two banks
ATIV_TWO        EQU     08h

;---------------------------------------------------------------------
; vtb_find - once a boot, and only when the BIOS has no VBE: whose
;            card this is, and which of that family's modes it has
;            (vtb_prove, which sets modes and puts the screen back).
;            vtb_chip -> its family, or stays 0.  Everything preserved;
;            XFER_BUF is not.
;---------------------------------------------------------------------
vtb_find:
        pushad
        cmp     byte ptr [vtb_looked],0
        jne     vfd_out
        mov     byte ptr [vtb_looked],1
        cmp     word ptr ds:[VTB_ROM],VTB_ROMSIG
        jne     vfd_out
        mov     ebx,OFFSET vtb_fams
vfd_fam:
        mov     esi,dword ptr [ebx+VTC_TEXT]
        or      esi,esi
        jz      vfd_out
        call    vtb_inrom
        jnc     vfd_found
        add     ebx,VTC_LEN
        jmp     vfd_fam
vfd_found:
        mov     eax,dword ptr [ebx+VTC_PROBE]
        or      eax,eax
        jz      vfd_take
        call    eax
        jc      vfd_out
vfd_take:
        mov     dword ptr [vtb_chip],ebx
        call    vtb_prove
vfd_out:
        popad
        ret

;---------------------------------------------------------------------
; vtp_tseng - the ROM says Tseng: CF clear if the chip is an ET4000.
;             The ET3000's ROM says the same, and its bank register is
;             laid out otherwise.  Everything else preserved.
;
; With the ET4000's key turned, the low half of CRTC 33h can be
; written and read back, and CRTC 37h says in bits 0 and 1 how wide
; the bus to its memory is.  An ET3000 has neither register.  Both
; are asked, because a CRTC that keeps whatever is written to an
; index it does not have passes the first and reads 0 at the second;
; an ET4000 that reads 0 there too is passed over, and is a VGA as
; it was.  33h is put back; the key is left turned, which a register
; cannot be asked about and which only lets those registers be
; written.
;---------------------------------------------------------------------
vtp_tseng:
        pushad
        pushfd
        cli
        mov     edx,VGA_MISCRD
        in      al,dx
        mov     ebx,CRTC_IDX            ; EBX = the CRTC: 3D4h for color,
        test    al,1
        jnz     vtpt_key
        mov     ebx,CRTC_IDX - 20h      ; 3B4h for mono
vtpt_key:
        mov     edx,TSENG_KEY1
        mov     al,TSENG_KEY1ON
        out     dx,al
        lea     edx,[ebx+4]
        mov     al,TSENG_KEY2ON
        out     dx,al
        mov     edx,ebx
        in      al,dx
        mov     bh,al                   ; the index, as found (EDX has
        mov     al,TSENG_START          ; the port from here on)
        call    vch_rd
        mov     bl,al                   ; ...and 33h
        mov     ah,al
        xor     ah,0Fh
        mov     al,TSENG_START
        call    vch_wr
        call    vch_rd
        mov     cl,al
        mov     ah,bl
        mov     al,TSENG_START
        call    vch_wr
        mov     al,TSENG_CONFIG
        call    vch_rd
        mov     ch,al
        mov     al,bh
        out     dx,al
        xor     cl,bl
        and     cl,0Fh
        cmp     cl,0Fh                  ; all four came back changed
        jne     vtpt_no
        test    ch,03h
        jz      vtpt_no
        popfd
        popad
        clc
        ret
vtpt_no:
        popfd
        popad
        stc
        ret

;---------------------------------------------------------------------
; vtp_ati - the ROM says ATI, and also where the chip's registers are
;           and which chip it is.  CF unless the port is the one every
;           VGA Wonder has and the chip is a 28800 (the top of this
;           file says why not the 18800).  No port is touched.
;           Everything else preserved.
;---------------------------------------------------------------------
vtp_ati:
        cmp     word ptr ds:[VTB_ROM+ATIV_PORTAT],ATIV_PORT
        jne     vtpa_no
        cmp     byte ptr ds:[VTB_ROM+ATIV_CHIPAT],ATIV_28800
        jb      vtpa_no
        clc
        ret
vtpa_no:
        stc
        ret

;--- vtb_inrom - ESI -> a counted text: CF clear if the video ROM's
;--- first VTB_ROMLOOK bytes have it.  Everything preserved.
vtb_inrom:
        pushad
        cld
        movzx   edx,byte ptr [esi]
        inc     esi
        mov     ebx,VTB_ROM
        mov     ebp,VTB_ROM + VTB_ROMLOOK
        sub     ebp,edx                 ; the last place it can start
vir_next:
        cmp     ebx,ebp
        ja      vir_no
        push    esi
        mov     edi,ebx
        mov     ecx,edx
        repe    cmpsb
        pop     esi
        je      vir_yes
        inc     ebx
        jmp     vir_next
vir_yes:
        popad
        clc
        ret
vir_no:
        popad
        stc
        ret

;---------------------------------------------------------------------
; vtb_ctl - 4F00h's block for the family, in XFER_BUF: vbe_ctl's, when
;           the BIOS has none.  The modes listed are those that were
;           proved.  Video memory is 0, for not known: the proof says
;           which modes fit, not how much there is.  Everything
;           preserved.
;---------------------------------------------------------------------
vtb_ctl:
        pushad
        cld
        mov     edi,XFER_BUF
        xor     eax,eax
        mov     ecx,VBI_LEN * 2 / 4
        rep     stosd
        mov     dword ptr ds:[XFER_BUF+VBI_SIG],41534556h       ; 'VESA'
        mov     word ptr ds:[XFER_BUF+VBI_VERSION],VTB_VERSION
        mov     dword ptr ds:[XFER_BUF+VBI_OEMSTR],(XFER_SEG SHL 16) + VTB_NAMEAT
        mov     dword ptr ds:[XFER_BUF+VBI_MODES],(XFER_SEG SHL 16) + VTB_LISTAT
        mov     ebx,dword ptr [vtb_chip]
        mov     esi,dword ptr [ebx+VTC_MODES]
        mov     edi,XFER_BUF + VTB_LISTAT
        xor     edx,edx
vcl_mode:
        cmp     edx,VTB_MAXMODES
        jae     vcl_end
        mov     ax,word ptr [esi+VTM_VESA]
        or      ax,ax
        jz      vcl_end
        cmp     byte ptr [vtb_state+edx],VTS_GOOD
        jne     vcl_skip
        stosw
vcl_skip:
        add     esi,VTM_LEN
        inc     edx
        jmp     vcl_mode
vcl_end:
        mov     ax,0FFFFh
        stosw
        mov     esi,dword ptr [ebx+VTC_NAME]
        mov     edi,XFER_BUF + VTB_NAMEAT
vcl_name:
        lodsb
        stosb
        or      al,al
        jnz     vcl_name
        mov     word ptr [vbe_ver],VTB_VERSION
        mov     word ptr [vbe_mem64],0
        popad
        ret

;---------------------------------------------------------------------
; vtb_minfo - ECX = a mode: 4F01h's block for it in XFER_BUF, when it
;             is one of the family's and was proved.  CF and AX =
;             ERR_VBEFAIL if not.  vbe_minfo's, when the BIOS has no
;             VBE.  Everything else preserved.
;---------------------------------------------------------------------
vtb_minfo:
        pushad
        call    vtb_entry               ; ESI -> the mode, EDX = which
        jc      vmi_no
        cmp     byte ptr [vtb_state+edx],VTS_GOOD
        jne     vmi_no
        cld
        mov     edi,XFER_BUF
        xor     eax,eax
        mov     ecx,VMI_LEN * 2 / 4
        rep     stosd
        mov     word ptr ds:[XFER_BUF+VMI_ATTR],VMA_HW OR VMA_INFO OR VMA_COLOR OR VMA_GRAPHICS
        mov     byte ptr ds:[XFER_BUF+VMI_WINA],1 OR VWA_READ OR VWA_WRITE
        mov     word ptr ds:[XFER_BUF+VMI_GRAN],VTB_BANKLEN / 1024
        mov     word ptr ds:[XFER_BUF+VMI_WINSIZE],VTB_BANKLEN / 1024
        mov     word ptr ds:[XFER_BUF+VMI_WINASEG],VGA_GFXWIN SHR 4
        mov     ax,word ptr [esi+VTM_WIDTH]
        mov     word ptr ds:[XFER_BUF+VMI_PITCH],ax
        mov     word ptr ds:[XFER_BUF+VMI_XRES],ax
        mov     ax,word ptr [esi+VTM_HEIGHT]
        mov     word ptr ds:[XFER_BUF+VMI_YRES],ax
        mov     byte ptr ds:[XFER_BUF+VMI_CELLW],8
        mov     byte ptr ds:[XFER_BUF+VMI_CELLH],16
        mov     byte ptr ds:[XFER_BUF+VMI_PLANES],1
        mov     byte ptr ds:[XFER_BUF+VMI_BPP],8
        mov     byte ptr ds:[XFER_BUF+VMI_BANKS],1
        mov     byte ptr ds:[XFER_BUF+VMI_MODEL],4
        mov     byte ptr ds:[XFER_BUF+VMI_ONE],1
        popad
        clc
        ret
vmi_no:
        popad
        mov     ax,ERR_VBEFAIL
        stc
        ret

;--- vtb_entry - ECX = a mode as VESA numbers it -> ESI -> the
;--- family's entry for it, EDX = which of the family's it is.  CF if
;--- the family has none, or there is no family.  Everything else
;--- preserved.
vtb_entry:
        mov     esi,dword ptr [vtb_chip]
        or      esi,esi
        jz      vey_no
        mov     esi,dword ptr [esi+VTC_MODES]
        xor     edx,edx
vey_next:
        cmp     edx,VTB_MAXMODES
        jae     vey_no
        cmp     word ptr [esi+VTM_VESA],0
        je      vey_no
        cmp     word ptr [esi+VTM_VESA],cx
        je      vey_yes
        add     esi,VTM_LEN
        inc     edx
        jmp     vey_next
vey_yes:
        clc
        ret
vey_no:
        stc
        ret

;---------------------------------------------------------------------
; vtb_set - EBX = a mode as VBF_SET takes it, without VBM_LFB: set it
;           under the BIOS's own number.  CF if the BIOS did not take
;           it.  vap_bank's, when the BIOS has no VBE.  Everything
;           preserved.
;---------------------------------------------------------------------
vtb_set:
        pushad
        mov     ecx,ebx
        and     ecx,VBM_MODE
        call    vtb_entry
        jc      vtse_no
        cmp     byte ptr [vtb_state+edx],VTS_GOOD
        jne     vtse_no
        mov     al,byte ptr [esi+VTM_BIOS]
        test    ebx,VBM_KEEP
        jz      vtse_go
        or      al,80h
vtse_go:
        call    vtb_mode
        jc      vtse_no
        popad
        clc
        ret
vtse_no:
        popad
        stc
        ret

;---------------------------------------------------------------------
; vtb_mode - AL = the BIOS's number for the mode at ESI, with bit 7 to
;            keep video memory: INT 10h AH=00h.  CF unless the BIOS
;            says afterwards that it is in that mode, as wide as the
;            table has it and - its rows times its character height -
;            within a character of as high.  Everything preserved.
;---------------------------------------------------------------------
vtb_mode:
        pushad
        movzx   eax,al                          ; AH = 00h: set the mode
        call    vbe_frame
        push    eax
        mov     al,10h
        call    dword ptr ds:[IOS_REALINT]
        pop     eax
        and     al,7Fh
        mov     ah,byte ptr ds:[BDA_VMODE]
        and     ah,7Fh
        cmp     al,ah
        jne     vmd_no
        movzx   edx,word ptr [esi+VTM_WIDTH]
        shr     edx,3
        cmp     dx,word ptr ds:[BDA_VCOLS]
        jne     vmd_no
        movzx   eax,byte ptr ds:[BDA_VROWS]
        inc     eax
        movzx   ecx,word ptr ds:[BDA_POINTS]
        imul    eax,ecx                         ; the lines the BIOS counts
        movzx   edx,word ptr [esi+VTM_HEIGHT]
        sub     eax,edx
        jns     vmd_over
        neg     eax
vmd_over:
        cmp     eax,ecx
        ja      vmd_no
        popad
        clc
        ret
vmd_no:
        popad
        stc
        ret

;---------------------------------------------------------------------
; vtb_prove - vtb_find's: every mode of the family at vtb_chip set and
;             tried (vtb_try), and the screen put back as it was.  A
;             family with no mode left is no family: vtb_chip is 0
;             then.  Everything preserved.
;
; vch_backscr may be setting a program's own mode again, and that
; comes back through vbe_ctl: vtb_looked is already 1, so not here.
;---------------------------------------------------------------------
vtb_prove:
        pushad
        mov     ebx,dword ptr [vtb_chip]
        call    vch_keepscr
        mov     esi,dword ptr [ebx+VTC_MODES]
        xor     edi,edi                 ; EDI = which mode, EBP = the good
        xor     ebp,ebp
vpv_mode:
        cmp     edi,VTB_MAXMODES
        jae     vpv_done
        cmp     word ptr [esi+VTM_VESA],0
        je      vpv_done
        mov     byte ptr [vtb_state+edi],VTS_BAD
        call    vtb_try
        jc      vpv_next
        mov     byte ptr [vtb_state+edi],VTS_GOOD
        inc     ebp
vpv_next:
        add     esi,VTM_LEN
        inc     edi
        jmp     vpv_mode
vpv_done:
        or      ebp,ebp
        jnz     vpv_back
        mov     dword ptr [vtb_chip],0
vpv_back:
        call    vch_backscr
        popad
        ret

;---------------------------------------------------------------------
; vtb_try - ESI -> one of the family's modes: set it and prove it, as
;           the top of this file says.  CF if it fails.  The bytes the
;           marks stood on are put back and the bank is left at 0; the
;           mode stays on the screen.  Everything preserved.
;
; The marks are taken off in the opposite order to the one they went
; on in.  When two banks turn out to be the same memory, the later one
; kept the earlier one's mark as "what was there": put back last, the
; mark would stay.
;---------------------------------------------------------------------
vtb_try:
        pushad
        mov     al,byte ptr [esi+VTM_BIOS]
        or      al,80h                  ; what is in video memory stays
        call    vtb_mode
        jc      vttr_no
        test    byte ptr [esi+VTM_FLAGS],VTMF_NOPIXEL
        jz      vttr_size
        ; a BIOS that reads no pixels in this mode: the VGA's own word
        ; for it that a byte is a pixel
        pushfd
        cli
        mov     edx,VGA_GCIDX
        in      al,dx
        mov     bl,al
        mov     al,GC_MODE
        call    vch_rd
        xchg    al,bl
        out     dx,al
        popfd
        test    bl,GC_256
        jz      vttr_no
vttr_size:
        movzx   eax,word ptr [esi+VTM_WIDTH]
        mov     dword ptr [vtb_pitch],eax
        movzx   edx,word ptr [esi+VTM_HEIGHT]
        imul    eax,edx
        add     eax,VTB_BANKLEN - 1
        shr     eax,16                  ; the banks one screen spans
        jz      vttr_no
        cmp     eax,VTB_MAXBANKS
        ja      vttr_no
        mov     dword ptr [vtb_banks],eax

        ; a mark at the start of every bank, what was there kept
        xor     ebx,ebx
vttr_mark:
        mov     edx,ebx
        call    vtb_bank
        mov     al,byte ptr ds:[VGA_GFXWIN]
        mov     byte ptr [vtb_saved+ebx],al
        call    vtb_sign
        mov     byte ptr ds:[VGA_GFXWIN],al
        inc     ebx
        cmp     ebx,dword ptr [vtb_banks]
        jb      vttr_mark

        ; ...each still its own
        xor     ebp,ebp                 ; EBP = what failed, counted
        xor     ebx,ebx
vttr_read:
        mov     edx,ebx
        call    vtb_bank
        call    vtb_sign
        cmp     al,byte ptr ds:[VGA_GFXWIN]
        je      vttr_same
        inc     ebp
vttr_same:
        inc     ebx
        cmp     ebx,dword ptr [vtb_banks]
        jb      vttr_read
        or      ebp,ebp
        jnz     vttr_undo
        test    byte ptr [esi+VTM_FLAGS],VTMF_NOPIXEL
        jnz     vttr_undo

        ; ...and the BIOS finds each where the kernel wrote it.  Bank
        ; 0's is at the first pixel whatever the line's length.
        mov     ebx,1
vttr_pixel:
        cmp     ebx,dword ptr [vtb_banks]
        jae     vttr_undo
        mov     eax,ebx
        shl     eax,16
        xor     edx,edx
        div     dword ptr [vtb_pitch]   ; EAX = the line, EDX = across it
        push    eax
        mov     eax,0D00h               ; BH = 0: page 0
        call    vbe_frame
        pop     eax
        mov     dword ptr ds:[RMR_ECX],edx
        mov     dword ptr ds:[RMR_EDX],eax
        mov     al,10h
        call    dword ptr ds:[IOS_REALINT]
        call    vtb_sign
        cmp     al,byte ptr ds:[RMR_EAX]
        je      vttr_seen
        inc     ebp
vttr_seen:
        inc     ebx
        jmp     vttr_pixel

vttr_undo:
        mov     ebx,dword ptr [vtb_banks]
vttr_put:
        dec     ebx
        mov     edx,ebx
        call    vtb_bank
        mov     al,byte ptr [vtb_saved+ebx]
        mov     byte ptr ds:[VGA_GFXWIN],al
        or      ebx,ebx
        jnz     vttr_put                 ; and bank 0 was the last
        or      ebp,ebp
        jnz     vttr_no
        popad
        clc
        ret
vttr_no:
        popad
        stc
        ret

;--- vtb_sign - EBX = a bank -> AL = its mark.  Everything else
;--- preserved.
vtb_sign:
        mov     al,bl
        shl     al,4
        add     al,bl                   ; 17 to a bank: no two alike
        add     al,VTB_MARK
        ret

;---------------------------------------------------------------------
; vtb_bank - EDX = a bank: that 64K of video memory at A0000h, for
;            writing and for reading.  vbk_move's, when the BIOS has no
;            VBE.  Everything preserved.
;
; Interrupts are off, because an index port and its data port are two
; steps, and the index registers that can be read are left as they
; were found.
;---------------------------------------------------------------------
vtb_bank:
        pushad
        pushfd
        cli
        mov     ebx,dword ptr [vtb_chip]
        or      ebx,ebx
        jz      vtbk_out
        and     edx,VTB_MAXBANKS - 1
        call    dword ptr [ebx+VTC_SETBANK]
vtbk_out:
        popfd
        popad
        ret

;--- vtb_rest - the bank back at 0, if the card is one of these.
;--- VBF_PUT's last act.  Everything preserved.
vtb_rest:
        cmp     dword ptr [vtb_chip],0
        je      vrs_out
        push    edx
        xor     edx,edx
        call    vtb_bank
        pop     edx
vrs_out:
        ret

;---------------------------------------------------------------------
; The bank routines.  DL = the bank, interrupts off; every register
; may be used.
;---------------------------------------------------------------------

; Tseng ET4000: one port, the bank written through in its low half and
; the bank read through in its high half
vtk_tseng:
        mov     al,dl
        shl     al,4
        or      al,dl
        mov     edx,TSENG_BANK
        out     dx,al
        ret

; Trident 8900: reading sequencer 0Bh turns the chip to its new
; registers, where 0Eh's low half is the bank with bit 1 inverted.  The
; high half is kept.
vtk_trident:
        mov     bl,dl
        xor     bl,TRI_BANKFLIP
        mov     edx,VGA_SEQIDX
        in      al,dx
        mov     bh,al                   ; the index, as found
        mov     al,TRI_NEWMODE
        call    vch_rd
        mov     al,TRI_BANK
        call    vch_rd
        and     al,0F0h
        or      al,bl
        mov     ah,al
        mov     al,TRI_BANK
        call    vch_wr
        mov     al,bh
        out     dx,al
        ret

; Paradise PVGA1A: Graphics Controller 09h, in steps of 4K, behind the
; lock at 0Fh - which is left as it was found.  Seven bits: eight
; banks, which is all the memory the chip has.
vtk_paradise:
        mov     bl,dl
        shl     bl,4
        mov     edx,VGA_GCIDX
        in      al,dx
        mov     bh,al                   ; the index, as found
        mov     al,PVGA_LOCK
        call    vch_rd
        and     al,07h
        mov     cl,al
        mov     ax,(PVGA_OPEN SHL 8) + PVGA_LOCK
        call    vch_wr
        mov     al,PVGA_BANK
        mov     ah,bl
        call    vch_wr
        mov     al,PVGA_LOCK
        mov     ah,cl
        call    vch_wr
        mov     al,bh
        out     dx,al
        ret

; Oak OTI-067 and OTI-077: register 11h at 3DEh, the bank read through
; in its low half and the bank written through in its high half
vtk_oak:
        mov     ah,dl
        shl     ah,4
        or      ah,dl
        mov     edx,OAK_IDX
        in      al,dx
        and     al,1Fh                  ; the index, as found: its top
        mov     bl,al                   ; bits read as the chip's number
        mov     al,OAK_BANK
        call    vch_wr
        mov     al,bl
        out     dx,al
        ret

; ATI 28800: register B2h, bits 1 to 4.  When BEh has bit 3 set the
; chip reads through a bank of its own, in bits 5 to 7.  The index is
; not known to read back on every one of these, so it is left at B2h.
vtk_ati:
        mov     bl,dl
        shl     bl,1
        mov     edx,ATIV_PORT
        mov     al,ATIV_BANK
        call    vch_rd
        and     al,0E1h
        or      al,bl
        mov     bh,al
        mov     al,ATIV_MISC
        call    vch_rd
        test    al,ATIV_TWO
        jz      vka_one
        and     bh,1Fh
        shl     bl,4
        or      bh,bl
vka_one:
        mov     ah,bh
        mov     al,ATIV_BANK
        call    vch_wr
        ret
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; Data.  The modes are as TOOLS\MODESCAN.ASM found them on each BIOS:
; VESA's number for the size, the size, the BIOS's own number.
;=====================================================================
        ALIGN   4
vtb_fams    dd  OFFSET vtt_tseng, OFFSET vtk_tseng, OFFSET vtm_tseng, OFFSET vtn_tseng, OFFSET vtp_tseng
            dd  OFFSET vtt_trident, OFFSET vtk_trident, OFFSET vtm_trident, OFFSET vtn_trident, 0
            dd  OFFSET vtt_paradise, OFFSET vtk_paradise, OFFSET vtm_paradise, OFFSET vtn_paradise, 0
            dd  OFFSET vtt_oak, OFFSET vtk_oak, OFFSET vtm_oak, OFFSET vtn_oak, 0
            dd  OFFSET vtt_ati, OFFSET vtk_ati, OFFSET vtm_ati, OFFSET vtn_ati, OFFSET vtp_ati
            dd  0

vtm_tseng   dw  100h, 640, 400
            db  2Fh, 0
            dw  101h, 640, 480
            db  2Eh, 0
            dw  103h, 800, 600
            db  30h, 0
            dw  105h, 1024, 768
            db  38h, 0
            dw  0
vtm_trident dw  100h, 640, 400
            db  5Ch, 0
            dw  101h, 640, 480
            db  5Dh, 0
            dw  103h, 800, 600
            db  5Eh, 0
            dw  0
vtm_paradise dw 100h, 640, 400
            db  5Eh, VTMF_NOPIXEL
            dw  101h, 640, 480
            db  5Fh, VTMF_NOPIXEL
            dw  0
vtm_oak     dw  101h, 640, 480
            db  53h, 0
            dw  103h, 800, 600
            db  54h, 0
            dw  105h, 1024, 768
            db  59h, 0
            dw  0
vtm_ati     dw  100h, 640, 400
            db  61h, 0
            dw  101h, 640, 480
            db  62h, 0
            dw  0

vtt_tseng   db  5, 'Tseng'
vtt_trident db  7, 'TRIDENT'
vtt_paradise db 8, 'PARADISE'
vtt_oak     db  4, 'OAK '
vtt_ati     db  9, '761295520'          ; every ATI video ROM has this

vtn_tseng   db  'Tseng ET4000 (PM-DOS mode table)', 0
vtn_trident db  'Trident TVGA 8900 (PM-DOS mode table)', 0
vtn_paradise db 'Paradise PVGA1A (PM-DOS mode table)', 0
vtn_oak     db  'Oak OTI-067/077 (PM-DOS mode table)', 0
vtn_ati     db  'ATI 28800 (PM-DOS mode table)', 0

        ALIGN   4
vtb_chip    dd  0                       ; -> the family, or 0: the BIOS has
                                        ; VBE, or the card is not known
vtb_banks   dd  0                       ; vtb_try: the banks of its mode,
vtb_pitch   dd  0                       ; and the bytes in a line
vtb_saved   db  VTB_MAXBANKS dup (0)    ; ...and what its marks stood on
vtb_state   db  VTB_MAXMODES dup (VTS_BAD)      ; each mode's, VTS_*
vtb_looked  db  0                       ; 1: vtb_find has looked
_DDATA  ENDS
_DOS    SEGMENT
