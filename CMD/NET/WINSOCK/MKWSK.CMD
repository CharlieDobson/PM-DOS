@echo off
rem MKWSK.CMD - build WINSOCK.DLL, the Stage C 16-bit Windows Sockets 1.1
rem library for WfW 3.11 over the PMDOS.386 bridge.  Module name WINSOCK,
rem the standard Winsock 1.1 ordinals, so a program linked against the
rem stock winsock import library binds to this DLL at run time.  Compiled
rem -zu (DS != SS in a DLL) and -bd; each export is __loadds so it loads
rem DGROUP (the loader fixes up the push ds/pop/nop prolog).
rem
rem Run from the project root (S:\CPP\PM-DOS) or from here; needs the
rem Windows 16-bit headers on INCLUDE.  Kept out of BUILD.CMD for the same
rem reason as the VxD (CMD\PMDOS386): Step 7 builds with the Windows
rem 16-bit tools, not the PM-DOS flat set BUILD.CMD uses.
setlocal
set INCLUDE=C:\WATCOM\H\WIN;C:\WATCOM\H
cd /d %~dp0
wasm -q -zq wskglue.asm || goto fail
wcc -q -bt=windows -bd -ml -s -zu winsock.c || goto fail
rem the module name, the description and the exports: WINSOCK.LNK, the
rem list BUILD.CMD links with as well
wlink system windows_dll name ..\..\..\BIN\WINSOCK.DLL @winsock.lnk || goto fail
echo MKWSK-OK
exit /b 0
:fail
echo MKWSK-FAIL errorlevel %errorlevel%
exit /b 1
