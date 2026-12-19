@echo off
rem ===================================================================
rem MKPW.CMD - build PMWRITE.EXE on its own, outside BUILD.CMD, into a
rem folder of your choosing.  Open Watcom 1.9.
rem
rem   MKPW.CMD outdir          outdir\PMWRITE.EXE and outdir\*.obj
rem
rem It is built the way BUILD.CMD builds every native program - a flat
rem D32 image linked with no C library, DOSINT.OBJ first because the
rem D32 header is in it, D32BIND putting the MS-DOS stub in front - but
rem nothing goes to BIN.  With no folder named it uses %TEMP%\PMWRITE.
rem
rem While some formats are still to be written, F_STUBS.C stands in for
rem them:  set PWHAVE=PDF DOCX ODT  names the ones whose own code is
rem there, and  set PWFSRC=f_pdf f_docx f_odt zip xml xfmt  the sources they
rem add.  With neither set, PDF is taken to be there if F_PDF.C is.
rem
rem The screen, menus and dialogs are CMD\LIB's DSCR.C, DGFX.C, DUI.C
rem and FBOX.C, compiled from this folder so that they find its SYS.H.
rem ===================================================================
setlocal enabledelayedexpansion
pushd "%0\.."
set OUT=%~1
if "%OUT%"=="" set OUT=%TEMP%\PMWRITE
if not exist "%OUT%" mkdir "%OUT%"
if exist "%OUT%\*.obj" del /q "%OUT%\*.obj"
if "%PWHAVE%"=="" if exist f_pdf.c set PWHAVE=PDF
if "%PWFSRC%"=="" if exist f_pdf.c set PWFSRC=f_pdf
set DEFS=
for %%H in (%PWHAVE%) do set DEFS=!DEFS! -dHAVE_%%H
set CC=wcc386 -q -bt=dos -mf -3r -s -zl -zld -zm -ox -w4 -we -zp4 -i=. -i=PDF -i=..\LIB %DEFS%
set APP=main view bars cmds dlgs files icons
set UI=..\LIB\dscr ..\LIB\dgfx ..\LIB\dui ..\LIB\fbox ..\LIB\strlist sys_d32
set CORE=wdoc out cp cptab fmttab wedit lay edit pdfw img flate crc f_txt f_stubs
set RTOBJ=..\LIB\rtmem ..\LIB\rtstr ..\LIB\rtdec ..\LIB\rtheap ..\LIB\rtalloc ..\LIB\rtfmt ..\LIB\rtpool ..\LIB\d32core ..\LIB\d32dir ..\LIB\d32path ..\LIB\d32file ..\LIB\d32find ..\LIB\d32con ..\LIB\d32mouse ..\LIB\d32vid ..\LIB\d32prog ..\LIB\d32self
set PDFS=tf pdfview PDF\fx PDF\stream PDF\lex PDF\doc PDF\xref PDF\filter PDF\inflate PDF\crypt PDF\ccitt PDF\dct PDF\color PDF\raster PDF\path PDF\names PDF\font PDF\ttf PDF\cff PDF\type1 PDF\sfont PDF\glyph PDF\image PDF\shade PDF\interp PDF\text
wasm -q -i=..\..\INC -fo="%OUT%\dosint.obj" dosint.asm || goto :fail
wasm -q -fo="%OUT%\jmp.obj" jmp.asm || goto :fail
echo name '%OUT%\PMWRITE.EXE'> "%OUT%\pmwrite.lnk"
echo file '%OUT%\dosint.obj'>> "%OUT%\pmwrite.lnk"
echo file '%OUT%\jmp.obj'>> "%OUT%\pmwrite.lnk"
for %%F in (%APP% %UI% %CORE% %RTOBJ% %PDFS% %PWFSRC%) do (
    %CC% -fo="%OUT%\%%~nF.obj" %%F.c || goto :fail
    echo file '%OUT%\%%~nF.obj'>> "%OUT%\pmwrite.lnk"
)
wlink option quiet form raw bin option offset=0x2000 option eliminate option map='%OUT%\PMWRITE.MAP' @%OUT%\pmwrite.lnk order clname CODE clname DATA clname BSS clname D32END || goto :fail
..\..\TOOLS\D32BIND.EXE "%OUT%\PMWRITE.EXE" ..\..\TOOLS\D32STUB.EXE /T || goto :fail
echo PMWRITE.EXE built in %OUT%
popd
exit /b 0
:fail
echo BUILD FAILED
popd
exit /b 1
