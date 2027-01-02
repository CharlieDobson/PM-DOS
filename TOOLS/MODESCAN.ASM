;=====================================================================
; MODESCAN.COM - what a video BIOS's own mode numbers are
;
; A real-mode DOS program: for every mode number from 13h to 7Fh it
; asks the BIOS for the mode (INT 10h AH=00h) and, when the BIOS took
; it (AH=0Fh says the same number), writes one line to MODESCAN.TXT in
; the current directory:
;
;   mm cccc rr pppp g5 g6 s4 p0 p1 m0 m1
;
;   mm    the mode
;   cccc  the screen's columns        (0040:004A)
;   rr    its last row                (0040:0084)
;   pppp  a character's lines         (0040:0085)
;   g5    graphics controller 05h     (bit 6: 256 colors)
;   g6    graphics controller 06h     (bit 0: graphics)
;   s4    sequencer 04h               (bit 3: chain 4)
;   p0 p1 the pixels at (0,0) and (1,0) as the BIOS reads them back
;         (AH=0Dh) after 5Ah and A5h were written there (AH=0Ch)
;   m0 m1 the bytes at A000:0000 and A000:0001 after that
;
; A mode of 256 colors, a byte a pixel, whose first bytes are at the
; window's start reads 5A A5 5A A5.  The file is written and closed
; again after every line, and the disk cache emptied (0Dh), so a mode
; that hangs the BIOS leaves the lines before it.
;
; The table in DOS\VTABLE.INC - the 256-color modes of cards whose
; BIOS has no VBE - was measured with this on each card's own BIOS.
; Run it on a card that is not in that table and the file says what
; its rows would be.  The screen goes through every mode on the way,
; and a monitor may complain of some; it ends in mode 03h.
;
; Linked with:  wlink form raw bin order clname CODE offset=0x100
;=====================================================================
        .386
_TEXT   SEGMENT WORD PUBLIC USE16 'CODE'
        ASSUME  cs:_TEXT, ds:_TEXT, es:_TEXT, ss:_TEXT
        ORG     0
start:
        mov     ah,3Ch                  ; a new file
        xor     cx,cx
        mov     dx,OFFSET fname
        int     21h
        mov     dx,OFFSET msg_no
        jc      say
        mov     bx,ax
        mov     ah,3Eh
        int     21h

        mov     byte ptr [mode],13h
next:
        mov     al,byte ptr [mode]
        xor     ah,ah
        call    vid
        mov     ah,0Fh
        call    vid
        and     al,7Fh
        cmp     al,byte ptr [mode]
        jne     skip

        mov     di,OFFSET line
        mov     al,byte ptr [mode]
        call    hex2
        call    space
        push    es
        mov     ax,40h
        mov     es,ax
        mov     ax,word ptr es:[4Ah]
        mov     word ptr [cols],ax
        mov     al,byte ptr es:[84h]
        mov     byte ptr [rows],al
        mov     ax,word ptr es:[85h]
        mov     word ptr [points],ax
        pop     es
        mov     ax,word ptr [cols]
        call    hex4
        call    space
        mov     al,byte ptr [rows]
        call    hex2
        call    space
        mov     ax,word ptr [points]
        call    hex4
        call    space
        mov     dx,3CEh
        mov     al,5
        call    rdreg
        call    hex2
        call    space
        mov     dx,3CEh
        mov     al,6
        call    rdreg
        mov     byte ptr [gc6],al
        call    hex2
        call    space
        mov     dx,3C4h
        mov     al,4
        call    rdreg
        call    hex2
        call    space

        test    byte ptr [gc6],1        ; a text mode has no pixels
        jz      short nopix
        mov     ax,0C5Ah                ; write (0,0) = 5Ah
        xor     bx,bx
        xor     cx,cx
        xor     dx,dx
        call    vid
        mov     ax,0CA5h                ; write (1,0) = A5h
        xor     bx,bx
        mov     cx,1
        xor     dx,dx
        call    vid
        mov     ah,0Dh
        xor     bx,bx
        xor     cx,cx
        xor     dx,dx
        call    vid
        call    hex2
        call    space
        mov     ah,0Dh
        xor     bx,bx
        mov     cx,1
        xor     dx,dx
        call    vid
        call    hex2
        call    space
        push    es
        mov     ax,0A000h
        mov     es,ax
        mov     al,byte ptr es:[0]
        mov     ah,byte ptr es:[1]
        pop     es
        push    ax
        call    hex2
        call    space
        pop     ax
        mov     al,ah
        call    hex2
nopix:
        mov     ax,0A0Dh
        stosw
        ; the line, to the end of the file, and the file closed
        mov     ax,3D02h
        mov     dx,OFFSET fname
        int     21h
        jc      skip
        mov     bx,ax
        mov     ax,4202h
        xor     cx,cx
        xor     dx,dx
        int     21h
        mov     cx,di
        mov     dx,OFFSET line
        sub     cx,dx
        mov     ah,40h
        int     21h
        mov     ah,3Eh
        int     21h
        mov     ah,0Dh                  ; and a disk cache emptied: the
        int     21h                     ; next mode may be the last
skip:
        inc     byte ptr [mode]
        cmp     byte ptr [mode],80h
        jb      next
        mov     ax,0003h
        call    vid
        mov     dx,OFFSET msg_done
say:
        mov     ah,09h
        int     21h
        mov     ax,4C00h
        int     21h

; INT 10h, with everything a BIOS has been known to lose kept
vid:
        push    si
        push    di
        push    bp
        push    ds
        push    es
        int     10h
        pop     es
        pop     ds
        pop     bp
        pop     di
        pop     si
        ret

; AL = index, DX = the index port -> AL = the register; the index is
; left as it was found
rdreg:
        push    bx
        mov     bl,al
        in      al,dx
        mov     bh,al
        mov     al,bl
        out     dx,al
        inc     dx
        in      al,dx
        dec     dx
        mov     bl,al
        mov     al,bh
        out     dx,al
        mov     al,bl
        pop     bx
        ret

space:
        mov     al,' '
        stosb
        ret
hex4:
        push    ax
        mov     al,ah
        call    hex2
        pop     ax
hex2:
        push    ax
        shr     al,1
        shr     al,1
        shr     al,1
        shr     al,1
        call    hex1
        pop     ax
hex1:
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     short hex_put
        add     al,7
hex_put:
        stosb
        ret

fname   db      'MODESCAN.TXT',0
msg_done db     'The modes found are in MODESCAN.TXT.',13,10,'$'
msg_no  db      'MODESCAN.TXT cannot be written here.',13,10,'$'
mode    db      0
rows    db      0
gc6     db      0
cols    dw      0
points  dw      0
line    db      64 dup (0)
_TEXT   ENDS
        END     start
