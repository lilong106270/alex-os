/* O33: X.509 parser — see x509.h. All parsing is bounds-checked
 * against the enclosing buffer; anything unexpected is a clean
 * rejection, never a guess. */
#include "x509.h"
#include "sha256.h"
#include "sha512.h"
#include "ec.h"
#include "ec384.h"   /* O213: P-384 subject keys / issuer verification */

/* ---------- DER ---------- */
typedef struct { const u8 *p; u32 n; } der_t;

static bool der_next(der_t *d, u8 *tag, const u8 **val, u32 *vlen,
                     const u8 **tlv, u32 *tlv_len) {
    if (d->n < 2) return false;
    const u8 *start = d->p;
    u8 t = d->p[0];
    u32 lb = d->p[1];
    u32 hdr = 2, len;
    if (lb < 0x80) len = lb;
    else if (lb == 0x81) { if (d->n < 3) return false; len = d->p[2]; hdr = 3; }
    else if (lb == 0x82) { if (d->n < 4) return false; len = ((u32)d->p[2] << 8) | d->p[3]; hdr = 4; }
    else return false;
    if (hdr + len > d->n) return false;
    *tag = t; *val = d->p + hdr; *vlen = len;
    *tlv = start; *tlv_len = hdr + len;
    d->p += hdr + len; d->n -= hdr + len;
    return true;
}

static bool oid_eq(const u8 *v, u32 n, const u8 *oid, u32 olen) {
    if (n != olen) return false;
    for (u32 i = 0; i < n; i++) if (v[i] != oid[i]) return false;
    return true;
}
static const u8 OID_RSA_ENC[9]  = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01 };
static const u8 OID_SHA256_RSA[9] = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0B };
static const u8 OID_SHA384_RSA[9] = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0C };
static const u8 OID_SHA512_RSA[9] = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0D };
/* EC OIDs (1.2.840.10045 arc); byte forms cross-checked against
 * openssl-generated certificates in tools/test_x509ec_host.sh. */
static const u8 OID_EC_PUBKEY[7]    = { 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01 };             /* id-ecPublicKey 1.2.840.10045.2.1 */
static const u8 OID_P256[8]         = { 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07 };       /* prime256v1 1.2.840.10045.3.1.7 */
static const u8 OID_P384[5]         = { 0x2B, 0x81, 0x04, 0x00, 0x22 };                         /* secp384r1 1.3.132.0.34 (O213) */
static const u8 OID_ECDSA_SHA256[8] = { 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x02 };       /* ecdsa-with-SHA256 1.2.840.10045.4.3.2 */
static const u8 OID_ECDSA_SHA384[8] = { 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x03 };       /* ecdsa-with-SHA384 1.2.840.10045.4.3.3 */
/* O164: RSASSA-PSS and the hash algorithm OIDs used inside its
 * parameters (RFC 8017 appendix A.2.3). */
static const u8 OID_RSASSA_PSS[9] = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0A };    /* id-RSASSA-PSS 1.2.840.113549.1.1.10 */
static const u8 OID_SHA256[9]     = { 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01 };    /* id-sha256 2.16.840.1.101.3.4.2.1 */
static const u8 OID_SHA384[9]     = { 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02 };    /* id-sha384 2.16.840.1.101.3.4.2.2 */
static const u8 OID_MGF1[9]       = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x08 };    /* id-mgf1 1.2.840.113549.1.1.8 */
static const u8 OID_CN[3] = { 0x55, 0x04, 0x03 };
static const u8 OID_SAN[3] = { 0x55, 0x1D, 0x11 };
static const u8 OID_BC[3] = { 0x55, 0x1D, 0x13 };   /* basicConstraints 2.5.29.19 */

/* O164: parse an RSASSA-PSS AlgorithmIdentifier's parameters
 * (der_t positioned just past the algorithm OID inside the params
 * SEQUENCE content):
 *   RSASSA-PSS-params ::= SEQUENCE {
 *     hashAlgorithm      [0] AlgorithmIdentifier DEFAULT sha1,
 *     maskGenAlgorithm   [1] AlgorithmIdentifier DEFAULT mgf1SHA1,
 *     saltLength         [2] INTEGER DEFAULT 20,
 *     trailerField       [3] INTEGER DEFAULT 1 }
 * Fills c->pss_salt_len / c->pss_mgf_hash and returns the digest
 * code (256 or 384), or 0 when the parameters use anything outside
 * the supported set (other hash, non-MGF1 mask, trailer != 1).
 * Absent parameters entirely -> RFC defaults (SHA-1), also 0. */
static int pss_params_parse(x509_cert_t *c, der_t *params) {
    int hash = 256, mgf_hash = 256;              /* overwritten below; defaults only if fields absent AND hash were sha256 — they are not, see absent handling */
    int salt = -1;
    bool saw_hash = false;
    c->pss_salt_len = -1; c->pss_mgf_hash = 0;
    if (!params) return 0;                       /* absent = SHA-1/MGF1-SHA1 defaults: unsupported */
    u8 tag; const u8 *val, *tlv; u32 vlen, tlv_len;
    while (der_next(params, &tag, &val, &vlen, &tlv, &tlv_len)) {
        if (tag < 0xA0 || tag > 0xA3) return 0;
        der_t inner = { val, vlen };
        if (tag == 0xA0 || tag == 0xA1) {        /* AlgorithmIdentifier SEQUENCE */
            u8 t2; const u8 *v2, *tl2; u32 vl2, tll2;
            if (!der_next(&inner, &t2, &v2, &vl2, &tl2, &tll2) || t2 != 0x30) return 0;
            der_t ai = { v2, vl2 };
            if (!der_next(&ai, &t2, &v2, &vl2, &tl2, &tll2) || t2 != 0x06) return 0;
            if (tag == 0xA0) {
                saw_hash = true;
                if (oid_eq(v2, vl2, OID_SHA256, 9)) hash = 256;
                else if (oid_eq(v2, vl2, OID_SHA384, 9)) hash = 384;
                else return 0;
            } else {
                if (!oid_eq(v2, vl2, OID_MGF1, 9)) return 0;
                /* MGF1 parameter: the hash AlgorithmIdentifier */
                if (!der_next(&ai, &t2, &v2, &vl2, &tl2, &tll2) || t2 != 0x30) return 0;
                der_t mh = { v2, vl2 };
                if (!der_next(&mh, &t2, &v2, &vl2, &tl2, &tll2) || t2 != 0x06) return 0;
                if (oid_eq(v2, vl2, OID_SHA256, 9)) mgf_hash = 256;
                else if (oid_eq(v2, vl2, OID_SHA384, 9)) mgf_hash = 384;
                else return 0;
            }
        } else {                                 /* INTEGER fields */
            u8 t2; const u8 *v2, *tl2; u32 vl2, tll2;
            if (!der_next(&inner, &t2, &v2, &vl2, &tl2, &tll2) || t2 != 0x02 || vl2 == 0 || vl2 > 2) return 0;
            u32 x = 0;
            for (u32 i = 0; i < vl2; i++) x = (x << 8) | v2[i];
            if (tag == 0xA2) salt = (int)x;
            else if (x != 1) return 0;           /* trailerField must be 1 */
        }
    }
    if (!saw_hash) return 0;                     /* default hash is SHA-1: unsupported */
    if (salt < 0) salt = 20;                     /* RFC default when [2] absent */
    c->pss_salt_len = salt;
    c->pss_mgf_hash = mgf_hash;
    return hash;
}

/* ---------- time ---------- */
static long long days_from_civil(long long y, u32 m, u32 d) {
    y -= m <= 2;
    long long era = (y >= 0 ? y : y - 399) / 400;
    u32 yoe = (u32)(y - era * 400);
    u32 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    u32 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097LL + (long long)doe - 719468;
}
static bool digits(const u8 *p, u32 n, u32 *v) {
    u32 r = 0;
    for (u32 i = 0; i < n; i++) {
        if (p[i] < '0' || p[i] > '9') return false;
        r = r * 10 + (u32)(p[i] - '0');
    }
    *v = r;
    return true;
}
bool x509_parse_time(u8 tag, const u8 *v, u32 n, u64 *epoch) {
    u32 Y, M, D, h, mi, s;
    if (tag == 0x17) {          /* UTCTime YYMMDDHHMMSSZ */
        if (n < 13 || v[12] != 'Z') return false;
        u32 yy;
        if (!digits(v, 2, &yy) || !digits(v + 2, 2, &M) || !digits(v + 4, 2, &D) ||
            !digits(v + 6, 2, &h) || !digits(v + 8, 2, &mi) || !digits(v + 10, 2, &s)) return false;
        Y = yy >= 50 ? 1900 + yy : 2000 + yy;
    } else if (tag == 0x18) {   /* GeneralizedTime YYYYMMDDHHMMSSZ */
        if (n < 15 || v[14] != 'Z') return false;
        if (!digits(v, 4, &Y) || !digits(v + 4, 2, &M) || !digits(v + 6, 2, &D) ||
            !digits(v + 8, 2, &h) || !digits(v + 10, 2, &mi) || !digits(v + 12, 2, &s)) return false;
    } else return false;
    if (M < 1 || M > 12 || D < 1 || D > 31 || h > 23 || mi > 59 || s > 60) return false;
    long long e = days_from_civil((long long)Y, M, D) * 86400 + (long long)h * 3600 + (long long)mi * 60 + (long long)s;
    if (e < 0) return false;
    *epoch = (u64)e;
    return true;
}

/* ---------- names ---------- */
static void extract_cn(x509_cert_t *c, const u8 *name, u32 name_len) {
    c->cn[0] = 0;
    der_t d = { name, name_len };
    u8 tag; const u8 *val, *tlv; u32 vlen, tlv_len;
    if (!der_next(&d, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return;
    der_t seq = { val, vlen };
    while (der_next(&seq, &tag, &val, &vlen, &tlv, &tlv_len)) {
        if (tag != 0x31) return;                     /* SET */
        der_t set = { val, vlen };
        u8 t2; const u8 *v2, *tl2; u32 vl2, tll2;
        if (!der_next(&set, &t2, &v2, &vl2, &tl2, &tll2) || t2 != 0x30) continue;
        der_t atv = { v2, vl2 };
        u8 t3; const u8 *v3, *tl3; u32 vl3, tll3;
        if (!der_next(&atv, &t3, &v3, &vl3, &tl3, &tll3) || t3 != 0x06) continue;
        if (!oid_eq(v3, vl3, OID_CN, 3)) continue;
        if (!der_next(&atv, &t3, &v3, &vl3, &tl3, &tll3)) return;
        if (t3 == 0x13 || t3 == 0x0C || t3 == 0x14 || t3 == 0x16) {   /* printable/utf8/teletex/ia5 */
            u32 n = vl3 < 63 ? vl3 : 63;
            for (u32 i = 0; i < n; i++) c->cn[i] = (char)v3[i];
            c->cn[n] = 0;
            return;
        }
    }
}

static void parse_san(x509_cert_t *c, const u8 *val, u32 len) {
    /* value is the DER of GeneralNames (a SEQUENCE) */
    der_t d = { val, len };
    u8 tag; const u8 *v, *tlv; u32 vl, tll;
    if (!der_next(&d, &tag, &v, &vl, &tlv, &tll) || tag != 0x30) return;
    der_t seq = { v, vl };
    while (der_next(&seq, &tag, &v, &vl, &tlv, &tll)) {
        if (tag == 0x82 && c->san_count < X509_MAX_SAN) {   /* dNSName [2] IA5String */
            u32 n = vl < 63 ? vl : 63;
            char *dst = c->san[c->san_count];
            for (u32 i = 0; i < n; i++) dst[i] = (char)v[i];
            dst[n] = 0;
            c->san_count++;
        } else if (tag == 0x87 && vl == 4 && c->san_count < X509_MAX_SAN) {   /* iPAddress [7] */
            char *dst = c->san[c->san_count];
            u32 m = 0;
            for (int o = 0; o < 4; o++) {
                u32 x = v[o];
                if (o) dst[m++] = '.';
                if (x >= 100) dst[m++] = (char)('0' + x / 100);
                if (x >= 10) dst[m++] = (char)('0' + (x / 10) % 10);
                dst[m++] = (char)('0' + x % 10);
            }
            dst[m] = 0;
            c->san_count++;
        }
    }
}

/* O166: BasicConstraints value (the OCTET STRING wraps
 * SEQUENCE { BOOLEAN cA DEFAULT FALSE, INTEGER pathLen OPTIONAL }).
 * Only the cA flag is extracted; an absent extension or an empty
 * SEQUENCE leaves is_ca == 0, matching the DER default. */
static void parse_bc(x509_cert_t *c, const u8 *val, u32 len) {
    der_t d = { val, len };
    u8 tag; const u8 *v, *tlv; u32 vl, tll;
    if (!der_next(&d, &tag, &v, &vl, &tlv, &tll) || tag != 0x30) return;
    der_t seq = { v, vl };
    if (der_next(&seq, &tag, &v, &vl, &tlv, &tll) && tag == 0x01 && vl == 1)
        c->is_ca = v[0] ? 1 : 0;
}

/* ---------- certificate ---------- */
bool x509_parse(x509_cert_t *c, const u8 *der, u32 len) {
    for (u32 i = 0; i < sizeof(*c); i++) ((u8 *)c)[i] = 0;
    c->raw = der; c->raw_len = len;
    der_t d = { der, len };
    u8 tag; const u8 *val, *tlv; u32 vlen, tlv_len;
    if (!der_next(&d, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    if (d.n != 0) return false;   /* trailing garbage */
    der_t cert = { val, vlen };
    /* TBSCertificate */
    const u8 *tbs_tlv; u32 tbs_tlv_len;
    if (!der_next(&cert, &tag, &val, &vlen, &tbs_tlv, &tbs_tlv_len) || tag != 0x30) return false;
    c->tbs = tbs_tlv; c->tbs_len = tbs_tlv_len;
    der_t t = { val, vlen };
    /* [0] version */
    if (!der_next(&t, &tag, &val, &vlen, &tlv, &tlv_len)) return false;
    if (tag == 0xA0) {
        if (!der_next(&t, &tag, &val, &vlen, &tlv, &tlv_len)) return false;
    }
    /* serialNumber INTEGER (tag already in hand) */
    if (tag != 0x02) return false;
    /* O213 Fix F: copy the serial into the struct — `val` borrows from
     * the handshake buffer, which t13_hs_next() compacts after the
     * Certificate message, so the pointer dangles by the post-flight
     * OCSP check (round-4: guest read E9 9F B8, not in any cert). */
    if (vlen > sizeof(c->serial_buf)) return false;   /* RFC 5280: max 20 octets */
    for (u32 i = 0; i < vlen; i++) c->serial_buf[i] = val[i];
    c->serial = c->serial_buf; c->serial_len = vlen;   /* O213: OCSP certID matching */
    /* signature AlgorithmIdentifier */
    if (!der_next(&t, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    {
        der_t a = { val, vlen };
        u8 at; const u8 *av, *atl; u32 avl, atll;
        if (!der_next(&a, &at, &av, &avl, &atl, &atll) || at != 0x06) return false;
        if (oid_eq(av, avl, OID_SHA256_RSA, 9)) c->sig_alg = X509_SIG_RSA_SHA256;
        else if (oid_eq(av, avl, OID_SHA384_RSA, 9)) c->sig_alg = X509_SIG_RSA_SHA384;
        else if (oid_eq(av, avl, OID_SHA512_RSA, 9)) c->sig_alg = X509_SIG_RSA_SHA512;
        else if (oid_eq(av, avl, OID_ECDSA_SHA256, 8)) c->sig_alg = X509_SIG_ECDSA_SHA256;
        else if (oid_eq(av, avl, OID_ECDSA_SHA384, 8)) c->sig_alg = X509_SIG_ECDSA_SHA384;
        else if (oid_eq(av, avl, OID_RSASSA_PSS, 9)) {
            /* O164: parameters SEQUENCE follows the OID (or is
             * absent). pss_params_parse fills salt/mgf and yields
             * the digest code, 0 = unsupported parameter set. */
            der_t *pp = 0; der_t pstore;
            u8 pt; const u8 *pv, *ptl; u32 pvl, ptll;
            if (der_next(&a, &pt, &pv, &pvl, &ptl, &ptll) && pt == 0x30) {
                pstore.p = pv; pstore.n = pvl; pp = &pstore;
            }
            int h = pss_params_parse(c, pp);
            c->sig_alg = h == 256 ? X509_SIG_PSS_SHA256 :
                         h == 384 ? X509_SIG_PSS_SHA384 : 0;
        }
        else c->sig_alg = 0;
    }
    /* issuer Name (keep the whole TLV) */
    if (!der_next(&t, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    c->issuer = tlv; c->issuer_len = tlv_len;
    /* validity */
    if (!der_next(&t, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    {
        der_t vd = { val, vlen };
        u8 vt; const u8 *vv, *vtl; u32 vvl, vtll;
        if (!der_next(&vd, &vt, &vv, &vvl, &vtl, &vtll)) return false;
        if (!x509_parse_time(vt, vv, vvl, &c->not_before)) return false;
        if (!der_next(&vd, &vt, &vv, &vvl, &vtl, &vtll)) return false;
        if (!x509_parse_time(vt, vv, vvl, &c->not_after)) return false;
    }
    /* subject Name */
    if (!der_next(&t, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    c->subject = tlv; c->subject_len = tlv_len;
    extract_cn(c, tlv, tlv_len);
    /* subjectPublicKeyInfo */
    if (!der_next(&t, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    {
        der_t spki = { val, vlen };
        u8 st; const u8 *sv, *stl; u32 svl, stll;
        if (!der_next(&spki, &st, &sv, &svl, &stl, &stll) || st != 0x30) return false;
        der_t alg = { sv, svl };
        u8 at; const u8 *av, *atl; u32 avl, atll;
        if (!der_next(&alg, &at, &av, &avl, &atl, &atll) || at != 0x06) return false;
        if (oid_eq(av, avl, OID_RSA_ENC, 9)) {
            if (!der_next(&spki, &st, &sv, &svl, &stl, &stll) || st != 0x03 || svl < 1 || sv[0] != 0) return false;
            c->spki_pub = sv + 1; c->spki_pub_len = svl - 1;   /* O213: OCSP byKey */
            /* BIT STRING payload: SEQUENCE { INTEGER n, INTEGER e } */
            der_t bits = { sv + 1, svl - 1 };
            u8 bt; const u8 *bv, *btl; u32 bvl, btll;
            if (!der_next(&bits, &bt, &bv, &bvl, &btl, &btll) || bt != 0x30) return false;
            der_t rsaseq = { bv, bvl };
            const u8 *nv, *ntl; u32 nvl, ntll;
            if (!der_next(&rsaseq, &bt, &nv, &nvl, &ntl, &ntll) || bt != 0x02) return false;
            const u8 *ev, *etl; u32 evl, etll;
            if (!der_next(&rsaseq, &bt, &ev, &evl, &etl, &etll) || bt != 0x02) return false;
            u32 e = 0;
            for (u32 i = 0; i < evl && i < 4; i++) e = (e << 8) | ev[i];
            if (!rsa_pub_init(&c->pub, nv, nvl, e)) return false;
            c->key_alg = X509_KEY_RSA;
        } else if (oid_eq(av, avl, OID_EC_PUBKEY, 7)) {
            /* parameters: the curve OID. prime256v1 and (O213)
             * secp384r1 are supported; any other curve (or absent
             * parameters) leaves key_alg == X509_KEY_NONE — the
             * certificate still parses, its key is simply unusable. */
            bool p256 = false, p384 = false;
            u8 pt; const u8 *pv, *ptl; u32 pvl, ptll;
            if (der_next(&alg, &pt, &pv, &pvl, &ptl, &ptll) && pt == 0x06) {
                if (oid_eq(pv, pvl, OID_P256, 8)) p256 = true;
                else if (oid_eq(pv, pvl, OID_P384, 5)) p384 = true;
            }
            if (!der_next(&spki, &st, &sv, &svl, &stl, &stll) || st != 0x03 || svl < 1 || sv[0] != 0) return false;
            c->spki_pub = sv + 1; c->spki_pub_len = svl - 1;   /* O213: OCSP byKey */
            if (p256) {
                /* subjectPublicKey: uncompressed point 0x04||X||Y */
                if (svl != 1 + 65 || sv[1] != 0x04) return false;
                for (u32 i = 0; i < 32; i++) { c->ec_x[i] = sv[2 + i]; c->ec_y[i] = sv[34 + i]; }
                if (!ec_p256_point_on_curve(c->ec_x, c->ec_y)) return false;
                c->key_alg = X509_KEY_EC_P256;
            } else if (p384) {
                /* subjectPublicKey: uncompressed point 0x04||X||Y (97 bytes) */
                if (svl != 1 + 97 || sv[1] != 0x04) return false;
                for (u32 i = 0; i < 48; i++) { c->ec_x[i] = sv[2 + i]; c->ec_y[i] = sv[50 + i]; }
                if (!ec_p384_point_on_curve(c->ec_x, c->ec_y)) return false;
                c->key_alg = X509_KEY_EC_P384;
            }
        } else return false;   /* unknown SPKI algorithm */
    }
    /* optional fields/extensions: scan the rest of the TBS for [3] */
    while (der_next(&t, &tag, &val, &vlen, &tlv, &tlv_len)) {
        if (tag != 0xA3) continue;
        der_t ex = { val, vlen };
        u8 et; const u8 *ev, *etl; u32 evl, etll;
        if (!der_next(&ex, &et, &ev, &evl, &etl, &etll) || et != 0x30) continue;
        der_t seq = { ev, evl };
        while (der_next(&seq, &et, &ev, &evl, &etl, &etll)) {
            if (et != 0x30) break;
            der_t ext = { ev, evl };
            u8 xt; const u8 *xv, *xtl; u32 xvl, xtll;
            if (!der_next(&ext, &xt, &xv, &xvl, &xtl, &xtll) || xt != 0x06) continue;
            bool is_san = oid_eq(xv, xvl, OID_SAN, 3);
            bool is_bc = oid_eq(xv, xvl, OID_BC, 3);
            /* skip optional critical BOOLEAN, then the value OCTET STRING */
            if (!der_next(&ext, &xt, &xv, &xvl, &xtl, &xtll)) continue;
            if (xt == 0x01) { if (!der_next(&ext, &xt, &xv, &xvl, &xtl, &xtll)) continue; }
            if (is_san && xt == 0x04) parse_san(c, xv, xvl);
            if (is_bc && xt == 0x04) parse_bc(c, xv, xvl);
        }
    }
    /* outer signatureAlgorithm + signatureValue */
    if (!der_next(&cert, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    if (!der_next(&cert, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x03 || vlen < 1 || val[0] != 0) return false;
    c->sig = val + 1; c->sig_len = vlen - 1;
    return c->sig_alg != 0;
}

bool x509_verify_sig(const x509_cert_t *c, const rsa_pub_t *issuer_pub) {
    u8 dgst[64];
    if (c->sig_alg == 256) {
        sha256_ctx s; sha256_init(&s); sha256_update(&s, c->tbs, c->tbs_len); sha256_final(&s, dgst);
    } else if (c->sig_alg == 384) {
        sha384_ctx s; sha384_init(&s); sha384_update(&s, c->tbs, c->tbs_len); sha384_final(&s, dgst);
    } else if (c->sig_alg == 512) {
        sha512_ctx s; sha512_init(&s); sha512_update(&s, c->tbs, c->tbs_len); sha512_final(&s, dgst);
    } else return false;
    return rsa_pkcs1_verify(issuer_pub, c->sig_alg, dgst, c->sig, c->sig_len);
}

static bool ecdsa_sig_decode_n(const u8 *sig, u32 sig_len, u8 *r, u8 *s, u32 nbytes) {
    der_t d = { sig, sig_len };
    u8 tag; const u8 *val, *tlv; u32 vlen, tlv_len;
    if (!der_next(&d, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    if (d.n != 0) return false;   /* trailing garbage */
    der_t seq = { val, vlen };
    const u8 *iv[2]; u32 il[2];
    for (int i = 0; i < 2; i++) {
        if (!der_next(&seq, &tag, &iv[i], &il[i], &tlv, &tlv_len) || tag != 0x02) return false;
    }
    if (seq.n != 0) return false;
    u8 *out[2] = { r, s };
    for (int i = 0; i < 2; i++) {
        const u8 *p = iv[i]; u32 n = il[i];
        while (n > 0 && p[0] == 0) { p++; n--; }   /* drop sign pad / leading zeros */
        if (n > nbytes) return false;             /* magnitude wider than the curve order field */
        for (u32 j = 0; j < nbytes; j++) out[i][j] = 0;
        for (u32 j = 0; j < n; j++) out[i][nbytes - n + j] = p[j];
    }
    return true;
}

bool x509_ecdsa_sig_decode(const u8 *sig, u32 sig_len, u8 r[32], u8 s[32]) {
    return ecdsa_sig_decode_n(sig, sig_len, r, s, 32);
}

bool x509_ecdsa_sig_decode48(const u8 *sig, u32 sig_len, u8 r[48], u8 s[48]) {
    return ecdsa_sig_decode_n(sig, sig_len, r, s, 48);
}

bool x509_verify_sig_cert(const x509_cert_t *c, const x509_cert_t *issuer) {
    if (c->sig_alg == X509_SIG_RSA_SHA256 || c->sig_alg == X509_SIG_RSA_SHA384 ||
        c->sig_alg == X509_SIG_RSA_SHA512) {
        if (issuer->key_alg != X509_KEY_RSA) return false;
        return x509_verify_sig(c, &issuer->pub);
    }
    if (c->sig_alg == X509_SIG_PSS_SHA256 || c->sig_alg == X509_SIG_PSS_SHA384) {
        /* O164: RSASSA-PSS certificate signature. Only the matching
         * construction is supported: MGF1 hash == message hash and
         * the salt length from the certificate's parameters. */
        if (issuer->key_alg != X509_KEY_RSA) return false;
        int alg = c->sig_alg == X509_SIG_PSS_SHA256 ? 256 : 384;
        if (c->pss_mgf_hash != alg) return false;
        u8 dgst[48];
        if (alg == 256) {
            sha256_ctx h; sha256_init(&h); sha256_update(&h, c->tbs, c->tbs_len); sha256_final(&h, dgst);
        } else {
            sha384_ctx h; sha384_init(&h); sha384_update(&h, c->tbs, c->tbs_len); sha384_final(&h, dgst);
        }
        return rsa_pss_verify(&issuer->pub, alg, c->pss_salt_len, dgst, c->sig, c->sig_len);
    }
    if (c->sig_alg == X509_SIG_ECDSA_SHA256 || c->sig_alg == X509_SIG_ECDSA_SHA384) {
        if (issuer->key_alg == X509_KEY_EC_P256) {
            u8 r[32], s[32];
            if (!x509_ecdsa_sig_decode(c->sig, c->sig_len, r, s)) return false;
            u8 dgst[48];
            if (c->sig_alg == X509_SIG_ECDSA_SHA256) {
                sha256_ctx h; sha256_init(&h); sha256_update(&h, c->tbs, c->tbs_len); sha256_final(&h, dgst);
            } else {
                sha384_ctx h; sha384_init(&h); sha384_update(&h, c->tbs, c->tbs_len); sha384_final(&h, dgst);
            }
            /* ec_p256_ecdsa_verify consumes exactly 32 digest bytes: for
             * SHA-384 that is the leftmost 32 bytes of the hash, which is
             * precisely the FIPS 186-4 truncation rule for a 256-bit curve. */
            return ec_p256_ecdsa_verify(issuer->ec_x, issuer->ec_y, dgst, r, s);
        }
        if (issuer->key_alg == X509_KEY_EC_P384) {
            /* O213: a P-384 issuer only verifies ecdsa-with-SHA384
             * (full 48-byte digest); SHA-256 with a 384-bit curve
             * is unsupported by this implementation. */
            if (c->sig_alg != X509_SIG_ECDSA_SHA384) return false;
            u8 r[48], s[48];
            if (!x509_ecdsa_sig_decode48(c->sig, c->sig_len, r, s)) return false;
            u8 dgst[48];
            sha384_ctx h; sha384_init(&h); sha384_update(&h, c->tbs, c->tbs_len); sha384_final(&h, dgst);
            return ec_p384_ecdsa_verify(issuer->ec_x, issuer->ec_y, dgst, r, s);
        }
        return false;
    }
    return false;
}

static bool name_eq(const u8 *a, u32 alen, const u8 *b, u32 blen) {
    if (alen != blen) return false;
    for (u32 i = 0; i < alen; i++) if (a[i] != b[i]) return false;
    return true;
}
bool x509_issued_by(const x509_cert_t *c, const x509_cert_t *issuer) {
    return name_eq(c->issuer, c->issuer_len, issuer->subject, issuer->subject_len);
}
bool x509_store_anchor(const x509_cert_t *top, const u8 *store, u32 store_len,
                       x509_cert_t *anchor_out) {
    u32 off = 0;
    while (off + 3 <= store_len) {
        u32 cl = ((u32)store[off] << 16) | ((u32)store[off + 1] << 8) | store[off + 2];
        off += 3;
        if (cl == 0 || cl > store_len - off) return false;   /* corrupt framing: fail closed */
        if (x509_parse(anchor_out, store + off, cl) &&
            anchor_out->is_ca &&
            x509_issued_by(top, anchor_out) &&
            x509_verify_sig_cert(top, anchor_out))
            return true;
        off += cl;
    }
    return false;
}
bool x509_is_self_signed(const x509_cert_t *c) {
    return name_eq(c->issuer, c->issuer_len, c->subject, c->subject_len) &&
           x509_verify_sig_cert(c, c);
}
bool x509_valid_at(const x509_cert_t *c, u64 now) {
    return now >= c->not_before && now <= c->not_after;
}

static bool host_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
        a++; b++;
    }
    return *a == *b;
}
static bool one_match(const char *pat, const char *host) {
    if (pat[0] == '*' && pat[1] == '.') {
        /* "*.example.com" matches exactly one left-most label */
        const char *suffix = pat + 1;   /* ".example.com" */
        u32 hl = 0; while (host[hl]) hl++;
        u32 sl = 0; while (suffix[sl]) sl++;
        if (hl <= sl) return false;
        const char *tail = host + (hl - sl);
        if (!host_eq_ci(tail, suffix)) return false;
        /* the matched label must contain no dot */
        for (u32 i = 0; i < hl - sl; i++) if (host[i] == '.') return false;
        return true;
    }
    return host_eq_ci(pat, host);
}
bool x509_host_match(const x509_cert_t *c, const char *host) {
    if (c->san_count) {
        for (u32 i = 0; i < c->san_count; i++) if (one_match(c->san[i], host)) return true;
        return false;
    }
    if (c->cn[0]) return one_match(c->cn, host);
    return false;
}

void x509_fingerprint(const x509_cert_t *c, u8 out[32]) {
    sha256_ctx s; sha256_init(&s); sha256_update(&s, c->raw, c->raw_len); sha256_final(&s, out);
}
