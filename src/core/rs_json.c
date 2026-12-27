/* SPDX-License-Identifier: MIT */
#include "rs_json.h"

#include <string.h>

typedef struct {
    rs_json_doc_t *d;
    size_t         i;
    size_t         cap;    /* nodes there is room for */
    proven_err_t   err;
} rs_jp_t;

static bool rs_jp_fail(rs_jp_t *p, proven_err_t e) {
    if (proven_is_ok(p->err)) p->err = e;
    return false;
}

static int rs_jp_peek(const rs_jp_t *p) { return p->i < p->d->text.size ? p->d->text.ptr[p->i] : -1; }

static void rs_jp_blank(rs_jp_t *p) {
    int c;
    while ((c = rs_jp_peek(p)) == ' ' || c == '\t' || c == '\n' || c == '\r') ++p->i;
}

static bool rs_jp_node(rs_jp_t *p, rs_json_type_t type, uint32_t *at) {
    if (p->d->count >= p->cap) return rs_jp_fail(p, PROVEN_ERR_OUT_OF_BOUNDS);
    *at = p->d->count++;
    p->d->nodes[*at] = (rs_json_node_t){ .type = type, .start = (uint32_t)p->i };
    return true;
}

static int rs_hex4(const uint8_t *p, size_t left) {
    if (left < 4u) return -1;
    int v = 0;
    for (size_t i = 0u; i < 4u; ++i) {
        int c = p[i];
        int h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (h < 0) return -1;
        v = v * 16 + h;
    }
    return v;
}

/* One character of a string body at *i, as UTF-8 bytes; 0 when it is malformed. */
static size_t rs_json_char(const uint8_t *s, size_t end, size_t *i, uint8_t out[4]) {
    uint8_t c = s[(*i)++];
    if (c < 0x20u) return 0u;
    if (c != '\\') { out[0] = c; return 1u; }   /* the text is known to be UTF-8: byte by byte is right */
    if (*i >= end) return 0u;
    c = s[(*i)++];
    static const char from[] = "\"\\/bfnrt", to[] = "\"\\/\b\f\n\r\t";
    const char *at = c != 0u ? strchr(from, c) : nullptr;
    if (at != nullptr) { out[0] = (uint8_t)to[at - from]; return 1u; }
    int u = c == 'u' ? rs_hex4(s + *i, end - *i) : -1;
    if (u < 0) return 0u;
    *i += 4u;
    uint32_t cp = (uint32_t)u;
    if (cp >= 0xdc00u && cp <= 0xdfffu) return 0u;
    if (cp >= 0xd800u && cp <= 0xdbffu) {
        int lo = end - *i >= 6u && s[*i] == '\\' && s[*i + 1u] == 'u' ? rs_hex4(s + *i + 2u, 4u) : -1;
        if (lo < 0xdc00 || lo > 0xdfff) return 0u;
        *i += 6u;
        cp = 0x10000u + ((cp - 0xd800u) << 10) + ((uint32_t)lo - 0xdc00u);
    }
    if (cp < 0x80u) { out[0] = (uint8_t)cp; return 1u; }
    if (cp < 0x800u) { out[0] = (uint8_t)(0xc0u | cp >> 6); out[1] = (uint8_t)(0x80u | (cp & 0x3fu)); return 2u; }
    if (cp < 0x10000u) {
        out[0] = (uint8_t)(0xe0u | cp >> 12);
        out[1] = (uint8_t)(0x80u | (cp >> 6 & 0x3fu));
        out[2] = (uint8_t)(0x80u | (cp & 0x3fu));
        return 3u;
    }
    out[0] = (uint8_t)(0xf0u | cp >> 18);
    out[1] = (uint8_t)(0x80u | (cp >> 12 & 0x3fu));
    out[2] = (uint8_t)(0x80u | (cp >> 6 & 0x3fu));
    out[3] = (uint8_t)(0x80u | (cp & 0x3fu));
    return 4u;
}

static bool rs_jp_string(rs_jp_t *p) {
    if (rs_jp_peek(p) != '"') return rs_jp_fail(p, PROVEN_ERR_INVALID_FORMAT);
    ++p->i;
    uint32_t n = 0u;
    if (!rs_jp_node(p, RS_JSON_STRING, &n)) return false;
    const proven_u8str_view_t t = p->d->text;
    uint8_t u[4];
    while (p->i < t.size && t.ptr[p->i] != '"') {
        if (rs_json_char(t.ptr, t.size, &p->i, u) == 0u) return rs_jp_fail(p, PROVEN_ERR_INVALID_FORMAT);
    }
    if (p->i >= t.size) return rs_jp_fail(p, PROVEN_ERR_INVALID_FORMAT);
    p->d->nodes[n].end = (uint32_t)p->i++;
    p->d->nodes[n].next = p->d->count;
    return true;
}

static bool rs_jp_digits(rs_jp_t *p) {
    size_t from = p->i;
    while (rs_jp_peek(p) >= '0' && rs_jp_peek(p) <= '9') ++p->i;
    return p->i > from;
}

static bool rs_jp_number(rs_jp_t *p) {
    if (rs_jp_peek(p) == '-') ++p->i;
    if (rs_jp_peek(p) == '0') ++p->i;
    else if (!rs_jp_digits(p)) return false;
    if (rs_jp_peek(p) == '.') { ++p->i; if (!rs_jp_digits(p)) return false; }
    if (rs_jp_peek(p) == 'e' || rs_jp_peek(p) == 'E') {
        ++p->i;
        if (rs_jp_peek(p) == '+' || rs_jp_peek(p) == '-') ++p->i;
        if (!rs_jp_digits(p)) return false;
    }
    return true;
}

static bool rs_jp_word(rs_jp_t *p, const char *w) {
    size_t n = strlen(w);
    if (p->d->text.size - p->i < n || memcmp(p->d->text.ptr + p->i, w, n) != 0) return false;
    p->i += n;
    return true;
}

static bool rs_jp_value(rs_jp_t *p, uint32_t depth) {
    if (depth > RS_JSON_MAX_DEPTH) return rs_jp_fail(p, PROVEN_ERR_OUT_OF_BOUNDS);
    int c = rs_jp_peek(p);
    if (c == '"') return rs_jp_string(p);
    uint32_t n = 0u;
    bool ok;
    if (c == '{' || c == '[') {
        bool obj = c == '{';
        int close = obj ? '}' : ']';
        if (!rs_jp_node(p, obj ? RS_JSON_OBJECT : RS_JSON_ARRAY, &n)) return false;
        ++p->i;
        rs_jp_blank(p);
        ok = rs_jp_peek(p) == close;
        while (!ok) {
            if (obj) {
                if (!rs_jp_string(p)) return false;
                rs_jp_blank(p);
                if (rs_jp_peek(p) != ':') break;
                ++p->i;
                rs_jp_blank(p);
            }
            if (!rs_jp_value(p, depth + 1u)) return false;
            rs_jp_blank(p);
            ok = rs_jp_peek(p) == close;
            if (!ok && rs_jp_peek(p) != ',') break;
            if (!ok) { ++p->i; rs_jp_blank(p); }
        }
        if (ok) ++p->i;
    } else {
        bool word = c == 't' || c == 'f' || c == 'n';
        if (!rs_jp_node(p, c == 'n' ? RS_JSON_NULL : word ? RS_JSON_BOOL : RS_JSON_NUMBER, &n)) return false;
        ok = word ? rs_jp_word(p, c == 't' ? "true" : c == 'f' ? "false" : "null") : rs_jp_number(p);
    }
    if (!ok) return rs_jp_fail(p, PROVEN_ERR_INVALID_FORMAT);
    p->d->nodes[n].end = (uint32_t)p->i;
    p->d->nodes[n].next = p->d->count;
    return true;
}

proven_err_t rs_json_parse(proven_allocator_t alloc, proven_u8str_view_t text, rs_json_doc_t *out) {
    *out = (rs_json_doc_t){ .alloc = alloc, .text = text };
    if (text.size > RS_JSON_MAX_BYTES) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (text.size == 0u || !proven_is_ok(proven_utf8_validate(text, nullptr))) return PROVEN_ERR_INVALID_FORMAT;
    /* A node for each byte at most, and one for a value that is missing at the end. */
    size_t cap = text.size + 1u < RS_JSON_MAX_NODES ? text.size + 1u : RS_JSON_MAX_NODES;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, cap * sizeof(rs_json_node_t), alignof(rs_json_node_t));
    if (!proven_is_ok(m.err)) return m.err;
    out->nodes = (rs_json_node_t *)(void *)m.value.ptr;
    rs_jp_t p = { .d = out, .cap = cap, .err = PROVEN_OK };
    rs_jp_blank(&p);
    bool ok = rs_jp_value(&p, 1u);
    rs_jp_blank(&p);
    if (ok && p.i != text.size) ok = rs_jp_fail(&p, PROVEN_ERR_INVALID_FORMAT);
    if (!ok) rs_json_free(out);
    return p.err;
}

void rs_json_free(rs_json_doc_t *d) {
    if (d->nodes != nullptr) d->alloc.free_fn(d->alloc.ctx, d->nodes);
    d->nodes = nullptr;
    d->count = 0u;
}

bool rs_json_is(const rs_json_doc_t *d, uint32_t node, rs_json_type_t type) {
    return node < d->count && d->nodes[node].type == type;
}

uint32_t rs_json_first(const rs_json_doc_t *d, uint32_t parent) {
    if (!rs_json_is(d, parent, RS_JSON_ARRAY) && !rs_json_is(d, parent, RS_JSON_OBJECT)) return RS_JSON_NONE;
    return d->nodes[parent].next > parent + 1u ? parent + 1u : RS_JSON_NONE;
}

uint32_t rs_json_after(const rs_json_doc_t *d, uint32_t parent, uint32_t node) {
    if (node >= d->count || parent >= d->count) return RS_JSON_NONE;
    uint32_t n = d->nodes[node].next;
    return n < d->nodes[parent].next ? n : RS_JSON_NONE;
}

bool rs_json_str_is(const rs_json_doc_t *d, uint32_t node, const char *s) {
    if (!rs_json_is(d, node, RS_JSON_STRING)) return false;
    size_t i = d->nodes[node].start, end = d->nodes[node].end, left = strlen(s);
    uint8_t u[4];
    while (i < end) {
        size_t n = rs_json_char(d->text.ptr, end, &i, u);
        if (n == 0u || n > left || memcmp(u, s, n) != 0) return false;
        s += n;
        left -= n;
    }
    return left == 0u;
}

uint32_t rs_json_get(const rs_json_doc_t *d, uint32_t obj, const char *key) {
    if (!rs_json_is(d, obj, RS_JSON_OBJECT)) return RS_JSON_NONE;
    uint32_t found = RS_JSON_NONE;
    for (uint32_t k = rs_json_first(d, obj); k != RS_JSON_NONE; k = rs_json_after(d, obj, k + 1u)) {
        if (!rs_json_str_is(d, k, key)) continue;
        if (found != RS_JSON_NONE) return RS_JSON_NONE;
        found = k + 1u;
    }
    return found;
}

bool rs_json_text(const rs_json_doc_t *d, uint32_t node, char *dst, size_t cap) {
    if (!rs_json_is(d, node, RS_JSON_STRING) || cap == 0u) return false;
    size_t i = d->nodes[node].start, end = d->nodes[node].end, o = 0u;
    uint8_t u[4];
    while (i < end) {
        size_t n = rs_json_char(d->text.ptr, end, &i, u);
        if (n == 0u || u[0] == 0u || n >= cap - o) { dst[0] = '\0'; return false; }
        memcpy(dst + o, u, n);
        o += n;
    }
    dst[o] = '\0';
    return true;
}

bool rs_json_int(const rs_json_doc_t *d, uint32_t node, int64_t lo, int64_t hi, int64_t *out) {
    if (!rs_json_is(d, node, RS_JSON_NUMBER)) return false;
    proven_u8str_view_t v = rs_json_raw_view(d, node);
    bool neg = v.ptr[0] == '-';
    size_t i = neg ? 1u : 0u, digits = 0u;
    int64_t x = 0;
    for (; i < v.size && v.ptr[i] >= '0' && v.ptr[i] <= '9'; ++i) {
        if (++digits > 18u) return false;
        x = x * 10 + (v.ptr[i] - '0');
    }
    if (i < v.size && v.ptr[i] == '.') {
        for (++i; i < v.size && v.ptr[i] == '0'; ++i) {}
    }
    if (i != v.size) return false;
    if (neg) x = -x;
    if (x < lo || x > hi) return false;
    *out = x;
    return true;
}

bool rs_json_true(const rs_json_doc_t *d, uint32_t node) {
    return rs_json_is(d, node, RS_JSON_BOOL) && d->text.ptr[d->nodes[node].start] == 't';
}

proven_u8str_view_t rs_json_raw_view(const rs_json_doc_t *d, uint32_t node) {
    if (node >= d->count) return (proven_u8str_view_t){ 0 };
    const rs_json_node_t *n = &d->nodes[node];
    size_t q = n->type == RS_JSON_STRING ? 1u : 0u;
    return (proven_u8str_view_t){ .ptr = d->text.ptr + n->start - q, .size = n->end - n->start + 2u * q };
}
