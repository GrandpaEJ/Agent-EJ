#ifndef APK_VERIFY_H
#define APK_VERIFY_H

#include <stddef.h>
#include <stdint.h>
#include "crypto.h"

/* Native APK signature verification.
 *
 * Verdict fields:
 *   1  the check ran and passed
 *   0  the check ran and failed / the scheme is present but could not be
 *      verified
 *  -1  the scheme is absent (v1 uses 0 for absent, see below)
 *
 * Cryptographic checks (an attacker cannot forge them without the private key):
 *   - v2/v3/v3.1: PKCS#1 v1.5 RSA signature over the signed-data block, checked
 *     with the RSA key from the first certificate, and the APK content digest
 *     (1 MiB chunks, SHA-256 or SHA-512) against the digest in signed-data.
 *   - The signer's SubjectPublicKeyInfo must be byte-identical to the
 *     certificate's SPKI, binding the signature to the embedded certificate.
 *   - The certificate SHA-256 is a digest (not a trust-chain check).
 *   - v1 entry digests in MANIFEST.MF are compared against the actual entry
 *     bytes (SHA-1 / SHA-256); the .SF whole-manifest digest is compared
 *     against MANIFEST.MF.  The PKCS#7/CMS signature in .RSA/.DSA/.EC is NOT
 *     verified: v1 == 1 means "structurally and digest consistent", not
 *     "cryptographically signed".  Nothing here validates certificate chains,
 *     trust anchors, certificate validity dates, or revocation.
 *   - ZIP integrity: every entry is inflated and its CRC-32, compressed and
 *     uncompressed sizes, local header, and name are checked.
 *
 * Only RSA keys up to 2048 bits and PKCS#1 v1.5 signature algorithms 0x0103
 * (SHA-256) and 0x0104 (SHA-512) are supported.  RSA-PSS, ECDSA, DSA, and
 * verity algorithms make the scheme verdict 0 (present but unverifiable),
 * never a false pass.  ZIP64 APKs and gaps between the central directory and
 * EOCD are rejected.
 */
typedef struct {
    int v1;                 /* 1 present+digests consistent, 0 absent, -1 malformed */
    int v2;                 /* 1 pass, 0 fail, -1 absent */
    int v3;                 /* 1 pass, 0 fail, -1 absent */
    int v31;                /* 1 pass, 0 fail, -1 absent */
    int zip_ok;             /* every entry CRC + sizes valid */
    int cert_count;         /* certificates in the first verified signer, 0 unknown */
    char cert_sha256[65];   /* lowercase hex of first signer cert DER (v2/v3/v3.1) */
    char cert_subject[256]; /* best-effort "CN=..., O=..." */
    int min_sdk;            /* v3/v3.1 signed-data range, 0 unknown */
    int max_sdk;            /* v3/v3.1 signed-data range, 0 unknown */
    char error[160];        /* first failure, empty when all checks passed */
} apk_verify_result;

/* Verifies an APK end-to-end.  Returns 0 when the file is readable and the
 * requested checks ran (inspect the fields for verdicts), -1 on fatal I/O. */
int apk_verify_file(const char *path, apk_verify_result *out);

/* Same over an in-memory ZIP/APK (size is the full APK byte length). */
int apk_verify_mem(const uint8_t *data, size_t size, apk_verify_result *out);

/* PKCS#1 v1.5 verification: 1 ok, 0 bad, -1 unsupported/argument error. */
int rsa_verify_pkcs1_sha256(const rsa_key *pub, const uint8_t *sig, size_t sig_len,
                            const uint8_t *data, size_t len);
int rsa_verify_pkcs1_sha1(const rsa_key *pub, const uint8_t *sig, size_t sig_len,
                          const uint8_t *data, size_t len);
/* Verify a precomputed DigestInfo (for v2 signatures over signed-data).
 * digest_len 64 selects SHA-512; otherwise is_sha256 selects SHA-256/SHA-1. */
int rsa_verify_digestinfo(const rsa_key *pub, const uint8_t *sig, size_t sig_len,
                          const uint8_t *digest, size_t digest_len, int is_sha256);

/* ------------------------------------------------------------------------- */
/* Internal interfaces shared by the format_apk_verify_*.c translation units.
 * Define APK_VERIFY_INTERNAL before including this header in those files. */
#ifdef APK_VERIFY_INTERNAL

typedef struct {
    uint32_t lh_off;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint32_t crc;
    uint32_t name_off;      /* offset of the name in the central directory */
    uint16_t name_len;
    uint16_t method;
    uint16_t flags;
    uint16_t reserved;
} av_zip_entry;

typedef struct {
    const uint8_t *data;
    size_t size;
    size_t eocd_off;
    size_t cd_off;
    size_t cd_size;
    size_t block_start;     /* start of a well-formed APK Signing Block */
    int has_block;
    uint32_t count;
    av_zip_entry *entries;  /* malloc'd, count elements */
    int duplicate;          /* duplicate entry name found */
} av_zip;

/* ZIP parsing / extraction (format_apk_verify_zip.c). */
int  av_zip_parse(av_zip *z, const uint8_t *data, size_t size);
void av_zip_free(av_zip *z);
const uint8_t *av_zip_name(const av_zip *z, const av_zip_entry *e);
int  av_zip_extract(const av_zip *z, const av_zip_entry *e, void **out, size_t *out_len);
uint32_t av_crc32(const uint8_t *p, size_t n);

/* SHA-256 (hash 0) or SHA-512 (hash 1) APK content digest. */
int av_apk_digest(const uint8_t *data, size_t size, size_t block_start,
                  size_t cd_off, size_t cd_size, size_t eocd_off,
                  int hash, uint8_t *out, size_t *out_len);

typedef struct {
    uint64_t h[8];
    uint64_t total;
    uint8_t buf[128];
    size_t used;
} av_sha512_ctx;
void av_sha512_init(av_sha512_ctx *c);
void av_sha512_update(av_sha512_ctx *c, const uint8_t *p, size_t n);
void av_sha512_final(av_sha512_ctx *c, uint8_t out[64]);
int  av_sha512(const uint8_t *data, size_t len, uint8_t out[64]);

int av_zip_check(const av_zip *z, char *err, size_t cap);

/* JAR manifest digest lookup: 1 found, 0 not found, -1 malformed. */
int av_mf_entry_digest(const uint8_t *mf, size_t mf_len, const uint8_t *name,
                       size_t name_len, uint8_t *digest, size_t *digest_len, int *is256);
int av_sf_manifest_digest(const uint8_t *sf, size_t sf_len, uint8_t *digest,
                          size_t *digest_len, int *is256);

/* Signing block + v2/v3/v3.1 (format_apk_verify_block.c).  Updates out. */
void av_verify_signing_block(const uint8_t *data, size_t size,
                             const av_zip *z, apk_verify_result *out);

/* X.509 minimal parse (format_apk_verify_cert.c). */
typedef struct {
    rsa_key key;
    const uint8_t *spki;      /* SubjectPublicKeyInfo TLV inside der */
    size_t spki_len;
    const uint8_t *subject;   /* Name content (SEQUENCE payload) */
    size_t subject_len;
} av_cert;

int  av_cert_parse(const uint8_t *der, size_t len, av_cert *out);
void av_cert_subject(const uint8_t *name, size_t len, char *out, size_t cap);

/* v1 JAR digest consistency (format_apk_verify.c). */
int av_verify_v1(const av_zip *z, char *error, size_t error_cap);

#endif /* APK_VERIFY_INTERNAL */
#endif /* APK_VERIFY_H */
