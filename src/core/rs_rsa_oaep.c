/* SPDX-License-Identifier: MIT */
#include "rs_rsa_oaep.h"

#include "proven_crypto.h"

#include <string.h>

/* OID 1.2.840.113549.1.1.1 (rsaEncryption) */
static const uint8_t k_oid_rsa_encryption[] = {
    0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01
};

#define RS_U1024_LIMBS 32u

typedef struct {
    uint32_t w[RS_U1024_LIMBS]; /* little-endian 32-bit limbs */
} rs_u1024_t;

static void rs_u1024_from_be(rs_u1024_t *out, const uint8_t be[RS_RSA1024_BYTES]) {
    for (size_t i = 0; i < RS_U1024_LIMBS; ++i) {
        size_t off = RS_RSA1024_BYTES - 4u * (i + 1u);
        out->w[i] = ((uint32_t)be[off] << 24)
                  | ((uint32_t)be[off + 1] << 16)
                  | ((uint32_t)be[off + 2] << 8)
                  | (uint32_t)be[off + 3];
    }
}

static void rs_u1024_to_be(const rs_u1024_t *in, uint8_t be[RS_RSA1024_BYTES]) {
    for (size_t i = 0; i < RS_U1024_LIMBS; ++i) {
        size_t off = RS_RSA1024_BYTES - 4u * (i + 1u);
        uint32_t v = in->w[i];
        be[off]     = (uint8_t)((v >> 24) & 0xffu);
        be[off + 1] = (uint8_t)((v >> 16) & 0xffu);
        be[off + 2] = (uint8_t)((v >> 8) & 0xffu);
        be[off + 3] = (uint8_t)(v & 0xffu);
    }
}

static void rs_u1024_sub_mod(rs_u1024_t *a, uint32_t a_carry, const rs_u1024_t *n) {
    rs_u1024_t tmp;
    uint64_t borrow = 0u;
    for (size_t i = 0u; i < RS_U1024_LIMBS; ++i) {
        uint64_t diff = (uint64_t)a->w[i] - (uint64_t)n->w[i] - borrow;
        tmp.w[i] = (uint32_t)diff;
        borrow = (diff >> 63) & 1u;
    }
    uint32_t carry_nz = (a_carry | (0u - a_carry)) >> 31;
    uint32_t take = carry_nz | (uint32_t)(borrow ^ 1u);
    uint32_t mask = 0u - take;
    for (size_t i = 0u; i < RS_U1024_LIMBS; ++i) {
        a->w[i] = (a->w[i] & ~mask) | (tmp.w[i] & mask);
    }
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&tmp, .size = sizeof(tmp) });
}

static void rs_u1024_add_mod(rs_u1024_t *a, const rs_u1024_t *b, const rs_u1024_t *n) {
    uint64_t carry = 0;
    for (size_t i = 0; i < RS_U1024_LIMBS; ++i) {
        uint64_t sum = (uint64_t)a->w[i] + (uint64_t)b->w[i] + carry;
        a->w[i] = (uint32_t)sum;
        carry = sum >> 32;
    }
    rs_u1024_sub_mod(a, (uint32_t)carry, n);
}

static void rs_u1024_shl1_mod(rs_u1024_t *a, const rs_u1024_t *n) {
    uint32_t carry = 0;
    for (size_t i = 0; i < RS_U1024_LIMBS; ++i) {
        uint32_t next_carry = a->w[i] >> 31;
        a->w[i] = (a->w[i] << 1) | carry;
        carry = next_carry;
    }
    rs_u1024_sub_mod(a, carry, n);
}

static void rs_u1024_mul_mod(
    rs_u1024_t *out,
    const rs_u1024_t *a,
    const rs_u1024_t *b,
    const rs_u1024_t *n) {
    rs_u1024_t r = { 0 };
    rs_u1024_t tmp = { 0 };
    for (size_t i = RS_U1024_LIMBS; i > 0u; --i) {
        uint32_t limb = a->w[i - 1u];
        for (int bit = 31; bit >= 0; --bit) {
            rs_u1024_shl1_mod(&r, n);
            tmp = r;
            rs_u1024_add_mod(&tmp, b, n);
            uint32_t bit_on = (limb >> (unsigned)bit) & 1u;
            uint32_t mask = 0u - bit_on;
            for (size_t k = 0u; k < RS_U1024_LIMBS; ++k) {
                r.w[k] = (r.w[k] & ~mask) | (tmp.w[k] & mask);
            }
        }
    }
    *out = r;
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&tmp, .size = sizeof(tmp) });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&r, .size = sizeof(r) });
}

static void rs_u1024_pow_mod(
    rs_u1024_t *out,
    const rs_u1024_t *base,
    const uint8_t *exp_be,
    size_t exp_len,
    const rs_u1024_t *n) {
    rs_u1024_t acc = { 0 };
    acc.w[0] = 1u;

    rs_u1024_t cur = *base;
    rs_u1024_sub_mod(&cur, 0u, n);

    for (size_t byte_idx = 0; byte_idx < exp_len; ++byte_idx) {
        uint8_t byte_val = exp_be[byte_idx];
        for (int bit = 7; bit >= 0; --bit) {
            rs_u1024_mul_mod(&acc, &acc, &acc, n);
            if (((byte_val >> (unsigned)bit) & 1u) != 0u) {
                rs_u1024_mul_mod(&acc, &acc, &cur, n);
            }
        }
    }

    *out = acc;
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&acc, .size = sizeof(acc) });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&cur, .size = sizeof(cur) });
}

static void rs_mgf1_sha1(
    const uint8_t *seed,
    size_t seed_len,
    uint8_t *out_mask,
    size_t mask_len) {
    uint8_t ctr_be[4];
    uint8_t digest[PROVEN_SHA1_SIZE];
    proven_sha1_t ctx;
    uint32_t counter = 0;
    size_t pos = 0;

    while (pos < mask_len) {
        ctr_be[0] = (uint8_t)((counter >> 24) & 0xffu);
        ctr_be[1] = (uint8_t)((counter >> 16) & 0xffu);
        ctr_be[2] = (uint8_t)((counter >> 8) & 0xffu);
        ctr_be[3] = (uint8_t)(counter & 0xffu);

        proven_sha1_init(&ctx);
        proven_sha1_update(&ctx, (proven_mem_view_t){ .ptr = seed, .size = seed_len });
        proven_sha1_update(&ctx, (proven_mem_view_t){ .ptr = ctr_be, .size = sizeof(ctr_be) });
        proven_sha1_final(&ctx, digest);

        size_t remain = mask_len - pos;
        size_t take = remain < PROVEN_SHA1_SIZE ? remain : PROVEN_SHA1_SIZE;
        memcpy(out_mask + pos, digest, take);
        pos += take;
        ++counter;
    }
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&ctx, .size = sizeof(ctx) });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = digest, .size = sizeof(digest) });
}

proven_err_t rs_rsa1024_parse_spki(
    proven_mem_view_t spki_der,
    uint8_t out_n[RS_RSA1024_BYTES],
    uint8_t out_e[8],
    size_t *out_e_len) {
    if (spki_der.ptr == nullptr || spki_der.size == 0 ||
        out_n == nullptr || out_e == nullptr || out_e_len == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }

    proven_mem_view_t top = spki_der;
    proven_mem_view_t spki_seq = { 0 };
    proven_err_t err = proven_der_expect(&top, PROVEN_DER_SEQUENCE, &spki_seq);
    if (!proven_is_ok(err)) return err;
    for (size_t i = 0u; i < top.size; ++i) {
        if (top.ptr[i] != 0u) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
    }

    proven_mem_view_t alg_seq = { 0 };
    err = proven_der_expect(&spki_seq, PROVEN_DER_SEQUENCE, &alg_seq);
    if (!proven_is_ok(err)) return err;

    proven_mem_view_t oid = { 0 };
    err = proven_der_expect(&alg_seq, PROVEN_DER_OID, &oid);
    if (!proven_is_ok(err)) return err;
    if (!proven_der_oid_is(oid, (proven_mem_view_t){
            .ptr = k_oid_rsa_encryption, .size = sizeof(k_oid_rsa_encryption) })) {
        return PROVEN_ERR_UNSUPPORTED;
    }
    if (alg_seq.size > 0) {
        proven_mem_view_t null_param = { 0 };
        err = proven_der_expect(&alg_seq, PROVEN_DER_NULL, &null_param);
        if (!proven_is_ok(err) || null_param.size != 0 || alg_seq.size != 0) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
    }

    proven_mem_view_t pub_bits = { 0 };
    proven_u8 unused_bits = 0;
    err = proven_der_read_bits(&spki_seq, &pub_bits, &unused_bits);
    if (!proven_is_ok(err)) return err;
    if (unused_bits != 0 || spki_seq.size != 0) return PROVEN_ERR_INVALID_FORMAT;

    proven_mem_view_t rsa_seq = { 0 };
    err = proven_der_expect(&pub_bits, PROVEN_DER_SEQUENCE, &rsa_seq);
    if (!proven_is_ok(err) || pub_bits.size != 0) return PROVEN_ERR_INVALID_FORMAT;

    proven_mem_view_t mod_view = { 0 };
    err = proven_der_read_uint(&rsa_seq, &mod_view);
    if (!proven_is_ok(err)) return err;
    if (mod_view.size != RS_RSA1024_BYTES ||
        (mod_view.ptr[0] & 0x80u) == 0u ||
        (mod_view.ptr[RS_RSA1024_BYTES - 1u] & 1u) == 0u) {
        return PROVEN_ERR_UNSUPPORTED;
    }

    proven_mem_view_t exp_view = { 0 };
    err = proven_der_read_uint(&rsa_seq, &exp_view);
    if (!proven_is_ok(err) || rsa_seq.size != 0) return PROVEN_ERR_INVALID_FORMAT;
    if (exp_view.size == 0 || exp_view.size > 8u) {
        return PROVEN_ERR_UNSUPPORTED;
    }
    /* Reject exponent < 3 or even exponent */
    if ((exp_view.ptr[exp_view.size - 1u] & 1u) == 0u ||
        (exp_view.size == 1u && exp_view.ptr[0] < 3u)) {
        return PROVEN_ERR_UNSUPPORTED;
    }

    memcpy(out_n, mod_view.ptr, RS_RSA1024_BYTES);
    memset(out_e, 0, 8u);
    memcpy(out_e, exp_view.ptr, exp_view.size);
    *out_e_len = exp_view.size;
    return PROVEN_OK;
}

proven_err_t rs_rsa1024_oaep_sha1_encrypt_with_seed(
    proven_mem_view_t spki_der,
    proven_mem_view_t plaintext,
    const uint8_t seed[RS_OAEP_SHA1_SEED_BYTES],
    uint8_t out_cipher[RS_RSA1024_BYTES]) {
    if (seed == nullptr || out_cipher == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (plaintext.size > 0 && plaintext.ptr == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (plaintext.size > RS_OAEP_SHA1_MAX_PLAIN) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    uint8_t n_be[RS_RSA1024_BYTES];
    uint8_t e_be[8];
    size_t e_len = 0;
    proven_err_t err = rs_rsa1024_parse_spki(spki_der, n_be, e_be, &e_len);
    if (!proven_is_ok(err)) {
        return err;
    }

    /* DB = lHash(20) || PS(86 - mLen) || 0x01 || M(mLen) -> total 107 bytes */
    enum { DB_LEN = RS_RSA1024_BYTES - RS_OAEP_SHA1_SEED_BYTES - 1u }; /* 107 */
    uint8_t db[DB_LEN];
    uint8_t db_mask[DB_LEN];
    uint8_t seed_mask[RS_OAEP_SHA1_SEED_BYTES];
    uint8_t em[RS_RSA1024_BYTES];

    memset(db, 0, sizeof(db));
    proven_sha1((proven_mem_view_t){ .ptr = (const proven_byte_t *)"", .size = 0 }, db);
    size_t ps_len = RS_OAEP_SHA1_MAX_PLAIN - plaintext.size;
    db[PROVEN_SHA1_SIZE + ps_len] = 0x01u;
    if (plaintext.size > 0) {
        memcpy(db + PROVEN_SHA1_SIZE + ps_len + 1u, plaintext.ptr, plaintext.size);
    }

    rs_mgf1_sha1(seed, RS_OAEP_SHA1_SEED_BYTES, db_mask, DB_LEN);
    em[0] = 0x00u;
    for (size_t i = 0; i < DB_LEN; ++i) {
        em[1u + RS_OAEP_SHA1_SEED_BYTES + i] = (uint8_t)(db[i] ^ db_mask[i]);
    }

    rs_mgf1_sha1(em + 1u + RS_OAEP_SHA1_SEED_BYTES, DB_LEN, seed_mask, RS_OAEP_SHA1_SEED_BYTES);
    for (size_t i = 0; i < RS_OAEP_SHA1_SEED_BYTES; ++i) {
        em[1u + i] = (uint8_t)(seed[i] ^ seed_mask[i]);
    }

    rs_u1024_t n_val, em_val, c_val;
    rs_u1024_from_be(&n_val, n_be);
    rs_u1024_from_be(&em_val, em);
    rs_u1024_pow_mod(&c_val, &em_val, e_be, e_len, &n_val);
    rs_u1024_to_be(&c_val, out_cipher);

    proven_mem_wipe((proven_mem_mut_t){ .ptr = db, .size = sizeof(db) });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = db_mask, .size = sizeof(db_mask) });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = seed_mask, .size = sizeof(seed_mask) });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = em, .size = sizeof(em) });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&em_val, .size = sizeof(em_val) });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&c_val, .size = sizeof(c_val) });
    return PROVEN_OK;
}

proven_err_t rs_rsa1024_oaep_sha1_encrypt(
    proven_mem_view_t spki_der,
    proven_mem_view_t plaintext,
    uint8_t out_cipher[RS_RSA1024_BYTES]) {
    uint8_t seed[RS_OAEP_SHA1_SEED_BYTES];
    if (!proven_random_bytes(seed, sizeof(seed))) {
        return PROVEN_ERR_IO;
    }
    proven_err_t err = rs_rsa1024_oaep_sha1_encrypt_with_seed(spki_der, plaintext, seed, out_cipher);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = seed, .size = sizeof(seed) });
    return err;
}
