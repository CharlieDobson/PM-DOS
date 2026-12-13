;=====================================================================
; NDPMVER.ASM - nds_pmneeds, a C driver's refusal of a PM-DOS older
; than it needs, in one line of its own: "<name>: Incorrect PM-DOS
; version."
;
; A driver that needs what a release brought keeps the oldest release
; it runs on in one constant of its own source, PM_VERSION( major,
; minor ) (INC\NDRV.H), raised when a later revision of the driver comes
; to need more, declares the function (NDRV.H says why it is not there)
; and asks first thing in nd_init:
;
;       int __cdecl nds_pmneeds( uint32_t minimum, const char *name );
;       ...
;       if ( !nds_pmneeds( SMBFS_NEEDS_PMDOS, "SMBFS" ) ) return NDI_QUIET;
;
; The version is the kernel's own (NDS_PMVER, since NDS_VERSION 9: 0.73),
; not the one 30h says, which SETVER and COMPAT change.  A kernel whose
; services have no NDS_PMVER is 0.72 or older, and older than any
; driver that asks.  An assembly driver has the same check as the
; macro ND_PMNEEDS (INC\NDRV.INC).
;
; Here and not in NDSTART.ASM, as TCPSVC.ASM is: every C driver links
; NDSTART, and the check there would change every one of them for the
; drivers that call it.  Linked behind NDSTART.ASM, whose services
; pointer it reads.
;=====================================================================
        .386p
        .model  flat

        include pmdos.inc
        include ndrv.inc

        extrn   nds_services:dword

        .code

        public  _nds_pmneeds

;--- int nds_pmneeds( u32 minimum, const char *name ) - 1 if this PM-DOS
;--- is at least 'minimum' (major * 256 plus minor).  If not, or too old
;--- to say: 0, and the console is told "<name>: Incorrect PM-DOS
;--- version."  INIT time only (NDS_PRINT).
_nds_pmneeds:
        mov     edx,[nds_services]
        cmp     word ptr [edx+NDS_VER],9        ; NDS_VERSION 9 brought it
        jb      npn_old
        call    dword ptr [edx+NDS_PMVER]       ; -> EAX
        cmp     eax,[esp+4]
        jb      npn_old
        mov     eax,1
        ret
npn_old:
        push    esi
        mov     esi,[esp+12]                    ; the name
        mov     edx,[nds_services]
        call    dword ptr [edx+NDS_PRINT]
        mov     esi,OFFSET npn_tail
        mov     edx,[nds_services]
        call    dword ptr [edx+NDS_PRINT]
        pop     esi
        xor     eax,eax
        ret

        .data
npn_tail        db      ': Incorrect PM-DOS version.',13,10,0

        end
