/*
 * LIST.C - a line as QBasic shows it once the cursor has left it.
 *
 * Reserved words in capitals, every name in the case it was last typed
 * in (one spelling for the whole program), numbers in their shortest
 * form with the suffix their type needs (1.0 -> 1!, 1E3 -> 1000!,
 * &h1f -> &H1F), one blank round an operator and after a comma, a
 * semicolon or a colon.  A remark, DATA and a string stay exactly as
 * typed, and so does the indentation (tabs in it become QBasic's tabs).
 *
 * QBASIC KEEPS SOME OF THE TYPED SPACING, by screen column, and this
 * file keeps the same (each rule checked against QBasic 1.1):
 *   - a ' remark starts in the column it was typed in, or straight after
 *     the code if the code now reaches past that column ("x = 1'c");
 *   - the statement after a colon, a label or a line number keeps its
 *     column when two or more blanks were typed before it;
 *   - the AS of DIM, REDIM, COMMON, SHARED, STATIC and of a TYPE's
 *     element keeps its column (not the AS of a parameter).
 * And QBasic's other habits: PRINT, LPRINT, WRITE, CLOSE, CLEAR,
 * LOCATE, COLOR, CLS, ELSE and DEF SEG have a blank after them even
 * before a colon ("PRINT : PRINT"); a comma or semicolon after a
 * statement's word or after another one has a blank before it
 * ("LOCATE , , 1"); TAB( and SPC( in a PRINT list take a semicolon after
 * them ("PRINT TAB(5);"); DEF FN, a SUB called without CALL, FOR's STEP,
 * the SCREEN and PLAY statements and VIEW/WINDOW SCREEN put a blank
 * before their "("; DEFtype's letters and LINE's B and BF are capitals;
 * commas that end a LINE or CIRCLE statement are left out.
 *
 * What the lexer cannot tell - a minus that is a sign, LINE's "-(",
 * DEFINT's "A-Z" - the compiler has marked on the tokens while it read
 * the line (TF_UNARY, TF_TIGHT); this file goes by the marks.  A line
 * no compiler has read (one loaded from a file) gets the same marks
 * from list_mark, by the compiler's rules.
 */
#include "qb.h"

/* ------------------------------------------------------------------ */
/* the spellings                                                       */
/*                                                                     */
/* ONE TABLE FOR EVERY NAME of the program - variables, procedures,    */
/* labels, DEF FN functions, types and the elements of types alike -   */
/* and a name is shown everywhere in the case it was last typed in.    */
/* Each rule here was measured on QBasic 1.1:                          */
/*   - an element shares its spelling with a variable, a label, a type */
/*     or a procedure of the same name (typing one.g respells G = 3);  */
/*   - "a.b" is ONE name, dots and all (my.var and MY.other and VAR    */
/*     have nothing in common), unless a has been declared "a AS type" */
/*     with one of the program's own types - DIM, REDIM, COMMON,       */
/*     SHARED, STATIC, a parameter, an array, a TYPE's element.  Then  */
/*     a is the name and .b an element, a name of its own (and so on   */
/*     down a.b.c).  The declaration counts from where it stands: a    */
/*     file's a.b above its DIM a AS type is still one name;           */
/*   - a FUNCTION's name keeps the spelling of its FUNCTION line or of */
/*     a DECLARE FUNCTION line: the name typed anywhere else in another*/
/*     case - a call, the assignment inside the FUNCTION, a variable,  */
/*     an element - changes nothing, and that line takes the           */
/*     FUNCTION's spelling.  (A SUB's name and a DEF FN's are respelled*/
/*     by a call, like any other name.)                                */
/* ------------------------------------------------------------------ */

typedef struct NAME {
    struct NAME *next;
    uint8_t  len;
    uint8_t  record;            /* declared "name AS type", a type of the program's */
    uint8_t  function;          /* a FUNCTION's name */
    uint32_t record_at;         /* "record": load_at when it was declared */
    char     text[NAME_MAX + 1];    /* as last typed */
} NAME;

#define NBUCKETS    256

static NAME *names[NBUCKETS];
static uint32_t load_at;        /* while a program loads: its lines counted in the
                                   order they are read, from 1; otherwise 0 */

static unsigned int hash_name( const char *name, unsigned int len )
{
    uint32_t hash = 0;
    unsigned int i;

    for ( i = 0; i < len; i++ ) {
        hash = hash * 31 + (uint32_t)ch_upper( name[i] );
    }
    return hash % NBUCKETS;
}

void names_reset( void )
{
    NAME *cur, *next;
    int i;

    for ( i = 0; i < NBUCKETS; i++ ) {
        for ( cur = names[i]; cur != NULL; cur = next ) {
            next = cur->next;
            xfree( cur );
        }
        names[i] = NULL;
    }
    load_at = 0;
}

static NAME *find_name( const char *name, unsigned int len )
{
    NAME *cur;

    for ( cur = names[hash_name( name, len )]; cur != NULL; cur = cur->next ) {
        if ( cur->len == len && str_nicmp( cur->text, name, len ) == 0 ) {
            return cur;
        }
    }
    return NULL;
}

/* the name's entry, made if it is new (spelled as here) -> NULL: no
   memory, or no name; *made says which */
static NAME *enter_name( const char *name, unsigned int len, int *made )
{
    NAME *cur;
    unsigned int hash;

    *made = 0;
    if ( len == 0 || len > NAME_MAX ) {
        return NULL;
    }
    cur = find_name( name, len );
    if ( cur != NULL ) {
        return cur;
    }
    cur = (NAME *)try_alloc( sizeof( NAME ) );
    if ( cur == NULL ) {
        return NULL;
    }
    hash = hash_name( name, len );
    cur->len = (uint8_t)len;
    cur->record = 0;
    cur->function = 0;
    cur->record_at = 0;
    mem_cpy( cur->text, name, len );
    cur->text[len] = 0;
    cur->next = names[hash];
    names[hash] = cur;
    *made = 1;
    return cur;
}

/* A name as it stands on a line.  "function": the line is the name's
   FUNCTION or DECLARE FUNCTION line, which alone respells a FUNCTION's
   name.  -> 1 if the spelling changed (not for a new name) */
static int learn_name( const char *name, unsigned int len, int function )
{
    int made;
    NAME *cur = enter_name( name, len, &made );

    if ( cur == NULL ) {
        return 0;
    }
    if ( function ) {
        cur->function = 1;
    } else if ( cur->function ) {
        return 0;                               /* the FUNCTION's spelling stays */
    }
    if ( made || mem_cmp( cur->text, name, len ) == 0 ) {
        return 0;
    }
    mem_cpy( cur->text, name, len );
    return 1;
}

const char *names_spelling( const char *name, unsigned int len )
{
    NAME *cur = find_name( name, len );

    return cur ? cur->text : NULL;
}

/* The first name in a name token: all of text[0..len), dots and all,
   unless the part before its first dot has been declared "AS type" with
   a type of the program's - then that part, and what follows the dot is
   an element, looked at the same way.  -> the name's length */
unsigned int names_part( const char *text, unsigned int len )
{
    unsigned int dot;
    NAME *cur;

    for ( dot = 0; dot < len && text[dot] != '.'; dot++ ) {
    }
    if ( dot < len ) {
        cur = find_name( text, dot );
        if ( cur != NULL && cur->record && (load_at == 0 || cur->record_at <= load_at) ) {
            return dot;
        }
    }
    return len;
}

/* ------------------------------------------------------------------ */
/* the line                                                            */
/* ------------------------------------------------------------------ */

#define TAB_COLS    8           /* a tab in a loaded line: to the next multiple of 8 */

typedef struct {
    char        *out;
    unsigned int len, max;
    unsigned int col;           /* the screen column the next byte goes to */
    int          cut;           /* something did not fit */
} OUTBUF;

static unsigned int next_col( unsigned int col, int ch )
{
    return ch == '\t' ? (col / TAB_COLS + 1) * TAB_COLS : col + 1;
}

static void put( OUTBUF *buf, const char *text, unsigned int len )
{
    while ( len > 0 && buf->len + 1 < buf->max ) {
        buf->col = next_col( buf->col, *text );
        buf->out[buf->len++] = *text++;
        len--;
    }
    if ( len > 0 ) {
        buf->cut = 1;
    }
    buf->out[buf->len] = 0;
}

static void put_ch( OUTBUF *buf, int ch )
{
    char one = (char)ch;

    put( buf, &one, 1 );
}

static void put_blanks( OUTBUF *buf, unsigned int count )
{
    while ( count-- > 0 ) {
        put_ch( buf, ' ' );
    }
}

/* the screen column of a byte of the typed line, tabs counted as QBasic
   counts them; "at" and "col" remember the last answer, so a line read
   from left to right is read once */
typedef struct {
    const char  *src;
    unsigned int at, col;
} SRCCOL;

static unsigned int src_col( SRCCOL *sc, unsigned int pos )
{
    if ( pos < sc->at ) {
        sc->at = 0;
        sc->col = 0;
    }
    while ( sc->at < pos ) {
        sc->col = next_col( sc->col, sc->src[sc->at] );
        sc->at++;
    }
    return sc->col;
}

static void put_cstr( OUTBUF *buf, const char *text )
{
    put( buf, text, str_len( text ) );
}

/* a name token: each name in it (names_part) in its own spelling */
static void put_name( OUTBUF *buf, const char *text, unsigned int len )
{
    unsigned int start, part;
    const char *spell;

    for ( start = 0; start < len; start += part + 1 ) {
        part = names_part( text + start, len - start );
        spell = names_spelling( text + start, part );
        put( buf, spell ? spell : text + start, part );
        if ( start + part < len ) {
            put_ch( buf, '.' );
        }
    }
}

static const char hexdig[] = "0123456789ABCDEF";

static void put_radix( OUTBUF *buf, TOKEN *tok )
{
    char digits[16];
    uint32_t val, mask;
    int count = 0, hex = (tok->flags & TF_HEX) != 0;

    if ( tok->ntype == TY_LONG ) {
        val = (uint32_t)(int32_t)tok->num;
        mask = 0xFFFFFFFFUL;
    } else {
        val = (uint32_t)(uint16_t)(int16_t)(int32_t)tok->num;
        mask = 0xFFFFUL;
    }
    val &= mask;
    do {
        if ( hex ) {
            digits[count++] = hexdig[val & 15];
            val >>= 4;
        } else {
            digits[count++] = hexdig[val & 7];
            val >>= 3;
        }
    } while ( val );
    put_cstr( buf, hex ? "&H" : "&O" );
    while ( count ) {
        put_ch( buf, digits[--count] );
    }
    if ( tok->ntype == TY_LONG && (uint32_t)(int32_t)tok->num <= 0xFFFFUL ) {
        put_ch( buf, '&' );
    }
}

/* the keywords that take ( straight after them: functions, and the
   statements whose number goes in parentheses (KEY(n) ON) */
static int tight_paren( int kw )
{
    switch ( kw ) {
    case KW_ABS: case KW_ASC: case KW_ATN: case KW_CDBL: case KW_CHR_S:
    case KW_CINT: case KW_CLNG: case KW_COS: case KW_CSNG: case KW_CVD:
    case KW_CVDMBF: case KW_CVI: case KW_CVL: case KW_CVS: case KW_CVSMBF:
    case KW_ENVIRON_S: case KW_EOF: case KW_EXP: case KW_FILEATTR:
    case KW_FIX: case KW_FRE: case KW_HEX_S: case KW_INP: case KW_INPUT_S:
    case KW_INSTR: case KW_INT: case KW_IOCTL_S: case KW_LBOUND:
    case KW_LCASE_S: case KW_LEFT_S: case KW_LEN: case KW_LOC: case KW_LOF:
    case KW_LOG: case KW_LPOS: case KW_LTRIM_S: case KW_MID_S: case KW_MKD_S:
    case KW_MKDMBF_S: case KW_MKI_S: case KW_MKL_S: case KW_MKS_S:
    case KW_MKSMBF_S: case KW_OCT_S: case KW_PEEK: case KW_PEN: case KW_PLAY:
    case KW_PMAP: case KW_POINT: case KW_POS: case KW_RIGHT_S: case KW_RND:
    case KW_RTRIM_S: case KW_SADD: case KW_SCREEN: case KW_SEEK: case KW_SGN:
    case KW_SIN: case KW_SPACE_S: case KW_SPC: case KW_SQR: case KW_STICK:
    case KW_STR_S: case KW_STRIG: case KW_STRING_S: case KW_TAB: case KW_TAN:
    case KW_TIMER: case KW_UBOUND: case KW_UCASE_S: case KW_VAL: case KW_VARPTR:
    case KW_VARPTR_S: case KW_VARSEG: case KW_KEY: case KW_COM: case KW_STEP:
    case KW_ERDEV:
        return 1;
    }
    return 0;
}

static int is_kw( const TOKEN *tok, int kw )
{
    return tok != NULL && tok->kind == TK_KW && tok->kw == kw;
}

static int deftype_word( int kw )
{
    return kw == KW_DEFINT || kw == KW_DEFLNG || kw == KW_DEFSNG || kw == KW_DEFDBL || kw == KW_DEFSTR;
}

/* a statement starts after these */
static int ends_statement( const TOKEN *tok )
{
    return tok->kind == TK_COLON || is_kw( tok, KW_THEN ) || is_kw( tok, KW_ELSE );
}

/* Is toks[at], a name token, one of the program's names?  Not a DEFtype
   statement's letters, nor LINE's B or BF: those QBasic shows as capitals
   and they take no part in the spellings. */
int list_is_name( const char *src, const TOKEN *toks, int at )
{
    int i, start = 1, first = -1, depth = 0, commas = 0;
    const TOKEN *tok = &toks[at];

    for ( i = 0; i < at; i++ ) {
        if ( start && toks[i].kind != TK_LINENUM && toks[i].kind != TK_LABEL ) {
            first = i;
            start = 0;
            depth = commas = 0;
        }
        if ( toks[i].kind == TK_LPAREN ) {
            depth++;
        } else if ( toks[i].kind == TK_RPAREN && depth > 0 ) {
            depth--;
        } else if ( toks[i].kind == TK_COMMA && depth == 0 ) {
            commas++;
        }
        if ( ends_statement( &toks[i] ) ) {
            start = 1;
        }
    }
    if ( first < 0 || toks[first].kind != TK_KW || tok->kind != TK_ID ) {
        return 1;
    }
    if ( deftype_word( toks[first].kw ) ) {
        return 0;
    }
    /* LINE (x1, y1)-(x2, y2), color, B: the box is the third argument */
    if ( toks[first].kw == KW_LINE && !is_kw( &toks[first + 1], KW_INPUT ) && depth == 0 && commas == 2
         && toks[at - 1].kind == TK_COMMA && tok->kw == 0
         && ((tok->len == 1 && ch_upper( src[tok->col] ) == 'B')
             || (tok->len == 2 && ch_upper( src[tok->col] ) == 'B' && ch_upper( src[tok->col + 1] ) == 'F')) ) {
        return 0;
    }
    return 1;
}

/* what list_line knows of the line so far */
typedef struct {
    OUTBUF       buf;
    SRCCOL       sc;
    const TOKEN *first;         /* the statement's first token */
    const TOKEN *before;        /* the token before the one just listed */
    int          stmt_kw;       /* the statement's reserved word, or -1 */
    int          in_print;      /* the statement is PRINT or LPRINT */
    int          depth;         /* parentheses open in the statement */
    int          call_paren;    /* the next ( is a SUB call's, made without CALL */
    int          tabspc;        /* TAB( or SPC( of the PRINT list is open */
    unsigned int sep_end;       /* after a colon, label or line number: where its blanks start */
} LISTER;

/* QBasic lists these with a blank after them even when nothing follows:
   "PRINT : PRINT", "CLS  ELSE", "PRINT , , : x" */
static int blank_after( const LISTER *ls, const TOKEN *tok )
{
    if ( tok->kind == TK_KW ) {
        switch ( tok->kw ) {
        case KW_PRINT: case KW_LPRINT: case KW_WRITE: case KW_CLOSE: case KW_CLEAR:
        case KW_LOCATE: case KW_COLOR: case KW_CLS:
            return tok == ls->first;            /* the statements, not VIEW PRINT */
        case KW_ELSE:
            return !is_kw( ls->before, KW_CASE );
        case KW_SEG:
            return is_kw( ls->before, KW_DEF );
        }
        return 0;
    }
    /* a PRINT list's commas and semicolons */
    return ls->in_print && ls->depth == 0 && (tok->kind == TK_COMMA || tok->kind == TK_SEMI);
}

/* QBasic keeps the column of these AS words: DIM's, REDIM's, COMMON's,
   SHARED's, STATIC's, and a TYPE element's ("Title    AS STRING * 20") */
static int keeps_as( const LISTER *ls, const TOKEN *prev )
{
    if ( ls->depth != 0 ) {
        return 0;                               /* a parameter's */
    }
    switch ( ls->stmt_kw ) {
    case KW_DIM: case KW_REDIM: case KW_COMMON: case KW_SHARED: case KW_STATIC:
        return 1;
    }
    return ls->first != NULL && ls->first->kind == TK_ID && prev == ls->first;
}

/* the blanks between the token listed last and the next */
static unsigned int blanks_before( LISTER *ls, const TOKEN *prev, const TOKEN *cur )
{
    int pk = prev->kind, ck = cur->kind;
    unsigned int after = (unsigned int)blank_after( ls, prev ), from, target;

    if ( ck == TK_EOL ) {
        return 0;
    }
    if ( pk == TK_COLON || pk == TK_LABEL || pk == TK_LINENUM ) {
        /* the next statement: in its typed column if two blanks or more
           went before it, else one blank */
        from = src_col( &ls->sc, ls->sep_end );
        target = src_col( &ls->sc, cur->col );
        if ( target >= from + 2 && target > ls->buf.col + 1 ) {
            return target - ls->buf.col;
        }
        return 1;
    }
    if ( ck == TK_REM && (cur->flags & TF_APOS) ) {
        /* a remark: in the column it was typed in, or straight after */
        target = src_col( &ls->sc, cur->col );
        return target > ls->buf.col + after ? target - ls->buf.col : after;
    }
    if ( ck == TK_COLON ) {
        return after;
    }
    if ( ck == TK_COMMA || ck == TK_SEMI ) {
        /* an argument left out shows as a blank: "LOCATE , , 1" */
        if ( pk == TK_COMMA || pk == TK_SEMI || (pk == TK_KW && (prev == ls->first || prev->kw == KW_INPUT)) ) {
            return 1;
        }
        return after;
    }
    if ( ck == TK_RPAREN || ck == TK_DOT ) {
        return 0;
    }
    if ( pk == TK_LPAREN || pk == TK_DOT || pk == TK_HASH ) {
        return 0;
    }
    if ( (pk == TK_MINUS || pk == TK_PLUS) && (prev->flags & TF_UNARY) ) {
        return 0;
    }
    if ( pk == TK_MINUS && (prev->flags & TF_TIGHT) ) {
        return 0;
    }
    if ( ck == TK_MINUS && (cur->flags & TF_TIGHT) ) {
        return pk == TK_KW;                     /* LINE -(x, y), but A-Z and )-( */
    }
    if ( is_kw( cur, KW_ELSE ) ) {
        return 1 + after;                       /* "PRINT  ELSE" */
    }
    if ( is_kw( cur, KW_AS ) && keeps_as( ls, prev ) ) {
        target = src_col( &ls->sc, cur->col );
        return target > ls->buf.col + 1 ? target - ls->buf.col : 1;
    }
    if ( ck == TK_LPAREN ) {
        if ( pk == TK_ID ) {
            /* SUB, FUNCTION and DEF FN name (params), and a SUB called
               without CALL: a blank; an array or a function: none */
            if ( is_kw( ls->before, KW_SUB ) || is_kw( ls->before, KW_FUNCTION ) || is_kw( ls->before, KW_DEF ) ) {
                return 1;
            }
            return (unsigned int)ls->call_paren;
        }
        if ( pk == TK_KW ) {
            switch ( prev->kw ) {
            case KW_STEP:
                return ls->stmt_kw == KW_FOR;   /* FOR's STEP (x); the graphics STEP(x, y) */
            case KW_SCREEN:
                return prev == ls->first || is_kw( ls->before, KW_VIEW ) || is_kw( ls->before, KW_WINDOW );
            case KW_PLAY:
                return prev == ls->first;       /* the statement; PLAY(n) the function */
            }
            return !tight_paren( prev->kw );
        }
        return 1;
    }
    return 1;
}

/* a statement that begins with a name and "(": a SUB called without
   CALL, unless "=" or "." follows the ")" (an array given a value) */
static int sub_call_paren( const TOKEN *tok )
{
    int depth = 0;

    if ( tok->kind != TK_ID || tok[1].kind != TK_LPAREN ) {
        return 0;
    }
    for ( tok++; tok->kind != TK_EOL; tok++ ) {
        if ( tok->kind == TK_LPAREN ) {
            depth++;
        } else if ( tok->kind == TK_RPAREN && --depth == 0 ) {
            tok++;
            break;
        }
    }
    return tok->kind != TK_EQ && tok->kind != TK_DOT;
}

/* ------------------------------------------------------------------ */
/* the marks, for a line the compiler has not read                     */
/* ------------------------------------------------------------------ */

/* the reserved words that are a whole value with nothing after them: a
   + or - straight after one is an operator */
static int value_word( int kw )
{
    switch ( kw ) {
    case KW_CSRLIN: case KW_DATE_S: case KW_ERDEV: case KW_ERDEV_S: case KW_ERL:
    case KW_ERR: case KW_FREEFILE: case KW_INKEY_S: case KW_RND: case KW_TIME_S:
    case KW_TIMER:
        return 1;
    }
    return 0;
}

/* can a value start with this reserved word?  (a function, NOT, or a
   word that is a value by itself) */
int list_starts_value( int kw )
{
    if ( kw == KW_KEY || kw == KW_COM || kw == KW_STEP ) {
        return 0;                               /* in tight_paren as statements only */
    }
    return kw == KW_NOT || tight_paren( kw ) || value_word( kw );
}

static int corner_word( int kw )
{
    return kw == KW_LINE || kw == KW_VIEW || kw == KW_WINDOW || kw == KW_GET;
}

/* The compiler's rules (CEXPR.C's parse_unary and parse_pow, COMP.C's
   DEFtype, GET, VIEW, WINDOW and LINE): a + or - where a value has to
   start is a sign - after an operator, "(", ",", ";", "=", a reserved
   word that is not a value by itself, or a SUB's name that begins a
   statement (its first argument); the - between the two corners of
   LINE, VIEW, WINDOW and GET, and between DEFINT's letters, takes no
   blanks. */
void list_mark( TOKEN *toks )
{
    TOKEN *tok, *prev = NULL;
    int start = 1, stmt = -1, depth = 0, comma = 0, corner = 0, value = 0;
    uint32_t tabspc = 0;        /* bit n: the ( at depth n is TAB's or SPC's */

    for ( tok = toks; tok->kind != TK_EOL; prev = tok, tok++ ) {
        if ( start && tok->kind != TK_LINENUM && tok->kind != TK_LABEL ) {
            /* a statement's first word: a keyword, or the name of a SUB
               called without CALL (or of a variable given a value) */
            start = tok->kind == TK_KW && tok->kw == KW_ELSE;  /* ELSE x = -1: one follows */
            stmt = tok->kind == TK_KW ? tok->kw : -1;
            depth = comma = corner = 0;
            tabspc = 0;
            if ( tok->kind == TK_KW || tok->kind == TK_ID ) {
                value = 0;
                continue;
            }
        }
        switch ( tok->kind ) {
        case TK_MINUS:
        case TK_PLUS:
            if ( tok->kind == TK_MINUS && depth == 0 && !comma && !corner && corner_word( stmt )
                 && prev != NULL && (prev->kind == TK_RPAREN || (prev->kind == TK_KW && prev->kw == KW_LINE)) ) {
                tok->flags |= TF_TIGHT;         /* LINE (x1, y1)-(x2, y2), LINE -(x, y) */
                corner = 1;
            } else if ( tok->kind == TK_MINUS && depth == 0 && deftype_word( stmt )
                        && prev != NULL && prev->kind == TK_ID && prev->len == 1 ) {
                tok->flags |= TF_TIGHT;         /* DEFINT A-Z */
            } else if ( !value ) {
                tok->flags |= TF_UNARY;
            }
            value = 0;
            break;
        case TK_COLON:
            start = 1;
            value = 0;
            break;
        case TK_KW:
            if ( tok->kw == KW_THEN || tok->kw == KW_ELSE ) {
                start = 1;                      /* a statement follows */
            }
            value = value_word( tok->kw );
            break;
        case TK_LPAREN:
            if ( depth < 32 && prev != NULL && prev->kind == TK_KW && (prev->kw == KW_TAB || prev->kw == KW_SPC) ) {
                tabspc |= 1UL << depth;
            }
            depth++;
            value = 0;
            break;
        case TK_RPAREN:
            if ( depth > 0 ) {
                depth--;
            }
            /* PRINT TAB(n) -1: the ) of TAB( or SPC( ends no value */
            value = !(depth < 32 && (tabspc & (1UL << depth)));
            if ( depth < 32 ) {
                tabspc &= ~(1UL << depth);
            }
            break;
        case TK_COMMA:
            if ( depth == 0 ) {
                comma = 1;
            }
            value = 0;
            break;
        case TK_NUM:
        case TK_STR:
        case TK_ID:
            value = 1;
            break;
        default:
            value = 0;
            break;
        }
    }
}

/* the indentation: as typed, but when a tab is in it QBasic writes it
   back as tabs for each eight columns and blanks for the rest */
static unsigned int put_indent( OUTBUF *buf, const char *src, unsigned int len )
{
    unsigned int lead = 0, width = 0;
    int tabbed = 0;

    while ( lead < len && (src[lead] == ' ' || src[lead] == '\t') ) {
        tabbed |= src[lead] == '\t';
        width = next_col( width, src[lead] );
        lead++;
    }
    if ( !tabbed ) {
        put( buf, src, lead );
        return lead;
    }
    while ( width >= TAB_COLS ) {
        put_ch( buf, '\t' );
        width -= TAB_COLS;
    }
    put_blanks( buf, width );
    return buf->len;
}

/* QBasic leaves out the commas that end a LINE or CIRCLE statement
   ("LINE (1, 1)-(2, 2),," lists as "LINE (1, 1)-(2, 2)") */
static int dropped_comma( const LISTER *ls, const TOKEN *tok )
{
    if ( tok->kind != TK_COMMA || ls->depth != 0 || ls->first == NULL
         || !(ls->stmt_kw == KW_CIRCLE || (ls->stmt_kw == KW_LINE && !is_kw( ls->first + 1, KW_INPUT ))) ) {
        return 0;
    }
    while ( tok->kind == TK_COMMA ) {
        tok++;
    }
    return tok->kind == TK_EOL || tok->kind == TK_COLON || tok->kind == TK_REM || is_kw( tok, KW_ELSE );
}

static void put_upper( OUTBUF *buf, const char *text, unsigned int len )
{
    while ( len-- > 0 ) {
        put_ch( buf, ch_upper( *text++ ) );
    }
}

/* Places in the line that the next list_line follows (list_follow):
   each source column given becomes the column of the same place in the
   listed line - in a token, as far into it as before (no further than
   the token reaches once listed); in the blanks before a token, as many
   blanks before it as there were (no more than the listing put there);
   after the last token, the end.  A line kept as it was (too long once
   listed) keeps its columns. */
#define FOLLOW_MAX  2

enum { FOLLOW_DONE, FOLLOW_LOOKING, FOLLOW_IN_TOKEN };

static unsigned int *follow_cols;
static int follow_count;

void list_follow( unsigned int *cols, int count )
{
    follow_cols = count > 0 ? cols : NULL;
    follow_count = count < 0 ? 0 : count > FOLLOW_MAX ? FOLLOW_MAX : count;
}

/* the places followed, as "tok" is about to be listed at "start_out",
   the blanks before it from "before_out" */
static void follow_token( unsigned int *cols, int *state, int count, const TOKEN *tok,
                          unsigned int before_out, unsigned int start_out )
{
    unsigned int blanks, room = start_out - before_out;
    int i;

    for ( i = 0; i < count; i++ ) {
        if ( state[i] == FOLLOW_IN_TOKEN ) {
            /* in the token before this one: no further than it reached */
            if ( cols[i] > before_out ) {
                cols[i] = before_out;
            }
            state[i] = FOLLOW_DONE;
        }
        if ( state[i] == FOLLOW_LOOKING && cols[i] < (unsigned int)tok->col + tok->len ) {
            if ( cols[i] <= tok->col ) {
                blanks = tok->col - cols[i];
                cols[i] = start_out - (blanks < room ? blanks : room);
                state[i] = FOLLOW_DONE;
            } else {
                cols[i] = start_out + (cols[i] - tok->col);
                state[i] = FOLLOW_IN_TOKEN;
            }
        }
    }
}

int list_line( const char *src, unsigned int len, TOKEN *toks, char *out, unsigned int max )
{
    static const TOKEN semi = { TK_SEMI, 0, 0, 0, 1, 0, 0.0 };  /* the ; QBasic puts after TAB( ) */
    LISTER ls;
    TOKEN *tok;
    const TOKEN *prev = NULL;
    char num[40];
    unsigned int lead, gap, before_out;
    unsigned int *cols = follow_cols, kept[FOLLOW_MAX];
    int stmt_start = 1, at, nfollow = follow_count, state[FOLLOW_MAX], i;

    follow_cols = NULL;                         /* (for this line alone) */
    follow_count = 0;
    for ( i = 0; i < nfollow; i++ ) {
        kept[i] = cols[i];
        state[i] = FOLLOW_LOOKING;
    }
    mem_set( &ls, 0, sizeof( ls ) );
    ls.buf.out = out;
    ls.buf.max = max;
    ls.sc.src = src;
    ls.stmt_kw = -1;
    out[0] = 0;
    lead = put_indent( &ls.buf, src, len );
    for ( tok = toks; tok->kind != TK_EOL; tok++ ) {
        if ( dropped_comma( &ls, tok ) ) {
            continue;
        }
        before_out = prev != NULL ? ls.buf.len : 0;     /* (the first token's blanks: the indent) */
        if ( prev != NULL ) {
            gap = blanks_before( &ls, prev, tok );
            put_blanks( &ls.buf, gap );
        }
        follow_token( cols, state, nfollow, tok, before_out, ls.buf.len );
        if ( stmt_start && tok->kind != TK_LINENUM && tok->kind != TK_LABEL ) {
            /* a statement begins: what it is decides some of the spacing */
            stmt_start = 0;
            ls.first = tok;
            ls.stmt_kw = tok->kind == TK_KW ? tok->kw : -1;
            ls.in_print = ls.stmt_kw == KW_PRINT || ls.stmt_kw == KW_LPRINT;
            ls.depth = 0;
            ls.tabspc = 0;
            ls.call_paren = sub_call_paren( tok );
        }
        switch ( tok->kind ) {
        case TK_KW:
            put_cstr( &ls.buf, kw_name( tok->kw ) );
            break;
        case TK_ID: {
            unsigned int nlen = tok->len - (tok->kw ? 1 : 0);
            if ( !list_is_name( src, toks, (int)(tok - toks) ) ) {
                put_upper( &ls.buf, src + tok->col, nlen );     /* DEFINT A-Z, LINE's B */
            } else {
                put_name( &ls.buf, src + tok->col, nlen );
            }
            if ( tok->kw ) {
                put_ch( &ls.buf, tok->kw );
            }
            break;
        }
        case TK_LABEL:
            put_name( &ls.buf, src + tok->col, tok->len );
            put_ch( &ls.buf, ':' );
            /* the statement's blanks start after the colon */
            for ( at = tok->col + tok->len; at < (int)len && src[at] != ':'; at++ ) {
            }
            ls.sep_end = (unsigned int)at + 1;
            break;
        case TK_LINENUM:
            num_fmt_l( (int32_t)tok->num, num );
            put_cstr( &ls.buf, num );
            ls.sep_end = (unsigned int)tok->col + tok->len;
            break;
        case TK_NUM:
            if ( tok->flags & (TF_HEX | TF_OCT) ) {
                put_radix( &ls.buf, tok );
            } else {
                num_fmt_lit( tok->num, tok->ntype, num );
                put_cstr( &ls.buf, num );
            }
            break;
        case TK_REM:
            if ( tok->flags & TF_APOS ) {
                put( &ls.buf, src + tok->col, tok->len );
            } else {
                put_cstr( &ls.buf, "REM" );
                put( &ls.buf, src + tok->col + 3, tok->len - 3 );
            }
            break;
        case TK_STR:
        case TK_DATA:
        case TK_BAD:
            put( &ls.buf, src + tok->col, tok->len );
            break;
        case TK_PLUS:   put_ch( &ls.buf, '+' ); break;
        case TK_MINUS:  put_ch( &ls.buf, '-' ); break;
        case TK_STAR:   put_ch( &ls.buf, '*' ); break;
        case TK_SLASH:  put_ch( &ls.buf, '/' ); break;
        case TK_BSLASH: put_ch( &ls.buf, '\\' ); break;
        case TK_CARET:  put_ch( &ls.buf, '^' ); break;
        case TK_EQ:     put_ch( &ls.buf, '=' ); break;
        case TK_LT:     put_ch( &ls.buf, '<' ); break;
        case TK_GT:     put_ch( &ls.buf, '>' ); break;
        case TK_LE:     put_cstr( &ls.buf, "<=" ); break;
        case TK_GE:     put_cstr( &ls.buf, ">=" ); break;
        case TK_NE:     put_cstr( &ls.buf, "<>" ); break;
        case TK_LPAREN:
            put_ch( &ls.buf, '(' );
            if ( ls.in_print && ls.depth == 0 && prev != NULL && (is_kw( prev, KW_TAB ) || is_kw( prev, KW_SPC )) ) {
                ls.tabspc = 1;
            }
            ls.call_paren = 0;
            ls.depth++;
            break;
        case TK_RPAREN:
            put_ch( &ls.buf, ')' );
            if ( ls.depth > 0 ) {
                ls.depth--;
            }
            if ( ls.tabspc && ls.depth == 0 ) {
                /* PRINT TAB(n) and SPC(n) take a semicolon after them */
                ls.tabspc = 0;
                if ( tok[1].kind != TK_SEMI ) {
                    put_ch( &ls.buf, ';' );
                    ls.before = tok;
                    prev = &semi;
                    continue;
                }
            }
            break;
        case TK_COMMA:  put_ch( &ls.buf, ',' ); break;
        case TK_SEMI:   put_ch( &ls.buf, ';' ); break;
        case TK_COLON:
            put_ch( &ls.buf, ':' );
            ls.sep_end = (unsigned int)tok->col + 1;
            break;
        case TK_HASH:   put_ch( &ls.buf, '#' ); break;
        case TK_DOT:    put_ch( &ls.buf, '.' ); break;
        }
        if ( ends_statement( tok ) && !(is_kw( tok, KW_ELSE ) && is_kw( prev, KW_CASE )) ) {
            stmt_start = 1;                     /* (CASE ELSE is not IF's ELSE) */
        }
        ls.before = prev;
        prev = tok;
    }
    /* no blanks at the end */
    while ( ls.buf.len > lead && out[ls.buf.len - 1] == ' ' ) {
        out[--ls.buf.len] = 0;
    }
    if ( ls.buf.cut || ls.buf.len > MAX_LINE ) {
        for ( i = 0; i < nfollow; i++ ) {
            cols[i] = kept[i];
        }
        return -1;                              /* too long once listed: the caller keeps the line */
    }
    for ( i = 0; i < nfollow; i++ ) {
        /* past the last token, or in it: the end at most */
        if ( state[i] == FOLLOW_LOOKING || cols[i] > ls.buf.len ) {
            cols[i] = ls.buf.len;
        }
    }
    return (int)ls.buf.len;
}

/* ------------------------------------------------------------------ */
/* a loaded program                                                    */
/* ------------------------------------------------------------------ */

TOKEN list_toks[LIST_TOKS];     /* for a line no compiler reads; IDE_VIEW.C's too */

/* Is toks[at], a name with no suffix, declared here "name AS type" (or
   "name(...) AS type") with a type that is no reserved word - one of the
   program's own?  "first" is its statement's first token: NAME a AS b,
   OPEN f AS n and FIELD's widths declare nothing. */
static int declares_record( const TOKEN *toks, int at, int first )
{
    const TOKEN *tok = &toks[at + 1];
    int depth;

    if ( toks[at].kind != TK_ID || toks[at].kw || (toks[at].flags & TF_FN) ) {
        return 0;
    }
    if ( is_kw( &toks[first], KW_NAME ) || is_kw( &toks[first], KW_OPEN ) || is_kw( &toks[first], KW_FIELD ) ) {
        return 0;
    }
    if ( tok->kind == TK_LPAREN ) {
        for ( depth = 0; tok->kind != TK_EOL; tok++ ) {
            if ( tok->kind == TK_LPAREN ) {
                depth++;
            } else if ( tok->kind == TK_RPAREN && --depth == 0 ) {
                tok++;
                break;
            }
        }
    }
    return is_kw( tok, KW_AS ) && tok[1].kind == TK_ID && tok[1].kw == 0;
}

/* the names on a line, learnt as spelt there: -> 1 if one changed */
int names_learn_line( const char *text, unsigned int len )
{
    int count, i, changed_any = 0, col, start = 1, first = 0, function, made;
    const char *msg, *name;
    unsigned int nlen, at, part;
    const TOKEN *tok;
    NAME *cur;

    count = lex_line( text, len, list_toks, LIST_TOKS, &col, &msg );
    for ( i = 0; i < count; i++ ) {
        tok = &list_toks[i];
        if ( start && tok->kind != TK_LINENUM && tok->kind != TK_LABEL ) {
            first = i;
            start = 0;
        }
        if ( (tok->kind == TK_ID || tok->kind == TK_LABEL) && list_is_name( text, list_toks, i ) ) {
            name = text + tok->col;
            nlen = tok->len;
            if ( tok->kind == TK_ID && tok->kw ) {
                nlen--;                         /* the suffix */
            }
            /* FUNCTION name, DECLARE FUNCTION name: the lines that spell it */
            function = (i == first + 1 && is_kw( &list_toks[first], KW_FUNCTION ))
                       || (i == first + 2 && is_kw( &list_toks[first], KW_DECLARE )
                           && is_kw( &list_toks[first + 1], KW_FUNCTION ));
            for ( at = 0; at < nlen; at += part + 1 ) {
                part = names_part( name + at, nlen - at );
                changed_any |= learn_name( name + at, part, function );
            }
            if ( declares_record( list_toks, i, first ) ) {
                cur = enter_name( name, nlen, &made );
                if ( cur != NULL && !cur->record ) {
                    cur->record = 1;
                    cur->record_at = load_at;
                }
            }
        }
        if ( ends_statement( tok ) ) {
            start = 1;
        }
    }
    return changed_any;
}

/* a line no compiler has read, in QBasic's form -> its length, or -1 if
   it is to stay as it is (it does not lex, or grows too long) */
int list_loaded_line( const char *text, unsigned int len, char *out, unsigned int max )
{
    int col;
    const char *msg;

    if ( len == 0 || lex_line( text, len, list_toks, LIST_TOKS, &col, &msg ) < 0 ) {
        return -1;
    }
    list_mark( list_toks );
    return list_line( text, len, list_toks, out, max );
}

/* A program loaded: its names learnt in the order they come (the last
   spelling of each is the one), then every line in QBasic's form - but a
   line the line check refuses with a syntax error ("Expected: ..." or
   "Syntax error") stays exactly as it was typed, as QBasic keeps it and
   says so at Run.  Only a line the form would change is checked (a
   program QBasic saved costs no checking), and a text's lines are
   checked in one pass (COMP.C's comp_lines_*). */
/* the load indicator's second half: a line of the two passes done */
static void form_progress( uint32_t *done, uint32_t total, int *shown )
{
    int percent;

    (*done)++;
    if ( load_percent != NULL ) {
        percent = 50 + load_share( *done, total, 50 );
        if ( percent != *shown ) {
            *shown = percent;
            load_percent( percent );
        }
    }
}

/* the line in QBasic's form, if that changes it: -> its length, or -1 */
static int form_of( LINE *ln, char *out, unsigned int max )
{
    int len = list_loaded_line( ln->text ? ln->text : "", ln->len, out, max );

    if ( len < 0 || ((unsigned int)len == ln->len && mem_cmp( out, ln->text, ln->len ) == 0) ) {
        return -1;
    }
    return len;
}

void list_loaded_program( void )
{
    static char out[MAX_LINE + 64];
    int t, len, shown = -1;
    unsigned int line, changes;
    uint32_t done = 0, total = 0, before, lines_read = 0;
    DOC *doc;
    LINE *ln;
    uint8_t *change;
    void *chk;

    for ( t = 0; t < ptext.ntexts; t++ ) {
        total += ptext.texts[t]->count * 3;     /* learnt, looked at, put in form */
    }
    names_reset();
    for ( t = 0; t < ptext.ntexts; t++ ) {
        doc = ptext.texts[t];
        for ( line = 0; line < doc->count; line++ ) {
            ln = doc_line( doc, line );
            load_at++;                          /* this line's place in the load */
            names_learn_line( ln->text ? ln->text : "", ln->len );
            form_progress( &done, total, &shown );
        }
    }
    for ( t = 0; t < ptext.ntexts; t++ ) {
        doc = ptext.texts[t];
        before = lines_read;                    /* the lines of the texts before this one */
        lines_read += doc->count;
        /* which lines the form changes: those are checked */
        change = (uint8_t *)try_alloc( doc->count + 1 );
        changes = 0;
        for ( line = 0; line < doc->count; line++ ) {
            form_progress( &done, total, &shown );
            if ( change != NULL ) {
                load_at = before + line + 1;    /* a.b: by the declarations down to here */
                change[line] = form_of( doc_line( doc, line ), out, sizeof( out ) ) >= 0;
                changes += change[line];
            }
        }
        if ( change != NULL && changes == 0 ) {
            /* in QBasic's form already (a program QBasic saved): nothing
               to check, nothing to change */
            for ( line = 0; line < doc->count; line++ ) {
                form_progress( &done, total, &shown );
            }
            xfree( change );
            continue;
        }
        chk = change != NULL ? comp_lines_begin( &ptext, t ) : NULL;
        for ( line = 0; line < doc->count; line++ ) {
            form_progress( &done, total, &shown );
            load_at = before + line + 1;
            if ( change != NULL && !change[line] ) {
                if ( chk != NULL ) {
                    comp_lines_next( chk, line, 0 );    /* (its part in the lines below) */
                }
                continue;
            }
            if ( chk != NULL && comp_lines_next( chk, line, 1 ) ) {
                continue;                       /* refused: kept as typed */
            }
            ln = doc_line( doc, line );
            len = form_of( ln, out, sizeof( out ) );
            if ( len >= 0 ) {
                doc_set_line( doc, line, out, (unsigned int)len );
            }
        }
        comp_lines_end( chk );
        xfree( change );
    }
    load_at = 0;                                /* loaded: every declaration counts */
}
