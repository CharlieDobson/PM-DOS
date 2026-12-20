;=====================================================================
; STDSHR32.ASM - STDSHR32.EXE, the 32-bit program STDSHR.COM starts
;                from a DOS program (TOOLS\STDSHR.C): what it does to
;                its handles 0-2 is found in the DOS program's files.
;
; Its tail is a script, one word at a time.  STDSHR.COM reads the same
; words when it is the child itself (/C), so that the two can be put
; side by side, and beside MS-DOS:
;
;   1text, 2text   the text and CR LF through handle 1 or 2, one 40h
;   Otext          the same through 02h, a character at a time
;   R              four bytes read through 0, and written through 1
;                  between brackets
;   D              46h: 2 made what 1 is
;   P              what CMD.EXE does around "> NUL": 1 kept with 45h,
;                  NUL put on 1 with 46h, "lost" written through 1,
;                  and 1 put back with 46h
;   L              NUL put on 1 with 46h, and left there
;   C0, C1, C2     3Eh on 0, 1 or 2
;   F, U           NUL opened until the open is refused, and the count
;                  written through 1 as "F n"; U closes the last of
;                  them.  For a full table, by hand: STDSHR.COM has
;                  neither
;   !word          the word, after X's program has ended
;   X prog words   prog run with the rest of the tail, and waited for
;
; The exit code is the number of calls that failed, X's program's own
; exit code added.
;
; Linked with:  wlink form raw bin option offset=0x2000
;=====================================================================
        .386
        INCLUDE PMDOS.INC

_SH     SEGMENT USE32 PUBLIC 'CODE'
        ASSUME  CS:_SH, DS:_SH, ES:_SH, SS:_SH
        ORG     0

        D32_HEAD SLOT_IMAGE,<OFFSET sh_entry>,<0>,4096

TAIL_MAX        EQU     127             ; the most a tail's length byte says
FILLS_MAX       EQU     64              ; F's opens, at most

sh_entry:
        movzx   ecx,byte ptr ds:[SLOT_PSP + PSP_TAIL]
        cmp     ecx,TAIL_MAX
        jbe     sh_len
        mov     ecx,TAIL_MAX
sh_len:
        mov     esi,SLOT_PSP + PSP_TAIL + 1
        mov     edi,OFFSET tail
        rep     movsb
        mov     byte ptr [edi],0
        mov     esi,OFFSET tail
        mov     byte ptr [late],0       ; the words now; the ! ones wait
        call    words                   ; -> ESI: X's program, or 0
        or      esi,esi
        jz      sh_end
        call    run_x
        mov     esi,OFFSET tail
        mov     byte ptr [late],1       ; and now only the ! ones
        call    words
sh_end:
        mov     al,[fails]
        mov     ah,4Ch
        int     21h

;---------------------------------------------------------------------
; words - ESI -> the script.  Each word up to X done - or with [late]
;         set, only the ones marked !.  ESI -> what follows X, or 0
;         if there is no X.
;---------------------------------------------------------------------
words:
        mov     al,[esi]
        cmp     al,' '
        jne     w_word
        inc     esi
        jmp     short words
w_word:
        jb      w_end                   ; a 0 or the CR: the end
        mov     edx,esi                 ; EDX -> the word
w_len:
        inc     esi
        cmp     byte ptr [esi],' '
        ja      w_len
        mov     ecx,esi
        sub     ecx,edx                 ; ECX = its length
        cmp     ecx,1
        jne     w_notx
        mov     al,[edx]
        or      al,20h
        cmp     al,'x'
        jne     w_notx
w_xskip:
        cmp     byte ptr [esi],' '
        jne     w_x
        inc     esi
        jmp     short w_xskip
w_x:
        ret
w_notx:
        cmp     byte ptr [edx],'!'
        je      w_mark
        cmp     byte ptr [late],0
        jne     words
        jmp     short w_do
w_mark:
        cmp     byte ptr [late],0
        je      words
        inc     edx
        dec     ecx
w_do:
        push    esi
        call    one_word
        pop     esi
        jmp     short words
w_end:
        xor     esi,esi
        ret

;---------------------------------------------------------------------
; one_word - EDX -> a word, ECX = its length.  Done, and each call that
;            fails counted.
;---------------------------------------------------------------------
one_word:
        jecxz   ow_bad
        mov     al,[edx]
        or      al,20h                  ; letters as lower case; the
        cmp     al,'1'                  ; digits are as they were
        je      ow_line
        cmp     al,'2'
        je      ow_line
        cmp     al,'o'
        je      ow_chars
        cmp     al,'c'
        je      ow_close
        cmp     ecx,1
        jne     ow_bad
        cmp     al,'r'
        je      ow_read
        cmp     al,'d'
        je      ow_dup2
        cmp     al,'p'
        je      ow_park
        cmp     al,'l'
        je      ow_leave
        cmp     al,'f'
        je      ow_fill
        cmp     al,'u'
        je      ow_unfill
ow_bad:
        stc
        jmp     tally

;--- 1text, 2text -----------------------------------------------------
ow_line:
        movzx   ebx,al
        sub     ebx,'0'                 ; the handle
        lea     esi,[edx+1]
        dec     ecx
        mov     edi,OFFSET line
        rep     movsb
        mov     word ptr [edi],0A0Dh
        lea     ecx,[edi+2]
        mov     edx,OFFSET line
        sub     ecx,edx
        jmp     put

;--- Otext ------------------------------------------------------------
ow_chars:
        lea     esi,[edx+1]
        dec     ecx
        jecxz   oc_end
oc_one:
        mov     dl,[esi]
        mov     ah,02h
        int     21h
        inc     esi
        loop    oc_one
oc_end:
        mov     dl,13
        mov     ah,02h
        int     21h
        mov     dl,10
        mov     ah,02h
        int     21h
        ret

;--- C0, C1, C2 -------------------------------------------------------
ow_close:
        cmp     ecx,2
        jne     ow_bad
        movzx   ebx,byte ptr [edx+1]
        sub     ebx,'0'
        cmp     ebx,2
        ja      ow_bad
        mov     ah,3Eh
        int     21h
        jmp     tally

;--- R ----------------------------------------------------------------
ow_read:
        mov     dword ptr [rbuf+1],2E2E2E2Eh    ; "...." until read
        xor     ebx,ebx
        mov     ecx,4
        mov     edx,OFFSET rbuf + 1
        mov     ah,3Fh
        int     21h
        jc      tally
        mov     ebx,1
        mov     ecx,RBUF_LEN
        mov     edx,OFFSET rbuf
        jmp     put

;--- D ----------------------------------------------------------------
ow_dup2:
        mov     ebx,1
        mov     ecx,2
        mov     ah,46h
        int     21h
        jmp     tally

;--- P ----------------------------------------------------------------
ow_park:
        mov     ebx,1
        mov     ah,45h
        int     21h
        jc      tally
        movzx   eax,ax
        mov     [kept],eax
        mov     edx,OFFSET nul_name
        mov     ax,3D01h
        int     21h
        call    tally
        jc      op_back
        movzx   eax,ax
        mov     [nulh],eax
        mov     ebx,eax
        mov     ecx,1
        mov     ah,46h
        int     21h
        call    tally
        mov     ebx,1
        mov     ecx,LOST_LEN
        mov     edx,OFFSET lost
        call    put
        mov     ebx,[nulh]
        mov     ah,3Eh
        int     21h
        call    tally
op_back:
        mov     ebx,[kept]
        mov     ecx,1
        mov     ah,46h
        int     21h
        call    tally
        mov     ebx,[kept]
        mov     ah,3Eh
        int     21h
        jmp     tally

;--- L ----------------------------------------------------------------
ow_leave:
        mov     edx,OFFSET nul_name
        mov     ax,3D01h
        int     21h
        jc      tally
        movzx   eax,ax
        mov     [nulh],eax
        mov     ebx,eax
        mov     ecx,1
        mov     ah,46h
        int     21h
        call    tally
        mov     ebx,[nulh]
        mov     ah,3Eh
        int     21h
        jmp     tally

;--- F, U -------------------------------------------------------------
ow_fill:
        mov     edi,[nfill]
of_one:
        cmp     edi,FILLS_MAX
        jae     of_said
        mov     edx,OFFSET nul_name
        mov     ax,3D01h
        int     21h
        jc      of_said
        movzx   eax,ax
        mov     [fills+edi*4],eax
        inc     edi
        jmp     short of_one
of_said:
        mov     [nfill],edi
        mov     eax,edi
        mov     ecx,10
        xor     edx,edx
        div     ecx
        add     ax,'00'                 ; two digits: FILLS_MAX < 100
        mov     byte ptr [fmsg+2],al
        add     dl,'0'
        mov     byte ptr [fmsg+3],dl
        mov     ebx,1
        mov     ecx,FMSG_LEN
        mov     edx,OFFSET fmsg
        jmp     put

ow_unfill:
        mov     edi,[nfill]
        or      edi,edi
        jz      ow_bad                  ; none left
        dec     edi
        mov     [nfill],edi
        mov     ebx,[fills+edi*4]
        mov     ah,3Eh
        int     21h
        jmp     tally

;---------------------------------------------------------------------
; run_x - ESI -> X's program and its words.  Run, and waited for; its
;         exit code is added to this one's.
;---------------------------------------------------------------------
run_x:
        mov     edi,OFFSET xpath
rx_path:
        mov     al,[esi]
        cmp     al,' '
        jbe     rx_pathend
        mov     [edi],al
        inc     edi
        inc     esi
        jmp     short rx_path
rx_pathend:
        mov     byte ptr [edi],0
        mov     edi,OFFSET xtail + 1
rx_tail:
        mov     al,[esi]
        cmp     al,' '
        jb      rx_tailend
        mov     [edi],al
        inc     edi
        inc     esi
        jmp     short rx_tail
rx_tailend:
        mov     byte ptr [edi],0Dh
        mov     eax,edi
        sub     eax,OFFSET xtail + 1
        mov     byte ptr [xtail],al
        mov     eax,ds:[SLOT_PSP + PSP_ENV]
        mov     [xblock],eax
        mov     edx,OFFSET xpath
        mov     ebx,OFFSET xblock
        mov     ax,4B00h
        int     21h
        jc      tally
        mov     ah,4Dh
        int     21h
        add     [fails],al
        ret

;---------------------------------------------------------------------
; put - EBX = a handle, EDX -> bytes, ECX = how many: one 40h, which
;       fails unless it writes them all.
; tally - CF: one more call that failed.  CF is kept.
;---------------------------------------------------------------------
put:
        mov     ah,40h
        int     21h
        jc      tally
        cmp     ax,cx
        je      tally
        stc
tally:
        jnc     ty_out
        inc     byte ptr [fails]
        stc
ty_out:
        ret

;=====================================================================
fails       db  0
late        db  0
kept        dd  0
nulh        dd  0
nfill       dd  0
fills       dd  FILLS_MAX dup(0)
nul_name    db  'NUL',0
lost        db  'lost',13,10
LOST_LEN    EQU 6
rbuf        db  '[....]',13,10
RBUF_LEN    EQU 8
fmsg        db  'F 00',13,10
FMSG_LEN    EQU 6
xblock      dd  0                       ; the environment, this one's
            dd  OFFSET xtail
tail        db  TAIL_MAX + 1 dup(0)
line        db  TAIL_MAX + 2 dup(0)
xpath       db  TAIL_MAX + 1 dup(0)
xtail       db  TAIL_MAX + 2 dup(0)

_SH     ENDS
        END
