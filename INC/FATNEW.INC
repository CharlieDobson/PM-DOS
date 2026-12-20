;=====================================================================
; FATNEW.INC - what a new FAT volume is given for its size: FDISK's
;              Format and FORMAT include this, so that the two make the
;              same volume of the same partition.  Setup has the same
;              rows in C, spc_tab16 and spc_tab32 in CMD\SETUP\DISK.C:
;              change both files together.
;
; FAT32 IS NOT MADE BELOW FAT32_MINSECS (PMDOS.INC), 512MB, so the
; FAT32 table has no row for a smaller volume.
;=====================================================================

;--- fnw_spcfor - ESI -> fnw_tab16 or fnw_tab32, EAX = the volume's
;--- sectors -> ECX = sectors to a cluster.  EAX and ESI are kept.
fnw_spcfor:
        push    esi
fnw_row:
        mov     ecx,[esi+4]
        cmp     eax,[esi]
        jbe     fnw_out
        add     esi,8
        jmp     short fnw_row           ; the last row takes every size
fnw_out:
        pop     esi
        ret

; Microsoft's cluster sizes: up to this many sectors, this many to a
; cluster.  FAT16 past 1GB is 32K clusters, which is where FAT16 stops.
; MS-DOS 6.22's FORMAT, run on partitions at each edge, gives the same
; sizes past the first row; up to 32,680 sectors its volume is FAT12
; with 4K clusters.
fnw_tab16   dd  32680, 2, 262144, 4, 524288, 8, 1048576, 16
            dd  2097152, 32, 0FFFFFFFFh, 64
fnw_tab32   dd  16777216, 8, 33554432, 16, 67108864, 32
            dd  0FFFFFFFFh, 64
