/*
 * D32SELF.H - where the program itself is (CMD\LIB\D32SELF.C): the path
 * the kernel left behind the environment, or the program looked for as
 * the shell found it.  "exe" is the program's own file name; "dir" 0
 * answers "C:\DIR\NAME.EXE", 1 answers "C:\DIR\".  Found once, the same
 * answer from then on.
 */
#ifndef D32SELF_H
#define D32SELF_H

#include "d32core.h"

const char *sys_self( const char *exe, int dir );

#endif
