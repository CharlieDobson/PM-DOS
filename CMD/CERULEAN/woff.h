/*
 * WOFF.H - a font as the web sends it, made a TrueType file again
 * (WOFF.C).
 */
#ifndef WOFF_H
#define WOFF_H

#include "cbase.h"

/* 1 when the bytes begin as a WOFF file (version 1) does */
int      woff_is( const uint8_t *data, unsigned int len );

/* The TrueType file inside a WOFF file, in a heap block for the caller
   to xfree, and its length.  NULL when the file is damaged or there is
   no memory. */
uint8_t *woff_unpack( const uint8_t *data, unsigned int len, unsigned int *out_len );

#endif
