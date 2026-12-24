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
; new or replaced file is open in BL's mode, as MS-DOS opens it: its
; sharing is what another open of it is judged by (RMSHARE.INC), and
; until 2026-12-13 it was read and write, compatibility, whatever BL
; said (rd_crmode).  A redirector's create was that until 2026-12-24
; (sc2_net).
;
; ONLY AN OPEN LOOKS AT BL (rd_okmode at f6C_open), as MS-DOS checks
; the mode in DOS_Open alone and its creates take BL as it is (DOS4SRC
; dos\file.asm, $Extended_Open: $CreateNewFile and $Creat; dos\
; create.asm, Set_EXT_mode ORs BL into the new entry's mode).  MS-DOS
; 6.22 measured, in a WfW box and at the prompt (RM66.TXT R4.2): a
; create or replace with BL 03h or 70h makes or empties the file; the
; handle reads and writes with access 3, reads and refuses a write (5)
; with 70h (access 0); under WfW a second open of the file is judged as
; beside a compatibility open (3D00h works, 3D42h is 5).  The open
; actions - DL 01h, and 11h of a missing name - say 12, as 3Dh.  Until
; 2026-12-24 this box said 12 to every 6Ch with such a BL.
;
; UNTIL 2026-11-26 THIS ANSWERED "INVALID FUNCTION", and Windows' File
; Manager makes every copy's destination with 6C00h (DX = 0012h, replace
; or create): every copy in File Manager onto a drive this DOS serves -
; a NET USE letter, or C: with 32-bit file access off - stopped with
; "File Manager cannot create or replace ...: Invalid MS-DOS function".
;=====================================================================
fn6C:
        movzx   ax,byte ptr [bp+F_BX]
        mov     [rd_crmode],ax          ; sub_create's mode, for this call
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
        call    rd_okmode               ; access 3, sharing 5-7: 12
        jc      f6C_fail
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
        ; Replace it only if it is there.  Opening it in BL's mode says
        ; whether it is, and whether its other opens let it be (it was
        ; opened for reading, compatibility mode: a deny-write read,
        ; which another's deny-none write would refuse) - and that
        ; handle goes again.
        mov     ax,[rd_crmode]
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
        mov     word ptr [rd_crmode],2  ; 3Ch's again (and rs_abandon's)
        jmp     i21_ok
f6C_func:
        mov     ax,ERR_FUNC
f6C_fail:
        mov     word ptr [rd_crmode],2
        jmp     i21_failmk              ; 82 is 5 (RMDOS.ASM)

f6c_act     db  0                       ; DL, the action, while it is used

;---------------------------------------------------------------------
; rd_okmode - 3Dh's and 6Ch's open: AL = the mode a program gave -> CF and
; AX = 12, "invalid access code", when its access (bits 0-3) is 3 to 15
; or its sharing 5, 6 or 7, as MS-DOS 6.22 refuses them on a disk and
; under Windows for Workgroups on a share (the kernel's f3D_deny and
; om_badshare, INT21.INC, say what was measured; DOS4SRC dos\open.asm,
; Check_Access_AX, refuses an access past 2 in AL's low nibble).  Until
; 2026-12-13 a disk here opened all of them - 3D03h, and 3D50h to 3D72h
; as if they were 3D00h to 3D02h - and 6Ch never looked at BL's
; sharing.  Until 2026-12-24 3D04h to 3D0Fh opened as 3D00h to 3D07h,
; where MS-DOS 6.22 says 12 on a disk and in a box, and the server or
; the redirector 12 on a share (BL6C, measured).  AX kept otherwise.
; A FULL TABLE IS 4 BEFORE A BAD MODE IS 12 (so_room), as MS-DOS takes
; the entries before it looks at the mode (DOS4SRC dos\file.asm,
; AccessFile, then dos\open.asm, DOS_Open: Check_Access_AX).  MS-DOS
; 6.22 answers 3D03h, 3D70h and 6Ch with BL 03h or 70h with 4 when the
; table is full, in a WfW box and at the prompt (measured, RM66.TXT
; R3.3); the box said 12 until 2026-12-24.
;---------------------------------------------------------------------
rd_okmode:
        push    ax
        and     al,0Fh
        cmp     al,3                    ; the access: 0-2
        pop     ax
        jnc     rom_bad
        push    ax
        and     al,70h
        cmp     al,50h                  ; CF: the sharing is 0-4
        pop     ax                      ; (POP and CMC keep the rest)
        cmc
        jnc     rom_ok
rom_bad:
        mov     ax,ERR_BADACCESS        ; 12, or 4 when the caller's handle
        call    so_room                 ; table or the file table is full
        stc
rom_ok:
        ret

;---------------------------------------------------------------------
; so_room - sub_open's and sub_create's, before the name is looked at:
; CF and AX = 4 if the caller's handle table or the file table has no
; free entry, as MS-DOS takes both before the path (DOS4SRC dos\
; file.asm, AccessFile: SFNFree, JFNFree, then TransPath).  Nothing is
; held: the entry sft_alloc gives is free again at once, and a pool
; entry goes back at the call's end (sft_pub, RMSHARE.INC).  Until
; 2026-12-23 a full table was found after the name: 3Dh and 6Ch of a
; missing name said 2 where MS-DOS 6.22 says 4, and 5Ah, 5Bh, a 6Ch
; create and FCB 16h made the file and then said 4 (KC61.TXT S8).  All
; else kept, and AX too when there is room.
;---------------------------------------------------------------------
so_room:
        push    bx
        push    si
        push    ax
        call    jft_alloc               ; -> BX, nothing taken
        jc      sor_full
        call    sft_alloc               ; -> SI, taken...
        jc      sor_full
        and     word ptr [si+SFT_REF],0 ; ...and free again (NC)
sor_full:
        pop     ax
        jnc     sor_out
        mov     ax,ERR_NOHANDLES
sor_out:
        pop     si
        pop     bx
        ret
