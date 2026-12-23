;=====================================================================
; KEYBD.INC - PS/2 keyboard driver (scan code set 1)
;
; The IRQ 1 handler translates make codes into an ASCII/scan-code pair
; and drops it in a ring buffer.  We do not go through the BIOS, so
; this keeps working with the machine in protected mode.
;
; AND THE RING IS THE BIOS'S OWN, at 40:1E, which it was not until
; v0.34.  This driver kept a private 32-entry buffer and left the BDA
; alone, and the consequence is the same one v0.32 found for the timer
; wearing different clothes: OWNING AN INTERRUPT MEANS OWNING WHAT THE
; BIOS'S HANDLER DID.  IRQ 1 belongs to this code, so the ROM's INT 09h
; never runs, so nothing ever wrote 40:1A, 40:1C or the sixteen words
; between them.
;
; A 16-bit program asking for a key does it through INT 16h, which is
; reflected to the ROM, which looks at exactly those bytes - finds head
; equal to tail, concludes no key has been pressed, and waits.  It
; waits for ever, because the thing that would have changed its mind is
; the handler that no longer exists.  Every full-screen DOS program
; hung at its first keystroke; a 486 with MSD on it is where that was
; found, and "16-bit programs stopped working" is what it looked like
; from outside.  Programs that read 40:17 for the shift state, or peek
; at 40:1A themselves rather than calling anybody, were being lied to
; by the same silence.
;
; So there is ONE buffer now and it is the machine's.  The kernel's
; console reads it, the BIOS reads it, and a program reading it
; directly reads it - which also means the shell and a DOS box cannot
; disagree about what was typed, the way two buffers eventually would.
; The private one is deleted rather than mirrored, for the reason
; tick_count was deleted: a copy is a thing that can drift.
;
; AND A GUEST THAT HOOKS INT 09h ITSELF GETS THE INTERRUPT.  Filling
; the ring answers every program that asks the BIOS for a key, and
; answers none of the ones that ask the KEYBOARD - the full-screen
; programs that put their own handler on INT 09h because they want key
; up as well as key down, or a hot key that works while they are busy,
; or the raw scan code the ring cannot carry.  Those programs saw
; nothing at all: this driver had already taken the byte off port 60h
; before the guest could have looked, and no INT 09h was ever delivered
; into the box.  MSD is the one that showed it - it comes up, reports
; the machine correctly, and will not take a keystroke.
;
; The rule the split follows is ONE CONSUMER PER KEYSTROKE, decided at
; the instant the interrupt arrives, by asking whether a box is running
; and whether its INT 09h is still the ROM's:
;
;   NO BOX RUNNING, or the vector is the ROM's own - this driver
;   decodes the key and puts it in the ring, exactly as before.  That
;   is every case that worked in v0.34 and v0.35, and it still takes
;   the same path.
;
;   A BOX IS RUNNING AND IT HAS HOOKED INT 09h - the scan code is
;   QUEUED instead, and an INT 09h is delivered into the guest.  Its
;   handler reads port 60h, which the monitor traps, and gets the byte
;   this queue is holding; if it chains on to the ROM's handler, the
;   ROM fills the ring.  Either way the whole keystroke belongs to one
;   chain, and there is no second decoder producing a duplicate.
;
; The ROM's vector is captured at boot, before anything has had the
; chance to hook it, because "has this been hooked" has no other
; answer: a guest's IVT is the machine's IVT and the ROM address is
; not a constant.
;
; Included by IOPM.ASM.
;=====================================================================

KB_DATA         EQU     60h
KB_CMD          EQU     64h

KBF_SHIFT       EQU     01h
KBF_CTRL        EQU     02h
KBF_ALT         EQU     04h
KBF_E0          EQU     08h
KBF_CAPSDN      EQU     10h             ; the Caps Lock KEY is down - which
                                        ; is not Caps Lock being on.  That
                                        ; is at 40:17 and nowhere else; see
                                        ; kb_lock
KBF_ALTGR       EQU     20h             ; the right-hand Alt is down, on a
                                        ; layout where that key is AltGr
KBF_NUMDN       EQU     40h             ; the Num Lock key is down
KBF_SCRLDN      EQU     80h             ; ...and the Scroll Lock key

; A command for the keyboard is two bytes and two acknowledgements, and
; kb_cmdst is how far through one the driver is - see kb_tick.
KCS_IDLE        EQU     0
KCS_CMD         EQU     1               ; the command has gone: its FAh is owed
KCS_ARG         EQU     2               ; ...and its argument: the second FAh
KCS_END         EQU     3               ; that try failed, and the keyboard
                                        ; has been told to carry on: that
                                        ; FAh, if it comes

KBD_SETLEDS     EQU     0EDh            ; then bit 0 Scroll, 1 Num, 2 Caps
KBD_SETRATE     EQU     0F3h            ; then the typematic byte
KBD_ENABLE      EQU     0F4h
KBD_ACK         EQU     0FAh
KBD_RESEND      EQU     0FEh

KB_CMDTICKS     EQU     3               ; ticks an answer is waited for.  A
                                        ; keyboard has 20ms to give one
KB_CMDTRIES     EQU     3               ; times a command is sent in all
KB_QUIETTICKS   EQU     24              ; kb_quiet's patience: longer than
                                        ; every try of one command, each
                                        ; with its "enable" behind it

KBQ_SIZE        EQU     32              ; scan codes held for a DOS box.  A
                                        ; key is at most three of them, and
                                        ; the guest drains it inside its own
                                        ; INT 09h, so this is deep enough to
                                        ; be an overflow nobody reaches
KBR_SIZE        EQU     128             ; scan codes held for a native
                                        ; program that reads them itself
                                        ; (KLS_RAW).  A power of two

;=====================================================================
; kb_init - drain anything the BIOS left in the controller.
;=====================================================================
kb_init:
        ; The ROM's INT 09h, before there is any way for it to have
        ; been changed.  Everything after this compares against it to
        ; decide whether a DOS box has a keyboard handler of its own.
        mov     eax,dword ptr ds:[IVT_INT09]
        mov     dword ptr [kb_romint9],eax
        call    kb_boxreset
        call    kb_bootkeys             ; before the lines below clear them

        ; The ring, as the ROM would have set it up.  Both bounds are
        ; written rather than trusted: a BIOS is entitled to move the
        ; buffer, and kb_put honours wherever it says the buffer is, so
        ; this states the arrangement instead of assuming it.
        mov     word ptr ds:[BDA_KBSTART],KB_RINGLO
        mov     word ptr ds:[BDA_KBEND],KB_RINGHI
        mov     word ptr ds:[BDA_KBHEAD],KB_RINGLO
        mov     word ptr ds:[BDA_KBTAIL],KB_RINGLO

        ; THE LOCKS STAY AS THE BIOS LEFT THEM - a machine set up to
        ; start with Num Lock on starts PM-DOS with it on - and the
        ; lights are taken to be showing exactly that, because the BIOS
        ; lit them from this byte.  Nothing is said to the keyboard
        ; until one of the three changes.
        and     byte ptr ds:[BDA_KBFLAG],BDAK_LOCKS
        mov     al,byte ptr ds:[BDA_KBFLAG]
        shr     al,4
        and     al,7
        mov     byte ptr [kb_ledcur],al
        mov     byte ptr ds:[BDA_KBFLAG2],0
        mov     byte ptr [kb_flags],0
        mov     byte ptr [kb_cmdst],KCS_IDLE
ki_drain:
        in      al,KB_CMD
        test    al,1                    ; output buffer full?
        jz      ki_done
        in      al,KB_DATA
        jmp     short ki_drain
ki_done:
        ret

;---------------------------------------------------------------------
; kb_bootkeys - the startup keys as the BIOS left them, into GV_BOOTKEY:
;               a Shift held down (40:17), and an F5 or an F8 anywhere
;               in its ring.  kb_init throws them away, and a Shift
;               held from power-on may not repeat, so they are noted
;               first.  cfg_keys in CONFIG.INC acts on them.
;---------------------------------------------------------------------
kb_bootkeys:
        push    ebx
        push    ecx
        push    edx
        xor     dl,dl
        test    byte ptr ds:[BDA_KBFLAG],BDAK_LSHIFT OR BDAK_RSHIFT
        jz      kbk_ring
        or      dl,BOOTK_SHIFT
kbk_ring:
        movzx   ebx,word ptr ds:[BDA_KBHEAD]
        mov     ecx,64                  ; the BIOS's ring, bounded in case
kbk_next:                               ; its pointers are not sane
        cmp     bx,word ptr ds:[BDA_KBTAIL]
        je      kbk_done
        cmp     word ptr ds:[ebx+BDA_BASE],3F00h        ; F5
        jne     kbk_f8
        or      dl,BOOTK_F5
kbk_f8:
        cmp     word ptr ds:[ebx+BDA_BASE],4200h        ; F8
        jne     kbk_step
        or      dl,BOOTK_F8
kbk_step:
        add     ebx,2
        cmp     bx,word ptr ds:[BDA_KBEND]
        jb      kbk_nowrap
        movzx   ebx,word ptr ds:[BDA_KBSTART]
kbk_nowrap:
        loop    kbk_next
kbk_done:
        mov     byte ptr ds:[GV_BOOTKEY],dl
        pop     edx
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; irq_keyboard - IRQ 1 service routine.
;
; Whose keystroke this is gets decided first, and once.  If it is the
; box's it goes on the queue and the decoding below runs for its side
; effects only: the modifier state, because Ctrl-Alt-Del has to be
; caught HERE - the ROM's handler would answer it by jumping to the
; power-on entry point, in V86, which is not a reboot but a dead box -
; and nothing else.  The translation, the ring and 40:17 are all left
; to the guest's own chain, which is the whole point of handing it
; over.
;
; The interrupt itself is not delivered from here.  irq_common does it
; on the way out, where the frame the CPU pushed says whether the code
; we interrupted was the guest - see v86_irqexit.
;
; AN IRQ 1 WITH NOTHING IN THE OUTPUT BUFFER IS NOT A KEY.  The mouse
; probe (ms_kbcaux) asks the controller for its command byte with
; interrupts off and reads the answer itself, but the controller raises
; IRQ 1 for that answer as for a key, and the PIC holds the request
; until interrupts come back on.  Port 60h still holds the last answer:
; 47h on Charlie's 486, which is keypad 7, so every boot ended "A:\>7"
; (QEMU's is 41h, F7, which a prompt ignores).  Linux's i8042 driver
; makes the same test.
;=====================================================================
irq_keyboard:
        in      al,KB_CMD               ; the status register
        test    al,KBS_OBF
        jnz     kb_have
        ret
kb_have:
        in      al,KB_DATA

        ; An answer to something this driver said to the keyboard is
        ; nobody's keystroke, and least of all a DOS box's.
        cmp     byte ptr [kb_cmdst],KCS_IDLE
        je      kb_byte
        call    kb_reply
        jc      kb_byte                 ; a key after all
        ret

kb_byte:                                ; AL = a byte from the keyboard - or
                                        ; from KLS_INJECT, which is a test's
                                        ; way of pressing a key
        mov     byte ptr [kb_forbox],0

        ; A NATIVE PROGRAM THAT ASKED FOR THE SCAN CODES GETS EVERY ONE
        ; (KLS_RAW): a game wants to know when a key comes up again,
        ; which no key in the ring says.  The code is kept for it, and
        ; then decoded the way a box's is - for Ctrl-Alt-Del, the shift
        ; state and the lock keys, and nothing put in the ring - because
        ; the program has said the keyboard is its own to read.
        cmp     byte ptr [kb_rawon],0
        je      kb_cooked
        mov     byte ptr [kb_forbox],1
        call    kbr_put
        jmp     short kb_decode
kb_cooked:
        cmp     byte ptr ds:[v86_active],0
        je      kb_decode               ; no box: the keyboard is all ours
        cmp     byte ptr ds:[v86_irqx],0
        jne     kb_decode               ; nor while an excursion runs for an
                                        ; interrupt: that guest is nobody's
        mov     ebx,dword ptr ds:[IVT_INT09]
        cmp     ebx,dword ptr [kb_romint9]
        je      kb_decode               ; a box, but it has not hooked 09h,
                                        ; so the ring is still the answer
        mov     byte ptr [kb_forbox],1
        call    kbq_put

kb_decode:
        cmp     al,0E0h                 ; extended key prefix
        jne     kb_notE0
        or      byte ptr [kb_flags],KBF_E0
        ret
kb_notE0:
        mov     ah,al
        and     ah,80h                  ; AH != 0 means this is a break
        and     al,7Fh

;--- the fake shifts, which are not keys ------------------------------
; A keyboard sends E0 2A in front of a grey key and E0 AA behind it -
; and E0 B6 / E0 36 for the right-hand one - so that a program reading
; 40:17 sees the shift state the key was pressed with rather than the
; one the numeric keypad would have needed.  They are an artefact of
; the wire protocol, and taking them for shift presses means the
; SHIFT STATE LATCHES ON the first time an arrow key is touched.
        test    byte ptr [kb_flags],KBF_E0
        jz      kb_realmod
        cmp     al,2Ah
        je      kb_clr_e0
        cmp     al,36h
        je      kb_clr_e0
kb_realmod:

;--- modifier keys ----------------------------------------------------
        cmp     al,2Ah                  ; left shift
        je      kb_shift
        cmp     al,36h                  ; right shift
        je      kb_shift
        cmp     al,1Dh                  ; ctrl
        je      kb_ctrl
        cmp     al,38h                  ; alt
        je      kb_alt
        cmp     al,3Ah                  ; caps lock
        je      kb_caps
        cmp     al,45h                  ; num lock
        je      kb_num
        cmp     al,46h                  ; scroll lock
        je      kb_scroll

        test    ah,ah
        jnz     kb_clr_e0               ; break code for an ordinary key

;--- Ctrl-Alt-Del -----------------------------------------------------
        cmp     al,53h
        jne     kb_normal
        mov     ah,byte ptr [kb_flags]
        and     ah,KBF_CTRL OR KBF_ALT
        cmp     ah,KBF_CTRL OR KBF_ALT
        je      kb_reboot

;--- ordinary key -----------------------------------------------------
kb_normal:
        ; CTRL+ALT+F1 IS THE US KEYBOARD AND CTRL+ALT+F2 THE LAYOUT
        ; AGAIN, once KEYB has loaded one - the two keys MS-DOS's KEYB
        ; takes for it.  Neither reaches a program.
        cmp     dword ptr [kb_layout],0
        je      kb_nohot
        mov     ah,byte ptr [kb_flags]
        and     ah,KBF_CTRL OR KBF_ALT
        cmp     ah,KBF_CTRL OR KBF_ALT
        jne     kb_nohot
        cmp     al,3Bh
        je      kb_hotus
        cmp     al,3Ch
        je      kb_hotnat
kb_nohot:
        ; A KEY THAT IS THE BOX'S IS NOT TRANSLATED HERE AT ALL.  Its
        ; character used to be made and thrown away at kb_store; now a
        ; translation has a state - the accent waiting for its letter -
        ; and only the pass that puts the key in the ring may move it.
        cmp     byte ptr [kb_forbox],0
        jne     kb_clr_e0

        test    byte ptr [kb_flags],KBF_E0
        jnz     kb_grey                 ; the cursor pad and its neighbours

        cmp     al,3Bh                  ; THE FUNCTION KEYS ARE FOUR KEYS
        jb      kb_plain                ; EACH.  F1 is 3Bh, Shift-F1 is
        cmp     al,44h                  ; 54h, Ctrl-F1 5Eh and Alt-F1 68h,
        jbe     kb_fkey                 ; and a program that offers Alt-F4
        cmp     al,57h                  ; is reading for that last one and
        je      kb_fkey11               ; not for 3Bh with a flag set - the
        cmp     al,58h                  ; flags are gone by the time it
        je      kb_fkey11               ; looks
kb_plain:
        cmp     al,59h                  ; beyond our translation tables?
        jae     kb_clr_e0
        cmp     al,47h                  ; the numeric keypad is two sets of
        jb      kb_typed                ; keys, and Num Lock says which
        cmp     al,53h
        jbe     kb_keypad
kb_typed:
        cmp     byte ptr [kb_layon],0
        jne     kb_nat                  ; KEYB's layout first
kb_us:
        movzx   ebx,al
        mov     ah,al                   ; keep the scan code in AH
        test    byte ptr [kb_flags],KBF_SHIFT
        jnz     kb_shifted
        mov     al,byte ptr [kb_lower + ebx]
        test    byte ptr ds:[BDA_KBFLAG],BDAK_CAPS
        jz      kb_haveasc
        cmp     al,'a'                  ; caps lock affects letters only
        jb      kb_haveasc
        cmp     al,'z'
        ja      kb_haveasc
        sub     al,32
        jmp     short kb_haveasc
kb_shifted:
        mov     al,byte ptr [kb_upper + ebx]
        test    byte ptr ds:[BDA_KBFLAG],BDAK_CAPS
        jz      kb_haveasc
        cmp     al,'A'
        jb      kb_haveasc
        cmp     al,'Z'
        ja      kb_haveasc
        add     al,32

kb_haveasc:
        test    byte ptr [kb_flags],KBF_ALT
        jnz     kb_altkey
        test    byte ptr [kb_flags],KBF_CTRL
        jz      kb_store
        or      al,al
        jz      kb_store
        and     al,1Fh                  ; Ctrl-A becomes 01h, and so on
        jmp     short kb_store

;--- Alt and a key is an extended key, not a letter -------------------
; Alt-F is how half the DOS software ever written opens its File menu,
; and it arrives as ASCII zero with the SCAN code - which is the only
; way it can arrive, because "F" and "Alt-F" would otherwise be the
; same byte.  The digit row is the exception the BIOS makes: Alt-1 to
; Alt-0 have codes of their own at 78h..81h, with Alt-hyphen and
; Alt-equals behind them, rather than their unshifted scan codes.
;
; The keypad is left out of this on purpose.  Alt with a keypad digit
; is how a character is entered by number, and a real BIOS answers it
; by composing rather than by reporting anything at all; giving those
; keys an extended code would be inventing a third behaviour.  Until
; the composing is written they stay digits, whatever Num Lock says
; (kb_keypad sends them here).
kb_altkey:
        cmp     ah,47h
        jae     kb_store                ; keypad and beyond: leave it be
        cmp     ah,02h
        jb      kb_altout
        cmp     ah,0Dh
        ja      kb_altout
        add     ah,78h - 02h
kb_altout:
        xor     al,al

kb_store:
        cmp     byte ptr [kb_forbox],0
        jne     kb_clr_e0               ; the guest's chain fills the ring
        call    kb_put
kb_clr_e0:
        and     byte ptr [kb_flags],NOT KBF_E0
        ret

;=====================================================================
; THE GREY KEYS.
;
; An E0 prefix means the key is the one on the cursor pad rather than
; the one on the numeric keypad, and the two send THE SAME SCAN CODE.
; Until this release the prefix was tracked, cleared, and never once
; consulted - so the arrow keys went through the ordinary table and
; came out as the digits printed on the keypad.  Pressing Left typed a
; four.
;
; The scan code is the same for both and the BIOS distinguishes them
; in the ASCII byte: E0h for the grey key, 00h for the keypad one.
; That is what INT 16h function 10h reports and what function 00h
; folds back to a zero, and it is why kb_getchar folds it too - the
; classic call is what the DOS console is.
;
; CTRL GIVES EACH ONE A CODE OF ITS OWN, and they are not adjacent to
; anything: Ctrl-Left is 73h, Ctrl-Right 74h, Ctrl-Home 77h.  A text
; editor reads exactly those for "word left" and "top of file", so
; they are a table rather than a rule.
;=====================================================================
kb_grey:
        cmp     al,1Ch                  ; the keypad's Enter is an Enter
        je      kb_greyent
        cmp     al,35h                  ; and its slash is a slash
        je      kb_greysl
        cmp     al,37h                  ; Print Screen, which with Ctrl is
        je      kb_greyprt              ; the BIOS's 7200h
        cmp     al,47h
        jb      kb_clr_e0               ; Print Screen, Break, the Windows
        cmp     al,53h                  ; keys: nothing the ring can carry
        ja      kb_clr_e0

        mov     ah,al
        mov     al,0E0h                 ; "the grey one", not the keypad
        test    byte ptr [kb_flags],KBF_CTRL
        jz      kb_store
        movzx   ebx,ah
        sub     ebx,47h
        mov     ah,byte ptr [kb_ctrlnav + ebx]
        or      ah,ah
        jz      kb_clr_e0               ; no Ctrl form of that one
        jmp     short kb_store

kb_greyent:
        mov     ah,1Ch
        mov     al,13
        jmp     kb_haveasc
kb_greysl:
        mov     ah,35h
        mov     al,'/'
        jmp     kb_haveasc

; CTRL+PRINT SCREEN IS 7200h, the key DOS's manuals give with ^P for
; turning the printer echo on and off: the DOS console reads it as ^P
; (kb_getchar).  Print Screen on its own is the BIOS's INT 05h, and
; still nothing here.
kb_greyprt:
        test    byte ptr [kb_flags],KBF_CTRL
        jz      kb_clr_e0
        mov     ax,7200h
        jmp     kb_store

;---------------------------------------------------------------------
; kb_fkey - F1..F10 (3Bh..44h), shifted into whichever of the four
;           rows the modifiers ask for.  Alt wins over Ctrl over
;           Shift, which is the order the BIOS resolves them in.
;---------------------------------------------------------------------
kb_fkey:
        mov     ah,al
        xor     al,al
        test    byte ptr [kb_flags],KBF_ALT
        jnz     kf_alt
        test    byte ptr [kb_flags],KBF_CTRL
        jnz     kf_ctrl
        test    byte ptr [kb_flags],KBF_SHIFT
        jnz     kf_shift
        jmp     short kb_store
kf_shift:
        add     ah,54h - 3Bh
        jmp     short kb_store
kf_ctrl:
        add     ah,5Eh - 3Bh
        jmp     short kb_store
kf_alt:
        add     ah,68h - 3Bh
        jmp     kb_store

;---------------------------------------------------------------------
; kb_fkey11 - F11 and F12, which are 57h and 58h on the wire and
;             85h..8Ch to a program.  They used to be reported as
;             their scan codes, which are the ones a 101-key BIOS
;             never sends and nothing looks for.
;---------------------------------------------------------------------
kb_fkey11:
        sub     al,57h                  ; 0 = F11, 1 = F12
        mov     ah,al
        add     ah,85h
        xor     al,al
        test    byte ptr [kb_flags],KBF_ALT
        jnz     kf11_alt
        test    byte ptr [kb_flags],KBF_CTRL
        jnz     kf11_ctrl
        test    byte ptr [kb_flags],KBF_SHIFT
        jnz     kf11_shift
        jmp     kb_store
kf11_shift:
        add     ah,2
        jmp     kb_store
kf11_ctrl:
        add     ah,4
        jmp     kb_store
kf11_alt:
        add     ah,6
        jmp     kb_store

;=====================================================================
; THE NUMERIC KEYPAD.
;
; Two sets of keys on one block: the digits, and the cursor keys
; printed underneath them.  Num Lock says which, and Shift says the
; other one for as long as it is held - the BIOS's rule, and the reason
; a keyboard wraps a grey key in fake shifts (see above).  Until Num
; Lock was tracked this was the digits always, and the light said
; whatever the BIOS had left it saying.
;
; As a cursor key the code is the grey key's with a zero where that one
; has E0h, which is how INT 16h function 10h tells the two apart.  The
; 5 has nothing printed under it and types nothing: a BIOS reports it
; to function 10h alone, and the DOS console is the other function.
;
; CTRL IS THE SAME KEY WHATEVER THE LIGHT SAYS - Ctrl-Left for the 4,
; and so on down kb_ctrlnav - and so are the minus and the plus.  Alt
; is kb_altkey's business.
;=====================================================================
kb_keypad:
        test    byte ptr [kb_flags],KBF_ALT
        jnz     kb_typed
        test    byte ptr [kb_flags],KBF_CTRL
        jnz     kb_padctrl
        cmp     al,4Ah
        je      kb_typed
        cmp     al,4Eh
        je      kb_typed
        mov     ah,byte ptr ds:[BDA_KBFLAG]
        and     ah,BDAK_NUM
        test    byte ptr [kb_flags],KBF_SHIFT
        jz      kb_padwhich
        xor     ah,BDAK_NUM
kb_padwhich:
        or      ah,ah
        jnz     kb_typed                ; the digits, and the decimal point
        cmp     al,4Ch
        je      kb_clr_e0
        mov     ah,al
        xor     al,al
        jmp     kb_store
kb_padctrl:
        movzx   ebx,al
        mov     ah,byte ptr [kb_ctrlnav + ebx - 47h]
        xor     al,al
        jmp     kb_store

; Ctrl and a cursor-pad key, indexed by scan code from 47h (Home) - and
; Ctrl and a key of the numeric keypad, which has three keys the cursor
; pad has not.  A zero would mean the BIOS has no code for that
; combination, and kb_grey still looks for one.
kb_ctrlnav:
        db      77h                     ; 47 Home    -> Ctrl-Home
        db      8Dh                     ; 48 Up
        db      84h                     ; 49 PgUp
        db      8Eh                     ; 4A the minus - keypad only
        db      73h                     ; 4B Left
        db      8Fh                     ; 4C the 5 - keypad only
        db      74h                     ; 4D Right
        db      90h                     ; 4E the plus - keypad only
        db      75h                     ; 4F End
        db      91h                     ; 50 Down
        db      76h                     ; 51 PgDn
        db      92h                     ; 52 Insert
        db      93h                     ; 53 Delete

;--- modifier handling ------------------------------------------------
; Every one of these ends at kb_mod, which publishes the state to
; 40:17: a modifier that only this driver knows about is a modifier a
; 16-bit program cannot see, and "is Shift down?" is a question half
; the DOS software ever written asks by reading that byte.
kb_shift:
        test    ah,ah
        jnz     kb_shift_up
        or      byte ptr [kb_flags],KBF_SHIFT
        jmp     kb_mod
kb_shift_up:
        and     byte ptr [kb_flags],NOT KBF_SHIFT
        jmp     kb_mod

kb_ctrl:
        test    ah,ah
        jnz     kb_ctrl_up
        or      byte ptr [kb_flags],KBF_CTRL
        jmp     kb_mod
kb_ctrl_up:
        and     byte ptr [kb_flags],NOT KBF_CTRL
        jmp     kb_mod

kb_alt:
        ; THE RIGHT-HAND ALT IS ALTGR on a layout that has a third
        ; level.  It stays an Alt as well: a key with nothing at that
        ; level, or one the layout does not name, is Alt and the key.
        test    byte ptr [kb_flags],KBF_E0
        jz      kb_alt_l
        cmp     byte ptr [kb_layon],0
        je      kb_alt_l
        push    esi
        mov     esi,dword ptr [kb_layout]
        test    byte ptr [esi+KBL_FLAGS],KBLF_ALTGR
        pop     esi
        jz      kb_alt_l
        test    ah,ah
        jnz     kb_altgr_up
        or      byte ptr [kb_flags],KBF_ALT OR KBF_ALTGR
        jmp     kb_mod
kb_altgr_up:
        and     byte ptr [kb_flags],NOT (KBF_ALT OR KBF_ALTGR)
        jmp     kb_mod
kb_alt_l:
        test    ah,ah
        jnz     kb_alt_up
        or      byte ptr [kb_flags],KBF_ALT
        jmp     kb_mod
kb_alt_up:
        and     byte ptr [kb_flags],NOT KBF_ALT
        jmp     kb_mod

;--- the lock keys ----------------------------------------------------
; WHETHER A LOCK IS ON IS A BIT AT 40:17 AND IS KEPT NOWHERE ELSE.  This
; driver had Caps Lock in its own flags and did not have the other two
; at all, and the lights said so: they stayed as the BIOS left them
; whatever was pressed.  The bit in the BIOS's byte is the one a
; program reads, the one a program WRITES to turn Num Lock off, and the
; one the ROM's handler turns over when a DOS box has the keyboard - so
; it is the one this decoder reads too, and kb_tick makes the lights
; say what it says, whoever changed it.
;
; What the driver does keep is that the KEY is down.  A held key
; repeats, and a lock that turned over on every repeat would end up
; wherever the count left it.
;
; A code that is the box's is the box's to act on.  Its chain ends at
; the ROM, or at the stub and kb_boxkey, and the bit is turned over
; there - once.
kb_caps:
        mov     bl,KBF_CAPSDN
        mov     bh,BDAK_CAPS
        jmp     short kb_lock
kb_num:
        mov     bl,KBF_NUMDN
        mov     bh,BDAK_NUM
        jmp     short kb_lockx
kb_scroll:
        test    ah,ah
        jnz     kb_scrlock              ; a key coming up is the lock's
        test    byte ptr [kb_flags],KBF_CTRL OR KBF_E0
        jnz     kb_break                ; Ctrl and Scroll Lock, or E0 46
kb_scrlock:
        mov     bl,KBF_SCRLDN
        mov     bh,BDAK_SCROLL
kb_lockx:
        ; WITH CTRL DOWN THESE TWO ARE OTHER KEYS.  Ctrl and Num Lock
        ; is Pause - and is what the Pause key itself sends, E1 1D 45 -
        ; and Ctrl and Scroll Lock is Break, which a 101-key board
        ; sends as E0 46.  None of them is a lock.  A key coming UP is
        ; noted all the same, or one let go after Ctrl went down would
        ; be held for ever.
        test    ah,ah
        jnz     kb_lock_up
        test    byte ptr [kb_flags],KBF_CTRL OR KBF_E0
        jnz     kb_clr_e0
kb_lock:
        test    ah,ah
        jnz     kb_lock_up
        test    byte ptr [kb_flags],bl
        jnz     kb_clr_e0               ; still down: the keyboard repeating
        or      byte ptr [kb_flags],bl
        cmp     byte ptr [kb_forbox],0
        jne     kb_clr_e0
        xor     byte ptr ds:[BDA_KBFLAG],bh
        jmp     kb_clr_e0
kb_lock_up:
        not     bl
        and     byte ptr [kb_flags],bl
        jmp     kb_clr_e0

;---------------------------------------------------------------------
; kb_break - Ctrl-Break.  What the BIOS does, in the BIOS's order: the
;            ring is emptied, bit 7 of 40:71 is set, INT 1Bh is called,
;            and 0000h goes in the ring.
;
; INT 1Bh IS DOS'S UNLESS A PROGRAM HAS TAKEN IT.  DOS's handler, the
; one IO.SYS installs, marks the key for the console and no more, and
; the console reads the mark as a ^C and throws the 0000h away
; (kb_getchar) - so Ctrl-Break is a ^C that jumps the type-ahead, where
; a ^C typed behind other keys waits its turn.  The kernel's copy of
; that handler is GNLS_BRKSTUB (vdm_lolinit), and while the vector
; points at it the mark is made here instead of by calling it.
;
; A DOS BOX'S PROGRAM THAT HOOKS INT 1Bh IS CALLED THROUGH IT, as a
; Turbo Pascal program's CRT unit expects to be: v86_run or v86_ckkbd
; makes the call when the box can next take an interrupt (GV_BOX1B).
; There is a ^C only if that program passes the call on to the
; handler it found.  With no box running, a vector some box left
; behind is nobody's, and the mark is made.
;
; A box whose INT 09h is its own gets the scan codes instead, and the
; ROM's handler at the end of its chain does all of this itself, INT
; 1Bh included.
;---------------------------------------------------------------------
kb_break:
        cmp     byte ptr [kb_forbox],0
        jne     kb_clr_e0
        mov     bx,word ptr ds:[BDA_KBSTART]
        mov     word ptr ds:[BDA_KBHEAD],bx
        mov     word ptr ds:[BDA_KBTAIL],bx
        or      byte ptr ds:[BDA_BREAK],80h
        cmp     dword ptr ds:[1Bh * 4],(DOSDATA_SEG SHL 16) + GNLS_BRKSTUB
        je      kbb_dos                 ; DOS's own handler
        cmp     byte ptr ds:[GV_BOX1B],GVB_NONE
        je      kbb_dos                 ; no box to call into
        mov     byte ptr ds:[GV_BOX1B],GVB_OWED
        jmp     short kbb_put
kbb_dos:
        mov     byte ptr ds:[DOSDATA + GNLS_BRKFLAG],3
kbb_put:
        xor     eax,eax
        call    kb_put
        jmp     kb_clr_e0

kb_mod:
        ; 40:17 has ONE writer at a time, for the reason the ring does.
        ; While the box owns the keystroke the ROM's handler is
        ; publishing the shift state, from the codes the box has been
        ; given - which is not always every code that has arrived.
        cmp     byte ptr [kb_forbox],0
        jne     kb_clr_e0
        call    kb_bdaflags
        jmp     kb_clr_e0

;=====================================================================
; kb_reboot  - Ctrl-Alt-Del.
; sys_reboot - IOS_REBOOT.  Ctrl-Alt-Del without the keys, for a
;              program that has changed something only a fresh start
;              will see - FDISK, through 21h/F1h AL=1Bh, which has
;              written the caches before it gets here.
;
; THE MACHINE GOES BACK TO THE ROM THE WAY THE ROM'S OWN CTRL-ALT-DEL
; SENDS IT: in real mode, with 1234h at 40:72, by a jump to F000:FFF0.
; All of that is rm_reboot's, in the stub (IORM.ASM), which first puts
; back what protected mode moved - the vector table, the 8259s, the
; drives' interrupts, the A20 gate.
;
; IT WAS A RESET, AND A REAL MACHINE DID NOT COME BACK FROM IT: beep
; codes from the BIOS, and after the reset button the BIOS's complaint
; that the last start had failed.  This wrote FEh to the 8042 and
; raised a triple fault in the next instruction, so the processor was
; reset twice (QEMU's log has both) - at once by the fault, and again
; when the 8042 got round to its pulse, which on a real one is after
; the BIOS has begun.  A BIOS that notes in its CMOS that a start is
; under way, and is started again before it has finished, says what
; that one said.  The keys' path left 40:72 as it was as well, which
; after a power-on says COLD.
; And a reset of the processor puts back nothing outside it: the BIOS
; found the 8259s at 20h and 28h, the drives told to keep their
; interrupts to themselves, and A20 held open through port 92h.
; WHICH OF THOSE THAT BIOS MINDED IS NOT KNOWN - no emulator minds
; any of them - so none of them is left for it to mind.
;
; What the stub cannot ask for itself comes down in registers: the
; coprocessor's bits of CR0 and the whole of CR4 as the BIOS left
; them (FPU.INC).  The debug registers outlive protected mode, so the
; null guard comes off here, as it does for a park.
;=====================================================================
kb_reboot:
sys_reboot:
        cli
        ; THE 32-BIT DRIVERS FIRST, through the hook PMDOS leaves in the
        ; globals (GV_HALTHOOK, DOS\NDLOAD.INC): a card's DMA ring left
        ; running has the same claim on the BIOS's memory as a USB
        ; schedule.  Zero until PMDOS has loaded, and then whichever
        ; road the restart came by - 21h/F1h or Ctrl-Alt-Del - passes
        ; here.
        cmp     dword ptr ds:[GV_HALTHOOK],0
        je      kbr_nohook
        call    dword ptr ds:[GV_HALTHOOK]
kbr_nohook:
        call    usb_halt                ; a USB schedule left running would
                                        ; be writing into the BIOS's memory
        call    ahci_halt               ; and the SATA ports' lists are the
                                        ; BIOS's again before it starts
        xor     al,al
        call    nt_arm
        call    v86_cr4off              ; VME too, where FPU.INC has no CR4
                                        ; of the BIOS's to hand down: the
                                        ; restart need not reset the processor
        mov     edx,dword ptr [fpu_cr0boot]
        xor     ecx,ecx                 ; CL = there is a CR4
        test    byte ptr [fpu_cpu],FPC_CR4
        jz      kbr_go
        mov     ebx,dword ptr [fpu_cr4boot]
        inc     ecx
kbr_go:
        db      0EAh                    ; JMP FAR SEL_CODE16:RMT_REBOOT
        dd      RMT_REBOOT
        dw      SEL_CODE16

;=====================================================================
; kb_put - append AX (AL = ASCII, AH = scan code) to the BIOS ring at
;          40:1E.  Silently drops the key if it is full, which is what
;          the ROM does apart from the beep.
;
; The advance is "add two, and if that reaches the end go back to the
; start" rather than a mask, because the buffer's bounds are read out
; of 40:80 and 40:82 and are not required to be a power of two.
;=====================================================================
kb_put:
        push    ebx
        push    ecx
        movzx   ebx,word ptr ds:[BDA_KBTAIL]
        lea     ecx,[ebx+2]
        cmp     cx,word ptr ds:[BDA_KBEND]
        jb      kp_nowrap
        movzx   ecx,word ptr ds:[BDA_KBSTART]
kp_nowrap:
        cmp     cx,word ptr ds:[BDA_KBHEAD]
        je      kp_full                 ; one slot always stays empty, or
                                        ; full and empty would look alike
        mov     word ptr ds:[ebx+BDA_BASE],ax
        mov     word ptr ds:[BDA_KBTAIL],cx
kp_full:
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; THE DOS BOX'S SCAN CODES.
;
; A queue and a LATCH, and the second one is the part that has to be
; got right, because it is where the 8042 is being stood in for.
;
; A real keyboard controller holds one byte in its output register and
; goes on holding it until the next one arrives.  READING IT DOES NOT
; TAKE IT AWAY.  That is not a detail: it is what makes a chained INT
; 09h handler possible at all.  A resident program's handler reads port
; 60h to see what was pressed and then jumps to the handler it replaced
; - which reads port 60h again, and must get the SAME byte, or the two
; halves of the chain are looking at two different keystrokes.  A queue
; that popped on every read would give the second reader the next key,
; or nothing, and a program that hooks the keyboard and passes the keys
; on is the commonest kind there is.
;
; So the queue exists only to hold codes that arrive faster than the
; guest is given interrupts for them, and it is emptied ONE CODE PER
; INT 09h DELIVERED, at the moment of delivery - which is exactly when
; the hardware would have latched it.  Everything the guest reads off
; the port between one interrupt and the next is the latch, as often as
; it likes.
;=====================================================================
kbq_put:
        push    eax
        push    ebx
        push    ecx
        ; THE BOX'S STREAM HAS A DECODER STATE OF ITS OWN (kb_boxkey),
        ; and this is where the two are made to agree: with nothing
        ; waiting, the box has been given every code before this one,
        ; and the shift state before this code is the wire's as it
        ; stands - this runs before the code is decoded.
        mov     bl,byte ptr [kbq_head]
        cmp     bl,byte ptr [kbq_tail]
        jne     kqp_seeded
        mov     bl,byte ptr [kb_flags]
        mov     byte ptr [kb_boxfl],bl
kqp_seeded:
        movzx   ebx,byte ptr [kbq_tail]
        lea     ecx,[ebx+1]
        and     cl,KBQ_SIZE - 1
        cmp     cl,byte ptr [kbq_head]
        je      kqp_full                ; one slot stays empty, as the BIOS
                                        ; ring does, so that full and empty
                                        ; do not look alike
        mov     [kbq + ebx],al
        mov     byte ptr [kbq_tail],cl
kqp_full:
        pop     ecx
        pop     ebx
        pop     eax
        ret

;---------------------------------------------------------------------
; kbq_take - move the next queued scan code into the latch.  CF clear
;            if there was one, which is also the monitor's answer to
;            "is an INT 09h owed to the guest".
;---------------------------------------------------------------------
kbq_take:
        push    ebx
        movzx   ebx,byte ptr [kbq_head]
        cmp     bl,byte ptr [kbq_tail]
        je      kqt_empty
        mov     al,[kbq + ebx]
        mov     byte ptr [kb_latch],al
        mov     byte ptr [kb_lvalid],1
        mov     byte ptr [kb_obf],1     ; and the status bit that says so,
                                        ; until the guest reads the port
        inc     bl
        and     bl,KBQ_SIZE - 1
        mov     byte ptr [kbq_head],bl
        clc
        pop     ebx
        ret
kqt_empty:
        stc
        pop     ebx
        ret

;---------------------------------------------------------------------
; kb_boxreset - IOS_KBBOX.  A DOS box is starting; nothing queued for
;               the last one is meant for this one.
;
; The latch goes too.  Left standing, it would answer the new guest's
; first read of port 60h with a key pressed at the program before it -
; and a program that reads the port before any interrupt has been
; delivered is asking the hardware what it is holding, which at that
; point is nothing at all.
;---------------------------------------------------------------------
kb_boxreset:
        mov     byte ptr [kbq_head],0
        mov     byte ptr [kbq_tail],0
        mov     byte ptr [kb_lvalid],0
        mov     byte ptr [kb_obf],0
        mov     byte ptr [vio_kbdwr],0  ; and no half-finished 8042 sequence
        mov     byte ptr [vio_kbdrd],0  ; from the box that has just ended
        mov     byte ptr [vio_kbdcmd],0
        mov     byte ptr [vio_kbdaux],0
        mov     byte ptr [vio_kbdthru],0
        call    vpc_boxreset            ; nor an interrupt it never
                                        ; finished
        ret

;=====================================================================
; kb_typematic - IOS_KBRATE.  AL = the 8042's rate byte: bits 4-0 the
;                repeat rate (0 = 30 a second, 31 = 2), bits 6-5 the
;                delay before repeating (0 = 250ms, 3 = 1000ms).
;
; CONFIG.SYS's KEYRATE= is what calls this, and CONFIG.INC does the
; conversion from the numbers MODE CON uses to the byte the hardware
; wants - the kernel's side of the line is the hardware's units.
;
; THE BYTE IS ONLY NOTED HERE, AND kb_tick SENDS IT.  It used to go out
; from this routine, with interrupts off and the two acknowledgements
; read off the port by hand, and that was sound while nothing else ever
; spoke to the keyboard.  The lock lights do now, at a moment nobody
; chooses, and an F3h sent while an EDh's answer was still on its way
; would have taken that answer for its own.  One keyboard, one
; conversation at a time, and one piece of code that holds it.
;
; A keyboard that will not talk simply keeps the rate it had.  Nothing
; here waits for ever and nothing here reports failure: a typematic
; rate is a preference, and a machine that boots slightly differently
; from the way somebody asked is better than one that does not boot.
;=====================================================================
kb_typematic:
        mov     byte ptr [kb_ratewant],al
        mov     byte ptr [kb_rateowed],1
        ret

;=====================================================================
; TALKING TO THE KEYBOARD.
;
; The lock lights are the keyboard's own, and it changes them when it
; is told to: EDh, and then a byte with a bit for each light.  The
; typematic rate is F3h and a byte in the same way.  Each of the two
; bytes is answered with FAh, and the answer arrives as a scan code
; does - IRQ 1, a millisecond or two later.
;
; NOBODY WAITS FOR IT.  The command goes out from the timer tick
; (kb_tick), irq_keyboard hands the answers to kb_reply, and kb_reply
; sends the argument when the first one comes.  It is how the BIOS
; does it, and it costs no time with interrupts off; a key pressed in
; the middle is a key, and goes where keys go.
;
; THE LIGHTS ARE WHAT 40:17 SAYS.  The tick compares the three lock
; bits with what the keyboard was last told and says so when they
; differ - whoever changed them: kb_lock, the ROM's handler under a DOS
; box that has hooked INT 09h, a program that wrote the byte, NUMLOCK=
; in CONFIG.SYS.  A box's own EDh never reaches the keyboard (vio_o60k)
; and does not have to.
;
; WHEN IT GOES WRONG - FEh, which is the keyboard asking for a byte
; again, or no answer in KB_CMDTICKS - the keyboard is sent "enable"
; before anything else.  One that heard the command has stopped
; scanning to wait for the argument, and what it makes of the next
; byte depends on who built it: a command in the argument's place ends
; the wait on IBM's, and on others it IS the argument.  Enable is
; harmless as either.  Then the command goes again from the top,
; KB_CMDTRIES times in all, and after the last the keyboard is left
; alone until the locks next change.
;
; NOT WHILE SOMEBODY ELSE IS IN THE MIDDLE OF A SENTENCE.  The 8042 has
; one data port for two devices: after D4h the next byte written is the
; mouse's, and after 60h it is the controller's own.  A byte of ours
; landing between a command like that and its data would go to the
; wrong device, and the data byte to the keyboard - as a command.  So
; nothing is begun while the mouse driver is talking (ms_probing, and
; it waits for us first: kb_quiet), and nothing is sent while a DOS box
; is half way through one of those (kb_tell).
;=====================================================================

;---------------------------------------------------------------------
; kb_tick - irq_timer, once an interrupt.  Everything preserved.
;---------------------------------------------------------------------
kb_tick:
        push    eax
        cmp     byte ptr [kb_cmdst],KCS_IDLE
        jne     kt_busy
        cmp     byte ptr [kb_parked],0
        jne     kt_out
        cmp     byte ptr ds:[ms_probing],0
        jne     kt_out
        call    kb_boxmid
        jc      kt_out
        cmp     byte ptr [kb_rateowed],0
        jne     kt_rate
        mov     al,byte ptr ds:[BDA_KBFLAG]     ; Scroll, Num and Caps are
        shr     al,4                            ; bits 4 to 6 there and 0
        and     al,7                            ; to 2 to the keyboard
        cmp     al,byte ptr [kb_ledcur]
        je      kt_out
        mov     ah,KBD_SETLEDS
        jmp     short kt_new
kt_rate:
        mov     byte ptr [kb_rateowed],0
        mov     al,byte ptr [kb_ratewant]
        mov     ah,KBD_SETRATE
kt_new:
        mov     byte ptr [kb_cmdarg],al
        mov     byte ptr [kb_cmdbyte],ah
        mov     byte ptr [kb_cmdleft],KB_CMDTRIES
        call    kb_cmdgo
kt_out:
        pop     eax
        ret

kt_busy:
        mov     eax,dword ptr ds:[BDA_TICKS]
        sub     eax,dword ptr [kb_cmdwhen]
        jae     kt_since
        add     eax,TICKS_PER_DAY               ; midnight came in between
kt_since:
        cmp     eax,KB_CMDTICKS
        jb      kt_out
        call    kb_cmdfail                      ; no answer
        jmp     short kt_out

;---------------------------------------------------------------------
; kb_cmdgo - the command byte, and the wait for its FAh.
;            kb_cmdfail - FEh, or no answer in time: "enable", and the
;            wait for that one's.
;            kb_cmdnext - and when the enable has been answered, or has
;            not: the command again if there is a try left.
;            EAX is lost by all three.
;---------------------------------------------------------------------
kb_cmdgo:
        mov     al,byte ptr [kb_cmdbyte]
        call    kb_tell
        mov     byte ptr [kb_cmdst],KCS_CMD
kb_cmdstamp:
        mov     eax,dword ptr ds:[BDA_TICKS]
        mov     dword ptr [kb_cmdwhen],eax
        ret

kb_cmdfail:
        cmp     byte ptr [kb_cmdst],KCS_END
        je      kb_cmdnext
        mov     al,KBD_ENABLE
        call    kb_tell
        mov     byte ptr [kb_cmdst],KCS_END
        jmp     short kb_cmdstamp

kb_cmdnext:
        dec     byte ptr [kb_cmdleft]
        jnz     kb_cmdgo
        cmp     byte ptr [kb_cmdbyte],KBD_SETLEDS
        jne     kcn_idle
        mov     al,byte ptr [kb_cmdarg]         ; not lit, but not to be
        mov     byte ptr [kb_ledcur],al         ; asked for every tick
kcn_idle:
        mov     byte ptr [kb_cmdst],KCS_IDLE
        ret

;---------------------------------------------------------------------
; kb_reply - AL = a byte off the keyboard while an answer is owed.  CF
;            set, and AL kept, if it is not one: a key, pressed in the
;            middle of things.
;---------------------------------------------------------------------
kb_reply:
        cmp     al,KBD_ACK
        je      kr_ack
        cmp     al,KBD_RESEND
        je      kr_resend
        stc
        ret
kr_resend:
        call    kb_cmdfail
        clc
        ret
kr_ack:
        cmp     byte ptr [kb_cmdst],KCS_CMD
        jne     kr_second
        mov     al,byte ptr [kb_cmdarg]
        call    kb_tell
        mov     byte ptr [kb_cmdst],KCS_ARG
        call    kb_cmdstamp
        clc
        ret
kr_second:
        cmp     byte ptr [kb_cmdst],KCS_ARG
        jne     kr_closed
        cmp     byte ptr [kb_cmdbyte],KBD_SETLEDS
        jne     kr_idle
        mov     al,byte ptr [kb_cmdarg]         ; lit - and the BIOS's own
        mov     byte ptr [kb_ledcur],al         ; note of the lights, which
        mov     ah,byte ptr ds:[BDA_KBLED]      ; its INT 16h compares with
        and     ah,NOT BDAL_LEDS                ; 40:17, says the same
        or      ah,al
        mov     byte ptr ds:[BDA_KBLED],ah
kr_idle:
        mov     byte ptr [kb_cmdst],KCS_IDLE
        clc
        ret
kr_closed:                              ; the enable's
        call    kb_cmdnext
        clc
        ret

;---------------------------------------------------------------------
; kb_boxmid - CF set while a DOS box is between a controller command it
;             was allowed (D4h, 60h: vio_o64) and that command's data
;             byte.  The real 8042 is waiting for that byte.
;
;             kb_tell - AL = a byte for the keyboard, sent unless that
;             is so.  Not sent is not answered, and the wait for the
;             answer running out is what sends it again.
;---------------------------------------------------------------------
kb_boxmid:
        cmp     byte ptr ds:[vio_kbdcmd],0
        jne     kbm_yes
        cmp     byte ptr ds:[vio_kbdaux],1
        je      kbm_yes
        clc
        ret
kbm_yes:
        stc
        ret

kb_tell:
        call    kb_boxmid
        jnc     kb_send
        ret

;---------------------------------------------------------------------
; kb_quiet - wait until nothing is being said to the keyboard.  For
;            code about to talk to the 8042 itself, AFTER it has done
;            what stops kb_tick beginning anything new.  Interrupts are
;            turned on for the wait, whatever the caller had: the
;            answers are interrupts and so is the clock that bounds it.
;---------------------------------------------------------------------
kb_quiet:
        pushfd
        push    eax
        push    ebx
        sti
        mov     ebx,dword ptr ds:[BDA_TICKS]
kq_lp:
        cmp     byte ptr [kb_cmdst],KCS_IDLE
        je      kq_out
        mov     eax,dword ptr ds:[BDA_TICKS]
        sub     eax,ebx
        jae     kq_since
        add     eax,TICKS_PER_DAY               ; midnight came in between
kq_since:
        cmp     eax,KB_QUIETTICKS
        jb      kq_lp
kq_out:
        pop     ebx
        pop     eax
        popfd
        ret

;---------------------------------------------------------------------
; kb_send - wait for the 8042 to be ready for a byte, then write AL.
;           Gives up rather than hanging: a machine with no keyboard
;           controller must still boot.
;---------------------------------------------------------------------
kb_send:
        push    eax
        push    ecx
        mov     ecx,100000
ks_wait:
        in      al,KB_CMD
        test    al,2                    ; input buffer still full?
        jz      ks_go
        dec     ecx
        jnz     ks_wait
        pop     ecx
        pop     eax
        ret
ks_go:
        pop     ecx
        pop     eax
        out     KB_DATA,al
        ret

;=====================================================================
; kb_status - ZF set if there is nothing to read (IOS_CONSTAT).
;
; The Break key's mark is something to read (kb_getchar), and the 0000h
; the BIOS leaves in the ring behind it is not: MS-DOS's CON takes it
; out when asked for status and looks again (mscon.asm, CON$RDND).
;=====================================================================
kb_status:
        push    eax
        push    ebx
        pushfd
        cli                             ; kb_break moves the head as well
ks_again:
        cmp     byte ptr ds:[DOSDATA + GNLS_BRKFLAG],0
        jne     ks_yes                  ; the mark is waiting
        movzx   ebx,word ptr ds:[BDA_KBHEAD]
        cmp     bx,word ptr ds:[BDA_KBTAIL]
        je      ks_no
        cmp     word ptr ds:[ebx+BDA_BASE],0
        jne     ks_yes                  ; a key
        add     ebx,2                   ; a Break's 0000h: gone, and again
        cmp     bx,word ptr ds:[BDA_KBEND]
        jb      ks_nowrap
        movzx   ebx,word ptr ds:[BDA_KBSTART]
ks_nowrap:
        mov     word ptr ds:[BDA_KBHEAD],bx
        jmp     short ks_again
ks_yes:
        popfd                           ; the caller's interrupt flag, and
        or      esp,esp                 ; then ZF clear
        jmp     short ks_out
ks_no:
        popfd
        cmp     eax,eax                 ; ZF set
ks_out:
        pop     ebx
        pop     eax
        ret

;=====================================================================
; kb_getchar - block until a key arrives, then return it in AX
;              (AL = ASCII, AH = scan code).  IOS_CONIN.
;
; THIS IS THE DOS CONSOLE'S READ, and it reads two keys as MS-DOS's CON
; does (mscon.asm, CHRIN).  The Break key is a ^C, AX = 0003h, taken
; from DOS's INT 1Bh handler's mark (kb_break) before anything in the
; ring - and the 0000h the BIOS leaves behind it is skipped, so that a
; program whose own INT 1Bh did not pass the call on gets no ^C at all.
; And Ctrl+PrtSc, 7200h, is a ^P: the printer echo goes on or off
; (stat_check in DOS\INT21.INC).
;=====================================================================
kb_getchar:
        push    ebx
        push    ecx
kg_wait:
        cli
        cmp     byte ptr ds:[DOSDATA + GNLS_BRKFLAG],0
        jne     kg_brk
        mov     bx,word ptr ds:[BDA_KBHEAD]
        cmp     bx,word ptr ds:[BDA_KBTAIL]
        jne     kg_have
        sti
        hlt                             ; idle until the next interrupt
        jmp     short kg_wait
kg_brk:
        mov     byte ptr ds:[DOSDATA + GNLS_BRKFLAG],0
        sti
        mov     eax,3
        jmp     short kg_notgrey
kg_have:
        movzx   ebx,bx
        movzx   eax,word ptr ds:[ebx+BDA_BASE]
        lea     ecx,[ebx+2]
        cmp     cx,word ptr ds:[BDA_KBEND]
        jb      kg_nowrap
        movzx   ecx,word ptr ds:[BDA_KBSTART]
kg_nowrap:
        mov     word ptr ds:[BDA_KBHEAD],cx
        sti

        ; The word as it was in the ring, before the fold below can
        ; make a zero of anything else.  Nothing in this decoder or the
        ; ROM's puts 0000h in the ring but Ctrl-Break.
        or      ax,ax
        jz      kg_wait                 ; the Break key's leftover
        cmp     ax,7200h
        jne     kg_notbrk
        mov     al,'P' - '@'            ; Ctrl+PrtSc
        jmp     short kg_notgrey
kg_notbrk:
        ; E0h IN THE ASCII BYTE MEANS "THE GREY ONE", and this call is
        ; the classic one.  INT 16h function 00h folds it to a zero and
        ; function 10h does not; the DOS console API has no function
        ; 10h, and every program reading a key through INT 21h tests
        ; AL for zero to find an extended key.  Leaving E0h standing
        ; would make an arrow key look like a printable character.
        ; The scan code in AH is untouched and is what tells them
        ; apart anyway.
        ;
        ; WITH NO SCAN CODE, 00E0h IS A CHARACTER: Alt and 224 on the
        ; keypad, a program's INT 16h function 05h, or a layout's E0h
        ; (kn_nomark).  MS-DOS 6.22 gives it as E0h (measured).  Folded,
        ; it was a zero with a zero for its scan code, and the program
        ; reading that scan code took the next key for it.  The grey
        ; keys this decoder makes have their scan codes (kb_grey).
        ;
        ; F0h WITH A SCAN CODE IS A MARK TOO, a 101-key BIOS's on the
        ; keys an 84-key board lacks (Alt+Backspace is 0EF0h).  INT 16h
        ; function 10h makes 00h of it, so 6.22's console gives 00h and
        ; 0Eh (measured).  It is in the ring when a DOS program has
        ; hooked INT 09h and the ROM decodes the keys, or by 05h.  An
        ; F0h with no scan code is the character: Alt and 240, or a
        ; layout's, as the Cyrillic capital Yo of code page 866.
        cmp     al,0E0h
        je      kg_mark
        cmp     al,0F0h
        jne     kg_notgrey
kg_mark:
        or      ah,ah
        jz      kg_notgrey              ; 00E0h or 00F0h, a character
        xor     al,al
kg_notgrey:
        pop     ecx
        pop     ebx
        ret

;=====================================================================
; kb_bdaflags - mirror the modifier state into 40:17, where a program
;               that wants to know whether Shift is down looks for it.
;
; The internal byte stays the master for the keys that are HELD,
; because it carries KBF_E0, which is a decoding state and not a fact
; about the keyboard.  The top four bits of 40:17 are not held keys
; and are not written from here: the three locks have their master
; there (kb_lock), and Insert is nobody's.  Left and right shift are
; not told apart here, so both bits move together - a program testing
; either one gets the right answer, and one testing them separately
; learns that both are down, which is the least wrong thing available.
;=====================================================================
kb_bdaflags:
        push    eax
        push    ebx
        mov     bl,[kb_flags]
        xor     al,al
        test    bl,KBF_SHIFT
        jz      kbf_noshift
        or      al,BDAK_RSHIFT OR BDAK_LSHIFT
kbf_noshift:
        test    bl,KBF_CTRL
        jz      kbf_noctrl
        or      al,BDAK_CTRL
kbf_noctrl:
        test    bl,KBF_ALT
        jz      kbf_noalt
        or      al,BDAK_ALT
kbf_noalt:
        mov     bl,byte ptr ds:[BDA_KBFLAG]
        and     bl,0F0h
        or      al,bl
        mov     byte ptr ds:[BDA_KBFLAG],al
        pop     ebx
        pop     eax
        ret

;=====================================================================
; A NATIONAL LAYOUT.
;
; MS-DOS's KEYB was a resident program on INT 09h with its tables read
; from KEYBOARD.SYS.  The keyboard here is the kernel's - IRQ 1 never
; reaches an INT 09h unless a DOS box has hooked it - so the layout is
; a table this decoder is handed and consults: KEYB.COM reads it out of
; KEYBOARD.SYS and passes it down (21h/F1h AL=22h, IOS_KBLAYOUT), and
; the decoder that typed US keys types that country's.  What the table
; is, is KBL_ in PMDOS.INC.
;
; A key the layout names is translated from it; any other key - the
; function keys, the cursor pad, Enter, the space bar - goes on through
; the code above as it always did.
;
; AH is the key's own scan code going in and coming out, whatever is
; printed on the key.  The one exception is Alt and a letter, which
; has no character to be told by: that is reported as the US key with
; that letter on it, so that Alt+Z is the key marked Z.
;=====================================================================
kb_nat:
        mov     ah,al
        push    esi
        push    edi
        push    ecx
        push    edx
        mov     esi,dword ptr [kb_layout]

        cmp     ah,39h                  ; the space bar, after a dead key:
        jne     kn_notspace             ; the accent by itself
        cmp     byte ptr [kb_dead],0
        je      kn_us
        test    byte ptr [kb_flags],KBF_CTRL OR KBF_ALT
        jnz     kn_us
        mov     al,' '
        jmp     kn_char
kn_notspace:
        cmp     ah,53h                  ; the keypad's decimal key
        jne     kn_find
        test    byte ptr [kb_flags],KBF_CTRL OR KBF_ALT
        jnz     kn_us
        mov     al,byte ptr [esi+KBL_DECIMAL]
        or      al,al
        jz      kn_us
        jmp     kn_char

kn_find:
        movzx   ecx,byte ptr [esi+KBL_NKEYS]
        lea     edi,[esi+KBL_KEYS]
kn_scan:
        or      ecx,ecx
        jz      kn_us                   ; not a key the layout names
        cmp     byte ptr [edi+KBLK_SCAN],ah
        je      kn_hit
        add     edi,KBLK_LEN
        dec     ecx
        jmp     kn_scan

;--- EDI -> the key.  Which of its four characters? -------------------
; AltGr is the right-hand Alt, or Ctrl and Alt together, as it was for
; KEYB: an 84-key board has no right-hand Alt.
kn_hit:
        mov     bl,byte ptr [kb_flags]
        test    bl,KBF_ALTGR
        jnz     kn_third
        mov     bh,bl
        and     bh,KBF_CTRL OR KBF_ALT
        cmp     bh,KBF_CTRL OR KBF_ALT
        jne     kn_first
kn_third:
        mov     edx,2
        test    bl,KBF_SHIFT
        jz      kn_thirdlv
        inc     edx
kn_thirdlv:
        call    kn_level
        jc      kn_isdead
        or      al,al
        jnz     kn_char
        jmp     kn_asalt                ; nothing there: Alt and the key

kn_first:
        test    bl,KBF_ALT
        jnz     kn_asalt
        test    bl,KBF_CTRL
        jnz     kn_asctrl
        xor     edx,edx
        test    bl,KBF_SHIFT
        jz      kn_nosh
        inc     edx
kn_nosh:
        test    byte ptr ds:[BDA_KBFLAG],BDAK_CAPS      ; Caps Lock shifts
        jz      kn_nocaps               ; the keys the layout says it
                                        ; shifts, and Shift undoes it
        test    byte ptr [edi+KBLK_FLAGS],KBLK_CAPS
        jz      kn_nocaps
        xor     edx,1
kn_nocaps:
        call    kn_level
        jc      kn_isdead
        or      al,al
        jz      kn_none                 ; the key types nothing here
        jmp     kn_char

;--- Ctrl and a key: by the letter the layout has on it ---------------
kn_asctrl:
        xor     edx,edx
        call    kn_level
        jc      kn_us
        mov     bl,al
        or      bl,20h
        cmp     bl,'a'
        jb      kn_us
        cmp     bl,'z'
        ja      kn_us
        and     al,1Fh
        jmp     kn_store

;--- Alt and a key: the US key that letter is on ----------------------
kn_asalt:
        xor     edx,edx
        call    kn_level
        jc      kn_us
        mov     bl,al
        or      bl,20h
        cmp     bl,'a'
        jb      kn_us
        cmp     bl,'z'
        ja      kn_us
        movzx   ebx,bl
        mov     ah,byte ptr [kb_letscan + ebx - 'a']
        xor     al,al
        jmp     kn_store

;--- a dead key: AL = which.  It waits for the next character ---------
kn_isdead:
        cmp     byte ptr [kb_dead],0
        je      kn_wait
        push    eax                     ; two in a row: the first one's
        mov     al,0FFh                 ; accent by itself, and the second
        call    kb_compose              ; waits.  FFh is in no dead key's
        pop     eax                     ; list, so only the accent is put
kn_wait:
        inc     al
        mov     byte ptr [kb_dead],al
        mov     byte ptr [kb_deadscan],ah
kn_none:
        pop     edx
        pop     ecx
        pop     edi
        pop     esi
        jmp     kb_clr_e0

kn_char:
        call    kb_compose
        call    kn_nomark
kn_store:
        pop     edx
        pop     ecx
        pop     edi
        pop     esi
        jmp     kb_store

kn_us:                                  ; the US tables after all
        mov     al,ah
        pop     edx
        pop     ecx
        pop     edi
        pop     esi
        jmp     kb_us

;---------------------------------------------------------------------
; kn_level - EDI -> a key, EDX = the level, 0 to 3 -> AL = its byte.
;            CF set if that byte is a dead key's number.
;---------------------------------------------------------------------
kn_level:
        push    ecx
        mov     al,byte ptr [edi+KBLK_CHARS+edx]
        mov     cl,dl
        mov     ch,KBLK_DEAD
        shl     ch,cl
        test    byte ptr [edi+KBLK_FLAGS],ch
        pop     ecx
        jz      knl_char
        stc
        ret
knl_char:
        clc
        ret

;---------------------------------------------------------------------
; kn_nomark - AL = a character the layout makes, AH = its key.  An E0h
;             or an F0h goes into the ring with 00h for its scan code.
;
; IN THE RING E0h AND F0h WITH A SCAN CODE ARE MARKS: a grey key's, and
; a 101-key BIOS's for the keys an 84-key board lacks.  The console
; (kb_getchar) and INT 16h function 00h make an extended key of either,
; so the Cyrillic er of code page 866 and the O acute of 850 and 852
; came out as 00h and a scan code, or not at all in a line.  MS-DOS
; 6.22's KEYB stores them with no scan code (measured: Hungarian O
; acute 00E0h where o acute is 0DA2h; Russian er 00E0h, Yo 00F0h), and
; so does this decoder now.  Every other character keeps its key's.
;---------------------------------------------------------------------
kn_nomark:
        cmp     al,0E0h
        je      knm_zero
        cmp     al,0F0h
        jne     knm_out
knm_zero:
        xor     ah,ah
knm_out:
        ret

;---------------------------------------------------------------------
; kb_compose - AL = a character, AH = its key.  With a dead key waiting,
;              AL becomes what the accent makes of the character; and
;              if it makes nothing of it, the accent goes into the ring
;              by itself first and AL follows it, which is what KEYB
;              did.  A space is the accent by itself.
;---------------------------------------------------------------------
kb_compose:
        cmp     byte ptr [kb_dead],0
        jne     kc_have
        ret
kc_have:
        push    ebx
        push    ecx
        push    esi
        movzx   ebx,byte ptr [kb_dead]
        dec     ebx
        mov     byte ptr [kb_dead],0
        mov     esi,dword ptr [kb_layout]
        or      esi,esi
        jz      kc_out                  ; the layout went while it waited
        movzx   ecx,byte ptr [esi+KBL_NKEYS]
        imul    ecx,KBLK_LEN
        lea     esi,[esi+KBL_KEYS+ecx]  ; the first dead key
kc_skip:
        or      ebx,ebx
        jz      kc_this
        movzx   ecx,byte ptr [esi+1]
        lea     esi,[esi+2+ecx*2]
        dec     ebx
        jmp     kc_skip
kc_this:
        cmp     al,' '
        je      kc_alone
        movzx   ecx,byte ptr [esi+1]
        lea     ebx,[esi+2]
kc_pair:
        or      ecx,ecx
        jz      kc_both
        cmp     byte ptr [ebx],al
        je      kc_made
        add     ebx,2
        dec     ecx
        jmp     kc_pair
kc_made:
        mov     al,byte ptr [ebx+1]
        jmp     kc_out
kc_alone:
        cmp     byte ptr [esi],0        ; a page with no such character
        je      kc_out                  ; types the space
        mov     al,byte ptr [esi]
        jmp     kc_out
kc_both:
        cmp     byte ptr [esi],0
        je      kc_out
        push    eax
        mov     al,byte ptr [esi]
        mov     ah,byte ptr [kb_deadscan]
        call    kn_nomark
        call    kb_put
        pop     eax
kc_out:
        pop     esi
        pop     ecx
        pop     ebx
        ret

;--- Ctrl+Alt+F1, Ctrl+Alt+F2 -----------------------------------------
kb_hotus:
        xor     dl,dl
        jmp     kb_hot
kb_hotnat:
        mov     dl,1
kb_hot:
        call    kb_setmode
        jmp     kb_clr_e0

;---------------------------------------------------------------------
; kb_setmode - DL = 0 the US keyboard, 1 the layout, if there is one.
;---------------------------------------------------------------------
kb_setmode:
        cmp     dword ptr [kb_layout],0
        jne     ksm_have
        xor     dl,dl
ksm_have:
        mov     byte ptr [kb_layon],dl
        mov     byte ptr [kb_dead],0
        and     byte ptr [kb_flags],NOT KBF_ALTGR
        and     byte ptr [kb_boxfl],NOT KBF_ALTGR
        ret

;=====================================================================
; kb_laysvc - IOS_KBLAYOUT.  AL = a KLS_* function (PMDOS.INC).
;
; KLS_SET ALSO PUTS THE DOS BOX'S INT 09h ON THE STUB, the first time
; there is a layout to need it.  A box that hooks INT 09h is given the
; scan codes and decodes them itself, or chains to the handler it
; found - which was the ROM's, and the ROM types US keys.  MS-DOS's
; KEYB was the handler such a program found; so from here on what it
; finds is a HLT in the DOS data segment (GNLS_KBSTUB), and kb_hlt
; answers it with this decoder.  Only if nothing has hooked INT 09h
; already: a resident program in front keeps the ROM's address and
; goes on reaching the ROM, which no table can change.
;=====================================================================
kb_laysvc:
        cmp     al,KLS_RAW
        je      kly_raw
        cmp     al,KLS_RAWREAD
        je      kly_rawrd
        cmp     al,KLS_GET
        je      kly_get
        cmp     al,KLS_MODE
        je      kly_mode
        cmp     al,KLS_INJECT
        je      kly_inject
        cmp     al,KLS_SET
        jne     kly_out
        pushfd
        cli
        push    eax
        mov     dword ptr [kb_layout],esi
        push    edx
        mov     dl,1
        call    kb_setmode
        pop     edx
        or      esi,esi
        jz      kly_done
        or      dl,dl
        jz      kly_done
        cmp     byte ptr [kb_stubon],0
        jne     kly_done
        mov     eax,dword ptr ds:[IVT_INT09]
        cmp     eax,dword ptr [kb_romint9]
        jne     kly_done
        mov     dword ptr [kb_bios9],eax
        mov     eax,(DOSDATA_SEG SHL 16) + GNLS_KBSTUB
        mov     dword ptr ds:[IVT_INT09],eax
        mov     dword ptr [kb_romint9],eax
        mov     byte ptr [kb_stubon],1
kly_done:
        pop     eax
        popfd
kly_out:
        ret
kly_get:
        mov     esi,dword ptr [kb_layout]
        mov     al,byte ptr [kb_layon]
        ret
kly_mode:
        pushfd
        cli
        call    kb_setmode
        popfd
        ret

;--- KLS_INJECT: DL = a scan code, taken exactly as IRQ 1 takes one off
;--- the port - decoded into the ring, or queued for a box that has
;--- hooked INT 09h and delivered to it when it next runs.  It is how a
;--- test presses a key with nobody at the keyboard, as IOS_MSINJECT is
;--- for the mouse.
;---
;--- DH = 1 when the caller is a DOS box.  A box that asks is inside a
;--- DOS call, and a key that arrives then is the kernel's to decode
;--- (v86_active); the key a test means is the one that arrives while
;--- its own code is running, so for a box the code is taken as that.
kly_inject:
        pushfd
        cli
        pushad
        mov     al,dl
        mov     bl,byte ptr ds:[v86_active]
        push    ebx
        or      dh,dh
        jz      kli_go
        mov     byte ptr ds:[v86_active],1
kli_go:
        call    kb_byte
        pop     ebx
        mov     byte ptr ds:[v86_active],bl
        popad
        popfd
        ret

;=====================================================================
; THE SCAN CODES A NATIVE PROGRAM ASKED FOR (KLS_RAW, KLS_RAWREAD:
; 21h/F0h AL=0Fh and 10h).
;
; A ring that IRQ 1 fills (kbr_put, from kb_byte) and the program
; empties.  The interrupt moves only the tail and the reader only the
; head, a byte each, so neither has to keep the other out.  A code that
; finds the ring full is dropped, as the BIOS drops a key: KBR_SIZE is
; some forty keys pressed and let go between two reads.
;
; THE RING THE BIOS KEEPS IS LEFT AS IT WAS.  Keys typed before the
; program asked are still in it for whoever reads next, and what the
; shift keys did while the program had the keyboard has been counted
; all along (kb_decode), so the state is right when it gives it back.
;=====================================================================
kbr_put:                                ; AL = the code; all preserved
        push    ebx
        push    ecx
        movzx   ebx,byte ptr [kbr_tail]
        lea     ecx,[ebx+1]
        and     cl,KBR_SIZE - 1
        cmp     cl,byte ptr [kbr_head]
        je      krp_full
        mov     [kbr + ebx],al
        mov     byte ptr [kbr_tail],cl
krp_full:
        pop     ecx
        pop     ebx
        ret

;--- KLS_RAW: DL = 1 on, 0 off.  Whatever was kept goes either way: a
;--- program starts with the keys pressed from now on, and nothing is
;--- left for the next one that asks.
kly_raw:
        pushfd
        cli
        mov     byte ptr [kb_rawon],0
        mov     byte ptr [kbr_head],0
        mov     byte ptr [kbr_tail],0
        or      dl,dl
        jz      klr_off
        mov     byte ptr [kb_rawon],1
klr_off:
        popfd
        ret

;--- KLS_RAWREAD: EDI -> room, ECX = its bytes -> ECX = the bytes moved.
kly_rawrd:
        push    eax
        push    ebx
        push    edx
        push    edi
        xor     edx,edx
krr_next:
        cmp     edx,ecx
        jae     krr_done
        movzx   ebx,byte ptr [kbr_head]
        cmp     bl,byte ptr [kbr_tail]
        je      krr_done
        mov     al,[kbr + ebx]
        mov     [edi],al
        inc     edi
        inc     edx
        inc     bl
        and     bl,KBR_SIZE - 1
        mov     byte ptr [kbr_head],bl
        jmp     short krr_next
krr_done:
        mov     ecx,edx
        pop     edi
        pop     edx
        pop     ebx
        pop     eax
        ret

;=====================================================================
; kb_hlt - ESI -> a box's context, stopped at a HLT.  CF clear if the
;          HLT was the INT 09h stub's: the box's keyboard handler has
;          passed the key on, and this is what it was passed to.
;
; What the ROM's handler did there, this does: read the code the
; controller is holding, put the key in the ring, publish the shift
; state, end the interrupt, and return.
;=====================================================================
kb_hlt:
        cmp     byte ptr [kb_stubon],0
        je      kbh_no
        cmp     dword ptr [esi+V86C_CS],DOSDATA_SEG
        jne     kbh_no
        cmp     word ptr [esi+V86C_EIP],GNLS_KBSTUB
        jne     kbh_no
        pushad
        pushfd
        cli
        cmp     byte ptr [kb_lvalid],0  ; nothing was ever latched: a call
        je      kbh_eoi                 ; from nowhere, and no key in it
        mov     byte ptr [kb_obf],0     ; the read of port 60h
        mov     al,byte ptr [kb_latch]
        call    kb_boxkey
kbh_eoi:
        popfd
        mov     edx,20h                 ; the end of the interrupt, to the
        mov     al,20h                  ; box's own controller
        call    vpc_out
        call    vd_frame                ; and the IRET
        popad
        clc
        ret
kbh_no:
        stc
        ret

;---------------------------------------------------------------------
; kb_boxkey - AL = a scan code as the box was given it.  Decoded by
;             the code above, with the BOX'S shift state and not the
;             wire's: the two streams are the same codes at different
;             times, and a Shift released on the wire is still down for
;             a key the box has not been given yet.  kbq_put makes the
;             two agree whenever the box has caught up.  Interrupts off.
;---------------------------------------------------------------------
kb_boxkey:
        mov     bl,byte ptr [kb_flags]
        xchg    bl,byte ptr [kb_boxfl]
        mov     byte ptr [kb_flags],bl
        mov     bl,byte ptr [kb_forbox]
        push    ebx
        mov     byte ptr [kb_forbox],0
        call    kb_decode               ; the key into the ring, and the
        pop     ebx                     ; box's shift state into 40:17
        mov     byte ptr [kb_forbox],bl
        mov     bl,byte ptr [kb_flags]
        xchg    bl,byte ptr [kb_boxfl]
        mov     byte ptr [kb_flags],bl
        ret

;=====================================================================
; kb_park - AL = 0: the machine is about to be handed to real mode,
;           where a HLT is a HLT, so the stub becomes a jump to the
;           handler the ROM left - a resident program that chained to
;           the stub goes on to the ROM, and Windows and its DOS boxes
;           have the US keyboard under their own drivers.  AL = 1: it
;           has come back.
;
; THE LIGHTS GO DOWN WITH THE KEYBOARD.  Nothing new is said to it once
; the trip has begun and whatever was being said is finished first: the
; answer to a command would arrive down there, where nobody is waiting
; for it, at a keyboard left waiting for the rest.  And what ran down
; there lit them as it liked, so coming back they are lit again from
; 40:17 whatever the driver last told them.
;=====================================================================
kb_park:
        or      al,al
        jnz     kbp_up
        mov     byte ptr [kb_parked],1
        call    kb_quiet
        cmp     byte ptr [kb_stubon],0
        je      kbp_out
        push    eax
        mov     byte ptr ds:[DOSDATA + GNLS_KBSTUB],0EAh        ; JMP FAR
        mov     eax,dword ptr [kb_bios9]
        mov     dword ptr ds:[DOSDATA + GNLS_KBSTUB + 1],eax
        pop     eax
        ret
kbp_up:
        mov     byte ptr [kb_parked],0
        mov     byte ptr [kb_ledcur],0FFh       ; no three lights say this
        cmp     byte ptr [kb_stubon],0
        je      kbp_out
        mov     dword ptr ds:[DOSDATA + GNLS_KBSTUB],9090CFF4h  ; HLT, IRET
        mov     byte ptr ds:[DOSDATA + GNLS_KBSTUB + 4],90h
kbp_out:
        ret

; Where the US keyboard has each letter, a to z: what Alt and a letter
; is reported as.
kb_letscan:
        db      1Eh,30h,2Eh,20h,12h,21h,22h,23h,17h,24h,25h,26h,32h
        db      31h,18h,19h,10h,13h,1Fh,14h,16h,2Fh,11h,2Dh,15h,2Ch

;=====================================================================
; Scan code translation, indexed by make code 00h..58h.
; Zero means "no ASCII equivalent" - the caller still gets the scan
; code in AH, which is how function and cursor keys are reported.
;=====================================================================
kb_lower:
        db      0,27,'1','2','3','4','5','6','7','8','9','0','-','=',8
        db      9,'q','w','e','r','t','y','u','i','o','p','[',']',13
        db      0                                       ; 1D ctrl
        db      'a','s','d','f','g','h','j','k','l',';',27h,60h
        db      0                                       ; 2A left shift
        db      5Ch                                     ; 2B backslash
        db      'z','x','c','v','b','n','m',',','.','/'
        db      0                                       ; 36 right shift
        db      '*'                                     ; 37 keypad star
        db      0                                       ; 38 alt
        db      ' '                                     ; 39 space
        db      0                                       ; 3A caps lock
        db      0,0,0,0,0,0,0,0,0,0                     ; 3B-44 F1-F10
        db      0,0                                     ; 45 num, 46 scroll
        db      '7','8','9','-','4','5','6','+','1','2','3','0','.'
        db      0,0,0                                   ; 54-56
        db      0,0                                     ; 57-58 F11, F12

kb_upper:
        db      0,27,'!','@','#','$','%','^','&','*','(',')','_','+',8
        db      9,'Q','W','E','R','T','Y','U','I','O','P','{','}',13
        db      0
        db      'A','S','D','F','G','H','J','K','L',':',22h,7Eh
        db      0
        db      7Ch                                     ; 2B pipe
        db      'Z','X','C','V','B','N','M','<','>','?'
        db      0
        db      '*'
        db      0
        db      ' '
        db      0
        db      0,0,0,0,0,0,0,0,0,0
        db      0,0
        db      '7','8','9','-','4','5','6','+','1','2','3','0','.'
        db      0,0,0
        db      0,0

;=====================================================================
kb_flags    db  0                       ; the decoder's state.  The buffer
                                        ; it fills is the machine's, at
                                        ; 40:1E - see the head comment
kb_boxfl    db  0                       ; ...and the box's own copy of it,
                                        ; for the codes it has been given
                                        ; (kb_boxkey)
kb_layon    db  0                       ; 1 while keys are translated by
                                        ; KEYB's layout
kb_stubon   db  0                       ; 1 once INT 09h ends at GNLS_KBSTUB
kb_dead     db  0                       ; a dead key is waiting: its number
                                        ; and one
kb_deadscan db  0                       ; ...and the key it was
kb_ledcur   db  0                       ; the lights as the keyboard was
                                        ; last told: bit 0 Scroll, 1 Num,
                                        ; 2 Caps.  FFh for "ask again"
kb_parked   db  0                       ; the machine is real mode's: nothing
                                        ; is said to the keyboard
kb_cmdst    db  0                       ; a KCS_*: where the conversation
                                        ; with the keyboard has got to
kb_cmdbyte  db  0                       ; ...the command it is about
kb_cmdarg   db  0                       ; ...that command's argument
kb_cmdleft  db  0                       ; ...and the tries it has left
kb_rateowed db  0                       ; KEYRATE= has not been sent yet
kb_ratewant db  2Bh                     ; ...and is this byte.  2Bh is the
                                        ; power-on rate - 10.9 a second after
                                        ; half a second - and is what a USB
                                        ; keyboard repeats at until KEYRATE=
                                        ; says otherwise (USBHID.INC)
            db  0,0
kb_cmdwhen  dd  0                       ; the tick the last byte was sent at
kb_layout   dd  0                       ; -> the KBL_ record, in PMDOS's
                                        ; memory, or 0 for the US keyboard
kb_bios9    dd  0                       ; INT 09h as the ROM left it, once
                                        ; kb_romint9 is the stub instead
kb_forbox   db  0                       ; this scan code belongs to the DOS
                                        ; box, so decode it for Ctrl-Alt-Del
                                        ; and the modifier state and stop
kb_romint9  dd  0                       ; INT 09h as the ROM left it, taken
                                        ; at boot: anything else in that slot
                                        ; is a guest's own handler
kb_latch    db  0                       ; the guest's port 60h, standing in
kb_lvalid   db  0                       ; for the 8042's output register...
kb_obf      db  0                       ; ...and its "there is a byte" bit
kbq_head    db  0
kbq_tail    db  0
kbq         db  KBQ_SIZE dup (0)
kb_rawon    db  0                       ; a native program reads the scan
                                        ; codes itself (KLS_RAW)
kbr_head    db  0
kbr_tail    db  0
kbr         db  KBR_SIZE dup (0)
