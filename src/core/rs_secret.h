/* SPDX-License-Identifier: MIT */
/* rs_secret: seal a secret for the current OS user, as Base64 text for rubraspice.ini (D11 Q2).
 *
 * Windows: DPAPI (CryptProtectData, current user, no UI, an application entropy), so only the
 * same Windows user on the same machine can unseal it. Elsewhere: PROVEN_ERR_UNSUPPORTED. */
#ifndef RS_SECRET_H
#define RS_SECRET_H

#include "proven.h"

#include <stddef.h>
#include <stdint.h>

/* Writes NUL-terminated Base64 to out. PROVEN_ERR_OUT_OF_BOUNDS when it does not fit. */
[[nodiscard]] proven_err_t rs_secret_seal(proven_mem_view_t plain, char *out, size_t cap);

/* The plain bytes to out (the caller wipes them after use). PROVEN_ERR_INVALID_ENCODING for
 * bad Base64; PROVEN_ERR_PERMISSION when this user cannot unseal it (another user or machine,
 * or a damaged blob); PROVEN_ERR_OUT_OF_BOUNDS when out is too small. */
[[nodiscard]] proven_err_t rs_secret_unseal(const char *sealed, uint8_t *out, size_t cap, size_t *out_len);

#endif /* RS_SECRET_H */
