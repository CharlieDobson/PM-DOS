/* ==========================================================================
 * ECP.C - NIST P-256 and P-384 (secp384r1): ECDH, ECDSA verify and a key
 * pair (see ECP256.H and ECP384.H).  C89; MSVC 2.2 + OW 1.9 clean.
 * ==========================================================================
 * The two curves are one code: a curve record holds the size and the
 * constants, and every routine takes the record.  A coordinate is NW
 * words (8 for P-256, 12 for P-384) in Montgomery form (x R mod p,
 * R = 2^(32 NW)), so a field multiply is one bn_w_mont: no long division
 * anywhere in a scalar multiply.  Points use Jacobian coordinates, so a
 * scalar multiply needs only ONE field inversion (at the final affine
 * conversion); doubling uses the a = -3 shortcut.  Scalar multiplies go 4
 * bits at a time from a table of 0P..15P.  The scalars (mod the order n)
 * stay bignums: there are few of them.
 * ========================================================================== */
#include "ecp256.h"
#include "ecp384.h"
#include "bignum.h"
#include <string.h>

#define EC_NW 12                            /* words in the larger curve's coordinate */

/* Domain parameters, big-endian: p, b, Gx, Gy, n one after another. */
static const uint8_t P256_BYTES[5 * 32] = {
    /* p */
    0xFF,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
    /* b */
    0x5A,0xC6,0x35,0xD8,0xAA,0x3A,0x93,0xE7,0xB3,0xEB,0xBD,0x55,0x76,0x98,0x86,0xBC,
    0x65,0x1D,0x06,0xB0,0xCC,0x53,0xB0,0xF6,0x3B,0xCE,0x3C,0x3E,0x27,0xD2,0x60,0x4B,
    /* Gx */
    0x6B,0x17,0xD1,0xF2,0xE1,0x2C,0x42,0x47,0xF8,0xBC,0xE6,0xE5,0x63,0xA4,0x40,0xF2,
    0x77,0x03,0x7D,0x81,0x2D,0xEB,0x33,0xA0,0xF4,0xA1,0x39,0x45,0xD8,0x98,0xC2,0x96,
    /* Gy */
    0x4F,0xE3,0x42,0xE2,0xFE,0x1A,0x7F,0x9B,0x8E,0xE7,0xEB,0x4A,0x7C,0x0F,0x9E,0x16,
    0x2B,0xCE,0x33,0x57,0x6B,0x31,0x5E,0xCE,0xCB,0xB6,0x40,0x68,0x37,0xBF,0x51,0xF5,
    /* n */
    0xFF,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
    0xBC,0xE6,0xFA,0xAD,0xA7,0x17,0x9E,0x84,0xF3,0xB9,0xCA,0xC2,0xFC,0x63,0x25,0x51 };
static const uint8_t P384_BYTES[5 * 48] = {
    /* p */
    0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
    0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFE,
    0xFF,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0xFF,0xFF,0xFF,
    /* b */
    0xB3,0x31,0x2F,0xA7,0xE2,0x3E,0xE7,0xE4,0x98,0x8E,0x05,0x6B,0xE3,0xF8,0x2D,0x19,
    0x18,0x1D,0x9C,0x6E,0xFE,0x81,0x41,0x12,0x03,0x14,0x08,0x8F,0x50,0x13,0x87,0x5A,
    0xC6,0x56,0x39,0x8D,0x8A,0x2E,0xD1,0x9D,0x2A,0x85,0xC8,0xED,0xD3,0xEC,0x2A,0xEF,
    /* Gx */
    0xAA,0x87,0xCA,0x22,0xBE,0x8B,0x05,0x37,0x8E,0xB1,0xC7,0x1E,0xF3,0x20,0xAD,0x74,
    0x6E,0x1D,0x3B,0x62,0x8B,0xA7,0x9B,0x98,0x59,0xF7,0x41,0xE0,0x82,0x54,0x2A,0x38,
    0x55,0x02,0xF2,0x5D,0xBF,0x55,0x29,0x6C,0x3A,0x54,0x5E,0x38,0x72,0x76,0x0A,0xB7,
    /* Gy */
    0x36,0x17,0xDE,0x4A,0x96,0x26,0x2C,0x6F,0x5D,0x9E,0x98,0xBF,0x92,0x92,0xDC,0x29,
    0xF8,0xF4,0x1D,0xBD,0x28,0x9A,0x14,0x7C,0xE9,0xDA,0x31,0x13,0xB5,0xF0,0xB8,0xC0,
    0x0A,0x60,0xB1,0xCE,0x1D,0x7E,0x81,0x9D,0x7A,0x43,0x1D,0x7C,0x90,0xEA,0x0E,0x5F,
    /* n */
    0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
    0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xC7,0x63,0x4D,0x81,0xF4,0x37,0x2D,0xDF,
    0x58,0x1A,0x0D,0xB2,0x48,0xB0,0xA7,0x7A,0xEC,0xEC,0x19,0x6A,0xCC,0xC5,0x29,0x73 };

/* A curve: its size and its constants, converted on first use (in BSS,
   so filled in by ec_init).  Only the first nw words of each array are
   used. */
typedef struct {
    int            nw;                      /* words in a coordinate */
    int            bytes;                   /* bytes in a coordinate: 4 nw */
    const uint8_t *consts;                  /* p, b, Gx, Gy, n (above) */
    int            ready;
    uint32_t       p[EC_NW], p2[EC_NW], pinv;   /* p, p-2 (the inverse's exponent), -p^-1 mod 2^32 */
    uint32_t       rr[EC_NW], rone[EC_NW];      /* R^2 and R mod p */
    uint32_t       b[EC_NW], gx[EC_NW], gy[EC_NW];  /* b and G in Montgomery form */
    bignum         n, n2;                   /* the order n, and n-2 (inverse mod n) */
} ec_curve;

static ec_curve P256, P384;

static uint32_t UNIT[EC_NW];                /* plain 1 (ec_init sets the 1) */

/* --- field ops mod p (Montgomery form); CV is the curve ------------------ */
#define fp_mul( r, a, b )   bn_w_mont( (r), (a), (b), cv->p, cv->nw, cv->pinv )
#define fp_add( r, a, b )   bn_w_addmod( (r), (a), (b), cv->p, cv->nw )
#define fp_sub( r, a, b )   bn_w_submod( (r), (a), (b), cv->p, cv->nw )
#define fp_copy( r, a )     memcpy( (r), (a), cv->nw * sizeof( uint32_t ) )
static void fp_sqr( const ec_curve *cv, uint32_t *r, const uint32_t *a ) { fp_mul( r, a, a ); }
static void fp_inv( const ec_curve *cv, uint32_t *r, const uint32_t *a ) { bn_w_mont_pow( r, a, cv->p2, 32 * cv->nw, cv->p, cv->nw, cv->pinv, cv->rone ); }
static void fp_mul2( const ec_curve *cv, uint32_t *r, const uint32_t *a ) { fp_add( r, a, a ); }
static void fp_mul3( const ec_curve *cv, uint32_t *r, const uint32_t *a ) { uint32_t t[EC_NW]; fp_add( t, a, a ); fp_add( r, t, a ); }
static void fp_mul4( const ec_curve *cv, uint32_t *r, const uint32_t *a ) { uint32_t t[EC_NW]; fp_mul2( cv, t, a ); fp_mul2( cv, r, t ); }
static void fp_mul8( const ec_curve *cv, uint32_t *r, const uint32_t *a ) { uint32_t t[EC_NW]; fp_mul4( cv, t, a ); fp_mul2( cv, r, t ); }
static void to_mont( const ec_curve *cv, uint32_t *r, const uint32_t *a ) { fp_mul( r, a, cv->rr ); }
static void from_mont( const ec_curve *cv, uint32_t *r, const uint32_t *a ) { fp_mul( r, a, UNIT ); }

/* The curve of NW words with the constants CONSTS (above), in the forms
   the routines use, once. */
static void ec_init( ec_curve *cv, int nw, const uint8_t *consts )
{
    bignum t, p;
    uint32_t plain[EC_NW];
    int bytes = nw * 4;
    if ( cv->ready ) return;
    cv->nw = nw;
    cv->bytes = bytes;
    cv->consts = consts;
    UNIT[0] = 1;
    bn_w_from_bytes( cv->p, nw, cv->consts, bytes );
    fp_copy( cv->p2, cv->p );
    cv->p2[0] -= 2;                         /* p low word is ...FFFFFFFF, no borrow */
    cv->pinv = bn_w_minv( cv->p[0] );
    bn_from_bytes( &p, cv->consts, bytes );
    bn_zero( &t );
    t.w[2 * nw] = 1;                        /* R^2 = 2^(64 nw) */
    bn_mod( &t, &t, &p );
    memcpy( cv->rr, t.w, nw * sizeof( uint32_t ) );
    from_mont( cv, cv->rone, cv->rr );      /* R^2 / R = R */
    bn_w_from_bytes( plain, nw, cv->consts + bytes, bytes );      to_mont( cv, cv->b, plain );
    bn_w_from_bytes( plain, nw, cv->consts + 2 * bytes, bytes );  to_mont( cv, cv->gx, plain );
    bn_w_from_bytes( plain, nw, cv->consts + 3 * bytes, bytes );  to_mont( cv, cv->gy, plain );
    bn_from_bytes( &cv->n, cv->consts + 4 * bytes, bytes );
    bn_copy( &cv->n2, &cv->n );
    cv->n2.w[0] -= 2;                       /* n's low word is ...FC632551 or ...CCC52973, no borrow */
    cv->ready = 1;
}

/* --- Jacobian point (Z == 0 means point at infinity) --------------------- */
typedef struct { uint32_t X[EC_NW], Y[EC_NW], Z[EC_NW]; } jpoint;

static void jp_infinity( const ec_curve *cv, jpoint *r ) { memset( r->X, 0, sizeof( r->X ) ); fp_copy( r->Y, cv->rone ); memset( r->Z, 0, sizeof( r->Z ) ); }
static int  jp_is_inf( const ec_curve *cv, const jpoint *p ) { return bn_w_is_zero( p->Z, cv->nw ); }

/* R = 2*P  (a = -3 doubling; R may alias P) */
static void jp_double( const ec_curve *cv, jpoint *R, const jpoint *P )
{
    uint32_t delta[EC_NW], gamma[EC_NW], beta[EC_NW], alpha[EC_NW], t[EC_NW], u[EC_NW];
    uint32_t x3[EC_NW], y3[EC_NW], z3[EC_NW];

    if ( jp_is_inf( cv, P ) ) { *R = *P; return; }

    fp_sqr( cv, delta, P->Z );              /* delta = Z^2       */
    fp_sqr( cv, gamma, P->Y );              /* gamma = Y^2       */
    fp_mul( beta, P->X, gamma );            /* beta  = X*gamma   */

    fp_sub( t, P->X, delta );               /* X - delta         */
    fp_add( u, P->X, delta );               /* X + delta         */
    fp_mul( alpha, t, u );                  /* (X-d)(X+d)        */
    fp_mul3( cv, alpha, alpha );            /* alpha = 3*(...)   */

    fp_sqr( cv, x3, alpha );                /* alpha^2           */
    fp_mul8( cv, t, beta );                 /* 8*beta            */
    fp_sub( x3, x3, t );                    /* X3 = alpha^2-8beta*/

    fp_add( z3, P->Y, P->Z );               /* Y+Z               */
    fp_sqr( cv, z3, z3 );                   /* (Y+Z)^2           */
    fp_sub( z3, z3, gamma );
    fp_sub( z3, z3, delta );                /* Z3                */

    fp_mul4( cv, t, beta );                 /* 4*beta            */
    fp_sub( t, t, x3 );                     /* 4beta - X3        */
    fp_mul( y3, alpha, t );                 /* alpha*(4beta-X3)  */
    fp_sqr( cv, t, gamma );                 /* gamma^2           */
    fp_mul8( cv, t, t );                    /* 8*gamma^2         */
    fp_sub( y3, y3, t );                    /* Y3                */

    fp_copy( R->X, x3 ); fp_copy( R->Y, y3 ); fp_copy( R->Z, z3 );
}

/* R = P + Q  (Jacobian; R must not alias P or Q) */
static void jp_add( const ec_curve *cv, jpoint *R, const jpoint *P, const jpoint *Q )
{
    uint32_t z1z1[EC_NW], z2z2[EC_NW], u1[EC_NW], u2[EC_NW], s1[EC_NW], s2[EC_NW];
    uint32_t h[EC_NW], i[EC_NW], j[EC_NW], r[EC_NW], v[EC_NW], t[EC_NW], t2[EC_NW];
    uint32_t x3[EC_NW], y3[EC_NW], z3[EC_NW];

    if ( jp_is_inf( cv, P ) ) { *R = *Q; return; }
    if ( jp_is_inf( cv, Q ) ) { *R = *P; return; }

    fp_sqr( cv, z1z1, P->Z );
    fp_sqr( cv, z2z2, Q->Z );
    fp_mul( u1, P->X, z2z2 );               /* U1 = X1*Z2Z2 */
    fp_mul( u2, Q->X, z1z1 );               /* U2 = X2*Z1Z1 */
    fp_mul( s1, P->Y, Q->Z ); fp_mul( s1, s1, z2z2 );   /* S1=Y1*Z2*Z2Z2 */
    fp_mul( s2, Q->Y, P->Z ); fp_mul( s2, s2, z1z1 );   /* S2=Y2*Z1*Z1Z1 */

    fp_sub( h, u2, u1 );                    /* H = U2-U1 */
    fp_sub( r, s2, s1 );                    /* r0 = S2-S1 (doubled below) */

    if ( bn_w_is_zero( h, cv->nw ) ) {      /* same x */
        if ( bn_w_is_zero( r, cv->nw ) ) { jp_double( cv, R, P ); return; }   /* P == Q */
        jp_infinity( cv, R ); return;                                           /* P == -Q */
    }

    fp_mul2( cv, t, h ); fp_sqr( cv, i, t );    /* I = (2H)^2 */
    fp_mul( j, h, i );                      /* J = H*I    */
    fp_mul2( cv, r, r );                    /* r = 2*(S2-S1) */
    fp_mul( v, u1, i );                     /* V = U1*I   */

    fp_sqr( cv, x3, r );                    /* r^2 */
    fp_sub( x3, x3, j );
    fp_mul2( cv, t, v );
    fp_sub( x3, x3, t );                    /* X3 = r^2 - J - 2V */

    fp_sub( t, v, x3 );
    fp_mul( y3, r, t );                     /* r*(V-X3) */
    fp_mul( t2, s1, j ); fp_mul2( cv, t2, t2 ); /* 2*S1*J */
    fp_sub( y3, y3, t2 );                   /* Y3 */

    fp_add( z3, P->Z, Q->Z );
    fp_sqr( cv, z3, z3 );
    fp_sub( z3, z3, z1z1 );
    fp_sub( z3, z3, z2z2 );
    fp_mul( z3, z3, h );                    /* Z3 = ((Z1+Z2)^2-Z1Z1-Z2Z2)*H */

    fp_copy( R->X, x3 ); fp_copy( R->Y, y3 ); fp_copy( R->Z, z3 );
}

/* tab[d] = d*P for d from 0 to 15 */
static void jp_table( const ec_curve *cv, jpoint tab[16], const jpoint *P )
{
    int i;
    jp_infinity( cv, &tab[0] );
    tab[1] = *P;
    jp_double( cv, &tab[2], P );
    for ( i = 3; i < 16; i++ ) jp_add( cv, &tab[i], &tab[i - 1], P );
}

/* 4-bit digit i of the plain scalar k, digit 0 the lowest */
#define K_DIGIT( k, i )  ( (int)( ( (k)[(i) >> 3] >> ( 4 * ( (i) & 7 ) ) ) & 0xf ) )

/* acc += tab[digit], and the doublings start from here on */
static void jp_add_digit( const ec_curve *cv, jpoint *acc, const jpoint tab[16], int digit, int *started )
{
    jpoint tmp;
    if ( digit ) {
        jp_add( cv, &tmp, acc, &tab[digit] );
        *acc = tmp;
        *started = 1;
    }
}

static void jp_double4( const ec_curve *cv, jpoint *acc )
{
    jp_double( cv, acc, acc ); jp_double( cv, acc, acc );
    jp_double( cv, acc, acc ); jp_double( cv, acc, acc );
}

/* R = k*P, k plain (not Montgomery), nw words: four doublings, then one
   add from the table, per 4 bits of k, most significant first. */
static void jp_mul( const ec_curve *cv, jpoint *R, const uint32_t *k, const jpoint *P )
{
    jpoint tab[16], acc;
    int i, started = 0;

    jp_table( cv, tab, P );
    jp_infinity( cv, &acc );
    for ( i = cv->nw * 8 - 1; i >= 0; i-- ) {
        if ( started ) jp_double4( cv, &acc );
        jp_add_digit( cv, &acc, tab, K_DIGIT( k, i ), &started );
    }
    *R = acc;
}

/* R = k1*P1 + k2*P2 in one pass (Shamir's trick): the two digits of each
   position share the four doublings, which two jp_mul calls ran twice
   (2,016 field multiplies of a P-256 signature check, 3,040 of a P-384
   one).  For checking a signature only, where every input is public. */
static void jp_mul2( const ec_curve *cv, jpoint *R, const uint32_t *k1, const jpoint *P1,
                     const uint32_t *k2, const jpoint *P2 )
{
    jpoint tab1[16], tab2[16], acc;
    int i, started = 0;

    jp_table( cv, tab1, P1 );
    jp_table( cv, tab2, P2 );
    jp_infinity( cv, &acc );
    for ( i = cv->nw * 8 - 1; i >= 0; i-- ) {
        if ( started ) jp_double4( cv, &acc );
        jp_add_digit( cv, &acc, tab1, K_DIGIT( k1, i ), &started );
        jp_add_digit( cv, &acc, tab2, K_DIGIT( k2, i ), &started );
    }
    *R = acc;
}

/* Convert Jacobian R to affine (x,y), plain (out of Montgomery form).
   Returns -1 if R is the infinity. */
static int jp_affine( const ec_curve *cv, const jpoint *R, uint32_t *x, uint32_t *y )
{
    uint32_t zi[EC_NW], zi2[EC_NW], zi3[EC_NW];
    if ( jp_is_inf( cv, R ) ) return -1;
    fp_inv( cv, zi, R->Z );
    fp_sqr( cv, zi2, zi );
    fp_mul( zi3, zi2, zi );
    fp_mul( x, R->X, zi2 );
    fp_mul( y, R->Y, zi3 );
    from_mont( cv, x, x );
    from_mont( cv, y, y );
    return 0;
}

/* Is (x,y), in Montgomery form, on the curve y^2 = x^3 - 3x + b (mod p)? */
static int on_curve( const ec_curve *cv, const uint32_t *x, const uint32_t *y )
{
    uint32_t lhs[EC_NW], rhs[EC_NW], t[EC_NW];
    fp_sqr( cv, lhs, y );                   /* y^2 */
    fp_sqr( cv, t, x );                     /* x^2 */
    fp_mul( rhs, t, x );                    /* x^3 */
    fp_mul3( cv, t, x );                    /* 3x  */
    fp_sub( rhs, rhs, t );                  /* x^3 - 3x */
    fp_add( rhs, rhs, cv->b );              /* + b */
    return bn_w_cmp( lhs, rhs, cv->nw ) == 0;
}

/* A SEC1 uncompressed point (1 + 2 bytes) as a Jacobian point (Z = 1),
   after checking that the coordinates are < p and the point is on the
   curve.  0 / -1. */
static int load_point( const ec_curve *cv, jpoint *Q, const uint8_t *pub )
{
    uint32_t x[EC_NW], y[EC_NW];
    int nw = cv->nw;
    if ( pub[0] != 0x04 ) return -1;
    bn_w_from_bytes( x, nw, pub + 1, cv->bytes );
    bn_w_from_bytes( y, nw, pub + 1 + cv->bytes, cv->bytes );
    if ( bn_w_cmp( x, cv->p, nw ) >= 0 || bn_w_cmp( y, cv->p, nw ) >= 0 ) return -1;
    if ( bn_w_is_zero( x, nw ) && bn_w_is_zero( y, nw ) ) return -1;
    to_mont( cv, Q->X, x );
    to_mont( cv, Q->Y, y );
    fp_copy( Q->Z, cv->rone );
    return on_curve( cv, Q->X, Q->Y ) ? 0 : -1;
}

static void base_point( const ec_curve *cv, jpoint *G )
{
    fp_copy( G->X, cv->gx ); fp_copy( G->Y, cv->gy ); fp_copy( G->Z, cv->rone );
}

/* --- the work behind the public calls; ec_init has run -------------------- */

/* pub <- k*G, written SEC1 uncompressed.  0 / -1. */
static int ec_mul_base( const ec_curve *cv, const uint8_t *k, uint8_t *pub )
{
    jpoint G, R;
    bignum d;
    uint32_t x[EC_NW], y[EC_NW];

    bn_from_bytes( &d, k, cv->bytes );
    bn_mod( &d, &d, &cv->n );               /* d mod n */
    if ( bn_is_zero( &d ) ) return -1;

    base_point( cv, &G );
    jp_mul( cv, &R, d.w, &G );
    if ( jp_affine( cv, &R, x, y ) != 0 ) return -1;

    pub[0] = 0x04;
    bn_w_to_bytes( x, cv->nw, pub + 1, cv->bytes );
    bn_w_to_bytes( y, cv->nw, pub + 1 + cv->bytes, cv->bytes );
    return 0;
}

/* pub <- d*G for the private scalar d (made by rng, reduced mod n, nonzero),
   both written big-endian / SEC1 uncompressed.  0 / -1. */
static int ec_keygen( const ec_curve *cv, nst_rng *rng, uint8_t *priv, uint8_t *pub )
{
    bignum d;
    int tries;

    for ( tries = 0; tries < 16; tries++ ) {
        rng_bytes( rng, priv, cv->bytes );
        bn_from_bytes( &d, priv, cv->bytes );
        bn_mod( &d, &d, &cv->n );           /* d mod n */
        if ( !bn_is_zero( &d ) ) break;
    }
    if ( tries >= 16 ) return -1;
    bn_to_bytes( &d, priv, cv->bytes );     /* canonical, reduced private scalar */
    return ec_mul_base( cv, priv, pub );
}

/* out <- the X coordinate of priv * peer, after checking peer is a point on
   the curve.  0 / -1. */
static int ec_ecdh( const ec_curve *cv, const uint8_t *priv, const uint8_t *peer, uint8_t *out )
{
    jpoint Q, R;
    bignum d;
    uint32_t sx[EC_NW], sy[EC_NW];

    if ( load_point( cv, &Q, peer ) != 0 ) return -1;

    bn_from_bytes( &d, priv, cv->bytes );
    bn_mod( &d, &d, &cv->n );
    if ( bn_is_zero( &d ) ) return -1;

    jp_mul( cv, &R, d.w, &Q );
    if ( jp_affine( cv, &R, sx, sy ) != 0 ) return -1;

    bn_w_to_bytes( sx, cv->nw, out, cv->bytes );
    return 0;
}

/* ECDSA: 0 if (r, s) signs the hash with the key pub, -1 if not.  r and s
   are the INTEGER magnitudes (up to one byte more than a coordinate, a
   leading zero allowed); the leftmost coordinate's worth of the hash is
   used. */
static int ec_verify( const ec_curve *cv, const uint8_t *pub,
                      const uint8_t *hash, int hashlen,
                      const uint8_t *r, int rlen,
                      const uint8_t *s, int slen )
{
    bignum R, S, E, w, u1, u2, rx, v;
    jpoint G, Q, Rp;
    uint32_t x[EC_NW], y[EC_NW];
    int zlen = hashlen;

    if ( rlen <= 0 || rlen > cv->bytes + 1 || slen <= 0 || slen > cv->bytes + 1 ) return -1;
    if ( hashlen <= 0 ) return -1;
    if ( zlen > cv->bytes ) zlen = cv->bytes;   /* leftmost bits of the digest (as long as n) */

    bn_from_bytes( &R, r, rlen );
    bn_from_bytes( &S, s, slen );
    if ( bn_is_zero( &R ) || bn_cmp( &R, &cv->n ) >= 0 ) return -1;   /* 1 <= r < n */
    if ( bn_is_zero( &S ) || bn_cmp( &S, &cv->n ) >= 0 ) return -1;   /* 1 <= s < n */

    bn_from_bytes( &E, hash, zlen );        /* z = leftmost bits of the digest */

    bn_modexp( &w, &S, &cv->n2, &cv->n );   /* w = s^-1 mod n */
    bn_mulmod( &u1, &E, &w, &cv->n );       /* u1 = z*w mod n */
    bn_mulmod( &u2, &R, &w, &cv->n );       /* u2 = r*w mod n */

    if ( load_point( cv, &Q, pub ) != 0 ) return -1;
    base_point( cv, &G );

    jp_mul2( cv, &Rp, u1.w, &G, u2.w, &Q ); /* R = u1*G + u2*Q */
    if ( jp_affine( cv, &Rp, x, y ) != 0 ) return -1;

    bn_zero( &rx );
    memcpy( rx.w, x, cv->nw * sizeof( uint32_t ) );
    bn_mod( &v, &rx, &cv->n );              /* v = R.x mod n */
    return ( bn_cmp( &v, &R ) == 0 ) ? 0 : -1;
}

/* --- public API ---------------------------------------------------------- */

/* the curves, set up */
static ec_curve *p256( void ) { ec_init( &P256, 8, P256_BYTES ); return &P256; }
static ec_curve *p384( void ) { ec_init( &P384, 12, P384_BYTES ); return &P384; }

/* Force the one-off curve-constant setup.  Exposed so a host (e.g. NSTLS32.DLL
   under Win32s, where DLL data is process-shared) can make initialization
   happen deterministically at load time instead of inside the first
   handshake.  Idempotent, and cheap after the first call. */
void ecp256_init( void ) { p256(); }
void ecp384_init( void ) { p384(); }

int ecp256_mul_base( const uint8_t k[ECP256_PRIV_LEN],
                     uint8_t pub[ECP256_PUB_LEN] )
{
    return ec_mul_base( p256(), k, pub );
}

int ecp256_keygen( nst_rng *rng, uint8_t priv[ECP256_PRIV_LEN],
                   uint8_t pub[ECP256_PUB_LEN] )
{
    return ec_keygen( p256(), rng, priv, pub );
}

int ecp384_keygen( nst_rng *rng, uint8_t priv[48], uint8_t pub[97] )
{
    return ec_keygen( p384(), rng, priv, pub );
}

int ecp256_ecdh( const uint8_t priv[ECP256_PRIV_LEN],
                 const uint8_t peer[ECP256_PUB_LEN],
                 uint8_t out[ECP256_COORD_LEN] )
{
    return ec_ecdh( p256(), priv, peer, out );
}

int ecp384_ecdh( const uint8_t priv[48], const uint8_t peer[97],
                 uint8_t out[48] )
{
    return ec_ecdh( p384(), priv, peer, out );
}

int ecdsa_verify_p256( const uint8_t pub[65], const uint8_t hash[32],
                       const uint8_t *r, int rlen,
                       const uint8_t *s, int slen )
{
    return ec_verify( p256(), pub, hash, 32, r, rlen, s, slen );
}

int ecdsa_verify_p384( const uint8_t pub[97],
                       const uint8_t *hash, int hashlen,
                       const uint8_t *r, int rlen,
                       const uint8_t *s, int slen )
{
    return ec_verify( p384(), pub, hash, hashlen, r, rlen, s, slen );
}
