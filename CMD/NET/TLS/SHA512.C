/* ==========================================================================
 * SHA512.C - SHA-384 and SHA-512 (FIPS 180-4), one compression function.
 * 64-bit words are emulated as {hi,lo} 32-bit pairs (no __int64), so this is
 * MSVC 2.2 / Win32s clean.
 * ========================================================================== */
#include "sha512.h"
#include <string.h>

#include <stdint.h>

/* A 64-bit word is two uint32_t, the high half first, and the arithmetic
   is done in place by the macros below.  Until 2026-12-14 each 64-bit
   operation was a function taking and answering a struct: about 143,000
   instructions a block, where SHA-256 takes 9,430 for half the bytes.

   RH and RL are the high and the low half of (hi, lo) rotated right by
   count, 0 < count < 32.  A rotate by 32 + count is the same with the two
   halves swapped; the low half of a shift right by count is RL. */
#define RH( hi, lo, count )  ( ( (hi) >> (count) ) | ( (lo) << ( 32 - (count) ) ) )
#define RL( hi, lo, count )  ( ( (lo) >> (count) ) | ( (hi) << ( 32 - (count) ) ) )

/* (rh, rl) += (ah, al).  al is read twice and must not be rl itself. */
#define ADD64( rh, rl, ah, al )  { uint32_t sum_ = (rl) + (al); \
                                   (rh) += (ah) + ( sum_ < (al) ? 1u : 0u ); \
                                   (rl) = sum_; }

/* FIPS 180-4 4.1.3: rotates by 28, 34, 39; 14, 18, 41; 1, 8 and a shift
   by 7; 19, 61 and a shift by 6.  _H is the high half, _L the low. */
#define BSIG0_H( hi, lo )  ( RH( hi, lo, 28 ) ^ RH( lo, hi, 2 ) ^ RH( lo, hi, 7 ) )
#define BSIG0_L( hi, lo )  ( RL( hi, lo, 28 ) ^ RL( lo, hi, 2 ) ^ RL( lo, hi, 7 ) )
#define BSIG1_H( hi, lo )  ( RH( hi, lo, 14 ) ^ RH( hi, lo, 18 ) ^ RH( lo, hi, 9 ) )
#define BSIG1_L( hi, lo )  ( RL( hi, lo, 14 ) ^ RL( hi, lo, 18 ) ^ RL( lo, hi, 9 ) )
#define SSIG0_H( hi, lo )  ( RH( hi, lo, 1 ) ^ RH( hi, lo, 8 ) ^ ( (hi) >> 7 ) )
#define SSIG0_L( hi, lo )  ( RL( hi, lo, 1 ) ^ RL( hi, lo, 8 ) ^ RL( hi, lo, 7 ) )
#define SSIG1_H( hi, lo )  ( RH( hi, lo, 19 ) ^ RH( lo, hi, 29 ) ^ ( (hi) >> 6 ) )
#define SSIG1_L( hi, lo )  ( RL( hi, lo, 19 ) ^ RL( lo, hi, 29 ) ^ RL( hi, lo, 6 ) )
/* one half at a time: these work bit by bit */
#define CH( x, y, z )      ( ( (x) & (y) ) ^ ( ~(x) & (z) ) )
#define MAJ( x, y, z )     ( ( (x) & (y) ) ^ ( (x) & (z) ) ^ ( (y) & (z) ) )

static const uint32_t K[80][2] = {
 {0x428a2f98,0xd728ae22},{0x71374491,0x23ef65cd},{0xb5c0fbcf,0xec4d3b2f},{0xe9b5dba5,0x8189dbbc},
 {0x3956c25b,0xf348b538},{0x59f111f1,0xb605d019},{0x923f82a4,0xaf194f9b},{0xab1c5ed5,0xda6d8118},
 {0xd807aa98,0xa3030242},{0x12835b01,0x45706fbe},{0x243185be,0x4ee4b28c},{0x550c7dc3,0xd5ffb4e2},
 {0x72be5d74,0xf27b896f},{0x80deb1fe,0x3b1696b1},{0x9bdc06a7,0x25c71235},{0xc19bf174,0xcf692694},
 {0xe49b69c1,0x9ef14ad2},{0xefbe4786,0x384f25e3},{0x0fc19dc6,0x8b8cd5b5},{0x240ca1cc,0x77ac9c65},
 {0x2de92c6f,0x592b0275},{0x4a7484aa,0x6ea6e483},{0x5cb0a9dc,0xbd41fbd4},{0x76f988da,0x831153b5},
 {0x983e5152,0xee66dfab},{0xa831c66d,0x2db43210},{0xb00327c8,0x98fb213f},{0xbf597fc7,0xbeef0ee4},
 {0xc6e00bf3,0x3da88fc2},{0xd5a79147,0x930aa725},{0x06ca6351,0xe003826f},{0x14292967,0x0a0e6e70},
 {0x27b70a85,0x46d22ffc},{0x2e1b2138,0x5c26c926},{0x4d2c6dfc,0x5ac42aed},{0x53380d13,0x9d95b3df},
 {0x650a7354,0x8baf63de},{0x766a0abb,0x3c77b2a8},{0x81c2c92e,0x47edaee6},{0x92722c85,0x1482353b},
 {0xa2bfe8a1,0x4cf10364},{0xa81a664b,0xbc423001},{0xc24b8b70,0xd0f89791},{0xc76c51a3,0x0654be30},
 {0xd192e819,0xd6ef5218},{0xd6990624,0x5565a910},{0xf40e3585,0x5771202a},{0x106aa070,0x32bbd1b8},
 {0x19a4c116,0xb8d2d0c8},{0x1e376c08,0x5141ab53},{0x2748774c,0xdf8eeb99},{0x34b0bcb5,0xe19b48a8},
 {0x391c0cb3,0xc5c95a63},{0x4ed8aa4a,0xe3418acb},{0x5b9cca4f,0x7763e373},{0x682e6ff3,0xd6b2b8a3},
 {0x748f82ee,0x5defb2fc},{0x78a5636f,0x43172f60},{0x84c87814,0xa1f0ab72},{0x8cc70208,0x1a6439ec},
 {0x90befffa,0x23631e28},{0xa4506ceb,0xde82bde9},{0xbef9a3f7,0xb2c67915},{0xc67178f2,0xe372532b},
 {0xca273ece,0xea26619c},{0xd186b8c7,0x21c0c207},{0xeada7dd6,0xcde0eb1e},{0xf57d4f7f,0xee6ed178},
 {0x06f067aa,0x72176fba},{0x0a637dc5,0xa2c898a6},{0x113f9804,0xbef90dae},{0x1b710b35,0x131c471b},
 {0x28db77f5,0x23047d84},{0x32caab7b,0x40c72493},{0x3c9ebe0a,0x15c9bebc},{0x431d67c4,0x9c100d4c},
 {0x4cc5d4be,0xcb3e42b6},{0x597f299c,0xfc657e2a},{0x5fcb6fab,0x3ad6faec},{0x6c44198c,0x4a475817}
};

/* SHA-384 initial hash value. */
static const uint32_t H0[8][2] = {
 {0xcbbb9d5d,0xc1059ed8},{0x629a292a,0x367cd507},{0x9159015a,0x3070dd17},{0x152fecd8,0xf70e5939},
 {0x67332667,0xffc00b31},{0x8eb44a87,0x68581511},{0xdb0c2e0d,0x64f98fa7},{0x47b5481d,0xbefa4fa4}
};

static uint32_t get_be32( const uint8_t *p )
{
    return ( (uint32_t)p[0] << 24 ) | ( (uint32_t)p[1] << 16 ) | ( (uint32_t)p[2] << 8 ) | (uint32_t)p[3];
}

static void put_be32( uint8_t *p, uint32_t value )
{
    p[0] = (uint8_t)( value >> 24 );
    p[1] = (uint8_t)( value >> 16 );
    p[2] = (uint8_t)( value >> 8 );
    p[3] = (uint8_t)value;
}

/* One 128-byte block into the state: state[2 * i] is word i's high half,
   state[2 * i + 1] its low half (the context's h[16] as it is). */
static void compress( uint32_t state[16], const uint8_t *p )
{
    uint32_t w[160];                    /* 80 words, high half first */
    uint32_t ah, al, bh, bl, ch, cl, dh, dl, eh, el, fh, fl, gh, gl, hh, hl;
    uint32_t t1h, t1l, t2h, t2l, xh, xl;
    uint32_t *wp;
    int i;

    for ( i = 0; i < 32; i++, p += 4 ) w[i] = get_be32( p );
    /* w[i] = SSIG1( w[i-2] ) + w[i-7] + SSIG0( w[i-15] ) + w[i-16] */
    for ( wp = w + 32; wp < w + 160; wp += 2 ) {
        t1h = SSIG1_H( wp[-4], wp[-3] );
        t1l = SSIG1_L( wp[-4], wp[-3] );
        ADD64( t1h, t1l, wp[-14], wp[-13] );
        xh = SSIG0_H( wp[-30], wp[-29] );
        xl = SSIG0_L( wp[-30], wp[-29] );
        ADD64( t1h, t1l, xh, xl );
        ADD64( t1h, t1l, wp[-32], wp[-31] );
        wp[0] = t1h; wp[1] = t1l;
    }

    ah = state[0];  al = state[1];  bh = state[2];  bl = state[3];
    ch = state[4];  cl = state[5];  dh = state[6];  dl = state[7];
    eh = state[8];  el = state[9];  fh = state[10]; fl = state[11];
    gh = state[12]; gl = state[13]; hh = state[14]; hl = state[15];

    for ( i = 0; i < 80; i++ ) {
        /* t1 = h + BSIG1( e ) + CH( e, f, g ) + K[i] + w[i] */
        t1h = hh; t1l = hl;
        xh = BSIG1_H( eh, el ); xl = BSIG1_L( eh, el );
        ADD64( t1h, t1l, xh, xl );
        xh = CH( eh, fh, gh ); xl = CH( el, fl, gl );
        ADD64( t1h, t1l, xh, xl );
        ADD64( t1h, t1l, K[i][0], K[i][1] );
        ADD64( t1h, t1l, w[2 * i], w[2 * i + 1] );
        /* t2 = BSIG0( a ) + MAJ( a, b, c ) */
        t2h = BSIG0_H( ah, al ); t2l = BSIG0_L( ah, al );
        xh = MAJ( ah, bh, ch ); xl = MAJ( al, bl, cl );
        ADD64( t2h, t2l, xh, xl );

        hh = gh; hl = gl; gh = fh; gl = fl; fh = eh; fl = el;
        eh = dh; el = dl;
        ADD64( eh, el, t1h, t1l );
        dh = ch; dl = cl; ch = bh; cl = bl; bh = ah; bl = al;
        ah = t1h; al = t1l;
        ADD64( ah, al, t2h, t2l );
    }

    ADD64( state[0], state[1], ah, al );    ADD64( state[2], state[3], bh, bl );
    ADD64( state[4], state[5], ch, cl );    ADD64( state[6], state[7], dh, dl );
    ADD64( state[8], state[9], eh, el );    ADD64( state[10], state[11], fh, fl );
    ADD64( state[12], state[13], gh, gl );  ADD64( state[14], state[15], hh, hl );
}

/* the padding and the length, then the first 'words' 64-bit words of the
   state, big-endian: 6 for SHA-384, 8 for SHA-512 */
static void final_words( SHA384_CTX *c, uint8_t *out, int words )
{
    unsigned int rem = c->nbuf;
    int i;

    c->buf[rem++] = 0x80;
    if ( rem > 112 ) {              /* the 16 bytes of length won't fit: one block more */
        memset( c->buf + rem, 0, 128 - rem );
        compress( c->h, c->buf );
        rem = 0;
    }
    memset( c->buf + rem, 0, 120 - rem );
    /* the bit length is 128 bits; bytes 112-119, the top half, stay 0 */
    put_be32( c->buf + 120, ( c->lenhi << 3 ) | ( c->lenlo >> 29 ) );
    put_be32( c->buf + 124, c->lenlo << 3 );
    compress( c->h, c->buf );
    c->nbuf = 0;

    for ( i = 0; i < 2 * words; i++ ) put_be32( out + 4 * i, c->h[i] );
}

void sha384(const void *data, unsigned int len, uint8_t out[48])
{
    SHA384_CTX c;
    sha384_init(&c);
    sha384_update(&c, data, len);
    sha384_final(&c, out);
}

/* ==========================================================================
 * Streaming SHA-384 and SHA-512 (the state is the context's h[16]).
 * ========================================================================== */
void sha384_init(SHA384_CTX *c)
{
    int i;
    for (i = 0; i < 8; i++) { c->h[2*i] = H0[i][0]; c->h[2*i+1] = H0[i][1]; }
    c->nbuf = 0; c->lenlo = 0; c->lenhi = 0;
}

void sha384_update(SHA384_CTX *c, const void *data, unsigned int len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t old = c->lenlo;
    c->lenlo += len;
    if (c->lenlo < old) c->lenhi++;             /* 64-bit byte counter */
    while (len > 0) {
        if (c->nbuf == 0 && len >= 128) {
            compress(c->h, p); p += 128; len -= 128;
        } else {
            unsigned int take = 128 - c->nbuf;
            if (take > len) take = len;
            memcpy(c->buf + c->nbuf, p, take);
            c->nbuf += take; p += take; len -= take;
            if (c->nbuf == 128) { compress(c->h, c->buf); c->nbuf = 0; }
        }
    }
}

void sha384_final(SHA384_CTX *c, uint8_t out[48])
{
    final_words( c, out, 6 );
}

void hmac_sha384(const uint8_t *key, int keylen,
                 const uint8_t *msg, int msglen, uint8_t out[48])
{
    uint8_t k0[128], pad[128], inner[48], kh[48];
    SHA384_CTX c;
    int i;

    if (keylen > 128) { sha384(key, keylen, kh); key = kh; keylen = 48; }
    memset(k0, 0, 128);
    memcpy(k0, key, keylen);

    for (i = 0; i < 128; i++) pad[i] = (uint8_t)(k0[i] ^ 0x36);
    sha384_init(&c);
    sha384_update(&c, pad, 128);
    sha384_update(&c, msg, msglen);
    sha384_final(&c, inner);

    for (i = 0; i < 128; i++) pad[i] = (uint8_t)(k0[i] ^ 0x5c);
    sha384_init(&c);
    sha384_update(&c, pad, 128);
    sha384_update(&c, inner, 48);
    sha384_final(&c, out);
}

/* --------------------------------------------------------------------------
 * SHA-512: the same core as SHA-384 (same context, same compression and the
 * same streaming sha384_update), differing only in the initial hash value
 * and the full 8-word (64-byte) output.  SMB 3.1.1's pre-auth integrity hash
 * is SHA-512.
 * ------------------------------------------------------------------------ */
static const uint32_t H0_512[8][2] = {
 {0x6a09e667,0xf3bcc908},{0xbb67ae85,0x84caa73b},{0x3c6ef372,0xfe94f82b},{0xa54ff53a,0x5f1d36f1},
 {0x510e527f,0xade682d1},{0x9b05688c,0x2b3e6c1f},{0x1f83d9ab,0xfb41bd6b},{0x5be0cd19,0x137e2179}
};

void sha512_init(SHA384_CTX *c)
{
    int i;
    for (i = 0; i < 8; i++) { c->h[2*i] = H0_512[i][0]; c->h[2*i+1] = H0_512[i][1]; }
    c->nbuf = 0; c->lenlo = 0; c->lenhi = 0;
}

void sha512_final(SHA384_CTX *c, uint8_t out[64])
{
    final_words( c, out, 8 );
}

void sha512(const void *data, unsigned int len, uint8_t out[64])
{
    SHA384_CTX c;
    sha512_init(&c);
    sha384_update(&c, data, len);
    sha512_final(&c, out);
}
