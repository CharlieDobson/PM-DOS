;=====================================================================
; VCHIP.INC - the video card itself: what is on the PCI bus, and the
;             linear frame buffer its BIOS does not speak of
;
; A VBE 1.2 BIOS SETS 256-COLOR MODES AND GIVES NO WAY TO DRAW IN THEM
; that a native program can use: its modes are banked, 64K at a time
; through the window at A0000h, and VBE.INC hands out linear frame
; buffers only.  But the PCI cards of 1993 to 1996 - Trident's TGUI,
; Cirrus's GD543x and GD5446, and others - have all of video memory in
; one piece at the address of a base address register, whatever their
; BIOS says.  This finds that memory, proves it is the screen's, and
; lets VBE.INC offer the BIOS's own modes with it as their frame
; buffer.  THE BIOS STILL SETS EVERY MODE: its timings, its clocks.
; Nothing here programs a CRTC.
;
; FOUND BY WHAT IT IS (vch_find): the first PCI function of class 03h
; that decodes memory, and the first of its base address registers
; that is memory, above 1MB and at least as large as the video memory
; 4F00h speaks of.  No table of cards decides that.
;
; PROVED BEFORE IT IS BELIEVED (vch_test, vch_try).  With a packed
; mode of the BIOS's set, a pattern is written through the window in
; bank 0 and another 64K further on, and both are looked for through
; the register's address; then two more go in that way and are looked
; for through the window.  A chip that is not one of those below is
; proved at the last four bytes of video memory as well, because a
; card may keep registers at the top of what it decodes.  The window
; is the BIOS's: A for reading and writing, or one to write through
; and the other to read through, and both are moved.  Memory that
; passes is the frame buffer.  Anything else - no window, a BIOS that
; will not switch banks, memory that answers with something else -
; and the card is left as it was found and no mode is offered: the
; programs draw in 16 colors as they did before this file.
;
; TWO WAYS THE MEMORY CAN BE THERE.  As the BIOS left the chip, which
; is tried first and needs to know nothing about it.  Or behind the
; chip's own switch, and that is the one thing here that is by maker:
;
;   Trident (1023h)          CRTC 21h bit 5
;   Cirrus GD543x to GD5480  sequencer 07h bits 4 to 7, after 12h in
;   (1013h, 00A0h-00BCh)     sequencer 06h
;   S3 (5333h), up to 4MB    CRTC 58h bit 4, and bits 0 and 1 for a
;                            window of 4MB, after 48h in CRTC 38h and
;                            A5h in CRTC 39h
;
; A chip with its switch on may stop answering at A0000h, so the
; switch is on only while a mode VBF_SET set through the card's memory
; is on the screen (vch_on), and it goes off before the BIOS is asked
; for any other mode and before a DOS program starts (vch_off): the
; BIOS and a DOS program find the chip as the BIOS left it.  A chip
; whose memory was there as the BIOS left it in the proof's mode has
; its switch put on all the same, because the BIOS may not leave it so
; in every mode.  Off takes out the bits that on put in and no others:
; the BIOS may have written the register in between.
;
; THE PROOF IS ONCE A BOOT, AT THE FIRST QUESTION ABOUT A MODE IT
; COULD SERVE (VBF_MODE, or VBF_SET from a program that did not ask),
; and it sets a mode to do it.  The screen is put back as it was: the
; mode set keeps video memory (bit 15, and bit 7 of the text mode set
; after it), the four bytes each pattern stood in are restored, and
; the cursor goes back where it was.  VBF_INFO says VBE 2.0 from the
; moment there is memory worth trying, because a program looks for
; linear modes only then; the BIOS's own version is beside it in EDX.
;
; VBF_CHIP tells a program all of this: VBETEST prints it, and it is
; what to read when a card that should have passed did not.
;
; Included by DOSMAIN.ASM after VBE.INC, whose routines it calls.
;=====================================================================

; The proof's places: the first bytes of video memory, 64K further on,
; and - for a chip not known here - the last four bytes: a card may
; keep registers, not memory, at the top of what it decodes.  A chip
; known here needs no such proof, and its bank register may not reach
; the last bytes in every mode.
VCP_PLACES      EQU     3
VCP_WIN0        EQU     5AC3963Ch       ; through the window, the first
VCP_WIN1        EQU     0A53C69C3h      ; ...64K further on
VCP_WIN2        EQU     1E87D2B4h       ; ...and the last
VCP_LIN0        EQU     0C35A3C96h      ; through the register's address
VCP_LIN1        EQU     3CA5C369h
VCP_LIN2        EQU     0E1782D4Bh
VCP_FAR         EQU     10000h          ; a window, and the second place
VCP_TRIES       EQU     3               ; modes the BIOS may refuse to set

VWA_READ        EQU     2               ; a window's attributes: it can
VWA_WRITE       EQU     4               ; be read, and written

VGA_SEQIDX      EQU     3C4h
VGA_MISCRD      EQU     3CCh            ; bit 0: the CRTC is at 3D4h
TRI_LINEAR      EQU     21h             ; CRTC: bit 5 is the switch
TRI_NEWMODE     EQU     0Bh             ; sequencer: read for new mode
TRI_PROTECT     EQU     11h             ; sequencer: 92h opens the rest
CIR_UNLOCK      EQU     06h             ; sequencer: 12h opens the rest
CIR_LINEAR      EQU     07h             ; sequencer: bits 4-7
S3_UNLOCK1      EQU     38h             ; CRTC: 48h opens 30h to 3Fh
S3_UNLOCK2      EQU     39h             ; CRTC: A5h opens 40h and up
S3_LINEAR       EQU     58h             ; CRTC: bit 4, and the size

;=====================================================================
; vch_find - look for the card's memory, once.  vch_state is VCS_NONE
;            or VCS_MAYBE afterwards.  vbe_mem64 must be 4F00h's.
;            Everything preserved.
;=====================================================================
vch_find:
        pushad
        cmp     byte ptr [vch_state],VCS_UNKNOWN
        jne     vhf_out
        mov     byte ptr [vch_state],VCS_NONE
        movzx   eax,word ptr [vbe_mem64]
        shl     eax,16
        jz      vhf_out                 ; no VBE, or one with no memory
        mov     dword ptr [vch_need],eax
        xor     esi,esi
vhf_next:
        push    esi
        mov     ah,BUS_PCIENUM
        call    dword ptr ds:[IOS_BUS]
        pop     esi
        jc      vhf_out
        inc     esi
        shr     ecx,24
        cmp     cl,03h                  ; a display controller
        jne     vhf_next
        mov     dword ptr [vch_pci],ebx
        mov     dword ptr [vch_id],eax
        push    esi
        mov     ah,BUS_PCIREAD
        mov     edx,0204h               ; the command register, a word
        call    dword ptr ds:[IOS_BUS]
        pop     esi
        jc      vhf_next
        test    al,2                    ; memory answered: the one the
        jz      vhf_next                ; BIOS started
        xor     edx,edx
vhf_bar:
        push    esi
        push    edx
        mov     ebx,dword ptr [vch_pci]
        mov     ah,BUS_PCIBAR
        call    dword ptr ds:[IOS_BUS]
        mov     ebx,edx                 ; EBX = BARF_*
        pop     edx
        pop     esi
        jc      vhf_next                ; no such register: the next card
        test    bl,BARF_64
        jz      vhf_one
        inc     edx                     ; a 64-bit one is two registers
        or      edi,edi
        jnz     vhf_nextbar             ; ...and above 4GB is out of reach
vhf_one:
        test    bl,BARF_IO OR BARF_NONE OR BARF_LOW
        jnz     vhf_nextbar
        cmp     eax,100000h
        jb      vhf_nextbar
        cmp     ecx,dword ptr [vch_need]
        jb      vhf_nextbar
        mov     dword ptr [vch_base],eax
        mov     dword ptr [vch_size],ecx
        mov     eax,dword ptr [vch_id]
        mov     ebx,eax
        shr     ebx,16                  ; BX = the device, AX = the vendor
        mov     byte ptr [vch_kind],VCK_TRIDENT
        cmp     ax,1023h
        je      vhf_found
        mov     byte ptr [vch_kind],VCK_S3
        cmp     ax,5333h
        jne     vhf_cirrus
        cmp     dword ptr [vch_need],400000h    ; the window vs3_on asks
        jbe     vhf_found                       ; for: more is not S3's
        mov     byte ptr [vch_kind],VCK_PLAIN   ; switch's to give
        jmp     short vhf_found
vhf_cirrus:
        mov     byte ptr [vch_kind],VCK_PLAIN
        cmp     ax,1013h
        jne     vhf_found
        cmp     bx,00A0h
        jb      vhf_found
        cmp     bx,00BCh
        ja      vhf_found
        mov     byte ptr [vch_kind],VCK_CIRRUS
vhf_found:
        mov     byte ptr [vch_state],VCS_MAYBE
        jmp     short vhf_out
vhf_nextbar:
        inc     edx
        cmp     edx,6
        jb      vhf_bar
        jmp     vhf_next
vhf_out:
        popad
        ret

;=====================================================================
; vch_native - CF clear if the 4F01h block in XFER_BUF is a mode the
;              BIOS itself gives a linear frame buffer.  Everything
;              preserved.
;=====================================================================
vch_native:
        cmp     word ptr [vbe_ver],0200h
        jb      vcn_no
        push    eax
        mov     ax,word ptr ds:[XFER_BUF+VMI_ATTR]
        and     ax,VMA_HW OR VMA_LFB
        cmp     ax,VMA_HW OR VMA_LFB
        pop     eax
        jne     vcn_no
        cmp     dword ptr ds:[XFER_BUF+VMI_PHYS],0
        je      vcn_no
        clc
        ret
vcn_no:
        stc
        ret

;=====================================================================
; vch_ready - ECX = a VBE mode, its 4F01h block in XFER_BUF.  CF clear
;             if the mode can be had with the card's own memory as its
;             frame buffer.  The first time that is asked of a card
;             whose memory was found, it is proved (vch_test) - which
;             sets the mode and puts the screen back.  XFER_BUF holds
;             the block on the way out too.  Everything preserved.
;             Never for a block VTABLE.INC made: there is no 4F02h
;             in that BIOS to set the proof's mode with.
;=====================================================================
vch_ready:
        push    eax
        cmp     dword ptr [vtb_chip],0
        jne     vcr_no
        call    vch_fits
        jc      vcr_no
        call    vch_find
        cmp     byte ptr [vch_state],VCS_MAYBE
        jne     vcr_known
        call    vch_test
        call    vbe_minfo               ; the proof used XFER_BUF
        jc      vcr_no
vcr_known:
        cmp     byte ptr [vch_state],VCS_GOOD
        jne     vcr_no
        pop     eax
        clc
        ret
vcr_no:
        pop     eax
        stc
        ret

;--- vch_fits - CF clear if the block in XFER_BUF is a graphics mode
;--- the hardware can show, packed or direct, of eight bits a pixel or
;--- more, and says its size.  Everything preserved.
vch_fits:
        push    eax
        mov     ax,word ptr ds:[XFER_BUF+VMI_ATTR]
        and     ax,VMA_HW OR VMA_GRAPHICS
        cmp     ax,VMA_HW OR VMA_GRAPHICS
        jne     vft_no
        mov     al,byte ptr ds:[XFER_BUF+VMI_MODEL]
        cmp     al,4
        je      vft_depth
        cmp     al,6
        jne     vft_no
vft_depth:
        cmp     byte ptr ds:[XFER_BUF+VMI_BPP],8
        jb      vft_no
        cmp     word ptr ds:[XFER_BUF+VMI_XRES],0
        je      vft_no
        cmp     word ptr ds:[XFER_BUF+VMI_YRES],0
        je      vft_no
        cmp     word ptr ds:[XFER_BUF+VMI_PITCH],0
        je      vft_no
        pop     eax
        clc
        ret
vft_no:
        pop     eax
        stc
        ret

;=====================================================================
; vch_test - ECX = a VBE mode vch_fits passed, its block in XFER_BUF.
;            Set it, prove the card's memory in it (vch_try), and put
;            the screen back.  vch_state is VCS_GOOD or VCS_BAD
;            afterwards - or still VCS_MAYBE if the BIOS would not set
;            this mode, so that another can be the one; VCP_TRIES such
;            modes and the card is VCS_BAD.  Everything preserved.
;=====================================================================
vch_test:
        pushad
        mov     dword ptr [vch_tmode],ecx
        ; what the BIOS says of its windows, where the proof's first
        ; readings go if it gets that far: for VBF_CHIP, when it does not
        mov     eax,dword ptr ds:[XFER_BUF+VMI_WINA]    ; A, B, the steps
        mov     dword ptr [vch_seen],eax
        mov     eax,dword ptr ds:[XFER_BUF+VMI_WINASEG] ; the two segments
        mov     dword ptr [vch_seen+4],eax
        mov     byte ptr [vch_why],VCW_NOWIN
        call    vch_wins
        jc      vte_bad
        movzx   ebx,word ptr ds:[XFER_BUF+VMI_GRAN]
        or      ebx,ebx
        jz      vte_bad
        mov     eax,VCP_FAR / 1024
        xor     edx,edx
        div     ebx                     ; 64K in steps of the window
        or      edx,edx
        jnz     vte_bad
        mov     dword ptr [vch_step],eax
        cmp     word ptr ds:[XFER_BUF+VMI_WINSIZE],VCP_FAR / 1024
        jb      vte_bad                 ; the last place is a window's end
        movzx   ebx,word ptr [vbe_mem64]
        cmp     ebx,2                   ; 64K further on has to exist
        jb      vte_bad
        mov     dword ptr [vch_pbank+4],eax
        dec     ebx
        mul     ebx                     ; the last 64K, in steps
        mov     dword ptr [vch_pbank+8],eax
        mov     eax,dword ptr [vch_need]
        sub     eax,4
        mov     dword ptr [vch_plin+8],eax
        mov     byte ptr [vch_pcount],VCP_PLACES
        cmp     byte ptr [vch_kind],VCK_PLAIN
        je      vte_places
        dec     byte ptr [vch_pcount]   ; the first two
vte_places:

        call    vch_keepscr
        mov     eax,4F02h
        call    vbe_frame
        mov     eax,ecx
        or      eax,VBM_KEEP
        mov     dword ptr ds:[RMR_EBX],eax
        call    vbe_int10
        jnc     vte_set
        mov     byte ptr [vch_why],VCW_NOSET
        inc     byte ptr [vch_tries]    ; still VCS_MAYBE, for another
        cmp     byte ptr [vch_tries],VCP_TRIES  ; mode - but not for ever
        jb      vte_out
        jmp     short vte_bad
vte_set:
        call    vch_try
        call    vch_backscr
        jmp     short vte_out
vte_bad:
        mov     byte ptr [vch_state],VCS_BAD
vte_out:
        popad
        ret

;--- vch_wins - the block in XFER_BUF: the window the mode is written
;--- through (vch_wwin, at vch_win) and the one read through (vch_rwin,
;--- at vch_winr).  Most BIOSes have window A for both; some write
;--- through A and read through B.  CF if either is missing.
;--- Everything preserved.
vch_wins:
        push    eax
        push    ebx
        push    ecx
        mov     al,VWA_WRITE
        call    vch_window
        jc      vws_out
        mov     byte ptr [vch_wwin],bl
        mov     dword ptr [vch_win],ecx
        mov     al,VWA_READ
        call    vch_window
        jc      vws_out
        mov     byte ptr [vch_rwin],bl
        mov     dword ptr [vch_winr],ecx
vws_out:
        pop     ecx
        pop     ebx
        pop     eax
        ret

;--- vch_window - AL = VWA_READ or VWA_WRITE, 4F01h's block in XFER_BUF
;--- -> EBX = the first of the BIOS's two windows that is there and can
;--- do that (0 A, 1 B), ECX = where it is.  CF if neither: EBX and ECX
;--- lost.  A window starts in the adapter's segments and leaves room
;--- for 64K: A000h to B000h.  Everything else preserved.  VBANK.INC's
;--- too.
vch_window:
        push    edx
        xor     ebx,ebx                 ; window A, then B
vwn_next:
        mov     dl,byte ptr ds:[XFER_BUF+VMI_WINA+ebx]
        test    dl,1                    ; there
        jz      vwn_step
        test    dl,al
        jz      vwn_step
        movzx   ecx,word ptr ds:[XFER_BUF+VMI_WINASEG+ebx*2]
        cmp     ecx,0A000h
        jb      vwn_step
        cmp     ecx,0B000h
        ja      vwn_step
        shl     ecx,4
        pop     edx
        clc
        ret
vwn_step:
        inc     ebx
        cmp     ebx,2
        jb      vwn_next
        pop     edx
        stc
        ret

;=====================================================================
; vch_try - a packed mode is set; vch_win is the window written
;           through, vch_winr the one read through, and vch_pbank,
;           vch_pwin and vch_plin say where the proof's places are.
;           Prove that vch_base is the same memory.  vch_state is
;           VCS_GOOD or VCS_BAD afterwards, vch_how how the memory is
;           reached, vch_why what failed.  The bytes written are put
;           back, and the windows are left at bank 0 with the chip's
;           switch off.  Everything preserved.
;=====================================================================
vch_try:
        pushad
        mov     byte ptr [vch_state],VCS_BAD
        mov     byte ptr [vch_why],VCW_NOMAP
        mov     byte ptr [vch_pdone],0
        mov     ebx,dword ptr [vch_base]
        mov     ecx,dword ptr [vch_need]
        call    dword ptr ds:[IOS_MAPPHYS]
        jc      vty_out
        mov     edi,dword ptr [vch_base]

        ; the patterns, through the window
        mov     byte ptr [vch_why],VCW_NOBANK
        call    vty_put
        jc      vty_back

        ; as the BIOS left the chip
        mov     byte ptr [vch_how],VCA_ASIS
        mov     ebx,OFFSET vch_seen
        call    vty_look
        jnc     vty_write
        ; ...and with the chip's own switch
        mov     byte ptr [vch_why],VCW_DEAF
        pushfd
        cli
        call    vch_swon
        jc      vty_noswitch
        mov     byte ptr [vch_how],VCA_SWITCH
        mov     ebx,OFFSET vch_seen + VCP_PLACES * 4
        call    vty_look
        jc      vty_dark
        call    vty_lin
        call    vch_swoff
        popfd
        jmp     short vty_window
vty_dark:
        call    vch_swoff
vty_noswitch:
        popfd
        jmp     short vty_back
vty_write:
        call    vty_lin

        ; what went in that way, through the window
vty_window:
        mov     byte ptr [vch_why],VCW_MUTE
        mov     esi,OFFSET vch_plpat
        call    vty_hear
        jc      vty_back
        mov     byte ptr [vch_state],VCS_GOOD
        mov     byte ptr [vch_why],VCW_NONE
vty_back:
        call    vty_undo
vty_out:
        popad
        ret

;--- vty_put - each place's pattern written through the window and read
;--- back, then all of the places read again: so many places, not one.
;--- vch_pdone counts the places written on, for vty_undo.  CF if the
;--- window does not hold the patterns.  Everything preserved.
vty_put:
        push    eax
        push    ebx
        push    edx
        push    esi
        push    ebp
        xor     ebx,ebx
vpt_next:
        mov     edx,dword ptr [vch_pbank+ebx*4]
        call    vch_bank
        jc      vpt_out
        mov     esi,dword ptr [vch_pwin+ebx*4]
        mov     ebp,esi
        add     esi,dword ptr [vch_win]
        add     ebp,dword ptr [vch_winr]
        mov     eax,dword ptr ds:[ebp]
        mov     dword ptr [vch_pold+ebx*4],eax
        inc     byte ptr [vch_pdone]
        mov     eax,dword ptr [vch_pwpat+ebx*4]
        mov     dword ptr [esi],eax
        cmp     dword ptr ds:[ebp],eax
        jne     vpt_no
        inc     ebx
        cmp     bl,byte ptr [vch_pcount]
        jb      vpt_next
        mov     esi,OFFSET vch_pwpat
        call    vty_hear
        jmp     short vpt_out
vpt_no:
        stc
vpt_out:
        pop     ebp
        pop     esi
        pop     edx
        pop     ebx
        pop     eax
        ret

;--- vty_hear - ESI -> a pattern for each place.  Read the places
;--- through the window into the last of VCI_SEEN.  CF unless they
;--- hold the patterns.  Everything preserved.
vty_hear:
        push    eax
        push    ebx
        push    ecx
        push    edx
        push    ebp
        xor     ebx,ebx
        xor     ecx,ecx                 ; the places that differ
vhr_next:
        mov     edx,dword ptr [vch_pbank+ebx*4]
        call    vch_bank
        jc      vhr_out
        mov     ebp,dword ptr [vch_pwin+ebx*4]
        add     ebp,dword ptr [vch_winr]
        mov     eax,dword ptr ds:[ebp]
        mov     dword ptr [vch_seen+VCP_PLACES*8+ebx*4],eax
        cmp     eax,dword ptr [esi+ebx*4]
        je      vhr_step
        inc     ecx
vhr_step:
        inc     ebx
        cmp     bl,byte ptr [vch_pcount]
        jb      vhr_next
        neg     ecx                     ; CF if any differed
vhr_out:
        pop     ebp
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        ret

;--- vty_look - EDI = the card's memory, EBX -> a dword for each place
;--- to keep what is seen there in.  CF unless it shows the window's
;--- patterns.  Everything preserved.
vty_look:
        push    eax
        push    ecx
        push    edx
        push    esi
        xor     ecx,ecx
        xor     edx,edx                 ; the places that differ
vlk_next:
        mov     esi,dword ptr [vch_plin+ecx*4]
        mov     eax,dword ptr [edi+esi]
        mov     dword ptr [ebx+ecx*4],eax
        cmp     eax,dword ptr [vch_pwpat+ecx*4]
        je      vlk_step
        inc     edx
vlk_step:
        inc     ecx
        cmp     cl,byte ptr [vch_pcount]
        jb      vlk_next
        neg     edx                     ; CF if any differed
        pop     esi
        pop     edx
        pop     ecx
        pop     eax
        ret

;--- vty_lin - EDI = the card's memory: the second patterns written
;--- there, one at each place.  Everything preserved.
vty_lin:
        push    eax
        push    ecx
        push    esi
        xor     ecx,ecx
vln_next:
        mov     esi,dword ptr [vch_plin+ecx*4]
        mov     eax,dword ptr [vch_plpat+ecx*4]
        mov     dword ptr [edi+esi],eax
        inc     ecx
        cmp     cl,byte ptr [vch_pcount]
        jb      vln_next
        pop     esi
        pop     ecx
        pop     eax
        ret

;--- vty_undo - the screen's own bytes back under the patterns, the
;--- place written last first, so that the windows end at bank 0.
;--- Everything preserved.
vty_undo:
        push    eax
        push    ebx
        push    edx
        push    esi
        movzx   ebx,byte ptr [vch_pdone]
vun_next:
        or      ebx,ebx
        jz      vun_out
        dec     ebx
        mov     edx,dword ptr [vch_pbank+ebx*4]
        call    vch_bank
        jc      vun_next
        mov     esi,dword ptr [vch_pwin+ebx*4]
        add     esi,dword ptr [vch_win]
        mov     eax,dword ptr [vch_pold+ebx*4]
        mov     dword ptr [esi],eax
        jmp     short vun_next
vun_out:
        pop     esi
        pop     edx
        pop     ebx
        pop     eax
        ret

;--- vch_bank - EDX = where the proof's windows are to start, in their
;--- own steps.  CF if the BIOS will not.  Everything preserved.
vch_bank:
        push    eax
        push    ebx
        movzx   ebx,byte ptr [vch_wwin]
        call    vch_setwin
        jc      vbn_out
        cmp     bl,byte ptr [vch_rwin]
        je      vbn_out                 ; one window for both
        movzx   ebx,byte ptr [vch_rwin]
        call    vch_setwin
vbn_out:
        pop     ebx
        pop     eax
        ret

;--- vch_setwin - EBX = the window (0 A, 1 B), EDX = where it is to
;--- start, in the BIOS's steps: 4F05h.  CF if the BIOS will not.  EAX
;--- lost.  VBANK.INC's too.
vch_setwin:
        mov     eax,4F05h
        call    vbe_frame
        mov     dword ptr ds:[RMR_EBX],ebx      ; BH = 0: set
        mov     dword ptr ds:[RMR_EDX],edx
        call    vbe_int10
        ret

;=====================================================================
; vch_on  - a mode VBF_SET set through the card's memory is on the
;           screen: the chip's switch on, if this chip has one.
; vch_off - before the BIOS is asked for a mode, and before a DOS
;           program starts: the switch off again.
; Everything preserved but the flags.
;=====================================================================
vch_on:
        cmp     byte ptr [vch_lit],0
        jne     von_out
        call    vch_swon
von_out:
        ret

vch_off:
        cmp     byte ptr [vch_lit],0
        je      vof_out
        call    vch_swoff
vof_out:
        ret

;---------------------------------------------------------------------
; vch_swon  - the chip's switch on, as its maker has it.  CF if this
;             kind has none.  What the register held and the bits that
;             were not set in it before are kept for vch_swoff.
;             Everything else preserved.
; vch_swoff - and off: those bits taken out again.
;
; Interrupts are off for both, because an index port and its data port
; are two steps.  The index registers are left as they were found,
; because a program may be between writing one and using it.
;---------------------------------------------------------------------
vch_swon:
        pushfd
        cli
        call    vch_kon
        jc      vsn_none
        popfd
        clc
        ret
vsn_none:
        popfd
        stc
        ret

vch_swoff:
        pushfd
        cli
        call    vch_koff
        popfd
        ret

vch_kon:
        cmp     byte ptr [vch_kind],VCK_TRIDENT
        je      vtr_on
        cmp     byte ptr [vch_kind],VCK_CIRRUS
        je      vcl_on
        cmp     byte ptr [vch_kind],VCK_S3
        je      vs3_on
        stc
        ret

vch_koff:
        cmp     byte ptr [vch_kind],VCK_TRIDENT
        je      vtr_off
        cmp     byte ptr [vch_kind],VCK_CIRRUS
        je      vcl_off
        cmp     byte ptr [vch_kind],VCK_S3
        je      vs3_off
        ret

;--- vch_note - the switch is on: AL = its register as it reads now, AH
;--- = the switch's bits.  Keeps the reading for VBF_CHIP and the bits
;--- that vch_swon added for vch_less.  EAX lost.
vch_note:
        mov     byte ptr [vch_after],al
        and     al,ah
        mov     ah,byte ptr [vch_keep]
        not     ah
        and     al,ah
        mov     byte ptr [vch_bits],al
        mov     byte ptr [vch_lit],1
        ret

;--- vch_less - EDX = an index port, AL = the switch's register: the
;--- bits vch_swon added taken out of it.  -> AL = the register as it
;--- reads afterwards.  AH lost.
vch_less:
        push    ecx
        mov     cl,al
        call    vch_rd
        mov     ah,byte ptr [vch_bits]
        not     ah
        and     ah,al
        mov     al,cl
        call    vch_wr
        call    vch_rd
        pop     ecx
        ret

; TRIDENT.  CRTC 21h bit 5.  If the bit will not stay, the chip's
; registers are closed: reading sequencer 0Bh selects the new-mode
; set, in which 92h in sequencer 11h opens them, and that register
; goes back as it was afterwards.
vtr_on:
        pushad
        call    vch_crtc                ; EDX = the CRTC's index port
        in      al,dx
        mov     bl,al                   ; BL = the index as it was
        mov     al,TRI_LINEAR
        call    vch_rd
        mov     byte ptr [vch_keep],al
        mov     ah,al
        or      ah,20h
        mov     al,TRI_LINEAR
        call    vch_wr
        call    vch_rd
        test    al,20h
        jnz     vtn_done
        push    edx
        mov     edx,VGA_SEQIDX
        in      al,dx
        mov     bh,al                   ; BH = the sequencer's index
        mov     al,TRI_NEWMODE
        call    vch_rd
        mov     al,TRI_PROTECT
        call    vch_rd
        mov     cl,al                   ; CL = the protection as it was
        mov     ax,9200h + TRI_PROTECT
        call    vch_wr
        pop     edx
        mov     ah,byte ptr [vch_keep]
        or      ah,20h
        mov     al,TRI_LINEAR
        call    vch_wr
        push    edx
        mov     edx,VGA_SEQIDX
        mov     ah,cl
        mov     al,TRI_PROTECT
        call    vch_wr
        mov     al,bh
        out     dx,al
        pop     edx
vtn_done:
        mov     al,TRI_LINEAR
        call    vch_rd
        mov     ah,20h
        call    vch_note
        mov     al,bl
        out     dx,al
        popad
        clc
        ret

vtr_off:
        pushad
        call    vch_crtc
        in      al,dx
        mov     bl,al
        mov     al,TRI_LINEAR
        call    vch_less
        test    al,byte ptr [vch_bits]
        jz      vtf_done
        push    edx                     ; closed again since: open, write,
        mov     edx,VGA_SEQIDX          ; and put the protection back
        in      al,dx
        mov     bh,al
        mov     al,TRI_NEWMODE
        call    vch_rd
        mov     al,TRI_PROTECT
        call    vch_rd
        mov     cl,al
        mov     ax,9200h + TRI_PROTECT
        call    vch_wr
        pop     edx
        mov     al,TRI_LINEAR
        call    vch_less
        push    edx
        mov     edx,VGA_SEQIDX
        mov     ah,cl
        mov     al,TRI_PROTECT
        call    vch_wr
        mov     al,bh
        out     dx,al
        pop     edx
vtf_done:
        mov     al,bl
        out     dx,al
        mov     byte ptr [vch_lit],0
        popad
        ret

; CIRRUS.  Sequencer 07h bits 4 to 7, which on a PCI chip say only
; that the memory is to answer at its register's address.  12h in
; sequencer 06h opens the extended registers; it reads back 12h when
; they are open, and is closed again afterwards if it was found so.
vcl_on:
        pushad
        mov     edx,VGA_SEQIDX
        in      al,dx
        mov     bl,al
        mov     al,CIR_UNLOCK
        call    vch_rd
        mov     byte ptr [vch_lock],al
        mov     ax,1200h + CIR_UNLOCK
        call    vch_wr
        mov     al,CIR_LINEAR
        call    vch_rd
        mov     byte ptr [vch_keep],al
        mov     ah,al
        or      ah,0F0h
        mov     al,CIR_LINEAR
        call    vch_wr
        call    vch_rd
        mov     ah,0F0h
        call    vch_note
        mov     al,bl
        out     dx,al
        popad
        clc
        ret

vcl_off:
        pushad
        mov     edx,VGA_SEQIDX
        in      al,dx
        mov     bl,al
        mov     ax,1200h + CIR_UNLOCK
        call    vch_wr
        mov     al,CIR_LINEAR
        call    vch_less
        cmp     byte ptr [vch_lock],12h
        je      vcl_open
        mov     ax,0000h + CIR_UNLOCK
        call    vch_wr
vcl_open:
        mov     al,bl
        out     dx,al
        mov     byte ptr [vch_lit],0
        popad
        ret

; S3.  CRTC 58h: bit 4 is the switch, bits 0 and 1 the size of the
; window - both set is the largest, 4MB or more.  48h in CRTC 38h and
; A5h in CRTC 39h open the registers, and both go back as they were.
vs3_on:
        pushad
        call    vch_crtc
        in      al,dx
        mov     bl,al
        call    vs3_open                ; CL, CH = the two locks as found
        mov     al,S3_LINEAR
        call    vch_rd
        mov     byte ptr [vch_keep],al
        mov     ah,al
        or      ah,13h
        mov     al,S3_LINEAR
        call    vch_wr
        call    vch_rd
        mov     ah,13h
        call    vch_note
        call    vs3_shut
        mov     al,bl
        out     dx,al
        popad
        clc
        ret

vs3_off:
        pushad
        call    vch_crtc
        in      al,dx
        mov     bl,al
        call    vs3_open
        mov     al,S3_LINEAR
        call    vch_less
        call    vs3_shut
        mov     al,bl
        out     dx,al
        mov     byte ptr [vch_lit],0
        popad
        ret

;--- vs3_open - EDX = the CRTC's index port: the two lock registers
;--- opened, and CL and CH what they held.  vs3_shut - those put back.
vs3_open:
        mov     al,S3_UNLOCK1
        call    vch_rd
        mov     cl,al
        mov     al,S3_UNLOCK2
        call    vch_rd
        mov     ch,al
        mov     ax,4800h + S3_UNLOCK1
        call    vch_wr
        mov     ax,0A500h + S3_UNLOCK2
        call    vch_wr
        ret
vs3_shut:
        mov     ah,ch
        mov     al,S3_UNLOCK2
        call    vch_wr
        mov     ah,cl
        mov     al,S3_UNLOCK1
        call    vch_wr
        ret

;--- vch_crtc - EDX = the CRTC's index port: 3D4h, or 3B4h when the
;--- Miscellaneous Output register says the card is a mono one's.
vch_crtc:
        push    eax
        mov     edx,VGA_MISCRD
        in      al,dx
        mov     edx,3D4h
        test    al,1
        jnz     vcc_out
        mov     edx,3B4h
vcc_out:
        pop     eax
        ret

;--- vch_rd - EDX = an index port, AL = a register -> AL = what it
;--- holds.  vch_wr - and AH = what to put in it.  The index is left
;--- at that register; everything else preserved.
vch_rd:
        out     dx,al
        inc     edx
        in      al,dx
        dec     edx
        ret
vch_wr:
        out     dx,al
        inc     edx
        xchg    al,ah
        out     dx,al
        xchg    al,ah
        dec     edx
        ret

;=====================================================================
; vch_keepscr - the screen as it is, for vch_backscr to put back after
;               the proof's mode.  A mode a program set through VBF_SET
;               is vbe_cur; anything else is the BIOS's mode byte, its
;               rows and its cursors.  Everything preserved.
;=====================================================================
vch_keepscr:
        pushad
        mov     al,byte ptr ds:[BDA_VMODE]
        and     al,7Fh
        mov     byte ptr [vch_smode],al
        mov     al,byte ptr ds:[BDA_VROWS]
        inc     al
        mov     byte ptr [vch_srows],al
        mov     al,byte ptr ds:[BDA_VPAGE]
        mov     byte ptr [vch_spage],al
        mov     ax,word ptr ds:[BDA_CURSHAPE]
        mov     word ptr [vch_sshape],ax
        mov     esi,BDA_CURPOS
        mov     edi,OFFSET vch_scur
        mov     ecx,4
        rep     movsd
        popad
        ret

;=====================================================================
; vch_backscr - the screen vch_keepscr kept, with what was on it: the
;               mode sets here keep video memory.  Everything
;               preserved.
;=====================================================================
vch_backscr:
        pushad
        cmp     word ptr [vbe_cur],VBE_NONE
        je      vhb_bios
        movzx   ebx,word ptr [vbe_cur]  ; a program's mode, and SEL_VBE
        or      ebx,VBM_KEEP            ; over it as it was
        call    vbe_apply
        jnc     vhb_out
vhb_bios:
        mov     al,byte ptr [vch_smode]
        or      al,80h
        mov     ah,byte ptr [vch_srows]
        call    vbe_textset
        mov     esi,OFFSET vch_scur     ; the cursors: the BIOS's own
        mov     edi,BDA_CURPOS          ; account of them, and the one on
        mov     ecx,4                   ; the screen
        rep     movsd
        mov     eax,0200h
        call    vbe_frame
        movzx   eax,byte ptr [vch_spage]
        shl     eax,8
        mov     dword ptr ds:[RMR_EBX],eax
        movzx   ebx,byte ptr [vch_spage]
        and     ebx,7
        movzx   eax,word ptr [vch_scur+ebx*2]
        mov     dword ptr ds:[RMR_EDX],eax
        mov     al,10h
        call    dword ptr ds:[IOS_REALINT]
        mov     eax,0100h
        call    vbe_frame
        movzx   eax,word ptr [vch_sshape]
        mov     dword ptr ds:[RMR_ECX],eax
        mov     al,10h
        call    dword ptr ds:[IOS_REALINT]
vhb_out:
        popad
        ret

;=====================================================================
; VBF_CHIP - EDI -> VCI_LEN bytes: what vch_find found and what the
;            proof said of it.  Nothing is looked for that sets a mode
;            - but for a BIOS with no VBE on a card VTABLE.INC knows,
;            whose modes the first VBE call of a boot proves, this one
;            if it is the first.
;=====================================================================
vcq_go:
        mov     ecx,VCI_LEN
        call    cbuf_di
        jc      buf_deny
        call    vbe_ctl                 ; for vbe_mem64; no VBE is an
        call    dl_cppay                ; answer too.  (The font: as in
        jc      vcq_copy                ; vin_go.)
        call    vch_find
vcq_copy:
        mov     esi,OFFSET vch_state
        mov     edi,[ebp+F_EDI]
        mov     ecx,VCI_LEN / 4
        rep     movsd
        jmp     i21_ok
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; Data.  From vch_state on it is VBF_CHIP's block, in VCI_* order.
;=====================================================================
        ALIGN   4
vch_state   dd  VCS_UNKNOWN             ; VCI_STATE
vch_kind    dd  VCK_PLAIN               ; VCI_KIND
vch_pci     dd  0                       ; VCI_PCI: the card's address
vch_id      dd  0                       ; VCI_ID: device:vendor
vch_base    dd  0                       ; VCI_BASE: its memory
vch_size    dd  0                       ; VCI_SIZE
vch_how     dd  VCA_ASIS                ; VCI_HOW
vch_why     dd  VCW_NONE                ; VCI_WHY
vch_seen    dd  VCP_PLACES * 3 dup (0)  ; VCI_SEEN: the places as the BIOS
                                        ; left the chip, with the switch
                                        ; on, and through the window
                                        ; afterwards
vch_keep    db  0                       ; VCI_REG: the switch's register
vch_after   db  0                       ; ...and with the switch on
vch_lit     db  0                       ; 1: the switch is on now
vch_lock    db  0                       ; Cirrus: sequencer 06h as found
vch_tmode   dd  0                       ; VCI_MODE: the proof's mode
.ERRE ($ - vch_state) EQ VCI_LEN, <VBF_CHIP's block is VCI_LEN bytes>

vch_need    dd  0                       ; video memory, in bytes
vch_win     dd  0                       ; the proof's window, written
vch_winr    dd  0                       ; ...and read
vch_step    dd  0                       ; 64K in a window's steps
vch_pbank   dd  0, 0, 0                 ; the places: where the windows
                                        ; start,
vch_pwin    dd  0, 0, VCP_FAR - 4       ; the offset in the window,
vch_plin    dd  0, VCP_FAR, 0           ; ...and in the card's memory
vch_pwpat   dd  VCP_WIN0, VCP_WIN1, VCP_WIN2    ; written through the window
vch_plpat   dd  VCP_LIN0, VCP_LIN1, VCP_LIN2    ; ...and through the memory
vch_pold    dd  VCP_PLACES dup (0)      ; what the patterns stood on
vch_bits    db  0                       ; the bits vch_swon added
vch_tries   db  0                       ; modes the BIOS would not set
vch_pcount  db  VCP_PLACES              ; the places this chip is proved at
vch_pdone   db  0                       ; ...and those written on
vch_wwin    db  0                       ; which window is written: 0 A, 1 B
vch_rwin    db  0                       ; ...and which read
vch_scur    dw  8 dup (0)               ; vch_keepscr's: the cursors,
vch_sshape  dw  0                       ; the cursor's shape,
vch_smode   db  3                       ; the mode,
vch_srows   db  25                      ; its rows
vch_spage   db  0                       ; and the page shown
_DDATA  ENDS
_DOS    SEGMENT
