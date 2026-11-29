#ifndef ZEN_TLS_CRYPTO_H
#define ZEN_TLS_CRYPTO_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Incremental SHA-256 context (FIPS 180-4)
typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint32_t buf_len;
    uint8_t  buf[64];
} zen_sha256_ctx_t;

void zen_sha256_init(zen_sha256_ctx_t *ctx);
void zen_sha256_update(zen_sha256_ctx_t *ctx, const uint8_t *data, size_t len);
void zen_sha256_final(zen_sha256_ctx_t *ctx, uint8_t out[32]);
void zen_sha256(const uint8_t *data, size_t len, uint8_t out[32]);

// HMAC-SHA256 (RFC 2104) & HKDF-SHA256 (RFC 5869 / RFC 8446 §7.1)
void zen_hmac_sha256(const uint8_t *key, size_t key_len,
                     const uint8_t *data, size_t data_len,
                     uint8_t out[32]);
void zen_hkdf_extract(const uint8_t *salt, size_t salt_len,
                      const uint8_t *ikm, size_t ikm_len,
                      uint8_t prk[32]);
void zen_hkdf_expand(const uint8_t prk[32],
                     const uint8_t *info, size_t info_len,
                     uint8_t *okm, size_t okm_len);
void zen_tls13_hkdf_expand_label(const uint8_t secret[32], const char *label,
                                 const uint8_t *ctx, size_t ctx_len,
                                 uint8_t *out, size_t out_len);

// X25519 Curve25519 ECDHE (RFC 7748)
void zen_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t u_coord[32]);
void zen_x25519_base(uint8_t pub[32], const uint8_t priv[32]);

// ChaCha20-Poly1305 AEAD (RFC 8439)
void zen_chacha20_poly1305_seal(const uint8_t key[32], const uint8_t nonce[12],
                                const uint8_t *aad, size_t aad_len,
                                const uint8_t *pt, size_t pt_len,
                                uint8_t *ct, uint8_t tag[16]);
bool zen_chacha20_poly1305_open(const uint8_t key[32], const uint8_t nonce[12],
                                const uint8_t *aad, size_t aad_len,
                                const uint8_t *ct, size_t ct_len,
                                const uint8_t tag[16], uint8_t *pt);

#ifdef __cplusplus
}
#endif

#endif // ZEN_TLS_CRYPTO_H
