/* ==========================================================================
 * TLSREC.C - TLS 1.2 CBC record protection.  C89.
 * ==========================================================================
 * TX:  MAC = HMAC-SHA1(mac_key, seq(8) || type(1) || ver(2) || len(2) || frag)
 *      padded = frag || MAC || pad          (pad = (p+1) bytes each == p)
 *      record = type || 03 03 || len(2) || IV(16) || CBC(enc_key, IV, padded)
 * RX:  reverse, checking padding then MAC.
 * ========================================================================== */
#include "tlsrec.h"
#include "aes.h"
#include "sha.h"
#include "gcm.h"
#include <string.h>
#include <stdlib.h>

/* Expand the AES key by size and record the round count. */
static void install_key(tls_keys *k, const uint8_t *enc_key, int keylen)
{
    memcpy(k->enc_key, enc_key, keylen);
    if (keylen == 32) { aes256_expand_key(enc_key, k->rk); k->nr = 14; }
    else              { aes128_expand_key(enc_key, k->rk); k->nr = 10; }
}

void tls_keys_init(tls_keys *k,
                   const uint8_t mac_key[20],
                   const uint8_t *enc_key, int keylen)
{
    memcpy(k->mac_key, mac_key, TLS_MAC_LEN);
    install_key(k, enc_key, keylen);
    memset(k->seq, 0, 8);
    k->is_gcm = 0;
}

void tls_keys_init_gcm(tls_keys *k,
                       const uint8_t *enc_key, int keylen,
                       const uint8_t iv4[4])
{
    install_key(k, enc_key, keylen);
    gcm_calc_h(k->rk, k->nr, k->H);
    memcpy(k->implicit_iv, iv4, 4);
    memset(k->seq, 0, 8);
    k->is_gcm = 1;
}

void tls_keys_init13(tls_keys *k,
                     const uint8_t *enc_key, int keylen,
                     const uint8_t iv12[12])
{
    install_key( k, enc_key, keylen );
    gcm_calc_h( k->rk, k->nr, k->H );
    memcpy( k->iv, iv12, 12 );
    memset( k->seq, 0, 8 );
    k->is_gcm = 2;
}

static void seq_inc(uint8_t seq[8])
{
    int i;
    for (i = 7; i >= 0; i--)
        if (++seq[i] != 0)
            break;                              /* stop when no carry */
}

/* ---- the record MAC: HMAC-SHA1 over seq || type || ver || len || frag ----
   UNTIL 2026-12-06 THE 13 HEADER BYTES AND THE FRAGMENT WERE COPIED
   TOGETHER into a malloc'd block first, and a failed malloc made the MAC
   twenty zeros (CRYPTO-9).  The header and the fragment are hashed where
   they lie now, so there is nothing to allocate. */

/* the 13 bytes the MAC covers before the fragment */
static void mac_header( const tls_keys *k, int type, uint32_t flen, uint8_t hdr[13] )
{
    memcpy( hdr, k->seq, 8 );
    hdr[8]  = (uint8_t)type;
    hdr[9]  = TLS_VER_HI;
    hdr[10] = TLS_VER_LO;
    hdr[11] = (uint8_t)( ( flen >> 8 ) & 0xFF );
    hdr[12] = (uint8_t)( flen & 0xFF );
}

/* a hash begun on the MAC key XOR 'with' (36h inner, 5Ch outer): the key
   is TLS_MAC_LEN bytes, less than a block, so the rest of it is zeros */
static void mac_begin( SHA1_CTX *ctx, const uint8_t *key, uint8_t with )
{
    uint8_t pad[SHA_BLOCK_LEN];
    int     i;

    for ( i = 0; i < SHA_BLOCK_LEN; i++ ) {
        pad[i] = (uint8_t)( ( i < TLS_MAC_LEN ? key[i] : 0 ) ^ with );
    }
    sha1_init( ctx );
    sha1_update( ctx, pad, SHA_BLOCK_LEN );
}

/* the outer hash, over the inner one */
static void mac_end( const uint8_t *key, const uint8_t inner[20], uint8_t mac[20] )
{
    SHA1_CTX ctx;

    mac_begin( &ctx, key, 0x5C );
    sha1_update( &ctx, inner, SHA1_DIGEST_LEN );
    sha1_final( &ctx, mac );
}

static void record_mac(const tls_keys *k, int type, const uint8_t *frag,
                       int flen, uint8_t mac[20])
{
    SHA1_CTX ctx;
    uint8_t  hdr[13], inner[SHA1_DIGEST_LEN];

    mac_header( k, type, (uint32_t)flen, hdr );
    mac_begin( &ctx, k->mac_key, 0x36 );
    sha1_update( &ctx, hdr, 13 );
    if ( flen > 0 ) sha1_update( &ctx, frag, (unsigned int)flen );
    sha1_final( &ctx, inner );
    mac_end( k->mac_key, inner, mac );
}

/* ---- the CBC record's padding and MAC, in one path and one time ----

   CONSTANT-TIME HELPERS: all ones or all zeros, made by arithmetic
   alone - no branch and no table depends on what they are given. */
static uint32_t ct_top( uint32_t x )             { return 0U - ( x >> 31 ); }
static uint32_t ct_zero( uint32_t x )            { return ct_top( ~x & ( x - 1 ) ); }
static uint32_t ct_eq( uint32_t a, uint32_t b )  { return ct_zero( a ^ b ); }
static uint32_t ct_lt( uint32_t a, uint32_t b )
{
    return ct_top( a ^ ( ( a ^ b ) | ( ( a - b ) ^ b ) ) );
}

/* THE INNER HASH OF THE MAC IN A TIME THAT DOES NOT SAY HOW LONG THE
   FRAGMENT IS.  Its length 'dlen' comes from the padding, which is secret
   until the MAC is right; it lies between 'lo' and 'hi', which come from
   the record's length alone.  Every block a fragment of 'hi' bytes would
   need is hashed, and in the last few - where a fragment of any length
   from 'lo' to 'hi' could end - each byte is the fragment's, the 80h
   after it, a zero, or the length in bits, chosen by masks.  The state is
   kept from the block the length went into.  (The answer of the Lucky
   Thirteen paper, as OpenSSL's ssl3_cbc_digest_record has it.)  The ipad
   is one whole block, so hdr || fragment starts on a block's edge. */
static void mac_inner_ct( const tls_keys *k, const uint8_t hdr[13], const uint8_t *data,
                          uint32_t dlen, uint32_t lo, uint32_t hi,
                          uint8_t inner[SHA1_DIGEST_LEN] )
{
    SHA1_CTX ctx;
    uint8_t  block[SHA_BLOCK_LEN], lenb[8];
    uint32_t total  = 13 + dlen;                        /* secret, as dlen */
    uint32_t bits   = ( SHA_BLOCK_LEN + total ) * 8;    /* ipad and all */
    uint32_t endblk = ( total + 8 ) / SHA_BLOCK_LEN;    /* where the length goes */
    uint32_t first  = ( 13 + lo ) / SHA_BLOCK_LEN;      /* before it: all fragment */
    uint32_t last   = ( 13 + hi + 8 ) / SHA_BLOCK_LEN;  /* the most there can be */
    uint32_t tmax   = 13 + hi;
    uint32_t state[5], blk, pos, value, keep;
    int      i, j;

    memset( lenb, 0, 4 );
    lenb[4] = (uint8_t)( bits >> 24 );
    lenb[5] = (uint8_t)( bits >> 16 );
    lenb[6] = (uint8_t)( bits >> 8 );
    lenb[7] = (uint8_t)bits;
    memset( state, 0, sizeof( state ) );

    mac_begin( &ctx, k->mac_key, 0x36 );
    if ( first > 0 ) {                                  /* the same for every length */
        sha1_update( &ctx, hdr, 13 );
        sha1_update( &ctx, data, first * SHA_BLOCK_LEN - 13 );
    }
    for ( blk = first; blk <= last; blk++ ) {
        for ( j = 0; j < SHA_BLOCK_LEN; j++ ) {
            pos = blk * SHA_BLOCK_LEN + (uint32_t)j;
            if ( pos < 13 ) {
                value = hdr[pos];
            } else if ( pos < tmax ) {
                value = data[pos - 13];
            } else {
                value = 0;
            }
            value = ( value & ct_lt( pos, total ) ) | ( 0x80 & ct_eq( pos, total ) );
            if ( j >= SHA_BLOCK_LEN - 8 ) {
                value |= lenb[j - ( SHA_BLOCK_LEN - 8 )] & ct_eq( blk, endblk );
            }
            block[j] = (uint8_t)value;
        }
        sha1_update( &ctx, block, SHA_BLOCK_LEN );     /* no partial block: one compression */
        keep = ct_eq( blk, endblk );
        for ( i = 0; i < 5; i++ ) state[i] |= ctx.h[i] & keep;
    }
    for ( i = 0; i < 5; i++ ) {
        inner[4 * i]     = (uint8_t)( state[i] >> 24 );
        inner[4 * i + 1] = (uint8_t)( state[i] >> 16 );
        inner[4 * i + 2] = (uint8_t)( state[i] >> 8 );
        inner[4 * i + 3] = (uint8_t)state[i];
    }
}

/* A RECORD'S PADDING AND MAC, CHECKED IN ONE PATH AND IN ONE TIME
   (CRYPTO-14).  Until 2026-12-06 a bad padding was refused before any MAC
   was made, a good one only after HMAC over a length the padding chose,
   and the MAC compared with an early exit: the time a record took to be
   refused said whether its padding was right - the CBC padding oracle.
   Now the last 256 bytes are looked at whatever the padding says, a bad
   padding counts as none, the MAC is made by mac_inner_ct, the MAC that
   came is read out of every place it could start, and the two are
   compared to the last byte.  ~0 if the record is good, *plen the
   fragment's length; 0 if not, for either cause. */
static uint32_t cbc_check( const tls_keys *k, int type, const uint8_t *padded,
                           uint32_t clen, uint32_t *plen )
{
    uint32_t padval = padded[clen - 1];
    uint32_t good, diff = 0, scan, dlen, lo, hi, at, sel;
    uint8_t  hdr[13], inner[SHA1_DIGEST_LEN], mine[TLS_MAC_LEN], theirs[TLS_MAC_LEN];
    int      i;

    /* padval + 1 bytes, each of them padval, after a MAC */
    good = ct_lt( padval, clen - TLS_MAC_LEN );
    scan = ( clen < 256 ) ? clen : 256;
    for ( at = 0; at < scan; at++ ) {
        diff |= ct_lt( at, padval + 1 ) & ( padded[clen - 1 - at] ^ padval );
    }
    good &= ct_zero( diff );

    hi = clen - TLS_MAC_LEN;                    /* no padding */
    lo = ( hi > 256 ) ? hi - 256 : 0;           /* the most there can be */
    dlen = hi - ( ( padval + 1 ) & good );

    mac_header( k, type, dlen, hdr );
    mac_inner_ct( k, hdr, padded, dlen, lo, hi, inner );
    mac_end( k->mac_key, inner, mine );

    memset( theirs, 0, sizeof( theirs ) );
    for ( at = lo; at <= hi; at++ ) {
        sel = ct_eq( at, dlen );
        for ( i = 0; i < TLS_MAC_LEN; i++ ) {
            theirs[i] |= (uint8_t)( padded[at + (uint32_t)i] & sel );
        }
    }
    diff = 0;
    for ( i = 0; i < TLS_MAC_LEN; i++ ) diff |= (uint32_t)( mine[i] ^ theirs[i] );
    good &= ct_zero( diff );

    *plen = dlen;
    return good;
}

int tls_plain_record(int content_type, const uint8_t *data, int len,
                     uint8_t *out, int outcap)
{
    if (len < 0 || TLS_REC_HDR + len > outcap)
        return -1;
    out[0] = (uint8_t)content_type;
    out[1] = TLS_VER_HI;
    out[2] = TLS_VER_LO;
    out[3] = (uint8_t)((len >> 8) & 0xFF);
    out[4] = (uint8_t)(len & 0xFF);
    if (len > 0)
        memcpy(out + TLS_REC_HDR, data, len);
    return TLS_REC_HDR + len;
}

int tls_protect_iv(tls_keys *k, int content_type,
                   const uint8_t *plain, int plen,
                   const uint8_t iv[16],
                   uint8_t *out, int outcap)
{
    uint8_t mac[20];
    uint8_t *padded;
    int L, padval, plen_pad, reclen, i;

    if (plen < 0)
        return -1;

    record_mac(k, content_type, plain, plen, mac);

    L = plen + TLS_MAC_LEN;                      /* fragment || MAC */
    padval = (16 - ((L + 1) % 16)) % 16;         /* TLS block padding */
    plen_pad = L + padval + 1;                   /* multiple of 16 */
    reclen = TLS_REC_HDR + TLS_IV_LEN + plen_pad;
    if (reclen > outcap)
        return -1;

    padded = (uint8_t *)malloc(plen_pad);
    if (padded == NULL)
        return -1;
    if (plen > 0)
        memcpy(padded, plain, plen);
    memcpy(padded + plen, mac, TLS_MAC_LEN);
    for (i = 0; i <= padval; i++)
        padded[L + i] = (uint8_t)padval;

    /* header */
    out[0] = (uint8_t)content_type;
    out[1] = TLS_VER_HI;
    out[2] = TLS_VER_LO;
    out[3] = (uint8_t)(((TLS_IV_LEN + plen_pad) >> 8) & 0xFF);
    out[4] = (uint8_t)((TLS_IV_LEN + plen_pad) & 0xFF);
    /* explicit IV then CBC ciphertext */
    memcpy(out + TLS_REC_HDR, iv, TLS_IV_LEN);
    aes_cbc_encrypt(k->rk, k->nr, iv, padded, out + TLS_REC_HDR + TLS_IV_LEN, plen_pad);

    free(padded);
    seq_inc(k->seq);
    return reclen;
}

/* AES-128-GCM record: header || explicit_nonce(8=seq) || ciphertext || tag(16).
   nonce = implicit_iv(4) || explicit_nonce(8); AAD = seq||type||ver||plen. */
static int tls_protect_gcm(tls_keys *k, int content_type,
                           const uint8_t *plain, int plen,
                           uint8_t *out, int outcap)
{
    uint8_t nonce[12], aad[13], tag[16];
    int reclen = TLS_REC_HDR + 8 + plen + 16;
    int rl = 8 + plen + 16;

    if (plen < 0 || reclen > outcap) return -1;

    memcpy(nonce, k->implicit_iv, 4);
    memcpy(nonce + 4, k->seq, 8);

    memcpy(aad, k->seq, 8);
    aad[8]  = (uint8_t)content_type;
    aad[9]  = TLS_VER_HI; aad[10] = TLS_VER_LO;
    aad[11] = (uint8_t)((plen >> 8) & 0xFF);
    aad[12] = (uint8_t)(plen & 0xFF);

    out[0] = (uint8_t)content_type;
    out[1] = TLS_VER_HI; out[2] = TLS_VER_LO;
    out[3] = (uint8_t)((rl >> 8) & 0xFF);
    out[4] = (uint8_t)(rl & 0xFF);
    memcpy(out + TLS_REC_HDR, k->seq, 8);           /* explicit nonce */

    gcm_encrypt(k->rk, k->nr, k->H, nonce, aad, 13, plain, plen,
                out + TLS_REC_HDR + 8, tag);
    memcpy(out + TLS_REC_HDR + 8 + plen, tag, 16);

    seq_inc(k->seq);
    return reclen;
}

static int tls_unprotect_gcm(tls_keys *k, const uint8_t *rec, int reclen,
                             int *content_type, uint8_t *out, int outcap)
{
    uint8_t nonce[12], aad[13];
    const uint8_t *expl, *cipher, *tag;
    int type, len, clen;

    if (reclen < TLS_REC_HDR + 8 + 16) return -1;
    type = rec[0];
    len  = (rec[3] << 8) | rec[4];
    if (TLS_REC_HDR + len != reclen) return -1;
    clen = len - 8 - 16;
    if (clen < 0 || clen > outcap) return -1;

    expl   = rec + TLS_REC_HDR;
    cipher = expl + 8;
    tag    = cipher + clen;

    memcpy(nonce, k->implicit_iv, 4);
    memcpy(nonce + 4, expl, 8);                     /* peer's explicit nonce */

    memcpy(aad, k->seq, 8);
    aad[8]  = (uint8_t)type;
    aad[9]  = TLS_VER_HI; aad[10] = TLS_VER_LO;
    aad[11] = (uint8_t)((clen >> 8) & 0xFF);
    aad[12] = (uint8_t)(clen & 0xFF);

    if (gcm_decrypt(k->rk, k->nr, k->H, nonce, aad, 13, cipher, clen, tag, out) != 0)
        return -1;

    seq_inc(k->seq);
    *content_type = type;
    return clen;
}

/* TLS 1.3 record (RFC 8446 5.2): the content type goes inside, after the
   data, and the record goes out as application_data:
     record = 17 03 03 len(2) || AES-GCM(data || type) || tag(16)
   nonce = iv XOR (0000 || seq), AAD = the 5-byte record header.  No
   padding is sent. */
static void nonce13(const tls_keys *k, uint8_t nonce[12])
{
    int i;
    memcpy( nonce, k->iv, 12 );
    for ( i = 0; i < 8; i++ ) {
        nonce[4 + i] ^= k->seq[i];
    }
}

static int tls_protect13(tls_keys *k, int content_type,
                         const uint8_t *plain, int plen,
                         uint8_t *out, int outcap)
{
    uint8_t nonce[12], tag[16];
    int rl = plen + 1 + 16;                     /* inner plaintext + tag */
    int reclen = TLS_REC_HDR + rl;

    if ( plen < 0 || reclen > outcap ) return -1;

    out[0] = TLS_CT_APPLICATION_DATA;
    out[1] = TLS_VER_HI; out[2] = TLS_VER_LO;
    out[3] = (uint8_t)( ( rl >> 8 ) & 0xFF );
    out[4] = (uint8_t)( rl & 0xFF );
    if ( plen > 0 ) memmove( out + TLS_REC_HDR, plain, plen );
    out[TLS_REC_HDR + plen] = (uint8_t)content_type;

    nonce13( k, nonce );
    /* in place: GCM counter mode reads each byte before writing it */
    gcm_encrypt( k->rk, k->nr, k->H, nonce, out, TLS_REC_HDR,
                 out + TLS_REC_HDR, plen + 1, out + TLS_REC_HDR, tag );
    memcpy( out + TLS_REC_HDR + plen + 1, tag, 16 );

    seq_inc( k->seq );
    return reclen;
}

static int tls_unprotect13(tls_keys *k, const uint8_t *rec, int reclen,
                           int *content_type, uint8_t *out, int outcap)
{
    uint8_t nonce[12];
    int len, clen;

    if ( reclen < TLS_REC_HDR + 1 + 16 ) return -1;
    if ( rec[0] != TLS_CT_APPLICATION_DATA ) return -1;
    len = ( rec[3] << 8 ) | rec[4];
    if ( TLS_REC_HDR + len != reclen ) return -1;
    clen = len - 16;
    if ( clen > outcap ) return -1;

    nonce13( k, nonce );
    if ( gcm_decrypt( k->rk, k->nr, k->H, nonce, rec, TLS_REC_HDR,
                      rec + TLS_REC_HDR, clen, rec + TLS_REC_HDR + clen, out ) != 0 ) {
        return -1;
    }
    seq_inc( k->seq );

    /* the real type is the last non-zero byte; zeros after it are padding */
    while ( clen > 0 && out[clen - 1] == 0 ) clen--;
    if ( clen == 0 ) return -1;                 /* no type at all */
    clen--;
    *content_type = out[clen];
    return clen;
}

int tls_protect(tls_keys *k, int content_type,
                const uint8_t *plain, int plen,
                nst_rng *rng, uint8_t *out, int outcap)
{
    uint8_t iv[16];
    if (k->is_gcm == 2)
        return tls_protect13(k, content_type, plain, plen, out, outcap);
    if (k->is_gcm)
        return tls_protect_gcm(k, content_type, plain, plen, out, outcap);
    rng_bytes(rng, iv, 16);
    return tls_protect_iv(k, content_type, plain, plen, iv, out, outcap);
}

int tls_unprotect(tls_keys *k, const uint8_t *rec, int reclen,
                  int *content_type, uint8_t *out, int outcap)
{
    const uint8_t *iv, *cipher;
    uint8_t *padded;
    uint32_t plen;
    int type, len, clen;

    if (k->is_gcm == 2)
        return tls_unprotect13(k, rec, reclen, content_type, out, outcap);
    if (k->is_gcm)
        return tls_unprotect_gcm(k, rec, reclen, content_type, out, outcap);

    if (reclen < TLS_REC_HDR)
        return -1;
    type = rec[0];
    len  = (rec[3] << 8) | rec[4];
    if (TLS_REC_HDR + len != reclen)
        return -1;
    if (len < TLS_IV_LEN + 16 || ((len - TLS_IV_LEN) % 16) != 0)
        return -1;

    iv = rec + TLS_REC_HDR;
    cipher = iv + TLS_IV_LEN;
    clen = len - TLS_IV_LEN;
    if ( clen < TLS_MAC_LEN + 1 ) return -1;    /* the length alone: no MAC fits */

    padded = (uint8_t *)malloc(clen);
    if (padded == NULL)
        return -1;
    aes_cbc_decrypt(k->rk, k->nr, iv, cipher, padded, clen);

    /* the one verdict, then the length it gave: known good by now */
    if ( cbc_check( k, type, padded, (uint32_t)clen, &plen ) == 0 ||
         outcap < 0 || plen > (uint32_t)outcap ) {
        free( padded );
        return -1;
    }
    if ( plen > 0 ) memcpy( out, padded, plen );

    free(padded);
    seq_inc(k->seq);
    *content_type = type;
    return (int)plen;
}
