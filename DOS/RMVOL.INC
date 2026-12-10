;=====================================================================
; RMVOL.INC - the equates RMDOS and RMCACHE.SYS share: a volume record
;             as RMDISK.INC keeps it, the sector size, and the XMS move
;             descriptor (RMXMS.INC)
;
; Included from RMDISK.INC, where the volume record's equates were, and
; from RMCACHE.ASM.  Two images, one layout: the cache reads RMDOS's
; volume table (the SMARTDRV drive calls, the log) and fills XMS move
; descriptors for RMDOS's driver, so the names have to be the same file.
; Equates only.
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

; The XMS move descriptor, which the caller passes in DS:SI (RMXMS.INC)
XM_LEN          EQU     0               ; dd - bytes, and it must be even
XM_SRCH         EQU     4               ; dw - handle, 0 = the offset is seg:off
XM_SRCO         EQU     6               ; dd
XM_DSTH         EQU     10
XM_DSTO         EQU     12
XM_SIZE         EQU     16