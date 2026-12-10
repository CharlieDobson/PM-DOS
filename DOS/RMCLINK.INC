;=====================================================================
; RMCLINK.INC - RMDOS's side of RMCACHE.SYS, behind the stack slots
;
; The sector cache was RMDOS's own code (RMCACHE.INC) and its tables
; were in RMDOS's segment: 13.9K of the 64K.  Since 2026-12-09 it is a
; file of its own, RMCACHE.SYS, which the park loads into a block after
; RMDOS's 64K and RMCD.SYS's room and names in RMH_CMSEG (Charlie's
; call).  The six places that reach it call FAR through rc_tab:
;
;   rd_entry      rd_ccattach: the cache's cc_init       (once)
;   rd_xfer       rc_xfer: every sector RMDOS moves      (RMDISK.INC)
;   vol_forget    rc_dropd: a drive another file system  (RMDISK.INC)
;                 has written
;   rir_dropcache rc_dropr: sectors an image's host      (RMIMG.INC)
;                 drive has had written
;   1606h         rc_winex: Windows is leaving           (RMINFO.INC)
;   4A10h         rc_api: SMARTDRV's interface, JMPed to (RMINFO.INC)
;
; Until a matching RMCACHE.SYS is attached, rc_tab points at stand-ins
; here: the bare transfer, a RETF, an IRET.  So with no file, with
; WINCACHE=OFF (the park loads none) or with a file of another version
; (RCC_VERV) there is no cache under Windows and 4A10h answers as MS-DOS
; with no SMARTDRV: every register as it was (measured, KERN3\src\
; K3S.ASM).  Nothing is said on the screen either way (Charlie's call).
;
; Included from RMDOS.ASM behind the slots, where RMCACHE.INC was.
;=====================================================================

;---------------------------------------------------------------------
; rd_cctab - rc_tab's segments made RMDOS's own, so that its stand-ins
;            answer from the very first transfer: the image is read
;            fresh at every park, and only offsets are in it.  First
;            thing in rd_entry.  Every register kept.
;---------------------------------------------------------------------
rd_cctab:
        push    si
        mov     si,OFFSET rc_tab + 2
rct_lp:
        mov     [si],cs
        add     si,4
        cmp     si,OFFSET rc_tab + RCC_ENTRIES * 4
        jb      rct_lp
        pop     si
        ret

;---------------------------------------------------------------------
; rd_ccattach - RMCACHE.SYS, when the park loaded it (RMH_CMSEG) and it
;               is this RMDOS's version: its entries into rc_tab, and
;               its cc_init called with ES:DI at rc_exp.  From rd_entry
;               after rx_init - the cache takes its memory from the XMS
;               pool - and before the IRET into Windows' loader, which
;               is the next thing to ask the pool what is free.  Every
;               register kept.
;---------------------------------------------------------------------
rd_ccattach:
        pusha
        push    es
        mov     ax,[h_cmseg]
        or      ax,ax
        jz      rcat_out                 ; no cache this time
        mov     es,ax
        cmp     dword ptr es:[RCC_SIG],RCC_SIGV
        jne     rcat_out
        cmp     word ptr es:[RCC_VER],RCC_VERV
        jne     rcat_out                 ; another release's: not used
        mov     [rc_seg],ax
        mov     si,RCC_XFER
        mov     di,OFFSET rc_tab
        mov     cx,RCC_ENTRIES
rcat_ent:
        mov     bx,es:[si]
        mov     [di],bx
        mov     [di+2],es
        add     si,2
        add     di,4
        loop    rcat_ent
        mov     bx,es:[RCC_INIT]
        mov     word ptr [rc_call],bx
        mov     word ptr [rc_call+2],es
        push    cs
        pop     es
        mov     di,OFFSET rc_exp
        call    dword ptr [rc_call]
rcat_out:
        pop     es
        popa
        ret

;--- the far ways into RMDOS that RMCACHE.SYS is given (rc_exp), and the
;--- stand-ins rc_tab starts with.  Each sets RMDOS's DS and gives the
;--- caller's back; the flags are the routine's.
rcl_raw:                                ; rd_raw: EAX ECX ES:BX SI -> CF -
        push    ds                      ; and rc_xfer's stand-in, which is
        push    cs                      ; the transfer with no cache
        pop     ds
        call    rd_raw
        pop     ds
        retf
rcl_domove:                             ; rx_domove: ESI EDI ECX -> CF
        push    ds
        push    cs
        pop     ds
        call    rx_domove
        pop     ds
        retf
rcl_move15:                             ; rx_move15: the same, INT 15h 87h
        push    ds
        push    cs
        pop     ds
        call    rx_move15
        pop     ds
        retf
rcl_retf:                               ; rc_dropd, rc_dropr, rc_winex: none
        retf
rcl_iret:                               ; rc_api: no SMARTDRV - as it was
        iret

;--- the table: an offset and a segment each, RCC_XFER's order --------
rc_tab:
rc_xfer     dw  OFFSET rcl_raw, 0
rc_dropd    dw  OFFSET rcl_retf, 0
rc_dropr    dw  OFFSET rcl_retf, 0
rc_winex    dw  OFFSET rcl_retf, 0
rc_api      dw  OFFSET rcl_iret, 0
rc_tabend:
IF (rc_tabend - rc_tab) NE RCC_ENTRIES * 4
        .ERR    <RMCLINK.INC: rc_tab and RCC_ENTRIES disagree>
ENDIF
rc_call     dd  0                       ; RMCACHE.SYS's cc_init, for the call
rc_seg      dw  0                       ; RMCACHE.SYS's segment, 0 for none

;--- what RMCACHE.SYS is handed at cc_init (RCX_*, RMDOS.INC) ----------
rc_exp:
            dw  OFFSET rd_vols          ; RCX_VOLS
            dw  OFFSET rd_bios          ; RCX_BIOS
            dw  OFFSET rd_vflags        ; RCX_VFLAGS
            dw  OFFSET rd_rw            ; RCX_RW
            dw  OFFSET rd_shared        ; RCX_SHARED
            dw  OFFSET rd_nsft          ; RCX_NSFT
            dw  OFFSET rcl_raw          ; RCX_RAW
            dw  OFFSET rx_entry         ; RCX_XMS
            dw  OFFSET rcl_domove       ; RCX_DOMOVE
            dw  OFFSET rcl_move15       ; RCX_MOVE15
rc_expend:
IF (rc_expend - rc_exp) NE RCX_LEN
        .ERR    <RMCLINK.INC: rc_exp and RCX_* disagree>
ENDIF

rd_shared   db  0                       ; drives whose reads the cache has been
                                        ; told to leave alone - RMCACHE.SYS's
                                        ; cma_drive counts them, i21_cdone
                                        ; reads them (RMDOS.ASM)
