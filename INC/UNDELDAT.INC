;=====================================================================
; UNDELDAT.INC - X:\RECYCLED\UNDELETE.DAT, the record of the files
;                delete protection kept (PMDOS.INC, DELETE PROTECTION).
;                Included by PMDOS.INC, and by CMD\UNDELETE\UNDEL386.ASM,
;                which reads the file under Windows and has no PMDOS.INC.
;
; An array of UDR_LEN-byte records.  Record 0 is the header; the rest
; are files, used or free, in no particular order - UDR_SEQ is the order
; they were deleted in.  The kept files may hold UNDEL_PCT percent of the
; space that would be free if there were none.
;=====================================================================
UNDEL_PCT       EQU     10

UDH_MAGIC       EQU     00h                     ; 8 bytes, 'PMUNDEL',1Ah
UDH_VERSION     EQU     08h                     ; dw - 1
UDH_RECLEN      EQU     0Ah                     ; dw - UDR_LEN
UDH_NEXTSEQ     EQU     0Ch                     ; dd - the next UDR_SEQ

UDR_FLAGS       EQU     00h                     ; db - UDRF_*
UDR_ATTR        EQU     01h                     ; db - the attributes it had
UDR_SEQ         EQU     04h                     ; dd - smallest = deleted first
UDR_SIZE        EQU     08h                     ; dd - bytes
UDR_CLUS        EQU     0Ch                     ; dd - its first cluster
UDR_DTIME       EQU     10h                     ; dw - when it was deleted,
UDR_DDATE       EQU     12h                     ; dw   DOS time and date
UDR_STORED      EQU     14h                     ; 11 bytes: its name in
                                                ; \RECYCLED, as a directory
                                                ; entry spells it
UDR_SHORT       EQU     20h                     ; its 8.3 name, "NAME.EXT",0
UDR_DIR         EQU     40h                     ; the directory it was in,
                                                ; "\DIR\SUB",0 - no drive
                                                ; letter: that is wherever
                                                ; \RECYCLED is
UDR_DIRMAX      EQU     260
UDR_LONG        EQU     UDR_DIR + UDR_DIRMAX    ; its long name, or "" if it
UDR_LONGMAX     EQU     268                     ; had none
UDR_LEN         EQU     UDR_LONG + UDR_LONGMAX  ; 592

UDRF_USED       EQU     01h                     ; a kept file, not a free slot
