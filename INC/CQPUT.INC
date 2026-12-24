;=====================================================================
; CQPUT.INC - what the small native commands have in common.
;
; ATTRIB and MOVE carried the same path helpers (join, copyz, len,
; haswild, the long-name probe) and console helpers under their own
; prefixes; CDEX and USB the same print, putc, putn, trim and crlf; CACHE,
; MEM, KEYB and DRIVES the same print, crlf and upcase.  Each routine
; that two or more of them have word for word is here once, as a macro
; that takes the routine's label, and a command invokes it where its
; routine stood - the order of its code, and so its bytes, as they were.
;
; MACROS ONLY: including this file assembles nothing.  What a routine
; names - PATH_MAX, use_lfn, fs_name, msg_crlf, putc, print - is the
; including program's own.  Local labels are cqx_ and a number.
;=====================================================================
;--- use_lfn set if the kernel answers the long-name calls
CQ_LFNPROBE MACRO entry
entry:
        push    eax
        push    ecx
        push    edi
        mov     byte ptr [use_lfn],0
        mov     edi,OFFSET fs_name
        mov     ecx,32
        mov     eax,71A0h
        int     21h
        jc      cqx_100
        mov     byte ptr [use_lfn],1
cqx_100:
        pop     edi
        pop     ecx
        pop     eax
        ret
        ENDM

;--- ESI (a directory) and EDX (a name) joined at EDI, PATH_MAX long at most; CF if not
CQ_JOIN MACRO entry
entry:
        push    eax
        push    ecx
        push    esi
        push    edi
        xor     ecx,ecx
cqx_104:
        mov     al,[esi]
        or      al,al
        jz      cqx_105
        cmp     ecx,PATH_MAX - 2
        jae     cqx_103
        mov     [edi],al
        inc     esi
        inc     edi
        inc     ecx
        jmp     short cqx_104
cqx_105:
        jecxz   cqx_102
        mov     al,[edi-1]
        cmp     al,'\'
        je      cqx_102
        cmp     al,'/'
        je      cqx_102
        cmp     al,':'
        je      cqx_102
        cmp     ecx,PATH_MAX - 2
        jae     cqx_103
        mov     byte ptr [edi],'\'
        inc     edi
        inc     ecx
cqx_102:
        mov     esi,edx
cqx_106:
        mov     al,[esi]
        or      al,al
        jz      cqx_101
        cmp     ecx,PATH_MAX - 2
        jae     cqx_103
        mov     [edi],al
        inc     esi
        inc     edi
        inc     ecx
        jmp     short cqx_106
cqx_101:
        mov     byte ptr [edi],0
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        clc
        ret
cqx_103:
        mov     byte ptr [edi],0
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        stc
        ret
        ENDM

;--- ESI copied to EDI, PATH_MAX - 1 characters at most, and its NUL
CQ_COPYZ MACRO entry
entry:
        push    eax
        push    ecx
        push    esi
        push    edi
        xor     ecx,ecx
cqx_107:
        mov     al,[esi]
        or      al,al
        jz      cqx_108
        cmp     ecx,PATH_MAX - 1
        jae     cqx_108
        mov     [edi],al
        inc     esi
        inc     edi
        inc     ecx
        jmp     short cqx_107
cqx_108:
        mov     byte ptr [edi],0
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        ret
        ENDM

;--- ECX = the length of the text at ESI
CQ_LEN MACRO entry
entry:
        push    esi
        xor     ecx,ecx
cqx_109:
        cmp     byte ptr [esi],0
        je      cqx_110
        inc     esi
        inc     ecx
        jmp     short cqx_109
cqx_110:
        pop     esi
        ret
        ENDM

;--- CF if the text at ESI has a * or a ?
CQ_HASWILD MACRO entry
entry:
        push    eax
        push    esi
cqx_113:
        mov     al,[esi]
        or      al,al
        jz      cqx_111
        cmp     al,'*'
        je      cqx_112
        cmp     al,'?'
        je      cqx_112
        inc     esi
        jmp     short cqx_113
cqx_111:
        pop     esi
        pop     eax
        clc
        ret
cqx_112:
        pop     esi
        pop     eax
        stc
        ret
        ENDM

;--- a '$'-ended text at EDX, by 09h, EAX kept
CQ_PUTS MACRO entry
entry:
        push    eax
        mov     eax,0900h
        int     21h
        pop     eax
        ret
        ENDM

;--- AL, by 02h, EAX and EDX kept
CQ_PUTC MACRO entry
entry:
        push    eax
        push    edx
        movzx   edx,al
        mov     eax,0200h
        int     21h
        pop     edx
        pop     eax
        ret
        ENDM

;--- a new line, two characters through putc
CQ_CRLF MACRO entry
entry:
        push    eax
        mov     al,13
        call    putc
        mov     al,10
        call    putc
        pop     eax
        ret
        ENDM

;--- a '$'-ended text at EDX, by 09h
CQ_PRINT MACRO entry
entry:
        push    eax
        mov     ah,09h
        int     21h
        pop     eax
        ret
        ENDM

;--- AL, by 02h
CQ_PUTC_AL MACRO entry
entry:
        push    eax
        push    edx
        mov     dl,al
        mov     ah,02h
        int     21h
        pop     edx
        pop     eax
        ret
        ENDM

;--- ECX characters at ESI, through putc
CQ_PUTN MACRO entry
entry:
        push    ecx
        push    esi
cqx_114:
        jecxz   cqx_115
        mov     al,[esi]
        call    putc
        inc     esi
        dec     ecx
        jmp     short cqx_114
cqx_115:
        pop     esi
        pop     ecx
        ret
        ENDM

;--- a new line, msg_crlf by 09h
CQ_CRLF_MSG MACRO entry
entry:
        push    edx
        mov     edx,OFFSET msg_crlf
        call    print
        pop     edx
        ret
        ENDM

;--- trailing blanks off the text at EDI
CQ_TRIMZ MACRO entry
entry:
        push    esi
        push    edx
        xor     edx,edx
cqx_116:
        cmp     edx,ecx
        jae     cqx_117
        cmp     byte ptr [esi+edx],0
        je      cqx_117
        inc     edx
        jmp     short cqx_116
cqx_117:
        mov     ecx,edx
        pop     edx
        pop     esi
        ENDM

;--- ECX: trailing blanks off the count of the text at ESI
CQ_TRIM MACRO entry
entry:
        jecxz   cqx_118
        cmp     byte ptr [esi+ecx-1],' '
        ja      cqx_118
        dec     ecx
        jmp     short entry
cqx_118:
        ret
        ENDM

;--- AL in capitals, a to z
CQ_UPCASE MACRO entry
entry:
        cmp     al,'a'
        jb      cqx_119
        cmp     al,'z'
        ja      cqx_119
        sub     al,20h
cqx_119:
        ret
        ENDM


;--- a NUL-ended text at EDX, through putc.  A path may hold a '$', at
;--- which 09h would stop.
CQ_PUTZ MACRO entry
entry:
        push    eax
        push    esi
        mov     esi,edx
cqx_120:
        mov     al,[esi]
        or      al,al
        jz      cqx_121
        call    putc
        inc     esi
        jmp     short cqx_120
cqx_121:
        pop     esi
        pop     eax
        ret
        ENDM

;--- the digits EAX will print, added to [counter], and then into the
;--- printer that follows (CQ_PDEC): pdecc, for a column that is counted
CQ_PDECC MACRO entry, counter
entry:
        push    eax
        push    ecx
        push    edx
        mov     ecx,10
cqx_122:
        inc     dword ptr [counter]
        xor     edx,edx
        div     ecx
        or      eax,eax
        jnz     cqx_122
        pop     edx
        pop     ecx
        pop     eax
        ENDM

;--- EAX in decimal, built backwards from numbuf + last and said by print
CQ_PDEC MACRO   entry, last
entry:
        pushad
        mov     edi,OFFSET numbuf + last
        mov     byte ptr [edi],'$'
        mov     ecx,10
cqx_123:
        xor     edx,edx
        div     ecx
        dec     edi
        add     dl,'0'
        mov     [edi],dl
        or      eax,eax
        jnz     cqx_123
        mov     edx,edi
        call    print
        popad
        ret
        ENDM

;--- CF set when standard input can give nothing more: NUL, or a file
;--- at its end (4406h answers 0 there).  Another device - the console,
;--- a serial line - may still give a key: CF clear.  COMMAND.COM's
;--- in_eof, the same test; CMD and MEM ask it before they wait for a
;--- key.  Every register kept.
CQ_INEOF MACRO entry
entry:
        pushad
        xor     ebx,ebx
        mov     ax,4400h
        int     21h
        jc      cqx_130
        test    dl,80h
        jz      cqx_128
        test    dl,04h                  ; NUL
        jz      cqx_130
        jmp     short cqx_129
cqx_128:
        mov     ax,4406h
        int     21h
        jc      cqx_130
        or      al,al
        jnz     cqx_130
cqx_129:
        popad
        stc
        ret
cqx_130:
        popad
        clc
        ret
        ENDM

;--- the command tail, for a command that takes nothing but /?: the
;--- usage and 4C00h for /?, "Invalid parameter" and 4C01h for anything
;--- else, and on to "done" for nothing.  The program's entry point.
CQ_HELPONLY MACRO entry, done           ; block: the program starts here
entry:
        mov     esi,SLOT_PSP + PSP_TAIL
        movzx   ecx,byte ptr [esi]
        inc     esi
cqx_124:
        or      ecx,ecx
        jz      done
        mov     al,[esi]
        cmp     al,0Dh
        je      done
        cmp     al,' '
        je      cqx_127
        cmp     al,9
        je      cqx_127
        cmp     al,'/'
        jne     cqx_125
        cmp     byte ptr [esi+1],'?'
        je      cqx_126
cqx_125:
        mov     edx,OFFSET msg_badparm
        call    print
        mov     ax,4C01h
        int     21h
cqx_126:
        mov     edx,OFFSET msg_usage
        call    print
        mov     ax,4C00h
        int     21h
cqx_127:
        inc     esi
        dec     ecx
        jmp     short cqx_124
        ENDM
