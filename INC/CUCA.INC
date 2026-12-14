;=====================================================================
; CUCA.INC - SHARE's use-conflict table, for the two DOSes that judge
;            an open against a file's other opens: the kernel's
;            DOS\SHARE.INC (SHARE.EXE's reading) and RMDOS's
;            DOS\RMSHARE.INC (Windows for Workgroups' VSHARE.386's).
;
; Fifteen words, one per kind of open: row = the NEW open's index,
; (sharing mode * 3) + access, and bit (old open's index + 1) set means
; the two may not stand together.  Bit 0 is unused.  The includer puts
; its own label in front.
;
; THE FIFTEEN WORDS ARE MICROSOFT'S: SHARE.EXE's CUCA table as the
; MS-DOS 4.0 source has it (DOS4SRC cmd\share\gshare.asm).  Microsoft
; released that source under the MIT License, and its notice goes with
; it:
;
;   MIT License
;
;   Copyright (c) IBM and Microsoft Corporation.
;
;   Permission is hereby granted, free of charge, to any person obtaining a
;   copy of this software and associated documentation files (the
;   "Software"), to deal in the Software without restriction, including
;   without limitation the rights to use, copy, modify, merge, publish,
;   distribute, sublicense, and/or sell copies of the Software, and to
;   permit persons to whom the Software is furnished to do so, subject to
;   the following conditions:
;
;   The above copyright notice and this permission notice shall be included
;   in all copies or substantial portions of the Software.
;
;   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
;   OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
;   MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
;   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
;   CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
;   TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
;   SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE
;=====================================================================
            dw  0FFFFh                  ; compat     read
            dw  0FFFFh                  ; compat     write
            dw  0FFFFh                  ; compat     read/write
            dw  0FFFFh                  ; deny r/w   read
            dw  0FFFFh                  ; deny r/w   write
            dw  0FFFFh                  ; deny r/w   read/write
            dw  0DF7Fh                  ; deny write read
            dw  0DBFFh                  ; deny write write
            dw  0DFFFh                  ; deny write read/write
            dw  0BEFFh                  ; deny read  read
            dw  0B7FFh                  ; deny read  write
            dw  0BFFFh                  ; deny read  read/write
            dw  01C7Fh                  ; deny none  read
            dw  003FFh                  ; deny none  write
            dw  01FFFh                  ; deny none  read/write
