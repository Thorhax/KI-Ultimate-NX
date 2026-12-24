// crypto.c: what the game asks of WebCrypto (js/netplay/player-key.js: the leaderboard player key), for env.js's crypto.subtle:
// ECDSA on P-256 with SHA-256 (keys made, signatures in WebCrypto's form r || s, checked) and SHA-256 digests. The Switch build
// uses the system portlib's mbedcrypto, the PC test build OpenSSL; both give the same bytes for the same key and data, except
// that a signature has a random part (any of them verifies).
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "crypto.h"

#ifdef __SWITCH__
#include <switch.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/ecp.h>
#include <mbedtls/sha256.h>
static int rng(void *p, unsigned char *out, size_t n) { (void)p; randomGet(out, n); return 0; }

void kc_sha256(const uint8_t *d, size_t n, uint8_t out[32]) { mbedtls_sha256_ret(d, n, out, 0); }

int kc_ec_generate(uint8_t priv[32], uint8_t pub[65]) {
    mbedtls_ecdsa_context k; mbedtls_ecdsa_init(&k); size_t len = 0;
    int ok = !mbedtls_ecdsa_genkey(&k, MBEDTLS_ECP_DP_SECP256R1, rng, NULL) && !mbedtls_mpi_write_binary(&k.d, priv, 32)
        && !mbedtls_ecp_point_write_binary(&k.grp, &k.Q, MBEDTLS_ECP_PF_UNCOMPRESSED, &len, pub, 65) && len == 65;
    mbedtls_ecdsa_free(&k); return ok; }

int kc_ec_sign(const uint8_t priv[32], const uint8_t *d, size_t n, uint8_t sig[64]) {
    uint8_t h[32]; kc_sha256(d, n, h); mbedtls_ecp_group g; mbedtls_mpi x, r, s; mbedtls_ecp_group_init(&g); mbedtls_mpi_init(&x); mbedtls_mpi_init(&r); mbedtls_mpi_init(&s);
    int ok = !mbedtls_ecp_group_load(&g, MBEDTLS_ECP_DP_SECP256R1) && !mbedtls_mpi_read_binary(&x, priv, 32) && !mbedtls_ecdsa_sign(&g, &r, &s, &x, h, 32, rng, NULL)
        && !mbedtls_mpi_write_binary(&r, sig, 32) && !mbedtls_mpi_write_binary(&s, sig + 32, 32);
    mbedtls_mpi_free(&x); mbedtls_mpi_free(&r); mbedtls_mpi_free(&s); mbedtls_ecp_group_free(&g); return ok; }

int kc_ec_verify(const uint8_t pub[65], const uint8_t *d, size_t n, const uint8_t sig[64]) {
    uint8_t h[32]; kc_sha256(d, n, h); mbedtls_ecp_group g; mbedtls_ecp_point q; mbedtls_mpi r, s; mbedtls_ecp_group_init(&g); mbedtls_ecp_point_init(&q); mbedtls_mpi_init(&r); mbedtls_mpi_init(&s);
    int ok = !mbedtls_ecp_group_load(&g, MBEDTLS_ECP_DP_SECP256R1) && !mbedtls_ecp_point_read_binary(&g, &q, pub, 65) && !mbedtls_ecp_check_pubkey(&g, &q)
        && !mbedtls_mpi_read_binary(&r, sig, 32) && !mbedtls_mpi_read_binary(&s, sig + 32, 32) && !mbedtls_ecdsa_verify(&g, h, 32, &q, &r, &s);
    mbedtls_ecp_point_free(&q); mbedtls_mpi_free(&r); mbedtls_mpi_free(&s); mbedtls_ecp_group_free(&g); return ok; }

int kc_ec_public(const uint8_t priv[32], uint8_t pub[65]) {
    mbedtls_ecp_group g; mbedtls_mpi x; mbedtls_ecp_point q; size_t len = 0; mbedtls_ecp_group_init(&g); mbedtls_mpi_init(&x); mbedtls_ecp_point_init(&q);
    int ok = !mbedtls_ecp_group_load(&g, MBEDTLS_ECP_DP_SECP256R1) && !mbedtls_mpi_read_binary(&x, priv, 32) && !mbedtls_ecp_check_privkey(&g, &x)
        && !mbedtls_ecp_mul(&g, &q, &x, &g.G, rng, NULL) && !mbedtls_ecp_point_write_binary(&g, &q, MBEDTLS_ECP_PF_UNCOMPRESSED, &len, pub, 65) && len == 65;
    mbedtls_ecp_point_free(&q); mbedtls_mpi_free(&x); mbedtls_ecp_group_free(&g); return ok; }

#else
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/obj_mac.h>
#include <openssl/sha.h>

void kc_sha256(const uint8_t *d, size_t n, uint8_t out[32]) { SHA256(d, n, out); }

int kc_ec_generate(uint8_t priv[32], uint8_t pub[65]) {
    EC_KEY *k = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1); int ok = k && EC_KEY_generate_key(k) && BN_bn2binpad(EC_KEY_get0_private_key(k), priv, 32) == 32
        && EC_POINT_point2oct(EC_KEY_get0_group(k), EC_KEY_get0_public_key(k), POINT_CONVERSION_UNCOMPRESSED, pub, 65, NULL) == 65;
    EC_KEY_free(k); return ok; }

int kc_ec_sign(const uint8_t priv[32], const uint8_t *d, size_t n, uint8_t sig[64]) {
    uint8_t h[32]; kc_sha256(d, n, h); EC_KEY *k = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1); BIGNUM *x = BN_bin2bn(priv, 32, NULL); ECDSA_SIG *s = NULL; int ok = 0;
    if (k && x && EC_KEY_set_private_key(k, x) && (s = ECDSA_do_sign(h, 32, k))) { const BIGNUM *r, *ss; ECDSA_SIG_get0(s, &r, &ss); ok = BN_bn2binpad(r, sig, 32) == 32 && BN_bn2binpad(ss, sig + 32, 32) == 32; }
    ECDSA_SIG_free(s); BN_free(x); EC_KEY_free(k); return ok; }

int kc_ec_verify(const uint8_t pub[65], const uint8_t *d, size_t n, const uint8_t sig[64]) {
    uint8_t h[32]; kc_sha256(d, n, h); EC_KEY *k = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1); EC_POINT *q = k ? EC_POINT_new(EC_KEY_get0_group(k)) : NULL; ECDSA_SIG *s = ECDSA_SIG_new(); int ok = 0;
    if (k && q && s && EC_POINT_oct2point(EC_KEY_get0_group(k), q, pub, 65, NULL) && EC_KEY_set_public_key(k, q)) {
        BIGNUM *r = BN_bin2bn(sig, 32, NULL), *ss = BN_bin2bn(sig + 32, 32, NULL); if (r && ss && ECDSA_SIG_set0(s, r, ss)) ok = ECDSA_do_verify(h, 32, s, k) == 1; else { BN_free(r); BN_free(ss); } }
    ECDSA_SIG_free(s); EC_POINT_free(q); EC_KEY_free(k); return ok; }

int kc_ec_public(const uint8_t priv[32], uint8_t pub[65]) {
    EC_KEY *k = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1); const EC_GROUP *g = k ? EC_KEY_get0_group(k) : NULL; EC_POINT *q = g ? EC_POINT_new(g) : NULL; BIGNUM *x = BN_bin2bn(priv, 32, NULL); int ok = 0;
    if (q && x && !BN_is_zero(x) && EC_POINT_mul(g, q, x, NULL, NULL, NULL)) ok = EC_POINT_point2oct(g, q, POINT_CONVERSION_UNCOMPRESSED, pub, 65, NULL) == 65;
    BN_free(x); EC_POINT_free(q); EC_KEY_free(k); return ok; }
#endif
