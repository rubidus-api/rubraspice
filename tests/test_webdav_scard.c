/* SPDX-License-Identifier: MIT */
#include "test_webdav_scard.h"

#include "proven.h"
#include "rs_settings.h"
#include "rs_smartcard.h"
#include "rs_webdav.h"
#include "rs_wire.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ASSERT_TRUE(expr)                                                          \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);        \
            return 1;                                                              \
        }                                                                          \
    } while (0)

typedef struct {
    int64_t cid;
    uint8_t data[4096];
    size_t  len;
    size_t  frame_count;
} test_mux_cap_t;

static proven_err_t test_demux_cb(void *ctx, int64_t cid, proven_mem_view_t payload) {
    test_mux_cap_t *c = (test_mux_cap_t *)ctx;
    c->cid = cid;
    ++c->frame_count;
    if (payload.size > 0u && c->len + payload.size <= sizeof(c->data)) {
        memcpy(c->data + c->len, payload.ptr, payload.size);
        c->len += payload.size;
    }
    return PROVEN_OK;
}

static int test_port_init_and_mux(void) {
    static const char k_pname[] = "org.spice-space.webdav.0";
    uint8_t pinit[9u + sizeof(k_pname)];
    rs_put_u32_le(pinit + 0u, (uint32_t)sizeof(k_pname));
    rs_put_u32_le(pinit + 4u, 9u);
    pinit[8u] = 1u;
    memcpy(pinit + 9u, k_pname, sizeof(k_pname));

    char parsed[128];
    bool opened = false;
    ASSERT_TRUE(proven_is_ok(rs_spice_port_parse_init(
        (proven_mem_view_t){ .ptr = pinit, .size = sizeof(pinit) },
        parsed, sizeof(parsed), &opened)));
    ASSERT_TRUE(opened && strcmp(parsed, k_pname) == 0);

    /* Out-of-bounds offset rejected */
    rs_put_u32_le(pinit + 4u, 5u);
    ASSERT_TRUE(!proven_is_ok(rs_spice_port_parse_init(
        (proven_mem_view_t){ .ptr = pinit, .size = sizeof(pinit) },
        parsed, sizeof(parsed), &opened)));

    /* Mux encode + 1-byte split demux across payload + EOF close */
    uint8_t f1[64], f2[64];
    size_t l1 = 0u, l2 = 0u;
    ASSERT_TRUE(proven_is_ok(rs_webdav_mux_encode_frame(
        42, (proven_mem_view_t){ .ptr = (const uint8_t *)"Hello", .size = 5u },
        f1, sizeof(f1), &l1)));
    ASSERT_TRUE(proven_is_ok(rs_webdav_mux_encode_frame(
        42, (proven_mem_view_t){ .ptr = nullptr, .size = 0u },
        f2, sizeof(f2), &l2)));

    uint8_t joined[128];
    memcpy(joined, f1, l1);
    memcpy(joined + l1, f2, l2);

    rs_webdav_demux_t demux;
    rs_webdav_demux_init(&demux, proven_heap_allocator());
    test_mux_cap_t cap = { 0 };
    for (size_t i = 0u; i < l1 + l2; ++i) {
        ASSERT_TRUE(proven_is_ok(rs_webdav_demux_feed(
            &demux, (proven_mem_view_t){ .ptr = &joined[i], .size = 1u },
            test_demux_cb, &cap)));
    }
    rs_webdav_demux_destroy(&demux);
    ASSERT_TRUE(cap.frame_count == 2u);
    ASSERT_TRUE(cap.cid == 42 && cap.len == 5u && memcmp(cap.data, "Hello", 5u) == 0);
    return 0;
}

static int test_webdav_path_jail(void) {
    char rel[512];
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/../etc/passwd", rel, sizeof(rel))));
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/%2e%2e/x", rel, sizeof(rel))));
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/a\\b", rel, sizeof(rel))));
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/a%00b", rel, sizeof(rel))));
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/CON", rel, sizeof(rel))));
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/com1.txt", rel, sizeof(rel))));
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/foo:stream", rel, sizeof(rel))));
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/bar.", rel, sizeof(rel))));
    /* H-24: trailing spaces before extension, COM0/LPT0, superscript COM/LPT */
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/CON .txt", rel, sizeof(rel))));
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/NUL   .dat", rel, sizeof(rel))));
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/COM0", rel, sizeof(rel))));
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/LPT0", rel, sizeof(rel))));
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/com0.bin", rel, sizeof(rel))));
    ASSERT_TRUE(!proven_is_ok(rs_webdav_normalize_path("/COM\xC2\xB9.txt", rel, sizeof(rel))));

    ASSERT_TRUE(proven_is_ok(rs_webdav_normalize_path("/", rel, sizeof(rel))));
    ASSERT_TRUE(rel[0] == '\0');
    ASSERT_TRUE(proven_is_ok(rs_webdav_normalize_path("/ok/./sub%20dir/a.txt?v=1", rel, sizeof(rel))));
    ASSERT_TRUE(strcmp(rel, "ok/sub dir/a.txt") == 0);
    ASSERT_TRUE(proven_is_ok(rs_webdav_extract_dest_path("http://127.0.0.1:9843/dir/dst.bin", rel, sizeof(rel))));
    ASSERT_TRUE(strcmp(rel, "dir/dst.bin") == 0);
    return 0;
}

typedef struct {
    bool     used;
    char     rel[128];
    bool     is_dir;
    uint8_t  data[256];
    size_t   size;
} mock_wd_node_t;

typedef struct {
    mock_wd_node_t nodes[16];
    char           out_http[8192];
    size_t         out_len;
    bool           saw_close;
} mock_wd_env_t;

typedef struct {
    char   rel[128];
    size_t pos;
    uint8_t buf[256];
} mock_put_t;

static mock_wd_node_t *mock_find(mock_wd_env_t *e, const char *rel) {
    for (size_t i = 0u; i < 16u; ++i) {
        if (e->nodes[i].used && strcmp(e->nodes[i].rel, rel) == 0) return &e->nodes[i];
    }
    return nullptr;
}

static proven_err_t mock_stat(void *ctx, const char *rel, rs_webdav_entry_t *out) {
    mock_wd_env_t *e = (mock_wd_env_t *)ctx;
    if (rel[0] == '\0') {
        memset(out, 0, sizeof(*out));
        out->is_dir = true;
        out->mtime_unix = 1700000000;
        return PROVEN_OK;
    }
    mock_wd_node_t *n = mock_find(e, rel);
    if (n == nullptr) return PROVEN_ERR_NOT_FOUND;
    const char *sl = strrchr(rel, '/');
    snprintf(out->name, sizeof(out->name), "%s", sl != nullptr ? sl + 1u : rel);
    out->is_dir = n->is_dir;
    out->size = n->size;
    out->mtime_unix = 1700000000;
    return PROVEN_OK;
}

static proven_err_t mock_list_dir(void *ctx, const char *rel, rs_webdav_entry_t *out, size_t cap, size_t *out_n) {
    mock_wd_env_t *e = (mock_wd_env_t *)ctx;
    *out_n = 0u;
    size_t plen = strlen(rel);
    for (size_t i = 0u; i < 16u && *out_n < cap; ++i) {
        if (!e->nodes[i].used || e->nodes[i].rel[0] == '\0') continue;
        const char *cand = nullptr;
        if (plen == 0u) {
            if (strchr(e->nodes[i].rel, '/') == nullptr) cand = e->nodes[i].rel;
        } else if (strncmp(e->nodes[i].rel, rel, plen) == 0 && e->nodes[i].rel[plen] == '/') {
            const char *sub = e->nodes[i].rel + plen + 1u;
            if (strchr(sub, '/') == nullptr) cand = sub;
        }
        if (cand != nullptr) {
            snprintf(out[*out_n].name, sizeof(out[*out_n].name), "%s", cand);
            out[*out_n].is_dir = e->nodes[i].is_dir;
            out[*out_n].size = e->nodes[i].size;
            out[*out_n].mtime_unix = 1700000000;
            ++(*out_n);
        }
    }
    return PROVEN_OK;
}

static proven_err_t mock_get_open(void *ctx, const char *rel, void **out_h, rs_webdav_entry_t *out_st) {
    mock_wd_env_t *e = (mock_wd_env_t *)ctx;
    mock_wd_node_t *n = mock_find(e, rel);
    if (n == nullptr) return PROVEN_ERR_NOT_FOUND;
    *out_h = n;
    return mock_stat(ctx, rel, out_st);
}

static proven_err_t mock_get_read(void *ctx, void *h, uint64_t off, uint8_t *buf, size_t want, size_t *got) {
    (void)ctx;
    const mock_wd_node_t *n = (const mock_wd_node_t *)h;
    if (off >= n->size) { *got = 0u; return PROVEN_OK; }
    size_t avail = n->size - (size_t)off;
    size_t take = (avail < want) ? avail : want;
    memcpy(buf, n->data + off, take);
    *got = take;
    return PROVEN_OK;
}

static void mock_get_close(void *ctx, void *h) {
    (void)ctx;
    (void)h;
}

static proven_err_t mock_put_open(void *ctx, const char *rel, void **out_h, bool *out_existed) {
    mock_wd_env_t *e = (mock_wd_env_t *)ctx;
    *out_existed = (mock_find(e, rel) != nullptr);
    mock_put_t *p = (mock_put_t *)calloc(1u, sizeof(*p));
    snprintf(p->rel, sizeof(p->rel), "%s", rel);
    *out_h = p;
    return PROVEN_OK;
}

static proven_err_t mock_put_write(void *ctx, void *h, const uint8_t *d, size_t len) {
    (void)ctx;
    mock_put_t *p = (mock_put_t *)h;
    if (p->pos + len > sizeof(p->buf)) return PROVEN_ERR_OUT_OF_BOUNDS;
    memcpy(p->buf + p->pos, d, len);
    p->pos += len;
    return PROVEN_OK;
}

static proven_err_t mock_put_close(void *ctx, void *h, bool commit) {
    mock_wd_env_t *e = (mock_wd_env_t *)ctx;
    mock_put_t *p = (mock_put_t *)h;
    if (commit) {
        mock_wd_node_t *n = mock_find(e, p->rel);
        if (n == nullptr) {
            for (size_t i = 0u; i < 16u; ++i) {
                if (!e->nodes[i].used) { n = &e->nodes[i]; break; }
            }
        }
        if (n != nullptr) {
            n->used = true;
            n->is_dir = false;
            snprintf(n->rel, sizeof(n->rel), "%s", p->rel);
            memcpy(n->data, p->buf, p->pos);
            n->size = p->pos;
        }
    }
    free(p);
    return PROVEN_OK;
}

static proven_err_t mock_mkdir(void *ctx, const char *rel) {
    mock_wd_env_t *e = (mock_wd_env_t *)ctx;
    if (mock_find(e, rel) != nullptr) return PROVEN_ERR_EXISTS;
    for (size_t i = 0u; i < 16u; ++i) {
        if (!e->nodes[i].used) {
            e->nodes[i].used = true;
            e->nodes[i].is_dir = true;
            snprintf(e->nodes[i].rel, sizeof(e->nodes[i].rel), "%s", rel);
            return PROVEN_OK;
        }
    }
    return PROVEN_ERR_OUT_OF_BOUNDS;
}

static proven_err_t mock_remove(void *ctx, const char *rel) {
    mock_wd_env_t *e = (mock_wd_env_t *)ctx;
    mock_wd_node_t *n = mock_find(e, rel);
    if (n == nullptr) return PROVEN_ERR_NOT_FOUND;
    n->used = false;
    return PROVEN_OK;
}

static proven_err_t mock_move(void *ctx, const char *src, const char *dst, bool ov) {
    (void)ov;
    mock_wd_env_t *e = (mock_wd_env_t *)ctx;
    mock_wd_node_t *n = mock_find(e, src);
    if (n == nullptr) return PROVEN_ERR_NOT_FOUND;
    snprintf(n->rel, sizeof(n->rel), "%s", dst);
    return PROVEN_OK;
}

static proven_err_t mock_copy(void *ctx, const char *src, const char *dst, bool ov) {
    (void)ov;
    mock_wd_env_t *e = (mock_wd_env_t *)ctx;
    mock_wd_node_t *n = mock_find(e, src);
    if (n == nullptr) return PROVEN_ERR_NOT_FOUND;
    for (size_t i = 0u; i < 16u; ++i) {
        if (!e->nodes[i].used) {
            e->nodes[i] = *n;
            snprintf(e->nodes[i].rel, sizeof(e->nodes[i].rel), "%s", dst);
            return PROVEN_OK;
        }
    }
    return PROVEN_ERR_OUT_OF_BOUNDS;
}

static proven_err_t mock_tx_mux(void *ctx, proven_mem_view_t mux_frame) {
    mock_wd_env_t *e = (mock_wd_env_t *)ctx;
    if (mux_frame.size < RS_WEBDAV_MUX_HDR_BYTES) return PROVEN_ERR_INVALID_FORMAT;
    uint16_t sz = rs_get_u16_le(mux_frame.ptr + 8u);
    if (sz == 0u) {
        e->saw_close = true;
        return PROVEN_OK;
    }
    if (e->out_len + sz < sizeof(e->out_http)) {
        memcpy(e->out_http + e->out_len, mux_frame.ptr + RS_WEBDAV_MUX_HDR_BYTES, sz);
        e->out_len += sz;
        e->out_http[e->out_len] = '\0';
    }
    return PROVEN_OK;
}

static int test_webdav_http_methods(void) {
    mock_wd_env_t *env = (mock_wd_env_t *)calloc(1u, sizeof(*env));
    ASSERT_TRUE(env != nullptr);
    env->nodes[0].used = true;
    snprintf(env->nodes[0].rel, sizeof(env->nodes[0].rel), "a&b'c.txt");
    memcpy(env->nodes[0].data, "0123456789", 10u);
    env->nodes[0].size = 10u;

    rs_webdav_fs_t fs = {
        .ctx = env,
        .stat = mock_stat,
        .list_dir = mock_list_dir,
        .get_open = mock_get_open,
        .get_read = mock_get_read,
        .get_close = mock_get_close,
        .put_open = mock_put_open,
        .put_write = mock_put_write,
        .put_close = mock_put_close,
        .mkdir = mock_mkdir,
        .remove = mock_remove,
        .move = mock_move,
        .copy = mock_copy,
    };

    rs_webdav_server_t srv;
    rs_webdav_server_init(&srv, proven_heap_allocator(), &fs, false, mock_tx_mux, env);

    /* PROPFIND Depth: 1 + XML escaping */
    static const char k_pf[] = "PROPFIND / HTTP/1.1\r\nHost: localhost\r\nDepth: 1\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 1, (proven_mem_view_t){ .ptr = (const uint8_t *)k_pf, .size = sizeof(k_pf) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "207 Multi-Status") != nullptr);
    ASSERT_TRUE(strstr(env->out_http, "a&amp;b&apos;c.txt") != nullptr);
    ASSERT_TRUE(env->saw_close);

    /* GET Range: bytes=2-5 -> 206 Partial Content "2345" */
    env->out_len = 0u;
    env->saw_close = false;
    static const char k_get[] = "GET /a%26b%27c.txt HTTP/1.1\r\nRange: bytes=2-5\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 2, (proven_mem_view_t){ .ptr = (const uint8_t *)k_get, .size = sizeof(k_get) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "206 Partial Content") != nullptr);
    ASSERT_TRUE(strstr(env->out_http, "Content-Range: bytes 2-5/10") != nullptr);
    ASSERT_TRUE(strstr(env->out_http, "\r\n\r\n2345") != nullptr);

    /* PUT streaming + chunked PUT */
    env->out_len = 0u;
    static const char k_put_h[] = "PUT /up.txt HTTP/1.1\r\nContent-Length: 5\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 3, (proven_mem_view_t){ .ptr = (const uint8_t *)k_put_h, .size = sizeof(k_put_h) - 1u })));
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 3, (proven_mem_view_t){ .ptr = (const uint8_t *)"ABCDE", .size = 5u })));
    ASSERT_TRUE(strstr(env->out_http, "201 Created") != nullptr);

    env->out_len = 0u;
    static const char k_put_c[] =
        "PUT /chunk.txt HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 4, (proven_mem_view_t){ .ptr = (const uint8_t *)k_put_c, .size = sizeof(k_put_c) - 1u })));
    mock_wd_node_t *cn = mock_find(env, "chunk.txt");
    ASSERT_TRUE(cn != nullptr && cn->size == 5u && memcmp(cn->data, "abcde", 5u) == 0);

    /* MOVE & COPY + traversal rejection */
    env->out_len = 0u;
    static const char k_mv_bad[] = "MOVE /up.txt HTTP/1.1\r\nDestination: http://h/../bad.txt\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 5, (proven_mem_view_t){ .ptr = (const uint8_t *)k_mv_bad, .size = sizeof(k_mv_bad) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "403 Forbidden") != nullptr);

    env->out_len = 0u;
    static const char k_cp_ok[] = "COPY /up.txt HTTP/1.1\r\nDestination: http://localhost:9843/cp.txt\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 6, (proven_mem_view_t){ .ptr = (const uint8_t *)k_cp_ok, .size = sizeof(k_cp_ok) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "201 Created") != nullptr);
    ASSERT_TRUE(mock_find(env, "cp.txt") != nullptr);

    /* DELETE root forbidden, DELETE /cp.txt -> 204 */
    env->out_len = 0u;
    static const char k_del_root[] = "DELETE / HTTP/1.1\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 7, (proven_mem_view_t){ .ptr = (const uint8_t *)k_del_root, .size = sizeof(k_del_root) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "403 Forbidden") != nullptr);

    env->out_len = 0u;
    static const char k_del_ok[] = "DELETE /cp.txt HTTP/1.1\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 8, (proven_mem_view_t){ .ptr = (const uint8_t *)k_del_ok, .size = sizeof(k_del_ok) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "204 No Content") != nullptr);

    /* Read-only mode blocks PUT/MKCOL */
    rs_webdav_server_destroy(&srv);
    rs_webdav_server_init(&srv, proven_heap_allocator(), &fs, true, mock_tx_mux, env);
    env->out_len = 0u;
    static const char k_mk_ro[] = "MKCOL /rodir HTTP/1.1\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 9, (proven_mem_view_t){ .ptr = (const uint8_t *)k_mk_ro, .size = sizeof(k_mk_ro) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "403 Forbidden") != nullptr);

    rs_webdav_server_destroy(&srv);
    free(env);
    return 0;
}

typedef struct {
    size_t   put_bytes;
    uint32_t put_hash;
    bool     put_committed;
    size_t   open_count;
    size_t   read_count;
    size_t   close_count;
    size_t   stream_file_size;
    char     out_http[512];
    size_t   out_len;
    size_t   rx_body_bytes;
} stream_wd_env_t;

static proven_err_t stream_get_open(
    void *ctx, const char *rel, void **out_h, rs_webdav_entry_t *out_st) {
    (void)rel;
    stream_wd_env_t *se = (stream_wd_env_t *)ctx;
    ++se->open_count;
    *out_h = se;
    memset(out_st, 0, sizeof(*out_st));
    out_st->size = se->stream_file_size;
    out_st->mtime_unix = 1700000000;
    return PROVEN_OK;
}

static proven_err_t stream_get_read(
    void *ctx, void *h, uint64_t off, uint8_t *buf, size_t want, size_t *out_read) {
    (void)h;
    stream_wd_env_t *se = (stream_wd_env_t *)ctx;
    ++se->read_count;
    if (off >= se->stream_file_size) {
        *out_read = 0u;
        return PROVEN_OK;
    }
    size_t avail = se->stream_file_size - (size_t)off;
    size_t take = (avail < want) ? avail : want;
    for (size_t i = 0u; i < take; ++i) {
        buf[i] = (uint8_t)(((off + i) * 31u + 7u) & 0xffu);
    }
    *out_read = take;
    return PROVEN_OK;
}

static void stream_get_close(void *ctx, void *h) {
    (void)h;
    stream_wd_env_t *se = (stream_wd_env_t *)ctx;
    ++se->close_count;
}

static proven_err_t stream_put_open(
    void *ctx, const char *rel, void **out_h, bool *out_existed) {
    (void)rel;
    stream_wd_env_t *se = (stream_wd_env_t *)ctx;
    *out_existed = false;
    se->put_bytes = 0u;
    se->put_hash = 2166136261u;
    se->put_committed = false;
    *out_h = se;
    return PROVEN_OK;
}

static proven_err_t stream_put_write(
    void *ctx, void *h, const uint8_t *data, size_t len) {
    (void)h;
    stream_wd_env_t *se = (stream_wd_env_t *)ctx;
    for (size_t i = 0u; i < len; ++i) {
        se->put_hash = (se->put_hash ^ (uint32_t)data[i]) * 16777619u;
    }
    se->put_bytes += len;
    return PROVEN_OK;
}

static proven_err_t stream_put_close(void *ctx, void *h, bool commit) {
    (void)h;
    stream_wd_env_t *se = (stream_wd_env_t *)ctx;
    se->put_committed = commit;
    return PROVEN_OK;
}

static proven_err_t stream_tx_mux(void *ctx, proven_mem_view_t mux_frame) {
    stream_wd_env_t *se = (stream_wd_env_t *)ctx;
    if (mux_frame.size < RS_WEBDAV_MUX_HDR_BYTES) return PROVEN_ERR_INVALID_FORMAT;
    uint16_t sz = rs_get_u16_le(mux_frame.ptr + 8u);
    if (sz == 0u) return PROVEN_OK;
    const char *p = (const char *)(mux_frame.ptr + RS_WEBDAV_MUX_HDR_BYTES);
    if (se->out_len == 0u) {
        size_t cp = (sz < sizeof(se->out_http) - 1u) ? sz : (sizeof(se->out_http) - 1u);
        memcpy(se->out_http, p, cp);
        se->out_http[cp] = '\0';
        se->out_len = cp;
    } else {
        se->rx_body_bytes += sz;
    }
    return PROVEN_OK;
}

static int test_webdav_hardening_4b(void) {
    mock_wd_env_t *env = (mock_wd_env_t *)calloc(1u, sizeof(*env));
    ASSERT_TRUE(env != nullptr);
    env->nodes[0].used = true;
    snprintf(env->nodes[0].rel, sizeof(env->nodes[0].rel), "file.bin");
    memcpy(env->nodes[0].data, "0123456789", 10u);
    env->nodes[0].size = 10u;

    rs_webdav_fs_t fs = {
        .ctx = env,
        .stat = mock_stat,
        .list_dir = mock_list_dir,
        .get_open = mock_get_open,
        .get_read = mock_get_read,
        .get_close = mock_get_close,
        .put_open = mock_put_open,
        .put_write = mock_put_write,
        .put_close = mock_put_close,
        .mkdir = mock_mkdir,
        .remove = mock_remove,
        .move = mock_move,
        .copy = mock_copy,
    };

    rs_webdav_server_t srv;
    rs_webdav_server_init(&srv, proven_heap_allocator(), &fs, false, mock_tx_mux, env);

    /* H-22: Duplicate Content-Length -> 400 Bad Request */
    static const char k_dup_cl[] =
        "PUT /dup.txt HTTP/1.1\r\nContent-Length: 3\r\nContent-Length: 3\r\n\r\nabc";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 10, (proven_mem_view_t){ .ptr = (const uint8_t *)k_dup_cl, .size = sizeof(k_dup_cl) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "400 Bad Request") != nullptr);
    ASSERT_TRUE(mock_find(env, "dup.txt") == nullptr);

    /* H-22: TE + CL smuggling -> 400 Bad Request */
    env->out_len = 0u;
    static const char k_te_cl[] =
        "PUT /smug.txt HTTP/1.1\r\nTransfer-Encoding: chunked\r\nContent-Length: 3\r\n\r\n0\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 11, (proven_mem_view_t){ .ptr = (const uint8_t *)k_te_cl, .size = sizeof(k_te_cl) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "400 Bad Request") != nullptr);

    /* H-22: Unsupported Transfer-Encoding -> 501, must NOT overwrite existing file */
    env->out_len = 0u;
    static const char k_bad_te[] =
        "PUT /file.bin HTTP/1.1\r\nTransfer-Encoding: gzip\r\n\r\nabc";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 12, (proven_mem_view_t){ .ptr = (const uint8_t *)k_bad_te, .size = sizeof(k_bad_te) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "501 Not Implemented") != nullptr);
    ASSERT_TRUE(env->nodes[0].size == 10u);

    /* H-22: Chunk line ";ext" with 0 hex digits -> 400 */
    env->out_len = 0u;
    static const char k_no_hex[] =
        "PUT /nohex.txt HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n;ext=1\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 13, (proven_mem_view_t){ .ptr = (const uint8_t *)k_no_hex, .size = sizeof(k_no_hex) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "400 Bad Request") != nullptr);

    /* H-22: Garbage on chunk_state == 2 line -> 400 */
    env->out_len = 0u;
    static const char k_bad_post[] =
        "PUT /badpost.txt HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabcXYZ\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 14, (proven_mem_view_t){ .ptr = (const uint8_t *)k_bad_post, .size = sizeof(k_bad_post) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "400 Bad Request") != nullptr);

    /* H-22: Chunked trailer consumed completely before commit (chunk_state == 3) */
    env->out_len = 0u;
    static const char k_tr_p1[] =
        "PUT /trail.txt HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\nX-Check: 1\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 15, (proven_mem_view_t){ .ptr = (const uint8_t *)k_tr_p1, .size = sizeof(k_tr_p1) - 1u })));
    ASSERT_TRUE(mock_find(env, "trail.txt") == nullptr);
    static const char k_tr_p2[] = "\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 15, (proven_mem_view_t){ .ptr = (const uint8_t *)k_tr_p2, .size = sizeof(k_tr_p2) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "201 Created") != nullptr);
    mock_wd_node_t *tn = mock_find(env, "trail.txt");
    ASSERT_TRUE(tn != nullptr && tn->size == 3u && memcmp(tn->data, "abc", 3u) == 0);

    /* M-27: Suffix Range larger than file size -> 206 bytes 0-9/10 */
    env->out_len = 0u;
    static const char k_rng_suf[] = "GET /file.bin HTTP/1.1\r\nRange: bytes=-500\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 16, (proven_mem_view_t){ .ptr = (const uint8_t *)k_rng_suf, .size = sizeof(k_rng_suf) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "206 Partial Content") != nullptr);
    ASSERT_TRUE(strstr(env->out_http, "Content-Range: bytes 0-9/10") != nullptr);

    /* M-28: Oversized non-PUT Content-Length -> 413 */
    env->out_len = 0u;
    static const char k_big_pf[] = "PROPFIND / HTTP/1.1\r\nContent-Length: 99999\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 17, (proven_mem_view_t){ .ptr = (const uint8_t *)k_big_pf, .size = sizeof(k_big_pf) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "413 Payload Too Large") != nullptr);

    /* L-13: LOCK missing creates resource (201), existing -> 200 */
    env->out_len = 0u;
    static const char k_lock_new[] = "LOCK /locked.txt HTTP/1.1\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 18, (proven_mem_view_t){ .ptr = (const uint8_t *)k_lock_new, .size = sizeof(k_lock_new) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "201 Created") != nullptr);
    ASSERT_TRUE(mock_find(env, "locked.txt") != nullptr);

    env->out_len = 0u;
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 19, (proven_mem_view_t){ .ptr = (const uint8_t *)k_lock_new, .size = sizeof(k_lock_new) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "200 OK") != nullptr);

    /* L-13: COPY Overwrite: F -> 412, Overwrite: T -> 204 */
    env->out_len = 0u;
    static const char k_cp_noov[] =
        "COPY /file.bin HTTP/1.1\r\nDestination: http://localhost/locked.txt\r\nOverwrite: F\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 20, (proven_mem_view_t){ .ptr = (const uint8_t *)k_cp_noov, .size = sizeof(k_cp_noov) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "412 Precondition Failed") != nullptr);

    env->out_len = 0u;
    static const char k_cp_ov[] =
        "COPY /file.bin HTTP/1.1\r\nDestination: http://localhost/locked.txt\r\nOverwrite: T\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &srv, 21, (proven_mem_view_t){ .ptr = (const uint8_t *)k_cp_ov, .size = sizeof(k_cp_ov) - 1u })));
    ASSERT_TRUE(strstr(env->out_http, "204 No Content") != nullptr);

    rs_webdav_server_destroy(&srv);
    free(env);

    /* C-12 + M-28: Single >16 KiB PUT frame & streaming multi-chunk GET */
    stream_wd_env_t senv = { .stream_file_size = 20000u };
    rs_webdav_fs_t sfs = {
        .ctx = &senv,
        .get_open = stream_get_open,
        .get_read = stream_get_read,
        .get_close = stream_get_close,
        .put_open = stream_put_open,
        .put_write = stream_put_write,
        .put_close = stream_put_close,
    };
    rs_webdav_server_t ssrv;
    rs_webdav_server_init(&ssrv, proven_heap_allocator(), &sfs, false, stream_tx_mux, &senv);

    const size_t body_sz = 20480u;
    const char *put_hdr = "PUT /big.bin HTTP/1.1\r\nContent-Length: 20480\r\n\r\n";
    size_t phlen = strlen(put_hdr);
    uint8_t *big_frame = (uint8_t *)malloc(phlen + body_sz);
    ASSERT_TRUE(big_frame != nullptr);
    memcpy(big_frame, put_hdr, phlen);
    uint32_t exp_hash = 2166136261u;
    for (size_t i = 0u; i < body_sz; ++i) {
        uint8_t b = (uint8_t)((i * 13u + 5u) & 0xffu);
        big_frame[phlen + i] = b;
        exp_hash = (exp_hash ^ (uint32_t)b) * 16777619u;
    }
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &ssrv, 1, (proven_mem_view_t){ .ptr = big_frame, .size = phlen + body_sz })));
    free(big_frame);
    ASSERT_TRUE(strstr(senv.out_http, "201 Created") != nullptr);
    ASSERT_TRUE(senv.put_committed && senv.put_bytes == body_sz && senv.put_hash == exp_hash);

    senv.out_len = 0u;
    senv.out_http[0] = '\0';
    senv.rx_body_bytes = 0u;
    static const char k_sget[] = "GET /big.bin HTTP/1.1\r\n\r\n";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &ssrv, 2, (proven_mem_view_t){ .ptr = (const uint8_t *)k_sget, .size = sizeof(k_sget) - 1u })));
    ASSERT_TRUE(strstr(senv.out_http, "200 OK") != nullptr);
    ASSERT_TRUE(senv.open_count == 1u && senv.close_count == 1u && senv.read_count >= 2u);
    ASSERT_TRUE(senv.rx_body_bytes == 20000u);

    /* M-33: rs_webdav_server_close_all resets partial PUT cleanly without TX callback */
    senv.out_len = 0u;
    senv.put_committed = true;
    static const char k_part_put[] = "PUT /partial.bin HTTP/1.1\r\nContent-Length: 100\r\n\r\n1234";
    ASSERT_TRUE(proven_is_ok(rs_webdav_server_on_frame(
        &ssrv, 3, (proven_mem_view_t){ .ptr = (const uint8_t *)k_part_put, .size = sizeof(k_part_put) - 1u })));
    ASSERT_TRUE(ssrv.clients[0].active && ssrv.clients[0].in_put);
    rs_webdav_server_close_all(&ssrv);
    ASSERT_TRUE(!ssrv.clients[0].active && ssrv.clients[0].put_handle == nullptr &&
                ssrv.clients[0].hdr_buf == nullptr && !senv.put_committed && senv.out_len == 0u);

    rs_webdav_server_destroy(&ssrv);
    return 0;
}

static proven_err_t wd_send(rs_webdav_server_t *srv, int64_t id, const char *text) {
    return rs_webdav_server_on_frame(
        srv, id, (proven_mem_view_t){ .ptr = (const uint8_t *)text, .size = strlen(text) });
}

static proven_err_t failing_put_write(void *ctx, void *h, const uint8_t *d, size_t len) {
    (void)ctx; (void)h; (void)d; (void)len;
    return PROVEN_ERR_NO_SPACE;
}

static proven_err_t failing_get_read(void *ctx, void *h, uint64_t off, uint8_t *buf, size_t want, size_t *got) {
    (void)ctx; (void)h; (void)off; (void)buf; (void)want;
    *got = 0u;
    return PROVEN_ERR_IO;
}

/* A folder with `*ctx` files; cap too small is an error, never a short list. */
static proven_err_t big_stat(void *ctx, const char *rel, rs_webdav_entry_t *out) {
    (void)ctx; (void)rel;
    memset(out, 0, sizeof(*out));
    out->is_dir = true;
    return PROVEN_OK;
}

static proven_err_t big_list(void *ctx, const char *rel, rs_webdav_entry_t *out, size_t cap, size_t *out_n) {
    (void)rel;
    const size_t total = *(const size_t *)ctx;
    *out_n = 0u;
    if (cap < total) return PROVEN_ERR_OUT_OF_BOUNDS;
    for (size_t i = 0u; i < total; ++i) {
        memset(&out[i], 0, sizeof(out[i]));
        snprintf(out[i].name, sizeof(out[i].name), "f%zu", i);
    }
    *out_n = total;
    return PROVEN_OK;
}

typedef struct {
    size_t n;
    char   first[256];
    char   tail[64];      /* the last bytes, across frames */
} big_tx_t;

static proven_err_t big_tx(void *ctx, proven_mem_view_t f) {
    big_tx_t *t = (big_tx_t *)ctx;
    size_t sz = f.size - RS_WEBDAV_MUX_HDR_BYTES;
    const char *p = (const char *)f.ptr + RS_WEBDAV_MUX_HDR_BYTES;
    if (t->n == 0u && sz > 0u) snprintf(t->first, sizeof(t->first), "%.*s", (int)(sz < 255u ? sz : 255u), p);
    if (sz >= sizeof(t->tail)) {
        memcpy(t->tail, p + sz - (sizeof(t->tail) - 1u), sizeof(t->tail) - 1u);
    }
    t->n += sz;
    return PROVEN_OK;
}

/* RFC-0006 H-01, M-02, M-03, M-04, M-09, L-05 */
static int test_webdav_review(void) {
    mock_wd_env_t *env = (mock_wd_env_t *)calloc(1u, sizeof(*env));
    ASSERT_TRUE(env != nullptr);
    ASSERT_TRUE(proven_is_ok(mock_mkdir(env, "keep")));
    rs_webdav_fs_t fs = {
        .ctx = env, .stat = mock_stat, .list_dir = mock_list_dir,
        .get_open = mock_get_open, .get_read = mock_get_read, .get_close = mock_get_close,
        .put_open = mock_put_open, .put_write = failing_put_write, .put_close = mock_put_close,
        .mkdir = mock_mkdir, .remove = mock_remove, .move = mock_move, .copy = mock_copy,
    };
    static const char k_evil[] = "DELETE /keep HTTP/1.1\r\n\r\n";
    rs_webdav_server_t srv;
    rs_webdav_server_init(&srv, proven_heap_allocator(), &fs, false, mock_tx_mux, env);

    /* H-01: the body of a refused PUT is never read as a request. Refused before the body: */
    char req[256];
    snprintf(req, sizeof(req), "PUT /CON HTTP/1.1\r\nContent-Length: %zu\r\n\r\n", 2u * strlen(k_evil));
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 1, req)));
    ASSERT_TRUE(strstr(env->out_http, "403 Forbidden") != nullptr && !env->saw_close);
    size_t answered = env->out_len;
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 1, k_evil)));
    ASSERT_TRUE(!env->saw_close);
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 1, k_evil)));
    ASSERT_TRUE(mock_find(env, "keep") != nullptr && env->out_len == answered);
    ASSERT_TRUE(env->saw_close);                       /* closed once the whole body has come */

    /* failed in the middle (disk full: 507), Content-Length and chunked: */
    env->out_len = 0u;
    env->saw_close = false;
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 2, "PUT /a HTTP/1.1\r\nContent-Length: 1000\r\n\r\nxx")));
    ASSERT_TRUE(strstr(env->out_http, "507 ") != nullptr);
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 2, k_evil)));
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 3, "PUT /a HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n")));
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 3, k_evil)));
    /* a body the server does not take (non-PUT), and headers without an end: */
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 4, "PROPFIND / HTTP/1.1\r\nContent-Length: 99999\r\n\r\n")));
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 4, k_evil)));
    ASSERT_TRUE(mock_find(env, "keep") != nullptr);
    /* the guest closing the connection frees the id for a new one */
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 2, "")));
    env->out_len = 0u;
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 2, "OPTIONS / HTTP/1.1\r\n\r\n")));
    ASSERT_TRUE(strstr(env->out_http, "200 OK") != nullptr);

    /* More connections than the server takes: refused with a 503, their body is dropped too. */
    rs_webdav_server_close_all(&srv);
    srv.fs.put_write = mock_put_write;
    for (int64_t id = 100; id < 100 + (int64_t)RS_WEBDAV_MAX_CLIENTS; ++id) {
        ASSERT_TRUE(proven_is_ok(wd_send(&srv, id, "GET / HT")));
    }
    env->out_len = 0u;
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 200, "PUT /b HTTP/1.1\r\nContent-Length: 1000\r\n\r\n")));
    ASSERT_TRUE(strstr(env->out_http, "503 ") != nullptr);
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 100, "")));
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 200, k_evil)));
    ASSERT_TRUE(mock_find(env, "keep") != nullptr);
    rs_webdav_server_close_all(&srv);

    /* M-09: with every slot taken the connection is refused at once. What it still sends is not a
     * request either, also after the slots are free again. */
    const int64_t late = 1000 + (int64_t)RS_WEBDAV_CLIENT_SLOTS;
    for (int64_t id = 1000; id <= late; ++id) {
        ASSERT_TRUE(proven_is_ok(wd_send(&srv, id, "PUT /CON HTTP/1.1\r\nContent-Length: 1000\r\n\r\n")));
    }
    for (int64_t id = 1000; id < late; ++id) ASSERT_TRUE(proven_is_ok(wd_send(&srv, id, "")));
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, late, k_evil)));
    ASSERT_TRUE(mock_find(env, "keep") != nullptr);
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, late, "")));   /* closed by the guest: an ordinary number again */
    env->out_len = 0u;
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, late, "OPTIONS / HTTP/1.1\r\n\r\n")));
    ASSERT_TRUE(strstr(env->out_http, "200 OK") != nullptr);
    rs_webdav_server_close_all(&srv);

    /* M-02: a Destination that does not fit is refused, not cut */
    char *longreq = (char *)calloc(1u, 8192u);
    ASSERT_TRUE(longreq != nullptr);
    strcpy(longreq, "MOVE /keep HTTP/1.1\r\nDestination: http://h/d");
    for (size_t i = 0u; i < 1500u; ++i) strcat(longreq, "/.");   /* "." segments vanish: the cut path is valid */
    strcat(longreq, "/other\r\n\r\n");
    env->out_len = 0u;
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 5, longreq)));
    free(longreq);
    ASSERT_TRUE(strstr(env->out_http, "400 Bad Request") != nullptr);
    ASSERT_TRUE(mock_find(env, "keep") != nullptr);

    /* L-05: HEAD errors carry no body; a Range that is no byte range is ignored, one past the end is 416 */
    env->out_len = 0u;
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 6, "HEAD /none HTTP/1.1\r\n\r\n")));
    ASSERT_TRUE(strstr(env->out_http, "404 Not Found") != nullptr);
    ASSERT_TRUE(strcmp(env->out_http + env->out_len - 4u, "\r\n\r\n") == 0);
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 7, "PUT /r HTTP/1.1\r\nContent-Length: 3\r\n\r\nabc")));
    env->out_len = 0u;
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 7, "GET /r HTTP/1.1\r\nRange: lines=1-2\r\n\r\n")));
    ASSERT_TRUE(strstr(env->out_http, "200 OK") != nullptr);
    env->out_len = 0u;
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 7, "GET /r HTTP/1.1\r\nRange: bytes=9-\r\n\r\n")));
    ASSERT_TRUE(strstr(env->out_http, "416 ") != nullptr);

    /* M-03: a file that cannot be read ends its own connection, not the channel */
    srv.fs.get_read = failing_get_read;
    env->saw_close = false;
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 8, "GET /r HTTP/1.1\r\n\r\n")));
    ASSERT_TRUE(env->saw_close);
    rs_webdav_server_destroy(&srv);
    free(env);

    /* M-04: a folder larger than the first list is listed whole; one past the limit is an error */
    size_t total = 5000u;
    rs_webdav_fs_t bfs = { .ctx = &total, .stat = big_stat, .list_dir = big_list };
    big_tx_t tx = { 0 };
    rs_webdav_server_init(&srv, proven_heap_allocator(), &bfs, true, big_tx, &tx);
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 1, "PROPFIND / HTTP/1.1\r\nDepth: 1\r\n\r\n")));
    ASSERT_TRUE(strstr(tx.first, "207 ") != nullptr && tx.n > 5000u * 200u);
    ASSERT_TRUE(strstr(tx.tail, "</D:multistatus>") != nullptr);
    total = (size_t)RS_WEBDAV_LIST_MAX + 1u;
    tx = (big_tx_t){ 0 };
    ASSERT_TRUE(proven_is_ok(wd_send(&srv, 2, "PROPFIND / HTTP/1.1\r\nDepth: 1\r\n\r\n")));
    ASSERT_TRUE(strstr(tx.first, "507 ") != nullptr);
    rs_webdav_server_destroy(&srv);
    return 0;
}

static int test_smartcard_and_settings(void) {
    uint8_t buf[256];
    size_t len = 0u;
    ASSERT_TRUE(proven_is_ok(rs_vsc_encode_reader_add("Yubico YubiKey 0", buf, sizeof(buf), &len)));
    uint32_t mtype = 0u, rid = 0u;
    proven_mem_view_t pl = { 0 };
    ASSERT_TRUE(proven_is_ok(rs_vsc_parse((proven_mem_view_t){ .ptr = buf, .size = len }, &mtype, &rid, &pl)));
    ASSERT_TRUE(mtype == RS_VSC_READER_ADD && rid == RS_VSC_UNDEFINED_READER_ID &&
                pl.size == 17u && pl.ptr[16] == 0u);

    /* In-place overlapping encode (H-21) */
    memcpy(buf + RS_VSC_HDR_BYTES, "OverlapAPDU", 11u);
    ASSERT_TRUE(proven_is_ok(rs_vsc_encode(
        RS_VSC_APDU, 3u,
        (proven_mem_view_t){ .ptr = buf + RS_VSC_HDR_BYTES, .size = 11u },
        buf, sizeof(buf), &len)));
    ASSERT_TRUE(proven_is_ok(rs_vsc_parse((proven_mem_view_t){ .ptr = buf, .size = len }, &mtype, &rid, &pl)));
    ASSERT_TRUE(mtype == RS_VSC_APDU && rid == 3u && pl.size == 11u && memcmp(pl.ptr, "OverlapAPDU", 11u) == 0);
    memcpy(buf + RS_VSC_HDR_BYTES + 2u, "Shift", 5u);
    ASSERT_TRUE(proven_is_ok(rs_vsc_encode(
        RS_VSC_APDU, 4u,
        (proven_mem_view_t){ .ptr = buf + RS_VSC_HDR_BYTES + 2u, .size = 5u },
        buf, sizeof(buf), &len)));
    ASSERT_TRUE(proven_is_ok(rs_vsc_parse((proven_mem_view_t){ .ptr = buf, .size = len }, &mtype, &rid, &pl)));
    ASSERT_TRUE(rid == 4u && pl.size == 5u && memcmp(pl.ptr, "Shift", 5u) == 0);

    /* Out-of-bounds length in VSC header rejected */
    rs_put_u32_le(buf + 8u, 9999u);
    ASSERT_TRUE(!proven_is_ok(rs_vsc_parse((proven_mem_view_t){ .ptr = buf, .size = len }, &mtype, &rid, &pl)));

    rs_scard_state_t st;
    rs_scard_state_init(&st);
    size_t slot = 99u;
    ASSERT_TRUE(proven_is_ok(rs_scard_register_pending(&st, "Reader A", &slot)));
    ASSERT_TRUE(slot == 0u);
    static const uint8_t k_atr[] = { 0x3Bu, 0x80u, 0x01u, 0x81u };
    rs_scard_set_card(&st, slot, true, k_atr, sizeof(k_atr));
    size_t bslot = 99u;
    ASSERT_TRUE(proven_is_ok(rs_scard_on_vsc_error(&st, 7u, RS_VSC_ERR_SUCCESS, &bslot)));
    ASSERT_TRUE(bslot == 0u && rs_scard_find_by_id(&st, 7u) == 0);
    ASSERT_TRUE(st.readers[0].card_present && st.readers[0].atr_len == sizeof(k_atr));
    /* No pending slot -> bound_slot must reset to SIZE_MAX (C-13) */
    bslot = 0u;
    ASSERT_TRUE(proven_is_ok(rs_scard_on_vsc_error(&st, 99u, RS_VSC_ERR_SUCCESS, &bslot)));
    ASSERT_TRUE(bslot == SIZE_MAX);
    rs_scard_remove_slot(&st, 0u);
    ASSERT_TRUE(rs_scard_find_by_id(&st, 7u) == -1);

    /* FIFO pending binding even after lower slot reuse (M-26) */
    rs_scard_state_init(&st);
    size_t s0 = 99u, s1 = 99u;
    ASSERT_TRUE(proven_is_ok(rs_scard_register_pending(&st, "R0", &s0)));
    ASSERT_TRUE(proven_is_ok(rs_scard_register_pending(&st, "R1", &s1)));
    ASSERT_TRUE(s0 == 0u && s1 == 1u);
    ASSERT_TRUE(proven_is_ok(rs_scard_on_vsc_error(&st, 10u, RS_VSC_ERR_SUCCESS, &bslot)));
    ASSERT_TRUE(bslot == 0u);
    rs_scard_remove_slot(&st, 0u);
    ASSERT_TRUE(proven_is_ok(rs_scard_register_pending(&st, "R2", &s0)));
    ASSERT_TRUE(s0 == 0u);
    ASSERT_TRUE(proven_is_ok(rs_scard_on_vsc_error(&st, 11u, RS_VSC_ERR_SUCCESS, &bslot)));
    ASSERT_TRUE(bslot == 1u && rs_scard_find_by_id(&st, 11u) == 1);
    ASSERT_TRUE(proven_is_ok(rs_scard_on_vsc_error(&st, 12u, RS_VSC_ERR_SUCCESS, &bslot)));
    ASSERT_TRUE(bslot == 0u && rs_scard_find_by_id(&st, 12u) == 0);

    /* Overlong reader name normalized consistently (M-26) */
    rs_scard_state_init(&st);
    char long_name[152];
    memset(long_name, 'X', sizeof(long_name) - 1u);
    long_name[sizeof(long_name) - 1u] = '\0';
    ASSERT_TRUE(proven_is_ok(rs_scard_register_pending(&st, long_name, &slot)));
    ASSERT_TRUE(rs_scard_find_by_name(&st, long_name) == (int)slot);
    size_t dup_slot = 99u;
    ASSERT_TRUE(rs_scard_register_pending(&st, long_name, &dup_slot) == PROVEN_ERR_EXISTS);

    /* Settings INI round-trip for WebDAV + Smartcard */
    rs_global_settings_t gs;
    rs_settings_defaults(&gs);
    gs.webdav_enabled = true;
    gs.webdav_readonly = false;
    snprintf(gs.webdav_share_dir, sizeof(gs.webdav_share_dir), "C:\\Users\\demo\\Share");
    gs.smartcard_enabled = true;

    rs_profile_list_t profs;
    rs_profile_list_init(&profs);
    proven_u8str_t ini = { 0 };
    ASSERT_TRUE(proven_is_ok(rs_config_format(&profs, &gs, proven_heap_allocator(), &ini)));

    rs_global_settings_t gs2;
    rs_settings_defaults(&gs2);
    ASSERT_TRUE(proven_is_ok(rs_config_parse(&profs, &gs2, proven_u8str_as_view(&ini))));
    proven_u8str_destroy(proven_heap_allocator(), &ini);
    ASSERT_TRUE(gs2.webdav_enabled == true);
    ASSERT_TRUE(gs2.webdav_readonly == false);
    ASSERT_TRUE(strcmp(gs2.webdav_share_dir, "C:\\Users\\demo\\Share") == 0);
    ASSERT_TRUE(gs2.smartcard_enabled == true);
    return 0;
}

static int test_share_state(void) {
    /* Off: disabled, or enabled without a folder. */
    ASSERT_TRUE(rs_share_state(false, "C:\\Share", false, false) == RS_SHARE_OFF);
    ASSERT_TRUE(rs_share_state(true, "", false, false) == RS_SHARE_OFF);
    ASSERT_TRUE(rs_share_state(true, nullptr, false, false) == RS_SHARE_OFF);
    /* Waiting: configured but the channel is not up. */
    ASSERT_TRUE(rs_share_state(true, "C:\\Share", false, true) == RS_SHARE_WAITING);
    /* Connected: the connect-time read-only flag decides, not current Settings. */
    ASSERT_TRUE(rs_share_state(false, "", true, true) == RS_SHARE_ACTIVE_RO);
    ASSERT_TRUE(rs_share_state(true, "C:\\Share", true, false) == RS_SHARE_ACTIVE_RW);

    /* Reconnect pending only while connected and Settings drifted. */
    ASSERT_TRUE(!rs_share_reconnect_pending(false, "C:\\A", true, false, "", false));
    ASSERT_TRUE(!rs_share_reconnect_pending(true, "C:\\A", true, true, "C:\\A", true));
    ASSERT_TRUE(rs_share_reconnect_pending(true, "C:\\A", true, true, "C:\\A", false));
    ASSERT_TRUE(rs_share_reconnect_pending(true, "C:\\A", false, true, "C:\\B", false));
    ASSERT_TRUE(rs_share_reconnect_pending(true, "C:\\A", false, false, "C:\\A", false));
    ASSERT_TRUE(rs_share_reconnect_pending(true, "C:\\A", false, true, "", false));
    return 0;
}

int test_webdav_scard_run_all(void) {
    if (test_port_init_and_mux() != 0) return 1;
    if (test_webdav_path_jail() != 0) return 1;
    if (test_webdav_http_methods() != 0) return 1;
    if (test_webdav_hardening_4b() != 0) return 1;
    if (test_webdav_review() != 0) return 1;
    if (test_smartcard_and_settings() != 0) return 1;
    if (test_share_state() != 0) return 1;
    printf("rubraspice test_webdav_scard: all WebDAV and Smartcard tests passed\n");
    return 0;
}
