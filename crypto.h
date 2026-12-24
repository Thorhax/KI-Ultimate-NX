// crypto.h: ECDSA P-256 / SHA-256 for env.js's crypto.subtle (crypto.c). Keys: private 32 bytes, public 65 (04 || x || y);
// signatures 64 bytes (r || s, as WebCrypto gives them). Each returns 1 when it worked.
#pragma once
#include <stddef.h>
#include <stdint.h>
void kc_sha256(const uint8_t *d, size_t n, uint8_t out[32]);
int kc_ec_generate(uint8_t priv[32], uint8_t pub[65]);
int kc_ec_sign(const uint8_t priv[32], const uint8_t *d, size_t n, uint8_t sig[64]);
int kc_ec_verify(const uint8_t pub[65], const uint8_t *d, size_t n, const uint8_t sig[64]);
int kc_ec_public(const uint8_t priv[32], uint8_t pub[65]);
