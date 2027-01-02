;=====================================================================
; VDM.INC - the DOS side of the virtual DOS machine
;
; PMIO's monitor knows how to run 16-bit code and nothing about DOS;
; this is where the two meet.  The pattern is the exit loop: run the
; guest, get handed the interrupt it executed, answer it, run it again.
;
; THE IMPORTANT DECISION HERE is that a V86 guest's INT 21h is served
; by the kernel's OWN handlers - the same i21_table the 32-bit side
; dispatches through.  DOS is not reimplemented for 16-bit callers.
; All that stands between them is a translation layer: the guest says
; DS:DX and the kernel wants one flat address, so the bridge multiplies
; the segment by sixteen and hands the same handler the same request.
; That is why opening a file, reading it, DIR-style searches and the
; long-name calls all worked the day the bridge did - they are the
; code that was already there and already tested.
;
; A handful of functions cannot be passed through, and they are the
; ones where "a program" means something different on each side:
;   48h/49h/4Ah  memory - the guest's arena is the DOS one below 1MB
;                (LOWMEM.INC), not the kernel's 32-bit arena
;   00h/4Ch/31h  terminate - ends the VM, not a 32-bit program
;   62h          get PSP - the guest's PSP is a real-mode segment
;   1Ah/2Fh      the DTA is a far pointer to the guest
;   4Bh          EXEC - a child runs in the same box, on a nesting
;                stack; the kernel's own 4Bh is for 32-bit programs
;   4Dh          the child's exit code, not the 32-bit side's
;   31h/27h      terminate and stay resident - the one exit that must
;                NOT give the memory back
;   25h/35h      vectors - the guest means the real-mode IVT at 0:0,
;                the kernel means a protected-mode IDT gate
;   42h          seek - CX:DX in and DX:AX out are each one 32-bit
;                number split across two registers
;
; NESTING, in one paragraph.  There is one live set of variables -
; vdm_ctx, vdm_pspseg, vdm_curpsp, cur_own, dta_ptr - and they always
; describe the program that is actually running.  A child pushes the
; parent's copies onto vdm_stack and overwrites them; the child's exit
; pops them back and lets the parent's 4Bh return.  The exit loop below
; never left, so nothing recursed and the kernel stack never grew:
; termination at depth 1 ends the box, and at any greater depth it is
; just a return.
;
; Included by DOSMAIN.ASM.
;=====================================================================

;=====================================================================
; k21 - call the kernel's own INT 21h handler from kernel code.
;
; AH selects, the other registers are as that function wants them,
; and every pointer is FLAT.  Returns with the result registers in
; k21_e?? and CF meaning what it always means.
;
; The handlers read and write their caller's registers through a frame
; at EBP, so the frame is what has to be manufactured: pushad's eight
; dwords, the saved EBP, then EIP/CS/FLAGS.  Forty-eight bytes of
; stack and the whole DOS API is callable from anywhere.
;=====================================================================
; k21u is the same door with a label on it: the registers below came
; from a DOS BOX, so the pointers in them are the guest's rather than
; the kernel's.  It matters to exactly one thing - buf_ok, which has
; to refuse a guest a buffer inside PMDOS.SYS and hand the kernel the
; same buffer without complaint - and the answer travels in the frame
; rather than in a global because these calls NEST: a guest's 4Bh runs
; exec_kind, which calls k21 for itself while the guest's own call is
; still open.  A flag would have to be saved and put back at every one
; of those points; a frame field is already per-call, and stacks.
k21u:
        push    ebp
        mov     ebp,1
        jmp     short k21_body
k21:
        push    ebp
        xor     ebp,ebp
k21_body:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi

        push    0                       ; F_FLAGS
        push    SEL_CODE32              ; F_CS - the kernel's own, so that
                                        ; anything asking "was this a DPMI
                                        ; client?" gets the right answer
        push    ebp                     ; F_EIP - 0 from the kernel, 1 from
                                        ; a DOS box.  A manufactured frame
                                        ; has no instruction pointer to put
                                        ; here, so the field was spare
        push    0                       ; F_DS  } the two an interrupt gate
        push    0                       ; F_ES  } does not reload, and which
                                        ; a manufactured frame has no caller
                                        ; to take them from
        push    0                       ; the saved EBP slot
        push    eax                     ; F_EAX
        push    ecx                     ; F_ECX
        push    edx                     ; F_EDX
        push    ebx                     ; F_EBX
        push    0                       ; F_ESP
        push    0                       ; F_EBP
        push    esi                     ; F_ESI
        push    edi                     ; F_EDI
        mov     ebp,esp
        cld
        inc     byte ptr ds:[DOS_INDOS] ; a guest's call is a DOS call

        ; A DOS PROGRAM'S HANDLES ARE ITS OWN TABLE'S, and the kernel's
        ; are slots: JFT.INC turns the one into the other on the way in
        ; and back on the way out, and does dup, close and 67h itself.
        ; Only for k21u - the kernel's own k21 calls use slots.
        cmp     dword ptr [ebp+F_EIP],1
        jne     k21_disp
        cmp     dword ptr ds:[vdm_gframe],-1    ; vdm_do21's own call: this
        jne     k21_jft                         ; is the frame a ^C in it
        mov     dword ptr ds:[vdm_gframe],ebp   ; abandons - see vdm_ctrlc
k21_jft:
        call    jft_pre
        jc      k21_done                ; done there, answer and all
k21_disp:
        ; A GUEST'S CALL WITH BREAK ON LOOKS FOR A ^C FIRST, as
        ; int21_entry has a program's do.  The kernel's own k21 calls
        ; never do.  This is after jft_pre because a ^C here abandons
        ; the call (vdm_ctrlc), and what it puts back is jft_post's.
        cmp     dword ptr [ebp+F_EIP],1
        jne     k21_nobrk
        call    brk_call
k21_nobrk:

        ; The SAME dispatch as int21_entry, and now the same code
        ; (i21_dispatch, INT21.INC): this is the door a DOS box comes in
        ; through, and any family missing from here is a family that
        ; answers "invalid function" to a guest and works perfectly from
        ; 32-bit code.  73h, F0h and F1h were missing while this was a
        ; copy, which is why a guest could not move the cursor through
        ; the kernel, ask for free space the FAT32 way, or read the
        ; volume table - three calls that all appeared to exist.
        call    i21_dispatch
k21_done:
        call    jft_post                ; a no-op unless jft_pre asked
        dec     byte ptr ds:[DOS_INDOS]
        ; A BOX'S DOS CALL IS OVER, the outermost one: the moment
        ; i21_r3native gives a native program's, for the 32-bit drivers
        ; that asked (NDLOAD.INC nd_idlecall, OP56).  A DOS program does not
        ; pass i21_r3native.
        cmp     dword ptr [ebp+F_EIP],1
        jne     k21_res
        cmp     byte ptr ds:[DOS_INDOS],0
        jne     k21_res
        call    nd_idlecall
k21_res:
        mov     eax,[ebp+F_EAX]
        mov     dword ptr ds:[k21_eax],eax
        mov     eax,[ebp+F_EBX]
        mov     dword ptr ds:[k21_ebx],eax
        mov     eax,[ebp+F_ECX]
        mov     dword ptr ds:[k21_ecx],eax
        mov     eax,[ebp+F_EDX]
        mov     dword ptr ds:[k21_edx],eax
        mov     eax,[ebp+F_ESI]
        mov     dword ptr ds:[k21_esi],eax
        mov     eax,[ebp+F_EDI]
        mov     dword ptr ds:[k21_edi],eax
        mov     eax,[ebp+F_FLAGS]
        mov     dword ptr ds:[k21_flg],eax

        add     esp,56                  ; the twelve dwords of frame plus the
                                        ; two segment slots above it
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        pop     ebp
        mov     eax,dword ptr ds:[k21_eax]
        test    dword ptr ds:[k21_flg],FL_CF
        jnz     k21_cf
        clc
        ret
k21_cf:
        stc
        ret

;=====================================================================
; vdm_psp - build a real-mode PSP at segment AX, owning DX paragraphs.
;
; The fields that matter are the ones programs actually read: the
; INT 20h opcode at the front (so a .COM that RETs still terminates),
; the top of memory, the parent, the saved vectors, the environment,
; and the command tail with its two parsed FCBs.  The rest is
; furniture, and it is here because a program that pokes at 5Ch
; expecting an FCB should find zeros rather than somebody else's data.
;
; The saved vectors are taken from the REAL-MODE IVT, not from the
; kernel's IDT: they are what the guest will put back if it ever runs
; its own INT 22h/23h/24h restore, and a guest means the vectors the
; monitor reflects through.
;=====================================================================
vdm_psp:
        pushad
        movzx   edi,ax
        shl     edi,4                           ; flat address of the PSP
        push    edi
        mov     ecx,RSP_SIZE / 4                ; a clean slate first
        push    edi
        pop     ebx
        xor     eax,eax
        push    edi
        rep     stosd
        pop     edi

        movzx   eax,dx                          ; top of our memory,
        mov     ebx,edi                         ; as a paragraph
        shr     ebx,4
        add     eax,ebx
        mov     [edi+RSP_MEMTOP],ax
        ; INT 20h, the far call at 5, the saved vectors, the handle
        ; table's length and address, FFFF:FFFF at 38h and INT 21h at
        ; 50h, as 26h's PSP has them.  [5] was a bare RETF until
        ; 2026-12-23, which a near CALL 5 - a CP/M program's way in -
        ; took for a far return, and [38h] was 0 (AFTER-REVIEW item 61
        ; N23).  The CALL 5 entry: dvs_c5.
        call    vdm_setmem
        ; The parent, which is zero for the program the shell started -
        ; a 32-bit shell is not a real-mode PSP and there is nothing
        ; honest to put here - and the caller's PSP for an EXEC'd
        ; child.  Programs read it: an overlay manager walks the chain,
        ; and a TSR uses it to tell "loaded from the command line" from
        ; "loaded by an installer".
        mov     ax,word ptr ds:[vdm_parpsp]
        mov     [edi+RSP_PARENT],ax
        mov     ax,word ptr ds:[vdm_envseg]
        mov     [edi+RSP_ENV],ax

        ; The DOS version this program is told, which 30h reads back
        ; from here: SETVER's entry for its file name, or the real one.
        mov     esi,dword ptr ds:[vdm_pathp]
        call    sv_find
        mov     [edi+RSP_VERSION],ax

        ; The handles: the parent's, or CMD.EXE's five - see JFT.INC.
        call    jft_inherit
        mov     byte ptr ds:[vdm_jftmade],1     ; vl_undo gives them back

;--- the command tail, and the two FCBs parsed out of it -------------
        mov     byte ptr [edi+RSP_TAIL],0       ; an empty tail, until
        mov     byte ptr [edi+RSP_TAIL+1],0Dh   ; there is one to copy
        mov     esi,dword ptr ds:[vdm_tailp]
        or      esi,esi
        jz      vp_notail
        movzx   ecx,byte ptr [esi]
        mov     al,cl
        cmp     ecx,7Eh                         ; 126 and the CR fill 80h-FFh
        jbe     vp_tlen
        mov     ecx,7Eh                         ; a longer line keeps 126, and
        mov     al,7Fh                          ; 7Fh says so, as Windows 95
vp_tlen:                                        ; has it (fn4B)
        push    edi
        add     edi,RSP_TAIL
        mov     [edi],al
        inc     edi
        inc     esi
        rep     movsb
        mov     byte ptr [edi],0Dh
        pop     edi
vp_notail:
        call    vdm_fcbs

;--- and the environment block belongs to us now ---------------------
; It was allocated before the program's own block and owns itself; now
; that there is a PSP, hand it over, so that the exit sweep takes it
; back without the guest having to free it.
        movzx   eax,word ptr ds:[vdm_envseg]
        or      eax,eax
        jz      vp_noenv
        mov     edx,edi
        shr     edx,4                           ; the PSP, as a segment
        call    lm_setown
vp_noenv:
        pop     edi
        popad
        ret

;---------------------------------------------------------------------
; vdm_setmem - EDI -> a PSP, flat, its top of memory ([2]) in place.
;              What MS-DOS's SETMEM writes into every PSP it makes,
;              EXEC's and 26h's (DOS4SRC dos\misc.asm; 6.22 measured,
;              H57.TXT 17, K61.TXT 3): INT 20h at 0; at 5 a far call,
;              F01D:FEF0 when [2] is 0FFFh or more paragraphs above the
;              PSP, else 0000:00C0 - both are 0000:00C0 while A20 is
;              off, where vdm_stubs puts a jump to the CALL 5 entry
;              (dvs_c5); the saved vectors 22h-24h, out of the IVT the
;              monitor reflects through; 32h = 20 and 34h = PSP:0018,
;              A FAR POINTER (it was the flat address as a dword once,
;              which pointed at the table only while the PSP sat below
;              64K, and COMMAND.COM follows it in its critical-error
;              handler); FFFF:FFFF at 38h; INT 21h and RETF at 50h.
;              AL = the low byte of the offset DOS 4 counts from the
;              distance, which 26h hands back.  EAX changed.
;---------------------------------------------------------------------
vdm_setmem:
        push    edx
        mov     word ptr [edi+RSP_INT20],20CDh
        mov     edx,edi
        shr     edx,4                           ; the PSP's segment
        mov     ax,word ptr [edi+RSP_MEMTOP]
        sub     ax,dx                           ; paragraphs above it
        mov     edx,000000C0h                   ; 0000:00C0
        cmp     ax,0FFFh
        jb      vsm_near
        mov     ax,0FFFh                        ; DOS 4's MAXDIF, at most
        mov     edx,0F01DFEF0h                  ; F01D:FEF0
vsm_near:
        mov     byte ptr [edi+RSP_DISP],9Ah     ; CALL FAR
        mov     dword ptr [edi+RSP_DISP+1],edx
        shl     al,4                            ; the offset's low byte
        push    eax
        mov     eax,dword ptr ds:[22h*4]
        mov     [edi+RSP_TERM],eax
        mov     eax,dword ptr ds:[23h*4]
        mov     [edi+RSP_CTRLC],eax
        mov     eax,dword ptr ds:[24h*4]
        mov     [edi+RSP_CRITERR],eax
        mov     word ptr [edi+RSP_JFTLEN],20
        mov     eax,edi
        shl     eax,12                          ; flat >> 4 = the segment,
        mov     ax,RSP_JFT                      ; into the high word
        mov     [edi+RSP_JFTPTR],eax
        mov     dword ptr [edi+RSP_NEXT],-1
        mov     word ptr [edi+RSP_DOSCALL],21CDh
        mov     byte ptr [edi+RSP_DOSCALL+2],0CBh
        pop     eax
        pop     edx
        ret

;=====================================================================
; sv_find - ESI -> a program's path, flat ASCIIZ, or 0 for none.  AX =
;           the version SETVER's table gives that file name, as 30h
;           answers it (major in AL, minor in AH); or, for a name the
;           table does not list, what its "*" entry gives; or COMPAT_*
;           (6.22) when there is no table or neither entry.  Every other
;           register is preserved.
;
; THE TABLE IS SETVER.EXE'S, in conventional memory where its INIT left
; it, and GLOL_SETVER is the far pointer to it - the one MS-DOS 5 keeps
; at the same offset of its DOS data, so either SETVER.EXE serves
; either DOS.  An entry is a length byte, that many bytes of name, then
; the major and the minor version; a length of zero ends the table.
; The name matched is the last part of the path with its extension,
; upper-cased, which is how SETVER stores it.  RMDOS.SYS has the same
; walk in 16 bits (sv_ver, RMMEM.INC) for what runs under Windows.
;
; "*" IS PM-DOS'S OWN: the version for every name the table does not
; list, in place of 6.22 (PMDOS.INC).  No file can be called "*", so the
; entry can only ever be the default, and a name entry wins over it
; wherever the two are in the table.  MS-DOS's SETVER lists the entry
; and never matches it.
;
; THE WALK STOPS AT THE END OF THE TABLE'S SEGMENT, as a real-mode one
; would.  Every address it can reach is mapped and readable, so a
; table that is not one gives a wrong version and never a fault.
;=====================================================================
sv_find:
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        push    ebp
        mov     ebp,COMPAT_MINOR * 256 + COMPAT_MAJOR   ; until a "*"
        xor     ecx,ecx                         ; no name, until one is found
        mov     edx,esi                         ; where the name starts:
        or      esi,esi                         ; after the last \, / or :
        jz      svf_table
svf_scan:
        mov     al,[esi]
        inc     esi
        or      al,al
        jz      svf_based
        cmp     al,'\'
        je      svf_mark
        cmp     al,'/'
        je      svf_mark
        cmp     al,':'
        jne     svf_scan
svf_mark:
        mov     edx,esi
        jmp     short svf_scan
svf_based:
        mov     ecx,esi
        sub     ecx,edx
        dec     ecx                             ; ECX = the name's length
svf_table:
        movzx   ebx,word ptr ds:[DOSDATA+GLOL_SETVER]   ; offset...
        movzx   edi,word ptr ds:[DOSDATA+GLOL_SETVER+2] ; ...and segment
        mov     eax,edi
        or      eax,ebx
        jz      svf_none                        ; 0:0 - no SETVER loaded
        shl     edi,4
svf_entry:
        movzx   eax,byte ptr [edi+ebx]
        or      eax,eax
        jz      svf_none                        ; the end of the table
        cmp     eax,1
        jne     svf_named
        cmp     byte ptr [edi+ebx+1],'*'
        jne     svf_named
        movzx   ebp,word ptr [edi+ebx+2]        ; the default, kept until
        jmp     short svf_next                  ; the walk ends unmatched
svf_named:
        cmp     eax,ecx                         ; never equal for no name
        jne     svf_next
        push    ebx
        push    ecx
        mov     esi,edx
svf_cmp:
        inc     ebx
        mov     al,[esi]
        inc     esi
        cmp     al,'a'
        jb      svf_cased
        cmp     al,'z'
        ja      svf_cased
        sub     al,'a' - 'A'
svf_cased:
        cmp     al,[edi+ebx]
        jne     svf_differ
        loop    svf_cmp
        mov     ax,[edi+ebx+1]                  ; major, then minor
        pop     ecx
        pop     ebx
        jmp     short svf_out
svf_differ:
        pop     ecx
        pop     ebx
svf_next:
        movzx   eax,byte ptr [edi+ebx]          ; the length, the name, and
        lea     ebx,[ebx+eax+3]                 ; the two version bytes
        cmp     ebx,0FFFDh                      ; room left in the segment
        jb      svf_entry                       ; for a length and a version
svf_none:
        mov     eax,ebp
svf_out:
        pop     ebp
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; sv_caller - for 30h: DX = the version the program making this call is
;             to be told.  EBP -> its frame.  Every other register is
;             preserved.
;
; A DOS PROGRAM IS TOLD WHAT ITS PSP SAYS, which vdm_psp wrote there
; when it loaded it - MS-DOS 5's PSP+40h, so a program that moves 50h
; to another PSP is told that one's.  A zero word is a PSP nothing
; stamped, and gets 6.22 (COMPAT_*), as a DPMI client with no PSP does.
; A driver is told what [sv_initver] says while its INIT runs, which is
; when SETVER's entries for .SYS files apply (dl_load); outside INIT it
; has no PSP of its own.  PM-DOS's own programs and the kernel itself
; always get the real version: SETVER and 6.22 are for programs that
; were written for some other DOS.
;
; Who is calling is read off the frame exactly as i21_return reads it:
; SEL_PROG_CS a native program, another selector a DPMI client, and
; SEL_CODE32 the kernel - from a DOS box when k21u marked F_EIP 1.
;
; sv_dosver is the second half alone: DX = what a DOS program is told.
; (26h stamped it in the PSP it makes until 2026-12-23; vdm_newpsp
; gives the unlisted version now, as 6.22's 26h does.)
;
; sv_isdos is the first half alone.
;=====================================================================
sv_caller:
        mov     dx,DOSVER_MINOR * 256 + DOSVER_MAJOR
        call    sv_isdos
        jnc     svc_out
sv_dosver:
        mov     dx,COMPAT_MINOR * 256 + COMPAT_MAJOR    ; a DOS program's, if
        cmp     word ptr ds:[sv_initver],0              ; nothing says otherwise
        je      svc_psp
        mov     dx,word ptr ds:[sv_initver]
        ret
svc_psp:
        push    eax
        movzx   eax,word ptr ds:[vdm_curpsp]
        or      eax,eax
        jz      svc_none                        ; no program: a driver,
        shl     eax,4                           ; outside its INIT
        mov     ax,[eax+RSP_VERSION]
        or      ax,ax
        jz      svc_none
        mov     dx,ax
svc_none:
        pop     eax
svc_out:
        ret

;---------------------------------------------------------------------
; sv_isdos - EBP -> a frame.  CF if a DOS program is making the call:
;            from a box, as a DPMI client, or through the kernel for a
;            box (k21u's F_EIP 1).  Clear for a native program and the
;            kernel itself.  Everything preserved.
;---------------------------------------------------------------------
sv_isdos:
        cmp     word ptr [ebp+F_CS],SEL_PROG_CS
        je      svd_no
        cmp     word ptr [ebp+F_CS],SEL_CODE32
        jne     svd_yes
        cmp     dword ptr [ebp+F_EIP],1
        jne     svd_no
svd_yes:
        stc
        ret
svd_no:
        clc
        ret

;=====================================================================
; vdm_fcbs - EDI -> the PSP.  Parse the first two arguments of the
;            command tail into the FCBs at 5Ch and 6Ch and leave the
;            two result codes in [vdm_fcbax], which is what the guest
;            finds in AX when it starts.
;
; This is furniture from 1981 that programs still read: an .EXE built
; by any Microsoft language checks AL for FFh to reject "PROG X:" when
; X: is not a drive, and a good deal of software written for FCBs
; never parses its own tail at all.
;
; AS MS-DOS 6.22'S PROMPT FILLS THEM (measured, K61.TXT 3: 40 tails at
; its prompt and in its WfW box).  The tail is cut into arguments at
; blanks, tabs, commas, semicolons and equal signs, and a switch's '/'
; starts one of its own; the first two arguments go through 29h with
; AL = 1 - the kernel's own (FCB.INC fn29), so the separators and the
; quirks are DOS's - and a switch's letters are parsed without its
; '/'.  So "C:\T\R6P.OUT" is drive C: and a blank name, "FOO\X.TXT
; BAR" is FOO and BAR, "/X FOO" is X and FOO, and "FOO+BAR X" is FOO
; and X.  The codes are EXEC's (DOS4SRC dos\exec.asm, GetVisDrv on each
; FCB's drive byte): FFh for a drive that does not exist, 00h for any
; other, wildcards or none.  Until 2026-12-23 a parser of its own did
; this: "\" was part of a name, the second FCB went on where the first
; stopped, a bad drive was not written and a wildcard gave 01h
; (AFTER-REVIEW item 61 N24).
;=====================================================================
vdm_fcbs:
        pushad
        mov     ebx,edi                         ; EBX = the PSP
        lea     esi,[edi+RSP_TAIL+1]            ; past the length byte
        call    vdm_fcbarg
        lea     edi,[ebx+RSP_FCB1]
        call    vdm_fcb1
        mov     byte ptr ds:[vdm_fcbax],al
        call    vdm_fcbnext
        lea     edi,[ebx+RSP_FCB2]
        call    vdm_fcb1
        mov     byte ptr ds:[vdm_fcbax+1],al
        popad
        ret

;---------------------------------------------------------------------
; vdm_fcb1 - ESI -> an argument (vdm_fcbarg).  29h, AL = 1, from it
;            into the FCB at EDI: sixteen bytes, the drive, the name and
;            the four zero bytes after it, which is all the room a PSP
;            has (the second FCB ends four bytes short of the tail).  AL
;            = FFh for a drive that does not exist, else 00h.  Every
;            other register preserved.
;---------------------------------------------------------------------
vdm_fcb1:
        push    esi
        cmp     byte ptr [esi],'/'              ; a switch: its letters,
        jne     vf1_parse                       ; which 29h would not take
        inc     esi                             ; past the '/'
vf1_parse:
        mov     eax,2901h
        call    k21
        pop     esi
        cmp     al,0FFh
        je      vf1_out
        xor     al,al                           ; a wildcard is no matter
vf1_out:                                        ; to EXEC
        ret

;---------------------------------------------------------------------
; vdm_fcbnext - ESI -> an argument.  ESI -> the next one, or the CR at
;               the end of the tail: past the argument's own characters
;               (a switch's '/' is one of them), then vdm_fcbarg.
; vdm_fcbarg  - ESI -> past the blanks, tabs, commas, semicolons and
;               equal signs in front of an argument.
;
; The tail always ends in its CR (vdm_psp), and the CR stops both.
;---------------------------------------------------------------------
vdm_fcbnext:
        cmp     byte ptr [esi],'/'
        jne     vfn_char
vfn_step:
        inc     esi
vfn_char:
        mov     al,[esi]
        cmp     al,0Dh
        je      vfn_out
        or      al,al
        jz      vfn_out
        cmp     al,'/'
        je      vfn_out                         ; a switch starts the next
        call    vdm_fcbsep
        jne     vfn_step
vfn_out:
vdm_fcbarg:
        mov     al,[esi]
        call    vdm_fcbsep
        jne     vfa_out
        inc     esi
        jmp     short vdm_fcbarg
vfa_out:
        ret

;--- vdm_fcbsep - ZF set if AL is a character the prompt's command line
;--- separates arguments with: 6.22's set, measured (K61.TXT 3).  '+'
;--- and ':' are not in it: "FOO+BAR X" and "FOO:BAR X" give X.
vdm_fcbsep:
        cmp     al,' '
        je      vfs_out
        cmp     al,9
        je      vfs_out
        cmp     al,','
        je      vfs_out
        cmp     al,';'
        je      vfs_out
        cmp     al,'='
vfs_out:
        ret

;=====================================================================
; vdm_env - build the guest's environment block in conventional memory.
;
; A DOS program is handed its environment as a block of its own that
; it is free to walk: the strings back to back, each NUL-terminated,
; an empty string to end them, and then - since DOS 3.0 - a word 0001h
; followed by the full path of the program itself.  That path is where
; argv[0] comes from in every C runtime of the era and how a program
; finds the files it shipped with, so it is worth getting right: the
; path is put through truename rather than copied as typed, because
; "PROG" typed at the prompt has to arrive as C:\SOMEWHERE\PROG.COM.
;
; The 32-bit side keeps its environment as flat text (COMMAND.COM's
; env_blk) and the parameter block hands over a flat pointer to it;
; the guest's copy is made here, below 1MB, where a 16-bit program can
; reach it.  The two are copies, not one block seen twice - which is
; also true of real DOS, and is why SET inside a program never changes
; the shell's environment.
;
; Failing to build one is NOT fatal: a program with no environment is
; a program from DOS 1, and there were plenty.  Nor is having none: a
; 4Bh with environment 0 from a program whose 2Ch is 0 gives the child
; 2Ch 0 and no block (vdm_envp VDM_NOENV; vc_args).
;
; NO STRINGS AT ALL IS 00 00, then the word and the path, as 6.22 gives
; an INSTALL= program with no SET= before it and a 4B00h of a block that
; holds none: DOS4SRC dos\exec.asm copies up to the first pair of zeros
; and a C start-up looks for that pair before the word (measured,
; K61.TXT 8).  Until 2026-12-23 there was one zero there, and a program
; looking for its name the start-up way read past the block's end.  The
; strings are copied up to 32K less one, the most DOS4SRC's scan takes;
; until then 8K, and a bigger block arrived cut inside a string with
; no 00 00 before the word.
;=====================================================================
VDM_ENVMAX      EQU     7FFFh           ; a runaway block is not copied
VDM_NOENV       EQU     0FFFFFFFFh      ; vdm_envp: no block, 2Ch 0 (vc_args)

vdm_env:
        pushad
        mov     word ptr ds:[vdm_envseg],0
        cmp     dword ptr ds:[vdm_envp],VDM_NOENV
        je      ve_none                         ; a 4Bh caller with 2Ch 0

;--- the program's own path, fully qualified -------------------------
        mov     esi,dword ptr ds:[vdm_pathp]    ; with LFN=OFF too: see
        mov     edi,OFFSET vdm_envpath          ; exec_qualify (INT21.INC)
        call    exec_qualify

;--- how much is there? ----------------------------------------------
        xor     ecx,ecx
        mov     esi,dword ptr ds:[vdm_envp]
        or      esi,esi
        jz      ve_sized
ve_str:
        cmp     byte ptr [esi],0                ; the empty string ends them
        je      ve_sized
ve_ch:
        inc     esi
        inc     ecx
        cmp     ecx,VDM_ENVMAX
        jae     ve_sized
        cmp     byte ptr [esi],0
        jne     ve_ch
        inc     esi                             ; the string's own terminator
        inc     ecx
        jmp     short ve_str
ve_sized:
        mov     dword ptr ds:[vdm_envstr],ecx

        mov     esi,OFFSET vdm_envpath
        call    vdm_slen
        add     ecx,eax
        add     ecx,4                           ; the empty string, the word
        cmp     dword ptr ds:[vdm_envstr],0     ; 0001h, and the path's NUL,
        jne     ve_room                         ; and with no strings the
        inc     ecx                             ; zero in front (ve_noset)
ve_room:
        mov     ebx,ecx
        add     ebx,15
        shr     ebx,4
        call    lm_alloc
        jc      ve_none
        mov     word ptr ds:[vdm_envseg],ax

;--- and write it ----------------------------------------------------
        movzx   edi,ax
        shl     edi,4
        mov     esi,dword ptr ds:[vdm_envp]
        mov     ecx,dword ptr ds:[vdm_envstr]
        xor     al,al
        jecxz   ve_noset
        rep     movsb
        jmp     short ve_end
ve_noset:
        stosb                                   ; no strings: 00 00
ve_end:
        stosb                                   ; the empty string
        mov     ax,1                            ; how many things follow
        stosw
        mov     esi,OFFSET vdm_envpath
ve_path:
        lodsb
        stosb
        or      al,al
        jnz     ve_path
ve_none:
        popad
        ret

;---------------------------------------------------------------------
; vdm_slen - EAX = the length of the ASCIIZ string at ESI, terminator
;            not counted.  ESI is left where it was.
;---------------------------------------------------------------------
vdm_slen:
        push    esi
        xor     eax,eax
vs_go:
        cmp     byte ptr [esi],0
        je      vs_end
        inc     esi
        inc     eax
        jmp     short vs_go
vs_end:
        pop     esi
        ret

;=====================================================================
; vdm_load - EDX -> an ASCIIZ path.  Load the program and leave vdm_ctx
;            ready to run.  CF on any failure.
;
; WHICH KIND OF PROGRAM IT IS COMES OUT OF THE FILE, NOT THE NAME.  DOS
; has always worked that way and it matters: LINK will happily produce
; an .EXE called SOMETHING.COM, several utilities shipped exactly like
; that, and a loader that trusts the extension runs the MZ header as
; code.  So: read the first 28 bytes, look for the signature, and let
; the answer decide.  The extension is a hint for humans.
;=====================================================================
vdm_load:
        pushad
        mov     byte ptr ds:[vdm_jftmade],0     ; no handles taken yet
        mov     word ptr ds:[vdm_pspseg],0      ; so a failure before the
        mov     word ptr ds:[vdm_envseg],0      ; allocations does not hand
                                                ; the cleanup a stale segment
        mov     word ptr ds:[vdm_fcbax],0
        mov     word ptr ds:[vdm_err],ERR_NOFILE
        mov     dword ptr ds:[vdm_pathp],edx

        ; ROOM IN THE COUNTS FOR THE HANDLES THE CHILD TAKES, before
        ; anything is opened or allocated: jft_inherit (vdm_psp) holds
        ; again each of the parent's first twenty entries, and a slot's
        ; count is a byte (jft_room).  No room is 4, as 6.22's EXEC
        ; answers when it has no handle left for the program's file
        ; (measured 2026-12-23), and nothing has changed.
        movzx   eax,word ptr ds:[vdm_parpsp]
        or      eax,eax
        jz      vl_room                         ; no DOS parent: no copy
        call    jft_kidtbl                      ; -> ESI, ECX
        jc      vl_room                         ; (jft_inherit takes none)
        mov     eax,esi
        mov     dl,JFR_CHILD
        call    jft_room
        jnc     vl_room
        mov     word ptr ds:[vdm_err],ERR_NOHANDLES
        jmp     vl_undo
vl_room:

        ; The environment FIRST, and the order matters: a .COM is given
        ; every free paragraph there is, so anything allocated after it
        ; would find nothing left.
        call    vdm_env

        mov     edx,dword ptr ds:[vdm_pathp]
        mov     eax,3D00h                       ; open for reading
        call    k21
        jc      vl_undo
        mov     dword ptr ds:[vdm_hdl],eax

        mov     ebx,eax
        mov     edx,OFFSET vdm_hdrbuf
        mov     ecx,EXE_HDRLEN
        mov     eax,3F00h
        call    k21
        jc      vl_close
        cmp     eax,EXE_HDRLEN
        jb      vl_com                          ; too short to be an .EXE
        mov     ax,word ptr ds:[vdm_hdrbuf+EXE_SIG]
        cmp     ax,EXE_MZ
        je      vl_exe
        cmp     ax,EXE_ZM
        je      vl_exe

;=====================================================================
; A .COM is the easy one: no header, no relocation, it just goes down
; at PSP:0100 and gets the whole block.  DOS handed a .COM every free
; paragraph it had, and programs rely on that - it is where they put
; their own heap - so this does too.
;=====================================================================
vl_com:
        mov     ebx,dword ptr ds:[vdm_hdl]      ; unread the sniff
        xor     ecx,ecx
        mov     eax,4200h
        call    k21
        jc      vl_close

        ; HOW SMALL IS TOO SMALL?  The PSP, the image, and 256 bytes of
        ; stack - which is what MS-DOS has always insisted on before it
        ; will load a .COM at all, and which nothing here had to ask
        ; while there was only one place to put it.  lm_allocbig then
        ; hands over the largest block in the region the strategy names,
        ; so a .COM still gets every paragraph of wherever it lands.
        ;
        ; 6.22'S NUMBERS, measured 2026-12-20: a file smaller than
        ; FF00h and smaller than the block less the PSP and the 256
        ; bytes - its whole paragraphs and 21h - but a block of 64K
        ; takes any file under FF00h; anything else is 8.  This rounded
        ; the file up and asked for 20h more, which let a file fill the
        ; room to the byte, and read the first FF00h bytes of a bigger
        ; file and ran them.
        mov     ebx,dword ptr ds:[vdm_hdl]
        xor     ecx,ecx
        mov     eax,4202h                       ; seek to the end: the size
        call    k21
        jc      vl_close
        ; EAX IS THE WHOLE OF IT.  42h hands a DOS program back DX:AX
        ; and hands the kernel back a flat 32-bit position in EAX -
        ; see fn42 - so recombining a DX that nothing wrote is how the
        ; size of every .COM in the machine became a large number and
        ; every one of them stopped loading.
        cmp     eax,0FF00h
        jae     vl_nomem
        shr     eax,4
        add     eax,21h                         ; the PSP, 256 bytes of stack
        cmp     eax,1000h                       ; and one more: the file is
        jbe     vl_cneed                        ; SMALLER than the room
        mov     eax,1000h
vl_cneed:
        mov     esi,eax

        mov     ebx,dword ptr ds:[vdm_hdl]      ; and back to the start
        xor     ecx,ecx
        mov     eax,4200h
        call    k21
        jc      vl_close

        mov     ebx,esi
        call    lm_allocbig
        jc      vl_nomem
vl_got:
        mov     word ptr ds:[vdm_pspseg],ax

        movzx   edx,ax                          ; how big did we get?
        dec     edx
        shl     edx,4
        movzx   edx,word ptr [edx+RMCB_LEN]
        mov     word ptr ds:[vdm_paras],dx
        call    vdm_psp                         ; AX = seg, DX = paragraphs

        movzx   eax,word ptr ds:[vdm_pspseg]    ; and the block wears the
        mov     esi,dword ptr ds:[vdm_pathp]    ; program.s name, as DOS 4
        call    lm_setname                      ; onwards has done

        movzx   edi,word ptr ds:[vdm_pspseg]    ; read the image in behind it
        shl     edi,4
        add     edi,100h
        mov     edx,edi
        mov     ebx,dword ptr ds:[vdm_hdl]
        mov     ecx,0FF00h                      ; a .COM cannot exceed 64K
        mov     eax,3F00h
        call    k21
        jc      vl_close

        mov     ebx,dword ptr ds:[vdm_hdl]      ; done with the file
        mov     eax,3E00h
        call    k21

;--- the context a .COM expects --------------------------------------
        mov     edi,OFFSET vdm_ctx
        xor     eax,eax
        mov     ecx,V86C_SIZE / 4
        rep     stosd

        movzx   eax,word ptr ds:[vdm_pspseg]
        mov     dword ptr [vdm_ctx+V86C_CS],eax
        mov     dword ptr [vdm_ctx+V86C_DS],eax
        mov     dword ptr [vdm_ctx+V86C_ES],eax
        mov     dword ptr [vdm_ctx+V86C_SS],eax
        mov     dword ptr [vdm_ctx+V86C_EIP],100h
        mov     dword ptr [vdm_ctx+V86C_FLAGS],EFL_IF

        ; The stack goes at the top of the block, or the top of the
        ; segment if the block is bigger than one - and a zero word is
        ; pushed so that a .COM ending in RET lands on the PSP's INT 20h.
        ;
        ; THE BLOCK BEGINS AT THE PSP, so its length already counts the
        ; PSP.  This added 100h for it again, and a block under 64K had
        ; its stack 256 bytes past its end: the zero word, and every
        ; push, in the next block - its header after 238 bytes of stack.
        ; 6.22 starts the program at the top of its block (SP = BFCEh in
        ; a block of 0BFDh paragraphs, measured 2026-12-20).
        movzx   eax,word ptr ds:[vdm_paras]
        shl     eax,4
        sub     eax,2
        cmp     eax,0FFFEh
        jbe     vl_sp
        mov     eax,0FFFEh
vl_sp:
        mov     dword ptr [vdm_ctx+V86C_ESP],eax
        movzx   edi,word ptr ds:[vdm_pspseg]
        shl     edi,4
        add     edi,eax
        mov     word ptr [edi],0

        ; AL and AH are the two FCB parse codes, from the command tail
        movzx   eax,word ptr ds:[vdm_fcbax]
        mov     dword ptr [vdm_ctx+V86C_EAX],eax

        ; 20h-2Fh belong to us; everything else reflects to the BIOS
        call    vdm_traps
        popad
        clc
        ret

vl_nomem:
        mov     word ptr ds:[vdm_err],ERR_NOMEM
;---------------------------------------------------------------------
; Every way out that failed comes through here, and all of them have
; the file open: a load that gives up without closing it leaks a
; handle per attempt, and COMMAND tries four extensions before it
; decides a name is not a program.
;---------------------------------------------------------------------
vl_close:
        mov     ebx,dword ptr ds:[vdm_hdl]
        mov     eax,3E00h
        call    k21
vl_undo:
        ; The environment goes back by ADDRESS and it goes back FIRST,
        ; while it is still a block of its own.  Once vdm_psp has run
        ; it belongs to the PSP, and the owner sweep below would leave
        ; this code freeing something that is no longer there.
        movzx   eax,word ptr ds:[vdm_envseg]
        or      eax,eax
        jz      vl_u1
        call    lm_free
vl_u1:
        mov     word ptr ds:[vdm_envseg],0
        movzx   eax,word ptr ds:[vdm_pspseg]
        or      eax,eax
        jz      vl_fail
        cmp     byte ptr ds:[vdm_jftmade],0
        je      vl_nojft
        call    jft_exit                ; the handles vdm_psp inherited -
                                        ; a PSP that never runs never exits
vl_nojft:
        call    lm_freeown
        mov     word ptr ds:[vdm_pspseg],0
vl_fail:
        popad
        stc
        ret

;=====================================================================
; vl_winres - the program vl_exe is about to load is named at
;             [vdm_pathp].  If it is WIN386.EXE, or WSWAP.EXE or
;             DSWAP.EXE (below), reserve the segment RMDOS.SYS will
;             park in FIRST, so that it lies below the block that
;             program is given.
;
; WHY THERE IS NOTHING FREE WHEN WINDOWS ASKS.  WIN386.EXE is linked
; with MAXALLOC = FFFFh, so it gets every paragraph in the box - and
; keeps them: its INT 2Fh 1605h comes with nothing free, the same thing
; v0.49 learned of DOSX's 4Ah.  DOSX asks for a fixed 14E8h and leaves
; the rest, which is why standard mode never met this.  A real DOS has
; nothing to load at that moment, its EMM386 being resident; PM-DOS has
; RMDOS, and the HMA will not do for this customer: V86MMGR takes XMS
; over by planting a breakpoint on the driver's entry, which has to be
; below 1MB, and KRNL386 finds the file table by scanning memory below
; 512K.  Parked in the HMA, Windows says "Cannot install the 386
; enhanced mode XMS driver" and leaves.
;
; WHY BELOW WIN386 AND NOT ABOVE.  Handing WIN386 less than everything
; and parking RMDOS in what was left was tried first, and Windows then
; stopped with "Insufficient memory or address space to initialize
; Windows in 386 enhanced mode".  V86MMGR divides conventional memory
; at WIN386's own PSP: everything below it was there before Windows and
; is GLOBAL, one copy seen by every virtual machine; everything from
; the PSP up is LOCAL, and each machine gets its own.  A DOS above that
; line is a DOS per machine, each with its own file table and its own
; idea of the disk, which is not a thing V86MMGR will set up.  A real
; DOS is below the line because it was loaded first, and this puts
; RMDOS's segment there for the same reason: it is allocated before
; WIN386's block, first fit, so WIN386 lands above it.
;
; The block is owned by the program loading WIN386 - WIN.COM - and
; wears RMDOS's name.  park_loadrm takes it if it is still that block;
; if the park never comes, WIN.COM's exit frees it like any other.  The
; name is the whole of the test for WIN386.EXE, which is also how
; Windows recognises EMM386, SMARTDRV and the rest of its own.
;
; AND BELOW THE STANDARD-MODE SWAPPER, WSWAP.EXE, which WIN.COM loads
; in place of WIN386 and which loads DOSX.EXE - and DSWAP.EXE, its
; partner that runs the DOS programs, which swaps the same way.  Standard
; mode has room for RMDOS without this, but the room is above DOSX, and
; to run a DOS program the swapper writes every byte from just above
; itself to the top of conventional memory into a swap file, gives all
; of it back to DOS, and ends; WIN.COM runs the program there, through
; DSWAP.EXE, and then EXECs WSWAP again, which reads the file back over
; the same memory.  RMDOS was inside that: free for the DOS program to load
; over, and then put back as the swapper had copied it, in the middle
; of one of RMDOS's own calls.  Below the swapper it is not in the copy.
;=====================================================================
vl_winres:
        push    eax
        push    ebx
        push    esi
        push    edi
        mov     esi,dword ptr ds:[vdm_pathp]
        or      esi,esi
        jz      vwr_out
        mov     ebx,esi                         ; the last component
vwr_scan:
        mov     al,[esi]
        or      al,al
        jz      vwr_name
        inc     esi
        cmp     al,'\'
        je      vwr_sep
        cmp     al,'/'
        je      vwr_sep
        cmp     al,':'
        jne     vwr_scan
vwr_sep:
        mov     ebx,esi
        jmp     short vwr_scan
vwr_name:
        mov     esi,OFFSET vwr_names
vwr_nametry:
        cmp     byte ptr [esi],0
        je      vwr_out                         ; none of them
        mov     edi,ebx                         ; the last component
vwr_cmp:
        mov     al,[edi]
        cmp     al,'a'
        jb      vwr_up
        cmp     al,'z'
        ja      vwr_up
        sub     al,20h
vwr_up:
        cmp     al,[esi]
        jne     vwr_nameskip
        or      al,al
        jz      vwr_match
        inc     edi
        inc     esi
        jmp     short vwr_cmp
vwr_nameskip:
        cmp     byte ptr [esi],0                ; to the end of this name
        je      vwr_namenext
        inc     esi
        jmp     short vwr_nameskip
vwr_namenext:
        inc     esi                             ; and past it, to the next
        jmp     short vwr_nametry
vwr_match:
        ; RMDOS's 64K, RMCD.SYS's room after it when there is a CD-ROM
        ; for it to serve (PARK.INC, park_loadcd), and RMCACHE.SYS's
        ; block after that when there is a cache (park_cmparas) - in the
        ; one block, so that all of it is below WIN386 and global to
        ; every virtual machine, as MSCDEX and SMARTDRV loaded before
        ; Windows were.  What does not fit is left out: the cache first,
        ; then RMCD's room.  The cache's size is reckoned afresh for this
        ; start of Windows (park_wckb) and kept for the park.
        mov     dword ptr ds:[park_wcdef],-1
        call    park_rmalloc                    ; -> AX = the segment (PARK.INC:
        jc      vwr_out                         ; the park asks for the same
                                                ; block by the same routine).
                                                ; No room: the park will say
vwr_have:
        mov     word ptr ds:[park_resseg],ax
        movzx   edi,ax
        dec     edi
        shl     edi,4                           ; its header
        push    ax
        mov     ax,word ptr ds:[vdm_curpsp]     ; the parent's, so that the
        mov     word ptr [edi+RMCB_OWN],ax      ; parent's exit frees it
        pop     ax
        mov     esi,OFFSET vwr_rmname
        call    lm_setname                      ; and MEM says whose it is
vwr_out:
        pop     edi
        pop     esi
        pop     ebx
        pop     eax
        ret

vwr_names   db  'WIN386.EXE',0                  ; 386 enhanced mode
            db  'WSWAP.EXE',0                   ; standard mode's swappers
            db  'DSWAP.EXE',0
            db  0
vwr_rmname  db  'RMDOS.SYS',0

;=====================================================================
; The .EXE path: a header, a load module, and a table of fixups.
;
; The whole job is arithmetic and one loop.  Work out how much of the
; file is program, find somewhere to put it, read it in, then walk the
; fixup table adding the load segment to every segment word the linker
; could not know the value of.  CS:IP and SS:SP in the header are also
; relative and get the same treatment.
;
; The load module starts one paragraph past the PSP - PSP + 10h - and
; that is the value every fixup is relative to.  Get that wrong by a
; paragraph and the program runs for a while and then dies somewhere
; unrelated, which is the worst kind of wrong.
;=====================================================================
vl_exe:
;--- how big is the program? -----------------------------------------
        call    vdm_exesize                     ; -> EAX = the load module
        jc      vx_badexe                       ; header claims to be all of it
        add     eax,15
        shr     eax,4
        mov     dword ptr ds:[vdm_imgpar],eax

;--- and where does it go? -------------------------------------------
        mov     ebx,eax
        add     ebx,10h                         ; the PSP in front of it
        movzx   ecx,word ptr ds:[vdm_hdrbuf+EXE_MINALLOC]
        add     ebx,ecx
        mov     dword ptr ds:[vdm_minpar],ebx

        movzx   ecx,word ptr ds:[vdm_hdrbuf+EXE_MAXALLOC]
        add     ecx,eax
        add     ecx,10h
        cmp     ecx,0FFFFh                      ; a real-mode block cannot
        jbe     vx_ask                          ; be bigger than 1MB anyway
        mov     ecx,0FFFFh
vx_ask:
        call    vl_winres                       ; WIN386.EXE: RMDOS's segment
        cmp     word ptr ds:[vdm_hdrbuf+EXE_MAXALLOC],0
        je      vx_big                          ; load high: the largest
        mov     ebx,ecx
        call    lm_alloc
        jnc     vx_got
        ; MAXALLOC is 0FFFFh in nearly every .EXE ever linked, so that
        ; first ask nearly always fails and BX comes back holding the
        ; largest run there is.  Take it, if the program can live in it.
        ; ...and the largest run IN THE REGION THE STRATEGY NAMES, which
        ; stopped being one number the moment there were two regions.
        ; See lm_allocbig: asking globally is what would have made every
        ; DEVICEHIGH and every LOADHIGH load low without a word.
vx_big:
        mov     ebx,dword ptr ds:[vdm_minpar]
        call    lm_allocbig
        jc      vx_nomem
vx_got:
        mov     word ptr ds:[vdm_pspseg],ax
        add     ax,10h
        mov     word ptr ds:[vdm_loadseg],ax

        movzx   edx,word ptr ds:[vdm_pspseg]    ; how big did we get?
        dec     edx
        shl     edx,4
        movzx   edx,word ptr [edx+RMCB_LEN]
        mov     word ptr ds:[vdm_paras],dx

        ; MAXALLOC ZERO IS LOAD HIGH: the largest block, the PSP at its
        ; bottom and the image at its TOP, with the free paragraphs
        ; between them, as MS-DOS and RMDOS (RMMEM.INC f4B_exe) load it.
        ; A box loaded it low in a block of exactly its own size, so a
        ; program that sizes anything from that run got nothing.  The
        ; block still has to hold MINALLOC, as RMDOS has it.  6.22 does
        ; not ask, and runs a program whose stack is past the block's
        ; end (measured 2026-12-20: the next block written over).
        cmp     word ptr ds:[vdm_hdrbuf+EXE_MAXALLOC],0
        jne     vx_low
        mov     cx,word ptr ds:[vdm_pspseg]
        add     cx,dx
        sub     cx,word ptr ds:[vdm_imgpar]
        mov     word ptr ds:[vdm_loadseg],cx
vx_low:
        movzx   eax,word ptr ds:[vdm_pspseg]
        call    vdm_psp                         ; AX = seg, DX = paragraphs

        movzx   eax,word ptr ds:[vdm_pspseg]    ; and the block wears the
        mov     esi,dword ptr ds:[vdm_pathp]    ; program.s name, as DOS 4
        call    lm_setname                      ; onwards has done

;--- read the load module in, and relocate it ------------------------
; A program's fixups are found at the load segment and given the load
; segment: one number.  (An overlay's are two - vov_exe.)
        movzx   ebx,word ptr ds:[vdm_loadseg]
        mov     edx,ebx
        call    vdm_exefix
        jnc     vx_ready
        or      al,al
        jz      vl_close                        ; the file would not read
        jmp     vx_badexe                       ; a fixup outside the module
;--- the context a .EXE expects --------------------------------------
vx_ready:
        mov     ebx,dword ptr ds:[vdm_hdl]      ; done with the file
        mov     eax,3E00h
        call    k21

        mov     edi,OFFSET vdm_ctx
        xor     eax,eax
        mov     ecx,V86C_SIZE / 4
        rep     stosd

        movzx   eax,word ptr ds:[vdm_pspseg]    ; DS and ES address the PSP,
        mov     dword ptr [vdm_ctx+V86C_DS],eax ; which is where the command
        mov     dword ptr [vdm_ctx+V86C_ES],eax ; tail and the FCBs are

        movzx   edx,word ptr ds:[vdm_loadseg]
        movzx   eax,word ptr ds:[vdm_hdrbuf+EXE_CS]
        add     eax,edx
        and     eax,0FFFFh
        mov     dword ptr [vdm_ctx+V86C_CS],eax
        movzx   eax,word ptr ds:[vdm_hdrbuf+EXE_IP]
        mov     dword ptr [vdm_ctx+V86C_EIP],eax
        movzx   eax,word ptr ds:[vdm_hdrbuf+EXE_SS]
        add     eax,edx
        and     eax,0FFFFh
        mov     dword ptr [vdm_ctx+V86C_SS],eax
        movzx   eax,word ptr ds:[vdm_hdrbuf+EXE_SP]
        mov     dword ptr [vdm_ctx+V86C_ESP],eax

        mov     dword ptr [vdm_ctx+V86C_FLAGS],EFL_IF
        movzx   eax,word ptr ds:[vdm_fcbax]     ; the two FCB parse codes
        mov     dword ptr [vdm_ctx+V86C_EAX],eax
        call    vdm_traps
        popad
        clc
        ret

vx_badexe:
        mov     word ptr ds:[vdm_err],ERR_EXEFMT
        jmp     vl_close

vx_nomem:
        mov     word ptr ds:[vdm_pspseg],0      ; the program never got a block
        mov     word ptr ds:[vdm_err],ERR_NOMEM
        jmp     vl_close

;=====================================================================
; vdm_traps - which interrupt vectors the monitor is to hand back to
;             us rather than reflect into the guest's own IVT.
;
; NOT 20h-2Fh, WHICH ARE DOS'S AND GO THROUGH THE TABLE LIKE DOS'S.
; They used to be trapped here, all sixteen, and served before the
; guest's table was ever looked at - so a program that hooked INT 21h
; or INT 2Fh, which is what a TSR is, was never called.  The table
; points at the DOS vector stubs instead (vdm_stubs), and the monitor
; hands the kernel a HLT at the end of the chain.  15h is claimed for a handful of
; subfunctions only - AH=88h and AH=87h, the pre-XMS way of getting at
; extended memory, which the real BIOS would answer honestly and
; disastrously, since the memory it would offer is the memory this
; kernel is running in.  Everything else on both vectors is reflected
; straight back; see vdm_reflect.
;
; 13h is claimed OUTRIGHT, for the drives this kernel manages.  The
; disks belong to the kernel - it drives IDE controllers itself and it
; caches what it reads off them - so a guest reaching past it to the
; BIOS was reading and writing sectors behind the filesystem's back.
; The drives it does NOT manage are handed back one call at a time,
; inside the handler, where the drive number is known.
;=====================================================================
;
; 14h and 17h are claimed for MODE: a printer sent to a serial port, or
; a port with RETRY=, is served out of the kernel's table (md_lpt and
; md_com in INT21.INC) as MS-DOS's resident MODE served it.  A call for
; a port MODE has not touched is handed straight back to the guest's
; own vector, so with no settings nothing changes but the route.
; Claimed always rather than when a setting is made, because a box
; parked for a child keeps the bits it was started with.
vdm_traps:
        mov     byte ptr [vdm_ctx+V86C_TRAP+2],0B8h     ; 13h, 14h, 15h and
                                                        ; 17h: bits 3, 4, 5
                                                        ; and 7 of the byte
                                                        ; covering 10h-17h
IFDEF V86_NOMODE
        or      byte ptr [vdm_ctx+V86C_TRAP+2],1        ; ...and 10h, to hold
                                                ; the screen in text mode
ENDIF
        mov     byte ptr [vdm_ctx+V86C_TRAP+4],0        ; 20h-27h: the table's
        mov     byte ptr [vdm_ctx+V86C_TRAP+5],0        ; 28h-2Fh: the same

        ; 67h, and ONLY WHEN THERE IS A MANAGER TO ANSWER IT.  Claiming
        ; the vector on a machine with no expanded memory would mean
        ; answering as though there were one, and the honest reply to
        ; "is EMS here" is the IRET vdm_stubs plants: a program reads
        ; the vector's segment, fails to find EMMXXXX0 in it, and
        ; concludes correctly.  Bit 7 of byte 12: eight vectors to a
        ; byte, and 67h is 103.
        mov     byte ptr [vdm_ctx+V86C_TRAP+12],0
        cmp     dword ptr [ems_have],0
        je      vt_noems
        mov     byte ptr [vdm_ctx+V86C_TRAP+12],80h
vt_noems:
        ret

;=====================================================================
; vdm_stubs - the real-mode IVT's DOS vectors, and where they point.
;
; The monitor reflects an untrapped interrupt through the guest's own
; interrupt vector table at 0:0, and that table is the BIOS's - which
; has never heard of DOS.  Vectors 20h-2Fh belong to DOS, and on a
; machine that has not booted one they hold whatever the BIOS felt
; like leaving: an IRET on the careful BIOSes, nothing at all on the
; rest.
;
; So they point at the DOS vector stubs (DVS_ in PMDOS.INC): a HLT for
; each vector the kernel serves - 20h, 21h, 23h, 25h, 26h, 27h, 29h
; and 2Fh - and an IRET for the rest.  A program that hooks one and
; chains to what it found reaches the kernel through the HLT, exactly
; as it reached DOS; one that hooks nothing reaches it the same way,
; one step sooner.  vdm_dvs is what the HLT arrives at.
;
; ONCE, at boot, and NOT per DOS box.  These vectors are the machine's
; and not the box's - which is exactly what makes a TSR possible - so
; re-planting them when a box starts would quietly unhook every
; resident program the moment the next one ran.  park_restvecs puts
; them back after Windows, and plants only the STUBS again (dvs_plant),
; because RMDOS writes jumps into those.
;
; 67h IS NOT A DOS VECTOR AND IS POINTED AT AN IRET ANYWAY.  It belongs
; to expanded memory, and a machine with none leaves it exactly as the
; BIOS did - which on most BIOSes is nothing at all, so a program that
; probes for EMS by CALLING the vector rather than by reading it jumps
; to 0000:0000 and starts executing the interrupt vector table.
; Programs that do this are wrong and they exist.  ems_init overwrites
; the entry with a segment that has a name in it when there is a
; manager to name; until then an IRET is the whole of the right
; answer, and AH comes back unchanged rather than saying "no error".
;=====================================================================
DVS_C5      EQU     DVS_CCPAD + 1               ; the CALL 5 entry (dvs_c5code)
DVS_C5RET   EQU     12                          ; its call's return, from DVS_C5
C5_MAXFN    EQU     24h                         ; DOS4SRC dos\ms_table.asm, MAXCALL
vdm_stubs:
        pushad
        movzx   eax,word ptr ds:[xms_cbseg]
        or      eax,eax
        jz      vs_none                         ; no low memory, no stubs
        mov     edi,eax
        shl     edi,4
        mov     byte ptr [edi+VDMCB_IRET],0CFh  ; IRET, for 67h
        shl     eax,16
        mov     ax,VDMCB_IRET
        mov     dword ptr ds:[67h*4],eax

        cmp     word ptr ds:[dvs_seg],0         ; the stubs' own paragraphs,
        jne     vs_have                         ; owner 8 like the callback
        mov     ebx,DVS_PARAS                   ; block, bought once
        call    lm_sysalloc
        jc      vs_none
        mov     word ptr ds:[dvs_seg],ax
vs_have:
        call    dvs_plant
        ; 0000:00C0, WHERE EVERY PSP'S CALL AT 5 GOES (vdm_setmem): a
        ; jump to the CALL 5 entry, as MS-DOS keeps one there.  It is
        ; vector 30h and the first byte of 31h, which DOS has never used
        ; as vectors either.
        movzx   eax,word ptr ds:[dvs_seg]
        mov     byte ptr ds:[0C0h],0EAh         ; JMP FAR
        mov     word ptr ds:[0C1h],DVS_C5
        mov     word ptr ds:[0C3h],ax
        shl     eax,16                          ; seg:0, the stub for 20h
        mov     edi,20h * 4
        mov     ecx,DVS_COUNT
vs_one:
        mov     dword ptr ds:[edi],eax
        add     eax,DVS_LEN
        add     edi,4
        loop    vs_one
vs_none:
        popad
        ret

;---------------------------------------------------------------------
; mouse_boot - the INT 33h stub's paragraphs, bought once like the DOS
;              vectors' and for the same reason, and handed to PMIO's
;              mouse driver with the three things it cannot find out
;              for itself: where a DPMI client's INT 33h still goes, and
;              which native program is running and whether it is inside
;              a handler of the kernel's.  A failed allocation still
;              gives native programs their mouse; only boxes go without.
;---------------------------------------------------------------------
mouse_boot:
        pushad
        mov     ebx,MS_PARAS
        call    lm_sysalloc
        jnc     mb_have
        xor     eax,eax
mb_have:
        mov     edi,OFFSET dst_33
        mov     esi,OFFSET r3_depth
        mov     edx,OFFSET r3_calldep
        call    dword ptr ds:[IOS_MSINIT]
        popad
        ret

;---------------------------------------------------------------------
; bus_boot - the same again for INT 4Bh, where a driver asks PMIO what
;            a buffer's physical address is (IO\VDS.INC), and the two
;            things PMIO has to be told about the DPMI host before it
;            can hand a client its card's interrupt (IO\VPIC.INC).
;---------------------------------------------------------------------
bus_boot:
        pushad
        mov     ebx,BUS_PARAS
        call    lm_sysalloc
        jnc     bb_have
        xor     eax,eax
bb_have:
        mov     ebx,OFFSET dpmi_pmvec
        mov     ecx,OFFSET dpmi_active
        mov     edx,OFFSET dpmi_is32
        call    dword ptr ds:[IOS_BUSINIT]
        mov     dword ptr ds:[dpmi_pvif],eax    ; and what PMIO has to tell us
        popad
        ret

;---------------------------------------------------------------------
; dvs_plant - write the sixteen stubs and the ^C pad.  Everything
;             preserved.
;---------------------------------------------------------------------
dvs_plant:
        pushad
        movzx   edi,word ptr ds:[dvs_seg]
        or      edi,edi
        jz      dvp_none
        shl     edi,4
        mov     esi,OFFSET dvs_served
        mov     ecx,DVS_COUNT
dvp_one:
        mov     dword ptr [edi],909090CFh       ; IRET, and NOPs to the end
        mov     byte ptr [edi+4],90h
        cmp     byte ptr [esi],0
        je      dvp_next
        mov     word ptr [edi],0CFF4h           ; HLT, then an IRET no one reaches
dvp_next:
        inc     esi
        add     edi,DVS_LEN
        loop    dvp_one
        mov     byte ptr [edi],0F4h             ; DVS_CCPAD
        inc     edi                             ; DVS_C5, right behind it
        mov     esi,OFFSET dvs_c5code
        mov     ecx,DVS_C5LEN
        cld
        rep     movsb
dvp_none:
        popad
        ret

; Which of 20h-2Fh the kernel answers: a HLT.  The rest are an IRET.
; 22h is an address and never called; 24h unhooked is the kernel's own
; question (crit_hooked); 28h and 2Ah-2Eh have nothing behind them on
; DOS either unless a program hooks them.
dvs_served  db  1, 1, 0, 1, 0, 1, 1, 1          ; 20h - 27h
            db  0, 1, 0, 0, 0, 0, 0, 1          ; 28h - 2Fh

; THE CALL 5 ENTRY, in the stubs' spare bytes behind the ^C pad, which
; 0000:00C0 jumps to (vdm_stubs) and so the far call at every PSP's 5
; (vdm_setmem).  Thirteen bytes of real-mode code, the same at the
; prompt and under Windows, with no HLT of their own: they take the far
; call's frame apart, AH = CL, and call the INT 21h stub with an
; interrupt's frame.  At the prompt that stub's HLT is the kernel's,
; and vdm_h21 knows a CALL 5 by where the stub returns to (DVS_C5 +
; DVS_C5RET): CL 00h-24h is served, a higher CL refused, as 6.22's.
; Under Windows the stub is RMDOS's jump by then (rd_vecs) and CL is
; not checked.  No HLT, because under standard-mode Windows this runs
; in real mode, where a HLT waits for an interrupt.
dvs_c5code  db      66h, 58h                    ; pop eax: far IP, far CS
            db      58h                         ; pop ax: EAX = far CS:near IP
            db      66h, 50h                    ; push eax: a RETF to it
            db      8Ah, 0E1h                   ; mov ah,cl
            db      9Ch                         ; pushf
            db      0Eh                         ; push cs
            db      0E8h                        ; call DVS_LEN, the INT 21h stub
            dw      DVS_LEN - (DVS_C5 + DVS_C5RET)
.ERRNZ  ($ - dvs_c5code) - DVS_C5RET, <DVS_C5RET is not where the CALL 5 entry's call returns>
            db      0CBh                        ; retf
DVS_C5LEN   EQU     $ - dvs_c5code
.ERRNZ  (DVS_C5 + DVS_C5LEN) GT (DVS_PARAS * 16), <the CALL 5 entry is past the stubs' paragraphs>

;---------------------------------------------------------------------
; dvs_which - is the context standing on one of the stubs' HLTs?  CF
;             clear if so, with EAX = the vector, or 0 for the ^C pad.
;---------------------------------------------------------------------
dvs_which:
        push    ecx
        push    edx
        movzx   eax,word ptr ds:[dvs_seg]
        or      eax,eax
        jz      dvw_no
        cmp     dword ptr [vdm_ctx+V86C_CS],eax
        jne     dvw_no
        mov     eax,dword ptr [vdm_ctx+V86C_EIP]
        cmp     eax,DVS_CCPAD
        je      dvw_pad
        ja      dvw_no
        cmp     eax,DVS_LEN             ; the second stub is INT 21h's, and
        je      dvw_21                  ; nearly every halt here is that one:
        xor     edx,edx                 ; no divide for it (dvs_served says 1)
        mov     ecx,DVS_LEN
        div     ecx
        or      edx,edx
        jnz     dvw_no                           ; not the first byte of one
        cmp     byte ptr [dvs_served+eax],0
        je      dvw_no                           ; an IRET, which cannot halt
        add     eax,20h
        pop     edx
        pop     ecx
        clc
        ret
dvw_21:
        mov     eax,21h
        pop     edx
        pop     ecx
        clc
        ret
dvw_pad:
        xor     eax,eax
        pop     edx
        pop     ecx
        clc
        ret
dvw_no:
        pop     edx
        pop     ecx
        stc
        ret

;---------------------------------------------------------------------
; vdm_cpush - AX onto the guest's stack, through vdm_ctx.
; vdm_cpop  - EAX = a word off it.
; vdm_ciret - an IRET done to vdm_ctx: IP, CS and FLAGS off the stack.
;
; A stub is reached by an INT, or by a hook's PUSHF / CALL FAR, and
; either way the caller's return frame is on top of the guest's stack.
; Taking it off FIRST leaves the context exactly as the monitor used to
; hand it over when it trapped the INT - IP past the instruction, the
; caller's own flags - so everything that served a trapped INT 21h
; serves one that came through the table, unchanged.
;---------------------------------------------------------------------
vdm_cpush:
        push    ebx
        push    edx
        mov     edx,dword ptr [vdm_ctx+V86C_ESP]
        sub     dx,2
        mov     dword ptr [vdm_ctx+V86C_ESP],edx
        movzx   ebx,dx
        mov     edx,dword ptr [vdm_ctx+V86C_SS]
        shl     edx,4
        add     ebx,edx
        mov     [ebx],ax
        pop     edx
        pop     ebx
        ret

vdm_cpop:
        push    ebx
        push    edx
        mov     edx,dword ptr [vdm_ctx+V86C_ESP]
        movzx   ebx,dx
        add     dx,2
        mov     dword ptr [vdm_ctx+V86C_ESP],edx
        mov     edx,dword ptr [vdm_ctx+V86C_SS]
        shl     edx,4
        add     ebx,edx
        movzx   eax,word ptr [ebx]
        pop     edx
        pop     ebx
        ret

vdm_ciret:
        push    eax
        call    vdm_cpop
        mov     dword ptr [vdm_ctx+V86C_EIP],eax
        call    vdm_cpop
        mov     dword ptr [vdm_ctx+V86C_CS],eax
        call    vdm_cpop
        mov     dword ptr [vdm_ctx+V86C_FLAGS],eax
        pop     eax
        ret

;=====================================================================
; vdm_lolinit - build the list of lists a 16-bit guest can follow.
;
; Below 1MB because a real-mode program cannot hold a pointer to
; anywhere else, and out of the DOS arena marked owner 8 - the same
; way xms_init pays for its callback paragraph.  No PSP is ever 8, so
; the exit sweeps walk past it and it lives as long as the machine.
; Four paragraphs is the whole cost, and MEM reporting them gone is
; the truth: real DOS spends conventional memory on this structure too.
;
; ONCE, at boot.  Nothing in it changes per box, and the two drive
; counts that CAN change are written by vdm_lol when it is asked.
;
; See the GLOL_ block in PMDOS.INC for what each field says and why
; some of the pointers deliberately say nothing at all.
;=====================================================================
vdm_lolinit:
        pushad
        ; IT IS NOT TAKEN OUT OF THE ARENA ANY MORE.  This used to call
        ; lm_sysalloc, which put the list of lists five paragraphs
        ; ABOVE the first MCB - inside the memory it describes, which
        ; no real DOS does and which MEM sizes by subtracting.  See
        ; DOSDATA in PMDOS.INC.  A fixed address below the arena is
        ; also one less thing that can fail at boot.
        mov     ax,DOSDATA_SEG
        mov     word ptr ds:[vdm_lolseg],ax
        mov     edi,DOSDATA

        ; ZERO IT FIRST.  Everything below writes the fields PM-DOS
        ; means to publish, and what is left over used to be whatever
        ; the paragraph held at boot - which a program reading a fixed
        ; offset in the DOS data segment reads as an answer.  That is
        ; not a hypothetical: UMB_HEAD at 8Ch is exactly such a field,
        ; and MEM believed it.
        push    edi
        push    ecx
        xor     eax,eax
        mov     ecx,DOSDATA_SIZE / 4
        rep     stosd
        pop     ecx
        pop     edi

        ; DOS 5's version word at offset 4, which SHARE and VSHARE read
        ; before they believe anything else here - see DOSDATA.
        mov     word ptr [edi+GLOL_DOSVER],1

        ; THE ONE FIELD THAT IS A CONTRACT.  The guest's arena starts
        ; at V86_TPA, which is where lm_init put the first header - and
        ; NOT at ARENA_BASE, which is what fn52 publishes to a 32-bit
        ; caller.  Those are two different arenas and this is the whole
        ; reason a guest could not be given the kernel's answer.
        mov     word ptr [edi+GLOL_MCBSEG],V86_TPA_SEG

        ; The structures PM-DOS does not have, said plainly - and the
        ; drive parameter blocks, which it has once vdm_dpbfresh has
        ; looked at the volumes, on the first 52h.
        mov     eax,0FFFFFFFFh
        mov     [edi+GLOL_DPB],eax
        mov     [edi+GLOL_BUFFERS],eax
        mov     [edi+GLOL_FCB],eax

        ; ...AND ONE IT HAS NOW: the current directory array, whose
        ; entries vdm_cdsfresh writes whenever 52h is asked.  It said
        ; FFFF:FFFF until 2026-10-06, and Windows for Workgroups' Setup
        ; read its current directories out of whatever was there and
        ; found SUBST and JOIN in force - and stopped to ask about them.
        movzx   eax,word ptr ds:[vdm_lolseg]
        shl     eax,16
        mov     ax,GCDS_OFF
        mov     [edi+GLOL_CDS],eax

        ; ...AND ONE THAT IT DOES, because FFFF:FFFF was not an
        ; honest answer for this one - it is a CHAIN HEAD, and a
        ; walker does not read it as "nothing here", it follows it.
        ; Two blocks, the second terminated the way DOS terminates one,
        ; with GSFT_ENTRIES entries between them that the zero-fill above
        ; has already made "not open".  See GSFT_ in PMDOS.INC for what
        ; this cost and what it bought; vdm_lolfresh shares FILES= out
        ; between the two.
        movzx   eax,word ptr ds:[vdm_lolseg]
        shl     eax,16
        mov     ax,GSFT2_OFF
        mov     dword ptr ds:[GSFT_BASE + GSFT_NEXT],eax
        mov     word ptr ds:[GSFT_BASE + GSFT_COUNT],GSFT_N1
        mov     dword ptr ds:[GSFT2_BASE + GSFT_NEXT],0FFFFFFFFh
        mov     word ptr ds:[GSFT2_BASE + GSFT_COUNT],GSFT_N2
        mov     ax,GSFT_OFF
        mov     [edi+GLOL_SFT],eax

        ; CON POINTS AT THE REAL CON HEADER.  It said GLOL_CON, which is
        ; this field's own offset, so the console device was a far
        ; pointer to itself until the layout moved under it (2026-10-06).
        ;
        ; AND CLOCK$ AT ITS HEADER, the chain's last (vdm_devlist), as
        ; MS-DOS 6.22's LoL+08h points at its CLOCK$ header (measured,
        ; CLK54.TXT 2.6).  The kernel serves CLOCK$ (dev_tab); the
        ; header is for the walkers - MEM, MSD, PMD - and for 4407h's
        ; critical error (CRITERR.INC crit_clock).  It said FFFF:FFFF,
        ; with no header to point at, until 2026-12-21 (AFTER-REVIEW
        ; item 54 Q3).
        movzx   eax,word ptr ds:[vdm_lolseg]
        shl     eax,16
        mov     ax,GLOL_HCLOCK
        mov     [edi+GLOL_CLOCK],eax
        mov     ax,GLOL_HCON
        mov     [edi+GLOL_CON],eax

        mov     word ptr [edi+GLOL_MAXSEC],512
        mov     word ptr [edi+GLOL_PROTFCB],0
        mov     byte ptr [edi+GLOL_NBLOCK],0    ; vdm_lol fills all three of
        mov     byte ptr [edi+GLOL_LASTDRV],LD_DEFAULT
        mov     byte ptr [edi+GLOL_NJOIN],0

        ; THE DOS 5 TAIL.  Four of these are "nothing here", said at
        ; the offset a reader will look at rather than left as whatever
        ; the device headers used to spell there; three are answers
        ; PM-DOS has always known and had nowhere to put.
        mov     word ptr [edi+GLOL_SPECIAL],0
        ; SETVER's table: 0:0 until SETVER.EXE's INIT points it at its
        ; own copy.  ZERO and not FFFF:FFFF, because zero is what
        ; MS-DOS's EXEC tests for before it walks the table, and a
        ; reader that takes FFFF:FFFF for a table walks the HMA.
        mov     dword ptr [edi+GLOL_SETVER],0
        mov     word ptr [edi+GLOL_CPFIX],0
        mov     word ptr [edi+GLOL_A20PSP],0

        ; NO DISK BUFFERS, AND THAT IS THE TRUE ANSWER RATHER THAN A
        ; MODEST ONE.  A DOS buffer is a 528-byte sector cache in
        ; conventional memory that BUFFERS= sizes; PM-DOS caches whole
        ; clusters and FAT windows above 1MB instead, so a program
        ; costing the arena out finds none here because none of it is
        ; down there to find.  Saying "20" would spend 10K of somebody
        ; else's arithmetic on memory that is not missing.
        mov     word ptr [edi+GLOL_NBUF],0
        mov     word ptr [edi+GLOL_NLOOK],0

        ; The boot drive (GLOL_BOOTDRV) is not known yet: the disks
        ; have not been scanned.  boot_setletter (FAT.INC) writes it
        ; when it is, and again if CDROM= moves a start-up CD-ROM.

        mov     byte ptr [edi+GLOL_DWMOVE],1    ; a 386 is the entry price

        ; Extended memory in KB, saturated, because the field is a
        ; word and the machines this runs on are bigger than one - the
        ; same clamp xms_cap16 makes for the same reason.
        mov     eax,dword ptr ds:[GV_MEMKB]
        cmp     eax,0FFFFh
        jbe     vli_extok
        mov     eax,0FFFFh
vli_extok:
        mov     [edi+GLOL_EXTMEM],ax

        ; WHERE UPPER MEMORY BEGINS, WHICH IS NOWHERE.  FFFFh is DOS's
        ; own "not initialised", and no segment can be at or above it,
        ; so every block in the chain is conventional memory.  See the
        ; comment on GLOL_UMBHEAD: this single word is what MS-DOS
        ; 6.22's MEM.EXE classifies the entire arena by.
        mov     word ptr [edi+GLOL_UMBHEAD],0FFFFh

        mov     byte ptr [edi+GLOL_RETF],0CBh   ; RETF

        ; The odds and ends the other pointer-answering calls hand
        ; back.  The media byte is written per call by fn1B; the DBCS
        ; table is a zero word and never changes, because "no lead
        ; bytes" is the whole of what it has to say.
        mov     byte ptr [edi+GLOL_MEDIA],0
        mov     word ptr [edi+GLOL_DBCS],0

        ; And the device chain, built from a table so that five headers
        ; cannot drift apart.  NUL is first because the list of lists
        ; anchors there and because DEVICE= will insert behind it.
        mov     esi,OFFSET vdm_devlist
vli_dev:
        movzx   edx,word ptr [esi]              ; where this header goes
        cmp     dx,0FFFFh
        je      vli_devdone
        add     edx,edi

        movzx   eax,word ptr [esi+2]            ; and where the next one is
        cmp     ax,0FFFFh
        je      vli_devlast
        movzx   ecx,word ptr ds:[vdm_lolseg]
        shl     ecx,16
        or      eax,ecx                         ; a far pointer to it
        jmp     short vli_devnext
vli_devlast:
        mov     eax,0FFFFFFFFh                  ; the chain ends here
vli_devnext:
        mov     [edx+DEVH_NEXT],eax

        mov     ax,[esi+4]
        mov     [edx+DEVH_ATTR],ax

        ; Both driver entries are FAR CALL targets and both point at
        ; the same RETF.  PM-DOS's devices are 32-bit code inside the
        ; kernel, not real-mode drivers taking request packets, so
        ; there is nothing here to call - and a return that does
        ; nothing is the only honest thing to put at an address that
        ; has to exist.  Walkers READ these; nothing calls them.
        mov     word ptr [edx+DEVH_STRAT],GLOL_RETF
        mov     word ptr [edx+DEVH_INTR],GLOL_RETF

        push    esi
        add     esi,6                           ; the eight-byte name
        lea     ebx,[edx+DEVH_NAME]
        mov     ecx,8
vli_name:
        mov     al,[esi]
        mov     [ebx],al
        inc     esi
        inc     ebx
        dec     ecx
        jnz     vli_name
        pop     esi

        add     esi,VDMDEV_LEN
        jmp     short vli_dev
vli_devdone:

        ; THE COUNTRY TABLES - see GNLS_ in PMDOS.INC for why they are
        ; here at all.  Uppercase first: code page 437's, as MS-DOS has
        ; it built in and as COUNTRY.SYS has it for the United States
        ; (vdm_nlsup437).  It was the identity while the kernel folded
        ; a to z in a file name and nothing else; a file name is folded
        ; by this table now (nls_upname, NLS.INC), and 6520h and FIND /I
        ; answer from the same bytes.
        mov     edi,DOSDATA + GNLS_UPCASE
        mov     word ptr [edi],128
        add     edi,2
        mov     esi,OFFSET vdm_nlsup437
        mov     ecx,128 / 4
        rep     movsd

        ; The filename terminators, exactly as MS-DOS 6 lays them out.
        mov     esi,OFFSET vdm_nlsterm
        mov     edi,DOSDATA + GNLS_TERM
        mov     ecx,GNLS_TERMLEN
        rep     movsb

        ; The collating sequence: a character's weight is itself, except
        ; that a small letter weighs what its capital does and CP437's
        ; accented letters weigh what their base letters do.  That is why
        ; DOS's SORT has always been case-blind, and SORT is what reads
        ; this.
        mov     edi,DOSDATA + GNLS_COLLATE
        mov     word ptr [edi],256
        add     edi,2
        xor     eax,eax
vli_col:
        mov     dl,al
        cmp     al,'a'
        jb      vli_colacc
        cmp     al,'z'
        ja      vli_colacc
        sub     dl,20h
        jmp     short vli_colput
vli_colacc:
        cmp     al,80h
        jb      vli_colput
        cmp     al,80h + GNLS_ACCENTS - 1
        ja      vli_colput
        mov     dl,byte ptr [vdm_nlsacc + eax - 80h]
vli_colput:
        mov     [edi],dl
        inc     edi
        inc     al
        jnz     vli_col

        ; THE CASE MAP: what the FAR CALL in the country block reaches.
        ; A program hands it a character in AL from 80h up and gets the
        ; capital back, out of the table above - which is the United
        ; States' until COUNTRY= puts another country's there, and so
        ; this needs writing only once.
        ;
        ;       cmp al,80h / jb done / push bx
        ;       mov bx,GNLS_UPCASE + 2 - 80h / xlat cs:[bx]
        ;       pop bx / done: retf
        mov     edi,DOSDATA + GNLS_CASEMAP
        mov     dword ptr [edi],0772803Ch
        mov     byte ptr [edi+4],53h
        mov     byte ptr [edi+5],0BBh
        mov     word ptr [edi+6],GNLS_UPCASE + 2 - 80h
        mov     dword ptr [edi+8],0CB5BD72Eh

        ; AND WHERE INT 09h ENDS IN A DOS BOX UNDER KEYB: a HLT the
        ; keyboard driver answers (kb_hlt, IO\KEYBD.INC).  Nothing
        ; points at it until KEYB loads a layout.
        mov     dword ptr ds:[DOSDATA + GNLS_KBSTUB],9090CFF4h
        mov     byte ptr ds:[DOSDATA + GNLS_KBSTUB + 4],90h

        ; AND DOS'S INT 1Bh, which IO.SYS sets as it starts (mscon.asm,
        ; cbreak).  The BIOS calls it for the Break key, and all it does
        ; is mark the key, which the console reads as a ^C (kb_getchar,
        ; IO\KEYBD.INC).  A DOS box's program that hooks INT 1Bh finds
        ; this, and the ^C follows only if the program passes the call
        ; on - which is how a program keeps Ctrl-Break to itself.  Real
        ; code that writes a byte, so it works wherever INT 1Bh is
        ; called from: a box, a BIOS call, or RMDOS under Windows.
        ;
        ;       mov byte ptr cs:[GNLS_BRKFLAG],3 / iret
        mov     edi,DOSDATA + GNLS_BRKSTUB
        mov     byte ptr [edi],2Eh
        mov     word ptr [edi+1],06C6h
        mov     word ptr [edi+3],GNLS_BRKFLAG
        mov     word ptr [edi+5],0CF03h
        mov     dword ptr ds:[1Bh * 4],(DOSDATA_SEG SHL 16) + GNLS_BRKSTUB

        popad
        ret
IF GNLS_MAPLEN NE 12
        .ERR    <vdm_lolinit writes a twelve-byte case map>
ENDIF
IF GNLS_KBSTUB LT GNLS_CASEMAP + GNLS_MAPLEN
        .ERR    <GNLS: the INT 09h stub is on top of the case map>
ENDIF
IF GNLS_BRKSTUB LT GNLS_KBSTUB + GNLS_STUBLEN
        .ERR    <GNLS: the INT 1Bh handler is on top of the INT 09h stub>
ENDIF
IF GNLS_BRKLEN NE 7
        .ERR    <vdm_lolinit writes a seven-byte INT 1Bh handler>
ENDIF
IF GNLS_BRKFLAG LT GNLS_BRKSTUB + GNLS_BRKLEN
        .ERR    <GNLS: the Break key's mark is inside the INT 1Bh handler>
ENDIF
IF GNLS_END LT GNLS_BRKFLAG + 1
        .ERR    <GNLS: the INT 1Bh handler runs past the end of the tables>
ENDIF

; What 6505h hands back, byte for byte MS-DOS 6's: the table's length,
; three bytes of permissible range (01h, lowest, highest), an excluded
; range (00h, 00h-20h), and the characters that end a file name.
vdm_nlsterm:
        dw      22
        db      01h, 00h, 0FFh
        db      00h, 00h, 20h
        db      02h, 14
        db      '."/\[]:|<>+=;,'

; The collating weight of 80h-A5h, CP437's accented letters and its
; currency signs: each letter sorts with its base letter, each currency
; sign with '$'.
vdm_nlsacc:
        db      'CUEAAAACEEEIIIAAEAAOOOUUYOU$$$$$AIOUNN'

; The chain, in DOS's own order: NUL, CON, AUX, PRN, CLOCK$.  Each row
; is where the header goes, where the NEXT one is, the attribute word,
; and the eight-byte name.  FFFFh in the second column means the chain
; ends; FFFFh in the first ends the table.  CLOCK$ came on 2026-12-21
; (AFTER-REVIEW item 54 Q3): MS-DOS 6.22's follows PRN (measured,
; CLK54.TXT 2.6), and its disks and ports, which have no headers here,
; follow it.
;
; This is the order MS-DOS used and it is worth keeping even though
; nothing depends on it yet: software that expects NUL first and CON
; second is software that was written against DOS, and matching it
; costs nothing.
VDMDEV_LEN      EQU     14              ; two words, attributes, eight bytes

vdm_devlist:
        dw  GLOL_HNUL, GLOL_HCON
        dw  DEV_ATTR_NUL
        db  'NUL     '
        dw  GLOL_HCON, GLOL_HAUX
        dw  DEV_ATTR_CON
        db  'CON     '
        dw  GLOL_HAUX, GLOL_HPRN
        dw  DEV_ATTR_AUX
        db  'AUX     '
        dw  GLOL_HPRN, GLOL_HCLOCK
        dw  DEV_ATTR_PRN
        db  'PRN     '
        dw  GLOL_HCLOCK, 0FFFFh
        dw  DEV_ATTR_CLOCK
        db  'CLOCK$  '
        dw  0FFFFh

;=====================================================================
; vdm_push - put the running program's identity on the nesting stack.
; vdm_pop  - take it off again.
;
; What a "program" is here is five things: the V86 context, the PSP and
; environment segments, the block size, and the owner id the kernel
; charges its files and memory to.  Between a push and its pop the
; singletons belong to somebody else entirely.
;
; The push at depth 0 saves an empty context and a PSP that has already
; been replaced by the load - neither is ever looked at.  What it saves
; that MATTERS is cur_own and dta_ptr, which belong to the 32-bit shell
; and have to come back exactly.
;=====================================================================
;--- vdm_fsave - the running program into the VF_ frame at EDI: the
;--- context, and the nine that go with it.  EDI is kept; EAX, ECX and
;--- ESI are used.  vdm_push's frames and 4Bh AL=1's vdm_lframe are both
;--- filled here, so a field added to the frame is added once.
vdm_fsave:
        push    edi
        mov     esi,OFFSET vdm_ctx
        mov     ecx,V86C_SIZE / 4
        rep     movsd
        pop     edi
        mov     eax,dword ptr [cur_own]
        mov     [edi+VF_OWN],eax
        mov     eax,dword ptr [dta_ptr]
        mov     [edi+VF_DTA],eax
        mov     ax,word ptr ds:[vdm_pspseg]
        mov     [edi+VF_PSPSEG],ax
        mov     ax,word ptr ds:[vdm_envseg]
        mov     [edi+VF_ENVSEG],ax
        mov     ax,word ptr ds:[vdm_paras]
        mov     [edi+VF_PARAS],ax
        mov     ax,word ptr ds:[vdm_curpsp]
        mov     [edi+VF_CURPSP],ax
        mov     ax,word ptr ds:[vdm_parpsp]
        mov     [edi+VF_PARPSP],ax
        mov     eax,dword ptr ds:[vdm_dtaoff]
        mov     [edi+VF_DTAOFF],eax
        mov     eax,dword ptr ds:[vdm_dtaflat]
        mov     [edi+VF_DTAFLAT],eax
        ret

;--- vdm_frest - the VF_ frame at ESI made the running program again.
;--- ESI is kept; EAX, ECX and EDI are used.
vdm_frest:
        push    esi
        mov     edi,OFFSET vdm_ctx
        mov     ecx,V86C_SIZE / 4
        rep     movsd
        pop     esi
        mov     eax,[esi+VF_OWN]
        mov     dword ptr [cur_own],eax
        mov     eax,[esi+VF_DTA]
        mov     dword ptr [dta_ptr],eax
        mov     ax,[esi+VF_PSPSEG]
        mov     word ptr ds:[vdm_pspseg],ax
        mov     ax,[esi+VF_ENVSEG]
        mov     word ptr ds:[vdm_envseg],ax
        mov     ax,[esi+VF_PARAS]
        mov     word ptr ds:[vdm_paras],ax
        mov     ax,[esi+VF_CURPSP]
        mov     word ptr ds:[vdm_curpsp],ax
        mov     ax,[esi+VF_PARPSP]
        mov     word ptr ds:[vdm_parpsp],ax
        mov     eax,[esi+VF_DTAOFF]
        mov     dword ptr ds:[vdm_dtaoff],eax
        mov     eax,[esi+VF_DTAFLAT]
        mov     dword ptr ds:[vdm_dtaflat],eax
        ret

vdm_push:
        pushad
        mov     eax,dword ptr ds:[vdm_depth]
        cmp     eax,VDM_MAXNEST
        jae     vpu_full
        imul    eax,VF_LEN
        add     eax,OFFSET vdm_stack
        mov     edi,eax

        call    vdm_fsave                       ; the context, whole, and
                                                ; the nine that go with it


        ; And its floating-point state, which is in the registers the
        ; next program is about to have (FPSTATE.INC).
        mov     eax,dword ptr ds:[vdm_depth]
        add     eax,FPS_BOX
        call    fps_keep

        inc     dword ptr ds:[vdm_depth]
        popad
        clc
        ret
vpu_full:
        popad
        stc
        ret

vdm_pop:
        pushad
        ; One level is leaving, so whatever it decided about its own
        ; memory is settled.  Cleared here rather than where it is set
        ; because a resident program takes the exit that SKIPS the
        ; sweep, and this is the one instruction both exits pass.
        mov     dword ptr ds:[vdm_resident],0
        dec     dword ptr ds:[vdm_depth]
        mov     eax,dword ptr ds:[vdm_depth]
        imul    eax,VF_LEN
        add     eax,OFFSET vdm_stack
        mov     esi,eax

        call    vdm_frest


        mov     eax,dword ptr ds:[vdm_depth]    ; and its floating-point
        add     eax,FPS_BOX                     ; state, whatever the one
        call    fps_back                        ; that is leaving left
        popad
        ret

;=====================================================================
; vdm_newid - give the just-loaded program an identity of its own.
;
; A fresh owner id, so that the files it opens and the memory it takes
; are its own to lose - without this they would belong to whoever
; started it and outlive it.  And a DTA at its own PSP+80h, the DOS
; default: otherwise the guest's directory searches would fill in the
; DTA of its caller, which for the usual one is COMMAND.COM in the
; middle of a FOR loop.
;=====================================================================
vdm_newid:
        pushad
        mov     dword ptr ds:[vdm_resident],0   ; a program that has just
                                                ; started has not kept
                                                ; anything yet
        mov     eax,dword ptr [next_own]
        mov     dword ptr [cur_own],eax
        inc     eax
        mov     dword ptr [next_own],eax

        movzx   eax,word ptr ds:[vdm_pspseg]
        mov     word ptr ds:[vdm_curpsp],ax     ; what 51h/62h answer, until
                                                ; a program moves it with 50h
        call    vdm_dtapsp                      ; the DTA at its 80h
        call    vdm_ivtkeep                     ; and the vectors it starts
                                                ; with - see vdm_ivtback
        call    vdm_txtkeep                     ; and the text screen it
        popad                                   ; starts on - see vdm_scrtext
        ret

;--- vdm_dtapsp - the DTA at PSP:0080, EAX = the PSP's segment, noted
;--- with its offset as vdm_setdta notes one, for the FCB calls.  A
;--- program starting (vdm_newid) and 4Bh AL=1's child (vc_load1).  EAX
;--- is used.
vdm_dtapsp:
        shl     eax,4
        add     eax,RSP_TAIL
        mov     dword ptr [dta_ptr],eax
        mov     dword ptr ds:[vdm_dtaflat],eax
        mov     dword ptr ds:[vdm_dtaoff],RSP_TAIL
        ret

;=====================================================================
; vdm_txtkeep - the screen as a program starts, if it is in a text
;               mode: the mode and its rows, for vdm_scrtext to set
;               again.  A program started on a graphics screen leaves
;               the one before it.  Once at boot as well (dos_entry), so
;               that a mono card's 7 is there before any program runs.
;               Everything preserved.
;
; A DOS program reaches video memory at A0000h and B8000h, and a chip
; whose linear memory the kernel switched on for a native program
; (VCHIP.INC) may not answer there: the switch goes off here.
;=====================================================================
vdm_txtkeep:
        call    vch_off
        push    eax
        mov     al,byte ptr ds:[BDA_VMODE]
        and     al,7Fh
        cmp     al,3
        jbe     vtk_text
        cmp     al,7
        jne     vtk_out
vtk_text:
        mov     byte ptr ds:[vdm_txtmode],al
        mov     al,byte ptr ds:[BDA_VROWS]      ; one short, as the BDA keeps
        inc     al                              ; it
        mov     byte ptr ds:[vdm_txtrows],al
vtk_out:
        pop     eax
        ret

;=====================================================================
; vdm_ivtinit - once, from dos_entry, after arena_init: room for a copy
;               of the vector table at every level a box can nest to.
;               The kernel's own memory, for fps_boot's reason - 8K the
;               image has no room for, and nothing in it until a program
;               starts.  None to be had leaves vdm_ivtsave 0, and a
;               program's vectors are then left as it leaves them.
;=====================================================================
vdm_ivtinit:
        pushad
        mov     ebx,VDM_MAXNEST * 400h
        call    arena_sysalloc
        jc      vvi_out
        mov     dword ptr ds:[vdm_ivtsave],eax
vvi_out:
        popad
        ret

;=====================================================================
; vdm_ivtkeep - the real-mode vector table as the program at this level
;               starts, into that level's copy (vdm_ivtsave).  All 256:
;               what a program may leave hooked is not only the timer.
;               And a stub whose program has put itself first again goes
;               to the old one for good, before this program can take
;               the vector (DEVLOAD.INC, dl_hidemote).  Registers
;               preserved.
;=====================================================================
vdm_ivtkeep:
        pushad
        call    dl_hidemote
        call    vdm_ivtcopy
        jc      vvk_out
        mov     edi,eax
        xor     esi,esi                         ; 0:0, read: the null trap
        mov     ecx,256                         ; watches for writes only
        cld
        rep     movsd
vvk_out:
        popad
        ret

;---------------------------------------------------------------------
; vdm_ivtcopy - EAX -> the copy of the vector table for the level that
;               is running (vdm_ivtkeep), flat.  CF if there is none: no
;               room was had for the copies, or no program runs.
;---------------------------------------------------------------------
vdm_ivtcopy:
        mov     eax,dword ptr ds:[vdm_depth]    ; 1 to VDM_MAXNEST while a
        dec     eax                             ; program runs: 0 (no box) is
        cmp     eax,VDM_MAXNEST                 ; FFFFFFFFh here, and no copy
        jae     vic_none
        cmp     dword ptr ds:[vdm_ivtsave],0
        je      vic_none
        shl     eax,10                          ; 400h bytes a level
        add     eax,dword ptr ds:[vdm_ivtsave]
        clc
        ret
vic_none:
        stc
        ret

;=====================================================================
; vdm_run - run the loaded guest until it terminates.
;=====================================================================
vdm_run:
        pushad
        call    vdm_newid                       ; (vdm_exec pushed the frame
                                                ; this run goes back to)

        mov     dword ptr ds:[vdm_exit],0
        mov     dword ptr ds:[vdm_extype],VDX_NORMAL
        mov     dword ptr ds:[vdm_busy],1
        mov     byte ptr ds:[GV_BOX1B],GVB_BOX  ; for the Break key (kb_break)
        call    xms_a20reset                    ; a fresh box, a shut gate
        call    dword ptr ds:[IOS_KBBOX]        ; ...and no scan codes left
                                                ; over from the last one

        ; Where to unwind to if the guest has to be killed from
        ; underneath - see vdm_abort.  The InDOS depth is part of that
        ; picture: an abort can happen with a guest's k21 call open,
        ; and its decrement will never run.
        mov     dword ptr ds:[vdm_esp],esp
        movzx   eax,byte ptr ds:[DOS_INDOS]
        mov     dword ptr ds:[vdm_indos],eax

        ; AND THE BOX RUNS WITH DOS IDLE.  We are here from inside the
        ; shell's own 4Bh, which is still open and will stay open for
        ; as long as the guest lives - so without this every program
        ; in a DOS box would run with InDOS reading 1, and a TSR would
        ; conclude that DOS was permanently busy and never pop up.
        ; The 32-bit EXEC path zeroes it for the same reason; this is
        ; the same rule for the other kind of child.  vdm_done and
        ; vdm_abort put the shell's depth back.
        mov     byte ptr ds:[DOS_INDOS],0

IFDEF VDM_DEBUG
        mov     esi,OFFSET msgVdmEntry
        call    dword ptr ds:[IOS_CONSTR]
        mov     eax,dword ptr [vdm_ctx+V86C_CS]
        call    vdm_hex4
        mov     al,':'
        call    dword ptr ds:[IOS_CONOUT]
        mov     eax,dword ptr [vdm_ctx+V86C_EIP]
        call    vdm_hex4
        mov     esi,OFFSET msgVdmBytes
        call    dword ptr ds:[IOS_CONSTR]
        mov     edi,dword ptr [vdm_ctx+V86C_CS]
        shl     edi,4
        add     edi,dword ptr [vdm_ctx+V86C_EIP]
        mov     ecx,6
vdd_one:
        push    ecx
        movzx   eax,byte ptr [edi]
        call    vdm_hex8
        mov     al,' '
        call    dword ptr ds:[IOS_CONOUT]
        inc     edi
        pop     ecx
        loop    vdd_one
        mov     esi,OFFSET msgVdmCR
        call    dword ptr ds:[IOS_CONSTR]
ENDIF

vdm_loop:
        ; A DRIVER'S CALL, NOT THE BOX'S.  dl_excur hands the DOS calls
        ; that have a V86 answer of their own - a vector, a pointer into
        ; DOS's data - to the handlers below, which all end by coming
        ; back here; this sends them back to the excursion instead.
        cmp     byte ptr ds:[vdm_inexc],0
        jne     dlx_back21
        mov     esi,OFFSET vdm_ctx
        call    dword ptr ds:[IOS_V86RUN]
        cmp     byte ptr [cg_inflight],0        ; a critical error's handler is
        jne     vdm_cgchk                       ; running: has it gone home?
vdm_cgback:
        cmp     eax,V86R_INT
        je      vdm_int
        cmp     eax,V86R_HLT
        je      vdm_halt
        cmp     eax,V86R_FLTLOOP
        je      vdm_fltloop
        jmp     vdm_fault

;---------------------------------------------------------------------
; vdm_cgchk - a box's INT 24h handler is running on the frame crit_guest
;             built, and the guest has just come back to the monitor
;             for something.  If its stack is back at the caller's SP,
;             the handler did not IRET onto the landing pad at all: it
;             dropped the frame and returned INTO THE PROGRAM, with the
;             error in AX, as the C library's _hardretn does and as
;             MS-DOS allows.  The program is where its handler put it,
;             so that is where the box goes on from - and the DOS call
;             the error was raised in is abandoned, as it is on MS-DOS.
;
; Only at the depth the error was raised at: a program the handler
; started would be measured against a stack that is not its own.
;---------------------------------------------------------------------
vdm_cgchk:
        push    eax
        mov     eax,dword ptr ds:[vdm_depth]
        cmp     eax,dword ptr ds:[dpmi_rmdepth]
        jne     vcg_not
        mov     eax,dword ptr [vdm_ctx+V86C_SS]
        cmp     eax,[cg_ss]
        jne     vcg_not
        movzx   eax,word ptr [vdm_ctx+V86C_ESP]
        cmp     eax,[cg_sp]
        jb      vcg_not                         ; still below: still inside
        pop     eax
        jmp     crit_direct
vcg_not:
        pop     eax
        jmp     vdm_cgback

;---------------------------------------------------------------------
; crit_direct - the handler returned straight into the program.  The
;               simulated interrupt is over without its HLT, the DOS
;               call that raised the error is over without its answer,
;               and the kernel stack above the box loop's anchor is all
;               of it: unwind there, as vdm_abort would, and go on.
;---------------------------------------------------------------------
crit_direct:
        mov     byte ptr [cg_inflight],0
        mov     dword ptr ds:[dpmi_rmact],0     ; as dpmi_rmdone leaves them
        mov     eax,dword ptr ds:[dpmi_rmesp0]
        mov     dword ptr ds:[TSS_BASE + TSS_ESP0],eax
        call    crit_unwound                    ; as crit_raise leaves them
        mov     byte ptr ds:[DOS_INDOS],0       ; and the call is not in DOS
        mov     esp,dword ptr ds:[vdm_esp]
        jmp     vdm_loop

;---------------------------------------------------------------------
; A HLT, which is either a program that has genuinely stopped or one
; of our own callback bytes being used as a service entry.  The
; address settles it: the callback block is memory we planted and know
; the address of, and no ordinary program executes a HLT at all.
;---------------------------------------------------------------------
; Eight things can be at the far end of a HLT now.  Six of them are
; told apart by ADDRESS - the XMS entry, DPMI's mode switch, the pad a
; simulated real-mode interrupt returns to, one of the real-mode
; callback landing pads, either entry point of the MSCD001 device, and
; the byte an EMS 56h target returns to - and if it is none of those,
; the guest's own interrupt flag settles the last two: on, and it is a
; program waiting for an interrupt; off, and it is one that has
; genuinely stopped.
vdm_halt:
        ; THE DOS STUBS ARE ASKED ABOUT FIRST: every DOS call a box
        ; makes halts on one, and PMIO's three address tests used to run
        ; ahead of it each time.  Each test looks for a segment of its
        ; own, so the order decides nothing but the cost.
        call    dvs_which               ; a DOS vector's stub, or the ^C pad:
        jnc     vdm_dvs                 ; EAX says which
        mov     esi,OFFSET vdm_ctx      ; the mouse's INT 33h stub, which
        movzx   eax,word ptr ds:[vdm_pspseg]    ; PMIO answers itself; the
        or      eax,MSTOK_BOX                   ; program is named so that
        call    dword ptr ds:[IOS_MSHLT]        ; its handler can be put
        jnc     vdm_loop                        ; away when it ends
        call    xms_iscb
        jnc     vh_xms
        call    dpmi_iscb
        jnc     vh_dpmi
        call    dpmi_isret
        jnc     vh_dpmiret
        call    dpmi_iscall             ; EAX = which callback, if it is one
        jnc     vh_dpmicb
        call    dpmi_israwpm            ; 0306h's way back to protected
        jnc     vh_rawpm                ; mode

        call    cdd_iscb                ; EAX = which entry, if it is one of
        jnc     vh_cdd                  ; the MSCD001 device's two
        call    ems_iscb                ; or the RETF of a routine EMS 56h
        jnc     vh_ems                  ; called

        ; A SIXTH, and it is not a stopped program at all: a HLT WITH
        ; INTERRUPTS ON is a program waiting for one.  That is the
        ; canonical way to wait for a key without spinning, and until
        ; IRQ 1 could be delivered into a box there was nothing to wait
        ; FOR - so ending the box was as good an answer as any.  Now
        ; there is, and killing the guest at the exact moment its
        ; keystroke was about to arrive would be a poor joke.
        ;
        ; The flags are the guest's own virtual ones, so this asks what
        ; the program believes rather than what the CPU is doing; the
        ; guest never really runs with interrupts off.  HLT with them
        ; off is still the end, and it is the honest end: an 8086 that
        ; halts with no way to be interrupted has genuinely stopped.
        ;
        ; What it costs is that a program which halts forever with
        ; interrupts on now hangs its box instead of abending it.  That
        ; is what the hardware does, Ctrl-Alt-Del still works because
        ; the kernel owns IRQ 1, and V86_WATCH is the build that says
        ; where a guest has got stuck.
        test    dword ptr [vdm_ctx+V86C_FLAGS],EFL_IF
        jz      vdm_abend
        ; AND AN IDLE MOMENT for the 32-bit drivers that asked (NDLOAD.INC
        ; nd_idlecall, OP56): SeaBIOS's INT 16h waits for a key this way,
        ; and a program that reads its keys through the BIOS makes no DOS
        ; call while it waits.
        call    nd_idlecall
        sti
        hlt                             ; until the next interrupt - the
                                        ; timer at worst, 18.2 times a second
        mov     eax,dword ptr [vdm_ctx+V86C_EIP]
        inc     ax                      ; over the HLT, which the monitor
        mov     dword ptr [vdm_ctx+V86C_EIP],eax        ; leaves standing on
        jmp     vdm_loop                                ; it
vh_xms:
        call    xms_call
        jmp     vdm_loop
vh_dpmi:
        jmp     dpmi_switch
vh_dpmiret:
        jmp     dpmi_rmdone
vh_dpmicb:
        jmp     dpmi_docall
vh_rawpm:
        jmp     dpmi_rawpm
vh_cdd:
        call    cdd_call
        jmp     vdm_loop
vh_ems:
        call    ems_callret             ; CF: no 56h frame under it, and
        jc      vdm_abend               ; so no caller to go back to
        jmp     vdm_loop

;---------------------------------------------------------------------
; vdm_fltend - a fault the box cannot go on from (vdm_fault, vdm_fltloop),
;              said on the screen already.  With a child PSP current -
;              55h's, 4Bh AL=1's - the child alone ends, 4Dh 0100h, as
;              6.22 ends the current PSP at a divide overflow (DOS4SRC
;              dos\ctrlc.asm, DIVOV to ctrlc_abort; measured, KC61.TXT
;              round 5), and a debugger goes on.  Otherwise the box ends
;              as before (vdm_abend).  Until 2026-12-24 the box ended
;              either way (AFTER-REVIEW item 61 KD20, KQ17).
; vdm_divend - "Divide overflow" said already (vdm_fltloop): a child as
;              vdm_fltend; otherwise the program running ends, at
;              whatever level, and its parent goes on, as 6.22's DIVOV
;              ends the current PSP (ctrlc_abort).  4Dh 0200h, as an
;              Abort's, where 6.22 says 0100h: both shells ask the batch
;              question for 0100h, and 6.22's do not ask it after a
;              divide (measured, KC61.TXT round 6).  A driver interrupt
;              excursion and a DPMI client as vdm_fltend.
;---------------------------------------------------------------------
vdm_divend:
        mov     al,1
        jmp     short vfe_go
vdm_fltend:
        xor     al,al
vfe_go:
        cmp     byte ptr ds:[irx_busy],0        ; (vdm_abend's own test)
        jne     vdm_abend
        cmp     dword ptr ds:[dpmi_active],0    ; a client is its program
        jne     vdm_abend
        push    edx
        movzx   edx,word ptr ds:[vdm_curpsp]
        call    vdm_kidnow
        pop     edx
        jnc     vfe_prog                        ; a child: it alone, 0100h
        or      al,al
        jz      vdm_abend                       ; a fault: the box
        mov     eax,VDX_CRITERR                 ; a divide: the program
        jmp     vdm_killprog
vfe_prog:
        mov     eax,VDX_CTRLC
        jmp     vdm_killprog                    ; (vkp_kid)

;---------------------------------------------------------------------
; vdm_abend - the box ends because something went wrong rather than
;             because a program asked to.  The whole box: a fault at
;             any depth has already lost the machine state its parents
;             were relying on.
;---------------------------------------------------------------------
vdm_abend:
        cmp     byte ptr ds:[irx_busy],0        ; a handler an excursion ran:
        jne     irx_lost                        ; the excursion ends, not a box
        call    vdm_scrtext                     ; and the prompt that comes
                                                ; next is text
        mov     dword ptr ds:[vdm_exit],0
        mov     dword ptr ds:[vdm_extype],VDX_CRITERR
va_unwind:
        call    vdm_outer
        jbe     vdm_done
        call    vdm_cleanup
        call    vdm_pop
        jmp     short va_unwind

;---------------------------------------------------------------------
; vdm_dvs - the guest reached the HLT in one of the DOS vector stubs:
;           EAX = the vector, or 0 for the ^C pad.  See vdm_stubs.
;
; The caller's return frame is on the guest's stack.  For all but 25h
; and 26h it comes off first, as the handler's IRET would have taken
; it, and then the vector is served as a trapped one always was.
;---------------------------------------------------------------------
vdm_dvs:
        or      eax,eax
        jz      vdm_ccret               ; an INT 23h handler, come back
        cmp     eax,21h
        je      vdm_h21
        cmp     eax,2Fh
        je      vdm_s2F
        cmp     eax,29h
        je      vdm_s29
        cmp     eax,25h
        je      vdm_s25
        cmp     eax,26h
        je      vdm_s26
        cmp     eax,20h
        je      vdm_s20
        cmp     eax,27h
        je      vdm_s27
        cmp     eax,23h
        je      vdm_s23
        jmp     vdm_abend               ; a HLT dvs_which should not pass

vdm_s21:
        call    vdm_ciret
        jmp     vdm_dos

;--- CALL 5, the CP/M way into DOS, at the prompt: a near CALL 5, the
;--- far call at PSP:5 (vdm_setmem), the jump at 0000:00C0 (vdm_stubs)
;--- and dvs_c5code, which turns the frame round, AH = CL, and calls
;--- the INT 21h stub with an interrupt's frame, back to DVS_C5 +
;--- DVS_C5RET.  That return address is how vdm_h21 knows the call.  As
;--- 6.22's (DOS4SRC dos\disp.asm, CALL_ENTRY): CL 00h-24h goes on as
;--- INT 21h and back through the code's RETF; a higher CL is answered
;--- AL = 0 and AH the caller's CS's high byte, nothing done, the flags
;--- as they came.  AL going in is the near CALL's low byte, where 6.22
;--- has its CS's: only 0Ch reads it.  Measured at 6.22's prompt and in
;--- its WfW box (CALL5.COM, K61.TXT 5).  Until 2026-12-23 [5] was a
;--- RETF, and a near CALL 5 went to 0000:return address.
vdm_h21:
        call    vdm_ciret
        cmp     dword ptr [vdm_ctx+V86C_EIP],DVS_C5 + DVS_C5RET
        jne     vdm_dos
        movzx   eax,word ptr ds:[dvs_seg]
        cmp     eax,dword ptr [vdm_ctx+V86C_CS]
        jne     vdm_dos
        cmp     byte ptr [vdm_ctx+V86C_EAX+1],C5_MAXFN  ; AH, the caller's CL
        jbe     vdm_dos
        call    vdm_cpop                ; the code's RETF, taken here: the
        mov     ecx,eax                 ; near CALL's return address
        call    vdm_cpop                ; and the caller's CS
        mov     dword ptr [vdm_ctx+V86C_EIP],ecx
        mov     dword ptr [vdm_ctx+V86C_CS],eax
        mov     byte ptr [vdm_ctx+V86C_EAX],0   ; DOS4SRC's BADCALL: AL = 0
        mov     byte ptr [vdm_ctx+V86C_EAX+1],ah
        jmp     vdm_loop

vdm_s20:
        call    vdm_ciret
        cmp     byte ptr ds:[irx_busy],0        ; nothing to end in an
        jne     vdm_loop                        ; excursion (IRQX.INC)
        jmp     vdm_ret0
vdm_s27:                                ; terminate and stay resident, the
        call    vdm_ciret               ; DOS 1 spelling
        cmp     byte ptr ds:[irx_busy],0
        jne     vdm_loop
        jmp     vdm_keep27

;--- 2Fh: the multiplex.  Whatever was in front of the stub has already
;--- had its turn, and a subfunction none of ours answers simply comes
;--- back - which is what DOS's own INT 2Fh does at the end of the chain.
vdm_s2F:
        call    vdm_ciret
        call    dvs_do2F
        cmp     byte ptr ds:[irx_busy],0        ; nothing parks from inside
        je      vs2f_park                       ; an interrupt handler
        mov     byte ptr ds:[win_parkreq],0
vs2f_park:
        cmp     byte ptr ds:[win_parkreq],0
        jne     vdm_winpark
        jmp     vdm_loop

;--- 29h: the fast console write.  To the console and nowhere else - it
;--- is how a program writes past its own redirection - with every
;--- register kept, as DOS keeps them.  This was an IRET, which lost the
;--- character.
vdm_s29:
        call    vdm_ciret
        call    dvs_do29
        jmp     vdm_loop

;--- 23h: the end of the ^C chain.  Nothing in front of the stub kept the
;--- program alive, and the default ^C handler - COMMAND.COM's, on DOS -
;--- ends it.  Only it: its parent's 4Bh returns with 4Dh saying why.
vdm_s23:
        call    vdm_ciret
        mov     eax,VDX_CTRLC
        jmp     vdm_killprog

;--- 25h / 26h: absolute disk read and write.  THE FLAGS STAY ON THE
;--- STACK: these two return with RETF, not IRET, and every caller since
;--- 1981 POPFs the word they leave behind.  The flags the caller is
;--- handed are the ones it pushed, with the answer in the carry.
vdm_s25:
        xor     edx,edx
        jmp     short vdm_sabs
vdm_s26:
        mov     edx,1
vdm_sabs:
        call    vdm_cretf
        call    dvs_doabs
        jmp     vdm_loop

;--- vdm_cretf - the half of an IRET INT 25h and 26h do: IP and CS off
;--- the guest's stack, and FLAGS read but left there.
vdm_cretf:
        call    vdm_ciret               ; IP, CS, and a look at the flags...
        sub     word ptr [vdm_ctx+V86C_ESP],2   ; ...which stay where they are
        ret

vdm_int:
        cmp     ebx,15h
        je      vdm_i15
IFDEF V86_NOMODE
        cmp     ebx,10h
        je      vdm_i10
ENDIF
        cmp     ebx,67h                         ; expanded memory, and the bit
        je      vdm_i67                         ; is only set when there is any
        cmp     ebx,17h                         ; the printers and serial ports,
        je      vdm_i17                         ; for MODE's settings
        cmp     ebx,14h
        je      vdm_i14
        cmp     ebx,13h                         ; the disk BIOS, served out
        jne     vdm_notours                     ; of the kernel's own block
        jmp     vdm_i13                         ; layer - see INT13.INC
vdm_notours:
        jmp     vdm_reflect                     ; 22h-2Eh: the guest's own

;---------------------------------------------------------------------
; INT 17h and INT 14h - a port MODE has routed or given a RETRY= is
; served by md_lpt / md_com, and every other call goes to the guest's
; own vector as if nothing had been claimed (see vdm_traps).  EBX is
; still the vector for vdm_reflect.
;---------------------------------------------------------------------
vdm_i17:
        movzx   edx,word ptr [vdm_ctx+V86C_EDX]
        cmp     edx,3
        jae     vdm_reflect
        cmp     byte ptr [md_route+edx],0
        jne     vi17_ours
        cmp     byte ptr [md_lretry+edx],0
        je      vdm_reflect
vi17_ours:
        mov     eax,dword ptr [vdm_ctx+V86C_EAX]
        call    md_lpt
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        jmp     vdm_loop

vdm_i14:
        movzx   edx,word ptr [vdm_ctx+V86C_EDX]
        cmp     edx,4
        jae     vdm_reflect
        cmp     byte ptr [md_cretry+edx],0
        je      vdm_reflect
        mov     eax,dword ptr [vdm_ctx+V86C_EAX]
        mov     ebx,dword ptr [vdm_ctx+V86C_EBX]
        mov     ecx,dword ptr [vdm_ctx+V86C_ECX]
        call    md_com
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        mov     word ptr [vdm_ctx+V86C_EBX],bx
        mov     word ptr [vdm_ctx+V86C_ECX],cx
        jmp     vdm_loop

;---------------------------------------------------------------------
; INT 15h, the vector PM-DOS claims a PIECE of.  The handler answers CF
; clear if the subfunction was one of ours and CF set if it was not,
; and "not ours" means exactly that: hand the interrupt to whatever
; the guest has in its own IVT.  INT 15h carries the mouse and the
; wait services, and a monitor that claimed the vector and swallowed
; what it did not recognise would break all of that without a message.
;
; INT 2Fh used to be claimed the same way.  It is not claimed now: it
; goes through the guest's table like DOS's, and dvs_do2F is what the
; end of the chain reaches.
;
; AH=90h, "DEVICE BUSY", IS AN IDLE MOMENT: an AT BIOS's INT 16h calls
; it (AL=02h, the keyboard) before it spins for a key, for a multitasker
; to take the time.  The 32-bit drivers that asked are told (NDLOAD.INC
; nd_idlecall, OP56), and the call goes on to the guest's vector as
; before.
;---------------------------------------------------------------------
vdm_i15:
        cmp     byte ptr [vdm_ctx+V86C_EAX+1],90h
        jne     vi15_ours
        call    nd_idlecall
vi15_ours:
        mov     esi,OFFSET vdm_ctx      ; C2h, the BIOS's mouse: refused while
        call    dword ptr ds:[IOS_MSI15]        ; the kernel drives it
        jnc     vdm_loop
        call    xms_int15
        jc      vdm_reflect
        jmp     vdm_loop

;---------------------------------------------------------------------
; dvs_do2F - the kernel's own INT 2Fh subfunctions, for the guest in
;            vdm_ctx.  Each answers CF clear if it was one of its own;
;            anything else is left as it came, which at the end of the
;            chain is the whole of the right answer.
;---------------------------------------------------------------------
dvs_do2F:
        call    dos12_int2F             ; AH=12h: DOS's own services
        jnc     d2f_out
        call    xms_int2F
        jnc     d2f_out
        call    dpmi_int2F              ; 1686h/1687h: is there a host?
        jnc     d2f_out
        call    cdx_int2F               ; AH=15h: the MSCDEX API, which
                                        ; this kernel answers itself - see
                                        ; MSCDEX.INC for why there is no
                                        ; MSCDEX.EXE to answer it
        jnc     d2f_out
        call    cache_int2F             ; AX=4A10h: the SMARTDRV API, for
                                        ; the same reason one level along -
                                        ; the kernel HAS a disk cache, so
                                        ; SMARTDRV.EXE must be able to find
                                        ; out and not load a second one
        jnc     d2f_out
        call    share_int2F             ; AX=1000h: SHARE is installed, and
                                        ; SHARE.EXE must be told so
        jnc     d2f_out
        call    clip_int2F              ; AH=17h: the clipboard, asked for
                                        ; the way a DOS program asks
                                        ; Windows for Windows' own
        jnc     d2f_out
        call    win_int2F               ; and the 16xx Windows family, whose
                                        ; 1605h asks for a park in either
                                        ; mode: the caller looks at
                                        ; win_parkreq
d2f_out:
        ret

;=====================================================================
; dos12_int2F - INT 2Fh AH=12h, the services DOS offers the programs
;               that live close to it.  CF clear if it was one of them.
;
; MS-DOS'S OWN COMMAND.COM CALLS THESE, and one of them decides whether
; it can take an answer.  It upper-cases every Y, N, A, R, I and F it
; reads with 1213h, and with nothing behind 1213h the character came
; back as 13h - AL, from the AX the call was made with - so "Terminate
; batch job (Y/N)?" and "Abort, Retry, Fail?" asked again whatever was
; typed, for ever.  Nobody had seen it because until the DOS vectors
; went through the guest's table, a ^C never reached COMMAND.COM's
; handler to ask.
;
; DOS's own contract (ms_code.asm, DispatchDOS): the routine is called
; with AX replaced by the word the caller pushed before the INT, and it
; leaves by RETF 2, so the flags it sets are the caller's.  The pushed
; word is under the IRET frame - which vdm_ciret has already taken off
; - so it is the word at SS:SP now, and the caller discards it.
;
; The ones here are the ones that need nothing of DOS's insides, which
; is every one a program outside DOS has a use for: install check,
; path separators, a character out, the packed date, and the string
; routines with DOS's own rules - upper case, '/' the same as '\'.
; The rest name DOS's buffers, SFTs and CDSs, which are not DOS's shape
; here; they go on down the chain and come back unanswered - but for
; two that a program can be told the truth by (2026-12-22, AFTER-REVIEW
; item 61 N10): 1220h, the handle's byte in the PSP's own table, which
; is DOS's shape here too, and 1216h, which fails as 6.22 fails a
; number it has no entry for, as the kernel's files are not in DOS's
; format below the megabyte.  Until then both said CF clear and left
; ES:DI as the caller had it, which a caller took for the answer.
;=====================================================================
dos12_int2F:
        cmp     byte ptr [vdm_ctx+V86C_EAX+1],12h
        jne     d12_no
        pushad
        mov     esi,dword ptr [vdm_ctx+V86C_SS]         ; the pushed word
        shl     esi,4
        movzx   eax,word ptr [vdm_ctx+V86C_ESP]
        movzx   eax,word ptr [esi+eax]
        mov     [d12_arg],eax
        mov     al,byte ptr [vdm_ctx+V86C_EAX]
        cmp     al,00h
        je      d12_install
        cmp     al,04h
        je      d12_pathchr
        cmp     al,05h
        je      d12_out
        cmp     al,0Dh
        je      d12_date
        cmp     al,11h
        je      d12_strcpy
        cmp     al,12h
        je      d12_strlen
        cmp     al,13h
        je      d12_ucase
        cmp     al,14h
        je      d12_pointcmp
        cmp     al,16h
        je      d12_sft
        cmp     al,1Ah
        je      d12_drvtext
        cmp     al,1Eh
        je      d12_strcmp
        cmp     al,20h
        je      d12_jft
        cmp     al,21h
        je      d12_truename
        cmp     al,25h
        je      d12_dstrlen
        popad
d12_no:
        stc
        ret
d12_done:
        popad
        clc
        ret

;--- 00h: DOS is here
d12_install:
        mov     byte ptr [vdm_ctx+V86C_EAX],0FFh
        jmp     d12_done

;--- 04h: is AL a path separator?  '/' becomes '\', ZF says either
d12_pathchr:
        mov     eax,[d12_arg]
        call    d12_sep
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        call    d12_zf
        jmp     d12_done

;--- 05h: the pushed character, to standard output
d12_out:
        mov     edx,[d12_arg]
        mov     eax,0200h
        call    k21u                    ; the guest's own handle 1
        jmp     d12_done

;--- 0Dh: AX = today, DX = now, the way a directory entry holds them
d12_date:
        mov     eax,2A00h
        call    k21
        mov     eax,dword ptr ds:[k21_ecx]      ; CX = year
        sub     eax,1980
        shl     eax,9
        movzx   ebx,byte ptr ds:[k21_edx+1]     ; DH = month
        shl     ebx,5
        or      eax,ebx
        movzx   ebx,byte ptr ds:[k21_edx]       ; DL = day
        or      eax,ebx
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        mov     eax,2C00h
        call    k21
        movzx   eax,byte ptr ds:[k21_ecx+1]     ; CH = hours
        shl     eax,11
        movzx   ebx,byte ptr ds:[k21_ecx]       ; CL = minutes
        shl     ebx,5
        or      eax,ebx
        movzx   ebx,byte ptr ds:[k21_edx+1]     ; DH = seconds, in twos
        shr     ebx,1
        or      eax,ebx
        mov     word ptr [vdm_ctx+V86C_EDX],ax
        jmp     d12_done

;--- 11h: DS:SI to ES:DI, upper-cased, '/' made '\'; both left past
;--- their NULs
d12_strcpy:
        call    ems_dssi
        mov     ebx,esi
        call    ems_esdi
d12_cpy:
        mov     al,[ebx]
        inc     ebx
        call    d12_up
        call    d12_sep
        mov     [edi],al
        inc     edi
        inc     word ptr [vdm_ctx+V86C_ESI]
        inc     word ptr [vdm_ctx+V86C_EDI]
        or      al,al
        jnz     d12_cpy
        jmp     d12_done

;--- 12h: CX = the length of the string at ES:DI, its NUL included
;--- 25h: the same, at DS:SI
d12_strlen:
        call    ems_esdi
        jmp     short d12_len
d12_dstrlen:
        call    ems_dssi
        mov     edi,esi
d12_len:
        xor     ecx,ecx
d12_lenl:
        inc     ecx
        cmp     byte ptr [edi],0
        je      d12_lend
        inc     edi
        cmp     ecx,0FFFFh
        jb      d12_lenl
d12_lend:
        mov     word ptr [vdm_ctx+V86C_ECX],cx
        jmp     d12_done

;--- 13h: the pushed character, upper case, in AL, and AH the pushed
;--- word's high byte: AX is the word, as DOS's dispatcher has it.  The
;--- flags as 6.22 leaves them (DOS4SRC dos\fcb.asm, GetLet2: TEST of
;--- the character's bits in its table of character types): ZF and PF
;--- set for a character that ends a file name (f29_isdelim's set, the
;--- same one), clear for the rest; CF, AF, SF and OF clear, IF set,
;--- DF the caller's (measured, H57.TXT 16).  Until 2026-12-22 AH was
;--- 12h and the flags the caller's (AFTER-REVIEW item 61 N12).
d12_ucase:
        mov     eax,[d12_arg]
        call    d12_up
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        and     dword ptr [vdm_ctx+V86C_FLAGS],NOT 08D5h
        or      dword ptr [vdm_ctx+V86C_FLAGS],EFL_IF
        cld                             ; f29_isdelim's SCASB
        call    f29_isdelim
        jne     d12_done
        or      dword ptr [vdm_ctx+V86C_FLAGS],FL_ZF OR 04h     ; and PF
        jmp     d12_done

;--- 14h: ZF if DS:SI and ES:DI are the same pointer
d12_pointcmp:
        mov     eax,dword ptr [vdm_ctx+V86C_ESI]
        cmp     ax,word ptr [vdm_ctx+V86C_EDI]
        jne     d12_pcset
        mov     eax,dword ptr [vdm_ctx+V86C_DS]
        cmp     ax,word ptr [vdm_ctx+V86C_ES]
d12_pcset:
        call    d12_zf
        jmp     d12_done

;--- 16h: the file table entry of the system file number in BX.  There
;--- is none in DOS's format for a guest to read (the kernel's own table
;--- is 32-bit, above the megabyte), so the answer is the one 6.22 gives
;--- a number past its tables: CF set, AX the pushed word, BX less the
;--- entries the chain a guest walks holds (vdm_gsftn), and ES:DI that
;--- chain's last link, FFFF:FFFF.  DOS4SRC dos\util.asm, SFFromSFN,
;--- takes each block's count off BX on the way down; 6.22 measured at
;--- its prompt with FILES=40 and 25 and in its WfW box (BX 28h -> 0 and
;--- FFFFh -> FFD7h at 40; K61.TXT 2).  A number under the count, which
;--- 6.22 finds, wraps here the same way.  Until 2026-12-23 BX and ES:DI
;--- came back as they went in (AFTER-REVIEW item 61 N16).
d12_sft:
        mov     eax,[d12_arg]
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        call    vdm_gsftn                       ; -> ECX
        sub     word ptr [vdm_ctx+V86C_EBX],cx
        mov     word ptr [vdm_ctx+V86C_EDI],0FFFFh
        mov     dword ptr [vdm_ctx+V86C_ES],0FFFFh
        or      dword ptr [vdm_ctx+V86C_FLAGS],FL_CF
        jmp     d12_done

;--- 20h: ES:DI = the byte for handle BX in the current PSP's handle
;--- table, as DOS4SRC dos\util.asm, pJFNFromHandle, finds it: ES the
;--- PSP; BX not under the table's length (PSP 32h): CF, AL = 6, DI as
;--- it came; else ES:DI the table (PSP 34h) plus BX, CF clear.  AX the
;--- pushed word, AH in both cases (measured, H57.TXT 16).
d12_jft:
        mov     eax,[d12_arg]
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        movzx   eax,word ptr ds:[vdm_curpsp]
        mov     dword ptr [vdm_ctx+V86C_ES],eax
        shl     eax,4
        jz      d12_jbad                ; no PSP: no table
        mov     bx,word ptr [vdm_ctx+V86C_EBX]
        cmp     bx,word ptr [eax+RSP_JFTLEN]
        jae     d12_jbad
        add     bx,word ptr [eax+RSP_JFTPTR]
        mov     word ptr [vdm_ctx+V86C_EDI],bx
        movzx   eax,word ptr [eax+RSP_JFTPTR+2]
        mov     dword ptr [vdm_ctx+V86C_ES],eax
        and     dword ptr [vdm_ctx+V86C_FLAGS],NOT FL_CF
        jmp     d12_done
d12_jbad:
        mov     byte ptr [vdm_ctx+V86C_EAX],6
        or      dword ptr [vdm_ctx+V86C_FLAGS],FL_CF
        jmp     d12_done

;--- 1Ah: a drive letter at DS:SI?  AL = 0 if none, else 1 for A: and
;--- SI past the colon - and FFh if the "letter" was not one
d12_drvtext:
        call    ems_dssi
        xor     eax,eax
        cmp     byte ptr [esi],0
        je      d12_dtset
        cmp     byte ptr [esi+1],':'
        jne     d12_dtset
        mov     al,[esi]
        or      al,20h
        sub     al,'a' - 1
        add     word ptr [vdm_ctx+V86C_ESI],2
        or      al,al
        jnz     d12_dtset
        mov     al,0FFh
d12_dtset:
        mov     byte ptr [vdm_ctx+V86C_EAX],al
        jmp     d12_done

;--- 1Eh: ZF if DS:SI and ES:DI name the same thing, DOS's way: case
;--- does not count and nor does which slash
d12_strcmp:
        call    ems_dssi
        call    ems_esdi
d12_cmpl:
        mov     al,[esi]
        inc     esi
        call    d12_up
        call    d12_sep
        mov     ah,al
        mov     al,[edi]
        inc     edi
        call    d12_up
        call    d12_sep
        cmp     ah,al
        jne     d12_cmpset
        or      al,al
        jnz     d12_cmpl
d12_cmpset:
        call    d12_zf
        jmp     d12_done

;--- 21h: 60h by another name
d12_truename:
        mov     byte ptr [vdm_ctx+V86C_EAX+1],60h
        mov     al,60h
        call    vdm_do21                ; and AX and CF are its answer
        jmp     d12_done

; the character in AL: '/' becomes '\', and ZF says it is either
d12_sep:
        cmp     al,'/'
        jne     d12_sepb
        mov     al,'\'
        ret
d12_sepb:
        cmp     al,'\'
        ret

; the character in AL, upper case: ASCII's, and the country table's
; for 80h and up - the one 6520h answers from
d12_up:
        cmp     al,80h
        jae     d12_uphi
        cmp     al,'a'
        jb      d12_upout
        cmp     al,'z'
        ja      d12_upout
        sub     al,20h
d12_upout:
        ret
d12_uphi:
        push    ebx
        movzx   ebx,al
        mov     al,byte ptr ds:[DOSDATA + GNLS_UPCASE + 2 + ebx - 80h]
        pop     ebx
        ret

; the context's ZF from the flags as they stand
d12_zf:
        lahf
        and     dword ptr [vdm_ctx+V86C_FLAGS],NOT 40h
        test    ah,40h
        jz      d12_zfout
        or      dword ptr [vdm_ctx+V86C_FLAGS],40h
d12_zfout:
        ret

; (DS:SI and ES:DI flat are ems_dssi and ems_esdi, EMS.INC, which keep
; EAX as well: the pair that stood here was the same two routines.)

d12_arg     dd  0

;---------------------------------------------------------------------
; dvs_do29 - INT 29h: AL to the console, every register kept.
;---------------------------------------------------------------------
dvs_do29:
        pushad
        mov     al,byte ptr [vdm_ctx+V86C_EAX]
        call    con_putraw              ; a console driver that left 29h
        popad                           ; alone still gets the character
        ret

;---------------------------------------------------------------------
; dvs_doabs - INT 25h (EDX = 0) or 26h (EDX = 1) for the guest in
;             vdm_ctx: AL = the drive, and either CX sectors from DX
;             into DS:BX, or CX = FFFFh and DS:BX -> the packet a
;             volume over 32MB needs (dd first sector, dw count, dd
;             buffer).  CF and AX in the context, DOS's way: AH the
;             driver's status, AL the INT 24h code.
;
; The kernel's own 25h and 26h do the transfer - called from kernel
; code, they take a flat buffer and trust it, so the buffer is measured
; here first, against the volume's own sector size.
;---------------------------------------------------------------------
dvs_doabs:
        pushad
        mov     [dva_write],edx
        mov     ebx,dword ptr [vdm_ctx+V86C_DS]         ; DS:BX, flat
        shl     ebx,4
        movzx   eax,word ptr [vdm_ctx+V86C_EBX]
        add     ebx,eax
        movzx   ecx,word ptr [vdm_ctx+V86C_ECX]
        movzx   edx,word ptr [vdm_ctx+V86C_EDX]
        cmp     ecx,0FFFFh
        jne     dva_regs
        mov     edx,[ebx]                               ; the packet
        movzx   ecx,word ptr [ebx+4]
        mov     esi,[ebx+6]
        call    vdm_farflat
        mov     ebx,eax
dva_regs:
        mov     [dva_start],edx
        mov     [dva_count],ecx
        mov     [dva_buf],ebx

        ; the buffer, in the volume's own sectors - which vol_select
        ; is what knows; a drive it will not select is left for the
        ; transfer itself to refuse, with the error DOS would give
        mov     al,byte ptr [vdm_ctx+V86C_EAX]
        cmp     al,MAX_DRIVES
        jae     dva_go
        call    vol_select
        jc      dva_go
        mov     eax,[dva_count]
        cmp     eax,100000h
        jae     dva_go                  ; too many: 25h's own range check
        movzx   ecx,byte ptr [fat_lshift]
        add     ecx,9
        shl     eax,cl
        mov     ecx,eax
        mov     eax,[dva_buf]
        call    buf_ok
        jc      dva_deny
dva_go:
        mov     al,byte ptr [vdm_ctx+V86C_EAX]
        mov     edx,[dva_start]
        mov     ecx,[dva_count]
        mov     ebx,[dva_buf]
        cmp     dword ptr [dva_write],0
        jne     dva_wr
        int     25h
        jmp     short dva_done
dva_wr:
        int     26h
dva_done:
        jnc     dva_ok
dva_fail:
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        or      dword ptr [vdm_ctx+V86C_FLAGS],FL_CF
        popad
        ret
dva_ok:
        and     dword ptr [vdm_ctx+V86C_FLAGS],NOT FL_CF
        popad
        ret
dva_deny:
        mov     ax,010Ch                ; "general failure", and a status
        jmp     short dva_fail          ; of "bad command": it was

dva_write   dd  0
dva_start   dd  0
dva_count   dd  0
dva_buf     dd  0

;--- INT 67h: the whole vector, and every subfunction of it.  Unlike
;--- 15h and 2Fh there is nothing on 67h that belongs to anyone else:
;--- it was allocated to expanded memory and to nothing else, and a
;--- manager that hands part of it back would be handing it to the
;--- IRET it replaced.
vdm_i67:
        call    ems_call
        jmp     vdm_loop

IFDEF V86_NOMODE
;--- INT 10h AH=00h, swallowed.  A DEBUG SWITCH AND NOTHING ELSE ----
; Every trace this monitor has writes to the text page, and a guest
; that sets a graphics mode takes the screen away from the thing
; watching it - at exactly the moment the watching matters.  Windows
; puts up its logo and then hangs: with this the logo never happens,
; the guest carries on believing it did, and the trace stays
; readable.  Nothing else about the call is faked, so a guest that
; then WRITES to A0000 writes to memory nobody is displaying.
vdm_i10:
        cmp     byte ptr [vdm_ctx+V86C_EAX+1],0
        jne     vdm_reflect
        jmp     vdm_loop
ENDIF

vdm_reflect:
        mov     eax,ebx
        mov     esi,OFFSET vdm_ctx
        call    dword ptr ds:[IOS_V86INT]
        jmp     vdm_loop

;=====================================================================
; vdm_winpark - Windows broadcast 1605h, in either mode, and PM-DOS
;               said yes.  Now it has to mean it.
;
; WHY SAYING YES IS NOT ENOUGH, and why this is a handover rather than
; a permission.  DOSX.EXE is a DOS extender: before it switches the
; machine into protected mode it checks whether anybody else already
; has, with SMSW, and the PE bit answers for the whole machine.  Under
; this kernel it reads back set - because it IS set, the guest is in
; V86 mode inside a protected-mode monitor - and DOSX will not switch a
; machine that is already switched.  It looks for the two ways a
; resident monitor is supposed to let it in, VCPI on INT 67h and DPMI
; on INT 2Fh AX=1687h, and takes neither: it never asks for DPMI at
; all, and PM-DOS has no VCPI.  So it prints "Cannot start Windows in
; Standard Mode" and leaves.
;
; There is no answer to that from inside protected mode.  The bit it
; is reading is the truth.  The only way to make the answer no is to
; stop being in protected mode - which is what parking is, and what
; RMDOS.SYS is underneath it.
;
; WIN386.EXE, THE ENHANCED-MODE HALF, wants more than a real-mode
; machine: it is a V86 monitor, and it wants the ring-0 seat, its own
; page tables, GDT and IDT.  The same park gives it those - the seat
; is empty once PM-DOS has left it - and what WIN386 then asks of the
; DOS underneath (the head of RMINFO.INC) is RMDOS's to answer, not
; ours.  Where the two modes differ for PM-DOS is rm_park and rmp_back
; (RMCALL.INC): WIN386 loads system registers DOSX never touches, and
; the unpark has to put every one of them back.
;
; THE GUEST IS NOT TOLD, AND CANNOT TELL.  It executed an INT and it
; gets a return from that INT with its registers intact; that the
; return arrives in real mode, on a machine whose DOS is now a
; different and much smaller one, is not a thing an 8086 instruction
; stream can observe.  It observes only what it went looking for: PE
; clear and a machine it may have, or a seat with nobody in it.
;=====================================================================
vdm_winpark:
        mov     byte ptr ds:[win_parkreq],0
        mov     dword ptr ds:[win_saywhy],0     ; an earlier refusal not yet
                                                ; said is old news (OPF56)
        call    park_fromv86
        xor     esi,esi
        call    park_run
        jc      vwp_failed

        ; Windows has ended and the machine is ours again.  From this
        ; box's point of view the program that broadcast 1605h has
        ; simply finished, so finish it the way it would have finished
        ; itself - 4Ch, carrying the code RMDOS brought back - and let
        ; the ordinary exit path unwind it.  Its parent's EXEC returns,
        ; and nothing in the box has to know where it has been.
IFDEF EXIT_TRACE
        XTMARK32 66,05Ah                ; 'Z'
ENDIF
        mov     byte ptr [vdm_ctx+V86C_EAX],al
        jmp     vdm_termlvl                     ; the program, not a child PSP

;--- The excursion did not happen: no RMDOS.SYS, no room for it, or a
;--- file still open.  Say so, because the guest is about to act on a
;--- permission that has just been withdrawn - and then withdraw it
;--- properly, by vetoing after all.  A veto is the one answer that is
;--- always safe: Windows unwinds and the machine is exactly as it was.
;--- ...and it says WHICH of the three, because the three have nothing
;--- in common from the user's side: one is a missing file, one is a
;--- full machine, and one is something the user did a moment ago and
;--- can undo.  park_run already distinguishes them in EAX and the
;--- first version of this handler threw that away.  The words wait
;--- for a text screen - a program's end in a text mode, or the one
;--- vdm_scrtext sets before the shell's next prompt (WINDOWS.INC,
;--- win_refused): said here, they went into the text page under
;--- WIN.COM's logo, and that mode set cleared them (OPF56).
vwp_failed:
        call    win_refused
        mov     word ptr [vdm_ctx+V86C_ECX],1
        jmp     vdm_loop

;---------------------------------------------------------------------
; INT 21h from the guest
;---------------------------------------------------------------------
vdm_dos:
        movzx   eax,byte ptr [vdm_ctx+V86C_EAX+1]
        cmp     byte ptr ds:[irx_busy],0        ; a handler an excursion ran
        jne     irx_dos                         ; (IRQX.INC) has no program
vdm_dos_go:
        call    i21_none                        ; no such function: AL = 0
        jc      vdm_nofn                        ; and nothing else (INT21.INC)
        ; 64h AND 33h WITH AL 3 OR 4 ARE ANSWERED BEFORE MS-DOS'S
        ; DISPATCHER, by an IRET with AL as it came: 64h only notes AL as
        ; its printer flag, and $SET_CTRL_C_TRAPPING has nothing for 3 and
        ; 4 (DOS4SRC dos\disp.asm).  AH, the flags and 59h - its locus too
        ; - as they came; measured, 6.22 at the prompt and in a box (KC61
        ; QX).  The kernel answered AX 1 until 2026-12-23 (item 61 Q1).
        cmp     al,64h
        je      vdm_loop
        cmp     al,33h
        je      vdm_dos33
vdm_dos_disp:
        push    eax
        mov     eax,dword ptr [vdm_ctx+V86C_EAX]
        call    sda_callin                      ; SDA+1Ah and 1Ch (WINDOWS.INC)
        pop     eax
        call    loc_begin                       ; 59h's locus (INT21.INC)
        ; 18h 1Dh 1Eh 20h 61h AND 6Bh ARE IN 6.22'S TABLE AND DO NOTHING:
        ; AL = 0, and AH, the flags and 59h's code as they came, its locus
        ; put back to 1 as for any call (measured, KC61 QX; item 61 Q1).
        bt      dword ptr ds:[vdm_idlefn],eax
        jc      vdm_nofn
        cmp     al,4Ch
        je      vdm_term
        cmp     al,00h
        je      vdm_ret0
        cmp     al,31h
        je      vdm_keep
        cmp     al,4Dh
        je      vdm_getcode
        cmp     al,48h
        je      vdm_alloc
        cmp     al,49h
        je      vdm_dealloc
        cmp     al,4Ah
        je      vdm_setblock
        cmp     al,55h                          ; a child PSP made current:
        je      vdm_childpsp                    ; a program's, not a driver's
        cmp     al,5Eh
        je      vdm_machname
vdm_dos_v86:                             ; dl_excur comes in here
        cmp     al,62h
        je      vdm_getpsp
        cmp     al,51h                          ; 51h and 62h are the same
        je      vdm_getpsp                      ; call; 51h was the one DOS
        cmp     al,50h                          ; never wrote down
        je      vdm_setpsp
        cmp     al,26h
        je      vdm_newpsp
        cmp     al,53h
        je      vdm_setdpb
        cmp     al,2Fh
        je      vdm_getdta
        cmp     al,34h
        je      vdm_indosptr
        cmp     al,52h
        je      vdm_lol
        cmp     al,0Eh
        je      vdm_seldrv
        cmp     al,5Dh
        je      vdm_sda
        cmp     al,1Bh
        je      vdm_dsptr
        cmp     al,1Ch
        je      vdm_dsptr
        cmp     al,1Fh
        je      vdm_dsptr
        cmp     al,32h
        je      vdm_dsptr
        cmp     al,63h
        je      vdm_dsptrsi
        cmp     al,38h
        je      vdm_country
        cmp     al,65h
        je      vdm_ctryext
        cmp     al,4Bh
        je      vdm_child
        cmp     al,25h
        je      vdm_setvec
        cmp     al,35h
        je      vdm_getvec
        cmp     al,42h
        je      vdm_seek
        cmp     al,1Ah
        je      vdm_setdta

;--- everything else goes to the kernel's own handler ----------------
        call    vdm_do21
        jmp     vdm_loop

; 1Ah - the DTA, through the kernel's own handler, and the offset it was
; given noted with the address: the FCB record calls hold a DOS program
; to the end of the DTA's SEGMENT, as DOS holds it (FCB.INC fcb_segleft),
; and a flat address has lost which segment that was.  A 1Ah the kernel
; refuses leaves dta_ptr where it was, and the note with it: noted only
; once dta_ptr is the new address, so 2Fh still gives the old DTA as it
; was given (vdm_getdta; BUFTEST 4).
vdm_setdta:
        movzx   eax,word ptr [vdm_ctx+V86C_EDX]
        mov     edx,dword ptr [vdm_ctx+V86C_DS]
        shl     edx,4
        add     edx,eax
        push    eax
        push    edx
        mov     eax,1Ah
        call    vdm_do21
        pop     edx
        pop     eax
        cmp     edx,dword ptr [dta_ptr]
        jne     vdta_kept                       ; refused: the old note stays
        mov     dword ptr ds:[vdm_dtaoff],eax
        mov     dword ptr ds:[vdm_dtaflat],edx
vdta_kept:
        jmp     vdm_loop

;=====================================================================
; vdm_do21 - service one INT 21h out of vdm_ctx.  AL = the function,
;            which the caller has already read out of the context to
;            decide that this call is not one of the special cases
;            above.  Returns with the answer written back into the
;            context.
;
; It is a subroutine rather than a stretch of vdm_loop because a DOS
; box is no longer the only thing that makes 16-bit DOS calls: a
; DEVICE= driver's INIT routine makes them too, from an excursion into
; V86 that has no program, no PSP and no box around it, and it would
; be absurd for the driver that loads it to own a second copy of the
; flattening, the 29h rule and the pointer guard.
;=====================================================================
vdm_do21:
        ; 29h IS THE ONLY DOS CALL THAT ANSWERS IN A POINTER REGISTER.
        ; It leaves SI past the text it parsed, and this bridge is
        ; built on the assumption that pointers only ever travel
        ; inwards - it flattens them on the way in and never looks at
        ; them again, because until the FCB API went in there was
        ; nothing to look at.  Handing the guest the kernel's flat
        ; address there would send it walking off above 1MB with it,
        ; so the ANSWER is carried out as a distance rather than an
        ; address: see p29_adv, which is the one thing 29h publishes
        ; that its own registers cannot.
        mov     byte ptr ds:[vdm_p29],0
        cmp     al,29h
        jne     vd_not29
        mov     byte ptr ds:[vdm_p29],1
vd_not29:
        mov     ah,byte ptr [vdm_ctx+V86C_EAX]  ; AL: the subfunction, for the
        call    vdm_flags                       ; families that need it
        mov     byte ptr ds:[vdm_pf],bl

        movzx   eax,word ptr [vdm_ctx+V86C_EDX]         ; DX, maybe DS:DX
        test    byte ptr ds:[vdm_pf],P_DX
        jz      vd_nodx
        mov     edx,dword ptr [vdm_ctx+V86C_DS]
        shl     edx,4
        add     eax,edx
vd_nodx:
        mov     dword ptr ds:[vdm_adx],eax

        movzx   eax,word ptr [vdm_ctx+V86C_ESI]         ; SI, maybe DS:SI
        test    byte ptr ds:[vdm_pf],P_SI
        jz      vd_nosi
        mov     edx,dword ptr [vdm_ctx+V86C_DS]
        shl     edx,4
        add     eax,edx
vd_nosi:
        mov     dword ptr ds:[vdm_asi],eax

        movzx   eax,word ptr [vdm_ctx+V86C_EDI]         ; DI, maybe ES:DI
        test    byte ptr ds:[vdm_pf],P_DI
        jz      vd_nodi
        mov     edx,dword ptr [vdm_ctx+V86C_ES]
        shl     edx,4
        add     eax,edx
vd_nodi:
        mov     dword ptr ds:[vdm_adi],eax

        movzx   eax,word ptr [vdm_ctx+V86C_EBX]         ; BX, maybe ES:BX
        test    byte ptr ds:[vdm_pf],P_BX
        jz      vd_nobx
        mov     edx,dword ptr [vdm_ctx+V86C_ES]
        test    byte ptr ds:[vdm_pf],P_BXD
        jz      vd_bxes
        mov     edx,dword ptr [vdm_ctx+V86C_DS]
vd_bxes:
        shl     edx,4
        add     eax,edx
vd_nobx:
        mov     ebx,eax

        ; THE POINTER HALF of what buf_ok does for lengths, and the
        ; cheaper half: a guest's segment:offset cannot reach
        ; PMDOS.SYS at all, but it reaches the kernel's low
        ; scaffolding without trying.  0000:0600 is the thunk's
        ; register frame; 0000:0800 is the real-mode stack the kernel
        ; is standing on while it services this very call; and every
        ; DOS program that has ever zeroed a segment register by
        ; accident has pointed somewhere in there.  One byte is the
        ; right measure here - what the call then DOES with the
        ; pointer is measured where the length is known.
        call    vdm_ptrchk
        jc      vd_denied

        mov     edx,dword ptr ds:[vdm_adx]
        mov     esi,dword ptr ds:[vdm_asi]
        mov     edi,dword ptr ds:[vdm_adi]
        movzx   ecx,word ptr [vdm_ctx+V86C_ECX]
        movzx   eax,word ptr [vdm_ctx+V86C_EAX]

        ; DX AND BX COME BACK AS THE GUEST LEFT THEM, unless the call
        ; answered in them.  vdm_result copies the kernel's EDX and EBX
        ; out whole, and for a call that took DS:DX that is the FLAT
        ; address - so the guest's DX came back as the low word of
        ; DS*16+DX.  DOS preserves DX across 3Fh and 40h and MS-DOS's own
        ; SORT counts on it (ADD DX,AX after every read): it read the
        ; right bytes and then believed its text ran on for kilobytes of
        ; whatever the buffer had held, and sorted that too.  A handler
        ; that ANSWERS in DX or BX writes something other than the flat
        ; pointer it was given, which is how the two are told apart.
        ; On the stack rather than in cells: a guest's critical-error
        ; handler makes DOS calls while this one is still open.
        push    dword ptr ds:[vdm_pf]
        push    dword ptr [vdm_ctx+V86C_EAX]    ; the call itself...
        push    dword ptr [vdm_ctx+V86C_EDX]    ; the guest's own DX...
        push    dword ptr [vdm_ctx+V86C_EBX]    ; ...and BX
        push    edx                             ; and what was passed
        push    ebx
        push    dword ptr ds:[vdm_gframe]       ; and which call is open, for
        mov     dword ptr ds:[vdm_gframe],-1    ; a ^C in this one: k21u
        call    k21u                    ; u for the guest's: see buf_ok
        pop     dword ptr ds:[vdm_gframe]       ; writes its frame in
        call    vdm_resregs
        pop     ebx
        pop     edx
        pop     esi                     ; the guest's BX
        pop     edi                     ; the guest's DX
        pop     eax                     ; the guest's AX
        call    vdm_cfput               ; AH: the carry, 6.22's way

        ; 06h's READ ANSWERS IN ZF as well, set when nothing was there,
        ; and vdm_cfput hands back only the carry: the box went on with
        ; the zero flag it had before the call.  A program polling the
        ; keyboard with "mov dl,0FFh / mov ah,6 / int 21h / jz none" took
        ; whatever that was for its answer, and threw away a key it had
        ; been given.  Only the read, and 0Ch's road to it: MS-DOS sets
        ; the caller's ZF there and nowhere else ($RAW_CON_IO).
        cmp     ah,06h
        je      vd_is06
        cmp     ax,0C06h
        jne     vd_zfok
vd_is06:
        mov     ecx,edi                 ; the pop below puts ECX back
        cmp     cl,0FFh                 ; DL = FFh: the read
        jne     vd_zfok
        and     dword ptr [vdm_ctx+V86C_FLAGS],NOT FL_ZF
        test    dword ptr ds:[k21_flg],FL_ZF
        jz      vd_zfok
        or      dword ptr [vdm_ctx+V86C_FLAGS],FL_ZF
vd_zfok:
        pop     ecx                     ; CL = the pointer flags
        test    cl,P_DX
        jz      vd_dxok
        cmp     edx,dword ptr ds:[k21_edx]
        jne     vd_dxok                 ; it answered in DX
        mov     word ptr [vdm_ctx+V86C_EDX],di
vd_dxok:
        test    cl,P_BX
        jz      vd_bxok
        cmp     ebx,dword ptr ds:[k21_ebx]
        jne     vd_bxok
        mov     word ptr [vdm_ctx+V86C_EBX],si
vd_bxok:
        cmp     byte ptr ds:[vdm_p29],0
        je      vd_done
        mov     eax,dword ptr ds:[p29_adv]      ; how far the parse got, as a
        add     word ptr [vdm_ctx+V86C_ESI],ax  ; distance from where it began
vd_done:
        ret

vd_denied:
        mov     word ptr [vdm_ctx+V86C_EAX],ERR_ACCESS
        or      dword ptr [vdm_ctx+V86C_FLAGS],FL_CF
        ret

;---------------------------------------------------------------------
; vdm_ptrchk - every pointer this call flattened, measured against the
;              kernel's own memory.  CF if any of them is in it.
;              EBX holds the flattened BX; the other three are in the
;              vdm_a?? cells, which is why this cannot simply loop.
;---------------------------------------------------------------------
vdm_ptrchk:
        push    eax
        push    ecx
        mov     ecx,1
        test    byte ptr ds:[vdm_pf],P_DX
        jz      vpc_nodx
        mov     eax,dword ptr ds:[vdm_adx]
        call    buf_ok
        jc      vpc_bad
vpc_nodx:
        test    byte ptr ds:[vdm_pf],P_SI
        jz      vpc_nosi
        mov     eax,dword ptr ds:[vdm_asi]
        call    buf_ok
        jc      vpc_bad
vpc_nosi:
        test    byte ptr ds:[vdm_pf],P_DI
        jz      vpc_nodi
        mov     eax,dword ptr ds:[vdm_adi]
        call    buf_ok
        jc      vpc_bad
vpc_nodi:
        test    byte ptr ds:[vdm_pf],P_BX
        jz      vpc_good
        mov     eax,ebx
        call    buf_ok
        jc      vpc_bad
vpc_good:
        pop     ecx
        pop     eax
        clc
        ret
vpc_bad:
        pop     ecx
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; vdm_result - the kernel's answer, back into the guest's registers.
;              Sixteen bits of each, and the carry flag, which for
;              most of the DOS API is the whole return value.  For a
;              call that reports in the carry: 38h and 65h.
; vdm_resregs - the registers alone.
; vdm_rescf - the carry alone.
; vdm_cfput - AH = the function the guest called: the carry, the
;             answer's (vdm_rescf), or the guest's own where MS-DOS 6.22
;             leaves it (vdm_cfkeep).
; vdm_result and vdm_resregs use EAX; the other two keep everything.
;
; MS-DOS 6.22 TOUCHES THE CALLER'S CARRY ONLY IN THE CALLS THAT REPORT
; IN IT: they end through SYS_RET_OK or SYS_RET_ERR, which clear or set
; it in the caller's flags and nothing else (DOS4SRC dos\ms_code.asm),
; and every other call leaves all the flags as the INT pushed them -
; 33h, 50h, 51h and 62h IRET straight back (dos\disp.asm).  Measured
; call by call (KC61.TXT K3, FLG.COM): 00h-37h, 50h-55h, 61h, 62h, 64h
; and 6Bh come back with the caller's CF, set or clear; 38h-4Fh,
; 56h-60h, 63h, 65h-6Ah and 6Ch clear it when they work; ZF moves only
; in 06h's read, and no call moves PF, AF, SF or OF.  Until 2026-12-23
; every call that worked came back here with CF clear, and 18h, 1Dh,
; 1Eh, 20h, 53h, 55h, 61h, 64h and 6Bh with it set: a program that
; keeps a carry of its own across one of those calls lost it.
;---------------------------------------------------------------------
VDM_CFKEEPN     EQU     128             ; vdm_cfkeep's bits
vdm_result:
        call    vdm_resregs
vdm_rescf:
        and     dword ptr [vdm_ctx+V86C_FLAGS],NOT FL_CF
        test    dword ptr ds:[k21_flg],FL_CF
        jz      vr_nocf
        or      dword ptr [vdm_ctx+V86C_FLAGS],FL_CF
vr_nocf:
        ret

vdm_resregs:
        mov     eax,dword ptr ds:[k21_eax]
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        mov     eax,dword ptr ds:[k21_ebx]
        mov     word ptr [vdm_ctx+V86C_EBX],ax
        mov     eax,dword ptr ds:[k21_ecx]
        mov     word ptr [vdm_ctx+V86C_ECX],ax
        mov     eax,dword ptr ds:[k21_edx]
        mov     word ptr [vdm_ctx+V86C_EDX],ax
        ret

vdm_cfput:
        push    eax
        movzx   eax,ah
        cmp     eax,VDM_CFKEEPN
        jae     vcp_ans                         ; past the map: the answer's
        bt      dword ptr ds:[vdm_cfkeep],eax
        jc      vcp_out                         ; the caller's, as it came
vcp_ans:
        call    vdm_rescf
vcp_out:
        pop     eax
        ret

;--- the calls that cannot be passed through -------------------------
; 48h - BX paragraphs.
;
; AND THE BLOCK BELONGS TO THE PROGRAM THAT ASKED FOR IT, which is the
; whole of what this line does and the whole of what was missing.
; lm_alloc leaves a block owning itself; the exit sweep frees by PSP;
; so every allocation a DOS box ever made stood there until the
; machine was switched off.  Nothing complained, because a leak is not
; an error message - it is a largest-free-block that keeps getting
; smaller.  MSD takes two of these and MEM afterwards reported 604K
; free with the biggest run 309K, which is the shape a leak makes.
;
; The CURRENT PSP, not the one the box was started with, because that
; is DOS's own rule and a TSR allocating on somebody's behalf relies
; on it.  In every ordinary case they are the same value.
vdm_alloc:
        movzx   ebx,word ptr [vdm_ctx+V86C_EBX]
        call    lm_alloc
        jc      va_fail
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        mov     dx,word ptr ds:[vdm_curpsp]
        call    lm_setown
        jmp     vdm_okloop
va_fail:
        mov     word ptr [vdm_ctx+V86C_EBX],bx  ; the most there is
        mov     ax,ERR_NOMEM
        jmp     vdm_failax

vdm_dealloc:                                    ; 49h - ES = the block
        mov     eax,dword ptr [vdm_ctx+V86C_ES]
        call    lm_free
        jc      vf_fail
        call    dl_hiretire                     ; a resident program's PSP:
        jmp     vdm_okloop                      ; its stubs go too (DEVLOAD.INC)
vf_fail:
        mov     ax,ERR_BADBLOCK
        jmp     vdm_failax

vdm_setblock:                                   ; 4Ah - ES, BX paragraphs
        mov     eax,dword ptr [vdm_ctx+V86C_ES]
        movzx   ebx,word ptr [vdm_ctx+V86C_EBX]
        call    lm_resize
        jc      vsb_fail
        jmp     vdm_okloop
vsb_fail:
        mov     word ptr [vdm_ctx+V86C_EBX],bx
        jmp     vdm_failax                      ; AX = 8, or 7 (lm_resize)

vdm_getpsp:                                     ; 62h/51h - BX = our PSP
        movzx   eax,word ptr ds:[vdm_curpsp]
        mov     word ptr [vdm_ctx+V86C_EBX],ax
        jmp     vdm_loop                        ; CF as it came (vdm_cfput)

; 50h - set the current PSP.  It moves what 51h/62h answer and NOTHING
; else: the block this VM will give back at the end is the one it was
; given, not whatever a program has since decided to call its own.  A
; TSR swapping PSPs must not be able to make the cleanup free somebody
; else's memory.
vdm_setpsp:
        mov     eax,dword ptr [vdm_ctx+V86C_EBX]
        mov     word ptr ds:[vdm_curpsp],ax
        jmp     vdm_loop                        ; CF as it came (vdm_cfput)

; 26h - a new PSP at DX:0000, as MS-DOS 6.22 makes one (DOS4SRC
; dos\misc.asm, $CREATE_PROCESS_DATA_BLOCK and SETMEM; measured at 6.22's
; prompt, R6P.EXE, H57.TXT 17).  THE COPY IS OF THE CALLER'S CS:0000,
; not of the current PSP: 6.22 takes the code segment for the PSP, as
; DOS 1 did, and a .COM's CS is its PSP.  Its 256 bytes, then the 20
; handles from the table its 34h points to into the new 18h - copied,
; not held again, so no reference count moves - and then SETMEM's own
; (vdm_setmem, which EXEC's PSP has too): INT 20h at 0; vectors 22h-24h
; out of the interrupt table at 0Ah; 32h = 20 and 34h = DX:0018;
; FFFF:FFFF at 38h; INT 21h and RETF at 50h; and at 5 a far call,
; F01D:FEF0 when the copy's top of memory ([2], kept) is 0FFFh or more
; paragraphs above DX, else 0000:00C0, with AL the low byte of the
; offset DOS 4 counts from that distance (6.22's, every one of 19
; distances measured).  At 40h the version a program SETVER does not
; list is told, whatever the caller is told: a program SETVER lists as
; 5.00 gets 06 16 there from 6.22's 26h, 05 00 in its own PSP (measured,
; K61.TXT 7; AFTER-REVIEW item 61 Q18).  It was the caller's until
; 2026-12-23.  The parent, the environment and the rest are
; the copy's.  The current PSP stays; the flags and every other
; register come back as they went in.  Until 2026-12-23 26h failed here
; (AX = 1, CF; AFTER-REVIEW item 61 N15), and 6.22's DEBUG with no file
; to load ran its program with SP = B91Fh, where 6.22 gives FFEEh.
; Memory the guest could not write itself (buf_ok): AX = 5 and CF,
; which 6.22 never says.
vdm_newpsp:
        movzx   esi,word ptr [vdm_ctx+V86C_CS]
        shl     esi,4                           ; the copy, flat
        mov     eax,esi
        mov     ecx,RSP_SIZE
        call    buf_ok
        jc      vnp_deny
        movzx   edi,word ptr [vdm_ctx+V86C_EDX]
        shl     edi,4                           ; the new PSP, flat
        mov     eax,edi
        call    buf_ok
        jc      vnp_deny
        movzx   eax,word ptr [esi+RSP_JFTPTR+2]
        shl     eax,4
        movzx   edx,word ptr [esi+RSP_JFTPTR]
        add     eax,edx                         ; the copy's table, flat
        mov     ecx,20
        call    buf_ok
        jc      vnp_deny
        mov     ebx,eax
        cld
        push    edi
        ; DX and CS are a whole number of paragraphs apart, so a copy by
        ; dwords comes out as 6.22's by words even where the two overlap
        mov     ecx,RSP_SIZE / 4
        rep     movsd
        mov     esi,ebx
        mov     edi,[esp]
        add     edi,RSP_JFT
        mov     ecx,20
        rep     movsb
        pop     edi
        call    vdm_setmem                      ; [2] is the copy's
        mov     byte ptr [vdm_ctx+V86C_EAX],al
        xor     esi,esi                         ; no name: what a program
        call    sv_find                         ; SETVER does not list is told
        mov     [edi+RSP_VERSION],ax
        jmp     vdm_loop
vnp_deny:
        mov     ax,ERR_ACCESS
        jmp     vdm_failax

; 55h - a child PSP at DX:0000, made the current PSP, as MS-DOS 6.22
; makes one (DOS4SRC dos\misc.asm, $Dup_PDB and SETMEM; measured at
; 6.22's prompt, KC61 P55): the current PSP's 256 bytes; its first
; twenty handles held again, each slot's count up by one, but FFh for
; one opened no-inherit and for a closed one (jft_inherit, as at an
; EXEC); the current PSP at 16h; [2] = SI and SETMEM's own (vdm_setmem),
; AL its answer; at 40h the version a program SETVER does not list, as
; 26h's (vdm_newpsp).  DX is the current PSP from here on.  AH, the
; flags and the other registers come back as they went in.
;
; AND DOS'S FRAME ON THE CALLER'S STACK, which 6.22 leaves at every
; INT 21h: AX (AL the answer), BX, CX, DX, SI, DI, BP, DS, ES and the
; INT's IP, CS and flags, 18h bytes under SP, with SS:SP of it at 2Eh
; in the current PSP before the copy, so in the child's too.  The
; child's end comes back to it (vdm_kidend).  PM-DOS writes it for this
; call and 4Bh AL=1 alone (vdm_framepush).
;
; Until 2026-12-23 55h failed here (AX = 1, CF; AFTER-REVIEW item 61
; N3).  NOT 6.22'S: memory the guest could not write itself (buf_ok),
; or a new PSP on the current PSP's handle table, whose counts the copy
; would lose: AX = 5 and CF.  A slot the child's handles would name
; more than 255 times, the most its count holds (jft_room): AX = 4 and
; CF.
VDM_FRAMEN      EQU     12              ; vdm_frame's words: the registers,
VDM_FRAMEREG    EQU     9               ; nine, then IP, CS and the flags
VDM_FRAMELEN    EQU     VDM_FRAMEN * 2
vdm_childpsp:
        movzx   esi,word ptr ds:[vdm_curpsp]
        shl     esi,4                           ; the current PSP, flat
        jz      vcp_deny                        ; none: no parent to copy
        lea     eax,[esi+RSP_STACK]
        mov     ecx,4
        call    buf_ok
        jc      vcp_deny
        movzx   edi,word ptr [vdm_ctx+V86C_EDX]
        shl     edi,4                           ; the new PSP, flat
        cmp     edi,esi
        je      vcp_deny
        mov     eax,edi
        mov     ecx,RSP_SIZE
        call    buf_ok
        jc      vcp_deny
        movzx   eax,word ptr [esi+RSP_JFTPTR+2]
        shl     eax,4
        movzx   edx,word ptr [esi+RSP_JFTPTR]
        add     eax,edx                         ; the current table, flat
        movzx   ecx,word ptr [esi+RSP_JFTLEN]
        add     ecx,eax                         ; and one past its end
        cmp     ecx,edi
        jbe     vcp_tblok                       ; below the new PSP
        lea     edx,[edi+RSP_SIZE]
        cmp     eax,edx
        jb      vcp_deny                        ; under it
vcp_tblok:
        movzx   ecx,word ptr [esi+RSP_JFTLEN]   ; the entries the child
        cmp     ecx,JFT_KIDLEN                  ; takes: twenty at most
        jbe     vcp_cnt
        mov     ecx,JFT_KIDLEN
vcp_cnt:
        lea     edx,[eax+ecx]
        cmp     edx,110000h
        ja      vcp_cntok                       ; (jft_inherit takes none)
        mov     dl,JFR_CHILD                    ; and room in their counts
        call    jft_room                        ; (JFT.INC)
        jnc     vcp_cntok
        mov     ax,ERR_NOHANDLES
        jmp     vdm_failax
vcp_cntok:
        call    vdm_frameok                     ; room for the frame
        jc      vcp_deny
        push    esi
        push    edi
        cld
        mov     ecx,RSP_SIZE / 4                ; paragraphs apart: as 6.22's
        rep     movsd                           ; copy by words (vdm_newpsp)
        pop     edi
        mov     ax,word ptr ds:[vdm_parpsp]
        push    eax
        mov     ax,word ptr ds:[vdm_curpsp]
        mov     word ptr ds:[vdm_parpsp],ax     ; the parent jft_inherit
        call    jft_inherit                     ; takes the handles from
        pop     eax
        mov     word ptr ds:[vdm_parpsp],ax
        mov     ax,word ptr ds:[vdm_curpsp]
        mov     word ptr [edi+RSP_PARENT],ax
        mov     eax,dword ptr [vdm_ctx+V86C_EDX]
        mov     word ptr ds:[vdm_curpsp],ax     ; the child is current
        call    vdm_kidadd                      ; and noted (vdm_kidleft)
        mov     eax,dword ptr [vdm_ctx+V86C_ESI]
        mov     word ptr [edi+RSP_MEMTOP],ax
        call    vdm_setmem
        mov     byte ptr [vdm_ctx+V86C_EAX],al
        xor     esi,esi                         ; no name: what a program
        call    sv_find                         ; SETVER does not list is told
        mov     [edi+RSP_VERSION],ax
        pop     esi
        call    vdm_framepush                   ; the frame, SS:SP at 2Eh
        mov     [esi+RSP_STACK],eax
        mov     [edi+RSP_STACK],eax
        jmp     vdm_loop
vcp_deny:
        mov     ax,ERR_ACCESS
        jmp     vdm_failax

;---------------------------------------------------------------------
; vdm_frameok   - CF clear if the guest could write DOS's frame itself
;                 (buf_ok): VDM_FRAMELEN bytes under its SS:SP, and
;                 where SP is lower than that, the part a PUSH wraps to
;                 the top of the segment.
; vdm_framepush - the frame written there, as 6.22 leaves one at an
;                 INT 21h: AX, BX, CX, DX, SI, DI, BP, DS, ES, then IP,
;                 CS and the flags, from vdm_ctx, and SP as it was.  EAX
;                 = SS:SP of the frame, for a PSP's 2Eh.  vdm_frameok
;                 first.
; Both preserve every other register.  55h (vdm_childpsp) and 4Bh AL=1
; (vc_load1) write one; a child's end comes back through it
; (vdm_frameback).
;---------------------------------------------------------------------
vdm_frameok:
        pushad
        movzx   ebx,word ptr [vdm_ctx+V86C_ESP]
        movzx   edx,word ptr [vdm_ctx+V86C_SS]
        shl     edx,4                           ; the stack's segment, flat
        cmp     ebx,VDM_FRAMELEN
        jb      vfo_wrap
        lea     eax,[edx+ebx-VDM_FRAMELEN]
        mov     ecx,VDM_FRAMELEN
        call    buf_ok
        jmp     short vfo_out
vfo_wrap:                                       ; the frame wraps the segment:
        lea     eax,[edx+ebx+10000h-VDM_FRAMELEN]
        mov     ecx,VDM_FRAMELEN                ; its top...
        sub     ecx,ebx
        call    buf_ok
        jc      vfo_out
        mov     eax,edx                         ; ...and its bottom
        mov     ecx,ebx
        call    buf_ok
vfo_out:
        popad                                   ; (CF as buf_ok left it)
        ret

vdm_framepush:
        push    ebx
        push    edx
        mov     ebx,dword ptr [vdm_ctx+V86C_ESP]
        mov     edx,VDM_FRAMEN
vfp_push:
        dec     edx
        movzx   eax,byte ptr [vdm_frame+edx]
        mov     eax,dword ptr [vdm_ctx+eax]
        call    vdm_cpush
        or      edx,edx
        jnz     vfp_push
        mov     eax,dword ptr [vdm_ctx+V86C_SS]
        shl     eax,16
        mov     ax,word ptr [vdm_ctx+V86C_ESP]  ; SS:SP of the frame
        mov     dword ptr [vdm_ctx+V86C_ESP],ebx
        pop     edx
        pop     ebx
        ret

;---------------------------------------------------------------------
; vdm_kidof - EDX = a PSP's segment.  CF clear if it is a child of the
;             running program's PSP (vdm_pspseg), or a child of one, up
;             to sixteen deep, by the parents at 16h: a PSP 55h made, or
;             26h and 50h.  Everything preserved.
;---------------------------------------------------------------------
VDM_KIDMAX      EQU     16
vdm_kidof:
        push    eax
        push    ecx
        push    edx
        movzx   ecx,word ptr ds:[vdm_pspseg]
        or      ecx,ecx
        jz      vko_no
        movzx   edx,dx
        cmp     edx,ecx
        je      vko_no                          ; the program itself
        mov     eax,VDM_KIDMAX
vko_up:
        or      edx,edx
        jz      vko_no
        shl     edx,4
        movzx   edx,word ptr [edx+RSP_PARENT]   ; a generation up
        cmp     edx,ecx
        je      vko_yes
        dec     eax
        jnz     vko_up
vko_no:
        pop     edx
        pop     ecx
        pop     eax
        stc
        ret
vko_yes:
        pop     edx
        pop     ecx
        pop     eax
        clc
        ret

;--- vdm_kidnow - vdm_kidof, and the program is in its own loop: not in a
;--- handler the kernel called into the box in the middle of a call of
;--- its own (INT 24h, an idle hook: dpmi_rmact, crit_busy), where the
;--- kernel's call is still open and only the whole program's end
;--- unwinds it (vdm_exitprog).  Everything preserved.
vdm_kidnow:
        cmp     dword ptr ds:[dpmi_rmact],0
        jne     vkn_no
        cmp     byte ptr [crit_busy],0
        jne     vkn_no
        jmp     vdm_kidof
vkn_no:
        stc
        ret

;---------------------------------------------------------------------
; vdm_kidend  - EDX = the current PSP, a child of the running program
;               (vdm_kidof), and EAX = its code: 4Ch, or 00h or INT 20h
;               from its own segment.
; vdm_kidendt - the same with vdm_exit and vdm_extype set already: a ^C
;               a handler ends, an Abort, a fault (vdm_killprog).
; The child ends and the program goes on, as 6.22 ends a current PSP
; that is not its own parent (DOS4SRC dos\ctrlc.asm, reset_environment;
; measured, KC61 P55, K5 and KL): INT 22h, 23h and 24h from its 0Ah;
; its handles let go (jft_end), the files its FCBs opened closed
; (fcb_pspend; KC61.TXT round 8) and its memory freed; its parent current
; again; 4Dh's code its.  The program then goes on at INT 22h, with the
; registers and the stack of the frame at its parent's 2Eh, the 55h or
; 4Bh AL=1 call's (vdm_frameback), and the flags 6.22's reset_return
; leaves (F202h through an IRET; a 386 shows 7202h): IF, and IOPL 3 and
; NT, which a box only ever sees (V86_VFLAGS).  Until 2026-12-24 the
; flags were 0202h (AFTER-REVIEW item 61 KD5, KD19).
;
; AN INT 22h THAT IS THE BOX'S OWN STUB is a terminate address nobody
; set, which on 6.22 is the program's own: its parent's EXEC returns
; there.  So the program ends, with the child's code (vdm_exitprog).
;---------------------------------------------------------------------
vdm_kidend:
        mov     dword ptr ds:[vdm_exit],eax
        mov     dword ptr ds:[vdm_extype],VDX_NORMAL
vdm_kidendt:
        movzx   esi,dx
        shl     esi,4                           ; the child, flat
        mov     ax,word ptr [esi+RSP_PARENT]
        push    eax                             ; (before its memory goes)
        call    vdm_termvecsx
        mov     byte ptr [crit_exiting],1       ; an Abort is a Fail, as in
        mov     ax,word ptr ds:[vdm_pspseg]     ; vdm_cleanup
        push    eax
        mov     word ptr ds:[vdm_pspseg],dx     ; jft_end's table: the child's
        call    jft_end
        pop     eax
        mov     word ptr ds:[vdm_pspseg],ax
        movzx   eax,dx
        call    vdm_kiddrop
        call    fcb_pspend                      ; its FCBs' files (FCB.INC)
        call    lm_freeown
        call    dos_commit
        mov     byte ptr [crit_exiting],0
        pop     eax
        mov     word ptr ds:[vdm_curpsp],ax
        mov     eax,dword ptr ds:[22h*4]
        movzx   ecx,word ptr ds:[dvs_seg]
        shl     ecx,16
        mov     cx,(22h - 20h) * DVS_LEN        ; the box's own stub for 22h
        cmp     eax,ecx
        je      vdm_exitprog
        movzx   ecx,ax
        mov     dword ptr [vdm_ctx+V86C_EIP],ecx
        shr     eax,16
        mov     dword ptr [vdm_ctx+V86C_CS],eax
        mov     dword ptr [vdm_ctx+V86C_FLAGS],EFL_IF OR V86_VFLAGS
        call    vdm_frameback
        jmp     vdm_loop

;---------------------------------------------------------------------
; vdm_frameback - the registers and the stack a child's end comes back
;                 with (vdm_kidend): the frame at the current PSP's 2Eh
;                 (55h's or 4Bh AL=1's), AX, BX, CX, DX, SI, DI, BP, DS and ES
;                 out of it and SS:SP just past it, as 6.22's
;                 restore_world and IRET leave them (DOS4SRC dos\ctrlc.asm).
;                 No frame there - 2Eh 0, or one that would wrap its
;                 segment - leaves them as the call that ended the child
;                 had them.  Everything preserved.
;---------------------------------------------------------------------
vdm_frameback:
        pushad
        movzx   esi,word ptr ds:[vdm_curpsp]
        shl     esi,4
        jz      vfb_out
        mov     eax,[esi+RSP_STACK]
        or      eax,eax
        jz      vfb_out
        movzx   ebx,ax                          ; SP
        cmp     ebx,10000h - VDM_FRAMELEN
        ja      vfb_out
        shr     eax,16                          ; SS
        mov     dword ptr [vdm_ctx+V86C_SS],eax
        shl     eax,4
        lea     esi,[eax+ebx]                   ; the frame, flat
        add     ebx,VDM_FRAMELEN
        mov     word ptr [vdm_ctx+V86C_ESP],bx
        xor     edx,edx
vfb_reg:
        movzx   ecx,byte ptr [vdm_frame+edx]
        mov     ax,[esi+edx*2]
        mov     word ptr [vdm_ctx+ecx],ax
        inc     edx
        cmp     edx,VDM_FRAMEREG
        jb      vfb_reg
vfb_out:
        popad
        ret

;---------------------------------------------------------------------
; vdm_kidsweep - the program at this level is ending (vdm_cleanup) with
;                a child PSP still current: 00h or INT 20h from code not
;                the child's, a ^C or a fault where the child could not
;                end alone (vdm_kidnow), the box ending (vdm_abend).
;                Each child from the current PSP up gives back its
;                handles (jft_exit) and its memory, and the program's
;                PSP is current again.  Everything preserved.
;---------------------------------------------------------------------
vdm_kidsweep:
        pushad
        mov     ecx,VDM_KIDMAX
vks_one:
        movzx   edx,word ptr ds:[vdm_curpsp]
        call    vdm_kidof
        jc      vks_out
        mov     esi,edx
        shl     esi,4
        mov     ax,word ptr [esi+RSP_PARENT]
        push    eax
        mov     ax,word ptr ds:[vdm_pspseg]
        push    eax
        mov     word ptr ds:[vdm_pspseg],dx
        call    jft_exit
        pop     eax
        mov     word ptr ds:[vdm_pspseg],ax
        mov     eax,edx
        call    lm_freeown
        pop     eax
        mov     word ptr ds:[vdm_curpsp],ax
        loop    vks_one
vks_out:
        popad
        ret

;---------------------------------------------------------------------
; vdm_kidadd  - AX = a child PSP 55h or 4Bh AL=1 has just made for the
;               running program (vdm_pspseg): noted in vdm_kids, once.
;               A full table notes nothing.  Everything preserved.
; vdm_kiddrop - AX = a child PSP that has ended: no longer noted.
;               Everything preserved.
; vdm_kidleft - the program at this level is ending (vdm_cleanup): each
;               child noted for it that is not current, and is still a
;               PSP of its (vdm_kidof), lets go its handles (jft_exit).
;               Its memory stays: a block it was given while current is
;               its own, as on 6.22.  None is noted for the program any
;               more.  Everything preserved.
; vdm_kidkeep - the same for a program that stays resident, which keeps
;               every handle its children hold: they are only forgotten.
;
; A CHILD LEFT BEHIND, 50h back to the program, HELD ITS HANDLES UNTIL
; THE BOX ENDED: each file it inherited stayed open, and the AUX and the
; PRN it was given (AFTER-REVIEW item 61 KQ7).  MS-DOS 6.22 at the
; program's end: with SHARE the files the program opened are closed,
; the child's hold or not; without it the child's hold stays until the
; machine starts again, the file's entry and the devices' counts too
; (measured, KC61.TXT round 8, R8-2; DOS4SRC dos\abort.asm, DOS_ABORT:
; the sharer closes by the PSP that opened them).  Here the hold goes
; at the program's end either way, so no entry is held longer than on
; 6.22.  A child still current then is vdm_kidsweep's.
;---------------------------------------------------------------------
VDM_KIDTAB      EQU     8               ; vdm_kids' entries
vdm_kidadd:
        push    ecx
        push    edx
        push    esi
        call    vdm_kiddrop             ; once
        movzx   edx,ax
        or      edx,edx
        jz      vka_out
        movzx   ecx,word ptr ds:[vdm_pspseg]
        shl     ecx,16
        or      edx,ecx                 ; the program's PSP, then the child's
        mov     esi,OFFSET vdm_kids
        mov     ecx,VDM_KIDTAB
vka_lp:
        cmp     dword ptr [esi],0
        je      vka_put
        add     esi,4
        loop    vka_lp
        jmp     short vka_out           ; full: not noted
vka_put:
        mov     [esi],edx
vka_out:
        pop     esi
        pop     edx
        pop     ecx
        ret

vdm_kiddrop:
        push    ecx
        push    esi
        mov     esi,OFFSET vdm_kids
        mov     ecx,VDM_KIDTAB
vkd_lp:
        cmp     word ptr [esi],ax
        jne     vkd_next
        mov     dword ptr [esi],0
vkd_next:
        add     esi,4
        loop    vkd_lp
        pop     esi
        pop     ecx
        ret

vdm_kidkeep:
        pushad
        mov     ebp,1                   ; forget only
        jmp     short vkl_go
vdm_kidleft:
        pushad
        xor     ebp,ebp
vkl_go:
        mov     esi,OFFSET vdm_kids
        mov     ecx,VDM_KIDTAB
        movzx   ebx,word ptr ds:[vdm_pspseg]
vkl_lp:
        mov     eax,[esi]
        or      eax,eax
        jz      vkl_next
        mov     edx,eax
        shr     edx,16
        cmp     edx,ebx
        jne     vkl_next                ; another level's
        mov     dword ptr [esi],0
        or      ebp,ebp
        jnz     vkl_next
        movzx   edx,ax                  ; the child
        cmp     dx,word ptr ds:[vdm_curpsp]
        je      vkl_next
        call    vdm_kidof
        jc      vkl_next                ; no longer a PSP of the program's
        mov     edi,edx
        shl     edi,4
        cmp     word ptr [edi],20CDh
        jne     vkl_next                ; nor a PSP at all
        mov     word ptr ds:[vdm_pspseg],dx     ; jft_exit's table: the child's
        call    jft_exit
        mov     word ptr ds:[vdm_pspseg],bx
vkl_next:
        add     esi,4
        loop    vkl_lp
        popad
        ret

; 53h - a drive parameter block at ES:BP from the BIOS parameter block
; at DS:SI, as MS-DOS 6.22 builds one (DOS4SRC dos\misc.asm, $SETDPB;
; measured at 6.22's prompt over a DPB filled first, KC61 P53): the
; sector size at 2; with FATs, the cluster mask at 4 and its shift at 5,
; the first FAT at 6, the FAT count at 8, the root's entries at 9, the
; first data sector at 0Bh, the highest cluster plus one at 0Dh, the
; FAT's sectors at 0Fh, the root's first sector at 11h and the media at
; 17h.  A 16-bit total of 0 takes the 32-bit one at 15h.  The sums are
; 16 bits, as 6.22's.  With no FATs: the sector size, a FAT count of 0
; and the size plus one at 0Dh.  Both ways 0 at 1Dh and FFFFh at 1Fh,
; and the rest - drive, unit, driver, next DPB - as it was.  AL = the
; low byte of 0Dh's word; the flags and the other registers as they
; went in.  Until 2026-12-23 53h failed here (AX = 1, CF; AFTER-REVIEW
; item 61 N3).  NOT 6.22'S, where 6.22 does not come back: 0 sectors a
; cluster (it counts the shift for ever) is a shift of 0, and a sector
; under 32 bytes (it divides by 0) no root sectors.  A DPB the guest
; could not write itself (buf_ok), or a BPB past 10FFFFh: AX = 5, CF.
VDM_BPBLEN      EQU     19h             ; a BPB to its 32-bit total
VDM_DPBLEN      EQU     21h             ; a DPB to its free count
vdm_setdpb:
        movzx   esi,word ptr [vdm_ctx+V86C_DS]
        shl     esi,4
        movzx   eax,word ptr [vdm_ctx+V86C_ESI]
        add     esi,eax                         ; the BPB, flat
        movzx   edi,word ptr [vdm_ctx+V86C_ES]
        shl     edi,4
        movzx   eax,word ptr [vdm_ctx+V86C_EBP]
        add     edi,eax                         ; the DPB, flat
        mov     eax,edi
        mov     ecx,VDM_DPBLEN
        call    buf_ok
        jc      vpb_deny
        lea     eax,[esi+VDM_BPBLEN]
        cmp     eax,110000h                     ; the kernel is not a BPB
        ja      vpb_deny
        mov     ax,word ptr [esi]               ; bytes in a sector
        mov     word ptr [edi+2],ax
        cmp     byte ptr [esi+5],0
        jne     vpb_fat
        mov     byte ptr [edi+8],0              ; no FATs
        jmp     vpb_end
vpb_fat:
        mov     bx,ax                           ; BX = the sector's size
        mov     al,byte ptr [esi+2]             ; sectors a cluster
        dec     al
        mov     byte ptr [edi+4],al             ; the mask
        movzx   eax,byte ptr [esi+2]
        bsf     eax,eax                         ; the shift: the low zero
        jnz     vpb_shift                       ; bits, which 6.22 counts
        xor     eax,eax
vpb_shift:
        mov     byte ptr [edi+5],al
        push    eax
        mov     ax,word ptr [esi+3]
        mov     word ptr [edi+6],ax             ; the first FAT
        mov     al,byte ptr [esi+5]
        mov     byte ptr [edi+8],al             ; the FATs
        movzx   eax,word ptr [esi+6]
        mov     word ptr [edi+9],ax             ; the root's entries
        movzx   ecx,bx
        shr     ecx,5                           ; entries a sector holds
        jz      vpb_noroot
        dec     ax
        add     ax,cx                           ; rounded up, in 16 bits
        xor     edx,edx
        div     ecx
        mov     ecx,eax                         ; ECX = the root's sectors
vpb_noroot:
        mov     ax,word ptr [esi+8]
        mov     word ptr [edi+0Dh],ax           ; the total, until the end
        mov     al,byte ptr [esi+0Ah]
        mov     byte ptr [edi+17h],al           ; the media
        mov     ax,word ptr [esi+0Bh]
        mov     word ptr [edi+0Fh],ax           ; sectors a FAT
        movzx   edx,byte ptr [esi+5]
        mul     dx                              ; all the FATs, low word
        add     ax,word ptr [edi+6]
        mov     word ptr [edi+11h],ax           ; the root's first sector
        add     ax,cx
        mov     word ptr [edi+0Bh],ax           ; the first data sector
        pop     ecx                             ; CL = the shift
        cmp     word ptr [edi+0Dh],0
        jne     vpb_small
        mov     edx,dword ptr [esi+15h]         ; the 32-bit total
        movzx   eax,ax
        sub     edx,eax
        shr     edx,cl
        mov     eax,edx
        jmp     short vpb_end
vpb_small:
        mov     dx,word ptr [edi+0Dh]
        sub     dx,ax                           ; the data sectors
        shr     dx,cl
        mov     ax,dx
vpb_end:
        inc     ax
        mov     word ptr [edi+0Dh],ax
        mov     word ptr [edi+1Dh],0            ; the next free cluster
        mov     word ptr [edi+1Fh],0FFFFh       ; and the free count unknown
        mov     byte ptr [vdm_ctx+V86C_EAX],al
        jmp     vdm_loop
vpb_deny:
        mov     ax,ERR_ACCESS
        jmp     vdm_failax

; 5E00h - the machine's name, at the prompt as in a box (RMDOS answers
; the same): none set, CX = 0, the name 15 spaces and a 0 at DS:DX, AX
; = 0 and CF clear, the other flags and DX as they came - as 6.22
; without a network (measured, KC61 QX).  The rest of 5Eh is the
; kernel's.  Until 2026-12-23 AX = 1 and CF (AFTER-REVIEW item 61 Q5).
; NOT 6.22'S: a buffer the guest could not write itself (buf_ok): AX =
; 5 and CF.
vdm_machname:
        cmp     byte ptr [vdm_ctx+V86C_EAX],0
        jne     vmn_kern
        movzx   edi,word ptr [vdm_ctx+V86C_DS]
        shl     edi,4
        movzx   eax,word ptr [vdm_ctx+V86C_EDX]
        add     edi,eax                         ; the name's 16 bytes, flat
        mov     eax,edi
        mov     ecx,16
        call    buf_ok
        jc      vpb_deny
        mov     eax,20202020h
        mov     [edi],eax
        mov     [edi+4],eax
        mov     [edi+8],eax
        mov     dword ptr [edi+12],00202020h    ; 15 spaces and the 0
        mov     word ptr [vdm_ctx+V86C_ECX],0
        mov     word ptr [vdm_ctx+V86C_EAX],0
        jmp     vdm_okloop
vmn_kern:
        call    vdm_do21
        jmp     vdm_loop

; 2Fh - ES:BX = the DTA, AS 1AH GAVE IT (or PSP:0080 at the start), as
; 6.22 answers (measured, FCB3.TXT A2): the segment and offset noted by
; vdm_setdta while dta_ptr still agrees with the note, else the flat
; address split.  It was always split until 2026-12-20: PSP:0080 read
; back as (PSP+8):0000.
vdm_getdta:
        mov     eax,dword ptr [dta_ptr]
        cmp     eax,dword ptr ds:[vdm_dtaflat]
        jne     vgd_split                       ; moved by someone else
        mov     edx,eax
        mov     eax,dword ptr ds:[vdm_dtaoff]
        sub     edx,eax
        shr     edx,4
        jmp     short vgd_put
vgd_split:
        mov     edx,eax
        shr     edx,4
        and     eax,0Fh
vgd_put:
        mov     word ptr [vdm_ctx+V86C_EBX],ax
        mov     dword ptr [vdm_ctx+V86C_ES],edx
        jmp     vdm_loop

; 34h - ES:BX = the InDOS flag.  A guest can only hold an address as a
; segment and an offset, which is the entire reason the flag lives at
; DOS_INDOS in the BIOS data area rather than in the kernel's data
; with everything else it belongs with.  0040:00F7 is what a TSR sees.
;
; ...IN THE DOS DATA SEGMENT NOW, AND AS DOS SAYS IT: the segment is
; the DOS data segment's own and the offset is the flag's in it,
; 0400:0321, not the same byte normalised to 0432:0001.  A program that
; takes ES from here as the DOS data segment - IFSMGR.386 adds DOS 5's
; offsets to it - is entitled to (2026-10-06; dd_split).
vdm_indosptr:
        mov     eax,DOS_INDOS
        call    dd_split                        ; -> DX:AX
        mov     word ptr [vdm_ctx+V86C_EBX],ax
        mov     dword ptr [vdm_ctx+V86C_ES],edx
        jmp     vdm_loop                        ; CF as it came (vdm_cfput)

; 52h - ES:BX = the list of lists.  DOS's most-used undocumented call,
; and the one this bridge could NOT pass through to the kernel: fn52
; answers a flat pointer to dos_lol, vdm_result would hand the guest
; its bottom sixteen bits with ES left at whatever it happened to be,
; and the program would read a first-MCB segment out of a stranger's
; memory.  A memory-mapping tool then walks 'M' blocks from a random
; segment, never meets a 'Z', and never faults either, because every
; byte of it is mapped - so it wraps the 20-bit address space until
; somebody reaches for the power switch.  That is a hang with no
; exception behind it, which is exactly what Quarterdeck's Manifest
; did at its splash screen.
;
; The two drive counts and LASTDRIVE are filled HERE rather than in
; vdm_lolinit, because a volume can be mounted after boot and a count
; copied once would be a lie the moment it was - and because
; vdm_lolinit runs at boot, BEFORE CONFIG.SYS has been read at all, so
; a LASTDRIVE= written there would be the default every time.
; 1Bh, 1Ch and 63h - the calls that answer a FLAT pointer in a
; register the guest reads as DS:something.  The kernel's handlers
; deliberately keep what they point at inside the guest block, so all
; three need the same three lines: run the call, then split the flat
; address it answered back into a segment and an offset.
;
; ONE HANDLER FOR THREE CALLS because the difference between them is
; which register the offset goes in, and that is decided by AH.  What
; they share - a pointer below 1MB, and DS moved rather than ES - is
; the whole of what the bridge has to do.
;
; DS IS THE CALLER'S AND WE ARE MOVING IT.  That is what DOS did, and
; a program that calls one of these has already pushed DS or does not
; want it back.
; 38h - country information.  DS:DX is a buffer, EXCEPT when DX is
; FFFFh, which means "set" and is a sentinel rather than an address.
;
; That is why it cannot go in vdm_ptrtab: a blanket P_DX would flatten
; the sentinel into DS*16+FFFF, which is a perfectly ordinary address
; and no longer FFFFh, so the kernel would take a set for a get and
; write 34 bytes over the end of the guest's segment.  The same trap
; vdm_subptr's comment describes for 71h/47h, one function lower.
vdm_country:
        movzx   edx,word ptr [vdm_ctx+V86C_EDX]
        cmp     edx,0FFFFh
        je      vco_run                         ; leave it alone
        mov     eax,dword ptr [vdm_ctx+V86C_DS]
        shl     eax,4
        add     edx,eax
vco_run:
        ; ALL FOUR, INCLUDING THE ONE THIS CALL HAS NO USE FOR.
        ; vdm_result copies EAX, EBX, ECX and EDX back into the guest,
        ; so a register this does not LOAD is not "left alone" - it is
        ; handed back holding whatever the kernel last had in it.  CX
        ; is neither an input to 38h nor an output from it, and real
        ; DOS preserves it; ours was returning zero, because the
        ; kernel's own `rep movsb` copying the country block is the
        ; last thing to touch ECX before the frame is built.
        ;
        ; That cost MS-DOS 6.22's MEM.EXE its numbers.  Its message
        ; service formats every figure it prints by pushing digits and
        ; COUNTING THEM IN CX, which it does not zero first - and it
        ; calls 38h for the thousands separator on the way.  So the
        ; count arrived poisoned, the digit collector popped two words
        ; that were never digits, and MEM printed 1,703,7.. for 17,037
        ; and then flooded the screen.
        ;
        ; The general rule, and it is worth more than the fix: A
        ; REGISTER THE SPECIFICATION CALLS UNDEFINED IS STILL THE SAME
        ; VALUE EVERY TIME ON REAL DOS, and somebody has built on it.
        movzx   eax,word ptr [vdm_ctx+V86C_EAX]
        movzx   ebx,word ptr [vdm_ctx+V86C_EBX]
        movzx   ecx,word ptr [vdm_ctx+V86C_ECX]
        ; ...and the same rule for DX, which went in as the flat address
        ; of the buffer and came back out as its low word.  38h answers
        ; in BX and the buffer; DX is the guest's.
        push    dword ptr [vdm_ctx+V86C_EDX]
        call    k21
        call    vdm_result
        pop     eax
        mov     word ptr [vdm_ctx+V86C_EDX],ax
        jmp     vdm_loop

; 65h - extended country information, and the clearest case yet of why
; vdm_ptrtab cannot answer for a whole function at once: 01h takes a
; buffer in ES:DI, 21h and 22h take a string in DS:DX, and 20h and 23h
; take a character in DL and no pointer whatever.  One flag byte keyed
; on AH would have to be wrong for at least two of those, and being
; wrong here means either handing the kernel an offset with no segment
; or turning a character into a megabyte-wide address.
vdm_ctryext:
        ; BX AS WELL, since 2026-10-10: 6501h takes a code page in it
        ; and a country in DX, and until COUNTRY.SYS there was one of
        ; each and nothing read them.  It was scratch here, and came
        ; back to the guest as part of ES times sixteen.
        movzx   eax,word ptr [vdm_ctx+V86C_EAX]
        movzx   ebx,word ptr [vdm_ctx+V86C_EBX]
        movzx   ecx,word ptr [vdm_ctx+V86C_ECX]
        movzx   edx,word ptr [vdm_ctx+V86C_EDX]
        movzx   edi,word ptr [vdm_ctx+V86C_EDI]

        cmp     al,01h
        je      vce_esdi
        cmp     al,02h                  ; the tables: five bytes at ES:DI
        jb      vce_nottab
        cmp     al,07h
        jbe     vce_esdi
vce_nottab:
        cmp     al,21h
        je      vce_dsdx
        cmp     al,22h
        je      vce_dsdx
        cmp     al,0A1h                 ; and DOS 7's names for the two
        je      vce_dsdx
        cmp     al,0A2h
        je      vce_dsdx
        jmp     short vce_run           ; 20h, 23h and anything unknown

vce_esdi:
        mov     esi,dword ptr [vdm_ctx+V86C_ES]
        shl     esi,4
        add     edi,esi
        jmp     short vce_run
vce_dsdx:
        mov     esi,dword ptr [vdm_ctx+V86C_DS]
        shl     esi,4
        add     edx,esi
        ; 21h and 22h answer in the string, not in DX - which comes back
        ; as the guest left it, for the reason vdm_do21 gives
        push    dword ptr [vdm_ctx+V86C_EDX]
        call    k21
        call    vdm_result
        pop     eax
        mov     word ptr [vdm_ctx+V86C_EDX],ax
        jmp     vdm_loop
vce_run:
        call    k21
        call    vdm_result
        jmp     vdm_loop

; WHICH REGISTER IS DECIDED BEFORE THE CALL AND NOT AFTER.  vdm_resregs
; writes the ANSWER's AX into the context, so by the time the pointer
; needs splitting there is no function number left to test - reading
; AH there would be reading whatever the call returned.
vdm_dsptr:                                      ; 1Bh, 1Ch, 1Fh, 32h - in BX
        mov     byte ptr ds:[vdm_dssi],0
        jmp     short vd_go
; 5D06h - ES:BX would be wrong here and DS:SI is right: the swappable
; data area is answered in the SAME register pair 63h uses, and for the
; same reason 1Bh, 1Ch and 63h needed a handler at all - fn5D hands
; back a FLAT address in ESI and a guest cannot hold one.  So this is
; vdm_dsptrsi with a different door on it.
;
; Only AL=06h.  The rest of the 5Dh family is refused by the kernel
; (see fn5D), and refusing it through the ordinary bridge keeps the
; error the kernel's rather than making up a second one here.
vdm_sda:
        cmp     byte ptr [vdm_ctx+V86C_EAX],06h
        je      vdm_dsptrsi
        call    vdm_do21
        jmp     vdm_loop

vdm_dsptrsi:                                    ; 63h - offset in SI
        mov     byte ptr ds:[vdm_dssi],1
vd_go:
        ; All four, for the reason vdm_country gives at length: what is
        ; not loaded comes back to the guest as the kernel's leftovers.
        ; 1Bh and 1Ch answer IN CX, so the handler overwrites it - but
        ; 63h does not, and a guest calling 63h was having its CX taken
        ; away by a routine that had no interest in it.
        movzx   eax,word ptr [vdm_ctx+V86C_EAX]
        movzx   ebx,word ptr [vdm_ctx+V86C_EBX]
        movzx   ecx,word ptr [vdm_ctx+V86C_ECX]
        movzx   edx,word ptr [vdm_ctx+V86C_EDX]
        push    eax                             ; the call, for vdm_cfput
        call    k21
        call    vdm_resregs
        pop     eax
        call    vdm_cfput
        test    dword ptr ds:[k21_flg],FL_CF
        jnz     vdm_loop                        ; it failed, and the pointer
                                                ; in it means nothing
        cmp     byte ptr [vdm_ctx+V86C_EAX],0FFh
        je      vdm_loop                        ; 1Bh, 1Ch, 1Fh and 32h's
                                                ; bad-drive answer, which is
                                                ; not a carry

        mov     eax,dword ptr ds:[k21_ebx]
        cmp     byte ptr ds:[vdm_dssi],0
        je      vd_split
        mov     eax,dword ptr ds:[k21_esi]
vd_split:
        call    dd_split
        cmp     byte ptr ds:[vdm_dssi],0
        jne     vd_si
        mov     word ptr [vdm_ctx+V86C_EBX],ax
        jmp     short vd_ds
vd_si:
        mov     word ptr [vdm_ctx+V86C_ESI],ax
vd_ds:
        mov     dword ptr [vdm_ctx+V86C_DS],edx
        jmp     vdm_loop

;---------------------------------------------------------------------
; vdm_seldrv - 0Eh, select the default drive, for a DOS box: a letter
;              that names a drive becomes the default WITHOUT A LOOK AT
;              THE DISK, as MS-DOS's $SET_DEFAULT_DRIVE does it.
;
; The kernel's fn0E mounts the volume first, and leaves the default
; alone if it will not mount - which is what CMD.EXE's "A:" is built
; on, and it stays that way for the native shell.  A DOS program was
; never promised it.  MSD walks every letter with 0Eh and 19h to see
; which exist, and on an empty diskette drive the mount was a critical
; error, which MSD's own handler noted and answered and which then
; ended MSD /P's report at Disk Drives with "Error Writing" (2026-10-09).
; Under MS-DOS the disk is read when something reads it, and a
; program's INT 24h handler hears about it then; that is so here now,
; and 16-bit COMMAND.COM's prompt asks 47h, as MS-DOS's does.
;---------------------------------------------------------------------
vdm_seldrv:
        mov     al,byte ptr [vdm_ctx+V86C_EDX]  ; DL, 0 = A:
        cmp     al,MAX_DRIVES
        jae     vsl_out
        call    drv_slot                        ; AL -> EBX, the row
        test    byte ptr [ebx+DRV_FLAGS],DRVF_PRESENT
        jz      vsl_out
        mov     byte ptr ds:[cur_drive],al
vsl_out:
        call    ld_count                        ; as fn0E answers
        mov     byte ptr [vdm_ctx+V86C_EAX],al
        jmp     vdm_loop

vdm_lol:
        call    vdm_lolfresh
        jc      vl_nolol
        mov     word ptr [vdm_ctx+V86C_EBX],GLOL_PTR
        mov     dword ptr [vdm_ctx+V86C_ES],eax
        jmp     vdm_loop                        ; CF as it came (vdm_cfput)
vl_nolol:
        ; No low memory at boot, so there is nothing to point at.  CF
        ; set is not an answer real DOS ever gives to 52h, but a caller
        ; that checks it is stopped, and one that does not is no worse
        ; off than it was before this handler existed.
        or      dword ptr [vdm_ctx+V86C_FLAGS],FL_CF
        jmp     vdm_loop

;---------------------------------------------------------------------
; vdm_lolfresh - the list of lists a guest is shown, brought up to date
;                -> EAX = its segment (GLOL_PTR into it is what 52h
;                hands out).  CF if there is none.  A DPMI client's 52h
;                is shown the same one (dpmi_post21).
;---------------------------------------------------------------------
;---------------------------------------------------------------------
; dd_split - EAX = a flat address below the megabyte -> DX = a segment
;            and AX = an offset for a guest to hold it by.  Inside the
;            DOS data segment the segment is DOSDATA_SEG and the offset
;            the address's place in it, as MS-DOS answers 34h, 5D06h,
;            1Bh, 1Ch and 63h; anywhere else, the paragraph and the
;            remainder.  The high halves of EAX and EDX come back 0.
;---------------------------------------------------------------------
dd_split:
        cmp     eax,DOSDATA
        jb      dds_para
        cmp     eax,DOSDATA + DOSDATA_SIZE
        jae     dds_para
        sub     eax,DOSDATA
        mov     edx,DOSDATA_SEG
        ret
dds_para:
        mov     edx,eax
        shr     edx,4
        and     eax,0Fh
        ret

vdm_lolfresh:
        movzx   eax,word ptr ds:[vdm_lolseg]
        or      eax,eax
        jz      vlf_none
        push    ecx
        push    edx
        push    edi
        mov     edi,eax
        shl     edi,4
        mov     dl,byte ptr ds:[drv_count]
        mov     byte ptr [edi+GLOL_NBLOCK],dl
        ; DL AND NOT EAX.  EAX is the list-of-lists SEGMENT here and is
        ; handed to the guest two lines further down - the third time
        ; this release that a register looked free and already held the
        ; answer.  The symptom was a guest reading its LASTDRIVE out of
        ; whatever segment this number happened to name.
        ; and LASTDRIVE=, for the same reason: CONFIG.SYS is read long
        ; after vdm_lolinit ran.
        ;
        ; ...RAISED TO THE DRIVES, because a DRIVE CAN APPEAR AFTER THE
        ; STATEMENT DID.  cfg_lastdrv already clamps the number up to
        ; the drives that exist when the line is read - but a
        ; DEVICE= block driver further down the file adds a letter
        ; after that, and a CONFIG.SYS with LASTDRIVE= above its
        ; DEVICE= lines is the ordinary way round.  The rule is "never
        ; fewer than there really are", and the only place that can be
        ; true at the moment somebody asks is the moment somebody asks.
        ; ld_count says it.
        ;
        ; ...AND NEVER PAST THE ARRAY (2026-11-01).  The number is what
        ; a walker of the current directories counts to, and an entry
        ; it reads past the end is the file table behind it.  Only a
        ; driver asking while CONFIG.SYS is read could see the two
        ; differ, as vdm_cdsgrow has sized the array by then.
        push    eax
        call    ld_count
        cmp     eax,[vdm_cdsn]
        jbe     vl_lastok
        mov     eax,[vdm_cdsn]
vl_lastok:
        mov     dl,al
        pop     eax
        mov     byte ptr [edi+GLOL_LASTDRV],dl

        ; AND THE FILE COUNT, for the same reason the two above are
        ; refreshed here: FILES= is read out of CONFIG.SYS long after
        ; vdm_lolinit built the block, and the number a guest adds up
        ; walking this chain is the number it decides with.  Windows
        ; wants thirty.
        ; ...IN ECX, BECAUSE EAX IS STILL THE ANSWER.  The comment
        ; twenty lines above says exactly this about DL, and this
        ; code was written under it and used EAX anyway.  The
        ; symptom was a guest reading its list of lists at
        ; 0028:0002 - forty, which is what FILES= says.
        ;
        ; TWO BLOCKS, and the second is only in the chain when the
        ; first cannot hold them all: a block with no entries in it is
        ; not a thing DOS ever made, and a walker is entitled to stop
        ; at one or divide by it.
        call    vdm_gsftn
        mov     edx,ecx
        cmp     edx,GSFT_N1
        jbe     vl_files1
        mov     edx,GSFT_N1
vl_files1:
        mov     word ptr ds:[GSFT_BASE + GSFT_COUNT],dx
        sub     ecx,edx
        mov     word ptr ds:[GSFT2_BASE + GSFT_COUNT],cx
        mov     edx,0FFFFFFFFh
        jz      vl_files2               ; SUB's zero: nothing for block 2
        movzx   edx,word ptr ds:[vdm_lolseg]
        shl     edx,16
        mov     dx,GSFT2_OFF
vl_files2:
        mov     dword ptr ds:[GSFT_BASE + GSFT_NEXT],edx

        ; AND EVERY DRIVE'S CURRENT DIRECTORY, for the same reason as
        ; the three above: it changes, and this is when it is looked at.
        call    vdm_cdsfresh
        ; ...and its drive parameter block, which the list of lists'
        ; first field and each current directory's 45h point at.
        call    vdm_dpbfresh
        pop     edi
        pop     edx
        pop     ecx
        clc
        ret
vlf_none:
        stc
        ret

;---------------------------------------------------------------------
; vdm_gsftn - ECX = the file table entries the chain a guest walks
;             holds in all: FILES=, at most GSFT_ENTRIES.  vdm_lolfresh
;             shares them out between the two blocks, and a failed
;             1216h takes them off BX (d12_sft).  Nothing else changed.
;---------------------------------------------------------------------
vdm_gsftn:
        mov     ecx,dword ptr ds:[files_max]
        cmp     ecx,GSFT_ENTRIES
        jbe     vgn_out
        mov     ecx,GSFT_ENTRIES
vgn_out:
        ret

;---------------------------------------------------------------------
; vdm_cdsgrow - room in the current directory array for every letter
;               the kernel's tables hold (vol_slotn), once LASTDRIVE=
;               has been read.  Everything preserved.
;
; SIXTEEN FIT IN THE DOS DATA SEGMENT AND NO MORE: the array is at
; GCDS_OFF with the second file table block right behind it.  Past
; that the whole array moves into a block of its own below 640K, as
; MS-DOS keeps its own, owned by DOS (8) so that no program's exit
; takes it, and the list of lists points there.  It has to be ONE
; array - a walker steps through it 58h bytes at a time - which is why
; it moves rather than continuing somewhere else.  Where it was, the
; drive parameter blocks of the letters past GDPB_NLOW go
; (vdm_dpbaddr).
;
; CALLED AFTER CONFIG.SYS'S FIRST WALK (cfg_letters), which is where
; LASTDRIVE= is read, after ds_grow has grown the tables to the disks'
; last volume, and before the second walk loads any driver: the
; block is taken while the arena is empty, so it sits at the bottom as
; DOS's own does, and a driver that asks 52h at its INIT is shown the
; array that stays.  Once only; vol_slotn does not grow after this.
;
; NO ROOM - which an empty arena cannot really be - leaves the array
; where it is and the letters at sixteen.
;---------------------------------------------------------------------
vdm_cdsgrow:
        pushad
        mov     ecx,[vol_slotn]
        cmp     ecx,[vdm_cdsn]
        jbe     vcg_out                         ; room already
        cmp     word ptr ds:[vdm_lolseg],0
        je      vcg_out                         ; no list of lists at all
        mov     ebx,ecx
        imul    ebx,GCDS_LEN
        add     ebx,15
        shr     ebx,4                           ; paragraphs
        call    lm_alloc                        ; -> AX
        jc      vcg_none
        mov     dx,8                            ; DOS's own, like dl_seg
        call    lm_setown
        movzx   edx,ax
        mov     edi,edx
        shl     edi,4
        mov     [vdm_cdsbase],edi
        push    ecx
        imul    ecx,GCDS_LEN
        shr     ecx,2
        xor     eax,eax
        rep     stosd                           ; GCDS_LEN is a dword multiple
        pop     ecx
        mov     [vdm_cdsn],ecx
        shl     edx,16                          ; segment:0
        mov     dword ptr ds:[DOSDATA + GLOL_CDS],edx
        mov     edi,GCDS_BASE                   ; and where it was is clean
        mov     ecx,(GCDS_NLOW * GCDS_LEN) / 4  ; for the parameter blocks
        xor     eax,eax
        rep     stosd
vcg_out:
        popad
        ret
vcg_none:
        mov     eax,GCDS_NLOW
        cmp     [lastdrive_n],eax
        jbe     vcg_ldok
        mov     [lastdrive_n],eax
vcg_ldok:
        mov     [drv_ceil],eax
        popad
        ret
IF GCDS_LEN MOD 4
        .ERR    <VDM.INC: vdm_cdsgrow clears the array a dword at a time>
ENDIF

;---------------------------------------------------------------------
; vdm_cdsfresh - the current directory array, rewritten from what the
;                kernel knows now.  Everything preserved.
;
; MS-DOS 4'S ENTRY, 58h BYTES, AND THE FIELDS A PROGRAM READS ARE DOS'S:
; the path at 0 as DOS keeps it - "C:\DOS\BIN", drive and all - the
; flags word at 43h, the drive parameter block at 45h, the directory's
; start cluster at 49h, and at 4Fh the offset of the backslash that
; begins the path, which is 2 because there is no SUBST here to move
; it.  Every letter up to LASTDRIVE gets "X:\", as DOS's SYSINIT gives
; them; the ones with a volume behind them say so with 4000h, physical,
; and the rest say nothing with 0.  No JOIN, no SUBST, no network bit -
; which is what Windows for Workgroups' Setup was asking.
;
; THE DPB POINTER is the drive's slot in GDPB_ (vdm_dpbfresh) when it
; has one, and FFFF:FFFF for a CD-ROM, as MSCDEX's letters have none.
; It said FFFF:FFFF for every drive until 2026-10-09; see GDPB_ in
; PMDOS.INC for what that cost.
;
; Each drive's own directory, not the current drive's only.  The kernel
; keeps every volume's current directory in that volume's state, the
; live one in vol_state and the rest in their slots (FAT.INC,
; vol_swap), so nothing has to be selected - and nothing is, because
; selecting a floppy drive is a disk access.
;
; Refreshed on 52h, which is when a program finds the array.  RMDOS
; starts each drive where this left it (RMINFO.INC, rd_sysinit).
;---------------------------------------------------------------------
; WHERE THE ARRAY IS: in the DOS data segment for sixteen letters, and
; in vdm_cdsgrow's block below 640K when LASTDRIVE= wants more.
;---------------------------------------------------------------------
vdm_cdsfresh:
        pushad
        xor     ebx,ebx                         ; the drive
vcf_one:
        mov     edi,ebx
        imul    edi,GCDS_LEN
        add     edi,[vdm_cdsbase]
        push    edi
        xor     eax,eax
        mov     ecx,GCDS_LEN / 4
        rep     stosd
        pop     edi
        mov     al,'A'
        add     al,bl
        mov     [edi],al
        mov     word ptr [edi+1],'\:'           ; ":\" as it lies in memory
        mov     dword ptr [edi+GCDS_DPB],0FFFFFFFFh
        mov     word ptr [edi+GCDS_BACK],2

        movzx   eax,byte ptr ds:[drv_count]
        cmp     ebx,eax
        jae     vcf_next
        mov     eax,ebx
        imul    eax,DRV_LEN
        test    byte ptr [drv_tbl + eax + DRV_FLAGS],DRVF_PRESENT
        jz      vcf_next
        mov     word ptr [edi+GCDS_FLAGS],GCDSF_PHYS
        mov     eax,ebx
        imul    eax,DRV_LEN
        test    byte ptr [drv_tbl + eax + DRV_FLAGS],DRVF_CDROM
        jz      vcf_notcd
        mov     word ptr [edi+GCDS_FLAGS],GCDSF_CDROM
vcf_notcd:
        call    vdm_dpbstate                    ; a drive parameter block?
        jc      vcf_nodpb
        push    edi
        call    vdm_dpbaddr                     ; -> EAX, where it is
        pop     edi
        mov     [edi+GCDS_DPB],eax
vcf_nodpb:

        ; this drive's state: the live one, or its slot
        mov     esi,OFFSET vol_state
        cmp     bl,byte ptr ds:[cur_vol]
        je      vcf_state
        mov     eax,ebx
        call    vol_slot
        mov     esi,eax
vcf_state:
        mov     eax,[esi + (cwd_clus - vol_state)]
        mov     [edi+GCDS_CLUS],eax
        mov     ecx,[esi + (cwd_cnt - vol_state)]
        cmp     ecx,MAX_DEPTH
        ja      vcf_next                        ; a slot never filled in
        add     esi,cwd_names - vol_state
        push    edi
        add     edi,3                           ; after "X:\"
        call    names_string
        pop     edi
vcf_next:
        inc     ebx
        cmp     ebx,[vdm_cdsn]
        jb      vcf_one
        popad
        ret

;---------------------------------------------------------------------
; vdm_dpbfresh - the drive parameter blocks, written from what each
;                volume's state says now, and chained in drive order
;                from the list of lists' first field.  Everything
;                preserved.
;
; See GDPB_ in PMDOS.INC.  The same states vdm_cdsfresh reads, and
; nothing is selected, so nothing is read off a disk: a drive nobody
; has read yet gets a block that says so (vdm_dpbone).  Every letter
; keeps its own slot and only the ones with a block are linked; no
; drive with one leaves the list of lists' FFFF:FFFF as it was.
;---------------------------------------------------------------------
vdm_dpbfresh:
        pushad
        mov     ecx,DOSDATA + GLOL_DPB          ; where the next link goes
        xor     ebx,ebx                         ; the drive
vdf_one:
        call    vdm_dpbstate                    ; -> ESI
        jc      vdf_next
        call    vdm_dpbaddr                     ; -> EAX and EDI
        call    vdm_dpbone
        mov     [ecx],eax
        lea     ecx,[edi+EDPB_NEXT]
vdf_next:
        inc     ebx
        cmp     ebx,[vdm_cdsn]
        jb      vdf_one
        mov     dword ptr [ecx],0FFFFFFFFh      ; and there the chain ends
        popad
        ret

;---------------------------------------------------------------------
; vdm_dpbaddr - EBX = a drive vdm_dpbstate gave a block -> EAX = where
;               its drive parameter block is, as a segment and an
;               offset, and EDI = the same place flat.
;
; The first GDPB_NLOW are at GDPB_OFF.  A letter past them has a block
; only once the current directories have moved out of the DOS data
; segment (vdm_cdsgrow), and has it where they were: the space is
; there, and vdm_dpbstate refuses one until it is.
;---------------------------------------------------------------------
vdm_dpbaddr:
        mov     eax,ebx
        cmp     eax,GDPB_NLOW
        jae     vda_past
        imul    eax,GDPB_LEN
        add     eax,GDPB_OFF
        jmp     short vda_out
vda_past:
        sub     eax,GDPB_NLOW
        imul    eax,GDPB_LEN
        add     eax,GCDS_OFF
vda_out:
        lea     edi,[eax+DOSDATA]
        add     eax,DOSDATA_SEG SHL 16
        ret

;---------------------------------------------------------------------
; vdm_dpbstate - EBX = a drive -> ESI = its volume state, the live one
;                or its slot.  CF if the letter gets no drive parameter
;                block: no volume behind it, or a CD-ROM or a mounted
;                ISO image, which have none under MSCDEX either.  EAX
;                is destroyed.
;---------------------------------------------------------------------
vdm_dpbstate:
        cmp     ebx,[vdm_cdsn]                  ; a letter the array has
        jae     vds_none                        ; (vdm_dpbaddr)
        movzx   eax,byte ptr ds:[drv_count]
        cmp     ebx,eax
        jae     vds_none
        mov     eax,ebx
        imul    eax,DRV_LEN
        test    byte ptr [drv_tbl + eax + DRV_FLAGS],DRVF_PRESENT
        jz      vds_none
        test    byte ptr [drv_tbl + eax + DRV_FLAGS],DRVF_CDROM
        jnz     vds_none
        mov     esi,OFFSET vol_state
        cmp     bl,byte ptr ds:[cur_vol]
        je      vds_state
        mov     eax,ebx
        call    vol_slot
        mov     esi,eax
vds_state:
        cmp     byte ptr [esi + (fat_ok - vol_state)],0
        je      vds_ok                          ; not read yet
        cmp     byte ptr [esi + (vol_fs - vol_state)],FS_FAT
        jne     vds_none
vds_ok:
        clc
        ret
vds_none:
        stc
        ret

;---------------------------------------------------------------------
; vdm_dpbone - EBX = a drive, ESI = its volume state, EDI = its slot:
;              MS-DOS 4's drive parameter block for it, every number
;              in the volume's own LOGICAL sectors as 7302h's are.
;              Registers preserved; the next pointer is the caller's.
;
; A volume that has not been mounted is a drive nobody has read yet,
; and its block says that and no more: 512-byte sectors, and FFh in
; the access byte, which is how DOS marks a block it must build again
; before it believes it.  32h mounts the volume first, so it never
; hands one of these out.
;
; Sixteen-bit fields saturate at FFFFh, as 1Bh's cluster count does.
; FAT32's sectors per FAT is ZERO here, as in 7302h's block, which is
; how a reader of this layout tells that the rest is in 7302h's.  The
; free count is FFFFh, "not known", which DOS's own block says until
; something has counted - counting is a walk of the whole FAT, and
; this is written on every 52h.  The driver is FFFF:FFFF: the volumes
; are served by the kernel, and no header in the chain is theirs.
;---------------------------------------------------------------------
vdm_dpbone:
        push    eax
        push    ecx
        push    edi
        xor     eax,eax
        mov     ecx,GDPB_LEN
        rep     stosb
        pop     edi
        mov     [edi+EDPB_DRIVE],bl
        mov     [edi+EDPB_UNIT],bl
        mov     word ptr [edi+EDPB_BPS],512
        mov     dword ptr [edi+EDPB_DRIVER],0FFFFFFFFh
        mov     byte ptr [edi+EDPB_ACCESS],0FFh
        mov     word ptr [edi+EDPB_FREE16],0FFFFh
        cmp     byte ptr [esi + (fat_ok - vol_state)],0
        je      vdo_out
        mov     byte ptr [edi+EDPB_ACCESS],0

        ; CL is the volume's sector size as a shift from 512 all the way
        ; down: everything in the state counts in 512-byte units
        movzx   ecx,byte ptr [esi + (fat_lshift - vol_state)]
        mov     eax,512
        shl     eax,cl
        mov     [edi+EDPB_BPS],ax
        mov     eax,[esi + (fat_spc - vol_state)]
        shr     eax,cl
        dec     eax
        mov     [edi+EDPB_SPCM1],al
        mov     ch,0                    ; and as a shift: a cluster is a
vdo_shift:                              ; power of two sectors, so the bits
        or      al,al                   ; of one less are the shift
        jz      vdo_shifted
        shr     al,1
        inc     ch
        jmp     short vdo_shift
vdo_shifted:
        mov     [edi+EDPB_SHIFT],ch

        mov     eax,[esi + (fat_rsvd - vol_state)]
        shr     eax,cl
        mov     [edi+EDPB_RSVD],ax
        mov     eax,[esi + (fat_nfats - vol_state)]
        mov     [edi+EDPB_NFATS],al
        mov     eax,[esi + (fat_rootent - vol_state)]
        mov     [edi+EDPB_ROOTENT],ax
        mov     eax,[esi + (fat_datalba - vol_state)]
        sub     eax,[esi + (fat_partlba - vol_state)]
        shr     eax,cl
        call    vdo_sat
        mov     [edi+EDPB_DATA16],ax
        mov     eax,[esi + (fat_totclus - vol_state)]
        inc     eax                     ; the HIGHEST number, and they
        call    vdo_sat                 ; start at two
        mov     [edi+EDPB_MAXCL16],ax
        cmp     byte ptr [esi + (fat_type - vol_state)],32
        je      vdo_fat32
        mov     eax,[esi + (fat_spf - vol_state)]
        shr     eax,cl
        mov     [edi+EDPB_SPF16],ax
        mov     eax,[esi + (fat_rootlba - vol_state)]
        sub     eax,[esi + (fat_partlba - vol_state)]
        shr     eax,cl
        mov     [edi+EDPB_ROOT16],ax
vdo_fat32:
        mov     al,[esi + (fat_media - vol_state)]
        mov     [edi+EDPB_MEDIA],al
        mov     eax,[esi + (fat_hint - vol_state)]
        call    vdo_sat
        mov     [edi+EDPB_HINT16],ax
vdo_out:
        pop     ecx
        pop     eax
        ret

vdo_sat:
        cmp     eax,0FFFFh
        jbe     vdo_satok
        mov     eax,0FFFFh
vdo_satok:
        ret

;---------------------------------------------------------------------
; vdm_jftfree - CF and AX = ERR_NOHANDLES if the running program's
;               handle table (jft_where) has no free entry; clear if it
;               has one, or if there is no table.  The rest kept.
;
; 4Bh NEEDS ONE, as MS-DOS's EXEC opens the program's file with a
; handle of the caller's before it does anything else.  MS-DOS 6.22
; answers 4B00h, 4B01h and 4B03h with 4 when every entry is in use, a
; table 67h made 30 long included, and one free entry anywhere in the
; table is enough (measured, KC61.TXT round 3).  PM-DOS's loader opens
; the file with none of the caller's handles and ran the child until
; 2026-12-23 (AFTER-REVIEW item 65 LQ5).
;---------------------------------------------------------------------
vdm_jftfree:
        push    eax
        push    ecx
        push    esi
        call    jft_where               ; -> ESI, ECX
        jc      vjf_ok                  ; no table: none needed
        call    jft_free                ; -> EAX; CF if it is full
        jc      vjf_full
vjf_ok:
        pop     esi
        pop     ecx
        pop     eax
        clc
        ret
vjf_full:
        pop     esi
        pop     ecx
        pop     eax
        mov     ax,ERR_NOHANDLES
        stc
        ret

;=====================================================================
; 4Bh - EXEC.  A guest starting another program.
;
; DS:DX names the file and ES:BX points at the parameter block, whose
; four fields are an environment segment, a command tail and two FCBs.
; The child is loaded into the SAME conventional memory as its parent,
; because that is the only memory a real-mode program has, and it runs
; on the same exit loop one level deeper.
;
; WHY A CHILD USUALLY FAILS TO LOAD WITHOUT 4Ah FIRST, and why that is
; correct rather than a bug to work around: a .COM is handed every free
; paragraph in the machine, so a .COM that has not shrunk itself with
; 4Ah has nothing left to give a child.  Real DOS behaves identically
; and every program that EXECs knows to shrink first.  Nothing here
; special-cases it; the memory manager simply says no.
;
; AL selects: 00h load and execute, 01h load and hand back the entry
; point, 03h load an overlay at a segment the caller names.  All three
; are here now; 01h and 03h are vc_load1 and vc_overlay below, and the
; three of them share the path-copying above and nothing else, because
; the three of them ARE three different jobs.
;
; ALL THREE NEED A FREE ENTRY IN THE CALLER'S HANDLE TABLE, asked first
; (vdm_jftfree), before the file is opened or anything allocated.
;=====================================================================
vdm_child:
        movzx   eax,byte ptr [vdm_ctx+V86C_EAX]
        cmp     eax,3
        ja      vc_badfn
        cmp     eax,2
        je      vc_badfn
        call    vdm_jftfree             ; a free handle entry first, for
        jc      vdm_failax              ; the program's file: 4
        cmp     byte ptr [vdm_ctx+V86C_EAX],3
        je      vc_overlay
        cmp     byte ptr [vdm_ctx+V86C_EAX],1
        je      vc_load1

        ; EVERYTHING WRITTEN SO FAR GOES OUT BEFORE A PROGRAM STARTS -
        ; see fn4B, which says why.  Load-only and overlays run nothing
        ; and are left alone.
        call    dos_commit

        cmp     dword ptr ds:[vdm_depth],VDM_MAXNEST
        jae     vc_deep
        call    vc_args

        ; A 32-BIT PROGRAM, asked for by a 16-bit one - see vdm_d32.
        ; Asked of the file, as 4Bh always asks it: the extension says
        ; nothing, and a D32 command has an MS-DOS program in front of
        ; its image that would otherwise load here and print that it
        ; needs 32-bit DOS.
        mov     edx,OFFSET vdm_cpath
        call    exec_kind
        ; A FILE THAT WILL NOT OPEN IS REFUSED WITH THE OPEN'S OWN ANSWER,
        ; as MS-DOS's EXEC refuses it, and once: a directory on the way
        ; that is not there 3, a directory or the root 5, no such file 2
        ; (OPENCR2 and F24B, NOTES 2026-12-01).  It went on to vdm_load,
        ; which opened it again and said 2 - and on an empty diskette
        ; drive asked INT 24h four times where MS-DOS asks once.
        cmp     eax,EK_NOFILE
        jne     vc_found
        mov     ax,word ptr ds:[exec_operr]     ; (INT21.INC, exec_kind)
        jmp     vdm_failex
vc_found:
        cmp     eax,EK_D32
        je      vdm_d32

;--- from here the parent is on the stack and the child is live -------
        call    vdm_push
        jc      vc_deep
        mov     ax,word ptr ds:[vdm_curpsp]     ; the child's parent is
        mov     word ptr ds:[vdm_parpsp],ax     ; whoever called 4Bh

        mov     eax,dword ptr ds:[vdm_ctail]
        mov     dword ptr ds:[vdm_tailp],eax
        mov     eax,dword ptr ds:[vdm_cenv]
        mov     dword ptr ds:[vdm_envp],eax
        mov     edx,OFFSET vdm_cpath
        call    vdm_load
        jc      vc_failed

        ; The caller's own FCBs, over the two the tail was parsed into.
        ; A null pointer means it had none to give and the parsed pair
        ; stand, which is what a program that passes 0000:0000 wants.
        movzx   edi,word ptr ds:[vdm_pspseg]
        shl     edi,4
        mov     esi,dword ptr ds:[vdm_cfcb1]
        lea     edx,[edi+RSP_FCB1]
        call    vdm_cpfcb
        mov     esi,dword ptr ds:[vdm_cfcb2]
        lea     edx,[edi+RSP_FCB2]
        call    vdm_cpfcb

        call    vdm_newid
        jmp     vdm_loop

vc_failed:
        ; The load undid its own allocations; this puts the parent back
        ; where it was and hands it the failure through 4Bh.
        call    vdm_pop
        movzx   eax,word ptr ds:[vdm_err]
        jmp     vdm_failax
vc_badfn:
        mov     ax,ERR_FUNC
        jmp     vdm_failax
vc_deep:
        mov     ax,ERR_NOMEM
        jmp     vdm_failax

;=====================================================================
; vdm_d32 - a DOS program has asked 4Bh for a 32-bit one.
;
; THE NATIVE BRIDGE.  Until now this could not happen: the D32 image's
; MZ stub loaded as a DOS program and said it needed 32-bit DOS, so
; COMMAND.COM could not run MORE, SORT, ATTRIB or CMD.EXE - every
; external PM-DOS has - and neither could any program that shells out.
;
; THE 32-BIT EXEC IS THE ORDINARY ONE, fn4B, and nothing in it had to
; change.  What it needs is a caller: a native program's INT 21h frame,
; which it records as the frame to come back to and which the child's
; 4Ch unwinds to and leaves through i21_return.  So the frame is built
; here, as int21_entry would build it for kernel code - SEL_CODE32 in
; the CS slot, which also tells fn4B the pointers are flat - with its
; return address at vdm_d32back.  The child's IRET home lands there,
; on this same stack, level with the box's loop again.
;
; WHILE THE CHILD RUNS, THE BOX IS NOT RUNNING, and vdm_busy says so:
; every "is a guest in the middle of this" question in the kernel - 4Ch
; ending the guest, a critical error going to the guest's INT 24h, ^C
; going to its INT 23h, a fault ending the box - is about the program
; that is running, and that is the 32-bit one.  If IT starts a DOS
; program, vdm_exec runs that one on top of this box (see there).
;
; ITS STANDARD HANDLES ARE THE DOS PROGRAM'S, SHARED AS THEY ARE THERE.
; A 32-bit program's handle is a slot, and it reads 0 and writes 1; a
; DOS program's 0 and 1 are entries in its own table, and COMMAND.COM's
; "MORE < FILE" put a file in its entry 0.  So for the run the 32-bit
; program's 0-2 ARE the slots the DOS program's 0-2 name: d32_map says
; which, and sft_getbx reads it (INT21.INC).  One open file is one
; position and one size however many of the three name it - a DOS
; program that has made standard error its standard output (46h, BX=1
; CX=2) gets what the 32-bit program writes through 1 and 2 in the
; order it was written.  Each of the three holds a reference in
; jft_ref, as a table entry does, and lets it go at the end; what the
; DOS program's entries say then is what the 32-bit program left.  See
; d32_swapin, d32_swapout and, for a 46h onto one of them, d32_dup2.
;
; THEY WERE COPIES UNTIL 2026-12-19: each slot the DOS program's 0-2
; named was copied into slot 0-2 for the run and back afterwards.  Two
; of the three on one slot became two copies with a position each, so
; what went through 1 and 2 landed on top of each other, and the copy
; of 2, put back last, gave the file the position and size of what 2
; alone had written.  A 46h the 32-bit program left on one of them was
; copied over the DOS program's own slot.
;=====================================================================
; THE RECORD, on this stack so that bridges nest: what the bridge
; outside this one had - or none - for d32_swapout to put back.
D32S_MAP        EQU     0               ; dd - d32_map and d32_live
D32S_ORG        EQU     4               ; dd - d32_org
D32S_OWN        EQU     8               ; dd - d32_own
D32S_STD        EQU     12              ; dd - std_islot and std_oslot
D32S_LEN        EQU     16

vdm_d32:
        sub     esp,D32S_LEN            ; the swap's own record, on this
        mov     ebx,esp                 ; stack, so bridges can nest
        call    d32_swapin
        jc      vd32_full
        mov     dword ptr ds:[vdm_busy],0
        mov     byte ptr ds:[GV_BOX1B],GVB_NONE ; the Break key is the child's

        mov     eax,dword ptr ds:[vdm_cenv]     ; fn4B's parameter block:
        cmp     eax,VDM_NOENV                   ; (2Ch 0: fn4B's none, a
        jne     vd32_env                        ; block with the path alone)
        xor     eax,eax
vd32_env:
        mov     dword ptr ds:[d32_pblk],eax     ; the environment and the
        mov     eax,dword ptr ds:[vdm_ctail]    ; tail, flat - it copies
        mov     dword ptr ds:[d32_pblk+4],eax   ; both before anything else

        push    EFL_IF OR 2             ; F_FLAGS
        push    SEL_CODE32              ; F_CS - the kernel's: flat pointers
        push    OFFSET vdm_d32back      ; F_EIP
        push    SEL_DATA32              ; F_DS
        push    SEL_DATA32              ; F_ES
        push    0                       ; the saved EBP
        push    4B00h                   ; F_EAX
        push    0                       ; F_ECX
        push    OFFSET vdm_cpath        ; F_EDX
        push    OFFSET d32_pblk         ; F_EBX
        push    0                       ; F_ESP
        push    0                       ; F_EBP
        push    0                       ; F_ESI
        push    0                       ; F_EDI
        mov     ebp,esp
        inc     byte ptr ds:[DOS_INDOS] ; as int21_entry does; i21_return
        call    fn4B                    ; takes it off.  A 4Bh that fails
        jmp     i21_return              ; returns here; one that works
                                        ; comes back through the child's 4Ch

;---------------------------------------------------------------------
; vdm_d32back - the 32-bit program's 4Bh is over.  ESP is the swap
;               record again; the flags and AX are the 4Bh's answer.
;---------------------------------------------------------------------
vdm_d32back:
        pushfd
        push    eax
        lea     ebx,[esp+8]
        call    d32_swapout
        mov     dword ptr ds:[vdm_busy],1
        mov     byte ptr ds:[GV_BOX1B],GVB_BOX
        pop     eax
        popfd
        jc      vd32_fail
        movzx   eax,byte ptr [exit_code]        ; 4Dh answers with it
        mov     dword ptr ds:[vdm_exit],eax
        movzx   eax,byte ptr [exit_type]        ; and with how: 2 after an
        mov     dword ptr ds:[vdm_extype],eax   ; Abort (fn4C), as 6.22
                                                ; (AFTER-REVIEW 61 SQ23)
        mov     word ptr [vdm_ctx+V86C_EAX],0
        and     dword ptr [vdm_ctx+V86C_FLAGS],NOT FL_CF
        add     esp,D32S_LEN
        jmp     vdm_loop
vd32_full:                              ; no room in a count (d32_swapin):
        mov     ax,ERR_NOHANDLES        ; 4, nothing started
        call    err_note
vd32_fail:
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        or      dword ptr [vdm_ctx+V86C_FLAGS],FL_CF
        add     esp,D32S_LEN
        jmp     vdm_loop

;---------------------------------------------------------------------
; d32_swapin - EBX -> a swap record.  The 32-bit program's 0-2 become
;              the slots the DOS program's 0-2 name.
; d32_swapout - the same record: the three references let go, and what
;              the bridge outside this one had put back, or none.
;
; A handle the DOS program has closed (FFh), or one naming a slot that
; is not open, stays as it was: slot 0-2 itself, or what an outer
; bridge made it.  All three hold a reference either way, so that
; d32_swapout lets go of exactly what is there at the end.  A slot
; below 3 is never closed by jft_release, and the DOS program holds
; its own reference to every other, so nothing closes here that the
; 32-bit program did not make (d32_dup2).
;
; CF IF A COUNT HAS NO ROOM for its three references (jft_room, as for
; 45h, 46h, 4Bh and 55h): d32_map, d32_org and d32_own are put back as
; the record has them, and nothing else has changed.  vdm_d32 answers
; the 4Bh with 4.  The counts are bytes, and one already near 255 went
; round past it here, so that the first close shut the file under the
; other holders (AFTER-REVIEW item 65 LN16).
;---------------------------------------------------------------------
d32_swapin:
        pushad
        mov     eax,dword ptr [d32_map]         ; the outer bridge's, or
        mov     [ebx+D32S_MAP],eax              ; 0-2 and none live
        mov     eax,dword ptr [d32_org]
        mov     [ebx+D32S_ORG],eax
        mov     eax,[d32_own]
        mov     [ebx+D32S_OWN],eax
        movzx   eax,word ptr [std_islot]
        mov     [ebx+D32S_STD],eax
        mov     eax,[cur_own]                   ; the DOS program's: what
        mov     [d32_own],eax                   ; d32_dup2 copies is its
        mov     dword ptr [d32_org],0FFFFFFFFh
        call    jft_where                       ; -> ESI, ECX: its table
        jc      d32i_refs
        xor     edx,edx
d32i_one:
        cmp     edx,ecx
        jae     d32i_refs
        movzx   eax,byte ptr [esi+edx]
        cmp     eax,MAX_HANDLES
        jae     d32i_next                       ; closed: as it was
        imul    edi,eax,SFT_LEN
        test    dword ptr [sft_tbl+edi+SFT_FLAGS],SFTF_INUSE
        jz      d32i_next
        mov     byte ptr [d32_org+edx],al
        mov     byte ptr [d32_map+edx],al
d32i_next:
        inc     edx
        cmp     edx,3
        jb      d32i_one
d32i_refs:
        mov     eax,OFFSET d32_map              ; the three, each held once
        mov     ecx,3                           ; more: room for that?
        mov     dl,JFR_DUP
        call    jft_room
        jc      d32i_full
        xor     edx,edx
d32i_ref:
        movzx   eax,byte ptr [d32_map+edx]
        inc     byte ptr [jft_ref+eax]
        inc     edx
        cmp     edx,3
        jb      d32i_ref
        mov     byte ptr [d32_live],1
        mov     ax,word ptr [d32_map]           ; AL, AH: 0 and 1, for the
        call    std_set                         ; character functions
        popad
        clc
        ret
d32i_full:
        mov     eax,[ebx+D32S_MAP]              ; as it was
        mov     dword ptr [d32_map],eax
        mov     eax,[ebx+D32S_ORG]
        mov     dword ptr [d32_org],eax
        mov     eax,[ebx+D32S_OWN]
        mov     [d32_own],eax
        popad
        stc
        ret

d32_swapout:
        pushad
        mov     edi,ebx
        xor     edx,edx
d32o_one:
        movzx   ebx,byte ptr [d32_map+edx]
        call    jft_release                     ; CF (a copy's close refused)
        inc     edx                             ; is nobody's to act on now
        cmp     edx,3
        jb      d32o_one
        mov     eax,[edi+D32S_MAP]
        mov     dword ptr [d32_map],eax
        mov     eax,[edi+D32S_ORG]
        mov     dword ptr [d32_org],eax
        mov     eax,[edi+D32S_OWN]
        mov     [d32_own],eax
        mov     eax,[edi+D32S_STD]
        call    std_set
        popad
        ret

;---------------------------------------------------------------------
; d32_dup2 - 46h from a 32-bit program a DOS program started, onto one
;            of its 0-2 (fn46).  ESI -> the source's entry, EBX = its
;            slot, ECX = the handle.  Ends the call.
;
; THE DOS PROGRAM'S OPEN IS NOT CLOSED.  Handle CX lets go of its
; reference, as a DOS program's 46h does (JFT.INC, jp_dup2), and then
; names what BX names:
;
;   THE SAME SLOT, with a reference of its own, when that is an open
;   the three handles name or named at the start - BX's slot itself,
;   or a copy of one, which keeps its claim id (d32_same).  CMD.EXE's
;   "> FILE" parks 1 with 45h and puts it back with 46h, and 1 is the
;   DOS program's open again afterwards, its position shared with 2.
;
;   OTHERWISE A COPY in a slot of its own, as 46h copies for a 32-bit
;   program, the DOS program's (d32_own) so that the 32-bit program's
;   end does not take it; the last reference closes it, at the next
;   46h onto the handle or in d32_swapout.  With no slot free for it
;   the call fails, 4, and nothing has changed.
;
; THE SAME SLOT'S COUNT IS ASKED FOR ROOM FIRST (jft_room), as a DOS
; program's 46h asks: 4 and nothing changed if it is at 255, which it
; went round past until 2026-12-23 (AFTER-REVIEW item 65 LN16).  A new
; copy's count is 0 (sft_new).
;---------------------------------------------------------------------
d32_dup2:
        call    d32_same                        ; -> EAX, CF
        jc      d2_copy
        push    ecx                             ; the handle
        push    eax                             ; [ESP]: the one entry
        mov     eax,esp                         ; held once more
        mov     ecx,1
        mov     dl,JFR_DUP
        call    jft_room
        pop     eax
        pop     ecx
        jc      d2_full
        jmp     short d2_ref
d2_copy:
        mov     edx,esi                         ; the source
        call    sft_new                         ; -> AX, ESI: a free entry
        jc      d2_full
        movzx   eax,ax
        mov     edi,esi
        mov     esi,edx
        call    sft_dupent                      ; -> ESI: the copy
        mov     edx,[d32_own]
        mov     [esi+SFT_OWNER],edx
d2_ref:
        inc     byte ptr [jft_ref+eax]
        movzx   ebx,byte ptr [d32_map+ecx]
        mov     byte ptr [d32_map+ecx],al
        call    jft_release                     ; what CX named: closed if
        mov     ax,word ptr [d32_map]           ; that was the last of it
        call    std_set
        jmp     i21_ok
d2_full:
        jmp     i21_enohandles

;---------------------------------------------------------------------
; d32_same - EBX = a slot, ESI -> its entry, ECX = the handle (0-2) it
;            is going onto.  EAX = the bridge's own slot that is the
;            same open, CF if none - the first of:
;              BX's slot, if the three handles name it now (d32_map) or
;              named it at the start (d32_org);
;              what handle CX named at the start, if BX's slot is a
;              copy of it - which is what CMD.EXE puts back after
;              "> FILE";
;              another slot the three name or named, if BX's slot is a
;              copy of it.
;            The rest kept.
;
; A 45h or 46h copy keeps the claim id (SFT_STAMP), and the file's place
; is compared with it: the id is sixteen bits and comes round again
; after 65,535 opens (sft_new), and a different open of a different
; file must never pass for the DOS program's.  Slots 0-2 as sft_init
; made them have no id, 0, and three consoles do not stand in for one
; another: one of those is the same open only as the handle's own.
;---------------------------------------------------------------------
d32_same:
        push    edi
        push    edx
        xor     edx,edx                         ; BX's slot itself
        mov     edi,OFFSET d32_map
        call    d32s_three
        jnc     d32s_out
        mov     edi,OFFSET d32_org
        call    d32s_three
        jnc     d32s_out
        movzx   eax,byte ptr [d32_org+ecx]      ; what CX named
        call    d32s_open
        jnc     d32s_out
        cmp     dword ptr [esi+SFT_STAMP],0
        stc
        je      d32s_out                        ; no claim id to go by
        inc     edx                             ; a copy of another
        mov     edi,OFFSET d32_map
        call    d32s_three
        jnc     d32s_out
        mov     edi,OFFSET d32_org
        call    d32s_three
d32s_out:
        pop     edx
        pop     edi
        ret

; d32s_three - EDI -> three slot bytes, FFh for none.  EDX = 0: EBX's
;              slot among them; otherwise one ESI's entry is a copy of
;              (d32s_open).  EAX = it, CF if none.  The rest kept.
d32s_three:
        push    ecx
        xor     ecx,ecx
d32s_one:
        movzx   eax,byte ptr [edi+ecx]
        or      edx,edx
        jnz     d32s_byid
        cmp     eax,ebx
        je      d32s_found
        jmp     short d32s_next
d32s_byid:
        call    d32s_open
        jnc     d32s_found
d32s_next:
        inc     ecx
        cmp     ecx,3
        jb      d32s_one
        pop     ecx
        stc
        ret
d32s_found:
        pop     ecx
        clc
        ret

; d32s_open - EAX = a slot, FFh for none; ESI -> an entry.  CF clear if
;             the slot is open with the entry's claim id on the same
;             file.  Everything kept.
d32s_open:
        cmp     eax,MAX_HANDLES
        jae     d32so_no
        push    eax
        push    edx
        imul    edx,eax,SFT_LEN
        add     edx,OFFSET sft_tbl
        test    dword ptr [edx+SFT_FLAGS],SFTF_INUSE
        jz      d32so_differ
        mov     eax,[esi+SFT_STAMP]
        cmp     eax,[edx+SFT_STAMP]
        jne     d32so_differ
        mov     eax,[esi+SFT_DRIVE]
        cmp     eax,[edx+SFT_DRIVE]
        jne     d32so_differ
        mov     eax,[esi+SFT_DIRSTART]
        cmp     eax,[edx+SFT_DIRSTART]
        jne     d32so_differ
        mov     eax,[esi+SFT_DIRENT]
        cmp     eax,[edx+SFT_DIRENT]
        jne     d32so_differ
        mov     eax,[esi+SFT_DEVID]
        cmp     eax,[edx+SFT_DEVID]
        jne     d32so_differ
        pop     edx
        pop     eax
        clc
        ret
d32so_differ:
        pop     edx
        pop     eax
d32so_no:
        stc
        ret

d32_pblk    dd  0, 0

;---------------------------------------------------------------------
; vc_args - everything AL=0 and AL=1 take out of the guest before the
;           load starts: the path, the command tail, the two FCBs and
;           the environment, all of them flattened and copied into the
;           kernel.
;
; COPIED, AND THAT IS THE POINT.  Every one of these is a pointer into
; the guest's own memory, and the loader is about to allocate in that
; memory and read a file into it.  A tail still being read out of the
; place the child has just been loaded over is the kind of bug that
; shows up as one program's arguments appearing inside another.
;---------------------------------------------------------------------
vc_args:
        pushad
        mov     esi,dword ptr [vdm_ctx+V86C_DS]
        shl     esi,4
        movzx   eax,word ptr [vdm_ctx+V86C_EDX]
        add     esi,eax
        mov     edi,OFFSET vdm_cpath
        mov     ecx,EXEC_PATH_MAX - 1
        call    exec_cpz

        ; The parameter block
        mov     ebx,dword ptr [vdm_ctx+V86C_ES]
        shl     ebx,4
        movzx   eax,word ptr [vdm_ctx+V86C_EBX]
        add     ebx,eax

        mov     esi,[ebx+EP_TAIL]               ; the tail, seg:off -> flat
        call    vdm_farflat
        mov     dword ptr ds:[vdm_ctail],eax
        mov     esi,[ebx+EP_FCB1]
        call    vdm_farflat
        mov     dword ptr ds:[vdm_cfcb1],eax
        mov     esi,[ebx+EP_FCB2]
        call    vdm_farflat
        mov     dword ptr ds:[vdm_cfcb2],eax

        ; The environment.  Zero means inherit, and what gets inherited
        ; is the STRINGS - vdm_env copies them and appends the child's
        ; own path, so the child gets its own block and its own name in
        ; it, exactly as DOS 3 did.
        ;
        ; INHERITED FROM THE BLOCK THE CALLER'S PSP NAMES AT 2Ch, and
        ; none at all when that is 0: DOS4SRC dos\exec.asm takes
        ; CurrentPDB's PDB_environ, and a 0 there leaves the child's 2Ch
        ; 0.  Measured at 6.22's prompt (KC61.TXT K10, ENVK.COM): a 2Ch
        ; moved to another block, one of one paragraph and one of 32K
        ; less one are each what the child gets; a freed one with 2Ch 0
        ; gives the child 2Ch 0.  Until 2026-12-23 it was the block this
        ; bridge had made for the caller (vdm_envseg), so a TSR that
        ; moved 2Ch before starting a program gave it the old strings,
        ; and one that had freed its environment gave it a copy of
        ; memory it had handed back.  The current PSP, 50h's, as DOS's.
        ;
        ; A DPMI CLIENT'S 2Ch IS THE HOST'S SELECTOR for that block
        ; (dpmi_switch), and a client that starts a program through a
        ; real-mode INT 21h (INT 31h 0300h) with environment 0 means the
        ; block, not segment 0057h: the segment behind the selector,
        ; dpmi_envseg, while the PSP is dpmi_envpsp and still holds it.
        ; Measured, DPX.COM (KC61.TXT K10): the child got the parent's
        ; strings before this change, and 00 00 from 0057:0000 without
        ; this test.
        movzx   eax,word ptr [ebx+EP_ENV]
        or      eax,eax
        jnz     vca_given
        movzx   ecx,word ptr ds:[vdm_curpsp]
        shl     ecx,4
        movzx   eax,word ptr [ecx+RSP_ENV]
        jecxz   vca_seg                         ; (no client has PSP 0)
        cmp     ecx,dword ptr ds:[dpmi_envpsp]
        jne     vca_seg
        cmp     eax,(DPMI_IDX_ENV SHL 3) + DPMI_SELBITS
        jne     vca_seg
        mov     eax,dword ptr ds:[dpmi_envseg]
vca_seg:
        or      eax,eax
        jnz     vca_given
        mov     eax,VDM_NOENV                   ; none (vdm_env)
        jmp     short vca_flat
vca_given:
        shl     eax,4
vca_flat:
        mov     dword ptr ds:[vdm_cenv],eax
        popad
        ret

;=====================================================================
; 4Bh AL=1 - LOAD BUT DO NOT EXECUTE.
;
; The program is loaded exactly as AL=0 loads one - its own block, its
; own PSP, its own environment, its own copy of the command tail - and
; then nothing happens.  The parameter block comes back with the entry
; point (CS:IP) and the initial stack (SS:SP) written into its last
; two fields, and the CALLER decides what to do next.  What a caller
; does next is single-step it, which is what this function is for and
; very nearly all it has ever been used for.
;
; THE CALLER'S CONTEXT IS WHAT HAS TO BE PROTECTED, and it is the only
; hard part.  vdm_load writes the loaded program's registers straight
; into vdm_ctx, which for AL=0 is exactly right - the box is about to
; become that program - and for AL=1 is the caller's live context
; being overwritten by a program that is not going to run.  So the
; whole frame is parked first and put back afterwards, in the shape
; vdm_push and vdm_pop already agreed on, and the entry point is read
; out of vdm_ctx in between.
;
; THE CHILD IS THE CURRENT PSP when the call comes back, its DTA is at
; its own 80h, AX is its entry IP, and its own AX - the two FCB codes -
; is pushed on its stack, with SS:SP in the block the word under it, as
; MS-DOS 6.22 answers (DOS4SRC dos\exec.asm, exec_set_return; measured,
; KC61.TXT round 4: AX 0100h for a .COM, 0020h for an .EXE whose IP is
; 20h; 62h and 2Fh the child's).  A debugger takes AX off that stack:
; with no word there, 6.22's DEBUG ran a .COM with SP = 0, where a RET
; takes 20CDh.  No nesting level is used: the child runs in the
; caller's level, as a PSP 55h made does, and its end - 4Ch, or 00h or
; INT 20h from its own segment, or a ^C a handler ends, an Abort or a
; fault (vdm_killprog, vdm_fltend) - ends it alone (vdm_kidend): its
; handles and memory go and its parent is current again, with the DTA
; still at the child's 80h, as on 6.22.  One the caller's program ends
; without running is swept up with it (vdm_kidsweep) while current.
;
; AND THE CHILD'S END COMES BACK AS 6.22'S DOES: its 0Ah and INT 22h are
; the caller's return address, and DOS's frame of the call is on the
; caller's stack with SS:SP of it at the caller's 2Eh and the child's
; (exec_set_return; $Dup_PDB copied the caller's 2Eh).  A caller that
; does not point the child's 0Ah anywhere goes on at the 4Bh call's
; return, with the registers out of that frame.
;
; Until 2026-12-23 the caller stayed current with its own DTA, and AX
; was the child's PSP (AFTER-REVIEW item 61 KQ14): the child's 4Ch then
; ended the caller, and the child's memory was never freed.  Until
; 2026-12-24 the child's 0Ah and INT 22h were left as they were and no
; frame was written (KD18, KD19, KQ18): a caller that did not set 0Ah
; ended with the child.  NOT 6.22'S: the caller's 2Eh is written by
; this call and 55h, not by every INT 21h (KD5).  A stack word the
; guest could not write itself (buf_ok) is not pushed.
;=====================================================================
vc_load1:
        call    vc_args                 ; path, tail, FCBs, environment

        mov     edi,OFFSET vdm_lframe   ; park the caller, whole
        call    vdm_fsave


        mov     ax,word ptr ds:[vdm_curpsp]     ; the loaded program's
        mov     word ptr ds:[vdm_parpsp],ax     ; parent is whoever asked
        mov     eax,dword ptr ds:[vdm_ctail]
        mov     dword ptr ds:[vdm_tailp],eax
        mov     eax,dword ptr ds:[vdm_cenv]
        mov     dword ptr ds:[vdm_envp],eax
        mov     edx,OFFSET vdm_cpath
        call    vdm_load
        jc      vl1_failed

        ; The child's AX onto its stack, SP wrapping in its segment as
        ; a PUSH wraps.
        mov     eax,dword ptr [vdm_ctx+V86C_SS]
        shl     eax,4
        movzx   ecx,word ptr [vdm_ctx+V86C_ESP]
        sub     cx,2
        add     eax,ecx
        mov     ecx,2
        call    buf_ok
        jc      vl1_pushed
        mov     eax,dword ptr [vdm_ctx+V86C_EAX]
        call    vdm_cpush
vl1_pushed:

        ; The two far pointers, out of the context the load just built
        ; and before it is thrown away.
        mov     eax,dword ptr [vdm_ctx+V86C_SS]
        shl     eax,16
        mov     ax,word ptr [vdm_ctx+V86C_ESP]
        mov     dword ptr ds:[vl1_ss],eax
        mov     eax,dword ptr [vdm_ctx+V86C_CS]
        shl     eax,16
        mov     ax,word ptr [vdm_ctx+V86C_EIP]
        mov     dword ptr ds:[vl1_cs],eax
        movzx   eax,word ptr ds:[vdm_pspseg]
        mov     dword ptr ds:[vl1_psp],eax

        call    vl1_unpark

        ; ...and into the caller's parameter block, which is where it
        ; expects to find them.  The block is re-derived rather than
        ; remembered: the load may have moved memory about, and the
        ; caller's ES:BX is what the caller said.
        mov     ebx,dword ptr [vdm_ctx+V86C_ES]
        shl     ebx,4
        movzx   eax,word ptr [vdm_ctx+V86C_EBX]
        add     ebx,eax
        mov     eax,dword ptr ds:[vl1_ss]
        mov     dword ptr [ebx+EP_SSSP],eax
        mov     eax,dword ptr ds:[vl1_cs]
        mov     dword ptr [ebx+EP_CSIP],eax

        ; The child's 0Ah and INT 22h: the caller's return address, so
        ; an end the caller did not point anywhere comes back to the
        ; 4Bh call's return.
        mov     esi,dword ptr ds:[vl1_psp]
        shl     esi,4                           ; the child, flat
        mov     edx,dword ptr [vdm_ctx+V86C_CS]
        shl     edx,16
        mov     dx,word ptr [vdm_ctx+V86C_EIP]
        mov     [esi+RSP_TERM],edx
        mov     al,22h
        call    ivt_set

        ; The child current, as 51h/62h tell a debugger, its DTA at its
        ; own 80h, and AX = its entry IP.
        movzx   edi,word ptr ds:[vdm_curpsp]
        shl     edi,4                           ; the caller's PSP, flat
        mov     eax,dword ptr ds:[vl1_psp]
        mov     word ptr ds:[vdm_curpsp],ax
        call    vdm_kidadd                      ; noted (vdm_kidleft)
        call    vdm_dtapsp
        mov     eax,dword ptr ds:[vl1_cs]
        mov     word ptr [vdm_ctx+V86C_EAX],ax

        ; DOS's frame of this call, holding its answer, on the caller's
        ; stack, with SS:SP of it at the caller's 2Eh and the child's:
        ; the child's end comes back with its registers (vdm_frameback).
        ; None where the guest could not write it: 2Eh 0, and the end
        ; keeps the registers it has.  The caller's 2Eh only where the
        ; guest could write it too: 50h takes any segment (as 55h's).
        and     dword ptr [vdm_ctx+V86C_FLAGS],NOT FL_CF
        xor     eax,eax
        call    vdm_frameok
        jc      vl1_frame
        call    vdm_framepush
vl1_frame:
        or      edi,edi
        jz      vl1_nocaller
        push    eax
        lea     eax,[edi+RSP_STACK]
        mov     ecx,4
        call    buf_ok
        pop     eax
        jc      vl1_nocaller
        mov     [edi+RSP_STACK],eax
vl1_nocaller:
        mov     [esi+RSP_STACK],eax
        jmp     vdm_okloop

vl1_failed:
        movzx   eax,word ptr ds:[vdm_err]
        mov     dword ptr ds:[vl1_psp],eax
        call    vl1_unpark
        mov     eax,dword ptr ds:[vl1_psp]
        jmp     vdm_failax

;--- put the caller back exactly as it was ---------------------------
vl1_unpark:
        pushad
        mov     esi,OFFSET vdm_lframe
        call    vdm_frest

        popad
        ret

;=====================================================================
; 4Bh AL=3 - LOAD AN OVERLAY.
;
; The smallest of the three and the least like the other two: no
; memory is allocated, no PSP is built, no environment is copied and
; nothing is executed.  The caller has already got the memory - it is
; the caller's own block - and says where in it the file is to go.
; The parameter block is two words: the segment to load at, and the
; relocation factor to add to every fixup.
;
; A .COM overlay is a straight read of the whole file, and one of
; 65,535 bytes or more is error 8, as MS-DOS 6.22 answers (measured
; 2026-12-20: 65,520 and 65,534 bytes load; 65,535, 65,536 and 70,000
; are 8).  This used to read the first FFF0h bytes of any longer file
; and answer success.  6.22 reads the first 65,535 before it answers 8,
; and so does this.  AX comes back 0 on success, as 6.22's does; it
; was 4B03h.
;
; A .EXE one is a read and the same fixup walk vl_exe does, with the
; factor the caller gave instead of a load segment the loader chose -
; which is the entire difference between an overlay and a program, and
; is why the two words are the only parameters there are.
;
; A D32 IMAGE CANNOT BE AN OVERLAY and is refused as a bad format.
; The roadmap suspected this function might never be implementable and
; that suspicion was about the wrong caller: a D32 image is linked for
; one absolute address, so it cannot be loaded into somebody else's
; memory at somebody else's address - but a DOS BOX has neither of
; those problems, and an overlay is a sixteen-bit idea from beginning
; to end.  Every program that ever used one was sixteen-bit.
;=====================================================================
vc_overlay:
        mov     esi,dword ptr [vdm_ctx+V86C_DS]
        shl     esi,4
        movzx   eax,word ptr [vdm_ctx+V86C_EDX]
        add     esi,eax
        mov     edi,OFFSET vdm_cpath
        mov     ecx,EXEC_PATH_MAX - 1
        call    exec_cpz

        mov     ebx,dword ptr [vdm_ctx+V86C_ES]
        shl     ebx,4
        movzx   eax,word ptr [vdm_ctx+V86C_EBX]
        add     ebx,eax
        movzx   eax,word ptr [ebx+OVL_SEG]
        mov     dword ptr ds:[vov_seg],eax
        movzx   eax,word ptr [ebx+OVL_RELOC]
        mov     dword ptr ds:[vov_fix],eax

        mov     edx,OFFSET vdm_cpath
        mov     eax,3D00h
        call    k21
        jc      vov_nofile
        mov     dword ptr ds:[vdm_hdl],eax

        mov     ebx,eax
        mov     edx,OFFSET vdm_hdrbuf
        mov     ecx,EXE_HDRLEN
        mov     eax,3F00h
        call    k21
        jc      vov_ioerr
        cmp     eax,EXE_HDRLEN
        jb      vov_flat                        ; too short to be an .EXE
        call    d32_find                        ; an image, bare or behind an
        jnc     vov_badfmt                      ; MS-DOS program: not an overlay
        mov     ax,word ptr ds:[vdm_hdrbuf+EXE_SIG]
        cmp     ax,EXE_MZ
        je      vov_exe
        cmp     ax,EXE_ZM
        je      vov_exe

;--- a flat overlay: the whole file, where it was asked for ----------
vov_flat:
        mov     ebx,dword ptr ds:[vdm_hdl]      ; how much of it there is,
        xor     ecx,ecx                         ; for the check below
        mov     eax,4202h
        call    k21
        jc      vov_ioerr
        cmp     eax,0FFFFh                      ; 65,535 bytes or more is
        jb      vov_fits                        ; 8, after the first 65,535
        mov     eax,0FFFFh                      ; are read in (vc_overlay's
vov_fits:                                       ; note)
        mov     dword ptr ds:[vdm_imgsz],eax
        mov     ebx,dword ptr ds:[vdm_hdl]
        xor     ecx,ecx
        mov     eax,4200h                       ; unread the sniff
        call    k21
        jc      vov_ioerr
        call    vov_where                       ; somewhere it may go?
        jc      vov_deny
        mov     edx,dword ptr ds:[vov_seg]
        shl     edx,4
        mov     ebx,dword ptr ds:[vdm_hdl]
        mov     ecx,dword ptr ds:[vdm_imgsz]
        mov     eax,3F00h
        call    k21
        jc      vov_ioerr
        cmp     dword ptr ds:[vdm_imgsz],0FFFFh
        je      vov_big                         ; a longer file: 8
        jmp     vov_done

;--- an .EXE overlay: the load module, then its fixups ---------------
vov_exe:
        call    vdm_exesize
        jc      vov_badfmt
        call    vov_where
        jc      vov_deny

        ; THE FIXUP IS FOUND AT THE LOAD SEGMENT AND ADJUSTED BY THE
        ; RELOCATION FACTOR, and those are two different numbers here
        ; where for a program they are one.  An overlay is read into
        ; the caller's memory at one place and may be meant to run
        ; addressed from another; the caller knows which and says so
        ; in the second word of the block.
        mov     ebx,dword ptr ds:[vov_seg]
        movzx   edx,word ptr ds:[vov_fix]
        call    vdm_exefix
        jnc     vov_done
        or      al,al
        jz      vov_ioerr
        jmp     vov_badfmt

;---------------------------------------------------------------------
; vdm_exesize - vdm_hdrsz and vdm_imgsz out of the .EXE header in
;               vdm_hdrbuf.  -> EAX = the load module's bytes.  CF when
;               the header claims to be the whole file.  EDX is used.
;               A program's load and an overlay's both ask here.
;
; WHOLE PAGES, AS MS-DOS COUNTS THEM: EXE_CBLP is not looked at (DOS4SRC
; EXEC.ASM, exec_res_len_para), and the block, the place a load-high
; image starts and the bytes read in all follow from this (measured
; under 6.22, 2026-12-20; RMMEM.INC's f4B_exe has the numbers).
;---------------------------------------------------------------------
vdm_exesize:
        movzx   eax,word ptr ds:[vdm_hdrbuf+EXE_CP]
        shl     eax,9                           ; pages of 512
        movzx   edx,word ptr ds:[vdm_hdrbuf+EXE_CPARHDR]
        shl     edx,4
        mov     dword ptr ds:[vdm_hdrsz],edx
        sub     eax,edx                         ; the load module proper
        jbe     vxs_bad
        mov     dword ptr ds:[vdm_imgsz],eax
        clc
        ret
vxs_bad:
        stc
        ret

;---------------------------------------------------------------------
; vdm_exefix - the load module of the .EXE on [vdm_hdl] read in at
;              segment EBX, and each of its fixups found there and
;              given EDX.  vdm_exesize has been asked.  -> CF clear when
;              it is done.  CF set: AL = 0 the file would not seek or
;              read, AL = 1 a fixup lies outside the module (vdm_fixok).
;              The file is left open; every register is used.
;---------------------------------------------------------------------
vdm_exefix:
        mov     dword ptr ds:[vdm_fixseg],ebx
        mov     dword ptr ds:[vdm_fixadd],edx
        mov     ebx,dword ptr ds:[vdm_hdl]
        mov     ecx,dword ptr ds:[vdm_hdrsz]
        mov     eax,4200h                       ; past the header
        call    k21
        jc      vxf_io
        mov     edx,dword ptr ds:[vdm_fixseg]
        shl     edx,4
        mov     ebx,dword ptr ds:[vdm_hdl]
        mov     ecx,dword ptr ds:[vdm_imgsz]    ; may be well over 64K, and
        mov     eax,3F00h                       ; the kernel's read is 32-bit
        call    k21
        jc      vxf_io

        movzx   eax,word ptr ds:[vdm_hdrbuf+EXE_CRLC]
        mov     dword ptr ds:[vdm_relcnt],eax
        or      eax,eax
        jz      vxf_done                        ; a .EXE with no fixups is
                                                ; unusual but perfectly legal
        movzx   ecx,word ptr ds:[vdm_hdrbuf+EXE_LFARLC]
        mov     ebx,dword ptr ds:[vdm_hdl]
        mov     eax,4200h
        call    k21
        jc      vxf_io
vxf_batch:
        mov     ecx,dword ptr ds:[vdm_relcnt]
        or      ecx,ecx
        jz      vxf_done
        cmp     ecx,VDM_RELBAT
        jbe     vxf_some
        mov     ecx,VDM_RELBAT
vxf_some:
        mov     dword ptr ds:[vdm_relthis],ecx
        shl     ecx,2                           ; four bytes an entry
        mov     edx,OFFSET vdm_relbuf
        mov     ebx,dword ptr ds:[vdm_hdl]
        mov     eax,3F00h
        call    k21
        jc      vxf_io
        mov     esi,OFFSET vdm_relbuf
        mov     ecx,dword ptr ds:[vdm_relthis]
vxf_one:
        movzx   eax,word ptr [esi+2]            ; the fixup's own segment,
        add     eax,dword ptr ds:[vdm_fixseg]   ; itself relative to the load
        shl     eax,4
        movzx   edx,word ptr [esi]              ; and its offset within that
        add     eax,edx
        mov     ebx,dword ptr ds:[vdm_fixseg]   ; INSIDE THE MODULE, or the
        shl     ebx,4                           ; file is not an .EXE - see
        call    vdm_fixok                       ; vdm_fixok
        jc      vxf_fmt
        mov     dx,word ptr ds:[vdm_fixadd]
        add     word ptr [eax],dx               ; the fixup itself
        add     esi,4
        loop    vxf_one
        mov     eax,dword ptr ds:[vdm_relthis]
        sub     dword ptr ds:[vdm_relcnt],eax
        jmp     vxf_batch
vxf_done:
        clc
        ret
vxf_io:
        xor     al,al
        stc
        ret
vxf_fmt:
        mov     al,1
        stc
        ret

;---------------------------------------------------------------------
; vdm_okloop - the call worked: carry clear for the box, and back to
;              the loop.  vdm_failax - it did not: AX is the DOS error
;              the box gets, with carry.  Two dozen handlers ended in
;              one or the other, written out.
;              vdm_failax records it for 59h (err_note); vdm_failex is
;              an EXEC's refusal with its open's answer, whose locus 59h
;              keeps, and none at all when the open's INT 24h was
;              answered Fail (59h then says 83); vdm_failin is a kernel
;              call's own answer, which 59h already has.
;---------------------------------------------------------------------
vdm_okloop:
        and     dword ptr [vdm_ctx+V86C_FLAGS],NOT FL_CF
        jmp     vdm_loop
vdm_nofn:                                       ; vdm_dos_go's: MS-DOS 6.22's
        mov     byte ptr [vdm_ctx+V86C_EAX],0   ; answer, AH, the flags and 59h
        jmp     vdm_loop                        ; kept (LOC6.TXT A4)
vdm_dos33:                                      ; 33h: 3 and 4 do nothing at
        mov     dl,byte ptr [vdm_ctx+V86C_EAX]  ; all (vdm_dos_go); the rest
        cmp     dl,3                            ; are the kernel's
        je      vdm_loop
        cmp     dl,4
        je      vdm_loop
        jmp     vdm_dos_disp
vdm_failex:
        cmp     byte ptr [crit_failed],0
        jne     vdm_failin
        mov     word ptr [last_err],ax
        jmp     short vdm_failin
vdm_failax:
        call    err_note
vdm_failin:
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        or      dword ptr [vdm_ctx+V86C_FLAGS],FL_CF
        jmp     vdm_loop
vov_done:
        mov     word ptr [vdm_ctx+V86C_EAX],0   ; AX 0, as MS-DOS 6.22 says
        mov     ebx,dword ptr ds:[vdm_hdl]
        mov     eax,3E00h
        call    k21
        jmp     vdm_okloop

vov_deny:                               ; on the kernel's own memory
vov_ioerr:
        mov     ebx,dword ptr ds:[vdm_hdl]
        mov     eax,3E00h
        call    k21
        mov     ax,ERR_ACCESS
        jmp     vdm_failax
vov_badfmt:
        mov     ebx,dword ptr ds:[vdm_hdl]
        mov     eax,3E00h
        call    k21
        mov     ax,ERR_EXEFMT
        jmp     vdm_failax
vov_big:                                        ; flat, 65,535 bytes or more
        mov     ebx,dword ptr ds:[vdm_hdl]
        mov     eax,3E00h
        call    k21
        mov     ax,ERR_NOMEM
        jmp     vdm_failax
vov_nofile:
        mov     ax,ERR_NOFILE
        jmp     vdm_failax


;---------------------------------------------------------------------
; vov_where - CF if the overlay, [vdm_imgsz] bytes at [vov_seg]:0,
;             would land on the kernel's own memory.
;
; The caller names the address, and nothing looked at it: 4B03h with
; a parameter block of zeroes - which is what EXECTST handed it, from
; the days when it expected 4B03h to be refused - read ARGS.COM over
; the interrupt vector table and on into the thunk's frame and the
; real-mode stack the kernel stands on at 0600h, and the machine went
; round in circles.  Real DOS does the first half of that too - MS-DOS
; 6.22 loads an overlay at 0000h or 0040h and answers AX=0 (measured
; 2026-12-20) - but the second half is PM-DOS's to refuse, the way
; buf_ok refuses it for every other buffer a guest names, and so is 5.
;---------------------------------------------------------------------
vov_where:
        ; BELOW THE ARENA IS NOBODY'S TO LOAD INTO: the vector table,
        ; the BIOS's data, DOS's own, and the kernel's scaffolding.  An
        ; overlay goes into memory its caller owns, and a DOS program owns
        ; nothing under the first MCB.
        cmp     dword ptr ds:[vov_seg],V86_TPA_SEG
        jb      vw_no
        push    eax
        push    ecx
        mov     eax,dword ptr ds:[vov_seg]
        shl     eax,4
        mov     ecx,dword ptr ds:[vdm_imgsz]
        call    buf_ok
        pop     ecx
        pop     eax
        ret
vw_no:
        stc
        ret

;---------------------------------------------------------------------
; vdm_fixok - EAX = where a fixup lands, flat; EBX = where the load
;             module begins, flat; [vdm_imgsz] = how long it is.  CF
;             unless the word lies inside the module.  Preserves all.
;
; THE TWO WORDS OF A FIXUP ARE THE FILE'S, and a segment plus an offset
; is a number up to two megabytes: a fixup past the module would have
; the loader add a word to whatever is there - the kernel, the page
; tables - on a file's say-so, where a real DOS would have wrapped at
; the megabyte or written into the HMA.  No linker emits one; a damaged
; or a doctored file can, and such a file is not a program.
;---------------------------------------------------------------------
vdm_fixok:
        push    edx
        cmp     eax,ebx
        jb      vfk_bad
        lea     edx,[eax+2]                     ; one past the word
        sub     edx,ebx
        cmp     edx,dword ptr ds:[vdm_imgsz]
        ja      vfk_bad
        pop     edx
        clc
        ret
vfk_bad:
        pop     edx
        stc
        ret

;---------------------------------------------------------------------
; vdm_farflat - ESI holds a real-mode far pointer as one dword.  EAX
;               comes back as the flat address - zero for a null one,
;               which callers treat as "there is none" - by EMS.INC's
;               ems_far.  Every other register kept.
;---------------------------------------------------------------------
vdm_farflat:
        mov     eax,esi
        jmp     ems_far

;---------------------------------------------------------------------
; vdm_cpfcb - copy the sixteen bytes of an FCB from ESI to EDX, unless
;             ESI is zero.  Sixteen and not twelve: the drive byte, the
;             name and extension, and the four DOS zeroes behind them.
;---------------------------------------------------------------------
vdm_cpfcb:
        or      esi,esi
        jz      vcf_none
        push    ecx
        push    edi
        mov     edi,edx
        mov     ecx,4
        rep     movsd
        pop     edi
        pop     ecx
vcf_none:
        ret

;---------------------------------------------------------------------
; 4Dh - how did the last program end?  AL is its exit code and AH says
;       whether it ended, was killed by ^C or a critical error, or went
;       resident.  DOS answers once and then forgets, so a second call
;       reports nothing, and programs depend on that.
;
; It cannot go to the kernel's own 4Dh: that answers with exit_code,
; which is where a 32-bit program's result goes.  The number a guest
; wants is the one its own child left behind.
;---------------------------------------------------------------------
vdm_getcode:
        mov     eax,dword ptr ds:[vdm_exit]
        mov     ah,byte ptr ds:[vdm_extype]
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        mov     dword ptr ds:[vdm_exit],0
        mov     dword ptr ds:[vdm_extype],VDX_NORMAL
        jmp     vdm_okloop

;---------------------------------------------------------------------
; ivt_set - write the real-mode IVT slot for vector AL with EDX, WITH
;           THE NULL GUARD STOOD DOWN ACROSS THE STORE.  Preserves
;           every register.
;
; VECTORS 0-3 ARE THE SIXTEEN BYTES THE NULL GUARD WATCHES, and that
; is not an awkward coincidence to be worked around - it is the shape
; of the problem.  The guard cannot be a page, because page zero is
; load-bearing here (NULLTRAP.INC argues it at length), so it is four
; debug registers on linear 0, 4, 8 and 12; and linear 0 to 15 IS the
; first four entries of the real-mode interrupt vector table.  A DOS
; program hooking INT 0 before it divides - which is what every CPU
; prober does - is therefore INDISTINGUISHABLE AT THE HARDWARE LEVEL
; from a write through a null pointer.
;
; v0.31 half-knew this: v86_run disarms the guard, which covers a
; guest that writes the table with its own MOV.  What it does not
; cover is the guest ASKING DOS to do it.  21h/25h is served by the
; kernel, with the guard armed, so the store landed here and the
; program was killed for something entirely legitimate.  That is what
; happened to QCONFIG.EXE on the first real machine PM-DOS ever ran
; on, and it is the first time the guard fired at all - no emulator
; implements data breakpoints, so eleven days of testing could not
; have found it.
;
; DPMI's 0201h sets a real-mode vector too and had exactly the same
; hole, which is why this is a routine and not two fixes.
;---------------------------------------------------------------------
ivt_set:
        pushad
        movzx   ebx,al
        shl     ebx,2
        xor     al,al
        call    dword ptr ds:[IOS_NULLTRAP]     ; stand down...
        mov     dword ptr ds:[ebx],edx
        mov     al,1
        call    dword ptr ds:[IOS_NULLTRAP]     ; ...and back up
        popad
        ret

;---------------------------------------------------------------------
; 25h and 35h - set and get an interrupt vector.
;
; THESE MUST NOT GO TO THE KERNEL'S OWN HANDLERS, and it would be an
; expensive mistake to let them.  The kernel's 25h installs a 32-bit
; protected-mode IDT gate; a guest calling it would point a gate at a
; real-mode segment:offset pair and the next interrupt of that number
; would jump into nowhere with the machine in ring 0.
;
; What a guest means by a vector is a slot in the real-mode IVT at
; 0:0, which is exactly what the monitor reflects untrapped interrupts
; through - so that is where these two read and write.  Hooking INT
; 24h, 1Bh, 23h or the timer is ordinary behaviour for a DOS program
; and it has to work.
;
; AND EACH LOOKS AT WHAT IT REPLACES OR ANSWERS, 25h at what it puts
; there too: a vector that holds the own address of a resident program
; in upper memory again sends that program's stub to the old one for
; good (DEVLOAD.INC, dl_hidemote).  DPMI's 0200h and 0201h do the same.
;---------------------------------------------------------------------
vdm_setvec:                                     ; 25h - AL = vector, DS:DX
        movzx   eax,byte ptr [vdm_ctx+V86C_EAX]
        mov     edx,dword ptr [vdm_ctx+V86C_DS]
        shl     edx,16
        mov     dx,word ptr [vdm_ctx+V86C_EDX]
        call    dl_hidemote
        call    ivt_set
        call    dl_hidemote
        jmp     vdm_loop

vdm_getvec:                                     ; 35h - AL = vector, -> ES:BX
        call    dl_hidemote
        movzx   eax,byte ptr [vdm_ctx+V86C_EAX]
        shl     eax,2
        mov     eax,dword ptr ds:[eax]
        mov     word ptr [vdm_ctx+V86C_EBX],ax
        shr     eax,16
        mov     dword ptr [vdm_ctx+V86C_ES],eax
        jmp     vdm_loop

;---------------------------------------------------------------------
; 42h - seek.  CX:DX is ONE 32-bit offset and DX:AX is one 32-bit
;              answer, so neither end fits the generic path: that would
;              pass CX alone as the offset and return the low half of
;              the position twice.  A file over 64K would seek to the
;              wrong place and read the wrong bytes, silently.
;---------------------------------------------------------------------
vdm_seek:
        movzx   ecx,word ptr [vdm_ctx+V86C_ECX]
        shl     ecx,16
        movzx   edx,word ptr [vdm_ctx+V86C_EDX]
        or      ecx,edx
        movzx   ebx,word ptr [vdm_ctx+V86C_EBX]
        movzx   eax,word ptr [vdm_ctx+V86C_EAX]
        call    k21u                    ; the guest's: BX is its handle
        jc      vsk_fail
        mov     eax,dword ptr ds:[k21_eax]
        mov     word ptr [vdm_ctx+V86C_EAX],ax
        shr     eax,16
        mov     word ptr [vdm_ctx+V86C_EDX],ax
        jmp     vdm_okloop
vsk_fail:
        mov     eax,dword ptr ds:[k21_eax]
        jmp     vdm_failin

;=====================================================================
; Ways out.  There are three, and the difference between them is what
; happens to the program's memory.
;
;   4Ch / 00h / INT 20h   it ends and everything goes back
;   31h / INT 27h         it ends and its memory STAYS
;   a fault, ^C, Abort    it is killed and everything goes back
;
; and each of them then asks the same second question: is this the
; outermost program in the box, or a child with a parent waiting?
;=====================================================================
vdm_term:                                       ; 4Ch - AL is the code
        movzx   edx,word ptr ds:[vdm_curpsp]    ; a child PSP made current
        call    vdm_kidnow                      ; (55h): it alone ends
        jnc     vdm_kidterm
vdm_termlvl:                                    ; vdm_winpark's
        movzx   eax,byte ptr [vdm_ctx+V86C_EAX]
        mov     dword ptr ds:[vdm_exit],eax
        mov     dword ptr ds:[vdm_extype],VDX_NORMAL
        jmp     short vdm_exitprog
vdm_kidterm:
        movzx   eax,byte ptr [vdm_ctx+V86C_EAX]
        jmp     vdm_kidend

vdm_ret0:                                       ; 00h and INT 20h
        movzx   edx,word ptr [vdm_ctx+V86C_CS]  ; the PSP is the caller's CS:
        cmp     dx,word ptr ds:[vdm_curpsp]     ; a child PSP made current,
        jne     vr0_prog                        ; there, ends alone
        call    vdm_kidnow
        jc      vr0_prog
        xor     eax,eax
        jmp     vdm_kidend
vr0_prog:
        mov     dword ptr ds:[vdm_exit],0
        mov     dword ptr ds:[vdm_extype],VDX_NORMAL
        ; fall through

;---------------------------------------------------------------------
; vdm_exitprog - the program is finished with.  Give its memory and
;                its handles back, then either end the box or let the
;                parent's 4Bh return.
;---------------------------------------------------------------------
vdm_exitprog:
        xor     eax,eax                 ; (ending, not staying)
        call    vdm_rmleave             ; a DPMI client ending from real
        jnc     vep_go                  ; mode: back to the box's loop
        mov     esp,eax
vep_go:
        ; A PROGRAM THAT IS ITS OWN PARENT DOES NOT END.  DOS's rule -
        ; reset_environment in ctrlc.asm - leaves its memory and its
        ; files alone and sends it to its terminate address instead,
        ; and it is how COMMAND.COM survives a ^C or an Abort in one of
        ; its own commands: it makes itself its own parent at start-up
        ; and points PSP:0Ah at the code that puts its prompt back.
        ; Without this, MS-DOS's COMMAND.COM ended its whole box.
        call    vdm_selfparent
        jnc     vdm_loop
        call    vdm_outer
        jbe     vdm_done                        ; the outermost: the box ends
        call    vdm_cleanup
        jmp     short vdm_toparent

;---------------------------------------------------------------------
; 31h and INT 27h - terminate and stay resident.
;
; THE WHOLE POINT IS THE MEMORY THAT DOES NOT COME BACK, and it is the
; one exit that must not run the sweep: not the block, not the
; environment, not the files it left open, and not the extended memory
; it holds.  All of it belongs to code that is still there.
;
; And it really is still there afterwards.  The conventional arena and
; the real-mode IVT are the machine's, not the box's - a TSR loaded in
; one DOS box is still resident, with its vectors still hooked, when
; the next box starts, and the monitor reflects an untrapped interrupt
; straight into it.  That is what makes this worth having rather than
; a way of ending a program slowly.
;
; 31h takes paragraphs in DX; INT 27h takes a byte offset, because it
; is four years older and predates anyone thinking in paragraphs.
;---------------------------------------------------------------------
vdm_keep:                                       ; 31h - AL code, DX paras
        movzx   eax,byte ptr [vdm_ctx+V86C_EAX]
        mov     dword ptr ds:[vdm_exit],eax
        movzx   ebx,word ptr [vdm_ctx+V86C_EDX]
        jmp     short vdm_stay

vdm_keep27:                                     ; INT 27h - DX = bytes
        mov     dword ptr ds:[vdm_exit],0
        movzx   ebx,word ptr [vdm_ctx+V86C_EDX]
        add     ebx,15
        shr     ebx,4

vdm_stay:
        mov     dword ptr ds:[vdm_extype],VDX_RESIDENT
        mov     dword ptr ds:[vdm_resident],1   ; for this level's exit only:
                                                ; vdm_pop clears it again
        ; Never below the PSP itself.  A program asking to keep nothing
        ; is asking for its own PSP to be handed to somebody else while
        ; its interrupt handlers are still pointing into it.
        cmp     ebx,RSP_SIZE / 10h
        jae     vs_size
        mov     ebx,RSP_SIZE / 10h
vs_size:
        movzx   eax,word ptr ds:[vdm_pspseg]
        or      eax,eax
        jz      vs_noblk
        call    lm_resize                       ; shrink to what it keeps;
                                                ; a refusal leaves it whole,
                                                ; which is safe and wasteful
vs_noblk:
        call    vdm_termvecs                    ; DOS puts them back for a
                                                ; TSR too - its handlers are
                                                ; hooked by vector, not by PSP

        ; AND WHAT IT HOOKED FROM UPPER MEMORY GOES THROUGH A STUB, as a
        ; driver's hooks do (DEVLOAD.INC, dl_tsrnote): the kernel's BIOS
        ; calls and a park run where upper memory is not.  A program
        ; loaded high that hooked INT 10h or 21h stopped the first park,
        ; and from INSTALLHIGH= the first MODE CON LINES= too.  With no
        ; room for a stub the program ends instead (vs_refused).  And
        ; what it hooked into upper memory it does not own - a block it
        ; gave to itself or to DOS - the same, as at its end (vdm_hiend).
        call    vdm_tsrstub
        jc      vs_refused
        call    vdm_hiend
        mov     eax,1                           ; staying
        call    vdm_rmleave                     ; (see vdm_exitprog)
        jnc     vsk_go
        mov     esp,eax
vsk_go:
        call    vdm_outer
        jbe     vdm_done                        ; the box ends, the program
                                                ; stays in low memory
        ; fall through

;---------------------------------------------------------------------
; vdm_toparent - pop a level and let the waiting 4Bh return.  DOS
;                reports success in the usual way: AX is meaningless
;                and the carry flag is clear.
;---------------------------------------------------------------------
vdm_toparent:
        call    vdm_pop
        mov     word ptr [vdm_ctx+V86C_EAX],0
        jmp     vdm_okloop

;--- vdm_tsrstub - for vdm_stay: the vectors the program going resident
;--- pointed into upper memory it owns, each through a stub (DEVLOAD.INC,
;--- dl_tsrnote).  CF with EAX = DLERR_HIFULL or DLERR_NOMEM if one
;--- could not be, and every one of them is then as it was when it
;--- started.  EAX changed.
vdm_tsrstub:
        push    edx
        movzx   edx,word ptr ds:[vdm_pspseg]
        or      edx,edx
        jz      vtsr_out                        ; no block of its own: CF clear
        call    vdm_ivtcopy                     ; the vectors as it started
        jc      vtsr_none
        call    dl_tsrnote
        jmp     short vtsr_out
vtsr_none:
        clc                                     ; no copy to tell them by
vtsr_out:
        pop     edx
        ret

;--- vdm_hiend - the program at this level is ending (vdm_cleanup) or
;--- staying (vdm_stay): each vector it hooked into a block of upper memory
;--- that stays, which it moved itself into, goes through a stub
;--- (DEVLOAD.INC, dl_progend).  One that could not is put back, and the
;--- console says so.  First, a stub whose program has put itself first
;--- again goes to the old one for good (dl_hidemote).  Registers
;--- preserved.
vdm_hiend:
        pushad
        call    dl_hidemote
        call    vdm_ivtcopy                     ; the vectors as it started
        jc      vhe_out                         ; no copy to tell them by
        movzx   edx,word ptr ds:[vdm_pspseg]
        call    dl_progend
        jnc     vhe_out
        mov     esi,OFFSET msgVdmHiFull
        cmp     eax,DLERR_HIFULL
        je      vhe_say
        mov     esi,OFFSET msgVdmUpMem
vhe_say:
        call    dword ptr ds:[IOS_CONSTR]
        mov     esi,OFFSET msgVdmUpBack
        call    dword ptr ds:[IOS_CONSTR]
vhe_out:
        popad
        ret

;--- 31h or INT 27h refused (vdm_stay): EAX = DLERR_HIFULL or DLERR_NOMEM.
;--- The program ends as if by 4Ch with the same code, and its memory and
;--- the vectors it hooked into that memory go back (vdm_cleanup).
vs_refused:
        mov     esi,OFFSET msgVdmHiMem
        cmp     eax,DLERR_HIFULL
        jne     vsr_say
        mov     esi,OFFSET msgVdmHiFull
        call    dword ptr ds:[IOS_CONSTR]
        mov     esi,OFFSET msgVdmHiLoad
vsr_say:
        call    dword ptr ds:[IOS_CONSTR]
        mov     dword ptr ds:[vdm_extype],VDX_NORMAL
        mov     dword ptr ds:[vdm_resident],0
        jmp     vdm_exitprog

;---------------------------------------------------------------------
; vdm_rmleave - the running program is ending (EAX = 0) or going
;               resident (EAX = 1), and it may be a DPMI client's.  CF
;               with EAX = the box loop's ESP if the caller is to stand
;               there first.
;
; A CLIENT'S PROGRAM ENDING ENDS THE CLIENT, and its 4Ch may come from
; real mode - after a raw switch (0306h), or inside a simulated
; interrupt - as well as from protected mode (dpmi_exit).  GOING
; RESIDENT DOES NOT: Borland's RTM is a DPMI client that ends with 31h
; from real mode and is called back through INT 2Fh, whose handler
; switches into the client again.  A resident client goes when its box
; does (vdm_done).
;
; Either way a simulated interrupt in flight is over: it ran on the
; stack the client's INT 31h came in on, and vdm_done returns from the
; box loop's level, not from inside that.
;
; UNLESS THE CLIENT WAS ONE A CLIENT STARTED (dpmi_nest).  Its end gives
; the parent client back, which is in the middle of the simulated
; interrupt that started the program, so the end goes on in that
; interrupt's loop as any program's started there does (vdm_anchor) -
; and the parent's 4Bh returns.  The client's end may have been made
; already (dpmi_exit, vdm_killprog): dpmi_unnested says so.  Such a
; client does not stay resident: its parent is waiting.
;---------------------------------------------------------------------
vdm_rmleave:
        cmp     byte ptr ds:[dpmi_unnested],0
        jne     vrl_anchor
        cmp     dword ptr ds:[dpmi_active],0
        je      vrl_no
        push    edx
        mov     edx,dword ptr ds:[vdm_depth]
        cmp     edx,dword ptr ds:[dpmi_depth]
        pop     edx
        jne     vrl_no                  ; a program it started, or its parent
        or      eax,eax
        jz      vrl_drop
        cmp     dword ptr ds:[dpmi_level],0
        je      vrl_stay
vrl_drop:
        call    dpmi_drop               ; (and dpmi_rmact with it)
        cmp     byte ptr ds:[dpmi_unnested],0
        jne     vrl_anchor
        jmp     vrl_esp
vrl_stay:
        cmp     dword ptr ds:[dpmi_rmact],0
        je      vrl_no
        mov     dword ptr ds:[dpmi_rmact],0
vrl_esp:
        mov     eax,dword ptr ds:[vdm_esp]
        stc
        ret
vrl_anchor:
        mov     byte ptr ds:[dpmi_unnested],0
        call    vdm_anchor              ; the parent client's simulated
        stc                             ; interrupt's loop
        ret
vrl_no:
        clc
        ret
;---------------------------------------------------------------------
; vdm_fltloop - the guest's own handler for an exception is not getting
;               past the instruction that caused it.
;
; The monitor gave up rather than reflect the same fault a thirty-third
; time, and the distinction is worth a line of its own: the box is
; being ended because it had stopped, not because the kernel could not
; cope.  On real hardware this is the machine locking up, and the
; reason nobody ever sees the message is that there is nobody left to
; print it.
;---------------------------------------------------------------------
vdm_fltloop:
        ; The coprocessor's error is exception 16 to the processor and
        ; INT 75h to the program, and it is the program's handler that
        ; is being named.  "Vector 10" would be the video BIOS.
        cmp     ebx,16
        jne     vfl_div
        mov     ebx,FPU_VEC
vfl_div:
        call    vdm_scrtext             ; a screen the report can be read on

        ; A DIVIDE OVERFLOW WITH THE BOX'S OWN VECTOR 0 IS DOS'S TO SAY:
        ; MS-DOS 6.22 says "Divide overflow" on the console, a CR LF
        ; before and after, and ends the program (DOS4SRC dos\ctrlc.asm,
        ; DIVOV to ctrlc_abort; measured, KC61.TXT round 6; the end is
        ; vdm_divend's).  A box has no DOS handler on vector 0, only
        ; what the BIOS left, which IRETs onto the DIV again - so a loop
        ; on vector 0 that is still the one the box started with (level
        ; 1's copy, vdm_ivtkeep) is that divide.  A program's own
        ; handler that loops is still named, below.  Until 2026-12-24
        ; both were the VDM line and the box ended (AFTER-REVIEW item 61
        ; KD26, KQ22).
        or      ebx,ebx
        jnz     vfl_say
        mov     eax,dword ptr ds:[vdm_ivtsave]
        or      eax,eax
        jz      vfl_say                 ; no copies: no telling whose
        mov     eax,[eax]               ; vector 0 as the box started
        cmp     eax,dword ptr ds:[0]
        jne     vfl_say                 ; a program's own handler
        mov     esi,OFFSET msgVdmDiv
        call    dword ptr ds:[IOS_CONSTR]
        jmp     vdm_divend
msgVdmDiv   db  13,10,'Divide overflow',13,10,0
vfl_say:
        push    ebx
        mov     esi,OFFSET msgVdmLoop
        call    dword ptr ds:[IOS_CONSTR]
        pop     eax
        call    vdm_hex8
        mov     esi,OFFSET msgVdmAt
        call    dword ptr ds:[IOS_CONSTR]
        mov     eax,dword ptr [vdm_ctx+V86C_CS]
        call    vdm_hex4
        mov     al,':'
        call    dword ptr ds:[IOS_CONOUT]
        mov     eax,dword ptr [vdm_ctx+V86C_EIP]
        call    vdm_hex4
        mov     esi,OFFSET msgVdmCR
        call    dword ptr ds:[IOS_CONSTR]
        jmp     vdm_fltend              ; (a child current: it alone)

vdm_fault:
        ; Say WHICH fault and WHERE.  "The guest faulted" on its own
        ; names a symptom and nothing else, and a DOS box has exactly
        ; one way of telling anybody anything.
        ; EBX, NOT EAX.  EAX is the REASON the monitor came back and
        ; V86R_FAULT happens to be 3, so printing it under the heading
        ; "vector" reported every fault in the world as a breakpoint -
        ; and sent a good hour looking for a CCh byte that was never
        ; there.  The vector is the second return value.
        ;
        ; CR2 FIRST, then a screen the report can be read on.  The text
        ; mode is a trip through the BIOS with interrupts on, and what
        ; is printed is the page fault the guest took, not anything
        ; that happened after it.
        mov     eax,cr2
        mov     dword ptr ds:[vdm_fcr2],eax
        call    vdm_scrtext
        push    ebx
        mov     esi,OFFSET msgVdmFault
        call    dword ptr ds:[IOS_CONSTR]
        pop     eax
        call    vdm_hex8
        mov     esi,OFFSET msgVdmAt
        call    dword ptr ds:[IOS_CONSTR]
        mov     eax,dword ptr [vdm_ctx+V86C_CS]
        call    vdm_hex4
        mov     al,':'
        call    dword ptr ds:[IOS_CONOUT]
        mov     eax,dword ptr [vdm_ctx+V86C_EIP]
        call    vdm_hex4
        mov     esi,OFFSET msgVdmCR2    ; and where it was reaching, which
        call    dword ptr ds:[IOS_CONSTR]       ; for a page fault is the
        mov     eax,dword ptr ds:[vdm_fcr2]     ; only useful half
        call    vdm_hex32
        mov     esi,OFFSET msgVdmCR
        call    dword ptr ds:[IOS_CONSTR]
        ; AND A SECOND LINE WITH THE STACK AND THE CODE.  Where the guest
        ; was is one thing; how it got there is the four words at its
        ; stack pointer - a far return address, an interrupt frame - and
        ; what it was doing is the six bytes at CS:IP.  A report from
        ; real hardware is a photograph of the screen, and these are
        ; what the photograph needs to have in it (MSD, 2026-10-08).
        mov     esi,OFFSET msgVdmStk
        call    dword ptr ds:[IOS_CONSTR]
        mov     eax,dword ptr [vdm_ctx+V86C_SS]
        call    vdm_hex4
        mov     al,':'
        call    dword ptr ds:[IOS_CONOUT]
        mov     eax,dword ptr [vdm_ctx+V86C_ESP]
        call    vdm_hex4
        mov     esi,dword ptr [vdm_ctx+V86C_SS]
        shl     esi,4
        movzx   eax,word ptr [vdm_ctx+V86C_ESP]
        add     esi,eax
        mov     ecx,12
vf_stack:
        push    ecx
        push    esi
        mov     al,' '
        call    dword ptr ds:[IOS_CONOUT]
        pop     esi
        movzx   eax,word ptr [esi]
        push    esi
        call    vdm_hex4
        pop     esi
        pop     ecx
        add     esi,2
        loop    vf_stack
        mov     esi,OFFSET msgVdmCode
        call    dword ptr ds:[IOS_CONSTR]
        mov     esi,dword ptr [vdm_ctx+V86C_CS]
        shl     esi,4
        movzx   eax,word ptr [vdm_ctx+V86C_EIP]
        add     esi,eax
        mov     ecx,6
vf_code:
        push    ecx
        push    esi
        mov     al,' '
        call    dword ptr ds:[IOS_CONOUT]
        pop     esi
        movzx   eax,byte ptr [esi]
        push    esi
        call    vdm_hex8
        pop     esi
        pop     ecx
        inc     esi
        loop    vf_code
        mov     esi,OFFSET msgVdmCR
        call    dword ptr ds:[IOS_CONSTR]
        ; AND THE REGISTERS, a third line: which call the guest was in
        ; the middle of is AX, and the rest say what it was holding.
        mov     esi,OFFSET msgVdmRegs
        call    dword ptr ds:[IOS_CONSTR]
        mov     esi,OFFSET vf_order
        mov     ecx,10
vf_regs:
        push    ecx
        push    esi
        mov     al,' '
        call    dword ptr ds:[IOS_CONOUT]
        pop     esi
        push    esi
        mov     al,[esi]
        call    dword ptr ds:[IOS_CONOUT]
        pop     esi
        push    esi
        mov     al,[esi+1]
        call    dword ptr ds:[IOS_CONOUT]
        pop     esi
        push    esi
        mov     al,'='
        call    dword ptr ds:[IOS_CONOUT]
        pop     esi
        movzx   eax,byte ptr [esi+2]
        mov     eax,dword ptr [vdm_ctx+eax]
        push    esi
        call    vdm_hex4
        pop     esi
        pop     ecx
        add     esi,3
        loop    vf_regs
        mov     esi,OFFSET msgVdmExc
        call    dword ptr ds:[IOS_CONSTR]
        movzx   eax,byte ptr ds:[irx_busy]
        call    vdm_hex8
        mov     esi,OFFSET msgVdmCR
        call    dword ptr ds:[IOS_CONSTR]
        jmp     vdm_fltend              ; near: the hex helpers below sit
                                        ; between here and it (a child
                                        ; current: it alone)

vf_order    db  'ax',V86C_EAX, 'bx',V86C_EBX, 'cx',V86C_ECX, 'dx',V86C_EDX
            db  'si',V86C_ESI, 'di',V86C_EDI, 'bp',V86C_EBP, 'ds',V86C_DS
            db  'es',V86C_ES, 'fl',V86C_FLAGS

;---------------------------------------------------------------------
; vdm_scrtext - the kernel is ending a program in a box, and is about
;               to say why.  If the screen is in a graphics mode, the
;               text mode the program started on (vdm_txtkeep) is set
;               first.  CF if a mode was set; everything else preserved.
;
; Two more callers want the same: the recovery from a ring-0 fault
; while a box runs (df_screen, DOSMAIN.ASM), which has PMIO print its
; report again on the text screen; and the shells, before a prompt
; (21h/F0h AL=0Eh, fF0_text).
;
; THE CONSOLE WRITES CHARACTERS INTO THE TEXT PAGE (IO\CONSOLE.INC), and
; in a graphics mode nothing shows that page: the report went in under
; the last picture the program drew, and the user saw a game that had
; stopped and no reason why.  The console cannot call the BIOS,
; because it has to work in the panic and exception paths.  This is
; not one of those: it runs from the box loop and from a DPMI client's
; fault, and both call the BIOS already.  A native program's report
; has had its screen back since VBE.INC (r3_fault calls vbe_exit).
;
; The mode set clears the screen, as it does under DOS; the picture
; was lost the moment the program died.  Not in an excursion: the box
; is not ending there, and the screen belongs to the program at the
; prompt (IRQX.INC).  On a text screen, a refusal of Windows' start
; that waited for one is said (WINDOWS.INC, win_latesay).
;---------------------------------------------------------------------
vdm_scrtext:
        pushad
        cmp     byte ptr ds:[irx_busy],0
        jne     vst_no
        call    vbe_isgfx
        jnc     vst_text
        mov     al,byte ptr ds:[vdm_txtmode]
        mov     ah,byte ptr ds:[vdm_txtrows]
        call    vbe_textset
        call    win_latesay             ; a refusal of Windows' start that
                                        ; waited for a text screen (OPF56)
        popad
        stc
        ret
vst_text:
        call    win_latesay
vst_no:
        popad
        clc
        ret

;---------------------------------------------------------------------
; vdm_hex4 / vdm_hex8 - EAX in hex, four or two digits.  The kernel has
; no formatted output of its own; every other message it prints is a
; fixed string.
;---------------------------------------------------------------------
vdm_hex32:
        push    eax
        shr     eax,16
        call    vdm_hex4
        pop     eax
        jmp     short vdm_hex4
vdm_hex4:
        push    eax
        shr     eax,8
        call    vdm_hex8
        pop     eax
vdm_hex8:
        push    eax
        shr     al,4
        call    vdm_hex1
        pop     eax
        push    eax
        and     al,0Fh
        call    vdm_hex1
        pop     eax
        ret
vdm_hex1:
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     vdh_out
        add     al,7
vdh_out:
        push    eax
        call    dword ptr ds:[IOS_CONOUT]
        pop     eax
        ret

;=====================================================================
; vdm_ctrlc - a ^C, typed during a DOS call a guest made.  Called by
;             ctrl_break with a box running, after the "^C" is echoed.
;
; DOS's ANSWER, NOT THE KERNEL'S.  DOS abandons the call, calls the
; program's INT 23h with the registers it made the call with, and then
; looks at how the handler came back: an IRET (or RETF 2) means carry
; on, and the call is made again from the start; a RETF with the carry
; set means end the program.  A handler that never comes back - the
; one COMMAND.COM runs at its own prompt, which puts its stack back and
; jumps to the top of its loop - is allowed that too.  This used to
; end the whole box whatever the program had asked for, which is how
; MS-DOS's COMMAND.COM, whose ^C handler is the whole of how it keeps
; its prompt, went down with the first one.
;
; So the call is abandoned the way vdm_abort abandons one - the kernel
; stack goes back to the box's loop - and then the guest is set up to
; make the INT 23h itself: its INT 21h frame is put back on its stack,
; where the stub found it, and an interrupt frame that returns to the
; ^C pad goes on top.  The pad is vdm_ccret.
;
; RETURNS when the ^C cannot be handed over - a critical error or a
; DPMI client or a driver's INIT has the context, or the call was not
; one the box's loop made - and the caller's INT 23h ends the program
; instead, through vdm_killprog.
;=====================================================================
vdm_ctrlc:
        mov     eax,dword ptr ds:[vdm_gframe]
        or      eax,eax
        jz      vcc_no
        cmp     eax,-1
        je      vcc_no                  ; asked for, never made: not a call
        cmp     byte ptr [crit_busy],0
        jne     vcc_no
        cmp     dword ptr [dl_depth],0
        jne     vcc_no
        ; A DPMI CLIENT'S OWN CALLS ARE NOT A GUEST'S, but a program a
        ; client started through 0300h is: it runs in the simulated
        ; interrupt's loop, a level deeper, and its ^C is its own.
        call    vdm_anchor
        jc      vcc_anchor
        cmp     dword ptr ds:[dpmi_rmact],0
        jne     vcc_no
        cmp     dword ptr ds:[dpmi_active],0
        jne     vcc_no
vcc_anchor:
        mov     [vcc_esp],eax
        mov     eax,dword ptr ds:[vdm_gframe]
        cmp     word ptr ds:[dvs_seg],0
        je      vcc_no

        ; The call goes where it stands.  What its JFT bracket aimed the
        ; standard handles at goes back first, from its own frame.
        mov     ebp,eax
        call    jft_post
        cli
        mov     esp,[vcc_esp]           ; the loop the program runs in
        mov     byte ptr ds:[DOS_INDOS],0       ; the box runs with DOS idle
        sti
        mov     dword ptr ds:[vdm_gframe],0

        ; The INT 21h frame, back on the guest's stack...
        mov     eax,dword ptr [vdm_ctx+V86C_FLAGS]
        call    vdm_cpush
        mov     eax,dword ptr [vdm_ctx+V86C_CS]
        call    vdm_cpush
        mov     eax,dword ptr [vdm_ctx+V86C_EIP]
        call    vdm_cpush

        ; ...where the handler's IRET will leave the stack, so the pad
        ; can tell an IRET from a RETF...
        mov     eax,dword ptr ds:[vdm_depth]
        mov     edx,dword ptr [vdm_ctx+V86C_SS]
        mov     dword ptr [vdm_ccss+eax*4],edx
        mov     edx,dword ptr [vdm_ctx+V86C_ESP]
        mov     dword ptr [vdm_ccsp+eax*4],edx

        ; ...and INT 23h, taken from the pad.
        movzx   eax,word ptr ds:[dvs_seg]
        mov     dword ptr [vdm_ctx+V86C_CS],eax
        mov     dword ptr [vdm_ctx+V86C_EIP],DVS_CCPAD
        mov     esi,OFFSET vdm_ctx
        mov     al,23h
        call    dword ptr ds:[IOS_V86INT]
        jmp     vdm_loop
vcc_no:
        ret

;---------------------------------------------------------------------
; vdm_ccret - the guest's INT 23h handler has come back, to the pad.
;
; Level with where it was called from: an IRET, or a RETF 2 - carry on.
; Anywhere else on that stack: a RETF, with the flags it was called
; with still on it, and the carry flag it came back with is the answer.
; That is DOS's own test, word for word (CNTCHAND in ctrlc.asm: any
; SP but the one it saved means "pop those flags").  On another stack
; altogether there is nothing to pop, and it is taken as a carry-on.
;
; CARRYING ON IS THE CALL AGAIN, with the registers the handler left:
; DOS runs whatever function is in AH when it comes back, and a handler
; is allowed to change it.  The frame it goes back through is the one
; vdm_ctrlc put back, so the stub's own path takes it from there.
;---------------------------------------------------------------------
vdm_ccret:
        mov     eax,dword ptr ds:[vdm_depth]
        mov     edx,dword ptr [vdm_ctx+V86C_SS]
        cmp     edx,dword ptr [vdm_ccss+eax*4]
        jne     vcr_again
        mov     edx,dword ptr [vdm_ctx+V86C_ESP]
        cmp     dx,word ptr [vdm_ccsp+eax*4]
        je      vcr_again
        call    vdm_cpop                ; the flags the RETF left
        test    dword ptr [vdm_ctx+V86C_FLAGS],FL_CF
        jz      vcr_again
        ; ENDED AS IF THE CALL HAD BEEN 4C00h: DOS makes that call itself,
        ; on the call's own frame (DOS4SRC dos\ctrlc.asm), so a program
        ; that is its own parent comes to its INT 22h with AX 4C00h and
        ; the SP of the call it was in (measured, KC61.TXT rounds 6 and
        ; 7).  They were the handler's AX and 6 less until 2026-12-24
        ; (AFTER-REVIEW item 61 KD30).
        call    vdm_ciret               ; the INT 21h frame vdm_ctrlc put back
        mov     word ptr [vdm_ctx+V86C_EAX],4C00h
        mov     eax,VDX_CTRLC
        jmp     vdm_killprog
vcr_again:
        jmp     vdm_s21

;=====================================================================
; vdm_killprog - end the running program, and only it, from wherever
;                the kernel is - or the child PSP that is current, alone
;                (vkp_kid).  EAX = how it ended: VDX_CTRLC or
;                VDX_CRITERR.
;
; DOS's ^C and Abort end the CURRENT process: its parent's 4Bh returns,
; 4Dh there says why, and the parent decides - COMMAND.COM asks
; whether to end the batch file.  This used to be vdm_abort, which ends
; every program in the box: a ^C in a program COMMAND.COM had started
; took COMMAND.COM with it.  At the top of the box the two are the
; same thing, and the box ends.
;
; The kernel stack goes back to the box's loop, for vdm_abort's reason:
; the call being abandoned is several frames deep, and none of them
; has a sensible value to return.
;=====================================================================
vdm_killprog:
        cmp     byte ptr ds:[irx_busy],0        ; see vdm_abend
        jne     irx_lost
        mov     dword ptr ds:[vdm_abrt],eax
        call    vdm_anchor
        jc      vkp_inner
        cli
        mov     esp,dword ptr ds:[vdm_esp]
        mov     byte ptr ds:[DOS_INDOS],0       ; the box runs idle; vdm_done
        sti                                     ; puts the shell's depth back
        call    crit_unwound
        mov     dword ptr ds:[vdm_gframe],0
        mov     dword ptr ds:[dpmi_rmact],0     ; a simulated interrupt in
                                                ; flight has gone with the stack
        mov     ax,word ptr [d32_map]           ; the standard handles are
        call    std_set                         ; CMD.EXE's between calls
                                                ; (0 and 1, or a bridge's)
        cmp     dword ptr ds:[dpmi_active],0
        je      vkp_kid
        call    dpmi_drop                       ; a DPMI client IS its program
        jmp     short vkp_v86
vkp_kid:
        ; A CHILD PSP CURRENT - 55h's, 4Bh AL=1's - ENDS ALONE, as 6.22
        ; ends the current PSP at a ^C a handler ends, an Abort and a
        ; divide overflow (DOS4SRC dos\ctrlc.asm: ctrlc_abort and HardErr
        ; go to $EXIT; measured, KC61.TXT round 5), and its parent goes
        ; on at the child's 0Ah (vdm_kidend).  Under a debugger that is
        ; the debugger.  Until 2026-12-24 the whole program ended
        ; (AFTER-REVIEW item 61 KD4, KD20, KQ17).
        movzx   edx,word ptr ds:[vdm_curpsp]
        call    vdm_kidnow
        jc      vkp_v86
        mov     dword ptr ds:[vdm_exit],0
        mov     eax,dword ptr ds:[vdm_abrt]
        mov     dword ptr ds:[vdm_extype],eax
        jmp     vdm_kidendt
vkp_v86:
        mov     dword ptr ds:[vdm_exit],0
        mov     eax,dword ptr ds:[vdm_abrt]
        mov     dword ptr ds:[vdm_extype],eax
        jmp     vdm_exitprog

; A CHILD A SIMULATED INTERRUPT STARTED - a DOS extender's spawn - ends
; into that interrupt's own loop, which goes on to finish the 4Bh the
; extender asked for.  Going to the box's loop instead threw away the
; simulated interrupt and the DPMI client with it, and the box ended.
vkp_inner:
        cli
        mov     esp,eax
        mov     byte ptr ds:[DOS_INDOS],0
        sti
        call    crit_unwound
        mov     dword ptr ds:[vdm_gframe],0
        mov     ax,word ptr [d32_map]
        call    std_set
        jmp     short vkp_v86

;---------------------------------------------------------------------
; vdm_anchor - EAX = the ESP of the loop the running program is in.
;              That is the box's (vdm_esp) - unless a simulated
;              interrupt is in flight and the program is deeper than the
;              level it was made from, in which case the program was
;              started inside it and runs in its loop (dpmi_rmesp), and
;              CF is set to say so.
;---------------------------------------------------------------------
vdm_anchor:
        mov     eax,dword ptr ds:[vdm_esp]
        cmp     dword ptr ds:[dpmi_rmact],0
        je      van_box
        push    edx
        mov     edx,dword ptr ds:[vdm_depth]
        cmp     edx,dword ptr ds:[dpmi_rmdepth]
        pop     edx
        jbe     van_box
        mov     eax,dword ptr ds:[dpmi_rmesp]
        stc
        ret
van_box:
        clc
        ret

vcc_esp     dd  0

;---------------------------------------------------------------------
; vdm_outer - flags as CMP would set them for "vdm_depth against the
;             level this run's outermost program is on": BE means that
;             program is the one ending, and the run ends with it.  The
;             level is vdm_base + 1, and vdm_base is 0 unless a box is
;             running on top of another (vdm_exec).  Preserves EAX.
;---------------------------------------------------------------------
vdm_outer:
        push    eax
        mov     eax,dword ptr ds:[vdm_base]
        inc     eax
        cmp     dword ptr ds:[vdm_depth],eax
        pop     eax
        ret

;---------------------------------------------------------------------
; vdm_termvecs - INT 22h, 23h and 24h back to what the ending program's
;                PSP saved.  Everything preserved.
; vdm_termvecsx - the same from the PSP at ESI, flat (vdm_kidend).
;---------------------------------------------------------------------
vdm_termvecs:
        pushad
        movzx   esi,word ptr ds:[vdm_pspseg]
        or      esi,esi
        jz      vtv_out
        shl     esi,4
        jmp     short vtv_go
vdm_termvecsx:
        pushad
vtv_go:
        mov     edx,[esi+RSP_TERM]
        mov     al,22h
        call    ivt_set
        mov     edx,[esi+RSP_CTRLC]
        mov     al,23h
        call    ivt_set
        mov     edx,[esi+RSP_CRITERR]
        mov     al,24h
        call    ivt_set
vtv_out:
        popad
        ret

;---------------------------------------------------------------------
; vdm_selfparent - CF clear if the program ending is its own parent,
;                  in which case it has been sent to its terminate
;                  address with its vectors put back, and BX:ES is that
;                  address, as 6.22 leaves it (measured with DS = ES =
;                  0040h, KC61.TXT round 7; AFTER-REVIEW item 61 KD30).
;                  Nothing else about it has changed.  See vdm_exitprog.
;                  The flags are 6.22's: its reset_return IRETs F202h,
;                  7202h on a 386, for every end (DOS4SRC dos\ctrlc.asm;
;                  measured, KC61.TXT round 6), as vdm_kidend.  They were
;                  0202h until 2026-12-24 (AFTER-REVIEW item 61 KD28).
;---------------------------------------------------------------------
vdm_selfparent:
        push    eax
        push    esi
        movzx   esi,word ptr ds:[vdm_pspseg]
        or      esi,esi
        jz      vsp_no
        mov     eax,esi
        shl     esi,4
        cmp     word ptr [esi+RSP_PARENT],ax
        jne     vsp_no
        call    vdm_termvecs
        mov     eax,[esi+RSP_TERM]
        mov     word ptr [vdm_ctx+V86C_EBX],ax  ; BX and ES too, as 6.22's
        movzx   esi,ax
        mov     dword ptr [vdm_ctx+V86C_EIP],esi
        shr     eax,16
        mov     dword ptr [vdm_ctx+V86C_CS],eax
        mov     dword ptr [vdm_ctx+V86C_ES],eax
        mov     dword ptr [vdm_ctx+V86C_FLAGS],EFL_IF OR V86_VFLAGS
        pop     esi
        pop     eax
        clc
        ret
vsp_no:
        pop     esi
        pop     eax
        stc
        ret

;=====================================================================
; vdm_abort - kill the whole box from outside, wherever it is.
;
; What is left for it is a ring-0 fault taken while a box is running
; (dos_fault, through vdm_abortc).  ^C and Abort used to come here too
; and now go to vdm_killprog, which ends the one program they belong
; to - and ^C goes to the guest's own INT 23h first (vdm_ctrlc), which
; is what "a guest that hooked INT 23h does not get to see the ^C", the
; gap this comment used to document, was asking for.
;
; The mechanism is the same longjmp: the fault arrives as 32-bit code
; running deep inside something, there is no sensible value for any of
; it to return, so the kernel stack goes back to what it was when
; vdm_run started and the ordinary exit path runs from there, closing
; handles and giving memory back exactly as a 4Ch would have.  It is
; the same manoeuvre COMMAND makes with cmd_gohome, and for the same
; reason - the thing being abandoned is not the caller of this code,
; it is the code itself.
;=====================================================================
; vdm_abortc - the same thing for a killer that is not a ^C.  EAX = the
;              VDX_ code 4Dh is to report.  dos_fault uses it: a ring-0
;              fault taken while a box is running ends the box, and the
;              alternative - terminating "the current program" - reloads
;              the interpreter, because a 16-bit EXEC has no depth.
;=====================================================================
vdm_abortc:
        mov     dword ptr ds:[vdm_abrt],eax
        jmp     short vdm_abort0
vdm_abort:
        mov     dword ptr ds:[vdm_abrt],VDX_CTRLC
vdm_abort0:
        cli
        mov     esp,dword ptr ds:[vdm_esp]
        mov     eax,dword ptr ds:[vdm_indos]    ; the depth vdm_run was at
        mov     byte ptr ds:[DOS_INDOS],al
        sti
        mov     dword ptr ds:[vdm_exit],0
        mov     eax,dword ptr ds:[vdm_abrt]
        mov     dword ptr ds:[vdm_extype],eax

        ; ^C KILLS THE WHOLE BOX, not the innermost program.  A guest
        ; three EXECs deep is still one thing the user started and one
        ; thing they are trying to stop, and leaving the parents
        ; running would hand control back to a program that thinks its
        ; child returned normally.  So unwind the lot, innermost first,
        ; which is the order that frees the memory in.
va_level:
        call    vdm_outer
        jbe     vdm_done
        call    vdm_cleanup
        call    vdm_pop
        jmp     short va_level
        ; fall through into vdm_done for the outermost

;=====================================================================
; vdm_done - the last program in the box has finished.  Sweep it up,
;            put the shell's identity back, and return to whoever
;            called vdm_run.
;=====================================================================
vdm_done:
        ; FIRST, before anything that can fail: the VM is over.  The
        ; sweep below flushes the guest's files, a flush can raise a
        ; critical error, and Abort at that prompt comes back here -
        ; which with the flag still set would be a loop rather than an
        ; exit.
        mov     dword ptr ds:[vdm_busy],0
        mov     byte ptr ds:[GV_BOX1B],GVB_NONE ; and no Break owed to it

        ; AND NO SIMULATED INTERRUPT IS STILL IN FLIGHT, whatever the
        ; flag says.  dpmi_simint sets it and dpmi_rmdone clears it,
        ; which covers every case where the guest comes back - but a
        ; guest CAN end without coming back: an INT 24h handler that
        ; answers by calling 4Ch, or a ^C during an idle hook.  The
        ; flag would then be left standing and refuse every simulated
        ; interrupt in every box after this one, for the lifetime of
        ; the machine.  The box is over; nothing can still be in it.
        mov     dword ptr ds:[dpmi_rmact],0
        ; AND A DPMI CLIENT THAT WENT RESIDENT (vdm_rmleave) GOES WITH
        ; ITS BOX: there is one descriptor table, and the next box's
        ; client wants it.  So does every client put aside under it
        ; (dpmi_nest): each drop gives the one before back, until none.
vd_dpmi:
        cmp     dword ptr ds:[dpmi_active],0
        je      vd_nodpmi
        call    dpmi_drop
        jmp     short vd_dpmi
vd_nodpmi:
        mov     byte ptr ds:[dpmi_unnested],0   ; the box is over: no loop
                                                ; to go on in
        mov     dword ptr ds:[vdm_gframe],0     ; nor any call a ^C could find

        ; AND THE STANDARD HANDLES ARE CMD.EXE'S AGAIN.  A guest's
        ; character call aims std_in and std_out at its own 0 and 1 for
        ; as long as the call lasts (JFT.INC) - and a ^C in the middle
        ; of one leaves through here without ever finishing it.  The
        ; 32-bit program's 0 and 1, that is: slots 0 and 1, or the DOS
        ; program's slots if a DOS program started it (d32_map).
        mov     ax,word ptr [d32_map]
        call    std_set

        call    vdm_cleanup
        call    vdm_pop                 ; the frame vdm_exec pushed: cur_own
                                        ; and dta_ptr go back to the 32-bit
                                        ; program that started the box
IFDEF EXIT_TRACE
        cmp     byte ptr ds:[GV_PARK + GVP_XT],0
        je      vd_noxt                 ; the box WIN.COM ran in is over
        XTMARK32 68,054h                ; 'T'
vd_noxt:
ENDIF
        cmp     dword ptr ds:[vdm_depth],0
        jne     vd_outer                ; ...and a box underneath keeps its
        mov     word ptr ds:[vdm_pspseg],0      ; guest's PSP - see vdm_exec
        mov     word ptr ds:[vdm_envseg],0
vd_outer:
        mov     eax,dword ptr ds:[vdm_indos]    ; the shell's 4Bh is still
        mov     byte ptr ds:[DOS_INDOS],al      ; open and about to return
        popad
        ret

;=====================================================================
; vdm_cleanup - give back everything the running program owns.
;
; Called for one level at a time, so it works on the singletons and
; the caller pops afterwards.  A program that went resident owns its
; memory still and is skipped entirely - see vdm_stay.
;=====================================================================
vdm_cleanup:
        pushad
        call    win_latesay             ; a refusal of Windows' start that
                                        ; waits for a text screen (WINDOWS.INC)
        ; AN ABORT ASKED IN HERE IS A FAIL (cr_answered): the program is
        ; ending already, and the sweep has to finish.
        mov     byte ptr [crit_exiting],1
        ; INT 22h, 23h and 24h go back to what the program's PSP saved,
        ; which is what they were when it started - DOS does this on
        ; every way out, a TSR's included.  This did not, so a program
        ; that hooked INT 24h and ended left the vector pointing into
        ; memory that had just been freed, and its parent's next disk
        ; error jumped there.
        call    vdm_termvecs

        ; vdm_resident and NOT vdm_extype, which is a different thing
        ; wearing the same value.  vdm_extype is a REPORT - it is what
        ; the next 4Dh will say - and it survives until somebody reads
        ; it, so a child that went resident leaves VDX_RESIDENT sitting
        ; there while its parent runs on.  Deciding whether to free a
        ; program's memory out of that field means the parent's own
        ; exit skips the sweep and leaks everything it had.
        cmp     dword ptr ds:[vdm_resident],0
        jne     vt_staying

        ; Its mouse handlers, and its cursor if it reset the driver and
        ; left it showing - a TSR's stay, which is why this is below the
        ; test and not above it.
        movzx   eax,word ptr ds:[vdm_pspseg]
        or      eax,MSTOK_BOX
        call    dword ptr ds:[IOS_MSEXIT]

        ; The stubs of a block of upper memory that goes with it, or has
        ; gone without 49h, retired first (DEVLOAD.INC, dl_hisweep): each
        ; vector at one goes back to what it was before, and the test
        ; below then sees where that points.
        movzx   edx,word ptr ds:[vdm_pspseg]
        call    dl_hisweep

        ; Its other interrupt vectors, where they point into memory that
        ; goes with it.  Before the files: closing one can raise a disk
        ; error, whose handler runs in the box and takes the box's
        ; interrupts while it does.  And the XMS entry, where a hook it
        ; left jumps into the same memory (XMS.INC).
        call    vdm_ivtback
        call    xms_hookback

        ; A child PSP 55h made and left current goes with it, handles
        ; and memory, up to its own PSP (vdm_kidsweep); one left behind
        ; by 50h lets its handles go (vdm_kidleft).
        call    vdm_kidsweep
        call    vdm_kidleft

        ; Its handle table first: every entry let go, and a file nobody
        ; else's table names is closed with it (JFT.INC).  59h then
        ; says what MS-DOS's sweep leaves it saying (jft_end).
        call    jft_end

        ; Then what the guest left open outside that table - an FCB's
        ; file has no handle - and take back what it kept.  NOT a slot
        ; some other table still names: a child's handle inherited by a
        ; TSR it started belongs to the TSR now, as it did in DOS.
        mov     esi,OFFSET sft_tbl + 3 * SFT_LEN
        mov     ecx,MAX_HANDLES - 3
        mov     edx,[cur_own]
        mov     ebx,3                   ; the slot ESI is
vt_sweep:
        test    dword ptr [esi+SFT_FLAGS],SFTF_INUSE
        jz      vt_next
        cmp     [esi+SFT_OWNER],edx
        jne     vt_next
        cmp     byte ptr [jft_ref+ebx],0
        jne     vt_next
        push    ebx
        push    edx
        call    sft_close
        pop     edx
        pop     ebx
vt_next:
        add     esi,SFT_LEN
        inc     ebx
        loop    vt_sweep
        call    find_freeown            ; its open 714Eh searches too

        ; NOT its locks (no share_relown, which fn4C calls for a 32-bit
        ; program).  A lock it took through a handle it inherited stays
        ; until the file is closed, as on MS-DOS 6.22 with SHARE.EXE:
        ; there the parent is refused the range after the child ends
        ; (measured, 2026-12-21).  A lock through a handle of its own
        ; goes when that file is closed, above.  A share's locks are
        ; the server's, and those go at ND_ENDED.

        ; The environment goes with it: it was handed to the PSP when
        ; the PSP was built, so one sweep takes both.
        movzx   eax,word ptr ds:[vdm_pspseg]
        or      eax,eax
        jz      vt_nomem
        call    lm_freeown
vt_nomem:

        ; What it hooked into upper memory that stays - a block it moved
        ; itself into and gave to itself or to DOS - through a stub, as
        ; for a program that stays with 31h (vdm_hiend).  Once its own
        ; memory has gone, so that what is left is what stays.
        call    vdm_hiend

        ; And the extended memory it took through XMS, which lives in
        ; the 32-bit arena and would otherwise be the one kind of
        ; memory a DOS box could leak: fn4C sweeps the arena for a D32
        ; program, and a guest never goes through fn4C.
        mov     eax,[cur_own]
        call    arena_freeown
        call    xms_relown
        call    ems_relown              ; AFTER arena_freeown, which has
                                        ; already taken the pages: this
                                        ; drops the windows and the rows
                                        ; and deliberately frees nothing
        mov     eax,[cur_own]           ; and the drivers that keep things
        call    nd_progend              ; for a program (NDLOAD.INC)
        jmp     short vt_resident
vt_staying:
        call    vdm_kidkeep             ; its children's handles stay too
vt_resident:
        ; AND WHAT IT WROTE IS ON THE DISK, as fn4C makes sure of for a
        ; D32 program - and a guest never goes through fn4C, so until
        ; this line a DOS program that wrote a file and exited had only
        ; written it into the cache, and a program after it that hung
        ; or was switched off took the file with it.  After the handle
        ; sweep, for fn4C's reason: closing is what writes a file's
        ; length and its directory entry.  A program going resident
        ; comes here too, and is committed as well - it has ended as
        ; far as anybody waiting for its output is concerned.
        call    dos_commit
        mov     byte ptr [crit_exiting],0
        popad
        ret

;=====================================================================
; vdm_ivtback - the ending program's vectors that would point into
;               nothing once it has gone, back to what they were when it
;               started (vdm_ivtkeep).  Everything preserved.
;
; A PROGRAM THE KERNEL ENDS NEVER UNHOOKS ANYTHING.  A fault, a HLT with
; interrupts off, a ^C or an Abort ends it wherever it is, and the
; vector table is the machine's, not the box's.  Wolfenstein, ended by
; a fault, left INT 08h on its own handler in memory the sweep had just
; freed, and the timer went on being delivered there - by the next
; program's box, and at the native prompt by the interrupt excursions
; (IRQX.INC) - until whatever was loaded there next ran instead.
;
; THE RULE IS ONE TEST, AND IT IS NOT "WHO ENDED IT".  A vector is put
; back if the program changed it - it differs from the copy taken when
; the program started - and it now points at something that is going
; with the program or has gone already (vdm_ivtdead).  Every way out
; that frees the memory comes here, a 4Ch included: a program that ends
; normally and leaves a vector hooked has made the same hole, and
; MS-DOS would have fallen into it.  A program that cleaned up after
; itself has nothing to put back, and the test never fires for it.
;
; WHAT IT DOES NOT TOUCH: a vector into memory that stays - a TSR's
; (this is not reached for 31h), a resident driver's, a block the
; program gave to its parent - or into the ROM, the kernel's stubs or
; anything else that is not the arena.  And not the vectors whose
; handlers are only somewhere ELSE in a chain: a resident program that
; chained to the ending one still jumps to it, and nothing in DOS
; records that link to be mended.
;
; All 256, not only the sixteen interrupt lines: INT 00h and 1Ch, which
; compilers' start-up code and games hook, and INT 1Eh and 43h, which
; are tables the BIOS reads, fail the same way.  At most a handful
; differ, and only those are looked up in the arena.
;=====================================================================
vdm_ivtback:
        pushad
        call    vdm_ivtcopy                     ; this level's copy, as
        jc      vvb_out                         ; vdm_ivtkeep took it
        mov     esi,eax
        xor     ecx,ecx                         ; the vector
vvb_one:
        mov     edx,dword ptr ds:[ecx*4]
        cmp     edx,dword ptr [esi+ecx*4]
        je      vvb_next                        ; as it started: not ours to
        call    vdm_ivtdead                     ; touch
        jc      vvb_next
        mov     edx,dword ptr [esi+ecx*4]
        mov     al,cl
        call    ivt_set                         ; through the null trap's
vvb_next:                                       ; door, as 25h is
        inc     ecx
        cmp     ecx,256
        jb      vvb_one
vvb_out:
        popad
        ret

;---------------------------------------------------------------------
; vdm_ivtdead - EDX = a real-mode far pointer.  CF clear if what it
;               points at goes with the program that is ending, or has
;               gone already:
;
;   a block of the arena, conventional or upper, that is free or that
;   vdm_pspseg owns - which is what vdm_cleanup's sweep frees, block
;   for block (lm_freeown)
;
;   a DPMI callback's landing pad that no client holds: dpmi_drop has
;   let the client's go by now, and a vector it pointed at one comes
;   to a HLT that answers nobody
;
; Everything preserved.  The arena's block is lm_blkat's (LOWMEM.INC),
; which walks on into upper memory when the chains are not linked.
;---------------------------------------------------------------------
vdm_ivtdead:
        pushad
        mov     eax,edx
        shr     eax,16                          ; the segment
        movzx   ebx,word ptr ds:[dpmi_cbseg]
        or      ebx,ebx
        jz      vvd_arena
        cmp     eax,ebx
        jne     vvd_arena
        movzx   eax,dx
        cmp     eax,DPMI_MAXCB * DPMICB_SLOT    ; past the slots the paragraph
        jae     vvd_live                        ; is the host's, and stays
        test    al,DPMICB_SLOT - 1              ; a slot's RETF, not its entry
        jnz     vvd_live
        call    dpmi_cbfind                     ; CF: nobody holds it (it
        jc      vvd_dead                        ; halves EAX on the way)
        jmp     vvd_live

vvd_arena:
        shl     eax,4
        movzx   ebx,dx
        add     ebx,eax                         ; flat; past 1MB is the HMA,
        call    lm_blkat                        ; which is not the arena
        jc      vvd_live
        mov     ax,word ptr [esi+RMCB_OWN]
        or      ax,ax
        jz      vvd_dead                        ; free already
        cmp     ax,word ptr ds:[vdm_pspseg]
        jne     vvd_live                        ; somebody else's
vvd_dead:
        popad
        clc
        ret
vvd_live:
        popad
        stc
        ret

;=====================================================================
; vdm_exec - run a 16-bit program.  This is what 4Bh calls when the
;            file it was pointed at turns out not to be one of ours.
;
;   EDX -> ASCIIZ path
;   ESI -> the command tail, DOS format (length, text, 0Dh), 0 for none
;   EDI -> the environment strings, flat, 0 for none
;
; CF set if it could not be loaded, with the reason in [vdm_err]; the
; guest's exit code is in [vdm_exit] either way.
;
; Note what this DOES NOT do that the 32-bit path has to: no parking,
; no depth counting, no stack switch.  A DOS box lives below 1MB, so
; loading one disturbs nothing above it, and the caller is still
; standing exactly where it was when the guest terminates.  Nesting a
; VM inside a VM is the case that is refused, and it is refused at the
; guest's own 4Bh.
;=====================================================================
vdm_exec:
        cmp     dword ptr ds:[vdm_busy],0
        jne     ve_busy

        ; A BOX MAY BE WAITING UNDERNEATH THIS ONE.  A 32-bit program a
        ; DOS program started (vdm_d32) runs with vdm_busy clear and the
        ; box it came from suspended in its 4Bh - and when THAT program
        ; runs a DOS program, the new one goes on top of the same box, a
        ; level deeper, with the suspended guest's state pushed like any
        ; parent's.  The anchors a run keeps in globals - where to unwind
        ; to, the InDOS depth, and the level its outermost program is on
        ; - are this run's now and the outer run's again afterwards.
        ;
        ; THE PUSH COMES BEFORE THE LOAD, because the load writes the new
        ; program's context and PSP over the live ones.  It used to come
        ; after it, in vdm_run, which was harmless while "the live ones"
        ; were only ever a finished box's leftovers.
        push    dword ptr ds:[vdm_base]
        push    dword ptr ds:[vdm_esp]
        push    dword ptr ds:[vdm_indos]
        mov     eax,dword ptr ds:[vdm_depth]
        mov     dword ptr ds:[vdm_base],eax
        call    vdm_push                        ; the frame whoever is live
        jc      ve_full                         ; goes back to at the end
        mov     dword ptr ds:[vdm_tailp],esi
        mov     dword ptr ds:[vdm_envp],edi
        mov     word ptr ds:[vdm_parpsp],0      ; started by a 32-bit
                                                ; program, which has no PSP
                                                ; a real-mode program could
                                                ; be pointed at
        call    vdm_load
        jc      ve_undo
        call    vdm_run
        pop     dword ptr ds:[vdm_indos]
        pop     dword ptr ds:[vdm_esp]
        pop     dword ptr ds:[vdm_base]
        clc
        ret
ve_undo:
        call    vdm_pop
        jmp     short ve_back
ve_full:
        mov     word ptr ds:[vdm_err],ERR_NOMEM
ve_back:
        pop     dword ptr ds:[vdm_indos]
        pop     dword ptr ds:[vdm_esp]
        pop     dword ptr ds:[vdm_base]
ve_out:
        stc
        ret
ve_busy:
        ; One BOX at a time, which is a different statement from one
        ; program at a time: a guest's own 4Bh nests inside the box it
        ; is already in, and never comes through here.  What this
        ; refuses is a second box started from outside, which would
        ; take over vdm_esp and leave the first one with no way home.
        mov     word ptr ds:[vdm_err],ERR_NOMEM
        stc
        ret

;=====================================================================
; vdm_selftest - run the two guests off the boot disk: a flat .COM and
;                a relocated .EXE.  Both, because they exercise almost
;                disjoint halves of the loader.
;
; NOT called vdm_test: that is the name of the build define, and wasm
; symbols are case-insensitive, so the label collides with it and the
; error you get is "unexpected colon" on the label itself.
;=====================================================================
vdm_selftest:
        pushad
        mov     esi,OFFSET msgVdmStart
        call    dword ptr ds:[IOS_CONSTR]
        mov     edx,OFFSET vdm_hello
        call    vst_one

        mov     esi,OFFSET msgVdmStartX
        call    dword ptr ds:[IOS_CONSTR]
        mov     edx,OFFSET vdm_hellox
        call    vst_one

        mov     esi,OFFSET msgVdmKey
        call    dword ptr ds:[IOS_CONSTR]
        call    dword ptr ds:[IOS_CONIN]
        popad
        ret

vst_one:
        xor     esi,esi                 ; no tail and no environment: this
        xor     edi,edi                 ; runs before there is a shell to
        call    vdm_exec                ; have either
        jc      vst_bad
        mov     esi,OFFSET msgVdmDone
        call    dword ptr ds:[IOS_CONSTR]
        ret
vst_bad:
        mov     esi,OFFSET msgVdmNo
        call    dword ptr ds:[IOS_CONSTR]
        ret

;=====================================================================
; vdm_flags - AL = the function (AH of the guest's call).
;             BL = which of its registers hold segment:offset pointers
;             that have to be flattened before the kernel sees them.
;
; The table below stops at 62h because the kernel's own dispatch table
; does, and for a long time this code indexed it with AH regardless -
; so every call ABOVE 62h read a byte from beyond the end of it and
; used whatever it found as pointer flags.  The families up there are
; not decorative: 71h is the whole long-filename API, 73h is FAT32
; free space, F0h and F1h are the kernel's own.  A stray P_DX in that
; garbage turns a drive number into a megabyte-wide address, and a
; stray zero where a pointer was needed hands the kernel an offset
; with no segment.  It was found by a console test whose cursor call
; came back with the cursor somewhere else entirely.
;
; Those families also cannot be described by AH alone: 71h/47h takes a
; DRIVE in DL and a buffer in DS:SI, while 71h/4Eh takes a path in
; DS:DX - the same AH, opposite meanings.  So they get a second table,
; keyed on the subfunction, and everything not in it converts nothing.
;=====================================================================
; AL = the function (the caller's AH), AH = the subfunction (its AL).
; Both are passed in rather than read out of vdm_ctx, because the DPMI
; bridge asks the same question about a protected-mode client and its
; registers are in an interrupt frame, not in a V86 context.
vdm_flags:
        push    ecx
        push    esi
        mov     cl,ah                           ; the subfunction, kept
        movzx   ebx,al
        ; 0Ch IS THE ONE CALL BELOW THE TABLE'S TOP WHOSE POINTER DEPENDS
        ; ON ITS AL: 0C0Ah flushes the keyboard and then reads a line
        ; into DS:DX, as 0Ah does, and every other 0Ch has no pointer at
        ; all - so a DX full of whatever must not be flattened for them.
        cmp     bl,0Ch
        jne     vpf_ioctl
        xor     bl,bl
        cmp     cl,0Ah
        jne     vpf_out
        mov     bl,P_DX
        jmp     short vpf_out
        ; ...AND 44h IS THE OTHER.  02h, 03h and 0Ch hand a loaded
        ; driver a buffer in DS:DX; 00h and 01h carry a device word in
        ; DX, and the drive calls a drive in BL, neither of them an
        ; address (2026-10-06, when the first three reached a driver).
        ; 0Dh's block is in DS:DX too, with the drive in BL.
vpf_ioctl:
        cmp     bl,44h
        jne     vpf_table
        xor     bl,bl
        cmp     cl,02h
        je      vpf_iodx
        cmp     cl,03h
        je      vpf_iodx
        cmp     cl,0Dh
        je      vpf_iodx
        cmp     cl,0Ch
        jne     vpf_out
vpf_iodx:
        mov     bl,P_DX
        jmp     short vpf_out
vpf_table:
        cmp     bl,I21_MAXFN
        jae     vpf_family
        mov     bl,byte ptr [vdm_ptrtab+ebx]
        jmp     short vpf_out

vpf_family:
        mov     esi,OFFSET vdm_subptr
vpf_scan:
        mov     bl,[esi]
        or      bl,bl
        jz      vpf_none
        cmp     bl,al
        jne     vpf_next
        cmp     byte ptr [esi+1],cl
        je      vpf_hit
vpf_next:
        add     esi,3
        jmp     short vpf_scan
vpf_hit:
        mov     bl,[esi+2]
        jmp     short vpf_out
vpf_none:
        xor     bl,bl
vpf_out:
        pop     esi
        pop     ecx
        ret
_DOS    ENDS
_DDATA  SEGMENT

;--- AH, AL, and what is a pointer in that particular pair -----------
; The terminator is a zero AH, which is safe: function 0 is below
; I21_MAXFN and never reaches this table.
vdm_subptr:
        db  71h,  39h,  P_DX            ; MkDir
        db  71h,  3Ah,  P_DX            ; RmDir
        db  71h,  3Bh,  P_DX            ; ChDir
        db  71h,  41h,  P_DX            ; Delete
        db  71h,  43h,  P_DX            ; Get/Set attributes
        db  71h,  47h,  P_SI            ; GetCurDir - DL is a DRIVE here,
                                        ; and flattening it would make a
                                        ; drive number out of a segment
        db  71h,  4Eh,  P_DX+P_DI       ; FindFirst: path in, record out
        db  71h,  4Fh,  P_DI            ; FindNext
        db  71h,  56h,  P_DX+P_DI       ; Rename
        db  71h,  60h,  P_SI+P_DI       ; TrueName
        db  71h,  6Ch,  P_SI            ; extended open
        db  71h, 0A0h,  P_DX+P_DI       ; volume information
                                        ; A1h - FindClose - is BX only
        db  73h,  02h,  P_DI            ; get DPB: DL is a DRIVE, as DOS 7
                                        ; has it - the block is the pointer
        db  73h,  03h,  P_DX+P_DI       ; free space, the FAT32 form: this
                                        ; one DOES name its drive by a path
        db  73h,  04h,  P_DI            ; set DPB: a drive in DL again
        db  73h,  05h,  P_BX+P_BXD      ; absolute I/O - and the pointer
                                        ; INSIDE the packet is the one thing
                                        ; here that no table can convert.
                                        ; f7305 does it, and is the only
                                        ; handler in the kernel that has to
                                        ; know what kind of caller it has
        db  0F1h, 03h,  P_DX            ; the interpreter's own path
        db  0F1h, 06h,  P_DI            ; the volume table
        db  0F1h, 08h,  P_DI            ; and one block of the arena
        db  0F1h, 0Bh,  P_DX            ; the program to run parked
        db  0F1h, 0Ch,  P_DI            ; one physical disk's description
        db  0F1h, 0Dh,  P_DI            ; and its raw sectors, read...
        db  0F1h, 0Eh,  P_DI            ; ...and written.  P_DI ALONE: EBX
                                        ; is an LBA in both of those and
                                        ; flattening it would add a slot base
                                        ; to a sector number
        db  0F1h, 0Fh,  P_DX            ; the image file to mount.  NOT BX:
                                        ; BL is a drive letter and BH a flag,
                                        ; which is the same trap as 0Dh's LBA
                                        ; and 71h/47h's drive number - a
                                        ; NUMBER in a register a table might
                                        ; otherwise assume is an address
                                        ; (10h needs no row: BL, BH and EDX
                                        ; are all numbers.  2Bh's pointers
                                        ; depend on its function, and
                                        ; r3_pflags answers it by hand)
        db  0F1h, 11h,  P_DI            ; the mount report's buffer
        db  0F1h, 15h,  P_DI            ; and the probe log's.  14h has no
                                        ; row: a drive, a track and a head
                                        ; are all numbers
        db  0F1h, 16h,  P_DI            ; the cache's status record - for
                                        ; CCF_STATUS only; the other three
                                        ; carry numbers, and r3_pflags
                                        ; answers this one by hand so that
                                        ; a stray EDI on one of them is not
                                        ; refused as a bad pointer
        db  0F1h, 17h,  P_DI            ; one CD-ROM drive's record
        db  0F1h, 19h,  P_DX            ; a file to delete and not keep
                                        ; (18h carries nothing)
        db  0F1h, 1Ch,  P_DI            ; a SCSI adapter's, or a device's
        db  0F1h, 24h,  P_DI            ; a USB controller's, a device's, a
                                        ; unit's model - r3_pflags leaves
                                        ; USBF_PROBE's EDI alone by hand
        db  0F1h, 2Ah,  P_DI            ; the AHCI report's buffer
        db  0F1h, 2Ch,  P_DI            ; the code page's Unicode table.
                                        ; 2Dh has no row: it answers in
                                        ; registers
        db  0F1h, 21h,  P_SI            ; the registers a BIOS call is given
                                        ; and gives back.  20h's pointer
                                        ; depends on its function, so
                                        ; r3_pflags answers that one by hand
        db  0F0h, 04h,  P_SI           ; cells onto the screen - EBX is a
                                        ; CELL NUMBER, not a pointer
        db  0F0h, 05h,  P_DI            ; and back off it
                                        ; F0h's other calls convert nothing:
                                        ; DX is a row and a column, or the
                                        ; shift state
        db  0

;=====================================================================
; Which register holds a pointer, for each DOS function.
;
; THE FCB ROWS WENT IN WITH THE FCB API and every one of them is a
; DS:DX - an FCB is always addressed that way, which is the one mercy
; of an API designed before anybody had thought about parameter
; conventions.  29h is the exception and could not be otherwise: it
; reads a string through DS:SI and writes the FCB through ES:DI, so it
; is the only call here with two pointers in different segments.
;
; 00h to 6Ah, which is exactly the range of the kernel's own dispatch
; table - vdm_flags bounds-checks against the same constant, and
; anything above it is the business of vdm_subptr.
;
; THE TWO MUST BE EXTENDED TOGETHER.  v0.27 found this table being
; indexed past its end for every call above 62h, which is a read of
; whatever data follows it interpreted as "which register is a
; pointer" - so a guest's INT 21h could have a register flattened that
; was never an address.  The bound is one constant for exactly that
; reason, and a new function at the top of the dispatch table needs a
; row here in the same commit.
;=====================================================================
vdm_ptrtab:
        ;    0     1     2     3     4     5     6     7
        ;    8     9     A     B     C     D     E     F
        db  0,    0,    0,    0,    0,    0,    0,    0       ; 00-07
        db  0,    P_DX, P_DX, 0,    0,    0,    0,    P_DX    ; 08-0F
        db  P_DX, P_DX, P_DX, P_DX, P_DX, P_DX, P_DX, P_DX    ; 10-17
        db  0,    0,    P_DX, 0,    0,    0,    0,    0       ; 18-1F
        db  0,    P_DX, P_DX, P_DX, P_DX, 0,    0,    P_DX    ; 20-27
        db  P_DX, P_SI+P_DI,  0,    0,    0,    0,    0,    0 ; 28-2F
                                                              ; 29h: the text
                                                              ; in DS:SI, the
                                                              ; FCB in ES:DI
        db  0,    0,    0,    0,    0,    0,    0,    0       ; 30-37
        db  0,    P_DX, P_DX, P_DX, P_DX, P_DX, 0,    P_DX    ; 38-3F
        db  P_DX, P_DX, 0,    P_DX, 0,    0,    0,    P_SI    ; 40-47
        db  0,    0,    0,    P_DX+P_BX,  0,    0,    P_DX, 0 ; 48-4F
        db  0,    0,    0,    0,    0,    0,    P_DX+P_DI, 0  ; 50-57
        db  0,    0,    P_DX, P_DX, 0,    0,    0,    0       ; 58-5F
        db  P_SI+P_DI,  0,    0,    0,    0,    0,    0,    0 ; 60-67
        ; 65h is 0 here and handled by vdm_country's neighbour instead:
        ; its subfunctions disagree about which register is a pointer,
        ; which is the one thing a table keyed on AH alone cannot say.
        db  0,    P_DX, 0,    0,    P_SI                      ; 68-6C
                                                              ; 69h: the serial
                                                              ; block, DS:DX
                                                              ; 6Ch: the path,
                                                              ; as 716Ch takes it

; The other half of the invariant I21_MAXFN states.  vdm_flags indexes
; this with the same AH the kernel dispatches on, so a table shorter
; than the constant reads pointer flags out of whatever follows - the
; exact failure the comment above describes, and one that shows up as
; a wrong address rather than as a crash.
IF ($ - vdm_ptrtab) NE I21_MAXFN
        .ERR    <vdm_ptrtab does not cover 00h..I21_MAXFN-1>
ENDIF

;=====================================================================
; Data
;=====================================================================
vdm_p29     db  0                       ; this call was 21h/29h
vdm_inexc   db  0                       ; a driver excursion's INT 21h is
                                        ; being served by the box's handlers:
                                        ; vdm_loop goes back to dl_excur
            db  0,0,0
k21_eax     dd  0
k21_ebx     dd  0
k21_ecx     dd  0
k21_edx     dd  0
k21_esi     dd  0
k21_edi     dd  0
k21_flg     dd  0

vdm_hdl     dd  0
vdm_exit    dd  0                       ; the last program's exit code...
vdm_extype  dd  0                       ; ...and how it ended, for 4Dh
vdm_abrt    dd  0                       ; which of those an abort is to be
vdm_indos   dd  0                       ; the InDOS depth vdm_run started at
vdm_busy    dd  0                       ; a VM is running: ^C, a critical
                                        ; error and 4Ch all mean the guest
vdm_depth   dd  0                       ; programs live in the box, 0 = none
vdm_base    dd  0                       ; the level this run began above: 0,
                                        ; or an outer box's depth - vdm_exec
vdm_resident dd 0                       ; the level now exiting kept its
                                        ; memory - see vdm_cleanup
vdm_esp     dd  0                       ; where vdm_abort unwinds to
vdm_gframe  dd  0                       ; the k21 frame of the guest call the
                                        ; box's loop has open, for vdm_ctrlc:
                                        ; -1 while vdm_do21 asks k21u for it
vdm_ccss    dd  (VDM_MAXNEST + 1) dup(0)    ; where each level's INT 23h
vdm_ccsp    dd  (VDM_MAXNEST + 1) dup(0)    ; handler was called from
dvs_seg     dw  0                       ; the DOS vector stubs - vdm_stubs
            dw  0
vdm_tailp   dd  0                       ; the caller's command tail
vdm_envp    dd  0                       ; and its environment, flat
vdm_pathp   dd  0                       ; the program's path, as given
vdm_envstr  dd  0                       ; bytes of environment strings

; The bridge (vdm_d32): a 32-bit program's 0-2 are the slots d32_map
; says - themselves, but while a DOS program has started it.  d32_map
; and d32_live are one dword, and so is d32_org, for the swap record.
d32_own     dd  0                       ; the DOS program's owner id
d32_map     db  0, 1, 2                 ; the slots 0-2 are
d32_live    db  0                       ; nonzero while a bridge runs
d32_org     db  0FFh, 0FFh, 0FFh        ; the slots the DOS program's 0-2
            db  0FFh                    ; named at the start, FFh for none

; A guest's 4Bh, taken out of its memory before the load can move
; anything.  One set is enough: a load runs to completion before the
; program it loaded can start one of its own.
vdm_ctail   dd  0
vdm_cenv    dd  0
vdm_cfcb1   dd  0
vdm_cfcb2   dd  0

; vdm_cfput's map: bit n set for each function n that MS-DOS 6.22 hands
; back with the caller's carry (vdm_result).  Past it, the answer's.
vdm_cfkeep  dd  0FFFFFFFFh              ; 00h-1Fh
            dd  000FFFFFFh              ; 20h-37h
            dd  0003F0000h              ; 50h-55h
            dd  000000816h              ; 61h, 62h, 64h, 6Bh

; vdm_dos_go's map of the calls 6.22 has in its table and does nothing
; in: AL 0 and the rest as it came.  Bit n for function n, all 256 that
; i21_none can let by.  A DPMI client's are answered by it too (DPMI.INC,
; dpmi_pre21).
vdm_idlefn  dd  061000000h              ; 18h, 1Dh, 1Eh
            dd  000000001h              ; 20h
            dd  0, 000000802h           ; 61h, 6Bh
            dd  0, 0, 0, 0

; The frame MS-DOS leaves on the caller's stack at an INT 21h, from SP
; up (DOS4SRC dos\disp.asm, save_world, under the INT's own three): the
; vdm_ctx field of each word (vdm_childpsp, vdm_frameback).
vdm_frame   db  V86C_EAX, V86C_EBX, V86C_ECX, V86C_EDX, V86C_ESI
            db  V86C_EDI, V86C_EBP, V86C_DS, V86C_ES
            db  V86C_EIP, V86C_CS, V86C_FLAGS
.ERRNZ  ($ - vdm_frame) - VDM_FRAMEN, <vdm_frame is not VDM_FRAMEN words>

vdm_err     dw  ERR_NOFILE              ; why the last load failed
vdm_fcbax   dw  0                       ; the two FCB codes, guest AX
vdm_pspseg  dw  0
vdm_lolseg  dw  0                       ; the guest's list of lists, below 1MB
vdm_cdsbase dd  GCDS_BASE               ; the current directory array, flat:
vdm_cdsn    dd  GCDS_NLOW               ; in the DOS data segment, and this
                                        ; many entries, until vdm_cdsgrow
                                        ; moves it for LASTDRIVE=
vdm_jftmade db  0                      ; vdm_psp built a table - see vl_undo
vdm_curpsp  dw  0                       ; what 51h/62h answer - 50h moves
                                        ; this and not the block we free
sv_initver  dw  0                       ; 30h's answer while a driver's INIT
                                        ; runs, 0 the rest of the time -
                                        ; see sv_caller and dl_load
vdm_parpsp  dw  0                       ; what goes at PSP+16h
vdm_envseg  dw  0
vdm_paras   dw  0
            dw  0
vdm_dtaoff  dd  0                       ; the DTA's offset as the program
vdm_dtaflat dd  0FFFFFFFFh              ; gave it, and the address it gave
                                        ; with it (vdm_setdta)
vdm_cpath   db  EXEC_PATH_MAX dup(0)
vdm_stack   db  (VDM_MAXNEST * VF_LEN) dup(0)

vdm_ivtsave dd  0                       ; each level's vector table as its
                                        ; program started, 1K a level, out
                                        ; of the arena (vdm_ivtinit); 0 if
                                        ; there was none to be had
vdm_fcr2    dd  0                       ; CR2 as vdm_fault found it
vdm_txtmode db  3                       ; the last text screen a program
vdm_txtrows db  25                      ; started on (vdm_txtkeep): its
            db  0,0                     ; mode and rows

; 4Bh AL=1's parking space: one frame, in the shape vdm_push writes,
; holding the CALLER while the loader writes over the live context
; with a program that is not going to run.  One is enough - the load
; is finished before the caller can start another.
vdm_lframe  db  VF_LEN dup(0)
vl1_ss      dd  0                       ; and what the load turned out to
vl1_cs      dd  0                       ; be, read out before the parking
vl1_psp     dd  0                       ; space is put back

vov_seg     dd  0                       ; 4Bh AL=3: where the overlay goes
vov_fix     dd  0                       ; and what to add to its fixups
vdm_loadseg dw  0                       ; PSP + 10h: what every fixup is
            dw  0                       ; relative to

;--- .EXE loading ----------------------------------------------------
; Fixups are read a batch at a time rather than one at a time: a linker
; can emit thousands of them, and every read goes down through the FAT
; layer, so four bytes a call would make loading a large program take
; visibly longer than it should.
VDM_RELBAT  EQU 128                     ; entries per read - half a K

vdm_hdrsz   dd  0                       ; header size in bytes
vdm_imgsz   dd  0                       ; the load module, in bytes
vdm_imgpar  dd  0                       ; ...and rounded up to paragraphs
vdm_minpar  dd  0                       ; the smallest block it can live in
; 80h-FFh in upper case, code page 437: what TOOLS\MKNLS.PS1 writes for
; the United States - a small letter is its capital where 437 has the
; capital, and the plain capital where it has not; but 82h is 45h, the
; plain E, as MS-DOS 6.22 gives it (measured), not 437's 90h
vdm_nlsup437 LABEL BYTE
            db  080h,09Ah,045h,041h,08Eh,041h,08Fh,080h,045h,045h,045h,049h,049h,049h,08Eh,08Fh    ; 80h
            db  090h,092h,092h,04Fh,099h,04Fh,055h,055h,059h,099h,09Ah,09Bh,09Ch,09Dh,09Eh,09Fh    ; 90h
            db  041h,049h,04Fh,055h,0A5h,0A5h,0A6h,0A7h,0A8h,0A9h,0AAh,0ABh,0ACh,0ADh,0AEh,0AFh    ; A0h
            db  0B0h,0B1h,0B2h,0B3h,0B4h,0B5h,0B6h,0B7h,0B8h,0B9h,0BAh,0BBh,0BCh,0BDh,0BEh,0BFh    ; B0h
            db  0C0h,0C1h,0C2h,0C3h,0C4h,0C5h,0C6h,0C7h,0C8h,0C9h,0CAh,0CBh,0CCh,0CDh,0CEh,0CFh    ; C0h
            db  0D0h,0D1h,0D2h,0D3h,0D4h,0D5h,0D6h,0D7h,0D8h,0D9h,0DAh,0DBh,0DCh,0DDh,0DEh,0DFh    ; D0h
            db  0E0h,0E1h,0E2h,0E3h,0E4h,0E5h,0E6h,0E7h,0E8h,0E9h,0EAh,0EBh,0ECh,0EDh,0EEh,0EFh    ; E0h
            db  0F0h,0F1h,0F2h,0F3h,0F4h,0F5h,0F6h,0F7h,0F8h,0F9h,0FAh,0FBh,0FCh,0FDh,0FEh,0FFh    ; F0h
vdm_relcnt  dd  0                       ; fixups still to do
vdm_relthis dd  0                       ; fixups in the batch in hand
vdm_fixseg  dd  0                       ; vdm_exefix: where the module is,
vdm_fixadd  dd  0                       ; and what its fixups are given
vdm_envpath db  LFN_MAX dup(0)          ; the program's own path, as the
                                        ; tail of its environment block.
                                        ; 7160h writes up to LFN_MAX, and
                                        ; at EXEC_PATH_MAX (144) a deep
                                        ; path ran over vdm_hdrbuf
vdm_hdrbuf  db  EXE_HDRLEN dup(0)
            db  4 dup(0)                ; keep the fixup buffer aligned
vdm_relbuf  db  VDM_RELBAT * 4 dup(0)
vdm_pf      db  0
vdm_dssi    db  0                       ; the pointer call answers in SI, not
                                        ; BX - decided before k21 runs
            db  0,0                     ; align the pointer temporaries
vdm_adx     dd  0                       ; the flat arguments, worked out
vdm_asi     dd  0                       ; before any of them is loaded -
vdm_adi     dd  0                       ; each needs DS or ES in a register

vdm_ctx     db  V86C_SIZE dup(0)

; No drive letter: the self-test has to work whichever volume the
; machine booted from.  Hard-coding A: made it fail on a hard-disk
; boot and look like a loader bug when it was a path bug.
vdm_hello   db  '\HELLO.COM',0
vdm_hellox  db  '\HELLOX.EXE',0
msgVdmStart db  'VDM: loading HELLO.COM into a DOS box',13,10,0
msgVdmStartX db 'VDM: loading HELLOX.EXE into a DOS box',13,10,0
msgVdmDone  db  'VDM: the guest terminated normally',13,10,0
msgVdmNo    db  'VDM: could not load it',13,10,0
msgVdmFault db  'VDM: the guest faulted, vector ',0
msgVdmAt    db  ' at ',0
msgVdmLoop  db  'VDM: the guest is stuck on its own handler for vector ',0
msgVdmCR2   db  ' cr2 ',0
msgVdmStk   db  '     ss:sp ',0
msgVdmCode  db  '  code',0
msgVdmRegs  db  '    ',0
msgVdmExc   db  ' excursion=',0
msgVdmCR    db  13,10,0
msgVdmHiFull db 'Too many vectors hooked from upper memory',13,10,0
msgVdmHiLoad db 'Load this program without LOADHIGH or INSTALLHIGH',13,10,0
msgVdmHiMem db  'Not enough conventional memory to keep this program '
            db  'resident',13,10,0
msgVdmUpMem db  'Not enough conventional memory for vectors hooked from '
            db  'upper memory',13,10,0
msgVdmUpBack db 'The vectors into upper memory were put back',13,10,0
IFDEF VDM_DEBUG
msgVdmEntry db  'VDM: entry ',0
msgVdmBytes db  ' bytes ',0
ENDIF
msgVdmKey   db  'VDM: press a key to carry on booting',13,10,0
vdm_kids    dd  VDM_KIDTAB dup(0)       ; vdm_kidadd's: the child's PSP,
                                        ; its program's above it; 0 = free
_DDATA  ENDS
_DOS    SEGMENT
