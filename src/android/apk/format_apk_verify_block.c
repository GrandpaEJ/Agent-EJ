/* APK Signing Block parsing and v2 / v3 / v3.1 verification.
 * RSA PKCS#1 v1.5 SHA-256 (0x0103) and SHA-512 (0x0104) only. */
#define APK_VERIFY_INTERNAL
#include "apk_verify.h"
#include <stdio.h>
#include <string.h>
#define V2_ID  0x7109871au
#define V3_ID  0xf05368c0u
#define V31_ID 0x1b93ad61u
typedef struct {
    uint32_t id;
    const uint8_t *val;
    size_t len;
} av_record;
static uint32_t r32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t r64(const uint8_t *p) {
    return r32(p) | (uint64_t)r32(p + 4) << 32;
}
static int lp(const uint8_t **p, const uint8_t *end, const uint8_t **out, size_t *n) {
    if ((size_t)(end - *p) < 4) return -1;
    uint32_t l = r32(*p);
    *p += 4;
    if (l > (size_t)(end - *p)) return -1;
    *out = *p;
    *n = l;
    *p += l;
    return 0;
}
static void fail(apk_verify_result *out, const char *msg) {
    if (!out->error[0]) snprintf(out->error, sizeof(out->error), "%s", msg);
}
static int next_record(const uint8_t **p, const uint8_t *end, av_record *r) {
    const uint8_t *rec, *rp;
    size_t n;
    if (lp(p, end, &rec, &n) != 0 || n < 4) return -1;
    rp = rec + 4;
    r->id = r32(rec);
    if (lp(&rp, rec + n, &r->val, &r->len) != 0 || rp != rec + n) return -1;
    return 0;
}
static void set_hex(uint8_t *dig, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hx[dig[i] >> 4];
        out[i * 2 + 1] = hx[dig[i] & 15];
    }
    out[64] = '\0';
}
/* Pick the strongest supported algorithm present in both ordered lists and
 * require the lists to be identical, as the v2/v3 specs mandate. */
static int select_algo(const uint8_t *dgs, size_t dlen, const uint8_t *sgs, size_t slen,
                       av_record *dig, av_record *sig, int *hash) {
    const uint8_t *dp = dgs, *de = dgs + dlen, *sp = sgs, *se = sgs + slen;
    av_record d = {0}, s = {0};
    int best = 0;
    while (dp < de || sp < se) {
        if (dp >= de || sp >= se) return -1;
        if (next_record(&dp, de, &d) != 0 || next_record(&sp, se, &s) != 0) return -1;
        if (d.id != s.id) return -1;
        if (d.id == 0x0104u) {
            best = 2; *dig = d; *sig = s;
        } else if (d.id == 0x0103u && best != 2) {
            best = 1; *dig = d; *sig = s;
        }
    }
    if (!best) return -1;
    *hash = best == 2;
    return 0;
}
static int verify_lists(const uint8_t *dgs, size_t dlen, const uint8_t *sgs, size_t slen,
                        const uint8_t *sd, size_t sdlen, const uint8_t *pubkey, size_t pklen,
                        const av_cert *cert, const uint8_t *data, size_t size,
                        const av_zip *z, apk_verify_result *out) {
    av_record dv = {0}, sv = {0};
    int hash = 0;
    if (select_algo(dgs, dlen, sgs, slen, &dv, &sv, &hash) != 0) {
        fail(out, "no supported signature algorithm (RSA PKCS#1 SHA-256/512)");
        return 0;
    }
    if (pklen != cert->spki_len || memcmp(pubkey, cert->spki, pklen) != 0) {
        fail(out, "signer public key does not match certificate SPKI");
        return 0;
    }
    if (dv.len != (hash ? 64u : 32u)) {
        fail(out, "bad APK digest length");
        return 0;
    }
    uint8_t actual[64];
    size_t alen = 0;
    if (av_apk_digest(data, size, z->block_start, z->cd_off, z->cd_size, z->eocd_off,
                      hash, actual, &alen) != 0 || alen != dv.len) {
        fail(out, "could not compute APK content digest");
        return 0;
    }
    if (memcmp(actual, dv.val, dv.len) != 0) {
        fail(out, "APK content digest mismatch (file modified)");
        return 0;
    }
    uint8_t sd_digest[64];
    if (hash) av_sha512(sd, sdlen, sd_digest);
    else sha256(sd, sdlen, sd_digest);
    int rc = rsa_verify_digestinfo(&cert->key, sv.val, sv.len, sd_digest,
                                   hash ? 64 : 32, !hash);
    if (rc != 1) {
        fail(out, rc < 0 ? "unsupported RSA verification" : "bad signature over signed data");
        return 0;
    }
    return 1;
}
static int cert_chain(const uint8_t *p, const uint8_t *end, const uint8_t **first,
                      size_t *first_len, int *count) {
    const uint8_t *c;
    size_t n;
    *first = NULL;
    *first_len = 0;
    *count = 0;
    while (p < end) {
        if (lp(&p, end, &c, &n) != 0) return -1;
        if (!*count) { *first = c; *first_len = n; }
        (*count)++;
    }
    return *count ? 0 : -1;
}
static int verify_signer(const uint8_t *data, size_t size, const av_zip *z,
                         const uint8_t *signer, size_t slen, int scheme,
                         apk_verify_result *out, int *have_cert, int first_signer) {
    const uint8_t *p = signer, *end = signer + slen;
    const uint8_t *sd, *sgs, *pk;
    size_t sdlen, sgslen, pklen;
    if (lp(&p, end, &sd, &sdlen) != 0) return 0;
    uint32_t outer_min = 0, outer_max = 0;
    if (scheme != 2) {
        if ((size_t)(end - p) < 8) return 0;
        outer_min = r32(p); outer_max = r32(p + 4); p += 8;
    }
    if (lp(&p, end, &sgs, &sgslen) != 0 || lp(&p, end, &pk, &pklen) != 0 || p != end)
        return 0;
    const uint8_t *q = sd, *qend = sd + sdlen;
    const uint8_t *dgs, *certs, *attrs;
    size_t dgslen, certslen, attrslen;
    if (lp(&q, qend, &dgs, &dgslen) != 0 || lp(&q, qend, &certs, &certslen) != 0)
        return 0;
    uint32_t inner_min = 0, inner_max = 0;
    if (scheme != 2) {
        if ((size_t)(qend - q) < 8) return 0;
        inner_min = r32(q); inner_max = r32(q + 4); q += 8;
        if (inner_min != outer_min || inner_max != outer_max) {
            fail(out, "v3 min/max SDK mismatch");
            return 0;
        }
    }
    if (lp(&q, qend, &attrs, &attrslen) != 0) return 0;
    /* apksig appends an empty length-prefixed field to v2 signed data (and
     * the verifier ignores anything after the attributes), so allow it. */
    if (scheme != 2 && q != qend) return 0;
    (void)attrs; (void)attrslen;
    const uint8_t *cert;
    size_t cert_len;
    int cert_count;
    if (cert_chain(certs, certs + certslen, &cert, &cert_len, &cert_count) != 0) {
        fail(out, "signer has no certificate");
        return 0;
    }
    av_cert parsed;
    if (av_cert_parse(cert, cert_len, &parsed) != 0) {
        fail(out, "unsupported or malformed signer certificate");
        return 0;
    }
    if (!verify_lists(dgs, dgslen, sgs, sgslen, sd, sdlen, pk, pklen, &parsed,
                      data, size, z, out))
        return 0;
    if (!*have_cert && first_signer) {
        uint8_t h[32];
        sha256(cert, cert_len, h);
        set_hex(h, out->cert_sha256);
        av_cert_subject(parsed.subject, parsed.subject_len, out->cert_subject,
                        sizeof(out->cert_subject));
        out->cert_count = cert_count;
        if (scheme != 2) {
            out->min_sdk = inner_min > 0x7fffffffu ? 0 : (int)inner_min;
            out->max_sdk = inner_max > 0x7fffffffu ? 0 : (int)inner_max;
        }
        *have_cert = 1;
    }
    return 1;
}
static int verify_value(const uint8_t *data, size_t size, const av_zip *z,
                        const uint8_t *val, size_t vlen, int scheme,
                        apk_verify_result *out, int *have_cert) {
    const uint8_t *p = val, *end = val + vlen, *signers;
    size_t slen;
    if (lp(&p, end, &signers, &slen) != 0 || p != end) return 0;
    p = signers; end = signers + slen;
    int n = 0;
    while (p < end) {
        const uint8_t *signer;
        size_t signer_len;
        if (lp(&p, end, &signer, &signer_len) != 0) {
            fail(out, "malformed signer sequence");
            return 0;
        }
        if (!verify_signer(data, size, z, signer, signer_len, scheme, out, have_cert, n == 0)) {
            fail(out, "malformed or unverifiable signer");
            return 0;
        }
        n++;
    }
    if (!n) fail(out, "signature block has no signers");
    return n > 0;
}
void av_verify_signing_block(const uint8_t *data, size_t size, const av_zip *z,
                             apk_verify_result *out) {
    out->v2 = out->v3 = out->v31 = -1;
    if (!z->has_block) return;
    size_t p = z->block_start + 8, end = z->cd_off - 24;
    const uint8_t *val[3] = { NULL, NULL, NULL };
    size_t vlen[3] = { 0, 0, 0 };
    int seen[3] = { 0, 0, 0 };
    while (p < end) {
        if (end - p < 12) { fail(out, "malformed APK signing block"); return; }
        uint64_t len = r64(data + p);
        if (len < 4 || len > (uint64_t)(end - p - 8)) {
            fail(out, "malformed APK signing block pair");
            return;
        }
        uint32_t id = r32(data + p + 8);
        int slot = id == V2_ID ? 0 : id == V3_ID ? 1 : id == V31_ID ? 2 : -1;
        if (slot >= 0 && !seen[slot]++) {
            val[slot] = data + p + 12;
            vlen[slot] = (size_t)len - 4;
        }
        p += 8 + (size_t)len;
    }
    if (p != end) { fail(out, "malformed APK signing block size"); return; }
    int have_cert = 0;
    /* Strongest scheme first so the reported certificate/SDK range comes from
     * v3.1, then v3, then v2. */
    if (seen[2]) out->v31 = verify_value(data, size, z, val[2], vlen[2], 31, out, &have_cert);
    if (seen[1]) out->v3 = verify_value(data, size, z, val[1], vlen[1], 3, out, &have_cert);
    if (seen[0]) out->v2 = verify_value(data, size, z, val[0], vlen[0], 2, out, &have_cert);
}
