/* RSA PKCS#1 v1.5 public-key verification (no private-key operations) and the
 * SHA-512 primitive used by the APK v2/v3 content digest.
 * Limbs are little-endian 32-bit words, matching include/crypto.h rsa_key. */
#define APK_VERIFY_INTERNAL
#include "apk_verify.h"
#include <string.h>
#define RV_MAX_LIMBS 64
static int limb_count(const uint32_t *a) {
    for (int i = RV_MAX_LIMBS - 1; i >= 0; i--)
        if (a[i]) return i + 1;
    return 0;
}
static int bn_cmp(const uint32_t *a, const uint32_t *b, int limbs) {
    for (int i = limbs - 1; i >= 0; i--) {
        if (a[i] != b[i]) return a[i] > b[i] ? 1 : -1;
    }
    return 0;
}
/* Compare the 2*limbs-word value a with modulus m shifted left by shift. */
static int cmp_shift(const uint32_t *a, const uint32_t *m, int limbs, int shift) {
    int sw = shift / 32, sr = shift % 32;
    for (int i = limbs * 2 - 1; i >= 0; i--) {
        uint32_t v = 0;
        int j = i - sw;
        if (j >= 0 && j <= limbs) {
            if (j < limbs) v = m[j] << sr;
            if (sr && j > 0) v |= m[j - 1] >> (32 - sr);
        }
        if (a[i] != v) return a[i] > v ? 1 : -1;
    }
    return 0;
}
static void sub_shift(uint32_t *a, const uint32_t *m, int limbs, int shift) {
    int sw = shift / 32, sr = shift % 32;
    uint64_t borrow = 0;
    for (int i = 0; i < limbs * 2; i++) {
        uint32_t v = 0;
        int j = i - sw;
        if (j >= 0 && j <= limbs) {
            if (j < limbs) v = m[j] << sr;
            if (sr && j > 0) v |= m[j - 1] >> (32 - sr);
        }
        uint64_t sub = (uint64_t)v + borrow;
        uint32_t prev = a[i];
        a[i] = prev - (uint32_t)sub;
        borrow = ((uint64_t)prev < sub) ? 1 : 0;
    }
}
/* r = a * b mod m, schoolbook multiply then shift/subtract reduction. */
static void mul_mod(uint32_t *r, const uint32_t *a, const uint32_t *b,
                    const uint32_t *m, int limbs) {
    uint32_t t[RV_MAX_LIMBS * 2] = {0};
    for (int i = 0; i < limbs; i++) {
        uint64_t carry = 0;
        for (int j = 0; j < limbs; j++) {
            uint64_t p = (uint64_t)a[i] * b[j] + t[i + j] + carry;
            t[i + j] = (uint32_t)p;
            carry = p >> 32;
        }
        t[i + limbs] = (uint32_t)carry;
    }
    for (int s = limbs * 32; s >= 0; s--)
        if (cmp_shift(t, m, limbs, s) >= 0) sub_shift(t, m, limbs, s);
    memcpy(r, t, (size_t)limbs * 4);
}
static void mod_exp(uint32_t *r, const uint32_t *base, const uint32_t *exp,
                    int exp_limbs, const uint32_t *mod, int limbs) {
    uint32_t acc[RV_MAX_LIMBS] = {0}, b[RV_MAX_LIMBS] = {0}, t[RV_MAX_LIMBS] = {0};
    acc[0] = 1;
    memcpy(b, base, (size_t)limbs * 4);
    for (int i = 0; i < exp_limbs * 32; i++) {
        if (exp[i >> 5] & (1u << (i & 31))) {
            memcpy(t, acc, (size_t)limbs * 4);
            mul_mod(acc, t, b, mod, limbs);
        }
        memcpy(t, b, (size_t)limbs * 4);
        mul_mod(b, t, t, mod, limbs);
    }
    memcpy(r, acc, (size_t)limbs * 4);
}
static const uint8_t sha1_di[] = {
    0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a,
    0x05, 0x00, 0x04, 0x14
};
static const uint8_t sha256_di[] = {
    0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65,
    0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20
};
static const uint8_t sha512_di[] = {
    0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65,
    0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40
};
int rsa_verify_digestinfo(const rsa_key *pub, const uint8_t *sig, size_t sig_len,
                          const uint8_t *digest, size_t digest_len, int is_sha256) {
    if (!pub || !sig || !digest) return -1;
    if (digest_len == 64) is_sha256 = -1; /* SHA-512 DigestInfo */
    else if (digest_len != (is_sha256 ? 32u : 20u)) return -1;
    if (pub->bits <= 0 || pub->bits > RV_MAX_LIMBS * 32) return -1;
    int k = (pub->bits + 7) / 8;
    int limbs = (k + 3) / 4;
    if (k <= 0 || k > RV_MAX_LIMBS * 4 || sig_len != (size_t)k) return 0;
    if (limb_count(pub->m) > limbs || limb_count(pub->e) == 0) return -1;
    /* The signature integer must be strictly below the modulus. */
    uint32_t s[RV_MAX_LIMBS] = {0}, m[RV_MAX_LIMBS] = {0};
    for (int i = 0; i < k; i++) {
        int j = k - 1 - i;
        s[j / 4] |= (uint32_t)sig[i] << ((j & 3) * 8);
    }
    memcpy(m, pub->m, (size_t)limbs * 4);
    if (bn_cmp(s, m, limbs) >= 0) return 0;
    uint32_t out[RV_MAX_LIMBS] = {0};
    mod_exp(out, s, pub->e, limb_count(pub->e), m, limbs);
    const uint8_t *pfx = NULL;
    size_t pfx_len = 0;
    pfx = is_sha256 == -1 ? sha512_di : is_sha256 ? sha256_di : sha1_di;
    pfx_len = is_sha256 == -1 ? sizeof(sha512_di)
                              : is_sha256 ? sizeof(sha256_di) : sizeof(sha1_di);
    size_t tail = pfx_len + digest_len;
    if ((size_t)k < 3 + tail) return 0;
    uint8_t em[RV_MAX_LIMBS * 4] = {0};
    for (int i = 0; i < k; i++) {
        int j = k - 1 - i;
        em[i] = (uint8_t)(out[j / 4] >> ((j & 3) * 8));
    }
    if (em[0] != 0x00 || em[1] != 0x01) return 0;
    size_t ps_end = (size_t)k - tail - 1;
    if (ps_end < 2) return 0;
    for (size_t i = 2; i < ps_end; i++)
        if (em[i] != 0xff) return 0;
    if (em[ps_end] != 0x00) return 0;
    if (memcmp(em + ps_end + 1, pfx, pfx_len) != 0) return 0;
    return memcmp(em + ps_end + 1 + pfx_len, digest, digest_len) == 0 ? 1 : 0;
}
int rsa_verify_pkcs1_sha256(const rsa_key *pub, const uint8_t *sig, size_t sig_len,
                            const uint8_t *data, size_t len) {
    if (!data && len) return -1;
    uint8_t h[32] = {0};
    sha256(data, len, h);
    return rsa_verify_digestinfo(pub, sig, sig_len, h, sizeof(h), 1);
}
int rsa_verify_pkcs1_sha1(const rsa_key *pub, const uint8_t *sig, size_t sig_len,
                          const uint8_t *data, size_t len) {
    if (!data && len) return -1;
    uint8_t h[20] = {0};
    sha1(data, len, h);
    return rsa_verify_digestinfo(pub, sig, sig_len, h, sizeof(h), 0);
}
/* ---- SHA-512 (FIPS 180-4) ------------------------------------------------- */
static uint64_t rotr64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }
static const uint64_t K512[80] = {
    0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,
    0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
    0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
    0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL
};
static void sha512_block(av_sha512_ctx *c, const uint8_t *p) {
    uint64_t w[80], a, b, e, f, g, h, x, y;
    for (int i = 0; i < 16; i++) {
        w[i] = (uint64_t)p[i * 8] << 56 | (uint64_t)p[i * 8 + 1] << 48 |
               (uint64_t)p[i * 8 + 2] << 40 | (uint64_t)p[i * 8 + 3] << 32 |
               (uint64_t)p[i * 8 + 4] << 24 | (uint64_t)p[i * 8 + 5] << 16 |
               (uint64_t)p[i * 8 + 6] << 8 | p[i * 8 + 7];
    }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = c->h[0]; b = c->h[1]; x = c->h[2]; y = c->h[3];
    e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = h + S1 + ch + K512[i] + w[i];
        uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & x) ^ (b & x);
        uint64_t t2 = S0 + maj;
        h = g; g = f; f = e; e = y + t1; y = x; x = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += x; c->h[3] += y;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}
void av_sha512_init(av_sha512_ctx *c) {
    static const uint64_t iv[8] = {
        0x6a09e667f3bcc908ULL,0xbb67ae8584caa73bULL,0x3c6ef372fe94f82bULL,
        0xa54ff53a5f1d36f1ULL,0x510e527fade682d1ULL,0x9b05688c2b3e6c1fULL,
        0x1f83d9abfb41bd6bULL,0x5be0cd19137e2179ULL
    };
    memcpy(c->h, iv, sizeof(iv));
    c->total = 0;
    c->used = 0;
}
void av_sha512_update(av_sha512_ctx *c, const uint8_t *p, size_t n) {
    c->total += n;
    while (n) {
        size_t take = 128 - c->used;
        if (take > n) take = n;
        memcpy(c->buf + c->used, p, take);
        c->used += take; p += take; n -= take;
        if (c->used == 128) { sha512_block(c, c->buf); c->used = 0; }
    }
}
void av_sha512_final(av_sha512_ctx *c, uint8_t out[64]) {
    uint64_t bits = c->total << 3;
    c->buf[c->used++] = 0x80;
    if (c->used > 112) {
        memset(c->buf + c->used, 0, 128 - c->used);
        sha512_block(c, c->buf);
        c->used = 0;
    }
    memset(c->buf + c->used, 0, 112 - c->used);
    memset(c->buf + 112, 0, 8);
    for (int i = 0; i < 8; i++) c->buf[120 + i] = (uint8_t)(bits >> (56 - i * 8));
    sha512_block(c, c->buf);
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 8; j++)
            out[i * 8 + j] = (uint8_t)(c->h[i] >> (56 - j * 8));
}
int av_sha512(const uint8_t *data, size_t len, uint8_t out[64]) {
    av_sha512_ctx c;
    if (!data && len) return -1;
    av_sha512_init(&c);
    av_sha512_update(&c, data, len);
    av_sha512_final(&c, out);
    return 0;
}
