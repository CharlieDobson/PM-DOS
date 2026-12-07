/* ==========================================================================
 * PRF.C - TLS 1.2 PRF = P_SHA256 (RFC 5246).  Portable C89.
 * ========================================================================== */
#include "prf.h"
#include "sha.h"
#include "sha512.h"
#include <string.h>

/* HMAC (RFC 2104) over the message one || two || three, hashed a piece
   at a time, so nothing is put together in a buffer and nothing can
   fail.  hlen 48 is HMAC-SHA384, anything else HMAC-SHA256; a piece may
   be empty.  The output is written last, so 'out' may be 'one'. */
static void hmac_parts( int hlen, const uint8_t *key, int keylen,
                        const uint8_t *one, int onelen,
                        const uint8_t *two, int twolen,
                        const uint8_t *three, int threelen, uint8_t *out )
{
    SHA256_CTX ctx256;
    SHA384_CTX ctx384;
    uint8_t    k0[SHA384_BLOCK_LEN], pad[SHA384_BLOCK_LEN], inner[SHA384_DIGEST_LEN];
    int        block = ( hlen == 48 ) ? SHA384_BLOCK_LEN : SHA_BLOCK_LEN;
    int        i;

    memset( k0, 0, sizeof( k0 ) );
    if ( keylen > block ) {
        if ( hlen == 48 ) {
            sha384( key, (unsigned int)keylen, k0 );
        } else {
            sha256( key, (unsigned int)keylen, k0 );
        }
    } else {
        memcpy( k0, key, keylen );
    }

    for ( i = 0; i < block; i++ ) pad[i] = (uint8_t)( k0[i] ^ 0x36 );
    if ( hlen == 48 ) {
        sha384_init( &ctx384 );
        sha384_update( &ctx384, pad, (unsigned int)block );
        sha384_update( &ctx384, one, (unsigned int)onelen );
        sha384_update( &ctx384, two, (unsigned int)twolen );
        sha384_update( &ctx384, three, (unsigned int)threelen );
        sha384_final( &ctx384, inner );
    } else {
        sha256_init( &ctx256 );
        sha256_update( &ctx256, pad, (unsigned int)block );
        sha256_update( &ctx256, one, (unsigned int)onelen );
        sha256_update( &ctx256, two, (unsigned int)twolen );
        sha256_update( &ctx256, three, (unsigned int)threelen );
        sha256_final( &ctx256, inner );
    }

    for ( i = 0; i < block; i++ ) pad[i] = (uint8_t)( k0[i] ^ 0x5C );
    if ( hlen == 48 ) {
        sha384_init( &ctx384 );
        sha384_update( &ctx384, pad, (unsigned int)block );
        sha384_update( &ctx384, inner, SHA384_DIGEST_LEN );
        sha384_final( &ctx384, out );
    } else {
        sha256_init( &ctx256 );
        sha256_update( &ctx256, pad, (unsigned int)block );
        sha256_update( &ctx256, inner, SHA256_DIGEST_LEN );
        sha256_final( &ctx256, out );
    }
}

/* P_hash (RFC 5246 5) of hlen 32 (P_SHA256) or 48 (P_SHA384):
     A(1) = HMAC(secret, label || seed),  A(i+1) = HMAC(secret, A(i)),
     out  = HMAC(secret, A(1) || label || seed) || HMAC(secret, A(2) || ...
   UNTIL 2026-12-06 EACH PRF PUT label || seed AND A(i) || label || seed
   TOGETHER WITH malloc, and a failed one gave zeros for its output - for
   the master secret, the key block or a Finished value, with nothing to
   say so (CRYPTO-9).  The pieces are hashed where they lie now. */
static void p_hash( int hlen, const uint8_t *secret, int secretlen,
                    const char *label, const uint8_t *seed, int seedlen,
                    uint8_t *out, int outlen )
{
    const uint8_t *lab = (const uint8_t *)label;
    int     llen = (int)strlen( label ), done = 0, n;
    uint8_t ahash[SHA384_DIGEST_LEN], block[SHA384_DIGEST_LEN];

    if ( outlen <= 0 ) return;

    hmac_parts( hlen, secret, secretlen, lab, llen, seed, seedlen, NULL, 0, ahash );
    while ( done < outlen ) {
        hmac_parts( hlen, secret, secretlen, ahash, hlen, lab, llen, seed, seedlen, block );
        n = outlen - done;
        if ( n > hlen ) n = hlen;
        memcpy( out + done, block, n );
        done += n;
        hmac_parts( hlen, secret, secretlen, ahash, hlen, NULL, 0, NULL, 0, ahash );
    }
    memset( ahash, 0, sizeof( ahash ) );
    memset( block, 0, sizeof( block ) );
}

void tls12_prf(const uint8_t *secret, int secretlen,
               const char *label,
               const uint8_t *seed, int seedlen,
               uint8_t *out, int outlen)
{
    p_hash( SHA256_DIGEST_LEN, secret, secretlen, label, seed, seedlen, out, outlen );
}

/* P_SHA384 variant (digest length 48).  Same structure as tls12_prf. */
void tls12_prf_sha384(const uint8_t *secret, int secretlen,
                      const char *label,
                      const uint8_t *seed, int seedlen,
                      uint8_t *out, int outlen)
{
    p_hash( SHA384_DIGEST_LEN, secret, secretlen, label, seed, seedlen, out, outlen );
}

/* --------------------------------------------------------------------------
 * TLS 1.3 key schedule pieces (RFC 8446 7.1, RFC 5869): HKDF over
 * HMAC-SHA256 (hlen 32) or HMAC-SHA384 (hlen 48).
 * ------------------------------------------------------------------------ */
static void hmac_by_len( int hlen, const uint8_t *key, int keylen,
                         const uint8_t *msg, int msglen, uint8_t *out )
{
    if ( hlen == 48 ) {
        hmac_sha384( key, keylen, msg, msglen, out );
    } else {
        hmac_sha256( key, keylen, msg, msglen, out );
    }
}

void tls13_hkdf_extract( int hlen, const uint8_t *salt, int saltlen,
                         const uint8_t *ikm, int ikmlen, uint8_t *out )
{
    uint8_t zeros[48];
    memset( zeros, 0, sizeof( zeros ) );
    if ( salt == NULL || saltlen == 0 ) {
        salt = zeros; saltlen = hlen;
    }
    if ( ikm == NULL || ikmlen == 0 ) {
        ikm = zeros; ikmlen = hlen;
    }
    hmac_by_len( hlen, salt, saltlen, ikm, ikmlen, out );
}

void tls13_expand_label( int hlen, const uint8_t *secret,
                         const char *label,
                         const uint8_t *ctx, int ctxlen,
                         uint8_t *out, int outlen )
{
    /* HkdfLabel = length(2) || "tls13 " + label <1 byte len> || context <1 byte len>
       then T(i) = HMAC( secret, T(i-1) || HkdfLabel || i ) */
    uint8_t msg[48 + 2 + 1 + 6 + TLS13_LABEL_MAX + 1 + TLS13_CTX_MAX + 1];
    uint8_t t[48];
    int llen = (int)strlen( label ), info, ilen, done = 0, tlen = 0, n;
    uint8_t counter = 1;

    if ( llen > TLS13_LABEL_MAX || ctxlen < 0 || ctxlen > TLS13_CTX_MAX ||
         outlen <= 0 || outlen > 255 * hlen ) {
        memset( out, 0, outlen > 0 ? outlen : 0 );  /* a caller's mistake: no key */
        return;
    }
    /* the info part sits after room for T(i-1) */
    info = 48;
    msg[info + 0] = (uint8_t)( outlen >> 8 );
    msg[info + 1] = (uint8_t)outlen;
    msg[info + 2] = (uint8_t)( 6 + llen );
    memcpy( msg + info + 3, "tls13 ", 6 );
    memcpy( msg + info + 9, label, llen );
    msg[info + 9 + llen] = (uint8_t)ctxlen;
    if ( ctxlen > 0 ) memcpy( msg + info + 10 + llen, ctx, ctxlen );
    ilen = 10 + llen + ctxlen;

    while ( done < outlen ) {
        /* T(i-1) goes just in front of the info */
        if ( tlen > 0 ) memcpy( msg + info - tlen, t, tlen );
        msg[info + ilen] = counter++;
        hmac_by_len( hlen, secret, hlen, msg + info - tlen, tlen + ilen + 1, t );
        tlen = hlen;
        n = outlen - done;
        if ( n > hlen ) n = hlen;
        memcpy( out + done, t, n );
        done += n;
    }
    memset( t, 0, sizeof( t ) );
}
