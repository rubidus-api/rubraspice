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

static proven_err_t mock_read_range(void *ctx, const char *rel, uint64_t off, uint8_t *buf, size_t want, size_t *got) {
    mock_wd_env_t *e = (mock_wd_env_t *)ctx;
    mock_wd_node_t *n = mock_find(e, rel);
    if (n == nullptr || n->is_dir) return PROVEN_ERR_NOT_FOUND;
    if (off >= n->size) { *got = 0u; return PROVEN_OK; }
    size_t avail = n->size - (size_t)off;
    size_t take = (avail < want) ? avail : want;
    memcpy(buf, n->data + off, take);
    *got = take;
    return PROVEN_OK;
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
        .read_range = mock_read_range,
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

static int test_smartcard_and_settings(void) {
    uint8_t buf[256];
    size_t len = 0u;
    ASSERT_TRUE(proven_is_ok(rs_vsc_encode_reader_add("Yubico YubiKey 0", buf, sizeof(buf), &len)));
    uint32_t mtype = 0u, rid = 0u;
    proven_mem_view_t pl = { 0 };
    ASSERT_TRUE(proven_is_ok(rs_vsc_parse((proven_mem_view_t){ .ptr = buf, .size = len }, &mtype, &rid, &pl)));
    ASSERT_TRUE(mtype == RS_VSC_READER_ADD && rid == RS_VSC_UNDEFINED_READER_ID && pl.size == 16u);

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
    rs_scard_remove_slot(&st, 0u);
    ASSERT_TRUE(rs_scard_find_by_id(&st, 7u) == -1);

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

int test_webdav_scard_run_all(void) {
    if (test_port_init_and_mux() != 0) return 1;
    if (test_webdav_path_jail() != 0) return 1;
    if (test_webdav_http_methods() != 0) return 1;
    if (test_smartcard_and_settings() != 0) return 1;
    printf("rubraspice test_webdav_scard: all WebDAV and Smartcard tests passed\n");
    return 0;
}
