;=====================================================================
; BOOT.ASM - PM-DOS FAT12 boot sector (1.44M / 720K floppy)
;
; Loaded by the BIOS at 0000:7C00 with DL = BIOS drive number.
; Locates PMIO.SYS in the root directory, follows its FAT12 cluster
; chain into 2000:0000, and transfers control there with DL intact.
;
; A TRACK TO A BIOS CALL.  Clusters that follow one another on the disk
; are read together, as much of them to a call as the track has left.
; A sector to a call can cost a turn of the disk for every sector on a
; slow BIOS.  Most of the slow diskette start blamed on this sector was
; PMIO.SYS reading PMDOS.SYS the same way (FATLOAD.INC), but this one
; did a few seconds of it on 86Box's Packard Bell.
;
; Linked with:  wlink form raw bin option offset=0
; All data references go through DS = 07C0h, so OFFSET values are
; segment-relative and need no load-address fixup at all.
;
; Limitation: uses CHS INT 13h and 16-bit LBA arithmetic, so this
; sector is for floppies only.  A FAT16/LBA sector for hard disks is
; a separate file (not yet written).
;=====================================================================
        .8086

FATSEG          EQU     07E0h           ; FAT image      -> 0000:7E00
ROOTSEG         EQU     0900h           ; root directory -> 0000:9000
LOADSEG         EQU     2000h           ; PMIO.SYS      -> 2000:0000

_BOOT   SEGMENT USE16 PUBLIC 'CODE'
        ASSUME  CS:_BOOT, DS:_BOOT, ES:_BOOT
        ORG     0

;---------------------------------------------------------------------
; Jump over the BPB, then the BPB itself.  PUTBOOT preserves bytes
; 0Bh..3Dh from the target disk so a real format's geometry wins.
;---------------------------------------------------------------------
start:
        jmp     short begin
        nop

; MSDOS5.0, as FORMAT writes, not our own name: MS-DOS does not trust
; the BPB under an OEM name it does not know (BOOTHD.ASM says more).
bsOEM           db      'MSDOS5.0'
bpbBytesPerSec  dw      512
bpbSecPerClus   db      1
bpbRsvdSec      dw      1
bpbNumFATs      db      2
bpbRootEnts     dw      224
bpbTotalSec     dw      2880
bpbMedia        db      0F0h
bpbSecPerFAT    dw      9
bpbSecPerTrk    dw      18
bpbHeads        dw      2
bpbHidden       dd      0
bpbTotalSecBig  dd      0
bsDriveNum      db      0
bsReserved      db      0
bsBootSig       db      29h
bsVolID         dd      19260806h
bsVolLabel      db      'PM-DOS     '
bsFileSys       db      'FAT12   '

;---------------------------------------------------------------------
begin:
        cli
        mov     ax,07C0h                ; all our data is DS-relative
        mov     ds,ax
        xor     ax,ax
        mov     es,ax
        mov     ss,ax
        mov     sp,7C00h
        sti

        mov     [bootdrv],dl

        ; Nothing is printed on the way through.  A boot sector that
        ; succeeds has nothing to say - MS-DOS's said nothing either -
        ; and the first message a working machine shows is PMIO's, on
        ; the screen it has just cleared.  The error paths below still
        ; speak, because those are the only ones anybody needs to read.

;--- read the first FAT into 0000:7E00 -------------------------------
        mov     ax,[bpbRsvdSec]
        mov     cx,[bpbSecPerFAT]
        mov     bx,FATSEG
        mov     es,bx
        xor     bx,bx
        call    readmany

;--- read the root directory into 0000:9000 --------------------------
        ; first root sector = RsvdSec + NumFATs * SecPerFAT
        mov     al,[bpbNumFATs]
        xor     ah,ah
        mul     word ptr [bpbSecPerFAT]
        add     ax,[bpbRsvdSec]

        ; root sectors = RootEnts * 32 / BytesPerSec  (assumes 512), in
        ; DX and then CX: AX keeps the first root sector, and the MUL
        ; above has done with DX
        mov     dx,[bpbRootEnts]
        mov     cl,4
        shr     dx,cl
        mov     cx,dx

        mov     bx,ROOTSEG
        mov     es,bx
        xor     bx,bx
        call    readmany                ; AX and CX come back as they went

        ; data area starts right after the root directory
        add     ax,cx
        mov     [datastart],ax

;--- search the root directory for PMIO.SYS -------------------------
        mov     ax,ROOTSEG
        mov     es,ax
        xor     di,di
        mov     cx,[bpbRootEnts]
srchlp:
        push    cx
        push    di
        mov     si,OFFSET fname
        mov     cx,11
        repe    cmpsb
        pop     di
        pop     cx
        je      found
        add     di,32
        cmp     byte ptr es:[di],0      ; end of used entries?
        je      nofile
        loop    srchlp
nofile:
        mov     si,OFFSET msgNoFile
        jmp     fatal

found:
        mov     si,es:[di+1Ah]          ; SI = the starting cluster

;--- walk the cluster chain into 2000:0000, a run at a time ----------
        ; a run is the clusters that follow one another on the disk, as
        ; the clusters of a file copied onto an empty diskette do
        mov     ax,LOADSEG
        mov     es,ax
        xor     bx,bx
loadlp:
        cmp     si,0FF8h
        jae     loaded
        push    si                      ; the run's first cluster
        xor     di,di                   ; and how many clusters it is
runlp:
        inc     di
        call    fatnext                 ; DX = the cluster after SI's
        inc     si
        cmp     dx,si
        je      runlp
        mov     si,dx                   ; the next run, or the end mark

        ; LBA = datastart + (cluster - 2) * SecPerClus, for DI clusters
        pop     ax
        dec     ax
        dec     ax
        mov     cl,[bpbSecPerClus]
        xor     ch,ch
        mul     cx
        add     ax,[datastart]
        xchg    ax,di                   ; DI = the LBA, AX = the clusters
        mul     cx
        xchg    ax,cx                   ; CX = the sectors
        mov     ax,di
        call    readmany                ; advances ES:BX past them
        jmp     short loadlp

loaded:
        mov     dl,[bootdrv]
        db      0EAh                    ; JMP FAR LOADSEG:0000
        dw      0
        dw      LOADSEG

;---------------------------------------------------------------------
; fatnext - SI = a cluster -> DX = the next one in its chain, the FAT12
;           entry at cluster + cluster / 2 of the FAT at 0000:7E00.
;           CL and BP are used; the rest are kept.
;---------------------------------------------------------------------
fatnext:
        mov     bp,si
        shr     bp,1                    ; CF = an odd cluster
        ; [BP+SI] is SS-relative, and SS is 0: the FAT's own address
        mov     dx,[bp+si+FATSEG*16]
        jnc     fn_even
        mov     cl,4
        shr     dx,cl                   ; odd cluster: the high 12 bits
fn_even:
        and     dh,0Fh                  ; even cluster: the low 12 bits
        ret

;---------------------------------------------------------------------
; readmany - read CX sectors starting at LBA AX into ES:BX, as many to
;            a BIOS call as the track has left, and never across the
;            64K boundary that DMA cannot cross.  BX is advanced past
;            the data, and ES by 64K each time BX comes round.  AX, CX
;            and SI come back as they went; DX, DI and BP do not.
;            Three tries a call.
;---------------------------------------------------------------------
readmany:
        push    ax
        push    cx
rmlp:
        push    ax                      ; the LBA
        push    cx                      ; the sectors still to read
        xor     dx,dx
        div     word ptr [bpbSecPerTrk] ; AX = track, DX = sector - 1
        mov     di,[bpbSecPerTrk]
        sub     di,dx                   ; DI = what the track has left
        mov     cx,dx
        inc     cx                      ; CL = sector
        xor     dx,dx
        div     word ptr [bpbHeads]     ; AX = cylinder, DX = head
        mov     dh,dl                   ; DH = head
        mov     ch,al                   ; CH = cylinder (< 256 on floppy)

        ; what the 64K that ES:BX is in has left, in sectors: BX moves
        ; in whole sectors, and PMIO.SYS starts on a 64K boundary (the
        ; FAT and the root directory lie well inside the first 64K, and
        ; a track of either ends before 10000h)
        mov     ax,bx
        neg     ax
        dec     ax
        mov     al,ah
        shr     al,1
        cbw
        inc     ax                      ; AX = 1 to 128
        cmp     ax,di
        jb      rm_track
        xchg    ax,di
rm_track:
        pop     di                      ; DI = the sectors still to read
        push    di
        cmp     ax,di
        jb      rm_count
        xchg    ax,di
rm_count:
        mov     ah,2                    ; AL = the sectors, this call
        mov     dl,[bootdrv]
        mov     bp,3
rmtry:
        push    ax
        int     13h
        pop     ax
        jnc     rmok
        push    ax
        xor     ax,ax                   ; reset the controller and retry
        int     13h
        pop     ax
        dec     bp
        jnz     rmtry
        mov     si,OFFSET msgDisk
        jmp     short fatal

rmok:
        cbw                             ; AX = the sectors read (a track
                                        ; at most, 63, so AH comes out 0)
        pop     cx
        sub     cx,ax                   ; CX = the sectors still to read
        pop     dx
        add     dx,ax                   ; DX = the next LBA
        shl     al,1
        add     bh,al                   ; BX + AX * 512
        jnc     rmnc
        mov     ax,es                   ; BX came round: the next 64K
        add     ah,10h
        mov     es,ax
rmnc:
        xchg    ax,dx                   ; AX = the next LBA
        or      cx,cx
        jnz     rmlp
        pop     cx
        pop     ax
        ret

;---------------------------------------------------------------------
fatal:
        call    puts
        mov     si,OFFSET msgHalt
        call    puts
        xor     ax,ax
        int     16h                     ; wait for a key
        int     19h                     ; and try booting again

;---------------------------------------------------------------------
; puts - write the ASCIIZ string at DS:SI via the BIOS teletype call.
;        AX and BX are not kept: fatal is the only caller, and has no
;        use for them.
;---------------------------------------------------------------------
puts:
        mov     bx,0007h
putlp:
        lodsb
        or      al,al
        jz      putdone
        mov     ah,0Eh
        int     10h
        jmp     short putlp
putdone:
        ret

;---------------------------------------------------------------------
fname       db  'PMIO    SYS'   ; 8.3 padded to exactly 11 bytes
msgNoFile   db  13,10,'PMIO.SYS not found',0
msgDisk     db  13,10,'Disk error',0
msgHalt     db  13,10,'Press a key to reboot',13,10,0

bootdrv     db  0
datastart   dw  0

;---------------------------------------------------------------------
; Size guard: everything, the two variables too, has to end before the
; signature at 1FEh.
boot_end:
.ERRE   (boot_end - start) LE 1FEh, <the boot sector has run into its signature>

        ORG     1FEh
        dw      0AA55h
_BOOT   ENDS
        END     start
