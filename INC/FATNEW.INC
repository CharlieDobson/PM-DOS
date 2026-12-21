;=====================================================================
; FATNEW.INC - what a new FAT volume is given for its size: FDISK's
;              Format and FORMAT include this, so that the two make the
;              same volume of the same partition.  Setup has the same
;              rows in C, spc_tab16 and spc_tab32 in CMD\SETUP\DISK.C,
;              and fnw_spf12's sum as fat12_dos there: change both files
;              together.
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

;--- fnw_spf12 - EAX = the volume's sectors, ECX = sectors to a cluster
;--- -> EAX = sectors to one FAT12 FAT, as MS-DOS 6.22's FORMAT sizes
;--- a hard disk's.  ECX is kept; EDX is lost.
;
; 6.22 COUNTS THE WHOLE VOLUME AS CLUSTERS, the root and the FATs with
; it: three bytes to each pair of clusters, the pairs and then the
; sectors rounded up.  Measured on partitions of 80 to 32,680 sectors,
; that is up to a sector more than the clusters need.  With clusters of
; 64 sectors (/A:) that sum can come out short, so the sum FORMAT used
; before - the clusters left after the boot sector and a 512-entry root,
; and two entries more - is taken when it is the larger.
fnw_spf12:
        push    ebx
        push    ecx
        mov     ebx,eax
        add     ecx,ecx                 ; sectors to a pair of clusters
        add     eax,ecx
        dec     eax
        xor     edx,edx
        div     ecx                     ; pairs, rounded up
        lea     eax,[eax+eax*2]         ; three bytes to a pair
        add     eax,511
        shr     eax,9
        xchg    eax,ebx                 ; EBX = 6.22's FAT
        mov     ecx,[esp]
        sub     eax,1 + 32              ; the boot sector and the root
        jbe     fns_out
        xor     edx,edx
        div     ecx                     ; clusters, near enough
        add     eax,2
        lea     eax,[eax+eax*2]         ; three bytes to two entries
        add     eax,1023
        shr     eax,10
        cmp     eax,ebx
        jbe     fns_out
        mov     ebx,eax
fns_out:
        mov     eax,ebx
        pop     ecx
        pop     ebx
        ret

; Microsoft's cluster sizes: up to this many sectors, this many to a
; cluster.  FAT16 past 1GB is 32K clusters, which is where FAT16 stops.
; MS-DOS 6.22's FORMAT, run on partitions at each edge, gives the same
; sizes.  Up to 32,680 sectors its volume is FAT12 with 4K clusters,
; which the first row gives: that cluster size leaves fewer clusters
; than FAT16 can have, so FORMAT and FDISK make FAT12.
fnw_tab16   dd  32680, 8, 262144, 4, 524288, 8, 1048576, 16
            dd  2097152, 32, 0FFFFFFFFh, 64
fnw_tab32   dd  16777216, 8, 33554432, 16, 67108864, 32
            dd  0FFFFFFFFh, 64
