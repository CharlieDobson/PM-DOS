@echo off
rem ===================================================================
rem MKDEMO.CMD - build PWDEMO.EXE, the test program for PMWRITE's
rem display and user-interface toolkit (PWDEMO.C says what it shows).
rem Open Watcom 1.9.
rem
rem Not part of BUILD.CMD: nothing here ships.  It is built the way
rem BUILD.CMD builds DOSSHELL - a flat D32 image linked with no C
rem library, DOSINT.OBJ first because the D32 header is in it, and
rem D32BIND putting the MS-DOS stub in front - but the objects and the
rem program go to a folder of their own, never to BIN:
rem
rem   MKDEMO.CMD outdir          outdir\PWDEMO.EXE and outdir\*.obj
rem
rem With no folder named they go to %TEMP%\PWDEMO.  The folder's name
rem must have no blanks in it: wlink takes the names as they stand.
rem ===================================================================
setlocal
pushd "%0\.."
set OUT=%~1
if "%OUT%"=="" set OUT=%TEMP%\PWDEMO
if not exist "%OUT%" mkdir "%OUT%"
if exist "%OUT%\*.obj" del /q "%OUT%\*.obj"
set CC=wcc386 -q -bt=dos -mf -3r -s -zl -zld -ox -w4 -we -zp4 -i=..\LIB
wasm -q -i=..\..\INC -fo=%OUT%\dosint.obj dosint.asm || goto :fail
for %%F in (pwdemo sys_d32) do %CC% -fo=%OUT%\%%F.obj %%F.c || goto :fail
rem the screen layer is CMD\LIB's, compiled from here: it finds this folder's SYS.H
for %%F in (dscr dgfx dui fbox strlist) do %CC% -fo=%OUT%\%%F.obj ..\LIB\%%F.c || goto :fail
for %%F in (rtmem rtstr rtdec rtheap rtalloc rtfmt d32core d32dir d32path d32file d32find d32con d32mouse d32vid d32prog d32self) do %CC% -fo=%OUT%\%%F.obj ..\LIB\%%F.c || goto :fail
wlink option quiet form raw bin option offset=0x2000 name %OUT%\PWDEMO.EXE ^
    file %OUT%\dosint.obj,%OUT%\pwdemo.obj,%OUT%\dscr.obj,%OUT%\dgfx.obj,%OUT%\dui.obj,%OUT%\fbox.obj,%OUT%\strlist.obj,%OUT%\sys_d32.obj ^
    file %OUT%\rtmem.obj,%OUT%\rtstr.obj,%OUT%\rtdec.obj,%OUT%\rtheap.obj,%OUT%\rtalloc.obj,%OUT%\rtfmt.obj ^
    file %OUT%\d32core.obj,%OUT%\d32dir.obj,%OUT%\d32path.obj,%OUT%\d32file.obj,%OUT%\d32find.obj ^
    file %OUT%\d32con.obj,%OUT%\d32mouse.obj,%OUT%\d32vid.obj,%OUT%\d32prog.obj,%OUT%\d32self.obj ^
    order clname CODE clname DATA clname BSS clname D32END || goto :fail
..\..\TOOLS\D32BIND.EXE %OUT%\PWDEMO.EXE ..\..\TOOLS\D32STUB.EXE || goto :fail
echo PWDEMO.EXE built in %OUT%
popd
exit /b 0
:fail
echo BUILD FAILED
popd
exit /b 1
