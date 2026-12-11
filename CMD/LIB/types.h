/*
 * TYPES.H - basic types for the native C programs (CMD\LIB).
 *
 * The programs are built without any C runtime library, so everything
 * they need is declared here or in RT.H.  Open Watcom's "char" is
 * unsigned by default; on-disk data is always handled as uint8_t anyway.
 */
#ifndef TYPES_H
#define TYPES_H

#include <stdint.h>

#ifndef NULL
#define NULL ((void *)0)
#endif

/* little-endian field access for on-disk structures (no packing games):
   an x86 loads and stores a value at any address, so each of these is
   one move, and the pointer is evaluated once */
#define RD16( ptr )      (*(const uint16_t *)(ptr))
#define RD32( ptr )      (*(const uint32_t *)(ptr))
#define WR16( ptr, val ) (*(uint16_t *)(ptr) = (uint16_t)(val))
#define WR32( ptr, val ) (*(uint32_t *)(ptr) = (uint32_t)(val))

#endif
