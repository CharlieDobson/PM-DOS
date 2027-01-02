;=====================================================================
; RMNET2.INC - the network redirector SERVER: INT 2Fh AH=11h answered
;              for the kernel's net drives, through the WfW bridge
;
; RMNET.INC is the CLIENT: RMDOS's INT 21h side turns a call on a net
; drive into INT 2Fh AH=11h, with MS-DOS 5's working state in the
; swappable data area.  Something has to be on the far end of that INT,
; and for the kernel's NET USE letters that something is here.
;
; THE PARKED KERNEL STILL HAS THE SHARE.  A letter the kernel had a
; NET USE on (DRV\SMBFS) was marked a net drive at the park (PARK.INC,
; RMDF_NET) and its current directory structure a redirector's here
; (RMINFO.INC, the net pass in rd_sysinit) - in use, redirected, bit 7,
; the way MSCDEX marks the CD-ROM, which is the mark Windows for
; Workgroups leaves to the DOS underneath.  Its SMB session is the
; parked kernel's, kept alive by the bridge's async tick; this server
; reaches it by reading the SDA MS-DOS filled in, packing the kernel's
; own redirector request block (INC\REDIR.INC, the NR_* fields), and
; handing it to PMDOS.386's V86 API - sub-function PDAPI_REDIR, which
; runs one resumable slice through the bridge and answers the request's
; status.  REDIR_PENDING means "not finished this slice": the server
; releases the virtual machine's time slice (INT 2Fh 1680h) so Windows
; and the tick advance the parked stack, then asks again - exactly the
; poll-and-yield loop BA2API.COM proved (BA2b-1).  Windows is never
; paused for it.
;
; RMCD.ASM is the template for the INT 2Fh dispatch and the SEARCHBUF
; layout; NETFS.INC (the kernel's own redirector client) is the field-
; by-field map between a DOS call and the request block.  What is here
; now (BA2b-2a) is enough for DIR: find first/next, disk info, and a
; directory check.  Open/read for TYPE, writes and the rest follow.
;
; Included by RMDOS.ASM after RMINFO.INC (which has the SDA offsets and
; calls n2_serve from i2F_net) and RMNET.INC.
;=====================================================================

;--- the request block (INC\REDIR.INC), the fields this server uses ---
NR_OP           EQU     0
NR_DRIVE        EQU     4
NR_HANDLE       EQU     8               ; the driver's open-file handle, in and out
NR_STATUS       EQU     12
NR_POSLO        EQU     16              ; a read's or write's file position
NR_POSHI        EQU     20              ; ...its high dword (0 for files < 4GB)
NR_COUNT        EQU     24              ; a find's next index / a read or write's count
NR_RESULT       EQU     28              ; bytes a read moved
NR_SIZELO       EQU     32
NR_SIZEHI       EQU     36
NR_ATTR         EQU     40
NR_TIMEDATE     EQU     44              ; (date << 16) | time
NR_BUFPTR       EQU     48              ; a read's destination, a flat linear address
NR_GEN          EQU     52              ; a find's listing id, in and out
NR_OWNER        EQU     56              ; LCK: whose call (n2_owner, RMNET3.INC)
NR_SPARE        EQU     60              ; open: 0 = open existing (no create)
NR_PATH         EQU     64              ; char[260]
NR_NAME         EQU     340             ; char[16], the 8.3 name a find returns
NR_SHARE        EQU     420             ; char[80], MOUNT's share - reused for
                                        ; RENAME's new name (a DOS path fits)
NR_SIZE         EQU     692

REDIR_FINDFIRST EQU     3
REDIR_FINDNEXT  EQU     4
REDIR_OPEN      EQU     5
REDIR_READ      EQU     6
REDIR_WRITE     EQU     7
REDIR_CLOSE     EQU     8
REDIR_DELETE    EQU     10
REDIR_MKDIR     EQU     11
REDIR_RMDIR     EQU     12
REDIR_RENAME    EQU     13
REDIR_INFO      EQU     9               ; NR_SIZELO/HI, NR_POSLO/HI, NR_COUNT, NR_RESULT
REDIR_ISDIR     EQU     14
REDIR_GETATTR   EQU     15              ; NR_PATH's attribute byte -> NR_ATTR
REDIR_SETATTR   EQU     20              ; NR_PATH's attributes from NR_ATTR
REDIR_UNC       EQU     21              ; the drive's "\\server\share" -> NR_PATH
REDIR_LOCK      EQU     22              ; LCK: 5Ch (n2_lockin, RMNET3.INC)
REDIR_ENDED     EQU     23              ; LCK: NR_OWNER has ended (n2_endin)
REDIR_RESUME    EQU     1000h
REDIR_PENDING   EQU     0FFh
N2_SRCH_FILTER  EQU     80h             ; SMBFS: a directory search (native's SRCH_FILTER)
N2_DATASIZE     EQU     512             ; the read bounce buffer, in RMDOS's own segment
                                        ; (below 1MB, identity-mapped, so SMBFS can write
                                        ; it in the bridge window); a read is chunked to it
                                        ; - small, as RMDOS's whole image must fit one 64K
                                        ; segment (PARK_RMPARAS); raise it for speed later

;--- PMDOS.386's V86 API ---------------------------------------------
; PMDOS.386 is built apart from RMDOS: a change to these calls means
; updating PMDOS.386 too (the note above BRG_SIGVAL in INC\PMDOS.INC).
N2_DEVID        EQU     504Dh           ; the VxD's device id ("PM")
N2_PDAPI_REDIR  EQU     1               ; the redirector sub-function
N2_PDAPI_XBUF   EQU     4               ; ...and the transfer buffer's size (0.72)

;--- A WEDGED OP GIVES UP, IT DOES NOT HANG: after N2_WAITMAX ticks of
;--- the BIOS clock (n2_waited, RMNET3.INC), in a box and in real mode
;--- alike, and the call fails N2_ELOST, 59, DOS's "unexpected network
;--- error" - what PMDOS.386 answers a poll for an op it no longer has.
;--- It was 60,000 polls until 2026-12-22 (OP56, PART 7).  A count: 65 s
;--- in QEMU while each poll ran a slice of the op, and 12.4 s while
;--- PMDOS.386 only said "poll again", the driver still busy with an op
;--- given up before - and then the call said "ok" with nothing done.
;--- On a faster machine, less.  The limit has to be above the longest
;--- one call SMBFS makes with its own waits: up to 40 s to make a lost
;--- connection again (two connects of 5 s, SMB2's try first, and five
;--- requests of 6 s), the call's own requests (6 s each, a held one
;--- NET_BREAK_WAIT_MS, 60 s), and, when the connection ends under it,
;--- the same again once - about 250 s if every wait ran to its end.
;--- So five minutes, counted twice: while the call waits for the
;--- driver to finish an earlier op, and again from the first poll that
;--- runs its own.
N2_WAITMAX      EQU     5462            ; 300 s of 18.2065 ticks
N2_ELOST        EQU     59              ; PMDOS.386's PD_ELOST

;--- the 21-byte search state this server keeps in SEARCHBUF ----------
; SS_DRIVE is 80h + the one-based letter, as RMDOS reads it to know a
; redirector's search (cd_mine's cdm_next); the rest is ours to resume
; the listing - the driver's listing id and the next index.
N2S_DRIVE       EQU     0               ; db  81h + letter
N2S_GEN         EQU     1               ; dd  the listing id (NR_GEN)
N2S_IDX         EQU     5               ; dd  the next index (NR_COUNT)
N2S_LEN         EQU     21

N2_ERR_NOMORE   EQU     18              ; no more files (DOS's own)

;=====================================================================
; n2_serve - INT 2Fh AH=11h, AL != 0, jumped to from i2F_net.  The
; caller's registers are live and the interrupt frame [IP][CS][FLAGS]
; is on the stack; DS is the caller's.  If the call is one of ours it
; is answered and returned with RETF 2 (CF and AX the result, as MS-DOS
; returns a redirector call); if not, it is failed ERR_FUNC the way
; i2F_net did before, so a redirector drive nobody serves is unchanged.
;=====================================================================
n2_serve:
        sti                             ; the op waits on the network; the
        cld                             ; interrupt was taken with these off
        push    ds
        push    es
        push    cs
        pop     ds                      ; DS = ours; ES set per handler
        cmp     al,1Bh
        je      n2sv_cds
        cmp     al,0Ch
        je      n2sv_cds
        cmp     al,05h
        je      n2sv_cds
        cmp     al,16h
        je      n2sv_cds                ; open: by THISCDS (the SFT is not filled yet)
        cmp     al,17h
        je      n2sv_cds                ; create: likewise
        cmp     al,1Ch
        je      n2sv_next
        cmp     al,06h
        je      n2sv_sft                ; close: by the SFT's signature
        cmp     al,08h
        je      n2sv_sft                ; read:  by the SFT's signature
        cmp     al,09h
        je      n2sv_sft                ; write: by the SFT's signature
        cmp     al,07h
        je      n2sv_sft                ; commit: by the SFT's signature
        cmp     al,21h
        je      n2sv_sft                ; seek from end: by the SFT's signature
        cmp     al,13h
        je      n2sv_cds                ; delete: by THISCDS (a path, not a file)
        cmp     al,03h
        je      n2sv_cds                ; make directory
        cmp     al,01h
        je      n2sv_cds                ; remove directory
        cmp     al,11h
        je      n2sv_cds                ; rename: by THISCDS (two paths)
        cmp     al,0Fh
        je      n2sv_cds                ; get attributes: by THISCDS (a path)
        cmp     al,0Eh
        je      n2sv_cds                ; set attributes: likewise
        cmp     al,0Ah
        je      n2_lockin               ; LCK: lock, by the SFT (RMNET3.INC)
        cmp     al,1Dh
        je      n2_endin                ; LCK: a process's end (RMNET3.INC)
        ; 111Eh, 5Fh's list, is NOT served, on purpose.  Answering 5F02h
        ; with the kernel's letters (tried 2026-11-27) told Windows' *DOSNET
        ; at start-up that a real-mode network was there, and from then on
        ; every call Windows made on the letter took about 0.6 s longer: a
        ; 1.44MB copy from 7 to 59 seconds, QEMU and 86Box alike.  Windows
        ; programs get the share's name from PMNET.DRV instead (n2_uncapi).
        jmp     n2_notours              ; a redirector call we do not serve
n2sv_cds:
        call    n2_cdsletter            ; ZF + n2_letter if THISCDS is ours
        jnz     n2_notours
        jmp     n2_dispatch
n2sv_next:
        call    n2_nextletter           ; ZF + n2_letter if SS_DRIVE (ES:DI) is ours
        jnz     n2_notours
        jmp     n2_dispatch
n2sv_sft:
        call    n2_sftmine              ; ZF + n2_letter if ES:DI is one of our files
        jnz     n2_notours
n2_dispatch:
        cmp     al,1Bh
        je      n2_findfirst
        cmp     al,1Ch
        je      n2_findnext
        cmp     al,0Ch
        je      n2_diskinfo
        cmp     al,16h
        je      n2_open
        cmp     al,17h
        je      n2_open
        cmp     al,06h
        je      n2_close
        cmp     al,08h
        je      n2_read
        cmp     al,09h
        je      n2_write
        cmp     al,07h
        je      n2_commit               ; RMNET3.INC
        cmp     al,21h
        je      n2_seekend
        cmp     al,13h
        je      n2_delete
        cmp     al,03h
        je      n2_mkdir
        cmp     al,01h
        je      n2_rmdir
        cmp     al,11h
        je      n2_rename
        cmp     al,0Fh
        je      n2_getattr
        cmp     al,0Eh
        je      n2_setattr              ; RMNET3.INC, behind the slots
        jmp     n2_chdir                ; al = 05h

n2_notours:
        mov     ax,ERR_FUNC
        jmp     short n2_refuse
n2_fail:                                ; AX = the error already
        mov     byte ptr cs:[rd_n2no],1 ; for 59h's locus (rs_end)
n2_refuse:
        pop     es
        pop     ds
        stc
        retf    2
n2_ok:
        pop     es
        pop     ds
        clc
        retf    2

;---------------------------------------------------------------------
; 1Bh FIND FIRST - the SDA's name (WFP_START) and search attribute
; (SATTRIB), the first match into SEARCHBUF (as DOS points the DTA).
;---------------------------------------------------------------------
n2_findfirst:
        mov     al,REDIR_FINDFIRST
        call    n2_reqop
        ; the path, after the "X:" prefix, out of the SDA - by
        ; n2_setpath, as every other call's is.  This had an older
        ; copy of that loop whose NUL, for a name of 260 characters,
        ; went one byte past the field.
        call    n2_setpath
        push    es
        mov     es,word ptr [rd_lowseg]
        movzx   eax,byte ptr es:[RL_SDA+SD_SATTR]
        pop     es
        or      al,N2_SRCH_FILTER               ; a directory search, as native net_find
        mov     dword ptr [n2_req+NR_ATTR],eax
        call    n2_do
        jc      nff_nofile
        call    n2_fillsrch
        jmp     n2_ok
        ; THE ANSWER IS THE CALL'S: $FIND_FIRST hands a redirector's code
        ; straight back (DOS4SRC dos\search.asm), so it has to be DOS's
        ; own - nothing matched 18, as on a disk, and a directory that is
        ; not there 3.  This said 2 for both, and for "O:\" (18 too).
        ; A LISTING THAT BROKE OFF (21) is the critical error "not ready",
        ; reading, Retry and Fail, as the kernel's net_find raises it and
        ; Microsoft's redirector does (rd_ncrit): a Retry lists again, a
        ; Fail is 83, which the client makes 18 (rd_netout).  Anything
        ; else - 54 for a server that is gone - goes back as it is, for
        ; the client to narrow.
nff_nofile:
        cmp     ax,ERR_NOTRDY
        je      nff_broke               ; RMNET3.INC
        cmp     ax,ERR_NOFILE
        jne     n2_fail                 ; 3, or the driver's own reason
        mov     ax,N2_ERR_NOMORE
        jmp     n2_fail

;---------------------------------------------------------------------
; 1Ch FIND NEXT - ES:DI = SEARCHBUF, the 21-byte state the client copied
; back (our listing id and next index in it).
;---------------------------------------------------------------------
n2_findnext:
        mov     eax,dword ptr es:[di+N2S_GEN]
        mov     [n2_savegen],eax
        mov     eax,dword ptr es:[di+N2S_IDX]
        test    eax,eax                                 ; no listing is that long
        js      nfn_nomore
        mov     [n2_saveidx],eax
        mov     al,REDIR_FINDNEXT
        call    n2_reqop
        mov     eax,[n2_savegen]
        mov     dword ptr [n2_req+NR_GEN],eax
        mov     eax,[n2_saveidx]
        mov     dword ptr [n2_req+NR_COUNT],eax
        call    n2_do
        jc      nfn_nomore
        call    n2_fillsrch
        jmp     n2_ok
nfn_nomore:
        mov     ax,N2_ERR_NOMORE
        jmp     n2_fail

;---------------------------------------------------------------------
; 0Ch DISK INFO - the server's figures (REDIR_INFO), as the kernel's own
; net_info gives them (NETFS.INC): 32K clusters of 64 sectors, 512 bytes
; a sector, in 16-bit counts - so a share over 2GB says 2GB, as on
; MS-DOS 7.  A server that will not say gets 65,535 clusters, all free.
;---------------------------------------------------------------------
n2_diskinfo:
        push    esi
        push    edi
        mov     al,REDIR_INFO
        call    n2_reqop
        call    n2_do
        jc      ndi_why                         ; RMNET3.INC
        mov     eax,dword ptr [n2_req+NR_COUNT]         ; sectors per unit
        mul     dword ptr [n2_req+NR_RESULT]            ; x bytes per sector
        jc      ndi_guess
        or      eax,eax
        jz      ndi_guess
        mov     ebx,eax                                 ; EBX = bytes per unit
        mov     esi,dword ptr [n2_req+NR_SIZELO]
        mov     edi,dword ptr [n2_req+NR_SIZEHI]
        call    n2_clus
        push    ax                                      ; total clusters
        mov     esi,dword ptr [n2_req+NR_POSLO]
        mov     edi,dword ptr [n2_req+NR_POSHI]
        call    n2_clus
        mov     dx,ax                                   ; free clusters
        pop     bx
        jmp     short ndi_out
ndi_guess:
        mov     bx,0FFFFh               ; total clusters
        mov     dx,0FFFFh               ; free clusters
ndi_out:
        mov     al,64                   ; sectors per cluster
        mov     ah,0F8h                 ; media
        mov     cx,512                  ; bytes per sector
        pop     edi
        pop     esi
        jmp     n2_ok

; EDI:ESI = allocation units, EBX = bytes per unit -> AX = 32K clusters,
; at most 0FFFFh.  ECX and EDX are lost.
n2_clus:
        mov     eax,edi
        mul     ebx                     ; the high units' bytes
        or      edx,edx
        jnz     n2c_full
        mov     ecx,eax
        mov     eax,esi
        mul     ebx                     ; the low units' bytes
        add     edx,ecx
        jc      n2c_full
        shrd    eax,edx,15              ; bytes -> 32K clusters
        shr     edx,15
        or      edx,edx
        jnz     n2c_full
        cmp     eax,0FFFFh
        jbe     n2c_out
n2c_full:
        mov     ax,0FFFFh
n2c_out:
        ret

;---------------------------------------------------------------------
; 05h CHDIR - is the SDA's name a directory?  The server says
; (REDIR_ISDIR); DOS makes it the drive's current directory when it is.
;---------------------------------------------------------------------
n2_chdir:
        mov     al,REDIR_ISDIR
        jmp     n2_pathop

;---------------------------------------------------------------------
; 1113h DELETE / 1103h MAKE DIRECTORY / 1101h REMOVE DIRECTORY - a call
; that names a path and gives back nothing but whether it worked.  The
; SDA's WFP_START names it (the client's net_canon put the canonicalized
; name there, THISCDS the drive); the server copies the path, past its
; "X:" prefix, and runs the one op the driver does for it.  The driver
; answers 0 or an access error, which becomes the DOS error in AX - but
; a delete of a file open elsewhere (32) is asked about (n2_pathno).
;---------------------------------------------------------------------
n2_delete:
        mov     al,REDIR_DELETE
        jmp     n2_pathop
n2_mkdir:
        mov     al,REDIR_MKDIR
        jmp     n2_pathop
n2_rmdir:
        mov     al,REDIR_RMDIR
        jmp     short n2_pathop

;---------------------------------------------------------------------
; 110Fh GET ATTRIBUTES - the same shape, and the attribute byte in AX
; when it worked: the kernel's own 4300h on a net drive asks the driver
; the same question (NETFS.INC, net_attr).  File Manager reads a file's
; attributes before it copies it and for File > Properties; unserved,
; its copies off a net drive stopped with "Invalid MS-DOS function"
; (2026-11-26).  110Eh, setting them, is in RMNET3.INC.
;---------------------------------------------------------------------
n2_getattr:
        mov     al,REDIR_GETATTR
n2_pathop:                              ; AL = the REDIR_* op
        mov     byte ptr [n2_pathfn],al         ; (the dword's rest stays 0)
        call    n2_reqop
        call    n2_setpath
        call    n2_do                           ; AX = why, on failure
        jc      n2_pathno                       ; (RMNET3.INC)
        cmp     dword ptr [n2_pathfn],REDIR_GETATTR
        jne     n2_ok
        movzx   ax,byte ptr [n2_req+NR_ATTR]
        jmp     n2_ok

;---------------------------------------------------------------------
; 1111h RENAME - the SDA names both: the old name at WFP_START (SD_WFP)
; and the new one at REN_WFP (SD_RENWFP), each "D:\NAME".  The old goes
; in NR_PATH and the new in NR_SHARE (REDIR.H reuses the MOUNT-only share
; field for it - a DOS path fits its 80 bytes), both past the "X:" prefix.
; One REDIR_RENAME op; the driver moves it within the share.
;---------------------------------------------------------------------
n2_rename:
        mov     al,REDIR_RENAME
        call    n2_reqop
        call    n2_setpath                      ; SD_WFP+2 -> NR_PATH (old)
        ; the new name: SD_RENWFP+2 -> NR_SHARE
        push    si
        push    di
        push    cx
        push    ax
        push    es
        mov     es,word ptr [rd_lowseg]
        mov     si,word ptr es:[RL_SDA+SD_RENWFP]
        add     si,2                            ; past "N:"
        mov     di,OFFSET n2_req + NR_SHARE
        mov     cx,79                           ; room for the NUL in char[80]
nrn_copy:
        mov     al,es:[si]
        or      al,al
        jz      nrn_term
        mov     [di],al
        inc     si
        inc     di
        dec     cx
        jnz     nrn_copy
nrn_term:
        mov     byte ptr [di],0
        pop     es
        pop     ax
        pop     cx
        pop     di
        pop     si
        call    n2_do                           ; AX = why, on failure
        jc      n2_renno                        ; (RMNET3.INC)
        jmp     n2_ok

;---------------------------------------------------------------------
; n2_setpath - copy the SDA's path (WFP_START), past its "X:" prefix,
; into n2_req+NR_PATH, bounded to the field.  DS = ours.  Registers kept.
;---------------------------------------------------------------------
n2_setpath:
        push    si
        push    di
        push    cx
        push    ax
        push    es
        mov     es,word ptr [rd_lowseg]
        mov     si,word ptr es:[RL_SDA+SD_WFP]
        add     si,2                            ; past "N:"
        mov     di,OFFSET n2_req + NR_PATH
        mov     cx,259                          ; room for the NUL in char[260]
nsp_copy:
        mov     al,es:[si]
        or      al,al
        jz      nsp_term
        mov     [di],al
        inc     si
        inc     di
        dec     cx
        jnz     nsp_copy
nsp_term:
        mov     byte ptr [di],0
        pop     es
        pop     ax
        pop     cx
        pop     di
        pop     si
        ret

;---------------------------------------------------------------------
; 1116h OPEN / 1117h CREATE - ES:DI = a fresh SFT (RMDOS allocated it,
; the mode set, busy).  The SDA's WFP_START names the file.  Open it on
; the server and fill the SFT: our signature in SFT_DEVPTR (so read and
; close know it is ours), the driver's handle in SFT_START, and the size,
; time and attribute the driver returned.  3Dh opens an existing file
; (NR_SPARE 0); 3Ch/5Bh create or truncate it (NR_SPARE 1).  The SFT's
; mode goes as it is - access and sharing, which the server keeps - and a
; create's attributes with it (RMNET3.INC, n2_opath and n2o_why).
;
; A FILE OF 4GB OR MORE opens for reading only, with a size of FFFFFFFFh
; and the read-only bit the driver lists it with - for writing it is 5,
; and the server's handle goes back - as the kernel's own open holds one
; (NETFS.INC, net_newsft, says why).  Until 2026-12-12 it was its size
; less 4GB, and writable.
;---------------------------------------------------------------------
n2_open:
        mov     byte ptr [n2_crdisp],0
        cmp     al,17h
        jne     n2o_nocreate
        call    n2_crwhich                      ; create or empty, or 5Bh's
n2o_nocreate:                                   ; create only (RMNET3.INC)
        mov     word ptr [n2_sftptr],di
        mov     word ptr [n2_sftptr+2],es
        movzx   eax,word ptr es:[di+SFT_MODE]
        and     eax,7Fh                         ; access and sharing (REDIR.H)
        call    n2_reqzero
        mov     dword ptr [n2_req+NR_OP],REDIR_OPEN
        mov     dword ptr [n2_req+NR_COUNT],eax         ; the open mode
        movzx   eax,byte ptr [n2_crdisp]
        mov     dword ptr [n2_req+NR_SPARE],eax         ; disposition
        call    n2_opath                        ; the name, a create's attributes
        call    n2_pdapi
        jc      n2o_fail
        mov     ax,word ptr [n2_req+NR_STATUS]  ; the driver's DOS error: 80
        or      ax,ax                           ; for 5Bh's file that is
        jnz     n2o_why                         ; there, 5 or 32 for a refusal
        les     di,dword ptr [n2_sftptr]
        cmp     dword ptr [n2_req+NR_SIZEHI],0
        jne     n2o_big                         ; 4GB or more (RMNET3.INC)
n2o_sized:
        movzx   ax,byte ptr [n2_letter]                 ; the net letter in bits 0-5, so
        or      ax,8040h                                ; read and close recover the drive;
        mov     word ptr es:[di+SFT_DEVINFO],ax         ; bit 15 set, bit 7 clear = sft_isnet
        mov     word ptr es:[di+SFT_DEVPTR],OFFSET n2_sig
        mov     ax,cs
        mov     word ptr es:[di+SFT_DEVPTR+2],ax
        mov     eax,dword ptr [n2_req+NR_HANDLE]
        mov     dword ptr es:[di+SFT_START],eax         ; the driver's handle
        mov     eax,dword ptr [n2_req+NR_SIZELO]
        mov     dword ptr es:[di+SFT_SIZE],eax
        mov     dword ptr es:[di+SFT_POS],0
        mov     eax,dword ptr [n2_req+NR_TIMEDATE]
        mov     word ptr es:[di+SFT_TIME],ax
        shr     eax,16
        mov     word ptr es:[di+SFT_DATE],ax
        mov     al,byte ptr [n2_req+NR_ATTR]
        mov     byte ptr es:[di+SFT_ATTR],al
        jmp     n2_ok
n2o_fail:
        mov     ax,ERR_NOFILE
        jmp     n2_fail

;---------------------------------------------------------------------
; READ AND WRITE ARE ONE TRIP LOOP: a request for the next piece at the
; file's position, the piece moved straight to or from the caller's
; buffer when the bridge can reach it (n2_dirmax) and through n2_data
; when it cannot.  What stays each one's own: which way the bytes are
; copied around the trip, read stopping at a zero answer and write at a
; short one, and write growing the file.  They were written out twice
; until 2026-11-30.
;
; n2_rwbegin - ES:DI = the SFT, CX = the count: the SFT, its driver
;              handle, the count, the file position (BYTPOS) and the
;              caller's buffer (the SDA's DTA) kept, nothing done yet,
;              and n2_dmax = what one trip may carry straight to or from
;              that buffer (0: through n2_data).  EAX, ECX lost.
;---------------------------------------------------------------------
n2_rwbegin:
        mov     word ptr [n2_sftptr],di
        mov     word ptr [n2_sftptr+2],es
        mov     eax,dword ptr es:[di+SFT_START]
        mov     [n2_handle],eax
        movzx   eax,cx
        mov     [n2_total],eax
        push    es
        mov     es,word ptr [rd_lowseg]
        mov     eax,dword ptr es:[RL_SDA+SD_BYTPOS]
        mov     [n2_pos],eax
        mov     ax,word ptr es:[RL_SDA+SD_DTA]
        mov     word ptr [n2_uptr],ax
        mov     ax,word ptr es:[RL_SDA+SD_DTA+2]
        mov     word ptr [n2_uptr+2],ax
        pop     es
        mov     dword ptr [n2_done],0
        movzx   eax,word ptr [n2_uptr+2]                ; the caller's buffer, flat
        shl     eax,4
        movzx   ecx,word ptr [n2_uptr]
        add     eax,ecx
        mov     [n2_uflat],eax
        mov     ecx,[n2_total]
        call    n2_dirmax
        mov     [n2_dmax],eax
        ret

;--- n2_rwnext - the next trip: EAX = n2_chunk = what is left, no more
;--- than a trip carries; ZF when nothing is left.  ECX lost.
;--- NO FURTHER THAN FFFFFFFFh, a file of 4GB or more's size (n2_open):
;--- there a read is at its end and a write is short, as the kernel's
;--- net_rw stops (NETFS.INC says why).  The position is 32 bits, and
;--- until 2026-12-12 a trip that ended at 4GB went on from the file's
;--- first byte.
n2_rwnext:
        mov     eax,[n2_total]
        sub     eax,[n2_done]
        jz      nrw_out
        mov     ecx,[n2_pos]
        add     ecx,[n2_done]
        not     ecx                                     ; ECX = what lies below
        cmp     eax,ecx                                 ; FFFFFFFFh
        jbe     nrw_below
        mov     eax,ecx
nrw_below:
        mov     ecx,[n2_dmax]                           ; straight to or from the
        or      ecx,ecx                                 ; caller, or n2_data's
        jnz     nrw_cap
        mov     ecx,N2_DATASIZE
nrw_cap:
        cmp     eax,ecx
        jbe     nrw_chunk
        mov     eax,ecx
nrw_chunk:
        mov     [n2_chunk],eax
        or      eax,eax                                 ; ZF clear: there is some
nrw_out:
        ret

;--- n2_rwbuf - EAX = where this trip's bytes go or come from, flat: the
;--- caller's buffer past what is done, or n2_data.  Nothing else changed.
n2_rwbuf:
        mov     eax,[n2_uflat]
        add     eax,[n2_done]
        cmp     dword ptr [n2_dmax],0
        jne     nrb_out
        xor     eax,eax
        mov     ax,cs
        shl     eax,4
        add     eax,OFFSET n2_data
nrb_out:
        ret

;--- n2_rwtrip - EBX = REDIR_READ or REDIR_WRITE, EAX = n2_rwbuf's
;--- address: the request for n2_chunk bytes at the position plus what is
;--- done, sent.  -> EAX = what the driver moved, never more than
;--- n2_chunk, ZF when that is 0; or CF and AX = why the trip failed (the
;--- bridge, the server - n2_do).  ECX lost.
;---
;--- A FAILED TRIP IS THE CALL'S FAILURE, as a redirector's read and
;--- write fail under MS-DOS: until 2026-12-08 it was taken for the end
;--- of the file (a read) or a full disk (a write), and a read on a
;--- handle whose server had gone answered "nothing left" with no error.
;---
;--- NR_SIZELO SAYS WHAT IS LEFT OF THE CALL, this trip's bytes and the
;--- ones after (2026-12-23).  SMBFS asks the server about another
;--- program's lock over that whole range before a write's first byte
;--- goes (DRV\SMBFS\SMBFS.C, do_write), so a lock past the first trip
;--- refuses the call with nothing written, as Windows for Workgroups'
;--- one request is refused (FS63.TXT D9).  Until then the first 32K went
;--- in before the trip that met the lock failed.  A read's is not used.
n2_rwtrip:
        push    eax
        call    n2_reqzero
        mov     dword ptr [n2_req+NR_OP],ebx
        mov     eax,[n2_handle]
        mov     dword ptr [n2_req+NR_HANDLE],eax
        mov     eax,[n2_pos]
        add     eax,[n2_done]
        mov     dword ptr [n2_req+NR_POSLO],eax
        mov     eax,[n2_total]                          ; what is left of the
        sub     eax,[n2_done]                           ; call from here on
        mov     dword ptr [n2_req+NR_SIZELO],eax        ; (below)
        mov     eax,[n2_chunk]
        mov     dword ptr [n2_req+NR_COUNT],eax
        pop     eax
        mov     dword ptr [n2_req+NR_BUFPTR],eax
        call    n2_do
        jc      nrt_fail                                ; AX = why
        mov     eax,dword ptr [n2_req+NR_RESULT]
        cmp     eax,[n2_chunk]                          ; never more than was asked:
        jbe     nrt_out                                 ; the copies are sized by it
        mov     eax,[n2_chunk]
nrt_out:
        or      eax,eax                                 ; (CF clear)
nrt_fail:
        ret

;---------------------------------------------------------------------
; 1108h READ - ES:DI = the SFT, the SDA's DTA = where the data goes,
; BYTPOS = the file position, CX = the count.  Each trip's bytes land in
; the caller's buffer, straight or through n2_data; a short trip is the
; end of the file.  The SFT's position advances; CX answers what was
; read.
;---------------------------------------------------------------------
n2_read:
        call    n2_rwbegin
nrd_loop:
        call    n2_rwnext
        jz      nrd_end
        call    n2_rwbuf
        mov     ebx,REDIR_READ
        call    n2_rwtrip                               ; -> EAX = bytes read
        jc      nrd_fail                                ; RMNET3.INC
        jz      nrd_end
        cmp     dword ptr [n2_dmax],0
        jne     nrd_moved                               ; already in the caller's buffer
        push    es                                      ; copy the chunk to the caller
        mov     es,word ptr [n2_uptr+2]
        mov     di,word ptr [n2_uptr]
        add     di,word ptr [n2_done]
        mov     si,OFFSET n2_data
        mov     cx,ax                                   ; the bytes read (<= N2_DATASIZE)
        cld
        rep     movsb
        pop     es
nrd_moved:
        add     [n2_done],eax
        cmp     eax,[n2_chunk]
        jb      nrd_end                                 ; short: end of file
        jmp     nrd_loop
nrd_end:
        les     di,dword ptr [n2_sftptr]
        mov     eax,[n2_done]
        add     dword ptr es:[di+SFT_POS],eax
        mov     cx,word ptr [n2_done]
        jmp     n2_ok

;---------------------------------------------------------------------
; 1109h WRITE - ES:DI = the SFT, the SDA's DTA = the source, BYTPOS the
; file position, CX the count (the mirror of read).  Each trip's bytes
; come from the caller's buffer, straight or copied into n2_data first.
; The SFT's position advances, its size grows past the old end, and CX
; answers what was written - a count short of what was asked is how DOS
; learns the disk is full.
;---------------------------------------------------------------------
n2_write:
        call    n2_rwbegin
        cmp     dword ptr [n2_total],0
        jne     nwr_loop
        ; A WRITE OF NOTHING CUTS THE FILE AT THE POSITION, or stretches it
        ; to there, as MS-DOS's own write does: one request for 0 bytes,
        ; which the driver turns into the server's end of file, and the
        ; file's size is the position after it.  Until 2026-11-30 nothing
        ; was sent and the file kept its length.
        mov     al,REDIR_WRITE
        call    n2_reqop
        mov     eax,[n2_handle]
        mov     dword ptr [n2_req+NR_HANDLE],eax
        mov     eax,[n2_pos]
        mov     dword ptr [n2_req+NR_POSLO],eax
        call    n2_do                                   ; AX = why, on failure
        jc      n2_fail
        les     di,dword ptr [n2_sftptr]
        mov     eax,[n2_pos]
        mov     dword ptr es:[di+SFT_SIZE],eax
        call    n2_wrote
        xor     cx,cx
        jmp     n2_ok
nwr_loop:
        call    n2_rwnext
        jz      nwr_end
        cmp     dword ptr [n2_dmax],0
        jne     nwr_buf                                 ; straight: nothing to copy
        ; this chunk from the caller's buffer into the bounce buffer; the
        ; our-segment reads take a CS override, so the order in which DS
        ; is reloaded to the source segment does not matter
        push    ds
        push    es
        mov     si,word ptr cs:[n2_uptr]
        add     si,word ptr cs:[n2_done]
        mov     cx,word ptr cs:[n2_chunk]
        mov     di,OFFSET n2_data
        push    cs
        pop     es                                      ; ES:DI = ours:n2_data
        mov     ds,word ptr cs:[n2_uptr+2]              ; DS:SI = the caller's buffer
        cld
        rep     movsb
        pop     es
        pop     ds
nwr_buf:
        call    n2_rwbuf
        mov     ebx,REDIR_WRITE
        call    n2_rwtrip                               ; -> EAX = bytes written
        jc      nwr_fail                                ; RMNET3.INC
        jz      nwr_end
        add     [n2_done],eax
        cmp     eax,[n2_chunk]
        jb      nwr_end                                 ; short: the disk is full
        jmp     nwr_loop
nwr_end:
        les     di,dword ptr [n2_sftptr]
        mov     eax,[n2_done]
        add     dword ptr es:[di+SFT_POS],eax
        or      eax,eax                                 ; no byte moved (a full disk,
        jz      nwr_sized                               ; FFFFFFFFh): nothing grew
        mov     eax,dword ptr es:[di+SFT_POS]           ; grow the file past the old end
        cmp     eax,dword ptr es:[di+SFT_SIZE]
        jbe     nwr_sized
        mov     dword ptr es:[di+SFT_SIZE],eax
nwr_sized:
        call    n2_wrote
        mov     cx,word ptr [n2_done]
        jmp     n2_ok

;--- n2_wrote - ES:DI = one of our files, written (a write of nothing,
;--- which cuts, included).  The flags word says so, as WfW's redirector
;--- says it (4400h 000Ah for K:, measured, SFT36.TXT N2), and a 5701h
;--- date before it is forgotten: the close dates the file by the clock,
;--- as WfW's CLOSE does after write, 5701h, write (measured).  Its own
;--- SFF_WRITTEN and SFF_N2DATE are n2_close's to read (a redirector's
;--- entry keeps what it likes in the bytes DOS's own files keep SFF_* in,
;--- RMFILE.INC).  The 5701h date was NF_NODATE, in DOS's word, until
;--- 2026-12-21, where WfW's 440Ah shows no such bit (AFTER-REVIEW item
;--- 50 S2; fn57).
n2_wrote:
        and     byte ptr es:[di+SFT_DEVINFO],NOT NF_CLEAN AND 0FFh
        and     byte ptr es:[di+SFT_FLAGS],NOT SFF_N2DATE AND 0FFh
        or      byte ptr es:[di+SFT_FLAGS],SFF_WRITTEN
        ret

;---------------------------------------------------------------------
; 1106h CLOSE - ES:DI = the SFT.  Close the driver's handle, then drop
; the reference count, freeing the entry at nought (the redirector's
; job: MS-DOS hands a network close over whole - RMFILE2.INC, srl_net).
;---------------------------------------------------------------------
n2_close:
        mov     word ptr [n2_sftptr],di
        mov     word ptr [n2_sftptr+2],es
        ; WRITTEN, AND NO 5701h DATE: DATED BY THE CLOCK AT EVERY CLOSE, a
        ; copy's too, as WfW's redirector dates the entry: 5700h through
        ; the original after a 45h copy that wrote has closed gives the
        ; copy's close's time, and the last CLOSE sends the clock at that
        ; close (measured, DUPDT.TXT N2 and N4, SFT36.TXT).  Until
        ; 2026-12-21 the open's time stayed, and the last close sent none:
        ; the server kept the time of the last write.
        test    byte ptr es:[di+SFT_FLAGS],SFF_WRITTEN
        jz      ncl_dated
        test    byte ptr es:[di+SFT_FLAGS],SFF_N2DATE
        jnz     ncl_dated
        call    rd_stamp                        ; -> AX time, DX date
        mov     word ptr es:[di+SFT_TIME],ax
        mov     word ptr es:[di+SFT_DATE],dx
ncl_dated:
        ; DROP ONE REFERENCE AND CLOSE THE SERVER FILE ONLY ON THE LAST ONE.
        ; A DUP shares the entry and the one server handle (COMMAND redirects
        ; a command's output by opening the file, FORCEDUP'ing it onto stdout
        ; and closing the original); if this closed the server file on that
        ; first close, the surviving handle's writes would fail with "invalid
        ; handle".  MS-DOS hands every net close here whole (DOS4SRC
        ; dos/close.asm), so the count is ours to keep.
        dec     word ptr es:[di+SFT_REF]
        jg      ncl_done                        ; others still hold it: keep open
        mov     word ptr es:[di+SFT_REF],0
        mov     eax,dword ptr es:[di+SFT_START]
        call    n2_reqzero
        mov     dword ptr [n2_req+NR_OP],REDIR_CLOSE
        mov     dword ptr [n2_req+NR_HANDLE],eax
        ; 5701h DATED IT (fn57, f57_netset; SFF_N2DATE): the date goes to
        ; the server with the close, as MS-DOS leaves it to a redirector's
        ; close to do.  Without it the file kept the time of its last
        ; write, and every copy File Manager made onto a share was dated
        ; when it was made.  WRITTEN: the clock's, stamped above.
        test    byte ptr es:[di+SFT_FLAGS],SFF_N2DATE
        jnz     ncl_date
        test    byte ptr es:[di+SFT_FLAGS],SFF_WRITTEN
        jz      ncl_send
ncl_date:
        mov     ax,word ptr es:[di+SFT_DATE]
        shl     eax,16
        mov     ax,word ptr es:[di+SFT_TIME]
        mov     dword ptr [n2_req+NR_TIMEDATE],eax
ncl_send:
        call    n2_pdapi
ncl_done:
        jmp     n2_ok

;---------------------------------------------------------------------
; 1121h SEEK FROM END - ES:DI = the SFT, CX:DX = the signed offset from
; the end.  DOS asks the redirector this only for a net file opened deny-
; none or deny-read, where another writer might have moved the end since
; it was opened (RMFILE2.INC fn42).  The native kernel answers a seek
; from end straight from the entry's size (INT21.INC f42_end), with no
; re-query, so this does the same: the end is SFT_SIZE, the new position
; is SFT_SIZE + the offset, and DX:AX answers it.  No bridge call - the
; size is the kernel's own field, kept current by open and by n2_write.
; (An authoritative re-stat for a concurrent outside writer would need a
; new driver op - REDIR.H has none - and is deferred.)
;---------------------------------------------------------------------
n2_seekend:
        movzx   eax,cx
        shl     eax,16
        mov     ax,dx                           ; EAX = CX:DX, the offset
        add     eax,dword ptr es:[di+SFT_SIZE]  ; measured from the end
        mov     dword ptr es:[di+SFT_POS],eax   ; the new position
        mov     edx,eax
        shr     edx,16                          ; DX:AX = the new position
        jmp     n2_ok

;---------------------------------------------------------------------
; n2_sftmine - ES:DI = a file table entry.  ZF if it is one of ours
; (SFT_DEVPTR is our signature) and then n2_letter = its drive.  AX kept.
;---------------------------------------------------------------------
n2_sftmine:
        push    ax
        cmp     word ptr es:[di+SFT_DEVPTR],OFFSET n2_sig
        jne     n2sm_no
        mov     ax,cs
        cmp     word ptr es:[di+SFT_DEVPTR+2],ax
        jne     n2sm_no
        mov     ax,word ptr es:[di+SFT_DEVINFO]
        and     al,3Fh
        mov     [n2_letter],al
        pop     ax
        cmp     al,al                   ; ZF: ours
        ret
n2sm_no:
        pop     ax
        or      sp,sp                   ; NZ
        ret

;---------------------------------------------------------------------
; n2_fillsrch - a successful find's answer into SEARCHBUF: the 21-byte
; state (so find-next can resume), then the entry (name, attribute,
; time, date, size) where the client reads it (RMNET.INC, net_find).
; DS = ours, n2_req holds the driver's answer.  Registers but flags kept.
;---------------------------------------------------------------------
n2_fillsrch:
        pusha
        push    es
        mov     es,word ptr [rd_lowseg]
        mov     di,RL_SDA + SD_SRCH
        mov     al,[n2_letter]
        add     al,81h
        mov     es:[di+N2S_DRIVE],al
        mov     eax,dword ptr [n2_req+NR_GEN]
        mov     dword ptr es:[di+N2S_GEN],eax
        mov     eax,dword ptr [n2_req+NR_COUNT]
        mov     dword ptr es:[di+N2S_IDX],eax
        ; the entry, after the 21-byte state
        add     di,N2S_LEN
        push    di
        mov     si,OFFSET n2_req + NR_NAME
        call    n2_tofcb                        ; DS:SI 8.3 ASCIIZ -> ES:DI 11 bytes
        pop     di
        mov     al,byte ptr [n2_req+NR_ATTR]
        mov     es:[di+DE_ATTR],al
        mov     eax,dword ptr [n2_req+NR_TIMEDATE]
        mov     es:[di+DE_TIME],ax
        shr     eax,16
        mov     es:[di+DE_DATE],ax
        mov     eax,dword ptr [n2_req+NR_SIZELO]
        mov     dword ptr es:[di+DE_SIZE],eax
        pop     es
        popa
        ret

;---------------------------------------------------------------------
; n2_tofcb - DS:SI = a NUL-terminated 8.3 name (upper case, as SMBFS
; returns it), ES:DI = eleven bytes: "NAME    EXT", blank padded.
; Registers kept.
;---------------------------------------------------------------------
n2_tofcb:
        push    si
        push    di
        push    cx
        push    ax
        push    bx
        mov     bx,di                   ; the field's start
        push    di
        mov     al,' '
        mov     cx,11
        cld
        rep     stosb
        pop     di
        ; "." and ".." are literal in the name field, not a base and
        ; extension - net_pack turns them back into "." and ".."
        cmp     byte ptr [si],'.'
        jne     ntf_normal
        mov     byte ptr es:[di],'.'
        cmp     byte ptr [si+1],'.'
        jne     ntf_done
        mov     byte ptr es:[di+1],'.'
        jmp     short ntf_done
ntf_normal:
        mov     cx,8
ntf_base:
        mov     al,[si]
        or      al,al
        jz      ntf_done
        cmp     al,'.'
        je      ntf_dot
        mov     es:[di],al
        inc     si
        inc     di
        loop    ntf_base
ntf_skip:                               ; past eight: on to the dot
        mov     al,[si]
        or      al,al
        jz      ntf_done
        cmp     al,'.'
        je      ntf_dot
        inc     si
        jmp     short ntf_skip
ntf_dot:
        inc     si                      ; past the '.'
        lea     di,[bx+8]               ; the extension's place
        mov     cx,3
ntf_ext:
        mov     al,[si]
        or      al,al
        jz      ntf_done
        mov     es:[di],al
        inc     si
        inc     di
        loop    ntf_ext
ntf_done:
        pop     bx
        pop     ax
        pop     cx
        pop     di
        pop     si
        ret

;---------------------------------------------------------------------
; n2_cdsletter - ZF if the SDA's THISCDS is one of our net letters, and
; then n2_letter = the letter (0 = A).  AX preserved.  For the calls
; that name a drive or a path (DOS's TestNet loads THISCDS).
;---------------------------------------------------------------------
n2_cdsletter:
        push    ax
        push    dx
        push    es
        mov     es,word ptr [rd_lowseg]
        mov     ax,word ptr es:[RL_SDA+SD_THISCDS+2]
        cmp     ax,word ptr [rd_lowseg]
        jne     n2cl_no
        mov     ax,word ptr es:[RL_SDA+SD_THISCDS]
        sub     ax,RL_CDS
        cmp     ax,RL_NCDS * RL_CDSLEN  ; not a structure of the array (below
        jae     n2cl_no                 ; it wraps to above): a quotient the
                                        ; DIV would fault on.  RMCD's cd_mine
                                        ; has always asked; this had not
        xor     dx,dx
        mov     dl,CDS_LEN
        div     dl                      ; AL = letter, AH = remainder
        or      ah,ah
        jnz     n2cl_no
        mov     [n2_letter],al
        call    n2_isnet                ; AL = letter -> ZF if ours
        jnz     n2cl_no
        pop     es
        pop     dx
        pop     ax
        cmp     al,al                   ; ZF: ours
        ret
n2cl_no:
        pop     es
        pop     dx
        pop     ax
        or      sp,sp                   ; NZ
        ret

;---------------------------------------------------------------------
; n2_nextletter - ZF if the find-next search at ES:DI is one of ours
; (its SS_DRIVE is 81h + a net letter), and then n2_letter = the letter.
; AX preserved.
;---------------------------------------------------------------------
n2_nextletter:
        push    ax
        mov     al,es:[di+N2S_DRIVE]
        sub     al,81h
        jc      n2nl_no
        cmp     al,26
        jae     n2nl_no
        mov     [n2_letter],al
        call    n2_isnet
        jnz     n2nl_no
        pop     ax
        cmp     al,al                   ; ZF
        ret
n2nl_no:
        pop     ax
        or      sp,sp                   ; NZ
        ret

;---------------------------------------------------------------------
; n2_isnet - AL = a letter (0 = A).  ZF if that letter is one the park
; marked a net drive (rd_netmap).  AL kept; a pop leaves the test's ZF.
;---------------------------------------------------------------------
n2_isnet:
        push    ecx
        push    edx
        movzx   ecx,al
        mov     edx,1
        shl     edx,cl
        test    dword ptr [rd_netmap],edx
        pop     edx
        pop     ecx
        jz      n2in_no
        cmp     al,al                   ; the bit was set: ours
        ret
n2in_no:
        or      sp,sp                   ; NZ
        ret

;---------------------------------------------------------------------
; n2_reqop - n2_reqzero, and NR_OP = AL: every op is below 256.  Ten
; sites wrote a dword of op after the clearing until 2026-12-08.
; n2_reqzero - clear n2_req and set NR_DRIVE from n2_letter.  The caller
; sets NR_OP.  Registers kept.
;---------------------------------------------------------------------
n2_reqop:
        call    n2_reqzero
        mov     byte ptr [n2_req+NR_OP],al
        ret
n2_reqzero:
        push    eax
        push    cx
        push    di
        push    es
        push    ds
        pop     es
        mov     di,OFFSET n2_req
        mov     cx,NR_SIZE
        xor     al,al
        cld
        rep     stosb
        movzx   eax,byte ptr [n2_letter]
        mov     dword ptr [n2_req+NR_DRIVE],eax
        call    n2_owner                ; LCK: NR_OWNER (RMNET3.INC)
        pop     es
        pop     di
        pop     cx
        pop     eax
        ret

;---------------------------------------------------------------------
; n2_do - n2_pdapi, and the answer as a redirector gives one: CF clear
;         when the server said yes; CF with AX = ERR_ACCESS when the
;         bridge would not carry the request, or AX = the server's
;         status.  Other registers as n2_pdapi leaves them.  Ten calls
;         spelled this out until 2026-11-30; n2_open does not use it,
;         because it says "file not found" when the bridge is not there.
;---------------------------------------------------------------------
n2_do:
        call    n2_pdapi
        jc      ndo_bridge
        cmp     dword ptr [n2_req+NR_STATUS],0
        jne     ndo_status
        ret                                     ; (a CMP with 0 leaves CF clear)
ndo_bridge:
        mov     ax,ERR_ACCESS
        stc
        ret
ndo_status:
        mov     ax,word ptr [n2_req+NR_STATUS]
        stc
        ret

;=====================================================================
; n2_pdapi - run [n2_req] to completion through PMDOS.386's V86 API.
; The op is in NR_OP.  -> CF clear and NR_STATUS = the result (0 = ok);
; CF set when the bridge API is not there (so the caller fails the call).
;
; The API runs ONE resumable slice a call and answers NR_STATUS in AX;
; REDIR_PENDING means poll again, and between polls this releases the
; virtual machine's time slice so Windows and the bridge's async tick
; advance the parked stack (BA2API.COM proved this loop, BA2b-1).  The
; entry is got once, lazily - WIN386 is not up when RMDOS starts, only
; when a box first reaches here - and WIN386 answers INT 2Fh 1684h and
; 1680h itself, above RMDOS's own INT 2Fh hook, so neither re-enters it.
;
; AN OP THAT DOES NOT END IN N2_WAITMAX IS GIVEN UP (n2_waited): NR_STATUS
; and AX are N2_ELOST, and the call fails.  Until 2026-12-22 the block
; came back as it was - NR_STATUS 0, "ok", when the op had not started
; (PMDOS.386 says "poll again" without copying the block back), and
; REDIR_PENDING, which no caller knows, when it had.  An op given up
; mid-way is still the driver's: PMDOS.386 runs it out before this box's
; next op starts (pvr_given), and rb_redir throws its answer away.
;
; IN REAL MODE THERE IS NO VxD - Windows in standard mode, whose DOSX
; drops to real mode for every DOS call, or no Windows at all - and
; real mode is ours to leave: rb_redir (RMBRG.INC) runs the op through
; the kernel itself.  PE set is a monitor's V86 mode, and the VxD's.
;=====================================================================
n2_pdapi:
        ; BUSY while the request is out: the V86 path gives the time slice
        ; away between polls, and PMNET.DRV's question (n2_uncapi) from
        ; another VM then must not take n2_req from under it
        mov     byte ptr [n2_busy],1
        call    n2_pdrun
        mov     byte ptr [n2_busy],0            ; (MOV keeps the carry)
        ret
n2_pdrun:
        smsw    ax
        test    al,1
        jnz     n2p_v86
        jmp     rb_redir
n2p_v86:
        call    n2_getapi
        jc      n2p_noapi
n2p_have:
        call    n2_waitset              ; the wait starts now (RMNET3.INC)
n2p_poll:
        push    es
        push    cs
        pop     es
        mov     dx,OFFSET n2_req
        mov     ax,N2_PDAPI_REDIR
        call    dword ptr [n2_apient]   ; -> AX = NR_STATUS, CF clear
        pop     es
        cmp     ax,REDIR_PENDING
        jne     n2p_done
        mov     ax,1680h                ; release this VM's time slice
        int     2Fh
        call    n2_waited               ; CF while within the limit
        jc      n2p_poll
n2p_done:                               ; (given up: NR_STATUS = AX = 59)
        clc
        ret
n2p_noapi:
        stc
        ret

;---------------------------------------------------------------------
; n2_getapi - PMDOS.386's V86 API entry into [n2_apient], asked for
; once (INT 2Fh 1684h, which WIN386 answers).  CF when there is none.
; AX and BX not kept.
;---------------------------------------------------------------------
n2_getapi:
        cmp     word ptr [n2_apiseg],0
        jne     n2g_have
        cmp     byte ptr [n2_apitried],0
        jne     n2g_none
        mov     byte ptr [n2_apitried],1
        push    es
        push    di
        xor     di,di
        mov     es,di
        mov     ax,1684h
        mov     bx,N2_DEVID
        int     2Fh                     ; -> ES:DI
        mov     ax,es
        or      ax,di
        jz      n2g_nopop
        mov     word ptr [n2_apioff],di
        mov     word ptr [n2_apiseg],es
        pop     di
        pop     es
n2g_have:
        clc
        ret
n2g_nopop:
        pop     di
        pop     es
n2g_none:
        stc
        ret

;---------------------------------------------------------------------
; n2_dirmax - EAX = the caller's buffer, flat; ECX = the bytes asked
; for.  -> EAX = how many one trip may move STRAIGHT between the server
; and that buffer, or 0: every trip goes through n2_data, 512 bytes.
; Each 512-byte trip is a request to the server, so a big copy made
; that way crawled (1.44MB in 28 seconds on the QEMU rig).
;   Real mode (standard mode's DOS calls, or no Windows): the address
;   is a physical one, which the kernel's identity map reads as itself
;   - below A0000h, clear of both of the map's exceptions (IO\PAGING.INC:
;   the A20 alias and backed upper memory).  The whole request goes.
;   V86: the address is the VM's own, which the kernel would take for
;   some other page.  PMDOS.386 copies through a transfer buffer of its
;   own when it has one, and PDAPI_XBUF says how big; an older one fails
;   the call and the answer stays 0.
; Other registers kept.
;---------------------------------------------------------------------
n2_dirmax:
        push    bx
        push    edx
        mov     edx,eax
        smsw    ax
        test    al,1
        jnz     ndm_v86
        add     edx,ecx
        mov     eax,10000h
        cmp     edx,0A0000h
        jbe     ndm_out
        xor     eax,eax
        jmp     short ndm_out
ndm_v86:
        cmp     byte ptr [n2_xbtried],0
        jne     ndm_known
        mov     byte ptr [n2_xbtried],1
        call    n2_getapi
        jc      ndm_known
        mov     ax,N2_PDAPI_XBUF
        call    dword ptr [n2_apient]   ; -> AX = the size, CF clear
        jc      ndm_known
        mov     [n2_xbsize],ax
ndm_known:
        movzx   eax,word ptr [n2_xbsize]
ndm_out:
        pop     edx
        pop     bx
        ret

;=====================================================================
; Data - one request block (a redirector call runs to completion inside
; one INT 2Fh and never nests here), the cached API entry, and scratch.
; A CALL'S OWN - n2_letter, and n2_sftptr to n2_dmax, its trip - are in
; RMDOS.ASM's Data since 2026-12-23, after rd_n2no, and each box's: a
; read or a write asked about a server's lock lets go of DOS for the
; question (rcr_mayfree, RMDISK.INC), and another box's call may run
; through here before it goes on.  n2_req is built again for each trip.
;=====================================================================
n2_apitried db  0
n2_apient   label dword
n2_apioff   dw  0
n2_apiseg   dw  0
n2_savegen  dd  0
n2_saveidx  dd  0
n2_sig      dd  0                       ; a net file's SFT_DEVPTR points here - the
                                        ; address is the signature, not the value
n2_xbsize   dw  0                      ; PMDOS.386's transfer buffer (PDAPI_XBUF),
n2_xbtried  db  0                       ; 0 = none; asked for once
n2_busy     db  0                       ; 1 while n2_pdapi has n2_req out
n2_req      db  NR_SIZE dup(0)
n2_data     db  N2_DATASIZE dup(0)      ; the read bounce buffer (1:1 low memory)
