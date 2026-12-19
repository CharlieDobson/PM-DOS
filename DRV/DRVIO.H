/*
 * DRVIO.H - the processor's port instructions and the interrupt flag,
 *           for the 32-bit drivers in DRV (ring 0, no C library)
 *
 * In line wherever they are used (Open Watcom's #pragma aux).  NETDRV.H
 * (the network cards on NETCORE.C), AUDDRV.H (the sound cards on
 * AUDCORE.C), NE2000.C and DP8390.C take them from here.
 */
#ifndef DRVIO_H
#define DRVIO_H

uint8_t  inb( uint16_t port );
#pragma aux inb = "in al,dx" parm [dx] value [al] modify exact [al];
uint16_t inw( uint16_t port );
#pragma aux inw = "in ax,dx" parm [dx] value [ax] modify exact [ax];
uint32_t inl( uint16_t port );
#pragma aux inl = "in eax,dx" parm [dx] value [eax] modify exact [eax];
void     outb( uint16_t port, uint8_t value );
#pragma aux outb = "out dx,al" parm [dx] [al] modify exact [];
void     outw( uint16_t port, uint16_t value );
#pragma aux outw = "out dx,ax" parm [dx] [ax] modify exact [];
void     outl( uint16_t port, uint32_t value );
#pragma aux outl = "out dx,eax" parm [dx] [eax] modify exact [];
void     insb( uint16_t port, void *buf, unsigned int bytes );
#pragma aux insb = "rep insb" parm [dx] [edi] [ecx] modify exact [edi ecx];
void     insw( uint16_t port, void *buf, unsigned int words );
#pragma aux insw = "rep insw" parm [dx] [edi] [ecx] modify exact [edi ecx];
void     outsb( uint16_t port, const void *buf, unsigned int bytes );
#pragma aux outsb = "rep outsb" parm [dx] [esi] [ecx] modify exact [esi ecx];
void     outsw( uint16_t port, const void *buf, unsigned int words );
#pragma aux outsw = "rep outsw" parm [dx] [esi] [ecx] modify exact [esi ecx];
uint32_t int_off( void );
#pragma aux int_off = "pushfd" "pop eax" "cli" value [eax] modify exact [eax];
void     int_back( uint32_t flags );
#pragma aux int_back = "push eax" "popfd" parm [eax] modify exact [];

#endif /* DRVIO_H */
