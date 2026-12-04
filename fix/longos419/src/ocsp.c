/* O213: OCSP stapling verification — see ocsp.h. */
#include "ocsp.h"
#include "sha1.h"
#include "sha256.h"
#include "sha512.h"
#include "ec.h"
#include "ec384.h"
#include "rsa.h"
#include "rtc.h"

/* ---------- minimal DER walker (mirrors x509.c's der_next) ---------- */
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
/* INTEGER equality ignoring leading zero bytes (DER sign pads). */
static bool int_eq(const u8 *a, u32 alen, const u8 *b, u32 blen) {
    while (alen > 0 && a[0] == 0) { a++; alen--; }
    while (blen > 0 && b[0] == 0) { b++; blen--; }
    if (alen != blen) return false;
    for (u32 i = 0; i < alen; i++) if (a[i] != b[i]) return false;
    return true;
}

static const u8 OID_OCSP_BASIC[9] = { 0x2B, 0x06, 0x01, 0x05, 0x05, 0x07, 0x30, 0x01, 0x01 }; /* id-pkix-ocsp-basic 1.3.6.1.5.5.7.48.1.1 */
static const u8 OID_SHA1[5]       = { 0x2B, 0x0E, 0x03, 0x02, 0x1A };                         /* 1.3.14.3.2.26 */
static const u8 OID_SHA256_RSA[9] = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0B };
static const u8 OID_SHA384_RSA[9] = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0C };
static const u8 OID_SHA512_RSA[9] = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0D };
static const u8 OID_ECDSA_SHA256[8] = { 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x02 };
static const u8 OID_ECDSA_SHA384[8] = { 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x03 };

/* Verify `sig` (BIT STRING value, unused-bits octet already
 * stripped by the caller) over `tbs`/`tbs_len` with the signer's
 * key, per `sig_alg` (an OID from the table above). */
static bool verify_sig(const u8 *sig_alg, u32 sig_alg_len,
                       const x509_cert_t *signer,
                       const u8 *tbs, u32 tbs_len,
                       const u8 *sig, u32 sig_len) {
    if (oid_eq(sig_alg, sig_alg_len, OID_SHA256_RSA, 9) ||
        oid_eq(sig_alg, sig_alg_len, OID_SHA384_RSA, 9) ||
        oid_eq(sig_alg, sig_alg_len, OID_SHA512_RSA, 9)) {
        if (signer->key_alg != X509_KEY_RSA) return false;
        int alg = oid_eq(sig_alg, sig_alg_len, OID_SHA256_RSA, 9) ? 256 :
                  oid_eq(sig_alg, sig_alg_len, OID_SHA384_RSA, 9) ? 384 : 512;
        u8 dgst[64];
        if (alg == 256) {
            sha256_ctx h; sha256_init(&h); sha256_update(&h, tbs, tbs_len); sha256_final(&h, dgst);
        } else if (alg == 384) {
            sha384_ctx h; sha384_init(&h); sha384_update(&h, tbs, tbs_len); sha384_final(&h, dgst);
        } else {
            sha512_ctx h; sha512_init(&h); sha512_update(&h, tbs, tbs_len); sha512_final(&h, dgst);
        }
        return rsa_pkcs1_verify(&signer->pub, alg, dgst, sig, sig_len);
    }
    if (oid_eq(sig_alg, sig_alg_len, OID_ECDSA_SHA256, 8) ||
        oid_eq(sig_alg, sig_alg_len, OID_ECDSA_SHA384, 8)) {
        bool sha384 = oid_eq(sig_alg, sig_alg_len, OID_ECDSA_SHA384, 8);
        if (signer->key_alg == X509_KEY_EC_P256) {
            u8 r[32], s[32];
            if (!x509_ecdsa_sig_decode(sig, sig_len, r, s)) return false;
            u8 dgst[48];
            if (sha384) {
                sha384_ctx h; sha384_init(&h); sha384_update(&h, tbs, tbs_len); sha384_final(&h, dgst);
            } else {
                sha256_ctx h; sha256_init(&h); sha256_update(&h, tbs, tbs_len); sha256_final(&h, dgst);
            }
            /* P-256 consumes the leftmost 32 digest bytes (FIPS 186-4). */
            return ec_p256_ecdsa_verify(signer->ec_x, signer->ec_y, dgst, r, s);
        }
        if (signer->key_alg == X509_KEY_EC_P384) {
            if (!sha384) return false;   /* SHA-256 by a P-384 key: unsupported */
            u8 r[48], s[48];
            if (!x509_ecdsa_sig_decode48(sig, sig_len, r, s)) return false;
            u8 dgst[48];
            sha384_ctx h; sha384_init(&h); sha384_update(&h, tbs, tbs_len); sha384_final(&h, dgst);
            return ec_p384_ecdsa_verify(signer->ec_x, signer->ec_y, dgst, r, s);
        }
        return false;
    }
    return false;   /* RSASSA-PSS and anything else: unsupported */
}

bool ocsp_verify_staple(const u8 *der, u32 len,
                        const x509_cert_t *leaf,
                        const x509_cert_t *issuer) {
    if (!der || len == 0 || !leaf || !issuer) return false;
    /* --- OCSPResponse: SEQUENCE { status INTEGER, [0] ResponseBytes } --- */
    der_t d = { der, len };
    u8 tag; const u8 *val, *tlv; u32 vlen, tlv_len;
    if (!der_next(&d, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    if (d.n != 0) return false;
    der_t resp = { val, vlen };
    if (!der_next(&resp, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x0A) return false;   /* OCSPResponseStatus is ENUMERATED, not INTEGER */
    if (vlen != 1 || val[0] != 0) return false;   /* responseStatus must be successful (0) */
    if (!der_next(&resp, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0xA0) return false;
    der_t rb = { val, vlen };
    /* --- ResponseBytes: SEQUENCE { responseType OID, response OCTET STRING } --- */
    if (!der_next(&rb, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    der_t rbs = { val, vlen };
    if (!der_next(&rbs, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x06) return false;
    if (!oid_eq(val, vlen, OID_OCSP_BASIC, 9)) return false;
    if (!der_next(&rbs, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x04) return false;
    const u8 *basic_der = val; u32 basic_len = vlen;
    /* --- BasicOCSPResponse: SEQUENCE { tbs, sigAlg, sig, [0] certs } --- */
    der_t b = { basic_der, basic_len };
    if (!der_next(&b, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    if (b.n != 0) return false;
    der_t bs = { val, vlen };
    /* tbsResponseData (keep the TLV for the signature check) */
    const u8 *tbs; u32 tbs_len;
    if (!der_next(&bs, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    tbs = tlv; tbs_len = tlv_len;
    der_t rd = { val, vlen };
    /* signatureAlgorithm */
    if (!der_next(&bs, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x30) return false;
    der_t sa = { val, vlen };
    const u8 *sig_alg; u32 sig_alg_len;
    if (!der_next(&sa, &tag, &sig_alg, &sig_alg_len, &tlv, &tlv_len) || tag != 0x06) return false;
    /* signature BIT STRING */
    if (!der_next(&bs, &tag, &val, &vlen, &tlv, &tlv_len) || tag != 0x03 || vlen < 1 || val[0] != 0) return false;
    const u8 *sig = val + 1; u32 sig_len = vlen - 1;
    /* optional [0] certs (delegated responder chain) */
    static x509_cert_t resp_cert;   /* single static: verify is synchronous */
    const x509_cert_t *signer = issuer;
    bool delegated = false;
    if (der_next(&bs, &tag, &val, &vlen, &tlv, &tlv_len)) {
        if (tag != 0xA0) return false;
        der_t cs = { val, vlen };
        const u8 *cv, *ctl; u32 cvl, ctll; u8 ct;
        if (!der_next(&cs, &ct, &cv, &cvl, &ctl, &ctll) || ct != 0x30) return false;
        der_t cl = { cv, cvl };
        const u8 *cd, *cdt; u32 cdl, cdlt; u8 cdtg;
        if (!der_next(&cl, &cdtg, &cd, &cdl, &cdt, &cdlt) || cdtg != 0x30) return false;
        if (!x509_parse(&resp_cert, cdt, cdlt)) return false;
        /* the delegated responder must chain to the issuer */
        if (!x509_issued_by(&resp_cert, issuer) ||
            !x509_verify_sig_cert(&resp_cert, issuer)) return false;
        signer = &resp_cert;
        delegated = true;
    }
    (void)delegated;
    /* --- ResponseData: [0] version?, responderID, producedAt,
     * responses SEQUENCE --- */
    u8 rt; const u8 *rv, *rtl; u32 rvl, rtll;
    if (!der_next(&rd, &rt, &rv, &rvl, &rtl, &rtll)) return false;
    if (rt == 0xA0) {   /* explicit version: skip it */
        if (!der_next(&rd, &rt, &rv, &rvl, &rtl, &rtll)) return false;
    }
    /* responderID: [1] byName (Name TLV) or [2] byKey (key hash) */
    u8 rid_tag = rt; const u8 *rid_val = rv; u32 rid_len = rvl;
    if (rid_tag == 0xA1) {
        /* byName: the responder's subject Name TLV must match */
        if (rid_len != signer->subject_len) return false;
        for (u32 i = 0; i < rid_len; i++) if (rid_val[i] != signer->subject[i]) return false;
    } else if (rid_tag == 0xA2) {
        /* byKey: [2] EXPLICIT OCTET STRING holding the SHA-1 of
         * the responder's subjectPublicKey value */
        der_t khd = { rid_val, rid_len };
        u8 kt; const u8 *kv, *ktl; u32 kvl, ktll;
        if (!der_next(&khd, &kt, &kv, &kvl, &ktl, &ktll) || kt != 0x04 || kvl != 20) return false;
        u8 kh[20];
        sha1_ctx h; sha1_init(&h); sha1_update(&h, signer->spki_pub, signer->spki_pub_len); sha1_final(&h, kh);
        for (int i = 0; i < 20; i++) if (kv[i] != kh[i]) return false;
    } else return false;
    /* producedAt GeneralizedTime (must parse; freshness is judged
     * by thisUpdate/nextUpdate below, not by producedAt) */
    {
        u64 pa;
        if (!der_next(&rd, &rt, &rv, &rvl, &rtl, &rtll) || rt != 0x18) return false;
        if (!x509_parse_time(rt, rv, rvl, &pa)) return false;
    }
    /* responses SEQUENCE OF SingleResponse */
    if (!der_next(&rd, &rt, &rv, &rvl, &rtl, &rtll) || rt != 0x30) return false;
    der_t rs = { rv, rvl };
    /* expected issuer hashes for the certID match */
    u8 name_hash[20], key_hash[20];
    {
        sha1_ctx h; sha1_init(&h); sha1_update(&h, issuer->subject, issuer->subject_len); sha1_final(&h, name_hash);
        sha1_init(&h); sha1_update(&h, issuer->spki_pub, issuer->spki_pub_len); sha1_final(&h, key_hash);
    }
    bool found = false;
    u64 now = rtc_epoch_now();
    while (der_next(&rs, &rt, &rv, &rvl, &rtl, &rtll)) {
        if (rt != 0x30) return false;
        der_t sr = { rv, rvl };
        u8 st; const u8 *sv, *stl; u32 svl, stll;
        /* certID SEQUENCE */
        if (!der_next(&sr, &st, &sv, &svl, &stl, &stll) || st != 0x30) return false;
        der_t cid = { sv, svl };
        /* hashAlgorithm (must be SHA-1) */
        if (!der_next(&cid, &st, &sv, &svl, &stl, &stll) || st != 0x30) return false;
        der_t ha = { sv, svl };
        if (!der_next(&ha, &st, &sv, &svl, &stl, &stll) || st != 0x06) return false;
        if (!oid_eq(sv, svl, OID_SHA1, 5)) return false;
        /* issuerNameHash / issuerKeyHash / serialNumber */
        if (!der_next(&cid, &st, &sv, &svl, &stl, &stll) || st != 0x04 || svl != 20) return false;
        bool name_ok = true;
        for (int i = 0; i < 20; i++) if (sv[i] != name_hash[i]) name_ok = false;
        if (!der_next(&cid, &st, &sv, &svl, &stl, &stll) || st != 0x04 || svl != 20) return false;
        bool key_ok = true;
        for (int i = 0; i < 20; i++) if (sv[i] != key_hash[i]) key_ok = false;
        if (!der_next(&cid, &st, &sv, &svl, &stl, &stll) || st != 0x02) return false;
        bool serial_ok = int_eq(sv, svl, leaf->serial, leaf->serial_len);
        if (!name_ok || !key_ok || !serial_ok) continue;   /* not our cert: keep looking */
        /* certStatus: [0] good only */
        if (!der_next(&sr, &st, &sv, &svl, &stl, &stll)) return false;
        if (st != 0x80) return false;   /* [1] revoked / [2] unknown */
        /* thisUpdate (GeneralizedTime) + nextUpdate [0] (required) */
        u64 this_up, next_up;
        if (!der_next(&sr, &st, &sv, &svl, &stl, &stll) || st != 0x18) return false;
        if (!x509_parse_time(st, sv, svl, &this_up)) return false;
        if (!der_next(&sr, &st, &sv, &svl, &stl, &stll) || st != 0xA0) return false;
        der_t nu = { sv, svl };
        if (!der_next(&nu, &st, &sv, &svl, &stl, &stll) || st != 0x18) return false;
        if (!x509_parse_time(st, sv, svl, &next_up)) return false;
        if (now < this_up || now > next_up) return false;
        found = true;
        break;
    }
    if (!found) return false;
    /* --- signature over tbsResponseData with the signer's key --- */
    return verify_sig(sig_alg, sig_alg_len, signer, tbs, tbs_len, sig, sig_len);
}
