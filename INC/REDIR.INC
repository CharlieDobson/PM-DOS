;=====================================================================
; REDIR.INC - the kernel's view of the NDTF_REDIR request block
;
; The assembly face of INC\REDIR.H: the REDIR_* functions and the
; offsets into the request block the net-drive file branches fill and
; hand to the redirector driver (EBX = the function, EDI -> the block,
; ECX = NR_SIZE).  Every number here is REDIR.H's; a change there is a
; change here, and NR_SIZE is asserted against the fields below.
;
; Included by DOSMAIN.ASM with the other INC files.
;=====================================================================

; THE FUNCTIONS - EBX
REDIR_MOUNT     EQU     1
REDIR_UMOUNT    EQU     2
REDIR_FINDFIRST EQU     3
REDIR_FINDNEXT  EQU     4
REDIR_OPEN      EQU     5
REDIR_READ      EQU     6
REDIR_WRITE     EQU     7
REDIR_CLOSE     EQU     8
REDIR_INFO      EQU     9
REDIR_DELETE    EQU     10
REDIR_MKDIR     EQU     11
REDIR_RMDIR     EQU     12
REDIR_RENAME    EQU     13              ; rename/move: NR_PATH -> NR_SHARE
REDIR_ISDIR     EQU     14              ; NR_PATH a directory?  0 or ERR_NOPATH
REDIR_GETATTR   EQU     15              ; NR_PATH's attribute byte -> NR_ATTR
REDIR_CHDIR     EQU     16              ; NR_PATH the drive's cwd; NR_SPARE 1 = LFN off
REDIR_GETCWD    EQU     17              ; cwd -> NR_PATH; NR_SPARE 1 = the 8.3 form
REDIR_CANON     EQU     18              ; truename -> NR_PATH; NR_SPARE 1 = long form
REDIR_PWL       EQU     19              ; the password list: NR_BUFPTR -> a pwl_req
                                        ; of NR_COUNT bytes, its status inside it
REDIR_SETATTR   EQU     20              ; NR_PATH's attributes from NR_ATTR (4301h)
REDIR_UNC       EQU     21              ; the drive's "\\server\share" -> NR_PATH;
                                        ; NR_SERVER, NR_SHARE the two names,
                                        ; NR_RESULT 1 = the connection is down
REDIR_LOCK      EQU     22              ; LCK: 5Ch, NR_SPARE 0 lock 1 unlock, NR_COUNT
                                        ; bytes from NR_POSLO, NR_OWNER's (REDIR.H)
REDIR_ENDED     EQU     23              ; LCK: NR_OWNER has ended, its locks go
REDIR_VMEND     EQU     24              ; LK53: NR_OWNER's Windows box has ended
                                        ; (PMDOS.386): its locks and files go
REDIR_COMMIT    EQU     25              ; OP56: 68h of NR_HANDLE (to the server's
                                        ; disk); NR_HANDLE 0 = 0Dh: kept writes go
; The driver keeps each drive's current directory and applies it to a
; path that does not start with "\" (REDIR.H).  FINDFIRST with NR_SPARE
; 1 is 714Eh's: long names matched, and each one back in NR_PATH.
; REDIR_INFO answers in the server's units (REDIR.H): NR_SIZELO/HI = the
; units in all, NR_POSLO/HI = the units free, NR_COUNT = sectors per unit,
; NR_RESULT = bytes per sector
; REDIR_OPEN's NR_SPARE (REDIR.H): 0 open, 1 create or empty, 2 open or
; create, 3 create only if not there (status 80 if it is), 4 empty only
; if there; NR_RESULT = 6Ch's CX (1 opened, 2 created, 3 emptied), or 0.
; NR_COUNT = DOS's open mode, access in bits 0-2 and sharing in bits 4-6
; (3Ch and 5Bh 02h); NR_ATTR in = a create's attributes; status 32 is a
; sharing refusal.  NR_NOOPLOCK in NR_COUNT: ask the server for no oplock
; (a MOUNT image's open, IMAGE.INC img_netopen).  REDIR_MOUNT's
; NR_TIMEDATE in = the DOS clock.  REDIR_WRITE's NR_SIZELO in = what is
; left of the caller's call from this request on, 0 when the request is
; the whole call: the range a lock is asked about over (REDIR.H).
NR_NOOPLOCK     EQU     100h
NR_OPEN         EQU     0
NR_OVERWRITEIF  EQU     1
NR_OPENIF       EQU     2
NR_CREATENEW    EQU     3
NR_OVERWRITE    EQU     4

; The WfW bridge (PMDOS.386) ORs REDIR_RESUME into the op and polls the
; driver, which runs the op on a worker fibre that yields when a socket
; wait has no data; REDIR_PENDING in NR_STATUS means "call again".  See
; INC\REDIR.H and DRV\SMBFS\DRVFIB.ASM.  PMDOS.386 has its own copy of
; these numbers: a change means updating PMDOS.386 too (the note above
; BRG_SIGVAL in INC\PMDOS.INC).
REDIR_RESUME    EQU     1000h
REDIR_PENDING   EQU     0FFh

; THE REQUEST BLOCK - offsets, matching the redir_req struct in REDIR.H
NR_OP          EQU     0
NR_DRIVE       EQU     4
NR_HANDLE      EQU     8
NR_STATUS      EQU     12
NR_POSLO       EQU     16
NR_POSHI       EQU     20
NR_COUNT       EQU     24
NR_RESULT      EQU     28
NR_SIZELO      EQU     32
NR_SIZEHI      EQU     36
NR_ATTR        EQU     40
NR_TIMEDATE    EQU     44
NR_BUFPTR      EQU     48
NR_GEN         EQU     52
NR_OWNER       EQU     56              ; LCK: whose call (REDIR.H); was NR_FREECLUS
NR_SPARE       EQU     60
NR_PATH        EQU     64              ; char[260]
NR_PATTERN     EQU     324             ; char[16]
NR_NAME        EQU     340             ; char[16]
NR_SERVER      EQU     356             ; char[64]
NR_SHARE       EQU     420             ; char[80]
NR_USER        EQU     500             ; char[64]
NR_PASS        EQU     564             ; char[64]
NR_DOMAIN      EQU     628             ; char[64]
NR_SIZE        EQU     692

; the open-file handle the driver keeps per net drive is stored in the
; SFT's cluster field (SFTF_NET says so); these name what overloads what
NET_PATH_MAX    EQU     260             ; NR_PATH capacity, with the NUL

; 21h/F1h AL=27h NET USE - the sub-functions (EAX bits 16-23) and the
; netuse_req a program hands in at EDI, matching REDIR.H
NETUSE_MAP      EQU     0
NETUSE_UNMAP    EQU     1
NETUSE_QUERY    EQU     2
NETUSE_PWL      EQU     3               ; EDI -> a pwl_req of PWLR_SIZE bytes
NUF_INUSE       EQU     01h
NUF_SMB1        EQU     02h
NUF_SAVED       EQU     04h             ; MAP: the password from the unlocked list
NUF_DOWN        EQU     08h             ; QUERY: the connection is down

; the pwl_req (REDIR.H): the kernel only checks it and hands it over
PWLR_SIZE       EQU     12944

NU_DRIVE        EQU     0
NU_STATUS       EQU     4
NU_FLAGS        EQU     8
NU_SERVER       EQU     12              ; char[64]
NU_SHARE        EQU     76              ; char[80]
NU_USER         EQU     156             ; char[64]
NU_PASS         EQU     220             ; char[64]
NU_DOMAIN       EQU     284             ; char[64]
NU_STEP         EQU     348             ; out, MAP failed: MNT_*
NU_SRVSTATUS    EQU     352             ; out, MAP failed: the server's status
NU_SIZE         EQU     356

; REDIR_MOUNT failed: NR_COUNT = the step, NR_RESULT = the server's
; status (REDIR.H has the list)
MNT_NODRIVER    EQU     7
