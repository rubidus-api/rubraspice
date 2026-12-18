/* SPDX-License-Identifier: MIT */
/* rs_wg_seal: a profile's WireGuard settings sealed with a password (D14, plan wg-conf-password).
 *
 * The stored value names its algorithms, so a later version can add a KDF or a cipher and still
 * read old values:
 *
 *   $rswg1$argon2id$v=19,m=65536,t=10,p=1$xchacha20-poly1305$<salt>$<nonce>$<ciphertext+tag>
 *
 * Base64 is the standard alphabet without padding, and only the canonical text is accepted. The
 * AAD is every byte before the ciphertext, the last '$' included, so a changed name, parameter,
 * salt or nonce fails to open. Parameters read from a file are bounded (Argon2id: 8 MiB-1 GiB of
 * memory, 1-10 passes, 1-4 lanes) so a crafted rubraspice.ini cannot exhaust the PC.
 *
 * Nothing here is a primitive of its own: XChaCha20-Poly1305, Base64 and the random bytes come
 * from proven, and so does Argon2id (proven_c_lib v0.141.0). Both layers are checked against
 * independent vectors (libsodium, OpenSSL). */
#ifndef RS_WG_SEAL_H
#define RS_WG_SEAL_H

#include "proven.h"

#include <stddef.h>
#include <stdint.h>

/* proven's Argon2id is vendored and wired into rs_wg_kdf(): the tests check the derived keys
 * against tests/test_wg_seal_kat.h. */
#define RS_WG_ARGON2ID_AVAILABLE 1

enum {
    RS_WG_SALT_LEN = 16,
    RS_WG_NONCE_LEN = 24,
    RS_WG_SEAL_KEY_LEN = 32,
    RS_WG_SEAL_TAG_LEN = 16,
    RS_WG_PW_MAX = 256,            /* password bytes (UTF-8); at least 1 */
    RS_WG_PLAIN_CAP = 1536,        /* the canonical .conf text */
    RS_WG_NAME_CAP = 24,           /* an unknown algorithm name, as reported */
};

typedef enum { RS_WG_KDF_ARGON2ID = 1 } rs_wg_kdf_t;
typedef enum { RS_WG_CIPHER_XCHACHA20_POLY1305 = 1 } rs_wg_cipher_t;

typedef struct {
    rs_wg_kdf_t kdf;
    uint32_t m_kib, t, p;          /* Argon2id version 19: memory in KiB, passes, lanes */
    rs_wg_cipher_t cipher;
} rs_wg_seal_params_t;

/* What an import writes: Argon2id 64 MiB, 10 passes, 1 lane (owner 2026-12-18, D15: 335 ms on the Win11 test VM); XChaCha20-Poly1305. */
[[nodiscard]] rs_wg_seal_params_t rs_wg_seal_default(void);

typedef enum {
    RS_WG_SEALED_NONE,             /* empty: no tunnel */
    RS_WG_SEALED_PASSWORD,         /* $rswg1$ with known names and parameters in bounds */
    RS_WG_SEALED_OLD,              /* the DPAPI form of the unreleased test build: import again */
    RS_WG_SEALED_NEWER,            /* a later format or an unknown algorithm name */
    RS_WG_SEALED_BAD,              /* damaged, or parameters out of bounds */
} rs_wg_sealed_kind_t;

/* Reads only the text before the ciphertext; no key is needed. For NEWER, `name` (may be null)
 * gets the unknown name, reduced to [a-z0-9.=-] and at most RS_WG_NAME_CAP - 1 characters. */
[[nodiscard]] rs_wg_sealed_kind_t rs_wg_sealed_kind(const char *value, char *name, size_t name_cap);

/* The KDF behind every password (one function, D14). PROVEN_ERR_INVALID_ARG for an empty
 * password, PROVEN_ERR_LIMIT past RS_WG_PW_MAX bytes or parameters out of bounds,
 * PROVEN_ERR_NOMEM when its memory cannot be had. `key` is wiped on error. */
[[nodiscard]] proven_err_t rs_wg_kdf(proven_allocator_t alloc, const rs_wg_seal_params_t *p, proven_mem_view_t pw,
                                     const uint8_t salt[RS_WG_SALT_LEN], uint8_t key[RS_WG_SEAL_KEY_LEN]);

/* The stored value for `plain` under `key`, NUL-terminated. PROVEN_ERR_LIMIT for parameters out
 * of bounds or plain over RS_WG_PLAIN_CAP, PROVEN_ERR_OUT_OF_BOUNDS when it does not fit `cap`
 * (`out` is then wiped). */
[[nodiscard]] proven_err_t rs_wg_seal_with_key(const rs_wg_seal_params_t *p, const uint8_t salt[RS_WG_SALT_LEN],
                                               const uint8_t nonce[RS_WG_NONCE_LEN], const uint8_t key[RS_WG_SEAL_KEY_LEN],
                                               proven_mem_view_t plain, char *out, size_t cap);

/* Parses `value` into its parameters and salt (for the KDF). PROVEN_ERR_UNSUPPORTED for a later
 * format or an unknown name (copied to `name` as rs_wg_sealed_kind does), PROVEN_ERR_LIMIT for
 * parameters out of bounds, PROVEN_ERR_INVALID_FORMAT for anything else that is not canonical. */
[[nodiscard]] proven_err_t rs_wg_sealed_params(const char *value, rs_wg_seal_params_t *p,
                                               uint8_t salt[RS_WG_SALT_LEN], char *name, size_t name_cap);

/* Opens `value` with `key` into `out` (the caller wipes it). Parse errors as rs_wg_sealed_params;
 * PROVEN_ERR_UNTRUSTED for a wrong key or a changed byte (`out` is then wiped). */
[[nodiscard]] proven_err_t rs_wg_open_with_key(const char *value, const uint8_t key[RS_WG_SEAL_KEY_LEN],
                                               uint8_t *out, size_t cap, size_t *out_len);

/* Import: a fresh random salt and nonce, rs_wg_seal_default(), rs_wg_kdf, rs_wg_seal_with_key.
 * PROVEN_ERR_IO when the system has no random bytes. */
[[nodiscard]] proven_err_t rs_wg_seal_pw(proven_allocator_t alloc, proven_mem_view_t pw, proven_mem_view_t plain,
                                         char *out, size_t cap);

/* Connect: rs_wg_sealed_params, rs_wg_kdf, rs_wg_open_with_key. A wrong password is
 * PROVEN_ERR_UNTRUSTED. The derived key is wiped before returning. */
[[nodiscard]] proven_err_t rs_wg_open_pw(proven_allocator_t alloc, const char *value, proven_mem_view_t pw,
                                         uint8_t *out, size_t cap, size_t *out_len);

/* Change password: rs_wg_open_pw with old_pw, then rs_wg_seal_pw with new_pw (a fresh salt and
 * nonce, the current default cost). The plaintext never leaves this function and is wiped.
 * A wrong old password is PROVEN_ERR_UNTRUSTED; on any error `out` is "". */
[[nodiscard]] proven_err_t rs_wg_reseal_pw(proven_allocator_t alloc, const char *value, proven_mem_view_t old_pw,
                                           proven_mem_view_t new_pw, char *out, size_t cap);

#endif /* RS_WG_SEAL_H */
