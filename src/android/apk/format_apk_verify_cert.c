/* Minimal bounded DER walker for X.509 certificates.
 * Extracts the RSA SubjectPublicKeyInfo and subject CN/O only; no chain,
 * validity-date, extension, or signature checks are attempted. */
#define APK_VERIFY_INTERNAL
#include "apk_verify.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    const uint8_t *p;
    size_t len;
    size_t off;
} der_rd;

typedef struct {
    size_t off;  /* content offset from the reader's base */
    size_t len;
} der_tlv;

static int der_get(der_rd *r, uint8_t want, der_tlv *out) {
    if (r->off + 2 > r->len) return -1;
    size_t o = r->off;
    uint8_t tag = r->p[o++];
    if (want && tag != want) return -1;
    uint8_t b = r->p[o++];
    size_t n;
    if (!(b & 0x80)) {
        n = b;
    } else {
        int k = b & 0x7f;
        if (k == 0 || k > 4 || o + (size_t)k > r->len) return -1;
        n = 0;
        while (k--) n = (n << 8) | r->p[o++];
    }
    if (n > r->len - o) return -1;
    if (out) { out->off = o; out->len = n; }
    r->off = o + n;
    return 0;
}

static int der_peek(const der_rd *r, uint8_t tag) {
    return r->off < r->len && r->p[r->off] == tag;
}

static int der_int(der_rd *r, const uint8_t **val, size_t *len) {
    der_tlv t;
    if (der_get(r, 0x02, &t) != 0) return -1;
    *val = r->p + t.off;
    *len = t.len;
    return 0;
}

static void limbs_from_be(uint32_t *limbs, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        size_t j = n - 1 - i;
        limbs[j / 4] |= (uint32_t)p[i] << ((j & 3) * 8);
    }
}

static int parse_rsa_key(const uint8_t *p, size_t len, rsa_key *key) {
    der_rd r = {p, len, 0};
    der_tlv seq, alg, oid, bits, rsa;
    static const uint8_t rsa_oid[] = {
        0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01
    };
    if (der_get(&r, 0x30, &seq) != 0) return -1;
    der_rd s = {p + seq.off, seq.len, 0};
    if (der_get(&s, 0x30, &alg) != 0) return -1;
    der_rd a = {s.p + alg.off, alg.len, 0};
    if (der_get(&a, 0x06, &oid) != 0) return -1;
    if (oid.len != sizeof(rsa_oid) || memcmp(a.p + oid.off, rsa_oid, oid.len) != 0)
        return -1;
    if (der_get(&s, 0x03, &bits) != 0 || bits.len < 2) return -1;
    if (s.p[bits.off] != 0) return -1; /* unused bits */
    der_rd b = {s.p + bits.off + 1, bits.len - 1, 0};
    if (der_get(&b, 0x30, &rsa) != 0) return -1;
    der_rd k = {b.p + rsa.off, rsa.len, 0};

    const uint8_t *n, *e;
    size_t nl, el;
    if (der_int(&k, &n, &nl) != 0 || der_int(&k, &e, &el) != 0) return -1;
    if ((nl && (n[0] & 0x80)) || (el && (e[0] & 0x80))) return -1; /* negative */
    while (nl > 0 && n[0] == 0) { n++; nl--; }
    while (el > 0 && e[0] == 0) { e++; el--; }
    if (nl == 0 || nl > 256 || el == 0 || el > 8) return -1;

    memset(key, 0, sizeof(*key));
    limbs_from_be(key->m, n, nl);
    limbs_from_be(key->e, e, el);
    int lead = 0;
    uint8_t top = n[0];
    while (!(top & 0x80)) { top <<= 1; lead++; }
    key->bits = (int)nl * 8 - lead;
    return key->bits >= 256 && key->bits <= 2048 ? 0 : -1;
}

int av_cert_parse(const uint8_t *der, size_t len, av_cert *out) {
    if (!der || !out || len < 8) return -1;
    memset(out, 0, sizeof(*out));
    der_rd r = {der, len, 0};
    der_tlv cert, tbs, v, subject, spki;
    if (der_get(&r, 0x30, &cert) != 0) return -1;
    der_rd c = {der + cert.off, cert.len, 0};
    if (der_get(&c, 0x30, &tbs) != 0) return -1;
    der_rd t = {c.p + tbs.off, tbs.len, 0};
    if (der_peek(&t, 0xa0) && der_get(&t, 0xa0, &v) != 0) return -1;
    if (der_get(&t, 0x02, &v) != 0 || der_get(&t, 0x30, &v) != 0 ||
        der_get(&t, 0x30, &v) != 0 || der_get(&t, 0x30, &v) != 0) return -1;
    if (der_get(&t, 0x30, &subject) != 0) return -1;
    size_t spki_start = t.off;
    if (der_get(&t, 0x30, &spki) != 0) return -1;
    size_t spki_len = t.off - spki_start;
    if (parse_rsa_key(t.p + spki_start, spki_len, &out->key) != 0) return -1;
    out->spki = t.p + spki_start;
    out->spki_len = spki_len;
    out->subject = t.p + subject.off;
    out->subject_len = subject.len;
    return 0;
}

static size_t copy_text(const uint8_t *p, size_t n, char *dst, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < cap; i++) {
        unsigned char c = p[i];
        if (c < 0x20 || c == 0x7f) c = ' ';
        dst[o++] = (char)c;
    }
    dst[o] = '\0';
    return o;
}

static size_t copy_value(const uint8_t *p, size_t n, uint8_t tag,
                         char *dst, size_t cap) {
    if (tag == 0x1e) { /* BMPString: keep the low byte of ASCII code units */
        size_t o = 0;
        for (size_t i = 0; i + 1 < n && o + 1 < cap; i += 2) {
            unsigned char hi = p[i], lo = p[i + 1];
            dst[o++] = hi == 0 && lo >= 0x20 && lo != 0x7f ? (char)lo : '?';
        }
        dst[o] = '\0';
        return o;
    }
    return copy_text(p, n, dst, cap);
}

static void find_attrs(const uint8_t *name, size_t len, char *cn, size_t cn_cap,
                       char *org, size_t org_cap) {
    static const uint8_t oid_cn[] = {0x55, 0x04, 0x03};
    static const uint8_t oid_o[] = {0x55, 0x04, 0x0a};
    der_rd n = {name, len, 0};
    der_tlv set;
    cn[0] = org[0] = '\0';
    while (der_get(&n, 0x31, &set) == 0) {
        der_rd s = {n.p + set.off, set.len, 0};
        der_tlv seq;
        while (der_get(&s, 0x30, &seq) == 0) {
            der_rd a = {s.p + seq.off, seq.len, 0};
            der_tlv oid;
            if (der_get(&a, 0x06, &oid) != 0 || a.off + 2 > a.len) return;
            der_rd v = {a.p, a.len, a.off};
            der_tlv val;
            if (der_get(&v, 0, &val) != 0) continue;
            uint8_t tag = a.p[a.off];
            if (oid.len == sizeof(oid_cn) && memcmp(a.p + oid.off, oid_cn, oid.len) == 0)
                copy_value(v.p + val.off, val.len, tag, cn, cn_cap);
            else if (oid.len == sizeof(oid_o) && memcmp(a.p + oid.off, oid_o, oid.len) == 0)
                copy_value(v.p + val.off, val.len, tag, org, org_cap);
        }
    }
}

void av_cert_subject(const uint8_t *name, size_t len, char *out, size_t cap) {
    char cn[128], org[128];
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!name || !len) return;
    find_attrs(name, len, cn, sizeof(cn), org, sizeof(org));
    if (cn[0] && org[0]) snprintf(out, cap, "CN=%s, O=%s", cn, org);
    else if (cn[0]) snprintf(out, cap, "CN=%s", cn);
    else if (org[0]) snprintf(out, cap, "O=%s", org);
}
