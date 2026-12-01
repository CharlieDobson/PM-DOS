;=====================================================================
; RMNET3.INC - more of the network redirector server (RMNET2.INC),
;              behind the stack slots
;
; Included from RMDOS.ASM after RMXOPEN.INC.  The code in front of the
; slots is pinned at RD_STKORG and full (RMSTK.INC), so what the server
; gains from 0.72 on is here, and RMNET2.INC's dispatch jumps to it.
;=====================================================================

;---------------------------------------------------------------------
; 110Eh SET ATTRIBUTES - the SDA's WFP_START names the file, and the new
; attributes are the word the client pushed before its INT 2Fh (RMNET.INC,
; net_call): above the interrupt's three words and the DS and ES
; n2_serve pushed.  The driver sets them on the server (REDIR_SETATTR)
; and answers 0, "file not found" or "access denied".  File Manager sets
; a file's attributes after it renames one; until 2026-11-26 the call was
; not served and the 4301h failed with "invalid function".  Done, AX is
; 4301h: DOS hands the caller what the redirector leaves in AX (fn43,
; RMFILE2.INC), and 4301h is what a program sees after it sets a file's
; attributes on a share of Microsoft's own redirector - a DOS box of
; WfW 3.11 on MS-DOS 6.22, measured 2026-12-01 - and what the kernel
; leaves on its own net letters.
;---------------------------------------------------------------------
n2_setattr:
        push    bp
        mov     bp,sp
        mov     ax,[bp+12]              ; BP ES DS IP CS FLAGS, then the word
        pop     bp
        call    n2_reqzero              ; keeps EAX
        mov     dword ptr [n2_req+NR_OP],REDIR_SETATTR
        mov     word ptr [n2_req+NR_ATTR],ax
        call    n2_setpath
        call    n2_do                           ; AX = why, on failure
        jc      n2_fail
        mov     ax,4301h
        jmp     n2_ok

;---------------------------------------------------------------------
; n2_crwhich - called by n2_open for 1117h: [n2_crdisp] = what the create
; is.  The client pushed the attribute in AL and, in AH, whether a file
; that is there is refused (5Bh, and 6Ch's "create it only if it is not
; there") rather than emptied (RMNET.INC, sc2_net).  Until 2026-11-26
; that byte was not read and every create emptied the file.  Under the
; call's return: n2_serve's ES and DS, the interrupt's IP CS FLAGS, and
; the word.  All registers kept.
;---------------------------------------------------------------------
n2_crwhich:
        push    bp
        mov     bp,sp
        mov     byte ptr [n2_crdisp],1          ; create or empty
        cmp     byte ptr [bp+15],0              ; BP ret ES DS IP CS FL, word's AH
        je      n2cw_out
        mov     byte ptr [n2_crdisp],3          ; a new file only (REDIR.H)
n2cw_out:
        pop     bp
        ret

;---------------------------------------------------------------------
; n2_uncapi - INT 2Fh AX=PMN_API, BX=PMN_SIG (RMINFO.INC): which share a
; NET USE letter is, for PMNET.DRV, the Windows network driver that shows
; the kernel's letters as network connections (0.72).  DL = the drive,
; 0 = A; ES:DI -> PMN_NAMELEN bytes.  -> BX = PMN_ANS, and AX = 0 with
; "\server\share" there; AX = 15 for a letter that is not one of the
; kernel's NET USE letters; AX = 21 while n2_req is out for another VM
; (ask again).  BX anything else: not this call, nothing touched.
; Windows for Workgroups' own redirector answers DOS's 5F02h list itself
; and never passes it on, so the driver asks here.  CX, DX, SI, DI, DS
; and ES kept.
;---------------------------------------------------------------------
n2_uncapi:
        cmp     bx,PMN_SIG
        jne     nua_ret
        sti
        cld
        push    ds
        push    cx
        push    dx
        push    si
        push    di
        push    cs
        pop     ds
        mov     ax,21                           ; busy: ask again
        cmp     byte ptr [n2_busy],0
        jne     nua_out
        mov     ax,15                           ; not a NET USE letter
        cmp     dl,RMX_NROWS
        jae     nua_out
        movzx   ecx,dl
        bt      dword ptr [rd_netmap],ecx
        jnc     nua_out
        mov     [n2_letter],dl
        call    n2_reqzero
        mov     dword ptr [n2_req+NR_OP],REDIR_UNC
        call    n2_do
        mov     ax,15                           ; (MOV: the carry stays)
        jc      nua_out
        mov     si,OFFSET n2_req + NR_PATH      ; ASCIIZ, cut to the buffer
        mov     cx,PMN_NAMELEN - 1
nua_copy:
        lodsb
        or      al,al
        jz      nua_end
        stosb
        loop    nua_copy
nua_end:
        mov     byte ptr es:[di],0
        xor     ax,ax
nua_out:
        mov     bx,PMN_ANS
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     ds
nua_ret:
        iret
