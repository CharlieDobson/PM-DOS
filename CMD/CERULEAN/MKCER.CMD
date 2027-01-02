@echo off
rem ===================================================================
rem MKCER.CMD - build CERULEAN.EXE on its own, outside BUILD.CMD, into a
rem folder of your choosing.  Open Watcom 1.9.
rem
rem   MKCER.CMD outdir         outdir\CERULEAN.EXE and outdir\*.obj
rem
rem It is built the way BUILD.CMD builds every native program - a flat
rem D32 image linked with no C library, DOSINT.OBJ first because the
rem D32 header is in it, D32BIND putting the MS-DOS stub in front - but
rem nothing goes to BIN.  With no folder named it uses %TEMP%\CERULEAN.
rem
rem The screen, menus and dialogs are CMD\LIB's DSCR.C, DGFX.C, DUI.C
rem and FBOX.C, compiled from this folder so that they find its SYS.H.
rem Inflating, the code pages and the built-in face are PMWRITE's, as
rem they stand.
rem ===================================================================
setlocal
pushd "%0\.."
set OUT=%~1
if "%OUT%"=="" set OUT=%TEMP%\CERULEAN
if not exist "%OUT%" mkdir "%OUT%"
if exist "%OUT%\*.obj" del /q "%OUT%\*.obj"
set CC=wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=. -i=..\LIB -i=..\PMWRITE -i=..\PMWRITE\PDF -i=..\..\INC
set APP=main tabs shell
set ENGINE=cbase url charset html cssprop cssparse csssel style font image jpeg cache cookie fileput fetch net_d32 woff page forms boxtree layout inline table flex paint
set UI=..\LIB\dscr ..\LIB\dgfx ..\LIB\dui ..\LIB\fbox ..\LIB\strlist sys_d32
set BORROWED=..\PMWRITE\flate ..\PMWRITE\crc ..\PMWRITE\cptab ..\PMWRITE\PDF\sfont ..\PMWRITE\PDF\fx
set RTOBJ=..\LIB\rtmem ..\LIB\rtstr ..\LIB\rtdec ..\LIB\rtheap ..\LIB\rtalloc ..\LIB\rtfmt ..\LIB\rtpool ..\LIB\d32core ..\LIB\d32dir ..\LIB\d32path ..\LIB\d32file ..\LIB\d32find ..\LIB\d32con ..\LIB\d32mouse ..\LIB\d32vid ..\LIB\d32prog ..\LIB\d32self
wasm -q -i=..\..\INC -fo="%OUT%\dosint.obj" dosint.asm || goto :fail
wasm -q -fo="%OUT%\jmp.obj" jmp.asm || goto :fail
echo name '%OUT%\CERULEAN.EXE'> "%OUT%\cerulean.lnk"
echo file '%OUT%\dosint.obj'>> "%OUT%\cerulean.lnk"
echo file '%OUT%\jmp.obj'>> "%OUT%\cerulean.lnk"
for %%F in (%APP% %ENGINE% %UI% %BORROWED% %RTOBJ%) do (
    %CC% -fo="%OUT%\%%~nF.obj" %%F.c || goto :fail
    echo file '%OUT%\%%~nF.obj'>> "%OUT%\cerulean.lnk"
)
wlink option quiet form raw bin option offset=0x2000 option eliminate option map='%OUT%\CERULEAN.MAP' @%OUT%\cerulean.lnk order clname CODE clname DATA clname BSS clname D32END || goto :fail
..\..\TOOLS\D32BIND.EXE "%OUT%\CERULEAN.EXE" ..\..\TOOLS\D32STUB.EXE /T || goto :fail
echo CERULEAN.EXE built in %OUT%
popd
exit /b 0
:fail
echo BUILD FAILED
popd
exit /b 1
