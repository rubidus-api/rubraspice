/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_RSA_OAEP_H
#define RUBRASPICE_RSA_OAEP_H

#include "proven.h"

#include <stdint.h>

#define RS_RSA1024_BYTES         128u
#define RS_OAEP_SHA1_SEED_BYTES  20u
#define RS_OAEP_SHA1_MAX_PLAIN   86u /* 128 - 2*20 - 2 */

/**
 * @brief Parse a DER SubjectPublicKeyInfo for a 1024-bit RSA public key.
 *
 * Writes big-endian 128-byte modulus `out_n` and big-endian exponent `out_e`
 * (up to 8 bytes, `*out_e_len` bytes). Rejects non-RSA OIDs, non-1024-bit
 * moduli, even moduli, or exponents < 3 or > 8 bytes.
 */
[[nodiscard]] proven_err_t rs_rsa1024_parse_spki(
    proven_mem_view_t spki_der,
    uint8_t out_n[RS_RSA1024_BYTES],
    uint8_t out_e[8],
    size_t *out_e_len);

/**
 * @brief Deterministic RSAES-OAEP-SHA1 (RFC 8017) encryption with caller-supplied 20-byte seed.
 *
 * Primarily for known-answer unit tests. Uses empty label "".
 */
[[nodiscard]] proven_err_t rs_rsa1024_oaep_sha1_encrypt_with_seed(
    proven_mem_view_t spki_der,
    proven_mem_view_t plaintext,
    const uint8_t seed[RS_OAEP_SHA1_SEED_BYTES],
    uint8_t out_cipher[RS_RSA1024_BYTES]);

/**
 * @brief RSAES-OAEP-SHA1 (RFC 8017) encryption using proven_random_bytes() for the seed.
 */
[[nodiscard]] proven_err_t rs_rsa1024_oaep_sha1_encrypt(
    proven_mem_view_t spki_der,
    proven_mem_view_t plaintext,
    uint8_t out_cipher[RS_RSA1024_BYTES]);

#endif /* RUBRASPICE_RSA_OAEP_H */
