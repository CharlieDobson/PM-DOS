;=====================================================================
; CLIP.INC - the clipboard
;
; What one program copies, the next one pastes.  PM-DOS runs one
; program at a time and a program's memory goes when the program does,
; so what was copied is kept here: in blocks of the arena that belong
; to nobody, taken from the top down, out of a growing slot's way.
;
; THE SAME THING CAN BE HELD IN UP TO FOUR FORMATS AT ONCE, which is
; how a program leaves both the plain text anybody can paste and a
; form of its own that loses nothing.  A format is a number:
;
;   1  CLIP_TEXT   text in the machine's code page, each line ending
;                  CR LF.  Its length is the block's: there is no zero
;                  at the end
;   the others     Windows' numbers where Windows has one (2 is a
;                  bitmap), and above 7FFFh whatever programs agree on.
;                  The kernel does not look inside
;
; Two ways in, and one clipboard behind both:
;
;   21h/F1h AL=2Fh   a native program's (fF1_clip)
;   INT 2Fh AH=17h   a DOS program's: the calls a DOS program in a
;                    window under Windows uses for Windows' clipboard
;                    (clip_int2F).  A program written for those finds
;                    the same thing here
;
; A PUT THAT FAILS LEAVES WHAT WAS THERE.  The new block is taken first
; and the old one freed after it, so with no memory for the new copy
; the old one is still the clipboard's.
;
; clip_serial counts every change.  A program that keeps its own copy
; of what it put compares the count with the one it was given then,
; and knows whether somebody else has copied since.
;
; Included by DOSMAIN.ASM, after VDM.INC (vdm_ctx).
;=====================================================================

CLIP_NFMT       EQU     4               ; formats held at once
CLIP_MAX        EQU     1000000h        ; 16 MB in one format
CLIP_BOXTOP     EQU     110000h         ; one past the last byte a DOS
                                        ; program can name: FFFF:FFFF

;---------------------------------------------------------------------
; clip_find - EBX = a format -> EDX = its entry, CF if it is not held.
;             With EBX = 0, an entry that holds nothing.  Only EDX is
;             changed.
;---------------------------------------------------------------------
clip_find:
        xor     edx,edx
cfd_lp:
        cmp     dword ptr [clip_fmt+edx*4],ebx
        je      cfd_found
        inc     edx
        cmp     edx,CLIP_NFMT
        jb      cfd_lp
        stc
        ret
cfd_found:
        clc
        ret

;---------------------------------------------------------------------
; clip_size - EBX = a format -> EAX = the bytes held in it, 0 for none.
;             With EBX = 0, how many formats are held.  Only EAX is
;             changed.
;---------------------------------------------------------------------
clip_size:
        push    edx
        or      ebx,ebx
        jz      csz_count
        xor     eax,eax
        call    clip_find
        jc      csz_out
        mov     eax,dword ptr [clip_len+edx*4]
csz_out:
        pop     edx
        ret
csz_count:
        xor     eax,eax
        xor     edx,edx
csz_lp:
        cmp     dword ptr [clip_fmt+edx*4],0
        je      csz_next
        inc     eax
csz_next:
        inc     edx
        cmp     edx,CLIP_NFMT
        jb      csz_lp
        pop     edx
        ret

;---------------------------------------------------------------------
; clip_put - EBX = a format, ESI -> ECX bytes, which the caller has
;            checked can be read.  CF clear: held, in place of whatever
;            was held in that format.  CF set: EAX = ERR_BADDATA for no
;            format, no bytes or more than CLIP_MAX of them, ERR_NOMEM
;            for no memory or a fifth format - and nothing is changed.
;            Everything else kept.
;
; clip_set - the same, and once the bytes are held every other format
;            goes.  There is always an entry for the bytes then, so a
;            fifth format is no reason to fail.
;---------------------------------------------------------------------
clip_set:
        mov     byte ptr [clip_alone],1
        jmp     short clpt_in
clip_put:
        mov     byte ptr [clip_alone],0
clpt_in:
        pushad
        or      ebx,ebx
        jz      clpt_bad
        or      ecx,ecx
        jz      clpt_bad
        cmp     ecx,CLIP_MAX
        ja      clpt_bad
        call    clip_find               ; the entry this format has...
        jnc     clpt_entry
        push    ebx
        xor     ebx,ebx
        call    clip_find               ; ...or one that holds nothing
        pop     ebx
        jnc     clpt_entry
        cmp     byte ptr [clip_alone],0
        je      clpt_nomem
        xor     edx,edx                 ; ...or, all of them going, any
clpt_entry:
        mov     edi,edx                 ; EDI = the entry
        push    ebx
        push    dword ptr [alloc_strat]
        mov     dword ptr [alloc_strat],AF_LAST
        mov     ebx,ecx
        call    arena_sysalloc          ; the kernel's: it outlives the program
        pop     dword ptr [alloc_strat] ; (a POP to memory keeps the carry)
        pop     ebx
        jc      clpt_nomem
        mov     edx,dword ptr [clip_ptr+edi*4]  ; what was there before
        mov     dword ptr [clip_fmt+edi*4],ebx
        mov     dword ptr [clip_ptr+edi*4],eax
        mov     dword ptr [clip_len+edi*4],ecx
        or      edx,edx
        jz      clpt_copy
        call    arena_free
clpt_copy:
        mov     edi,eax
        cld
        mov     edx,ecx
        shr     ecx,2
        rep     movsd
        mov     ecx,edx
        and     ecx,3
        rep     movsb
        inc     dword ptr [clip_serial]
        cmp     byte ptr [clip_alone],0
        je      clpt_done
        call    clip_only               ; EBX is still the format
clpt_done:
        popad
        clc
        ret
clpt_bad:
        popad
        mov     eax,ERR_BADDATA
        stc
        ret
clpt_nomem:
        popad
        mov     eax,ERR_NOMEM
        stc
        ret

;---------------------------------------------------------------------
; clip_get - EBX = a format, EDI -> room for ECX bytes, which the
;            caller has checked can be written -> EAX = the bytes
;            copied, EDX = the bytes held; both 0 if the format is not
;            held.  Everything else kept.
;---------------------------------------------------------------------
clip_get:
        push    ecx
        push    esi
        push    edi
        or      ebx,ebx
        jz      cgt_none
        call    clip_find
        jc      cgt_none
        mov     esi,dword ptr [clip_ptr+edx*4]
        mov     edx,dword ptr [clip_len+edx*4]
        cmp     ecx,edx
        jbe     cgt_room
        mov     ecx,edx
cgt_room:
        mov     eax,ecx
        cld
        rep     movsb
        jmp     short cgt_out
cgt_none:
        xor     eax,eax
        xor     edx,edx
cgt_out:
        pop     edi
        pop     esi
        pop     ecx
        ret

;---------------------------------------------------------------------
; clip_only - EBX = a format: every other format goes.  The change is
;             not counted: the put this follows was.  All registers
;             kept.
;---------------------------------------------------------------------
clip_only:
        pushad
        xor     ecx,ecx
clon_lp:
        cmp     dword ptr [clip_fmt+ecx*4],ebx
        je      clon_next
        mov     edx,dword ptr [clip_ptr+ecx*4]
        or      edx,edx
        jz      clon_next
        call    arena_free
        xor     eax,eax
        mov     dword ptr [clip_fmt+ecx*4],eax
        mov     dword ptr [clip_ptr+ecx*4],eax
        mov     dword ptr [clip_len+ecx*4],eax
clon_next:
        inc     ecx
        cmp     ecx,CLIP_NFMT
        jb      clon_lp
        popad
        ret

;---------------------------------------------------------------------
; clip_empty - nothing is held any more.  All registers kept.
;---------------------------------------------------------------------
clip_empty:
        pushad
        xor     ecx,ecx
clem_lp:
        mov     edx,dword ptr [clip_ptr+ecx*4]
        or      edx,edx
        jz      clem_next
        call    arena_free
clem_next:
        xor     eax,eax
        mov     dword ptr [clip_fmt+ecx*4],eax
        mov     dword ptr [clip_ptr+ecx*4],eax
        mov     dword ptr [clip_len+ecx*4],eax
        inc     ecx
        cmp     ecx,CLIP_NFMT
        jb      clem_lp
        inc     dword ptr [clip_serial]
        popad
        ret

;=====================================================================
; fF1_clip - 21h/F1h AL=2Fh, the clipboard for a native program.  Bits
;            16-23 of EAX say what, BX is always the format:
;
;   CLF_ASK    -> EAX = the bytes held in format BX, 0 for none (with
;              BX = 0: how many formats are held), EDX = the count of
;              changes
;   CLF_PUT    ESI -> ECX bytes: held in format BX from now on.  CF and
;              AX = ERR_BADDATA, ERR_NOMEM or ERR_ACCESS: not held, and
;              what was there still is
;   CLF_GET    EDI -> room for ECX bytes -> EAX = the bytes copied
;              there, EDX = the bytes held
;   CLF_EMPTY  every format goes
;   CLF_SET    as CLF_PUT, and once the bytes are held every other
;              format goes: the clipboard is this and nothing else,
;              so a fifth format is no reason for this one to fail.
;              What a program that copies calls first, so that nothing
;              of the last copy is left beside the new one - and unlike
;              CLF_EMPTY and then CLF_PUT, a copy there is no memory
;              for leaves the last one whole
;
; RING3.INC (rpf_clip) is what makes ESI and EDI addresses here.
;=====================================================================
fF1_clip:
        mov     eax,[ebp+F_EAX]
        shr     eax,16
        cmp     al,CLF_ASK
        je      fcl_ask
        cmp     al,CLF_PUT
        je      fcl_put
        cmp     al,CLF_GET
        je      fcl_get
        cmp     al,CLF_EMPTY
        je      fcl_empty
        cmp     al,CLF_SET
        je      fcl_put
        jmp     i21_unsup
fcl_ask:
        movzx   ebx,word ptr [ebp+F_EBX]
        call    clip_size
        mov     [ebp+F_EAX],eax
        mov     eax,dword ptr [clip_serial]
        mov     [ebp+F_EDX],eax
        jmp     i21_ok
fcl_put:
        mov     ecx,[ebp+F_ECX]
        call    cbuf_si
        jc      buf_deny
        movzx   ebx,word ptr [ebp+F_EBX]
        mov     esi,[ebp+F_ESI]
        mov     ecx,[ebp+F_ECX]
        cmp     byte ptr [ebp+F_EAX+2],CLF_SET
        je      fcl_set
        call    clip_put
        jc      i21_fail
        jmp     i21_ok
fcl_set:
        call    clip_set
        jc      i21_fail
        jmp     i21_ok
fcl_get:
        mov     ecx,[ebp+F_ECX]
        call    cbuf_di
        jc      buf_deny
        movzx   ebx,word ptr [ebp+F_EBX]
        mov     edi,[ebp+F_EDI]
        mov     ecx,[ebp+F_ECX]
        call    clip_get
        mov     [ebp+F_EAX],eax
        mov     [ebp+F_EDX],edx
        jmp     i21_ok
fcl_empty:
        call    clip_empty
        jmp     i21_ok

;=====================================================================
; clip_int2F - INT 2Fh AH=17h for the guest in vdm_ctx: the clipboard
;              as a DOS program asks for it.  CF clear if the call was
;              one of these.
;
;   1700h  is there one?          -> AX = 0A03h (AX unchanged: no)
;   1701h  open it                -> AX = 1
;   1702h  empty it               -> AX = 1
;   1703h  DX = a format, ES:BX -> SI:CX bytes: hold them
;                                 -> AX = 1, or 0 if it could not be
;   1704h  DX = a format          -> DX:AX = the bytes held, 0 for none
;   1705h  DX = a format, ES:BX -> room for what 1704h said
;                                 -> AX = 1, or 0 if there is none
;   1708h  close it               -> AX = 1
;   1709h  SI:CX = bytes wanted   -> DX:AX = the bytes there is room for
;
; Nothing is kept about who opened the clipboard: one program runs at
; a time, so open and close have nothing to guard and always succeed.
;
; TEXT IS A STRING TO A DOS PROGRAM, with a zero at the end that the
; count includes, and it is format 1 or format 7 - 7 being Windows'
; name for text in the machine's own code page, which is the only text
; there is here.  Both are CLIP_TEXT: the zero is taken off on the way
; in and put back on the way out.
;
; THE BUFFER HAS TO BE THE GUEST'S.  ES:BX and a 32-bit count can name
; memory far above anything a DOS program can reach - other programs',
; and the kernel's - so the count is held to what is left between the
; address and FFFF:FFFF before buf_ok is asked about the pages.
;=====================================================================
clip_int2F:
        mov     ax,word ptr [vdm_ctx+V86C_EAX]
        cmp     ah,17h
        jne     c17_notus
        cmp     al,00h
        je      c17_ver
        cmp     al,01h
        je      c17_yes
        cmp     al,02h
        je      c17_empty
        cmp     al,03h
        je      c17_set
        cmp     al,04h
        je      c17_size
        cmp     al,05h
        je      c17_get
        cmp     al,08h
        je      c17_yes
        cmp     al,09h
        je      c17_room
c17_notus:
        stc
        ret

c17_ver:
        mov     word ptr [vdm_ctx+V86C_EAX],0A03h
        clc
        ret
c17_empty:
        call    clip_empty
c17_yes:
        mov     word ptr [vdm_ctx+V86C_EAX],1
        clc
        ret
c17_no:
        mov     word ptr [vdm_ctx+V86C_EAX],0
        clc
        ret

;--- 1703h ------------------------------------------------------------
c17_set:
        pushad
        call    c17_fmt                 ; EBX
        movzx   ecx,word ptr [vdm_ctx+V86C_ESI]
        shl     ecx,16
        mov     cx,word ptr [vdm_ctx+V86C_ECX]
        call    c17_buf                 ; ESI, and ECX asked about
        jc      c17_sfail
        cmp     ebx,CLIP_TEXT
        jne     c17_sput
        xor     edx,edx                 ; text ends at its zero
c17_slen:
        cmp     edx,ecx
        jae     c17_sgot
        cmp     byte ptr [esi+edx],0
        je      c17_sgot
        inc     edx
        jmp     short c17_slen
c17_sgot:
        mov     ecx,edx
c17_sput:
        call    clip_put
        jc      c17_sfail
        popad
        jmp     short c17_yes
c17_sfail:
        popad
        jmp     short c17_no

;--- 1704h ------------------------------------------------------------
c17_size:
        pushad
        call    c17_fmt
        call    c17_held                ; EAX
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        shr     eax,16
        mov     word ptr [vdm_ctx+V86C_EDX],ax
        popad
        clc
        ret

;--- 1705h ------------------------------------------------------------
c17_get:
        pushad
        call    c17_fmt
        call    c17_held                ; EAX = what 1704h says: all of it
        or      eax,eax                 ; has to fit, the zero included
        jz      c17_gfail
        mov     ecx,eax
        call    c17_buf                 ; ESI
        jc      c17_gfail
        mov     edi,esi
        call    clip_get                ; EAX = the bytes, less any zero
        cmp     ebx,CLIP_TEXT
        jne     c17_gdone
        mov     byte ptr [edi+eax],0
c17_gdone:
        popad
        jmp     c17_yes
c17_gfail:
        popad
        jmp     c17_no

;--- 1709h: as much as was asked for, up to what a DOS program holds --
c17_room:
        push    eax
        movzx   eax,word ptr [vdm_ctx+V86C_ESI]
        shl     eax,16
        mov     ax,word ptr [vdm_ctx+V86C_ECX]
        cmp     eax,100000h
        jbe     c17_rput
        mov     eax,100000h
c17_rput:
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        shr     eax,16
        mov     word ptr [vdm_ctx+V86C_EDX],ax
        pop     eax
        clc
        ret

;--- c17_fmt - the guest's DX -> EBX = the format it means
c17_fmt:
        movzx   ebx,word ptr [vdm_ctx+V86C_EDX]
        cmp     ebx,7
        jne     c17_fout
        mov     ebx,CLIP_TEXT
c17_fout:
        ret

;--- c17_held - EBX = a format -> EAX = the bytes a DOS program is told
;--- it holds: text with its zero counted
c17_held:
        call    clip_size
        or      eax,eax
        jz      c17_hout
        cmp     ebx,CLIP_TEXT
        jne     c17_hout
        inc     eax
c17_hout:
        ret

;--- c17_buf - ECX = a count -> ESI = the guest's ES:BX, flat.  CF if
;--- ECX bytes from there are not all the guest's.  EAX is used.
c17_buf:
        movzx   esi,word ptr [vdm_ctx+V86C_ES]
        shl     esi,4
        movzx   eax,word ptr [vdm_ctx+V86C_EBX]
        add     esi,eax                 ; 10FFEFh at the most
        mov     eax,CLIP_BOXTOP
        sub     eax,esi
        cmp     ecx,eax
        ja      c17_bbad
        mov     eax,esi
        jmp     buf_ok                  ; its RET goes to our caller
c17_bbad:
        stc
        ret

_DOS    ENDS
_DDATA  SEGMENT
clip_fmt    dd  CLIP_NFMT dup(0)        ; the format, 0 for an entry that
                                        ; holds nothing
clip_ptr    dd  CLIP_NFMT dup(0)        ; its block in the arena
clip_len    dd  CLIP_NFMT dup(0)        ; and the bytes in it
clip_serial dd  0                       ; every put and every empty
clip_alone  db  0                       ; the put under way is a clip_set
_DDATA  ENDS
_DOS    SEGMENT
