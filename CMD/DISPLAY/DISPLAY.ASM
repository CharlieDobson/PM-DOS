;=====================================================================
; DISPLAY.ASM - DISPLAY.SYS, code pages for an EGA or VGA screen
;
;   DEVICE=C:\PMDOS\DISPLAY.SYS CON[:]=(type[,[hwcp][,n|(n,m)]])
;
;   type    EGA, LCD, CGA or MONO.  Only an EGA or a VGA can take a
;           font, and whichever of the two the machine has is used, as
;           MS-DOS 6.22's driver does.
;   hwcp    the code page of the font in the card's ROM: 437, mostly
;   n       how many code pages MODE may prepare, 0 to 6 (1 if left out)
;   m       how many font sizes each one keeps: on a VGA 8x16, 8x14 and
;           8x8, on an EGA 8x14 and 8x8, and fewer save memory
;
; MODE CON CP PREPARE= sends a .CPI file here, and MODE CON CP SELECT=
; or CHCP puts one of its code pages on the screen.  The driver keeps
; it there: after a mode set, and after the BIOS has been asked for one
; of its own fonts (11h AL=01h, 02h, 04h, 11h, 12h, 14h), the selected
; page's font of that height goes into the card again; in a graphics
; mode vector 43h points at it instead (and 1Fh at its second half for
; the 8-line modes), for text the BIOS draws; and INT 10h AX=1130h
; answers with it.  A page whose file had no font of the height a mode
; wants leaves the BIOS's font there.  All of it measured against MS-DOS
; 6.22's DISPLAY.SYS - see DSPLY in NOTES.TXT.
;
; NOT THE CONSOLE.  MS-DOS 6.22's DISPLAY.SYS put itself in front of the
; console and passed every request it did not want to the CON after it.
; Under PM-DOS the console is the kernel's own code and there is no
; driver after this one to pass anything to, so this header does not
; say "standard input" or "standard output", and the kernel sends it
; the requests that are its own (dl_cprow, DEVLOAD.INC): 440Ch category
; 3, functions 4Ah, 4Ch, 4Dh, 6Ah and 6Bh, and the IOCTL writes that
; carry the font file.  CON opened by name is still the console.
;
; THE INT 10h CODE IS REACHED FROM REAL MODE TOO.  The kernel's own
; mode sets go to the BIOS through the vector table CONFIG.SYS left,
; with paging off (rm_int, IO\RMCALL.INC), so that code calls nothing
; but the BIOS it chained from: an INT 21h or 2Fh there would stop the
; machine.  The fonts it loads are in this segment, so a DEVICEHIGH
; copy is reached through a stub that real mode passes by (dl_histub,
; DEVLOAD.INC).
;
; INT 2Fh AH=ADh: 00h installed, 01h select BX, 02h which one, 03h the
; lists, 10h whether there is an 8x8 font for 43 or 50 lines, as 6.22.
;
; The fonts and the driver's own stack are not in the file: they lie
; over the INIT code, past endres.
;
; Linked with:  wlink form raw bin ... order clname CODE
;=====================================================================
        .386

SLOT_MAX    EQU 6               ; code pages MODE may prepare, at most
FONT_MAX    EQU 3               ; font sizes a page keeps, at most
FHDR_LEN    EQU 6               ; a font's header: height, width, two
                                ; aspect bytes, the character count
STK_LEN     EQU 512             ; the driver's own stack
NOCP        EQU 0FFFFh          ; no code page

; the request packet
RQ_CMD      EQU 02h
RQ_STAT     EQU 03h
RQ_UNITS    EQU 0Dh             ; INIT
RQ_END      EQU 0Eh             ; INIT: the first byte not kept
RQ_ARG      EQU 12h             ; INIT: the DEVICE= line
RQ_BUF      EQU 0Eh             ; IOCTL write
RQ_COUNT    EQU 12h
RQ_GCAT     EQU 0Dh             ; generic IOCTL: the category
RQ_GMINOR   EQU 0Eh             ; ...the function
RQ_GPKT     EQU 13h             ; ...and its parameter block

ST_DONE     EQU 0100h
ST_ERROR    EQU 8100h           ; error, done; the low byte says which
ST_UNKNOWN  EQU 8103h           ; "unknown command"
E_FILE      EQU 00h             ; the font file was not right (59h: 19)
E_NOPAGE    EQU 07h             ; no such code page here (59h: 26)
E_DEVICE    EQU 0Ah             ; device error (59h: 29)
E_NOSTART   EQU 0Ch             ; 4Dh with no 4Ch before it (59h: 31)
CMD_COUNT   EQU 20              ; 0 to 13h

; a prepare's state
DS_IDLE     EQU 0
DS_PREP     EQU 1               ; between a 4Ch and its 4Dh, reading
DS_FAIL     EQU 2               ; ...and the file has been refused
DS_REFR     EQU 3               ; between a refresh's 4Ch and its 4Dh

; where the reading of the .CPI file is
PH_HDR      EQU 0               ; the file header, 23 bytes at 0
PH_FIH      EQU 1               ; the number of entries
PH_ENT      EQU 2               ; an entry, 28 bytes
PH_INFO     EQU 3               ; a page's info header, 6 bytes
PH_FHDR     EQU 4               ; a font's header, 6 bytes
PH_DATA     EQU 5               ; a font's bitmaps
PH_END      EQU 6               ; everything asked for is in

CPI_HDRLEN  EQU 23
CPI_ENTLEN  EQU 28

; the video BIOS's data, at 40:0
B_MODE      EQU 49h
B_CURTYPE   EQU 60h
B_POINTS    EQU 85h

; what a mode needs (mode_need)
MK_TEXT     EQU 1               ; a text mode: the card's font
MK_GFX      EQU 2               ; a graphics mode: vector 43h
MK_GFX8     EQU 3               ; ...and 1Fh as well

_DY     SEGMENT WORD PUBLIC USE16 'CODE'
        ASSUME  CS:_DY, DS:_DY, ES:NOTHING, SS:NOTHING
        ORG     0

;--- the device header: character, IOCTL, generic IOCTL - and not the
;--- console (see above)
header:
        dd      0FFFFFFFFh
        dw      0C040h
        dw      OFFSET strat
        dw      OFFSET intr
        db      'CON     '

;=====================================================================
; RESIDENT DATA, at the top because wasm settles a symbol's type at its
; first mention and guesses at a forward reference
;=====================================================================
reqptr      dd  0
old10       dd  0
old2f       dd  0
rom1f       dd  0                       ; vector 1Fh as INIT found it
sv_ss       dw  0
sv_sp       dw  0
p_stk       dw  0                       ; the top of the driver's stack
nslot       dw  0                       ; n
nfont       dw  0                       ; m
nhw         dw  0                       ; 1 with a hardware page, else 0
hwcp        dw  NOCP
active      dw  NOCP                    ; the page on the screen
slotcp      dw  SLOT_MAX dup (NOCP)     ; the prepared pages
slotfont    db  SLOT_MAX dup (0)        ; bit k: the slot has font k
fsize       db  FONT_MAX dup (0)        ; the heights, largest first
            db  0
foff        dw  FONT_MAX dup (0)        ; font k's bitmaps, from a slot's start
slotlen     dw  0
slot0       dw  0                       ; slot 0, in this segment
typnam      db  'EGA     '              ; the entries of the file taken
in_drv      db  0                       ; calls into the driver, nested

; a prepare
dstate      db  DS_IDLE
p_bad       db  0                       ; a page asked for twice
reqn        dw  0                       ; places in the 4Ch list
reqcp       dw  SLOT_MAX dup (NOCP)     ; the page for each slot, or NOCP
reqgot      db  SLOT_MAX dup (0)        ; ...and whether it has been read
oldact      dw  NOCP                    ; the page on the screen at 4Ch
ph          db  PH_HDR
            db  0
p_pos       dd  0                       ; the file offset of the next byte
p_want      dd  0                       ; bytes before this are skipped
p_need      dw  0                       ; the item's length, to collect
p_fill      dw  0                       ; ...and how much of it is in
p_left      dw  0                       ; entries still to read
p_next      dd  0                       ; the next entry
p_slot      dw  0                       ; the slot the page goes into
p_nfont     dw  0                       ; fonts of the page still to come
p_dleft     dd  0                       ; bitmap bytes still to come
p_dst       dw  0                       ; where they go, 0 = nowhere
p_font      db  0                       ; which of the slot's fonts
            db  0
p_buf       db  CPI_ENTLEN dup (0)

;--- what each request is
cmdtab      dw  OFFSET c_init           ; 00  (c_unk once INIT has run)
            dw  OFFSET c_unk            ; 01
            dw  OFFSET c_unk            ; 02
            dw  OFFSET c_unk            ; 03  IOCTL input
            dw  OFFSET c_unk            ; 04  read
            dw  OFFSET c_unk            ; 05
            dw  OFFSET c_done           ; 06  input status
            dw  OFFSET c_done           ; 07  input flush
            dw  OFFSET c_unk            ; 08  write
            dw  OFFSET c_unk            ; 09
            dw  OFFSET c_done           ; 0A  output status
            dw  OFFSET c_done           ; 0B  output flush
            dw  OFFSET c_iow            ; 0C  IOCTL output: the font file
            dw  OFFSET c_done           ; 0D  open
            dw  OFFSET c_done           ; 0E  close
            dw  OFFSET c_unk            ; 0F
            dw  OFFSET c_unk            ; 10
            dw  OFFSET c_unk            ; 11
            dw  OFFSET c_unk            ; 12
            dw  OFFSET c_gen            ; 13  generic IOCTL

;=====================================================================
; strategy - keep the packet's address
;=====================================================================
strat:
        mov     word ptr cs:[reqptr],bx
        mov     word ptr cs:[reqptr+2],es
        retf

;=====================================================================
; interrupt - do the request, on the driver's own stack: a font loaded
; through the video BIOS can take most of the 256 bytes PM-DOS gives a
; driver.  Not for INIT, whose code that stack lies over, and not for a
; call inside another one, which is already on it.
;=====================================================================
intr:
        pushf
        cli
        push    ax
        xor     ax,ax                   ; AX = 0: stay on the caller's
        cmp     byte ptr cs:[in_drv],0
        jne     in_go
        cmp     word ptr cs:[p_stk],0
        je      in_go
        mov     word ptr cs:[sv_ss],ss
        mov     word ptr cs:[sv_sp],sp
        mov     ax,cs
        mov     ss,ax
        mov     sp,word ptr cs:[p_stk]
        mov     ax,1
in_go:
        push    ax
        inc     byte ptr cs:[in_drv]
        sti
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        push    ds
        push    es
        push    fs
        push    cs
        pop     ds
        cld

        les     bx,dword ptr [reqptr]
        mov     al,es:[bx+RQ_CMD]
        cmp     al,CMD_COUNT
        jae     in_unk
        xor     ah,ah
        mov     si,ax
        shl     si,1
        call    word ptr cmdtab[si]     ; -> AX = the status
        jmp     short in_stat
in_unk:
        mov     ax,ST_UNKNOWN
in_stat:
        les     bx,dword ptr [reqptr]
        mov     es:[bx+RQ_STAT],ax

        pop     fs
        pop     es
        pop     ds
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        cli
        dec     byte ptr cs:[in_drv]
        pop     ax
        or      ax,ax
        jz      in_back
        mov     ss,word ptr cs:[sv_ss]
        mov     sp,word ptr cs:[sv_sp]
in_back:
        pop     ax
        popf
        retf

c_done:
        mov     ax,ST_DONE
        ret
c_unk:
        mov     ax,ST_UNKNOWN
        ret

;=====================================================================
; c_gen - the generic IOCTL.  Category 3 only, and only the code page
; functions: anything else is the console's, which the kernel keeps.
;=====================================================================
c_gen:
        les     bx,dword ptr [reqptr]
        cmp     byte ptr es:[bx+RQ_GCAT],3
        jne     c_unk
        mov     al,es:[bx+RQ_GMINOR]
        les     di,dword ptr es:[bx+RQ_GPKT]    ; ES:DI = the block
        cmp     al,4Ah
        je      g_select
        cmp     al,4Ch
        je      g_start
        cmp     al,4Dh
        je      g_end
        cmp     al,6Ah
        je      g_query
        cmp     al,6Bh
        je      g_list
        jmp     c_unk

g_err:                                  ; AL = the error
        xor     ah,ah
        or      ax,ST_ERROR
        ret

;--- 6Ah: the page on the screen, {2, page}; with none, {2, FFFFh}
;--- and error 7, as 6.22 answers ------------------------------------
g_query:
        mov     ax,[active]
        mov     word ptr es:[di],2
        mov     es:[di+2],ax
        cmp     ax,NOCP
        je      g_nopage
        jmp     c_done
g_nopage:
        mov     al,E_NOPAGE
        jmp     g_err

;--- 6Bh: {length, hardware count, pages, prepare count, pages}, the
;--- first word the room the caller has after it ------------------
g_list:
        mov     ax,[nhw]
        add     ax,[nslot]
        add     ax,2
        shl     ax,1                    ; AX = the bytes after the length
        cmp     es:[di],ax
        jb      g_deverr
        cld
        stosw
        mov     ax,[nhw]
        stosw
        or      ax,ax
        jz      gl_slots
        mov     ax,[hwcp]
        stosw
gl_slots:
        mov     cx,[nslot]
        mov     ax,cx
        stosw
        mov     si,OFFSET slotcp
        rep     movsw
        jmp     c_done
g_deverr:
        mov     al,E_DEVICE
        jmp     g_err

;--- 4Ah: select, {2, page} ------------------------------------------
g_select:
        cmp     byte ptr [dstate],DS_PREP
        je      g_deverr
        cmp     word ptr es:[di],2
        jne     g_deverr
        mov     ax,es:[di+2]
        call    select                  ; -> CF, AL = the error
        jc      g_err
        jmp     c_done

;--- 4Ch: a prepare begins, {flags, length, count, pages}; or with a
;--- count of 0 a refresh: the page on the screen loaded again -------
g_start:
        cmp     byte ptr [dstate],DS_PREP
        jne     gs_new
        call    wr_fail                 ; a prepare left half done
gs_new:
        mov     byte ptr [dstate],DS_IDLE
        mov     cx,es:[di+4]
        or      cx,cx
        jnz     gs_prep
        mov     ax,[active]
        cmp     ax,NOCP
        je      g_deverr
        mov     al,1
        call    show                    ; the font again
        mov     byte ptr [dstate],DS_REFR
        jmp     c_done
gs_prep:
        test    byte ptr es:[di],1      ; a cartridge: there are none
        jnz     g_deverr
        cmp     cx,[nslot]
        ja      g_deverr
        mov     ax,cx
        inc     ax
        shl     ax,1
        cmp     es:[di+2],ax            ; the length has to cover the list
        jb      g_deverr

        ; the list, and whether there is anything in it
        mov     [reqn],cx
        xor     bx,bx
        xor     dx,dx                   ; DX = pages named
gs_copy:
        mov     ax,es:[di+6+bx]
        mov     reqcp[bx],ax
        cmp     ax,NOCP
        je      gs_cnext
        inc     dx
gs_cnext:
        add     bx,2
        loop    gs_copy
        or      dx,dx
        jz      g_deverr

        ; A PAGE TWICE is refused when the file comes, as 6.22 does:
        ; twice in the list, or once in the list and once in a slot the
        ; list keeps
        mov     byte ptr [p_bad],0
        mov     dx,[reqn]
        shl     dx,1                    ; DX = the list's end, in bytes
        xor     si,si                   ; SI = a place in the list, times two
gs_dup:
        mov     ax,reqcp[si]
        cmp     ax,NOCP
        je      gs_dnext
        xor     bx,bx                   ; BX = another slot, times two
gs_dother:
        cmp     bx,si
        je      gs_dskip
        mov     cx,slotcp[bx]           ; what that slot will hold
        cmp     bx,dx
        jae     gs_dcmp
        cmp     word ptr reqcp[bx],NOCP
        je      gs_dcmp
        mov     cx,reqcp[bx]
gs_dcmp:
        cmp     cx,ax
        jne     gs_dskip
        mov     byte ptr [p_bad],1
gs_dskip:
        add     bx,2
        mov     cx,[nslot]
        shl     cx,1
        cmp     bx,cx
        jb      gs_dother
gs_dnext:
        add     si,2
        cmp     si,dx
        jb      gs_dup

        ; the named slots are emptied now and filled as the file comes;
        ; a page on the screen from one of them is no longer there
        mov     ax,[active]
        mov     [oldact],ax
        xor     bx,bx
gs_clear:
        mov     si,bx
        shl     si,1
        mov     byte ptr reqgot[bx],1   ; nothing to read for a kept one
        mov     ax,reqcp[si]
        cmp     ax,NOCP
        je      gs_cnx
        mov     byte ptr reqgot[bx],0
        mov     ax,slotcp[si]
        cmp     ax,[active]
        jne     gs_cfree
        mov     word ptr [active],NOCP
gs_cfree:
        mov     word ptr slotcp[si],NOCP
        mov     byte ptr slotfont[bx],0
gs_cnx:
        inc     bx
        cmp     bx,[reqn]
        jb      gs_clear

        mov     byte ptr [ph],PH_HDR
        xor     eax,eax
        mov     [p_pos],eax
        mov     [p_want],eax
        mov     word ptr [p_need],CPI_HDRLEN
        mov     word ptr [p_fill],0
        mov     byte ptr [dstate],DS_PREP
        jmp     c_done

;--- 4Dh: the prepare is over ----------------------------------------
g_end:
        mov     al,[dstate]
        mov     byte ptr [dstate],DS_IDLE
        cmp     al,DS_REFR
        je      c_done
        cmp     al,DS_FAIL
        je      ge_file
        cmp     al,DS_PREP
        je      ge_prep
        mov     al,E_NOSTART
        jmp     g_err
ge_prep:
        cmp     byte ptr [p_bad],0
        jne     ge_fail
        xor     bx,bx
ge_got:
        cmp     byte ptr reqgot[bx],0
        je      ge_fail                 ; the file ended short of it
        inc     bx
        cmp     bx,[reqn]
        jb      ge_got

        ; every page is in: the slots have their names now
        xor     si,si
ge_name:
        mov     ax,reqcp[si]
        cmp     ax,NOCP
        je      ge_nnext
        mov     slotcp[si],ax
ge_nnext:
        add     si,2
        mov     ax,[reqn]
        shl     ax,1
        cmp     si,ax
        jb      ge_name

        ; the page that was on the screen, if it was prepared again
        cmp     word ptr [active],NOCP
        jne     c_done
        mov     ax,[oldact]
        call    cp_where
        jc      c_done
        mov     ax,[oldact]
        mov     [active],ax
        mov     al,1
        call    show
        jmp     c_done
ge_fail:
        call    wr_fail
        mov     byte ptr [dstate],DS_IDLE
ge_file:
        mov     al,E_FILE
        jmp     g_err

;---------------------------------------------------------------------
; wr_fail - the font file was refused: the slots the prepare named are
;           empty, and so is the screen's page if it was one of them
;           (DOS 4.0's HANDLE_WRITE_ERROR, and 6.22 measured).  All
;           registers kept.
;---------------------------------------------------------------------
wr_fail:
        push    bx
        push    si
        xor     bx,bx
        jmp     short wf_test
wf_one:
        mov     si,bx
        shl     si,1
        cmp     word ptr reqcp[si],NOCP
        je      wf_next
        mov     word ptr slotcp[si],NOCP
        mov     byte ptr slotfont[bx],0
wf_next:
        inc     bx
wf_test:
        cmp     bx,[reqn]
        jb      wf_one
        mov     byte ptr [dstate],DS_FAIL
        pop     si
        pop     bx
        ret

;=====================================================================
; c_iow - an IOCTL write: the next piece of the font file, while a
;         prepare is going on.  Refused once the file has been.
;=====================================================================
c_iow:
        cmp     byte ptr [dstate],DS_FAIL
        je      iw_file
        cmp     byte ptr [dstate],DS_PREP
        jne     c_unk
        cmp     byte ptr [p_bad],0
        jne     iw_bad
        les     bx,dword ptr [reqptr]
        mov     cx,es:[bx+RQ_COUNT]
        lfs     si,dword ptr es:[bx+RQ_BUF]
        call    parse
        jnc     c_done
iw_bad:
        call    wr_fail
iw_file:
        mov     al,E_FILE
        jmp     g_err

;---------------------------------------------------------------------
; parse - CX bytes at FS:SI, the next of the file.  CF if the file is
;         not one this driver can read, or has not got a page asked for.
;
; THE FILE IS READ AS IT COMES, never held: MODE sends it in pieces of
; whatever size it likes.  Each thing in it - the header, the count of
; entries, an entry, a page's info, a font's header - is collected
; into p_buf and then looked at; the bytes before the next thing wanted
; are skipped; a font's bitmaps go straight into their slot.  The file
; has to name things in the order they come, as every .CPI does that
; MS-DOS and PM-DOS have.
;---------------------------------------------------------------------
parse:
        push    es
        push    cs
        pop     es
pa_top:
        or      cx,cx
        jz      pa_ok
        cmp     byte ptr [ph],PH_END
        je      pa_ok                   ; the rest is not needed
        mov     eax,[p_want]
        sub     eax,[p_pos]
        jbe     pa_here
        movzx   edx,cx                  ; skip up to what is wanted
        cmp     eax,edx
        jbe     pa_skip
        mov     eax,edx
pa_skip:
        add     si,ax
        sub     cx,ax
        add     [p_pos],eax
        jmp     pa_top

pa_here:
        cmp     byte ptr [ph],PH_DATA
        je      pa_data
        mov     ax,[p_need]
        sub     ax,[p_fill]
        cmp     ax,cx
        jbe     pa_take
        mov     ax,cx
pa_take:
        mov     di,OFFSET p_buf
        add     di,[p_fill]
        add     [p_fill],ax
        call    pa_copy                 ; AX bytes from FS:SI to ES:DI
        mov     ax,[p_fill]
        cmp     ax,[p_need]
        jb      pa_top                  ; the rest of it in the next write
        call    item
        jc      pa_bad
        jmp     pa_top

pa_data:
        mov     eax,[p_dleft]
        movzx   edx,cx
        cmp     eax,edx
        jbe     pa_dtake
        mov     eax,edx
pa_dtake:
        sub     [p_dleft],eax
        mov     di,[p_dst]
        or      di,di
        jz      pa_dskip
        add     [p_dst],ax
        call    pa_copy
        jmp     short pa_dmore
pa_dskip:
        add     si,ax
        sub     cx,ax
        add     [p_pos],eax
        mov     eax,[p_pos]
        mov     [p_want],eax
pa_dmore:
        cmp     dword ptr [p_dleft],0
        jne     pa_top
        call    font_done
        jc      pa_bad
        jmp     pa_top

pa_ok:
        pop     es
        clc
        ret
pa_bad:
        pop     es
        stc
        ret

; pa_copy - AX bytes from FS:SI to ES:DI, and the file position on by
; as many.  SI, DI and CX moved on; AX and DX lost.
pa_copy:
        push    ds
        push    fs
        pop     ds
        movzx   edx,ax
        sub     cx,ax
        push    cx
        mov     cx,ax
        rep     movsb
        pop     cx
        pop     ds
        add     [p_pos],edx
        mov     edx,[p_pos]
        mov     [p_want],edx
        ret

;---------------------------------------------------------------------
; item - p_buf holds the whole of the thing [ph] says.  Look at it and
;        say what comes next.  CF if the file is wrong.  CX, SI kept.
;---------------------------------------------------------------------
item:
        push    cx
        push    si
        mov     al,[ph]
        cmp     al,PH_HDR
        je      it_hdr
        cmp     al,PH_FIH
        je      it_fih
        cmp     al,PH_ENT
        je      it_ent
        cmp     al,PH_INFO
        je      it_info
        cmp     al,PH_FHDR
        je      it_fhdr
it_bad:
        pop     si
        pop     cx
        stc
        ret
it_ok:
        pop     si
        pop     cx
        clc
        ret

;--- FFh "FONT   ", eight reserved, the pointer count and type, and
;--- where the entries are
it_hdr:
        mov     si,OFFSET p_buf
        mov     di,OFFSET fontsig
        mov     cx,8
        repe    cmpsb
        jne     it_bad
        cmp     word ptr [p_buf+10h],0
        je      it_bad
        cmp     byte ptr [p_buf+12h],1
        jne     it_bad
        mov     eax,dword ptr [p_buf+13h]
        mov     dx,2
        mov     bl,PH_FIH
        call    go_item
        jc      it_bad
        jmp     it_ok

;--- the number of entries, and the first one straight after it
it_fih:
        mov     ax,word ptr [p_buf]
        or      ax,ax
        jz      it_bad
        mov     [p_left],ax
        mov     eax,[p_pos]
        mov     dx,CPI_ENTLEN
        mov     bl,PH_ENT
        call    go_item
        jc      it_bad
        jmp     it_ok

;--- an entry: the next one's offset, the device, its type name, the
;--- code page, and where the page's fonts are
it_ent:
        dec     word ptr [p_left]
        mov     eax,dword ptr [p_buf+2]
        mov     [p_next],eax
        cmp     word ptr [p_buf+6],1    ; a screen
        jne     it_enext
        mov     si,OFFSET p_buf+8
        mov     di,OFFSET typnam
        mov     cx,8
        repe    cmpsb
        jne     it_enext
        mov     ax,word ptr [p_buf+16]
        xor     bx,bx
it_efind:
        mov     si,bx
        shl     si,1
        cmp     reqcp[si],ax
        jne     it_eno
        cmp     byte ptr reqgot[bx],0
        je      it_ewant
it_eno:
        inc     bx
        cmp     bx,[reqn]
        jb      it_efind
it_enext:
        call    next_ent
        jc      it_bad
        jmp     it_ok
it_ewant:
        mov     [p_slot],bx
        mov     eax,dword ptr [p_buf+24]
        mov     dx,6
        mov     bl,PH_INFO
        call    go_item
        jc      it_bad
        jmp     it_ok

;--- a page's info: FONT's version 1, the number of fonts
it_info:
        cmp     word ptr [p_buf],1
        jne     it_bad
        mov     ax,word ptr [p_buf+2]
        mov     [p_nfont],ax
        or      ax,ax
        jz      it_ipage
        mov     eax,[p_pos]
        mov     dx,FHDR_LEN
        mov     bl,PH_FHDR
        call    go_item
        jc      it_bad
        jmp     it_ok
it_ipage:
        call    page_done
        jc      it_bad
        jmp     it_ok

;--- a font: height, width, the aspect, the number of characters.  An
;--- 8-wide one of 256 characters at a height this card takes goes
;--- into its place in the slot, header and all; any other is skipped
it_fhdr:
        movzx   eax,byte ptr [p_buf]    ; height x characters x the
        movzx   edx,word ptr [p_buf+4]  ; bytes in a row, (width+7)/8,
        imul    eax,edx                 ; so that the walk skips a font
        movzx   edx,byte ptr [p_buf+1]  ; of any width whole
        add     edx,7
        shr     edx,3
        imul    eax,edx
        mov     [p_dleft],eax
        mov     word ptr [p_dst],0
        cmp     byte ptr [p_buf+1],8
        jne     it_fgo
        cmp     word ptr [p_buf+4],256
        jne     it_fgo
        mov     al,byte ptr [p_buf]
        xor     bx,bx
it_fsz:
        cmp     bx,[nfont]
        jae     it_fgo
        cmp     fsize[bx],al
        je      it_fhave
        inc     bx
        jmp     it_fsz
it_fhave:
        mov     [p_font],bl
        shl     bx,1
        mov     di,foff[bx]
        mov     ax,[p_slot]
        mul     word ptr [slotlen]
        add     di,ax
        add     di,[slot0]
        mov     [p_dst],di
        sub     di,FHDR_LEN
        mov     si,OFFSET p_buf
        mov     cx,FHDR_LEN
        rep     movsb
it_fgo:
        mov     byte ptr [ph],PH_DATA
        cmp     dword ptr [p_dleft],0
        jne     it_ok
        call    font_done
        jc      it_bad
        jmp     it_ok

fontsig     db  0FFh,'FONT   '

;---------------------------------------------------------------------
; go_item - the next thing is DX bytes at file offset EAX, of kind BL.
;           CF if that is behind what has been read already.
;---------------------------------------------------------------------
go_item:
        cmp     eax,[p_pos]
        jb      gi_back
        mov     [p_want],eax
        mov     [p_need],dx
        mov     word ptr [p_fill],0
        mov     [ph],bl
        clc
        ret
gi_back:
        stc
        ret

;---------------------------------------------------------------------
; font_done - a font's bitmaps are all in (or skipped).  Then the next
;             font of the page, or the page is done.  CF as go_item.
;---------------------------------------------------------------------
font_done:
        cmp     word ptr [p_dst],0
        je      fd_next
        push    cx
        mov     cl,[p_font]
        mov     al,1
        shl     al,cl
        pop     cx
        mov     bx,[p_slot]
        or      slotfont[bx],al
fd_next:
        dec     word ptr [p_nfont]
        jz      page_done
        mov     eax,[p_pos]
        mov     dx,FHDR_LEN
        mov     bl,PH_FHDR
        jmp     go_item

;---------------------------------------------------------------------
; page_done - a page asked for has been read.  When every one has, the
;             rest of the file is not looked at.  CF as next_ent.
;---------------------------------------------------------------------
page_done:
        mov     bx,[p_slot]
        mov     byte ptr reqgot[bx],1
        xor     bx,bx
pd_all:
        cmp     byte ptr reqgot[bx],0
        je      next_ent
        inc     bx
        cmp     bx,[reqn]
        jb      pd_all
        mov     byte ptr [ph],PH_END
        clc
        ret

;---------------------------------------------------------------------
; next_ent - on to the next entry; CF if there is none and a page asked
;            for was not in the file
;---------------------------------------------------------------------
next_ent:
        cmp     word ptr [p_left],0
        je      ne_none
        mov     eax,[p_next]
        mov     dx,CPI_ENTLEN
        mov     bl,PH_ENT
        jmp     go_item
ne_none:
        stc
        ret

;=====================================================================
; THE SCREEN
;=====================================================================

;---------------------------------------------------------------------
; cp_where - AX = a code page.  CF clear if it is here: SI = its slot
;            times two, or NOCP for the hardware page.  AX kept; any DS.
;---------------------------------------------------------------------
cp_where:
        cmp     ax,NOCP
        je      cw_no
        cmp     word ptr cs:[nhw],0
        je      cw_slots
        cmp     ax,cs:[hwcp]
        jne     cw_slots
        mov     si,NOCP
        clc
        ret
cw_slots:
        push    cx
        mov     cx,cs:[nslot]
        xor     si,si
        jcxz    cw_none
cw_one:
        cmp     cs:slotcp[si],ax
        je      cw_have
        add     si,2
        loop    cw_one
cw_none:
        pop     cx
cw_no:
        stc
        ret
cw_have:
        pop     cx
        clc
        ret

;---------------------------------------------------------------------
; mode_need - what the mode set now wants: DL = the height of the font
;             (0: nothing to do here), DH = MK_*.  Nothing else changed.
;---------------------------------------------------------------------
mode_need:
        push    ax
        push    es
        mov     ax,40h
        mov     es,ax
        mov     al,es:[B_MODE]
        and     al,7Fh
        xor     dx,dx
        cmp     al,3
        jbe     mn_text
        cmp     al,7
        je      mn_text
        mov     dx,(MK_GFX8 SHL 8) + 8
        cmp     al,6
        jbe     mn_out                  ; 4, 5, 6
        cmp     al,0Dh
        je      mn_out
        cmp     al,0Eh
        je      mn_out
        cmp     al,13h
        je      mn_out
        mov     dx,(MK_GFX SHL 8) + 14
        cmp     al,0Fh
        je      mn_out
        cmp     al,10h
        je      mn_out
        mov     dx,(MK_GFX SHL 8) + 16
        cmp     al,11h
        je      mn_out
        cmp     al,12h
        je      mn_out
        xor     dx,dx                   ; a mode this driver does not know
        jmp     short mn_out
mn_text:
        mov     dl,es:[B_POINTS]
        mov     dh,MK_TEXT
mn_out:
        pop     es
        pop     ax
        ret

;---------------------------------------------------------------------
; act_font - DL = a height.  CF clear if the page on the screen is a
;            prepared one with a font of that height: BP = the font, in
;            this segment.  Nothing else changed; any DS.
;---------------------------------------------------------------------
act_font:
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        mov     ax,cs:[active]
        call    cp_where
        jc      af_no
        cmp     si,NOCP
        je      af_no                   ; the hardware's own
        xor     bx,bx
af_size:
        cmp     bx,cs:[nfont]
        jae     af_no
        cmp     cs:fsize[bx],dl
        je      af_have
        inc     bx
        jmp     af_size
af_have:
        mov     cl,bl
        mov     al,1
        shl     al,cl                   ; the font's bit
        shr     si,1
        test    cs:slotfont[si],al
        jz      af_no
        mov     ax,si
        mul     word ptr cs:[slotlen]
        shl     bx,1
        add     ax,cs:foff[bx]
        add     ax,cs:[slot0]
        mov     bp,ax
        clc
        jmp     short af_out
af_no:
        stc
af_out:
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

;---------------------------------------------------------------------
; bios - the video BIOS as it was before this driver, without coming
;        back through the driver's own INT 10h code
;---------------------------------------------------------------------
bios:
        pushf
        call    dword ptr cs:[old10]
        ret

;---------------------------------------------------------------------
; load_font - CS:BP = a font of DL lines, into character block BL with
;             AX=1100h, which leaves the rows as they are.  All kept.
;---------------------------------------------------------------------
load_font:
        pusha
        push    es
        push    cs
        pop     es
        mov     ax,1100h
        mov     bh,dl
        mov     cx,256
        xor     dx,dx
        call    bios
        pop     es
        popa
        ret

;---------------------------------------------------------------------
; set_vec - vector AL = CS:BP.  All kept.
;---------------------------------------------------------------------
set_vec:
        push    bx
        push    es
        xor     bx,bx
        mov     es,bx
        mov     bl,al
        shl     bx,2
        cli
        mov     es:[bx],bp
        mov     es:[bx+2],cs
        sti
        pop     es
        pop     bx
        ret

;---------------------------------------------------------------------
; show - put the page on the screen as the mode wants it.  AL = 1 from
;        a select or a refresh: the card's font is the BIOS's own then
;        too for the hardware page, and the cursor is kept; AL = 0 after
;        a mode set, when the BIOS has just loaded its own.  All kept;
;        any DS.
;---------------------------------------------------------------------
show:
        pusha
        push    es
        mov     ah,al                   ; AH = from a select
        call    mode_need
        or      dl,dl
        jz      sh_out
        call    act_font
        jc      sh_rom
        cmp     dh,MK_TEXT
        jne     sh_gfx
        ; the page's font into block 0, and block 0 on the screen
        or      ah,ah
        jz      sh_load
        push    40h
        pop     es
        mov     cx,es:[B_CURTYPE]
        xor     bl,bl
        call    load_font
        mov     ah,1                    ; and the cursor as it was
        call    bios
        jmp     short sh_blk
sh_load:
        xor     bl,bl
        call    load_font
sh_blk:
        mov     ax,1103h
        xor     bl,bl
        call    bios
        jmp     sh_out
sh_gfx:
        mov     al,43h
        call    set_vec
        cmp     dh,MK_GFX8
        jne     sh_out
        add     bp,8 * 128
        mov     al,1Fh
        call    set_vec
        jmp     sh_out

        ; NO FONT OF THE PAGE'S FOR THIS: the BIOS's.  After a mode set it
        ; is in already; from a select of the hardware page it is put back.
sh_rom:
        cmp     dh,MK_TEXT
        je      sh_romtxt
        cmp     dh,MK_GFX8
        jne     sh_rom43
        xor     bx,bx
        mov     es,bx
        mov     bx,cs
        cmp     es:[1Fh*4+2],bx         ; a page's 1Fh table goes
        jne     sh_rom43
        mov     bx,word ptr cs:[rom1f]
        mov     cx,word ptr cs:[rom1f+2]
        cli
        mov     es:[1Fh*4],bx
        mov     es:[1Fh*4+2],cx
        sti
sh_rom43:
        or      ah,ah
        jz      sh_out
        mov     bh,6                    ; 1130h: the BIOS's 8x16
        cmp     dl,16
        je      sh_romvec
        mov     bh,2                    ; ...8x14
        cmp     dl,14
        je      sh_romvec
        mov     bh,3                    ; ...8x8
sh_romvec:
        mov     ax,1130h
        call    bios                    ; -> ES:BP, and CX and DL lost
        mov     ax,es
        xor     bx,bx
        mov     es,bx
        cli
        mov     es:[43h*4],bp
        mov     es:[43h*4+2],ax
        sti
        jmp     sh_out
sh_romtxt:
        or      ah,ah
        jz      sh_out
        mov     al,04h                  ; 1104h: the BIOS's 8x16
        cmp     dl,16
        je      sh_romld
        mov     al,01h                  ; 1101h: 8x14
        cmp     dl,14
        je      sh_romld
        mov     al,02h                  ; 1102h: 8x8
        cmp     dl,8
        jne     sh_out
sh_romld:
        mov     ah,11h
        xor     bl,bl
        call    bios
        push    40h                     ; the cursor shape again: CX
        pop     es                      ; and ES are not the BIOS's to
        mov     cx,es:[B_CURTYPE]       ; keep across function 11h
        mov     ah,1
        call    bios
        mov     ax,1103h
        xor     bl,bl
        call    bios
sh_out:
        pop     es
        popa
        ret

;---------------------------------------------------------------------
; select - AX = the code page to put on the screen.  CF and AL = the
;          error if it cannot be: not here, or (DOS 4.0's TEST_CP) a
;          prepared page without the font this mode needs.  The page on
;          the screen already is not loaded again, as in DOS 4.0.
;---------------------------------------------------------------------
select:
        push    bp
        push    dx
        push    si
        cmp     ax,NOCP                 ; FFFFh is no page: not here,
        je      se_nopage               ; even when none is selected
        cmp     ax,[active]
        je      se_ok
        call    cp_where
        jc      se_nopage
        cmp     si,NOCP
        je      se_set                  ; the hardware page
        call    mode_need
        or      dl,dl
        jz      se_set
        push    word ptr [active]
        mov     [active],ax
        call    act_font
        pop     word ptr [active]
        jc      se_nopage
se_set:
        mov     [active],ax
        mov     al,1
        call    show
se_ok:
        pop     si
        pop     dx
        pop     bp
        clc
        ret
se_nopage:
        mov     al,E_NOPAGE
        pop     si
        pop     dx
        pop     bp
        stc
        ret

;=====================================================================
; i10 - INT 10h.  After a mode set and the BIOS's own font loads the
; page's font goes in again; 1130h is answered with the page's fonts.
; Everything else goes straight on.
;=====================================================================
i10:
        or      ah,ah
        jz      i10_mode
        cmp     ah,11h
        jne     i10_on
        cmp     al,30h
        je      i10_info
        cmp     al,01h
        je      i10_load
        cmp     al,02h
        je      i10_load
        cmp     al,04h
        je      i10_load
        cmp     al,11h
        je      i10_load
        cmp     al,12h
        je      i10_load
        cmp     al,14h
        je      i10_load
i10_on:
        jmp     dword ptr cs:[old10]

i10_mode:
        call    bios
        push    ax
        xor     al,al
        call    show
        pop     ax
        iret

        ; 11h AL=01h/11h 8x14, 02h/12h 8x8, 04h/14h 8x16, into block BL
i10_load:
        pusha
        call    bios
        popa
        pusha
        mov     dl,14
        test    al,01h
        jnz     i10_lh
        mov     dl,8
        test    al,02h
        jnz     i10_lh
        mov     dl,16
i10_lh:
        call    act_font
        jc      i10_lout
        and     bl,7
        call    load_font
i10_lout:
        popa
        iret

        ; 1130h: BH=2 the 8x14, 3 the 8x8, 6 the 8x16 - the page's
i10_info:
        push    bx
        call    bios
        pop     bx
        push    dx
        mov     dl,14
        cmp     bh,2
        je      i10_ih
        mov     dl,8
        cmp     bh,3
        je      i10_ih
        mov     dl,16
        cmp     bh,6
        jne     i10_iout
i10_ih:
        push    bp
        call    act_font
        jc      i10_inot
        add     sp,2                    ; the page's: ES:BP = it
        push    cs
        pop     es
        pop     dx
        iret
i10_inot:
        pop     bp
i10_iout:
        pop     dx
        iret

;=====================================================================
; i2f - INT 2Fh AH=ADh, the code page driver's own
;=====================================================================
i2f:
        cmp     ah,0ADh
        jne     i2f_on
        cmp     al,00h
        je      i2f_inst
        cmp     al,01h
        je      i2f_sel
        cmp     al,02h
        je      i2f_which
        cmp     al,03h
        je      i2f_lists
        cmp     al,10h
        je      i2f_8x8
i2f_on:
        jmp     dword ptr cs:[old2f]

i2f_inst:
        mov     ax,0FFFFh
        mov     bx,0100h
        jmp     i2f_ok

        ; 01h: select BX.  AX = 1, or 0 and CF (6.22 measured)
i2f_sel:
        push    ds
        push    cs
        pop     ds
        cmp     byte ptr [dstate],DS_PREP
        je      i2f_self
        mov     ax,bx
        call    select
        jc      i2f_self
        pop     ds
        mov     ax,1
        jmp     i2f_ok
i2f_self:
        pop     ds
        xor     ax,ax
        jmp     i2f_cf

        ; 02h: BX = the page, or CF, AX = 1 and BX = FFFFh
i2f_which:
        mov     bx,cs:[active]
        cmp     bx,NOCP
        jne     i2f_ok
        mov     ax,1
        jmp     i2f_cf

        ; 03h: ES:DI, CX bytes of room -> the counts and the lists
i2f_lists:
        push    ax
        push    cx
        push    si
        push    di
        push    ds
        push    cs
        pop     ds
        mov     ax,[nhw]
        add     ax,[nslot]
        add     ax,3
        shl     ax,1
        cmp     cx,ax
        jb      i2f_lsmall
        cld
        mov     ax,[nslot]
        stosw
        mov     ax,[nfont]
        stosw
        mov     ax,[nhw]
        stosw
        or      ax,ax
        jz      i2f_lslots
        mov     ax,[hwcp]
        stosw
i2f_lslots:
        mov     cx,[nslot]
        mov     si,OFFSET slotcp
        rep     movsw
        pop     ds
        pop     di
        pop     si
        pop     cx
        pop     ax
        jmp     i2f_ok
i2f_lsmall:
        pop     ds
        pop     di
        pop     si
        pop     cx
        pop     ax
        jmp     i2f_cf

        ; 10h: has the page an 8x8 font?  The hardware page, or none,
        ; is the BIOS's, which has
i2f_8x8:
        push    ax
        push    si
        mov     ax,cs:[active]
        call    cp_where
        jc      i2f_8yes
        cmp     si,NOCP
        je      i2f_8yes
        push    bp
        push    dx
        mov     dl,8
        call    act_font
        pop     dx
        pop     bp
        pop     si
        pop     ax
        jc      i2f_cf
        jmp     i2f_ok
i2f_8yes:
        pop     si
        pop     ax

i2f_ok:
        push    bp
        mov     bp,sp
        and     byte ptr [bp+6],0FEh
        pop     bp
        iret
i2f_cf:
        push    bp
        mov     bp,sp
        or      byte ptr [bp+6],01h
        pop     bp
i2f_iret:
        iret

;=====================================================================
; Past here: the driver's stack and the slots once INIT has run.
;=====================================================================
endres:

;=====================================================================
; c_init - read the DEVICE= line, find the card, hook INT 10h and 2Fh.
;
; A LINE THAT IS WRONG LOADS NOTHING, and says so in 6.22's words: one
; of the three messages, and no error status, because 6.22 said nothing
; more than that and PM-DOS's own "Device driver failed to initialize"
; would be a second message for one mistake.
;=====================================================================
c_init:
        les     bx,dword ptr [reqptr]
        push    ds
        lds     si,dword ptr es:[bx+RQ_ARG]
        call    parse_line              ; -> AX = a message, or 0
        pop     ds
        or      ax,ax
        jnz     ci_say

        ; the card: a VGA has three sizes, an EGA two, anything else none
        mov     ax,1A00h
        int     10h
        cmp     al,1Ah
        jne     ci_ega
        cmp     bl,7
        je      ci_vga
        cmp     bl,8
        je      ci_vga
ci_ega:
        mov     ah,12h
        mov     bl,10h
        int     10h
        cmp     bl,10h
        je      ci_cannot
        mov     word ptr [fsize],080Eh  ; 14, 8
        mov     cx,2
        jmp     short ci_card
ci_vga:
        mov     word ptr [fsize],0E10h  ; 16, 14
        mov     byte ptr [fsize+2],8
        mov     cx,3
ci_card:
        cmp     word ptr [nfont],NOCP   ; m not given: all of them
        jne     ci_m
        mov     [nfont],cx
ci_m:
        cmp     [nfont],cx
        jbe     ci_mok
        mov     [nfont],cx
ci_mok:
        cmp     word ptr [nslot],0
        je      ci_layout
        cmp     word ptr [nfont],0
        je      ci_cannot

        ; A SLOT: each font with its header in front, largest first
ci_layout:
        xor     bx,bx
        xor     ax,ax
ci_font:
        cmp     bx,[nfont]
        jae     ci_slen
        add     ax,FHDR_LEN
        mov     si,bx
        shl     si,1
        mov     foff[si],ax
        movzx   dx,fsize[bx]
        shl     dx,8                    ; 256 characters
        add     ax,dx
        inc     bx
        jmp     ci_font
ci_slen:
        mov     [slotlen],ax

        ; the stack, then the slots, past endres; all of it inside the
        ; segment and inside what the kernel says is there
        mov     ax,OFFSET endres + STK_LEN
        mov     [p_stk],0               ; set below, when it is ours
        mov     [slot0],ax
        movzx   eax,word ptr [slotlen]
        movzx   edx,word ptr [nslot]
        imul    eax,edx
        movzx   edx,word ptr [slot0]
        add     eax,edx
        cmp     eax,0FFF0h
        ja      ci_nomem
        mov     edi,eax                 ; EDI = the end, in this segment
        les     bx,dword ptr [reqptr]
        movzx   edx,word ptr es:[bx+RQ_END+2]
        shl     edx,4
        movzx   ecx,word ptr es:[bx+RQ_END]
        add     edx,ecx                 ; EDX = the end of what is there
        mov     ax,cs
        movzx   ecx,ax
        shl     ecx,4
        add     ecx,edi
        cmp     ecx,edx
        ja      ci_nomem

        ; THE VECTORS LAST, once the driver is ready for the calls
        mov     ax,351Fh
        int     21h
        mov     word ptr [rom1f],bx
        mov     word ptr [rom1f+2],es
        mov     ax,3510h
        int     21h
        mov     word ptr [old10],bx
        mov     word ptr [old10+2],es
        mov     ax,352Fh
        int     21h
        mov     word ptr [old2f],bx
        mov     word ptr [old2f+2],es
        mov     ax,es
        or      ax,bx
        jnz     ci_2f
        mov     word ptr [old2f],OFFSET i2f_iret
        mov     word ptr [old2f+2],cs
ci_2f:
        mov     dx,OFFSET i10
        mov     ax,2510h
        int     21h
        mov     dx,OFFSET i2f
        mov     ax,252Fh
        int     21h

        mov     word ptr [cmdtab],OFFSET c_unk  ; INIT is not here to run twice
        mov     ax,[slot0]
        mov     [p_stk],ax              ; the stack is the bytes below slot 0
        les     bx,dword ptr [reqptr]
        mov     word ptr es:[bx+RQ_END],di
        mov     es:[bx+RQ_END+2],cs
        mov     byte ptr es:[bx+RQ_UNITS],0
        mov     ax,ST_DONE
        ret

ci_nomem:
        mov     ax,OFFSET msg_nomem
        jmp     short ci_say
ci_cannot:
        mov     ax,OFFSET msg_cannot
ci_say:
        mov     dx,ax
        mov     ah,09h
        int     21h
        les     bx,dword ptr [reqptr]
        mov     word ptr es:[bx+RQ_END],0
        mov     es:[bx+RQ_END+2],cs
        mov     byte ptr es:[bx+RQ_UNITS],0
        mov     ax,ST_DONE
        ret

;---------------------------------------------------------------------
; parse_line - DS:SI = the DEVICE= line, from the driver's own path.
;              -> AX = the message to say and refuse with, or 0, and
;              [typnam], [hwcp] and [nhw], [nslot], [nfont] (NOCP for
;              "all the card has") set.  DS is the line's here; the
;              driver's own data is reached through CS.
;
; 6.22's rules, measured line by line: inside the brackets up to three
; items, each followed by a comma or by blanks; an empty item is the
; default; the third may be (n) or (n,m) or (n,).  Digits only in a
; number, and only its low word kept (99999 is 869Fh).  A type is any
; run of letters and the rest that is not a blank, comma or bracket,
; and has to be EGA, LCD, CGA or MONO.  Anything after the closing
; bracket but blanks and commas is wrong.
;---------------------------------------------------------------------
parse_line:
        mov     word ptr cs:[nslot],1
        mov     word ptr cs:[nfont],NOCP
        call    pl_blanks
        ; past the driver's own path
pl_path:
        call    pl_end
        jz      pl_syntax
        mov     al,[si]
        cmp     al,' '
        je      pl_con
        cmp     al,9
        je      pl_con
        inc     si
        jmp     pl_path
pl_con:
        call    pl_blanks
        mov     ax,[si]
        and     ax,0DFDFh
        cmp     ax,4F43h                ; "CO"
        jne     pl_syntax
        mov     al,[si+2]
        and     al,0DFh
        cmp     al,'N'
        jne     pl_syntax
        add     si,3
        cmp     byte ptr [si],':'
        jne     pl_eq
        inc     si
pl_eq:
        call    pl_blanks
        cmp     byte ptr [si],'='
        jne     pl_syntax
        inc     si
        call    pl_blanks
        cmp     byte ptr [si],'('
        jne     pl_syntax
        inc     si

        ; the items: DI counts them
        xor     di,di
        mov     word ptr cs:[pl_type],0
pl_item:
        call    pl_blanks
        mov     al,[si]
        cmp     al,')'
        je      pl_close
        inc     di
        cmp     di,3
        ja      pl_syntax
        cmp     al,','
        je      pl_sep                  ; an empty one
        call    pl_end
        jz      pl_syntax
        cmp     di,1
        je      pl_typeit
        cmp     di,2
        je      pl_hwit
        ; the third: n, (n), (n,), (n,m)
        cmp     al,'('
        je      pl_pair
        call    pl_num
        jc      pl_syntax
        mov     cs:[nslot],ax
        jmp     short pl_after
pl_pair:
        inc     si
        call    pl_blanks
        call    pl_num
        jc      pl_syntax
        mov     cs:[nslot],ax
        call    pl_blanks
        cmp     byte ptr [si],','
        jne     pl_pclose
        inc     si
        call    pl_blanks
        cmp     byte ptr [si],')'
        je      pl_pclose
        call    pl_num
        jc      pl_syntax
        mov     cs:[nfont],ax
        call    pl_blanks
pl_pclose:
        cmp     byte ptr [si],')'
        jne     pl_syntax
        inc     si
        jmp     short pl_after
pl_hwit:
        call    pl_num
        jc      pl_syntax
        mov     cs:[hwcp],ax
        mov     word ptr cs:[nhw],1
        jmp     short pl_after
pl_typeit:
        mov     cs:[pl_type],si         ; where it starts
pl_tchar:
        mov     al,[si]
        cmp     al,' '
        je      pl_tend
        cmp     al,9
        je      pl_tend
        cmp     al,','
        je      pl_tend
        cmp     al,'('
        je      pl_tend
        cmp     al,')'
        je      pl_tend
        call    pl_end
        jz      pl_tend
        inc     si
        jmp     pl_tchar
pl_tend:
        mov     ax,si
        sub     ax,cs:[pl_type]
        mov     cs:[pl_tlen],ax
pl_after:
        call    pl_blanks
        mov     al,[si]
        cmp     al,')'
        je      pl_close
        cmp     al,','
        je      pl_sep
        call    pl_end
        jz      pl_syntax
        jmp     pl_item                 ; a blank was the separator
pl_sep:
        inc     si
        jmp     pl_item

        ; after the brackets, blanks and commas only
pl_close:
        inc     si
pl_tail:
        call    pl_end
        jz      pl_judge
        mov     al,[si]
        inc     si
        cmp     al,' '
        je      pl_tail
        cmp     al,9
        je      pl_tail
        cmp     al,','
        je      pl_tail
        jmp     short pl_syntax

        ; RIGHT IN FORM.  Now the values, in 6.22's order of complaint.
pl_judge:
        cmp     word ptr cs:[nslot],SLOT_MAX
        ja      pl_toomany
        call    pl_typechk
        jc      pl_cannot
        cmp     word ptr cs:[nhw],0
        je      pl_ok
        cmp     word ptr cs:[hwcp],NOCP
        je      pl_cannot
pl_ok:
        xor     ax,ax
        ret
pl_syntax:
        mov     ax,OFFSET msg_syntax
        ret
pl_toomany:
        mov     ax,OFFSET msg_toomany
        ret
pl_cannot:
        mov     ax,OFFSET msg_cannot
        ret

; pl_typechk - the type in [pl_type], [pl_tlen] bytes long (none: EGA)
; is one of the four; its name, blank padded, to [typnam].  CF if not.
pl_typechk:
        push    si
        push    di
        push    es
        mov     cx,cs:[pl_tlen]
        cmp     word ptr cs:[pl_type],0
        je      pt_ok                   ; none given: EGA
        jcxz    pt_ok
        cmp     cx,4
        ja      pt_bad
        mov     si,cs:[pl_type]
        push    cs
        pop     es
        mov     di,OFFSET pl_name
        mov     dword ptr es:[di],20202020h     ; four blanks
        push    cx
pt_copy:
        lodsb
        cmp     al,'a'
        jb      pt_upper
        cmp     al,'z'
        ja      pt_upper
        sub     al,20h
pt_upper:
        stosb
        loop    pt_copy
        pop     cx
        mov     eax,dword ptr cs:[pl_name]
        mov     di,OFFSET pl_types
pt_find:
        cmp     dword ptr cs:[di],0
        je      pt_bad
        cmp     cs:[di],eax
        je      pt_have
        add     di,4
        jmp     pt_find
pt_have:
        mov     dword ptr cs:[typnam],eax
pt_ok:
        pop     es
        pop     di
        pop     si
        clc
        ret
pt_bad:
        pop     es
        pop     di
        pop     si
        stc
        ret

; pl_num - a number of digits at SI -> AX, its low word; CF if there
; are no digits, or something other than a digit ends it before a
; blank, comma or bracket
pl_num:
        xor     edx,edx
        xor     cx,cx                   ; digits seen
pn_one:
        movzx   eax,byte ptr [si]
        sub     al,'0'
        cmp     al,9
        ja      pn_end
        imul    edx,edx,10
        add     edx,eax
        inc     si
        inc     cx
        jmp     pn_one
pn_end:
        jcxz    pn_bad
        mov     al,[si]
        cmp     al,' '
        je      pn_ok
        cmp     al,9
        je      pn_ok
        cmp     al,','
        je      pn_ok
        cmp     al,')'
        je      pn_ok
        call    pl_end
        jz      pn_ok
pn_bad:
        stc
        ret
pn_ok:
        mov     ax,dx
        clc
        ret

; pl_blanks - SI past blanks and tabs
pl_blanks:
        cmp     byte ptr [si],' '
        je      pb_one
        cmp     byte ptr [si],9
        jne     pb_out
pb_one:
        inc     si
        jmp     pl_blanks
pb_out:
        ret

; pl_end - ZF if SI is at the end of the line
pl_end:
        push    ax
        mov     al,[si]
        or      al,al
        jz      pe_out
        cmp     al,13
        je      pe_out
        cmp     al,10
pe_out:
        pop     ax
        ret

pl_type     dw  0
pl_tlen     dw  0
pl_name     db  '    '
pl_types    db  'EGA LCD CGA MONO'
            dd  0

msg_syntax  db  'Invalid syntax on DISPLAY.SYS code page driver',13,10,'$'
msg_cannot  db  'CON code page driver cannot be initialized',13,10,'$'
msg_toomany db  'Too many code pages specified',13,10,'$'
msg_nomem   db  'Insufficient memory',13,10,'$'

_DY     ENDS

; An empty stack segment, which only tells wlink there is no other: the
; stack is the driver's own (intr), or its caller's
_STK    SEGMENT PARA STACK USE16 'STACK'
_STK    ENDS

        END     header
