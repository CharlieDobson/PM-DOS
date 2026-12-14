;=====================================================================
; VXD.INC - what the three VxDs share: CMD\LRGDISK\lrgdisk.asm,
;           CMD\PMDOS386\pmdos386.asm and CMD\UNDELETE\UNDEL386.ASM.
;           The segments and groups wlink's "format windows vxd" lays
;           out, VXDCALL, the DDK's service ordinals, the control
;           messages and the client register structure.  Equates only:
;           the drivers are the same bytes with it as without.  Each
;           includes it after .386p and .model flat; LRGDISK adds its
;           own _RCODE segment after it.
;
; No VMM.INC: the numbers are the Windows 3.1 DDK's (VMM.INC, VPICD.INC,
; BLOCKDEV.INC, SHELL.INC, INT13.INC), counted from its tables; 3.11 only
; adds to their ends.  Where the three named one number two ways, both
; names are here, so that no line of code had to change.
;=====================================================================

_LTEXT  SEGMENT DWORD USE32 PUBLIC 'CODE'
_LTEXT  ENDS
_LDATA  SEGMENT DWORD USE32 PUBLIC 'CODE'
_LDATA  ENDS
_ITEXT  SEGMENT DWORD USE32 PUBLIC 'ICODE'
_ITEXT  ENDS
_IDATA  SEGMENT DWORD USE32 PUBLIC 'ICODE'
_IDATA  ENDS

_LGROUP GROUP   _LTEXT, _LDATA
_IGROUP GROUP   _ITEXT, _IDATA

; A service: INT 20h, and the device and service numbers after it.
VXDCALL MACRO   svc
        int     20h
        dd      svc
        ENDM

;--- the VMM (device 0001) --------------------------------------------
S_ALLOC_PMCB            EQU     0001000Ch       ; Allocate_PM_Call_Back
S_ENABLE_VM_INTS        EQU     0001001Ah
S_MAP_FLAT              EQU     0001001Ch
S_BEGIN_CRIT            EQU     0001001Fh       ; Begin_Critical_Section
S_END_CRIT              EQU     00010020h
S_CREATE_SEM            EQU     00010025h
S_DESTROY_SEM           EQU     00010026h
S_WAIT_SEM              EQU     00010027h
S_SIGNAL_SEM            EQU     00010028h
S_SET_GLOBAL_TIME_OUT   EQU     0001003Ch
S_HOOK_V86_INT_CHAIN    EQU     00010041h
S_HOOK_V86              EQU     S_HOOK_V86_INT_CHAIN
S_GET_PMVEC             EQU     00010044h       ; Get_PM_Int_Vector
S_SET_PMVEC             EQU     00010045h
S_SIMULATE_IRET         EQU     00010047h
S_SIM_IRET              EQU     S_SIMULATE_IRET
S_SIM_FARJMP            EQU     00010049h       ; Simulate_Far_Jmp
S_BUILD_INT_STACK_FRAME EQU     0001004Ch
S_PAGE_ALLOCATE         EQU     00010053h       ; _PageAllocate, C convention
S_PAGEALLOCATE          EQU     S_PAGE_ALLOCATE
S_COPYPAGETABLE         EQU     00010061h       ; C convention
S_LINPAGELOCK           EQU     00010063h       ; C convention
S_LINPAGEUNLOCK         EQU     00010064h       ; C convention
S_BEGIN_NEST_V86_EXEC   EQU     00010082h
S_BEGIN_NEST            EQU     S_BEGIN_NEST_V86_EXEC
S_EXEC_INT              EQU     00010084h
S_RESUME_EXEC           EQU     00010085h
S_END_NEST_EXEC         EQU     00010086h
S_END_NEST              EQU     S_END_NEST_EXEC
S_SAVE_CLIENT           EQU     0001008Dh       ; Save_Client_State
S_REST_CLIENT           EQU     0001008Eh       ; Restore_Client_State
S_HOOK_DEVICE_SERVICE   EQU     00010090h
S_SIMULATE_IO           EQU     00010094h
S_INSTALL_IO_HANDLER    EQU     00010096h
S_ALLOC_GLOBAL_V86      EQU     000100A8h       ; C convention, start-up only
S_ALLOC_GV86            EQU     S_ALLOC_GLOBAL_V86
S_GET_PROFILE_BOOLEAN   EQU     000100B1h       ; start-up only
S_FATAL_ERROR_HANDLER   EQU     000100BEh
S_GET_TIME              EQU     000100CFh       ; Get_Last_Updated_System_Time

;--- VPICD (0003), BlockDev (0010), the Shell (0017), Int13 (0020) ----
S_VPICD_VIRTUALIZE_IRQ  EQU     00030001h
S_VPICD_SET_INT_REQ     EQU     00030002h
S_VPICD_CLEAR_INT_REQ   EQU     00030003h
S_VPICD_PHYS_EOI        EQU     00030004h
S_VPICD_PHYS_UNMASK     EQU     00030009h
S_BD_REGISTER_DEVICE    EQU     00100001h
S_BD_SEND_COMMAND       EQU     00100004h
S_BD_COMMAND_COMPLETE   EQU     00100005h
S_SHELL_SYSMODAL_MSG    EQU     00170003h
S_INT13_TRANSLATE       EQU     00200002h       ; Int13_Translate_VM_Int

;--- the services' flags ------------------------------------------------
BLOCK_SVC_INTS          EQU     1               ; Wait_Semaphore: other
BLOCK_ENABLE_INTS       EQU     4               ; interrupts go on
BLOCK_ENA_INTS          EQU     BLOCK_ENABLE_INTS
GVDA_PARAALIGN          EQU     00000004h       ; _Allocate_Global_V86_Data_Area
GVDA_PAGEALIGN          EQU     00000008h
GVDA_ZEROINIT           EQU     00000200h
PG_SYS                  EQU     1               ; _PageAllocate: everyone's
PAGEZEROINIT            EQU     01h
PAGEUSEALIGN            EQU     02h
PAGECONTIG              EQU     04h
PAGEFIXED               EQU     08h
P_PRES                  EQU     01h             ; a page table entry's

;--- the control messages, and the init order of a VxD with no say ------
SYS_CRITICAL_INIT       EQU     0
DEVICE_INIT             EQU     1
INIT_COMPLETE           EQU     2
SYS_VM_TERM             EQU     4
VM_NOT_EXEC             EQU     0Bh
VNE_CRASHED             EQU     01h             ; VM_Not_Executeable: crashed
VNE_NUKED               EQU     02h             ; ...or terminated (nuked)
UNDEFINED_INIT_ORDER    EQU     80000000h
UNDEF_ORDER             EQU     UNDEFINED_INIT_ORDER

;--- a VM's registers (Client_Reg_Struc) ---------------------------------
; EBP -> it in a V86 or PM API proc.  A 16-bit client's registers are the
; low words of the dword fields, and its flags the low word of
; Client_EFlags, bit 0 the carry the caller reads.  The C_ names are the
; dwords; LRGDISK's CL_ names are the words and bytes in them.
C_EDI                   EQU     00h
C_ESI                   EQU     04h
C_EBP                   EQU     08h
C_EBX                   EQU     10h
C_EDX                   EQU     14h
C_ECX                   EQU     18h
C_EAX                   EQU     1Ch
C_EIP                   EQU     24h
C_CS                    EQU     28h
C_EFLAGS                EQU     2Ch
C_ESP                   EQU     30h
C_SS                    EQU     34h
C_ES                    EQU     38h
C_DS                    EQU     3Ch
CLIENT_SIZE             EQU     6Ch
CL_DI                   EQU     00h
CL_ESI                  EQU     04h
CL_SI                   EQU     04h
CL_BX                   EQU     10h
CL_DX                   EQU     14h
CL_DL                   EQU     14h
CL_DH                   EQU     15h
CL_CX                   EQU     18h
CL_CL                   EQU     18h
CL_CH                   EQU     19h
CL_AX                   EQU     1Ch
CL_AL                   EQU     1Ch
CL_AH                   EQU     1Dh
CL_EFLAGS               EQU     2Ch
CL_ES                   EQU     38h
CL_DS                   EQU     3Ch
V86_MASK                EQU     00020000h       ; Client_EFlags: in V86 mode

;--- a VM's control block --------------------------------------------------
CB_VMSTATUS             EQU     00h             ; CB_VM_Status
CB_HIGHLIN              EQU     04h             ; CB_High_Linear
CB_CLIENTPTR            EQU     08h             ; CB_Client_Pointer
CB_VMID                 EQU     0Ch             ; CB_VMID: 1 is the system VM
VMSTAT_PM               EQU     20h             ; VMStat_PM_Exec
VMSTAT_USE32            EQU     80h             ; VMStat_PM_Use32
