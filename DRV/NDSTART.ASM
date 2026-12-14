;=====================================================================
; NDSTART.ASM - the start of a 32-bit DEVICE= driver written in C
;
; What TOOLS\NDTEST.ASM is by hand, for a driver whose body is C: the
; D32 driver header (INC\NDRV.INC) first, which is why this module is
; first on the link line; the four entries the kernel calls, each
; turned from its register contract into a C call; the kernel's
; services turned the other way, from a C call into the register
; contract; and the interrupt and clock handlers, which the kernel
; calls into here and which call the C driver's.  The driver's table
; is the C side's (nd_table, INC\NDRV.H), because the name in it is
; the driver's own and a table made here would have to be told it.
;
; THE C SIDE provides, cdecl (NDRV.H says the same):
;   int  nd_init( const char *line )     0 installed, else refused
;   void nd_park( int back )             0 going down, 1 come back
;   void nd_halt( void )
;   int  nd_call( u32 fn, void *buf, u32 len, u32 *answer )
;                                        0 and *answer is EAX, else ERR_*
;   int  nd_irq( u32 line )              1: the device was asking
;   void nd_tick( void )
; and gets nds_alloc, nds_free, nds_print, nds_ticks, nds_clock,
; nds_bus, nds_irqhook, nds_irqunhook, nds_tickhook, nds_tickunhook,
; the kernel's row in nds_row, in nds_caller whose call nd_call is
; answering, and nds_needs, which refuses a kernel too old for the
; driver in one line.
;
; ES IS MADE DS at every entry, because C compiled flat assumes it
; and the kernel promises it only at INIT.  The C side preserves
; EBX, ESI, EDI and EBP as cdecl does, which is what the kernel
; needs of an entry (NDRV.INC: every register but the stack is the
; entry's to use, and the kernel keeps its own - except that the
; CALL path reads its frame through EBP after the entry returns).
;
; Compiled C: wcc386 -mf -3r -s -zl, as every PM-DOS native is; the
; register convention is the C side's own business, since everything
; that crosses this file is cdecl.  Linked twice, at 0 and at
; 10000000h, and put together by D32DRV with DRVSTUB.BIN in front -
; see BUILD.CMD under NE2000.SYS.  The header's BSS field is 0 here:
; the link orders class D32END after BSS, so that wlink writes the BSS
; out as zeros to reach the mark, and D32DRV cuts the mark and the zeros
; off the file again and writes their count into the field, which the
; kernel's loader clears behind the image before INIT (DOS\NDLOAD.INC).
;=====================================================================
        .386p
        .model  flat

        include pmdos.inc
        include ndrv.inc

        extrn   _nd_table:byte
        extrn   _nd_init:near
        extrn   _nd_park:near
        extrn   _nd_halt:near
        extrn   _nd_call:near
        extrn   _nd_irq:near
        extrn   _nd_tick:near

        .code

        D32_DRVHEAD <OFFSET _nd_table>, 0

        public  _ndv_init, _ndv_park, _ndv_halt, _ndv_call
        public  _nds_alloc, _nds_free, _nds_print, _nds_ticks, _nds_bus
        public  _nds_irqhook, _nds_irqunhook, _nds_tickhook, _nds_tickunhook
        public  _nds_niccount, _nds_niccall, _nds_sockcall, _nds_flagcall
        public  _nds_clock, _nds_needs

;=====================================================================
; THE ENTRIES - the kernel's register contracts, into C
;=====================================================================

;--- INIT: ESI -> the services, EDI -> the row, EDX -> the line -> CF
_ndv_init:
        mov     [nds_services],esi
        mov     [_nds_row],edi
        push    ds
        pop     es
        cld
        push    edx
        call    _nd_init
        add     esp,4
        or      eax,eax
        jnz     ndv_refused
        clc
        ret
ndv_refused:
        stc
        ret

;--- PARK: AL = 0 going down, 1 come back
_ndv_park:
        push    ds
        pop     es
        cld
        movzx   eax,al
        push    eax
        call    _nd_park
        add     esp,4
        ret

;--- HALT
_ndv_halt:
        push    ds
        pop     es
        cld
        call    _nd_halt
        ret

;--- CALL: EBX = the function, EDI -> the buffer, ECX = its length,
;--- ESI -> the row, EDX = whose call it is -> EAX, or CF and AX = ERR_*.
;--- EDX goes into nds_caller for the length of the call; from a kernel
;--- before NDS_VERSION 8 it means nothing, and nds_caller is 0.
;---
;--- A CALL CAN COME IN ON TOP OF ANOTHER: a program's call runs with
;--- interrupts on, and the clock's tick is where another driver makes
;--- its own (TCPIP's and NETBEUI's ticks ask a card driver for its
;--- frames through NDS_NICCALL).  So the answer is kept on this call's
;--- stack, as nds_caller is.  It was one cell for every call, and the
;--- call on top left its own answer there for the one beneath: NICTEST's
;--- NIC_INFO came back with a length of 0 (once in 400 runs with
;--- TCPIP.SYS loaded), and a frame just taken off the queue could come
;--- back as "none" (2026-12-08).
_ndv_call:
        push    ds
        pop     es
        cld
        mov     eax,[nds_services]
        cmp     word ptr [eax+NDS_VER],8
        jae     ndc_who
        xor     edx,edx
ndc_who:
        push    dword ptr [_nds_caller] ; the outer call's, if one is open
        mov     [_nds_caller],edx
        push    0                       ; this call's answer
        mov     eax,esp
        push    eax                     ; -> it
        push    ecx
        push    edi
        push    ebx
        call    _nd_call
        add     esp,16
        pop     edx                     ; what nd_call answered
        pop     dword ptr [_nds_caller]
        or      eax,eax
        jnz     ndv_error
        mov     eax,edx
        clc
        ret
ndv_error:
        stc
        ret

;--- the interrupt handler the kernel calls: EBX = the line, interrupts
;--- off -> CF clear if it was the device's
ndv_irq:
        push    ds
        pop     es
        cld
        push    ebx
        call    _nd_irq
        add     esp,4
        or      eax,eax
        jz      ndv_notmine
        clc
        ret
ndv_notmine:
        stc
        ret

;--- the clock, every whole tick, interrupts off
ndv_tick:
        push    ds
        pop     es
        cld
        call    _nd_tick
        ret

;=====================================================================
; THE SERVICES - C calls, into the kernel's register contracts.  Each
; service preserves what it does not return (NDRV.INC); what cdecl
; lets a callee change is EAX, ECX and EDX, so EBX, ESI and EDI are
; kept here when a contract uses them.
;=====================================================================

;--- void *nds_alloc( u32 bytes ) - 0 if none
_nds_alloc:
        push    ebx
        mov     ebx,[esp+8]
        mov     edx,[nds_services]
        call    dword ptr [edx+NDS_ALLOC]
        jnc     nda_got
        xor     eax,eax
nda_got:
        pop     ebx
        ret

;--- void nds_free( void *block )
_nds_free:
        mov     edx,[esp+4]
        mov     ecx,[nds_services]
        call    dword ptr [ecx+NDS_FREE]
        ret

;--- void nds_print( const char *text )
_nds_print:
        push    esi
        mov     esi,[esp+8]
        mov     edx,[nds_services]
        call    dword ptr [edx+NDS_PRINT]
        pop     esi
        ret

;--- u32 nds_ticks( void ) - since NDS_VERSION 8 a count that goes on
;--- past midnight; before it, 40:6C
_nds_ticks:
        mov     edx,[nds_services]
        call    dword ptr [edx+NDS_TICKS]
        ret

;--- u32 nds_clock( u32 *into, u32 *bios ) - the tick count, and into
;--- *into how far into the tick in counts of the timer's 1,193,182 Hz
;--- input, into *bios 40:6C, all three read together; either pointer
;--- may be 0.  From a kernel before NDS_VERSION 8: nds_ticks() and 0
;--- into the tick
_nds_clock:
        mov     edx,[nds_services]
        cmp     word ptr [edx+NDS_VER],8
        jb      nck_old
        call    dword ptr [edx+NDS_CLOCK]       ; -> EAX, ECX, EDX
        jmp     short nck_put
nck_old:
        call    dword ptr [edx+NDS_TICKS]
        mov     edx,eax
        xor     ecx,ecx
nck_put:
        push    eax
        mov     eax,[esp+8]                     ; into
        or      eax,eax
        jz      nck_nointo
        mov     [eax],ecx
nck_nointo:
        mov     eax,[esp+12]                    ; bios
        or      eax,eax
        jz      nck_nobios
        mov     [eax],edx
nck_nobios:
        pop     eax
        ret

;--- int nds_needs( u32 version ) - 1 if the kernel's services are at
;--- least that NDS_VERSION.  If not: 0, and the console is told
;--- "<name>.SYS needs a newer PM-DOS kernel", the name the table's.
;--- For a driver that cannot do without what a version brought: the
;--- first thing its nd_init asks, and it refuses on a 0 - before it
;--- takes a block or hooks anything, because a kernel that old gives
;--- back a refused driver's image and nothing else.  INIT time only
;--- (NDS_PRINT).  NO DRIVER HERE CALLS IT since 2026-12-13: TCPIP,
;--- NETBEUI and SMBFS ask PM-DOS's own version instead (nds_pmneeds,
;--- NDPMVER.ASM), and say "<name>: Incorrect PM-DOS version.".
_nds_needs:
        mov     edx,[nds_services]
        movzx   eax,word ptr [edx+NDS_VER]
        cmp     eax,[esp+4]
        jb      ndn_old
        mov     eax,1
        ret
ndn_old:
        push    esi
        xor     ecx,ecx                 ; the name: eight bytes, blank
ndn_name:                               ; padded, said to its first blank
        mov     al,[_nd_table+NDT_NAME+ecx]
        cmp     al,' '
        jbe     ndn_named
        mov     [ndn_who+ecx],al
        inc     ecx
        cmp     ecx,8
        jb      ndn_name
ndn_named:
        mov     byte ptr [ndn_who+ecx],0        ; the ninth byte at most
        mov     esi,OFFSET ndn_who
        call    dword ptr [edx+NDS_PRINT]
        mov     edx,[nds_services]
        mov     esi,OFFSET ndn_tail
        call    dword ptr [edx+NDS_PRINT]
        pop     esi
        xor     eax,eax
        ret

;--- int nds_bus( REGS *regs ) - the registers in, the registers and
;--- the flags out; 1 if CF came back clear
_nds_bus:
        push    ebp
        push    ebx
        push    esi
        push    edi
        mov     ebp,[esp+20]            ; REGS *
        mov     ebx,[ebp+4]
        mov     ecx,[ebp+8]
        mov     edx,[ebp+12]
        mov     esi,[ebp+16]
        mov     edi,[ebp+20]
        mov     eax,[ebp]
        push    ebp
        mov     ebp,[nds_services]
        call    dword ptr [ebp+NDS_BUS]
        pop     ebp
        mov     [ebp],eax
        mov     [ebp+4],ebx
        mov     [ebp+8],ecx
        mov     [ebp+12],edx
        mov     [ebp+16],esi
        mov     [ebp+20],edi
        pushfd
        pop     eax
        mov     [ebp+24],eax
        and     eax,1
        xor     eax,1
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret

;--- int nds_irqhook( u32 line ) - nd_irq on that line; 1 if hooked
_nds_irqhook:
        push    edi
        mov     eax,[esp+8]
        mov     edi,OFFSET ndv_irq
        mov     edx,[nds_services]
        call    dword ptr [edx+NDS_IRQHOOK]
        setnc   al
        movzx   eax,al
        pop     edi
        ret

;--- int nds_irqunhook( u32 line )
_nds_irqunhook:
        push    edi
        mov     eax,[esp+8]
        mov     edi,OFFSET ndv_irq
        mov     edx,[nds_services]
        call    dword ptr [edx+NDS_IRQUNHOOK]
        setnc   al
        movzx   eax,al
        pop     edi
        ret

;--- int nds_tickhook( void ) - nd_tick every tick; 1 if hooked
_nds_tickhook:
        push    edi
        mov     edi,OFFSET ndv_tick
        mov     edx,[nds_services]
        call    dword ptr [edx+NDS_TICKHOOK]
        setnc   al
        movzx   eax,al
        pop     edi
        ret

;--- int nds_tickunhook( void )
_nds_tickunhook:
        push    edi
        mov     edi,OFFSET ndv_tick
        mov     edx,[nds_services]
        call    dword ptr [edx+NDS_TICKUNHOOK]
        setnc   al
        movzx   eax,al
        pop     edi
        ret

;--- u32 nds_niccount( void ) - how many loaded drivers are NICs
_nds_niccount:
        mov     edx,[nds_services]
        call    dword ptr [edx+NDS_NICCOUNT]    ; -> EAX
        ret

;--- int nds_niccall( u32 idx, u32 fn, void *buf, u32 len, u32 *answer )
;--- 0 and *answer = what the card answered, else ERR_*
_nds_niccall:
        push    ebx
        push    esi
        push    edi
        mov     eax,[esp+16]                    ; idx
        mov     ebx,[esp+20]                    ; fn
        mov     edi,[esp+24]                    ; buf
        mov     ecx,[esp+28]                    ; len
        mov     edx,[nds_services]
        call    dword ptr [edx+NDS_NICCALL]     ; -> EAX, CF, AX = ERR_*
        jc      nnc_err
        mov     edx,[esp+32]                    ; *answer
        mov     [edx],eax
        xor     eax,eax
        jmp     short nnc_out
nnc_err:
        movzx   eax,ax
nnc_out:
        pop     edi
        pop     esi
        pop     ebx
        ret

;--- int nds_flagcall( u32 flag, u32 fn, void *buf, u32 len, u32 *answer )
;--- 0 and *answer = what the first driver with that NDTF_* flag
;--- answered, else ERR_*; ERR_FUNC from a kernel without NDS_FLAGCALL
_nds_flagcall:
        push    ebx
        push    esi
        push    edi
        mov     edx,[nds_services]
        cmp     word ptr [edx+NDS_VER],5        ; NDS_VERSION 5 brought it
        jb      nfc_old
        mov     eax,[esp+16]                    ; flag (NDTF_*)
        mov     ebx,[esp+20]                    ; fn
        mov     edi,[esp+24]                    ; buf
        mov     ecx,[esp+28]                    ; len
        call    dword ptr [edx+NDS_FLAGCALL]    ; -> EAX, CF, AX = ERR_*
        jc      nfc_err
        mov     edx,[esp+32]                    ; *answer
        mov     [edx],eax
        xor     eax,eax
        jmp     short nfc_out
nfc_old:
        mov     eax,ERR_FUNC
        jmp     short nfc_out
nfc_err:
        movzx   eax,ax
nfc_out:
        pop     edi
        pop     esi
        pop     ebx
        ret

;--- int nds_sockcall( u32 fn, void *buf, u32 len, u32 *answer )
;--- 0 and *answer = what the TCP/IP stack answered, else ERR_*
_nds_sockcall:
        push    ebx
        push    esi
        push    edi
        mov     ebx,[esp+16]                    ; fn (SOCK_*)
        mov     edi,[esp+20]                    ; buf
        mov     ecx,[esp+24]                    ; len
        mov     edx,[nds_services]
        call    dword ptr [edx+NDS_SOCKCALL]    ; -> EAX, CF, AX = ERR_*
        jc      nsc_err
        mov     edx,[esp+28]                    ; *answer
        mov     [edx],eax
        xor     eax,eax
        jmp     short nsc_out
nsc_err:
        movzx   eax,ax
nsc_out:
        pop     edi
        pop     esi
        pop     ebx
        ret

        .data
        public  nds_services            ; for a driver's own bridge to a
                                        ; service not bridged here
                                        ; (DRV\TCPIP\TCPSVC.ASM)
nds_services    dd      0               ; the kernel's table, for life
        public  _nds_row
_nds_row        dd      0
        public  _nds_caller
_nds_caller     dd      0               ; whose CALL is running: EDX at
                                        ; the entry (NDS_VERSION 8)
ndn_who         db      9 dup (0)       ; nds_needs' line: the table's
                                        ; name and a zero, then ndn_tail
ndn_tail        db      '.SYS needs a newer PM-DOS kernel',13,10,0

; THE LAST BYTES OF THE IMAGE, so that wlink writes the BSS out as
; zeroes to reach them (the link orders class D32END after BSS), and
; so that D32DRV knows where they end: it takes the mark and the zeros
; in front of it out of the file and into the header's BSS field.
D32END  segment dword public 'D32END'
        db      'D32END',0,0
D32END  ends

DGROUP  group   _TEXT, D32END

        end
