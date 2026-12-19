/* ==========================================================================
 * SMBWIRE.H - the little-endian fields of SMB and NetBIOS messages (and of
 * DRV\SMBFS\PWL.C's file): a 16- or 32-bit field at any byte of a buffer.
 * Every target these files are built for (PM-DOS, the host rigs) is x86,
 * where such a field is one load or store at any alignment.  Each argument
 * is used once, so put16( p + 30, cl->mid++ ) is safe.  Included by
 * SMB1.C, SMB2.C, SMBSRV.C, SMBSRVDOS.C and PWL.C, which each had a copy.
 * ========================================================================== */
#ifndef SMBWIRE_H
#define SMBWIRE_H

#include <stdint.h>

#define put16( p, v )   ( *(uint16_t *)(p) = (uint16_t)(v) )
#define put32( p, v )   ( *(uint32_t *)(p) = (uint32_t)(v) )
#define get16( p )      ( (unsigned int)*(const uint16_t *)(p) )
#define get32( p )      ( (uint32_t)*(const uint32_t *)(p) )

#endif
