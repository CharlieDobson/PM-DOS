/*
 * CSSINT.H - the stepping over CSS's text that CSSPROP.C, CSSPARSE.C
 * and STYLE.C (for var()) all do, and nobody else needs.
 */
#ifndef CSSINT_H
#define CSSINT_H

#include "css.h"

/* a character of a name: letters, digits, '-', '_', anything past
   ASCII, and the backslash of an escape */
int   css_name_char( int ch );

/* past white space and comments */
const char *css_skip( const char *pos, const char *end );

/* The first of the characters in "stops" from "pos" on that stands
   outside strings, comments and brackets; "end" when there is none.
   css_find( pos, end, ")" ) from just inside a bracket is therefore
   the bracket that closes it. */
const char *css_find( const char *pos, const char *end, const char *stops );

/* a string's or a name's characters with the escapes done, into the
   arena */
char *css_string( ARENA *arena, const char *text, unsigned int len );

#endif
