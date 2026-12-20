/*
 * QSTR.C - string values, and the runtime's string routines.
 *
 * A STRING IS COUNTED AND SHARED.  Copying one - into a variable, onto
 * the stack, into an array - takes a reference, not the bytes; a string
 * is only copied when one of its holders changes it in place (MID$ =,
 * LSET, a FIELD), and only if someone else holds it too (mem_own,
 * MACH.C).  NULL is the empty string, so most strings a program makes
 * and drops cost nothing at all.  (A variable whose length was POKEd to
 * 0 keeps its string, to have the text back: what it gives out is NULL,
 * qs_retain.)
 *
 * The routines follow QBasic on the edges: a length below 0 or above
 * 32,767 is "Illegal function call", a string longer than 32,767 bytes
 * is "Out of string space".
 */
#include "qb.h"

static unsigned int live_bytes;  /* the text of the strings a program holds */

/* for FRE: the bytes of text in strings now */
unsigned int qs_bytes( void )
{
    return live_bytes;
}

STR *qs_new( unsigned int len )
{
    STR *s;

    if ( len == 0 ) {
        return NULL;
    }
    if ( len > STR_MAX ) {
        vm_error( E_OUT_OF_STRSPACE );
    }
    s = (STR *)try_alloc( sizeof( STR ) - 4 + len );
    if ( s == NULL ) {
        vm_error( E_OUT_OF_STRSPACE );
    }
    s->ref = 1;
    s->len = len;
    live_bytes += len;
    return s;
}

STR *qs_make( const char *text, unsigned int len )
{
    STR *s = qs_new( len );

    if ( s != NULL ) {
        mem_cpy( s->text, text, len );
    }
    return s;
}

/* a STRING variable given a new string made from "len" bytes of text;
   the old string is let go of only after the new one is made */
void qs_set( STR **slot, const char *text, unsigned int len )
{
    STR *old = *slot;

    *slot = qs_make( text, len );
    qs_release( old );
}

/* "len" bytes of text into a fixed-length field of "width" bytes: cut
   to the width, blanks after */
void qs_pad( char *field, unsigned int width, const char *text, unsigned int len )
{
    if ( len > width ) {
        len = width;
    }
    mem_cpy( field, text, len );
    mem_set( field + len, ' ', width - len );
}

/* text stored in a variable: "width" 0 is a STRING (qs_set), any other
   width a fixed-length field of that many bytes (qs_pad) */
void qs_store( void *var, unsigned int width, const char *text, unsigned int len )
{
    if ( width == 0 ) {
        qs_set( (STR **)var, text, len );
    } else {
        qs_pad( (char *)var, width, text, len );
    }
}

/* for the compiler, which has no run to raise an error in: *ok = 0 when
   there is no memory; "text" NULL leaves the bytes to the caller */
STR *qs_try_make( const char *text, unsigned int len, int *ok )
{
    STR *s;

    *ok = 1;
    if ( len == 0 ) {
        return NULL;
    }
    s = (STR *)try_alloc( sizeof( STR ) - 4 + len );
    if ( s == NULL ) {
        *ok = 0;
        return NULL;
    }
    s->ref = 1;
    s->len = len;
    live_bytes += len;
    if ( text != NULL ) {
        mem_cpy( s->text, text, len );
    }
    return s;
}

STR *qs_cstr( const char *text )
{
    return qs_make( text, str_len( text ) );
}

/* a constant of the program: never freed while the program is */
STR *qs_perm( const char *text, unsigned int len )
{
    STR *s;

    if ( len == 0 ) {
        return NULL;
    }
    s = (STR *)try_alloc( sizeof( STR ) - 4 + len );
    if ( s == NULL ) {
        return NULL;
    }
    s->ref = QS_PERM;
    s->len = len;
    mem_cpy( s->text, text, len );
    return s;
}

void qs_release( STR *s )
{
    if ( s != NULL && --s->ref == 0 ) {
        live_bytes -= s->len;
        xfree( s );
    }
}

STR *qs_retain( STR *s )
{
    if ( s == NULL || s->len == 0 ) {
        return NULL;
    }
    s->ref++;
    return s;
}

/* The string in a variable made the variable's own - the same one if
   nobody else has it - and "len" bytes long (to STR_MAX).  What a
   shorter length cuts off stays behind the text, so the old length
   brings it back; a longer one shows what the block has there, and then
   zeros.  0 = no memory, and nothing changed. */
int qs_set_len( STR **slot, unsigned int len )
{
    STR *old = *slot, *s;
    unsigned int room = old ? mem_size( old ) - (sizeof( STR ) - 4) : 0, size = len > room ? len : room;

    if ( size == 0 ) {
        return 1;                               /* "" that stays "" */
    }
    if ( old != NULL && old->ref == 1 && len <= room ) {
        live_bytes += len - old->len;
        old->len = len;
        return 1;
    }
    s = (STR *)try_alloc( sizeof( STR ) - 4 + size );
    if ( s == NULL ) {
        return 0;
    }
    s->ref = 1;
    s->len = len;
    live_bytes += len;
    if ( room > 0 ) {
        mem_cpy( s->text, old->text, room );
    }
    mem_set( s->text + room, 0, size - room );
    *slot = s;
    qs_release( old );
    return 1;
}

STR *qs_cat( STR *lhs, STR *rhs )
{
    STR *s;
    unsigned int llen = QS_LEN( lhs ), rlen = QS_LEN( rhs );

    if ( rlen == 0 ) {
        return lhs;
    }
    if ( llen == 0 ) {
        return rhs;
    }
    if ( llen + rlen > STR_MAX ) {
        qs_release( lhs );
        qs_release( rhs );
        vm_error( E_OUT_OF_STRSPACE );
    }
    if ( lhs->ref == 1 && mem_size( lhs ) >= sizeof( STR ) - 4 + llen + rlen ) {
        /* a + b where nobody else has a, and there is room behind it */
        mem_cpy( lhs->text + llen, rhs->text, rlen );
        lhs->len += rlen;
        live_bytes += rlen;
        qs_release( rhs );
        return lhs;
    }
    s = (STR *)try_alloc( sizeof( STR ) - 4 + llen + rlen + (llen + rlen) / 2 );
    if ( s == NULL ) {
        s = (STR *)try_alloc( sizeof( STR ) - 4 + llen + rlen );
    }
    if ( s == NULL ) {
        qs_release( lhs );
        qs_release( rhs );
        vm_error( E_OUT_OF_STRSPACE );
    }
    s->ref = 1;
    s->len = llen + rlen;
    live_bytes += llen + rlen;
    mem_cpy( s->text, lhs->text, llen );
    mem_cpy( s->text + llen, rhs->text, rlen );
    qs_release( lhs );
    qs_release( rhs );
    return s;
}

int qs_cmp( STR *lhs, STR *rhs )
{
    unsigned int llen = QS_LEN( lhs ), rlen = QS_LEN( rhs ), i, n = llen < rlen ? llen : rlen;
    const uint8_t *ltext = (const uint8_t *)QS_TEXT( lhs ), *rtext = (const uint8_t *)QS_TEXT( rhs );

    for ( i = 0; i < n; i++ ) {
        if ( ltext[i] != rtext[i] ) {
            return (int)ltext[i] - (int)rtext[i];
        }
    }
    return llen < rlen ? -1 : llen > rlen ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* the routines                                                        */
/* ------------------------------------------------------------------ */

static void bad_call( void )
{
    vm_error( E_ILLEGAL_CALL );
}

/* a count argument: 0 to 32,767 */
static unsigned int count_arg( int32_t val )
{
    if ( val < 0 || val > STR_MAX ) {
        bad_call();
    }
    return (unsigned int)val;
}

void rtf_LEFT( void )
{
    unsigned int n = count_arg( POP_L() );
    STR *s = POP_STR();

    if ( n >= QS_LEN( s ) ) {
        PUSH_STR( s );
        return;
    }
    PUSH_STR( qs_make( QS_TEXT( s ), n ) );
    qs_release( s );
}

void rtf_RIGHT( void )
{
    unsigned int n = count_arg( POP_L() );
    STR *s = POP_STR();
    unsigned int len = QS_LEN( s );

    if ( n >= len ) {
        PUSH_STR( s );
        return;
    }
    PUSH_STR( qs_make( QS_TEXT( s ) + len - n, n ) );
    qs_release( s );
}

static void mid( STR *s, int32_t start, int32_t count )
{
    unsigned int len = QS_LEN( s );

    if ( start < 1 || start > STR_MAX ) {
        qs_release( s );
        bad_call();
    }
    if ( count < 0 || count > STR_MAX ) {
        qs_release( s );
        bad_call();
    }
    if ( (unsigned int)start > len ) {
        PUSH_STR( NULL );
        qs_release( s );
        return;
    }
    if ( (unsigned int)count > len - (unsigned int)start + 1 ) {
        count = (int32_t)(len - (unsigned int)start + 1);
    }
    if ( start == 1 && (unsigned int)count == len ) {
        PUSH_STR( s );
        return;
    }
    PUSH_STR( qs_make( s->text + start - 1, (unsigned int)count ) );
    qs_release( s );
}

void rtf_MID2( void )
{
    int32_t start = POP_L();
    STR *s = POP_STR();

    mid( s, start, STR_MAX );
}

void rtf_MID3( void )
{
    int32_t count = POP_L();
    int32_t start = POP_L();
    STR *s = POP_STR();

    mid( s, start, count );
}

void rtf_LENSTR( void )
{
    STR *s = POP_STR();

    PUSH_L( (int32_t)QS_LEN( s ) );
    qs_release( s );
}

static int32_t instr( int32_t start, STR *hay, STR *needle )
{
    unsigned int hlen = QS_LEN( hay ), nlen = QS_LEN( needle ), pos;

    if ( start < 1 || start > STR_MAX ) {
        qs_release( hay );
        qs_release( needle );
        bad_call();
    }
    if ( (unsigned int)start > hlen ) {
        return 0;
    }
    if ( nlen == 0 ) {
        return start;
    }
    for ( pos = (unsigned int)start - 1; pos + nlen <= hlen; pos++ ) {
        if ( hay->text[pos] == needle->text[0] && mem_cmp( hay->text + pos, needle->text, nlen ) == 0 ) {
            return (int32_t)pos + 1;
        }
    }
    return 0;
}

void rtf_INSTR2( void )
{
    STR *needle = POP_STR();
    STR *hay = POP_STR();
    int32_t at = instr( 1, hay, needle );

    qs_release( hay );
    qs_release( needle );
    PUSH_L( at );
}

void rtf_INSTR3( void )
{
    STR *needle = POP_STR();
    STR *hay = POP_STR();
    int32_t start = POP_L();
    int32_t at = instr( start, hay, needle );

    qs_release( hay );
    qs_release( needle );
    PUSH_L( at );
}

/* each byte through a mapping: upper or lower case */
static void map_case( int upper )
{
    STR *s = POP_STR(), *out;
    unsigned int i, len = QS_LEN( s );
    int changed = 0;

    for ( i = 0; i < len; i++ ) {
        int ch = (uint8_t)s->text[i];
        if ( upper ? (ch >= 'a' && ch <= 'z') : (ch >= 'A' && ch <= 'Z') ) {
            changed = 1;
            break;
        }
    }
    if ( !changed ) {
        PUSH_STR( s );
        return;
    }
    out = qs_make( s->text, len );
    qs_release( s );
    for ( i = 0; i < len; i++ ) {
        out->text[i] = (char)(upper ? ch_upper( out->text[i] ) : ch_lower( out->text[i] ));
    }
    PUSH_STR( out );
}

void rtf_LCASE( void )
{
    map_case( 0 );
}

void rtf_UCASE( void )
{
    map_case( 1 );
}

void rtf_LTRIM( void )
{
    STR *s = POP_STR();
    unsigned int len = QS_LEN( s ), skip = 0;

    while ( skip < len && s->text[skip] == ' ' ) {
        skip++;
    }
    if ( skip == 0 ) {
        PUSH_STR( s );
        return;
    }
    PUSH_STR( qs_make( s->text + skip, len - skip ) );
    qs_release( s );
}

void rtf_RTRIM( void )
{
    STR *s = POP_STR();
    unsigned int len = QS_LEN( s ), keep = len;

    while ( keep > 0 && s->text[keep - 1] == ' ' ) {
        keep--;
    }
    if ( keep == len ) {
        PUSH_STR( s );
        return;
    }
    PUSH_STR( qs_make( s->text, keep ) );
    qs_release( s );
}

static STR *repeat( unsigned int count, int ch )
{
    STR *s = qs_new( count );

    if ( s != NULL ) {
        mem_set( s->text, ch, count );
    }
    return s;
}

void rtf_SPACE( void )
{
    PUSH_STR( repeat( count_arg( POP_L() ), ' ' ) );
}

void rtf_STRINGN( void )
{
    int32_t code = POP_L();
    unsigned int count = count_arg( POP_L() );

    PUSH_STR( repeat( count, (int)(code & 255) ) );   /* 256 is 0, -1 is 255 */
}

void rtf_STRINGS( void )
{
    STR *s = POP_STR();
    int32_t count = POP_L();
    int ch;

    if ( QS_LEN( s ) == 0 ) {
        bad_call();
    }
    ch = (uint8_t)s->text[0];
    qs_release( s );
    PUSH_STR( repeat( count_arg( count ), ch ) );
}

void rtf_CHR( void )
{
    int32_t code = POP_L();
    char ch;

    if ( code < 0 || code > 255 ) {
        bad_call();
    }
    ch = (char)code;
    PUSH_STR( qs_make( &ch, 1 ) );
}

void rtf_ASC( void )
{
    STR *s = POP_STR();
    int ch;

    if ( QS_LEN( s ) == 0 ) {
        bad_call();
    }
    ch = (uint8_t)s->text[0];
    qs_release( s );
    PUSH_L( ch );
}

/* STR$: a number as PRINT writes it, with the blank for its sign but
   not the one PRINT puts after it */
static void push_str_num( const char *digits )
{
    char buf[48];

    if ( digits[0] == '-' ) {
        str_cpy( buf, digits );
    } else {
        buf[0] = ' ';
        str_cpy( buf + 1, digits );
    }
    PUSH_STR( qs_cstr( buf ) );
}

void rtf_STRL( void )
{
    char digits[40];

    num_fmt_l( POP_L(), digits );
    push_str_num( digits );
}

void rtf_STRS( void )
{
    char digits[40];

    num_fmt_s( pop_single(), digits );
    push_str_num( digits );
}

void rtf_STRD( void )
{
    char digits[40];

    num_fmt_d( POP_D(), digits );
    push_str_num( digits );
}

void rtf_VAL( void )
{
    STR *s = POP_STR();
    unsigned int used;
    double v = num_parse( QS_TEXT( s ), QS_LEN( s ), &used );

    qs_release( s );
    if ( DBL_BAD( v ) ) {
        vm_error( E_OVERFLOW );
    }
    PUSH_D( v );
}

/* HEX$ and OCT$: an INTEGER's bits are 16, anything else's 32; the type
   of the argument is pushed after it */
static void radix( int shift )
{
    int kind = (int)POP_L();
    int32_t v = POP_L();
    char buf[16];
    uint32_t bits;
    int count = 0, mask = (1 << shift) - 1;
    char digits[16];

    if ( kind == TY_INT ) {
        bits = (uint32_t)v & 0xFFFFUL;
    } else {
        bits = (uint32_t)v;
    }
    do {
        digits[count++] = "0123456789ABCDEF"[bits & (uint32_t)mask];
        bits >>= shift;
    } while ( bits );
    for ( mask = 0; count; ) {
        buf[mask++] = digits[--count];
    }
    PUSH_STR( qs_make( buf, (unsigned int)mask ) );
}

void rtf_HEX( void )
{
    radix( 4 );
}

void rtf_OCT( void )
{
    radix( 3 );
}

static void push_bytes( const void *bytes, unsigned int len )
{
    PUSH_STR( qs_make( (const char *)bytes, len ) );
}

void rtf_MKI( void )
{
    int16_t v = (int16_t)POP_L();

    push_bytes( &v, 2 );
}

void rtf_MKL( void )
{
    int32_t v = POP_L();

    push_bytes( &v, 4 );
}

void rtf_MKS( void )
{
    float v;

    if ( opt_mbf ) {
        rtf_MKSMBF();                           /* QBASIC /MBF */
        return;
    }
    v = POP_S();
    push_bytes( &v, 4 );
}

void rtf_MKD( void )
{
    double v;

    if ( opt_mbf ) {
        rtf_MKDMBF();
        return;
    }
    v = POP_D();
    push_bytes( &v, 8 );
}

/* MICROSOFT BINARY FORMAT, the floating point of GW-BASIC and QuickBASIC
   before 4.0: an exponent byte biased by 129 at the top (0 = zero), then
   the sign, then the mantissa without its leading 1 - for a single the
   same 23 bits IEEE has, for a double 55 bits. */
void rtf_MKSMBF( void )
{
    float v = POP_S();
    uint32_t ieee = *(uint32_t *)&v, mbf;
    uint32_t exp = (ieee >> 23) & 0xFF;

    if ( exp == 0 ) {
        mbf = 0;                                /* zero, and the denormals with it */
    } else {
        exp += 2;                               /* 127 bias -> 129, one less for the point */
        if ( exp > 255 ) {
            vm_error( E_OVERFLOW );
        }
        mbf = (exp << 24) | ((ieee >> 8) & 0x800000UL) | (ieee & 0x7FFFFFUL);
    }
    push_bytes( &mbf, 4 );
}

void rtf_MKDMBF( void )
{
    double v = POP_D();
    uint32_t lo = ((uint32_t *)&v)[0], hi = ((uint32_t *)&v)[1];
    uint32_t exp = (hi >> 20) & 0x7FF;
    uint32_t out[2];

    if ( exp == 0 ) {
        out[0] = out[1] = 0;
    } else {
        int32_t mexp = (int32_t)exp - 1023 + 129;
        if ( mexp > 255 ) {
            vm_error( E_OVERFLOW );
        }
        if ( mexp <= 0 ) {
            out[0] = out[1] = 0;
        } else {
            /* 52 bits of IEEE mantissa into 55: three zero bits below */
            uint32_t mhi = hi & 0xFFFFFUL;          /* 20 bits */
            out[0] = lo << 3;
            out[1] = ((uint32_t)mexp << 24) | ((hi >> 8) & 0x800000UL) | (mhi << 3) | (lo >> 29);
        }
    }
    push_bytes( out, 8 );
}

/* CVI and the rest: the string must have the bytes */
static const char *bytes_of( STR *s, unsigned int need )
{
    if ( QS_LEN( s ) < need ) {
        qs_release( s );
        bad_call();
    }
    return s->text;
}

void rtf_CVI( void )
{
    STR *s = POP_STR();
    int16_t v = *(const int16_t *)bytes_of( s, 2 );

    qs_release( s );
    PUSH_L( v );
}

void rtf_CVL( void )
{
    STR *s = POP_STR();
    int32_t v = *(const int32_t *)bytes_of( s, 4 );

    qs_release( s );
    PUSH_L( v );
}

void rtf_CVS( void )
{
    STR *s;
    float v;

    if ( opt_mbf ) {
        rtf_CVSMBF();
        return;
    }
    s = POP_STR();
    v = *(const float *)bytes_of( s, 4 );
    qs_release( s );
    if ( (*(uint32_t *)&v & 0x7F800000UL) == 0x7F800000UL ) {
        v = 0;                                  /* not a number: QBasic's has none */
    }
    PUSH_S( v );
}

void rtf_CVD( void )
{
    STR *s;
    double v;

    if ( opt_mbf ) {
        rtf_CVDMBF();
        return;
    }
    s = POP_STR();
    v = *(const double *)bytes_of( s, 8 );
    qs_release( s );
    if ( DBL_BAD( v ) ) {
        v = 0;
    }
    PUSH_D( v );
}

void rtf_CVSMBF( void )
{
    STR *s = POP_STR();
    uint32_t mbf = *(const uint32_t *)bytes_of( s, 4 ), ieee, exp = mbf >> 24;
    float v;

    qs_release( s );
    if ( exp <= 2 ) {
        v = 0;                                  /* zero, or too small for IEEE */
    } else {
        ieee = ((mbf << 8) & 0x80000000UL) | ((exp - 2) << 23) | (mbf & 0x7FFFFFUL);
        v = *(float *)&ieee;
    }
    PUSH_S( v );
}

void rtf_CVDMBF( void )
{
    STR *s = POP_STR();
    const uint32_t *in = (const uint32_t *)bytes_of( s, 8 );
    uint32_t lo = in[0], hi = in[1], exp = hi >> 24;
    uint32_t out[2];

    qs_release( s );
    if ( exp == 0 ) {
        PUSH_D( 0.0 );
        return;
    }
    {
        int32_t iexp = (int32_t)exp - 129 + 1023;
        out[0] = (lo >> 3) | ((hi & 7) << 29);
        out[1] = ((hi << 8) & 0x80000000UL) | ((uint32_t)iexp << 20) | ((hi >> 3) & 0xFFFFFUL);
    }
    PUSH_D( *(double *)out );
}

/* MID$(v$, start [, n]) = x$: bytes of the variable replaced in place;
   its length never changes */
static void mid_into( char *text, unsigned int len, int32_t start, int32_t count, STR *src )
{
    unsigned int n;

    if ( start < 1 || (unsigned int)start > len || count < -1 ) {
        qs_release( src );
        bad_call();
    }
    n = QS_LEN( src );
    if ( count >= 0 && (unsigned int)count < n ) {
        n = (unsigned int)count;
    }
    if ( n > len - (unsigned int)start + 1 ) {
        n = len - (unsigned int)start + 1;
    }
    mem_cpy( text + start - 1, QS_TEXT( src ), n );
    qs_release( src );
}

void rtf_MIDSETV( void )
{
    STR *src = POP_STR();
    int32_t count = POP_L();
    int32_t start = POP_L();
    STR **var = (STR **)POP_A();

    mem_own( var );
    mid_into( *var ? (*var)->text : NULL, QS_LEN( *var ), start, count, src );
    file_field_changed( var );                  /* a FIELD's variable: its buffer too */
}

void rtf_MIDSETF( void )
{
    STR *src = POP_STR();
    int32_t count = POP_L();
    int32_t start = POP_L();
    unsigned int width = (unsigned int)POP_L();
    char *field = (char *)POP_A();

    mid_into( field, width, start, count, src );
}

/* LSET and RSET into a field of "width" bytes */
static void set_justified( char *field, unsigned int width, STR *src, int right )
{
    unsigned int n = QS_LEN( src );

    if ( right && n < width ) {
        mem_set( field, ' ', width - n );
        mem_cpy( field + width - n, QS_TEXT( src ), n );
    } else {
        qs_pad( field, width, QS_TEXT( src ), n );
    }
    qs_release( src );
}

static void set_var( int right )
{
    STR *src = POP_STR();
    STR **var = (STR **)POP_A();

    mem_own( var );
    if ( *var == NULL ) {
        qs_release( src );
        return;
    }
    set_justified( (*var)->text, (*var)->len, src, right );
    file_field_changed( var );
}

void rtf_LSETV( void )
{
    set_var( 0 );
}

void rtf_RSETV( void )
{
    set_var( 1 );
}

void rtf_LSETF( void )
{
    STR *src = POP_STR();
    unsigned int width = (unsigned int)POP_L();
    char *field = (char *)POP_A();

    set_justified( field, width, src, 0 );
}

void rtf_RSETF( void )
{
    STR *src = POP_STR();
    unsigned int width = (unsigned int)POP_L();
    char *field = (char *)POP_A();

    set_justified( field, width, src, 1 );
}

/* LSET rec1 = rec2: the bytes, cut to the shorter, the rest blanks */
void rtf_LSETREC( void )
{
    unsigned int slen = (unsigned int)POP_L();
    uint8_t *src = (uint8_t *)POP_A();
    unsigned int dlen = (unsigned int)POP_L();
    uint8_t *dst = (uint8_t *)POP_A();

    qs_pad( (char *)dst, dlen, (const char *)src, slen );
}
