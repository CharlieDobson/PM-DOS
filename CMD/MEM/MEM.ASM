;=====================================================================
; MEM.ASM - MEM.EXE, the memory report, an EXTERNAL command
;
;   MEM             the summary table
;   MEM /D          plus every block in the DOS arena, and the 32-bit
;                   drivers DEVICE= loaded
;   MEM /F          plus the FREE blocks only
;   MEM /C          the programs and drivers below 1MB, one row each,
;                   and the summary in bytes - MS-DOS 6.22's layout
;   MEM /P          with any of them: a pause after each screenful
;
; MEM was an external in MS-DOS and is an external here.  It was
; briefly an internal in COMMAND.COM, which was the wrong place twice
; over: it made the interpreter carry a report nobody needs at the
; prompt, and it hid the fact that everything MEM does it does through
; the ordinary API - which is the interesting part, because a report
; that has to reach inside the kernel to work is a report that proves
; the kernel has no way to ask.
;
; What it asks:
;   21h/38h         the country's thousands separator
;   21h/F1h AL=4    extended memory size, as the BIOS reported it
;   21h/F1h AL=8    one block of one arena, by index
;   21h/F1h AL=9    the EMS page counts, which it has
;                   to ask for rather than call INT 67h: expanded
;                   memory is served to V86 guests and this is a
;                   native program at ring 3
;   21h/F1h AL=25h  the 32-bit drivers: NDF_COUNT, NDF_INFO for each
;                   one's name, image and kind, NDF_MEM for what it
;                   allocated after it was loaded
;   21h/F1h AL=20h  bytes of the first megabyte, for /C and /P: a
;                   block's name, the device chain, the screen's rows
;
; IT USED TO READ THE HEADERS ITSELF, from the pointer 21h/52h hands
; out, which is exactly what MEM did under real DOS and worked here for
; the same reason: the program and the kernel shared one address space.
; They stopped sharing it when native programs moved to ring 3, and the
; fix is the argument this program was written to make in the first
; place - a report that has to reach inside the kernel is a report
; proving the kernel has no way to ask.  Now it asks.
;
; Linked with:  wlink form raw bin option offset=0x2000
;=====================================================================
        .386
        INCLUDE PMDOS.INC
        INCLUDE NDRV.INC                ; the 32-bit drivers' row

;--- what a block's signature means, as ARENA.INC lays it out --------
MCB_LEN         EQU     16              ; the header, which is overhead
SIG_USED        EQU     'M'
SIG_FREE        EQU     'Z'
SIG_END         EQU     'E'

BLOCKS_MAX      EQU     2000            ; refuse to loop forever on a
                                        ; corrupted chain

;--- /C's table: a row for the system, one for each driver and one for
;--- each program that owns memory below 1MB.  A block makes one row at
;--- most and each region's walk stops at BLOCKS_MAX blocks, so the rows
;--- cannot outnumber ROWS_MAX.
ROW_KEY         EQU     0               ; dd - the owner's PSP, or a
                                        ; driver's block | ROWK_DRV
ROW_CONV        EQU     4               ; dd - bytes in conventional memory
ROW_UPPER       EQU     8               ; dd - bytes in upper memory
ROW_NAME        EQU     12              ; 8 bytes, zero padded
ROW_LEN         EQU     20
ROWS_MAX        EQU     2 * BLOCKS_MAX + 1
ROWK_DRV        EQU     80000000h       ; above any PSP segment
DEV_WALK        EQU     256             ; device headers followed at most

;--- the table's columns ----------------------------------------------
; The label field is LABEL_W wide (print_pad fills it), and col_kb
; prints two spaces and a NUM_W number after it, so the columns are
; provably where the numbers land.
LABEL_W         EQU     22              ; the row-label field
NUM_W           EQU     11              ; each number column

; The lines under the table: a label this wide puts a NUM_W number
; flush with the table's last column, which is where every figure on
; the screen ends.
LINE_W          EQU     LABEL_W + 2 * (2 + NUM_W) + 2

        INCLUDE CQPUT.INC

_MEM    SEGMENT USE32 PUBLIC 'CODE'
        ASSUME  CS:_MEM, DS:_MEM, ES:_MEM, SS:_MEM
        ORG     0

;=====================================================================
; D32 header
;=====================================================================
        D32_HEAD SLOT_IMAGE,<OFFSET mem_entry>,<MEM_BSS>,4096

;=====================================================================
mem_entry:
        ; THE COUNTRY'S THOUSANDS SEPARATOR, from 38h, as CMD.EXE asks
        ; for DIR's numbers: COUNTRY= decides, and without one the
        ; kernel answers for the United States and the comma stays.
        mov     edx,OFFSET ctry_buf
        mov     ax,3800h
        int     21h
        jc      me_nosep
        mov     al,byte ptr [ctry_buf+7]
        or      al,al
        jz      me_nosep
        cmp     al,'$'                  ; 09h would end the number there
        je      me_nosep
        mov     [num_sep],al
me_nosep:

        mov     esi,SLOT_PSP + PSP_TAIL
        movzx   ecx,byte ptr [esi]
        inc     esi
me_arg:
        or      ecx,ecx
        jz      me_argdone
        mov     al,[esi]
        cmp     al,0Dh
        je      me_argdone
        cmp     al,'/'
        je      me_slash
        cmp     al,'-'
        je      me_slash
        inc     esi
        dec     ecx
        jmp     short me_arg
me_slash:
        inc     esi
        dec     ecx
        jz      me_argdone
        mov     al,[esi]
        call    upcase
        cmp     al,'C'
        je      me_sw_c
        cmp     al,'D'
        je      me_sw_d
        cmp     al,'F'
        je      me_sw_f
        cmp     al,'P'
        je      me_sw_p
        cmp     al,'?'
        je      me_help
        jmp     me_badsw                ; the whole report sits in between

; /C IS A REPORT OF ITS OWN, so it goes with neither /D nor /F nor a
; second /C, and the switch that makes two is named, as 6.22 names it
; ("Too many parameters - /F", measured 2026-12-23).  /D with /F is
; what it always was.
me_sw_c:
        cmp     byte ptr [want_list],0
        jne     me_many
        cmp     byte ptr [want_class],0
        jne     me_many
        mov     byte ptr [want_class],1
        jmp     short me_argnext
me_sw_d:
        cmp     byte ptr [want_class],0
        jne     me_many
        mov     byte ptr [want_list],1
        jmp     short me_argnext
me_sw_f:
        cmp     byte ptr [want_class],0
        jne     me_many
        mov     byte ptr [want_list],1
        mov     byte ptr [free_only],1
        jmp     short me_argnext
me_sw_p:
        mov     byte ptr [want_page],1
me_argnext:
        inc     esi
        dec     ecx
        jmp     me_arg
me_argdone:
        call    pg_init

;=====================================================================
; The summary.
;
; Sizes are in KB and rounded DOWN, so the columns can be trusted not
; to add up to more memory than the machine has - which is the failure
; mode that makes a memory report useless.
;=====================================================================
        call    survey
        cmp     byte ptr [want_class],0
        je      me_summary
        call    classify
        jmp     me_done

me_summary:
        mov     edx,OFFSET msg_head1
        call    print
        mov     edx,OFFSET msg_head2
        call    print

        ; conventional memory - what a 16-bit DOS program can have
        mov     edx,OFFSET msg_row_conv
        call    row_label
        mov     eax,[c_total]
        shr     eax,10
        call    col_kb
        mov     eax,[c_used]
        shr     eax,10
        call    col_kb
        mov     eax,[c_free]
        shr     eax,10
        call    col_kb
        call    crlf

        ; upper memory, when there is any
        cmp     dword ptr [u_total],0
        je      no_upper
        mov     edx,OFFSET msg_row_upper
        call    row_label
        mov     eax,[u_total]
        shr     eax,10
        call    col_kb
        mov     eax,[u_used]
        shr     eax,10
        call    col_kb
        mov     eax,[u_free]
        shr     eax,10
        call    col_kb
        call    crlf
no_upper:

        ; the kernel and the two program slots, and the page tables at
        ; the top - OS Reserved: all of it in use
        mov     edx,OFFSET msg_row_sys
        call    row_label
        mov     eax,[x_osrsv]
        shr     eax,10
        push    eax
        call    col_kb                  ; total
        pop     eax
        call    col_kb                  ; used - all of it
        xor     eax,eax
        call    col_kb                  ; free - none
        call    crlf

        ; the arena, as the block chain actually stands
        mov     edx,OFFSET msg_row_arena
        call    row_label
        mov     eax,[a_total]
        shr     eax,10
        call    col_kb
        mov     eax,[a_used]
        shr     eax,10
        call    col_kb
        mov     eax,[a_free]
        shr     eax,10
        call    col_kb
        call    crlf

        mov     edx,OFFSET msg_head2
        call    print
        mov     edx,OFFSET msg_row_tot
        call    row_label
        mov     eax,[t_total]           ; the rows above, added up (survey)
        shr     eax,10
        call    col_kb
        mov     eax,[t_used]
        shr     eax,10
        call    col_kb
        mov     eax,[t_free]
        shr     eax,10
        call    col_kb
        call    crlf
        call    crlf

        ; THE LINES UNDER THE TABLE SHARE ITS RIGHT EDGE.  Each is a
        ; label padded to LINE_W, a number right-aligned in NUM_W, and
        ; a unit after it, so every figure on the screen ends in the
        ; same column as the table's Free column and the unit hangs
        ; off it.  They used to be three blocks with three edges - the
        ; numbers left-aligned after a padded label here, right-aligned
        ; to a column of their own for EMS, and the frame somewhere
        ; else again - which made the report hard to read on a real
        ; screen.
        ;
        ; The BIOS's own figure is not the table's total and is not
        ; supposed to be: it counts every byte above 1M, including the
        ; megabyte the kernel and the slots are sitting in.
        mov     edx,OFFSET msg_xms
        mov     eax,[x_memkb]
        call    line_kb

        mov     edx,OFFSET msg_largest
        mov     eax,[a_largest]
        shr     eax,10
        call    line_kb

        ; Expanded memory, and only when there is any.  MEM.EXE is a
        ; native program at ring 3 and cannot make an INT 67h call, so
        ; the kernel is asked instead - see 21h/F1h AL=9.
        mov     eax,0F109h
        int     21h
        or      eax,eax
        jz      me_noems
        mov     [e_total],ecx
        mov     [e_free],edx
        call    crlf
        mov     edx,OFFSET msg_ems
        mov     eax,[e_total]
        shl     eax,4                   ; 16K pages, in KB
        call    line_kb

        mov     edx,OFFSET msg_emsfr
        mov     eax,[e_free]
        shl     eax,4
        call    line_kb

me_noems:

        cmp     byte ptr [want_list],0
        je      me_done
        call    list_blocks
        call    list_dos
        cmp     byte ptr [free_only],0
        jne     me_done                 ; a driver is never free
        call    list_drv
me_done:
        mov     ax,4C00h
        int     21h

; /? IS AN ANSWER AND NOT A MISTAKE, so it does not share an exit
; code with an unrecognised switch, which is what it used to do.
me_help:
        mov     edx,OFFSET msg_usage
        call    print
        mov     ax,4C00h
        int     21h

; A MISTAKE IN THE COMMAND LINE GOES TO STANDARD ERROR, exit code 1, as
; 6.22's MEM puts it: MEM /C /F > FILE and MEM /X > FILE leave the file
; empty (measured 2026-12-23).
;
; me_many - ESI at the letter of the switch that made one report too
; many.  The switch is named as it was typed, up to the next blank or
; switch.
me_many:
        mov     edx,OFFSET msg_many
        call    eputs
        mov     dl,[esi-1]              ; the '/' or '-' in front
mm_put:
        call    eputc
        or      ecx,ecx                 ; ECX counts from the letter on
        jz      mm_end
        mov     dl,[esi]
        inc     esi
        dec     ecx
        cmp     dl,' '
        jbe     mm_end                  ; blank, tab or the CR
        cmp     dl,'/'
        jne     mm_put                  ; or the next switch
mm_end:
        jmp     short me_errend

; me_badsw - ESI at the character after the '/' or '-'.  6.22's line:
; the switch character and that one letter, in capitals, and no more -
; "/X" for /x, /XYZ and /X:1 alike, and "/" alone for a '/' that has a
; blank after it (measured 2026-12-23).  No usage after it.
me_badsw:
        mov     edx,OFFSET msg_badsw
        call    eputs
        mov     dl,[esi-1]
        call    eputc
        mov     al,[esi]
        cmp     al,' '
        jbe     me_errend               ; blank, tab or the CR: nothing
        call    upcase
        mov     dl,al
        call    eputc
me_errend:
        mov     edx,OFFSET msg_crlf
        call    eputs
        mov     ax,4C01h
        int     21h

;--- eputs - EDX -> a '$'-ended text, to standard error.  eputc - DL,
;--- the same way.  Registers preserved.
eputs:
        pushad
        mov     edi,edx
        mov     al,'$'
        or      ecx,-1
        cld
        repne   scasb
        not     ecx
        dec     ecx                     ; the length, the '$' left out
        mov     ebx,2
        mov     ah,40h
        int     21h
        popad
        ret
eputc:
        pushad
        mov     [err_ch],dl
        mov     edx,OFFSET err_ch
        mov     ecx,1
        mov     ebx,2
        mov     ah,40h
        int     21h
        popad
        ret

;=====================================================================
; survey - walk the arena once and total it up.
;
; Everything the summary prints comes from this walk, so the totals
; and the block list below can never disagree with each other.
;=====================================================================
survey:
        mov     ax,0F104h               ; extended memory, in KB
        int     21h
        jc      sv_noxms
        mov     [x_memkb],eax

        ; AND WHAT LIES PAST THE ARENA'S END, which is OS Reserved too:
        ; the page tables for memory above 256MB sit at the top of
        ; memory with the arena stopping below them (PAGING.INC,
        ; pg_hiram).  EBX is the arena's end.  Counted in KB so that
        ; the top of a machine near 4GB cannot overflow.
        add     eax,HMA_BASE / 1024     ; the top of memory, in KB
        shr     ebx,10
        sub     eax,ebx
        jbe     sv_noxms                ; nothing past it
        shl     eax,10
        add     [x_osrsv],eax
sv_noxms:

        xor     ebx,ebx                 ; block zero of the kernel's arena
sv_lp:
        mov     dl,F8_ARENA
        call    get_block
        jc      sv_out
        mov     eax,dword ptr [blk+F8_SIG]
        cmp     eax,SIG_END
        je      sv_out
        cmp     eax,SIG_USED
        je      sv_used

        mov     eax,dword ptr [blk+F8_SIZE]
        add     [a_free],eax
        cmp     eax,[a_largest]
        jbe     sv_next
        mov     [a_largest],eax
        jmp     short sv_next
sv_used:
        mov     eax,dword ptr [blk+F8_SIZE]
        add     [a_used],eax
sv_next:
        ; the header is overhead, and belongs in "used" either way
        add     dword ptr [a_used],MCB_LEN
        inc     ebx
        cmp     ebx,BLOCKS_MAX
        jb      sv_lp
sv_out:
        mov     eax,[a_used]
        add     eax,[a_free]
        mov     [a_total],eax

;--- and the conventional arena the DOS box runs in -------------------
; A separate chain in a separate place with a separate header format -
; sixteen bytes, 'M' or 'Z', a length in paragraphs - which MEM used to
; read where it lay, being a flat 32-bit program with the run of the
; machine.  It is not one any more; both walks go through the same call
; and the kernel is what knows the difference between the two shapes.
        xor     ebx,ebx
cv_lp:
        mov     dl,F8_CONV
        call    get_block
        jc      cv_out
        mov     eax,dword ptr [blk+F8_SIZE]
        cmp     dword ptr [blk+F8_OWNER],0
        je      cv_free
        add     [c_used],eax
        jmp     short cv_next
cv_free:
        add     [c_free],eax
        cmp     eax,[c_largest]
        jbe     cv_next
        mov     [c_largest],eax
cv_next:
        add     dword ptr [c_used],RMCB_SIZE    ; the header, as above
        inc     ebx
        cmp     ebx,BLOCKS_MAX
        jb      cv_lp
cv_out:
        mov     eax,[c_used]
        add     eax,[c_free]
        mov     [c_total],eax

;--- and upper memory, which is the same chain past umb_head ----------
; A THIRD PASS AND NOT A THIRD ARENA.  The kernel classifies, because
; the boundary is a word in the DOS data segment and this program runs
; in a segment of its own; all that arrives here is "the blocks in the
; region I asked about".  When DOS=UMB was never given there are none,
; u_total stays at zero, and the row is not printed - a report with an
; empty Upper line would be a report inviting the question.
;
; THE DISPLAY AND THE ROMS ARE NOT UPPER MEMORY.  The chain steps over
; them in blocks the system owns and names 'SC' (UMB.INC, umb_filler),
; and MEM used to count those as upper memory in use: 177K of 289K in
; QEMU with ANSI.SYS and DOSKEY loaded high, which take 9K.  MS-DOS
; 6.22 leaves them out (Upper 117,632 bytes, 15,088 used, measured
; 2026-12-23), and so does this: what is left is the memory a
; DEVICEHIGH or a LOADHIGH can have.  The header of each is counted,
; being the last paragraph of the run in front of it.
        xor     ebx,ebx
uv_lp:
        mov     dl,F8_UPPER
        call    get_block
        jc      uv_out
        call    blk_gap
        jc      uv_next                 ; only the header is memory
        mov     eax,dword ptr [blk+F8_SIZE]
        cmp     dword ptr [blk+F8_OWNER],0
        je      uv_free
        add     [u_used],eax
        jmp     short uv_next
uv_free:
        add     [u_free],eax
        cmp     eax,[u_largest]
        jbe     uv_next
        mov     [u_largest],eax
uv_next:
        add     dword ptr [u_used],RMCB_SIZE    ; the header, as above
        inc     ebx
        cmp     ebx,BLOCKS_MAX
        jb      uv_lp
uv_out:
        mov     eax,[u_used]
        add     eax,[u_free]
        mov     [u_total],eax

;--- and the rows added up, for both reports' Total memory lines - and
;--- they have to add up, or the table is worse than no table at all.
        mov     eax,[a_total]
        add     eax,[c_total]
        add     eax,[u_total]
        add     eax,[x_osrsv]
        mov     [t_total],eax
        mov     eax,[a_used]
        add     eax,[c_used]
        add     eax,[u_used]
        add     eax,[x_osrsv]
        mov     [t_used],eax
        mov     eax,[a_free]
        add     eax,[c_free]
        add     eax,[u_free]
        mov     [t_free],eax
        ret

;---------------------------------------------------------------------
; blk_gap - CF if the block in [blk] is one of the system's 'SC'
;           stretches: display memory, a ROM, the gap between two runs
;           of upper memory.  [hdrbuf] = its header when it is the
;           system's.  Registers preserved.
; hdr_gap - the same test on the header already in [hdrbuf].
;
; 'SC' AND SIX BLANKS, all eight bytes, as UMB.INC writes them.  A
; DEVICE= block is named by its file with zeros after the name
; (lm_setname), so a driver loaded from SC.SYS is a driver, not a gap.
;---------------------------------------------------------------------
blk_gap:
        cmp     dword ptr [blk+F8_OWNER],8
        jne     bg_no
        call    rd_hdr
        jc      bg_no
hdr_gap:
        cmp     dword ptr [blk+F8_OWNER],8
        jne     bg_no
        cmp     dword ptr [hdrbuf+RMCB_NAME],'  CS'     ; "SC  ", as bytes
        jne     bg_no
        cmp     dword ptr [hdrbuf+RMCB_NAME+4],'    '
        jne     bg_no
        stc
        ret
bg_no:
        clc
        ret

;---------------------------------------------------------------------
; rd_hdr - the sixteen-byte header of the block in [blk] into [hdrbuf]
;          (DOS's: the name is at RMCB_NAME).  CF, and [hdrbuf] zero,
;          if the kernel would not read it.  Registers preserved.
; peek   - EBX = an address below 1MB, ECX = bytes, EDI -> where they
;          go.  21h/F1h AL=20h, which a native program needs for any
;          byte down there.  CF, and the buffer zero, on a refusal.
;          Registers preserved.
;---------------------------------------------------------------------
rd_hdr:
        push    ebx
        push    ecx
        push    edi
        mov     ebx,dword ptr [blk+F8_ADDR]
        mov     ecx,RMCB_SIZE
        mov     edi,OFFSET hdrbuf
        call    peek
        pop     edi
        pop     ecx
        pop     ebx
        ret

peek:
        push    eax
        push    ecx
        push    edi
        mov     eax,(LMF_READ SHL 16) OR 0F120h
        int     21h
        pop     edi
        pop     ecx
        jnc     pk_out
        push    ecx
        push    edi
        xor     al,al
        cld
        rep     stosb
        pop     edi
        pop     ecx
        stc
pk_out:
        pop     eax
        ret

;---------------------------------------------------------------------
; get_block - EBX = which block, DL = which arena.  Fills [blk].
;             CF when there is no such block.
;
; 21h/F1h AL=8, which exists because a program cannot read either arena
; for itself now that it runs at ring 3 in a segment of its own.  The
; walk is by INDEX rather than by following the chain, so a damaged
; chain stops the kernel's walk rather than spinning this one.
;---------------------------------------------------------------------
get_block:
        push    eax
        push    ebx
        push    edi
        movzx   edx,dl
        mov     edi,OFFSET blk
        mov     ax,0F108h
        int     21h
        pop     edi
        pop     ebx
        pop     eax
        ret

;=====================================================================
; classify - MEM /C: who has the memory below 1MB, then the summary in
;            bytes, in MS-DOS 6.22's layout (its headings and lines,
;            measured 2026-12-23: LT65.TXT, N7).
;
; A ROW FOR EACH OWNER, IN THE ORDER THE CHAIN MEETS THEM, as 6.22 has
; it: a program's blocks - its own, its environment, what it asked for
; - are one row whatever region they are in, and two copies of one
; program are two rows (DOSKEY twice, measured).  The system's blocks
; are the first row, named PMDOS as 6.22 names its own MSDOS; each
; driver DEVICE= or DEVICEHIGH= loaded is a row of its own.  The free
; blocks are the last.
;
; EVERY BLOCK'S HEADER IS IN ITS OWNER'S ROW, and a free block's is the
; system's, so the columns add up to the summary's Conventional and
; Upper exactly as survey counts them.  The 'SC' stretches are not
; memory (survey) and only their headers are counted, with the system.
;=====================================================================
classify:
        mov     edi,OFFSET rows         ; row 0: the system's
        mov     dword ptr [edi+ROW_KEY],-1
        mov     eax,dword ptr [c_sysname]
        mov     dword ptr [edi+ROW_NAME],eax
        mov     eax,dword ptr [c_sysname+4]
        mov     dword ptr [edi+ROW_NAME+4],eax
        mov     dword ptr [rows_n],1

        mov     dword ptr [cl_col],ROW_CONV
        mov     byte ptr [ld_region],F8_CONV
        call    cl_walk
        mov     dword ptr [cl_col],ROW_UPPER
        mov     byte ptr [ld_region],F8_UPPER
        call    cl_walk

        mov     edx,OFFSET msg_c_title
        call    print
        mov     edx,OFFSET msg_c_head1
        call    print
        mov     edx,OFFSET msg_c_head2
        call    print
        mov     esi,OFFSET rows
        mov     ecx,[rows_n]
cf_rows:
        call    row_out
        add     esi,ROW_LEN
        dec     ecx
        jnz     cf_rows
        mov     esi,OFFSET frow
        call    row_out

        mov     edx,OFFSET msg_c_sum
        call    print
        mov     edx,OFFSET msg_c_dash
        call    print
        mov     edx,OFFSET msg_row_conv
        mov     eax,[c_total]
        mov     esi,[c_used]
        mov     edi,[c_free]
        call    sum_row
        mov     edx,OFFSET msg_row_upper
        mov     eax,[u_total]
        mov     esi,[u_used]
        mov     edi,[u_free]
        call    sum_row
        mov     edx,OFFSET msg_row_sys
        mov     eax,[x_osrsv]
        mov     esi,eax
        xor     edi,edi
        call    sum_row
        mov     edx,OFFSET msg_row_arena
        mov     eax,[a_total]
        mov     esi,[a_used]
        mov     edi,[a_free]
        call    sum_row
        mov     edx,OFFSET msg_c_dash
        call    print
        mov     edx,OFFSET msg_row_tot
        mov     eax,[t_total]
        mov     esi,[t_used]
        mov     edi,[t_free]
        call    sum_row
        call    crlf
        mov     edx,OFFSET msg_c_under
        mov     eax,[c_total]
        add     eax,[u_total]
        mov     esi,[c_used]
        add     esi,[u_used]
        mov     edi,[c_free]
        add     edi,[u_free]
        call    sum_row
        call    crlf
        mov     edx,OFFSET msg_c_exec
        mov     eax,[c_largest]
        call    big_row
        mov     edx,OFFSET msg_c_umb
        mov     eax,[u_largest]
        call    big_row
        ret

;--- cl_walk - every block of the region in [ld_region] into the rows,
;--- in the column [cl_col] names
cl_walk:
        xor     ebx,ebx
clw_lp:
        mov     dl,[ld_region]
        call    get_block
        jc      clw_out
        call    cl_block
        inc     ebx
        cmp     ebx,BLOCKS_MAX
        jb      clw_lp
clw_out:
        ret

;--- cl_block - the block in [blk], counted in its row.  Registers
;--- preserved.
cl_block:
        pushad
        call    rd_hdr
        mov     ecx,[cl_col]
        mov     eax,dword ptr [blk+F8_OWNER]
        or      eax,eax
        jz      clb_free
        cmp     eax,8
        je      clb_sys

        call    row_find                ; a program's: its row, or a new
        jnc     clb_add                 ; one named for it
        call    row_new
        jc      clb_system              ; no room: cannot happen (ROWS_MAX)
        call    prog_name
        jmp     short clb_add

clb_sys:
        call    hdr_gap
        jc      clb_hdr                 ; the display or a ROM
        mov     eax,dword ptr [blk+F8_ADDR]
        add     eax,RMCB_SIZE
        call    drv_find                ; a driver's image starts the block
        jc      clb_system
        mov     edi,OFFSET drow         ; its name first: one row a name
        call    drv_name
        call    drv_row
        jc      clb_system
        jmp     short clb_add
clb_system:
        mov     edi,OFFSET rows
clb_add:
        mov     eax,dword ptr [blk+F8_SIZE]
        add     eax,RMCB_SIZE
        add     [edi+ecx],eax
        jmp     short clb_out
clb_free:
        mov     eax,dword ptr [blk+F8_SIZE]
        add     [frow+ecx],eax
clb_hdr:
        add     dword ptr [rows+ecx],RMCB_SIZE  ; the header, the system's
clb_out:
        popad
        ret

;--- row_find - EAX = a key.  EDI -> its row, or CF if there is none.
;--- The system's row is never found this way.
row_find:
        push    ecx
        mov     edi,OFFSET rows + ROW_LEN
        mov     ecx,[rows_n]
        dec     ecx
        jz      rf_none
rf_lp:
        cmp     [edi+ROW_KEY],eax
        je      rf_got
        add     edi,ROW_LEN
        dec     ecx
        jnz     rf_lp
rf_none:
        pop     ecx
        stc
        ret
rf_got:
        pop     ecx
        clc
        ret

;--- row_new - EAX = a key.  EDI -> a new row for it, empty, or CF when
;--- the table is full.
row_new:
        push    ecx
        mov     ecx,[rows_n]
        cmp     ecx,ROWS_MAX
        jae     rn_full
        imul    edi,ecx,ROW_LEN
        add     edi,OFFSET rows
        inc     dword ptr [rows_n]
        mov     [edi+ROW_KEY],eax
        xor     ecx,ecx
        mov     [edi+ROW_CONV],ecx
        mov     [edi+ROW_UPPER],ecx
        mov     [edi+ROW_NAME],ecx
        mov     [edi+ROW_NAME+4],ecx
        pop     ecx
        clc
        ret
rn_full:
        pop     ecx
        stc
        ret

;--- prog_name - EDI -> a program's new row, EAX = its PSP segment.
;--- The name DOS put in the header of the PSP's own block (lm_setname)
;--- - believed when that header is one, owned by the PSP itself - or
;--- else the name in this block's header, or else "???".  Registers
;--- preserved.
prog_name:
        pushad
        mov     ebp,edi
        movzx   eax,ax
        cmp     eax,V86_TPA SHR 4
        jbe     pn_own                  ; no block starts down there
        mov     edx,eax
        shl     eax,4
        lea     ebx,[eax-RMCB_SIZE]
        mov     ecx,RMCB_SIZE
        mov     edi,OFFSET namebuf
        call    peek
        jc      pn_own
        cmp     byte ptr [namebuf+RMCB_SIG],'M'
        je      pn_sig
        cmp     byte ptr [namebuf+RMCB_SIG],'Z'
        jne     pn_own
pn_sig:
        cmp     word ptr [namebuf+RMCB_OWN],dx
        jne     pn_own
        mov     esi,OFFSET namebuf + RMCB_NAME
        call    name_copy
        jnc     pn_out
pn_own:
        mov     esi,OFFSET hdrbuf + RMCB_NAME
        call    name_copy
        jnc     pn_out
        mov     esi,OFFSET c_noname
        call    name_copy
pn_out:
        popad
        ret

;--- drv_name - EDI -> a row for a driver's name; [hdrbuf] its block's
;--- header, [devbuf] the device header the block starts with.  The
;--- block's name, which DEVICE= gives it from the file (lm_setname);
;--- a character device's own name when the block has none; else
;--- "DRIVER" - a block device's header has no name.  Registers
;--- preserved.
drv_name:
        pushad
        mov     ebp,edi
        mov     esi,OFFSET hdrbuf + RMCB_NAME
        call    name_copy
        jnc     dn_out
        test    word ptr [devbuf+DEVH_ATTR],DEV_ATTR_CHAR
        jz      dn_block
        mov     esi,OFFSET devbuf + DEVH_NAME
        call    name_copy
        jnc     dn_out
dn_block:
        mov     esi,OFFSET c_drvname
        call    name_copy
dn_out:
        popad
        ret

;--- drv_row - EDI -> the row of the driver named in [drow]: the one
;--- already counted under that name, as 6.22 adds its three RAMDRIVEs,
;--- two low and one high, into one row where the first stands
;--- (measured 2026-12-23) - a program is a row a PSP - or a new one.
;--- CF when the table is full.  Registers preserved but EDI.
drv_row:
        push    eax
        push    ecx
        mov     edi,OFFSET rows + ROW_LEN
        mov     ecx,[rows_n]
        dec     ecx
        jz      drw_new
drw_lp:
        test    dword ptr [edi+ROW_KEY],ROWK_DRV
        jz      drw_next
        mov     eax,dword ptr [drow+ROW_NAME]
        cmp     [edi+ROW_NAME],eax
        jne     drw_next
        mov     eax,dword ptr [drow+ROW_NAME+4]
        cmp     [edi+ROW_NAME+4],eax
        je      drw_got
drw_next:
        add     edi,ROW_LEN
        dec     ecx
        jnz     drw_lp
drw_new:
        mov     eax,dword ptr [blk+F8_ADDR]
        or      eax,ROWK_DRV
        call    row_new
        jc      drw_out
        mov     eax,dword ptr [drow+ROW_NAME]
        mov     [edi+ROW_NAME],eax
        mov     eax,dword ptr [drow+ROW_NAME+4]
        mov     [edi+ROW_NAME+4],eax
drw_got:
        clc
drw_out:
        pop     ecx
        pop     eax
        ret

;--- name_copy - ESI -> eight bytes of a name, EBP -> a row.  Into the
;--- row's name: up to a zero, the blanks at the end dropped, and a
;--- control character, a '$' (which ends a 09h string) or a byte past
;--- 7Eh shown as '?'.  CF, and the row's name untouched, if that
;--- leaves nothing.  Registers preserved.
name_copy:
        pushad
        mov     edi,OFFSET namewrk
        xor     edx,edx                 ; the length, blanks at the end
        xor     ebx,ebx                 ; not counted
        mov     ecx,8
nc_lp:
        mov     al,[esi]
        or      al,al
        jz      nc_end
        inc     esi
        inc     ebx
        cmp     al,' '
        je      nc_put                  ; a blank: kept if more follows
        jb      nc_odd
        cmp     al,'$'
        je      nc_odd
        cmp     al,7Eh
        jbe     nc_char
nc_odd:
        mov     al,'?'
nc_char:
        mov     edx,ebx                 ; the name reaches this far
nc_put:
        mov     [edi],al
        inc     edi
        dec     ecx
        jnz     nc_lp
nc_end:
        or      edx,edx
        jz      nc_none
        lea     edi,[ebp+ROW_NAME]
        mov     esi,OFFSET namewrk
        mov     ecx,edx
        cld
        rep     movsb
        mov     ecx,8
        sub     ecx,edx
        xor     al,al
        rep     stosb
        popad
        clc
        ret
nc_none:
        popad
        stc
        ret

;--- drv_find - EAX = a flat address.  CF clear, and [devbuf] the header,
;--- if a device header in the chain is there; CF if none is.  The chain
;--- starts at NUL, in the DOS data segment (GLOL_NUL), and is followed
;--- DEV_WALK links at most.  Registers preserved.
drv_find:
        pushad
        mov     ebp,eax
        mov     ebx,DOSDATA + GLOL_NUL
        mov     edx,DEV_WALK
        mov     edi,OFFSET devbuf
        mov     ecx,DEVH_LEN
df_lp:
        call    peek
        jc      df_none
        cmp     ebx,ebp
        je      df_got
        movzx   eax,word ptr [devbuf+DEVH_NEXT]         ; the offset
        cmp     eax,0FFFFh
        je      df_none
        movzx   ebx,word ptr [devbuf+DEVH_NEXT+2]       ; the segment
        shl     ebx,4
        add     ebx,eax
        dec     edx
        jnz     df_lp
df_none:
        popad
        stc
        ret
df_got:
        popad
        clc
        ret

;--- row_out - ESI -> a row: its name, then the total, conventional and
;--- upper columns, each in bytes and in KB.  Registers preserved.
row_out:
        pushad
        mov     edx,OFFSET msg_2sp
        call    print
        lea     ebx,[esi+ROW_NAME]
        mov     edi,OFFSET dv_name
        mov     ecx,8
ro_nm:
        mov     al,[ebx]
        or      al,al
        jz      ro_nmend
        mov     [edi],al
        inc     ebx
        inc     edi
        dec     ecx
        jnz     ro_nm
ro_nmend:
        mov     byte ptr [edi],'$'
        mov     edx,OFFSET dv_name
        mov     ebx,8
        call    print_pad
        mov     eax,[esi+ROW_CONV]
        add     eax,[esi+ROW_UPPER]
        mov     ebx,10
        call    fig_k
        mov     eax,[esi+ROW_CONV]
        mov     ebx,11
        call    fig_k
        mov     eax,[esi+ROW_UPPER]
        mov     ebx,11
        call    fig_k
        call    crlf
        popad
        ret

;--- fig_k - EAX bytes, right-aligned EBX wide, then "(nK)" eight wide
fig_k:
        call    pdec_cw
        mov     ebx,8
        jmp     kpar_cw

;--- sum_row - the summary's: the label at EDX sixteen wide, then EAX,
;--- ESI and EDI right-aligned where 6.22's columns end.  Registers
;--- preserved.
sum_row:
        pushad
        push    edx
        mov     edx,OFFSET msg_2sp
        call    print
        pop     edx
        mov     ebx,16
        call    print_pad
        mov     ebx,12
        call    pdec_cw
        mov     eax,esi
        mov     ebx,13
        call    pdec_cw
        mov     eax,edi
        call    pdec_cw
        call    crlf
        popad
        ret

;--- big_row - the label at EDX thirty-one wide, EAX bytes fifteen wide
;--- and "(nK)" nine.  Registers preserved.
big_row:
        pushad
        push    edx
        mov     edx,OFFSET msg_2sp
        call    print
        pop     edx
        mov     ebx,31
        call    print_pad
        mov     ebx,15
        call    pdec_cw
        mov     ebx,9
        call    kpar_cw
        call    crlf
        popad
        ret

;=====================================================================
; list_dos - the chain a DOS program lives in, block by block, with
;            the region each block is in.
;
; THE ARENA LISTING ABOVE CANNOT ANSWER THE QUESTION LOADHIGH RAISES.
; It walks the kernel's own heap above 2MB, which is where native
; programs live and where nothing a DEVICEHIGH or a LOADHIGH touches
; ever goes.  "Did it load high?" is a question about this chain, and
; before there were two regions in it there was nothing to ask.
;
; Conventional and upper are one chain and the kernel is what knows
; where the join is, so this is two walks of one chain rather than one
; walk with a comparison - see F8_UPPER.  Printing them in order keeps
; the addresses ascending, which is what makes a listing readable.
;=====================================================================
list_dos:
        call    crlf
        mov     edx,OFFSET msg_dhead1
        call    print
        mov     edx,OFFSET msg_dhead2
        call    print

        mov     byte ptr [ld_region],F8_CONV
        call    ld_walk
        mov     byte ptr [ld_region],F8_UPPER
        call    ld_walk
        ret

ld_walk:
        xor     ebx,ebx
ld_lp:
        mov     dl,[ld_region]
        call    get_block
        jc      ld_out
        cmp     dword ptr [blk+F8_SIG],SIG_USED
        jne     ld_show                 ; a free block, which /F wants too
        cmp     byte ptr [free_only],0
        jne     ld_next                 ; /F asked for the free ones only
ld_show:
        push    ebx

        ; the DATA, which is a paragraph past the header and is the
        ; segment the program was handed - the number it would print
        ; if you asked it where it was
        mov     eax,dword ptr [blk+F8_ADDR]
        shr     eax,4
        inc     eax
        call    puthex16
        mov     edx,OFFSET msg_2sp
        call    print

        mov     eax,dword ptr [blk+F8_SIZE]
        mov     ebx,12
        call    pdec_cw
        mov     edx,OFFSET msg_2sp
        call    print

        mov     eax,dword ptr [blk+F8_OWNER]
        or      eax,eax
        jnz     ld_owner
        mov     edx,OFFSET msg_dnoown
        call    print
        jmp     short ld_area
ld_owner:
        mov     ebx,6
        call    pdec_cw
ld_area:
        mov     edx,OFFSET msg_2sp
        call    print
        mov     edx,OFFSET msg_aconv
        cmp     byte ptr [ld_region],F8_CONV
        je      ld_parea
        mov     edx,OFFSET msg_aupper
ld_parea:
        call    print

        cmp     dword ptr [blk+F8_SIG],SIG_USED
        je      ld_pused
        mov     edx,OFFSET msg_isfree
        call    print
        pop     ebx
        jmp     ld_next
ld_pused:
        mov     edx,OFFSET msg_used
        call    print
        pop     ebx
ld_next:
        inc     ebx
        cmp     ebx,BLOCKS_MAX
        jb      ld_lp
ld_out:
        ret

;--- puthex16 - AX, four digits.  A segment is four and printing eight
;--- of them puts four zeroes in front of every line for no reason.
puthex16:
        pushad
        mov     edi,OFFSET hexbuf
        mov     ecx,4
        shl     eax,16
        jmp     ph_lp                   ; puthex32's loop, four times round

;=====================================================================
; list_blocks - the arena, block by block.
;
; The owner is the OWNER ID the block was allocated under, not a PSP
; address: PM-DOS tags memory with a monotonic id because a nested
; program shares its parent's PSP address.  Id 1 is the shell, and a
; block owned by 0 is the kernel's own.
;=====================================================================
list_blocks:
        call    crlf
        mov     edx,OFFSET msg_bhead1
        call    print
        mov     edx,OFFSET msg_bhead2
        call    print

        xor     ebx,ebx
lb_lp:
        mov     dl,F8_ARENA
        call    get_block
        jc      lb_out
        mov     eax,dword ptr [blk+F8_SIG]
        cmp     eax,SIG_END
        je      lb_out
        cmp     eax,SIG_USED
        je      lb_used

        push    ebx
        call    lb_common
        mov     edx,OFFSET msg_noowner  ; a free block has no owner
        call    print
        mov     edx,OFFSET msg_isfree
        call    print
        pop     ebx
        jmp     short lb_next
lb_used:
        cmp     byte ptr [free_only],0
        jne     lb_next                 ; /F asked for the free ones only
        push    ebx
        call    lb_common
        mov     eax,dword ptr [blk+F8_OWNER]
        mov     ebx,6
        call    pdec_cw
        mov     edx,OFFSET msg_used
        call    print
        pop     ebx
lb_next:
        inc     ebx
        cmp     ebx,BLOCKS_MAX
        jb      lb_lp
lb_out:
        ret

; lb_common - the address and size columns, which both rows share.
lb_common:
        mov     eax,dword ptr [blk+F8_ADDR]
        add     eax,MCB_LEN             ; the payload, which is what the
        call    puthex32                ; program was actually handed
        mov     edx,OFFSET msg_2sp
        call    print
        mov     eax,dword ptr [blk+F8_SIZE]
        mov     ebx,15
        call    pdec_cw
        mov     edx,OFFSET msg_2sp
        call    print
        ret

;=====================================================================
; list_drv - the 32-bit drivers DEVICE= loaded, one line each.
;
; THEIR MEMORY IS IN THE ARENA LISTING ALREADY, as blocks the kernel
; owns (owner 0), and nothing there says which driver a block is
; for.  So each driver is named here with the two figures the kernel
; keeps for it: the image, which is the block at the same address in
; the arena listing, and what the driver asked for after it was loaded
; - a RAM disk's sectors, a card's buffers, a stack's sockets - which
; is often far the larger.  With no driver loaded nothing is printed,
; as with upper memory.
;=====================================================================
list_drv:
        mov     eax,(NDF_COUNT SHL 16) OR 0F125h
        int     21h
        jc      lv_out                  ; a kernel without the call
        or      ecx,ecx
        jz      lv_out
        mov     [dv_count],ecx

        call    crlf
        mov     edx,OFFSET msg_vhead1
        call    print
        mov     edx,OFFSET msg_vhead2
        call    print

        xor     ebx,ebx
lv_lp:
        cmp     ebx,[dv_count]
        jae     lv_out
        cmp     ebx,256
        jae     lv_out                  ; DL carries the row, and no more
        push    ebx
        mov     edx,ebx
        mov     edi,OFFSET dv_row
        mov     eax,(NDF_INFO SHL 16) OR 0F125h
        int     21h
        jc      lv_gone

        call    lv_name
        mov     edx,OFFSET msg_2sp
        call    print
        mov     eax,dword ptr [dv_row+ND_BASE]
        call    puthex32
        mov     edx,OFFSET msg_2sp
        call    print
        mov     eax,dword ptr [dv_row+ND_SIZE]
        mov     ebx,13
        call    pdec_cw
        mov     edx,OFFSET msg_2sp
        call    print

        mov     edx,[esp]               ; the row again
        mov     eax,(NDF_MEM SHL 16) OR 0F125h
        int     21h
        jc      lv_nomem                ; a kernel from before NDF_MEM
        mov     eax,ecx
        mov     ebx,17
        call    pdec_cw
        jmp     short lv_kind
lv_nomem:
        mov     edx,OFFSET msg_vnomem
        call    print
lv_kind:
        mov     edx,OFFSET msg_2sp
        call    print
        call    lv_type
        call    print
        call    crlf
        pop     ebx
        inc     ebx
        jmp     lv_lp
lv_gone:
        pop     ebx
lv_out:
        ret

;--- lv_name - the row's name, eight characters.  It comes from the
;--- driver's own table, so a control character or a '$' (which would
;--- end the string early for 09h) is shown as '?'.
lv_name:
        pushad
        mov     esi,OFFSET dv_row + ND_NAME
        mov     edi,OFFSET dv_name
        mov     ecx,8
lvn_lp:
        mov     al,[esi]
        cmp     al,' '
        jb      lvn_odd
        cmp     al,'$'
        jne     lvn_put
lvn_odd:
        mov     al,'?'
lvn_put:
        mov     [edi],al
        inc     esi
        inc     edi
        dec     ecx
        jnz     lvn_lp
        mov     byte ptr [edi],'$'
        mov     edx,OFFSET dv_name
        call    print
        popad
        ret

;--- lv_type - EDX -> what kind of driver the row's flags say it is,
;--- the first of these it has.  A driver with no flag the kernel knows
;--- of is "other" (NDTEST.SYS is one).
lv_type:
        mov     eax,dword ptr [dv_row+ND_FLAGS]
        mov     edx,OFFSET msg_kdisk
        test    eax,NDTF_DISK
        jnz     lvt_out
        mov     edx,OFFSET msg_kredir
        test    eax,NDTF_REDIR
        jnz     lvt_out
        mov     edx,OFFSET msg_kstack
        test    eax,NDTF_STACK
        jnz     lvt_out
        mov     edx,OFFSET msg_knic
        test    eax,NDTF_NIC
        jnz     lvt_out
        mov     edx,OFFSET msg_ksound
        test    eax,NDTF_AUDIO
        jnz     lvt_out
        mov     edx,OFFSET msg_kother
lvt_out:
        ret

;=====================================================================
; Output helpers
;=====================================================================

; print_raw - EDX -> a '$'-terminated string
        CQ_PRINT print_raw

;---------------------------------------------------------------------
; print - EDX -> a '$'-terminated string; with /P, a pause after each
;         screenful.  Registers preserved.
;
; THE PAUSE COMES BEFORE THE LINE THAT WOULD NOT FIT, not after the
; one that filled the screen, so output that ends on a full screen
; ends without one.  Lines are counted as they go out, which every
; report here shares by printing through this; a line printed in
; pieces is one line.  6.22 pauses after 24 lines on a 25-line screen
; and not at all for 33 on a 50-line one, and puts its prompt in the
; file when the report is redirected (measured 2026-12-23) - so does
; this.  With standard input on NUL, or on a file with nothing left
; in it, 6.22 prints the prompt and goes on (MEM /C /P < NUL, measured
; 2026-12-23); here in_eof says so and no key is read.  The text goes
; by 40h: a line is a piece of the string, with no '$' after it to end
; a 09h.
;---------------------------------------------------------------------
print:
        cmp     byte ptr [want_page],0
        je      print_raw
        pushad
        mov     esi,edx
pr_line:
        mov     edi,esi
pr_scan:
        mov     al,[edi]
        cmp     al,'$'
        je      pr_tail
        inc     edi
        cmp     al,10
        jne     pr_scan
        call    pr_put                  ; [ESI, EDI): a line, LF and all
        inc     dword ptr [pg_count]
        mov     esi,edi
        jmp     short pr_line
pr_tail:
        cmp     edi,esi
        je      pr_out
        call    pr_put                  ; the start of one
pr_out:
        popad
        ret

; pr_put - [ESI, EDI) to the standard output, after the pause if the
; screen is full.  ESI and EDI preserved.
pr_put:
        mov     eax,[pg_count]
        cmp     eax,[pg_max]
        jb      pp_say
        mov     edx,OFFSET msg_more
        call    print_raw
        call    in_eof                  ; nothing to read: no wait
        jc      pp_go
        mov     ah,08h                  ; a key, not shown
        int     21h
        or      al,al
        jnz     pp_go
        mov     ah,08h                  ; an extended key: its second
        int     21h                     ; half, thrown away
pp_go:
        mov     dword ptr [pg_count],0
pp_say:
        mov     edx,esi
        mov     ecx,edi
        sub     ecx,esi
        mov     ebx,1
        mov     ah,40h
        int     21h
        ret

; in_eof - CF set when standard input can give nothing more: NUL, or a
;          file at its end.  CMD's, the one copy in INC\CQPUT.INC.
        CQ_INEOF in_eof

;--- pg_init - with /P, the lines on a page: the screen's rows less one
;--- for the prompt, from the BIOS's count at 0040:0084 (rows less one
;--- already).  A value no screen has is taken as 25 rows.
pg_init:
        cmp     byte ptr [want_page],0
        je      pgi_out
        push    ebx
        push    ecx
        push    edi
        mov     ebx,0484h
        mov     ecx,1
        mov     edi,OFFSET pg_rows
        call    peek
        pop     edi
        pop     ecx
        pop     ebx
        jc      pgi_out
        movzx   eax,byte ptr [pg_rows]
        cmp     eax,9
        jb      pgi_out
        mov     [pg_max],eax
pgi_out:
        ret

        CQ_CRLF_MSG crlf

        CQ_UPCASE upcase

; col_kb - two spaces, then EAX right-aligned in a NUM_W column
col_kb:
        push    eax
        mov     edx,OFFSET msg_2sp
        call    print
        pop     eax
        mov     ebx,NUM_W
        call    pdec_cw
        ret

; line_kb  - the label at EDX (LINE_W wide), EAX right-aligned in
;            NUM_W, ' KB' and a new line
line_kb:
        call    line_fig
        mov     edx,OFFSET msg_kb
        call    print
        ret
line_fig:
        mov     ebx,LINE_W
        call    print_pad
        mov     ebx,NUM_W
        call    pdec_cw
        ret

; row_label - the table row's name at EDX, padded to LABEL_W
row_label:
        mov     ebx,LABEL_W
                                        ; and on into print_pad
; print_pad - EDX -> a '$'-terminated string, printed and then blanks
;             up to EBX columns.  Everything preserved.
;
; THE LABELS ARE STORED BARE AND PADDED HERE.  They used to carry their
; padding as counted runs of blanks, which kept the columns provable
; and cost nearly 300 bytes of spaces - the cluster that decided
; whether MEM.EXE fitted on the boot diskette.  The column is just as
; provable counted at run time.
print_pad:
        pushad
        call    print
        mov     edi,edx
pp_len:
        cmp     byte ptr [edi],'$'
        je      pp_got
        inc     edi
        jmp     short pp_len
pp_got:
        sub     edi,edx                 ; the label's length
        sub     ebx,edi
        jle     pp_out
        mov     edx,OFFSET msg_1sp
pp_blank:
        call    print
        dec     ebx
        jnz     pp_blank
pp_out:
        popad
        ret

;---------------------------------------------------------------------
; pdec_c  - EAX in decimal, the thousands grouped with num_sep (the
;           country's separator, 38h)
; pdec_cw - the same, right-aligned in a field EBX wide
;
; Built backwards into a buffer, which is the only way to know where
; the commas go before you know how many digits there are.
;---------------------------------------------------------------------
pdec_c:
        mov     ebx,0
pdec_cw:
        pushad
        mov     edi,OFFSET numbuf + 23
        mov     byte ptr [edi],'$'
        call    pc_build
        jmp     short pc_pad

; kpar_cw - EAX bytes as "(nK)", n rounded to the nearest KB as 6.22
;           rounds it (480 bytes "(0K)", 565,984 "(553K)"), right-
;           aligned in a field EBX wide
kpar_cw:
        pushad
        add     eax,512
        shr     eax,10
        mov     edi,OFFSET numbuf + 21
        mov     byte ptr [edi],'K'
        mov     byte ptr [edi+1],')'
        mov     byte ptr [edi+2],'$'
        call    pc_build
        dec     edi
        mov     byte ptr [edi],'('
        jmp     short pc_pad

; pc_build - EAX in decimal, grouped, ending just before EDI; EDI comes
; back at its first character.  At most thirteen of them.
pc_build:
        xor     ebp,ebp                 ; digits since the last comma
        mov     ecx,10
pc_lp:
        xor     edx,edx
        div     ecx
        dec     edi
        add     dl,'0'
        mov     [edi],dl
        inc     ebp
        or      eax,eax
        jz      pc_done
        cmp     ebp,3
        jne     pc_lp
        dec     edi
        mov     dl,[num_sep]            ; the digit is stored: DL is free
        mov     [edi],dl
        xor     ebp,ebp
        jmp     short pc_lp
pc_done:
        ret

pc_pad:
        ; EBX = field width; pad with blanks on the left
        mov     eax,OFFSET numbuf + 23
        sub     eax,edi                 ; characters produced
        sub     ebx,eax
        jle     pc_say
pc_pad2:
        dec     edi
        mov     byte ptr [edi],' '
        dec     ebx
        jnz     pc_pad2
pc_say:
        mov     edx,edi
        call    print
        popad
        ret

; puthex32 - EAX as eight hex digits
puthex32:
        pushad
        mov     edi,OFFSET hexbuf
        mov     ecx,8
ph_lp:
        rol     eax,4
        mov     dl,al
        and     dl,0Fh
        add     dl,'0'
        cmp     dl,'9'
        jbe     ph_dig
        add     dl,7
ph_dig:
        mov     [edi],dl
        inc     edi
        dec     ecx
        jnz     ph_lp
        mov     byte ptr [edi],'$'
        mov     edx,OFFSET hexbuf
        call    print
        popad
        ret

;=====================================================================
; Data
;=====================================================================
want_list   db  0
free_only   db  0
num_sep     db  ','                     ; the thousands separator, 38h's
            db  0
want_class  db  0                       ; /C
want_page   db  0                       ; /P
pg_rows     db  0                       ; 0040:0084, as pg_init read it
            db  0
pg_count    dd  0                       ; lines on the screen since the
pg_max      dd  24                      ; last pause, and how many fit
t_total     dd  0                       ; every row of the summary,
t_used      dd  0                       ; added up
t_free      dd  0
cl_col      dd  0                       ; ROW_CONV or ROW_UPPER
rows_n      dd  0                       ; rows in use, the system's too
frow        dd  0,0,0                   ; the free blocks, as a row
            db  'Free',0,0,0,0
drow        db  ROW_LEN dup (0)         ; a driver's name, before its row
c_sysname   db  'PMDOS',0,0,0           ; the system's row
c_drvname   db  'DRIVER',0,0            ; a driver with no name to show
c_noname    db  '???',0,0,0,0,0
x_memkb     dd  0
x_osrsv     dd  ARENA_BASE - HMA_BASE   ; OS Reserved: below the arena,
                                        ; and survey adds what is above it
a_total     dd  0
a_used      dd  0
a_free      dd  0
a_largest   dd  0
c_total     dd  0                   ; the conventional arena, below 1M
c_used      dd  0
c_free      dd  0
c_largest   dd  0
u_total     dd  0                   ; upper memory, when DOS=UMB
u_used      dd  0                   ; built any
u_free      dd  0
e_total     dd  0                   ; expanded memory, when EMS=
e_free      dd  0
u_largest   dd  0
ld_region   db  0
            db  0,0,0
free_only_pad db 0
dv_count    dd  0                   ; 32-bit drivers loaded

;--- the table: see LABEL_W at the top --------------------------------
msg_head1   db  'Memory Type',(LABEL_W - 11 + 2 + NUM_W - 8) dup(' '),'Total KB'
            db  (2 + NUM_W - 7) dup(' '),'Used KB'
            db  (2 + NUM_W - 7) dup(' '),'Free KB',13,10,'$'
msg_head2   db  16 dup('-'),(LABEL_W - 16 + 2) dup(' '),NUM_W dup('-')
            db  2 dup(' '),NUM_W dup('-')
            db  2 dup(' '),NUM_W dup('-'),13,10,'$'

msg_row_sys   db 'OS Reserved','$'
msg_row_conv  db 'Conventional','$'
msg_row_upper db 'Upper','$'
msg_row_arena db 'XMS pool','$'
msg_row_tot   db 'Total memory','$'

msg_xms     db  'Extended memory reported by the BIOS','$'
msg_largest db  'Largest free XMS block','$'
msg_kb      db  ' KB',13,10,'$'
msg_ems     db  'Expanded memory (EMS)','$'
msg_emsfr   db  'Free expanded memory','$'

;--- the block list: 8 hex, 2, 15 for the size, 2, 6 for the owner ---
msg_bhead1  db  'Address',6 dup(' '),'Size (bytes)',3 dup(' '),'Owner'
            db  '  Status',13,10,'$'
msg_bhead2  db  8 dup('-'),2 dup(' '),15 dup('-'),2 dup(' '),6 dup('-')
            db  2 dup(' '),6 dup('-'),13,10,'$'
msg_used    db  '  in use',13,10,'$'
msg_dhead1  db  'Segment',2 dup(' '),'Size (bytes)',2 dup(' '),' Owner'
            db  '  Area          Status',13,10,'$'
msg_dhead2  db  4 dup('-'),5 dup(' '),12 dup('-'),2 dup(' '),6 dup('-')
            db  2 dup(' '),12 dup('-'),2 dup(' '),6 dup('-'),13,10,'$'
;--- the drivers: 8 for the name, 2, 8 hex, 2, 13 and 17 for the two
;--- sizes (a 32-bit count with its commas is 13), 2, 12 for the type
msg_vhead1  db  'Driver',4 dup(' '),'Address',3 dup(' '),'Image (bytes)'
            db  2 dup(' '),'Allocated (bytes)',2 dup(' '),'Type',13,10,'$'
msg_vhead2  db  8 dup('-'),2 dup(' '),8 dup('-'),2 dup(' '),13 dup('-')
            db  2 dup(' '),17 dup('-'),2 dup(' '),12 dup('-'),13,10,'$'
msg_vnomem  db  16 dup(' '),'-','$'
msg_kdisk   db  'disk','$'
msg_kredir  db  'redirector','$'
msg_kstack  db  'TCP/IP stack','$'
msg_knic    db  'network card','$'
msg_ksound  db  'sound card','$'
msg_kother  db  'other','$'
msg_aconv   db  'conventional','$'
msg_aupper  db  'upper       ','$'
msg_dnoown  db  5 dup(' '),'-','$'
msg_isfree  db  '  free',13,10,'$'
msg_noowner db  5 dup(' '),'-','$'
msg_1sp     db  ' ','$'
msg_2sp     db  '  ','$'
msg_crlf    db  13,10,'$'

;--- /C: the headings and the lines under the table are MS-DOS 6.22's,
;--- blank for blank (measured 2026-12-23, LT65.TXT N7)
msg_c_title db  13,10,'Modules using memory below 1 MB:',13,10,13,10,'$'
msg_c_head1 db  2 dup(' '),'Name',11 dup(' '),'Total',7 dup(' '),'='
            db  3 dup(' '),'Conventional',3 dup(' '),'+',3 dup(' ')
            db  'Upper Memory',13,10,'$'
msg_c_head2 db  2 dup(' '),8 dup('-'),2 dup(' '),16 dup('-')
            db  3 dup(' '),16 dup('-'),3 dup(' '),16 dup('-'),13,10,'$'
msg_c_sum   db  13,10,'Memory Summary:',13,10,13,10
            db  2 dup(' '),'Type of Memory',7 dup(' '),'Total',3 dup(' ')
            db  '=',4 dup(' '),'Used',4 dup(' '),'+',4 dup(' '),'Free'
            db  13,10,'$'
msg_c_dash  db  2 dup(' '),16 dup('-'),2 dup(' '),10 dup('-')
            db  3 dup(' '),10 dup('-'),3 dup(' '),10 dup('-'),13,10,'$'
msg_c_under db  'Total under 1 MB','$'
msg_c_exec  db  'Largest executable program size','$'
msg_c_umb   db  'Largest free upper memory block','$'
msg_more    db  'Press any key to continue . . .',13,10,'$'
msg_many    db  'Too many parameters - $'

msg_badsw   db  'Invalid switch - $'
err_ch      db  0                       ; eputc's character
msg_usage   db  'Displays the amount of used and free memory in your system.',13,10,13,10
            db  'MEM [/CLASSIFY | /DEBUG | /FREE] [/PAGE]',13,10,13,10
            db  '  /CLASSIFY or /C  Lists the memory each program and driver below',13,10
            db  '                   1 MB uses, then the totals in bytes.',13,10
            db  '  /DEBUG or /D     Displays every memory block in both arenas, with',13,10
            db  '                   its owner and status, and the 32-bit drivers.',13,10
            db  '  /FREE or /F      Displays only the free memory blocks.',13,10
            db  '  /PAGE or /P      Waits for a key after each screenful.',13,10,'$'

;---------------------------------------------------------------------
; The BSS: buffers the loader zeroes past the image, so that they take
; no room in the file.  MEM_BSS in the header is their length.
;---------------------------------------------------------------------
img_end:
blk         EQU     img_end             ; one block, as F1h AL=8 answers
numbuf      EQU     blk + F8_LEN        ; 24: a number, built backwards
hexbuf      EQU     numbuf + 24         ; 12: eight hex digits and a '$'
dv_row      EQU     hexbuf + 12         ; a 32-bit driver, as NDF_INFO
                                        ; answers
dv_name     EQU     dv_row + ND_LEN     ; 12: its name, '$'-ended
ctry_buf    EQU     dv_name + 12        ; 34: 38h's country block
hdrbuf      EQU     ctry_buf + 34       ; 16: a block's header (rd_hdr)
namebuf     EQU     hdrbuf + 16         ; 16: the header of a PSP's block
devbuf      EQU     namebuf + 16        ; 20: a device header (drv_find)
namewrk     EQU     devbuf + 20         ; 8: a name as name_copy cleans it
rows        EQU     namewrk + 8         ; /C's table
MEM_BSS     EQU     (rows - img_end) + ROWS_MAX * ROW_LEN

_MEM    ENDS
        END
