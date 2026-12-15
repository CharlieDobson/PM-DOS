/*
 * X87EMU.H - the coprocessor, for a native program on a machine that
 *            has none
 *
 * A 386 without a 387 and a 486SX execute no floating-point instruction
 * at all.  With EM set in CR0 every one of them is exception 7 instead,
 * and for a native program that exception comes here (IO\FPU.INC,
 * fpu_nm): the instruction is decoded, carried out on a state kept in
 * memory, and stepped over.  A DOS box and a DPMI client are not
 * emulated - they were never given a coprocessor on such a machine and
 * bring their own emulators, as they always have.
 *
 * ONE NUMBER FORMAT DOES ALL THE ARITHMETIC: a 128-bit significand with
 * a 32-bit exponent (wide).  Every operand the 387 can be handed fits in
 * it exactly, the product of two of them fits exactly, and a sum,
 * quotient or root is carried far enough past 64 bits that rounding it
 * once gives the answer IEEE arithmetic asks for.  The transcendental
 * instructions use the same format, so their results are good to the
 * last of the 64 bits.
 *
 * Built with wcc386 into X87EMU.SYS, a 32-bit driver, behind X87DRV.ASM
 * (which hands the kernel x87_trap and x87_init, and gives this code
 * fpu_uok).  It was in PMIO's image until the driver was made.  The code
 * runs at ring 0 with interrupts off, in the flat segment, and has no
 * data of its own: the state is PMIO's (fpu_emst), and every table is
 * constant and lives in the code segment (-zc).  No 64-bit integer type
 * is used, because wcc386 would call run-time helpers for it.
 */
#ifndef X87EMU_H
#define X87EMU_H

#include <stdint.h>

/*---------------------------------------------------------------------
 * The working number
 *-------------------------------------------------------------------*/
typedef struct {
    uint32_t m[4];        /* the significand, m[3] the most significant */
    int32_t  e;           /* value = m * 2^(e - 127); normalized, bit 127
                             is set and 2^e <= |value| < 2^(e + 1) */
    unsigned char sign;   /* 1: negative */
    unsigned char kind;   /* K_* */
    unsigned char denorm; /* it was a denormal when it was read */
    uint8_t  pad;
} wide;

#define K_ZERO          0
#define K_FIN           1
#define K_INF           2
#define K_QNAN          3
#define K_SNAN          4
#define K_BAD           5       /* a format the 387 refuses: an unnormal,
                                   a pseudo-NaN, a pseudo-infinity */

/* the three formats a result can be fitted to */
#define EXT_BIAS        16383
#define EXT_EMIN        (-16382)
#define EXT_EMAX        16383
#define DBL_BIAS        1023
#define DBL_EMIN        (-1022)
#define DBL_EMAX        1023
#define FLT_BIAS        127
#define FLT_EMIN        (-126)
#define FLT_EMAX        127

/*---------------------------------------------------------------------
 * The coprocessor's own state, kept by PMIO (FPU.INC, fpu_emst)
 *-------------------------------------------------------------------*/
typedef struct {
    uint32_t lo, hi;    /* the significand; bit 31 of hi is the units bit */
    uint16_t se;        /* the sign and the biased exponent */
    uint16_t pad;
} xreg;

typedef struct {
    xreg     st[8];     /* by physical number, not by stack position */
    uint16_t cw, sw;    /* the top of the stack is in sw, bits 11-13 */
    uint16_t fop, fcs;  /* the last instruction that was not a control */
    uint16_t fds;       /* instruction, and its memory operand */
    uint8_t  empty;     /* bit n set: physical register n is empty */
    uint8_t  pad;
    uint32_t fip, fdp;
} x87state;

#define X87_STATE       128     /* what FPU.INC keeps for it (X87_STATE) */

#define CW_IM           0x0001
#define CW_DM           0x0002
#define CW_ZM           0x0004
#define CW_OM           0x0008
#define CW_UM           0x0010
#define CW_PM           0x0020
#define CW_PC           0x0300
#define CW_RC           0x0C00
#define CW_INIT         0x037F

#define SW_IE           0x0001
#define SW_DE           0x0002
#define SW_ZE           0x0004
#define SW_OE           0x0008
#define SW_UE           0x0010
#define SW_PE           0x0020
#define SW_SF           0x0040
#define SW_ES           0x0080
#define SW_C0           0x0100
#define SW_C1           0x0200
#define SW_C2           0x0400
#define SW_TOP          0x3800
#define SW_C3           0x4000
#define SW_B            0x8000
#define SW_EXC          0x003F
#define SW_CC           (SW_C0 | SW_C1 | SW_C2 | SW_C3)

#define RC_NEAR         0
#define RC_DOWN         1
#define RC_UP           2
#define RC_CHOP         3

/* What fitting a result says, beyond the status bits: the result was
   tiny before the denormal step, which is underflow when UE is unmasked
   whether or not anything was lost (x87_fit's caller decides). */
#define F_TINY          0x10000

/*---------------------------------------------------------------------
 * What fpu_nm hands over: the fault frame and the six segments
 *-------------------------------------------------------------------*/
typedef struct {
    uint32_t edi, esi, ebp, esp0, ebx, edx, ecx, eax;   /* PUSHAD */
    uint32_t vec, err, eip, cs, eflags, esp, ss;        /* the fault */
} x87frame;

typedef struct {
    uint32_t base, limit;
    uint16_t sel;
    uint8_t  ok;        /* the selector describes a segment */
    uint8_t  pad;
} x87seg;

/* in the order a segment register is numbered: ES CS SS DS FS GS */
#define SEG_ES          0
#define SEG_CS          1
#define SEG_SS          2
#define SEG_DS          3
#define SEG_FS          4
#define SEG_GS          5

/* x87_trap's answer: resumed, or the exception the program takes */
#define TRAP_DONE       0
#define TRAP_UD         6
#define TRAP_GP         13
#define TRAP_MF         16

#define EFL_CF          0x0001
#define EFL_PF          0x0004
#define EFL_AF          0x0010
#define EFL_ZF          0x0040
#define EFL_SF          0x0080
#define EFL_OF          0x0800

/*---------------------------------------------------------------------
 * One instruction, as X87EMU.C has decoded it
 *-------------------------------------------------------------------*/
typedef struct {
    x87frame *frame;
    x87seg   *segs;
    x87state *st;
    uint32_t  start;      /* the instruction's first byte, prefixes and all */
    uint32_t  next;       /* the byte after the last one read */
    uint8_t  *code;       /* the instruction's MAXLEN bytes, when the
                             program could read them all; else 0 */
    uint32_t  ea;         /* the memory operand's offset... */
    int       easeg;      /* ...and its segment */
    int       sreg;       /* a segment override, or -1 */
    uint32_t  exc;        /* the status bits this instruction raised */
    unsigned char o16;    /* a 66h prefix: 16-bit environment layouts */
    unsigned char a16;    /* a 67h prefix: 16-bit addressing */
    uint8_t   esc;        /* the escape byte, D8h to DFh, less D8h */
    uint8_t   modrm;
    unsigned char fault;  /* the TRAP_* the instruction ends with, or 0 */
    uint8_t   pad[3];
} x87ctx;

/* the formats a memory operand can have */
#define FMT_F32         0
#define FMT_F64         1
#define FMT_F80         2
#define FMT_I16         3
#define FMT_I32         4
#define FMT_I64         5
#define FMT_BCD         6

/* the arithmetic, numbered as the ModRM reg field numbers it after D8h */
#define OP_ADD          0
#define OP_MUL          1
#define OP_COM          2
#define OP_COMP         3
#define OP_SUB          4
#define OP_SUBR         5
#define OP_DIV          6
#define OP_DIVR         7

/* how op_compare is to compare */
#define CMP_QUIET       1       /* FUCOM: only a signaling NaN is invalid */
#define CMP_EFLAGS      2       /* FCOMI: the answer goes to EFLAGS */

/* X87EMU.C, for X87OPS.C */
int      xs_stop( x87ctx *c, uint32_t bits );
int      xs_rc( x87ctx *c );
int      xs_pc( x87ctx *c );
int      xs_empty( x87ctx *c, int i );
void     xs_get( x87ctx *c, int i, wide *w );
void     xs_getraw( x87ctx *c, int i, xreg *x );
void     xs_put( x87ctx *c, int i, const wide *w );
void     xs_putraw( x87ctx *c, int i, const xreg *x );
void     xs_pop( x87ctx *c );
int      xs_push( x87ctx *c );
int      xs_under( x87ctx *c );
void     xs_cc( x87ctx *c, uint32_t cc );
void     xs_result( x87ctx *c, int i, wide *r, int prec );
void     xs_indef( wide *w );
uint8_t *xs_mem( x87ctx *c, unsigned int len );

/* X87OPS.C, for X87EMU.C */
void op_math( x87ctx *c, int op, int dst, int src, int pops );
void op_mathmem( x87ctx *c, int op, int fmt );
void op_compare( x87ctx *c, int src, const wide *b, int mode, int pops );
void op_load( x87ctx *c, int fmt );
void op_store( x87ctx *c, int fmt, int pops );
void op_fn( x87ctx *c );

/*---------------------------------------------------------------------
 * PMIO's side (FPU.INC)
 *-------------------------------------------------------------------*/
uint32_t x87_trap( x87frame *frame, x87seg *segs, x87state *st );
#pragma aux x87_trap "*" parm [eax] [edx] [ebx] value [eax];
void x87_init( x87state *st );
#pragma aux x87_init "*" parm [eax];

/* usr_wok, as a C function can call it: 1 if ring 3 could write every
   byte of the range itself, 0 if not */
uint32_t fpu_uok( uint32_t lin, unsigned int len );
#pragma aux fpu_uok "*" parm [eax] [ecx] value [eax] modify exact [eax];

/*---------------------------------------------------------------------
 * 32-by-32 multiply and 64-by-32 divide, as the instructions do them
 *-------------------------------------------------------------------*/
uint32_t mul32( uint32_t a, uint32_t b, uint32_t *hi );
#pragma aux mul32 = \
        "mul edx" \
        "mov [ebx],edx" \
        parm [eax] [edx] [ebx] value [eax] modify exact [eax edx];

/* Four-word numbers, the low word first.  m_shl1: m <<= 1, and the bit
   that falls off the top.  m_sub: a -= b, and the borrow out.  m_less:
   1 if a < b.  The root runs m_shl1 once a bit, and a divide by a
   number that is not normalized (none is) all three once a quotient
   bit: as C functions they were three calls and about 90 instructions
   a bit, in line they are about 20 (2026-12-14).  The divide and the
   remainder go 32 bits a step (X87NUM.C, m_digit). */
uint32_t m_shl1( uint32_t *m );
#pragma aux m_shl1 = \
        "shl dword ptr [esi],1" \
        "rcl dword ptr [esi+4],1" \
        "rcl dword ptr [esi+8],1" \
        "rcl dword ptr [esi+12],1" \
        "mov eax,0" \
        "adc eax,0" \
        parm [esi] value [eax] modify exact [eax];
uint32_t m_sub( uint32_t *a, const uint32_t *b );
#pragma aux m_sub = \
        "mov eax,[edi]" \
        "sub [esi],eax" \
        "mov eax,[edi+4]" \
        "sbb [esi+4],eax" \
        "mov eax,[edi+8]" \
        "sbb [esi+8],eax" \
        "mov eax,[edi+12]" \
        "sbb [esi+12],eax" \
        "mov eax,0" \
        "adc eax,0" \
        parm [esi] [edi] value [eax] modify exact [eax];
uint32_t m_less( const uint32_t *a, const uint32_t *b );
#pragma aux m_less = \
        "mov eax,[esi]" \
        "sub eax,[edi]" \
        "mov eax,[esi+4]" \
        "sbb eax,[edi+4]" \
        "mov eax,[esi+8]" \
        "sbb eax,[edi+8]" \
        "mov eax,[esi+12]" \
        "sbb eax,[edi+12]" \
        "mov eax,0" \
        "adc eax,0" \
        parm [esi] [edi] value [eax] modify exact [eax];

/* u[0..4] -= q * v[0..3], and 1 if that went below zero.  Each word's
   product plus the carry in is at most 2^64 - 2^32, so its high word
   plus the borrow out fits in a register (X87NUM.C, m_digit). */
uint32_t m_mulsub( uint32_t *u, const uint32_t *v, uint32_t q );
#pragma aux m_mulsub = \
        "mov eax,[edi]" \
        "mul ecx" \
        "sub [esi],eax" \
        "adc edx,0" \
        "mov ebx,edx" \
        "mov eax,[edi+4]" \
        "mul ecx" \
        "add eax,ebx" \
        "adc edx,0" \
        "sub [esi+4],eax" \
        "adc edx,0" \
        "mov ebx,edx" \
        "mov eax,[edi+8]" \
        "mul ecx" \
        "add eax,ebx" \
        "adc edx,0" \
        "sub [esi+8],eax" \
        "adc edx,0" \
        "mov ebx,edx" \
        "mov eax,[edi+12]" \
        "mul ecx" \
        "add eax,ebx" \
        "adc edx,0" \
        "sub [esi+12],eax" \
        "adc edx,0" \
        "sub [esi+16],edx" \
        "mov eax,0" \
        "adc eax,0" \
        parm [esi] [edi] [ecx] value [eax] modify exact [eax ebx edx];

/* (hi:lo) / d with hi < d, so that the quotient fits */
uint32_t div32( uint32_t lo, uint32_t hi, uint32_t d, uint32_t *rem );
#pragma aux div32 = \
        "div ecx" \
        "mov [ebx],edx" \
        parm [eax] [edx] [ecx] [ebx] value [eax] modify exact [eax edx];

/*---------------------------------------------------------------------
 * X87NUM.C
 *-------------------------------------------------------------------*/
void     w_zero( wide *w );
void     w_one( wide *w );
void     w_set( wide *w, const uint32_t *k );   /* a table constant */
int      w_mzero( const wide *w );
void     w_norm( wide *w );
void     w_shr( wide *w, int32_t count );
int      w_cmpmag( const wide *a, const wide *b );
void     w_add( wide *res, const wide *a, const wide *b );
void     w_sub( wide *res, const wide *a, const wide *b );
void     w_mul( wide *res, const wide *a, const wide *b );
void     w_div( wide *res, const wide *a, const wide *b, int bits );
void     w_sqrt( wide *res, const wide *a, int bits );
uint32_t w_prem( wide *r, const wide *x, const wide *y, int n );
uint32_t w_bit( const wide *w, int n );
void     w_divs( wide *w, uint32_t divisor );
void     w_muls( wide *w, uint32_t factor );
void     w_int( wide *w, uint32_t value );
uint32_t w_rint( wide *w, int rc );
uint32_t w_round( wide *w, int keep, int rc );
uint32_t w_fit( wide *w, int prec, int32_t emin, int32_t emax, int rc );

void     x_unpack( wide *w, const xreg *x );
void     x_pack( xreg *x, const wide *w );
void     d_unpack( wide *w, uint32_t lo, uint32_t hi );
void     d_pack( const wide *w, uint32_t *lo, uint32_t *hi );
void     f_unpack( wide *w, uint32_t bits );
uint32_t f_pack( const wide *w );
void     i_unpack( wide *w, uint32_t lo, uint32_t hi );
int      i_pack( const wide *w, uint32_t *lo, uint32_t *hi );

/* the results of w_round */
#define R_INEXACT       1
#define R_UP            2

/*---------------------------------------------------------------------
 * X87FN.C - each takes finite operands, gives the result unrounded
 *-------------------------------------------------------------------*/
void fn_log2( wide *res, const wide *x );
void fn_log2p1( wide *res, const wide *x );
void fn_exp2m1( wide *res, const wide *x );
void fn_atan2( wide *res, const wide *y, const wide *x );
int  fn_sincos( wide *sinv, wide *cosv, const wide *x, int which );
void fn_const( wide *w, int which );

#define KC_LOG2_10      0       /* FLDL2T */
#define KC_LOG2_E       1       /* FLDL2E */
#define KC_PI           2       /* FLDPI */
#define KC_LOG10_2      3       /* FLDLG2 */
#define KC_LN_2         4       /* FLDLN2 */

#endif
