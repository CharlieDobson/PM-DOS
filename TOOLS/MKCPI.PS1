param(
    [string]$Dir = ''                  # the NLS folder: FONTS\ in it, the .ASM files go in it
)
# MKCPI.PS1 - the screen fonts of the code pages: NLS\FONTS\ into
# NLS\EGA.ASM, NLS\EGA2.ASM and NLS\EGA3.ASM, which BUILD.CMD assembles
# into EGA.CPI, EGA2.CPI and EGA3.CPI for DISPLAY.SYS and MODE.
#
# NOT PART OF THE BUILD, for the same reason MKNLS.PS1 is not: BUILD.CMD
# needs Open Watcom and nothing else, so the .ASM files are kept in the
# tree as this wrote them.  Run it again after changing a font.
#
# THE FILES HOLD THE PAGES MS-DOS 6.22's DID:
#
#   EGA.CPI    437 850 852 860 863 865
#   EGA2.CPI   850 852 857 861 869 737
#   EGA3.CPI   437 850 852 855 866
#
# each in three sizes: 8x16 (a VGA's 25 lines), 8x14 (an EGA's 25, a
# VGA's 28) and 8x8 (43 and 50 lines).
#
# WHERE THE CHARACTERS COME FROM.  Five pages - 437, 850, 860, 863 and
# 865 - are MS-DOS 4.0's own fonts, which Microsoft released under the
# MIT license (FONTS\DOS4\, the files as they are in v4.0\src\DEV\
# DISPLAY\EGA, and its LICENSE.TXT), and they go in byte for byte.  The
# other seven are built a character at a time: by what each byte of the
# page is in Unicode (the system's own table for the page, as MKNLS.PS1
# uses), the character is taken from those five fonts - 850's drawing
# first, then 437's, 860's, 863's and 865's, since a few characters are
# drawn differently in different pages - or else from FONTS\GLYPHS.DEF,
# which holds the ones MS-DOS 4.0 never had: Cyrillic, Greek, the
# Central European and Turkish letters and a few marks, drawn for
# PM-DOS.  Bytes 00h-7Fh are 437's in every page.
#
# GLYPHS.DEF, one block a character:
#
#   U+0411 CYRILLIC CAPITAL LETTER BE
#   16
#   ........          16 rows of eight, '#' lit and '.' not
#   14
#   ...               14 rows
#   8
#   ...               8 rows
#
# or one line, "U+0410 = U+0041", for a character drawn exactly as
# another.  A block whose first line ends in page numbers in brackets,
# "U+03B5 GREEK SMALL LETTER EPSILON [737 869]", is used in those pages
# only, and in them it wins over MS-DOS 4.0's drawing: 4.0's epsilon
# and phi are code page 437's mathematical signs, which look wrong in
# Greek text.  A byte a page leaves undefined is a blank.
#
# A .CPI file is MS-DOS's format:
#
#   00h   FFh,'FONT   ', eight zeros, dw 1, db 1, dd 17h
#   17h   dw pages, then for each: dw 1Ch, dd where the next page's
#         header is, dw 1 (a screen), 'EGA     ', dw the code page,
#         three zero words, dd where its fonts are
#   fonts: dw 1, dw 3 (sizes), dw their length; then for each size:
#         db height, db 8, db 0, db 0, dw 256, and the 256 characters
#         a row a byte, top row first
#   and after the last page a line of text, ended by 1Ah.
$ErrorActionPreference = 'Stop'
try { [System.Text.Encoding]::RegisterProvider( [System.Text.CodePagesEncodingProvider]::Instance ) } catch { }

if ( $Dir -eq '' ) { $Dir = Join-Path ( Split-Path $PSScriptRoot -Parent ) 'NLS' }
$fontDir = Join-Path $Dir 'FONTS'
$sizes = @( 16, 14, 8 )
$dos4Pages = @( 850, 437, 860, 863, 865 )          # also the order a character is looked for in
$files = [ordered]@{
    'EGA'  = @( 437, 850, 852, 860, 863, 865 )
    'EGA2' = @( 850, 852, 857, 861, 869, 737 )
    'EGA3' = @( 437, 850, 852, 855, 866 )
}

#---------------------------------------------------------------------
# what a page's bytes are in Unicode: 80h-FFh by the system's table,
# 0 for a byte the page leaves undefined (the table gives those a
# control code or a private-use character)
#---------------------------------------------------------------------
function Get-PageUni( [int]$cp ) {
    $enc = [System.Text.Encoding]::GetEncoding( $cp )
    $uni = @()
    foreach ( $ch in $enc.GetString( [byte[]]( 0x80..0xFF ) ).ToCharArray() ) {
        $u = [int]$ch
        if ( ( $u -ge 0x80 -and $u -le 0x9F ) -or ( $u -ge 0xE000 -and $u -le 0xF8FF ) ) { $u = 0 }
        $uni += $u
    }
    return , $uni
}

#---------------------------------------------------------------------
# MS-DOS 4.0's fonts: <cp>-8X<h>.ASM, rows of "Db 000h,..." - every
# hexadecimal byte on a Db line, 256 x the height of them
#---------------------------------------------------------------------
$dos4 = @{}
foreach ( $cp in $dos4Pages ) {
    foreach ( $h in $sizes ) {
        $path = Join-Path $fontDir ( 'DOS4\{0}-8X{1}.ASM' -f $cp, $h )
        $bytes = New-Object System.Collections.Generic.List[byte]
        foreach ( $line in [System.IO.File]::ReadAllLines( $path ) ) {
            $code = ( $line -split ';' )[0]
            if ( $code -notmatch '^\s*D[Bb]\s' ) { continue }
            foreach ( $m in [regex]::Matches( $code, '([0-9A-Fa-f]+)[hH]' ) ) { $bytes.Add( [byte][Convert]::ToInt32( $m.Groups[1].Value, 16 ) ) }
        }
        if ( $bytes.Count -ne 256 * $h ) { throw "$path holds $($bytes.Count) bytes, not $( 256 * $h )" }
        $dos4["$cp/$h"] = $bytes.ToArray()
    }
}

#---------------------------------------------------------------------
# the characters by Unicode: first the five fonts' (850's first), then
# GLYPHS.DEF's own drawings, then its "same as" lines
#---------------------------------------------------------------------
$pool = @{}
foreach ( $cp in $dos4Pages ) {
    $uni = Get-PageUni $cp
    for ( $b = 0x80; $b -le 0xFF; $b++ ) {
        $u = $uni[$b - 0x80]
        if ( $u -eq 0 ) { continue }
        foreach ( $h in $sizes ) {
            if ( -not $pool.ContainsKey( "$u/$h" ) ) {
                $pool["$u/$h"] = [byte[]]$dos4["$cp/$h"][( $b * $h )..( $b * $h + $h - 1 )]
            }
        }
    }
}
$alias = @{}
$only = @{}                                         # "<cp>/<u>/<h>": a page's own drawing
$lines = [System.IO.File]::ReadAllLines( ( Join-Path $fontDir 'GLYPHS.DEF' ) )
$code = -1
$pages = @()
$drawn = @{}                                        # the sizes drawn for the block being read
function Test-Block {                               # a drawing comes in all three sizes
    if ( $script:code -ge 0 -and $script:drawn.Count -ne $sizes.Count ) {
        throw ( 'GLYPHS.DEF: U+{0:X4} is drawn in {1} of the three sizes' -f $script:code, $script:drawn.Count )
    }
}
for ( $i = 0; $i -lt $lines.Count; $i++ ) {
    $line = $lines[$i]
    if ( $line -match '^U\+([0-9A-Fa-f]{4})\s*=\s*U\+([0-9A-Fa-f]{4})' ) {
        Test-Block
        $from = [Convert]::ToInt32( $Matches[1], 16 )
        if ( $alias.ContainsKey( $from ) ) { throw ( 'GLYPHS.DEF: U+{0:X4} has two "same as" lines' -f $from ) }
        $alias[$from] = [Convert]::ToInt32( $Matches[2], 16 )
        $code = -1
    } elseif ( $line -match '^U\+([0-9A-Fa-f]{4})' ) {
        Test-Block
        $code = [Convert]::ToInt32( $Matches[1], 16 )
        $drawn = @{}
        $pages = @()
        if ( $line -match '\[([0-9 ]+)\]\s*$' ) { $pages = @( $Matches[1] -split ' +' | Where-Object { $_ } | ForEach-Object { [int]$_ } ) }
    } elseif ( $code -ge 0 -and $line -match '^(16|14|8)\s*$' ) {
        if ( $drawn.ContainsKey( $Matches[1] ) ) { throw ( 'GLYPHS.DEF line {0}: U+{1:X4} 8x{2} is drawn twice' -f ( $i + 1 ), $code, $Matches[1] ) }
        $drawn[$Matches[1]] = 1
        $h = [int]$Matches[1]
        $rows = New-Object byte[] $h
        for ( $r = 0; $r -lt $h; $r++ ) {
            $text = $lines[$i + 1 + $r]
            if ( $text -notmatch '^[#.]{8}\s*$' ) { throw ( 'GLYPHS.DEF line {0}: U+{1:X4} 8x{2} row {3} is not eight # and .' -f ( $i + 2 + $r ), $code, $h, $r ) }
            $v = 0
            for ( $c = 0; $c -lt 8; $c++ ) { if ( $text[$c] -eq '#' ) { $v = $v -bor ( 0x80 -shr $c ) } }
            $rows[$r] = [byte]$v
        }
        if ( $pages.Count ) {
            foreach ( $cp in $pages ) {
                if ( $dos4.ContainsKey( "$cp/$h" ) ) { throw ( 'GLYPHS.DEF: U+{0:X4} [{1}]: code page {1} is MS-DOS 4.0''s own and is not changed' -f $code, $cp ) }
                $only["$cp/$code/$h"] = $rows
            }
        } else {
            if ( $pool.ContainsKey( "$code/$h" ) ) { throw ( 'GLYPHS.DEF draws U+{0:X4}, which MS-DOS 4.0''s fonts have' -f $code ) }
            $pool["$code/$h"] = $rows
        }
        $i += $h
    }
}
Test-Block
foreach ( $from in @( $alias.Keys ) ) {
    if ( $pool.ContainsKey( "$from/16" ) ) { throw ( 'GLYPHS.DEF: U+{0:X4} is drawn already and cannot be "same as" another' -f $from ) }
}
foreach ( $from in @( $alias.Keys ) ) {
    $to = $alias[$from]
    $hops = 0
    while ( $alias.ContainsKey( $to ) ) {               # "same as" a "same as"
        $to = $alias[$to]
        if ( ++$hops -gt 16 ) { throw ( 'U+{0:X4}: the "same as" lines go round in a circle' -f $from ) }
    }
    foreach ( $h in $sizes ) {
        if ( -not $pool.ContainsKey( "$to/$h" ) -and $to -ge 0x20 -and $to -lt 0x7F ) {
            $pool["$to/$h"] = [byte[]]$dos4["437/$h"][( $to * $h )..( $to * $h + $h - 1 )]
        }
        if ( -not $pool.ContainsKey( "$to/$h" ) ) { throw ( 'U+{0:X4} = U+{1:X4}: nothing is drawn for U+{1:X4}' -f $from, $to ) }
        $pool["$from/$h"] = $pool["$to/$h"]
    }
}

#---------------------------------------------------------------------
# one page's font of one size: 256 x h bytes
#---------------------------------------------------------------------
function Get-PageFont( [int]$cp, [int]$h ) {
    if ( $dos4.ContainsKey( "$cp/$h" ) ) { return , $dos4["$cp/$h"] }
    $low = $dos4["437/$h"]
    $uni = Get-PageUni $cp
    $font = New-Object byte[] ( 256 * $h )
    [Array]::Copy( $low, 0, $font, 0, 128 * $h )
    $missing = @()
    for ( $b = 0x80; $b -le 0xFF; $b++ ) {
        $u = $uni[$b - 0x80]
        if ( $u -eq 0 ) { continue }                     # undefined: a blank
        if ( $only.ContainsKey( "$cp/$u/$h" ) ) { [Array]::Copy( $only["$cp/$u/$h"], 0, $font, $b * $h, $h ); continue }
        if ( -not $pool.ContainsKey( "$u/$h" ) ) { $missing += ( '{0:X2}h U+{1:X4}' -f $b, $u ); continue }
        [Array]::Copy( $pool["$u/$h"], 0, $font, $b * $h, $h )
    }
    if ( $missing.Count ) { throw "code page $cp 8x${h}: nothing drawn for $( $missing -join ', ' )" }
    return , $font
}

#---------------------------------------------------------------------
# a growing image, and the .ASM it is written out as
#---------------------------------------------------------------------
function Add-B( $img, [int[]]$v ) { foreach ( $x in $v ) { $img.Add( [byte]( $x -band 0xFF ) ) } }
function Add-W( $img, [int]$v ) { $img.Add( [byte]( $v -band 0xFF ) ); $img.Add( [byte]( ( $v -shr 8 ) -band 0xFF ) ) }
function Add-D( $img, [long]$v ) { Add-W $img ( $v -band 0xFFFF ); Add-W $img ( ( $v -shr 16 ) -band 0xFFFF ) }
function Set-D( $img, [int]$at, [long]$v ) {
    for ( $k = 0; $k -lt 4; $k++ ) { $img[$at + $k] = [byte]( ( $v -shr ( 8 * $k ) ) -band 0xFF ) }
}
function Write-Asm( $img, [string]$path, [string]$what ) {
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.AppendLine( ';=====================================================================' )
    [void]$sb.AppendLine( "; $what" )
    [void]$sb.AppendLine( ';' )
    [void]$sb.AppendLine( '; WRITTEN BY TOOLS\MKCPI.PS1 FROM NLS\FONTS\ - change the fonts there' )
    [void]$sb.AppendLine( '; and run the script again; an edit made here is lost the next time.' )
    [void]$sb.AppendLine( ';' )
    [void]$sb.AppendLine( '; Code pages 437, 850, 860, 863 and 865 are MS-DOS 4.0''s fonts,' )
    [void]$sb.AppendLine( '; Copyright (c) Microsoft Corporation, under the MIT license in' )
    [void]$sb.AppendLine( '; NLS\FONTS\DOS4\LICENSE.TXT.' )
    [void]$sb.AppendLine( ';' )
    [void]$sb.AppendLine( '; Data only.  Linked with:  wlink form raw bin option offset=0x0' )
    [void]$sb.AppendLine( ';=====================================================================' )
    [void]$sb.AppendLine( '_CPI    SEGMENT USE16 PUBLIC ''DATA''' )
    for ( $i = 0; $i -lt $img.Count; $i += 20 ) {
        $n = [Math]::Min( 20, $img.Count - $i )
        $part = for ( $k = 0; $k -lt $n; $k++ ) { [string]$img[$i + $k] }
        [void]$sb.AppendLine( '        db      ' + ( $part -join ',' ) )
    }
    [void]$sb.AppendLine( '_CPI    ENDS' )
    [void]$sb.AppendLine( '        END' )
    [System.IO.File]::WriteAllText( $path, $sb.ToString(), ( New-Object System.Text.ASCIIEncoding ) )
}

$tail = "`r`nPM-DOS EGA display font file.  Code pages 437, 850, 860, 863 and 865`r`n" +
        "are MS-DOS 4.0's, Copyright (c) Microsoft Corporation, MIT license.`r`n"

foreach ( $name in $files.Keys ) {
    $pages = $files[$name]
    $img = New-Object System.Collections.Generic.List[byte]
    Add-B $img 0xFF
    Add-B $img ( [int[]][char[]]'FONT   ' )
    Add-B $img @( 0, 0, 0, 0, 0, 0, 0, 0 )
    Add-W $img 1
    Add-B $img 1
    Add-D $img 0x17
    Add-W $img $pages.Count
    foreach ( $cp in $pages ) {
        $head = $img.Count
        Add-W $img 0x1C
        Add-D $img 0                                    # the next header: set below
        Add-W $img 1
        Add-B $img ( [int[]][char[]]'EGA     ' )
        Add-W $img $cp
        Add-W $img 0; Add-W $img 0; Add-W $img 0
        Add-D $img ( $img.Count + 4 )
        Add-W $img 1
        Add-W $img $sizes.Count
        $len = 0
        foreach ( $h in $sizes ) { $len += 6 + 256 * $h }
        Add-W $img $len
        foreach ( $h in $sizes ) {
            Add-B $img @( $h, 8, 0, 0 )
            Add-W $img 256
            $img.AddRange( [byte[]]( Get-PageFont $cp $h ) )
        }
        Set-D $img ( $head + 2 ) $img.Count
    }
    Add-B $img ( [int[]][char[]]$tail )
    Add-B $img 0x1A
    Write-Asm $img ( Join-Path $Dir "$name.ASM" ) "$name.ASM - $name.CPI: the screen fonts of code pages $( $pages -join ' ' )"
    '{0}.CPI: {1} bytes, code pages {2}' -f $name, $img.Count, ( $pages -join ' ' )
}
