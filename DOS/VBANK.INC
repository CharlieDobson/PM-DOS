;=====================================================================
; VBANK.INC - a VBE mode with no linear frame buffer: the BIOS's window,
;             and the kernel's copy through it
;
; A CARD ON THE ISA OR THE VESA LOCAL BUS HAS NO MEMORY OF ITS OWN TO
; MAP - VCHIP.INC is for a PCI card's - and a VBE 1.2 BIOS names none.
; Its 256-color modes are reached 64K at a time through a window at
; A0000h, which the BIOS moves (4F05h).  A native program can reach
; neither the window nor the BIOS.  So the kernel copies for it:
;
;   VBF_SET without VBM_LFB sets such a mode as the BIOS has it.  No
;   selector comes back: SEL_VBE is empty.
;
;   VBF_PUT copies runs of bytes from the program's memory to where
;   they belong in video memory, moving the window as it goes.
;
; VBF_MODE says which modes can be had this way: VMK_BANKED in the
; block's VMI_KERNEL, which is the kernel's and not the BIOS's.
;
; THE WINDOW IS MOVED BY THE BIOS, and every move is a trip to real
; mode.  So a program hands over many runs in one call (VBK_MAXRUNS) -
; a picture's changed lines, top to bottom - and the moves are one for
; each 64K they span, not one for each line.
;
; WHERE THE WINDOW IS, IS NOT REMEMBERED FROM ONE CALL TO THE NEXT.
; Anything that reached the BIOS in between may have moved it - text
; written to the screen, a DOS program run - and nothing tells the
; kernel so.  The first run of every call moves it.
;
; EVERY RUN IS CHECKED BEFORE ANY IS DRAWN: all of it inside the
; program's slot, all of it inside one screen of the mode.  One screen
; and not all of video memory, because a BIOS's window does not reach
; all of it in every mode (Cirrus's steps of 4K count to 1MB).  The
; list is copied into the kernel first (vbk_list) and read from there,
; so that what was checked is what is drawn whatever becomes of the
; program's copy meanwhile.
;
; THE WINDOW WRITTEN THROUGH is the first of the BIOS's two that can
; be written (vch_window): A, nearly always.  Nothing is read.  It is
; moved a window-full at a time: as many of the BIOS's steps as fit in
; the window, which for steps of 64K or of 4K is 64K.
;
; A BIOS WITH NO VBE has no 4F05h to move it with.  For the chips
; VTABLE.INC knows, the modes are the maker's own and the window is
; moved by the chip's own register (vbk_move); the rest is the same.
;
; Included by DOSMAIN.ASM after VCHIP.INC, whose routines it calls.
;=====================================================================

; A mode's window, as vbk_fits reads it out of 4F01h's block
VBK_WIN         EQU     00h             ; dd - which window: 0 A, 1 B
VBK_AT          EQU     04h             ; dd - where it is
VBK_UNIT        EQU     08h             ; dd - the bytes it is moved by
VBK_MULT        EQU     0Ch             ; dd - ...and the BIOS's steps in that
VBK_BYTES       EQU     10h             ; dd - one screen
VBK_PITCH       EQU     14h             ; dd - bytes per scan line
VBK_LEN         EQU     18h

;---------------------------------------------------------------------
; vbk_fits - the 4F01h block in XFER_BUF: CF clear if the mode can be
;            had through the BIOS's window - a graphics mode the
;            hardware can show, packed or direct, of eight bits a pixel
;            or more, with a window that can be written and a screen
;            that fits in video memory.  What vbk_take wants of the
;            block is kept (vbk_next).  Everything preserved.
;
; Video memory of 0 is memory not told, and nothing is held against
; the mode: VBE 1.0 had no such field, there are later BIOSes that
; leave it 0 all the same, and VTABLE.INC's block has 0 because the
; proof there is of each mode and not of how much memory there is.
;---------------------------------------------------------------------
vbk_fits:
        pushad
        call    vch_fits
        jc      vbf_no
        test    word ptr ds:[XFER_BUF+VMI_ATTR],VMA_NOWIN
        jnz     vbf_no
        mov     al,VWA_WRITE
        call    vch_window              ; EBX = the window, ECX = where
        jc      vbf_no
        mov     dword ptr [vbk_next+VBK_WIN],ebx
        mov     dword ptr [vbk_next+VBK_AT],ecx
        movzx   esi,word ptr ds:[XFER_BUF+VMI_GRAN]
        movzx   eax,word ptr ds:[XFER_BUF+VMI_WINSIZE]
        or      esi,esi
        jz      vbf_no
        xor     edx,edx
        div     esi                     ; EAX = the steps in a window
        or      eax,eax
        jz      vbf_no                  ; steps larger than the window
        mov     dword ptr [vbk_next+VBK_MULT],eax
        imul    eax,esi
        shl     eax,10                  ; ...and those steps in bytes
        mov     dword ptr [vbk_next+VBK_UNIT],eax
        add     eax,ecx
        cmp     eax,0C0000h             ; all of it the adapter's
        ja      vbf_no
        movzx   eax,word ptr ds:[XFER_BUF+VMI_PITCH]
        mov     dword ptr [vbk_next+VBK_PITCH],eax
        movzx   edx,word ptr ds:[XFER_BUF+VMI_YRES]
        imul    eax,edx                 ; one screen
        movzx   edx,word ptr [vbe_mem64]
        or      edx,edx
        jz      vbf_sized               ; not told
        shl     edx,16
        cmp     eax,edx
        ja      vbf_no
vbf_sized:
        mov     dword ptr [vbk_next+VBK_BYTES],eax
        popad
        clc
        ret
vbf_no:
        popad
        stc
        ret

;---------------------------------------------------------------------
; vbk_take - the mode vbk_fits last passed has been set: it is the one
;            VBF_PUT draws in.  -> ECX = the bytes of one screen, EDX =
;            bytes per scan line.  Everything else preserved.
;---------------------------------------------------------------------
vbk_take:
        push    esi
        push    edi
        mov     esi,OFFSET vbk_next
        mov     edi,OFFSET vbk_live
        mov     ecx,VBK_LEN / 4
        cld
        rep     movsd
        mov     byte ptr [vbk_on],1
        mov     ecx,dword ptr [vbk_live+VBK_BYTES]
        mov     edx,dword ptr [vbk_live+VBK_PITCH]
        pop     edi
        pop     esi
        ret

;---------------------------------------------------------------------
; VBF_PUT - ESI -> ECX runs of VBR_LEN bytes: where in video memory,
;           how many bytes, and where they are in the program's memory.
;           For a mode VBF_SET set without VBM_LFB.
;---------------------------------------------------------------------
vbp_go:
        mov     ax,ERR_VBEFAIL
        cmp     byte ptr [vbk_on],0
        je      i21_fail                        ; no such mode on the screen
        mov     ecx,[ebp+F_ECX]
        or      ecx,ecx
        jz      i21_ok
        mov     ax,ERR_BADDATA
        cmp     ecx,VBK_MAXRUNS
        ja      i21_fail
        imul    ecx,VBR_LEN
        call    cbuf_si
        jc      buf_deny
        mov     esi,[ebp+F_ESI]                 ; the list, into the kernel
        mov     edi,OFFSET vbk_list
        shr     ecx,2
        cld
        rep     movsd

        ; every run, before any of them is drawn; and where its bytes
        ; are becomes an address of the kernel's
        mov     esi,OFFSET vbk_list
        mov     edx,[ebp+F_ECX]
vbp_check:
        mov     eax,dword ptr [esi+VBR_AT]
        mov     ecx,dword ptr [esi+VBR_BYTES]
        add     eax,ecx
        jc      vbp_bad
        cmp     eax,dword ptr [vbk_live+VBK_BYTES]
        ja      vbp_bad
        mov     eax,dword ptr [esi+VBR_FROM]    ; the program's pointer
        add     eax,[r3_base]
        jc      buf_deny
        call    r3_inslot
        jc      buf_deny
        mov     dword ptr [esi+VBR_FROM],eax
        add     esi,VBR_LEN
        dec     edx
        jnz     vbp_check

        ; ...and then the copying, from wherever the window is now
        mov     dword ptr [vbk_cur],-1
        mov     ebx,OFFSET vbk_list
        mov     edx,[ebp+F_ECX]
vbp_run:
        mov     eax,dword ptr [ebx+VBR_AT]
        mov     ecx,dword ptr [ebx+VBR_BYTES]
        mov     esi,dword ptr [ebx+VBR_FROM]
        call    vbk_copy
        mov     ax,ERR_VBEFAIL
        jc      i21_fail
        add     ebx,VBR_LEN
        dec     edx
        jnz     vbp_run
        call    vtb_rest                        ; VTABLE.INC: its bank is
        jmp     i21_ok                          ; not left where it got to
vbp_bad:
        mov     ax,ERR_BADDATA
        jmp     i21_fail

;---------------------------------------------------------------------
; vbk_copy - EAX = where in video memory, ESI -> the bytes, ECX = how
;            many.  CF if the BIOS would not move the window.  EAX,
;            ECX, ESI and EDI lost.
;---------------------------------------------------------------------
vbk_copy:
        push    ebx
        push    edx
        cld
vbc_next:
        or      ecx,ecx
        jz      vbc_done
        push    eax
        xor     edx,edx
        div     dword ptr [vbk_live+VBK_UNIT]   ; EAX = the window-full,
                                                ; EDX = where in it
        imul    eax,dword ptr [vbk_live+VBK_MULT]       ; in the BIOS's steps
        cmp     eax,dword ptr [vbk_cur]
        je      vbc_there
        call    vbk_move
        jc      vbc_fail
vbc_there:
        mov     edi,dword ptr [vbk_live+VBK_AT]
        add     edi,edx
        mov     ebx,dword ptr [vbk_live+VBK_UNIT]
        sub     ebx,edx                 ; what is left of this window-full
        cmp     ebx,ecx
        jbe     vbc_part
        mov     ebx,ecx
vbc_part:
        pop     eax
        add     eax,ebx
        sub     ecx,ebx
        push    ecx
        mov     ecx,ebx
        shr     ecx,2
        rep     movsd
        mov     ecx,ebx
        and     ecx,3
        rep     movsb
        pop     ecx
        jmp     vbc_next
vbc_done:
        pop     edx
        pop     ebx
        clc
        ret
vbc_fail:
        pop     eax
        pop     edx
        pop     ebx
        stc
        ret

;--- vbk_move - EAX = where the window is to start, in the BIOS's
;--- steps.  CF if the BIOS will not; vbk_cur is where the window is
;--- afterwards, or -1.  Everything preserved.  With no VBE in the
;--- BIOS the steps are banks, and the chip's own register moves it
;--- (VTABLE.INC), which cannot say no.
vbk_move:
        push    eax
        push    ebx
        push    edx
        mov     dword ptr [vbk_cur],-1
        mov     edx,eax
        cmp     dword ptr [vtb_chip],0
        je      vbm_bios
        call    vtb_bank
        clc
        jmp     short vbm_there
vbm_bios:
        mov     ebx,dword ptr [vbk_live+VBK_WIN]
        call    vch_setwin              ; EAX lost
        jc      vbm_out
vbm_there:
        mov     dword ptr [vbk_cur],edx
vbm_out:
        pop     edx
        pop     ebx
        pop     eax
        ret
_DOS    ENDS
_DDATA  SEGMENT

;=====================================================================
; Data.
;=====================================================================
        ALIGN   4
        .ERRE   (VBR_LEN AND 3) EQ 0    ; vbp_go copies the list in dwords
vbk_list    db  VBK_MAXRUNS * VBR_LEN dup (0)   ; VBF_PUT's runs, checked
vbk_live    db  VBK_LEN dup (0)         ; the mode VBF_PUT draws in
vbk_next    db  VBK_LEN dup (0)         ; the mode vbk_fits last passed
vbk_cur     dd  -1                      ; where the window is: the BIOS's
                                        ; steps, or -1 for not known
vbk_on      db  0                       ; 1: a mode set without VBM_LFB is
                                        ; on the screen
_DDATA  ENDS
_DOS    SEGMENT
