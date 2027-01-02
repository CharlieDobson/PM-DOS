@echo off
rem ===================================================================
rem MKHOST.CMD - build CERHOST.EXE, Cerulean's engine as a Windows console
rem program (HOST.C says what it does).  Open Watcom 1.9.
rem
rem Not part of BUILD.CMD: nothing here ships.  It is how the engine is
rem checked against a page without booting PM-DOS - the same sources,
rem with SYS_NT.C in place of SYS_D32.C, HGFX.C in place of the screen,
rem and the C library for HOST.C's own printing.  Objects go under
rem HOSTOBJ\ so that they are never taken for the PM-DOS build's.
rem ===================================================================
setlocal
set CERSRC=cbase url charset html cssprop cssparse csssel style font image jpeg cache cookie fileput fetch net_nt woff page forms boxtree layout inline table flex paint hgfx sys_nt host
pushd "%0\.."
if not exist HOSTOBJ mkdir HOSTOBJ
if exist HOSTOBJ\*.obj del /q HOSTOBJ\*.obj
set CC=wcc386 -q -bt=nt -mf -3r -s -ox -w4 -we -zp4 -dCER_HOST -i=. -i=..\LIB -i=..\PMWRITE
wasm -q -fo=HOSTOBJ\jmp.obj jmp.asm || goto :fail
for %%F in (rtmem rtstr rtdec rtheap rtalloc rtfmt) do %CC% -fo=HOSTOBJ\%%F.obj ..\LIB\%%F.c || goto :fail
for %%F in (%CERSRC%) do %CC% -fo=HOSTOBJ\%%F.obj %%F.c || goto :fail
rem inflating and the code pages: PMWRITE's, as they stand
for %%F in (flate crc cptab) do %CC% -fo=HOSTOBJ\%%F.obj ..\PMWRITE\%%F.c || goto :fail
rem the built-in face: PMWRITE's too
for %%F in (sfont fx) do %CC% -i=..\PMWRITE\PDF -fo=HOSTOBJ\%%F.obj ..\PMWRITE\PDF\%%F.c || goto :fail
wlink option quiet system nt name CERHOST.EXE file HOSTOBJ\*.obj library ws2_32.lib || goto :fail
echo CERHOST.EXE built.
popd
exit /b 0
:fail
echo BUILD FAILED
popd
exit /b 1
