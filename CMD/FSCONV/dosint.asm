;
; DOSINT.ASM - entry point, INT 21h thunk and ^C handler of FSCONV.EXE,
; the PM-DOS native program.  Open Watcom WASM.
;
; The program links no C runtime, so this is its whole startup (the
; D32CRT.INC macros say what each piece does).  It is the start of a
; D32 image: the kernel loads the file whole at slot offset 2000h and
; enters at the offset the header names, so this module is FIRST on
; the link line and the header is the first thing in it.  There is no
; STACK segment - PM-DOS puts the stack at the top of the slot and sizes
; it from the header.
;
; ^C: while FSCONV asks its question, ^C ends it at once (break_exit),
; before anything has been written.  Otherwise the handler raises
; _break_hit and DOS carries on: MAIN.C looks at the flag while the
; drive is only being read, and never once writing has begun.  A
; conversion stopped half way would be a drive that is sound, but
; stopping it is no help to anyone.
;
        .386p
        .model  flat

        include pmdos.inc
        include d32crt.inc

D32STACK        equ     10000h          ; no recursion; sector buffers

        extrn   _dos_entry:near
        extrn   _edata:byte
        extrn   _end:byte

        .code

        D32_HEAD SLOT_IMAGE,<OFFSET start>,0,D32STACK

        D32C_START 4CFFh

        public  _int21
        D32C_INT _int21, 21h

        extrn   _break_exit:near
        public  _break_handler
_break_handler proc near
        mov     byte ptr ds:[_break_hit],1
        cmp     byte ptr ds:[_in_prompt],0
        je      bh_ret
        cld
        call    _break_exit             ; does not return
bh_ret:
        iretd
_break_handler endp

        .data
saved_esp       dd      0
        public  _break_hit
        public  _in_prompt
_break_hit      db      0
_in_prompt      db      0,0,0

; THE LAST BYTES OF THE IMAGE: wlink's raw output ends at the last byte
; anything initialized, so without them the BSS would not be in the
; file and the kernel would build its 48h heap on top of it.  The link
; orders class D32END after BSS.
D32END  segment dword public 'D32END'
        db      'D32END',0,0
D32END  ends

; the whole image is one group: wlink's raw writer keeps the gaps
; between segments inside a group only
DGROUP  group   _TEXT, D32END

        end     start
