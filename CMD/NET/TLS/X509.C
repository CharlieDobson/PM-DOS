/* ==========================================================================
 * X509.C - DER walk to pull the RSA {n,e} out of a certificate.  C89.
 * ==========================================================================
 * DER layout we navigate:
 *   Certificate ::= SEQ { tbsCertificate, sigAlg, sigValue }
 *   tbs         ::= SEQ { [0] version?, serial, sig, issuer, validity,
 *                         subject, subjectPublicKeyInfo, ... }
 *   SPKI        ::= SEQ { algorithm SEQ, subjectPublicKey BIT STRING }
 *   BITSTRING   -> 00 || RSAPublicKey
 *   RSAPublicKey::= SEQ { modulus INTEGER, publicExponent INTEGER }
 * ========================================================================== */
#include "x509.h"
#include "sha.h"
#include "sha512.h"
#include "rsa.h"
#include "ecp256.h"
#include "ecp384.h"
#include <string.h>
/* PM-DOS: no <ctype.h> (its table lives in a C library we do not link) */
static int x_lower( int ch ) { return ( ch >= 'A' && ch <= 'Z' ) ? ch + 32 : ch; }

/* A cursor over a DER region. */
typedef struct {
    const uint8_t *p;
    const uint8_t *end;
} der;

/* Read one TLV at the cursor: return its tag, and point (val,vlen) at the
   contents; advance the cursor past the contents.  Returns 0 / -1. */
static int der_tlv(der *d, int *tag, const uint8_t **val, int *vlen)
{
    const uint8_t *p = d->p;
    int len, nlen;

    if (p + 2 > d->end)
        return -1;
    *tag = *p++;

    if ((*p & 0x80) == 0) {                 /* short form */
        len = *p++;
    } else {                                /* long form */
        nlen = *p++ & 0x7F;
        if (nlen == 0 || nlen > 3 || p + nlen > d->end)
            return -1;
        len = 0;
        while (nlen-- > 0)
            len = (len << 8) | *p++;
    }
    if (len < 0 || p + len > d->end)
        return -1;

    *val = p;
    *vlen = len;
    d->p = p + len;
    return 0;
}

/* Read a TLV expected to be constructed and descend into it. */
static int der_into(der *d, int wantTag, der *inner)
{
    int tag, vl;
    const uint8_t *v;
    if (der_tlv(d, &tag, &v, &vl) != 0 || tag != wantTag)
        return -1;
    inner->p = v;
    inner->end = v + vl;
    return 0;
}

/* Copy an INTEGER's magnitude (stripping a single leading 0x00) into buf. */
static int der_int(der *d, uint8_t *buf, int *buflen)
{
    int tag, vl;
    const uint8_t *v;
    if (der_tlv(d, &tag, &v, &vl) != 0 || tag != 0x02)      /* INTEGER */
        return X509_ERR_PARSE;
    while (vl > 1 && v[0] == 0x00) { v++; vl--; }            /* strip sign pad */
    if (vl > *buflen)
        return X509_ERR_TOOBIG;
    {
        int i;
        for (i = 0; i < vl; i++)
            buf[i] = v[i];
    }
    *buflen = vl;
    return X509_OK;
}

int x509_extract_rsa_pubkey(const uint8_t *cert, int certlen,
                            uint8_t *n, int *nlen,
                            uint8_t *e, int *elen)
{
    der top, tbs, spki, rsapk, rsa;
    const uint8_t *v, *mark;
    int tag, vl, i, rc;

    top.p = cert; top.end = cert + certlen;

    /* Certificate SEQ -> tbsCertificate SEQ */
    if (der_into(&top, 0x30, &top) != 0)          return X509_ERR_PARSE;
    if (der_into(&top, 0x30, &tbs) != 0)          return X509_ERR_PARSE;

    /* Optional [0] EXPLICIT version. */
    mark = tbs.p;
    if (der_tlv(&tbs, &tag, &v, &vl) != 0)        return X509_ERR_PARSE;
    if (tag != 0xA0)
        tbs.p = mark;                             /* no version: rewind */

    /* Skip serialNumber, signature, issuer, validity, subject (5 fields). */
    for (i = 0; i < 5; i++)
        if (der_tlv(&tbs, &tag, &v, &vl) != 0)    return X509_ERR_PARSE;

    /* subjectPublicKeyInfo SEQ */
    if (der_into(&tbs, 0x30, &spki) != 0)         return X509_ERR_PARSE;
    /* algorithm SEQ (skip) */
    if (der_tlv(&spki, &tag, &v, &vl) != 0 || tag != 0x30) return X509_ERR_PARSE;
    /* subjectPublicKey BIT STRING */
    if (der_tlv(&spki, &tag, &v, &vl) != 0 || tag != 0x03) return X509_ERR_PARSE;
    if (vl < 1 || v[0] != 0x00)                   return X509_ERR_NOTRSA;

    /* BIT STRING contents (after the unused-bits byte) = RSAPublicKey DER. */
    rsapk.p = v + 1; rsapk.end = v + vl;
    if (der_into(&rsapk, 0x30, &rsa) != 0)        return X509_ERR_PARSE;

    rc = der_int(&rsa, n, nlen);                  /* modulus */
    if (rc != X509_OK) return rc;
    rc = der_int(&rsa, e, elen);                  /* publicExponent */
    if (rc != X509_OK) return rc;

    return X509_OK;
}

/* ==========================================================================
 * Signature verification, validity, hostname
 * ========================================================================== */
static const uint8_t OID_SHA256RSA[11] =
    { 0x06,0x09,0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0b };

/* OID contents (the bytes after tag+len), for matching der_tlv values. */
static const uint8_t OIDB_SHA256RSA[9] =
    { 0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0b };
static const uint8_t OIDB_ECDSA_SHA256[8] =
    { 0x2a,0x86,0x48,0xce,0x3d,0x04,0x03,0x02 };
static const uint8_t OIDB_ECDSA_SHA384[8] =
    { 0x2a,0x86,0x48,0xce,0x3d,0x04,0x03,0x03 };
static const uint8_t OIDB_RSA_PSS[9] =
    { 0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0a };
static const uint8_t OIDB_RSA_ENC[9] =
    { 0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01 };
static const uint8_t OIDB_EC_PUBKEY[7] =
    { 0x2a,0x86,0x48,0xce,0x3d,0x02,0x01 };
static const uint8_t OIDB_SECP256R1[8] =
    { 0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07 };
static const uint8_t OIDB_SECP384R1[5] =
    { 0x2b,0x81,0x04,0x00,0x22 };

/* Extract the subject public key (RSA {n,e} or EC-P256 point). */
int x509_get_pubkey(const uint8_t *cert, int certlen, x509_pubkey *out)
{
    der top, tbs, spki, alg, rsapk, rsa;
    const uint8_t *v, *mark, *oid;
    int tag, vl, i, rc, oidlen;

    top.p = cert; top.end = cert + certlen;
    if (der_into(&top, 0x30, &top) != 0)  return X509_ERR_PARSE;
    if (der_into(&top, 0x30, &tbs) != 0)  return X509_ERR_PARSE;
    mark = tbs.p;
    if (der_tlv(&tbs, &tag, &v, &vl) != 0) return X509_ERR_PARSE;
    if (tag != 0xA0) tbs.p = mark;                          /* optional version */
    for (i = 0; i < 5; i++)                                 /* skip 5 fields */
        if (der_tlv(&tbs, &tag, &v, &vl) != 0) return X509_ERR_PARSE;

    if (der_into(&tbs, 0x30, &spki) != 0) return X509_ERR_PARSE;
    if (der_into(&spki, 0x30, &alg) != 0) return X509_ERR_PARSE;   /* algorithm */
    if (der_tlv(&alg, &tag, &oid, &oidlen) != 0 || tag != 0x06) return X509_ERR_PARSE;
    if (der_tlv(&spki, &tag, &v, &vl) != 0 || tag != 0x03) return X509_ERR_PARSE; /* BIT STRING */
    if (vl < 1 || v[0] != 0x00) return X509_ERR_PARSE;

    if (oidlen == 9 && memcmp(oid, OIDB_RSA_ENC, 9) == 0) {
        out->type = X509_KEY_RSA;
        rsapk.p = v + 1; rsapk.end = v + vl;
        if (der_into(&rsapk, 0x30, &rsa) != 0) return X509_ERR_PARSE;
        out->nlen = (int)sizeof(out->n); out->elen = (int)sizeof(out->e);
        rc = der_int(&rsa, out->n, &out->nlen); if (rc != X509_OK) return rc;
        rc = der_int(&rsa, out->e, &out->elen); if (rc != X509_OK) return rc;
        return X509_OK;
    }
    if (oidlen == 7 && memcmp(oid, OIDB_EC_PUBKEY, 7) == 0) {
        const uint8_t *curve;
        int curvelen, ptlen = vl - 1;                      /* strip BIT STRING pad */
        if (der_tlv(&alg, &tag, &curve, &curvelen) != 0 || tag != 0x06)
            return X509_ERR_PARSE;                          /* namedCurve OID */
        if (ptlen < 1 || v[1] != 0x04) return X509_ERR_NOTRSA;  /* uncompressed only */
        if (curvelen == 8 && memcmp(curve, OIDB_SECP256R1, 8) == 0 && ptlen == 65) {
            out->type = X509_KEY_EC256;
            memcpy(out->point, v + 1, 65);
            return X509_OK;
        }
        if (curvelen == 5 && memcmp(curve, OIDB_SECP384R1, 5) == 0 && ptlen == 97) {
            out->type = X509_KEY_EC384;
            memcpy(out->point, v + 1, 97);
            return X509_OK;
        }
        return X509_ERR_NOTRSA;                              /* unsupported curve */
    }
    return X509_ERR_NOTRSA;                                 /* unsupported key type */
}

/* Cursor over the children of the outer Certificate SEQUENCE. */
static int cert_body(const uint8_t *cert, int certlen, der *body)
{
    der top;
    top.p = cert; top.end = cert + certlen;
    return der_into(&top, 0x30, body);
}

/* Cursor over the children of tbsCertificate, positioned past the optional
   [0] version field. */
static int tbs_after_version(const uint8_t *cert, int certlen, der *tbs)
{
    der body;
    const uint8_t *mark, *v;
    int tag, vl;
    if (cert_body(cert, certlen, &body) != 0) return -1;
    if (der_into(&body, 0x30, tbs) != 0) return -1;     /* into tbsCertificate */
    mark = tbs->p;
    if (der_tlv(tbs, &tag, &v, &vl) != 0) return -1;
    if (tag != 0xA0) tbs->p = mark;                     /* no version: rewind */
    return 0;
}

int x509_verify_signed_by(const uint8_t *cert, int certlen,
                          const uint8_t *n, int nlen,
                          const uint8_t *e, int elen)
{
    der body;
    const uint8_t *tbs, *v, *sig;
    int tag, vl, tbslen, siglen;
    uint8_t hash[32];
    rsa_pubkey k;

    if (cert_body(cert, certlen, &body) != 0) return X509_ERR_PARSE;

    /* tbsCertificate (raw element = what gets hashed) */
    tbs = body.p;
    if (der_tlv(&body, &tag, &v, &vl) != 0 || tag != 0x30) return X509_ERR_PARSE;
    tbslen = (int)((v + vl) - tbs);

    /* signatureAlgorithm - require sha256WithRSAEncryption */
    if (der_tlv(&body, &tag, &v, &vl) != 0 || tag != 0x30) return X509_ERR_PARSE;
    if (vl < 11 || memcmp(v, OID_SHA256RSA, 11) != 0) return X509_ERR_NOTRSA;

    /* signatureValue BIT STRING (skip the unused-bits byte) */
    if (der_tlv(&body, &tag, &v, &vl) != 0 || tag != 0x03) return X509_ERR_PARSE;
    if (vl < 1 || v[0] != 0x00) return X509_ERR_PARSE;
    sig = v + 1; siglen = vl - 1;

    sha256(tbs, (unsigned int)tbslen, hash);
    rsa_pubkey_init(&k, n, nlen, e, elen);
    if (rsa_pkcs1_verify_sha256(&k, hash, sig, siglen) != 0)
        return X509_ERR_SIG;
    return X509_OK;
}

/* The ways a signature can be checked, once its message is hashed. */
#define SIGK_PKCS1  1                   /* RSASSA-PKCS1-v1_5 */
#define SIGK_PSS    2                   /* RSASSA-PSS, MGF1 + salt of the hash's size */
#define SIGK_ECDSA  3                   /* ECDSA, DER Ecdsa-Sig-Value */

/* The two INTEGERs of a DER Ecdsa-Sig-Value, sign padding stripped. */
static int ecdsa_der(const uint8_t *sig, int siglen,
                     const uint8_t **rp, int *rl,
                     const uint8_t **sp, int *sl)
{
    der sd, inner;
    int tag;
    sd.p = sig; sd.end = sig + siglen;
    if ( der_into( &sd, 0x30, &inner ) != 0 ) return -1;
    if ( der_tlv( &inner, &tag, rp, rl ) != 0 || tag != 0x02 ) return -1;
    if ( der_tlv( &inner, &tag, sp, sl ) != 0 || tag != 0x02 ) return -1;
    while ( *rl > 1 && (*rp)[0] == 0x00 ) { (*rp)++; (*rl)--; }
    while ( *sl > 1 && (*sp)[0] == 0x00 ) { (*sp)++; (*sl)--; }
    return 0;
}

/* Check one signature over an already-hashed message (hlen 32, 48 or 64)
   with 'key'.  The kind must suit the key: RSA for PKCS1 and PSS, an EC
   point for ECDSA.  X509_OK or X509_ERR_*. */
static int verify_hashed(const x509_pubkey *key, int kind,
                         const uint8_t *hash, int hlen,
                         const uint8_t *sig, int siglen)
{
    if ( kind == SIGK_PKCS1 || kind == SIGK_PSS ) {
        rsa_pubkey k;
        int bad;
        if ( key->type != X509_KEY_RSA ) return X509_ERR_SIG;
        rsa_pubkey_init( &k, key->n, key->nlen, key->e, key->elen );
        if ( kind == SIGK_PKCS1 ) {
            bad = rsa_pkcs1_verify( &k, hlen, hash, sig, siglen );
        } else {
            bad = rsa_pss_verify( &k, hlen, hash, sig, siglen );
        }
        return bad ? X509_ERR_SIG : X509_OK;
    }
    if ( kind == SIGK_ECDSA ) {
        const uint8_t *rp, *sp;
        int rl, sl;
        if ( ecdsa_der( sig, siglen, &rp, &rl, &sp, &sl ) != 0 ) return X509_ERR_PARSE;
        if ( key->type == X509_KEY_EC384 ) {
            /* a digest longer than the curve's order is cut to 384 bits */
            return ( ecdsa_verify_p384( key->point, hash, hlen > 48 ? 48 : hlen,
                                        rp, rl, sp, sl ) == 0 )
                   ? X509_OK : X509_ERR_SIG;
        }
        if ( key->type == X509_KEY_EC256 ) {
            /* ecdsa_verify_p256 takes z = the leftmost 256 bits of the digest */
            return ( ecdsa_verify_p256( key->point, hash, rp, rl, sp, sl ) == 0 )
                   ? X509_OK : X509_ERR_SIG;
        }
        return X509_ERR_SIG;
    }
    return X509_ERR_SIG;
}

/* Hash a message with SHA-256, -384 or -512 by digest length. */
static void hash_by_len(int hlen, const uint8_t *msg, int msglen,
                        uint8_t *out)
{
    if ( hlen == 64 ) {
        sha512( msg, (unsigned int)msglen, out );
    } else if ( hlen == 48 ) {
        sha384( msg, (unsigned int)msglen, out );
    } else {
        sha256( msg, (unsigned int)msglen, out );
    }
}

int x509_verify_signed(const uint8_t *cert, int certlen,
                       const x509_pubkey *issuer)
{
    der body, alg;
    const uint8_t *tbs, *v, *sig, *oid;
    int tag, vl, tbslen, siglen, oidlen, kind, hlen;
    uint8_t hash[64];

    if (cert_body(cert, certlen, &body) != 0) return X509_ERR_PARSE;

    tbs = body.p;                                           /* raw tbsCertificate */
    if (der_tlv(&body, &tag, &v, &vl) != 0 || tag != 0x30) return X509_ERR_PARSE;
    tbslen = (int)((v + vl) - tbs);

    if (der_into(&body, 0x30, &alg) != 0) return X509_ERR_PARSE;   /* signatureAlgorithm */
    if (der_tlv(&alg, &tag, &oid, &oidlen) != 0 || tag != 0x06) return X509_ERR_PARSE;

    /* sha256/384/512WithRSAEncryption differ only in the OID's last byte
       (11, 12, 13).  RSASSA-PSS assumes the common SHA-256 / MGF1-SHA256 /
       salt 32 parameters. */
    if ( oidlen == 9 && memcmp( oid, OIDB_SHA256RSA, 8 ) == 0 &&
         oid[8] >= 0x0b && oid[8] <= 0x0d ) {
        kind = SIGK_PKCS1;
        hlen = ( oid[8] == 0x0b ) ? 32 : ( oid[8] == 0x0c ) ? 48 : 64;
    } else if ( oidlen == 9 && memcmp( oid, OIDB_RSA_PSS, 9 ) == 0 ) {
        kind = SIGK_PSS; hlen = 32;
    } else if ( oidlen == 8 && memcmp( oid, OIDB_ECDSA_SHA256, 8 ) == 0 ) {
        kind = SIGK_ECDSA; hlen = 32;
    } else if ( oidlen == 8 && memcmp( oid, OIDB_ECDSA_SHA384, 8 ) == 0 ) {
        kind = SIGK_ECDSA; hlen = 48;
    } else {
        return X509_ERR_SIG;                                /* an algorithm we lack */
    }

    if (der_tlv(&body, &tag, &v, &vl) != 0 || tag != 0x03) return X509_ERR_PARSE; /* sigValue */
    if (vl < 1 || v[0] != 0x00) return X509_ERR_PARSE;
    sig = v + 1; siglen = vl - 1;

    hash_by_len( hlen, tbs, tbslen, hash );
    return verify_hashed( issuer, kind, hash, hlen, sig, siglen );
}

int x509_verify_scheme(const x509_pubkey *key, int scheme,
                       const uint8_t *msg, int msglen,
                       const uint8_t *sig, int siglen)
{
    uint8_t hash[64];
    int kind, hlen;

    switch ( scheme ) {
    case 0x0401: kind = SIGK_PKCS1; hlen = 32; break;   /* rsa_pkcs1_sha256 */
    case 0x0501: kind = SIGK_PKCS1; hlen = 48; break;   /* rsa_pkcs1_sha384 */
    case 0x0601: kind = SIGK_PKCS1; hlen = 64; break;   /* rsa_pkcs1_sha512 */
    case 0x0804: kind = SIGK_PSS;   hlen = 32; break;   /* rsa_pss_rsae_sha256 */
    case 0x0805: kind = SIGK_PSS;   hlen = 48; break;   /* rsa_pss_rsae_sha384 */
    case 0x0806: kind = SIGK_PSS;   hlen = 64; break;   /* rsa_pss_rsae_sha512 */
    case 0x0403: kind = SIGK_ECDSA; hlen = 32; break;   /* ecdsa_secp256r1_sha256 */
    case 0x0503: kind = SIGK_ECDSA; hlen = 48; break;   /* ecdsa_secp384r1_sha384 */
    default:     return X509_ERR_SIG;
    }
    hash_by_len( hlen, msg, msglen, hash );
    return verify_hashed( key, kind, hash, hlen, sig, siglen );
}

/* Normalize a UTCTime/GeneralizedTime into "YYYYMMDDHHMMSS". */
static int norm_time(int tag, const uint8_t *v, int vl, char *out)
{
    if (tag == 0x17) {                          /* UTCTime YYMMDDHHMMSSZ */
        int yy;
        if (vl < 12) return -1;
        yy = (v[0]-'0')*10 + (v[1]-'0');
        out[0] = (yy >= 50) ? '1' : '2';
        out[1] = (yy >= 50) ? '9' : '0';
        memcpy(out + 2, v, 12);
        out[14] = '\0';
    } else if (tag == 0x18) {                   /* GeneralizedTime YYYYMMDD... */
        if (vl < 14) return -1;
        memcpy(out, v, 14);
        out[14] = '\0';
    } else {
        return -1;
    }
    return 0;
}

int x509_get_validity(const uint8_t *cert, int certlen,
                      char notBefore[15], char notAfter[15])
{
    der tbs, val;
    const uint8_t *v;
    int tag, vl, i;

    if (tbs_after_version(cert, certlen, &tbs) != 0) return X509_ERR_PARSE;
    for (i = 0; i < 3; i++)                      /* serial, sigAlg, issuer */
        if (der_tlv(&tbs, &tag, &v, &vl) != 0) return X509_ERR_PARSE;
    if (der_into(&tbs, 0x30, &val) != 0) return X509_ERR_PARSE;  /* validity */
    if (der_tlv(&val, &tag, &v, &vl) != 0 || norm_time(tag, v, vl, notBefore))
        return X509_ERR_PARSE;
    if (der_tlv(&val, &tag, &v, &vl) != 0 || norm_time(tag, v, vl, notAfter))
        return X509_ERR_PARSE;
    return X509_OK;
}

int x509_check_validity(const uint8_t *cert, int certlen, const char *now)
{
    char nb[15], na[15];
    if (x509_get_validity(cert, certlen, nb, na) != X509_OK) return X509_ERR_PARSE;
    if (strcmp(now, nb) < 0) return X509_ERR_EXPIRED;   /* not yet valid */
    if (strcmp(now, na) > 0) return X509_ERR_EXPIRED;   /* expired */
    return X509_OK;
}

/* --- hostname matching --- */
static int ci_eq(const unsigned char *a, int alen, const char *b)
{
    int i, bl = (int)strlen(b);
    if (alen != bl) return 0;
    for (i = 0; i < alen; i++)
        if (x_lower(a[i]) != x_lower((unsigned char)b[i])) return 0;
    return 1;
}
static int host_match(const unsigned char *pat, int patlen, const char *host)
{
    if (patlen >= 2 && pat[0] == '*' && pat[1] == '.') {    /* *.example.com */
        const char *dot = strchr(host, '.');
        if (!dot) return 0;
        return ci_eq(pat + 2, patlen - 2, dot + 1);
    }
    return ci_eq(pat, patlen, host);
}
static int parse_ipv4(const char *s, uint8_t ip[4])
{
    int part[4], n = 0, val = 0, dig = 0;
    const char *p = s;
    for (;;) {
        if (*p >= '0' && *p <= '9') { val = val*10 + (*p-'0'); dig++; if (val > 255) return 0; }
        else if (*p == '.' || *p == '\0') {
            if (!dig || n >= 4) return 0;
            part[n++] = val; val = 0; dig = 0;
            if (*p == '\0') break;
        } else return 0;
        p++;
    }
    if (n != 4) return 0;
    ip[0]=(uint8_t)part[0]; ip[1]=(uint8_t)part[1];
    ip[2]=(uint8_t)part[2]; ip[3]=(uint8_t)part[3];
    return 1;
}

/* Cursor over the value of extension 2.5.29.id, if the cert has it. */
static int find_ext(const uint8_t *cert, int certlen, int id, der *value)
{
    der tbs, exts, ev;
    const uint8_t *v;
    int tag, vl, i;

    if (tbs_after_version(cert, certlen, &tbs) != 0) return -1;
    for (i = 0; i < 5; i++)                     /* serial,sigAlg,issuer,validity,subject */
        if (der_tlv(&tbs, &tag, &v, &vl) != 0) return -1;
    if (der_tlv(&tbs, &tag, &v, &vl) != 0 || tag != 0x30) return -1;  /* SPKI */
    if (der_tlv(&tbs, &tag, &v, &vl) != 0) return -1;
    if (tag != 0xA3) return -1;                 /* no extensions */

    ev.p = v; ev.end = v + vl;                  /* [3] content */
    if (der_into(&ev, 0x30, &exts) != 0) return -1; /* Extensions SEQ */
    while (exts.p < exts.end) {
        der ext;
        if (der_into(&exts, 0x30, &ext) != 0) return -1;
        if (der_tlv(&ext, &tag, &v, &vl) != 0) return -1;           /* extnID */
        if (tag == 0x06 && vl == 3 && v[0]==0x55 && v[1]==0x1d && v[2]==id) {
            if (der_tlv(&ext, &tag, &v, &vl) != 0) return -1;
            if (tag == 0x01)                    /* skip optional critical BOOL */
                if (der_tlv(&ext, &tag, &v, &vl) != 0) return -1;
            if (tag != 0x04) return -1;         /* extnValue OCTET STRING */
            value->p = v; value->end = v + vl;
            return 0;
        }
    }
    return -1;
}

/* Cursor over subjectAltName GeneralNames, if present. */
static int get_san(const uint8_t *cert, int certlen, der *san)
{
    der ev;
    if (find_ext(cert, certlen, 0x11, &ev) != 0) return -1;
    return der_into(&ev, 0x30, san);            /* GeneralNames SEQ */
}

int x509_ca_limit( const uint8_t *cert, int certlen, int *pathlen )
{
    der ev, bc;
    const uint8_t *v;
    int tag, vl, i, count;

    *pathlen = -1;
    if ( find_ext( cert, certlen, 0x13, &ev ) != 0 ) return X509_ERR_SIG;
    if ( der_into( &ev, 0x30, &bc ) != 0 ) return X509_ERR_PARSE;

    /* cA is DEFAULT FALSE, so a certificate without it is not a CA */
    if ( der_tlv( &bc, &tag, &v, &vl ) != 0 || tag != 0x01 || vl != 1 || v[0] == 0 ) {
        return X509_ERR_SIG;
    }
    if ( bc.p < bc.end ) {
        if ( der_tlv( &bc, &tag, &v, &vl ) != 0 || tag != 0x02 || vl < 1 || vl > 2 ||
             ( v[0] & 0x80 ) ) {
            return X509_ERR_PARSE;
        }
        count = 0;
        for ( i = 0; i < vl; i++ ) count = ( count << 8 ) | v[i];
        *pathlen = count;
    }
    return X509_OK;
}

/* The contents of a Name in tbsCertificate: field 2 is the issuer, 4 the
   subject.  0, or -1 if the certificate cannot be walked. */
static int cert_name( const uint8_t *cert, int certlen, int field,
                      const uint8_t **name, int *namelen )
{
    der tbs;
    int tag, i;

    if ( tbs_after_version( cert, certlen, &tbs ) != 0 ) return -1;
    for ( i = 0; i <= field; i++ ) {
        if ( der_tlv( &tbs, &tag, name, namelen ) != 0 ) return -1;
    }
    return ( tag == 0x30 ) ? 0 : -1;
}

int x509_issuer_is( const uint8_t *cert, int certlen,
                    const uint8_t *ca, int calen )
{
    const uint8_t *issuer, *subject;
    int issuerlen, subjectlen;

    if ( cert_name( cert, certlen, 2, &issuer, &issuerlen ) != 0 ) return 0;
    if ( cert_name( ca, calen, 4, &subject, &subjectlen ) != 0 ) return 0;
    return issuerlen == subjectlen && memcmp( issuer, subject, (size_t)issuerlen ) == 0;
}

int x509_signer_key_is( const uint8_t *cert, int certlen,
                        const uint8_t *ca, int calen )
{
    der ev, names;
    const uint8_t *named, *own;
    int tag, namedlen, ownlen;

    /* authorityKeyIdentifier (2.5.29.35): a SEQUENCE whose [0] is the key */
    if ( find_ext( cert, certlen, 0x23, &ev ) != 0 ) return -1;
    if ( der_into( &ev, 0x30, &names ) != 0 ) return -1;
    if ( der_tlv( &names, &tag, &named, &namedlen ) != 0 || tag != 0x80 ) return -1;

    /* subjectKeyIdentifier (2.5.29.14): an OCTET STRING */
    if ( find_ext( ca, calen, 0x0e, &ev ) != 0 ) return -1;
    if ( der_tlv( &ev, &tag, &own, &ownlen ) != 0 || tag != 0x04 ) return -1;

    return ( namedlen == ownlen && memcmp( named, own, (size_t)namedlen ) == 0 ) ? 1 : 0;
}

/* CN from the subject Name. */
static int get_cn(const uint8_t *cert, int certlen, char *out, int outcap)
{
    der tbs, subj;
    const uint8_t *v;
    int tag, vl, i;

    if (tbs_after_version(cert, certlen, &tbs) != 0) return -1;
    for (i = 0; i < 4; i++)                     /* serial,sigAlg,issuer,validity */
        if (der_tlv(&tbs, &tag, &v, &vl) != 0) return -1;
    if (der_into(&tbs, 0x30, &subj) != 0) return -1;    /* subject Name */
    while (subj.p < subj.end) {
        der rdn;
        if (der_into(&subj, 0x31, &rdn) != 0) return -1;    /* RDN SET */
        while (rdn.p < rdn.end) {
            der atv;
            if (der_into(&rdn, 0x30, &atv) != 0) break;     /* ATV SEQ */
            if (der_tlv(&atv, &tag, &v, &vl) != 0) break;   /* type OID */
            if (tag == 0x06 && vl == 3 && v[0]==0x55 && v[1]==0x04 && v[2]==0x03) {
                if (der_tlv(&atv, &tag, &v, &vl) != 0) return -1;   /* value */
                if (vl >= outcap) vl = outcap - 1;
                memcpy(out, v, vl); out[vl] = '\0';
                return 0;
            }
        }
    }
    return -1;
}

int x509_check_host(const uint8_t *cert, int certlen, const char *host)
{
    der san;
    uint8_t ip[4];
    int isip = parse_ipv4(host, ip);
    char cn[256];

    if (get_san(cert, certlen, &san) == 0) {    /* SAN present: authoritative */
        int tag, vl;
        const uint8_t *v;
        while (san.p < san.end) {
            if (der_tlv(&san, &tag, &v, &vl) != 0) break;
            if (tag == 0x82 && !isip && host_match(v, vl, host)) return X509_OK;
            if (tag == 0x87 && isip && vl == 4 && memcmp(v, ip, 4) == 0) return X509_OK;
        }
        return X509_ERR_HOST;                   /* SAN present, no match */
    }
    if (get_cn(cert, certlen, cn, sizeof(cn)) == 0 &&
        host_match((const unsigned char *)cn, (int)strlen(cn), host))
        return X509_OK;
    return X509_ERR_HOST;
}
