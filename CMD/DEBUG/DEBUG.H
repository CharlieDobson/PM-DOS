/*
 * DEBUG.H - what DEBUG's modules share.
 *
 * TWO KINDS OF THING CAN BE IN FRONT OF DEBUG, and they are told apart
 * by what was loaded:
 *
 *   MODE_16   the work area: nothing, a data file, or a 16-bit .COM or
 *             .EXE.  A real-mode megabyte as 6.22's DEBUG saw it, with
 *             the work area at work_seg and the rest the machine's own
 *             memory, which can be read and not written.  Registers are
 *             16-bit.  Nothing here can be run.
 *   MODE_NAT  a native PM-DOS program, held by the kernel one level
 *             below DEBUG (21h/F1h AL=29h).  Its slot is one 32-bit
 *             segment, named by its two selectors; a segment that is
 *             neither is the first megabyte again, read only.  G, T and
 *             P run it.
 */
#ifndef DEBUG_H
#define DEBUG_H

#include "rt.h"
#include "sys.h"

/* RT.C: DEBUG's own beside the runtime in CMD\LIB.  Its try_alloc (RT.H)
   is 48h itself. */
void *scratch_get( unsigned int size );  /* try_alloc's kind: one buffer, kept and reused */

/* THE OUTPUT LINE.  Everything DEBUG says is built here and goes to
   standard output in one write a line, as 6.22's did, so that a
   redirected session is a file of whole lines. */
void  out_ch( int ch );
void  out_str( const char *str );
void  out_hex( uint32_t val, int digits );
void  out_spaces( int count );
void  out_pad( int column );     /* spaces up to this column */
int   out_col( void );
void  out_nl( void );
void  out_err( const char *msg );   /* a line to standard error */
void  out_flush( void );

#define MODE_16         0
#define MODE_NAT        1

typedef struct {
    uint16_t seg;
    uint32_t off;
} ADDR;

/* MAIN.C - the command loop and the parser */
extern int      mode;
extern DRX      cpu;             /* the registers, in either mode */
extern uint16_t work_seg;        /* MODE_16: where the work area starts */
extern uint32_t work_len;        /* ...and how long it is */
extern uint8_t *work_buf;
extern int      prog_held;       /* MODE_NAT: the kernel holds a program */
extern char     file_name[128];  /* N's name, for L and W */
extern int      file_kind;       /* KIND_* of file_name */
extern ADDR     next_dump;       /* where a bare D, U and A carry on */
extern ADDR     next_unasm;
extern ADDR     next_asm;

#define KIND_DATA       0
#define KIND_COM        1
#define KIND_EXE        2
#define KIND_HEX        3

extern const char *line;        /* the command being read */
extern const char *lp;          /* where in it */
extern int   prompt_len;        /* columns in front of it on the screen */

void  __cdecl cmd_abort( void );            /* back to the prompt (DOSINT.ASM) */
int   __cdecl dbg_setjmp( uint32_t *buf );  /* buf: three dwords */
void  __cdecl dbg_longjmp( uint32_t *buf, int value );
extern uint32_t *error_jmp;     /* non-NULL: syntax_error longjmps here */
void     syntax_error( void );  /* "^ Error" under lp, and back */
void     coded_error( const char *code );   /* "bf Error" and the like */
void     skip_blanks( void );
int      at_end( void );
void     need_end( void );
uint32_t get_hex( int max_digits );
int      try_hex( uint32_t *val, int max_digits );
int      off_digits( void );    /* 4 in MODE_16, 8 in MODE_NAT */
void     get_addr( ADDR *addr, uint16_t def_seg );
int      try_addr( ADDR *addr, uint16_t def_seg );
void     get_range( ADDR *addr, uint32_t *len, uint16_t def_seg, uint32_t def_len, int need );
uint32_t get_list( uint8_t *buf, uint32_t max );
int      reg_seg_value( const char *name, uint16_t *val );
void     new_work( void );
void     positions_at_ip( void );
void     set_file_name( const char *text );

/* MEM.C - one address space or the other */
int      mem_get( ADDR addr, uint8_t *buf, uint32_t len, uint8_t *ok );
int      mem_read( ADDR addr, uint8_t *buf, uint32_t len );
int      mem_write( ADDR addr, const uint8_t *buf, uint32_t len );
/* LEN bytes, the way LEN one-byte calls at ADDR, ADDR+1 and on would
   move them, in as few calls as that allows: an unreadable byte is 0;
   a write gives the first refusal, with the bytes in front written */
void     mem_get_bytes( ADDR addr, uint8_t *buf, uint32_t len );
int      mem_put_bytes( ADDR addr, const uint8_t *buf, uint32_t len );
int      mem_is_low( ADDR addr );
uint32_t mem_seg_end( ADDR addr );  /* the first offset past the segment */
void     addr_add( ADDR *addr, uint32_t n ); /* wraps at 64K in the first megabyte */
void     out_addr( ADDR addr );
int      addr_width( ADDR addr );
void     work_reset( void );

/* CMDS.C */
void  cmd_compare( void );
void  cmd_dump( void );
void  cmd_enter( void );
void  cmd_fill( void );
void  cmd_hex( void );
void  cmd_input( void );
void  cmd_load( void );
void  cmd_move( void );
void  cmd_name( void );
void  cmd_output( void );
void  cmd_search( void );
void  cmd_write( void );
void  cmd_ems( void );
void  cmd_help( void );
void  load_file( const ADDR *where );
void  quit( int code );

/* REGS.C */
void  cmd_register( void );
void  show_regs( void );
void  regs_reset( void );

/* RUN.C */
void  cmd_go( void );
void  cmd_trace( int proceed );
void  prog_release( void );

/* DIS.C - the disassembler */
#define DIS_MAX         16          /* the longest instruction there is */
typedef struct {
    uint32_t len;           /* bytes it takes */
    char     text[80];      /* mnemonic, padded, and operands */
    int      mem_seg;       /* a memory operand: its segment register, -1 none */
    uint32_t mem_off;       /* ...its effective offset */
    int      mem_size;      /* ...and its size in bytes */
    int      kind;          /* DK_* for T and P */
} DISASM;

#define DK_OTHER        0
#define DK_CALL         1   /* CALL: P steps over it */
#define DK_INT          2   /* INT n, INTO: stepped over always */
#define DK_INT3         3
#define DK_LOOP         4   /* LOOPxx: P steps over it */
#define DK_REP          5   /* a REP prefix on a string instruction */
#define DK_JUMP         7
#define DK_PREFIX       8   /* 16-bit: a prefix on a line of its own */

void  disasm( ADDR addr, const uint8_t *code, int use32, DISASM *dis );
void  cmd_unassemble( void );

/* the names U prints, which A reads back */
extern const char * const dis_reg8[8];      /* AL..BH */
extern const char * const dis_reg16[8];     /* AX..DI */
extern const char * const dis_reg32[8];     /* EAX..EDI */
extern const char * const dis_sreg[8];      /* ES CS SS DS FS GS */
extern const char * const dis_base16[8];    /* a 16-bit address's r/m: BX+SI..BX */
extern const char * const dis_grp1[8];      /* ADD..CMP: the arithmetic families */
extern const char * const dis_grp2[8];      /* ROL..SAR, "???" for /6 */
extern const char * const dis_grp3[8];      /* TEST, "???", NOT..IDIV */
extern const char * const dis_jcc[16];      /* JO..JG */
void  show_insn( ADDR addr, int with_mem, DISASM *made );  /* MADE may be NULL */

/* ASM.C - the assembler */
void  cmd_assemble( void );

/* MSG.C */
extern const char msg_error[];
extern const char msg_ended[];
extern const char msg_nofile[];
extern const char msg_writing[];
extern const char msg_bytes[];
extern const char msg_noexe[];
extern const char msg_noname[];
extern const char msg_access[];
extern const char msg_nocreate[];
extern const char msg_diskfull[];
extern const char msg_rderr[];
extern const char msg_wrerr[];
extern const char msg_noems[];
extern const char msg_nomem[];
extern const char msg_norun[];
extern const char msg_noprog[];
extern const char msg_toobig[];
extern const char * const help_lines[];

#endif
