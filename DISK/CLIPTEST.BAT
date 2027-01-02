@ECHO OFF
REM CLIPTEST.BAT - the clipboard, from a DOS box and from a native
REM program.  Run it with CMD /C and its output redirected to a log;
REM every check prints ok or FAILED.
REM
REM The L and C pairs are the two halves of one check: L leaves a line
REM of text on the clipboard and ends; C, the other kind of program,
REM then finds that text there.
ECHO --- CLIPTEST: a DOS box
CLIPTEST
ECHO --- CLIP32: a native program
CLIP32
ECHO --- a box's text seen from a native program, and back
CLIPTEST L
CLIP32 C
CLIP32 L
CLIPTEST C
