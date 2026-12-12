/*
 * D32BOOT.H - the drive the system started from (CMD\LIB\D32BOOT.C).
 */
#ifndef D32BOOT_H
#define D32BOOT_H

#include "d32core.h"

int   sys_boot_drive( void );   /* 0 = A:; C: when 3305h names no letter */

#endif
