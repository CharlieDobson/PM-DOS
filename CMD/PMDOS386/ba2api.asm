;=====================================================================
; BA2API.ASM - BA2API.COM, a 16-bit DOS program that drives PMDOS.386's
;              PDAPI_REDIR V86 API from inside Windows for Workgroups
;              3.11 enhanced mode: a resumable SMB MOUNT, then a
;              FINDFIRST of the share's root, on the parked kernel's
;              SMBFS redirector, through the bridge.
;
; It is BA2b's analogue of BRGTEST (B1).  BRGTEST proved a V86 program
; can reach the bridge for an instant call (NIC_INFO); this proves it
; for a RESUMABLE one.  A redirector op is many round trips, and the
; bridge window runs interrupts off, so the driver cannot wait inside
; it - it runs on a worker fibre and yields when a socket wait has no
; data.  The API runs ONE slice per call and answers REDIR_PENDING
; until the op finishes; this program polls, and between polls RELEASES
; its time slice (INT 2Fh 1680h) so Windows and the bridge's async tick
; run and advance the parked stack.  So the listing comes back with
; Windows never paused - which is what RMDOS's INT 2Fh 11xx server will
; do for a DOS box's DIR on a kernel net drive (BA2b-2).
;
; The VxD traces each finished op on port E9h (the headless channel);
; this program drives and prints its own progress to PRN.  It reaches
; the VxD the way any V86 program reaches a VxD: INT 2Fh AX=1684h with
; the device id in BX hands back a far call-in address in ES:DI.
;
; THE SHARE'S ACCOUNT IS IN NO SOURCE (2026-12-08): the user name and
; the password come from the environment, PMSMBUSER and PMSMBPASS - the
; variable the host test programs read the password from, and one for
; the name beside it.  The rig sets both before WIN; without them this
; program says so and stops.
;
; Linked with:  wlink form raw bin order clname CODE offset=0x100
;=====================================================================
        .386
_T      SEGMENT USE16 PUBLIC 'CODE'
        ASSUME  CS:_T, DS:_T, ES:_T, SS:_T
        ORG     0

PMDOS_DEVICE_ID EQU     504Dh
PDAPI_REDIR     EQU     1

; the redir_req (INC\REDIR.INC), the fields this test fills and reads
NR_OP           EQU     0
NR_DRIVE        EQU     4
NR_STATUS       EQU     12
NR_ATTR         EQU     40
NR_SPARE        EQU     60
NR_PATH         EQU     64
NR_SERVER       EQU     356
NR_SHARE        EQU     420
NR_USER         EQU     500
NR_PASS         EQU     564
NR_SIZE         EQU     692

REDIR_MOUNT     EQU     1
REDIR_FINDFIRST EQU     3
REDIR_PENDING   EQU     0FFh
REDIR_SRCH      EQU     16h             ; a find's search attribute (dirs too)
PD_SELFDRIVE    EQU     13              ; N:, the kernel's net-drive slot

SETTLE_TICKS    EQU     36              ; ~2s to let DHCP bind before the first try
RETRY_TICKS     EQU     18              ; ~1s between mount retries
MOUNT_TRIES     EQU     12
POLL_MAX        EQU     60000           ; a wedged op gives up, it does not hang
ACCT_MAX        EQU     63              ; NR_USER and NR_PASS hold 64 each
ENV_MAX         EQU     8000h           ; an environment block's most, 32K

start:
        mov     dx,OFFSET msg_hi
        call    puts

        ; the account, out of the environment
        mov     si,OFFSET k_usr
        mov     cx,K_USRLEN
        mov     di,OFFSET s_usr
        mov     bx,ACCT_MAX
        call    get_env
        jc      no_acct
        mov     si,OFFSET k_pwd
        mov     cx,K_PWDLEN
        mov     di,OFFSET s_pwd
        mov     bx,ACCT_MAX
        call    get_env
        jnc     have_acct
no_acct:
        mov     dx,OFFSET msg_noacct
        call    puts
        jmp     done
have_acct:

        ; the VxD's V86 API entry (0:0 if there is no WIN386/VxD under us)
        xor     di,di
        mov     es,di
        mov     ax,1684h
        mov     bx,PMDOS_DEVICE_ID
        int     2Fh
        mov     ax,es
        or      ax,di
        jnz     have_api
        mov     dx,OFFSET msg_noapi
        call    puts
        jmp     done
have_api:
        mov     word ptr [api_ent],di
        mov     word ptr [api_ent+2],es

        ; let DHCP bind the interface before the first mount attempt
        mov     cx,SETTLE_TICKS
        call    wait_ticks

        ;--- MOUNT, retried while the stack is still coming up ----------
        mov     cx,MOUNT_TRIES
mount_try:
        push    cx
        call    build_mount
        call    poll_op                 ; -> AX = final NR_STATUS
        pop     cx
        or      ax,ax
        jz      mounted
        push    cx
        mov     cx,RETRY_TICKS
        call    wait_ticks
        pop     cx
        loop    mount_try
        mov     dx,OFFSET msg_mfail
        call    puts
        jmp     done
mounted:
        mov     dx,OFFSET msg_mok
        call    puts

        ;--- FINDFIRST on the share root -------------------------------
        call    build_find
        call    poll_op                 ; -> AX = final NR_STATUS
        or      ax,ax
        jnz     find_fail
        mov     dx,OFFSET msg_fok
        call    puts
        jmp     done
find_fail:
        mov     dx,OFFSET msg_ffail
        call    puts
done:
        mov     ax,4C00h
        int     21h

;---------------------------------------------------------------------
; poll_op - call PDAPI_REDIR on [buf] until NR_STATUS != REDIR_PENDING,
;           releasing the time slice between polls so Windows and the
;           bridge's tick run.  -> AX = the final NR_STATUS (the pending
;           value if it gave up).  Registers but AX are kept.
;---------------------------------------------------------------------
poll_op:
        push    cx
        push    dx
        mov     cx,POLL_MAX
po_again:
        push    cx
        push    cs
        pop     es
        mov     dx,OFFSET buf
        mov     ax,PDAPI_REDIR
        call    dword ptr [api_ent]     ; -> AX = NR_STATUS, CF clear
        pop     cx
        cmp     ax,REDIR_PENDING
        jne     po_done
        push    ax
        mov     ax,1680h                ; release this VM's time slice
        int     2Fh
        pop     ax
        loop    po_again
po_done:
        pop     dx
        pop     cx
        ret

;---------------------------------------------------------------------
; wait_ticks - CX = BIOS ticks (18.2/s) to wait, releasing the time
;              slice between reads.  40:6Ch advances under WfW.  All
;              registers kept.
;---------------------------------------------------------------------
wait_ticks:
        push    eax
        push    ebx
        push    ecx
        push    es
        movzx   ecx,cx
        xor     ax,ax
        mov     es,ax
        mov     ebx,dword ptr es:[46Ch]         ; start tick
wt_loop:
        mov     ax,1680h
        int     2Fh
        mov     eax,dword ptr es:[46Ch]
        sub     eax,ebx
        cmp     eax,ecx
        jb      wt_loop
        pop     es
        pop     ecx
        pop     ebx
        pop     eax
        ret

;---------------------------------------------------------------------
; build_mount / build_find - fill [buf] with a request.  The numeric
; fields are dwords; zero_buf clears the whole block first.
;---------------------------------------------------------------------
build_mount:
        call    zero_buf
        mov     dword ptr [buf+NR_OP],REDIR_MOUNT
        mov     dword ptr [buf+NR_DRIVE],PD_SELFDRIVE
        mov     dword ptr [buf+NR_SPARE],1              ; SMB1 (NR_SPARE picks it)
        mov     si,OFFSET s_srv
        mov     di,OFFSET buf+NR_SERVER
        call    copyz
        mov     si,OFFSET s_shr
        mov     di,OFFSET buf+NR_SHARE
        call    copyz
        mov     si,OFFSET s_usr
        mov     di,OFFSET buf+NR_USER
        call    copyz
        mov     si,OFFSET s_pwd
        mov     di,OFFSET buf+NR_PASS
        call    copyz
        ret

build_find:
        call    zero_buf
        mov     dword ptr [buf+NR_OP],REDIR_FINDFIRST
        mov     dword ptr [buf+NR_DRIVE],PD_SELFDRIVE
        mov     dword ptr [buf+NR_ATTR],REDIR_SRCH
        mov     si,OFFSET s_pat
        mov     di,OFFSET buf+NR_PATH
        call    copyz
        ret

;--- zero_buf - clear [buf] (NR_SIZE bytes).  Registers kept. ---------
zero_buf:
        push    ax
        push    cx
        push    di
        push    es
        push    ds
        pop     es
        mov     di,OFFSET buf
        mov     cx,NR_SIZE
        xor     al,al
        cld
        rep     stosb
        pop     es
        pop     di
        pop     cx
        pop     ax
        ret

;--- copyz - copy the ASCIIZ string DS:SI -> DS:DI.  Registers kept. --
copyz:
        push    si
        push    di
        push    ax
cz_lp:
        mov     al,[si]
        mov     [di],al
        inc     si
        inc     di
        or      al,al
        jnz     cz_lp
        pop     ax
        pop     di
        pop     si
        ret

;---------------------------------------------------------------------
; get_env - DS:SI -> a variable's name and its '=' ("PMSMBPASS="), CX =
;           their length, DS:DI -> where the value goes, BX = the most
;           characters it may have.  The value and its zero copied, or CF:
;           no such variable, an empty one, or one longer than BX - a
;           value is never cut short.  The block is the one PSP:2Ch
;           names, read no further than its 32K.  Registers kept.
;---------------------------------------------------------------------
get_env:
        push    ax
        push    cx
        push    si
        push    di
        push    es
        mov     [ge_dst],di
        mov     [ge_name],si
        mov     [ge_nlen],cx
        mov     ax,word ptr ds:[2Ch]
        or      ax,ax
        jz      ge_no                   ; no environment at all
        mov     es,ax
        xor     di,di                   ; ES:DI = a variable, "NAME=value",0
        cld
ge_var:
        cmp     di,ENV_MAX
        jae     ge_no
        cmp     byte ptr es:[di],0
        je      ge_no                   ; the empty string after the last
        mov     si,[ge_name]
        mov     cx,[ge_nlen]
        mov     ax,di
        repe    cmpsb                   ; DS:SI against ES:DI
        je      ge_found                ; the name and its '=': DI is past them
        mov     di,ax                   ; not this one: past its zero
        mov     cx,ENV_MAX
        sub     cx,di
        xor     al,al
        repne   scasb
        jne     ge_no                   ; no zero before the block's end
        jmp     ge_var
ge_found:
        mov     si,di                   ; ES:SI = the value; its length,
        xor     cx,cx                   ; no further than one past BX
ge_len:
        cmp     si,ENV_MAX
        jae     ge_no
        cmp     byte ptr es:[si],0
        je      ge_end
        inc     si
        inc     cx
        cmp     cx,bx
        jbe     ge_len
        jmp     short ge_no             ; longer than the field
ge_end:
        jcxz    ge_no                   ; empty
        inc     cx                      ; with its zero
        mov     si,di
        mov     di,[ge_dst]
        push    ds
        push    es
        pop     ds                      ; DS = the environment
        pop     es                      ; ES = this program
        rep     movsb
        push    es
        pop     ds                      ; DS = this program again
        clc
        jmp     short ge_out
ge_no:
        stc
ge_out:
        pop     es
        pop     di
        pop     si
        pop     cx
        pop     ax
        ret

;--- puts - print the $-terminated string at DS:DX.  Registers kept. --
puts:
        push    ax
        mov     ah,09h
        int     21h
        pop     ax
        ret

;--- data ------------------------------------------------------------
api_ent     dd  0

s_srv       db  '10.0.2.200',0
s_shr       db  'PMSHARE',0
s_usr       db  ACCT_MAX + 1 dup (0)        ; from PMSMBUSER
s_pwd       db  ACCT_MAX + 1 dup (0)        ; from PMSMBPASS
s_pat       db  '*',0

k_usr       db  'PMSMBUSER='
K_USRLEN    EQU $ - k_usr
k_pwd       db  'PMSMBPASS='
K_PWDLEN    EQU $ - k_pwd
ge_dst      dw  0                       ; get_env's: where the value goes,
ge_name     dw  0                       ; the name it looks for,
ge_nlen     dw  0                       ; and that name's length

msg_hi      db  'BA2API: PMDOS.386 redirector API test',13,10,'$'
msg_noacct  db  'BA2API: set PMSMBUSER and PMSMBPASS, 63 characters at most',13,10,'$'
msg_noapi   db  'BA2API: no bridge API (INT 2Fh 1684h gave 0:0)',13,10,'$'
msg_mok     db  'BA2API: mounted',13,10,'$'
msg_mfail   db  'BA2API: mount failed',13,10,'$'
msg_fok     db  'BA2API: findfirst ok',13,10,'$'
msg_ffail   db  'BA2API: findfirst failed',13,10,'$'

buf         db  NR_SIZE dup(0)
_T      ENDS
        END     start
