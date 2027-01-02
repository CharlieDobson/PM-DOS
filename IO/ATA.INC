;=====================================================================
; ATA.INC - IDE/ATA hard-disk driver, polled PIO
;
; Talks to the drive controller directly from protected mode instead
; of going out through the INT 13h thunk.  That buys three things:
;
;   - no mode switch per request.  The BIOS path costs a switch to
;     real mode, a PIC reprogram to 08h/70h, the call, a reprogram
;     back to 50h/58h and a switch home, for every transfer.
;   - no bounce buffer.  PIO reads land straight in the caller's flat
;     32-bit buffer, so XFER_BUF and its 16-sector chunking go away.
;   - no CHS horizon.  LBA28 addresses 128G, LBA48 effectively all of
;     it, and neither needs a geometry translation to be right.
;
; Detection is by IDENTIFY DEVICE; anything that does not answer is
; left to the BIOS path in BLOCK.INC, which is what keeps DOSBox 0.74
; (no IDE controller at all) working.
;
; Interrupts are suppressed at the drive (nIEN) and transfers are
; polled, so no IRQ 14/15 handlers are needed.
;
; SINCE v0.43 THERE ARE THREE WAYS TO MOVE THE DATA, and the driver
; picks one per transfer:
;
;   - 16-bit PIO, REP INSW.  What it has always done, what every
;     machine can do, and the only path an ISA controller gets.
;   - 32-bit PIO, REP INSD.  Half the bus cycles for the same bytes.
;     The data register is sixteen bits wide at the drive; what makes
;     a doubleword access legal is the HOST ADAPTER latching two
;     words, which is a VLB and PCI thing and is not an ISA thing.
;   - bus-master DMA, which does not use the processor at all.  The
;     engine is on the controller and only configuration space knows
;     where its registers are, so this one needs PCI.INC.
;
; 32-BIT PIO IS A QUESTION ABOUT THE HOST, AND ONLY A MEASUREMENT
; ANSWERS IT.  Up to v0.72 a disk was tried only if IDENTIFY word 48
; said "can do doubleword I/O" (ATA-1 and ATA-2; ATA-3 made the word
; obsolete) or a PCI IDE controller owned its channel.  That left out
; a later drive on a VESA local bus controller, whose host latches
; the two words as well as any PCI one, and which neither reason
; covered.  Now every disk is tried and ata_prove32 decides; an ISA
; card fails the proof and stays at sixteen bits, as it always did.
; See ata_pick32 for the one controller that is not tried.
;
; NEITHER IS TURNED ON BY GUESSWORK ON A WRITE PATH.  See ata_pickdma
; for when an unselected transfer mode is left unselected, and
; ata_dmarun for what happens when a bus master gets it wrong: the
; device is demoted to PIO for the rest of the session and the
; transfer is done again.  A machine whose chipset lies gets a slow
; disk rather than a wrong one.
;
; ULTRA DMA PAST MODE 2 - 66, 100 and 133 - NEEDS TWO THINGS MODE 2
; DID NOT: a host that can be timed for it, which is IDEHOST.INC, and
; an 80-conductor cable, which is ata_cables.  Without the cable the
; mode is 2, whatever was asked for.  See ata_limit.
;
; Included by IOPM.ASM, after PCI.INC and IDEHOST.INC.
;=====================================================================

ATA_LEGACY      EQU     4               ; the two on the board, and the two
                                        ; a sound card or an add-in card
                                        ; answers at: the fixed addresses
ATA_MAXHOST     EQU     2               ; PCI IDE controllers driven
ATA_MAXCHAN     EQU     ATA_LEGACY + ATA_MAXHOST * 2    ; and a channel
                                        ; for each of theirs that is in
                                        ; native mode, where its address
                                        ; is whatever its BARs say
ATA_MAXDEV      EQU     ATA_MAXCHAN * 2 ; master + slave on each

; A PCI IDE controller, ata_hosts.  The timing fields are IDEHOST.INC's
; and are what it found this controller to be.
AH_DEV          EQU     0               ; dd - where in configuration space
AH_ID           EQU     4               ; dd - device:vendor
AH_BM           EQU     8               ; dw - BAR4, the engine; 0 = none
AH_PROGIF       EQU     10              ; db - which channels are native
AH_KIND         EQU     11              ; db - IH_*
AH_TOP          EQU     12              ; db - its fastest Ultra DMA mode
AH_ROW          EQU     13              ; db - VIA: the row of ih_vcycle
AH_MW           EQU     14              ; db - its multiword timing is written
AH_LEN          EQU     16

; Command block registers, as offsets from the channel's base port
ATA_DATA        EQU     0
ATA_ERROR       EQU     1               ; read
ATA_FEATURES    EQU     1               ; write
ATA_SECCNT      EQU     2
ATA_LBA0        EQU     3               ; LBA 7:0    (or sector number)
ATA_LBA1        EQU     4               ; LBA 15:8   (or cylinder low)
ATA_LBA2        EQU     5               ; LBA 23:16  (or cylinder high)
ATA_DEVSEL      EQU     6
ATA_STATUS      EQU     7               ; read
ATA_COMMAND     EQU     7               ; write

; Status register bits
ATA_ST_ERR      EQU     01h
ATA_ST_DRQ      EQU     08h
ATA_ST_DF       EQU     20h
ATA_ST_DRDY     EQU     40h
ATA_ST_BSY      EQU     80h

; Error register bits
ATA_ER_ICRC     EQU     80h             ; an Ultra DMA burst failed its CRC
ATA_ER_ABRT     EQU     04h             ; the command was refused

; Device control register (the separate control port)
ATA_DC_NIEN     EQU     02h             ; stop the drive asserting IRQ
ATA_DC_SRST     EQU     04h

; Commands
ATA_CMD_READ28  EQU     20h
ATA_CMD_WRITE28 EQU     30h
ATA_CMD_READ48  EQU     24h
ATA_CMD_WRITE48 EQU     34h
ATA_CMD_FLUSH   EQU     0E7h
ATA_CMD_FLUSH48 EQU     0EAh
ATA_CMD_SETGEO  EQU     091h            ; INITIALIZE DEVICE PARAMETERS
ATA_CMD_SETFEAT EQU     0EFh            ; SET FEATURES
ATA_CMD_IDENT   EQU     0ECh
ATA_CMD_RDDMA   EQU     0C8h            ; READ DMA
ATA_CMD_WRDMA   EQU     0CAh            ; WRITE DMA
ATA_CMD_RDDMA48 EQU     025h            ; READ DMA EXT
ATA_CMD_WRDMA48 EQU     035h            ; WRITE DMA EXT

ATA_FEAT_XFER   EQU     03h             ; SET FEATURES: set transfer mode

; Words of interest in the 256-word IDENTIFY block
ATA_ID_CYLS     EQU     1 * 2           ; word - logical cylinders
ATA_ID_HEADS    EQU     3 * 2           ; word - logical heads
ATA_ID_SPT      EQU     6 * 2           ; word - logical sectors per track
ATA_ID_DWIO     EQU     48 * 2          ; bit 0 = doubleword I/O (ATA-1/2)
ATA_ID_CAPS     EQU     49 * 2          ; bit 9 = LBA supported
                                        ; bit 8 = DMA supported
ATA_ID_VALID    EQU     53 * 2          ; bit 1 = word 63 means something,
                                        ; bit 2 = word 88 does
ATA_ID_OLDPIO   EQU     51 * 2          ; high byte: the PIO mode, 0 to 2,
                                        ; from before word 64
ATA_ID_LBA28    EQU     60 * 2          ; dword - LBA28 sector count
ATA_ID_MWDMA    EQU     63 * 2          ; low byte supported, high selected
ATA_ID_PIO      EQU     64 * 2          ; bit 0 = PIO 3, bit 1 = PIO 4, if
                                        ; word 53 bit 1 says so
ATA_ID_CMDSET   EQU     83 * 2          ; bit 10 = LBA48 supported
ATA_ID_UDMA     EQU     88 * 2          ; low byte supported, high selected
ATA_ID_CABLE    EQU     93 * 2          ; bits 15-14 = 01: the word is used,
                                        ; and then bit 13 = the drive saw
                                        ; 80 conductors
ATA_ID_MODEL    EQU     27 * 2          ; 40 bytes - the model, in words
                                        ; whose two bytes are swapped
ATA_ID_LBA48    EQU     100 * 2         ; qword - LBA48 sector count
ATA_ID_SECSIZE  EQU     106 * 2         ; bits 15-14 = 01: the word is used;
                                        ; bit 12 = a logical sector is
                                        ; longer than 256 words
ATA_ID_CONFIG   EQU     0 * 2           ; 848Ah or 844Ah: a CompactFlash card
ATA_ID_MAJOR    EQU     80 * 2          ; a bit for each ATA version it meets
ATA_ID_ROTATE   EQU     217 * 2         ; 1 = no rotation, 0401h-FFFEh = RPM

; Per-device table entry
ATD_BASE        EQU     0               ; word - command block base port
ATD_CTRL        EQU     2               ; word - control port
ATD_SEL         EQU     4               ; byte - 00h master, 10h slave
ATD_FLAGS       EQU     5               ; byte - see below
ATD_HEADS       EQU     6               ; word - CHS heads
ATD_SPT         EQU     8               ; word - CHS sectors per track
ATD_BM          EQU     10              ; word - bus-master base for this
                                        ; device's channel, 0 if it has none
ATD_TOTAL       EQU     12              ; dword - total sectors
ATD_DMA         EQU     16              ; byte - the transfer mode in force,
                                        ; as SET FEATURES spells it
ATD_UOFF        EQU     17              ; byte - the Ultra DMA modes the
                                        ; drive offers, a bit each
ATD_MOFF        EQU     18              ; byte - and the multiword ones
ATD_CUR         EQU     19              ; byte - the mode it has selected
ATD_ID          EQU     20              ; byte - ATI_*
ATD_BIOS        EQU     21              ; byte - the mode the BIOS left it
                                        ; in, which is ATD_CUR as it was
                                        ; the first time anything looked
ATD_PIO         EQU     22              ; byte - the fastest PIO mode the
                                        ; drive offers, 0 to 4, which a
                                        ; multiword mode's timing must not
                                        ; outrun (IDEHOST.INC)
ATD_MEDIUM      EQU     23              ; byte - DSKF_SOLID, DSKF_SPINS or 0
                                        ; (ata_medium)
ATD_MODEL       EQU     24             ; ATA_MODEL_LEN bytes - the model
                                        ; string out of IDENTIFY words
                                        ; 27-46, byte-swapped into reading
                                        ; order, space padded.  Kept so a
                                        ; report can NAME a drive; see
                                        ; ata_model
ATD_HOST        EQU     ATD_MODEL + ATA_MODEL_LEN
                                        ; dword - its controller's entry in
                                        ; ata_hosts, 0 if it is on none
                                        ; PM-DOS drives (ISA, or 1E8h/168h)
ATD_HDRV        EQU     ATD_HOST + 4    ; byte - which of that controller's
                                        ; four drives: 0 and 1 its primary
                                        ; channel, 2 and 3 the secondary
ATD_NUM         EQU     ATD_HOST + 5    ; byte - the BIOS number it answers
                                        ; for, 80h to 87h; 0 for none.  See
                                        ; ata_number
ATD_S0OK        EQU     ATD_HOST + 6    ; byte - ATD_S0 holds its sector 0
ATD_S0          EQU     ATD_HOST + 8    ; dword - a hash of its sector 0
ATD_LEN         EQU     ATD_HOST + 12

; ATDF_*, ATI_* and ATC_* live in PMDOS.INC, because F1h AL=0Ah
; publishes them: a program asking how its disk is being talked to is
; told in these bits, so they are an interface rather than a private
; note.
ATDF_NODMA      EQU     0F7h            ; ATDF_DMA taken away again
ATDF_NO32       EQU     0EFh            ; and ATDF_PIO32

;---------------------------------------------------------------------
; Bus-master IDE registers, as offsets from the channel's engine.  The
; primary channel's are at BAR4 and the secondary's at BAR4 + 8, which
; is the one piece of the layout that is fixed rather than discovered.
;---------------------------------------------------------------------
BM_CMD          EQU     0
BM_STATUS       EQU     2
BM_PRDT         EQU     4               ; dword - physical address of the
                                        ; descriptor table

BM_CM_START     EQU     01h             ; run
BM_CM_READ      EQU     08h             ; direction: 1 = write to memory,
                                        ; which is a disk READ
BM_ST_ACTIVE    EQU     01h             ; still going
BM_ST_ERR       EQU     02h             ; write 1 to clear
BM_ST_IRQ       EQU     04h             ; write 1 to clear

; A descriptor table entry: a physical address and a byte count, with
; 0 meaning 65536 and bit 31 of the second dword ending the table.
PRD_ADDR        EQU     0
PRD_COUNT       EQU     4
PRD_LEN         EQU     8
PRD_EOT         EQU     8000h           ; in the high word of PRD_COUNT

ATA_PRDMAX      EQU     8               ; entries in the table
ATA_DMAMAX      EQU     256             ; sectors in one DMA command: 128K,
                                        ; which is also the LBA28 ceiling

; Spin limit for the status waits.  Deliberately generous: it only has
; to be an upper bound, and a wedged controller must not hang the
; kernel.
ATA_SPIN        EQU     01000000h

;---------------------------------------------------------------------
; PIO_MOVE - one block through the data port, with interrupts off.
;            insn = insw, insd, outsw or outsd, with ECX, EDX and ESI
;            or EDI set as REP wants them.  The flags come back as
;            they were.
;
; A CMD640 WITH ITS READ-AHEAD ON MUST NOT BE INTERRUPTED WHILE A BLOCK
; IS MOVED.  Linux takes "unmask" away from such a drive (cmd640.c, the
; prefetch setting), and the PC-Tech RZ1000's read-ahead has the same
; weakness (CMD\LRGDISK\LRGDISK.ASM, rm_chipbugs).  LRGDISK switches
; the read-ahead off, but it finds the chips through PCI, and the VESA
; local bus CMD640 is not there to be found; this holds whatever the
; chip.  A DOS call is served with interrupts off from the gate to the
; IRET (IO_WINDOW, VTIMER.INC), so most blocks were moved this way
; already; the boot and shell_restart run with interrupts on, and a
; tick there could land in the middle of a sector.  A block is a
; sector, or one DRQ's worth from an ATAPI device; what the clock or
; the keyboard raises meanwhile waits in the interrupt controller, and
; the waits between blocks still let it in.
;---------------------------------------------------------------------
PIO_MOVE MACRO insn
        pushfd
        cli
        rep     insn
        popfd
        ENDM

;=====================================================================
; ata_init - probe both channels and fill in the device table.
;            [ata_count] ends up holding the number of usable disks.
;=====================================================================
ata_init:
        pushad
        mov     dword ptr [ata_count],0
        mov     dword ptr [atapi_count],0       ; the probe is idempotent and
                                                ; has to STAY so: ata_config
                                                ; re-runs it whenever a policy
                                                ; changes, and a count that
                                                ; only ever went up would give
                                                ; the machine a second CD-ROM
                                                ; every time IDEDMA= was
                                                ; written in CONFIG.SYS

        mov     edi,OFFSET ata_devs             ; blank the table
        xor     eax,eax
        mov     ecx,(ATA_MAXDEV * ATD_LEN) / 4
        rep     stosd

        call    ata_biosread                    ; the first time only, and
                                                ; before any drive is touched:
                                                ; see ata_number
        call    ata_prdinit
        call    ata_cmd640                      ; a second channel switched off
        call    ata_bminit                      ; before the probe, because
                                                ; a device decides how it
                                                ; will transfer at the moment
                                                ; IDENTIFY answers

        xor     ebx,ebx                         ; EBX = device index
ai_loop:
        cmp     ebx,ATA_MAXDEV
        jae     ai_done

        mov     esi,ebx
        imul    esi,ATD_LEN
        add     esi,OFFSET ata_devs

        ; where each channel answers: ata_ports, two words a channel.
        ; A native slot no controller filled in is not a channel
        mov     eax,ebx
        shr     eax,1                           ; EAX = channel
        mov     dx,word ptr [ata_ports+eax*4]
        mov     cx,word ptr [ata_ports+eax*4+2]
        or      dx,dx
        jz      ai_skip
        mov     [esi+ATD_BASE],dx
        mov     [esi+ATD_CTRL],cx

        call    plog_ide                        ; EDI = this device's record
        push    ecx
        push    edi
        xor     eax,eax
        mov     ecx,PLI_LEN / 4
        cld
        rep     stosd
        pop     edi
        pop     ecx
        mov     word ptr [edi+PLI_BASE],dx
        mov     dword ptr [ata_plog],edi
        mov     al,bl                           ; odd index = slave
        and     al,1
        shl     al,4
        mov     [esi+ATD_SEL],al

        call    ata_identify
IFDEF ATA_DEBUG
        pushfd                          ; con_out eats the carry
        push    eax
        mov     al,[ata_stage]
        call    con_out
        mov     ax,word ptr [ata_idbuf+ATA_ID_CAPS]
        call    ata_hex16
        mov     ax,word ptr [ata_idbuf+ATA_ID_CYLS]
        call    ata_hex16
        mov     ax,word ptr [ata_idbuf+ATA_ID_HEADS]
        call    ata_hex16
        mov     ax,word ptr [ata_idbuf+ATA_ID_SPT]
        call    ata_hex16
        mov     al,'/'                          ; word 48, and then what
        call    con_out                         ; was made of it: ATD_ID
        mov     ax,word ptr [ata_idbuf+ATA_ID_DWIO]     ; above ATD_FLAGS
        call    ata_hex16
        mov     ah,[esi+ATD_ID]
        mov     al,[esi+ATD_FLAGS]
        call    ata_hex16
        mov     al,'='
        call    con_out
        mov     ax,word ptr [ata_pktsig]        ; what a refusal signed
        call    ata_hex16
        mov     al,' '
        call    con_out
        pop     eax
        popfd
ENDIF
        jc      ai_next
        or      byte ptr [esi+ATD_FLAGS],ATDF_PRESENT
        inc     dword ptr [ata_count]
        ; whether it says it has FLUSH CACHE: word 83 bit 12, in a word
        ; that is valid (bits 15:14 = 01b) - for ata_flush
        mov     byte ptr [ata_flcap+ebx],0
        mov     ax,word ptr [ata_idbuf+ATA_ID_CMDSET]
        and     ax,0D000h
        cmp     ax,5000h
        jne     ai_next
        mov     byte ptr [ata_flcap+ebx],1
ai_next:
        mov     edi,dword ptr [ata_plog]        ; and how it ended
        mov     al,byte ptr [ata_stage]
        mov     byte ptr [edi+PLI_STAGE],al
        mov     al,byte ptr [esi+ATD_FLAGS]
        mov     byte ptr [edi+PLI_FLAGS],al
ai_skip:
        inc     ebx
        jmp     ai_loop
ai_done:
        call    ata_number              ; which BIOS numbers are ours, while
                                        ; every disk is still on PIO
        ; HOW EACH DEVICE WILL MOVE ITS DATA, and it is a second pass
        ; because of the cable.  A cable belongs to a channel and the
        ; drives on it are asked one at a time, so the master's mode
        ; cannot be chosen until the slave has been heard from
        call    ata_cables
        mov     esi,OFFSET ata_devs
        mov     ecx,ATA_MAXDEV
ai_pick:
        test    byte ptr [esi+ATD_FLAGS],ATDF_PRESENT OR ATDF_ATAPI
        jz      ai_picked
        call    ata_pickdma
ai_picked:
        add     esi,ATD_LEN
        dec     ecx
        jnz     ai_pick
        call    cun_build               ; and the CD-ROM units, which number
                                        ; the packet devices just found
        call    ata_irqs                ; and a channel nothing here uses has
                                        ; its drives' interrupt back
IFDEF ATA_DEBUG
        ; self-test: read LBA 0 back and show its signature word
        cmp     dword ptr [ata_count],0
        je      ai_notest
        mov     esi,OFFSET msgSelf
        call    con_str
        mov     edi,OFFSET ata_idbuf            ; poison it first, so a
        mov     eax,0DEADBEEFh                  ; silent no-op is obvious
        mov     ecx,128
        rep     stosd
        mov     byte ptr [ata_dbgon],1
        mov     al,80h
        xor     ebx,ebx
        mov     ecx,1
        mov     edi,OFFSET ata_idbuf
        call    ata_read
        mov     byte ptr [ata_dbgon],0
        jc      ai_testfail
        mov     ax,word ptr [ata_idbuf]
        call    ata_hex16
        mov     ax,word ptr [ata_idbuf+2]
        call    ata_hex16
        mov     ax,word ptr [ata_idbuf+1FEh]
        call    ata_hex16
        jmp     short ai_notest
ai_testfail:
        mov     al,'!'
        call    con_out
ai_notest:
        mov     al,13
        call    con_out
        mov     al,10
        call    con_out
        call    cun_selftest
ENDIF
        popad
        ret

IFDEF ATA_DEBUG
msgSelf     db  ' LBA0 sig=',0
ENDIF

IFDEF ATA_DEBUG
;---------------------------------------------------------------------
; ata_hex16 - print AX as four hex digits (probe diagnostics only).
;---------------------------------------------------------------------
ata_hex16:
        push    eax
        push    ecx
        mov     ecx,4
ah16_lp:
        rol     ax,4
        push    eax
        and     al,0Fh
        add     al,'0'
        cmp     al,'9'
        jbe     ah16_d
        add     al,7
ah16_d:
        call    con_out
        pop     eax
        loop    ah16_lp
        pop     ecx
        pop     eax
        ret
ENDIF

;=====================================================================
; ata_identify - IDENTIFY DEVICE on the entry at ESI.  CF clear and
;                ATD_TOTAL / ATD_FLAGS filled in if a plain ATA disk
;                answered.  Preserves EBX/ESI.
;=====================================================================
ata_identify:
        push    eax
        push    ecx
        push    edx
        push    edi

        movzx   edx,word ptr [esi+ATD_BASE]

        ; THE STATUS REGISTER AS IT WAS FOUND IS WRITTEN DOWN AND NOTHING
        ; IS DECIDED ON IT.  Up to v0.69 an FFh here was "nothing on this
        ; channel" - but the device answering at this moment is whichever
        ; one was selected last, which for a slave is the master, and for
        ; a master is whatever the BIOS left.  On a cable with nothing on
        ; it but a slave, and a bus with no pull-down on its top data
        ; line (most 1995 ISA and VLB boards have none; 86Box has one and
        ; reads 7Fh), the master's place floats to FFh, and the slave was
        ; skipped without ever being selected.  So the select comes first
        mov     byte ptr [ata_stage],'S'
        add     edx,ATA_STATUS
        in      al,dx
        sub     edx,ATA_STATUS
        mov     ah,01h
        mov     edi,PLI_ST0
        call    ata_plogb

        ; FFh FROM THE DEVICE JUST SELECTED is a bus nobody drives, and
        ; ata_select gives up on it at once
        call    ata_select
        pushfd
        push    edx
        add     edx,ATA_STATUS
        in      al,dx
        pop     edx
        mov     ah,02h
        mov     edi,PLI_ST1
        call    ata_plogb
        popfd
        jc      aid_none

        ; ...AND ANYTHING ELSE IT FLOATS TO, 7Fh on a bus with the pull-
        ; down, is told from a device by writing two registers and reading
        ; them back, which is how Linux asks (ata_devchk): a drive keeps
        ; what is written to it and a bare bus does not
        mov     byte ptr [ata_stage],'F'
        call    ata_devchk
        jc      aid_none

        ; A PACKET DEVICE HAS ALREADY SAID WHAT IT IS, if nothing has
        ; written over it since: the signature it leaves at power-on and
        ; after a reset is the one it leaves when IDENTIFY DEVICE is
        ; refused.  It is read before the address registers are cleared
        ; for that command.  LBA 15:8 and 23:16 are a disk's last address
        ; as well, and one could spell 14h EBh; that disk then refuses
        ; IDENTIFY PACKET DEVICE, has no ATDF_ATAPI, and is asked again
        ; the ordinary way
        call    ata_sig
        cmp     ax,ATAPI_SIG
        jne     aid_ask
        mov     byte ptr [ata_stage],'K'
        call    atapi_ident
        test    byte ptr [esi+ATD_FLAGS],ATDF_ATAPI
        jnz     aid_none
aid_ask:

        ; zero the address registers, then IDENTIFY
        push    edx
        add     edx,ATA_SECCNT
        xor     al,al
        out     dx,al
        inc     edx                              ; LBA0
        out     dx,al
        inc     edx                              ; LBA1
        out     dx,al
        inc     edx                              ; LBA2
        out     dx,al
        pop     edx

        mov     al,ATA_CMD_IDENT
        call    ata_cmdout

        ; A STATUS OF ZERO MEANS "NO DEVICE" - IF IT STAYS ZERO.  A disk
        ; has BSY up before the command register has finished being
        ; written.  A CD-ROM drive is a processor reading a register,
        ; and an old one can be asked about a command it has not seen
        ; yet: its status then is the zero it idles at, and taking that
        ; for an empty position is how a drive that was there was not
        ; found.  So zero is given a moment to become something else.
        ;
        ; AND A ZERO THAT STAYS IS NOT THE END OF IT EITHER.  A packet
        ; drive older than the rule that it must refuse IDENTIFY DEVICE
        ; can ignore the command altogether, and idle at zero through
        ; it.  It is asked what it signed, and then the other question;
        ; a place with no drive in it costs those two waits and no more
        mov     byte ptr [ata_stage],'Z'
        call    ata_wake
        mov     ah,04h
        mov     edi,PLI_ST2
        call    ata_plogb
        or      al,al
        jnz     aid_busy
        call    ata_sig
        cmp     ax,ATAPI_SIG
        je      aid_ispkt
        mov     byte ptr [ata_stage],'z'
        jmp     short aid_askpkt
aid_busy:

        mov     byte ptr [ata_stage],'B'
        call    ata_waitbsy
        jc      aid_none

        ; A non-zero LBA1/LBA2 here means the drive refused IDENTIFY
        ; DEVICE and left a signature saying what it is instead.  14h/
        ; EBh is a packet device and ATAPI.INC takes it from here; a
        ; SATA bridge or anything else signs differently and is still
        ; not something this driver handles.
        ;
        ; EITHER WAY THIS RETURNS "NOT A HARD DISK", which is what the
        ; carry means to ata_init - so a CD-ROM does not take a place
        ; in the 80h-and-up numbering that ata_slot hands out.
        mov     byte ptr [ata_stage],'P'
        call    ata_sig
        ; THE SIGNATURE IS TESTED BEFORE THE ZERO TEST, and that order
        ; is the whole of a bug this cost a boot to find: "or al,ah" is
        ; how the original asked "are both bytes zero", and it asks by
        ; WRITING AL.  Comparing AX afterwards compares 14FFh against
        ; 14EBh and a CD-ROM is not a CD-ROM.  cmp leaves the register
        ; alone, so it goes first and the destructive test second.
        cmp     ax,ATAPI_SIG
        je      aid_ispkt
        or      al,ah
        jz      aid_nosig
        jmp     aid_none
aid_ispkt:
        mov     byte ptr [ata_stage],'K'
aid_askpkt:
        call    atapi_ident
        jmp     aid_none
aid_nosig:

        ; NO SIGNATURE IS NOT THE SAME AS NOT A PACKET DEVICE.  The
        ; signature after a refused IDENTIFY DEVICE is what the
        ; standard asks of a drive, and drives older than the standard
        ; refuse the command and sign nothing.  So a device that
        ; refuses this one is asked the other question before it is
        ; given up on: a disk refuses IDENTIFY PACKET DEVICE at once,
        ; and nothing is lost by having asked
        ;
        ; AND THE DATA IS WAITED FOR AS ata_probedrq WAITS, because here
        ; too there may be nobody.  A disk with no slave behind it
        ; answers the slave's registers itself, and the Cyrix 5x86's
        ; 850MB disk goes BSY for a moment when IDENTIFY is written to
        ; the empty place and then shows neither BSY nor DRQ for good.
        ; ata_waitdrq read that for the whole of ATA_SPIN: eight seconds
        ; between "Starting PM-DOS..." and the mouse, with the clock
        ; stopped (HWPROBE: 1F0 s, stage k, 50 00 80 80).  A disk that
        ; took the command offers its data as it lets BSY go, so one
        ; that is there waits no longer than it did
        mov     byte ptr [ata_stage],'Q'
        call    ata_probedrq
        jnc     aid_isdisk
        mov     byte ptr [ata_stage],'k'
        call    atapi_ident
        jmp     aid_none
aid_isdisk:

        ; pull the 256-word block into the scratch buffer
        push    edx
        add     edx,ATA_DATA
        mov     edi,OFFSET ata_idbuf
        mov     ecx,256
        PIO_MOVE insw
        pop     edx

;--- a sector that is not 512 bytes is not one this driver can move ---
; AHCI.INC's sa_ident has always refused such a disk; this path did not
; look, and a 4K-native SATA disk on a controller left in IDE mode was
; taken and read 256 words to the sector: the remainder of each sector
; stayed in the drive and came out as the start of the next.  Word 106
; says so (bits 15-14 = 01: the word is used; bit 12: the logical
; sector is longer than 256 words) - on a drive of ATA-7 or later.
; Before that the word was reserved and an old drive may hold anything
; there, so a drive that does not claim ATA-7 is not asked.
        mov     ax,word ptr [ata_idbuf+ATA_ID_MAJOR]
        cmp     ax,0FFFFh                       ; no version reported
        je      aid_512
        test    ax,0FF80h                       ; ATA-7 or later?
        jz      aid_512
        mov     ax,word ptr [ata_idbuf+ATA_ID_SECSIZE]
        and     ax,0D000h
        cmp     ax,05000h
        jne     aid_512
        mov     byte ptr [ata_stage],'N'        ; AHCI.INC's stage 'z'
        jmp     aid_none
aid_512:

;--- LBA if the drive offers it, otherwise plain CHS ------------------
        mov     byte ptr [ata_stage],'L'
        test    word ptr [ata_idbuf+ATA_ID_CAPS],0200h
        jz      aid_chs
        mov     eax,dword ptr [ata_idbuf+ATA_ID_LBA28]
        or      eax,eax
        jz      aid_chs
        or      byte ptr [esi+ATD_FLAGS],ATDF_LBA

        ; LBA48 only matters past the 28-bit ceiling
        test    word ptr [ata_idbuf+ATA_ID_CMDSET],0400h
        jz      aid_store
        mov     ecx,dword ptr [ata_idbuf+ATA_ID_LBA48+4]
        or      ecx,ecx
        jnz     aid_huge                        ; over 2^32 sectors: cap
        mov     ecx,dword ptr [ata_idbuf+ATA_ID_LBA48]
        or      ecx,ecx
        jz      aid_store
        mov     eax,ecx
        or      byte ptr [esi+ATD_FLAGS],ATDF_LBA48
        jmp     short aid_store
aid_huge:
        mov     eax,0FFFFFFFFh
        or      byte ptr [esi+ATD_FLAGS],ATDF_LBA48
        jmp     short aid_store

;--- CHS: pre-LBA drives, and some emulated configurations ------------
aid_chs:
        mov     byte ptr [ata_stage],'C'
        movzx   eax,word ptr [ata_idbuf+ATA_ID_HEADS]
        or      eax,eax
        jz      aid_none
        mov     [esi+ATD_HEADS],ax
        movzx   ecx,word ptr [ata_idbuf+ATA_ID_SPT]
        or      ecx,ecx
        jz      aid_none
        mov     [esi+ATD_SPT],cx
        mul     ecx                             ; heads * spt
        movzx   ecx,word ptr [ata_idbuf+ATA_ID_CYLS]
        or      ecx,ecx
        jz      aid_none
        mul     ecx                             ; * cylinders
        push    eax
        call    ata_setgeo              ; make the drive agree with us
        pop     eax

aid_store:
        mov     byte ptr [ata_stage],'+'
        mov     [esi+ATD_TOTAL],eax

        ; what the choice of a transfer mode will need.  It has to be
        ; written down here, because every input is in ata_idbuf and
        ; the next IDENTIFY overwrites it; the choice itself waits for
        ; ata_init to have heard from the whole channel
        call    ata_keepid
        call    ata_pickbm
        call    ata_pick32
        call    ata_prove32

        ; polled driver: tell the drive to keep its interrupt to itself
        movzx   edx,word ptr [esi+ATD_CTRL]
        mov     al,ATA_DC_NIEN
        out     dx,al

        pop     edi
        pop     edx
        pop     ecx
        pop     eax
        clc
        ret

aid_none:
        pop     edi
        pop     edx
        pop     ecx
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; ata_plogb - AL = a register that was read, AH = its bit in PLI_SEEN,
;             EDI = its place in this device's record.  All kept.
;---------------------------------------------------------------------
ata_plogb:
        push    edi
        add     edi,dword ptr [ata_plog]
        mov     byte ptr [edi],al
        mov     edi,dword ptr [ata_plog]
        or      byte ptr [edi+PLI_SEEN],ah
        pop     edi
        ret

;---------------------------------------------------------------------
; ata_sig - DX = base port -> AX = the signature, LBA 15:8 above LBA
;           23:16, written into the probe log with the error register
;           and into ata_pktsig.  Everything else kept.
;---------------------------------------------------------------------
ata_sig:
        push    edx
        push    edi
        add     edx,ATA_LBA1
        in      al,dx
        mov     ah,al                   ; AH = LBA1
        inc     edx
        in      al,dx                   ; AL = LBA2
        mov     word ptr [ata_pktsig],ax
        mov     edi,dword ptr [ata_plog]
        mov     word ptr [edi+PLI_SIG],ax
        push    eax
        sub     edx,ATA_LBA2 - ATA_ERROR
        in      al,dx
        mov     byte ptr [edi+PLI_ERR],al
        pop     eax
        or      byte ptr [edi+PLI_SEEN],08h
        pop     edi
        pop     edx
        ret

;---------------------------------------------------------------------
; ata_devchk - DX = base port, the device selected.  CF set if the
;              sector count and LBA 7:0 registers do not keep what is
;              written to them, in which case PLI_SIG holds what they
;              read back (sector count above LBA 7:0) and PLI_SEEN bit
;              20h says so.  AX is lost.
;
; THE PATTERNS ALTERNATE BETWEEN THE TWO REGISTERS so that a bus which
; only remembers the last byte driven onto it reads back the wrong one.
; While a drive is busy every register reads as its status, which is
; why this comes after ata_select and not before.
;---------------------------------------------------------------------
ata_devchk:
        push    ecx
        push    edx
        push    edi
        add     edx,ATA_SECCNT
        mov     ax,0AA55h
        mov     ecx,3
adc_lp:
        out     dx,al                   ; 55h, AAh, 55h
        inc     edx
        xchg    al,ah
        out     dx,al                   ; AAh, 55h, AAh
        dec     edx
        loop    adc_lp
        in      al,dx
        mov     ah,al
        inc     edx
        in      al,dx                   ; AH = sector count, AL = LBA 7:0
        cmp     ax,55AAh
        je      adc_out                 ; equal: CF clear
        mov     edi,dword ptr [ata_plog]
        mov     word ptr [edi+PLI_SIG],ax
        or      byte ptr [edi+PLI_SEEN],20h
        stc
adc_out:
        pop     edi
        pop     edx
        pop     ecx
        ret

;---------------------------------------------------------------------
; ata_wake - DX = base port -> AL = the status register, read until it
;            is something other than zero or ATA_WAKETIME has gone by
;            with it zero throughout.  AH is lost, everything else kept.
;
; TIMED BY THE CLOCK AND NOT BY A COUNT OF READS, because interrupts are
; off this early and the timer tick is not counting.  Bit 4 of port 61h
; changes state with every memory refresh, every 15 microseconds on an
; AT and everything since, whatever the processor's speed; the IBM AT's
; own BIOS times its waits by it.  A board where it never changes is
; still let go, after ATA_WAKECAP reads.  QEMU changes the bit on every
; read, so there the wait is as short as the count.
;---------------------------------------------------------------------
ATA_WAKETIME    EQU     2000            ; changes of the bit: 30 ms, and
                                        ; what an empty position costs
ATA_WAKECAP     EQU     200000          ; reads, at least a microsecond each
ata_wake:
        push    ebx
        push    ecx
        push    edx
        add     edx,ATA_STATUS
        mov     ecx,ATA_WAKETIME
        mov     ebx,ATA_WAKECAP
        in      al,61h
        and     al,10h
        mov     ah,al                   ; AH = the refresh bit as last seen
awk_lp:
        in      al,dx
        or      al,al
        jnz     awk_out
        dec     ebx
        jz      awk_out                 ; AL = 0
        in      al,61h
        and     al,10h
        cmp     al,ah
        je      awk_lp
        mov     ah,al
        loop    awk_lp
        xor     al,al
awk_out:
        pop     edx
        pop     ecx
        pop     ebx
        ret

;---------------------------------------------------------------------
; ata_probedrq - ata_waitdrq for a question that may have nobody to
;                answer it: the same test, given up on sooner.  DX =
;                base port.  CF set if no data was offered.  Everything
;                kept.
;
; BSY IS WAITED FOR AND NOTHING ELSE IS.  A device that took the
; command holds BSY while it works and offers DRQ as it lets BSY go, so
; a status with neither in it - zero, or what a disk shows in the place
; of a slave it does not have - is nobody who is going to answer.  That
; is given ATA_IDLETIME by the refresh bit in port 61h (ata_wake says
; why the bit) and starts again whenever BSY is seen; a board whose bit
; never changes is let go after ATA_WAKECAP such reads.  Up to v0.74
; only a zero was timed, and any other such status was read for the
; whole of ATA_PROBESPIN, about a second on a 1995 board.
;---------------------------------------------------------------------
ATA_PROBESPIN   EQU     00200000h       ; reads, all told
ATA_IDLETIME    EQU     6600            ; changes of the bit with neither
                                        ; BSY nor DRQ: about 100 ms
ata_probedrq:
        push    eax
        push    ebx
        push    ecx
        push    edx
        push    edi
        add     edx,ATA_STATUS
        mov     ecx,ATA_PROBESPIN
        mov     ebx,ATA_IDLETIME
        mov     edi,ATA_WAKECAP
        in      al,61h
        and     al,10h
        mov     ah,al                   ; AH = the refresh bit as last seen
apq_lp:
        in      al,dx
        cmp     al,0FFh
        je      apq_fail
        test    al,ATA_ST_BSY
        jnz     apq_busy
        test    al,ATA_ST_ERR OR ATA_ST_DF
        jnz     apq_fail
        test    al,ATA_ST_DRQ
        jnz     apq_ok
        dec     edi                     ; neither: for how long now?
        jz      apq_fail
        in      al,61h
        and     al,10h
        cmp     al,ah
        je      apq_next
        mov     ah,al
        dec     ebx
        jnz     apq_next
        jmp     short apq_fail
apq_busy:
        mov     ebx,ATA_IDLETIME        ; at work: the idle time starts
        mov     edi,ATA_WAKECAP         ; again
apq_next:
        dec     ecx
        jnz     apq_lp
apq_fail:
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        stc
        ret
apq_ok:
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        clc
        ret

;=====================================================================
; ata_setgeo - INITIALIZE DEVICE PARAMETERS.  ESI = device, DX = base.
;
; A drive's CHS translation is whatever was last programmed into it,
; normally by the BIOS at POST, and that need not match the geometry
; IDENTIFY reports as its default.  Reading C/H/S computed from the
; wrong translation lands on the wrong sector and reports no error at
; all - it just returns the wrong data.  So state the geometry we
; intend to use rather than assuming.
;=====================================================================
ata_setgeo:
        push    eax
        push    edx

        movzx   eax,word ptr [esi+ATD_HEADS]
        dec     al                      ; the register takes heads - 1
        or      al,[esi+ATD_SEL]
        or      al,0A0h
        push    edx
        add     edx,ATA_DEVSEL
        out     dx,al
        pop     edx
        call    ata_delay

        push    edx
        add     edx,ATA_SECCNT
        mov     ax,[esi+ATD_SPT]
        out     dx,al
        pop     edx

        mov     al,ATA_CMD_SETGEO
        call    ata_cmdout
        call    ata_waitbsy

        pop     edx
        pop     eax
        ret

;=====================================================================
; ata_select - select the device described by ESI.  DX = base port.
;              CF set if the drive never becomes ready.
;=====================================================================
ata_select:
        push    eax
        mov     al,[esi+ATD_SEL]
        or      al,0A0h
        add     edx,ATA_DEVSEL
        out     dx,al
        sub     edx,ATA_DEVSEL
        pop     eax
        call    ata_delay               ; the select needs settling time

        ; wait for BSY to drop; DRDY may stay low on an empty slot, so
        ; only BSY is decisive here - which is ata_waitbsy's wait, count
        ; and floating-bus test and all.  This had a copy of that loop.
        jmp     ata_waitbsy

;=====================================================================
; ata_cmdout - AL = a command: written to the command register, and
;              then ata_delay's wait, which every command needs.
;              DX = base port, ESI = device.  Every register kept.
;              Nine places had the six lines.
;=====================================================================
ata_cmdout:
        push    edx
        add     edx,ATA_COMMAND
        out     dx,al
        pop     edx                     ; and into ata_delay

;=====================================================================
; ata_delay - read the alternate status four times, the classic way to
;             burn the 400ns a drive needs after a select or command.
;             DX = base port, preserved.
;=====================================================================
ata_delay:
        push    eax
        push    edx
        movzx   edx,word ptr [esi+ATD_CTRL]
        in      al,dx
        in      al,dx
        in      al,dx
        in      al,dx
        pop     edx
        pop     eax
        ret

;=====================================================================
; THE CLOCK RUNS WHILE THE DRIVE WORKS.  A disk transfer inside a DOS
; call spends nearly all its time in the three waits below, with
; interrupts off; each look at the drive lets a waiting interrupt in
; (IO_WINDOW, VTIMER.INC), or the timer's ticks were lost - a third of
; them on an emulated 486 copying files (2026-12-07, SVC.TXT).  The
; drives send no interrupt of their own (nIEN).
;=====================================================================

;=====================================================================
; ata_waitbsy - spin until BSY clears.  DX = base port.
;               CF set on timeout or a floating bus.
;=====================================================================
ata_waitbsy:
        push    eax
        push    ecx
        push    edx
        add     edx,ATA_STATUS
        mov     ecx,ATA_SPIN
awb_lp:
        in      al,dx
        cmp     al,0FFh
        je      awb_fail
        test    al,ATA_ST_BSY
        jz      awb_ok
        IO_WINDOW awb_shut
        dec     ecx
        jnz     awb_lp
awb_fail:
        pop     edx
        pop     ecx
        pop     eax
        stc
        ret
awb_ok:
        pop     edx
        pop     ecx
        pop     eax
        clc
        ret

;=====================================================================
; ata_waitok - ata_waitbsy, and then the drive's answer: CF if BSY never
;              cleared or the status says ERR or DF.  DX = base port.
;              Everything preserved.  After the last sector of a write,
;              after a flush, and after a DMA transfer.
;=====================================================================
ata_waitok:
        call    ata_waitbsy
        jc      aok_out
        call    ata_stok
aok_out:
        ret

; ata_stok - the status register now: CF if ERR or DF.  DX = base port.
; Everything preserved.
ata_stok:
        push    eax
        push    edx
        add     edx,ATA_STATUS
        in      al,dx
        pop     edx
        test    al,ATA_ST_ERR OR ATA_ST_DF      ; clears CF
        pop     eax
        jz      ask_out
        stc
ask_out:
        ret

;=====================================================================
; ata_flush - FLUSH CACHE (E7h) to the device at ESI, DX = its base
;             port, and its answer.  CF if the flush failed.
;             Everything preserved.
;
; E7h ON EVERY DRIVE, 48-bit ones included.  It empties the whole write
; cache whatever the drive's size; the EXT form (EAh) differs only in
; reporting a failing LBA in 48 bits, which nothing here reads - and
; DOSBox-X advertises the 48-bit feature set, refuses EAh ("Unknown
; IDE/ATA command EA") and aborts, so after every write there the flush
; was simply not done.  E7h is the one command both ends agree on.
;
; ITS ANSWER COUNTS.  A drive with its write cache on takes a write into
; the cache and reports a sector it then cannot write at the flush; the
; flush's status was never read, so that failure was lost.  But E7h is
; ATA-4's, and many drives of the 486 years have not got it and refuse
; it: ERR with ABRT and nothing else in the error register, from a drive
; whose IDENTIFY word 83 does not claim the command (ata_flcap), is "no
; flush on this drive" - remembered, and E7h not sent to it again.  Any
; other refusal fails the write.
;=====================================================================
ata_flush:
        push    eax
        push    ecx
        call    ata_devno                       ; -> ECX
        cmp     byte ptr [ata_noflush+ecx],0
        jne     afl_ok
        mov     al,ATA_CMD_FLUSH
        call    ata_cmdout
        call    ata_waitok
        jnc     afl_ok
        push    edx
        add     edx,ATA_STATUS
        in      al,dx
        mov     ah,al
        sub     edx,ATA_STATUS - ATA_ERROR
        in      al,dx
        pop     edx
        test    ah,ATA_ST_BSY OR ATA_ST_DF      ; never finished, or a fault
        jnz     afl_bad
        cmp     al,ATA_ER_ABRT                  ; refused, and nothing more
        jne     afl_bad
        cmp     byte ptr [ata_flcap+ecx],0      ; ...by a drive that never
        jne     afl_bad                         ; said it had the command
        mov     byte ptr [ata_noflush+ecx],1
afl_ok:
        pop     ecx
        pop     eax
        clc
        ret
afl_bad:
        pop     ecx
        pop     eax
        stc
        ret

;---------------------------------------------------------------------
; ata_devno - ESI -> a device's entry -> ECX = its index in ata_devs.
;---------------------------------------------------------------------
ata_devno:
        push    eax
        push    edx
        mov     eax,esi
        sub     eax,OFFSET ata_devs
        xor     edx,edx
        mov     ecx,ATD_LEN
        div     ecx
        mov     ecx,eax
        pop     edx
        pop     eax
        ret

;=====================================================================
; ata_waitdrq - spin until the drive asks for data (DRQ) with BSY
;               clear.  DX = base port.  CF set on timeout, ERR or DF.
;=====================================================================
ata_waitdrq:
        push    eax
        push    ecx
        push    edx
        add     edx,ATA_STATUS
        mov     ecx,ATA_SPIN
awd_lp:
        in      al,dx
        cmp     al,0FFh
        je      awd_fail
        test    al,ATA_ST_BSY
        jnz     awd_next
        test    al,ATA_ST_ERR OR ATA_ST_DF
        jnz     awd_fail
        test    al,ATA_ST_DRQ
        jnz     awd_ok
awd_next:
        IO_WINDOW awd_shut
        dec     ecx
        jnz     awd_lp
awd_fail:
        pop     edx
        pop     ecx
        pop     eax
        stc
        ret
awd_ok:
        pop     edx
        pop     ecx
        pop     eax
        clc
        ret

;=====================================================================
; ata_slot - AL = BIOS drive number -> ESI = its device table entry.
;            CF set unless that drive is a hard disk this driver owns,
;            which is the disk whose ATD_NUM it is.  See ata_number.
;
; NOTHING AT USB_DRV0 OR ABOVE.  Those numbers are the USB units', and
; blk_read asks this driver first.  ata_number gives out 80h to 87h
; and nothing else, so this only says so.
;=====================================================================
ata_slot:
        push    ecx
        cmp     al,80h
        jb      as_bad
        cmp     al,USB_DRV0
        jae     as_bad
        xor     ecx,ecx                 ; ECX = devices scanned
        mov     esi,OFFSET ata_devs
as_scan:
        cmp     ecx,ATA_MAXDEV
        jae     as_bad
        test    byte ptr [esi+ATD_FLAGS],ATDF_PRESENT
        jz      as_next
        cmp     al,[esi+ATD_NUM]
        je      as_found
as_next:
        add     esi,ATD_LEN
        inc     ecx
        jmp     short as_scan
as_found:
        pop     ecx
        clc
        ret
as_bad:
        pop     ecx
        stc
        ret

;=====================================================================
; ata_number - which IDE disk answers for BIOS 80h, which for 81h, and
;              on to 87h (MAX_PHYS)?  ATD_NUM, for every disk.  Called
;              by ata_init once the probe is over and before any disk
;              is on DMA.
;
; UP TO v0.71 THERE WERE TWO NUMBERS, and a third or fourth disk on the
; second cable had none at all.  There are as many as MS-DOS's FDISK
; showed now, and the rules below are the same for every one of them.
;
; UP TO v0.67 THE ANSWER WAS PROBE ORDER: the first disk found was 80h
; and the next 81h, on the theory that the BIOS numbers them the same
; way.  It does when there is one controller.  It need not when there
; are two, or a SCSI card, or a boot order chosen in the BIOS setup:
; the BIOS numbers its disks in the order it will try to start from
; them, and the order is the user's.  A disk given another disk's
; number is read and WRITTEN as that disk.
;
; SO EACH NUMBER GOES TO THE DISK WHOSE SECTOR 0 IS WHAT THE BIOS
; READS AS THAT NUMBER'S, as AHCI.INC does for a SATA port.  The BIOS's
; were read by ata_biosread, before the probe; each disk's own is read
; here, by PIO.  They are compared as a hash (ata_hash) - a match on
; 128 dwords mixed through a multiply is not a coincidence, and a
; mismatch is certain.
;
; WHEN MORE THAN ONE DISK MATCHES - a disk and its copy, or two that
; are both blank - the sizes are asked, as AHCI.INC asks them.  If
; that does not settle it either, and every disk still in it is on the
; board's own channels, the first one found has it, which is what
; v0.67 did and the best that can be known.  If a disk on a second
; controller is among them, nobody has it: the number stays with the
; BIOS, which costs speed and nothing else.
;
; WHEN THE BIOS COULD NOT BE ASKED - a number it does not have, a read
; it refused - the number goes by probe order to a disk on the board's
; own channels, as it always did, and never to one on a second
; controller.  So a board whose BIOS knew two disks has its third and
; fourth numbered 82h and 83h, after the BIOS's; blk_getgeo makes up
; their geometry from their size, there being no BIOS one to ask for.
;
; A CD'S HARD DISK IMAGE IS 80h (GV_HDEMU): that number is the BIOS's,
; and the first disk of ours can be no lower than 81h.
;=====================================================================
ata_number:
        pushad

        ; each disk's own sector 0, and nobody numbered yet
        mov     esi,OFFSET ata_devs
        xor     ecx,ecx
anu_read:
        mov     byte ptr [esi+ATD_NUM],0
        mov     byte ptr [esi+ATD_S0OK],0
        test    byte ptr [esi+ATD_FLAGS],ATDF_PRESENT
        jz      anu_rnext
        mov     byte ptr [ata_dir],0
        mov     [ata_dev],esi
        mov     dword ptr [ata_lba],0
        mov     dword ptr [ata_nsec],1
        mov     dword ptr [ata_buf],OFFSET ata_idbuf
        call    ata_rw
        jc      anu_rnext
        push    esi
        mov     esi,OFFSET ata_idbuf
        call    ata_hash
        pop     esi
        mov     [esi+ATD_S0],eax
        mov     byte ptr [esi+ATD_S0OK],1
anu_rnext:
        add     esi,ATD_LEN
        inc     ecx
        cmp     ecx,ATA_MAXDEV
        jb      anu_read

        xor     edx,edx                 ; EDX = 0 for 80h, and on to 87h
anu_num:
        or      edx,edx
        jnz     anu_noemu
        cmp     byte ptr ds:[GV_HDEMU],0
        jne     anu_next                ; 80h is the disc's image
anu_noemu:
        bt      dword ptr [ata_bok],edx
        jnc     anu_blind
        call    ata_matchnum            ; -> ESI, or CF
        jc      anu_next
        jmp     short anu_give

        ; no sector 0 from the BIOS: the first unnumbered disk on the
        ; board's own channels, as before
anu_blind:
        mov     esi,OFFSET ata_devs
        xor     ecx,ecx
anu_blp:
        test    byte ptr [esi+ATD_FLAGS],ATDF_PRESENT
        jz      anu_bnext
        cmp     byte ptr [esi+ATD_NUM],0
        jne     anu_bnext
        jmp     short anu_give
anu_bnext:
        add     esi,ATD_LEN
        inc     ecx
        cmp     ecx,ATA_LEGACY * 2
        jb      anu_blp
        jmp     short anu_next

anu_give:
        lea     eax,[edx+80h]
        mov     [esi+ATD_NUM],al
anu_next:
        inc     edx
        cmp     edx,MAX_PHYS
        jb      anu_num
        popad
        ret

;---------------------------------------------------------------------
; ata_matchnum - EDX = 0 to MAX_PHYS - 1.  -> ESI = the unnumbered disk
;                whose sector 0 is what the BIOS read from 80h + EDX, CF if
;                there is none that can be told apart.  ata_number has
;                the rules.
;---------------------------------------------------------------------
ata_matchnum:
        push    eax
        push    ebx
        push    ecx
        push    edi
        push    ebp
        xor     ebp,ebp                 ; by sector 0 alone
        call    amn_count
        cmp     ebx,1
        je      amn_one
        jb      amn_none
        mov     ecx,edi                 ; ECX = the first of them, AL = one
        mov     ah,al                   ; of them is on a second controller
        inc     ebp                     ; more than one: will the sizes say?
        call    amn_count
        cmp     ebx,1
        je      amn_one
        or      ah,ah                   ; no: the first by sector 0, if
        jnz     amn_none                ; they are all on the board's
        mov     edi,ecx                 ; channels
amn_one:
        mov     esi,edi
        pop     ebp
        pop     edi
        pop     ecx
        pop     ebx
        pop     eax
        clc
        ret
amn_none:
        pop     ebp
        pop     edi
        pop     ecx
        pop     ebx
        pop     eax
        stc
        ret

; amn_count - EDX = which number, EBP = 1 to ask the size as well as sector
; 0.  -> EBX = how many unnumbered disks fit, EDI = the first, AL = 1
; if one of them is on a second controller's channel.  AH is kept.
amn_count:
        push    ecx
        push    esi
        xor     ebx,ebx
        xor     edi,edi
        mov     al,0
        mov     esi,OFFSET ata_devs
        xor     ecx,ecx
amc_lp:
        test    byte ptr [esi+ATD_FLAGS],ATDF_PRESENT
        jz      amc_next
        cmp     byte ptr [esi+ATD_NUM],0
        jne     amc_next
        cmp     byte ptr [esi+ATD_S0OK],0
        je      amc_next
        push    eax
        mov     eax,[esi+ATD_S0]
        cmp     eax,[ata_bhash+edx*4]
        jne     amc_no
        or      ebp,ebp
        jz      amc_yes
        mov     eax,[ata_btot+edx*4]
        or      eax,eax                 ; the BIOS gave no size
        jz      amc_no
        cmp     eax,[esi+ATD_TOTAL]
        jne     amc_no
amc_yes:
        pop     eax
        inc     ebx
        or      edi,edi
        jnz     amc_first
        mov     edi,esi
amc_first:
        cmp     ecx,ATA_LEGACY * 2
        jb      amc_next
        mov     al,1
        jmp     short amc_next
amc_no:
        pop     eax
amc_next:
        add     esi,ATD_LEN
        inc     ecx
        cmp     ecx,ATA_MAXDEV
        jb      amc_lp
        pop     esi
        pop     ecx
        ret

;=====================================================================
; ata_irqs - which channels does this driver use, and which only
;            answered?  ata_used and ata_found, a bit a channel; the
;            drives on a channel that only answered get their
;            interrupt back.
;
; THE PROBE TELLS EVERY DRIVE IT FINDS TO KEEP ITS INTERRUPT TO ITSELF
; (nIEN, in ata_identify), because this driver polls.  A drive this
; driver then does not use - a disk with no BIOS number of ours, which
; since ata_number can be a disk on a second controller, or one the
; BIOS has under a number nobody here could match - is the BIOS's, and
; a BIOS whose INT 13h waits for the drive's interrupt waits for good
; (IORM.ASM, ata_toRM).  Up to v0.67 there was no such drive: every
; disk the probe could reach was one of the first two found.
;
; A channel with one drive of ours and one of the BIOS's keeps nIEN:
; the device control register is the channel's, not a drive's.
;=====================================================================
ata_irqs:
        pushad
        mov     dword ptr [ata_used],0
        mov     dword ptr [ata_found],0
        mov     esi,OFFSET ata_devs
        xor     ecx,ecx
aiq_lp:
        mov     eax,ecx
        shr     eax,1                   ; EAX = the channel
        test    byte ptr [esi+ATD_FLAGS],ATDF_PRESENT OR ATDF_ATAPI
        jz      aiq_next
        bts     dword ptr [ata_found],eax
        test    byte ptr [esi+ATD_FLAGS],ATDF_ATAPI
        jnz     aiq_used                ; a CD-ROM is always ours
        cmp     byte ptr [esi+ATD_NUM],0
        je      aiq_next
aiq_used:
        bts     dword ptr [ata_used],eax
aiq_next:
        add     esi,ATD_LEN
        inc     ecx
        cmp     ecx,ATA_MAXDEV
        jb      aiq_lp
        mov     al,1
        call    ata_nien
        popad
        ret

;=====================================================================
; ata_park - AL = 0 before the machine is handed to real mode, 1 after
;            it comes back (box_park, BUS.INC).
;
; THE OTHER CHANNELS' HALF OF IORM's ata_toRM, which gives the drives
; on 1F0h and 170h their interrupt back for the BIOS on the way down
; and takes it again on the way up - those two addresses and no
; others, because the stub is assembled on its own and knows nothing
; else.  A native channel's drives are a second controller's, and its
; option ROM is the BIOS for them; this does the same for them, from
; the protected-mode side where the addresses are known.  Coming back
; it also undoes ata_toPM for a fixed channel nothing here uses.
;=====================================================================
ata_park:
        call    ata_nien
        ret

; ata_nien - AL = 0: every channel a drive answered on gets its
; drives' interrupt back.  AL = 1: the ones this driver uses lose it
; again, and the others get it back.  All registers kept.
ata_nien:
        pushad
        mov     bl,al
        xor     ecx,ecx
anz_lp:
        bt      dword ptr [ata_found],ecx
        jnc     anz_next                ; nothing there to tell
        movzx   edx,word ptr [ata_ports+ecx*4+2]
        or      edx,edx
        jz      anz_next
        xor     al,al
        or      bl,bl
        jz      anz_out
        bt      dword ptr [ata_used],ecx
        jnc     anz_out
        mov     al,ATA_DC_NIEN
anz_out:
        out     dx,al
anz_next:
        inc     ecx
        cmp     ecx,ATA_MAXCHAN
        jb      anz_lp
        popad
        ret

;---------------------------------------------------------------------
; ata_biosread - what the BIOS reads as sector 0 of each hard disk it
;                counted, 80h up to 87h, and how big it says each is.
;                ata_bhash, ata_btot and ata_bok.  The first call does
;                it; later ones return.
;
; BEFORE THE PROBE AND NEVER AGAIN.  ata_identify sets nIEN in every
; drive it finds, and a BIOS whose INT 13h waits for the drive's
; interrupt then waits for good (IORM.ASM, ata_toRM) - so the BIOS is
; asked while the drives are still as it left them.  ata_init runs
; again whenever CONFIG.SYS changes a policy, and those runs use what
; this one kept.
;---------------------------------------------------------------------
ata_biosread:
        cmp     byte ptr [ata_bdone],0
        jne     abr_out
        mov     byte ptr [ata_bdone],1
        pushad
        xor     edx,edx
abr_one:
        lea     eax,[edx+80h]           ; AL = the drive
        cmp     dl,byte ptr ds:[BDA_HDCOUNT]
        jae     abr_next                ; the BIOS has no such disk
        or      edx,edx
        jnz     abr_noemu
        cmp     byte ptr ds:[GV_HDEMU],0
        jne     abr_next                ; a disc's image: never ours
abr_noemu:
        push    eax
        call    blk_getgeo              ; EBX = its cache entry
        pop     eax
        jc      abr_next
        mov     ecx,[ebx+GEO_LBATOT]
        mov     [ata_btot+edx*4],ecx
        pushad
        xor     ebx,ebx
        mov     ecx,1
        mov     edi,OFFSET ata_idbuf
        mov     byte ptr [bio_write],0
        call    blk_go                  ; by INT 13h, the BIOS's own way
        popad
        jc      abr_next
        mov     esi,OFFSET ata_idbuf
        call    ata_hash
        mov     [ata_bhash+edx*4],eax
        bts     dword ptr [ata_bok],edx
abr_next:
        inc     edx
        cmp     edx,MAX_PHYS
        jb      abr_one
        popad
abr_out:
        ret

;---------------------------------------------------------------------
; ata_hash - ESI -> 512 bytes.  -> EAX = a 32-bit hash of them (FNV-1a
;            a dword at a time).  ESI is kept.
;---------------------------------------------------------------------
ata_hash:
        push    ecx
        push    edx
        push    esi
        mov     eax,811C9DC5h
        mov     ecx,128
ahs_lp:
        xor     eax,[esi]
        imul    eax,eax,01000193h
        add     esi,4
        dec     ecx
        jnz     ahs_lp
        pop     esi
        pop     edx
        pop     ecx
        ret

;=====================================================================
; ata_cmd640 - switch on a CMD640's secondary channel if the BIOS left
;              it off and nothing else answers where it would.
;
; THE CMD640 HAS A BIT THAT SAYS WHETHER ITS SECOND CHANNEL IS THERE AT
; ALL, bit 3 of configuration register 51h, and a BIOS of its time with
; no drive of its own on that cable can leave it clear.  The channel
; then decodes nothing, and a CD-ROM drive on it reads as an empty bus
; however it is asked.  Linux's cmd640.c sets the bit on the same
; terms: only when nothing is answering at 170h already, which is
; asked by writing the drive select register for each drive and
; reading it back, a tenth of a millisecond later.
;
; Only a CMD640 configuration space can reach.  The VESA local bus
; ones are configured through ports of their own and are left alone.
;=====================================================================
CMD640_ID       EQU     06401095h       ; device:vendor
CMD640_CNTRL    EQU     51h
CMD640_ENA2ND   EQU     08h

ata_cmd640:
        pushad
        mov     ecx,CMD640_ID
        or      edx,-1
        mov     edi,PCT_ID
        xor     esi,esi
        call    pcx_match               ; EBX = where it is
        jc      a64_out
        mov     dx,0100h + CMD640_CNTRL ; a byte at 51h
        call    pcx_rd
        test    al,CMD640_ENA2ND
        jnz     a64_out                 ; on already
        push    eax
        push    edx
        mov     dx,170h + ATA_DEVSEL
        mov     al,0Ah                  ; master, then 1Ah, the slave
a64_ask:
        mov     ah,al
        out     dx,al
        mov     ecx,100
a64_wait:
        in      al,80h                  ; a microsecond each, near enough
        loop    a64_wait
        in      al,dx
        and     al,1Fh
        cmp     al,ah
        je      a64_taken               ; somebody else is there
        mov     al,ah
        add     al,10h
        cmp     al,1Ah
        jbe     a64_ask
        pop     edx
        pop     ecx
        or      cl,CMD640_ENA2ND
        call    pcx_wr
        jmp     short a64_out
a64_taken:
        pop     edx
        pop     eax
a64_out:
        popad
        ret

;=====================================================================
; ata_prdinit - decide where the descriptor table lives.
;
; TWO ALIGNMENT RULES AND ONE OF THEM IS ODD.  The table has to start
; on a dword boundary, which is ordinary, and it must not CROSS a 64K
; boundary, which is not: the engine carries the table's address in a
; register whose low sixteen bits it increments by itself, so a table
; that straddles the line wraps back to its own beginning.  There is
; no way to ask an assembler for that, so twice the room is reserved
; and the half that does not straddle is used.
;
; The address handed to the controller is a PHYSICAL one and this is
; a linear pointer - which is the same number here, because PAGING.INC
; maps every page to itself.  See ata_dmaok, which is where that stops
; being true.
;=====================================================================
ata_prdinit:
        push    eax
        push    edx
        mov     eax,OFFSET ata_prdraw
        add     eax,7
        and     eax,0FFFFFFF8h
        mov     edx,eax
        and     edx,0FFFFh
        add     edx,ATA_PRDMAX * PRD_LEN
        cmp     edx,10000h
        jbe     api_fits
        add     eax,10000h              ; start again on the far side
        and     eax,0FFFF0000h
api_fits:
        mov     [ata_prdaddr],eax
        pop     edx
        pop     eax
        ret

;=====================================================================
; ata_bminit - find the PCI IDE controllers, up to ATA_MAXHOST, and
;              where each one's channels and engine are.
;
; Class 01h subclass 01h is "mass storage, IDE" and BAR4 is where the
; specification puts the engine's registers - eight bytes for the
; primary channel and eight more for the secondary, in one I/O block.
;
; THE PROG-IF BYTE IS THE PART THAT MATTERS.  Bit 0 says the primary
; channel is in native mode and bit 2 says the secondary is, and a
; native-mode channel does not answer at 1F0h or 170h at all: it is
; wherever its BARs put it.  Up to v0.67 this driver probed the legacy
; addresses and nothing else, and a native channel's drives were never
; found.  Now each channel is given a place in ata_ports by
; ata_hostchan, and ata_chost says whose channel each place is.
;
; A SECOND CONTROLLER is the one an add-in card or a second chip on
; the board brings.  Only class 01h/01h is taken: the cards that call
; themselves "other mass storage" or RAID (most Promise, HighPoint and
; SiI ones) have registers of their own beside the standard ones and
; stay with their option ROM, through the BIOS, as before.  Whose
; disk answers for each of 80h to 87h is ata_number's to say.
;=====================================================================
ata_bminit:
        pushad

        ; the channel table: the fixed four stay where they are, the
        ; native slots are empty, and no channel is on a controller
        mov     edi,OFFSET ata_ports + ATA_LEGACY * 4
        xor     eax,eax
        mov     ecx,ATA_MAXHOST * 2
        rep     stosd
        mov     edi,OFFSET ata_chost
        mov     al,0FFh
        mov     ecx,ATA_MAXCHAN
        rep     stosb
        mov     edi,OFFSET ata_hosts
        xor     eax,eax
        mov     ecx,(ATA_MAXHOST * AH_LEN) / 4
        rep     stosd
        mov     dword ptr [ata_nhost],0

        xor     ebp,ebp                         ; EBP = functions passed over
abi_next:
        cmp     dword ptr [ata_nhost],ATA_MAXHOST
        jae     abi_done
        mov     ecx,01010000h                   ; mass storage, IDE, any
        mov     edx,0FFFF0000h                  ; prog-if
        mov     edi,PCT_CLASS
        mov     esi,ebp
        call    pcx_match                       ; -> EBX = its address
        jc      abi_done
        inc     ebp

        mov     edi,[ata_nhost]
        imul    edi,AH_LEN
        add     edi,OFFSET ata_hosts            ; EDI = its entry
        mov     [edi+AH_DEV],ebx
        mov     al,PCIR_VENDOR
        call    pci_read
        mov     [edi+AH_ID],eax
        mov     al,PCIR_CLASS
        call    pci_read
        shr     eax,8
        mov     [edi+AH_PROGIF],al
        mov     al,PCIR_BAR4
        call    pci_read
        test    al,1                            ; it has to be an I/O BAR
        jz      abi_chans
        and     eax,0FFFCh                      ; ...and a real address, or
        mov     [edi+AH_BM],ax                  ; this is 0 and means none

abi_chans:
        xor     ecx,ecx
        xor     edx,edx                         ; EDX = channels it was given
abi_chan:
        call    ata_hostchan
        jc      abi_cnext
        inc     edx
abi_cnext:
        inc     ecx
        cmp     ecx,2
        jb      abi_chan
        or      edx,edx
        jnz     abi_have
        ; NOTHING OF ITS OWN TO DRIVE: both its channels are at the
        ; legacy addresses, and another controller answers there - or
        ; its native ones have no addresses
        mov     ecx,AH_LEN / 4
        xor     eax,eax
        rep     stosd
        jmp     abi_next

abi_have:
        ; a device that has not been told it may master the bus will
        ; sit there with its Start bit set and transfer nothing, and a
        ; native channel nobody turned the I/O decode on for is not there
        mov     al,PCIR_COMMAND
        call    pci_read
        mov     ecx,eax
        or      ecx,PCIC_IOEN
        cmp     word ptr [edi+AH_BM],0
        je      abi_cmd
        or      ecx,PCIC_BUSMASTER
abi_cmd:
        mov     al,PCIR_COMMAND
        call    pci_write
        call    ideh_probe                      ; and whether its timing is
        inc     dword ptr [ata_nhost]           ; one PM-DOS can write
        jmp     abi_next
abi_done:
        popad
        ret

;---------------------------------------------------------------------
; ata_hostchan - EBX = a controller's address, EDI = its entry, ECX =
;                its channel, 0 or 1.  Give that channel a place in
;                the channel table, CF set if it gets none.
;
; IN COMPATIBILITY MODE IT IS AT 1F0h OR 170h, and only one controller
; can be: the first one found keeps the address, which is the board's
; own on every machine where it matters.  IN NATIVE MODE IT IS WHERE
; ITS BARs SAY - BAR0 and BAR1 for the primary, BAR2 and BAR3 for the
; secondary, the control port at the second one plus 2 - and gets one
; of the native slots, the same one every probe.
;---------------------------------------------------------------------
ata_hostchan:
        pushad
        movzx   eax,byte ptr [edi+AH_PROGIF]
        lea     edx,[ecx*2]
        bt      eax,edx
        jc      ahc_native
        cmp     byte ptr [ata_chost+ecx],0FFh
        jne     ahc_none                        ; another controller's
        mov     esi,ecx                         ; ESI = its slot
        jmp     short ahc_mine

ahc_native:
        lea     eax,[edx*4+PCIR_BAR0]
        call    pci_read
        test    al,1
        jz      ahc_none
        and     eax,0FFFCh
        jz      ahc_none
        mov     ebp,eax                         ; EBP = command block
        lea     eax,[edx*4+PCIR_BAR0+4]
        call    pci_read
        test    al,1
        jz      ahc_none
        and     eax,0FFFCh
        jz      ahc_none
        add     eax,2                           ; the control port
        mov     esi,[ata_nhost]
        lea     esi,[esi*2+ecx+ATA_LEGACY]      ; ESI = its slot
        mov     word ptr [ata_ports+esi*4],bp
        mov     word ptr [ata_ports+esi*4+2],ax

ahc_mine:
        mov     eax,[ata_nhost]
        lea     eax,[eax*2+ecx]
        mov     [ata_chost+esi],al
        popad
        clc
        ret
ahc_none:
        popad
        stc
        ret

;=====================================================================
; ata_pickbm - ESI = device.  Which controller is it on, which of that
;              one's drives is it, and where is the engine for its
;              channel?  ATD_HOST, ATD_HDRV and ATD_BM, or zeros.
;=====================================================================
ata_pickbm:
        push    eax
        push    ebx
        push    edx
        mov     word ptr [esi+ATD_BM],0
        mov     dword ptr [esi+ATD_HOST],0
        mov     byte ptr [esi+ATD_HDRV],0
        call    ata_chan                ; EBX = the channel
        movzx   eax,byte ptr [ata_chost+ebx]
        cmp     al,0FFh
        je      pbm_out                 ; on no controller of ours
        mov     edx,eax
        shr     edx,1
        imul    edx,AH_LEN
        add     edx,OFFSET ata_hosts
        mov     [esi+ATD_HOST],edx
        mov     ebx,eax
        and     ebx,1                   ; EBX = which of its channels
        lea     eax,[ebx*2]
        test    byte ptr [esi+ATD_SEL],10h
        jz      pbm_master
        inc     eax
pbm_master:
        mov     [esi+ATD_HDRV],al
        movzx   eax,word ptr [edx+AH_BM]
        or      eax,eax
        jz      pbm_out
        lea     eax,[eax+ebx*8]         ; the secondary's is 8 on
        mov     [esi+ATD_BM],ax
pbm_out:
        pop     edx
        pop     ebx
        pop     eax
        ret

;=====================================================================
; ata_pickdma - ESI = device, ata_idbuf = its IDENTIFY block.  Decide
;               whether this device transfers by bus master, and say
;               so in ATD_FLAGS and ATD_DMA.
;
; A TRANSFER MODE IS TWO SETTINGS THAT HAVE TO AGREE: the drive's,
; which SET FEATURES chooses and which is standardised, and the host
; adapter's timing, which is a chipset register and is not.  Every
; controller spells its timing differently - PIIX one way, VIA
; another, ALi a third.  Telling a drive to run UDMA against timing
; the BIOS programmed for something slower is how a disk returns data
; that is almost right.
;
; WHERE THE HOST IS ONE IDEHOST.INC KNOWS, BOTH ARE WRITTEN, and they
; agree because the same routine set both.  There AUTO is ON (see
; ata_policy): the fastest mode the host, the cable and the drive will
; all carry, whatever the BIOS chose or failed to choose.
;
; ON ANY OTHER HOST AUTO USES THE MODE THAT IS ALREADY SELECTED -
; which the BIOS selected at POST, having programmed its own end to
; match - and if nothing is selected, the transfers stay PIO.  That is
; the only version of "automatic" that cannot be wrong on a chipset
; PM-DOS cannot read.  Up to v0.67 it was AUTO everywhere, because
; IDEHOST.INC wrote the Ultra DMA timing and not the multiword.
;
; IDEDMA=ON and IDEDMA=<mode> issue SET FEATURES on any host, because
; a user who writes one of those has said something deliberate about
; their own machine.  What either may select is ata_limit's to say:
; the host has a fastest mode and the cable has one, and no statement
; in CONFIG.SYS outranks a wire.  On a host PM-DOS cannot time the old
; bargain stands: the drive is told, and the chipset's half is the
; user's.
;
; The drive's own account of itself is in its table entry by now -
; ata_keepid put it there - and not in ata_idbuf, which by the time
; this runs holds whichever device answered last.
;=====================================================================
ata_pickdma:
        push    eax
        mov     byte ptr [esi+ATD_DMA],0
        and     byte ptr [esi+ATD_FLAGS],ATDF_NODMA

        call    ata_policy
        cmp     al,0
        je      apd_out                 ; IDEDMA=OFF
        cmp     word ptr [esi+ATD_BM],0
        je      apd_out                 ; no engine on this channel
        test    byte ptr [esi+ATD_ID],ATI_DMA
        jz      apd_out                 ; the drive does not do DMA

        cmp     al,1
        je      apd_auto
        cmp     al,3
        je      apd_forced

        call    ata_bestmode            ; IDEDMA=ON
        jc      apd_out
        jmp     short apd_limit
apd_forced:
        mov     al,[ata_dmaforce]       ; IDEDMA=<mode>
        call    ata_isudma              ; an Ultra DMA mode is a ceiling, and
        jnc     apd_limit               ; ata_limit finds what is under it
        call    ata_hasmode             ; a multiword one is itself or nothing
        jc      apd_out
        jmp     short apd_limit
apd_auto:
        mov     al,[esi+ATD_CUR]
        or      al,al
        jz      apd_out
apd_limit:
        call    ata_limit
        jc      apd_out
        cmp     al,[esi+ATD_CUR]        ; already there, and whoever put it
        je      apd_take                ; there timed the host for it
        call    ata_newmode
        jc      apd_out
apd_take:
        mov     [esi+ATD_DMA],al
        or      byte ptr [esi+ATD_FLAGS],ATDF_DMA
        cmp     al,[esi+ATD_BIOS]       ; a probe after the one that changed
        je      apd_out                 ; it finds the drive already there,
        or      byte ptr [esi+ATD_ID],ATI_OURS  ; and it is still ours
apd_out:
        pop     eax
        ret

;=====================================================================
; ata_limit - ESI = device, AL = the mode that is wanted.  -> AL = the
;             fastest mode, no faster than that, which the host, the
;             cable and the drive will all carry.  CF set if there is
;             none.
;
; THE HOST FIRST.  One that IDEHOST.INC knows has a fastest mode and
; that is the end of it.  One it does not know has been seen doing
; exactly one thing - whatever the BIOS left selected - so under
; IDEDMA=ON that, or mode 2, is as far as the kernel goes by itself.
; A NAMED mode on a strange host is taken at the user's word, which is
; what naming one has always meant.
;
; AUTO SKIPS THE HOST'S LIMIT, because under AUTO the mode wanted is
; the mode the BIOS selected, and the BIOS knows its own board better
; than a table does.  That is AUTO on a host PM-DOS cannot time; on
; one it can, ata_policy has made it ON before this is asked.
;
; THEN THE CABLE, AND NOBODY SKIPS THAT.  Past mode 2 the edges are
; too fast for forty conductors: the forty extra wires of the other
; cable are grounds, one between every pair of signals, and without
; them a burst arrives with its CRC wrong.  So without them the mode
; is 2.
;
; AND THE DRIVE LAST: the fastest mode it offers that is still under
; all of that.  So a mode named in CONFIG.SYS is a ceiling three times
; over, and IDEDMA=UDMA6 on a drive that stops at 5 is mode 5.
;
; A multiword mode is limited by none of them and goes back as it
; came.
;=====================================================================
ata_limit:
        push    ebx
        push    ecx
        push    edx
        call    ata_isudma
        jc      alm_ok
        movzx   ecx,al
        and     ecx,07h                 ; ECX = the mode, as a number

        call    ata_policy              ; AL = the policy, as it applies here
        cmp     al,1
        je      alm_cable
        cmp     byte ptr [ideh_kind],IH_NONE
        je      alm_stranger
        movzx   edx,byte ptr [ideh_top]
        cmp     edx,IH_NOUDMA
        je      alm_mw
        jmp     short alm_cap
alm_stranger:
        cmp     al,2
        jne     alm_cable
        mov     edx,2
        mov     al,[esi+ATD_BIOS]
        call    ata_isfast
        jc      alm_cap
        movzx   edx,al
        and     edx,07h
alm_cap:
        cmp     ecx,edx
        jbe     alm_cable
        mov     ecx,edx

alm_cable:
        cmp     ecx,2
        jbe     alm_drive
        call    ata_chan
        test    byte ptr [ata_cbl+ebx],ATC_80
        jnz     alm_drive
        mov     ecx,2

alm_drive:
        mov     edx,2
        shl     edx,cl
        dec     edx                     ; every mode up to this one
        movzx   eax,byte ptr [esi+ATD_UOFF]
        and     eax,edx
        jz      alm_mw
        call    ata_topbit
        or      al,40h
        jmp     short alm_ok
alm_mw:
        movzx   eax,byte ptr [esi+ATD_MOFF]
        or      al,al
        jz      alm_none
        call    ata_topbit
        or      al,20h
alm_ok:
        pop     edx
        pop     ecx
        pop     ebx
        clc
        ret
alm_none:
        pop     edx
        pop     ecx
        pop     ebx
        stc
        ret

;=====================================================================
; ata_policy - ESI = device -> AL = IDEDMA='s policy as it applies on
;              that device's host, which is now the selected one: AUTO
;              is ON where IDEHOST.INC writes the whole of the host's
;              timing, Ultra DMA and multiword alike, and is itself
;              anywhere else.  The others are what the line said.
;
; [ata_dmapol] keeps what the line said, because F1h AL=0Ah reports it
; and IDETEST prints it.
;=====================================================================
ata_policy:
        call    ideh_sel                ; ESI's controller, for ata_limit too
        mov     al,[ata_dmapol]
        cmp     al,1
        jne     apo_out
        cmp     byte ptr [ideh_mw],0
        je      apo_out
        mov     al,2
apo_out:
        ret

;=====================================================================
; ata_newmode - ESI = device, AL = a mode.  Put the drive in it, and
;               the host with it if the host is one that can be told.
;               CF set if the drive refused, or if it must not be
;               asked.  AL is preserved.
;
; THE ONE THAT MUST NOT BE ASKED is a drive coming down to mode 2 or
; under, on a host nobody here can retime, which the BIOS timed for a
; mode past 2.  Nothing comes down that far except for the cable's
; sake, and the host would go on strobing its writes at the speed the
; BIOS gave it, down the cable that has just been judged unable to
; carry them.  The caller takes the refusal as "no DMA", and PIO needs
; no timing from anybody.
;
; "The speed the BIOS gave it" is ATD_BIOS and not ATD_CUR, because on
; such a host the timing is still whatever the BIOS wrote, however
; many times the drive has been told otherwise since.
;=====================================================================
ata_newmode:
        push    eax
        push    ebx
        mov     bl,al
        call    ideh_sel                ; this device's controller
        cmp     byte ptr [ideh_kind],IH_NONE
        jne     anm_go
        mov     al,[esi+ATD_BIOS]
        call    ata_isfast
        jc      anm_go
        mov     al,bl
        call    ata_isfast
        jc      anm_bad
anm_go:
        mov     al,bl
        call    ata_setmode
        jc      anm_bad
        mov     [esi+ATD_CUR],bl
        or      byte ptr [esi+ATD_ID],ATI_OURS

        cmp     byte ptr [ideh_kind],IH_NONE
        je      anm_ok
        mov     al,bl
        and     al,0F8h
        cmp     al,40h
        jne     anm_mw
        mov     al,bl
        and     al,07h
        call    ideh_udma
        jmp     short anm_ok
anm_mw:
        mov     al,bl
        and     al,07h
        call    ideh_mwdma
anm_ok:
        pop     ebx
        pop     eax
        clc
        ret
anm_bad:
        pop     ebx
        pop     eax
        stc
        ret

;=====================================================================
; ata_slower - ESI = device.  The drive has just thrown a burst away
;              because its CRC was wrong.  Come down.
;
; A CRC ERROR IS THE WIRE'S FAULT AND NOT THE DISK'S, and it is the
; one error Ultra DMA reports that loses nothing: the burst was
; discarded, not stored.  It is also what a cable verdict that was
; wrong looks like from here - a drive-side detect on a board with no
; capacitor on the pin says 80 to everything.  So a fast mode comes
; down to 2, where any cable will do, and a device already there
; comes off DMA altogether; the caller does the transfer again.
;=====================================================================
ata_slower:
        push    eax
        mov     al,[esi+ATD_DMA]
        call    ata_isfast
        jc      asl_pio
        movzx   eax,byte ptr [esi+ATD_UOFF]
        and     al,07h
        jz      asl_pio
        call    ata_topbit
        or      al,40h
        call    ata_newmode
        jc      asl_pio
        mov     [esi+ATD_DMA],al
        pop     eax
        ret
asl_pio:
        and     byte ptr [esi+ATD_FLAGS],ATDF_NODMA
        mov     byte ptr [esi+ATD_DMA],0
        pop     eax
        ret

;=====================================================================
; ata_cables - what is each channel wired with?  Fills in ata_cbl, a
;              byte a channel: ATC_80 or not, and who said so.
;
; FOUR WITNESSES, IN THE ORDER THEY ARE BELIEVED.
;
;   The user, through IDECABLE=.  Every detection below can be wrong
;   and this is how a machine where it is wrong is put right.
;
;   What the BIOS did.  If it left a drive on this channel in a mode
;   past 2 then it looked at the cable - it is the BIOS's board, and
;   it knows which pin to read - and it was satisfied.
;
;   What the host says, if it is a host with somewhere to say it.
;   That is the BIOS's finding too, left in a register; a host that
;   says 40 is believed over a drive that says 80.
;
;   What the drives say, in IDENTIFY word 93.  A drive can tell by
;   timing how long the detect line takes to rise, but only against a
;   capacitor the board was supposed to fit, so it is asked last.
;   EITHER drive saying 80 will do: on many channels only one of the
;   two gives a usable answer.
;
; And a channel nobody spoke for has forty conductors.
;=====================================================================
ata_cables:
        pushad
        xor     ebx,ebx                 ; EBX = channel
acb_chan:
        mov     dl,ATC_BY_USER
        cmp     byte ptr [ata_cblpol],1
        je      acb_store
        mov     dl,ATC_BY_USER OR ATC_80
        cmp     byte ptr [ata_cblpol],2
        je      acb_store

        mov     esi,ebx
        imul    esi,ATD_LEN * 2
        add     esi,OFFSET ata_devs     ; ESI = the channel's master

        mov     dl,ATC_BY_BIOS OR ATC_80
        mov     al,[esi+ATD_BIOS]
        call    ata_isfast
        jnc     acb_store
        mov     al,[esi+ATD_LEN+ATD_BIOS]
        call    ata_isfast
        jnc     acb_store

        movzx   eax,byte ptr [ata_chost+ebx]
        cmp     al,0FFh                 ; on no controller of ours: only the
        je      acb_drive               ; drives can say
        mov     edi,eax
        shr     edi,1
        imul    edi,AH_LEN
        add     edi,OFFSET ata_hosts
        call    ideh_selh               ; its own controller is asked
        and     al,1                    ; about its own channel
        call    ideh_cable
        mov     dl,ATC_BY_HOST OR ATC_80
        cmp     al,IHC_80
        je      acb_store
        mov     dl,ATC_BY_HOST
        cmp     al,IHC_40
        je      acb_store
acb_drive:

        mov     dl,ATC_BY_DRIVE OR ATC_80
        mov     al,[esi+ATD_ID]
        or      al,[esi+ATD_LEN+ATD_ID]
        test    al,ATI_CBL80
        jnz     acb_store
        xor     dl,dl
acb_store:
        mov     [ata_cbl+ebx],dl
        inc     ebx
        cmp     ebx,ATA_MAXCHAN
        jb      acb_chan
        popad
        ret

;=====================================================================
; ata_keepid - ESI = device, ata_idbuf = its IDENTIFY block.  Write
;              down what choosing a transfer mode is going to need.
;
; WHAT THE BIOS LEFT IS KEPT THE FIRST TIME ONLY, and outside the
; device table, which ata_init blanks.  ata_config probes again every
; time a policy changes, and by the second probe "the mode selected"
; may well be one PM-DOS selected itself - which says nothing about
; the cable, or about what the host was timed for at POST.
;=====================================================================
ata_keepid:
        push    eax
        push    ebx
        xor     eax,eax
        mov     [esi+ATD_UOFF],al
        mov     [esi+ATD_MOFF],al
        mov     [esi+ATD_ID],al

        test    word ptr [ata_idbuf+ATA_ID_CAPS],0100h
        jz      aki_nodma
        or      byte ptr [esi+ATD_ID],ATI_DMA
aki_nodma:
        test    word ptr [ata_idbuf+ATA_ID_VALID],4
        jz      aki_noudma
        mov     al,byte ptr [ata_idbuf+ATA_ID_UDMA]
        and     al,7Fh                  ; modes 0 to 6
        mov     [esi+ATD_UOFF],al
aki_noudma:
        test    word ptr [ata_idbuf+ATA_ID_VALID],2
        jz      aki_nomw
        mov     al,byte ptr [ata_idbuf+ATA_ID_MWDMA]
        and     al,07h
        mov     [esi+ATD_MOFF],al
aki_nomw:
        ; THE FASTEST PIO MODE: word 64 for 3 and 4, and before it the
        ; high byte of word 51, which a drive old enough to need it
        ; filled with 0, 1 or 2.  Anything past 4 there is not a mode
        ; at all, and is taken as the slowest
        mov     al,byte ptr [ata_idbuf+ATA_ID_OLDPIO+1]
        cmp     al,4
        jbe     aki_old
        xor     al,al
aki_old:
        test    word ptr [ata_idbuf+ATA_ID_VALID],2
        jz      aki_pio
        test    byte ptr [ata_idbuf+ATA_ID_PIO],2
        jz      aki_no4
        mov     al,4
        jmp     short aki_pio
aki_no4:
        test    byte ptr [ata_idbuf+ATA_ID_PIO],1
        jz      aki_pio
        cmp     al,3
        jae     aki_pio
        mov     al,3
aki_pio:
        mov     [esi+ATD_PIO],al

        mov     ax,word ptr [ata_idbuf+ATA_ID_CABLE]
        and     ax,0E000h
        cmp     ax,6000h
        jne     aki_nocable
        or      byte ptr [esi+ATD_ID],ATI_CBL80
aki_nocable:
        call    ata_curmode
        mov     [esi+ATD_CUR],al

        call    ata_index               ; EBX = which of the four it is
        cmp     byte ptr [ata_seen+ebx],0
        jne     aki_seen
        mov     byte ptr [ata_seen+ebx],1
        mov     [ata_bios+ebx],al
aki_seen:
        mov     al,[ata_bios+ebx]
        mov     [esi+ATD_BIOS],al

        ; THE NAME, so that a report can say which drive it is talking
        ; about rather than "the one at 170h".  IDENTIFY hands it over
        ; a word at a time with the two bytes of each word the wrong
        ; way round - "eMTA" for "MATE" - which is how the standard
        ; has it and has to be undone here, once.  Both disks and
        ; packet devices come through this routine, so both get one.
        push    ecx
        push    edx
        push    edi
        lea     edi,[esi+ATD_MODEL]
        mov     ebx,OFFSET ata_idbuf + ATA_ID_MODEL
        mov     ecx,ATA_MODEL_LEN / 2
aki_model:
        mov     dx,[ebx]
        mov     [edi],dh
        mov     [edi+1],dl
        add     ebx,2
        add     edi,2
        loop    aki_model

        ; SPINNING OR SOLID STATE, for blk_medium.  After the loop above
        ; because the test wants the model in reading order
        mov     ebx,OFFSET ata_idbuf
        push    esi
        add     esi,ATD_MODEL
        call    ata_medium
        pop     esi
        mov     [esi+ATD_MEDIUM],al
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        ret

;=====================================================================
; ata_medium - EBX -> a disk's IDENTIFY block, ESI -> its model in
;              reading order, ATA_MODEL_LEN bytes -> AL = DSKF_SOLID,
;              DSKF_SPINS, or 0 when the disk does not say.  The rest of
;              EAX is lost; everything else is kept.  AHCI.INC uses it
;              too.
;
; WORD 217 IS THE ANSWER WHEN THERE IS ONE: 1 for no rotation, 0401h to
; FFFEh for revolutions a minute.  It is believed only from a drive that
; claims ATA-7 or later in word 80.  The word was reserved before that,
; and an old drive may hold anything in it.
;
; A DRIVE WITH NO RATE CAN STILL BE KNOWN FOR FLASH.  A CompactFlash card
; says so in word 0 or in word 83 bit 2, and IDE flash disks from before
; word 217 tend to say so in the model name.  None of these overrules a
; rate.  Anything else is 0, which is what every older hard disk gives.
;=====================================================================
ata_medium:
        push    ecx
        mov     ax,word ptr [ebx+ATA_ID_MAJOR]
        cmp     ax,0FFFFh
        je      amed_norate
        test    ax,7F80h                ; ATA-7 and up
        jz      amed_norate
        movzx   eax,word ptr [ebx+ATA_ID_ROTATE]
        cmp     eax,1
        je      amed_solid
        cmp     eax,0401h
        jb      amed_norate
        cmp     eax,0FFFEh
        ja      amed_norate
        mov     al,DSKF_SPINS
        jmp     short amed_out

amed_norate:
        mov     ax,word ptr [ebx+ATA_ID_CONFIG]
        cmp     ax,848Ah
        je      amed_solid
        cmp     ax,844Ah
        je      amed_solid
        mov     ax,word ptr [ebx+ATA_ID_CMDSET]
        and     ax,0C004h               ; bits 15-14 = 01: the word is in use
        cmp     ax,4004h
        je      amed_solid

        ; "SSD" or "FLASH" anywhere in the name, in either case.  Clearing
        ; bit 5 leaves each of these letters matching only itself
        xor     ecx,ecx
amed_name:
        mov     ax,word ptr [esi+ecx]
        and     ax,0DFDFh
        cmp     ax,5353h                ; "SS"
        jne     amed_flash
        mov     al,[esi+ecx+2]
        and     al,0DFh
        cmp     al,'D'
        je      amed_solid
amed_flash:
        cmp     ecx,ATA_MODEL_LEN - 5
        ja      amed_next
        mov     eax,dword ptr [esi+ecx]
        and     eax,0DFDFDFDFh
        cmp     eax,53414C46h           ; "FLAS"
        jne     amed_next
        mov     al,[esi+ecx+4]
        and     al,0DFh
        cmp     al,'H'
        je      amed_solid
amed_next:
        inc     ecx
        cmp     ecx,ATA_MODEL_LEN - 3
        jbe     amed_name
        xor     al,al
        jmp     short amed_out

amed_solid:
        mov     al,DSKF_SOLID
amed_out:
        pop     ecx
        ret

;=====================================================================
; ata_index - ESI = device -> EBX = its place in the table, 0 to 7.
; ata_chan  - ESI = device -> EBX = its channel, 0 to 3.
;=====================================================================
ata_index:
        push    eax
        push    ecx
        push    edx
        mov     eax,esi
        sub     eax,OFFSET ata_devs
        xor     edx,edx
        mov     ecx,ATD_LEN
        div     ecx
        mov     ebx,eax
        pop     edx
        pop     ecx
        pop     eax
        ret

ata_chan:
        call    ata_index
        shr     ebx,1
        ret

;=====================================================================
; ata_isudma - AL = a mode byte.  CF clear if it is an Ultra DMA mode.
; ata_isfast - ...and one past 2, which needs the cable.
;              AL is preserved by both.
;=====================================================================
ata_isudma:
        push    eax
        and     al,0F8h
        cmp     al,40h
        pop     eax
        je      aiu_yes
        stc
        ret
aiu_yes:
        clc
        ret

ata_isfast:
        push    eax
        mov     ah,al
        and     ax,0F807h
        cmp     ah,40h
        jne     aif_no
        cmp     al,3
        jb      aif_no
        pop     eax
        clc
        ret
aif_no:
        pop     eax
        stc
        ret

;=====================================================================
; ata_curmode - AL = the DMA mode ata_idbuf says is selected, or 0 for
;               none.  UDMA first: a drive with both selected is
;               answering about two different things and the faster
;               one wins.
;=====================================================================
ata_curmode:
        test    word ptr [ata_idbuf+ATA_ID_VALID],4
        jz      acm_mw
        movzx   eax,byte ptr [ata_idbuf+ATA_ID_UDMA+1]
        and     al,7Fh
        jz      acm_mw
        call    ata_topbit
        or      al,40h
        ret
acm_mw:
        test    word ptr [ata_idbuf+ATA_ID_VALID],2
        jz      acm_none
        movzx   eax,byte ptr [ata_idbuf+ATA_ID_MWDMA+1]
        and     al,07h
        jz      acm_none
        call    ata_topbit
        or      al,20h
        ret
acm_none:
        xor     eax,eax
        ret

;=====================================================================
; ata_bestmode - ESI = device.  AL = the fastest mode the drive
;                OFFERS, which is for ata_limit to bring down to one
;                the machine can carry.  CF set if it offers none.
;=====================================================================
ata_bestmode:
        movzx   eax,byte ptr [esi+ATD_UOFF]
        or      al,al
        jz      abm_mw
        call    ata_topbit
        or      al,40h
        clc
        ret
abm_mw:
        movzx   eax,byte ptr [esi+ATD_MOFF]
        or      al,al
        jz      abm_none
        call    ata_topbit
        or      al,20h
        clc
        ret
abm_none:
        stc
        ret

;=====================================================================
; ata_hasmode - ESI = device, AL = a mode byte.  CF clear if the drive
;               says it can do that one.  AL is preserved.
;=====================================================================
ata_hasmode:
        push    ecx
        push    edx
        mov     ah,al
        and     ah,0F8h                 ; 40h = UDMA, 20h = multiword
        mov     cl,al
        and     cl,07h
        mov     dl,1
        shl     dl,cl                   ; DL = the bit that would say so
        cmp     ah,40h
        jne     ahm_mw
        test    byte ptr [esi+ATD_UOFF],dl
        jz      ahm_no
        jmp     short ahm_yes
ahm_mw:
        cmp     ah,20h
        jne     ahm_no
        test    byte ptr [esi+ATD_MOFF],dl
        jz      ahm_no
ahm_yes:
        pop     edx
        pop     ecx
        clc
        ret
ahm_no:
        pop     edx
        pop     ecx
        stc
        ret

;=====================================================================
; ata_topbit - AL = a byte with at least one bit set.
;              -> EAX = the index of the highest one.
;=====================================================================
ata_topbit:
        push    ecx
        movzx   ecx,al
        mov     eax,7
atb_lp:
        bt      ecx,eax
        jc      atb_done
        dec     eax
        jns     atb_lp
        xor     eax,eax
atb_done:
        pop     ecx
        ret

;=====================================================================
; ata_setmode - ESI = device, AL = mode byte.  SET FEATURES it.
;               CF set if the drive refused.
;=====================================================================
ata_setmode:
        push    eax
        push    ebx
        push    edx
        mov     bl,al
        movzx   edx,word ptr [esi+ATD_BASE]
        call    ata_select
        jc      asm_bad

        push    edx
        add     edx,ATA_FEATURES
        mov     al,ATA_FEAT_XFER
        out     dx,al
        inc     edx                      ; the mode goes in the sector count
        mov     al,bl
        out     dx,al
        pop     edx

        mov     al,ATA_CMD_SETFEAT
        call    ata_cmdout
        call    ata_waitbsy
        jc      asm_bad

        push    edx
        add     edx,ATA_STATUS
        in      al,dx
        pop     edx
        test    al,ATA_ST_ERR OR ATA_ST_DF
        jnz     asm_bad

        pop     edx
        pop     ebx
        pop     eax
        clc
        ret
asm_bad:
        pop     edx
        pop     ebx
        pop     eax
        stc
        ret

;=====================================================================
; ata_pick32 - ESI = device.  Is the data port read a dword at a time?
;
; Under AUTO what is decided here is only who is a CANDIDATE, and
; every disk is one but a CMD640's.  ata_prove32 is the measurement,
; and has the last word: a host adapter that cannot latch two words
; does not report an error, it returns half the data, and the proof
; is what sees that.  The file header says why nothing else is asked.
;
; NOT ON A CMD640, THE PCI ONE.  Linux never moves a doubleword to or
; from a CMD640 drive whose read-ahead is off (cmd640.c: turning the
; "prefetch" off takes 32-bit I/O away with it), and a Windows that
; starts with LRGDISK.386 has the read-ahead off for every drive.
; That is written into the chip, where it stays after Windows has gone
; and this kernel has the disk again - proved at boot, before the
; change.  So AUTO leaves a CMD640's disks at sixteen bits, which is
; what LRGDISK has always done with them.  The VESA local bus CMD640
; is not in configuration space and is not found here: Linux looks
; for it only when told to, through ports of its own and a register
; the specification does not have.  It is proved like any other host.
;
; IDE32=ON is not second-guessed, on a CMD640 either: the user who
; wrote it is the one who knows.
;=====================================================================
ata_pick32:
        and     byte ptr [esi+ATD_FLAGS],ATDF_NO32
        cmp     byte ptr [ata_32pol],0
        je      p32_out                 ; IDE32=OFF
        cmp     byte ptr [ata_32pol],2
        je      p32_yes                 ; IDE32=ON
        push    eax                     ; AUTO: every disk...
        mov     eax,[esi+ATD_HOST]
        or      eax,eax
        jz      p32_any                 ; (no PCI controller owns this one)
        cmp     dword ptr [eax+AH_ID],CMD640_ID
        jne     p32_any
        pop     eax                     ; ...but a CMD640's
        ret
p32_any:
        pop     eax
p32_yes:
        or      byte ptr [esi+ATD_FLAGS],ATDF_PIO32
p32_out:
        ret

;=====================================================================
; ata_prove32 - ESI = device, ata_idbuf = its IDENTIFY block as it came
;               a word at a time.  Under IDE32=AUTO, ask for the block
;               again, take it a doubleword at a time, and keep
;               ATDF_PIO32 only if the two are the same 512 bytes.
;
; ata_pick32 SAYS THERE IS NO WAY TO MEASURE THIS, AND THERE IS.  What
; cannot be measured is a transfer nobody has another copy of.  The
; IDENTIFY block is one the probe has just read the narrow way, which
; every host can do, and the drive will hand it over as often as it is
; asked.
;
; WORD 48 IS THE DRIVE'S ACCOUNT OF ITSELF AND THE QUESTION IS ABOUT
; THE HOST.  A drive that says it does doubleword I/O says so on an ISA
; card as well, where a doubleword read of 1F0h is two word reads - of
; 1F0h and of 1F2h.  Every other word of the sector is then the sector
; count register, no error is reported, and the first thing read that
; way is the partition table: the machine comes up with no C: and
; nothing on the screen to say why.  A real machine did.
;
; A host that halved the block leaves the drive holding the other
; half out, so what is left is taken and thrown away; the next command
; would otherwise be written to a drive still waiting to be read.
;
; IDE32=ON is not measured.  It is an instruction, and the user who
; wrote it is the one who knows.
;=====================================================================
ata_prove32:
        push    eax
        push    ecx
        push    edx
        push    edi
        test    byte ptr [esi+ATD_FLAGS],ATDF_PIO32
        jz      p3v_out
        cmp     byte ptr [ata_32pol],1
        jne     p3v_out
IFDEF IDE32_TRUST
        jmp     p3v_out                 ; and is believed: see BUILD.CMD
ENDIF

        movzx   edx,word ptr [esi+ATD_BASE]
        call    ata_select
        jc      p3v_no
        mov     al,ATA_CMD_IDENT
        call    ata_cmdout
        call    ata_waitdrq
        jc      p3v_no

        push    edx
        add     edx,ATA_DATA
        mov     edi,OFFSET ata_id32
        mov     ecx,128
        PIO_MOVE insd
        pop     edx
        call    ata_delay

        mov     ecx,256                 ; no block has more words in it
p3v_drain:
        push    edx
        add     edx,ATA_STATUS
        in      al,dx
        pop     edx
        test    al,ATA_ST_BSY
        jnz     p3v_next
        test    al,ATA_ST_DRQ
        jz      p3v_cmp
        mov     byte ptr [ata_id32],0FFh        ; it had more to give: that
        mov     byte ptr [ata_id32+1],0FFh      ; is a no whatever arrived,
        push    edx                             ; and word 0 is never FFFFh
        add     edx,ATA_DATA
        in      ax,dx
        pop     edx
p3v_next:
        dec     ecx
        jnz     p3v_drain

p3v_cmp:
        push    esi
        mov     esi,OFFSET ata_idbuf
        mov     edi,OFFSET ata_id32
        mov     ecx,128
        repe    cmpsd
        pop     esi
        je      p3v_out
p3v_no:
        and     byte ptr [esi+ATD_FLAGS],ATDF_NO32
        or      byte ptr [esi+ATD_ID],ATI_NO32  ; and IDETEST says so
p3v_out:
        pop     edi
        pop     edx
        pop     ecx
        pop     eax
        ret

;=====================================================================
; ata_dmaok - CF clear if [ata_buf] for [ata_chunk] sectors is memory
;             a bus master may be pointed at.
;
; THE IDENTITY MAP IS WHY THIS IS FOUR COMPARISONS.  PAGING.INC maps
; every page to itself, so a linear address IS a physical one and the
; kernel's own pointers can go on the bus - with two exceptions, both
; below 1MB and both deliberate.  The sixteen pages from 100000h are
; what the A20 gate aliases down to zero, so an address in there means
; one of two different physical places depending on a switch.  And
; whatever UMB.INC and EMS.INC have pointed at upper memory means, by
; definition, somewhere other than itself.
;
; Everything below A0000h is itself and always has been; everything
; from DOS_BASE up is itself and always will be.  The band between
; them is the one place in the machine where our own pointer is not
; the device's, and a transfer aimed there goes by PIO - which needs
; no physical address at all, because the processor is the one doing
; the moving.
;
; The word alignment is the descriptor format's rule rather than
; ours: a PRD address with bit 0 set is not representable.
;=====================================================================
ata_dmaok:
        push    eax
        push    edx
        mov     eax,[ata_buf]
        test    al,1
        jnz     adk_no
        mov     edx,[ata_chunk]
        shl     edx,9
        add     edx,eax                 ; EDX = one past the last byte
        jc      adk_no
        cmp     edx,0A0000h
        jbe     adk_yes
        cmp     eax,DOS_BASE
        jb      adk_no
adk_yes:
        pop     edx
        pop     eax
        clc
        ret
adk_no:
        pop     edx
        pop     eax
        stc
        ret

;=====================================================================
; ata_prdbuild - describe [ata_buf] for [ata_chunk] sectors as a list
;                of physical regions.  CF set if it will not fit.
;
; A region may not cross a 64K boundary - the same wrap that decides
; where the table itself lives - so the buffer is cut at every one it
; spans.  A length of zero in an entry means 65536, which is why the
; count is stored as a word and the full 64K case needs no special
; handling: it stores as zero by arithmetic.
;=====================================================================
ata_prdbuild:
        push    eax
        push    ebx
        push    ecx
        push    edx
        push    edi
        mov     edi,[ata_prdaddr]
        mov     ebx,[ata_buf]           ; EBX = where we have got to
        mov     ecx,[ata_chunk]
        shl     ecx,9                   ; ECX = bytes still to describe
        xor     edx,edx                 ; EDX = entries used
apr_lp:
        cmp     edx,ATA_PRDMAX
        jae     apr_full
        mov     eax,ebx
        and     eax,0FFFFh
        neg     eax
        add     eax,10000h              ; EAX = bytes to the next boundary
        cmp     eax,ecx
        jbe     apr_take
        mov     eax,ecx
apr_take:
        mov     [edi+PRD_ADDR],ebx
        mov     [edi+PRD_COUNT],ax
        mov     word ptr [edi+PRD_COUNT+2],0
        add     ebx,eax
        sub     ecx,eax
        add     edi,PRD_LEN
        inc     edx
        or      ecx,ecx
        jnz     apr_lp
        or      word ptr [edi-PRD_LEN+PRD_COUNT+2],PRD_EOT
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        clc
        ret
apr_full:
        pop     edi
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        stc
        ret

;=====================================================================
; ata_dmaprep - ESI = device.  Point the engine at the table and set
;               the direction, before the command goes to the drive.
;
; The order the specification gives is: table, direction, clear the
; latched bits, issue the ATA command, and only then Start.  It reads
; like ceremony and is not - the engine begins moving data the moment
; the drive asserts DMARQ, so Start must not be set until there is a
; command for the drive to be executing.
;=====================================================================
ata_dmaprep:
        push    eax
        push    edx
        movzx   edx,word ptr [esi+ATD_BM]

        xor     al,al                   ; stop whatever it thinks it is
        out     dx,al                   ; doing

        add     edx,BM_STATUS
        in      al,dx
        or      al,BM_ST_IRQ OR BM_ST_ERR
        out     dx,al                   ; both are write-one-to-clear

        movzx   edx,word ptr [esi+ATD_BM]
        add     edx,BM_PRDT
        mov     eax,[ata_prdaddr]
        out     dx,eax

        movzx   edx,word ptr [esi+ATD_BM]
        mov     al,BM_CM_READ           ; the engine WRITES to memory
        cmp     byte ptr [ata_dir],0
        je      adp_dir
        xor     al,al
adp_dir:
        out     dx,al
        pop     edx
        pop     eax
        ret

;=====================================================================
; ata_dmarun - ESI = device.  Start the engine and wait for it.
;              CF set on failure, and [ata_bmbad] says whose fault it
;              was.
;
; WITH nIEN SET THE INTERRUPT BIT NEVER ARRIVES, so the thing waited
; on is the ACTIVE bit going down, which happens when the last
; descriptor is exhausted.  That is the same event and needs no
; interrupt controller behind it - which is the point, because this
; driver has no IRQ 14 handler and the slave PIC is masked.
;
; A drive that fails part way through never exhausts the table, so
; the wait ends in a timeout rather than a clean stop; that is why
; the drive's own status is read afterwards either way.  An error the
; DRIVE reports is an ordinary bad sector and is passed up.  An error
; the ENGINE reports, or a stop that never came with the drive
; perfectly happy, is a bus-master fault - and a bus master that has
; got a transfer wrong once is not trusted with the retry.
;=====================================================================
ata_dmarun:
        push    eax
        push    ebx
        push    ecx
        push    edx
        mov     byte ptr [ata_bmbad],0
        movzx   ebx,word ptr [esi+ATD_BM]

        mov     edx,ebx
        in      al,dx
        or      al,BM_CM_START
        out     dx,al

        mov     ecx,ATA_SPIN
        lea     edx,[ebx+BM_STATUS]
adr_wait:
        in      al,dx
        test    al,BM_ST_ERR
        jnz     adr_stop
        test    al,BM_ST_ACTIVE
        jz      adr_stop
        IO_WINDOW adr_shut
        dec     ecx
        jnz     adr_wait
adr_stop:
        mov     edx,ebx                 ; stop the engine whatever happened
        xor     al,al
        out     dx,al
        lea     edx,[ebx+BM_STATUS]
        in      al,dx
        mov     [ata_bmst],al           ; the engine's account of it, kept
                                        ; somewhere that is not half of the
                                        ; port number we are still using
        or      al,BM_ST_IRQ OR BM_ST_ERR
        out     dx,al

        movzx   edx,word ptr [esi+ATD_BASE]
        call    ata_waitbsy
        jc      adr_bmfault             ; a drive that never came back is
                                        ; not evidence against itself, but
                                        ; there is nothing else to blame
        call    ata_stok                ; ERR or DF: the drive's own error
        jc      adr_drvfault

        test    byte ptr [ata_bmst],BM_ST_ERR
        jnz     adr_bmfault
        test    byte ptr [ata_bmst],BM_ST_ACTIVE    ; still going, drive idle
        jnz     adr_bmfault

        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        clc
        ret
adr_bmfault:
        mov     byte ptr [ata_bmbad],1
adr_drvfault:
        pop     edx
        pop     ecx
        pop     ebx
        pop     eax
        stc
        ret

;=====================================================================
; ata_config - IOS_ATACFG.  AL = 0 sets the DMA policy from AH (with
;              the mode byte in BL when AH = 3), AL = 1 sets the
;              32-bit PIO policy from AH, AL = 2 says what the cables
;              are: AH = 0 find out, 1 forty conductors, 2 eighty.
;
; IT RE-RUNS THE WHOLE PROBE, and that is deliberate rather than
; lazy.  A policy does not change any fact about a device; it changes
; what the facts MEAN, and every one of those facts is in an IDENTIFY
; block that was overwritten three devices ago.  Asking again is the
; only honest way to apply it, the probe is idempotent, and the one
; caller is a CONFIG.SYS line read before any program exists.
;=====================================================================
ata_config:
        push    eax
        or      al,al
        jnz     acf_p32
        mov     [ata_dmapol],ah
        mov     [ata_dmaforce],bl
        jmp     short acf_redo
acf_p32:
        cmp     al,1
        jne     acf_cable
        mov     [ata_32pol],ah
        jmp     short acf_redo
acf_cable:
        cmp     al,2
        jne     acf_out
        mov     [ata_cblpol],ah
acf_redo:
        call    ata_init
acf_out:
        pop     eax
        ret

;=====================================================================
; ata_info - IOS_ATAINFO.  AL = device index, or FFh for the first
;            controller, FEh for the second.
;
;   a device:     EAX = ATDF_* flags, with the ATI_* byte above them,
;                 its channel's ATC_* cable byte above that and the
;                 Ultra DMA modes the drive offers on top
;                 EBX = its engine's base port
;                 ECX = the transfer mode in force, and in the next
;                 byte the mode the BIOS left it in, in the third the
;                 BIOS number it answers for (0 for none) and on top
;                 which controller it is on, 1 or 2 (0 for none)
;                 EDX = sectors
;   a controller: EAX = disks found, EBX = PCI vendor:device (0 when
;                 there is no such controller),
;                 ECX = the engine's base, EDX = the prog-if byte,
;                 bits 8-11 which host it is (IH_*, 0 = not one whose
;                 timing PM-DOS writes), bits 12-15 that host's
;                 fastest Ultra DMA mode or 0Fh for none,
;                 bit 16 PCI answered, bit 17 an engine was found,
;                 bits 18-19 the cable policy, bit 20 that host's
;                 multiword timing is written too (and so AUTO is ON),
;                 bits 24-27 the DMA policy, 28-31 the 32-bit one
;
; It exists because the report has to come from inside the kernel:
; MEM and a test program run at ring 3 out of a slot with no I/O
; privilege, so a native program cannot look at a controller even to
; describe it.  Same argument as F1h AL=9 makes for expanded memory.
;=====================================================================
;=====================================================================
; ata_model - IOS_ATAMODEL.  AL = device index, EDI -> ATA_MODEL_LEN
;             bytes.  CF if there is no such index.  A slot nothing
;             answered in is blank, because ata_init blanks the table
;             and nothing has written a name into it.  All kept.
;=====================================================================
ata_model:
        push    eax
        push    ecx
        push    esi
        push    edi
        movzx   esi,al
        cmp     esi,ATA_MAXDEV
        jae     amd_bad
        imul    esi,ATD_LEN
        add     esi,OFFSET ata_devs + ATD_MODEL
        mov     ecx,ATA_MODEL_LEN / 4
        rep     movsd
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        clc
        ret
amd_bad:
        pop     edi
        pop     esi
        pop     ecx
        pop     eax
        stc
        ret

ata_info:
        cmp     al,0FEh
        jae     ain_whole
        movzx   ebx,al
        cmp     ebx,ATA_MAXDEV
        jae     ain_bad
        imul    ebx,ATD_LEN
        add     ebx,OFFSET ata_devs

        ; does the host say what the drive says?  Asked now and not
        ; remembered, so that the answer is about the registers
        and     byte ptr [ebx+ATD_ID],0FFh - ATI_AGREES
        push    esi
        mov     esi,ebx
        mov     al,[ebx+ATD_DMA]
        call    ideh_agrees
        jc      ain_differ
        or      byte ptr [ebx+ATD_ID],ATI_AGREES
ain_differ:
        push    ebx
        call    ata_chan
        movzx   ecx,byte ptr [ata_cbl+ebx]
        pop     ebx
        pop     esi

        movzx   eax,byte ptr [ebx+ATD_UOFF]
        shl     eax,8
        or      eax,ecx                 ; the cable
        shl     eax,8
        mov     al,[ebx+ATD_ID]
        shl     eax,8
        mov     al,[ebx+ATD_FLAGS]
        mov     ecx,[ebx+ATD_HOST]      ; which controller, counting from 1
        or      ecx,ecx
        jz      ain_nohost
        sub     ecx,OFFSET ata_hosts - AH_LEN
        shr     ecx,4                   ; AH_LEN is 16
ain_nohost:
        shl     ecx,8
        mov     cl,[ebx+ATD_NUM]
        shl     ecx,8
        mov     cl,[ebx+ATD_BIOS]
        shl     ecx,8
        mov     cl,[ebx+ATD_DMA]
        mov     edx,[ebx+ATD_TOTAL]
        movzx   ebx,word ptr [ebx+ATD_BM]
        ret
ain_bad:
        xor     eax,eax
        xor     ebx,ebx
        xor     ecx,ecx
        xor     edx,edx
        ret
ain_whole:
        push    edi
        mov     edi,OFFSET ata_hosts
        cmp     al,0FFh
        je      ain_host
        add     edi,AH_LEN              ; FEh: the second one
ain_host:
        push    edi                     ; its kind and top, below: an empty
        cmp     dword ptr [edi+AH_ID],0 ; entry is no controller, and says
        jne     ain_sel                 ; "none" as v0.67 did, not mode 0
        xor     edi,edi
ain_sel:
        call    ideh_selh
        pop     edi
        mov     ebx,[edi+AH_ID]         ; 0 if there is no such controller
        movzx   ecx,word ptr [edi+AH_BM]
        movzx   edx,byte ptr [edi+AH_PROGIF]
        cmp     byte ptr [pci_ok],0
        je      ain_nopci
        or      edx,00010000h
ain_nopci:
        or      ecx,ecx
        jz      ain_nobm
        or      edx,00020000h
ain_nobm:
        pop     edi
        movzx   eax,byte ptr [ideh_kind]
        shl     eax,8
        or      edx,eax
        movzx   eax,byte ptr [ideh_top]
        shl     eax,12
        or      edx,eax
        movzx   eax,byte ptr [ata_cblpol]
        shl     eax,18
        or      edx,eax
        movzx   eax,byte ptr [ideh_mw]
        shl     eax,20
        or      edx,eax
        movzx   eax,byte ptr [ata_dmapol]
        shl     eax,24
        or      edx,eax
        movzx   eax,byte ptr [ata_32pol]
        shl     eax,28
        or      edx,eax
        mov     eax,[ata_count]
        ret

;=====================================================================
; ata_cmd28 / ata_cmd48 - AL = the command byte for this transfer.
;
; Four commands where there were two, and the choice is made in one
; place because it is made from the same two flags each time: which
; way the data is going, and who is going to move it.
;=====================================================================
ata_cmd28:
        cmp     byte ptr [ata_usedma],0
        jne     ac28_dma
        mov     al,ATA_CMD_READ28
        cmp     byte ptr [ata_dir],0
        je      ac28_out
        mov     al,ATA_CMD_WRITE28
        ret
ac28_dma:
        mov     al,ATA_CMD_RDDMA
        cmp     byte ptr [ata_dir],0
        je      ac28_out
        mov     al,ATA_CMD_WRDMA
ac28_out:
        ret

ata_cmd48:
        cmp     byte ptr [ata_usedma],0
        jne     ac48_dma
        mov     al,ATA_CMD_READ48
        cmp     byte ptr [ata_dir],0
        je      ac48_out
        mov     al,ATA_CMD_WRITE48
        ret
ac48_dma:
        mov     al,ATA_CMD_RDDMA48
        cmp     byte ptr [ata_dir],0
        je      ac48_out
        mov     al,ATA_CMD_WRDMA48
ac48_out:
        ret

;=====================================================================
; ata_rw - the transfer itself.
;
;   ESI = device entry   [ata_lba] = starting LBA
;   [ata_count] sectors  [ata_buf] = flat buffer
;   [ata_dir] selects the direction
;
; CF set on error.  One command per run of up to 256 sectors (LBA28)
; or 65536 (LBA48); the caller's request is split to fit.
;=====================================================================
ata_rw:
        pushad

arw_more:
        mov     ecx,[ata_nsec]
        or      ecx,ecx
        jz      arw_done

        ; how many sectors can one command carry?
        mov     eax,256
        test    byte ptr [esi+ATD_FLAGS],ATDF_LBA48
        jz      arw_cap
        mov     eax,65536
arw_cap:
        cmp     ecx,eax
        jbe     arw_have
        mov     ecx,eax
arw_have:
        mov     [ata_chunk],ecx

        ; can this chunk go by bus master?  The question is asked per
        ; chunk rather than per device because the answer depends on
        ; WHERE the buffer is, and that changes call by call
        mov     byte ptr [ata_usedma],0
        test    byte ptr [esi+ATD_FLAGS],ATDF_DMA
        jz      arw_pio32
        cmp     ecx,ATA_DMAMAX
        jbe     arw_dmacap
        mov     ecx,ATA_DMAMAX
        mov     [ata_chunk],ecx
arw_dmacap:
        call    ata_dmaok
        jc      arw_pio32
        call    ata_prdbuild
        jc      arw_pio32
        mov     byte ptr [ata_usedma],1
arw_pio32:
        mov     byte ptr [ata_p32],0
        test    byte ptr [esi+ATD_FLAGS],ATDF_PIO32
        jz      arw_wide
        mov     byte ptr [ata_p32],1
arw_wide:

        movzx   edx,word ptr [esi+ATD_BASE]
        call    ata_select
        jc      arw_fail

        test    byte ptr [esi+ATD_FLAGS],ATDF_LBA
        jz      arw_chs

        ; LBA48 whenever the drive supports it and the address needs it
        mov     eax,[ata_lba]
        test    byte ptr [esi+ATD_FLAGS],ATDF_LBA48
        jz      arw_lba28
        cmp     eax,0FFFFFFFh
        ja      arw_lba48
        cmp     dword ptr [ata_chunk],256
        ja      arw_lba48
        jmp     short arw_lba28

;--- CHS: LBA / spt -> track and sector, track / heads -> cyl and head
arw_chs:
        push    edx
        mov     eax,[ata_lba]
        xor     edx,edx
        movzx   ecx,word ptr [esi+ATD_SPT]
        div     ecx                     ; EAX = track, EDX = sector - 1
        inc     dl
        mov     bl,dl                   ; BL = sector number
        xor     edx,edx
        movzx   ecx,word ptr [esi+ATD_HEADS]
        div     ecx                     ; EAX = cylinder, EDX = head
        mov     bh,dl                   ; BH = head
        mov     ecx,eax                 ; CX = cylinder, out of AL's way
        pop     edx

        push    edx
        mov     al,[esi+ATD_SEL]
        or      al,0A0h                 ; CHS mode, device select
        or      al,bh                   ; head in the low nibble
        add     edx,ATA_DEVSEL
        out     dx,al
        pop     edx

        push    edx
        add     edx,ATA_SECCNT
        mov     eax,[ata_chunk]
        out     dx,al                   ; 256 is encoded as 0
        inc     edx
        mov     al,bl
        out     dx,al                   ; sector number
        inc     edx
        mov     al,cl
        out     dx,al                   ; cylinder 7:0
        inc     edx
        mov     al,ch
        out     dx,al                   ; cylinder 15:8
        pop     edx

        call    ata_cmd28
        jmp     arw_issue

;--- LBA28 -----------------------------------------------------------
arw_lba28:
        push    edx
        mov     eax,[ata_lba]
        shr     eax,24
        and     al,0Fh
        or      al,[esi+ATD_SEL]
        or      al,0E0h                 ; LBA mode, device select
        add     edx,ATA_DEVSEL
        out     dx,al
        pop     edx

        push    edx
        add     edx,ATA_SECCNT
        mov     eax,[ata_chunk]         ; 256 is encoded as 0
        out     dx,al
        inc     edx
        mov     eax,[ata_lba]
        out     dx,al                   ; LBA 7:0
        inc     edx
        shr     eax,8
        out     dx,al                   ; LBA 15:8
        inc     edx
        shr     eax,8
        out     dx,al                   ; LBA 23:16
        pop     edx

        call    ata_cmd28
        jmp     arw_issue

;--- LBA48 -----------------------------------------------------------
arw_lba48:
        push    edx
        mov     al,[esi+ATD_SEL]
        or      al,40h                  ; LBA mode, device select
        add     edx,ATA_DEVSEL
        out     dx,al
        pop     edx

        ; the high bytes go first, then the low ones land on top of them
        push    edx
        add     edx,ATA_SECCNT
        mov     eax,[ata_chunk]
        shr     eax,8
        out     dx,al                   ; count 15:8
        inc     edx
        mov     eax,[ata_lba]
        shr     eax,24
        out     dx,al                   ; LBA 31:24
        inc     edx
        xor     al,al                   ; LBAs are held in 32 bits here,
        out     dx,al                   ; so 47:32 are always zero
        inc     edx
        out     dx,al
        pop     edx

        push    edx
        add     edx,ATA_SECCNT
        mov     eax,[ata_chunk]
        out     dx,al                   ; count 7:0
        inc     edx
        mov     eax,[ata_lba]
        out     dx,al                   ; LBA 7:0
        inc     edx
        shr     eax,8
        out     dx,al                   ; LBA 15:8
        inc     edx
        shr     eax,8
        out     dx,al                   ; LBA 23:16
        pop     edx

        call    ata_cmd48

;--- issue it, and then move the data --------------------------------
;
; The engine is armed BEFORE the command and started AFTER it: see
; ata_dmaprep, which is where the order is argued.
arw_issue:
        cmp     byte ptr [ata_usedma],0
        je      arw_nodmaprep
        call    ata_dmaprep             ; AL is the command byte and this
arw_nodmaprep:                          ; routine keeps it
        call    ata_cmdout
IFDEF ATA_DEBUG
        cmp     byte ptr [ata_dbgon],0
        je      arw_nodbg
        push    eax
        push    edx
        add     edx,ATA_STATUS           ; what did the drive make of it?
        in      al,dx
        mov     ah,al
        sub     edx,ATA_STATUS - ATA_ERROR
        in      al,dx
        call    ata_hex16
        pop     edx
        pop     eax
arw_nodbg:
ENDIF

        cmp     byte ptr [ata_usedma],0
        je      arw_polled

;--- the controller moves it, and we wait -----------------------------
        call    ata_dmarun
        jc      arw_dmabad
        mov     eax,[ata_chunk]         ; nothing advanced the pointer a
        shl     eax,9                   ; sector at a time this way
        add     [ata_buf],eax
        jmp     arw_written             ; over the whole polled path

arw_dmabad:
        cmp     byte ptr [ata_bmbad],0
        jne     arw_engine
        ; the DRIVE failed, and that is a real error - unless what it
        ; is reporting is a burst that arrived with its CRC wrong.
        ; That one is the wire's, nothing was stored, and ata_slower
        ; says what is done about it.  Bit 7 meant "bad block" before
        ; there was Ultra DMA, so it is only read this way in a UDMA
        ; mode
        mov     al,[esi+ATD_DMA]
        and     al,0F8h
        cmp     al,40h
        jne     arw_fail
        push    edx
        add     edx,ATA_ERROR
        in      al,dx
        pop     edx
        test    al,ATA_ER_ICRC
        jz      arw_fail
        call    ata_slower
        jmp     arw_more
arw_engine:
        ; the ENGINE failed.  Take this device off DMA for the rest of
        ; the session and do the same chunk again the slow way: nothing
        ; has been advanced, so arw_more starts it over
        and     byte ptr [esi+ATD_FLAGS],ATDF_NODMA
        mov     byte ptr [esi+ATD_DMA],0
        jmp     arw_more

;--- or the processor does, a sector at a time ------------------------
arw_polled:
        mov     ecx,[ata_chunk]
arw_sector:
        push    ecx
        call    ata_waitdrq
        jc      arw_fail_pop

        push    edx
        add     edx,ATA_DATA
        mov     edi,[ata_buf]
        mov     ecx,256                 ; 512 bytes as words...
        cmp     byte ptr [ata_p32],0
        je      arw_narrow
        mov     ecx,128                 ; ...or as doublewords
arw_narrow:
        cmp     byte ptr [ata_dir],0
        jne     arw_out
        cmp     byte ptr [ata_p32],0
        je      arw_in16
        PIO_MOVE insd
        jmp     short arw_moved
arw_in16:
        PIO_MOVE insw
        jmp     short arw_moved
arw_out:
        mov     esi,edi                 ; OUTSW sources from DS:ESI
        cmp     byte ptr [ata_p32],0
        je      arw_out16
        PIO_MOVE outsd
        jmp     short arw_moved
arw_out16:
        PIO_MOVE outsw
arw_moved:
        pop     edx
        mov     esi,[ata_dev]           ; OUTSW ate ESI
        add     dword ptr [ata_buf],512
        call    ata_delay               ; settle before polling again
        pop     ecx
        dec     ecx
        jz      arw_written             ; the loop body outgrew a short jump
        jmp     arw_sector              ; when the wide path went into it

arw_written:

        ; writes have to be flushed or the drive may lie about being done
        ;
        ; AND THE LAST SECTOR'S OWN ANSWER IS READ FIRST.  The wait for
        ; each sector's DRQ fails on ERR, but after the last one there is
        ; no next DRQ to wait for: this waited for BSY alone and sent the
        ; flush, whose clean finish wiped the error, so a write that
        ; failed on its last sector - a one-sector write on its only one
        ; - was reported done (WRT.TXT: DEFRAG's root writes to a disk
        ; that refused them, 2026-12-07).  ata_waitok reads the status.
        cmp     byte ptr [ata_dir],0
        je      arw_advance
        call    ata_waitok
        jc      arw_fail
        call    ata_flush               ; and the flush's own answer
        jc      arw_fail

arw_advance:
        mov     eax,[ata_chunk]
        add     [ata_lba],eax
        sub     [ata_nsec],eax
        jmp     arw_more

arw_done:
        popad
        clc
        ret

arw_fail_pop:
        pop     ecx
arw_fail:
        popad
        stc
        ret

;=====================================================================
; ata_read / ata_write - the entry points BLOCK.INC dispatches to.
;
;   AL = BIOS drive   EBX = LBA   ECX = sector count   EDI = buffer
;
; CF set if this drive is not ATA, or the transfer failed.
;=====================================================================
ata_read:
        mov     byte ptr [ata_dir],0
        jmp     short ata_go
ata_write:
        mov     byte ptr [ata_dir],1
ata_go:
        push    esi
        call    ata_slot                        ; AL -> ESI, or CF
        jc      ago_bad
        mov     [ata_dev],esi
        mov     [ata_lba],ebx
        mov     [ata_nsec],ecx
        mov     [ata_buf],edi
        call    ata_rw
        jc      ago_bad
        pop     esi
        clc
        ret
ago_bad:
        pop     esi
        stc
        ret

;=====================================================================
; ata_owns - CF clear if BIOS drive AL is a disk this driver handles.
;            Preserves everything; BLOCK.INC uses it to pick a path
;            before committing, so that a genuine ATA failure is not
;            mistaken for "ask the BIOS instead".
;=====================================================================
ata_owns:
        push    esi
        call    ata_slot
        pop     esi
        ret

;=====================================================================
; ata_capacity - AL = BIOS drive -> EBX = total sectors.  CF set if
;                the drive is not one of ours.
;=====================================================================
ata_capacity:
        push    esi
        call    ata_slot
        jc      acap_bad
        mov     ebx,[esi+ATD_TOTAL]
        pop     esi
        clc
        ret
acap_bad:
        pop     esi
        stc
        ret

;=====================================================================
; ata_diskmed - AL = BIOS drive -> AL = what ata_medium found on that
;               disk.  CF set, and AL kept, if the drive is not ours.
;=====================================================================
ata_diskmed:
        push    esi
        call    ata_slot
        jc      amed_notours
        mov     al,[esi+ATD_MEDIUM]
amed_notours:
        pop     esi
        ret

;=====================================================================
; Driver state
;=====================================================================
ata_count   dd  0                       ; usable ATA disks found
ata_dir     db  0                       ; 0 = read, 1 = write
ata_stage   db  0                       ; how far probing got (debug)
ata_pktsig  dw  0                       ; the signature a refused IDENTIFY left
ata_dbgon   db  0                       ; trace this transfer (debug)
            db  0
ata_dev     dd  0                       ; device entry in play
ata_lba     dd  0
ata_nsec    dd  0
ata_chunk   dd  0
ata_buf     dd  0

;--- how the data moves ----------------------------------------------
ata_dmapol   db 1                       ; 0 off, 1 auto, 2 best, 3 forced
ata_dmaforce db 0                       ; the mode IDEDMA=<mode> named
ata_32pol    db 1                       ; 0 off, 1 auto, 2 on
ata_cblpol   db 0                       ; 0 find out, 1 forty, 2 eighty
ata_cbl      db ATA_MAXCHAN dup(0)      ; ATC_*, a channel each
ata_seen     db ATA_MAXDEV dup(0)       ; this device's first IDENTIFY has
ata_bios     db ATA_MAXDEV dup(0)       ; been and gone, and the mode it
                                        ; found selected
ata_chost    db ATA_MAXCHAN dup(0FFh)   ; whose channel each is: twice the
                                        ; controller's place in ata_hosts,
                                        ; plus which of its two; FFh for
                                        ; none of theirs
ata_usedma   db 0                       ; this chunk, not this device
ata_p32      db 0                       ; ditto, for the data port width
ata_bmbad   db  0                       ; the last failure was the engine's
ata_bmst    db  0                       ; and its status when it ended
ata_flcap   db  ATA_MAXDEV dup(0)       ; 1: IDENTIFY claims FLUSH CACHE
ata_noflush db  ATA_MAXDEV dup(0)       ; 1: it refused E7h and never
                                        ; claimed it - none sent (ata_flush)
ata_bdone   db  0                       ; ata_biosread has asked the BIOS
            db  0, 0, 0
ata_nhost   dd  0                       ; controllers in ata_hosts
ata_found   dd  0                       ; a drive answered on the channel, a
ata_used    dd  0                       ; bit each; and this driver uses one
                                        ; (ata_irqs)
ata_bok     dd  0                       ; the BIOS's sector 0 was read: bit 0
                                        ; for 80h, and on to bit 7 for 87h
ata_bhash   dd  MAX_PHYS dup(0)         ; ...and its hash, ata_hash's
ata_btot    dd  MAX_PHYS dup(0)         ; ...and its size, if the BIOS said
ata_prdaddr dd  0                       ; the descriptor table, placed by
                                        ; ata_prdinit rather than declared
ata_hosts   db  ATA_MAXHOST * AH_LEN dup(0)

ata_plog    dd  OFFSET plog + PLI_FIRST ; the record being written

; Where a channel answers: its command block, then its control port.
; The first two are the ones on the board.  The second two are where
; an add-in card or a sound card's CD-ROM connector is jumpered to
; when the first two are taken.  The rest are the native-mode channels
; of the PCI controllers, two each, filled in by ata_hostchan; a 0
; there is a channel nobody has
ata_ports   dw  1F0h, 3F6h
            dw  170h, 376h
            dw  1E8h, 3EEh
            dw  168h, 36Eh
            dw  ATA_MAXHOST * 2 * 2 dup(0)

ata_devs    db  ATA_MAXDEV * ATD_LEN dup(0)
ata_idbuf   db  512 dup(0)
ata_id32    db  512 dup(0)              ; the same block, read the wide way

; Twice the room the table needs, so that a start which does not cross
; a 64K boundary can always be found inside it.
ata_prdraw  db  (ATA_PRDMAX * PRD_LEN * 2) + 8 dup(0)
