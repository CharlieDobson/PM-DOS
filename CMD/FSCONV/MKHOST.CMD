@echo off
rem ===================================================================
rem MKHOST.CMD - build FSCONVNT.EXE, FSCONV's conversion as a Windows
rem console program that works on a disk image file (SYS_NT.C says how
rem it is run).  Open Watcom 1.9.
rem
rem Not part of BUILD.CMD: nothing here ships.  It is how a conversion
rem is checked against an image without booting PM-DOS - the same
rem sources, with SYS_NT.C in place of SYS_D32.C - and how the power is
rem cut in the middle of one (FCCRASH).  Objects go to HOSTOBJ\ so that
rem they are never taken for the PM-DOS build's.
rem ===================================================================
setlocal
pushd "%~dp0"
if not exist HOSTOBJ mkdir HOSTOBJ
if exist HOSTOBJ\*.obj del /q HOSTOBJ\*.obj
for %%F in (rtmem rtstr rtheap rtalloc rtfmt rt64 fatvol fatent) do wcc386 -q -bt=nt -mf -3r -s -ox -w4 -we -zp4 -fo=HOSTOBJ\%%F.obj ..\LIB\%%F.c || goto :fail
for %%F in (main walk move newfat msg sys_nt) do wcc386 -q -bt=nt -mf -3r -s -ox -w4 -we -zp4 -dHOSTBUILD -i=..\LIB -i=..\..\INC -fo=HOSTOBJ\%%F.obj %%F.c || goto :fail
wasm -q -i=..\..\INC -i=..\..\TOOLS -fo=HOSTOBJ\fsboot.obj fsboot.asm || goto :fail
wlink option quiet system nt name FSCONVNT.EXE file HOSTOBJ\*.obj || goto :fail
echo FSCONVNT.EXE built.
popd
exit /b 0
:fail
echo BUILD FAILED
popd
exit /b 1
