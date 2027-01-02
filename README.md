# PM-DOS
A protected-mode 32bit disk operating system.

## Project Goal
A fully backward compatible protected mode DOS with native 32bit
application support.

## Why build such a thing?
PM-DOS is uniquely positioned to allow system integrators, IT professionals
and hobbyists a way to utilize a familiar command line interface and to build
applications that can break the 640K memory barrier of traditional MS-DOS
platforms.

## Disclaimer
THIS SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING THE IMPLIED WARRANTIES OF MERCHANTABILITY AND
FITNESS FOR A PARTICULAR PURPOSE. IN NO EVENT SHALL THE AUTHOR BE LIABLE
FOR ANY DAMAGES, INCLUDING LOSS OF DATA OR DAMAGE TO HARDWARE OR OTHER
SOFTWARE, ARISING FROM THE USE OR INABILITY TO USE THIS SOFTWARE. USE
IT ENTIRELY AT YOUR OWN RISK.

## Target Minimum System Requirements
- 80386 CPU
- 4MB of RAM (8MB recommended; 12MB or more for the Cerulean browser)

## Features
- FAT12, FAT16, FAT32 and exFAT file systems, with long file names
- MBR and GPT partitioned disks; FDISK can move and resize partitions
- IDE disks up to UltraDMA/133, SATA (AHCI) disks, SCSI and CD-ROM drives
- Starts from a hard disk, a diskette or a CD-ROM (El Torito)
- Built-in disk cache, delete protection and ISA Plug and Play
- Disk and CD-ROM images mounted as drives
- USB keyboards, mice and flash drives
- Built-in mouse driver with wheel and middle button support, and a
  clipboard that native and DOS programs share
- TCP/IP and NetBEUI networking: NET USE drive letters on SMB1/2/3 shares,
  file sharing with SMBSRV, and FTP, TELNET, WGET (with HTTPS), SNTP,
  PING and IPCONFIG
- Cerulean, a web browser with tabs: HTML and CSS, PNG, GIF and JPEG
  pictures, web fonts, forms, cookies, a page cache and HTTPS
  (TLS 1.2 and 1.3)
- Runs Windows 3.1 and Windows for Workgroups 3.11 in 386 enhanced mode
- Multiple configurations in CONFIG.SYS
- Native SCANDISK, DEFRAG, DOSSHELL, EDIT, QBASIC, DEBUG, MODE, XARC
  and more
- Online help (HELP) with every command and CONFIG.SYS statement in it

## Building
Written in assembly and C, and built with Open Watcom 1.9 (WASM, WCC386
and WLINK).  Run BUILD.CMD with Open Watcom on the PATH: the programs go
to BIN and the diskette images to IMAGES.  MKHD.CMD then makes the
FAT16 and FAT32 hard disk images in IMAGES.

## Sources
MS-DOS 4.0 source code was used to help with backward compatibility,
released under the MIT License at https://github.com/microsoft/MS-DOS
(its v4.0\src folder: DOS4SRC dos\file.asm is v4.0/src/DOS/FILE.ASM).

## Code from elsewhere
CMD\XARC\ARC\RAR3DEC.C and RAR3DEC.H adapt the decompression code of
UnRAR, by Alexander L. Roshal.  Under the UnRAR license that code may
be used to extract RAR archives, which is all XARC does with it, but it
may not be used to develop a RAR (WinRAR) compatible archiver.  The code
in those two files is under that license's terms, not the MIT License's.

CMD\FC\FC.C's text comparison and the lock table in DOS\SHARE.INC follow
Microsoft's MS-DOS 4.0 source, released under the MIT License; the
notice is in each of the two files.

NLS\FONTS\DOS4\ holds MS-DOS 4.0's screen fonts for code pages 437,
850, 860, 863 and 865, as they are in that source, with its MIT License
in LICENSE.TXT beside them.  TOOLS\MKCPI.PS1 builds EGA.CPI, EGA2.CPI
and EGA3.CPI from them and from NLS\FONTS\GLYPHS.DEF, whose characters
(Cyrillic, Greek, and the letters of the other code pages) were drawn
for PM-DOS.
