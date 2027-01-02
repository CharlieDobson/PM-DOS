@echo off
rem ===================================================================
rem BUILD.CMD - build the PM-DOS kernel, a boot floppy and a test floppy
rem
rem Needs Open Watcom 1.9 (wasm + wlink) on the PATH.  MASM 6.1x also
rem assembles the sources (ml /c), swap the assembler lines if wanted.
rem
rem     BUILD             release: boot says "Starting PM-DOS...", and
rem                       a line each for a mouse and a CD-ROM drive
rem                       on a machine that has one
rem     BUILD debug       chatty boot (banners, mount and load messages)
rem     BUILD ata         debug plus IDE probe tracing: per-slot stage
rem                       letter, IDENTIFY geometry, word 48 and the
rem                       flags made of it, and an LBA 0 read-back
rem                       self-test
rem     BUILD ataq        the same trace on a release boot, so that it
rem                       is still on the screen at the prompt
rem     BUILD nohost     release, but no IDE host adapter is recognised:
rem                       for testing the transfer-mode rules for a
rem                       chipset PM-DOS does not know
rem     BUILD fdd         debug plus BIOS-disk tracing: what INT 13h/08h
rem                       said about the geometry and what status every
rem                       INT 13h/02h came back with.  This is what
rem                       proved the 86Box floppy was an EMPTY DRIVE and
rem                       not a bug in the thunk - keep it to hand
rem     BUILD scsi6       release, with every SCSI drive taken for one
rem                       that has only the 6-byte MODE SENSE and MODE
rem                       SELECT, to test the translation
rem
rem Produces, in BIN\:
rem     BOOT.BIN     512-byte FAT12 floppy boot sector
rem     MBRBOOT.BIN  512-byte master boot record
rem     BOOT16.BIN   FAT16 volume boot record  (hard-disk stage 1)
rem     BOOT32.BIN   FAT32 volume boot record  (hard-disk stage 1)
rem     BOOT2.BIN    hard-disk stage 2 - the FAT-walking loader
rem     BOOTCD.BIN   the CD-ROM loader (El Torito, no emulation)
rem     PMIO.SYS     real-mode stub (4K) + protected-mode body
rem     PMDOS.SYS    the 32-bit DOS kernel
rem     SYS16.COM    16-bit SYS - builds a PM-DOS disk from real DOS
rem     COUNTRY.SYS  the countries COUNTRY= in CONFIG.SYS can name
rem     KEYBOARD.SYS the keyboard layouts KEYB loads
rem     EGA.CPI, EGA2.CPI and EGA3.CPI
rem                  the screen fonts of the code pages, which MODE
rem                  loads into DISPLAY.SYS
rem
rem and, in IMAGES\:
rem     PMDOS.IMG    the boot disk: a bootable 1.44M floppy with PM-DOS
rem                  on it and nothing else - the kernel, the shells,
rem                  the commands, CONFIG.SYS, AUTOEXEC.BAT and the two
rem                  text files
rem     PMDOS2.IMG   the help disk: HELP.EXE and HELP.HLP, which do not
rem                  fit on the boot disk, and LRGDISK.386 and
rem                  LRGSTAT.EXE, which stopped fitting on 2026-10-24,
rem                  and what came after it: MODE, DEBUG, QBASIC with
rem                  QBASIC.HLP, QBRUN and CHECKERS.BAS
rem     PMDOS3.IMG   the applications disk: PMWRITE.EXE, which is over
rem                  half a megabyte and fits on neither of the others,
rem                  XARC.EXE, which was on no diskette until this one
rem                  had the room, TREEVIEW.EXE, and MPLAY.EXE with
rem                  SBLASTER.SYS and ES1371.SYS
rem     TESTS.IMG    the test disk: every test program, batch file and
rem                  key file, in \TESTS, and the long-named fixtures
rem                  in its root.  Not a system disk.  The tests left
rem                  the boot floppy on 2026-10-08, when the two no
rem                  longer fitted on one
rem
rem BIN\ holds what a PM-DOS disk is MADE OF; IMAGES\ holds the finished
rem media, which is why the disk images are not in it.  MKHD.CMD turns
rem the same binaries into bootable FAT16/FAT32 disks in IMAGES\ too.
rem ===================================================================
rem Nothing below uses a cmd.exe command extension, so this builds on
rem Windows NT 3.51 as well as on modern Windows.  NT 3.51's cmd.exe has
rem no %~dp0, no IF /I, no FOR /F, no "~z" file-size modifier on a FOR
rem variable, and no EXIT /B - and it fails SILENTLY at most of them,
rem expanding the ones it does not know to literal text rather than
rem saying anything, so the three that used to be here are replaced
rem below instead of merely avoided.  (Do not write a live "~z" into a
rem comment either: modern cmd.exe substitutes batch parameters even on
rem a rem line, and rejects that modifier on a name it cannot resolve.)
setlocal
rem Win32 folds "<file>\.." lexically, so "%0\.." is this script's own
rem directory; pushd - unlike cd - changes the drive as well.
pushd "%0\.."
if not exist BUILD.CMD goto :nohome
set DEFS=
rem The variant names below are compared exactly, because NT 3.51 has no
rem IF /I.  Fold whatever was typed to the documented lower-case spelling
rem first: bracketing both sides anchors the comparison at each end, so
rem "lpt" cannot match "lptfrz".  A plain "BUILD" pays nothing for this.
set TGT=%1
if "%TGT%"=="" goto :gottgt
for %%T in (debug ata ataq nohost iso fdd img move i13 vfy rmbisect rmmark rmexec rmlow rmhigh ^
  lpthigh lptpad rmlowm vdm vdmdbg v86 trace watch watchq nomode ^
  tracenm watchnm lpt stamp freeze stampfrz lptfrz lptfz lptq lpt0 lptnm ^
  lptlow kbionm calls kbio rme9 rme9lpt rme9com irqtest fpuirq x87emu trust32 hang scsi6) do echo [%TGT%]| find /i "[%%T]" > nul && set TGT=%%T
:gottgt
if "%TGT%"=="debug" set DEFS=-dPMDOS_DEBUG
if "%TGT%"=="ata"   set DEFS=-dPMDOS_DEBUG -dATA_DEBUG
rem "ataq" is the probe trace and nothing else, for "iso"'s reason: a
rem debug kernel reads CONFIG.SYS out loud, a line at a time, and that
rem scrolls the one line that was wanted off the top of the screen.
if "%TGT%"=="ataq"  set DEFS=-dATA_DEBUG
rem "nohost" has IDEHOST.INC recognise no IDE controller at all, so an
rem Intel or a VIA board is treated as one whose timing PM-DOS cannot
rem write.  The BIOSes that leave a drive in a mode past Ultra DMA 2 are
rem on exactly those boards, and what the kernel does with such a drive
rem on a host it does not know cannot be tested anywhere else.
if "%TGT%"=="nohost" set DEFS=-dIDEH_BLIND
rem "irqtest" puts two handlers of the kernel's own on the real-time
rem clock's interrupt line, one that never claims anything and one that
rem claims the clock's, so that TESTS\IRQTEST.EXE has a shared line to
rem count on.  Not a kernel for anything else: with it in, no DOS box
rem is ever handed that interrupt, and VPICTEST says so.
if "%TGT%"=="irqtest" set DEFS=-dIRQ_SELFTEST
rem "fpuirq" takes the coprocessor's error from interrupt line 13 on
rem every machine, which is how a 386 has to take it and how nothing
rem later does: a 486 and everything after it is told to raise
rem exception 16.  The line's half of IO\FPU.INC is otherwise run only
rem on a 386 with a 387 in it, and no emulator here will boot as one
rem unattended.  TOOLS\FPU86.PS1 is the rig for both kernels.
if "%TGT%"=="fpuirq" set DEFS=-dFPU_BYIRQ
rem "x87emu" treats the coprocessor as absent whatever is fitted, so
rem that X87EMU.SYS loads and a native program's floating point goes
rem through it (DRV\X87EMU): CONFIG.SYS needs DEVICE=X87EMU.SYS for this
rem kernel as for a 386 or a 486SX.  Every machine and emulator here has a coprocessor, so
rem this is the only way that emulator is ever run - and the real one
rem is left to the DOS boxes, which is how a machine without one treats
rem them too.  Left to them bare: its errors are not routed, its state
rem is not kept across EXEC and MMX is an invalid opcode, so FPUTEST,
rem FPU32, DPMIFPU and DPMIFP32 fail under this kernel, as they say why.
rem TESTS\X87TEST.C in the PM-DOS SDK (S:\CPP\PMDOS-SDK, its own
rem project) is the emulator's own test.
if "%TGT%"=="x87emu" set DEFS=-dX87_FORCE
rem "trust32" believes a disk that IDE32=AUTO takes as a candidate for
rem 32-bit PIO without asking, which is what every kernel up to v0.60
rem did.  After v0.72 every disk but a CMD640's is a candidate (until
rem then "eager32" built that, with the proof), so on a host that halves
rem a doubleword read - DOSBox-X's is one - there is no C: until
rem CONFIG.SYS says IDE32=OFF, and that is the test for disk_rescan.  A
rem release kernel proves each candidate (ata_prove32) and has its C:.
if "%TGT%"=="trust32" set DEFS=-dIDE32_TRUST
rem "iso" mounts the first CD in the machine at boot and reads its root
rem directory out loud - the ISO9660 reader's own proof, the way "ata"
rem is the packet transport's.  No PMDOS_DEBUG: the CONFIG.SYS listing
rem scrolls the answer off the screen before it can be photographed.
if "%TGT%"=="iso"   set DEFS=-dISO_DEBUG
if "%TGT%"=="fdd"   set DEFS=-dPMDOS_DEBUG -dFDD_DEBUG
rem "img" traces MOUNT's side of the kernel: the path AS THE KERNEL
rem RECEIVED IT, what resolve_parent made of it, the eleven-byte
rem pattern it searched for, and what the search found.  It prints to
rem the CONSOLE and not to the redirected output, which is the right
rem way round: the trace is for whoever is watching and the test's
rem answer is for FATGET to read out of the image afterwards.
if "%TGT%"=="img"   set DEFS=-dIMG_DEBUG
rem "move" is the same idea one level up, in the PROGRAM rather than
rem the kernel: MOVE's cross-volume copy prints the count 3Fh gave it,
rem the address it asked to be filled, and the bytes that are actually
rem there afterwards.  That is what showed the copy was moving zeroes -
rem and then, once the buffer proved fine, that the copy path was not
rem running at all because 56h had wrongly said the two volumes were
rem one.  It goes to move.asm alone, not to %DEFS%, because the kernel
rem knows nothing about it.
set MVDEFS=
if "%TGT%"=="move"  set MVDEFS=-dMV_DEBUG
rem "i13" traces the disk BIOS a DOS box sees: the function and drive
rem of every INT 13h a guest makes, and the status of every one that
rem comes back an error.  Release builds say nothing at all.
if "%TGT%"=="i13"   set DEFS=-dI13_DEBUG
rem "vfy" prints the sector and the two bytes every time VERIFY's
rem read-back disagrees.  A verify that fires when it should not is
rem indistinguishable from a disk that is genuinely bad until something
rem says WHICH sector and WHAT it saw.  Silent unless one disagrees, so
rem it costs nothing to leave a machine running with it.
if "%TGT%"=="vfy"   set DEFS=-dVFY_DEBUG
rem "rmbisect" cuts RMDOS in half at its own front door: it checks the
rem handoff signature and goes straight back, running none of the DOS.
rem That separates the two questions a failed handover asks - did the
rem MODE SWITCH work, and does the DOS work once it is there - and it
rem is the only instrument that answers the first one, because a
rem machine that never arrives cannot report anything.
if "%TGT%"=="rmbisect" set DEFS=-dRMDOS_BISECT -dRMDOS_MARK
rem "rmmark" is the same markers with the WHOLE of RMDOS behind them:
rem one character per milestone, onto the text page AND the graphics
rem framebuffer, so it can be counted whichever mode the program that
rem asked for the handover has left the screen in.  It is the only
rem instrument that works on the far side of the switch, where nothing
rem of PM-DOS is running and there is no console to print to.
if "%TGT%"=="rmmark" set DEFS=-dRMDOS_MARK
rem "exittrace" marks the way back from Windows: a letter on the top row
rem for each step from RMDOS's exit through PMIO's unpark to the prompt,
rem and a CPU fault in real mode written out where it happened.  For a
rem machine that does not come back and a rig that does; the letters
rem are listed in INC\XTRACE.INC.
if "%TGT%"=="exittrace" set DEFS=-dEXIT_TRACE
rem "rmlow" forces RMDOS out of the HMA and back into the DOS box's
rem arena, which is where v0.49 put it.  The low path is the fallback
rem for an image too big for 64K, so nothing exercises it by accident
rem any more - and a path nothing exercises is a path nothing tests.
rem One build a release, run against PARKWIN, keeps it honest.
rem "rmexec" traces RMDOS's EXEC through the BIOS teletype - the name
rem asked for, the header, which branch, where it allocated, and the
rem CS:IP:SS:SP it is about to jump to with the four bytes that are
rem there.  It needs a TEXT MODE screen, which is exactly what
rem PARKEXEC.COM parks from and what Windows does not leave.
if "%TGT%"=="rmexec" set DEFS=-dRMDOS_EDBG
rem "rme9" is RMDOS writing a line per INT 21h to the Bochs debug port,
rem E9h: the registers, the caller, the name for a call that takes one,
rem and the answer on the same line - so a call that never returns is
rem the line with nothing after it.  DOSBox-X logs it with "bochs debug
rem port e9=true" and a [log] logfile; real hardware ignores the port.
rem It is the trace that does not stop what it watches - see RME9.INC
rem for why the disk trace does.
if "%TGT%"=="rme9" set DEFS=-dRMDOS_E9
rem "rme9lpt" is the same trace, a copy of every character also put out
rem of LPT1 - for 86Box, which has no port E9h log but can keep what
rem reaches a parallel port as a text file (lpt1_device = text_prt).
rem It is the only trace of RMDOS under 386 enhanced mode, which
rem DOSBox-X cannot run - see e9_putc in RME9.INC.
if "%TGT%"=="rme9lpt" set DEFS=-dRMDOS_E9 -dRMDOS_E9LPT
rem "rme9com" puts the copy out of COM1 instead, 115200 8N1, for an
rem 86Box whose parallel port garbles it (the p3bf's did): the serial
rem passthrough device there hands the port to a named pipe.
if "%TGT%"=="rme9com" set DEFS=-dRMDOS_E9 -dRMDOS_E9COM
rem From v0.53 the park goes LOW FIRST and the HMA is the fallback:
rem the Windows kernel finds the SFT by scanning memory for "CON "
rem and the scan does not reach the megabyte.  "rmlow" now means
rem low OR NOTHING - no quiet fall back - and "rmhigh" is what the
rem default was up to v0.52, kept so the two are one build apart.
if "%TGT%"=="rmlow" set DEFS=-dRMDOS_LOW
if "%TGT%"=="rmhigh" set DEFS=-dRMDOS_HIGH
if "%TGT%"=="lpthigh" set DEFS=-dDBG_LPT -dRMDOS_HIGH
if "%TGT%"=="lptpad" set DEFS=-dDBG_LPT -dRMDOS_PAD
rem ...and the same with the markers on, which is the pairing that
rem matters: the low run is the CONTROL for the high one, and a
rem control read with a different instrument is not a control.
if "%TGT%"=="rmlowm" set DEFS=-dRMDOS_LOW -dRMDOS_MARK
if "%TGT%"=="vdm"   set DEFS=-dPMDOS_DEBUG -dVDM_TEST
rem "vdmdbg" keeps CMD.EXE as the way in and prints what the loader
rem actually left at the guest entry point - the question "did the image
rem get there" is otherwise unanswerable from inside a DOS box.
if "%TGT%"=="vdmdbg" set DEFS=-dVDM_DEBUG
rem "v86" adds the monitor's per-fault trace on top of the self-test.
rem It drowns the guest's own output, which is why it is not in "vdm" -
rem but it is the only way to see where a guest dies on real hardware,
rem because a triple fault reboots the machine and takes the screen.
if "%TGT%"=="v86"   set DEFS=-dPMDOS_DEBUG -dVDM_TEST -dV86_TRACE
rem "trace" is the monitor's per-fault trace WITHOUT the self-test, so
rem the machine boots to a prompt as usual and only says anything once
rem a DOS box is running.  Every INT a guest makes is a fault, so this
rem is a system-call trace - and when a guest is spinning rather than
rem stopping, the few lines that repeat for ever ARE the answer.  It is
rem what found the MEM.EXE lockup.
if "%TGT%"=="trace" set DEFS=-dV86_TRACE
rem "watch" is the other half of that, and the half a HANG needs: the
rem timer tick asks, twice a second, whether the guest has made any
rem call at all lately, and prints where it is if it has not.  A guest
rem that spins causes no faults, so the fault trace goes quiet at
rem exactly the moment there is something to see.
if "%TGT%"=="watch" set DEFS=-dV86_WATCH
rem "hang" is the same question asked of the WHOLE machine, and two more
rem with it, all on port E9h, which DOSBox-X puts in its log
rem (TOOLS\DBXRUN.PS1 -E9):
rem   - once five seconds pass with no INT 21h from anybody and no trap
rem     from any box, where the processor is - kernel, native program or
rem     box - and what the last INT 21h was, once a second, eight times;
rem   - every exception but a #GP and a #NM, as it arrives, with TSS ESP0,
rem     CR2 for a page fault, and the stack it landed on from ring 0;
rem   - the IDT register, the IDT and the exception stubs, summed every
rem     tick, and any change said once with who was running.
rem Nothing goes to the screen or the disk, so it moves the timing as
rem little as anything here can.  It is what found the 64 bytes every
rem failed EXEC left on the kernel stack.  A machine that says nothing
rem at all stopped with interrupts off.
if "%TGT%"=="hang" set DEFS=-dHANG_E9
rem "trapcnt" counts what a DOS box makes the monitor answer: every #GP
rem by its opcode, every INT by its vector, every claimed port, every
rem other exception, and the interrupts that stopped a box or were
rem handed into one.  Every five seconds the timer writes the counts to
rem port E9h and starts again from zero (DBXRUN -E9, QEMU -debugcon).
rem It is how to tell which traps a slow program is paying for.  The
rem counting is a few instructions a trap and nothing else changes.
if "%TGT%"=="trapcnt" set DEFS=-dV86_TCOUNT
rem "scsi6" takes every SCSI drive for one that has only the 6-byte MODE
rem SENSE and MODE SELECT, so that the translation SCSI.INC does for such
rem a drive runs on a machine whose drives would never need it.  86Box
rem emulates both forms on every model it has.
if "%TGT%"=="scsi6" set DEFS=-dSCSI_MODE6
rem "watchq" is the same sampler with the console taken out of it: it
rem pokes the guest's CS:IP into the top right of the text page instead
rem of printing, which is nine instructions in the timer interrupt
rem rather than a string write.  THE LOUD ONE CHANGES THE ANSWER - a
rem hang that depends on how many instructions the guest gets between
rem ticks moves or disappears when the tick starts taking milliseconds,
rem and WIN.COM is exactly such a hang.  Use this one to locate a spin
rem and "watch" only when the history matters more than the timing.
if "%TGT%"=="watchq" set DEFS=-dV86_WATCHQ
rem "nomode" is the call trace with the guest's INT 10h AH=00h taken
rem away from it, so the screen stays in text mode and the trace stays
rem on it.  Windows sets a graphics mode for its logo and hangs after
rem it, and every tool in this monitor writes to the text page - which
rem is still correct, still there, and not being displayed.  The guest
rem believes the mode was set; only the display disagrees.
if "%TGT%"=="nomode" set DEFS=-dV86_NOMODE -dV86_CALLS
rem "tracenm" is the same, with the FULL fault trace: every trap the
rem guest takes, including the video and keyboard calls "calls" hides.
rem A guest that is looping through the monitor rather than round a
rem loop of its own shows up here and nowhere else.
if "%TGT%"=="tracenm" set DEFS=-dV86_NOMODE -dV86_TRACE
rem "watchnm" is the quiet sampler with the same screen held: the
rem guest's LAST fault address, in the top right corner, updated
rem eighteen times a second.  An address that stops changing is where
rem the guest stopped.
if "%TGT%"=="watchnm" set DEFS=-dV86_NOMODE -dV86_WATCHQ
rem "kbionm" is the 8042 transcript with the screen held in text mode.
rem "lpt" is the trace that does not touch the screen at all.  Every
rem probe before it changed what it measured: printing through the
rem console from an interrupt slowed the guest enough to move the
rem hang, writing to the text page needs a text page the guest has
rem taken away, and holding the screen in text mode leaves the guest
rem believing in a video state the hardware is not in.
rem
rem This one records each guest trap into a ring buffer - no I/O, a
rem dozen instructions - and prints the ring to the PRINTER PORT only
rem once the guest has been silent for five seconds, when there is
rem nothing left to perturb.  On 86Box set lpt1_enabled = 1 and
rem lpt1_device = text_prt and the bytes land in VMs\<name>\printer
rem as a text file; on a machine with no printer they go nowhere.
if "%TGT%"=="lpt" set DEFS=-dDBG_LPT -dXMSPOOLSTAMP
if "%TGT%"=="stamp" set DEFS=-dXMSPOOLSTAMP
if "%TGT%"=="freeze" set DEFS=-dRMDOS_FREEZE
if "%TGT%"=="stampfrz" set DEFS=-dXMSPOOLSTAMP -dRMDOS_FREEZE
if "%TGT%"=="lptfrz" set DEFS=-dDBG_LPT -dXMSPOOLSTAMP -dRMDOS_FREEZE
if "%TGT%"=="lptfz" set DEFS=-dDBG_LPT -dRMDOS_FREEZE
rem "lptq" is the same trace that never writes during the run - see
rem rdbg_maybe in RMDBG.INC.  It answers one question and its answer is
rem a screenshot: does Windows get further when the instrument stops
rem touching the disk?
if "%TGT%"=="lptq" set DEFS=-dDBG_LPT -dRMDOS_FREEZE -dDBG_QUIET
if "%TGT%"=="lpt0" set DEFS=-dDBG_LPT -dDBG_NOREC
if "%TGT%"=="lptnm" set DEFS=-dDBG_LPT -dV86_NOMODE
rem ...and the trace with RMDOS parked LOW instead of in the HMA.
rem The Windows KERNEL finds the SFT by SCANNING memory for the name
rem "CON " - so where the SFT sits is not a detail, and this pair is
rem the control: same instrument, same build, one variable moved.
if "%TGT%"=="lptlow" set DEFS=-dDBG_LPT -dRMDOS_LOW
if "%TGT%"=="kbionm" set DEFS=-dV86_NOMODE -dV86_KBIO
rem "calls" is the fault trace with the noise taken out: software
rem interrupts only, and not the ones a program uses to PRINT.  The
rem full trace is one line per character a guest writes, so the handful
rem of calls where it asks the machine a question - how much memory,
rem where is the list of lists, what is the country - scroll off the
rem top before they can be read, and those are the ones a compatibility
rem bug is made of.  Run the guest with its own output redirected and
rem what is left on the screen is the whole conversation.
if "%TGT%"=="calls" set DEFS=-dV86_CALLS
rem "kbio" traces the guest's side of the 8042, which since v0.36 is a
rem device the monitor stands in for rather than one it merely watches
rem three ports of.  The keyboard controller is a CONVERSATION - a
rem command, then a byte, then a status bit polled until it changes -
rem so a single register dump says nothing and only the transcript
rem does.  Writes are printed as they come; reads are printed only
rem when the answer CHANGES, because a guest waiting on a status bit
rem reads the same port a thousand times a second and printing that
rem is printing the loop rather than the bug.
if "%TGT%"=="kbio" set DEFS=-dV86_KBIO
if not exist BIN mkdir BIN
rem BIN\ is what a PM-DOS disk is MADE OF - the boot sectors, the
rem kernel, the commands - and BIN\TESTS\ is everything written to prove
rem one thing about it.  The split is by what SHIPS, so a new test
rem program lands in TESTS by default and a new COMMAND has to be
rem named; having to name it is the point.  On the hard-disk images
rem they land the same way, through MKDISK.EXE's -dir switch; on
rem floppies they are a disk each, PMDOS.IMG and TESTS.IMG.
if not exist BIN\TESTS mkdir BIN\TESTS
rem IMAGES\ is the third of those: not an ingredient and not a test
rem program, but the finished disk an emulator mounts.  MKDISK.EXE
rem writes the file it is told to and does not create the directory
rem first, so this has to exist before it runs.
if not exist IMAGES mkdir IMAGES

rem wasm 1.9 exits 0 EVEN ON ERRORS, so "|| goto :fail" never catches
rem a failed assembly - but a failed assembly produces no object file.
rem Deleting the old objects first turns a stale-object link (which
rem silently ships yesterday's code) into a loud wlink failure.
for %%D in (BOOT IO DOS CMD TOOLS) do if exist %%D\*.obj del /q %%D\*.obj
rem Each external command has a directory of its own under CMD\, and
rem each one has to be named here too: a directory missing from this
rem list is one whose failed assembly links yesterday's object.  (A
rem failed COMPILE does not need it - wcc386, unlike wasm, returns an
rem error - but CHKDSK's and LABEL's startup is assembled like the rest.)
for %%D in (LIB PMWRITE MPLAY CERULEAN ANSI DISPLAY ATTRIB CACHE CDEX CHKDSK CHOICE DEBUG DEFRAG DELTREE DISKCOMP DISKCOPY DRIVES EDIT FC FDISK FIND FORMAT FSCONV HELP ISAPNP KEYB LABEL LFNAPI LRGDISK MEM MODE MORE MOUNT MOVE PMD QBASIC SCANDISK SETUP SHUTDOWN SORT SYS TREE TREEVIEW UNDELETE USB XARC XCOPY NET SNTP WGET FTP TELNET IPCONFIG PING) do if exist CMD\%%D\*.obj del /q CMD\%%D\*.obj
if exist CMD\NET\TLS\*.obj del /q CMD\NET\TLS\*.obj
if exist NLS\*.obj del /q NLS\*.obj
rem ...and the 32-bit drivers under DRV\, the shared base and a
rem directory each.
if exist DRV\*.obj del /q DRV\*.obj
for %%D in (NE2000 RTL8139 PCNET TULIP EEPRO100 E1000 WD80X3 EL3C501 EL3C509 EL3C515 EL3C90X IGB RTL8169 IXGBE EXP16 VIRTIO VMXNET3 TCPIP NETBEUI RAMDISK X87EMU SBLASTER ES1371) do if exist DRV\%%D\*.obj del /q DRV\%%D\*.obj

rem FSIZE asserts the sizes the checks below used to test with FOR's
rem "~z" size modifier.  That modifier is a cmd.exe command EXTENSION:
rem NT 3.51 expands it to literal text, so every one of those checks
rem silently compared two strings and failed the build.  TOOLS\FSIZE.C
rem says the rest.
cd TOOLS
wcl386 -q -bt=nt -fe=fsize.exe fsize.c          || goto :fail
rem D32BIND puts the MS-DOS program in front of a command's 32-bit
rem image.  It is used at the end of "external commands" below.
wcl386 -q -bt=nt -fe=d32bind.exe d32bind.c      || goto :fail
rem D32DRV makes a 32-bit driver's .SYS out of two links of it and the
rem real-mode stub in front (INC\NDRV.INC).  Used under "NDTEST.SYS".
wcl386 -q -bt=nt -fe=d32drv.exe d32drv.c        || goto :fail
rem MKSETUP makes the Setup disks, at the very end ("the Setup disks").
wcl386 -q -bt=nt -fe=mksetup.exe mksetup.c      || goto :fail
rem ...with a manifest saying it runs as the user: Windows Vista and later
rem take a program with "setup" in its name and no manifest for an
rem installer, and refuse it without elevation ("Access is denied" at the
rem Setup disks, 2026-11-11).  NT 3.51 ignores the resource.
wrc -q -r -bt=nt mksetup.rc                     || goto :fail
wrc -q -bt=nt mksetup.res mksetup.exe           || goto :fail
cd ..

rem === WHICH VERSION IS THIS? ===
rem Printed before anything is assembled, and it is here because the
rem equate went stale for two whole releases: v0.58 and v0.59 were
rem built, tested and committed while INC\PMDOS.INC still said 57, so
rem VER told the user the wrong kernel and nothing anywhere disagreed.
rem A stale version number breaks nothing, which is exactly why no test
rem can catch it - the only guard that works is having the number in
rem front of the person doing the build.  FIND is used rather than FOR
rem /F because NT 3.51's cmd.exe has neither FOR /F nor a way to say it
rem does not: it expands the tokens to literal text and carries on.
echo === version ===
find "PMDOS_MINOR     EQU" INC\PMVER.INC

echo === boot sectors ===
cd BOOT
wasm -q -i=..\INC boot.asm                      || goto :fail
wlink form raw bin option offset=0x0 name ..\BIN\BOOT.BIN file boot.obj || goto :fail
wasm -q -i=..\INC mbrboot.asm                   || goto :fail
wlink form raw bin option offset=0x0 name ..\BIN\MBRBOOT.BIN file mbrboot.obj || goto :fail
wasm -q -i=..\INC boothd.asm                    || goto :fail
wlink form raw bin option offset=0x0 name ..\BIN\BOOT16.BIN file boothd.obj || goto :fail
wasm -q -dFAT32BOOT -i=..\INC boothd.asm        || goto :fail
wlink form raw bin option offset=0x0 name ..\BIN\BOOT32.BIN file boothd.obj || goto :fail
wasm -q -i=..\INC boot2.asm                     || goto :fail
wlink form raw bin option offset=0x8000 name ..\BIN\BOOT2.BIN file boot2.obj || goto :fail
wasm -q -i=..\INC bootcd.asm                    || goto :fail
wlink form raw bin option offset=0x0 name ..\BIN\BOOTCD.BIN file bootcd.obj || goto :fail
cd ..
for %%F in (BIN\BOOT.BIN BIN\BOOT16.BIN BIN\BOOT32.BIN BIN\MBRBOOT.BIN) do TOOLS\FSIZE.EXE -eq 512 %%F || goto :fail
rem The CD loader is one 2048-byte block of the disc: the catalog asks
rem the BIOS for four sectors and the loader reads that block itself.
TOOLS\FSIZE.EXE -max 2048 BIN\BOOTCD.BIN "the CD loader is one block" || goto :fail

echo === PMIO.SYS ===
cd IO
wasm -q %DEFS% -i=..\INC -i=..\BOOT iorm.asm    || goto :fail
wlink form raw bin option offset=0x0     name iorm.bin file iorm.obj  || goto :fail
wasm -q %DEFS% -i=..\INC iopm.asm               || goto :fail
rem 0x200000, not 0x22000: PMIO's protected-mode half lives above 1MB
rem now, and the stub blits it up there - 192K of it (128K since the USB
rem drivers took the body past 64K, 192K since the x87 emulator was in
rem it for a day), and the IDT and the arena follow IO_LIMIT.  See the
rem map in PMDOS.INC.  The emulator is X87EMU.SYS now (DRV\X87EMU).
wlink form raw bin option offset=0x200000 name iopm.bin file iopm.obj || goto :fail
cd ..
rem The stub's RESIDENT part is exactly 4096 bytes - halved in 0.24, and
rem the four kilobytes went to the DOS box - and IORM.ASM checks that
rem with .ERRE (res_mark).  The cold start follows it in IORM.BIN and is
rem never copied down, so the file is longer than 4K; this ceiling is
rem only there to notice the cold start growing.  IOPM.BIN follows
rem IORM.BIN with no padding, wherever it ends.
TOOLS\FSIZE.EXE -max 8192 IO\IORM.BIN "the resident 4K and the cold start" || goto :fail
rem The stub blits exactly IO_PM_MAX bytes up past 1MB.  If the body
rem outgrows that, the tail is silently left behind and the failure
rem happens later, somewhere else, in whatever routine fell off.
TOOLS\FSIZE.EXE -max 196608 IO\IOPM.BIN "the IO_PM_MAX the stub blits" || goto :fail
rem ...and AHCI.INC's tables go in what the file leaves of that, 1K
rem aligned: IO_PM_MAX - 400h - AHM_NEED, which IOPM.ASM works out and
rem checks is this number (IOPMEND_MAX).
TOOLS\FSIZE.EXE -max 174080 IO\IOPM.BIN "room past PMIO for the AHCI tables" || goto :fail
copy /b IO\IORM.BIN+IO\IOPM.BIN BIN\PMIO.SYS >nul

echo === PMDOS.SYS ===
cd DOS
wasm -q %DEFS% -i=..\INC dosmain.asm            || goto :fail
rem 0x110000, not 0x100000: the first 64K above 1MB is the HMA, left
rem empty so the A20 wrap can be emulated by aliasing it - see
rem PAGING.INC.  Must match DOS_BASE in PMDOS.INC.
rem
rem 0x1C9000 is KBSS_BASE in PMDOS.INC, and has to be: the kernel's big
rem buffers are a segment of their own that is put there, below the
rem arena, and not written to the file.  The kernel compares the two
rem when it starts and stops if they differ.  "order" is what places a
rem class, and with it "option offset" is ignored - hence the first
rem offset here.  NOT "noemit" on the second: without it, something in
rem _KBSS that has a value makes this file 1.4MB and the check below
rem stops the build; with it, the value is dropped and nothing says so.
wlink form raw bin name ..\BIN\PMDOS.SYS file dosmain.obj order clname CODE offset=0x110000 clname DDATA clname KBSS offset=0x1C9000 || goto :fail
cd ..
rem PMDOS.SYS runs from DOS_BASE to DOS_LIMIT, and the page directory is
rem immediately above it.  Nothing complains if it overruns; PMIO
rem simply builds the page tables over the end of the kernel.  448K
rem since the shell's slot left 140000h for the arena (2026-10-31).
TOOLS\FSIZE.EXE -max 458752 BIN\PMDOS.SYS "the 448K between DOS_BASE and DOS_LIMIT" || goto :fail

echo === D32STUB.EXE (the MS-DOS program in front of every command) ===
rem What real MS-DOS runs when it is given a PM-DOS command: one
rem sentence and errorlevel 1.  It is a flat binary with its MZ header
rem written out in the source, and its header says the whole of it is
rem 128 bytes - which is where D32BIND then puts the image.
cd TOOLS
wasm -q d32stub.asm                             || goto :fail
wlink form raw bin option offset=0x0 name d32stub.exe file d32stub.obj || goto :fail
cd ..
TOOLS\FSIZE.EXE -eq 128 TOOLS\D32STUB.EXE "its own MZ header says 128" || goto :fail

echo === DRVSTUB.BIN (the MS-DOS driver in front of every 32-bit driver) ===
rem What real MS-DOS loads when its CONFIG.SYS names a PM-DOS driver: a
rem block device driver that says one sentence and reports no units,
rem which every DOS since 3.0 drops quietly.  The D32 image follows it
rem at byte 128, D32_DRVSTUB; D32DRV puts the two together.
cd TOOLS
wasm -q drvstub.asm                             || goto :fail
wlink form raw bin option offset=0x0 name drvstub.bin file drvstub.obj || goto :fail
cd ..
TOOLS\FSIZE.EXE -eq 128 TOOLS\DRVSTUB.BIN "the image starts at D32_DRVSTUB" || goto :fail

echo === CMD.EXE ===
cd CMD
wasm -q -i=..\INC cmd.asm                       || goto :fail
rem The buffers that start out empty are a segment of their own behind
rem the code, as FDISK's and PMDOS.SYS's are, so they are not zeros in
rem the file: the order clause places it and the raw output stops at
rem the last written byte.  (offset=0x2000 is the same place "option
rem offset" put the code; with "order" that option is ignored.)
wlink form raw bin name ..\BIN\CMD.EXE file cmd.obj order clname CODE offset=0x2000 clname BSS || goto :fail
cd ..

echo === COMMAND.COM (16-bit, what COMSPEC names) ===
rem The interpreter DOS programs get: a real-mode .COM, because a DOS
rem program that shells out runs COMSPEC in its DOS box, and under
rem Windows standard mode the kernel is parked and nothing 32-bit runs
rem at all.  It includes PMVER.INC and nothing else from INC - it is
rem not a PM-DOS program and must not look like one to wasm.
cd CMD\COMMAND
wasm -q -i=..\..\INC command.asm               || goto :fail
wlink form raw bin name ..\..\BIN\COMMAND.COM file command.obj order clname CODE offset=0x100 || goto :fail
cd ..\..

echo === SETVER.EXE (16-bit: the version table's driver and its command) ===
rem A real-mode .EXE, because the same file is the DEVICE= driver that
rem holds the table in conventional memory, where RMDOS.SYS reads it
rem under Windows too.  "system dos" for the MZ header; it has no
rem fixups, and the device header is the first byte of its image.
cd CMD\SETVER
wasm -q setver.asm                              || goto :fail
wlink system dos name ..\..\BIN\SETVER.EXE file setver.obj || goto :fail
cd ..\..

echo === ANSI.SYS (16-bit: the console driver that reads escape sequences) ===
rem A real-mode character driver named CON, so that one file is the
rem console under PM-DOS, under Windows through RMDOS, and under MS-DOS.
rem Linked at offset 0: a .SYS is a raw image whose header is byte 0.
rem 8086 code; its tables and stack lie past the end of the file.
cd CMD\ANSI
wasm -q ansi.asm                                || goto :fail
wlink form raw bin name ..\..\BIN\ANSI.SYS file ansi.obj order clname CODE || goto :fail
cd ..\..

echo === DISPLAY.SYS (16-bit: code pages for an EGA or VGA screen) ===
rem A real-mode character driver named CON that is not the console:
rem the kernel hands it the code page IOCTLs (dl_cprow, DEVLOAD.INC).
rem Linked at offset 0 like ANSI.SYS; its stack and fonts lie past
rem the end of the file.
cd CMD\DISPLAY
wasm -q display.asm                             || goto :fail
wlink form raw bin name ..\..\BIN\DISPLAY.SYS file display.obj order clname CODE || goto :fail
cd ..\..

echo === external commands ===
rem One directory per command, CMD\<name>\, so each is two levels down
rem where CMD.EXE is one: hence -i=..\..\INC, ..\..\BIN and the
rem cd ..\.. that closes every block.
rem CMD\LIB is the runtime the native C programs share in place of a C
rem library - memory, strings, a heap, formatting; LIB\RT.H says which
rem object holds what - and the system calls they share, the D32*.C
rem objects, which LIB\D32CORE.H lists.  It is compiled once, here,
rem before the first program that links it: each program finds the
rem headers with -i=..\LIB and names the objects it uses in its link
rem line.  SETUP keeps a runtime of its own, because it is built as a
rem 16-bit program too.  SCR.C is the screen, the keyboard and the mouse
rem of the full-screen programs, compiled twice (LIB\SCR.H): scr.obj for
rem a text screen, scrg.obj for one that may be a graphics screen.  GFX.C
rem is such a program's graphics screen (LIB\GFX.H), and GFXBLINK.C a
rem VGA text screen with sixteen backgrounds.  UI.C is the menus and the
rem dialogs on either kind of screen (LIB\UI.H).  DSCR.C, DGFX.C, DUI.C
rem and FBOX.C (DISP.H, DISPINT.H, DUI.H) are PMWRITE's and MPLAY's:
rem each compiles them from its own folder, against its own SYS.H;
rem nothing here does.  STRLIST.C is the list of names behind the file
rem boxes of EDIT, QBASIC and FBOX.C.  QBWORD.C is QBasic 1.1's words and
rem capitals, for QBASIC and HELP.
rem
rem -zm AND "option eliminate" (2026-12-14).  wlink takes an object whole,
rem so a program that called one function of an object carried all of
rem them.  Every native C program is compiled with -zm, which puts each
rem function in a piece of its own, and linked with "option eliminate",
rem which leaves out every piece nothing calls.  Only code goes: data
rem stays.  The D32 header, the start code and the D32END mark do not
rem move: the start file (DOSINT.ASM, NETSTART.ASM, CSTART.ASM) is one
rem piece, first on the link line, and the C code calls into it, so it
rem is never left out.  The TLS core, SMBCRYPT, SMBSIGN, SMB2 and SMB1
rem are built the same way: TCPIP.SYS and SMBFS.SYS link those objects
rem too, and the C drivers also link with "option eliminate" (see
rem NE2000.SYS).  Not XARC's back end (see XARC).
cd CMD\LIB
for %%M in (rtmem rtstr rtdec rtheap rtalloc rtfmt rt64 rttext rtpool fatent fatvol fatdir fatwalk) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 %%M.c || goto :fail
for %%M in (d32core d32brk d32dir d32path d32file d32find d32con d32mouse d32vid d32prog d32exec d32self d32disk d32boot d32ver) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 %%M.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 scr.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -dSCR_GFX -fo=scrg.obj scr.c || goto :fail
for %%M in (gfx gfxblink ui strlist qbword) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 %%M.c || goto :fail
cd ..\..
cd CMD\CHOICE
wasm -q -i=..\..\INC choice.asm                 || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\CHOICE.COM file choice.obj || goto :fail
cd ..\..
cd CMD\LFNAPI
wasm -q -i=..\..\INC lfnapi.asm                 || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\TESTS\LFNAPI.COM file lfnapi.obj || goto :fail
cd ..\..
cd CMD\MORE
wasm -q -i=..\..\INC more.asm                   || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\MORE.COM file more.obj || goto :fail
cd ..\..
cd CMD\SORT
wasm -q -i=..\..\INC sort.asm                   || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\SORT.COM file sort.obj || goto :fail
cd ..\..
cd CMD\SYS
rem SYS CARRIES THE BOOT CODE, as SYS16.COM does, so that SYS C: from
rem a diskette gives C: the boot code a hard disk needs: TOOLS\BOOTIMG.INC,
rem made here from the boot sectors just built, and made again for
rem SYS16.COM further down.  BIN2INC is compiled here for the same
rem reason FDISK's block compiles it: SYS is built first.
wcl386 -q -bt=nt -fe=..\..\TOOLS\bin2inc.exe ..\..\TOOLS\bin2inc.c || goto :fail
..\..\TOOLS\bin2inc.exe ..\..\TOOLS\BOOTIMG.INC img_fat12=..\..\BIN\BOOT.BIN ^
    img_fat16=..\..\BIN\BOOT16.BIN img_fat32=..\..\BIN\BOOT32.BIN img_s2=..\..\BIN\BOOT2.BIN || goto :fail
wasm -q -i=..\..\INC -i=..\..\TOOLS sys.asm     || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\SYS.COM file sys.obj || goto :fail
cd ..\..
cd CMD\FORMAT
wasm -q -i=..\..\INC format.asm                 || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\FORMAT.COM file format.obj || goto :fail
cd ..\..
cd CMD\MEM
rem %DEFS%, which no other command is given: MEM takes the start of the
rem arena from PMDOS.INC, and a kernel built to trace starts it higher.
wasm -q %DEFS% -i=..\..\INC mem.asm             || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\MEM.EXE file mem.obj || goto :fail
cd ..\..
cd CMD\DRIVES
wasm -q -i=..\..\INC drives.asm                 || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\TESTS\DRIVES.EXE file drives.obj || goto :fail
cd ..\..
rem FDISK CARRIES A MASTER BOOT RECORD INSIDE IT, because /MBR exists
rem to repair the one on the disk and cannot very well read it from
rem there.  wasm has no INCBIN, so the binary is turned into DB
rem statements first - the same trick SYS16.COM uses further down, and
rem the same tool.  BIN2INC is compiled here as well as there: it
rem takes a second, it cannot then be stale, and FDISK is built long
rem before SYS16 is.  MBRCODE.INC is written into CMD\FDISK\, beside
rem the one source that includes it.
cd CMD\FDISK
wcl386 -q -bt=nt -fe=..\..\TOOLS\bin2inc.exe ..\..\TOOLS\bin2inc.c || goto :fail
..\..\TOOLS\bin2inc.exe MBRCODE.INC mbr_code=..\..\BIN\MBRBOOT.BIN || goto :fail
wasm -q -i=..\..\INC fdisk.asm                  || goto :fail
rem The BSS is a segment of its own behind the code, as PMDOS.SYS's is,
rem so the screen's buffers are not zeros in the file: the order
rem clause places it and the raw output stops at the last written byte.
wlink form raw bin name ..\..\BIN\FDISK.EXE file fdisk.obj order clname CODE offset=0x2000 clname BSS || goto :fail
cd ..\..
rem MOUNT ships: giving a file a drive letter is a thing a user does,
rem not a thing a test does, and it is the only way to reach the
rem kernel's F1h AL=0Fh..11h and 2Bh from a command line.  It is C
rem since 2026-11-25, DELTREE's kind, because it unpacks and packs a
rem .IMZ: PMWRITE's FLATE.C and CRC.C are compiled here from PMWRITE's
rem folder as they stand, against the CMD\LIB runtime PMWRITE has too.
cd CMD\MOUNT
wasm -q -dD32 -i=..\..\INC dosint.asm           || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB -i=..\PMWRITE main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB -i=..\PMWRITE imz.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB -i=..\PMWRITE -fo=flate.obj ..\PMWRITE\flate.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB -i=..\PMWRITE -fo=crc.obj ..\PMWRITE\crc.c     || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\MOUNT.EXE ^
    file dosint.obj,main.obj,imz.obj,..\LIB\rtmem.obj,..\LIB\rtdec.obj,..\LIB\rtheap.obj,sys_d32.obj,..\LIB\d32core.obj,..\LIB\d32dir.obj,..\LIB\d32ver.obj,flate.obj,crc.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem CACHE is SMARTDRV /S for the cache that lives in the kernel: the
rem report and the switches, asked over 21h/F1h AL=16h.  CACHE and not
rem DISKCACHE because a command's name has to fit 8.3.
cd CMD\CACHE
wasm -q -i=..\..\INC cache.asm                  || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\CACHE.EXE file cache.obj || goto :fail
cd ..\..
rem UNDELETE gets back what the kernel kept when it was deleted
rem (UNDELETE=ON in CONFIG.SYS, DOS\RECYCLE.INC), and empties it for
rem good with /PURGE.
cd CMD\UNDELETE
wasm -q -i=..\..\INC undelete.asm               || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\UNDELETE.EXE file undelete.obj || goto :fail
cd ..\..
rem CDEX is the one line MSCDEX printed that a user still wants - which
rem letter is which CD-ROM drive - plus where the drive is and what it
rem is called, over 21h/F1h AL=17h.
cd CMD\CDEX
wasm -q -i=..\..\INC cdex.asm                   || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\CDEX.EXE file cdex.obj || goto :fail
cd ..\..
rem USB lists the USB controllers, the devices on them and the disk
rem units with their letters, over 21h/F1h AL=24h: the kernel drives
rem the bus itself and says nothing when a device is plugged in, so
rem this is where to look.
cd CMD\USB
wasm -q -i=..\..\INC usb.asm                    || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\USB.EXE file usb.obj || goto :fail
cd ..\..
rem SHUTDOWN switches the power off through ACPI, over 21h/F1h AL=1Eh,
rem which writes everything the kernel owes the disks first.
cd CMD\SHUTDOWN
wasm -q -i=..\..\INC shutdown.asm               || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\SHUTDOWN.EXE file shutdown.obj || goto :fail
cd ..\..
rem KEYB hands the kernel a keyboard layout out of KEYBOARD.SYS, over
rem 21h/F1h AL=22h, and ends: the keyboard is the kernel's, so there is
rem nothing to stay resident.
cd CMD\KEYB
wasm -q -i=..\..\INC keyb.asm                   || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\KEYB.COM file keyb.obj || goto :fail
cd ..\..

echo === the network clients: CMD\NET shared base, then FTP/TELNET/WGET/SNTP ===
rem CMD\NET\SOCKLIB.C wraps the socket API (21h/F1h AL=26h) and carries
rem the console, the clock and the command tail; CMD\NET\NETSTART.ASM is
rem the program head and the INT 21h thunk.  Each client links the two
rem behind its own, as the card drivers link NDSTART + NETCORE.
cd CMD\NET
wasm -q -i=..\..\INC netstart.asm                || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\INC socklib.c || goto :fail
cd ..\..
rem the TLS port (CMD\NET\TLS): the vendored NSTLS core (TLS 1.3 and
rem 1.2, ECDHE with ECDSA or RSA), the little C library it needs (PMCLIB), and the
rem glue that drives it over SOCKLIB.  The core is third-party C, so it
rem is built without -w4 -we; PMCLIB and TLSGLUE are ours and are not.
rem The core takes -zm like the rest (see CMD\LIB above); TCPIP.SYS and
rem SMBFS.SYS link the same objects with "option eliminate".
cd CMD\NET\TLS
for %%M in (AES GCM SHA SHA512 PRF BIGNUM RSA ECP RNG X509 TLSREC TLSHS) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -zp4 %%M.C || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\..\INC pmclib.c || goto :fail
cd ..\..\..
cd CMD\NET
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\INC -i=TLS tlsglue.c || goto :fail
cd ..\..

cd CMD\SNTP
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\INC -i=..\NET sntp.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\SNTP.EXE file ..\NET\netstart.obj,..\NET\socklib.obj,sntp.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..

cd CMD\WGET
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -dWITH_TLS -i=..\..\INC -i=..\NET wget.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\WGET.EXE ^
    file ..\NET\netstart.obj,..\NET\socklib.obj,..\NET\tlsglue.obj,wget.obj, ^
    ..\NET\TLS\pmclib.obj,..\NET\TLS\aes.obj,..\NET\TLS\gcm.obj,..\NET\TLS\sha.obj,..\NET\TLS\sha512.obj, ^
    ..\NET\TLS\prf.obj,..\NET\TLS\bignum.obj,..\NET\TLS\rsa.obj,..\NET\TLS\ecp.obj, ^
    ..\NET\TLS\rng.obj,..\NET\TLS\x509.obj,..\NET\TLS\tlsrec.obj,..\NET\TLS\tlshs.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..

cd CMD\FTP
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\INC -i=..\NET ftp.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\FTP.EXE file ..\NET\netstart.obj,..\NET\socklib.obj,ftp.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..

cd CMD\TELNET
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\INC -i=..\NET telnet.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\TELNET.EXE file ..\NET\netstart.obj,..\NET\socklib.obj,telnet.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..

cd CMD\IPCONFIG
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\INC -i=..\NET ipconfig.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\IPCONFIG.EXE file ..\NET\netstart.obj,..\NET\socklib.obj,ipconfig.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..

cd CMD\PING
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\INC -i=..\NET ping.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\PING.EXE file ..\NET\netstart.obj,..\NET\socklib.obj,ping.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..

echo === NET.EXE (NET USE: map a share to a drive letter) ===
rem The command that asks the kernel (21h/F1h AL=27h) to map a letter to
rem \\server\share; the redirector driver SMBFS.SYS does the SMB2/3.  A
rem native program over the shared net runtime, like the other clients.
cd CMD\NET\NET
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\..\INC -i=.. net.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\..\BIN\NET.EXE file ..\netstart.obj,..\socklib.obj,net.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..\..

echo === SMBTEST.EXE (the SMB2/3 client: NTLMv2 + signing) ===
rem CMD\NET\SMB: the crypto NTLMv2 needs that the TLS port lacked
rem (SMBCRYPT: MD4/MD5/HMAC-MD5), the SMB3 signing MAC (SMBSIGN:
rem AES-CMAC + the SP800-108 KDF, over the TLS port's AES/SHA-256), the
rem SMB2/3 engine (SMB2: NEGOTIATE 2.0.2..3.1.1, NTLMv2 SESSION_SETUP,
rem signing, TREE_CONNECT, QUERY_DIRECTORY), and SMBTEST over SOCKLIB.
rem SHA-512 (3.1.1 pre-auth) was added to CMD\NET\TLS\SHA512.  A bare D32
rem image in BIN\TESTS like SOCKTEST; needs a card driver + TCPIP.SYS and
rem an SMB server (the rig's smbshare-up.ps1 share at 10.0.2.2).  SMBCTEST.C
rem is the host known-answer test for the crypto (built with wcl386 -bt=nt).
rem SMBFS.SYS links SMBCRYPT, SMBSIGN, SMB2 and SMB1 as they are built
rem here, -zm and all (see CMD\LIB above).
cd CMD\NET\SMB
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 smbcrypt.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\TLS smbsign.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\TLS smb2.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\..\INC smb1.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\..\INC -i=.. smbtest.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\..\BIN\TESTS\SMBTEST.EXE ^
    file ..\netstart.obj,..\socklib.obj,smbtest.obj,smb2.obj,smbcrypt.obj,smbsign.obj, ^
    ..\TLS\sha.obj,..\TLS\sha512.obj,..\TLS\aes.obj,..\TLS\pmclib.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..\..

echo === SMBSRV.EXE (the SMB1 file server: share PM-DOS files) ===
rem The other half of SMB: a native program that LISTENS on NetBIOS-over-
rem TCP port 139 and serves a PM-DOS directory to SMB1 clients (Win9x/NT,
rem the PM-DOS SMB1 client, Samba).  SMBSRV is the transport- and FS-
rem agnostic protocol core (NEGOTIATE..FIND..READ/WRITE); SMBSRVDOS is the
rem INT 21h filesystem back end and the SOCKLIB listen/accept front end.
rem SMBSRVHOST.C is the host proof (Win32 files + Winsock, wcl386 -bt=nt).
rem SRVBRK.ASM is its INT 23h handler: Ctrl+Break stops it cleanly.
cd CMD\NET\SMB
if exist srvbrk.obj del srvbrk.obj
wasm -q srvbrk.asm                               || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\..\INC smbsrv.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\..\..\INC -i=.. smbsrvdos.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\..\BIN\SMBSRV.EXE ^
    file ..\netstart.obj,..\socklib.obj,smbsrvdos.obj,smbsrv.obj,srvbrk.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..\..

rem COUNTRY.SYS and KEYBOARD.SYS are data and nothing else.  The two
rem .ASM files are written by TOOLS\MKNLS.PS1 from NLS\COUNTRY.DEF and
rem NLS\KEYBOARD.DEF, which is where a country or a layout is changed;
rem the script needs a Windows with PowerShell, so what it wrote is kept
rem in the tree and this needs the assembler only.  COUNTRY.SYS is in
rem MS-DOS's format; KEYBOARD.SYS is PM-DOS's own.
cd NLS
wasm -q country.asm                             || goto :fail
wlink form raw bin option offset=0x0 name ..\BIN\COUNTRY.SYS file country.obj || goto :fail
wasm -q keyboard.asm                            || goto :fail
wlink form raw bin option offset=0x0 name ..\BIN\KEYBOARD.SYS file keyboard.obj || goto :fail
rem EGA.CPI, EGA2.CPI and EGA3.CPI are the screen fonts, in MS-DOS's
rem .CPI format and with the code pages MS-DOS 6.22's files have.  The
rem .ASM files are written by TOOLS\MKCPI.PS1 from NLS\FONTS\ (MS-DOS
rem 4.0's fonts, and GLYPHS.DEF for the characters 4.0 did not have),
rem and are kept in the tree for the same reason as the two above.
wasm -q ega.asm                                 || goto :fail
wlink form raw bin option offset=0x0 name ..\BIN\EGA.CPI file ega.obj || goto :fail
wasm -q ega2.asm                                || goto :fail
wlink form raw bin option offset=0x0 name ..\BIN\EGA2.CPI file ega2.obj || goto :fail
wasm -q ega3.asm                                || goto :fail
wlink form raw bin option offset=0x0 name ..\BIN\EGA3.CPI file ega3.obj || goto :fail
cd ..
rem LRGDISK.386 is a driver for Windows 3.1 and Windows for Workgroups,
rem not a PM-DOS program: 32-bit disk access for the IDE disks WDCTRL
rem refuses, the ones a BIOS translates (over 504MB), on both cables: by
rem bus-master DMA where the BIOS left a mode set, and by PIO a block of
rem sectors an interrupt where the engine is not used.  It also puts
rem right what WfW 3.11's VSHARE.386 expects back in ECX from the VMM
rem (ld_gv86), which is nothing to do with disks.  An LE VxD, which
rem wlink lays out as the DDK's LINK386 does; the segment lines are
rem WDCTRL.DEF's.
cd CMD\LRGDISK
wasm -q -i=..\..\INC lrgdisk.asm                             || goto :fail
wlink format windows vxd name ..\..\BIN\LRGDISK.386 file lrgdisk.obj option nodefaultlibs option description 'LRGDISK 1.0 - 32-bit disk access for IDE disks past 504MB' export LRGDISK_DDB.1 segment _LTEXT preload nondiscardable segment _LDATA preload nondiscardable segment _ITEXT discardable segment _IDATA discardable || goto :fail
rem LRGSTAT.EXE is a Windows program as well: a window that shows what
rem LRGDISK has in use, asked of the driver through its API (ld_api).
rem Small model, with Open Watcom's Windows headers and libraries, which
rem nothing else here uses.  LRGSTAT.RES goes first, so that a wrc that
rem failed cannot leave yesterday's to be bound in.
if exist lrgstat.res del lrgstat.res
wasm -q lrgapi.asm                              || goto :fail
wcc -q -bt=windows -ms -zW -ox -w4 -we -i=%WATCOM%\h -i=%WATCOM%\h\win lrgstat.c || goto :fail
wrc -q -r -bt=windows -i=%WATCOM%\h\win lrgstat.rc -fo=lrgstat.res || goto :fail
wlink system windows name ..\..\BIN\LRGSTAT.EXE file lrgstat.obj, lrgapi.obj option quiet option stack=12k option heapsize=4k option description 'LRGSTAT - what LRGDISK.386 has in use' option resource=lrgstat.res || goto :fail
del lrgstat.res
cd ..\..
rem PMDOS.386 is the other WfW 3.11 VxD, and the bridge of the whole net:
rem a native NDIS 3.0 MAC that CR3-switches into the parked PM-DOS kernel
rem so WfW's NetBEUI binds to the kernel's own NIC driver and real frames
rem flow (bind + transmit + receive).  Laid out like LRGDISK.386 above -
rem an LE VxD, the same segment lines, the DDB exported as PMDOS_DDB.  It
rem is dropped into a WfW \WINDOWS by the headless rig's winbuild.ps1, and
rem rides the hard-disk images (MKHD) so it can be copied into a real WfW.
rem NOTE: wasm stamps the .obj with the build time, so two builds of the
rem same source differ byte-for-byte; the code is identical.
cd CMD\PMDOS386
wasm -q -i=..\..\INC pmdos386.asm                            || goto :fail
wlink format windows vxd name ..\..\BIN\PMDOS.386 file pmdos386.obj option nodefaultlibs option description 'PMDOS.386 - PM-DOS bridge for Windows for Workgroups 3.11' export PMDOS_DDB.1 segment _LTEXT preload nondiscardable segment _LDATA preload nondiscardable segment _ITEXT discardable segment _IDATA discardable || goto :fail
cd ..\..
rem PMNET.DRV (0.72) is the Windows network driver for NET USE's letters:
rem it tells File Manager which share each one is, so the letter gets the
rem network icon and its name - as network.drv= in Windows 3.1, or WfW
rem with no network of its own, and as WfW's second network (secondnet.drv=)
rem beside WFWNET.DRV.  It asks RMDOS (INT 2Fh AX=F150h, RMNET3.INC).  A
rem 16-bit Windows DLL, large model; Windows calls a network driver's
rem functions by these numbers, the Windows 3.1 network driver interface's.
cd CMD\PMNET
wcc -q -bt=windows -bd -ml -zu -zw -s -os -w4 -we -i=%WATCOM%\h\win pmnet.c || goto :fail
wlink system windows_dll name ..\..\BIN\PMNET.DRV file pmnet.obj option quiet ^
    option description 'PMNET.DRV - PM-DOS network drives for Windows' ^
    export WNETOPENJOB.1, WNETCLOSEJOB.2, WNETABORTJOB.3, WNETHOLDJOB.4 ^
    export WNETRELEASEJOB.5, WNETCANCELJOB.6, WNETSETJOBCOPIES.7 ^
    export WNETWATCHQUEUE.8, WNETUNWATCHQUEUE.9, WNETLOCKQUEUEDATA.10 ^
    export WNETUNLOCKQUEUEDATA.11, WNETGETCONNECTION.12, WNETGETCAPS.13 ^
    export WNETDEVICEMODE.14, WNETBROWSEDIALOG.15, WNETGETUSER.16 ^
    export WNETADDCONNECTION.17, WNETCANCELCONNECTION.18, WNETGETERROR.19 ^
    export WNETGETERRORTEXT.20, WNETENABLE.21, WNETDISABLE.22 ^
    export WNETRESTORECONNECTION.23, WNETWRITEJOB.24, WNETCONNECTDIALOG.25 ^
    export WNETDISCONNECTDIALOG.26, WNETCONNECTIONDIALOG.27 ^
    export WNETVIEWQUEUEDIALOG.28, WNETPROPERTYDIALOG.29 ^
    export WNETGETDIRECTORYTYPE.30, WNETDIRECTORYNOTIFY.31 ^
    export WNETGETPROPERTYTEXT.32 ^
    export WEP || goto :fail
cd ..\..
rem WINSOCK.DLL is Windows Sockets 1.1 for Windows programs, over PM-DOS's
rem TCP/IP: each call goes to TCPIP.SYS through PMDOS.386's bridge
rem (PDAPI_SOCK).  Module WINSOCK with the standard Winsock 1.1 ordinals,
rem so a program linked against the stock winsock import library binds to
rem it.  -zu: in a DLL, DS is not SS.  Built by CMD\NET\WINSOCK\MKWSK.CMD
rem alone until 0.72, when Setup began to install it; these are its lines.
rem Setup knows the DLL as PM-DOS's by its description (WINCFG.C ours).
rem The module name, the description and the export list are WINSOCK.LNK,
rem which MKWSK.CMD links with too.
cd CMD\NET\WINSOCK
wasm -q -zq wskglue.asm                         || goto :fail
wcc -q -bt=windows -bd -ml -s -zu -i=%WATCOM%\h\win -i=%WATCOM%\h winsock.c || goto :fail
wlink system windows_dll name ..\..\..\BIN\WINSOCK.DLL option quiet @winsock.lnk || goto :fail
cd ..\..\..
rem UNDELETE.386 is UNDELETE=ON while Windows runs in 386 enhanced mode,
rem when the kernel is parked and nothing else keeps a deleted file.
rem The third VxD, laid out like the two above.  It writes \RECYCLED and
rem UNDELETE.DAT as DOS\RECYCLE.INC does, so UNDELETE.EXE reads both.
cd CMD\UNDELETE
wasm -q -i=..\..\INC undel386.asm                            || goto :fail
wlink format windows vxd name ..\..\BIN\UNDELETE.386 file undel386.obj option nodefaultlibs option description 'UNDELETE.386 - PM-DOS delete protection under Windows' export UNDELETE_DDB.1 segment _LTEXT preload nondiscardable segment _LDATA preload nondiscardable segment _ITEXT discardable segment _IDATA discardable || goto :fail
cd ..\..
rem FIND is MS-DOS 6.22's, switch for switch and message for message:
rem batch files test what it prints and the errorlevel it leaves.
cd CMD\FIND
wasm -q -i=..\..\INC find.asm                   || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\FIND.EXE file find.obj || goto :fail
cd ..\..
rem DISKCOPY and DISKCOMP share INC\DISKIMG.INC: the drives, a disk's
rem shape, a track in and out, and the image of a whole diskette that
rem makes each of them one pass - held in extended memory the kernel
rem keeps for the program, 21h/F1h AL=1Ah, because a slot is 512K.
cd CMD\DISKCOPY
wasm -q -i=..\..\INC diskcopy.asm               || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\DISKCOPY.COM file diskcopy.obj || goto :fail
cd ..\..
cd CMD\DISKCOMP
wasm -q -i=..\..\INC diskcomp.asm               || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\DISKCOMP.COM file diskcomp.obj || goto :fail
cd ..\..
rem MOVE ships for the same reason SYS and FORMAT do: it is a command,
rem not a test.  It is EXTERNAL rather than a verb in CMD.EXE
rem because it needs no interpreter state - the same argument CHOICE
rem makes - and because it is where the 56h-moves-between-directories
rem behaviour is actually reachable from a command line.
cd CMD\MOVE
wasm -q %MVDEFS% -i=..\..\INC move.asm          || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\MOVE.EXE file move.obj || goto :fail
cd ..\..
rem ATTRIB is external in every DOS there has ever been, and for once
rem the reason is not size: it is the only command that has to walk a
rem whole tree, and CMD.EXE has no business holding a recursion
rem and a name pool for one verb.  It is an .EXE rather than a .COM
rem for the same reason MEM and FDISK are - it carries ten kilobytes
rem of BSS it never puts in the file.
cd CMD\ATTRIB
wasm -q -i=..\..\INC attrib.asm                 || goto :fail
wlink form raw bin option offset=0x2000 name ..\..\BIN\ATTRIB.EXE file attrib.obj || goto :fail
cd ..\..
rem CHKDSK AND LABEL ARE C - Open Watcom, no C library (-zl), and every
rem system call in one file, SYS_D32.C, which is the only part of either
rem that knows it is on PM-DOS.  DOSINT.ASM is their startup, with the
rem D32 header at its front, so it has to be FIRST on the link line.
rem
rem THE LINK IS NOT THE ONE THE ASSEMBLY PROGRAMS USE, and the difference
rem is two things wlink's raw output does that a single-segment program
rem never meets.  It writes one GROUP straight after another, dropping
rem the alignment gap between them, which put every string a few bytes
rem short of where the code looked for it - so DOSINT.ASM puts _TEXT in
rem DGROUP.  And it stops at the last INITIALISED byte, which leaves the
rem BSS out of the file for the kernel to build its heap on - so
rem DOSINT.ASM ends the image with a D32END segment, and "order" puts
rem that class after BSS, which makes wlink write the BSS out as zeroes.
cd CMD\CHKDSK
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB scan.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB lost.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB frag.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB fat.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB msg.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\CHKDSK.EXE ^
    file dosint.obj,main.obj,scan.obj,lost.obj,frag.obj,..\LIB\fatent.obj,..\LIB\fatvol.obj,..\LIB\fatdir.obj,..\LIB\fatwalk.obj,fat.obj,msg.obj,..\LIB\rtmem.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,..\LIB\rt64.obj,sys_d32.obj,..\LIB\d32core.obj,..\LIB\d32dir.obj,..\LIB\d32disk.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
cd CMD\LABEL
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB fat.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB msg.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\LABEL.EXE ^
    file dosint.obj,main.obj,fat.obj,msg.obj,..\LIB\fatvol.obj,..\LIB\rtmem.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,..\LIB\rt64.obj,sys_d32.obj,..\LIB\d32core.obj,..\LIB\d32disk.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem XCOPY is C the same way, with its own startup: DOSINT.ASM there also
rem carries the ^C handler, which only raises a flag between files -
rem or ends the program at once when it is waiting on a question.
cd CMD\XCOPY
wasm -q -dD32 -i=..\..\INC dosint.asm           || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB copy.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB path.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB msg.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\XCOPY.EXE ^
    file dosint.obj,main.obj,copy.obj,path.obj,msg.obj,..\LIB\rtmem.obj,..\LIB\rtdec.obj,..\LIB\rtheap.obj,sys_d32.obj,..\LIB\d32core.obj,..\LIB\d32brk.obj,..\LIB\d32dir.obj,..\LIB\d32path.obj,..\LIB\d32file.obj,..\LIB\d32find.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem DELTREE is XCOPY's kind of C program, cut down.
rem It has no ^C handler: the kernel's ends it, as MS-DOS's ended its
rem DELTREE, and every delete is one call, so a break leaves a smaller
rem tree and never a damaged one.  It deletes the ordinary way, so with
rem UNDELETE=ON what it deleted can be brought back.
cd CMD\DELTREE
wasm -q -dD32 -i=..\..\INC dosint.asm           || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\DELTREE.EXE ^
    file dosint.obj,main.obj,..\LIB\rtmem.obj,..\LIB\rtdec.obj,..\LIB\rtheap.obj,sys_d32.obj,..\LIB\d32core.obj,..\LIB\d32dir.obj,..\LIB\d32path.obj,..\LIB\d32find.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem TREE is the same again: XCOPY's startup with a ^C handler that only
rem raises a flag, read after each line drawn.  It is compiled for size
rem (-os, not -ox; the runtime and the system calls from CMD\LIB are
rem -ox, as for every program) and keeps its buffers on the heap, not in the BSS
rem that this link writes out as zeroes, because it goes on the boot
rem diskette, which is full; a tree is drawn as fast as the disk reads.
cd CMD\TREE
wasm -q -dD32 -i=..\..\INC dosint.asm           || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB walk.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB msg.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\TREE.EXE ^
    file dosint.obj,main.obj,walk.obj,msg.obj,..\LIB\rtmem.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,sys_d32.obj,..\LIB\d32core.obj,..\LIB\d32brk.obj,..\LIB\d32dir.obj,..\LIB\d32find.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem MODE is TREE's kind of C program, with no heap and no ^C handler:
rem the printer and serial ports, the screen and the keyboard.  What
rem MS-DOS's MODE left resident - LPTn=COMm and RETRY= - is the
rem kernel's here (21h/F1h AL=28h), and the screen and the keyboard's
rem repeat are 21h/F0h AL=0Ch and 0Dh.  It goes on the help disk,
rem because the boot disk is full.
cd CMD\MODE
wasm -q -dD32 -i=..\..\INC dosint.asm           || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB scan.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB com.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB lpt.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB cons.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB cp.c      || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB msg.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB rt.c      || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\MODE.EXE ^
    file dosint.obj,main.obj,scan.obj,com.obj,lpt.obj,cons.obj,cp.obj,msg.obj,rt.obj,..\LIB\rtmem.obj,sys_d32.obj,..\LIB\d32core.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem DEBUG is C with DOSINT.ASM's thunks (INT 21h/25h/26h, IN, OUT, a ^C
rem handler and a small setjmp for A).  It debugs a native program the
rem kernel holds one level down (21h/F1h AL=29h); its D/E/F/C/M/S/H and
rem the 16-bit disassembler match 6.22, and it adds 32-bit registers and
rem 386 opcodes for a native program.  On the help disk, the boot disk
rem being full.
cd CMD\DEBUG
wasm -q -dD32 -i=..\..\INC dosint.asm           || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB mem.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB regs.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB cmds.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB file.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB run.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB dis.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB asm.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB rt.c      || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB msg.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -os -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\DEBUG.EXE ^
    file dosint.obj,main.obj,mem.obj,regs.obj,cmds.obj,file.obj,run.obj,dis.obj,asm.obj,rt.obj,..\LIB\rtmem.obj,msg.obj,sys_d32.obj,..\LIB\d32core.obj,..\LIB\d32brk.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem EDIT is C too.  It draws, reads keys and finds the shift state
rem through 21h/F0h AL=3 to 0Ah, the kernel's console calls for a full-
rem screen program at ring 3, which has no video memory or BIOS of its
rem own.  Its test mode (EDTEST, keys from a redirected file) is
rem TOOLS\MKEDKEYS.PL's other half.
cd CMD\EDIT
wasm -q -dD32 -i=..\..\INC dosint.asm           || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB doc.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=. -i=..\LIB -fo=docline.obj ..\LIB\docline.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB view.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB scr.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB ui.c      || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB dlgs.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB help.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\EDIT.EXE ^
    file dosint.obj,main.obj,doc.obj,docline.obj,view.obj,scr.obj,ui.obj,..\LIB\ui.obj,dlgs.obj,..\LIB\strlist.obj,help.obj,..\LIB\rtmem.obj,..\LIB\rtstr.obj,..\LIB\rtdec.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,sys_d32.obj,..\LIB\d32core.obj,..\LIB\d32brk.obj,..\LIB\d32dir.obj,..\LIB\d32path.obj,..\LIB\d32file.obj,..\LIB\d32find.obj,..\LIB\d32con.obj,..\LIB\d32mouse.obj,..\LIB\scr.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem HELP is C, on EDIT's screen, menus and dialogs: MS-DOS 6's HELP -
rem QBASIC /QHELP and HELP.HLP - as a native program.  The text it
rem shows is DISK\HELP.HLP, plain text in HELPMAKE's source format,
rem which TOOLS\MKHELP.PL writes from the parts in DISK\HELP (run it
rem by hand after changing one, as MKNLS.PS1 is).  Its test mode is
rem HLPTEST and keys from a redirected file: DISK\HLPTEST.BAT, with
rem key files MKEDKEYS.PL writes.
cd CMD\HELP
wasm -q -dD32 -i=..\..\INC dosint.asm           || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB hlp.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB view.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB scr.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB ui.c      || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB dlgs.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\HELP.EXE ^
    file dosint.obj,main.obj,hlp.obj,view.obj,scr.obj,ui.obj,dlgs.obj,..\LIB\scr.obj,..\LIB\ui.obj,..\LIB\rtmem.obj,..\LIB\rtstr.obj,..\LIB\qbword.obj,..\LIB\rtdec.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,..\LIB\rtfmt.obj,sys_d32.obj,..\LIB\d32core.obj,..\LIB\d32brk.obj,..\LIB\d32dir.obj,..\LIB\d32file.obj,..\LIB\d32con.obj,..\LIB\d32mouse.obj,..\LIB\d32self.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem QBASIC is C: MS-DOS's QBasic 1.1 - the editor with its menus, help
rem and Immediate window, and a compiler to bytecode with the interpreter
rem that runs it - as a native program.  It needs a math coprocessor
rem (-fpi87); FPU.ASM has its few helpers and JMP.ASM the setjmp that
rem errors come back through.  The help is DISK\QBASIC.HLP, which
rem TOOLS\MKQBHLP.PL writes from the parts in DISK\QBHELP (run it by hand
rem after changing one).  Its test mode is QBTEST and keys from a
rem redirected file; MKHOST.CMD there builds a Windows twin of the
rem interpreter for checking programs against real QBasic, and nothing
rem of that ships.
rem QBRUN.EXE is the same interpreter without the editor or the
rem compiler, and ships beside QBASIC.EXE: Run > Make EXE File writes a
rem copy of it with the compiled program behind (PACK.C), and RTMAIN.C
rem finds the program there and runs it.
cd CMD\QBASIC
wasm -q -dD32 -i=..\..\INC dosint.asm           || goto :fail
wasm -q jmp.asm                                 || goto :fail
wasm -q -fpi87 fpu.asm                          || goto :fail
for %%M in (main mem num bigdec lex list csym cexpr comp vm qstr rtlib cons using file gfx draw snd mach cpu86 mouse doc prog sys_d32 ide_dlgs ide_help ide_scr ide_ui ide_view pack rtmain) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -fpi87 -i=..\LIB %%M.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -fpi87 -i=. -i=..\LIB -fo=docline.obj ..\LIB\docline.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\QBASIC.EXE ^
    file dosint.obj,main.obj,..\LIB\rtmem.obj,..\LIB\rtstr.obj,..\LIB\rtdec.obj,mem.obj,num.obj,bigdec.obj,lex.obj,list.obj,csym.obj,cexpr.obj,comp.obj,vm.obj,qstr.obj,rtlib.obj,cons.obj,using.obj,file.obj,gfx.obj,draw.obj,snd.obj,mach.obj,cpu86.obj,mouse.obj,doc.obj,docline.obj,prog.obj,sys_d32.obj,ide_dlgs.obj,..\LIB\strlist.obj,..\LIB\qbword.obj,ide_help.obj,ide_scr.obj,..\LIB\scr.obj,ide_ui.obj,ide_view.obj,pack.obj,jmp.obj,fpu.obj ^
    file ..\LIB\d32core.obj,..\LIB\d32brk.obj,..\LIB\d32dir.obj,..\LIB\d32path.obj,..\LIB\d32file.obj,..\LIB\d32find.obj,..\LIB\d32con.obj,..\LIB\d32mouse.obj,..\LIB\d32vid.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\QBRUN.EXE ^
    file dosint.obj,rtmain.obj,..\LIB\rtmem.obj,..\LIB\rtstr.obj,..\LIB\rtdec.obj,mem.obj,num.obj,bigdec.obj,vm.obj,qstr.obj,rtlib.obj,cons.obj,using.obj,file.obj,gfx.obj,draw.obj,snd.obj,mach.obj,cpu86.obj,mouse.obj,pack.obj,sys_d32.obj,jmp.obj,fpu.obj ^
    file ..\LIB\d32core.obj,..\LIB\d32brk.obj,..\LIB\d32dir.obj,..\LIB\d32path.obj,..\LIB\d32file.obj,..\LIB\d32find.obj,..\LIB\d32con.obj,..\LIB\d32mouse.obj,..\LIB\d32vid.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem FC is C, one file and its startup: 6.22's line resync is easier to
rem keep exact in C than in assembler.  Linked as CHKDSK and LABEL are.
cd CMD\FC
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 fc.c      || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\FC.EXE ^
    file dosint.obj,fc.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem ISAPNP is C as well: a card's resource data is a little language,
rem and choosing from it is easier to keep right in C.  Linked as FC.
cd CMD\ISAPNP
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 isapnp.c  || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\ISAPNP.EXE ^
    file dosint.obj,isapnp.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem PMD is C: the PM-DOS diagnostics - MSD's pages, asked of the kernel
rem (21h/F1h; AL=20h and 21h are the first megabyte and the BIOS).  The
rem screen and the dialogs are EDIT's, and so is its test mode: PMDTEST
rem and keys from a redirected file, which TOOLS\MKEDKEYS.PL writes.
rem -fpi87 for the coprocessor instructions in DOSINT.ASM.
cd CMD\PMD
wasm -q -fpi87 -i=..\..\INC dosint.asm         || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB scr.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB ui.c      || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB text.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB cpu.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB pgsys.c   || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB pgmem.c   || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB pgport.c  || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB report.c  || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB tools.c   || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\PMD.EXE ^
    file dosint.obj,main.obj,scr.obj,ui.obj,..\LIB\ui.obj,text.obj,cpu.obj,pgsys.obj,pgmem.obj,pgport.obj,report.obj,tools.obj,..\LIB\scr.obj,..\LIB\rtmem.obj,..\LIB\rtstr.obj,..\LIB\rtdec.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,..\LIB\rtfmt.obj,sys_d32.obj,..\LIB\d32core.obj,..\LIB\d32brk.obj,..\LIB\d32dir.obj,..\LIB\d32path.obj,..\LIB\d32file.obj,..\LIB\d32find.obj,..\LIB\d32con.obj,..\LIB\d32mouse.obj,..\LIB\d32vid.obj,..\LIB\d32prog.obj,..\LIB\d32self.obj,..\LIB\d32boot.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem DOSSHELL is C: the MS-DOS Shell's lists, menus and program groups as
rem a native program.  It draws cells, as EDIT does; on a text screen
rem they go to 21h/F0h, and on a graphics screen GFX.C paints them from
rem the ROM's font - EGA and VGA through the window 21h/F1h AL=1Fh gives
rem a BIOS mode, 640x480 in 256 colours through a VBE 2.0 linear frame
rem buffer - with the fonts read out of the first megabyte (AL=20h).
rem Its test mode is DSTEST and keys from a redirected file, which
rem TOOLS\MKDSKEYS.PL writes for DISK\DSTEST.BAT.
cd CMD\DOSSHELL
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB scr.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB gfx.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB icons.c   || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB ui.c      || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB tree.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB files.c   || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB ops.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB view.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB progs.c   || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB dlgs.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB help.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB rt.c      || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\DOSSHELL.EXE ^
    file dosint.obj,main.obj,scr.obj,..\LIB\scrg.obj,gfx.obj,..\LIB\gfx.obj,icons.obj,ui.obj,..\LIB\ui.obj,tree.obj,files.obj,ops.obj,view.obj,progs.obj,dlgs.obj,help.obj,rt.obj,..\LIB\rtmem.obj,..\LIB\rtstr.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,sys_d32.obj,..\LIB\d32core.obj,..\LIB\d32dir.obj,..\LIB\d32path.obj,..\LIB\d32file.obj,..\LIB\d32find.obj,..\LIB\d32con.obj,..\LIB\d32mouse.obj,..\LIB\d32vid.obj,..\LIB\d32prog.obj,..\LIB\d32exec.obj,..\LIB\d32self.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem PMWRITE is C: a word processor with the look of Word, in place of
rem ACROREAD, whose PDF code it took whole (PDF\ - the same pages, drawn
rem by the same code).  It runs on the text screen and on graphics
rem screens of 640x480, 800x600, 1024x768 and 1280x1024 - sixteen
rem colours through the VGA's own planes where there is no VBE 2.0
rem frame buffer, which gets as far as 800x600 - and changes between
rem them while it runs.  Every format is one F_*.C file with one FORMAT
rem in it (FMT.H): text, RTF, Word (.docx), OpenDocument, Word 97-2003
rem and 6.0/95 (.doc), Word for Windows 1 and 2 (read only), Word for
rem DOS, Windows Write, WordStar, WordPerfect, Ami Pro, Lotus Word Pro
rem (read only) and PDF.  PWDEFS says which ones are in: all of them, so
rem F_STUBS.C, which stands in for a format whose file is left out (in
rem MKPW.CMD's builds and the test programs), is not built here.
rem There is no floating point in it and no C library.  It is the first
rem program bigger than the 512K slot EXEC starts a program with, which
rem is what slot_fit in DOS\RING3.INC is for.  Its screen, menus and
rem dialogs are CMD\LIB's DSCR.C, DGFX.C, DUI.C and FBOX.C, which MPLAY
rem has too: they are compiled here, from this folder, so that they
rem find this folder's SYS.H (wcc386 looks in the current folder first).
rem Its test mode is keys from a redirected file, written by
rem TOOLS\MKPWKEYS.PL; MKPW.CMD here builds it alone into any folder,
rem and MKHOST.CMD, MKETEST.CMD, MKLTEST.CMD and MKPTEST.CMD build its
rem parts as Windows console programs for testing.  Nothing here needs
rem those.
cd CMD\PMWRITE
set PWDEFS=-dHAVE_PDF -dHAVE_DOCX -dHAVE_ODT -dHAVE_DOC -dHAVE_RTF -dHAVE_WINWORD -dHAVE_WORDDOS -dHAVE_WRITE -dHAVE_WORDSTAR -dHAVE_WORDPERFECT -dHAVE_AMIPRO -dHAVE_WORDPRO
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
wasm -q jmp.asm                                 || goto :fail
for %%M in (main view bars cmds dlgs files icons sys_d32 wdoc out cp cptab fmttab wedit lay edit pdfw img flate crc zip xml xfmt cfb tf pdfview ^
  f_txt f_rtf f_docx f_odt f_doc f_ww2 f_wdos f_ws f_wp f_sam f_lwp f_pdf) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=PDF -i=..\LIB %PWDEFS% %%M.c || goto :fail
for %%M in (dscr dgfx dui fbox) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=PDF -i=..\LIB %PWDEFS% -fo=%%M.obj ..\LIB\%%M.c || goto :fail
for %%M in (fx stream lex doc xref filter inflate crypt ccitt dct color raster path names font ttf cff type1 sfont glyph image shade interp text) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=. -i=PDF -i=..\LIB -fo=%%M.obj PDF\%%M.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\PMWRITE.EXE ^
    file dosint.obj,jmp.obj,main.obj,view.obj,bars.obj,cmds.obj,dlgs.obj,files.obj,icons.obj,dscr.obj,dgfx.obj,dui.obj,fbox.obj,..\LIB\strlist.obj,sys_d32.obj,..\LIB\d32core.obj,..\LIB\d32dir.obj,..\LIB\d32path.obj,..\LIB\d32file.obj,..\LIB\d32find.obj,..\LIB\d32con.obj,..\LIB\d32mouse.obj,..\LIB\d32vid.obj,..\LIB\d32prog.obj,..\LIB\d32self.obj,..\LIB\rtmem.obj,..\LIB\rtstr.obj,..\LIB\rtdec.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,..\LIB\rtfmt.obj,..\LIB\rtpool.obj,wdoc.obj,out.obj,cp.obj,cptab.obj,fmttab.obj,wedit.obj,lay.obj,edit.obj,pdfw.obj,img.obj,flate.obj,crc.obj,zip.obj,xml.obj,xfmt.obj,cfb.obj,tf.obj,pdfview.obj ^
    file f_txt.obj,f_rtf.obj,f_docx.obj,f_odt.obj,f_doc.obj,f_ww2.obj,f_wdos.obj,f_ws.obj,f_wp.obj,f_sam.obj,f_lwp.obj,f_pdf.obj ^
    file fx.obj,stream.obj,lex.obj,doc.obj,xref.obj,filter.obj,inflate.obj,crypt.obj,ccitt.obj,dct.obj,color.obj,raster.obj,path.obj,names.obj,font.obj,ttf.obj,cff.obj,type1.obj,sfont.obj,glyph.obj,image.obj,shade.obj,interp.obj,text.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem MPLAY is C: a media player - wave, VOC, MIDI, MP3, FLAC and Ogg Vorbis -
rem with a playlist, a ten-band equalizer and a spectrum
rem analyzer, on the text screen and on graphics screens up to
rem 1280x1024 (CMD\LIB's DSCR.C, DGFX.C, DUI.C and FBOX.C, PMWRITE's
rem too, compiled here against this folder's SYS.H).  It plays
rem through a sound card driver (SBLASTER.SYS, ES1371.SYS: INC\AUDIO.H)
rem and is silent without one.  Every codec is one CODEC in DEC.H, in
rem fixed point with no floating point and no C library; MPDEFS says
rem which are in, and a codec left out of it and its sources left out
rem of the link is simply not offered.  PLAYER.C is the engine: it
rem decodes ahead into the driver's ring, resamples, and on a slow
rem processor asks the codec for half or a quarter of the rate or one
rem channel (the costs it uses were measured on a 486 DX4-100).  Its
rem test mode is MPTEST naming a log and keys from a redirected file,
rem written by TOOLS\MKPWKEYS.PL; MKMP.CMD builds it alone into any
rem folder, and MKHOST.CMD builds the codecs as a Windows console
rem program that decodes to a wave file.  Nothing here needs those.
rem WMA is left out: its decoder (WMA.C, ASF.C) needs WMATAB.C, tables
rem from FFmpeg under the LGPL, which is not shipped; without HAVE_WMA,
rem DECTAB.C turns a Windows Media file down by name.
cd CMD\MPLAY
set MPDEFS=-dHAVE_VOC -dHAVE_MIDI -dHAVE_MP3 -dHAVE_OGG -dHAVE_FLAC
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
for %%M in (main view plist dlgs player eqtd fft trig sys_d32 src eq tag dectab wav voc ^
  midi mdopl mdsyn mdbank mp3 mp3l12 mp3l3 mp3syn mp3tab ogg vbdec vbmdct vbtab flac) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=. -i=..\LIB -i=..\..\INC %MPDEFS% %%M.c || goto :fail
for %%M in (dscr dgfx dui fbox) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=. -i=..\LIB -i=..\..\INC %MPDEFS% -fo=%%M.obj ..\LIB\%%M.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\MPLAY.EXE ^
    file dosint.obj,main.obj,view.obj,plist.obj,dlgs.obj,player.obj,eqtd.obj,fft.obj,trig.obj,dscr.obj,dgfx.obj,dui.obj,fbox.obj,..\LIB\strlist.obj,sys_d32.obj ^
    file ..\LIB\d32core.obj,..\LIB\d32dir.obj,..\LIB\d32path.obj,..\LIB\d32file.obj,..\LIB\d32find.obj,..\LIB\d32con.obj,..\LIB\d32mouse.obj,..\LIB\d32vid.obj,..\LIB\d32prog.obj,..\LIB\d32self.obj ^
    file ..\LIB\rtmem.obj,..\LIB\rtstr.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,..\LIB\rtfmt.obj,src.obj,eq.obj,tag.obj,dectab.obj,wav.obj,voc.obj,midi.obj,mdopl.obj,mdsyn.obj,mdbank.obj ^
    file mp3.obj,mp3l12.obj,mp3l3.obj,mp3syn.obj,mp3tab.obj,ogg.obj,vbdec.obj,vbmdct.obj,vbtab.obj,flac.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem CERULEAN is C: a web browser with the look of Internet Explorer 4,
rem and tabs besides, on graphics screens of 640x480, 800x600, 1024x768
rem and 1280x1024, changed between while it runs.  The engine is its
rem own.  HTML.C makes a page's tree; CSSPARSE.C, CSSPROP.C, CSSSEL.C and
rem STYLE.C give every element its style; BOXTREE.C, LAYOUT.C, INLINE.C,
rem TABLE.C and FLEX.C lay the boxes out and PAINT.C draws them; FONT.C
rem draws TrueType faces (the built-in one is PMWRITE's SFONT.C, and a
rem page's own faces come through WOFF.C); IMAGE.C and JPEG.C read PNG,
rem GIF, BMP and JPEG; FORMS.C is what the user typed into a form.
rem FETCH.C is HTTP/1.1 over TCPIP.SYS's sockets (NET_D32.C), and https
rem is the stack's own TLS 1.3 and 1.2, which checks a site against
rem CACERT.BND.  CACHE.C keeps what came in %%TEMP%%\NETCACHE and deletes
rem there past the delete protection; COOKIE.C keeps the cookies.  Pages'
rem scripts are not run.  There is no floating point in it and no C
rem library.  Its screen, menus and dialogs are CMD\LIB's DSCR.C, DGFX.C,
rem DUI.C and FBOX.C, compiled here against this folder's SYS.H as
rem PMWRITE and MPLAY compile them; inflating, the code pages and the
rem built-in face are compiled from PMWRITE's folder as they stand.  Its
rem test mode is CETEST naming a log and keys from a redirected file,
rem written by TOOLS\MKPWKEYS.PL; MKCER.CMD builds it alone into any
rem folder, and MKHOST.CMD builds the engine as a Windows console
rem program.  Nothing here needs those.
cd CMD\CERULEAN
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
wasm -q jmp.asm                                 || goto :fail
for %%M in (main tabs shell cbase url charset html cssprop cssparse csssel style font image jpeg cache cookie fileput fetch net_d32 woff page forms ^
  boxtree layout inline table flex paint sys_d32) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=. -i=..\LIB -i=..\PMWRITE -i=..\PMWRITE\PDF -i=..\..\INC %%M.c || goto :fail
for %%M in (dscr dgfx dui fbox) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=. -i=..\LIB -i=..\PMWRITE -i=..\PMWRITE\PDF -i=..\..\INC -fo=%%M.obj ..\LIB\%%M.c || goto :fail
for %%M in (flate crc cptab) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=. -i=..\LIB -i=..\PMWRITE -i=..\PMWRITE\PDF -i=..\..\INC -fo=%%M.obj ..\PMWRITE\%%M.c || goto :fail
for %%M in (sfont fx) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=. -i=..\LIB -i=..\PMWRITE -i=..\PMWRITE\PDF -i=..\..\INC -fo=%%M.obj ..\PMWRITE\PDF\%%M.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\CERULEAN.EXE ^
    file dosint.obj,jmp.obj,main.obj,tabs.obj,shell.obj,cbase.obj,url.obj,charset.obj,html.obj,cssprop.obj,cssparse.obj,csssel.obj,style.obj,font.obj,image.obj,jpeg.obj ^
    file cache.obj,cookie.obj,fileput.obj,fetch.obj,net_d32.obj,woff.obj,page.obj,forms.obj,boxtree.obj,layout.obj,inline.obj,table.obj,flex.obj,paint.obj ^
    file dscr.obj,dgfx.obj,dui.obj,fbox.obj,..\LIB\strlist.obj,sys_d32.obj,flate.obj,crc.obj,cptab.obj,sfont.obj,fx.obj ^
    file ..\LIB\rtmem.obj,..\LIB\rtstr.obj,..\LIB\rtdec.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,..\LIB\rtfmt.obj,..\LIB\rtpool.obj ^
    file ..\LIB\d32core.obj,..\LIB\d32dir.obj,..\LIB\d32path.obj,..\LIB\d32file.obj,..\LIB\d32find.obj,..\LIB\d32con.obj,..\LIB\d32mouse.obj,..\LIB\d32vid.obj,..\LIB\d32prog.obj,..\LIB\d32self.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
rem XARC is C: XArchive's DOS program made native - zip, 7z, RAR, CAB,
rem SZDD and disk images listed, tested and extracted, zip and 7z made,
rem on its own screen (or /G graphics) or from the command line.  ARC\
rem is the archive code XArchive's Windows, OS/2 and DOS builds share,
rem copied as it is from S:\CPP\DU32\XARCHIVE (__PMDOS__ picks the few
rem lines that are PM-DOS's); keep the two the same, but for AES and
rem SHA: XARC links CMD\NET\TLS's (built above, as TCPIP.SYS and the
rem SMB client do), the table-driven AES and SHA on the rotate
rem instruction, and the DU trees keep their own.  ARC is compiled
rem with the flags the DOS build gives it and goes into objects here,
rem where the clean list at the top finds them.  INC\ is the C library
rem headers for XARC's own library (LIBC.C, LIBIO.C, FIND.C): nothing
rem comes from Watcom's.  SCR, GFX, UI, UIWID and MENU are the DOSForms
rem toolkit as C (DFORMS.H); TREEVIEW links the objects of all but UIWID
rem from here, as it does LIBC, LIBIO and FIND.  Its test mode is XATEST
rem naming a log and keys from a redirected file (SCR.C says how they
rem are written).  The back end (ARC\, -otexan) has no -zm: built for
rem speed, each function of it would start on 16 bytes, which costs more
rem than the few functions XARC does not call.
cd CMD\XARC
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
for %%M in (MAIN XARC CLI UI UIWID MENU LIST DIRS FILEBOX ARCVIEW ARCICON COMPDLG SCR GFX LIBC LIBIO FIND PMDOSPLT) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -d__PMDOS__ -i=INC -i=ARC -i=..\NET\TLS %%M.C || goto :fail
for %%M in (ARCFILE ARCPREF SZARC ZIPARC RARARC RAR3DEC RAR5ARC RARCOMN DISKARC LZMADEC CRC32 ARCCRYP VOLIO NUMFMT CABARC MSLZARC MSZIPDEC INFLATE LZXDEC HUFFMSB QTMDEC ARCCOMP ZIPWRITE SZWRITE DEFLENC LZMAENC) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -otexan -d__PMDOS__ -dAC_OEM_PASSWORDS -i=INC -i=ARC -i=..\NET\TLS -fo=%%M.obj ARC\%%M.C || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\XARC.EXE ^
    file dosint.obj,MAIN.obj,XARC.obj,CLI.obj,UI.obj,UIWID.obj,MENU.obj,LIST.obj,DIRS.obj,FILEBOX.obj,ARCVIEW.obj,ARCICON.obj,COMPDLG.obj,SCR.obj,GFX.obj,LIBC.obj,LIBIO.obj,FIND.obj,PMDOSPLT.obj ^
    file ARCFILE.obj,ARCPREF.obj,SZARC.obj,ZIPARC.obj,RARARC.obj,RAR3DEC.obj,RAR5ARC.obj,RARCOMN.obj,DISKARC.obj,LZMADEC.obj,CRC32.obj,ARCCRYP.obj,..\NET\TLS\aes.obj,..\NET\TLS\sha.obj,VOLIO.obj,NUMFMT.obj ^
    file CABARC.obj,MSLZARC.obj,MSZIPDEC.obj,INFLATE.obj,LZXDEC.obj,HUFFMSB.obj,QTMDEC.obj,ARCCOMP.obj,ZIPWRITE.obj,SZWRITE.obj,DEFLENC.obj,LZMAENC.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..

rem TREEVIEW is C: DiskStat, the Dobson Utilities' drive space and
rem folder-size viewer (S:\CPP\DUSOURCE\DISKSTAT), made native - the
rem used and free space as a bar (a pie with /G) and the folders with
rem their sizes.  Its screen, menu and C library are XARC's: DFORMS.H,
rem XSYS.H and INC\ from CMD\XARC, and the UI, MENU, SCR, GFX, LIBC,
rem LIBIO and FIND objects compiled there above.  Its test mode is TVTEST
rem naming a log and keys from a redirected file (XARC's SCR.C says how
rem they are written).
cd CMD\TREEVIEW
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
for %%M in (MAIN SCAN FOLDTREE USAGEBAR) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -i=..\XARC\INC -i=..\XARC %%M.C || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\TREEVIEW.EXE ^
    file dosint.obj,MAIN.obj,SCAN.obj,FOLDTREE.obj,USAGEBAR.obj,..\XARC\UI.obj,..\XARC\MENU.obj,..\XARC\SCR.obj,..\XARC\GFX.obj,..\XARC\LIBC.obj,..\XARC\LIBIO.obj,..\XARC\FIND.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..

rem SCANDISK is C: MS-DOS 6.22's ScanDisk for PM-DOS - the media
rem descriptor, the FAT copies, the directory tree, lost clusters and
rem cross-linked files, and a surface scan that moves a file out of a
rem cluster that will not read - for FAT12, FAT16 and FAT32, with long
rem file names.  Its checks began as CHKDSK's; its screens are MS-DOS
rem ScanDisk's, drawn the way EDIT's and PMD's are, and with /G the same
rem screens in a graphics mode, drawn the way DOSSHELL's are (GFX.C).
rem SCANDISK.INI (DISK\) is MS-DOS's file.  Its test mode is SDTEST and
rem keys from a redirected file, and SDBAD in the environment names
rem sectors that are to fail (VOL.C).  MKHOST.CMD in its directory
rem builds the checks as a Windows console program that works on disk
rem images, with HOSTFE.C for a front end; nothing here needs it.
cd CMD\SCANDISK
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
wasm -q jmp.asm                                 || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB ini.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB vol.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB check.c   || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB filesys.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB surface.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB undo.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB frag.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB problem.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB text.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB screen.c  || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB ui.c      || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB scr.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB gfx.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\SCANDISK.EXE ^
    file dosint.obj,jmp.obj,main.obj,ini.obj,vol.obj,..\LIB\fatent.obj,..\LIB\fatvol.obj,..\LIB\fatdir.obj,..\LIB\fatwalk.obj,check.obj,filesys.obj,surface.obj,undo.obj,frag.obj,problem.obj,text.obj,screen.obj,ui.obj,scr.obj,gfx.obj,..\LIB\scrg.obj,..\LIB\gfx.obj,..\LIB\gfxblink.obj,..\LIB\rtmem.obj,..\LIB\rtstr.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,..\LIB\rtfmt.obj,..\LIB\rt64.obj,..\LIB\rttext.obj,sys_d32.obj ^
    file ..\LIB\d32core.obj,..\LIB\d32brk.obj,..\LIB\d32dir.obj,..\LIB\d32con.obj,..\LIB\d32mouse.obj,..\LIB\d32vid.obj,..\LIB\d32disk.obj,..\LIB\d32boot.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..

rem DEFRAG is C: MS-DOS 6.22's DEFRAG for PM-DOS - every file put in one
rem piece and, with Full Optimization, all of them together at the start
rem of the drive, directories first - for FAT12, FAT16 and FAT32, with
rem long file names.  Its screen is MS-DOS DEFRAG's, measured from the
rem real program; /G is the same screen in a graphics mode.  It reads a
rem drive whole before it moves anything, and that reading is a check:
rem a drive with errors is not touched, and DEFRAG offers to run SCANDISK
rem on it.  A move goes to the disk in an order that leaves every file
rem whole wherever it is stopped (MOVE.C).  Its volume, screen and
rem graphics code is SCANDISK's.  Its test mode is DFTEST and keys from
rem a redirected file, and DFBAD in the environment names sectors that
rem are to fail (VOL.C).  MKHOST.CMD in its directory builds the moving
rem as a Windows console program that works on a disk image and can cut
rem the power at any write (SYS_NT.C: DFCRASH); nothing here needs it.
cd CMD\DEFRAG
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB main.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB vol.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB tree.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB dirs.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB move.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB optim.c   || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB text.c    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB screen.c  || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB ui.c      || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB scr.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB gfx.c     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB sys_d32.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\DEFRAG.EXE ^
    file dosint.obj,main.obj,vol.obj,..\LIB\fatvol.obj,tree.obj,dirs.obj,move.obj,optim.obj,text.obj,screen.obj,ui.obj,scr.obj,gfx.obj,..\LIB\scrg.obj,..\LIB\gfx.obj,..\LIB\gfxblink.obj,..\LIB\rtmem.obj,..\LIB\rtstr.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,..\LIB\rtfmt.obj,..\LIB\rt64.obj,..\LIB\rttext.obj,sys_d32.obj ^
    file ..\LIB\d32core.obj,..\LIB\d32brk.obj,..\LIB\d32dir.obj,..\LIB\d32con.obj,..\LIB\d32mouse.obj,..\LIB\d32vid.obj,..\LIB\d32exec.obj,..\LIB\d32disk.obj,..\LIB\d32boot.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..

rem FSCONV is C: it makes a FAT16 drive of 512MB or more a FAT32 drive
rem in place, keeping every file, and there is no way back.  It reads
rem the drive whole first and leaves one with errors alone, as DEFRAG
rem does.  What is in the way of the bigger FATs goes to free space
rem further up, in DEFRAG's order (MOVE.C), and the FAT32 tables,
rem directories and boot code are written where FAT16 does not look:
rem the drive is FAT16 until one write of sector 0 makes it FAT32
rem (NEWFAT.C).  The boot sector and stage 2 are SYS's, from
rem TOOLS\BOOTIMG.INC, which SYS's block has made by now (FSBOOT.ASM).
rem MKHOST.CMD in its directory builds the conversion as a Windows
rem console program that works on a disk image and can cut the power at
rem any write (SYS_NT.C: FCCRASH); nothing here needs it.
cd CMD\FSCONV
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
wasm -q -i=..\..\INC -i=..\..\TOOLS fsboot.asm  || goto :fail
for %%M in (main walk move newfat msg sys_d32) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\LIB -i=..\..\INC %%M.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\FSCONV.EXE ^
    file dosint.obj,main.obj,walk.obj,move.obj,newfat.obj,msg.obj,sys_d32.obj,fsboot.obj,..\LIB\fatvol.obj,..\LIB\fatent.obj,..\LIB\rtmem.obj,..\LIB\rtstr.obj,..\LIB\rtheap.obj,..\LIB\rtalloc.obj,..\LIB\rtfmt.obj,..\LIB\rt64.obj ^
    file ..\LIB\d32core.obj,..\LIB\d32brk.obj,..\LIB\d32dir.obj,..\LIB\d32disk.obj,..\LIB\d32ver.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..

echo === SETUP.EXE ===
rem SETUP is MS-DOS 6.22's Setup for PM-DOS, and it is two programs in one
rem file: the same C compiled once as a PM-DOS native program (PLAT32.C,
rem the half a Setup disk starts - it can partition, format and install)
rem and once as a 16-bit MS-DOS program (PLAT16.C, large model with Open
rem Watcom's C library - it upgrades the DOS it runs on).  The 16-bit
rem objects are named *16.OBJ so the two sets do not overwrite each
rem other, and SETUP16.EXE stays here: D32BIND puts it in front of
rem BIN\SETUP.EXE with the other stubs below.  CMD\SETUP\SETUP.H says
rem what each file is; its test mode is SETUPTEST and keys from a
rem redirected file (SCR.C).
cd CMD\SETUP
wasm -q -i=..\..\INC dosint.asm                 || goto :fail
for %%F in (main scr ui text rt inf copy bboard disk cfg undo floppy wincfg plat32) do wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 %%F.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\..\BIN\SETUP.EXE ^
    file dosint.obj,main.obj,scr.obj,ui.obj,text.obj,rt.obj,inf.obj,copy.obj,bboard.obj,disk.obj,cfg.obj,undo.obj,floppy.obj,wincfg.obj,plat32.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
for %%F in (main scr ui text rt inf copy bboard disk cfg undo floppy wincfg plat16) do wcc -q -bt=dos -ml -0 -s -os -w4 -we -fo=%%F16.obj %%F.c || goto :fail
wlink system dos name SETUP16.EXE option stack=16k ^
    file main16.obj,scr16.obj,ui16.obj,text16.obj,rt16.obj,inf16.obj,copy16.obj,bboard16.obj,disk16.obj,cfg16.obj,undo16.obj,floppy16.obj,wincfg16.obj,plat1616.obj || goto :fail
cd ..\..

echo === the MS-DOS stub, in front of every 32-bit command ===
rem Every link above wrote a bare D32 image: 'CD' at byte zero.  The
rem ones that SHIP get TOOLS\D32STUB.EXE put in front, so that real MS-DOS
rem - which runs whatever a file's first two bytes say it is - prints
rem "This application requires 32-bit DOS mode." and not whatever a
rem 32-bit image does when it is run as a .COM.  PM-DOS loads both
rem forms (PMDOS.INC, at D32_HEAD).
rem
rem The interpreter and each command is NAMED here, like the directories
rem at the top: a new one that is left out still runs on PM-DOS, and
rem ends without a word on MS-DOS.  The 32-bit programs in BIN\TESTS are
rem left bare on purpose - they are what proves the kernel still loads
rem an image with nothing in front of it.  A program with a 16-bit
rem version of its own names that .EXE to D32BIND in place of the stub.
rem
rem /T TAKES THE ZEROS OFF THE END (2026-11-29).  A C program's image
rem ended with its BSS written out as zeros - 113K of SMBSRV.EXE's 138K,
rem 619K over the set - because the linker has to reach DOSINT.ASM's
rem D32END mark behind it.  D32BIND /T cuts the mark and the zeros and
rem puts their count on the header's BSS field, which the kernel clears
rem and starts the heap behind, so the program finds the same memory.
rem An assembly command has no mark and is left as it is.  QBRUN.EXE is
rem bound WITHOUT it: Make EXE File appends the program behind QBRUN's
rem image, which finds it at d32_tail, the first byte past what the
rem linker wrote.  QBASIC.EXE never looks behind its own image and takes
rem /T like the rest.
for %%F in (CMD.EXE CHOICE.COM MORE.COM SORT.COM SYS.COM FORMAT.COM MEM.EXE FDISK.EXE MOUNT.EXE ^
  CACHE.EXE UNDELETE.EXE CDEX.EXE SHUTDOWN.EXE FIND.EXE DISKCOPY.COM DISKCOMP.COM MOVE.EXE DELTREE.EXE TREE.EXE MODE.EXE ^
  ATTRIB.EXE CHKDSK.EXE LABEL.EXE XCOPY.EXE EDIT.EXE FC.EXE ISAPNP.EXE PMD.EXE DOSSHELL.EXE QBASIC.EXE ^
  PMWRITE.EXE MPLAY.EXE CERULEAN.EXE SCANDISK.EXE DEFRAG.EXE FSCONV.EXE XARC.EXE TREEVIEW.EXE KEYB.COM HELP.EXE USB.EXE DEBUG.EXE ^
  SNTP.EXE WGET.EXE FTP.EXE TELNET.EXE NET.EXE SMBSRV.EXE IPCONFIG.EXE PING.EXE) do TOOLS\D32BIND.EXE BIN\%%F TOOLS\D32STUB.EXE /T || goto :fail
TOOLS\D32BIND.EXE BIN\QBRUN.EXE TOOLS\D32STUB.EXE || goto :fail
rem SETUP is the one with a 16-bit version of its own: the MS-DOS half
rem upgrades the DOS it runs on, the PM-DOS half installs from a Setup
rem disk.  See "SETUP" above.  It takes /T like the rest: Setup never
rem looks behind its own image, and the zeros cost Setup disk 1 25K.
TOOLS\D32BIND.EXE BIN\SETUP.EXE CMD\SETUP\SETUP16.EXE /T || goto :fail

echo === HELLO.COM (a real 16-bit .COM, for the VDM) ===
rem An ordinary real-mode DOS program.  It is not part of the kernel;
rem it is the thing the kernel has to be able to run.
cd TOOLS
wasm -q -i=..\INC hello.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\HELLO.COM file hello.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === HELLOX.EXE (a real 16-bit .EXE, for the VDM) ===
rem Three segments and a far call, so the loader has to apply the fixup
rem table for it to run at all.  "system dos" is what makes wlink emit
rem an MZ header instead of a flat image.
cd TOOLS
wasm -q -i=..\INC hellox.asm                    || goto :fail
wlink system dos name ..\BIN\TESTS\HELLOX.EXE file hellox.obj || goto :fail
cd ..

echo === ARGS.COM (what CMD.EXE hands a 16-bit program) ===
rem HELLO proves a DOS box runs; ARGS proves it was started properly -
rem tail, FCBs, entry AX and environment, all of which only exist once
rem a shell is the thing doing the starting.
cd TOOLS
wasm -q -i=..\INC args.asm                      || goto :fail
wlink form raw bin name ..\BIN\TESTS\ARGS.COM file args.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === XMSTEST.COM (extended memory, from inside the DOS box) ===
cd TOOLS
wasm -q -i=..\INC xmstest.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\XMSTEST.COM file xmstest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === A20TEST.COM (the same gate, reached through the hardware) ===
rem XMSTEST asks the driver.  This one writes port 92h and the 8042
rem directly, which is what the TSS I/O bitmap is there to catch.
cd TOOLS
wasm -q -i=..\INC a20test.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\A20TEST.COM file a20test.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === MEMPROBE.COM (what the BIOS says about memory, asked three ways) ===
rem Runs under real DOS as well, which is where its answers are the
rem BIOS's own: the 486 that reported 0K extended is explained by it.
cd TOOLS
wasm -q -i=..\INC memprobe.asm                  || goto :fail
wlink form raw bin name ..\BIN\TESTS\MEMPROBE.COM file memprobe.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === EXECTST.COM and TSRTEST.COM (a guest that starts a guest, ===
echo ===   and one that outlives the box that loaded it)           ===
cd TOOLS
wasm -q -i=..\INC exectst.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\EXECTST.COM file exectst.obj order clname CODE offset=0x100 || goto :fail
wasm -q -i=..\INC tsrtest.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\TSRTEST.COM file tsrtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === I13TEST.COM (the disk BIOS, and whether it agrees with the ===
echo ===   filesystem sitting on top of it)                         ===
cd TOOLS
wasm -q -i=..\INC i13test.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\I13TEST.COM file i13test.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === CURTEST.COM (one cursor between the BIOS and the console, ===
echo ===   or two that disagree)                                   ===
cd TOOLS
wasm -q -i=..\INC curtest.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\CURTEST.COM file curtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === DPMITEST.COM (a 16-bit DPMI client, for the host) ===
cd TOOLS
wasm -q -i=..\INC dpmitest.asm                  || goto :fail
wlink form raw bin name ..\BIN\TESTS\DPMITEST.COM file dpmitest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === DPMI24.COM (a DPMI client whose critical-error handler calls DOS) ===
cd TOOLS
wasm -q -i=..\INC dpmi24.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\DPMI24.COM file dpmi24.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === DEVTEST.COM (devices, InDOS, extended error, file stamps) ===
cd TOOLS
wasm -q -i=..\INC devtest.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\DEVTEST.COM file devtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === APITEST.COM (IOCTL, 5Ah/5Bh, TRUENAME, commit, verify, version) ===
cd TOOLS
wasm -q -i=..\INC apitest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\APITEST.COM file apitest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === LOLTEST.COM (the 52h list of lists, and the flags a guest reads) ===
rem Both of the things it checks are bridge bugs, invisible from the
rem 32-bit side: MEM walks the arena correctly because MEM is a D32
rem program and never makes the call a 16-bit tool makes.
cd TOOLS
wasm -q -i=..\INC loltest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\LOLTEST.COM file loltest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === PARKWIN.COM (the handover, with nothing to blame but us) ===
rem INT 2Fh AX=1605h with DX bit 0 set - standard mode - from a program
rem small enough to print what happened.  PM-DOS parks inside the call, so
rem every line it prints after it comes from RMDOS.  See TOOLS-PARKWIN.ASM.
cd TOOLS
wasm -q -i=..\INC parkwin.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\PARKWIN.COM file parkwin.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === PEKID.COM (a child that says so before it asks DOS) ===
cd TOOLS
wasm -q -i=..\INC pekid.asm                      || goto :fail
wlink form raw bin name ..\BIN\TESTS\PEKID.COM file pekid.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === PARKEXEC.COM (and then EXEC, which is what Windows does next) ===
rem PARKWIN proves the handover happens.  This one parks the same way and
rem then asks RMDOS to load and run a program - a .COM, a real .EXE, and
rem one that is not there - in TEXT MODE, where the answer is a printed
rem line rather than a bar painted into Windows' framebuffer.  It is
rem EXECTST.COM's run against the other DOS, on purpose: a check that
rem passes there and fails here names the difference.
cd TOOLS
wasm -q -i=..\INC parkexec.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\PARKEXEC.COM file parkexec.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === PROBE13.COM (does a write to the trace gap land at all?) ===
rem The positive control RMDBG's disk channel has never had.  It writes
rem a signature into the same gap on drive 81h either side of the park
rem and reads it back, which separates three failures that have been
rem sharing one silence: the write erroring, the write landing
rem elsewhere, and the write never leaving the emulator.
cd TOOLS
wasm -q -i=..\INC probe13.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\PROBE13.COM file probe13.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === LPTTEST.COM (is there a printer port to trace through?) ===
rem DBGSINK.INC settled that the printer channel delivered nothing and
rem that the cause was 86Box dropping lpt1_enabled out of its own
rem configuration file on exit.  That is a line in a file, not a fault
rem in the code, and the run scripts can put it back before every
rem launch - so the question is worth asking once more, with a program
rem that answers it.  A printer channel costs six OUTs a byte; the disk
rem channel costs an 8K write per DOS call and 8K of RMDOS to hold.
cd TOOLS
wasm -q -i=..\INC lpttest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\LPTTEST.COM file lpttest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === RMSPEED.COM (what does one DOS call cost?) ===
rem The instrument the empty Program Manager turned out to need.  The
rem trace build got 114 DOS calls into a Windows start-up in four
rem hundred seconds and every one of them was ordinary, so the shell is
rem not stuck on anything - it is walking its program items at a few
rem seconds a call.  This times a DOS call that touches no disk, an
rem open and close, and the whole of a profile read, and the same
rem binary runs on PM-DOS's own DOS from the prompt and on RMDOS
rem through PARKTEST.  Two numbers, one boot.
cd TOOLS
wasm -q -i=..\INC rmspeed.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\RMSPEED.COM file rmspeed.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === HNDTEST.COM (how many files can one process open?) ===
rem The unit test for 67h, which RMDOS refused until v0.55 and which is
rem why Program Manager came up with no groups: Windows had eighteen
rem files open when the shell started, the table DOS builds in the PSP
rem holds twenty, and every open of PROGMAN.INI came back "too many
rem open files".  Runs on both DOSes - the command line tests PM-DOS's,
rem PARKTEST tests RMDOS's.
cd TOOLS
wasm -q -i=..\INC hndtest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\HNDTEST.COM file hndtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === RMFSTEST.COM (does RMDOS write, name and answer like DOS?) ===
rem The first DOS session Windows started on RMDOS wrote a swap file, and
rem RMDOS turned out never to have written a second FAT16 cluster, freed
rem a chain, or created or deleted a file without damaging the entries
rem beside it.  This makes those calls - the write exactly as WINOLDAP
rem makes it, MD, CD, TRUENAME, REN, RD, 29h, 1Ch, 65h, 66h, 69h - and
rem runs on both DOSes: the command line tests PM-DOS's, PARKTEST
rem RMDOS's.  What it cannot see (the entries it never looks at, lost
rem clusters) is checked from outside the image.
cd TOOLS
wasm -q -i=..\INC rmfstest.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\RMFSTEST.COM file rmfstest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === WINDRV.EXE (a Windows 3.1 session with nobody at the keyboard) ===
rem A Win16 program, so it wants the Windows headers and not the NT ones
rem the environment usually names; INCLUDE is put back straight after.
rem Named in WIN.INI's run= line it starts a DOS program, waits, logs to
rem C:\WINDRV.TXT and exits Windows.
set PMD_INC=%INCLUDE%
set INCLUDE=%WATCOM%\H;%WATCOM%\H\WIN
cd TOOLS
wcl -zq -bt=windows -l=windows -fe=..\BIN\TESTS\WINDRV.EXE windrv.c || goto :winfail
if exist windrv.obj del windrv.obj
rem WINSWEEP runs a LIST of programs the same way, pictures each one
rem (C:\SHOTS\*.BMP) and logs to C:\SWEEP.TXT; TIMEPROB writes down every
rem clock a Windows program can see, and the DOS date and time; SPYTICK
rem hooks INT 8 and writes the interrupted CS:IP to port E9h, for a
rem program that never comes back.  See NOTES.TXT, the enhanced-mode
rem sweep of 2026-10-05.
echo === WINSWEEP.EXE, TIMEPROB.EXE, SPYTICK.EXE (the Windows sweep's tools) ===
wcl -zq -bt=windows -l=windows -fe=..\BIN\TESTS\WINSWEEP.EXE winsweep.c || goto :winfail
if exist winsweep.obj del winsweep.obj
wcl -zq -bt=windows -l=windows -fe=..\BIN\TESTS\TIMEPROB.EXE timeprob.c || goto :winfail
if exist timeprob.obj del timeprob.obj
wcl -zq -bt=windows -l=windows -fe=..\BIN\TESTS\SPYTICK.EXE spytick.c || goto :winfail
if exist spytick.obj del spytick.obj
cd ..
set INCLUDE=%PMD_INC%
set PMD_INC=

echo === SFTSCAN.COM (does the SFT actually carry the names?) ===
rem The positive control for the v0.53 SFT_NAME fix.  "Windows opened
rem the console five times instead of ten" cannot tell a scan that
rem SUCCEEDED from one that FAULTED part way through the first five,
rem and those are very different states.  This does the same scan by
rem the same rule on the same DOS, with somewhere to print it.
cd TOOLS
wasm -q -i=..\INC sftscan.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\SFTSCAN.COM file sftscan.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === XMSREPT.COM (what the XMS host offers, and WHERE) ===
rem Windows standard mode takes all its extended memory through the XMS
rem entry point, which the INT 21h trace cannot see.  This asks the host
rem the same questions and locks the largest block to learn its linear
rem address - the number that decides whether a 286 extender can use it.
cd TOOLS
wasm -q -i=..\INC xmsrept.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\XMSREPT.COM file xmsrept.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === CDXTEST.COM (the MSCDEX API, from inside a DOS box) ===
rem 16-bit ON PURPOSE and it is the whole point: the MSCDEX API is
rem answered out of the V86 monitor's INT 2Fh chain, so a 32-bit native
rem program cannot reach that path at all and a guest is the only place
rem the shim can be tested from.  Needs a disc in the drive for the two
rem read checks; without one it correctly reports not-ready.
cd TOOLS
wasm -q -i=..\INC cdxtest.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\CDXTEST.COM file cdxtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === CDATEST.COM (the MSCD001 device, and CD audio) ===
rem 16-bit for the same reason CDXTEST is, and it covers the other half
rem of the family: the calls that go TO the device rather than asking
rem about the drives.  Every audio call is one of those.  Wants a disc
rem with an audio track on it - TOOLS\MKCD.PL builds two.
cd TOOLS
wasm -q -i=..\INC cdatest.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\CDATEST.COM file cdatest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === WINTEST.COM (the swappable data area, and the Windows handshake) ===
rem 16-bit on purpose.  The 2Fh half of what it checks does not exist
rem for a 32-bit caller at all, and the 5D06h half is served through
rem the same bridge that got 52h wrong - see LOLTEST above.
cd TOOLS
wasm -q -i=..\INC wintest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\WINTEST.COM file wintest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === SDSTAT.COM (what the SMARTDRV interface answers) ===
rem For a DOS box under Windows, where RMCACHE.SYS's cache answers INT
rem 2Fh 4A10h; against a real SMARTDRV 4.x it prints the same lines,
rem which is the comparison.  See DOS\RMCACHE.INC.
cd TOOLS
wasm -q -i=..\INC sdstat.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\SDSTAT.COM file sdstat.obj order clname CODE offset=0x100 || goto :fail
wasm -q -i=..\INC ticks.asm                      || goto :fail
wlink form raw bin name ..\BIN\TESTS\TICKS.COM file ticks.obj order clname CODE offset=0x100 || goto :fail
rem MOVEPROB times a 2K move to extended memory and back, by INT 15h
rem 87h and by XMS 0Bh, from a DOS box or a prompt: the number RMCACHE's
rem choice of mover under WIN386 rests on.  A 16-bit DOS program.
wcl -zq -bt=dos -ms -fe=..\BIN\TESTS\MOVEPROB.EXE moveprob.c || goto :fail
rem DSPTEST runs MODE CON CP and CHCP and reads the font back out of the
rem card, for TOOLS\RUNTESTS.PS1: every row without DISPLAY.SYS, and
rem the display rows with it.  A 16-bit DOS .COM: it parks the kernel
rem and runs itself on RMDOS, and the park starts only a .COM.
wcl -zq -bt=com -mt -fe=..\BIN\TESTS\DSPTEST.COM dsptest.c || goto :fail
rem STDSHR puts its standard handles on files - two of them on one -
rem and runs STDSHR32, a 32-bit program, which writes and reads and
rem dups through them; STDSHR /D runs itself as the child instead, a
rem DOS program as on MS-DOS, and the two outputs agree.  For
rem TOOLS\RUNTESTS.PS1: a 16-bit .COM and a native program.
wcl -zq -bt=com -mt -fe=..\BIN\TESTS\STDSHR.COM stdshr.c || goto :fail
wasm -q -i=..\INC stdshr32.asm                   || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\STDSHR32.EXE file stdshr32.obj || goto :fail
cd ..

echo === RMDOS.SYS (the real-mode DOS PM-DOS leaves behind) ===
rem The one thing in this tree that is not part of PM-DOS and does not
rem run on it.  A separate 16-bit program, loaded into the DOS box's
rem arena just before the kernel drops out of protected mode, whose
rem whole job is to be the DOS underneath something that has taken the
rem machine.  See INC\RMDOS.INC for why it cannot be a shim.
rem %DEFS% reaches this one too, and it is the only file outside the
rem kernel that wants it: DBG_LPT switches on DOS\RMDBG.INC, the trace
rem for the side of the handover where nothing of PM-DOS is running.
cd DOS
wasm -q -i=..\INC %DEFS% rmdos.asm                || goto :fail
rem offset=0x0 EVEN THOUGH THE IMAGE IS ORG'd AT RM_ORG.  wlink pads
rem down to the offset it is given rather than starting the file at
rem the ORG, so RMDOS.SYS is a picture of the whole segment and its
rem first sixteen bytes are filler.  That is left alone deliberately -
rem it keeps file offset and segment offset the same number, which is
rem what every dump of this file assumes - and park_loadrm seeks past
rem them.  It has to: in the HMA those sixteen bytes are the ROM.
wlink form raw bin option offset=0x0 name ..\BIN\RMDOS.SYS file rmdos.obj || goto :fail
cd ..
rem park_loadrm takes one 64K segment and wants PARK_SLACK's 256 bytes
rem of it past the image, so a bigger file links and is then refused
rem at every park with error 0Dh - which is what a trace build that
rem had grown past it did, silently, until this line (2026-10-23).
TOOLS\FSIZE.EXE -max 65280 BIN\RMDOS.SYS "the 64K park_loadrm takes, less PARK_SLACK" || goto :fail

echo === RMCD.SYS (the CD-ROM while Windows has the machine) ===
rem A redirector, as MSCDEX is, loaded by the park after RMDOS's 64K when
rem the kernel has a CD-ROM on an IDE channel: the kernel's own reader
rem is 32-bit and does not run while it is parked.  A raw image from
rem offset 0, the start of its room.  See DOS\RMCD.ASM.
cd DOS
wasm -q -i=..\INC rmcd.asm                         || goto :fail
wlink form raw bin option offset=0x0 name ..\BIN\RMCD.SYS file rmcd.obj || goto :fail
cd ..

echo === RMCACHE.SYS (the disk cache while Windows has the machine) ===
rem RMDOS's sector cache and SMARTDRV's INT 2Fh 4A10h, a file of its own
rem since 2026-12-09: the park loads it into a block after RMDOS's 64K
rem and RMCD.SYS's room, its tables after it in the same block, and
rem RMDOS calls it through a table of far entries.  Without it there is
rem no cache under Windows.  A raw image from offset 0.  See
rem DOS\RMCACHE.ASM and DOS\RMCLINK.INC.
cd DOS
wasm -q -i=..\INC rmcache.asm                      || goto :fail
wlink form raw bin option offset=0x0 name ..\BIN\RMCACHE.SYS file rmcache.obj || goto :fail
cd ..
rem Its block is conventional memory in every DOS box under Windows, with
rem the tables, all in one segment: 4096 is RCC_IMGMAX (INC\RMDOS.INC),
rem the most image that leaves room for the largest cache's tables
rem (RMC_MAXKB).  RMCACHE.ASM and the park check the same number.
TOOLS\FSIZE.EXE -max 4096 BIN\RMCACHE.SYS "RCC_IMGMAX: room for the largest cache's tables after it in one segment" || goto :fail

echo === RMTEST.COM (a DOS program with no PM-DOS underneath it) ===
rem Runs on RMDOS, in real mode, after the handover.  Every INT 21h it
rem makes is answered by RMDOS.SYS rather than by the kernel.
cd TOOLS
wasm -q -i=..\INC rmtest.asm                       || goto :fail
wlink form raw bin name ..\BIN\TESTS\RMTEST.COM file rmtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === RMFIND.COM (4Eh and 4Fh, asked what File Manager asks) ===
rem The other program that runs with no PM-DOS underneath it.  RMDOS's
rem find-first and find-next went in written and never executed, and
rem the first caller they ever had was Windows' File Manager, which
rem cannot say what it asked for.  Run it with PARKTEST \RMFIND.COM.
cd TOOLS
wasm -q -i=..\INC rmfind.asm                       || goto :fail
wlink form raw bin name ..\BIN\TESTS\RMFIND.COM file rmfind.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === PARKTEST.EXE (asking the kernel to leave) ===
rem Native, 32-bit, ring 3 - and it is still standing after the
rem processor has been in real mode and another kernel has owned the
rem interrupt table.  That is the whole test.
cd TOOLS
wasm -q -i=..\INC parktest.asm                     || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\PARKTEST.EXE file parktest.obj || goto :fail
cd ..

echo === KBTEST.COM (a 16-bit program asking the BIOS for a keystroke) ===
rem Interactive, and unavoidably so: the bug it exists for is a HANG,
rem and the only way to prove a key arrives is to press one.  Every
rem wait in it is bounded by the tick count, so it reports the hang
rem instead of becoming it.
cd TOOLS
wasm -q -i=..\INC kbtest.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\KBTEST.COM file kbtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === INT9TEST.COM (a DOS box hooking the keyboard INTERRUPT) ===
rem KBTEST asks whether the BIOS buffer gets filled; this asks whether
rem the box gets IRQ 1 at all, which is the question every full-screen
rem program that hooks INT 09h is really asking.  Interactive, and
rem bounded by the tick count for the reason KBTEST is.
cd TOOLS
wasm -q -i=..\INC int9test.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\INT9TEST.COM file int9test.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === ALLOCTST.COM (does a program's memory come back?) ===
rem The leak this exists for is silent - a largest-free-block that
rem shrinks - so it asks in one run by being both halves: the parent
rem measures, EXECs ITSELF as a child that allocates and exits without
rem freeing, and measures again.
cd TOOLS
wasm -q -i=..\INC alloctst.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\ALLOCTST.COM file alloctst.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === NLSTEST.COM (the country, as 38h, 65h and 66h tell it) ===
rem What COUNTRY= changes, printed and not judged: RUNTESTS keeps an
rem answer for the United States, and TOOLS\NLSTESTS.PS1 one for each
rem COUNTRY= line it boots with.
cd TOOLS
wasm -q nlstest.asm                             || goto :fail
wlink form raw bin name ..\BIN\TESTS\NLSTEST.COM file nlstest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === KBLTEST.COM (keys pressed by scan code, through every layout) ===
rem Presses keys with 21h/F1h AL=23h and prints what INT 16h reads,
rem with INT 09h alone and with a handler of its own passing each key
rem on.  The answers are the US keyboard's until KEYB has run.
cd TOOLS
wasm -q kbltest.asm                             || goto :fail
wlink form raw bin name ..\BIN\TESTS\KBLTEST.COM file kbltest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === BRKTEST.COM, BRK32.EXE (BREAK, and the Ctrl+C nobody is reading) ===
rem When a ^C is looked for with BREAK OFF and with it ON, from a DOS
rem box and from a native program, and Ctrl-Break as the BIOS has it.
cd TOOLS
wasm -q brktest.asm                             || goto :fail
wlink form raw bin name ..\BIN\TESTS\BRKTEST.COM file brktest.obj order clname CODE offset=0x100 || goto :fail
wasm -q -i=..\INC brk32.asm                     || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\BRK32.EXE file brk32.obj || goto :fail
cd ..

echo === LOCKTEST.COM (Caps, Num and Scroll Lock: the bits, the lights, the keys) ===
rem Presses the three lock keys with 21h/F1h AL=23h and prints 40:17,
rem the lights as 40:97 has them once the keyboard has acknowledged
rem them, and what the keypad and a letter then type.
cd TOOLS
wasm -q locktest.asm                            || goto :fail
wlink form raw bin name ..\BIN\TESTS\LOCKTEST.COM file locktest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === CTRYDMP.COM (the country block as bytes, for diffing) ===
cd TOOLS
wasm -q -i=..\INC ctrydmp.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\CTRYDMP.COM file ctrydmp.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === MCBTEST.COM (the memory arena, walked the way MEM walks it) ===
rem The other half of the LOLTEST lesson: PM-DOS's own MEM is a D32
rem program and asks 21h/F1h, so the chain a 16-bit program follows by
rem hand had nothing looking at it at all.
cd TOOLS
wasm -q -i=..\INC mcbtest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\MCBTEST.COM file mcbtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === FCBTEST.COM (the file control block API, all sixteen calls) ===
rem A 16-bit program on purpose: an FCB is a pointer, so every call in
rem here is also a test of the bridge that flattens one - and 29h is
rem the only DOS call whose answer IS a pointer register, which the
rem bridge had never had to carry outwards before.
cd TOOLS
wasm -q -i=..\INC fcbtest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\FCBTEST.COM file fcbtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === BUFTEST.COM (what a DOS call may be told to write on) ===
rem 16-bit, and it has to be: the hole it measures is made of the
rem arithmetic that turns a segment:offset into a flat address, and a
rem native program's pointers never go through it.
cd TOOLS
wasm -q -i=..\INC buftest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\BUFTEST.COM file buftest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === CFGTEST.COM (what CONFIG.SYS actually did) ===
rem 16-bit, because the statements it measures are all about a
rem DOS box: conventional handles, drive letters, an environment
rem copied below 1MB, and a real-mode TSR.
cd TOOLS
wasm -q -i=..\INC cfgtest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\CFGTEST.COM file cfgtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === CACHETST.COM (the disk cache, through the SMARTDRV API) ===
rem 16-bit for exactly CDXTEST's reason: INT 2Fh AX=4A10h is answered
rem out of the V86 monitor's own 2Fh chain, so a DOS box is the only
rem place the interface can be asked from at all.
cd TOOLS
wasm -q -i=..\INC cachetst.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\CACHETST.COM file cachetst.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === VFTEST.COM (the clean-shutdown flag, kernel and disk) ===
rem 16-bit so that the disk is read the way a DOS program reads it,
rem 21h/7305h through the DOS box.  VFTEST HANG is for a rig: a file
rem left half written, and the machine stopped for the plug to be
rem pulled on.
cd TOOLS
wasm -q -i=..\INC vftest.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\VFTEST.COM file vftest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === SHARETST.COM (file sharing and record locking, SHARE's rules) ===
rem 16-bit for the same reason: the first thing a program asks SHARE
rem is INT 2Fh AX=1000h.
cd TOOLS
wasm -q -i=..\INC sharetst.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\SHARETST.COM file sharetst.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === UMBTEST.COM (upper memory, from inside a DOS box) ===
rem 16-bit, and it has to be: a native program runs in a segment based
rem at its own slot and cannot see a UMB at all, let alone the MCB
rem chain that describes one.
cd TOOLS
wasm -q -i=..\INC umbtest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\UMBTEST.COM file umbtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === EMSTEST.COM (expanded memory, and whether the windows work) ===
rem The checks that matter here write through the page frame and read
rem back: a manager that only remembers what 44h told it passes every
rem test built out of return codes and maps nothing.
cd TOOLS
wasm -q -i=..\INC emstest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\EMSTEST.COM file emstest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === EMS4TEST.COM (the LIM 4.0 functions, 4Fh-5Dh) ===
rem The same rule as EMSTEST: where there is memory to look at, the
rem check looks at it - a handle that grew or moved, the bytes 57h
rem moved, the map a 56h target sees and the one its caller gets back.
cd TOOLS
wasm -q -i=..\INC ems4test.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\EMS4TEST.COM file ems4test.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === I24TEST.COM (a DOS box's OWN INT 24h handler) ===
rem 16-bit, and it has to be: a native program's 25h writes the IDT
rem and a guest's writes the real-mode IVT, and only one of those two
rem tables had ever been read.  R3TEST covers the other one.
cd TOOLS
wasm -q -i=..\INC i24test.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\I24TEST.COM file i24test.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === DEVCRIT.EXE (a character device that says no, and INT 24h) ===
rem Needs TESTDEV.SYS loaded: TESTDEV is the only device in the
rem machine that can be made to fail on purpose, and until v0.41 a
rem character driver's error status had nowhere to go.  NATIVE, and it
rem has to be - a 16-bit guest's 25h writes the real-mode IVT and the
rem kernel raises INT 24h through the IDT.
cd TOOLS
wasm -q -i=..\INC devcrit.asm                    || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\DEVCRIT.EXE file devcrit.obj || goto :fail
cd ..

echo === VFYTEST.EXE (does VERIFY verify?) ===
rem Needs TESTBLK.SYS loaded.  A verified write can only be tested
rem against a sector that reads back differently from what was
rem written, and nothing in this machine could be made to - so the RAM
rem disk has a poisoned-sector hook in it that arms on a signature and
rem lies exactly once.
cd TOOLS
wasm -q -i=..\INC vfytest.asm                    || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\VFYTEST.EXE file vfytest.obj || goto :fail
cd ..

echo === IDETEST.EXE (bus-master DMA and 32-bit PIO) ===
rem Reports what the IDE controller is and how each disk is being
rem talked to, then checks that a run of sectors read in ONE transfer
rem - several descriptors, a 64K boundary in the middle - is the same
rem run read one sector at a time.  Needs an ATA disk, and says so
rem plainly on a machine that has none rather than failing.
cd TOOLS
wasm -q -i=..\INC idetest.asm                    || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\IDETEST.EXE file idetest.obj || goto :fail
cd ..

echo === HWPROBE.EXE (what the mouse and IDE probes read at boot) ===
rem Prints the log PMIO keeps of its two boot-time probes.  It is for
rem the machine where a mouse or a CD-ROM drive was NOT found: that
rem leaves nothing to ask about afterwards, and this is what was read.
cd TOOLS
wasm -q -i=..\INC hwprobe.asm                    || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\HWPROBE.EXE file hwprobe.obj || goto :fail
cd ..

echo === AHCITEST.EXE (what the AHCI driver found on the SATA ports) ===
rem Prints the report the kernel keeps of the AHCI adapter and each of
rem its ports: for the machine whose SATA disk is still being read
rem through the BIOS, this says which step stopped it.
cd TOOLS
wasm -q -i=..\INC ahcitest.asm                   || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\AHCITEST.EXE file ahcitest.obj || goto :fail
cd ..

echo === F32TEST.COM (the FAT32 API family: 7302h, 7304h, 7305h) ===
cd TOOLS
wasm -q -i=..\INC f32test.asm                    || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\F32TEST.COM file f32test.obj || goto :fail
cd ..

echo === FNDTEST.EXE (4Eh/714Eh errors, 32 find handles and the 4Ch sweep) ===
cd TOOLS
wasm -q -i=..\INC fndtest.asm                    || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\FNDTEST.EXE file fndtest.obj || goto :fail
cd ..

echo === EXECLEAK.EXE (a failed EXEC gives the kernel stack back) ===
cd TOOLS
wasm -q -i=..\INC execleak.asm                   || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\EXECLEAK.EXE file execleak.obj || goto :fail
cd ..

echo === SLOTTEST.EXE (every EXEC level in a slot of its own) ===
cd TOOLS
wasm -q -i=..\INC slottest.asm                   || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\SLOTTEST.EXE file slottest.obj || goto :fail
cd ..

echo === BIGMEM.EXE (a native program with more than 512K) ===
cd TOOLS
wasm -q -i=..\INC bigmem.asm                     || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\BIGMEM.EXE file bigmem.obj || goto :fail
cd ..

echo === VBETEST.EXE (VBE and the linear frame buffer, for a native program) ===
rem 21h/F1h AL=1Fh and SEL_VBE.  VBETEST /S shows a picture in a VBE
rem mode until a key is pressed, for a look at a real card.
cd TOOLS
wasm -q -i=..\INC vbetest.asm                    || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\VBETEST.EXE file vbetest.obj || goto :fail
cd ..

echo === TESTBLK.SYS (a BLOCK device driver: a 32K RAM disk) ===
rem The block half of DEVICE= is a different job from the character
rem half - a unit is a drive letter, not a name - and this is what it
rem was written against.  No offset= : a .SYS is loaded at paragraph
rem zero of wherever it lands.
cd TOOLS
wasm -q -i=..\INC testblk.asm                  || goto :fail
wlink form raw bin name ..\BIN\TESTS\TESTBLK.SYS file testblk.obj order clname CODE || goto :fail
cd ..

echo === TESTDEV.SYS (a device driver to load with DEVICE=) ===
rem A real 16-bit character driver, and the only way to find out
rem whether DEVICE= works: its INIT prints through INT 21h, which is a
rem DOS call made from inside a driver before there is a shell.
rem Linked at offset 0 - a .SYS is a raw image whose header is byte 0,
rem not a .COM with a PSP in front of it.
cd TOOLS
wasm -q -i=..\INC testdev.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\TESTDEV.SYS file testdev.obj order clname CODE || goto :fail
cd ..

echo === ANSITEST.COM (ANSI.SYS's sequences, a case at a time) ===
rem Writes each case and records the screen, the cursor and the input it
rem gave back; TOOLS\ANSICMP.PL compares two runs, and the answer is a
rem run under MS-DOS with Microsoft's ANSI.SYS.  The recipe is in
rem NOTES.TXT ("ANSI.SYS").  Not in RUNTESTS: it wants ANSI.SYS loaded.
cd TOOLS
wasm -q ansitest.asm                             || goto :fail
wlink form raw bin name ..\BIN\TESTS\ANSITEST.COM file ansitest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === SVTEST.COM and SVDEV.SYS (what SETVER makes 30h say) ===
rem SVTEST prints what 30h, 3306h and PSP+40h say; copied as SVKID.COM
rem with SVKID.COM in SETVER's table it shows the table at work, and
rem SVTEST /F C:\SVKID.COM shows EXEC's lookup.  SVDEV.SYS prints to
rem LPT1 what 30h told it during its INIT.  The recipe is in NOTES.TXT
rem ("SETVER").  Neither is in RUNTESTS: both want a SETVER.EXE with
rem their names in its table, loaded by CONFIG.SYS.
cd TOOLS
wasm -q svtest.asm                               || goto :fail
wlink form raw bin name ..\BIN\TESTS\SVTEST.COM file svtest.obj order clname CODE offset=0x100 || goto :fail
wasm -q svdev.asm                                || goto :fail
wlink form raw bin name ..\BIN\TESTS\SVDEV.SYS file svdev.obj order clname CODE || goto :fail
cd ..

echo === IOCDEV.SYS (a driver spoken to as WfW speaks to IFSHLP.SYS) ===
rem The rest of what DOS sends a character driver - IOCTL read and
rem write, open and close, the generic IOCTL - and the eight-byte
rem handshake IFSMGR.386 makes with IFSHLP.SYS.  DRVTEST.COM asks it
rem all of that.  Linked at offset 0, as TESTDEV.SYS is.
cd TOOLS
wasm -q -i=..\INC iocdev.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\IOCDEV.SYS file iocdev.obj order clname CODE || goto :fail
cd ..

echo === DRVTEST.COM (IOCDEV.SYS, asked on both sides of the handover) ===
rem Needs IOCDEV.SYS loaded by CONFIG.SYS.  Asks it everything on the
rem kernel, then parks the kernel with its own path so that RMDOS runs
rem it again, and prints what that copy found.
cd TOOLS
wasm -q -i=..\INC drvtest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\DRVTEST.COM file drvtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === CDSTEST.COM (the current directory array, on both DOSes) ===
rem The array 52h names, read as a DOS program reads it - on the
rem kernel, then on RMDOS through a park, as DRVTEST does.
cd TOOLS
wasm -q -i=..\INC cdstest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\CDSTEST.COM file cdstest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === NETTEST.COM (a redirector of its own, on the DOS under Windows) ===
rem Parks the kernel with its own path, as CDSTEST does; on RMDOS it
rem takes a free letter the way IFSMGR.386 does, hooks INT 2Fh, and
rem checks every 11xxh call RMDOS makes for it (DOS\RMNET.INC).
cd TOOLS
wasm -q -i=..\INC nettest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\NETTEST.COM file nettest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === NDTEST.SYS (a 32-BIT driver, loaded by DEVICE=) ===
rem The native counterpart of TESTDEV.SYS (INC\NDRV.INC).  Linked TWICE,
rem at 0 and at 10000000h: every dword that moved between the two is
rem an address, and D32DRV writes those offsets after the image as its
rem relocation table, with DRVSTUB.BIN in front - which is how every
rem 32-bit driver is built.  The kernel adds where it landed to each.
cd TOOLS
wasm -q -i=..\INC ndtest.asm                     || goto :fail
wlink form raw bin option offset=0x0 name ndtest0.bin file ndtest.obj || goto :fail
wlink form raw bin option offset=0x10000000 name ndtest1.bin file ndtest.obj || goto :fail
cd ..
TOOLS\D32DRV.EXE BIN\TESTS\NDTEST.SYS TOOLS\DRVSTUB.BIN TOOLS\NDTEST0.BIN TOOLS\NDTEST1.BIN || goto :fail

echo === NDRVTEST.EXE (the 32-bit drivers, asked through 21h/F1h) ===
rem Needs NDTEST.SYS loaded by CONFIG.SYS with /I:11.  Asks the kernel
rem what it loaded, asks NDTEST for its report, then parks the kernel
rem with HELLO.COM on the far side and asks again, to count PARK.
cd TOOLS
wasm -q -i=..\INC ndrvtest.asm                   || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\NDRVTEST.EXE file ndrvtest.obj || goto :fail
cd ..

echo === the shared base for the card drivers (DRV\NETCORE.C) ===
rem The first 32-bit drivers written in C.  DRV\NDSTART.ASM is a driver's
rem start and its face to the kernel.  The link orders the C classes as a
rem command's are ordered, with D32END last so that wlink writes the BSS
rem out; then twice, at 0 and at 10000000h, and D32DRV puts the two
rem together, as NDTEST.SYS above - and takes the BSS out of the file
rem again, into the header's BSS field, which the kernel's loader clears.
rem EVERY C DRIVER is compiled with -zm, each function in a segment of
rem its own, and linked with "option eliminate", which leaves out every
rem function nothing linked calls: the PCI calls in an ISA card's
rem NETCORE, the interrupt probe in every card but NE2000's and WD80X3's,
rem and so on in any object built with -zm.  What is kept is what the data
rem reaches - the driver table (nd_table, DATA) names NDSTART's entries,
rem whose segment holds the D32 header - so a driver with no data of
rem its own would lose everything, and D32DRV would refuse the empty
rem image.  Not for NDTEST, RAMDISK and X87EMU: one assembly segment
rem each, or C with no data (X87EMU), and nothing to drop.
rem Every card is NDSTART.ASM + NETCORE.C (the queue, the counts, the
rem DEVICE= line, the PCI bus, the four NIC_ functions) + the chip's
rem own source.  The two shared objects are built once here and linked
rem into each driver below, with DP8390.C (the 8390 chip) for NE2000.SYS
rem and WD80X3.SYS, and NETSAY.C (lines built for saying) for the drivers
rem with lines of their own.
rem NDPMVER.ASM is nds_pmneeds, the "Incorrect PM-DOS version" check,
rem linked behind NDSTART into SMBFS.SYS, TCPIP.SYS and NETBEUI.SYS.
cd DRV
wasm -q -i=..\INC -fo=ndstart.obj NDSTART.ASM    || goto :fail
wasm -q -i=..\INC -fo=ndpmver.obj NDPMVER.ASM    || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\INC netcore.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\INC dp8390.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\INC netsay.c || goto :fail
cd ..

echo === NE2000.SYS (NE1000, NE2000, RTL8019AS, RTL8029AS: the 8390 behind ports) ===
rem The first card driver of the network stack (INC\NIC.INC), and the
rem first written; on the shared base since the C review, with DP8390.C
rem (the chip) as WD80X3.SYS has it.
cd DRV\NE2000
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. ne2000.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name ne2000_0.bin file ..\ndstart.obj,..\netcore.obj,ne2000.obj,..\dp8390.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name ne2000_1.bin file ..\ndstart.obj,..\netcore.obj,ne2000.obj,..\dp8390.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\NE2000.SYS TOOLS\DRVSTUB.BIN DRV\NE2000\NE2000_0.BIN DRV\NE2000\NE2000_1.BIN || goto :fail

echo === RTL8139.SYS (Realtek RTL8139 Fast Ethernet, PCI) ===
cd DRV\RTL8139
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. rtl8139.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name rtl8139_0.bin file ..\ndstart.obj,..\netcore.obj,rtl8139.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name rtl8139_1.bin file ..\ndstart.obj,..\netcore.obj,rtl8139.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\RTL8139.SYS TOOLS\DRVSTUB.BIN DRV\RTL8139\rtl8139_0.bin DRV\RTL8139\rtl8139_1.bin || goto :fail

echo === PCNET.SYS (AMD PCnet-PCI, the Lance family, PCI) ===
cd DRV\PCNET
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. pcnet.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name pcnet_0.bin file ..\ndstart.obj,..\netcore.obj,pcnet.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name pcnet_1.bin file ..\ndstart.obj,..\netcore.obj,pcnet.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\PCNET.SYS TOOLS\DRVSTUB.BIN DRV\PCNET\pcnet_0.bin DRV\PCNET\pcnet_1.bin || goto :fail

echo === TULIP.SYS (DEC 21x4x Tulip, PCI) ===
cd DRV\TULIP
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. tulip.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name tulip_0.bin file ..\ndstart.obj,..\netcore.obj,tulip.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name tulip_1.bin file ..\ndstart.obj,..\netcore.obj,tulip.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\TULIP.SYS TOOLS\DRVSTUB.BIN DRV\TULIP\tulip_0.bin DRV\TULIP\tulip_1.bin || goto :fail

echo === E1000.SYS (Intel 8254x gigabit family, PCI; memory mapped) ===
cd DRV\E1000
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. e1000.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name e1000_0.bin file ..\ndstart.obj,..\netcore.obj,e1000.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name e1000_1.bin file ..\ndstart.obj,..\netcore.obj,e1000.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\E1000.SYS TOOLS\DRVSTUB.BIN DRV\E1000\e1000_0.bin DRV\E1000\e1000_1.bin || goto :fail

echo === EEPRO100.SYS (Intel 8255x PRO/100, PCI; command blocks) ===
cd DRV\EEPRO100
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. eepro100.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name eepro_0.bin file ..\ndstart.obj,..\netcore.obj,eepro100.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name eepro_1.bin file ..\ndstart.obj,..\netcore.obj,eepro100.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\EEPRO100.SYS TOOLS\DRVSTUB.BIN DRV\EEPRO100\eepro_0.bin DRV\EEPRO100\eepro_1.bin || goto :fail

echo === EL3C509.SYS (3Com EtherLink III, ISA; written, Charlie's card) ===
cd DRV\EL3C509
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. el3c509.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name el3c509_0.bin file ..\ndstart.obj,..\netcore.obj,..\netsay.obj,el3c509.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name el3c509_1.bin file ..\ndstart.obj,..\netcore.obj,..\netsay.obj,el3c509.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\EL3C509.SYS TOOLS\DRVSTUB.BIN DRV\EL3C509\el3c509_0.bin DRV\EL3C509\el3c509_1.bin || goto :fail

echo === EL3C515.SYS (3Com Fast EtherLink ISA, 10/100; written, Charlie's card) ===
cd DRV\EL3C515
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. el3c515.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name el3c515_0.bin file ..\ndstart.obj,..\netcore.obj,..\netsay.obj,el3c515.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name el3c515_1.bin file ..\ndstart.obj,..\netcore.obj,..\netsay.obj,el3c515.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\EL3C515.SYS TOOLS\DRVSTUB.BIN DRV\EL3C515\el3c515_0.bin DRV\EL3C515\el3c515_1.bin || goto :fail

echo === WD80X3.SYS (WD/SMC shared-memory 8390, ISA: WD8003, WD8013) ===
cd DRV\WD80X3
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. wd80x3.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name wd80x3_0.bin file ..\ndstart.obj,..\netcore.obj,wd80x3.obj,..\dp8390.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name wd80x3_1.bin file ..\ndstart.obj,..\netcore.obj,wd80x3.obj,..\dp8390.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\WD80X3.SYS TOOLS\DRVSTUB.BIN DRV\WD80X3\wd80x3_0.bin DRV\WD80X3\wd80x3_1.bin || goto :fail

echo === EL3C90X.SYS (3Com 3C90x EtherLink XL, PCI; written, Charlie's card) ===
cd DRV\EL3C90X
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. el3c90x.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name el3c90x_0.bin file ..\ndstart.obj,..\netcore.obj,el3c90x.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name el3c90x_1.bin file ..\ndstart.obj,..\netcore.obj,el3c90x.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\EL3C90X.SYS TOOLS\DRVSTUB.BIN DRV\EL3C90X\el3c90x_0.bin DRV\EL3C90X\el3c90x_1.bin || goto :fail

echo === IGB.SYS (Intel 82575/82576/82580/I350/I210/I211 and I225/I226 2.5G, PCIe) ===
cd DRV\IGB
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. igb.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name igb_0.bin file ..\ndstart.obj,..\netcore.obj,igb.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name igb_1.bin file ..\ndstart.obj,..\netcore.obj,igb.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\IGB.SYS TOOLS\DRVSTUB.BIN DRV\IGB\igb_0.bin DRV\IGB\igb_1.bin || goto :fail

echo === RTL8169.SYS (Realtek RTL8169/8110/8111/8168/810x and RTL8125 2.5G; written) ===
cd DRV\RTL8169
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. rtl8169.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name rtl8169_0.bin file ..\ndstart.obj,..\netcore.obj,..\netsay.obj,rtl8169.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name rtl8169_1.bin file ..\ndstart.obj,..\netcore.obj,..\netsay.obj,rtl8169.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\RTL8169.SYS TOOLS\DRVSTUB.BIN DRV\RTL8169\rtl8169_0.bin DRV\RTL8169\rtl8169_1.bin || goto :fail

echo === IXGBE.SYS (Intel 82598/82599/X540/X550 10 gigabit, PCIe; written) ===
cd DRV\IXGBE
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. ixgbe.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name ixgbe_0.bin file ..\ndstart.obj,..\netcore.obj,..\netsay.obj,ixgbe.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name ixgbe_1.bin file ..\ndstart.obj,..\netcore.obj,..\netsay.obj,ixgbe.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\IXGBE.SYS TOOLS\DRVSTUB.BIN DRV\IXGBE\ixgbe_0.bin DRV\IXGBE\ixgbe_1.bin || goto :fail

echo === EXP16.SYS (Intel EtherExpress 16, ISA, i82586; written, Charlie's card) ===
cd DRV\EXP16
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. exp16.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name exp16_0.bin file ..\ndstart.obj,..\netcore.obj,..\netsay.obj,exp16.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name exp16_1.bin file ..\ndstart.obj,..\netcore.obj,..\netsay.obj,exp16.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\EXP16.SYS TOOLS\DRVSTUB.BIN DRV\EXP16\exp16_0.bin DRV\EXP16\exp16_1.bin || goto :fail

echo === VIRTIO.SYS (the virtio network device of QEMU, KVM and VirtualBox, legacy and modern) ===
cd DRV\VIRTIO
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. virtio.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name virtio_0.bin file ..\ndstart.obj,..\netcore.obj,virtio.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name virtio_1.bin file ..\ndstart.obj,..\netcore.obj,virtio.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\VIRTIO.SYS TOOLS\DRVSTUB.BIN DRV\VIRTIO\virtio_0.bin DRV\VIRTIO\virtio_1.bin || goto :fail

echo === VMXNET3.SYS (VMware's vmxnet3: Workstation, Player, Fusion, ESXi; QEMU) ===
cd DRV\VMXNET3
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. vmxnet3.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name vmxnet3_0.bin file ..\ndstart.obj,..\netcore.obj,vmxnet3.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name vmxnet3_1.bin file ..\ndstart.obj,..\netcore.obj,vmxnet3.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\VMXNET3.SYS TOOLS\DRVSTUB.BIN DRV\VMXNET3\vmxnet3_0.bin DRV\VMXNET3\vmxnet3_1.bin || goto :fail

echo === TCPIP.SYS (the TCP/IP stack: ARP, IP, ICMP, UDP, DHCP, DNS, TCP) ===
rem The stack rides on a loaded card driver (NDS_NICCALL) and answers
rem the socket functions on 21h/F1h AL=26h (INC\SOCKET.H).  It is a
rem 32-bit driver like the cards - DRV\NDSTART.ASM in front - but it is
rem not a card, so it links NDSTART alone, not NETCORE.
rem It also grows a kernel-side TLS socket (SOCK_TLS): the vendored NSTLS
rem core (built above in CMD\NET\TLS) links in behind a tiny driver C
rem runtime (TLSRT, malloc/free over one arena pool - a driver cannot call
rem DOS like PMCLIB) and a stack switch (TLSSTK) that runs the handshake
rem crypto on a big private stack, since the WfW bridge's scratch stack is
rem far too small.  WINSOCK.DLL's port map opens 443 as TLS transparently.
rem TCPSVC bridges the two kernel services only this driver uses
rem (NDS_READFILE for TCPIP.INI and CACERT.BND, NDS_STAMP for the date).
cd DRV\TCPIP
wasm -q tlsstk.asm || goto :fail
wasm -q -i=..\..\INC tcpsvc.asm || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC tlsrt.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. -i=..\..\CMD\NET\TLS tcpip.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name tcpip_0.bin ^
    file ..\ndstart.obj,..\ndpmver.obj,tcpip.obj,tlsrt.obj,tlsstk.obj,tcpsvc.obj,..\..\CMD\NET\TLS\aes.obj,..\..\CMD\NET\TLS\gcm.obj,..\..\CMD\NET\TLS\sha.obj,..\..\CMD\NET\TLS\sha512.obj,..\..\CMD\NET\TLS\prf.obj,..\..\CMD\NET\TLS\bignum.obj,..\..\CMD\NET\TLS\rsa.obj,..\..\CMD\NET\TLS\ecp.obj,..\..\CMD\NET\TLS\rng.obj,..\..\CMD\NET\TLS\x509.obj,..\..\CMD\NET\TLS\tlsrec.obj,..\..\CMD\NET\TLS\tlshs.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name tcpip_1.bin ^
    file ..\ndstart.obj,..\ndpmver.obj,tcpip.obj,tlsrt.obj,tlsstk.obj,tcpsvc.obj,..\..\CMD\NET\TLS\aes.obj,..\..\CMD\NET\TLS\gcm.obj,..\..\CMD\NET\TLS\sha.obj,..\..\CMD\NET\TLS\sha512.obj,..\..\CMD\NET\TLS\prf.obj,..\..\CMD\NET\TLS\bignum.obj,..\..\CMD\NET\TLS\rsa.obj,..\..\CMD\NET\TLS\ecp.obj,..\..\CMD\NET\TLS\rng.obj,..\..\CMD\NET\TLS\x509.obj,..\..\CMD\NET\TLS\tlsrec.obj,..\..\CMD\NET\TLS\tlshs.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\TCPIP.SYS TOOLS\DRVSTUB.BIN DRV\TCPIP\tcpip_0.bin DRV\TCPIP\tcpip_1.bin || goto :fail

echo === NETBEUI.SYS (NetBIOS over NetBEUI: 802.2 LLC, SAP F0) ===
rem Like TCPIP.SYS it rides on a loaded card driver, but it asks the card
rem for the frames with DSAP F0 alone (NIC_BIND) so TCPIP.SYS keeps the
rem rest.  Programs reach it on its row (21h/F1h AL=25h), SMBFS through
rem NDS_FLAGCALL (NDTF_NETBIOS); INC\NETBIOS.H.  NDSTART alone, no NETCORE.
cd DRV\NETBEUI
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. netbeui.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name netbeui_0.bin file ..\ndstart.obj,..\ndpmver.obj,netbeui.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name netbeui_1.bin file ..\ndstart.obj,..\ndpmver.obj,netbeui.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\NETBEUI.SYS TOOLS\DRVSTUB.BIN DRV\NETBEUI\netbeui_0.bin DRV\NETBEUI\netbeui_1.bin || goto :fail

echo === SMBFS.SYS (the SMB2/3 network redirector: NET USE drive letters) ===
rem An NDTF_REDIR driver the kernel's net-drive file branches (DOS\NETFS.INC)
rem reach through nd_find_flag + nd_call_row.  It links the proven SMB2
rem engine + crypto + the TLS SHA/SHA512/AES primitives (built above for
rem SMBTEST) behind DRV\NDSTART.ASM, with a socket shim over NDS_SOCKCALL
rem (DRVSOCK) and the little C runtime those modules need (DRVRT).  Two
rem links + D32DRV like the cards; needs a card driver + TCPIP.SYS loaded.
cd DRV\SMBFS
rem DRVFIB.ASM: the cooperative worker fibre a resumable REDIR op runs on,
rem so the WfW bridge (PMDOS.386) can poll a socket wait instead of
rem spinning in a window that holds interrupts off (INC\REDIR.H, BA2).
wasm -q drvfib.asm || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=. drvrt.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=. drvsock.c || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=..\..\CMD\NET\SMB -i=. smbfs.c || goto :fail
rem PWL.C: the password list behind NET LOGON (SHA-256, AES-256 in GCM).
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=..\..\CMD\NET\TLS -i=..\..\CMD\NET\SMB -i=. pwl.c || goto :fail
cd ..\..
wlink form raw bin option offset=0x0 option eliminate name DRV\SMBFS\smbfs_0.bin ^
    file DRV\ndstart.obj,DRV\ndpmver.obj,DRV\SMBFS\drvfib.obj,DRV\SMBFS\smbfs.obj,DRV\SMBFS\drvsock.obj,DRV\SMBFS\drvrt.obj,DRV\SMBFS\pwl.obj,CMD\NET\SMB\smb2.obj,CMD\NET\SMB\smb1.obj,CMD\NET\SMB\smbcrypt.obj,CMD\NET\SMB\smbsign.obj,CMD\NET\TLS\sha.obj,CMD\NET\TLS\sha512.obj,CMD\NET\TLS\aes.obj,CMD\NET\TLS\gcm.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name DRV\SMBFS\smbfs_1.bin ^
    file DRV\ndstart.obj,DRV\ndpmver.obj,DRV\SMBFS\drvfib.obj,DRV\SMBFS\smbfs.obj,DRV\SMBFS\drvsock.obj,DRV\SMBFS\drvrt.obj,DRV\SMBFS\pwl.obj,CMD\NET\SMB\smb2.obj,CMD\NET\SMB\smb1.obj,CMD\NET\SMB\smbcrypt.obj,CMD\NET\SMB\smbsign.obj,CMD\NET\TLS\sha.obj,CMD\NET\TLS\sha512.obj,CMD\NET\TLS\aes.obj,CMD\NET\TLS\gcm.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
TOOLS\D32DRV.EXE BIN\SMBFS.SYS TOOLS\DRVSTUB.BIN DRV\SMBFS\smbfs_0.bin DRV\SMBFS\smbfs_1.bin || goto :fail

echo === X87EMU.SYS (the coprocessor emulator, for a 386 or a 486SX) ===
rem The emulator that was in PMIO.SYS for a day: X87DRV.ASM is the
rem driver around it - header, table, INIT, fpu_uok - and is linked
rem first so the header starts the image; the C behind it is built as
rem it was in PMIO: flat, ring 0, no library and no stack probes
rem (-zl -zls -s), its constant tables in the code (-zc).  Linked twice
rem + D32DRV like RAMDISK.SYS.  INIT refuses quietly where there is a
rem coprocessor (NDI_QUIET), so every CONFIG.SYS PM-DOS ships names it.
cd DRV\X87EMU
wasm -q -i=..\..\INC x87drv.asm                  || goto :fail
for %%C in (x87emu x87ops x87fn x87num) do wcc386 -q -mf -3r -os -s -zl -zls -zc -wx -we %%C.c || goto :fail
wlink form raw bin option offset=0x0 name x87emu0.bin file x87drv.obj,x87emu.obj,x87ops.obj,x87fn.obj,x87num.obj || goto :fail
wlink form raw bin option offset=0x10000000 name x87emu1.bin file x87drv.obj,x87emu.obj,x87ops.obj,x87fn.obj,x87num.obj || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\X87EMU.SYS TOOLS\DRVSTUB.BIN DRV\X87EMU\X87EMU0.BIN DRV\X87EMU\X87EMU1.BIN || goto :fail

echo === RAMDISK.SYS (a RAM disk above the megabyte: a 32-bit disk driver) ===
rem The first NDTF_DISK driver (INC\NDRV.INC): its unit is a drive letter
rem the kernel reads and writes by calling it, and RMDOS by moving the
rem memory itself while Windows runs.  RAMDRIVE.SYS's command line.  One
rem assembly file, linked twice + D32DRV like NDTEST.SYS.
cd DRV\RAMDISK
wasm -q -i=..\..\INC ramdisk.asm                 || goto :fail
wlink form raw bin option offset=0x0 name ramdisk0.bin file ramdisk.obj || goto :fail
wlink form raw bin option offset=0x10000000 name ramdisk1.bin file ramdisk.obj || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\RAMDISK.SYS TOOLS\DRVSTUB.BIN DRV\RAMDISK\RAMDISK0.BIN DRV\RAMDISK\RAMDISK1.BIN || goto :fail

echo === the shared base for the sound card drivers (DRV\AUDCORE.C) ===
rem A program cannot hook an interrupt or know a physical address, so
rem sound goes through a 32-bit driver that answers INC\AUDIO.H on
rem 21h/F1h AL=25h (NDTF_AUDIO).  AUDCORE.C is the part every card
rem shares - the ring the program writes into, the blocks the card
rem plays from, the timed FM and MIDI events, the counts - and the
rem card's own file (DRV\AUDDRV.H says what it supplies) is the rest.
rem Linked behind NDSTART.ASM, twice + D32DRV, like the network cards.
cd DRV
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\INC audcore.c || goto :fail
cd ..

echo === SBLASTER.SYS (Sound Blaster 1.0 to 16, AWE32/64, and the cards like them) ===
cd DRV\SBLASTER
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. sblaster.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name sblaster_0.bin file ..\ndstart.obj,..\audcore.obj,sblaster.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name sblaster_1.bin file ..\ndstart.obj,..\audcore.obj,sblaster.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\SBLASTER.SYS TOOLS\DRVSTUB.BIN DRV\SBLASTER\sblaster_0.bin DRV\SBLASTER\sblaster_1.bin || goto :fail

echo === ES1371.SYS (Ensoniq AudioPCI ES1370/1371/1373, Creative CT5880, PCI) ===
rem It reads the PCI configuration space itself when the kernel has no
rem PCI bus: the kernel uses mechanism 1 only, and some 486 and early
rem Pentium boards have mechanism 2 only.
cd DRV\ES1371
wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -zm -i=..\..\INC -i=.. es1371.c || goto :fail
wlink form raw bin option offset=0x0 option eliminate name es1371_0.bin file ..\ndstart.obj,..\audcore.obj,es1371.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
wlink form raw bin option offset=0x10000000 option eliminate name es1371_1.bin file ..\ndstart.obj,..\audcore.obj,es1371.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..\..
TOOLS\D32DRV.EXE BIN\ES1371.SYS TOOLS\DRVSTUB.BIN DRV\ES1371\es1371_0.bin DRV\ES1371\es1371_1.bin || goto :fail

echo === NICTEST.EXE (a card driver, from the wire: DHCP, ARP, a ping) ===
rem C, with CSTART.ASM as its startup - the first test in TOOLS\ that
rem is: frames built field by field are easier to keep right in C.
rem Needs NE2000.SYS loaded by CONFIG.SYS and a network behind the
rem card that serves DHCP, which every emulator's user-mode network
rem does (RUNTESTS.PS1 puts an NE2000 in the DOSBox-X machine).
cd TOOLS
wasm -q -i=..\INC cstart.asm                     || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\INC nictest.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\BIN\TESTS\NICTEST.EXE file cstart.obj,nictest.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..

echo === SOCKTEST.EXE (the TCP/IP stack through its sockets) ===
rem Needs a card driver and TCPIP.SYS on CONFIG.SYS, and a network that
rem serves DHCP.  The TCP line wants rig\netrun.ps1 -TcpProbe, which
rem forwards 10.0.9.9:80 to a host listener that answers PMDOS-OK.
cd TOOLS
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\INC socktest.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\BIN\TESTS\SOCKTEST.EXE file cstart.obj,socktest.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..

echo === TLSTEST.EXE (the stack's TLS socket, end to end) ===
rem What SOCKTEST needs, and an https server: example.com through the
rem emulator's NAT, or TLSTEST host[:port].  A handshake that fails
rem says why.  RUNTESTS has no server, so it does not run TLSTEST.
cd TOOLS
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\INC tlstest.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\BIN\TESTS\TLSTEST.EXE file cstart.obj,tlstest.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..

echo === DBGTEST.EXE, DBGTGT.EXE (21h/F1h AL=29h, the door for a debugger) ===
rem DBGTEST loads DBGTGT.EXE from the current directory, then steps,
rem stops and faults it: 33 checks.  Start it from the boot diskette:
rem its last two checks load A:\COMMAND.COM and A:\NOSUCH.EXE, and with
rem no diskette in A: it stops at a critical error.  RUNTESTS does not
rem run it.
cd TOOLS
wasm -q -i=..\INC dbgtgt.asm                     || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\DBGTGT.EXE file dbgtgt.obj || goto :fail
wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=..\INC dbgtest.c || goto :fail
wlink form raw bin option offset=0x2000 option eliminate name ..\BIN\TESTS\DBGTEST.EXE file cstart.obj,dbgtest.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
cd ..

echo === LRGTEST.COM (LRGDISK.386's real-mode checks, under DOS) ===
rem Runs the real-mode start-up out of BIN\LRGDISK.386 itself with a
rem stand-in for WIN386's loader: which disks LRGDISK would take, and
rem how it would address them, without Windows.  Needs a real IDE
rem controller and a DOS with INT 2Fh AH=13h, so it is not in RUNTESTS.
cd TOOLS
wasm -q lrgtest.asm                             || goto :fail
wlink form raw bin name ..\BIN\TESTS\LRGTEST.COM file lrgtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === ATAPIRD.COM (a CD-ROM on either cable, through the ports) ===
rem Reads the disc with ATAPI packet commands, as a DOS CD-ROM driver
rem does, and checksums it pass by pass: run in a DOS box beside others
rem that use the hard disk, it tries LRGDISK.386 sharing the cable.
rem Needs the drive, so it is not in RUNTESTS.
cd TOOLS
wasm -q atapird.asm                             || goto :fail
wlink form raw bin name ..\BIN\TESTS\ATAPIRD.COM file atapird.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === SRSTTEST.COM (an IDE cable reset, as a DOS driver does it) ===
rem SRST to a cable's device control register, held and let go, the
rem master watched until it is ready again: in a DOS box, what a reset
rem by a DOS program does to LRGDISK.386's drives on the same cable.
rem Needs the cable, so it is not in RUNTESTS.
cd TOOLS
wasm -q srsttest.asm                            || goto :fail
wlink form raw bin name ..\BIN\TESTS\SRSTTEST.COM file srsttest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === SEEKWR.COM (a write past the end, and the write of nothing) ===
rem The file is made as long as the write says, its chain with it, and
rem the write lands where its position says - on the kernel, and parked
rem on RMDOS, where Windows' swap file found out it did not.
cd TOOLS
wasm -q seekwr.asm                              || goto :fail
wlink form raw bin name ..\BIN\TESTS\SEEKWR.COM file seekwr.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === BLKTEST.COM (TESTBLK.SYS's drive, written on both DOSes) ===
rem Needs TESTBLK.SYS loaded by CONFIG.SYS.  A file written on the
rem kernel is read on RMDOS through a park, and one written there is
rem read back here.
cd TOOLS
wasm -q -i=..\INC blktest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\BLKTEST.COM file blktest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === RDTEST.COM (RAMDISK.SYS's drive, written on both DOSes) ===
rem BLKTEST's questions asked of the 32-bit disk driver: needs RAMDISK.SYS
rem loaded with its 64K disk.  The kernel calls the driver; RMDOS moves the
rem disk's memory itself, and each has to read what the other wrote.
cd TOOLS
wasm -q -i=..\INC rdtest.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\RDTEST.COM file rdtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === CTRYTEST.COM (the block a number is formatted with) ===
rem MEM asks 21h/38h once per number it prints, and prints only the
rem first group of digits - so what comes back from that call, read by
rem a 16-bit program rather than read in the source, is the question.
cd TOOLS
wasm -q -i=..\INC ctrytest.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\CTRYTEST.COM file ctrytest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === UDTEST.COM (a program catching its OWN exceptions) ===
rem Vectors 0-7 belong to the guest, and the monitor used to eat them.
rem The interesting half is /HANG, which is not run by the batch file
rem because a pass there is the DOS box dying on purpose.
cd TOOLS
wasm -q -i=..\INC udtest.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\UDTEST.COM file udtest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === IDLETEST.COM (INT 28h reaching a real-mode handler) ===
cd TOOLS
wasm -q -i=..\INC idletest.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\IDLETEST.COM file idletest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === HOOKTEST.COM (a box's own hooks on 21h and 2Fh, and Ctrl+C) ===
cd TOOLS
wasm -q -i=..\INC hooktest.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\HOOKTEST.COM file hooktest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === VECBACK.COM (vectors a program leaves hooked, put back when it ends) ===
cd TOOLS
wasm -q -i=..\INC vecback.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\VECBACK.COM file vecback.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === SCRBACK.COM (a box the kernel ends from a graphics screen leaves a text screen) ===
cd TOOLS
wasm -q -i=..\INC scrback.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\SCRBACK.COM file scrback.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === VIFTEST.COM (a DOS box's interrupt flag, as the box sees it) ===
cd TOOLS
wasm -q -i=..\INC viftest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\VIFTEST.COM file viftest.obj order clname CODE offset=0x100 || goto :fail
cd ..

rem TRAPBEN is not a test with a right answer and is not in RUNTESTS: it
rem prints how many CLIs, PUSHFs, INTs and so on a box gets through in a
rem second, which is the machine's number, for two kernels side by side.
echo === TRAPBEN.COM (how fast a DOS box gets through what the monitor answers) ===
cd TOOLS
wasm -q -i=..\INC trapben.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\TRAPBEN.COM file trapben.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === MSTEST.COM (INT 33h from a DOS box: the mouse driver) ===
cd TOOLS
wasm -q -i=..\INC mstest.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\MSTEST.COM file mstest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === FPUTEST.COM (the coprocessor, MMX and SSE, from a DOS box) ===
rem -fpi87 on all four of these: without it wasm writes a coprocessor
rem instruction as a fixup for an emulator library to patch, and a raw
rem binary has nobody to patch it.
cd TOOLS
wasm -q -fpi87 -i=..\INC fputest.asm             || goto :fail
wlink form raw bin name ..\BIN\TESTS\FPUTEST.COM file fputest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === DPMIFPU.COM, DPMIFP32.COM (the coprocessor's error in a client) ===
cd TOOLS
wasm -q -fpi87 -i=..\INC dpmifpu.asm             || goto :fail
wlink form raw bin name ..\BIN\TESTS\DPMIFPU.COM file dpmifpu.obj order clname CODE offset=0x100 || goto :fail
wasm -q -fpi87 -dCLIENT32 -i=..\INC -fo=dpmifp32.obj dpmifpu.asm || goto :fail
wlink form raw bin name ..\BIN\TESTS\DPMIFP32.COM file dpmifp32.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === FPU32.EXE (and from a native program) ===
cd TOOLS
wasm -q -fpi87 -i=..\INC fpu32.asm               || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\FPU32.EXE file fpu32.obj || goto :fail
cd ..

echo === R3TEST.EXE (a native program, and where it is standing) ===
rem The permanent test for the ring-3 release: CRASH proves what a
rem program can no longer do, and this proves everything it still has
rem to be able to do still works from out there.
cd TOOLS
wasm -q -i=..\INC r3test.asm                    || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\R3TEST.EXE file r3test.obj || goto :fail
cd ..

echo === MS32TEST.EXE (INT 33h from a native program: the mouse driver) ===
cd TOOLS
wasm -q -i=..\INC ms32test.asm                   || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\MS32TEST.EXE file ms32test.obj || goto :fail
cd ..

echo === CLIPTEST.COM (INT 2Fh AH=17h from a DOS box: the clipboard) ===
cd TOOLS
wasm -q -i=..\INC cliptest.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\CLIPTEST.COM file cliptest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === CLIP32.EXE (21h/F1h AL=2Fh from a native program: the clipboard) ===
cd TOOLS
wasm -q -i=..\INC clip32.asm                     || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\CLIP32.EXE file clip32.obj || goto :fail
cd ..

echo === RAWKEY.EXE (21h/F0h AL=0Fh, 10h: the scan codes for a native program) ===
cd TOOLS
wasm -q -i=..\INC rawkey.asm                     || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\RAWKEY.EXE file rawkey.obj || goto :fail
cd ..

echo === VPICTEST.COM (a card's interrupt, in a DOS box) ===
rem INT9TEST asks whether a box gets the keyboard's interrupt, which
rem the kernel delivers by hand.  This asks it of every other line: the
rem mask register a driver writes, the vector it expects, the EOI it
rem sends - with the real-time clock as the card, because every machine
rem has one and it is behind the cascade.
cd TOOLS
wasm -q -i=..\INC vpictest.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\VPICTEST.COM file vpictest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === TIMERTST.COM (the timer, in a DOS box) ===
rem VPICTEST's question asked of line 0: INT 08h and INT 1Ch reach a
rem program at last, and the kernel's clock keeps 18.2 a second when a
rem program runs the timer faster for itself.
cd TOOLS
wasm -q -i=..\INC timertst.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\TIMERTST.COM file timertst.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === RMIVT.COM (the vector table a BIOS call runs with) ===
rem A program's hooks on INT 1Ah, INT 08h, INT 1Ch and IRQ 8 are not
rem called in real mode when the kernel calls the BIOS, and the clock
rem neither runs fast nor loses ticks while it does.
cd TOOLS
wasm -q -i=..\INC rmivt.asm                      || goto :fail
wlink form raw bin name ..\BIN\TESTS\RMIVT.COM file rmivt.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === IRQXTEST.COM, IRQXWAIT.EXE (a resident driver, with no box running) ===
rem IRQXTEST /I goes resident on INT 1Ch and IRQ 8 and types a Z every
rem two seconds; IRQXWAIT is native, so every Z it reads came from a
rem handler the kernel ran with no DOS box there; IRQXTEST /R counts.
cd TOOLS
wasm -q -i=..\INC irqxtest.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\IRQXTEST.COM file irqxtest.obj order clname CODE offset=0x100 || goto :fail
wasm -q -i=..\INC irqxwait.asm                   || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\IRQXWAIT.EXE file irqxwait.obj || goto :fail
cd ..

echo === DMATEST.COM (the 8237, from a DOS box) ===
rem A driver hands the DMA controller segment times sixteen, which is
rem not where upper memory or the page frame really is.  With a Sound
rem Blaster (DBXRUN.PS1 -Sound) the card records into each kind of
rem memory and every byte is looked at; without one, the registers.
cd TOOLS
wasm -q -i=..\INC dmatest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\DMATEST.COM file dmatest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === DPMIIRQ.COM (the same, and a card's memory, in protected mode) ===
cd TOOLS
wasm -q -i=..\INC dpmiirq.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\DPMIIRQ.COM file dpmiirq.obj order clname CODE offset=0x100 || goto :fail
rem And again as a 32-bit client, which is what every extender is: the
rem same 16-bit code, given frames of dwords.  Nothing in the tree had
rem ever been one.
wasm -q -dCLIENT32 -i=..\INC -fo=dpmii32.obj dpmiirq.asm || goto :fail
wlink form raw bin name ..\BIN\TESTS\DPMII32.COM file dpmii32.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === DPMIVEC.COM, DPMIV32.COM (a client's own handlers, and the defaults) ===
rem A handler on a software interrupt, and what it passes on to: the
rem address 0204h answers with has to be somewhere.  Also a thousand
rem calls to the BIOS, which the host used not to survive a hundred of.
cd TOOLS
wasm -q -i=..\INC dpmivec.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\DPMIVEC.COM file dpmivec.obj order clname CODE offset=0x100 || goto :fail
wasm -q -dCLIENT32 -i=..\INC -fo=dpmiv32.obj dpmivec.asm || goto :fail
wlink form raw bin name ..\BIN\TESTS\DPMIV32.COM file dpmiv32.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === DPMIEXC.COM, DPMIE32.COM (FS and GS kept; exceptions to a client's interrupts) ===
rem FS and GS through every way a call reaches real mode, which used to
rem null them - DOS/32A's loader wrote over the vector table.  And the
rem exceptions a client has no 0203h handler for: a divide error and
rem single steps to its INT 0 and INT 1, and the null guard's hit on a
rem write to 0:0 kept from a handler on exception 1.
cd TOOLS
wasm -q -i=..\INC dpmiexc.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\DPMIEXC.COM file dpmiexc.obj order clname CODE offset=0x100 || goto :fail
wasm -q -dCLIENT32 -i=..\INC -fo=dpmie32.obj dpmiexc.asm || goto :fail
wlink form raw bin name ..\BIN\TESTS\DPMIE32.COM file dpmie32.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === DPMINEST.COM (a client whose program starts clients of its own) ===
rem DJGPP's gcc is a DPMI program that runs cc1, as and ld - DPMI
rem programs too - through 0300h.  This one starts copies of itself:
rem one that ends with 42, five more, one that starts a client of its
rem own, one that faults - and checks what it had before and after.
cd TOOLS
wasm -q -i=..\INC dpminest.asm                   || goto :fail
wlink form raw bin name ..\BIN\TESTS\DPMINEST.COM file dpminest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === VDSTEST.COM (INT 4Bh: where a driver's buffer really is) ===
rem Its last check reads the address it was given from protected mode,
rem through a descriptor - the one road to it that does not go through
rem the page tables the answer came out of.
cd TOOLS
wasm -q -i=..\INC vdstest.asm                    || goto :fail
wlink form raw bin name ..\BIN\TESTS\VDSTEST.COM file vdstest.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === NICIRQ.COM (a PCI network card's interrupt, level-triggered) ===
rem Needs an 8029, which DOSBox-X has not got and 86Box has:
rem TOOLS\BUS86.PS1 is the rig.  Anywhere else it says there is no such
rem card and tests nothing.
cd TOOLS
wasm -q -i=..\INC nicirq.asm                     || goto :fail
wlink form raw bin name ..\BIN\TESTS\NICIRQ.COM file nicirq.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === PCITEST.EXE (what is on the PCI bus, and does the kernel agree) ===
cd TOOLS
wasm -q -i=..\INC pcitest.asm                    || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\PCITEST.EXE file pcitest.obj || goto :fail
cd ..

echo === IRQTEST.EXE (two handlers on one line; needs BUILD irqtest) ===
cd TOOLS
wasm -q -i=..\INC irqtest.asm                    || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\IRQTEST.EXE file irqtest.obj || goto :fail
cd ..

echo === CRASH.EXE (a 32-bit program that faults, and a shell that lives) ===
rem A D32 program, so it runs at ring 0 in the kernel's own segment -
rem which is exactly why its fault used to end the machine.
cd TOOLS
wasm -q -i=..\INC crash.asm                     || goto :fail
wlink form raw bin option offset=0x2000 name ..\BIN\TESTS\CRASH.EXE file crash.obj || goto :fail
cd ..

echo === SYS16.COM ===
rem The 16-bit SYS, which runs on ordinary DOS and carries the boot
rem code, as SYS.COM does, which is what BIN2INC is for.  Built here, AFTER
rem the boot sectors, because it is made out of them: a SYS16.COM
rem from an older build would write an older boot sector.
rem
rem BIN2INC is compiled every time rather than when its source looks
rem newer.  It takes a second, and it cannot then go stale.
cd TOOLS
wcl386 -q -bt=nt -fe=bin2inc.exe bin2inc.c      || goto :fail
.\bin2inc.exe BOOTIMG.INC img_fat12=..\BIN\BOOT.BIN img_fat16=..\BIN\BOOT16.BIN ^
    img_fat32=..\BIN\BOOT32.BIN img_s2=..\BIN\BOOT2.BIN || goto :fail
wasm -q -i=..\INC sys16.asm                     || goto :fail
rem ORDER, not "option offset=0x100" - wlink rounds that up to 4K and
rem silently builds the .COM for the wrong address.  See SYS16.ASM.
wlink form raw bin name ..\BIN\SYS16.COM file sys16.obj order clname CODE offset=0x100 || goto :fail
cd ..

echo === MKDISK ===
rem Rebuilt unconditionally.  This used to compare timestamps with a
rem "for /f" over "dir /o:d" and only rebuild when MKDISK.C was the
rem newer of the two - but FOR /F is a cmd.exe command extension that
rem NT 3.51 rejects outright, and the thing it was guarding against is
rem an edit to MKDISK.C being silently ignored while the images keep
rem whatever the old EXE wrote into them.  One small C file costs a
rem second to compile; getting the staleness test wrong costs a
rem debugging session against a disk image built by yesterday's tool.
cd TOOLS
wcl386 -q -bt=nt -fe=mkdisk.exe mkdisk.c        || goto :fail
cd ..

rem === TESTIMG.IMG - a disk image to be a FILE on another disk ===
rem A plain 1.44M FAT12 floppy with one text file in it, built by the
rem same tool that builds the real images and then carried ONTO them
rem as ordinary content.  MOUNT gives it a drive letter and IMGTEST
rem reads and writes it from there.
rem
rem It is a fixture and not a product, so it goes to BIN\TESTS: the
rem split is by what SHIPS, and nothing about a PM-DOS disk requires
rem a picture of another one.
echo === TESTIMG.IMG (a disk image, to be mounted as a file) ===
TOOLS\MKDISK.EXE BIN\TESTS\TESTIMG.IMG BIN\BOOT.BIN DISK\IMGFILE.TXT || goto :fail

rem === PMDOS.IMG - the boot disk ===
rem PM-DOS and nothing else: BIN\ and the files that ride with it.
rem -nolfn keeps MKDISK's long-named fixtures off it - they are test
rem material, and the test disk has them in its root, where LFNTEST.BAT
rem looks.  LRGDISK.386 and LRGSTAT.EXE, which ship but have a use only
rem on a hard disk with Windows on it, went to the help disk on
rem 2026-10-24, when GPT and exFAT in the kernel and FDISK left the boot
rem disk without room for AUTOEXEC.TXT.  ACROREAD.EXE followed them on
rem 2026-10-25, when the disk was full to its last cluster and the
rem kernel had to grow again: a PDF reader is not needed to start or
rem mend a machine.  CONFIG.TXT and AUTOEXEC.TXT stay in DISK\ but go on
rem no disk since 2026-10-30 (Charlie): HELP says the same things.
rem FSCONV.EXE joined SCANDISK and DEFRAG on 2026-12-25: a drive is
rem best converted with nothing on it in use, from a diskette (25K of
rem the 193K that was left).
echo === PMDOS.IMG (the boot disk) ===
TOOLS\MKDISK.EXE IMAGES\PMDOS.IMG BIN\BOOT.BIN -nolfn BIN\PMIO.SYS BIN\PMDOS.SYS BIN\CMD.EXE BIN\COMMAND.COM ^
    BIN\CHOICE.COM BIN\MORE.COM BIN\SORT.COM BIN\SYS.COM BIN\FORMAT.COM BIN\MEM.EXE ^
    BIN\FDISK.EXE BIN\MOUNT.EXE BIN\CACHE.EXE BIN\UNDELETE.EXE BIN\CDEX.EXE BIN\MOVE.EXE BIN\DELTREE.EXE BIN\TREE.EXE BIN\ATTRIB.EXE BIN\CHKDSK.EXE BIN\LABEL.EXE BIN\XCOPY.EXE BIN\EDIT.EXE ^
    BIN\FC.EXE BIN\FIND.EXE BIN\DISKCOPY.COM BIN\DISKCOMP.COM BIN\ISAPNP.EXE BIN\SHUTDOWN.EXE BIN\PMD.EXE BIN\DOSSHELL.EXE BIN\SCANDISK.EXE BIN\DEFRAG.EXE BIN\FSCONV.EXE ^
    BIN\KEYB.COM BIN\COUNTRY.SYS BIN\KEYBOARD.SYS BIN\USB.EXE BIN\SETVER.EXE BIN\ANSI.SYS BIN\RAMDISK.SYS BIN\X87EMU.SYS ^
    BIN\RMDOS.SYS BIN\RMCD.SYS BIN\RMCACHE.SYS README.TXT DISK\CONFIG.SYS DISK\SCANDISK.INI DISK\AUTOEXEC.BAT || goto :fail

rem === PMDOS2.IMG - the help disk (HELP.IMG until 2026-10-25) ===
rem HELP.EXE and HELP.HLP, which is 200K of text: the boot floppy was
rem full by the time they were written (64K free), so they travel on
rem a third disk, as MS-DOS's did.  MKHD.CMD puts both on the hard
rem disks, where HELP is found along the PATH.  The two Windows files
rem joined them here when the boot disk filled (see PMDOS.IMG above),
rem MODE.EXE, which was written after it had, and ACROREAD.EXE, which
rem was moved off it to give the kernel room - and left this one on
rem 2026-11-13, when PMWRITE took its place.  QBASIC.EXE and its
rem QBASIC.HLP (half a megabyte between them) came after, then
rem TREEVIEW.EXE, and QBRUN.EXE (Make EXE File's runtime) last.
rem TREEVIEW.EXE went on to the applications disk on 2026-11-14, so
rem that this one has room for the help to grow: 360K free then.
rem DISPLAY.SYS and the three .CPI files came on 2026-12-19, beside
rem MODE.EXE, which loads them: 175K of the 380K that was left.
rem CHECKERS.BAS, a game for QBASIC, came on 2026-12-31: 51K.
echo === PMDOS2.IMG (the help disk) ===
TOOLS\MKDISK.EXE IMAGES\PMDOS2.IMG BIN\BOOT.BIN -label "PM-DOS HELP" -nolfn BIN\HELP.EXE DISK\HELP.HLP BIN\LRGDISK.386 BIN\LRGSTAT.EXE BIN\UNDELETE.386 BIN\MODE.EXE BIN\DISPLAY.SYS BIN\EGA.CPI BIN\EGA2.CPI BIN\EGA3.CPI BIN\DEBUG.EXE BIN\QBASIC.EXE DISK\QBASIC.HLP BIN\QBRUN.EXE DISK\CHECKERS.BAS || goto :fail

rem === PMDOS3.IMG - the applications disk ===
rem The full-screen programs that are not needed to start or mend a
rem machine.  The help disk had 300K free when ACROREAD left it and
rem PMWRITE is more than twice that, so the word processor began this
rem disk.  XARC.EXE, a third of a megabyte, had never been on a diskette
rem at all - Setup and the hard disks were the only way to it - and
rem TREEVIEW.EXE came across from the help disk.  The boot disk keeps
rem what it had: DOSSHELL, PMD, SCANDISK and DEFRAG are on it with 200K
rem to spare, and that room is the kernel's to grow into.  What is on
rem no diskette still is the network (the drivers, NET, WGET and the
rem rest: 740K), which fits beside nothing here.  MKHD.CMD puts all of
rem it on the hard disks and SETUP.LST on the Setup disks.  MPLAY.EXE
rem and the two sound card drivers came on 2026-11-15, into the 390K
rem that was left.
rem CERULEAN.EXE (2027-01-01) is with the network, on no diskette: it
rem is no use without the drivers, and there is not the room.
echo === PMDOS3.IMG (the applications disk) ===
TOOLS\MKDISK.EXE IMAGES\PMDOS3.IMG BIN\BOOT.BIN -label "PM-DOS APPS" -nolfn BIN\PMWRITE.EXE BIN\XARC.EXE BIN\TREEVIEW.EXE BIN\MPLAY.EXE BIN\SBLASTER.SYS BIN\ES1371.SYS || goto :fail

rem === TESTS.IMG - the test disk ===
rem Everything written to prove one thing about the kernel: BIN\TESTS\
rem and DISK\'s batch, key and data files, all in \TESTS so that the
rem layout is a hard disk's (C:\TESTS) whichever letter the disk is in.
rem One floppy held both until 2026-10-08, when it was nearly full.
rem BOOT.BIN is there because MKDISK takes the BPB from it; a machine
rem started from this disk says "PMIO.SYS not found", which is the
rem right answer.  The label is what tells the two disks apart at VOL.
rem Not here: TESTIMG.IMG, which is a whole floppy by itself, and the
rem big 16-bit guests MKHD seeds, which are not built and are 500K.
echo === TESTS.IMG (the test disk) ===
TOOLS\MKDISK.EXE IMAGES\TESTS.IMG BIN\BOOT.BIN -label "PM-DOS TEST" -dir ^
    TESTS BIN\TESTS\DRIVES.EXE BIN\TESTS\LFNAPI.COM BIN\TESTS\HELLO.COM BIN\TESTS\HELLOX.EXE BIN\TESTS\ARGS.COM ^
    BIN\TESTS\XMSTEST.COM BIN\TESTS\A20TEST.COM BIN\TESTS\MEMPROBE.COM BIN\TESTS\EXECTST.COM BIN\TESTS\TSRTEST.COM ^
    BIN\TESTS\I13TEST.COM BIN\TESTS\CURTEST.COM BIN\TESTS\DPMITEST.COM BIN\TESTS\DPMI24.COM BIN\TESTS\DEVTEST.COM ^
    BIN\TESTS\APITEST.COM BIN\TESTS\IDLETEST.COM BIN\TESTS\HOOKTEST.COM BIN\TESTS\VECBACK.COM BIN\TESTS\SCRBACK.COM BIN\TESTS\VIFTEST.COM BIN\TESTS\TRAPBEN.COM BIN\TESTS\MSTEST.COM BIN\TESTS\CLIPTEST.COM BIN\TESTS\LOLTEST.COM BIN\TESTS\RMTEST.COM ^
    BIN\TESTS\RMFIND.COM BIN\TESTS\PARKTEST.EXE BIN\TESTS\WINTEST.COM BIN\TESTS\PARKWIN.COM ^
    BIN\TESTS\PARKEXEC.COM BIN\TESTS\PEKID.COM BIN\TESTS\PROBE13.COM BIN\TESTS\SFTSCAN.COM ^
    BIN\TESTS\XMSREPT.COM BIN\TESTS\CDXTEST.COM BIN\TESTS\CDATEST.COM ^
    BIN\TESTS\KBTEST.COM BIN\TESTS\INT9TEST.COM ^
    BIN\TESTS\UDTEST.COM BIN\TESTS\ALLOCTST.COM BIN\TESTS\MCBTEST.COM BIN\TESTS\FCBTEST.COM ^
    BIN\TESTS\BUFTEST.COM BIN\TESTS\UMBTEST.COM BIN\TESTS\EMSTEST.COM BIN\TESTS\EMS4TEST.COM BIN\TESTS\DEVCRIT.EXE ^
    BIN\TESTS\I24TEST.COM BIN\TESTS\VFYTEST.EXE BIN\TESTS\IDETEST.EXE BIN\TESTS\HWPROBE.EXE BIN\TESTS\AHCITEST.EXE BIN\TESTS\F32TEST.COM BIN\TESTS\FNDTEST.EXE ^
    BIN\TESTS\CFGTEST.COM BIN\TESTS\CACHETST.COM BIN\TESTS\VFTEST.COM BIN\TESTS\SHARETST.COM BIN\TESTS\TESTDEV.SYS BIN\TESTS\ANSITEST.COM BIN\TESTS\TESTBLK.SYS BIN\TESTS\IOCDEV.SYS BIN\TESTS\SVTEST.COM BIN\TESTS\SVDEV.SYS BIN\TESTS\DRVTEST.COM BIN\TESTS\CDSTEST.COM BIN\TESTS\NETTEST.COM BIN\TESTS\NDTEST.SYS BIN\TESTS\NDRVTEST.EXE BIN\TESTS\NICTEST.EXE BIN\TESTS\SOCKTEST.EXE BIN\TESTS\SEEKWR.COM BIN\TESTS\BLKTEST.COM BIN\TESTS\RDTEST.COM BIN\TESTS\CTRYDMP.COM BIN\TESTS\NLSTEST.COM BIN\TESTS\KBLTEST.COM BIN\TESTS\LOCKTEST.COM BIN\TESTS\BRKTEST.COM BIN\TESTS\BRK32.EXE ^
    BIN\TESTS\CTRYTEST.COM BIN\TESTS\CRASH.EXE BIN\TESTS\R3TEST.EXE BIN\TESTS\MS32TEST.EXE BIN\TESTS\CLIP32.EXE BIN\TESTS\RAWKEY.EXE BIN\TESTS\VPICTEST.COM BIN\TESTS\TIMERTST.COM BIN\TESTS\RMIVT.COM BIN\TESTS\IRQXTEST.COM BIN\TESTS\IRQXWAIT.EXE BIN\TESTS\DMATEST.COM BIN\TESTS\DPMIIRQ.COM BIN\TESTS\DPMII32.COM BIN\TESTS\DPMIVEC.COM BIN\TESTS\DPMIV32.COM BIN\TESTS\DPMIEXC.COM BIN\TESTS\DPMIE32.COM BIN\TESTS\DPMINEST.COM BIN\TESTS\VDSTEST.COM BIN\TESTS\NICIRQ.COM BIN\TESTS\PCITEST.EXE BIN\TESTS\IRQTEST.EXE BIN\TESTS\FPUTEST.COM BIN\TESTS\FPU32.EXE BIN\TESTS\DPMIFPU.COM BIN\TESTS\DPMIFP32.COM ^
    BIN\TESTS\LPTTEST.COM BIN\TESTS\RMSPEED.COM BIN\TESTS\HNDTEST.COM BIN\TESTS\RMFSTEST.COM BIN\TESTS\WINDRV.EXE BIN\TESTS\VBETEST.EXE ^
    BIN\TESTS\EXECLEAK.EXE BIN\TESTS\SLOTTEST.EXE BIN\TESTS\BIGMEM.EXE BIN\TESTS\LRGTEST.COM BIN\TESTS\ATAPIRD.COM BIN\TESTS\SRSTTEST.COM ^
    BIN\TESTS\SDSTAT.COM BIN\TESTS\TICKS.COM BIN\TESTS\MOVEPROB.EXE BIN\TESTS\DSPTEST.COM BIN\TESTS\STDSHR.COM BIN\TESTS\STDSHR32.EXE BIN\TESTS\WINSWEEP.EXE BIN\TESTS\TIMEPROB.EXE BIN\TESTS\SPYTICK.EXE DISK\BATTEST.BAT ^
    DISK\SUB.BAT DISK\CHTEST.BAT DISK\GOTOTEST.BAT DISK\LOOPTEST.BAT DISK\REDTEST.BAT ^
    DISK\LFNTEST.BAT DISK\CMDTEST.CMD DISK\SUBQ.CMD DISK\BATQ.BAT DISK\CTRLC.BAT DISK\CHAIN1.BAT ^
    DISK\CHAIN2.BAT DISK\NOLABEL.BAT DISK\SHIFT12.BAT DISK\VDMTEST.BAT DISK\NESTTEST.BAT ^
    DISK\DISKTEST.BAT DISK\IMGTEST.BAT DISK\DEEPTEST.BAT DISK\FDTEST.BAT DISK\NULTEST.BAT DISK\CRASHTST.BAT DISK\UDTEST.BAT DISK\UNDTEST.BAT DISK\APITEST.BAT ^
    DISK\LOLTEST.BAT DISK\PARK.BAT DISK\PARKXMS.BAT DISK\SWTEST.BAT ^
    DISK\DIRTEST.BAT DISK\GLUETEST.BAT DISK\FMTTEST.BAT DISK\FMT1.KEY DISK\FMT2.KEY DISK\RENTEST.BAT DISK\FORFTEST.BAT DISK\KEYTEST.BAT DISK\KEYTEST.KEY DISK\C16TEST.BAT DISK\C16SUB.BAT DISK\XCTEST.CMD DISK\XCEL.BAT ^
    DISK\BUSTEST.BAT DISK\FPUTEST.BAT DISK\MSTEST.BAT DISK\CLIPTEST.BAT DISK\EDTEST.BAT DISK\FDM1.KEY DISK\ED1.KEY DISK\ED2.KEY DISK\ED3.KEY DISK\ED4.KEY DISK\ED5.KEY DISK\ED6.KEY DISK\ED7.KEY DISK\ED8.KEY DISK\ED9.KEY DISK\ED10.KEY DISK\ED11.KEY DISK\ED12.KEY DISK\ED13.KEY DISK\ED14.KEY DISK\ED15.KEY DISK\ED16.KEY DISK\ED17.KEY DISK\ED18.KEY DISK\EDBIN.DAT DISK\EDTABS.DAT DISK\EDLF.DAT DISK\PMDTEST.BAT DISK\PMD1.KEY DISK\PMD2.KEY DISK\PMD3.KEY DISK\PMD4.KEY DISK\PMD5.KEY DISK\HLPTEST.BAT DISK\HL1.KEY DISK\HL2.KEY DISK\HL3.KEY DISK\HL4.KEY DISK\HL5.KEY ^
    DISK\DSTEST.BAT DISK\DS1.KEY DISK\DS2.KEY DISK\DS3.KEY DISK\DS4.KEY DISK\DS5.KEY DISK\DS6.KEY DISK\DS7.KEY DISK\DS8.KEY DISK\DS9.KEY DISK\DS10.KEY ^
    DISK\ATTRTEST.BAT DISK\MVTEST.BAT DISK\DTTEST.BAT DISK\TREETEST.BAT DISK\HELPTEST.BAT DISK\R3TEST.BAT DISK\D32TEST.BAT DISK\BOXTEST.BAT DISK\WINDOS.BAT DISK\BIG16.BAT ^
    DISK\CCALIVE.BAT DISK\CCFOR.BAT DISK\CCONE.BAT DISK\FDLTEST.BAT DISK\FDRTEST.BAT DISK\FD32TEST.BAT DISK\FDMTEST.BAT || goto :fail

rem === the Setup disks - IMAGES\SETUP ===
rem What a user installs PM-DOS from.  MKSETUP reads DISK\SETUP.LST (the
rem files, where they go, Setup's CONFIG.SYS and AUTOEXEC.BAT rules), the
rem version and the NLS lists, packs the files, shares them out over
rem 1.44MB disks and writes STAGE\ (every disk's files in one directory,
rem SETUP.INF among them - a CD or a network directory is that) and
rem MKIMG.CMD, which makes DISK1.IMG on, SETUPUSB.IMG (a bootable
rem hard-disk image for a USB stick) and PMDOSCD.ISO: the PM-DOS CD, which starts from BIN\BOOTCD.BIN with
rem no emulation and offers PM-DOS from the disc or Setup.  Its tree is
rem CD\ - the stage in the root and every file Setup installs, unpacked,
rem in \PMDOS.  It took the place of SETUPCD.ISO, which started from
rem DISK1.IMG as drive A:.
rem MKIMG.CMD has no "goto :eof" - NT 3.51 has none - so what it was to
rem make is deleted first and looked for afterwards.
echo === the Setup disks (IMAGES\SETUP) ===
if not exist IMAGES\SETUP\nul mkdir IMAGES\SETUP
if exist IMAGES\SETUP\*.IMG del /q IMAGES\SETUP\*.IMG
if exist IMAGES\SETUP\*.ISO del /q IMAGES\SETUP\*.ISO
if exist IMAGES\SETUP\STAGE\*.* del /q IMAGES\SETUP\STAGE\*.*
if exist IMAGES\SETUP\CD\PMDOS\*.* del /q IMAGES\SETUP\CD\PMDOS\*.*
if exist IMAGES\SETUP\CD\*.* del /q IMAGES\SETUP\CD\*.*
TOOLS\MKSETUP.EXE DISK\SETUP.LST IMAGES\SETUP   || goto :fail
call IMAGES\SETUP\MKIMG.CMD
if not exist IMAGES\SETUP\DISK1.IMG goto :fail
if not exist IMAGES\SETUP\SETUPUSB.IMG goto :fail
if not exist IMAGES\SETUP\PMDOSCD.ISO goto :fail

echo.
echo Build OK.
dir BIN | find "."
dir IMAGES | find ".IMG"
popd
goto :end

:nohome
echo *** Could not switch to the directory holding BUILD.CMD.
echo *** Run BUILD.CMD from that directory; a path with spaces in it
echo *** cannot be found this way on NT 3.51.
goto :failrc

:winfail
cd ..
set INCLUDE=%PMD_INC%
set PMD_INC=

:fail
echo.
echo *** BUILD FAILED ***
popd

:failrc
rem NT 3.51's cmd.exe has no EXIT /B, and its EXIT ignores an exit code.
rem A FIND that matches nothing is how this script hands ERRORLEVEL 1
rem back to whoever called it, so it must be the LAST thing run.
ver | find "@@" > nul

:end
