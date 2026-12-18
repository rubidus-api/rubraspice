/* SPDX-License-Identifier: MIT */
#include "rs_secret.h"

#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincrypt.h>

static const char k_entropy[] = "RubraSpice sealed secret v1";

proven_err_t rs_secret_seal(proven_mem_view_t plain, char *out, size_t cap) {
    if (!out || cap == 0 || (plain.size && !plain.ptr) || plain.size > 0x100000u) return PROVEN_ERR_INVALID_ARG;
    out[0] = 0;
    DATA_BLOB in = { .cbData = (DWORD)plain.size, .pbData = (BYTE *)(uintptr_t)plain.ptr };
    DATA_BLOB ent = { .cbData = sizeof k_entropy - 1, .pbData = (BYTE *)(uintptr_t)k_entropy };
    DATA_BLOB sealed = { 0 };
    if (!CryptProtectData(&in, L"RubraSpice", &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &sealed))
        return PROVEN_ERR_IO;
    proven_size_t w = 0;
    proven_err_t err = PROVEN_ERR_OUT_OF_BOUNDS;
    if (proven_base64_encoded_size(sealed.cbData) < cap)
        err = proven_base64_encode((proven_mem_view_t){ .ptr = sealed.pbData, .size = sealed.cbData },
                                   (proven_byte_t *)out, cap - 1, &w);
    LocalFree(sealed.pbData);
    out[proven_is_ok(err) ? w : 0] = 0;
    return err;
}

proven_err_t rs_secret_unseal(const char *sealed, uint8_t *out, size_t cap, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!sealed || !out || !out_len) return PROVEN_ERR_INVALID_ARG;
    size_t n = strlen(sealed);
    if (n == 0 || n > 0x200000u) return PROVEN_ERR_INVALID_ENCODING;
    proven_size_t bin_cap = proven_base64_decoded_size(n), got = 0;
    BYTE *bin = LocalAlloc(LMEM_FIXED, bin_cap ? bin_cap : 1);
    if (!bin) return PROVEN_ERR_NOMEM;
    proven_err_t err = proven_base64_decode((proven_mem_view_t){ .ptr = (const proven_byte_t *)sealed, .size = n },
                                            bin, bin_cap, &got);
    if (proven_is_ok(err)) {
        DATA_BLOB in = { .cbData = (DWORD)got, .pbData = bin };
        DATA_BLOB ent = { .cbData = sizeof k_entropy - 1, .pbData = (BYTE *)(uintptr_t)k_entropy };
        DATA_BLOB plain = { 0 };
        if (!CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain)) {
            err = PROVEN_ERR_PERMISSION;
        } else {
            if (plain.cbData > cap) err = PROVEN_ERR_OUT_OF_BOUNDS;
            else { memcpy(out, plain.pbData, plain.cbData); *out_len = plain.cbData; }
            SecureZeroMemory(plain.pbData, plain.cbData);
            LocalFree(plain.pbData);
        }
    } else {
        err = PROVEN_ERR_INVALID_ENCODING;
    }
    LocalFree(bin);
    return err;
}

#else

proven_err_t rs_secret_seal(proven_mem_view_t plain, char *out, size_t cap) {
    (void)plain;
    if (out && cap) out[0] = 0;
    return PROVEN_ERR_UNSUPPORTED;
}

proven_err_t rs_secret_unseal(const char *sealed, uint8_t *out, size_t cap, size_t *out_len) {
    (void)sealed; (void)out; (void)cap;
    if (out_len) *out_len = 0;
    return PROVEN_ERR_UNSUPPORTED;
}

#endif
