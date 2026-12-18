/* SPDX-License-Identifier: MIT */
#include "rs_wg_seal.h"

#include "proven/argon2.h"

#include <stdio.h>
#include <string.h>

#define RS_WG_FORMAT_TAG "rswg1"

/* Names as written in the stored value. A later version adds a row and keeps the old ones. */
static const struct { const char *name; rs_wg_kdf_t id; } k_kdfs[] = {
    { "argon2id", RS_WG_KDF_ARGON2ID },
};
static const struct { const char *name; rs_wg_cipher_t id; } k_ciphers[] = {
    { "xchacha20-poly1305", RS_WG_CIPHER_XCHACHA20_POLY1305 },
};

enum {
    ARGON2_VERSION = 19,
    M_MIN_KIB = 8u * 1024u, M_MAX_KIB = 1024u * 1024u,
    T_MAX = 10u, P_MAX = 4u,
    CT_CAP = RS_WG_PLAIN_CAP + RS_WG_SEAL_TAG_LEN,
    CT_B64_CAP = ((CT_CAP + 2) / 3) * 4 + 1,
    DEC_CAP = CT_CAP + 4,          /* proven_base64_decode wants room for a partial group */
};

rs_wg_seal_params_t rs_wg_seal_default(void) {
    return (rs_wg_seal_params_t){ .kdf = RS_WG_KDF_ARGON2ID, .m_kib = 65536u, .t = 10u, .p = 1u,
                                  .cipher = RS_WG_CIPHER_XCHACHA20_POLY1305 };
}

static const char *kdf_name(rs_wg_kdf_t id) {
    for (size_t i = 0; i < sizeof k_kdfs / sizeof k_kdfs[0]; ++i) if (k_kdfs[i].id == id) return k_kdfs[i].name;
    return nullptr;
}

static const char *cipher_name(rs_wg_cipher_t id) {
    for (size_t i = 0; i < sizeof k_ciphers / sizeof k_ciphers[0]; ++i) if (k_ciphers[i].id == id) return k_ciphers[i].name;
    return nullptr;
}

static bool params_in_bounds(const rs_wg_seal_params_t *p) {
    if (!p || !kdf_name(p->kdf) || !cipher_name(p->cipher)) return false;
    return p->m_kib >= M_MIN_KIB && p->m_kib <= M_MAX_KIB && p->t >= 1u && p->t <= T_MAX && p->p >= 1u && p->p <= P_MAX;
}

static void set_name(char *name, size_t cap, const char *s, size_t n) {
    if (!name || cap == 0) return;
    size_t k = 0;
    for (size_t i = 0; i < n && k + 1 < cap && k + 1 < RS_WG_NAME_CAP; ++i) {
        char c = s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '=';
        name[k++] = ok ? c : '?';
    }
    name[k] = 0;
}

static void wipe(void *p, size_t n) {
    if (p && n) proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)p, .size = n });
}

/* Standard Base64 without padding, into out (cap includes the NUL). */
static bool b64_put(const uint8_t *b, size_t n, char *out, size_t cap, size_t *len) {
    proven_size_t w = 0;
    if (cap == 0 || !proven_is_ok(proven_base64_encode((proven_mem_view_t){ .ptr = b, .size = n },
                                                       (proven_byte_t *)out, cap - 1, &w))) return false;
    while (w > 0 && out[w - 1] == '=') --w;
    out[w] = 0;
    *len = w;
    return true;
}

/* Only the canonical text of exactly `want` bytes (or, with want 0, at most cap): the standard
 * alphabet, no padding, and the same text when encoded again. */
static bool b64_get(const char *s, size_t n, uint8_t *out, size_t cap, size_t want, size_t *got) {
    if (n == 0 || n % 4 == 1 || n >= CT_B64_CAP) return false;
    for (size_t i = 0; i < n; ++i) {
        char c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/')) return false;
    }
    uint8_t tmp[DEC_CAP];
    proven_size_t w = 0;
    bool ok = proven_is_ok(proven_base64_decode((proven_mem_view_t){ .ptr = (const proven_byte_t *)s, .size = n },
                                                tmp, sizeof tmp, &w)) &&
              (want ? w == want : w > 0) && w <= cap;
    char again[CT_B64_CAP];
    size_t m = 0;
    ok = ok && b64_put(tmp, w, again, sizeof again, &m) && m == n && memcmp(again, s, n) == 0;
    if (ok) {
        memcpy(out, tmp, w);
        if (got) *got = w;
    }
    wipe(tmp, sizeof tmp);
    return ok;
}

/* A decimal without a leading zero, at most 10 digits, that fits uint32_t. */
static bool read_u32(const char **s, const char *end, uint32_t *v) {
    const char *p = *s;
    uint64_t x = 0;
    size_t d = 0;
    while (p < end && *p >= '0' && *p <= '9' && d < 11) { x = x * 10u + (uint64_t)(*p - '0'); ++p; ++d; }
    if (d == 0 || d > 10 || (d > 1 && **s == '0') || x > UINT32_MAX) return false;
    *v = (uint32_t)x;
    *s = p;
    return true;
}

static bool read_lit(const char **s, const char *end, const char *lit) {
    size_t n = strlen(lit);
    if ((size_t)(end - *s) < n || memcmp(*s, lit, n) != 0) return false;
    *s += n;
    return true;
}

typedef struct {
    rs_wg_seal_params_t p;
    uint8_t salt[RS_WG_SALT_LEN];
    uint8_t nonce[RS_WG_NONCE_LEN];
    size_t aad_len;
    const char *ct;
    size_t ct_len;
} parsed_t;

static proven_err_t parse(const char *value, parsed_t *o, char *name, size_t name_cap) {
    if (name && name_cap) name[0] = 0;
    memset(o, 0, sizeof *o);
    if (!value || value[0] != '$') return PROVEN_ERR_INVALID_FORMAT;
    const char *f[7];
    size_t fl[7];
    const char *p = value + 1;
    size_t nf = 0;
    bool too_many = false;
    for (;;) {
        const char *d = strchr(p, '$');
        if (nf == 7) { too_many = true; break; }
        f[nf] = p;
        fl[nf] = d ? (size_t)(d - p) : strlen(p);
        ++nf;
        if (!d) break;
        p = d + 1;
    }
    /* The tag first: a later format may have any number of fields. */
    if (fl[0] != strlen(RS_WG_FORMAT_TAG) || memcmp(f[0], RS_WG_FORMAT_TAG, fl[0]) != 0) {
        if (fl[0] > 4 && memcmp(f[0], "rswg", 4) == 0) { set_name(name, name_cap, f[0], fl[0]); return PROVEN_ERR_UNSUPPORTED; }
        return PROVEN_ERR_INVALID_FORMAT;
    }
    if (too_many || nf != 7) return PROVEN_ERR_INVALID_FORMAT;

    bool kdf_known = false;
    for (size_t i = 0; i < sizeof k_kdfs / sizeof k_kdfs[0]; ++i) {
        if (strlen(k_kdfs[i].name) == fl[1] && memcmp(k_kdfs[i].name, f[1], fl[1]) == 0) { o->p.kdf = k_kdfs[i].id; kdf_known = true; }
    }
    if (!kdf_known) { set_name(name, name_cap, f[1], fl[1]); return PROVEN_ERR_UNSUPPORTED; }

    const char *s = f[2], *end = f[2] + fl[2];
    uint32_t ver = 0;
    if (!read_lit(&s, end, "v=") || !read_u32(&s, end, &ver)) return PROVEN_ERR_INVALID_FORMAT;
    if (ver != ARGON2_VERSION) { set_name(name, name_cap, f[2], (size_t)(s - f[2])); return PROVEN_ERR_UNSUPPORTED; }
    if (!read_lit(&s, end, ",m=") || !read_u32(&s, end, &o->p.m_kib) ||
        !read_lit(&s, end, ",t=") || !read_u32(&s, end, &o->p.t) ||
        !read_lit(&s, end, ",p=") || !read_u32(&s, end, &o->p.p) || s != end) return PROVEN_ERR_INVALID_FORMAT;

    bool cipher_known = false;
    for (size_t i = 0; i < sizeof k_ciphers / sizeof k_ciphers[0]; ++i) {
        if (strlen(k_ciphers[i].name) == fl[3] && memcmp(k_ciphers[i].name, f[3], fl[3]) == 0) { o->p.cipher = k_ciphers[i].id; cipher_known = true; }
    }
    if (!cipher_known) { set_name(name, name_cap, f[3], fl[3]); return PROVEN_ERR_UNSUPPORTED; }

    if (!b64_get(f[4], fl[4], o->salt, sizeof o->salt, RS_WG_SALT_LEN, nullptr) ||
        !b64_get(f[5], fl[5], o->nonce, sizeof o->nonce, RS_WG_NONCE_LEN, nullptr)) return PROVEN_ERR_INVALID_FORMAT;
    if (!params_in_bounds(&o->p)) return PROVEN_ERR_LIMIT;
    o->aad_len = (size_t)(f[6] - value);
    o->ct = f[6];
    o->ct_len = fl[6];
    return PROVEN_OK;
}

rs_wg_sealed_kind_t rs_wg_sealed_kind(const char *value, char *name, size_t name_cap) {
    if (name && name_cap) name[0] = 0;
    if (!value || value[0] == 0) return RS_WG_SEALED_NONE;
    if (value[0] != '$') return RS_WG_SEALED_OLD;
    parsed_t o;
    proven_err_t e = parse(value, &o, name, name_cap);
    if (proven_is_ok(e)) {
        uint8_t ct[CT_CAP];
        size_t n = 0;
        bool ok = b64_get(o.ct, o.ct_len, ct, sizeof ct, 0, &n) && n >= RS_WG_SEAL_TAG_LEN;
        return ok ? RS_WG_SEALED_PASSWORD : RS_WG_SEALED_BAD;
    }
    return e == PROVEN_ERR_UNSUPPORTED ? RS_WG_SEALED_NEWER : RS_WG_SEALED_BAD;
}

proven_err_t rs_wg_sealed_params(const char *value, rs_wg_seal_params_t *p, uint8_t salt[RS_WG_SALT_LEN],
                                 char *name, size_t name_cap) {
    if (!p || !salt) return PROVEN_ERR_INVALID_ARG;
    parsed_t o;
    proven_err_t e = parse(value, &o, name, name_cap);
    if (!proven_is_ok(e)) return e;
    *p = o.p;
    memcpy(salt, o.salt, RS_WG_SALT_LEN);
    return PROVEN_OK;
}

proven_err_t rs_wg_kdf(proven_allocator_t alloc, const rs_wg_seal_params_t *p, proven_mem_view_t pw,
                       const uint8_t salt[RS_WG_SALT_LEN], uint8_t key[RS_WG_SEAL_KEY_LEN]) {
    if (!key) return PROVEN_ERR_INVALID_ARG;
    wipe(key, RS_WG_SEAL_KEY_LEN);
    if (!p || !salt || !pw.ptr || pw.size == 0) return PROVEN_ERR_INVALID_ARG;
    if (pw.size > RS_WG_PW_MAX || !params_in_bounds(p)) return PROVEN_ERR_LIMIT;
    switch (p->kdf) {
    case RS_WG_KDF_ARGON2ID: {
        /* proven's Argon2id is RFC 9106 version 0x13 (= 19); m_kib KiB come from `alloc` and are
         * wiped before they are freed; `key` is zeroed on any error. */
        proven_argon2_params_t ap = { .memory_kib = p->m_kib, .passes = p->t, .lanes = p->p };
        return proven_argon2id(alloc, pw, (proven_mem_view_t){ .ptr = salt, .size = RS_WG_SALT_LEN },
                               (proven_mem_view_t){ 0 }, (proven_mem_view_t){ 0 }, ap,
                               (proven_mem_mut_t){ .ptr = key, .size = RS_WG_SEAL_KEY_LEN });
    }
    }
    return PROVEN_ERR_UNSUPPORTED;
}

proven_err_t rs_wg_seal_with_key(const rs_wg_seal_params_t *p, const uint8_t salt[RS_WG_SALT_LEN],
                                 const uint8_t nonce[RS_WG_NONCE_LEN], const uint8_t key[RS_WG_SEAL_KEY_LEN],
                                 proven_mem_view_t plain, char *out, size_t cap) {
    if (!out || cap == 0) return PROVEN_ERR_INVALID_ARG;
    out[0] = 0;
    if (!p || !salt || !nonce || !key || (!plain.ptr && plain.size)) return PROVEN_ERR_INVALID_ARG;
    if (!params_in_bounds(p) || plain.size > RS_WG_PLAIN_CAP) return PROVEN_ERR_LIMIT;

    char salt_b64[32], nonce_b64[40];
    size_t sl = 0, nl = 0;
    if (!b64_put(salt, RS_WG_SALT_LEN, salt_b64, sizeof salt_b64, &sl) ||
        !b64_put(nonce, RS_WG_NONCE_LEN, nonce_b64, sizeof nonce_b64, &nl)) return PROVEN_ERR_INVALID_STATE;
    int h = snprintf(out, cap, "$" RS_WG_FORMAT_TAG "$%s$v=%u,m=%u,t=%u,p=%u$%s$%s$%s$", kdf_name(p->kdf),
                     (unsigned)ARGON2_VERSION, (unsigned)p->m_kib, (unsigned)p->t, (unsigned)p->p,
                     cipher_name(p->cipher), salt_b64, nonce_b64);
    if (h < 0 || (size_t)h >= cap) { wipe(out, cap); return PROVEN_ERR_OUT_OF_BOUNDS; }

    uint8_t ct[CT_CAP];
    proven_xchacha20_poly1305_seal(key, nonce, (proven_mem_view_t){ .ptr = (const proven_byte_t *)out, .size = (size_t)h },
                                   plain, ct, ct + plain.size);
    size_t cl = 0;
    bool ok = b64_put(ct, plain.size + RS_WG_SEAL_TAG_LEN, out + h, cap - (size_t)h, &cl);
    wipe(ct, sizeof ct);
    if (!ok) { wipe(out, cap); return PROVEN_ERR_OUT_OF_BOUNDS; }
    return PROVEN_OK;
}

proven_err_t rs_wg_open_with_key(const char *value, const uint8_t key[RS_WG_SEAL_KEY_LEN],
                                 uint8_t *out, size_t cap, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!key || !out || !out_len) return PROVEN_ERR_INVALID_ARG;
    parsed_t o;
    proven_err_t e = parse(value, &o, nullptr, 0);
    if (!proven_is_ok(e)) return e;
    uint8_t ct[CT_CAP];
    size_t n = 0;
    if (!b64_get(o.ct, o.ct_len, ct, sizeof ct, 0, &n) || n < RS_WG_SEAL_TAG_LEN) return PROVEN_ERR_INVALID_FORMAT;
    size_t pl = n - RS_WG_SEAL_TAG_LEN;
    if (pl > cap) { wipe(ct, sizeof ct); return PROVEN_ERR_OUT_OF_BOUNDS; }
    e = proven_xchacha20_poly1305_open(key, o.nonce, (proven_mem_view_t){ .ptr = (const proven_byte_t *)value, .size = o.aad_len },
                                       (proven_mem_view_t){ .ptr = ct, .size = pl }, ct + pl, out);
    wipe(ct, sizeof ct);
    if (!proven_is_ok(e)) { wipe(out, cap); return PROVEN_ERR_UNTRUSTED; }
    *out_len = pl;
    return PROVEN_OK;
}

proven_err_t rs_wg_seal_pw(proven_allocator_t alloc, proven_mem_view_t pw, proven_mem_view_t plain, char *out, size_t cap) {
    if (!out || cap == 0) return PROVEN_ERR_INVALID_ARG;
    out[0] = 0;
    rs_wg_seal_params_t p = rs_wg_seal_default();
    uint8_t salt[RS_WG_SALT_LEN], nonce[RS_WG_NONCE_LEN], key[RS_WG_SEAL_KEY_LEN];
    if (!proven_random_bytes(salt, sizeof salt) || !proven_random_bytes(nonce, sizeof nonce)) return PROVEN_ERR_IO;
    proven_err_t e = rs_wg_kdf(alloc, &p, pw, salt, key);
    if (proven_is_ok(e)) e = rs_wg_seal_with_key(&p, salt, nonce, key, plain, out, cap);
    wipe(key, sizeof key);
    return e;
}

proven_err_t rs_wg_open_pw(proven_allocator_t alloc, const char *value, proven_mem_view_t pw,
                           uint8_t *out, size_t cap, size_t *out_len) {
    if (out_len) *out_len = 0;
    rs_wg_seal_params_t p;
    uint8_t salt[RS_WG_SALT_LEN], key[RS_WG_SEAL_KEY_LEN];
    proven_err_t e = rs_wg_sealed_params(value, &p, salt, nullptr, 0);
    if (proven_is_ok(e)) e = rs_wg_kdf(alloc, &p, pw, salt, key);
    if (proven_is_ok(e)) e = rs_wg_open_with_key(value, key, out, cap, out_len);
    wipe(key, sizeof key);
    return e;
}

proven_err_t rs_wg_reseal_pw(proven_allocator_t alloc, const char *value, proven_mem_view_t old_pw,
                             proven_mem_view_t new_pw, char *out, size_t cap) {
    if (!out || cap == 0) return PROVEN_ERR_INVALID_ARG;
    out[0] = 0;
    if (!new_pw.ptr || new_pw.size == 0) return PROVEN_ERR_INVALID_ARG;
    if (new_pw.size > RS_WG_PW_MAX) return PROVEN_ERR_LIMIT;
    uint8_t plain[RS_WG_PLAIN_CAP];
    size_t n = 0;
    proven_err_t e = rs_wg_open_pw(alloc, value, old_pw, plain, sizeof plain, &n);
    if (proven_is_ok(e)) e = rs_wg_seal_pw(alloc, new_pw, (proven_mem_view_t){ .ptr = plain, .size = n }, out, cap);
    wipe(plain, sizeof plain);
    if (!proven_is_ok(e)) wipe(out, cap);
    return e;
}
