;=====================================================================
; BOOTHD.ASM - PM-DOS hard-disk volume boot record, stage 1
;
;   wasm boothd.asm              -> FAT16 VBR, code starts at 3Eh
;   wasm -dFAT32BOOT boothd.asm  -> FAT32 VBR, code starts at 5Ah
;
; Loaded at 0000:7C00 by the MBR with DL = BIOS drive number.  All it
; does is read stage 2 out of the partition's RESERVED sectors and
; jump to it; stage 2 (BOOT2.ASM) has the room to walk a FAT.
;
; Why: a 512-byte sector cannot hold a FAT-walking loader once the BPB
; (3Eh bytes, 5Ah on FAT32) and the error path are paid for - measured
; at 690 bytes for FAT32 against 420 available.  Microsoft hit the
; same wall and put their FAT32 boot record's continuation in sector
; 2 of the reserved area.  This does the same, and gains a stage 2
; that is identical for both filesystems.
;
; Stage 2 lives in reserved sectors rather than in a file so that
; nothing has to be found before the FAT walker exists.
;
; Where exactly is the dword s2field, at S2_FIELD (1F8h): stage 2's first
; sector counted from the start of the volume, S2_START16 or S2_START32
; as assembled.  SETUP points it elsewhere on a drive another DOS
; formatted, which has one reserved sector and so no room: there stage
; 2 is the file PMBOOT.SYS, in one piece, and s2field is its first
; sector.  Nothing else here changes - eight sectors, read in order.
;
; Linked with:  wlink form raw bin option offset=0
; All data references go through DS = 07C0h.
;=====================================================================
        .386

        INCLUDE PMDOS.INC

IFDEF FAT32BOOT
S2_START        EQU     S2_START32
BPB_SIZE        EQU     5Ah
ELSE
S2_START        EQU     S2_START16
BPB_SIZE        EQU     3Eh
ENDIF

_BOOT   SEGMENT USE16 PUBLIC 'CODE'
        ASSUME  CS:_BOOT, DS:_BOOT, ES:NOTHING
        ORG     0

start:
        jmp     short begin
        nop

;---------------------------------------------------------------------
; BPB template.  MKDISK overwrites all of it; only its length matters
; here, because that is where the code begins.
;
; THE OEM NAME IS MSDOS5.0, as FORMAT, FDISK and Setup write it.  It was
; 'PM-DOS  ', and MS-DOS 6.22 does not take the BPB of a hard-disk
; volume under a name it does not know: it works out a layout of its
; own, so its CHKDSK saw 2,048-byte clusters on a disk of 1,024-byte
; ones and thousands of lost units, and anything it wrote there would
; have landed in the wrong places.  The same disk named MSDOS5.0 checks
; clean.  SYS, SYS16 and Setup keep a disk's own name, but put this
; one in place of a name PM-DOS once wrote ('PM-DOS  ', or FORMAT
; 0.61's PMDOS0.6).
;---------------------------------------------------------------------
bsOEM           db      'MSDOS5.0'
bpbBytesPerSec  dw      512
bpbSecPerClus   db      2
bpbRsvdSec      dw      9
bpbNumFATs      db      2
bpbRootEnts     dw      512
bpbTotalSec     dw      0
bpbMedia        db      0F8h
bpbSecPerFAT    dw      128
bpbSecPerTrk    dw      63
bpbHeads        dw      16
bpbHidden       dd      63
bpbTotalSecBig  dd      0
IFDEF FAT32BOOT
bpbSecPerFAT32  dd      0
bpbExtFlags     dw      0
bpbFSVersion    dw      0
bpbRootClus     dd      2
bpbFSInfo       dw      1
bpbBkBoot       dw      6
bpbReserved     db      12 dup(0)
ENDIF
bsDriveNum      db      80h
bsReserved      db      0
bsBootSig       db      29h
bsVolID         dd      19260806h
bsVolLabel      db      'PM-DOS     '
IFDEF FAT32BOOT
bsFileSys       db      'FAT32   '
ELSE
bsFileSys       db      'FAT16   '
ENDIF

; MKDISK splices its own BPB in over exactly this span, so a drift
; here would have it cutting into code instead.
.ERRNZ  ($ - start) - BPB_SIZE, <BPB is not BPB_SIZE bytes>

;=====================================================================
begin:
        cli
        mov     ax,07C0h                ; all our data is DS-relative
        mov     ds,ax
        xor     ax,ax
        mov     es,ax
        mov     ss,ax
        mov     sp,7C00h
        sti
        cld

        ; This sector only ever lives on a hard disk, so a DL below
        ; 80h came from a loader that never set it (DOSBox 0.74 boots
        ; hard-disk images with DL=0, which would send every read to
        ; drive A: and look exactly like a corrupt volume).
        cmp     dl,80h
        jae     drv_ok
        mov     dl,80h
drv_ok:
        mov     [bootdrv],dl

        ; By LBA when the BIOS has the INT 13h extensions, so that the
        ; geometry in the BPB has to match the BIOS's only where it has
        ; none (FATLOAD.INC says why that matters)
        mov     ah,41h
        mov     bx,55AAh
        int     13h
        jc      no_lba
        cmp     bx,0AA55h               ; (FATLOAD decides the same way)
        jne     no_lba
        mov     byte ptr [uselba],1
no_lba:

;--- read stage 2: the reserved area, or where s2field says ----------
        mov     eax,[bpbHidden]
        add     eax,[s2field]
        mov     bx,OFFSET S2_BASE
        mov     cx,S2_SECTORS
s1_lp:
        call    read1                   ; keeps every register, all 32 bits
        inc     eax
        add     bx,512
        loop    s1_lp

        mov     dl,[bootdrv]
        db      0EAh                    ; JMP FAR 0000:S2_BASE
        dw      S2_BASE
        dw      0

;---------------------------------------------------------------------
; read1 - read one sector, LBA in EAX, into ES:BX.  Preserves all.
;         Retries three times, resetting the controller between tries.
;---------------------------------------------------------------------
read1:
        pushad
        mov     di,3
r1_try:
        push    di
        push    eax                     ; INT 13h returns status in AX,
                                        ; which would otherwise eat the LBA
        cmp     byte ptr [uselba],0
        je      r1_chs
        mov     [dapsec],eax            ; one sector to ES:BX, by LBA
        mov     [dapoff],bx
        mov     [dapseg],es
        mov     si,OFFSET dap
        mov     dl,[bootdrv]
        mov     ah,42h
        int     13h
        jmp     short r1_read
r1_chs:
        movzx   ecx,word ptr [bpbSecPerTrk]
        xor     edx,edx
        div     ecx                     ; EAX = track, EDX = sector-1
        mov     cl,dl
        inc     cl                      ; CL = sector, 1-based
        movzx   esi,word ptr [bpbHeads]
        xor     edx,edx
        div     esi                     ; EAX = cylinder, EDX = head
        mov     dh,dl
        mov     dl,[bootdrv]
        mov     ch,al                   ; cylinder bits 0-7
        shr     eax,8
        and     al,3
        shl     al,6                    ; cylinder bits 8-9 -> CL bits 7-6
        or      cl,al
        mov     ax,0201h
        int     13h
r1_read:
        pop     eax
        pop     di
        jnc     r1_ok

        push    ax                      ; the reset call eats AX as well
        xor     ax,ax
        mov     dl,[bootdrv]
        int     13h
        pop     ax
        dec     di
        jnz     r1_try

;--- unrecoverable ---------------------------------------------------
        mov     si,OFFSET msgErr
err_lp:
        lodsb
        or      al,al
        jz      err_wait
        mov     ah,0Eh
        mov     bx,0007h
        int     10h
        jmp     short err_lp
err_wait:
        xor     ax,ax
        int     16h                     ; wait for a key ...
        int     19h                     ; ... and try booting again
r1_ok:
        popad
        ret

;---------------------------------------------------------------------
msgErr      db  13,10,'PM-DOS: disk error',13,10,0
bootdrv     db  0
uselba      db  0                       ; 1: the INT 13h extensions
dap         db  10h, 0                  ; their packet: one sector to
            dw  1                       ; dapseg:dapoff from dapsec
dapoff      dw  0
dapseg      dw  0
dapsec      dd  0, 0

;---------------------------------------------------------------------
boot_end:
.ERRE   (boot_end - start) LE S2_FIELD, <stage 1 has grown into s2field>

        ORG     S2_FIELD
s2field     dd  S2_START                ; see the header

        ORG     1FEh
        dw      0AA55h
_BOOT   ENDS
        END     start
