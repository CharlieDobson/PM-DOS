;=====================================================================
; RMDISK.INC - sectors, BPBs, and the calls that name a drive
;
; PM-DOS scanned the partition tables and worked out which volume each
; letter meant; RMDOS inherits that answer through RMH_DRIVES rather
; than scanning again.  What it does NOT inherit is the geometry -
; cluster size, where the FAT is, how big the root is - because all of
; that is in the volume's own boot sector, and reading it is less code
; than marshalling it across the handover in a structure both sides
; would then have to agree about forever.
;=====================================================================

VOL_BIOS        EQU 00h                 ; db  BIOS drive number
VOL_FLAGS       EQU 01h                 ; db  VF_*
VOL_START       EQU 02h                 ; dd  absolute LBA of the boot sector
VOL_SPC         EQU 06h                 ; db  sectors per cluster
VOL_FATTYPE     EQU 07h                 ; db  12, 16 or 32
VOL_NFATS       EQU 08h                 ; db
VOL_MEDIA       EQU 09h                 ; db
VOL_RSVD        EQU 0Ah                 ; dw  reserved sectors
VOL_ROOTENT     EQU 0Ch                 ; dw  root entries, 0 on FAT32
VOL_SPT         EQU 0Eh                 ; dw  sectors per track
VOL_HEADS       EQU 10h                 ; dw
VOL_SPF         EQU 12h                 ; dd  sectors per FAT
VOL_TOTSEC      EQU 16h                 ; dd
VOL_FATLBA      EQU 1Ah                 ; dd  absolute, first FAT
VOL_ROOTLBA     EQU 1Eh                 ; dd  absolute, FAT12/16 root
VOL_DATALBA     EQU 22h                 ; dd  absolute, cluster 2
VOL_CLUSTERS    EQU 26h                 ; dd  data clusters; the last is +1
VOL_ROOTCLUS    EQU 2Ah                 ; dd  FAT32 only
VOL_FREEHINT    EQU 2Eh                 ; dd  where to start looking
VOL_DRVHDR      EQU 32h                 ; dd  VF_DRIVER: the driver's header;
                                        ;     a memory unit's (VOL_UNIT is
                                        ;     VU_MEM): where the kernel keeps
                                        ;     its size and address
VOL_UNIT        EQU 36h                 ; db  ...and its number for the unit
VOL_TICK        EQU 38h                 ; dd  VF_FLOPPY: the BIOS tick count
                                        ;     when it was last asked for
VOL_MSECS       EQU 3Ch                 ; dd  a memory unit: its sectors,
VOL_MBASE       EQU 40h                 ; dd  and where sector 0 is, flat -
                                        ;     both read again at each mount
VOL_LEN         EQU 44h

; VOL_UNIT for a VF_DRIVER volume that has no real driver behind it
VU_USB          EQU 0FFh                ; a USB disk, through the bridge
VU_MEM          EQU 0FEh                ; a 32-bit driver's memory unit
VU_IMG          EQU 0FDh                ; a MOUNTed image (RMIMG.INC); its
                                        ; VOL_BIOS is the kernel's unit for it

VOL_SAME_TICKS  EQU 36                  ; two seconds of them - see rd_getvol

VF_PRESENT      EQU 01h
VF_FLOPPY       EQU 02h
VF_MOUNTED      EQU 04h
VF_LBA          EQU 08h                 ; INT 13h extensions are there
VF_DRIVER       EQU 10h                 ; a unit of a driver CONFIG.SYS loaded:
                                        ; its sectors come through request
                                        ; packets, not INT 13h (RMDEV.INC)
VF_STALE        EQU 20h                 ; somebody else may have written it:
                                        ; a redirector held the letter, or
                                        ; SMARTDRV's interface was told to
                                        ; stop or start caching it, which
                                        ; IFSMGR.386 does round VFAT's use of
                                        ; the disk.  rd_getvol forgets what
                                        ; is held of it and mounts it again
                                        ; (vol_forget)
VF_NOWRITE      EQU 40h                 ; the cache keeps no writes for it -
VF_NOREAD       EQU 80h                 ; and no reads.  SMARTDRV's two bits,
                                        ; in SMARTDRV's places: INT 2Fh 4A10h
                                        ; BX=3 answers the byte as it stands.
                                        ; See RMCACHE.INC

SECSIZE         EQU 512

;--- a drive parameter block, MS-DOS 4's 21h bytes (DOS4SRC inc/dpb.inc),
;--- one a drive, in the block below 64K at RL_DPB (RMDOS.INC)
DPB_DRIVE       EQU 00h                 ; db  0 = A
DPB_UNIT        EQU 01h                 ; db  the unit, in rd_dskhdr's terms
DPB_BPS         EQU 02h                 ; dw
DPB_CLMASK      EQU 04h                 ; db  sectors a cluster, less one
DPB_CLSHIFT     EQU 05h                 ; db  ...as a shift
DPB_RSVD        EQU 06h                 ; dw
DPB_NFATS       EQU 08h                 ; db
DPB_ROOTENT     EQU 09h                 ; dw
DPB_DATA        EQU 0Bh                 ; dw  cluster 2's sector, in the volume
DPB_MAXCL       EQU 0Dh                 ; dw  the highest cluster
DPB_SPF         EQU 0Fh                 ; dw
DPB_DIR         EQU 11h                 ; dw  the root's first sector
DPB_DRIVER      EQU 13h                 ; dd  the block driver's header
DPB_MEDIA       EQU 17h                 ; db
DPB_ACCESS      EQU 18h                 ; db  FFh: not read yet, or to be
                                        ;     read again - see rd_getvol
DPB_NEXT        EQU 19h                 ; dd  FFFF:FFFF ends the chain
DPB_FREEHINT    EQU 1Dh                 ; dw
DPB_FREE        EQU 1Fh                 ; dw  FFFFh, not counted

;=====================================================================
; rd_volinit - copy the drive letters PM-DOS handed over into our own
;              table.  Geometry is left until something asks for it: a
;              floppy that is not in the machine must not make the
;              handover fail, and a drive nobody touches need never be
;              read at all.
;=====================================================================
rd_volinit:
        pusha
        push    es
        mov     ax,cs
        mov     es,ax
        mov     di,OFFSET rd_vols
        mov     cx,LASTDRIVE * VOL_LEN
        xor     al,al
        cld
        rep     stosb

        ; EVERY LETTER, A: TO Z:, out of the table the park wrote into
        ; this image (RMIMG.INC, rd_rows) - since 1.07, when the volumes
        ; went from eight to twenty-six for the MOUNTed images.
        movzx   cx,byte ptr [rd_rows + RMX_NDRV]
        or      cx,cx
        jz      rvi_done
        cmp     cx,LASTDRIVE
        jbe     rvi_ok
        mov     cx,LASTDRIVE
rvi_ok:
        mov     si,OFFSET rd_rows + RMX_ROWS
        mov     di,OFFSET rd_vols
rvi_one:
        mov     al,[si+RMD_BIOS]
        mov     [di+VOL_BIOS],al
        mov     al,[si+RMD_FLAGS]
        test    al,RMDF_NET             ; a NET USE letter is no volume here:
        jnz     rvi_bios                ; RMNET2.INC has it
        and     al,RMDF_PRESENT OR RMDF_FLOPPY  ; the two bits that mean the
        mov     [di+VOL_FLAGS],al               ; same thing on both sides
        mov     eax,dword ptr [si+RMD_START]
        mov     dword ptr [di+VOL_START],eax
        ; A MOUNTED IMAGE (RMDF_IMG): VF_DRIVER, so rd_mount asks no BIOS
        ; for a geometry, and VU_IMG, so rd_raw sends its sectors to
        ; rd_imgraw.  VOL_START stays the volume's first sector in the
        ; image, and VOL_BIOS the kernel's unit, which is the cache's key
        ; for it and names the slot.  The cache keeps no writes for it:
        ; the file under it is somebody else's to read as well.
        test    byte ptr [si+RMD_FLAGS],RMDF_IMG
        jz      rvi_notimg
        or      byte ptr [di+VOL_FLAGS],VF_DRIVER OR VF_NOWRITE
        mov     byte ptr [di+VOL_UNIT],VU_IMG
        jmp     short rvi_bios
rvi_notimg:
        ; A DRIVER'S UNIT: the start is its header, the unit is in the
        ; flags' top four bits, and the volume starts at its sector 0
        ; (RMDOS.INC, RMDF_DRIVER).
        test    byte ptr [si+RMD_FLAGS],RMDF_DRIVER
        jz      rvi_notdrv
        or      byte ptr [di+VOL_FLAGS],VF_DRIVER
        mov     dword ptr [di+VOL_DRVHDR],eax
        mov     dword ptr [di+VOL_START],0
        mov     al,[si+RMD_FLAGS]
        shr     al,RMDF_UNITSHIFT
        mov     [di+VOL_UNIT],al
        jmp     short rvi_bios
rvi_notdrv:
        ; A BRIDGE-SERVED USB DISK (RMDF_USB): reuse the driver path's
        ; VF_DRIVER - so rd_mount skips the BIOS geometry and the letter
        ; gets a local DPB's CDS - but mark the unit 0FFh so rd_raw sends
        ; its sectors to rd_usbraw (the bridge) and not a real driver's
        ; packets, and keep VOL_START = the volume's boot-sector LBA (not
        ; zeroed as a driver's is), because the bridge addresses the whole
        ; disk and the FAT volume starts at that absolute LBA.
        test    byte ptr [si+RMD_FLAGS],RMDF_USB
        jz      rvi_notusb
        or      byte ptr [di+VOL_FLAGS],VF_DRIVER
        mov     byte ptr [di+VOL_UNIT],VU_USB
        jmp     short rvi_bios
rvi_notusb:
        ; A 32-BIT DRIVER'S MEMORY UNIT (RMDF_MEM): VF_DRIVER again, for
        ; the same reasons, and VU_MEM so that rd_raw moves its sectors
        ; out of the kernel's memory (rd_memraw).  RMD_START says where
        ; the kernel keeps the unit's size and address; they are read at
        ; each mount (rd_memdesc), because reading them takes the mover
        ; and the mover is not set up yet (rx_init comes later).
        test    byte ptr [si+RMD_FLAGS],RMDF_MEM
        jz      rvi_bios
        or      byte ptr [di+VOL_FLAGS],VF_DRIVER
        mov     byte ptr [di+VOL_UNIT],VU_MEM
        mov     dword ptr [di+VOL_DRVHDR],eax
        mov     dword ptr [di+VOL_START],0
rvi_bios:
        add     si,RMD_LEN
        add     di,VOL_LEN
        loop    rvi_one
rvi_done:
        pop     es
        popa
        ret

;--- rd_ticks - EAX = the BIOS tick count, 18.2 a second, from the BIOS
;--- data area; under WIN386 each VM's copy of it, which all keep time.
rd_ticks:
        push    es
        mov     ax,40h
        mov     es,ax
        mov     eax,dword ptr es:[6Ch]
        pop     es
        ret

;--- drv_arg - AL = a drive as INT 21h takes one, 0 for the current
;--- drive and 1 for A: -> AL = the drive from 0 = A:.  Flags lost.
drv_arg:
        sub     al,1
        jnc     da_out
        mov     al,[rd_drive]
da_out:
        ret

;--- vol_row - AL = a drive from 0 = A: -> SI = its row in rd_vols.  CF
;--- if the letter is past LASTDRIVE (SI not touched) or no volume is
;--- there.  The table only: no mount, no read.  Every other register
;--- kept.  rd_getvol starts with it, and 4408h/4409h/440Dh take it
;--- through f44_vol without the mount.
vol_row:
        cmp     al,LASTDRIVE
        jae     vr_none
        movzx   si,al
        imul    si,si,VOL_LEN
        add     si,OFFSET rd_vols
        test    byte ptr [si+VOL_FLAGS],VF_PRESENT
        jz      vr_none
        ret                             ; (TEST leaves CF clear)
vr_none:
        stc
        ret

;=====================================================================
; rd_getvol - AL = drive, 0 = A -> SI = its record, CF set if there is
;             no such letter or its medium cannot be read.
;
; A FLOPPY IS RE-MOUNTED EVERY TIME it has been left alone for two
; seconds.  There is no change-line logic here and there should not
; be: an excursion is short, one boot sector costs nothing beside being
; wrong about which disk is in the drive, and PM-DOS's own answer to
; this question took three releases.
;
; THE TWO SECONDS ARE MS-DOS'S OWN RULE for a drive with no change
; line: a diskette asked for again within two seconds of the last time
; is the same diskette, because nobody has ever swapped one faster.
; Without it every sector of a file read from A: cost three BIOS
; transfers, two of them the boot sector on track 0 with the head
; travelling there and back - and a DOS box under a floppy boot loads
; COMMAND.COM from A:, fifty-six sectors, a hundred and seventy
; transfers (2026-10-08, the floppy boot on real hardware).  The stamp
; is refreshed on every access, so a program reading steadily never
; pays for the boot sector again; the count wraps at midnight and the
; subtraction comes out huge, which is one spare mount a day.
;=====================================================================
rd_getvol:
        push    ax
        push    dx
        call    vol_row
        jc      rgv_bad
        ; A REDIRECTOR'S FOR NOW, OR BACK FROM ONE.  While the letter is
        ; somebody else's the volume is only marked: what this DOS still
        ; reads of it is the files it opened before (WIN386.EXE, for one),
        ; and their clusters have not moved.  Once the letter is this
        ; DOS's again, whatever it held of the disk is older than the
        ; disk, and goes.
        call    net_drive               ; NZ: a redirector has the letter
        jz      rgv_ours
        or      byte ptr [si+VOL_FLAGS],VF_STALE
        jmp     short rgv_held
rgv_ours:
        ; AND A PARAMETER BLOCK MARKED "NOT ACCESSED" - FFh in its access
        ; byte - is MS-DOS's own way of being told the same thing: a
        ; program that has changed a disk behind DOS's back writes it, and
        ; DOS builds the block, and its idea of the disk, again.
        call    dpb_unread
        test    byte ptr [si+VOL_FLAGS],VF_STALE
        jz      rgv_held
        call    vol_forget
rgv_held:
        test    byte ptr [si+VOL_FLAGS],VF_MOUNTED
        jz      rgv_mount
        test    byte ptr [si+VOL_FLAGS],VF_FLOPPY
        jz      rgv_ok
        push    eax                     ; a diskette: the same one if it
        push    edx                     ; was asked for two seconds ago
        call    rd_ticks
        mov     edx,eax
        sub     edx,dword ptr [si+VOL_TICK]
        cmp     edx,VOL_SAME_TICKS
        ja      rgv_older
        mov     dword ptr [si+VOL_TICK],eax
        pop     edx
        pop     eax
        jmp     short rgv_ok
rgv_older:
        pop     edx
        pop     eax
rgv_mount:
IFDEF RMDOS_MARK
        push    ax
        add     al,'A'                  ; which drive is being mounted, which
        call    rd_vmark                ; is the one thing rd_mount cannot say
        pop     ax
ENDIF
        call    rd_mount
        jc      rgv_bad
        call    dpb_fill                ; ...and the drive's parameter block
        test    byte ptr [si+VOL_FLAGS],VF_FLOPPY
        jz      rgv_ok
        push    eax
        call    rd_ticks                ; when this diskette was last seen
        mov     dword ptr [si+VOL_TICK],eax
        pop     eax
rgv_ok:
        pop     dx
        pop     ax
        clc
        ret
rgv_bad:
        pop     dx
        pop     ax
        stc
        ret

;=====================================================================
; dpb_fill - AL = a drive, SI = its volume, just mounted: the drive's
;            parameter block out of the volume record, and its access
;            byte 0, "read".  The chain and driver pointers are
;            rd_sysinit's and stay.  Every register is kept.
; dpb_unread - AL = a drive, SI = its volume: if it is mounted and its
;            block's access byte says FFh, VF_STALE.  Registers kept.
;
; WINDOWS FOR WORKGROUPS' IFSMGR.386 ASKS 32h FOR EVERY HARD DISK, and a
; drive with no parameter block is not one it will take for 32-bit file
; access; it then reads the header the block's driver pointer names, to
; see whether the drive is a Stacker or DoubleSpace volume (DOS4SRC
; has the block's shape in inc/dpb.inc).  The fields are DOS 4's and so
; sixteen bits each, which a FAT16 volume fits and FAT32 does not -
; 32h refuses a FAT32 drive, as MS-DOS 7.1's does.
;=====================================================================
dpb_fill:
        pushad
        push    es
        push    cs                      ; the blocks are this segment's since
        pop     es                      ; 1.07 (rd_dpbs, RMIMG.INC)
        movzx   di,al
        imul    di,di,RL_DPBLEN
        add     di,OFFSET rd_dpbs
        mov     es:[di+DPB_DRIVE],al
        mov     es:[di+DPB_UNIT],al
        mov     word ptr es:[di+DPB_BPS],SECSIZE
        mov     al,[si+VOL_SPC]
        dec     al
        mov     es:[di+DPB_CLMASK],al
        mov     al,[si+VOL_SPC]
        xor     cl,cl
dfl_shift:
        shr     al,1
        jz      dfl_shifted
        inc     cl
        jmp     short dfl_shift
dfl_shifted:
        mov     es:[di+DPB_CLSHIFT],cl
        mov     ax,[si+VOL_RSVD]
        mov     es:[di+DPB_RSVD],ax
        mov     al,[si+VOL_NFATS]
        mov     es:[di+DPB_NFATS],al
        mov     ax,[si+VOL_ROOTENT]
        mov     es:[di+DPB_ROOTENT],ax
        mov     eax,dword ptr [si+VOL_DATALBA]
        sub     eax,dword ptr [si+VOL_START]
        mov     es:[di+DPB_DATA],ax
        mov     eax,dword ptr [si+VOL_CLUSTERS]
        inc     eax
        mov     es:[di+DPB_MAXCL],ax
        mov     eax,dword ptr [si+VOL_SPF]
        mov     es:[di+DPB_SPF],ax
        mov     eax,dword ptr [si+VOL_ROOTLBA]
        sub     eax,dword ptr [si+VOL_START]
        mov     es:[di+DPB_DIR],ax
        mov     al,[si+VOL_MEDIA]
        mov     es:[di+DPB_MEDIA],al
        mov     byte ptr es:[di+DPB_ACCESS],0
        mov     eax,dword ptr [si+VOL_FREEHINT]
        mov     es:[di+DPB_FREEHINT],ax
        mov     word ptr es:[di+DPB_FREE],0FFFFh
        pop     es
        popad
        ret

dpb_unread:
        test    byte ptr [si+VOL_FLAGS],VF_MOUNTED
        jz      dur_out
        push    di
        movzx   di,al
        imul    di,di,RL_DPBLEN
        cmp     byte ptr cs:[rd_dpbs + di + DPB_ACCESS],0FFh
        pop     di
        jne     dur_out
        or      byte ptr [si+VOL_FLAGS],VF_STALE
dur_out:
        ret

;=====================================================================
; rd_dskhdr - the block driver every parameter block names.  There is
; no block driver in RMDOS: its disks are the BIOS's, read in
; RMDISK.INC itself.  But DOS's blocks always name one - IO.SYS's - and
; what reads a block reads the header too (IFSMGR, above), so this is a
; header, with a unit for each drive.  A request made through it is
; answered "unknown command", done, rather than left for its caller to
; wait on.
;=====================================================================
rd_dskhdr   dd  0FFFFFFFFh              ; in no chain
            dw  0842h                   ; block; 32-bit sectors, generic
                                        ; IOCTL, open and close
            dw  OFFSET dsk_strat
            dw  OFFSET dsk_intr
            db  LASTDRIVE               ; the units
            db  'RMDISK '
dsk_req     dd  0

dsk_strat:
        mov     word ptr cs:[dsk_req],bx
        mov     word ptr cs:[dsk_req+2],es
        retf
dsk_intr:
        push    ds
        push    bx
        lds     bx,dword ptr cs:[dsk_req]
        mov     word ptr [bx+3],8103h   ; error, done, unknown command
        pop     bx
        pop     ds
        retf

;=====================================================================
; 1Fh / 32h - a drive's parameter block: 1Fh the current drive's, 32h
;             the one in DL (0 = the current one).  -> AL = 0 and DS:BX
;             = the block, mounted and filled in now; AL = FFh for a
;             drive that is not there, cannot be read, is a redirector's
;             (as DOS answers one: DOS4SRC dos/misc.asm, $GET_DPB), or
;             is FAT32.  No carry either way.
;=====================================================================
fn1F:
        xor     al,al
        jmp     short f32_which
fn32:
        mov     al,byte ptr [bp+F_DX]
f32_which:
        call    drv_arg
        call    net_drive
        jnz     f32_none
        call    rd_getvol               ; mounted, and the block filled
        jc      f32_none
        cmp     byte ptr [si+VOL_FATTYPE],32
        je      f32_none
        movzx   bx,al
        imul    bx,bx,RL_DPBLEN
        add     bx,OFFSET rd_dpbs
        mov     [bp+F_BX],bx
        mov     [bp+F_DS],cs
        jmp     i21_ok0
f32_none:
        jmp     i21_okff

;=====================================================================
; vol_forget - SI = a volume that another file system may have written
;              behind this DOS's back (VF_STALE).  The FAT window and the
;              directory sector, if they are this volume's, are written
;              if this DOS changed them and then let go of; the sector
;              cache drops the disk; and the volume is unmounted, so
;              rd_getvol reads its boot sector again.  Registers kept.
;
; WINDOWS FOR WORKGROUPS' VFAT is the other file system.  With 32-bit
; file access on, IFSMGR.386 takes a hard disk's letter (RMNET.INC) and
; VFAT writes its FAT and directories straight through the disk driver
; in protected mode; when Windows ends the letter comes back, and every
; sector this DOS still held of that disk is the one from before.
; Writing what was dirty first, rather than throwing it away, is for
; the one case where this is reached in the middle of a call (a file of
; this DOS's own being written when the mark arrived): there the buffer
; is this DOS's newest copy and the write is owed.
;=====================================================================
vol_forget:
        push    ax
        mov     word ptr [rd_growsft],0 ; sft_grow's end of chain: not known now
        cmp     si,[rd_fatvol]
        jne     vfg_dir
        call    fat_flush
        call    fat_forget              ; (RMFILE.INC)
vfg_dir:
        cmp     si,[rd_dirvol]
        jne     vfg_cache
        call    dir_flush
        call    dir_forget
vfg_cache:
        mov     al,[si+VOL_BIOS]
        call    cm_dropdrive
        and     byte ptr [si+VOL_FLAGS],NOT (VF_STALE OR VF_MOUNTED) AND 0FFh
        pop     ax
        ret

;=====================================================================
; rd_mount - SI = a volume record with BIOS and START filled in.  Read
;            its boot sector and work out the rest.  Every register is
;            kept, all thirty-two bits of it.
;
; ALL THIRTY-TWO BITS, BECAUSE A DISKETTE IS MOUNTED IN THE MIDDLE OF A
; READ.  rd_getvol mounts a diskette every time it is asked for one,
; and file_io and sft_clus ask in the middle of a transfer, holding a
; file position in EAX and the bytes still to move in ECX.  This used
; to save them with PUSHA, which keeps sixteen bits, and then worked in
; EAX, ECX and EDX: the top half of the position came back as nought
; and every file on a diskette wrapped at 64K - the sector at 64K was
; read from the sector at 0, and a write past 64K went over the start
; of the file.  A hard disk is mounted once, at its first use, and
; never showed it.
;=====================================================================
rd_mount:
        pushad
        push    es
        mov     word ptr [rd_growsft],0 ; sft_grow's end of chain: not known now

        ; A DRIVER'S UNIT HAS NO BIOS TO ASK.  The geometry below is the
        ; CHS path's, which its sectors do not take (rd_drvraw).  A
        ; memory unit's size and address come first, since reading its
        ; boot sector needs them.
        test    byte ptr [si+VOL_FLAGS],VF_DRIVER
        jz      rm_notdrv
        cmp     byte ptr [si+VOL_UNIT],VU_IMG   ; an image's slot, and the
        jne     rm_notimg                       ; host under it (RMIMG.INC)
        call    rd_imgdesc
        jc      rm_fail
        jmp     rm_geodef
rm_notimg:
        cmp     byte ptr [si+VOL_UNIT],VU_MEM
        jne     rm_geodef
        call    rd_memdesc
        jc      rm_fail
        jmp     rm_geodef
rm_notdrv:

        ; Do the extensions exist on this drive?  Asked once per mount
        ; rather than once per read, and asked of the BIOS rather than
        ; guessed from the drive number: a machine old enough to want
        ; RMDOS is old enough to have a BIOS that says no.
        and     byte ptr [si+VOL_FLAGS],NOT VF_LBA
        mov     ah,41h
        mov     bx,55AAh
        mov     dl,[si+VOL_BIOS]
        push    si
        int     13h
        pop     si
        jc      rm_nolba
        cmp     bx,0AA55h
        jne     rm_nolba
        test    cl,1                            ; packet access
        jz      rm_nolba
        or      byte ptr [si+VOL_FLAGS],VF_LBA
rm_nolba:

        ; The geometry the CHS path needs, from the BIOS rather than
        ; from the BPB: a partition's BPB records the geometry of the
        ; disk it was FORMATTED on, and an image moved between machines
        ; carries the old one.  A diskette is the other way about, and
        ; its boot sector is believed once it has been read (below).
        mov     ah,08h
        mov     dl,[si+VOL_BIOS]
        push    si
        xor     di,di
        mov     es,di
        int     13h
        pop     si
        jc      rm_geodef
        movzx   ax,cl
        and     ax,3Fh
        or      ax,ax
        jz      rm_geodef
        mov     [si+VOL_SPT],ax
        movzx   ax,dh
        inc     ax
        mov     [si+VOL_HEADS],ax
        jmp     short rm_geook
rm_geodef:
        mov     word ptr [si+VOL_SPT],18        ; a 1.44M floppy, the only
        mov     word ptr [si+VOL_HEADS],2       ; thing worth guessing
rm_geook:

        mov     ax,cs
        mov     es,ax
        mov     bx,OFFSET rd_bootbuf
        mov     eax,dword ptr [si+VOL_START]
        mov     cx,1
        call    rd_rdsec
        jc      rm_fail
IFDEF RMDOS_MARK
        mov     al,'R'                  ; the boot sector came off the disk
        call    rd_vmark
ENDIF

        mov     di,OFFSET rd_bootbuf
        cmp     word ptr [di+0Bh],SECSIZE
        jne     rm_fail                         ; not 512, and everything
                                                ; below assumes 512
        mov     al,[di+0Dh]
        or      al,al
        jz      rm_fail
        mov     [si+VOL_SPC],al
        mov     ax,[di+0Eh]
        or      ax,ax
        jz      rm_fail
        mov     [si+VOL_RSVD],ax
        mov     al,[di+10h]
        mov     [si+VOL_NFATS],al
        mov     ax,[di+11h]
        mov     [si+VOL_ROOTENT],ax
        mov     al,[di+15h]
        mov     [si+VOL_MEDIA],al

        movzx   eax,word ptr [di+16h]           ; sectors per FAT
        or      eax,eax
        jnz     rm_spf
        mov     eax,dword ptr [di+24h]
rm_spf:
        mov     dword ptr [si+VOL_SPF],eax

        movzx   eax,word ptr [di+13h]           ; total sectors
        or      eax,eax
        jnz     rm_tot
        mov     eax,dword ptr [di+20h]
rm_tot:
        mov     dword ptr [si+VOL_TOTSEC],eax

        ; A DISKETTE'S GEOMETRY IS THE DISK'S, NOT THE DRIVE'S.  AH=08h
        ; above describes the drive: eighteen sectors a track for a
        ; 1.44M drive whatever is in it, so a 720K disk was read from
        ; the wrong sector from logical sector 9 onwards - a sector the
        ; track does not have, or one on the wrong track.  The boot
        ; sector says what the disk is, and is believed when its three
        ; figures agree: so many sectors a track, on one or two sides,
        ; making a whole number of tracks between 40 and 84.  The kernel
        ; has done the same since fm_layout learned it (FAT.INC).  The
        ; boot sector itself is sector 1 of track 0 under any geometry.
        test    byte ptr [si+VOL_FLAGS],VF_FLOPPY
        jz      rm_fgdone
        push    eax
        push    bx
        mov     cx,word ptr [di+18h]            ; sectors a track
        mov     bx,word ptr [di+1Ah]            ; sides
        or      cx,cx
        jz      rm_fgkeep
        cmp     cx,63                           ; all CHS has room for
        ja      rm_fgkeep
        or      bx,bx
        jz      rm_fgkeep
        cmp     bx,2
        ja      rm_fgkeep
        mov     ax,cx
        mul     bl                              ; AX = sectors a cylinder
        movzx   ecx,ax
        mov     eax,dword ptr [si+VOL_TOTSEC]
        xor     edx,edx
        div     ecx                             ; EAX = cylinders
        or      edx,edx
        jnz     rm_fgkeep                       ; not a whole number of them
        cmp     eax,40
        jb      rm_fgkeep
        cmp     eax,84
        ja      rm_fgkeep
        mov     ax,word ptr [di+18h]
        mov     [si+VOL_SPT],ax
        mov     [si+VOL_HEADS],bx
rm_fgkeep:
        pop     bx
        pop     eax
rm_fgdone:

        mov     eax,dword ptr [di+2Ch]          ; FAT32's root cluster
        mov     dword ptr [si+VOL_ROOTCLUS],eax

        movzx   eax,word ptr [si+VOL_RSVD]      ; FAT one, absolute
        add     eax,dword ptr [si+VOL_START]
        mov     dword ptr [si+VOL_FATLBA],eax

        movzx   ecx,byte ptr [si+VOL_NFATS]     ; the root, absolute
        mov     eax,dword ptr [si+VOL_SPF]
        mul     ecx
        add     eax,dword ptr [si+VOL_FATLBA]
        mov     dword ptr [si+VOL_ROOTLBA],eax

        movzx   ecx,word ptr [si+VOL_ROOTENT]   ; and where data begins
        shl     ecx,5
        add     ecx,SECSIZE - 1
        shr     ecx,9
        add     eax,ecx
        mov     dword ptr [si+VOL_DATALBA],eax

        mov     eax,dword ptr [si+VOL_TOTSEC]   ; how many data clusters
        add     eax,dword ptr [si+VOL_START]
        sub     eax,dword ptr [si+VOL_DATALBA]
        jbe     rm_fail
        movzx   ecx,byte ptr [si+VOL_SPC]
        xor     edx,edx
        div     ecx
        mov     dword ptr [si+VOL_CLUSTERS],eax

        ; THE COUNT DECIDES, NOT THE LABEL.  The string at offset 36h
        ; says "FAT16   " on volumes that are FAT12 and the other way
        ; about; the cluster count is the definition and always was.
        mov     byte ptr [si+VOL_FATTYPE],12
        cmp     eax,4085
        jb      rm_typed
        mov     byte ptr [si+VOL_FATTYPE],16
        cmp     eax,65525
        jb      rm_typed
        mov     byte ptr [si+VOL_FATTYPE],32
rm_typed:
IFDEF RMDOS_MARK
        mov     al,'M'                  ; ...and the BPB behind it made sense
        call    rd_vmark
ENDIF
        mov     dword ptr [si+VOL_FREEHINT],2
        or      byte ptr [si+VOL_FLAGS],VF_MOUNTED
        pop     es
        popad
        clc
        ret
rm_fail:
IFDEF RMDOS_MARK
        mov     al,'X'
        call    rd_vmark
        mov     ax,word ptr [si+VOL_START]      ; the sector we asked for...
        call    rd_vhex
        mov     ax,word ptr [rd_bootbuf+0Bh]    ; ...and the bytes per sector
        call    rd_vhex                         ; in whatever came back
        mov     ax,word ptr [rd_bootbuf]        ; and its first two bytes
        call    rd_vhex
ENDIF
        and     byte ptr [si+VOL_FLAGS],NOT VF_MOUNTED
        pop     es
        popad
        stc
        ret

;--- rd_volset - SI = a volume record -> what rd_raw reads of one:
;--- rd_bios, rd_spt, rd_heads, rd_vflags, rd_dhdr, rd_dunit,
;--- rd_dmedia, rd_msecs and rd_mbase.  EDX lost, flags kept.  rd_xfer
;--- and RMIMG.INC's rir_onhost both set them here, so a field added
;--- for one is there for the other.
rd_volset:
        mov     dl,[si+VOL_BIOS]
        mov     [rd_bios],dl
        mov     dx,[si+VOL_SPT]
        mov     [rd_spt],dx
        mov     dx,[si+VOL_HEADS]
        mov     [rd_heads],dx
        mov     dl,[si+VOL_FLAGS]
        mov     [rd_vflags],dl
        mov     edx,dword ptr [si+VOL_DRVHDR]   ; a driver's: the header,
        mov     dword ptr [rd_dhdr],edx         ; the unit and the media
        mov     dl,[si+VOL_UNIT]                ; byte its packets carry
        mov     [rd_dunit],dl
        mov     dl,[si+VOL_MEDIA]
        mov     [rd_dmedia],dl
        mov     edx,dword ptr [si+VOL_MSECS]    ; and a memory unit's size
        mov     dword ptr [rd_msecs],edx        ; and place
        mov     edx,dword ptr [si+VOL_MBASE]
        mov     dword ptr [rd_mbase],edx
        ret

;=====================================================================
; rd_rdsec / rd_wrsec - EAX = absolute LBA, CX = sectors, ES:BX = the
;                       buffer, SI = the volume record.  CF on error.
;
; Both go through one routine because the only difference is two
; opcodes, and two copies of the CHS arithmetic is how the write path
; ends up being the one that was never tested.
;
; THE CACHE SITS HERE, between the request and the BIOS: cm_xfer
; (RMCACHE.INC) answers what it holds, reads ahead for what it does
; not, and calls rd_raw for the transfers that have to happen.  Every
; sector RMDOS moves comes through this one door - the FAT window, the
; directory sector, file data, INT 25h/26h, a boot sector being
; mounted - which is what makes a cache under it coherent.
;=====================================================================
rd_rdsec:
        push    dx
        mov     dl,0
        jmp     short rd_xfer
rd_wrsec:
        push    dx
        mov     dl,1
rd_xfer:
        pushad
rx_setup:
        mov     [rd_rw],dl
        call    rd_volset
        movzx   ecx,cx
        mov     byte ptr [rd_xcode],CERR_GENERAL        ; unless told better
IFDEF RMDOS_E9
        call    e9_disk                 ; the request, on port E9h
ENDIF
        call    cm_xfer
        jc      rx_fail
rx_ok:
IFDEF RMDOS_E9
        mov     al,[cmv_last]           ; H hit, M miss, W write, . raw
        out     0E9h,al
        mov     al,'+'
        call    e9_diskend
ENDIF
        popad
        pop     dx
        clc
        ret

        ; A TRANSFER THAT FAILED IS THE PROGRAM'S TO DECIDE ABOUT, through
        ; its INT 24h - rd_crit.  Writes since 2026-11-19: until then a
        ; delete, a rename or a new file on a write-protected disk
        ; answered "done" and changed nothing, because the directory and
        ; FAT flushes dropped the carry.  READS SINCE 2026-12-01, as
        ; MS-DOS asks about them - "Not ready reading drive A" - where
        ; they were reported to the caller without a word: an open on an
        ; empty diskette drive answered 3 and the handler was never asked
        ; (F24, NOTES 2026-12-01).  A failed read-ahead never gets here:
        ; the cache asks again for only what was wanted (cm_readmiss).
rx_fail:
        call    rd_crit                 ; -> AL: 1 retry, 3 fail
        cmp     al,CRA_RETRY
        jb      rx_ok                   ; (0, ignore: never offered today)
        ja      rx_dead
        mov     bx,sp                   ; retry: the request again, exactly
        mov     eax,ss:[bx+28]          ; as it was handed in - the PUSHAD
        mov     ecx,ss:[bx+24]          ; above holds it
        mov     edx,ss:[bx+20]
        mov     esi,ss:[bx+4]
        mov     ebx,ss:[bx+16]
        jmp     rx_setup
rx_dead:
IFDEF RMDOS_E9
        mov     al,'-'
        call    e9_diskend
ENDIF
        popad
        pop     dx
        stc
        ret

;=====================================================================
; rd_crit - a read or a write failed ([rd_rw]): ask the program's INT
;           24h what to do, the way MS-DOS asks it (DOS4SRC
;           dos/ctrlc.asm, HardErr), and say what it answered.  SI =
;           the volume, EAX = the transfer's first sector, [rd_xcode] =
;           the INT 24h code for what went wrong.  -> AL = CRA_RETRY or
;           CRA_FAIL; everything else kept.
;
; WHAT THE HANDLER IS GIVEN, AS DOS GIVES IT:
;   AH  bit 0 a write; bits 1-2 where - 0 the boot area, 1 the FAT,
;       2 the directory, 3 the data; and the answers allowed: Fail (08h)
;       and Retry (10h).  Not Ignore - the kernel does not offer it for
;       a disk either, and ignoring a write that did not happen is the
;       very answer "done" this exists to stop giving
;   AL  the drive, A: = 0
;   DI  the reason: 0 write-protected, 2 not ready, 0Ch general failure
;       and the rest of DOS's list
;   BP:SI the device's header: a loaded driver's own, or rd_blkdev for
;       a disk the BIOS reaches
;
; ON THE CALLER'S OWN STACK, with MS-DOS's frame on it: the caller's
; AX, BX, CX, DX, SI, DI, BP, DS and ES, AX lowest, and its INT 21h
; return above them.  Handlers rely on that shape - the C library's
; _hardretn drops its own frame and those nine words and IRETs through
; the return, straight back into the program (the kernel's crit_guest
; says more).  One that does never comes back here; the next DOS call
; that is not a console call or 59h finds rd_errmode still set and puts
; the abandoned call's stack, depth and critical section back
; (crit_abandon), as MS-DOS's dispatcher does with INT 2Ah AH=82h.
;
; NOT ASKED, AND FAILED AT ONCE: a write outside any DOS call, INT 26h's
; (absolute I/O has always reported to its caller, which SYS and FORMAT
; want), any write while a handler is already running, and every write
; after the first refusal in a call - one question per call, not one
; per sector the call goes on to try.
;
; RMDOS's CRITICAL SECTION IS HELD THROUGH THE QUESTION.  The buffers a
; retry writes from are one copy for every VM; letting another machine
; into this DOS while the user decides would let it overwrite them.  A
; handler must keep to the console and 59h, as DOS has always said.
;=====================================================================
rd_crit:
        cmp     byte ptr [rd_noi24],0
        jne     rcr_quiet
        cmp     byte ptr [rd_indos],0
        je      rcr_quiet
        cmp     byte ptr [rd_errmode],0
        jne     rcr_quiet
        test    byte ptr [rd_cerr],RCE_FAILED OR RCE_QUIET
        jnz     rcr_quiet
        push    ebx
        push    ecx
        push    edx
        push    esi
        push    edi
        push    ebp
        push    ds
        push    es
        push    fs

        ; AH: what was being read or written, and what the answer may be
        call    cr24_area                 ; -> CL
        mov     ah,cl
        shl     ah,1
        or      ah,CEA_FAIL OR CEA_RETRY
        cmp     byte ptr [rd_rw],0
        je      rcr_read
        or      ah,CEA_WRITE
rcr_read:
        mov     [cr24_ah],ah

        ; AL: the drive - the volume's place in rd_vols
        mov     ax,si
        sub     ax,OFFSET rd_vols
        xor     dx,dx
        mov     cx,VOL_LEN
        div     cx
        mov     [cr24_drv],al

        ; BP:SI: a loaded driver's header, or ours
        mov     word ptr [cr24_hdr],OFFSET rd_blkdev
        mov     word ptr [cr24_hdr+2],cs
        test    byte ptr [si+VOL_FLAGS],VF_DRIVER
        jz      rcr_hdr
        mov     edx,dword ptr [si+VOL_DRVHDR]
        or      edx,edx
        jz      rcr_hdr                 ; the bridge's and a RAM disk's have none
        mov     dword ptr [cr24_hdr],edx
rcr_hdr:

        ; THE FRAME, under the caller's own pushes - or under us, when no
        ; stack slot was free and this call is running on the caller's
        ; stack already (i21_stacked)
        mov     fs,[rd_frss]
        mov     bx,[rd_frame]
        mov     ax,fs:[bx+F_SLOT]       ; kept now: a handler that never
        mov     [rd_c24slot],ax         ; comes back may write over it
        mov     es,fs:[bx+F_OWNSEG]
        mov     di,fs:[bx+F_OWNOFF]     ; ES:DI -> the caller's registers
        mov     dx,di
        mov     ax,ss
        mov     cx,es
        cmp     ax,cx
        jne     rcr_place
        mov     ax,sp
        cmp     ax,dx
        jae     rcr_place
        mov     dx,ax
        sub     dx,16                   ; clear of what is in use here
rcr_place:
        sub     dx,RC_FRAME
        push    es                      ; FS:SI = the caller's registers,
        pop     fs                      ; ES:DI = MS-DOS's frame for them
        mov     si,di                   ; (frm_todos, RMNET.INC)
        mov     di,dx
        call    frm_todos
        mov     bx,dx
        mov     ax,es:[bx+UE_DS]
        mov     [cr24_ds],ax
        mov     ax,es:[bx+UE_ES]
        mov     [cr24_es],ax
        mov     [cr24_ss],es
        mov     [cr24_sp],bx

        ; DOS IS OUT OF THE CALL while the handler runs, as MS-DOS is:
        ; InDOS down (the handler may not come back), the error mode up -
        ; both published, because a call the handler makes reads them
        ; back out of the SDA (sda_pull)
        dec     byte ptr [rd_indos]
        mov     byte ptr [rd_errmode],1
        call    sda_sync
        mov     [rd_c24ss],ss
        mov     [rd_c24sp],sp

        mov     ah,[cr24_ah]
        mov     al,[cr24_drv]
        movzx   di,byte ptr [rd_xcode]
        mov     si,word ptr [cr24_hdr]
        mov     bp,word ptr [cr24_hdr+2]
        mov     es,[cr24_es]
        cli
        mov     ss,[cr24_ss]
        mov     sp,[cr24_sp]
        mov     ds,cs:[cr24_ds]
        sti
        int     24h
        cli
        mov     ss,cs:[rd_c24ss]
        mov     sp,cs:[rd_c24sp]
        sti
        push    cs
        pop     ds
        mov     byte ptr [rd_errmode],0
        inc     byte ptr [rd_indos]
        call    sda_sync

        ; THE ANSWER.  Anything past Fail is Abort, as DOS takes it; an
        ; answer that was not offered is Fail, as DOS makes it.
        cmp     al,CRA_FAIL
        jbe     rcr_known
        mov     al,CRA_ABORT
rcr_known:
        cmp     al,CRA_RETRY
        je      rcr_out
        cmp     al,CRA_ABORT
        jne     rcr_fail
        or      byte ptr [rd_cerr],RCE_ABORT
rcr_fail:
        or      byte ptr [rd_cerr],RCE_FAILED
        mov     al,CRA_FAIL
rcr_out:
        pop     fs
        pop     es
        pop     ds
        pop     ebp
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        pop     ebx
        ret
rcr_quiet:
        mov     al,CRA_FAIL
        ret

;--- cr24_area - CL = where the sector EAX of the volume SI lies: 0 the
;--- boot area, 1 the FAT, 2 a FAT12/16 root, 3 the data.  A FAT32 root
;--- is a cluster chain in the data area, and that is what it is called.
cr24_area:
        xor     cl,cl
        cmp     eax,dword ptr [si+VOL_FATLBA]
        jb      rca_out
        mov     cl,3
        cmp     eax,dword ptr [si+VOL_DATALBA]
        jae     rca_out
        mov     cl,1
        cmp     byte ptr [si+VOL_FATTYPE],32
        je      rca_out
        cmp     eax,dword ptr [si+VOL_ROOTLBA]
        jb      rca_out
        mov     cl,2
rca_out:
        ret

;--- rd_blkdev - BP:SI for a disk the BIOS reaches.  A handler looks at
;--- bit 15 of the attribute (clear: a block device) and the error
;--- code; nothing calls through it, but its two entries are a RETF.
rd_blkdev   dd  -1
            dw  0000h
            dw  OFFSET rd_devnop
            dw  OFFSET rd_devnop
            db  LASTDRIVE, 7 dup(0)
rd_devnop:
        retf

cr24_ah       db  0
cr24_drv      db  0
cr24_hdr      dd  0
cr24_ds       dw  0
cr24_es       dw  0
cr24_ss       dw  0
cr24_sp       dw  0

;=====================================================================
; rd_norm - ES:BX made the same address with BX below 16, so that a
;           run's bytes never carry BX past 64K; EDX = the whole
;           sectors before the next 64K line in memory, held to ECX and
;           to 127 - and 1, with CF set, when the first sector itself
;           straddles the line.  EAX and ECX kept.
;
; IN SIXTEEN BITS, and the same answer as through a flat address for
; every ES:BX, segment FFFFh included: ES + BX/16 wraps as the flat
; address's paragraph does, and (ES shl 4) + BX is the flat address's
; low word because ES shl 4 has its low four bits clear.  rd_raw,
; rd_drvraw (RMDEV.INC) and rd_usbraw (RMUSB.INC) each had this
; written out through EAX.
;=====================================================================
rd_norm:
        push    eax
        mov     dx,bx
        shr     dx,4
        mov     ax,es
        add     ax,dx
        mov     es,ax
        and     bx,0Fh
        shl     ax,4                    ; the address's low word,
        add     ax,bx                   ; (ES shl 4) + BX
        movzx   edx,ax
        neg     edx
        add     edx,10000h              ; bytes to the line
        shr     edx,9                   ; ...as whole sectors
        jnz     rnm_fit
        inc     edx                     ; the first one straddles it
        pop     eax
        stc
        ret
rnm_fit:
        cmp     edx,ecx
        jbe     rnm_cap
        mov     edx,ecx
rnm_cap:
        cmp     edx,127
        jbe     rnm_out
        mov     edx,127
rnm_out:
        pop     eax
        clc
        ret

;=====================================================================
; rd_raw - the BIOS transfer itself: EAX = absolute LBA, ECX = sectors,
;          ES:BX = the buffer, [rd_rw] and the rd_* copies of the
;          volume already set by rd_xfer.  CF on error.  Every
;          register kept, ES INCLUDED: the run arithmetic below
;          renormalises ES:BX as it goes, and a caller that hands
;          over its own buffer gets its own segment back.
;
; AS MANY SECTORS A CALL AS THE BIOS WILL TAKE.  Until v0.63 this made
; one call per sector - simpler, and on a path that ran for seconds it
; did not matter.  It matters now: a Windows start-up is thousands of
; these, and under WIN386 every INT 13h is a trip through the monitor
; whatever it carries.  A run is cut at the end of the track on the
; CHS path, at a 64K boundary in memory on both, and at 127 sectors,
; the smallest limit any BIOS is known to have.
;
;--- THE SECTOR THAT ITSELF STRADDLES A 64K BOUNDARY GOES THROUGH A
;--- BUFFER.  The diskette BIOS moves its data by DMA, and the DMA
;--- controller cannot carry one transfer across a 64K page: the BIOS
;--- checks first, answers 09h and moves nothing.  Until v0.63 such a
;--- sector went alone, as if alone were enough - and for every
;--- transfer that ever happened it was, because the callers' buffers
;--- (RMDOS reads whole sectors straight into them) had never
;--- straddled a page.  Then WIN386 started a DOS box under a floppy
;--- boot, whose COMSPEC was A:\COMMAND.COM: one sector of it landed
;--- across a page, the BIOS said 09h, the reset and retry said it
;--- again, and the box said "Cannot start application" (2026-10-08,
;--- the floppy boot on real hardware).  rd_bounce is two sectors
;--- long so that one half of it is within a page wherever RMDOS was
;--- loaded; a straddler is read into that half and copied out, or
;--- copied in and written from it.  A hard disk's BIOS reads by port
;--- I/O and would not care, but one sector through a buffer costs
;--- nothing, and one rule is one rule.
;
;--- CHS FIRST, AND THE PACKET ONLY WHERE CHS CANNOT REACH.
;
; The extended calls are the modern ones and they are the ones that do
; not work here.  AH=42h against this BIOS RETURNS SUCCESS AND MOVES
; NOTHING: the boot sector read came back with carry clear, AH zero,
; and a buffer still full of the zeroes it was assembled with, so the
; volume failed to mount on a BPB that had never been read.  A failure
; with no symptom is the worst kind, and this is the second time this
; tree has met this exact one - RMDBG.INC gave up on AH=43h for the
; same reason and left a note saying so, and this routine never got
; the message.
;
; So the packet is the FALLBACK, reached only when the cylinder will
; not fit in ten bits.  CHS reaches 1024 x 256 x 63 sectors, which is
; eight gigabytes; a machine that runs Windows 3.1 does not have one,
; and if it ever does, the path that cannot be tested here is at least
; not the path everything depends on.
;=====================================================================
rd_raw:
        test    byte ptr [rd_vflags],VF_DRIVER
        jz      rdr_bios
        cmp     byte ptr [rd_dunit],VU_USB  ; the USB-bridge sentinel (rd_volinit)
        je      rd_usbraw               ; RMUSB.INC - sectors through the bridge
        cmp     byte ptr [rd_dunit],VU_MEM
        je      rd_memraw               ; below - a RAM disk's, out of memory
        cmp     byte ptr [rd_dunit],VU_IMG
        je      rd_imgraw               ; RMIMG.INC - a MOUNTed image's
        jmp     rd_drvraw               ; RMDEV.INC - a real driver's packets
rdr_bios:
        push    es
        pushad
rdr_one:
        or      ecx,ecx
        jz      rdr_ok
        mov     byte ptr [rd_retry],0
        mov     byte ptr [rd_bounced],0

        ; ES:BX with BX below 16, and how many sectors fit before the
        ; next 64K boundary in memory
        call    rd_norm                 ; -> EDX
        jnc     rdr_bound
        mov     byte ptr [rd_bounced],1 ; the first one straddles it: alone,
rdr_bound:                              ; and through rd_bounce
        mov     [rd_run],edx
        cmp     byte ptr [rd_bounced],0
        je      rdr_try
        mov     [rd_ubx],bx             ; the straddler: the caller's ES:BX
        mov     [rd_ues],es             ; kept, the BIOS given rd_bounce
        call    rd_bncsel               ; -> ES:BX = the half within a page
        cmp     byte ptr [rd_rw],0
        je      rdr_try
        call    rd_bncin                ; a write: the sector into it first

rdr_try:
        push    eax
        push    ecx
        xor     edx,edx
        movzx   ecx,word ptr [rd_spt]
        div     ecx                     ; EAX = track, EDX = sector - 1
        sub     ecx,edx                 ; sectors left on the track
        cmp     ecx,dword ptr [rd_run]
        jae     rdr_track
        mov     [rd_run],ecx            ; the run ends with the track
rdr_track:
        inc     dl
        mov     [rd_sec],dl
        xor     edx,edx
        movzx   ecx,word ptr [rd_heads]
        div     ecx                     ; EAX = cylinder, EDX = head
        mov     [rd_head],dl
        cmp     eax,1023
        ja      rdr_chsbad
        mov     ch,al
        mov     cl,ah
        shl     cl,6
        or      cl,[rd_sec]
        mov     dh,[rd_head]
        mov     dl,[rd_bios]
        mov     ah,02h
        cmp     byte ptr [rd_rw],0
        je      rdr_chsgo
        mov     ah,03h
rdr_chsgo:
        mov     al,byte ptr [rd_run]
        push    si
        int     13h
        mov     [rd_bstat],ah           ; the BIOS's reason, before the pops
        pop     si
        pop     ecx
        pop     eax
        jnc     rdr_next
        jmp     short rdr_err
rdr_chsbad:
        pop     ecx
        pop     eax
        test    byte ptr [rd_vflags],VF_LBA
        jz      rdr_dead                 ; past the tenth bit, and no packet
        mov     word ptr [rd_dap+0],0010h
        mov     dx,word ptr [rd_run]
        mov     word ptr [rd_dap+2],dx
        mov     word ptr [rd_dap+4],bx
        mov     word ptr [rd_dap+6],es
        mov     dword ptr [rd_dap+8],eax
        mov     dword ptr [rd_dap+12],0
        push    eax
        push    ecx
        push    si
        mov     ah,42h
        cmp     byte ptr [rd_rw],0
        je      rdr_lbago
        mov     ax,4300h                ; write, no verify
rdr_lbago:
        mov     dl,[rd_bios]
        mov     si,OFFSET rd_dap
        int     13h
        mov     [rd_bstat],ah
        pop     si
        pop     ecx
        pop     eax
        jnc     rdr_next

;--- ONE RETRY, AND IT IS A RESET.  A floppy that has not been touched
;--- for a while answers the first seek with an error and the second
;--- correctly, which is why every DOS ever written does this and why
;--- leaving it out looks exactly like a bad disk.
rdr_err:
IFDEF RMDOS_E9
        call    e9_diskerr              ; " e=XX", the BIOS's AH
ENDIF
        call    rd_bmap                 ; the reason, as INT 24h names it
        cmp     byte ptr [rd_retry],0
        jne     rdr_dead
        mov     byte ptr [rd_retry],1
        push    eax
        push    ecx
        push    si
        xor     ah,ah
        mov     dl,[rd_bios]
        int     13h
        pop     si
        pop     ecx
        pop     eax
        jmp     rdr_try

rdr_next:
        cmp     byte ptr [rd_bounced],0
        je      rdr_next2
        cmp     byte ptr [rd_rw],0
        jne     rdr_unbnc
        call    rd_bncout               ; a read: the sector out to the caller
rdr_unbnc:
        mov     bx,[rd_ubx]             ; and the run goes on from the
        mov     es,[rd_ues]             ; caller's address
rdr_next2:
        mov     edx,[rd_run]
        add     eax,edx
        sub     ecx,edx
        shl     dx,9                    ; at most 127 sectors, and BX < 16
        add     bx,dx
        jmp     rdr_one
rdr_ok:
        popad
        pop     es
        clc
        ret
rdr_dead:
        popad
        pop     es
        stc
        ret

;--- rd_bmap - [rd_xcode] = the INT 24h code for the BIOS status in
;--- [rd_bstat], by the kernel's own table (CRITERR.INC, crit_tbl), so
;--- that a disk error has the same name under Windows as at the
;--- prompt.  Anything not in it is a general failure.  Everything kept,
;--- the flags included.
rd_bmap:
        pushf
        push    ax
        push    cx
        push    si
        mov     al,[rd_bstat]
        mov     si,OFFSET rd_btbl
        mov     cx,RD_BTBL_LEN
rbm_lp:
        cmp     al,[si]
        je      rbm_hit
        add     si,2
        loop    rbm_lp
        mov     byte ptr [rd_xcode],CERR_GENERAL
        jmp     short rbm_out
rbm_hit:
        mov     al,[si+1]
        mov     [rd_xcode],al
rbm_out:
        pop     si
        pop     cx
        pop     ax
        popf
        ret

rd_btbl     db  03h, CERR_WRPROT        ; write-protected
            db  80h, CERR_NOTREADY      ; time-out: nothing answered
            db  0FFh,CERR_NOTREADY      ; no such unit (a floppy: empty)
            db  31h, CERR_NOTREADY      ; no media in the drive
            db  06h, CERR_NOTREADY      ; media changed
            db  10h, CERR_DATA          ; CRC error
            db  40h, CERR_SEEK          ; seek failed
            db  02h, CERR_SECTOR        ; address mark missing
            db  04h, CERR_SECTOR        ; sector not found
            db  01h, CERR_CMD           ; the controller refused it
RD_BTBL_LEN EQU     10
IF ($ - rd_btbl) - RD_BTBL_LEN * 2
.ERR    ; RD_BTBL_LEN no longer matches the table
ENDIF
rd_bstat    db  0                       ; the BIOS's status, last failure

;--- rd_bncsel - ES:BX = the half of rd_bounce that lies within one 64K
;--- page.  The buffer is two sectors long and RMDOS is anywhere, so
;--- the first half may straddle a page; the second then begins less
;--- than a sector past it and cannot.
;--- EAX IS THE SECTOR and is kept: the first build of this clobbered
;--- it with the flat address, and the BIOS was then asked for cylinder
;--- 1023 of a diskette - the straddling sector still failed, with a
;--- different error, and a night went on the wrong question.
rd_bncsel:
        push    eax
        mov     ax,cs
        mov     es,ax
        movzx   eax,ax
        shl     eax,4
        add     eax,OFFSET rd_bounce    ; the first half, as a flat address
        mov     bx,OFFSET rd_bounce
        and     eax,0FFFFh
        cmp     eax,10000h - SECSIZE
        jbe     rdb_sel
        add     bx,SECSIZE
rdb_sel:
        pop     eax
        ret

;--- rd_bncin - the caller's sector (rd_ues:rd_ubx) into the bounce half
;--- at ES:BX; rd_bncout - the bounce half at ES:BX (= CS:BX) out to the
;--- caller's.  Registers kept.
rd_bncin:
        push    ds
        push    si
        push    di
        push    cx
        mov     di,bx
        mov     si,[rd_ubx]
        mov     ds,[rd_ues]
        mov     cx,SECSIZE / 4
        cld
        rep     movsd
        pop     cx
        pop     di
        pop     si
        pop     ds
        ret
rd_bncout:
        push    es
        push    si
        push    di
        push    cx
        mov     si,bx
        mov     di,[rd_ubx]
        mov     es,[rd_ues]
        mov     cx,SECSIZE / 4
        cld
        rep     movsd
        pop     cx
        pop     di
        pop     si
        pop     es
        ret

;=====================================================================
; 0Dh - disk reset.  Everything dirty goes out, AND IS THEN FORGOTTEN
;       (2026-11-21), as MS-DOS's $DISK_RESET invalidates every buffer it
;       has flushed (DOS4SRC dos/misc.asm: "it is supposed to FORCE a
;       known state").  Windows' IFSMGR makes the call itself once it
;       has taken a drive for 32-bit file access (seen in the trace,
;       before the pager's next call on the swap file): whatever it is
;       for there, it is the one way a program has of telling a DOS
;       that the disk is not what the DOS last read.  This DOS kept its
;       FAT window and directory sector through it.
;=====================================================================
fn0D:
        call    rd_flush
        call    rd_bufdrop              ; (written, so nothing is lost)
        mov     word ptr [rd_growsft],0 ; nor the end sft_grow knew
        jmp     i21_ok

;=====================================================================
; 0Eh - select a drive.  DL = it -> AL = how many letters there are.
;
; ONLY A LETTER THAT IS IN USE, as MS-DOS has it ($SET_DEFAULT_DRIVE,
; GetVisDrv): a letter with no drive behind it leaves the current one
; where it was, and that is how programs tell the two apart - select
; it and see whether 19h moved.  Windows 3.1 does exactly that for
; GetDriveType, and until this was so every letter below eight was a
; fixed disk to it: File Manager showed D: to H: on a machine with a C:
; and a CD-ROM (Charlie's 486, 2026-10-09).  A redirector's drive is in
; use too, so a mapped network letter can be made current.
;=====================================================================
fn0E:
        mov     al,byte ptr [bp+F_DX]
        call    cds_inuse
        jz      f0E_out
        mov     [rd_drive],al
f0E_out:
        mov     al,[rd_ncds]
        jmp     i21_okal

;=====================================================================
; 19h - which drive is current?  AL = it, 0 = A.
;=====================================================================
fn19:
        mov     al,[rd_drive]
        jmp     i21_okal

;=====================================================================
; 1Ah - set the disk transfer address to DS:DX
; 2Fh - and read it back into ES:BX
;=====================================================================
fn1A:
        mov     ax,[bp+F_DS]
        mov     [rd_dtaseg],ax
        mov     ax,[bp+F_DX]
        mov     [rd_dtaoff],ax
        jmp     i21_ok

fn2F:
        mov     ax,[rd_dtaseg]
        mov     [bp+F_ES],ax
        mov     ax,[rd_dtaoff]
        mov     [bp+F_BX],ax
        jmp     i21_ok

;=====================================================================
; 36h - free space on the drive in DL, 0 = the current one.
;
;   AX = sectors per cluster    BX = free clusters
;   CX = bytes per sector       DX = clusters in all
;
; The free count is A WALK OF THE FAT, because there is nowhere else it
; could come from: FAT16 records no free count anywhere, and the FAT32
; information sector is a hint that is allowed to be wrong.
;=====================================================================
fn36:
        mov     al,byte ptr [bp+F_DX]
        call    drv_arg
        call    net_drive               ; a redirector's drive: it says
        jnz     f36_net                 ; (110Ch, DOS's DISK_INFO)
        call    rd_getvol
        jc      f36_bad

        movzx   ax,byte ptr [si+VOL_SPC]
        mov     [bp+F_AX],ax
        mov     word ptr [bp+F_CX],SECSIZE
        mov     eax,dword ptr [si+VOL_CLUSTERS]
        cmp     eax,0FFFFh
        jbe     f36_tot
        mov     eax,0FFFFh              ; the field is a word and the disk
f36_tot:                                ; may not be
        mov     [bp+F_DX],ax

        call    rd_countfree            ; SI = volume -> EAX = free
        cmp     eax,0FFFFh
        jbe     f36_free
        mov     eax,0FFFFh
f36_free:
        mov     [bp+F_BX],ax
        jmp     i21_ok
f36_bad:
        mov     word ptr [bp+F_AX],0FFFFh
        jmp     i21_ok                  ; 36h says no with FFFFh, not carry
f36_net:
        call    net_dinfo               ; -> AL, AH, BX, CX, DX
        jc      f36_bad
        xor     ah,ah                   ; AH was the media byte
        mov     [bp+F_AX],ax
        mov     [bp+F_BX],dx            ; free
        mov     [bp+F_CX],cx
        mov     [bp+F_DX],bx            ; in all
        jmp     i21_ok

;=====================================================================
; 1Bh / 1Ch - the shape of a drive: 1Bh the current one, 1Ch the one
; in DL (0 = current).
;
;   AL = sectors per cluster    CX = bytes per sector
;   DX = clusters in all        DS:BX -> the media ID byte
;
; AL = FFh for a drive that is not there, and no carry - the CP/M-era
; way of saying no, which 1Ch kept.  DS:BX points into this DOS, at the
; volume record's own copy of the byte, as DOS pointed into its DPB.
;=====================================================================
fn1B:
        xor     al,al
        jmp     short f1C_which
fn1C:
        mov     al,byte ptr [bp+F_DX]
f1C_which:
        call    drv_arg
        call    net_drive
        jnz     f1C_net
        call    rd_getvol
        jc      f1C_bad
        mov     al,[si+VOL_SPC]
        mov     byte ptr [bp+F_AX],al
        mov     word ptr [bp+F_CX],SECSIZE
        mov     eax,dword ptr [si+VOL_CLUSTERS]
        cmp     eax,0FFFFh
        jbe     f1C_tot
        mov     eax,0FFFFh
f1C_tot:
        mov     [bp+F_DX],ax
        lea     ax,[si+VOL_MEDIA]
        mov     [bp+F_BX],ax
        mov     [bp+F_DS],cs
        jmp     i21_ok
f1C_bad:
        jmp     i21_okff
f1C_net:
        ; A redirector's drive: 110Ch's answer, and the media byte it gave
        ; kept here for DS:BX to point at
        call    net_dinfo
        jc      f1C_bad
        mov     byte ptr [bp+F_AX],al
        mov     [bp+F_CX],cx
        mov     [bp+F_DX],bx
        mov     [net_media],ah
        mov     word ptr [bp+F_BX],OFFSET net_media
        mov     [bp+F_DS],cs
        jmp     i21_ok

;=====================================================================
; 69h - the volume serial number, label and file system name, out of
; the extended BPB in the boot sector.  AL = 0 get (BL = drive, 0 =
; current; DS:DX -> info level word, serial dword, eleven-byte label,
; eight-byte type).  AL = 1, set, is refused: nothing on this side of
; the handover rewrites a boot sector.
;=====================================================================
fn69:
        cmp     byte ptr [bp+F_AX],0
        jne     f69_fn
        mov     al,byte ptr [bp+F_BX]
        call    drv_arg
        call    rd_getvol
        jc      f69_drive
        mov     eax,dword ptr [si+VOL_START]
        push    es
        push    cs
        pop     es
        mov     bx,OFFSET rd_datbuf
        mov     cx,1
        call    rd_rdsec
        pop     es
        jc      f69_access
        mov     bx,26h                  ; FAT12/16's extended BPB
        cmp     byte ptr [si+VOL_FATTYPE],32
        jne     f69_bpb
        mov     bx,42h                  ; FAT32's
f69_bpb:
        cmp     byte ptr [rd_datbuf + bx],29h
        jne     f69_fn                  ; formatted before DOS 4: none to give
        mov     es,[bp+F_DS]
        mov     di,[bp+F_DX]
        xor     ax,ax
        cld
        stosw                           ; info level 0
        lea     si,[rd_datbuf + bx + 1]
        mov     cx,4 + 11 + 8           ; serial, label, file system
        rep     movsb
        jmp     i21_ok
f69_drive:
        jmp     i21_ebaddrv
f69_access:
        jmp     i21_eaccess
f69_fn:
        jmp     i21_unsup

;=====================================================================
; INT 25h / INT 26h - absolute disk read and write.
;
;   AL = drive, CX = sectors, DX = first sector, DS:BX = buffer
;   or CX = FFFFh and DS:BX -> a ten-byte packet whose sector number
;   is 32 bits, which is the only form that reaches past 32MB.
;
; AND THEY LEAVE THE FLAGS ON THE STACK.  Not a bug in the caller and
; not optional: these two return with the flags word the interrupt
; pushed still there, so the caller sees the carry AND gets its own
; flags back.  Every caller does a POPF afterwards.  Every register
; except the segment registers may be destroyed, which is what makes
; the sprawl below legal.
;=====================================================================
i25:
        mov     byte ptr cs:[rd_absrw],0
        jmp     short i25_go
i26:
        mov     byte ptr cs:[rd_absrw],1
i25_go:
        push    ds
        push    es
        push    bp
        call    crit_in                 ; the sector buffers are one of each

        mov     byte ptr cs:[rd_absdrv],al

        cmp     cx,0FFFFh
        je      i25_packet
        movzx   eax,dx                  ; the short form: a 16-bit sector
        movzx   ecx,cx
        push    ds
        pop     es                      ; ES:BX is the buffer already
        jmp     short i25_have
i25_packet:
        mov     eax,dword ptr [bx]
        movzx   ecx,word ptr [bx+4]
        les     bp,dword ptr [bx+6]
        mov     bx,bp
        mov     bp,es
        mov     es,bp
i25_have:
        mov     dword ptr cs:[rd_abslba],eax
        mov     dword ptr cs:[rd_abscnt],ecx

        mov     ax,cs
        mov     ds,ax
        mov     al,[rd_absdrv]
        call    rd_getvol
        jc      i25_bad

        mov     eax,dword ptr [rd_abslba]
        add     eax,dword ptr [si+VOL_START]
        mov     ecx,dword ptr [rd_abscnt]
        cmp     byte ptr [rd_absrw],0
        je      i25_read
        mov     byte ptr [rd_noi24],1   ; its errors are its caller's, as
        call    rd_wrsec                ; they always were - no INT 24h
        mov     byte ptr [rd_noi24],0   ; (MOV keeps the carry)
        jmp     short i25_done
i25_read:
        call    i25_bios                ; as IO.SYS reads it, if it can be
        jnc     i25_done
        call    rd_rdsec                ; ...and the usual way if not
i25_done:
        jc      i25_bad
        call    crit_out
        pop     bp
        pop     es
        pop     ds
        xor     ax,ax
        clc
        retf                            ; the flags stay pushed - see above
i25_bad:
        call    crit_out
        pop     bp
        pop     es
        pop     ds
        mov     ax,0207h                ; sector not found / general failure
        stc
        retf

;=====================================================================
; i25_bios - INT 25h's read, asked of the BIOS as IO.SYS's disk driver
;            asks it: INT 13h AH=02h, a track's worth at most each time,
;            straight into the caller's buffer at the caller's own ES:BX,
;            and not through the sector cache.  SI = the volume, EAX =
;            the first sector (absolute), ECX = how many, ES:BX = the
;            buffer.  CF if it cannot be done that way - a diskette, a
;            driver's unit, a sector past cylinder 1023, a buffer the
;            transfer would carry past the end of its segment, or the
;            BIOS refusing - and the caller then reads the usual way.
;            Every register is kept.
;
; WHY THE SHAPE MATTERS.  Windows for Workgroups' IFSMGR.386 learns which
; BIOS disk each drive letter is on, and where on it the drive starts, by
; putting a hook of its own on INT 13h and reading each drive's sector 0
; through INT 25h into a buffer at offset 0012h; the read it takes for
; its answer is an AX=0201h whose ES:BX is that buffer, untouched.  The
; cache reads a whole 4K element into memory of its own, and rd_raw
; brings every offset under 16, so neither was ever the read it looked
; for - and a drive IFSMGR could not place is one it will not take for
; 32-bit file access.  The cache writes through, so the disk is never
; behind it, and a read that goes round it reads what it would have.
;=====================================================================
i25_bios:
        pushad
        test    byte ptr [si+VOL_FLAGS],VF_FLOPPY OR VF_DRIVER
        jnz     ib_no
        cmp     word ptr [si+VOL_SPT],0
        je      ib_no
        cmp     word ptr [si+VOL_HEADS],0
        je      ib_no
        movzx   edx,bx
        mov     edi,ecx
        shl     edi,9
        add     edx,edi
        cmp     edx,10000h
        ja      ib_no                   ; it would run off the segment
        mov     dword ptr [ib_lba],eax
        mov     dword ptr [ib_left],ecx
ib_more:
        cmp     dword ptr [ib_left],0
        je      ib_done
        mov     eax,dword ptr [ib_lba]
        xor     edx,edx
        movzx   ecx,word ptr [si+VOL_SPT]
        div     ecx                     ; EAX = the track, EDX = the sector
        mov     edi,ecx                 ; in it
        sub     edi,edx                 ; ...and how many are left on it
        inc     dl
        mov     [ib_sec],dl             ; counted from 1
        xor     edx,edx
        movzx   ecx,word ptr [si+VOL_HEADS]
        div     ecx                     ; EAX = the cylinder, EDX = the head
        cmp     eax,1023
        ja      ib_no
        mov     [ib_head],dl
        cmp     edi,dword ptr [ib_left]
        jbe     ib_count
        mov     edi,dword ptr [ib_left]
ib_count:
        mov     ch,al                   ; the cylinder's low eight bits,
        mov     cl,ah                   ; its top two in CL's
        shl     cl,6
        or      cl,[ib_sec]
        mov     dh,[ib_head]
        mov     dl,[si+VOL_BIOS]
        mov     ax,di
        mov     ah,02h
        push    si
        push    di
        int     13h
        pop     di
        pop     si
        jc      ib_no
        movzx   eax,di
        add     dword ptr [ib_lba],eax
        sub     dword ptr [ib_left],eax
        shl     di,9
        add     bx,di
        jmp     short ib_more
ib_done:
        popad
        clc
        ret
ib_no:
        popad
        stc
        ret

;=====================================================================
; rd_memraw - rd_raw's fork for a 32-bit driver's memory unit (VU_MEM):
;             EAX = the first sector, ECX = how many, ES:BX = the buffer,
;             [rd_rw] 0 read / 1 write.  CF on error.  Every register
;             kept, as rd_raw keeps them.
;
; A RAM DISK IS MEMORY, so there is nobody to ask: its sectors are a
; block the kernel kept through the park, at [rd_mbase], and RMXMS's
; mover copies between it and the caller's buffer in one move - leaving
; real mode for the length of it while the machine is ours, and through
; INT 15h AH=87h under WIN386 - which is how the cache's elements move
; (RMCACHE.INC).  The sectors are held to the size the kernel gave, and
; not to the boot sector's, which is only what a program last wrote.
;=====================================================================
rd_memraw:
        push    es
        pushad
        mov     edx,eax
        add     edx,ecx
        jc      rdm_bad
        cmp     edx,dword ptr [rd_msecs]
        ja      rdm_bad
        shl     eax,9
        add     eax,dword ptr [rd_mbase]        ; the sectors, flat
        mov     dx,es
        movzx   edx,dx
        shl     edx,4
        movzx   ebx,bx
        add     edx,ebx                         ; the buffer, flat
        shl     ecx,9
        mov     esi,eax                         ; a read is from the disk,
        mov     edi,edx
        cmp     byte ptr [rd_rw],0
        je      rdm_move
        xchg    esi,edi                         ; a write to it
rdm_move:
        call    rd_mmove
        jc      rdm_bad
        popad
        pop     es
        clc
        ret
rdm_bad:
        popad
        pop     es
        stc
        ret

;---------------------------------------------------------------------
; rd_mmove - ESI -> EDI, ECX bytes, flat both; CF if it failed.  The
;            mover a memory unit's sectors take: RMXMS's own in real
;            mode, and under a monitor INT 15h AH=87h ALONE.
;
; NOT rx_domove UNDER WIN386, which is the lesson of the first run in
; enhanced mode: rx_domove raises the A20 gate for the move and lowers
; it again when it found it low, and in a virtual machine "found it
; low" is the VM's HMA as WIN386 shows it, while the gate it lowers is
; the machine's - port 92h, which WIN386 does not take over.  Windows'
; next page-table walk then read memory with bit 20 gone and the
; machine triple-faulted.  The gate under a monitor is the monitor's,
; 87h needs it from nobody, and the cache has moved its elements this
; way since enhanced mode first ran (RMCACHE.INC, cm_move).
;---------------------------------------------------------------------
rd_mmove:
        push    ax
        smsw    ax
        test    al,1
        pop     ax
        jnz     rmm_v86
        jmp     rx_domove               ; real mode: ours, gate and all
rmm_v86:
        jmp     rx_move15

;---------------------------------------------------------------------
; rd_memdesc - SI = a memory unit's volume.  Its size and address, out
;              of the kernel's memory at VOL_DRVHDR (PARK.INC put the
;              address there) into VOL_MSECS and VOL_MBASE.  CF if they
;              cannot be read or describe nothing.  Every register kept.
;
; NOT BEFORE rx_init, which gives the mover's descriptor table its
; address: until then a mount has to fail and be tried again later.
;---------------------------------------------------------------------
rd_memdesc:
        pushad
        cmp     dword ptr [rx_gdtr+2],0
        je      rmd_bad
        push    si
        mov     esi,dword ptr [si+VOL_DRVHDR]
        xor     edi,edi
        mov     di,ds
        shl     edi,4
        add     edi,OFFSET rd_mdesc
        mov     ecx,8
        call    rd_mmove
        pop     si
        jc      rmd_bad
        mov     eax,dword ptr [rd_mdesc]        ; the sectors
        or      eax,eax
        jz      rmd_bad
        cmp     eax,800000h
        jae     rmd_bad
        mov     edx,dword ptr [rd_mdesc+4]      ; and where they start
        mov     ecx,eax
        shl     ecx,9
        add     ecx,edx
        jc      rmd_bad                         ; past the top of memory
        mov     dword ptr [si+VOL_MSECS],eax
        mov     dword ptr [si+VOL_MBASE],edx
        popad
        clc
        ret
rmd_bad:
        popad
        stc
        ret

;=====================================================================
; Data
;=====================================================================
ib_lba      dd  0                       ; i25_bios: the next sector,
ib_left     dd  0                       ; how many are still to come,
ib_sec      db  0                       ; and where the next one is
ib_head     db  0
; rd_vols is in RMIMG.INC since 1.07: twenty-six of them do not fit here
rd_dhdr     dd  0                       ; rd_xfer's copies of a driver
rd_dunit    db  0                       ; volume's header, unit and media,
rd_dmedia   db  0                       ; for rd_drvraw
rd_msecs    dd  0                       ; ...and a memory unit's size and
rd_mbase    dd  0                       ; place, for rd_memraw
rd_mdesc    dd  0, 0                    ; rd_memdesc reads them in here
rd_bootbuf  db  SECSIZE dup(0)
rd_dap      db  16 dup(0)
rd_bios     db  0
rd_rw       db  0
rd_retry    db  0
rd_vflags   db  0
rd_spt      dw  18
rd_heads    dw  2
rd_run      dd  0                       ; sectors in the BIOS call being made
rd_head     db  0
rd_sec      db  0
rd_absdrv   db  0
rd_absrw    db  0
rd_abslba   dd  0
rd_abscnt   dd  0
rd_bounce   db  (SECSIZE * 2) dup(0)    ; a sector that straddles a 64K
rd_bounced  db  0                       ; page goes through the half of
rd_ubx      dw  0                       ; this within one, the caller's
rd_ues      dw  0                       ; ES:BX kept here meanwhile (rd_raw)
