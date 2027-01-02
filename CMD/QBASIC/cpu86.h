/*
 * CPU86.H - the 8086 that CALL ABSOLUTE's machine code runs on (CPU86.C),
 * and what it asks of the machine round it (MACH.C, MOUSE.C).
 */
#ifndef CPU86_H
#define CPU86_H

enum { R_AX, R_CX, R_DX, R_BX, R_SP, R_BP, R_SI, R_DI };
enum { S_ES, S_CS, S_SS, S_DS };

typedef struct {
    uint16_t reg[8];            /* in the order an instruction numbers them */
    uint16_t seg[4];
    uint16_t ip;
    uint16_t flags;
} CPU86;

#define CPU_CF      0x0001
#define CPU_FLAGS   0x0202      /* as a call starts: interrupts on, the rest clear */

/* the far return address that ends a run: nothing is ever there */
#define CPU_STOP_SEG    0x0060
#define CPU_STOP_OFF    0x0000

int   cpu86_run( CPU86 *state );        /* -> 0 at the return, or the E_* that stopped it */

/* MACH.C: the megabyte, the ports and the interrupts as the code finds
   them */
int   mach_peek( uint32_t lin );            /* a byte; -1: no memory for a string's own copy */
int   mach_poke( uint32_t lin, int val );   /* -> 0, or the E_* */
int   mach_code( uint32_t lin );            /* a byte to run; -2: not the program's memory */
int   mach_port_in( uint32_t port );
void  mach_port_out( uint32_t port, int val );
int   mach_int( unsigned int vector, CPU86 *cpu );  /* -> 0, or the E_* */
void  mach_breathe( void );                 /* now and then: the keys, the music, the screen */

/* MOUSE.C: INT 33h */
int   mou_int33( CPU86 *cpu );              /* -> 0, or the E_* */

#endif
