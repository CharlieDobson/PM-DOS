;=====================================================================
; RMIMG.INC - MOUNTed images under Windows, and the tables to Z:
;
; MOUNT gives a file a drive letter (the kernel's DOS\IMAGE.INC), and
; until 1.07 such a letter was simply not there while Windows ran: the
; park handed it over as absent.  Now a mounted image with a FAT volume
; in it is a drive RMDOS reads for itself, the way the kernel does,
; from wherever the kernel keeps its sectors:
;
;   A FILE ON A DISK.  The kernel turned the file's clusters into a map
;   of runs at mount time - image sector, host sector, how many - and
;   the file may not move while it is mounted.  RMDOS looks each sector
;   up in that map, out of the kernel's memory, and moves it on the host
;   drive the way it moves the host's own: through the BIOS, or the
;   bridge for a USB disk.  The host is one of RMDOS's volumes.
;
;   MEMORY.  An image on a CD-ROM or an exFAT drive, or a .IMZ, was read
;   into a block of the kernel's; its sectors move as a RAM disk's do,
;   and a write counts in the slot's IM_GEN, as the kernel's writes do,
;   so that MOUNT /U knows there is something to save.
;
;   A SHARE.  The kernel holds the file open through the redirector;
;   RMDOS reads and writes it there through the bridge, a sector at a
;   time, as RMNET2.INC moves a net file's bytes.
;
; A read-only mount refuses a write as a write-protected disk does.  An
; optical image and an exFAT one stay absent: RMDOS reads FAT only.
;
; THE ROWS AND THE VOLUMES WENT TO TWENTY-SIX FOR THIS.  An image takes
; the next free letter, which is past H: on most machines, and RMDOS had
; volumes for A: to H:.  The header had room for sixteen rows and no
; more, so the park now writes every letter's row into rd_rows below,
; whose offset RMDOS's header carries (RMH_XROWS); the volume records
; and the drive parameter blocks are here too, behind the stack slots,
; because that is where there is room.  So, from 2026-12-20, is the
; buffer below 1MB that rd_raw and rd_drvraw bounce a run through
; (rd_bncchk).
;
; Included from RMDOS.ASM after RMNET3.INC.
;=====================================================================

;--- one image as RMDOS keeps it: what rd_imgdesc read of the slot -----
RIM_FLAGS       EQU     00h             ; db  RMIMF_*
RIM_HOST        EQU     01h             ; db  the host's letter, or the share's
RIM_HOSTDRV     EQU     02h             ; db  the host's BIOS drive (a disk's)
RIM_SECS        EQU     04h             ; dd  the image's sectors
RIM_NEXT        EQU     08h             ; dd  runs in the map
RIM_MAP         EQU     0Ch             ; dd  the map, or the image's bytes, flat
RIM_FILE        EQU     10h             ; dd  the redirector's handle
RIM_SLOT        EQU     14h             ; dd  the kernel's slot, flat
RIM_LEN         EQU     18h

RIX_WIN         EQU     16              ; runs of the map held here at a time

;=====================================================================
; rd_imgdesc - SI = an image's volume (VU_IMG), about to be mounted.
;              Its slot out of the kernel's memory into rd_imgs, and,
;              for a file on a disk, the host mounted under it.  CF if
;              the slot is not there or not one RMDOS can read.  Every
;              register kept.
;
; NOT BEFORE rx_init, as for a RAM disk (rd_memdesc): the mover reads
; the slot, and a mount before then fails and is tried again later.
;=====================================================================
rd_imgdesc:
        push    bx
        mov     bl,[si+VOL_BIOS]
        xor     bh,bh                           ; an .ISO is not a FAT volume
        call    rd_imgslot
        pop     bx
        ret

;---------------------------------------------------------------------
; rd_imgslot - BL = an image's unit, BH = 1 if it may be an .ISO (RMCD's,
;              rd_imgfar).  Its slot into rd_imgs, as rd_imgdesc says.
;              CF if it cannot be.  Every register kept.
;---------------------------------------------------------------------
rd_imgslot:
        pushad
        cmp     dword ptr [rx_gdtr+2],0
        je      rid_bad
        mov     [rid_iso],bh
        movzx   eax,bl
        sub     eax,RMIM_UNITS
        jb      rid_bad
        cmp     eax,RMIM_MAX
        jae     rid_bad
        mov     [rid_slot],al
        mov     edx,dword ptr [rd_rows + RMX_IMGTAB]
        or      edx,edx
        jz      rid_bad
        imul    eax,eax,RMIM_LEN
        add     edx,eax                         ; EDX = the kernel's slot, flat,
        mov     [rid_slotp],edx                 ; kept in memory: rd_mmove's own
        push    si                              ; mover uses EDX (rx_moveflat)
        mov     esi,edx
        xor     edi,edi
        mov     di,ds
        shl     edi,4
        add     edi,OFFSET rid_buf
        mov     ecx,RMIM_READ
        call    rd_mmove
        pop     si
        jc      rid_bad

        movzx   di,byte ptr [rid_slot]
        imul    di,di,RIM_LEN
        add     di,OFFSET rd_imgs
        mov     al,[rid_buf + RMIM_FLAGS]
        test    al,RMIMF_USED
        jz      rid_bad
        test    al,RMIMF_ISO
        jz      rid_kind
        cmp     byte ptr [rid_iso],0            ; an .ISO only for RMCD
        je      rid_bad
rid_kind:
        mov     [di+RIM_FLAGS],al
        mov     al,[rid_buf + RMIM_HOSTVOL]
        mov     [di+RIM_HOST],al
        mov     al,[rid_buf + RMIM_HOSTDRV]
        mov     [di+RIM_HOSTDRV],al
        mov     eax,dword ptr [rid_buf + RMIM_SECS]
        or      eax,eax
        jz      rid_bad
        mov     dword ptr [di+RIM_SECS],eax
        mov     eax,dword ptr [rid_buf + RMIM_NEXT]
        cmp     eax,4096                        ; IMG_EXT_MAX: a map the kernel
        ja      rid_bad                         ; could not have made
        mov     dword ptr [di+RIM_NEXT],eax
        mov     eax,dword ptr [rid_buf + RMIM_MAP]
        mov     dword ptr [di+RIM_MAP],eax
        mov     eax,dword ptr [rid_buf + RMIM_FILE]
        mov     dword ptr [di+RIM_FILE],eax
        mov     eax,[rid_slotp]
        mov     dword ptr [di+RIM_SLOT],eax
        mov     al,[rid_slot]                   ; the map window may be an
        cmp     al,[rd_ixslot]                  ; older mount's of this slot
        jne     rid_win
        mov     byte ptr [rd_ixslot],0FFh
rid_win:
        test    byte ptr [di+RIM_FLAGS],RMIMF_MEM OR RMIMF_NET
        jnz     rid_ok

        ; A FILE ON A DISK: the map has to be there, and the letter it is
        ; on has to be a volume of ours, mounted, on the drive the kernel
        ; mapped it on - and not an image itself, which rd_imgraw would
        ; come back into.
        cmp     dword ptr [di+RIM_NEXT],0
        je      rid_bad
        mov     al,[di+RIM_HOST]
        call    rd_getvol                       ; -> SI = the host's volume
        jc      rid_bad
        mov     al,[di+RIM_HOSTDRV]
        cmp     al,[si+VOL_BIOS]
        jne     rid_bad
        test    byte ptr [si+VOL_FLAGS],VF_DRIVER
        jz      rid_ok
        cmp     byte ptr [si+VOL_UNIT],VU_IMG
        je      rid_bad
rid_ok:
        popad
        clc
        ret
rid_bad:
        popad
        stc
        ret

;=====================================================================
; rd_imgfar - FAR, for RMCD.SYS (RCH_IMGIO): an .ISO image's sectors.
;             BL = the image's unit, EAX = the first 512-byte sector, CX
;             = how many, ES:DI = where.  CF on a failure.  Every register
;             kept.  The slot is read the first time it is asked for in a
;             park (rd_imgs is zero until then); the reading is rd_imgraw's,
;             the same three ways as a diskette image's.
;=====================================================================
rd_imgfar:
        push    ds
        push    cs
        pop     ds
        pushad
        mov     [rif_dst],di
        movzx   si,bl
        sub     si,RMIM_UNITS
        jb      rfr_bad
        cmp     si,RMIM_MAX
        jae     rfr_bad
        imul    si,si,RIM_LEN
        cmp     dword ptr [rd_imgs + si + RIM_SECS],0
        jne     rfr_have
        mov     bh,1
        call    rd_imgslot
        jc      rfr_bad
rfr_have:
        mov     [rd_bios],bl
        mov     byte ptr [rd_rw],0
        movzx   ecx,cx
        mov     bx,[rif_dst]
        call    rd_imgraw               ; EAX, ECX, ES:BX
        jc      rfr_bad
        popad
        pop     ds
        clc
        retf
rfr_bad:
        popad
        pop     ds
        stc
        retf

;=====================================================================
; rd_imgraw - rd_raw's fork for a MOUNTed image (VU_IMG): EAX = the
;             first sector in the image, ECX = how many, ES:BX = the
;             buffer, [rd_rw] 0 read / 1 write, [rd_bios] the image's
;             unit.  CF on error, with [rd_xcode] the INT 24h code when
;             it is not "general failure".  Every register kept, as
;             rd_raw keeps them.
;
; NOT THROUGH THE CACHE: cm_xfer sends every VF_DRIVER unit straight
; here, so nothing of an image is held twice, and a write is in the
; file, the memory or on the share when the call returns.
;=====================================================================
rd_imgraw:
        push    es
        pushad
        movzx   di,byte ptr [rd_bios]
        sub     di,RMIM_UNITS
        jb      rir_bad
        cmp     di,RMIM_MAX
        jae     rir_bad
        imul    di,di,RIM_LEN
        add     di,OFFSET rd_imgs
        mov     [rir_rec],di
        mov     edx,eax                         ; inside the image, all of it
        add     edx,ecx
        jc      rir_bad
        cmp     edx,dword ptr [di+RIM_SECS]
        ja      rir_bad
        cmp     byte ptr [rd_rw],0
        je      rir_kind
        test    byte ptr [di+RIM_FLAGS],RMIMF_RO
        jz      rir_kind
        mov     byte ptr [rd_xcode],CERR_WRPROT ; /R: as a write-protected disk,
        jmp     rir_bad                         ; before anything moves
rir_kind:
        mov     [rir_lba],eax
        mov     [rir_left],ecx
        mov     dx,es                           ; the buffer, flat
        movzx   edx,dx
        shl     edx,4
        movzx   ebx,bx
        add     edx,ebx
        mov     [rir_buf],edx
        or      ecx,ecx                         ; nothing asked for
        jz      rir_ok
        test    byte ptr [di+RIM_FLAGS],RMIMF_MEM
        jnz     rir_mem
        test    byte ptr [di+RIM_FLAGS],RMIMF_NET
        jnz     rir_net

;--- a file on a disk: a run of the map at a time, on the host's drive -
rir_file:
        mov     di,[rir_rec]
        mov     eax,[rir_lba]
        call    rir_find                        ; -> EAX host LBA, EDX run left
        jc      rir_bad
        mov     [rir_hlba],eax
        mov     ecx,[rir_left]
        cmp     ecx,edx
        jbe     rir_frun
        mov     ecx,edx
rir_frun:
        mov     [rir_run],ecx
        mov     eax,[rir_buf]
        call    rir_segoff                      ; -> ES:BX
        call    rir_onhost                      ; rd_raw, with the host's own
        jc      rir_bad                         ; drive in rd_* for the run
        mov     eax,[rir_run]
        add     [rir_lba],eax
        sub     [rir_left],eax
        shl     eax,9
        add     [rir_buf],eax
        cmp     dword ptr [rir_left],0
        jne     rir_file
        jmp     rir_ok

;--- memory: one move, and a write counted in the slot ----------------
rir_mem:
        mov     esi,[rir_lba]
        shl     esi,9
        add     esi,dword ptr [di+RIM_MAP]      ; the image's sectors, flat
        mov     eax,dword ptr [di+RIM_SLOT]
        add     eax,RMIM_GEN
        mov     [rir_genp],eax
        mov     ecx,[rir_left]
        shl     ecx,9
        mov     edi,[rir_buf]
        cmp     byte ptr [rd_rw],0
        je      rir_mmove
        xchg    esi,edi                         ; a write: into the image
rir_mmove:
        call    rd_mmove
        jc      rir_bad
        cmp     byte ptr [rd_rw],0
        je      rir_ok
        ; IM_GEN + 1, read and written back, so that MOUNT /U sees the
        ; image changed (IMAGE.INC: it refuses to drop one unsaved)
        mov     esi,[rir_genp]
        mov     edi,OFFSET rir_gen
        call    rir_ourflat
        mov     ecx,4
        call    rd_mmove
        jc      rir_bad
        inc     dword ptr [rir_gen]
        mov     esi,OFFSET rir_gen
        call    rir_ourflat2
        mov     edi,[rir_genp]
        mov     ecx,4
        call    rd_mmove
        jc      rir_bad
        jmp     rir_ok

;--- a share: a sector at a time through the bridge (RMNET2.INC's way) -
rir_net:
        call    n2_reqzero
        mov     dword ptr [n2_req+NR_OP],REDIR_READ
        cmp     byte ptr [rd_rw],0
        je      rir_nop
        mov     dword ptr [n2_req+NR_OP],REDIR_WRITE
        mov     esi,[rir_buf]                   ; the sector into the bounce
        mov     edi,OFFSET n2_data              ; buffer first
        call    rir_ourflat
        mov     ecx,SECSIZE
        call    rir_lowcopy
rir_nop:
        mov     di,[rir_rec]
        movzx   eax,byte ptr [di+RIM_HOST]      ; the share's letter, not the
        mov     dword ptr [n2_req+NR_DRIVE],eax ; one n2_reqzero put in
        mov     eax,dword ptr [di+RIM_FILE]
        mov     dword ptr [n2_req+NR_HANDLE],eax
        mov     eax,[rir_lba]
        shl     eax,9
        mov     dword ptr [n2_req+NR_POSLO],eax
        mov     eax,[rir_lba]
        shr     eax,23
        mov     dword ptr [n2_req+NR_POSHI],eax
        mov     dword ptr [n2_req+NR_COUNT],SECSIZE
        mov     edi,OFFSET n2_data
        call    rir_ourflat
        mov     dword ptr [n2_req+NR_BUFPTR],edi
        call    n2_do
        jc      rir_bad
        cmp     dword ptr [n2_req+NR_RESULT],SECSIZE
        jne     rir_bad                         ; short: the file shrank
        cmp     byte ptr [rd_rw],0
        jne     rir_nnext
        mov     esi,OFFSET n2_data              ; a read: out to the caller
        call    rir_ourflat2
        mov     edi,[rir_buf]
        mov     ecx,SECSIZE
        call    rir_lowcopy
rir_nnext:
        inc     dword ptr [rir_lba]
        add     dword ptr [rir_buf],SECSIZE
        dec     dword ptr [rir_left]
        jnz     rir_net

rir_ok:
        popad
        pop     es
        clc
        ret
rir_bad:
        popad
        pop     es
        stc
        ret

;---------------------------------------------------------------------
; rir_onhost - rd_raw on the host's drive: [rir_hlba] = the host LBA,
;              [rir_run] the sectors, ES:BX the buffer, [rir_rec] the
;              image's record.  The rd_* that rd_raw reads are set from
;              the host's volume for the call, as rd_xfer sets them, and
;              put back after.  CF as rd_raw's.  Every register kept.
;---------------------------------------------------------------------
rir_onhost:
        pushad
        push    word ptr [rd_spt]
        push    word ptr [rd_heads]
        push    dword ptr [rd_dhdr]
        push    dword ptr [rd_msecs]
        push    dword ptr [rd_mbase]
        mov     al,[rd_bios]
        mov     ah,[rd_vflags]
        push    ax
        mov     al,[rd_dunit]
        mov     ah,[rd_dmedia]
        push    ax
        mov     di,[rir_rec]
        movzx   si,byte ptr [di+RIM_HOST]
        imul    si,si,VOL_LEN
        add     si,OFFSET rd_vols
        call    rd_volset                       ; (RMDISK.INC; EDX lost)
        mov     eax,[rir_hlba]
        mov     ecx,[rir_run]
        call    rd_raw
        pushf
        cmp     byte ptr [rd_rw],0
        je      rio_read
        call    rir_dropcache                   ; [rd_bios] is still the host's
rio_read:
        popf
        pop     ax                              ; (POP and MOV leave the
        mov     [rd_dunit],al                   ; flags rd_raw set)
        mov     [rd_dmedia],ah
        pop     ax
        mov     [rd_bios],al
        mov     [rd_vflags],ah
        pop     dword ptr [rd_mbase]
        pop     dword ptr [rd_msecs]
        pop     dword ptr [rd_dhdr]
        pop     word ptr [rd_heads]
        pop     word ptr [rd_spt]
        popad
        ret

;---------------------------------------------------------------------
; rir_dropcache - after a write on the host, failed or not: the sector
;                 cache forgets what it holds of [rir_hlba]/[rir_run]
;                 on [rd_bios].  rd_raw is under the cache, so without
;                 this the host's own letter would go on reading the
;                 image file's old bytes from the cache.  A read needs
;                 nothing: the cache is write-through.  Every register
;                 kept, flags not.
;---------------------------------------------------------------------
rir_dropcache:
        pushad
        mov     eax,[rir_hlba]
        mov     ecx,[rir_run]
        call    dword ptr [rc_dropr]            ; RMCACHE.SYS's, or a RETF
        popad                                   ; (RMCLINK.INC)
        ret

;---------------------------------------------------------------------
; rir_find - EAX = an image sector, DI = the image's record -> EAX = the
;            host sector it is at, EDX = how many run on from there; CF
;            if the map has none.  The map is the kernel's (IMAGE.INC,
;            img_find) and is read RIX_WIN runs at a time into rd_ixwin:
;            a file system reads forwards, so the window that answered
;            last time answers this time far more often than not, and on
;            a miss the next window is tried before the map starts over.
;            Every other register kept.
;---------------------------------------------------------------------
rir_find:
        push    ecx
        push    esi
        push    edi
        mov     [rif_want],eax
        mov     ax,di
        sub     ax,OFFSET rd_imgs
        mov     cl,RIM_LEN
        div     cl
        mov     [rif_slot],al
        xor     esi,esi                         ; where to load from if not here
        cmp     al,[rd_ixslot]
        jne     rif_tries
        call    rif_scan
        jnc     rif_found
        mov     esi,[rd_ixfirst]                ; this window missed: the next
        add     esi,[rd_ixcnt]
        cmp     esi,dword ptr [di+RIM_NEXT]
        jb      rif_tries
        xor     esi,esi
rif_tries:
        mov     ecx,dword ptr [di+RIM_NEXT]     ; windows in the map, rounded
        add     ecx,RIX_WIN - 1                 ; up: each tried once
        shr     ecx,4
rif_load:
        push    ecx
        mov     ecx,dword ptr [di+RIM_NEXT]
        sub     ecx,esi
        cmp     ecx,RIX_WIN
        jbe     rif_count
        mov     ecx,RIX_WIN
rif_count:
        mov     [rd_ixcnt],ecx
        mov     [rd_ixfirst],esi
        mov     byte ptr [rd_ixslot],0FFh       ; not valid while it moves
        push    esi
        push    di
        imul    eax,esi,RMIX_LEN
        add     eax,dword ptr [di+RIM_MAP]
        mov     esi,eax
        mov     edi,OFFSET rd_ixwin
        call    rir_ourflat
        imul    ecx,ecx,RMIX_LEN
        call    rd_mmove
        pop     di
        pop     esi
        pop     ecx
        jc      rif_none
        mov     al,[rif_slot]
        mov     [rd_ixslot],al
        call    rif_scan
        jnc     rif_found
        add     esi,[rd_ixcnt]
        cmp     esi,dword ptr [di+RIM_NEXT]
        jb      rif_next
        xor     esi,esi
rif_next:
        dec     ecx
        jnz     rif_load
rif_none:
        pop     edi
        pop     esi
        pop     ecx
        stc
        ret
rif_found:
        pop     edi
        pop     esi
        pop     ecx
        clc
        ret

; rif_scan - [rif_want] in the window?  CF clear with EAX = the host
; sector and EDX = the run left; CF set if not.  ESI, EDI, ECX kept.
rif_scan:
        push    ecx
        push    si
        mov     ecx,[rd_ixcnt]
        mov     si,OFFSET rd_ixwin
        jecxz   rfs_no
rfs_one:
        mov     eax,[rif_want]
        sub     eax,dword ptr [si+RMIX_ILBA]
        jb      rfs_next                        ; before this run
        cmp     eax,dword ptr [si+RMIX_SECS]
        jae     rfs_next                        ; past it
        mov     edx,dword ptr [si+RMIX_SECS]
        sub     edx,eax                         ; what runs on from here
        add     eax,dword ptr [si+RMIX_HLBA]
        pop     si
        pop     ecx
        clc
        ret
rfs_next:
        add     si,RMIX_LEN
        dec     ecx
        jnz     rfs_one
rfs_no:
        pop     si
        pop     ecx
        stc
        ret

;--- rir_ourflat - EDI = an offset in this segment -> EDI = it, flat.
;--- rir_ourflat2 - the same for ESI.  Nothing else changed.
rir_ourflat:
        push    eax
        xor     eax,eax
        mov     ax,cs
        shl     eax,4
        movzx   edi,di
        add     edi,eax
        pop     eax
        ret
rir_ourflat2:
        push    eax
        xor     eax,eax
        mov     ax,cs
        shl     eax,4
        movzx   esi,si
        add     esi,eax
        pop     eax
        ret

;--- rir_segoff - EAX = a flat address real mode can reach (to 10FFEFh)
;--- -> ES:BX for it, the segment FFFFh at most: shifting an address in
;--- the HMA right by four makes a segment that does not fit in sixteen
;--- bits.  EAX kept.
rir_segoff:
        push    eax
        push    edx
        mov     edx,eax
        shr     edx,4
        cmp     edx,0FFFFh
        jbe     rso_seg
        mov     edx,0FFFFh
rso_seg:
        mov     es,dx
        shl     edx,4
        sub     eax,edx
        mov     bx,ax
        pop     edx
        pop     eax
        ret

;--- rir_lowcopy - ECX bytes (a sector at most) from flat ESI to flat
;--- EDI, both reachable from real mode: each made a segment and an
;--- offset as rir_segoff makes them, and REP MOVSB.  Everything kept.
rir_lowcopy:
        pushad
        push    ds
        push    es
        mov     eax,esi
        call    rir_segoff
        push    es
        push    bx
        mov     eax,edi
        call    rir_segoff
        mov     di,bx
        pop     si
        pop     ds
        cld
        rep     movsb
        pop     es
        pop     ds
        popad
        ret

;=====================================================================
; rd_bncchk, rd_bncdone, rd_hiend - a run that the BIOS, or a driver,
; cannot be handed where it is goes through a buffer below 1MB.  For
; rd_raw and rd_drvraw (RMDISK.INC, RMDEV.INC), and here, behind the
; stack slots, because the room is here and not in front of them.
;
; TWO KINDS OF RUN.  One sector that straddles a 64K line, which the
; diskette BIOS's DMA cannot carry (rd_raw's note): rd_raw's only.  And
; from 2026-12-20 a run at 100000h or above, for both.  RMDOS's own
; sector buffers are up there when the park put it in the HMA, and a
; program's may be when RMDOS is low and has lent the HMA (XMS 01h).
; QEMU's disk BIOS takes FFFFh:C870h, answers success, and puts the
; sector at C860h, the carry out of the segment dropped, over whatever
; is there (measured under MS-DOS 6.22, DSPLY.TXT 18.4).  So the BIOS
; is never asked.
;
; WHICH BUFFER.  RMDOS low: rd_bounce, in this image, a sector at a
; time, as a straddler always went.  RMDOS in the HMA: rd_bounce is up
; there with it, so XFER_BUF, the kernel's 8K below 1MB for its own
; BIOS transfers, sixteen sectors at a time.  That costs no memory: the
; block is the kernel's, under the arena, and idle while the machine is
; parked in the HMA.  Windows does not run there (PARK.INC,
; park_loadrm), so no bridge brings the kernel's disk code back to life,
; and the kernel runs only when RMDOS calls it, never inside a
; transfer.
;=====================================================================
RD_XFERSEG      EQU     0200h           ; XFER_SEG (INC\PMDOS.INC)
RD_XFERSECS     EQU     16              ; XFER_SIZE / 512

;---------------------------------------------------------------------
; rd_bncchk - after rd_norm: ES:BX = the run's buffer, EDX = its
;   sectors, CF set if it is one sector that straddles a 64K line.  A
;   straddler, or a run that reaches 100000h, is bounced: the caller's
;   ES:BX kept in rd_ubx and rd_ues, ES:BX made the buffer below 1MB,
;   EDX held to what that holds, and a write's sectors copied into it.
;   [rd_bounced] says whether.  -> ES:BX, EDX.  Everything else kept.
;---------------------------------------------------------------------
rd_bncchk:
        mov     byte ptr [rd_bounced],1
        jc      rbq_go                  ; a straddler: alone, through one
        call    rd_hiend
        jc      rbq_go
        mov     byte ptr [rd_bounced],0
        ret
rbq_go:
        mov     [rd_ubx],bx
        mov     [rd_ues],es
        push    eax
        test    byte ptr [h_flags],RMHF_HIGH
        jz      rbq_own
        mov     ax,RD_XFERSEG           ; in the HMA: the kernel's block
        mov     es,ax
        xor     bx,bx
        cmp     edx,RD_XFERSECS
        jbe     rbq_in
        mov     edx,RD_XFERSECS
        jmp     short rbq_in
rbq_own:
        ; The half of rd_bounce within one 64K page.  It is two sectors
        ; long and RMDOS is anywhere, so the first half may straddle a
        ; page; the second then begins less than a sector past it and
        ; cannot.  EAX IS rd_raw's SECTOR and is kept: the first build of
        ; this clobbered it with the flat address, and the BIOS was then
        ; asked for cylinder 1023 of a diskette - the straddling sector
        ; still failed, with a different error, and a night went on the
        ; wrong question.
        mov     ax,cs
        mov     es,ax
        movzx   eax,ax
        shl     eax,4
        add     eax,OFFSET rd_bounce    ; the first half, as a flat address
        mov     bx,OFFSET rd_bounce
        and     eax,0FFFFh
        cmp     eax,10000h - SECSIZE
        jbe     rbq_half
        add     bx,SECSIZE
rbq_half:
        mov     edx,1
rbq_in:
        pop     eax
        cmp     byte ptr [rd_rw],0
        je      rbq_out
        push    ds                      ; a write: the caller's sectors
        push    si                      ; into it first
        push    di
        push    cx
        mov     di,bx
        imul    cx,dx,SECSIZE / 4
        lds     si,dword ptr [rd_ubx]
        cld
        rep     movsd
        pop     cx
        pop     di
        pop     si
        pop     ds
rbq_out:
        ret

;---------------------------------------------------------------------
; rd_bncdone - after the run, EDX = the sectors it moved: if rd_bncchk
;   bounced it, a read's are copied out to the caller's buffer, and
;   ES:BX is the caller's again.  Everything else kept, flags not.
;---------------------------------------------------------------------
rd_bncdone:
        cmp     byte ptr [rd_bounced],0
        je      rbd_out
        cmp     byte ptr [rd_rw],0
        jne     rbd_back                ; a write has nothing to bring back
        push    ds
        push    si
        push    di
        push    cx
        mov     si,bx                   ; from the buffer below 1MB
        mov     cx,es
        les     di,dword ptr [rd_ubx]   ; to the caller's
        mov     ds,cx
        imul    cx,dx,SECSIZE / 4
        cld
        rep     movsd
        pop     cx
        pop     di
        pop     si
        pop     ds
rbd_back:
        les     bx,dword ptr [rd_ubx]
rbd_out:
        ret

;---------------------------------------------------------------------
; rd_hiend - CF set if EDX sectors at ES:BX reach 100000h or past: a
;   buffer no BIOS can be trusted with (above).  Everything kept.
;---------------------------------------------------------------------
rd_hiend:
        push    eax
        push    edx
        imul    edx,edx,SECSIZE
        xor     eax,eax
        mov     ax,es
        shl     eax,4
        add     edx,eax
        movzx   eax,bx
        add     edx,eax                 ; one past the last byte
        cmp     edx,100001h             ; CF: it ends at 100000h or below
        cmc
        pop     edx
        pop     eax
        ret

;=====================================================================
; Data.  rd_rows is in the image, zeroed, because the park writes only
; the rows there are and a row it did not write has to read as none.
;=====================================================================
rd_rows     db  RMX_LEN dup(0)          ; RMH_XROWS names this (the park)
rd_vols     db  (LASTDRIVE * VOL_LEN) dup(0)
rd_dpbs     db  (LASTDRIVE * RL_DPBLEN) dup(0)
rd_imgs     db  (RMIM_MAX * RIM_LEN) dup(0)
rd_ixwin    db  (RIX_WIN * RMIX_LEN) dup(0)
rd_ixfirst  dd  0                       ; the window: from which run,
rd_ixcnt    dd  0                       ; how many,
rd_ixslot   db  0FFh                    ; and whose (FFh: nobody's)
rif_slot    db  0
rif_want    dd  0
rid_slot    db  0
rid_iso     db  0                       ; an .ISO may be it (rd_imgfar)
rid_slotp   dd  0                       ; ...and where the kernel keeps it
rif_dst     dw  0                       ; rd_imgfar: the caller's DI
rid_buf     db  RMIM_READ dup(0)        ; a slot, as rd_imgdesc reads it
rir_lba     dd  0                       ; rd_imgraw: the next sector,
rir_left    dd  0                       ; how many are left,
rir_buf     dd  0                       ; where they go, flat,
rir_run     dd  0                       ; this run's length
rir_gen     dd  0                       ; IM_GEN on its way through
rir_genp    dd  0                       ; ...and where it is in the slot
rir_rec     dw  0                       ; the image's record (rd_imgs)
rir_hlba    dd  0                       ; the host sector a run starts at
