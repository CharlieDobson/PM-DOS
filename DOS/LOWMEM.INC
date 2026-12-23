;=====================================================================
; LOWMEM.INC - the conventional-memory arena
;
; A real DOS memory arena below 1MB: 16-byte memory control blocks
; chained head to tail, first fit, coalescing on free.  The kernel has
; had an arena of its own since the beginning (ARENA.INC, above 2MB,
; 32-bit, owner-id based) and this is deliberately NOT that.  It is
; the one DOS programs can see.  MEM walks it, some installers walk
; it, and a good deal of software decides how much memory it has by
; following the chain rather than by asking, so the chain has to be
; the genuine article - 'M' blocks ending in a 'Z', owner = PSP
; segment, length in paragraphs, not counting the header.
;
; Included by DOSMAIN.ASM.
;=====================================================================

;=====================================================================
; lm_init - one free block covering the whole transient program area.
;
; AND THE TOP OF IT IS THE BIOS'S TO SAY.  This used to end the arena
; at a hardcoded 640K, which is right on a 1985 machine and wrong on
; nearly everything since: a BIOS with an EXTENDED BIOS DATA AREA
; takes the top kilobyte or two of conventional memory for itself,
; puts what is left in the word at 40:13, and expects DOS to believe
; it.  The 486 and the 86Box machine here both report 639.
;
; So the last kilobyte of the arena was memory the BIOS owned.  A
; program that got that far up would overwrite the EBDA - where the
; mouse driver's state and the PS/2 handler's stack live - and the
; damage would appear somewhere else entirely, later.  Nothing here
; had ever allocated that high, which is the only reason it had not
; been seen: it wants a program asking for 600K and getting it.
;
; MS-DOS 6.22's MEM.EXE sees it immediately, and its complaint is
; exact even if it reads as nonsense: it finds an MCB chain that ends
; ABOVE the top of conventional memory, decides a chain like that is
; not the conventional one, and reports the whole arena as UPPER
; memory with conventional entirely used.  Two regions where there is
; one - which is what v0.35 left unfinished.
;=====================================================================
lm_init:
        pushad
        movzx   eax,word ptr ds:[BDA_MEMSIZE]
        shl     eax,10                          ; KB the BIOS admits to
        cmp     eax,V86_TPA_TOP
        jbe     li_notmore
        mov     eax,V86_TPA_TOP                 ; more than 640K of it is not
li_notmore:                                     ; conventional memory
        cmp     eax,V86_TPA + 10000h
        jae     li_sane
        mov     eax,V86_TPA_TOP                 ; a BIOS that says something
li_sane:                                        ; useless is not believed
        and     eax,NOT 15
        mov     [lm_top],eax
        mov     [lm_chtop],eax

        mov     edi,V86_TPA
        mov     byte ptr [edi+RMCB_SIG],'Z'      ; the only block, so last
        mov     word ptr [edi+RMCB_OWN],0        ; and free
        sub     eax,V86_TPA + RMCB_SIZE
        shr     eax,4
        mov     [edi+RMCB_LEN],ax
        xor     eax,eax
        mov     [edi+RMCB_NAME],eax
        mov     [edi+RMCB_NAME+4],eax
        popad
        ret

lm_top      dd  V86_TPA_TOP             ; where the arena really ends

; AND WHERE THE CHAIN DOES, WHICH STOPPED BEING THE SAME THING.  Every
; walk below is bounded by this rather than by lm_top: with an upper
; arena linked on, a walk legitimately continues past the top of
; conventional memory, and a block a program allocated up there has to
; be one that 49h will accept back.  The bound is a guard against a
; corrupt chain and nothing more - a signature is what really ends a
; walk - so it is safe for it to reach the top of upper memory whether
; the chains are joined at this instant or not.  umb_chain sets it.
lm_chtop    dd  V86_TPA_TOP


;=====================================================================
; lm_alloc - EBX = paragraphs wanted.
;            CF clear: AX = segment of the DATA (the paragraph after
;            the header), and the block owns itself.
;            CF set:   BX = the largest run available, as DOS does, so
;            the caller can report or retry.
;
; WHERE it looks and WHICH fitting block wins are both [alloc_strat],
; set through 21h/58h, and until v0.38 neither was honoured here: the
; strategy was stored for the KERNEL's arena and this routine was
; first fit into conventional memory whatever anybody asked for.  That
; was the only truthful answer while there was no upper memory to look
; in, and it stopped being one the moment there was.
;
;   bit 7     upper memory ONLY - fail rather than come back low
;   bit 6     upper memory FIRST, then low
;   neither   conventional memory only
;   bits 0-1  0 first fit, 1 best fit, 2 last fit
;
; LOADHIGH and DEVICEHIGH are those bits and nothing else.  They set
; the strategy, link the chains, allocate, and put both back - so the
; whole of "load this high" is a preference expressed to this routine,
; which is why it has to be a preference this routine can act on.
;
; "Upper" is decided by umb_isupper, and when the chains are unlinked
; the walk never reaches a UMB at all, so a high-only request fails
; without needing to be told the link state.  The two mechanisms agree
; because only one of them exists.
;=====================================================================
lm_alloc:
        push    ecx
        push    edx
        push    esi
        push    edi
        push    ebp

        mov     ebp,[alloc_strat]
        xor     eax,eax
        mov     [lm_best],eax                   ; largest free seen, any scan

        test    ebp,0C0h
        jz      la_lowonly
        mov     dl,1                            ; upper first, or upper only
        call    lm_scan
        jnc     la_won
        test    ebp,80h
        jnz     la_lost                         ; upper ONLY: no second chance
la_lowonly:
        xor     dl,dl
        call    lm_scan
        jc      la_lost
la_won:
        pop     ebp
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        clc
        ret
la_lost:
        mov     ebx,[lm_best]                   ; the best we could have done
        pop     ebp
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        stc
        ret

lm_best     dd  0                       ; largest free block any scan saw

;=====================================================================
; lm_scan - EBX = paragraphs, DL = 0 conventional / 1 upper, EBP = the
;           strategy.  CF clear: AX = the data segment.  CF set:
;           nothing fitted, and lm_best has grown to the largest block
;           that did not.
;
; ONE WALK OF ONE CHAIN EITHER WAY, filtering on where a block is
; rather than following a second chain, because there IS no second
; chain - a linked upper arena is the same chain continued, which is
; the whole elegance of the way DOS joins them.
;=====================================================================
lm_scan:
        xor     edi,edi                         ; chosen block, 0 = none yet
        mov     esi,V86_TPA
ls_walk:
        cmp     byte ptr [esi+RMCB_SIG],'M'
        je      ls_live
        cmp     byte ptr [esi+RMCB_SIG],'Z'
        jne     ls_end                          ; chain is broken - stop here
ls_live:
        call    lm_blkok                        ; a length that runs past
        jc      ls_end                          ; the chain is a broken chain
        cmp     word ptr [esi+RMCB_OWN],0
        jne     ls_next
        mov     eax,esi
        call    umb_isupper
        jz      ls_islow
        cmp     dl,1                            ; an upper block: wanted?
        jne     ls_next
        jmp     short ls_cand
ls_islow:
        or      dl,dl
        jnz     ls_next
ls_cand:
        movzx   eax,word ptr [esi+RMCB_LEN]
        cmp     eax,[lm_best]
        jbe     ls_nomax
        mov     [lm_best],eax
ls_nomax:
        cmp     eax,ebx
        jb      ls_next                         ; too small to be a candidate

        or      edi,edi
        jz      ls_pick                         ; nothing to beat yet
        mov     eax,ebp
        and     eax,3
        cmp     eax,2
        je      ls_pick                         ; last fit: the higher one wins
        cmp     eax,1
        jne     ls_next                         ; first fit never arrives here
        movzx   eax,word ptr [esi+RMCB_LEN]     ; best fit: only if tighter
        movzx   ecx,word ptr [edi+RMCB_LEN]
        cmp     eax,ecx
        jae     ls_next
ls_pick:
        mov     edi,esi
        mov     eax,ebp
        and     eax,3
        jz      ls_end                          ; first fit: stop looking
ls_next:
        cmp     byte ptr [esi+RMCB_SIG],'Z'
        je      ls_end
        movzx   eax,word ptr [esi+RMCB_LEN]
        inc     eax                             ; step over the header too
        shl     eax,4
        add     esi,eax
        cmp     esi,[lm_chtop]
        jae     ls_end
        jmp     ls_walk

ls_end:
        or      edi,edi
        jz      ls_none
        mov     esi,edi

        ; Split, unless the remainder is too small to be worth a header
        movzx   eax,word ptr [esi+RMCB_LEN]
        sub     eax,ebx
        cmp     eax,1
        jbe     la_whole

        ; AND LAST FIT SPLITS THE OTHER WAY.  Picking the last block
        ; that fits is only half of what last fit means: DOS then puts
        ; the allocation at the TOP of that block and leaves the free
        ; remainder BELOW it.  Carving from the bottom, as the one
        ; split here used to do, makes last fit and first fit return
        ; the same address whenever there is only one free region -
        ; which is exactly the case that matters, and is why setting
        ; the strategy to 2 for the park moved nothing at all.
        ;
        ; It matters because of where RMDOS lands.  Parked from the
        ; bottom of the free region it sits in the MIDDLE of the DOS
        ; box: the Windows kernel is EXECed underneath it and told it
        ; owns 73K, while 460K sits above RMDOS where nothing can
        ; reach it.  Parked at the top, the free region below stays
        ; whole and the kernel gets all of it.  See NOTES.TXT, v0.53.
        mov     edx,ebp
        and     edx,3
        cmp     edx,2
        jne     ls_lowsplit

        mov     cl,[esi+RMCB_SIG]               ; the end marker belongs to
        mov     byte ptr [esi+RMCB_SIG],'M'     ; whichever block ends up last
        mov     word ptr [esi+RMCB_OWN],0       ; the low part stays free
        dec     eax                             ; and is one header shorter
        mov     [esi+RMCB_LEN],ax
        inc     eax
        shl     eax,4
        add     esi,eax                         ; ESI -> the allocated header
        mov     [esi+RMCB_SIG],cl
        mov     [esi+RMCB_LEN],bx
        jmp     short la_whole

ls_lowsplit:
        mov     edx,ebx
        inc     edx
        shl     edx,4
        add     edx,esi                         ; EDX -> the new free block
        mov     cl,[esi+RMCB_SIG]
        mov     [edx+RMCB_SIG],cl                ; the tail inherits M or Z
        mov     word ptr [edx+RMCB_OWN],0
        dec     eax                             ; less its own header
        mov     [edx+RMCB_LEN],ax
        mov     byte ptr [esi+RMCB_SIG],'M'
        mov     [esi+RMCB_LEN],bx
la_whole:
        mov     eax,esi
        shr     eax,4
        inc     eax                             ; the data, one para on
        mov     [esi+RMCB_OWN],ax                ; a block owns itself
        ; ECX, NOT EAX: AX IS THE ANSWER BY THIS POINT.  The first
        ; version of these three lines zeroed EAX, which is the segment
        ; lm_alloc is about to return - so every allocation in the
        ; machine came back as segment zero and the first write through
        ; it faulted at FFFFFFF0.  Same shape as the 3Ch that returned
        ; a timestamp for a handle: the return value is set early and
        ; the register looks free.
        xor     ecx,ecx                         ; ...and starts NAMELESS.  The
        mov     [esi+RMCB_NAME],ecx             ; eight bytes at +8 are a field
        mov     [esi+RMCB_NAME+4],ecx           ; DOS 4 and later fill in with
                                                ; the program's name and every
                                                ; memory reporter DISPLAYS, so
                                                ; leaving whatever the last
                                                ; occupant left there publishes
                                                ; a dead program's name as a
                                                ; live one.  lm_setname puts
                                                ; the real one in.
        clc
        ret

ls_none:
        stc
        ret

;=====================================================================
; lm_allocbig - EBX = the SMALLEST block that would do.  Allocates the
;               LARGEST block available, in the region order the
;               strategy asks for, provided it is at least that big.
;               CF clear: AX = the data segment.  CF set: EBX = the
;               largest there was anywhere.
;
; "GIVE IT EVERYTHING" IS A REGIONAL QUESTION AND ASKING IT GLOBALLY
; IS WHAT WOULD HAVE MADE LOADHIGH A NO-OP.  A .COM is handed every
; free paragraph there is, and the way that has always been written -
; here and in MS-DOS both - is to ask for FFFFh paragraphs, be refused,
; and allocate whatever size the refusal reported.  With one region
; that is exact.  With two it is not: the refusal reports the largest
; block ANYWHERE, which is the conventional one, and the second ask
; then finds it low and puts the program there.  Every LOADHIGH would
; have succeeded, said nothing, and loaded low.
;
; So the largest is asked for one region at a time, in the order the
; strategy names, and the first region with a block big enough wins
; the whole of that block.  A program too big for upper memory falls
; into conventional memory exactly as before, and does it without a
; message, which is what LOADHIGH has always done.
;
; The minimum is why this can be trusted with a small UMB.  Handing a
; 40K program the 8K block that happened to be free up there would
; have loaded it over the top of whatever came next - and nothing in
; the .COM path checks, because with one region there was never a
; block too small to be the largest.
;=====================================================================
lm_allocbig:
        push    ecx
        push    edx
        push    esi
        push    edi
        push    ebp

        mov     ebp,[alloc_strat]
        mov     ecx,ebx                         ; the least that would do
        xor     eax,eax
        mov     [lm_best],eax

        test    ebp,0C0h
        jz      lab_low
        mov     dl,1
        call    lm_regmax
        cmp     eax,ecx
        jb      lab_hinone
        mov     ebx,eax
        mov     dl,1
        call    lm_scan
        jnc     lab_won
lab_hinone:
        test    ebp,80h
        jnz     lab_lost                        ; upper only: no second chance
lab_low:
        xor     dl,dl
        call    lm_regmax
        cmp     eax,ecx
        jb      lab_lost
        mov     ebx,eax
        xor     dl,dl
        call    lm_scan
        jc      lab_lost
lab_won:
        pop     ebp
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        clc
        ret
lab_lost:
        mov     ebx,[lm_best]
        pop     ebp
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        stc
        ret

;---------------------------------------------------------------------
; lm_regmax - DL = region, EBP = strategy.  EAX = the largest free
;             block in that region, in paragraphs.
;
; A scan for a block nothing can satisfy, run for the side effect: no
; block is FFFFh paragraphs, so lm_scan walks the whole region and
; leaves the largest it saw in lm_best.  lm_best is left holding it
; afterwards on purpose - a caller that goes on to fail reports it.
;---------------------------------------------------------------------
lm_regmax:
        push    ebx
        xor     eax,eax
        mov     [lm_best],eax
        mov     ebx,0FFFFh
        call    lm_scan
        mov     eax,[lm_best]
        pop     ebx
        ret

;=====================================================================
; lm_shrinktop - take the last paragraph of conventional memory away
;                from the arena, so that an upper-memory chain has
;                somewhere to put its first block header.  CF if it
;                cannot be had.
;
; IT HAS TO COME OFF THE END OF A BLOCK and not merely off [lm_top].
; Moving the number alone would leave the last block still claiming a
; paragraph that is about to hold another block header, and the two
; would be the same sixteen bytes with whichever was written second
; winning.  That shows up as an arena walk running off into the video
; BIOS, long afterwards, with nothing left to connect it to this.
;=====================================================================
lm_shrinktop:
        pushad
        mov     esi,V86_TPA
lst_walk:
        cmp     byte ptr [esi+RMCB_SIG],'Z'
        je      lst_last
        cmp     byte ptr [esi+RMCB_SIG],'M'
        jne     lst_bad
        movzx   eax,word ptr [esi+RMCB_LEN]
        inc     eax
        shl     eax,4
        add     esi,eax
        cmp     esi,[lm_top]
        jb      lst_walk
lst_bad:
        popad
        stc
        ret
lst_last:
        cmp     word ptr [esi+RMCB_OWN],0       ; the top of memory is in use,
        jne     lst_bad                         ; so there is nowhere to put it
        movzx   eax,word ptr [esi+RMCB_LEN]
        or      eax,eax
        jz      lst_bad
        dec     eax
        mov     [esi+RMCB_LEN],ax
        sub     dword ptr [lm_top],10h
        mov     eax,[lm_top]                    ; and the chain follows it down
        mov     [lm_chtop],eax                  ; until umb_chain raises it
        popad
        clc
        ret

;=====================================================================
; lm_sysalloc - EBX = paragraphs, for memory belonging to the MACHINE
;               rather than to any program.  AX = the payload segment.
;
; Owner 8 is how DOS says "this is the system's", and PM-DOS has said
; it since the XMS callback paragraph - but owner 8 is not only a
; label.  It is a PROMISE ABOUT THE CONTENTS, and PM-DOS was breaking
; it in a way that cost MS-DOS 6.22's MEM.EXE the whole machine.
;
; A DOS-owned block is not opaque.  MEM, MSD and every other memory
; reporter walk INSIDE it, because that is where MS-DOS keeps the
; things CONFIG.SYS asked for - the device drivers, the buffers, the
; FILES and FCBS and STACKS tables - each behind a sixteen-byte header
; laid out exactly like an MCB, with a letter in place of the 'M'.
; The walk is the obvious one: read the letter, add the length at
; offset 3, step on, stop at the end of the parent block.
;
; PM-DOS's system blocks had no such headers.  Their first bytes were
; simply the structure they hold - and the list of lists begins with
; the first-MCB word and then FFFF:FFFF, the "there is no drive
; parameter block" sentinel.  So MEM read a length of FFFFh, added one
; to step over the header, and got ZERO.  It never moved again: a
; guest going round a loop makes no DOS call, causes no fault, and
; says nothing, so from outside it is a machine that has stopped.
;
; The fix is not to hide the block but to describe it.  One paragraph
; in front of every system allocation, holding a header of the shape
; the walk expects and a length that tiles the block exactly, so the
; walk lands on the end and stops. The letter is deliberately one DOS
; does not define: PM-DOS's blocks are not buffers or FCBS or stacks,
; and a walker that knows the letters skips what it does not know.
; Claiming 'D' to be counted would be inventing a device driver, which
; is the same lie the list of lists refuses to tell with its pointers.
;=====================================================================
SUBBLK_TAG      EQU     'P'

lm_sysalloc:
        push    ecx
        push    edx
        inc     ebx                             ; ...and its header
        call    lm_alloc
        jc      lsa_out                          ; EBX = the best we could do,
                                                ; as lm_alloc leaves it
        movzx   edx,ax                          ; the MCB is the system's
        dec     edx
        shl     edx,4
        mov     word ptr [edx+RMCB_OWN],8

        movzx   edx,ax                          ; and the first paragraph
        shl     edx,4                           ; describes the rest
        dec     ebx
        mov     byte ptr [edx+RMCB_SIG],SUBBLK_TAG
        mov     word ptr [edx+RMCB_OWN],8
        mov     [edx+RMCB_LEN],bx
        xor     ecx,ecx
        mov     [edx+5],cx
        mov     byte ptr [edx+7],cl
        mov     [edx+RMCB_NAME],ecx
        mov     [edx+RMCB_NAME+4],ecx

        inc     ax                              ; the payload is one on
        clc
lsa_out:
        pop     edx
        pop     ecx
        ret

;=====================================================================
; lm_setname - AX = a block's data segment, ESI -> a path.  Writes the
;              base name of the path into the block's eight-byte name
;              field, upper-cased, extension dropped, and a name of
;              fewer than eight letters ended with zeros - which is
;              what DOS 4 and later put there and what MEM, MSD and
;              every other memory reporter print in the "Name" column
;              of their listings.
;
; PM-DOS never wrote it, so those listings named whichever program had
; last owned that memory.  The name is not load-bearing to the arena;
; it is load-bearing to everything that DESCRIBES the arena, which is
; the same argument as the sub-block headers and UMB_HEAD before it.
; ZEROS AFTER THE NAME, NOT BLANKS, as MS-DOS 6.22 ends it ("H57" and a
; zero, measured, H57.TXT D1): a program that looks for a block by its
; eight bytes ("COMMAND" and a zero) finds it.  It was blank-padded.
;=====================================================================
lm_setname:
        pushad
        movzx   edi,ax
        dec     edi
        shl     edi,4
        add     edi,RMCB_NAME

        mov     edx,esi                         ; find the last separator
ls_scan:
        mov     al,[esi]
        or      al,al
        jz      ls_base
        inc     esi
        cmp     al,'\'
        je      ls_mark
        cmp     al,'/'
        je      ls_mark
        cmp     al,':'
        jne     ls_scan
ls_mark:
        mov     edx,esi                         ; the name starts after it
        jmp     short ls_scan
ls_base:
        mov     esi,edx
        mov     ecx,8
ls_copy:
        mov     al,[esi]
        or      al,al
        jz      ls_pad
        cmp     al,'.'                          ; the extension is not part
        je      ls_pad                          ; of the name DOS stores
        inc     esi
        call    fsr_fold
        mov     [edi],al
        inc     edi
        dec     ecx
        jnz     ls_copy
        jmp     short ls_done
ls_pad:
        xor     al,al
        rep     stosb
ls_done:
        popad
        ret

;=====================================================================
; lm_setown - AX = the data segment of a block, DX = the PSP it now
;             belongs to.  CF on a bad address, as lm_free.
;
; WHOSE A BLOCK IS, IS NOT WHERE IT IS, and lm_alloc cannot know the
; difference.  It leaves every block owning ITSELF, which is exactly
; right for the one case it was written for - a program's own block,
; where the PSP sits in the first paragraph, so "owner = block + 1" IS
; the PSP - and that made a consequence look like the rule.  For
; memory a program merely ASKS for it is wrong, and wrong in the
; direction that does not announce itself: lm_freeown matches on the
; owner word, a self-owned block never matches the PSP that is
; terminating, and the block stands there for the rest of the session
; with nobody left who could free it.
;
; The environment block has been corrected this way since the loader
; was written - vdm_psp hands it to the PSP the moment there is one -
; and that correction being INLINE and unnamed is why the identical
; one was never made for 21h/48h.  It is a routine now, so there is
; one place that says what owning means.
;=====================================================================
lm_setown:
        push    eax
        movzx   eax,ax
        dec     eax
        shl     eax,4
        cmp     eax,V86_TPA
        jb      ls_bad
        cmp     eax,[lm_chtop]
        jae     ls_bad
        cmp     byte ptr [eax+RMCB_SIG],'M'
        je      ls_own
        cmp     byte ptr [eax+RMCB_SIG],'Z'
        jne     ls_bad
ls_own:
        mov     word ptr [eax+RMCB_OWN],dx
        pop     eax
        clc
        ret
ls_bad:
        pop     eax
        stc
        ret

;=====================================================================
; lm_free - AX = the data segment of a block.  CF on a bad address,
;           which is how DOS answers 49h for a pointer it never gave
;           out and how a program with a wild pointer finds out.
;=====================================================================
lm_free:
        push    eax
        movzx   eax,ax
        dec     eax
        shl     eax,4
        cmp     eax,V86_TPA
        jb      lf_bad
        cmp     eax,[lm_chtop]
        jae     lf_bad
        cmp     byte ptr [eax+RMCB_SIG],'M'
        je      lf_ok
        cmp     byte ptr [eax+RMCB_SIG],'Z'
        jne     lf_bad
lf_ok:
        push    esi
        mov     esi,eax
        call    lm_blkok                        ; a block whose length is
        pop     esi                             ; wrong is not one of ours
        jc      lf_bad
        mov     word ptr [eax+RMCB_OWN],0
        call    lm_coalesce
        pop     eax
        clc
        ret
lf_bad:
        pop     eax
        stc
        ret

;=====================================================================
; lm_freeown - AX = a PSP segment; release everything it still holds.
;              A program that exits without freeing its own memory is
;              the normal case, not the exception.
;=====================================================================
lm_freeown:
        pushad
        mov     dx,ax
        mov     esi,V86_TPA
lo_scan:
        call    lm_blkok
        jc      lo_done
        cmp     word ptr [esi+RMCB_OWN],dx
        jne     lo_next
        mov     word ptr [esi+RMCB_OWN],0
lo_next:
        cmp     byte ptr [esi+RMCB_SIG],'Z'
        je      lo_done
        movzx   eax,word ptr [esi+RMCB_LEN]
        inc     eax
        shl     eax,4
        add     esi,eax
        cmp     esi,[lm_chtop]
        jb      lo_scan
lo_done:
        call    lm_coalesce
        popad
        ret

;=====================================================================
; lm_resize - AX = data segment, EBX = paragraphs wanted.
;             CF set and BX = what it could have had, exactly as 4Ah
;             does, because "shrink me to my real size" is the first
;             thing a .COM does and "grow me" has to be able to fail.
;             EAX is then 4Ah's code: 8, or 7 for a segment that is
;             not a block's (BX = 0).
;
; A SEGMENT WITH NO HEADER BEFORE IT WAS RESIZED ANYWAY until
; 2026-12-20: nothing looked for the 'M' or 'Z', so a 4Ah of a segment
; inside a block took whatever word sat at its length's place, wrote it
; over, and wrote a new header into the middle of somebody's data.
; MS-DOS 6.22 answers such a 4Ah 7 (measured, LOC6.TXT A6), as lm_free
; refuses the same segment for 49h.
;=====================================================================
lm_resize:
        push    ecx
        push    edx
        push    esi
        push    edi
        movzx   esi,ax
        dec     esi
        shl     esi,4
        cmp     esi,V86_TPA
        jb      lr_bad
        cmp     esi,[lm_chtop]
        jae     lr_bad
        cmp     byte ptr [esi+RMCB_SIG],'M'
        je      lr_sig
        cmp     byte ptr [esi+RMCB_SIG],'Z'
        jne     lr_bad
lr_sig:
        call    lm_blkok                        ; its length has to end inside
        jc      lr_bad                          ; the chain before it is used

        movzx   ecx,word ptr [esi+RMCB_LEN]      ; what we have now
        cmp     ebx,ecx
        jbe     lr_shrink

        ; Growing: only into a free block immediately behind us
        cmp     byte ptr [esi+RMCB_SIG],'Z'
        je      lr_toobig
        mov     eax,ecx
        inc     eax
        shl     eax,4
        lea     edi,[esi+eax]
        cmp     edi,[lm_chtop]                  ; ...and only one that is
        jae     lr_toobig                       ; there, whole
        push    esi
        mov     esi,edi
        call    lm_blkok
        pop     esi
        jc      lr_toobig
        cmp     word ptr [edi+RMCB_OWN],0
        jne     lr_toobig
        movzx   edx,word ptr [edi+RMCB_LEN]
        add     edx,ecx
        inc     edx                             ; the header we would absorb
        cmp     ebx,edx
        ja      lr_toobig
        mov     dl,[edi+RMCB_SIG]                ; swallow it whole...
        mov     [esi+RMCB_SIG],dl
        movzx   eax,word ptr [edi+RMCB_LEN]
        add     eax,ecx
        inc     eax
        mov     [esi+RMCB_LEN],ax
        mov     ecx,eax                         ; ...then fall into the split

lr_shrink:
        mov     [esi+RMCB_LEN],bx
        mov     eax,ecx
        sub     eax,ebx
        ; ONE LEFT-OVER PARAGRAPH IS A HEADER, NOT A GAP.  This used to
        ; refuse to split when the remainder was a single paragraph -
        ; but the length above has ALREADY been shortened by then, so
        ; the paragraph was not kept, it was ORPHANED: the block said it
        ; ended one paragraph before the next header really began, and a
        ; walker stepping "this block plus its header" landed on the
        ; last sixteen bytes of somebody's data and read them as a
        ; signature and a length.  From there it goes wherever those
        ; bytes point, for ever, without making a single DOS call - and
        ; that is exactly what MS-DOS 6.22's MEM.EXE did on the 486.
        ;
        ; A zero-length block is a legal MCB and real DOS makes them all
        ; the time: the header IS the paragraph, and it describes no
        ; data at all.  The only case with nothing to write is an exact
        ; fit, and that one really does leave the chain alone.
        or      eax,eax
        jz      lr_ok
        mov     edx,ebx
        inc     edx
        shl     edx,4
        add     edx,esi
        mov     cl,[esi+RMCB_SIG]
        mov     [edx+RMCB_SIG],cl
        mov     word ptr [edx+RMCB_OWN],0
        dec     eax
        mov     [edx+RMCB_LEN],ax
        mov     byte ptr [esi+RMCB_SIG],'M'
        call    lm_coalesce
lr_ok:
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        clc
        ret

lr_toobig:
        movzx   ebx,word ptr [esi+RMCB_LEN]      ; the most it can be
        cmp     byte ptr [esi+RMCB_SIG],'Z'
        je      lr_bad2
        mov     eax,ebx
        inc     eax
        shl     eax,4
        lea     edi,[esi+eax]
        cmp     edi,[lm_chtop]
        jae     lr_bad2
        push    esi
        mov     esi,edi
        call    lm_blkok
        pop     esi
        jc      lr_bad2
        cmp     word ptr [edi+RMCB_OWN],0
        jne     lr_bad2
        movzx   eax,word ptr [edi+RMCB_LEN]
        add     ebx,eax
        inc     ebx
lr_bad2:
        mov     eax,ERR_NOMEM
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        stc
        ret
lr_bad:
        xor     ebx,ebx
        mov     eax,ERR_BADMCB
        pop     edi
        pop     esi
        pop     edx
        pop     ecx
        stc
        ret

;=====================================================================
; lm_coalesce - merge every run of adjacent free blocks.  Called after
;               a free, because two free blocks side by side are one
;               free block that nobody can allocate.
;=====================================================================
lm_coalesce:
        pushad
        mov     esi,V86_TPA
lc_scan:
        call    lm_blkok                        ; a length past the top of
        jc      lc_done                         ; the chain ends the walk
        cmp     byte ptr [esi+RMCB_SIG],'Z'
        je      lc_done
        cmp     word ptr [esi+RMCB_OWN],0
        jne     lc_next
        movzx   eax,word ptr [esi+RMCB_LEN]
        inc     eax
        shl     eax,4
        lea     edi,[esi+eax]
        cmp     edi,[lm_chtop]
        jae     lc_done
        push    esi                             ; and so does a neighbour
        mov     esi,edi                         ; whose own length does
        call    lm_blkok
        pop     esi
        jc      lc_done
        cmp     word ptr [edi+RMCB_OWN],0
        jne     lc_next
        movzx   eax,word ptr [esi+RMCB_LEN]
        movzx   edx,word ptr [edi+RMCB_LEN]
        add     eax,edx
        inc     eax                             ; plus the header we absorbed
        mov     [esi+RMCB_LEN],ax
        mov     dl,[edi+RMCB_SIG]
        mov     [esi+RMCB_SIG],dl                ; inherit Z from the last one
        jmp     lc_scan                         ; and try this block again
lc_next:
        movzx   eax,word ptr [esi+RMCB_LEN]
        inc     eax
        shl     eax,4
        add     esi,eax
        cmp     esi,[lm_chtop]
        jb      lc_scan
lc_done:
        popad
        ret

;=====================================================================
; lm_blkok - ESI -> a header.  CF unless the block it describes ends at
;            or below the top of the chain.  Everything preserved.
;
; THE CHAIN IS IN THE GUEST'S MEMORY and a program can write anything
; over a length word.  Every walk above steps by that word and every
; split writes a header where it says the block ends, and a length that
; reaches past the chain reaches past the megabyte - into PMDOS.SYS and
; the page tables, which a V86 program cannot name any other way.  So
; a header is measured before it is believed, once, here: a block that
; runs past the top is the broken chain it is, and a walk stops at it
; rather than stepping off the end.
;=====================================================================
lm_blkok:
        push    eax
        movzx   eax,word ptr [esi+RMCB_LEN]
        inc     eax
        shl     eax,4
        add     eax,esi
        cmp     eax,[lm_chtop]
        ja      lbo_bad
        pop     eax
        clc
        ret
lbo_bad:
        pop     eax
        stc
        ret

;=====================================================================
; lm_blkat - EBX = a flat address.  CF clear: ESI -> the header of the
;            block it falls in, header or data.  CF set: no block -
;            below the arena or past it, between the two chains, or
;            where a chain is broken.  Everything else preserved.
;
; THE WALK GOES ON INTO UPPER MEMORY WHEN THE CHAINS ARE NOT LINKED.  A
; program may have unlinked them (58h/03h) and still hold a block up
; there; the conventional chain's 'Z' then ends where the first upper
; header is, umb_head.  A pointer into neither chain is not the arena's.
;=====================================================================
lm_blkat:
        push    eax
        cmp     ebx,V86_TPA
        jb      lba_none
        cmp     ebx,[lm_chtop]
        jae     lba_none
        mov     esi,V86_TPA
lba_walk:
        cmp     esi,[lm_chtop]
        jae     lba_none
        cmp     byte ptr [esi+RMCB_SIG],'M'
        je      lba_blk
        cmp     byte ptr [esi+RMCB_SIG],'Z'
        jne     lba_none                        ; a broken chain says nothing
lba_blk:
        call    lm_blkok
        jc      lba_none
        cmp     ebx,esi
        jb      lba_none                        ; between chains: nobody's
        movzx   eax,word ptr [esi+RMCB_LEN]
        inc     eax
        shl     eax,4
        add     eax,esi                         ; where this block ends
        cmp     ebx,eax
        jb      lba_here                        ; header or data: this one
        cmp     byte ptr [esi+RMCB_SIG],'Z'
        je      lba_end
        mov     esi,eax
        jmp     lba_walk
lba_end:
        cmp     dword ptr [umb_have],0          ; the end of a chain - the
        je      lba_none                        ; conventional one, unlinked,
        mov     eax,[umb_head]                  ; goes on at umb_head
        shl     eax,4
        cmp     eax,esi
        jbe     lba_none                        ; already up there: the end
        mov     esi,eax
        jmp     lba_walk
lba_here:
        pop     eax
        clc
        ret
lba_none:
        pop     eax
        stc
        ret
