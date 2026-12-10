;=====================================================================
; VTIMER.INC - the timer a DOS box believes in
;
; THE TIMER'S INTERRUPT WAS THE KERNEL'S AND NOBODY ELSE'S.  irq_timer
; kept 40:6C, ran the floppy motor down and went back, and a DOS box
; never saw INT 08h - so INT 1Ch never happened either.  A resident
; clock, a screen blanker, a music player and every game that paces
; itself off the timer hooked one of the two and was never called.
;
; So every tick is now OWED to the box as well (vpc_tick), and goes in
; through the box's interrupt controller like a card's interrupt does
; (VPIC.INC): at the vector the box's first controller is based at,
; when the box's interrupt flag is set, in service until the EOI.
;
; THE BIOS'S OWN HANDLER IS NOT WHAT IT REACHES.  INT 08h in the box's
; vector table points at a stub of the kernel's (vt_code, planted once
; at boot), and a program that hooks INT 08h and passes it on reaches
; the stub where on DOS it would have reached the BIOS.  The stub
; calls INT 1Ch and sends the EOI - and that is all, because the rest
; of the BIOS's handler is the kernel's: 40:6C is counted in protected
; mode, where the kernel's own timeouts can see it, and the floppy
; motor belongs to the kernel's floppy calls.  Letting the ROM's
; handler run in the box as well would count every tick twice and
; switch the motor off under a transfer.
;
; IN REAL MODE THE STUB IS THE ROM'S AGAIN.  The vector table is the
; same table when the machine has been handed to Windows (a park), and
; a BIOS call the kernel makes reaches the stub as well, through
; rq_timer (IORM.ASM) and the copy of this table it was given; there
; the ROM's handler is the only thing counting.  So the stub asks
; first: SMSW says whether it is in V86 at all, and a byte of its own
; says whether the V86 monitor around it is this kernel's rather than
; Windows', and in either other case it jumps on to the ROM.
;
; NOBODY LISTENING, NOTHING DELIVERED.  With INT 08h still at the stub
; and INT 1Ch still the ROM's do-nothing IRET, a tick in the box would
; be five traps that end where they started, eighteen times a second,
; so the line is dropped instead (vt_hooked).
;
; A FASTER TIMER.  A game that wants its INT 08h seventy times a second
; programs channel 0 itself, and the box's ports to the timer go to the
; timer: what the game asked for is what it gets.  But 40:6C is the
; kernel's clock and it is counted per interrupt, so 43h and 40h are
; WATCHED (vt_out) for the divisor, and irq_timer counts a tick of the
; clock only every 65536 counts of the timer's input (vt_whole).  The
; clock keeps 18.2 Hz and the game keeps its seventy.  The ports are
; not stood in for: every byte reaches the 8254 as it was written.
; During a BIOS call the count goes on in rq_timer, which hands the
; ROM's handler whole ticks only: vt_div and vt_acc go down to it and
; come back (rq_down and rq_up, RMCALL.INC).
;
; Included by IOPM.ASM, after VPIC.INC.
;=====================================================================

;---------------------------------------------------------------------
; The stub.  Sixteen-bit code, planted at VT_STUB in the paragraphs
; IOS_BUSINIT is given; the two fields are at fixed offsets in it.
;
;   00  50                push    ax
;   01  0F 01 E0          smsw    ax
;   04  A8 01             test    al,1            ; real mode:
;   06  74 12             jz      rom             ; the ROM's
;   08  2E 80 3E ll hh 00 cmp     byte ptr cs:[ours],0
;   0E  74 0A             je      rom             ; Windows': the ROM's
;   10  58                pop     ax
;   11  CD 1C             int     1Ch
;   13  50                push    ax
;   14  B0 20             mov     al,20h
;   16  E6 20             out     20h,al          ; to the box's controller
;   18  58                pop     ax
;   19  CF                iret
;   1A  58          rom:  pop     ax
;   1B  2E FF 2E ll hh    jmp     dword ptr cs:[romvec]
;   20  ours    db 1
;   21          db 0
;   22  romvec  dd ?
;---------------------------------------------------------------------
VTS_OURS        EQU     20h
VTS_ROM         EQU     22h
VTS_LEN         EQU     26h
.ERRE   (VT_STUB + VTS_LEN) LE (BUS_PARAS * 16), <the INT 08h stub does not fit in BUS_PARAS>

vt_code         db      50h, 0Fh, 01h, 0E0h, 0A8h, 01h, 74h, 12h
                db      2Eh, 80h, 3Eh
                dw      VT_STUB + VTS_OURS
                db      00h, 74h, 0Ah
                db      58h, 0CDh, 1Ch, 50h, 0B0h, 20h, 0E6h, 20h, 58h, 0CFh
                db      58h, 2Eh, 0FFh, 2Eh
                dw      VT_STUB + VTS_ROM
                db      1, 0
                dd      0
.ERRNZ  ($ - vt_code) - VTS_LEN, <vt_code is not VTS_LEN bytes>

;=====================================================================
; vt_setup - AX = the bus paragraphs' segment, from IOS_BUSINIT, or 0.
;            Plant the stub and point INT 08h at it - once, like every
;            vector the kernel plants, so that a resident program that
;            hooks it stays hooked.  The ROM's handler is what the stub
;            hands real mode to.
;=====================================================================
vt_setup:
        pushad
        movzx   eax,ax
        or      eax,eax
        jz      vtu_none
        mov     edi,eax
        shl     edi,4
        add     edi,VT_STUB
        mov     dword ptr [vt_flat],edi
        mov     esi,OFFSET vt_code
        mov     ecx,VTS_LEN
        cld
        rep     movsb
        mov     edi,dword ptr [vt_flat]
        mov     ebx,dword ptr ds:[08h * 4]
        mov     dword ptr [edi+VTS_ROM],ebx
        shl     eax,16
        mov     ax,VT_STUB
        mov     dword ptr [vt_entry],eax
        mov     dword ptr ds:[08h * 4],eax
        mov     dword ptr [vpc_boot],eax        ; "not hooked" is now the stub
vtu_none:
        popad
        ret

;=====================================================================
; vt_park - AL = 0: the machine is about to be handed to real mode, and
;           whatever V86 monitor runs a DOS program next is not this
;           one; AL = 1: it is back.
;
; Back means the timer is as somebody else left it.  Windows puts it
; back to 18.2 Hz on its way out and nothing here watched it in the
; meantime, so the count is believed to be the BIOS's again.
;
; And the clock that does not go back (ck_park) follows 40:6C while the
; machine is somebody else's, with the clock chip read at the park to
; judge it by; the drivers' waits open no window for it.
;=====================================================================
vt_park:
        push    edi
        mov     edi,dword ptr [vt_flat]
        or      edi,edi
        jz      vtp_none
        mov     byte ptr [edi+VTS_OURS],al
vtp_none:
        call    ck_park
        mov     byte ptr [io_iwin],al   ; 0 down, 1 back
        or      al,al
        jz      vtp_out
        mov     dword ptr [vt_div],PIT_FULL
        mov     dword ptr [vt_acc],0
        mov     byte ptr [vt_flip],0
vtp_out:
        pop     edi
        ret

;=====================================================================
; vt_tick - irq_timer, once an interrupt.  CF clear if the clock at
;           40:6C has a whole tick to count, CF set if not yet.
;=====================================================================
vt_tick:
        push    eax
        mov     eax,dword ptr [vt_div]
        add     eax,dword ptr [vt_acc]
        sub     eax,PIT_FULL
        jb      vtt_part
        mov     dword ptr [vt_acc],eax
        pop     eax
        clc
        ret
vtt_part:
        add     eax,PIT_FULL
        mov     dword ptr [vt_acc],eax
        pop     eax
        stc
        ret

;=====================================================================
; vt_hooked - CF clear if anybody in the box is listening to the
;             timer: INT 08h is not the stub, or INT 1Ch is not what
;             the BIOS left there.  EDX = the vector line 0 is at in
;             the box.  Everything preserved.
;
; With no stub there is nothing to listen with - a tick delivered to
; the ROM's handler in the box would count 40:6C twice - so the answer
; is no.
;=====================================================================
vt_hooked:
        push    eax
        cmp     dword ptr [vt_entry],0
        je      vth_no
        mov     eax,dword ptr ds:[edx*4]
        cmp     eax,dword ptr [vt_entry]
        jne     vth_yes
        mov     eax,dword ptr ds:[1Ch * 4]
        cmp     eax,dword ptr [vt_boot1c]
        je      vth_no
vth_yes:
        pop     eax
        clc
        ret
vth_no:
        pop     eax
        stc
        ret

;=====================================================================
; vt_out - DX = 40h or 43h, AL = a byte for it, from vio_out.  It goes
;          to the timer as written; what it says about channel 0's
;          divisor is kept.
;
; A control word for channel 0 that is not a latch command says how
; the count will be written - its low byte, its high byte, or both in
; that order - and starts that order again.  The divisor is changed
; when the last byte of the count is in, which is when the timer
; itself changes it.  Every other control word is for another channel
; or reads something back, and changes nothing here.
;=====================================================================
vt_out:
        out     dx,al
        push    eax
        cmp     dx,PIT_CTRL
        je      vto_ctrl
        mov     ah,byte ptr [vt_access]
        cmp     ah,1
        je      vto_low
        cmp     ah,2
        je      vto_high
        cmp     ah,3
        jne     vto_out
        xor     byte ptr [vt_flip],1
        jz      vto_both                ; the second of the two
        mov     byte ptr [vt_lsb],al
        jmp     short vto_out
vto_both:
        mov     ah,al
        mov     al,byte ptr [vt_lsb]
        jmp     short vto_set
vto_low:
        xor     ah,ah
        jmp     short vto_set
vto_high:
        mov     ah,al
        xor     al,al
vto_set:
        movzx   eax,ax
        or      eax,eax
        jnz     vto_div
        mov     eax,PIT_FULL            ; a count of 0 is 65536
vto_div:
        mov     dword ptr [vt_div],eax
        jmp     short vto_out
vto_ctrl:
        test    al,0C0h                 ; channel 0, and not the read-back
        jnz     vto_out
        test    al,30h                  ; not a latch command
        jz      vto_out
        shr     al,4
        and     al,3
        mov     byte ptr [vt_access],al
        mov     byte ptr [vt_flip],0
vto_out:
        pop     eax
        ret

;=====================================================================
; State
;=====================================================================
vt_div          dd      PIT_FULL                ; channel 0's divisor
vt_acc          dd      0                       ; counts of it towards a tick
vt_entry        dd      0                       ; seg:off of the stub, 0 = none
vt_flat         dd      0                       ; ...and where it is
vt_boot1c       dd      0                       ; INT 1Ch as the BIOS left it
vt_access       db      3                       ; how the count is written:
                                                ; 1 low, 2 high, 3 low then high
vt_flip         db      0                       ; 1 = the low byte is in
vt_lsb          db      0
vt_whole        db      0                       ; this interrupt was a tick

;=====================================================================
; THE TICK HOOKS - a 32-bit driver's share of the clock.
;
; A driver loaded by DEVICE= (INC\NDRV.INC) has no thread and no box:
; it runs when its card interrupts and when a program calls it, and
; nothing else would ever run it.  A network stack has timers all the
; same - a retransmission is a thing that happens because time passed
; - so the timer interrupt offers a table of handlers, one call each
; on every WHOLE tick of the clock (irq_timer, EXCEPT.INC): 18.2 a
; second however a box has reprogrammed the counter, which is the
; rate the floppy motor count and the BIOS's own clock run at.
;
; Each is called with interrupts off, DS and ES the kernel's, and
; every register pushed round it, so it may use what it likes and
; must not wait for anything.  The timer's line is the kernel's and
; irq_hook refuses it; this is the road onto it.
;=====================================================================
TK_MAX          EQU     8

;---------------------------------------------------------------------
; tk_hook - IOS_TICKHOOK.  EDI = a handler.  CF if the table is full.
;           Everything preserved.
;---------------------------------------------------------------------
tk_hook:
        pushfd
        cli
        push    ebx
        push    ecx
        mov     ebx,OFFSET tk_hooks
        mov     ecx,TK_MAX
tkh_slot:
        cmp     dword ptr [ebx],0
        je      tkh_free
        add     ebx,4
        loop    tkh_slot
        pop     ecx
        pop     ebx
        popfd
        stc
        ret
tkh_free:
        mov     dword ptr [ebx],edi
        pop     ecx
        pop     ebx
        popfd
        clc
        ret

;---------------------------------------------------------------------
; tk_unhook - IOS_TICKUNHOOK.  EDI = the handler.  CF if it was not
;             on the table.  Everything preserved.
;---------------------------------------------------------------------
tk_unhook:
        pushfd
        cli
        push    ebx
        push    ecx
        mov     ebx,OFFSET tk_hooks
        mov     ecx,TK_MAX
tku_slot:
        cmp     dword ptr [ebx],edi
        je      tku_got
        add     ebx,4
        loop    tku_slot
        pop     ecx
        pop     ebx
        popfd
        stc
        ret
tku_got:
        mov     dword ptr [ebx],0
        pop     ecx
        pop     ebx
        popfd
        clc
        ret

;---------------------------------------------------------------------
; tk_run - from irq_timer, on a whole tick, interrupts off.  Every
;          handler on the table, each with the registers kept for it.
;---------------------------------------------------------------------
tk_run:
        push    ebx
        push    ecx
        mov     ebx,OFFSET tk_hooks
        mov     ecx,TK_MAX
tkr_next:
        cmp     dword ptr [ebx],0
        je      tkr_skip
        pushad
        call    dword ptr [ebx]
        popad
tkr_skip:
        add     ebx,4
        loop    tkr_next
        pop     ecx
        pop     ebx
        ret

tk_hooks        dd      TK_MAX dup(0)

;=====================================================================
; THE CLOCK THAT DOES NOT GO BACK - IOS_CLOCK, for the drivers and
; programs that time things by difference.
;
; 40:6C goes back to nothing at midnight (irq_timer), and anything a
; program or TIME writes there, so a wait timed by it that was running
; at midnight ended at once, and a deadline set just before midnight
; came due the next day.  TCPIP.SYS, NETBEUI.SYS and SMBFS.SYS each
; kept a copy of the cure (2026-11-02, 2026-12-06): this is that cure,
; kept once, for everybody.
;
; THE COUNT IS THE TIMER'S OWN: one for every whole tick irq_timer
; counts, whatever 40:6C is made to say.  A program that sets 40:6C -
; INT 1Ah/01h, or a write - forward, back, or back across midnight, moves
; nothing here; TIME and DATE (CKF_SETBIOS) neither.  (Until 2026-12-07
; it followed 40:6C, and a program setting the count back from 00:30 to
; 23:30 moved it on by 23 hours.)
;
; WHEN THE ROM COUNTS INSTEAD, the count follows 40:6C for that while:
; during a BIOS call (rq_down / rq_up, RMCALL.INC: ck_rmdown, ck_rmup),
; when the ROM's handler is the one counting and only the ROM runs, and
; while the machine is parked (vt_park: ck_park), when the BIOS or
; Windows counts and a driver the WfW bridge calls still asks.  Then a
; step forward is time, a step back by less than an hour's worth is
; midnight and counts as the time it was, and a step back by more is a
; clock being set and counts as nothing.
;
; WHILE PARKED, THE CLOCK CHIP JUDGES WHAT 40:6C CANNOT SAY (ck_judge).
; It is read at the park; a step forward of more than an hour, or back
; by more than a midnight explains, is then whatever the chip says has
; passed since the park, less what is counted since.  So a program
; setting 40:6C back across midnight while parked - which reads as a
; step forward of nearly a day - moves the count by the time that
; really passed, and a park that spans midnight and lasts more than an
; hour with no driver asking still counts (2026-12-07; until then the
; first was a day forward and the second no time).  A step forward of a
; second to an hour goes no further than the chip (ck_cap), and the
; whole days the chip saw go by are added at the end of the park
; (ck_days) - 2026-12-08: until then 40:6C set forward was counted, and
; a park of days with nobody asking was less than a day.  Without a chip
; reading - no chip, or it was set back meanwhile - the rule above.
;
; THE FINE TIME is that count with the timer's own counter beside it:
; how far into the tick, in counts of its 1,193,182 Hz input, read
; with interrupts off so that the two belong together.  A period that
; has ended with its interrupt still waiting (interrupts were off) is
; counted, and the answer never goes back - a tick lost while
; interrupts were off for too long holds it still until it catches
; up, rather than letting it step back.
;=====================================================================

;---------------------------------------------------------------------
; ck_svc - IOS_CLOCK.  AL = a CKF_* function (PMDOS.INC).  CF if there
;          is no such function.
;---------------------------------------------------------------------
ck_svc:
        cmp     al,CKF_COUNT
        je      ckc_count
        cmp     al,CKF_FINE
        je      ckq_fine
        cmp     al,CKF_SETBIOS
        je      cks_set
        cmp     al,CKF_PARKSET
        je      cks_pset
        stc
        ret

; CKF_PARKSET - EDX = where the parked DOS says the clock was set (a
; byte, CK_CLKSET), or 0.  Read at the end of the next park (ck_days).
; Everything preserved.
cks_pset:
        mov     dword ptr [ck_setp],edx
        clc
        ret

; CKF_COUNT -> EAX = the count.  Everything else preserved.
ckc_count:
        pushfd
        cli
        call    ck_step
        popfd
        clc
        ret

; CKF_SETBIOS - EDX = ticks since midnight: into 40:6C, and the midnight
; flag at 40:70 cleared, as INT 1Ah/01h does.  The count does not move.
; CF, and nothing written, for a count that is not a time of day.
; Everything preserved.
cks_set:
        cmp     edx,TICKS_PER_DAY
        jae     cks_bad
        pushfd
        cli
        push    eax
        call    ck_step
        mov     dword ptr ds:[BDA_TICKS],edx
        mov     byte ptr ds:[BDA_TICKROLL],0
        mov     dword ptr [ck_bios],edx
        pop     eax
        popfd
        clc
        ret
cks_bad:
        stc
        ret

; CKF_FINE -> EAX = the count, ECX = counts of the timer's input into
; that tick (0-65535), EDX = 40:6C at the same moment.  EAX * 65536 +
; ECX never goes back.  EAX can be one ahead of CKF_COUNT while the
; tick's interrupt waits.  EBX, ESI, EDI and EBP preserved.
ckq_fine:
        pushfd
        cli
        push    ebx
        push    esi
        push    edi
        call    ck_step
        mov     esi,eax                 ; ESI = the count
        mov     edi,dword ptr ds:[BDA_TICKS]    ; EDI = 40:6C, the same moment
        mov     al,0C2h                 ; read-back: status and count of
        out     PIT_CTRL,al             ; channel 0
        in      al,PIT_CH0
        mov     bl,al                   ; BL = the status
        in      al,PIT_CH0
        mov     cl,al
        in      al,PIT_CH0
        mov     ch,al
        mov     al,0Ah                  ; OCW3: the request register, which
        out     PIC1_CMD,al             ; is where everything here leaves it
        in      al,PIC1_CMD
        mov     bh,al                   ; BH bit 0: a tick's interrupt waits
        movzx   ecx,cx
        mov     edx,dword ptr [vt_div]  ; the period, in counts
        or      ecx,ecx
        jz      ckq_full                ; 0 is the whole period
        cmp     ecx,edx
        jbe     ckq_cnt
ckq_full:
        mov     ecx,edx                 ; (or a new divisor not loaded yet)
ckq_cnt:
        mov     eax,edx
        sub     eax,ecx                 ; gone in this period, counted down
        test    bl,02h                  ; by one (mode 2)...
        jz      ckq_into
        test    bl,04h
        jz      ckq_into
        shr     eax,1                   ; ...or by two, twice (mode 3, the
        test    bl,80h                  ; square wave): the output is low in
        jnz     ckq_into                ; the second half
        mov     ecx,edx
        shr     ecx,1
        add     eax,ecx
ckq_into:
        add     eax,dword ptr [vt_acc]  ; and the periods before it this tick
        test    bh,1
        jz      ckq_nowait
        add     eax,edx                 ; a period ended, its interrupt waits
ckq_nowait:
        mov     ecx,eax
        shr     eax,16
        add     esi,eax                 ; whole ticks in that
        and     ecx,0FFFFh
        ; NEVER BACK: against the last answer, the ticks by difference so
        ; that the count going round 2^32 is not a step back
        mov     eax,esi
        sub     eax,dword ptr [ck_ft]
        jg      ckq_new
        jl      ckq_old
        cmp     ecx,dword ptr [ck_fc]
        jae     ckq_new
ckq_old:
        mov     esi,dword ptr [ck_ft]
        mov     ecx,dword ptr [ck_fc]
ckq_new:
        mov     dword ptr [ck_ft],esi
        mov     dword ptr [ck_fc],ecx
        mov     eax,esi
        mov     edx,edi
        pop     edi
        pop     esi
        pop     ebx
        popfd
        clc
        ret

;---------------------------------------------------------------------
; ck_step - the count -> EAX.  Interrupts off.  Everything else kept.
;           While the machine is parked it is brought up to 40:6C
;           first; otherwise irq_timer keeps it.
;---------------------------------------------------------------------
ck_step:
        cmp     byte ptr [ck_parked],0
        je      cst_have
        call    ck_follow
cst_have:
        mov     eax,dword ptr [ck_mono]
        ret

;---------------------------------------------------------------------
; ck_tick - irq_timer, a whole tick, 40:6C just moved: one more.
;           Interrupts off.  Everything preserved.
;---------------------------------------------------------------------
ck_tick:
        push    eax
        inc     dword ptr [ck_mono]
        mov     eax,dword ptr ds:[BDA_TICKS]
        mov     dword ptr [ck_bios],eax
        pop     eax
        ret

;---------------------------------------------------------------------
; ck_follow - what 40:6C moved since ck_bios, onto the count: forward is
;             time, back by up to an hour's worth is midnight, back by
;             more is a clock set (nothing); while parked, more than an
;             hour either way is ck_judge's.  Interrupts off.
;             Everything preserved.
; ck_rmdown / ck_rmup - either side of a BIOS call (rq_down, rq_up):
;             where 40:6C stood, and what the ROM's handler counted.
; ck_park   - AL = 0: from here 40:6C is followed, and the clock chip is
;             read; AL = 1: brought up to it once more, and the timer
;             counts again (vt_park).
;---------------------------------------------------------------------
ck_follow:
        push    eax
        push    edx
        mov     eax,dword ptr ds:[BDA_TICKS]
        mov     edx,eax
        sub     eax,dword ptr [ck_bios]
        jae     cfw_fwd                 ; on, or the same
        add     eax,TICKS_PER_DAY       ; back: midnight came in between...
        cmp     eax,CKF_HOUR
        jbe     cfw_on
        xor     eax,eax                 ; ...or the clock was set back
        jmp     short cfw_long
cfw_fwd:
        cmp     eax,CKF_HOUR
        jbe     cfw_short
cfw_long:
        cmp     byte ptr [ck_parked],0
        je      cfw_on
        call    ck_judge
        jmp     short cfw_on
cfw_short:
        ; A STEP FORWARD OF A SECOND TO AN HOUR, WHILE PARKED, is held to
        ; what the clock chip says (ck_cap): 40:6C set forward - INT
        ; 1Ah/01h - is not time, and until 2026-12-08 it was counted.  A
        ; step of under a second, the drivers' every look, reads no chip.
        cmp     byte ptr [ck_parked],0
        je      cfw_on
        cmp     eax,CK_CAPMIN
        jbe     cfw_on
        call    ck_cap
cfw_on:
        mov     dword ptr [ck_bios],edx
        add     dword ptr [ck_mono],eax
        pop     edx
        pop     eax
        ret

;---------------------------------------------------------------------
; ck_cap - parked, 40:6C one to CKF_HOUR ticks on: EAX = that step ->
;          EAX = no more than leaves the count CK_SLACK ahead of what
;          the clock chip says has passed since the park.  A chip now
;          behind the count by more than that was set back (TIME in a
;          DOS box): it is not believed again until the next park, and
;          the step stands.  No chip reading: the step stands.
;          Interrupts off.  Everything else preserved.
;---------------------------------------------------------------------
CK_CAPMIN       EQU     18              ; ticks: a second
CK_SLACK        EQU     37              ; ticks: two seconds, the chip's
                                        ; whole seconds and the two
                                        ; crystals' difference

ck_cap:
        cmp     byte ptr [ck_rtcok],0
        je      ccp_ret
        push    ecx
        push    edx
        mov     ecx,eax                 ; the step
        call    ck_chiptk               ; -> EAX = the chip's ticks since
        jc      ccp_keep                ; the park, EDX = counted since
        add     eax,CK_SLACK
        sub     eax,edx                 ; how far the count may go on
        jb      ccp_setback
        cmp     eax,ecx
        jbe     ccp_out                 ; less than 40:6C says: the chip's
ccp_keep:
        mov     eax,ecx
ccp_out:
        pop     edx
        pop     ecx
ccp_ret:
        ret
ccp_setback:
        mov     byte ptr [ck_rtcok],0
        jmp     short ccp_keep

;---------------------------------------------------------------------
; ck_chiptk - parked, the chip read at the park: EAX = the ticks the
;             clock chip says have passed since the park, EDX = the ticks
;             counted since; CF if the chip cannot be read now, or says
;             it went back or forward by years.  Interrupts off.  ECX
;             preserved.
;---------------------------------------------------------------------
ck_chiptk:
        call    rtc_secs
        jc      cct_out
        sub     eax,dword ptr [ck_rtc0]
        jb      cct_out
        cmp     eax,CK_RTCMAX
        ja      cct_bad
        push    ecx
        mov     edx,TICKS_PER_DAY       ; seconds to ticks
        mul     edx
        mov     ecx,86400
        div     ecx
        pop     ecx
        mov     edx,dword ptr [ck_mono]
        sub     edx,dword ptr [ck_pmono]
        clc
cct_out:
        ret
cct_bad:
        stc
        ret

;---------------------------------------------------------------------
; ck_days - the park is over (ck_park AL = 1): days the count did not
;           see.  A park longer than a day with nobody asking in it
;           counted only what 40:6C moved, less than a day, though days
;           went by (until 2026-12-08).  When the chip says at least an
;           hour more than is counted, and the two agree on the time of
;           day - the difference is whole days, give or take CK_TODSLOP -
;           the whole days are added.  A difference that is not whole
;           days is a clock that was set, and is left.  Interrupts off.
;           Everything preserved.
;
; WHAT IT CANNOT TELL APART: DATE set forward in a DOS box while
; parked moves the chip by whole days and 40:6C not at all, the same as
; days going by, and is counted as them - the count jumps on, deadlines
; come early and are renewed.  Counting nothing for real days (before)
; left them late, which is the worse of the two.
;---------------------------------------------------------------------
CK_TODSLOP      EQU     2184            ; ticks: two minutes

ck_days:
        cmp     byte ptr [ck_rtcok],0
        je      ckd_ret
        pushad
        ; DATE OR TIME SET IN A DOS BOX while parked (RMDOS's RMHF_CLKSET,
        ; CKF_PARKSET): the chip's days are a clock set, not time
        mov     eax,dword ptr [ck_setp]
        or      eax,eax
        jz      ckd_chip
        test    byte ptr [eax],CK_CLKSET
        jnz     ckd_out
ckd_chip:
        call    ck_chiptk
        jc      ckd_out
        sub     eax,edx                 ; the chip's, less what is counted
        jbe     ckd_out
        cmp     eax,CKF_HOUR
        jb      ckd_out
        xor     edx,edx
        mov     ecx,TICKS_PER_DAY
        div     ecx                     ; EAX = days, EDX = the rest
        cmp     edx,CK_TODSLOP
        jbe     ckd_whole
        cmp     edx,TICKS_PER_DAY - CK_TODSLOP
        jb      ckd_out                 ; not whole days: a clock set
        inc     eax                     ; all but a day: one more
ckd_whole:
        or      eax,eax
        jz      ckd_out
        mul     ecx
        add     dword ptr [ck_mono],eax
ckd_out:
        popad
ckd_ret:
        ret

;---------------------------------------------------------------------
; ck_judge - parked, and 40:6C moved more than an hour forward, or back
;            by more than a midnight explains.  EAX = the step the rule
;            gives -> EAX = what the clock chip says has passed since
;            the park, less what is counted since, never below 0; or
;            the step as it was if the chip was not read at the park,
;            cannot be read now, was set back, or says years.
;            Interrupts off.  Everything else preserved.
;---------------------------------------------------------------------
CK_RTCMAX       EQU     100000000       ; seconds: three years and more

ck_judge:
        cmp     byte ptr [ck_rtcok],0
        je      ckj_ret
        push    ecx
        push    edx
        mov     ecx,eax                 ; the step, should the chip not say
        call    ck_chiptk               ; EAX = the chip's ticks since the
        jc      ckj_keep                ; park, EDX = counted since
        sub     eax,edx
        jae     ckj_out
        xor     eax,eax
        jmp     short ckj_out
ckj_keep:
        mov     eax,ecx
ckj_out:
        pop     edx
        pop     ecx
ckj_ret:
        ret

;---------------------------------------------------------------------
; rtc_secs - the clock chip's date and time -> EAX = seconds since
;            2000-01-01; CF if it cannot be read (no chip, or numbers
;            that are no date).  Everything else preserved.
;
; Read once its update bit is clear, which leaves 244 microseconds
; before the next update begins - time for the six registers - and with
; interrupts off, so that nothing else's index goes to port 70h between
; one of ours and its read.  Register B says BCD or binary, and 12 or 24
; hours.  The year is 2000-2099.
;---------------------------------------------------------------------
RTC_WAIT        EQU     4000            ; looks at the update bit, at most

rtc_secs:
        pushfd
        cli
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        mov     ecx,RTC_WAIT
rts_uip:
        mov     al,0Ah
        call    rtc_in
        test    al,80h
        jz      rts_read
        dec     ecx
        jnz     rts_uip
        jmp     rts_bad
rts_read:
        mov     al,0Bh
        call    rtc_in
        mov     bh,al                   ; BH = register B
        mov     al,00h
        call    rtc_in
        call    rtc_cvt
        jc      rts_bad
        cmp     eax,59
        ja      rts_bad
        mov     esi,eax                 ; ESI = seconds into the day
        mov     al,02h
        call    rtc_in
        call    rtc_cvt
        jc      rts_bad
        cmp     eax,59
        ja      rts_bad
        imul    eax,eax,60
        add     esi,eax
        mov     al,04h
        call    rtc_in
        mov     bl,al                   ; BL bit 7: PM, in 12-hour form
        and     al,7Fh
        call    rtc_cvt
        jc      rts_bad
        test    bh,02h
        jnz     rts_h24
        dec     eax                     ; 12-hour: 1-12...
        cmp     eax,11
        ja      rts_bad
        inc     eax
        cmp     eax,12
        jne     rts_h12
        xor     eax,eax                 ; ...where 12 is 0
rts_h12:
        test    bl,80h
        jz      rts_h24
        add     eax,12
rts_h24:
        cmp     eax,23
        ja      rts_bad
        imul    eax,eax,3600
        add     esi,eax
        mov     al,07h                  ; the day of the month
        call    rtc_in
        call    rtc_cvt
        jc      rts_bad
        dec     eax
        cmp     eax,30
        ja      rts_bad
        mov     edi,eax                 ; EDI = days into the month
        mov     al,08h
        call    rtc_in
        call    rtc_cvt
        jc      rts_bad
        dec     eax
        cmp     eax,11
        ja      rts_bad
        mov     ecx,eax                 ; ECX = the month, 0-11
        mov     al,09h
        call    rtc_in
        call    rtc_cvt
        jc      rts_bad
        cmp     eax,99
        ja      rts_bad
        movzx   edx,word ptr [rtc_mdays+ecx*2]
        add     edi,edx                 ; the months before
        cmp     ecx,2
        jb      rts_early
        test    al,3
        jnz     rts_early
        inc     edi                     ; past February in a leap year
rts_early:
        mov     edx,eax
        imul    eax,eax,365
        add     edi,eax                 ; the years before
        add     edx,3
        shr     edx,2
        add     edi,edx                 ; and their leap days
        imul    eax,edi,86400
        add     eax,esi
        clc
        jmp     short rts_out
rts_bad:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        popfd
        stc
        ret
rts_out:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        popfd
        clc
        ret

;--- rtc_in - AL = a clock chip register -> AL = what it holds
rtc_in:
        out     70h,al
        in      al,71h
        ret

;--- rtc_cvt - AL as the chip holds it, BH = register B -> EAX, binary;
;--- CF for BCD that is not
rtc_cvt:
        test    bh,04h
        jnz     rtv_bin
        mov     ah,al
        and     al,0Fh
        cmp     al,9
        ja      rtv_bad
        shr     ah,4
        cmp     ah,9
        ja      rtv_bad
        aad                             ; AL = AH * 10 + AL
rtv_bin:
        movzx   eax,al
        clc
        ret
rtv_bad:
        stc
        ret

rtc_mdays       dw      0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334

ck_rmdown:
        push    eax
        mov     eax,dword ptr ds:[BDA_TICKS]
        mov     dword ptr [ck_bios],eax
        pop     eax
        ret

ck_rmup:
        jmp     ck_follow

ck_park:
        pushfd
        cli
        or      al,al
        jnz     ckp_back
        push    eax
        mov     eax,dword ptr ds:[BDA_TICKS]
        mov     dword ptr [ck_bios],eax
        mov     eax,dword ptr [ck_mono]
        mov     dword ptr [ck_pmono],eax
        call    rtc_secs                ; where ck_judge measures from
        mov     dword ptr [ck_rtc0],eax
        setnc   byte ptr [ck_rtcok]
        pop     eax
        mov     byte ptr [ck_parked],1
        popfd
        ret
ckp_back:
        call    ck_follow
        call    ck_days                 ; and the days nobody saw go by
        mov     dword ptr [ck_setp],0   ; the park's own: told again next time
        mov     byte ptr [ck_parked],0
        popfd
        ret

ck_mono         dd      0               ; the count (pm_entry starts it at
                                        ; 40:6C)
ck_bios         dd      0               ; 40:6C as the count last saw it
ck_ft           dd      0               ; CKF_FINE's last answer: the count
ck_fc           dd      0               ; ...and the counts into it
ck_parked       db      0               ; 1: the BIOS or Windows counts
ck_rtcok        db      0               ; 1: the chip was read at the park,
ck_rtc0         dd      0               ; ...saying this (rtc_secs)
ck_pmono        dd      0               ; the count at the park
ck_setp         dd      0               ; CKF_PARKSET's byte, or 0

;=====================================================================
; IO_WINDOW - a driver waiting on its hardware lets the clock in.
;
; A DOS call is served with interrupts off, from the gate to the IRET,
; and a disk transfer inside one spends nearly all its time waiting for
; the drive.  A wait longer than a tick lost the ticks that fell in it:
; 40:6C and every driver's timeouts ran slow - a quarter slow for a
; download written to the disk in QEMU, a third on an emulated 486 with
; an old IDE drive, two thirds for a COPY (2026-12-07, SVC.TXT).  So
; each look at the hardware in such a wait (ATA, AHCI, the SCSI
; adapters) opens a window of one instruction for whatever interrupt is
; waiting, and the flags go back as they were: a caller that had
; interrupts off has them off again before the next look.  None of
; those devices interrupts while it is waited on, and nothing an
; interrupt runs reaches a disk driver.  Not until the machine is up
; (pm_entry), and not while it is parked (vt_park): a probe at boot
; comes before the handlers are ready, and Windows' interrupts are not
; this kernel's to take.  The diskette goes through the BIOS, whose
; handler counts the ticks of its calls (ck_rmup).
;
; "shut" is a label of the caller's, unique to each use.
;=====================================================================
IO_WINDOW MACRO shut
        cmp     byte ptr [io_iwin],0
        je      shut
        pushfd
        sti
        nop                             ; the one instruction it is taken in
        popfd
shut:
        ENDM

io_iwin         db      0               ; 1: the waits open the window
