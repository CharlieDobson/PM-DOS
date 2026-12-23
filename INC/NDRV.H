/*
 * NDRV.H - a 32-bit DEVICE= driver, for C
 *
 * The C face of INC\NDRV.INC: the table a driver begins with, the
 * kernel's row for it, the functions 21h/F1h AL=25h answers - and,
 * for a driver whose body is C, what DRV\NDSTART.ASM asks of that
 * body and what it gives back.  Every number here is NDRV.INC's; a
 * change there is a change here.
 *
 * A DRIVER IN C defines ND_DRIVER before including this, provides the
 * six nd_* functions and the table, and is linked behind NDSTART.ASM
 * as BUILD.CMD does for NE2000.SYS.  Its memory is the kernel's and
 * its code runs in ring 0 with interrupts wherever the kernel left
 * them: on at INIT and CALL, off in nd_irq and nd_tick.  It may call
 * nothing but the nds_* functions below, and nds_alloc, nds_free and
 * nds_print at INIT and CALL time only.
 *
 * A PROGRAM that asks the kernel about drivers includes this for the
 * row and the NDF_* numbers; REGS is the register block every C
 * native's INT 21h thunk takes.
 */
#ifndef NDRV_H
#define NDRV_H

#include <stdint.h>

/* the registers in and out of an INT 21h or a service with a register
   contract: flags bit 0 is CF - on the way in, what to set it to */
typedef struct {
    uint32_t eax, ebx, ecx, edx, esi, edi;
    uint32_t flags;
} REGS;

#define CF( regs )   ((regs).flags & 1)

/* a PM-DOS version as the kernel gives it a driver (NDS_PMVER) and a
   program (21h/F100h's BX): major * 256 plus minor, so that a later
   release is a larger number.  PM_VERSION( 0, 73 ) is 0x0049. */
#define PM_VERSION( major, minor ) \
    ( ( (uint32_t)(major) << 8 ) | (uint32_t)(minor) )

/* THE DRIVER TABLE - what the D32 header's entry field names */
#define NDT_SIGVAL   0x5652444EL         /* 'N','D','R','V' */
#define NDT_VERSION  1
#define NDTF_NIC     0x0001              /* CALL answers INC\NIC.H */
#define NDTF_STACK   0x0002              /* CALL answers INC\SOCKET.H */
#define NDTF_REDIR   0x0004              /* CALL answers INC\REDIR.H */
#define NDTF_DISK    0x0010              /* units are drive letters */
#define NDTF_NETBIOS 0x0020              /* CALL answers INC\NETBIOS.H */
#define NDTF_AUDIO   0x0040              /* CALL answers INC\AUDIO.H */
#define NDTF_ENDS    0x0080              /* not a kind but a wish: CALL is
                                            told ND_ENDED when a program
                                            ends (NDS_VERSION 8) */
#define NDTF_POLL    0x0100              /* a wish too: CALL is told ND_POLL
                                            at the kernel's idle moments */

/* CALL functions from ND_KFN up are the kernel's notices, never a
   program's (NDF_CALL and the WfW bridge refuse them).  ND_ENDED: a
   program has ended, its files, memory and locks already gone; buf ->
   a uint32_t, the owner number that ended (what nds_caller held at its
   calls), len 4.  Sent with interrupts on, at CALL time, to every
   driver whose table has NDTF_ENDS; the answer is not looked at.  A
   DOS program that goes resident has not ended. */
#define ND_KFN       0xFFFF0000UL
#define ND_ENDED     0xFFFF0001UL
/* ND_POLL (2026-12-22, OP56): a moment the machine waits or a program's
   DOS call is over - every wait for a key (dos_idle), the end of each DOS
   call a native program or a DOS box makes, and a box's 2Fh/1680h -
   at most once a tick; buf 0, len 0.  To every driver whose table has
   NDTF_POLL, with interrupts on, at CALL time; the answer is not looked
   at.  Never while the kernel is parked (Windows runs) or a real-mode
   driver is at work.  A driver that must look at a socket between the
   calls made of it - SMBFS, its servers' oplock breaks - does it here. */
#define ND_POLL      0xFFFF0002UL
#define NDI_QUIET    0x54495551UL        /* nd_init's refusal with no word
                                            from the kernel after it: the
                                            driver has said why itself */
#define NDT_DISKVER  2                   /* the version a disk driver's
                                            table carries */
#define NDUF_MEMORY  0x01                /* a unit that is memory */

/* A DISK DRIVER's table goes on past ND_TABLE with a unit count and a
   pointer to its units, and each unit is an NDU_* record (NDRV.INC).
   Not declared here: the unit's transfer entry has a register contract
   NDSTART.ASM has no C bridge for, and RAMDISK.SYS, the one disk driver
   so far, is assembly.  NOR IS A TYPEDEF ADDED FOR IT BEFORE ONE IS
   NEEDED: a new type in this header re-orders the data Watcom lays out
   in every module that includes it, and every card driver and network
   program changes by a byte here and there for nothing */

typedef struct {
    uint32_t sig;
    uint16_t ver;
    uint16_t flags;
    char     name[8];                    /* blank padded, no NUL */
    void (__cdecl *init)( void );
    void (__cdecl *park)( void );
    void (__cdecl *halt)( void );
    void (__cdecl *call)( void );
} ND_TABLE;

/* THE KERNEL'S ROW for a loaded driver (ND_*) */
typedef struct {
    char     name[8];
    uint32_t base;                       /* where the image is */
    uint32_t size;                       /* bytes kept */
    uint32_t table;                      /* its driver table */
    uint32_t flags;                      /* the table's NDT_FLAGS */
    uint32_t parks, unparks;
} ND_ROW;

#define ND_MAX       8

/* 21h/F1h AL=25h: EAX = (NDF_x << 16) | 0xF125, DL = a row */
#define NDF_COUNT    0                   /* -> ECX = loaded, EAX = ND_MAX */
#define NDF_INFO     1                   /* EDI -> an ND_ROW */
#define NDF_CALL     2                   /* EBX = fn, EDI -> ECX bytes */
#define NDF_MEM      3                   /* -> ECX = bytes NDS_ALLOC'd,
                                            EDX = blocks */

/* TWO MORE 21h/F1h CALLS a C program makes with REGS (PMDOS.INC and
   DOS\INT21.INC have them too), any program, a DOS box's as well:
   F1_CPUNI  EAX = 0xF12C, EDI -> 256 bytes -> the 128 UCS-2 values of
             bytes 0x80-0xFF in the code page in use (0x80's first), the
             table long names go through; EAX = the code page, EBX = the
             country.  CF and AX = 5 for a buffer that is not the
             program's.  ERR_FUNC (1) from a kernel before 2026-12-06
   F1_CLOCK  EAX = 0xF12D -> EAX = the 18.2 Hz tick count that goes on
             past midnight (nds_ticks()'s), ECX = counts of the timer's
             1,193,182 Hz input into that tick (0-65535), EDX = 40:6C;
             read together, EAX * 65536 + ECX never goes back.  EBX =
             the count's high word (a 16-bit DOS program reads BX:AX) */
#define F1_CPUNI     0x2C
#define F1_CLOCK     0x2D

/* the errors a CALL entry answers with (PMDOS.INC's ERR_*) */
#define ERR_FUNC     1
#define ERR_ACCESS   5
#define ERR_BADDATA  13
#define ERR_BADDRIVE 15
#define ERR_BADLEN   0x18
#define ERR_GENERAL  0x1F

/* IOS_BUS and 21h/F1h AL=12h functions (PMDOS.INC's BUS_*): in AH for
   nds_bus, in bits 16-23 of EAX for a program */
#define BUS_PCIHERE  0x00
#define BUS_PCIENUM  0x01
#define BUS_PCICLASS 0x02
#define BUS_PCIID    0x03
#define BUS_PCIREAD  0x04
#define BUS_PCIWRITE 0x05
#define BUS_PCIBAR   0x06
#define BUS_PCIIRQ   0x07
#define BUS_IRQSTAT  0x20
#define BUS_PNPHERE  0x30
#define BUS_PNPRES   0x31
#define BUS_PNPREGS  0x32
#define BUS_PNPSET   0x33

#define BARF_IO      0x01

#define IRQF_KERNEL  0x01                /* BUS_IRQSTAT: the kernel's own */
#define IRQF_HOOKED  0x02                /* a driver has it */
#define IRQF_OPEN    0x40                /* unmasked now */
#define IRQF_DEAD    0x80                /* masked for good */

#ifdef ND_DRIVER

/* WHAT THE C SIDE PROVIDES to NDSTART.ASM */
int  __cdecl nd_init( const char *line );    /* 0: installed; else refused */
void __cdecl nd_park( int back );            /* 0 going down, 1 come back */
void __cdecl nd_halt( void );
int  __cdecl nd_call( uint32_t fn, void *buf, uint32_t len, uint32_t *answer );
                                             /* 0: EAX = *answer; else ERR_* */
int  __cdecl nd_irq( uint32_t line );        /* 1: the device was asking */
void __cdecl nd_tick( void );

/* the entries the table names: NDSTART.ASM's, which call the above */
void __cdecl ndv_init( void );
void __cdecl ndv_park( void );
void __cdecl ndv_halt( void );
void __cdecl ndv_call( void );

/* WHAT NDSTART.ASM GIVES IT: the kernel's services (NDS_*) */
void *__cdecl nds_alloc( uint32_t bytes );        /* 0 if none; never reclaimed */
void  __cdecl      nds_free( void *block );
void  __cdecl      nds_print( const char *text ); /* ASCIIZ, to the console */
uint32_t   __cdecl nds_ticks( void );             /* the 18.2Hz count; since
                                                     NDS_VERSION 8 it goes on
                                                     past midnight and never
                                                     goes back: now - then */
uint32_t   __cdecl nds_clock( uint32_t *into, uint32_t *bios );
                                             /* nds_ticks()'s count, with
                                                *into = counts of the timer's
                                                1,193,182 Hz input into that
                                                tick (0-65535) and *bios =
                                                40:6C, read together: count
                                                * 65536 + *into never goes
                                                back.  Either pointer may be
                                                0.  Any time, the tick too.
                                                Before NDS_VERSION 8:
                                                nds_ticks() and 0 */
int   __cdecl      nds_needs( uint32_t version );
                                             /* 1 if the kernel's services
                                                are at least that
                                                NDS_VERSION; if not, 0 and
                                                "<name>.SYS needs a newer
                                                PM-DOS kernel" is said: ask
                                                first in nd_init and refuse
                                                on a 0.  INIT time only */
/* int nds_pmneeds( uint32_t minimum, const char *name ): 1 if this
   PM-DOS is at least 'minimum' (PM_VERSION); if not, or too old to say,
   0 and "<name>: Incorrect PM-DOS version." is said - ask first in
   nd_init and on a 0 return NDI_QUIET.  INIT time only.  It is
   DRV\NDPMVER.ASM's, which a driver that calls it links behind
   NDSTART.ASM, and THE DRIVER DECLARES IT ITSELF: a prototype added
   here re-lays the data of every driver that includes this header, as
   a typedef does (above), though none of them calls it. */
int   __cdecl      nds_bus( REGS *regs );         /* AH = BUS_*; 1 if CF clear */
int   __cdecl      nds_irqhook( uint32_t line );  /* nd_irq on it; 1 if hooked */
int   __cdecl      nds_irqunhook( uint32_t line );
int   __cdecl      nds_tickhook( void );          /* nd_tick every tick; 1 if hooked */
int   __cdecl      nds_tickunhook( void );

/* the TCP/IP stack rides on the NIC drivers: these reach them, the same
   way a program reaches a driver through 21h/F1h AL=25h NDF_CALL */
uint32_t   __cdecl nds_niccount( void );     /* loaded drivers that are NICs */
int   __cdecl nds_niccall( uint32_t idx, uint32_t fn, void *buf, uint32_t len, uint32_t *answer );
                                             /* 0: EAX = *answer; else ERR_* */

/* a redirector reaches the one TCP/IP stack the same way: EBX = a socket
   function (INC\SOCKET.H), the request buffer is the driver's own memory */
int   __cdecl nds_sockcall( uint32_t fn, void *buf, uint32_t len, uint32_t *answer );
                                             /* 0: EAX = *answer; else ERR_* */

/* any other kind of driver, by its NDTF_* flag: the first loaded one
   that has it.  ERR_FUNC from a kernel older than NDS_VERSION 5 */
int   __cdecl nds_flagcall( uint32_t flag, uint32_t fn, void *buf, uint32_t len, uint32_t *answer );
                                             /* 0: EAX = *answer; else ERR_* */

extern ND_ROW *nds_row;                      /* the kernel's row for us */

/* WHOSE CALL nd_call is answering (NDS_VERSION 8; 0 from an older
   kernel): the owner number of the program it is for - the caller of
   21h/F1h AL=25h NDF_CALL or AL=26h, or for the WfW bridge the program
   that started Windows - or 0 for nobody's: another driver's
   nds_niccall, nds_sockcall and nds_flagcall, and the kernel's own
   calls.  Keep it with what the call makes (a socket) and let that go
   at ND_ENDED with the same number.  Read it during nd_call only. */
extern uint32_t nds_caller;

#endif /* ND_DRIVER */

#endif /* NDRV_H */
