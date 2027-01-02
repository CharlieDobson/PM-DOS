;=====================================================================
; CLIPTEST.ASM - CLIPTEST.COM, the clipboard as a DOS program asks
;
; INT 2Fh AH=17h from a 16-bit program in a DOS box: the calls a DOS
; program in a window under Windows makes for Windows' clipboard, which
; the kernel answers with its own (CLIP.INC).  Text is a string here,
; its zero counted; formats 1 and 7 are the same text; a format of the
; program's own is bytes, zeros and all; and a buffer that runs past
; the end of what a DOS program can address is refused.
;
; CLIP32.EXE asks the same clipboard from a native program, and the
; two check each other:
;
;   CLIPTEST L    leave a line of text on the clipboard, and end
;   CLIPTEST C    after CLIP32 L: the text it left is there
;
; Every line prints "ok" or "FAILED" with the first value that was
; wrong; the exit code is the number of FAILED lines.
;
; Linked with:  wlink form raw bin order clname CODE offset=0x100
;=====================================================================
        .386
        INCLUDE TQPUT.INC

_CT     SEGMENT USE16 PUBLIC 'CODE'
        ASSUME  CS:_CT, DS:_CT, ES:_CT, SS:_CT
        ORG     0

CLIP    MACRO   fn
        mov     ax,1700h + fn
        int     2Fh
        ENDM

; one value on the current line: what came back, and what should have
EXPECT     MACRO   got, want
        mov     ax,got
        mov     bx,want
        call    chk
        ENDM

SAY     MACRO   txt
        mov     dx,OFFSET txt
        call    puts
        ENDM

CF_TEXT     EQU     1
CF_OEMTEXT  EQU     7
OWN_A       EQU     8001h
BUFLEN      EQU     64

start:
        ; which run: the first thing in the command tail
        mov     si,81h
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

;--- is there one -------------------------------------------------------
        SAY     t_there
        CLIP    00h
        EXPECT     ax,0A03h
        call    verdict

;--- open it, empty it: nothing held --------------------------------------
        SAY     t_empty
        CLIP    01h
        EXPECT     ax,1
        CLIP    02h
        EXPECT     ax,1
        mov     dx,CF_TEXT
        CLIP    04h
        mov     si,dx
        EXPECT     ax,0
        EXPECT     si,0
        call    fill
        mov     dx,CF_TEXT
        mov     bx,OFFSET buf
        CLIP    05h
        EXPECT     ax,0
        movzx   ax,byte ptr [buf]
        EXPECT     ax,'#'                  ; and nothing written
        call    verdict

;--- text is a string, and its zero is counted ------------------------------
        SAY     t_text
        mov     dx,CF_OEMTEXT
        mov     bx,OFFSET txt1
        xor     si,si
        mov     cx,TXT1LEN + 1
        CLIP    03h
        EXPECT     ax,1
        mov     dx,CF_OEMTEXT
        CLIP    04h
        mov     si,dx
        EXPECT     ax,<TXT1LEN + 1>
        EXPECT     si,0
        mov     dx,CF_TEXT              ; and format 1 is the same text
        CLIP    04h
        EXPECT     ax,<TXT1LEN + 1>
        call    fill
        mov     dx,CF_TEXT
        mov     bx,OFFSET buf
        CLIP    05h
        EXPECT     ax,1
        mov     si,OFFSET txt1
        mov     cx,TXT1LEN + 1          ; the zero with it
        call    same
        EXPECT     ax,0
        mov     di,OFFSET buf
        add     di,TXT1LEN + 1
        movzx   ax,byte ptr [di]
        EXPECT     ax,'#'                  ; and nothing after the zero
        call    verdict

;--- the kernel holds it without the zero -----------------------------------
; 21h/F1h AL=2Fh, function 0 - bits 16-23 of EAX, which are zero for a
; DOS program whatever it does: how many bytes a native program finds
        SAY     t_held
        mov     bx,1
        mov     eax,0F12Fh
        int     21h
        EXPECT     ax,TXT1LEN
        call    verdict

;--- a count that stops short of the zero ----------------------------------
        SAY     t_short
        mov     dx,CF_TEXT
        mov     bx,OFFSET txt1
        xor     si,si
        mov     cx,5
        CLIP    03h
        EXPECT     ax,1
        mov     dx,CF_TEXT
        CLIP    04h
        EXPECT     ax,6                    ; five, and the zero it is given
        call    fill
        mov     dx,CF_TEXT
        mov     bx,OFFSET buf
        CLIP    05h
        EXPECT     ax,1
        mov     si,OFFSET txt1
        mov     cx,5
        call    same
        EXPECT     ax,0
        movzx   ax,byte ptr [buf+5]
        EXPECT     ax,0
        movzx   ax,byte ptr [buf+6]
        EXPECT     ax,'#'
        call    verdict

;--- a format of its own: bytes, zeros and all ------------------------------
        SAY     t_own
        mov     dx,OWN_A
        mov     bx,OFFSET raw
        xor     si,si
        mov     cx,RAWLEN
        CLIP    03h
        EXPECT     ax,1
        mov     dx,OWN_A
        CLIP    04h
        EXPECT     ax,RAWLEN
        call    fill
        mov     dx,OWN_A
        mov     bx,OFFSET buf
        CLIP    05h
        EXPECT     ax,1
        mov     si,OFFSET raw
        mov     cx,RAWLEN
        call    same
        EXPECT     ax,0
        mov     di,OFFSET buf
        add     di,RAWLEN
        movzx   ax,byte ptr [di]
        EXPECT     ax,'#'                  ; no zero added to these
        mov     dx,CF_TEXT              ; and the text is still there
        CLIP    04h
        EXPECT     ax,6
        call    verdict

;--- a buffer that runs past FFFF:FFFF --------------------------------------
        SAY     t_past
        push    es
        mov     ax,0FFFFh
        mov     es,ax
        mov     dx,OWN_A
        mov     bx,0FFF0h               ; FFFF:FFF0, and 64K from there
        mov     si,1
        xor     cx,cx
        CLIP    03h
        pop     es
        EXPECT     ax,0
        mov     dx,OWN_A
        CLIP    04h
        EXPECT     ax,RAWLEN               ; what was there still is
        mov     dx,OWN_A                ; no bytes at all
        mov     bx,OFFSET raw
        xor     si,si
        xor     cx,cx
        CLIP    03h
        EXPECT     ax,0
        call    verdict

;--- room, close, and empty ------------------------------------------------
        SAY     t_close
        xor     si,si
        mov     cx,1000h
        CLIP    09h
        mov     si,dx
        EXPECT     ax,1000h
        EXPECT     si,0
        CLIP    08h
        EXPECT     ax,1
        CLIP    02h
        EXPECT     ax,1
        mov     dx,CF_TEXT
        CLIP    04h
        EXPECT     ax,0
        mov     dx,OWN_A
        CLIP    04h
        EXPECT     ax,0
        call    verdict

        movzx   ax,byte ptr [fails]
        push    ax
        SAY     msg_bye
        pop     ax
        mov     ah,4Ch
        int     21h

;=====================================================================
; CLIPTEST L - text left for the next program, as a DOS program leaves
; it: open, empty, set, close
;=====================================================================
run_leave:
        CLIP    01h
        CLIP    02h
        mov     dx,CF_OEMTEXT
        mov     bx,OFFSET txt_left
        xor     si,si
        mov     cx,LEFTLEN + 1
        CLIP    03h
        CLIP    08h
        SAY     msg_left
        mov     ax,4C00h
        int     21h

;=====================================================================
; CLIPTEST C - and what CLIP32 L left: bytes with no zero after them,
; which a DOS program is handed as a string
;=====================================================================
run_check:
        SAY     t_theirs
        mov     dx,CF_OEMTEXT
        CLIP    04h
        EXPECT     ax,<N32LEN + 1>
        call    fill
        mov     dx,CF_OEMTEXT
        mov     bx,OFFSET buf
        CLIP    05h
        EXPECT     ax,1
        mov     si,OFFSET txt_n32
        mov     cx,N32LEN
        call    same
        EXPECT     ax,0
        mov     di,OFFSET buf
        add     di,N32LEN
        movzx   ax,byte ptr [di]
        EXPECT     ax,0
        CLIP    02h
        call    verdict
        movzx   ax,byte ptr [fails]
        mov     ah,4Ch
        int     21h

;=====================================================================
; helpers
;=====================================================================

; fill - buf is all '#'
fill:
        push    ax
        push    cx
        push    di
        mov     di,OFFSET buf
        mov     cx,BUFLEN
        mov     al,'#'
        cld
        rep     stosb
        pop     di
        pop     cx
        pop     ax
        ret

; same - SI -> CX bytes: AX = 0 if buf starts with them
same:
        push    cx
        push    si
        push    di
        mov     di,OFFSET buf
        xor     ax,ax
        cld
        repe    cmpsb
        je      same_out
        inc     ax
same_out:
        pop     di
        pop     si
        pop     cx
        ret

; chk - AX = what came back, BX = what should have.  The first
; difference on a line is kept for verdict to report.
chk:
        cmp     ax,bx
        je      chk_out
        cmp     byte ptr [miss],0
        jne     chk_out
        mov     byte ptr [miss],1
        mov     [miss_got],ax
        mov     [miss_want],bx
        mov     al,[chkn]
        mov     [miss_n],al
chk_out:
        inc     byte ptr [chkn]
        ret

; verdict - "ok", or FAILED with which check it was and the two values
verdict:
        cmp     byte ptr [miss],0
        jne     vd_bad
        call    good
        jmp     short vd_reset
vd_bad:
        mov     dx,OFFSET msg_chk
        call    puts
        mov     al,[miss_n]
        xor     ah,ah
        call    put2
        mov     dx,OFFSET msg_got
        call    puts
        mov     ax,[miss_got]
        call    put4
        mov     dx,OFFSET msg_want
        call    puts
        mov     ax,[miss_want]
        call    put4
        call    bad
vd_reset:
        mov     byte ptr [miss],0
        mov     byte ptr [chkn],0
        ret

        TQ_SAYMSG good, dx, msg_ok, puts
        TQ_BAD

        TQ_PUTS ax
        TQ_PUTC
        TQ_PUT4
        TQ_PUT2
        TQ_PUT1

;=====================================================================
; data
;=====================================================================
msg_hi      db  13,10,'CLIPTEST - the clipboard from a DOS box',13,10,'$'
msg_bye     db  'CLIPTEST done.',13,10,'$'
msg_left    db  'CLIPTEST L: text left on the clipboard',13,10,'$'
msg_ok      db  ' ok',13,10,'$'
msg_bad     db  ' FAILED',13,10,'$'
msg_chk     db  ' #$'
msg_got     db  ' got $'
msg_want    db  ' want $'

t_there     db  '  1700h: there is a clipboard$'
t_empty     db  '  open and empty: nothing held, nothing to get$'
t_text      db  '  text is a string, and formats 1 and 7 the same one$'
t_held      db  '  the kernel holds it without the zero$'
t_short     db  '  a count that stops short of the zero$'
t_own       db  '  a format of its own: bytes, zeros and all$'
t_past      db  '  a buffer past FFFF:FFFF, and no bytes, are refused$'
t_close     db  '  1709h room, close, and empty$'
t_theirs    db  '  the text CLIP32 L left$'

txt1        db  'A line from a DOS box',13,10
TXT1LEN     EQU     $ - txt1
            db  0
raw         db  1,0,2,0,0,3
RAWLEN      EQU     $ - raw
txt_left    db  'left by CLIPTEST'
LEFTLEN     EQU     $ - txt_left
            db  0
txt_n32     db  'left by CLIP32'
N32LEN      EQU     $ - txt_n32

fails       db  0
miss        db  0
chkn        db  0
miss_n      db  0
miss_got    dw  0
miss_want   dw  0
buf         db  BUFLEN dup(0)

_CT     ENDS
        END
