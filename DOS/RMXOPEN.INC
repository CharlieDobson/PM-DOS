;=====================================================================
; RMXOPEN.INC - 6Ch, the extended open
;
; Included from RMDOS.ASM BEHIND the stack slots, after RMBRG.INC,
; because that is where the room is: the code in front of the slots is
; pinned at RD_STKORG and full (RMSTK.INC).  Nothing here cares where
; it is - the i21 table names fn6C by its offset.
;=====================================================================

;--- 6Ch the extended open, which says WHICH of create and open
;--- happened - the one thing 3Ch and 3Dh cannot say between them.
;
; DS:SI the name, BL the access and sharing mode (BH's two flags - no
; INT 24h, commit every write - are not kept), CX the attributes of a
; new file, DL what to do: its low four bits for a file that is there
; (0 fail, 1 open it, 2 replace it), its high four for one that is not
; (0 fail, 1 create it).  AX = the handle and CX what was done: 1
; opened, 2 created, 3 replaced.  It is 3Dh's and 3Ch's own halves
; (sub_open, sub_create), so a redirector's drive goes their way.  A
; new or replaced file is open for reading and writing, as 3Ch's is.
;
; UNTIL 2026-11-26 THIS ANSWERED "INVALID FUNCTION", and Windows' File
; Manager makes every copy's destination with 6C00h (DX = 0012h, replace
; or create): every copy in File Manager onto a drive this DOS serves -
; a NET USE letter, or C: with 32-bit file access off - stopped with
; "File Manager cannot create or replace ...: Invalid MS-DOS function".
;=====================================================================
fn6C:
        mov     es,[bp+F_DS]
        mov     si,[bp+F_SI]
        mov     ax,[bp+F_CX]
        mov     [rd_crattr],al
        mov     al,byte ptr [bp+F_DX]
        mov     [f6c_act],al
        call    dev_name                ; a device is opened, whatever DL
        jnc     f6C_open                ; says, as MS-DOS opens it
        mov     al,[f6c_act]
        and     al,0Fh
        cmp     al,1
        je      f6C_open
        cmp     al,2
        je      f6C_replace
        or      al,al
        jnz     f6C_func                ; 3 to 0Fh: no such action
        test    byte ptr [f6c_act],10h  ; 0: only a new file will do -
        jz      f6C_func                ; and 00h asks for nothing at all
f6C_new:
        mov     byte ptr [rd_crnew],1   ; ERR_EXISTS if it is there
        call    sub_create
        jc      f6C_fail
        mov     cx,2                    ; created
        jmp     short f6C_done

f6C_open:
        mov     ax,[bp+F_BX]
        xor     ah,ah
        call    sub_open                ; keeps ES:SI
        jnc     f6C_opened
        cmp     ax,ERR_NOFILE
        jne     f6C_fail
        test    byte ptr [f6c_act],10h  ; not there: is a new one wanted?
        jnz     f6C_new
        jmp     short f6C_fail
f6C_opened:
        mov     cx,1                    ; opened
        jmp     short f6C_done

f6C_replace:
        test    byte ptr [f6c_act],10h
        jnz     f6C_rnew
        ; Replace it only if it is there.  Opening it for reading says
        ; whether it is, and that handle goes again.
        xor     ax,ax
        call    sub_open
        jc      f6C_fail
        call    sft_get                 ; BX -> SI, the entry to let go
        jc      f6C_fail
        call    sub_close
        jmp     short f6C_trunc
f6C_rnew:
        mov     byte ptr [rd_crnew],1   ; a new file first, and if it is
        call    sub_create              ; there after all, the old one
        jnc     f6C_new2                ; truncated
        cmp     ax,ERR_EXISTS
        jne     f6C_fail
f6C_trunc:
        mov     es,[bp+F_DS]
        mov     si,[bp+F_SI]
        mov     byte ptr [rd_crnew],0
        call    sub_create
        jc      f6C_fail
        mov     cx,3                    ; replaced
        jmp     short f6C_done
f6C_new2:
        mov     cx,2
f6C_done:
        mov     [bp+F_AX],bx
        mov     [bp+F_CX],cx
        jmp     i21_ok
f6C_func:
        mov     ax,ERR_FUNC
f6C_fail:
        jmp     i21_fail

f6c_act     db  0                       ; DL, the action, while it is used
