/*
 * DISX.INC - the x87 and the 0F two-byte decoders, #included into DIS.C
 * so that they share its ModRM machinery and its output buffer.
 *
 * 6.22'S DEBUG KNOWS THE 8087 AND NOTHING LATER: it names the 8087's
 * instructions (and the aliases an 8087 obeys, DD C8+i being FXCH),
 * prints everything else in D8-DF as "ESC nn,operand", and every 0F is
 * "DB 0F".  16-bit code is shown its way (decode_8087).  A native
 * PM-DOS program is 32-bit code full of 387 and 0F instructions, so
 * there DEBUG decodes them by their real names (decode_fpu, decode_0f),
 * the way it shows the 32-bit registers 6.22 had no word for.
 */

static const char *st_i( int i )
{
    static char buf[8];
    buf[0] = 'S'; buf[1] = 'T'; buf[2] = '('; buf[3] = (char)( '0' + i ); buf[4] = ')'; buf[5] = 0;
    return buf;
}

/* the x87's arithmetic by the reg field: D8 and DC (memory, and D8's
   registers), DA and DE (integer memory); DC's register forms swap the
   SUB and DIV pairs, and DE's are the popping forms */
static const char *fpu_arith[]  = { "FADD","FMUL","FCOM","FCOMP","FSUB","FSUBR","FDIV","FDIVR" };
static const char *fpu_iarith[] = { "FIADD","FIMUL","FICOM","FICOMP","FISUB","FISUBR","FIDIV","FIDIVR" };
static const char *fpu_rarith[] = { "FADD","FMUL","FCOM","FCOMP","FSUBR","FSUB","FDIVR","FDIV" };
static const char *fpu_parith[] = { "FADDP","FMULP","FCOMP","FCOMPP","FSUBRP","FSUBP","FDIVRP","FDIVP" };

/* D9 E0 to D9 FF, by the ModRM's low five bits: NULL is none.  FPREM1,
   FSINCOS, FSIN and FCOS are the 387's (D9_387): the 8087's decoder
   leaves them to ESC. */
static const char *d9_names[32] = {
    "FCHS",   "FABS",   NULL,     NULL,     "FTST",   "FXAM",   NULL,     NULL,
    "FLD1",   "FLDL2T", "FLDL2E", "FLDPI",  "FLDLG2", "FLDLN2", "FLDZ",   NULL,
    "F2XM1",  "FYL2X",  "FPTAN",  "FPATAN", "FXTRACT","FPREM1", "FDECSTP","FINCSTP",
    "FPREM",  "FYL2XP1","FSQRT",  "FSINCOS","FRNDINT","FSCALE", "FSIN",   "FCOS"
};
#define D9_387      0xC8200000UL        /* bit n: entry n is not the 8087's */

/* the memory-form mnemonic and operand size for each D8-DF /reg */
static void fpu_mem( DEC *d, uint8_t op, MODRM *m, char *rmbuf )
{
    static const char *d9[] = { "FLD","???","FST","FSTP","FLDENV","FLDCW","FSTENV","FSTCW" };
    static const char *db[] = { "FILD","???","FIST","FISTP","???","FLD","???","FSTP" };
    static const char *dd[] = { "FLD","???","FST","FSTP","FRSTOR","???","FSAVE","FSTSW" };
    static const char *df[] = { "FILD","???","FIST","FISTP","FBLD","FILD","FBSTP","FISTP" };
    int reg = m->reg;
    const char *name = "???";
    const char *size = "";

    switch ( op ) {
    case 0xD8: name = fpu_arith[reg]; size = "DWORD PTR "; break;
    case 0xD9: name = d9[reg]; size = ( reg <= 3 ) ? "DWORD PTR " : ""; break;
    case 0xDA: name = fpu_iarith[reg]; size = "DWORD PTR "; break;
    case 0xDB: name = db[reg]; size = ( reg == 5 || reg == 7 ) ? "TBYTE PTR " : "DWORD PTR "; break;
    case 0xDC: name = fpu_arith[reg]; size = "QWORD PTR "; break;
    case 0xDD: name = dd[reg]; size = ( reg <= 3 ) ? "QWORD PTR " : ""; break;
    case 0xDE: name = fpu_iarith[reg]; size = "WORD PTR "; break;
    case 0xDF: name = df[reg]; size = ( reg == 4 || reg == 6 ) ? "TBYTE PTR " : ( reg >= 5 ) ? "QWORD PTR " : "WORD PTR "; break;
    }
    set_mnem( name );
    op_str( size );
    op_str( rmbuf );
}

/* "ESC nn,operand": nn is the opcode's low three bits and the reg field */
static void esc_form( uint8_t op, int reg, const char *opnd )
{
    set_mnem( "ESC" );
    op_hex( ( ( op & 7 ) << 3 ) | reg, 2 );
    op_str( "," );
    op_str( opnd );
}

/* 16-bit code: the 8087 as 6.22 decoded it.  Its names and operand forms
   (FCOM ST(1), FCOMPP ST(1)), the aliases the 8087 obeys, and ESC with a
   byte register (D8 DA DC DE) or a word one (D9 DB DD DF) for the rest -
   which takes in everything the 287 and 387 added.  A reserved memory
   form is ESC nn,[mem]; 6.22 read two bytes past those, which is not
   copied. */
static void decode_8087( DEC *d, uint8_t op )
{
    static const char *dd[] = { "FFREE","FXCH","FST","FSTP",NULL,NULL,NULL,NULL };
    MODRM   m;
    char    rmbuf[40];
    int     save = oplen;
    uint8_t modrm = d->p[d->pos];
    int     reg = ( modrm >> 3 ) & 7;
    int     rm = modrm & 7;
    const char *name = NULL;
    int     form = 0;               /* 0 none, 1 ST(i), 2 ST,ST(i), 3 ST(i),ST */

    rm_take( d, &m, rmbuf );

    if ( m.is_mem ) {
        fpu_mem( d, op, &m, rmbuf );
        if ( mnem[0] == '?' ) {
            oplen = save;
            ops[oplen] = 0;
            esc_form( op, reg, rmbuf );
            return;
        }
        d->x87 = 1;
        note_mem( d, &m, op == 0xD8 || op == 0xDA ? 32 :
                         op == 0xDE ? 16 : op == 0xDC || ( op == 0xDD && reg <= 3 ) ? 64 : 32 );
        return;
    }

    switch ( op ) {
    case 0xD8:
        name = fpu_arith[reg];
        form = ( reg == 2 || reg == 3 ) ? 1 : 2;
        break;
    case 0xD9:
        if ( reg == 0 ) { name = "FLD"; form = 1; break; }
        if ( reg == 1 ) { name = "FXCH"; form = 1; break; }
        if ( reg == 3 ) { name = "FSTP"; form = 1; break; }
        if ( modrm == 0xD0 ) {
            name = "FNOP";
        } else if ( modrm >= 0xE0 && !( ( D9_387 >> ( modrm - 0xE0 ) ) & 1 ) ) {
            name = d9_names[modrm - 0xE0];
        }
        break;
    case 0xDB:
        switch ( modrm ) {
        case 0xE0: name = "FENI"; break;
        case 0xE1: name = "FDISI"; break;
        case 0xE2: name = "FCLEX"; break;
        case 0xE3: name = "FINIT"; break;
        }
        break;
    case 0xDC:
        name = fpu_rarith[reg];
        form = ( reg == 2 || reg == 3 ) ? 1 : 3;
        break;
    case 0xDD:
    case 0xDF:
        name = dd[reg];
        form = 1;
        break;
    case 0xDE:
        name = fpu_parith[reg];
        form = ( reg == 2 || reg == 3 ) ? 1 : 3;
        break;
    }
    if ( name == NULL ) {
        esc_form( op, reg, reg_name( rm, ( op & 1 ) ? 16 : 8 ) );
        return;
    }
    d->x87 = 1;
    set_mnem( name );
    if ( form == 1 ) {
        op_str( st_i( rm ) );
    } else if ( form == 2 ) {
        op_str( "ST," );
        op_str( st_i( rm ) );
    } else if ( form == 3 ) {
        op_str( st_i( rm ) );
        op_str( ",ST" );
    }
}

static void decode_fpu( DEC *d, uint8_t op )
{
    MODRM   m;
    char    rmbuf[40];
    uint8_t modrm = d->p[d->pos];
    int     reg = ( modrm >> 3 ) & 7;
    int     rm = modrm & 7;

    if ( !d->use32 ) {
        decode_8087( d, op );
        return;
    }
    rm_take( d, &m, rmbuf );

    if ( m.is_mem ) {
        fpu_mem( d, op, &m, rmbuf );
        note_mem( d, &m, op == 0xD8 || op == 0xDA ? 32 :
                         op == 0xDE ? 16 : op == 0xDC || ( op == 0xDD && reg <= 3 ) ? 64 : 32 );
        return;
    }

    /* register forms, by op and the whole modrm */
    switch ( op ) {
    case 0xD8:
        set_mnem( fpu_arith[reg] ); op_str( "ST," ); op_str( st_i( rm ) ); return;
    case 0xD9:
        if ( reg == 0 ) { set_mnem( "FLD" ); op_str( st_i( rm ) ); return; }
        if ( reg == 1 ) { set_mnem( "FXCH" ); op_str( st_i( rm ) ); return; }
        if ( modrm == 0xD0 ) { set_mnem( "FNOP" ); return; }
        if ( modrm >= 0xE0 && d9_names[modrm - 0xE0] != NULL ) { set_mnem( d9_names[modrm - 0xE0] ); return; }
        set_mnem( "???" ); return;
    case 0xDA:
        if ( modrm == 0xE9 ) { set_mnem( "FUCOMPP" ); return; }
        set_mnem( "???" ); return;
    case 0xDB:
        if ( modrm == 0xE2 ) { set_mnem( "FCLEX" ); return; }
        if ( modrm == 0xE3 ) { set_mnem( "FINIT" ); return; }
        set_mnem( "???" ); return;
    case 0xDC:
        set_mnem( fpu_rarith[reg] ); op_str( st_i( rm ) ); op_str( ",ST" ); return;
    case 0xDD:
        if ( reg == 0 ) { set_mnem( "FFREE" ); op_str( st_i( rm ) ); return; }
        if ( reg == 2 ) { set_mnem( "FST" ); op_str( st_i( rm ) ); return; }
        if ( reg == 3 ) { set_mnem( "FSTP" ); op_str( st_i( rm ) ); return; }
        if ( reg == 4 ) { set_mnem( "FUCOM" ); op_str( st_i( rm ) ); return; }
        if ( reg == 5 ) { set_mnem( "FUCOMP" ); op_str( st_i( rm ) ); return; }
        set_mnem( "???" ); return;
    case 0xDE:
        if ( modrm == 0xD9 ) { set_mnem( "FCOMPP" ); return; }
        /* the 8087's FCOMP and FCOMPP aliases are not named here */
        set_mnem( reg == 2 || reg == 3 ? "???" : fpu_parith[reg] );
        op_str( st_i( rm ) ); op_str( ",ST" ); return;
    case 0xDF:
        if ( modrm == 0xE0 ) { set_mnem( "FSTSW" ); op_str( "AX" ); return; }
        set_mnem( "???" ); return;
    }
    set_mnem( "???" );
}

/* the 0F two-byte opcodes a 386 program uses */
static const char *cc_name[] = {
    "O","NO","B","NB","Z","NZ","BE","A","S","NS","PE","PO","L","GE","LE","G"
};

static void decode_0f( DEC *d )
{
    uint8_t op = fetch( d );
    int sz = d->opsize;
    MODRM m;
    char  rmbuf[40];

    if ( op >= 0x80 && op <= 0x8F ) {       /* long conditional jumps */
        int32_t disp = sz == 32 ? (int32_t)fetch32( d ) : (int32_t)(int16_t)fetch16( d );
        char nm[6];
        nm[0] = 'J';
        str_cpy( nm + 1, cc_name[op - 0x80] );
        set_mnem( nm );
        op_target( d, disp );
        d->out->kind = DK_JUMP;
        return;
    }
    if ( op >= 0x90 && op <= 0x9F ) {       /* SETcc r/m8 */
        char nm[8];
        nm[0] = 'S'; nm[1] = 'E'; nm[2] = 'T';
        str_cpy( nm + 3, cc_name[op - 0x90] );
        rm_take( d, &m, rmbuf );
        set_mnem( nm );
        op_rm( &m, rmbuf, 8, 1 );
        note_mem( d, &m, 8 );
        return;
    }
    switch ( op ) {
    case 0xB6: case 0xB7: case 0xBE: case 0xBF: {
        int srcsz = ( op & 1 ) ? 16 : 8;
        set_mnem( op < 0xBE ? "MOVZX" : "MOVSX" );
        rm_take( d, &m, rmbuf );
        op_str( reg_name( m.reg, sz ) );
        op_str( "," );
        op_rm( &m, rmbuf, srcsz, 1 );
        note_mem( d, &m, srcsz );
        return;
    }
    case 0xAF: two_rm( d, "IMUL", 1, sz ); return;
    case 0xA3: two_rm( d, "BT", 0, sz ); return;
    case 0xAB: two_rm( d, "BTS", 0, sz ); return;
    case 0xB3: two_rm( d, "BTR", 0, sz ); return;
    case 0xBB: two_rm( d, "BTC", 0, sz ); return;
    case 0xBC: two_rm( d, "BSF", 1, sz ); return;
    case 0xBD: two_rm( d, "BSR", 1, sz ); return;
    case 0xA0: set_mnem( "PUSH" ); op_str( "FS" ); return;
    case 0xA1: set_mnem( "POP" ); op_str( "FS" ); return;
    case 0xA8: set_mnem( "PUSH" ); op_str( "GS" ); return;
    case 0xA9: set_mnem( "POP" ); op_str( "GS" ); return;
    case 0xA2: set_mnem( "CPUID" ); return;
    case 0x31: set_mnem( "RDTSC" ); return;
    case 0x05: set_mnem( "SYSCALL" ); return;
    case 0x0B: set_mnem( "UD2" ); return;
    case 0x08: set_mnem( "INVD" ); return;
    case 0x09: set_mnem( "WBINVD" ); return;
    case 0x06: set_mnem( "CLTS" ); return;
    case 0xA4: case 0xA5: case 0xAC: case 0xAD:     /* SHLD/SHRD rm,reg,imm8 or CL */
        set_mnem( op < 0xAC ? "SHLD" : "SHRD" );
        rm_take( d, &m, rmbuf );
        op_rm( &m, rmbuf, sz, 0 );
        op_str( "," ); op_str( reg_name( m.reg, sz ) );
        op_str( "," );
        if ( op & 1 ) {
            op_str( "CL" );
        } else {
            op_hex( fetch( d ), 2 );
        }
        note_mem( d, &m, sz );
        return;
    case 0x40: case 0x41: case 0x42: case 0x43:
    case 0x44: case 0x45: case 0x46: case 0x47:
    case 0x48: case 0x49: case 0x4A: case 0x4B:
    case 0x4C: case 0x4D: case 0x4E: case 0x4F: {   /* CMOVcc */
        char nm[8];
        nm[0] = 'C'; nm[1] = 'M'; nm[2] = 'O'; nm[3] = 'V';
        str_cpy( nm + 4, cc_name[op - 0x40] );
        set_mnem( nm );
        rm_take( d, &m, rmbuf );
        op_str( reg_name( m.reg, sz ) ); op_str( "," );
        op_rm( &m, rmbuf, sz, 0 );
        note_mem( d, &m, sz );
        return;
    }
    }
    /* one DEBUG does not name: show the two bytes (only the 0F and this
       byte are taken) */
    set_mnem( "DB" );
    op_hex( 0x0F, 2 );
    op_str( " " );
    op_hex( op, 2 );
}
