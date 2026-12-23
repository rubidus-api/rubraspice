/* SPDX-License-Identifier: MIT */
#include "rs_dns.h"

#include <string.h>

enum { WIRE_NAME = 255, MAX_CNAMES = 8, TYPE_A = 1, TYPE_CNAME = 5, CLASS_IN = 1 };

static uint8_t lower(uint8_t c) { return c >= 'A' && c <= 'Z' ? (uint8_t)(c + 32u) : c; }
static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }

/* A name as length-prefixed labels, lower case; its length, 0 when it is not a host name. */
static size_t to_wire(proven_u8str_view_t s, uint8_t out[WIRE_NAME]) {
    if (s.ptr == nullptr) return 0u;
    if (s.size > 0u && s.ptr[s.size - 1u] == '.') --s.size;
    if (s.size == 0u || s.size > RS_DNS_NAME_MAX) return 0u;
    size_t n = 0u, at = n++, len = 0u;
    bool digits = true;
    for (size_t i = 0u; i <= s.size; ++i) {
        uint8_t c = i < s.size ? lower(s.ptr[i]) : (uint8_t)'.';
        if (c == '.') {
            if (len == 0u || len > 63u) return 0u;
            out[at] = (uint8_t)len;
            if (i == s.size) break;
            at = n++;
            len = 0u;
            digits = true;
            continue;
        }
        bool digit = c >= '0' && c <= '9';
        if (!digit && !(c >= 'a' && c <= 'z') && c != '-' && c != '_') return 0u;
        digits = digits && digit;
        out[n++] = c;
        ++len;
    }
    if (digits) return 0u;
    out[n++] = 0u;
    return n;
}

/* Reads the name at *pos, following compression pointers, which may only go back. */
static bool read_name(const uint8_t *m, size_t len, size_t *pos, uint8_t out[WIRE_NAME], size_t *out_len) {
    size_t p = *pos, n = 0u, limit = *pos;
    bool jumped = false;
    for (;;) {
        if (p >= len) return false;
        uint8_t c = m[p];
        if ((c & 0xc0u) == 0xc0u) {
            if (p + 2u > len) return false;
            size_t to = be16(m + p) & 0x3fffu;
            if (to >= limit) return false;
            if (!jumped) *pos = p + 2u;
            jumped = true;
            p = limit = to;
            continue;
        }
        if (c > 63u || p + 1u + c > len || n + 1u + c > WIRE_NAME) return false;
        out[n++] = c;
        for (size_t i = 1u; i <= c; ++i) out[n++] = lower(m[p + i]);
        p += 1u + c;
        if (c == 0u) break;
    }
    if (!jumped) *pos = p;
    *out_len = n;
    return true;
}

bool rs_dns_name_ok(proven_u8str_view_t name) {
    uint8_t w[WIRE_NAME];
    return to_wire(name, w) != 0u;
}

size_t rs_dns_query(proven_u8str_view_t name, uint16_t id, uint8_t *out, size_t cap) {
    uint8_t w[WIRE_NAME];
    size_t n = to_wire(name, w);
    if (n == 0u || out == nullptr || cap < 12u + n + 4u) return 0u;
    const uint8_t head[12] = { (uint8_t)(id >> 8), (uint8_t)id, 0x01u, 0u, 0u, 1u };   /* recursion desired, one question */
    memcpy(out, head, sizeof(head));
    memcpy(out + 12, w, n);
    const uint8_t tail[4] = { 0u, TYPE_A, 0u, CLASS_IN };
    memcpy(out + 12u + n, tail, sizeof(tail));
    return 12u + n + 4u;
}

proven_err_t rs_dns_answer(const uint8_t *m, size_t len, proven_u8str_view_t name, uint16_t id,
                           uint32_t *ips, size_t cap, size_t *count) {
    if (m == nullptr || ips == nullptr || cap == 0u || count == nullptr) return PROVEN_ERR_INVALID_ARG;
    *count = 0u;
    uint8_t want[WIRE_NAME], got[WIRE_NAME];
    size_t want_n = to_wire(name, want), got_n = 0u, pos = 12u;
    if (want_n == 0u) return PROVEN_ERR_INVALID_ARG;
    if (len < 12u || be16(m) != id || (m[2] & 0xf8u) != 0x80u || be16(m + 4) != 1u) return PROVEN_ERR_INVALID_FORMAT;
    if (!read_name(m, len, &pos, got, &got_n) || pos + 4u > len || got_n != want_n || memcmp(got, want, want_n) != 0 ||
        be16(m + pos) != TYPE_A || be16(m + pos + 2u) != CLASS_IN) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    const size_t answers = pos + 4u;
    const uint32_t rcode = m[3] & 15u, records = be16(m + 6);
    if (rcode == 3u) return PROVEN_ERR_NOT_FOUND;
    if (rcode != 0u || (m[2] & 2u) != 0u) return PROVEN_ERR_IO;   /* refused, failed, or cut short (over TCP: broken) */

    /* The addresses of the name asked for, else of the name it stands for, and so on. */
    for (int hop = 0; hop <= MAX_CNAMES; ++hop) {
        uint8_t next[WIRE_NAME];
        size_t next_n = 0u;
        pos = answers;
        for (uint32_t i = 0u; i < records; ++i) {
            if (!read_name(m, len, &pos, got, &got_n) || pos + 10u > len) return PROVEN_ERR_INVALID_FORMAT;
            uint32_t type = be16(m + pos), cls = be16(m + pos + 2u), size = be16(m + pos + 8u);
            size_t data = pos + 10u;
            if (data + size > len) return PROVEN_ERR_INVALID_FORMAT;
            pos = data + size;
            if (cls != CLASS_IN || got_n != want_n || memcmp(got, want, want_n) != 0) continue;
            if (type == TYPE_A) {
                if (size != 4u) return PROVEN_ERR_INVALID_FORMAT;
                if (*count < cap) ips[(*count)++] = be16(m + data) << 16 | be16(m + data + 2u);
            } else if (type == TYPE_CNAME && next_n == 0u) {
                size_t at = data;
                if (!read_name(m, len, &at, next, &next_n) || at != pos) return PROVEN_ERR_INVALID_FORMAT;
            }
        }
        if (*count > 0u) return PROVEN_OK;
        if (next_n == 0u) return PROVEN_ERR_NOT_FOUND;
        memcpy(want, next, next_n);
        want_n = next_n;
    }
    return PROVEN_ERR_NOT_FOUND;   /* a chain too long, or a circle */
}
