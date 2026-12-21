;=====================================================================
; FATNEW.INC - what a new FAT volume is given for its size: FDISK's
;              Format and FORMAT include this, so that the two make the
;              same volume of the same partition.  Setup has the same
;              rows in C, spc_tab16 and spc_tab32 in CMD\SETUP\DISK.C,
;              and fnw_spf12 and fnw_spf as fat12_fit and fat_fit in
;              INC\FATFIT.H: change the files together.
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
; 64 sectors (/A:) that sum can come out short, so the least FAT that
; holds every cluster (fnw_spf) is taken when it is the larger.
fnw_spf12:
        push    ebx
        push    ecx
        push    esi
        mov     esi,eax
        add     ecx,ecx                 ; sectors to a pair of clusters
        add     eax,ecx
        dec     eax
        xor     edx,edx
        div     ecx                     ; pairs, rounded up
        lea     eax,[eax+eax*2]         ; three bytes to a pair
        add     eax,511
        shr     eax,9
        xchg    eax,esi                 ; ESI = 6.22's FAT
        mov     ecx,[esp+4]
        sub     eax,1 + 32              ; the boot sector and the root
        jbe     fns_out
        mov     ebx,3                   ; three half-bytes to an entry
        call    fnw_spf
        cmp     eax,esi
        jbe     fns_out
        mov     esi,eax
fns_out:
        mov     eax,esi
        pop     esi
        pop     ecx
        pop     ebx
        ret

;--- fnw_spf - EAX = the sectors past the reserved ones and the root,
;--- ECX = sectors to a cluster, EBX = half-bytes to a FAT entry (3 for
;--- FAT12, 4 for FAT16, 8 for FAT32) -> EAX = sectors to each of two
;--- FATs, the fewest that give every cluster left an entry; EDX = the
;--- clusters left.  EBX and ECX are kept.
;
; ONE RULE FOR FAT16 AND FAT32, in FORMAT, FDISK and Setup (fat_fit in
; INC\FATFIT.H).  MS-DOS 6.22's FORMAT, measured at 36 FAT16 sizes,
; makes the FAT ceil( (sectors - 33) / (256 * spc + 2) ): the same as
; this at all but 0.41% of FAT16 sizes, where that FAT is one sector
; short of an entry for the last cluster or two and 6.22 leaves those
; clusters unused.  Here the FAT is a sector longer there and every
; cluster is used.
;
; The start, room * e / (1024 * spc + 2 * e), is never past the answer;
; one or two steps up find it.
fnw_spf:
        push    ebp
        push    esi
        push    edi
        push    eax                     ; [ESP] = the room
        mul     ebx                     ; EDX:EAX = room * e
        mov     esi,ecx
        shl     esi,10
        lea     esi,[esi+ebx*2]
        div     esi
        or      eax,eax
        jnz     fnp_try
        inc     eax
fnp_try:
        mov     edi,eax                 ; EDI = the FAT tried
        mov     eax,[esp]
        sub     eax,edi
        jb      fnp_none
        sub     eax,edi
        jb      fnp_none
        xor     edx,edx
        div     ecx                     ; EAX = the clusters left
        jmp     short fnp_need
fnp_none:
        xor     eax,eax
fnp_need:
        mov     esi,eax
        add     eax,2                   ; two entries come before them
        mul     ebx                     ; EDX:EAX = half-bytes they take
        mov     ebp,edi
        shr     ebp,22                  ; the FAT's half-bytes, EDI * 1024,
        cmp     edx,ebp                 ; compared high half first
        jb      fnp_done
        ja      fnp_more
        mov     ebp,edi
        shl     ebp,10
        cmp     eax,ebp
        jbe     fnp_done
fnp_more:
        lea     eax,[edi+1]
        jmp     short fnp_try
fnp_done:
        mov     eax,edi
        mov     edx,esi
        pop     esi                     ; the room, not needed now
        pop     edi
        pop     esi
        pop     ebp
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
