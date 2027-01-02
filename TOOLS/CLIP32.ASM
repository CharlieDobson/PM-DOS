;=====================================================================
; CLIP32.ASM - CLIP32.EXE, the clipboard from a native program
;
; 21h/F1h AL=2Fh (CLIP.INC): what is put is what is got back, whole or
; in part; four formats are held at once and a fifth is refused; a put
; that fails leaves what was there; a buffer is only ever this
; program's; and every put and every empty is one change.
;
; CLIPTEST.COM asks the same clipboard the way a DOS program does, and
; the two check each other:
;
;   CLIP32 L    leave a line of text on the clipboard, and end
;   CLIP32 C    after CLIPTEST L: the text it left is there
;
; Every line prints "ok" or "FAILED" with the first value that was
; wrong; the exit code is the number of FAILED lines.
;
; Linked with:  wlink form raw bin option offset=0x2000
;=====================================================================
        .386
        INCLUDE PMDOS.INC

        INCLUDE TQPUT.INC

_MN     SEGMENT USE32 PUBLIC 'CODE'
        ASSUME  CS:_MN, DS:_MN, ES:_MN, SS:_MN
        ORG     0

        D32_HEAD SLOT_IMAGE,<OFFSET mn_entry>,<0>,4096

; the clipboard call: the function in bits 16-23, and the carry it came
; back with kept in [carry]
CLIP    MACRO   fn
        mov     eax,(fn SHL 16) OR 0F12Fh
        int     21h
        mov     dword ptr [carry],0
        adc     dword ptr [carry],0
        ENDM

EXPECT     MACRO   got, want
        mov     eax,got
        mov     ebx,want
        call    chk
        ENDM

SAY     MACRO   txt
        mov     edx,OFFSET txt
        call    puts
        ENDM

OWN_A   EQU     8001h
OWN_B   EQU     8002h
OWN_C   EQU     8003h
OWN_D   EQU     8004h
BUFLEN  EQU     64

mn_entry:
        mov     esi,SLOT_PSP + 81h
tail_sp:
        lodsb
        cmp     al,' '
        je      tail_sp
        and     al,0DFh
        cmp     al,'L'
        je      run_leave
        cmp     al,'C'
        je      run_check

        SAY     msg_hi

;--- nothing held ------------------------------------------------------
        SAY     t_empty
        CLIP    CLF_EMPTY
        EXPECT     [carry],0
        mov     ebx,CLIP_TEXT
        CLIP    CLF_ASK
        EXPECT     eax,0
        xor     ebx,ebx
        CLIP    CLF_ASK
        EXPECT     eax,0                   ; no formats at all
        call    fill
        mov     ebx,CLIP_TEXT
        mov     edi,OFFSET buf
        mov     ecx,BUFLEN
        CLIP    CLF_GET
        mov     esi,edx
        EXPECT     eax,0
        EXPECT     esi,0
        movzx   eax,byte ptr [buf]
        EXPECT     eax,'#'                 ; and nothing written
        call    verdict

;--- put, and ask ---------------------------------------------------------
        SAY     t_put
        xor     ebx,ebx
        CLIP    CLF_ASK
        mov     [serial],edx
        mov     ebx,CLIP_TEXT
        mov     esi,OFFSET txt1
        mov     ecx,TXT1LEN
        CLIP    CLF_PUT
        EXPECT     [carry],0
        mov     ebx,CLIP_TEXT
        CLIP    CLF_ASK
        mov     esi,edx
        EXPECT     eax,TXT1LEN
        sub     esi,[serial]
        EXPECT     esi,1                   ; one put, one change
        xor     ebx,ebx
        CLIP    CLF_ASK
        EXPECT     eax,1                   ; one format
        call    verdict

;--- get: all of it, some of it, none of it --------------------------------
        SAY     t_get
        call    fill
        mov     ebx,CLIP_TEXT
        mov     edi,OFFSET buf
        mov     ecx,BUFLEN
        CLIP    CLF_GET
        mov     esi,edx
        EXPECT     eax,TXT1LEN
        EXPECT     esi,TXT1LEN
        mov     esi,OFFSET txt1
        mov     ecx,TXT1LEN
        call    same
        EXPECT     eax,0
        mov     edi,OFFSET buf
        add     edi,TXT1LEN
        movzx   eax,byte ptr [edi]
        EXPECT     eax,'#'                 ; no zero added, nothing after it
        call    fill
        mov     ebx,CLIP_TEXT
        mov     edi,OFFSET buf
        mov     ecx,4
        CLIP    CLF_GET
        mov     esi,edx
        EXPECT     eax,4                   ; as much as there was room for
        EXPECT     esi,TXT1LEN             ; and how much there is
        mov     eax,dword ptr [buf]
        EXPECT     eax,<dword ptr [txt1]>
        movzx   eax,byte ptr [buf+4]
        EXPECT     eax,'#'
        mov     ebx,CLIP_TEXT
        mov     edi,OFFSET buf
        xor     ecx,ecx
        CLIP    CLF_GET
        EXPECT     eax,0
        mov     ebx,CLIP_TEXT
        CLIP    CLF_ASK
        EXPECT     eax,TXT1LEN             ; a get takes nothing away
        call    verdict

;--- one format replaced --------------------------------------------------
        SAY     t_repl
        mov     ebx,CLIP_TEXT
        mov     esi,OFFSET txt2
        mov     ecx,TXT2LEN
        CLIP    CLF_PUT
        EXPECT     [carry],0
        call    fill
        mov     ebx,CLIP_TEXT
        mov     edi,OFFSET buf
        mov     ecx,BUFLEN
        CLIP    CLF_GET
        EXPECT     eax,TXT2LEN
        mov     esi,OFFSET txt2
        mov     ecx,TXT2LEN
        call    same
        EXPECT     eax,0
        xor     ebx,ebx
        CLIP    CLF_ASK
        EXPECT     eax,1                   ; still one format
        call    verdict

;--- four formats, and no fifth -------------------------------------------
        SAY     t_four
        mov     ebx,OWN_A
        call    put2
        EXPECT     [carry],0
        mov     ebx,OWN_B
        call    put2
        EXPECT     [carry],0
        mov     ebx,OWN_C
        call    put2
        EXPECT     [carry],0
        xor     ebx,ebx
        CLIP    CLF_ASK
        mov     [serial],edx
        EXPECT     eax,4
        mov     ebx,OWN_D
        call    put2
        movzx   eax,ax
        mov     [r_err],eax
        EXPECT     [carry],1
        EXPECT     [r_err],ERR_NOMEM
        mov     ebx,OWN_D
        CLIP    CLF_ASK
        mov     esi,edx
        EXPECT     eax,0
        EXPECT     esi,[serial]            ; and nothing changed
        mov     ebx,OWN_B
        CLIP    CLF_ASK
        EXPECT     eax,2
        mov     ebx,CLIP_TEXT
        CLIP    CLF_ASK
        EXPECT     eax,TXT2LEN
        call    verdict

;--- a put that fails leaves what was there -------------------------------
        SAY     t_keep
        mov     ebx,CLIP_TEXT
        mov     esi,OFFSET txt1
        xor     ecx,ecx                 ; no bytes
        CLIP    CLF_PUT
        movzx   eax,ax
        mov     [r_err],eax
        EXPECT     [carry],1
        EXPECT     [r_err],ERR_BADDATA
        xor     ebx,ebx                 ; no format
        mov     esi,OFFSET txt1
        mov     ecx,TXT1LEN
        CLIP    CLF_PUT
        EXPECT     [carry],1
        mov     ebx,CLIP_TEXT
        CLIP    CLF_ASK
        EXPECT     eax,TXT2LEN
        call    verdict

;--- a buffer is only this program's --------------------------------------
        SAY     t_ptr
        mov     ebx,CLIP_TEXT
        mov     esi,PROG_SIZE - 8       ; eight bytes short of the end
        mov     ecx,BUFLEN
        CLIP    CLF_PUT
        EXPECT     [carry],1
        mov     ebx,CLIP_TEXT
        mov     edi,PROG_SIZE - 8
        mov     ecx,BUFLEN
        CLIP    CLF_GET
        EXPECT     [carry],1
        mov     ebx,CLIP_TEXT
        mov     esi,OFFSET txt1
        mov     ecx,0FFFFFFF0h          ; a count that goes round
        CLIP    CLF_PUT
        EXPECT     [carry],1
        mov     ebx,CLIP_TEXT
        CLIP    CLF_ASK
        EXPECT     eax,TXT2LEN             ; and the text is as it was
        call    verdict

;--- a set: this, and nothing else ----------------------------------------
        SAY     t_set
        mov     ebx,OWN_C               ; the text and three more are held
        call    put2
        xor     ebx,ebx
        CLIP    CLF_ASK
        EXPECT     eax,4
        mov     [serial],edx
        mov     ebx,OWN_D               ; a fifth format, and the set holds
        mov     esi,OFFSET txt1
        mov     ecx,TXT1LEN
        CLIP    CLF_SET
        EXPECT     [carry],0
        xor     ebx,ebx
        CLIP    CLF_ASK
        mov     esi,edx
        EXPECT     eax,1                   ; one format
        sub     esi,[serial]
        EXPECT     esi,1                   ; and one change
        mov     ebx,OWN_D
        CLIP    CLF_ASK
        EXPECT     eax,TXT1LEN
        mov     ebx,CLIP_TEXT
        CLIP    CLF_ASK
        EXPECT     eax,0
        mov     ebx,OWN_A
        call    put2                    ; two held
        mov     ebx,CLIP_TEXT
        mov     esi,OFFSET txt2
        xor     ecx,ecx                 ; a set that fails takes nothing
        CLIP    CLF_SET
        EXPECT     [carry],1
        xor     ebx,ebx
        CLIP    CLF_ASK
        EXPECT     eax,2
        mov     ebx,OWN_A               ; a set of a format that is held
        mov     esi,OFFSET txt2
        mov     ecx,TXT2LEN
        CLIP    CLF_SET
        EXPECT     [carry],0
        xor     ebx,ebx
        CLIP    CLF_ASK
        EXPECT     eax,1
        call    fill
        mov     ebx,OWN_A
        mov     edi,OFFSET buf
        mov     ecx,BUFLEN
        CLIP    CLF_GET
        EXPECT     eax,TXT2LEN
        mov     esi,OFFSET txt2
        mov     ecx,TXT2LEN
        call    same
        EXPECT     eax,0
        call    verdict

;--- empty ----------------------------------------------------------------
        SAY     t_gone
        xor     ebx,ebx
        CLIP    CLF_ASK
        mov     [serial],edx
        CLIP    CLF_EMPTY
        xor     ebx,ebx
        CLIP    CLF_ASK
        mov     esi,edx
        EXPECT     eax,0
        sub     esi,[serial]
        EXPECT     esi,1
        mov     ebx,OWN_A
        CLIP    CLF_ASK
        EXPECT     eax,0
        mov     ebx,OWN_D               ; and there is room again
        call    put2
        EXPECT     [carry],0
        CLIP    CLF_EMPTY
        call    verdict

        movzx   eax,byte ptr [fails]
        push    eax
        SAY     msg_bye
        pop     eax
        mov     ah,4Ch
        int     21h

;=====================================================================
; CLIP32 L - text left for the next program
;=====================================================================
run_leave:
        CLIP    CLF_EMPTY
        mov     ebx,CLIP_TEXT
        mov     esi,OFFSET txt_left
        mov     ecx,LEFTLEN
        CLIP    CLF_PUT
        SAY     msg_left
        mov     eax,4C00h
        int     21h

;=====================================================================
; CLIP32 C - and what CLIPTEST L left: a DOS program's string, which
; the clipboard holds without its zero
;=====================================================================
run_check:
        SAY     t_theirs
        call    fill
        mov     ebx,CLIP_TEXT
        mov     edi,OFFSET buf
        mov     ecx,BUFLEN
        CLIP    CLF_GET
        EXPECT     eax,BOXLEN
        mov     esi,OFFSET txt_box
        mov     ecx,BOXLEN
        call    same
        EXPECT     eax,0
        mov     edi,OFFSET buf
        add     edi,BOXLEN
        movzx   eax,byte ptr [edi]
        EXPECT     eax,'#'
        CLIP    CLF_EMPTY
        call    verdict
        movzx   eax,byte ptr [fails]
        mov     ah,4Ch
        int     21h

;=====================================================================
; helpers
;=====================================================================

; fill - buf is all '#'
fill:
        push    eax
        push    ecx
        push    edi
        mov     edi,OFFSET buf
        mov     ecx,BUFLEN
        mov     al,'#'
        cld
        rep     stosb
        pop     edi
        pop     ecx
        pop     eax
        ret

; same - ESI -> ECX bytes: EAX = 0 if buf starts with them
same:
        push    ecx
        push    esi
        push    edi
        mov     edi,OFFSET buf
        xor     eax,eax
        cld
        repe    cmpsb
        je      same_out
        inc     eax
same_out:
        pop     edi
        pop     esi
        pop     ecx
        ret

; put2 - EBX = a format: two bytes put in it.  AX and [carry] as the
; call left them.
put2:
        mov     esi,OFFSET two
        mov     ecx,2
        CLIP    CLF_PUT
        ret

        TQ_CHK_MISS

        TQ_VERDICT_MISS

        TQ_PUTS eax

; EAX in hex, eight digits
        TQ_PUTHEX_BUF

;=====================================================================
msg_hi      db  13,10,'CLIP32 - the clipboard from a native program',13,10,'$'
msg_bye     db  'CLIP32 done.',13,10,'$'
msg_left    db  'CLIP32 L: text left on the clipboard',13,10,'$'
msg_ok      db  ' ok',13,10,'$'
msg_bad     db  ' FAILED',13,10,'$'
msg_chk     db  ' #$'
msg_got     db  ' got $'
msg_want    db  ' want $'

t_empty     db  '  empty: nothing held, nothing to get$'
t_put       db  '  put and ask: the bytes, and one change$'
t_get       db  '  get: all of it, four bytes of it, none of it$'
t_repl      db  '  a second put takes the place of the first$'
t_four      db  '  four formats, and no fifth$'
t_keep      db  '  a put that fails leaves what was there$'
t_ptr       db  '  a buffer is only this program''s$'
t_set       db  '  a set holds one format, whatever was held$'
t_gone      db  '  empty takes every format, and is one change$'
t_theirs    db  '  the text CLIPTEST L left$'

txt1        db  'The first line',13,10,'and the second',13,10
TXT1LEN     EQU     $ - txt1
txt2        db  'Something else'
TXT2LEN     EQU     $ - txt2
txt_left    db  'left by CLIP32'
LEFTLEN     EQU     $ - txt_left
txt_box     db  'left by CLIPTEST'
BOXLEN      EQU     $ - txt_box
two         db  'xy'

fails       db  0
miss        db  0
chkn        db  0
miss_n      db  0
miss_got    dd  0
miss_want   dd  0
carry       dd  0
serial      dd  0
r_err       dd  0
numbuf      db  12 dup(0)
buf         db  BUFLEN dup(0)

_MN     ENDS
        END
