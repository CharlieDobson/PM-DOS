param(
    [string]$Hd = '',                            # hard disk image (C:), and the
                                                 # boot disk unless -Floppy is given
    [string]$Floppy = '',                        # boot from this floppy image instead
    [string]$Floppy2 = '',                       # ...with this one in B: - the test disk
    [string]$Multi = '',                         # optional second disk (D:...)
    [string]$Cd = '',                            # an .iso in an ATAPI CD-ROM drive, the
                                                 # master on the secondary IDE channel
    [int]$Seconds = 240,                         # DOSBox-X's -time-limit
    [string]$Cap = '',                           # record the screen here (emptied first)
    [string]$Lpt = '',                           # LPT1 captured to this file
    [string[]]$Log = @(),                        # DOSBox-X log types to switch on
    [switch]$E9,                                 # port E9h text into the log
    [int]$MemMB = 32,                            # the machine's RAM
    [string]$Cpu = '',                           # DOSBox-X cputype: 386, 486, pentium...
    [string]$Exe = '',                           # DOSBox-X to run, if not one of the two below
    [string]$Until = '',                         # end the run once -Lpt has printed this
    [switch]$Sound,                              # a Sound Blaster 16 at 220h, IRQ 7,
                                                 # DMA 1 and 5, heard by nobody
    [string]$SbType = 'sb16',                    # ...of this kind: sb16vibra is the
                                                 # Plug and Play one (ISAPNP.EXE)
    [switch]$Nic                                 # an NE2000 at 300h, IRQ 10, on
                                                 # DOSBox-X's own network (slirp):
                                                 # the gateway is 10.0.2.2 and it
                                                 # serves DHCP, as QEMU's does.
                                                 # The vsbuild DOSBox-X at
                                                 # C:\DOSBox-X has no slirp in it
                                                 # and puts in no card; the mingw
                                                 # builds have it
)
# DBXRUN.PS1 - boot PM-DOS from a hard-disk image in DOSBox-X with NO
# window, and let the time limit end the run.
#
#   powershell -File TOOLS\DBXRUN.PS1 -Hd X.IMG [-Multi M.IMG] [-Cd X.ISO]
#              [-Seconds n] [-Cap DIR] [-Lpt FILE] [-E9] [-Log type,type...]
#   powershell -File TOOLS\DBXRUN.PS1 -Floppy A.IMG [-Floppy2 B.IMG] [-Hd X.IMG] ...
#
# -MemMB and -Cpu set the machine: 32MB and DOSBox-X's own choice of
# processor unless told otherwise.  The memory ceiling is a different
# number on each side of 256MB and of 2GB, and a processor without 4MB
# pages is a different kernel path, so RUNTESTS.PS1 boots several of
# these.  DOSBox-X itself is -Exe if given, else the build in
# C:\DOSBox-X\bin\x64\Release where there is one, else the installed
# C:\DOSBox-X\dosbox-x.exe.
#
# -Until TEXT ends the run early, once the -Lpt capture contains TEXT:
# DOSBox-X has no way to know the guest is finished, so without it every
# run lasts the whole time limit.  The printer is the signal because it
# is the one channel the host can read WHILE the guest runs - DOSBox-X
# holds the disk image open to itself, and FATGET.PL is refused it.
# The emulator is then killed rather than timed out, which is safe only
# because the guest has committed its files before it prints: a guest
# that wants this must run a program after its last write (RUNTESTS.PS1
# runs HELLO), since the cache writes back when a program ends and not
# when a batch line does.  The time limit still applies if TEXT never
# comes.
#
# -Floppy boots from A: with the hard disk, if there is one, as the
# machine's C: - which is how a real machine meets PM-DOS for the first
# time and was the one boot nothing here had ever made.  What the guest
# writes to A: is read back with FLOPGET.PL.  -Floppy2 puts a second
# image in B:, which since 2026-10-08 is where the tests are:
# IMAGES\PMDOS.IMG boots and IMAGES\TESTS.IMG has \TESTS.
#
# WHY IT EXISTS.  86Box and DOSBox 0.74 both put a window on the screen
# of the person at the machine; DOSBox-X with the SDL dummy driver puts
# nothing anywhere, and its -time-limit ends the run CLEANLY, so every
# write to the image is on the disk afterwards (a killed emulator loses
# them).  What the guest leaves is then read back: files with
# FATGET.PL, the printer with -Lpt, the screen with -Cap and
# ZMBVSHOT.PL, and RMDOS's INT 21h trace (BUILD rme9) with -E9.
#
# -Cap records from BEFORE the boot ("config -avistart" in [autoexec]),
# which is the only way to see a graphical screen - Windows on its
# splash screen looks exactly like Windows still loading.
#
# [dos] int33=false, always: DOSBox-X's own mouse driver lives in its
# DOS, which "boot" throws away, and its vector stays behind pointing
# into memory the booted system reuses.  Windows' MOUSE.DRV calls it
# and runs into FF FF.
#
# A guest that stops with interrupts off (CLI; HLT), or floods the log,
# can make DOSBox-X miss its own time limit.  The run is then killed
# and whatever it had not yet written - log lines included - is lost.
$ErrorActionPreference = 'Stop'
$exe = $Exe
if ( $exe -eq '' ) {
    $exe = 'C:\DOSBox-X\bin\x64\Release\dosbox-x.exe'
    if ( -not ( Test-Path $exe ) ) { $exe = 'C:\DOSBox-X\dosbox-x.exe' }
}
if ( -not ( Test-Path $exe ) ) { throw "No DOSBox-X at $exe" }

# The images are 63 sectors a track and 16 heads, as MKDISK builds
# them; the cylinder count is whatever the file's size says.
function Get-Cylinders( [string]$image ) {
    return [int][math]::Floor( (Get-Item $image).Length / ( 512 * 63 * 16 ) )
}

if ( $Hd -eq '' -and $Floppy -eq '' ) { throw 'Give -Hd, -Floppy or both.' }
$boot = if ( $Floppy -ne '' ) { $Floppy } else { $Hd }
$dir = if ( $Cap -ne '' ) { $Cap } else { Split-Path -Parent ( Resolve-Path $boot ) }
if ( $Cap -ne '' ) {
    New-Item -ItemType Directory -Force $Cap | Out-Null
    Get-ChildItem $Cap | Remove-Item -Force
}
# DOSBox-X starts in PowerShell's location and opens the printer file
# from there, so the host reads the file from there too.  .NET's own
# directory need not be that location: a relative -Lpt read against
# .NET's directory once found an old capture that already held the
# -Until text, and the run was ended before the guest booted (2026-12-23).
$lptPath = ''
if ( $Lpt -ne '' ) { $lptPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath( $Lpt ) }
if ( $lptPath -ne '' -and ( Test-Path -LiteralPath $lptPath ) ) { Remove-Item -LiteralPath $lptPath -Force }
$conf = Join-Path $dir 'dbxrun.conf'
$lines = @( '[sdl]', 'output=surface', '[dosbox]', "memsize=$MemMB" )
if ( $Cap -ne '' ) { $lines += "captures=$Cap" }
if ( $E9 ) { $lines += 'bochs debug port e9=true' }
$lines += '[cpu]', 'core=normal', 'cycles=max'
if ( $Cpu -ne '' ) { $lines += "cputype=$Cpu" }
# -Sound: the card is there, so a program can drive its DMA, and the
# mixer runs into SDL's dummy audio driver.  DOSBox-X answers the card's
# recording with silence written through the DMA controller, which is a
# device writing into memory that a test can look at afterwards.
if ( $Sound ) {
    $lines += '[mixer]', 'nosound=false'
    $lines += '[sblaster]', "sbtype=$SbType", 'sbbase=220', 'irq=7', 'dma=1', 'hdma=5'
} else {
    $lines += '[mixer]', 'nosound=true'
}
$lines += '[dos]', 'int33=false'
# -Nic: the card's station address is fixed so that what NICTEST prints
# is the same from one run to the next; the first three bytes are the
# range DOSBox-X's own notes give for private use.
if ( $Nic ) {
    $lines += '[ne2000]', 'ne2000=true', 'nicbase=300', 'nicirq=10', 'macaddr=AC:DE:48:50:4D:44', 'backend=slirp'
}
if ( $Log.Count -gt 0 -or $E9 ) {
    $lines += '[log]', "logfile=$dir\dosbox.log"
    foreach ( $type in $Log ) { $lines += "$type=true" }
}
if ( $Lpt -ne '' ) { $lines += '[parallel]', "parallel1=file append:$Lpt" }
$lines += '[autoexec]'
if ( $Cap -ne '' ) { $lines += 'config -avistart' }
if ( $Floppy -ne '' ) { $lines += "imgmount a: `"$Floppy`" -t floppy" }
if ( $Floppy2 -ne '' ) { $lines += "imgmount b: `"$Floppy2`" -t floppy" }
if ( $Hd -ne '' ) { $lines += "imgmount 2 `"$Hd`" -size 512,63,16,$( Get-Cylinders $Hd ) -fs none" }
if ( $Multi -ne '' ) { $lines += "imgmount 3 `"$Multi`" -size 512,63,16,$( Get-Cylinders $Multi ) -fs none" }
# The letter is DOSBox-X's own and means nothing once the guest has
# booted: PM-DOS gives the drive the letter after its hard disks.  A
# UDF-only image is refused without a word; an ISO 9660 one is taken.
if ( $Cd -ne '' ) { $lines += "imgmount e: `"$Cd`" -t iso -ide 2m" }
$lines += if ( $Floppy -ne '' ) { 'boot -l a' } else { 'boot -l c' }
Set-Content -Path $conf -Value $lines -Encoding ascii

$env:SDL_VIDEODRIVER = 'dummy'
# -silent switches the sound devices off whatever the conf says - the
# mixer then has no SB channel and there is no BLASTER - so a -Sound run
# goes without it.  The dummy video driver is what keeps the window
# away; -silent was never needed for that.
$dbxargs = @( '-silent', '-nopromptfolder', '-time-limit', "$Seconds", '-conf', "`"$conf`"" )
if ( $Sound ) {
    $env:SDL_AUDIODRIVER = 'dummy'
    $dbxargs = @( '-nopromptfolder', '-time-limit', "$Seconds", '-conf', "`"$conf`"" )
}
$proc = Start-Process -FilePath $exe -WindowStyle Hidden -PassThru -ArgumentList $dbxargs
$ended = $false
try {
    if ( $Until -ne '' ) {
        if ( $Lpt -eq '' ) { throw '-Until watches the printer, so it needs -Lpt.' }
        $start = Get-Date
        while ( -not $proc.HasExited -and ( ( Get-Date ) - $start ).TotalSeconds -lt $Seconds ) {
            Start-Sleep -Seconds 2
            $printed = ''
            # Read with the file left open to writers: DOSBox-X closes its
            # printer file after half a second of quiet and opens it again
            # for the next byte, and ReadAllText's read-only share made
            # that open fail while a read was in progress - the guest then
            # got "Not ready writing device PRN" and sat at the question
            # until the time ran out (2026-12-12: 1 run in 21 with the
            # images on the network share, never with this read).
            $fs = $null
            try {
                $fs = [IO.File]::Open( $lptPath, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite )
                $sr = New-Object IO.StreamReader( $fs )
                $printed = $sr.ReadToEnd()
            } catch {
            } finally {
                if ( $fs ) { $fs.Dispose() }
            }
            if ( $printed.Contains( $Until ) ) {
                Start-Sleep -Seconds 2
                if ( -not $proc.HasExited ) { $proc.Kill() }
                $ended = $true
                break
            }
        }
    }
    if ( -not $proc.WaitForExit( ( $Seconds + 90 ) * 1000 ) ) {
        $proc.Kill()
        Write-Output 'DOSBox-X did not exit - killed'
    }
} finally {
    # Whatever went wrong up there, an emulator left running would hold
    # the image and run on to its time limit with nobody waiting.
    if ( -not $proc.HasExited ) { $proc.Kill() }
}
if ( $ended ) {
    Write-Output "DOSBox-X ended at $Until"
} else {
    Write-Output "DOSBox-X exit code $( $proc.ExitCode )"
}
if ( $Cap -ne '' ) {
    Get-ChildItem $Cap -Filter *.avi | ForEach-Object { "{0}  {1:N0}" -f $_.Name, $_.Length }
}
