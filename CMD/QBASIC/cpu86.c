/*
 * CPU86.C - the processor CALL ABSOLUTE's machine code runs on.
 *
 * THERE IS NO REAL MODE HERE (MACH.C), so the 16-bit code a program has
 * put in an array or a string is not handed to the processor: it is read
 * an instruction at a time and carried out here, on the megabyte MACH.C
 * puts together for PEEK and POKE.  That is slow beside the real thing
 * and fast beside the BASIC round it, and it is enough for what such
 * code is: a few dozen bytes that load the registers, call the mouse
 * driver and store the answers.
 *
 * THE INSTRUCTIONS are the 8086's and the 80186's (PUSH of a number,
 * PUSHA, ENTER, shifts by a count, IMUL by a number, INS and OUTS).
 * Anything newer - an operand-size prefix, a 0Fh opcode, FS and GS - and
 * the coprocessor's instructions stop the run with "Advanced feature
 * unavailable", and so do HLT and a jump to anywhere but the program's
 * own memory: what would hang or crash a real machine is an error the
 * program can be shown.  Shift counts are taken modulo 32 and PUSH SP
 * pushes the old SP, as every processor since the 80286 does.
 *
 * A RUN ENDS at the far return to CPU_STOP_SEG:CPU_STOP_OFF, the return
 * address MACH.C put on the stack.  Ports go where INP and OUT go and an
 * interrupt to mach_int, which knows the ones there are.
 */
#include "qb.h"
#include "cpu86.h"

#define F_CF    0x0001
#define F_PF    0x0004
#define F_AF    0x0010
#define F_ZF    0x0040
#define F_SF    0x0080
#define F_DF    0x0400
#define F_OF    0x0800
#define F_KEPT  0x0FD5          /* the flags there are */
#define F_ONES  0x0002          /* ...and the bit that is always set */

#define BREATHE_EVERY   4096    /* instructions between looks at the keys */
#define MAX_PREFIXES    8

enum { ALU_ADD, ALU_OR, ALU_ADC, ALU_SBB, ALU_AND, ALU_SUB, ALU_XOR, ALU_CMP };

static CPU86 *cpu;
static int    fault;            /* the E_* the run stops with; 0 while it goes */
static int    seg_over;         /* the segment a prefix named, or -1 */

/* what the last ModRM byte named */
static int          op_is_reg;  /* its r/m is a register: op_rm */
static unsigned int op_reg, op_rm;
static unsigned int op_seg, op_off;

#define REG( n )    (cpu->reg[n])
#define SEG( n )    (cpu->seg[n])
#define FL          (cpu->flags)

/* ------------------------------------------------------------------ */
/* memory                                                              */
/* ------------------------------------------------------------------ */

static uint32_t linear( unsigned int seg, unsigned int off )
{
    return (((uint32_t)seg << 4) + (off & 0xFFFF)) & 0xFFFFFUL;
}

static unsigned int mem8( unsigned int seg, unsigned int off )
{
    int val = mach_peek( linear( seg, off ) );

    if ( val < 0 ) {
        if ( !fault ) {
            fault = E_OUT_OF_STRSPACE;
        }
        return 0;
    }
    return (unsigned int)val;
}

static unsigned int mem16( unsigned int seg, unsigned int off )
{
    unsigned int low = mem8( seg, off );

    return low | (mem8( seg, off + 1 ) << 8);
}

/* nothing is written once the run has failed: the instruction that
   failed may have read zeros for its operands */
static void put8( unsigned int seg, unsigned int off, unsigned int val )
{
    int rc;

    if ( fault ) {
        return;
    }
    rc = mach_poke( linear( seg, off ), (int)(val & 0xFF) );
    if ( rc != 0 ) {
        fault = rc;
    }
}

static void put16( unsigned int seg, unsigned int off, unsigned int val )
{
    put8( seg, off, val );
    put8( seg, off + 1, val >> 8 );
}

static unsigned int fetch8( void )
{
    int val = mach_code( linear( SEG( S_CS ), cpu->ip ) );

    cpu->ip++;
    if ( val < 0 ) {
        if ( !fault ) {
            fault = val == -1 ? E_OUT_OF_STRSPACE : E_ADVANCED;
        }
        return 0;
    }
    return (unsigned int)val;
}

static unsigned int fetch16( void )
{
    unsigned int low = fetch8();

    return low | (fetch8() << 8);
}

/* a byte as a signed displacement, in 16 bits */
static unsigned int fetch_s8( void )
{
    return (unsigned int)(int)(int8_t)fetch8() & 0xFFFF;
}

static void push16( unsigned int val )
{
    REG( R_SP ) = (uint16_t)(REG( R_SP ) - 2);
    put16( SEG( S_SS ), REG( R_SP ), val );
}

static unsigned int pop16( void )
{
    unsigned int val = mem16( SEG( S_SS ), REG( R_SP ) );

    REG( R_SP ) = (uint16_t)(REG( R_SP ) + 2);
    return val;
}

/* ------------------------------------------------------------------ */
/* operands                                                            */
/* ------------------------------------------------------------------ */

static unsigned int get_r8( unsigned int num )
{
    return num < 4 ? REG( num ) & 0xFF : REG( num - 4 ) >> 8;
}

static void set_r8( unsigned int num, unsigned int val )
{
    if ( num < 4 ) {
        REG( num ) = (uint16_t)((REG( num ) & 0xFF00) | (val & 0xFF));
    } else {
        REG( num - 4 ) = (uint16_t)((REG( num - 4 ) & 0x00FF) | ((val & 0xFF) << 8));
    }
}

/* the segment an operand in memory is in: the prefix's, or its own */
static unsigned int data_seg( int usual )
{
    return SEG( seg_over >= 0 ? seg_over : usual );
}

static void modrm( void )
{
    unsigned int byte = fetch8(), mod = byte >> 6, off;
    int usual = S_DS;

    op_reg = (byte >> 3) & 7;
    op_rm = byte & 7;
    op_is_reg = mod == 3;
    if ( op_is_reg ) {
        return;
    }
    switch ( op_rm ) {
    case 0:  off = REG( R_BX ) + REG( R_SI ); break;
    case 1:  off = REG( R_BX ) + REG( R_DI ); break;
    case 2:  off = REG( R_BP ) + REG( R_SI ); usual = S_SS; break;
    case 3:  off = REG( R_BP ) + REG( R_DI ); usual = S_SS; break;
    case 4:  off = REG( R_SI ); break;
    case 5:  off = REG( R_DI ); break;
    case 6:
        if ( mod == 0 ) {
            off = fetch16();
        } else {
            off = REG( R_BP );
            usual = S_SS;
        }
        break;
    default: off = REG( R_BX ); break;
    }
    if ( mod == 1 ) {
        off += fetch_s8();
    } else if ( mod == 2 ) {
        off += fetch16();
    }
    op_off = off & 0xFFFF;
    op_seg = data_seg( usual );
}

static unsigned int get_rm( int wide )
{
    if ( op_is_reg ) {
        return wide ? REG( op_rm ) : get_r8( op_rm );
    }
    return wide ? mem16( op_seg, op_off ) : mem8( op_seg, op_off );
}

static void set_rm( int wide, unsigned int val )
{
    if ( op_is_reg ) {
        if ( wide ) {
            REG( op_rm ) = (uint16_t)val;
        } else {
            set_r8( op_rm, val );
        }
    } else if ( wide ) {
        put16( op_seg, op_off, val );
    } else {
        put8( op_seg, op_off, val );
    }
}

static unsigned int get_reg( int wide )
{
    return wide ? REG( op_reg ) : get_r8( op_reg );
}

static void set_reg( int wide, unsigned int val )
{
    if ( wide ) {
        REG( op_reg ) = (uint16_t)val;
    } else {
        set_r8( op_reg, val );
    }
}

static unsigned int get_acc( int wide )
{
    return wide ? REG( R_AX ) : REG( R_AX ) & 0xFF;
}

static void set_acc( int wide, unsigned int val )
{
    if ( wide ) {
        REG( R_AX ) = (uint16_t)val;
    } else {
        set_r8( 0, val );
    }
}

static unsigned int fetch_imm( int wide )
{
    return wide ? fetch16() : fetch8();
}

/* ------------------------------------------------------------------ */
/* arithmetic                                                          */
/* ------------------------------------------------------------------ */

static void set_flag( unsigned int flag, int on )
{
    if ( on ) {
        FL |= (uint16_t)flag;
    } else {
        FL &= (uint16_t)~flag;
    }
}

/* sign, zero and parity (of the low byte: set for an even count of ones) */
static void set_szp( unsigned int res, int wide )
{
    unsigned int low = res & 0xFF;

    set_flag( F_ZF, (res & (wide ? 0xFFFFU : 0xFFU)) == 0 );
    set_flag( F_SF, (res & (wide ? 0x8000U : 0x80U)) != 0 );
    low ^= low >> 4;
    set_flag( F_PF, (0x9669U >> (low & 15)) & 1 );
}

static unsigned int alu( int op, unsigned int lhs, unsigned int rhs, int wide )
{
    unsigned int mask = wide ? 0xFFFFU : 0xFFU, sign = wide ? 0x8000U : 0x80U;
    unsigned int carry = (op == ALU_ADC || op == ALU_SBB) ? (unsigned int)(FL & F_CF) : 0;
    unsigned int res;

    FL &= (uint16_t)~(F_CF | F_OF | F_AF);
    switch ( op ) {
    case ALU_ADD:
    case ALU_ADC:
        res = lhs + rhs + carry;
        set_flag( F_CF, res > mask );
        set_flag( F_OF, (~(lhs ^ rhs) & (lhs ^ res) & sign) != 0 );
        set_flag( F_AF, ((lhs ^ rhs ^ res) & 0x10) != 0 );
        break;
    case ALU_SUB:
    case ALU_SBB:
    case ALU_CMP:
        res = lhs - rhs - carry;
        set_flag( F_CF, res > mask );           /* it went below zero */
        set_flag( F_OF, ((lhs ^ rhs) & (lhs ^ res) & sign) != 0 );
        set_flag( F_AF, ((lhs ^ rhs ^ res) & 0x10) != 0 );
        break;
    case ALU_OR:  res = lhs | rhs; break;
    case ALU_AND: res = lhs & rhs; break;
    default:      res = lhs ^ rhs; break;
    }
    res &= mask;
    set_szp( res, wide );
    return res;
}

/* INC and DEC leave the carry alone */
static unsigned int inc_dec( unsigned int val, int down, int wide )
{
    unsigned int carry = FL & F_CF;
    unsigned int res = alu( down ? ALU_SUB : ALU_ADD, val, 1, wide );

    FL = (uint16_t)((FL & ~F_CF) | carry);
    return res;
}

/* the shifts and rotates, in the order their opcodes number them: ROL,
   ROR, RCL, RCR, SHL, SHR, SHL again, SAR */
static unsigned int shift( unsigned int op, unsigned int val, unsigned int count, int wide )
{
    unsigned int mask = wide ? 0xFFFFU : 0xFFU, sign = wide ? 0x8000U : 0x80U;
    unsigned int res = val & mask, carry = 0, i;

    count &= 31;
    if ( count == 0 ) {
        return res;
    }
    for ( i = 0; i < count; i++ ) {
        switch ( op ) {
        case 0:
            carry = (res & sign) != 0;
            res = ((res << 1) | carry) & mask;
            break;
        case 1:
            carry = res & 1;
            res = (res >> 1) | (carry ? sign : 0);
            break;
        case 2:
            carry = (res & sign) != 0;
            res = ((res << 1) | (unsigned int)(FL & F_CF)) & mask;
            break;
        case 3:
            carry = res & 1;
            res = (res >> 1) | ((FL & F_CF) ? sign : 0);
            break;
        case 5:
            carry = res & 1;
            res >>= 1;
            break;
        case 7:
            carry = res & 1;
            res = (res >> 1) | (res & sign);
            break;
        default:
            carry = (res & sign) != 0;
            res = (res << 1) & mask;
            break;
        }
        set_flag( F_CF, (int)carry );
    }
    /* the overflow flag as a shift by one leaves it */
    switch ( op ) {
    case 1:
    case 3:
        set_flag( F_OF, ((res ^ (res << 1)) & sign) != 0 );
        break;
    case 5:
        set_flag( F_OF, (val & sign) != 0 );
        break;
    case 7:
        set_flag( F_OF, 0 );
        break;
    default:
        set_flag( F_OF, ((res & sign) != 0) != (carry != 0) );
        break;
    }
    if ( op >= 4 ) {
        set_szp( res, wide );
        FL &= (uint16_t)~F_AF;
    }
    return res;
}

/* TEST, NOT, NEG, MUL, IMUL, DIV and IDIV of the operand modrm() named.
   A quotient that does not fit is the processor's divide error. */
static void group3( int wide )
{
    unsigned int val = get_rm( wide ), low;
    uint32_t prod, num, quot, rem;
    int32_t snum, sdiv, squot, srem;

    switch ( op_reg ) {
    case 0:
    case 1:
        alu( ALU_AND, val, fetch_imm( wide ), wide );
        break;
    case 2:
        set_rm( wide, ~val );
        break;
    case 3:
        set_rm( wide, alu( ALU_SUB, 0, val, wide ) );
        break;
    case 4:
        if ( wide ) {
            prod = (uint32_t)REG( R_AX ) * val;
            REG( R_AX ) = (uint16_t)prod;
            REG( R_DX ) = (uint16_t)(prod >> 16);
            low = REG( R_DX );
        } else {
            prod = (uint32_t)(REG( R_AX ) & 0xFF) * val;
            REG( R_AX ) = (uint16_t)prod;
            low = REG( R_AX ) >> 8;
        }
        set_flag( F_CF | F_OF, low != 0 );
        break;
    case 5:
        if ( wide ) {
            snum = (int32_t)(int16_t)REG( R_AX ) * (int32_t)(int16_t)val;
            REG( R_AX ) = (uint16_t)snum;
            REG( R_DX ) = (uint16_t)((uint32_t)snum >> 16);
            set_flag( F_CF | F_OF, snum != (int32_t)(int16_t)snum );
        } else {
            snum = (int32_t)(int8_t)REG( R_AX ) * (int32_t)(int8_t)val;
            REG( R_AX ) = (uint16_t)snum;
            set_flag( F_CF | F_OF, snum != (int32_t)(int8_t)snum );
        }
        break;
    case 6:
        if ( val == 0 ) {
            fault = E_DIV_ZERO;
            break;
        }
        if ( wide ) {
            num = ((uint32_t)REG( R_DX ) << 16) | REG( R_AX );
            quot = num / val;
            rem = num % val;
            if ( quot > 0xFFFFUL ) {
                fault = E_DIV_ZERO;
                break;
            }
            REG( R_AX ) = (uint16_t)quot;
            REG( R_DX ) = (uint16_t)rem;
        } else {
            num = REG( R_AX );
            quot = num / val;
            rem = num % val;
            if ( quot > 0xFFUL ) {
                fault = E_DIV_ZERO;
                break;
            }
            REG( R_AX ) = (uint16_t)((rem << 8) | quot);
        }
        break;
    default:
        if ( val == 0 ) {
            fault = E_DIV_ZERO;
            break;
        }
        if ( wide ) {
            snum = (int32_t)(((uint32_t)REG( R_DX ) << 16) | REG( R_AX ));
            sdiv = (int32_t)(int16_t)val;
            if ( snum == (int32_t)0x80000000UL && sdiv == -1 ) {
                fault = E_DIV_ZERO;             /* (C's own division would trap) */
                break;
            }
            squot = snum / sdiv;
            srem = snum % sdiv;
            if ( squot > 32767L || squot < -32768L ) {
                fault = E_DIV_ZERO;
                break;
            }
            REG( R_AX ) = (uint16_t)squot;
            REG( R_DX ) = (uint16_t)srem;
        } else {
            snum = (int32_t)(int16_t)REG( R_AX );
            sdiv = (int32_t)(int8_t)val;
            squot = snum / sdiv;
            srem = snum % sdiv;
            if ( squot > 127L || squot < -128L ) {
                fault = E_DIV_ZERO;
                break;
            }
            REG( R_AX ) = (uint16_t)((((uint32_t)srem & 0xFF) << 8) | ((uint32_t)squot & 0xFF));
        }
        break;
    }
}

/* IMUL reg, r/m, number: the low word, and the flags set when the whole
   product did not fit in it */
static void imul3( unsigned int by )
{
    int32_t prod = (int32_t)(int16_t)get_rm( 1 ) * (int32_t)(int16_t)by;

    set_reg( 1, (unsigned int)prod & 0xFFFF );
    set_flag( F_CF | F_OF, prod != (int32_t)(int16_t)prod );
}

/* the decimal adjustments: DAA and DAS, AAA and AAS */
static void adjust_decimal( int subtract )
{
    unsigned int acc = REG( R_AX ) & 0xFF, was = acc;
    int carry = (FL & F_CF) != 0;

    if ( (acc & 0x0F) > 9 || (FL & F_AF) ) {
        acc = subtract ? acc - 6 : acc + 6;
        FL |= F_AF;
    } else {
        FL &= (uint16_t)~F_AF;
    }
    if ( was > 0x99 || carry ) {
        acc = subtract ? acc - 0x60 : acc + 0x60;
        carry = 1;
    }
    set_r8( 0, acc );
    set_flag( F_CF, carry );
    set_szp( acc & 0xFF, 0 );
}

static void adjust_ascii( int subtract )
{
    if ( (REG( R_AX ) & 0x0F) > 9 || (FL & F_AF) ) {
        if ( subtract ) {
            REG( R_AX ) = (uint16_t)(REG( R_AX ) - 6);
            set_r8( 4, get_r8( 4 ) - 1 );
        } else {
            REG( R_AX ) = (uint16_t)(REG( R_AX ) + 6);
            set_r8( 4, get_r8( 4 ) + 1 );
        }
        FL |= (uint16_t)(F_AF | F_CF);
    } else {
        FL &= (uint16_t)~(F_AF | F_CF);
    }
    REG( R_AX ) &= 0xFF0F;
}

/* ------------------------------------------------------------------ */
/* control                                                             */
/* ------------------------------------------------------------------ */

/* one of the sixteen conditions a jump tests */
static int condition( unsigned int code )
{
    int sign_is_over = ((FL & F_SF) != 0) == ((FL & F_OF) != 0);
    int res;

    switch ( (code >> 1) & 7 ) {
    case 0:  res = (FL & F_OF) != 0; break;
    case 1:  res = (FL & F_CF) != 0; break;
    case 2:  res = (FL & F_ZF) != 0; break;
    case 3:  res = (FL & (F_CF | F_ZF)) != 0; break;
    case 4:  res = (FL & F_SF) != 0; break;
    case 5:  res = (FL & F_PF) != 0; break;
    case 6:  res = !sign_is_over; break;
    default: res = (FL & F_ZF) != 0 || !sign_is_over; break;
    }
    return (code & 1) ? !res : res;
}

static void jump_short( int taken )
{
    unsigned int disp = fetch_s8();

    if ( taken ) {
        cpu->ip = (uint16_t)(cpu->ip + disp);
    }
}

static void software_int( unsigned int vector )
{
    int rc = mach_int( vector, cpu );

    if ( rc != 0 && !fault ) {
        fault = rc;
    }
}

static unsigned int io_in( unsigned int port, int wide )
{
    unsigned int val = (unsigned int)mach_port_in( port & 0xFFFF ) & 0xFF;

    if ( wide ) {
        val |= ((unsigned int)mach_port_in( (port + 1) & 0xFFFF ) & 0xFF) << 8;
    }
    return val;
}

static void io_out( unsigned int port, unsigned int val, int wide )
{
    mach_port_out( port & 0xFFFF, (int)(val & 0xFF) );
    if ( wide ) {
        mach_port_out( (port + 1) & 0xFFFF, (int)((val >> 8) & 0xFF) );
    }
}

/* MOVS, CMPS, STOS, LODS, SCAS, INS and OUTS, once or as REP says
   (1 REP and REPE, 2 REPNE) */
static void string_op( unsigned int opcode, int rep )
{
    int wide = (int)(opcode & 1);
    unsigned int step = wide ? 2 : 1, kind = opcode & 0xFE, src = data_seg( S_DS ), val;
    int compares = kind == 0xA6 || kind == 0xAE;

    if ( FL & F_DF ) {
        step = 0U - step;
    }
    for ( ;; ) {
        if ( rep && REG( R_CX ) == 0 ) {
            break;
        }
        switch ( kind ) {
        case 0xA4:
            val = wide ? mem16( src, REG( R_SI ) ) : mem8( src, REG( R_SI ) );
            if ( wide ) {
                put16( SEG( S_ES ), REG( R_DI ), val );
            } else {
                put8( SEG( S_ES ), REG( R_DI ), val );
            }
            REG( R_SI ) = (uint16_t)(REG( R_SI ) + step);
            REG( R_DI ) = (uint16_t)(REG( R_DI ) + step);
            break;
        case 0xA6:
            val = wide ? mem16( src, REG( R_SI ) ) : mem8( src, REG( R_SI ) );
            alu( ALU_CMP, val, wide ? mem16( SEG( S_ES ), REG( R_DI ) ) : mem8( SEG( S_ES ), REG( R_DI ) ), wide );
            REG( R_SI ) = (uint16_t)(REG( R_SI ) + step);
            REG( R_DI ) = (uint16_t)(REG( R_DI ) + step);
            break;
        case 0xAA:
            if ( wide ) {
                put16( SEG( S_ES ), REG( R_DI ), REG( R_AX ) );
            } else {
                put8( SEG( S_ES ), REG( R_DI ), REG( R_AX ) );
            }
            REG( R_DI ) = (uint16_t)(REG( R_DI ) + step);
            break;
        case 0xAC:
            set_acc( wide, wide ? mem16( src, REG( R_SI ) ) : mem8( src, REG( R_SI ) ) );
            REG( R_SI ) = (uint16_t)(REG( R_SI ) + step);
            break;
        case 0xAE:
            alu( ALU_CMP, get_acc( wide ), wide ? mem16( SEG( S_ES ), REG( R_DI ) ) : mem8( SEG( S_ES ), REG( R_DI ) ), wide );
            REG( R_DI ) = (uint16_t)(REG( R_DI ) + step);
            break;
        case 0x6C:
            val = io_in( REG( R_DX ), wide );
            if ( wide ) {
                put16( SEG( S_ES ), REG( R_DI ), val );
            } else {
                put8( SEG( S_ES ), REG( R_DI ), val );
            }
            REG( R_DI ) = (uint16_t)(REG( R_DI ) + step);
            break;
        default:
            io_out( REG( R_DX ), wide ? mem16( src, REG( R_SI ) ) : mem8( src, REG( R_SI ) ), wide );
            REG( R_SI ) = (uint16_t)(REG( R_SI ) + step);
            break;
        }
        if ( !rep ) {
            break;
        }
        REG( R_CX )--;
        if ( fault ) {
            break;
        }
        if ( compares && (rep == 1) != ((FL & F_ZF) != 0) ) {
            break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* one instruction after another                                       */
/* ------------------------------------------------------------------ */

static void far_to( unsigned int off, unsigned int seg )
{
    cpu->ip = (uint16_t)off;
    SEG( S_CS ) = (uint16_t)seg;
}

/* the instructions that are a ModRM byte and a group of eight: FEh and
   FFh */
static void group45( int wide )
{
    unsigned int val, seg;

    modrm();
    if ( op_reg >= 2 && !wide ) {
        fault = E_ADVANCED;
        return;
    }
    switch ( op_reg ) {
    case 0:
    case 1:
        set_rm( wide, inc_dec( get_rm( wide ), op_reg == 1, wide ) );
        break;
    case 2:
        val = get_rm( 1 );
        push16( cpu->ip );
        cpu->ip = (uint16_t)val;
        break;
    case 3:
    case 5:
        if ( op_is_reg ) {
            fault = E_ADVANCED;                 /* a far pointer is in memory */
            break;
        }
        val = mem16( op_seg, op_off );
        seg = mem16( op_seg, op_off + 2 );
        if ( op_reg == 3 ) {
            push16( SEG( S_CS ) );
            push16( cpu->ip );
        }
        far_to( val, seg );
        break;
    case 4:
        cpu->ip = (uint16_t)get_rm( 1 );
        break;
    case 6:
        push16( get_rm( 1 ) );
        break;
    default:
        fault = E_ADVANCED;
        break;
    }
}

static void execute( unsigned int opcode, int rep )
{
    int wide = (int)(opcode & 1);
    unsigned int val, other, count, level, frame;

    /* the eight two-operand operations, each in six forms */
    if ( opcode < 0x40 && (opcode & 7) < 6 ) {
        int op = (int)((opcode >> 3) & 7);
        switch ( opcode & 7 ) {
        case 0:
        case 1:
            modrm();
            val = alu( op, get_rm( wide ), get_reg( wide ), wide );
            if ( op != ALU_CMP ) {
                set_rm( wide, val );
            }
            break;
        case 2:
        case 3:
            modrm();
            val = alu( op, get_reg( wide ), get_rm( wide ), wide );
            if ( op != ALU_CMP ) {
                set_reg( wide, val );
            }
            break;
        default:
            val = alu( op, get_acc( wide ), fetch_imm( wide ), wide );
            if ( op != ALU_CMP ) {
                set_acc( wide, val );
            }
            break;
        }
        return;
    }
    if ( opcode >= 0x40 && opcode <= 0x5F ) {
        unsigned int num = opcode & 7;
        switch ( opcode & 0x18 ) {
        case 0x00: REG( num ) = (uint16_t)inc_dec( REG( num ), 0, 1 ); break;
        case 0x08: REG( num ) = (uint16_t)inc_dec( REG( num ), 1, 1 ); break;
        case 0x10: push16( REG( num ) ); break;
        default:   REG( num ) = (uint16_t)pop16(); break;
        }
        return;
    }
    if ( opcode >= 0x70 && opcode <= 0x7F ) {
        jump_short( condition( opcode ) );
        return;
    }
    if ( opcode >= 0xB0 && opcode <= 0xBF ) {
        if ( opcode & 8 ) {
            REG( opcode & 7 ) = (uint16_t)fetch16();
        } else {
            set_r8( opcode & 7, fetch8() );
        }
        return;
    }
    switch ( opcode ) {
    case 0x06: case 0x0E: case 0x16: case 0x1E:
        push16( SEG( (opcode >> 3) & 3 ) );
        break;
    case 0x07: case 0x17: case 0x1F:
        SEG( (opcode >> 3) & 3 ) = (uint16_t)pop16();
        break;
    case 0x27: adjust_decimal( 0 ); break;
    case 0x2F: adjust_decimal( 1 ); break;
    case 0x37: adjust_ascii( 0 ); break;
    case 0x3F: adjust_ascii( 1 ); break;
    case 0x60:
        val = REG( R_SP );
        push16( REG( R_AX ) );
        push16( REG( R_CX ) );
        push16( REG( R_DX ) );
        push16( REG( R_BX ) );
        push16( val );
        push16( REG( R_BP ) );
        push16( REG( R_SI ) );
        push16( REG( R_DI ) );
        break;
    case 0x61:
        REG( R_DI ) = (uint16_t)pop16();
        REG( R_SI ) = (uint16_t)pop16();
        REG( R_BP ) = (uint16_t)pop16();
        pop16();
        REG( R_BX ) = (uint16_t)pop16();
        REG( R_DX ) = (uint16_t)pop16();
        REG( R_CX ) = (uint16_t)pop16();
        REG( R_AX ) = (uint16_t)pop16();
        break;
    case 0x68:
        push16( fetch16() );
        break;
    case 0x69:
        modrm();
        imul3( fetch16() );
        break;
    case 0x6A:
        push16( fetch_s8() );
        break;
    case 0x6B:
        modrm();
        imul3( fetch_s8() );
        break;
    case 0x6C: case 0x6D: case 0x6E: case 0x6F:
    case 0xA4: case 0xA5: case 0xA6: case 0xA7:
    case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
        string_op( opcode, rep );
        break;
    case 0x80: case 0x81: case 0x82: case 0x83:
        modrm();
        other = opcode == 0x83 ? fetch_s8() : fetch_imm( opcode == 0x81 );
        val = alu( (int)op_reg, get_rm( wide ), other, wide );
        if ( op_reg != ALU_CMP ) {
            set_rm( wide, val );
        }
        break;
    case 0x84: case 0x85:
        modrm();
        alu( ALU_AND, get_rm( wide ), get_reg( wide ), wide );
        break;
    case 0x86: case 0x87:
        modrm();
        val = get_rm( wide );
        set_rm( wide, get_reg( wide ) );
        set_reg( wide, val );
        break;
    case 0x88: case 0x89:
        modrm();
        set_rm( wide, get_reg( wide ) );
        break;
    case 0x8A: case 0x8B:
        modrm();
        set_reg( wide, get_rm( wide ) );
        break;
    case 0x8C:
        modrm();
        set_rm( 1, SEG( op_reg & 3 ) );
        break;
    case 0x8D:
        modrm();
        if ( op_is_reg ) {
            fault = E_ADVANCED;
            break;
        }
        REG( op_reg ) = (uint16_t)op_off;
        break;
    case 0x8E:
        modrm();
        if ( (op_reg & 3) == S_CS ) {
            fault = E_ADVANCED;                 /* no processor since the 8086 loads CS so */
            break;
        }
        SEG( op_reg & 3 ) = (uint16_t)get_rm( 1 );
        break;
    case 0x8F:
        modrm();
        set_rm( 1, pop16() );
        break;
    case 0x90:
        break;
    case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
        val = REG( opcode & 7 );
        REG( opcode & 7 ) = REG( R_AX );
        REG( R_AX ) = (uint16_t)val;
        break;
    case 0x98:
        REG( R_AX ) = (uint16_t)(int16_t)(int8_t)REG( R_AX );
        break;
    case 0x99:
        REG( R_DX ) = (uint16_t)((REG( R_AX ) & 0x8000) ? 0xFFFF : 0);
        break;
    case 0x9A:
        val = fetch16();
        other = fetch16();
        push16( SEG( S_CS ) );
        push16( cpu->ip );
        far_to( val, other );
        break;
    case 0x9B:
        break;                                  /* WAIT: nothing to wait for */
    case 0x9C:
        push16( (unsigned int)(FL & F_KEPT) | F_ONES );
        break;
    case 0x9D:
        FL = (uint16_t)((pop16() & F_KEPT) | F_ONES);
        break;
    case 0x9E:
        FL = (uint16_t)((FL & 0xFF00) | (get_r8( 4 ) & 0xD5) | F_ONES);
        break;
    case 0x9F:
        set_r8( 4, (unsigned int)(FL & 0xD5) | F_ONES );
        break;
    case 0xA0: case 0xA1:
        val = fetch16();
        set_acc( wide, wide ? mem16( data_seg( S_DS ), val ) : mem8( data_seg( S_DS ), val ) );
        break;
    case 0xA2: case 0xA3:
        val = fetch16();
        if ( wide ) {
            put16( data_seg( S_DS ), val, REG( R_AX ) );
        } else {
            put8( data_seg( S_DS ), val, REG( R_AX ) );
        }
        break;
    case 0xA8: case 0xA9:
        alu( ALU_AND, get_acc( wide ), fetch_imm( wide ), wide );
        break;
    case 0xC0: case 0xC1:
        modrm();
        val = get_rm( wide );
        count = fetch8();
        set_rm( wide, shift( op_reg, val, count, wide ) );
        break;
    case 0xC2:
        count = fetch16();
        cpu->ip = (uint16_t)pop16();
        REG( R_SP ) = (uint16_t)(REG( R_SP ) + count);
        break;
    case 0xC3:
        cpu->ip = (uint16_t)pop16();
        break;
    case 0xC4: case 0xC5:
        modrm();
        if ( op_is_reg ) {
            fault = E_ADVANCED;
            break;
        }
        val = mem16( op_seg, op_off );
        SEG( opcode == 0xC4 ? S_ES : S_DS ) = (uint16_t)mem16( op_seg, op_off + 2 );
        REG( op_reg ) = (uint16_t)val;
        break;
    case 0xC6: case 0xC7:
        modrm();
        set_rm( wide, fetch_imm( wide ) );
        break;
    case 0xC8:
        count = fetch16();
        level = fetch8() & 31;
        push16( REG( R_BP ) );
        frame = REG( R_SP );
        if ( level > 0 ) {
            for ( val = 1; val < level; val++ ) {
                REG( R_BP ) = (uint16_t)(REG( R_BP ) - 2);
                push16( mem16( SEG( S_SS ), REG( R_BP ) ) );
            }
            push16( frame );
        }
        REG( R_BP ) = (uint16_t)frame;
        REG( R_SP ) = (uint16_t)(REG( R_SP ) - count);
        break;
    case 0xC9:
        REG( R_SP ) = REG( R_BP );
        REG( R_BP ) = (uint16_t)pop16();
        break;
    case 0xCA: case 0xCB:
        count = opcode == 0xCA ? fetch16() : 0;
        val = pop16();
        other = pop16();
        far_to( val, other );
        REG( R_SP ) = (uint16_t)(REG( R_SP ) + count);
        break;
    case 0xCC:
        software_int( 3 );
        break;
    case 0xCD:
        software_int( fetch8() );
        break;
    case 0xCE:
        if ( FL & F_OF ) {
            software_int( 4 );
        }
        break;
    case 0xCF:
        val = pop16();
        other = pop16();
        far_to( val, other );
        FL = (uint16_t)((pop16() & F_KEPT) | F_ONES);
        break;
    case 0xD0: case 0xD1: case 0xD2: case 0xD3:
        modrm();
        val = get_rm( wide );
        set_rm( wide, shift( op_reg, val, (opcode & 2) ? get_r8( 1 ) : 1, wide ) );
        break;
    case 0xD4:
        other = fetch8();
        if ( other == 0 ) {
            fault = E_DIV_ZERO;
            break;
        }
        val = REG( R_AX ) & 0xFF;
        REG( R_AX ) = (uint16_t)(((val / other) << 8) | (val % other));
        set_szp( REG( R_AX ) & 0xFF, 0 );
        break;
    case 0xD5:
        other = fetch8();
        REG( R_AX ) = (uint16_t)(((REG( R_AX ) & 0xFF) + (REG( R_AX ) >> 8) * other) & 0xFF);
        set_szp( REG( R_AX ), 0 );
        break;
    case 0xD6:
        set_r8( 0, (FL & F_CF) ? 0xFF : 0 );
        break;
    case 0xD7:
        set_r8( 0, mem8( data_seg( S_DS ), REG( R_BX ) + (REG( R_AX ) & 0xFF) ) );
        break;
    case 0xE0: case 0xE1: case 0xE2:
        REG( R_CX )--;
        jump_short( REG( R_CX ) != 0
                    && (opcode == 0xE2 || (opcode == 0xE1) == ((FL & F_ZF) != 0)) );
        break;
    case 0xE3:
        jump_short( REG( R_CX ) == 0 );
        break;
    case 0xE4: case 0xE5:
        set_acc( wide, io_in( fetch8(), wide ) );
        break;
    case 0xE6: case 0xE7:
        val = fetch8();
        io_out( val, REG( R_AX ), wide );
        break;
    case 0xE8:
        val = fetch16();
        push16( cpu->ip );
        cpu->ip = (uint16_t)(cpu->ip + val);
        break;
    case 0xE9:
        val = fetch16();
        cpu->ip = (uint16_t)(cpu->ip + val);
        break;
    case 0xEA:
        val = fetch16();
        other = fetch16();
        far_to( val, other );
        break;
    case 0xEB:
        jump_short( 1 );
        break;
    case 0xEC: case 0xED:
        set_acc( wide, io_in( REG( R_DX ), wide ) );
        break;
    case 0xEE: case 0xEF:
        io_out( REG( R_DX ), REG( R_AX ), wide );
        break;
    case 0xF5: FL ^= F_CF; break;
    case 0xF6: case 0xF7:
        modrm();
        group3( wide );
        break;
    case 0xF8: FL &= (uint16_t)~F_CF; break;
    case 0xF9: FL |= F_CF; break;
    case 0xFA: FL &= (uint16_t)~0x0200; break;
    case 0xFB: FL |= 0x0200; break;
    case 0xFC: FL &= (uint16_t)~F_DF; break;
    case 0xFD: FL |= F_DF; break;
    case 0xFE: case 0xFF:
        group45( wide );
        break;
    default:
        /* HLT, the coprocessor's, and everything the 80286 and later
           added */
        fault = E_ADVANCED;
        break;
    }
}

int cpu86_run( CPU86 *state )
{
    unsigned int opcode, done = 0;
    int rep, prefixes;

    cpu = state;
    fault = 0;
    for ( ;; ) {
        if ( SEG( S_CS ) == CPU_STOP_SEG && cpu->ip == CPU_STOP_OFF ) {
            return 0;
        }
        if ( (++done % BREATHE_EVERY) == 0 ) {
            mach_breathe();                     /* (Ctrl+Break leaves from there) */
        }
        seg_over = -1;
        rep = 0;
        for ( prefixes = 0; ; prefixes++ ) {
            opcode = fetch8();
            if ( opcode == 0x26 || opcode == 0x2E || opcode == 0x36 || opcode == 0x3E ) {
                seg_over = (int)((opcode >> 3) & 3);
            } else if ( opcode == 0xF2 ) {
                rep = 2;
            } else if ( opcode == 0xF3 ) {
                rep = 1;
            } else if ( opcode != 0xF0 ) {
                break;
            }
            if ( prefixes == MAX_PREFIXES ) {
                fault = E_ADVANCED;
                break;
            }
        }
        if ( !fault ) {
            execute( opcode, rep );
        }
        if ( fault ) {
            return fault;
        }
    }
}
