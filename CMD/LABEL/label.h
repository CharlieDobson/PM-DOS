/*
 * LABEL.H - shared definitions for LABEL/32.
 */
#ifndef LABEL_H
#define LABEL_H

#include "types.h"
#include "rt.h"
#include "sys.h"
#include "msg.h"
#include "fat.h"
#include "fatent.h"

#define E5_ALIAS  0x05          /* stored for a name that starts with E5h */

#define LABEL_LEN 11

/* MAIN.C */
void label_main( void );        /* called by each SYS_*.C entry point  */
void disk_error( int code, int writing );   /* report, unlock, exit 1 */

#endif
