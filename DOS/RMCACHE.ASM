;=====================================================================
; RMCACHE.ASM - RMCACHE.SYS, the sector cache under Windows
;
; RMDOS's sector cache and SMARTDRV's INT 2Fh 4A10h interface
; (RMCACHE.INC), as a file of its own since 2026-12-09: the park loads
; it into a block after RMDOS's 64K and RMCD.SYS's room, with the
; cache's tables after it in the same block (PARK.INC, park_loadcc), and
; RMDOS calls it through the entries in the header below (RMCLINK.INC).
; Without it - no file, WINCACHE=OFF, a file of another version - there
; is no cache under Windows and nothing is said.  It took 13.9K of
; RMDOS's own segment when it was RMDOS's.
;
; One segment, from offset 0; the park reads the file in whole, so
; nothing is relocated.  The version (RCC_VERV, RMDOS.INC) is what keeps
; it in step with RMDOS: SYS does not carry it, so a copy from another
; release may be the one found.
;
; THE OLDEST PM-DOS IT RUNS ON is RMCACHE_NEEDS, below, in the header
; (RCC_NEEDS): raised when a later revision of this file comes to need
; what a later release brought.  It runs no code of its own until RMDOS
; calls cc_init under Windows, when its block is already taken and the
; screen is Windows' - so it cannot ask PM-DOS's version itself, as a
; driver does (NDS_PMVER).  The park asks for it, before it sets a block
; aside (park_ccprobe): on an older PM-DOS there is no block and no
; cache, and the console is told "RMCACHE: Incorrect PM-DOS version."
; once each time Windows starts.  Only a park of 0.73 or later reads
; this file at all; 0.72's RMDOS had the cache in its own segment.
;
;   wasm -q -i=..\INC rmcache.asm
;   wlink form raw bin option offset=0x0 name RMCACHE.SYS file rmcache.obj
;=====================================================================
        .386p
        INCLUDE RMDOS.INC
        INCLUDE RMVOL.INC

RMCACHE_NEEDS   EQU     0 * 256 + 73    ; PM-DOS 0.73: RMDOS 1.08, the
                                        ; first with RMCACHE.SYS's entries
                                        ; (RMCLINK.INC)

_RC     SEGMENT USE16 PUBLIC 'CODE'
        ASSUME  CS:_RC, DS:_RC, ES:NOTHING, SS:NOTHING
        ORG     0

;--- the header (RCC_*, RMDOS.INC) ------------------------------------
rc_head:
        dd      RCC_SIGV
        dw      RCC_VERV
        dw      OFFSET cc_init
        dw      OFFSET cc_xfer
        dw      OFFSET cc_dropdrive
        dw      OFFSET cc_droprange
        dw      OFFSET cc_winexit
        dw      OFFSET cm_api
        dw      OFFSET rc_imgend        ; RCC_IMAGE
rc_paras    dw  0                       ; RCC_PARAS: the park writes it
cmv_last    db  '.'                     ; RCC_LAST: H hit, M miss, W write,
                                        ; . bypassed - RMDOS's E9h trace
            db  0
rc_needs    dw  RMCACHE_NEEDS           ; RCC_NEEDS
rc_headend:
IF (rc_paras - rc_head) NE RCC_PARAS
        .ERR    <RMCACHE.ASM: the header and RCC_* disagree>
ENDIF
IF (cmv_last - rc_head) NE RCC_LAST
        .ERR    <RMCACHE.ASM: the header and RCC_LAST disagree>
ENDIF
IF (rc_needs - rc_head) NE RCC_NEEDS
        .ERR    <RMCACHE.ASM: the header and RCC_NEEDS disagree>
ENDIF
IF (rc_headend - rc_head) NE RCC_LEN
        .ERR    <RMCACHE.ASM: the header is not RCC_LEN long>
ENDIF

        INCLUDE RMCACHE.INC

rc_imgend:                              ; the tables start at the paragraph
                                        ; after this (cm_place)
IF (rc_imgend - rc_head) GT RCC_IMGMAX
        .ERR    <RMCACHE.ASM: the image is past RCC_IMGMAX - RMC_MAXKB would no longer fit after it>
ENDIF
_RC     ENDS
        END
