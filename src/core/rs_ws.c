/* SPDX-License-Identifier: MIT */
#include "rs_ws.h"

#include <stdio.h>
#include <string.h>

enum {
    RS_WS_MAX_MESSAGE = 16u * 1024u * 1024u,
    RS_WS_CLOSE_MS = 300u,
};

typedef struct {
    proven_allocator_t alloc;
    proven_ws_conn_t  *conn;
    proven_mem_view_t  rest;   /* of the last message, not yet read; good until the next receive */
} rs_ws_stream_t;

static proven_result_size_t rs_ws_read(void *ctx, proven_mem_mut_t dest, proven_net_deadline_t until) {
    rs_ws_stream_t *s = ctx;
    if (dest.ptr == nullptr || dest.size == 0u) return (proven_result_size_t){ .err = PROVEN_ERR_INVALID_ARG };
    while (s->rest.size == 0u) {
        proven_ws_message_t m = { 0 };
        proven_err_t err = proven_ws_conn_receive(s->conn, until, &m);
        if (!proven_is_ok(err)) return (proven_result_size_t){ .err = err };
        if (m.text) return (proven_result_size_t){ .err = PROVEN_ERR_INVALID_FORMAT };
        s->rest = m.data;
    }
    size_t n = s->rest.size < dest.size ? s->rest.size : dest.size;
    memcpy(dest.ptr, s->rest.ptr, n);
    s->rest.ptr += n;
    s->rest.size -= n;
    return (proven_result_size_t){ .err = PROVEN_OK, .value = n };
}

static proven_result_size_t rs_ws_write(void *ctx, proven_mem_view_t src, proven_net_deadline_t until) {
    rs_ws_stream_t *s = ctx;
    (void)until;   /* a frame is never cut: the connection's own write limit applies */
    if (src.ptr == nullptr || src.size == 0u) return (proven_result_size_t){ .err = PROVEN_ERR_INVALID_ARG };
    proven_err_t err = proven_ws_conn_send_binary(s->conn, src);
    return (proven_result_size_t){ .err = err, .value = proven_is_ok(err) ? src.size : 0u };
}

static proven_err_t rs_ws_close(void *ctx) {
    rs_ws_stream_t *s = ctx;
    (void)proven_ws_conn_close(s->conn, PROVEN_WS_CLOSE_NORMAL, (proven_u8str_view_t){ 0 });
    proven_ws_conn_destroy(s->conn);
    s->alloc.free_fn(s->alloc.ctx, s);
    return PROVEN_OK;
}

proven_err_t rs_ws_transport(proven_allocator_t alloc, proven_ws_conn_t *conn, proven_transport_t *out) {
    if (conn == nullptr || out == nullptr || !proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    proven_result_mem_mut_t r = alloc.alloc_fn(alloc.ctx, sizeof(rs_ws_stream_t), alignof(rs_ws_stream_t));
    if (!proven_is_ok(r.err)) return r.err;
    rs_ws_stream_t *s = (rs_ws_stream_t *)(void *)r.value.ptr;
    *s = (rs_ws_stream_t){ .alloc = alloc, .conn = conn };
    *out = (proven_transport_t){ .ctx = s, .read_fn = rs_ws_read, .write_fn = rs_ws_write, .close_fn = rs_ws_close };
    return PROVEN_OK;
}

static bool rs_ws_parse(proven_u8str_view_t url, proven_url_t *u, bool *tls) {
    if (url.size == 0u || url.size >= sizeof(((rs_ws_t *)nullptr)->url)) return false;
    for (size_t i = 0u; i < url.size; ++i) {
        if (url.ptr[i] <= 0x20u || url.ptr[i] >= 0x7fu) return false;
    }
    if (!proven_is_ok(proven_url_parse(url, u))) return false;
    bool wss = proven_url_scheme_is(u, PROVEN_LIT("wss"));
    if (!wss && !proven_url_scheme_is(u, PROVEN_LIT("ws"))) return false;
    if (u->has_userinfo || u->has_fragment || u->host.size == 0u || u->host.size > 255u) return false;
    if (u->has_port && u->port == 0u) return false;
    *tls = wss;
    return true;
}

bool rs_ws_url_ok(proven_u8str_view_t url, bool *tls) {
    proven_url_t u = { 0 };
    bool t = false;
    if (!rs_ws_parse(url, &u, &t)) return false;
    if (tls != nullptr) *tls = t;
    return true;
}

proven_err_t rs_ws_init(
    rs_ws_t *w, proven_allocator_t alloc, proven_u8str_view_t url, proven_mem_view_t ca_pem, uint32_t timeout_ms) {
    if (w == nullptr) return PROVEN_ERR_INVALID_ARG;
    *w = (rs_ws_t){ .alloc = alloc, .timeout_ms = timeout_ms != 0u ? timeout_ms : 10000u };
    proven_url_t u = { 0 };
    if (!proven_alloc_is_valid(alloc) || !rs_ws_parse(url, &u, &w->tls)) return PROVEN_ERR_INVALID_ARG;
    memcpy(w->url, url.ptr, url.size);
    int n = snprintf(w->origin, sizeof(w->origin), u.host_is_ipv6 ? "%s://[%.*s]:%u" : "%s://%.*s:%u",
                     w->tls ? "https" : "http", (int)u.host.size, (const char *)u.host.ptr,
                     (unsigned)proven_url_effective_port(&u));
    if (n <= 0 || (size_t)n >= sizeof(w->origin)) return PROVEN_ERR_INVALID_ARG;
    if (!w->tls) return PROVEN_OK;

    proven_err_t err = proven_cert_store_create(alloc, &w->store);
    if (!proven_is_ok(err)) return err;
    proven_size_t added = 0u;
    err = ca_pem.size > 0u ? proven_cert_store_add_pem(w->store, ca_pem, &added)
                           : proven_cert_store_add_system(w->store, &added);
    if (proven_is_ok(err) && added == 0u) err = PROVEN_ERR_UNTRUSTED;
    if (!proven_is_ok(err)) return err;
    proven_tls_options_t o = {
        .alloc = alloc,
        .anchors = w->store,
        .verify = PROVEN_TLS_VERIFY_CHAIN,
        .min_version = PROVEN_TLS_VERSION_1_2,
        .max_version = PROVEN_TLS_VERSION_1_3,
    };
    return proven_tls_config_create(&o, &w->tls_config);
}

void rs_ws_destroy(rs_ws_t *w) {
    if (w == nullptr) return;
    if (w->tls_config != nullptr) proven_tls_config_destroy(w->tls_config);
    if (w->store != nullptr) proven_cert_store_destroy(w->store);
    *w = (rs_ws_t){ 0 };
}

proven_err_t rs_ws_dial(void *ctx, proven_net_deadline_t until, proven_transport_t *out) {
    rs_ws_t *w = ctx;
    uint32_t left_ms = w->timeout_ms;
    if (until != PROVEN_NET_NO_DEADLINE) {
        int64_t left = (until - proven_time_monotonic_now()) / 1000000;
        if (left <= 0) return PROVEN_ERR_TIMEOUT;
        if (left < (int64_t)left_ms) left_ms = (uint32_t)left;
    }
    w->http_status = 0u;
    proven_http_client_config_t hc = {
        .alloc = w->alloc,
        .connect_timeout_ms = left_ms,
        .io_timeout_ms = left_ms,
        .tls_wrap = w->tls ? proven_tls_http_wrap : nullptr,
        .tls_ctx = w->tls_config,
    };
    proven_http_client_t *client = nullptr;
    proven_err_t err = proven_http_client_create(&hc, &client);
    if (!proven_is_ok(err)) return err;
    proven_http_header_t origin = { .name = PROVEN_LIT("Origin"), .value = proven_u8str_view_from_cstr(w->origin) };
    proven_ws_conn_config_t wc = {
        .alloc = w->alloc,
        .max_message_bytes = RS_WS_MAX_MESSAGE,
        .io_timeout_ms = w->timeout_ms,
        .close_timeout_ms = RS_WS_CLOSE_MS,
    };
    proven_ws_conn_t *conn = nullptr;
    err = proven_ws_conn_connect(client, proven_u8str_view_from_cstr(w->url), &origin, 1u, PROVEN_LIT("binary"),
                                 &wc, &conn, &w->http_status);
    proven_http_client_destroy(client);
    if (!proven_is_ok(err)) return err;
    err = rs_ws_transport(w->alloc, conn, out);
    if (!proven_is_ok(err)) proven_ws_conn_destroy(conn);
    return err;
}
