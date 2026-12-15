/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIRE_H
#define RUBRASPICE_WIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline uint16_t rs_get_u16_le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint16_t rs_get_u16_be(const uint8_t *p) {
    return ((uint16_t)p[0] << 8) | (uint16_t)p[1];
}

static inline uint32_t rs_get_u24_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 16)
        | ((uint32_t)p[1] << 8)
        | (uint32_t)p[2];
}

static inline uint32_t rs_get_u32_le(const uint8_t *p) {
    return (uint32_t)p[0]
        | ((uint32_t)p[1] << 8)
        | ((uint32_t)p[2] << 16)
        | ((uint32_t)p[3] << 24);
}

static inline uint32_t rs_get_u32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24)
        | ((uint32_t)p[1] << 16)
        | ((uint32_t)p[2] << 8)
        | (uint32_t)p[3];
}

static inline int32_t rs_get_i32_le(const uint8_t *p) {
    return (int32_t)rs_get_u32_le(p);
}

static inline uint64_t rs_get_u64_le(const uint8_t *p) {
    return (uint64_t)p[0]
        | ((uint64_t)p[1] << 8)
        | ((uint64_t)p[2] << 16)
        | ((uint64_t)p[3] << 24)
        | ((uint64_t)p[4] << 32)
        | ((uint64_t)p[5] << 40)
        | ((uint64_t)p[6] << 48)
        | ((uint64_t)p[7] << 56);
}

static inline uint64_t rs_get_u64_be(const uint8_t *p) {
    return ((uint64_t)p[0] << 56)
        | ((uint64_t)p[1] << 48)
        | ((uint64_t)p[2] << 40)
        | ((uint64_t)p[3] << 32)
        | ((uint64_t)p[4] << 24)
        | ((uint64_t)p[5] << 16)
        | ((uint64_t)p[6] << 8)
        | (uint64_t)p[7];
}

static inline void rs_put_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static inline void rs_put_u16_be(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)((v >> 8) & 0xffu);
    p[1] = (uint8_t)(v & 0xffu);
}

static inline void rs_put_u24_be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 16) & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)(v & 0xffu);
}

static inline void rs_put_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static inline void rs_put_u32_be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xffu);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static inline void rs_put_i32_le(uint8_t *p, int32_t v) {
    rs_put_u32_le(p, (uint32_t)v);
}

static inline void rs_put_u64_le(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
    p[4] = (uint8_t)((v >> 32) & 0xffu);
    p[5] = (uint8_t)((v >> 40) & 0xffu);
    p[6] = (uint8_t)((v >> 48) & 0xffu);
    p[7] = (uint8_t)((v >> 56) & 0xffu);
}

static inline void rs_put_u64_be(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t)((v >> 56) & 0xffu);
    p[1] = (uint8_t)((v >> 48) & 0xffu);
    p[2] = (uint8_t)((v >> 40) & 0xffu);
    p[3] = (uint8_t)((v >> 32) & 0xffu);
    p[4] = (uint8_t)((v >> 24) & 0xffu);
    p[5] = (uint8_t)((v >> 16) & 0xffu);
    p[6] = (uint8_t)((v >> 8) & 0xffu);
    p[7] = (uint8_t)(v & 0xffu);
}

/**
 * @brief Bounds-checked read cursor over an immutable byte slice.
 */
typedef struct {
    const uint8_t *ptr;
    size_t         size;
    size_t         pos;
} rs_wire_reader_t;

static inline rs_wire_reader_t rs_wire_reader_init(const uint8_t *ptr, size_t size) {
    if (ptr == nullptr) size = 0u;
    return (rs_wire_reader_t){ .ptr = ptr, .size = size, .pos = 0u };
}

static inline size_t rs_wire_reader_rem(const rs_wire_reader_t *r) {
    if (r == nullptr || r->pos > r->size) return 0u;
    return r->size - r->pos;
}

static inline bool rs_wire_reader_skip(rs_wire_reader_t *r, size_t n) {
    if (r == nullptr || n > rs_wire_reader_rem(r)) return false;
    r->pos += n;
    return true;
}

static inline bool rs_wire_reader_bytes(rs_wire_reader_t *r, size_t n, const uint8_t **out_ptr) {
    if (r == nullptr || n > rs_wire_reader_rem(r)) return false;
    if (n > 0u && r->ptr == nullptr) return false;
    if (out_ptr != nullptr) {
        *out_ptr = (n > 0u) ? (r->ptr + r->pos) : nullptr;
    }
    r->pos += n;
    return true;
}

static inline bool rs_wire_read_u8(rs_wire_reader_t *r, uint8_t *out) {
    const uint8_t *p = nullptr;
    if (!rs_wire_reader_bytes(r, 1u, &p)) return false;
    if (out != nullptr) *out = p[0];
    return true;
}

static inline bool rs_wire_read_u16_le(rs_wire_reader_t *r, uint16_t *out) {
    const uint8_t *p = nullptr;
    if (!rs_wire_reader_bytes(r, 2u, &p)) return false;
    if (out != nullptr) *out = rs_get_u16_le(p);
    return true;
}

static inline bool rs_wire_read_u16_be(rs_wire_reader_t *r, uint16_t *out) {
    const uint8_t *p = nullptr;
    if (!rs_wire_reader_bytes(r, 2u, &p)) return false;
    if (out != nullptr) *out = rs_get_u16_be(p);
    return true;
}

static inline bool rs_wire_read_u32_le(rs_wire_reader_t *r, uint32_t *out) {
    const uint8_t *p = nullptr;
    if (!rs_wire_reader_bytes(r, 4u, &p)) return false;
    if (out != nullptr) *out = rs_get_u32_le(p);
    return true;
}

static inline bool rs_wire_read_u32_be(rs_wire_reader_t *r, uint32_t *out) {
    const uint8_t *p = nullptr;
    if (!rs_wire_reader_bytes(r, 4u, &p)) return false;
    if (out != nullptr) *out = rs_get_u32_be(p);
    return true;
}

static inline bool rs_wire_read_i32_le(rs_wire_reader_t *r, int32_t *out) {
    const uint8_t *p = nullptr;
    if (!rs_wire_reader_bytes(r, 4u, &p)) return false;
    if (out != nullptr) *out = rs_get_i32_le(p);
    return true;
}

static inline bool rs_wire_read_u64_le(rs_wire_reader_t *r, uint64_t *out) {
    const uint8_t *p = nullptr;
    if (!rs_wire_reader_bytes(r, 8u, &p)) return false;
    if (out != nullptr) *out = rs_get_u64_le(p);
    return true;
}

static inline bool rs_wire_read_u64_be(rs_wire_reader_t *r, uint64_t *out) {
    const uint8_t *p = nullptr;
    if (!rs_wire_reader_bytes(r, 8u, &p)) return false;
    if (out != nullptr) *out = rs_get_u64_be(p);
    return true;
}

#endif /* RUBRASPICE_WIRE_H */
